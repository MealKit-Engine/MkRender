// Automatic exposure (PostParams::autoExposure): one thread group per view meters the HDR scene and moves that view's exposure toward
// what brings it to the same level. A 128 × 128 grid of samples over the view goes into a histogram of log2 luminance; the darkest and brightest
// shares are left out (PostParams::autoExposureLow / High), so a small lamp or a dark doorway doesn't swing the picture. The result stays
// on the GPU (g_rwBuffers[outBuffer] at offset: exposure scale, its EV, 0, 0), where the uber pass reads it: no readback, no lag from one
#include "Compute.hlsli"

struct AutoExposurePush // 60 bytes (render::Renderer AutoExposurePush)
{
    uint source;    // the scene color (g_textures index)
    uint outBuffer; // g_rwBuffers index
    uint offset;    // this view's bytes in it
    uint reset;     // 1 = no value to move from: take the target at once
    float4 region;  // the view in the source texture: uv min, max
    float minEv;    // the exposure stays between these (EV, 2x = +1)
    float maxEv;
    float blendBright; // share of the way to the target covered this frame: the scene got brighter (exposure goes down)
    float blendDark;   // and darker (exposure goes up)
    float low;         // share of the darkest samples left out
    float high;        // share of the samples up to which they count (the rest, the brightest, are left out)
    float pad0;
};
[[vk::push_constant]] ConstantBuffer<AutoExposurePush> pc : register(b0);

static const uint kBins = 64;
static const float kMinLog = -10.0; // log2 luminance range of the histogram
static const float kMaxLog = 10.0;
// The level the metered light is brought to (linear, before tone mapping). Above photography's 0.18 on purpose: the engine's lighting is set
// by eye at exposure 0, and switching this on should leave an ordinary daylight scene about as it was. PostParams::exposure darkens or lifts it
static const float kKey = 0.4;
static const uint kSide = 16; // samples per thread and axis: 8 threads × 16 = 128 across the view

groupshared uint g_histogram[kBins];

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_GroupThreadID, uint index : SV_GroupIndex)
{
    if (index < kBins)
        g_histogram[index] = 0;
    GroupMemoryBarrierWithGroupSync();

    float2 size = pc.region.zw - pc.region.xy;
    for (uint y = 0; y < kSide; ++y)
        for (uint x = 0; x < kSide; ++x)
        {
            float2 uv = pc.region.xy + size * ((float2(id.xy * kSide + uint2(x, y)) + 0.5) / float(8 * kSide));
            float3 c = mkSampleLevel2D(pc.source, g_linearClamp, uv, 0).rgb;
            float l = dot(c, float3(0.2126, 0.7152, 0.0722));
            if (!(l > exp2(kMinLog))) // black (or not a number) says nothing about how the scene is lit
                continue;
            float t = saturate((log2(l) - kMinLog) / (kMaxLog - kMinLog));
            InterlockedAdd(g_histogram[min(uint(t * kBins), kBins - 1)], 1);
        }
    GroupMemoryBarrierWithGroupSync();
    if (index != 0)
        return;

    uint total = 0;
    for (uint i = 0; i < kBins; ++i)
        total += g_histogram[i];

    float previous = asfloat(mkRwLoad(pc.outBuffer, pc.offset + 4));
    float ev = pc.reset != 0 ? clamp(0.0, pc.minEv, pc.maxEv) : previous;
    if (total > 0)
    {
        float from = float(total) * pc.low, to = max(float(total) * pc.high, from + 1.0);
        float seen = 0.0, sum = 0.0, weight = 0.0;
        for (uint i = 0; i < kBins; ++i)
        {
            float count = float(g_histogram[i]);
            float inside = max(min(seen + count, to) - max(seen, from), 0.0); // this bin's part between the two shares
            sum += inside * (kMinLog + (float(i) + 0.5) * (kMaxLog - kMinLog) / kBins);
            weight += inside;
            seen += count;
        }
        if (weight > 0.0)
        {
            float target = clamp(log2(kKey) - sum / weight, pc.minEv, pc.maxEv);
            if (pc.reset != 0)
                ev = target;
            else
                ev += (target - ev) * (target < ev ? pc.blendBright : pc.blendDark);
        }
    }
    ev = clamp(ev, pc.minEv, pc.maxEv);
    mkRwStore(pc.outBuffer, pc.offset, asuint(exp2(ev)));
    mkRwStore(pc.outBuffer, pc.offset + 4, asuint(ev));
}
