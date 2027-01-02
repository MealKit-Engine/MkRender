#pragma once

// What a material graph costs, counted like the editor's surface shader budgets (module-render Renderer::surfaceStats): the
// instructions and texture samples surf() adds to the plain material. The graph's total is the most expensive lighting model;
// a node's figure covers it and everything feeding it, in the first model. One compile at a time, on a thread
#include "MatGraph.h"

#include <atomic>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace mkrender::tool {

class MatCost {
public:
    ~MatCost();
    // Once per frame. key = the graph as saved after its last finished change (no compiles while a number is dragged)
    void update(const matgraph::Graph& graph, const std::string& key, const std::string& project, const matgraph::SubgraphSource& subgraphs);
    // The same for a surface file's text as it is (a hand-written shader): the total only
    void updateSource(const std::string& code, const std::string& project);
    // Every compile it was given is done, whether it counted or failed
    bool finished() const;
    // nullptr = not counted (yet, or it doesn't compile)
    const matgraph::ShaderCounts* total() const;
    const matgraph::ShaderCounts* node(int id) const;
    bool busy() const { return m_thread.joinable(); }
    int instructionBudget() const { return m_instructionBudget; } // 0 = no limit
    int sampleBudget() const { return m_sampleBudget; }

private:
    struct Job {
        std::string source;
        bool allModels = false;
    };
    using Counts = std::vector<matgraph::ShaderCounts>; // per lighting model; empty = failed
    void compile(Job job);
    void readBudgets(const std::string& project);
    void step(); // starts the next compile, takes a finished one
    const matgraph::ShaderCounts* added(int id) const;

    std::string m_key;
    std::map<int, Job> m_jobs; // -1 the plain material, 0 the whole graph, else a node
    std::map<std::string, Counts> m_done; // by source, so an unchanged node isn't compiled again
    std::thread m_thread;
    std::atomic<bool> m_finished{false};
    std::string m_source; // the thread's job and result
    Counts m_result;
    mutable std::map<int, matgraph::ShaderCounts> m_added;
    int m_instructionBudget = 300, m_sampleBudget = 4;
};

} // namespace mkrender::tool
