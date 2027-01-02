// MkRender window: editor link (play), probe bakes, offscreen rendering, thumbnails, the frame.
#include "AppShared.h"
#include "Lights.h"
#include "Model.h" // buildMips

#include <mkcontract/Files.h>
#include <stb_image.h>

namespace mkrender::tool {
namespace {
std::string jsonValue(const std::string& json, const char* key) { // flat JSON: the text after "key": up to , or }
    const std::string k = std::string("\"") + key + "\":";
    size_t at = json.find(k);
    if (at == std::string::npos) return {};
    at += k.size();
    if (at < json.size() && json[at] == '"') {
        const size_t end = json.find('"', at + 1);
        return end == std::string::npos ? std::string() : json.substr(at + 1, end - at - 1);
    }
    const size_t end = json.find_first_of(",}", at);
    return json.substr(at, end == std::string::npos ? std::string::npos : end - at);
}
} // namespace

bool processAlive(u32 pid); // Process.cpp

void App::pollLink() {
    if (m_project.empty() || m_time < m_linkPollAt) return;
    m_linkPollAt = m_time + 1.0;
    const bool was = m_linkFound;
    m_linkFound = false;
    for (const mkcontract::live::Instance& in : mkcontract::live::findInstances(m_project)) {
        if (in.kind != "editor" || m_linkDead.count(in.pid) || !processAlive(in.pid)) continue; // a crashed editor's file stays behind
        const mkcontract::live::HttpResult r = mkcontract::live::request(in, "GET", "scene/state");
        if (r.status != 200) { // gone, or an editor without the scene service: not asked again (one that is still starting is)
            if (m_playStart < 0.0) m_linkDead.insert(in.pid);
            continue;
        }
        m_editor = in;
        m_linkFound = true;
        m_linkMode = jsonValue(r.body, "mode");
        m_linkScene = jsonValue(r.body, "scene");
        m_linkGame = jsonValue(r.body, "game") == "true";
        m_linkDirty = jsonValue(r.body, "dirty") == "true";
        break;
    }
    if (m_linkFound != was) say(m_linkFound ? trn("MkEditor found (pid %u): F5 plays the saved scene there") : trn("MkEditor link lost"), static_cast<unsigned>(m_editor.pid));
    checkPlayStart();
    if (m_linkFound && linkPlayWhenReady && m_linkGame) {
        linkPlayWhenReady = false;
        m_playStart = -1.0;
        linkPlay(false);
    }
}

bool App::linkPost(const char* path, const std::string& body) {
    if (!m_linkFound) {
        say(trn("No MkEditor is running for this project (open the project in the editor)"));
        return false;
    }
    const mkcontract::live::HttpResult r = mkcontract::live::request(m_editor, "POST", path, body, 2000);
    if (r.status == 200) {
        m_linkPollAt = 0.0; // refresh the state soon
        return true;
    }
    const std::string error = jsonValue(r.body, "error");
    log(std::string("Editor: ") + (r.status == 0 ? "no answer" : error.empty() ? "error " + std::to_string(r.status) : error));
    return false;
}

void App::linkPlay(bool fromHere) {
    if (m_path.empty()) {
        say(trn("Save the scene into the project first: the editor plays the saved file"));
        return;
    }
    if (dirty() && !save()) return;
    const std::string file = m_assets.relative(m_path);
    std::string body = "file=" + mkcontract::live::urlEncode(file);
    if (fromHere) {
        const Vec3 eye = cameraEye();
        body += "&from=1&x=" + floatText(eye.x) + "&y=" + floatText(eye.y) + "&z=" + floatText(eye.z) + "&yaw=" + floatText(m_yaw) +
                "&spawn=" + std::to_string(m_selected);
    }
    if (linkPost("scene/play", body)) say(fromHere ? trn("Editor plays %s from this camera") : trn("Editor plays %s"), std::string(file).c_str());
}

void App::linkStop() {
    if (linkPost("scene/stop", "")) say(trn("Editor: stop"));
}

void App::linkLook(u32 cameraId, const std::string& cutscene) {
    if (m_path.empty()) return;
    if (dirty() && !save()) return;
    std::string body = "file=" + mkcontract::live::urlEncode(m_assets.relative(m_path));
    body += cutscene.empty() ? "&camera=" + std::to_string(cameraId) : "&cutscene=" + mkcontract::live::urlEncode(cutscene);
    if (linkPost("scene/look", body)) if (cutscene.empty()) say(trn("Editor looks through camera %u"), static_cast<unsigned>(cameraId));
        else say(trn("Editor previews cutscene %s"), cutscene.c_str());
}

void App::drawLinkMenu() {
    if (!ImGui::BeginMenu(tr("Editor"))) return;
    if (m_project.empty()) ImGui::TextDisabled(tr("Open a project: MkRender looks for its running MkEditor"));
    else if (!m_linkFound) ImGui::TextDisabled(tr("No MkEditor running for this project"));
    else {
        ImGui::TextDisabled(tr("Editor (pid %u): %s, %s%s"), m_editor.pid, m_linkMode == "play" ? tr("playing") : tr("editing"),
                            m_linkScene.empty() ? tr("no scene") : m_linkScene.c_str(), m_linkDirty ? tr(" (unsaved there)") : "");
        if (!m_linkGame) ImGui::TextDisabled(tr("Its game code isn't loaded yet (build it in the editor)"));
    }
    m_shell.commands.menuItem("Play in editor");
    m_shell.commands.menuItem("Play from here");
    ImGui::SetItemTooltip(tr("Solo play from this camera (or from the selected spawn point)"));
    m_shell.commands.menuItem("Stop");
    ImGui::Separator();
    const Entity* e = m_scene.find(m_selected);
    if (ImGui::MenuItem(tr("Look through selected camera"), nullptr, false, m_linkFound && e && e->is(kKindCamera) && m_linkMode != "play")) linkLook(e->id);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    ImGui::InputTextWithHint("##cutscene", tr("cutscene name"), m_cutsceneName, sizeof(m_cutsceneName));
    ImGui::SameLine();
    if (iconButton(kIconPlay, tr("Preview cutscene")) && m_cutsceneName[0] && m_linkFound) linkLook(0, m_cutsceneName);
    if (ImGui::MenuItem(tr("End preview"), nullptr, false, m_linkFound && m_linkMode != "play")) linkStop();
    ImGui::SetItemTooltip(tr("The editor plays and previews the saved scene file; MkRender saves first."));
    ImGui::EndMenu();
}

// ---------------------------------------------------------------- Probes and grading

void App::bakeProbes(u32 onlyId) {
    m_probeQueue.clear();
    m_probeFace = 0;
    m_probeCapturePending = false;
    if (m_project.empty()) {
        say(trn("Open a project first: probes are written to its assets/probes"));
        return;
    }
    for (const Entity& e : m_scene.entities)
        if (e.is(kKindProbe) && (!onlyId || e.id == onlyId)) m_probeQueue.push_back(e.id);
    if (m_probeQueue.empty()) say(trn("No reflection probes to bake"));
    else say(trn("Baking %u reflection probe(s)"), static_cast<unsigned>(m_probeQueue.size()));
    m_bakeStart = m_time;
}

void App::fillScene(DrawList& list, bool highlight, bool fullDetail) {
    const std::vector<u32> selection = m_selection;
    const u32 selected = m_selected;
    if (!highlight) {
        m_selection.clear();
        m_selected = 0;
    }
    m_fullDetail = fullDetail;
    addScene(list);
    m_fullDetail = false;
    m_selection = selection;
    m_selected = selected;
}

void App::finishProbeFace() {
    m_probeCapturePending = false;
    const u32 size = m_probeSize;
    m_probeFaces.resize(static_cast<size_t>(size) * size * 18);
    if (m_probeCapture.width == size && m_probeCapture.height == size) { // sRGB 8-bit -> linear
        f32* dst = &m_probeFaces[static_cast<size_t>(m_probeFace) * size * size * 3];
        for (size_t i = 0; i < static_cast<size_t>(size) * size; ++i)
            for (u32 c = 0; c < 3; ++c) {
                const f32 v = static_cast<f32>(m_probeCapture.rgba[i * 4 + c]) / 255.0f;
                dst[i * 3 + c] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
            }
    }
    if (++m_probeFace < 6) return;
    m_probeFace = 0;
    const u32 id = m_probeQueue.front();
    m_probeQueue.erase(m_probeQueue.begin());
    Entity* e = m_scene.find(id);
    if (!e) return;
    ProbeMap probe;
    bakeProbe(m_probeFaces.data(), size, probe);
    const std::string rel = "probes/" + sceneStem() + "_" + std::to_string(id) + ".mkprobe"; // scene::probeFileFor
    const std::string file = m_assets.resolve(rel);
    std::error_code ec;
    std::filesystem::create_directories(pathOf(file).parent_path(), ec);
    std::ofstream out(pathOf(file), std::ios::binary | std::ios::trunc);
    const std::string bytes = probeFileBytes(probe);
    if (!out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
        say(trn("Cannot write %s"), file.c_str());
        return;
    }
    out.close();
    if (e->field("bake") != rel) m_edit.setField(e->id, "bake", rel);
    say(trn("Baked reflection probe %s (%u, %u mips)"), rel.c_str(), static_cast<unsigned>(probe.size), static_cast<unsigned>(probe.mips));
}

void App::finishGradingCapture() {
    m_gradeCapturePending = false;
    const std::filesystem::path folder = pathOf(m_project) / "art" / "grading";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    const std::string png = utf8Of(folder / (sceneStem() + ".png")), cube = utf8Of(folder / "neutral.cube");
    if (!std::filesystem::exists(pathOf(cube), ec)) {
        std::ofstream out(pathOf(cube), std::ios::binary);
        out << neutralCubeLut(kLutSize);
    }
    SDL_Surface* surface = m_gradeCapture.width ? SDL_CreateSurfaceFrom(static_cast<int>(m_gradeCapture.width), static_cast<int>(m_gradeCapture.height),
                                                                      SDL_PIXELFORMAT_RGBA32, m_gradeCapture.rgba.data(),
                                                                      static_cast<int>(m_gradeCapture.width * 4))
                                                : nullptr;
    const bool ok = surface && SDL_SavePNG(surface, png.c_str());
    SDL_DestroySurface(surface);
    if (ok) say(trn("Grading capture saved: %s (grade it with %s, export a .cube to assets/lut)"), png.c_str(), cube.c_str());
    else say(trn("Cannot write %s"), png.c_str());
}

void App::renderOffscreen() {
    Renderer& r = *m_renderer;
    m_matGraph.render(r, m_lighting);
    if (!m_thumbNext.empty()) {
        Thumb& t = m_thumbs[m_thumbNext];
        if (!t.target) t.target = r.createRenderTarget(kThumbSize, kThumbSize);
        if (t.target) {
            r.drawToTarget(t.target, m_thumbFrame, m_thumbList, m_thumbLighting);
            t.drawn = true;
        }
        m_thumbNext.clear();
    }
    if (m_sheetPending) {
        if (!m_sheetTarget) m_sheetTarget = r.createRenderTarget(kSheetSize, kSheetSize);
        if (m_sheetTarget) r.drawToTarget(m_sheetTarget, m_sheetFrame, m_sheetList, LightingModel::Unlit);
        m_sheetPending = false;
    }
    if (m_lookPending) {
        if (!m_lookTarget) m_lookTarget = r.createRenderTarget(kLookSize, kLookSize);
        if (m_lookTarget) r.drawToTarget(m_lookTarget, m_lookFrame, m_lookList, m_lookDrawLighting);
        if (m_lookCompare && m_lookDrawA) {
            if (!m_lookTargetA) m_lookTargetA = r.createRenderTarget(kLookSize, kLookSize);
            if (m_lookTargetA) r.drawToTarget(m_lookTargetA, m_lookFrameA, m_lookList, m_lookLightingA);
            m_lookDrawA = false;
        }
        m_lookPending = false;
    }
    if (m_sideDraw >= 0) {
        SidePicture& side = m_sides[m_sideDraw];
        if (!side.target) side.target = r.createRenderTarget(kSideSize, kSideSize);
        if (side.target) {
            r.drawToTarget(side.target, m_sideFrame, m_sideList, m_lighting);
            side.drawn = true;
        }
        m_sideDraw = -1;
    }
    if (m_camWanted) {
        if (!m_camTarget) m_camTarget = r.createRenderTarget(kCameraPreviewWidth, kCameraPreviewHeight);
        if (m_camTarget) {
            r.drawToTarget(m_camTarget, m_camFrame, m_camList, m_lighting);
            m_camDrawn = true;
        }
        m_camWanted = false;
    }
    if (!m_probeQueue.empty() && m_bakeListReady) {
        const Entity* e = m_scene.find(m_probeQueue.front());
        if (!e) {
            m_probeQueue.erase(m_probeQueue.begin());
            m_probeFace = 0;
            return;
        }
        if (!m_probeTarget || m_probeTargetSize != m_probeSize) { // a new size makes a new target (the renderer keeps the old one)
            m_probeTarget = r.createRenderTarget(m_probeSize, m_probeSize);
            m_probeTargetSize = m_probeSize;
        }
        const Vec3 eye = worldTransform(m_scene, *e).position, forward = cubeFaceForward(m_probeFace);
        FrameParams frame = frameParams(false);
        frame.viewport = {0.0f, 0.0f, static_cast<f32>(m_probeSize), static_cast<f32>(m_probeSize)};
        frame.viewProj = lookAtLH(eye, eye + forward, cubeFaceUp(m_probeFace)) * perspectiveReversedZ(3.14159265f * 0.5f, 1.0f, 0.05f, 2000.0f);
        frame.cameraPos = eye;
        frame.cameraForward = forward;
        frame.debugView = DebugView::None; // a bake is the lit scene whatever the view shows
        frame.probes = nullptr; // other probes' old images don't mix in
        frame.probeCount = 0;
        frame.post.toneMapping = false; // reflections stay linear (tone mapping happens once on the screen that receives them)
        r.drawToTarget(m_probeTarget, frame, m_bakeList, m_lighting);
        r.captureTarget(m_probeTarget, &m_probeCapture);
        m_probeCapturePending = true;
        return; // one target capture per frame
    }
    if (m_gradeRequested && m_bakeListReady && m_time > 0.25) {
        m_gradeRequested = false;
        const u32 w = std::max(64u, static_cast<u32>(m_view.width)), h = std::max(64u, static_cast<u32>(m_view.height));
        if (!m_gradeTarget || m_gradeSize[0] != w || m_gradeSize[1] != h) {
            m_gradeTarget = r.createRenderTarget(w, h);
            m_gradeSize[0] = w;
            m_gradeSize[1] = h;
        }
        FrameParams frame = frameParams();
        frame.viewport = {0.0f, 0.0f, static_cast<f32>(w), static_cast<f32>(h)};
        frame.post.lut = 0; // the image before grading (up to tone mapping)
        frame.debugView = DebugView::None;
        r.drawToTarget(m_gradeTarget, frame, m_bakeList, m_lighting);
        r.captureTarget(m_gradeTarget, &m_gradeCapture);
        m_gradeCapturePending = true;
    }
}

void App::fill(DrawList& list) {
    m_assets.refreshSplatTextures(); // before the frame begins
    // Offscreen captures read back at the last endFrame
    if (m_probeCapturePending) finishProbeFace();
    if (m_gradeCapturePending) finishGradingCapture();
    // Sky HDRI, LUT, reflection probes
    const Environment& env = m_scene.environment;
    m_environmentId = 0;
    if (!env.hdri.empty()) {
        const GpuEntry& g = m_assets.environment(env.hdri);
        m_environmentId = g.id;
        if (!g.error.empty()) reportProblem("Sky HDRI " + env.hdri + ": " + g.error);
    }
    m_lutId = 0;
    const std::string lut = env.postValue("lut");
    if (!lut.empty()) {
        const GpuEntry& g = m_assets.lut(lut);
        m_lutId = g.id;
        if (!g.error.empty()) reportProblem("LUT " + lut + ": " + g.error);
    }
    m_probeList.clear();
    for (const Entity& e : m_scene.entities) {
        if (!e.is(kKindProbe) || e.field("bake").empty()) continue;
        const GpuEntry& g = m_assets.probe(e.field("bake"));
        if (!g.id) continue; // not baked yet: the sky reflection is used
        const Transform w = worldTransform(m_scene, e);
        m_probeList.push_back({w.position, Vec3{std::fabs(w.scale.x), std::fabs(w.scale.y), std::fabs(w.scale.z)} * 0.5f, g.id});
    }
    if (prepareCapture()) fillScene(list, false, false); // a picture: without the selection highlight
    else addScene(list);
    if (m_showThumbs || m_showLibrary || (m_brushOn && m_brush == kBrushPaintLayer)) prepareThumbnail();
    prepareSheet();
    prepareLookDev(m_lastDt);
    prepareSideViews();
    prepareCameraPreview();
    // Probe faces and the grading capture draw the scene without selection highlight
    m_bakeListReady = false;
    const bool grade = m_gradeRequested && m_time > 0.25; // after the first frames, when the dock layout gives the view its size
    if (!m_probeQueue.empty() || grade) {
        if (!m_probeQueue.empty() && m_probeFace == 0) {
            f32 size = 128.0f; // project setting probeSize, a power of two 16..512 (mips halve)
            parseFloat(projectSetting("probeSize"), size);
            m_probeSize = 16;
            while (m_probeSize * 2 <= static_cast<u32>(std::clamp(size, 16.0f, 512.0f))) m_probeSize *= 2;
        }
        m_bakeList.clear();
        m_noParticles = !m_probeQueue.empty();
        fillScene(m_bakeList, false, !m_probeQueue.empty());
        m_noParticles = false;
        m_bakeListReady = true;
    }
}

// ---------------------------------------------------------------- Thumbnails

namespace {
constexpr size_t kThumbLimit = 512; // targets aren't deleted: a cap for very big projects
long long thumbFileTime(const std::string& path) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(std::filesystem::path(std::u8string(path.begin(), path.end())), ec);
    return ec ? -1 : static_cast<long long>(t.time_since_epoch().count());
}
} // namespace

u64 App::projectIcon(const mkcontract::ProjectInfo& project) {
    const std::string file = mkcontract::projectIconFile(project);
    const std::string key = file.empty() ? std::string() : project.directory;
    if (const auto found = m_projectIcons.find(key); found != m_projectIcons.end()) return found->second;
    std::string bytes;
    if (file.empty()) {
        const mkkit::PngBytes logo = mkkit::projectLogoPng();
        bytes.assign(reinterpret_cast<const char*>(logo.data), logo.size);
    } else {
        mkcontract::readFile(file, bytes);
    }
    u64& id = m_projectIcons[key]; // 0 when it can't be read: the letter tile
    int w = 0, h = 0, comp = 0;
    stbi_uc* pixels = bytes.empty() ? nullptr : stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!pixels) return 0;
    TextureImage image;
    image.width = static_cast<u32>(w);
    image.height = static_cast<u32>(h);
    image.rgba.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
    stbi_image_free(pixels);
    mkrhi::TextureInit init;
    const std::vector<u8> mips = buildMips(image, init.mipLevels);
    init.width = image.width;
    init.height = image.height;
    init.format = mkrhi::Format::Rgba8Unorm; // ImGui draws in the window's sRGB values
    init.data = mips.data();
    id = mkrhi::imguiTextureId(m_renderer->device(), m_renderer->device().createTexture(init));
    return id;
}

u64 App::thumbnail(const std::string& path) {
    auto it = m_thumbs.find(path);
    if (it == m_thumbs.end()) {
        if (m_thumbs.size() < kThumbLimit) m_thumbs.emplace(path, Thumb{});
        return 0;
    }
    Thumb& t = it->second;
    if (m_time - t.checked >= 1.0) { // redrawn after the file changes
        t.checked = m_time;
        const std::string model = materialFile(path); // a material's picture follows its model file
        long long time = thumbFileTime(m_assets.resolve(model.empty() ? path : model));
        if (isMaterialInstance(path)) // and an instance's also its base material's model
            time ^= thumbFileTime(m_assets.resolve(materialFile(m_assets.instanceBase(path)))) * 31;
        if (time != t.fileTime) {
            t.fileTime = time;
            t.drawn = false;
        }
    }
    if (!t.target || !t.drawn) return 0;
    const mkrhi::Texture texture = m_renderer->renderTargetTexture(t.target);
    return texture ? mkrhi::imguiTextureId(m_renderer->device(), texture) : 0;
}

// The editor's AssetThumbnails look: grey studio light, the model standing at the origin seen from the front-right
void App::prepareThumbnail() {
    m_thumbNext.clear();
    for (auto& [path, t] : m_thumbs) {
        if (t.drawn) continue;
        m_thumbList.clear();
        FrameParams& frame = m_thumbFrame;
        frame = FrameParams{};
        frame.viewport = {0.0f, 0.0f, static_cast<f32>(kThumbSize), static_cast<f32>(kThumbSize)};
        frame.sunDirection = {0.45f, 0.75f, -0.5f};
        frame.sunColor = {1.0f, 1.0f, 1.0f};
        frame.skyColor = {0.32f, 0.32f, 0.34f};
        frame.groundColor = {0.16f, 0.16f, 0.16f};
        frame.fogColor = {0.16f, 0.17f, 0.19f};
        frame.fogDensity = 0.0f;
        constexpr f32 kFovY = 30.0f * kDeg;
        std::string materialName;
        const std::string materialModel = materialFile(path, &materialName);
        const bool image = path.size() > 4 && lower(path.substr(path.size() - 4)) == ".png";
        const bool instanced = isMaterialInstance(path);
        if (!materialModel.empty() || instanced) { // a ball of that material
            u32 material = 0;
            if (instanced) {
                material = m_assets.instanceMaterial(path);
            } else {
                const ModelEntry& m = m_assets.model(materialModel);
                const auto found = std::find(m.materialNames.begin(), m.materialNames.end(), materialName);
                if (m.ok && found != m.materialNames.end()) material = m.materialIds[static_cast<size_t>(found - m.materialNames.begin())];
            }
            if (material) {
                const auto [ball, added] = m_materialBalls.try_emplace(material, kNoMesh);
                if (added) ball->second = m_renderer->createMesh(makeSphere(0.5f, 48, 32, static_cast<u16>(material)));
                m_thumbList.add(ball->second, InstanceData{});
            }
            const f32 distance = 0.5f / std::sin(kFovY * 0.5f) * 1.08f;
            const Vec3 eye{0.0f, 0.0f, -distance};
            frame.viewProj = lookAtLH(eye, {0, 0, 0}, {0, 1, 0}) * perspectiveReversedZ(kFovY, 1.0f, 0.05f, distance * 4.0f);
            frame.cameraPos = eye;
            frame.cameraForward = {0, 0, 1};
            m_thumbLighting = LightingModel::Pbr;
        } else if (image) { // a 1 m quad seen straight on
            const SpriteEntry& s = m_assets.sprite(path, 1, 1, 0, 0.5f, 0.5f, false, false);
            if (s.mesh != kNoMesh) {
                const f32 aspect = s.cellHeight ? static_cast<f32>(s.cellWidth) / static_cast<f32>(s.cellHeight) : 1.0f;
                InstanceData inst;
                inst.scale = aspect >= 1.0f ? Vec3{1.0f, 1.0f / aspect, 1.0f} : Vec3{aspect, 1.0f, 1.0f};
                m_thumbList.add(s.mesh, inst);
            }
            const f32 distance = 0.5f / std::tan(kFovY * 0.5f) * 1.08f;
            const Vec3 eye{0.0f, 0.0f, -distance};
            frame.viewProj = lookAtLH(eye, {0, 0, 0}, {0, 1, 0}) * perspectiveReversedZ(kFovY, 1.0f, 0.05f, distance * 4.0f);
            frame.cameraPos = eye;
            frame.cameraForward = {0, 0, 1};
            m_thumbLighting = LightingModel::Unlit;
        } else {
            const ModelEntry& m = m_assets.model(path);
            const Vec3 lo = m.ok ? m.boundsMin : Vec3{-0.5f, 0.0f, -0.5f}, hi = m.ok ? m.boundsMax : Vec3{0.5f, 1.0f, 0.5f};
            const Vec3 size = hi - lo;
            const f32 radius = std::max(0.5f * length(size), 0.05f);
            const Vec3 center{0.0f, 0.5f * size.y, 0.0f};
            const f32 distance = radius / std::sin(kFovY * 0.5f) * 1.1f;
            const Vec3 eye = center + normalize(Vec3{0.6f, 0.45f, -1.0f}) * distance;
            frame.viewProj = lookAtLH(eye, center, {0, 1, 0}) * perspectiveReversedZ(kFovY, 1.0f, distance * 0.02f, distance * 4.0f);
            frame.cameraPos = eye;
            frame.cameraForward = normalize(center - eye);
            if (m.ok) {
                InstanceData inst;
                inst.position = {-(lo.x + hi.x) * 0.5f, -lo.y, -(lo.z + hi.z) * 0.5f};
                if (m.skinned()) {
                    restPose(m.skeleton, m_pose);
                    skinPalette(m.skeleton, m_pose, m_palette);
                    m_thumbList.addSkinned(m.mesh, inst, m_palette.data(), static_cast<u32>(m_palette.size()));
                } else {
                    m_thumbList.add(m.mesh, inst);
                }
            }
            m_thumbLighting = LightingModel::Pbr;
        }
        m_thumbNext = path;
        return; // one per frame
    }
}

// The "anim" field: "<clip> [offset seconds]", looping (render::addModel); no clip = rest pose
const std::vector<BoneMatrix>& App::posePalette(const Entity& e, const ModelEntry& model) {
    if (animShownPose(e, model, m_pose)) { // the Animation window shows its own moment
        skinPalette(model.skeleton, m_pose, m_palette);
        return m_palette;
    }
    const std::string anim = e.field("anim");
    const size_t space = anim.find(' ');
    const AnimationClip* clip = anim.empty() ? nullptr : findClip(model.clips, anim.substr(0, space));
    if (clip) {
        const f64 offset = space == std::string::npos ? 0.0 : std::atof(anim.c_str() + space + 1);
        samplePose(model.skeleton, *clip, static_cast<f32>(std::fmod((m_playAnims ? m_time : 0.0) + offset, 4096.0)), true, m_pose);
    } else {
        restPose(model.skeleton, m_pose);
    }
    skinPalette(model.skeleton, m_pose, m_palette);
    return m_palette;
}

MeshId App::modelMesh(const ModelEntry& model, Vec3 at, Vec3 scale, bool keep, u32& lod) const {
    lod = 0;
    if (m_fullDetail) return model.mesh;
    const f32 radius = length(model.boundsMax - model.boundsMin) * 0.5f * std::max({std::fabs(scale.x), std::fabs(scale.y), std::fabs(scale.z)});
    const f32 cull = !m_gameLook || keep                         ? 0.0f
                     : model.folder == ModelFolder::Characters  ? m_look.cullCharactersSize
                     : model.folder == ModelFolder::Environment ? m_look.cullEnvironmentSize
                                                                : m_look.cullPropsSize;
    const int level = pickLod(radius, length(at - cameraEye()), static_cast<u32>(model.lods.size()), cull);
    if (level < 0) return kNoMesh;
    lod = static_cast<u32>(level);
    return model.lods[lod];
}

void App::addScene(DrawList& list) {
    m_lights.clear();
    m_postAreas.clear();
    m_giVolumes.clear();
    m_waters.clear();
    m_waterSheets.clear();
    const Vec3 eye = cameraEye();
    const bool lodColors = m_debugView == DebugView::Lod;
    std::vector<std::pair<int, Decal>> decals;
    for (const Entity& e : m_scene.entities) {
        if (isHidden(e)) continue;
        Transform w = worldTransform(m_scene, e);
        const StageTrack* staged = cutTrack(e);
        if (staged && (!stageVisible(*staged, m_cut.time) || !trackPlace(*staged, w))) continue;
        if (e.is(kKindSprite)) {
            f32 px = 0.5f, py = 0.5f;
            parseFloat(e.field("pivotX"), px);
            parseFloat(e.field("pivotY"), py);
            const SpriteSheet sheet = spriteSheet(e);
            if (sheet.image.empty()) continue;
            const SpriteEntry& s = m_assets.sprite(sheet.image, sheet.columns, sheet.rows, sheet.cell, px, py,
                                                   e.field("flipX") == "true", e.field("flipY") == "true");
            if (s.mesh == kNoMesh) {
                if (std::find(m_modelProblems.begin(), m_modelProblems.end(), s.error) == m_modelProblems.end()) {
                    m_modelProblems.push_back(s.error);
                    log("Sprite " + e.name + ": " + s.error);
                }
                continue;
            }
            const Vec3 k = spriteSize(e);
            InstanceData inst;
            inst.color = e.color;
            inst.flags = isSelected(e.id) ? kInstanceHighlight : 0u;
            inst.position = w.position;
            inst.rotation = w.rotation;
            inst.scale = {w.scale.x * k.x, w.scale.y * k.y, 1.0f};
            list.add(s.mesh, inst);
            continue;
        }
        if (e.is(kKindTilemap)) { // one sprite quad per painted cell (the game draws the same cells, render::addTilemap)
            const std::string image = e.field("image");
            if (image.empty()) continue;
            const TileGrid g = tileGrid(e);
            const std::vector<int> tiles = parseTileCells(e.field("cells"), g.width, g.height);
            for (int r = 0; r < g.height; ++r) {
                for (int c = 0; c < g.width; ++c) {
                    const int tile = tiles[static_cast<size_t>(r) * static_cast<size_t>(g.width) + static_cast<size_t>(c)];
                    if (tile < 0) continue;
                    const SpriteEntry& s = m_assets.sprite(image, g.columns, g.rows, tile, 0.0f, 0.0f, false, false);
                    if (s.mesh == kNoMesh) {
                        if (std::find(m_modelProblems.begin(), m_modelProblems.end(), s.error) == m_modelProblems.end()) {
                            m_modelProblems.push_back(s.error);
                            log("Tilemap " + e.name + ": " + s.error);
                        }
                        goto nextEntity;
                    }
                    InstanceData inst;
                    inst.color = e.color;
                    inst.flags = isSelected(e.id) ? kInstanceHighlight : 0u;
                    inst.position = {w.position.x + static_cast<f32>(c) * g.cellSize, w.position.y + static_cast<f32>(g.height - 1 - r) * g.cellSize, w.position.z};
                    inst.scale = {g.cellSize, g.cellSize, 1.0f};
                    list.add(s.mesh, inst);
                }
            }
        nextEntity:
            continue;
        }
        if (e.is(kKindScatter)) {
            const std::string model = e.field("model"), file = e.field("file");
            if (model.empty() || file.empty()) continue;
            const std::string material = e.field("material");
            const ModelEntry& m = m_assets.model(model, material);
            if (const std::string problem = m_assets.materialError(model, material); !problem.empty()) reportProblem("Scatter " + e.name + ": " + problem);
            const ScatterEntry& sc = m_assets.scatter(file);
            if (!m.ok || !sc.error.empty()) {
                const std::string problem = !m.ok ? model + ": " + m.error : sc.error;
                if (std::find(m_modelProblems.begin(), m_modelProblems.end(), problem) == m_modelProblems.end()) {
                    m_modelProblems.push_back(problem);
                    log("Scatter " + e.name + ": " + problem);
                }
                continue;
            }
            f32 drawDistance = 120.0f; // engine scene::ScatterFields
            parseFloat(e.field("drawDistance"), drawDistance);
            const bool everywhere = m_fullDetail || !m_gameLook;
            for (const ScatterItem& item : sc.items) {
                if (!everywhere && !scatterDrawn(item.position, eye, drawDistance)) continue;
                InstanceData inst;
                inst.position = item.position;
                inst.rotation = axisAngle({0, 1, 0}, item.yaw);
                inst.scale = {item.scale, item.scale, item.scale};
                inst.color = 0xFFFFFFFF;
                u32 lod = 0;
                const MeshId mesh = modelMesh(m, inst.position, inst.scale, false, lod);
                if (mesh == kNoMesh) continue;
                if (lodColors) inst.flags |= lod << kInstanceLodShift;
                list.add(mesh, inst);
            }
            continue;
        }
        if (e.is(kKindPointLight)) {
            PointLight l;
            if (!lightOf(m_scene, e, l, [this](const std::string& image) {
                    const u32 cookie = m_assets.picture(image);
                    if (!cookie) reportProblem("Light cookie " + image + ": cannot read it");
                    return cookie;
                }))
                continue;
            m_lights.push_back(l);
            continue;
        }
        if (e.is(kKindDecal)) {
            Decal decal;
            int order = 0;
            if (decalOf(m_scene, e, eye, decal, order, [this](const std::string& image) {
                    const u32 picture = m_assets.decalPicture(image);
                    if (!picture) reportProblem("Decal " + image + ": cannot read it");
                    return picture;
                }))
                decals.push_back({order, decal});
        }
        if (e.is(kKindGiVolume)) {
            f32 intensity = 1.0f;
            parseFloat(e.field("intensity"), intensity);
            m_giVolumes.push_back({w.position, Vec3{std::fabs(w.scale.x), std::fabs(w.scale.y), std::fabs(w.scale.z)} * 0.5f, intensity});
        }
        if (e.is(kKindPostArea)) m_postAreas.push_back(postAreaOf(m_scene, e));
        if (e.is(kKindOccluder)) { // as the game has it: a box larger than its wall makes things vanish here too
            InstanceData box;
            box.position = w.position, box.rotation = w.rotation, box.scale = w.scale;
            list.addOccluder(box);
        }
        if (e.is(kKindWater)) {
            const Vec3 half = Vec3{std::fabs(w.scale.x), std::fabs(w.scale.y), std::fabs(w.scale.z)} * 0.5f;
            WaterArea area;
            area.min = w.position - half;
            area.max = w.position + half;
            parseVec3(e.field("flow"), area.flow);
            WaterSheet sheet;
            if (waterSheetOf(m_scene, e, sheet)) m_waterSheets.push_back(sheet);
            else if (m_waters.size() < kMaxWaterAreas) m_waters.push_back(area);
        }
        if (isMarker(e) || isArea(e) || e.is(kKindScatter) || e.is(kKindSprite) || e.is(kKindTilemap)) continue;
        // Collision only (a solid box with no model and alpha 0): the game doesn't draw it, and drawn here it was a filled wall in the
        // way of the looks it stands behind. Shown when selected, so it can still be found and moved
        if (e.is(kKindSolid) && e.model.empty() && (e.color >> 24) == 0 && !isSelected(e.id)) continue;
        InstanceData inst;
        inst.color = e.color;
        inst.flags = e.flags & ~kInstanceHighlight;
        // A model and the ground show their true colors while selected (the box marks them); a plain box is tinted
        if (isSelected(e.id) && e.model.empty() && !e.is(kKindTerrain)) inst.flags |= kInstanceHighlight;
        if (e.is(kKindTerrain)) {
            const TerrainView& t = m_assets.terrain(e.id, e.field("heightmap"), w.scale, terrainLook(e));
            if (!t.error.empty()) reportProblem("Terrain " + e.name + ": " + t.error);
            inst.position = w.position;
            if (!t.map) continue;
            // Far chunks are simpler, as in the game (never in a probe's picture); those under the brush stay as picked
            const u32 n = terrainChunks(*t.map);
            const bool brushed = m_brushHit && e.id == m_selected && brushActive();
            const f32 cellX = w.scale.x / static_cast<f32>(t.map->size - 1), cellZ = w.scale.z / static_cast<f32>(t.map->size - 1);
            for (u32 chunk = 0; chunk < t.chunks.size(); ++chunk) {
                const u32 cx = chunk % n, cz = chunk / n;
                u32 lod = m_fullDetail || t.holed[chunk] ? 0u : pickTerrainLod(eye, w.position, w.scale, t.map->size, cx, cz);
                if (lod && brushed) { // the brush circle's square against the chunk's
                    const f32 x = m_brushPoint.x - (w.position.x - w.scale.x * 0.5f), z = m_brushPoint.z - (w.position.z - w.scale.z * 0.5f);
                    const f32 wx = cellX * kTerrainChunkCells, wz = cellZ * kTerrainChunkCells;
                    if (x + m_brushRadius >= static_cast<f32>(cx) * wx && x - m_brushRadius <= static_cast<f32>(cx + 1) * wx &&
                        z + m_brushRadius >= static_cast<f32>(cz) * wz && z - m_brushRadius <= static_cast<f32>(cz + 1) * wz)
                        lod = 0;
                }
                InstanceData piece = inst;
                if (lodColors) piece.flags |= lod << kInstanceLodShift;
                list.add(m_assets.terrainChunk(e.id, chunk, lod), piece);
            }
            continue;
        }
        MeshId mesh = m_assets.box();
        if (!e.model.empty()) {
            const std::string material = e.field("material");
            const ModelEntry& m = m_assets.model(e.model, material);
            if (const std::string problem = m_assets.materialError(e.model, material); !problem.empty()) reportProblem("Object " + e.name + ": " + problem);
            if (m.ok && staged && (staged->has(StageItem::Kind::Anim) || staged->has(StageItem::Kind::Face))) {
                inst.position = w.position, inst.rotation = w.rotation, inst.scale = w.scale;
                addStagedModel(list, *staged, m, inst);
                continue;
            }
            if (m.ok && m.skinned()) {
                const std::vector<BoneMatrix>& palette = posePalette(e, m);
                inst.position = w.position;
                inst.rotation = w.rotation;
                inst.scale = w.scale;
                list.addSkinned(m.mesh, inst, palette.data(), static_cast<u32>(palette.size()));
                addHeldModel(list, e, m); // m_pose is what was just drawn
                addHeldLines(list, e, m);
                addAttachedTrails(list, e, m);
                continue;
            }
            if (m.ok) {
                u32 lod = 0;
                mesh = modelMesh(m, w.position, w.scale, isSelected(e.id), lod);
                if (mesh == kNoMesh) continue;
                if (lodColors) inst.flags |= lod << kInstanceLodShift;
            } else if (std::find(m_modelProblems.begin(), m_modelProblems.end(), e.model) == m_modelProblems.end()) {
                m_modelProblems.push_back(e.model);
                log("Model " + e.model + ": " + m.error + " (drawn as a box)");
            }
        }
        inst.position = w.position;
        inst.rotation = w.rotation;
        inst.scale = w.scale;
        list.add(mesh, inst);
    }
    if (cutShown()) addActors(list);
    addEffectParticles(list);
    std::stable_sort(decals.begin(), decals.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [order, decal] : decals) list.addDecal(decal);
    m_waterSurfaces.draw(*m_renderer, m_waterSheets, list);
    m_renderer->setDecals(!decals.empty()); // keeps the scene depth, so only when there is something to draw
}

void App::saveScreenshot(const std::string& path, bool withUi) {
    m_hideUiThisFrame = !withUi;
    m_renderer->requestCapture(saveCapture, new CaptureJob{this, path});
}

void App::afterFrame() { m_hideUiThisFrame = false; }

void App::frame(f64 dt) {
    if (!(m_capture.active && m_capture.turntable)) m_time += dt; // a turntable is of one moment
    m_lastDt = dt;
    recordGpuTimes();
    if (m_view2d) m_yaw = m_pitch = 0.0f;
    m_fps = m_fps <= 0.0f ? 60.0f : m_fps * 0.95f + 0.05f / static_cast<f32>(std::max(dt, 1e-4));
    ImGuizmo::BeginFrame();
    syncSelection();
    m_selectionHistory.record(m_selection);
    checkExternalChange();
    stepEffects(static_cast<f32>(dt));
    if (languageOverride.empty()) mkkit::followLanguage(); // MkManager or another Mk tool changed the suite language
    autosave();
    if (!m_project.empty() && fileTime(kindsPath()) != m_kindsTime) reloadKinds();
    pollLook();
    pollLink();
    pollNavBake();
    applyImportChanges();
    m_dirtyNow = dirty();

    const ImGuiID dockspace = ImGui::GetID("MkRenderDock");
    if (!m_layoutDone) {
        m_layoutDone = true;
        const ImGuiWindowSettings* assets = ImGui::FindWindowSettingsByID(ImHashStr("###Assets"));
        const bool assetsDocked = assets && assets->DockId != 0; // layouts saved before the Assets window existed
        if (!ImGui::DockBuilderGetNode(dockspace) || !ImGui::FindWindowSettingsByID(ImHashStr("###Hierarchy")) || !assetsDocked)
            layoutDocks(dockspace);
        // Saved by a run that only showed the start screen: no tab was ever picked, and the last to appear would be in front
        else if (const ImGuiWindowSettings* inspector = ImGui::FindWindowSettingsByID(ImHashStr("###Inspector")); inspector && inspector->DockId)
            if (const ImGuiDockNode* node = ImGui::DockBuilderGetNode(inspector->DockId); node && !node->SelectedTabId) m_frontTabs = 3;
    }
    coeditFrame();
    drawMenu();
    const bool start = showStart();
    if (!start) drawStatusBar(); // before the dock space: it takes its height off the work area
    drawCoeditPopup();
    if (!m_shell.dock.panelMaximized()) drawPeerSelections();
    m_shell.dock.overViewport(dockspace, ImGuiDockNodeFlags_PassthruCentralNode);
    const bool viewCovered = m_shell.dock.panelMaximized(); // by a maximized panel: nothing of the view is drawn over it
    const ImGuiIO& io = ImGui::GetIO();
    if (const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspace)) {
        const f32 s = io.DisplayFramebufferScale.x;
        const bool alone = m_shell.dock.viewMaximized(); // the 3D view over the whole work area, panels hidden
        const ImVec2 pos = alone ? ImGui::GetMainViewport()->WorkPos : central->Pos, size = alone ? ImGui::GetMainViewport()->WorkSize : central->Size;
        m_uiX = pos.x;
        m_uiY = pos.y;
        m_uiW = std::max(1.0f, size.x);
        m_uiH = std::max(1.0f, size.y);
        m_view = {m_uiX * s, m_uiY * s, m_uiW * s, m_uiH * s};
        if (m_shot) m_view = {0.0f, 0.0f, static_cast<f32>(m_renderer->width()), static_cast<f32>(m_renderer->height())};
        m_view.width = std::min(m_view.width, static_cast<f32>(m_renderer->width()) - m_view.x);
        m_view.height = std::min(m_view.height, static_cast<f32>(m_renderer->height()) - m_view.y);
    }
    if (start) {
        drawStart();
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        m_notices.drawToast({vp->WorkPos.x + vp->WorkSize.x - 10.0f, vp->WorkPos.y + vp->WorkSize.y - 10.0f}, iconFont);
        drawSaveDialog();
        return;
    }
    drawHierarchy();
    drawLayers();
    drawHistory();
    drawAssets();
    drawSideViews();
    if (!focusWindow.empty() && m_time > 0.1) {
        m_shell.dock.show(focusWindow.c_str());
        focusWindow.clear();
    }
    drawInspector();
    drawEnvironment();
    drawLights();
    drawComposition();
    drawLookDev();
    drawAnimation();
    drawAnimGraph();
    drawCutscene();
    drawProjectSettings();
    drawCharacter();
    m_matGraph.iconFont = iconFont;
    m_matGraph.draw(*m_renderer, m_assets, m_project, m_time, m_showMatGraph);
    drawProblems();
    drawCompare();
    drawDiff();
    drawNameScene();
    drawMaterialLibrary();
    drawMaterialInstance();
    drawStats();
    drawLog();
    pickFrontTabs();
    drawShaderCosts();
    if (!viewCovered) {
        drawOverlay();
        drawViewMode();
        drawPlayButtons();
        if (!drawAttachGizmo() && !drawStageGizmo()) drawGizmo();
        drawStageOverlay();
        drawFieldHandles();
        drawSpotHandle();
        drawPathHandles();
        drawMeasure();
    }
    viewportInput();
    if (!viewCovered) {
        drawViewportMenu();
        drawCameraPreview();
        drawEmptyView();
    }
    drawAssetRename();
    drawAssetDialogs();
    drawSaveDialog();
    drawCaptureWindow();
    keepUnsaved();
    std::function<void()> baking;
    if (bakingProbes())
        baking = [this] {
            mkkit::jobLine(tr("Baking reflection probes"), m_time - m_bakeStart);
            ImGui::TextDisabled(tr("%u left"), static_cast<u32>(m_probeQueue.size()));
        };
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 corner = viewCovered ? ImVec2(vp->WorkPos.x + vp->WorkSize.x, vp->WorkPos.y + vp->WorkSize.y) : ImVec2(m_uiX + m_uiW, m_uiY + m_uiH);
    m_notices.drawToast({corner.x - 10.0f, corner.y - 10.0f}, iconFont, baking);
    m_edit.verify();
    if (!ImGui::IsAnyItemActive() && !ImGuizmo::IsUsing() && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !m_brushStroke) {
        endEditStep();
        pollPrefabs();
    }
}

} // namespace mkrender::tool
