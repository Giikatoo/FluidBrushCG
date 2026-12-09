#include "app/Window.h"
#include "brush/BrushRenderer.h"
#include "vulkan/Swapchain.h"
#include "vulkan/VulkanCheck.h"
#include "vulkan/VulkanContext.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

class CommandRunner {
public:
    explicit CommandRunner(const VulkanContext& context) : context_(context) {
        VkCommandPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        info.queueFamilyIndex = context.queueFamily();
        vkCheck(vkCreateCommandPool(context.device(), &info, nullptr, &pool_),
                "vkCreateCommandPool(test)");
        VkCommandBufferAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocation.commandPool = pool_;
        allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocation.commandBufferCount = 1;
        try {
            vkCheck(vkAllocateCommandBuffers(context.device(), &allocation, &command_),
                    "vkAllocateCommandBuffers(test)");
        } catch (...) {
            vkDestroyCommandPool(context.device(), pool_, nullptr);
            throw;
        }
    }

    ~CommandRunner() { vkDestroyCommandPool(context_.device(), pool_, nullptr); }

    void capture(BrushRenderer& renderer, const BrushInput& input,
                 const std::filesystem::path& path) {
        vkCheck(vkResetCommandPool(context_.device(), pool_, 0), "vkResetCommandPool(test)");
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        vkCheck(vkBeginCommandBuffer(command_, &begin), "vkBeginCommandBuffer(test)");
        renderer.compute(command_, input, 0, VK_NULL_HANDLE, 0);
        renderer.recordCapture(command_);
        vkCheck(vkEndCommandBuffer(command_), "vkEndCommandBuffer(test)");

        VkCommandBufferSubmitInfo commandInfo{};
        commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        commandInfo.commandBuffer = command_;
        VkSubmitInfo2 submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &commandInfo;
        vkCheck(vkQueueSubmit2(context_.queue(), 1, &submit, VK_NULL_HANDLE),
                "vkQueueSubmit2(test)");
        vkCheck(vkQueueWaitIdle(context_.queue()), "vkQueueWaitIdle(test)");
        renderer.writeCapturePpm(path.string());
    }

private:
    const VulkanContext& context_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer command_ = VK_NULL_HANDLE;
};

std::vector<char> readCapture(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("Cannot read GPU test capture");
    }
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void writeSourceImage(const std::filesystem::path& path) {
    // Top-down 2x2 TGA with red, mid-gray, and transparent pixels.
    const unsigned char image[] = {
        0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 0x28,
        0, 0, 255, 255, 128, 128, 128, 255,
        0, 0, 255, 255, 255, 0, 0, 0,
    };
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(image), sizeof(image));
    if (!file) {
        throw std::runtime_error("Cannot write GPU test image");
    }
}

void checkPixel(const std::vector<char>& capture, size_t width, size_t x, size_t y,
                unsigned char r, unsigned char g, unsigned char b) {
    const std::string header = "P6\n" + std::to_string(width) + " 36\n255\n";
    if (capture.size() != header.size() + width * 36 * 3 ||
        !std::equal(header.begin(), header.end(), capture.begin())) {
        throw std::runtime_error("Unexpected GPU capture dimensions or header");
    }
    const size_t offset = header.size() + (y * width + x) * 3;
    const unsigned char expected[] = {r, g, b};
    for (size_t channel = 0; channel < 3; ++channel) {
        const int actual = static_cast<unsigned char>(capture[offset + channel]);
        if (std::abs(actual - expected[channel]) > 8) {
            throw std::runtime_error("Imported image pixel does not match expected color");
        }
    }
}

// Deliberately omit a barrier to verify that synchronization validation is active.
void runSyncValidationProbe(const VulkanContext& context) {
    const VkDevice device = context.device();
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = 4;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    vkCheck(vkCreateBuffer(device, &bufferInfo, nullptr, &buffer), "vkCreateBuffer(probe)");

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device, buffer, &requirements);
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(context.physicalDevice(), &properties);
    uint32_t memoryType = 0;
    while (memoryType < properties.memoryTypeCount &&
           (requirements.memoryTypeBits & (1U << memoryType)) == 0) {
        ++memoryType;
    }
    if (memoryType == properties.memoryTypeCount) {
        vkDestroyBuffer(device, buffer, nullptr);
        throw std::runtime_error("No memory type for synchronization probe");
    }
    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = memoryType;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    try {
        vkCheck(vkAllocateMemory(device, &allocation, nullptr, &memory),
                "vkAllocateMemory(probe)");
        vkCheck(vkBindBufferMemory(device, buffer, memory, 0), "vkBindBufferMemory(probe)");
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = context.queueFamily();
        vkCheck(vkCreateCommandPool(device, &poolInfo, nullptr, &pool), "vkCreateCommandPool(probe)");
        VkCommandBufferAllocateInfo commandInfo{};
        commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        commandInfo.commandPool = pool;
        commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commandInfo.commandBufferCount = 1;
        VkCommandBuffer command = VK_NULL_HANDLE;
        vkCheck(vkAllocateCommandBuffers(device, &commandInfo, &command),
                "vkAllocateCommandBuffers(probe)");
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        vkCheck(vkBeginCommandBuffer(command, &begin), "vkBeginCommandBuffer(probe)");
        vkCmdFillBuffer(command, buffer, 0, 4, 0);
        vkCmdFillBuffer(command, buffer, 0, 4, 1);
        vkCheck(vkEndCommandBuffer(command), "vkEndCommandBuffer(probe)");
        std::cout << "Synchronization probe recorded two conflicting fills; not submitted\n";
    } catch (...) {
        vkDestroyCommandPool(device, pool, nullptr);
        vkDestroyBuffer(device, buffer, nullptr);
        vkFreeMemory(device, memory, nullptr);
        throw;
    }
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyBuffer(device, buffer, nullptr);
    vkFreeMemory(device, memory, nullptr);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--sync-probe") {
        try {
            Window window(128, 72, "FluidBrushCG synchronization probe");
            VulkanContext context(window, true);
            if (!context.validationEnabled()) {
                throw std::runtime_error("Validation layer is not enabled");
            }
            runSyncValidationProbe(context);
            return 0;
        } catch (const std::exception& error) {
            std::cerr << "Synchronization probe failed: " << error.what() << '\n';
            return 1;
        }
    }
    namespace fs = std::filesystem;
    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path directory = fs::temp_directory_path() /
                               ("fluidbrush-gpu-test-" + std::to_string(suffix));
    const fs::path capturePath = directory / "capture.ppm";
    const fs::path sourcePath = directory / "source.tga";
    bool directoryCreated = false;
    try {
        if (!fs::create_directory(directory)) {
            throw std::runtime_error("Cannot create unique GPU test directory");
        }
        directoryCreated = true;
        writeSourceImage(sourcePath);
        {
            Window window(128, 72, "FluidBrushCG GPU test");
            VulkanContext context(window, true);
            Swapchain swapchain(context, window);
            BrushRenderer renderer(context, {64, 36}, swapchain.format());
            renderer.enableCapture();
            CommandRunner commands(context);
            BrushInput first{10.0F, 18.0F, 32.0F, 18.0F, true, false};
            BrushInput second{32.0F, 18.0F, 50.0F, 12.0F, true, false};

            renderer.setBrushRadius(0.07F);
            commands.capture(renderer, first, capturePath);
            const auto original = readCapture(capturePath);
            renderer.setBrushRadius(0.12F);
            commands.capture(renderer, {}, capturePath);
            if (readCapture(capturePath) != original) {
                throw std::runtime_error("Changing brush size changed an existing stroke");
            }
            commands.capture(renderer, second, capturePath);
            const auto mixedSizes = readCapture(capturePath);
            if (mixedSizes == original) {
                throw std::runtime_error("New brush stroke did not change the image");
            }

            renderer.setBrushRadius(0.07F);
            BrushInput reset{};
            reset.reset = true;
            commands.capture(renderer, reset, capturePath);
            commands.capture(renderer, first, capturePath);
            commands.capture(renderer, second, capturePath);
            if (readCapture(capturePath) == mixedSizes) {
                throw std::runtime_error("New stroke did not use the changed brush size");
            }

            BrushRenderer imported(context, {64, 36}, swapchain.format(), sourcePath.string());
            imported.enableCapture();
            commands.capture(imported, {}, capturePath);
            const auto importedOriginal = readCapture(capturePath);
            checkPixel(importedOriginal, 64, 0, 0, 255, 255, 255);
            checkPixel(importedOriginal, 64, 23, 9, 255, 0, 0);
            checkPixel(importedOriginal, 64, 40, 9, 55, 55, 55);
            checkPixel(importedOriginal, 64, 40, 27, 255, 255, 255);
            commands.capture(imported, first, capturePath);
            if (readCapture(capturePath) == importedOriginal) {
                throw std::runtime_error("Brush did not change imported image");
            }
            commands.capture(imported, reset, capturePath);
            if (readCapture(capturePath) != importedOriginal) {
                throw std::runtime_error("Reset did not restore imported image");
            }
            imported.resize({72, 36}, swapchain.format());
            commands.capture(imported, {}, capturePath);
            const auto resized = readCapture(capturePath);
            checkPixel(resized, 72, 0, 0, 255, 255, 255);
            checkPixel(resized, 72, 27, 9, 255, 0, 0);

            BrushRenderer repeated(context, {64, 36}, swapchain.format());
            repeated.setRepeatedResampling(true);
            repeated.enableCapture();
            commands.capture(repeated, {}, capturePath);
            const auto repeatedOriginal = readCapture(capturePath);
            commands.capture(repeated, first, capturePath);
            const auto repeatedFirst = readCapture(capturePath);
            if (repeatedFirst == repeatedOriginal) {
                throw std::runtime_error("Repeated mode did not apply the stroke");
            }
            commands.capture(repeated, {}, capturePath);
            if (readCapture(capturePath) != repeatedFirst) {
                throw std::runtime_error("Repeated mode changed the canvas without a new stroke");
            }
            commands.capture(repeated, second, capturePath);
            if (readCapture(capturePath) == repeatedFirst) {
                throw std::runtime_error("Repeated mode did not apply the next stroke");
            }
            commands.capture(repeated, reset, capturePath);
            if (readCapture(capturePath) != repeatedOriginal) {
                throw std::runtime_error("Repeated mode reset did not restore the source");
            }
            repeated.seedDemoStroke(32);
            commands.capture(repeated, {}, capturePath);
            const auto repeatedDemo = readCapture(capturePath);
            commands.capture(repeated, {}, capturePath);
            if (readCapture(capturePath) != repeatedDemo) {
                throw std::runtime_error("Repeated demo was applied more than once");
            }
            BrushRenderer composed(context, {64, 36}, swapchain.format());
            composed.enableCapture();
            composed.seedDemoStroke(32);
            commands.capture(composed, {}, capturePath);
            if (readCapture(capturePath) == repeatedDemo) {
                throw std::runtime_error("Repeated demo unexpectedly matches reverse composition");
            }
            repeated.resize({72, 36}, swapchain.format());
            commands.capture(repeated, {}, capturePath);
            const auto repeatedResized = readCapture(capturePath);
            BrushRenderer freshRepeated(context, {72, 36}, swapchain.format());
            freshRepeated.setRepeatedResampling(true);
            freshRepeated.enableCapture();
            freshRepeated.seedDemoStroke(32);
            commands.capture(freshRepeated, {}, capturePath);
            if (readCapture(capturePath) != repeatedResized) {
                throw std::runtime_error("Repeated mode did not replay strokes after resize");
            }

            BrushRenderer repeatedImported(context, {64, 36}, swapchain.format(),
                                           sourcePath.string());
            repeatedImported.setRepeatedResampling(true);
            repeatedImported.enableCapture();
            commands.capture(repeatedImported, {}, capturePath);
            const auto repeatedImportedOriginal = readCapture(capturePath);
            commands.capture(repeatedImported, first, capturePath);
            if (readCapture(capturePath) == repeatedImportedOriginal) {
                throw std::runtime_error("Repeated mode did not change imported image");
            }
            commands.capture(repeatedImported, reset, capturePath);
            if (readCapture(capturePath) != repeatedImportedOriginal) {
                throw std::runtime_error("Repeated mode did not reset imported image");
            }
        }
        fs::remove(capturePath);
        fs::remove(sourcePath);
        fs::remove(directory);
        std::cout << "GPU brush radius and imported image regression tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "GPU brush radius regression test failed: " << error.what() << '\n';
        std::error_code cleanupError;
        if (directoryCreated) {
            fs::remove(capturePath, cleanupError);
            fs::remove(sourcePath, cleanupError);
            fs::remove(directory, cleanupError);
        }
        return 1;
    }
}
