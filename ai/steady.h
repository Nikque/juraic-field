#pragma once
// Keep the threads that search for placements below the thread that draws the game when they wake up.
#include <future>
#include <utility>
#if defined(_WIN32)
extern "C" {
__declspec(dllimport) void* __stdcall GetCurrentThread(void);
__declspec(dllimport) int __stdcall GetThreadPriorityBoost(void*, int*);
__declspec(dllimport) int __stdcall SetThreadPriorityBoost(void*, int);
}
#endif

namespace juraic::ai {

inline void steadyThread() {
#if defined(_WIN32)
    SetThreadPriorityBoost(GetCurrentThread(), 1);
#endif
}

template <class F> auto thinkAside(F f) {
    return std::async(std::launch::async, [f = std::move(f)]() mutable {
#if defined(_WIN32)
        // The next task on a pooled thread inherits its settings.
        int off = 0;
        const bool change = GetThreadPriorityBoost(GetCurrentThread(), &off) && !off;
        struct Restore {
            bool changed;
            ~Restore() {
                if (changed) SetThreadPriorityBoost(GetCurrentThread(), 0);
            }
        } restore{change && SetThreadPriorityBoost(GetCurrentThread(), 1)};
#endif
        return f();
    });
}

} // namespace juraic::ai
