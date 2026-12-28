#pragma once

#include "mkrender/Math.h"
#include "mkrender/Mesh.h"

#include <vector>

// The triangles of a drawn model on the CPU, for clicking in the view: a ray hits what the renderer draws, not the box around it.
// A face seen from behind is passed through like it is drawn, unless its material shows both sides. No window, no GPU.
namespace mkrender::tool {

class PickMesh {
public:
    PickMesh() = default;
    // materials: what Vertex::material indexes (a loaded model before its upload)
    PickMesh(const MeshData& mesh, const std::vector<MaterialData>& materials);
    bool empty() const { return m_triangles.empty(); }

    // Nearest hit of origin + direction * t with t >= 0, in model space; -1 without one. t is the same for the ray before it was
    // brought into model space, whatever the object's scale. mirrored: the object's scale is negative on one or three axes, which turns
    // the faces around. normal: of the face that was hit, in model space, towards the ray's start
    f32 ray(Vec3 origin, Vec3 direction, bool mirrored = false, Vec3* normal = nullptr) const;
    // The same with the skin posed by a palette (Anim.h skinPalette)
    f32 raySkinned(Vec3 origin, Vec3 direction, const std::vector<BoneMatrix>& palette, bool mirrored = false) const;
    const std::vector<Vec3>& points() const { return m_points; } // the vertices, for snapping to them (a skinned model's: in the bind pose)

private:
    struct Triangle {
        u32 a = 0, b = 0, c = 0;
        bool bothSides = false;
    };
    struct Box {
        Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        void add(Vec3 p);
    };
    struct Node { // of a tree of boxes over m_triangles
        Box box;
        u32 first = 0, count = 0; // leaf: its triangles; count 0: the children are the next node and `first`
    };
    void split(u32 node, u32 first, u32 count, std::vector<Vec3>& centers);
    static bool hitsBox(const Box& box, Vec3 origin, Vec3 direction, f32 nearest);
    static bool hitTriangle(const Triangle& t, const std::vector<Vec3>& points, Vec3 origin, Vec3 direction, bool mirrored, f32& nearest);

    std::vector<Vec3> m_points;
    std::vector<Triangle> m_triangles;
    std::vector<Node> m_nodes;         // static models
    std::vector<SkinWeights> m_skin;   // skinned models: one per point
    std::vector<Box> m_jointBoxes;     // the points each joint moves, in the bind pose: posed, they hold the whole posed model
};

} // namespace mkrender::tool
