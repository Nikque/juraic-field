#pragma once
// 部品 A（real/real_world.h）を、実機用の席（real/net_seat.h）の WorldSource へ取り次ぐ。
//
// 使い方：標本ごとに feed(標本, 埋めた印) を呼んでから、席の frame(観測) を呼ぶ（観測は同じ標本から作った物）。
// play/memory/primary_play14.h の標本を使う。
//
// 取り次ぎの決まり
//   setup ：規則は観測の規則（席が毎フレーム比べる物と同じにする。違うと毎フレーム作り直して木が消える）。
//           時計は木の時計（次の組まで NEXT。着地の残りの下限は世界の側と同じ1F）。通信戦の形は観測の時計のまま。
//   world ：RealWorld::now() を写し、組の列は呼ぶ側の pairs に写す。規則・時計の指し先は渡された setup に付け替える。
//           観測が先（入力の遅れの分だけ先の姿）の時は、そのフレームまで進める。
//   rival ：「相手の組が出た瞬間の姿」と、相手の組が最後に見えていたのが何フレーム前か（相手の時計の遅れ＋入力の遅れ）を付ける（相手が空中の時だけ）。
//   fed   ：標本の数と、最後の標本の自席の時計。
//   broken：自席の組が出るたびに観測の値で直した数が増える事が BROKEN_PAIRS 組続いたら真（局が変われば下りる）。
#include "real/net_seat.h"
#include "real/real_world.h"
#include <memory>
#include <new>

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
        shownAt_ = -1, air_.pair = -1;
        gonePair_ = -1, goneAt_ = -1, prevGone_ = confirmedGone_ = 0;
    }
    Setup setup(const ai::Observation& o) override {
        Timing t = o.timing;
        t.nextFrames = next_, t.lockWait = 1;
        return Setup::of(o.rules, t);
    }
    bool farReady() const override { return real_.farReady(); }
    bool farWanted() const override { return real_.listedOn(); }
    bool showFar(const ai::Observation& o) const override {
        const int first = o.self().nextPair - int(o.self().phase == Phase::Control);
        return farReady() && first >= 0 && real_.knownPairs() >= first + BAND;
    }
    void watch(const ai::Observation& o, const Setup&) override { shownAt_ = o.frame; }
    bool world(const ai::Observation& o, const Setup& setup, std::vector<Pair>& pairs, World& out) override {
        shownAt_ = o.frame;
        if (wrongSeat_ || o.me != real_.me() || !real_.ready()) return ++stats.refused, false;
        const Sim s = real_.now();
        if (s.w.d.state != RoundState::Playing) return ++stats.refused, false;
        const Setup& mine = real_.setup();
        if (mine.rules.palette != setup.rules.palette || mine.rules.cancel != setup.rules.cancel || mine.rules.marginSeconds != setup.rules.marginSeconds) ++stats.rulesDiff;
        if (!(mine.timing == setup.timing)) ++stats.timingDiff;
        pairs.assign(real_.pairs(), real_.pairs() + real_.knownPairs());
        out = s.w;
        out.seen = pairs.data();
        out.setup = &setup;
        out.d.rules = &setup.rules, out.d.timing = &setup.timing;
        if (windowOnly) {
            out.known = std::min(out.known, windowKnown(out.d)), out.beyond = false;
            out.d.nextGarbageOrder = {}, out.d.columns = {};
            out.order[0].reset(), out.order[1].reset();
        } else for (int i = 0; i < 2; ++i)
            if ((out.order[i] = real_.comingOrder(out, i, &out.d.columns[size_t(i)]))) out.d.nextGarbageOrder[size_t(i)] = out.order[i];
        if (o.frame >= out.d.frame) {
            // 標本より先の観測で、もう置いてある組：その組が手にある所で置いてから進める（進めた後に置くと、確かめが後ろへずれる）。
            const auto put = [&] {
                const ai::DuelPlayer& p = out.d.player[o.me];
                if (p.phase != ai::DuelPhase::Control || p.nextPair - 1 != placed.pair) return;
                const Way table = wayOf(p.field, placed.id, setup), way = placed.since(p.spawnFrame, p.scoring.score);
                if (table.check > 0) putWay(out, o.me, placed.id, env::notBefore(way.check > 0 ? way : table, p.spawnFrame, out.d.frame - 1));
            };
            stats.advanced += o.frame > out.d.frame;
            for (put(); o.frame > out.d.frame && out.d.state == RoundState::Playing; put())
                advanceObserved(out, o.me, o.frame);
        }
        ++stats.worlds;
        return true;
    }
    void rival(Root& root) override {
        World& w = root.world;
        const Sim s = real_.lead(w); // （組が出る所まで進める間に、相手の次の組が出た時も、出たフレームの幅を落とさない）
        const ai::DuelPlayer& q = w.d.player[1 - root.seat];
        air_.pair = -1;
        if (q.phase != ai::DuelPhase::Control) return;
        const int64_t now = w.d.frame - 1, at = shownAt();
        const int behind = int(std::clamp<int64_t>(std::min(now, at) - real_.heldAt(q.nextPair - 1) + (now > at), -600, 600));
        air_ = {q.nextPair - 1, q.spawnFrame, s.wide, now - behind, s.lates, q.field, *w.setup};
        if (q.spawnFrame == now) {
            if (RivalNow rn; rivalNow(rn)) root.rivalNow = rn;
            return;
        }
        root.rivalInAir = true;
        root.rivalKnown = s.rivalAt >= 0 && s.rivalAt == q.spawnFrame;
        ++stats.rivals;
        if (root.rivalKnown) {
            View& v = root.rivalView = s.rival;
            v.setup = w.setup, v.pub.rules = w.d.rules, v.pub.timing = w.d.timing;
            if (windowOnly) v.order.reset(), v.opOrder.reset(), v.pub.columns = {};
            ++stats.rivalsKnown;
        }
        root.rivalDelay = s.delay(), root.rivalPairs = s.lateCount;
        real_.sight(root, at);
        air_.held = now - root.rivalBehind;
        if (RivalNow rn; rivalNow(rn)) root.rivalNow = rn;
    }
    // 「相手の入力の読み取り」が入の時：相手の空中の組の、いま見えている姿から分かる事。
    bool rivalPresent() override {
        RivalNow now;
        return readAir(now, false);
    }
    bool rivalNow(RivalNow& now) override { return readAir(now, true); }
    bool readAir(RivalNow& now, bool details) {
        const int him = 1 - real_.me();
        if (air_.pair < 0 || play::realgame::primaryInputSeat14.load(std::memory_order_relaxed) != him)
            return gonePair_ = -1, goneAt_ = -1, prevGone_ = confirmedGone_ = 0, false;
        env::InHand hand;
        const GameField* field = real_.rivalHand(air_.pair, hand);
        // （局の途中から入った直後など、組の色がまだ分からない間は、ぞろ目かもしれないと見て、片方の向きだけを外さない）
        const bool twins = air_.pair >= real_.knownPairs() || real_.pairs()[air_.pair].axis == real_.pairs()[air_.pair].child;
        const auto read = [&] {
            if (!field || !(*field == air_.field) || hand.at < 0) return false;
            if (!reach_) reach_.reset(new (std::nothrow) env::RivalReach);
            const auto check = [&](env::RivalReach& r) {
                return env::readRival(r, *field, air_.setup, hand, air_.spawn, air_.wide, air_.held,
                                      twins, air_.lates, now, details);
            };
            if (reach_) return check(*reach_);
            env::RivalReach temporary;
            return check(temporary);
        };
        if (!read())
            return gonePair_ = -1, goneAt_ = -1, prevGone_ = confirmedGone_ = 0, false;
        // 1標本の読み違いで本当の手を消さないため、続いた2標本で届かない置き先だけを外す。
        if (gonePair_ != air_.pair) {
            gonePair_ = air_.pair, goneAt_ = hand.at, prevGone_ = now.gone, confirmedGone_ = 0;
        } else if (hand.at != goneAt_) {
            confirmedGone_ = prevGone_ & now.gone;
            prevGone_ = now.gone, goneAt_ = hand.at;
        }
        now.gone = confirmedGone_;
        return true;
    }
    int behind() const override {
        const int other = 1 - real_.me();
        return real_.holding(other) ? int(std::clamp<int64_t>(shownAt() - real_.tick(other), 0, 600)) : 0;
    }
    bool broken() const override { return broken_; }
    int sureAbove(const ai::Observation&) const override { return real_.sureAbove(); }
    uint32_t forgot() const override { return real_.forgot(); }
    uint32_t orderFound() const override { return real_.orderFound(); }
    Fed fed() const override { return {stats.feeds, real_.tick(real_.me())}; }

    SourceStats stats;

private:
    // 席がいま見ているフレーム（標本の抜けを後から埋めたフレームでは、届いている標本の方が新しい）。
    int64_t shownAt() const { return std::max(shownAt_, real_.tick(real_.me())); }

    RealWorld real_;
    int next_;
    int streak_ = 0, rebuilt_ = 0;
    bool broken_ = false, wrongSeat_ = false;
    int64_t shownAt_ = -1; // 最後に渡された観測のフレーム
    // 最後に作った根の、相手の空中の組（-1：空中でない）（rivalNow だけが使う）
    struct Air {
        int pair = -1;
        int64_t spawn = 0;
        int wide = 0;
        int64_t held = 0; // 根の、相手の組が最後に手元に見えているフレーム
        env::Lates lates;
        GameField field;
        Setup setup;
    } air_;
    std::unique_ptr<env::RivalReach> reach_;
    int gonePair_ = -1;
    int64_t goneAt_ = -1;
    uint32_t prevGone_ = 0, confirmedGone_ = 0;
};

} // namespace juraic::net::real
