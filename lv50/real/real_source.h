#pragma once
// 部品 A（real/real_world.h）を、実機用の席（real/net_seat.h）の WorldSource へ取り次ぐ。
//
// 使い方：標本ごとに feed(標本, 埋めた印) を呼んでから、席の frame(観測) を呼ぶ（観測は同じ標本から作った物）。
// play/memory/primary_play14.h の標本を使う。
//
// 取り次ぎの決まり
//   setup ：規則は観測の規則（席が毎フレーム比べる物と同じにする。違うと毎フレーム作り直して木が消える）。
//           時計は木の時計（quickDownDrag = 0：道の表の時計。次の組まで NEXT。着地の残りの下限は世界の側と同じ1F）。通信戦の形は観測の時計のまま。
//   world ：RealWorld::now() を写し、組の列は呼ぶ側の pairs に写す。規則・時計の指し先は渡された setup に付け替える。
//           観測が先（入力の遅れの分だけ先の姿）の時は、そのフレームまで進める。
//   rival ：world() で控えた「相手の組が出た瞬間の姿」を付ける（相手が空中の時だけ）。
//   fed   ：標本の数と、最後の標本の自席の時計。
//   broken：自席の組が出るたびに観測の値で直した数が増える事が BROKEN_PAIRS 組続いたら真（局が変われば下りる）。
#include "real/net_seat.h"
#include "real/real_world.h"

namespace juraic::net::real {

struct SourceStats {
    int64_t feeds = 0, made = 0, worlds = 0, refused = 0, advanced = 0;
    int64_t rulesDiff = 0, timingDiff = 0; // world() に渡された setup が RealWorld の物と違う回数
    int64_t rivals = 0, rivalsKnown = 0, brokenTimes = 0, pairSpawns = 0, rebuiltPairs = 0;
};

class RealSource : public seat::WorldSource {
public:
    static constexpr int BROKEN_PAIRS = 3;

    explicit RealSource(int me, bool cancel = true, bool lobby = true, int next = RealWorld::NEXT) : real_(me, cancel, lobby, next), next_(next) {}

    Step feed(const PrimarySample14& s, bool made = false) {
        const Step step = real_.feed(s, made);
        if (made) {
            ++stats.made;
            return step;
        }
        ++stats.feeds;
        if (step.began) streak_ = 0, rebuilt_ = 0, broken_ = false;
        if ((step.spawned >> real_.me() & 1) && real_.ready()) {
            const int rebuilt = real_.now().rebuilt();
            ++stats.pairSpawns;
            if (rebuilt > rebuilt_) {
                ++stats.rebuiltPairs;
                if (++streak_ >= BROKEN_PAIRS && !broken_) broken_ = true, ++stats.brokenTimes;
            } else
                streak_ = 0;
            rebuilt_ = rebuilt;
        }
        return step;
    }
    RealWorld& realWorld() { return real_; }
    const RealWorld& realWorld() const { return real_; }

    void startRound(int seat, uint64_t) override {
        wrongSeat_ = seat != real_.me();
        rivalAt_ = -1;
    }
    Setup setup(const ai::Observation& o) override {
        Timing t = o.timing;
        t.quickDownDrag = 0, t.nextFrames = next_, t.lockWait = 1;
        return Setup::of(o.rules, t);
    }
    bool world(const ai::Observation& o, const Setup& setup, std::vector<Pair>& pairs, World& out) override {
        if (wrongSeat_ || o.me != real_.me() || !real_.ready()) return ++stats.refused, false;
        Sim s = real_.now();
        if (s.w.d.state != RoundState::Playing) return ++stats.refused, false;
        const Setup& mine = real_.setup();
        if (mine.rules.palette != setup.rules.palette || mine.rules.cancel != setup.rules.cancel || mine.rules.marginSeconds != setup.rules.marginSeconds) ++stats.rulesDiff;
        if (!(mine.timing == setup.timing)) ++stats.timingDiff;
        pairs.assign(real_.pairs(), real_.pairs() + real_.knownPairs());
        out = s.w;
        out.seen = pairs.data();
        out.setup = &setup;
        out.d.rules = &setup.rules, out.d.timing = &setup.timing;
        if (o.frame > out.d.frame) advanceUntil(out, o.frame), ++stats.advanced;
        rival_ = s.rival, rivalAt_ = s.rivalAt;
        rival_.setup = &setup, rival_.pub.rules = &setup.rules, rival_.pub.timing = &setup.timing;
        ++stats.worlds;
        return true;
    }
    void rival(Root& root) override {
        const ai::DuelPlayer& q = root.world.d.player[1 - root.seat];
        if (q.phase != ai::DuelPhase::Control || q.spawnFrame == root.world.d.frame - 1) return;
        root.rivalInAir = true;
        root.rivalKnown = rivalAt_ >= 0 && rivalAt_ == q.spawnFrame;
        ++stats.rivals;
        if (root.rivalKnown) root.rivalView = rival_, ++stats.rivalsKnown;
    }
    bool broken() const override { return broken_; }
    Fed fed() const override { return {stats.feeds, real_.tick(real_.me())}; }

    SourceStats stats;

private:
    RealWorld real_;
    int next_;
    int streak_ = 0, rebuilt_ = 0;
    bool broken_ = false, wrongSeat_ = false;
    View rival_;
    int64_t rivalAt_ = -1;
};

} // namespace juraic::net::real
