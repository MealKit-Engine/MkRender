#pragma once
// BC7/BC5 blocks to RGBA8 (BcDecode.cpp): the fallback for GPUs without BC texture compression, and for whoever needs the pixels
#include "mkrhi/Rhi.h"

namespace mkrhi {

// format: Bc7Unorm, Bc7Srgb or Bc5Unorm. rgba: width * height * 4 bytes (one mip level)
void decodeBcToRgba8(Format format, u32 width, u32 height, const void* data, u8* rgba);

} // namespace mkrhi
