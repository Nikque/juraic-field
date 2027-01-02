#pragma once
#include "raster.h"
#include <array>
#include <string>

namespace play {
// A cached layer may be copied only onto exactly the same pixels.
struct MobileLayer {
    using Box = Raster::Box;
    Box bounds{};
    std::vector<uint32_t> under, painted;
    std::wstring word;
    std::array<float, 12> key{};
    bool shown = false;

    template<class Draw>
    void draw(Raster& r, Box b, const std::wstring& text, std::array<float, 12> values, Draw paint) {
        b.x0 = std::max(b.x0, 0);
        b.y0 = std::max(b.y0, 0);
        b.x1 = std::min(b.x1, r.width);
        b.y1 = std::min(b.y1, r.height);
        if (b.x0 >= b.x1 || b.y0 >= b.y1) return paint();
        const int w = b.x1 - b.x0;
        const size_t n = size_t(w) * (b.y1 - b.y0);
        if (n > (text.empty() ? 900000u : 120000u)) return paint();
        bool hit = key == values && word == text && bounds.x0 == b.x0 && bounds.y0 == b.y0 &&
                   bounds.x1 == b.x1 && bounds.y1 == b.y1 && painted.size() == n;
        const auto row = [&](int y) { return r.px.data() + size_t(y) * r.width + b.x0; };
        const auto at = [&](int y) { return size_t(y - b.y0) * w; };
        for (int y = b.y0; hit && y < b.y1; ++y)
            hit = std::equal(row(y), row(y) + w, under.data() + at(y));
        if (hit) {
            for (int y = b.y0; y < b.y1; ++y) std::copy_n(painted.data() + at(y), w, row(y));
            return;
        }
        key = values;
        word = text;
        bounds = b;
        under.resize(n);
        painted.resize(n);
        for (int y = b.y0; y < b.y1; ++y) std::copy_n(row(y), w, under.data() + at(y));
        paint();
        for (int y = b.y0; y < b.y1; ++y) std::copy_n(row(y), w, painted.data() + at(y));
    }
};
} // namespace play
