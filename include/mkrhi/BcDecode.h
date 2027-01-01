#pragma once
// BC7/BC5 blocks to RGBA8 (BcDecode.cpp): the fallback for GPUs without BC texture compression, and for whoever needs the pixels
#include "mkrhi/Rhi.h"

#include <vector>

namespace mkrhi {

// format: Bc7Unorm, Bc7Srgb or Bc5Unorm. rgba: width * height * 4 bytes (one mip level)
void decodeBcToRgba8(Format format, u32 width, u32 height, const void* data, u8* rgba);

// The RGBA8 format a BC7/BC5 texture gets on a GPU without BC; other formats stay
Format formatWithoutBc(Format format);
// The same texture without BC: every face and mip decoded into pixels, in the order TextureInit has. Other formats come back as given
TextureInit textureWithoutBc(const TextureInit& given, std::vector<u8>& pixels);

} // namespace mkrhi
