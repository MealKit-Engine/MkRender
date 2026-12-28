#pragma once

#include <mkcontract/Write.h>

#include <string>
#include <vector>

// What is wrong with the text of a scene or prefab before --write puts it into a project (mkcontract/Write.h): everything the reader would drop
// or move, links that don't fit their prefab, two objects with one id, files that aren't there. No window, no GPU
namespace mkrender::tool {

// file: relative to assets, .scene or .prefab. Uses the project's object kinds when the editor wrote them (build/editor/kinds.txt)
std::vector<mkcontract::Finding> writeFindings(const std::string& project, const std::string& file, const std::string& text);

} // namespace mkrender::tool
