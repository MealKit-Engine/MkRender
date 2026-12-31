#pragma once

// Helpers every part of mkrender::tool's App uses (App.cpp and App*.cpp: one file per area of the window).

#include "App.h"
#include "Strings.h"

#include <mkkit/AssetPicker.h>
#include <mkkit/ColorPicker.h>
#include <mkkit/Dialogs.h>
#include <mkkit/Launch.h>
#include <mkkit/PropertyGrid.h>
#include <mkkit/StatusBar.h>
#include <mkkit/Controls.h>
#include <mkkit/Crash.h>
#include <mkkit/CrashNotice.h>
#include <mkkit/Fonts.h>
#include <mkkit/FuzzyMatch.h>
#include <mkkit/Form.h>
#include <mkkit/HistoryPanel.h>
#include <mkkit/Language.h>
#include <mkkit/Style.h>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h> // DockBuilder (first layout)
#include <ImGuizmo.h>
#include <mkcontract/Client.h>
#include <mkcontract/Files.h>
#include <mkcontract/User.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace mkrender::tool {
namespace form = mktool::form;
using mkkit::checkbox;
using mkkit::radioButton;

namespace detail {

inline constexpr f32 kPi = 3.14159265358979f;
inline constexpr f32 kDeg = kPi / 180.0f;
inline constexpr u32 kThumbSize = 96; // asset thumbnails (pixels)
inline constexpr u32 kSheetSize = 256; // sprite slicer picture (pixels)
inline constexpr u32 kLookSize = 768;  // Look Dev image (pixels, square)
inline constexpr const char* kDragEntity = "MKR_ENTITY";
inline constexpr const char* kDragMaterial = "MKR_MATERIAL"; // a `material` field value (AppMaterials.cpp)
inline constexpr const char* kDragAsset = mkkit::kAssetPayload; // fields of the kit take it, and other tools (mkkit/AssetDrag.h)
// Glyphs from engine docs/TOOL_DESIGN.md section 2 (Fluent UI System Icons, names in comments)
inline constexpr const char* kIconAdd = "\xEF\x84\x89";     // add
inline constexpr const char* kIconRemove = "\xEE\xAF\x90";  // subtract remove from a list
inline constexpr const char* kIconRefresh = "\xEF\x84\xBD"; // arrow_clockwise
inline constexpr const char* kIconPlay = "\xEF\x98\x85";    // play
inline constexpr const char* kIconCamera = "\xEF\x89\x94";  // camera capture
inline constexpr const char* kIconClear = "\xEE\x97\xA4";   // eraser
inline constexpr const char* kIconOpenFile = "\xEF\x90\xB0";    // folder_open_vertical open a scene file
inline constexpr const char* kIconOpenProject = "\xEF\x90\x98"; // folder Folder: open a project folder
inline constexpr const char* kIconCopy = "\xEF\x8C\xAB";        // copy copy, duplicate
inline constexpr const char* kIconCheckAll = "\xEE\x8D\xA1"; // clipboard_task_list_ltr check all files
inline constexpr const char* kIconDelete = "\xEF\x8D\x8C";      // delete
inline constexpr const char* kIconHide = "\xEE\x97\xB5";        // eye_off
inline constexpr const char* kIconShow = "\xEE\x97\xB2";        // eye
inline constexpr const char* kIconLock = "\xEE\x9E\x8F";        // lock_closed
inline constexpr const char* kIconUnlock = "\xEE\x9E\x95";      // lock_open
inline constexpr const char* kIconUp = "\xEF\x86\x9B";          // arrow_up move to the top level, raise
inline constexpr const char* kIconFrame = "\xEF\x9A\x8F";       // search Search: frame the selection, find uses
// Panel tabs (engine docs/TOOL_DESIGN.md section 2 "Panels")
inline constexpr const char* kIconTree = "\xEF\x9E\xAE";        // text_bullet_list_tree Hierarchy
inline constexpr const char* kIconInspector = "\xEE\xA2\xBD";   // panel_right
inline constexpr const char* kIconFolder = "\xEF\x90\x98";      // folder Assets
inline constexpr const char* kIconSave = "\xEF\x99\xBF"; // save
inline constexpr const char* kIconCancel = "\xEF\x8D\xA9"; // dismiss
inline constexpr const char* kIconDiscard = "\xEF\x86\x99"; // arrow_undo undo, don't save
inline constexpr const char* kIconInfo = "\xEF\x92\xA3"; // info
inline constexpr const char* kIconRedo = "\xEF\x85\xAE"; // arrow_redo
inline constexpr const char* kIconConnect = "\xEE\xA6\x99"; // plug_connected
inline constexpr const char* kIconBrightness = "\xEE\x87\xB7";  // brightness_high Environment
inline constexpr const char* kIconPerformance = "\xEF\x93\x87"; // gauge Stats
inline constexpr const char* kIconLookDev = "\xEF\x8D\x99";     // desktop Look Dev (the editor's Preview)
// Hierarchy kind icons (module-editor ImGuiLayer.h icon::, the editor's scene tree)
inline constexpr const char* kIconBox = "\xEF\x8A\x91";    // checkbox_unchecked solid, decoration
inline constexpr const char* kIconModel = "\xEF\x8C\xB5";  // cube an object with a model
inline constexpr const char* kIconPin = "\xEF\x93\xB8";    // location spawn and other markers
inline constexpr const char* kIconArea = "\xEE\xAA\x85";   // select_all_off volumes
inline constexpr const char* kIconLight = "\xEF\x93\x96";  // lightbulb point light
inline constexpr const char* kIconProbe = "\xEF\x8A\xBD";  // circle_half_fill reflection probe
inline constexpr const char* kIconFlag = "\xEF\x90\x8B";   // flag other game kinds
inline constexpr const char* kIconImage = "\xEF\x92\x88";  // image Photo: sprite, pictures in the asset list
// Brushes
inline constexpr const char* kIconDown = "\xEF\x85\x88";    // arrow_down lower
inline constexpr const char* kIconFlatten = "\xEF\x93\xA0"; // line_horizontal_1
inline constexpr const char* kIconSmooth = "\xEF\xA3\xBA";  // blur
inline constexpr const char* kIconNoise = "\xEE\x91\x99";   // data_scatter
inline constexpr const char* kIconErode = "\xEF\xA2\x87"; // weather_rain
inline constexpr const char* kIconStamp = "\xEF\x9A\xAD"; // shapes
inline constexpr const char* kIconHole = "\xEE\x8C\xBD";  // circle_off
inline constexpr const char* kIconPaint = "\xEF\x96\x92";   // paint_brush
inline constexpr const char* kIconSnap = "\xEE\x9B\x84";    // grid_dots

// Orthographic projection with reversed z like perspectiveReversedZ (the engine's orthographicReversedZ): near maps to 1, far to 0
inline Mat4 orthographicReversedZ(f32 halfHeight, f32 aspect, f32 zNear, f32 zFar) {
    Mat4 r;
    r.m[0][0] = 1.0f / (halfHeight * aspect);
    r.m[1][1] = 1.0f / halfHeight;
    r.m[2][2] = -1.0f / (zFar - zNear);
    r.m[3][2] = zFar / (zFar - zNear);
    r.m[3][3] = 1.0f;
    return r;
}

// Checkbox and radio colors (engine docs/TOOL_DESIGN.md 3.1, 3.2): a gray 4 box on a gray 2 panel is about 1.25:1, so an unchecked
// box gets a gray 9 outline (gray 11 hovered) and a checked one the accent fill with a gray 12 mark

inline constexpr ImU32 kHoverColor = IM_COL32(110, 205, 255, 255); // the hover link between the hierarchy and the view

inline Quat conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

inline std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }
inline std::string utf8Of(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

inline std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline std::filesystem::file_time_type fileTime(const std::string& path) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(pathOf(path), ec);
    return ec ? std::filesystem::file_time_type{} : t;
}

inline Quat axisAngle(Vec3 axis, f32 angle) {
    const f32 s = std::sin(angle * 0.5f);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(angle * 0.5f)};
}

// Degrees (pitch x, yaw y, roll z), applied roll, then pitch, then yaw (q = yaw * pitch * roll)
inline Quat fromEuler(Vec3 deg) {
    return normalizeQuat(mul(mul(axisAngle({0, 1, 0}, deg.y * kDeg), axisAngle({1, 0, 0}, deg.x * kDeg)), axisAngle({0, 0, 1}, deg.z * kDeg)));
}

inline Vec3 toEuler(Quat q) {
    const f32 sinp = std::clamp(2.0f * (q.w * q.x - q.y * q.z), -1.0f, 1.0f);
    const f32 pitch = std::asin(sinp);
    const f32 yaw = std::atan2(2.0f * (q.x * q.z + q.w * q.y), 1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    const f32 roll = std::atan2(2.0f * (q.x * q.y + q.w * q.z), 1.0f - 2.0f * (q.x * q.x + q.z * q.z));
    const auto clean = [](f32 v) { return std::abs(v) < 1e-4f ? 0.0f : v; };
    return {clean(pitch / kDeg), clean(yaw / kDeg), clean(roll / kDeg)};
}

// The editor's gizmo matrices (modules/editor Editor.cpp compose/decompose): rows are the scaled axes, then the position
inline void compose(const Transform& e, f32 out[16]) {
    const Vec3 x = rotate(e.rotation, {1, 0, 0}) * e.scale.x;
    const Vec3 y = rotate(e.rotation, {0, 1, 0}) * e.scale.y;
    const Vec3 z = rotate(e.rotation, {0, 0, 1}) * e.scale.z;
    const f32 m[16] = {x.x, x.y, x.z, 0, y.x, y.y, y.z, 0, z.x, z.y, z.z, 0, e.position.x, e.position.y, e.position.z, 1};
    std::memcpy(out, m, sizeof(m));
}

inline void decompose(const f32 m[16], Transform& e) {
    Vec3 x{m[0], m[1], m[2]}, y{m[4], m[5], m[6]}, z{m[8], m[9], m[10]};
    const f32 sx = std::max(length(x), 0.01f), sy = std::max(length(y), 0.01f), sz = std::max(length(z), 0.01f);
    x = x / sx;
    y = y / sy;
    z = z / sz;
    const f32 r00 = x.x, r11 = y.y, r22 = z.z;
    const f32 r21 = y.z, r12 = z.y, r02 = z.x, r20 = x.z, r10 = x.y, r01 = y.x;
    Quat q;
    const f32 trace = r00 + r11 + r22;
    if (trace > 0.0f) {
        const f32 s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25f * s};
    } else if (r00 > r11 && r00 > r22) {
        const f32 s = std::sqrt(1.0f + r00 - r11 - r22) * 2.0f;
        q = {0.25f * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s};
    } else if (r11 > r22) {
        const f32 s = std::sqrt(1.0f + r11 - r00 - r22) * 2.0f;
        q = {(r01 + r10) / s, 0.25f * s, (r12 + r21) / s, (r02 - r20) / s};
    } else {
        const f32 s = std::sqrt(1.0f + r22 - r00 - r11) * 2.0f;
        q = {(r02 + r20) / s, (r12 + r21) / s, 0.25f * s, (r10 - r01) / s};
    }
    e.position = {m[12], m[13], m[14]};
    e.rotation = normalizeQuat(q);
    e.scale = {sx, sy, sz};
}

// The editor's LookdevPanel presets: sun direction and color, sky, ground, background. HDRIs from the project come after them
struct LookPreset {
    const char* name;
    Vec3 sunDirection, sunColor, sky, ground, background;
};
inline constexpr LookPreset kLookPresets[] = {
    {trn("Neutral studio"), {0.45f, 0.75f, -0.5f}, {1.0f, 1.0f, 1.0f}, {0.32f, 0.32f, 0.34f}, {0.16f, 0.16f, 0.16f}, {0.20f, 0.20f, 0.22f}},
    {trn("Daylight"), {0.4f, 0.8f, 0.3f}, {1.0f, 0.95f, 0.85f}, {0.18f, 0.36f, 0.85f}, {0.20f, 0.17f, 0.14f}, {0.55f, 0.70f, 0.95f}},
    {trn("Sunset"), {-0.7f, 0.25f, -0.4f}, {1.0f, 0.55f, 0.30f}, {0.22f, 0.18f, 0.32f}, {0.10f, 0.07f, 0.05f}, {0.32f, 0.22f, 0.28f}},
    {trn("Night"), {0.2f, 0.6f, -0.6f}, {0.35f, 0.45f, 0.75f}, {0.06f, 0.08f, 0.14f}, {0.02f, 0.02f, 0.03f}, {0.03f, 0.04f, 0.07f}},
};
inline constexpr u32 kLookPresetCount = static_cast<u32>(sizeof(kLookPresets) / sizeof(kLookPresets[0]));

inline f32 srgbToLinear(u8 c) { return std::pow(c / 255.0f, 2.2f); }

// Every color field: the picker has OKLab and OKLCH rows (mkkit/ColorPicker.h)
inline bool colorEdit(const char* label, f32* value, ImGuiColorEditFlags flags, bool linear = false) {
    return mktool::color::edit(label, value, flags, linear, tr("Outside the RGB range: shown with less chroma"));
}

inline void colorToFloats(u32 c, f32 out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = static_cast<f32>((c >> (8 * i)) & 0xFFu) / 255.0f;
}

inline u32 floatsToColor(const f32 in[4]) {
    u32 c = 0;
    for (int i = 0; i < 4; ++i) c |= static_cast<u32>(std::lround(std::clamp(in[i], 0.0f, 1.0f) * 255.0f)) << (8 * i);
    return c;
}

inline bool parseFloat(const std::string& text, f32& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    out = std::strtof(text.c_str(), &end);
    return end && *end == '\0';
}

inline bool parseVec3(const std::string& text, Vec3& v) {
    std::istringstream in(text);
    return static_cast<bool>(in >> v.x >> v.y >> v.z);
}

inline constexpr u32 kSideSize = 1024; // a side view's target, pixels: the picture fills it and is stretched back to the view's shape
// The scene tree's color tags, numbered from 1 in the .view file
inline constexpr int kColorTags = 6;
inline constexpr const char* kColorTagNames[kColorTags] = {"Red", "Orange", "Yellow", "Green", "Blue", "Purple"};
inline constexpr ImU32 kColorTagColors[kColorTags] = {IM_COL32(226, 86, 86, 255),  IM_COL32(230, 145, 60, 255), IM_COL32(224, 196, 70, 255),
                                                      IM_COL32(100, 180, 100, 255), IM_COL32(80, 150, 230, 255), IM_COL32(170, 115, 215, 255)};
inline constexpr u32 kCameraPreviewWidth = 640, kCameraPreviewHeight = 360; // the selected camera's picture

inline bool inputString(const char* label, std::string& value) {
    char buf[512];
    std::snprintf(buf, sizeof(buf), "%s", value.c_str());
    if (!ImGui::InputText(label, buf, sizeof(buf))) return false;
    value = buf;
    return true;
}

// Label on the left, widget filling the rest: the shared form row (mkkit/Form.h), so every Mk tool lines up the same way
inline void row(const char* label) { form::label(label); }

inline bool readText(const std::string& path, std::string& out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(pathOf(path), ec)) return false;
    std::ifstream in(pathOf(path), std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

struct CaptureJob {
    App* app;
    std::string path;
};

inline void saveCapture(const Image& image, void* user) {
    auto* job = static_cast<CaptureJob*>(user);
    SDL_Surface* surface = SDL_CreateSurfaceFrom(static_cast<int>(image.width), static_cast<int>(image.height), SDL_PIXELFORMAT_RGBA32,
                                                 const_cast<u8*>(image.rgba.data()), static_cast<int>(image.width * 4));
    const bool ok = surface && SDL_SavePNG(surface, job->path.c_str());
    SDL_DestroySurface(surface);
    job->app->log(ok ? "Saved " + job->path : "Cannot save " + job->path + ": " + SDL_GetError());
    delete job;
}

// Behind what stands on the 3D view: the panel color, so that text on it is readable in every theme
inline ImVec4 glass(int step = 1, f32 alpha = 0.85f) {
    ImVec4 c = mkkit::gray(step);
    c.w = alpha;
    return c;
}

inline constexpr const char* kIconLayers = "\xEF\x93\x8B";   // layer
inline constexpr const char* kIconRuler = "\xEF\x99\xBC";    // ruler Measure
inline constexpr const char* kIconPaste = "\xEF\x8B\x95";    // clipboard_paste
inline constexpr const char* kIconCut = "\xEF\x8C\xBA";      // cut
inline constexpr const char* kIconLinked = "\xEE\x90\xB1";   // cube_link an object from a prefab
inline constexpr const char* kIconUnlink = "\xEE\x9D\xB3";   // link_dismiss Unpack prefab
inline constexpr const char* kIconSides = "\xEE\x85\x9D";    // board_split Side Views
inline constexpr const char* kIconView = "\xEE\x97\xB2"; // eye View: the view mode pill (menus and the Inspector)
} // namespace detail
using namespace detail;

} // namespace mkrender::tool
