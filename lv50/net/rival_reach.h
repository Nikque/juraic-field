#pragma once
// 相手の空中の組を、いま見えている姿（列・高さ・向き）から読む部品。実機モードの「相手の入力の読み取り」が入の時だけ使う（切の時は、どこからも呼ばれない）。
//
// 出すのは2つ：
//   確かめ  いまの姿から、それぞれの置き先で手を終えられる一番早いフレーム。見えない物（落下の端数、回転を受けない残りフレーム、横への動きの途中か）は、
//           あり得る中で一番早い物とするので、本当の確かめより遅くは数えない（net/way_search.h の WayBound）。
//   割合    出た瞬間から打った時の確かめ（道の表）より late フレーム遅くないと打てない置き先の、割合の倍率：
//             （1／（late + 1）＋ この局で late フレーム以上遅れた組の数）／（遅れを測れた組の数 + 1）
//           次の1組が late フレーム以上遅れる見込み。まだ1組も測れていなければ 1／（late + 1）、いつも遅く打つ相手なら、その遅さまでは下げない。
// 置き先は1つも外さない。いまの姿から道の無い置き先は、とても遅い置き先になる。
#include "net/search.h"
#include <algorithm>
#include <array>
#include <cstdint>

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

// 相手の手にある組の、最後に見えた姿。
struct InHand {
    PairControl pose; // 列・高さ・向きだけを使う
    int64_t at = -1;  // それを見た標本の時計：フレーム at − 1 まで済んだ姿
    int rested = 0;   // 着地の時計が、長くて何フレーム数え終わっているか（0：動いていない）
    std::optional<uint8_t> input; // この姿までに反映された入力
    bool moved = false; // 同じ組が直前の1フレームに向きを変えず隣の列へ動いた
};

class RivalReach {
public:
    // 盤 field の組を見る。盤と時計が前と同じ間は、作った見積もりを使い回す。偽：使えない（道の表の時刻が正確でない時計）。
    bool board(const GameField& field, const Setup& setup) {
        if (ready_ && field == field_ && timing_ == setup.timing) return usable_;
        ready_ = true, field_ = field, timing_ = setup.timing, usable_ = waysFit(setup);
        route_ = wayClock(setup.timing, setup.rules.speedPercent).route;
        for (int id = 0; id < PLACEMENTS && usable_; ++id) {
            Goal& g = goal_[size_t(id)];
            const Way way = wayOf(field, id, setup);
            if (g.check = way.check; g.check <= 0) continue;
            GameField settled = field;
            const PlaceResult r = juraic::place(settled, placement(id), Pair{GARBAGE, GARBAGE});
            // 着地の動きの終わりから確かめまで。ちぎる手の確かめは固定から数える：組は、横たわったフレームの次のフレームに固定する
            g.rest = r.split ? 1 - route_.landFrames + route_.lockToCheck(r.split, r.lockY) : route_.checkFrames;
            g.least = r.split ? route_.landFrames : 2; // （まだ固定していないので、早くても次のフレームに固定する。ちぎらない手は、着地の残りの1フレームも）
            g.bound.set(field, placement(id), route_, WaySearch::LATEST);
        }
        return usable_;
    }
    // 姿 hand から、置き方 id で手を終えられる一番早い確かめのフレーム（絶対の番号）。0：置けない。
    int64_t check(const InHand& hand, int id, bool* gone = nullptr) const {
        if (gone) *gone = false;
        const Goal& g = goal_[size_t(id)];
        if (g.check <= 0) return 0;
        PairControl p;
        p.x = hand.pose.x, p.y = hand.pose.y, p.upper = hand.pose.upper, p.dir = hand.pose.dir;
        p.gain = HALF_STEP - 1;
        p.owned = hand.rested > 0, p.ownFrames = uint8_t(std::clamp(hand.rested, 0, 255));
        p.quickWindow = 1;
        int left = g.bound(p);
        p.quickWindow = 0;
        for (int k = 0; k <= QUICK; ++k) p.quickLock = uint8_t(k), left = std::min(left, g.bound(p));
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
        return hand.at - 1 + std::max(left, g.least) + g.rest;
    }
    // 出た瞬間から打った時の確かめ（道の表。S からの差）。0：置けない。
    int soonest(int id) const { return goal_[size_t(id)].check; }

private:
    static constexpr int QUICK = 7; // 回転を受けない残りフレームの、一番長い物
    struct Goal {
        int check = 0, rest = 0, least = 0;
        WayBound bound;
    };
    std::array<Goal, PLACEMENTS> goal_;
    GameField field_;
    Timing timing_, route_;
    bool ready_ = false, usable_ = false;
};

// 相手の組の、置き方ごとの確かめと割合。spawn は出たフレーム（幅がある時は、一番早い方）、wide はその幅、twins はぞろ目（同じ盤になる2つの向きは、早い方で数える）。
// held：根の相手の組が、最後に手元に見えているフレーム（先へ進めた根では、姿を見た時より後）。割合の遅れは、姿からの確かめと、held まで固定していない時の確かめの、
// 遅い方で数える。
// 偽：使えない。
inline bool readRival(RivalReach& reach, const GameField& field, const Setup& setup, const InHand& hand, int64_t spawn, int wide, int64_t held, bool twins, const Lates& lates, RivalNow& out) {
    if (hand.at < 0 || !reach.board(field, setup)) return false;
    uint32_t gone = 0;
    for (int id = 0; id < PLACEMENTS; ++id) {
        bool miss = false;
        out.check[size_t(id)] = reach.check(hand, id, &miss);
        if (miss) gone |= 1u << id;
    }
    if (twins) {
        const uint32_t both = gone & (gone >> (PLACEMENTS / 2));
        gone = both | (both << (PLACEMENTS / 2));
    }
    out.gone = gone;
    for (int id = 0; id < PLACEMENTS; ++id) {
        int soonest = reach.soonest(id);
        int64_t check = out.check[size_t(id)];
        if (!check) {
            out.share[size_t(id)] = 1;
            continue;
        }
        if (const int twin = (id + PLACEMENTS / 2) % PLACEMENTS; twins && out.check[size_t(twin)]) soonest = std::min(soonest, reach.soonest(twin)), check = std::min(check, out.check[size_t(twin)]);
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
