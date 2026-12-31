// MkRender window: the GPU time graph of Stats, pictures of the view larger than the window and the turntable.
#include "AppShared.h"

namespace mkrender::tool {
namespace {

constexpr int kTurntableMin = 2, kTurntableMax = 360;

// Frame in the text ink, the passes in the categorical order of a palette that stays apart for color blindness, by theme
ImU32 seriesColor(u32 series) {
    static const ImU32 dark[kGpuPassCount] = {IM_COL32(0x33, 0x8c, 0xed, 255), IM_COL32(0xe7, 0x66, 0x24, 255), IM_COL32(0x00, 0xa8, 0x88, 255),
                                              IM_COL32(0xd2, 0x8e, 0x05, 255), IM_COL32(0xe2, 0x4d, 0x8b, 255), IM_COL32(0x0a, 0xac, 0x23, 255)};
    static const ImU32 light[kGpuPassCount] = {IM_COL32(0x25, 0x7d, 0xe0, 255), IM_COL32(0xf4, 0x72, 0x30, 255), IM_COL32(0x00, 0xb8, 0x94, 255),
                                               IM_COL32(0xf2, 0xa6, 0x00, 255), IM_COL32(0xee, 0x7f, 0xac, 255), IM_COL32(0x00, 0x8a, 0x17, 255)};
    if (series == 0) return ImGui::GetColorU32(ImGuiCol_Text);
    const ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    return (bg.x + bg.y + bg.z < 1.5f ? dark : light)[series - 1];
}

const char* seriesName(u32 series) {
    switch (series) {
    case 0: return tr("Whole frame");
    case 1: return tr("Opaque");
    case 2: return tr("Shadows");
    case 3: return tr("Post");
    case 4: return tr("Effects"); // particles, sprites, decals
    case 5: return tr("UI");
    default: return tr("Light cull"); // and volumetric fog
    }
}

bool savePng(const std::string& path, std::vector<u8>& rgba, u32 width, u32 height) {
    SDL_Surface* surface = SDL_CreateSurfaceFrom(static_cast<int>(width), static_cast<int>(height), SDL_PIXELFORMAT_RGBA32, rgba.data(),
                                                 static_cast<int>(width * 4));
    const bool ok = surface && SDL_SavePNG(surface, path.c_str());
    SDL_DestroySurface(surface);
    return ok;
}

} // namespace

// ---------------------------------------------------------------- GPU times over time

void App::recordGpuTimes() {
    const RenderStats& s = m_renderer->stats();
    // The frames of a picture are far slower than the rest (a larger target, waiting for the GPU): not part of the graph
    if (m_capture.active) return;
    if (m_gpuSkip) --m_gpuSkip;
    else if (s.gpuValid && !m_gpuPaused) m_gpuHistory.push(s.gpuFrameMs, s.gpuPassMs);
}

void App::drawGpuGraph() {
    if (!m_renderer->stats().gpuValid) return;
    if (!ImGui::CollapsingHeader(tr("GPU time graph"))) return;
    checkbox(tr("Pause"), &m_gpuPaused);
    const GpuHistory& h = m_gpuHistory;
    f32 top = 0.0f;
    for (u32 s = 0; s < GpuHistory::kSeries; ++s)
        if (!m_gpuSeriesOff[s]) top = std::max(top, h.maximum(s));
    top = axisCeiling(top);

    const f32 em = ImGui::GetFontSize();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, em * 8.0f), em * 8.0f);
    ImGui::InvisibleButton("##gpuGraph", size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    char label[32];
    std::snprintf(label, sizeof(label), "%g ms", static_cast<double>(top));
    const f32 left = at.x + ImGui::CalcTextSize(label).x + em * 0.4f, right = at.x + size.x, bottom = at.y + size.y - em * 0.5f, ceiling = at.y + em * 0.5f;
    if (right - left < em) return;
    const ImU32 grid = ImGui::GetColorU32(ImGuiCol_Separator), ink = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    for (int i = 0; i <= 2; ++i) {
        const f32 y = bottom - (bottom - ceiling) * static_cast<f32>(i) * 0.5f;
        dl->AddLine({left, y}, {right, y}, grid);
        std::snprintf(label, sizeof(label), "%g ms", static_cast<double>(top) * i * 0.5);
        dl->AddText({left - em * 0.4f - ImGui::CalcTextSize(label).x, y - em * 0.5f}, ink, label);
    }
    // The newest frame at the right edge, so a short history grows in from there
    const f32 step = (right - left) / static_cast<f32>(GpuHistory::kLength - 1);
    const u32 n = h.size();
    const auto pointX = [&](u32 i) { return right - step * static_cast<f32>(n - 1 - i); };
    const auto pointY = [&](f32 ms) { return bottom - (bottom - ceiling) * std::min(ms / top, 1.0f); };
    ImVec2 points[GpuHistory::kLength];
    for (u32 s = GpuHistory::kSeries; s-- > 0;) { // the frame last: on top
        if (m_gpuSeriesOff[s] || n < 2) continue;
        for (u32 i = 0; i < n; ++i) points[i] = {pointX(i), pointY(h.at(s, i))};
        dl->AddPolyline(points, static_cast<int>(n), seriesColor(s), ImDrawFlags_None, s == 0 ? 2.0f : 1.5f);
    }
    if (ImGui::IsItemHovered() && n > 0) { // the values of the frame under the mouse
        const f32 back = std::round((right - ImGui::GetIO().MousePos.x) / step);
        const u32 i = n - 1 - static_cast<u32>(std::clamp(back, 0.0f, static_cast<f32>(n - 1)));
        dl->AddLine({pointX(i), ceiling}, {pointX(i), bottom}, ink);
        if (ImGui::BeginTooltip()) {
            ImGui::TextDisabled(tr("%u frames ago"), n - 1 - i);
            for (u32 s = 0; s < GpuHistory::kSeries; ++s)
                if (!m_gpuSeriesOff[s]) ImGui::Text("%6.2f ms  %s", static_cast<double>(h.at(s, i)), seriesName(s));
            ImGui::EndTooltip();
        }
    }

    // Legend with the numbers; a click on a name hides or shows its line
    if (ImGui::BeginTable("##gpuTimes", 4, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn(tr("Pass"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Now"));
        ImGui::TableSetupColumn(tr("Average"));
        ImGui::TableSetupColumn(tr("Maximum"));
        ImGui::TableHeadersRow();
        for (u32 s = 0; s < GpuHistory::kSeries; ++s) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(static_cast<int>(s));
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const ImU32 color = seriesColor(s);
            if (m_gpuSeriesOff[s]) dl->AddRect({p.x, p.y + em * 0.25f}, {p.x + em * 0.6f, p.y + em * 0.85f}, color);
            else dl->AddRectFilled({p.x, p.y + em * 0.25f}, {p.x + em * 0.6f, p.y + em * 0.85f}, color);
            ImGui::SetCursorScreenPos({p.x + em, p.y});
            if (ImGui::Selectable(seriesName(s), false)) m_gpuSeriesOff[s] = !m_gpuSeriesOff[s];
            ImGui::PopID();
            for (const f32 ms : {h.latest(s), h.average(s), h.maximum(s)}) {
                ImGui::TableNextColumn();
                ImGui::Text("%.2f", static_cast<double>(ms));
            }
        }
        ImGui::EndTable();
    }
}

// ---------------------------------------------------------------- Pictures larger than the window, turntable

u32 App::pictureMaxScale() const { return std::clamp(kMaxPhotoSide / std::max({m_renderer->width(), m_renderer->height(), 1u}), 1u, 4u); }

const char* App::captureWhyNot() const {
    if (m_debugView != DebugView::None) return tr("Pictures are taken in the lit view: set the view mode to Lit");
    if (bakingProbes()) return tr("Wait until the reflection probes are baked");
    return nullptr;
}

void App::startCapture(bool turntable) {
    if (m_capture.active || captureWhyNot()) return;
    CaptureRun run;
    run.turntable = turntable;
    run.viewWidth = static_cast<u32>(m_view.width);
    run.viewHeight = static_cast<u32>(m_view.height);
    run.size = pictureSize(run.viewWidth, run.viewHeight, static_cast<u32>(std::max(m_captureWidth, 0)), pictureMaxScale());
    run.count = turntable ? static_cast<u32>(std::clamp(m_captureFrames, kTurntableMin, kTurntableMax)) : 1u;
    if (turntable) {
        if (m_view2d || m_cutLook || m_selection.empty()) return;
        Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (const u32 id : m_selection) {
            const Entity* e = m_scene.find(id);
            if (!e) continue;
            Vec3 a, b;
            worldBox(*e, a, b); // a point for markers
            lo = {std::min(lo.x, a.x), std::min(lo.y, a.y), std::min(lo.z, a.z)};
            hi = {std::max(hi.x, b.x), std::max(hi.y, b.y), std::max(hi.z, b.z)};
        }
        if (lo.x > hi.x) return;
        run.center = (lo + hi) * 0.5f;
        run.orbit = orbitFrom(cameraEye(), run.center);
    }

    // Under the project's art folder like the grading capture; without a project in the user's MkRender folder
    std::filesystem::path folder;
    if (!m_project.empty()) {
        folder = pathOf(m_project) / "art" / "captures";
    } else if (char* dir = SDL_GetPrefPath("MealKit", "MkRender")) {
        folder = pathOf(dir) / "captures";
        SDL_free(dir);
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (folder.empty() || !std::filesystem::is_directory(folder, ec)) {
        say(trn("Cannot write %s"), utf8Of(folder).c_str());
        return;
    }
    const std::string base = utf8Of(folder);
    if (turntable) { // a folder of its own: earlier sequences stay
        const std::filesystem::path sequence = folder / pathOf(freeName(base, sceneStem() + "_turntable", ""));
        std::filesystem::create_directories(sequence, ec);
        run.target = utf8Of(sequence);
    } else {
        run.target = utf8Of(folder / pathOf(freeName(base, sceneStem(), ".png") + ".png"));
    }
    run.pivot = m_pivot;
    run.yaw = m_yaw;
    run.pitch = m_pitch;
    run.distance = m_distance;
    run.active = true;
    m_capture = run;
    // The camera jumps from picture to picture: that would be smeared
    if (turntable) m_renderer->setMotionBlur(false);
}

void App::endCapture() {
    if (!m_capture.active) return;
    m_capture.active = false;
    m_gpuSkip = 5;
    if (!m_capture.turntable) return;
    m_pivot = m_capture.pivot;
    m_yaw = m_capture.yaw;
    m_pitch = m_capture.pitch;
    m_distance = m_capture.distance;
    applyLook(); // motion blur as it was
}

bool App::prepareCapture() {
    if (!m_capture.active) return false;
    const bool resized = static_cast<u32>(m_view.width) != m_capture.viewWidth || static_cast<u32>(m_view.height) != m_capture.viewHeight;
    if (resized || captureWhyNot() || (m_capture.turntable && (m_cutLook || m_view2d))) {
        say(trn("Capture stopped: the view changed"));
        endCapture();
        return false;
    }
    if (m_capture.turntable) {
        m_pivot = m_capture.center;
        m_yaw = turntableYaw(m_capture.orbit.yaw, m_capture.index, m_capture.count);
        m_pitch = m_capture.orbit.pitch;
        m_distance = m_capture.orbit.distance;
    }
    // Asked for every frame until it arrives (a frame can be skipped)
    m_renderer->requestPhoto(
        m_capture.size.scale, [](const Image& image, void* user) { static_cast<App*>(user)->takePicture(image); }, this);
    return true;
}

void App::takePicture(const Image& image) {
    if (!m_capture.active) return; // canceled after the frame was asked for
    const PictureSize& size = m_capture.size;
    std::vector<u8> rgba;
    if (image.width == size.width && image.height == size.height) {
        rgba = image.rgba;
        for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
    } else {
        rgba = shrinkPicture(image.rgba, image.width, image.height, size.width, size.height);
    }
    std::string path = m_capture.target;
    if (m_capture.turntable) {
        char name[32];
        std::snprintf(name, sizeof(name), "/frame_%03u.png", m_capture.index);
        path += name;
    }
    if (rgba.empty() || !savePng(path, rgba, size.width, size.height)) {
        say(trn("Cannot write %s"), path.c_str());
        endCapture();
        return;
    }
    if (++m_capture.index < m_capture.count) return;
    if (m_capture.turntable) say(trn("Turntable saved: %u pictures in %s"), m_capture.count, m_capture.target.c_str());
    else say(trn("Picture saved: %s (%u x %u)"), m_capture.target.c_str(), size.width, size.height);
    endCapture();
}

void App::drawCaptureWindow() {
    if (m_capture.active) {
        ImGui::OpenPopup("##capturing");
        if (ImGui::BeginPopupModal("##capturing", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
            ImGui::Text(tr("Saving picture %u of %u"), std::min(m_capture.index + 1, m_capture.count), m_capture.count);
            ImGui::ProgressBar(static_cast<f32>(m_capture.index) / static_cast<f32>(m_capture.count), {ImGui::GetFontSize() * 16.0f, 0.0f});
            if (ImGui::Button(tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                endCapture();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        return;
    }
    if (!m_showCapture) return;
    ImGui::SetNextWindowPos({m_uiX + m_uiW * 0.5f, m_uiY + m_uiH * 0.5f}, ImGuiCond_Appearing, {0.5f, 0.5f});
    if (ImGui::Begin((std::string(tr("Capture pictures")) + "###Capture").c_str(), &m_showCapture,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        const u32 viewW = std::max(1u, static_cast<u32>(m_view.width)), viewH = std::max(1u, static_cast<u32>(m_view.height));
        const u32 maxScale = pictureMaxScale();
        if (m_captureWidth <= 0) m_captureWidth = static_cast<int>(viewW * std::min(2u, maxScale));
        ImGui::Text(tr("View: %u x %u pixels"), viewW, viewH);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
        ImGui::InputInt(tr("Width"), &m_captureWidth, 64, 512);
        for (u32 s = 1; s <= maxScale; s *= 2) {
            char label[16];
            std::snprintf(label, sizeof(label), "%ux", s);
            if (s > 1) ImGui::SameLine();
            if (ImGui::Button(label)) m_captureWidth = static_cast<int>(viewW * s);
        }
        const PictureSize size = pictureSize(viewW, viewH, static_cast<u32>(std::max(m_captureWidth, 0)), maxScale);
        ImGui::Text(tr("Picture: %u x %u pixels"), size.width, size.height);
        const char* why = captureWhyNot();
        ImGui::BeginDisabled(why != nullptr);
        if (ImGui::Button(tr("Save picture"))) startCapture(false);
        form::section(tr("Turntable"));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
        ImGui::InputInt(tr("Frames around"), &m_captureFrames, 1, 12);
        m_captureFrames = std::clamp(m_captureFrames, kTurntableMin, kTurntableMax);
        const char* turnWhy = m_selection.empty() ? tr("Select what the camera should circle")
                              : m_view2d          ? tr("A 2D view can't be circled")
                              : m_cutLook         ? tr("Leave the cutscene camera first")
                                                  : nullptr;
        ImGui::BeginDisabled(turnWhy != nullptr);
        if (ImGui::Button(tr("Save turntable"))) startCapture(true);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (why) ImGui::TextDisabled("%s", why);
        else if (turnWhy) ImGui::TextDisabled("%s", turnWhy);
        ImGui::TextDisabled("%s", m_project.empty() ? tr("Saved in MkRender's user folder, under captures") : tr("Saved in the project's art/captures folder"));
    }
    ImGui::End();
}

} // namespace mkrender::tool
