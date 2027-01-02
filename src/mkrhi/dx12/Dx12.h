#pragma once

// DX12 backend internals (only rhi/dx12/ files include this)
#include "../PipelineBatch.h"
#include "../PipelineCopy.h"
#include "../WaitTimer.h"
#include "mkrhi/Rhi.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <D3D12MemAlloc.h> // D3D12MA (third_party/d3d12ma)

#include <memory>
#include <mutex>

#if defined(TRACY_ENABLE)
#include <optional>
#include <tracy/TracyD3D12.hpp>
#endif

namespace mkrhi {

using Microsoft::WRL::ComPtr;

constexpr u32 kBackBufferCount = 3;
constexpr u64 kUploadBytesPerFrame = 8ull << 20; // about 170k instances
constexpr u32 kMaxBuffers = 256;    // g_buffers[] slots (front of the descriptor heap; slot 0 is the upload ring)
constexpr u32 kMaxTextures = 4096;  // g_textures[] slots (after that; debug UI textures also come from here)
constexpr u32 kMaxStorageBuffers = 256;  // g_rwBuffers[] UAV slots (after the textures)
constexpr u32 kMaxStorageTextures = 256; // g_rwTextures[] UAV slots (last)
constexpr u32 kRwBufferBase = kMaxBuffers + kMaxTextures;
constexpr u32 kRwTextureBase = kRwBufferBase + kMaxStorageBuffers;
constexpr u32 kHeapSlots = kRwTextureBase + kMaxStorageTextures;
constexpr u32 kNoSlot = 0xFFFFFFFFu;
constexpr DXGI_FORMAT kSwapchainFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT kHdrFormat = DXGI_FORMAT_R11G11B10_FLOAT;   // scene/bloom targets (Target::Scene/Hdr, linear)
constexpr DXGI_FORMAT kOverlayFormat = DXGI_FORMAT_R8G8B8A8_UNORM; // back buffer/Ldr targets: shaders write sRGB values (post/UI)
constexpr DXGI_FORMAT kCanvasFormat = DXGI_FORMAT_R16G16B16A16_FLOAT; // HDR display modes: what Target::Overlay draws to
constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_D32_FLOAT;
constexpr u32 kQueriesPerFrame = 2 + 2 * kMaxGpuTimers; // frame start/end + start/end per section

// A resource and the D3D12MA allocation that owns its memory. alloc is declared first so the resource is released before the memory
struct GpuResource {
    ComPtr<D3D12MA::Allocation> alloc;
    ComPtr<ID3D12Resource> res;
    ID3D12Resource* Get() const { return res.Get(); }
    ID3D12Resource* operator->() const { return res.Get(); }
    explicit operator bool() const { return res != nullptr; }
    void Reset() {
        res.Reset();
        alloc.Reset();
    }
};

void checkHr(HRESULT hr, const char* expr, const char* file, int line);
#define MKRHI_HR(expr) ::mkrhi::checkHr((expr), #expr, __FILE__, __LINE__)

struct Device::Impl {
    HWND hwnd = nullptr;
    ComPtr<IDXGIFactory6> factory;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIAdapter3> adapter3; // QueryVideoMemoryInfo (GPU memory 0 if absent)
    ComPtr<ID3D12Device> device;
    ComPtr<D3D12MA::Allocator> allocator; // after device, before every resource: released after them, before the device
    ComPtr<ID3D12CommandQueue> queue;
    // Pipeline cache (PipelineCache.h): libraryData must outlive the library (it reads from that memory).
    // File = u32 count + the stored keys + the serialized library; only stored keys are loaded (a miss is a debug layer warning)
    ComPtr<ID3D12PipelineLibrary1> library;
    std::string libraryData, libraryPath;
    std::vector<u64> libraryKeys;
    bool libraryDirty = false;
    std::mutex libraryMutex; // keys and dirty: buildPipeline runs on several threads in endPipelines (the library itself locks)

    ComPtr<IDXGISwapChain3> swapchain;
    HANDLE frameLatencyWaitable = nullptr;
    bool frameWaited = false; // waitForFrame took this frame's place in the queue already: the waitable counts, one wait per frame
    UINT swapchainFlags = 0;
    bool tearingSupported = false;

    ComPtr<ID3D12DescriptorHeap> rtvHeap; // one overlay view per back buffer (depth is in the scene target)
    UINT rtvStride = 0;
    ComPtr<ID3D12Resource> backBuffers[kBackBufferCount];
    // HDR output (setDisplayMode): the swap chain's own format (the 8-bit one in Sdr and simulated modes), and the canvas
    DXGI_FORMAT presentFormat = kSwapchainFormat;
    DisplayMode displayMode = DisplayMode::Sdr;
    bool simulated = false;
    RenderTarget canvas;
    bool canvasIsTarget = false; // in the render target state (this frame)
    void ensureCanvas(Device& owner);
    ID3D12Resource* canvasImage() const { return textures[targets[canvas.id - 1].texture - 1].resource.Get(); }
    void (*imguiReformat)(Device&) = nullptr; // the debug UI's pipeline follows overlayFormat (Dx12ImGui.cpp)
    DXGI_FORMAT overlayFormat() const { return displayMode == DisplayMode::Sdr ? kOverlayFormat : kCanvasFormat; }

    // bindless: one descriptor heap visible to shaders (kMaxBuffers buffer slots + kMaxTextures texture slots)
    ComPtr<ID3D12DescriptorHeap> srvHeap;
    UINT srvStride = 0;
    std::vector<u32> freeTextureSlots;
    std::vector<u32> freeBufferSlots, freeRwBufferSlots, freeRwTextureSlots; // storage buffers/textures (compute): slot numbers within their range

    struct Frame {
        ComPtr<ID3D12CommandAllocator> allocator;
        u64 fenceValue = 0;
        bool timed = false; // timestamps were written and submitted (read after the fence)
        u32 timerMask = 0;  // sections used this frame
    } frames[Device::kFramesInFlight];
    ComPtr<ID3D12GraphicsCommandList> list;
    CommandList cmd;

    ComPtr<ID3D12Fence> fence;
    HANDLE fenceEvent = nullptr;
    u64 fenceCounter = 0;

    GpuResource uploadBuffer; // one section per frame, persistently mapped (no copy on UMA)
    u8* uploadCpu = nullptr;
    u64 uploadOffset = 0;
    u64 uploadLimit = 0;

    ComPtr<ID3D12RootSignature> rootSignature; // shared by all pipelines
    ComPtr<ID3D12CommandSignature> drawIndexedSignature; // CommandList::drawIndexedIndirect
    struct BufferEntry {
        GpuResource resource;
        u64 bytes = 0;
        BufferUsage usage = BufferUsage::Vertex;
        u32 slot = kNoSlot, rwSlot = kNoSlot; // storage buffers: g_buffers[] / g_rwBuffers[] slots
    };
    std::vector<BufferEntry> buffers;
    struct TextureEntry {
        GpuResource resource;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        u32 slot = 0;
        u32 rwSlot = kNoSlot; // storage textures: g_rwTextures[] slot
    };
    std::vector<TextureEntry> textures;
    // Offscreen targets: RTV + SRV on the color (a slot in textures), depth only for TargetKind::Scene (per target)
    struct TargetEntry {
        u32 texture = 0; // textures index (Texture::id)
        GpuResource depth;
        ComPtr<ID3D12DescriptorHeap> rtvHeap, dsvHeap;
        ComPtr<ID3D12DescriptorHeap> dsvReadHeap; // scene targets: DSV with READ_ONLY_DEPTH (soft particles, beginDepthRead)
        u32 depthSlot = 0; // scene targets: heap slot of the R32 depth SRV
        bool depthOnly = false; // createDepthTarget: depth is textures[texture - 1] itself (R32 SRV)
    };
    std::vector<TargetEntry> targets;
    std::vector<ComPtr<ID3D12PipelineState>> pipelines;
    std::vector<u8> pipelineIsCompute; // parallel to pipelines
    struct OverlayPipeline {
        detail::PipelineCopy copy;
        ComPtr<ID3D12PipelineState> wide; // for kCanvasFormat
    };
    std::vector<std::unique_ptr<OverlayPipeline>> overlayPipelines; // parallel to pipelines, null for the other targets
    DXGI_FORMAT boundFormat = DXGI_FORMAT_UNKNOWN;                  // color format of the bound target (which of the two setPipeline takes)
    ComPtr<ID3D12PipelineState> buildPipeline(const PipelineDesc& desc, DXGI_FORMAT colorFormat);
    ComPtr<ID3D12PipelineState> buildComputePipeline(const ComputePipelineDesc& desc);
    DXGI_FORMAT colorFormat(Target target) const;
    detail::PipelineBatch batch;
    detail::LaterPipelines<ComPtr<ID3D12PipelineState>> later;
    ID3D12PipelineState* pipeline(size_t slot); // waits for one that is still being built
    bool computeBound = false;         // the current pipeline is a compute one (root constants go to the compute root)

    // GPU time: kQueriesPerFrame slots per frame, results collected into a persistently mapped readback buffer
    ComPtr<ID3D12QueryHeap> queryHeap;
    GpuResource queryReadback;
    const u64* queryCpu = nullptr;
    f64 timestampMsPerTick = 0.0;
    GpuTimes gpuTimes;
    f64 waitMs = 0.0; // Device::waitMs

    u32 width = 0, height = 0;
    u32 frameIndex = 0;
    UINT backBufferIndex = 0;
    bool inFrame = false;
    bool backBufferIsTarget = false; // changed PRESENT → RENDER_TARGET this frame
    GpuInfo gpu;
    std::string initError;
#if defined(TRACY_ENABLE)
    tracy::D3D12QueueCtx* tracyGpu = nullptr; // GPU time measurement (profile builds)
    std::optional<tracy::D3D12ZoneScope> tracyFrameZone;
#endif

    u64 signal();
    void waitForFence(u64 value);
    void waitIdle() { waitForFence(signal()); }
    void createSwapchainResources();
    void releaseSwapchainResources();
    void createRootSignature();
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpu(u32 index) const {
        return {srvHeap->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(index) * srvStride};
    }
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu(u32 index) const {
        return {srvHeap->GetGPUDescriptorHandleForHeapStart().ptr + static_cast<u64>(index) * srvStride};
    }
    u32 queryBase() const { return frameIndex * kQueriesPerFrame; }
    void resolveQueries(u32 first, u32 count) {
        list->ResolveQueryData(queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, first, count, queryReadback.Get(), first * 8ull);
    }
    void readGpuTimes(const Frame& frame, u32 base);
    // Allocates a resource from D3D12MA (sub-allocated in shared heaps). Render targets, depth and storage (UAV) resources get their own
    // committed memory: the driver zero-fills it (storage buffers rely on that) and they need no initialization before first use
    HRESULT createResource(const D3D12_HEAP_PROPERTIES& heap, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state,
                           const D3D12_CLEAR_VALUE* clear, GpuResource& out);
    u32 allocTextureSlot(); // index within the heap (kMaxBuffers or more). Fatal error when exhausted
    void freeTextureSlot(u32 heapIndex) { freeTextureSlots.push_back(heapIndex); }
};

} // namespace mkrhi
