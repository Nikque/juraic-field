#pragma once
#ifdef __ANDROID__
#include <algorithm>
#include <atomic>
#include <sys/resource.h>
#include <unistd.h>

namespace mobile_cpu {
inline std::atomic<int> reduction{0};
inline std::atomic<int> offered{0};

inline void lowerPriority() {
    if (getpriority(PRIO_PROCESS, 0) < 5) setpriority(PRIO_PROCESS, 0, 5);
}

// The caller always participates, even when all its helpers are resting.
inline int available(int helpers) {
    int seen = offered.load(std::memory_order_relaxed);
    while (seen < helpers && !offered.compare_exchange_weak(seen, helpers, std::memory_order_relaxed)) {}
    return std::max(0, helpers - reduction.load(std::memory_order_relaxed));
}
} // namespace mobile_cpu
#endif
