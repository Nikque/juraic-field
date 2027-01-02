#pragma once
// The seats of a new round looked for near where those of the rounds before it were, before the whole of the program's
// data is scanned for them: the game makes the objects of a round anew, mostly where it made earlier ones. Plain
// reckoning, nothing is read here.
//
// An object of a round that is over may still lie there as it was. A whole scan finds it beside those of the new round
// and binds neither; a look at a part may find it alone. So seats found near are followed only when they are of a round
// that has not begun (PrimaryNear14::unbegun) or of one that goes on (PrimaryNear14::goes), and a round that does not
// begin for long is held against a whole scan (PrimaryNear14::refuse).
#include "primary14.h"
#include <algorithm>
#include <deque>
#include <vector>

namespace play::realgame {

class PrimaryNear14 {
public:
    static constexpr uint64_t SPAN = uint64_t(128) << 10; // so many bytes before and after each place are looked at
    static constexpr size_t KEPT = 16;                    // the bindings whose places are kept
    struct Window {
        uint64_t from = 0, to = 0;
        bool operator==(const Window&) const = default;
    };
    // Another process: nothing is known of it.
    void reset() { places_.clear(), refused_ = {}; }
    // The seats were bound.
    void found(const PrimaryBinding14& binding) {
        std::array<uint64_t, 8> at{};
        for (size_t s = 0; s < 2; ++s) {
            const PrimarySeatBinding14& b = binding.seat[s];
            at[s * 4] = b.player, at[s * 4 + 1] = b.field, at[s * 4 + 2] = b.top, at[s * 4 + 3] = b.operate;
        }
        places_.push_back(at);
        if (places_.size() > KEPT) places_.pop_front();
    }
    bool any() const { return !places_.empty(); }
    // Where to look: around every place kept, in order, none twice. (Of the pages there only those the program works with
    // are to be read: PageQueryReader14::present.)
    std::vector<Window> windows() const {
        std::vector<Window> out, all;
        for (const auto& at : places_)
            for (const uint64_t a : at)
                if (a) {
                    const uint64_t from = a > SPAN ? a - SPAN : 1;
                    all.push_back({from, a < UINT64_MAX - SPAN ? a + SPAN : UINT64_MAX});
                }
        std::sort(all.begin(), all.end(), [](const Window& a, const Window& b) { return a.from < b.from; });
        for (const Window& w : all)
            if (!out.empty() && w.from <= out.back().to) out.back().to = std::max(out.back().to, w.to);
            else out.push_back(w);
        return out;
    }

    using Seats = std::array<std::optional<PrimarySeat14>, 2>;
    // Both seats are of a round that is made ready: no frame of it has gone by, no pair has been put or is in the hands, and
    // both fields are empty.
    static bool unbegun(const Seats& seats) {
        return std::all_of(seats.begin(), seats.end(), [](const auto& s) {
            return s && !terminalField14(s->pose.fieldState) && s->pose.count108 <= 1 &&
                   !s->pose.lockedPairs && !s->pose.operating && s->field == juraic::GameField{};
        });
    }
    // Both seats are of a round that goes on: their counters were lower `before` (the same seats, some frames earlier).
    static bool goes(const Seats& before, const Seats& now) {
        return before[0] && before[1] && advances({before[0]->pose.count108, before[1]->pose.count108}, now);
    }
    static bool advances(const std::array<uint32_t, 2>& from, const Seats& now) {
        for (size_t s = 0; s < 2; ++s)
            if (!now[s] || terminalField14(now[s]->pose.fieldState) || now[s]->pose.count108 <= from[s]) return false;
        return true;
    }
    // Seats taken for those of a round not begun were none (a whole scan did not bind them): not taken again.
    void refuse(const PrimaryBinding14& binding) { refused_ = {binding.seat[0].player, binding.seat[1].player}; }
    bool refused(const PrimaryBinding14& binding) const {
        return refused_[0] && refused_ == std::array<uint64_t, 2>{binding.seat[0].player, binding.seat[1].player};
    }
    // ... but these are (a whole scan has bound them, or their round has gone on).
    void sure(const PrimaryBinding14& binding) {
        if (refused(binding)) refused_ = {};
    }
    static bool same(const PrimaryBinding14& a, const PrimaryBinding14& b) {
        for (size_t s = 0; s < 2; ++s)
            if (a.seat[s].player != b.seat[s].player || a.seat[s].field != b.seat[s].field || a.seat[s].top != b.seat[s].top) return false;
        return true;
    }

private:
    std::deque<std::array<uint64_t, 8>> places_; // player, field, board and operator of each seat
    std::array<uint64_t, 2> refused_{};
};

} // namespace play::realgame
