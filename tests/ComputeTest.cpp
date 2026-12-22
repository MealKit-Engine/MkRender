// RHI compute without the renderer (G1): a hidden window, a storage buffer and a storage texture, three compute passes with barriers,
// then the buffer is read back and compared. DX12 and Vulkan run the same HLSL. No GPU: prints SKIP and passes, like mkrender_golden.
#include "mkrhi/Rhi.h"

#include "g_ComputeAddCS.h"
#include "g_ComputeCopyCS.h"
#include "g_ComputeFillCS.h"
#include "g_ComputeReadCS.h"
#include "g_ComputeSampleCS.h"
#include "g_LightCullCS.h"
#include "mkrender/LightCluster.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten/html5.h>
#elif defined(__APPLE__)
#include "MetalLayer.h"
#else
#include <X11/Xlib.h>
#endif

using namespace mkrhi;

namespace {

constexpr u32 kWidth = 320, kHeight = 180;
constexpr u32 kCount = 100;     // uints written by CSFill / CSAdd
constexpr u32 kTexels = 64;     // 8x8 texture, copied after the first kCount uints

struct Push {
    u32 buffer, texture, textureSrv, count, bufferSrv, buffer2, mipTexture, cube;
};
constexpr u32 kSamples = 8 + 12; // CSSample: 2D lods 0..7, cube faces at lods 0 and 1

// Mip k of the 2D texture (64×64, 7 mips) and face f / mip m of the cube (16×16, 2 mips): solid colors
u32 mipColor(u32 k) { return (k * 30) | ((255 - k * 30) << 8) | ((k * 10) << 16) | 255u << 24; }
void cubeColor(u32 face, u32 mip, f32 rgb[3]) {
    rgb[0] = 0.25f * static_cast<f32>(face + 1);
    rgb[1] = 0.5f * static_cast<f32>(mip);
    rgb[2] = 1.0f;
}
// Shared-exponent RGB9E5 (exact for these colors)
u32 packRgb9e5(const f32 rgb[3]) {
    const f32 maxc = std::fmax(rgb[0], std::fmax(rgb[1], rgb[2]));
    int e = maxc > 0.0f ? std::max(-16, static_cast<int>(std::floor(std::log2(maxc)))) + 16 : 0;
    f32 scale = std::exp2(static_cast<f32>(e - 24));
    if (std::lround(maxc / scale) == 512) {
        scale *= 2.0f;
        ++e;
    }
    u32 v = static_cast<u32>(e) << 27;
    for (int i = 0; i < 3; ++i) v |= static_cast<u32>(std::lround(rgb[i] / scale)) << (9 * i);
    return v;
}
u32 unorm(f32 v) { return static_cast<u32>(std::lround(std::fmin(std::fmax(v, 0.0f), 1.0f) * 255.0f)); }

#ifdef _WIN32
struct NativeWindow {
    HWND hwnd = nullptr;
    explicit operator bool() const { return hwnd != nullptr; }
    void* handle() { return hwnd; }
};
NativeWindow makeHiddenWindow() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MkRenderCompute";
    RegisterClassExW(&wc);
    RECT rect{0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    NativeWindow w;
    w.hwnd = CreateWindowExW(0, wc.lpszClassName, L"mkrender_compute", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr);
    return w;
}
void destroyWindow(NativeWindow& w) { if (w.hwnd) DestroyWindow(w.hwnd); }
#elif defined(__EMSCRIPTEN__)
// Browser: the page's canvas (mkrender_compute.html)
struct NativeWindow {
    WebCanvas native;
    explicit operator bool() const { return true; }
    void* handle() { return &native; }
};
NativeWindow makeHiddenWindow() {
    emscripten_set_canvas_element_size("#canvas", kWidth, kHeight);
    return {};
}
void destroyWindow(NativeWindow&) {}
#elif defined(__APPLE__)
// macOS: a bare CAMetalLayer (tests/MetalLayer.h)
struct NativeWindow {
    void* layer = nullptr;
    explicit operator bool() const { return layer != nullptr; }
    void* handle() { return layer; }
};
NativeWindow makeHiddenWindow() { return {mktest::makeMetalLayer(kWidth, kHeight)}; }
void destroyWindow(NativeWindow& w) { mktest::releaseMetalLayer(w.layer); }
#else
struct NativeWindow {
    Display* display = nullptr;
    Window window = 0;
    XlibWindow native;
    explicit operator bool() const { return window != 0; }
    void* handle() { return &native; }
};
NativeWindow makeHiddenWindow() {
    NativeWindow w;
    w.display = XOpenDisplay(nullptr);
    if (!w.display) return w;
    w.window = XCreateSimpleWindow(w.display, RootWindow(w.display, DefaultScreen(w.display)), 0, 0, kWidth, kHeight, 0, 0, 0);
    XFlush(w.display);
    w.native.display = w.display;
    w.native.window = w.window;
    return w;
}
void destroyWindow(NativeWindow& w) {
    if (!w.display) return;
    if (w.window) XDestroyWindow(w.display, w.window);
    XCloseDisplay(w.display);
}
#endif

// Forward+ light culling (shaders/LightCull.hlsl against include/mkrender/LightCluster.h)
struct CullPush {
    u32 ring, frameOffset, lightOffset, lightCount, outBuffer, tilesX, tilesY, slices, tilePx, maxPerCluster, width, height;
    f32 zNear, zFar;
    u32 pad0, pad1;
};
static_assert(sizeof(CullPush) == 64, "push constants are at most 64 bytes");

// 4×4 inverse by Gauss-Jordan (row-major)
void invertMatrix(const mkrender::Mat4& in, f32 out[16]) {
    double a[4][8];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            a[i][j] = in.m[i][j];
            a[i][4 + j] = i == j ? 1.0 : 0.0;
        }
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[pivot][c])) pivot = r;
        for (int k = 0; k < 8; ++k) std::swap(a[c][k], a[pivot][k]);
        const double d = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= d;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = a[r][c];
            for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
        }
    }
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = static_cast<f32>(a[i][4 + j]);
}

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}

} // namespace

int main() {
    setLog([](LogLevel level, const char* text, void*) {
        if (level != LogLevel::Info) std::printf("[rhi] %s\n", text);
    });
    NativeWindow window = makeHiddenWindow();
    Device device;
    DeviceDesc desc;
    desc.window = window ? window.handle() : nullptr;
    desc.width = kWidth;
    desc.height = kHeight;
    if (!window || !device.init(desc)) {
        std::printf("SKIP mkrender_compute (%s): no GPU device (%s)\n", backendName(), window ? device.initError().c_str() : "no window");
        return 0;
    }
    std::printf("mkrender_compute: %s, %s\n", backendName(), device.gpu().adapter.c_str());

    const Buffer buffer = device.createStorageBuffer((kCount + kTexels) * 4);
    const Texture texture = device.createStorageTexture(8, 8, Format::Rgba8Unorm);
    const Pipeline fill = device.createComputePipeline({{g_ComputeFillCS, sizeof(g_ComputeFillCS)}});
    const Pipeline add = device.createComputePipeline({{g_ComputeAddCS, sizeof(g_ComputeAddCS)}});
    const Pipeline copy = device.createComputePipeline({{g_ComputeCopyCS, sizeof(g_ComputeCopyCS)}});
    const Buffer buffer2 = device.createStorageBuffer((kCount + kSamples) * 4);
    const Pipeline read = device.createComputePipeline({{g_ComputeReadCS, sizeof(g_ComputeReadCS)}});
    const Pipeline sample = device.createComputePipeline({{g_ComputeSampleCS, sizeof(g_ComputeSampleCS)}});
    std::vector<u32> mipData;
    for (u32 k = 0; k < 7; ++k) mipData.insert(mipData.end(), static_cast<size_t>(64 >> k) * (64 >> k), mipColor(k));
    TextureInit mipInit;
    mipInit.width = mipInit.height = 64;
    mipInit.mipLevels = 7;
    mipInit.format = Format::Rgba8Unorm;
    mipInit.data = mipData.data();
    // destroyTexture gives its slot back: many more textures than there are slots, and the last one is what the shader samples below
    std::vector<u32> wrong(mipData.size(), 0xFF00FFFFu);
    TextureInit wrongInit = mipInit;
    wrongInit.data = wrong.data();
    for (u32 i = 0; i < 5000; ++i) device.destroyTexture(device.createTexture(wrongInit));
    const Texture mipTexture = device.createTexture(mipInit);
    std::vector<u32> cubeData;
    for (u32 face = 0; face < 6; ++face)
        for (u32 mip = 0; mip < 2; ++mip) {
            f32 rgb[3];
            cubeColor(face, mip, rgb);
            cubeData.insert(cubeData.end(), static_cast<size_t>(16 >> mip) * (16 >> mip), packRgb9e5(rgb));
        }
    TextureInit cubeInit;
    cubeInit.width = cubeInit.height = 16;
    cubeInit.mipLevels = 2;
    cubeInit.format = Format::Rgb9e5;
    cubeInit.data = cubeData.data();
    cubeInit.cube = true;
    const Texture cube = device.createTexture(cubeInit);
    check(buffer && texture && fill && add && copy && buffer2 && read && sample && mipTexture && cube, "resources and pipelines are created");

    const Push push{device.storageBufferIndex(buffer), device.storageTextureIndex(texture), device.textureIndex(texture), kCount,
                    device.bufferIndex(buffer), device.storageBufferIndex(buffer2), device.textureIndex(mipTexture),
                    device.textureIndex(cube)};
    bool drawn = false;
    for (int attempt = 0; attempt < 30 && !drawn; ++attempt) drawn = device.beginFrame();
    check(drawn, "a frame begins");
    if (drawn) {
        CommandList& cmd = device.cmd();
        cmd.bufferBarrier(buffer, BufferState::ShaderRead, BufferState::UnorderedAccess);
        cmd.textureBarrier(texture, TextureState::ShaderRead, TextureState::UnorderedAccess);
        cmd.setPipeline(fill);
        cmd.pushConstants(&push, sizeof(push));
        cmd.dispatch((kCount + 63) / 64, 1, 1);
        cmd.uavBarrier();
        cmd.setPipeline(add); // read-modify-write on what fill wrote
        cmd.pushConstants(&push, sizeof(push));
        cmd.dispatch((kCount + 63) / 64, 1, 1);
        cmd.uavBarrier();
        cmd.textureBarrier(texture, TextureState::UnorderedAccess, TextureState::ShaderRead);
        cmd.useTextures({device.textureIndex(texture), device.textureIndex(mipTexture), device.textureIndex(cube)}); // WebGPU group 2
        cmd.setPipeline(copy); // reads the texture through g_textures[]
        cmd.pushConstants(&push, sizeof(push));
        cmd.dispatch(1, 1, 1);
        cmd.bufferBarrier(buffer, BufferState::UnorderedAccess, BufferState::ShaderRead);
        cmd.bufferBarrier(buffer2, BufferState::ShaderRead, BufferState::UnorderedAccess);
        cmd.setPipeline(read); // reads the first buffer through g_buffers[]
        cmd.pushConstants(&push, sizeof(push));
        cmd.dispatch((kCount + 63) / 64, 1, 1);
        cmd.uavBarrier();
        cmd.setPipeline(sample); // texture and cube sampling, after the first kCount values
        cmd.pushConstants(&push, sizeof(push));
        cmd.dispatch(1, 1, 1);
        cmd.bufferBarrier(buffer2, BufferState::UnorderedAccess, BufferState::ShaderRead);
        device.endFrame(false);
    }
    device.waitIdle();

    // GPU timers: a dispatch inside timer 0 over a few frames, read kFramesInFlight frames late (skipped without timestamp support)
    for (u32 frame = 0; frame < Device::kFramesInFlight + 2; ++frame) {
        if (!device.beginFrame()) continue;
        CommandList& cmd = device.cmd();
        cmd.beginTimer(0);
        cmd.setPipeline(sample);
        cmd.pushConstants(&push, sizeof(push));
        cmd.bufferBarrier(buffer2, BufferState::ShaderRead, BufferState::UnorderedAccess);
        cmd.dispatch(1, 1, 1);
        cmd.bufferBarrier(buffer2, BufferState::UnorderedAccess, BufferState::ShaderRead);
        cmd.endTimer(0);
        device.endFrame(false);
    }
    device.waitIdle();
    const GpuTimes& times = device.gpuTimes();
    // Virtual GPUs (MoltenVK on a CI runner) report timestamp support but every value reads 0
    if (times.valid && times.frameMs == 0.0f && times.timerMs[0] == 0.0f) {
        std::printf("  GPU timers read 0 on this device, not checked\n");
    } else if (times.valid) {
        // A section can measure 0 where timestamps are coarse (browsers quantize them)
        check(times.frameMs > 0.0f && times.timerMs[0] >= 0.0f && times.timerMs[0] <= times.frameMs, "GPU timers: frame and section times");
        std::printf("  GPU frame %.4f ms, timer 0 %.4f ms\n", times.frameMs, times.timerMs[0]);
    } else {
        std::printf("  GPU timers not available\n");
    }

    std::vector<u32> out(kCount + kTexels, 0xDEADBEEFu);
    check(device.readBuffer(buffer, 0, out.data(), out.size() * 4), "readBuffer");
    u32 badValues = 0, badTexels = 0;
    for (u32 i = 0; i < kCount; ++i) badValues += out[i] != i * 3 + 1 + 1000;
    for (u32 i = 0; i < kTexels; ++i) {
        const u32 expect = (i % 8) * 32 | ((i / 8) * 32) << 8 | 255u << 24;
        badTexels += out[kCount + i] != expect;
    }
    check(badValues == 0, "buffer: fill then add, ordered by uavBarrier");
    check(badTexels == 0, "texture: written as UAV, read through g_textures[] after the state change");
    std::vector<u32> out2(kCount + kSamples, 0xDEADBEEFu);
    check(device.readBuffer(buffer2, 0, out2.data(), out2.size() * 4), "readBuffer (second buffer)");
    u32 badReads = 0;
    for (u32 i = 0; i < kCount; ++i) badReads += out2[i] != (i * 3 + 1 + 1000) * 2;
    check(badReads == 0, "buffer: read through g_buffers[] in ShaderRead");
    u32 badMips = 0, badFaces = 0;
    for (u32 lod = 0; lod < 8; ++lod) badMips += out2[kCount + lod] != mipColor(std::min(lod, 6u));
    for (u32 i = 0; i < 12; ++i) {
        f32 rgb[3];
        cubeColor(i % 6, i / 6, rgb);
        const u32 expect = unorm(rgb[0] * 0.5f) | unorm(rgb[1] * 0.5f) << 8 | unorm(rgb[2] * 0.5f) << 16 | 255u << 24;
        badFaces += out2[kCount + 8 + i] != expect;
    }
    check(badMips == 0, "2D texture: each mip level, past the last mip clamped");
    check(badFaces == 0, "cube: each face and mip");
    if (badMips || badFaces)
        std::printf("  bad mips %u / 8, bad cube samples %u / 12 (lod 0: %08x, lod 7: %08x, cube +X mip 1: %08x)\n", badMips, badFaces,
                    out2[kCount], out2[kCount + 7], out2[kCount + 14]);
    if (badValues || badTexels) std::printf("  bad values %u / %u, bad texels %u / %u (first: %08x %08x)\n", badValues, kCount, badTexels, kTexels, out[0], out[kCount]);


    // Forward+ light culling: the compute pass over a 1280×720 grid and 200 lights, read back and compared with the CPU reference. A light on the
    // border of a cluster can go either way through rounding, so the GPU list must hold every light the reference finds with a 1 cm smaller radius
    // and none that the reference misses with a 1 cm larger one
    {
        using namespace mkrender;
        constexpr u32 kW = 1280, kH = 720, kLights = 200, kMaxPer = 256;
        const ClusterGrid grid = makeClusterGrid(kW, kH, 64, 24, 0.1f, 200.0f);
        const Vec3 eye{3.0f, 2.0f, -4.0f}, target{-1.0f, 1.0f, 12.0f};
        const Mat4 view = lookAtLH(eye, target, {0.0f, 1.0f, 0.0f});
        const Mat4 viewProj = view * perspectiveReversedZ(1.0f, static_cast<f32>(kW) / kH, 0.1f, 400.0f);
        ClusterCamera cam;
        invertMatrix(viewProj, cam.invViewProj);
        cam.position = eye;
        cam.forward = normalize(target - eye);

        std::vector<f32> lights(static_cast<size_t>(kLights) * 16, 0.0f);
        u32 seed = 12345;
        auto rnd = [&seed]() {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<f32>(seed >> 8) / 16777216.0f;
        };
        for (u32 i = 0; i < kLights; ++i) {
            f32* e = &lights[static_cast<size_t>(i) * 16];
            e[0] = rnd() * 60.0f - 30.0f;
            e[1] = rnd() * 8.0f;
            e[2] = rnd() * 90.0f - 20.0f;
            e[3] = 1.0f + rnd() * 9.0f;
            e[4] = e[5] = e[6] = 1.0f;
        }
        std::vector<f32> smaller = lights, larger = lights;
        for (u32 i = 0; i < kLights; ++i) {
            smaller[static_cast<size_t>(i) * 16 + 3] -= 0.01f;
            larger[static_cast<size_t>(i) * 16 + 3] += 0.01f;
        }
        std::vector<u32> low, high;
        cullLightsCpu(grid, cam, smaller.data(), kLights, kMaxPer, low);
        cullLightsCpu(grid, cam, larger.data(), kLights, kMaxPer, high);

        const u32 stride = clusterStride(kMaxPer);
        const Buffer cullOut = device.createStorageBuffer(static_cast<u64>(grid.count()) * stride * 4);
        const Pipeline cull = device.createComputePipeline({{g_LightCullCS, sizeof(g_LightCullCS)}});
        check(cullOut && cull, "light cull: buffer and pipeline");
        bool cullDrawn = false;
        for (int attempt = 0; attempt < 30 && !cullDrawn; ++attempt) cullDrawn = device.beginFrame();
        check(cullDrawn, "light cull: a frame begins");
        if (cullDrawn && cullOut && cull) {
            constexpr u32 kFrameBytes = 704; // FrameConstants: only cameraPos (64), invViewProj (224) and shadowForward (624) are read
            u64 frameOffset = 0, lightOffset = 0;
            u8* frameCpu = device.allocUpload(kFrameBytes, 256, &frameOffset);
            u8* lightCpu = device.allocUpload(lights.size() * 4, 256, &lightOffset);
            if (frameCpu && lightCpu) {
                std::memset(frameCpu, 0, kFrameBytes);
                const f32 pos[4] = {eye.x, eye.y, eye.z, 0.0f}, fwd[4] = {cam.forward.x, cam.forward.y, cam.forward.z, 0.0f};
                std::memcpy(frameCpu + 64, pos, 16);
                std::memcpy(frameCpu + 224, cam.invViewProj, 64);
                std::memcpy(frameCpu + 624, fwd, 16);
                std::memcpy(lightCpu, lights.data(), lights.size() * 4);
                CullPush cp{device.uploadBufferIndex(), static_cast<u32>(frameOffset), static_cast<u32>(lightOffset), kLights,
                            device.storageBufferIndex(cullOut), grid.tilesX, grid.tilesY, grid.slices, grid.tilePx, kMaxPer, kW, kH,
                            grid.zNear, grid.zFar, 0, 0};
                CommandList& cmd = device.cmd();
                cmd.bufferBarrier(cullOut, BufferState::ShaderRead, BufferState::UnorderedAccess);
                cmd.setPipeline(cull);
                cmd.pushConstants(&cp, sizeof(cp));
                cmd.dispatch((grid.tilesX + 7) / 8, (grid.tilesY + 7) / 8, grid.slices);
                cmd.bufferBarrier(cullOut, BufferState::UnorderedAccess, BufferState::ShaderRead);
            } else {
                check(false, "light cull: upload ring space");
            }
            device.endFrame(false);
        }
        device.waitIdle();

        std::vector<u32> gpu(static_cast<size_t>(grid.count()) * stride, 0xDEADBEEFu);
        check(device.readBuffer(cullOut, 0, gpu.data(), gpu.size() * 4), "light cull: readBuffer");
        u32 missing = 0, extra = 0, hits = 0, empty = 0;
        for (u32 c = 0; c < grid.count(); ++c) {
            const u32* g = &gpu[static_cast<size_t>(c) * stride];
            const u32* lo = &low[static_cast<size_t>(c) * stride];
            const u32* hi = &high[static_cast<size_t>(c) * stride];
            if (g[0] > kMaxPer) { ++extra; continue; }
            for (u32 k = 0; k < lo[0]; ++k) {
                bool found = false;
                for (u32 j = 0; j < g[0]; ++j) found = found || g[1 + j] == lo[1 + k];
                missing += !found;
            }
            for (u32 j = 0; j < g[0]; ++j) {
                bool found = false;
                for (u32 k = 0; k < hi[0]; ++k) found = found || hi[1 + k] == g[1 + j];
                extra += !found;
            }
            hits += g[0];
            empty += g[0] == 0;
        }
        check(missing == 0, "light cull: every light the CPU reference finds is in the GPU list");
        check(extra == 0, "light cull: no light the CPU reference rules out");
        check(hits > grid.count() && empty > 0 && empty < grid.count(), "light cull: the scene has both lit and empty clusters (the test isn't trivial)");
        if (missing || extra) std::printf("  light cull: %u missing, %u extra (%u clusters, %u list entries)\n", missing, extra, grid.count(), hits);
        device.destroyBuffer(cullOut);
    }

    // Hot reload of a compute pipeline keeps its handle
    check(device.recreatePipeline(fill, ComputePipelineDesc{{g_ComputeFillCS, sizeof(g_ComputeFillCS)}}), "recreatePipeline (compute)");

    device.destroyBuffer(buffer);
    device.destroyBuffer(buffer2);
    device.shutdown();
    destroyWindow(window);
    std::printf("%s: mkrender_compute %d failures\n", failures ? "FAIL" : "OK", failures);
    return failures ? 1 : 0;
}
