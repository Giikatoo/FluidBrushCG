#include "brush/BrushRenderer.h"

#include "vulkan/VulkanCheck.h"
#include "vulkan/VulkanContext.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#define STBI_NO_STDIO
#define STBI_FAILURE_USERMSG
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace {

constexpr VkFormat kCanvasFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kSourceFormat = VK_FORMAT_R8G8B8A8_SRGB;

std::vector<uint32_t> readSpirv(const char* filename) {
    const std::filesystem::path path =
        std::filesystem::path(FLUIDBRUSH_SHADER_DIR) / filename;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error("Cannot open shader: " + path.string());
    }

    const std::streamsize byteCount = file.tellg();
    if (byteCount <= 0 || byteCount % static_cast<std::streamsize>(sizeof(uint32_t)) != 0) {
        throw std::runtime_error("Invalid SPIR-V file size: " + path.string());
    }
    std::vector<uint32_t> code(static_cast<size_t>(byteCount) / sizeof(uint32_t));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(code.data()), byteCount)) {
        throw std::runtime_error("Cannot read shader: " + path.string());
    }
    return code;
}

VkShaderModule createShaderModule(VkDevice device, const char* filename) {
    const std::vector<uint32_t> code = readSpirv(filename);
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = code.size() * sizeof(uint32_t);
    info.pCode = code.data();
    VkShaderModule module = VK_NULL_HANDLE;
    vkCheck(vkCreateShaderModule(device, &info, nullptr, &module), "vkCreateShaderModule");
    return module;
}

VkImageMemoryBarrier2 imageBarrier(VkImage image, VkPipelineStageFlags2 sourceStage,
                                   VkAccessFlags2 sourceAccess,
                                   VkPipelineStageFlags2 destinationStage,
                                   VkAccessFlags2 destinationAccess,
                                   VkImageLayout oldLayout = VK_IMAGE_LAYOUT_GENERAL,
                                   VkImageLayout newLayout = VK_IMAGE_LAYOUT_GENERAL) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = sourceStage;
    barrier.srcAccessMask = sourceAccess;
    barrier.dstStageMask = destinationStage;
    barrier.dstAccessMask = destinationAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return barrier;
}

void pipelineBarrier(VkCommandBuffer commandBuffer,
                     const std::vector<VkImageMemoryBarrier2>& barriers) {
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
    dependency.pImageMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(commandBuffer, &dependency);
}

}  // namespace

BrushRenderer::BrushRenderer(const VulkanContext& context, VkExtent2D extent,
                             VkFormat swapchainFormat, const std::string& sourceImage)
    : context_(context) {
    try {
        VkFormatProperties formatProperties{};
        vkGetPhysicalDeviceFormatProperties(context_.physicalDevice(), kCanvasFormat,
                                            &formatProperties);
        const VkFormatFeatureFlags required =
            VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((formatProperties.optimalTilingFeatures & required) != required) {
            throw std::runtime_error(
                "GPU does not support sampled and storage images in R8G8B8A8_UNORM");
        }

        VkPhysicalDeviceProperties deviceProperties{};
        vkGetPhysicalDeviceProperties(context_.physicalDevice(), &deviceProperties);
        maxStrokeSegments_ =
            deviceProperties.limits.maxStorageBufferRange / sizeof(StrokeSegment);
        if (maxStrokeSegments_ == 0) {
            throw std::runtime_error("GPU storage-buffer limit cannot hold a stroke segment");
        }

        createDescriptors();
        createStrokeBuffers(std::min(kInitialStrokeBufferCapacity, maxStrokeSegments_));
        createImageResources(extent);
        createSourceImage(sourceImage);
        updateDescriptors();
        createPipelines(swapchainFormat);
    } catch (...) {
        destroy();
        throw;
    }
}

BrushRenderer::~BrushRenderer() { destroy(); }

void BrushRenderer::setRepeatedResampling(bool enabled) {
    if (enabled) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(context_.physicalDevice(), kCanvasFormat, &properties);
        if ((properties.optimalTilingFeatures &
             VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) == 0) {
            throw std::runtime_error(
                "GPU canvas format does not support linear filtering for repeated resampling");
        }
    }
    if (repeatedResampling_ != enabled) {
        repeatedResampling_ = enabled;
        repeatedInitialized_ = false;
        processedSegments_ = 0;
    }
}

void BrushRenderer::createSourceImage(const std::string& path) {
    std::vector<unsigned char> fileBytes;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(nullptr, stbi_image_free);
    int width = 1;
    int height = 1;
    const unsigned char fallbackPixel[4] = {255, 255, 255, 255};
    const unsigned char* pixels = fallbackPixel;

    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(context_.physicalDevice(), &properties);
    if (!path.empty()) {
        std::ifstream file(std::filesystem::u8path(path), std::ios::binary | std::ios::ate);
        if (!file) {
            throw std::runtime_error("Cannot open source image: " + path);
        }
        const std::streamsize size = file.tellg();
        if (size <= 0 || size > std::numeric_limits<int>::max()) {
            throw std::runtime_error("Source image file is empty or too large: " + path);
        }
        fileBytes.resize(static_cast<size_t>(size));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(fileBytes.data()), size)) {
            throw std::runtime_error("Cannot read source image: " + path);
        }
        int components = 0;
        if (stbi_info_from_memory(fileBytes.data(), static_cast<int>(size), &width, &height,
                                  &components) == 0) {
            throw std::runtime_error("Cannot decode source image " + path + ": " +
                                     stbi_failure_reason());
        }
        if (width <= 0 || height <= 0 ||
            static_cast<uint32_t>(width) > properties.limits.maxImageDimension2D ||
            static_cast<uint32_t>(height) > properties.limits.maxImageDimension2D) {
            throw std::runtime_error("Source image dimensions exceed this GPU's limits: " + path);
        }
        decoded.reset(stbi_load_from_memory(fileBytes.data(), static_cast<int>(size), &width,
                                            &height, &components, STBI_rgb_alpha));
        if (!decoded) {
            throw std::runtime_error("Cannot decode source image " + path + ": " +
                                     stbi_failure_reason());
        }
        pixels = decoded.get();
        useSourceImage_ = true;
    }

    VkFormatProperties formatProperties{};
    vkGetPhysicalDeviceFormatProperties(context_.physicalDevice(), kSourceFormat, &formatProperties);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                          VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                          VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((formatProperties.optimalTilingFeatures & required) != required) {
        throw std::runtime_error("GPU does not support sRGB image sampling and upload");
    }
    const VkDevice device = context_.device();
    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = kSourceFormat;
    imageInfo.extent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    vkCheck(vkCreateImage(device, &imageInfo, nullptr, &sourceImage_.image),
            "vkCreateImage(source)");

    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device, sourceImage_.image, &requirements);
    VkMemoryAllocateInfo imageAllocation{};
    imageAllocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    imageAllocation.allocationSize = requirements.size;
    imageAllocation.memoryTypeIndex =
        findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkCheck(vkAllocateMemory(device, &imageAllocation, nullptr, &sourceImage_.memory),
            "vkAllocateMemory(source)");
    vkCheck(vkBindImageMemory(device, sourceImage_.image, sourceImage_.memory, 0),
            "vkBindImageMemory(source)");

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = sourceImage_.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = kSourceFormat;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCheck(vkCreateImageView(device, &viewInfo, nullptr, &sourceImage_.view),
            "vkCreateImageView(source)");

    const VkDeviceSize byteCount =
        static_cast<VkDeviceSize>(width) * static_cast<VkDeviceSize>(height) * 4;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    void* mapped = nullptr;
    try {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = byteCount;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        vkCheck(vkCreateBuffer(device, &bufferInfo, nullptr, &staging), "vkCreateBuffer(source)");
        vkGetBufferMemoryRequirements(device, staging, &requirements);
        VkMemoryAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex =
            findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vkCheck(vkAllocateMemory(device, &allocation, nullptr, &stagingMemory),
                "vkAllocateMemory(source staging)");
        vkCheck(vkBindBufferMemory(device, staging, stagingMemory, 0),
                "vkBindBufferMemory(source)");
        vkCheck(vkMapMemory(device, stagingMemory, 0, byteCount, 0, &mapped),
                "vkMapMemory(source)");
        std::memcpy(mapped, pixels, static_cast<size_t>(byteCount));
        vkUnmapMemory(device, stagingMemory);
        mapped = nullptr;

        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = context_.queueFamily();
        vkCheck(vkCreateCommandPool(device, &poolInfo, nullptr, &pool),
                "vkCreateCommandPool(source)");
        VkCommandBufferAllocateInfo commandInfo{};
        commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        commandInfo.commandPool = pool;
        commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commandInfo.commandBufferCount = 1;
        VkCommandBuffer command = VK_NULL_HANDLE;
        vkCheck(vkAllocateCommandBuffers(device, &commandInfo, &command),
                "vkAllocateCommandBuffers(source)");
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkCheck(vkBeginCommandBuffer(command, &begin), "vkBeginCommandBuffer(source)");
        pipelineBarrier(command, {imageBarrier(sourceImage_.image, VK_PIPELINE_STAGE_2_NONE, 0,
                                               VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                               VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                               VK_IMAGE_LAYOUT_UNDEFINED,
                                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)});
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = imageInfo.extent;
        vkCmdCopyBufferToImage(command, staging, sourceImage_.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        pipelineBarrier(command, {imageBarrier(sourceImage_.image, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                               VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                               VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)});
        vkCheck(vkEndCommandBuffer(command), "vkEndCommandBuffer(source)");
        VkCommandBufferSubmitInfo commandSubmit{};
        commandSubmit.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        commandSubmit.commandBuffer = command;
        VkSubmitInfo2 submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &commandSubmit;
        vkCheck(vkQueueSubmit2(context_.queue(), 1, &submit, VK_NULL_HANDLE),
                "vkQueueSubmit2(source)");
        vkCheck(vkQueueWaitIdle(context_.queue()), "vkQueueWaitIdle(source)");
    } catch (...) {
        if (mapped != nullptr) {
            vkUnmapMemory(device, stagingMemory);
        }
        vkDestroyCommandPool(device, pool, nullptr);
        vkDestroyBuffer(device, staging, nullptr);
        vkFreeMemory(device, stagingMemory, nullptr);
        throw;
    }
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyBuffer(device, staging, nullptr);
    vkFreeMemory(device, stagingMemory, nullptr);
}

void BrushRenderer::destroySourceImage() noexcept {
    const VkDevice device = context_.device();
    vkDestroyImageView(device, sourceImage_.view, nullptr);
    vkDestroyImage(device, sourceImage_.image, nullptr);
    vkFreeMemory(device, sourceImage_.memory, nullptr);
    sourceImage_ = {};
}

void BrushRenderer::resize(VkExtent2D extent, VkFormat swapchainFormat) {
    if (extent.width == 0 || extent.height == 0) {
        throw std::runtime_error("Cannot create the canvas at zero resolution");
    }
    const bool formatChanged = swapchainFormat_ != swapchainFormat;
    if (captureEnabled_) {
        destroyCaptureBuffer();
    }
    destroyImageResources();
    createImageResources(extent);
    if (captureEnabled_) {
        createCaptureBuffer();
    }
    updateDescriptors();
    if (formatChanged) {
        destroyPipelines();
        createPipelines(swapchainFormat);
    }
}

void BrushRenderer::enableCapture() {
    if (captureEnabled_) {
        return;
    }
    VkFormatProperties formatProperties{};
    vkGetPhysicalDeviceFormatProperties(context_.physicalDevice(), kCanvasFormat,
                                        &formatProperties);
    if ((formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT) == 0) {
        throw std::runtime_error("GPU canvas format does not support transfer-source capture");
    }
    captureEnabled_ = true;
    destroyImageResources();
    createImageResources(extent_);
    updateDescriptors();
    createCaptureBuffer();
}

void BrushRenderer::createCaptureBuffer() {
    const VkDeviceSize size =
        static_cast<VkDeviceSize>(extent_.width) * extent_.height * sizeof(uint32_t);
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vkCheck(vkCreateBuffer(context_.device(), &bufferInfo, nullptr, &captureBuffer_.buffer),
            "vkCreateBuffer(capture)");

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(context_.device(), captureBuffer_.buffer, &requirements);
    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex =
        findMemoryType(requirements.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    vkCheck(vkAllocateMemory(context_.device(), &allocation, nullptr, &captureBuffer_.memory),
            "vkAllocateMemory(capture)");
    vkCheck(vkBindBufferMemory(context_.device(), captureBuffer_.buffer, captureBuffer_.memory, 0),
            "vkBindBufferMemory(capture)");
    vkCheck(vkMapMemory(context_.device(), captureBuffer_.memory, 0, VK_WHOLE_SIZE, 0,
                        &captureBuffer_.mapped),
            "vkMapMemory(capture)");
}

void BrushRenderer::destroyCaptureBuffer() noexcept {
    hasCaptureData_ = false;
    if (captureBuffer_.mapped != nullptr) {
        vkUnmapMemory(context_.device(), captureBuffer_.memory);
        captureBuffer_.mapped = nullptr;
    }
    if (captureBuffer_.buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(context_.device(), captureBuffer_.buffer, nullptr);
        captureBuffer_.buffer = VK_NULL_HANDLE;
    }
    if (captureBuffer_.memory != VK_NULL_HANDLE) {
        vkFreeMemory(context_.device(), captureBuffer_.memory, nullptr);
        captureBuffer_.memory = VK_NULL_HANDLE;
    }
}

void BrushRenderer::recordCapture(VkCommandBuffer commandBuffer) {
    if (!captureEnabled_ || captureBuffer_.buffer == VK_NULL_HANDLE) {
        throw std::runtime_error("GPU canvas capture was not enabled");
    }

    VkImageMemoryBarrier2 toTransfer{};
    toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    toTransfer.srcStageMask =
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    toTransfer.srcAccessMask =
        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    toTransfer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    toTransfer.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    toTransfer.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.image = images_[currentImage_].image;
    toTransfer.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkBufferMemoryBarrier2 reuseCaptureBuffer{};
    reuseCaptureBuffer.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    reuseCaptureBuffer.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    reuseCaptureBuffer.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    reuseCaptureBuffer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    reuseCaptureBuffer.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    reuseCaptureBuffer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    reuseCaptureBuffer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    reuseCaptureBuffer.buffer = captureBuffer_.buffer;
    reuseCaptureBuffer.offset = 0;
    reuseCaptureBuffer.size = VK_WHOLE_SIZE;
    VkDependencyInfo beforeCopy{};
    beforeCopy.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    beforeCopy.imageMemoryBarrierCount = 1;
    beforeCopy.pImageMemoryBarriers = &toTransfer;
    beforeCopy.bufferMemoryBarrierCount = 1;
    beforeCopy.pBufferMemoryBarriers = &reuseCaptureBuffer;
    vkCmdPipelineBarrier2(commandBuffer, &beforeCopy);

    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {extent_.width, extent_.height, 1};
    vkCmdCopyImageToBuffer(commandBuffer, images_[currentImage_].image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, captureBuffer_.buffer, 1,
                           &copy);

    VkImageMemoryBarrier2 toSampling{};
    toSampling.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    toSampling.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    toSampling.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    toSampling.dstStageMask =
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    toSampling.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    toSampling.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toSampling.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    toSampling.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toSampling.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toSampling.image = images_[currentImage_].image;
    toSampling.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    VkBufferMemoryBarrier2 toHost{};
    toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    toHost.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    toHost.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    toHost.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    toHost.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toHost.buffer = captureBuffer_.buffer;
    toHost.offset = 0;
    toHost.size = VK_WHOLE_SIZE;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &toSampling;
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &toHost;
    vkCmdPipelineBarrier2(commandBuffer, &dependency);
    hasCaptureData_ = true;
}

void BrushRenderer::writeCapturePpm(const std::string& path) const {
    if (!hasCaptureData_ || captureBuffer_.mapped == nullptr) {
        throw std::runtime_error("No GPU canvas frame was captured");
    }
    std::ofstream output(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
    if (!output) {
        throw std::runtime_error("Cannot open GPU capture file: " + path);
    }
    output << "P6\n" << extent_.width << ' ' << extent_.height << "\n255\n";
    const auto* pixels = static_cast<const uint8_t*>(captureBuffer_.mapped);
    const size_t pixelCount = static_cast<size_t>(extent_.width) * extent_.height;
    for (size_t i = 0; i < pixelCount; ++i) {
        output.put(static_cast<char>(pixels[i * 4]));
        output.put(static_cast<char>(pixels[i * 4 + 1]));
        output.put(static_cast<char>(pixels[i * 4 + 2]));
    }
    if (!output) {
        throw std::runtime_error("Failed while writing GPU capture file: " + path);
    }
}

void BrushRenderer::createImageResources(VkExtent2D extent) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(context_.physicalDevice(), &properties);
    if (extent.width == 0 || extent.height == 0 ||
        extent.width > properties.limits.maxImageDimension2D ||
        extent.height > properties.limits.maxImageDimension2D ||
        (static_cast<uint64_t>(extent.width) + 7) / 8 >
            properties.limits.maxComputeWorkGroupCount[0] ||
        (static_cast<uint64_t>(extent.height) + 7) / 8 >
            properties.limits.maxComputeWorkGroupCount[1]) {
        throw std::runtime_error("Canvas resolution exceeds this GPU's image or dispatch limits");
    }
    extent_ = extent;
    for (ImageResource& resource : images_) {
        VkImageCreateInfo imageInfo{};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = kCanvasFormat;
        imageInfo.extent = {extent.width, extent.height, 1};
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                          (captureEnabled_ ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        vkCheck(vkCreateImage(context_.device(), &imageInfo, nullptr, &resource.image),
                "vkCreateImage(canvas)");

        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(context_.device(), resource.image, &requirements);
        VkMemoryAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex =
            findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vkCheck(vkAllocateMemory(context_.device(), &allocation, nullptr, &resource.memory),
                "vkAllocateMemory(canvas)");
        vkCheck(vkBindImageMemory(context_.device(), resource.image, resource.memory, 0),
                "vkBindImageMemory(canvas)");

        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = resource.image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = kCanvasFormat;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCheck(vkCreateImageView(context_.device(), &viewInfo, nullptr, &resource.view),
                "vkCreateImageView(canvas)");
    }
    imageLayoutsInitialized_ = false;
    imageHasBeenUsed_[0] = false;
    imageHasBeenUsed_[1] = false;
    currentImage_ = 0;
    nextImage_ = 0;
    repeatedInitialized_ = false;
    processedSegments_ = 0;
}

void BrushRenderer::destroyImageResources() noexcept {
    const VkDevice device = context_.device();
    for (ImageResource& resource : images_) {
        if (resource.view != VK_NULL_HANDLE) {
            vkDestroyImageView(device, resource.view, nullptr);
            resource.view = VK_NULL_HANDLE;
        }
        if (resource.image != VK_NULL_HANDLE) {
            vkDestroyImage(device, resource.image, nullptr);
            resource.image = VK_NULL_HANDLE;
        }
        if (resource.memory != VK_NULL_HANDLE) {
            vkFreeMemory(device, resource.memory, nullptr);
            resource.memory = VK_NULL_HANDLE;
        }
    }
}

void BrushRenderer::createStrokeBuffers(VkDeviceSize segmentCapacity) {
    for (StrokeBuffer& strokeBuffer : strokeBuffers_) {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = sizeof(StrokeSegment) * segmentCapacity;
        bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        vkCheck(vkCreateBuffer(context_.device(), &bufferInfo, nullptr, &strokeBuffer.buffer),
                "vkCreateBuffer(strokes)");

        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(context_.device(), strokeBuffer.buffer, &requirements);
        VkMemoryAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex =
            findMemoryType(requirements.memoryTypeBits,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vkCheck(vkAllocateMemory(context_.device(), &allocation, nullptr, &strokeBuffer.memory),
                "vkAllocateMemory(strokes)");
        vkCheck(vkBindBufferMemory(context_.device(), strokeBuffer.buffer, strokeBuffer.memory, 0),
                "vkBindBufferMemory(strokes)");
        vkCheck(vkMapMemory(context_.device(), strokeBuffer.memory, 0, VK_WHOLE_SIZE, 0,
                            &strokeBuffer.mapped),
                "vkMapMemory(strokes)");
    }
    strokeBufferCapacity_ = segmentCapacity;
}

void BrushRenderer::destroyStrokeBuffers() noexcept {
    for (StrokeBuffer& strokeBuffer : strokeBuffers_) {
        if (strokeBuffer.mapped != nullptr) {
            vkUnmapMemory(context_.device(), strokeBuffer.memory);
            strokeBuffer.mapped = nullptr;
        }
        if (strokeBuffer.buffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(context_.device(), strokeBuffer.buffer, nullptr);
            strokeBuffer.buffer = VK_NULL_HANDLE;
        }
        if (strokeBuffer.memory != VK_NULL_HANDLE) {
            vkFreeMemory(context_.device(), strokeBuffer.memory, nullptr);
            strokeBuffer.memory = VK_NULL_HANDLE;
        }
    }
    strokeBufferCapacity_ = 0;
}

void BrushRenderer::ensureStrokeBufferCapacity(VkDeviceSize requiredSegments) {
    if (requiredSegments <= strokeBufferCapacity_) {
        return;
    }
    if (requiredSegments > maxStrokeSegments_) {
        throw std::runtime_error(
            "Stroke history exceeds this GPU's maxStorageBufferRange (" +
            std::to_string(maxStrokeSegments_) + " segments)");
    }

    VkDeviceSize capacity = std::max<VkDeviceSize>(strokeBufferCapacity_, 1);
    while (capacity < requiredSegments) {
        capacity = capacity > maxStrokeSegments_ / 2 ? maxStrokeSegments_ : capacity * 2;
    }

    vkCheck(vkDeviceWaitIdle(context_.device()), "vkDeviceWaitIdle(grow stroke buffer)");
    destroyStrokeBuffers();
    createStrokeBuffers(capacity);
    updateDescriptors();
}

void BrushRenderer::seedDemoStroke(uint32_t segmentCount) {
    if (segmentCount == 0) {
        return;
    }
    ensureStrokeBufferCapacity(segmentCount);
    strokeSegments_.clear();
    repeatedInitialized_ = false;
    processedSegments_ = 0;
    strokeSegments_.reserve(segmentCount);
    constexpr float kPi = 3.14159265358979323846F;
    for (uint32_t i = 0; i < segmentCount; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(segmentCount);
        const float t1 = static_cast<float>(i + 1) / static_cast<float>(segmentCount);
        const float x0 = -0.75F + 1.5F * t0;
        const float x1 = -0.75F + 1.5F * t1;
        const float y0 = 0.25F * std::sin(2.0F * kPi * t0);
        const float y1 = 0.25F * std::sin(2.0F * kPi * t1);
        strokeSegments_.push_back({{x0, y0, x1, y1}, brushRadius_, {0.0F, 0.0F, 0.0F}});
    }
}

void BrushRenderer::uploadStrokeSegments(uint32_t frameSlot) {
    if (frameSlot >= strokeBuffers_.size()) {
        throw std::runtime_error("Invalid frame slot for stroke data");
    }
    if (strokeSegments_.empty()) {
        return;
    }
    std::memcpy(strokeBuffers_[frameSlot].mapped, strokeSegments_.data(),
                strokeSegments_.size() * sizeof(StrokeSegment));
}

void BrushRenderer::createDescriptors() {
    const VkDevice device = context_.device();

    std::array<VkDescriptorSetLayoutBinding, 4> computeBindings{};
    computeBindings[0] = {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
                          VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    computeBindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                          VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    computeBindings[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                          VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    computeBindings[3] = {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                          VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo computeLayoutInfo{};
    computeLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    computeLayoutInfo.bindingCount = static_cast<uint32_t>(computeBindings.size());
    computeLayoutInfo.pBindings = computeBindings.data();
    vkCheck(vkCreateDescriptorSetLayout(device, &computeLayoutInfo, nullptr, &computeSetLayout_),
            "vkCreateDescriptorSetLayout(compute)");

    VkDescriptorSetLayoutBinding graphicsBinding{};
    graphicsBinding.binding = 0;
    graphicsBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    graphicsBinding.descriptorCount = 1;
    graphicsBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo graphicsLayoutInfo{};
    graphicsLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    graphicsLayoutInfo.bindingCount = 1;
    graphicsLayoutInfo.pBindings = &graphicsBinding;
    vkCheck(vkCreateDescriptorSetLayout(device, &graphicsLayoutInfo, nullptr,
                                        &graphicsSetLayout_),
            "vkCreateDescriptorSetLayout(graphics)");

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pushRange.offset = 0;
    pushRange.size = sizeof(PushConstants);
    VkPipelineLayoutCreateInfo computePipelineLayoutInfo{};
    computePipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    computePipelineLayoutInfo.setLayoutCount = 1;
    computePipelineLayoutInfo.pSetLayouts = &computeSetLayout_;
    computePipelineLayoutInfo.pushConstantRangeCount = 1;
    computePipelineLayoutInfo.pPushConstantRanges = &pushRange;
    vkCheck(vkCreatePipelineLayout(device, &computePipelineLayoutInfo, nullptr,
                                   &computePipelineLayout_),
            "vkCreatePipelineLayout(compute)");

    VkPipelineLayoutCreateInfo graphicsPipelineLayoutInfo{};
    graphicsPipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    graphicsPipelineLayoutInfo.setLayoutCount = 1;
    graphicsPipelineLayoutInfo.pSetLayouts = &graphicsSetLayout_;
    vkCheck(vkCreatePipelineLayout(device, &graphicsPipelineLayoutInfo, nullptr,
                                   &graphicsPipelineLayout_),
            "vkCreatePipelineLayout(graphics)");

    const std::array<VkDescriptorPoolSize, 3> poolSizes = {{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 + kFramesInFlight * 4},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kFramesInFlight * 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kFramesInFlight * 2},
    }};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = kFramesInFlight * 2 + 2;
    poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
    poolInfo.pPoolSizes = poolSizes.data();
    vkCheck(vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool_),
            "vkCreateDescriptorPool");

    std::array<VkDescriptorSetLayout, kFramesInFlight * 2> computeLayouts{};
    computeLayouts.fill(computeSetLayout_);
    VkDescriptorSetAllocateInfo computeSetInfo{};
    computeSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    computeSetInfo.descriptorPool = descriptorPool_;
    computeSetInfo.descriptorSetCount = static_cast<uint32_t>(computeLayouts.size());
    computeSetInfo.pSetLayouts = computeLayouts.data();
    vkCheck(vkAllocateDescriptorSets(device, &computeSetInfo, computeSets_.data()),
            "vkAllocateDescriptorSets(compute)");

    const std::array<VkDescriptorSetLayout, 2> graphicsLayouts = {
        graphicsSetLayout_, graphicsSetLayout_};
    VkDescriptorSetAllocateInfo graphicsSetInfo{};
    graphicsSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    graphicsSetInfo.descriptorPool = descriptorPool_;
    graphicsSetInfo.descriptorSetCount = static_cast<uint32_t>(graphicsLayouts.size());
    graphicsSetInfo.pSetLayouts = graphicsLayouts.data();
    vkCheck(vkAllocateDescriptorSets(device, &graphicsSetInfo, graphicsSets_.data()),
            "vkAllocateDescriptorSets(graphics)");

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.maxLod = 0.0F;
    vkCheck(vkCreateSampler(device, &samplerInfo, nullptr, &sampler_), "vkCreateSampler");
}

void BrushRenderer::updateDescriptors() {
    for (uint32_t frame = 0; frame < kFramesInFlight; ++frame) {
        for (uint32_t output = 0; output < 2; ++output) {
            const uint32_t setIndex = frame * 2 + output;
            VkDescriptorImageInfo destinationInfo{VK_NULL_HANDLE, images_[output].view,
                                                  VK_IMAGE_LAYOUT_GENERAL};
            VkDescriptorBufferInfo strokeInfo{
                strokeBuffers_[frame].buffer, 0, sizeof(StrokeSegment) * strokeBufferCapacity_};
            VkDescriptorImageInfo sourceInfo{sampler_, sourceImage_.view,
                                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo previousInfo{sampler_, images_[1 - output].view,
                                               VK_IMAGE_LAYOUT_GENERAL};
            std::array<VkWriteDescriptorSet, 4> computeWrites{};
            computeWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            computeWrites[0].dstSet = computeSets_[setIndex];
            computeWrites[0].dstBinding = 0;
            computeWrites[0].descriptorCount = 1;
            computeWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            computeWrites[0].pImageInfo = &destinationInfo;
            computeWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            computeWrites[1].dstSet = computeSets_[setIndex];
            computeWrites[1].dstBinding = 1;
            computeWrites[1].descriptorCount = 1;
            computeWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            computeWrites[1].pBufferInfo = &strokeInfo;
            computeWrites[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            computeWrites[2].dstSet = computeSets_[setIndex];
            computeWrites[2].dstBinding = 2;
            computeWrites[2].descriptorCount = 1;
            computeWrites[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            computeWrites[2].pImageInfo = &sourceInfo;
            computeWrites[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            computeWrites[3].dstSet = computeSets_[setIndex];
            computeWrites[3].dstBinding = 3;
            computeWrites[3].descriptorCount = 1;
            computeWrites[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            computeWrites[3].pImageInfo = &previousInfo;
            vkUpdateDescriptorSets(context_.device(),
                                   static_cast<uint32_t>(computeWrites.size()),
                                   computeWrites.data(), 0, nullptr);
        }
    }

    for (uint32_t output = 0; output < 2; ++output) {
        VkDescriptorImageInfo canvasInfo{sampler_, images_[output].view,
                                         VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet graphicsWrite{};
        graphicsWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        graphicsWrite.dstSet = graphicsSets_[output];
        graphicsWrite.dstBinding = 0;
        graphicsWrite.descriptorCount = 1;
        graphicsWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        graphicsWrite.pImageInfo = &canvasInfo;
        vkUpdateDescriptorSets(context_.device(), 1, &graphicsWrite, 0, nullptr);
    }
}

void BrushRenderer::createPipelines(VkFormat swapchainFormat) {
    const VkDevice device = context_.device();
    VkShaderModule computeShader = VK_NULL_HANDLE;
    VkShaderModule vertexShader = VK_NULL_HANDLE;
    VkShaderModule fragmentShader = VK_NULL_HANDLE;
    try {
        computeShader = createShaderModule(device, "marble.comp.spv");
        VkPipelineShaderStageCreateInfo computeStage{};
        computeStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        computeStage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        computeStage.module = computeShader;
        computeStage.pName = "main";
        VkComputePipelineCreateInfo computeInfo{};
        computeInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        computeInfo.stage = computeStage;
        computeInfo.layout = computePipelineLayout_;
        vkCheck(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &computeInfo, nullptr,
                                         &computePipeline_),
                "vkCreateComputePipelines");

        vertexShader = createShaderModule(device, "fullscreen.vert.spv");
        fragmentShader = createShaderModule(device, "fullscreen.frag.spv");
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertexShader;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragmentShader;
        stages[1].pName = "main";

        VkPipelineVertexInputStateCreateInfo vertexInput{};
        vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{};
        viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rasterization{};
        rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterization.polygonMode = VK_POLYGON_MODE_FILL;
        rasterization.cullMode = VK_CULL_MODE_NONE;
        rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterization.lineWidth = 1.0F;
        VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blendAttachment{};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{};
        blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        blend.attachmentCount = 1;
        blend.pAttachments = &blendAttachment;
        const std::array<VkDynamicState, 2> dynamicStates = {
            VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{};
        dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
        dynamic.pDynamicStates = dynamicStates.data();
        VkPipelineRenderingCreateInfo rendering{};
        rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachmentFormats = &swapchainFormat;
        VkGraphicsPipelineCreateInfo graphicsInfo{};
        graphicsInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        graphicsInfo.pNext = &rendering;
        graphicsInfo.stageCount = static_cast<uint32_t>(stages.size());
        graphicsInfo.pStages = stages.data();
        graphicsInfo.pVertexInputState = &vertexInput;
        graphicsInfo.pInputAssemblyState = &inputAssembly;
        graphicsInfo.pViewportState = &viewport;
        graphicsInfo.pRasterizationState = &rasterization;
        graphicsInfo.pMultisampleState = &multisample;
        graphicsInfo.pColorBlendState = &blend;
        graphicsInfo.pDynamicState = &dynamic;
        graphicsInfo.layout = graphicsPipelineLayout_;
        vkCheck(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &graphicsInfo, nullptr,
                                          &graphicsPipeline_),
                "vkCreateGraphicsPipelines");
        swapchainFormat_ = swapchainFormat;
    } catch (...) {
        if (computeShader != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device, computeShader, nullptr);
        }
        if (vertexShader != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device, vertexShader, nullptr);
        }
        if (fragmentShader != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device, fragmentShader, nullptr);
        }
        throw;
    }
    vkDestroyShaderModule(device, computeShader, nullptr);
    vkDestroyShaderModule(device, vertexShader, nullptr);
    vkDestroyShaderModule(device, fragmentShader, nullptr);
}

void BrushRenderer::destroyPipelines() noexcept {
    if (computePipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(context_.device(), computePipeline_, nullptr);
        computePipeline_ = VK_NULL_HANDLE;
    }
    if (graphicsPipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(context_.device(), graphicsPipeline_, nullptr);
        graphicsPipeline_ = VK_NULL_HANDLE;
    }
}

void BrushRenderer::compute(VkCommandBuffer commandBuffer, const BrushInput& input,
                            uint32_t frameSlot, VkQueryPool timestampPool, uint32_t queryBase) {
    if (frameSlot >= kFramesInFlight) {
        throw std::runtime_error("Invalid frame slot for Mixwell stroke data");
    }
    if (input.reset) {
        strokeSegments_.clear();
        nextImage_ = 0;
        repeatedInitialized_ = false;
        processedSegments_ = 0;
    }
    if (input.strokeActive) {
        const float minimumDimension =
            static_cast<float>(std::min(extent_.width, extent_.height));
        const float scale = 2.0F / minimumDimension;
        StrokeSegment segment{{
            (input.fromX - 0.5F * static_cast<float>(extent_.width)) * scale,
            (input.fromY - 0.5F * static_cast<float>(extent_.height)) * scale,
            (input.toX - 0.5F * static_cast<float>(extent_.width)) * scale,
            (input.toY - 0.5F * static_cast<float>(extent_.height)) * scale,
        }, brushRadius_, {0.0F, 0.0F, 0.0F}};
        const float dx = segment.coordinates[2] - segment.coordinates[0];
        const float dy = segment.coordinates[3] - segment.coordinates[1];
        if (dx * dx + dy * dy > 1e-10F) {
            // Bound each segment so the shader's minimum integration step can
            // cover it well before the 1024-iteration safety guard.
            const float maxLength = 512.0F * kAdaptiveStepScale * brushRadius_;
            const auto pieces = static_cast<uint32_t>(std::ceil(std::sqrt(dx * dx + dy * dy) /
                                                                maxLength));
            ensureStrokeBufferCapacity(strokeSegments_.size() + pieces);
            for (uint32_t i = 0; i < pieces; ++i) {
                const float t0 = static_cast<float>(i) / static_cast<float>(pieces);
                const float t1 = static_cast<float>(i + 1) / static_cast<float>(pieces);
                strokeSegments_.push_back({{
                    segment.coordinates[0] + dx * t0,
                    segment.coordinates[1] + dy * t0,
                    segment.coordinates[0] + dx * t1,
                    segment.coordinates[1] + dy * t1,
                }, brushRadius_, {0.0F, 0.0F, 0.0F}});
            }
        }
    }
    uploadStrokeSegments(frameSlot);

    if (!imageLayoutsInitialized_) {
        std::vector<VkImageMemoryBarrier2> barriers;
        barriers.reserve(images_.size());
        for (const ImageResource& resource : images_) {
            barriers.push_back(imageBarrier(resource.image, VK_PIPELINE_STAGE_2_NONE, 0,
                                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                            VK_IMAGE_LAYOUT_UNDEFINED,
                                            VK_IMAGE_LAYOUT_GENERAL));
        }
        pipelineBarrier(commandBuffer, barriers);
        imageLayoutsInitialized_ = true;
    }

    if (timestampPool != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                             timestampPool, queryBase);
    }
    auto dispatch = [&](uint32_t count, uint32_t offset, bool previous) {
        const uint32_t output = nextImage_;
        if (imageHasBeenUsed_[output]) {
            const VkImageMemoryBarrier2 reuse = imageBarrier(
                images_[output].image,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            pipelineBarrier(commandBuffer, {reuse});
        }

        const PushConstants constants{{static_cast<float>(extent_.width),
                                       static_cast<float>(extent_.height)},
                                      useSourceImage_ ? 1U : 0U,
                                      BrushRenderer::kAdaptiveStepScale, count,
                                      eulerBaseline_ ? 1U : 0U, offset, previous ? 1U : 0U};
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, computePipeline_);
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                computePipelineLayout_, 0, 1,
                                &computeSets_[frameSlot * 2 + output], 0, nullptr);
        vkCmdPushConstants(commandBuffer, computePipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                           sizeof(constants), &constants);
        vkCmdDispatch(commandBuffer, (extent_.width + 7) / 8, (extent_.height + 7) / 8, 1);
        const VkImageMemoryBarrier2 readyForSampling = imageBarrier(
            images_[output].image, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        pipelineBarrier(commandBuffer, {readyForSampling});

        imageHasBeenUsed_[output] = true;
        currentImage_ = output;
        nextImage_ = 1 - output;
    };

    if (repeatedResampling_) {
        if (!repeatedInitialized_) {
            dispatch(0, 0, false);
            repeatedInitialized_ = true;
        }
        while (processedSegments_ < strokeSegments_.size()) {
            dispatch(1, static_cast<uint32_t>(processedSegments_), true);
            ++processedSegments_;
        }
    } else {
        dispatch(static_cast<uint32_t>(strokeSegments_.size()), 0, false);
    }
    if (timestampPool != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                             timestampPool, queryBase + 1);
    }
}

void BrushRenderer::draw(VkCommandBuffer commandBuffer, VkExtent2D extent) const {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline_);
    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            graphicsPipelineLayout_, 0, 1, &graphicsSets_[currentImage_], 0,
                            nullptr);
    VkViewport viewport{};
    viewport.width = static_cast<float>(extent.width);
    viewport.height = static_cast<float>(extent.height);
    viewport.minDepth = 0.0F;
    viewport.maxDepth = 1.0F;
    VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    vkCmdDraw(commandBuffer, 3, 1, 0, 0);
}

uint32_t BrushRenderer::findMemoryType(uint32_t typeBits,
                                      VkMemoryPropertyFlags properties) const {
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    vkGetPhysicalDeviceMemoryProperties(context_.physicalDevice(), &memoryProperties);
    for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i) {
        if ((typeBits & (1U << i)) != 0 &&
            (memoryProperties.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    throw std::runtime_error("No compatible Vulkan memory type for canvas image");
}

void BrushRenderer::destroy() noexcept {
    destroyPipelines();
    const VkDevice device = context_.device();
    destroyCaptureBuffer();
    if (graphicsPipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, graphicsPipelineLayout_, nullptr);
        graphicsPipelineLayout_ = VK_NULL_HANDLE;
    }
    if (computePipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, computePipelineLayout_, nullptr);
        computePipelineLayout_ = VK_NULL_HANDLE;
    }
    if (descriptorPool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, descriptorPool_, nullptr);
        descriptorPool_ = VK_NULL_HANDLE;
    }
    if (graphicsSetLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device, graphicsSetLayout_, nullptr);
        graphicsSetLayout_ = VK_NULL_HANDLE;
    }
    if (computeSetLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device, computeSetLayout_, nullptr);
        computeSetLayout_ = VK_NULL_HANDLE;
    }
    if (sampler_ != VK_NULL_HANDLE) {
        vkDestroySampler(device, sampler_, nullptr);
        sampler_ = VK_NULL_HANDLE;
    }
    destroyStrokeBuffers();
    destroyImageResources();
    destroySourceImage();
}
