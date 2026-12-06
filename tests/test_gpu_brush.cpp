#include "app/Window.h"
#include "brush/BrushRenderer.h"
#include "vulkan/Swapchain.h"
#include "vulkan/VulkanCheck.h"
#include "vulkan/VulkanContext.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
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

}  // namespace

int main() {
    namespace fs = std::filesystem;
    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path directory = fs::temp_directory_path() /
                               ("fluidbrush-gpu-test-" + std::to_string(suffix));
    const fs::path capturePath = directory / "capture.ppm";
    bool directoryCreated = false;
    try {
        if (!fs::create_directory(directory)) {
            throw std::runtime_error("Cannot create unique GPU test directory");
        }
        directoryCreated = true;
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
        }
        fs::remove(capturePath);
        fs::remove(directory);
        std::cout << "GPU brush radius regression test passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "GPU brush radius regression test failed: " << error.what() << '\n';
        std::error_code cleanupError;
        if (directoryCreated) {
            fs::remove(capturePath, cleanupError);
            fs::remove(directory, cleanupError);
        }
        return 1;
    }
}
