#pragma once

// Measuring and capture, the parts without a window: the GPU times over the last frames (the Stats graph), the size of a picture
// larger than the view, scaling it to that size and the camera's way around the selection (AppCapture.cpp).

#include <mkrender/Renderer.h>

#include <string>
#include <vector>

namespace mkrender::tool {

// The last kLength frames' GPU times. Series 0 is the whole frame, 1 + GpuPass a pass
class GpuHistory {
public:
    static constexpr u32 kLength = 240;
    static constexpr u32 kSeries = 1 + kGpuPassCount;
    void push(f32 frameMs, const f32 (&passMs)[kGpuPassCount]);
    u32 size() const { return m_size; }
    f32 at(u32 series, u32 index) const; // index 0: the oldest
    f32 latest(u32 series) const { return m_size ? at(series, m_size - 1) : 0.0f; }
    f32 average(u32 series) const;
    f32 maximum(u32 series) const;

private:
    f32 m_ms[kSeries][kLength] = {};
    u32 m_size = 0, m_next = 0;
};

f32 axisCeiling(f32 ms); // the graph's top: 1, 2, 5, 10, 20, 50 ... at or above ms

// A picture of a view of viewW x viewH pixels at the asked width: drawn `scale` times the view's size (1..maxScale), then
// scaled down to width x height. The width is kept within 64 .. viewW * maxScale
struct PictureSize {
    u32 scale = 1, width = 0, height = 0;
};
PictureSize pictureSize(u32 viewW, u32 viewH, u32 askedWidth, u32 maxScale);

// RGBA8 sRGB picture to a smaller size: every new pixel is the average (of the light) of the area it covers. Alpha becomes 255
std::vector<u8> shrinkPicture(const std::vector<u8>& rgba, u32 width, u32 height, u32 newWidth, u32 newHeight);

// The orbit camera (App: eye = pivot - forward(yaw, pitch) * distance) that looks from eye at center
struct Orbit {
    f32 yaw = 0.0f, pitch = 0.0f, distance = 1.0f;
};
Orbit orbitFrom(Vec3 eye, Vec3 center);
f32 turntableYaw(f32 startYaw, u32 index, u32 count); // picture index of count around the full circle

// "name", else "name_2", "name_3" ...: the first for which dir/name+extension doesn't exist
std::string freeName(const std::string& dir, const std::string& name, const std::string& extension);

} // namespace mkrender::tool
