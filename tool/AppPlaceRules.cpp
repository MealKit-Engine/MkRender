// MkRender window: placement rules of a scatter layer (PlaceRules.h): the settings in the inspector, what the rules look at, and running them.
// What a run changes are ordinary edit ops, so it is undone, saved and shared in a session like any other edit.
#include "AppShared.h"
#include "AssetOps.h"

#include <sstream>

namespace mkrender::tool {
using namespace detail;
namespace {

PlaceDensity densityOf(const Entity& layer) { // the brush's own settings
    PlaceDensity d;
    parseFloat(layer.field("density"), d.density);
    parseFloat(layer.field("minScale"), d.minScale);
    parseFloat(layer.field("maxScale"), d.maxScale);
    d.randomYaw = layer.field("randomYaw") != "false";
    return d;
}

// What an object made by a run looks like, in the `last` words of the rules
// The layer's models and lean as the scene has them
struct Looks {
    std::vector<ScatterModel> models;
    f32 align = 0.0f;
};
Looks looksOf(const Entity& layer) {
    Looks l;
    f32 weight = 1.0f;
    parseFloat(layer.field("modelWeight"), weight);
    parseFloat(layer.field("align"), l.align);
    l.models = scatterModels(layer.field("model"), weight, layer.field("models"));
    return l;
}

// "<model>[ + <material>][ && <align> <weight> <models>]": the part after && only for a mix or a lean, so one upright model reads as ever
std::string placedName(const Entity& layer) {
    const std::string material = layer.field("material");
    std::string name = layer.field("model") + (material.empty() ? "" : " + " + material);
    const Looks l = looksOf(layer);
    if (l.models.size() > 1 || l.align > 0.0f) name += " && " + floatText(l.align) + " " + floatText(l.models[0].weight) + " " + scatterModelsText(l.models);
    return name;
}
void parsePlacedName(const std::string& name, Looks& looks, std::string& material) {
    const size_t mix = name.find(" && ");
    const std::string head = name.substr(0, mix);
    const size_t plus = head.find(" + ");
    material = plus == std::string::npos ? "" : head.substr(plus + 3);
    f32 weight = 1.0f;
    std::string more;
    looks.align = 0.0f;
    if (mix != std::string::npos) {
        std::istringstream in(name.substr(mix + 4));
        in >> looks.align >> weight;
        std::getline(in >> std::ws, more);
    }
    looks.models = scatterModels(head.substr(0, plus), weight, more);
}
TextFields placedFields(const char* kind, const std::string& material) {
    TextFields f = defaultFields(kind);
    if (!material.empty()) {
        const auto it = std::find_if(f.begin(), f.end(), [](const auto& l) { return l.first == "material"; });
        if (it != f.end()) it->second = material;
        else f.push_back({"material", material});
    }
    return f;
}

// Everything that changes where things go
std::string rulesKey(const Entity& e) {
    std::string key = e.field(kRulesField);
    for (const char* f : {"density", "minScale", "maxScale", "randomYaw", "model", "modelWeight", "models", "align", "material"}) key += "|" + e.field(f);
    return key;
}

} // namespace

void App::replaceScatter(const std::string& file, const std::vector<ScatterInstance>& items) {
    const std::vector<ScatterInstance>& now = m_assets.scatter(file).items;
    const std::string text = assetops::itemsText(items, 0);
    if (assetops::itemsText(now, 0) == text && m_assets.scatter(file).error.empty()) return;
    const bool any = !now.empty();
    m_assets.scatterEdit(file); // a new file is written even when it stays empty
    sendBrushBase(file, 't');
    if (any) m_edit.applyOpen(Op{OpType::Asset, 0, file, {}, 0, "c"});
    if (!text.empty()) m_edit.applyOpen(Op{OpType::Asset, 0, file, text, 0, "a"});
}

// ---------------------------------------------------------------- What the rules look at
bool App::placeSite(const Entity& layer, const PlaceRules& rules, PlaceSite& site) {
    // Layers run in the order of the scene. What this one or a later one placed doesn't count, or a second run would give something else
    std::set<u32> later;
    bool found = false;
    for (const Entity& e : m_scene.entities) {
        if (e.id == layer.id) found = true;
        if (found && e.is(kKindScatter)) later.insert(e.id);
    }
    struct Solid {
        const Entity* e;
        Footprint f;
        bool terrain;
        int object; // index in site.objects
        // A terrain's ground, looked up once: there are many spots to ask for
        Transform w;
        const Heightmap* map = nullptr;
        const Splatmap* splat[2] = {};
    };
    auto solids = std::make_shared<std::vector<Solid>>();
    bool any = false;
    const auto grow = [&](Vec3 lo, Vec3 hi) {
        site.lo = any ? Vec3{std::min(site.lo.x, lo.x), 0, std::min(site.lo.z, lo.z)} : lo;
        site.hi = any ? Vec3{std::max(site.hi.x, hi.x), 0, std::max(site.hi.z, hi.z)} : hi;
        any = true;
    };
    bool terrains = false;
    for (const Entity& e : m_scene.entities) { // hidden ones too: hiding is for the view
        const Transform w = worldTransform(m_scene, e);
        if (e.is(kKindPath)) {
            if (std::vector<Vec3> line = pathLine(m_scene, e); !line.empty() && e.id != rules.inside) site.paths.push_back(std::move(line));
            continue;
        }
        if (e.is(kKindSpawn)) site.spawns.push_back(w.position);
        if (e.is(kKindWater)) site.water.push_back(footprint(w, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}));
        if (e.is(kKindScatter) && e.id != layer.id && !later.count(e.id) && rules.awayLayers && !e.field("file").empty())
            for (const ScatterInstance& s : m_assets.scatter(e.field("file")).items) site.layers.push_back(s.position);
        if (isMarker(e) || isArea(e) || e.is(kKindScatter) || e.is(kKindSprite) || e.is(kKindTilemap) || e.is(kKindGroup) || later.count(placedBy(e))) continue;
        const bool terrain = e.is(kKindTerrain);
        Vec3 lo, hi;
        if (!entityBounds(e, lo, hi)) continue;
        Footprint f = footprint(w, lo, hi);
        if (terrain || !rules.terrainOnly) grow(f.lo, f.hi);
        terrains |= terrain;
        if (!terrain) site.objects.push_back(f);
        Solid s{&e, std::move(f), terrain, terrain ? -1 : static_cast<int>(site.objects.size()) - 1, w};
        if (terrain) {
            s.map = m_assets.heightmap(e.field("heightmap"));
            if (!s.map) continue;
            for (int map = 0; map < 2; ++map)
                if (const std::string file = e.field(map ? "splatmap2" : "splatmap"); !file.empty()) s.splat[map] = m_assets.splatmap(file);
        }
        solids->push_back(std::move(s));
    }
    if (!any) {
        m_rulesNote = rules.terrainOnly && !terrains ? tr("There is no terrain in the scene. Turn off Only on terrain to use floors and other objects.")
                                                     : tr("There is nothing in the scene to place things on.");
        return false;
    }
    if (rules.inside) {
        const Entity* area = m_scene.find(rules.inside);
        if (area && area->is(kKindPath)) {
            site.region = pathLine(m_scene, *area);
        } else if (area) {
            Vec3 lo{-0.5f, -0.5f, -0.5f}, hi{0.5f, 0.5f, 0.5f};
            entityBounds(*area, lo, hi);
            site.region = footprint(worldTransform(m_scene, *area), lo, hi).outline;
        }
        if (site.region.size() < 3) {
            m_rulesNote = tr("The object that Only inside names is gone, or is no closed path or box.");
            return false;
        }
        Vec3 lo = site.region[0], hi = lo;
        for (const Vec3& p : site.region) lo = {std::min(lo.x, p.x), 0, std::min(lo.z, p.z)}, hi = {std::max(hi.x, p.x), 0, std::max(hi.z, p.z)};
        site.lo = {std::max(site.lo.x, lo.x), 0, std::max(site.lo.z, lo.z)};
        site.hi = {std::min(site.hi.x, hi.x), 0, std::min(site.hi.z, hi.z)};
    }
    f32 top = -1e30f;
    for (const Solid& s : *solids) top = std::max(top, s.f.top);
    site.ground = [this, solids, top](f32 x, f32 z, PlaceGround& out) {
        const Vec3 eye{x, top + 1.0f, z};
        f32 best = 1e30f;
        const Solid* on = nullptr;
        for (const Solid& s : *solids) {
            if (x < s.f.lo.x || x > s.f.hi.x || z < s.f.lo.z || z > s.f.hi.z || eye.y - s.f.top > best) continue;
            Vec3 normal{0.0f, 1.0f, 0.0f};
            f32 d = -1.0f;
            if (s.terrain) {
                f32 y = 0.0f;
                if (!terrainHeightAt(*s.map, s.w.position, s.w.scale, x, z, &y)) continue;
                d = eye.y - y;
            } else {
                d = rayEntity(*s.e, eye, {0.0f, -1.0f, 0.0f}, false, &normal);
            }
            if (d < 0.0f || d >= best) continue;
            best = d;
            on = &s;
            out.normal = normal;
        }
        if (!on) return false;
        out.y = eye.y - best;
        out.terrain = on->terrain;
        out.object = on->object;
        if (!on->terrain) return true;
        const Transform& w = on->w;
        const f32 step = std::max(w.scale.x / static_cast<f32>(on->map->size), 0.01f); // the slope around the point, as rayEntity has it
        f32 left = out.y, right = out.y, back = out.y, front = out.y;
        terrainHeightAt(*on->map, w.position, w.scale, x - step, z, &left);
        terrainHeightAt(*on->map, w.position, w.scale, x + step, z, &right);
        terrainHeightAt(*on->map, w.position, w.scale, x, z - step, &back);
        terrainHeightAt(*on->map, w.position, w.scale, x, z + step, &front);
        out.normal = normalize(Vec3{left - right, 2.0f * step, back - front});
        const f32 u = (x - w.position.x) / w.scale.x + 0.5f, v = (z - w.position.z) / w.scale.z + 0.5f;
        for (int map = 0; map < 2; ++map) {
            if (!on->splat[map]) continue;
            const u32 weights = sampleSplatmap(*on->splat[map], u, v);
            for (int c = 0; c < 4; ++c) out.layers[static_cast<size_t>(map * 4 + c)] = static_cast<f32>((weights >> (c * 8)) & 0xFFu) / 255.0f;
        }
        return true;
    };
    return true;
}

// ---------------------------------------------------------------- Running
bool App::placeRulesRun(u32 layerId, bool nothing) {
    const auto failed = [&](std::string why) {
        m_rulesNote = std::move(why);
        return false;
    };
    const Entity* found = m_scene.find(layerId);
    if (!found || !found->is(kKindScatter)) return false;
    const Entity layer = *found; // the scene changes below
    PlaceRules rules;
    if (!parseRules(layer.field(kRulesField), rules)) return false;
    if (m_project.empty()) return failed(tr("Open a project first: what the rules place is saved in its assets."));
    const Looks looks = looksOf(layer);
    if (!nothing) {
        if (looks.models[0].model.empty()) return failed(tr("Choose a model for this layer first (Models)."));
        for (const ScatterModel& part : looks.models)
            if (const ModelEntry& m = m_assets.model(part.model); !m.ok) return failed(part.model + ": " + m.error);
    }
    const bool objects = rules.output != PlaceRules::Output::Looks;

    // The layer's two files. A copied layer still names those of the original, and so does a scene saved under another name: each gets its
    // own, or running the rules here would change the other one. A copy in the same scene starts empty, else what is there comes along
    const std::string wasFile = layer.field("file"), wasPlaced = layer.field(kPlacedField);
    std::string file = wasFile, placed = wasPlaced;
    bool shared = false;
    for (const Entity& e : m_scene.entities) {
        if (e.id == layer.id) break; // the first one keeps them
        shared |= e.is(kKindScatter) && !placed.empty() && e.field(kPlacedField) == placed;
    }
    const std::string stem = "terrain/" + sceneStem() + "_" + std::to_string(layer.id);
    const bool foreign = !placed.empty() && placed != stem + "_placed.scatter";
    if (file.empty() || placed.empty() || shared || foreign) {
        if (coeditBlocks("The first run of placement rules")) return failed(tr("The first run of a layer isn't possible during a co-edit session: run it once before you start one."));
        if (file.empty() || shared || foreign) file = stem + ".scatter";
        placed = stem + "_placed.scatter";
        if (shared) rules.ran = false;
    }
    const bool newFile = wasFile != file;
    const bool empty = newFile && (wasFile.empty() || shared);

    PlaceSite site;
    if (!nothing && !placeSite(layer, rules, site)) return false;

    // What is there now, in the form of the last run
    const std::vector<ScatterInstance> record = rules.ran && !wasPlaced.empty() ? m_assets.scatter(wasPlaced).items : std::vector<ScatterInstance>{};
    const std::vector<ScatterInstance> looksNow = empty ? std::vector<ScatterInstance>{} : m_assets.scatter(wasFile).items;
    const std::vector<u32> setIds = placedSet(m_scene, layer.id);
    std::vector<ScatterInstance> setNow;
    std::vector<u8> setChanged;
    {
        Looks was;
        std::string wasMaterial;
        parsePlacedName(rules.ranModel, was, wasMaterial);
        const std::vector<ScatterGround> grounds = was.align > 0.0f ? scatterGrounds() : std::vector<ScatterGround>{};
        const PlacedLean lean{grounds.data(), grounds.size(), was.align, rules.sink};
        const TextFields solid = placedFields(kKindSolid, wasMaterial), decoration = placedFields(kKindDecoration, wasMaterial);
        for (const u32 id : setIds) {
            ScatterInstance s;
            const Entity& object = *m_scene.find(id);
            const std::string& wasModel = was.models[scatterPick(was.models, worldTransform(m_scene, object).position)].model;
            setChanged.push_back(!placedInstance(m_scene, object, wasModel, solid, decoration, s, lean));
            setNow.push_back(s);
        }
    }
    const PlacedBefore before = rules.ranObjects ? placedBefore(setNow, setChanged, record, rules.ranCell) : placedBefore(looksNow, {}, record, rules.ranCell);
    std::vector<ScatterInstance> taken = before.byHand; // handwork in either form
    if (rules.ranObjects) taken.insert(taken.end(), looksNow.begin(), looksNow.end());
    else taken.insert(taken.end(), setNow.begin(), setNow.end());

    const PlaceDensity density = densityOf(layer);
    PlaceResult result;
    if (!nothing) {
        result = placeByRules(rules, density, site, taken, before.cleared, objects ? kMaxPlacedObjects : kMaxPlacedLooks);
        if (result.tooMany)
            return failed(trf("That would be more than %u things: use a lower density, or Only inside.", static_cast<unsigned>(objects ? kMaxPlacedObjects : kMaxPlacedLooks)));
    }
    const char* kind = rules.output == PlaceRules::Output::Decoration ? kKindDecoration : kKindSolid;
    bool renew = rules.ranObjects != objects;
    if (objects && rules.ranObjects) {
        renew |= rules.ranModel != placedName(layer);
        for (const size_t i : before.made) renew |= !m_scene.find(setIds[i])->is(kind);
    }
    const PlaceUpdate update = placeUpdate(rules.ranObjects ? setNow : looksNow, before, result.items, renew);

    std::vector<u32> ids;
    if (objects && !update.add.empty()) {
        ids = m_edit.reserveIds(update.add.size());
        if (std::find(ids.begin(), ids.end(), 0u) != ids.end()) return failed(tr("No free object ids from the host yet: try again in a moment."));
    }

    // ---- From here on everything works out
    if (newFile) {
        m_edit.setField(layer.id, "file", file);
        replaceScatter(file, looksNow); // a file of that name may be there from a layer that is gone
    }
    if (layer.field(kPlacedField) != placed) m_edit.setField(layer.id, kPlacedField, placed);
    if (rules.ranObjects) {
        for (const size_t i : update.remove) m_edit.remove(setIds[i]);
    } else if (!update.remove.empty()) {
        std::string at;
        for (const size_t i : update.remove) at += (at.empty() ? "" : ";") + std::to_string(i);
        sendBrushBase(file, 't');
        m_edit.applyOpen(Op{OpType::Asset, 0, file, at, 0, "x"});
    }
    if (objects) {
        const TextFields fields = placedFields(kind, layer.field("material"));
        std::vector<Entity> made;
        const std::vector<ScatterGround> grounds = looks.align > 0.0f ? scatterGrounds() : std::vector<ScatterGround>{};
        for (size_t i = 0; i < update.add.size(); ++i) {
            const ScatterInstance& at = update.add[i];
            made.push_back(placedEntity(layer, rules, looks.models[scatterPick(looks.models, at.position)].model, at, fields,
                                        scatterUp(grounds.data(), grounds.size(), at, looks.align)));
            made.back().id = ids[i];
        }
        createGroup(std::move(made));
    } else if (!update.add.empty()) {
        sendBrushBase(file, 't');
        m_edit.applyOpen(Op{OpType::Asset, 0, file, assetops::itemsText(update.add, 0), 0, "a"});
    }
    replaceScatter(placed, update.record);
    rules.ran = true;
    rules.ranObjects = objects;
    rules.ranCell = density.cell();
    rules.ranModel = placedName(layer);
    m_edit.setField(layer.id, kRulesField, rulesText(rules));

    // ---- What to say about it
    m_rulesNote = trf("%u placed: %u new, %u taken away", static_cast<unsigned>(result.items.size()), static_cast<unsigned>(update.add.size()), static_cast<unsigned>(update.remove.size()));
    if (!taken.empty()) m_rulesNote += "\n" + trf("%u placed by hand stay as they are", static_cast<unsigned>(taken.size()));
    if (!before.cleared.empty()) m_rulesNote += "\n" + trf("%u spots emptied by hand stay empty", static_cast<unsigned>(before.cleared.size()));
    if (!nothing) {
        const struct { PlaceNo why; const char* text; } reasons[] = {
            {PlaceNo::Ground, tr("no ground")}, {PlaceNo::Slope, tr("slope")}, {PlaceNo::Height, tr("height")}, {PlaceNo::Paint, tr("ground layer")},
            {PlaceNo::Paths, tr("paths")}, {PlaceNo::Objects, tr("objects")}, {PlaceNo::Water, tr("water")}, {PlaceNo::Spawns, tr("spawn points")},
            {PlaceNo::Layers, tr("other layers")}, {PlaceNo::Clumps, tr("groups")}};
        std::string why;
        for (const auto& r : reasons)
            if (const size_t n = result.no[static_cast<size_t>(r.why)]) why += (why.empty() ? "" : ", ") + std::string(r.text) + " " + std::to_string(n);
        if (!why.empty()) m_rulesNote += "\n" + trf("Spots turned down: %s", why.c_str());
    }
    return true;
}

void App::runPlaceRules(const std::vector<u32>& layers) {
    for (const u32 id : layers) {
        m_rulesFor = id;
        m_rulesFailed = !placeRulesRun(id, false);
        if (m_rulesFailed) break;
    }
    syncSelection();
}

void App::runAllPlaceRules() {
    endEditStep();
    const std::vector<u32> layers = ruleLayers(m_scene);
    runPlaceRules(layers);
    endEditStep();
    if (m_rulesFailed) {
        const Entity* e = m_scene.find(m_rulesFor);
        say(trn("Placement rules of %s: %s"), e ? e->name.c_str() : "?", m_rulesNote.c_str());
    } else {
        say(trn("Ran the placement rules of %u layers"), static_cast<unsigned>(layers.size()));
    }
}

void App::clearPlaced(u32 layerId) {
    endEditStep();
    m_rulesFor = layerId;
    m_rulesFailed = !placeRulesRun(layerId, true);
    syncSelection();
}

void App::forgetCleared(u32 layerId) {
    const Entity* e = m_scene.find(layerId);
    if (!e) return;
    endEditStep();
    const std::string placed = e->field(kPlacedField);
    // Spots emptied since the last run aren't written down yet: a run does that
    if (!placeRulesRun(layerId, false)) {
        m_rulesFor = layerId, m_rulesFailed = true;
        return;
    }
    std::vector<ScatterInstance> record = m_assets.scatter(placed).items;
    std::erase_if(record, isCleared);
    replaceScatter(placed, record);
    runPlaceRules({layerId});
}

// ---------------------------------------------------------------- Inspector
void App::watchPlaceRules(const Entity& before, const Entity& after) {
    if (!after.is(kKindScatter)) return;
    PlaceRules rules;
    if (!parseRules(after.field(kRulesField), rules)) {
        m_rulesTouched = false;
        return;
    }
    if (rulesKey(before) != rulesKey(after)) m_rulesTouched = true;
    if (!m_rulesTouched || ImGui::IsAnyItemActive()) return; // while a slider is dragged: once, at its end, so it is one undo step with the change
    m_rulesTouched = false;
    if (m_rulesLive && rules.ran && !m_edit.session() && m_rulesAsk == RulesAsk::None) m_rulesAsk = RulesAsk::Run;
}

void App::drawPlaceRules(Entity& e) {
    if (!inspectorSection("rules", tr("Placement rules"))) return;
    if (m_rulesFor != e.id) m_rulesFor = e.id, m_rulesNote.clear(), m_rulesFailed = false, m_rulesTouched = false;
    PlaceRules r;
    if (!parseRules(e.field(kRulesField), r)) {
        if (iconButton(kIconAdd, tr("Fill by rules"), tr("Places the layer's model over the level by rules such as gentle slopes only, none near paths. What you paint or erase by hand stays")))
            e.setField(kRulesField, rulesText(PlaceRules{}));
        return;
    }
    const PlaceRules was = r;
    const f32 left = ImGui::GetStyle().ItemInnerSpacing.x;
    const auto rule = [&](const char* label, const char* about, bool& on, auto&& numbers) {
        ImGui::PushID(label);
        form::label(label, about);
        checkbox("##on", &on);
        if (on) {
            ImGui::SameLine(0.0f, left);
            ImGui::SetNextItemWidth(-1.0f);
            numbers();
        }
        ImGui::PopID();
    };
    const auto meters = [](f32& v, f32 lo = 0.0f) { ImGui::DragFloat("##m", &v, 0.05f, lo, 10000.0f, "%.1f m", ImGuiSliderFlags_AlwaysClamp); };
    const auto groundLayer = [&](int& layer) {
        const Entity* terrain = nullptr;
        for (const Entity& o : m_scene.entities)
            if (!terrain && o.is(kKindTerrain) && !o.field("layers").empty()) terrain = &o;
        const ModelEntry* m = terrain ? &m_assets.model(terrain->field("layers")) : nullptr;
        const auto name = [&](int n) {
            const size_t i = static_cast<size_t>(n - 1);
            return m && i < m->materialNames.size() && !m->materialNames[i].empty() ? trf("Layer %d: %s", n, m->materialNames[i].c_str()) : trf("Layer %d", n);
        };
        if (ImGui::BeginCombo("##layer", name(layer).c_str())) {
            for (int n = 1; n <= 8; ++n)
                if (ImGui::Selectable(name(n).c_str(), n == layer)) layer = n;
            ImGui::EndCombo();
        }
    };

    const char* outputs[] = {tr("Looks only"), tr("Solid objects (collide)"), tr("Decoration objects")};
    row(tr("Place as"));
    int output = static_cast<int>(r.output);
    if (ImGui::Combo("##as", &output, outputs, 3)) r.output = static_cast<PlaceRules::Output>(output);
    ImGui::SetItemTooltip("%s", tr("Looks only: thousands of copies that players walk through, for grass and flowers. Objects: each one is an object of the scene you can select and move, for trees and rocks (2000 at most)"));
    f32 density = densityOf(e).density; // the brush uses the same field
    row(tr("Density (per m²)"));
    if (ImGui::DragFloat("##density", &density, 0.005f, 0.0001f, 100.0f, "%.4g", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic)) e.setField("density", floatText(density));
    ImGui::SetItemTooltip("%s", tr("How many on a square meter, before the rules: 2 for thick grass, 0.02 for trees about 7 m apart"));
    row(tr("Only on terrain"));
    checkbox("##terrain", &r.terrainOnly);
    ImGui::SetItemTooltip("%s", tr("Off: also on floors, roofs and other objects"));
    row(tr("Only inside"));
    const Entity* area = r.inside ? m_scene.find(r.inside) : nullptr;
    if (ImGui::BeginCombo("##inside", !r.inside ? tr("(everywhere)") : area ? area->name.c_str() : tr("(gone)"), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable(tr("(everywhere)"), !r.inside)) r.inside = 0;
        for (const Entity& o : m_scene.entities) {
            if (!(o.is(kKindPath) && o.field("closed") == "true") && !(isArea(o) && !o.is(kKindTilemap))) continue;
            ImGui::PushID(static_cast<int>(o.id));
            if (ImGui::Selectable(o.name.c_str(), o.id == r.inside)) r.inside = o.id;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", tr("A closed path or an area box. Draw a path around a wood and choose it here"));
    rule(tr("Slope"), tr("Only on ground this steep, in degrees (0 level, 90 a wall)"), r.slope,
         [&] { ImGui::DragFloatRange2("##slope", &r.minSlope, &r.maxSlope, 0.5f, 0.0f, 90.0f, "%.0f", nullptr, ImGuiSliderFlags_AlwaysClamp); });
    rule(tr("Height"), tr("Only between these world heights"), r.height,
         [&] { ImGui::DragFloatRange2("##height", &r.minHeight, &r.maxHeight, 0.1f, -100000.0f, 100000.0f, "%.1f m"); });
    rule(tr("Only on layer"), tr("Only where this ground layer is painted on the terrain, thinner where it fades out"), r.paint, [&] { groundLayer(r.paintLayer); });
    rule(tr("Not on layer"), tr("Not where this ground layer is painted, such as a dirt road"), r.noPaint, [&] { groundLayer(r.noPaintLayer); });
    rule(tr("Path distance"), tr("This far from every path object"), r.awayPaths, [&] { meters(r.pathGap); });
    rule(tr("Near paths"), tr("Only this close to a path object, for bushes and lamps along a road"), r.nearPaths, [&] { meters(r.pathReach); });
    rule(tr("Object distance"), tr("This far from walls, houses and other objects"), r.awayObjects, [&] { meters(r.objectGap); });
    rule(tr("Spawn distance"), tr("This far from where players start"), r.awaySpawns, [&] { meters(r.spawnGap); });
    rule(tr("Above water"), tr("Where there is water, the ground has to be this much higher than its surface"), r.awayWater, [&] { meters(r.waterGap, -10000.0f); });
    rule(tr("Layer distance"), tr("This far from what the scatter layers above this one in the Hierarchy hold"), r.awayLayers, [&] { meters(r.layerGap); });
    rule(tr("In groups"), tr("Groups with open ground between them: how bare it is there, and how far one group is from the next"), r.clumps, [&] {
        const f32 half = (ImGui::GetContentRegionAvail().x - left) * 0.5f;
        ImGui::SetNextItemWidth(half);
        ImGui::SliderFloat("##amount", &r.clumpAmount, 0.0f, 1.0f, "%.2f");
        ImGui::SameLine(0.0f, left);
        ImGui::SetNextItemWidth(half);
        ImGui::DragFloat("##size", &r.clumpSize, 0.1f, 0.5f, 1000.0f, "%.1f m", ImGuiSliderFlags_AlwaysClamp);
    });
    row(tr("Sink (m)"));
    ImGui::DragFloat("##sink", &r.sink, 0.005f, -10.0f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    row(tr("Variation"));
    int seed = static_cast<int>(r.seed);
    if (ImGui::InputInt("##seed", &seed)) r.seed = static_cast<u32>(std::max(seed, 0));
    ImGui::SetItemTooltip("%s", tr("Another number gives another arrangement. The same number and rules always give the same one"));
    if (!(r == was)) e.setField(kRulesField, rulesText(r));

    if (ImGui::Button(r.ran ? tr("Place again") : tr("Place"))) m_rulesAsk = RulesAsk::Run; // after the inspector's own change
    if (r.ran) {
        form::sameLineIfFits(ImGui::CalcTextSize(tr("Take away")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::Button(tr("Take away"))) m_rulesAsk = RulesAsk::Clear;
        ImGui::SetItemTooltip("%s", tr("Removes what the rules placed. What you placed by hand stays"));
        form::sameLineIfFits(ImGui::CalcTextSize(tr("Fill emptied spots")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::Button(tr("Fill emptied spots"))) m_rulesAsk = RulesAsk::Forget;
        ImGui::SetItemTooltip("%s", tr("Lets the rules use the spots again that you erased or moved things away from"));
        row(tr("Update live"));
        checkbox("##live", &m_rulesLive);
        ImGui::SetItemTooltip("%s", tr("Places again when you change a rule, the density or the sizes"));
    }
    if (!m_rulesNote.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, m_rulesFailed ? mkkit::warning() : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", m_rulesNote.c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::Button(tr("Remove the rules"))) {
        std::erase_if(e.fields, [](const auto& f) { return f.first == kRulesField || f.first == kPlacedField; });
        m_rulesNote.clear();
    }
    ImGui::SetItemTooltip("%s", tr("What is placed stays, as if you had placed it by hand"));
}

} // namespace mkrender::tool
