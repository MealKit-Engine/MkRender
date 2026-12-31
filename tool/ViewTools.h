#pragma once

#include "SceneFile.h"

#include <array>
#include <string>
#include <vector>

// The geometry and text behind the view's editing tools (AppViewTools.cpp): copy and paste between scenes, resting an object on a surface,
// the side views. No window, no GPU.
namespace mkrender::tool {

// ---- Copy and paste. The clipboard holds entity blocks as text, so it works between two scenes, projects and MkRender windows:
// the objects with what is under them, the top ones in world coordinates, folders and layers kept
std::string clipText(const Scene& scene, const std::vector<u32>& roots);
bool readClip(const std::string& text, std::vector<Entity>& out); // false: something else is on the clipboard

// ---- Surfaces
// The rotation with its up axis turned to the normal the short way (the heading stays as close as it can)
Quat alignUp(Quat rotation, Vec3 normal);
// How far below its origin, along the normal, the box lo..hi of an object reaches: origin = surface + normal * this lets it touch
f32 restDistance(Vec3 lo, Vec3 hi, const Transform& at, Vec3 normal);
// Where a ray meets the plane through `point`; false: beside it or behind the start
bool rayPlane(Vec3 eye, Vec3 dir, Vec3 point, Vec3 normal, Vec3& out);

// ---- What a virtual camera shows when the game starts, the way the engine's camera brain places it (module-camera
// Brain::evaluate), without player input, walls or blending. A camera with no follow target follows the player: the first
// spawn point stands in for it (fromSpawn)
struct CameraView {
    Vec3 eye, forward{0, 0, 1};
    f32 fov = 60.0f; // vertical, degrees; 60 is the engine's default player setting for cameras with fov 0
    bool fromSpawn = false;
};
CameraView cameraView(const Scene& scene, const Entity& camera);

// ---- Top, front and side views: straight on, without perspective, sharing one center and zoom
struct SideAxes {
    const char* name; // English, shown through tr()
    Vec3 right, up, forward;
};
const std::array<SideAxes, 3>& sideAxes(); // top, front, side
struct SideView {
    Vec3 center;
    f32 halfHeight = 10.0f; // meters from the middle to the upper edge
    f32 x = 0, y = 0, width = 1, height = 1; // where the picture is on screen

    f32 metersPerPixel() const { return halfHeight * 2.0f / height; }
    void project(const SideAxes& axes, Vec3 world, f32& sx, f32& sy) const;
    Vec3 unproject(const SideAxes& axes, f32 sx, f32 sy) const; // on the plane through the center
    void zoom(const SideAxes& axes, f32 factor, f32 sx, f32 sy); // what is under the mouse stays there
};

// ---- Blockout: plain solid boxes to build a level's shape with, before there are models. `at` is the middle of the floor they stand on.
// The boxes come with names and one folder, without ids
struct BlockoutStairs {
    int steps = 8;
    float width = 2.0f, rise = 0.25f, run = 0.4f; // of one step; they climb toward +z
};
struct BlockoutRoom {
    float width = 8.0f, depth = 8.0f, height = 3.0f, wall = 0.25f;
    bool door = true; // a doorway in the wall toward -z
};
struct BlockoutRamp {
    float width = 2.0f, length = 4.0f, height = 1.0f; // on the floor; it climbs toward +z
    float thickness = 0.25f;                          // of the tilted slab
};
struct BlockoutCylinder {
    float diameter = 2.0f, height = 3.0f; // from side to opposite side
    int sides = 16;                       // even: half as many boxes, crossed at the middle
};
std::vector<Entity> blockoutStairs(Vec3 at, const BlockoutStairs& stairs);
std::vector<Entity> blockoutRoom(Vec3 at, const BlockoutRoom& room);
std::vector<Entity> blockoutRamp(Vec3 at, const BlockoutRamp& ramp); // one tilted box, its upper face from the floor to the height
std::vector<Entity> blockoutCylinder(Vec3 at, const BlockoutCylinder& cylinder); // together a prism with `sides` flat sides

} // namespace mkrender::tool
