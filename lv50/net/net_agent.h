#pragma once
// つなぎ：Observation → World → Search → 置き方の番号。ai::PlacementAgent の子。
//
// 名前：net:<評価器>[,ponder=0][,pframe=0][,pskip=9][,pcap=20000][,deadline=0][,sims=512][,batch=8][,c=1.5][,fpu=0.25][,plies=128][,bits=16][,window=1][,shake=0.5][,temp=1][,draws=0][,fan=0][,final=0][,lcb=1.96][,shrink=0][,states=4000]
//            [,beam=0][,ans=0][,amin=6][,tau=0.05][,bwait=1][,bthreads=1][,bknown=8]（net/beam.h。ビームの手を根の方策に混ぜる割合）
//   評価器：dummy／dummy-uniform／snet=<重み.bin>／lnet=<重み.lbin>／remote=<名前>。window 〜 shrink は net/search_impl.h の tree::Extra
//   pool:<スレッド数>:<評価器> で、葉の特徴づくりと推論をスレッドに分ける（net/pool_eval.h。答えは変わらない）。
//   threads=N：1つの木を N 本で同時に読む（SearchParams::threads。答えは毎回同じとは限らない。pool: とは一緒に使わない）。
//   deadline=ミリ秒：1回の decide の締め切り。ponder=1：裏のスレッドで考え続ける（net/ponder.h）。pcap：1つの根に足す上限。
//   pframe=N（ponder の代わり。0：切）：裏のスレッドを作らず、毎フレーム同じスレッドで N 回足す。手を決めたフレームの後の
//   pskip フレームは足さない。時計を使わないので、結果は種と設定だけで決まる（deadline=0 の時）。
//
// 規則はキャンセル有りだけ（道の表がその時計の物）。入力は Ex と同じ「固定まで最速」。
// 出る瞬間の道は、道の表の操作の列をそのまま打つ。空中の引き直しだけ、4,000手順までの探索（Ex の対戦器の既定は 50,000）。表に無い盤は net/world_impl.h の openWay。
// ぞろ目の向きの入れ替え（exFlip）は使わない（同じ盤になる2つの置き方は、木が早い方だけを手に持つ）。
//
// 毎回、前の決定で予測した「固定のフレームと盤・次の出現のフレームと盤」を実際の観測と比べて数える。
#include "ai/agents.h"
#include "net/beam.h"
#include "net/rail.h"
#include "net/dummy.h"
#include "net/ponder.h"
#include "net/pool_eval.h"
#include "net/search.h"
#if __has_include("net/snet.h")
#include "net/snet.h"
#define LV50_HAVE_SNET 1
#endif
#if __has_include("net/lnet.h")
#include "net/lnet.h"
#define LV50_HAVE_LNET 1
#endif
#if __has_include("net/remote.h")
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "net/remote.h"
#define LV50_HAVE_REMOTE 1
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <thread>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace juraic::net {

// ---- 数え物（全部の NetAgent の合計） ----------------------------------------------------------------------------

struct AgentStats {
    std::atomic<int64_t> decisions{0}, noAnswer{0}, errors{0}, inAirChoose{0}, rivalInAir{0}, rivalUnknown{0}, together{0};
    std::atomic<int64_t> roundOver{0}; // この席の組が出る前に局が終わる決定（相手が同じフレームに窒息した。答えは要らない）
    std::atomic<int64_t> floating{0}, noWay{0}; // 自分の盤に浮いた駒がある決定、うち選んだ手に本当は道が無く、別の手にした物
    // 予測との比べ：[0] 比べた数、[1] 違った数
    std::atomic<int64_t> lockFrame[2]{}, lockBoard[2]{}, spawnFrame[2]{}, spawnBoard[2]{}; // 相手の新しい連鎖が無い手
    std::atomic<int64_t> attackedFrame[2]{}, attackedBoard[2]{};                           // 相手の新しい連鎖があった手（違ってよい）
    std::atomic<int64_t> randomColumns[2]{};                                               // 端数のおじゃまの手：比べた数、どの列の並びでも合わない数
    std::atomic<int64_t> micros{0}, maxMicros{0}, sims{0};
    std::atomic<int64_t> slow{0}, slowFirst{0}, slowTop{0}; // 50ミリ秒を超えた手、うち局の最初の手
    std::atomic<int> printed{0};
    // 時間（1手の時間の分布、締め切りで切った手）
    std::atomic<int64_t> over16{0}, over180{0}, cut{0};
    std::atomic<int64_t> styled{0}, styleTurned{0}, styleHeld{0}; // 打ち方の札が「組む」の決定、札を替えた決定、攻防なので比べなかった決定
    // 決めた瞬間に根へ残っていた訪問（carried）：0、1〜31、32〜127、128〜511、512以上
    std::atomic<int64_t> carried{0}, carriedBins[5]{};
    // 常時思考：裏で頼んだ試行、根の入れ替え、裏の例外、考えていたのに当たらなかった決定（carried が0）
    std::atomic<int64_t> ponderSims{0}, ponderPosts{0}, ponderErrors{0}, ponderDecisions{0}, ponderMissed{0};
};
inline AgentStats agentStats;

// ---- 実際の時計に合わせる（試し用） ----------------------------------------------------------------------------
// realtime：席0のつなぎが、毎フレーム「局の始め ＋ フレーム×1/60秒」まで待つ。間に合わないフレームは遅れとして数え、待たずに進む。
struct Pacer {
    bool on = false;
    std::chrono::steady_clock::time_point start;
    int64_t base = -1, last = -1, frames = 0, late = 0, maxLateMicros = 0;
#if defined(_WIN32)
    HANDLE timer = nullptr;
#endif
    void sleepUntil(std::chrono::steady_clock::time_point at) {
#if defined(_WIN32)
        if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(at - std::chrono::steady_clock::now()).count();
        if (timer && ns > 0) {
            LARGE_INTEGER due;
            due.QuadPart = -(ns / 100);
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(timer, INFINITE);
                return;
            }
        }
#endif
        std::this_thread::sleep_until(at);
    }
    void wait(int64_t frame) {
        const auto now = std::chrono::steady_clock::now();
        if (base < 0 || frame <= last) start = now, base = frame; // 局の始め
        last = frame;
        const auto target = start + std::chrono::nanoseconds((frame - base) * 1000000000LL / 60);
        ++frames;
        if (now < target) return sleepUntil(target);
        const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(now - target).count();
        if (us > 1000) ++late;
        maxLateMicros = std::max(maxLateMicros, us);
    }
};
inline Pacer pacer; // （--threads 1 の時だけ使う）

inline void printAgentStats() {
    AgentStats& s = agentStats;
    const long long n = s.decisions.load();
    const auto pair = [](const char* name, std::atomic<int64_t> (&v)[2]) {
        std::printf("  %s：比べ %lld、違い %lld\n", name, (long long)v[0].load(), (long long)v[1].load());
    };
    std::printf("NetAgent の数え物\n  決定 %lld、欠答 %lld、例外 %lld、空中で選び直し %lld、組が出る前に局が終わる（答えは要らない） %lld\n", n, (long long)s.noAnswer.load(),
                (long long)s.errors.load(), (long long)s.inAirChoose.load(), (long long)s.roundOver.load());
    std::printf("  根：相手が操作中 %lld（出た瞬間の姿が無い %lld）、同時の出現 %lld、浮いた駒のある盤 %lld（道が無く手を替えた %lld）\n", (long long)s.rivalInAir.load(),
                (long long)s.rivalUnknown.load(), (long long)s.together.load(), (long long)s.floating.load(), (long long)s.noWay.load());
    pair("固定のフレーム", s.lockFrame);
    pair("固定の後の盤", s.lockBoard);
    pair("次の出現のフレーム", s.spawnFrame);
    pair("次の出現の盤", s.spawnBoard);
    pair("（相手の新しい連鎖あり）次の出現のフレーム", s.attackedFrame);
    pair("（相手の新しい連鎖あり）次の出現の盤", s.attackedBoard);
    pair("端数のおじゃまの手（違い＝どの列の並びでも合わない）", s.randomColumns);
    std::printf("  1手の時間：平均 %.1f ミリ秒、最大 %.1f ミリ秒、試行の平均 %.0f\n", n ? s.micros.load() / 1000.0 / n : 0.0, s.maxMicros.load() / 1000.0,
                n ? double(s.sims.load()) / n : 0.0);
    std::printf("  16.7ミリ秒を超えた手 %lld、180ミリ秒を超えた手 %lld、締め切りで試行を切った手 %lld\n", (long long)s.over16.load(), (long long)s.over180.load(), (long long)s.cut.load());
    std::printf("  決めた瞬間に根へ残っていた訪問：平均 %.0f、0＝%lld、1〜31＝%lld、32〜127＝%lld、128〜511＝%lld、512以上＝%lld\n", n ? double(s.carried.load()) / n : 0.0,
                (long long)s.carriedBins[0].load(), (long long)s.carriedBins[1].load(), (long long)s.carriedBins[2].load(), (long long)s.carriedBins[3].load(), (long long)s.carriedBins[4].load());
    if (s.ponderPosts.load())
        std::printf("  常時思考：根の入れ替え %lld、裏で足した試行 %lld、裏の例外 %lld、考えていた決定 %lld のうち残った訪問が0（予測と実際が違い捨てた） %lld\n",
                    (long long)s.ponderPosts.load(), (long long)s.ponderSims.load(), (long long)s.ponderErrors.load(), (long long)s.ponderDecisions.load(), (long long)s.ponderMissed.load());
    if (const long long z = s.styled.load(), k = s.styleTurned.load(); z || k)
        std::printf("  打ち方の札：「組む」の決定 %lld、替えた %lld、攻防で比べなかった %lld\n", z, k, (long long)s.styleHeld.load());
    if (pacer.on)
        std::printf("  実時間（60F/秒）：%lld フレーム、1ミリ秒を超えて遅れたフレーム %lld、最大の遅れ %.1f ミリ秒\n", (long long)pacer.frames, (long long)pacer.late, pacer.maxLateMicros / 1000.0);
    if (const long long m = beam::counts.quiet + beam::counts.answer)
        std::printf("  ビームの候補：静か %lld、返し %lld、使い回し %lld、1回 平均 %.0f ミリ秒・最大 %.0f\n", (long long)beam::counts.quiet, (long long)beam::counts.answer, (long long)beam::counts.reused,
                    beam::counts.micros / 1000.0 / double(m), beam::counts.maxMicros / 1000.0);
    if (const long long m = beam::counts.arrived + beam::counts.dropped)
        std::printf("  　裏で読んだ物（bwait=0）：混ぜた根 %lld、始める前に替わった %lld\n", m - (long long)beam::counts.dropped, (long long)beam::counts.dropped);
    std::printf("  50ミリ秒を超えた手 %lld（うち局の最初の手 %lld、自分の盤の14段目に駒がある手 %lld）\n", (long long)s.slow.load(), (long long)s.slowFirst.load(), (long long)s.slowTop.load());
}

struct NetConfig {
    std::shared_ptr<Evaluator> evaluator;
    SearchParams params;
    tree::Extra extra;
    beam::Mix mix;
    rail::Config rails;
    int states = ai::FASTEST_READ_STATES;
    bool ponder = false;
    int ponderCap = 20000;
    int perFrame = 0, skipFrames = 9;
};

class NetAgent : public ai::PlacementAgent {
public:
    explicit NetAgent(const NetConfig& config) : config_(config), search_(*config.evaluator, (tree::extra = beam::attach(config.extra, config.mix), config.params)) {
        guide_ = tree::extra.guide;
        // （対戦器の configureRoutes は、ordinaryFastest の席の最速の道を残す）
        fastestWays = ordinaryFastest = true;
        fastestStates = config.states;
        ahead = 1;
        if (config.perFrame > 0) framed_ = std::make_unique<FramePonder>(search_, config.ponderCap);
        else if (config.ponder) ponder_ = std::make_unique<Ponder>(search_, config.ponderCap);
    }
    ~NetAgent() override {
        finish();
        if (ponder_) collect();
    }

    void startRound(int seat, uint64_t seed) override {
        PlacementAgent::startRound(seat, seed);
        std::unique_ptr<Ponder::Hold> hold;
        if (ponder_) {
            collect();
            hold = std::make_unique<Ponder::Hold>(*ponder_);
            hold->drop();
        }
        if (framed_) framed_->drop(), skip_ = 0, decided_ = false;
        me_ = seat, seed_ = seed;
        chosen_ = chosenPair_ = -1, signature_ = 0;
        setup_.reset();
        search_.clear();
        search_.params = config_.params;
        search_.params.seed = seed;
        for (Seat& s : seats_) s = Seat{};
        rivalViewAt_ = -1, late_ = {};
        predicted_ = Predicted{};
    }

    uint8_t frame(const ai::Observation& o) override {
        if (pacer.on && o.me == 0) pacer.wait(o.frame);
        prepare(o);
        watch(o);
        const uint8_t buttons = PlacementAgent::frame(o);
        if (ponder_ || framed_) aim(o);
        if (framed_) thinkFrame();
        return buttons;
    }

protected:
    int choose(const ai::Observation& o, Pair pair, unsigned legal) override {
        const auto begin = std::chrono::steady_clock::now();
        const int me = o.me;
        ++agentStats.decisions;
        if (o.ownAir) ++agentStats.inAirChoose;
        int id = -1;
        World w = worldOf(o, seen_);
        int bits = 0;
        while (w.d.state == RoundState::Playing && !(bits >> me & 1)) {
            bits = advance(w);
            if (!bits) break;
        }
        if (bits >> me & 1) {
            showWindowTo(w, int(seen_.size()));
            Root root = rootOf(w, me);
            const ai::DuelPlayer& q = w.d.player[1 - me];
            if (q.phase == ai::DuelPhase::Control) {
                if (!root.rivalInAir) ++agentStats.together;
                else {
                    ++agentStats.rivalInAir;
                    if (!root.rivalKnown) ++agentStats.rivalUnknown;
                }
            }
            // （常時思考の時は、木を借りてから「いまの根」で決める。答えは裏のスレッドから受け取らない）
            std::unique_ptr<Ponder::Hold> hold;
            if (ponder_) hold = std::make_unique<Ponder::Hold>(*ponder_);
            try {
                const Decision d = search_.decide(root);
                agentStats.sims += d.simulations;
                agentStats.carried += d.carried;
                agentStats.styled += d.style, agentStats.styleTurned += d.styleTurned, agentStats.styleHeld += d.styleHeld;
                ++agentStats.carriedBins[d.carried <= 0 ? 0 : d.carried < 32 ? 1 : d.carried < 128 ? 2 : d.carried < 512 ? 3 : 4];
                if ((hold || framed_) && signature_) {
                    ++agentStats.ponderDecisions;
                    if (d.carried <= 0) ++agentStats.ponderMissed;
                }
                if (config_.extra.deadline > 0 && d.simulations < search_.params.simulations) ++agentStats.cut;
                id = reachable(w.d.player[me].field, d, legal);
            } catch (const std::exception& e) {
                ++agentStats.errors;
                std::fprintf(stderr, "NetAgent：%s\n", e.what());
                search_.clear(); // （壊れた答えの混じった木を使い続けない）
            }
        }
        if (id < 0 || id >= PLACEMENTS || !(legal >> id & 1)) {
            if (w.d.state != RoundState::Playing) {
                ++agentStats.roundOver;
            } else {
                ++agentStats.noAnswer;
                std::fprintf(stderr, "NetAgent：欠答（frame %lld、id %d）\n", (long long)o.frame, id);
            }
            for (id = 0; id < PLACEMENTS - 1 && !(legal >> id & 1); ++id) {}
        }
        decided_ = true;
        chosen_ = id, chosenPair_ = o.self().phase == Phase::Control ? o.self().nextPair - 1 : o.self().nextPair;
        if (bits >> me & 1) predict(o, w, id);
        const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin).count();
        agentStats.micros += us;
        for (int64_t m = agentStats.maxMicros.load(); us > m && !agentStats.maxMicros.compare_exchange_weak(m, us);) {}
        if (us > 16667) ++agentStats.over16;
        if (us > 180000) ++agentStats.over180;
        if (us > 50000) {
            ++agentStats.slow;
            if (o.self().moves == 0) ++agentStats.slowFirst;
            for (const Cell c : o.self().field.row14)
                if (c != EMPTY) {
                    ++agentStats.slowTop;
                    break;
                }
        }
        (void)pair;
        return id;
    }

private:
    struct Seat {
        int nextPair = -1, moves = 0;
        int64_t spawn = -1; // いまの組の S
        int spawnScore = 0; // その組が出る前の点
        int lastScore = 0;  // 前のフレームの観測の点
        bool seen = false;
    };
    struct Predicted {
        bool lock = false, spawn = false;
        int moves = 0, nextPair = 0; // この手の前の手数・次の組の番号
        int64_t lockAt = 0, spawnAt = 0;
        GameField locked, atSpawn;
        bool randomColumns = false, attacked = false;
        int opMoves = 0; // 決定の時の相手の手数
        World afterPut; // 端数の列が乱数の手の、確かめ直し用
    };

    void prepare(const ai::Observation& o) {
        if (setup_) return;
        static std::once_flag once;
        static std::string error;
        static bool loaded = false;
        std::call_once(once, [] { loaded = loadWays({}, error); });
        const auto refuse = [](const char* why) {
            std::fprintf(stderr, "NetAgent は動けない：%s\n", why);
            std::exit(2);
        };
        if (!loaded) refuse(error.c_str());
        if (!o.rules.cancel) refuse("キャンセルなしの規則（道の表が合わない）。--set cancel=1 を付ける");
        if (o.players != 2 || o.ownTsumo) refuse("2人で同じツモ列の対局だけ");
        setup_ = std::make_unique<Setup>(Setup::of(o.rules, o.timing));
        if (!waysFit(*setup_)) refuse("この規則と時計には道の表が合わない");
    }

    // 観測から World を作る。pairs は World より長く持つ写し。
    World worldOf(const ai::Observation& o, std::vector<Pair>& pairs) const {
        pairs = o.tsumo.pairs;
        InAir air[2];
        for (int i = 0; i < 2; ++i)
            if (o.player[i].phase == Phase::Control && seats_[i].spawn >= 0)
                air[i] = {seats_[i].spawn, o.player[i].scoring.score - seats_[i].spawnScore};
        uint64_t s = seed_ * 0x9E3779B97F4A7C15ull + uint64_t(o.frame) * 2 + uint64_t(o.me);
        const ai::Duel d(o);
        return worldFromDuel(*setup_, d, pairs.data(), int(pairs.size()), splitmix64(s), air);
    }
    // 席 me から見た根。相手の組が前から空中なら、その出た瞬間の姿（控えがあれば）を添える。
    Root rootOf(const World& w, int me) const {
        Root root;
        root.world = w, root.seat = me;
        const ai::DuelPlayer& q = w.d.player[1 - me];
        if (q.phase == ai::DuelPhase::Control && q.spawnFrame != w.d.frame - 1) {
            root.rivalInAir = true;
            root.rivalKnown = rivalViewAt_ >= 0 && rivalViewAt_ == q.spawnFrame;
            if (root.rivalKnown) root.rivalView = rivalView_;
            root.rivalDelay = late_.most(), root.rivalPairs = late_.pairs();
            root.rivalBehind = int(std::min<int64_t>(0, w.d.frame - 1 - shownAt_));
        }
        return root;
    }

    // 裏で考える根を、観測で分かる出来事（置いた・撃った・降る物が変わった・新しい組が見えた・自分が手を決めた）のたびに入れ替える。
    void aim(const ai::Observation& o) {
        const int me = o.me;
        const Player& p = o.self();
        if (o.state != RoundState::Playing || p.field.dead()) {
            if (framed_) framed_->drop();
            else Ponder::Hold(*ponder_).drop();
            signature_ = 0;
            return;
        }
        // 出現の前のフレームに決めた組は、出てから入れ替える。
        if (p.phase == Phase::Next && chosenPair_ == p.nextPair) return;
        uint64_t sign = 0x9E3779B97F4A7C15ull;
        const auto mix = [&](int64_t v) { sign = (sign ^ uint64_t(v)) * 0x100000001B3ull; };
        for (const Player& q : o.player)
            mix(q.moves), mix(int(q.phase == Phase::Control)), mix(int(q.phase == Phase::Wave)), mix(q.chain.chains), mix(q.incoming.total()), mix(q.field.f.count()), mix(q.nextPair);
        mix(o.tsumo.count()), mix(chosenPair_), mix(chosen_);
        sign |= 1;
        if (sign == signature_) return;
        const bool own = p.phase == Phase::Control;
        if (own && (chosenPair_ != p.nextPair - 1 || chosen_ < 0 || seats_[me].spawn < 0)) return;
        auto job = std::make_unique<Ponder::Job>();
        World w = worldOf(o, job->pairs);
        if (own) { // 決めた手を置いた後の World から読み始める
            const ai::DuelPlayer& d = w.d.player[me];
            if (d.phase != ai::DuelPhase::Control) return;
            const Way way = wayOf(d.field, chosen_, *setup_);
            if (way.check <= 0) return;
            putWay(w, me, chosen_, env::notBefore(way, d.spawnFrame, w.d.frame - 1));
        }
        if (w.d.state != RoundState::Playing) return;
        job->root = rootOf(w, me);
        signature_ = sign;
        ++agentStats.ponderPosts;
        if (framed_) framed_->post(std::move(job));
        else Ponder::Hold(*ponder_).post(std::move(job));
    }
    // pframe：このフレームの分を足す。
    void thinkFrame() {
        if (decided_) decided_ = false, skip_ = config_.skipFrames; // （決めたフレームの後の skip_ 回を休む）
        else if (skip_ > 0) {
            --skip_;
            return;
        }
        const int64_t errors = framed_->counts.errors;
        agentStats.ponderSims += framed_->step(config_.perFrame);
        agentStats.ponderErrors += framed_->counts.errors - errors;
    }
    // 裏のスレッドの数え物を、全体の数え物へ移す。
    void collect() {
        const Ponder::Counts now = Ponder::Hold(*ponder_).counts();
        agentStats.ponderSims += now.sims - counted_.sims;
        agentStats.ponderErrors += now.errors - counted_.errors;
        counted_ = now;
    }

    // （窓に入った組まで。持っている組より先へは伸ばさない）
    static void showWindowTo(World& w, int have) { w.known = std::max(w.known, std::min(have, windowKnown(w.d))); }

    void watch(const ai::Observation& o) {
        const int me = o.me, other = 1 - me;
        for (int i = 0; i < 2; ++i) {
            const Player& p = o.player[i];
            Seat& s = seats_[i];
            if (p.phase == Phase::Control && s.nextPair != p.nextPair) {
                s.nextPair = p.nextPair;
                s.spawn = o.frame - 1;
                s.spawnScore = s.seen ? s.lastScore : p.scoring.score;
            }
            // 自分の組がこのフレームに出る（次の決定の予測で上書きする前に比べる）
            if (i == me && p.phase == Phase::Next && p.wait == 1 && !p.field.dead()) compareSpawn(o);
            if (i == me && p.moves != s.moves) compareLock(o);
            s.moves = p.moves;
            s.lastScore = p.scoring.score;
            s.seen = true;
        }
        late_.see(o, other, *setup_), shownAt_ = o.frame;
        // 相手の新しい手の連鎖（予測に入っていない物）
        const Player& q = o.player[other];
        if (predicted_.spawn && q.moves > predicted_.opMoves && (q.phase == Phase::Wave || q.chain.chains > 0)) predicted_.attacked = true;
        // 相手の組がこのフレームに出る：その時の相手から見える姿を控える。
        if (q.phase == Phase::Next && q.wait == 1 && !q.field.dead() && o.tsumo.known(q.nextPair)) {
            std::vector<Pair> pairs;
            World w = worldOf(o, pairs);
            int bits = 0;
            while (w.d.state == RoundState::Playing && !(bits >> other & 1)) {
                bits = advance(w);
                if (!bits) break;
            }
            if ((bits >> other & 1) && w.d.frame - 1 == o.frame) {
                showWindowTo(w, int(pairs.size()));
                rivalView_ = view(w, other);
                rivalViewAt_ = o.frame;
            }
        }
    }

#if JURAIC_NET_SEAT
    // 出る瞬間の組は、道の表の操作の列をそのまま打つ（木の時刻と同じ道）。
    bool sureWayTo(const ai::Observation& o, const PairControl& pose, int id, ai::InputPath& path) override {
        if (o.self().phase != Phase::Control && setup_ && tableWay(o.self().field, id, *setup_, pose, path.buttons)) {
            PairControl p = pose;
            path.softDropRows = 0;
            for (const uint8_t b : path.buttons) path.softDropRows += stepPair(p, o.self().field, b, o.timing, o.rules.speedPercent).dropBonus;
            if (p.locked && p.x == placement(id).x && p.dir == placement(id).dir) return true;
        }
        return PlacementAgent::sureWayTo(o, pose, id, path);
    }
#endif

    // 盤に浮いた駒がある時は、選んだ手に道があるかを確かめる。
    // 無ければ、次に訪問の多い手（同数は番号の小さい方）。どの手にも無ければ、選んだ手のまま。
    int reachable(const GameField& field, const Decision& d, unsigned legal) const {
        if (d.id < 0 || !env::floatingColumns(field)) return d.id;
        ++agentStats.floating;
        const auto open = [&](int id) {
            return env::hasWay(env::wayClock(setup_->timing, setup_->rules.speedPercent), field, id);
        };
        if (open(d.id)) return d.id;
        ++agentStats.noWay;
        for (unsigned left = legal & ~(1u << d.id); left;) {
            int best = std::countr_zero(left);
            for (unsigned rest = left; rest; rest &= rest - 1)
                if (const int id = std::countr_zero(rest); d.move[id].visits > d.move[best].visits) best = id;
            if (open(best)) return best;
            left &= ~(1u << best);
        }
        return d.id;
    }

    void predict(const ai::Observation& o, const World& from, int id) {
        predicted_ = Predicted{};
        const int me = o.me;
        const ai::DuelPlayer& p = from.d.player[me];
        const Way way = wayOf(p.field, id, *setup_);
        if (way.check <= 0) return;
        World w = from;
        predicted_.moves = p.moves, predicted_.nextPair = p.nextPair;
        predicted_.opMoves = o.player[1 - me].moves;
        predicted_.lockAt = p.spawnFrame + way.lock;
        predicted_.locked = p.field;
        juraic::place(predicted_.locked, placement(id), handOf(w, me));
        predicted_.lock = true;
        const int fallen = w.d.player[me].fallen;
        putWay(w, me, id, env::notBefore(way, p.spawnFrame, w.d.frame - 1));
        predicted_.afterPut = w;
        int bits = 0;
        // （相手の組は、出ても置かない＝新しい手を打たない）
        while (w.d.state == RoundState::Playing && !(bits >> me & 1)) {
            bits = w.d.run(w.d.frame + 100000);
            if (!bits) break;
        }
        if (!(bits >> me & 1) || w.d.state != RoundState::Playing) return;
        predicted_.spawn = true;
        predicted_.spawnAt = w.d.player[me].spawnFrame;
        predicted_.atSpawn = w.d.player[me].field;
        const int dropped = w.d.player[me].fallen - fallen;
        predicted_.randomColumns = dropped % W != 0;
        if (guide_ && !predicted_.randomColumns) { // 次の組の候補の読みを、いまから始める（net/beam.h の bwait=0）
            std::unique_ptr<Ponder::Hold> hold;
            if (ponder_) hold = std::make_unique<Ponder::Hold>(*ponder_);
            guide_->early(view(w, me));
        }
    }

    static void count(std::atomic<int64_t> (&c)[2], bool same) {
        ++c[0];
        if (!same) ++c[1];
    }
    void report(const char* what, const ai::Observation& o, int64_t predicted, int64_t actual) const {
        if (agentStats.printed++ < 20)
            std::fprintf(stderr, "ずれ（%s）：席%d frame %lld 手%d 予測 %lld 実際 %lld\n", what, me_, (long long)o.frame, predicted_.moves,
                         (long long)predicted, (long long)actual);
    }

    void compareLock(const ai::Observation& o) {
        const Player& p = o.self();
        if (!predicted_.lock || p.moves != predicted_.moves + 1) return;
        predicted_.lock = false;
        const int64_t at = o.frame - 1;
        count(agentStats.lockFrame, at == predicted_.lockAt);
        if (at != predicted_.lockAt) report("固定のフレーム", o, predicted_.lockAt, at);
        const bool same = p.field == predicted_.locked;
        count(agentStats.lockBoard, same);
        if (!same) report("固定の後の盤", o, predicted_.locked.f.count(), p.field.f.count());
    }

    void compareSpawn(const ai::Observation& o) {
        const Player& p = o.self();
        if (!predicted_.spawn || p.nextPair != predicted_.nextPair) return;
        predicted_.spawn = false;
        const int64_t at = o.frame;
        const bool frame = at == predicted_.spawnAt, board = p.field == predicted_.atSpawn;
        const bool attacked = predicted_.attacked;
        // 端数のおじゃま：降る列は乱数で、盤と次の出現のフレームが列で変わる。列の並びのどれかで両方が一致するかを確かめる。
        if (predicted_.randomColumns && !attacked) {
            count(agentStats.randomColumns, (frame && board) || someColumns(p.field, at));
            return;
        }
        count(attacked ? agentStats.attackedFrame : agentStats.spawnFrame, frame);
        if (!frame && !attacked) report("次の出現のフレーム", o, predicted_.spawnAt, at);
        count(attacked ? agentStats.attackedBoard : agentStats.spawnBoard, board);
        if (!board && !attacked) report("次の出現の盤", o, predicted_.atSpawn.f.count(), p.field.f.count());
    }

    bool someColumns(const GameField& field, int64_t at) const {
        std::array<uint8_t, W> order{};
        for (int i = 0; i < W; ++i) order[size_t(i)] = uint8_t(i);
        do {
            World w = predicted_.afterPut;
            w.d.nextGarbageOrder[size_t(me_)] = order;
            int bits = 0;
            while (w.d.state == RoundState::Playing && !(bits >> me_ & 1)) {
                bits = w.d.run(w.d.frame + 100000);
                if (!bits) break;
            }
            if ((bits >> me_ & 1) && w.d.player[me_].spawnFrame == at && w.d.player[me_].field == field) return true;
        } while (std::next_permutation(order.begin(), order.end()));
        return false;
    }

    NetConfig config_;
    Search search_;
    std::shared_ptr<tree::Guide> guide_; // search_ の物と同じ（ビームの候補。無ければ空）
    std::unique_ptr<Setup> setup_;
    std::vector<Pair> seen_;
    Seat seats_[2];
    View rivalView_;
    int64_t rivalViewAt_ = -1;
    env::Lateness late_;  // 相手の手の遅れ（slack がある設定だけで使う）
    int64_t shownAt_ = 0; // 最後に見た観測のフレーム
    Predicted predicted_;
    int me_ = 0;
    uint64_t seed_ = 0;
    int chosen_ = -1, chosenPair_ = -1;
    uint64_t signature_ = 0; // いまの裏の根の印（0：無し）
    Ponder::Counts counted_;
    std::unique_ptr<FramePonder> framed_; // pframe の時だけ
    bool decided_ = false;                // このフレームに手を決めた
    int skip_ = 0;                        // あと何フレーム考えないか
    std::unique_ptr<Ponder> ponder_; // （最後に置く：壊す時は最初に止まる）
};

// ---- 名前 ---------------------------------------------------------------------------------------------------------

// 評価器の名前が lnet=@ の時に読む重み（名前に入れられない文字のあるフォルダーのため）。
inline std::filesystem::path weightFile;
inline std::shared_ptr<Evaluator> netEvaluator(const std::string& kind, std::string& error) {
    int threads = 0;
    std::string inner;
    const bool pooled = poolName(kind, threads, inner);
    std::shared_ptr<Evaluator> within;
    if (pooled && !(within = netEvaluator(inner, error))) return nullptr; // （鍵の外で先に作る）
    static std::mutex m;
    static std::map<std::string, std::shared_ptr<Evaluator>> made;
    std::lock_guard<std::mutex> lock(m);
    if (const auto at = made.find(kind); at != made.end()) return at->second;
    std::shared_ptr<Evaluator> e;
    if (pooled) e = std::make_shared<PoolEvaluator>(within, threads);
    else if (kind == "dummy") e = std::make_shared<DummyEvaluator>(DummyEvaluator::Policy::Simple);
    else if (kind == "dummy-uniform") e = std::make_shared<DummyEvaluator>(DummyEvaluator::Policy::Uniform);
#ifdef LV50_HAVE_SNET
    else if (kind.rfind("snet=", 0) == 0) {
        auto net = std::make_shared<SNet>();
        if (!net->load(kind.substr(5), error)) return nullptr;
        e = net;
    }
#endif
#ifdef LV50_HAVE_LNET
    else if (kind.rfind("lnet=", 0) == 0) {
        auto net = std::make_shared<LNet>();
        if (!net->load(kind == "lnet=@" ? weightFile : std::filesystem::path(kind.substr(5)), error)) return nullptr;
        e = net;
    }
#endif
#ifdef LV50_HAVE_REMOTE
    else if (kind.rfind("remote=", 0) == 0) {
        try {
            e = std::make_shared<RemoteEvaluator>(kind.substr(7));
        } catch (const std::exception& x) {
            return error = x.what(), nullptr;
        }
    }
#endif
    if (!e) return error = "分からない評価器：" + kind, nullptr;
    return made[kind] = e;
}

inline bool netConfig(const std::string& text, NetConfig& config, std::string& error) {
    size_t at = 0;
    bool first = true;
    while (at <= text.size()) {
        const size_t comma = std::min(text.find(',', at), text.size());
        const std::string part = text.substr(at, comma - at);
        at = comma + 1;
        if (first) {
            first = false;
            if (!(config.evaluator = netEvaluator(part, error))) return false;
            continue;
        }
        const size_t eq = part.find('=');
        if (eq == std::string::npos) return error = "name=値 でない：" + part, false;
        const std::string name = part.substr(0, eq);
        const double v = std::atof(part.c_str() + eq + 1);
        SearchParams& p = config.params;
        if (name == "sims") p.simulations = int(v);
        else if (name == "batch") p.batch = int(v);
        else if (name == "c") p.c = float(v);
        else if (name == "fpu") p.firstPlay = float(v);
        else if (name == "plies") p.maxPlies = int(v);
        else if (name == "style") p.style = int(v);
        else if (name == "sdiff") p.styleGap = float(v);
        else if (name == "shold") p.styleHold = int(v);
        else if (name == "bits") p.tableBits = int(v);
        else if (name == "threads") p.threads = int(v);
        else if (name == "window") config.extra.window = v != 0;
        else if (name == "shake") config.extra.shake = float(v);
        else if (name == "temp") config.extra.temp = float(v);
        else if (name == "qtemp") config.extra.calmTemp = float(v);
        else if (name == "qcost") config.extra.calmCost = float(v);
        else if (name == "eye") config.extra.eye = float(v);
        else if (name == "draws") config.extra.draws = int(v);
        else if (name == "keep") config.extra.keep = v != 0;
        else if (name == "fan") config.extra.fan = int(v);
        else if (name == "slack") config.extra.slack = int(v);
        else if (name == "lend") config.extra.lend = float(v);
        else if (name == "lendcap") config.extra.lendCap = float(v);
        else if (name == "final") config.extra.final = int(v);
        else if (name == "lcb") config.extra.lcb = float(v);
        else if (name == "fease") config.extra.ease = float(v);
        else if (name == "fbonus") config.extra.bonus = float(v);
        else if (name == "fbig") config.extra.big = float(v);
        else if (name == "fback") config.extra.back = float(v);
        else if (name == "fover") config.extra.over = float(v);
        else if (name == "shrink") config.extra.shrink = float(v);
        else if (name == "states") config.states = int(v);
        else if (config.mix.set(name, v)) config.rails.share(name, v);
        else if (config.rails.set(name, v)) {}
        else if (name == "deadline") config.extra.deadline = v;
        else if (name == "ponder") config.ponder = v != 0;
        else if (name == "pcap") config.ponderCap = int(v);
        else if (name == "pframe") config.perFrame = int(v);
        else if (name == "pskip") config.skipFrames = int(v);
        else return error = "分からない設定：" + name, false;
    }
    if (config.rails.on() && (config.extra.draws <= 0 || !config.extra.keep)) return error = "道筋（rail・rwalk）には draws と keep=1 が要る", false;
    if (config.rails.on() && config.params.threads > 1) return error = "道筋（rail・rwalk）と threads は一緒に使えない", false;
    if (config.params.threads > 1 && dynamic_cast<const LeafPool*>(config.evaluator.get())) return error = "pool: と threads は一緒に使えない（threads だけを書く）", false;
    rail::attach(config.extra, config.rails);
    return true;
}

// ai::extraAgent に登録する。"net:" で始まらない名前は、元の版の AI に任せる。
inline std::unique_ptr<ai::Agent> makeNetAgent(const std::string& name, const ai::Params&) {
    if (name.rfind("net:", 0) != 0) return nullptr;
    NetConfig config;
    std::string error;
    if (!netConfig(name.substr(4), config, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        std::exit(2);
    }
    return std::make_unique<NetAgent>(config);
}

} // namespace juraic::net
