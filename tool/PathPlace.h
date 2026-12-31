#pragma once

#include "SceneEdit.h"

#include <string>
#include <vector>

// "Place along path": where the copies of a model or prefab go along a path object, and which objects were placed there before.
// The copies are ordinary objects in one folder that carries the path's id, so placing again replaces them. No window, no GPU.
namespace mkrender::tool {

struct PathPlaceOptions {
    f32 spacing = 0.0f; // meters from one copy to the next; 0: end to end (the model's own length)
    f32 side = 0.0f;    // to the right of the walking direction, meters
    f32 height = 0.0f;  // above the path, meters
    bool stretch = true; // a whole number fits each run: end to end the copies are scaled to meet, else the spacing changes
    bool tilt = true;    // follow the slope; off: the copies stay upright
    int forward = 0;     // the model's axis that points along the path: 0 +Z, 1 +X, 2 -Z, 3 -X
};

struct PathPiece {
    Vec3 position; // of the model's origin, world
    Quat rotation;
    f32 stretch = 1.0f; // scale of the axis that runs along the path (pathStretchAxis)
};

// The path object's line in the world as the game walks it (smoothed if it is); a closed one ends where it starts
std::vector<Vec3> pathLine(const Scene& scene, const Entity& path);

inline constexpr size_t kMaxPathPieces = 2000;
// lo..hi: the box of the model (or prefab) in its own space. standOn: the box's bottom comes to the path, else its origin.
// An unsmoothed path that is stretched to fit is fitted segment by segment, so corners stay corners.
// Gives at most kMaxPathPieces + 1 (more than the limit: too many)
std::vector<PathPiece> piecesAlongPath(const Scene& scene, const Entity& path, Vec3 lo, Vec3 hi, bool standOn, const PathPlaceOptions& options);

int pathStretchAxis(const PathPlaceOptions& options); // 0 x, 2 z
// The model's length along the path with these options
f32 pathModelLength(Vec3 lo, Vec3 hi, const PathPlaceOptions& options);
// A prefab's objects made longer along `axis` (0 x, 2 z) before they are placed: its top objects move apart and scale.
// The indices of the objects whose scale changed
std::vector<size_t> stretchPrefab(Scene& prefab, int axis, f32 factor);

// The folder of the copies along this path
std::string pathSetFolder(const Entity& path);
// The objects placed along the path before (also after it was renamed)
std::vector<u32> pathSet(const Scene& scene, u32 pathId);
// Removes them (part of the open step). Objects under them that aren't of the set go to the top level and stay where they are
void removePathSet(SceneEdit& edit, const Scene& scene, u32 pathId);

} // namespace mkrender::tool
