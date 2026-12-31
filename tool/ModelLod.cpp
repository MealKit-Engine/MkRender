#include "ModelLod.h"

#include "mkrender/Terrain.h" // kTerrainChunkCells

#include <algorithm>
#include <cmath>
#include <meshoptimizer.h>

namespace mkrender::tool {
namespace {

MeshData optimized(const MeshData& in) {
    const size_t indexCount = in.indices.size();
    std::vector<u32> remap(in.vertices.size());
    const size_t unique = meshopt_generateVertexRemap(remap.data(), in.indices.data(), indexCount, in.vertices.data(), in.vertices.size(), sizeof(Vertex));
    MeshData out;
    std::vector<Vertex> vertices(unique);
    out.indices.resize(indexCount);
    meshopt_remapVertexBuffer(vertices.data(), in.vertices.data(), in.vertices.size(), sizeof(Vertex), remap.data());
    meshopt_remapIndexBuffer(out.indices.data(), in.indices.data(), indexCount, remap.data());
    meshopt_optimizeVertexCache(out.indices.data(), out.indices.data(), indexCount, unique);
    meshopt_optimizeOverdraw(out.indices.data(), out.indices.data(), indexCount, &vertices[0].position.x, unique, sizeof(Vertex), 1.05f);
    out.vertices.resize(unique);
    out.vertices.resize(meshopt_optimizeVertexFetch(out.vertices.data(), out.indices.data(), indexCount, vertices.data(), unique, sizeof(Vertex)));
    return out;
}

bool simpler(const MeshData& source, f32 ratio, f32 maxError, MeshData& out) {
    const size_t target = static_cast<size_t>(static_cast<f32>(source.indices.size()) * ratio) / 3 * 3;
    std::vector<u32> indices(source.indices.size());
    f32 error = 0.0f;
    const size_t count = meshopt_simplify(indices.data(), source.indices.data(), source.indices.size(), &source.vertices[0].position.x,
                                          source.vertices.size(), sizeof(Vertex), target, maxError, 0, &error);
    if (count < 3 || count > source.indices.size() * 8 / 10) return false;
    indices.resize(count);
    meshopt_optimizeVertexCache(indices.data(), indices.data(), count, source.vertices.size());
    out.vertices.resize(source.vertices.size());
    out.vertices.resize(meshopt_optimizeVertexFetch(out.vertices.data(), indices.data(), count, source.vertices.data(), source.vertices.size(), sizeof(Vertex)));
    out.indices = std::move(indices);
    return true;
}

} // namespace

std::vector<MeshData> makeLods(const MeshData& mesh) {
    std::vector<MeshData> lods;
    if (mesh.vertices.empty() || mesh.indices.empty() || !mesh.skin.empty()) {
        lods.push_back(mesh);
        return lods;
    }
    lods.push_back(optimized(mesh));
    MeshData lod;
    if (simpler(lods[0], 0.5f, 0.02f, lod)) {
        lods.push_back(std::move(lod));
        MeshData last;
        if (simpler(lods[1], 0.4f, 0.05f, last)) lods.push_back(std::move(last));
    }
    return lods;
}

ModelFolder modelFolder(const std::string& path) {
    std::string p = path;
    std::replace(p.begin(), p.end(), '\\', '/');
    if (p.rfind("models/", 0) == 0) p.erase(0, 7);
    if (p.rfind("characters/", 0) == 0) return ModelFolder::Characters;
    if (p.rfind("environment/", 0) == 0) return ModelFolder::Environment;
    return ModelFolder::Props;
}

int pickLod(f32 radius, f32 distance, u32 levels, f32 cullSize) {
    const f32 size = radius / std::max(distance, 0.001f); // rough fraction of the screen covered
    if (size < cullSize) return -1;
    const int lod = size > 0.08f ? 0 : size > 0.03f ? 1 : 2;
    return std::min(lod, static_cast<int>(std::max(levels, 1u)) - 1);
}

u32 pickTerrainLod(Vec3 eye, Vec3 center, Vec3 size, u32 samples, u32 cx, u32 cz) {
    const f32 cells = static_cast<f32>(std::max(samples, 2u) - 1);
    const f32 cellX = size.x / cells, cellZ = size.z / cells, chunk = static_cast<f32>(kTerrainChunkCells);
    const Vec3 middle = center - size * 0.5f + Vec3{(static_cast<f32>(cx) + 0.5f) * cellX * chunk, size.y * 0.5f, (static_cast<f32>(cz) + 0.5f) * cellZ * chunk};
    const f32 widths = length(middle - eye) / std::max(std::max(cellX, cellZ) * chunk, 0.001f);
    return widths < 2.5f ? 0u : widths < 5.0f ? 1u : 2u;
}

bool scatterDrawn(Vec3 item, Vec3 eye, f32 drawDistance) {
    const Vec3 center{(std::floor(item.x / kScatterCell) + 0.5f) * kScatterCell, item.y, (std::floor(item.z / kScatterCell) + 0.5f) * kScatterCell};
    const f32 reach = drawDistance + kScatterCell * 0.75f;
    const Vec3 d = center - eye;
    return dot(d, d) <= reach * reach;
}

} // namespace mkrender::tool
