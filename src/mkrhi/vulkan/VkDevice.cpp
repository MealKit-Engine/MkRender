#include "Vk.h"


#include "mkrhi/BcDecode.h"
#include "mkrhi/Files.h"
#include "mkrhi/Log.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace mkrhi {
namespace {

const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";

const char* resultName(VkResult r) {
    switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    default: return "VkResult";
    }
}

VKAPI_ATTR VkBool32 VKAPI_CALL onValidation(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                                            const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) MKRHI_ERROR("[Vulkan] %s", data->pMessage);
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) MKRHI_WARN("[Vulkan] %s", data->pMessage);
    return VK_FALSE;
}

std::string versionText(u32 v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
    return buf;
}

bool hasExtension(VkPhysicalDevice physical, const char* name) {
    u32 count = 0;
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, exts.data());
    for (const VkExtensionProperties& e : exts)
        if (std::strcmp(e.extensionName, name) == 0) return true;
    return false;
}

// Graphics queue (one that can also present if there's a surface). UINT32_MAX if none
u32 findQueueFamily(VkPhysicalDevice physical, VkSurfaceKHR surface) {
    u32 count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
    for (u32 i = 0; i < count; ++i) {
        if (!(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
        VkBool32 present = VK_TRUE;
        if (surface) vkGetPhysicalDeviceSurfaceSupportKHR(physical, i, surface, &present);
        if (present) return i;
    }
    return UINT32_MAX;
}

// Effective API version: what the device has, capped at the 1.3 the backend asks for
u32 deviceApi(VkPhysicalDevice physical) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical, &props);
    return std::min<u32>(props.apiVersion, VK_API_VERSION_1_3);
}

// Features the engine needs, as extension structs so the same chain works on 1.1 (with the extensions) and on 1.2+ (core)
struct RequiredFeatures {
    VkPhysicalDeviceShaderDemoteToHelperInvocationFeaturesEXT demote{};
    VkPhysicalDeviceDescriptorIndexingFeatures indexing{};
    VkPhysicalDeviceFeatures2 features{};
    RequiredFeatures() {
        demote.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES_EXT;
        indexing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
        indexing.pNext = &demote;
        features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features.pNext = &indexing;
    }
    RequiredFeatures(const RequiredFeatures&) = delete;
};

// Min spec (Vulkan 1.1 + descriptor indexing + demote to helper, as core or extensions). Render passes and the original barriers
// are used instead of dynamic rendering and synchronization2, so 1.1 phones (Adreno 6xx, older Mali) run the same code as desktops.
// BC textures are optional: without them BC7/BC5 are decoded to RGBA8 at load (BcDecode.h). What's missing as a sentence, empty if it meets it
std::string missingFeatures(VkPhysicalDevice physical, VkSurfaceKHR surface) {
    const u32 api = deviceApi(physical);
    std::string missing;
    auto need = [&](bool ok, const char* what) {
        if (ok) return;
        if (!missing.empty()) missing += ", ";
        missing += what;
    };
    need(api >= VK_API_VERSION_1_1, "Vulkan 1.1");
    if (api < VK_API_VERSION_1_1) return missing;
    const bool indexingExt = api >= VK_API_VERSION_1_2 || hasExtension(physical, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
    const bool demoteExt = api >= VK_API_VERSION_1_3 || hasExtension(physical, VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME);
    need(indexingExt, "descriptor indexing");
    need(demoteExt, "demote to helper invocation");
    if (!indexingExt || !demoteExt) return missing;
    RequiredFeatures r;
    vkGetPhysicalDeviceFeatures2(physical, &r.features);
    const VkPhysicalDeviceDescriptorIndexingFeatures& f = r.indexing;
    need(f.runtimeDescriptorArray && f.descriptorBindingPartiallyBound && f.descriptorBindingSampledImageUpdateAfterBind &&
             f.descriptorBindingStorageBufferUpdateAfterBind && f.shaderSampledImageArrayNonUniformIndexing,
         "descriptor indexing");
    need(f.descriptorBindingStorageImageUpdateAfterBind && f.shaderStorageImageArrayNonUniformIndexing &&
             f.shaderStorageBufferArrayNonUniformIndexing && r.features.features.shaderStorageImageArrayDynamicIndexing &&
             r.features.features.shaderStorageImageReadWithoutFormat && r.features.features.shaderStorageImageWriteWithoutFormat,
         "storage descriptor indexing (compute)");
    need(r.demote.shaderDemoteToHelperInvocation, "demote to helper invocation");
    VkFormatProperties hdr{};
    vkGetPhysicalDeviceFormatProperties(physical, kHdrFormat, &hdr);
    need((hdr.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) &&
             (hdr.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT),
         "B10G11R11 render target");
    need(hasExtension(physical, VK_KHR_SWAPCHAIN_EXTENSION_NAME), VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    need(findQueueFamily(physical, surface) != UINT32_MAX, surface ? "graphics + present queue" : "graphics queue");
    return missing;
}

void describeGpu(VkPhysicalDevice physical, GpuInfo& info) {
    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    const bool hasDriver = deviceApi(physical) >= VK_API_VERSION_1_2 || hasExtension(physical, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME);
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, hasDriver ? &driver : nullptr};
    vkGetPhysicalDeviceProperties2(physical, &props);
    const VkPhysicalDeviceProperties& p = props.properties;
    info.api = "Vulkan " + versionText(p.apiVersion);
    VkPhysicalDeviceFeatures supported{};
    vkGetPhysicalDeviceFeatures(physical, &supported);
    info.bcTextures = supported.textureCompressionBC == VK_TRUE;
    info.adapter = p.deviceName;
    info.driverVersion = driver.driverInfo[0] ? driver.driverInfo : driver.driverName;
    info.vendorId = p.vendorID;
    info.deviceId = p.deviceID;
    info.uma = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    for (u32 i = 0; i < memory.memoryHeapCount; ++i) {
        const bool local = memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
        if (local && !info.uma) info.dedicatedVideoMemory += memory.memoryHeaps[i].size;
        else info.sharedSystemMemory += memory.memoryHeaps[i].size;
    }
    VkPhysicalDeviceSubgroupProperties subgroup{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &subgroup};
    vkGetPhysicalDeviceProperties2(physical, &props2);
    info.waveLaneCountMin = info.waveLaneCountMax = subgroup.subgroupSize;
}

// Among devices meeting the min spec, discrete > integrated > others. If none fit, the first device and what's missing
VkPhysicalDevice pickDevice(VkInstance instance, VkSurfaceKHR surface, std::string* missing) {
    u32 count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance, &count, devices.data());
    VkPhysicalDevice best = VK_NULL_HANDLE;
    int bestRank = -1;
    for (VkPhysicalDevice d : devices) {
        if (!missingFeatures(d, surface).empty()) continue;
        VkPhysicalDeviceProperties p{};
        vkGetPhysicalDeviceProperties(d, &p);
        const int rank = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                         : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                         : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU            ? 0
                                                                                  : 1;
        if (rank > bestRank) {
            best = d;
            bestRank = rank;
        }
    }
    if (best) {
        missing->clear();
        return best;
    }
    if (devices.empty()) {
        *missing = "no Vulkan device";
        return VK_NULL_HANDLE;
    }
    *missing = missingFeatures(devices[0], surface);
    return devices[0];
}

bool hasInstanceExtension(const char* name) {
    u32 count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> all(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, all.data());
    for (const VkExtensionProperties& e : all)
        if (std::strcmp(e.extensionName, name) == 0) return true;
    return false;
}

bool hasInstanceLayer(const char* name) {
    u32 count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    for (const VkLayerProperties& l : layers)
        if (std::strcmp(l.layerName, name) == 0) return true;
    return false;
}

VkInstance createInstance(bool withSurface, bool validation, bool* debugUtils) {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "MealKit";
    app.pEngineName = "MealKit";
    app.apiVersion = VK_API_VERSION_1_3;
    std::vector<const char*> extensions;
    if (withSurface) {
        extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#if defined(_WIN32)
        extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#elif defined(__ANDROID__)
        extensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
#elif defined(__APPLE__)
        extensions.push_back(VK_EXT_METAL_SURFACE_EXTENSION_NAME);
#elif defined(__linux__)
        // Asked for by name: a system may have only one of them. createSurface says what is missing
        for (const char* name : {"VK_KHR_xlib_surface", "VK_KHR_wayland_surface"})
            if (hasInstanceExtension(name)) extensions.push_back(name);
#endif
    }
    // macOS (MoltenVK through the Vulkan loader): the loader lists MoltenVK only when asked for portability drivers
    const bool portability = hasInstanceExtension(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portability) extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (withSurface && hasInstanceExtension(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) // HDR output (the HDR color spaces)
        extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    std::vector<const char*> layers;
    *debugUtils = false;
    if (validation) {
        if (hasInstanceLayer(kValidationLayer)) {
            layers.push_back(kValidationLayer);
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            *debugUtils = true;
            MKRHI_INFO("Vulkan validation layer enabled");
        } else {
            MKRHI_WARN("Vulkan validation layer unavailable (install the Vulkan SDK)");
        }
    }
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    if (portability) ci.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    ci.enabledExtensionCount = static_cast<u32>(extensions.size());
    ci.ppEnabledExtensionNames = extensions.data();
    ci.enabledLayerCount = static_cast<u32>(layers.size());
    ci.ppEnabledLayerNames = layers.data();
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&ci, nullptr, &instance) != VK_SUCCESS) return VK_NULL_HANDLE;
    volkLoadInstanceOnly(instance);
    return instance;
}

// Image layout transition. Only a few per frame, so stages are kept broad (Vulkan 1.0 barriers: synchronization2 isn't on 1.1 phones)
void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                  u32 mipLevels = 1, u32 layers = 1) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, mipLevels, 0, layers};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// Memory dependency between the accesses before and after
void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags srcStage, VkAccessFlags src, VkPipelineStageFlags dstStage, VkAccessFlags dst) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 1, &b, 0, nullptr, 0, nullptr);
}

VkImageView createView(VkDevice device, VkImage image, VkFormat format, VkImageAspectFlags aspect, u32 mipLevels = 1) {
    VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ci.image = image;
    ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ci.format = format;
    ci.subresourceRange = {aspect, 0, mipLevels, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    MKRHI_VK(vkCreateImageView(device, &ci, nullptr, &view));
    return view;
}

// The format a texture is created with: BC7/BC5 become RGBA8 on GPUs without BC (decoded at load)
Format storedFormat(Format f, bool bc) {
    if (bc || !isBlockCompressed(f)) return f;
    return f == Format::Bc7Srgb ? Format::Rgba8Srgb : Format::Rgba8Unorm;
}

VkFormat toVk(Format f) {
    switch (f) {
    case Format::R8Unorm: return VK_FORMAT_R8_UNORM;
    case Format::Rgba8Srgb: return VK_FORMAT_R8G8B8A8_SRGB;
    case Format::Bc7Unorm: return VK_FORMAT_BC7_UNORM_BLOCK;
    case Format::Bc7Srgb: return VK_FORMAT_BC7_SRGB_BLOCK;
    case Format::Bc5Unorm: return VK_FORMAT_BC5_UNORM_BLOCK;
    case Format::Rgb9e5: return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
    case Format::Rgba16Float: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case Format::R32Float: return VK_FORMAT_R32_SFLOAT;
    default: return VK_FORMAT_R8G8B8A8_UNORM;
    }
}

} // namespace

void checkVk(VkResult result, const char* expr, const char* file, int line) {
    if (result == VK_SUCCESS) return;
    MKRHI_FATAL("Vulkan call failed (%s, %d)\n%s\n%s:%d", resultName(result), static_cast<int>(result), expr, file, line);
}
#define VK MKRHI_VK

// ---------------------------------------------------------------- Impl

bool Device::Impl::surfaceFormat(DisplayMode mode, VkSurfaceFormatKHR* out) const {
    if (mode == DisplayMode::Sdr) {
        *out = {swapchainFormat, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        return true;
    }
    if (!colorSpaces || !surface) return false;
    u32 count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data());
    static constexpr VkSurfaceFormatKHR hdr10[] = {{VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT},
                                                   {VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT}};
    static constexpr VkSurfaceFormatKHR scRgb[] = {{VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT}};
    const VkSurfaceFormatKHR* want = mode == DisplayMode::Hdr10 ? hdr10 : scRgb;
    for (u32 i = 0; i < (mode == DisplayMode::Hdr10 ? 2u : 1u); ++i)
        for (const VkSurfaceFormatKHR& f : formats)
            if (f.format == want[i].format && f.colorSpace == want[i].colorSpace) {
                *out = f;
                return true;
            }
    return false;
}

// The canvas of the HDR display modes follows the window's size (outside a frame)
void Device::Impl::ensureCanvas(Device& owner) {
    const bool want = displayMode != DisplayMode::Sdr;
    if (canvas && (!want || targets[canvas.id - 1].width != width || targets[canvas.id - 1].height != height)) {
        owner.destroyRenderTarget(canvas);
        canvas = {};
    }
    if (want && !canvas && width && height) canvas = owner.createRenderTarget(width, height, TargetKind::Canvas);
}

bool Device::Impl::createSwapchain() {
    if (displayMode != DisplayMode::Sdr && !simulated) { // HDR was switched off, or the window is on another display
        VkSurfaceFormatKHR format{};
        if (!surfaceFormat(displayMode, &format)) {
            MKRHI_INFO("The display no longer takes HDR output");
            displayMode = DisplayMode::Sdr;
            presentFormat = swapchainFormat;
            presentSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
            if (imguiReformat) imguiReformat(this);
            swapchainDirty = true;
            return false; // whoever draws has to know before the next frame
        }
    }
    VkSurfaceCapabilitiesKHR caps{};
    MKRHI_VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) extent = {width, height};
    // A rotated screen (landscape game on a portrait phone) is drawn unrotated at the window's size and the compositor turns it
    // (no pre-rotation in the shaders; Android then reports VK_SUBOPTIMAL_KHR on present, see endFrame)
    const bool identity = caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
    extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    if (extent.width == 0 || extent.height == 0) return false; // minimized

    u32 imageCount = std::max(caps.minImageCount, 3u);
    if (caps.maxImageCount) imageCount = std::min(imageCount, caps.maxImageCount);

    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface;
    ci.minImageCount = imageCount;
    ci.imageFormat = presentFormat;
    ci.imageColorSpace = presentSpace;
    ci.imageExtent = extent;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = identity ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
    // Opaque where offered; Android surfaces often offer only INHERIT
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (VkCompositeAlphaFlagBitsKHR a : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                                          VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
        if (caps.supportedCompositeAlpha & a) {
            ci.compositeAlpha = a;
            break;
        }
    // Vsync off: allow tearing (IMMEDIATE), otherwise MAILBOX. Same as DX12's ALLOW_TEARING
    ci.presentMode = swapchainVsync         ? VK_PRESENT_MODE_FIFO_KHR
                     : immediateSupported   ? VK_PRESENT_MODE_IMMEDIATE_KHR
                     : mailboxSupported     ? VK_PRESENT_MODE_MAILBOX_KHR
                                            : VK_PRESENT_MODE_FIFO_KHR;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = swapchain;
    VkSwapchainKHR created = VK_NULL_HANDLE;
    VK(vkCreateSwapchainKHR(device, &ci, nullptr, &created));
    destroySwapchain(); // the previous one (the GPU was already waited on)
    swapchain = created;
    width = extent.width;
    height = extent.height;

    u32 count = 0;
    vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr);
    std::vector<VkImage> images(count);
    vkGetSwapchainImagesKHR(device, swapchain, &count, images.data());
    swapImages.resize(count);
    for (u32 i = 0; i < count; ++i) {
        SwapImage& s = swapImages[i];
        s.image = images[i];
        s.overlayView = createView(device, s.image, presentFormat, VK_IMAGE_ASPECT_COLOR_BIT);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK(vkCreateSemaphore(device, &si, nullptr, &s.renderFinished));
    }
    if (presentSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT && hdrMetadata) { // what the picture was made for; the display's own numbers aren't known here
        VkHdrMetadataEXT md{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
        md.displayPrimaryRed = {0.708f, 0.292f}, md.displayPrimaryGreen = {0.170f, 0.797f}, md.displayPrimaryBlue = {0.131f, 0.046f};
        md.whitePoint = {0.3127f, 0.3290f};
        md.maxLuminance = 1000.0f, md.minLuminance = 0.001f;
        md.maxContentLightLevel = 1000.0f, md.maxFrameAverageLightLevel = 400.0f;
        vkSetHdrMetadataEXT(device, 1, &swapchain, &md);
    }
    swapchainDirty = false;
    return true;
}

void Device::Impl::destroySwapchain() {
    for (SwapImage& s : swapImages) {
        forgetView(s.overlayView);
        vkDestroyImageView(device, s.overlayView, nullptr);
        vkDestroySemaphore(device, s.renderFinished, nullptr);
    }
    swapImages.clear();
    if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
    swapchain = VK_NULL_HANDLE;
}

void Device::Impl::endRendering() {
    if (bound == Bound::None) return;
    vkCmdEndRenderPass(current());
    bound = Bound::None;
}

void Device::Impl::beginOverlay(const f32* clearColor) {
    endRendering();
    VkCommandBuffer list = current();
    if (canvas) {
        const TextureEntry& image = textures[targets[canvas.id - 1].texture - 1];
        if (!canvasIsTarget)
            imageBarrier(list, image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        canvasIsTarget = true;
        beginPass(renderPass(kCanvasFormat, VK_FORMAT_UNDEFINED, clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
                             VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE),
                  image.view, VK_NULL_HANDLE, width, height, clearColor, 0.0f);
        boundFormat = kCanvasFormat;
        bound = Bound::Overlay;
        return;
    }
    const SwapImage& s = swapImages[imageIndex];
    if (!imageIsTarget) {
        imageBarrier(list, s.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        imageIsTarget = true;
    }
    beginPass(renderPass(swapchainFormat, VK_FORMAT_UNDEFINED, clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
                         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE),
              s.overlayView, VK_NULL_HANDLE, width, height, clearColor, 0.0f);
    boundFormat = swapchainFormat;
    bound = Bound::Overlay;
}

// Render passes stand in for dynamic rendering (not on 1.1 phones): one per attachment format and load/store combination,
// made on first use. Attachments stay in their attachment layouts; the explicit barriers around a pass do the transitions
VkRenderPass Device::Impl::renderPass(VkFormat color, VkFormat depth, VkAttachmentLoadOp colorLoad, VkAttachmentLoadOp depthLoad,
                                      VkAttachmentStoreOp depthStore, bool depthReadOnly) {
    for (const RenderPassEntry& e : renderPasses)
        if (e.color == color && e.depth == depth && e.colorLoad == colorLoad && e.depthLoad == depthLoad && e.depthStore == depthStore &&
            e.depthReadOnly == depthReadOnly)
            return e.pass;
    VkAttachmentDescription attachments[2] = {};
    u32 count = 0;
    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depthRef{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    if (color != VK_FORMAT_UNDEFINED) {
        VkAttachmentDescription& a = attachments[count];
        a.format = color;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = colorLoad;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorRef.attachment = count++;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
    }
    if (depth != VK_FORMAT_UNDEFINED) {
        VkAttachmentDescription& a = attachments[count];
        a.format = depth;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = depthLoad;
        a.storeOp = depthStore;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = a.finalLayout =
            depthReadOnly ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthRef.layout = a.initialLayout;
        depthRef.attachment = count++;
        subpass.pDepthStencilAttachment = &depthRef;
    }
    // Explicit dependencies on everything before and after the pass: the implicit ones carry no memory dependency, so a pass that
    // loads what the previous one stored (the back buffer: post, then UI) would otherwise rely on luck
    VkSubpassDependency dependencies[2] = {};
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    for (VkSubpassDependency& d : dependencies) {
        // The side inside the pass may name only graphics stages (VUID-VkRenderPassCreateInfo-pDependencies-00837, 00838)
        d.srcStageMask = d.srcSubpass == VK_SUBPASS_EXTERNAL ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT;
        d.dstStageMask = d.dstSubpass == VK_SUBPASS_EXTERNAL ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT;
        d.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        d.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    }
    VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ci.attachmentCount = count;
    ci.pAttachments = attachments;
    ci.subpassCount = 1;
    ci.pSubpasses = &subpass;
    ci.dependencyCount = 2;
    ci.pDependencies = dependencies;
    VkRenderPass pass = VK_NULL_HANDLE;
    VK(vkCreateRenderPass(device, &ci, nullptr, &pass));
    renderPasses.push_back({color, depth, colorLoad, depthLoad, depthStore, depthReadOnly, pass});
    return pass;
}

void Device::Impl::beginPass(VkRenderPass pass, VkImageView color, VkImageView depth, u32 w, u32 h, const f32* clearColor,
                             f32 clearDepth) {
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    for (const FramebufferEntry& e : framebuffers)
        if (e.pass == pass && e.color == color && e.depth == depth && e.width == w && e.height == h) framebuffer = e.framebuffer;
    if (!framebuffer) {
        VkImageView views[2];
        u32 count = 0;
        if (color) views[count++] = color;
        if (depth) views[count++] = depth;
        VkFramebufferCreateInfo ci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        ci.renderPass = pass;
        ci.attachmentCount = count;
        ci.pAttachments = views;
        ci.width = w;
        ci.height = h;
        ci.layers = 1;
        VK(vkCreateFramebuffer(device, &ci, nullptr, &framebuffer));
        framebuffers.push_back({pass, color, depth, w, h, framebuffer});
    }
    VkClearValue clears[2] = {};
    u32 count = 0;
    if (color) {
        if (clearColor) std::memcpy(clears[count].color.float32, clearColor, sizeof(f32) * 4);
        ++count;
    }
    if (depth) clears[count++].depthStencil.depth = clearDepth;
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = framebuffer;
    bi.renderArea = {{0, 0}, {w, h}};
    bi.clearValueCount = count;
    bi.pClearValues = clears;
    vkCmdBeginRenderPass(current(), &bi, VK_SUBPASS_CONTENTS_INLINE);
}

// Drops the framebuffers that use a view about to be destroyed (render targets, swap chain images)
void Device::Impl::forgetView(VkImageView view) {
    if (!view) return;
    for (size_t i = framebuffers.size(); i-- > 0;) {
        if (framebuffers[i].color != view && framebuffers[i].depth != view) continue;
        vkDestroyFramebuffer(device, framebuffers[i].framebuffer, nullptr);
        framebuffers[i] = framebuffers.back();
        framebuffers.pop_back();
    }
}

VkCommandBuffer Device::Impl::beginImmediate() {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = immediatePool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer list = VK_NULL_HANDLE;
    VK(vkAllocateCommandBuffers(device, &ai, &list));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK(vkBeginCommandBuffer(list, &bi));
    return list;
}

void Device::Impl::endImmediate(VkCommandBuffer list) {
    VK(vkEndCommandBuffer(list));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &list;
    VK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
    VK(vkQueueWaitIdle(queue));
    vkFreeCommandBuffers(device, immediatePool, 1, &list);
}

u32 Device::Impl::allocTextureSlot() {
    if (freeTextureSlots.empty()) MKRHI_FATAL("Bindless texture slots exhausted (%u)", kMaxTextures);
    const u32 slot = freeTextureSlots.back();
    freeTextureSlots.pop_back();
    return slot;
}

// The window's surface (init, setWindow). Empty string if made, else why not
std::string Device::Impl::createSurface(void* window) {
    [[maybe_unused]] auto failed = [](const char* why) { return std::string(why); };
#if defined(_WIN32)
    VkWin32SurfaceCreateInfoKHR si{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    si.hwnd = static_cast<HWND>(window);
    si.hinstance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(si.hwnd, GWLP_HINSTANCE));
    VK(vkCreateWin32SurfaceKHR(instance, &si, nullptr, &surface));
#elif defined(__ANDROID__)
    VkAndroidSurfaceCreateInfoKHR si{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    si.window = static_cast<ANativeWindow*>(window);
    if (!si.window) return failed("No Android window for the Vulkan surface");
    VK(vkCreateAndroidSurfaceKHR(instance, &si, nullptr, &surface));
#elif defined(__APPLE__)
    // macOS: the host's CAMetalLayer (platform/macos Window, or a bare layer in the tests); MoltenVK draws into its drawables
    VkMetalSurfaceCreateInfoEXT si{VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT};
    si.pLayer = static_cast<const CAMetalLayer*>(window);
    if (!si.pLayer) return failed("No CAMetalLayer for the Vulkan surface");
    VK(vkCreateMetalSurfaceEXT(instance, &si, nullptr, &surface));
#elif defined(__linux__)
    // VK_KHR_xlib_surface without vulkan_xlib.h: Xlib's macros (None, Always, Bool) would collide with mkrhi names
    struct XlibSurfaceCreateInfo {
        VkStructureType sType;
        const void* pNext;
        VkFlags flags;
        void* dpy;
        unsigned long window;
    };
    using CreateXlibSurface = VkResult(VKAPI_PTR*)(VkInstance, const XlibSurfaceCreateInfo*, const VkAllocationCallbacks*,
                                                   VkSurfaceKHR*);
    const auto* xlib = static_cast<const XlibWindow*>(window);
    if (xlib && xlib->waylandDisplay && xlib->waylandSurface) { // vulkan_wayland.h needs the Wayland headers
        struct WaylandSurfaceCreateInfo {
            VkStructureType sType;
            const void* pNext;
            VkFlags flags;
            void* display;
            void* surface;
        };
        using CreateWaylandSurface = VkResult(VKAPI_PTR*)(VkInstance, const WaylandSurfaceCreateInfo*, const VkAllocationCallbacks*, VkSurfaceKHR*);
        const auto createWayland = reinterpret_cast<CreateWaylandSurface>(vkGetInstanceProcAddr(instance, "vkCreateWaylandSurfaceKHR"));
        if (!createWayland) return failed("Vulkan Wayland surface support (VK_KHR_wayland_surface) is missing");
        const WaylandSurfaceCreateInfo wayland{VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR, nullptr, 0, xlib->waylandDisplay, xlib->waylandSurface};
        VK(createWayland(instance, &wayland, nullptr, &surface));
        return {};
    }
    const auto createSurface =
        reinterpret_cast<CreateXlibSurface>(vkGetInstanceProcAddr(instance, "vkCreateXlibSurfaceKHR"));
    if (!xlib || !xlib->display || !createSurface) return failed("Vulkan X11 surface support (VK_KHR_xlib_surface) is missing");
    const XlibSurfaceCreateInfo si{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR, nullptr, 0, xlib->display, xlib->window};
    VK(createSurface(instance, &si, nullptr, &surface));
#else
    return failed("Vulkan surfaces aren't implemented on this OS");
#endif
    return {};
}

// ---------------------------------------------------------------- Device

Device::~Device() { shutdown(); }

bool Device::init(const DeviceDesc& desc) {
    if (desc.beforeDeviceCreate) desc.beforeDeviceCreate(false); // capture tools must be loaded before the device to intercept the API
    m = new Impl();
    m->hwnd = desc.window;
    m->width = desc.width;
    m->height = desc.height;
    m->cmd.m_device = this;
    auto fail = [&](const std::string& why) {
        m->initError = why;
        MKRHI_ERROR("%s", why.c_str());
        return false;
    };

    if (volkInitialize() != VK_SUCCESS) return fail("Vulkan is not available (" MKRHI_VULKAN_LOADER " not found). Update the GPU driver.");
    if (volkGetInstanceVersion() < VK_API_VERSION_1_1)
        return fail("Vulkan 1.1 is required, but the Vulkan loader is " + versionText(volkGetInstanceVersion()) +
                    ". Update the GPU driver.");
    bool debugUtils = false;
    m->colorSpaces = hasInstanceExtension(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    m->instance = createInstance(true, desc.debug, &debugUtils);
    if (!m->instance) return fail("Vulkan instance creation failed");
    if (debugUtils) {
        VkDebugUtilsMessengerCreateInfoEXT mi{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        mi.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        mi.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        mi.pfnUserCallback = onValidation;
        vkCreateDebugUtilsMessengerEXT(m->instance, &mi, nullptr, &m->messenger);
    }

    if (const std::string error = m->createSurface(desc.window); !error.empty()) return fail(error);

    std::string missing;
    m->physical = pickDevice(m->instance, m->surface, &missing);
    if (!m->physical) return fail("No Vulkan capable GPU found");
    describeGpu(m->physical, m->gpu);
    m->gpu.unsupported = missing.empty() ? std::string() : m->gpu.adapter + " lacks " + missing + ". Update the GPU driver.";
    const GpuInfo& gpu = m->gpu;
    MKRHI_INFO("GPU: %s | driver %s | %s | %s memory", gpu.adapter.c_str(),
                 gpu.driverVersion.empty() ? "?" : gpu.driverVersion.c_str(), gpu.api.c_str(),
                 gpu.uma ? "unified (UMA)" : "dedicated");
    if (!m->gpu.unsupported.empty()) return fail(m->gpu.unsupported);
    vkGetPhysicalDeviceProperties(m->physical, &m->properties);
    m->apiVersion = deviceApi(m->physical);
    m->bcTextures = m->gpu.bcTextures;
    if (!m->bcTextures) MKRHI_INFO("No BC texture compression on this GPU: BC7/BC5 textures are decoded to RGBA8 at load");
    m->queueFamily = findQueueFamily(m->physical, m->surface);

    // Device: one queue + only the features the engine uses
    const f32 priority = 1.0f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = m->queueFamily;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;
    RequiredFeatures r;
    VkPhysicalDeviceDescriptorIndexingFeatures& f12 = r.indexing;
    f12.runtimeDescriptorArray = VK_TRUE;
    f12.descriptorBindingPartiallyBound = VK_TRUE;
    f12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    f12.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
    f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE; // material textures (NonUniformResourceIndex)
    f12.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE; // compute (G1): g_rwTextures[] / g_rwBuffers[]
    f12.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
    f12.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
    r.demote.shaderDemoteToHelperInvocation = VK_TRUE; // discard (SPIR-V 1.3 shaders with SPV_EXT_demote_to_helper_invocation)
    VkPhysicalDeviceFeatures2& features = r.features;
    VkPhysicalDeviceFeatures supported{};
    vkGetPhysicalDeviceFeatures(m->physical, &supported);
    m->fillModeNonSolid = supported.fillModeNonSolid == VK_TRUE; // optional (editor wireframe view)
    features.features.fillModeNonSolid = supported.fillModeNonSolid;
    m->samplerAnisotropy = supported.samplerAnisotropy == VK_TRUE; // model texture sampler (no anisotropy if absent)
    features.features.samplerAnisotropy = supported.samplerAnisotropy;
    features.features.textureCompressionBC = supported.textureCompressionBC; // BC7/BC5 (all desktop GPUs; decoded at load without it)
    features.features.shaderStorageImageArrayDynamicIndexing = VK_TRUE; // checked by missingFeatures
    features.features.shaderStorageImageReadWithoutFormat = VK_TRUE;
    features.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    std::vector<const char*> extensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    if (m->apiVersion < VK_API_VERSION_1_2) extensions.push_back(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME); // core in 1.2
    if (m->apiVersion < VK_API_VERSION_1_3) extensions.push_back(VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME); // core in 1.3
    // A portability driver (MoltenVK) must have its subset extension enabled; it lists what Metal can't do
    if (hasExtension(m->physical, "VK_KHR_portability_subset")) extensions.push_back("VK_KHR_portability_subset");
    m->hdrMetadata = m->colorSpaces && hasExtension(m->physical, VK_EXT_HDR_METADATA_EXTENSION_NAME); // optional (HDR output)
    if (m->hdrMetadata) extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    m->memoryBudget = hasExtension(m->physical, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME); // optional (GPU memory numbers)
    if (m->memoryBudget) extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &features};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qi;
    dci.enabledExtensionCount = static_cast<u32>(extensions.size());
    dci.ppEnabledExtensionNames = extensions.data();
    VK(vkCreateDevice(m->physical, &dci, nullptr, &m->device));
    volkLoadDevice(m->device);
    vkGetDeviceQueue(m->device, m->queueFamily, 0, &m->queue);

    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo vi{};
    vi.vulkanApiVersion = m->apiVersion;
    vi.physicalDevice = m->physical;
    vi.device = m->device;
    vi.instance = m->instance;
    vi.pVulkanFunctions = &functions;
    if (m->memoryBudget) vi.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    VK(vmaCreateAllocator(&vi, &m->allocator));

    // Swap chain format: UNORM (post/UI write sRGB values). BGRA is common on Windows drivers
    u32 formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m->physical, m->surface, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> surfaceFormats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(m->physical, m->surface, &formatCount, surfaceFormats.data());
    for (VkFormat want : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM}) {
        for (const VkSurfaceFormatKHR& f : surfaceFormats) {
            if (f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && !m->swapchainFormat) {
                m->swapchainFormat = want;
                m->swapchainBgra = want == VK_FORMAT_B8G8R8A8_UNORM;
            }
        }
    }
    if (!m->swapchainFormat) return fail("No 8-bit RGBA swapchain format on this GPU");
    m->presentFormat = m->swapchainFormat;
    u32 modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(m->physical, m->surface, &modeCount, nullptr);
    std::vector<VkPresentModeKHR> modes(modeCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(m->physical, m->surface, &modeCount, modes.data());
    for (VkPresentModeKHR mode : modes) {
        m->immediateSupported |= mode == VK_PRESENT_MODE_IMMEDIATE_KHR;
        m->mailboxSupported |= mode == VK_PRESENT_MODE_MAILBOX_KHR;
    }
    if (!m->createSwapchain()) return fail("Swapchain creation failed (window has no size)");

    // bindless set: 0 = buffer array, 1 = texture array, 2 = static samplers (shaders/Bindless.hlsli)
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    VK(vkCreateSampler(m->device, &sci, nullptr, &m->linearClamp));
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT; // 3: model textures
    sci.anisotropyEnable = m->samplerAnisotropy ? VK_TRUE : VK_FALSE;
    sci.maxAnisotropy = 8.0f;
    VK(vkCreateSampler(m->device, &sci, nullptr, &m->linearWrap));
    constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutBinding bindings[7] = {};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kMaxBuffers, kStages, nullptr};
    bindings[1] = {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kMaxTextures, kStages, nullptr};
    bindings[2] = {2, VK_DESCRIPTOR_TYPE_SAMPLER, 1, kStages, &m->linearClamp};
    bindings[3] = {3, VK_DESCRIPTOR_TYPE_SAMPLER, 1, kStages, &m->linearWrap};
    bindings[4] = {4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kMaxTextures, kStages, nullptr}; // cubes (same indices as textures)
    bindings[5] = {5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kMaxStorageBuffers, kStages, nullptr};  // RWByteAddressBuffer (compute)
    bindings[6] = {6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kMaxStorageTextures, kStages, nullptr};  // RWTexture2D (compute)
    const VkDescriptorBindingFlags bindless =
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
    const VkDescriptorBindingFlags bindingFlags[7] = {bindless, bindless, 0, 0, bindless, bindless, bindless};
    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    flagsInfo.bindingCount = 7;
    flagsInfo.pBindingFlags = bindingFlags;
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &flagsInfo};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    li.bindingCount = 7;
    li.pBindings = bindings;
    VK(vkCreateDescriptorSetLayout(m->device, &li, nullptr, &m->setLayout));
    const VkDescriptorPoolSize sizes[4] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kMaxBuffers + kMaxStorageBuffers},
                                           {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kMaxTextures * 2},
                                           {VK_DESCRIPTOR_TYPE_SAMPLER, 2},
                                           {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kMaxStorageTextures}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    pi.maxSets = 1;
    pi.poolSizeCount = 4;
    pi.pPoolSizes = sizes;
    VK(vkCreateDescriptorPool(m->device, &pi, nullptr, &m->descriptorPool));
    VkDescriptorSetAllocateInfo sai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    sai.descriptorPool = m->descriptorPool;
    sai.descriptorSetCount = 1;
    sai.pSetLayouts = &m->setLayout;
    VK(vkAllocateDescriptorSets(m->device, &sai, &m->descriptorSet));
    for (u32 i = kMaxTextures; i > 0; --i) m->freeTextureSlots.push_back(i - 1);
    for (u32 i = kMaxBuffers; i > 1; --i) m->freeBufferSlots.push_back(i - 1); // slot 0 = the upload ring
    for (u32 i = kMaxStorageBuffers; i > 0; --i) m->freeRwBufferSlots.push_back(i - 1);
    for (u32 i = kMaxStorageTextures; i > 0; --i) m->freeRwTextureSlots.push_back(i - 1);
    const VkPushConstantRange push{kStages, 0, kPushConstantBytes};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &m->setLayout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &push;
    VK(vkCreatePipelineLayout(m->device, &pli, nullptr, &m->pipelineLayout));
    if (!desc.pipelineCache.empty()) {
        // The header (VkPipelineCacheHeaderVersionOne) is checked here: some drivers misbehave on data from another GPU/driver
        m->pipelineCachePath = desc.pipelineCache + "/pipelines.vulkan";
        std::string data;
        detail::readFile(m->pipelineCachePath, data);
        u32 header[4] = {};
        u8 uuid[VK_UUID_SIZE] = {};
        if (data.size() >= 16 + VK_UUID_SIZE) {
            std::memcpy(header, data.data(), 16);
            std::memcpy(uuid, data.data() + 16, VK_UUID_SIZE);
        }
        if (header[1] != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || header[2] != m->properties.vendorID || header[3] != m->properties.deviceID ||
            std::memcmp(uuid, m->properties.pipelineCacheUUID, VK_UUID_SIZE) != 0)
            data.clear();
        VkPipelineCacheCreateInfo cci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        cci.initialDataSize = data.size();
        cci.pInitialData = data.empty() ? nullptr : data.data();
        if (vkCreatePipelineCache(m->device, &cci, nullptr, &m->pipelineCache) != VK_SUCCESS) m->pipelineCache = VK_NULL_HANDLE;
        if (m->pipelineCache) detail::createDirectories(desc.pipelineCache);
    }

    // Upload ring: one memory block the CPU writes and the GPU reads (GPU memory itself on UMA), g_buffers[0]
    const u64 ringBytes = kUploadBytesPerFrame * kFramesInFlight;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = ringBytes;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info{};
    VK(vmaCreateBuffer(m->allocator, &bci, &aci, &m->uploadBuffer, &m->uploadAllocation, &info));
    m->uploadCpu = static_cast<u8*>(info.pMappedData);
    const VkDescriptorBufferInfo ringInfo{m->uploadBuffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = m->descriptorSet;
    write.dstBinding = 0;
    write.dstArrayElement = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &ringInfo;
    vkUpdateDescriptorSets(m->device, 1, &write, 0, nullptr);

    for (Impl::Frame& f : m->frames) {
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        ci.queueFamilyIndex = m->queueFamily;
        VK(vkCreateCommandPool(m->device, &ci, nullptr, &f.pool));
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK(vkAllocateCommandBuffers(m->device, &ai, &f.cmd));
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VK(vkCreateFence(m->device, &fi, nullptr, &f.fence));
        VkSemaphoreCreateInfo si2{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK(vkCreateSemaphore(m->device, &si2, nullptr, &f.imageAcquired));
    }
    VkCommandPoolCreateInfo ipi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    ipi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    ipi.queueFamilyIndex = m->queueFamily;
    VK(vkCreateCommandPool(m->device, &ipi, nullptr, &m->immediatePool));

    // GPU time: one query pool if the graphics queue supports timestamps (one section per frame)
    u32 familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(m->physical, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(m->physical, &familyCount, families.data());
    const u32 validBits = m->queueFamily < familyCount ? families[m->queueFamily].timestampValidBits : 0;
    if (validBits > 0 && m->properties.limits.timestampPeriod > 0.0f) {
        VkQueryPoolCreateInfo qpi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qpi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qpi.queryCount = kQueriesPerFrame * kFramesInFlight;
        if (vkCreateQueryPool(m->device, &qpi, nullptr, &m->queryPool) == VK_SUCCESS) {
            m->timestampMsPerTick = static_cast<f64>(m->properties.limits.timestampPeriod) / 1e6;
            m->timestampMask = validBits >= 64 ? ~0ull : (1ull << validBits) - 1;
        }
    }
    return true;
}

void Device::Impl::readGpuTimes(const Frame& frame, u32 base) {
    const auto ms = [&](u32 begin) {
        u64 q[2] = {};
        if (vkGetQueryPoolResults(device, queryPool, base + begin, 2, sizeof(q), q, sizeof(u64), VK_QUERY_RESULT_64_BIT) !=
            VK_SUCCESS)
            return 0.0f;
        const u64 ticks = (q[1] - q[0]) & timestampMask;
        return static_cast<f32>(static_cast<f64>(ticks) * timestampMsPerTick);
    };
    GpuTimes t;
    t.valid = true;
    t.frameMs = ms(0);
    for (u32 i = 0; i < kMaxGpuTimers; ++i)
        if (frame.timerMask & (1u << i)) t.timerMs[i] = ms(2 + 2 * i);
    gpuTimes = t;
}

const std::string& Device::initError() const {
    static const std::string none;
    return m ? m->initError : none;
}

void Device::shutdown() {
    if (!m) return;
    if (m->device) {
        vkDeviceWaitIdle(m->device);
        if (m->pipelineCache) {
            size_t size = 0;
            std::string data;
            if (vkGetPipelineCacheData(m->device, m->pipelineCache, &size, nullptr) == VK_SUCCESS && size) {
                data.resize(size);
                if (vkGetPipelineCacheData(m->device, m->pipelineCache, &size, data.data()) != VK_SUCCESS) data.clear();
                data.resize(size);
            }
            if (!data.empty() && !detail::writeFile(m->pipelineCachePath, data))
                MKRHI_WARN("Cannot write the pipeline cache %s", m->pipelineCachePath.c_str());
            vkDestroyPipelineCache(m->device, m->pipelineCache, nullptr);
        }
        for (VkPipeline p : m->pipelines) vkDestroyPipeline(m->device, p, nullptr);
        for (const std::unique_ptr<Impl::OverlayPipeline>& p : m->overlayPipelines)
            if (p && p->wide) vkDestroyPipeline(m->device, p->wide, nullptr);
        for (const Impl::FramebufferEntry& f : m->framebuffers) vkDestroyFramebuffer(m->device, f.framebuffer, nullptr);
        m->framebuffers.clear();
        for (const Impl::RenderPassEntry& r : m->renderPasses) vkDestroyRenderPass(m->device, r.pass, nullptr);
        m->renderPasses.clear();
        for (Impl::TargetEntry& t : m->targets) { // color images are deleted by textures (and depth too for depth-only targets)
            if (t.depthOnly || !t.depthImage) continue;
            vkDestroyImageView(m->device, t.depthView, nullptr);
            vmaDestroyImage(m->allocator, t.depthImage, t.depthAllocation);
        }
        for (Impl::TextureEntry& t : m->textures) {
            vkDestroyImageView(m->device, t.view, nullptr);
            vmaDestroyImage(m->allocator, t.image, t.allocation);
        }
        for (Impl::BufferEntry& b : m->buffers) vmaDestroyBuffer(m->allocator, b.buffer, b.allocation);
        if (m->uploadBuffer) vmaDestroyBuffer(m->allocator, m->uploadBuffer, m->uploadAllocation);
        for (Impl::Frame& f : m->frames) {
            vkDestroyCommandPool(m->device, f.pool, nullptr);
            vkDestroyFence(m->device, f.fence, nullptr);
            vkDestroySemaphore(m->device, f.imageAcquired, nullptr);
        }
        vkDestroyCommandPool(m->device, m->immediatePool, nullptr);
        if (m->queryPool) vkDestroyQueryPool(m->device, m->queryPool, nullptr);
        vkDestroyPipelineLayout(m->device, m->pipelineLayout, nullptr);
        vkDestroyDescriptorPool(m->device, m->descriptorPool, nullptr);
        vkDestroyDescriptorSetLayout(m->device, m->setLayout, nullptr);
        vkDestroySampler(m->device, m->linearClamp, nullptr);
        vkDestroySampler(m->device, m->linearWrap, nullptr);
        m->destroySwapchain();
        if (m->allocator) vmaDestroyAllocator(m->allocator);
        vkDestroyDevice(m->device, nullptr);
    }
    if (m->surface) vkDestroySurfaceKHR(m->instance, m->surface, nullptr);
    if (m->messenger) vkDestroyDebugUtilsMessengerEXT(m->instance, m->messenger, nullptr);
    if (m->instance) vkDestroyInstance(m->instance, nullptr);
    delete m;
    m = nullptr;
}

bool Device::setWindow(void* window, u32 width, u32 height) {
    if (!m || !m->device || m->inFrame || !window) return false;
    vkDeviceWaitIdle(m->device);
    m->destroySwapchain();
    if (m->surface) vkDestroySurfaceKHR(m->instance, m->surface, nullptr);
    m->surface = VK_NULL_HANDLE;
    m->hwnd = window;
    if (const std::string error = m->createSurface(window); !error.empty()) {
        MKRHI_ERROR("%s", error.c_str());
        return false;
    }
    VkBool32 present = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(m->physical, m->queueFamily, m->surface, &present);
    if (!present) {
        MKRHI_ERROR("The new window can't be presented from the graphics queue");
        return false;
    }
    m->width = width;
    m->height = height;
    m->swapchainDirty = true; // made at the next beginFrame (the window may still be settling its size)
    return true;
}

void Device::resize(u32 width, u32 height) {
    if (!m || width == 0 || height == 0 || (width == m->width && height == m->height)) return;
    vkDeviceWaitIdle(m->device);
    m->width = width;
    m->height = height;
    m->createSwapchain();
    m->ensureCanvas(*this);
}

DisplayInfo Device::displayInfo() const {
    DisplayInfo info;
    VkSurfaceFormatKHR format{};
    if (!m || !m->device) return info;
    info.hdr10 = m->surfaceFormat(DisplayMode::Hdr10, &format);
    info.scRgb = m->surfaceFormat(DisplayMode::ScRgb, &format);
    return info;
}

DisplayMode Device::displayMode() const { return m ? m->displayMode : DisplayMode::Sdr; }

Texture Device::canvasTexture() const { return m && m->canvas ? renderTargetTexture(m->canvas) : Texture{}; }

bool Device::setDisplayMode(DisplayMode mode, bool simulate) {
    if (!m || !m->device || m->inFrame) return false;
    simulate = simulate && mode != DisplayMode::Sdr;
    if (mode == m->displayMode && simulate == m->simulated) return true;
    VkSurfaceFormatKHR format{};
    if (!m->surfaceFormat(simulate ? DisplayMode::Sdr : mode, &format)) return false;
    vkDeviceWaitIdle(m->device);
    m->displayMode = mode;
    m->simulated = simulate;
    if (format.format != m->presentFormat || format.colorSpace != m->presentSpace) {
        m->presentFormat = format.format;
        m->presentSpace = format.colorSpace;
        m->swapchainDirty = true; // made at the next beginFrame
    }
    if (mode != DisplayMode::Sdr)
        for (const std::unique_ptr<Impl::OverlayPipeline>& p : m->overlayPipelines)
            if (p && !p->wide) p->wide = m->buildPipeline(p->copy.desc, kCanvasFormat);
    if (m->imguiReformat) m->imguiReformat(m);
    m->ensureCanvas(*this);
    return true;
}

u32 Device::width() const { return m ? m->width : 0; }
u32 Device::height() const { return m ? m->height : 0; }

const GpuInfo& Device::gpu() const {
    static const GpuInfo empty{};
    return m ? m->gpu : empty;
}

Buffer Device::createBuffer(BufferUsage usage, const void* data, u64 bytes) {
    Impl::BufferEntry entry;
    entry.usage = usage;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = (usage == BufferUsage::Vertex ? VK_BUFFER_USAGE_VERTEX_BUFFER_BIT : VK_BUFFER_USAGE_INDEX_BUFFER_BIT) |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VK(vmaCreateBuffer(m->allocator, &bci, &aci, &entry.buffer, &entry.allocation, nullptr));

    VkBuffer staging = VK_NULL_HANDLE;
    VmaAllocation stagingAllocation = VK_NULL_HANDLE;
    VmaAllocationInfo info{};
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VK(vmaCreateBuffer(m->allocator, &bci, &aci, &staging, &stagingAllocation, &info));
    std::memcpy(info.pMappedData, data, bytes);
    VK(vmaFlushAllocation(m->allocator, stagingAllocation, 0, VK_WHOLE_SIZE));
    VkCommandBuffer cmd = m->beginImmediate();
    const VkBufferCopy region{0, 0, bytes};
    vkCmdCopyBuffer(cmd, staging, entry.buffer, 1, &region);
    m->endImmediate(cmd);
    vmaDestroyBuffer(m->allocator, staging, stagingAllocation);
    m->buffers.push_back(entry);
    return {static_cast<u32>(m->buffers.size())};
}

void Device::destroyBuffer(Buffer buffer) {
    if (!m || !buffer || buffer.id > m->buffers.size() || m->inFrame) return;
    Impl::BufferEntry& b = m->buffers[buffer.id - 1];
    if (!b.buffer) return;
    vkDeviceWaitIdle(m->device);
    vmaDestroyBuffer(m->allocator, b.buffer, b.allocation);
    if (b.slot != kNoSlot) m->freeBufferSlots.push_back(b.slot);
    if (b.rwSlot != kNoSlot) m->freeRwBufferSlots.push_back(b.rwSlot);
    b = {};
}

// ---------------------------------------------------------------- compute resources (G1)

Buffer Device::createStorageBuffer(u64 bytes) {
    if (m->freeBufferSlots.empty() || m->freeRwBufferSlots.empty()) MKRHI_FATAL("Storage buffer slots exhausted (%u)", kMaxStorageBuffers);
    bytes = (std::max<u64>(bytes, 4) + 3) & ~u64{3};
    Impl::BufferEntry entry;
    entry.bytes = bytes;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VK(vmaCreateBuffer(m->allocator, &bci, &aci, &entry.buffer, &entry.allocation, nullptr));
    VkCommandBuffer cmd = m->beginImmediate();
    vkCmdFillBuffer(cmd, entry.buffer, 0, VK_WHOLE_SIZE, 0);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                  VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    m->endImmediate(cmd);

    entry.slot = m->freeBufferSlots.back();
    m->freeBufferSlots.pop_back();
    entry.rwSlot = m->freeRwBufferSlots.back();
    m->freeRwBufferSlots.pop_back();
    const VkDescriptorBufferInfo info{entry.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[2] = {};
    for (u32 i = 0; i < 2; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = m->descriptorSet;
        writes[i].dstBinding = i == 0 ? 0 : 5;
        writes[i].dstArrayElement = i == 0 ? entry.slot : entry.rwSlot;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &info;
    }
    vkUpdateDescriptorSets(m->device, 2, writes, 0, nullptr);
    m->buffers.push_back(entry);
    return {static_cast<u32>(m->buffers.size())};
}

u32 Device::bufferIndex(Buffer buffer) const { return m->buffers[buffer.id - 1].slot; }
u32 Device::storageBufferIndex(Buffer buffer) const { return m->buffers[buffer.id - 1].rwSlot; }

bool Device::readBuffer(Buffer buffer, u64 offset, void* dst, u64 bytes) {
    if (!m || m->inFrame || !buffer || buffer.id > m->buffers.size()) return false;
    const Impl::BufferEntry& b = m->buffers[buffer.id - 1];
    if (!b.buffer || offset + bytes > b.bytes) return false;
    vkDeviceWaitIdle(m->device);
    VkBuffer staging = VK_NULL_HANDLE;
    VmaAllocation stagingAllocation = VK_NULL_HANDLE;
    VmaAllocationInfo info{};
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VK(vmaCreateBuffer(m->allocator, &bci, &aci, &staging, &stagingAllocation, &info));
    VkCommandBuffer cmd = m->beginImmediate();
    memoryBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_READ_BIT); // writes of the frames already finished
    const VkBufferCopy region{offset, 0, bytes};
    vkCmdCopyBuffer(cmd, b.buffer, staging, 1, &region);
    m->endImmediate(cmd);
    VK(vmaInvalidateAllocation(m->allocator, stagingAllocation, 0, VK_WHOLE_SIZE));
    std::memcpy(dst, info.pMappedData, bytes);
    vmaDestroyBuffer(m->allocator, staging, stagingAllocation);
    return true;
}

Texture Device::createStorageTexture(u32 width, u32 height, Format format) {
    if (m->freeRwTextureSlots.empty()) MKRHI_FATAL("Storage texture slots exhausted (%u)", kMaxStorageTextures);
    Impl::TextureEntry entry;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = toVk(storedFormat(format, m->bcTextures));
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VK(vmaCreateImage(m->allocator, &ici, &aci, &entry.image, &entry.allocation, nullptr));
    entry.view = createView(m->device, entry.image, ici.format, VK_IMAGE_ASPECT_COLOR_BIT);

    VkCommandBuffer cmd = m->beginImmediate(); // zero contents, shader-readable (like createTexture)
    imageBarrier(cmd, entry.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkClearColorValue zero{};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, entry.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
    imageBarrier(cmd, entry.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    m->endImmediate(cmd);

    entry.slot = m->allocTextureSlot();
    entry.rwSlot = m->freeRwTextureSlots.back();
    m->freeRwTextureSlots.pop_back();
    const VkDescriptorImageInfo sampled{VK_NULL_HANDLE, entry.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo storage{VK_NULL_HANDLE, entry.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[2] = {};
    writes[0].sType = writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = writes[1].dstSet = m->descriptorSet;
    writes[0].dstBinding = 1;
    writes[0].dstArrayElement = entry.slot;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[0].pImageInfo = &sampled;
    writes[1].dstBinding = 6;
    writes[1].dstArrayElement = entry.rwSlot;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[1].pImageInfo = &storage;
    vkUpdateDescriptorSets(m->device, 2, writes, 0, nullptr);
    m->textures.push_back(entry);
    return {static_cast<u32>(m->textures.size())};
}

u32 Device::storageTextureIndex(Texture texture) const { return m->textures[texture.id - 1].rwSlot; }

Texture Device::createTexture(u32 width, u32 height, Format format) {
    Impl::TextureEntry entry;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = toVk(storedFormat(format, m->bcTextures));
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VK(vmaCreateImage(m->allocator, &ici, &aci, &entry.image, &entry.allocation, nullptr));
    entry.view = createView(m->device, entry.image, ici.format, VK_IMAGE_ASPECT_COLOR_BIT);

    // Like DX12, starts with zero contents in the shader-readable layout
    VkCommandBuffer cmd = m->beginImmediate();
    imageBarrier(cmd, entry.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkClearColorValue zero{};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, entry.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
    imageBarrier(cmd, entry.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    m->endImmediate(cmd);

    entry.slot = m->allocTextureSlot();
    const VkDescriptorImageInfo imageInfo{VK_NULL_HANDLE, entry.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = m->descriptorSet;
    write.dstBinding = 1;
    write.dstArrayElement = entry.slot;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(m->device, 1, &write, 0, nullptr);
    m->textures.push_back(entry);
    return {static_cast<u32>(m->textures.size())};
}

RenderTarget Device::createRenderTarget(u32 width, u32 height, TargetKind kind) {
    // Color: Ldr uses the same UNORM format as the swap chain (Target::Overlay pipelines are used as is), the rest HDR
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = kind == TargetKind::Ldr ? m->swapchainFormat : kind == TargetKind::Canvas ? m->overlayFormat() : kHdrFormat;
    // Adreno (Qualcomm) corrupts compressed (UBWC) R11G11B10 targets that are loaded and blended again (the bloom chain): white and
    // black blocks around bright pixels. A mutable format keeps the driver from compressing them; other GPUs keep compression
    if (ici.format == kHdrFormat && m->properties.vendorID == 0x5143) ici.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | // readback (Capture::source)
                VK_IMAGE_USAGE_TRANSFER_DST_BIT; // cleared once below
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    Impl::TextureEntry color;
    VK(vmaCreateImage(m->allocator, &ici, &aci, &color.image, &color.allocation, nullptr));
    color.view = createView(m->device, color.image, ici.format, VK_IMAGE_ASPECT_COLOR_BIT);
    Impl::TargetEntry target;
    target.width = width;
    target.height = height;
    target.format = ici.format;

    if (kind == TargetKind::Scene) {
        VkImageCreateInfo di{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        di.imageType = VK_IMAGE_TYPE_2D;
        di.format = kDepthFormat;
        di.extent = {width, height, 1};
        di.mipLevels = 1;
        di.arrayLayers = 1;
        di.samples = VK_SAMPLE_COUNT_1_BIT;
        di.tiling = VK_IMAGE_TILING_OPTIMAL;
        di.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT; // sampled: soft particles (beginDepthRead)
        VK(vmaCreateImage(m->allocator, &di, &aci, &target.depthImage, &target.depthAllocation, nullptr));
        target.depthView = createView(m->device, target.depthImage, kDepthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);
    }

    // Like DX12, starts in the shader-readable layout, and with zero contents (a pass that loads before anything was drawn
    // must not read leftover memory)
    VkCommandBuffer cmd = m->beginImmediate();
    imageBarrier(cmd, color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkClearColorValue zero{};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
    imageBarrier(cmd, color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    m->endImmediate(cmd);

    color.slot = m->allocTextureSlot();
    const VkDescriptorImageInfo imageInfo{VK_NULL_HANDLE, color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = m->descriptorSet;
    write.dstBinding = 1;
    write.dstArrayElement = color.slot;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(m->device, 1, &write, 0, nullptr);
    if (target.depthImage) {
        target.depthSlot = m->allocTextureSlot();
        const VkDescriptorImageInfo depthInfo{VK_NULL_HANDLE, target.depthView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        write.dstArrayElement = target.depthSlot;
        write.pImageInfo = &depthInfo;
        vkUpdateDescriptorSets(m->device, 1, &write, 0, nullptr);
    }
    m->textures.push_back(color);
    target.texture = static_cast<u32>(m->textures.size());
    m->targets.push_back(target);
    return {static_cast<u32>(m->targets.size())};
}

void Device::destroyRenderTarget(RenderTarget target) {
    if (!m || !target || target.id > m->targets.size() || m->inFrame) return;
    Impl::TargetEntry& t = m->targets[target.id - 1];
    if (!t.texture || t.depthOnly) return;
    vkDeviceWaitIdle(m->device);
    m->forgetView(t.depthView);
    m->forgetView(m->textures[t.texture - 1].view);
    if (t.depthView) vkDestroyImageView(m->device, t.depthView, nullptr);
    if (t.depthImage) vmaDestroyImage(m->allocator, t.depthImage, t.depthAllocation);
    Impl::TextureEntry& color = m->textures[t.texture - 1];
    vkDestroyImageView(m->device, color.view, nullptr);
    vmaDestroyImage(m->allocator, color.image, color.allocation);
    if (t.depthSlot) m->freeTextureSlots.push_back(t.depthSlot);
    m->freeTextureSlots.push_back(color.slot);
    color = {};
    t = {};
}

RenderTarget Device::createDepthTarget(u32 width, u32 height) {
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = kDepthFormat;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    Impl::TextureEntry depth;
    VK(vmaCreateImage(m->allocator, &ici, &aci, &depth.image, &depth.allocation, nullptr));
    depth.view = createView(m->device, depth.image, kDepthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);

    VkCommandBuffer cmd = m->beginImmediate(); // like DX12, starts in the shader-readable layout
    imageBarrier(cmd, depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    m->endImmediate(cmd);

    depth.slot = m->allocTextureSlot();
    const VkDescriptorImageInfo imageInfo{VK_NULL_HANDLE, depth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = m->descriptorSet;
    write.dstBinding = 1;
    write.dstArrayElement = depth.slot;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(m->device, 1, &write, 0, nullptr);

    Impl::TargetEntry target;
    target.depthOnly = true;
    target.width = width;
    target.height = height;
    target.depthImage = depth.image; // the image/view are owned by textures (not deleted here)
    target.depthView = depth.view;
    m->textures.push_back(depth);
    target.texture = static_cast<u32>(m->textures.size());
    m->targets.push_back(target);
    return {static_cast<u32>(m->targets.size())};
}

Texture Device::renderTargetTexture(RenderTarget target) const { return {target ? m->targets[target.id - 1].texture : 0}; }

Texture Device::createTexture(const TextureInit& given) {
    // No BC on this GPU: every face and mip decoded to RGBA8, packed in the same order (BcDecode.h)
    TextureInit init = given;
    std::vector<u8> decoded;
    if (storedFormat(given.format, m->bcTextures) != given.format) {
        init.format = storedFormat(given.format, false);
        const u32 faces = given.cube ? 6u : 1u;
        u64 total = 0;
        for (u32 face = 0; face < faces; ++face)
            for (u32 mip = 0; mip < given.mipLevels; ++mip)
                total += textureMipBytes(init.format, std::max(1u, given.width >> mip), std::max(1u, given.height >> mip));
        decoded.resize(total);
        const u8* src = static_cast<const u8*>(given.data);
        u8* dst = decoded.data();
        for (u32 face = 0; face < faces; ++face)
            for (u32 mip = 0; mip < given.mipLevels; ++mip) {
                const u32 w = std::max(1u, given.width >> mip), h = std::max(1u, given.height >> mip);
                decodeBcToRgba8(given.format, w, h, src, dst);
                src += textureMipBytes(given.format, w, h);
                dst += textureMipBytes(init.format, w, h);
            }
        init.data = decoded.data();
    }
    Impl::TextureEntry entry;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = toVk(init.format);
    const u32 layers = init.cube ? 6u : 1u;
    ici.extent = {init.width, init.height, 1};
    ici.mipLevels = init.mipLevels;
    ici.arrayLayers = layers;
    ici.flags = init.cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VK(vmaCreateImage(m->allocator, &ici, &aci, &entry.image, &entry.allocation, nullptr));
    if (init.cube) {
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = entry.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
        vci.format = ici.format;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, init.mipLevels, 0, 6};
        VK(vkCreateImageView(m->device, &vci, nullptr, &entry.view));
    } else {
        entry.view = createView(m->device, entry.image, ici.format, VK_IMAGE_ASPECT_COLOR_BIT, init.mipLevels);
    }

    // One staging buffer with each face's mips packed contiguously → copied per subresource (offsets are multiples of block/texel size)
    u64 total = 0;
    std::vector<VkBufferImageCopy> regions(init.mipLevels * layers);
    for (u32 layer = 0; layer < layers; ++layer)
        for (u32 mip = 0; mip < init.mipLevels; ++mip) {
            const u32 w = std::max(1u, init.width >> mip), h = std::max(1u, init.height >> mip);
            VkBufferImageCopy& r = regions[layer * init.mipLevels + mip];
            r.bufferOffset = total;
            r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, layer, 1};
            r.imageExtent = {w, h, 1};
            total += textureMipBytes(init.format, w, h);
        }
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = total;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo sai{};
    sai.usage = VMA_MEMORY_USAGE_AUTO;
    sai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer staging = VK_NULL_HANDLE;
    VmaAllocation stagingAllocation = VK_NULL_HANDLE;
    VmaAllocationInfo stagingInfo{};
    VK(vmaCreateBuffer(m->allocator, &bci, &sai, &staging, &stagingAllocation, &stagingInfo));
    std::memcpy(stagingInfo.pMappedData, init.data, total);
    VK(vmaFlushAllocation(m->allocator, stagingAllocation, 0, VK_WHOLE_SIZE));

    VkCommandBuffer cmd = m->beginImmediate();
    imageBarrier(cmd, entry.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 init.mipLevels, layers);
    vkCmdCopyBufferToImage(cmd, staging, entry.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, static_cast<u32>(regions.size()),
                           regions.data());
    imageBarrier(cmd, entry.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, init.mipLevels, layers);
    m->endImmediate(cmd);
    vmaDestroyBuffer(m->allocator, staging, stagingAllocation);

    entry.slot = m->allocTextureSlot();
    const VkDescriptorImageInfo imageInfo{VK_NULL_HANDLE, entry.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = m->descriptorSet;
    write.dstBinding = init.cube ? 4u : 1u;
    write.dstArrayElement = entry.slot;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(m->device, 1, &write, 0, nullptr);
    m->textures.push_back(entry);
    return {static_cast<u32>(m->textures.size())};
}

u32 Device::depthTextureIndex(RenderTarget target) const { return target ? m->targets[target.id - 1].depthSlot : 0; }

void Device::destroyTexture(Texture texture) {
    if (!m || !texture || texture.id > m->textures.size() || m->inFrame) return;
    Impl::TextureEntry& t = m->textures[texture.id - 1];
    if (!t.image) return;
    vkDeviceWaitIdle(m->device);
    m->forgetView(t.view);
    vkDestroyImageView(m->device, t.view, nullptr);
    vmaDestroyImage(m->allocator, t.image, t.allocation);
    m->freeTextureSlots.push_back(t.slot);
    t = {};
}

u32 Device::textureIndex(Texture texture) const { return m->textures[texture.id - 1].slot; }

VkRenderPass Device::Impl::pipelinePass(Target target, VkFormat color) {
    const bool shadow = target == Target::Shadow;
    return renderPass(shadow ? VK_FORMAT_UNDEFINED : color, target == Target::Scene || shadow ? kDepthFormat : VK_FORMAT_UNDEFINED, VK_ATTACHMENT_LOAD_OP_CLEAR,
                      VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE);
}

VkPipeline Device::Impl::buildPipeline(const PipelineDesc& desc, VkFormat colorFormat) {
    Impl* m = this;
    auto module = [&](const ShaderCode& code) {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = code.size;
        ci.pCode = static_cast<const u32*>(code.data);
        VkShaderModule mod = VK_NULL_HANDLE;
        VK(vkCreateShaderModule(m->device, &ci, nullptr, &mod));
        return mod;
    };
    const VkShaderModule vs = module(desc.vs), ps = module(desc.ps);
    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "VSMain"};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, ps, "PSMain"};

    std::vector<VkVertexInputAttributeDescription> attributes;
    for (size_t i = 0; i < desc.vertexAttributes.size(); ++i) {
        const VertexAttribute& a = desc.vertexAttributes[i];
        attributes.push_back({static_cast<u32>(i), 0,
                              a.format == VertexFormat::Float3     ? VK_FORMAT_R32G32B32_SFLOAT
                              : a.format == VertexFormat::Half2    ? VK_FORMAT_R16G16_SFLOAT
                              : a.format == VertexFormat::Uint16x2 ? VK_FORMAT_R16G16_UINT
                              : a.format == VertexFormat::Uint8x4  ? VK_FORMAT_R8G8B8A8_UINT
                              : a.format == VertexFormat::Snorm16x4 ? VK_FORMAT_R16G16B16A16_SNORM
                              : a.format == VertexFormat::Snorm16x2 ? VK_FORMAT_R16G16_SNORM
                                                                   : VK_FORMAT_R8G8B8A8_UNORM,
                              a.offset});
    }
    const VkVertexInputBindingDescription binding{0, desc.vertexStride, VK_VERTEX_INPUT_RATE_VERTEX};
    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (!attributes.empty()) {
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = static_cast<u32>(attributes.size());
        vertexInput.pVertexAttributeDescriptions = attributes.data();
    }
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = desc.wireframe && m->fillModeNonSolid ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    raster.cullMode = desc.cullFront ? VK_CULL_MODE_FRONT_BIT : desc.cullBack ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE; // the viewport is flipped (setViewport) so screen coordinates match DX12
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    const bool scene = desc.target == Target::Scene, shadow = desc.target == Target::Shadow;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    if ((scene && desc.depthTest) || shadow) {
        depth.depthTestEnable = VK_TRUE;
        depth.depthWriteEnable = desc.depthWrite || shadow ? VK_TRUE : VK_FALSE;
        depth.depthCompareOp = desc.depthEqual ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_GREATER; // reversed-Z
    }
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (desc.additiveBlend) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.colorBlendOp = blend.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if (desc.invertBlend) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.colorBlendOp = blend.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if (desc.multiplyBlend || desc.screenBlend) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = desc.multiplyBlend ? VK_BLEND_FACTOR_DST_COLOR : VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        blend.dstColorBlendFactor = desc.multiplyBlend ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.colorBlendOp = blend.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if (desc.premultipliedBlend) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.colorBlendOp = blend.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo colorBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    colorBlend.attachmentCount = shadow ? 0 : 1;
    colorBlend.pAttachments = &blend;
    const VkDynamicState dynamics[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamics;
    // Any render pass with the same attachment formats is compatible (load/store operations don't matter)
    const VkRenderPass pass = m->pipelinePass(desc.target, colorFormat);

    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    ci.renderPass = pass;
    ci.stageCount = 2;
    ci.pStages = stages;
    ci.pVertexInputState = &vertexInput;
    ci.pInputAssemblyState = &assembly;
    ci.pViewportState = &viewport;
    ci.pRasterizationState = &raster;
    ci.pMultisampleState = &multisample;
    ci.pDepthStencilState = &depth;
    ci.pColorBlendState = &colorBlend;
    ci.pDynamicState = &dynamic;
    ci.layout = m->pipelineLayout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult created = vkCreateGraphicsPipelines(m->device, m->pipelineCache, 1, &ci, nullptr, &pipeline);
    if (created != VK_SUCCESS) // which pipeline, so a driver that refuses one can be traced to its shaders
        MKRHI_ERROR("Graphics pipeline failed: target %d, %zu vertex attributes (stride %u), shaders %zu + %zu bytes",
                    static_cast<int>(desc.target), desc.vertexAttributes.size(), desc.vertexStride, desc.vs.size, desc.ps.size);
    VK(created);
    vkDestroyShaderModule(m->device, vs, nullptr);
    vkDestroyShaderModule(m->device, ps, nullptr);
    return pipeline;
}

VkFormat Device::Impl::colorFormat(Target target) const {
    return target == Target::Overlay ? swapchainFormat : target == Target::Present ? presentFormat : kHdrFormat;
}

Pipeline Device::createPipeline(const PipelineDesc& desc) {
    if (m->batch.open) m->batch.items.push_back({m->pipelines.size(), false, desc, {}});
    m->pipelines.push_back(m->batch.open ? VK_NULL_HANDLE : m->buildPipeline(desc, m->colorFormat(desc.target)));
    m->pipelineIsCompute.push_back(0);
    std::unique_ptr<Impl::OverlayPipeline> overlay;
    if (desc.target == Target::Overlay) {
        overlay = std::make_unique<Impl::OverlayPipeline>();
        overlay->copy.set(desc);
        if (m->displayMode != DisplayMode::Sdr) overlay->wide = m->buildPipeline(desc, kCanvasFormat);
    }
    m->overlayPipelines.push_back(std::move(overlay));
    return {static_cast<u32>(m->pipelines.size())};
}

VkPipeline Device::Impl::buildComputePipeline(const ComputePipelineDesc& desc) {
    VkShaderModuleCreateInfo mci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mci.codeSize = desc.cs.size;
    mci.pCode = static_cast<const u32*>(desc.cs.data);
    VkShaderModule mod = VK_NULL_HANDLE;
    VK(vkCreateShaderModule(device, &mci, nullptr, &mod));
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "CSMain"};
    ci.layout = pipelineLayout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VK(vkCreateComputePipelines(device, pipelineCache, 1, &ci, nullptr, &pipeline));
    vkDestroyShaderModule(device, mod, nullptr);
    return pipeline;
}

Pipeline Device::createComputePipeline(const ComputePipelineDesc& desc) {
    if (m->batch.open) m->batch.items.push_back({m->pipelines.size(), true, {}, desc});
    m->pipelines.push_back(m->batch.open ? VK_NULL_HANDLE : m->buildComputePipeline(desc));
    m->pipelineIsCompute.push_back(1);
    m->overlayPipelines.push_back(nullptr);
    return {static_cast<u32>(m->pipelines.size())};
}

void Device::beginPipelines() {
    if (m) m->batch.open = true;
}

void Device::endPipelines() {
    if (!m || !m->batch.open) return;
    m->batch.open = false;
    const std::vector<detail::PipelineBatch::Item> items = std::exchange(m->batch.items, {});
    for (const auto& item : items) // the render passes are made here, so the threads only look them up
        if (!item.compute) m->pipelinePass(item.graphics.target, m->colorFormat(item.graphics.target));
    detail::PipelineBatch::run(items, [this](const detail::PipelineBatch::Item& item) {
        m->pipelines[item.slot] = item.compute ? m->buildComputePipeline(item.cs) : m->buildPipeline(item.graphics, m->colorFormat(item.graphics.target));
    });
}

bool Device::recreatePipeline(Pipeline pipeline, const ComputePipelineDesc& desc) {
    if (!m || m->inFrame || !pipeline || pipeline.id > m->pipelines.size() || !m->pipelineIsCompute[pipeline.id - 1]) return false;
    vkDeviceWaitIdle(m->device);
    createComputePipeline(desc);
    vkDestroyPipeline(m->device, m->pipelines[pipeline.id - 1], nullptr);
    m->pipelines[pipeline.id - 1] = m->pipelines.back();
    m->pipelines.pop_back();
    m->pipelineIsCompute.pop_back();
    if (const auto& old = m->overlayPipelines[pipeline.id - 1]; old && old->wide) vkDestroyPipeline(m->device, old->wide, nullptr);
    m->overlayPipelines[pipeline.id - 1] = std::move(m->overlayPipelines.back());
    m->overlayPipelines.pop_back();
    return true;
}

bool Device::recreatePipeline(Pipeline pipeline, const PipelineDesc& desc) {
    if (!m || m->inFrame || !pipeline || pipeline.id > m->pipelines.size() || m->pipelineIsCompute[pipeline.id - 1]) return false;
    vkDeviceWaitIdle(m->device);
    const VkPipelineCache cache = m->pipelineCache; // hot reload: not cached (the file would only grow)
    m->pipelineCache = VK_NULL_HANDLE;
    createPipeline(desc); // the new one appended at the end goes into the original slot
    m->pipelineCache = cache;
    vkDestroyPipeline(m->device, m->pipelines[pipeline.id - 1], nullptr);
    m->pipelines[pipeline.id - 1] = m->pipelines.back();
    m->pipelines.pop_back();
    m->pipelineIsCompute.pop_back();
    if (const auto& old = m->overlayPipelines[pipeline.id - 1]; old && old->wide) vkDestroyPipeline(m->device, old->wide, nullptr);
    m->overlayPipelines[pipeline.id - 1] = std::move(m->overlayPipelines.back());
    m->overlayPipelines.pop_back();
    return true;
}

namespace {
// Waits for a fence in 1 s steps and logs each miss, so a wait the driver never finishes shows in the log and the caller can drop the frame
// (Mesa on Intel hung in DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT with several processes drawing at once, ROADMAP "multi-player play start hangs").
bool waitFence(VkDevice device, VkFence fence, const char* what) {
    constexpr int kTries = 5;
    for (int i = 0; i < kTries; ++i) {
        const VkResult r = vkWaitForFences(device, 1, &fence, VK_TRUE, 1'000'000'000ull);
        if (r == VK_SUCCESS) return true;
        if (r != VK_TIMEOUT) { VK(r); return false; }
        MKRHI_WARN("[Vulkan] %s: fence not signaled after %d s", what, i + 1);
    }
    return false;
}
} // namespace

void Device::waitForFrame() {
    if (!m || m->inFrame || !m->swapchain || m->swapchainDirty) return;
    const detail::WaitTimer timer(m->waitMs);
    waitFence(m->device, m->frames[m->frameIndex].fence, "waitForFrame");
}

f64 Device::waitMs() const { return m ? m->waitMs : 0.0; }

bool Device::beginFrame() {
    if (!m || m->width == 0 || m->height == 0) return false;
    if (m->swapchainDirty || !m->swapchain) {
        vkDeviceWaitIdle(m->device);
        const bool made = m->createSwapchain();
        m->ensureCanvas(*this);
        if (!made) return false;
    }
    Impl::Frame& frame = m->frames[m->frameIndex];
    VkResult acquired = VK_NOT_READY;
    {
        const detail::WaitTimer timer(m->waitMs);
        if (!waitFence(m->device, frame.fence, "beginFrame")) return false;
        acquired = vkAcquireNextImageKHR(m->device, m->swapchain, 1'000'000'000ull, frame.imageAcquired, VK_NULL_HANDLE, &m->imageIndex);
    }
    if (acquired == VK_TIMEOUT || acquired == VK_NOT_READY) { // no image in 1 s: drop this frame and rebuild the swap chain
        MKRHI_WARN("[Vulkan] vkAcquireNextImageKHR timed out, recreating the swap chain");
        m->swapchainDirty = true;
        return false;
    }
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        m->swapchainDirty = true;
        return false;
    }
    if (acquired != VK_SUBOPTIMAL_KHR) VK(acquired);
    if (frame.timed) m->readGpuTimes(frame, m->queryBase());
    frame.timed = false;
    frame.timerMask = 0;
    VK(vkResetFences(m->device, 1, &frame.fence));
    VK(vkResetCommandPool(m->device, frame.pool, 0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK(vkBeginCommandBuffer(frame.cmd, &bi));
    if (m->queryPool) {
        vkCmdResetQueryPool(frame.cmd, m->queryPool, m->queryBase(), kQueriesPerFrame);
        vkCmdWriteTimestamp(frame.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m->queryPool, m->queryBase());
    }
    m->uploadOffset = m->frameIndex * kUploadBytesPerFrame;
    m->uploadLimit = m->uploadOffset + kUploadBytesPerFrame;
    m->imageIsTarget = false;
    m->canvasIsTarget = false;
    m->bound = Impl::Bound::None;
    m->inFrame = true;
    return true;
}

CommandList& Device::cmd() { return m->cmd; }

u8* Device::allocUpload(u64 bytes, u32 alignment, u64* offset) {
    const u64 aligned = (m->uploadOffset + alignment - 1) & ~static_cast<u64>(alignment - 1);
    if (aligned + bytes > m->uploadLimit) return nullptr;
    m->uploadOffset = aligned + bytes;
    *offset = aligned;
    return m->uploadCpu + aligned;
}

u32 Device::uploadBufferIndex() const { return 0; }
bool Device::readsEveryTexture() const { return true; }

u32 Device::copyPitch(u32 width, u32 bytesPerPixel) const { return width * bytesPerPixel; }

u32 Device::copyAlignment() const {
    return std::max<u32>(16, static_cast<u32>(m->properties.limits.optimalBufferCopyOffsetAlignment));
}

void Device::endFrame(bool vsync, Capture* capture, PixelRead* reads, u32 readCount) {
    if (!m || !m->inFrame) return;
    m->endRendering();
    if (m->canvasIsTarget) m->cmd.beginPresent(), m->endRendering(); // nobody encoded it: the canvas still has to be readable next frame
    if (capture && !capture->source && m->presentFormat != m->swapchainFormat) { // not 8 bits a channel
        capture->width = capture->height = 0;
        capture->rgba.clear();
        capture = nullptr;
    }
    VkCommandBuffer cmd = m->current();
    const Impl::SwapImage& s = m->swapImages[m->imageIndex];
    const VkImageLayout current = m->imageIsTarget ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;

    VkBuffer readback = VK_NULL_HANDLE;
    VmaAllocation readbackAllocation = VK_NULL_HANDLE;
    VmaAllocationInfo readbackInfo{};
    const Impl::TargetEntry* source = capture && capture->source ? &m->targets[capture->source.id - 1] : nullptr;
    const u32 captureW = source ? source->width : m->width, captureH = source ? source->height : m->height;
    if (capture) {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = static_cast<u64>(captureW) * captureH * 4;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VK(vmaCreateBuffer(m->allocator, &bci, &aci, &readback, &readbackAllocation, &readbackInfo));
        const VkImage image = source ? m->textures[source->texture - 1].image : s.image;
        const VkImageLayout before = source ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : current;
        imageBarrier(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, before, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {captureW, captureH, 1};
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &region);
        imageBarrier(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     source ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }
    // Pixel inspector: one texel each into a shared buffer (a capture frame skips them)
    constexpr u32 kPixelSlot = 16;
    VkBuffer pixelBuffer = VK_NULL_HANDLE;
    VmaAllocation pixelAllocation = VK_NULL_HANDLE;
    VmaAllocationInfo pixelInfo{};
    if (capture || readCount > kMaxPixelReads) readCount = 0;
    if (readCount && reads) {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = static_cast<u64>(kPixelSlot) * readCount;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VK(vmaCreateBuffer(m->allocator, &bci, &aci, &pixelBuffer, &pixelAllocation, &pixelInfo));
        for (u32 i = 0; i < readCount; ++i) {
            PixelRead& read = reads[i];
            read.valid = false;
            const bool fromBack = !read.source;
            if (fromBack && (!m->imageIsTarget || m->canvas)) continue; // nothing was drawn to the back buffer this frame, or it holds a HDR display's values
            const Impl::TargetEntry* t = fromBack ? nullptr : &m->targets[read.source.id - 1];
            const u32 w = t ? t->width : m->width, h = t ? t->height : m->height;
            if (read.x >= w || read.y >= h) continue;
            const VkImage image = t ? m->textures[t->texture - 1].image : s.image;
            const VkImageLayout before = t ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : current;
            imageBarrier(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, before, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            VkBufferImageCopy region{};
            region.bufferOffset = static_cast<u64>(i) * kPixelSlot;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageOffset = {static_cast<i32>(read.x), static_cast<i32>(read.y), 0};
            region.imageExtent = {1, 1, 1};
            vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pixelBuffer, 1, &region);
            imageBarrier(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, before);
            read.valid = true; // confirmed after the GPU finishes
        }
    }
    if (!capture || source) {
        imageBarrier(cmd, s.image, VK_IMAGE_ASPECT_COLOR_BIT, current, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }
    Impl::Frame& frame = m->frames[m->frameIndex];
    if (m->queryPool) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m->queryPool, m->queryBase() + 1);
        frame.timed = true;
    }
    VK(vkEndCommandBuffer(cmd));

    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &frame.imageAcquired;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &s.renderFinished;
    VK(vkQueueSubmit(m->queue, 1, &submit, frame.fence));

    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &s.renderFinished;
    present.swapchainCount = 1;
    present.pSwapchains = &m->swapchain;
    present.pImageIndices = &m->imageIndex;
    VkResult presented = VK_SUCCESS;
    {
        const detail::WaitTimer timer(m->waitMs); // blocks on some drivers while the screen is behind
        presented = vkQueuePresentKHR(m->queue, &present);
    }
#if defined(__ANDROID__)
    // Android says suboptimal whenever the swap chain isn't pre-rotated to the screen (preTransform != currentTransform): that's
    // the compositor rotating it, not a reason to rebuild
    if (presented == VK_ERROR_OUT_OF_DATE_KHR) m->swapchainDirty = true;
    else if (presented != VK_SUBOPTIMAL_KHR) VK(presented);
#else
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR) m->swapchainDirty = true;
    else VK(presented);
#endif
    if (vsync != m->swapchainVsync) { // the present mode only changes by recreating the swap chain
        m->swapchainVsync = vsync;
        m->swapchainDirty = true;
    }

    if (pixelBuffer) {
        const bool done = waitFence(m->device, frame.fence, "pixel readback");
        if (done) VK(vmaInvalidateAllocation(m->allocator, pixelAllocation, 0, VK_WHOLE_SIZE));
        const u8* src = static_cast<const u8*>(pixelInfo.pMappedData);
        for (u32 i = 0; i < readCount; ++i) {
            if (!reads[i].valid) continue;
            if (!done) {
                reads[i].valid = false;
                continue;
            }
            std::memcpy(reads[i].texel, src + static_cast<size_t>(i) * kPixelSlot, 4);
            const bool bgra = m->swapchainBgra && !reads[i].source; // offscreen targets are RGBA8
            if (bgra) std::swap(reads[i].texel[0], reads[i].texel[2]);
        }
        if (done) vmaDestroyBuffer(m->allocator, pixelBuffer, pixelAllocation); // if the wait timed out the GPU may still write: leave it
    }
    if (readback) {
        if (!waitFence(m->device, frame.fence, "capture readback")) { capture->width = capture->height = 0; capture->rgba.clear(); return; }
        VK(vmaInvalidateAllocation(m->allocator, readbackAllocation, 0, VK_WHOLE_SIZE));
        capture->width = captureW;
        capture->height = captureH;
        capture->rgba.resize(static_cast<size_t>(captureW) * captureH * 4);
        const u8* src = static_cast<const u8*>(readbackInfo.pMappedData);
        for (size_t i = 0; i < capture->rgba.size(); i += 4) {
            capture->rgba[i + 0] = src[i + (m->swapchainBgra ? 2 : 0)];
            capture->rgba[i + 1] = src[i + 1];
            capture->rgba[i + 2] = src[i + (m->swapchainBgra ? 0 : 2)];
            capture->rgba[i + 3] = 255;
        }
        vmaDestroyBuffer(m->allocator, readback, readbackAllocation);
    }
    m->frameIndex = (m->frameIndex + 1) % kFramesInFlight;
    m->inFrame = false;
}

void Device::waitIdle() {
    if (m && m->device) vkDeviceWaitIdle(m->device);
}

const GpuTimes& Device::gpuTimes() const {
    static const GpuTimes none;
    return m ? m->gpuTimes : none;
}

GpuMemory Device::gpuMemory() const {
    if (!m || !m->allocator) return {};
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS] = {};
    vmaGetHeapBudgets(m->allocator, budgets);
    const VkPhysicalDeviceMemoryProperties* props = nullptr;
    vmaGetMemoryProperties(m->allocator, &props);
    GpuMemory out; // only device-local heaps like DX12's LOCAL segment (on UMA the system memory heap is device local)
    for (u32 i = 0; i < props->memoryHeapCount; ++i) {
        if (!(props->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
        out.used += budgets[i].usage;
        out.budget += budgets[i].budget;
    }
    return out;
}

// ---------------------------------------------------------------- CommandList

void CommandList::beginOverlay(const f32 clearColor[4]) { m_device->impl()->beginOverlay(clearColor); }

void CommandList::beginTarget(RenderTarget target, const f32 clearColor[4], f32 clearDepth, bool keepDepth) {
    Device::Impl* m = m_device->impl();
    m->endRendering();
    VkCommandBuffer list = m->current();
    const Device::Impl::TargetEntry& t = m->targets[target.id - 1];
    if (t.depthOnly) { // shadow maps: bind and clear depth only (depth is stored since shaders read it next)
        imageBarrier(list, t.depthImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        m->beginPass(m->renderPass(VK_FORMAT_UNDEFINED, kDepthFormat, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                   VK_ATTACHMENT_STORE_OP_STORE),
                     VK_NULL_HANDLE, t.depthView, t.width, t.height, nullptr, clearDepth);
        m->bound = Device::Impl::Bound::Target;
        return;
    }
    const Device::Impl::TextureEntry& image = m->textures[t.texture - 1];
    imageBarrier(list, image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (t.depthImage)
        imageBarrier(list, t.depthImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    // If not cleared, color contents are kept. Scene depth is cleared and not stored
    const VkAttachmentLoadOp colorLoad = clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    m->beginPass(m->renderPass(t.format, t.depthImage ? kDepthFormat : VK_FORMAT_UNDEFINED, colorLoad, VK_ATTACHMENT_LOAD_OP_CLEAR,
                               keepDepth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE),
                 image.view, t.depthImage ? t.depthView : VK_NULL_HANDLE, t.width, t.height, clearColor, clearDepth);
    m->boundFormat = t.format;
    m->bound = Device::Impl::Bound::Target;
}

// Soft particles: ends the scene pass and binds the same color + the depth it stored (beginTarget keepDepth) read-only, so the
// particle shader can sample the depth it also tests against. endDepthRead puts the normal pass back (color and depth loaded).
void CommandList::beginDepthRead(RenderTarget target) {
    Device::Impl* m = m_device->impl();
    m->endRendering();
    const Device::Impl::TargetEntry& t = m->targets[target.id - 1];
    if (!t.depthImage) return;
    imageBarrier(m->current(), t.depthImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    resumeDepthRead(target);
}

void CommandList::resumeDepthRead(RenderTarget target) {
    Device::Impl* m = m_device->impl();
    m->endRendering();
    const Device::Impl::TargetEntry& t = m->targets[target.id - 1];
    if (!t.depthImage) return;
    m->beginPass(m->renderPass(t.format, kDepthFormat, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD,
                               VK_ATTACHMENT_STORE_OP_STORE, true),
                 m->textures[t.texture - 1].view, t.depthView, t.width, t.height, nullptr, 0.0f);
    m->bound = Device::Impl::Bound::Target;
}

void CommandList::endDepthRead(RenderTarget target) {
    Device::Impl* m = m_device->impl();
    m->endRendering();
    const Device::Impl::TargetEntry& t = m->targets[target.id - 1];
    if (!t.depthImage) return;
    imageBarrier(m->current(), t.depthImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    m->beginPass(m->renderPass(t.format, kDepthFormat, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD,
                               VK_ATTACHMENT_STORE_OP_STORE),
                 m->textures[t.texture - 1].view, t.depthView, t.width, t.height, nullptr, 0.0f);
    m->bound = Device::Impl::Bound::Target;
}

void CommandList::copySceneColor(RenderTarget scene, RenderTarget copy) {
    Device::Impl* m = m_device->impl();
    const Device::Impl::TargetEntry& t = m->targets[scene.id - 1];
    if (!t.depthImage) return;
    m->endRendering();
    VkCommandBuffer list = m->current();
    const VkImage from = m->textures[t.texture - 1].image, to = m->textures[m->targets[copy.id - 1].texture - 1].image;
    imageBarrier(list, from, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    imageBarrier(list, to, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {t.width, t.height, 1};
    vkCmdCopyImage(list, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    imageBarrier(list, to, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    imageBarrier(list, from, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    m->beginPass(m->renderPass(t.format, kDepthFormat, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE),
                 m->textures[t.texture - 1].view, t.depthView, t.width, t.height, nullptr, 0.0f);
    m->bound = Device::Impl::Bound::Target;
}

bool CommandList::copyOverlay(RenderTarget copy, u32 x, u32 y, u32 width, u32 height) {
    Device::Impl* m = m_device->impl();
    m->endRendering();
    if (!(m->canvas ? m->canvasIsTarget : m->imageIsTarget)) return false; // nothing drawn yet
    VkCommandBuffer list = m->current();
    const VkImage from = m->canvas ? m->textures[m->targets[m->canvas.id - 1].texture - 1].image : m->swapImages[m->imageIndex].image, to = m->textures[m->targets[copy.id - 1].texture - 1].image;
    imageBarrier(list, from, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    imageBarrier(list, to, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.srcOffset = region.dstOffset = {static_cast<i32>(x), static_cast<i32>(y), 0};
    region.extent = {width, height, 1};
    vkCmdCopyImage(list, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    imageBarrier(list, to, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    imageBarrier(list, from, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    return true;
}

void CommandList::beginPresent() {
    Device::Impl* m = m_device->impl();
    if (!m->canvas) return;
    m->endRendering();
    VkCommandBuffer list = m->current();
    if (m->canvasIsTarget)
        imageBarrier(list, m->textures[m->targets[m->canvas.id - 1].texture - 1].image, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    m->canvasIsTarget = false;
    const Device::Impl::SwapImage& s = m->swapImages[m->imageIndex];
    if (!m->imageIsTarget)
        imageBarrier(list, s.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    m->imageIsTarget = true;
    constexpr f32 black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    m->beginPass(m->renderPass(m->presentFormat, VK_FORMAT_UNDEFINED, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                               VK_ATTACHMENT_STORE_OP_DONT_CARE),
                 s.overlayView, VK_NULL_HANDLE, m->width, m->height, black, 0.0f);
    m->boundFormat = m->presentFormat;
    m->bound = Device::Impl::Bound::Overlay;
}

void CommandList::endTarget(RenderTarget target) {
    Device::Impl* m = m_device->impl();
    m->endRendering();
    const Device::Impl::TargetEntry& t = m->targets[target.id - 1];
    if (t.depthOnly)
        imageBarrier(m->current(), t.depthImage, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    else
        imageBarrier(m->current(), m->textures[t.texture - 1].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void CommandList::beginTimer(u32 timer) {
    Device::Impl& d = *m_device->impl();
    if (!d.queryPool || timer >= kMaxGpuTimers) return;
    d.frames[d.frameIndex].timerMask |= 1u << timer;
    vkCmdWriteTimestamp(d.current(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, d.queryPool, d.queryBase() + 2 + 2 * timer);
}

void CommandList::endTimer(u32 timer) {
    Device::Impl& d = *m_device->impl();
    if (!d.queryPool || timer >= kMaxGpuTimers) return;
    vkCmdWriteTimestamp(d.current(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, d.queryPool, d.queryBase() + 3 + 2 * timer);
}

void CommandList::setViewport(f32 x, f32 y, f32 width, f32 height) {
    VkCommandBuffer cmd = m_device->impl()->current();
    // Flip the height negative so clip-space y points up like DX12 (Vulkan 1.1 core)
    const VkViewport viewport{x, y + height, width, -height, 0.0f, 1.0f};
    const VkRect2D scissor{{static_cast<i32>(x), static_cast<i32>(y)}, {static_cast<u32>(width), static_cast<u32>(height)}};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
}

void CommandList::setPipeline(Pipeline pipeline) {
    Device::Impl* m = m_device->impl();
    VkCommandBuffer cmd = m->current();
    const bool compute = m->pipelineIsCompute[pipeline.id - 1] != 0;
    const VkPipelineBindPoint point = compute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS;
    m->computeBound = compute;
    const auto& overlay = m->overlayPipelines[pipeline.id - 1];
    vkCmdBindPipeline(cmd, point, overlay && overlay->wide && m->boundFormat == kCanvasFormat ? overlay->wide : m->pipelines[pipeline.id - 1]);
    // The debug UI may have bound its own set, so rebind every time
    vkCmdBindDescriptorSets(cmd, point, m->pipelineLayout, 0, 1, &m->descriptorSet, 0, nullptr);
}

void CommandList::pushConstants(const void* data, u32 bytes) {
    Device::Impl* m = m_device->impl();
    // One range covers every stage, so graphics and compute pushes use the same call
    vkCmdPushConstants(m->current(), m->pipelineLayout, VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT, 0, bytes, data);
}

void CommandList::setVertexBuffer(Buffer buffer, u32) {
    Device::Impl* m = m_device->impl();
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(m->current(), 0, 1, &m->buffers[buffer.id - 1].buffer, &offset);
}

void CommandList::setIndexBuffer(Buffer buffer) {
    Device::Impl* m = m_device->impl();
    const Device::Impl::BufferEntry& b = m->buffers[buffer.id - 1];
    vkCmdBindIndexBuffer(m->current(), b.buffer, 0,
                         b.usage == BufferUsage::Index16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
}

void CommandList::drawIndexed(u32 indexCount, u32 instanceCount, u32 firstIndex) {
    vkCmdDrawIndexed(m_device->impl()->current(), indexCount, instanceCount, firstIndex, 0, 0);
}

void CommandList::drawIndexedIndirect(Buffer args, u64 offset) {
    Device::Impl* m = m_device->impl();
    vkCmdDrawIndexedIndirect(m->current(), m->buffers[args.id - 1].buffer, offset, 1, sizeof(VkDrawIndexedIndirectCommand));
}

void CommandList::draw(u32 vertexCount, u32 instanceCount) {
    vkCmdDraw(m_device->impl()->current(), vertexCount, instanceCount, 0, 0);
}

void CommandList::useTextures(const u32*, u32) {} // every texture is in the bindless arrays

void CommandList::textureBarrier(Texture texture, TextureState before, TextureState after) {
    Device::Impl* m = m_device->impl();
    m->endRendering(); // barriers/copies happen outside the render target
    auto layout = [](TextureState s) {
        return s == TextureState::CopyDst          ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
               : s == TextureState::UnorderedAccess ? VK_IMAGE_LAYOUT_GENERAL
                                                    : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    };
    imageBarrier(m->current(), m->textures[texture.id - 1].image, VK_IMAGE_ASPECT_COLOR_BIT, layout(before), layout(after));
}

void CommandList::dispatch(u32 groupsX, u32 groupsY, u32 groupsZ) {
    Device::Impl* m = m_device->impl();
    m->endRendering(); // compute runs outside a render pass
    vkCmdDispatch(m->current(), groupsX, groupsY, groupsZ);
}

void CommandList::bufferBarrier(Buffer buffer, BufferState, BufferState) {
    Device::Impl* m = m_device->impl();
    m->endRendering();
    VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; // Vulkan needs no state change for a buffer, only the dependency
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.buffer = m->buffers[buffer.id - 1].buffer;
    b.offset = 0;
    b.size = VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(m->current(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 1, &b, 0, nullptr);
}

void CommandList::uavBarrier() {
    Device::Impl* m = m_device->impl();
    m->endRendering();
    memoryBarrier(m->current(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                  VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
}

void CommandList::copyToTexture(Texture texture, u32 x, u32 y, u32 width, u32 height, u64 uploadOffset, u32 rowPitch) {
    Device::Impl* m = m_device->impl();
    m->endRendering();
    const u32 bpp = rowPitch / width;
    VkBufferImageCopy region{};
    region.bufferOffset = uploadOffset;
    region.bufferRowLength = rowPitch / bpp;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageOffset = {static_cast<i32>(x), static_cast<i32>(y), 0};
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(m->current(), m->uploadBuffer, m->textures[texture.id - 1].image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

// ---------------------------------------------------------------- GPU inspection

std::string gpuMinimumError(const GpuInfo& info) { return info.unsupported; }

bool queryGpu(GpuInfo& out, std::string* error) {
    if (volkInitialize() != VK_SUCCESS) {
        if (error) *error = "Vulkan is not available (" MKRHI_VULKAN_LOADER " not found)";
        return false;
    }
    bool debugUtils = false;
    VkInstance instance = volkGetInstanceVersion() >= VK_API_VERSION_1_1 ? createInstance(false, false, &debugUtils)
                                                                          : VK_NULL_HANDLE;
    if (!instance) {
        if (error) *error = "Vulkan 1.1 instance could not be created";
        return false;
    }
    std::string missing;
    VkPhysicalDevice physical = pickDevice(instance, VK_NULL_HANDLE, &missing);
    if (physical) {
        describeGpu(physical, out);
        out.unsupported = missing.empty() ? std::string() : out.adapter + " lacks " + missing + ". Update the GPU driver.";
    }
    vkDestroyInstance(instance, nullptr);
    if (!physical && error) *error = "No Vulkan capable GPU found";
    return physical != VK_NULL_HANDLE;
}

const char* backendName() { return "vulkan"; }

} // namespace mkrhi
