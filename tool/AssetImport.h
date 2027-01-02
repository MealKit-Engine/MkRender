#pragma once

#include <string>
#include <vector>

// Bringing files from outside into a project's assets: which files go along (a glTF's buffers and images) and under which names.
// No window, no GPU. The plan is made first and changes nothing; apply() copies.
namespace mkrender::tool::assetimport {

struct Copy {
    std::string from; // a file outside
    std::string to;   // relative to assets, with '/'
};

struct Plan {
    std::string asset;                // what was asked for, as it will be named (relative to assets). Not "main": SDL renames that word in main.cpp on Windows
    std::vector<Copy> copies;         // the file itself first
    std::string text;                 // of the main file, when names inside it had to change; else empty
    std::vector<std::string> missing; // files it names that are not there
    bool clash = false;               // another file already has one of the names
    std::string error;                // nothing can be imported
};

// .glb .gltf .vrm .png .hdr .cube .prefab
bool importable(const std::string& file);
// Where that kind of file goes when no folder was chosen: models, textures, sky, lut, prefabs
std::string homeFolder(const std::string& file);
// keepBoth: new names beside what is there (a file with its own files comes into a folder of its own)
Plan plan(const std::string& file, const std::string& assetsDir, const std::string& folder, bool keepBoth = false);
// Copies (a file of the same name is replaced). "" or why it failed
std::string apply(const Plan& plan, const std::string& assetsDir);

} // namespace mkrender::tool::assetimport
