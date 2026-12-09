#pragma once

#include "brush/BrushRenderer.h"
#include "app/Window.h"
#include "vulkan/Swapchain.h"
#include "vulkan/VulkanContext.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

struct ApplicationOptions {
    // Stop after this many presented frames; 0 runs until the window closes.
    uint64_t maxFrames = 0;
    uint32_t canvasWidth = 0;
    uint32_t canvasHeight = 0;
    uint32_t demoSegmentCount = 0;
    uint32_t warmupFrames = 30;
    float brushRadius = BrushRenderer::kBrushEpsilon;
    bool validation = false;
    bool eulerBaseline = false;
    bool noVsync = false;
    bool repeatedResampling = false;
    std::string profileCsv;
    std::string capturePpm;
    std::string sourceImage;
};

// Owns the window, Vulkan context, swapchain, and per-frame synchronization, and
// runs the frame loop and records the procedural canvas and brush passes.
class Application {
public:
    explicit Application(const ApplicationOptions& options);
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    void run();

private:
    static constexpr uint32_t kFramesInFlight = 2;

    struct FrameResources {
        VkCommandPool commandPool = VK_NULL_HANDLE;
        VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
        VkSemaphore imageAvailable = VK_NULL_HANDLE;
        VkFence inFlight = VK_NULL_HANDLE;
        bool timingPending = false;
        uint64_t frameSerial = 0;
        uint32_t queryBase = 0;
        uint32_t segmentCount = 0;
        float brushRadius = 0.0F;
        VkExtent2D canvasExtent{};
    };

    void createFrameResources();
    void createRenderFinishedSemaphores();
    void destroyRenderFinishedSemaphores() noexcept;
    void destroyFrameResources() noexcept;
    void createProfileResources();
    void collectProfileFrame(FrameResources& frame);
    void finalizeProfile();
    void destroyProfileResources() noexcept;

    // Returns false when nothing was presented (minimized window or stale swapchain).
    bool drawFrame();
    void updateBrushInput();
    void updateWindowTitle();
    void recordCommands(VkCommandBuffer commandBuffer, uint32_t imageIndex);
    bool recreateSwapchain();

    ApplicationOptions options_;
    Window window_;
    VulkanContext context_;
    Swapchain swapchain_;
    BrushRenderer renderer_;

    std::array<FrameResources, kFramesInFlight> frames_{};
    // One per swapchain image: presentation may still hold the semaphore after the
    // frame's fence signals, so it cannot be tied to the frame-in-flight index.
    std::vector<VkSemaphore> renderFinished_;
    VkQueryPool timestampQueryPool_ = VK_NULL_HANDLE;
    uint32_t timestampValidBits_ = 0;
    double timestampPeriodNanoseconds_ = 0.0;
    std::ofstream profileStream_;
    std::vector<double> computeProfileSamples_;
    std::vector<double> graphicsProfileSamples_;
    uint64_t submittedFrameCount_ = 0;
    bool profileFinalized_ = false;
    std::chrono::steady_clock::time_point titleUpdatedAt_ = std::chrono::steady_clock::now();
    uint32_t titleFrameCount_ = 0;
    uint32_t titleGpuSampleCount_ = 0;
    double titleGpuMilliseconds_ = 0.0;
    uint32_t frameIndex_ = 0;
    BrushInput brushInput_{};
    float previousCursorX_ = 0.0F;
    float previousCursorY_ = 0.0F;
    bool wasMouseDown_ = false;
    bool wasResetKeyDown_ = false;
    bool wasSmallerKeyDown_ = false;
    bool wasLargerKeyDown_ = false;
};
