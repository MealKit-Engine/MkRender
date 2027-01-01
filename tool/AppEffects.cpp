// MkRender window: the effects, weapon trails and held models at the attach points of the character in the Animation window (`effect`, `trail` and `hold`
// lines in <model>.import, ImportSettings.h). Trails are drawn from the clip itself, so they also show while it is dragged along the ruler; a particle effect is
// only marked where it plays (MkFx shows what it looks like).
#include "AnimFile.h"
#include "AppShared.h"

#include "mkrender/Trail.h"

namespace mkrender::tool {

bool App::animMoment(const ModelEntry& model, f32 back, std::vector<JointPose>& pose, std::vector<AnimEventsAt>& events) const {
    events.clear();
    if (m_anim.states) {
        if (m_anim.shown.empty()) return false;
        AnimPreview base = m_anim.preview;
        if (base.state >= m_anim.shown.size() || (back > 0.0f && !base.rewind(m_anim.shown, model.clips, back))) return false;
        base.pose(m_anim.shown, model.skeleton, model.clips, pose);
        events.push_back({&m_anim.shown[base.state].events, base.phase, m_anim.shown[base.state].loop});
        for (size_t l = 0; l < m_anim.shownLayers.size() && l < m_anim.layers.size(); ++l) {
            AnimPreview layer = m_anim.layers[l].preview;
            if (layer.state >= m_anim.shown.size() || m_anim.layers[l].weight <= 0.0f) continue;
            if (back > 0.0f && !layer.rewind(m_anim.shown, model.clips, back)) continue;
            layer.poseLayer(m_anim.shown, m_anim.shownLayers[l], m_anim.layers[l].weight, model.skeleton, model.clips, pose);
            events.push_back({&m_anim.shown[layer.state].events, layer.phase, m_anim.shown[layer.state].loop});
        }
        return true;
    }
    const AnimationClip* clip = findClip(model.clips, m_anim.clip);
    if (!clip) return false;
    f32 time = m_anim.time - back * m_anim.speed;
    if (time < 0.0f) {
        if (!m_anim.loop || clip->duration <= 0.0f) return false;
        time -= std::floor(time / clip->duration) * clip->duration;
    }
    samplePose(model.skeleton, *clip, time, false, pose);
    events.push_back({&m_anim.clipEvents, clip->duration > 0.0f ? time / clip->duration : 0.0f, m_anim.loop});
    return true;
}

bool App::attachPointPlace(const Entity& e, const ModelEntry& model, const std::vector<Mat4>& joints, const ImportAttach& point, Vec3& out) const {
    const i32 joint = jointNamed(model.skeleton, point.joint, -1);
    if (joint < 0) return false;
    const Transform w = worldTransform(m_scene, e);
    const JointPlace at = jointPlace(joints[static_cast<size_t>(joint)], {}, {}, {1.0f, 1.0f, 1.0f});
    const Vec3 local = at.position + rotate(at.rotation, point.position);
    out = w.position + rotate(w.rotation, {local.x * w.scale.x, local.y * w.scale.y, local.z * w.scale.z});
    return true;
}

void App::addAttachedTrails(DrawList& list, const Entity& e, const ModelEntry& model) {
    if (!m_showAnim || m_fullDetail || e.id != m_anim.entity) return;
    const ImportSettings& settings = importOf(e.model).settings;
    f32 longest = 0.0f;
    for (const ImportEffect& line : settings.effects)
        if (line.trail()) longest = std::max(longest, line.seconds);
    if (longest <= 0.0f) return;
    const auto named = [&](const std::string& name) {
        const auto found = std::find_if(settings.attach.begin(), settings.attach.end(), [&](const ImportAttach& p) { return p.name == name; });
        return found == settings.attach.end() ? nullptr : &*found;
    };
    constexpr f32 kEvery = 1.0f / 60.0f; // as a game at 60 frames a second
    const int count = std::min(static_cast<int>(longest / kEvery) + 2, 121);
    struct Moment {
        std::vector<Mat4> joints;
        std::vector<AnimEventsAt> events;
    };
    std::vector<Moment> moments; // newest first
    std::vector<JointPose> pose;
    for (int i = 0; i < count; ++i) {
        Moment m;
        if (!animMoment(model, kEvery * static_cast<f32>(i), pose, m.events)) break;
        jointMatrices(model.skeleton, pose, m.joints);
        moments.push_back(std::move(m));
    }
    for (const ImportEffect& line : settings.effects) {
        const ImportAttach *base = named(line.point), *tip = named(line.tip);
        if (!line.trail() || !base || !tip) continue;
        std::vector<TrailEdge> edges;
        bool cut = true;
        for (size_t i = moments.size(); i-- > 0;) { // oldest first
            TrailEdge edge;
            edge.age = kEvery * static_cast<f32>(i);
            if (!animEventOn(moments[i].events, line.on, line.off) || !attachPointPlace(e, model, moments[i].joints, *base, edge.base) ||
                !attachPointPlace(e, model, moments[i].joints, *tip, edge.tip)) {
                cut = true;
                continue;
            }
            edge.first = cut;
            cut = false;
            edges.push_back(edge);
        }
        TrailLook look;
        look.seconds = line.seconds;
        look.color = line.color, look.colorEnd = line.colorEnd;
        look.flags = line.add ? kLookAdditive : 0u;
        if (!line.picture.empty())
            if (const u32 picture = m_assets.decalPicture(line.picture)) look.texture = picture;
        addTrail(list, edges.data(), edges.size(), look);
    }
}

void App::drawEffectMarks(const Entity& e, const ModelEntry& model) {
    const ImportSettings& settings = importOf(e.model).settings;
    if (std::none_of(settings.effects.begin(), settings.effects.end(), [](const ImportEffect& line) { return !line.effect.empty(); })) return;
    std::vector<JointPose> pose;
    std::vector<AnimEventsAt> events;
    if (!animMoment(model, 0.0f, pose, events)) return;
    std::vector<Mat4> joints;
    jointMatrices(model.skeleton, pose, joints);
    ImDrawList& draw = *ImGui::GetBackgroundDrawList();
    for (const ImportEffect& line : settings.effects) {
        if (line.effect.empty() || !animEventOn(events, line.on, line.off)) continue;
        for (const ImportAttach& point : settings.attach) {
            Vec3 at;
            ImVec2 screen;
            if (point.name != line.point || !attachPointPlace(e, model, joints, point, at) || !project(at, screen.x, screen.y)) continue;
            const float r = 6.0f * form::dpi();
            draw.AddNgonFilled(screen, r, ImGui::GetColorU32(mkkit::accent()), 4);
            draw.AddNgon(screen, r + 1.5f * form::dpi(), IM_COL32(20, 20, 24, 220), 4, 1.5f * form::dpi());
            const ImVec2 text(screen.x + r + 4.0f * form::dpi(), screen.y - ImGui::GetFontSize() * 0.5f);
            draw.AddText(ImVec2(text.x + 1.0f, text.y + 1.0f), IM_COL32(20, 20, 24, 220), line.effect.c_str());
            draw.AddText(text, IM_COL32_WHITE, line.effect.c_str());
            break;
        }
    }
}

bool App::drawAttachedLines(ImportSettings& settings, bool held) {
    bool changed = false;
    size_t removed = settings.effects.size();
    const auto pointCombo = [&](const char* id, std::string& name) {
        if (!ImGui::BeginCombo(id, name.c_str())) return;
        for (const ImportAttach& p : settings.attach)
            if (ImGui::Selectable(p.name.c_str(), p.name == name)) name = p.name, changed = true;
        ImGui::EndCombo();
    };
    // One word, taken when the typing is done
    const auto word = [&](const char* id, const char* hint, std::string& value) {
        static ImGuiID typing = 0;
        static char text[96];
        const ImGuiID own = ImGui::GetID(id);
        char shown[96];
        std::snprintf(shown, sizeof(shown), "%s", typing == own ? text : value.c_str());
        if (ImGui::InputTextWithHint(id, hint, shown, sizeof(shown), ImGuiInputTextFlags_CharsNoBlank)) typing = own, std::memcpy(text, shown, sizeof(text));
        if (ImGui::IsItemDeactivated() && typing == own) typing = 0, changed = changed || value != shown, value = shown;
    };
    const auto color = [&](const char* id, u32& value) {
        f32 c[4];
        colorToFloats(value, c);
        if (colorEdit(id, c, ImGuiColorEditFlags_AlphaPreviewHalf)) value = floatsToColor(c);
        changed = changed || ImGui::IsItemDeactivatedAfterEdit();
    };
    for (size_t i = 0; i < settings.effects.size(); ++i) {
        ImportEffect& line = settings.effects[i];
        if (line.model.empty() == held) continue;
        ImGui::PushID(static_cast<int>(i));
        ImGui::SeparatorText(line.trail() ? tr("Trail") : held ? trf("Held: %s", utf8Of(pathOf(line.model).stem()).c_str()).c_str() : trf("Effect %s", line.effect.c_str()).c_str());
        if (line.trail()) {
            form::label(tr("From"));
            pointCombo("##from", line.point);
            form::label(tr("To"));
            pointCombo("##to", line.tip);
            if (line.point == line.tip) {
                ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
                ImGui::TextWrapped("%s", tr("A trail is drawn between two places: save a second attach point (the weapon's tip) and pick it under To. Add weapon trail, under Hold a model at a joint, makes both."));
                ImGui::PopStyleColor();
            }
            form::label(tr("Lasts"));
            ImGui::DragFloat("##seconds", &line.seconds, 0.005f, 0.02f, 2.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
            changed = changed || ImGui::IsItemDeactivatedAfterEdit();
            form::label(tr("Color"));
            color("##color", line.color);
            form::label(tr("End color"));
            color("##colorEnd", line.colorEnd);
            form::label(tr("Picture"));
            changed = picturePicker("##picture", line.picture) || changed;
            changed = ImGui::Checkbox(tr("Glows"), &line.add) || changed;
        } else if (held) {
            form::label(tr("Model"));
            if (ImGui::BeginCombo("##model", line.model.c_str(), ImGuiComboFlags_HeightLarge)) {
                for (const std::string& file : m_assets.modelFiles())
                    if (file.find(' ') == std::string::npos && ImGui::Selectable(file.c_str(), file == line.model)) line.model = file, changed = true;
                ImGui::EndCombo();
            }
            if (const ModelEntry& shown = m_assets.model(line.model); !shown.ok) ImGui::TextColored(mkkit::danger(), "%s", shown.error.c_str());
            form::label(tr("Attach point"));
            pointCombo("##point", line.point);
        } else {
            form::label(tr("Effect"));
            if (ImGui::BeginCombo("##effect", line.effect.c_str())) {
                for (const std::string& name : m_effectNames)
                    if (ImGui::Selectable(name.c_str(), name == line.effect)) line.effect = name, changed = true;
                ImGui::EndCombo();
            }
            form::label(tr("Attach point"));
            pointCombo("##point", line.point);
        }
        form::label(tr("Starts on event"));
        word("##on", tr("always on"), line.on);
        ImGui::BeginDisabled(line.on.empty());
        form::label(tr("Ends on event"));
        word("##off", tr("when the state ends"), line.off);
        changed = ImGui::Checkbox(tr("Stays on after the state"), &line.stay) || changed;
        ImGui::EndDisabled();
        if (line.on.empty()) line.off.clear(), line.stay = false;
        ImGui::SameLine();
        if (ImGui::Button(tr("Remove"))) removed = i;
        ImGui::PopID();
    }
    if (removed < settings.effects.size()) settings.effects.erase(settings.effects.begin() + static_cast<std::ptrdiff_t>(removed)), changed = true;
    return changed;
}

void App::drawAnimEffects(const std::string& model) {
    if (!ImGui::CollapsingHeader(tr("Effects and trails"))) return;
    ImportSettings& settings = importOf(model).settings;
    ImGui::PushID("effects");
    if (settings.attach.empty()) {
        ImGui::TextWrapped("%s", tr("Save an attach point first, under Hold a model at a joint: effects and trails stay at attach points."));
        if (ImGui::Button(tr("Hold a model at a joint"))) m_anim.openHold = true;
        ImGui::PopID();
        return;
    }
    ImGui::BeginDisabled(m_coedit.active()); // the others don't get the file
    bool changed = drawAttachedLines(settings, false);
    ImGui::Separator();
    ImGui::BeginDisabled(settings.effects.size() >= kMaxImportEffects);
    if (ImGui::Button(tr("Add trail"))) {
        ImportEffect line;
        line.point = settings.attach.front().name, line.tip = settings.attach.back().name;
        // Rather a "..._base" and its "..._tip" that have no trail yet
        for (const ImportAttach& p : settings.attach) {
            if (!p.name.ends_with("_base")) continue;
            const std::string tip = p.name.substr(0, p.name.size() - 4) + "tip";
            if (std::any_of(settings.attach.begin(), settings.attach.end(), [&](const ImportAttach& q) { return q.name == tip; }) &&
                std::none_of(settings.effects.begin(), settings.effects.end(), [&](const ImportEffect& l) { return l.trail() && l.point == p.name; })) {
                line.point = p.name, line.tip = tip;
                break;
            }
        }
        settings.effects.push_back(line);
        changed = true;
    }
    ImGui::SameLine();
    if (m_effectNames.empty() || ImGui::IsWindowAppearing() || m_time >= m_effectNamesAt) {
        m_effectNamesAt = m_time + 2.0;
        m_effectNames.clear();
        std::error_code ec;
        const std::filesystem::path folder = pathOf(m_project) / "assets" / "effects";
        for (std::filesystem::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
            if (std::filesystem::path name = it->path().lexically_relative(folder); name.extension() == ".fx")
                if (const std::string effect = utf8Of(name.replace_extension().generic_u8string()); effect.find(' ') == std::string::npos) m_effectNames.push_back(effect);
        std::sort(m_effectNames.begin(), m_effectNames.end());
    }
    ImGui::BeginDisabled(m_effectNames.empty());
    if (ImGui::Button(tr("Add effect"))) {
        ImportEffect line;
        line.effect = m_effectNames.front(), line.point = settings.attach.back().name;
        settings.effects.push_back(line);
        changed = true;
    }
    ImGui::EndDisabled();
    if (m_effectNames.empty()) ImGui::SetItemTooltip("%s", tr("This project has no effects. Make them in MkFx."));
    ImGui::EndDisabled();
    if (changed) saveImport(model);
    ImGui::EndDisabled();
    ImGui::PopID();
}

} // namespace mkrender::tool
