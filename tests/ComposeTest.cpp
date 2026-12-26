// game.compose edits (tool/ComposeFile.h) change only their own lines, and the systems file is read
#include "ComposeFile.h"

#include <cstdio>
#include <fstream>

using namespace mkrender::tool;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (ok) return;
    std::printf("FAIL %s\n", what);
    ++failures;
}
} // namespace

int main() {
    const std::string source = "# head\n@format compose 1\n\nkind Player\n  # fast or slow\n  use game.speed\n\n"
                               "kind Zone\n  use objects.trigger\n\norder\n  game.speed\n  objects.trigger\n  flow\n";
    const auto kinds = composeKinds(source);
    check(kinds.size() == 2 && kinds[0].name == "Player" && kinds[0].uses.size() == 1, "kinds");

    std::string text = composeAdd(source, "Player", "cooldown");
    check(text.find("  use game.speed\n  use cooldown\n\nkind Zone") != std::string::npos, "added to its kind");
    check(composeOrder(text) == std::vector<std::string>{"game.speed", "objects.trigger", "cooldown", "flow"}, "added before flow");
    check(composeAdd(text, "Player", "cooldown") == text, "not twice");
    const std::string view = composeAdd(source, "Zone", "screens", false);
    check(view.find("  use screens\n") != std::string::npos && composeOrder(view) == composeOrder(source), "a view system stays out of the order");

    const std::string half = "0.5", two = "2";
    std::string set = composeSet(text, "Player", "cooldown", "length", &half);
    check(set.find("  use cooldown\n    length 0.5\n") != std::string::npos, "setting added");
    set = composeSet(set, "Player", "cooldown", "length", &two);
    check(composeKinds(set)[0].uses[1].settings == std::vector<std::pair<std::string, std::string>>{{"length", "2"}}, "setting changed");
    check(composeSet(set, "Player", "cooldown", "length", nullptr) == text, "setting removed");

    check(composeRemove(set, "Player", "cooldown") == source, "removing undoes adding");
    const std::string removed = composeRemove(source, "Player", "game.speed");
    check(removed.find("# fast or slow") == std::string::npos && removed.find("# head") != std::string::npos, "its comment goes");
    check(composeOrder(removed) == std::vector<std::string>{"objects.trigger", "flow"}, "left the order");
    const std::string shared = composeRemove(composeAdd(source, "Zone", "game.speed"), "Player", "game.speed");
    check(composeOrder(shared).front() == "game.speed", "stays in the order while a kind uses it");

    check(flowSources("row a\nfrom mud\nrow b\nfrom \nrow c\nfrom mud\n") == std::set<std::string>{"mud"}, "flow sources");

    const char* path = "compose_test_systems.txt";
    std::ofstream(path) << "@format systems 1\n\nsystem cooldown\ncomponent\nevent ready\naction use\ninput speed\noutput ratio\nfield length\ntype float\ndefault 1\n";
    std::vector<SystemInfo> systems;
    std::string error;
    check(loadSystems(path, systems, error) && systems.size() == 1 && systems[0].component && systems[0].fields.size() == 1 &&
              systems[0].fields[0].value == "1" && systems[0].actions.front() == "use" &&
              systems[0].inputs.front() == "speed" && systems[0].outputs.front() == "ratio",
          "systems file");
    std::ofstream(path) << "@format systems 1\n\nsystem cooldown\ncomponent\n\nsystem matchflow\ncomponent\nmatch\n\nsystem screens\nview\n\n"
                           "system pawn.dash\ncomponent\nkind Pawn\nkind Bot\n";
    check(loadSystems(path, systems, error) && systems.size() == 4 && systems[1].match && systems[2].view && !systems[2].component &&
              systems[3].kinds.size() == 2,
          "match, view and kind lines");
    check(systemFitsKind(systems[0], "Pawn") && !systemFitsKind(systems[0], "Match"), "an object system fits object kinds only");
    check(systemFitsKind(systems[1], "Match") && !systemFitsKind(systems[1], "Pawn"), "a match system fits Match only");
    check(systemFitsKind(systems[2], "Match") && !systemFitsKind(systems[2], "Pawn"), "a view system fits Match only");
    check(systemFitsKind(systems[3], "Bot") && !systemFitsKind(systems[3], "Zone"), "a kind list limits the system");
    std::remove(path);
    return failures ? 1 : 0;
}
