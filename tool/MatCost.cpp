#include "MatCost.h"

#include "MatPreview.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace mkrender::tool {
namespace {

constexpr const char* kPlain = "#include \"Surface.hlsli\"\nSurface surf(SurfaceInput input)\n{\n    return input.base;\n}\n";

// The surface file as the engine compiles it: its parameters read from the material, not written in
std::string wrapped(const std::string& code) {
    std::string prelude, error;
    const matgraph::PreviewTexture none = [](const std::string&, const std::string&) { return ~0u; };
    if (!matgraph::filePrelude(code, none, prelude, error, true)) return {};
    return prelude + "#include \"Surface.hlsli\"\n" + code;
}

} // namespace

MatCost::~MatCost() {
    if (m_thread.joinable()) m_thread.join();
}

void MatCost::compile(Job job) {
    Counts counts;
    const u32 models = job.allModels ? kLightingModelCount : 1;
    for (u32 model = 0; model < models; ++model) {
        std::string log, listing;
        if (compileSurface(job.source, "cost", model, log, &listing).empty()) {
            counts.clear();
            break;
        }
        counts.push_back(matgraph::countShader(listing));
    }
    m_result = std::move(counts);
    m_finished = true;
}

void MatCost::update(const matgraph::Graph& graph, const std::string& key, const std::string& project, const matgraph::SubgraphSource& subgraphs) {
    if (key != m_key) {
        m_key = key;
        m_jobs.clear();
        m_jobs[-1] = {kPlain, true};
        std::string code, error;
        if (matgraph::generate(graph, "cost", code, error, nullptr, nullptr, 0, subgraphs)) m_jobs[0] = {wrapped(code), true};
        for (const auto& [id, n] : graph.nodes) {
            if (n.kind == "output" || n.kind == "float" || n.kind == "color" || n.kind == "param_float" || n.kind == "param_color" || n.kind == "sub_in") continue;
            if (matgraph::generate(graph, "cost", code, error, nullptr, nullptr, id, subgraphs)) m_jobs[id] = {wrapped(code), false};
        }
        readBudgets(project);
        if (m_done.size() > 512) m_done.clear();
    }
    step();
}

void MatCost::updateSource(const std::string& code, const std::string& project) {
    if (code != m_key) {
        m_key = code;
        m_jobs.clear();
        m_jobs[-1] = {kPlain, true};
        m_jobs[0] = {wrapped(code), true};
        readBudgets(project);
    }
    step();
}

void MatCost::readBudgets(const std::string& project) {
    m_instructionBudget = 300, m_sampleBudget = 4; // ProjectSettings.h defaults
    std::ifstream in(std::filesystem::path(std::u8string(project.begin(), project.end())) / "mealkit.project");
    for (std::string line; std::getline(in, line);) {
        if (line.rfind("surfaceInstructionBudget ", 0) == 0) m_instructionBudget = std::atoi(line.c_str() + 25);
        if (line.rfind("surfaceSampleBudget ", 0) == 0) m_sampleBudget = std::atoi(line.c_str() + 20);
    }
}

bool MatCost::finished() const {
    if (m_thread.joinable()) return false;
    for (const auto& [id, job] : m_jobs)
        if (!job.source.empty() && !m_done.count(job.source)) return false;
    return true;
}

void MatCost::step() {
    if (m_thread.joinable()) {
        if (!m_finished) return;
        m_thread.join();
        m_done[m_source] = std::move(m_result);
    }
    for (const auto& [id, job] : m_jobs) {
        if (job.source.empty() || m_done.count(job.source)) continue;
        m_source = job.source;
        m_finished = false;
        m_thread = std::thread(&MatCost::compile, this, job);
        break;
    }
}

const matgraph::ShaderCounts* MatCost::added(int id) const {
    const auto plain = m_jobs.find(-1), job = m_jobs.find(id);
    if (plain == m_jobs.end() || job == m_jobs.end()) return nullptr;
    const auto base = m_done.find(plain->second.source), own = m_done.find(job->second.source);
    if (base == m_done.end() || own == m_done.end() || base->second.empty() || own->second.empty()) return nullptr;
    matgraph::ShaderCounts& out = m_added[id];
    out = {};
    for (size_t i = 0; i < std::min(base->second.size(), own->second.size()); ++i) {
        out.instructions = std::max(out.instructions, own->second[i].instructions - base->second[i].instructions);
        out.samples = std::max(out.samples, own->second[i].samples - base->second[i].samples);
    }
    return &out;
}

const matgraph::ShaderCounts* MatCost::total() const { return added(0); }

const matgraph::ShaderCounts* MatCost::node(int id) const { return id > 0 ? added(id) : nullptr; }

} // namespace mkrender::tool
