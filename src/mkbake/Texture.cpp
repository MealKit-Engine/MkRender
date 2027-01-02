#include "mkrender/Bake.h"

#include "mkrhi/BcDecode.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#if MKBAKE_BC
#include "bc7enc.h"
#include "rgbcx.h"
#endif
#if MKRHI_ASTC_ENCODE
#include "astcenc.h"
#endif

// Moved from MealKit's modules/render/TextureCache.cpp: same mips, same blocks, same cache bytes and names.
namespace mkrender {
namespace {

// Cache file: "MKTX", format version, platform format family (0 = BC, 1 = ASTC), mkrhi::Format, size, mip count, data
constexpr u32 kMagic = 0x58544B4D; // "MKTX"
constexpr u32 kVersion = 2;        // bump when the compression changes (it's in the cache name, so old files aren't used). 2: opaque stays opaque
constexpr u32 kFamilyBc = 0, kFamilyAstc = 1;

std::atomic<TextureBlocks> g_blocks{TextureBlocks::Bc};

struct Header {
    u32 magic, version, family, format, width, height, mipLevels, reserved;
};

f32 toLinear(u8 c) {
    const f32 v = c / 255.0f;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}
u8 toSrgb(f32 v) {
    v = std::clamp(v, 0.0f, 1.0f);
    const f32 s = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return static_cast<u8>(s * 255.0f + 0.5f);
}

#if MKBAKE_BC
// A block without transparency. bc7enc leaves alpha out of its choice there, and its mode 6 (alpha shares a low bit with the colors) often
// comes back as 254: drawn blended, a dark picture lets a bright one behind it through in blocks. So each mode is tried by itself, mode 6
// held to the low bit that gives 255 (a negative weight makes that bit always win), and the closer one is kept
void compressOpaque(u8* dst, const u8* block, bc7enc_compress_block_params params) {
    u8 tried[2][16];
    u32 error[2] = {};
    for (int i = 0; i < 2; ++i) {
        params.m_mode_mask = i == 0 ? 1u << 1 : 1u << 6;
        params.m_pbit1_weight = i == 0 ? 1.0f : -1.0f;
        bc7enc_compress_block(tried[i], block, &params);
        u8 back[16 * 4];
        mkrhi::decodeBcToRgba8(mkrhi::Format::Bc7Unorm, 4, 4, tried[i], back);
        for (int c = 0; c < 16 * 4; ++c) error[i] += static_cast<u32>((back[c] - block[c]) * (back[c] - block[c]));
    }
    std::memcpy(dst, tried[error[1] < error[0]], 16);
}

// Per 4x4 block, edges repeat the last pixel
void compress(const std::vector<u8>& rgba, u32 w, u32 h, TextureUsage usage, std::vector<u8>& out) {
    static const bool ready = [] {
        bc7enc_compress_block_init();
        rgbcx::init();
        return true;
    }();
    (void)ready;
    bc7enc_compress_block_params params;
    bc7enc_compress_block_params_init(&params);
    if (usage != TextureUsage::Color) bc7enc_compress_block_params_init_linear_weights(&params);
    params.m_uber_level = 1; // between quality and speed (once at load)
    const u32 bw = (w + 3) / 4, bh = (h + 3) / 4;
    const size_t start = out.size();
    out.resize(start + static_cast<size_t>(bw) * bh * 16);
    u8 block[16 * 4];
    for (u32 by = 0; by < bh; ++by) {
        for (u32 bx = 0; bx < bw; ++bx) {
            bool opaque = true;
            for (u32 y = 0; y < 4; ++y)
                for (u32 x = 0; x < 4; ++x) {
                    const u32 sx = std::min(bx * 4 + x, w - 1), sy = std::min(by * 4 + y, h - 1);
                    std::memcpy(block + (y * 4 + x) * 4, &rgba[(static_cast<size_t>(sy) * w + sx) * 4], 4);
                    opaque &= block[(y * 4 + x) * 4 + 3] == 255;
                }
            u8* dst = out.data() + start + (static_cast<size_t>(by) * bw + bx) * 16;
            if (usage == TextureUsage::Normal) rgbcx::encode_bc5_hq(dst, block, 0, 1, 4);
            else if (opaque) compressOpaque(dst, block, params);
            else bc7enc_compress_block(dst, block, &params);
        }
    }
}
#endif

#if MKRHI_ASTC_ENCODE
// Every mip as ASTC 4x4 (16 bytes a block like BC7). A normal map keeps r and g in an RGB block with blue at 0, so it reads (r, g, 0, 1) like BC5
bool compressAstc(const std::vector<std::vector<u8>>& mips, u32 width, u32 height, TextureUsage usage, std::vector<u8>& out) {
    astcenc_config config;
    const astcenc_profile profile = usage == TextureUsage::Color ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR;
    if (astcenc_config_init(profile, 4, 4, 1, ASTCENC_PRE_FAST, 0, &config) != ASTCENC_SUCCESS) return false;
    if (usage == TextureUsage::Normal) config.cw_b_weight = config.cw_a_weight = 0.01f; // constant: all the precision to r and g
    astcenc_context* context = nullptr;
    if (astcenc_context_alloc(&config, 1, &context, nullptr) != ASTCENC_SUCCESS) return false;
    const astcenc_swizzle swizzle = usage == TextureUsage::Normal ? astcenc_swizzle{ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_0, ASTCENC_SWZ_1}
                                                                  : astcenc_swizzle{ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A};
    bool ok = true;
    for (size_t mip = 0; mip < mips.size() && ok; ++mip) {
        const u32 w = std::max(1u, width >> mip), h = std::max(1u, height >> mip);
        void* slice = const_cast<u8*>(mips[mip].data()); // the encoder only reads it
        astcenc_image image{w, h, 1, ASTCENC_TYPE_U8, &slice};
        const size_t start = out.size(), bytes = mkrhi::textureMipBytes(mkrhi::Format::Astc4x4Unorm, w, h);
        out.resize(start + bytes);
        ok = (mip == 0 || astcenc_compress_reset(context) == ASTCENC_SUCCESS) &&
             astcenc_compress_image(context, &image, &swizzle, out.data() + start, bytes, 0) == ASTCENC_SUCCESS;
    }
    astcenc_context_free(context);
    return ok;
}
#endif

} // namespace

void setTextureBlocks(TextureBlocks blocks) { g_blocks = blocks; }
TextureBlocks textureBlocks() { return g_blocks; }

void buildMips(const u8* rgba, u32 width, u32 height, bool srgb, bool normal, std::vector<std::vector<u8>>& mips) {
    mips.clear();
    mips.emplace_back(rgba, rgba + static_cast<size_t>(width) * height * 4);
    u32 w = width, h = height;
    while (w > 1 || h > 1) {
        const u32 nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        const std::vector<u8>& src = mips.back();
        std::vector<u8> dst(static_cast<size_t>(nw) * nh * 4);
        for (u32 y = 0; y < nh; ++y)
            for (u32 x = 0; x < nw; ++x) {
                f32 sum[4] = {};
                for (u32 dy = 0; dy < 2; ++dy)
                    for (u32 dx = 0; dx < 2; ++dx) {
                        const u32 sx = std::min(x * 2 + dx, w - 1), sy = std::min(y * 2 + dy, h - 1);
                        const u8* p = &src[(static_cast<size_t>(sy) * w + sx) * 4];
                        for (int c = 0; c < 4; ++c) sum[c] += (srgb && c < 3) ? toLinear(p[c]) : p[c] / 255.0f;
                    }
                u8* q = &dst[(static_cast<size_t>(y) * nw + x) * 4];
                if (normal) { // normals are averaged and renormalized to length 1
                    f32 n[3];
                    for (int c = 0; c < 3; ++c) n[c] = sum[c] / 2.0f - 1.0f; // (sum/4)*2-1
                    const f32 len = std::max(1e-6f, std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]));
                    for (int c = 0; c < 3; ++c) q[c] = static_cast<u8>(std::clamp(n[c] / len * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                    q[3] = static_cast<u8>(sum[3] / 4.0f * 255.0f + 0.5f);
                    continue;
                }
                for (int c = 0; c < 4; ++c)
                    q[c] = (srgb && c < 3) ? toSrgb(sum[c] / 4.0f) : static_cast<u8>(sum[c] / 4.0f * 255.0f + 0.5f);
            }
        mips.push_back(std::move(dst));
        w = nw;
        h = nh;
    }
}

bool hasTextureCompression(TextureBlocks blocks) { return blocks == TextureBlocks::Astc ? MKRHI_ASTC_ENCODE != 0 : MKBAKE_BC != 0; }

bool compressTexture(const u8* rgba, u32 width, u32 height, TextureUsage usage, CompressedTexture& out) {
    if (!hasTextureCompression(textureBlocks())) return false;
#if MKBAKE_BC || MKRHI_ASTC_ENCODE
    std::vector<std::vector<u8>> mips;
    buildMips(rgba, width, height, usage == TextureUsage::Color, usage == TextureUsage::Normal, mips);
    out.width = width;
    out.height = height;
    out.mipLevels = static_cast<u32>(mips.size());
    out.data.clear();
#if MKRHI_ASTC_ENCODE
    if (textureBlocks() == TextureBlocks::Astc) {
        out.format = usage == TextureUsage::Color ? mkrhi::Format::Astc4x4Srgb : mkrhi::Format::Astc4x4Unorm;
        return compressAstc(mips, width, height, usage, out.data);
    }
#endif
#if MKBAKE_BC
    out.format = usage == TextureUsage::Normal  ? mkrhi::Format::Bc5Unorm
                 : usage == TextureUsage::Color ? mkrhi::Format::Bc7Srgb
                                                : mkrhi::Format::Bc7Unorm;
    for (u32 mip = 0; mip < out.mipLevels; ++mip)
        compress(mips[mip], std::max(1u, width >> mip), std::max(1u, height >> mip), usage, out.data);
#endif
    return true;
#else
    (void)rgba, (void)width, (void)height, (void)usage, (void)out;
    return false;
#endif
}

std::string textureCacheName(const void* encoded, size_t bytes, TextureUsage usage) {
    u64 h = fnv1a64(encoded, bytes);
    const u64 parts[2] = {static_cast<u64>(usage), kVersion}; // MealKit Hasher::add(u64) twice
    h = fnv1a64(parts, sizeof(parts), h);
    if (const u64 family = kFamilyAstc; textureBlocks() == TextureBlocks::Astc) h = fnv1a64(&family, sizeof(family), h); // BC names stay as they were
    char name[40];
    std::snprintf(name, sizeof(name), "%016llx.mktex", static_cast<unsigned long long>(h));
    return name;
}

std::string textureFileBytes(const CompressedTexture& t) {
    const Header hd{kMagic, kVersion, mkrhi::isAstc(t.format) ? kFamilyAstc : kFamilyBc, static_cast<u32>(t.format), t.width, t.height, t.mipLevels, 0};
    std::string file(reinterpret_cast<const char*>(&hd), sizeof(hd));
    file.append(reinterpret_cast<const char*>(t.data.data()), t.data.size());
    return file;
}

bool readTextureFile(const std::string& file, CompressedTexture& out) {
    if (file.size() < sizeof(Header)) return false;
    Header hd;
    std::memcpy(&hd, file.data(), sizeof(hd));
    if (hd.magic != kMagic || hd.version < 1 || hd.version > kVersion || hd.family > kFamilyAstc || hd.mipLevels == 0 || hd.mipLevels > 16) return false;
    const mkrhi::Format format = static_cast<mkrhi::Format>(hd.format);
    if (hd.family == kFamilyAstc ? !mkrhi::isAstc(format) : !mkrhi::isBc(format)) return false;
    u64 expect = 0;
    for (u32 mip = 0; mip < hd.mipLevels; ++mip)
        expect += mkrhi::textureMipBytes(format, std::max(1u, hd.width >> mip), std::max(1u, hd.height >> mip));
    if (file.size() != sizeof(Header) + expect) return false;
    out.width = hd.width;
    out.height = hd.height;
    out.mipLevels = hd.mipLevels;
    out.format = format;
    out.data.assign(file.begin() + sizeof(Header), file.end());
    return true;
}

} // namespace mkrender
