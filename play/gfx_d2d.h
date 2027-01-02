#pragma once
// The drawing of the canvas with Direct2D and DirectWrite (Windows): the few kinds of marks the game is made of
// (play/gfx.h builds the pieces of them).
#include "canvas.h"
#include <dwrite.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <string>

namespace play {

struct GfxBase {
    ID2D1RenderTarget* rt = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    IDWriteFactory* textFactory = nullptr;
    IDWriteTextFormat* font[4]{}; // 0 small, 1 normal, 2 large, 3 huge
    bool shadow = false;          // text is drawn with a dark edge (a picture is behind it)

    void fill(RectF r, ColorF c) {
        brush->SetColor(c);
        rt->FillRectangle(r, brush);
    }
    void round(RectF r, float radius, ColorF c) {
        brush->SetColor(c);
        rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush);
    }
    void frame(RectF r, float radius, ColorF c, float width) {
        brush->SetColor(c);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush, width);
    }
    void circle(float x, float y, float rx, float ry, ColorF c) {
        brush->SetColor(c);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), rx, ry), brush);
    }
    // The outline of an ellipse.
    void ring(float x, float y, float rx, float ry, ColorF c, float width) {
        brush->SetColor(c);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), rx, ry), brush, width);
    }
    // Nothing is drawn outside r until unclip.
    void clip(RectF r) { rt->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED); }
    void unclip() { rt->PopAxisAlignedClip(); }
    // Reuse the layout at the same draw position in successive frames. Tinted layouts own a target-specific
    // brush, so keep those only for the call that draws them.
    struct Line {
        std::wstring text;
        float width = 0, height = 0;
        int size = 0, align = 0;
        bool fitted = false;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    };
    std::array<Line, 64> lines;
    size_t nextLine = 0;
    void beginText() { nextLine = 0; }

    // align: -1 left, 0 centre, 1 right
    void text(const std::wstring& s, float x, float y, float w, float h, int size, ColorF c, int align = -1,
              const TextTint* level = nullptr) {
        drawLine(s, x, y, w, h, size, c, align, level, false);
    }
    void fitText(const std::wstring& s, float x, float y, float w, float h, int size, ColorF c, int align = -1,
                 const TextTint* level = nullptr) {
        if (s.empty() || w <= 4 || h <= 0) return;
        clip(D2D1::RectF(x, y, x + w, y + h));
        drawLine(s, x + 2, y, w - 4, h, size, c, align, level, true);
        unclip();
    }
    void drawLine(const std::wstring& s, float x, float y, float w, float h, int size, ColorF c, int align,
                  const TextTint* level, bool fit) {
        if (s.empty()) return;
        Line temporary;
        Line& line = level || nextLine == lines.size() ? temporary : lines[nextLine++];
        if (!line.layout || line.width != w || line.height != h || line.size != size || line.align != align ||
            line.fitted != fit || line.text != s) {
            const UINT32 length = UINT32(s.size());
            if (FAILED(textFactory->CreateTextLayout(s.c_str(), length, font[size], w, h,
                                                     line.layout.ReleaseAndGetAddressOf()))) return;
            line.layout->SetTextAlignment(align < 0 ? DWRITE_TEXT_ALIGNMENT_LEADING :
                                          align == 0 ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
            DWRITE_TEXT_METRICS metrics{};
            if (fit && SUCCEEDED(line.layout->GetMetrics(&metrics))) {
                const float scale = std::min({1.f, w / metrics.widthIncludingTrailingWhitespace, h / metrics.height});
                if (scale < 1.f) line.layout->SetFontSize(font[size]->GetFontSize() * scale, {0, length});
            }
            line.text = s;
            line.width = w;
            line.height = h;
            line.size = size;
            line.align = align;
            line.fitted = fit;
        }
        auto* layout = line.layout.Get();
        if (shadow) {
            brush->SetColor(D2D1::ColorF(0, 0, 0, 0.7f * c.a));
            for (int k = 0; k < 4; ++k) {
                const float dx = k & 1 ? 1.5f : -1.5f, dy = k & 2 ? 1.5f : -1.5f;
                rt->DrawTextLayout(D2D1::Point2F(x + dx, y + dy), layout, brush);
            }
        }
        brush->SetColor(c);
        if (level) tintText(layout, *level);
        rt->DrawTextLayout(D2D1::Point2F(x, y), layout, brush);
    }
    void tintText(IDWriteTextLayout* layout, const TextTint& part) {
        ID2D1SolidColorBrush* tint = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(part.color, &tint))) {
            layout->SetDrawingEffect(tint, DWRITE_TEXT_RANGE{UINT32(part.start), UINT32(part.length)});
            tint->Release();
        }
    }
};

} // namespace play
