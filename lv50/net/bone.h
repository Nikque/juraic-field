#pragma once
// 骨格：盤にある同じ色の塊を1つ、消えたと仮定した時に起きる連鎖。引き金が出来ていない盤でも、組みかけの本線が見える
// （1〜2個足しの欄は、引き金が出来るまで小さい連鎖しか見えない）。甘めに出るので、量そのものではなく見込みとして使う。
//
// ネットの入力の追加分。Feat（net/types.h）の形は変えず、Feat の中の盤・手から計算する：
//   推論：net/lnet.h が、骨格の入力を持つ重みの時だけ、評価の直前に計算する。
// 塊の1段目は 40点と数える（消えたのは仮定なので、個数の点は付けない）。降ってくるおじゃまは入れない。
// 欄を変えたら BONE_VERSION を上げる（重みと .bone の版が違えば拒む）。数の表し方は net/types.h と同じ（64 が 1.0）。
#include "ai/detect.h"
#include "net/types.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace juraic::net::bone {

constexpr uint32_t BONE_VERSION = 1;

// 席ごと（自分・相手）。3・2・1：消えたと仮定した塊の大きさ（3個以上・2個・1個）＝引き金に近い順
#define LV50_BONE_SIDE(X)                                                                                             \
    X(p) X(w) X(m)       /* 一番大きい物：点 PTS、連鎖数 N(8)、一番太い段の個数（仮定した塊は数えない）N(12) */        \
    X(cover)             /* その塊の上に載っている駒の数（一番少ない列で）N(4) */                                    \
    X(p3) X(w3) X(p2) X(w2) X(p1) X(w1) /* 塊の大きさごとの一番大きい物：点 PTS、連鎖数 N(8) */                         \
    X(n3) X(n2) X(n1)    /* 塊の数：3個以上 N(6)、2個 N(8)、1個 N(12) */                                               \
    X(step)              /* 一番高い列と低い列の差 N(12) */
// 置き方ごと（22通り）。置いて、起きる連鎖が終わった後の盤。置けない手は全部0
#define LV50_BONE_MOVE(X)                                                                                             \
    X(p) X(w) X(m)       /* 上と同じ */                                                                                \
    X(p3) X(n3) X(n1)

#define LV50_BONE_ENUM(name) name,
namespace side { enum : int { LV50_BONE_SIDE(LV50_BONE_ENUM) N }; }
namespace move { enum : int { LV50_BONE_MOVE(LV50_BONE_ENUM) N }; }
constexpr int BONE_SIDE = side::N, BONE_MOVE = move::N;

struct Bone {
    int8_t side[2][BONE_SIDE]{};
    int8_t move[PLACEMENTS][BONE_MOVE]{};
};
static_assert(sizeof(Bone) == 2 * BONE_SIDE + PLACEMENTS * BONE_MOVE);

inline int8_t N(int v, int d) { return int8_t(std::min(127, (2 * RAW_ONE * v + d) / (2 * d))); }
inline int8_t PTS(int points) { // 9·log2(1+点/40)。10点刻みの表
    static const auto table = [] {
        std::array<int8_t, 8192> t{};
        for (size_t k = 0; k < t.size(); ++k) t[k] = int8_t(std::min(127.0, 9 * std::log2(1 + 10.0 * double(k) / 40) + 0.5));
        return t;
    }();
    const size_t k = size_t(points) / 10;
    return k < table.size() ? table[k] : int8_t(std::min(127.0, 9 * std::log2(1 + points / 40.0) + 0.5));
}

struct Best {
    int points = 0, waves = 0, most = 0;
    FieldBits group;
    // 塊の上に載っている駒の数（一番少ない列で）
    int cover(FieldBits occupied) const {
        int least = 14;
        for (int x = 0; x < W; ++x)
            if (const unsigned column = group.column(x)) least = std::min(least, std::popcount(unsigned(occupied.column(x)) >> std::bit_width(column)));
        return least;
    }
    // 点・連鎖数・太い段の順に大きい方。全部同じなら、上に載っている数が少ない方
    bool better(const Best& o, FieldBits occupied) const {
        if (points != o.points) return points > o.points;
        if (waves != o.waves) return waves > o.waves;
        if (most != o.most) return most > o.most;
        return o.points && cover(occupied) < o.cover(occupied);
    }
};
struct Look {
    Best size[3]; // 塊の大きさ 1・2・3以上
    int count[3]{};
    FieldBits occupied;
    const Best& top() const { return *std::max_element(size, size + 3, [this](const Best& a, const Best& b) { return b.better(a, occupied); }); }
};

inline const Rules& rules() {
    static const Rules r = realGameRules();
    return r;
}

template <bool Garbage> inline void solve(BitField& f, Best& t) {
    Wave w;
    while (Garbage ? findWaveFor(f, w, 4) : findWave<false>(f, w)) {
        if constexpr (Garbage)
            if (rules().clearTopGarbage) addTopGarbage(f, w);
        ++t.waves, t.points += gameWaveScore(w, t.waves), t.most = std::max(t.most, w.pieces);
        if (!f.eraseDrop(w.cleared | w.garbage)) break;
    }
}

inline Look look(const BitField& f) {
    Look out;
    const FieldBits occupied = out.occupied = f.occupied();
    const bool garbage = f.garbage().any();
    for (Cell c = 1; c <= 4; ++c) {
        const FieldBits mine = f.colorMask(c) & MASK_12;
        uint64_t low = mine.low(), high = mine.high();
        while (low | high) {
            Best t;
            t.group = low ? FieldBits::fromHalves(low & (0 - low), 0) : FieldBits::fromHalves(0, high & (0 - high));
            for (;;) {
                const FieldBits more = ai::around(t.group) & mine;
                if (more == t.group) break;
                t.group = more;
            }
            low &= ~t.group.low(), high &= ~t.group.high();
            const int k = std::min(BitField::cells(t.group), 3) - 1;
            ++out.count[k];
            t.waves = 1, t.points = 40;
            BitField after = f;
            if (after.eraseDrop(t.group, occupied)) garbage ? solve<true>(after, t) : solve<false>(after, t);
            if (t.better(out.size[k], occupied)) out.size[k] = t;
        }
    }
    return out;
}

inline GameField fieldOf(const uint8_t (&board)[14 * W]) {
    GameField g;
    for (int i = 0; i < 14 * W; ++i)
        if (board[i]) detail::putCell(g, i % W, 13 - i / W, Cell(board[i]));
    return g;
}

// 1つの盤の欄（盤だけで決まる）
inline void makeSide(const uint8_t (&board)[14 * W], int8_t (&o)[BONE_SIDE]) {
    const GameField g = fieldOf(board);
    const Look l = look(g.f);
    const Best& top = l.top();
    int h[W];
    g.heights(h);
    const int cover = top.points ? top.cover(l.occupied) : 0;
    o[side::p] = PTS(top.points), o[side::w] = N(top.waves, 8), o[side::m] = N(top.most, 12), o[side::cover] = N(cover, 4);
    o[side::p3] = PTS(l.size[2].points), o[side::w3] = N(l.size[2].waves, 8), o[side::p2] = PTS(l.size[1].points), o[side::w2] = N(l.size[1].waves, 8);
    o[side::p1] = PTS(l.size[0].points), o[side::w1] = N(l.size[0].waves, 8);
    o[side::n3] = N(l.count[2], 6), o[side::n2] = N(l.count[1], 8), o[side::n1] = N(l.count[0], 12);
    o[side::step] = N(*std::max_element(h, h + W) - *std::min_element(h, h + W), 12);
}
// 置き方の欄（自分の盤と、今の組・置ける手だけで決まる）
inline void makeMoves(const Feat& f, int8_t (&out)[PLACEMENTS][BONE_MOVE]) {
    std::memset(out, 0, sizeof out);
    const GameField own = fieldOf(f.board[0]);
    const Cell axis = Cell(f.band[0][0]), child = Cell(f.band[0][1]);
    for (uint32_t left = f.legal; left; left &= left - 1) {
        const int id = std::countr_zero(left);
        if (id >= PLACEMENTS / 2 && axis == child && (f.legal >> (id - PLACEMENTS / 2) & 1)) { // ぞろ目の相方は同じ盤
            std::copy_n(out[id - PLACEMENTS / 2], BONE_MOVE, out[id]);
            continue;
        }
        GameField g = own;
        const uint8_t* at = f.cell[id];
        detail::putCell(g, at[1], at[0], axis), detail::putCell(g, at[3], at[2], child);
        Best fired;
        g.f.garbage().any() ? solve<true>(g.f, fired) : solve<false>(g.f, fired);
        const Look l = look(g.f);
        const Best& top = l.top();
        int8_t* o = out[id];
        o[move::p] = PTS(top.points), o[move::w] = N(top.waves, 8), o[move::m] = N(top.most, 12);
        o[move::p3] = PTS(l.size[2].points), o[move::n3] = N(l.count[2], 6), o[move::n1] = N(l.count[0], 12);
    }
}
inline void makeBone(const Feat& f, Bone& out) {
    for (int s = 0; s < 2; ++s) makeSide(f.board[s], out.side[s]);
    makeMoves(f, out.move);
}

} // namespace juraic::net::bone
