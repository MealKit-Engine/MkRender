#pragma once

// Builds pipelines on several threads (Device::beginPipelines .. endPipelines). Drivers take tens of milliseconds for a pipeline they haven't cached, and both
// D3D12 devices and Vulkan devices may be asked from any thread. Own threads, not the host's workers: this runs once at start, and every host gains from it
#include "mkrhi/Rhi.h"

#include <algorithm>
#include <atomic>
#include <thread>
#include <utility>
#include <vector>

namespace mkrhi::detail {

struct PipelineBatch {
    struct Item {
        size_t slot; // index in the device's pipelines
        bool compute;
        PipelineDesc graphics;
        ComputePipelineDesc cs;
    };
    bool open = false;
    std::vector<Item> items;

    // build(item) for each item, in any order and on any thread: it writes only the item's own slot
    template <class Build>
    static void run(const std::vector<Item>& list, Build&& build) {
        std::atomic<size_t> next{0};
        const auto work = [&] {
            for (size_t i = next++; i < list.size(); i = next++) build(list[i]);
        };
        constexpr size_t kMostThreads = 8; // const-ok: drivers gain little beyond that
        const size_t threads = std::min({static_cast<size_t>(std::max(1u, std::thread::hardware_concurrency())), kMostThreads, list.size()});
        std::vector<std::thread> workers;
        for (size_t i = 1; i < threads; ++i) workers.emplace_back(work);
        work();
        for (std::thread& t : workers) t.join();
    }
};

} // namespace mkrhi::detail
