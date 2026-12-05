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

#ifdef BOREALIS_USE_VULKAN

#include <algorithm>
#include <borealis/core/logger.hpp>
#include <borealis/platforms/driver/vulkan.hpp>
#include <cstring>
#include <nanovg_vk.h> // needs vulkan.h first, which vulkan.hpp pulls in
#include <stdexcept>

#if defined(__GLFW__)
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
// glfw3.h was included with GLFW_INCLUDE_NONE, so no Vulkan prototypes exist.
extern "C" VkResult glfwCreateWindowSurface(VkInstance instance, GLFWwindow* window,
    const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface);
#elif defined(__SDL2__)
#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>
#endif

namespace brls
{

namespace
{
    const char* VK_LAYER_KHRONOS_VALIDATION = "VK_LAYER_KHRONOS_validation";

    const std::vector<const char*> REQUIRED_DEVICE_EXTENSIONS = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
    };

    VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT,
        const VkDebugUtilsMessengerCallbackDataEXT* data,
        void*)
    {
        if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
            Logger::warning("VULKAN: {}", data->pMessage);
        return VK_FALSE;
    }

    bool hasExtension(const std::vector<VkExtensionProperties>& list, const char* name)
    {
        return std::any_of(list.begin(), list.end(), [name](const VkExtensionProperties& e)
            { return !std::strcmp(e.extensionName, name); });
    }

    std::vector<const char*> windowInstanceExtensions(void* nativeWindow)
    {
#if defined(__GLFW__)
        (void)nativeWindow;
        uint32_t count = 0;
        const char** extensions = glfwGetRequiredInstanceExtensions(&count);
        if (!extensions || count == 0)
            return {};
        return std::vector<const char*>(extensions, extensions + count);
#elif defined(__SDL2__)
        auto* window = static_cast<SDL_Window*>(nativeWindow);
        unsigned int count = 0;
        if (!SDL_Vulkan_GetInstanceExtensions(window, &count, nullptr) || count == 0)
            return {};
        std::vector<const char*> extensions(count);
        if (!SDL_Vulkan_GetInstanceExtensions(window, &count, extensions.data()))
            return {};
        return extensions;
#else
        (void)nativeWindow;
        return {};
#endif
    }

    VkSurfaceKHR windowCreateSurface(VkInstance instance, void* nativeWindow)
    {
#if defined(__GLFW__)
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (glfwCreateWindowSurface(instance, static_cast<GLFWwindow*>(nativeWindow), nullptr, &surface) != VK_SUCCESS)
            return VK_NULL_HANDLE;
        return surface;
#elif defined(__SDL2__)
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(static_cast<SDL_Window*>(nativeWindow), instance, &surface))
            return VK_NULL_HANDLE;
        return surface;
#else
        (void)instance;
        (void)nativeWindow;
        return VK_NULL_HANDLE;
#endif
    }
} // namespace

VulkanRender::VulkanRender(void* nativeWindow, int width, int height)
    : nativeWindow(nativeWindow)
{
    this->drawableExtent = { (uint32_t)std::max(width, 1), (uint32_t)std::max(height, 1) };

    this->instance = this->createInstance();
    this->createSurface();
    this->pickPhysicalDevice();
    this->queueFamily = this->findGraphicsPresentQueueFamily();
    this->createDevice();
    this->createSwapchain();
    this->createCommandResources();

    if (!this->createNVGContext())
        Logger::error("Vulkan: nvgCreateVk failed");
}

void VulkanRender::createCommandResources()
{
    VkCommandPoolCreateInfo pool { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pool.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = this->queueFamily;
    this->check(vkCreateCommandPool(this->device, &pool, nullptr, &this->commandPool), "create command pool");

    VkCommandBufferAllocateInfo alloc { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    alloc.commandPool        = this->commandPool;
    alloc.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = MAX_TARGETS;
    this->check(vkAllocateCommandBuffers(this->device, &alloc, this->commands.data()), "allocate command buffers");

    for (auto& flight : this->flights)
    {
        VkFenceCreateInfo fence { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        this->check(vkCreateFence(this->device, &fence, nullptr, &flight.fence), "create fence");

        VkSemaphoreCreateInfo sem { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        this->check(vkCreateSemaphore(this->device, &sem, nullptr, &flight.imageAvailable), "create acquire semaphore");
    }
}

VulkanRender::~VulkanRender()
{
    if (this->device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(this->device);

    if (this->nvg)
    {
        nvgDeleteVk(this->nvg);
        this->nvg = nullptr;
    }

    if (this->device != VK_NULL_HANDLE)
    {
        for (auto& flight : this->flights)
        {
            if (flight.fence != VK_NULL_HANDLE)
                vkDestroyFence(this->device, flight.fence, nullptr);
            if (flight.imageAvailable != VK_NULL_HANDLE)
                vkDestroySemaphore(this->device, flight.imageAvailable, nullptr);
        }

        if (this->commandPool != VK_NULL_HANDLE)
            vkDestroyCommandPool(this->device, this->commandPool, nullptr);

        this->destroySwapchain();

        if (this->renderPass != VK_NULL_HANDLE)
            vkDestroyRenderPass(this->device, this->renderPass, nullptr);

        vkDestroyDevice(this->device, nullptr);
    }

    if (this->surface != VK_NULL_HANDLE)
        vkDestroySurfaceKHR(this->instance, this->surface, nullptr);

    if (this->debugMessenger != VK_NULL_HANDLE)
    {
        auto destroyDebug = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(this->instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroyDebug)
            destroyDebug(this->instance, this->debugMessenger, nullptr);
        this->debugMessenger = VK_NULL_HANDLE;
    }

    if (this->instance != VK_NULL_HANDLE)
        vkDestroyInstance(this->instance, nullptr);
}

void VulkanRender::check(VkResult rc, const char* operation)
{
    if (rc != VK_SUCCESS)
    {
        Logger::error("Vulkan: {} failed (VkResult={})", operation, (int)rc);
        throw std::runtime_error(std::string("Vulkan ") + operation + " failed: " + std::to_string((int)rc));
    }
}

VkInstance VulkanRender::createInstance()
{
    VkApplicationInfo app { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.pApplicationName = "Borealis";
    app.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    app.pEngineName      = "Borealis";
    app.engineVersion    = VK_MAKE_VERSION(1, 0, 0);
    app.apiVersion       = VK_API_VERSION_1_1;

    std::vector<const char*> extensions = windowInstanceExtensions(this->nativeWindow);
    if (extensions.empty())
        throw std::runtime_error("window backend did not return Vulkan instance extensions");

    std::vector<const char*> layers;
    uint32_t layerCount = 0;
    if (vkEnumerateInstanceLayerProperties(&layerCount, nullptr) == VK_SUCCESS && layerCount > 0)
    {
        std::vector<VkLayerProperties> available(layerCount);
        vkEnumerateInstanceLayerProperties(&layerCount, available.data());
        for (const auto& layer : available)
        {
            if (!std::strcmp(layer.layerName, VK_LAYER_KHRONOS_VALIDATION))
            {
                layers.push_back(VK_LAYER_KHRONOS_VALIDATION);
                extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                break;
            }
        }
    }

    VkInstanceCreateInfo info { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    info.pApplicationInfo        = &app;
    info.enabledExtensionCount   = (uint32_t)extensions.size();
    info.ppEnabledExtensionNames = extensions.data();
    info.enabledLayerCount       = (uint32_t)layers.size();
    info.ppEnabledLayerNames     = layers.data();

    VkInstance instance = VK_NULL_HANDLE;
    this->check(vkCreateInstance(&info, nullptr, &instance), "create instance");

    // Debug messenger must be created from the instance itself.
    if (!layers.empty())
    {
        auto createDebug = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
        if (createDebug)
        {
            VkDebugUtilsMessengerCreateInfoEXT debug { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
            debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            debug.messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            debug.pfnUserCallback = debugCallback;
            createDebug(instance, &debug, nullptr, &this->debugMessenger);
        }
    }

    return instance;
}

void VulkanRender::createSurface()
{
    this->surface = windowCreateSurface(this->instance, this->nativeWindow);
    if (this->surface == VK_NULL_HANDLE)
        throw std::runtime_error("failed to create the window surface");
}

void VulkanRender::pickPhysicalDevice()
{
    uint32_t count = 0;
    this->check(vkEnumeratePhysicalDevices(this->instance, &count, nullptr), "enumerate physical devices");
    if (count == 0)
        throw std::runtime_error("No Vulkan physical device found");

    std::vector<VkPhysicalDevice> devices(count);
    this->check(vkEnumeratePhysicalDevices(this->instance, &count, devices.data()), "enumerate physical devices");

    VkPhysicalDevice best = VK_NULL_HANDLE;
    uint64_t bestScore    = 0;

    for (auto candidate : devices)
    {
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());

        bool hasGraphics = false, hasPresent = false;
        for (uint32_t i = 0; i < familyCount; ++i)
        {
            if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
                hasGraphics = true;
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, this->surface, &present);
            if (present)
                hasPresent = true;
        }
        if (!hasGraphics || !hasPresent)
            continue;

        uint32_t extCount = 0;
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> extensions(extCount);
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, extensions.data());
        bool extensionsOk = std::all_of(REQUIRED_DEVICE_EXTENSIONS.begin(), REQUIRED_DEVICE_EXTENSIONS.end(),
            [&extensions](const char* name)
            { return hasExtension(extensions, name); });
        if (!extensionsOk)
            continue;

        uint32_t formatCount = 0, modeCount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, this->surface, &formatCount, nullptr);
        vkGetPhysicalDeviceSurfacePresentModesKHR(candidate, this->surface, &modeCount, nullptr);
        if (formatCount == 0 || modeCount == 0)
            continue;

        VkPhysicalDeviceProperties props { };
        vkGetPhysicalDeviceProperties(candidate, &props);
        uint64_t score = props.limits.maxImageDimension2D;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
            score += 10000;

        if (score > bestScore)
        {
            bestScore = score;
            best      = candidate;
        }
    }

    if (best == VK_NULL_HANDLE)
        throw std::runtime_error("No suitable Vulkan physical device");

    this->physical = best;

    VkPhysicalDeviceProperties props { };
    vkGetPhysicalDeviceProperties(best, &props);

    Logger::info("Vulkan: {} (API {}.{}.{}, driver {}.{}.{}, vendor 0x{:04x} device 0x{:04x})",
        props.deviceName,
        VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion),
        VK_VERSION_MAJOR(props.driverVersion), VK_VERSION_MINOR(props.driverVersion), VK_VERSION_PATCH(props.driverVersion),
        props.vendorID, props.deviceID);
    Logger::debug("Vulkan: maxImageDimension2D {} maxMemoryAllocationCount {} maxPushConstantsSize {}",
        props.limits.maxImageDimension2D, props.limits.maxMemoryAllocationCount, props.limits.maxPushConstantsSize);
}

uint32_t VulkanRender::findGraphicsPresentQueueFamily() const
{
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(this->physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(this->physical, &count, families.data());

    for (uint32_t i = 0; i < count; ++i)
    {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(this->physical, i, this->surface, &present);
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present)
            return i;
    }
    throw std::runtime_error("No graphics+present queue family");
}

void VulkanRender::createDevice()
{
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    queueInfo.queueFamilyIndex = this->queueFamily;
    queueInfo.queueCount       = 1;
    queueInfo.pQueuePriorities = &priority;

    // Optional dynamic-state extensions let NanoVG batch more efficiently.
    uint32_t extCount = 0;
    vkEnumerateDeviceExtensionProperties(this->physical, nullptr, &extCount, nullptr);
    std::vector<VkExtensionProperties> available(extCount);
    vkEnumerateDeviceExtensionProperties(this->physical, nullptr, &extCount, available.data());

    std::vector<const char*> extensions = REQUIRED_DEVICE_EXTENSIONS;
    if (hasExtension(available, VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME))
        extensions.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME);
    if (hasExtension(available, VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME))
        extensions.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME);
    if (hasExtension(available, VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME))
        extensions.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);

    VkDeviceCreateInfo info { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    info.queueCreateInfoCount    = 1;
    info.pQueueCreateInfos       = &queueInfo;
    info.enabledExtensionCount   = (uint32_t)extensions.size();
    info.ppEnabledExtensionNames = extensions.data();

    this->check(vkCreateDevice(this->physical, &info, nullptr, &this->device), "create device");
    vkGetDeviceQueue(this->device, this->queueFamily, 0, &this->queue);
}

VkImageView VulkanRender::createImageView(VkImage image, VkFormat format, VkImageAspectFlags aspect) const
{
    VkImageViewCreateInfo info { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    info.image            = image;
    info.viewType         = VK_IMAGE_VIEW_TYPE_2D;
    info.format           = format;
    info.subresourceRange = { aspect, 0, 1, 0, 1 };

    VkImageView view = VK_NULL_HANDLE;
    this->check(vkCreateImageView(this->device, &info, nullptr, &view), "create image view");
    return view;
}

void VulkanRender::createSwapchain()
{
    VkSurfaceCapabilitiesKHR caps { };
    this->check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(this->physical, this->surface, &caps), "surface capabilities");

    uint32_t formatCount = 0;
    this->check(vkGetPhysicalDeviceSurfaceFormatsKHR(this->physical, this->surface, &formatCount, nullptr), "surface format count");
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    this->check(vkGetPhysicalDeviceSurfaceFormatsKHR(this->physical, this->surface, &formatCount, formats.data()), "surface formats");

    // Prefer 8-bit unorm BGRA/RGBA so NanoVG writes without sRGB conversion.
    VkSurfaceFormatKHR selected = formats[0];
    if (formatCount == 1 && formats[0].format == VK_FORMAT_UNDEFINED)
    {
        selected.format     = VK_FORMAT_B8G8R8A8_UNORM;
        selected.colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    }
    else
    {
        for (const auto& candidate : formats)
        {
            if ((candidate.format == VK_FORMAT_B8G8R8A8_UNORM || candidate.format == VK_FORMAT_R8G8B8A8_UNORM)
                && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
            {
                selected = candidate;
                break;
            }
        }
    }
    this->format     = selected.format;
    this->colorSpace = selected.colorSpace;

    uint32_t modeCount = 0;
    this->check(vkGetPhysicalDeviceSurfacePresentModesKHR(this->physical, this->surface, &modeCount, nullptr), "present mode count");
    std::vector<VkPresentModeKHR> modes(modeCount);
    this->check(vkGetPhysicalDeviceSurfacePresentModesKHR(this->physical, this->surface, &modeCount, modes.data()), "present modes");

    this->presentMode = this->vsyncEnabled ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_IMMEDIATE_KHR;
    if (this->vsyncEnabled)
    {
        for (auto mode : modes)
        {
            if (mode == VK_PRESENT_MODE_MAILBOX_KHR)
            {
                this->presentMode = mode;
                break;
            }
        }
    }

    if (caps.currentExtent.width != UINT32_MAX)
    {
        this->extent = caps.currentExtent;
    }
    else
    {
        this->extent.width  = std::clamp(this->drawableExtent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        this->extent.height = std::clamp(this->drawableExtent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0)
        imageCount = std::min(imageCount, caps.maxImageCount);

    // The render pass below is built from these formats, so resolve depth first.
    VkFormatProperties depthProps { };
    vkGetPhysicalDeviceFormatProperties(this->physical, VK_FORMAT_D24_UNORM_S8_UINT, &depthProps);
    if (!(depthProps.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        this->depthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;

    VkCompositeAlphaFlagBitsKHR composite = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (VkCompositeAlphaFlagBitsKHR candidate : { VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR })
    {
        if (caps.supportedCompositeAlpha & candidate)
        {
            composite = candidate;
            break;
        }
    }

    VkSwapchainCreateInfoKHR info { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    info.surface          = this->surface;
    info.minImageCount    = imageCount;
    info.imageFormat      = this->format;
    info.imageColorSpace  = this->colorSpace;
    info.imageExtent      = this->extent;
    info.imageArrayLayers = 1;
    info.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform     = caps.currentTransform;
    info.compositeAlpha   = composite;
    info.presentMode      = this->presentMode;
    info.clipped          = VK_TRUE;

    this->check(vkCreateSwapchainKHR(this->device, &info, nullptr, &this->swapchain), "create swapchain");

    uint32_t actualCount = 0;
    this->check(vkGetSwapchainImagesKHR(this->device, this->swapchain, &actualCount, nullptr), "swapchain image count");
    if (actualCount > MAX_TARGETS)
        throw std::runtime_error("Swapchain has more images than MAX_TARGETS");
    std::vector<VkImage> images(actualCount);
    this->check(vkGetSwapchainImagesKHR(this->device, this->swapchain, &actualCount, images.data()), "swapchain images");

    // A pure resize reuses the render pass; only a format change forces a rebuild.
    bool formatsChanged = (this->renderPass == VK_NULL_HANDLE)
        || (this->renderPassColorFormat != this->format)
        || (this->renderPassDepthFormat != this->depthFormat);

    if (formatsChanged)
    {
        if (this->renderPass != VK_NULL_HANDLE)
        {
            if (this->nvg)
                vkDeviceWaitIdle(this->device);
            vkDestroyRenderPass(this->device, this->renderPass, nullptr);
            this->renderPass = VK_NULL_HANDLE;
        }
        this->createRenderPass();
        this->renderPassColorFormat = this->format;
        this->renderPassDepthFormat = this->depthFormat;
    }

    this->targets.resize(actualCount);
    for (uint32_t i = 0; i < actualCount; ++i)
        this->targets[i].image = images[i];

    this->createFramebuffers();

    if (formatsChanged && this->nvg)
        this->rebuildNVGContext();

    this->swapchainDirty = false;
    Logger::debug("Vulkan: swapchain {}x{} images={} format={} colorSpace={} presentMode={} depthFormat={}",
        this->extent.width, this->extent.height, actualCount,
        (int)this->format, (int)this->colorSpace, (int)this->presentMode, (int)this->depthFormat);
}

void VulkanRender::createFramebuffers()
{
    for (auto& target : this->targets)
    {
        target.view = this->createImageView(target.image, this->format, VK_IMAGE_ASPECT_COLOR_BIT);

        VkImageCreateInfo depth { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        depth.imageType   = VK_IMAGE_TYPE_2D;
        depth.format      = this->depthFormat;
        depth.extent      = { this->extent.width, this->extent.height, 1 };
        depth.mipLevels   = 1;
        depth.arrayLayers = 1;
        depth.samples     = VK_SAMPLE_COUNT_1_BIT;
        depth.tiling      = VK_IMAGE_TILING_OPTIMAL;
        depth.usage       = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        depth.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        this->check(vkCreateImage(this->device, &depth, nullptr, &target.depth), "create depth image");

        VkMemoryRequirements requirements { };
        vkGetImageMemoryRequirements(this->device, target.depth, &requirements);

        VkMemoryAllocateInfo allocation { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocation.allocationSize  = requirements.size;
        allocation.memoryTypeIndex = this->findMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        this->check(vkAllocateMemory(this->device, &allocation, nullptr, &target.depthMemory), "allocate depth memory");
        this->check(vkBindImageMemory(this->device, target.depth, target.depthMemory, 0), "bind depth image");

        target.depthView = this->createImageView(target.depth, this->depthFormat,
            VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);

        VkImageView views[] { target.view, target.depthView };
        VkFramebufferCreateInfo framebuffer { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        framebuffer.renderPass      = this->renderPass;
        framebuffer.attachmentCount = 2;
        framebuffer.pAttachments    = views;
        framebuffer.width           = this->extent.width;
        framebuffer.height          = this->extent.height;
        framebuffer.layers          = 1;
        this->check(vkCreateFramebuffer(this->device, &framebuffer, nullptr, &target.framebuffer), "create framebuffer");

        VkSemaphoreCreateInfo sem { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        this->check(vkCreateSemaphore(this->device, &sem, nullptr, &target.renderComplete), "create present semaphore");
    }
}

void VulkanRender::destroyFramebuffers()
{
    for (auto& target : this->targets)
    {
        if (target.framebuffer != VK_NULL_HANDLE)
            vkDestroyFramebuffer(this->device, target.framebuffer, nullptr);
        target.framebuffer = VK_NULL_HANDLE;

        if (target.depthView != VK_NULL_HANDLE)
            vkDestroyImageView(this->device, target.depthView, nullptr);
        target.depthView = VK_NULL_HANDLE;

        if (target.depth != VK_NULL_HANDLE)
            vkDestroyImage(this->device, target.depth, nullptr);
        target.depth = VK_NULL_HANDLE;

        if (target.depthMemory != VK_NULL_HANDLE)
            vkFreeMemory(this->device, target.depthMemory, nullptr);
        target.depthMemory = VK_NULL_HANDLE;

        if (target.view != VK_NULL_HANDLE)
            vkDestroyImageView(this->device, target.view, nullptr);
        target.view = VK_NULL_HANDLE;

        if (target.renderComplete != VK_NULL_HANDLE)
            vkDestroySemaphore(this->device, target.renderComplete, nullptr);
        target.renderComplete = VK_NULL_HANDLE;
    }
}

void VulkanRender::destroySwapchain()
{
    this->destroyFramebuffers();
    this->targets.clear();

    if (this->swapchain != VK_NULL_HANDLE)
        vkDestroySwapchainKHR(this->device, this->swapchain, nullptr);
    this->swapchain = VK_NULL_HANDLE;
}

void VulkanRender::createRenderPass()
{
    VkAttachmentDescription attachments[2] { };
    attachments[0].format         = this->format;
    attachments[0].samples        = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[0].finalLayout    = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    attachments[1].format         = this->depthFormat;
    attachments[1].samples        = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[1].storeOp        = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout  = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[1].finalLayout    = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorRef { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference depthRef { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

    VkSubpassDescription subpass { };
    subpass.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount    = 1;
    subpass.pColorAttachments       = &colorRef;
    subpass.pDepthStencilAttachment = &depthRef;

    VkSubpassDependency dependency { };
    dependency.srcSubpass   = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass   = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask = dependency.srcStageMask;
    dependency.srcAccessMask = 0;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo info { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    info.attachmentCount = 2;
    info.pAttachments    = attachments;
    info.subpassCount    = 1;
    info.pSubpasses      = &subpass;
    info.dependencyCount = 1;
    info.pDependencies   = &dependency;

    this->check(vkCreateRenderPass(this->device, &info, nullptr, &this->renderPass), "create render pass");
}

void VulkanRender::recreateIfNeeded()
{
    if (!this->swapchainDirty)
        return;

    vkDeviceWaitIdle(this->device);
    this->destroySwapchain();
    this->createSwapchain();
}

void VulkanRender::setSwapInterval(int interval)
{
    const bool enabled = interval != 0;
    if (this->vsyncEnabled == enabled)
        return;

    // Vulkan selects its present mode when the swapchain is (re)built.
    this->vsyncEnabled   = enabled;
    this->swapchainDirty = true;
}

uint32_t VulkanRender::findMemoryType(uint32_t bits, VkMemoryPropertyFlags required) const
{
    VkPhysicalDeviceMemoryProperties props { };
    vkGetPhysicalDeviceMemoryProperties(this->physical, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i)
    {
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & required) == required)
            return i;
    }
    throw std::runtime_error("No compatible Vulkan memory type");
}

NVGcontext* VulkanRender::createNVGContext()
{
    VKNVGCreateInfo info { };
    info.gpu                      = this->physical;
    info.device                   = this->device;
    info.renderpass               = this->renderPass;
    info.cmdBuffer                = this->commands.data();
    info.frameCount               = MAX_FRAMES_IN_FLIGHT;
    info.swapchainImageCount      = (uint32_t)this->targets.size();
    info.currentFrame             = &this->frameIndex;
    info.commandPool              = VK_NULL_HANDLE; // NanoVG creates its own upload pool
    info.graphicsQueueFamilyIndex = this->queueFamily;
    info.allocator                = nullptr;

    this->nvg = nvgCreateVk(&info, NVG_ANTIALIAS | NVG_STENCIL_STROKES, this->queue);
    return this->nvg;
}

NVGcontext* VulkanRender::rebuildNVGContext()
{
    if (this->nvg)
    {
        vkDeviceWaitIdle(this->device);
        nvgDeleteVk(this->nvg);
        this->nvg = nullptr;
    }
    Logger::debug("Vulkan: render pass changed, rebuilding NanoVG context");
    return this->createNVGContext();
}

void VulkanRender::waitIdle()
{
    if (this->device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(this->device);
}

void VulkanRender::beginFrame()
{
    this->recreateIfNeeded();

    auto& flight = this->flights[this->frameIndex];
    this->check(vkWaitForFences(this->device, 1, &flight.fence, VK_TRUE, UINT64_MAX), "wait fence");

    if (!this->imageAcquired)
    {
        VkResult rc = vkAcquireNextImageKHR(this->device, this->swapchain, UINT64_MAX,
            flight.imageAvailable, VK_NULL_HANDLE, &this->imageIndex);
        if (rc == VK_ERROR_OUT_OF_DATE_KHR)
        {
            this->swapchainDirty = true;
            this->recreateIfNeeded();
            rc = vkAcquireNextImageKHR(this->device, this->swapchain, UINT64_MAX,
                flight.imageAvailable, VK_NULL_HANDLE, &this->imageIndex);
        }
        if (rc == VK_SUBOPTIMAL_KHR)
            this->swapchainDirty = true;
        else
            this->check(rc, "acquire next image");
        this->imageAcquired = true;
    }

    // Record into the command buffer for this flight; NanoVG uses the same frameIndex.
    VkCommandBuffer cmd = this->commands[this->frameIndex];
    this->check(vkResetCommandBuffer(cmd, 0), "reset command buffer");

    VkCommandBufferBeginInfo begin { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    this->check(vkBeginCommandBuffer(cmd, &begin), "begin command buffer");

    VkClearValue clearValues[2] { };
    clearValues[0].color        = { { 0, 0, 0, 1 } };
    clearValues[1].depthStencil = { 1.0f, 0 };

    VkRenderPassBeginInfo pass { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    pass.renderPass        = this->renderPass;
    pass.framebuffer       = this->targets[this->imageIndex].framebuffer;
    pass.renderArea.extent = this->extent;
    pass.clearValueCount   = 2;
    pass.pClearValues      = clearValues;
    vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);

    // NanoVG relies on dynamic viewport/scissor set by the host.
    VkViewport viewport { 0, 0, (float)this->extent.width, (float)this->extent.height, 0.0f, 1.0f };
    VkRect2D scissor { { 0, 0 }, this->extent };
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
}

void VulkanRender::clear(NVGcolor color)
{
    VkClearAttachment attachment { };
    attachment.aspectMask       = VK_IMAGE_ASPECT_COLOR_BIT;
    attachment.clearValue.color = { { color.r, color.g, color.b, color.a } };

    VkClearRect rect { };
    rect.rect.extent = this->extent;
    rect.layerCount  = 1;

    vkCmdClearAttachments(this->commands[this->frameIndex], 1, &attachment, 1, &rect);
}

void VulkanRender::endFrame()
{
    VkCommandBuffer cmd = this->commands[this->frameIndex];
    vkCmdEndRenderPass(cmd);
    this->check(vkEndCommandBuffer(cmd), "end command buffer");

    auto& flight = this->flights[this->frameIndex];

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submit.waitSemaphoreCount   = 1;
    submit.pWaitSemaphores      = &flight.imageAvailable;
    submit.pWaitDstStageMask    = &waitStage;
    submit.commandBufferCount   = 1;
    submit.pCommandBuffers      = &cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores    = &this->targets[this->imageIndex].renderComplete;

    this->check(vkResetFences(this->device, 1, &flight.fence), "reset fence");
    this->check(vkQueueSubmit(this->queue, 1, &submit, flight.fence), "submit");

    VkPresentInfoKHR present { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores    = &this->targets[this->imageIndex].renderComplete;
    present.swapchainCount     = 1;
    present.pSwapchains        = &this->swapchain;
    present.pImageIndices      = &this->imageIndex;

    VkResult rc = vkQueuePresentKHR(this->queue, &present);
    if (rc == VK_ERROR_OUT_OF_DATE_KHR || rc == VK_SUBOPTIMAL_KHR)
        this->swapchainDirty = true;
    else
        this->check(rc, "present");

    this->imageAcquired = false;
    this->frameIndex    = (this->frameIndex + 1) % MAX_FRAMES_IN_FLIGHT;
}

void VulkanRender::resetState()
{
    // Vulkan state lives in per-frame command buffers owned by this renderer.
}

void VulkanRender::onFramebufferResized(int drawableWidth, int drawableHeight)
{
    this->drawableExtent = { (uint32_t)std::max(drawableWidth, 1), (uint32_t)std::max(drawableHeight, 1) };

    // The swapchain is rebuilt from the surface extent on the next frame.
    this->swapchainDirty = true;
}

} // namespace brls

#endif // BOREALIS_USE_VULKAN
