// ASTC 4x4 blocks to RGBA8 with Arm's astc-encoder (MKRHI_ASTC): for GPUs without ASTC and for code that needs the pixels
#include "mkrhi/BcDecode.h"

#include <cstring>

#if MKRHI_ASTC
#include "astcenc.h"
#endif

namespace mkrhi {

bool decodeAstcToRgba8(Format format, u32 width, u32 height, const void* data, u8* rgba) {
#if MKRHI_ASTC
    astcenc_config config;
    astcenc_context* context = nullptr;
    const astcenc_profile profile = format == Format::Astc4x4Srgb ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR;
    const astcenc_swizzle swizzle{ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A};
    void* slice = rgba;
    astcenc_image image{width, height, 1, ASTCENC_TYPE_U8, &slice};
    bool ok = astcenc_config_init(profile, 4, 4, 1, ASTCENC_PRE_FASTEST, ASTCENC_FLG_DECOMPRESS_ONLY, &config) == ASTCENC_SUCCESS &&
              astcenc_context_alloc(&config, 1, &context, nullptr) == ASTCENC_SUCCESS;
    ok = ok && astcenc_decompress_image(context, static_cast<const u8*>(data), textureMipBytes(format, width, height), &image, &swizzle, 0) == ASTCENC_SUCCESS;
    astcenc_context_free(context);
    if (ok) return true;
#else
    (void)format, (void)data;
#endif
    std::memset(rgba, 128, static_cast<size_t>(width) * height * 4); // gray; flat as a normal map
    return false;
}

} // namespace mkrhi
