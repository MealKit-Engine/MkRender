#pragma once

// Builds pipelines on several threads (Device::beginPipelines .. endPipelines). Drivers take tens of milliseconds for a pipeline they haven't cached, and both
// D3D12 devices and Vulkan devices may be asked from any thread. Own threads, not the host's workers: this runs once at start, and every host gains from it
#include "mkrhi/Log.h"
#include "mkrhi/Rhi.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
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

    // Takes the items out that can wait (PipelineDesc::later), the soonest needed first
    static std::vector<Item> takeLater(std::vector<Item>& list) {
        const auto later = [](const Item& i) { return !i.compute && i.graphics.later && i.graphics.target != Target::Overlay && i.graphics.target != Target::Present; };
        std::vector<Item> out;
        for (const Item& i : list)
            if (later(i)) out.push_back(i);
        std::erase_if(list, later);
        std::stable_sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return a.graphics.later < b.graphics.later; });
        return out;
    }
};

// Pipelines that are built while the host goes on. Their slot in the device's list stays empty until something draws with them: take() then hands the
// pipeline over, and builds it or waits for it if it has to. All but the building happens on the device's thread
template <class Handle>
class LaterPipelines {
public:
    using Item = PipelineBatch::Item;
    ~LaterPipelines() { stop([](size_t, Handle) {}); }

    void add(std::vector<Item> items, std::function<Handle(const Item&)> build) {
        if (items.empty()) return;
        const std::lock_guard lock(m_mutex);
        if (!m_build) m_build = std::move(build); // always the same one, and a thread may be calling it
        for (Item& i : items) m_jobs.push_back(std::make_unique<Job>(Job{std::move(i)}));
        // Half the cores: the host loads a level or draws at the same time
        const size_t most = std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 1, 6); // const-ok: see kMostThreads
        for (; m_running < std::min(most, m_jobs.size()); ++m_running) m_threads.emplace_back([this] { work(); });
    }
    // The pipeline of this slot, false if it isn't one of these
    bool take(size_t slot, Handle& out) {
        std::unique_lock lock(m_mutex);
        const auto at = std::find_if(m_jobs.begin(), m_jobs.end(), [&](const auto& j) { return j->item.slot == slot; });
        if (at == m_jobs.end()) return false;
        Job& job = **at;
        const auto start = std::chrono::steady_clock::now();
        if (job.state == State::Waiting) build(job, lock);
        m_done.wait(lock, [&] { return job.state == State::Done; });
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (ms > 50.0) MKRHI_INFO("Waited %.0f ms for a pipeline the driver hadn't seen yet", ms);
        out = std::move(job.built);
        std::erase_if(m_jobs, [&](const auto& j) { return j.get() == &job; });
        return true;
    }
    // Finishes all of them: put(slot, pipeline)
    template <class Put>
    void finish(Put&& put) {
        for (;;) {
            size_t slot;
            {
                const std::lock_guard lock(m_mutex);
                if (m_jobs.empty()) return;
                slot = m_jobs.back()->item.slot;
            }
            Handle h{};
            take(slot, h);
            put(slot, std::move(h));
        }
    }
    // Starts no more, waits for the ones being built and hands over what nobody took
    template <class Put>
    void stop(Put&& put) {
        {
            const std::lock_guard lock(m_mutex);
            std::erase_if(m_jobs, [](const auto& j) { return j->state == State::Waiting; });
        }
        for (std::thread& t : m_threads) t.join();
        m_threads.clear();
        for (const auto& j : m_jobs) put(j->item.slot, std::move(j->built));
        m_jobs.clear();
    }

private:
    enum class State { Waiting, Running, Done };
    struct Job {
        Item item;
        State state = State::Waiting;
        Handle built{};
    };
    void build(Job& job, std::unique_lock<std::mutex>& lock) {
        job.state = State::Running;
        lock.unlock();
        Handle built = m_build(job.item);
        lock.lock();
        job.built = std::move(built);
        job.state = State::Done;
        m_done.notify_all();
    }
    void work() {
        std::unique_lock lock(m_mutex);
        for (;;) {
            const auto next = std::find_if(m_jobs.begin(), m_jobs.end(), [](const auto& j) { return j->state == State::Waiting; });
            if (next == m_jobs.end()) break;
            build(**next, lock); // a job stays where it is in memory, and take() leaves it until it is done
        }
        --m_running;
    }
    std::mutex m_mutex;
    std::condition_variable m_done;
    std::vector<std::unique_ptr<Job>> m_jobs;
    std::vector<std::thread> m_threads;
    std::function<Handle(const Item&)> m_build;
    size_t m_running = 0;
};

} // namespace mkrhi::detail
