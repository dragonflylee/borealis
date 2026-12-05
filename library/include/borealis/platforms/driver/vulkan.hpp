/*
    Copyright 2024 Borealis contributors

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

#pragma once

#ifdef BOREALIS_USE_VULKAN

#include <borealis/core/video.hpp>
#include <nanovg.h>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <vector>

namespace brls
{

// Vulkan desktop renderer: owns the instance, device, swapchain and NanoVG context
class VulkanRender : public VideoRender
{
  public:
    explicit VulkanRender(void* nativeWindow, int width, int height);
    ~VulkanRender() override;

    RenderAPI getAPI() const override { return RenderAPI::VULKAN; }
    NVGcontext* getNVGContext() override { return this->nvg; }

    void beginFrame() override;
    void clear(NVGcolor color) override;
    void endFrame() override;
    void waitIdle() override;
    void setSwapInterval(int interval) override;
    void resetState() override;
    void onFramebufferResized(int drawableWidth, int drawableHeight) override;

  private:
    struct Target
    {
        VkImage image              = VK_NULL_HANDLE; // owned by the swapchain
        VkImageView view           = VK_NULL_HANDLE;
        VkImage depth              = VK_NULL_HANDLE;
        VkDeviceMemory depthMemory = VK_NULL_HANDLE;
        VkImageView depthView      = VK_NULL_HANDLE;
        VkFramebuffer framebuffer  = VK_NULL_HANDLE;
        VkSemaphore renderComplete = VK_NULL_HANDLE;
    };

    struct Flight
    {
        VkFence fence              = VK_NULL_HANDLE;
        VkSemaphore imageAvailable = VK_NULL_HANDLE;
    };

    static void check(VkResult rc, const char* operation);

    uint32_t findMemoryType(uint32_t bits, VkMemoryPropertyFlags required) const;

    VkInstance createInstance();
    void pickPhysicalDevice();
    uint32_t findGraphicsPresentQueueFamily() const;
    void createDevice();
    void createSurface();

    void createSwapchain();
    void destroySwapchain();
    void recreateIfNeeded();
    void createRenderPass();
    void createFramebuffers();
    void destroyFramebuffers();
    void createCommandResources();

    // A new render pass invalidates NanoVG pipelines, so it needs a fresh context.
    NVGcontext* rebuildNVGContext();
    NVGcontext* createNVGContext();

    VkImageView createImageView(VkImage image, VkFormat format, VkImageAspectFlags aspect) const;

    void* nativeWindow = nullptr;
    VkInstance instance                     = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
    VkSurfaceKHR surface                    = VK_NULL_HANDLE;
    VkPhysicalDevice physical               = VK_NULL_HANDLE;
    VkDevice device                         = VK_NULL_HANDLE;
    VkQueue queue                           = VK_NULL_HANDLE;
    uint32_t queueFamily                    = 0;

    VkSwapchainKHR swapchain  = VK_NULL_HANDLE;
    VkRenderPass renderPass   = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;

    static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;
    static constexpr uint32_t MAX_TARGETS          = 8;

    std::array<Flight, MAX_FRAMES_IN_FLIGHT> flights { };
    std::vector<Target> targets;
    std::array<VkCommandBuffer, MAX_TARGETS> commands { };

    VkFormat format              = VK_FORMAT_B8G8R8A8_UNORM;
    VkFormat depthFormat         = VK_FORMAT_D24_UNORM_S8_UINT;
    VkColorSpaceKHR colorSpace   = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkExtent2D extent { };
    VkExtent2D drawableExtent { }; // last drawable size reported by the platform
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    bool vsyncEnabled            = true;

    // Trigger a NanoVG rebuild when the swapchain render pass formats change.
    VkFormat renderPassColorFormat = VK_FORMAT_UNDEFINED;
    VkFormat renderPassDepthFormat = VK_FORMAT_UNDEFINED;

    // Current frame in flight, used by NanoVG to pick its command buffer.
    uint32_t frameIndex = 0;

    uint32_t imageIndex = 0;
    bool imageAcquired  = false;
    bool swapchainDirty = false;

    NVGcontext* nvg = nullptr;
};

} // namespace brls

#endif // BOREALIS_USE_VULKAN
