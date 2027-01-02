#pragma once
// BC7/BC5 and ASTC blocks to RGBA8 (BcDecode.cpp, AstcDecode.cpp): the fallback for GPUs without that compression, and for whoever needs the pixels
#include "mkrhi/Rhi.h"

#include <vector>

namespace mkrhi {

// format: Bc7Unorm, Bc7Srgb or Bc5Unorm. rgba: width * height * 4 bytes (one mip level)
void decodeBcToRgba8(Format format, u32 width, u32 height, const void* data, u8* rgba);

// format: Astc4x4Unorm or Astc4x4Srgb. false when the build has no ASTC decoder (MKRHI_ASTC), rgba is then mid-gray
bool decodeAstcToRgba8(Format format, u32 width, u32 height, const void* data, u8* rgba);
// Either family. false as above
bool decodeBlocksToRgba8(Format format, u32 width, u32 height, const void* data, u8* rgba);

// The format a texture gets on a GPU that samples BC and/or ASTC: RGBA8 for a family it lacks; other formats stay
Format storedFormat(Format format, bool bc, bool astc);
// The same texture for that GPU: every face and mip decoded into pixels, in the order TextureInit has, or as given when nothing has to change
TextureInit textureForGpu(const TextureInit& given, bool bc, bool astc, std::vector<u8>& pixels);

} // namespace mkrhi
