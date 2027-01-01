#pragma once

#include "mkrender/Occlusion.h"
#include "mkrender/Renderer.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace mkrender {

// Culling work buffers, reused between frames: visible[mesh] = that bucket's instances inside the frustum (in bucket order)
struct CullScratch {
    std::vector<std::vector<InstanceData>> visible;
    std::vector<u8> inside;   // per instance, all buckets back to back: a bit for each view it is inside (cullViews)
    std::vector<size_t> first; // first flag of each bucket (+ total at the end)
    std::vector<u8> skip;      // buckets another path culls (Renderer::cullOnGpu): left empty here. Shorter than the buckets = none
};

// Tests the instances of the first meshCount buckets against up to 8 frustums at once, on the host's workers (RendererDesc::parallelFor; serial without one):
// bit v of an instance's flag in out.inside = inside views[v]. Placing an instance's bounds costs more than testing them, and waking the workers more than
// either, so everything that culls the same list (the shadow cascades) asks in one go. gatherVisible then makes one view's lists
template <class BoundsOf>
void cullViews(const Renderer& renderer, const std::vector<std::vector<InstanceData>>& buckets, size_t meshCount, const Frustum* views, u32 viewCount,
               BoundsOf&& boundsOf, CullScratch& out, const OcclusionBuffer* occlusion = nullptr) {
    out.first.resize(meshCount + 1);
    size_t total = 0;
    for (size_t mesh = 0; mesh < meshCount; ++mesh) {
        out.first[mesh] = total;
        total += mesh < out.skip.size() && out.skip[mesh] ? 0 : buckets[mesh].size();
    }
    out.first[meshCount] = total;
    out.inside.resize(total);
    const f32 minRatio = renderer.probeFaceRatio(); // probe faces drop what covers less than about a texel (0 = off)
    const Vec3 eye = renderer.cameraPos();
    constexpr u32 kChunk = 2048; // const-ok: instances per job (about 20 µs; waking a worker for less costs more than it saves)
    renderer.parallelFor(static_cast<u32>(total), kChunk, [&](u32 begin, u32 end) {
        size_t mesh = static_cast<size_t>(std::upper_bound(out.first.begin(), out.first.end(), begin) - out.first.begin()) - 1;
        BoundingSphere b = boundsOf(mesh);
        constexpr u32 kBlock = 64; // const-ok: spheres side by side, so the compiler tests several with one instruction
        f32 x[kBlock], y[kBlock], z[kBlock], r[kBlock];
        u32 ok[kBlock];
        for (u32 at = begin; at < end; at += kBlock) {
            const u32 count = std::min(kBlock, end - at);
            u8* flags = &out.inside[at];
            for (u32 k = 0; k < count; ++k) {
                while (at + k >= out.first[mesh + 1]) b = boundsOf(++mesh);
                const InstanceData& inst = buckets[mesh][at + k - out.first[mesh]];
                const Vec3 s = inst.scale;
                const f32 scale = std::max({std::abs(s.x), std::abs(s.y), std::abs(s.z)});
                const Vec3 c = inst.position + rotate(inst.rotation, Vec3{b.center.x * s.x, b.center.y * s.y, b.center.z * s.z});
                x[k] = c.x, y[k] = c.y, z[k] = c.z;
                r[k] = b.radius * scale + b.margin;
                flags[k] = 0;
            }
            for (u32 v = 0; v < viewCount; ++v) {
                for (u32 k = 0; k < count; ++k) ok[k] = 1;
                for (u32 i = 0; i < views[v].count; ++i) { // Frustum::sphereVisible
                    const f32* p = views[v].planes[i];
                    const f32 nx = p[0], ny = p[1], nz = p[2], d = p[3];
                    for (u32 k = 0; k < count; ++k) ok[k] &= static_cast<u32>(!(nx * x[k] + ny * y[k] + nz * z[k] + d < -r[k]));
                }
                for (u32 k = 0; k < count; ++k) flags[k] = static_cast<u8>(flags[k] | ok[k] << v);
            }
            if (minRatio <= 0.0f && !occlusion) continue;
            for (u32 k = 0; k < count; ++k) {
                const Vec3 c{x[k], y[k], z[k]};
                if (flags[k] && ((minRatio > 0.0f && !(r[k] * r[k] > minRatio * minRatio * lengthSq(c - eye))) || (occlusion && !occlusion->sphereVisible(c, r[k]))))
                    flags[k] = 0;
            }
        }
    });
}

// out.visible = what cullViews found inside views[view]. Each bucket stays in order, so the result is the same as a serial loop's
inline void gatherVisible(const std::vector<std::vector<InstanceData>>& buckets, size_t meshCount, u32 view, CullScratch& out) {
    out.visible.resize(std::max(out.visible.size(), meshCount));
    for (size_t mesh = 0; mesh < meshCount; ++mesh) {
        std::vector<InstanceData>& visible = out.visible[mesh];
        visible.clear();
        const auto& bucket = buckets[mesh];
        const u8* flags = out.inside.data() + out.first[mesh];
        const size_t tested = out.first[mesh + 1] - out.first[mesh];
        for (size_t k = 0; k < tested; ++k)
            if (flags[k] >> view & 1u) visible.push_back(bucket[k]);
    }
}

// Frustum culling of the first meshCount buckets for one view
template <class BoundsOf>
void cullInstances(const Renderer& renderer, const std::vector<std::vector<InstanceData>>& buckets, size_t meshCount, const Frustum& frustum,
                   BoundsOf&& boundsOf, CullScratch& out, const OcclusionBuffer* occlusion = nullptr) {
    cullViews(renderer, buckets, meshCount, &frustum, 1, boundsOf, out, occlusion);
    gatherVisible(buckets, meshCount, 0, out);
}

// Gathers instances to draw in one frame per mesh. submit() issues one draw call per mesh.
// Call submit after renderer.beginFrame; instances outside that frame's frustum (by mesh bounding sphere) aren't uploaded to the GPU.
// Bucket memory is reused between frames.
class DrawList {
public:
    void clear() {
        for (auto& bucket : m_buckets) bucket.clear();
        m_skinned.clear();
        m_bones.clear();
        m_offsetCount = 0;
        m_particles.clear();
        m_looks.clear();
        m_lookShaders.clear();
        m_gpuParticles.clear();
        m_sprites.clear();
        m_decals.clear();
        m_distortions.clear();
        m_occluders.clear();
    }

    // Software occlusion culling (mkrender/Occlusion.h): a solid, opaque box that hides what is behind it from the camera. transform places the unit box
    // (-0.5..0.5), like an instance of a cube mesh. Draws nothing by itself and costs nothing when there is none
    void addOccluder(const InstanceData& transform) { m_occluders.push_back(transform); }

    // Particles: drawn all at once after opaque 3D
    void addParticles(const Particle* particles, size_t count) { m_particles.insert(m_particles.end(), particles, particles + count); }
    const std::vector<Particle>& particles() const { return m_particles; }
    // Particles with a look (ParticleLook), drawn in the order added, after the plain ones. shader: Renderer::createParticleShader, 0 = built in
    void addParticleLook(const ParticleLook& look, u32 shader = 0) {
        if (shader && m_lookShaders.empty()) m_lookShaders.resize(m_looks.size());
        m_looks.push_back(look);
        if (!m_lookShaders.empty() || shader) m_lookShaders.push_back(static_cast<u16>(shader));
    }
    const std::vector<ParticleLook>& particleLooks() const { return m_looks; }
    void addGpuParticles(const GpuParticlesDraw& draw) { m_gpuParticles.push_back(draw); } // after all others
    const std::vector<GpuParticlesDraw>& gpuParticles() const { return m_gpuParticles; }

    // Decals: projected onto opaque 3D after it, before sprites, in the order added (needs Renderer::setDecals)
    void addDecal(const Decal& decal) { m_decals.push_back(decal); }
    const std::vector<Decal>& decals() const { return m_decals; }

    // Distortions: bend the picture around a world position in post (see render::Distortion; at most kMaxDistortionsPerFrame, main view only)
    void addDistortion(const Distortion& distortion) { m_distortions.push_back(distortion); }
    const std::vector<Distortion>& distortions() const { return m_distortions; }

    // Sprites: drawn after opaque 3D, before particles, by layer then back to front
    void addSprite(const Sprite& sprite) { m_sprites.push_back(sprite); }
    const std::vector<Sprite>& sprites() const { return m_sprites; }

    // Skinned meshes (characters): the palette is copied (from the host's animation). Drawn one at a time, not batched per mesh
    // prevBones (optional, boneCount long): last frame's palette of the same character, for the velocity of TAA and motion blur (the character's own motion; with
    // setPreviousTransform on the instance the body's movement too). Null = camera motion only
    // offsets (optional): moves the mesh's first offsetCount vertices in the bind pose, before the skin (blend shapes, cloth); prevOffsets the same last frame.
    // A mesh without a skeleton that wants them is created with SkinWeights of joint 0 and added with no bones
    void addSkinned(MeshId mesh, const InstanceData& instance, const BoneMatrix* bones, u32 boneCount, const BoneMatrix* prevBones = nullptr,
                    const VertexOffset* offsets = nullptr, u32 offsetCount = 0, const VertexOffset* prevOffsets = nullptr) {
        if (mesh == kNoMesh) return;
        static constexpr BoneMatrix kIdentity{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
        if (!bones || boneCount == 0) bones = &kIdentity, boneCount = 1, prevBones = prevOffsets || (instance.flags & kInstancePrev) ? &kIdentity : nullptr;
        m_skinned.push_back({mesh, instance, static_cast<u32>(m_bones.size()), boneCount});
        m_bones.insert(m_bones.end(), bones, bones + boneCount);
        if (prevBones) {
            m_skinned.back().prevFirstBone = static_cast<u32>(m_bones.size());
            m_bones.insert(m_bones.end(), prevBones, prevBones + boneCount);
        }
        if (offsets && offsetCount) {
            if (m_offsetCount == m_offsets.size()) m_offsets.emplace_back();
            packVertexOffsets(offsets, offsetCount, prevOffsets, m_offsets[m_offsetCount]);
            m_skinned.back().offsets = m_offsetCount++;
        }
    }
    struct SkinnedItem {
        MeshId mesh;
        InstanceData instance;
        u32 firstBone, boneCount;
        u32 prevFirstBone = ~0u; // last frame's palette in m_bones (none = ~0u)
        u32 offsets = ~0u;       // vertex offsets (none = ~0u)
    };
    const std::vector<SkinnedItem>& skinned() const { return m_skinned; }
    const BoneMatrix* bones(const SkinnedItem& item) const { return m_bones.data() + item.firstBone; }
    const PackedOffsets* offsets(const SkinnedItem& item) const { return item.offsets != ~0u ? &m_offsets[item.offsets] : nullptr; }
    // Culling sphere for skinned meshes: the bind pose bounds enlarged by an animation margin
    static constexpr f32 kSkinnedBoundsScale = 1.5f;

    void add(MeshId mesh, const InstanceData& instance) {
        if (mesh == kNoMesh) return;
        if (mesh >= m_buckets.size()) m_buckets.resize(mesh + 1);
        m_buckets[mesh].push_back(instance);
    }

    void submit(Renderer& renderer) const {
        renderer.noteMainList(*this); // probe volume GI draws this list again from the probes
        renderer.drawShadows(*this); // shadow maps first (before binding the main view)
        if (renderer.beginReflection(*this)) { // planar reflection: the solid part again, mirrored
            drawSolid(renderer);
            renderer.endReflection();
        }
        const Frustum& frustum = renderer.frustum();
        const OcclusionBuffer* occlusion = buildOcclusion(renderer);
        cullOnGpu(renderer); // setGpuCulling: fills m_cull.skip with the buckets the GPU culls
        cullInstances(renderer, m_buckets, m_buckets.size(), frustum, [&](size_t mesh) { return renderer.meshBounds(static_cast<MeshId>(mesh)); }, m_cull, occlusion);
        const bool gpuUsed = !m_cull.skip.empty();
        // Front to back so early depth rejects hidden pixels (overdraw is the main pixel cost on integrated graphics):
        // buckets by their nearest visible instance, alpha clip buckets last (discard turns off early depth),
        // and instances inside small buckets by distance too (large ones like scatter grass stay in add order)
        const Vec3 eye = renderer.cameraPos();
        const bool probeFace = renderer.probeFaceRatio() > 0.0f;
        m_order.clear();
        m_seeThrough.clear();
        for (size_t mesh = 0; mesh < m_buckets.size(); ++mesh) {
            auto& visible = m_cull.visible[mesh];
            if (gpuUsed && mesh < m_cull.skip.size() && m_cull.skip[mesh]) {
                const bool clip = renderer.meshAlphaClip(static_cast<MeshId>(mesh));
                f32 nearest = lengthSq(m_buckets[mesh][0].position - eye);
                for (const InstanceData& inst : m_buckets[mesh]) nearest = std::min(nearest, lengthSq(inst.position - eye));
                m_order.push_back({clip ? 1u : 0u, nearest, static_cast<u32>(mesh)});
                continue;
            }
            renderer.addCulled(static_cast<u32>(m_buckets[mesh].size() - visible.size()));
            if (visible.empty()) continue;
            const auto dist2 = [&](const InstanceData& inst) { return lengthSq(inst.position - eye); };
            if (probeFace) { // no ordering for the probe faces (32 x 32 pixels, overdraw costs nothing)
                m_order.push_back({0u, 0.0f, static_cast<u32>(mesh)});
                continue;
            }
            if (visible.size() <= kSortedBucketMax)
                std::sort(visible.begin(), visible.end(), [&](const InstanceData& a, const InstanceData& b) {
                    return dist2(a) < dist2(b);
                });
            if (renderer.meshBlend(static_cast<MeshId>(mesh))) addSeeThrough(renderer, static_cast<MeshId>(mesh), visible);
            if (!renderer.meshSolid(static_cast<MeshId>(mesh))) continue;
            f32 nearest = dist2(visible[0]);
            for (const InstanceData& inst : visible) nearest = std::min(nearest, dist2(inst));
            m_order.push_back({renderer.meshAlphaClip(static_cast<MeshId>(mesh)) ? 1u : 0u, nearest, static_cast<u32>(mesh)});
        }
        std::sort(m_order.begin(), m_order.end(), [](const Order& a, const Order& b) {
            if (a.rank != b.rank) return a.rank < b.rank; // opaque, then alpha clip
            if (a.dist2 != b.dist2) return a.dist2 < b.dist2;
            return a.mesh < b.mesh;
        });
        for (const Order& o : m_order) {
            if (o.mesh < m_cull.skip.size() && m_cull.skip[o.mesh]) renderer.drawGpuCulled(static_cast<MeshId>(o.mesh));
            else drawBucket(renderer, o.mesh, probeFace ? MeshPart::All : MeshPart::Solid);
        }
        if (gpuUsed) renderer.finishGpuCulling();
        m_cull.skip.clear();
        if (probeFace) return; // the probe faces see the static scene: no skinned meshes, sprites, particles or screen space passes
        submitSkinned(renderer, frustum, occlusion);
        renderer.drawAmbientOcclusion(); // no-op while off
        renderer.drawContactShadows();   // likewise
        renderer.drawLightShafts();      // likewise
        renderer.drawVolumetricFog();    // likewise
        renderer.drawEdgeOutline();      // likewise
        if (!m_distortions.empty()) renderer.drawDistortions(m_distortions.data(), static_cast<u32>(m_distortions.size()));
        if (!m_decals.empty()) renderer.drawDecals(m_decals.data(), static_cast<u32>(m_decals.size()));
        // See-through parts last: they don't write depth, so characters drawn after them would show on top of water they are under
        drawSeeThrough(renderer);
        if (!m_sprites.empty()) submitSprites(renderer, frustum);
        if (!m_particles.empty()) renderer.drawParticles(m_particles.data(), static_cast<u32>(m_particles.size()));
        if (!m_looks.empty()) renderer.drawParticleLooks(m_looks.data(), m_lookShaders.empty() ? nullptr : m_lookShaders.data(), static_cast<u32>(m_looks.size()));
        if (!m_gpuParticles.empty()) renderer.drawGpuParticles(m_gpuParticles.data(), static_cast<u32>(m_gpuParticles.size()));
    }

    // Mesh index = bucket index (read by the shadow pass)
    const std::vector<std::vector<InstanceData>>& buckets() const { return m_buckets; }

private:
    // The solid parts of the buckets and the skinned meshes with their see-through parts (lashes, a veil), culled by the renderer's current frustum (the planar reflection's view)
    void drawSolid(Renderer& renderer) const {
        const Frustum& frustum = renderer.frustum();
        cullInstances(renderer, m_buckets, m_buckets.size(), frustum, [&](size_t mesh) { return renderer.meshBounds(static_cast<MeshId>(mesh)); }, m_cull);
        for (size_t mesh = 0; mesh < m_buckets.size(); ++mesh)
            if (!m_cull.visible[mesh].empty() && renderer.meshSolid(static_cast<MeshId>(mesh))) drawBucket(renderer, static_cast<u32>(mesh), MeshPart::Solid);
        m_seeThrough.clear();
        submitSkinned(renderer, frustum);
        drawSeeThrough(renderer);
    }
    // Hands the static buckets the renderer takes to its culling pass and marks them in m_cull.skip. Small buckets go front to back like
    // the CPU path's: the pass keeps their order
    void cullOnGpu(Renderer& renderer) const {
        m_cull.skip.assign(m_buckets.size(), 0);
        m_gpuMeshes.clear();
        m_gpuSorted.resize(std::max(m_gpuSorted.size(), m_buckets.size()));
        const Vec3 eye = renderer.cameraPos();
        for (size_t mesh = 0; mesh < m_buckets.size(); ++mesh) {
            const auto& bucket = m_buckets[mesh];
            if (bucket.empty() || !renderer.gpuCulls(static_cast<MeshId>(mesh))) continue;
            const InstanceData* instances = bucket.data();
            if (bucket.size() <= kSortedBucketMax && !renderer.gpuOcclusionCulling()) { // occlusion: the flags of last frame go by the order
                std::vector<InstanceData>& sorted = m_gpuSorted[mesh];
                sorted = bucket;
                std::sort(sorted.begin(), sorted.end(), [&](const InstanceData& a, const InstanceData& b) { return lengthSq(a.position - eye) < lengthSq(b.position - eye); });
                instances = sorted.data();
            }
            m_gpuMeshes.push_back({static_cast<MeshId>(mesh), instances, static_cast<u32>(bucket.size())});
            m_cull.skip[mesh] = 1;
        }
        if (m_gpuMeshes.empty() || !renderer.cullOnGpu(m_gpuMeshes.data(), static_cast<u32>(m_gpuMeshes.size()))) m_cull.skip.clear();
    }
    void submitSkinned(Renderer& renderer, const Frustum& frustum, const OcclusionBuffer* occlusion = nullptr) const {
        for (const SkinnedItem& item : m_skinned) {
            const BoundingSphere b = renderer.meshBounds(item.mesh);
            const InstanceData& inst = item.instance;
            const Vec3 s = inst.scale;
            const f32 scale = std::max({std::abs(s.x), std::abs(s.y), std::abs(s.z)});
            const Vec3 c = inst.position + rotate(inst.rotation, Vec3{b.center.x * s.x, b.center.y * s.y, b.center.z * s.z});
            const PackedOffsets* moved = offsets(item);
            const f32 radius = (b.radius * kSkinnedBoundsScale + (moved ? moved->reach : 0.0f)) * scale + b.margin;
            if (frustum.sphereVisible(c, radius) && (!occlusion || occlusion->sphereVisible(c, radius))) {
                if (renderer.meshSolid(item.mesh)) drawSkinnedItem(renderer, item, MeshPart::Solid);
                if (renderer.meshBlend(item.mesh)) m_seeThrough.push_back({item.mesh, 1, lengthSq(c - renderer.cameraPos()), c, 0.0f, &inst, &item});
            } else {
                renderer.addCulled(1);
            }
        }
    }
    void drawSkinnedItem(Renderer& renderer, const SkinnedItem& item, MeshPart part) const {
        renderer.drawSkinned(item.mesh, item.instance, bones(item), item.boneCount, item.prevFirstBone != ~0u ? m_bones.data() + item.prevFirstBone : nullptr, offsets(item), part);
    }
    // The visible instances of a static mesh with a see-through part, one by one (a large bucket as one, in the order it was added)
    void addSeeThrough(const Renderer& renderer, MeshId mesh, const std::vector<InstanceData>& visible) const {
        const BoundingSphere b = renderer.meshBounds(mesh);
        const Vec3 eye = renderer.cameraPos();
        const auto center = [&](const InstanceData& inst) {
            return inst.position + rotate(inst.rotation, Vec3{b.center.x * inst.scale.x, b.center.y * inst.scale.y, b.center.z * inst.scale.z});
        };
        if (visible.size() > kSortedBucketMax) {
            Vec3 nearest = center(visible[0]);
            for (const InstanceData& inst : visible)
                if (lengthSq(center(inst) - eye) < lengthSq(nearest - eye)) nearest = center(inst);
            m_seeThrough.push_back({mesh, static_cast<u32>(visible.size()), lengthSq(nearest - eye), nearest, 0.0f, visible.data()});
            return;
        }
        for (const InstanceData& inst : visible) {
            const Vec3 c = center(inst);
            m_seeThrough.push_back({mesh, 1, lengthSq(c - eye), c, b.radius * std::max({std::abs(inst.scale.x), std::abs(inst.scale.y), std::abs(inst.scale.z)}), &inst});
        }
    }
    // Far to near, characters and static meshes together. A water sheet is too large for that: what the line of sight reaches through it
    // comes before the water, everything else after
    void drawSeeThrough(Renderer& renderer) const {
        const Vec3 eye = renderer.cameraPos();
        m_sheets.clear();
        for (const SeeThrough& s : m_seeThrough)
            if (renderer.meshWater(s.mesh)) m_sheets.push_back(s);
        for (SeeThrough& s : m_seeThrough) {
            if (m_sheets.empty()) break;
            if (renderer.meshWater(s.mesh)) {
                s.group = 1;
                continue;
            }
            s.group = 2;
            for (const SeeThrough& water : m_sheets) {
                const f32 above = eye.y - water.center.y, below = water.center.y - s.center.y;
                if (above * below <= 0.0f) continue; // on the eye's side
                const Vec3 at = eye + (s.center - eye) * (above / (above + below));
                if (lengthSq(at - water.center) < water.radius * water.radius) s.group = 0;
            }
        }
        std::stable_sort(m_seeThrough.begin(), m_seeThrough.end(), [](const SeeThrough& a, const SeeThrough& b) { return a.group != b.group ? a.group < b.group : a.dist2 > b.dist2; });
        for (size_t i = 0; i < m_seeThrough.size();) {
            const SeeThrough& s = m_seeThrough[i++];
            if (s.skinned) {
                drawSkinnedItem(renderer, *s.skinned, MeshPart::SeeThrough);
                continue;
            }
            // Neighbors of the same mesh in one draw call, unless it takes several: their order would be lost
            m_run.assign(s.instances, s.instances + s.count);
            if (renderer.meshBlendDraws(s.mesh) == 1)
                for (; i < m_seeThrough.size() && m_seeThrough[i].mesh == s.mesh && !m_seeThrough[i].skinned; ++i)
                    m_run.insert(m_run.end(), m_seeThrough[i].instances, m_seeThrough[i].instances + m_seeThrough[i].count);
            renderer.drawInstances(s.mesh, m_run.data(), static_cast<u32>(m_run.size()), MeshPart::SeeThrough);
        }
    }
    // The occluders as the current view sees them, or null (none added, or a probe face)
    const OcclusionBuffer* buildOcclusion(const Renderer& renderer) const {
        if (m_occluders.empty() || renderer.probeFaceRatio() > 0.0f) return nullptr;
        m_occlusion.begin(renderer.viewProj());
        for (const InstanceData& box : m_occluders) {
            std::array<Vec3, 8> corners;
            for (int i = 0; i < 8; ++i)
                corners[static_cast<size_t>(i)] = box.position + rotate(box.rotation, Vec3{box.scale.x * (i & 1 ? 0.5f : -0.5f), box.scale.y * (i & 2 ? 0.5f : -0.5f),
                                                                                           box.scale.z * (i & 4 ? 0.5f : -0.5f)});
            m_occlusion.addBox(corners);
        }
        return m_occlusion.empty() ? nullptr : &m_occlusion;
    }
    void drawBucket(Renderer& renderer, u32 mesh, MeshPart part) const {
        const auto& visible = m_cull.visible[mesh];
        renderer.drawInstances(static_cast<MeshId>(mesh), visible.data(), static_cast<u32>(visible.size()), part);
    }
    // Visible sprites by layer, then farthest first along the view (stable: equal ones keep their add order)
    void submitSprites(Renderer& renderer, const Frustum& frustum) const {
        const Vec3 eye = renderer.cameraPos();
        const Vec3 forward = renderer.cameraForward();
        m_spriteOrder.clear();
        for (const Sprite& sp : m_sprites) {
            const f32 radius = std::sqrt(sp.width * sp.width + sp.height * sp.height) + std::max(sp.glow ? sp.glowSize : 0.0f, std::abs(sp.blurX) + std::abs(sp.blurY)); // covers any pivot
            if (!frustum.sphereVisible(sp.position, radius)) {
                renderer.addCulled(1);
                continue;
            }
            m_spriteOrder.push_back(sp);
        }
        std::stable_sort(m_spriteOrder.begin(), m_spriteOrder.end(), [&](const Sprite& a, const Sprite& b) {
            if (a.layer != b.layer) return a.layer < b.layer;
            return dot(a.position - eye, forward) > dot(b.position - eye, forward);
        });
        renderer.drawSprites(m_spriteOrder.data(), static_cast<u32>(m_spriteOrder.size()));
    }

    std::vector<Sprite> m_sprites;
    std::vector<Decal> m_decals;
    std::vector<Distortion> m_distortions;
    mutable std::vector<Sprite> m_spriteOrder; // submit's visible sprites in draw order (reused between frames)
    std::vector<std::vector<InstanceData>> m_buckets;
    std::vector<SkinnedItem> m_skinned;
    std::vector<BoneMatrix> m_bones;
    std::vector<PackedOffsets> m_offsets; // the first m_offsetCount are this frame's (their memory is reused)
    u32 m_offsetCount = 0;
    std::vector<Particle> m_particles;
    std::vector<ParticleLook> m_looks;
    std::vector<GpuParticlesDraw> m_gpuParticles;
    std::vector<u16> m_lookShaders; // empty: all built in
    std::vector<InstanceData> m_occluders;
    mutable OcclusionBuffer m_occlusion;
    mutable CullScratch m_cull; // submit's culling buffers (reused between frames)
    mutable std::vector<GpuCullMesh> m_gpuMeshes;              // submit's buckets for the GPU culling pass
    mutable std::vector<std::vector<InstanceData>> m_gpuSorted; // and the sorted copies of the small ones
    struct SeeThrough { // one to draw after everything solid
        MeshId mesh;
        u32 count;
        f32 dist2; // of the center
        Vec3 center;
        f32 radius;
        const InstanceData* instances;        // in m_cull, or the skinned item's
        const SkinnedItem* skinned = nullptr;
        u32 group = 0; // drawSeeThrough
    };
    mutable std::vector<SeeThrough> m_seeThrough, m_sheets; // submit's (reused between frames)
    mutable std::vector<InstanceData> m_run;
    struct Order {
        u32 rank;  // 0 opaque, 1 alpha clip
        f32 dist2; // nearest visible instance
        u32 mesh;
    };
    mutable std::vector<Order> m_order; // submit's bucket draw order (reused between frames)
    static constexpr size_t kSortedBucketMax = 256; // const-ok: buckets up to this many visible instances are sorted inside too
};

} // namespace mkrender
