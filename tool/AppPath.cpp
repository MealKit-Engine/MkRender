// MkRender window: copies of a model or prefab along a path object (PathPlace.h), for roads and fences.
#include "AppShared.h"

namespace mkrender::tool {

namespace {
bool isPrefabAsset(const std::string& asset) { return lower(utf8Of(pathOf(asset).extension())) == ".prefab"; }
} // namespace

bool App::pathAssetBox(const std::string& asset, Vec3& lo, Vec3& hi) {
    if (!isPrefabAsset(asset)) {
        const ModelEntry& m = m_assets.model(asset);
        lo = m.boundsMin, hi = m.boundsMax;
        return m.ok;
    }
    const Scene* prefab = m_prefabs.get(asset);
    if (!prefab) return false;
    bool any = false;
    for (const Entity& e : prefab->entities) {
        Vec3 a, b;
        if (!entityBounds(e, a, b)) continue;
        const Transform w = worldTransform(*prefab, e);
        for (int corner = 0; corner < 8; ++corner) {
            const Vec3 p{(corner & 1 ? b.x : a.x) * w.scale.x, (corner & 2 ? b.y : a.y) * w.scale.y, (corner & 4 ? b.z : a.z) * w.scale.z};
            const Vec3 q = w.position + rotate(w.rotation, p);
            lo = any ? Vec3{std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)} : q;
            hi = any ? Vec3{std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)} : q;
            any = true;
        }
    }
    return any;
}

void App::placeAlongPath(u32 pathId) {
    endEditStep();
    const Entity* found = m_scene.find(pathId);
    if (!found || !found->is(kKindPath)) return;
    const Entity path = *found; // the list changes below
    if (m_alongAsset.empty()) {
        say(trn("Choose a model or prefab to place along the path first"));
        return;
    }
    const bool prefab = isPrefabAsset(m_alongAsset);
    const std::string asset = m_alongAsset;
    Vec3 lo, hi;
    if (!pathAssetBox(asset, lo, hi)) {
        say(trn("Cannot place %s: %s"), asset.c_str(), prefab ? m_prefabs.error(asset).c_str() : m_assets.model(asset).error.c_str());
        return;
    }
    const std::vector<PathPiece> pieces = piecesAlongPath(m_scene, path, lo, hi, !prefab, m_along);
    const Scene source = prefab ? *m_prefabs.get(asset) : Scene{};
    const size_t each = prefab ? source.entities.size() : 1;
    if (pieces.empty()) {
        say(trn("Nothing to place: the path is shorter than one copy"));
        return;
    }
    if (pieces.size() * each > kMaxPathPieces) {
        say(trn("That is more than %u objects: use a larger spacing"), static_cast<unsigned>(kMaxPathPieces));
        return;
    }
    const std::vector<u32> ids = m_edit.reserveIds(pieces.size() * each);
    if (std::find(ids.begin(), ids.end(), 0u) != ids.end()) {
        coeditNotice("No free object ids from the host yet: try again in a moment");
        return;
    }
    const std::string folder = pathSetFolder(path);
    const char* kind = m_alongKind == 2 ? kKindDecoration : m_alongKind == 1 || !prefab ? kKindSolid : nullptr; // nullptr: as in the prefab
    std::vector<Entity> made;
    for (size_t i = 0; i < pieces.size(); ++i) {
        const PathPiece& piece = pieces[i];
        if (!prefab) {
            Entity e = makeEntity(kind);
            e.id = ids[i];
            e.name = utf8Of(pathOf(asset).stem());
            e.model = asset;
            e.color = 0xFFFFFFFF;
            e.position = piece.position;
            e.rotation = piece.rotation;
            (pathStretchAxis(m_along) == 0 ? e.scale.x : e.scale.z) = piece.stretch;
            made.push_back(std::move(e));
            continue;
        }
        Scene stretched = source;
        const std::vector<size_t> scaled = stretchPrefab(stretched, pathStretchAxis(m_along), piece.stretch);
        Scene placed;
        const auto first = ids.begin() + static_cast<std::ptrdiff_t>(i * each);
        placePrefab(placed, stretched, {piece.position, piece.rotation, {1, 1, 1}}, {first, first + static_cast<std::ptrdiff_t>(each)}, asset);
        for (const size_t k : scaled) placed.entities[k].overrides.push_back("scale"); // or the next update takes it back
        for (size_t k = 0; k < placed.entities.size(); ++k) {
            Entity& e = placed.entities[k];
            if (kind && (e.is(kKindSolid) || e.is(kKindDecoration)) && !e.is(kind)) {
                e.kind = kind;
                e.overrides.push_back("kind");
            }
            made.push_back(std::move(e));
        }
    }
    for (Entity& e : made) {
        e.folder = folder;
        if (!path.layer.empty()) e.layer = path.layer;
    }
    const size_t before = pathSet(m_scene, pathId).size();
    removePathSet(m_edit, m_scene, pathId);
    const size_t count = made.size();
    createGroup(std::move(made));
    endEditStep();
    syncSelection();
    say(trn("Placed %u objects along %s (%u replaced)"), static_cast<unsigned>(count), path.name.c_str(), static_cast<unsigned>(before));
}

void App::drawPlaceAlongPath(const Entity& path) {
    form::section(tr("Place along path"));
    if (m_alongFor != path.id) { // a path with a set: start from what it is made of
        m_alongFor = path.id;
        const std::vector<u32> set = pathSet(m_scene, path.id);
        if (const Entity* first = set.empty() ? nullptr : m_scene.find(set.front())) {
            const std::string asset = first->prefab ? first->prefab.file : first->model;
            if (!asset.empty()) m_alongAsset = asset;
        }
    }
    row(tr("Model or prefab"));
    if (ImGui::BeginCombo("##alongAsset", m_alongAsset.empty() ? tr("(choose)") : m_alongAsset.c_str(), ImGuiComboFlags_HeightLarge)) {
        static char search[64];
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
            m_alongFiles = m_assets.modelFiles();
            for (const std::string& file : m_assets.files(".prefab")) m_alongFiles.push_back(file);
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##search", tr("Search"), search, sizeof(search));
        const std::string s = lower(search);
        for (const std::string& file : m_alongFiles)
            if ((s.empty() || lower(file).find(s) != std::string::npos) && ImGui::Selectable(file.c_str(), file == m_alongAsset)) m_alongAsset = file;
        ImGui::EndCombo();
    }
    const bool prefab = !m_alongAsset.empty() && isPrefabAsset(m_alongAsset);
    bool endToEnd = m_along.spacing <= 0.0f;
    row(tr("End to end"));
    if (checkbox("##endToEnd", &endToEnd)) {
        Vec3 lo, hi;
        const f32 own = !m_alongAsset.empty() && pathAssetBox(m_alongAsset, lo, hi) ? pathModelLength(lo, hi, m_along) : 0.0f;
        m_along.spacing = endToEnd ? 0.0f : own > 0.05f ? own : 2.0f;
    }
    ImGui::SetItemTooltip("%s", tr("Each copy starts where the one before ends"));
    if (!endToEnd) {
        row(tr("Spacing"));
        ImGui::DragFloat("##spacing", &m_along.spacing, 0.05f, 0.05f, 1000.0f, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
    }
    row(tr("Stretch to fit"));
    checkbox("##stretch", &m_along.stretch);
    ImGui::SetItemTooltip("%s", endToEnd ? tr("A whole number of copies, made longer or shorter to fill the path") : tr("The spacing changes a little so that a copy stands at both ends"));
    const char* axes[] = {"+Z", "+X", "-Z", "-X"};
    row(tr("Forward axis"));
    ImGui::Combo("##forward", &m_along.forward, axes, 4);
    ImGui::SetItemTooltip("%s", tr("The model's axis that points along the path"));
    row(tr("Side offset"));
    ImGui::DragFloat("##side", &m_along.side, 0.05f, -1000.0f, 1000.0f, "%.2f m");
    ImGui::SetItemTooltip("%s", tr("Positive: to the right of the walking direction"));
    row(tr("Height offset"));
    ImGui::DragFloat("##height", &m_along.height, 0.02f, -1000.0f, 1000.0f, "%.2f m");
    row(tr("Follow the slope"));
    checkbox("##tilt", &m_along.tilt);
    ImGui::SetItemTooltip("%s", tr("Off: the copies stay upright, like fence posts"));
    const char* kindNames[] = {tr("As in the prefab"), tr("Solid (collides)"), tr("Decoration (no collision)")};
    const int collision = prefab ? std::max(m_alongKind, 0) : m_alongKind == 2 ? 2 : 1;
    row(tr("Collision"));
    if (ImGui::BeginCombo("##collision", kindNames[collision])) {
        for (int i = prefab ? 0 : 1; i < 3; ++i)
            if (ImGui::Selectable(kindNames[i], i == collision)) m_alongKind = i;
        ImGui::EndCombo();
    }
    const size_t placed = pathSet(m_scene, path.id).size();
    ImGui::BeginDisabled(m_alongAsset.empty());
    if (ImGui::Button(placed ? tr("Place again") : tr("Place along path"))) m_alongRequest = path.id; // after the inspector's own change
    ImGui::EndDisabled();
    if (placed) ImGui::TextDisabled(tr("Replaces the %u objects in the folder %s"), static_cast<unsigned>(placed), pathSetFolder(path).c_str());
}

} // namespace mkrender::tool
