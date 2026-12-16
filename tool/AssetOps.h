#pragma once

#include <mkrender/Terrain.h>

#include <string>
#include <string_view>
#include <vector>

// Brush data as co-edit "asset" ops (MealKit-Contract "Co-edit ops"): what a stroke changed, as text every editor applies the same way.
//   h  heightmap rectangle   "<size> <x0> <z0> <w> <h> <hex>"   4 hex digits per sample, rows from z0, x0 first
//   s  splat map rectangle   the same with 8 hex digits per texel
//   a  scatter add           "x y z yaw scale;x y z yaw scale;..."   appended
//   e  scatter erase         "cx cz radius"   every instance closer than radius (x/z) goes
//   c  scatter clear         ""
//   r  scatter put back      "idx x y z yaw scale;..."   ascending idx: each goes in at its place (what the undo of an erase sends)
//   x  scatter remove at     "idx;idx;..."   ascending (what the undo of a put back sends)
//   k  check          "<h|s|t> <hash>"   the hash of the file as the sender found it (no change to the data)
//   t  scatter cut           "n"   the last n go (what the undo of an add sends)
// Each function checks the op against the data (size, range, indices): false = the op is not valid for it (it changes nothing).
// `changed` says whether the data differs afterwards; `inv` gets the op (how, value) that takes it back.
namespace mkrender::tool::assetops {

struct Inverse {
    char how = 0;
    std::string value;
};

std::string heightValue(const Heightmap& map, const SampleRect& rect);
std::string splatValue(const Splatmap& map, const SampleRect& rect);
bool applyHeight(Heightmap& map, std::string_view value, bool apply, SampleRect* touched, bool* changed, Inverse* inv);
bool applySplat(Splatmap& map, std::string_view value, bool apply, SampleRect* touched, bool* changed, Inverse* inv);
// 16 hex digits over the data (FNV-1a): the same data gives the same text on every machine
std::string hashHeight(const Heightmap& map);
std::string hashSplat(const Splatmap& map);
std::string hashScatter(const std::vector<ScatterInstance>& items);
std::string itemsText(const std::vector<ScatterInstance>& items, size_t from);
bool applyScatter(std::vector<ScatterInstance>& items, char how, std::string_view value, bool apply, bool* changed, Inverse* inv);

} // namespace mkrender::tool::assetops
