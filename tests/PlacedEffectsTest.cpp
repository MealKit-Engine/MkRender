// tool/PlacedEffects.h: which placed particle effects play, what a changed or missing file does, and the fixed moment of regression shots. No window, no GPU.
#include "PlacedEffects.h"

#include <chrono>
#include <cstdio>
#include <fstream>

using namespace mkrender;
using namespace mkrender::tool;
namespace fs = std::filesystem;

namespace {

int g_failures = 0;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("%s(%d): FAILED %s\n", __FILE__, __LINE__, #x); \
            ++g_failures; \
        } \
    } while (0)

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string effect(const char* count, bool loops) {
    return std::string("@format effect 2\n\nemitter a\n  count ") + count + "\n  loop " + (loops ? "yes" : "no") + "\n  lifetime " + (loops ? "2" : "0.2") + "\n  lifetimeRandom 0\n  speed 1\n"; // a looping one always has particles alive
}

void run(PlacedEffects& effects, const std::vector<PlacedEffect>& wanted, int frames) {
    for (int i = 0; i < frames; ++i) effects.update(wanted, 1.0f / 60.0f);
}

size_t particles(PlacedEffects& effects) { return effects.simulation().particles().size(); }

} // namespace

int main() {
    const fs::path assets = fs::path("placed_effects_test") / "assets";
    fs::remove_all("placed_effects_test");
    write(assets / "effects" / "glow.fx", effect("8", true));
    write(assets / "effects" / "sub" / "pop.fx", effect("4", false));
    write(assets / "effects" / "notes.txt", "not an effect");

    CHECK((effectNames(assets) == std::vector<std::string>{"glow", "sub/pop"}));

    PlacedEffects effects;
    effects.setAssets(assets);
    const std::vector<PlacedEffect> two{{1, "glow", {0, 0, 0}, {}}, {2, "glow", {10, 0, 0}, {}}};
    run(effects, two, 120);
    CHECK(effects.playing() == 2 && particles(effects) > 0 && effects.problem("glow").empty());

    // A deleted or hidden object takes its particles with it at once
    run(effects, {two[0]}, 1);
    CHECK(effects.playing() == 1);
    for (const mkfx::Particle& p : effects.simulation().particles()) CHECK(p.position.x < 5.0f);
    run(effects, {}, 1);
    CHECK(effects.playing() == 0 && particles(effects) == 0);

    // A moved object: new particles start there
    run(effects, {{1, "glow", {100, 0, 0}, {}}}, 60);
    CHECK(particles(effects) > 0);
    for (const mkfx::Particle& p : effects.simulation().particles()) CHECK(p.position.x > 50.0f);

    // A missing file: nothing plays and it says why; written later, it starts
    const std::vector<PlacedEffect> late{{3, "late", {}, {}}};
    run(effects, late, 60);
    CHECK(particles(effects) == 0 && !effects.problem("late").empty());
    write(assets / "effects" / "late.fx", effect("6", true));
    run(effects, late, 120);
    CHECK(particles(effects) > 0 && effects.problem("late").empty());

    // A changed file takes effect while it plays (the file's time is moved so that a coarse clock sees it too)
    write(assets / "effects" / "late.fx", effect("0", true));
    fs::last_write_time(assets / "effects" / "late.fx", fs::file_time_type::clock::now() + std::chrono::seconds(5));
    run(effects, late, 120);
    CHECK(particles(effects) == 0 && effects.problem("late").empty());

    // An effect that doesn't loop plays again after a while, so that it can be looked at
    effects.stopAll();
    write(assets / "effects" / "pop.fx", effect("4", false));
    const std::vector<PlacedEffect> once{{4, "pop", {}, {}}};
    run(effects, once, 2);
    CHECK(effects.playing() == 1);
    run(effects, once, 40); // over (0.2 s life), the pause not yet
    CHECK(effects.playing() == 0);
    run(effects, once, 40);
    CHECK(effects.playing() == 1);

    // The shot's moment is the same every time, whatever played before
    write(assets / "effects" / "spray.fx", effect("32", true));
    const std::vector<PlacedEffect> shot{{5, "spray", {1, 2, 3}, {}}};
    effects.still(shot, 2.0f);
    const std::vector<mkfx::Particle> first = effects.simulation().particles();
    run(effects, shot, 37);
    effects.still(shot, 2.0f);
    const std::vector<mkfx::Particle>& second = effects.simulation().particles();
    CHECK(!first.empty() && first.size() == second.size());
    for (size_t i = 0; i < first.size() && i < second.size(); ++i)
        CHECK(first[i].position.x == second[i].position.x && first[i].position.y == second[i].position.y && first[i].age == second[i].age);

    // Another project: everything ends
    effects.setAssets({});
    CHECK(effects.playing() == 0);

    fs::remove_all("placed_effects_test");
    if (g_failures) std::printf("%d failure(s)\n", g_failures);
    else std::printf("All placed effect tests passed\n");
    return g_failures ? 1 : 0;
}
