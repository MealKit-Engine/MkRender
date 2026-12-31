#pragma once

// Adds the time a scope spends blocked on the GPU or the screen to Device::Impl::waitMs (Device::waitMs)
#include "mkrhi/Rhi.h"

#include <chrono>

namespace mkrhi::detail {

class WaitTimer {
public:
    explicit WaitTimer(f64& total) : m_total(total), m_start(std::chrono::steady_clock::now()) {}
    ~WaitTimer() { m_total += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - m_start).count(); }
    WaitTimer(const WaitTimer&) = delete;
    WaitTimer& operator=(const WaitTimer&) = delete;

private:
    f64& m_total;
    std::chrono::steady_clock::time_point m_start;
};

} // namespace mkrhi::detail
