#pragma once

#include "mkrender/Math.h"

#include <string>
#include <vector>

// The navigation mesh the engine bakes, for the view: assets/navmesh/<scene>.navmesh (engine asset/SceneNavMesh.h "MKNF", holding
// sim/NavMesh.h "MKNM"). Baking stays in the engine: the game's own headless program makes it from the collision a match has
// (--bake-navmesh), or without a built game the engine's mealkit_navbake makes it from the scene alone. This tool only starts one of them
// and reads the file. No window, no GPU.
namespace mkrender::tool {

struct NavEdge {
    Vec3 a, b;
    bool outline = false; // no polygon on the other side
};

struct NavMeshView {
    std::vector<NavEdge> edges; // every edge once, in meters
    u32 polygons = 0;
};

// False (out empty) when the bytes are not a navmesh file of the version read here
bool readNavMesh(const std::string& bytes, NavMeshView& out);

// Relative to assets ("navmesh/arena.navmesh")
std::string navMeshFileFor(const std::string& sceneStem);

// <name>_headless of a project's Release build, where MkEditor builds and looks for it (the engine repo's samples are built by the
// engine's own tree). Empty when it is not there
std::string headlessProgram(const std::string& projectDirectory, const std::string& projectName);

// mealkit_navbake of the project's engine (mkcontract::projectEngine), beside its built editor. Empty when it is not there
std::string engineNavBaker(const std::string& engineDirectory);

// What the program printed: the "NAVMESH baked" line's polygon count, or the last [ERROR] line
struct NavBakeResult {
    bool ok = false;
    u32 polygons = 0;
    std::string error;
    std::string without; // mealkit_navbake: objects only the game's code understands, "Door 3, JumpPad 1"
};
NavBakeResult navBakeResult(const std::string& output, int exitCode);

} // namespace mkrender::tool
