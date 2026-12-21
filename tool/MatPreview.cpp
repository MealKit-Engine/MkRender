#include "MatPreview.h"

#include "Assets.h"
#include "Model.h"
#include "Strings.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <cmath>
#include <filesystem>
#include <fstream>

namespace mkrender::tool {
namespace {

namespace fs = std::filesystem;
constexpr u32 kSize = 512;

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

// On the thread: touches only m_bytes and m_log, then m_done
void MatPreview::compile(std::string code) {
    std::error_code ec;
    const fs::path& folder = workFolder();
    fs::create_directories(folder, ec);
    const std::string wrapper = (folder / "preview.hlsl").string();
    std::ofstream(wrapper, std::ios::binary) << "#include \"Surface.hlsli\"\n" << code << "#define MK_SURFACE 1\n#include \"Forward.hlsl\"\n";
    for (u32 model = 0; model < kLightingModelCount; ++model) {
        const std::string out = (folder / ("preview" + std::to_string(model) + ".bin")).string();
        const std::string dxc = dxcPath(), include = shaderDir().string(), define = "LIGHTING_MODEL=" + std::to_string(model);
        std::vector<std::string> words = {dxc, "-nologo", "-T", "ps_6_6", "-E", "PSMain"};
#ifdef MATGRAPH_DXC_FLAGS
        const std::string flags = MATGRAPH_DXC_FLAGS;
        for (size_t at = 0; at < flags.size();) {
            const size_t end = std::min(flags.find(' ', at), flags.size());
            if (end > at) words.push_back(flags.substr(at, end - at));
            at = end + 1;
        }
#endif
        for (const std::string& w : {std::string("-D"), define, std::string("-I"), include, std::string("-Fo"), out, wrapper}) words.push_back(w);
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
            if (code_ != 0 && text) m_log.assign(static_cast<const char*>(text), size);
            SDL_free(text);
            SDL_DestroyProcess(process);
        } else
            m_log = SDL_GetError();
        m_bytes[model].clear();
        if (code_ == 0) {
            std::ifstream in(out, std::ios::binary);
            m_bytes[model].assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        if (m_bytes[model].empty()) break;
    }
    m_done = true;
}

void MatPreview::update(Renderer& renderer, Assets& assets, const matgraph::Graph& graph, f64 time) {
    if (!available()) return;
    if (!m_material) {
        m_material = renderer.createMaterial(MaterialData{});
        m_sphere = renderer.createMesh(makeSphere(1.0f, 64, 32, static_cast<u16>(m_material)));
        m_plane = renderer.createMesh(makePlane(1.4f, static_cast<u16>(m_material)));
        m_target = renderer.createRenderTarget(kSize, kSize);
    }
    if (m_done) {
        m_thread.join();
        m_done = false;
        mkrhi::ShaderCode code[kLightingModelCount];
        bool ok = true;
        for (u32 i = 0; i < kLightingModelCount; ++i) {
            code[i] = {m_bytes[i].data(), m_bytes[i].size()};
            ok = ok && !m_bytes[i].empty();
        }
        if (ok && !m_surface) {
            m_surface = renderer.createSurfaceShader(code);
            ok = m_surface != 0;
        } else if (ok)
            ok = renderer.updateSurfaceShader(m_surface, code);
        if (ok) renderer.setMaterialSurface(m_material, m_surface);
        const size_t at = m_log.find("error:");
        m_error = ok ? std::string() : at == std::string::npos ? m_log : m_log.substr(at, m_log.find('\n', at) - at);
    }

    std::string code, error;
    const matgraph::PreviewTexture texture = [&assets](const std::string& path, const std::string& kind) {
        return assets.previewTexture(path, kind == "data" ? 1 : 0);
    };
    if (!m_thread.joinable() && matgraph::generate(graph, "preview", code, error, &texture) && code != m_requested) {
        m_requested = code;
        m_log.clear();
        m_thread = std::thread(&MatPreview::compile, this, std::move(code));
    }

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
}

void MatPreview::render(Renderer& renderer, LightingModel lighting) {
    if (m_pending && m_target) renderer.drawToTarget(m_target, m_frame, m_list, lighting);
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
