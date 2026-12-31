#include "Measure.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace mkrender::tool {

void GpuHistory::push(f32 frameMs, const f32 (&passMs)[kGpuPassCount]) {
    m_ms[0][m_next] = frameMs;
    for (u32 i = 0; i < kGpuPassCount; ++i) m_ms[1 + i][m_next] = passMs[i];
    m_next = (m_next + 1) % kLength;
    m_size = std::min(m_size + 1, kLength);
}

f32 GpuHistory::at(u32 series, u32 index) const {
    if (series >= kSeries || index >= m_size) return 0.0f;
    return m_ms[series][(m_next + kLength - m_size + index) % kLength];
}

f32 GpuHistory::average(u32 series) const {
    f32 sum = 0.0f;
    for (u32 i = 0; i < m_size; ++i) sum += at(series, i);
    return m_size ? sum / static_cast<f32>(m_size) : 0.0f;
}

f32 GpuHistory::maximum(u32 series) const {
    f32 top = 0.0f;
    for (u32 i = 0; i < m_size; ++i) top = std::max(top, at(series, i));
    return top;
}

f32 axisCeiling(f32 ms) {
    f32 decade = 1.0f;
    while (decade < 1e6f) {
        for (const f32 step : {1.0f, 2.0f, 5.0f})
            if (ms <= step * decade) return step * decade;
        decade *= 10.0f;
    }
    return decade;
}

PictureSize pictureSize(u32 viewW, u32 viewH, u32 askedWidth, u32 maxScale) {
    viewW = std::max(viewW, 1u);
    viewH = std::max(viewH, 1u);
    maxScale = std::max(maxScale, 1u);
    PictureSize s;
    s.width = std::clamp(askedWidth, std::min(64u, viewW * maxScale), viewW * maxScale);
    s.scale = (s.width + viewW - 1) / viewW;
    s.height = std::max(1u, static_cast<u32>((static_cast<u64>(viewH) * s.width + viewW / 2) / viewW));
    return s;
}

std::vector<u8> shrinkPicture(const std::vector<u8>& rgba, u32 width, u32 height, u32 newWidth, u32 newHeight) {
    if (!width || !height || !newWidth || !newHeight || rgba.size() < static_cast<size_t>(width) * height * 4) return {};
    f32 linear[256];
    for (u32 i = 0; i < 256; ++i) {
        const f32 v = static_cast<f32>(i) / 255.0f;
        linear[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    }
    const auto srgb = [](f32 v) {
        v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
        return static_cast<u8>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
    };
    // The source pixels a new pixel covers, each with the part of it that lies inside
    struct Span {
        u32 first = 0;
        std::vector<f32> weights;
    };
    const auto spans = [](u32 from, u32 to) {
        std::vector<Span> out(to);
        const f64 step = static_cast<f64>(from) / to;
        for (u32 i = 0; i < to; ++i) {
            const f64 lo = i * step, hi = std::min((i + 1) * step, static_cast<f64>(from));
            out[i].first = std::min(static_cast<u32>(lo), from - 1);
            for (u32 p = out[i].first; p < from && static_cast<f64>(p) < hi - 1e-9; ++p)
                out[i].weights.push_back(static_cast<f32>(std::min(hi, p + 1.0) - std::max(lo, static_cast<f64>(p))));
        }
        return out;
    };
    const std::vector<Span> xs = spans(width, newWidth), ys = spans(height, newHeight);
    std::vector<u8> out(static_cast<size_t>(newWidth) * newHeight * 4, 255);
    for (u32 y = 0; y < newHeight; ++y)
        for (u32 x = 0; x < newWidth; ++x) {
            f32 sum[3] = {}, area = 0.0f;
            for (size_t j = 0; j < ys[y].weights.size(); ++j)
                for (size_t i = 0; i < xs[x].weights.size(); ++i) {
                    const f32 w = xs[x].weights[i] * ys[y].weights[j];
                    const u8* p = &rgba[((ys[y].first + j) * width + xs[x].first + i) * 4];
                    for (u32 c = 0; c < 3; ++c) sum[c] += linear[p[c]] * w;
                    area += w;
                }
            u8* p = &out[(static_cast<size_t>(y) * newWidth + x) * 4];
            for (u32 c = 0; c < 3; ++c) p[c] = srgb(area > 0.0f ? sum[c] / area : 0.0f);
        }
    return out;
}

Orbit orbitFrom(Vec3 eye, Vec3 center) {
    const Vec3 to = center - eye;
    Orbit o;
    o.distance = std::max(length(to), 0.01f);
    o.pitch = std::clamp(std::asin(std::clamp(-to.y / o.distance, -1.0f, 1.0f)), -1.55f, 1.55f); // not straight down: the up vector
    o.yaw = std::atan2(to.x, to.z);
    return o;
}

f32 turntableYaw(f32 startYaw, u32 index, u32 count) { return startYaw + 6.28318530718f * static_cast<f32>(index) / static_cast<f32>(std::max(count, 1u)); }

std::string freeName(const std::string& dir, const std::string& name, const std::string& extension) {
    const std::filesystem::path folder(std::u8string(dir.begin(), dir.end()));
    std::string candidate = name;
    std::error_code ec;
    for (u32 n = 2; std::filesystem::exists(folder / std::u8string(candidate.begin(), candidate.end()).append(extension.begin(), extension.end()), ec); ++n)
        candidate = name + "_" + std::to_string(n);
    return candidate;
}

} // namespace mkrender::tool
