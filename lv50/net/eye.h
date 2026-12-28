#pragma once
// 火力の目の教師：1つの盤について「あと n 組でどこまで撃てるか」と「大きい本線をねらう時の良い手」を、大きいビームで答える。
//
// ビームの部品（置く・連鎖・盤の値・候補の数え方）はLv39Ex（ai/build.h）の物をそのまま呼び、探索の形だけをここで決める。
//   - 見えている組の層は1回だけ読み、その先を futures 通りの未来に分ける。1回のビームから、深さごと・最初の手ごとの最大を全部残す。
//   - 未来は、でたらめな列（1組ずつ独立）を1本引き、色を入れ替えた4本（どの組の所でも、4本に4色が1回ずつ出る）を1束にする。
//     1本ずつは本当のでたらめと同じ分布のまま、平均の揺れだけが減る。
//   - 最初の手ごとに quota 個までは、値が低くても層に残す（手の比べを、残った数手だけの物にしない）。
//   - 全消しの権利は、次の連鎖の点に足す（待っている分と、途中の全消しの分）。降ってくるおじゃまは数えない。
// 時計は見ない（点だけ）。個数への直しは、どの盤でも同じ 1個＝70点。
#include "ai/agents.h"
#include "net/types.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace juraic::net::eye {

constexpr int HORIZONS = 8;
constexpr int HORIZON[HORIZONS] = {2, 3, 4, 6, 8, 10, 12, 16}; // あと何組（最後の1組で撃つ）
constexpr int BUILDS = 3;
constexpr int BUILD[BUILDS] = {8, 12, 16};                     // 「組む手」の点を数える組の数
constexpr int MAX_DEPTH = 24, MAX_FUTURES = 64;
constexpr double PER_GARBAGE = 70;
constexpr int BIGS = 3, BIG_GARBAGE[BIGS] = {600, 1200, 1430}; // 届いた割合を数える量（1,430個＝10万点）
constexpr uint32_t EYE_VERSION = 2; // 1：3列目は9段まで（Lv39Ex の決まり）。2：11段まで。答えの形は同じ

// 1行の答え（.eye。頭は RowHeader、並びは .feat と同じ）。
#pragma pack(push, 1)
struct EyeLabel {
    uint16_t mean[2][HORIZONS]{};   // 撃てる最大の点/10 の、未来の平均。[0] 自分、[1] 相手
    uint16_t level[2][HORIZONS]{};  // log2(1+点/70) の平均 ×4096
    uint16_t spread[2][HORIZONS]{}; // 同じ値の、未来の間の標準偏差 ×4096
    uint8_t reach[BIGS][2][HORIZONS]{}; // 600・1,200・1,430個に届いた未来の数（[どの量][席][n]）
    uint16_t build[BUILDS][PLACEMENTS]{}; // 自分の最初の手ごと：8・12・16組までに撃てる最大の点/10 の平均。置けない手は 0xFFFF
    uint16_t win[BUILDS][PLACEMENTS]{};   // 同じ物を、未来ごとに「勝ちやすさ」（winChance）へ直してからの平均 ×60000。置けない手は 0xFFFF
    uint8_t futures = 0, depth = 0;
    uint16_t width = 0;
    uint8_t quota = 0;
    uint8_t scene = 0;    // 選んだ時の場面
    uint8_t version = EYE_VERSION;
    uint8_t third = 0;    // 3列目の上限（版1の行は 0）
    uint8_t spare[4]{};
};
#pragma pack(pop)
static_assert(sizeof(EyeLabel) == 420);

struct Shape {
    int width = 250, depth = 16, futures = 8, quota = 0;
    // 太さ：盤の値の「連鎖の長さ」を、その盤で一番点の高い連鎖の「点で数えた長さ」（lengthOf）へ寄せる割合。0：長さだけ（Lv39Ex と同じ）。
    // 層のうち thick の割合（0〜1）の枠を太さの値で選び、残りを長さの値で選ぶ。
    float fat = 0, thick = 1;
    int third = 11; // 3列目をこの段より高くしない（0：Lv39Ex の決まり＝ふつうは9段）。9段までだと、大きい連鎖を撃つ前に道が塞がる事がある
};

// 点を、1段4個1色の細い連鎖に直した時の長さ（間は直線）。同じ長さでも、後ろの段を太らせると大きくなる。
inline double lengthOf(int points) {
    int sum = 0;
    for (int n = 1; n < 20; ++n) {
        const int more = 40 * std::max(1, CHAIN_BONUS[n]);
        if (points < sum + more) return n - 1 + double(points - sum) / more;
        sum += more;
    }
    return 19;
}

// 未来の組（known 組より先）。future の4つごとに1束。
class Futures {
public:
    Futures(uint64_t seed, int futures, int length) : length(length) {
        const int bundles = (futures + 3) / 4;
        cells.resize(size_t(bundles) * size_t(length) * 2);
        Rng rng(seed, 0x657965);
        for (uint8_t& c : cells) c = uint8_t(rng.below(4));
    }
    Pair pair(const Rules& rules, int future, int n) const {
        const size_t at = (size_t(future / 4) * size_t(length) + size_t(n)) * 2;
        const int turn = future % 4;
        return {rules.palette[size_t(cells[at] ^ turn)], rules.palette[size_t(cells[at + 1] ^ turn)]};
    }

private:
    int length;
    std::vector<uint8_t> cells;
};

struct Answer {
    int futures = 0, depth = 0;
    unsigned alive = 0;                               // 窒息せずに置ける最初の手
    int best[MAX_FUTURES][PLACEMENTS][MAX_DEPTH]{};   // その深さの組で撃った連鎖の最大の点
    int64_t nodes = 0;

    // 深さ n 組までの最大（最初の手 id。−1：どの手でも）
    int upTo(int q, int id, int n) const {
        int top = 0;
        for (int k = id < 0 ? 0 : id; k < (id < 0 ? PLACEMENTS : id + 1); ++k)
            for (int d = 0; d < std::min(n, depth); ++d) top = std::max(top, best[q][k][d]);
        return top;
    }
};

class Beam {
public:
    Beam() : params_(ai::agentParams("lv39ex", ai::Params{})) {}

    // 最後の read で見つけた一番点の高い連鎖：撃つ前の盤と、撃った組と手（確かめ用）
    GameField topBoard;
    int topPoints = 0, topMove = -1;
    Pair topPair{};

    // open：最初に置ける手のビット（0：盤から決める）。bonus：全消しの権利を持っている。
    void read(const GameField& root, const Pair* known, int knownCount, unsigned open, bool bonus, const Rules& rules, const Timing& timing,
              const Shape& shape, uint64_t seed, Answer& out) {
        ai::Params p = params_;
        int h[W];
        root.heights(h);
        // （ai/pace.h の thirdLimit と同じ決まり）
        third_ = (p.x3ThirdStrict ? h[DEATH_X] > p.x3ThirdMax : h[DEATH_X] >= p.x3ThirdMax) ? 12 : p.x3ThirdMax;
        if (shape.third) third_ = std::max(shape.third, h[DEATH_X]);
        const int depth = std::clamp(shape.depth, 1, MAX_DEPTH), futures = std::clamp(shape.futures, 1, MAX_FUTURES);
        const int shared = std::min(knownCount, depth);
        out = Answer{};
        out.depth = depth, out.futures = futures;
        topPoints = 0;
        std::fill_n(&best_[0][0], PLACEMENTS * MAX_DEPTH, 0);
        alive_ = 0, nodes_ = 0;
        layer_.clear();
        layer_.push_back(Node{root, 0, 0, 0, 0, -1, bonus});
        for (int d = 0; d < shared; ++d) step(d, known[d], open, d + 1 == depth, rules, timing, p, shape);
        out.alive = alive_, out.nodes = nodes_;
        if (shared == depth) {
            for (int q = 0; q < futures; ++q) std::copy_n(&best_[0][0], PLACEMENTS * MAX_DEPTH, &out.best[q][0][0]);
            return;
        }
        common_.swap(layer_);
        std::copy_n(&best_[0][0], PLACEMENTS * MAX_DEPTH, &commonBest_[0][0]);
        const Futures later(seed, futures, depth - shared);
        for (int q = 0; q < futures; ++q) {
            layer_ = common_;
            std::copy_n(&commonBest_[0][0], PLACEMENTS * MAX_DEPTH, &best_[0][0]);
            nodes_ = 0;
            for (int d = shared; d < depth && !layer_.empty(); ++d) step(d, later.pair(rules, q, d - shared), open, d + 1 == depth, rules, timing, p, shape);
            std::copy_n(&best_[0][0], PLACEMENTS * MAX_DEPTH, &out.best[q][0][0]);
            out.nodes += nodes_;
            if (!shared) out.alive |= alive_;
        }
    }

private:
    struct Node {
        GameField g;
        int value = 0, lost = 0, order = 0, thick = 0; // thick：太さの値
        int8_t first = -1;
        bool bonus = false;
    };
    static bool better(const Node& a, const Node& b) { return a.value != b.value ? a.value > b.value : a.order < b.order; }

    // 次の層に無い盤（全消しの権利も含めて）なら真。鍵が同じでも違う盤の事があるので、盤そのものも見比べる。
    bool insert(const GameField& g, bool bonus) {
        const uint64_t key = (uint64_t(ai::fieldKey(g)) ^ (bonus ? 0x9E3779B97F4A7C15ull : 0)) | 1;
        const size_t mask = seen_.size() - 1;
        for (size_t i = size_t(key >> 20) & mask;; i = (i + 1) & mask) {
            if (seen_[i] == key)
                if (const Node& n = next_[size_t(seenAt_[i])]; n.g == g && n.bonus == bonus) return false;
            if (!seen_[i]) return seen_[i] = key, seenAt_[i] = int(next_.size()), used_.push_back(uint32_t(i)), true;
        }
    }
    void step(int depth, Pair pair, unsigned open, bool last, const Rules& rules, const Timing& timing, const ai::Params& p, const Shape& shape) {
        for (const uint32_t i : used_) seen_[i] = 0;
        used_.clear();
        next_.clear();
        size_t slots = 1024;
        while (slots < layer_.size() * PLACEMENTS * 2) slots *= 2;
        if (seen_.size() < slots) seen_.assign(slots, 0), seenAt_.resize(slots);
        const bool twins = pair.axis == pair.child;
        for (const Node& n : layer_) {
            int h[W];
            n.g.heights(h);
            unsigned legal = legalPlacements(n.g, h);
            if (!depth && open) legal &= twins ? open | mirror(open) : open;
            legal = ai::differentFields(legal, pair);
            for (; legal; legal &= legal - 1) {
                const int id = std::countr_zero(legal);
                ++nodes_;
                Node c{n.g, 0, 0, 0, 0, depth ? n.first : int8_t(id), n.bonus};
                const Placement at = placement(id);
                const PlaceResult placed = placeAtHeights(c.g, at, pair, h[at.x], h[at.childX()]);
                ai::Trial chain;
                ai::resolveBuildChild(c.g.f, rules, timing, chain, false);
                if (c.g.dead()) continue;
                if (third_ < 12 && detail::countBits(c.g.f.occupied().column(DEATH_X)) > third_) continue;
                if (!depth) alive_ |= 1u << id;
                if (chain.chains) {
                    if (chain.chains >= rules.chainRequirement) {
                        if (chain.points > topPoints) topPoints = chain.points, topBoard = n.g, topMove = id, topPair = pair;
                        int& top = best_[c.first][depth];
                        top = std::max(top, chain.points + (n.bonus ? rules.allClearBonus : 0));
                    }
                    if (chain.points >= p.beamEndPoints) continue; // 大きい連鎖で、その道は終わり
                    c.bonus = c.g.f.empty();
                }
                if (last) continue;
                if (!insert(c.g, c.bonus)) continue;
                c.lost = n.lost + p.evWaste * chain.chains;
                if (placed.split) c.lost += p.evTearFrame * timing.splitFrames(placed.split, placed.lockY);
                c.order = int(next_.size());
                next_.push_back(c);
            }
        }
        if (last) return layer_.clear();
        value(rules, timing, p, shape);
        layer_.swap(next_);
    }
    // 層の盤に値を付け、上位 width 個（と、最初の手ごとに quota 個まで）を残す。残らないと分かった盤は、値を最後まで計算しない。
    void value(const Rules& rules, const Timing& timing, const ai::Params& p, const Shape& shape) {
        if (shape.fat > 0) return valueThick(rules, timing, p, shape);
        const size_t width = size_t(std::max(1, shape.width)), quota = size_t(std::max(0, shape.quota));
        const auto worse = std::greater<int>{};
        const auto offer = [&](std::vector<int>& top, size_t room, int x) {
            if (top.size() < room) top.push_back(x), std::push_heap(top.begin(), top.end(), worse);
            else if (room && x > top.front()) std::pop_heap(top.begin(), top.end(), worse), top.back() = x, std::push_heap(top.begin(), top.end(), worse);
        };
        const bool prune = next_.size() > width && rules.clearCount == 4 && p.keyRuns > 0 && p.evKeyed && ai::safeFloorWeights(p);
        top_.clear();
        for (auto& t : topOf_) t.clear();
        for (Node& c : next_) {
            std::vector<int>& own = topOf_[c.first];
            int least = INT32_MIN;
            if (prune && top_.size() >= width) least = !quota ? top_.front() : own.size() >= quota ? std::min(top_.front(), own.front()) : INT32_MIN;
            if (least == INT32_MIN) {
                c.value = ai::buildValue(scratch_, c.g, rules, timing, p, nullptr, nullptr, true) - c.lost;
            } else {
                ai::BuildFloor floor{least, c.lost};
                const int v = ai::buildValue(scratch_, c.g, rules, timing, p, nullptr, nullptr, true, nullptr, &floor);
                c.value = floor.rejected ? INT32_MIN : v - c.lost;
            }
            if (prune && c.value != INT32_MIN) offer(top_, width, c.value), offer(own, quota, c.value);
        }
        if (next_.size() > width) {
            std::nth_element(next_.begin(), next_.begin() + std::ptrdiff_t(width), next_.end(), better);
            size_t kept = width;
            if (quota) {
                size_t have[PLACEMENTS]{};
                for (size_t i = 0; i < width; ++i) ++have[next_[i].first];
                std::sort(next_.begin() + std::ptrdiff_t(width), next_.end(), better);
                for (size_t i = width; i < next_.size() && next_[i].value != INT32_MIN; ++i)
                    if (have[next_[i].first] < quota) ++have[next_[i].first], std::swap(next_[kept++], next_[i]);
            }
            next_.resize(kept);
        }
        std::sort(next_.begin(), next_.end(), better);
    }
    void valueThick(const Rules& rules, const Timing& timing, const ai::Params& p, const Shape& shape) {
        const size_t width = size_t(std::max(1, shape.width)), wide = size_t(std::lround(std::clamp(shape.thick, 0.0f, 1.0f) * float(width)));
        for (Node& c : next_) {
            int points = 0;
            ai::KeyPlan main;
            c.value = ai::buildValue(scratch_, c.g, rules, timing, p, &points, &main, true) - c.lost;
            c.thick = c.value + (points > 0 ? int(shape.fat * 1000 * (lengthOf(points) - main.t.chains)) : 0);
        }
        const auto thicker = [](const Node& a, const Node& b) { return a.thick != b.thick ? a.thick > b.thick : a.order < b.order; };
        if (next_.size() > width) {
            if (wide) std::nth_element(next_.begin(), next_.begin() + std::ptrdiff_t(wide), next_.end(), thicker);
            if (wide < width) std::nth_element(next_.begin() + std::ptrdiff_t(wide), next_.begin() + std::ptrdiff_t(width), next_.end(), better);
            next_.resize(width);
        }
        std::sort(next_.begin(), next_.end(), thicker);
    }
    static unsigned mirror(unsigned ids) { return (ids >> 11 | ids << 11) & ((1u << PLACEMENTS) - 1); }

    ai::Params params_;
    ai::BuildTrials scratch_;
    std::vector<Node> layer_, next_, common_;
    std::vector<uint64_t> seen_;
    std::vector<int> seenAt_; // seen_ の鍵の盤の、next_ での番号
    std::vector<uint32_t> used_;
    std::vector<int> top_, topOf_[PLACEMENTS];
    int best_[PLACEMENTS][MAX_DEPTH]{}, commonBest_[PLACEMENTS][MAX_DEPTH]{};
    unsigned alive_ = 0;
    int64_t nodes_ = 0;
    int third_ = 12;
};

// 特徴の盤（net/types.h の Feat::board の並び）→ 盤
inline GameField fieldOf(const uint8_t (&board)[14 * W]) {
    GameField g;
    for (int i = 0; i < 14 * W; ++i)
        if (board[i]) detail::putCell(g, i % W, 13 - i / W, Cell(board[i]));
    return g;
}

// 本線の個数 → 先に撃った側の勝ちやすさ（net/search_impl.h の tree::winChance と同じ表。教師の道具は古い一式でも組み立てるので、ここにも置く）
inline double winChance(double amount) {
    static constexpr double AT[][2] = {{0, 0}, {600, 0.25}, {900, 0.63}, {1200, 0.81}, {1430, 0.95}, {2500, 1.0}};
    for (size_t k = 1; k < sizeof AT / sizeof *AT; ++k)
        if (amount < AT[k][0]) return AT[k - 1][1] + (AT[k][1] - AT[k - 1][1]) * (amount - AT[k - 1][0]) / (AT[k][0] - AT[k - 1][0]);
    return 1.0;
}

inline uint16_t clip16(double x) { return uint16_t(std::clamp(std::lround(x), 0L, 65534L)); }

// 片方の席の答えを label に入れる。
inline void fill(const Answer& a, int seat, unsigned legal, bool twins, EyeLabel& l) {
    for (int k = 0; k < HORIZONS; ++k) {
        double sum = 0, logs = 0, squares = 0;
        int over[BIGS]{};
        for (int q = 0; q < a.futures; ++q) {
            const int x = a.upTo(q, -1, HORIZON[k]);
            const double y = std::log2(1 + x / PER_GARBAGE);
            sum += x, logs += y, squares += y * y;
            for (int b = 0; b < BIGS; ++b) over[b] += x >= BIG_GARBAGE[b] * PER_GARBAGE;
        }
        const double n = a.futures, m = logs / n;
        l.mean[seat][k] = clip16(sum / n / 10), l.level[seat][k] = clip16(m * 4096);
        l.spread[seat][k] = clip16(std::sqrt(std::max(0.0, squares / n - m * m)) * 4096);
        for (int b = 0; b < BIGS; ++b) l.reach[b][seat][k] = uint8_t(over[b]);
    }
    if (seat) return;
    for (int b = 0; b < BUILDS; ++b)
        for (int id = 0; id < PLACEMENTS; ++id) {
            const int k = twins && id >= PLACEMENTS / 2 ? id - PLACEMENTS / 2 : id; // （ぞろ目は番号 0〜10 だけを読む）
            l.build[b][id] = l.win[b][id] = 0xFFFF;
            if (!(legal >> id & 1) || !(a.alive >> k & 1)) continue;
            double sum = 0, chance = 0;
            for (int q = 0; q < a.futures; ++q) {
                const int x = a.upTo(q, k, BUILD[b]);
                sum += x, chance += winChance(x / PER_GARBAGE);
            }
            l.build[b][id] = clip16(sum / a.futures / 10), l.win[b][id] = clip16(chance / a.futures * 60000);
        }
}

// 1行（両席の盤）に答える。seed が同じなら、いつどこで計算しても同じ答え。
inline int64_t answer(Beam& beam, Answer& a, const Feat& f, const Rules& rules, const Timing& timing, const Shape& shape, uint64_t seed, EyeLabel& l) {
    l = EyeLabel{};
    l.futures = uint8_t(shape.futures), l.depth = uint8_t(shape.depth), l.width = uint16_t(shape.width), l.quota = uint8_t(shape.quota), l.third = uint8_t(shape.third);
    int64_t nodes = 0;
    for (int seat = 0; seat < 2; ++seat) {
        Pair known[BAND];
        int n = 0;
        if (seat == 0) {
            for (; n < BAND && f.band[n][0]; ++n) known[n] = {Cell(f.band[n][0]), Cell(f.band[n][1])};
        } else {
            for (const auto& p : f.opPairs)
                if (p[0]) known[n++] = {Cell(p[0]), Cell(p[1])};
        }
        beam.read(fieldOf(f.board[seat]), known, n, seat ? 0 : f.legal, f.side[seat][side::allClear] != 0, rules, timing, shape, seed + uint64_t(seat) * 0x9E37u, a);
        fill(a, seat, f.legal, !seat && f.band[0][0] == f.band[0][1], l);
        nodes += a.nodes;
    }
    return nodes;
}

} // namespace juraic::net::eye
