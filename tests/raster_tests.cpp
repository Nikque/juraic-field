// The drawing engine of the systems without Direct2D (play/raster.h): a filled shape has the same pixels drawn as it is,
// where the inside of every row is painted at once, and drawn through a window one pixel wide at a time, where each pixel
// is looked at by itself.
#ifdef _WIN32
#define NOMINMAX // (canvas.h takes the headers of Direct2D)
#endif
#include "../play/raster.h"

#include <cstdio>
#include <functional>
#include <random>

using namespace play;

int main() {
    constexpr int WIDTH = 96, HEIGHT = 64;
    std::mt19937 rng(20270102);
    const auto some = [&](float from, float to) { return std::uniform_real_distribution<float>(from, to)(rng); };
    int failures = 0, shapes = 0;
    long painted = 0;
    for (int k = 0; k < 6000; ++k) {
        Raster whole, narrow;
        for (Raster* r : {&whole, &narrow}) r->resize(WIDTH, HEIGHT), r->clear(ColorF(0.2f, 0.4f, 0.6f, 1.f));
        const float scale = k % 3 ? some(0.3f, 2.5f) : 1.f, dx = k % 3 ? some(-4, 4) : 0.f, dy = k % 3 ? some(-4, 4) : 0.f;
        whole.scale = narrow.scale = scale, whole.dx = narrow.dx = dx, whole.dy = narrow.dy = dy;
        const ColorF colour(some(0, 1), some(0, 1), some(0, 1), k % 2 ? 1.f : some(0, 1));
        // (large and small, some thinner than a pixel, some partly outside)
        const float size = k % 5 ? 60.f : 2.f, x = some(-10, 70), y = some(-10, 50), w = some(0, size), h = some(0, size), radius = some(0, 20);
        const std::function<void(Raster&)> draw = [&](Raster& r) {
            if (k % 4 == 0) r.fillRect(RectF{x, y, x + w, y + h}, colour);
            else if (k % 4 == 1) r.fillRound(RectF{x, y, x + w, y + h}, radius, colour);
            else r.fillEllipse(x, y, w / 2, h / 2, colour);
        };
        draw(whole);
        for (int column = 0; column < WIDTH; ++column) {
            narrow.clip(RectF{(float(column) - dx) / scale, -1e4f, (float(column + 1) - dx) / scale, 1e4f});
            draw(narrow);
            narrow.unclip();
        }
        ++shapes;
        Raster before;
        before.resize(WIDTH, HEIGHT), before.clear(ColorF(0.2f, 0.4f, 0.6f, 1.f));
        for (size_t i = 0; i < whole.px.size(); ++i) painted += whole.px[i] != before.px[i];
        if (whole.px != narrow.px && ++failures <= 10) std::printf("FAILED shape %d of kind %d: %g %g %g %g, radius %g, scale %g\n", k, k % 4, x, y, w, h, radius, scale);
    }
    std::printf("%d shapes, %ld pixels painted, %d not the same\n", shapes, painted, failures);
    return failures || painted < 100000 ? 1 : 0;
}
