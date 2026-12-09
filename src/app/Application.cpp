#include "app/Application.h"

#include "vulkan/VulkanCheck.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <limits>

namespace {

constexpr int kInitialWidth = 1280;
constexpr int kInitialHeight = 720;
constexpr float kBrushRadiusStep = 0.05F;

// Linear values; the sRGB swapchain format encodes them on write.
constexpr VkClearColorValue kClearColor = {{0.02F, 0.03F, 0.05F, 1.0F}};

VkExtent2D initialCanvasExtent(const ApplicationOptions& options, VkExtent2D windowExtent) {
    if (options.canvasWidth != 0 && options.canvasHeight != 0) {
        return {options.canvasWidth, options.canvasHeight};
    }
    return windowExtent;
}

double timestampDeltaMilliseconds(uint64_t start, uint64_t end, uint32_t validBits,
                                  double periodNanoseconds) {
    const uint64_t mask = validBits >= 64 ? std::numeric_limits<uint64_t>::max()
                                          : ((uint64_t{1} << validBits) - 1);
    const uint64_t ticks = (end - start) & mask;
    return static_cast<double>(ticks) * periodNanoseconds / 1'000'000.0;
}

double percentile(std::vector<double> values, double fraction) {
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const double position = fraction * static_cast<double>(values.size() - 1);
    const size_t lower = static_cast<size_t>(std::floor(position));
    const size_t upper = std::min(lower + 1, values.size() - 1);
    const double blend = position - static_cast<double>(lower);
    return values[lower] * (1.0 - blend) + values[upper] * blend;
}

VkImageMemoryBarrier2 colorImageBarrier(VkImage image, VkImageLayout oldLayout,
                                        VkImageLayout newLayout,
                                        VkPipelineStageFlags2 srcStage,
                                        VkAccessFlags2 srcAccess,
                                        VkPipelineStageFlags2 dstStage,
                                        VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return barrier;
}

void cmdImageBarrier(VkCommandBuffer commandBuffer, const VkImageMemoryBarrier2& barrier) {
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer, &dependency);
}

}  // namespace

Application::Application(const ApplicationOptions& options)
    : options_(options),
      window_(kInitialWidth, kInitialHeight, "FluidBrushCG"),
      context_(window_, options.validation),
      swapchain_(context_, window_, options.noVsync),
      renderer_(context_, initialCanvasExtent(options, swapchain_.extent()),
                swapchain_.format(), options.sourceImage) {
    try {
        createFrameResources();
        createRenderFinishedSemaphores();
        renderer_.setBrushRadius(options_.brushRadius);
        renderer_.seedDemoStroke(options_.demoSegmentCount);
        renderer_.setEulerBaseline(options_.eulerBaseline);
        renderer_.setRepeatedResampling(options_.repeatedResampling);
        if (!options_.capturePpm.empty()) {
            renderer_.enableCapture();
        }
        createProfileResources();
    } catch (...) {
        destroyProfileResources();
        destroyRenderFinishedSemaphores();
        destroyFrameResources();
        throw;
    }

    const VkExtent2D canvas = renderer_.extent();
    std::printf("GPU: %s\nValidation: %s\nPresent mode: %s\n"
                "Swapchain: %ux%u, Canvas: %ux%u, %u images\n",
                context_.deviceName().c_str(), context_.validationEnabled() ? "on" : "off",
                swapchain_.presentMode() == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate" : "fifo",
                swapchain_.extent().width, swapchain_.extent().height, canvas.width, canvas.height,
                swapchain_.imageCount());
    std::printf("Brush mode: %s\n", options_.repeatedResampling
                    ? "experimental repeated resampling" : "reverse composition");
    std::puts("Controls: left drag draws; [ and ] change brush size; R resets; Esc quits.");
    window_.setTitle("FluidBrushCG | Brush size: loading | FPS: -- | GPU compute: --");
}

Application::~Application() {
    vkDeviceWaitIdle(context_.device());
    destroyProfileResources();
    destroyRenderFinishedSemaphores();
    destroyFrameResources();
}

void Application::run() {
    uint64_t presented = 0;
    while (!window_.shouldClose()) {
        window_.pollEvents();
        if (window_.isKeyPressed(GLFW_KEY_ESCAPE)) {
            window_.requestClose();
        }
        if (drawFrame()) {
            ++presented;
            ++titleFrameCount_;
            updateWindowTitle();
            if (options_.maxFrames != 0 && presented >= options_.maxFrames) {
                break;
            }
        }
    }
    vkCheck(vkDeviceWaitIdle(context_.device()), "vkDeviceWaitIdle(shutdown)");
    for (FrameResources& frame : frames_) {
        collectProfileFrame(frame);
    }
    finalizeProfile();
    if (!options_.capturePpm.empty()) {
        renderer_.writeCapturePpm(options_.capturePpm);
    }
}

void Application::createFrameResources() {
    const VkDevice device = context_.device();
    for (FrameResources& frame : frames_) {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        poolInfo.queueFamilyIndex = context_.queueFamily();
        vkCheck(vkCreateCommandPool(device, &poolInfo, nullptr, &frame.commandPool),
                "vkCreateCommandPool");

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = frame.commandPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        vkCheck(vkAllocateCommandBuffers(device, &allocInfo, &frame.commandBuffer),
                "vkAllocateCommandBuffers");

        VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        vkCheck(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &frame.imageAvailable),
                "vkCreateSemaphore");

        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;  // First frame must not block.
        vkCheck(vkCreateFence(device, &fenceInfo, nullptr, &frame.inFlight), "vkCreateFence");
    }
}

void Application::createRenderFinishedSemaphores() {
    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (uint32_t i = 0; i < swapchain_.imageCount(); ++i) {
        VkSemaphore semaphore = VK_NULL_HANDLE;
        vkCheck(vkCreateSemaphore(context_.device(), &semaphoreInfo, nullptr, &semaphore),
                "vkCreateSemaphore");
        renderFinished_.push_back(semaphore);
    }
}

void Application::destroyRenderFinishedSemaphores() noexcept {
    for (VkSemaphore semaphore : renderFinished_) {
        vkDestroySemaphore(context_.device(), semaphore, nullptr);
    }
    renderFinished_.clear();
}

void Application::destroyFrameResources() noexcept {
    const VkDevice device = context_.device();
    for (FrameResources& frame : frames_) {
        vkDestroyFence(device, frame.inFlight, nullptr);
        vkDestroySemaphore(device, frame.imageAvailable, nullptr);
        // Destroying the pool also frees its command buffer.
        vkDestroyCommandPool(device, frame.commandPool, nullptr);
        frame = {};
    }
}

void Application::createProfileResources() {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(context_.physicalDevice(), &properties);
    timestampPeriodNanoseconds_ = properties.limits.timestampPeriod;

    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(context_.physicalDevice(), &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(context_.physicalDevice(), &familyCount,
                                             families.data());
    if (context_.queueFamily() >= families.size()) {
        throw std::runtime_error("Selected Vulkan queue family is unavailable for timing");
    }
    timestampValidBits_ = families[context_.queueFamily()].timestampValidBits;
    if (properties.limits.timestampComputeAndGraphics != VK_TRUE || timestampValidBits_ == 0) {
        if (!options_.profileCsv.empty()) {
            throw std::runtime_error("Selected Vulkan queue does not support GPU timestamps");
        }
        std::fprintf(stderr, "GPU timestamp queries are unavailable; GPU time will show N/A.\n");
        return;
    }

    VkQueryPoolCreateInfo queryInfo{};
    queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
    queryInfo.queryCount = kFramesInFlight * 4;
    vkCheck(vkCreateQueryPool(context_.device(), &queryInfo, nullptr, &timestampQueryPool_),
            "vkCreateQueryPool(timestamps)");

    if (options_.profileCsv.empty()) {
        return;
    }
    profileStream_.open(std::filesystem::u8path(options_.profileCsv),
                        std::ios::out | std::ios::trunc);
    if (!profileStream_) {
        throw std::runtime_error("Cannot open profile CSV: " + options_.profileCsv);
    }
    profileStream_ << "# gpu=" << properties.deviceName << '\n'
                   << "# vendor_id=" << properties.vendorID << '\n'
                   << "# device_id=" << properties.deviceID << '\n'
                   << "# driver_version=" << properties.driverVersion << '\n'
                   << "# present_mode="
                   << (swapchain_.presentMode() == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate"
                                                                                 : "fifo")
                   << '\n'
                   << "# validation=" << (context_.validationEnabled() ? "on" : "off") << '\n'
                   << "# timestamp_period_ns=" << timestampPeriodNanoseconds_ << '\n'
                   << "# warmup_frames=" << options_.warmupFrames << '\n'
                   << "# initial_epsilon=" << options_.brushRadius << '\n'
                   << "# adaptive_alpha=" << BrushRenderer::kAdaptiveStepScale << '\n'
                   << "# localization_gamma=" << BrushRenderer::kLocalizationGamma << '\n'
                   << "# integrator="
                   << (options_.eulerBaseline ? "adaptive_euler_baseline" : "adaptive_midpoint")
                   << '\n'
                   << "frame,canvas_width,canvas_height,stroke_segments,brush_radius,compute_ms,"
                      "graphics_fragment_ms\n";
}

void Application::collectProfileFrame(FrameResources& frame) {
    if (timestampQueryPool_ == VK_NULL_HANDLE || !frame.timingPending) {
        return;
    }
    std::array<uint64_t, 4> timestamps{};
    vkCheck(vkGetQueryPoolResults(context_.device(), timestampQueryPool_, frame.queryBase, 4,
                                  sizeof(timestamps), timestamps.data(), sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT),
            "vkGetQueryPoolResults(timestamps)");
    const double computeMilliseconds =
        timestampDeltaMilliseconds(timestamps[0], timestamps[1], timestampValidBits_,
                                   timestampPeriodNanoseconds_);
    const double graphicsMilliseconds =
        timestampDeltaMilliseconds(timestamps[2], timestamps[3], timestampValidBits_,
                                   timestampPeriodNanoseconds_);

    titleGpuMilliseconds_ += computeMilliseconds;
    ++titleGpuSampleCount_;
    if (!options_.profileCsv.empty() && frame.frameSerial >= options_.warmupFrames) {
        profileStream_ << frame.frameSerial << ',' << frame.canvasExtent.width << ','
                       << frame.canvasExtent.height << ',' << frame.segmentCount << ','
                       << frame.brushRadius << ','
                       << std::fixed << std::setprecision(6) << computeMilliseconds << ','
                       << graphicsMilliseconds << '\n';
        computeProfileSamples_.push_back(computeMilliseconds);
        graphicsProfileSamples_.push_back(graphicsMilliseconds);
    }
    frame.timingPending = false;
}

void Application::finalizeProfile() {
    if (options_.profileCsv.empty() || timestampQueryPool_ == VK_NULL_HANDLE || profileFinalized_) {
        return;
    }
    profileStream_ << "# measured_frames=" << computeProfileSamples_.size() << '\n';
    if (!computeProfileSamples_.empty()) {
        profileStream_ << "# compute_median_ms="
                       << percentile(computeProfileSamples_, 0.5) << '\n'
                       << "# compute_iqr_ms="
                       << percentile(computeProfileSamples_, 0.75) -
                              percentile(computeProfileSamples_, 0.25)
                       << '\n'
                       << "# graphics_fragment_median_ms="
                       << percentile(graphicsProfileSamples_, 0.5) << '\n'
                       << "# graphics_fragment_iqr_ms="
                       << percentile(graphicsProfileSamples_, 0.75) -
                              percentile(graphicsProfileSamples_, 0.25)
                       << '\n';
    }
    profileStream_.flush();
    if (!profileStream_) {
        throw std::runtime_error("Failed while writing profile CSV: " + options_.profileCsv);
    }
    profileFinalized_ = true;
}

void Application::destroyProfileResources() noexcept {
    profileStream_.close();
    if (timestampQueryPool_ != VK_NULL_HANDLE) {
        vkDestroyQueryPool(context_.device(), timestampQueryPool_, nullptr);
        timestampQueryPool_ = VK_NULL_HANDLE;
    }
}

bool Application::drawFrame() {
    const VkExtent2D framebuffer = window_.framebufferExtent();
    if (framebuffer.width == 0 || framebuffer.height == 0) {
        wasMouseDown_ = false;
        window_.waitEvents();  // Minimized: sleep until the window changes.
        return false;
    }
    if (window_.consumeResized() && !recreateSwapchain()) {
        return false;
    }

    const VkDevice device = context_.device();
    FrameResources& frame = frames_[frameIndex_];
    vkCheck(vkWaitForFences(device, 1, &frame.inFlight, VK_TRUE, UINT64_MAX), "vkWaitForFences");
    collectProfileFrame(frame);

    uint32_t imageIndex = 0;
    const VkResult acquire = vkAcquireNextImageKHR(device, swapchain_.handle(), UINT64_MAX,
                                                   frame.imageAvailable, VK_NULL_HANDLE,
                                                   &imageIndex);
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
        recreateSwapchain();
        return false;
    }
    if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
        vkCheck(acquire, "vkAcquireNextImageKHR");
    }

    updateBrushInput();
    // Reset only after a successful acquire so a skipped frame cannot leave the fence unsignaled.
    vkCheck(vkResetFences(device, 1, &frame.inFlight), "vkResetFences");
    vkCheck(vkResetCommandPool(device, frame.commandPool, 0), "vkResetCommandPool");
    recordCommands(frame.commandBuffer, imageIndex);
    frame.frameSerial = submittedFrameCount_;
    frame.queryBase = frameIndex_ * 4;
    frame.segmentCount = renderer_.segmentCount();
    frame.brushRadius = options_.brushRadius;
    frame.canvasExtent = renderer_.extent();

    VkSemaphoreSubmitInfo waitInfo{};
    waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waitInfo.semaphore = frame.imageAvailable;
    waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

    VkCommandBufferSubmitInfo commandInfo{};
    commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    commandInfo.commandBuffer = frame.commandBuffer;

    VkSemaphoreSubmitInfo signalInfo{};
    signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signalInfo.semaphore = renderFinished_[imageIndex];
    signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkSubmitInfo2 submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.waitSemaphoreInfoCount = 1;
    submitInfo.pWaitSemaphoreInfos = &waitInfo;
    submitInfo.commandBufferInfoCount = 1;
    submitInfo.pCommandBufferInfos = &commandInfo;
    submitInfo.signalSemaphoreInfoCount = 1;
    submitInfo.pSignalSemaphoreInfos = &signalInfo;
    vkCheck(vkQueueSubmit2(context_.queue(), 1, &submitInfo, frame.inFlight), "vkQueueSubmit2");
    if (timestampQueryPool_ != VK_NULL_HANDLE) {
        frame.timingPending = true;
        ++submittedFrameCount_;
    }

    const VkSwapchainKHR swapchain = swapchain_.handle();
    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &renderFinished_[imageIndex];
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &swapchain;
    presentInfo.pImageIndices = &imageIndex;
    const VkResult present = vkQueuePresentKHR(context_.queue(), &presentInfo);

    frameIndex_ = (frameIndex_ + 1) % kFramesInFlight;

    if (present == VK_ERROR_OUT_OF_DATE_KHR) {
        recreateSwapchain();
        return false;
    }
    if (present == VK_SUBOPTIMAL_KHR) {
        recreateSwapchain();
    } else {
        vkCheck(present, "vkQueuePresentKHR");
    }
    return true;
}

void Application::updateBrushInput() {
    const VkExtent2D framebuffer = window_.framebufferExtent();
    const VkExtent2D windowSize = window_.windowExtent();
    if (framebuffer.width == 0 || framebuffer.height == 0 ||
        windowSize.width == 0 || windowSize.height == 0) {
        return;
    }

    const bool smallerKeyDown = window_.isKeyPressed(GLFW_KEY_LEFT_BRACKET);
    const bool largerKeyDown = window_.isKeyPressed(GLFW_KEY_RIGHT_BRACKET);
    if (smallerKeyDown && !wasSmallerKeyDown_) {
        options_.brushRadius = std::max(BrushRenderer::kMinBrushRadius,
                                        options_.brushRadius - kBrushRadiusStep);
    }
    if (largerKeyDown && !wasLargerKeyDown_) {
        options_.brushRadius = std::min(BrushRenderer::kMaxBrushRadius,
                                        options_.brushRadius + kBrushRadiusStep);
    }
    wasSmallerKeyDown_ = smallerKeyDown;
    wasLargerKeyDown_ = largerKeyDown;
    renderer_.setBrushRadius(options_.brushRadius);

    const auto [cursorX, cursorY] = window_.cursorPosition();
    const float normalizedX =
        std::clamp(static_cast<float>(cursorX / windowSize.width), 0.0F, 1.0F);
    const float normalizedY =
        std::clamp(static_cast<float>(cursorY / windowSize.height), 0.0F, 1.0F);
    const VkExtent2D canvas = renderer_.extent();
    const float x = normalizedX * static_cast<float>(canvas.width);
    const float y = normalizedY * static_cast<float>(canvas.height);
    const bool mouseDown = window_.isMouseButtonPressed(GLFW_MOUSE_BUTTON_LEFT);
    brushInput_.fromX =
        mouseDown && wasMouseDown_ ? previousCursorX_ * static_cast<float>(canvas.width) : x;
    brushInput_.fromY =
        mouseDown && wasMouseDown_ ? previousCursorY_ * static_cast<float>(canvas.height) : y;
    brushInput_.toX = x;
    brushInput_.toY = y;
    const float deltaX = brushInput_.toX - brushInput_.fromX;
    const float deltaY = brushInput_.toY - brushInput_.fromY;
    brushInput_.strokeActive =
        mouseDown && wasMouseDown_ && (deltaX * deltaX + deltaY * deltaY > 0.25F);

    const bool resetKeyDown = window_.isKeyPressed(GLFW_KEY_R);
    brushInput_.reset = resetKeyDown && !wasResetKeyDown_;
    wasResetKeyDown_ = resetKeyDown;
    if (!mouseDown || !wasMouseDown_ || brushInput_.strokeActive) {
        previousCursorX_ = normalizedX;
        previousCursorY_ = normalizedY;
    }
    wasMouseDown_ = mouseDown;
}

void Application::updateWindowTitle() {
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - titleUpdatedAt_).count();
    if (seconds < 0.5) {
        return;
    }
    char title[256];
    if (titleGpuSampleCount_ != 0) {
        std::snprintf(title, sizeof(title),
                      "FluidBrushCG%s | Brush %.3f ([ / ]) | %.1f FPS | GPU compute %.3f ms",
                      options_.repeatedResampling ? " [repeated]" : "", options_.brushRadius, titleFrameCount_ / seconds,
                      titleGpuMilliseconds_ / titleGpuSampleCount_);
    } else {
        std::snprintf(title, sizeof(title),
                      "FluidBrushCG%s | Brush %.3f ([ / ]) | %.1f FPS | GPU compute N/A",
                      options_.repeatedResampling ? " [repeated]" : "", options_.brushRadius, titleFrameCount_ / seconds);
    }
    window_.setTitle(title);
    titleUpdatedAt_ = now;
    titleFrameCount_ = 0;
    titleGpuSampleCount_ = 0;
    titleGpuMilliseconds_ = 0.0;
}

void Application::recordCommands(VkCommandBuffer commandBuffer, uint32_t imageIndex) {
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkCheck(vkBeginCommandBuffer(commandBuffer, &beginInfo), "vkBeginCommandBuffer");

    const uint32_t queryBase = frameIndex_ * 4;
    if (timestampQueryPool_ != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(commandBuffer, timestampQueryPool_, queryBase, 4);
    }
    renderer_.compute(commandBuffer, brushInput_, frameIndex_, timestampQueryPool_, queryBase);
    if (!options_.capturePpm.empty()) {
        renderer_.recordCapture(commandBuffer);
    }
    const VkImage image = swapchain_.image(imageIndex);

    // Source stage matches the acquire semaphore's wait stage, so the transition
    // does not start before the image is available. Contents are cleared, so UNDEFINED is safe.
    cmdImageBarrier(commandBuffer,
                    colorImageBarrier(image, VK_IMAGE_LAYOUT_UNDEFINED,
                                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT));

    VkRenderingAttachmentInfo colorAttachment{};
    colorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colorAttachment.imageView = swapchain_.imageView(imageIndex);
    colorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.clearValue.color = kClearColor;

    VkRenderingInfo renderingInfo{};
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.renderArea = {{0, 0}, swapchain_.extent()};
    renderingInfo.layerCount = 1;
    renderingInfo.colorAttachmentCount = 1;
    renderingInfo.pColorAttachments = &colorAttachment;
    vkCmdBeginRendering(commandBuffer, &renderingInfo);
    if (timestampQueryPool_ != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                             timestampQueryPool_, queryBase + 2);
    }
    renderer_.draw(commandBuffer, swapchain_.extent());
    if (timestampQueryPool_ != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                             timestampQueryPool_, queryBase + 3);
    }
    vkCmdEndRendering(commandBuffer);

    cmdImageBarrier(commandBuffer,
                    colorImageBarrier(image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                      VK_PIPELINE_STAGE_2_NONE, 0));

    vkCheck(vkEndCommandBuffer(commandBuffer), "vkEndCommandBuffer");
}

bool Application::recreateSwapchain() {
    VkExtent2D framebuffer = window_.framebufferExtent();
    while ((framebuffer.width == 0 || framebuffer.height == 0) && !window_.shouldClose()) {
        window_.waitEvents();
        framebuffer = window_.framebufferExtent();
    }
    if (framebuffer.width == 0 || framebuffer.height == 0) {
        return false;
    }

    vkCheck(vkDeviceWaitIdle(context_.device()), "vkDeviceWaitIdle(recreate swapchain)");
    swapchain_.recreate();
    renderer_.resize(initialCanvasExtent(options_, swapchain_.extent()), swapchain_.format());
    // Recreated rather than reused: a failed present can leave a semaphore signaled.
    destroyRenderFinishedSemaphores();
    createRenderFinishedSemaphores();
    window_.consumeResized();
    return true;
}
