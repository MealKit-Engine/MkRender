#pragma once

#include "mkrhi/Rhi.h"

#include <cstring>
#include <type_traits>

// Pipeline cache on disk (docs/ROADMAP.md optimization 4): the backends keep compiled pipelines in DeviceDesc::pipelineCache
// (D3D12 ID3D12PipelineLibrary, Vulkan VkPipelineCache) and write it on shutdown. A cache from another driver/GPU is ignored
// (D3D12 rejects it on creation, Vulkan is checked by the header). Pipelines rebuilt by shader hot reload bypass it.
namespace mkrhi {

// FNV-1a 64
struct Hasher {
    u64 value = 0xcbf29ce484222325ull;
    void bytes(const void* data, size_t size) {
        const u8* p = static_cast<const u8*>(data);
        for (size_t i = 0; i < size; ++i) {
            value ^= p[i];
            value *= 0x100000001b3ull;
        }
    }
    template <class T>
    void add(const T& v) {
        static_assert(std::is_trivially_copyable_v<T>);
        bytes(&v, sizeof(T));
    }
};

// Everything that makes a pipeline different: the bytecode and every desc field (names in the D3D12 library)
inline u64 pipelineKey(const PipelineDesc& desc) {
    Hasher h;
    h.bytes(desc.vs.data, desc.vs.size);
    h.add(desc.vs.size);
    h.bytes(desc.ps.data, desc.ps.size);
    h.add(desc.ps.size);
    for (const VertexAttribute& a : desc.vertexAttributes) {
        h.bytes(a.semantic, std::strlen(a.semantic) + 1);
        h.add(a.format);
        h.add(a.offset);
    }
    h.add(desc.vertexStride);
    h.add(desc.target);
    const bool flags[] = {desc.cullBack, desc.cullFront, desc.premultipliedBlend, desc.wireframe, desc.additiveBlend, desc.invertBlend, desc.multiplyBlend, desc.screenBlend, desc.depthTest, desc.depthWrite, desc.depthEqual};
    h.bytes(flags, sizeof(flags));
    return h.value;
}

} // namespace mkrhi
