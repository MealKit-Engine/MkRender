#pragma once

#include "Anim.h"
#include "MaterialFile.h"
#include "Model.h"
#include "Retarget.h"
#include "ModelLod.h"
#include "PaintedFiles.h"
#include "PickMesh.h"
#include "mkrender/Bake.h"
#include "mkrender/Renderer.h"
#include "mkrender/Terrain.h"

#include <chrono>
#include <map>
#include <string>
#include <vector>

// Renderer resources for a project's assets: glTF models by path (relative to assets/), the unit box drawn for objects
// without a model, and terrain meshes from heightmaps. Uploaded on first use and kept (the renderer has no deletion;
// reloading a changed file uploads it again).
namespace mkrender::tool {

struct ModelEntry {
    MeshId mesh = kNoMesh; // the full one
    std::vector<MeshId> lods; // mesh and its simpler versions (ModelLod.h)
    ModelFolder folder = ModelFolder::Props;
    Vec3 boundsMin{-0.5f, -0.5f, -0.5f}, boundsMax{0.5f, 0.5f, 0.5f}; // model space
    bool ok = false;
    std::string error;
    std::vector<std::string> warnings;
    size_t ownWarnings = 0; // the first ones, about the model itself; the rest are its animation files' (ClipFile::problems)
    u32 triangles = 0, materials = 0, textures = 0;
    std::vector<std::string> materialNames; // per material, "" without a name
    std::vector<u32> materialIds;           // per material: its renderer index, or that of the .material file it is drawn with
    struct MaterialLine { // the ones of its .import file ("material")
        size_t material;  // index
        std::string file;
        bool smoothHull = false; // the meshes were made while the file wanted outlineSmoothNormals
    };
    std::vector<MaterialLine> materialLines;
    std::vector<MaterialData> materialData; // per material, with renderer texture indices (material instances start from it)
    std::vector<u32> baseTextures;  // per material: renderer index of its base color texture (terrain layers)
    std::vector<f32> roughness;     // per material roughness factor
    u32 textureSize = 0, bones = 0; // longest texture side (pixels) and joints (shown in the asset list)
    Skeleton skeleton; // skinned model: drawn with a pose of one of its clips
    std::vector<AnimationClip> clips;
    struct ClipFile { // one of its animation files (shown in the Animation window)
        std::string file;
        std::vector<std::string> joints; // names
        std::vector<i16> human;          // Skeleton::human
        std::vector<BonePair> pairs;     // which of its joints moves which here; empty: joints go by name
        u32 clips = 0;                   // taken
        u32 bones = 0;                   // joints that have one here
        std::vector<std::string> problems;
        std::string taken; // its clips left out because the model has one of that name, with commas
        bool same = false;               // the same skeleton: clips as they are
    };
    std::vector<ClipFile> clipFiles;
    std::vector<ShapeKey> shapeKeys;
    MeshId movable = kNoMesh; // drawn with vertex offsets: mesh, or for a model without a skeleton a copy that takes them (only with shape keys)
    u32 movedVertices = 0;    // the first ones, as far as a shape key reaches
    MeshId pieces = kNoMesh;  // a model that breaks: its pieces, which take vertex offsets too
    std::vector<Vec3> pieceCenters;
    u32 pieceCount = 0;
    PickMesh pick; // its triangles, for clicking in the view
    std::vector<Vec3> hull; // edges of the collision hull in model space, two points each (CollisionShape.h)
    std::vector<Vec3> triangleEdges; // the same of its triangles, empty when skinned ("collision mesh")
    bool smoothHull = false; // drawn with a material instance: made while it wanted outlineSmoothNormals
    bool skinned() const { return skeleton.valid(); }
};

// One sprite image cell as a 1 x 1 m quad on x/y facing -z (pivot at the origin), alpha-tested texture
struct SpriteEntry {
    MeshId mesh = kNoMesh;
    u32 cellWidth = 0, cellHeight = 0; // pixels
    std::string error;
};

// Scatter layer instances (assets/terrain/<scene>_<id>.scatter, mkterrain's format, world positions)
using ScatterItem = ScatterInstance;
struct ScatterEntry {
    std::vector<ScatterInstance> items;
    std::string error;
    bool dirty = false; // painted, not saved yet
    long long time = 0; // of the file it was read from
};

// Terrain of one object: its heightmap (shared by file, editable) and chunk meshes for its box (vertices relative to the box center)
// Look of a terrain object (engine scene::TerrainFields view fields): layered material and splat map
struct TerrainLook {
    std::string layers, splatmap, splatmap2; // splatmap2: weights of layers 5..8 (empty = four layers)
    f32 tiling[8] = {4.0f, 4.0f, 4.0f, 4.0f, 4.0f, 4.0f, 4.0f, 4.0f};
    f32 rules[4] = {0.35f, -1000.0f, 0.6f, 0.06f}; // rock slope, wet height, wet band, bump
    bool operator==(const TerrainLook&) const = default;
};

struct TerrainView {
    const Heightmap* map = nullptr;
    std::vector<MeshId> chunks; // full detail
    std::vector<u8> holed;      // per chunk: it has holes, so it is only drawn at full detail
    std::string error;
};

struct TextureImage;
struct ModelData;

// Sky HDRI, LUT and reflection probe uploads (index 0 = none, error says why)
struct GpuEntry {
    u32 id = 0;
    std::string error;
};

// One row of assets/tables/sprite_clips.table (engine docs/DECISIONS.md 2026-11-23): frames firstCell .. firstCell + frames - 1 of a sheet
struct SpriteClipRow {
    std::string name, image;
    int columns = 1, rows = 1, firstCell = 0, frames = 1;
    f32 fps = 8.0f;
    bool loop = true;
    // Cell shown `seconds` after the clip started (the engine's SpriteClips::cellAt)
    int cellAt(double seconds) const;
};

class Assets {
public:
    void init(Renderer& renderer);
    void setAssetsDir(const std::string& dir); // forgets loaded models (another project)
    const std::string& assetsDir() const { return m_assetsDir; }
    std::string resolve(const std::string& path) const; // relative to assets, or absolute as is
    std::string relative(const std::string& absolute) const; // inside assets: relative with '/', else the absolute path

    const ModelEntry& model(const std::string& path); // loads on first use
    // The same drawn with the object's `material` field (SceneFile.h materialFile): every vertex on that material. model(path) when the
    // field is empty, or what it names isn't there (materialError says why)
    const ModelEntry& model(const std::string& path, const std::string& material);
    std::string materialLineError(const std::string& path); // of the .material files in its import settings, "" when fine
    std::string materialError(const std::string& path, const std::string& material); // "" when fine
    // Material instance files: the base material's values (false when it isn't there), the renderer material of an instance
    // (0: none), and values shown before they are saved (the file is read again after endPreview)
    bool baseMaterial(const std::string& base, MaterialData& out);
    u32 instanceMaterial(const std::string& path);
    std::string instanceBase(const std::string& path);
    void previewMaterial(const std::string& path, const MaterialInstance& values);
    void endPreview(const std::string& path);
    void reload(const std::string& path);
    void reloadAll();
    void reloadModels(); // models only: a picture's import settings changed
    MeshId box() const { return m_box; }
    // Terrain chunks of one object (rebuilt when its heightmap, its size or the file changes; brushes rebuild the touched chunks)
    const TerrainView& terrain(u32 entityId, const std::string& heightmap, Vec3 size, const TerrainLook& look = {});
    // The mesh of one of its chunks at a level of detail (0: view.chunks), made when first drawn and after an edit. Outside a frame
    MeshId terrainChunk(u32 entityId, u32 chunk, u32 lod);
    // Editing: the loaded heightmap of a file (nullptr if it can't be read), a new one (unsaved), after a brush
    Heightmap* heightmap(const std::string& path);
    void createHeightmap(const std::string& path, Heightmap map);
    u32 heightmapGeneration(const std::string& path) { return m_heightmaps[path].generation; }
    void heightmapEdited(const std::string& path, const SampleRect& rect);
    ScatterEntry& scatterEdit(const std::string& file); // marks it painted (dirty)
    // Splat maps (layer weights, RGBA8 PNG): like heightmaps, edited in memory and written with the scene
    Splatmap* splatmap(const std::string& path);
    void createSplatmap(const std::string& path, Splatmap map);
    void splatmapEdited(const std::string& path, const SampleRect& rect); // rect in splat texels
    // Uploads changed second splat maps (layers 5..8) again. Outside a renderer frame only: the old texture is deleted
    void refreshSplatTextures();
    // Painted heightmaps (16-bit PNG) and scatter files: unsaved edits, save them (scene save does), drop them (reload from disk)
    bool hasUnsavedEdits() const;
    bool saveEdits(std::string& error);
    void discardEdits();
    void reloadScatter(); // reads saved scatter layers again: the file has three decimals, the painted copy in memory more. A co-edit session starts from the files
    // For the autosave: the unsaved painted files as a save would write them, and back into memory as unsaved edits
    std::vector<PaintedFile> paintedFiles() const;
    bool restorePainted(const std::vector<PaintedFile>& files, std::string& error);
    u64 paintedVersion() const { return m_paintedVersion; } // changes whenever paintedFiles() may give something else
    u32 paintedSettled() const { return m_paintedSettled; } // counts saves and drops: what paintedFiles() gave before is no unsaved work any more

    // Sprite quad of one cell of an image sheet (cached per image and cell layout)
    u32 decalPicture(const std::string& path); // the same with premultiplied alpha, as decals want it
    u32 picture(const std::string& path); // the texture index of a PNG (light cookies); 0: it cannot be read
    const SpriteEntry& sprite(const std::string& image, int columns, int rows, int cell, f32 pivotX, f32 pivotY, bool flipX, bool flipY);
    // Flipbook clips of the project (reread when the table changes on disk, checked once a second); empty without the table
    const std::vector<SpriteClipRow>& spriteClips();
    const SpriteClipRow* spriteClip(const std::string& name); // nullptr if missing
    // Scatter file (reread when it changes on disk)
    const ScatterEntry& scatter(const std::string& file);

    // Sky HDRI: the engine's environment cache (<project>/build/cache/environments/<hash>.mkenv, mkbake) or baked here and written there
    const GpuEntry& environment(const std::string& hdri);
    // Color grading LUT (.cube), reread when it changes
    const GpuEntry& lut(const std::string& cube);
    // Reflection probe file (.mkprobe), reread when it changes (a bake writes it again)
    const GpuEntry& probe(const std::string& file);
    // Model textures as BC7/BC5 from the engine's texture cache (<project>/build/cache/textures/<hash>.mktex), compressed here when missing.
    // Off: RGBA8 with mips (faster first load of a big project). Takes effect on Reload models
    void setCompressTextures(bool on) { m_compress = on; }
    bool compressTextures() const { return m_compress; }
    // A project PNG/JPEG for the material graph's preview (usage = mkrender::TextureUsage). ~0u when it can't be read
    u32 previewTexture(const std::string& path, u8 usage);
    std::string cacheDir() const; // <project>/build/cache (empty without a project)

    // Model files under assets (relative paths, sorted). Scanned on first call and by rescan()
    const std::vector<std::string>& modelFiles();
    u32 clipCount(const std::string& path); // animations in a model file, without loading it
    std::vector<std::string> files(const char* extension) const; // e.g. ".scene"
    void rescan() { m_scanned = false; }

private:
    struct TerrainEntry {
        std::string heightmap;
        Vec3 size;
        u32 generation = ~0u;
        TerrainLook look;
        u32 splatGeneration = ~0u;
        u32 splat2Texture = kNoTexture; // the one the material reads
        u32 splat2Size = 0;
        u32 material = 0; // kMaterialTerrain material (0 = none)
        TerrainView view;
        std::vector<MeshId> coarse; // LOD 1.. of every chunk, kTerrainLods - 1 each
        std::vector<u8> stale;      // the same: to be built before it is drawn
    };
    struct SplatFile {
        Splatmap map;
        std::string error;
        long long time = 0;
        u32 generation = 0;
        bool dirty = false;
        // As a second splat map the GPU reads it (kNoTexture until a terrain uses it so)
        u32 texture = kNoTexture;
        u32 textureSize = 0;
        bool textureStale = false;
    };
    u32 uploadSplat(SplatFile& s);
    std::vector<u32> m_retiredTextures; // of maps that were dropped or read again: deleted in refreshSplatTextures
    std::map<std::string, SplatFile> m_splats;
    SplatFile& splatFile(const std::string& path);
    void buildChunk(TerrainEntry& t, u32 x, u32 z, u32 lod, MeshId& id);
    void rebuildChunks(TerrainEntry& t, u32 x0, u32 z0, u32 x1, u32 z1);
    Renderer* m_renderer = nullptr;
    std::string m_assetsDir;
    std::map<std::string, ModelEntry> m_models;
    std::map<std::pair<std::string, std::string>, ModelEntry> m_variants; // (model, material field); not ok: error says why
    struct Instance {
        MaterialInstance values;
        std::string fileError, baseError, pictureError;
        long long time = -2; // of the file as read
        std::chrono::steady_clock::time_point checked{};
        u32 material = 0;
        bool made = false, read = false, preview = false, stale = false;
        bool smoothHull = false; // its outline wants the smoothed normals createMesh makes
    };
    std::map<std::string, Instance> m_instances; // by file
    Instance& instance(const std::string& path); // read and applied again when the file or its base has changed
    void staleInstances();
    ModelEntry& loaded(const std::string& path); // as it was when it was read: model() follows its .material files
    void uploadMeshes(ModelData& data, ModelEntry& entry); // vertex materials already renderer indices
    std::map<u32, TerrainEntry> m_terrains;
    struct HeightmapFile {
        Heightmap map;
        std::string error;
        long long time = 0;
        u32 generation = 0; // bumped when the whole map changes (load, new): objects rebuild every chunk
        bool dirty = false;
    };
    std::map<std::string, HeightmapFile> m_heightmaps;
    HeightmapFile& heightmapFile(const std::string& path);
    struct ImageEntry {
        u32 material = 0, texture = 0, width = 0, height = 0;
        std::string error;
    };
    ImageEntry& image(const std::string& path); // read once
    std::map<std::string, u32> m_decalPictures;
    std::map<std::string, ImageEntry> m_images; // sprite textures by path
    std::map<std::string, SpriteEntry> m_sprites;
    std::vector<SpriteClipRow> m_clips;
    long long m_clipsTime = -2; // -2: never read, -1: no file
    std::chrono::steady_clock::time_point m_clipsChecked{};
    struct ScatterFile {
        ScatterEntry entry;
        long long time = 0;
    };
    std::map<std::string, ScatterFile> m_scatters;
    struct TimedEntry {
        GpuEntry entry;
        long long time = 0;
    };
    std::map<std::string, TimedEntry> m_environments, m_luts, m_probes, m_previews;
    bool m_compress = true;
    u64 m_paintedVersion = 0;
    u32 m_paintedSettled = 0;
    u32 uploadTexture(const TextureImage& image);
    MeshId m_box = kNoMesh;
    std::vector<std::string> m_modelFiles;
    std::map<std::string, std::pair<long long, u32>> m_clipCounts; // by full path: write time, clipCount
    bool m_scanned = false;
};

} // namespace mkrender::tool
