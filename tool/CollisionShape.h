#pragma once

#include "ImportSettings.h"
#include "mkrender/Math.h"
#include "mkrender/Mesh.h"

#include <vector>

// What the game collides with for a solid object that has a model (the engine's asset/ModelCollision.h makes the body): by default the
// convex hull of the engine's hull points (asset/ModelImport.cpp takes them from the merged mesh), else what the model's import
// settings say (ImportSettings.h). No window, no GPU.
namespace mkrender::tool {

// Every vertex, or every (count / 1024)th of a large mesh, like the engine's import
std::vector<Vec3> collisionHullPoints(const MeshData& mesh);

// The hull's edges as pairs of points, without the diagonals of flat faces. Points that enclose no volume give the box around them, as
// the engine falls back to
std::vector<Vec3> hullEdges(const std::vector<Vec3>& points);

// The edges of a mesh's triangles, each once, as pairs of points; of a large mesh only every few triangles'
std::vector<Vec3> meshEdges(const MeshData& mesh);

struct CollisionModel {
    Vec3 boundsMin, boundsMax;
    const std::vector<Vec3>* hull = nullptr; // hullEdges of the hull points
    const std::vector<Vec3>* mesh = nullptr; // meshEdges; empty for a skinned model, which gets the hull
};

// Pairs of points: what an object of this scale collides with, scaled but not yet turned or placed. Empty for "none"
std::vector<Vec3> collisionLines(const ImportSettings& settings, const CollisionModel& model, Vec3 scale);

// The shape a choice of box, sphere or capsule fits to the bounds, as the engine does (also where a hand-placed shape starts)
ImportShape fittedShape(ShapeType type, Vec3 boundsMin, Vec3 boundsMax);

} // namespace mkrender::tool
