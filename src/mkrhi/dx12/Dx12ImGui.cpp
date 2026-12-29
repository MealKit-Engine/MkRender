// Debug UI (Dear ImGui) DX12 drawing backend. Texture descriptors are borrowed from the texture slots of the device's bindless heap.
#include "Dx12.h"

#include <imgui.h>
#include <imgui_impl_dx12.h>

namespace mkrhi {
namespace {

void allocSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
    auto* m = static_cast<Device::Impl*>(info->UserData);
    const u32 slot = m->allocTextureSlot();
    *cpu = m->srvCpu(slot);
    *gpu = m->srvGpu(slot);
}

void freeSrv(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
    auto* m = static_cast<Device::Impl*>(info->UserData);
    m->freeTextureSlot(static_cast<u32>((cpu.ptr - m->srvHeap->GetCPUDescriptorHandleForHeapStart().ptr) / m->srvStride));
}

} // namespace

bool imguiInit(Device& device) {
    Device::Impl* m = device.impl();
    ImGui_ImplDX12_InitInfo info;
    info.Device = m->device.Get();
    info.CommandQueue = m->queue.Get();
    info.NumFramesInFlight = static_cast<int>(Device::kFramesInFlight);
    info.RTVFormat = m->overlayFormat();
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.UserData = m;
    info.SrvDescriptorHeap = m->srvHeap.Get();
    info.SrvDescriptorAllocFn = allocSrv;
    info.SrvDescriptorFreeFn = freeSrv;
    // Another color format needs another pipeline, and the ImGui backend only takes it at init. Its textures are made again by the next render
    m->imguiReformat = [](Device& d) {
        ImGui_ImplDX12_Shutdown();
        imguiInit(d);
        ImGui_ImplDX12_NewFrame(); // a frame may already be open
    };
    return ImGui_ImplDX12_Init(&info);
}

void imguiShutdown(Device& device) {
    device.waitIdle();
    device.impl()->imguiReformat = nullptr;
    ImGui_ImplDX12_Shutdown(); // also frees GPU resources of user textures
}

void imguiNewFrame() { ImGui_ImplDX12_NewFrame(); }

void imguiRender(Device& device) { ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), device.impl()->list.Get()); }

u64 imguiTextureId(Device& device, Texture texture) {
    Device::Impl* m = device.impl();
    return texture ? m->srvGpu(m->textures[texture.id - 1].slot).ptr : 0; // same bindless heap (the ImGui backend binds this heap)
}

} // namespace mkrhi
