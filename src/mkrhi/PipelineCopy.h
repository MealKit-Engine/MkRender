#pragma once

// A PipelineDesc with its own copy of the shaders. The backends keep one per Target::Overlay pipeline: the HDR canvas has another color format
// than the ordinary back buffer, and that second pipeline is only built once a display mode needs it (Device::setDisplayMode)
#include "mkrhi/Rhi.h"

namespace mkrhi::detail {

struct PipelineCopy {
    PipelineDesc desc;
    std::vector<u8> vs, ps;

    void set(const PipelineDesc& d) {
        const auto copy = [](const ShaderCode& code) {
            const u8* bytes = static_cast<const u8*>(code.data);
            return std::vector<u8>(bytes, bytes + code.size);
        };
        std::vector<u8> newVs = copy(d.vs), newPs = copy(d.ps); // d may point into this very copy
        desc = d;
        vs = std::move(newVs), ps = std::move(newPs);
        desc.vs = {vs.data(), vs.size()}, desc.ps = {ps.data(), ps.size()};
    }
};

} // namespace mkrhi::detail
