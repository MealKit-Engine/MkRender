// BC7/BC5 to RGBA8 on the CPU, for GPUs without BC texture compression (most phones): mkrhi backends call it when the device
// lacks the format (Vulkan textureCompressionBC). Partition and anchor tables are from third_party/bc7enc (Richard Geldreich,
// MIT or public domain), the block layout from the BC7 format description (Khronos Data Format Specification, BPTC).
#include "mkrhi/BcDecode.h"

#include <algorithm>
#include <cstring>

namespace mkrhi {
namespace {

const uint8_t g_bc7_partition2[64 * 16] =
{
    0,0,1,1,0,0,1,1,0,0,1,1,0,0,1,1,        0,0,0,1,0,0,0,1,0,0,0,1,0,0,0,1,        0,1,1,1,0,1,1,1,0,1,1,1,0,1,1,1,        0,0,0,1,0,0,1,1,0,0,1,1,0,1,1,1,        0,0,0,0,0,0,0,1,0,0,0,1,0,0,1,1,        0,0,1,1,0,1,1,1,0,1,1,1,1,1,1,1,        0,0,0,1,0,0,1,1,0,1,1,1,1,1,1,1,        0,0,0,0,0,0,0,1,0,0,1,1,0,1,1,1,
    0,0,0,0,0,0,0,0,0,0,0,1,0,0,1,1,        0,0,1,1,0,1,1,1,1,1,1,1,1,1,1,1,        0,0,0,0,0,0,0,1,0,1,1,1,1,1,1,1,        0,0,0,0,0,0,0,0,0,0,0,1,0,1,1,1,        0,0,0,1,0,1,1,1,1,1,1,1,1,1,1,1,        0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,        0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,1,        0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,
    0,0,0,0,1,0,0,0,1,1,1,0,1,1,1,1,        0,1,1,1,0,0,0,1,0,0,0,0,0,0,0,0,        0,0,0,0,0,0,0,0,1,0,0,0,1,1,1,0,        0,1,1,1,0,0,1,1,0,0,0,1,0,0,0,0,        0,0,1,1,0,0,0,1,0,0,0,0,0,0,0,0,        0,0,0,0,1,0,0,0,1,1,0,0,1,1,1,0,        0,0,0,0,0,0,0,0,1,0,0,0,1,1,0,0,        0,1,1,1,0,0,1,1,0,0,1,1,0,0,0,1,
    0,0,1,1,0,0,0,1,0,0,0,1,0,0,0,0,        0,0,0,0,1,0,0,0,1,0,0,0,1,1,0,0,        0,1,1,0,0,1,1,0,0,1,1,0,0,1,1,0,        0,0,1,1,0,1,1,0,0,1,1,0,1,1,0,0,        0,0,0,1,0,1,1,1,1,1,1,0,1,0,0,0,        0,0,0,0,1,1,1,1,1,1,1,1,0,0,0,0,        0,1,1,1,0,0,0,1,1,0,0,0,1,1,1,0,        0,0,1,1,1,0,0,1,1,0,0,1,1,1,0,0,
    0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,        0,0,0,0,1,1,1,1,0,0,0,0,1,1,1,1,        0,1,0,1,1,0,1,0,0,1,0,1,1,0,1,0,        0,0,1,1,0,0,1,1,1,1,0,0,1,1,0,0,        0,0,1,1,1,1,0,0,0,0,1,1,1,1,0,0,        0,1,0,1,0,1,0,1,1,0,1,0,1,0,1,0,        0,1,1,0,1,0,0,1,0,1,1,0,1,0,0,1,        0,1,0,1,1,0,1,0,1,0,1,0,0,1,0,1,
    0,1,1,1,0,0,1,1,1,1,0,0,1,1,1,0,        0,0,0,1,0,0,1,1,1,1,0,0,1,0,0,0,        0,0,1,1,0,0,1,0,0,1,0,0,1,1,0,0,        0,0,1,1,1,0,1,1,1,1,0,1,1,1,0,0,        0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,        0,0,1,1,1,1,0,0,1,1,0,0,0,0,1,1,        0,1,1,0,0,1,1,0,1,0,0,1,1,0,0,1,        0,0,0,0,0,1,1,0,0,1,1,0,0,0,0,0,
    0,1,0,0,1,1,1,0,0,1,0,0,0,0,0,0,        0,0,1,0,0,1,1,1,0,0,1,0,0,0,0,0,        0,0,0,0,0,0,1,0,0,1,1,1,0,0,1,0,        0,0,0,0,0,1,0,0,1,1,1,0,0,1,0,0,        0,1,1,0,1,1,0,0,1,0,0,1,0,0,1,1,        0,0,1,1,0,1,1,0,1,1,0,0,1,0,0,1,        0,1,1,0,0,0,1,1,1,0,0,1,1,1,0,0,        0,0,1,1,1,0,0,1,1,1,0,0,0,1,1,0,
    0,1,1,0,1,1,0,0,1,1,0,0,1,0,0,1,        0,1,1,0,0,0,1,1,0,0,1,1,1,0,0,1,        0,1,1,1,1,1,1,0,1,0,0,0,0,0,0,1,        0,0,0,1,1,0,0,0,1,1,1,0,0,1,1,1,        0,0,0,0,1,1,1,1,0,0,1,1,0,0,1,1,        0,0,1,1,0,0,1,1,1,1,1,1,0,0,0,0,        0,0,1,0,0,0,1,0,1,1,1,0,1,1,1,0,        0,1,0,0,0,1,0,0,0,1,1,1,0,1,1,1
};

const uint8_t g_bc7_partition3[64 * 16] =
{
    0,0,1,1,0,0,1,1,0,2,2,1,2,2,2,2,        0,0,0,1,0,0,1,1,2,2,1,1,2,2,2,1,        0,0,0,0,2,0,0,1,2,2,1,1,2,2,1,1,        0,2,2,2,0,0,2,2,0,0,1,1,0,1,1,1,        0,0,0,0,0,0,0,0,1,1,2,2,1,1,2,2,        0,0,1,1,0,0,1,1,0,0,2,2,0,0,2,2,        0,0,2,2,0,0,2,2,1,1,1,1,1,1,1,1,        0,0,1,1,0,0,1,1,2,2,1,1,2,2,1,1,
    0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,        0,0,0,0,1,1,1,1,1,1,1,1,2,2,2,2,        0,0,0,0,1,1,1,1,2,2,2,2,2,2,2,2,        0,0,1,2,0,0,1,2,0,0,1,2,0,0,1,2,        0,1,1,2,0,1,1,2,0,1,1,2,0,1,1,2,        0,1,2,2,0,1,2,2,0,1,2,2,0,1,2,2,        0,0,1,1,0,1,1,2,1,1,2,2,1,2,2,2,        0,0,1,1,2,0,0,1,2,2,0,0,2,2,2,0,
    0,0,0,1,0,0,1,1,0,1,1,2,1,1,2,2,        0,1,1,1,0,0,1,1,2,0,0,1,2,2,0,0,        0,0,0,0,1,1,2,2,1,1,2,2,1,1,2,2,        0,0,2,2,0,0,2,2,0,0,2,2,1,1,1,1,        0,1,1,1,0,1,1,1,0,2,2,2,0,2,2,2,        0,0,0,1,0,0,0,1,2,2,2,1,2,2,2,1,        0,0,0,0,0,0,1,1,0,1,2,2,0,1,2,2,        0,0,0,0,1,1,0,0,2,2,1,0,2,2,1,0,
    0,1,2,2,0,1,2,2,0,0,1,1,0,0,0,0,        0,0,1,2,0,0,1,2,1,1,2,2,2,2,2,2,        0,1,1,0,1,2,2,1,1,2,2,1,0,1,1,0,        0,0,0,0,0,1,1,0,1,2,2,1,1,2,2,1,        0,0,2,2,1,1,0,2,1,1,0,2,0,0,2,2,        0,1,1,0,0,1,1,0,2,0,0,2,2,2,2,2,        0,0,1,1,0,1,2,2,0,1,2,2,0,0,1,1,        0,0,0,0,2,0,0,0,2,2,1,1,2,2,2,1,
    0,0,0,0,0,0,0,2,1,1,2,2,1,2,2,2,        0,2,2,2,0,0,2,2,0,0,1,2,0,0,1,1,        0,0,1,1,0,0,1,2,0,0,2,2,0,2,2,2,        0,1,2,0,0,1,2,0,0,1,2,0,0,1,2,0,        0,0,0,0,1,1,1,1,2,2,2,2,0,0,0,0,        0,1,2,0,1,2,0,1,2,0,1,2,0,1,2,0,        0,1,2,0,2,0,1,2,1,2,0,1,0,1,2,0,        0,0,1,1,2,2,0,0,1,1,2,2,0,0,1,1,
    0,0,1,1,1,1,2,2,2,2,0,0,0,0,1,1,        0,1,0,1,0,1,0,1,2,2,2,2,2,2,2,2,        0,0,0,0,0,0,0,0,2,1,2,1,2,1,2,1,        0,0,2,2,1,1,2,2,0,0,2,2,1,1,2,2,        0,0,2,2,0,0,1,1,0,0,2,2,0,0,1,1,        0,2,2,0,1,2,2,1,0,2,2,0,1,2,2,1,        0,1,0,1,2,2,2,2,2,2,2,2,0,1,0,1,        0,0,0,0,2,1,2,1,2,1,2,1,2,1,2,1,
    0,1,0,1,0,1,0,1,0,1,0,1,2,2,2,2,        0,2,2,2,0,1,1,1,0,2,2,2,0,1,1,1,        0,0,0,2,1,1,1,2,0,0,0,2,1,1,1,2,        0,0,0,0,2,1,1,2,2,1,1,2,2,1,1,2,        0,2,2,2,0,1,1,1,0,1,1,1,0,2,2,2,        0,0,0,2,1,1,1,2,1,1,1,2,0,0,0,2,        0,1,1,0,0,1,1,0,0,1,1,0,2,2,2,2,        0,0,0,0,0,0,0,0,2,1,1,2,2,1,1,2,
    0,1,1,0,0,1,1,0,2,2,2,2,2,2,2,2,        0,0,2,2,0,0,1,1,0,0,1,1,0,0,2,2,        0,0,2,2,1,1,2,2,1,1,2,2,0,0,2,2,        0,0,0,0,0,0,0,0,0,0,0,0,2,1,1,2,        0,0,0,2,0,0,0,1,0,0,0,2,0,0,0,1,        0,2,2,2,1,2,2,2,0,2,2,2,1,2,2,2,        0,1,0,1,2,2,2,2,2,2,2,2,2,2,2,2,        0,1,1,1,2,0,1,1,2,2,0,1,2,2,2,0,
};

const uint8_t g_bc7_table_anchor_index_third_subset_1[64] =
{
    3, 3,15,15, 8, 3,15,15,        8, 8, 6, 6, 6, 5, 3, 3,        3, 3, 8,15, 3, 3, 6,10,        5, 8, 8, 6, 8, 5,15,15,        8,15, 3, 5, 6,10, 8,15,        15, 3,15, 5,15,15,15,15,        3,15, 5, 5, 5, 8, 5,10,        5,10, 8,13,15,12, 3, 3
};

const uint8_t g_bc7_table_anchor_index_third_subset_2[64] =
{
    15, 8, 8, 3,15,15, 3, 8,        15,15,15,15,15,15,15, 8,        15, 8,15, 3,15, 8,15, 8,        3,15, 6,10,15,15,10, 8,        15, 3,15,10,10, 8, 9,10,        6,15, 8,15, 3, 6, 6, 8,        15, 3,15,15,15,15,15,15,        15,15,15,15, 3,15,15, 8
};

const uint8_t g_bc7_table_anchor_index_second_subset[64] = {    15,15,15,15,15,15,15,15,        15,15,15,15,15,15,15,15,        15, 2, 8, 2, 2, 8, 8,15,        2, 8, 2, 2, 8, 8, 2, 2,        15,15, 6, 8, 2, 8,15,15,        2, 8, 2, 2, 2,15,15, 6,        6, 2, 6, 8,15,15, 2, 2,        15,15,15,15,15, 2, 2,15 };

const u8 kWeights2[4] = {0, 21, 43, 64};
const u8 kWeights3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
const u8 kWeights4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct ModeInfo {
    u8 subsets, partitionBits, rotationBits, indexSelectionBits, colorBits, alphaBits, endpointPBits, sharedPBits, indexBits, index2Bits;
};
const ModeInfo kModes[8] = {
    {3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0}, {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
    {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2}, {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0},
};

// Reads the 128-bit block least significant bit first
struct Bits {
    const u8* data;
    u32 pos = 0;
    u32 get(u32 count) {
        u32 v = 0;
        for (u32 i = 0; i < count; ++i, ++pos) v |= static_cast<u32>((data[pos >> 3] >> (pos & 7)) & 1) << i;
        return v;
    }
};

u8 interpolate(u32 a, u32 b, u32 index, u32 bits) {
    const u8* w = bits == 2 ? kWeights2 : bits == 3 ? kWeights3 : kWeights4;
    return static_cast<u8>((a * (64 - w[index]) + b * w[index] + 32) >> 6);
}

void decodeBc7Block(const u8* block, u8 out[16][4]) {
    u32 mode = 0;
    while (mode < 8 && !((block[0] >> mode) & 1)) ++mode;
    if (mode == 8) { // reserved: transparent black
        std::memset(out, 0, 64);
        return;
    }
    const ModeInfo& m = kModes[mode];
    Bits bits{block};
    bits.pos = mode + 1;
    const u32 partition = bits.get(m.partitionBits);
    const u32 rotation = bits.get(m.rotationBits);
    const u32 indexSelection = bits.get(m.indexSelectionBits);
    u32 endpoints[6][4] = {}; // [subset * 2 + end][channel]
    const u32 ends = m.subsets * 2;
    for (u32 c = 0; c < 3; ++c)
        for (u32 e = 0; e < ends; ++e) endpoints[e][c] = bits.get(m.colorBits);
    for (u32 e = 0; e < ends; ++e) endpoints[e][3] = m.alphaBits ? bits.get(m.alphaBits) : 255;
    u32 pbits[6] = {};
    if (m.endpointPBits)
        for (u32 e = 0; e < ends; ++e) pbits[e] = bits.get(1);
    if (m.sharedPBits)
        for (u32 s = 0; s < m.subsets; ++s) pbits[s * 2] = pbits[s * 2 + 1] = bits.get(1);
    const bool hasP = m.endpointPBits || m.sharedPBits;
    // Expand to 8 bits: the p-bit becomes the lowest bit before replicating the high bits into the free low ones
    for (u32 e = 0; e < ends; ++e)
        for (u32 c = 0; c < 4; ++c) {
            const bool alpha = c == 3;
            if (alpha && !m.alphaBits) continue;
            u32 v = endpoints[e][c];
            u32 n = alpha ? m.alphaBits : m.colorBits;
            if (hasP) {
                v = (v << 1) | pbits[e];
                ++n;
            }
            endpoints[e][c] = (v << (8 - n)) | (v >> (2 * n - 8));
        }

    const u8* subsetOf = m.subsets == 1 ? nullptr : m.subsets == 2 ? &g_bc7_partition2[partition * 16] : &g_bc7_partition3[partition * 16];
    auto anchor = [&](u32 pixel) {
        if (pixel == 0) return true;
        if (m.subsets == 2) return pixel == g_bc7_table_anchor_index_second_subset[partition];
        if (m.subsets == 3)
            return pixel == g_bc7_table_anchor_index_third_subset_1[partition] || pixel == g_bc7_table_anchor_index_third_subset_2[partition];
        return false;
    };
    u32 index1[16], index2[16] = {};
    for (u32 p = 0; p < 16; ++p) index1[p] = bits.get(m.indexBits - (anchor(p) ? 1 : 0));
    if (m.index2Bits)
        for (u32 p = 0; p < 16; ++p) index2[p] = bits.get(m.index2Bits - (p == 0 ? 1 : 0));

    for (u32 p = 0; p < 16; ++p) {
        const u32 s = subsetOf ? subsetOf[p] : 0;
        const u32* a = endpoints[s * 2];
        const u32* b = endpoints[s * 2 + 1];
        u32 colorIndex = index1[p], colorBits = m.indexBits, alphaIndex = index1[p], alphaBits = m.indexBits;
        if (m.index2Bits) { // modes 4 and 5: a second index set; mode 4's selection bit swaps which one colors use
            alphaIndex = index2[p];
            alphaBits = m.index2Bits;
            if (indexSelection) {
                std::swap(colorIndex, alphaIndex);
                std::swap(colorBits, alphaBits);
            }
        }
        u8* px = out[p];
        for (u32 c = 0; c < 3; ++c) px[c] = interpolate(a[c], b[c], colorIndex, colorBits);
        px[3] = m.alphaBits ? interpolate(a[3], b[3], alphaIndex, alphaBits) : 255;
        if (rotation) std::swap(px[3], px[rotation - 1]); // 1: swap A with R, 2: with G, 3: with B
    }
}

// One BC4 channel (BC5 has two)
void decodeBc4Channel(const u8* block, u8 out[16][4], u32 channel) {
    const u32 a = block[0], b = block[1];
    u8 palette[8];
    palette[0] = static_cast<u8>(a);
    palette[1] = static_cast<u8>(b);
    if (a > b)
        for (u32 i = 1; i < 7; ++i) palette[i + 1] = static_cast<u8>(((7 - i) * a + i * b + 3) / 7);
    else {
        for (u32 i = 1; i < 5; ++i) palette[i + 1] = static_cast<u8>(((5 - i) * a + i * b + 2) / 5);
        palette[6] = 0;
        palette[7] = 255;
    }
    u64 indices = 0;
    for (u32 i = 0; i < 6; ++i) indices |= static_cast<u64>(block[2 + i]) << (8 * i);
    for (u32 p = 0; p < 16; ++p) out[p][channel] = palette[(indices >> (3 * p)) & 7];
}

} // namespace

void decodeBcToRgba8(Format format, u32 width, u32 height, const void* data, u8* rgba) {
    const u8* src = static_cast<const u8*>(data);
    const bool bc5 = format == Format::Bc5Unorm;
    for (u32 by = 0; by < (height + 3) / 4; ++by)
        for (u32 bx = 0; bx < (width + 3) / 4; ++bx, src += 16) {
            u8 block[16][4];
            if (bc5) {
                decodeBc4Channel(src, block, 0);
                decodeBc4Channel(src + 8, block, 1);
                for (auto& px : block) { // sampled like the BC5 format: (r, g, 0, 1)
                    px[2] = 0;
                    px[3] = 255;
                }
            } else {
                decodeBc7Block(src, block);
            }
            for (u32 y = 0; y < 4; ++y) {
                const u32 py = by * 4 + y;
                if (py >= height) break;
                for (u32 x = 0; x < 4; ++x) {
                    const u32 px = bx * 4 + x;
                    if (px >= width) break;
                    std::memcpy(rgba + (static_cast<size_t>(py) * width + px) * 4, block[y * 4 + x], 4);
                }
            }
        }
}

bool decodeBlocksToRgba8(Format format, u32 width, u32 height, const void* data, u8* rgba) {
    if (isAstc(format)) return decodeAstcToRgba8(format, width, height, data, rgba);
    decodeBcToRgba8(format, width, height, data, rgba);
    return true;
}

Format storedFormat(Format format, bool bc, bool astc) {
    if (isBc(format) ? bc : isAstc(format) ? astc : true) return format;
    return format == Format::Bc7Srgb || format == Format::Astc4x4Srgb ? Format::Rgba8Srgb : Format::Rgba8Unorm;
}

TextureInit textureForGpu(const TextureInit& given, bool bc, bool astc, std::vector<u8>& pixels) {
    TextureInit init = given;
    init.format = storedFormat(given.format, bc, astc);
    if (init.format == given.format) return init;
    const u32 faces = given.cube ? 6u : 1u;
    u64 total = 0;
    for (u32 mip = 0; mip < given.mipLevels; ++mip) total += faces * textureMipBytes(init.format, std::max(1u, given.width >> mip), std::max(1u, given.height >> mip));
    pixels.resize(total);
    const u8* src = static_cast<const u8*>(given.data);
    u8* dst = pixels.data();
    for (u32 face = 0; face < faces; ++face)
        for (u32 mip = 0; mip < given.mipLevels; ++mip) {
            const u32 w = std::max(1u, given.width >> mip), h = std::max(1u, given.height >> mip);
            decodeBlocksToRgba8(given.format, w, h, src, dst);
            src += textureMipBytes(given.format, w, h);
            dst += textureMipBytes(init.format, w, h);
        }
    init.data = pixels.data();
    return init;
}

} // namespace mkrhi
