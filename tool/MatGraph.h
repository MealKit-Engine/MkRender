#pragma once

// Material node graph (engine docs/DECISIONS.md 2026-12-21 "A material node graph"): assets/shaders/<name>.matgraph is the source,
// <name>.surface.hlsl is generated from it and goes the same way as a hand-written surface shader. Pure data, no UI.
//
// A subgraph is a group of nodes in a file of its own, assets/shaders/<name>.sub.matgraph ("@format matsubgraph 1"), used as one
// "subgraph" node in other graphs. Its "sub_in" and "sub_out" nodes are that node's pins; a pin is numbered by its port node's id,
// so renaming and moving ports keeps the links. It makes no shader: generate() writes its nodes into each graph that uses it
#include <array>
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
const std::vector<Kind>& kinds(); // what every graph can have (and the output)
const Kind* findKind(const std::string& key); // also "subgraph" and a subgraph's "sub_in" and "sub_out"

struct Node {
    int id = 0;
    std::string kind;
    float x = 0.0f, y = 0.0f;
    std::string name, path;
    std::string code; // custom: the body of its function, or one expression
    float value[4] = {};
    std::vector<float> in; // one per input pin
    std::map<int, std::array<float, 3>> ports; // subgraph: numbers typed on its inputs, by port; the others have the port's default
};

struct Link {
    int from = 0, out = 0, to = 0, in = 0;
    bool operator==(const Link&) const = default;
};

// A note on the canvas. Comments share the nodes' numbers, so one id names either
struct Comment {
    int id = 0;
    float x = 0.0f, y = 0.0f;
    std::string text;
};

// A named frame around nodes and comments, which move together. One of them is in one group at most
struct Group {
    std::string name;
    std::vector<int> members; // sorted
};

struct Graph {
    std::map<int, Node> nodes;
    std::vector<Link> links;
    std::map<int, Comment> comments;
    std::vector<Group> groups;
    bool sub = false; // a subgraph: port nodes instead of an output node
    int lastId = 0;   // subgraph: the highest id it has had, so a new port never takes a deleted one's links
    int nextId() const;
    bool has(int id) const { return nodes.count(id) || comments.count(id); }
    int addComment(float x, float y, const std::string& text = {});
    void group(const std::vector<int>& ids, const std::string& name = {}); // takes them out of their old groups
    void ungroup(const std::vector<int>& ids);                            // every group that has one of them
    int add(const std::string& kind, float x, float y); // the new node's id, 0 for an unknown kind
    void remove(int id);                                // a node or a comment; the output node stays
    bool connect(const Link& link);                     // replaces what fed the input; false for a cycle or a missing pin
};

Graph newGraph();    // just the output node
Graph newSubgraph(); // one output port

// ---- Subgraphs
inline constexpr const char* kSubgraphSuffix = ".sub.matgraph";
inline constexpr int kPorts = 32;    // most inputs and outputs of a subgraph (what a node can show)
inline constexpr int kPortUv = 4;    // sub_in value[3]: 1..3 floats, or a float2 that is the mesh's UV when nothing is connected
std::string subgraphPath(const std::string& name);  // "shaders/<name>.sub.matgraph", under assets
std::string subgraphName(const std::string& path);  // the file's name without ".sub.matgraph"
struct Port {
    int id = 0; // the sub_in or sub_out node
    std::string name;
    int type = 1;
    float value[3] = {}; // an input's default
    int width() const { return type == kPortUv ? 2 : type; }
};
struct Interface {
    std::vector<Port> in, out; // top to bottom, as the port nodes lie in the subgraph
};
Interface interfaceOf(const Graph& graph);
// The subgraph of a path under assets; nullptr and why. The result stays valid until the next generate() or flatten() is done
using SubgraphSource = std::function<const Graph*(const std::string& path, std::string& error)>;
// Reads subgraph files, again when one changed on disk
class SubgraphFiles {
public:
    void setAssets(const std::string& assets); // the project's assets folder
    SubgraphSource source();
    const Graph* get(const std::string& path, std::string& error);
    unsigned revision() const { return m_revision; } // grows whenever a file read before turned out to have changed

private:
    struct Entry {
        long long time = 0;
        unsigned long long size = 0;
        Graph graph;
        std::string error;
    };
    std::string m_assets;
    std::map<std::string, Entry> m_entries;
    unsigned m_revision = 0;
};
// The graph with every subgraph node replaced by its nodes, and port nodes by plain conversions: what the shader is made of
struct Flat {
    struct Origin {
        std::string subgraph;
        int id = 0;
    };
    Graph graph;
    std::map<int, Origin> origin; // of the nodes that came out of a subgraph
    int firstInner = 0;           // ids from here on are not in the graph (a subgraph node keeps its id, for its first output)
};
// false: a subgraph is missing or damaged, uses itself, or there are too many nodes
bool flatten(const Graph& graph, const SubgraphSource& subgraphs, Flat& out, std::string& error);
// Whether the graph has a subgraph node of this path, directly or through other subgraphs
bool usesSubgraph(const Graph& graph, const std::string& path, const SubgraphSource& subgraphs);
// A subgraph with an output node showing its first output, to preview and count it
Graph previewOf(const Graph& subgraph);
// Moves the chosen nodes (with their comments and whole groups) into `made`, with ports for what was connected from and to outside,
// and puts one subgraph node of `path` in their place. false and why: nothing to move, or a path leaves the selection and comes back
bool extract(Graph& graph, const std::vector<int>& ids, const std::string& path, const SubgraphSource& subgraphs, Graph& made, std::string& error);
// The floats an output pin gives
int pinWidth(const Graph& graph, int node, int pin, const SubgraphSource& subgraphs);
// Comments and groups are "#@comment" and "#@group" lines: a reader that knows only nodes skips them as remarks
std::string save(const Graph& graph);
bool load(const std::string& text, Graph& out, std::string& error);
// The clipboard: the chosen nodes and comments, the links among them, and the groups chosen whole, as .matgraph text without the
// output node. "" when there is nothing to copy
std::string copy(const Graph& graph, const std::vector<int>& ids);
// The top left corner of a copied text; false when the text holds nothing to paste
bool clipOrigin(const std::string& clip, float& x, float& y);
// Adds what was copied, moved by dx, dy, under new numbers: these are returned (none for any other text). Parameter and texture
// names are kept, so a copy shares its original's parameter
std::vector<int> paste(Graph& graph, const std::string& clip, float dx, float dy);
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
              std::vector<PreviewSlot>* slots = nullptr, int costNode = 0, // costNode: only that node and what feeds it
              const SubgraphSource& subgraphs = {});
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
// Writes <folder>/<name>.surface.hlsl when it differs. HandWritten: a file without the marker is there and stays
enum class Write { Done, Same, HandWritten, Failed };
Write writeShader(const std::string& folder, const std::string& name, const std::string& code);
// After a subgraph was saved: generates the shader of every graph in <assets>/shaders that uses it. failed: "name: why"
struct Updated {
    std::vector<std::string> written, failed;
};
Updated updateUsers(const std::string& assets, const std::string& path);

} // namespace mkrender::tool::matgraph
