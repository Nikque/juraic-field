#pragma once
// 出た瞬間の組を、手ごとに一番早く次へ進める道の探索（記録の時計：game/timing.h の recordedRules）。
//
// 何も外さない：どのフレームでも、左右・回転・下のどれを押しても離してもよい。使わないのは、組が下がれる間に何も押さないフレームだけ。
// 探すのは ai::FastestSearch（everyWay）。ここには、それを速くする見積もり（WayBound）と、答えの選び方（WaySearch）を置く。
//
// 答えの選び方：着地の終わりが一番早い道。同じ早さなら、全フレームで下を押す道（読み落とされた時に前の入力が続いても、遅れない）。その中では、一番早く固定する道。
// それも同じ道が2本以上ある時は、どれでもよい（下入力の点は、その道の物になる）。
#include "../../ai/way_bound.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <utility>
#include <vector>

namespace juraic::net {

using ai::WayBound;

// 見つけた道。lock：固定までのフレームの数（操作の列の長さ）、end：着地の終わりまで（0：道が無い）、soft：下入力の点。
struct FoundWay {
    int end = 0, lock = 0, soft = 0;
    std::vector<uint8_t> buttons;
};

class WaySearch {
public:
    static constexpr int LATEST = 90;
    int latest = LATEST; // これより遅い道は探さない
    int maxStates = 1 << 30;
#ifdef JURAIC_WAYS_GEN
    bool tops = false;   // 見積もりを、低い列の上に浮いた駒があってもなくても成り立つ物にする
#endif
    int states = 0;      // 前の探索の手順の数
    bool gaveUp = false; // 前の探索は maxStates で止めた（答えは、それまでに見つけた、一番早いとは限らない道）

    // 今の姿 from から target へ、着地が一番早く終わる道。同じ早さなら、全フレームで下を押す道（その中では、一番早く固定する道）。
    // guess：初めに探す遅さの上限（それまでに無ければ latest まで探す。答えは変わらない。0：無し）。known は WayBound::set と同じ。
    bool find(const GameField& field, const PairControl& from, Placement target, const Timing& timing, FoundWay& way, int guess = 0, const bool* known = nullptr) {
        states = 0, gaveUp = false;
        way = {};
        FoundWay sooner;
        if (guess <= 0 || guess >= latest) guess = directLimit(field, from, target, timing);
        if (!(guess > 0 && guess < latest && search(field, from, target, timing, guess, true, way, known)) && !search(field, from, target, timing, latest, true, way, known)) way = {};
        if (searchBounded(field, from, target, timing, way.end ? way.end - 1 : latest, false, sooner, known,
                          way.end > 0)) {
            way = std::move(sooner);
            tidy(field, from, target, timing, way);
        }
        return way.end > 0;
    }

    // 着地が limit フレーム以内に終わる一番早い道。down：全フレームで下を押す道だけ。
    bool search(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int limit, bool down, FoundWay& way, const bool* known = nullptr) {
        return searchBounded(field, from, target, timing, limit, down, way, known, false);
    }

private:
    // A replayed all-down path bounds the first search without changing its tie breaking.
    int directLimit(const GameField& field, PairControl p, Placement target, const Timing& timing) const {
        const detail::Cells cells(field);
        for (int frame = 1; frame < latest && !p.locked; ++frame) {
            uint8_t buttons = BTN_DOWN;
            if (p.x != target.x && !p.moveWait) buttons |= p.x < target.x ? BTN_RIGHT : BTN_LEFT;
            if (p.dir != target.dir) {
                const auto turn = ((p.dir + 1) & 3) == target.dir ? BTN_CW : BTN_CCW;
                if (!(turn & p.held)) buttons |= turn;
            }
            const auto e = stepPair(p, cells, buttons, timing);
            if (p.locked && p.x == target.x && p.dir == target.dir)
                return frame + timing.landAfterLock(restedFrames(p, timing));
            if ((buttons & (BTN_LEFT | BTN_RIGHT)) && !e.moved) break;
            if ((buttons & (BTN_CW | BTN_CCW)) && !e.rotated) break;
        }
        return 0;
    }

    // A successful search has already built the bound for this field and a larger limit.
    bool searchBounded(const GameField& field, const PairControl& from, Placement target, const Timing& timing,
                       int limit, bool down, FoundWay& way, const bool* known, bool reuse) {
#ifdef JURAIC_WAYS_GEN
        for (int x = 0; x < W; ++x) search_.known[x] = !known || known[x];
        const bool anyTop = tops;
#else
        constexpr bool anyTop = false;
#endif
        // Match the generator's ordering of tied paths from spawn.
        search_.tops = anyTop || (timing.floorKickLimit && target.x == target.childX() && from == spawnPair(timing));
        search_.everyWay = true, search_.downAlways = down, search_.bound = nullptr;
        if (limit <= 0 || search_.estimate(field, from, target, timing, 100) > limit) return false;
        if (timing.landThenLock && timing.firstOwnLanding) {
            if (!reuse) bound_.set(field, target, timing, limit, known, anyTop);
            search_.bound = &bound_;
        }
        search_.maxStates = std::max(0, maxStates - states);
        const bool found = search_.find(field, from, target, timing, 100, limit, way.buttons, way.soft, way.end);
        states += search_.states, gaveUp = gaveUp || search_.gaveUp;
        way.lock = int(way.buttons.size());
        return found;
    }

    // 終わり・固定・置き先が変わらない限り、下を離したフレームに下を足す。足せないフレームで、効かないボタンを新しく押す所は、前のフレームのボタンを押したままにする。
    static void tidy(const GameField& field, const PairControl& from, Placement target, const Timing& timing, FoundWay& way) {
        const detail::Cells cells(field);
        const auto same = [&](const std::vector<uint8_t>& buttons) {
            PairControl p = from;
            int soft = 0;
            for (const uint8_t b : buttons) {
                if (p.locked || (!b && cells.canStepDown(p))) return false;
                soft += stepPair(p, cells, b, timing).dropBonus;
            }
            if (!p.locked || p.x != target.x || p.dir != target.dir || way.lock + timing.landAfterLock(restedFrames(p, timing)) != way.end) return false;
            way.soft = soft;
            return true;
        };
        for (size_t i = 0; i < way.buttons.size(); ++i) {
            if (way.buttons[i] & BTN_DOWN) continue;
            const uint8_t was = way.buttons[i], before = i ? way.buttons[i - 1] : from.held;
            for (const uint8_t b : {uint8_t(was | BTN_DOWN), uint8_t(before & ~BTN_DOWN), was}) {
                way.buttons[i] = b;
                if (b && same(way.buttons)) break;
                way.buttons[i] = was;
            }
        }
    }

    ai::FastestSearch search_;
    WayBound bound_;
};

} // namespace juraic::net
