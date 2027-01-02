// Runs a MkFx node graph for one GPU particle (GpuParticles.hlsl with MK_GRAPH). The program comes as data (mkfx packed(), GpuParticlesDraw::graph), so an
// edit or another effect needs no new shader. The operations, inputs and outputs are numbered as in mkfx/Graph.h (its mkfx_graph_tests compares them),
// and each gives what mkfx's Machine::run gives.
// The program: for each of the three phases (birth, step, look) its instructions' offset, their count, the inputs it reads and the outputs it writes
// (bits); the count of constants; the constants (float4); the instructions (two words)
#ifndef MK_GPU_GRAPH
#define MK_GPU_GRAPH

static const uint kGraphRegisters = 24u, kGraphTable = 16u, kGraphMost = 256u;
static const uint kPhaseBirth = 0u, kPhaseStep = 1u, kPhaseLook = 2u;

static const uint kInPosition = 0u, kInVelocity = 1u, kInAge = 2u, kInLife = 3u, kInLifetime = 4u, kInNumber = 5u, kInMemory = 6u;
static const uint kInSize = 10u, kInColor = 11u, kInAlpha = 12u, kInStep = 13u, kInCount = 14u;
static const uint kOutPosition = 0u, kOutVelocity = 1u, kOutLifetime = 2u, kOutAngle = 3u, kOutMemory = 4u, kOutForce = 8u, kOutKill = 9u;
static const uint kOutSize = 10u, kOutColor = 11u, kOutAlpha = 12u, kOutCount = 13u;

static const uint kOpInput = 0u, kOpOutput = 1u, kOpAdd = 2u, kOpSubtract = 3u, kOpMultiply = 4u, kOpDivide = 5u, kOpMin = 6u, kOpMax = 7u, kOpMix = 8u;
static const uint kOpPower = 9u, kOpAbs = 10u, kOpFloor = 11u, kOpFraction = 12u, kOpModulo = 13u, kOpSine = 14u, kOpCosine = 15u, kOpSmooth = 16u;
static const uint kOpAbove = 17u, kOpChoose = 18u, kOpDot = 19u, kOpCross = 20u, kOpLength = 21u, kOpNormalize = 22u, kOpPart = 23u, kOpCombine = 24u;
static const uint kOpRandom = 25u, kOpRandomVector = 26u, kOpRandomDirection = 27u, kOpNoise = 28u, kOpNoiseVector = 29u, kOpSwirl = 30u, kOpTurn = 31u;
static const uint kOpAround = 32u, kOpCurve = 33u, kOpGradient = 34u, kOpGradientAlpha = 35u, kOpCount = 36u;

static const float kGraphTwoPi = 6.28318530718;

struct GraphValues
{
    float3 given[kInCount]; // by kIn*
    float3 made[kOutCount]; // by kOut*
};

// 0..1 by a particle and `what`: mkfx particleMix
float graphMix(uint random, uint what)
{
    uint h = random ^ (what * 0x9E3779B9u);
    h = (h ^ (h >> 16)) * 0x85EBCA6Bu;
    h = (h ^ (h >> 13)) * 0xC2B2AE35u;
    h ^= h >> 16;
    return float(h >> 8) / 16777216.0;
}

bool graphFinite(float3 v) { return all((asuint(v) & 0x7FFFFFFFu) <= 0x58635FA9u); } // 1e15, by the bits: a compiler may take nan for impossible

float3 graphUnit(float3 v)
{
    float len = length(v);
    return len > 1e-9 ? v / len : 0.0;
}

// Value noise, -1..1 (x), and how it changes along each axis (yzw)
float4 graphNoise(float3 p, uint what)
{
    float3 cell = floor(p), t = p - cell, k = t * t * (3.0 - 2.0 * t), slope = 6.0 * t * (1.0 - t);
    int3 i = int3(clamp(cell, -1.0e9, 1.0e9));
    float c[8];
    [unroll] for (uint n = 0; n < 8; ++n)
    {
        int3 at = i + int3(n & 1u, (n >> 1u) & 1u, n >> 2u);
        c[n] = graphMix(asuint(at.x) * 0x8DA6B343u ^ asuint(at.y) * 0xD8163841u ^ asuint(at.z) * 0xCB1AB31Fu, what) * 2.0 - 1.0;
    }
    float x00 = lerp(c[0], c[1], k.x), x10 = lerp(c[2], c[3], k.x), x01 = lerp(c[4], c[5], k.x), x11 = lerp(c[6], c[7], k.x);
    return float4(lerp(lerp(x00, x10, k.y), lerp(x01, x11, k.y), k.z),
                  slope * float3(lerp(lerp(c[1] - c[0], c[3] - c[2], k.y), lerp(c[5] - c[4], c[7] - c[6], k.y), k.z), lerp(x10 - x00, x11 - x01, k.z),
                                 lerp(x01, x11, k.y) - lerp(x00, x10, k.y)));
}

void graphRun(ByteAddressBuffer b, uint graph, uint phase, uint random, inout GraphValues v)
{
    uint2 part = b.Load2(graph + phase * 16u); // where, how many
    float3 r[kGraphRegisters];
    [unroll] for (uint n = 0; n < kGraphRegisters; ++n) r[n] = 0.0;
    uint count = min(part.y, kGraphMost);
    [loop] for (uint at = 0; at < count; ++at)
    {
        uint2 word = b.Load2(graph + part.x + at * 8u);
        uint op = word.x & 0xFFu, to = min((word.x >> 8) & 0xFFu, kGraphRegisters - 1u), aux = word.x >> 16;
        uint ia = word.y & 0x1FFu, ib = (word.y >> 9) & 0x1FFu, ic = (word.y >> 18) & 0x1FFu;
        uint constants = graph + 64u - kGraphRegisters * 16u;
        float3 x = 0.0, y = 0.0, z = 0.0;
        if (ia < kGraphRegisters) x = r[ia]; else x = asfloat(b.Load3(constants + ia * 16u));
        if (ib < kGraphRegisters) y = r[ib]; else y = asfloat(b.Load3(constants + ib * 16u));
        if (ic < kGraphRegisters) z = r[ic]; else z = asfloat(b.Load3(constants + ic * 16u));
        if (word.y & (1u << 27)) x = x.xxx;
        if (word.y & (1u << 28)) y = y.xxx;
        if (word.y & (1u << 29)) z = z.xxx;
        float3 d = 0.0;
        switch (op)
        {
        case 0u: d = v.given[min(aux, kInCount - 1u)]; break; // kOpInput
        case 1u: v.made[min(aux, kOutCount - 1u)] = x; break; // kOpOutput
        case 2u: d = x + y; break;
        case 3u: d = x - y; break;
        case 4u: d = x * y; break;
        case 5u: d = select(y == 0.0, 0.0, x / select(y == 0.0, 1.0, y)); break;
        case 6u: d = min(x, y); break;
        case 7u: d = max(x, y); break;
        case 8u: d = x + (y - x) * z; break;
        case 9u: d = select(x <= 0.0, 0.0, pow(max(x, 1e-38), y)); break;
        case 10u: d = abs(x); break;
        case 11u: d = floor(x); break;
        case 12u: d = x - floor(x); break;
        case 13u: d = select(y == 0.0, 0.0, x - y * floor(x / select(y == 0.0, 1.0, y))); break;
        case 14u: d = sin((x - floor(x)) * kGraphTwoPi); break;
        case 15u: d = cos((x - floor(x)) * kGraphTwoPi); break;
        case 16u: // kOpSmooth
        {
            float3 t = saturate(select(x == y, select(z < x, 0.0, 1.0), (z - x) / select(x == y, 1.0, y - x)));
            d = t * t * (3.0 - 2.0 * t);
            break;
        }
        case 17u: d = select(x > y, 1.0, 0.0); break;
        case 18u: d = select(z != 0.0, x, y); break;
        case 19u: d = dot(x, y); break;
        case 20u: d = cross(x, y); break;
        case 21u: d = length(x); break;
        case 22u: d = graphUnit(x); break;
        case 23u: d = aux == 0u ? x.x : aux == 1u ? x.y : x.z; break; // kOpPart
        case 24u: d = float3(x.x, y.x, z.x); break;
        case 25u: d = graphMix(random, 0x1000u + aux); break;
        case 26u: d = float3(graphMix(random, 0x1000u + aux), graphMix(random, 0x1001u + aux), graphMix(random, 0x1002u + aux)); break;
        case 27u: // kOpRandomDirection
        {
            float up = graphMix(random, 0x1000u + aux) * 2.0 - 1.0, turn = graphMix(random, 0x1001u + aux) * kGraphTwoPi;
            d = float3(float2(cos(turn), sin(turn)) * sqrt(max(1.0 - up * up, 0.0)), up);
            break;
        }
        case 28u:
        case 29u:
        case 30u: // the three kinds of noise
        {
            float4 n0 = graphNoise(x, 21u);
            d = n0.x;
            if (op != kOpNoise)
            {
                float4 n1 = graphNoise(x, 22u), n2 = graphNoise(x, 23u);
                d = op == kOpSwirl ? float3(n2.z - n1.w, n0.w - n2.y, n1.y - n0.z) : float3(n0.x, n1.x, n2.x);
            }
            break;
        }
        case 31u: d = gpuRotate(asfloat(b.Load4(constants + max(ib, kGraphRegisters) * 16u)), x); break; // kOpTurn
        case 32u: // kOpAround
        {
            float3 axis = graphUnit(y);
            float angle = (z.x - floor(z.x)) * kGraphTwoPi, co = cos(angle), si = sin(angle);
            d = x * co + cross(axis, x) * si + axis * (dot(axis, x) * (1.0 - co));
            break;
        }
        case 33u:
        case 34u:
        case 35u: // a curve, a color ramp and its alpha
        {
            float t = saturate(x.x) * float(kGraphTable - 1u);
            uint i = min((uint)t, kGraphTable - 2u), o = constants + (max(ib, kGraphRegisters) + i) * 16u;
            float4 c = lerp(asfloat(b.Load4(o)), asfloat(b.Load4(o + 16u)), t - float(i));
            d = op == kOpCurve ? c.xxx : op == kOpGradient ? c.xyz : c.www;
            break;
        }
        default: break;
        }
        if (op != kOpOutput) r[to] = d;
    }
}

#endif
