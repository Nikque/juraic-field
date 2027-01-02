#pragma once
#include <chrono>

namespace juraic_gui {
inline bool idleObserved(std::chrono::milliseconds elapsed, int ticks) {
    return elapsed.count() >= 2200 && ticks >= 15;
}
// A worker had `allowed` seconds: of the clock, and of the processor as well (less when other programs hold it). One that
// waits for ever takes no processor: two minutes more of the clock end that.
inline bool waitedLongEnough(double clock, double processor, double allowed) {
    return clock >= allowed && (processor >= allowed || clock >= allowed + 120);
}
inline bool searchObserved(std::chrono::milliseconds elapsed, int ticks, int saved) {
    return elapsed.count() >= 1500 && ticks >= 10 && saved >= 3;
}
}
