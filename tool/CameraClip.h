#pragma once

// The camera animations of a glTF file, as the engine plays them in cutscenes (module-asset Cutscene.cpp): the first node with a camera,
// every animation that moves it baked at 30 Hz, its parents at rest.
#include "mkrender/Math.h"

#include <string>
#include <vector>

namespace mkrender::tool {

struct CameraKey {
    Vec3 position;          // MealKit coordinates (left-handed, y up)
    Quat rotation;          // looks along rotate(rotation, +z)
    f32 fovDegrees = 60.0f; // vertical
};

struct CameraClip {
    std::string name;
    std::vector<CameraKey> keys; // at least 1
    f32 duration = 0.0f;         // seconds
};

bool loadCameraClips(const std::string& file, std::vector<CameraClip>& out, std::string& error); // file: absolute path
CameraKey sampleCamera(const CameraClip& clip, f32 seconds); // clamped to the clip

} // namespace mkrender::tool
