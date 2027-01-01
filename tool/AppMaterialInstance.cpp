// MkRender window: material instances (MaterialFile.h). Made from the Material Library (AppMaterials.cpp), edited here with the view
// following every change, with an undo of its own, written by Save.
#include "AppShared.h"

namespace mkrender::tool {
namespace {

// What the cook step and a rename can find in a text: no spaces or punctuation
bool goodName(const std::string& name) {
    return !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u >= 0x80 || std::isalnum(u) || c == '_' || c == '-';
    });
}

} // namespace

// The toon look and the outline (MaterialData: kMaterialToon, kMaterialOutline). own: drawMaterialInstance's row with a tick
template <class Own> void App::drawToonValues(MaterialInstance& v, const MaterialData& base, const Own& own) {
    using Outline = MaterialInstance::Outline;
    const auto slider = [](f32 low, f32 high, const char* format = "%.3f") {
        return [=](const char* label, f32& x) { return ImGui::SliderFloat(label, &x, low, high, format); };
    };
    const auto tick = [](const char* label, bool& on) { return checkbox(label, &on); };
    const auto color = [](const char* label, std::array<f32, 3>& c) { return colorEdit(label, c.data(), ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_Float, true); };
    // The base material's picture is inside its model, so there is no path to show. A tick starts with no picture
    const auto picture = [&](const char* id, const char* label, std::optional<std::string>& value, u32 baseTexture) {
        const bool had = value.has_value();
        own(id, label, value, std::string(baseTexture == kNoTexture ? "" : tr("(the model's own)")), [this](const char* text, std::string& file) { return picturePicker(text, file); });
        if (!had && value) value->clear();
    };
    const auto array = [](const f32 (&c)[3]) { return std::array<f32, 3>{c[0], c[1], c[2]}; };

    form::section(tr("Toon"));
    own("toon", tr("Toon shading"), v.toon, (base.features & kMaterialToon) != 0, tick);
    ImGui::SetItemTooltip("%s", tr("Lit and shade colors with an edge between them, like VRM's MToon. Works in scenes lit physically too; the Unlit lighting model ignores it"));
    if (v.toon.value_or((base.features & kMaterialToon) != 0)) {
        own("shadeColor", tr("Shade color"), v.shadeColor, array(base.shadeColor), color);
        picture("shadeTexture", tr("Shade picture"), v.shadeMultiplyTexture, base.shadeMultiplyTexture);
        ImGui::SetItemTooltip("%s", tr("Multiplied with the shade color"));
        own("shift", tr("Shade shift"), v.shadingShift, base.shadingShift, slider(-1.0f, 1.0f));
        ImGui::SetItemTooltip("%s", tr("Where the shade starts: above 0 more of the surface is lit, below 0 less"));
        own("toony", tr("Edge hardness"), v.shadingToony, base.shadingToony, slider(0.0f, 1.0f));
        ImGui::SetItemTooltip("%s", tr("1: a sharp edge between light and shade. 0: a gradual one"));
        picture("shiftTexture", tr("Shift picture"), v.shadingShiftTexture, base.shadingShiftTexture);
        ImGui::SetItemTooltip("%s", tr("Its red channel is added to the shade shift, for spots that stay lit or in shade"));
        own("shiftScale", tr("Shift picture strength"), v.shadingShiftTextureScale, base.shadingShiftTextureScale, slider(-2.0f, 2.0f));
        picture("ramp", tr("Ramp picture"), v.shadingRampTexture, base.shadingRampTexture);
        ImGui::SetItemTooltip("%s", tr("From left (shade) to right (lit): how much of the lit color shows, per channel"));
        own("shadow", tr("Received shadows"), v.receiveShadow, base.receiveShadow, slider(0.0f, 1.0f));
        ImGui::SetItemTooltip("%s", tr("0: no shadows of other objects or its own hair fall on it"));
        own("gi", tr("Even ambient light"), v.giEqualization, base.giEqualization, slider(0.0f, 1.0f));
        ImGui::SetItemTooltip("%s", tr("1: the ambient light is the same from every side, so it shapes nothing"));
        picture("faceShadow", tr("Face shadow picture"), v.faceShadowTexture, base.faceShadowTexture);
        ImGui::SetItemTooltip("%s", tr("Shapes the shade of a face by hand. Gray says how far the sun may turn from the front before a spot goes dark: black is always dark, white always lit. Paint it for a sun on the right of the picture; for the left it is mirrored"));
        const auto has = [](const std::optional<std::string>& own, u32 baseTexture) { return own ? !own->empty() : baseTexture != kNoTexture; };
        if (has(v.faceShadowTexture, base.faceShadowTexture)) {
            own("faceCenter", tr("Middle of the face"), v.faceShadowCenter, base.faceShadowCenter, slider(0.0f, 1.0f));
            ImGui::SetItemTooltip("%s", tr("Where the middle of the face is across the picture (0 left, 1 right): it is mirrored around that"));
        }
        const auto lit = [](const std::array<f32, 3>& c) { return c[0] != 0.0f || c[1] != 0.0f || c[2] != 0.0f; };

        form::section(tr("Matcap and rim light"));
        picture("matcap", tr("Matcap picture"), v.matcapTexture, base.matcapTexture);
        ImGui::SetItemTooltip("%s", tr("A picture of a shiny ball whose light is added, as seen from the camera: for hair, metal and eyes"));
        const bool matcap = has(v.matcapTexture, base.matcapTexture);
        if (matcap) own("matcapColor", tr("Matcap color"), v.matcapColor, array(base.matcapColor), color);
        own("rimColor", tr("Rim light color"), v.parametricRimColor, array(base.parametricRimColor), color);
        ImGui::SetItemTooltip("%s", tr("Light on the edges of the shape. Black: none"));
        const bool rim = lit(v.parametricRimColor.value_or(array(base.parametricRimColor)));
        if (rim) {
            own("rimPower", tr("Rim narrowness"), v.parametricRimFresnelPower, base.parametricRimFresnelPower, slider(0.1f, 20.0f));
            own("rimLift", tr("Rim reach"), v.parametricRimLift, base.parametricRimLift, slider(-1.0f, 1.0f));
            ImGui::SetItemTooltip("%s", tr("Above 0 the rim light reaches further into the middle"));
        }
        if (matcap || rim) {
            picture("rimTexture", tr("Rim mask picture"), v.rimMultiplyTexture, base.rimMultiplyTexture);
            ImGui::SetItemTooltip("%s", tr("Multiplied with matcap and rim light: black for none there"));
            own("rimLight", tr("Rim takes the light"), v.rimLightingMix, base.rimLightingMix, slider(0.0f, 1.0f));
            ImGui::SetItemTooltip("%s", tr("0: matcap and rim shine in the dark too. 1: they are as bright as the light that falls there"));
        }

        form::section(tr("Hair highlight"));
        own("hairColor", tr("Highlight color"), v.hairHighlightColor, array(base.hairHighlightColor), color);
        ImGui::SetItemTooltip("%s", tr("A ring of light around the head that turns with it. Black: none"));
        if (lit(v.hairHighlightColor.value_or(array(base.hairHighlightColor)))) {
            own("hairPosition", tr("Height"), v.hairHighlightPosition, base.hairHighlightPosition, slider(-1.0f, 1.0f));
            ImGui::SetItemTooltip("%s", tr("1: at the top of the head, 0: where the hair hangs straight. It moves a little with the camera"));
            own("hairWidth", tr("Width"), v.hairHighlightWidth, base.hairHighlightWidth, slider(0.0f, 0.5f));
            own("hairSoft", tr("Soft edge"), v.hairHighlightSoftness, base.hairHighlightSoftness, slider(0.0f, 1.0f));
            picture("hairTexture", tr("Highlight picture"), v.hairHighlightTexture, base.hairHighlightTexture);
            ImGui::SetItemTooltip("%s", tr("Multiplied with the highlight color: black for none there"));
            picture("hairShift", tr("Strand picture"), v.hairHighlightShiftTexture, base.hairHighlightShiftTexture);
            ImGui::SetItemTooltip("%s", tr("Its red channel moves the ring up, for a jagged line from strand to strand"));
            if (has(v.hairHighlightShiftTexture, base.hairHighlightShiftTexture))
                own("hairShiftScale", tr("Strand picture strength"), v.hairHighlightShiftTextureScale, base.hairHighlightShiftTextureScale, slider(-1.0f, 1.0f));
        }
    }

    form::section(tr("Outline"));
    const auto modeOf = [&] {
        return v.outlineWidthMode.value_or(!(base.features & kMaterialOutline) ? Outline::None : base.outlineWidthMode == kOutlineScreen ? Outline::Screen : Outline::World);
    };
    const Outline before = modeOf();
    own("mode", tr("Line"), v.outlineWidthMode, before, [](const char* label, Outline& mode) {
        const char* const names[] = {tr("No outline"), tr("Width in meters"), tr("Same width on screen")};
        int at = static_cast<int>(mode);
        if (!ImGui::Combo(label, &at, names, 3)) return false;
        mode = static_cast<Outline>(at);
        return true;
    });
    const Outline mode = modeOf();
    if (mode != before) { // the units differ: a width that suits a character, or the base material's with its mode
        if (!v.outlineWidthMode || mode == Outline::None) v.outlineWidth.reset();
        else v.outlineWidth = mode == Outline::Screen ? 0.002f : 0.005f;
    }
    if (mode == Outline::None) return;
    own("width", mode == Outline::Screen ? tr("Width (part of the height)") : tr("Width (m)"), v.outlineWidth, base.outlineWidth, slider(0.0f, mode == Outline::Screen ? 0.01f : 0.05f, "%.4f"));
    if (mode == Outline::Screen) ImGui::SetItemTooltip("%s", tr("Of the picture's height: 0.002 is about 2 pixels at 1080"));
    own("lineColor", tr("Color"), v.outlineColor, array(base.outlineColor), color);
    picture("widthTexture", tr("Width picture"), v.outlineWidthMultiplyTexture, base.outlineWidthMultiplyTexture);
    ImGui::SetItemTooltip("%s", tr("Its green channel multiplies the width: black for no line there"));
    own("smooth", tr("Closed corners"), v.outlineSmoothNormals, base.outlineSmoothNormals != 0, tick);
    ImGui::SetItemTooltip("%s", tr("Keeps the line whole at hard edges and seams"));
    if (v.toon.value_or((base.features & kMaterialToon) != 0)) {
        own("lineLight", tr("Takes the surface's light"), v.outlineLightingMix, base.outlineLightingMix, slider(0.0f, 1.0f));
        ImGui::SetItemTooltip("%s", tr("0: the line has its own color everywhere. 1: it is multiplied with the lit surface's"));
    }
}

bool App::materialDirty() const { return !m_matPath.empty() && m_matValues != m_matSaved; }

void App::askNewMaterialInstance(const std::string& base, const MaterialInstance& from) {
    if (coeditBlocks("Making a material instance")) return;
    m_matNew = from;
    m_matNew.base = base;
    m_matNewName[0] = 0;
    m_matNewFor.clear();
    m_matNewPopup = true;
}

void App::openMaterialInstance(const std::string& path) {
    if (path == m_matPath) {
        m_showMatInstance = true;
        return;
    }
    if (materialDirty()) {
        m_showMatInstance = true;
        say(trn("Save or revert %s first"), m_matPath.c_str());
        return;
    }
    std::string text, error = "cannot read it";
    MaterialInstance values;
    if (!mkcontract::readFile(m_assets.resolve(path), text) || !parseMaterialInstance(text, values, error)) {
        say(trn("Cannot open %s: %s"), path.c_str(), error.c_str());
        return;
    }
    closeMaterialInstance();
    m_matPath = path;
    m_matValues = m_matSaved = m_matStep = values;
    m_matTime = fileTime(m_assets.resolve(path));
    m_showMatInstance = true;
}

// Drops what isn't saved
void App::closeMaterialInstance() {
    if (!m_matPath.empty()) m_assets.endPreview(m_matPath);
    m_matPath.clear();
    m_matValues = m_matSaved = m_matStep = {};
    m_matUndo.clear();
    m_matRedo.clear();
    m_matFocused = m_showMatInstance = false;
}

bool App::saveMaterialInstance() {
    if (m_matPath.empty()) return true;
    if (coeditBlocks("Saving a material instance")) return false;
    const std::string file = m_assets.resolve(m_matPath);
    if (!mkcontract::writeFile(file, writeMaterialInstance(m_matValues))) {
        say(trn("Cannot write %s"), m_matPath.c_str());
        return false;
    }
    m_matSaved = m_matValues;
    m_matTime = fileTime(file);
    m_assets.endPreview(m_matPath); // the file has the values now
    say(trn("Saved %s"), m_matPath.c_str());
    return true;
}

void App::commitMaterialStep() {
    if (m_matValues == m_matStep) return;
    m_matUndo.push_back(m_matStep);
    m_matRedo.clear();
    m_matStep = m_matValues;
}

void App::stepMaterial(bool back) {
    commitMaterialStep();
    std::vector<MaterialInstance>& from = back ? m_matUndo : m_matRedo;
    if (m_matPath.empty() || from.empty()) return;
    (back ? m_matRedo : m_matUndo).push_back(m_matValues);
    m_matValues = m_matStep = from.back();
    from.pop_back();
    m_assets.previewMaterial(m_matPath, m_matValues);
}

void App::drawNewMaterialInstance() {
    const char* title = "###newmaterial";
    if (m_matNewPopup) {
        ImGui::OpenPopup(title);
        m_matNewPopup = false;
    }
    if (!ImGui::BeginPopupModal((std::string(tr("New material instance")) + title).c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(m_matNew.base.c_str());
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool entered = ImGui::InputTextWithHint("##name", tr("Name"), m_matNewName, sizeof(m_matNewName), ImGuiInputTextFlags_EnterReturnsTrue);
    const std::string path = std::string("materials/") + m_matNewName + ".material";
    std::error_code ec;
    const bool good = goodName(m_matNewName), taken = good && std::filesystem::exists(pathOf(m_assets.resolve(path)), ec);
    if (m_matNewName[0] && !good) ImGui::TextColored(mkkit::danger(), "%s", tr("Letters, digits, - and _ only"));
    else if (taken) ImGui::TextColored(mkkit::danger(), "%s", tr("There is a file of that name already"));
    else ImGui::TextDisabled("%s", path.c_str());
    ImGui::BeginDisabled(!good || taken);
    if (ImGui::Button(tr("Create")) || (entered && good && !taken)) {
        std::filesystem::create_directories(pathOf(m_assets.resolve("materials")), ec);
        if (mkcontract::writeFile(m_assets.resolve(path), writeMaterialInstance(m_matNew))) {
            m_libraryScanned = -10.0; // listed at once
            m_libraryPick = path;
            openMaterialInstance(path);
            std::string name;
            if (const std::string model = materialFile(m_matNew.base, &name); !m_matNewFor.empty() && model == m_matNewFor) setMaterialLine(model, name, path);
        } else {
            say(trn("Cannot write %s"), path.c_str());
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void App::drawMaterialInstance() {
    drawNewMaterialInstance();
    m_matFocused = false;
    if (!m_showMatInstance || m_matPath.empty()) return;

    // Changed or gone outside (a git pull, a text editor): taken over unless there are changes here
    const std::string file = m_assets.resolve(m_matPath);
    if (const auto time = fileTime(file); time != m_matTime && !materialDirty()) {
        m_matTime = time;
        std::string text, error;
        MaterialInstance values;
        if (!mkcontract::readFile(file, text) || !parseMaterialInstance(text, values, error)) {
            closeMaterialInstance();
            return;
        }
        if (values != m_matValues) m_matUndo.clear(), m_matRedo.clear();
        m_matValues = m_matSaved = m_matStep = values;
    }

    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowSize(ImVec2(420.0f * scale, 480.0f * scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    bool open = true;
    const std::string title = std::string(tr("Material Instance")) + "###materialinstance";
    if (ImGui::Begin(title.c_str(), &open, materialDirty() ? ImGuiWindowFlags_UnsavedDocument : 0)) {
        m_matFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        ImGui::TextUnformatted(m_matPath.c_str());
        ImGui::TextDisabled("%s", m_matValues.base.c_str());

        MaterialData base;
        const float buttons = 2.0f * ImGui::GetFrameHeightWithSpacing() + 2.0f * ImGui::GetStyle().ItemSpacing.y;
        ImGui::BeginChild("values", ImVec2(0.0f, -buttons)); // Save stays in sight however long the list is
        if (!m_assets.baseMaterial(m_matValues.base, base)) {
            ImGui::TextColored(mkkit::danger(), "%s", tr("The base material isn't there"));
        } else {
            MaterialInstance& v = m_matValues;
            const MaterialInstance before = v;
            // A tick: the value is the instance's own. Without it the base material's shows, greyed
            const auto own = [](const char* id, const char* label, auto& value, const auto& fallback, auto&& edit) {
                ImGui::PushID(id);
                bool on = value.has_value();
                if (checkbox("##own", &on)) {
                    if (on) value = fallback;
                    else value.reset();
                }
                ImGui::SetItemTooltip("%s", tr("Own value (off: the base material's)"));
                ImGui::SameLine();
                ImGui::BeginDisabled(!value.has_value());
                auto shown = value.value_or(fallback);
                ImGui::SetNextItemWidth(-ImGui::CalcTextSize(label).x - ImGui::GetStyle().ItemInnerSpacing.x);
                if (edit(label, shown) && value) value = shown;
                ImGui::EndDisabled();
                ImGui::PopID();
            };
            const std::array<f32, 4> color{base.baseColor[0], base.baseColor[1], base.baseColor[2], base.baseColor[3]};
            const std::array<f32, 3> emissive{base.emissive[0], base.emissive[1], base.emissive[2]};
            own("color", tr("Base color"), v.baseColor, color, [](const char* label, std::array<f32, 4>& c) {
                return colorEdit(label, c.data(), ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_Float, true);
            });
            own("metallic", tr("Metallic"), v.metallic, base.metallic, [](const char* label, f32& x) { return ImGui::SliderFloat(label, &x, 0.0f, 1.0f); });
            own("roughness", tr("Roughness"), v.roughness, base.roughness, [](const char* label, f32& x) { return ImGui::SliderFloat(label, &x, 0.0f, 1.0f); });
            own("emissive", tr("Emissive"), v.emissive, emissive, [](const char* label, std::array<f32, 3>& c) {
                return colorEdit(label, c.data(), ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR, true);
            });
            drawToonValues(v, base, own);
            if (v != before) m_assets.previewMaterial(m_matPath, v);
        }
        // One undo step for each finished change, not for each frame of a drag
        if (!ImGui::IsAnyItemActive()) commitMaterialStep();
        ImGui::EndChild();

        ImGui::Separator();
        ImGui::BeginDisabled(!materialDirty());
        if (ImGui::Button(tr("Save"))) saveMaterialInstance();
        ImGui::SameLine();
        if (ImGui::Button(tr("Revert"))) {
            m_matValues = m_matSaved;
            commitMaterialStep();
            m_assets.endPreview(m_matPath);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(m_matUndo.empty());
        if (ImGui::Button(tr("Undo"))) stepMaterial(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(m_matRedo.empty());
        if (ImGui::Button(tr("Redo"))) stepMaterial(false);
        ImGui::EndDisabled();
        if (ImGui::Button(tr("Put on the selection"))) applyMaterial(m_matPath);
        std::string name;
        const std::string model = materialFile(m_matValues.base, &name);
        if (!model.empty() && m_matPath.find(' ') == std::string::npos) {
            const auto& lines = importOf(model).settings.materials;
            const bool on = std::find(lines.begin(), lines.end(), std::pair(name, m_matPath)) != lines.end();
            ImGui::SameLine();
            ImGui::BeginDisabled(m_coedit.active());
            if (ImGui::Button(on ? tr("Take off its base material") : tr("Put on its base material only"))) setMaterialLine(model, name, on ? std::string() : m_matPath);
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s", tr("The model is drawn with this on that one material, wherever it is used. Its other materials stay"));
        }
    }
    ImGui::End();
    if (!open) { // unsaved changes stay, and the quit question asks about them
        if (materialDirty()) m_showMatInstance = false, m_matFocused = false;
        else closeMaterialInstance();
    }
}

} // namespace mkrender::tool
