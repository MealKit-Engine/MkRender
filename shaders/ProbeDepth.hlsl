// Probe volume global illumination (Renderer::setProbeGi): turns a probe face's depth into the distance from the probe along each texel's ray,
// which ProbeGi.hlsl keeps per direction so that a probe behind a wall doesn't light the other side (Forward.hlsl giAmbient).
// The face cameras: 90 degrees, reversed-Z, near 0.05, far 200 (render::Renderer::updateProbeGi).
#include "Bindless.hlsli"

struct DepthPush
{
    uint depth; // g_textures index of the face's depth
    uint size;  // face size in texels
};
[[vk::push_constant]] ConstantBuffer<DepthPush> pc : register(b0);

float4 VSMain(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 PSMain(float4 position : SV_Position) : SV_Target
{
    float d = mkLoad2D(pc.depth, int2(position.xy), 0).r;
    const float zNear = 0.05, zFar = 200.0;
    float z = zNear * zFar / (d * (zFar - zNear) + zNear);
    float2 uv = position.xy / float(pc.size) * 2.0 - 1.0;
    return float4(z * sqrt(1.0 + dot(uv, uv)), 0.0, 0.0, 1.0);
}
