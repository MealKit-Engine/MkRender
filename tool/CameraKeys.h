#pragma once

// Camera moves keyed in the Cutscene window. They are kept as an ordinary glTF with an animated camera, so the engine plays it like one
// exported from Blender. The keys themselves are in the file's asset.extras, so they can be edited again.
#include "mkrender/Math.h"

#include <string>
#include <string_view>
#include <vector>

namespace mkrender::tool {

struct PathKey {
    f32 time = 0.0f; // seconds, on a 30 Hz frame
    Vec3 position;   // MealKit coordinates (left-handed, y up)
    Quat rotation;   // looks along rotate(rotation, +z)
};

struct CameraPath {
    f32 fovDegrees = 50.0f; // vertical; a glTF camera has one for the whole move
    bool smooth = true;     // curves through the keys; off: straight from one to the next
    std::vector<PathKey> keys; // by time
};

f32 pathFrameTime(f32 seconds); // the nearest 30 Hz frame, not below 0
int setPathKey(CameraPath& path, const PathKey& key); // replaces the key of its frame; the key's place in the list
PathKey samplePath(const CameraPath& path, f32 seconds);
std::string cameraPathGltf(const CameraPath& path);
// False for a file that wasn't made here (a Blender export)
bool readCameraPath(std::string_view gltf, CameraPath& out);

} // namespace mkrender::tool
