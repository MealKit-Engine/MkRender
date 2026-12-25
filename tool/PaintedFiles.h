#pragma once

// Unsaved painted files (heightmaps, splat maps, scatter layers) in a folder beside the scene's autosave: index.txt says what each
// numbered file is, the files hold the bytes that a save would write.
#include <string>
#include <vector>

namespace mkrender::tool {

struct PaintedFile {
    enum class Kind { Heightmap, Splatmap, Scatter };
    Kind kind = Kind::Heightmap;
    std::string path;  // as the scene has it (relative to assets/)
    std::string bytes; // the file's content
};

// Replaces the folder as a whole; no files removes it
bool writePaintedFiles(const std::string& folder, const std::vector<PaintedFile>& files, std::string& error);
// No folder: true and no files
bool readPaintedFiles(const std::string& folder, std::vector<PaintedFile>& files, std::string& error);

} // namespace mkrender::tool
