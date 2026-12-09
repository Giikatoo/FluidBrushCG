#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class VulkanContext;

struct BrushInput {
    float fromX = 0.0F;
    float fromY = 0.0F;
    float toX = 0.0F;
    float toY = 0.0F;
    bool strokeActive = false;
    bool reset = false;
};

class BrushRenderer {
public:
    static constexpr float kBrushEpsilon = 0.07F;
    static constexpr float kMinBrushRadius = 0.02F;
    static constexpr float kMaxBrushRadius = 0.22F;
    static constexpr float kAdaptiveStepScale = 0.1F;
    static constexpr float kLocalizationGamma = 10.0F;

    BrushRenderer(const VulkanContext& context, VkExtent2D extent, VkFormat swapchainFormat,
                  const std::string& sourceImage = {});
    ~BrushRenderer();

    BrushRenderer(const BrushRenderer&) = delete;
    BrushRenderer& operator=(const BrushRenderer&) = delete;

    void resize(VkExtent2D extent, VkFormat swapchainFormat);
    void enableCapture();
    void recordCapture(VkCommandBuffer commandBuffer);
    void writeCapturePpm(const std::string& path) const;
    void setEulerBaseline(bool enabled) { eulerBaseline_ = enabled; }
    void setRepeatedResampling(bool enabled);
    void setBrushRadius(float radius) { brushRadius_ = radius; }
    VkExtent2D extent() const { return extent_; }
    void seedDemoStroke(uint32_t segmentCount);
    uint32_t segmentCount() const { return static_cast<uint32_t>(strokeSegments_.size()); }
    void compute(VkCommandBuffer commandBuffer, const BrushInput& input, uint32_t frameSlot,
                 VkQueryPool timestampPool, uint32_t queryBase);
    void draw(VkCommandBuffer commandBuffer, VkExtent2D extent) const;

private:
    static constexpr uint32_t kFramesInFlight = 2;
    static constexpr VkDeviceSize kInitialStrokeBufferCapacity = 128;

    struct ImageResource {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };

    struct alignas(8) PushConstants {
        float resolution[2];
        uint32_t useSourceImage;
        float alpha;
        uint32_t segmentCount;
        uint32_t integratorMode;
        uint32_t segmentOffset;
        uint32_t resamplePrevious;
    };

    struct alignas(16) StrokeSegment {
        float coordinates[4];
        float epsilon;
        float padding[3];
    };

    struct StrokeBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
    };
    struct CaptureBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
    };
    static_assert(sizeof(PushConstants) == 32);
    static_assert(sizeof(StrokeSegment) == 32);

    void createImageResources(VkExtent2D extent);
    void destroyImageResources() noexcept;
    void createSourceImage(const std::string& path);
    void destroySourceImage() noexcept;
    void createStrokeBuffers(VkDeviceSize segmentCapacity);
    void destroyStrokeBuffers() noexcept;
    void createCaptureBuffer();
    void destroyCaptureBuffer() noexcept;
    void ensureStrokeBufferCapacity(VkDeviceSize requiredSegments);
    void uploadStrokeSegments(uint32_t frameSlot);
    void createDescriptors();
    void updateDescriptors();
    void createPipelines(VkFormat swapchainFormat);
    void destroyPipelines() noexcept;
    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags properties) const;
    void destroy() noexcept;

    const VulkanContext& context_;
    VkExtent2D extent_{};
    std::array<ImageResource, 2> images_{};
    ImageResource sourceImage_{};
    bool useSourceImage_ = false;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout computeSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout graphicsSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout computePipelineLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout graphicsPipelineLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kFramesInFlight * 2> computeSets_{};
    std::array<VkDescriptorSet, 2> graphicsSets_{};
    VkPipeline computePipeline_ = VK_NULL_HANDLE;
    VkPipeline graphicsPipeline_ = VK_NULL_HANDLE;
    VkFormat swapchainFormat_ = VK_FORMAT_UNDEFINED;
    std::array<StrokeBuffer, kFramesInFlight> strokeBuffers_{};
    CaptureBuffer captureBuffer_{};
    std::vector<StrokeSegment> strokeSegments_;
    VkDeviceSize strokeBufferCapacity_ = 0;
    VkDeviceSize maxStrokeSegments_ = 0;
    bool imageLayoutsInitialized_ = false;
    float brushRadius_ = kBrushEpsilon;
    bool eulerBaseline_ = false;
    bool repeatedResampling_ = false;
    bool repeatedInitialized_ = false;
    std::size_t processedSegments_ = 0;
    bool captureEnabled_ = false;
    bool hasCaptureData_ = false;
    bool imageHasBeenUsed_[2] = {false, false};
    uint32_t currentImage_ = 0;
    uint32_t nextImage_ = 0;
};
