// MkRender window: Character Setup. Makes a dropped-in model a character of the game (CharacterSetup.h) and says what is left to do by hand.
#include "AppShared.h"

#include "Lights.h"

#include <mkcontract/Files.h>

namespace mkrender::tool {

bool App::characterModel(const std::string& path) {
    const ModelEntry& m = m_assets.model(path);
    return m.ok && m.skinned() && !m.skeleton.human.empty();
}

// The start scene is the one in the editor: its light changes there, as a step of its own undo
bool App::startSceneOpen() const {
    const std::string start = mkcontract::readKey(mkcontract::joinPath(m_project, "mealkit.project"), "scene");
    return !start.empty() && !m_path.empty() && m_assets.relative(m_path) == start;
}

void App::openCharacter(const std::string& model) {
    if (m_project.empty() || coeditBlocks("Setting up a character")) return;
    const ModelEntry& entry = m_assets.model(model);
    if (!entry.ok || !entry.skinned()) {
        say(trn("%s has no skeleton, so it can't be a character"), model.c_str());
        return;
    }
    CharacterUi& c = m_character;
    c = {};
    c.show = true;
    c.model = model;
    character::Facts& f = c.facts;
    f.path = model;
    f.vrm = vrmAbout(m_assets.resolve(model));
    f.height = entry.boundsMax.y - std::min(entry.boundsMin.y, 0.0f);
    f.radius = std::clamp(f.height * 0.17f, 0.05f, 0.5f);
    f.triangles = entry.triangles;
    f.materials = static_cast<u32>(entry.materialData.size());
    for (const MaterialData& m : entry.materialData) {
        f.toonMaterials += m.features & kMaterialToon ? 1u : 0u;
        f.unlitMaterials += m.features & kMaterialUnlit ? 1u : 0u;
    }
    f.textureSize = entry.textureSize;
    f.materialNames = entry.materialNames;
    f.skeleton = entry.skeleton;
    for (const AnimationClip& clip : entry.clips) f.clips.push_back(clip.name);
    for (const ShapeKey& key : entry.shapeKeys) f.shapeKeys.push_back(key.name);
    c.slots = character::projectSlots(m_project);
    if (!c.slots.empty()) c.options.slot = c.slots.front().model;
}

void App::setUpCharacter() {
    CharacterUi& c = m_character;
    if (coeditBlocks("Setting up a character")) return;
    c.options.openScene = startSceneOpen();
    character::Plan plan = character::plan(m_project, c.facts, c.options);
    c.error = plan.error.empty() ? character::apply(m_project, plan.changes) : plan.error;
    if (!c.error.empty()) return;
    c.done = true;
    c.changes = std::move(plan.changes);
    c.notes = std::move(plan.notes);
    if (plan.sceneLook && m_scene.environment.postValue("toneMapping") != "false") {
        c.look = m_scene.environment;
        Environment env = m_scene.environment;
        setAnimeLook(env);
        endEditStep();
        m_edit.update(m_scene.environment, env);
        endEditStep();
        c.lookText = environmentLines(m_scene.environment);
        c.notes.push_back({character::Note::Done, "scene", tr("The open scene has the anime look now: light that shows the painted colors. Save it to keep that.")});
    }
    // The one that was dropped into the scene breathes instead of spreading its arms
    for (const Entity& e : m_scene.entities) {
        if (e.model != c.model) continue;
        if (!c.options.slot.empty() && std::none_of(c.notes.begin(), c.notes.end(), [](const auto& n) { return n.id == "placed"; }))
            c.notes.push_back({character::Note::Info, "placed", tr("The one in the scene only stands there, the players bring their own. Delete it if you don't need it.")});
        if (!e.field("anim").empty() || std::none_of(c.notes.begin(), c.notes.end(), [](const auto& n) { return n.id == "animations"; })) continue;
        Entity idle = e;
        idle.setField("anim", "idle");
        m_edit.update(Entity(e), idle);
        c.idle.push_back(e.id);
    }
    endEditStep();
    characterFilesChanged();
    say(trn("%s is set up as a character: %u files changed"), c.model.c_str(), static_cast<unsigned>(c.changes.size()));
}

void App::undoCharacter() {
    CharacterUi& c = m_character;
    std::vector<std::string> kept;
    c.error = character::undo(m_project, c.changes, kept);
    for (const Entity& e : m_scene.entities) {
        if (std::find(c.idle.begin(), c.idle.end(), e.id) == c.idle.end() || e.model != c.model || e.field("anim") != "idle") continue;
        Entity still = e;
        still.setField("anim", "");
        m_edit.update(Entity(e), still);
    }
    endEditStep();
    if (!c.lookText.empty() && environmentLines(m_scene.environment) == c.lookText) {
        endEditStep();
        m_edit.update(m_scene.environment, c.look);
        endEditStep();
    }
    characterFilesChanged();
    c.done = false;
    c.changes.clear(), c.notes.clear(), c.lookText.clear(), c.idle.clear();
    if (kept.empty()) say(trn("Character setup undone"));
    for (const std::string& file : kept) say(trn("%s has changed since, so it was left as it is"), file.c_str());
}

void App::characterFilesChanged() {
    const std::string& model = m_character.model;
    m_imports[model] = {};
    std::erase_if(m_importUndo, [&](const auto& step) { return step.first == model; }); // older than what was written now
    m_reimport.insert(model);
    m_assets.rescan();
    m_assetLists.clear();
}

// An object with the model, placed if the scene has none: what the Inspector and the Animation window work on
void App::selectCharacter() {
    for (const Entity& e : m_scene.entities)
        if (e.model == m_character.model) return select(e.id);
    placeAsset(m_character.model, m_pivot);
}

void App::drawCharacter() {
    CharacterUi& c = m_character;
    if (!c.show) return;
    const float dpi = form::dpi();
    ImGui::SetNextWindowSizeConstraints(ImVec2(560.0f * dpi, 0.0f), ImVec2(560.0f * dpi, ImGui::GetMainViewport()->WorkSize.y * 0.9f));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), c.center > 0 ? ImGuiCond_Always : ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    c.center = std::max(c.center - 1, 0);
    if (!ImGui::Begin((std::string(tr("Character Setup")) + "###CharacterSetup").c_str(), &c.show, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    using character::Note;
    const character::Facts& f = c.facts;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted((f.vrm.name.empty() ? utf8Of(pathOf(c.model).filename()) : f.vrm.name).c_str());
    if (!f.vrm.authors.empty()) ImGui::TextDisabled(tr("by %s"), f.vrm.authors.c_str());
    ImGui::TextDisabled(tr("%.2f m tall, %u triangles, %u materials"), static_cast<double>(f.height), f.triangles, f.materials);
    ImGui::Spacing();
    bool setUp = false, undo = false;
    if (!c.done) {
        if (c.slots.empty()) {
            ImGui::TextUnformatted(tr("Sets up its animations, toon look, hair and collision."));
        } else {
            ImGui::TextUnformatted(tr("Sets up its animations, toon look, hair and collision, and puts it into the game."));
            row(tr("In the game it is"));
            const auto chosen = std::find_if(c.slots.begin(), c.slots.end(), [&](const character::Slot& s) { return s.model == c.options.slot; });
            if (ImGui::BeginCombo("##slot", chosen == c.slots.end() ? tr("Nobody yet (only for scenes)") : chosen->label.c_str())) {
                for (const character::Slot& s : c.slots) {
                    if (ImGui::Selectable(s.label.c_str(), s.model == c.options.slot)) c.options.slot = s.model;
                    if (!s.now.empty()) ImGui::SetItemTooltip(tr("Now: %s"), s.now.c_str());
                }
                if (ImGui::Selectable(tr("Nobody yet (only for scenes)"), c.options.slot.empty())) c.options.slot.clear();
                ImGui::EndCombo();
            }
        }
        row(tr("Also change"));
        ImGui::BeginGroup();
        checkbox(tr("The start scene's light"), &c.options.scene);
        ImGui::SetItemTooltip("%s", tr("Anime look: light and tone mapping that show the painted colors. A scene with a look of its own stays as it is"));
        if (c.slots.size() == 1 && !c.options.slot.empty()) {
            checkbox(tr("The height of the game's body"), &c.options.body);
            ImGui::SetItemTooltip("%s", tr("What the character bumps into things with, as tall as the character itself. This changes the rules of the game, so recordings made before no longer play"));
        }
        ImGui::EndGroup();
        ImGui::Spacing();
        if (!c.error.empty()) ImGui::TextColored(mkkit::warning(), "%s", c.error.c_str());
        if (mkkit::actionButton(kIconPlay, tr("Set up"), {.primary = true, .iconFont = iconFont})) setUp = true;
        ImGui::SameLine();
        if (mkkit::actionButton(kIconCancel, tr("Not now"), {.iconFont = iconFont})) c.show = false;
    } else {
        const auto list = [&](Note::Kind kind, const char* title) {
            if (std::none_of(c.notes.begin(), c.notes.end(), [&](const Note& n) { return n.kind == kind; })) return;
            form::section(title);
            for (size_t i = 0; i < c.notes.size(); ++i) {
                const Note& n = c.notes[i];
                if (n.kind != kind) continue;
                ImGui::PushID(static_cast<int>(i));
                ImGui::PushStyleColor(ImGuiCol_Text, kind == Note::Hand ? mkkit::warning() : ImGui::GetStyleColorVec4(ImGuiCol_Text));
                ImGui::Bullet();
                ImGui::PopStyleColor();
                ImGui::SameLine();
                ImGui::TextUnformatted(n.text.c_str());
                if (kind == Note::Hand) {
                    ImGui::Indent();
                    if (n.id == "bones" && ImGui::SmallButton(tr("Animation window"))) selectCharacter(), m_showAnim = true;
                    if ((n.id == "clips" || n.id == "textures" || n.id == "body") && ImGui::SmallButton(tr("Show it in the Inspector"))) selectCharacter(), m_shell.dock.show("Inspector");
                    ImGui::Unindent();
                }
                ImGui::PopID();
            }
        };
        if (std::none_of(c.notes.begin(), c.notes.end(), [](const Note& n) { return n.kind == Note::Hand; })) ImGui::TextUnformatted(tr("Ready. Nothing is left to do by hand."));
        list(Note::Hand, tr("Needs your hand"));
        list(Note::Done, tr("Done"));
        list(Note::Info, tr("Good to know"));
        ImGui::Spacing();
        if (!c.error.empty()) ImGui::TextColored(mkkit::warning(), "%s", c.error.c_str());
        if (mkkit::actionButton(kIconCancel, tr("Close"), {.primary = true, .iconFont = iconFont})) c.show = false;
        ImGui::SameLine();
        if (mkkit::actionButton(kIconDiscard, tr("Undo setup"), {.iconFont = iconFont})) undo = true;
        ImGui::SetItemTooltip("%s", tr("Puts the changed files back. Files you changed since stay as they are"));
    }
    ImGui::PopTextWrapPos();
    ImGui::End();
    if (setUp) setUpCharacter();
    if (undo) undoCharacter();
    if (setUp || undo) c.center = 3;
}

} // namespace mkrender::tool
