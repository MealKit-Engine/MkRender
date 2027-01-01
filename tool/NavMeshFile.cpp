#include "NavMeshFile.h"

#include <cstdlib>
#include <filesystem>
#include <map>
#include <utility>

namespace mkrender::tool {
namespace {

// The engine's limits (sim/NavMesh.h)
constexpr u32 kMaxCorners = 6, kMaxVerts = 1u << 22, kMaxPolys = 1u << 22;
constexpr i32 kMaxCoord = 500000; // mm
constexpr size_t kFileHeader = 4 + 4 + 8 + 8, kMeshHeader = 5 * 4;

u32 get32(const std::string& in, size_t at) {
    u32 v = 0;
    for (u32 i = 0; i < 4; ++i) v |= static_cast<u32>(static_cast<u8>(in[at + i])) << (8 * i);
    return v;
}

namespace fs = std::filesystem;
#if defined(_WIN32)
constexpr const char *kOs = "windows", *kExe = ".exe", *kBuildScript = "build.bat";
#elif defined(__APPLE__)
constexpr const char *kOs = "macos", *kExe = "", *kBuildScript = "build.ps1";
#else
constexpr const char *kOs = "linux", *kExe = "", *kBuildScript = "build.ps1";
#endif

fs::path pathFrom(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

// The first of these files that exists, as UTF-8
std::string firstFile(const std::vector<fs::path>& files) {
    std::error_code ec;
    for (const fs::path& file : files)
        if (fs::is_regular_file(file, ec)) {
            const std::u8string found = file.u8string();
            return {found.begin(), found.end()};
        }
    return {};
}

} // namespace

bool readNavMesh(const std::string& bytes, NavMeshView& out) {
    out = {};
    // "MKNF", version, geometry hash, settings hash; then "MKNM", version, vertex, polygon and corner counts
    if (bytes.size() < kFileHeader + kMeshHeader || bytes.compare(0, 4, "MKNF") != 0 || get32(bytes, 4) != 1 ||
        bytes.compare(kFileHeader, 4, "MKNM") != 0 || get32(bytes, kFileHeader + 4) != 1)
        return false;
    const u32 nv = get32(bytes, kFileHeader + 8), np = get32(bytes, kFileHeader + 12), ni = get32(bytes, kFileHeader + 16);
    if (nv > kMaxVerts || np > kMaxPolys || ni > np * kMaxCorners) return false;
    const size_t vertsAt = kFileHeader + kMeshHeader, countsAt = vertsAt + static_cast<size_t>(nv) * 12, indicesAt = countsAt + np;
    if (bytes.size() != indicesAt + static_cast<size_t>(ni) * 4) return false;

    std::vector<Vec3> verts(nv);
    for (u32 i = 0; i < nv; ++i) {
        i32 mm[3];
        for (u32 k = 0; k < 3; ++k) {
            mm[k] = static_cast<i32>(get32(bytes, vertsAt + i * 12 + k * 4));
            if (mm[k] < -kMaxCoord || mm[k] > kMaxCoord) return false;
        }
        verts[i] = {static_cast<f32>(mm[0]) / 1000.0f, static_cast<f32>(mm[1]) / 1000.0f, static_cast<f32>(mm[2]) / 1000.0f};
    }
    std::map<std::pair<u32, u32>, u32> uses;
    size_t corner = 0;
    for (u32 p = 0; p < np; ++p) {
        const u32 count = static_cast<u8>(bytes[countsAt + p]);
        if (count < 3 || count > kMaxCorners || corner + count > ni) return false;
        for (u32 e = 0; e < count; ++e) {
            const u32 a = get32(bytes, indicesAt + (corner + e) * 4), b = get32(bytes, indicesAt + (corner + (e + 1) % count) * 4);
            if (a >= nv || b >= nv) return false;
            ++uses[{a < b ? a : b, a < b ? b : a}];
        }
        corner += count;
    }
    if (corner != ni) return false;
    out.edges.reserve(uses.size());
    for (const auto& [edge, count] : uses) out.edges.push_back({verts[edge.first], verts[edge.second], count != 2});
    out.polygons = np;
    return true;
}

std::string navMeshFileFor(const std::string& sceneStem) { return "navmesh/" + sceneStem + ".navmesh"; }

std::string headlessProgram(const std::string& projectDirectory, const std::string& projectName) {
    if (projectDirectory.empty() || projectName.empty()) return {};
    std::error_code ec;
    fs::path root = pathFrom(projectDirectory);
    if (!root.has_filename()) root = root.parent_path(); // a trailing slash
    const fs::path engine = root.parent_path().parent_path();
    if (!fs::exists(root / kBuildScript, ec) && root.parent_path().filename() == "samples" && fs::exists(engine / kBuildScript, ec) &&
        fs::is_directory(engine / "engine" / "core", ec))
        root = engine;
    const fs::path file = fs::path("bin") / pathFrom(projectName + "_headless" + kExe);
    return firstFile({root / "build" / kOs / "Release" / file, root / "build" / "Release" / file});
}

std::string engineNavBaker(const std::string& engineDirectory) {
    if (engineDirectory.empty()) return {};
    const fs::path build = pathFrom(engineDirectory) / "build" / kOs, file = fs::path("bin") / (std::string("mealkit_navbake") + kExe);
    return firstFile({build / "Editor" / file, build / "Release" / file, build / "Headless" / file});
}

NavBakeResult navBakeResult(const std::string& output, int exitCode) {
    NavBakeResult result;
    bool baked = false;
    for (size_t pos = 0; pos < output.size();) {
        size_t end = output.find('\n', pos);
        if (end == std::string::npos) end = output.size();
        std::string line = output.substr(pos, end - pos);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        pos = end + 1;
        if (line.rfind("NAVMESH baked ", 0) == 0) {
            baked = true;
            if (const size_t at = line.find(" polygons "); at != std::string::npos)
                result.polygons = static_cast<u32>(std::strtoul(line.c_str() + at + 10, nullptr, 10));
        } else if (line.rfind("NAVMESH without ", 0) == 0) { // "Door:3 JumpPad:1"
            for (const char c : line.substr(16)) {
                if (c == ' ') result.without += ", ";
                else result.without += c == ':' ? ' ' : c;
            }
        } else if (const size_t at = line.find("[ERROR] "); at != std::string::npos) {
            result.error = line.substr(at + 8);
        }
    }
    result.ok = exitCode == 0 && baked;
    return result;
}

} // namespace mkrender::tool
