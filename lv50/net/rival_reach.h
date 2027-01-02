#pragma once
// 相手の空中の組を、いま見えている姿（列・高さ・向き）から読む部品。実機モードの「相手の入力の読み取り」が入の時だけ使う（切の時は、どこからも呼ばれない）。
//
// 出すのは2つ：
//   確かめ  いまの姿から、それぞれの置き先で手を終えられる一番早いフレーム。見えない物（落下の端数、回転を受けない残りフレーム、横への動きの途中か）は、
//           出た時から続けて見えた姿と合う物（Unseen）の中で、一番早い物とする。続けて見えていない時は、あり得る全部の中で一番早い物とする。どちらも、
//           本当の確かめより遅くは数えない（net/way_search.h の WayBound）。
//   割合    出た瞬間から打った時の確かめ（道の表）より late フレーム遅くないと打てない置き先の、割合の倍率：
//             （1／（late + 1）＋ この局で late フレーム以上遅れた組の数）／（遅れを測れた組の数 + 1）
//           次の1組が late フレーム以上遅れる見込み。まだ1組も測れていなければ 1／（late + 1）、いつも遅く打つ相手なら、その遅さまでは下げない。
// いまの姿から届かない置き先には、gone の印を付ける（確かめは、とても遅い物になる）。
#include "net/search.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace juraic::net::env {

// この局の、相手の手の遅れ（lateBy）の数え。
struct Lates {
    static constexpr int MOST = 96; // 道の表の一番遅い手（WaySearch::LATEST）より長い
    std::array<uint16_t, MOST> count{};
    int pairs = 0;
    void add(int late) {
        ++count[size_t(std::clamp(late, 0, MOST - 1))], ++pairs;
    }
    float share(int late) const {
        if (late <= 0) return 1;
        int as = 0;
        for (int k = std::min(late, MOST - 1); k < MOST; ++k) as += count[size_t(k)];
        return (1.0f / float(late + 1) + float(std::min(as, pairs))) / float(pairs + 1);
    }
};

// 組が出た時から続けて見えた姿（列・高さ・向き）と合う、組の姿の全部。見えない物を、見えた姿の変わり方から絞る：あり得る姿のそれぞれを、できる操作の
// 全部で1フレーム進め（動きの決まりは stepPair その物）、次に見えた姿と合う物だけを残す。
// 前のフレームに押していたボタンは問わない（どのボタンも、いつでも新しく押せるとする）。なので、本当の姿と、この先にできる事の同じ姿が、必ず入っている。
class Unseen {
public:
    // 組が出た：まだ1フレームも進んでいない姿（前もって押した回転・横への動きは、初めのフレームに効く）。
    void begin(const Timing& timing) {
        may_.clear();
        for (const uint8_t asked : {uint8_t(0), uint8_t(BTN_CW), uint8_t(BTN_CCW)}) may_.push_back(spawnPair(timing)), may_.back().queued = asked;
    }
    // 前に見た時（begin のすぐ後なら、出た所）から frames フレーム進んで、姿 pose が見えた（間のフレームは見えていない）。
    void see(const GameField& field, const PairControl& pose, const Timing& timing, int speed, int frames = 1) {
        if (frames < 0 || frames > GAP) return lose();
        const auto seen = [&](const PairControl& p) { return p.x == pose.x && p.y == pose.y && p.upper == pose.upper && p.dir == pose.dir; };
        if (!frames) std::erase_if(may_, [&](const PairControl& p) { return !seen(p); });
        const juraic::detail::Cells cells(field);
        for (int left = frames; left > 0 && !may_.empty(); --left) {
            next_.clear();
            for (const PairControl& from : may_) {
                if (next_.size() > MOST) return lose();
                for (const uint8_t side : {uint8_t(0), uint8_t(BTN_LEFT), uint8_t(BTN_RIGHT)}) {
                    if (side && from.moveWait) break; // （動いている間は、横は効かない）
                    for (const uint8_t turn : {uint8_t(0), uint8_t(BTN_CW), uint8_t(BTN_CCW)}) {
                        if (turn && from.quickLock) break; // （素早い回転の後は、しばらく回らない）
                        for (const uint8_t down : {uint8_t(BTN_DOWN), uint8_t(0)}) {
                            PairControl p = from;
                            stepPair(p, cells, uint8_t(side | turn | down), timing, speed);
                            if (p.locked || (left == 1 && !seen(p))) continue;
                            add(p, timing);
                        }
                    }
                }
            }
            may_.swap(next_);
        }
    }
    void lose() { may_.clear(); }
    // 空：続けて見えていない（または、見えた姿が動きの決まりと合わない）。
    const std::vector<PairControl>& may() const { return may_; }

private:
    static constexpr int GAP = 3;      // 一度に進めるフレームの上限
    static constexpr size_t MOST = 64; // 姿がこれより増えたら、絞らない（1フレームに、1つあたり最大18通りを進める）
    std::vector<PairControl> may_, next_;

    // この先にできる事に効かない物をそろえて、同じ物は1つにする。素早い回転の1回目の残りだけが違う物は、長い方だけを残す（短い方は、切れた後に、1回目を
    // まだ押していない姿と同じになる。その姿は、別に残る）。
    void add(PairControl p, const Timing& timing) {
        if (!p.grounded) p.groundFrames = 0;
        p.held = p.repeat = p.queued = p.unrested = 0;
        const auto pressed = [&](uint8_t window) { return window > timing.quickTurnWindow ? 2 : window > 0; }; // （2：出る前に押した物。detail::QUEUED_MARK）
        const uint8_t window = std::exchange(p.quickWindow, uint8_t(0));
        for (PairControl& q : next_) {
            const uint8_t had = std::exchange(q.quickWindow, uint8_t(0));
            const bool same = q == p && pressed(had) == pressed(window);
            q.quickWindow = same ? std::max(had, window) : had;
            if (same) return;
        }
        p.quickWindow = window, next_.push_back(p);
    }
};

// 相手の手にある組の、最後に見えた姿。
struct InHand {
    PairControl pose; // 列・高さ・向きだけを使う
    int64_t at = -1;  // それを見た標本の時計：フレーム at − 1 まで済んだ姿
    int rested = 0;   // 着地の時計が、長くて何フレーム数え終わっているか（0：動いていない）
    std::optional<uint8_t> input; // この姿までに反映された入力
    bool moved = false; // 同じ組が直前の1フレームに向きを変えず隣の列へ動いた
    const std::vector<PairControl>* may = nullptr; // 続けて見えた姿と合う姿の全部（Unseen::may。無い・空：分からない）
};

class RivalReach {
public:
    // 盤 field の組を見る。盤と時計と速さが前と同じ間は、作った見積もりを使い回す。偽：使えない（道の表の時刻が正確でない時計）。
    bool board(const GameField& field, const Setup& setup) {
        if (ready_ && field == field_ && timing_ == setup.timing && speed_ == setup.rules.speedPercent) return usable_;
        speed_ = setup.rules.speedPercent;
        last_.at = -1;
        ready_ = true, field_ = field, timing_ = setup.timing, usable_ = waysFit(setup);
        route_ = wayClock(setup.timing, setup.rules.speedPercent).route;
        if (!usable_) return false;
        int h[W];
        field.heights(h);
        WaysHere ways(setup);
        ways.look(field);
        for (int id = 0; id < PLACEMENTS; ++id) {
            Goal& g = goal_[size_t(id)];
            GameField settled = field;
            const PlaceResult r = juraic::place(settled, placement(id), Pair{GARBAGE, GARBAGE});
            if (g.check = ways.of(id, r).check; g.check <= 0) continue;
            // 着地の動きの終わりから確かめまで。ちぎる手の確かめは固定から数える：組は、横たわったフレームの次のフレームに固定する
            g.rest = r.split ? 1 - route_.landFrames + route_.lockToCheck(r.split, r.lockY) : route_.checkFrames;
            g.split = r.split != 0;
            g.least = r.split ? route_.landFrames : 2; // （まだ固定していないので、早くても次のフレームに固定する。ちぎらない手は、着地の残りの1フレームも）
            const auto target = placement(id);
            if (id > 0 && !r.split && placement(id - 1).dir == target.dir &&
                std::abs(target.x - placement(id - 1).x) == 1 && goal_[size_t(id - 1)].check > 0 &&
                h[target.x] == h[placement(id - 1).x] && h[target.x] == h[placement(id - 1).childX()]) {
                g.bound = goal_[size_t(id - 1)].bound;
            } else if (!r.split && (target.dir == LEFT || target.dir == RIGHT) &&
                       goal_[target.x].check > 0) {
                g.bound.levelSide(goal_[target.x].bound, target.dir);
            } else {
                g.bound.set(field, target, route_, WaySearch::LATEST);
            }
        }
        return usable_;
    }
    // Lower bound on the absolute check frame. Zero means no route from spawn.
    int64_t check(const InHand& hand, int id, bool* gone = nullptr) const {
        if (gone) *gone = false;
        const Goal& g = goal_[size_t(id)];
        if (g.check <= 0) return 0;
        if (hand.may && !hand.may->empty()) {
            int left = WaySearch::LATEST + 2;
            for (const PairControl& p : *hand.may) left = std::min(left, g.bound(p));
            if (gone) *gone = left > WaySearch::LATEST;
            return hand.at - 1 + std::max(left, g.least) + g.rest;
        }
        PairControl p;
        p.x = hand.pose.x, p.y = hand.pose.y, p.upper = hand.pose.upper, p.dir = hand.pose.dir;
        p.gain = HALF_STEP - 1;
        p.owned = hand.rested > 0, p.ownFrames = uint8_t(std::clamp(hand.rested, 0, 255));
        p.quickWindow = 1;
        // The visible pose does not say whether a ceiling drop or rebound is pending.
        if (p.y >= ROW_14 - 2 && std::any_of(field_.row14.begin(), field_.row14.end(), [](Cell c) { return c; }))
            p.motion = PairControl::CEILING;
        int left = g.bound(p);
        p.quickWindow = 0;
        if (g.bound.usesQuickTurn(p)) {
            for (int k = 0; k <= QUICK; ++k) {
                p.quickLock = uint8_t(k);
                left = std::min(left, g.bound(p));
            }
        }
        bool miss = left > WaySearch::LATEST;
        // 移動は姿に反映済み。向きが同じなら回転の蹴りだけでは列は変わらない。
        // 2フレームの横移動の残り1フレームは、押し直しても横と下が通らない。
        if (hand.input.value_or(0) && hand.moved && route_.moveFrames == 2) {
            p.moveWait = 1, p.quickLock = 0;
            const int moved = g.bound(p);
            if (moved > WaySearch::LATEST + 1) miss = true;
            left = std::max(left, moved);
        }
        if (gone) *gone = miss;
        // The pose hides both the landing count and the time already spent on the ground.
        if (g.split && left > g.least) left -= WayBound::STILL;
        return hand.at - 1 + std::max(left, g.least) + g.rest;
    }
    // 出た瞬間から打った時の確かめ（道の表。S からの差）。0：置けない。
    int soonest(int id) const { return goal_[size_t(id)].check; }

    // 全部の置き先の check。戻り値：届かない置き先（ビット）。同じ姿で続けて呼ばれた時は、前の答えを渡す（根を渡し直すか見る時と、渡し直す根を作る時で、
    // 同じ姿を2回見る）。
    uint32_t checks(const InHand& hand, std::array<int64_t, PLACEMENTS>& out) {
        const bool changed = hand.may ? *hand.may != poses_ : !poses_.empty();
        if (changed || hand.at != last_.at || hand.rested != last_.rested || hand.input != last_.input ||
            hand.moved != last_.moved ||
            hand.pose.x != last_.pose.x || hand.pose.y != last_.pose.y || hand.pose.upper != last_.pose.upper || hand.pose.dir != last_.pose.dir) {
            if (hand.may) poses_ = *hand.may;
            else poses_.clear();
            last_ = hand, last_.may = nullptr, gone_ = 0;
            for (int id = 0; id < PLACEMENTS; ++id) {
                bool miss = false;
                checks_[size_t(id)] = check(hand, id, &miss);
                if (miss) gone_ |= 1u << id;
            }
        }
        out = checks_;
        return gone_;
    }

private:
    std::vector<PairControl> poses_;
    static constexpr int QUICK = 7; // 回転を受けない残りフレームの、一番長い物
    struct Goal {
        int check = 0, rest = 0, least = 0;
        bool split = false;
        WayBound bound;
    };
    std::array<Goal, PLACEMENTS> goal_;
    GameField field_;
    Timing timing_, route_;
    int speed_ = 0;
    InHand last_;
    std::array<int64_t, PLACEMENTS> checks_{};
    uint32_t gone_ = 0;
    bool ready_ = false, usable_ = false;
};

// 相手の組の、置き方ごとの確かめと割合。spawn は出たフレーム（幅がある時は、一番早い方）、wide はその幅、twins はぞろ目（同じ盤になる2つの向きは、早い方で数える）。
// held：根の相手の組が、最後に手元に見えているフレーム（先へ進めた根では、姿を見た時より後）。割合の遅れは、姿からの確かめと、held まで固定していない時の確かめの、
// 遅い方で数える。
// 偽：使えない。
inline bool readRival(RivalReach& reach, const GameField& field, const Setup& setup, const InHand& hand,
                      int64_t spawn, int wide, int64_t held, bool twins, const Lates& lates, RivalNow& out,
                      bool details = true) {
    if (hand.at < 0 || !reach.board(field, setup)) return false;
    uint32_t gone = reach.checks(hand, out.check);
    std::array<int, PLACEMENTS> fast;
    if (setup.dropSeat >= 0) {
        for (int id = 0; id < PLACEMENTS; ++id) {
            const Way way = seatWay(field, id, setup, setup.dropSeat);
            fast[id] = way.check;
            if (way.check > 0)
                out.check[id] = spawn + notBefore(way, spawn, std::max(hand.at, held)).check;
        }
    }
    const auto first = [&](int id) { return setup.dropSeat < 0 ? reach.soonest(id) : fast[id]; };
    if (twins) {
        const uint32_t both = gone & (gone >> (PLACEMENTS / 2));
        gone = both | (both << (PLACEMENTS / 2));
    }
    out.gone = gone;
    // Keep the two-sample exclusion history even between full updates.
    if (!details) return true;
    for (int id = 0; id < PLACEMENTS; ++id) {
        int soonest = first(id);
        int64_t check = out.check[size_t(id)];
        if (!check) {
            out.share[size_t(id)] = 1;
            continue;
        }
        if (const int twin = (id + PLACEMENTS / 2) % PLACEMENTS; twins && out.check[size_t(twin)])
            soonest = std::min(soonest, first(twin)), check = std::min(check, out.check[size_t(twin)]);
        out.share[size_t(id)] = lates.share(int(std::clamp<int64_t>(std::max(check, held + HELD_LAST) - spawn - soonest - wide, 0, Lates::MOST - 1)));
    }
    if (twins)
        for (int id = 0; id < PLACEMENTS / 2; ++id) {
            int64_t &a = out.check[size_t(id)], &b = out.check[size_t(id) + PLACEMENTS / 2];
            if (a && b) a = b = std::min(a, b);
        }
    return true;
}

} // namespace juraic::net::env
