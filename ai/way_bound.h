#pragma once
#include "fastest.h"
#include <algorithm>
#include <bit>
#include <utility>

namespace juraic::ai {
// 今の姿から着地の終わりまでに、少なくとも要るフレーム。
//
// 軸の列・高さ（半段）・落下の端数だけの粗い盤で、行き先から逆に数える。1フレームにできる事を、できない組み合わせも含めて許す：
//   半段下がる／左右へ動く（2フレーム。その間は自然の落下だけ）／壁や高い列の反対へ押し出される回転／床から1段上がる回転／
//   両側がふさがった所で1段上がる素早い回転。
// （1段下がる素早い回転は、行き先の列でだけ役に立つ：ほかの列では、出るのに、回した段より上へ戻らなければならない）
// 両側がふさがった所では、組は縦のままで、素早い回転をしても下の駒の高さは上がらない：軸は、下の駒の1つ上までしか上がれない。そこでもまだ両側が
// ふさがっていれば、もう出られない（stuck）。
// 行き先の列で両側がふさがった所（溝）は、溝の中を全部探した答えの表（GROOVE）を引く。
class WayBound final : public ai::FastestSearch::Bound {
public:
    // A slide can lock up to two frames before the down button takes effect.
    static constexpr int STILL = 2;
    // Values above limit need only exceed it. Unknown columns can have any height.
    void set(const GameField& field, Placement target, const Timing& timing, int limit,
             const bool* known = nullptr, bool tops = false) {
        field.heights(h_);
        for (int x = 0; x < W; ++x) {
            ceiling_[x] = ((tops || field.row14[x]) && h_[x] < ROW_14 - 1) || (known && !known[x]);
            top_[x] = h_[x];
            if (known && !known[x]) h_[x] = 0, top_[x] = WALL;
        }
        // A pair can slide under the ceiling with a turn pending and drop in another column.
        for (int x = 1; x < W; ++x)
            if (h_[x - 1] < ROW_14 && h_[x] < ROW_14) ceiling_[x] |= ceiling_[x - 1];
        for (int x = W - 2; x >= 0; --x)
            if (h_[x + 1] < ROW_14 && h_[x] < ROW_14) ceiling_[x] |= ceiling_[x + 1];
        lockGain_ = timing.lockGain, maxLandings_ = timing.maxLandings;
        fall_ = timing.fallPerFrame, land_ = timing.landFrames, slow_ = timing.quickDownDrag != 0;
        goal_ = target.x, dir_ = target.dir, far_ = limit + 1;
        const int child = target.childX();
        const bool side = target.dir == LEFT || target.dir == RIGHT;
        splits_ = side && h_[goal_] != h_[child];
        if (splits_) far_ += STILL; // Keep unreachable states above the limit after a slide.
        below_ = target.dir == DOWN;
        const int rest = side ? std::max(h_[goal_], h_[child]) : h_[goal_];
        // （上に駒のある列は、組が通れる一番高い段まで、壁と同じ）
        const auto top = [&](int x) { return x < 0 || x >= W ? WALL : top_[x]; };
        const auto low = [&](int x) { return x < 0 || x >= W ? WALL : h_[x]; };
        for (int x = 0; x < W; ++x) closed_[x] = std::min(top(x - 1), top(x + 1)), shut_[x] = std::min(low(x - 1), low(x + 1));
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
        // Revisit only levels and columns that depend on a changed value.
        unsigned open[LEVELS], lifts[LEVELS]; // 見直す列、上がる回転のできる列（旗）
        for (int level = 0; level < LEVELS; ++level) {
            const int y = level / 2;
            open[level] = (1u << W) - 1, lifts[level] = 0;
            for (int x = 0; x < W; ++x) lifts[level] |= unsigned(y + 1 < ROW_14 && y + 1 >= shut_[x] && (y <= top_[x] || y < closed_[x])) << x;
        }
        bool left = goal_ >= W / 2; // （行き先の側の列から）
        for (bool again = true; again; left = !left) {
            again = false;
            for (int level = 0; level < LEVELS; ++level) {
                if (!open[level]) continue;
                const unsigned changed = sweep(level, std::exchange(open[level], 0u), left);
                if (!changed) continue;
                again = true;
                const unsigned beside = changed | changed << 1 | changed >> 1, all = (1u << W) - 1;
                open[level] |= (beside | beside << 1 | beside >> 1) & all;
                if (level + 1 < LEVELS) open[level + 1] |= (beside | beside << 1 | beside >> 1) & all;
                // A ceiling drop can also skip a row before the next half step.
                if (level >= LEVELS - 5 && level <= LEVELS - 3)
                    for (int k = std::max(LEVELS - 2, level + 2); k < LEVELS; ++k)
                        open[k] |= (beside | beside << 1 | beside >> 1) & all;
                for (int k = std::max(0, level - 2); k < level; ++k) open[k] |= beside & lifts[k];
            }
        }
        // Let a pending ceiling turn finish for free in any column, with a full fall gain.
        ceilingTime_ = far_;
        for (int x = 0; x < W; ++x)
            for (int level = LEVELS - 4; level < LEVELS; ++level)
                if (level >= 2 * h_[x])
                    ceilingTime_ = std::min(ceilingTime_, int(need_[x][level][GAINS - 1]));
        if (splits_) ceilingTime_ = std::max(land_, ceilingTime_ - STILL);
    }

    // A horizontal landing on level columns uses the upright table at the same axis.
    void levelSide(const WayBound& upright, uint8_t direction) {
        *this = upright;
        dir_ = direction;
    }

    bool usesQuickTurn(const PairControl& p) const {
        return !p.moveWait && inGroove(p.x, 2 * p.y + (p.upper ? 1 : 0));
    }

    int operator()(const PairControl& p) const override {
        // A pending ceiling drop or rebound can bypass the levels in the height table.
        if (p.motion == PairControl::CEILING && p.y == ROW_14 - 1 && !p.owned && p.rises != 7)
            return ceilingTime_;
        if (p.motion || p.rises == 7) return std::max(2, land_ - (p.owned ? int(p.ownFrames) : 0));
        if (stuck(p)) return far_;
        const int level = 2 * p.y + (p.upper ? 1 : 0);
        // （床から上がって待っている組は、次の回転で、上がる前の端数に戻る）
        int gain = p.lifted ? HALF_STEP - 1 : p.grounded ? juraic::detail::dueOn(p, fall_) : p.gain;
        int v;
        if (p.moveWait) { // （動いている間のもう1フレーム：自然の落下だけ）
            gain += fall_;
            v = arrive(p.x, level, std::min(gain, HALF_STEP - 1) / GAIN);
            if (gain >= HALF_STEP && level - 1 >= 2 * h_[p.x]) v = std::min(v, arrive(p.x, level - 1, 0));
            v += p.moveWait;
            if (splits_ && v >= far_) return v;
        } else if (inGroove(p.x, level)) {
            const int state = p.quickLock ? 1 + std::min<int>(7, p.quickLock) : p.quickWindow ? 1 : 0;
            v = GROOVE[slow_][below_][p.dir == DOWN][state].at(level - 2 * h_[p.x], p.dir == DOWN);
        } else {
            v = starts(p.x, level) ? land_ : arrive(p.x, level, std::min(gain, HALF_STEP - 1) / GAIN);
            if (splits_ && v >= far_) return v;
        }
        // （数えている時計は、素早い回転のほかの回転で止まる：向きが違えば、そのままでは終わらない）
        const bool turns = p.dir != dir_ && !(groove_ && (p.dir == UP || p.dir == DOWN));
        if (p.owned && !splits_ && !turns && lies_[p.x]) v = std::min(v, land_ - int(p.ownFrames));
        // The last allowed landing can also lock during a slide. At most one landing counts per frame.
        if (splits_ && v > land_ && p.landings + v - land_ >= maxLandings_)
            return std::max(land_, v - STILL);
        // A split can lock during a slide. The lock itself counts as the first frame of the landing.
        if (splits_ && p.grounded && v > land_ &&
            HALF_STEP - 1 + (int(p.groundFrames) + v - land_) * fall_ >= lockGain_) return land_;
        return v;
    }

private:
    static constexpr int LEVELS = 26, GAIN = 20, GAINS = 7; // 軸の高さ（半段）、落下の端数の区分
    static constexpr int WALL = ROW_14 + 2;                 // 組の通れない高さ
    int h_[W]{}, top_[W]{}, closed_[W]{}; // 列の高さ（分からない列は、一番低い時と高い時）、この段より下では両側がふさがっている高さ
    int shut_[W]{}; // 分からない列がどの高さでも、この段より下では両側がふさがっている高さ
    uint32_t lies_[W]{}; // その列で横たわって、時計が数え始められる高さ（半段の旗）
    bool ceiling_[W]{};
    int ceilingTime_ = 0;
    int lockGain_ = 0, maxLandings_ = 0;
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
    int arrive(int x, int level, int gain) const {
        if (starts(x, level)) return arrived_;
        const int v = need_[x][level][gain];
        // A turn under a floating piece can start during a slide. The next turn drops the axis a row
        // before it moves or falls, without spending another frame on the drop.
        if (level < LEVELS - 2 || !ceiling_[x] || level - 2 < 2 * h_[x]) return v;
        return std::min(v, starts(x, level - 2) ? arrived_ : int(need_[x][level - 2][GAINS - 1]));
    }
    bool starts(int x, int level) const { return lies_[x] >> level & 1; }
    // 行き先でない溝の底の方にいて、もう出られない。
    bool stuck(const PairControl& p) const {
        return p.y + (p.dir == DOWN ? 0 : 1) < shut_[p.x] && !(groove_ && p.x == goal_);
    }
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
    // 段 level の列 columns（旗）を見直す。left：右の列から。戻り値：値の変わった列。
    unsigned sweep(int level, unsigned columns, bool left) {
        unsigned changed = 0;
        for (int n = 0; n < W; ++n) {
            const int x = left ? W - 1 - n : n;
            if (!(columns >> x & 1) || level < 2 * h_[x] || starts(x, level) || inGroove(x, level)) continue;
            const int y = level / 2;
            int turned = far_; // 端数の区分に依らない所：1段上がる回転
            const bool lifts = y + 1 < ROW_14 && y + 1 >= shut_[x]; // （上がっても両側がふさがっている所からは、上がっても出られない）
            if (lifts && y >= shut_[x] && y <= top_[x]) turned = std::min(turned, after(x, level + 2, GAINS - 1));
            if (lifts && y < closed_[x]) turned = std::min(turned, after(x, 2 * (y + 1), GAINS - 1));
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
                if (best < need_[x][level][g]) need_[x][level][g] = uint8_t(best), changed |= 1u << x;
            }
        }
        return changed;
    }
};
} // namespace juraic::ai
