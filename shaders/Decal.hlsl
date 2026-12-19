// Decals (render::Decal, DrawList::addDecal): a picture projected onto whatever opaque 3D the box covers. After opaque 3D, before sprites and particles.
// One instance = one oriented box (36 vertices via SV_VertexID, no vertex buffer). Only the box's far faces are drawn (the pipeline culls the faces
// that look at the camera, and the box winding is reversed), with no depth test, so a camera inside the box still sees the decal. The pixel shader reads
// the scene depth (the pass keeps it while Renderer::setDecals is on), rebuilds the world position, moves it into the box and lays the picture on
// the box's x/z plane (projecting along its y axis). Output is premultiplied alpha, unlit: a tint times the picture (render/Sprites.h pictures hold
// premultiplied alpha in sRGB), faded by distance fog, by the box's y ends and by the angle between the surface and the decal plane.

#include "Bindless.hlsli"

struct Decal // 64 bytes (render::Decal)
{
    float3 position;
    uint texture;
    float4 rotation; // quaternion x y z w
    float3 halfExtents;
    uint color;      // sRGB RGBA8, straight alpha
    float4 uv;       // u0 v0 u1 v1
};

struct PushConstants // same layout as Renderer.cpp ForwardPush
{
    uint ring;
    uint frameOffset; // FrameConstants (Forward.hlsl): viewProj 0, invViewProj 224, cameraPos 64, fogColor 160, depthParams 672
    uint decalOffset; // Decal array offset
    uint depthTexture; // scene depth (g_textures index)
    uint3 pad;
    uint pad2;
    float4 viewport;   // x y width height of the scene depth's viewport in pixels
    float4 pad4;
};
[[vk::push_constant]] ConstantBuffer<PushConstants> pc : register(b0);

Decal loadDecal(uint index)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint o = pc.decalOffset + index * 64;
    Decal d;
    d.position = loadFloat3(b, o);
    d.texture = b.Load(o + 12);
    d.rotation = loadFloat4(b, o + 16);
    d.halfExtents = loadFloat3(b, o + 32);
    d.color = b.Load(o + 44);
    d.uv = loadFloat4(b, o + 48);
    return d;
}

float3 rotateByQuat(float4 q, float3 v)
{
    float3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

struct VSOutput
{
    float4 position : SV_Position;
    nointerpolation uint index : INDEX;
};

VSOutput VSMain(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float4x4 viewProj = float4x4(loadFloat4(b, f), loadFloat4(b, f + 16), loadFloat4(b, f + 32), loadFloat4(b, f + 48));
    Decal d = loadDecal(instanceId);

    // 12 triangles, each wound to look inward (so the faces on the far side of the box are the ones that survive the cull)
    static const uint tris[36] = { 0, 2, 1, 1, 2, 3,   4, 5, 6, 5, 7, 6,   0, 1, 4, 1, 5, 4,   2, 6, 3, 3, 6, 7,   0, 4, 2, 2, 4, 6,   1, 3, 5, 3, 7, 5 };
    uint c = tris[vertexId];
    float3 corner = float3((c & 1) ? 1.0 : -1.0, (c & 2) ? 1.0 : -1.0, (c & 4) ? 1.0 : -1.0);
    float3 world = d.position + rotateByQuat(d.rotation, corner * d.halfExtents);

    VSOutput o;
    o.position = mul(float4(world, 1.0), viewProj);
    o.index = instanceId;
    return o;
}

float linearDepth(float4 params, float z)
{
    return params.w > 0.5 ? params.y / (z - params.x) : -z * params.z;
}

float4 PSMain(VSOutput input) : SV_Target
{
    ByteAddressBuffer b = mkBuffer(pc.ring);
    uint f = pc.frameOffset;
    float sceneZ = mkLoad2D(pc.depthTexture, int2(input.position.xy), 0).r;
    if (sceneZ <= 0.0) discard; // sky (reversed-Z: far is 0): nothing to lay it on

    float2 uvScreen = (input.position.xy - pc.viewport.xy) / pc.viewport.zw;
    float4 clip = float4(uvScreen.x * 2.0 - 1.0, 1.0 - uvScreen.y * 2.0, sceneZ, 1.0);
    float4x4 invViewProj = float4x4(loadFloat4(b, f + 224), loadFloat4(b, f + 240), loadFloat4(b, f + 256), loadFloat4(b, f + 272));
    float4 w = mul(clip, invViewProj);
    float3 world = w.xyz / w.w;

    Decal d = loadDecal(input.index);
    float4 inv = float4(-d.rotation.xyz, d.rotation.w);
    float3 local = rotateByQuat(inv, world - d.position) / d.halfExtents; // -1..1 inside the box
    if (any(abs(local) > 1.0)) discard;

    // Angle: how much the surface faces along the decal's y axis (a wall hit by a floor decal fades out instead of smearing)
    float3 n = normalize(cross(ddx(world), ddy(world)));
    float facing = abs(dot(n, rotateByQuat(d.rotation, float3(0, 1, 0))));
    float fade = smoothstep(0.25, 0.6, facing) * (1.0 - smoothstep(0.7, 1.0, abs(local.y)));

    float2 uv = lerp(d.uv.xy, d.uv.zw, float2(local.x, local.z) * 0.5 + 0.5);
    float4 texel = mkSample2D(d.texture, g_linearClamp, uv); // premultiplied alpha, linear after the sRGB read
    float3 srgb = float3(d.color & 0xFF, (d.color >> 8) & 0xFF, (d.color >> 16) & 0xFF) / 255.0;
    float4 tint = float4(srgb * srgb, (d.color >> 24) / 255.0);

    float3 cameraPos = loadFloat4(b, f + 64).xyz;
    float fogDensity = loadFloat4(b, f + 160).w;
    fade *= tint.a * exp(-fogDensity * length(cameraPos - world));
    return float4(texel.rgb * tint.rgb, texel.a) * fade;
}
