#pragma once
#ifdef __ANDROID__
#include "mobile_hints.h"
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>

namespace play {
struct MobileFrame {
    using Clock = std::chrono::steady_clock;
    Clock::time_point start;
    int mode = 0, level = 0, nativeW = 0, nativeH = 0;
    int count = 0, high = 0, low = 0, slow = 0, fast = 0;
    bool half = false, skipped = false;
    bool due() {
        skipped = half && !skipped;
        return !skipped;
    }
    std::array<double, 30> times{};
    int cap(int i) const { return i == 0 ? 1080 : i == 1 ? 900 : 720; }
    void fit(int& w, int& h) const {
        const int limit = mode == 1 ? h : mode == 2 ? 1080 : mode == 3 ? 720 : cap(level);
        if (h <= limit) return;
        w = std::max(1, int((int64_t(w) * limit + h / 2) / h));
        h = limit;
    }
    bool begin(int setting, int& w, int& h) {
        if (setting != mode || w != nativeW || h != nativeH) {
            *this = MobileFrame{};
            mode = setting;
            nativeW = w;
            nativeH = h;
            while (level < 2 && h <= cap(level + 1)) ++level;
        }
        fit(w, h);
        start = Clock::now();
        return h < nativeH;
    }
    void sample(double ms) {
        times[count++] = ms;
#ifdef __ANDROID__
        static MobileHints hints;
        if (count < int(times.size())) hints.update(ms, -1);
#endif
        if (count < int(times.size())) return;
        count = 0;
        std::sort(times.begin(), times.end());
        const double median = (times[14] + times[15]) / 2;
#ifdef __ANDROID__
        hints.update(ms, median);
#endif
        high = median > 14 ? high + 1 : 0;
        low = median < 8 ? low + 1 : 0;
        if (!mode && ((high >= 2 && level < 2) ||
                      (low >= 16 && level && nativeH > cap(level) && !half))) {
            level += high ? 1 : -1;
            high = low = slow = fast = 0;
            return;
        }
        slow = median > 15.5 ? slow + 1 : 0;
        fast = median < 12 ? fast + 1 : 0;
        if (slow >= 3) half = true;
        if (fast >= 8) half = false;
    }
    void sent() {
        sample(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    }
};
} // namespace play
