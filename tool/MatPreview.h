#pragma once

// The material graph's preview: the graph's surf() (parameter values written in) compiled with DXC on a thread and drawn on a
// sphere or a plane into an offscreen target
#include "MatGraph.h"

#include "mkrender/DrawList.h"
#include "mkrender/Renderer.h"

#include <atomic>
#include <string>
#include <thread>
#include <vector>

namespace mkrender::tool {

class Assets;

// The preview and cost compiles (MatGraphPanel, MatCost): source + Forward.hlsl, one lighting model, with this build's DXC.
// Files are named <name>.* in this run's temp folder. listing (when given) = DXC's disassembly. Empty result: log says why
std::vector<u8> compileSurface(const std::string& source, const std::string& name, u32 model, std::string& log, std::string* listing = nullptr);

class MatPreview {
public:
    ~MatPreview();
    // False where this build or PC can't compile shaders
    static bool available();
    // Once per UI frame while the window shows: compiles when the code changed, takes a finished compile
    void update(Renderer& renderer, Assets& assets, const matgraph::Graph& graph, f64 time, const matgraph::SubgraphSource& subgraphs);
    // The same for a hand-written surface shader file: recompiled when it is saved. No node previews
    void updateFile(Renderer& renderer, Assets& assets, const std::string& path, f64 time);
    // Inside the frame, with the other offscreen targets
    void render(Renderer& renderer, LightingModel lighting);
    bool hasNode(int node) const { return slotOf(node) >= 0; }
    void drawNode(Renderer& renderer, int node, f32 side); // the node's cell of the atlas
    void draw(Renderer& renderer, f32 side); // the image and the shape picker

private:
    void compile(std::string source, float maxOffset);
    void begin(Renderer& renderer, const std::string& subject); // the meshes, what is shown, a finished compile
    void start(std::string source, float maxOffset, std::vector<matgraph::PreviewSlot> slots);
    void frame(f64 time);
    std::string m_subject; // the graph or file on screen
    bool m_file = false;
    int slotOf(int node) const;
    void updateNodes(Renderer& renderer);
    // The slots of the shader being compiled and of the one on the GPU
    std::vector<matgraph::PreviewSlot> m_compiling, m_slots;
    std::vector<u32> m_nodeMaterials;
    std::vector<MeshId> m_quads, m_balls;
    mkrhi::RenderTarget m_atlas{};
    FrameParams m_atlasFrame;
    DrawList m_atlasList;
    std::thread m_thread;
    std::atomic<bool> m_done{false};
    std::vector<u8> m_bytes[kLightingModelCount]; // the thread's result
    std::vector<u8> m_moved[3];                   // with surfOffset: main, outline, velocity vertex shaders
    float m_maxOffset = 0.0f;                     // 0 = the compiled file moves nothing
    std::string m_log;                            // its first error line
    std::string m_requested, m_error;
    u32 m_surface = 0, m_material = 0;
    MeshId m_sphere = kNoMesh, m_plane = kNoMesh;
    mkrhi::RenderTarget m_target{};
    FrameParams m_frame;
    DrawList m_list;
    bool m_flat = false, m_pending = false;
};

} // namespace mkrender::tool
