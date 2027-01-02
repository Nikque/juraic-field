#pragma once
#include "english.h"
// The drawing of the game: the marks of the system (Direct2D on Windows, play/gfx_d2d.h; elsewhere a drawing
// engine of its own, play/gfx_soft.h) and the pieces built of them.
#ifdef _WIN32
#include "gfx_d2d.h"
#include <wrl/client.h>
#else
#include "gfx_soft.h"
#endif

#include <array>
#include <cmath>

namespace play {

struct Gfx : GfxBase {
    // The lettering is rasterized once. Only the small points of light change with the frame.
    static constexpr int badgeW = 240, badgeH = 64;
    static const std::array<uint32_t, badgeW * badgeH>& badge() {
        static const auto pixels = [] {
            std::array<uint32_t, badgeW * badgeH> image{};
            // Strokes of Lv51Ex, in a 120 by 32 box.
            constexpr int lines[][4] = {
                {7,6,7,25},{7,25,18,25},{24,12,30,25},{30,25,36,12},
                {55,6,43,6},{43,6,42,15},{42,15,51,15},{51,15,55,18},{55,18,55,22},{55,22,52,25},{52,25,43,25},
                {63,10,69,6},{69,6,69,25},{64,25,74,25},
                {82,6,82,25},{82,6,96,6},{82,15,94,15},{82,25,96,25},
                {103,12,115,25},{103,25,115,12}
            };
            for (int y = 0; y < badgeH; ++y) for (int x = 0; x < badgeW; ++x) {
                float d = 1000;
                for (const auto& s : lines) {
                    const float dx = float(s[2]-s[0]), dy = float(s[3]-s[1]);
                    const float a = x*.5f-s[0], b = y*.5f-s[1];
                    const float t = std::clamp((a*dx+b*dy)/(dx*dx+dy*dy), 0.f, 1.f);
                    d = std::min(d, (a-t*dx)*(a-t*dx)+(b-t*dy)*(b-t*dy));
                }
                if (d > 20.25f) continue;
                const float f = std::clamp((y-8)/46.f, 0.f, 1.f)*3;
                const int k = std::min(2, int(f));
                constexpr int shade[] = {122,137,59,9}, blue[] = {128,138,62,10};
                const auto mix = [&](const int* v) { return unsigned(v[k]+(v[k+1]-v[k])*(f-k)+.5f); };
                const unsigned gray = mix(shade);
                image[size_t(y)*badgeW+x] = d <= 4.f ? 0xFF000000u | gray<<16 | gray<<8 | mix(blue)
                                           : d <= 14.44f ? 0xFFFFFFFFu : 0xFF262634u;
            }
            return image;
        }();
        return pixels;
    }
#ifdef _WIN32
    Microsoft::WRL::ComPtr<ID2D1Bitmap> badgeBitmap;
#endif
    void level(const std::wstring& word, float x, float y, float w, float h, int size, ColorF color, int align, int64_t frame, bool fitted = true) {
        const auto at = word.find(L"Lv51Ex");
        const auto plain = [&](const std::wstring& textValue, float left, float width, int side) {
            if (fitted) fitText(textValue, left, y, width, h, size, color, side);
            else text(textValue, left, y, width, h, size, color, side);
        };
        if (at == std::wstring::npos) return plain(word, x, w, align);
        const float height = std::min(h, size == 0 ? 24.f : 30.f);
        const float width = std::min(w, height * 3.75f);
        const size_t end = at + 6;
        const float before = at ? std::min((w-width)*.45f, roomBefore(std::wstring_view(word).substr(0,at), height)) : 0.f;
        const float after = word.size() > end ? std::min(w-width-before, float(word.size()-end)*height*.75f) : 0.f;
        const float gap = w-before-width-after;
        const float left = x+before+(align < 0 ? 0.f : align == 0 ? gap/2 : gap);
        const float top = y+(h-height)/2;
        const RectF box = rectF(left,top,left+width,top+height);
#ifdef _WIN32
        if (!badgeBitmap) {
            const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (FAILED(rt->CreateBitmap(D2D1::SizeU(badgeW,badgeH), badge().data(), badgeW*4, props, badgeBitmap.GetAddressOf())))
                return plain(word,x,w,align);
        }
        rt->DrawBitmap(badgeBitmap.Get(), box, color.a);
#else
        raster.image(badge().data(), badgeW, badgeH, rectF(0,0,badgeW,badgeH), box);
#endif
        if (before) plain(word.substr(0,at),left-before,before,1);
        if (after) plain(word.substr(end),left+width,after,-1);
        constexpr float lights[][2] = {{.04f,.18f},{.21f,.84f},{.34f,.35f},{.55f,.15f},{.72f,.76f},{.94f,.24f}};
        for (int k = 0; k < 6; ++k) {
            const float a = float((frame + k*19) % 72)/72;
            const float radius = .55f + 1.15f * (1.f-std::abs(2*a-1));
            circle(left+width*lights[k][0],top+height*lights[k][1],radius,radius,
                   rgb(255,255,255,color.a*(.25f+.75f*a)));
        }
    }
    // One piece centred at (cx, cy). scale shrinks it. sx and sy change its
    // shape (the bounce after landing); its bottom stays where it is.
    void piece(Cell c, float cx, float cy, float alpha = 1, float scale = 1, float size = CELL, float sx = 1, float sy = 1) {
        const float r = size * 0.47f * scale, rx = r * sx, ry = r * sy;
        cy += r * 0.94f * (1 - sy);
        const ColorF base = pieceColor(c, alpha);
        circle(cx, cy + ry * 0.04f, rx, ry * 0.94f, rgb(20, 24, 40, alpha * 0.55f));
        circle(cx, cy, rx * 0.93f, ry * 0.88f, base);
        circle(cx - rx * 0.28f, cy - ry * 0.42f, rx * 0.34f, ry * 0.2f, rgb(255, 255, 255, alpha * 0.35f));
        if (c == GARBAGE) {
            circle(cx, cy + ry * 0.1f, rx * 0.42f, ry * 0.36f, rgb(120, 126, 140, alpha));
            return;
        }
        for (int side = -1; side <= 1; side += 2) {
            circle(cx + side * rx * 0.32f, cy + ry * 0.02f, rx * 0.2f, ry * 0.24f, rgb(255, 255, 255, alpha));
            circle(cx + side * rx * 0.32f, cy + ry * 0.07f, rx * 0.1f, ry * 0.13f, rgb(24, 24, 36, alpha));
        }
    }
    // A piece in one of the shapes of the bounce (Timing::bounceLock, bounceFall).
    void bouncing(Cell c, float cx, float cy, int shape) {
        static const float sx[4] = {1, 1.12f, 0.82f, 1}, sy[4] = {1, 0.85f, 0.98f, 0.95f};
        piece(c, cx, cy, 1, 1, CELL, sx[shape], sy[shape]);
    }
};

} // namespace play
