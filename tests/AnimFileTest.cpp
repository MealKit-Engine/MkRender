#include "AnimFile.h"

#include <cstdio>
#include <string>

using namespace mkrender::tool;

namespace {
int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) std::printf("FAILED line %d: %s\n", __LINE__, #x), ++g_failed; \
    } while (false)
} // namespace

int main() {
    const std::string text = "@format anim 1\r\n# pawn\r\nstate move\r\n  blend speed\r\n    idle 0\r\n    run 3\r\n  event 0.25 Step # left\r\n  -> idle if speed < 0.3\r\n\r\nstate wave\r\n  clip wave\r\n  loop false\r\n  -> move if end";
    const auto states = animStates(text);
    CHECK(states.size() == 2);
    CHECK(states[0].uses("run") && states[0].uses("idle") && !states[0].uses("wave"));
    CHECK(states[0].events.size() == 1 && states[0].events[0].at == 0.25f && states[0].events[0].name == "Step");
    CHECK(states[1].uses("wave") && states[1].events.empty());

    // Only the changed line changes; its comment and line end stay
    std::string moved = animSetEvent(text, 0, 0, 0.5f, "Footstep");
    CHECK(moved.find("  event 0.5 Footstep # left\r\n") != std::string::npos);
    CHECK(animSetEvent(moved, 0, 0, 0.25f, "Step") == text);
    CHECK(animSetEvent(text, 0, 0, 0.5f, "two words") == text);

    // A second event goes after the first, a first one before the transitions; removing gives the file back
    const std::string two = animAddEvent(text, 0, 0.75f, "Step");
    CHECK(two.find("# left\r\n  event 0.75 Step\r\n  -> idle") != std::string::npos);
    CHECK(animRemoveEvent(two, 0, 1) == text);
    const std::string waved = animAddEvent(text, 1, 1.5f, "Hello");
    CHECK(waved.find("  loop false\r\n  event 1 Hello\r\n  -> move if end") != std::string::npos);
    CHECK(animRemoveEvent(waved, 1, 0) == text);

    // A state at the end of a file without a last line end
    const std::string bare = animAddEvent("state a\n  clip a", 0, 0.0f, "Go");
    CHECK(bare == "state a\n  clip a\n  event 0 Go\n");
    CHECK(animStates("").empty());
    CHECK(animAddEvent(text, 7, 0.0f, "Go") == text);
    // Cutscene files: seconds, and settings
    const std::string cut = "# intro\r\n@format cutscene 1\r\nfile models/a.glb\r\nblendOut 0.6\r\nevent 0 Start\r\n";
    CHECK(cutsceneFile(cut).events.size() == 1 && cutsceneFile(cut).events[0].line == 4);
    CHECK(cutsceneValue(cut, "file") == "models/a.glb" && cutsceneValue(cut, "clip").empty());
    const std::string late = cutsceneAddEvent(cut, 2.5f, "Whoosh");
    CHECK(late == cut + "event 2.5 Whoosh\r\n");
    CHECK(cutsceneRemoveEvent(late, 1) == cut);
    CHECK(cutsceneSetEvent(late, 1, 3.0f, "Bang").find("event 3 Bang\r\n") != std::string::npos);
    CHECK(cutsceneSet(cut, "blendOut", "1").find("\r\nblendOut 1\r\n") != std::string::npos);
    CHECK(cutsceneSet(cut, "clip", "fly").find("blendOut 0.6\r\nclip fly\r\nevent 0 Start") != std::string::npos);
    if (!g_failed) std::printf("anim file tests passed\n");
    return g_failed ? 1 : 0;
}
