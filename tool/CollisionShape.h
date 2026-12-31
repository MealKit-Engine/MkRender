#pragma once

#include "mkrender/Math.h"
#include "mkrender/Mesh.h"

#include <vector>

// What the game collides with for a solid object that has a model: the convex hull of the engine's hull points (asset/ModelImport.cpp
// takes them from the merged mesh, the games give them to physics::PhysicsWorld::createConvexHull). No window, no GPU.
namespace mkrender::tool {

// Every vertex, or every (count / 1024)th of a large mesh, like the engine's import
std::vector<Vec3> collisionHullPoints(const MeshData& mesh);

// The hull's edges as pairs of points, without the diagonals of flat faces. Points that enclose no volume give the box around them, as
// the engine falls back to
std::vector<Vec3> hullEdges(const std::vector<Vec3>& points);

} // namespace mkrender::tool
