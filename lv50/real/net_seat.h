#pragma once
// 実機用の席。ai::PlacementAgent の子。
//
// 木は考える部屋（real/think_room.h）の持ち物で、この席は根を渡して控えを読むだけ。choose は待たない。
//
// 答えの4段（choose。上から順に、必ずどれかが出る）
//   ① Current ：今の根そのものの、深い控え
//   ② Held    ：同じ局・組・盤・見えている組の、深い控え（相手の様子が古いことがある。席が持っている）
//   ②' Older  ：同じ組・盤・今と次の組で、3組目がまだ見えていなかった時の深い控え
//   ③ Policy  ：同じ組・盤の、浅い控えや方策だけの控え
//   ④ Lowest  ：打てる手のうち、窒息せず3列目を避けて一番低く置ける手
//   「深い」＝ 試行 >= minTrials かつ 試行＋残っていた訪問 >= minDepth。
//
// 根が作れない時（局が先に終わる見込み・World の作り手の例外）も、盤と組が同じ控えがあれば、②・②'・③ で答える。
// 出る直前の姿（次の組を待つ段階の、待ち1）が見えないまま組が手に入った時（choose が呼ばれない）：空中の組で決める（recover）。
//   組が、まだ出た所のまま見えている時は、遅れは無い。ふつうの決定と同じで、読み落としに数えない（Stats::atSpawn）。
//   もう動いて見えた時は、標本の読み落とし（決め直し。Stats::missedChoices と FALL_MISSED）。深い答えの用意が無ければ、
//   下を押したまま missedWait フレームまで待ち、この組の根の答えで決める（待つ間に組が着く時は、待たない）。
// 空中の引き直し（airFrames>0 の時だけ）：②'・③・④で決めた組は、空中の間も同じ根を考え続け、深い答え（①）が出たら、
//   打てる手が違い、今の姿から道があり、どのフレームも下を押す時だけ替える。窓が閉じたら置いた後の根へ移る。
// 空中の読み足し（設定の air=K。0：しない）：決めた時の深さが airline より浅い組は、組が出た後も、深さが airline に届くまで（多くて
//   K フレーム）同じ根を読み続ける。操作は決めた手の道のまま進める。毎フレーム、いまの答えを見て、手が違い、今の姿から全フレームで
//   下を押す道があり、値の差が airgap ＋ aircost × 失うフレーム を上回れば替える（1組に1回）。替えた時・読み終えた時・相手が新しく撃った時は、
//   その場で、置いた後の盤の根へ移る。上の「引き直し」とは一緒に使わない。
//   次の組の返しの先読みは、読み足しが終わるか、手を替え終わってから頼む（先に頼むと、替えた時にビーム1回分が無駄になる）。
//   比べる値は、手選びと同じ上乗せ（返しのビームの fover・fbonus など）を足した平均。道は airstates 状態までで探し、見つからなければ替えない。
//   撃つ手を選んだ組も、同じ決まりで替える：固定するまでは相手に何も見えず、取り消しで失う物は、数えてあるフレームだけ。
//   比べるのは、いまの根の答えだけ（相手が動く前の根の、深い控えは使わない）。替えるのは、決めた時に使った深さに届いてから。
//   前の根の答え（②・②'・③）や④で決めた組は、その深さを待たず、① に使える線（minTrials・minDepth）に届いてから：決める時に
//   いまの根の答えがこの線にあれば、前の根がどれだけ深くても ① で決めていた。読み足しを始めるか（airline）も、いまの根の深さで見る。
// 空中の引き直し（標本が続けて抜けた後など。親の steer）：実時間の席では、1つの標本の中で、探し始めから steerMicros で打ち切る。
//   それまでに見つけた一番早い全部下の道を使い、無ければそのフレームは下を押して、次の標本で今の姿から続ける。
//   抜けた分を後から埋めたフレーム（返すボタンは送られない）では道を探さず、届いた標本のフレームで1回だけ探す。
// 先に読む（設定の fan=2）：3組目がまだ見えない間は、組が出る前の姿のまま、次に見える組の16通りを順に当てて読む（net/search_impl.h の
//   Extra::fan）。見えた時に、その組の節へ、先に読んだ分が残っている。
//   先に読む根へ移るのは、この組・今の盤の「3組目の無い根」の深い控えを持ってから（ふつう1フレーム）。標本が抜けて、3組目の見えた根を
//   読む間が無かった時は、これが ②' の答えになる。盤か、自分に向かうおじゃまの個数が変わったら作り直す。OLDER_FRAMES フレーム前からは、見えていなければその根を読む。
// 根を替える時：自分の手が決まった直後（置いた後の世界）、固定の後・相手の出来事・見えている組が増えた時。
// 出る前の照らし合わせ（misread）：「この組の前に降る・降らない」の見込みが外れても、見えている姿は変わらない事がある。自席の盤が静かになった時と、
//   出る NEAR_FRAMES フレーム前の1回ずつ、出た所の根を今の姿から作り、渡してある根と盤（か、自分に向かうおじゃまの個数）が違う時だけ渡し直す。
//   World の盤が見えている盤と違えば、見えている方に合わせる（trueBoard。World が自分で直すのは、組が出た時）。
// 決めた手の道：real/button_plan.h の頭の①〜⑤の順。全フレームで下を押す道が無い手も、何も押さないフレームの無い道があれば、そのまま打つ。
//   下を離すフレームのある道（②）を使った組と、別の手へ替えた組は、Stats::ways と PairLog（way・airWay・placed）に残る。
//   空中で別の手へ替わった時（入力のずれの後の引き直しなど）は、次の frame の頭で、根に使う手と時刻を今の姿からの道に合わせる（follow）。
// 返しのビームの先読み：手を決めた時、次に組が出る姿の見込みを、置いた後の根と一緒に部屋へ渡す（端数のおじゃまで列が決まらない時は渡さない）。
//   見えている組が、ビームに見せる数（bknown）に足りない時も渡さない（次の根の読みと必ず違い、外れた読みが本当の読みを待たせる）。
//   空中で足りる数が見えたら、その時に根を替える所（aim）で、今の姿から作って渡す。
//   手を決めた後に相手が新しく置いた（撃った）時も、同じ所で今の姿から作り直す（againAhead）。
// 相手の窒息がもう決まっている組（設定の calmend=1。real/last_moves.h）：何も消えない手だけから、いつもの順で選ぶ（calm）。自分へおじゃまが向かっている時と、
//   見えている組を消さずに打ち続けられない時は、ふつうに選ぶ。答えの勝率が calmLine 以上の組だけ、1回判じる（下回る組は判じない）。
//   空中で手を替える所も、その組の間は同じ手の中から選ぶ。
// 自席の窒息がもう決まっている組（設定の lostend=1。real/last_moves.h の OwnLoss）：撃っても終わりが遅くなるだけなので、何も消えない手だけから選ぶ。
//   答えの勝率が 1 − calmLine 以下の組だけ判じる。Config::fireLost が真の間は使わない（画面の設定「負けが決まった時の連鎖」）。
//   空中でも、判じた元（盤・見えている組・両席のおじゃまの数・相手の盤と手数）が変わるたびに判じ直す（lostAgain）。もう決まっていなければ、その場で
//   縛りを外し、いつもの手へ戻す。消える手に決めていた組が、空中で決まったと分かった時は、消えない手へ替える。次の組は、必ず初めから判じる。
// World の作り方は WorldSource で差し替える（実機は別のヘッダー、対戦器は DuelWorldSource）。
//
// Lv39Ex へ戻す合図：fallback()。戻す配線はしない（呼ぶ側の仕事）。戻す時は suspend() で考える糸を止める。
// net/ の std::exit・std::abort は通らない（規則が合わなければ合図を出して④、置けない手は putChecked が false）。
//
// 設定は configFrom（net: の後ろと同じ文字列）で作る。返しのビーム（net/beam.h）は、席が Config::mix から自分の分を1つ付ける。
//   ビームのスレッドの優先度と置き場は、木（Config::room の priority・cpus）と同じにする（exactCpus の時の置き場は beamCpus）。
//
// 使い方：startRound、frame を毎フレーム。呼ぶのは1本の糸だけ。
#include "ai/agents.h"
#include "button_plan.h"
#include "net/net_agent.h" // （NetAgent そのものは使わない。評価器の名前と道の表を同じ物にする）
#include "real/last_moves.h"
#include "real/think_room.h"
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace juraic::net::seat {

// ---- World の作り方 -------------------------------------------------------------------------------------------------

struct WorldSource {
    bool windowOnly = false;
    // 観測では自席の組 pair がもう固定している時の、その手と道（席が、world の前に毎回入れる。pair −1：無い）。入力の遅れの分だけ先を見た観測では、
    // 標本の方は、まだその組を手に持っている事がある。
    struct Placed {
        int pair = -1, id = -1;
        Way way;           // check 0：道の表のとおり
        int64_t from = -1; // way を数え始めたフレームと、その時の点（−1：組が出たフレーム）
        int score = 0;
        // 組が、フレーム spawn に点 was で出てから数えた道。
        Way since(int64_t spawn, int was) const {
            if (from < 0 || way.check <= 0) return way;
            const int k = int(from - spawn);
            return {int16_t(k + way.check), int16_t(k + way.lock), int16_t(way.soft + score - was)};
        }
    } placed;
    virtual bool farReady() const { return true; }
    virtual bool farWanted() const { return true; }
    virtual bool showFar(const ai::Observation& o) const {
        const int first = o.self().nextPair - int(o.self().phase == Phase::Control);
        if (!farReady() || first < 0 || o.mine().count() < first + BAND) return false;
        for (int i = first; i < first + BAND; ++i)
            if (!o.mine().known(i)) return false;
        return true;
    }
    virtual ~WorldSource() = default;
    virtual void startRound(int /*seat*/, uint64_t /*seed*/) {}
    // 規則と時計。局の中で色などが変われば、席が作り直す。
    virtual Setup setup(const ai::Observation& o) { return Setup::of(o.rules, o.timing); }
    // 毎フレーム、根を作る前に1回。
    virtual void watch(const ai::Observation& /*o*/, const Setup& /*setup*/) {}
    // このフレームで相手が窒息して局が終わると、観測だけで言い切れるか（実機は、両席の時計がずれるので言い切れない）。
    virtual bool endsNow(const ai::Observation& /*o*/) const { return false; }
    // o の時点の World。pairs は World が指す組の写し（World より長く持つのは呼ぶ側）。false：作れない。
    virtual bool world(const ai::Observation& o, const Setup& setup, std::vector<Pair>& pairs, World& out) = 0;
    // root.world と root.seat を埋めた後に、相手が空中の時の見え方と、相手の手の時刻（Root::rivalDelay・rivalPairs・rivalBehind・past）を足す。
    virtual void rival(Root& /*root*/) {}
    // いま見えている相手の組が、席のフレーム（観測の frame）の何フレーム前の姿か。組が出る所まで先へ進めた根は、作った時より2フレーム以上増えたら渡し直す
    // （1フレームの分は、rival が見込んである）。
    virtual int behind() const { return 0; }
    // 最後に作った根の相手の空中の組の、いま見えている姿から分かる事（実機モードの「相手の入力の読み取り」が入の時だけ。偽：無い）。
    virtual bool rivalNow(RivalNow& /*now*/) { return false; }
    virtual bool rivalPresent() {
        RivalNow now;
        return rivalNow(now);
    }
    // 標本で動く席の作り手（実機）：最後に届いた標本の通し番号（-1：標本は無い）と、その自席の時計。
    struct Fed {
        int64_t serial = -1, tick = 0;
    };
    virtual Fed fed() const { return {}; }
    // 作り直しが続いて当てにならない（実機の作り手が使う）。
    virtual bool broken() const { return false; }
    // 世界に入れていた事（追加の読み取りで知った物）を捨てた回数。増えたら、それを使って読んだ木と答えも捨てる。
    virtual uint32_t forgot() const { return 0; }
    // 両席の盤・点・おじゃまが見えているとおりで、相手の走っている連鎖も、その盤のとおりに終わると言い切れるか（ゲームの中の対戦だけ）。
    virtual bool exact() const { return false; }
    // 自席の上で、もう確定していると読めている個数。exact でない席の世界は、相手の連鎖の終わりを見込んで先へ進めた物で、まだ確定していない分や、もう降った分を、確定と数えている事がある。
    virtual int sureAbove(const ai::Observation& o) const { return o.self().incoming.confirmed; }
    // おじゃまの列が分からない状態から分かる状態へ変わった回数。増えたら根を作り直す。
    virtual uint32_t orderFound() const { return 0; }
};

// 対戦器の観測から（net/net_agent.h の NetAgent と同じ作り方）。
class DuelWorldSource : public WorldSource {
public:
    bool endsNow(const ai::Observation& o) const override {
        const Player& q = o.opponent();
        return o.players == 2 && q.phase == Phase::Next && q.wait == 1 && q.field.dead();
    }
    void startRound(int seat, uint64_t seed) override {
        me_ = seat, seed_ = seed;
        for (Seat& s : seats_) s = Seat{};
        rivalViewAt_ = -1, late_ = {};
        listed_.clear(), fixed_ = false, orders_ = 0;
    }
    uint32_t forgot() const override { return forgot_; }
    bool exact() const override { return true; }
    void watch(const ai::Observation& o, const Setup& setup) override {
        if (!windowOnly) {
            const int orders = int(bool(o.nextGarbageOrder[0])) | int(bool(o.nextGarbageOrder[1])) << 1;
            bool changed = (orders_ & ~orders) != 0;
            orders_ = orders;
            const auto& pairs = o.ownTsumo && o.tsumo1.count() > o.tsumo.count() ? o.tsumo1.pairs : o.tsumo.pairs;
            const int first = std::max(o.player[0].nextPair, o.player[1].nextPair) + 2;
            const bool same = fixed_ && o.fixedPairs && listed_.size() == pairs.size();
            fixed_ = o.fixedPairs;
            if (!same && (!listed_.empty() || int(pairs.size()) >= first + 4)) {
                for (size_t k = size_t(first); k < std::min(pairs.size(), listed_.size()); ++k)
                    if (pairs[k].axis != listed_[k].axis || pairs[k].child != listed_[k].child) { changed = true; break; }
                if (int(pairs.size()) >= first + 4) listed_ = pairs;
                else listed_.clear();
            }
            if (changed) ++forgot_, rivalViewAt_ = -1;
        }
        for (int i = 0; i < 2; ++i) {
            const Player& p = o.player[i];
            Seat& s = seats_[i];
            if (p.phase == Phase::Control && s.nextPair != p.nextPair) {
                s.nextPair = p.nextPair;
                s.spawn = o.frame - 1;
                s.spawnScore = s.seen ? s.lastScore : p.scoring.score;
            }
            s.lastScore = p.scoring.score;
            s.seen = true;
        }
        // 相手の組がこのフレームに出る：その時の相手から見える姿を控える。
        const int other = 1 - o.me;
        late_.see(o, other, setup), frame_ = o.frame;
        const Player& q = o.player[other];
        if (q.phase == Phase::Next && q.wait == 1 && !q.field.dead() && o.tsumo.known(q.nextPair)) {
            std::vector<Pair> pairs;
            World w;
            if (!world(o, setup, pairs, w)) return;
            if (!windowOnly)
                for (int i = 0; i < 2; ++i) {
                    const ai::DuelPlayer& p = w.d.player[i];
                    if (!o.nextGarbageOrder[size_t(i)] || w.order[i] || (p.phase == ai::DuelPhase::Spawn && p.dropped > 0 && p.settleFrame >= o.frame - 1)) continue;
                    w.order[i] = o.nextGarbageOrder[size_t(i)], w.d.nextGarbageOrder[size_t(i)] = w.order[i], w.d.columns[size_t(i)] = o.garbageColumns[size_t(i)];
                }
            int bits = 0;
            while (w.d.state == RoundState::Playing && !(bits >> other & 1)) {
                bits = advance(w);
                if (!bits) break;
            }
            if ((bits >> other & 1) && w.d.frame - 1 == o.frame) {
                w.known = std::min(w.known, windowKnown(w.d));
                w.known = std::max(w.known, std::min(int(pairs.size()), windowKnown(w.d)));
                rivalView_ = view(w, other);
                rivalViewAt_ = o.frame;
            }
        }
    }
    bool world(const ai::Observation& o, const Setup& setup, std::vector<Pair>& pairs, World& out) override {
        pairs = o.tsumo.pairs;
        // 見える組数が両席で違う時（途中参加など）：長い方が短い方の続きになっていれば、長い方を使う。
        if (o.ownTsumo && o.tsumo1.pairs.size() > pairs.size()) {
            bool same = true;
            for (size_t i = 0; i < pairs.size(); ++i)
                same = same && pairs[i].axis == o.tsumo1.pairs[i].axis && pairs[i].child == o.tsumo1.pairs[i].child;
            if (same) pairs = o.tsumo1.pairs;
        }
        InAir air[2];
        for (int i = 0; i < 2; ++i)
            if (o.player[i].phase == Phase::Control && seats_[i].spawn >= 0)
                air[i] = {seats_[i].spawn, o.player[i].scoring.score - seats_[i].spawnScore};
        uint64_t s = seed_ * 0x9E3779B97F4A7C15ull + uint64_t(o.frame) * 2 + uint64_t(o.me);
        const ai::Duel d(o);
        if (windowOnly && int(pairs.size()) > windowKnown(d)) pairs.resize(size_t(windowKnown(d)));
        out = worldFromDuel(setup, d, pairs.data(), int(pairs.size()), splitmix64(s), air);
        return true;
    }
    void rival(Root& root) override {
        const ai::DuelPlayer& q = root.world.d.player[1 - root.seat];
        if (q.phase != ai::DuelPhase::Control || q.spawnFrame == root.world.d.frame - 1) return;
        root.rivalInAir = true;
        root.rivalKnown = rivalViewAt_ >= 0 && rivalViewAt_ == q.spawnFrame;
        if (root.rivalKnown) root.rivalView = rivalView_;
        // （組が出る所まで先へ進めた根は、そこまで相手の固定が見えなかった時の物。まだ進めていない根では、今のフレームの分も見えている）
        root.rivalDelay = late_.most(), root.rivalPairs = late_.pairs(), root.rivalBehind = int(std::min<int64_t>(0, root.world.d.frame - 1 - frame_));
    }

private:
    struct Seat {
        int nextPair = -1;
        int64_t spawn = -1;
        int spawnScore = 0, lastScore = 0;
        bool seen = false;
    };
    std::vector<Pair> listed_;
    bool fixed_ = false;
    int orders_ = 0;
    uint32_t forgot_ = 0;
    Seat seats_[2];
    View rivalView_;
    int64_t rivalViewAt_ = -1, frame_ = 0;
    env::Lateness late_;
    int me_ = 0;
    uint64_t seed_ = 0;
};

// ---- 合図と数え物 ---------------------------------------------------------------------------------------------------

enum : uint32_t {
    FALL_EXCEPTION = 1, // 例外が1回
    FALL_SHALLOW = 2,   // ③・④の答えが1局に shallowLimit 回（②' は数えない）
    FALL_SLOW = 4,      // frame の呼び出しが slowMicros を超えた事が1局に slowLimit 回
    FALL_RULES = 8,     // 規則が合わない（キャンセル無し・道の表が使えない・2人でない・色数が4でない・両席の組の列が違う）
    FALL_WORLD = 16,    // World の作り手が、当てにならないと言った
    FALL_MISSED = 32,   // 出た組に決定が無いまま、組が動いて見えた事が1局に missedLimit 回（組が出る前の段階の読み落とし）
    FALL_ROOM = 64,     // 考える糸が始められない・続けられない
    FALL_DEAD = 128,    // 考える部屋から答えが来ないまま（④）の組が、deadLimit 組続いた
};
// Lv50 が本当に打てない合図。これだけで控えに替わる。ほかの合図は記録に残すだけで、席は打ち続ける（次の組の根から自分で立て直る）。
constexpr uint32_t FALL_LEAVE = FALL_RULES | FALL_ROOM | FALL_DEAD;

enum class From { Current = 1, Held = 2, Policy = 3, Lowest = 4, Older = 5, Lv39 = 6 };

struct PairLog {
    uint32_t game = 0, pair = 0;
    From from = From::Lowest;
    int32_t trials = 0, carried = 0, move = -1;
    int64_t frame = 0;
    int64_t thirdFrames = -1; // 3組目が見えてから決めるまでのフレーム（-1：見えていない）
    int32_t switched = -1;    // 空中で替えた先の手（-1：替えていない）
    int32_t way = 0;          // 組が出る時に引いた道（plan::Kind：1 全部下、2 下を離すフレームのある道、3 控えの次の手、4 近い手、5 窒息する手しか無い。0：引いていない。組が出てから決めた時など）
    int32_t placed = -1;      // 最後に向かった手が、選んだ手と違う時、その手（行けずに替えた時と、空中で替えた時。-1：選んだ手のまま）
    // 返しのビーム（bwait=0）。前の組の決定からこの組の決定までの数：裏の読みを混ぜた、始める前に別の頼みに替わった、先読みが当たった、外れた
    int32_t beamArrived = 0, beamDropped = 0, earlyHit = 0, earlyMiss = 0;
    int32_t airWay = 0;       // 空中で最後に引き直した道（plan::Kind。0：空中では引いていない）
    // 空中の読み足し（air=K）：続けたフレーム（0：していない）、終えた時の根の深さ、替えた時に失ったフレーム（-1：替えていない）、替えた時の値の差
    int32_t airRead = 0, airDepth = 0, airLost = -1;
    float airGain = 0;
    // 時間の使い方。前の組を決めてからこの組を決めるまでに：読んだ回数（全部の根）、読む物が無くて休んでいたミリ秒、渡した根の数。
    // 決める根で使えた深さは trials + carried（読み足した組は airDepth）
    int64_t read = 0;
    int32_t restMillis = 0, roots = 0, frames = 0; // frames：間のフレーム
    int32_t earlyDropped = 0; // 前の組の決定からの間に捨てた先読み（別の先読みに替わった）
    // 決めた時の返しのビーム：0 使わない場面、1 まだ読んでいた、2 混ざっていた、3 決める時は読んでいたが、空中の読み足しの間に混ざった、
    // 4 partial, 5 partial to complete during flight.
    // 6 two pairs, 7 two to three complete, 8 two to three partial.
    int32_t beam = 0;
    int32_t calm = 0;         // 窒息が決まっていて、何も消えない手だけから選んだ（相手の窒息 1：いつもの手と同じ、2：違う手。自席の窒息 3：同じ、4：違う手、5：空中で縛りを外した）
};

struct Stats {
    std::mutex lock;
    int64_t rounds = 0, choices = 0, from[7]{}, noneNoAnswer = 0, illegal = 0, rootless = 0, refusedChoices = 0; // rootless：choose で根が作れなかった（うち規則違いの局）
    int64_t depthSum = 0, shallowCurrent = 0, posts = 0, thinkOnly = 0, exceptions = 0, roomErrors = 0, refusals = 0;
    int64_t frames = 0, slowFrames = 0, maxFrameMicros = 0, chooseCalls = 0, maxChooseMicros = 0, slowChoose = 0; // slowChoose：1ミリ秒超え
    int64_t previousRival = 0;
    int64_t signals = 0, noWay = 0;
    int64_t ways[2][6]{};   // 使った道の数（plan::Kind の順）。[0] は組が出る時、[1] は空中の引き直し
    int64_t follows = 0;    // 空中で別の手へ替わったので、根に使う手を合わせた数
    int64_t readOut = 0;    // 今の根を読み切っていた（負けの確定など）ので、浅い答えに数えなかった数
    int64_t aheadPosts = 0; // 先読みの姿を付けて渡した根の数
    int64_t aheadShort = 0, aheadLate = 0; // 見えている組が足りず、決めた時に先読みを付けなかった数、うち空中で組が見えて付けた数
    uint32_t reasons = 0;
    int64_t missedChoices = 0; // 出た組に決定が無く、もう動いて見えた組を、空中で決め直した数
    int64_t atSpawn = 0;       // 出る直前の姿は見えなかったが、組が出た所のまま見えていて、そのフレームに決めた数（遅れは無い）
    int64_t missedWaits = 0;   // 深い答えの用意が無く、下を押したまま答えを待ったフレーム
    int64_t rootlessHeld = 0;  // 根は作れなかったが、控えで答えた数（rootless のうち）
    // 空中の引き直し：見張った決定、深い答えが来た、来た答えが違う手、替えた、道が無い、下を押さないフレームが要る、来ないまま窓が閉じた。
    // [0] は ②'、[1] は ③・④。
    int64_t airWatched[2]{}, airArrived[2]{}, airDiffer[2]{}, airSwitched[2]{}, airNoWay[2]{}, airDrop[2]{}, airNone[2]{};
    int64_t airFramesSum = 0, airDepthSum = 0; // 来るまでのフレーム、来た時の読みの深さ
    // 空中の読み足し：始めた組、答えが違う手になった組、替えた組、道が無かった手、失うフレームの分で見送った回数、相手が撃ったので終えた組、替えた時に失ったフレームの合計
    int64_t moreWatched = 0, moreDiffer = 0, moreTurned = 0, moreNoWay = 0, moreDear = 0, moreStruck = 0, moreLost = 0;
    int64_t moreLifted = 0; // 替えた組のうち、値の平均だけなら替えなかった組（ビームの上乗せで替えた）
    // 空中の引き直し（時間の上限を付けた席）：道を探した標本、時間で打ち切った標本、うち道が無く下を押した標本、1つの標本で道を探した時間の最大、後から埋めたフレームで探さなかった数
    int64_t steers = 0, steerCut = 0, steerNone = 0, steerMicros = 0, steerFilled = 0;
    int64_t earlyHit = 0, earlyMiss = 0, earlyDropped = 0; // 返しの先読み：次の組の根で使えた、外れた、使う前に捨てた（別の先読みに替わった）
    int64_t spawnChecks = 0, spawnRemade = 0, spawnTrued = 0; // 出る前の照らし合わせ：比べた数、違ったので根を渡し直した数、World の自席の盤を見えている盤に合わせた数
    // 窒息が決まっているか：判じた組、決まっていた組、うち消えない手だけから選んだ組、いつもと違う手になった組、上限で打ち切った組、判じに使った時間の合計と最大
    struct Ends {
        int64_t asked = 0, certain = 0, used = 0, turned = 0, cut = 0, micros = 0, most = 0;
        int64_t again = 0, freed = 0, late = 0; // 自席だけ：空中で判じ直した数、縛りを外した組、空中で消えない手へ替えた組
    };
    Ends ends[2]; // [0] 相手の窒息（calmend）、[1] 自席の窒息（lostend）
    int64_t aheadAgain = 0; // 相手が新しく置いた後や、先に読む根で、先読みの姿を今の姿から作り直して付けられた数
    // 予測との比べ：[0] 比べた数、[1] 違った数
    int64_t lockFrame[2]{}, lockBoard[2]{}, spawnFrame[2]{}, spawnBoard[2]{}, attackedFrame[2]{}, attackedBoard[2]{}, randomColumns[2]{};
    std::vector<PairLog> log; // （上限 20,000）
    // ビームのスレッド（bwait=0 の時に出来る）：優先度と置き場を付けた数、付けられなかった数、付けた後に読み返した優先度
    int64_t beamPlaced = 0, beamPlaceFailed = 0;
    int beamPriority = 0;
};

constexpr int64_t STEER_MICROS = 8000;

struct Config {
    room::Config room;                  // 評価器と木の設定は configFrom で入れる
    std::shared_ptr<WorldSource> source; // 空：DuelWorldSource
    std::shared_ptr<Stats> stats;        // 空：席が自分で持つ
    int minTrials = 0, minDepth = 32;    // 「深い答え」の線
    bool rivalDrop = false;
    bool knownOrder = false;
    bool see = true;      // 観測に、窓の先の組やおじゃまの列の順が入っていれば使う（読み取りの設定が入の時だけ入ってくる。切の時は何も変わらない）
    int shallowLimit = 2, slowLimit = 2, missedLimit = 2, deadLimit = 3;
    int missedWait = 1;    // 決め直す時、深い答えの用意が無ければ、下を押したまま待つフレームの上限
    int airFrames = 0;     // 空中の引き直しを待つ上限フレーム（0：しない）
    bool airSwitch = true; // false：数えるだけで手は替えない
    int airDepth = 0;      // 引き直しに使う答えの深さの線（0：minDepth）
    // 空中の読み足し（文字列の air・airline・airgap・aircost）
    int airRead = 0;         // 組が出た後も同じ根を読み続けるフレームの上限（0：しない）
    int airLine = 8000;      // 深さ（試行＋残っていた訪問）の線。決めた時にこれより浅い組だけ始め、届いたら終える（この先は読んでも得が増えなかった）
    float airGap = 0;        // 替えるのに要る、値の差の余裕（勝率。手選びは下限で比べるので、0 でも値の平均と下限の両方が上の時だけ）
    float airCost = 0.001f;  // 失う1フレームの損（勝率。同じ手を遅らせて読んだ値の差から）
    int airStates = 600;     // 替える手への道を探す上限（操作の糸の中なので、手を決める時の states より小さくする）
    int64_t steerMicros = -1; // 空中の引き直しの道探しを、探し始めから何マイクロ秒で打ち切るか（1つの標本ごと。0：しない。負：実時間の席は STEER_MICROS、時計を止めた試験は0）
    bool calmEnd = false;    // 相手の窒息が決まっている間は、何も消えない手だけから選ぶ（文字列の calmend）
    bool lostEnd = false;    // 自席の窒息が決まっている間は、連鎖を撃たない：何も消えない手だけから選ぶ（文字列の lostend）
    const std::atomic<bool>* fireLost = nullptr; // 真の間は、lostEnd を使わない（対戦の途中で替わってもよい。空：いつも使う）
    float calmLine = 0.99f;  // 判じるのは、答えの勝率がこれ以上の組（相手の窒息）と、1 − これ 以下の組（自席の窒息）だけ
    int calmSteps = 12000;   // その判じで、手を進めてみる数の上限（1組ごと）
    int64_t calmMicros = 4000; // 同じく、時間の上限（時計を止めた試験では使わない）
    int64_t slowMicros = 12000;
    int states = ai::FASTEST_READ_STATES;
    beam::Mix mix;             // 返しのビーム（ans・aexact ほか）。room.extra.guide は入れない（席が作る）
    bool stoppedClock = false; // 時計を止めて考える量を与える試験だけ真（読み終わりを待つ bwait=1 を通す）
    // 調べる用：端数のおじゃまの予測を、列の並び720通りで確かめる（数ミリ秒掛かるので、実機では切）。
    bool columnCheck = false;
    // 試験用：根を渡した後、choose の前に呼ぶ（時計を使わずに考える量をそろえる）。この中の時間は frame の時間に数えない。
    std::function<void(room::ThinkRoom&, const ai::Observation&)> beforeChoose;
    // 調べる用：frame の区切り（0 始め、1 prepare と read、2 watch、3 aim、4 beforeChoose の後、5 引き直しと決め直し、6 操作、7 終わり）
    std::function<void(int)> probe;
private:
    // 文字列を席の作り手に通した印。対戦器の設定から一部だけ写すと、失われた欄を席から検出できない。
    bool parsed_ = false;
    friend bool configFrom(const std::string&, Config&, std::string&);
    friend class NetSeat;
};

// ---- 設定の作り手（ここ1つ） ----------------------------------------------------------------------------------------
//
// text は net: の後ろと同じ（評価器,名前=値,…）。作るのは config の room.evaluator・params・extra・cap、states、mix だけ
// （葉の本数・置き場・深さの線などは、呼ぶ側が入れる）。値の割り当ては NetAgent と同じ netConfig に任せる。
// 席で効かない設定・黙って丸められる値は、全部断る。
// config.stoppedClock は、呼ぶ前に入れる。失敗した時は config を変えない。
inline const char* beamConfigError(const tree::Extra& extra, const beam::Mix& mix, bool stoppedClock) {
    if (mix.on() && mix.wait && !stoppedClock)
        return "実時間では bwait=1（既定値）は使えない。bwait=0 を指定する";
    if (mix.on() && mix.threads != 1)
        return "席のビームは bthreads=1 が必要。別のスレッドには木の優先度を付けられない";
#if !defined(JURAIC_ROOM_PICK_ROOT_GUIDE)
    // 部屋の pick が上乗せ3つを受け取る版で、一致試験を通してからビルド時に定義する。
    if (!stoppedClock && ((mix.on() && extra.final == 3) ||
                         (extra.final == 1 && extra.over > 0 && mix.answer > 0 && mix.exact > 0)))
        return "考える部屋が手選びのビーム上乗せを受け取らない版。実時間ではこの設定を使えない";
#else
    (void)extra;
#endif
    return nullptr;
}

// 1つの根に足す試行の上限：8本で毎フレーム約1,500回として22秒分。1組の間（ふつう約46フレーム、長い連鎖の間でも数百フレーム）には着かない。
constexpr int WHOLE_WAIT = 2000000;

[[nodiscard]] inline bool configFrom(const std::string& text, Config& config, std::string& error) {
    struct Name {
        const char* name;
        bool whole;
        double low, high;
    };
    static constexpr double ANY = 1e18;
    static constexpr Name NAMES[] = {
        // 木
        {"batch", true, 1, 4096}, {"c", false, 0, ANY}, {"fpu", false, 0, ANY}, {"plies", true, 1, 100000}, {"bits", true, 3, 24}, {"window", true, 0, 1},
        {"shake", false, 0, 1}, {"temp", false, 1e-3, ANY}, {"qtemp", false, 1e-3, ANY}, {"qcost", false, 0, ANY}, {"draws", true, 0, 100000}, {"keep", true, 0, 1}, {"fan", true, 0, 2}, {"slack", true, 0, 30}, {"lend", false, 0, 1}, {"lendcap", false, 0, ANY}, {"final", true, 0, 3},
        {"lcb", false, 0, ANY}, {"fease", false, -ANY, ANY}, {"fbonus", false, -ANY, ANY}, {"fbig", false, -ANY, ANY}, {"fback", false, -ANY, ANY},
        {"fover", false, 0, ANY}, {"shrink", false, 0, ANY}, {"states", true, 1, 10000000}, {"pcap", true, 1, 100000000},
        // ビーム
        {"beam", false, 0, 1}, {"ans", false, 0, 1}, {"tau", false, 1e-6, ANY}, {"bval", true, 0, 1}, {"aval", false, 0, ANY}, {"amin", true, 0, 100000},
        {"aexact", true, 0, 100000}, {"afull", true, 0, 100000}, {"bwait", true, 0, 1}, {"bthreads", true, 1, 1}, // （2本目からのスレッドには優先度を付けられない）
        {"bknown", true, 1, BAND}, {"bsee", true, 0, 1}, {"bmore", true, 0, 1}, {"bstop", true, 0, 1}, {"bpart", true, 0, 8},
        {"bdeal", true, 0, 1}, {"bthird", true, 0, 1}, {"btogether", true, 0, 1},
        // 席だけの物（木とビームの作り手には渡さない）：空中の読み足し
        {"knownorder", true, 0, 1}, {"see", true, 0, 1}, {"air", true, 0, 30}, {"airline", true, 1, 100000000}, {"airgap", false, 0, 1}, {"aircost", false, 0, 1}, {"airstates", true, 1, 10000000},
        {"calmend", true, 0, 1}, {"lostend", true, 0, 1}, // 席だけの物：相手の窒息・自席の窒息が決まっている間の手選び
    };
    const auto no = [&](const std::string& why) { return error = why, false; };
    std::set<std::string> given;
    size_t at = text.find(',');
    const std::string evaluator = text.substr(0, at);
    std::string rest = evaluator; // 木とビームの作り手に渡す分
    Config air;                   // （席だけの物の置き場）
    if (evaluator.rfind("pool:", 0) == 0) return no("席では pool: を使わない（葉の本数は Config::room.threads。pool: のスレッドには優先度と置き場が付かない）");
    while (at != std::string::npos) {
        const size_t comma = text.find(',', at + 1);
        const std::string part = text.substr(at + 1, comma == std::string::npos ? std::string::npos : comma - at - 1);
        at = comma;
        const size_t eq = part.find('=');
        if (eq == std::string::npos) return no("name=値 でない：「" + part + "」");
        const std::string name = part.substr(0, eq), value = part.substr(eq + 1);
        const Name* known = nullptr;
        for (const Name& n : NAMES)
            if (name == n.name) known = &n;
        if (!known) return no("席で効かない、または分からない設定：" + name);
        if (!given.insert(name).second) return no("同じ設定が2つある：" + name);
        char* end = nullptr;
        errno = 0;
        const double v = std::strtod(value.c_str(), &end);
        if (end != value.c_str() + value.size() || end == value.c_str() || !std::isfinite(v))
            return no("数でない値：" + part);
        if (errno == ERANGE) return no("数で表せる範囲の外：" + part);
        if (v < known->low || v > known->high || (known->whole && v != std::floor(v)) ||
            (!known->whole && v != 0 && float(v) == 0))
            return no("範囲の外の値（黙って丸められる）：" + part);
        if (name == "knownorder") air.knownOrder = v != 0;
        else if (name == "see") air.see = v != 0;
        else if (name == "calmend") air.calmEnd = v != 0;
        else if (name == "lostend") air.lostEnd = v != 0;
        else if (name == "air") air.airRead = int(v);
        else if (name == "airline") air.airLine = int(v);
        else if (name == "airgap") air.airGap = float(v);
        else if (name == "aircost") air.airCost = float(v);
        else if (name == "airstates") air.airStates = int(v);
        else rest += "," + part;
    }
    NetConfig parsed;
    if (!netConfig(rest, parsed, error)) return false;
    if (parsed.mix.answer > 0) {
        if (!given.contains("bdeal")) parsed.mix.deal = true;
        if (!given.contains("bthird")) parsed.mix.third = true;
        if (!given.contains("btogether")) parsed.mix.together = true;
    }
    const beam::Mix& m = parsed.mix;
    const tree::Extra& x = parsed.extra;
    // 書いてあるのに効かない組み合わせ
    const auto needs = [&](std::initializer_list<const char*> names, bool met, const char* what) {
        for (const char* n : names)
            if (!met && given.count(n)) return no(std::string("効かない設定：") + n + "（" + what + " が要る）");
        return true;
    };
    if (!needs({"tau", "bwait", "bthreads", "bknown"}, m.on(), "beam か ans") ||
        !needs({"amin", "aexact", "aval", "bstop", "bpart", "bdeal", "bthird", "btogether"}, m.answer > 0, "ans") ||
        !needs({"afull"}, m.answer > 0 && m.exact > 0 && x.over > 0, "ans と aexact と fover") ||
        !needs({"bval"}, m.quiet > 0, "beam") || !needs({"bmore"}, m.answer > 0 && m.ahead, "ans と bsee") ||
        !needs({"fover"}, m.answer > 0 && m.exact > 0, "ans と aexact") ||
        !needs({"fbonus"}, x.final == 3 && (m.quiet > 0 || (m.answer > 0 && x.back < 0)), "final=3 と、fbonus が使われるビーム") ||
        !needs({"fease"}, x.final == 3 && m.on() && x.lcb > 0, "final=3 とビームと lcb > 0") ||
        !needs({"fbig"}, x.final == 3 && m.quiet > 0, "final=3 と beam") ||
        !needs({"fback"}, x.final == 3 && m.answer > 0, "final=3 と ans") || !needs({"lcb"}, x.final == 1 || x.final == 3, "final=1 か 3") ||
        !needs({"keep"}, x.draws > 0, "draws") || !needs({"lend", "lendcap"}, x.fan == 2, "fan=2") || !needs({"window"}, x.fan != 2 || x.window, "fan=2 には window=1") || !needs({"airline", "airgap", "aircost", "airstates"}, air.airRead > 0, "air"))
        return false;
    if (given.count("afull") && m.full != 0 && m.full <= m.exact)
        return no("afull が aexact 以下のため、返せる見込みの半減が起きない");
    if (const char* why = beamConfigError(x, m, config.stoppedClock)) return no(why);
    config.room.evaluator = parsed.evaluator;
    config.room.params = parsed.params;
    config.room.extra = parsed.extra;
    config.room.cap = given.count("pcap") ? parsed.ponderCap : WHOLE_WAIT; // （書いてなければ、時間いっぱい読む）
    config.states = parsed.states;
    config.mix = parsed.mix;
    config.calmEnd = air.calmEnd, config.lostEnd = air.lostEnd;
    config.knownOrder = air.knownOrder, config.see = air.see, config.airRead = air.airRead, config.airLine = air.airLine, config.airGap = air.airGap, config.airCost = air.airCost, config.airStates = air.airStates;
    config.parsed_ = true;
    error.clear();
    return true;
}

// ---- ビームのスレッドの優先度と置き場 --------------------------------------------------------------------------------

// beam::Guide のスレッドは中にあり外から指定できない。部屋と同じ手法で、スレッドと処理の入口だけを取り出す。
namespace peek {
struct BeamThread {};
struct BeamWork {};
Thread& beamThread(BeamThread, beam::Guide& guide);
void beamWork(BeamWork, beam::Guide& guide);
template <auto M> struct ThreadMember {
    friend Thread& beamThread(BeamThread, beam::Guide& guide) { return guide.*M; }
};
template <auto M> struct WorkMember {
    friend void beamWork(BeamWork, beam::Guide& guide) { (guide.*M)(); }
};
template struct ThreadMember<&beam::Guide::thread_>;
template struct WorkMember<&beam::Guide::work>;
} // namespace peek

// スレッドに、木と同じ優先度と、木の置き場（希望。並び全部）を付ける。priority は付いた後に読み返した値。
#if defined(_WIN32)
inline int threadLevel(room::Priority level) {
    static constexpr int LEVEL[] = {THREAD_PRIORITY_IDLE, THREAD_PRIORITY_LOWEST, THREAD_PRIORITY_BELOW_NORMAL, THREAD_PRIORITY_NORMAL, THREAD_PRIORITY_ABOVE_NORMAL};
    return LEVEL[int(level)];
}
#endif
inline bool placeThread(Thread& thread, room::Priority level, const std::vector<int>& cpus, int& priority) {
#if defined(_WIN32)
    const HANDLE h = static_cast<HANDLE>(thread.native_handle());
    bool ok = SetThreadPriority(h, threadLevel(level)) != 0;
    if (!cpus.empty()) {
        std::vector<ULONG> ids;
        ULONG bytes = 0;
        GetSystemCpuSetInformation(nullptr, 0, &bytes, GetCurrentProcess(), 0);
        std::vector<unsigned char> buffer(bytes);
        if (bytes && GetSystemCpuSetInformation(reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(buffer.data()), bytes, &bytes, GetCurrentProcess(), 0))
            for (ULONG at = 0; at < bytes;) {
                const auto* info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + at);
                if (info->Type == CpuSetInformation)
                    for (const int want : cpus)
                        if (room::cpuNumber(*info) == want) ids.push_back(info->CpuSet.Id);
                if (!info->Size) break;
                at += info->Size;
            }
        ok = ids.size() == cpus.size() && SetThreadSelectedCpuSets(h, ids.data(), ULONG(ids.size())) != 0 && ok;
    }
    priority = GetThreadPriority(h);
    return ok && priority == threadLevel(level);
#else
    (void)thread, (void)level, (void)cpus, (void)priority; // （Windows 以外では付けない）
    return true;
#endif
}

// 仕事がまだ無い間にビームの糸を起こし、優先度を付けてから木に渡す。
// Guide は自分の糸を再利用し、破棄時は起こして join する。
inline void startBeam(beam::Guide& guide, const room::Config& config, Stats& stats, bool further) {
    Thread& thread = beamThread(peek::BeamThread{}, guide);
    thread = Thread([&guide] { beamWork(peek::BeamWork{}, guide); });
    int priority = 0;
    const auto& cpus = config.exactCpus ? config.beamCpus : config.cpus;
    const bool ok = placeThread(thread, config.priority, cpus, priority);
    {
        std::lock_guard<std::mutex> lock(stats.lock);
        ++(ok ? stats.beamPlaced : stats.beamPlaceFailed);
        stats.beamPriority = priority;
    }
    if (!ok && !config.exactCpus) throw std::runtime_error("ビームに木と同じ優先度・置き場を付けられない");
    // 続きの読みは、計算の間だけ、木の手伝いと同じく1段低くする（Idle までは下げない）。時計を止める試験では使わない。
    if (!further || !guide.goesOn()) return;
#if defined(_WIN32)
    guide.lower = [level = threadLevel(room::Priority(std::max(1, int(config.priority) - 1)))](bool low) { SetThreadPriority(GetCurrentThread(), low ? level : THREAD_PRIORITY_NORMAL); };
#endif
    if (!placeThread(guide.further(), config.priority, cpus, priority) && !config.exactCpus) throw std::runtime_error("返しの続きの読みに優先度・置き場を付けられない");
}

// ---- 失敗を返す置き方（net/world_impl.h の putWay は、置けない手で終了する） ---------------------------------------

inline bool putChecked(World& w, int seatIndex, int id) {
    const ai::DuelPlayer& p = w.d.player[seatIndex];
    if (id < 0 || id >= PLACEMENTS || p.phase != ai::DuelPhase::Control || p.spawnFrame < 0) return false;
    const Way way = wayOf(p.field, id, *w.setup);
    if (way.check <= 0) return false;
    putWay(w, seatIndex, id, env::notBefore(way, p.spawnFrame, w.d.frame - 1));
    return true;
}

// legal のうち、出た瞬間の組に道がある手（14段目の浮き駒の無い盤は、全部そのまま）。
inline unsigned reachableMoves(const GameField& field, unsigned legal, const Timing& timing, int speedPercent) {
    if (!env::floatingColumns(field)) return legal;
    env::WayClock& clock = env::wayClock(timing, speedPercent);
    unsigned out = 0;
    for (int id = 0; id < PLACEMENTS; ++id)
        if ((legal >> id & 1) && env::hasWay(clock, field, id)) out |= 1u << id;
    return out;
}

// ④：窒息しない、3列目に置かない、低い、の順。
inline int lowestMove(const GameField& field, Pair pair, unsigned legal, const Rules& rules) {
    int best = -1;
    uint32_t bestScore = ~0u;
    for (int id = 0; id < PLACEMENTS; ++id) {
        if (!(legal >> id & 1)) continue;
        GameField g = field;
        const Placement at = placement(id);
        const PlaceResult r = juraic::place(g, at, pair);
        if (rules.clearCount == 4 && pair.axis != EMPTY) {
            Wave wave;
            while (stepWave(g.f, wave, false)) {}
        }
        const uint32_t dead = g.dead() ? 1u : 0u, third = (at.x == DEATH_X || at.childX() == DEATH_X) ? 1u : 0u;
        const uint32_t top = uint32_t(std::max(r.axisY, r.childY)), sum = uint32_t(r.axisY + r.childY);
        const uint32_t score = dead << 24 | third << 16 | top << 8 | sum;
        if (score < bestScore) bestScore = score, best = id;
    }
    return best;
}

// ---- 控えの持ち方と4段の選び分け（試験できるように、席の外の関数） -----------------------------------------------

inline int64_t depthOf(const room::Answer& a) { return int64_t(a.trials) + a.carried; }

// 3組目が見える前の控えか：局・組・盤・今と次の組が同じで、控えの3組目だけが空。
inline bool beforeThird(const room::Mark& old, const room::Mark& now) {
    return old.game == now.game && old.pair == now.pair && old.board == now.board && (old.seen >> 16) == (now.seen >> 16) && !(old.seen & 0xFFFF) &&
           (now.seen & 0xFFFF);
}

// 席が持つ控え。同じ組・盤の中では深い方を残し、組か盤が変われば入れ替える。手の無い控えでは上書きしない。
struct Held {
    room::Answer last, deep, older, previous, previousOlder;
    bool hasPrevious = false, hasPreviousOlder = false;
    bool hasLast = false, hasDeep = false, hasOlder = false;
    void take(const room::Answer& a) {
        last = a, hasLast = true;
        if (a.count <= 0) return;
        // 3組目が見えて印が変わる時、それまでの深い控えは別に残す。
        if (hasDeep && beforeThird(deep.mark, a.mark)) older = deep, hasOlder = true;
        if (!hasDeep || !deep.mark.samePlace(a.mark) || depthOf(a) >= depthOf(deep)) deep = a, hasDeep = true;
    }
    void changedRival() {
        if (hasDeep) previous = deep;
        hasPrevious = hasDeep;
        if (hasOlder) previousOlder = older;
        hasPreviousOlder = hasOlder;
        hasLast = hasDeep = hasOlder = false;
    }
    void drop() { hasLast = hasDeep = hasOlder = hasPrevious = hasPreviousOlder = false; }
};

// ①〜③の控えを選ぶ。nullptr：④。
inline const room::Answer* pickHeld(const Held& h, uint64_t ticket, const room::Mark& mark, int minTrials, int minDepth, From& from) {
    const auto deep = [&](const room::Answer& a) { return a.count > 0 && a.trials >= minTrials && depthOf(a) >= minDepth; };
    from = From::Lowest;
    if (h.hasLast && h.last.ticket == ticket && h.last.mark == mark && deep(h.last)) return from = From::Current, &h.last;
    if (h.hasDeep && h.deep.mark.samePlace(mark) && deep(h.deep)) return from = From::Held, &h.deep;
    if (h.hasPrevious && h.previous.mark.samePlace(mark) && deep(h.previous))
        return from = From::Held, &h.previous;
    // （新しい根の控えがまだ無い時、持っている深い控えが「3組目が無い時の物」そのものである事がある）
    if (h.hasDeep && beforeThird(h.deep.mark, mark) && deep(h.deep)) return from = From::Older, &h.deep;
    if (h.hasOlder && beforeThird(h.older.mark, mark) && deep(h.older)) return from = From::Older, &h.older;
    if (h.hasPrevious && beforeThird(h.previous.mark, mark) && deep(h.previous))
        return from = From::Older, &h.previous;
    if (h.hasPreviousOlder && beforeThird(h.previousOlder.mark, mark) && deep(h.previousOlder))
        return from = From::Older, &h.previousOlder;
    // Prefer a searched move to a policy alone, then the newest matching answer.
    const room::Answer* use = nullptr;
    const auto consider = [&](const room::Answer& a) {
        if (!a.count || !(a.mark.samePlace(mark) || beforeThird(a.mark, mark))) return;
        if (!use || (depthOf(a) > 0 && !depthOf(*use)) ||
            ((depthOf(a) > 0) == (depthOf(*use) > 0) && a.ticket > use->ticket)) use = &a;
    };
    if (h.hasLast) consider(h.last);
    if (h.hasDeep) consider(h.deep);
    if (h.hasOlder) consider(h.older);
    if (h.hasPrevious) consider(h.previous);
    if (h.hasPreviousOlder) consider(h.previousOlder);
    if (use) from = From::Policy;
    return use;
}

// 道の表。操作を始める前（重みや席を用意する時）に開き、毎フレームの呼び出しの中では開かない。開けなかった時は、次に用意する時にもう一度開く。
inline bool waysReady(std::string& why) {
    static std::mutex lock;
    static std::atomic<bool> loaded{false};
    why.clear();
    if (loaded.load(std::memory_order_acquire)) return true;
    std::lock_guard<std::mutex> hold(lock);
    if (loaded.load(std::memory_order_relaxed)) return true;
    if (!loadWays({}, why)) return false;
    loaded.store(true, std::memory_order_release);
    return true;
}

// キャンセル無しの対局では、通常版 Lv39 が決める。経路と送信は同じ席が受け持つ。
class Lv39Choice : public ai::X3Agent {
public:
    Lv39Choice() : ai::X3Agent(params()) { namedLv38Ex = true; }
    int decide(const ai::Observation& o, Pair pair, unsigned legal) {
        choiceBegins();
        return choose(o, pair, legal);
    }
private:
    static ai::Params params() {
        ai::Params p = ai::agentParams("lv39", ai::namedDefaults("lv39"));
        p.thinkBudget = 0;
        return p;
    }
};

// ---- 席 -------------------------------------------------------------------------------------------------------------

class NetSeat : public ai::PlacementAgent {
public:
    explicit NetSeat(Config config) : config_(std::move(config)) {
        if (!config_.source) config_.source = std::make_shared<DuelWorldSource>();
        if (!config_.stats) config_.stats = std::make_shared<Stats>();
        fastestWays = ordinaryFastest = true;
        fastestStates = config_.states;
        ahead = 1;
        thinking = ai::Thinking::AtOnce;
        if (!config_.parsed_) throw std::invalid_argument("NetSeat：席の設定文字列を seat::configFrom に通す");
        if (!config_.room.evaluator) throw std::invalid_argument("NetSeat：評価器が無い");
        if (config_.room.extra.guide || config_.room.extra.makeRail || config_.room.extra.rail || config_.room.extra.deadline != 0)
            throw std::invalid_argument("NetSeat：guide・道筋・対戦器の締め切りを木に直接渡せない");
        if (const char* why = beamConfigError(config_.room.extra, config_.mix, config_.stoppedClock))
            throw std::invalid_argument(why);
        if (config_.airRead > 0 && config_.airFrames > 0) throw std::invalid_argument("NetSeat：空中の読み足し（air）と引き直し（airFrames）は、一緒に使えない");
        if (config_.steerMicros < 0) config_.steerMicros = config_.stoppedClock ? 0 : STEER_MICROS;
        std::string why;
        waysReady(why); // （失敗は prepare が合図にする）
        room::Config rc = config_.room;
        rc.priority = room::priorityOf(rc); // （返しの読みにも、木と同じ優先度を付けるので、先に決める）
        rc.extra = beam::attach(rc.extra, config_.mix); // （席ごとに1つ。1つの Guide は1つの Search に付ける）
        beam_ = std::static_pointer_cast<beam::Guide>(rc.extra.guide);
        if (beam_ && !config_.mix.wait) startBeam(*beam_, rc, *config_.stats, !config_.stoppedClock);
        room_ = std::make_unique<room::ThinkRoom>(std::move(rc));
    }
    ~NetSeat() override { finish(); }

    void startRound(int seatIndex, uint64_t seed) override {
        PlacementAgent::startRound(seatIndex, seed);
        me_ = seatIndex;
        ++game_;
        room_->clear();
        room_->askFar(); // （前の局で渡せなかった重みを、もう一度頼む）
        room_->resume();
        chosen_ = chosenPair_ = calmPair_ = calmAsked_ = choiceWorldPair_ = -1;
        choiceWorldValid_ = false;
        lv39_.reset();
        roundSeed_ = seed;
        signature_ = ticket_ = olderSign_ = 0;
        held_.drop();
        predicted_ = Predicted{};
        pendingValid_ = false;
        fallback_ = 0;
        shallow_ = slow_ = dead_ = unlike_ = 0;
        refused_ = false;
        setup_ = nullptr; // （古い Setup は、部屋が指しているかもしれないので捨てない）
        used_ = room_->counts(), usedAt_ = 0;
        errorsAtStart_ = used_.errors;
        thirdAt_ = -1, thirdPair_ = -1;
        for (int& m : moves_) m = 0;
        missed_ = 0, recovered_ = metPair_ = nextFor_ = -1, waited_ = 0, nextAt_ = -1, airPair_ = -1, airLeft_ = 0, wayPair_ = -1, checked_ = 0;
        loosePair_ = -1, nextCount_ = 0, airWay_ = AirWay{}, aheadValid_ = aheadShort_ = aheadAgain_ = false;
        reading_ = false, try_ = AirTry{}, steer_ = Steer{}, shown_ = Shown{};
        olderTicket_ = 0, olderIncoming_ = 0, olderStale_ = false, postedBehind_ = 0, postedAhead_ = false, postedRival_.reset(), postedAt_ = 0;
        foreseen_ = postedMark_ = room::Mark{}, foreseenIncoming_ = 0, comparedPair_ = -1, comparedStage_ = 0;
        if (beam_) beamFailed_ = beam_->mine.failed, beamSeen_ = beamCounts();
        uint64_t mixed = seed * 0x9E3779B97F4A7C15ull + uint64_t(seatIndex);
        room_->seed(splitmix64(mixed)); // 局ごとの引き方
        farShown_ = false;
        farActive_.store(false, std::memory_order_relaxed);
        farChecked_.store(false, std::memory_order_relaxed);
        farWanted_.store(false, std::memory_order_relaxed);
        config_.source->windowOnly = !config_.see;
        config_.source->startRound(seatIndex, seed);
        forgot_ = config_.source->forgot();
        std::lock_guard<std::mutex> g(config_.stats->lock);
        ++config_.stats->rounds;
    }

    uint8_t frame(const ai::Observation& o) override {
        const auto begin = Clock::now();
        raw_ = &o;
        Clock::duration waited{};
        const auto probe = [&](int section) {
            if (config_.probe) config_.probe(section);
        };
        probe(0);
        try {
            if (config_.steerMicros > 0) filledFrame(o), steerOn(o);
            prepare(o);
            if (!refused_) {
                if (const uint32_t now = config_.source->forgot(); now != forgot_) forgot_ = now, forgetSeen();
                if (bothModels()) {
                    // 先の組が欠けると専用の網は弱くなる。欠けたら古い答えを捨て、8組そろうまで普通の網で読む。
                    const bool wanted = config_.source->farWanted();
                    const bool shown = config_.see && wanted && (!config_.room.farReady || config_.room.farReady->load()) && !room_->farMissing() && config_.source->showFar(o);
                    // そろった時は、知っている事が増えただけなので、根だけを渡し直す（専用の網の答えが線に届くまでは、持っている答えで決められる）。
                    if (shown != farShown_) {
                        farShown_ = shown;
                        if (!shown) forgetSeen();
                        else signature_ = 0, aheadValid_ = aheadAgain_ = pendingValid_ = false;
                    }
                    farWanted_.store(wanted, std::memory_order_relaxed);
                    farActive_.store(farShown_, std::memory_order_relaxed);
                    farChecked_.store(true, std::memory_order_relaxed);
                }
                read(); // （根を替える前に、いまの根の深い控えを受け取る）
                probe(1);
                config_.source->watch(o, *setup_);
                if (const uint32_t now = config_.source->forgot(); now != forgot_) forgot_ = now, forgetSeen();
                watch(o);
                lostAgain(o);
                follow(o);
                probe(2);
                aim(o);
                room_->keep();
                probe(3);
                if (config_.beforeChoose) {
                    const auto from = Clock::now();
                    config_.beforeChoose(*room_, o);
                    waited = Clock::now() - from;
                }
                read();
                probe(4);
                airStep(o);
            }
            if (config_.stoppedClock && refused_ && !o.rules.cancel && setup_ && o.self().phase == Phase::Next && o.self().wait == 1) {
                // Lv39 に渡した時も観測と世界の時計・規則を照合する。
                World observed;
                std::vector<Pair> pairs;
                readWorld(o, pairs, observed);
            }
            recover(o);
        } catch (const std::exception& e) {
            caught(e.what());
        }
        probe(5);
        // 作り直しの後に元の最速探索で道を上書きしない。
        fastestAgain = 0;
        uint8_t buttons = BTN_DOWN;
        try {
            // （自分の組が出るフレームに相手が窒息する時は、その組を動かす前に局が終わるので、手を選ばない）
            if (!(o.self().phase == Phase::Next && o.self().wait == 1 && config_.source->endsNow(o)))
                buttons = PlacementAgent::frame(o);
            probe(6);
            if (pendingValid_ && airPair_ < 0) postAfterPut();
            if (config_.source->broken()) signal(FALL_WORLD);
            if (room_->counts().errors > errorsAtStart_ || (beam_ && beam_->mine.failed > beamFailed_)) signal(FALL_EXCEPTION);
            if (room_->failed()) signal(FALL_ROOM);
        } catch (const std::exception& e) {
            caught(e.what());
        }
        raw_ = nullptr;
        probe(7);
        const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - begin - waited).count();
        if (us > config_.slowMicros && ++slow_ >= config_.slowLimit) signal(FALL_SLOW);
        std::lock_guard<std::mutex> g(config_.stats->lock);
        Stats& s = *config_.stats;
        ++s.frames;
        s.maxFrameMicros = std::max(s.maxFrameMicros, us);
        if (us > config_.slowMicros) ++s.slowFrames;
        // 組がまだ見えない間にも、読み落とし中の初手として下を残す。
        // （下を離す道の1フレーム目には足さない。足すと道から外れる）
        const Player& p = o.self();
        const bool loose = p.phase == Phase::Next && p.wait == 1 && loosePair_ == p.nextPair && targetPlacement() >= 0;
        if (o.state == RoundState::Playing && !p.field.dead() && !loose &&
            (p.phase != Phase::Control || targetPlacement() < 0)) buttons |= BTN_DOWN;
        return buttons;
    }

    // Lv39Ex へ戻す合図（この局で立った理由の旗。0：出ていない）。startRound で下ろす。
    uint32_t fallback() const { return fallback_; }
    bool hasChoiceFor(int pair) const { return chosenPair_ == pair; }
    void countdown(const ai::Observation& o) {
        // The opening position stays fixed until the first game frame.
        if (!ticket_) {
            frame(o);
            return;
        }
        read();
        room_->keep();
    }
    // 戻す前に呼ぶ：考える糸を止める（次の startRound で再開する）。
    void suspend() { room_->stop(); }
    bool usingFar() const { return farActive_.load(std::memory_order_relaxed); }
    bool farFallback() const {
        return farChecked_.load(std::memory_order_relaxed) && farWanted_.load(std::memory_order_relaxed) && !farActive_.load(std::memory_order_relaxed);
    }
    int64_t farFallbackPairs() const { return farFallbackPairs_.load(std::memory_order_relaxed); }
    room::ThinkRoom& room() { return *room_; }
    const std::shared_ptr<Stats>& stats() const { return config_.stats; }

protected:
    int choose(const ai::Observation& o, Pair pair, unsigned legal) override {
        const auto begin = Clock::now();
        const int me = o.me;
        int id = -1;
        From from = From::Lowest;
        choiceWorldValid_ = false;
        calmPair_ = -1, calmMark_ = 0, calmOwn_ = false, ownValue_ = 1, usual_ = -1;
        nextCount_ = 0, readOut_ = false, answerTicket_ = 0;
        int32_t trials = 0, carried = 0;
        bool rooted = false;
        World w;
        room::Mark chosenMark;
        Root root;
        try {
            // 時計を止めた試験だけ、Lv39 の手をここで待つ。実時間の交代は呼び手の担当。
            if (config_.stoppedClock && refused_ && !o.rules.cancel) {
                if (!lv39_) {
                    lv39_ = std::make_unique<Lv39Choice>();
                    lv39_->startRound(me, roundSeed_);
                }
                id = lv39_->decide(o, pair, legal);
                from = From::Lv39;
            } else if (!refused_ && setup_) {
                // （親が渡す o には「最速の道で読む」印が付くことがある。根は aim と同じ生の観測から作り、控えの印を合わせる）
                const ai::Observation& shown = raw_ && !o.ownAir && raw_->frame == o.frame && raw_->self().phase == o.self().phase ? *raw_ : o;
                if (rootAtSpawn(shown, choosePairs_, root)) {
                    w = root.world;
                    rooted = true;
                    const room::Mark mark = room::markOf(root, game_, uint32_t(o.self().phase == Phase::Control ? o.self().nextPair - 1 : o.self().nextPair));
                    chosenMark = mark;
                    read();
                    id = pickAnswer(mark, w.d.player[me].field, legal, from, trials, carried);
                    if (id >= 0 && nearEnd(answerValue_, false)) calm(w, me, legal);
                    if (id >= 0 && calmPair_ < 0) ownValue_ = answerValue_, ownFacts_ = factsOf(shown), usual_ = id;
                    if (id >= 0 && calmPair_ < 0 && nearEnd(ownValue_, true)) bindLost(lostMoves(w, me, legal, shown), w.d.player[me], pair);
                    if (calmPair_ >= 0) id = calmChoice(id, mark, w.d.player[me].field, pair, from, trials, carried);
                }
            }
        } catch (const std::exception& e) {
            caught(e.what());
            id = -1, from = From::Lowest, readOut_ = false;
        }
        bool heldOnly = false;
        if (id < 0 && from != From::Lv39 && !refused_ && setup_) { // 根が無い、またはその盤の控えが無い：見えている盤と組が同じ控えで答える
            try {
                read();
                id = pickAnswer(markSeen(o), o.self().field, openMoves(o.self(), legal), from, trials, carried);
                heldOnly = id >= 0;
            } catch (const std::exception& e) {
                caught(e.what());
                id = -1, from = From::Lowest, readOut_ = false;
            }
        }
        if (id < 0 || id >= PLACEMENTS || !(legal >> id & 1)) {
            from = From::Lowest, readOut_ = false, answerTicket_ = 0;
            if (rooted && config_.airRead > 0 && !postedMark_.samePlace(chosenMark)) post(root); // （渡してある根は、違う盤の物。空中の読み足しで、この盤を読む）
            const Timing& t = setup_ ? setup_->timing : o.timing;
            legal = openMoves(o.self(), legal);
            const unsigned reachable = reachableMoves(o.self().field, legal, t, o.rules.speedPercent);
            id = lowestMove(o.self().field, pair, reachable ? reachable : legal, o.rules);
            // （ぞろ目：同じ盤になるもう1つの向きの方が早ければ、そちら）
            if (setup_ && id >= 0 && pair.axis != EMPTY && pair.axis == pair.child && ((reachable ? reachable : legal) >> tree::twinOf(id) & 1)) {
                const int twin = tree::twinOf(id);
                const Way now = wayOf(o.self().field, id, *setup_), other = wayOf(o.self().field, twin, *setup_);
                const auto rank = [](const Way& w, int at) { return std::array<int, 3>{w.check, w.lock, at}; }; // （木と同じ順）
                if (other.check > 0 && (now.check <= 0 || rank(other, twin) < rank(now, id))) id = twin;
            }
        }
        chosen_ = id, chosenPair_ = o.self().phase == Phase::Control ? o.self().nextPair - 1 : o.self().nextPair;
        if (!refused_ && farWanted_.load(std::memory_order_relaxed) && !farShown_)
            farFallbackPairs_.fetch_add(1, std::memory_order_relaxed);
        if (rooted && id >= 0) choiceWorld_ = w, choiceWorldValid_ = true, choiceWorldPair_ = chosenPair_;
        // （②' は見えない組を引いて深く読んだ答えなので、浅い答えには数えない。数は stats の from[5] と記録に残る）
        // （今の根をもう読み切っている時も数えない：どこへ置いても負けが確定した組は、試行0で読み終わる）
        if ((from == From::Policy || from == From::Lowest) && !readOut_ && ++shallow_ >= config_.shallowLimit) signal(FALL_SHALLOW);
        if (from != From::Lowest || readOut_) dead_ = 0;
        else ++dead_;
        airPair_ = -1;
        if (config_.airFrames > 0 && rooted && !refused_ && id >= 0 && (from == From::Older || from == From::Policy || from == From::Lowest)) {
            airPair_ = chosenPair_, airSeen_ = markSeen(o), airLeft_ = config_.airFrames, airMark_ = chosenMark, airKind_ = from == From::Older ? 0 : 1, airSince_ = o.frame;
            std::lock_guard<std::mutex> g(config_.stats->lock);
            ++config_.stats->airWatched[airKind_];
        }
        const int64_t depth = answerTicket_ == ticket_ ? int64_t(trials) + carried : 0; // いまの根で読めている深さ
        const bool waitingThird = rooted && !(chosenMark.seen & 0xffff);
        reading_ = config_.airRead > 0 && rooted && !refused_ && id >= 0 && wantsMore(o) &&
                   (waitingThird || (!readOut_ && depth < config_.airLine));
        if (!reading_) givenUp(); // （読み足す組は、空中でも答えが来ないまま終わった時）
        if (reading_) {
            airPair_ = chosenPair_, airLeft_ = config_.airRead, airMark_ = chosenMark, airSince_ = o.frame, rivalMoves_ = o.opponent().moves, need_.fill(0), differed_ = false;
            airFrom_ = answerTicket_ == ticket_ ? depth : config_.minDepth;
            airSeen_ = markSeen(o), airBlind_ = from == From::Lowest;
            std::lock_guard<std::mutex> g(config_.stats->lock);
            ++config_.stats->moreWatched;
        }
        const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - begin).count();
        {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            Stats& s = *config_.stats;
            ++s.choices, ++s.from[int(from)], ++s.chooseCalls;
            s.maxChooseMicros = std::max(s.maxChooseMicros, us);
            if (us > 1000) ++s.slowChoose;
            if (!rooted) ++s.rootless, s.refusedChoices += refused_, s.rootlessHeld += heldOnly;
            if (rooted && from == From::Lowest) ++s.noneNoAnswer;
            if (id < 0 || !(legal >> id & 1)) ++s.illegal;
            s.depthSum += int64_t(trials) + carried;
            s.readOut += readOut_;
            const room::Counts used = room_->counts(); // （局の頭からの差。1組目は局の始まりから）
            if (s.log.size() < 20000) {
                s.log.push_back({game_, uint32_t(chosenPair_), from, trials, carried, id, o.frame, thirdPair_ == chosenPair_ && thirdAt_ >= 0 ? o.frame - thirdAt_ : -1});
                s.log.back().calm = calmMark_;
                s.log.back().read = int64_t(used.trials - used_.trials), s.log.back().restMillis = int32_t(std::max<int64_t>(0, int64_t(used.restMicros) - int64_t(used_.restMicros)) / 1000);
                s.log.back().roots = int32_t(used.posts - used_.posts), s.log.back().frames = int32_t(o.frame - usedAt_);
                if (beam_) {
                    const BeamCounts now = beamCounts();
                    PairLog& row = s.log.back();
                    row.beamArrived = int32_t(now.arrived - beamSeen_.arrived), row.beamDropped = int32_t(now.dropped - beamSeen_.dropped);
                    row.earlyHit = int32_t(now.hit - beamSeen_.hit), row.earlyMiss = int32_t(now.miss - beamSeen_.miss), row.earlyDropped = int32_t(now.wasted - beamSeen_.wasted);
                    row.beam = rooted ? beam_->state() : 0;
                    s.earlyHit += row.earlyHit, s.earlyMiss += row.earlyMiss, s.earlyDropped += row.earlyDropped;
                    beamSeen_ = now;
                }
            }
            used_ = used, usedAt_ = o.frame;
        }
        return id;
    }

    // 親が、決めた手 id の道を引く所（組が出る時と、空中の引き直し）。偽なら、親は続けて nearest を呼ぶ。
    bool sureWayTo(const ai::Observation& o, const PairControl& pose, int id, ai::InputPath& path) override {
        if (try_.ok && try_.frame == o.frame && try_.id == id && try_.pose == pose && o.self().phase == Phase::Control) { // （空中の読み足しで、いま引いたばかりの道）
            path = try_.path;
            rememberWay(o, pose, id, path, try_.kind);
            return true;
        }
        // （列の分からないおじゃまの上では、親が早い道を切る：PlacementAgent::fastestWays）
        if (fastestWays && o.self().phase != Phase::Control && setup_ && tableWay(o.self().field, id, *setup_, pose, path.buttons)) {
            if (const plan::Kind kind = playsAsIs(o, pose, id, path); kind != plan::Kind::None) {
                rememberWay(o, pose, id, path, kind);
                return true;
            }
        }
        if (plan::Deadline* limit = steerLimit(o)) {
            if (o.self().phase != Phase::Control) { // 出るフレームが抜けていた組：この道は送られないので、軽い探し方で済めばそれを使う
                if (steer_.filled && lightWay(o, pose, id, path)) return true;
            } else {
                // （後から埋めたフレーム・使い切った後・まだ決めていない組（親が、前の組の手への道を頼む）では、探さない）
                if (steer_.filled || limit->cut || chosenPair_ != steer_.pair) return holdDown(path);
                const auto from = Clock::now();
                const plan::Kind kind = plan::timedWay(o.self().field, pose, id, clockOf(o), o.rules.speedPercent, config_.states, ways(), *limit, steer_.none, path);
                steered(from, kind != plan::Kind::None);
                if (kind == plan::Kind::None) return limit->cut && holdDown(path);
                rememberWay(o, pose, id, path, kind);
                return true;
            }
        }
        if (!PlacementAgent::sureWayTo(o, pose, id, path)) path.buttons.clear(), path.softDropRows = 0;
        const plan::Kind kind = plan::ownWay(o.self().field, pose, id, clockOf(o), o.rules.speedPercent, config_.states, path);
        if (kind == plan::Kind::None) return false;
        rememberWay(o, pose, id, path, kind);
        return true;
    }

    // 選んだ手へ行けない時の、代わりの手（控えの次の手、列の近い手の順。窒息する手は、ほかに届く手が無い時だけ）。
    int nearest(const ai::Observation& o, const PairControl& pose, int id, ai::InputPath& path) override {
        const Player& p = o.self();
        const int pair = pairOf(p);
        const Pair two = o.mine().known(pair) ? o.mine().pair(pair) : Pair{EMPTY, EMPTY};
        plan::Deadline* limit = p.phase == Phase::Control ? steerLimit(o) : nullptr;
        const auto from = Clock::now();
        int order[2 * PLACEMENTS + 1], count = 0;
        if (two.axis != EMPTY && two.axis == two.child) order[count++] = tree::twinOf(id); // （ぞろ目：同じ盤になるもう1つの向きを先に試す）
        const unsigned calmed = openMoves(p, 0); // （窒息が決まっている組：何も消えない手を、先に全部試す）
        for (int k = 0; calmed && k < nextCount_; ++k)
            if (calmed >> next_[k] & 1) order[count++] = next_[k];
        for (unsigned left = calmed; left; left &= left - 1) order[count++] = std::countr_zero(left);
        for (int k = 0; k < (pair == chosenPair_ && !calmed ? nextCount_ : 0); ++k) order[count++] = next_[k];
        const plan::Other got = plan::otherWay(p.field, pose, id, two, clockOf(o), o.rules.speedPercent, config_.states, order, count, path, limit, limit ? &steer_.none : nullptr);
        if (limit) steered(from, got.id >= 0);
        if (got.id < 0 && limit && limit->cut) return holdDown(path), id;
        if (got.id >= 0) rememberWay(o, pose, got.id, path, got.kind);
        return got.id;
    }

private:
    // ---- 空中の引き直しの、時間の上限 ----
    struct Steer { // 1つの標本の分（標本の無い席では、1フレームの分）
        int64_t at = -1;  // 標本の番号
        int pair = -1;
        plan::Deadline limit;
        unsigned none = 0; // 全部下の道が無いと分かった手
        bool filled = false; // いまのフレームは、抜けた分を後から埋めた物
        bool again = false;  // まだ道が無い（下を押している）。次の標本で続ける
        bool counted = false;
        int64_t micros = 0, frame = -1; // 使った時間、最後に道を頼まれたフレーム
    };
    // 空：時間の上限は無い。
    plan::Deadline* steerLimit(const ai::Observation& o) {
        if (config_.steerMicros <= 0) return nullptr;
        const bool filled = filledFrame(o);
        const int64_t at = shown_.serial >= 0 ? shown_.serial : o.frame;
        const int pair = pairOf(o.self());
        if (steer_.at != at || steer_.pair != pair) {
            const bool same = steer_.at == at, on = steer_.again && steer_.pair == pair; // （none は、下を押して続けている間だけ残す）
            const plan::Deadline limit = same ? steer_.limit : plan::Deadline{Clock::now() + std::chrono::microseconds(config_.steerMicros)};
            steer_ = Steer{at, pair, limit, on ? steer_.none : 0, false, on};
        }
        steer_.filled = filled, steer_.frame = o.frame;
        return &steer_.limit;
    }
    // o は、抜けた分を操作部が後から埋めたフレームか。1つの標本で呼ばれる最後のフレームが標本その物なので、その時計との差（いつも同じ）と比べる。
    struct Shown {
        WorldSource::Fed fed;
        int64_t serial = -1, frame = 0, apart = 0;
        bool known = false;
    };
    bool filledFrame(const ai::Observation& o) {
        const WorldSource::Fed fed = config_.source->fed();
        if (fed.serial < 0) return false;
        if (shown_.serial >= 0 && fed.serial != shown_.serial) shown_.apart = shown_.fed.tick - shown_.frame, shown_.known = true;
        shown_.serial = fed.serial, shown_.fed = fed, shown_.frame = o.frame;
        return shown_.known && fed.tick - o.frame > shown_.apart;
    }
    // このフレームは下を押し、次に今の姿から引き直す（狙う手はそのまま）。
    bool holdDown(ai::InputPath& path) {
        path.buttons.assign(1, uint8_t(BTN_DOWN)), path.softDropRows = 0;
        steer_.again = true;
        std::lock_guard<std::mutex> g(config_.stats->lock);
        config_.stats->steerFilled += steer_.filled;
        return true;
    }
    // 出る姿から、全部下の道を軽く探す（空中で引いてみる時と同じ上限）。
    bool lightWay(const ai::Observation& o, const PairControl& pose, int id, ai::InputPath& path) {
        if (!plan::waits::quickestDown(o.self().field, pose, placement(id), clockOf(o), o.rules.speedPercent, std::min(config_.airStates, config_.states), path)) return false;
        rememberWay(o, pose, id, path, plan::Kind::Down);
        return true;
    }
    void steered(std::chrono::steady_clock::time_point from, bool found) {
        const bool first = !steer_.micros, cut = steer_.limit.cut && !std::exchange(steer_.counted, steer_.limit.cut);
        steer_.micros += 1 + std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - from).count();
        steer_.again = steer_.limit.cut && !found;
        std::lock_guard<std::mutex> g(config_.stats->lock);
        config_.stats->steers += first, config_.stats->steerMicros = std::max(config_.stats->steerMicros, steer_.micros);
        config_.stats->steerCut += cut, config_.stats->steerNone += cut && !found;
    }
    // 道が無いまま下を押していた組を、今の姿から引き直す。
    void steerOn(const ai::Observation& o) {
        const Player& p = o.self();
        if (!steer_.again || steer_.frame >= o.frame) return;
        if (o.state != RoundState::Playing || p.phase != Phase::Control || p.pair.locked || pairOf(p) != steer_.pair || targetPlacement() < 0) steer_.again = false;
        else steer(o);
    }

    static int pairOf(const Player& p) { return p.phase == Phase::Control ? p.nextPair - 1 : p.nextPair; }

    // 道を数える時計：渡された時計の、着地の残りの最短だけを、木と同じ値（実機の1フレーム）にした物。
    Timing clockOf(const ai::Observation& o) const {
        Timing t = o.timing;
        if (setup_) t.lockWait = setup_->timing.lockWait;
        return t;
    }
    // path.buttons が、今の姿から手 id へそのまま届くか（Down：全フレームで下を押す、Loose：下を離すフレームがある、None：届かないか、何も押さないフレームがある）。
    // 届けば、下入力の点も入れる。
    plan::Kind playsAsIs(const ai::Observation& o, const PairControl& pose, int id, ai::InputPath& path) const {
        const auto played = plan::waits::run(o.self().field, pose, placement(id), clockOf(o), o.rules.speedPercent, path.buttons);
        path.softDropRows = played.soft;
        return !played.ok || played.idle || played.locked ? plan::Kind::None : played.downless ? plan::Kind::Loose : plan::Kind::Down;
    }

    // 使うと決まった道を控える。
    void rememberWay(const ai::Observation& o, const PairControl& pose, int id, ai::InputPath& path, plan::Kind kind) {
        ai::omitBlockedTurns(o.self().field, pose, clockOf(o), o.rules.speedPercent, path.buttons);
        const Player& p = o.self();
        const bool air = p.phase == Phase::Control;
        const int pair = pairOf(p);
        loosePair_ = kind == plan::Kind::Loose ? pair : -1;
        {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            Stats& s = *config_.stats;
            ++s.ways[air][int(kind)];
            if (!s.log.empty() && s.log.back().game == game_ && int(s.log.back().pair) == pair) {
                PairLog& row = s.log.back();
                (air ? row.airWay : row.way) = int32_t(kind), row.placed = id == row.move ? -1 : id;
            }
        }
        const auto played = plan::waits::run(p.field, pose, placement(id), clockOf(o), o.rules.speedPercent, path.buttons);
        if (choiceWorldValid_ && !o.ownAir && p.phase == Phase::Next && p.nextPair == chosenPair_) {
            chosen_ = id;
            const Way way{int16_t(played.check), int16_t(played.lock), int16_t(played.soft)};
            way_ = way, wayPair_ = chosenPair_;
            predict(o, choiceWorld_, id, &way);
            choiceWorldValid_ = false;
        }
        if (air) airWay_ = {pair, id, o.frame, played.check, played.lock, played.soft, p.scoring.score};
    }

    // 空中で、親が別の手へ替えていた（引き直しで、選んだ手へ行けなくなった）：根に使う手と時刻を、今の姿からの道に合わせる。
    // （合わせないと、固定するまで、置かない手を置いた後の盤を考え続ける。同じ手のまま道だけ替わった時は、根を入れ替えない）
    void follow(const ai::Observation& o) {
        const Player& p = o.self();
        const int target = targetPlacement();
        if (o.state != RoundState::Playing || p.phase != Phase::Control || p.pair.locked || target < 0 || target == chosen_ || chosenPair_ != p.nextPair - 1) return;
        if (reading_) stopReading(); // （道から外れた組は、いまの手で決まり）
        {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            ++config_.stats->follows;
        }
        retarget(o, target);
    }
    // 決めた手と、いま向かっている道（空中で引き直してあれば、その道。同じ手のままでも、終わる時刻は変わる）。
    WorldSource::Placed decided() const {
        if (airWay_.pair == chosenPair_ && airWay_.id == chosen_) return {chosenPair_, chosen_, {int16_t(airWay_.check), int16_t(airWay_.lock), int16_t(airWay_.soft)}, airWay_.frame, airWay_.score};
        return {chosenPair_, chosen_, wayPair_ == chosenPair_ ? way_ : Way{}};
    }
    // 空中で向かう手が target に替わった後：根に使う手・時刻と予測を、いま引いた道（airWay_）に合わせる。
    void retarget(const ai::Observation& o, int target) {
        chosen_ = target, wayPair_ = -1, signature_ = 0;
        predicted_ = Predicted{}, pendingValid_ = false, aheadValid_ = aheadShort_ = aheadAgain_ = false; // （置かない手の予測）
        if (airWay_.pair != chosenPair_ || airWay_.id != target) return; // （aim が、道の表の時刻で置く）
        World w;
        std::vector<Pair> pairs;
        if (!readWorld(o, pairs, w)) return;
        const ai::DuelPlayer& d = w.d.player[o.me];
        if (d.phase != ai::DuelPhase::Control || d.spawnFrame < 0) return;
        const int from = int(airWay_.frame - d.spawnFrame);
        way_ = {int16_t(from + airWay_.check), int16_t(from + airWay_.lock), int16_t(airWay_.soft + airWay_.score - d.scoring.score)};
        wayPair_ = chosenPair_;
        w.known = std::max(w.known, std::min(int(pairs.size()), windowKnown(w.d)));
        predict(o, w, target, &way_);
        pendingValid_ = false; // （この後の aim が、置いた後の根を渡す）
    }

    using Clock = std::chrono::steady_clock;
    struct Predicted {
        bool lock = false, spawn = false;
        int moves = 0, nextPair = 0;
        int64_t lockAt = 0, spawnAt = 0;
        GameField locked, atSpawn;
        bool randomColumns = false, attacked = false;
        int opMoves = 0;
        World afterPut;
    };
    struct AirWay { // 空中で引き直した道（引いたフレームから数えた確かめ・固定、引いた時の点）
        int pair = -1, id = -1;
        int64_t frame = 0;
        int check = 0, lock = 0, soft = 0, score = 0;
    };
    struct BeamCounts {
        int64_t arrived = 0, dropped = 0, hit = 0, miss = 0, wasted = 0;
    };
    BeamCounts beamCounts() const { return {beam_->mine.arrived, beam_->mine.dropped, beam_->mine.earlyHit, beam_->mine.earlyMiss, beam_->mine.earlyDropped}; }

    void signal(uint32_t reason) {
        if (fallback_ & reason) return;
        fallback_ |= reason;
        std::lock_guard<std::mutex> g(config_.stats->lock);
        ++config_.stats->signals;
        config_.stats->reasons |= reason;
    }
    void caught(const char* what) {
        {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            if (config_.stats->exceptions++ < 5) std::fprintf(stderr, "NetSeat：例外 %s\n", what);
        }
        signature_ = 0; // （次のフレームに根を作り直す）
        signal(FALL_EXCEPTION);
    }
    void refuse(const char* why) {
        refused_ = true;
        signal(FALL_RULES);
        std::fprintf(stderr, "NetSeat：規則が合わない（%s）\n", why);
        std::lock_guard<std::mutex> g(config_.stats->lock);
        ++config_.stats->refusals;
    }

    static bool sameRules(const Rules& a, const Rules& b) {
        return a.colorsInPlay() == b.colorsInPlay() && a.palette == b.palette && a.cancel == b.cancel && a.marginSeconds == b.marginSeconds &&
               a.marginStepSeconds == b.marginStepSeconds && a.clearCount == b.clearCount;
    }

    // 規則と時計を用意する。局の途中で色などが変わったら、作り直して木を消す。
    void prepare(const ai::Observation& o) {
        if (refused_) return;
        if (o.ownTsumo) { // 両席は同じ列を引く前提
            const size_t n = std::min(o.tsumo.pairs.size(), o.tsumo1.pairs.size());
            size_t i = std::min(checked_, n); // （先の組の読み取りを切った時や、読み直した時は、知っている列が短くなる）
            for (; i < n; ++i)
                if (o.tsumo.pairs[i].axis != o.tsumo1.pairs[i].axis || o.tsumo.pairs[i].child != o.tsumo1.pairs[i].child) break;
            checked_ = i;
            // （1フレームだけの読み違いは、次のフレームで直る。続けて違った時だけ、規則違いにする）
            if (i == n) unlike_ = 0;
            else if (++unlike_ >= 2) return refuse("両席の組の列が違う");
        }
        if (setup_ && sameRules(setup_->rules, o.rules)) return;
        std::string why;
        if (!o.rules.cancel) {
            if (!config_.stoppedClock) return refuse("キャンセル無し");
            setups_.push_back(std::make_unique<Setup>(config_.source->setup(o)));
            setup_ = setups_.back().get();
            return refuse("キャンセル無し");
        }
        if (!waysReady(why)) return refuse(why.c_str());
        if (o.players != 2) return refuse("2人の対局でない");
        if (o.rules.colorsInPlay() != 4) return refuse("色数が4でない");
        auto next = std::make_unique<Setup>(config_.source->setup(o));
        if (config_.rivalDrop) next->dropSeat = 1 - o.me;
        if (!waysFit(*next)) return refuse("道の表が合わない");
        const bool changed = setup_ != nullptr;
        Rules recoloured = o.rules;
        if (changed) recoloured.palette = setup_->rules.palette;
        const bool onlyColours = changed && sameRules(setup_->rules, recoloured); // 使う色の見込みだけが違う（まだ見えていなかった色が、初めて見えた）
        setups_.push_back(std::move(next));
        setup_ = setups_.back().get();
        if (changed) {
            room_->clear();
            signature_ = olderSign_ = 0;
            // （色の見込みだけの違いは、3組目が見えた時＝出る直前に起こる。盤と組が同じ控えは、新しい木の答えが出るまでの代わりに残す）
            if (!onlyColours) held_.drop();
            aheadValid_ = aheadShort_ = aheadAgain_ = pendingValid_ = false; // （前の規則の姿）
            if (reading_) stopReading();
        }
    }

    void read() {
        room::Answer a;
        if (room_->latest(a) != room::Match::None) held_.take(a);
    }

    // 控えの手のうち、打てて、道がある最初の手。byPrior：訪問が無いので方策の高い順。
    int moveOf(const room::Answer& a, const GameField& field, unsigned legal, bool byPrior) {
        unsigned used = 0;
        for (;;) {
            int best = -1;
            for (int k = 0; k < a.count; ++k) {
                const int id = a.move[k].id;
                if (id < 0 || !(legal >> id & 1) || (used >> k & 1)) continue;
                if (best < 0) best = k;
                else if (byPrior && a.move[k].prior > a.move[best].prior) best = k;
            }
            if (best < 0) return -1;
            used |= 1u << best;
            const int id = a.move[best].id;
            if (!env::floatingColumns(field) || env::hasWay(env::wayClock(setup_->timing, setup_->rules.speedPercent), field, id)) return id;
            std::lock_guard<std::mutex> g(config_.stats->lock);
            ++config_.stats->noWay;
        }
    }

    int pickAnswer(const room::Mark& mark, const GameField& field, unsigned legal, From& from, int32_t& trials, int32_t& carried) {
        const room::Answer* use = pickHeld(held_, ticket_, mark, config_.minTrials, config_.minDepth, from);
        if (from == From::Policy && held_.last.ticket == ticket_ && held_.last.count > 0) {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            ++config_.stats->shallowCurrent;
        }
        if (!use) return -1;
        trials = use->trials, carried = use->carried, answerTicket_ = use->ticket, answerValue_ = use->value;
        const bool byPrior = depthOf(*use) <= 0;
        const int id = moveOf(*use, field, legal, byPrior);
        if (id < 0) return from = From::Lowest, -1;
        if (use == &held_.previous || use == &held_.previousOlder) {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            ++config_.stats->previousRival;
        }
        // 選んだ手へ行けない時のために、控えの手をよい順に持つ（nearest）。
        nextCount_ = 0;
        float prior[PLACEMENTS];
        for (int k = 0; k < use->count; ++k) {
            const room::RankedMove& m = use->move[k];
            if (m.id < 0 || m.id >= PLACEMENTS) continue;
            int at = nextCount_++;
            for (; byPrior && at > 0 && prior[at - 1] < m.prior; --at) next_[at] = next_[at - 1], prior[at] = prior[at - 1];
            next_[at] = m.id, prior[at] = m.prior;
        }
        readOut_ = use->ticket == ticket_ && (use->flags & room::FINISHED) && !(use->flags & room::ERRORED);
        return id;
    }

    // ---- どちらかの窒息が決まっている組（calmend・lostend。real/last_moves.h） ----
    // 答えの勝率 value が、判じる線に届いているか（own：自席の窒息）。
    bool fireAllowed() const {
        return config_.fireLost && config_.fireLost->load(std::memory_order_relaxed);
    }
    bool nearEnd(float value, bool own) const {
        if (!own) return config_.calmEnd && value >= config_.calmLine;
        return config_.lostEnd && value <= 1 - config_.calmLine && !fireAllowed();
    }
    void counted(Stats::Ends& s, std::chrono::steady_clock::time_point from, bool asked, bool sure, bool used, bool cut) {
        const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - from).count();
        std::lock_guard<std::mutex> g(config_.stats->lock);
        s.asked += asked, s.certain += sure, s.used += used, s.cut += cut, s.micros += us, s.most = std::max(s.most, us);
    }
    // 出た所の世界 w で、相手の窒息を判じ、決まっていれば、何も消えない手（calmMoves_）を控える。
    void calm(const World& w, int me, unsigned legal) {
        const ai::DuelPlayer& p = w.d.player[me];
        calmAsked_ = p.nextPair - 1;
        const auto begin = Clock::now();
        const bool sure = last_.certain(w, me, config_.calmSteps, config_.stoppedClock ? 0 : config_.calmMicros);
        unsigned moves = 0;
        Pair pairs[3]{};
        if (sure) {
            int count = 0;
            for (const int first = p.nextPair - 1; count < 3 && first + count < w.known; ++count) pairs[count] = pairAt(w, first + count);
            if (count) moves = plainMoves(p.field, quietMoves(p.field, pairs, count, reachableMoves(p.field, legal, setup_->timing, setup_->rules.speedPercent), false, false, setup_->rules.clearCount));
        }
        if (moves) calmPair_ = p.nextPair - 1, calmMoves_ = moves, calmField_ = p.field, calmHand_ = pairs[0], calmOwn_ = false, calmMark_ = 1;
        counted(config_.stats->ends[0], begin, last_.steps > 0, sure, moves != 0, last_.cut);
    }

    // 自席の窒息が決まっている時に使ってよい、何も消えない手（0：決まっていないか、そういう手が無い）。窒息しない手が無ければ、窒息する手でもよい。
    // o：見えている姿。exact でない席では、世界の自席の盤がそれと違う間は「決まっていない」とし、確定の数も、読めている分までしか数えない。
    unsigned lostMoves(const World& w, int me, unsigned legal, const ai::Observation& o) {
        const ai::DuelPlayer& p = w.d.player[me];
        const bool exact = config_.source->exact();
        if (!exact && !(p.field == o.self().field)) return 0;
        const auto begin = Clock::now();
        const bool sure = loss_.certain(w, me, exact, config_.calmSteps,
                                        config_.stoppedClock ? 0 : config_.calmMicros,
                                        exact ? 1 << 30 : config_.source->sureAbove(o)) &&
                          loss_.firstToLose(w, me, legal);
        unsigned moves = 0;
        if (sure) {
            const Pair pair = handOf(w, me);
            const unsigned open = reachableMoves(p.field, legal, setup_->timing, setup_->rules.speedPercent);
            moves = plainMoves(p.field, quietMoves(p.field, &pair, 1, open, false, false, setup_->rules.clearCount));
            if (!moves) moves = quietMoves(p.field, &pair, 1, open, false, true, setup_->rules.clearCount);
        }
        counted(config_.stats->ends[1], begin, loss_.steps > 0, sure, moves != 0, loss_.cut);
        return moves;
    }
    bool bindLost(unsigned moves, const ai::DuelPlayer& p, Pair pair) {
        if (moves) calmPair_ = p.nextPair - 1, calmMoves_ = moves, calmField_ = p.field, calmHand_ = pair, calmOwn_ = true, calmMark_ = 3;
        return moves != 0;
    }
    // 自席の窒息を判じる元になる、見えている事の要約。
    uint64_t factsOf(const ai::Observation& o) const {
        uint64_t m = 0x9E3779B97F4A7C15ull;
        const auto mix = [&](uint64_t v) { m = (m ^ v) * 0x100000001B3ull, m ^= m >> 29; };
        const Player &p = o.self(), &q = o.opponent();
        const int first = pairOf(p);
        for (int k = 0; k < 3; ++k) mix(o.mine().known(first + k) ? room::pairDigest(o.mine().pair(first + k)) : 0);
        if (p.phase == Phase::Control) mix(room::pairDigest(p.colors));
        for (const Player* s : {&p, &q}) {
            mix(room::boardDigest(s->field)), mix(uint64_t(s->phase == Phase::Dead)), mix(uint64_t(s->scoring.allClear));
            mix(uint64_t(s->incoming.confirmed) << 32 | uint32_t(s->incoming.pending)), mix(uint64_t(s->incoming.total()) << 8 | uint64_t(s->incoming.chainDone)), mix(uint64_t(s->incoming.confirmAt));
        }
        mix(uint64_t(q.moves) << 8 | uint64_t(q.chain.chains));
        if (!config_.source->exact()) mix(uint64_t(config_.source->sureAbove(o)));
        return m | 1;
    }
    // 空中で、判じた元が変わった時。
    void lostAgain(const ai::Observation& o) {
        const Player& p = o.self();
        const int target = targetPlacement();
        if (!config_.lostEnd || !setup_ || o.state != RoundState::Playing || p.phase != Phase::Control || p.pair.locked || p.nextPair - 1 != chosenPair_ || target < 0 || filledFrame(o)) return;
        const bool bound = calmOwn_ && calmPair_ == chosenPair_;
        const bool allowed = fireAllowed();
        if (allowed && !bound) {
            ownFacts_ = 0;
            return;
        }
        const Pair hand = p.colors;
        const auto fires = [&](int id) { return !quietMoves(p.field, &hand, 1, 1u << id, false, true, setup_->rules.clearCount); };
        if (!bound && (calmPair_ == chosenPair_ || ownValue_ > 1 - config_.calmLine || !fires(target))) return;
        const uint64_t facts = allowed ? 0 : factsOf(o);
        if (!allowed && facts == ownFacts_ && (!bound || config_.source->exact())) return;
        ownFacts_ = facts;
        const unsigned legal = legalPlacements(p.field);
        World w;
        std::vector<Pair> pairs;
        const bool made = !allowed && readWorld(o, pairs, w) &&
                          w.d.player[o.me].phase == ai::DuelPhase::Control && w.d.player[o.me].nextPair == p.nextPair;
        if (made) w.known = std::max(w.known, std::min(int(pairs.size()), windowKnown(w.d)));
        const unsigned moves = made ? lostMoves(w, o.me, legal, o) : 0;
        int id = -1;
        From from;
        const room::Answer* const use = pickHeld(held_, ticket_, markSeen(o), config_.minTrials, config_.minDepth, from);
        if (bindLost(moves, w.d.player[o.me], hand)) {
            if (!(moves >> target & 1)) {
                if (!bound) usual_ = target; // （縛りが外れた時に戻る手）
                unsigned left = moves;
                for (int tries = 0; left && tries < LOST_TRIES; ++tries) { // （読みの良い順、無ければ低く置ける順に、届く手を探す）
                    int next = use ? moveOf(*use, p.field, left, depthOf(*use) <= 0) : -1;
                    if (next < 0) next = lowestMove(p.field, hand, left, setup_->rules);
                    if (turnTo(o, next)) { id = next; break; }
                    left &= ~(1u << next);
                }
                if (id < 0) calmPair_ = -1, calmOwn_ = false; // （届く手が無い）
            }
        } else if (bound) { // もう決まっていない：いつもの手へ戻す
            calmPair_ = -1, calmOwn_ = false;
            plan::Deadline* limit = steerLimit(o);
            unsigned left = legal & ~(1u << target);
            const auto attempt = [&](int next) {
                if (next < 0 || !(left >> next & 1)) return false;
                left &= ~(1u << next);
                if (plan::suffocates(p.field, next, hand) || !restoreWay(o, next, limit)) return false;
                if (!applyTurn(o, next)) return false;
                id = next;
                return true;
            };
            const auto ranked = [&](unsigned moves) {
                return use ? moveOf(*use, p.field, moves, depthOf(*use) <= 0) : -1;
            };
            if (!attempt(ranked(legal)) && !attempt(usual_)) {
                while (left && !(limit && limit->stops())) {
                    const int next = ranked(left);
                    if (next < 0 || attempt(next)) break;
                }
            }
        }
        std::lock_guard<std::mutex> g(config_.stats->lock);
        Stats::Ends& s = config_.stats->ends[1];
        ++s.again, s.freed += bound && calmPair_ < 0, s.late += id >= 0 && calmPair_ >= 0;
        if (config_.stats->log.empty() || int(config_.stats->log.back().pair) != chosenPair_) return;
        PairLog& row = config_.stats->log.back();
        row.calm = calmPair_ < 0 ? bound ? 5 : row.calm : id >= 0 ? 4 : std::max(row.calm, 3);
        if (id >= 0) {
            row.switched = id;
            if (bound && calmPair_ < 0) {
                const Way direct = wayOf(p.field, id, *setup_);
                const auto spawn = made ? w.d.player[o.me].spawnFrame : -1;
                if (spawn >= 0 && direct.check > 0)
                    row.airLost = std::max(0, int(o.frame - spawn) + airWay_.check - direct.check);
            }
        }
    }
    // Only the release of an own-loss restriction may lift Down during a turn.
    bool restoreWay(const ai::Observation& o, int id, plan::Deadline* limit) {
        if (limit && limit->stops()) return false;
        const Player& p = o.self();
        const Timing timing = clockOf(o);
        const int speed = o.rules.speedPercent;
        const Placement target = placement(id);
        try_ = AirTry{};
        try_.id = id, try_.frame = o.frame, try_.pose = p.pair;
        auto& path = try_.path;
        // Keep a valid direct route instead of discarding it when adding Down changes the lock.
        ai::InputPlanner planner;
        planner.waitQuickLock = true;
        ai::InputPath direct;
        if (planner.plan(p.field, p.pair, target, timing, speed, direct)) {
            if (!plan::waits::withDown(p.field, p.pair, target, timing, speed, direct.buttons, path)) {
                plan::waits::fill(p.field, p.pair, target, timing, speed, direct.buttons, 0, limit);
                if (playsAsIs(o, p.pair, id, direct) != plan::Kind::None) path = std::move(direct);
            }
        }
        if (path.buttons.empty()) {
            if (limit && limit->stops()) return false;
            ai::FastestSearch search;
            search.everyWay = true;
            if (limit) search.until = limit->until;
            search.maxStates = std::min(config_.airStates, config_.states);
            ai::WayBound bound;
            constexpr int latest = WaySearch::LATEST;
            if (!plan::waits::mayEnd(search, bound, p.field, p.pair, target, timing, speed, latest)) return false;
            int end = 0;
            const auto find = [&](bool down, int horizon) {
                if (limit && limit->stops()) return false;
                search.downAlways = down;
                return search.find(p.field, p.pair, target, timing, speed, horizon, path.buttons,
                                   path.softDropRows, end);
            };
            // Retry a capped Down search before allowing more inputs. Keep the usual order for
            // short searches. On a cutoff, prioritize poses near the goal in the remaining time.
            const int initial = search.maxStates;
            const int full = std::max(config_.states, ai::FASTEST_READ_STATES);
            bool down = find(true, latest);
            if (!down && search.gaveUp && !search.timedOut) {
                search.maxStates = full;
                down = find(true, latest);
            }
            search.maxStates = initial;
            if (!down && !find(false, latest)) {
                if (!search.gaveUp || search.timedOut) return false;
                // Scale the horizon too so the ordering cannot prune a route that finishes within latest.
                constexpr int scale = 3;
                struct NearGoal final : ai::FastestSearch::Bound {
                    const ai::WayBound& bound;
                    explicit NearGoal(const ai::WayBound& b) : bound(b) {}
                    int operator()(const PairControl& pose) const override { return scale * bound(pose); }
                } nearGoal(bound);
                if (search.bound) search.bound = &nearGoal;
                search.maxStates = full;
                if (!find(false, scale * latest)) return false;
            }
        }
        try_.kind = playsAsIs(o, p.pair, id, path);
        if (try_.kind == plan::Kind::None) return false;
        return try_.ok = true;
    }
    bool turnTo(const ai::Observation& o, int id) {
        return tryWay(o, id) && applyTurn(o, id);
    }
    bool applyTurn(const ai::Observation& o, int id) {
        recoverKnownPair(o, id);
        try_.ok = false;
        if (targetPlacement() != id) return false;
        if (reading_) stopReading();
        retarget(o, id);
        return true;
    }
    static constexpr int LOST_TRIES = 4; // 道を引いてみる手の数（1フレームの中なので）
    // いつもの手 id が消える手なら、同じ控えの、何も消えない手の中から選び直す。控えにその手が無ければ、低く置ける手。
    // （答えは来ているので、呼ぶ側の from は変えない。④にすると、答えの無い組に数えられ、3組続くと控えに替わってしまう）
    int calmChoice(int id, const room::Mark& mark, const GameField& field, Pair pair, From from, int32_t& trials, int32_t& carried) {
        if (id < 0 || (calmMoves_ >> id & 1)) return id;
        int other = pickAnswer(mark, field, calmMoves_, from, trials, carried);
        if (other < 0) other = lowestMove(field, pair, calmMoves_, setup_->rules);
        ++calmMark_;
        std::lock_guard<std::mutex> g(config_.stats->lock);
        ++config_.stats->ends[calmOwn_].turned;
        return other;
    }
    // p のいまの組に使ってよい手：消えない手だけから選ぶ組ならその手、ほかは usual のまま。
    // （判じた後に、自分に向かうおじゃまが見えたか（相手の窒息を判じた時）、組の色が読み直されたら、判じの元が違っていた。その組も、ふつうに選ぶ）
    unsigned openMoves(const Player& p, unsigned usual) const {
        const bool same = calmPair_ >= 0 && calmPair_ == pairOf(p) && p.field == calmField_ && (calmOwn_ || !p.incoming.total()) &&
                          (p.phase != Phase::Control || (p.colors.axis == calmHand_.axis && p.colors.child == calmHand_.child));
        return same ? calmMoves_ : usual;
    }

    // 同じ標本からの作り直しを1回だけ許す。例外は戻す合図に残し、壊れた途中結果は渡さない。
    bool readWorld(const ai::Observation& o, std::vector<Pair>& pairs, World& w) {
        bool made = false;
        config_.source->placed = {};
        if (const Player& p = o.self(); p.phase != Phase::Control && chosen_ >= 0 && chosenPair_ == p.nextPair - 1)
            config_.source->placed = decided();
        try {
            made = config_.source->world(o, *setup_, pairs, w);
        } catch (const std::exception& e) {
            caught(e.what());
            made = config_.source->world(o, *setup_, pairs, w);
        }
        if (made) seeMore(o, pairs, w), trueBoard(o, w);
        return made;
    }
    // 追加の読み取りが入の時だけ観測に入っている物を World に渡す。
    // 先の組は、窓より FAR_LEAST 組以上多い時だけ使う（読み取りは、一度に何組も来る。標本の1〜2フレームのずれを、先の組と取り違えない）。
    static constexpr int FAR_LEAST = 4;
    // 普通の重みのほかに、先の組を見る専用の重みも使う席か。降る列まで網に見せるのは専用の重みだけ（普通の重みは、それを見ずに学んである）。
    bool bothModels() const { return config_.room.farEvaluator || config_.room.loadFar; }
    void seeMore(const ai::Observation& o, std::vector<Pair>& pairs, World& w) const {
        w.farShown = config_.see && farShown_ && int(pairs.size()) >= pairOf(o.self()) + BAND;
        w.knownOrder = bothModels() ? w.farShown : config_.see && config_.knownOrder;
        if (w.farShown) w.beyond = true, w.known = int(pairs.size());
        if (!config_.see) {
            const int limit = windowKnown(w.d);
            if (int(pairs.size()) > limit) pairs.resize(size_t(limit));
            w.seen = pairs.data(), w.known = std::min(w.known, limit), w.beyond = false;
            for (int i = 0; i < 2; ++i)
                w.order[i].reset(), w.d.nextGarbageOrder[size_t(i)].reset(), w.d.columns[size_t(i)].reset();
            return;
        }
        if (int(pairs.size()) >= windowKnown(w.d) + FAR_LEAST) w.known = int(pairs.size()), w.beyond = true;
        for (int i = 0; i < 2; ++i) {
            const ai::DuelPlayer& p = w.d.player[i];
            // （観測がまだ降る前の姿で、World ではもう降っている：観測の順は、その降りの物）
            if (!o.nextGarbageOrder[size_t(i)] || w.order[i] || (p.phase == ai::DuelPhase::Spawn && p.dropped > 0 && p.settleFrame >= o.frame - 1)) continue;
            w.order[i] = o.nextGarbageOrder[size_t(i)], w.d.nextGarbageOrder[size_t(i)] = w.order[i], w.d.columns[size_t(i)] = o.garbageColumns[size_t(i)];
        }
    }

    // 自席の盤が静かか（着地・連鎖・降りが済んで、次の組を待つだけ）。この後は、組が出るまで盤は変わらない。
    static bool quiet(const ai::Observation& o) {
        const Player& p = o.self();
        return p.phase == Phase::Next && p.moves > 0 && p.wait <= QUIET_FRAMES && !o.busyLeft[o.me];
    }
    // この組の前に降る・降らないの見込みが外れていた時：World の自席を、見えている盤・出るフレームと、残っている予告に合わせる。
    void trueBoard(const ai::Observation& o, World& w) {
        const Player& p = o.self();
        ai::DuelPlayer& d = w.d.player[o.me];
        if (!quiet(o) || w.d.state != RoundState::Playing || w.d.frame > o.frame + 1) return; // （抜けた分を後から埋めたフレームでは、World の方が新しい）
        const bool early = d.phase == ai::DuelPhase::Control && p.wait > 1 && d.nextPair == p.nextPair + 1; // 降ると見ていなかったので、もう組が出た事になっている
        const bool born = d.phase == ai::DuelPhase::Control && p.wait == 1 && d.nextPair == p.nextPair + 1; // World の方が1フレーム先で、もう組を持っている：盤だけを合わせる
        if (!early && !born && (d.phase != ai::DuelPhase::Spawn || d.nextPair != p.nextPair)) return;
        if (!early && d.field == p.field) return;
        const int more = garbageOn(d.field) - garbageOn(p.field), owed = p.incoming.total() - d.incoming.total();
        if (early) d.phase = ai::DuelPhase::Spawn, d.nextPair = p.nextPair;
        d.field = p.field;
        if (!born) d.at = std::max(w.d.frame, o.frame + p.wait - 1);
        Incoming& in = d.incoming;
        if (more > 0 && owed > 0) in.confirmed += std::min(owed, std::max(more, d.dropped)); // 降らなかった分は、まだ頭の上にある
        if (more < 0 && owed < 0) { // 降った分は、もう無い
            int left = takeAmount(in.confirmed, std::min(-owed, -more));
            left = takeAmount(in.pending, left);
            takeFlights(in.fly, in.flyCount, left);
        }
        std::lock_guard<std::mutex> g(config_.stats->lock);
        ++config_.stats->spawnTrued;
    }
    static int garbageOn(const GameField& f) {
        int n = 0;
        for (int x = 0; x < W; ++x) {
            n += f.row14[size_t(x)] == GARBAGE;
            for (int y = 0; y < 13; ++y) n += f.f.get(x, y) == GARBAGE;
        }
        return n;
    }

    // 見えた姿だけから作る印（局・組・盤・見えている組。相手の様子は入らない）。根を作れない時と、用意があるかを見る時に使う。
    room::Mark markSeen(const ai::Observation& o) const {
        const int first = pairOf(o.self());
        room::Mark m;
        m.game = game_, m.pair = uint32_t(first), m.board = room::boardDigest(o.self().field);
        for (int i = 0; i < 3; ++i) m.seen = m.seen << 16 | room::pairDigest(o.mine().known(first + i) ? o.mine().pair(first + i) : Pair{EMPTY, EMPTY});
        return m;
    }

    // 自分の組が出た所まで進めた根（自分の組が操作中なら、そのまま）。
    bool rootAtSpawn(const ai::Observation& o, std::vector<Pair>& pairs, Root& root) {
        World w;
        if (!readWorld(o, pairs, w)) return false;
        const int me = o.me;
        if (w.d.player[me].phase != ai::DuelPhase::Control) {
            int bits = 0;
            while (w.d.state == RoundState::Playing && !(bits >> me & 1)) {
                bits = config_.source->exact() ? advance(w) : advanceObserved(w, me, w.d.frame + (int64_t(1) << 30));
                if (!bits) break;
            }
            if (!(bits >> me & 1)) return false;
        }
        w.known = std::max(w.known, std::min(int(pairs.size()), windowKnown(w.d)));
        root.world = w, root.seat = me;
        config_.source->rival(root);
        return true;
    }

    // 世界に入れていた事が捨てられた：それで読んだ木・控えの答え・先読みを捨てる。根は、このフレームの姿から渡し直す（aim）。決めた手はそのまま。
    void forgetSeen() {
        ++game_, room_->clear(), held_.drop();
        signature_ = ticket_ = olderSign_ = olderTicket_ = 0, olderIncoming_ = 0, olderStale_ = false;
        foreseen_ = postedMark_ = room::Mark{}, foreseenIncoming_ = 0, comparedPair_ = -1, comparedStage_ = 0;
        postedRival_.reset(), postedAhead_ = false, postedBehind_ = 0;
        aheadValid_ = aheadAgain_ = pendingValid_ = false;
        stopReading();
        nextCount_ = 0;
        // 判じた元も、捨てた物から作った。相手の窒息の縛りは外し、自席の窒息は、このフレームの姿で判じ直す（lostAgain）。
        calmAsked_ = choiceWorldPair_ = -1, ownFacts_ = 0;
        if (!calmOwn_) calmPair_ = -1;
    }

    void post(Root& root, bool more = true) { // more：先読みの姿があれば付ける
        const ai::DuelPlayer& p = root.world.d.player[root.seat];
        const bool own = p.phase == ai::DuelPhase::Control;
        // 手を置いた後の根は、先の組が1組先まで要る。足りなければ、普通の重みで読む。
        if (root.world.farShown && root.world.known < p.nextPair - int(own) + BAND) root.world.farShown = root.world.knownOrder = false;
        // 置いた後の根には、次に組が出る姿の見込みを付ける（ビームの先読み）。同じ見込みを何度渡しても、読みは1回。
        const View* ahead = more && !own && aheadValid_ && (!predicted_.attacked || aheadAgain_) && p.nextPair == ahead_.pub.player[root.seat].nextPair - 1 ? &ahead_ : nullptr;
        const auto mark = room::markOf(root, game_, uint32_t(own ? p.nextPair - 1 : p.nextPair));
        if (mark.samePlace(postedMark_) && postedRival_ != root.rivalNow) held_.changedRival();
        postedMark_ = mark;
        if (root.rivalKnown) root.rivalView.knownOrder = root.world.knownOrder;
        if (bothModels() && root.rivalKnown) {
            // 相手が組を持った時の盤を保ち、その組から先の帯だけを同じツモで作り直す。
            View& v = root.rivalView;
            const int first = v.pub.player[v.seat].nextPair - 1;
            v.bandCount = std::min(v.bandCount, std::clamp(windowKnown(v.pub) - first, 0, BAND));
            for (int k = 0; k < BAND; ++k)
                v.band[k] = root.world.farShown && first + k < root.world.known ? pairAt(root.world, first + k)
                          : k < v.bandCount ? v.band[k] : Pair{EMPTY, EMPTY};
        }
        if (!config_.see && root.rivalKnown) {
            View& v = root.rivalView;
            v.aheadCount = 0, v.order.reset(), v.opOrder.reset(), v.pub.nextGarbageOrder = {}, v.pub.columns = {};
            const int count = std::clamp(windowKnown(v.pub) - v.pub.player[v.seat].nextPair + 1, 0, BAND);
            while (v.bandCount > count) v.band[--v.bandCount] = Pair{EMPTY, EMPTY};
        }
        ticket_ = room_->post(root, postedMark_, ahead);
        postedBehind_ = config_.source->behind(), postedAhead_ = raw_ && root.world.d.frame - 1 > raw_->frame;
        postedRival_ = root.rivalNow, postedAt_ = raw_ ? raw_->frame : 0;
        std::lock_guard<std::mutex> g(config_.stats->lock);
        ++config_.stats->posts;
        config_.stats->aheadPosts += ahead != nullptr;
        if (!own) ++config_.stats->thinkOnly;
    }

    // 相手の空中の組が初めて読めた・読めなくなった時か、渡してある根の相手の置き先の割合が倍か半分を超えて変わった・有効な置き先の確かめの時刻が変わった時。
    // 読めている間の更新は、木が相手の時刻をまとめる幅（slack フレーム）の半分より空ける。
    bool rivalMoved(const ai::Observation& o) {
        if (!postedRival_ || o.frame - postedAt_ < config_.room.extra.slack / 2)
            return config_.source->rivalPresent() != postedRival_.has_value();
        RivalNow now;
        if (!config_.source->rivalNow(now)) return true;
        if (now.gone != postedRival_->gone) return true;
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (now.gone >> id & 1) continue;
            if ((now.check[size_t(id)] > 0 || postedRival_->check[size_t(id)] > 0) && now.check[size_t(id)] != postedRival_->check[size_t(id)]) return true;
            if (const float a = now.share[size_t(id)], b = postedRival_->share[size_t(id)]; a > 2 * b || b > 2 * a) return true;
        }
        return false;
    }
    // 出来事（置いた・撃った・降る物が変わった・新しい組が見えた・自分が手を決めた）のたびに、根を入れ替える。
    void aim(const ai::Observation& o) {
        const int me = o.me;
        const Player& p = o.self();
        if (o.state != RoundState::Playing || p.field.dead()) {
            signature_ = 0;
            return;
        }
        // 出現の前に決めた組は、出てから入れ替える（置いた後の根は、決めたフレームに渡してある）。
        if (p.phase == Phase::Next && chosenPair_ == p.nextPair) return;
        // （読み足しの間は、決めた時の根をそのまま読み続ける。相手の細かい出来事では渡し直さない）
        if (reading_ && p.phase == Phase::Control && p.nextPair - 1 == airPair_) return;
        uint64_t sign = 0x9E3779B97F4A7C15ull;
        const auto mix = [&](int64_t v) { sign = (sign ^ uint64_t(v)) * 0x100000001B3ull; };
        for (const Player& q : o.player) {
            mix(q.moves), mix(int(q.phase)), mix(q.chain.chains), mix(q.incoming.total()), mix(int64_t(room::boardDigest(q.field))), mix(q.nextPair);
        }
        const bool early = p.phase == Phase::Next && p.wait > OLDER_FRAMES && config_.room.extra.fan == 2 && !o.mine().known(p.nextPair + 2); // 3組目がまだ見えない
        // （窓の先の組は、1組進むたびに数が増えるだけで、根は同じ。渡し直すと、決める瞬間の答えが浅い根の物になる）
        const int window = std::max(o.player[0].nextPair, o.player[1].nextPair) + 3;
        const auto counted = [&](int n) { return n >= window + FAR_LEAST ? -1 : n; };
        mix(counted(o.tsumo.count())), mix(counted(o.tsumo1.count())), mix(chosenPair_), mix(chosen_), mix(airPair_), mix(early), mix(config_.source->orderFound());
        sign |= 1;
        bool blind = early && olderSign_ == sign && olderHeld(); // 先に読む根へ移れるか
        // （先へ進めていない根は、作った時に見えていた事だけの物なので、相手の時計の遅れが後で変わっても正しいまま。遅れが減った分は、相手を早く見る
        //  だけなので、次の出来事まで待つ）
        if (sign == signature_ && blind == blind_ && !(postedAhead_ && config_.source->behind() > postedBehind_ + 1) && !rivalMoved(o)) {
            if (!misread(o)) return;
            blind = false, olderIncoming_ = -1; // （控えも、作り直した根の答えが深くなるまで、古い物と見る）
        }
        const bool own = p.phase == Phase::Control;
        bool placed = false; // 自分の手を置いた世界か
        std::vector<Pair> pairs;
        Root root;
        if (!own && p.phase == Phase::Next && !blind) {
            if (!rootAtSpawn(o, pairs, root)) return;
            foreseen_ = room::markOf(root, game_, uint32_t(p.nextPair)), foreseenIncoming_ = room::previewOf(root.world.d);
            if (quiet(o)) comparedPair_ = p.nextPair, comparedStage_ = stageOf(p);
            if (aheadValid_ && !(ahead_.pub.player[me].field == root.world.d.player[me].field)) aheadValid_ = aheadAgain_ = false; // （返しのビームの先読みも、違う盤の姿だった）
            if (early) { // （相手が動いただけで、盤も自分に向かう個数も同じなら、持っている控えのまま先に読む根へ移る）
                const room::Mark now = foreseen_;
                const int incoming = p.incoming.total();
                olderStale_ = now.samePlace(olderMark_) && (olderStale_ || incoming != olderIncoming_);
                if (incoming != olderIncoming_) olderTicket_ = 0;
                olderMark_ = now, olderSign_ = sign, olderIncoming_ = incoming;
                blind = olderHeld(), olderPosted_ = !blind;
            }
        }
        if (own || p.phase != Phase::Next || blind) {
            World w;
            root = Root{};
            if (!readWorld(o, pairs, w)) return;
            // （引き直しを待つ間は、置かない根を考え続ける）
            if (own && chosenPair_ == p.nextPair - 1 && chosen_ >= 0 && airPair_ != chosenPair_) {
                const ai::DuelPlayer& d = w.d.player[me];
                if (const Way way = decided().since(d.spawnFrame, d.scoring.score); way.check > 0 && d.phase == ai::DuelPhase::Control && d.spawnFrame >= 0)
                    putWay(w, me, chosen_, env::notBefore(way, d.spawnFrame, w.d.frame - 1)); // 空中で引き直した道は、実際の道の時刻
                else if (!putChecked(w, me, chosen_)) return;
                placed = true;
            }
            if (w.d.state != RoundState::Playing) return;
            w.known = std::max(w.known, std::min(int(pairs.size()), windowKnown(w.d)));
            // （固定した後でも作り直せる。見える組が足りないまま固定した組は、次の根を待つ）
            // （先に読む根は、いまの組のビームを自分では頼まない。先読みがまだ無ければ付ける）
            if (blind && olderPosted_) {} // （3組目の無い根が、いまの組のビームをもう頼んである）
            else if (((placed || (!own && !aheadShort_)) && struck(o)) || (blind && !aheadValid_)) againAhead(w);
            else if (placed && aheadShort_ && !predicted_.attacked) lateAhead(w);
            root.world = w, root.seat = me;
            config_.source->rival(root);
        }
        post(root, !(blind && olderPosted_));
        if (early && !blind) olderTicket_ = ticket_;
        signature_ = sign, blind_ = blind;
    }
    // 出る前の照らし合わせの段：1 静かになった時、2 出る NEAR_FRAMES フレーム前から。
    static int stageOf(const Player& p) { return p.wait > NEAR_FRAMES ? 1 : 2; }
    // 出た所の根を今の姿から作り直してみて、最後に作った物と、盤か自分に向かうおじゃまの個数が違うか。段ごとに1組1回。
    bool misread(const ai::Observation& o) {
        const Player& p = o.self();
        if (!quiet(o) || (comparedPair_ == p.nextPair && comparedStage_ >= stageOf(p))) return false;
        comparedPair_ = p.nextPair, comparedStage_ = stageOf(p);
        std::vector<Pair> pairs;
        Root root;
        if (!rootAtSpawn(o, pairs, root)) return false;
        const bool differs = !room::markOf(root, game_, uint32_t(p.nextPair)).samePlace(foreseen_) || room::previewOf(root.world.d) != foreseenIncoming_;
        std::lock_guard<std::mutex> g(config_.stats->lock);
        ++config_.stats->spawnChecks, config_.stats->spawnRemade += differs;
        return differs;
    }
    // 3組目の無い根（olderMark_）の、深い控えを持っているか。向かう個数が変わった後は、作り直した根の控えが深くなるまで、持っていない事にする
    // （それまでは、前の控えも残しておく）。
    bool olderHeld() {
        const auto deep = [&](const room::Answer& a) { return a.mark.samePlace(olderMark_) && a.count > 0 && a.trials >= config_.minTrials && depthOf(a) >= config_.minDepth; };
        if (olderStale_) {
            if (!held_.hasLast || held_.last.ticket != olderTicket_ || !deep(held_.last)) return false;
            held_.deep = held_.last, held_.hasDeep = true, olderStale_ = false;
        }
        return held_.hasDeep && deep(held_.deep);
    }

    void postAfterPut() {
        pendingValid_ = false;
        if (pending_.d.state != RoundState::Playing) return;
        Root root;
        root.world = pending_, root.seat = me_;
        config_.source->rival(root);
        post(root);
    }

    // 出た組に決定が無い（出る直前の姿が見えなかった）：手に入って見えたフレームに決める。
    void recover(const ai::Observation& o) {
        const Player& p = o.self();
        if (p.phase == Phase::Next) nextAt_ = o.frame, nextFor_ = p.nextPair;
        if (o.state != RoundState::Playing || p.phase != Phase::Control || p.field.dead() || p.pair.locked) return;
        const int current = p.nextPair - 1;
        // （色がまだ読めない間は呼ばない：呼ぶと何も押さないフレームになる。それまでは下を押したまま）
        if (chosenPair_ == current || recovered_ == current || !o.mine().known(current)) return;
        if (metPair_ != current) { // この組が、決定の無いまま初めて見えた
            metPair_ = current, waited_ = 0;
            const PairControl born = spawnPair(o.timing);
            const bool atSpawn = nextAt_ == o.frame - 1 && nextFor_ == current && p.pair.x == born.x && p.pair.y == born.y && p.pair.upper == born.upper && p.pair.dir == born.dir;
            {
                std::lock_guard<std::mutex> g(config_.stats->lock);
                ++(atSpawn ? config_.stats->atSpawn : config_.stats->missedChoices);
            }
            if (!atSpawn && ++missed_ >= config_.missedLimit) signal(FALL_MISSED);
        }
        if (waited_ < config_.missedWait && !refused_ && setup_ && !ready(o) && fallsOn(o)) {
            ++waited_; // （親は、行き先の無い組には下だけを押す）
            std::lock_guard<std::mutex> g(config_.stats->lock);
            ++config_.stats->missedWaits;
            return;
        }
        recovered_ = current;
        recoverKnownPair(o, -1);
        // （ここで choose が作る予測は、組が遅れて出たと置いた世界の物なので使わない。aim が今の姿で根を渡し直す）
        predicted_ = Predicted{}, pendingValid_ = false, aheadValid_ = aheadShort_ = aheadAgain_ = false;
    }
    // この組・今の盤の、深い答えを持っているか。
    bool ready(const ai::Observation& o) const {
        From from;
        return pickHeld(held_, ticket_, markSeen(o), config_.minTrials, config_.minDepth, from) && from != From::Policy;
    }
    // 下を1フレーム押しても、組はまだ落ちている途中か。
    static bool fallsOn(const ai::Observation& o) {
        const Player& p = o.self();
        const detail::Cells cells(p.field);
        PairControl q = p.pair;
        stepPair(q, cells, BTN_DOWN, o.timing, o.rules.speedPercent);
        return !q.locked && cells.canStepDown(q);
    }

    void airClose() { airPair_ = -1, airLeft_ = 0, signature_ = 0; }

    // ---- 空中の読み足し（air=K） ----
    struct AirTry { // 今のフレームに引いてみた道
        bool ok = false;
        bool unsure = false; // The search stopped at its state limit.
        plan::Kind kind = plan::Kind::Down;
        int id = -1, lost = 0; // lost：その手へ初めから向かった時より、確かめが遅れるフレーム
        int64_t frame = -1;
        PairControl pose;
        ai::InputPath path;
    };
    // 組が出た後も読み足すか（深さの線は、呼ぶ側が見る）。
    bool wantsMore(const ai::Observation& o) const {
        const Player& p = o.self();
        return p.phase == Phase::Next && p.wait == 1;
    }
    void stopReading() { reading_ = false, airPair_ = -1, airLeft_ = 0, signature_ = 0; }
    // 答えの来ない組が続いた時の合図。
    void givenUp() {
        if (dead_ >= config_.deadLimit) signal(FALL_DEAD);
    }
    // 決めた後に相手が新しく置いて、それが消えている（撃った）。
    static bool fired(const Player& q, int since) { return q.moves > since && (q.phase == Phase::Wave || q.chain.chains > 0); }

    // 今の姿から id へ、全フレームで下を押す道を引いてみる。
    bool tryWay(const ai::Observation& o, int id) {
        const Player& p = o.self();
        try_ = AirTry{};
        try_.id = id, try_.frame = o.frame, try_.pose = p.pair;
        const int states = std::min(config_.airStates, config_.states);
        if (!plan::waits::quickestDown(p.field, p.pair, placement(id), clockOf(o), o.rules.speedPercent, states,
                                       try_.path, nullptr, &try_.unsure)) return false;
        const plan::waits::Result played = plan::waits::run(p.field, p.pair, placement(id), clockOf(o), o.rules.speedPercent, try_.path.buttons);
        const Way direct = wayOf(p.field, id, *setup_);
        if (!played.ok || played.downless || direct.check <= 0) return false;
        try_.lost = std::max(0, int(o.frame - airSince_) + played.check - direct.check); // （表の道より早く着ける事もある。その時は0）
        return try_.ok = true;
    }
    bool airCorrected(const ai::Observation& o) const {
        const Player& p = o.self();
        if (room::boardDigest(p.field) != airSeen_.board) return true;
        for (int i = 0; i < 3; ++i) {
            const uint64_t color = airSeen_.seen >> (16 * (2 - i)) & 0xFFFF;
            if (!color) continue;
            const int at = airPair_ + i;
            if (o.mine().known(at) && room::pairDigest(o.mine().pair(at)) != color) return true;
            if (!i && p.colors.axis != EMPTY && p.colors.child != EMPTY && room::pairDigest(p.colors) != color) return true;
        }
        return false;
    }
    void readMore(const ai::Observation& o) {
        const Player& p = o.self();
        if (p.phase == Phase::Next && p.nextPair == airPair_) return; // 決めたフレーム
        const bool inHand = o.state == RoundState::Playing && p.phase == Phase::Control && p.nextPair - 1 == airPair_ && !p.pair.locked;
        const bool struckNow = inHand && fired(o.opponent(), rivalMoves_);
        const bool corrected = inHand && airCorrected(o);
        if (inHand && !corrected && !struckNow && !(airMark_.seen & 0xffff)) {
            if (beforeThird(airSeen_, markSeen(o))) {
                Root root;
                std::vector<Pair> pairs;
                if (rootAtSpawn(o, pairs, root) && beforeThird(airMark_,
                        room::markOf(root, game_, uint32_t(airPair_)))) {
                    post(root, false);
                    airMark_ = postedMark_;
                    airSeen_ = markSeen(o);
                    airFrom_ = config_.minDepth;
                    pendingValid_ = false;
                }
            }
            if (--airLeft_ > 0) return;
        }
        const room::Answer& a = held_.last; // （前の根の深い控えは、相手が動く前の値なので使わない）
        const bool mine = !corrected && (airMark_.seen & 0xffff) && held_.hasLast && a.ticket == ticket_ &&
                          a.mark.samePlace(airMark_) && a.count > 0;
        bool turned = false;
        if (mine && a.trials >= config_.minTrials && depthOf(a) >= config_.minDepth) {
            dead_ = 0; // （遅れただけで、この組の答えは来た）
            if (nearEnd(a.value, true) && !nearEnd(ownValue_, true)) ownFacts_ = 0; // （線を切ったのが空中なら、次のフレームに自席の窒息を判じる）
            ownValue_ = a.value;
        }
        if (inHand && !struckNow && mine && a.trials >= config_.minTrials && depthOf(a) >= airFrom_) {
            int id = moveOf(a, p.field, openMoves(p, legalPlacements(p.field)), false);
            // （相手の窒息が決まっているかを、まだ判じていない組：消える手へ替えようとする時に、答えの勝率が線に届いていれば1回判じる）
            if (nearEnd(a.value, false) && calmAsked_ != airPair_ && choiceWorldPair_ == airPair_ && id >= 0 && id != chosen_ && !quietMoves(p.field, &p.colors, 1, 1u << id, false, false, setup_->rules.clearCount)) {
                calm(choiceWorld_, o.me, legalPlacements(p.field));
                if (calmPair_ == airPair_) {
                    std::lock_guard<std::mutex> g(config_.stats->lock);
                    if (!config_.stats->log.empty()) config_.stats->log.back().calm = calmMark_;
                }
                id = moveOf(a, p.field, openMoves(p, legalPlacements(p.field)), false);
            }
            const auto moveAt = [&](int want) -> const room::RankedMove* {
                for (int k = 0; k < a.count; ++k)
                    if (a.move[k].id == want && a.move[k].visits > 0) return &a.move[k];
                return nullptr;
            };
            // 答えを待てずに④（低く置くだけ）で決めた手は、読みに一度も出てこない事がある。その時は値0とみて、届いた答えの手へ替える。
            static constexpr room::RankedMove UNREAD{};
            const room::RankedMove *now = moveAt(chosen_), *next = id >= 0 && id != chosen_ ? moveAt(id) : nullptr;
            if (!now && airBlind_) now = &UNREAD;
            const bool differs = now && next;
            const double plain = differs ? double(next->q) - double(now->q) : 0, gain = differs ? plain + (double(next->plus) - double(now->plus)) : 0; // gain：手選びと同じ上乗せを足した差
            const bool first = differs && !std::exchange(differed_, differed_ || differs);
            bool none = false, dear = false;
            // （道を引くのは重いので、前に見送った手は、その時に足りなかった差を超えるまで引き直さない。失うフレームは増える一方）
            if (differs && gain > std::max(config_.airGap, need_[id])) {
                if (!tryWay(o, id)) {
                    none = !try_.unsure;
                    if (none) need_[id] = 2;
                } else if (dear = !(gain > (need_[id] = config_.airGap + config_.airCost * float(try_.lost))); !dear) {
                    recoverKnownPair(o, id);
                    if (turned = targetPlacement() == id; turned) retarget(o, id);
                }
            }
            std::lock_guard<std::mutex> g(config_.stats->lock);
            Stats& s = *config_.stats;
            s.moreDiffer += first, s.moreNoWay += none, s.moreDear += dear, s.moreTurned += turned, s.moreLifted += turned && !(plain > std::max(config_.airGap, need_[id]));
            if (turned) {
                s.moreLost += try_.lost;
                if (!s.log.empty()) s.log.back().switched = id, s.log.back().airLost = try_.lost, s.log.back().airGain = float(gain);
            }
        }
        try_.ok = false;
        if (inHand && !corrected && !struckNow && !turned && airLeft_ > 0 && --airLeft_ > 0 &&
            !(mine && depthOf(a) >= config_.airLine)) return;
        {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            Stats& s = *config_.stats;
            s.moreStruck += struckNow;
            if (!s.log.empty() && s.log.back().game == game_ && int(s.log.back().pair) == airPair_) {
                PairLog& row = s.log.back();
                row.airRead = int32_t(o.frame - airSince_), row.airDepth = mine ? int32_t(depthOf(a)) : 0;
                const int was = row.beam;
                if (beam_ && (was == beam::Guide::Reading || was == beam::Guide::Partly ||
                              was == beam::Guide::Older)) {
                    const int now = beam_->state();
                    if (now == beam::Guide::Mixed)
                        row.beam = was == beam::Guide::Reading ? 3 : was == beam::Guide::Partly ? 5 : 7;
                    else if (now == beam::Guide::Partly && was == beam::Guide::Older) row.beam = 8;
                }
            }
        }
        givenUp();
        stopReading();
        pendingValid_ = false; // （古い見込みの根は渡さない）
        aim(o);                // 今の姿で、置いた後の根へ移る
    }

    // 空中の引き直し：待っていた深い答えが来たら、違う手で、間に合い、下を押し続けられる時だけ替える。
    void airStep(const ai::Observation& o) {
        if (reading_) return readMore(o);
        if (airPair_ < 0) return;
        const Player& p = o.self();
        if (p.phase == Phase::Next && p.nextPair == airPair_) return; // 決めたフレーム
        if (o.state != RoundState::Playing || p.phase != Phase::Control || p.nextPair - 1 != airPair_ || p.pair.locked || airCorrected(o)) {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            ++config_.stats->airNone[airKind_];
            pendingValid_ = false; // （古い予測の根は渡さない。aim が今の姿で渡す）
            airClose();
            return;
        }
        const int line = config_.airDepth > 0 ? config_.airDepth : config_.minDepth;
        const room::Answer& a = held_.deep;
        const bool ready = held_.hasDeep && (a.mark.samePlace(airMark_) || beforeThird(airMark_, a.mark)) && a.count > 0 && a.trials >= config_.minTrials && depthOf(a) >= line;
        if (!ready) {
            if (--airLeft_ <= 0) {
                std::lock_guard<std::mutex> g(config_.stats->lock);
                ++config_.stats->airNone[airKind_];
                airClose();
            }
            return;
        }
        const unsigned legal = openMoves(p, legalPlacements(p.field));
        const int id = moveOf(a, p.field, legal, false);
        const bool differs = id >= 0 && id != chosen_;
        {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            Stats& s = *config_.stats;
            ++s.airArrived[airKind_];
            s.airFramesSum += o.frame - airSince_, s.airDepthSum += depthOf(a);
            if (differs) ++s.airDiffer[airKind_];
        }
        if (differs && config_.airSwitch) airTurn(o, id);
        airClose();
    }

    // 今の姿から id へ。道が無い・下を押さないフレームが要る時は替えない。
    void airTurn(const ai::Observation& o, int id) {
        const Player& p = o.self();
        ai::InputPlanner trial;
        static_cast<ai::InputSettings&>(trial) = ways();
        ai::InputPath path;
        const Timing clock = clockOf(o);
        const bool found = trial.planSure(p.field, p.pair, placement(id), clock, o.rules.speedPercent, path);
        const detail::Cells cells(p.field);
        PairControl q = p.pair;
        int soft = 0;
        bool drop = false;
        for (const uint8_t b : path.buttons) {
            if (q.locked) break;
            drop = drop || (cells.canStepDown(q) && !(b & BTN_DOWN));
            soft += stepPair(q, cells, b, clock, o.rules.speedPercent).dropBonus;
        }
        const bool lands = found && q.locked && q.x == placement(id).x && q.dir == placement(id).dir;
        if (!lands || drop) {
            std::lock_guard<std::mutex> g(config_.stats->lock);
            ++(lands ? config_.stats->airDrop : config_.stats->airNoWay)[airKind_];
            return;
        }
        World w;
        std::vector<Pair> pairs;
        if (!readWorld(o, pairs, w)) return;
        const ai::DuelPlayer& d = w.d.player[o.me];
        if (d.phase != ai::DuelPhase::Control || d.spawnFrame < 0) return;
        GameField settled = p.field;
        const PlaceResult r = juraic::place(settled, placement(id), Pair{GARBAGE, GARBAGE});
        const int lock = int(o.frame - d.spawnFrame) + path.frames() - 1;
        const int check = lock + clock.lockToCheck(r.split, r.lockY, r.split ? 0 : restedFrames(q, clock));
        const Way way{int16_t(check), int16_t(lock), int16_t(soft + p.scoring.score - d.scoring.score)};
        recoverKnownPair(o, id);
        if (targetPlacement() != id) return;
        chosen_ = id, way_ = way, wayPair_ = airPair_;
        w.known = std::max(w.known, std::min(int(pairs.size()), windowKnown(w.d)));
        predict(o, w, id, &way);
        std::lock_guard<std::mutex> g(config_.stats->lock);
        ++config_.stats->airSwitched[airKind_];
        if (!config_.stats->log.empty()) config_.stats->log.back().switched = id;
    }

    void watch(const ai::Observation& o) {
        const int me = o.me, other = 1 - me;
        for (int i = 0; i < 2; ++i) {
            const Player& p = o.player[i];
            if (i == me && p.phase == Phase::Next && p.wait == 1 && !p.field.dead()) compareSpawn(o);
            if (i == me && p.moves != moves_[i]) compareLock(o);
            moves_[i] = p.moves;
        }
        const Player& q = o.player[other];
        if (predicted_.spawn && fired(q, predicted_.opMoves)) predicted_.attacked = true;
        // 3組目（次に出る組の2つ先）が見えた時刻
        const Player& p = o.self();
        const int current = p.phase == Phase::Control ? p.nextPair - 1 : p.nextPair;
        if (thirdPair_ != current) thirdPair_ = current, thirdAt_ = -1;
        if (thirdAt_ < 0 && o.mine().count() >= current + 3) thirdAt_ = o.frame;
    }

    // 自分の手を置いた後の世界を、次に自分の組が出る所まで進める（相手の組は、出ても置かない）。偽：その前に局が終わる。
    bool toSpawn(World& w) const {
        int bits = 0;
        while (w.d.state == RoundState::Playing && !(bits >> me_ & 1)) {
            bits = config_.source->exact() ? w.d.run(w.d.frame + 100000) : advanceObserved(w, me_, w.d.frame + 100000);
            if (!bits) break;
        }
        for (int i = 0; i < 2; ++i)
            if (w.order[i]) w.order[i] = w.d.nextGarbageOrder[size_t(i)];
        return (bits >> me_ & 1) && w.d.state == RoundState::Playing;
    }

    // 次に組が出る姿 w を、先読みの姿にする。ビームに見せる組がそろわない姿は使わず、印だけ残す。
    void setAhead(const World& w) {
        if (!beam_ || config_.mix.wait) return;
        ahead_ = view(w, me_);
        aheadValid_ = beam_->enough(ahead_), aheadShort_ = !aheadValid_, aheadAgain_ = false;
    }

    // 手を決めた後に、相手が新しく置いた（決めた時の先読みの姿は、もう次の根と違い得る）。
    bool struck(const ai::Observation& o) const {
        return beam_ && !config_.mix.wait && predicted_.lockAt > 0 && predicted_.nextPair == o.self().nextPair && o.opponent().moves > predicted_.opMoves;
    }
    // 先読みの姿を、今の姿 w（自分の手は置いてある）から作り直す。同じ姿なら、部屋に何度渡しても読みは1回。
    void againAhead(World w) {
        aheadValid_ = aheadShort_ = aheadAgain_ = false;
        const int fallen = w.d.player[me_].fallen;
        const bool ordered = w.order[me_].has_value();
        if (!toSpawn(w) || ((w.d.player[me_].fallen - fallen) % W != 0 && !ordered)) return; // （端数のおじゃま：順が読めていなければ、列が決まらない）
        setAhead(w);
        aheadAgain_ = aheadValid_;
        std::lock_guard<std::mutex> g(config_.stats->lock);
        config_.stats->aheadAgain += aheadValid_;
    }

    // 決めた時に組が足りなかった先読みの姿を、今の姿に自分の手を置いた世界 w から作り直す（そろうのは1組に1回）。
    void lateAhead(World w) {
        if (w.known < w.d.player[me_].nextPair + (config_.mix.ahead && w.beyond ? 1 : config_.mix.known)) return; // （まだ見えていない）
        const int fallen = w.d.player[me_].fallen;
        const bool ordered = w.order[me_].has_value();
        aheadShort_ = false;
        if (!toSpawn(w) || ((w.d.player[me_].fallen - fallen) % W != 0 && !ordered)) return; // （端数のおじゃま：順が読めていなければ、列が決まらない）
        setAhead(w);
        std::lock_guard<std::mutex> g(config_.stats->lock);
        config_.stats->aheadLate += aheadValid_;
    }

    // 予測（net/net_agent.h の predict と同じ）。置いた後の World は、次の根にも使う。
    void predict(const ai::Observation& o, const World& from, int id, const Way* actual = nullptr) {
        predicted_ = Predicted{}, aheadValid_ = aheadShort_ = aheadAgain_ = false;
        const int me = o.me;
        const ai::DuelPlayer p = from.d.player[me];
        World w = from;
        const Pair two = handOf(w, me);
        const Way way = actual ? env::notBefore(*actual, p.spawnFrame, w.d.frame - 1) : wayOf(p.field, id, *setup_);
        if (actual) {
            if (p.phase != ai::DuelPhase::Control || p.spawnFrame < 0 || way.check <= 0) return;
            putWay(w, me, id, way);
        } else if (!putChecked(w, me, id)) return;
        predicted_.moves = p.moves, predicted_.nextPair = p.nextPair;
        predicted_.opMoves = o.player[1 - me].moves;
        predicted_.lockAt = p.spawnFrame + way.lock;
        predicted_.locked = p.field;
        juraic::place(predicted_.locked, placement(id), two);
        // 固定の標本には連鎖が終わった後の盤が先に載る。
        for (Wave wave; stepWave(predicted_.locked.f, wave, false);) {}
        predicted_.lock = true;
        const int fallen = from.d.player[me].fallen;
        const bool ordered = w.order[me].has_value();
        predicted_.afterPut = w;
        pending_ = w, pendingValid_ = true;
        if (!toSpawn(w)) return;
        predicted_.spawn = true;
        predicted_.spawnAt = w.d.player[me].spawnFrame;
        predicted_.atSpawn = w.d.player[me].field;
        predicted_.randomColumns = (w.d.player[me].fallen - fallen) % W != 0 && !ordered;
        if (predicted_.randomColumns) return;
        setAhead(w);
        if (!aheadShort_) return;
        std::lock_guard<std::mutex> g(config_.stats->lock);
        ++config_.stats->aheadShort;
    }

    static void count(int64_t (&c)[2], bool same) {
        ++c[0];
        if (!same) ++c[1];
    }
    void compareLock(const ai::Observation& o) {
        const Player& p = o.self();
        if (!predicted_.lock || p.moves != predicted_.moves + 1) return;
        predicted_.lock = false;
        const int64_t at = o.frame - 1;
        std::lock_guard<std::mutex> g(config_.stats->lock);
        Stats& s = *config_.stats;
        count(s.lockFrame, at == predicted_.lockAt);
        count(s.lockBoard, p.field == predicted_.locked);
    }
    void compareSpawn(const ai::Observation& o) {
        const Player& p = o.self();
        if (!predicted_.spawn || p.nextPair != predicted_.nextPair) return;
        predicted_.spawn = false;
        const int64_t at = o.frame;
        const bool frame = at == predicted_.spawnAt, board = p.field == predicted_.atSpawn;
        if (predicted_.randomColumns && !predicted_.attacked) {
            if (!config_.columnCheck) return;
            const bool ok = (frame && board) || someColumns(p.field, at);
            std::lock_guard<std::mutex> g(config_.stats->lock);
            count(config_.stats->randomColumns, ok);
            return;
        }
        std::lock_guard<std::mutex> g(config_.stats->lock);
        Stats& s = *config_.stats;
        count(predicted_.attacked ? s.attackedFrame : s.spawnFrame, frame);
        count(predicted_.attacked ? s.attackedBoard : s.spawnBoard, board);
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

    Config config_;
    std::vector<std::unique_ptr<Setup>> setups_; // 部屋の根が指すので、部屋より後に壊れる（部屋より前に置く）
    const Setup* setup_ = nullptr;
    static constexpr int OLDER_FRAMES = 2; // 3組目は、ふつう組が出る2フレーム前に見える
    static constexpr int QUIET_FRAMES = 10; // 盤が静かになってから、次の組が手に入るまで（実機の記録）
    static constexpr int NEAR_FRAMES = 5;   // 2回目の照らし合わせ：World が予告の違いを直し終えた後（静かになった3フレーム後）で、根を読む時間も残る所
    room::Mark olderMark_;                 // 先に読む間の、3組目の無い根の印
    uint64_t olderSign_ = 0;               // その印を作った時の姿（signature_ と同じ作り）
    bool olderPosted_ = false, blind_ = false; // その根を部屋に渡した、いま渡してある根は先に読む根
    uint64_t olderTicket_ = 0;                 // その根の番号
    int olderIncoming_ = 0;                    // その根の、自分に向かうおじゃまの個数
    bool olderStale_ = false;                  // 個数が変わり、作り直した根の控えを待っている
    int postedBehind_ = 0;                     // 部屋に渡してある根を作った時の、WorldSource::behind
    bool postedAhead_ = false;                 // その根は、いまのフレームより先（組が出る所）まで進めた物
    std::optional<RivalNow> postedRival_;      // その根の Root::rivalNow と、渡したフレーム
    int64_t postedAt_ = 0;
    room::Mark foreseen_, postedMark_;         // 最後に作った「この組が出た所」の根の印、部屋に渡してある根の印
    uint64_t foreseenIncoming_ = 0;            // 前者の、両席の予告と全消しの印
    int comparedPair_ = -1, comparedStage_ = 0; // 出る前の照らし合わせを済ませた組と段
    uint64_t answerTicket_ = 0;                // 決めるのに使った答えの、根の番号（0：答えが無い）
    room::Counts used_;                    // 前の組を決めた時の、部屋の数え物
    int64_t usedAt_ = 0;
    std::vector<Pair> choosePairs_;
    World pending_, choiceWorld_;
    bool choiceWorldValid_ = false;
    int choiceWorldPair_ = -1; // choiceWorld_ が、どの組が出た所か
    uint64_t roundSeed_ = 0;
    std::unique_ptr<Lv39Choice> lv39_;
    bool pendingValid_ = false, refused_ = false;
    const ai::Observation* raw_ = nullptr; // frame の間だけ
    Predicted predicted_;
    Held held_;
    int me_ = 0, chosen_ = -1, chosenPair_ = -1, thirdPair_ = -1, shallow_ = 0, slow_ = 0, dead_ = 0, unlike_ = 0; // dead_：続けて④で答えた組。unlike_：両席の組の列が続けて違ったフレーム
    bool airBlind_ = false; // 空中の読み足しの組は、④で決めた
    int moves_[2]{};
    int missed_ = 0, recovered_ = -1, metPair_ = -1, waited_ = 0;   // 決め直し：読み落としの数、決め終えた組、決定の無いまま見えた組、待ったフレーム
    int nextFor_ = -1;                                              // 次の組を待つ姿が最後に見えた時の、その組とフレーム
    int64_t nextAt_ = -1;
    int airPair_ = -1, airLeft_ = 0, airKind_ = 0, wayPair_ = -1;   // 空中の引き直し
    int64_t airSince_ = 0, airFrom_ = 0;                            // 決めたフレーム、替えてよい深さ（いまの根の答えで決めたなら、その深さ）
    bool reading_ = false, differed_ = false;                       // 空中の読み足しの間（組は airPair_）、答えが違う手になった事がある
    int rivalMoves_ = 0;                                            // 決めた時の相手の手数
    std::array<float, PLACEMENTS> need_{};                          // 手ごとの、替えるのに要る値の差（引いてみて分かった分。2：道が無い）
    AirTry try_;
    Steer steer_;
    Shown shown_;
    room::Mark airMark_, airSeen_;
    LastMoves last_;                                                // 窒息が決まっているかの判じ
    int calmAsked_ = -1; // 窒息が決まっているかを、最後に判じた組
    bool calmOwn_ = false;                                          // calmPair_ は、自席の窒息が決まっている組
    OwnLoss loss_;                                                  // 自席の窒息が決まっているかの判じ
    float ownValue_ = 1;                                            // この組を決めた答えの勝率、判じた時に見えていた事（factsOf）、いつもの手
    uint64_t ownFacts_ = 0;
    int usual_ = -1;
    int calmPair_ = -1, calmMark_ = 0;                              // 何も消えない手だけから選ぶ組（-1：無い）、記録に残す印（PairLog::calm）
    float answerValue_ = 0;                                         // 最後に使った答えの勝率
    Pair calmHand_{};                                               // その組
    unsigned calmMoves_ = 0;                                        // その手（ビット）と、その時の自席の盤
    GameField calmField_;
    Way way_{};                                                     // 空中で替えた手の実際の時刻（wayPair_ の組）
    size_t checked_ = 0;                                            // 両席の列を比べ終えた組数
    bool farShown_ = false;
    std::atomic<bool> farActive_{false}, farChecked_{false}, farWanted_{false};
    std::atomic<int64_t> farFallbackPairs_{0};
    uint32_t game_ = 0, fallback_ = 0, forgot_ = 0; // forgot_：最後に見た WorldSource::forgot
    uint64_t signature_ = 0, ticket_ = 0, errorsAtStart_ = 0;
    int64_t thirdAt_ = -1;
    int next_[PLACEMENTS]{}, nextCount_ = 0; // 決めた時の控えの手（よい順。chosenPair_ の組）
    int loosePair_ = -1;                     // 下を離すフレームのある道で打っている組
    bool readOut_ = false;                   // 決めた答えの根は、もう読み切っていた
    AirWay airWay_;
    std::shared_ptr<beam::Guide> beam_; // （木に付けた物と同じ。数え物と、読み損ねの印を見る）
    BeamCounts beamSeen_;
    int64_t beamFailed_ = 0;
    View ahead_; // 次に組が出る姿の見込み（指す規則は setups_ の物）
    bool aheadValid_ = false, aheadShort_ = false; // 付けてよい、見えている組が足りない（空中で見えたら作る）
    bool aheadAgain_ = false;                      // 相手が新しく置いた後の姿から作り直してある
    std::unique_ptr<room::ThinkRoom> room_; // （最後に置く：壊す時は最初に止まる）
};

} // namespace juraic::net::seat
