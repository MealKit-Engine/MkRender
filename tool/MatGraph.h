#pragma once

// Material node graph (engine docs/DECISIONS.md 2026-12-21 "A material node graph"): assets/shaders/<name>.matgraph is the source,
// <name>.surface.hlsl is generated from it and goes the same way as a hand-written surface shader. Pure data, no UI.
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace mkrender::tool::matgraph {

struct Pin {
    const char* name;
    int width;          // 1..4 floats; 0 = takes the widest thing connected to the node
    const char* unset;  // HLSL used when nothing is connected; "" = the number typed on the pin
    float number = 0.0f;
};

struct Kind {
    const char* key;   // in the file
    const char* label; // on screen (English: tr() at the call)
    const char* group;
    std::vector<Pin> in, out;
    bool named = false;   // parameter or texture: has a name
    bool texture = false; // has a path under assets
    int values = 0;       // numbers typed on the node (constant, parameter default)
};

inline constexpr int kOffsetPin = 5;          // the output's "offset": vertex movement in world meters
inline constexpr float kDefaultOffset = 0.5f; // the output's value[0]: the most it moves
const std::vector<Kind>& kinds();
const Kind* findKind(const std::string& key);

struct Node {
    int id = 0;
    std::string kind;
    float x = 0.0f, y = 0.0f;
    std::string name, path;
    std::string code; // custom: the body of its function, or one expression
    float value[4] = {};
    std::vector<float> in; // one per input pin
};

struct Link {
    int from = 0, out = 0, to = 0, in = 0;
    bool operator==(const Link&) const = default;
};

struct Graph {
    std::map<int, Node> nodes;
    std::vector<Link> links;
    int add(const std::string& kind, float x, float y); // the new node's id, 0 for an unknown kind
    void remove(int id);                                // the output node stays
    bool connect(const Link& link);                     // replaces what fed the input; false for a cycle or a missing pin
};

Graph newGraph(); // just the output node
std::string save(const Graph& graph);
bool load(const std::string& text, Graph& out, std::string& error);
// A preview has no material to read parameters from: their values are written into the code, and textures are the given
// bindless indices (~0u = none)
using PreviewTexture = std::function<unsigned(const std::string& path, const std::string& kind)>;

// Node previews: one shader shows any node, picked by input.params.pick (0 = the surface itself, else slot index + 1). Each pick
// is drawn on its own cell of an 8 x 8 grid on the XZ plane (cells 2 m wide), so the shader moves worldPos back to the origin
inline constexpr int kPreviewColumns = 8, kPreviewSlots = kPreviewColumns * kPreviewColumns;
struct PreviewSlot {
    int node = 0;
    bool sphere = false; // depends on the view direction: a flat quad would show nothing
};

// The surface shader of the graph. name = the file's name without extensions. slots (only with preview): filled with the nodes
// the shader can show; the caller declares SurfaceParams { float pick; }
bool generate(const Graph& graph, const std::string& name, std::string& out, std::string& error, const PreviewTexture* preview = nullptr,
              std::vector<PreviewSlot>* slots = nullptr, int costNode = 0); // costNode: only that node and what feeds it
// The meters of the file's "//@vertex <max>" line (it has surfOffset); 0 = none
float vertexMax(const std::string& source);
// Instructions and texture samples in DXC's listing (the same count as module-render SurfaceParams.cpp countShader)
struct ShaderCounts {
    int instructions = 0, samples = 0;
};
ShaderCounts countShader(const std::string& listing);
// A hand-written surface shader has no material either: the SurfaceParams of its //@param lines (the rules of module-render
// SurfaceParams.cpp), filled with their defaults. prelude goes before Surface.hlsli ("" without parameters)
bool filePrelude(const std::string& source, const PreviewTexture& texture, std::string& prelude, std::string& error, bool packed = false);
// The first line of every generated file: a file without it is somebody's own and is never overwritten
std::string generatedMarker(const std::string& name);

} // namespace mkrender::tool::matgraph
