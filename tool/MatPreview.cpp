#include "MatPreview.h"

#include "Assets.h"
#include "Model.h"
#include "Strings.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace mkrender::tool {
namespace {

namespace fs = std::filesystem;
constexpr u32 kSize = 512, kCell = 128, kAtlas = kCell * matgraph::kPreviewColumns;
// The node the shader shows (MatGraph.h generate): the only parameter of a preview
constexpr const char* kParams = "#define MK_SURFACE_PARAMS 1\n"
                                "struct SurfaceParams { float pick; };\n"
                                "SurfaceParams mkSurfaceParams(float4 values[4])\n"
                                "{\n    SurfaceParams p;\n    p.pick = values[0].x;\n    return p;\n}\n";

std::string dxcPath() {
#ifdef MATGRAPH_DXC
    return MATGRAPH_DXC;
#else
    return {};
#endif
}

fs::path shaderDir() {
#ifdef MATGRAPH_SHADERS
    return MATGRAPH_SHADERS;
#else
    return {};
#endif
}

// One per run: named once, so the compile thread and the destructor see the same folder
const fs::path& workFolder() {
    static const fs::path folder = [] {
        std::error_code ec;
        return fs::temp_directory_path(ec) / ("mkrender-matgraph-" + std::to_string(SDL_GetPerformanceCounter()));
    }();
    return folder;
}

} // namespace

namespace {
// A flat square with enough vertices for surfOffset to bend
MeshData makeGrid(f32 half, u32 cells, u16 material) {
    MeshData mesh = makePlane(half, material); // for the winding and the vertex layout
    const Vertex corner = mesh.vertices[0];
    const bool flipped = mesh.indices[1] == 1;
    mesh.vertices.clear();
    mesh.indices.clear();
    for (u32 z = 0; z <= cells; ++z)
        for (u32 x = 0; x <= cells; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(cells), w = static_cast<f32>(z) / static_cast<f32>(cells);
            Vertex v = corner;
            v.position = {(u * 2.0f - 1.0f) * half, 0.0f, (w * 2.0f - 1.0f) * half};
            v.uv = packHalf2(u, w);
            mesh.vertices.push_back(v);
        }
    for (u32 z = 0; z < cells; ++z)
        for (u32 x = 0; x < cells; ++x) {
            const u32 a = z * (cells + 1) + x, b = a + 1, c = a + cells + 2, d = a + cells + 1;
            const u32 quad[6] = {a, flipped ? b : c, flipped ? c : b, a, flipped ? c : d, flipped ? d : c};
            mesh.indices.insert(mesh.indices.end(), quad, quad + 6);
        }
    return mesh;
}
} // namespace

bool MatPreview::available() {
#if defined(MATGRAPH_DXC) && !defined(MKRHI_WEBGPU)
    std::error_code ec;
    return fs::exists(dxcPath(), ec) && fs::exists(shaderDir() / "Forward.hlsl", ec);
#else
    return false;
#endif
}

MatPreview::~MatPreview() {
    if (m_thread.joinable()) m_thread.join();
    if (m_material) {
        std::error_code ec;
        fs::remove_all(workFolder(), ec);
    }
}

namespace {
// Forward.hlsl after the surface source. maxOffset > 0: with surfOffset
std::vector<u8> compileForward(const std::string& source, const std::string& name, const char* profile, const char* entry, const std::string& define,
                               float maxOffset, std::string& log, std::string* listing) {
    std::error_code ec;
    const fs::path& folder = workFolder();
    fs::create_directories(folder, ec);
    const std::string wrapper = (folder / (name + ".hlsl")).string(), out = (folder / (name + ".bin")).string();
    std::ofstream(wrapper, std::ios::binary) << source << "#define MK_SURFACE 1\n"
        << (maxOffset > 0.0f ? "#define MK_SURFACE_VERTEX " + std::to_string(maxOffset) + "\n" : std::string()) << "#include \"Forward.hlsl\"\n";
    const std::string dxc = dxcPath(), include = shaderDir().string();
    std::vector<std::string> words = {dxc, "-nologo", "-T", profile, "-E", entry};
#ifdef MATGRAPH_DXC_FLAGS
    const std::string flags = MATGRAPH_DXC_FLAGS;
    for (size_t at = 0; at < flags.size();) {
        const size_t end = std::min(flags.find(' ', at), flags.size());
        if (end > at) words.push_back(flags.substr(at, end - at));
        at = end + 1;
    }
    // SPIR-V renames every entry point to VSMain/PSMain, which the Vulkan backend builds pipelines with
    if (flags.find("-spirv") != std::string::npos && profile[0] == 'v') words.push_back("-fspv-entrypoint-name=VSMain");
#endif
    if (!define.empty()) words.insert(words.end(), {"-D", define});
    for (const std::string& w : {std::string("-I"), include, std::string("-Fo"), out, wrapper}) words.push_back(w);
if (listing) words.insert(words.end() - 1, {"-Fc", (folder / (name + ".txt")).string()});
    std::vector<const char*> args;
    for (const std::string& w : words) args.push_back(w.c_str());
    args.push_back(nullptr);

    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char**>(args.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    int code_ = -1;
    if (process) {
        size_t size = 0;
        void* text = SDL_ReadProcess(process, &size, &code_);
        if (code_ != 0 && text) log.assign(static_cast<const char*>(text), size);
        SDL_free(text);
        SDL_DestroyProcess(process);
    } else
        log = SDL_GetError();
    std::vector<u8> bytes;
    if (code_ == 0) {
        std::ifstream in(out, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (listing) {
            std::ifstream text(folder / (name + ".txt"), std::ios::binary);
            listing->assign(std::istreambuf_iterator<char>(text), std::istreambuf_iterator<char>());
        }
    }
    return bytes;
}

} // namespace

std::vector<u8> compileSurface(const std::string& source, const std::string& name, u32 model, std::string& log, std::string* listing) {
    return compileForward(source, name, "ps_6_6", "PSMain", "LIGHTING_MODEL=" + std::to_string(model), 0.0f, log, listing);
}

// On the thread: touches only m_bytes, m_moved and m_log, then m_done
void MatPreview::compile(std::string source, float maxOffset) {
    for (u32 model = 0; model < kLightingModelCount; ++model) {
        m_bytes[model] = compileSurface(source, "preview", model, m_log);
        if (m_bytes[model].empty()) break;
    }
    const char* const entries[3] = {"VSMain", "VSOutline", "VSVelocity"}; // the order of SurfaceVertexCode
    for (u32 i = 0; i < 3; ++i) {
        m_moved[i].clear();
        if (maxOffset > 0.0f && !m_bytes[kLightingModelCount - 1].empty())
            m_moved[i] = compileForward(source, "preview", "vs_6_6", entries[i], {}, maxOffset, m_log, nullptr);
    }
    m_maxOffset = maxOffset;
    m_done = true;
}

void MatPreview::begin(Renderer& renderer, const std::string& subject) {
    if (!m_material) {
        m_material = renderer.createMaterial(MaterialData{});
        m_sphere = renderer.createMesh(makeSphere(1.0f, 64, 32, static_cast<u16>(m_material)));
        m_plane = renderer.createMesh(makeGrid(1.4f, 64, static_cast<u16>(m_material)));
        m_target = renderer.createRenderTarget(kSize, kSize);
    }
    // Something else is on screen now: not the last one's picture while it compiles, or if it never does
    if (subject != m_subject) {
        m_subject = subject;
        m_requested.clear();
        m_error.clear();
        m_slots.clear();
        renderer.setMaterialSurface(m_material, 0);
    }
    if (!m_done) return;
    m_thread.join();
    m_done = false;
    mkrhi::ShaderCode code[kLightingModelCount];
    bool ok = true;
    for (u32 i = 0; i < kLightingModelCount; ++i) {
        code[i] = {m_bytes[i].data(), m_bytes[i].size()};
        ok = ok && !m_bytes[i].empty();
    }
    // The preview draws no skinned mesh: the static vertex shaders stand in for the skinned ones
    SurfaceVertexCode moved;
    moved.maxOffset = m_maxOffset;
    for (u32 skin = 0; skin < 2; ++skin) {
        moved.main[skin] = {m_moved[0].data(), m_moved[0].size()};
        moved.outline[skin] = {m_moved[1].data(), m_moved[1].size()};
        moved.velocity[skin] = {m_moved[2].data(), m_moved[2].size()};
    }
    ok = ok && (m_maxOffset <= 0.0f || (!m_moved[0].empty() && !m_moved[1].empty() && !m_moved[2].empty()));
    const SurfaceVertexCode* vertex = m_maxOffset > 0.0f ? &moved : nullptr;
    if (ok && !m_surface) {
        m_surface = renderer.createSurfaceShader(code, vertex);
        ok = m_surface != 0;
    } else if (ok)
        ok = renderer.updateSurfaceShader(m_surface, code, vertex);
    if (ok) {
        renderer.setMaterialSurface(m_material, m_surface);
        m_slots = m_compiling;
        updateNodes(renderer);
    }
    const size_t at = m_log.find("error:");
    // A file's own line numbers mean something: keep "name:line:column:" in front
    size_t from = at == std::string::npos ? 0 : at;
    if (m_file && at != std::string::npos) {
        const size_t row = m_log.rfind('\n', at), slash = m_log.find_last_of("/\\", at);
        from = row == std::string::npos ? 0 : row + 1;
        if (slash != std::string::npos && slash >= from) from = slash + 1;
    }
    m_error = ok ? std::string() : at == std::string::npos ? m_log : m_log.substr(from, m_log.find('\n', at) - from);
}

void MatPreview::start(std::string source, float maxOffset, std::vector<matgraph::PreviewSlot> slots) {
    if (m_thread.joinable() || source == m_requested) return;
    m_requested = source;
    m_compiling = std::move(slots);
    m_log.clear();
    m_thread = std::thread(&MatPreview::compile, this, std::move(source), maxOffset);
}

void MatPreview::update(Renderer& renderer, Assets& assets, const matgraph::Graph& graph, f64 time, const matgraph::SubgraphSource& subgraphs) {
    if (!available()) return;
    m_file = false;
    begin(renderer, "graph");
    const matgraph::PreviewTexture texture = [&assets](const std::string& path, const std::string& kind) {
        return assets.previewTexture(path, kind == "data" ? 1 : kind == "normal" ? 2 : 0);
    };
    std::string code, error;
    std::vector<matgraph::PreviewSlot> slots;
    if (matgraph::generate(graph, "preview", code, error, &texture, &slots, 0, subgraphs))
        start(std::string(kParams) + "#include \"Surface.hlsli\"\n" + code, matgraph::vertexMax(code), std::move(slots));
    frame(time);
}

void MatPreview::updateFile(Renderer& renderer, Assets& assets, const std::string& path, f64 time) {
    if (!available()) return;
    m_file = true;
    begin(renderer, path);
    const matgraph::PreviewTexture texture = [&assets](const std::string& map, const std::string& kind) {
        return assets.previewTexture(map, kind == "data" ? 1 : kind == "normal" ? 2 : 0);
    };
    const fs::path file(std::u8string(path.begin(), path.end())); // UTF-8, like all the app's paths
    std::ifstream in(file, std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>(in), {});
    std::string prelude, error;
    std::error_code ec;
    const auto written = static_cast<long long>(fs::last_write_time(file, ec).time_since_epoch().count()); // a save recompiles, also of an include-only change
    std::string include = path;
    std::replace(include.begin(), include.end(), '\\', '/');
    if (!matgraph::filePrelude(text, texture, prelude, error)) m_error = error;
    else
        start("// " + std::to_string(written) + "\n" + prelude + "#include \"Surface.hlsli\"\n#include \"" + include + "\"\n",
              matgraph::vertexMax(text), {});
    frame(time);
}

void MatPreview::frame(f64 time) {
    // The frame: a neutral studio light, the camera a little above
    const f32 fov = 0.6f, distance = 1.25f / std::sin(fov * 0.5f), pitch = m_flat ? 0.9f : 0.25f;
    const Vec3 eye{0.0f, std::sin(pitch) * distance, -std::cos(pitch) * distance};
    m_frame = FrameParams{};
    m_frame.viewport = {0.0f, 0.0f, static_cast<f32>(kSize), static_cast<f32>(kSize)};
    m_frame.viewProj = lookAtLH(eye, {0, 0, 0}, {0, 1, 0}) * perspectiveReversedZ(fov, 1.0f, distance * 0.05f, distance * 4.0f);
    m_frame.cameraPos = eye;
    m_frame.cameraForward = normalize(Vec3{} - eye);
    m_frame.sunDirection = {0.45f, 0.75f, -0.5f};
    m_frame.sunColor = {1.0f, 1.0f, 1.0f};
    m_frame.skyColor = {0.32f, 0.32f, 0.34f};
    m_frame.groundColor = {0.16f, 0.16f, 0.16f};
    m_frame.fogColor = {0.20f, 0.20f, 0.22f};
    m_frame.fogDensity = 0.0f;
    m_frame.time = static_cast<f32>(std::fmod(time, 4096.0));
    m_list.clear();
    InstanceData instance;
    instance.color = 0xFFFFFFFF;
    m_list.add(m_flat ? m_plane : m_sphere, instance);
    m_pending = true;

    // The atlas: unlit, seen from far above with a narrow lens (close to a flat view), no tone mapping or bloom
    const f32 half = static_cast<f32>(matgraph::kPreviewColumns), narrow = 0.05f, high = half / std::tan(narrow * 0.5f);
    m_atlasFrame = m_frame;
    m_atlasFrame.viewport = {0.0f, 0.0f, static_cast<f32>(kAtlas), static_cast<f32>(kAtlas)};
    m_atlasFrame.cameraPos = {0.0f, high, 0.0f};
    m_atlasFrame.cameraForward = {0.0f, -1.0f, 0.0f};
    m_atlasFrame.viewProj = lookAtLH(m_atlasFrame.cameraPos, {0, 0, 0}, {0, 0, 1}) * perspectiveReversedZ(narrow, 1.0f, high * 0.5f, high * 1.5f);
    m_atlasFrame.fogColor = {0.02f, 0.02f, 0.02f};
    m_atlasFrame.post.toneMapping = false;
    m_atlasFrame.post.bloomIntensity = 0.0f;
    m_atlasList.clear();
    for (size_t i = 0; i < m_slots.size(); ++i) {
        InstanceData cell;
        cell.color = 0xFFFFFFFF;
        cell.position = {(static_cast<f32>(i % matgraph::kPreviewColumns) - 3.5f) * 2.0f, 0.0f,
                         (static_cast<f32>(i / matgraph::kPreviewColumns) - 3.5f) * 2.0f};
        m_atlasList.add(m_slots[i].sphere ? m_balls[i] : m_quads[i], cell);
    }
}

int MatPreview::slotOf(int node) const {
    for (size_t i = 0; i < m_slots.size(); ++i)
        if (m_slots[i].node == node) return static_cast<int>(i);
    return -1;
}

// A material and its two meshes per cell, made when first needed: the pick value is per material
void MatPreview::updateNodes(Renderer& renderer) {
    if (!m_atlas && !m_slots.empty()) m_atlas = renderer.createRenderTarget(kAtlas, kAtlas);
    while (m_nodeMaterials.size() < m_slots.size()) {
        const u32 material = renderer.createMaterial(MaterialData{});
        f32 values[kSurfaceParamFloats] = {};
        values[0] = static_cast<f32>(m_nodeMaterials.size() + 1);
        renderer.setMaterialSurfaceParams(material, values);
        m_nodeMaterials.push_back(material);
        m_quads.push_back(renderer.createMesh(makePlane(1.0f, static_cast<u16>(material))));
        m_balls.push_back(renderer.createMesh(makeSphere(0.95f, 32, 16, static_cast<u16>(material))));
    }
    for (size_t i = 0; i < m_slots.size(); ++i) renderer.setMaterialSurface(m_nodeMaterials[i], m_surface);
}

void MatPreview::drawNode(Renderer& renderer, int node, f32 side) {
    const int slot = slotOf(node);
    const mkrhi::Texture texture = m_atlas && slot >= 0 ? renderer.renderTargetTexture(m_atlas) : mkrhi::Texture{};
    if (!texture) return;
    // The camera's up is +z, so rows count from the bottom and a cell is upside down (v runs down, as in a texture)
    const int column = slot % matgraph::kPreviewColumns, row = matgraph::kPreviewColumns - 1 - slot / matgraph::kPreviewColumns;
    const f32 step = 1.0f / static_cast<f32>(matgraph::kPreviewColumns);
    const ImVec2 min{static_cast<f32>(column) * step, static_cast<f32>(row) * step};
    ImGui::Image(ImTextureRef(static_cast<ImTextureID>(mkrhi::imguiTextureId(renderer.device(), texture))), {side, side},
                 {min.x, min.y + step}, {min.x + step, min.y});
}

void MatPreview::render(Renderer& renderer, LightingModel lighting) {
    if (m_pending && m_target) renderer.drawToTarget(m_target, m_frame, m_list, lighting);
    if (m_pending && m_atlas && !m_slots.empty()) renderer.drawToTarget(m_atlas, m_atlasFrame, m_atlasList, LightingModel::Unlit);
    m_pending = false;
}

void MatPreview::draw(Renderer& renderer, f32 side) {
    if (!available()) {
        ImGui::TextWrapped("%s", tr("No preview: DXC or the engine shaders are not on this PC."));
        return;
    }
    const mkrhi::Texture texture = m_target ? renderer.renderTargetTexture(m_target) : mkrhi::Texture{};
    if (texture) ImGui::Image(ImTextureRef(static_cast<ImTextureID>(mkrhi::imguiTextureId(renderer.device(), texture))), {side, side});
    else ImGui::Dummy({side, side});
    if (ImGui::RadioButton(tr("Sphere"), !m_flat)) m_flat = false;
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("Plane"), m_flat)) m_flat = true;
    if (m_thread.joinable()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("Compiling..."));
    }
    if (!m_error.empty()) ImGui::TextWrapped("%s", m_error.c_str());
}

} // namespace mkrender::tool
