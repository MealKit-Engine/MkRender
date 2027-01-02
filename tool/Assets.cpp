#include "Assets.h"

#include "Strings.h"
#include "SceneFile.h"
#include "CollisionShape.h"

#include "Model.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <iterator>
#include <system_error>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace mkrender::tool {
namespace {

std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }
std::string utf8Of(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

long long writeTime(const std::string& path) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(pathOf(path), ec);
    return ec ? -1 : static_cast<long long>(t.time_since_epoch().count());
}

bool readBytes(const std::string& path, std::string& out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(pathOf(path), ec)) return false; // A file field can hold a folder while its name is typed: reading one throws
    std::ifstream in(pathOf(path), std::ios::binary);
    if (!in) return false;
    out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

bool writeBytes(const std::string& path, const std::string& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(pathOf(path).parent_path(), ec);
    const std::string temp = path + ".tmp";
    {
        std::ofstream out(pathOf(temp), std::ios::binary | std::ios::trunc);
        if (!out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return false;
    }
    std::filesystem::rename(pathOf(temp), pathOf(path), ec); // replaces the old file
    return !ec;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

void Assets::init(Renderer& renderer) {
    m_renderer = &renderer;
    m_box = renderer.createMesh(makeBox({0.5f, 0.5f, 0.5f}, 0));
}

void Assets::setAssetsDir(const std::string& dir) {
    if (dir == m_assetsDir) return;
    m_assetsDir = dir;
    m_clipsTime = -2; // another project: reread its clips
    m_models.clear();
    m_variants.clear();
    m_instances.clear();
    m_terrains.clear();
    m_environments.clear();
    m_luts.clear();
    m_probes.clear();
    m_previews.clear();
    m_scanned = false;
}

std::string Assets::cacheDir() const {
    if (m_assetsDir.empty()) return {};
    return utf8Of(pathOf(m_assetsDir).parent_path() / "build" / "cache");
}

const GpuEntry& Assets::environment(const std::string& hdri) {
    TimedEntry& t = m_environments[hdri];
    const std::string file = resolve(hdri);
    const long long time = writeTime(file);
    if (time == t.time && (t.entry.id || !t.entry.error.empty())) return t.entry;
    t.time = time;
    t.entry = {};
    std::string bytes;
    if (!readBytes(file, bytes)) {
        t.entry.error = "cannot open " + hdri;
        return t.entry;
    }
    EnvironmentMap map;
    const std::string cache = cacheDir().empty() ? std::string() : cacheDir() + "/environments/" + environmentCacheName(bytes);
    std::string cached;
    if (cache.empty() || !readBytes(cache, cached) || !readEnvironmentFile(cached, map)) {
        int w = 0, h = 0, comp = 0;
        f32* rgb = stbi_loadf_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()), &w, &h, &comp, 3);
        if (!rgb) {
            t.entry.error = std::string("HDR image: ") + stbi_failure_reason();
            return t.entry;
        }
        bakeEnvironment(rgb, static_cast<u32>(w), static_cast<u32>(h), map);
        stbi_image_free(rgb);
        if (!cache.empty() && !writeBytes(cache, environmentFileBytes(map))) t.entry.error = "baked, but cannot write " + cache;
    }
    EnvironmentData data;
    std::memcpy(data.sh, map.sh, sizeof(data.sh));
    data.skySize = map.skySize;
    data.sky = map.sky.data();
    data.reflectSize = map.reflectSize;
    data.reflectMips = map.reflectMips;
    data.reflect = map.reflect.data();
    t.entry.id = m_renderer->createEnvironment(data);
    return t.entry;
}

const GpuEntry& Assets::lut(const std::string& cube) {
    TimedEntry& t = m_luts[cube];
    const std::string file = resolve(cube);
    const long long time = writeTime(file);
    if (time == t.time && (t.entry.id || !t.entry.error.empty())) return t.entry;
    t.time = time;
    t.entry = {};
    std::string text;
    std::vector<f32> cells;
    if (!readBytes(file, text)) t.entry.error = "cannot open " + cube;
    else if (parseCubeLut(text, kLutSize, cells, t.entry.error)) t.entry.id = m_renderer->createLut(cells.data());
    return t.entry;
}

const GpuEntry& Assets::probe(const std::string& path) {
    TimedEntry& t = m_probes[path];
    const std::string file = resolve(path);
    const long long time = writeTime(file);
    if (time == t.time && (t.entry.id || !t.entry.error.empty())) return t.entry;
    t.time = time;
    t.entry = {};
    std::string bytes;
    ProbeMap map;
    if (!readBytes(file, bytes)) t.entry.error = "not baked yet (" + path + ")";
    else if (readProbeFile(bytes, map, t.entry.error)) t.entry.id = m_renderer->createProbe(map.size, map.mips, map.reflect.data());
    return t.entry;
}

u32 Assets::previewTexture(const std::string& path, u8 usage) {
    TimedEntry& t = m_previews[std::to_string(usage) + path];
    const std::string file = resolve(path);
    const long long time = writeTime(file);
    if (time == t.time) return t.entry.error.empty() && t.entry.id ? t.entry.id - 1 : ~0u;
    t.time = time;
    t.entry = {};
    TextureImage image;
    int w = 0, h = 0, comp = 0;
    stbi_uc* pixels = readBytes(file, image.encoded)
                          ? stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(image.encoded.data()), static_cast<int>(image.encoded.size()), &w, &h, &comp, 4)
                          : nullptr;
    if (!pixels) {
        t.entry.error = "cannot read";
        return ~0u;
    }
    image.width = static_cast<u32>(w);
    image.height = static_cast<u32>(h);
    image.usage = usage;
    image.srgb = usage == 0; // color
    image.rgba.assign(pixels, pixels + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    stbi_image_free(pixels);
    t.entry.id = uploadTexture(image) + 1;
    return t.entry.id - 1;
}

u32 Assets::uploadTexture(const TextureImage& image) {
    mkrhi::TextureInit init;
    if (m_compress && !image.encoded.empty()) {
        const TextureUsage usage = static_cast<TextureUsage>(image.usage);
        const std::string cache = cacheDir().empty() ? std::string()
                                                     : cacheDir() + "/textures/" + textureCacheName(image.encoded.data(), image.encoded.size(), usage);
        std::string bytes;
        CompressedTexture c;
        bool ok = !cache.empty() && readBytes(cache, bytes) && readTextureFile(bytes, c);
        if (!ok && compressTexture(image.rgba.data(), image.width, image.height, usage, c)) {
            ok = true;
            if (!cache.empty()) writeBytes(cache, textureFileBytes(c));
        }
        if (ok) {
            // The largest levels are left out; a block-compressed top level stays a multiple of 4
            while (image.maxSize && std::max(c.width, c.height) > image.maxSize && c.mipLevels > 1) {
                const u32 width = std::max(c.width / 2, 1u), height = std::max(c.height / 2, 1u);
                const size_t top = static_cast<size_t>((c.width + 3) / 4) * ((c.height + 3) / 4) * 16;
                if (width % 4 || height % 4 || top > c.data.size()) break;
                c.data.erase(c.data.begin(), c.data.begin() + static_cast<std::ptrdiff_t>(top));
                c.width = width;
                c.height = height;
                --c.mipLevels;
            }
            init.width = c.width;
            init.height = c.height;
            init.mipLevels = c.mipLevels;
            init.format = c.format;
            init.data = c.data.data();
            return m_renderer->createTexture(init);
        }
    }
    const std::vector<u8> mips = buildMips(image, init.mipLevels);
    u32 width = image.width, height = image.height;
    size_t skip = 0;
    while (image.maxSize && std::max(width, height) > image.maxSize && init.mipLevels > 1) {
        skip += static_cast<size_t>(width) * height * 4;
        width = std::max(width / 2, 1u);
        height = std::max(height / 2, 1u);
        --init.mipLevels;
    }
    init.width = width;
    init.height = height;
    init.format = image.srgb ? mkrhi::Format::Rgba8Srgb : mkrhi::Format::Rgba8Unorm;
    init.data = mips.data() + skip;
    return m_renderer->createTexture(init);
}

std::string Assets::resolve(const std::string& path) const {
    const std::filesystem::path p = pathOf(path);
    if (p.is_absolute() || m_assetsDir.empty()) return path;
    return utf8Of((pathOf(m_assetsDir) / p).lexically_normal());
}

std::string Assets::relative(const std::string& absolute) const {
    if (m_assetsDir.empty()) return absolute;
    std::error_code ec;
    const std::filesystem::path rel = std::filesystem::relative(pathOf(absolute), pathOf(m_assetsDir), ec);
    const std::string text = utf8Of(rel.generic_u8string());
    if (ec || text.empty() || text.rfind("..", 0) == 0) return absolute;
    return text;
}

const ModelEntry& Assets::model(const std::string& path) {
    ModelEntry& entry = loaded(path);
    bool again = false; // a file that couldn't be read before, or its outline is smoothed since: other meshes, in the same entry
    for (ModelEntry::MaterialLine& line : entry.materialLines) {
        const Instance& in = instance(line.file);
        u32& id = entry.materialIds[line.material];
        if (!in.made || (id == in.material && (line.smoothHull || !in.smoothHull))) continue;
        id = in.material;
        line.smoothHull = in.smoothHull;
        again = true;
    }
    ModelData data;
    std::string error;
    if (!again || !loadGltf(resolve(path), data, error)) return entry;
    for (MeshData* mesh : {&data.mesh, &data.pieces})
        for (Vertex& v : mesh->vertices) v.material = static_cast<u16>(v.material < entry.materialIds.size() ? entry.materialIds[v.material] : 0);
    uploadMeshes(data, entry);
    return entry;
}

ModelEntry& Assets::loaded(const std::string& path) {
    auto it = m_models.find(path);
    if (it != m_models.end()) return it->second;
    ModelEntry& entry = m_models[path];
    ModelData data;
    if (!loadGltf(resolve(path), data, entry.error)) return entry;
    Renderer& r = *m_renderer;
    std::vector<u32> textures;
    for (const TextureImage& image : data.images) textures.push_back(uploadTexture(image));
    const auto tex = [&](u32 i) { return i < textures.size() ? textures[i] : kNoTexture; };
    std::vector<u32> materials;
    for (MaterialData d : data.materials) {
        entry.baseTextures.push_back(tex(d.baseColorTexture));
        entry.roughness.push_back(d.roughness);
        d.baseColorTexture = tex(d.baseColorTexture);
        d.normalTexture = tex(d.normalTexture);
        d.metallicRoughnessTexture = tex(d.metallicRoughnessTexture);
        d.emissiveTexture = tex(d.emissiveTexture);
        d.occlusionTexture = tex(d.occlusionTexture);
        for (const MaterialPicture& p : kMaterialPictures) d.*p.texture = tex(d.*p.texture);
        materials.push_back(r.createMaterial(d));
        entry.materialData.push_back(d);
    }
    entry.materialNames = data.gltfNames;
    const ImportSettings settings = readImport(resolve(path));
    std::vector<std::string> unnamed;
    entry.materialIds = materials;
    for (const auto& [name, file] : settings.materials) { // their base is mostly this very model, whose materials are known by now
        const auto found = std::find(entry.materialNames.begin(), entry.materialNames.end(), name);
        if (found == entry.materialNames.end()) {
            unnamed.push_back(trf("it has no material named %s (%s)", name.c_str(), file.c_str()));
            continue;
        }
        const size_t index = static_cast<size_t>(found - entry.materialNames.begin());
        std::erase_if(entry.materialLines, [&](const ModelEntry::MaterialLine& l) { return l.material == index; }); // the last line counts
        const Instance& in = instance(file);
        if (in.made) entry.materialIds[index] = in.material;
        entry.materialLines.push_back({index, file, in.made && in.smoothHull});
    }
    materials = entry.materialIds;
    entry.pick = PickMesh(data.mesh, data.materials);
    entry.hull = hullEdges(collisionHullPoints(data.mesh));
    if (data.skeleton.joints.empty()) entry.triangleEdges = meshEdges(data.mesh);
    for (MeshData* mesh : {&data.mesh, &data.pieces})
        for (Vertex& v : mesh->vertices) v.material = static_cast<u16>(v.material < materials.size() ? materials[v.material] : 0);
    uploadMeshes(data, entry);
    entry.folder = modelFolder(path);
    entry.boundsMin = data.boundsMin;
    entry.boundsMax = data.boundsMax;
    entry.ok = true;
    entry.warnings = data.warnings;
    entry.warnings.insert(entry.warnings.end(), unnamed.begin(), unnamed.end());
    entry.triangles = static_cast<u32>(data.mesh.indices.size() / 3);
    entry.materials = static_cast<u32>(data.materials.size());
    entry.textures = static_cast<u32>(data.images.size());
    for (const TextureImage& image : data.images) entry.textureSize = std::max({entry.textureSize, image.width, image.height});
    entry.bones = static_cast<u32>(data.skeleton.joints.size());
    entry.skeleton = std::move(data.skeleton);
    entry.clips = std::move(data.clips);
    entry.ownWarnings = entry.warnings.size();
    for (const std::string& file : settings.animations) {
        AnimationFile clips;
        ModelEntry::ClipFile from;
        from.file = file;
        std::string error;
        std::vector<std::string> problems;
        if (!entry.skinned()) problems.push_back(tr("for models with a skeleton (ignored)"));
        else if (loadAnimations(resolve(file), clips, error)) {
            from.human = clips.skeleton.human;
            from.pairs = pairBones(clips.skeleton, entry.skeleton);
            for (const Skeleton::Joint& j : clips.skeleton.joints) from.joints.push_back(j.name);
            from.same = from.pairs.empty() || sameRig(clips.skeleton, entry.skeleton, from.pairs, settings.scale / clips.scale);
            for (const AnimationClip& c : clips.clips)
                if (findClip(entry.clips, c.name)) from.taken += (from.taken.empty() ? "" : ", ") + c.name;
            from.clips = shareClips(clips, entry.skeleton, settings.scale, entry.clips, problems, data.turned, &from.bones);
        }
        else problems.push_back(error);
        for (const std::string& p : problems) entry.warnings.push_back(file + ": " + p);
        from.problems = std::move(problems);
        entry.clipFiles.push_back(std::move(from));
    }
    return entry;
}

void Assets::uploadMeshes(ModelData& data, ModelEntry& entry) {
    Renderer& r = *m_renderer;
    entry.lods.clear();
    entry.movedVertices = 0;
    entry.movable = entry.pieces = kNoMesh;
    if (data.lods)
        for (const MeshData& lod : makeLods(data.mesh)) entry.lods.push_back(r.createMesh(lod));
    else entry.lods.push_back(r.createMesh(data.mesh));
    entry.mesh = entry.lods.front();
    for (const ShapeKey& key : data.shapeKeys)
        for (const ShapeKey::Move& move : key.moves) entry.movedVertices = std::max(entry.movedVertices, move.vertex + 1);
    if (entry.movedVertices > 0) {
        entry.movable = entry.mesh;
        if (data.mesh.skin.empty()) {
            data.mesh.skin.resize(data.mesh.vertices.size());
            entry.movable = r.createMesh(data.mesh);
        }
        entry.shapeKeys = std::move(data.shapeKeys);
    }
    if (data.pieceCount > 0) {
        data.pieces.skin.resize(data.pieces.vertices.size());
        entry.pieces = r.createMesh(data.pieces);
        entry.pieceCenters = std::move(data.pieceCenters);
        entry.pieceCount = data.pieceCount;
    }
}

bool Assets::baseMaterial(const std::string& base, MaterialData& out) {
    std::string name;
    const std::string file = materialFile(base, &name);
    if (file.empty()) return false;
    const ModelEntry& source = loaded(file); // also while it is being read: one of its own material lines asks
    const auto found = std::find(source.materialNames.begin(), source.materialNames.end(), name);
    if (found == source.materialNames.end()) return false;
    out = source.materialData[static_cast<size_t>(found - source.materialNames.begin())];
    return true;
}

Assets::Instance& Assets::instance(const std::string& path) {
    Instance& in = m_instances[path];
    const auto now = std::chrono::steady_clock::now();
    if (!in.preview && (!in.read || now - in.checked >= std::chrono::milliseconds(500))) {
        in.checked = now;
        std::error_code ec;
        const std::string file = resolve(path);
        const bool exists = std::filesystem::is_regular_file(pathOf(file), ec);
        const long long time = exists ? writeTime(file) : -1;
        if (!in.read || time != in.time) {
            in.read = true;
            in.time = time;
            std::string text, error = trf("there is no file %s", path.c_str());
            MaterialInstance values;
            if (exists && readBytes(file, text) && parseMaterialInstance(text, values, error)) {
                in.values = values;
                in.fileError.clear();
                in.stale = true;
            } else {
                in.fileError = exists ? path + ": " + error : error; // a material made before stays as it was
            }
        }
    }
    if (!in.stale) return in;
    in.stale = false;
    MaterialData data;
    if (!baseMaterial(in.values.base, data)) {
        in.baseError = path + ": there is no base material " + in.values.base;
        return in;
    }
    in.baseError.clear();
    applyMaterialInstance(in.values, data);
    in.pictureError.clear();
    for (const MaterialPicture& p : kMaterialPictures) {
        const auto& own = in.values.*p.path;
        if (!own) continue;
        u32& texture = data.*p.texture;
        texture = own->empty() ? kNoTexture : previewTexture(*own, static_cast<u8>(p.color ? TextureUsage::Color : TextureUsage::Linear));
        if (!own->empty() && texture == kNoTexture) in.pictureError = path + ": cannot read the picture " + *own;
    }
    in.smoothHull = (data.features & kMaterialOutline) && data.outlineSmoothNormals;
    if (in.made) {
        m_renderer->updateMaterial(in.material, data);
    } else {
        in.material = m_renderer->createMaterial(data);
        in.made = true;
        std::erase_if(m_variants, [&](const auto& v) { return v.first.second == path && !v.second.ok; });
    }
    return in;
}

void Assets::staleInstances() {
    for (auto& [path, in] : m_instances) in.stale = !in.values.base.empty();
}

u32 Assets::instanceMaterial(const std::string& path) {
    const Instance& in = instance(path);
    return in.made ? in.material : 0;
}

std::string Assets::instanceBase(const std::string& path) { return instance(path).values.base; }

void Assets::previewMaterial(const std::string& path, const MaterialInstance& values) {
    Instance& in = m_instances[path];
    in.values = values;
    in.fileError.clear();
    in.read = in.preview = in.stale = true;
    instance(path);
}

void Assets::endPreview(const std::string& path) {
    const auto it = m_instances.find(path);
    if (it == m_instances.end()) return;
    it->second.preview = it->second.read = false;
    instance(path);
}

const ModelEntry& Assets::model(const std::string& path, const std::string& material) {
    const ModelEntry& base = model(path);
    if (material.empty() || !base.ok) return base;
    u32 id = 0;
    const bool instanced = isMaterialInstance(material);
    bool smoothHull = false;
    if (instanced) {
        const Instance& in = instance(material);
        if (!in.made) return base;
        id = in.material;
        smoothHull = in.smoothHull;
    }
    const auto [it, added] = m_variants.try_emplace({path, material});
    ModelEntry& entry = it->second;
    const bool again = entry.ok && smoothHull && !entry.smoothHull; // the outline was turned on or smoothed since: other meshes, in the same entry
    if (!added && !again) return entry.ok ? entry : base;
    if (!instanced) {
        std::string name;
        const std::string file = materialFile(material, &name);
        if (file.empty()) {
            entry.error = trf("material %s: not <model file>.glb#<material name> or a .material file", material.c_str());
            return base;
        }
        const ModelEntry& source = model(file);
        const auto found = std::find(source.materialNames.begin(), source.materialNames.end(), name);
        if (!source.ok || found == source.materialNames.end()) {
            entry.error = source.ok ? trf("%s has no material named %s", file.c_str(), name.c_str()) : file + ": " + source.error;
            return base;
        }
        id = source.materialIds[static_cast<size_t>(found - source.materialNames.begin())];
    }
    ModelData data; // the meshes aren't kept after upload: read again
    std::string error;
    if (!loadGltf(resolve(path), data, error)) {
        entry.error = path + ": " + error;
        return base;
    }
    entry = base;
    entry.smoothHull = smoothHull;
    for (MeshData* mesh : {&data.mesh, &data.pieces})
        for (Vertex& v : mesh->vertices) v.material = static_cast<u16>(id);
    uploadMeshes(data, entry);
    return entry;
}

std::string Assets::materialLineError(const std::string& path) {
    for (const ModelEntry::MaterialLine& line : model(path).materialLines) {
        const Instance& in = instance(line.file);
        for (const std::string* error : {&in.fileError, &in.baseError, &in.pictureError})
            if (!error->empty()) return *error;
    }
    return {};
}

std::string Assets::materialError(const std::string& path, const std::string& material) {
    if (material.empty()) return {};
    model(path, material);
    if (isMaterialInstance(material)) {
        const Instance& in = instance(material);
        if (!in.fileError.empty()) return in.fileError;
        if (!in.baseError.empty()) return in.baseError;
        if (!in.pictureError.empty()) return in.pictureError;
    }
    const auto it = m_variants.find({path, material});
    return it == m_variants.end() ? std::string() : it->second.error;
}

void Assets::reload(const std::string& path) {
    m_renderer->waitIdle();
    m_models.erase(path);
    m_variants.clear(); // it may be a model drawn with another material, or hold one
    staleInstances();
}

void Assets::reloadModels() {
    m_renderer->waitIdle();
    m_models.clear();
    m_variants.clear();
    staleInstances();
}

void Assets::reloadAll() {
    m_renderer->waitIdle();
    m_models.clear();
    m_variants.clear();
    staleInstances();
    for (auto& [path, in] : m_instances) in.read = in.preview; // renamed or changed files are read again
    m_terrains.clear();
    m_images.clear();
    m_decalPictures.clear();
    m_sprites.clear();
    m_environments.clear();
    m_luts.clear();
    m_probes.clear();
    m_scatters.clear();
}

int SpriteClipRow::cellAt(double seconds) const {
    const long long count = std::max(frames, 1);
    long long frame = 0;
    if (seconds > 0.0 && fps > 0.0f) {
        const long long step = static_cast<long long>(std::floor(seconds * static_cast<double>(fps)));
        frame = loop ? step % count : std::min(step, count - 1);
    }
    return std::max(firstCell, 0) + static_cast<int>(frame);
}

const std::vector<SpriteClipRow>& Assets::spriteClips() {
    const auto now = std::chrono::steady_clock::now();
    if (m_clipsTime != -2 && now - m_clipsChecked < std::chrono::seconds(1)) return m_clips;
    m_clipsChecked = now;
    const std::string path = m_assetsDir.empty() ? std::string() : resolve("tables/sprite_clips.table");
    std::error_code ec;
    const bool exists = !path.empty() && std::filesystem::is_regular_file(pathOf(path), ec);
    const long long time = exists ? writeTime(path) : -1; // the file clock can be negative: -1 only marks a missing table
    if (time == m_clipsTime) return m_clips;
    m_clipsTime = time;
    m_clips.clear();
    std::string text;
    if (!exists || !readBytes(path, text)) return m_clips;
    // Text table: "row <name>" starts a clip, then "<key> <value>" lines; '#' lines and "@format" are skipped
    const auto number = [](const std::string& v, auto fallback) {
        try {
            return static_cast<decltype(fallback)>(std::stod(v));
        } catch (...) {
            return fallback;
        }
    };
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos || line[start] == '#' || line[start] == '@') continue;
        line = line.substr(start);
        const size_t space = line.find_first_of(" \t");
        const std::string key = line.substr(0, space);
        const std::string value = space == std::string::npos ? std::string() : line.substr(line.find_first_not_of(" \t", space) == std::string::npos ? line.size() : line.find_first_not_of(" \t", space));
        if (key == "row") {
            m_clips.push_back({});
            m_clips.back().name = value;
        } else if (!m_clips.empty()) {
            SpriteClipRow& c = m_clips.back();
            if (key == "image") c.image = value;
            else if (key == "columns") c.columns = std::max(number(value, 1), 1);
            else if (key == "rows") c.rows = std::max(number(value, 1), 1);
            else if (key == "firstCell") c.firstCell = number(value, 0);
            else if (key == "frames") c.frames = std::max(number(value, 1), 1);
            else if (key == "fps") c.fps = number(value, 8.0f);
            else if (key == "loop") c.loop = value != "false" && value != "0" && value != "off";
        }
    }
    return m_clips;
}

const SpriteClipRow* Assets::spriteClip(const std::string& name) {
    if (name.empty()) return nullptr;
    for (const SpriteClipRow& c : spriteClips())
        if (c.name == name) return &c;
    return nullptr;
}

Assets::ImageEntry& Assets::image(const std::string& path) {
    ImageEntry& img = m_images[path];
    if (!img.width && img.error.empty()) {
        std::error_code ec;
        std::ifstream in;
        if (std::filesystem::is_regular_file(pathOf(resolve(path)), ec)) in.open(pathOf(resolve(path)), std::ios::binary);
        else in.setstate(std::ios::failbit);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        int w = 0, h = 0, comp = 0;
        stbi_uc* pixels = bytes.empty() ? nullptr
                                        : stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
        if (!pixels) {
            img.error = in ? std::string("image: ") + stbi_failure_reason() : "cannot open " + path;
        } else {
            TextureImage t;
            t.width = static_cast<u32>(w);
            t.height = static_cast<u32>(h);
            t.rgba.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
            stbi_image_free(pixels);
            mkrhi::TextureInit init;
            const std::vector<u8> mips = buildMips(t, init.mipLevels);
            init.width = t.width;
            init.height = t.height;
            init.format = mkrhi::Format::Rgba8Srgb;
            init.data = mips.data();
            MaterialData m;
            m.baseColorTexture = img.texture = m_renderer->createTexture(init);
            m.alphaCutoff = 0.5f;
            img.material = m_renderer->createMaterial(m);
            img.width = t.width;
            img.height = t.height;
        }
    }
    return img;
}

u32 Assets::picture(const std::string& path) { return image(path).texture; }

u32 Assets::decalPicture(const std::string& path) {
    const auto [it, added] = m_decalPictures.try_emplace(path, 0u);
    if (!added) return it->second;
    std::string bytes;
    if (!readBytes(resolve(path), bytes)) return 0;
    int w = 0, h = 0, comp = 0;
    stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!pixels) return 0;
    TextureImage t;
    t.width = static_cast<u32>(w);
    t.height = static_cast<u32>(h);
    t.rgba.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
    stbi_image_free(pixels);
    for (size_t i = 0; i < t.rgba.size(); i += 4) { // linear light times alpha, back to sRGB: with a 2.2 curve that is c * a^(1 / 2.2)
        const f32 k = std::pow(static_cast<f32>(t.rgba[i + 3]) / 255.0f, 1.0f / 2.2f);
        for (size_t c = 0; c < 3; ++c) t.rgba[i + c] = static_cast<u8>(static_cast<f32>(t.rgba[i + c]) * k + 0.5f);
    }
    mkrhi::TextureInit init;
    const std::vector<u8> mips = buildMips(t, init.mipLevels);
    init.width = t.width;
    init.height = t.height;
    init.format = mkrhi::Format::Rgba8Srgb;
    init.data = mips.data();
    return it->second = m_renderer->createTexture(init);
}

const SpriteEntry& Assets::sprite(const std::string& image, int columns, int rows, int cell, f32 pivotX, f32 pivotY, bool flipX, bool flipY) {
    columns = std::max(columns, 1);
    rows = std::max(rows, 1);
    cell = std::clamp(cell, 0, columns * rows - 1);
    char key[96];
    std::snprintf(key, sizeof(key), "|%d|%d|%d|%g|%g|%d%d", columns, rows, cell, pivotX, pivotY, flipX ? 1 : 0, flipY ? 1 : 0);
    auto found = m_sprites.find(image + key);
    if (found != m_sprites.end()) return found->second;
    SpriteEntry& s = m_sprites[image + key];
    const ImageEntry& img = this->image(image);
    if (!img.error.empty()) {
        s.error = img.error;
        return s;
    }
    s.cellWidth = img.width / static_cast<u32>(columns);
    s.cellHeight = img.height / static_cast<u32>(rows);
    const int col = cell % columns, row = cell / columns;
    f32 u0 = static_cast<f32>(col) / columns, u1 = static_cast<f32>(col + 1) / columns;
    f32 v0 = static_cast<f32>(row) / rows, v1 = static_cast<f32>(row + 1) / rows; // v0 = top
    if (flipX) std::swap(u0, u1);
    if (flipY) std::swap(v0, v1);
    const f32 x0 = -pivotX, x1 = 1.0f - pivotX, y0 = -pivotY, y1 = 1.0f - pivotY;
    MeshData mesh;
    const auto vertex = [&](f32 x, f32 y, f32 u, f32 v) {
        Vertex vx;
        vx.position = {x, y, 0.0f};
        vx.normal = {0.0f, 0.0f, -1.0f};
        vx.uv = packHalf2(u, v);
        vx.material = static_cast<u16>(img.material);
        mesh.vertices.push_back(vx);
    };
    vertex(x0, y0, u0, v1); // bottom left
    vertex(x1, y0, u1, v1);
    vertex(x1, y1, u1, v0);
    vertex(x0, y1, u0, v0);
    mesh.indices = {0, 2, 1, 0, 3, 2}; // front face toward -z
    s.mesh = m_renderer->createMesh(mesh);
    return s;
}

const ScatterEntry& Assets::scatter(const std::string& file) {
    ScatterFile& f = m_scatters[file];
    if (f.entry.dirty) return f.entry; // painted: the memory copy wins until saved
    const long long time = writeTime(resolve(file));
    if (time == f.time && time != 0) return f.entry;
    f.time = time;
    f.entry = {};
    f.entry.time = time;
    std::string text;
    if (time == -1 || !readBytes(resolve(file), text)) {
        f.entry.error = "cannot open " + file;
        return f.entry;
    }
    readScatter(text, f.entry.items, f.entry.error);
    return f.entry;
}

ScatterEntry& Assets::scatterEdit(const std::string& file) {
    scatter(file);
    ScatterEntry& e = m_scatters[file].entry;
    e.error.clear(); // a missing file is a new layer
    e.dirty = true;
    ++m_paintedVersion;
    return e;
}

Assets::HeightmapFile& Assets::heightmapFile(const std::string& path) {
    HeightmapFile& h = m_heightmaps[path];
    if (h.dirty) return h;
    const long long time = writeTime(resolve(path));
    if (time == h.time && (h.map.valid() || !h.error.empty())) return h;
    h.time = time;
    h.error.clear();
    h.map = {};
    ++h.generation;
    std::string bytes;
    if (!readBytes(resolve(path), bytes)) h.error = "cannot open " + path;
    else if (!decodeHeightmap(reinterpret_cast<const u8*>(bytes.data()), bytes.size(), h.map, h.error)) h.error = path + ": " + h.error;
    return h;
}

Heightmap* Assets::heightmap(const std::string& path) {
    if (path.empty()) return nullptr;
    HeightmapFile& h = heightmapFile(path);
    return h.map.valid() ? &h.map : nullptr;
}

void Assets::createHeightmap(const std::string& path, Heightmap map) {
    HeightmapFile& h = m_heightmaps[path];
    h.map = std::move(map);
    h.error.clear();
    h.dirty = true;
    ++m_paintedVersion;
    ++h.generation;
}

void Assets::buildChunk(TerrainEntry& t, u32 x, u32 z, u32 lod, MeshId& id) {
    const Splatmap* splat = nullptr;
    if (t.material && !t.look.splatmap.empty()) {
        SplatFile& s = splatFile(t.look.splatmap);
        if (s.map.valid()) splat = &s.map;
    }
    static const Splatmap kLayer0 = flatSplatmap(2);
    if (t.material && !splat) splat = &kLayer0;
    MeshData mesh;
    buildTerrainChunk(*t.view.map, t.size, x, z, lod, mesh, splat, static_cast<u16>(t.material));
    if (id == kNoMesh) id = m_renderer->createMesh(mesh);
    else m_renderer->replaceMesh(id, mesh);
}

MeshId Assets::terrainChunk(u32 entityId, u32 chunk, u32 lod) {
    const auto it = m_terrains.find(entityId);
    if (it == m_terrains.end() || chunk >= it->second.view.chunks.size()) return kNoMesh;
    TerrainEntry& t = it->second;
    if (!t.view.map || lod == 0 || t.view.holed[chunk]) return t.view.chunks[chunk];
    lod = std::min(lod, kTerrainLods - 1);
    const size_t i = static_cast<size_t>(chunk) * (kTerrainLods - 1) + lod - 1;
    if (t.stale[i]) {
        const u32 n = terrainChunks(*t.view.map);
        buildChunk(t, chunk % n, chunk / n, lod, t.coarse[i]);
        t.stale[i] = 0;
    }
    return t.coarse[i];
}

void Assets::rebuildChunks(TerrainEntry& t, u32 x0, u32 z0, u32 x1, u32 z1) {
    if (!t.view.map) return;
    const u32 n = terrainChunks(*t.view.map);
    if (t.view.chunks.size() != static_cast<size_t>(n) * n) return;
    for (u32 z = z0; z <= z1; ++z)
        for (u32 x = x0; x <= x1; ++x) {
            const size_t chunk = static_cast<size_t>(z) * n + x;
            buildChunk(t, x, z, 0, t.view.chunks[chunk]);
            t.view.holed[chunk] = terrainChunkHoled(*t.view.map, x, z) ? 1 : 0;
            for (u32 l = 0; l + 1 < kTerrainLods; ++l) t.stale[chunk * (kTerrainLods - 1) + l] = 1;
        }
}

void Assets::heightmapEdited(const std::string& path, const SampleRect& rect) {
    HeightmapFile& h = m_heightmaps[path];
    h.dirty = true;
    ++m_paintedVersion;
    u32 x0, z0, x1, z1;
    if (!chunksOf(h.map, rect, x0, z0, x1, z1)) return;
    for (auto& [id, t] : m_terrains)
        if (t.heightmap == path && t.generation == h.generation) rebuildChunks(t, x0, z0, x1, z1);
}

Assets::SplatFile& Assets::splatFile(const std::string& path) {
    SplatFile& s = m_splats[path];
    if (s.dirty) return s;
    const long long time = writeTime(resolve(path));
    if (time == s.time && (s.map.valid() || !s.error.empty())) return s;
    s.time = time;
    s.error.clear();
    s.map = {};
    s.textureStale = true;
    ++s.generation;
    std::string bytes;
    if (!readBytes(resolve(path), bytes)) s.error = "cannot open " + path;
    else if (!decodeSplatmap(reinterpret_cast<const u8*>(bytes.data()), bytes.size(), s.map, s.error)) s.error = path + ": " + s.error;
    return s;
}

Splatmap* Assets::splatmap(const std::string& path) {
    if (path.empty()) return nullptr;
    SplatFile& s = splatFile(path);
    return s.map.valid() ? &s.map : nullptr;
}

void Assets::createSplatmap(const std::string& path, Splatmap map) {
    SplatFile& s = m_splats[path];
    s.map = std::move(map);
    s.error.clear();
    s.dirty = true;
    s.textureStale = true;
    ++m_paintedVersion;
    ++s.generation;
}

u32 Assets::uploadSplat(SplatFile& s) {
    mkrhi::TextureInit init;
    init.width = init.height = s.map.size;
    init.format = mkrhi::Format::Rgba8Unorm;
    init.data = s.map.texels.data(); // rows from the -z edge, as the shader reads them
    s.textureSize = s.map.size;
    s.textureStale = false;
    return s.texture = m_renderer->createTexture(init);
}

void Assets::refreshSplatTextures() {
    for (u32 index : m_retiredTextures) m_renderer->destroyTexture(index);
    m_retiredTextures.clear();
    for (auto& [path, s] : m_splats) {
        if (s.texture == kNoTexture || !s.textureStale || !s.map.valid()) continue;
        m_renderer->destroyTexture(s.texture);
        uploadSplat(s); // the materials follow in terrain()
    }
}

void Assets::splatmapEdited(const std::string& path, const SampleRect& rect) {
    SplatFile& s = m_splats[path];
    s.dirty = true;
    s.textureStale = true;
    ++m_paintedVersion;
    for (auto& [id, t] : m_terrains) {
        if (t.look.splatmap != path || t.splatGeneration != s.generation || !t.view.map) continue;
        u32 x0, z0, x1, z1;
        if (chunksOf(*t.view.map, splatToSamples(s.map, *t.view.map, rect), x0, z0, x1, z1)) rebuildChunks(t, x0, z0, x1, z1);
    }
}

bool Assets::hasUnsavedEdits() const {
    for (const auto& [path, h] : m_heightmaps)
        if (h.dirty) return true;
    for (const auto& [path, f] : m_scatters)
        if (f.entry.dirty) return true;
    for (const auto& [path, s] : m_splats)
        if (s.dirty) return true;
    return false;
}

bool Assets::saveEdits(std::string& error) {
    ++m_paintedSettled;
    bool ok = true;
    ++m_paintedVersion;
    for (auto& [path, h] : m_heightmaps) {
        if (!h.dirty || !h.map.valid()) continue;
        const std::vector<u8> png = encodeHeightmap(h.map);
        if (!writeBytes(resolve(path), std::string(png.begin(), png.end()))) {
            error += "cannot write " + path + "\n";
            ok = false;
            continue;
        }
        h.dirty = false;
        h.time = writeTime(resolve(path));
    }
    for (auto& [path, s] : m_splats) {
        if (!s.dirty || !s.map.valid()) continue;
        const std::vector<u8> png = encodeSplatmap(s.map);
        if (!writeBytes(resolve(path), std::string(png.begin(), png.end()))) {
            error += "cannot write " + path + "\n";
            ok = false;
            continue;
        }
        s.dirty = false;
        s.time = writeTime(resolve(path));
    }
    for (auto& [path, f] : m_scatters) {
        if (!f.entry.dirty) continue;
        if (!writeBytes(resolve(path), scatterText(f.entry.items))) {
            error += "cannot write " + path + "\n";
            ok = false;
            continue;
        }
        f.entry.dirty = false;
        f.time = writeTime(resolve(path));
    }
    return ok;
}

std::vector<PaintedFile> Assets::paintedFiles() const {
    std::vector<PaintedFile> files;
    for (const auto& [path, h] : m_heightmaps) {
        if (!h.dirty || !h.map.valid()) continue;
        const std::vector<u8> png = encodeHeightmap(h.map);
        files.push_back({PaintedFile::Kind::Heightmap, path, std::string(png.begin(), png.end())});
    }
    for (const auto& [path, s] : m_splats) {
        if (!s.dirty || !s.map.valid()) continue;
        const std::vector<u8> png = encodeSplatmap(s.map);
        files.push_back({PaintedFile::Kind::Splatmap, path, std::string(png.begin(), png.end())});
    }
    for (const auto& [path, f] : m_scatters)
        if (f.entry.dirty) files.push_back({PaintedFile::Kind::Scatter, path, scatterText(f.entry.items)});
    return files;
}

bool Assets::restorePainted(const std::vector<PaintedFile>& files, std::string& error) {
    bool ok = true;
    for (const PaintedFile& f : files) {
        const u8* bytes = reinterpret_cast<const u8*>(f.bytes.data());
        std::string why;
        if (f.kind == PaintedFile::Kind::Heightmap) {
            Heightmap map;
            if (decodeHeightmap(bytes, f.bytes.size(), map, why)) createHeightmap(f.path, std::move(map));
        } else if (f.kind == PaintedFile::Kind::Splatmap) {
            Splatmap map;
            if (decodeSplatmap(bytes, f.bytes.size(), map, why)) createSplatmap(f.path, std::move(map));
        } else {
            std::vector<ScatterInstance> items;
            if (readScatter(f.bytes, items, why)) scatterEdit(f.path).items = std::move(items);
            else if (why.empty()) why = "cannot be read";
        }
        if (why.empty()) continue;
        error += f.path + ": " + why + "\n";
        ok = false;
    }
    return ok;
}

void Assets::discardEdits() {
    ++m_paintedSettled;
    ++m_paintedVersion;
    for (auto it = m_heightmaps.begin(); it != m_heightmaps.end();) it = it->second.dirty ? m_heightmaps.erase(it) : std::next(it);
    for (auto it = m_scatters.begin(); it != m_scatters.end();) it = it->second.entry.dirty ? m_scatters.erase(it) : std::next(it);
    for (auto it = m_splats.begin(); it != m_splats.end();) {
        if (it->second.dirty && it->second.texture != kNoTexture) m_retiredTextures.push_back(it->second.texture);
        it = it->second.dirty ? m_splats.erase(it) : std::next(it);
    }
}

void Assets::reloadScatter() {
    for (auto it = m_scatters.begin(); it != m_scatters.end();) it = it->second.entry.dirty ? std::next(it) : m_scatters.erase(it);
}

const TerrainView& Assets::terrain(u32 entityId, const std::string& heightmap, Vec3 size, const TerrainLook& look) {
    TerrainEntry& t = m_terrains[entityId];
    static const Heightmap kFlat = flatHeightmap(2, 0); // no heightmap yet: a flat box bottom
    const Heightmap* map = &kFlat;
    u32 generation = 0;
    std::string error;
    if (!heightmap.empty()) {
        HeightmapFile& h = heightmapFile(heightmap);
        map = h.map.valid() ? &h.map : nullptr;
        generation = h.generation;
        error = h.error;
    }
    u32 splatGeneration = 0;
    if (!look.splatmap.empty()) {
        SplatFile& s = splatFile(look.splatmap);
        splatGeneration = s.generation;
        if (!s.error.empty() && error.empty()) error = s.error;
    }
    u32 splat2Texture = kNoTexture, splat2Size = 0;
    if (!look.splatmap2.empty()) {
        SplatFile& s = splatFile(look.splatmap2);
        if (!s.error.empty() && error.empty()) error = s.error;
        if (s.map.valid()) {
            splat2Texture = s.texture != kNoTexture ? s.texture : uploadSplat(s);
            splat2Size = s.textureSize;
        }
    }
    // Layered material from the layers model (its first four, with a second splat map eight, materials' base color textures), made once and updated in place
    const ModelEntry* layers = look.layers.empty() ? nullptr : &model(look.layers);
    const bool lookChanged = !(t.look == look);
    if (lookChanged || (layers && layers->ok && !t.material) || t.splat2Texture != splat2Texture || t.splat2Size != splat2Size) {
        t.splat2Texture = splat2Texture;
        t.splat2Size = splat2Size;
        if (layers && layers->ok) {
            MaterialData md;
            md.features = kMaterialTerrain;
            u32* slots[4] = {&md.baseColorTexture, &md.normalTexture, &md.metallicRoughnessTexture, &md.emissiveTexture};
            for (size_t i = 0; i < 4 && i < layers->baseTextures.size(); ++i) {
                *slots[i] = layers->baseTextures[i];
                md.terrainRoughness[i] = layers->roughness[i];
            }
            for (int i = 0; i < 4; ++i) md.terrainTiling[i] = std::max(look.tiling[i], 0.05f), md.terrainRules[i] = look.rules[i];
            md.terrainSplat2 = splat2Texture;
            md.terrainSplat2Size = splat2Size;
            for (size_t i = 0; i < 4; ++i) {
                md.terrainTiling2[i] = std::max(look.tiling[4 + i], 0.05f);
                if (4 + i >= layers->baseTextures.size()) continue;
                md.terrainTextures2[i] = layers->baseTextures[4 + i];
                md.terrainRoughness2[i] = layers->roughness[4 + i];
            }
            if (t.material) m_renderer->updateMaterial(t.material, md);
            else t.material = m_renderer->createMaterial(md);
        } else {
            if (layers && !layers->error.empty() && error.empty()) error = look.layers + ": " + layers->error;
            t.material = 0;
        }
    }
    const bool same = t.heightmap == heightmap && t.size.x == size.x && t.size.y == size.y && t.size.z == size.z && t.generation == generation &&
                      !lookChanged && t.splatGeneration == splatGeneration;
    t.view.map = map;
    t.view.error = error;
    if (same) return t.view;
    t.heightmap = heightmap;
    t.size = size;
    t.generation = generation;
    t.look = look;
    t.splatGeneration = splatGeneration;
    if (!map) return t.view;
    const u32 n = terrainChunks(*map);
    // Fewer chunks than before (a smaller map): the extra meshes stay allocated but aren't drawn
    t.view.chunks.resize(static_cast<size_t>(n) * n, kNoMesh);
    t.view.holed.resize(t.view.chunks.size(), 0);
    t.coarse.resize(t.view.chunks.size() * (kTerrainLods - 1), kNoMesh);
    t.stale.resize(t.coarse.size(), 1);
    rebuildChunks(t, 0, 0, n - 1, n - 1);
    return t.view;
}

const std::vector<std::string>& Assets::modelFiles() {
    if (!m_scanned) {
        m_scanned = true;
        m_modelFiles = files(".glb");
        for (const char* more : {".gltf", ".vrm"})
            for (const std::string& f : files(more)) m_modelFiles.push_back(f);
        std::sort(m_modelFiles.begin(), m_modelFiles.end());
    }
    return m_modelFiles;
}

u32 Assets::clipCount(const std::string& path) {
    const std::string file = resolve(path);
    const long long time = writeTime(file);
    const auto [it, added] = m_clipCounts.try_emplace(file, time, 0u);
    if (added || it->second.first != time) it->second = {time, countAnimations(file)};
    return it->second.second;
}

std::vector<std::string> Assets::files(const char* extension) const {
    std::vector<std::string> out;
    if (m_assetsDir.empty()) return out;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(pathOf(m_assetsDir), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (lower(utf8Of(it->path().extension())) != extension) continue;
        out.push_back(relative(utf8Of(it->path())));
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace mkrender::tool
