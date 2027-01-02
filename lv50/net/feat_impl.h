#pragma once
// net/feat.h の中身。欄の意味と数の表し方は net/types.h。
//
// 作り方
//  - 時刻・量・着弾・窒息・全消しは、View の Duel（pub）を写して進めた結果から読む。式で計算し直さない。
//      base  自分も相手も新しい手を打たずに、走っている物が全部終わるまで進めた Duel
//      x     自分の手を1つ置いて、次の自分の出現（か決着）まで進めた Duel。撃つ手は、その後も走っている物が終わるまで進める
//  - 進めなくても時刻が決まる2か所（静かな局面の消さない手、歩みの周期）だけは、盤を進めない。着地の後の時刻の規則を変えたら、
//    この2か所も直す。LV50_SAME_CHECK を定義して組むと、毎回盤も進めて比べる（違えば止まる）。
//  - 端数のおじゃまの列は見えない。どの Duel でも「3列目には最後に来る」並びを渡すので、窒息すれば、それは端数の列によらない窒息。
//  - 撃てる最大（r1・r2）と1個足し・2個足しは時刻を持たないので、連鎖だけを解く（ai/detect.h の runTrialChain）。
//
// 細かい約束
//  - 席の盤・端数の点・全消しの権利・撃てる最大は「いま決まっている連鎖が終わった後」の物。その後に降るおじゃまは盤に入れない。
//  - 降るまでに固定できる組の数（landPairs・oppPairs）は、おじゃまが降る前に置ける手の数。攻めが確定したフレーム以後の、最初の
//    「連鎖が終わる判定」で降るので、判定がそれより前に済む組の数 + 1。いまの着地・連鎖の終わりで降る時は0。
//  - sent・offset・left は、走っている連鎖が全部終わった後の差し引き。sent + offset ＝ made。
#include "ai/detect.h"
#include "net/crew.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <mutex>
#include <vector>
#ifdef LV50_SAME_CHECK
#include <cstdio>
#include <cstdlib>
#endif

namespace juraic::net {

namespace feat {

#ifdef LV50_SAME_CHECK
// 照らし合わせ用：近道の答えを、盤を進めた答えと全部比べる（違えば止める）。数えるだけで、入力は変えない。
struct SameCount {
    long long feats = 0, calmFeats = 0, moves = 0, firing = 0, quick = 0, paces = 0, ways = 0, donors = 0, runs = 0;
};
inline thread_local SameCount sameCount;
#endif

// ---- 数の表し方 -------------------------------------------------------------------------------------------------

inline int8_t clip(double v) {
    if (v >= 127) return 127;
    if (v <= -127) return -127;
    return int8_t(v >= 0 ? int(v + 0.5) : -int(0.5 - v));
}
constexpr int8_t FLAG(bool on) { return on ? RAW_ONE : 0; }
inline int8_t N(double v, double d) { return clip(RAW_ONE * v / d); }
inline int8_t T1(int64_t f) { return clip(6.4 * double(f)); }
inline int8_t T2(int64_t f) { return clip(RAW_ONE * double(f) / 60); }
inline int8_t T3(int64_t f) { return clip(RAW_ONE * double(f) / 600); }
inline int8_t PAIRS(int n) { return N(n, 8); }
inline int8_t slowPoints(int p) { return clip(9 * std::log2(1 + p / 40.0)); }
inline int8_t slowGarbage(int n) { return clip(11 * std::log2(1.0 + n)); }
struct Logs {
    std::array<int8_t, 4096> points{}; // 10点刻み
    std::array<int8_t, 1024> garbage{};
    Logs() {
        for (int k = 0; k < int(points.size()); ++k) points[size_t(k)] = slowPoints(10 * k);
        for (int k = 0; k < int(garbage.size()); ++k) garbage[size_t(k)] = slowGarbage(k);
    }
};
inline const Logs logs;
inline int8_t PTS(int p) { return p <= 0 ? 0 : p % 10 == 0 && p < 40960 ? logs.points[size_t(p / 10)] : slowPoints(p); }
inline int8_t GAR(int n) { return n <= 0 ? 0 : n < 1024 ? logs.garbage[size_t(n)] : slowGarbage(n); }
inline int8_t SIGNED_GAR(int n) { return n < 0 ? int8_t(-GAR(-n)) : GAR(n); }
inline int8_t RATE(int rate) { return clip(16 * std::log2(70.0 / rate)); }

// ---- 色の付け替え -----------------------------------------------------------------------------------------------

struct Colours {
    uint8_t to[8]{}; // 元の色 → 1〜4（空0、おじゃま6）
    Cell from[5]{};  // 1〜4 → 元の色（無ければ0）
};
// 盤で、その色の駒が出る最初の所（下の段から、左の列から数えた番号。無ければ大きい数）。
inline int firstCell(const GameField& g, Cell code) {
    uint16_t column[W];
    g.f.colorMask(code).columns(column);
    int first = 1 << 10;
    for (int x = 0; x < W; ++x) {
        const unsigned bits = column[x] | unsigned(g.row14[size_t(x)] == code) << ROW_14;
        if (bits) first = std::min(first, std::countr_zero(bits) * W + x);
    }
    return first;
}
struct ColourRank {
    int8_t count[8]{};
    uint8_t first[8]{};
};
struct BoardRank {
    GameField field;
    ColourRank rank;
    bool valid = false;
};
inline ColourRank rankOf(const GameField& g);

inline Colours coloursOf(const View& v, const GameField& own, const GameField& op,
                         const Pair (&band)[BAND], const Pair (&opPairs)[3]) {
    Colours c;
    int n = 0;
    const auto add = [&](Cell code) {
        if (code < 1 || code > MAX_COLORS || c.to[code]) return;
        ++n;
        c.to[code] = uint8_t(std::min(n, 4));
        if (n <= 4) c.from[n] = code;
    };
    for (const Pair& p : band) add(p.axis), add(p.child);
    const Rules& rules = *v.pub.rules;
    if (n < rules.colorsInPlay()) {
        // 自分の盤に多い順 → 相手の盤に多い順 → 自分の盤で先に出る順 → 相手の盤で先に出る順 → 相手の組（手・次・次の次）に先に出る順。
        // ここまで同じ色は、入力のどこにも出ない色どうしなので、どちらを先にしても入力は同じになる。
        const auto firstPair = [&](Cell code) {
            for (int k = 0; k < 3; ++k) {
                if (opPairs[k].axis == code) return 2 * k;
                if (opPairs[k].child == code) return 2 * k + 1;
            }
            return 6;
        };
        std::array<int, 5> rank[8]{};
        const ColourRank a = rankOf(own), b = rankOf(op);
        for (Cell code = 1; code <= MAX_COLORS; ++code)
            rank[code] = {-a.count[code], -b.count[code], a.first[code], b.first[code], firstPair(code)};
        for (;;) {
            Cell best = 0;
            for (int k = 0; k < rules.colorsInPlay(); ++k) {
                const Cell code = rules.palette[size_t(k)];
                if (!c.to[code] && (!best || rank[code] < rank[best] || (rank[code] == rank[best] && code < best))) best = code;
            }
            if (!best) break;
            add(best);
        }
    }
    c.to[GARBAGE] = GARBAGE;
    return c;
}

// 段 y（13 は14段目）、列 x の中身。壁と床は空と同じ 0。
inline Cell cellAt(const GameField& g, int x, int y) {
    if (x < 0 || x >= W || y < 0) return EMPTY;
    return y >= ROW_14 ? g.row14[size_t(x)] : g.f.get(x, y);
}
inline void writeBoard(const GameField& g, const Colours& c, uint8_t (&out)[14 * W]) {
    uint16_t plane[3][W];
    for (int i = 0; i < 3; ++i) g.f.plane[size_t(i)].columns(plane[i]);
    for (int x = 0; x < W; ++x) {
        out[x] = c.to[g.row14[size_t(x)]];
        for (int y = 0; y < H; ++y)
            out[(13 - y) * W + x] = c.to[(plane[0][x] >> y & 1) | (plane[1][x] >> y & 1) << 1 | (plane[2][x] >> y & 1) << 2];
    }
}

// ---- 連鎖だけを解く：1個足し・2個足し、見えている組で撃てる最大 -------------------------------------------------

// 消える塊の無い、落ち着いた盤の下ごしらえ。
struct Surface {
    FieldBits occupied, linked, three; // 同じ色とつながる駒、3つの塊の駒
    FieldBits top1, top2;              // 列ごとの、次に駒が入るマスと、その上（12段目まで）
    int h[W];
    explicit Surface(const BitField& f) : occupied(f.occupied()) {
        const ai::Groups g = ai::groupsOf(f.links());
        linked = g.linked, three = g.three;
        top1 = ai::lowestFree(occupied), top2 = top1.up() & MASK_12;
        f.heights(h);
    }
};
// 色1つについて、置くと消える列（ビット x）。
struct Touch {
    unsigned one = 0;   // 1つ置くと消える
    unsigned two = 0;   // 2つ積むと消える（one を除く）
    unsigned upper = 0; // 違う色の駒の上に1つ置くと消える
    unsigned any = 0;   // 1つ置くと、同じ色に触れる
};
inline Touch touchOf(const Surface& s, FieldBits of) { // of：その色の駒（12段目まで）
    Touch t;
    if (of.empty()) return t;
    const FieldBits two = of & s.linked, all = of & s.three;
    const FieldBits l = of.right(), r = of.left(), b = of.up();
    const FieldBits side = l | r, both = l & r, any = side | b, pair = both | (side & b);
    const FieldBits side2 = two.right() | two.left(), any2 = side2 | two.up(), side3 = all.right() | all.left(), any3 = side3 | all.up();
    const FieldBits one = (any3 | (pair & any2) | (both & b)) & s.top1;
    const FieldBits twice = ((any2 | pair | (side2 & s.top2).down() | (both & s.top2).down() | (any & (side & s.top2).down())) & s.top2.down()).without(one);
    t.one = one.columnsUsed(), t.two = twice.columnsUsed();
    t.upper = ((side3 | (both & side2)) & s.top2).columnsUsed();
    t.any = (any & s.top1).columnsUsed();
    return t;
}

struct Added {
    int chains = 0, points = 0;
};
struct AddTable {
    Added at[2][W][5]; // [足す数−1][列][色 1〜4]
};
struct Peak {
    int chains[2]{}, points[2]{}; // [足す数−1] の最大
};
// 列 x の上に色 c を n 個（n＝1・2）足した時の連鎖。13段目までに収まらない列と、消えない所は0。
// 足した駒が入る塊が最初の波。元の盤から消えるマスが同じなら、その後の連鎖も同じなので使い回す。
template<bool Keep>
inline Peak addPieces(const BitField& f, const Colours& colours, const Rules& rules, const Timing& timing, AddTable* keep = nullptr) {
    Peak peak;
    const Surface s(f);
    const FieldBits garbage = f.garbage();
    const bool hasGarbage = garbage.any();
    struct Rest {
        FieldBits gone;
        int chains, points;
    };
    Rest rest[W * 8];
    int rests = 0;
    for (int c = 1; c <= 4; ++c) {
        if (!colours.from[c]) continue;
        const FieldBits of = f.colorMask(colours.from[c]) & MASK_12;
        const Touch t = touchOf(s, of);
        const int firstRest = rests;
        for (int n = 1; n <= 2; ++n) {
            for (unsigned columns = n == 1 ? t.one : t.one | t.two; columns; columns &= columns - 1) {
                const int x = std::countr_zero(columns);
                if (s.h[x] + n > H) continue;
                const FieldBits added = FieldBits::columnCells(x, uint16_t(((1u << n) - 1) << s.h[x])) & MASK_12, within = of | added;
                FieldBits group = added;
                for (int step = 0; step < 3; ++step) group = ai::around(group) & within;
                Wave w;
                w.cleared = group, w.pieces = BitField::cells(group), w.colors = w.groups = 1, w.groupBonus = groupBonus(w.pieces);
                FieldBits erased = group;
                if (hasGarbage) {
                    erased |= garbage & (group.up() | group.down() | group.left() | group.right()) & MASK_12;
                    if (rules.clearTopGarbage) erased |= (group.up() & garbage).without(MASK_12);
                }
                const bool spare = s.h[x] + n > CLEAR_H; // 2つ目が13段目：つながらずに残り、後から落ちる
                const FieldBits gone = erased & s.occupied;
                Added a;
                int known = -1;
                if (!spare)
                    for (int k = firstRest; k < rests; ++k)
                        if (rest[k].gone == gone) { known = k; break; }
                if (known >= 0) {
                    a = {rest[known].chains, rest[known].points};
                } else {
                    BitField g = f;
                    if (spare) g.set(x, s.h[x] + n - 1, colours.from[c]);
                    ai::Trial trial;
                    trial.chains = 1;
                    if (spare ? g.eraseDrop(erased) : g.eraseDrop(erased, s.occupied)) ai::runTrialChain(g, rules, timing, trial, false);
                    a = {trial.chains, trial.points};
                    if (!spare) rest[rests++] = {gone, a.chains, a.points};
                }
                a.points += gameWaveScore(w, 1);
                peak.chains[n - 1] = std::max(peak.chains[n - 1], a.chains);
                peak.points[n - 1] = std::max(peak.points[n - 1], a.points);
                if constexpr (Keep) keep->at[n - 1][x][c] = a;
            }
        }
    }
    return peak;
}

// 置ける置き方（game/field.h）。12段以上の列が無ければ、全部置ける。
inline unsigned legalOf(const GameField& g, const int (&h)[W]) {
    for (int x = 0; x < W; ++x)
        if (h[x] > 11) return legalPlacements(g, h);
    return (1u << PLACEMENTS) - 1;
}

// 高さ h の盤に組を置くと消える置き方。a・c：軸・子の色の Touch。同じ色の組（same）は 0〜10 だけを答え（11〜21 は同じ盤）、横は多めに答える事がある。
inline unsigned firingOf(const int (&h)[W], const Touch& a, const Touch& c, bool same) {
    if (same) {
        unsigned level = 0;
        for (int x = 0; x + 1 < W; ++x) level |= unsigned(h[x] == h[x + 1]) << x;
        const unsigned right = a.one | a.one >> 1 | (level & (a.any | a.any >> 1)) | (a.any & a.any >> 1);
        return a.one | a.two | (right & 31) << 6;
    }
    const unsigned up = a.one | c.upper, right = (a.one | c.one >> 1) & 31, down = c.one | a.upper, left = (a.one >> 1 | c.one) & 31;
    return up | right << 6 | down << 11 | left << 17;
}
inline unsigned firingOf(const BitField& f, const Surface& s, Pair p) {
    const Touch a = touchOf(s, f.colorMask(p.axis) & MASK_12);
    return firingOf(s.h, a, p.axis == p.child ? a : touchOf(s, f.colorMask(p.child) & MASK_12), p.axis == p.child);
}

// 置いて、連鎖を最後まで解いた結果。
struct Shot {
    GameField after;
    int chains = 0, points = 0; // 点は全消しの上乗せ込み
    bool right = false;         // この後の全消しの権利
};
inline void shoot(Shot& s, const Rules& rules, const Timing& timing) {
    ai::Trial t;
    if (!ai::runTrialChain(s.after.f, rules, timing, t, false)) return;
    s.chains = t.chains, s.points = t.points + (s.right ? rules.allClearBonus : 0);
    s.right = s.after.f.empty();
}
using Shots = std::array<Shot, PLACEMENTS>;
// 置いた後の盤の下ごしらえ（次の組の色によらない分）。使う時に作り、次の組だけが違う時に使い回す。
struct Later {
    bool ready = false;
    uint8_t touched = 0; // touch に入っている色（ビット）
    unsigned legal = 0;
    int h[W]{};
    Touch touch[MAX_COLORS + 1];
};
struct ShotSet {
    uint64_t key[7]{}; // 盤・全消しの権利・組（0：空き）
    Shots shots;
    std::array<Later, PLACEMENTS> later;
    int fired[PLACEMENTS], count = -1; // 撃つ手のうち、置いた後の盤が違う物（−1：まだ数えていない）
};
inline void shotsOf(const GameField& g, bool right, Pair pair, unsigned legal, const Rules& rules, const Timing& timing, Shots& out) {
    const Surface s(g.f);
    const unsigned firing = firingOf(g.f, s, pair);
    const bool same = pair.axis == pair.child;
    for (unsigned left = legal; left; left &= left - 1) {
        const int id = std::countr_zero(left), twin = same && id > 10 ? id - 11 : id;
        Shot& o = out[size_t(id)];
        if (twin != id && (legal >> twin & 1)) {
            o = out[size_t(twin)];
            continue;
        }
        const Placement p = placement(id);
        o.after = g, o.chains = o.points = 0, o.right = right;
        placeAtHeights(o.after, p, pair, s.h[p.x], s.h[p.childX()]);
        if (firing >> twin & 1) shoot(o, rules, timing);
    }
}

// 見えている組で撃てる最大の点。[0] 1組、[1] 2組まで（1組で撃つ方が大きければそちら）。short2：2連鎖以下だけ。
struct Reach {
    int points[2]{}, short2[2]{};
    void add(int k, int chains, int p) {
        points[k] = std::max(points[k], p);
        if (chains <= 2) short2[k] = std::max(short2[k], p);
    }
};
inline Reach reachOf(ShotSet& set, unsigned legal, bool same, Pair second, const Rules& rules, const Timing& timing) {
    Reach r;
    const Shots& shots = set.shots;
    const bool seen = second.axis != EMPTY && second.child != EMPTY;
    unsigned fresh = 0; // 撃つ手のうち、同じ盤になる物の2つ目からを除いた物
    if (set.count < 0) {
        set.count = 0;
        for (unsigned left = legal; left; left &= left - 1) {
            const int id = std::countr_zero(left);
            const Shot& a = shots[size_t(id)];
            if (!a.chains || (same && id > 10 && (legal >> (id - 11) & 1))) continue;
            bool known = false;
            for (int k = 0; k < set.count && !known; ++k) known = shots[size_t(set.fired[k])].right == a.right && shots[size_t(set.fired[k])].after == a.after;
            if (!known) set.fired[set.count++] = id;
        }
    }
    for (int k = 0; k < set.count; ++k) fresh |= 1u << set.fired[k];
    for (unsigned left = legal; left; left &= left - 1) {
        const int id = std::countr_zero(left);
        const Shot& a = shots[size_t(id)];
        if (a.chains) r.add(0, a.chains, a.points);
        // 同じ盤になる置き方は1回だけ（撃たない手では、同じ色の組の入れ替えだけ）
        if (!seen || (same && id > 10 && (legal >> (id - 11) & 1)) || (a.chains && !(fresh >> id & 1))) continue;
        Later& l = set.later[size_t(id)];
        const unsigned need = (1u << second.axis | 1u << second.child) & ~unsigned(l.touched);
        if (!l.ready || need) {
            const Surface s(a.after.f);
            if (!l.ready) l.ready = true, std::copy(std::begin(s.h), std::end(s.h), l.h), l.legal = legalOf(a.after, s.h);
            for (unsigned c = need; c; c &= c - 1) l.touch[std::countr_zero(c)] = touchOf(s, a.after.f.colorMask(Cell(std::countr_zero(c))) & MASK_12);
            l.touched |= uint8_t(need);
        }
        for (unsigned firing = firingOf(l.h, l.touch[second.axis], l.touch[second.child], second.axis == second.child) & l.legal; firing; firing &= firing - 1) {
            const Placement p = placement(std::countr_zero(firing));
            Shot b;
            b.after = a.after, b.right = a.right;
            placeAtHeights(b.after, p, second, l.h[p.x], l.h[p.childX()]);
            shoot(b, rules, timing);
            if (b.chains) r.add(1, b.chains, b.points);
        }
    }
    r.points[1] = std::max(r.points[1], r.points[0]), r.short2[1] = std::max(r.short2[1], r.short2[0]);
    return r;
}
// いまのレートで、その点が作るおじゃま（端数の点を足す）。
inline int garbageOf(Scoring s, int points, int rate) { return points > 0 ? convert(s, points, rate) : 0; }

// ---- Duel を進める ----------------------------------------------------------------------------------------------

constexpr int64_t FOREVER = int64_t(1) << 30;
constexpr std::array<uint8_t, W> THIRD_LAST{0, 5, 1, 4, 3, 2}, THIRD_FIRST{2, 0, 5, 1, 4, 3};

// 次に何かが起きるフレーム（−1：もう無い）。Duel::run が飛ぶ先と同じ。
inline int64_t nextEvent(const ai::Duel& d) {
    int64_t next = -1;
    const auto take = [&](int64_t f) {
        if (next < 0 || f < next) next = f;
    };
    for (const ai::DuelPlayer& p : d.player) {
        if (p.phase != ai::DuelPhase::Control && p.phase != ai::DuelPhase::Dead) take(std::max(p.at, d.frame));
        if (const int64_t k = ledgerNext(p.incoming, d.frame); k >= 0) take(k);
    }
    return next;
}
// まだ走っている物（連鎖・着地・飛んでいる攻め・相殺待ち・先の確定）があるか。
inline bool running(const ai::Duel& d) {
    for (const ai::DuelPlayer& p : d.player)
        if (p.phase == ai::DuelPhase::Check || p.incoming.flyCount || p.incoming.airCount || p.incoming.ownCount || p.incoming.confirmAt >= 0) return true;
    return false;
}

// 席への攻めが最初に確定したフレーム：確定した分が相殺で無くなれば数え直し、最初に降った所で止める。
struct Landing {
    int64_t since = -1;
    bool fell = false;
    void start(const Incoming& in, int64_t now) { since = in.confirmed > 0 ? now : -1; }
    void see(const ai::DuelPlayer& p, int fallenBefore, int64_t frame) {
        if (fell) return;
        fell = p.fallen > fallenBefore;
        if (!fell && p.incoming.confirmed <= 0) since = -1;
        else if (since < 0) since = frame;
    }
};
// 席へ向かっている合計と、もう降った分。
inline int weight(const ai::DuelPlayer& p) { return p.incoming.total() + p.fallen; }

inline void putPair(ai::Duel& d, int seat, int id, Pair pair, const Way& way) {
    ai::DuelPlayer& p = d.player[seat];
    const int64_t S = p.spawnFrame;
    d.place(seat, placement(id), pair, S + way.lock, way.soft);
    p.at = S + way.check;
}
// 席の次の出現（か決着）まで。
inline void runToSpawn(ai::Duel& d, int seat) {
    while (d.state == RoundState::Playing && !(d.run(d.frame + FOREVER) >> seat & 1)) {}
}

// 欄 side::fatal を判じる時に使う、席に次に降る端数の列の順（空：見えない）。
inline const std::optional<std::array<uint8_t, W>>& fatalOrderOf(const View& v, int seat) {
    static constexpr std::optional<std::array<uint8_t, W>> none;
    return !v.knownOrder || !v.fatalOrder ? none : seat == v.seat ? v.order : v.opOrder;
}
// 片方の席だけの Duel（もう片方は組を持ったまま止まっている）。
inline ai::Duel aloneOf(const View& v, int seat, const GameField& g, int64_t S, int64_t frame) {
    ai::Duel d;
    d.rules = v.pub.rules, d.timing = v.pub.timing, d.frame = frame;
    d.player[0].phase = d.player[1].phase = ai::DuelPhase::Control;
    d.player[seat].field = g, d.player[seat].spawnFrame = S;
    d.nextGarbageOrder[size_t(seat)] = fatalOrderOf(v, seat).value_or(THIRD_LAST);
    return d;
}

// 席の、最速で置き続けた時の歩み。
struct Pace {
    int64_t ends = -1;  // いまの着地・連鎖の終わり（無ければ −1）
    int64_t first = 0;  // 次に置く組の「連鎖が終わる判定」の、一番早いフレーム
    int period = 1;     // 1組の周期
    int most = 0;       // 置ける手が無ければ 0、どこに置いても自分で窒息するなら 1
    // 攻めが land に確定する時、それが降る前に固定できる組の数。
    int before(int64_t land) const {
        if (!most || ends >= land) return 0;
        int n = 1;
        for (int64_t at = first; at < land && n < most; at += period) ++n;
        return n;
    }
};
// 盤 g で置ける手の道。
struct Ways {
    std::array<Way, PLACEMENTS> way{};
    unsigned legal = 0, safe = 0; // safe：置いて自分で窒息しない手（消えない組で見る）
    int quickest = -1;            // 判定が一番早い手（safe の中から。無ければ legal の中から）
};
inline Ways waysOf(const GameField& g, const Setup& setup) {
    Ways w;
    int h[W];
    g.heights(h);
    WaysHere here(setup);
    here.look(g);
    for (unsigned left = legalOf(g, h); left; left &= left - 1) {
        const int id = std::countr_zero(left);
        const Placement p = placement(id);
        GameField t = g;
        const Way way = here.of(id, placeAtHeights(t, p, Pair{GARBAGE, GARBAGE}, h[p.x], h[p.childX()]));
        if (way.check <= 0) continue;
        w.way[size_t(id)] = way, w.legal |= 1u << id, w.safe |= unsigned(!t.dead()) << id;
    }
    for (unsigned left = w.safe ? w.safe : w.legal; left; left &= left - 1) {
        const int id = std::countr_zero(left);
        if (w.quickest < 0 || w.way[size_t(id)].check < w.way[size_t(w.quickest)].check) w.quickest = id;
    }
    return w;
}
// S に組が出る（出た）席の歩み。now より前にはもう固定できない（まだ空中の組）。v.held がある時は、木がその組を置く時刻（env::airWay）と同じに数える。
inline Pace paceOf(const View& v, int seat, const GameField& g, const Ways& w, int64_t S, int64_t now) {
    Pace p;
    if (w.quickest < 0) return p;
    p.most = w.safe ? 16 : 1;
    // 落ち着いた盤におじゃま2個を置いても何も消えず、降る物も無いので、確かめのフレームで着地が終わり、次の組はその nextFrames 後。
    const int check = w.way[size_t(w.quickest)].check;
    p.period = std::max(1, check + v.pub.timing->nextFrames);
    p.first = S + check;
#ifdef LV50_SAME_CHECK
    {
        ai::Duel d = aloneOf(v, seat, g, S, S + 1);
        putPair(d, seat, w.quickest, Pair{GARBAGE, GARBAGE}, w.way[size_t(w.quickest)]);
        runToSpawn(d, seat);
        ++sameCount.paces;
        if (p.period != std::max(1, int(d.frame - 1 - S)) || p.first != d.player[seat].settleFrame) {
            std::fprintf(stderr, "歩みの近道が違う：%d %lld / %d %lld\n", p.period, (long long)p.first, int(d.frame - 1 - S), (long long)d.player[seat].settleFrame);
            std::abort();
        }
    }
#endif
    if (v.held >= 0) {
        if (S >= now) return p; // （まだ動かせていない組は、表のとおり）
        p.first = -1;
        for (unsigned left = w.safe ? w.safe : w.legal; left; left &= left - 1) {
            const int64_t at = S + env::airWay(v.held, seat, w.way[size_t(std::countr_zero(left))], S, now).check;
            if (p.first < 0 || at < p.first) p.first = at;
        }
        return p;
    }
    if (S + w.way[size_t(w.quickest)].lock <= now) {
        p.first = -1;
        for (unsigned left = w.safe ? w.safe : w.legal; left; left &= left - 1) {
            const Way& way = w.way[size_t(std::countr_zero(left))];
            const int64_t at = S + way.check + std::max<int64_t>(0, now + 1 - (S + way.lock));
            if (p.first < 0 || at < p.first) p.first = at;
        }
    }
    return p;
}

// いま確定している分だけで、どこに置いても必ず窒息するか。
inline bool alwaysDies(const View& v, int seat, const GameField& g, const Scoring& s, int confirmed, Pair pair, const Ways& w, int64_t S, int64_t now) {
    int h[W];
    g.heights(h);
    const int drop = std::min(confirmed, v.pub.rules->maxGarbagePerDrop);
    const int rows = drop / W + (drop % W && fatalOrderOf(v, seat)); // 3列目に降り得る段数（列が見えない端数は、3列目には降らない）
    if (confirmed <= 0 || h[DEATH_X] + 2 + rows <= DEATH_Y || !w.legal || pair.axis == EMPTY || pair.child == EMPTY) return false; // （速く外す）
    ai::Duel d = aloneOf(v, seat, g, S, std::max(S, now) + 1);
    d.player[seat].scoring = s, d.player[seat].incoming.confirmed = confirmed;
    for (unsigned left = w.legal; left; left &= left - 1) {
        const int id = std::countr_zero(left);
        Way way = w.way[size_t(id)];
        if (v.held >= 0) way = env::airWay(v.held, seat, way, S, now);
        else if (const int64_t late = now + 1 - (S + way.lock); late > 0) way.lock = int16_t(way.lock + late), way.check = int16_t(way.check + late);
        ai::Duel x = d;
        putPair(x, seat, id, pair, way);
        runToSpawn(x, seat);
        if (x.state == RoundState::Playing) return false;
    }
    return true;
}

inline void neighbour(int8_t* flags, Cell piece, Cell beside) {
    if (beside != EMPTY) flags[beside == GARBAGE ? 2 : beside == piece ? 0 : 1] = RAW_ONE;
}

// ---- 盤と組だけで決まる分（片側）。木の中では同じ盤・同じ組が何度も出るので、スレッドごとに覚えて使い回す ----------------
constexpr int FIXED = MOVEN - mv::p1w; // mv::p1w から終わりまでの欄は、盤と組だけで決まる
struct BoardSide {
    uint8_t from[5]{};
    int8_t add[2][W][5][2]{};
    int8_t height[W]{}, junkTop[W]{}, h3 = 0, hmax = 0;
    int16_t junk = 0, coloured = 0;
};
struct Part : BoardSide {
    // 鍵：盤（色の面3枚と14段目）、組2つ、全消しの権利、使う色の組
    uint64_t key[7]{};
    bool moves = false; // 置き方ごとの分（自席だけが使う）が入っている
    Ways ways;
    Reach reach;
    uint8_t chains[PLACEMENTS]{}, cell[PLACEMENTS][4]{};
    int8_t split[PLACEMENTS]{}, fixed[PLACEMENTS][FIXED]{};
};
static_assert(mv::chGroup == MOVEN - 1);

inline void partSide(BoardSide& p, const GameField& g, const Colours& colours, const Rules& rules,
    const Timing& timing) {
    AddTable table{};
    addPieces<true>(g.f, colours, rules, timing, &table);
    int h[W], junk = 0, coloured = 0;
    g.heights(h);
    uint16_t garbage[W];
    g.f.garbage().columns(garbage);
    for (int c = 1; c <= 4; ++c) p.from[c] = colours.from[c];
    for (int x = 0; x < W; ++x) {
        for (int n = 0; n < 2; ++n)
            for (int c = 1; c <= 4; ++c) {
                const Added& a = table.at[n][x][c];
                p.add[n][x][c][0] = N(a.chains, 6), p.add[n][x][c][1] = PTS(a.points);
            }
        p.height[x] = N(h[x], 12);
        p.junkTop[x] = N(h[x] ? std::countl_one(uint16_t(garbage[x] << (16 - h[x]))) : 0, 6);
        junk += std::popcount(garbage[x]), coloured += h[x] + (g.row14[size_t(x)] != EMPTY);
    }
    p.junk = int16_t(junk), p.coloured = int16_t(coloured - junk);
    p.h3 = N(h[DEATH_X], 12), p.hmax = N(*std::max_element(h, h + W), 13);
}
inline void partMoves(Part& part, const GameField& field, Pair pair, const Shots& shots, const Colours& colours, const Rules& rules, const Timing& timing) {
    Peak peaks[PLACEMENTS];
    int height0[W];
    field.heights(height0);
    for (unsigned rest = part.ways.legal; rest; rest &= rest - 1) {
        const int id = std::countr_zero(rest);
        int8_t row[MOVEN]{}, *m = row;
        const Placement p = placement(id);
        const Shot& shot = shots[size_t(id)];
        part.chains[id] = uint8_t(shot.chains);
        const int twin = pair.axis == pair.child && id > 10 && (part.ways.legal >> (id - 11) & 1) ? id - 11 : id;
        if (twin == id) peaks[id] = addPieces<false>(shot.after.f, colours, rules, timing);
        const Peak& peak = peaks[twin];
        m[mv::p1w] = N(peak.chains[0], 6), m[mv::p1p] = PTS(peak.points[0]), m[mv::p2w] = N(peak.chains[1], 6), m[mv::p2p] = PTS(peak.points[1]);
        int h[W];
        shot.after.heights(h);
        m[mv::h3] = N(h[DEATH_X], 12), m[mv::hmax] = N(*std::max_element(h, h + W), 13);
        // 着く所と、そのまわり（置く前の盤と相方）
        GameField g = field;
        const int cx = p.childX();
        const PlaceResult r = placeAtHeights(g, p, pair, height0[p.x], height0[cx]);
        uint8_t* cell = part.cell[id];
        cell[0] = uint8_t(r.axisY), cell[1] = p.x, cell[2] = uint8_t(r.childY), cell[3] = uint8_t(cx);
        part.split[id] = N(r.split, 6), m[mv::yAxis] = N(r.axisY, 13), m[mv::yChild] = N(r.childY, 13);
        neighbour(m + mv::axL0, pair.axis, cellAt(g, p.x - 1, r.axisY));
        neighbour(m + mv::axR0, pair.axis, cellAt(g, p.x + 1, r.axisY));
        neighbour(m + mv::axD0, pair.axis, cellAt(g, p.x, r.axisY - 1));
        neighbour(m + mv::chL0, pair.child, cellAt(g, cx - 1, r.childY));
        neighbour(m + mv::chR0, pair.child, cellAt(g, cx + 1, r.childY));
        neighbour(m + mv::chD0, pair.child, cellAt(g, cx, r.childY - 1));
        const Links links = g.f.links();
        const auto group = [&](int x, int y) { return y >= CLEAR_H ? 1 : BitField::cells(BitField::group(FieldBits::cell(x, y), links)); };
        m[mv::axGroup] = N(group(p.x, r.axisY), 4), m[mv::chGroup] = N(group(cx, r.childY), 4);
        std::memcpy(part.fixed[id], row + mv::p1w, FIXED);
    }
    part.moves = true;
}

// 手と道（Ways）は、置き駒の形（どのマスが埋まっているかと、14段目の有無）だけで決まり、色にも組にも寄らない。形ごとに覚える。
struct Shape {
    uint64_t low = 0, high = 0;
    uint32_t rows = 0; // 14段目の埋まっている列（いちばん上の印は「入っている」）
    Ways ways;
};

// Duel を進めて出す物は、いまの Duel と自分の手の組だけで決まり、先の組によらない。木の中では、先の組だけが違う同じ局面が何度も出る。
struct Run {
    // 鍵：makeFeat の Duel を進める所が読む物の全部（規則・時計・道の表は PartTable::fit が見る）
    ai::Duel pub;
    uint64_t order = 0;
    int64_t S = -1, opSpawn = 0;
    int seat = -1, held = 0, loose = 0, behind = 0; // seat −1：空き
    Pair hand;
    // 答え：何もしない時の先（base）と、置き方ごとの欄のうち mv::p1w より前の物
    ai::Duel base;
    GameField opBoard;
    Landing landing[2];
    unsigned dying = 0;
    int8_t move[PLACEMENTS][mv::p1w];
    bool of(const View& v) const {
        return order == v.orderKey() && seat == v.seat && S == v.S && opSpawn == v.opSpawn && held == v.held && loose == v.loose && behind == v.behind && hand.axis == v.band[0].axis &&
               hand.child == v.band[0].child && !std::memcmp(static_cast<const void*>(&pub), &v.pub, sizeof pub); // （詰め物の違いで外れても、計算し直すだけ）
    }
};
static_assert(std::is_trivially_copyable_v<ai::Duel>);

// 何本かで1つの木を読む間、片側の分（Part）を全員で共有する覚え。木の持ち主が持つ。スレッドごとの覚えが外れた時に見て、計算したら入れる。
// 鍵は、Part の鍵と、規則・時計・道の表の組の番号と、置き方ごとの分が入っているか（組が替わっても、前の物は当たらないだけ）。
class PartShare {
public:
    struct Under { // Part の中身を決める、盤と組のほかの物
        Rules rules{};
        Timing timing{}, ways{};
        int speed = 0;
        const WayTable* ready = nullptr;
        bool operator==(const Under&) const = default;
    };
    int number(const Under& under) {
        const std::lock_guard<std::mutex> g(lock_);
        const auto at = std::find(seen_.begin(), seen_.end(), under);
        return at == seen_.end() ? (seen_.push_back(under), int(seen_.size()) - 1) : int(at - seen_.begin());
    }
    static constexpr int ITEMS = 8192;
    const uint64_t serial = ++made_; // （同じ番地に作り直した物と見分ける）
    crew::SharedStore store{ITEMS, (std::size(Part{}.key) + 1) * sizeof(uint64_t), sizeof(Part)};

private:
    static inline std::atomic<uint64_t> made_{0};
    std::mutex lock_;
    std::vector<Under> seen_;
};
static_assert(std::is_trivially_copyable_v<Part>);

struct BoardEntry {
    uint64_t key[7]{};
    BoardSide side;
};
struct PartTable {
    std::vector<BoardEntry> boards;
    std::vector<BoardRank> ranks;
    static constexpr size_t SIZE = 4096, SHAPES = 8192, SHOTS = 256, RUNS = 512; // 1本で読む時の件数（約8MB）
    static constexpr size_t FEWER = 4; // 全員で共有する覚えがある時は、これで割った件数（共有の覚えが補う）
    std::vector<Part> list;
    std::vector<Shape> shapes;
    std::vector<ShotSet> shots; // 置いた後の盤（盤と今の組ごと。次の組だけが違う時に使い回す）
    std::vector<Run> runs;
    std::vector<uint16_t> byPair; // 盤と今の組が同じ件のある所（番地＋1。0：無い）
    Rules rules{};
    Timing timing{}, ways{}; // ways：道の表を引く時計（Setup の物）
    int speed = 0;
    bool have = false;
    const WayTable* ready = nullptr;
    uint64_t shareSerial = 0; // 下の番号を聞いた PartShare（0：まだ）
    int shareNumber = 0;      // いまの規則・時計・道の表の番号
    int64_t asked = 0, found = 0;
    // 規則・時計・道の表が前と同じか（違えば捨てる）
    // crew：全員で共有する覚えがある。一度少なくした件数は、次に捨てるまでそのまま
    void fit(const Rules& r, const Timing& t, const Setup& s, bool crew) {
        const size_t part = crew ? FEWER : 1;
        if (have && list.size() * part <= SIZE && ready == acquireWays() && speed == s.rules.speedPercent && !std::memcmp(&rules, &r, sizeof r) && !std::memcmp(&timing, &t, sizeof t) &&
            !std::memcmp(&ways, &s.timing, sizeof ways))
            return;
        have = false; // （途中でメモリーが足りなくなると、大きさの違う表が混ざったまま残る：次に使う時に作り直す）
        list = std::vector<Part>(SIZE / part), shapes = std::vector<Shape>(SHAPES / part), shots = std::vector<ShotSet>(SHOTS / part), runs = std::vector<Run>(RUNS / part);
        boards.assign(512, BoardEntry{}), ranks.assign(512, BoardRank{});
        byPair = std::vector<uint16_t>(SIZE / part);
        std::memcpy(static_cast<void*>(&rules), &r, sizeof r), std::memcpy(static_cast<void*>(&timing), &t, sizeof t);
        std::memcpy(static_cast<void*>(&ways), &s.timing, sizeof ways), speed = s.rules.speedPercent;
        have = true, ready = acquireWays(), shareSerial = 0;
    }
    uint64_t numberIn(PartShare& share) {
        if (shareSerial != share.serial) shareNumber = share.number({rules, timing, ways, speed, ready}), shareSerial = share.serial;
        return uint64_t(shareNumber);
    }
};
inline thread_local PartTable partTable;

inline size_t boardIndex(const GameField& g) {
    uint64_t h = 0;
    for (const FieldBits& p : g.f.plane) h = (h ^ p.low() ^ (p.high() << 1)) * 0x9E3779B97F4A7C15ull;
    return size_t(h >> 55);
}
inline ColourRank rankOf(const GameField& g) {
    BoardRank& e = partTable.ranks[boardIndex(g)];
    if (!e.valid || !(e.field == g)) {
        e.valid = true, e.field = g;
        for (Cell code = 1; code <= MAX_COLORS; ++code) {
            int count = BitField::cells(g.f.colorMask(code));
            for (Cell top : g.row14) count += top == code;
            e.rank.count[code] = int8_t(count);
            e.rank.first[code] = uint8_t(std::min(255, firstCell(g, code)));
        }
    }
    return e.rank;
}
inline const BoardSide& boardSide(PartTable& t, const GameField& g, const uint64_t* key, const Colours& colours,
                                  const Rules& rules, const Timing& timing) {
    BoardEntry& e = t.boards[boardIndex(g)];
    const uint64_t tail = key[6] & ~((uint64_t(4095) << 10) | 3);
    if (e.key[6] != tail || std::memcmp(e.key, key, 6 * sizeof(uint64_t))) {
        std::copy_n(key, 6, e.key);
        e.key[6] = tail;
        partSide(e.side, g, colours, rules, timing);
    }
    return e.side;
}

inline const Ways& waysFor(PartTable& t, const GameField& g, const Setup& setup) {
    const FieldBits occupied = g.f.occupied();
    uint32_t rows = 64;
    for (int x = 0; x < W; ++x) rows |= uint32_t(g.row14[size_t(x)] != EMPTY) << x;
    const uint64_t low = occupied.low(), high = occupied.high();
    uint64_t h = (low ^ rows) * 0x9E3779B97F4A7C15ull;
    h = (h ^ (h >> 32) ^ high) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
    Shape& s = t.shapes[size_t(h) & (t.shapes.size() - 1)];
    if (s.rows != rows || s.low != low || s.high != high) s.ways = waysOf(g, setup), s.rows = rows, s.low = low, s.high = high;
#ifdef LV50_SAME_CHECK
    else {
        const Ways want = waysOf(g, setup);
        ++sameCount.ways;
        if (want.legal != s.ways.legal || want.safe != s.ways.safe || want.quickest != s.ways.quickest || std::memcmp(&want.way, &s.ways.way, sizeof want.way))
            std::fprintf(stderr, "道の覚えが違う\n"), std::abort();
    }
#endif
    return s.ways;
}

// v の Duel を進めた答えの場所。hit が偽なら、鍵だけを入れてある（呼んだ側が答えを入れる）。
inline Run& runOf(PartTable& t, const View& v, bool& hit) {
    uint64_t h = uint64_t(v.S) << 9 ^ uint64_t(v.opSpawn) << 6 ^ uint64_t(v.band[0].axis) << 3 ^ v.band[0].child ^ uint64_t(v.seat) << 60;
    const auto add = [&](uint64_t w) { h = (h ^ w) * 0x9E3779B97F4A7C15ull, h ^= h >> 32; };
    for (const ai::DuelPlayer& p : v.pub.player) {
        for (const FieldBits& plane : p.field.f.plane) add(plane.low()), add(plane.high());
        add(uint64_t(p.at)), add(uint64_t(uint32_t(p.incoming.total())) << 32 | uint32_t(p.scoring.score));
    }
    if (const uint64_t order = v.orderKey()) add(order);
    Run& r = t.runs[size_t(h) & (t.runs.size() - 1)];
    if (hit = r.of(v); !hit) std::memcpy(static_cast<void*>(&r.pub), &v.pub, sizeof r.pub), r.order = v.orderKey(), r.S = v.S, r.opSpawn = v.opSpawn, r.seat = -1, r.held = v.held, r.loose = v.loose, r.behind = v.behind, r.hand = v.band[0];
    return r;
}

// 盤 g・組 pair・次の組 second の分。moves：置き方ごとの分も要る（自席）。seen：組が見えている（撃てる最大を数える）。
inline const Part& partOf(const View& v, const GameField& g, bool right, Pair pair, Pair second, bool moves, bool seen, const Colours& colours, PartShare* share) {
    PartTable& t = partTable;
    const Rules& rules = *v.pub.rules;
    const Timing& timing = *v.pub.timing;
    uint64_t key[7];
    for (int i = 0; i < 3; ++i) key[2 * i] = g.f.plane[size_t(i)].low(), key[2 * i + 1] = g.f.plane[size_t(i)].high();
    uint64_t rest = 1;
    for (const Cell c : g.row14) rest = rest << 3 | c;
    unsigned set = 0;
    for (int c = 1; c <= 4; ++c) set |= 1u << colours.from[c];
    rest = rest << 12 | uint64_t(pair.axis) << 9 | uint64_t(pair.child) << 6 | uint64_t(second.axis) << 3 | second.child;
    key[6] = rest << 10 | uint64_t(set) << 2 | uint64_t(right) << 1 | uint64_t(seen);
    uint64_t prefix = 0;
    for (int i = 0; i < 6; ++i) {
        prefix = (prefix ^ key[i]) * 0x9E3779B97F4A7C15ull;
        prefix ^= prefix >> 32;
    }
    const auto finish = [prefix](uint64_t tail) {
        const uint64_t h = (prefix ^ tail) * 0x9E3779B97F4A7C15ull;
        return h ^ (h >> 32);
    };
    const uint64_t h = finish(key[6]);
    Part& p = t.list[size_t(h) & (t.list.size() - 1)];
    const bool same = !std::memcmp(p.key, key, sizeof key);
    ++t.asked, t.found += same && (p.moves || !moves);
    if (same && (p.moves || !moves)) return p;
    uint64_t wide[std::size(key) + 1];
    if (share) { // （置き方ごとの分は、要らない時も、あれば受け取る）
        std::memcpy(wide, key, sizeof key), wide[std::size(key)] = t.numberIn(*share) << 1 | 1;
        const auto read = [&](const unsigned char* from) { std::memcpy(static_cast<void*>(&p), from, sizeof p); };
        if (share->store.get(wide, read) || (!moves && (wide[std::size(key)] ^= 1, share->store.get(wide, read)))) return p;
    }
    ShotSet* shot = nullptr;
    // 置き方ごとの欄は、盤・今の組・全消しの権利で決まる（次の組は撃てる最大にだけ効く）。次の組だけ違う件があれば、そこから写す。
    constexpr uint64_t NEXT = uint64_t(63) << 10 | 1; // key[6] のうち、次の組と「見える」の印
    static thread_local Part donor;
    bool given = false;
    size_t pairAt = 0;
    if (moves && (!same || !p.moves)) {
        const uint64_t hp = finish(key[6] & ~NEXT);
        pairAt = size_t(hp) & (t.list.size() - 1);
        if (const size_t at = t.byPair[pairAt]) {
            const Part& q = t.list[at - 1];
            given = q.moves && !std::memcmp(q.key, key, 6 * sizeof(uint64_t)) && !((q.key[6] ^ key[6]) & ~NEXT);
            if (given) donor = q;
        }
        t.byPair[pairAt] = uint16_t(&p - t.list.data() + 1);
    }
    if (!same) {
        p = Part{};
        p.ways = waysFor(t, g, *v.setup); // （メモリーが足りない例外が出ることがある：鍵は、中身がそろってから入れる）
        static_cast<BoardSide&>(p) = boardSide(t, g, key, colours, rules, timing);
    }
    if (seen && !(given && same)) {
        uint64_t own[7];
        std::copy(key, key + 6, own), own[6] = (key[6] & ~(NEXT | uint64_t(1023) << 2)) | 1;
        const uint64_t ho = finish(own[6]);
        shot = &t.shots[size_t(ho) & (t.shots.size() - 1)];
        if (std::memcmp(shot->key, own, sizeof own)) {
            std::memcpy(shot->key, own, sizeof own), shot->count = -1;
            for (Later& l : shot->later) l.ready = false, l.touched = 0;
            shotsOf(g, right, pair, p.ways.legal, rules, timing, shot->shots);
        }
        if (!same) p.reach = reachOf(*shot, p.ways.legal, pair.axis == pair.child, second, rules, timing);
    }
    if (!same) std::memcpy(p.key, key, sizeof key);
    if (given) {
        std::memcpy(p.chains, donor.chains, sizeof p.chains), std::memcpy(p.cell, donor.cell, sizeof p.cell);
        std::memcpy(p.split, donor.split, sizeof p.split), std::memcpy(p.fixed, donor.fixed, sizeof p.fixed);
        p.moves = true;
#ifdef LV50_SAME_CHECK
        {
            static thread_local Shots s2;
            static thread_local Part want;
            want = Part{};
            want.ways = p.ways;
            shotsOf(g, right, pair, p.ways.legal, rules, timing, s2);
            partMoves(want, g, pair, s2, colours, rules, timing);
            ++sameCount.donors;
            if (std::memcmp(want.chains, p.chains, sizeof p.chains) || std::memcmp(want.cell, p.cell, sizeof p.cell) ||
                std::memcmp(want.split, p.split, sizeof p.split) || std::memcmp(want.fixed, p.fixed, sizeof p.fixed))
                std::fprintf(stderr, "置き方の欄の使い回しが違う\n"), std::abort();
        }
#endif
    } else if (moves) {
        partMoves(p, g, pair, shot->shots, colours, rules, timing);
    }
    if (share) wide[std::size(key)] = t.numberIn(*share) << 1 | uint64_t(p.moves), share->store.put(wide, [&](unsigned char* to) { std::memcpy(to, &p, sizeof p); });
    return p;
}

} // namespace feat

inline void makeFeatWithPairs(const View& v, Feat& out, feat::PartShare* share,
                              const Pair (&band)[BAND], const Pair (&opPairs)[3]) {
    using namespace feat;
    std::memset(static_cast<void*>(&out), 0, sizeof out);
    const int me = v.seat, rival = 1 - v.seat;
    const Rules& rules = *v.pub.rules;
    const Timing& timing = *v.pub.timing;
    const int64_t S = v.S;
    const RateStep rate = rateStep(rules, S);

    ai::Duel start = v.pub;
    start.columns = {};
    start.nextGarbageOrder = {THIRD_LAST, THIRD_LAST};
    if (v.knownOrder) {
        if (v.order) start.nextGarbageOrder[size_t(me)] = v.order;
        if (v.opOrder) start.nextGarbageOrder[size_t(rival)] = v.opOrder;
    }
    for (ai::DuelPlayer& p : start.player) p.fallen = 0, p.settleFrame = -1, p.confirmFrame = -1;
    const ai::DuelPlayer &own = start.player[me], &op = start.player[rival];

    partTable.fit(rules, timing, *v.setup, share != nullptr);
    bool again; // 先の組だけが違う同じ局面で、もう進めてある
    Run& run = runOf(partTable, v, again);

    // ---- 何もしない時の先 ----
    ai::Duel base = again ? run.base : start;
    GameField opBoard = again ? run.opBoard : op.field;
    Landing landing[2];
    if (again) landing[0] = run.landing[0], landing[1] = run.landing[1];
    for (int i = 0; !again && i < 2; ++i) landing[i].start(start.player[i].incoming, S);
    for (int64_t next; !again && base.state == RoundState::Playing && (next = nextEvent(base)) >= 0;) {
        if (base.player[rival].phase == ai::DuelPhase::Check) opBoard = base.player[rival].field;
        const int fallen[2] = {base.player[0].fallen, base.player[1].fallen};
        base.run(next + 1);
        for (int i = 0; i < 2; ++i) landing[i].see(base.player[i], fallen[i], base.frame - 1);
    }
    const ai::DuelPlayer &ownEnd = base.player[me], &opEnd = base.player[rival];
    const bool opDies = opEnd.phase == ai::DuelPhase::Dead;
    const bool opAir = op.phase == ai::DuelPhase::Control, opCheck = op.phase == ai::DuelPhase::Check;
    const int64_t opSpawn = opAir ? v.opSpawn : opDies ? base.frame - 1 : opEnd.spawnFrame - v.loose; // 相手が次に組を動かせる（窒息する）フレーム
    const int64_t opHeld = opAir ? S - v.behind : std::min(S, opSpawn); // 相手の組は、このフレームより前には固定していない

    // ---- 盤と組 ----
    const Colours colours = coloursOf(v, own.field, opBoard, band, opPairs);
    writeBoard(own.field, colours, out.board[0]);
    writeBoard(opBoard, colours, out.board[1]);
    for (int k = 0; k < BAND; ++k) {
        out.band[k][0] = colours.to[band[k].axis];
        out.band[k][1] = colours.to[band[k].child];
    }
    for (int k = 0; k < 3; ++k) {
        out.opPairs[k][0] = colours.to[opPairs[k].axis];
        out.opPairs[k][1] = colours.to[opPairs[k].child];
    }

    // ---- 両席の道・歩み・撃てる最大 ----
    const Pair pair = band[0];
    static thread_local Part mine, theirs; // （表の中の物は、次に引いた時に書き替わる事があるので写す）
    mine = partOf(v, own.field, own.scoring.allClear, pair, band[1], true, true, colours, share);
    const Ways& ways = mine.ways;
    const Pace pace = paceOf(v, me, own.field, ways, S, S);
    const Reach& reach = mine.reach;

    const Pair opFirst = opAir ? opPairs[0] : opPairs[1], opSecond = opAir ? opPairs[1] : opPairs[2];
    theirs = partOf(v, opBoard, opEnd.scoring.allClear, opFirst, opSecond, false, opFirst.axis != EMPTY && opFirst.child != EMPTY, colours, share);
    if (rival == v.setup->dropSeat) {
        Ways& paths = theirs.ways;
        for (unsigned left = paths.legal; left; left &= left - 1) {
            const int id = std::countr_zero(left);
            Way& way = paths.way[id];
            way = dropWay(opBoard, id, *v.setup, way);
            if ((!paths.safe || (paths.safe >> id & 1)) && way.check < paths.way[paths.quickest].check)
                paths.quickest = id;
        }
    }
    const Ways& opWays = theirs.ways;
    Pace opPace;
    if (!opDies) opPace = paceOf(v, rival, opBoard, opWays, opSpawn, opHeld);
    opPace.ends = opCheck ? opEnd.settleFrame : -1;
    const Reach& opReach = theirs.reach;

    // 静かな局面：自分へ向かうおじゃまが1つも無く、この先も増えない（相手の連鎖も、相殺待ちの波も無い）。相手は次の自分の出現までに窒息しない。
    // この時、消さない手を置いた後に起きるのは「確かめ → 何も消えず何も降らない → nextFrames 後に次の組」だけなので、盤を進めなくてよい。
    const bool calm = start.state == RoundState::Playing && own.phase == ai::DuelPhase::Control && !own.incoming.total() && own.incoming.confirmAt < 0 &&
                      !own.incoming.ownCount && !op.incoming.ownCount && !start.fastestSeat[me] && start.inHand[me].wayTarget < 0 &&
                      (op.phase == ai::DuelPhase::Control || (op.phase == ai::DuelPhase::Spawn && !op.field.dead()));
#ifdef LV50_SAME_CHECK
    ++sameCount.feats, sameCount.calmFeats += calm;
#endif

    // ---- 置き方ごと ----
    out.legal = ways.legal;
    unsigned dying = 0;
    const int ownWeight = weight(ownEnd), opWeight = weight(opEnd);
    const auto fixed = [&](int id) { // 盤と組だけで決まる欄
        std::memcpy(out.move[id] + mv::p1w, mine.fixed[id], FIXED), std::memcpy(out.cell[id], mine.cell[id], 4);
        out.move[id][mv::split] = mine.split[id];
    };
#ifdef LV50_SAME_CHECK
    const bool copy = false;
#else
    const bool copy = again;
#endif
    if (copy) {
        dying = run.dying;
        for (unsigned rest = ways.legal; rest; rest &= rest - 1) {
            const int id = std::countr_zero(rest);
            std::memcpy(out.move[id], run.move[id], sizeof run.move[id]), fixed(id);
        }
    }
    for (unsigned rest = copy ? 0 : ways.legal; rest; rest &= rest - 1) {
        const int id = std::countr_zero(rest);
        int8_t* m = out.move[id];
        const Way& way = ways.way[size_t(id)];
        const int shotChains = mine.chains[id];

        int64_t spawn = 0, settle = -1, confirmedAll = -1, confirmFrame = -1;
        int waves = 0, points = 0, drop = 0, sent = 0, offset = 0, left = 0;
        bool allClear = false, dead = false;
        Landing land = landing[me];
        const bool quick = calm && !shotChains && way.soft >= 0;
#ifdef LV50_SAME_CHECK
        ++sameCount.moves, sameCount.firing += shotChains != 0, sameCount.quick += quick;
#endif
        if (quick) {
            // 確かめのフレームがそのまま着地の終わり。窒息するかは、置く形だけで決まる（ways.safe）。
            settle = std::max<int64_t>(S + way.check, start.frame);
            spawn = settle + timing.nextFrames;
            dead = !(ways.safe >> id & 1);
            left = ownWeight;
            if (dead && land.since > spawn) land.since = -1;
        }
#ifdef LV50_SAME_CHECK
        // 近道の枝が出した値を控えて、盤を進めた答えと比べる
        const int64_t quickSpawn = spawn, quickSettle = settle, quickSince = land.since;
        const bool quickDead = dead;
        const int quickLeft = left;
        land = landing[me];
#else
        else
#endif
        {
            // 置く
            ai::Duel x = start;
            ai::DuelPlayer &a = x.player[me], &b = x.player[rival];
            putPair(x, me, id, pair, way);
            // 次の自分の出現（か決着）まで。攻めを受けながら撃つ手だけは、確定した分の動きを追う
            const bool watch = shotChains && ownWeight > 0;
            // 早い確定・浮き確定がある時計では、攻めの全部が確定したフレームを出来事ごとに見る（Duel の confirmFrame は、
            // 着地を待った確定が連鎖の終わりより前に済むと、早い方の時刻のまま残る）。
            const bool early = shotChains && (timing.earlyConfirm || timing.floatingConfirm);
            const auto seeConfirm = [&] {
                if (early && confirmedAll < 0 && a.chain.chains && b.incoming.chainDone && !b.incoming.flyCount && !b.incoming.airCount && !a.incoming.ownCount)
                    confirmedAll = x.frame - 1;
            };
            if (watch) {
                land = {};
                land.start(own.incoming, S);
                while (x.state == RoundState::Playing && a.phase != ai::DuelPhase::Control) {
                    const int fallen = a.fallen;
                    x.run(nextEvent(x) + 1);
                    land.see(a, fallen, x.frame - 1);
                    seeConfirm();
                }
            } else if (early) {
                while (x.state == RoundState::Playing && a.phase != ai::DuelPhase::Control) x.run(nextEvent(x) + 1), seeConfirm();
            } else {
                runToSpawn(x, me);
            }
            spawn = x.frame - 1, settle = a.settleFrame;
            if (x.state != RoundState::Playing && land.since > spawn) land.since = -1; // （決着の後の攻めは来ない）
            waves = a.chain.chains, points = a.scoring.score - own.scoring.score - (rules.softDropBonus ? way.soft : 0), drop = a.fallen;
            allClear = waves && a.scoring.allClear;
            const RoundState lost = me == 0 ? RoundState::Won1 : RoundState::Won0;
            dead = x.state == lost;
            if (dead && b.fallen % W && !(v.knownOrder && v.opOrder)) {
                // 相手が端数の列しだいで先に（同時に）窒息するなら、必ずではない
                ai::Duel y = start;
                y.nextGarbageOrder[size_t(rival)] = THIRD_FIRST;
                putPair(y, me, id, pair, way);
                runToSpawn(y, me);
                dead = y.state == lost;
            }
            // 撃つ手は、走っている物が全部終わるまで
            sent = 0, offset = 0, left = ownWeight - drop;
            if (waves) {
                for (int64_t next; x.state == RoundState::Playing && running(x) && (next = nextEvent(x)) >= 0;) {
                    const int fallen = a.fallen;
                    x.run(next + 1);
                    if (watch) land.see(a, fallen, x.frame - 1);
                    seeConfirm();
                }
                sent = std::max(0, weight(b) - opWeight), offset = std::max(0, ownWeight - weight(a)), left = a.incoming.total();
            }
            confirmFrame = a.confirmFrame;
#ifdef LV50_SAME_CHECK
            if (quick) {
                // 盤を進めた答えと比べる（消さない手は波も点も攻めも無い）
                if (spawn != quickSpawn || settle != quickSettle || waves || points || drop || sent || offset || left != quickLeft || allClear ||
                    dead != quickDead || land.since != quickSince) {
                    std::fprintf(stderr, "静かな手の近道が違う：手 %d spawn %lld/%lld settle %lld/%lld 波 %d 点 %d 降り %d 残り %d/%d 窒息 %d\n", id, (long long)spawn, (long long)quickSpawn,
                                 (long long)settle, (long long)quickSettle, waves, points, drop, left, quickLeft, int(dead));
                    std::abort();
                }
            }
#endif
        }

        m[mv::legal] = RAW_ONE;
        m[mv::check] = N(way.check, 48), m[mv::lock] = N(way.lock, 48);
        m[mv::nextT2] = T2(spawn - S), m[mv::nextT3] = T3(spawn - S);
        m[mv::waves] = N(waves, 6), m[mv::points] = PTS(points);
        m[mv::made] = GAR(sent + offset), m[mv::offset] = GAR(offset), m[mv::sent] = GAR(sent), m[mv::over] = SIGNED_GAR(sent - left);
        m[mv::drop] = GAR(drop), m[mv::left] = GAR(left);
        m[mv::dead] = FLAG(dead), m[mv::allClear] = FLAG(allClear);
        dying |= unsigned(dead) << id;
        if (land.since >= 0 && settle >= 0) {
            m[mv::more] = FLAG(land.since > settle);
            m[mv::gap1T1] = T1(land.since - settle), m[mv::gap1T2] = T2(land.since - settle);
        }
        if (const int64_t at = confirmedAll >= 0 ? confirmedAll : confirmFrame; sent > 0 && at >= 0) {
            const int64_t gap = at - opSpawn;
            m[mv::gap2T1] = T1(gap), m[mv::gap2T2] = T2(gap), m[mv::gap2T3] = T3(gap);
            m[mv::oppPairs] = PAIRS(opPace.before(at));
        }

        fixed(id);
    }
#ifdef LV50_SAME_CHECK
    if (again) {
        ++sameCount.runs;
        bool same = dying == run.dying;
        for (int id = 0; id < PLACEMENTS; ++id) same = same && !std::memcmp(out.move[id], run.move[id], sizeof run.move[id]);
        if (!same) std::fprintf(stderr, "Duel を進めた答えの使い回しが違う\n"), std::abort();
    }
#endif
    if (!again) {
        run.base = base, run.opBoard = opBoard, run.landing[0] = landing[0], run.landing[1] = landing[1], run.dying = dying, run.seat = v.seat;
        for (int id = 0; id < PLACEMENTS; ++id) std::memcpy(run.move[id], out.move[id], sizeof run.move[id]);
    }

    // ---- 列ごと・席ごと ----
    for (int k = 0; k < 2; ++k) {
        const int seat = k ? rival : me;
        const ai::DuelPlayer &now = start.player[seat], &end = base.player[seat];
        const Part& part = k ? theirs : mine;
        int order[5]{}; // 色の順の付け替え（作った時の順 → いまの順）
        for (int c = 1; c <= 4; ++c)
            for (int o = 1; o <= 4; ++o)
                if (part.from[o] == colours.from[c]) { order[c] = o; break; }
        for (int x = 0; x < W; ++x) {
            int8_t* o = out.col[k][x];
            for (int n = 0; n < 2; ++n)
                for (int c = 1; c <= 4; ++c) *o++ = part.add[n][x][order[c]][0], *o++ = part.add[n][x][order[c]][1];
            out.col[k][x][col::height] = part.height[x], out.col[k][x][col::junkTop] = part.junkTop[x];
        }
        const int junk = part.junk, coloured = part.coloured;

        int8_t* s = out.side[k];
        const Incoming& in = now.incoming;
        const int coming = int(end.incoming.received - in.received), total = in.total() + coming;
        s[side::confirmed] = GAR(in.confirmed), s[side::landed] = GAR(in.pending), s[side::flying] = GAR(in.flying());
        s[side::released] = GAR(in.inAir()), s[side::coming] = GAR(coming), s[side::total] = GAR(total), s[side::few] = N(total, 6);
        if (const int64_t land = landing[seat].since; land < 0) {
            s[side::landNone] = RAW_ONE;
        } else {
            s[side::landT1] = T1(land - S), s[side::landT2] = T2(land - S), s[side::landT3] = T3(land - S);
            s[side::landPairs] = PAIRS((k ? opPace : pace).before(land));
        }
        const Scoring& scoring = end.scoring;
        s[side::pool] = N(scoring.pool, rate.rate), s[side::allClear] = FLAG(scoring.allClear);
        s[side::colours] = N(coloured, 48), s[side::junk] = N(junk, 36);
        s[side::h3] = part.h3, s[side::hmax] = part.hmax;
        s[side::moves] = N(std::min(now.moves, 60), 30);
        const Reach& r = k ? opReach : reach;
        const auto made = [&](int points) { return garbageOf(scoring, points, rate.rate); };
        s[side::r1p] = PTS(r.points[0]), s[side::r1g] = GAR(made(r.points[0])), s[side::r1q] = GAR(made(r.short2[0]));
        s[side::r2p] = PTS(r.points[1]), s[side::r2g] = GAR(made(r.points[1])), s[side::r2q] = GAR(made(r.short2[1]));
        s[side::r2over] = SIGNED_GAR(made(r.points[1]) - total);
    }
    if (ways.legal && dying == ways.legal && alwaysDies(v, me, own.field, own.scoring, own.incoming.confirmed, pair, ways, S, S)) out.side[0][side::fatal] = RAW_ONE;
    if (opDies) {
        // 相手がもう手を選べない：飛んでいる分を除いて、確定している分だけでも窒息するか
        ai::Duel d = start;
        Incoming& in = d.player[rival].incoming;
        in.pending = 0, in.flyCount = in.airCount = 0;
        while (d.state == RoundState::Playing && d.player[rival].phase != ai::DuelPhase::Control) d.run(d.frame + FOREVER);
        out.side[1][side::fatal] = FLAG(d.state != RoundState::Playing);
    } else if (!opCheck && alwaysDies(v, rival, opBoard, op.scoring, op.incoming.confirmed, opFirst, opWays, opSpawn, opHeld)) {
        out.side[1][side::fatal] = RAW_ONE;
    }

    // ---- 全体 ----
    int8_t* o = out.glob;
    const int wavesNow = opCheck ? op.chain.chains : 0, wavesLeft = opCheck ? opEnd.chain.chains - wavesNow : 0;
    const bool opChain = wavesNow + wavesLeft > 0;
    o[glob::opHand] = FLAG(opAir), o[glob::opCheck] = FLAG(opCheck), o[glob::opChain] = FLAG(opChain);
    o[glob::opWait] = FLAG(op.phase == ai::DuelPhase::Spawn);
    o[glob::opT1] = T1(opSpawn - S), o[glob::opT2] = T2(opSpawn - S), o[glob::opT3] = T3(opSpawn - S);
    o[glob::opNow] = N(wavesNow, 6), o[glob::opLeft] = N(wavesLeft, 6);
    if (opCheck) o[glob::opLeftP] = PTS(opEnd.scoring.score - op.scoring.score);
    if (opChain && opEnd.settleFrame >= 0) {
        const int64_t end = opEnd.settleFrame - S;
        o[glob::opEndT1] = T1(end), o[glob::opEndT2] = T2(end), o[glob::opEndT3] = T3(end);
    }
    o[glob::rate] = RATE(rate.rate);
    o[glob::rateNext] = RATE(rate.next < 0 ? rate.rate : rules.rateAt(rate.next));
    o[glob::rateT2] = rate.next < 0 ? 127 : T2(rate.next - S), o[glob::rateT3] = rate.next < 0 ? 127 : T3(rate.next - S);
    o[glob::rate5] = RATE(rules.rateAt(S + 5 * FPS)), o[glob::rate20] = RATE(rules.rateAt(S + 20 * FPS));
    o[glob::gap] = FLAG(timing.nextFrames == 11);
    o[glob::lead] = N(op.moves - own.moves, 4);
    o[glob::known] = N(v.bandCount, 4);
}

inline void makeFeat(const View& v, Feat& out, feat::PartShare* share) {
    makeFeatWithPairs(v, out, share, v.band, v.opPairs);
}

} // namespace juraic::net
