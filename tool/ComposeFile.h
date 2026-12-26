#pragma once

#include "SceneFile.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

// A MealKit project's assets/game.compose (engine docs/MODULES.md "Composition"): which object kind has which system, with which
// settings. Edits change single lines, so comments and the rest of the file stay. The order of the systems is edited in the MealKit
// editor; here a system joins the end of the order (before `flow`) when first used and leaves it when no kind uses it. A view system
// (settings only) is never in the order.
namespace mkrender::tool {

struct ComposeUse {
    std::string system;
    std::vector<std::pair<std::string, std::string>> settings; // field, value text
};
struct ComposeKind {
    std::string name;
    std::vector<ComposeUse> uses;
};
std::vector<ComposeKind> composeKinds(const std::string& text);
std::vector<std::string> composeOrder(const std::string& text);
std::string composeAdd(const std::string& text, const std::string& kind, const std::string& system, bool ordered = true); // false: a view system
std::string composeRemove(const std::string& text, const std::string& kind, const std::string& system); // with its settings and the comments above it
// value nullptr: the setting line is removed (the system's default)
std::string composeSet(const std::string& text, const std::string& kind, const std::string& system, const std::string& field,
                       const std::string* value);

// One registered system of the game code (build/editor/systems.txt, MealKit-Contract "Composition systems")
struct SystemInfo {
    std::string name;
    bool component = false; // the system has a component
    bool match = false;     // one component for the whole match: only the kind "Match" takes it
    bool view = false;      // settings only: only the kind "Match" takes it
    std::vector<std::string> kinds; // the object kinds it may attach to (empty = any)
    std::vector<std::string> events, actions;
    std::vector<std::string> inputs, outputs; // an input can be fed from an output of the same kind ("input @system.output")
    std::vector<KindField> fields; // its settings
};
// Whether the system may be added to the kind: a match or view system only to "Match", any other only to a kind it allows
bool systemFitsKind(const SystemInfo& system, const std::string& kind);
bool loadSystems(const std::string& path, std::vector<SystemInfo>& out, std::string& error);

// The `from` values of a flow table's rows (assets/tables/flow.table): the names scene objects can take to be heard by a row
std::set<std::string> flowSources(const std::string& tableText);

} // namespace mkrender::tool
