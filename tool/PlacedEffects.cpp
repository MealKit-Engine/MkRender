#include "PlacedEffects.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <utility>

namespace mkrender::tool {
namespace {

constexpr f32 kCheckSeconds = 0.5f; // between two looks at the files
constexpr f32 kStep = 1.0f / 30.0f; // of still()
constexpr f32 kJump = 5.0f;         // a move further than this in one frame isn't flown: no particles on the way (as in the game)

std::filesystem::path effectPath(const std::filesystem::path& assets, const std::string& name) {
    return assets / mkfx::kFolder / std::filesystem::path(std::u8string(name.begin(), name.end()) + u8".fx");
}

bool readAll(const std::filesystem::path& path, std::string& text) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

mkfx::Vec3 toFx(Vec3 v) { return {v.x, v.y, v.z}; }
mkfx::Quat toFx(Quat q) { return {q.x, q.y, q.z, q.w}; }

} // namespace

PlacedEffects::PlacedEffects() : m_simulation(std::make_unique<mkfx::Simulation>()) {}

void PlacedEffects::setAssets(const std::filesystem::path& folder) {
    if (folder == m_assets) return;
    m_assets = folder;
    stopAll();
    m_files.clear();
}

void PlacedEffects::stopAll() {
    m_plays.clear();
    m_files.clear(); // their places in the simulation go with it
    m_simulation = std::make_unique<mkfx::Simulation>();
    if (m_hasEye) m_simulation->setViewer(toFx(m_eye));
}

void PlacedEffects::setViewer(Vec3 eye) {
    m_eye = eye, m_hasEye = true;
    m_simulation->setViewer(toFx(eye));
}

void PlacedEffects::read(const std::string& name, File& f) {
    const std::filesystem::path path = effectPath(m_assets, name);
    std::error_code ec;
    f.time = std::filesystem::last_write_time(path, ec);
    if (ec) f.time = {};
    std::string text;
    mkfx::Effect value;
    std::vector<mkfx::Problem> problems;
    const auto base = [this](const std::string& of, std::string& source) { return readAll(effectPath(m_assets, of), source); };
    f.error.clear();
    if (m_assets.empty() || !mkfx::validEffectName(name) || !readAll(path, text)) f.error = "cannot read effects/" + name + ".fx";
    else if (!mkfx::parse(text, value, &problems, nullptr, base))
        f.error = "effects/" + name + ".fx" + (problems.empty() ? std::string() : " line " + std::to_string(problems.front().line) + ": " + problems.front().message);
    if (!f.error.empty()) value.emitters.clear(); // draws nothing
    if (!f.added) f.index = m_simulation->add(value), f.added = true;
    else m_simulation->set(f.index, value);
}

PlacedEffects::File& PlacedEffects::file(const std::string& name) {
    File& f = m_files[name];
    if (!f.added) read(name, f);
    return f;
}

void PlacedEffects::sync(const std::vector<PlacedEffect>& wanted, f32 dt) {
    for (const PlacedEffect& w : wanted) {
        if (w.effect.empty()) continue;
        const File& f = file(w.effect);
        Play& p = m_plays[w.id];
        p.seen = true;
        if (p.name != w.effect) { // new, or another effect was picked
            m_simulation->remove(p.handle);
            p.name = w.effect;
            p.handle = m_simulation->play(f.index, toFx(w.position), toFx(w.rotation));
            p.over = 0.0f;
        } else if (!m_simulation->alive(p.handle)) {
            p.over += dt;
            if (p.over >= kReplaySeconds) p.handle = m_simulation->play(f.index, toFx(w.position), toFx(w.rotation)), p.over = 0.0f;
        } else if (length(w.position - p.position) > kJump) {
            m_simulation->place(p.handle, toFx(w.position), toFx(w.rotation));
        } else {
            m_simulation->move(p.handle, toFx(w.position), toFx(w.rotation));
        }
        p.position = w.position;
    }
    for (auto it = m_plays.begin(); it != m_plays.end();) { // deleted or hidden objects: gone at once
        if (std::exchange(it->second.seen, false)) {
            ++it;
            continue;
        }
        m_simulation->remove(it->second.handle);
        it = m_plays.erase(it);
    }
}

void PlacedEffects::update(const std::vector<PlacedEffect>& wanted, f32 dt) {
    m_sinceCheck += dt;
    if (m_sinceCheck >= kCheckSeconds) {
        m_sinceCheck = 0.0f;
        for (auto& [name, f] : m_files) {
            std::error_code ec;
            std::filesystem::file_time_type now = std::filesystem::last_write_time(effectPath(m_assets, name), ec);
            if (ec) now = {};
            if (now == f.time) continue;
            read(name, f);
            for (auto& [id, p] : m_plays)
                if (p.name == name) m_simulation->remove(p.handle), p.name.clear(); // starts anew below: the file may have other emitters
        }
    }
    sync(wanted, dt);
    m_simulation->step(dt);
}

void PlacedEffects::still(const std::vector<PlacedEffect>& wanted, f32 seconds) {
    stopAll();
    sync(wanted, 0.0f);
    for (int i = 0, n = static_cast<int>(seconds / kStep + 0.5f); i < n; ++i) {
        sync(wanted, kStep);
        m_simulation->step(kStep);
    }
}

std::string PlacedEffects::problem(const std::string& name) const {
    const auto it = m_files.find(name);
    return it == m_files.end() ? std::string() : it->second.error;
}

size_t PlacedEffects::playing() const {
    return static_cast<size_t>(std::count_if(m_plays.begin(), m_plays.end(), [this](const auto& p) { return m_simulation->alive(p.second.handle); }));
}

std::vector<std::string> effectNames(const std::filesystem::path& assets) {
    std::vector<std::string> names;
    std::error_code ec;
    const std::filesystem::path folder = assets / mkfx::kFolder;
    for (std::filesystem::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::filesystem::path name = it->path().lexically_relative(folder);
        if (name.extension() != ".fx") continue;
        const std::u8string u8 = name.replace_extension().generic_u8string();
        const std::string text(u8.begin(), u8.end());
        if (mkfx::validEffectName(text)) names.push_back(text);
    }
    std::sort(names.begin(), names.end());
    return names;
}

} // namespace mkrender::tool
