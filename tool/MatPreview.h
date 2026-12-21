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

class MatPreview {
public:
    ~MatPreview();
    // False where this build or PC can't compile shaders
    static bool available();
    // Once per UI frame while the window shows: compiles when the code changed, takes a finished compile
    void update(Renderer& renderer, Assets& assets, const matgraph::Graph& graph, f64 time);
    // Inside the frame, with the other offscreen targets
    void render(Renderer& renderer, LightingModel lighting);
    void draw(Renderer& renderer, f32 side); // the image and the shape picker

private:
    void compile(std::string code);
    std::thread m_thread;
    std::atomic<bool> m_done{false};
    std::vector<u8> m_bytes[kLightingModelCount]; // the thread's result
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
