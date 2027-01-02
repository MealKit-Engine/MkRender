#pragma once

// Vulkan backend internals (only rhi/vulkan/ files include this). Vulkan 1.1 + descriptor indexing + demote to helper (core or extensions),
// render passes and Vulkan 1.0 barriers (no dynamic rendering or synchronization2, so 1.1 phones run it too).
// Built without the SDK: headers in third_party/vulkan-headers, the loader (vulkan-1.dll, libvulkan.so.1, libvulkan.dylib/MoltenVK on macOS, MoltenVK.framework inside the app on iOS) loaded at runtime by volk, memory via VMA.
#include "../PipelineBatch.h"
#include "../PipelineCopy.h"
#include "../WaitTimer.h"
#include "mkrhi/Rhi.h"

#include <volk.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(_WIN32)
#define MKRHI_VULKAN_LOADER "vulkan-1.dll"
#elif defined(__ANDROID__)
#define MKRHI_VULKAN_LOADER "libvulkan.so"
#elif defined(__APPLE__) && TARGET_OS_IPHONE
#define MKRHI_VULKAN_LOADER "Frameworks/MoltenVK.framework"
#elif defined(__APPLE__)
#define MKRHI_VULKAN_LOADER "libvulkan.dylib or libMoltenVK.dylib"
#else
#define MKRHI_VULKAN_LOADER "libvulkan.so.1"
#endif
#include <vk_mem_alloc.h>

#include <memory>
#include <mutex>

namespace mkrhi {

VkResult loadVulkan(); // volkInitialize, or MoltenVK inside the app on iOS

constexpr u32 kMaxBuffers = 256;   // g_buffers[] (binding 0; slot 0 is the upload ring)
constexpr u32 kMaxStorageBuffers = 256; // g_rwBuffers[] (binding 5)
constexpr u32 kMaxStorageTextures = 256; // g_rwTextures[] (binding 6)
constexpr u32 kNoSlot = 0xFFFFFFFFu;
constexpr u32 kMaxTextures = 4096; // g_textures[] (binding 1)
constexpr u64 kUploadBytesPerFrame = 8ull << 20;
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr VkFormat kHdrFormat = VK_FORMAT_B10G11R11_UFLOAT_PACK32; // scene/bloom targets (Target::Scene/Hdr, linear)
constexpr VkFormat kCanvasFormat = VK_FORMAT_R16G16B16A16_SFLOAT; // HDR display modes: what Target::Overlay draws to
constexpr u32 kQueriesPerFrame = 2 + 2 * kMaxGpuTimers; // frame start/end + start/end per section

void checkVk(VkResult result, const char* expr, const char* file, int line);
#define MKRHI_VK(expr) ::mkrhi::checkVk((expr), #expr, __FILE__, __LINE__)

struct Device::Impl {
    void* hwnd = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties properties{};
    VkDevice device = VK_NULL_HANDLE;
    u32 queueFamily = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VmaAllocator allocator = VK_NULL_HANDLE;
    u32 apiVersion = 0;

    // Swap chain: one UNORM view (Target::Overlay, shaders write sRGB values). Depth is in the scene target
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchainFormat = VK_FORMAT_UNDEFINED; // UNORM (Ldr targets use this format too)
    bool swapchainBgra = false;
    // HDR output (setDisplayMode): the swap chain's own format and color space (the 8-bit ones in Sdr and simulated modes), and the canvas
    VkFormat presentFormat = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR presentSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    DisplayMode displayMode = DisplayMode::Sdr;
    bool simulated = false;
    bool colorSpaces = false; // VK_EXT_swapchain_colorspace
    bool hdrMetadata = false; // VK_EXT_hdr_metadata
    RenderTarget canvas;
    bool canvasIsTarget = false; // in the color attachment layout (this frame)
    bool surfaceFormat(DisplayMode mode, VkSurfaceFormatKHR* out) const;
    void ensureCanvas(Device& owner);
    void (*imguiReformat)(Impl*) = nullptr; // the debug UI's pipeline follows overlayFormat (VkImGui.cpp)
    VkFormat overlayFormat() const { return displayMode == DisplayMode::Sdr ? swapchainFormat : kCanvasFormat; }
    struct SwapImage {
        VkImage image = VK_NULL_HANDLE;
        VkImageView overlayView = VK_NULL_HANDLE;
        VkSemaphore renderFinished = VK_NULL_HANDLE; // present waits on it (per image)
    };
    std::vector<SwapImage> swapImages;
    bool swapchainVsync = true;
    bool swapchainDirty = false;
    bool immediateSupported = false;
    bool mailboxSupported = false;

    // bindless: one set (buffer array, texture array, static samplers), the same layout for all pipelines
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipelineCache pipelineCache = VK_NULL_HANDLE; // PipelineCache.h (null = off or while hot reloading)
    std::string pipelineCachePath;
    VkSampler linearClamp = VK_NULL_HANDLE;
    VkSampler linearWrap = VK_NULL_HANDLE; // model textures (repeat, anisotropy)
    std::vector<u32> freeTextureSlots;
    std::vector<u32> freeBufferSlots, freeRwBufferSlots, freeRwTextureSlots; // storage buffers/textures (compute)

    struct Frame {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore imageAcquired = VK_NULL_HANDLE;
        bool timed = false; // timestamps were written and submitted (read after the fence)
        u32 timerMask = 0;  // sections used this frame
    } frames[Device::kFramesInFlight];
    CommandList cmd;
    VkCommandPool immediatePool = VK_NULL_HANDLE; // copies at load time (waits for the GPU)

    VkBuffer uploadBuffer = VK_NULL_HANDLE; // one section per frame, persistently mapped
    VmaAllocation uploadAllocation = VK_NULL_HANDLE;
    u8* uploadCpu = nullptr;
    u64 uploadOffset = 0;
    u64 uploadLimit = 0;

    struct BufferEntry {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        BufferUsage usage = BufferUsage::Vertex;
        u64 bytes = 0;
        u32 slot = kNoSlot, rwSlot = kNoSlot; // storage buffers: g_buffers[] / g_rwBuffers[] slots
    };
    std::vector<BufferEntry> buffers;
    struct TextureEntry {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        u32 slot = 0;
        u32 rwSlot = kNoSlot; // storage textures: g_rwTextures[] slot
    };
    std::vector<TextureEntry> textures;
    // Offscreen targets: color image (a slot in textures, same view for read and draw), depth only for TargetKind::Scene (per target)
    struct TargetEntry {
        u32 texture = 0; // textures index (Texture::id)
        VkImage depthImage = VK_NULL_HANDLE;
        VmaAllocation depthAllocation = VK_NULL_HANDLE;
        VkImageView depthView = VK_NULL_HANDLE;
        u32 depthSlot = 0; // scene targets: bindless slot of the depth view (read in DEPTH_STENCIL_READ_ONLY_OPTIMAL)
        u32 width = 0, height = 0;
        bool depthOnly = false; // createDepthTarget: the depth image is textures[texture - 1] itself
        VkFormat format = VK_FORMAT_UNDEFINED; // color format (render pass key)
    };
    std::vector<TargetEntry> targets;
    std::vector<std::pair<u32, u64>> imguiTextures; // Texture::id → debug UI descriptor set (imguiTextureId)
    std::vector<VkPipeline> pipelines;
    std::vector<u8> pipelineIsCompute; // parallel to pipelines (the bind point)
    struct OverlayPipeline {
        detail::PipelineCopy copy;
        VkPipeline wide = VK_NULL_HANDLE; // for kCanvasFormat
    };
    std::vector<std::unique_ptr<OverlayPipeline>> overlayPipelines; // parallel to pipelines, null for the other targets
    VkFormat boundFormat = VK_FORMAT_UNDEFINED;                     // color format of the bound pass (which of the two setPipeline takes)
    // Both may run on several threads (endPipelines): they only read the device's state, and the render passes they need exist already
    VkPipeline buildPipeline(const PipelineDesc& desc, VkFormat colorFormat);
    VkPipeline buildComputePipeline(const ComputePipelineDesc& desc);
    VkFormat colorFormat(Target target) const;
    VkRenderPass pipelinePass(Target target, VkFormat color); // a render pass compatible with every pass the pipeline is used in
    detail::PipelineBatch batch;
    detail::LaterPipelines<VkPipeline> later;
    VkPipeline pipeline(size_t slot); // waits for one that is still being built
    std::mutex renderPassMutex; // pipelines are built on other threads
    bool computeBound = false;         // the current pipeline is a compute one (push constants go to the compute stage)

    // GPU time: kQueriesPerFrame slots per frame
    VkQueryPool queryPool = VK_NULL_HANDLE;
    f64 timestampMsPerTick = 0.0;
    u64 timestampMask = ~0ull; // timestampValidBits
    GpuTimes gpuTimes;
    f64 waitMs = 0.0; // Device::waitMs
    // Render passes and framebuffers made on first use (renderPass/beginPass); framebuffers go with their views (forgetView)
    struct RenderPassEntry {
        VkFormat color, depth;
        VkAttachmentLoadOp colorLoad, depthLoad;
        VkAttachmentStoreOp depthStore;
        bool depthReadOnly; // depth bound in DEPTH_STENCIL_READ_ONLY_OPTIMAL (sampled in the same pass)
        VkRenderPass pass;
    };
    std::vector<RenderPassEntry> renderPasses;
    struct FramebufferEntry {
        VkRenderPass pass;
        VkImageView color, depth;
        u32 width, height;
        VkFramebuffer framebuffer;
    };
    std::vector<FramebufferEntry> framebuffers;
    bool bcTextures = true; // textureCompressionBC: without it BC7/BC5 are decoded to RGBA8 at load
    bool memoryBudget = false;
    bool fillModeNonSolid = false;
    bool samplerAnisotropy = false; // wireframe pipelines (filled faces if absent) // VK_EXT_memory_budget (if absent, VMA estimates from its own allocations)

    u32 width = 0, height = 0;
    u32 frameIndex = 0;
    u32 imageIndex = 0;
    bool inFrame = false;
    enum class Bound : u8 { None, Overlay, Target } bound = Bound::None;
    bool imageIsTarget = false; // the back buffer was transitioned to the render target layout this frame
    GpuInfo gpu;
    std::string initError;

    VkCommandBuffer current() const { return frames[frameIndex].cmd; }
    u32 queryBase() const { return frameIndex * kQueriesPerFrame; }
    void readGpuTimes(const Frame& frame, u32 base);
    bool createSwapchain(); // false: no size (minimized), or the display stopped taking the HDR mode (then it is Sdr again)
    void destroySwapchain();
    void endRendering();
    VkRenderPass renderPass(VkFormat color, VkFormat depth, VkAttachmentLoadOp colorLoad, VkAttachmentLoadOp depthLoad,
                            VkAttachmentStoreOp depthStore, bool depthReadOnly = false);
    void beginPass(VkRenderPass pass, VkImageView color, VkImageView depth, u32 width, u32 height, const f32* clearColor, f32 clearDepth);
    void forgetView(VkImageView view);
    std::string createSurface(void* window);
    void beginOverlay(const f32* clearColor = nullptr);
    VkCommandBuffer beginImmediate();
    void endImmediate(VkCommandBuffer cmd);
    u32 allocTextureSlot();
};

} // namespace mkrhi
