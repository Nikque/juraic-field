#pragma once
// 出た瞬間の組を、手ごとに一番早く次へ進める道の探索（記録の時計：game/timing.h の recordedRules）。
//
// 何も外さない：どのフレームでも、左右・回転・下のどれを押しても離してもよい。使わないのは、組が下がれる間に何も押さないフレームだけ。
// 探すのは ai::FastestSearch（everyWay）。ここには、それを速くする見積もり（WayBound）と、答えの選び方（WaySearch）を置く。
//
// 答えの選び方：着地の終わりが一番早い道。同じ早さなら、全フレームで下を押す道（読み落とされた時に前の入力が続いても、遅れない）。その中では、一番早く固定する道。
// それも同じ道が2本以上ある時は、どれでもよい（下入力の点は、その道の物になる）。
#include "ai/fastest.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <vector>

namespace juraic::net {

// 今の姿から着地の終わりまでに、少なくとも要るフレーム。
//
// 軸の列・高さ（半段）・落下の端数だけの粗い盤で、行き先から逆に数える。1フレームにできる事を、できない組み合わせも含めて許す：
//   半段下がる／左右へ動く（2フレーム。その間は自然の落下だけ）／壁や高い列の反対へ押し出される回転／床から1段上がる回転／
//   両側がふさがった所で1段上がる素早い回転。
// （1段下がる素早い回転は、行き先の列でだけ役に立つ：ほかの列では、出るのに、回した段より上へ戻らなければならない）
// 行き先の列で両側がふさがった所（溝）は、溝の中を全部探した答えの表（GROOVE）を引く。
class WayBound final : public ai::FastestSearch::Bound {
public:
    // limit より遅い所は数えない（limit + 1 とする）。known：高さを使ってよい列（空：全部）。ほかの列は、どの高さでもある物とする。
    void set(const GameField& field, Placement target, const Timing& timing, int limit, const bool* known = nullptr) {
        field.heights(h_);
        for (int x = 0; x < W; ++x) {
            top_[x] = h_[x];
            if (known && !known[x]) h_[x] = 0, top_[x] = WALL;
        }
        fall_ = timing.fallPerFrame, land_ = timing.landFrames, slow_ = timing.quickDownDrag != 0;
        goal_ = target.x, dir_ = target.dir, far_ = limit + 1;
        const int child = target.childX();
        const bool side = target.dir == LEFT || target.dir == RIGHT;
        splits_ = side && h_[goal_] != h_[child];
        below_ = target.dir == DOWN;
        const int rest = side ? std::max(h_[goal_], h_[child]) : h_[goal_];
        // （上に駒のある列は、組が通れる一番高い段まで、壁と同じ）
        const auto top = [&](int x) { return x < 0 || x >= W ? WALL : top_[x]; };
        for (int x = 0; x < W; ++x) closed_[x] = std::min(top(x - 1), top(x + 1));
        groove_ = !side && closed_[goal_] > h_[goal_];
        // 着地の動きの時計が数え始められる所：行き先まで、平らか1段ずつの下りで滑っていける列に、横たわった姿。
        // （溝の中では素早い回転で子が上の姿と下の姿が入れ替わり、時計はそのまま進む）
        std::fill(std::begin(lies_), std::end(lies_), 0u);
        if (splits_) {
            lies_[goal_] = 1u << 2 * rest;
        } else {
            for (const int way : {1, -1})
                for (int x = goal_, low = h_[goal_], high = h_[goal_] - 1; x >= 0 && x < W; x += way) { // （low〜high：滑ってこられる高さ）
                    low = std::max(low, h_[x]), high = std::min(high + 1, top_[x]);
                    if (low > high) break;
                    for (int h = low; h <= high && h < ROW_14; ++h) lies_[x] |= (below_ ? 4u : 1u) << 2 * h | (groove_ ? (x == goal_ ? 5u : 1u) << 2 * h : 0u);
                }
        }
        arrived_ = splits_ ? land_ : land_ - 1;
        for (int x = 0; x < W; ++x)
            for (int level = 0; level < LEVELS; ++level) {
                int v = far_;
                if (inGroove(x, level)) v = std::min(far_, groove(level - 2 * h_[x]));
                else if (starts(x, level)) v = land_;
                for (int g = 0; g < GAINS; ++g) need_[x][level][g] = uint8_t(v);
            }
        while (sweep()) {}
    }

    int operator()(const PairControl& p) const override {
        const int level = 2 * p.y + (p.upper ? 1 : 0);
        // （床から上がって待っている組は、次の回転で、上がる前の端数に戻る）
        int gain = p.lifted ? HALF_STEP - 1 : p.grounded ? detail::dueOn(p, fall_) : p.gain;
        int v;
        if (p.moveWait) { // （動いている間のもう1フレーム：自然の落下だけ）
            gain += fall_;
            v = arrive(p.x, level, std::min(gain, HALF_STEP - 1) / GAIN);
            if (gain >= HALF_STEP && level - 1 >= 2 * h_[p.x]) v = std::min(v, arrive(p.x, level - 1, 0));
            v += p.moveWait;
        } else if (inGroove(p.x, level)) {
            const int state = p.quickLock ? 1 + p.quickLock : p.quickWindow ? 1 : 0;
            v = GROOVE[slow_][below_][p.dir == DOWN][state].at(level - 2 * h_[p.x], p.dir == DOWN);
        } else {
            v = need_[p.x][level][std::min(gain, HALF_STEP - 1) / GAIN];
        }
        // （数えている時計は、素早い回転と、14段目で子が押される動きのほかの回転で止まる：向きが違えば、そのままでは終わらない）
        const bool turns = p.dir != dir_ && !(groove_ && (p.dir == UP || p.dir == DOWN)) && !(p.dir == UP && p.y == ROW_14 - 1);
        if (p.owned && !splits_ && !turns && lies_[p.x]) v = std::min(v, land_ - int(p.ownFrames));
        return v;
    }

#ifdef JURAIC_WAYS_GEN
    // 13段目で子が上の組が、浮いた駒に子を押されて、列 x へ動いた後（子は dir の側）に、少なくとも要るフレーム（押される前から着地の時計が
    // 動いている時のほか）。
    int pushed(int x, uint8_t dir, const Timing& timing) const {
        PairControl p = spawnPair(timing);
        p.x = int8_t(x), p.y = int8_t(ROW_14 - 1), p.dir = dir, p.moveWait = 1, p.owned = p.grounded = p.lifted = false;
        int least = far_;
        for (const bool upper : {false, true})
            for (int g = 0; g < GAINS; ++g) p.upper = upper, p.gain = int16_t(std::min(g * GAIN, HALF_STEP - 1)), least = std::min(least, (*this)(p));
        p.gain = HALF_STEP - 1;
        for (const bool upper : {false, true}) p.upper = upper, least = std::min(least, (*this)(p));
        return least;
    }
    // その時、前から動いている時計で終わる事もあり得るか。
    bool clocked(int x, uint8_t dir) const { return !splits_ && lies_[x] && dir == dir_; }
#endif

private:
    static constexpr int LEVELS = 26, GAIN = 20, GAINS = 7; // 軸の高さ（半段）、落下の端数の区分
    static constexpr int WALL = ROW_14 + 2;                 // 組の通れない高さ
    int h_[W]{}, top_[W]{}, closed_[W]{}; // 列の高さ（分からない列は、一番低い時と高い時）、この段より下では両側がふさがっている高さ
    uint32_t lies_[W]{}; // その列で横たわって、時計が数え始められる高さ（半段の旗）
    int goal_ = 0, fall_ = 0, land_ = 0, far_ = 0, arrived_ = 0;
    uint8_t dir_ = UP;
    bool splits_ = false, below_ = false, groove_ = false, slow_ = false;
    uint8_t need_[W][LEVELS][GAINS]{};

    // 溝の中の姿から着地の終わりまで：床からの半段が1つ増えるごとに、旗の立っている所で1フレーム増える。
    struct Row {
        uint8_t least;
        uint32_t more;
        int at(int above, bool below) const { // below：今、子が下（床からの半段は2から）
            const int from = below ? 2 : 0;
            return least + (above <= from ? 0 : std::popcount(more >> from & ((1u << (above - from)) - 1)));
        }
    };
    // [quickDownDrag が 0・32][行き先が上・下][今が上・下][0：何も無い、1：素早い回転の1回目を押してある、2〜8：回転を受けない残り1〜7フレーム]
    static constexpr Row GROOVE[2][2][2][9] = {
        {{{{16, 0x1df7fde}, {16, 0x1efbfee}, {16, 0x17dff7c}, {16, 0x0fbfefc}, {16, 0x1f7fdfc}, {16, 0x1effbfc}, {16, 0x1bfefbc}, {16, 0x17fdfbc}, {16, 0x0ffbfbc}},
          {{16, 0x1f7df78}, {16, 0x1fbefb8}, {16, 0x1efbef8}, {16, 0x1df7df8}, {16, 0x1befbf8}, {16, 0x17df7f8}, {16, 0x0fbeff8}, {16, 0x1f7dff8}, {17, 0x1efbff0}}},
         {{{16, 0x1df7ff6}, {16, 0x1efbffa}, {16, 0x17dffdc}, {16, 0x0fbffbc}, {16, 0x1f7ff7c}, {16, 0x1effefc}, {16, 0x1bffbbc}, {16, 0x17ff7bc}, {17, 0x0ffefb8}},
          {{16, 0x1fddf78}, {16, 0x1feefb8}, {16, 0x1fbbef8}, {16, 0x1f77df8}, {16, 0x1eefbf8}, {16, 0x1ddf7f8}, {16, 0x1bbeff8}, {16, 0x177dff8}, {16, 0x0efbff8}}}},
        {{{{16, 0x1dfffde}, {16, 0x1efffee}, {16, 0x17fff7c}, {16, 0x0fffefc}, {16, 0x1fffdfc}, {16, 0x1fffbfc}, {16, 0x1ffefbc}, {16, 0x1ffdfbc}, {16, 0x1ffbfbc}},
          {{16, 0x1f7df78}, {16, 0x1fbefb8}, {16, 0x1efbef8}, {16, 0x1df7df8}, {16, 0x1befbf8}, {16, 0x17df7f8}, {16, 0x0fbeff8}, {16, 0x1f7dff8}, {17, 0x1efbff0}}},
         {{{16, 0x1dffff6}, {16, 0x1effffa}, {16, 0x17fffdc}, {16, 0x0ffffbc}, {16, 0x1ffff7c}, {16, 0x1fffefc}, {16, 0x1fffbbc}, {16, 0x1fff7bc}, {17, 0x1ffefb8}},
          {{16, 0x1fddf78}, {16, 0x1feefb8}, {16, 0x1fbbef8}, {16, 0x1f77df8}, {16, 0x1eefbf8}, {16, 0x1ddf7f8}, {16, 0x1bbeff8}, {16, 0x177dff8}, {16, 0x0efbff8}}}},
    };

    bool inGroove(int x, int level) const { return groove_ && x == goal_ && level >= 2 * h_[x] && level < 2 * closed_[x]; }
    int groove(int above) const { // 上から入った時（回転はまだ何も押していない。向きはどちらでも）
        const auto& rows = GROOVE[slow_][below_];
        return above < 2 ? rows[0][0].at(above, false) : std::min(rows[0][0].at(above, false), rows[1][0].at(above, true));
    }
    // その所へ着いたフレームの後（着いたフレームに横たわれば、時計はもう1フレーム数えている）。
    int arrive(int x, int level, int gain) const { return starts(x, level) ? arrived_ : need_[x][level][gain]; }
    bool starts(int x, int level) const { return lies_[x] >> level & 1; }
    // （x, level）から左右へ動く
    int slide(int x, int level, int gain) const {
        int best = far_;
        for (const int to : {x - 1, x + 1}) {
            if (to < 0 || to >= W || level / 2 < h_[to]) continue;
            const bool step = gain >= GAINS - 2 && level - 1 >= 2 * h_[to];
            if (!splits_ && (starts(to, level) || (step && starts(to, level - 1)))) best = std::min(best, 1 + arrived_);
            best = std::min(best, 2 + arrive(to, level, std::min(gain + 1, GAINS - 1)));
            if (step) best = std::min(best, 2 + arrive(to, level - 1, 0));
        }
        return best;
    }
    // （x, level）で回転を済ませた後、左右へ動くか、そのまま（落ちる）
    int after(int x, int level, int gain) const {
        int best = std::min(1 + arrive(x, level, gain), slide(x, level, gain));
        if (level - 1 >= 2 * h_[x]) best = std::min(best, 1 + arrive(x, level - 1, gain));
        return best;
    }
    bool sweep() {
        bool changed = false;
        for (int level = 0; level < LEVELS; ++level)
            for (int x = 0; x < W; ++x) {
                if (level < 2 * h_[x] || starts(x, level) || inGroove(x, level)) continue;
                const int y = level / 2;
                int turned = far_; // 端数の区分に依らない所：1段上がる回転
                if (y <= top_[x] && y + 1 < ROW_14) turned = std::min(turned, after(x, level + 2, GAINS - 1));
                if (y < closed_[x] && y + 1 < ROW_14) turned = std::min(turned, after(x, 2 * (y + 1), GAINS - 1));
                for (int g = GAINS - 1; g >= 0; --g) {
                    int best = std::min<int>(need_[x][level][g], turned);
                    if (g < GAINS - 1) best = std::min(best, 1 + int(need_[x][level][GAINS - 1]));
                    if (level - 1 >= 2 * h_[x]) best = std::min(best, 1 + arrive(x, level - 1, g));
                    best = std::min(best, slide(x, level, g));
                    for (const int to : {x - 1, x + 1}) { // 押し出される回転
                        const int other = 2 * x - to;
                        if (to < 0 || to >= W || y < h_[to] || !(other < 0 || other >= W || y < top_[other])) continue;
                        best = std::min(best, after(to, level, g));
                    }
                    if (best < need_[x][level][g]) need_[x][level][g] = uint8_t(best), changed = true;
                }
            }
        return changed;
    }
};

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
        if (!(guess > 0 && guess < latest && search(field, from, target, timing, guess, true, way, known)) && !search(field, from, target, timing, latest, true, way, known)) way = {};
        if (search(field, from, target, timing, way.end ? way.end - 1 : latest, false, sooner, known)) {
            way = std::move(sooner);
            tidy(field, from, target, timing, way);
        }
        return way.end > 0;
    }

    // 着地が limit フレーム以内に終わる一番早い道。down：全フレームで下を押す道だけ。
    bool search(const GameField& field, const PairControl& from, Placement target, const Timing& timing, int limit, bool down, FoundWay& way, const bool* known = nullptr) {
#ifdef JURAIC_WAYS_GEN
        for (int x = 0; x < W; ++x) search_.known[x] = !known || known[x];
        search_.tops = tops;
#endif
        search_.everyWay = true, search_.downAlways = down, search_.bound = nullptr;
        if (limit <= 0 || search_.estimate(field, from, target, timing, 100) > limit) return false;
        bound_.set(field, target, timing, limit, known);
        search_.bound = &bound_, search_.maxStates = std::max(0, maxStates - states);
        const bool found = search_.find(field, from, target, timing, 100, limit, way.buttons, way.soft, way.end);
        states += search_.states, gaveUp = gaveUp || search_.gaveUp;
        way.lock = int(way.buttons.size());
        return found;
    }

private:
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
