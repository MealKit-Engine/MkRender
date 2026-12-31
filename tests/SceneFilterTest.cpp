// The hierarchy's search words and the selection history (tool/SceneFilter.h).
//   mkrender_scenefilter_test   PASS or FAILED at the end
#include "SceneFilter.h"

#include <cstdio>
#include <set>

using namespace mkrender;
using namespace mkrender::tool;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::printf("  FAIL %s (%s:%d)\n", #cond, __FILE__, __LINE__);                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

void testFilter() {
    const SceneFilter::Object lamp{"Big Lamp", "point_light", "Lampe", true, false, false};
    const SceneFilter::Object spawn{"Start: red", "player_spawn", "", false, true, true};
    const auto is = [](const char* typed, const SceneFilter::Object& o) { return parseSceneFilter(typed).matches(o); };
    CHECK(parseSceneFilter("  ").empty() && is("", lamp));
    CHECK(is("big lamp", lamp) && is("LIGHT", lamp) && !is("big", spawn)); // the name or the kind, any case
    CHECK(is("start: red", spawn));                                       // a colon in a name is no prefix
    CHECK(is("t:light", lamp) && is("t:lampe", lamp) && !is("t:light", spawn) && !is("t:big", lamp));
    CHECK(is("is:hidden", lamp) && !is("is:hidden", spawn));
    CHECK(is("is:locked", spawn) && is("has:problem", spawn) && !is("has:problem", lamp));
    CHECK(is("big t:light is:hidden", lamp) && !is("big t:light is:locked", lamp));
    SceneFilter::Object starred = lamp;
    starred.favorite = true;
    CHECK(is("is:favorite", starred) && !is("is:favorite", lamp));
    CHECK(is("t:", lamp) && parseSceneFilter("is:").empty()); // still being typed
    CHECK(!is("is:big", lamp) && parseSceneFilter("is:big").unknown == "is:big");
}

void testHistory() {
    SelectionHistory h;
    std::set<u32> scene{1, 2, 3, 4};
    std::vector<u32> now, out;
    const auto exists = [&](u32 id) { return scene.count(id) != 0; };
    const auto go = [&](int direction) {
        if (!h.step(direction, now, exists, out)) return false;
        now = out;
        h.record(now); // the app records every frame
        return true;
    };
    const auto pick = [&](std::vector<u32> s) { h.record(now = std::move(s)); };
    CHECK(!go(-1) && !go(1));
    pick({1});
    pick({1});
    pick({2, 3});
    pick({4});
    CHECK(go(-1) && now == std::vector<u32>({2, 3}));
    CHECK(go(-1) && now == std::vector<u32>({1}) && !go(-1));
    CHECK(go(1) && now == std::vector<u32>({2, 3}));
    pick({}); // cleared: back gives the last selection again
    CHECK(go(-1) && now == std::vector<u32>({2, 3}));
    scene.erase(3); // deleted objects are left out, and an entry of deleted objects only is passed over
    scene.erase(4);
    now = {2};
    h.record(now);
    CHECK(!go(1) && go(-1));
    CHECK(now == std::vector<u32>({1}));
    pick({2}); // a new selection ends the way forward
    CHECK(!go(1) && go(-1) && now == std::vector<u32>({1}));
    for (u32 i = 0; i < 300; ++i) pick({1 + i % 2});
    int steps = 0;
    while (go(-1)) ++steps;
    CHECK(steps == 99);
    h.clear();
    CHECK(!go(-1));
}

} // namespace

int main() {
    testFilter();
    testHistory();
    std::printf(g_failures ? "FAILED (%d)\n" : "PASS\n", g_failures);
    return g_failures ? 1 : 0;
}
