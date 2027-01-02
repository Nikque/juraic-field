#pragma once
#include <atomic>
#include <initializer_list>
#include <string>
#include <string_view>

namespace ui {

inline std::atomic<bool> english = false;
inline bool inEnglish() { return english.load(std::memory_order_relaxed); }

struct Translation {
    const wchar_t* ja;
    const wchar_t* en;
    size_t size;

    template<size_t N>
    constexpr Translation(const wchar_t (&key)[N], const wchar_t* value) : ja(key), en(value), size(N - 1) {}
};

// Resolve literals at compile time. Keep both pointers in static menus so a language change is immediate.
template<const auto& words>
struct TableLabel {
    Translation text;

    template<size_t N>
    consteval TableLabel(const wchar_t (&ja)[N]) : text{ja, ja} {
        const std::wstring_view key(ja, N - 1);
        size_t first = 0, last = sizeof(words) / sizeof(*words);
        while (first < last) {
            const size_t mid = (first + last) / 2;
            const int order = key.compare(std::wstring_view(words[mid].ja, words[mid].size));
            if (!order) {
                text.en = words[mid].en;
                return;
            }
            if (order < 0) last = mid;
            else first = mid + 1;
        }
        throw "Missing translation";
    }

    const wchar_t* get() const { return inEnglish() ? text.en : text.ja; }
};

} // namespace ui
