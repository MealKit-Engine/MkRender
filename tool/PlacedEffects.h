// Particle effects placed in the level (objects of kind "effect", engine scene::EffectFields): which of them play, from the project's
// assets/effects/<name>.fx files, with the same particle update as the game (mkfx). No window and no renderer (tests/PlacedEffectsTest.cpp).
#pragma once
#include "mkfx/Sim.h"
#include "mkrender/Math.h"

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace mkrender::tool {

struct PlacedEffect {
    u32 id = 0;         // the scene object
    std::string effect; // file name without .fx
    Vec3 position;
    Quat rotation;
};

class PlacedEffects {
public:
    static constexpr f32 kReplaySeconds = 1.0f; // an effect that doesn't loop starts again this long after it is over: to be seen while editing

    PlacedEffects();

    // The project's assets folder (empty: none). Another folder ends every play
    void setAssets(const std::filesystem::path& folder);
    // Starts, moves and ends plays so that they are those of `wanted`, reads changed files again, and lets dt seconds pass
    void update(const std::vector<PlacedEffect>& wanted, f32 dt);
    // The same picture every time, for regression shots: everything starts anew and `seconds` of it pass
    void still(const std::vector<PlacedEffect>& wanted, f32 seconds);
    void stopAll(); // every particle is gone
    void setViewer(Vec3 eye);

    mkfx::Simulation& simulation() { return *m_simulation; }
    // Why a wanted effect of this name shows nothing (the file is missing or can't be read); empty: nothing wrong
    std::string problem(const std::string& name) const;
    size_t playing() const; // plays with particles alive or to come

private:
    struct File {
        u32 index = 0; // in the simulation
        bool added = false;
        std::filesystem::file_time_type time{};
        std::string error;
    };
    struct Play {
        std::string name;
        mkfx::Handle handle;
        Vec3 position;
        f32 over = 0.0f; // seconds since it ended
        bool seen = false;
    };
    File& file(const std::string& name);
    void read(const std::string& name, File& f);
    void sync(const std::vector<PlacedEffect>& wanted, f32 dt);

    std::filesystem::path m_assets;
    std::unique_ptr<mkfx::Simulation> m_simulation;
    std::unordered_map<std::string, File> m_files;
    std::unordered_map<u32, Play> m_plays;
    f32 m_sinceCheck = 0.0f;
    Vec3 m_eye;
    bool m_hasEye = false;
};

// The names of the project's effects (assets/effects/**.fx without the extension), sorted
std::vector<std::string> effectNames(const std::filesystem::path& assets);

} // namespace mkrender::tool
