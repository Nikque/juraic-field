#pragma once
// 返しの読みで使う、時刻とおじゃまの勘定。返しのビーム（net/reply_beam.h）と道筋（net/rail.h）が、同じ物を使う。
//
// 根は、自分の組が出た瞬間。相手は新しい手を打たず、走っている物（連鎖・飛んでいる攻め）だけが進むと見る。時刻は、根のフレームからの差。
// 決まり（どれも ai/duel.h の Duel と同じ。tests/lv50_reply_tests.cpp が、Duel を進めた答えと比べる）
//   確かめ    組が出たフレーム + Way::check（道の表）。道の無い手は置けない。
//   手の終わり 何も消えなければ確かめのフレーム、消えれば連鎖の最後の確かめのフレーム。その時までに（同じフレームも入れて）確定している
//             おじゃまが、1回に Rules::maxGarbagePerDrop 個まで、先に確定した分から降る。
//   次の組    手の終わり + 降る時間（Timing::garbageFrames）+ nextFrames。
//   間に合う  向かって来る攻め（根より後に確定する分）が、まだ1つも降っていないうちに撃つ連鎖。手の中の組は、必ず間に合う。
//   根で確定している分は、最初の手の終わりから降る。盤に積もらせ、時間も足して、その先を読む。攻めが確定した後も、1回に降る分が
//   全部この分なら、攻めはまだ降っていない。
//   個数      撃つ波のフレームのレートと、端数の点（下入力の点も入る）で数える。
// 作った個数が1以上の連鎖を途中で撃つと、相殺で、降る個数も確定のフレームも変わり得る。その先は、Duel を実際に進めて数え直す（State）。
// 相手へ向かう物がある間は、個数が0の連鎖でも同じ（連鎖の始まりと終わりで、前に送った分の確定が変わる）。
#include "ai/detect.h"
#include "net/world.h"
#include "net/feat.h"
#include "net/thread.h"
#include <algorithm>
#include <array>
#include <bit>
#include <vector>

namespace juraic::net::reply {

constexpr int NEVER = 1 << 29; // 来ない（根からの差）
constexpr uint64_t COLUMNS = 0x636F6C32, HIS_COLUMNS = 0x636F6C33; // 見えないおじゃまの列を引く乱数の組（自分に降る分、相手に降る分）
constexpr int SAMPLES = 8;     // 見えない列の見本の数（ビームの列の見本と同じ）

// 見えないおじゃまの列を、見本 sample の物にする。分かっている列（View::order・opOrder）は、そのまま使う。
inline void deal(ai::Duel& d, const View& v, int sample) {
    const size_t me = size_t(v.seat), him = 1 - me;
    d.garbageRng[me] = Rng(uint64_t(sample), COLUMNS), d.garbageRng[him] = Rng(uint64_t(sample), HIS_COLUMNS);
    d.columns = v.columns;
    d.nextGarbageOrder[me] = v.order, d.nextGarbageOrder[him] = v.opOrder;
}

// 同じフレームから同じ手の並びを続ける2つで、端数の点がこれだけ多ければ、途中でレートが from から to まで下がっても、作った個数の和が
// 下回る時は無い（わけは net/reply_beam.h の頭の注釈の 3）。NEVER：いくら多くても、そうとは言えない。
// D 点の差で要るのは D >= (from − to) × floor((D + to − 1) ／ to)：D <= to では from − to、k × to < D <= (k + 1) × to では (k + 1)(from − to)。
inline int poolLead(int from, int to) {
    const int drop = from - to;
    if (drop > to) return NEVER;
    int least = std::max(drop, 1);
    for (int k = 1; k * to + 1 < drop * (k + 1); ++k) {
        if (k > 64) return NEVER;
        least = drop * (k + 1);
    }
    return least;
}

// 根の見通し：どちらも新しい手を打たずに、走っている物が全部終わるまで進めた時。
struct Outlook {
    bool chain = false;  // 相手は連鎖の途中か、これから消える
    int coming = 0;      // 自分へ向かう合計（確定済みも、これから作られる分も）
    int sent = 0;        // 相手へ向かう合計
    int confirmed = 0;   // うち、根でもう自分に確定している個数
    int left = 0, onHim = 0; // 全部終わった後に、自分・相手の上に残る個数
    bool falls = false;  // 相手は、その途中で窒息する（返さなくても勝つ）。降る列で変わる時は、どの見本の列でも窒息する時だけ
    // 後から確定する分が無い：根で確定している分が、向かって来る攻めそのもの（最初の手の終わりに降る）。
    bool struck() const { return confirmed > 0 && confirmed >= coming; }
};
inline Outlook outlookOf(const View& v) {
    const int me = v.seat, him = 1 - me;
    const Incoming own = v.pub.player[me].incoming, his = v.pub.player[him].incoming;
    Outlook o;
    for (int sample = 0; sample < SAMPLES; ++sample) {
        ai::Duel d = v.pub;
        deal(d, v, sample);
        const bool running = d.player[him].phase == ai::DuelPhase::Check;
        for (int64_t next; d.state == RoundState::Playing && (next = feat::nextEvent(d)) >= 0;) d.run(next + 1);
        o.chain = running && d.player[him].chain.chains > 0;
        o.coming = own.total() + int(d.player[me].incoming.received - own.received);
        o.sent = his.total() + int(d.player[him].incoming.received - his.received);
        o.confirmed = own.confirmed;
        o.left = d.player[me].incoming.total(), o.onHim = d.player[him].incoming.total();
        o.falls = d.state != RoundState::Playing;
        if (!o.falls || v.opOrder || (d.player[him].fallen - v.pub.player[him].fallen) % W == 0) break; // （ほかの見本でも同じ）
    }
    return o;
}

// d を、until より前のフレームが全部済むまで進める（Duel::run は、どちらかの組が出た所でも止まる）。
inline void runTo(ai::Duel& d, int64_t until) {
    while (d.state == RoundState::Playing && d.frame < until) d.run(until);
}

// いまの組を置いた後におじゃまが降れば、3列目が埋まり得る高さか（偽なら losing の答えは空で、降る列にも左右されない）。
inline bool mayDie(const View& v) {
    int heights[W];
    v.pub.player[v.seat].field.heights(heights);
    return heights[DEATH_X] + 2 + (v.pub.rules->maxGarbagePerDrop + W - 1) / W > DEATH_Y;
}
// いまの組 pair を置いて、連鎖が終わり、確定している分が降った後に、自分が窒息して負ける手（ビット）を、見本 0 から samples−1 までの列で
// dies に入れる。相手が先に（同じフレームでも）窒息する時は入れない。
inline void losing(const View& v, Pair pair, int samples, uint32_t* dies) {
    std::fill(dies, dies + samples, 0u);
    if (!mayDie(v)) return;
    const int me = v.seat;
    const GameField& field = v.pub.player[me].field;
    for (unsigned rest = legalPlacements(field); rest; rest &= rest - 1) {
        const int id = std::countr_zero(rest);
        const Way way = wayOf(field, id, *v.setup);
        if (way.check <= 0) continue;
        bool same = true; // どの見本でも同じ答えになる
        for (int q = 0; q < samples; ++q) {
            if (q && same) {
                dies[q] |= dies[0] & 1u << id;
                continue;
            }
            ai::Duel d = v.pub;
            deal(d, v, q);
            feat::putPair(d, me, id, pair, way);
            bool unseen = false; // 見えない列に降った
            while (d.state == RoundState::Playing && d.player[me].phase != ai::DuelPhase::Control) {
                const int fallen[2] = {d.player[0].fallen, d.player[1].fallen};
                const bool seen[2] = {d.nextGarbageOrder[0].has_value(), d.nextGarbageOrder[1].has_value()};
                d.run(feat::nextEvent(d) + 1);
                for (size_t i = 0; i < 2; ++i) unseen = unseen || (!seen[i] && (d.player[i].fallen - fallen[i]) % W);
            }
            if (d.player[me].phase == ai::DuelPhase::Dead && d.player[1 - me].phase != ai::DuelPhase::Dead) dies[q] |= 1u << id;
            if (q) continue;
            int heights[W];
            d.player[me].field.heights(heights);
            same = !unseen || (d.player[me].phase == ai::DuelPhase::Control && heights[DEATH_X] < DEATH_Y); // （列によって、高さは1段だけ違う）
        }
    }
}

class Race {
public:
    // 自分の手の並び1本が、次の組の出る所で持つ物（盤のほか）。
    struct Line {
        int frames = 0;     // その組が出るフレーム
        int pool = 0;       // 端数の点
        int made = 0;       // ここまでに作った個数
        int taken = 0;      // ここまでに自分に降った個数。made との和が、向かって来る合計を超えれば、上回って返せている
        int state = 0;      // その時の帳簿（State の番号）
        bool bonus = false; // 全消しの権利
    };
    enum class End : uint8_t {
        Next,  // 次の組が出る
        Struck, // 攻めが降った（か、相手が先に窒息した）。その先は読まない
        Lost,  // 窒息した
    };
    struct Step {
        Line to;
        End end = End::Next;
        bool fell = false; // おじゃまが降って、盤が変わった
        bool deep = false; // 帳簿が変わった：その先を読む前に follow を呼んで、答えをその物に入れ替える
        int made = 0;      // この手までに作った個数
    };
    static constexpr int LONG_WAY = 120; // どの道の確かめも、これより早い
    // 手を比べる時の個数：上回って返せたら（need 以上）降った分も足した個数、届かなければ、作った個数だけ。
    static int told(int made, int taken, int need) { return made + taken >= need ? made + taken : made; }

    // struck：根で確定している分を、向かって来る攻めとして扱う（Outlook::struck）。sample：見えないおじゃまの列の見本。
    void start(const View& v, bool struck, int sample) {
        me_ = v.seat, S_ = v.S, rules_ = v.pub.rules, timing_ = v.pub.timing;
        const RateStep rate = rateStep(*rules_, S_);
        rate_ = rate.rate, change_ = rate.next < 0 ? NEVER : int(std::min<int64_t>(rate.next - S_, NEVER));
        ai::Duel d = v.pub;
        deal(d, v, sample);
        columns_[0] = d.garbageRng[0], columns_[1] = d.garbageRng[1];
        states_.clear(), snaps_.clear(), slots_.assign(256, -1), alive_ = aliveSnaps_ = 0, hidden_ = false;
        const int old = struck ? 0 : d.player[me_].incoming.confirmed;
        root_ = enter(d, old);
        ai::Duel end = d;
        while (end.state == RoundState::Playing && feat::nextEvent(end) >= 0) play(end);
        const ai::DuelPlayer& his = end.player[1 - me_];
        coming_ = end.player[me_].incoming.total() - his.incoming.total() - (his.fallen - d.player[1 - me_].fallen);
        int heights[W];
        his.field.heights(heights);
        const bool safe = v.opOrder || heights[DEATH_X] + (rules_->maxGarbagePerDrop + W - 1) / W < H_DEAD; // （相手はもう置かないので、降るのも1回）
        fixed_ = safe && (!old || (v.order && old <= rules_->maxGarbagePerDrop));
    }
    Line root(const View& v) const {
        const Scoring& s = v.pub.player[me_].scoring;
        Line a;
        a.pool = s.pool, a.bonus = s.allClear, a.state = root_;
        return a;
    }
    // 降る列に、見えない物が無い（どの組の見本でも、見えている組の間は同じ答えになる）。
    bool fixed() const { return fixed_; }
    // 見えない列の見本で変わり得る所を、もう数えた。偽の間に作った並びは、take でほかの見本へ移せる。
    bool hidden() const { return hidden_; }
    // ほかの見本 from の帳簿 state と同じ物（列だけが、この見本の物）。
    int take(const Race& from, int state) {
        const State& s = from.states_[size_t(state)];
        const Snap& snap = from.snaps_[size_t(s.snap)];
        ai::Duel d = snap.d;
        runTo(d, S_ + s.frame + 1);
        d.garbageRng[0] = columns_[0], d.garbageRng[1] = columns_[1];
        return enter(d, snap.old);
    }
    // 向かって来る攻めが確定するフレーム（自分が何も消さない時）。NEVER：来ない。
    int land() const { return states_[size_t(root_)].land; }
    // a の組から数えて、手の終わりがこれより前なら、次の組が出る（始めに確定していた分が残る間は使わない）。fires：個数を作る連鎖の手
    // （相殺で、攻めの確定が遅れる事がある）で、次の組が出る事のあり得る、一番遅い終わり。
    int slack(const Line& a, bool fires = false) const {
        const State& g = states_[size_t(a.state)];
        return std::min(fires ? std::max(g.land, g.settled) : g.land, g.falls - timing_->nextFrames) - a.frames;
    }
    // 何もしない時に、自分の上に残る個数（相手の上に残る分・降る分を引いて）。
    int coming() const { return coming_; }
    // points 点（全消しの上乗せも、できるだけ多めの端数も入れて）の連鎖が、フレーム over までに終わる時に作る個数より、少なくない数。
    int most(int points, int over) const { return points / rateAt(over); }
    // 連鎖だけを数える：a から道 way で撃つ連鎖までに作る個数（step の Step::made と同じ）。
    int fired(Line a, const GameField& before, Pair pair, int id, const Way& way, const ai::Trial& chain) {
        a.pool += rules_->softDropBonus ? way.soft : 0;
        const int check = a.frames + way.check;
        return a.made + fire(a, before, pair, id, check, chain);
    }
    // 始めに確定していた分が、まだ残っている（次の手の終わりに降る）。
    bool waits(const Line& a) const { return snaps_[size_t(states_[size_t(a.state)].snap)].old > 0; }

    // ---- 来方の優劣（net/reply_beam.h が、同じ盤へ来た物を減らすのに使う） ----
    // 帳簿 state のまま、フレーム frame まで何もしない時の帳簿。中身が同じなら、番号も同じ。
    int later(int state, int frame) const {
        for (const State* s = &states_[size_t(state)]; s->next >= 0 && s->nextAt <= frame; s = &states_[size_t(state)]) state = s->next;
        return state;
    }
    // 行き着く所：同じ道をたどる帳簿は、必ず同じ番号になる。
    int last(int state) const { return states_[size_t(state)].end; }
    // 色の駒 colours 個・全部で pieces 個の盤で、起き得る一番長い連鎖の時間。1つの波は色の駒を clearCount 個以上消し、落ちる段の合計は
    // 消える駒の数を超えない。
    int longest(int colours, int pieces) const {
        const int base = std::max({timing_->waveBase - timing_->wavePerCell, timing_->garbageWaveBase, timing_->waveQuick});
        return colours / std::max(1, rules_->clearCount) * base + timing_->wavePerCell * pieces;
    }
    // a から先の、残り left 組で撃てる連鎖の、どの波のレートも、これより低くならない。longest：その先で一番長い連鎖の時間（何回に分けて撃っても、
    // 消える駒の数は決まっているので、波の時間の合計はこれを超えない）。ちょうど相殺し切ると攻めは無くなって、その後も続くので、攻めの確定の
    // フレームでは切らない。前から確定していた分が残る間は、降る時間が分からないので、一番低いレートまで下がると見る。
    int lowest(const Line& a, int longest, int left) const {
        return rateAt(waits(a) ? NEVER : a.frames + left * (LONG_WAY + timing_->nextFrames) + longest);
    }
    int rateAt(int frame) const { return frame < change_ ? rate_ : rules_->rateAt(S_ + frame); }

    // 1手。before：置く前の盤、after：置いて連鎖が全部終わった盤、chain：その連鎖（Trial::frames も入れて）。
    // 盤が変わる時（Step::fell）は、board に降った後の盤を書く。stop：連鎖を撃って、made + taken がこれ以上になったら、その先は数えない（End::Struck）。
    // enters が偽なら、先の帳簿は作らない（帳簿が変わった時の Step::to の state は −1。盤と終わり方だけが要る時に使う）。
    Step step(const Line& a, const GameField& before, Pair pair, int id, const Way& way, const GameField& after, const ai::Trial& chain, GameField& board, int stop = NEVER, bool enters = true) {
        Step s;
        s.to = a, s.made = a.made;
        s.to.pool += rules_->softDropBonus ? way.soft : 0;
        const int check = a.frames + way.check, over = check + chain.frames;
        int made = 0;
        if (chain.chains) {
            made = fire(s.to, before, pair, id, check, chain);
            s.to.bonus = after.f.empty();
            s.to.made = s.made += made;
            if (s.made + a.taken >= stop) return s.end = End::Struck, s;
        }
        const State& g = states_[size_t(a.state)];
        const Snap& snap = snaps_[size_t(g.snap)];
        const bool waits = snap.old > 0;
        const bool moves = made || (chain.chains && g.sent); // 帳簿が変わる
        if (moves && (waits || over >= g.soonest)) {
            // （相手の物が全部着いた後なら、相殺し切れなかった分は必ず確定していて、この手の終わりに降る）
            if (!waits && over >= g.settled && s.made + a.taken < coming_) return s.end = End::Struck, s;
            return follow(a, before, pair, id, way, made, board, enters);
        }
        // （確定した攻めが後ろにあっても、1回に降る分が全部前からの物なら、攻めはまだ降らない）
        if (over >= g.land && !(waits && snap.drop.taken == rules_->maxGarbagePerDrop)) return s.end = End::Struck, s;
        s.to.frames = over + timing_->nextFrames;
        s.deep = moves;
        if (waits) {
            const Drop& drop = snap.drop;
            int floors[W], fell[W];
            board = after, garbageFloors(board, floors);
            for (int x = 0; x < W; ++x) addGarbage(board, x, fell[x] = drop.count[size_t(x)]);
            s.to.frames += timing_->garbageFrames(floors, fell, drop.taken), s.to.taken += drop.taken;
            s.fell = true, hidden_ = hidden_ || drop.hidden;
            s.to.state = snap.fell;
            if (board.dead()) s.end = End::Lost;
        }
        if (!s.deep && s.to.frames >= g.falls) s.end = End::Struck; // （次の組が出る前に、相手が窒息して局が終わる）
        if (s.end == End::Next && !s.deep) s.to.state = later(s.to.state, s.to.frames);
        return s;
    }
    // 何も消えず、おじゃまも降らない手（step の一番ふつうの場合）。偽：次の組は出ない。
    bool pass(const Line& a, const Way& way, Line& to) const {
        const State& g = states_[size_t(a.state)];
        const int over = a.frames + way.check;
        to = a, to.frames = over + timing_->nextFrames;
        if (over >= g.land || to.frames >= g.falls) return false;
        to.pool += rules_->softDropBonus ? way.soft : 0;
        if (g.next >= 0 && g.nextAt <= to.frames) to.state = later(a.state, to.frames);
        return true;
    }

    // 帳簿の変わる連鎖の手を、Duel で進める。to.state に、その先の帳簿を入れる。made：その連鎖が作る個数。
    Step follow(const Line& a, const GameField& before, Pair pair, int id, const Way& way, int made, GameField& board, bool enters = true) {
        Step s;
        s.to = a, s.made = s.to.made = a.made + made, s.to.state = -1;
        const Snap& snap = snaps_[size_t(snapOf(a.state))];
        ai::Duel d = snap.d;
        int old = snap.old;
        if (d.state != RoundState::Playing) return s.end = End::Struck, s;
        ai::DuelPlayer& p = d.player[me_];
        const int64_t at = S_ + a.frames;
        d.frame = at + 1; // （帳簿が同じ間は、何も起きない）
        p.field = before, p.scoring.pool = a.pool, p.scoring.allClear = a.bonus, p.spawnFrame = at;
        feat::putPair(d, me_, id, pair, way);
        while (d.state == RoundState::Playing && p.phase != ai::DuelPhase::Control) {
            const int fallen = p.fallen;
            const bool seen = d.nextGarbageOrder[size_t(me_)].has_value();
            play(d);
            // （1つのフレームで、確定した分が相殺で減り、別の分が確定する事は無い：相殺は、確定した分を最後に使う）
            const int fell = p.fallen - fallen;
            old = std::min(old, p.incoming.confirmed + fell);
            if (!fell) continue;
            if (fell > old) return s.end = End::Struck, s; // （先に確定した分から降る）
            if (fell % W && !seen) hidden_ = true;
            old -= fell, s.to.taken += fell, s.fell = true;
        }
        if (d.state != RoundState::Playing) return s.end = p.phase == ai::DuelPhase::Dead ? End::Lost : End::Struck, s;
        board = p.field;
        s.to.frames = int(d.frame - 1 - S_), s.to.pool = p.scoring.pool, s.to.bonus = p.scoring.allClear;
        if (enters) s.to.state = enter(d, old);
        return s;
    }

    // 控えが増えたら、並び lines（Line line を持つ物の列）から届かない帳簿を捨てる。番号は付け替わるが、大小の順は変わらない。
    template <class Lines> void tidy(Lines& lines) {
        if (states_.size() < std::max<size_t>(KEPT, 2 * alive_) && snaps_.size() < std::max<size_t>(KEPT / 8, 2 * aliveSnaps_)) return;
        RoomyVector<int> &to = to_, &snapTo = snapTo_, &rest = rest_;
        to.assign(states_.size(), -1), snapTo.assign(snaps_.size(), -1), rest.clear();
        const auto reach = [&](int n) {
            for (; n >= 0 && to[size_t(n)] < 0; n = states_[size_t(n)].next) {
                to[size_t(n)] = 0;
                if (const int k = states_[size_t(n)].snap; snapTo[size_t(k)] < 0) {
                    snapTo[size_t(k)] = 0;
                    if (snaps_[size_t(k)].fell >= 0) rest.push_back(snaps_[size_t(k)].fell);
                }
            }
        };
        reach(root_);
        for (const auto& a : lines) reach(a.line.state);
        while (!rest.empty()) {
            const int n = rest.back();
            rest.pop_back(), reach(n);
        }
        int count = 0, snaps = 0;
        for (size_t n = 0; n < to.size(); ++n)
            if (to[n] >= 0) to[n] = count, states_[size_t(count++)] = states_[n];
        for (size_t k = 0; k < snapTo.size(); ++k)
            if (snapTo[k] >= 0) snapTo[k] = snaps, snaps_[size_t(snaps++)] = snaps_[k];
        states_.resize(size_t(count)), snaps_.resize(size_t(snaps), snaps_.front());
        for (State& s : states_) {
            s.snap = snapTo[size_t(s.snap)], s.end = to[size_t(s.end)];
            if (s.next >= 0) s.next = to[size_t(s.next)];
        }
        for (Snap& s : snaps_)
            if (s.fell >= 0) s.fell = to[size_t(s.fell)];
        for (auto& a : lines) a.line.state = to[size_t(a.line.state)];
        root_ = to[size_t(root_)], alive_ = states_.size(), aliveSnaps_ = snaps_.size();
        std::fill(slots_.begin(), slots_.end(), -1);
        for (int n = 0; n < count; ++n) *slot(states_[size_t(n)].key) = n;
    }

private:
    static constexpr int H_DEAD = 12;      // 3列目がこの高さになると窒息する
    static constexpr size_t KEPT = 8192;   // 帳簿の番号がこれだけ増えるまでは、捨てない（控えはその8分の1）

    // 1回に降る分。
    struct Drop {
        int taken = 0;
        std::array<int8_t, W> count{};
        bool hidden = false; // 列は、見本の乱数で引いた
    };
    // 帳簿の控え：follow が進め始める所。
    struct Snap {
        ai::Duel d;    // 自分は組を持っていて、まだ置いていない
        int old = 0;   // 確定している個数のうち、向かって来る攻めでない分
        Drop drop;     // その分から、次の手の終わりに降る物
        int fell = -1; // それが降った後の帳簿（同じフレーム）
    };
    // 帳簿：自分が個数を作るまでの間、向かって来る物の進み方は1つに決まる。中身（両席へ向かう物と、相手の姿）が同じ物は1つだけ作るので、
    // 違う道をたどって来た並びも、同じ中身になった所から先は、同じ番号を通る。
    struct State {
        uint64_t key = 0;
        int next = -1, nextAt = NEVER; // 次の出来事の後の帳簿と、そのフレーム
        int end = -1;        // 行き着く所
        int snap = -1;       // 控えと、
        int frame = 0;       // その控えから進めて、この帳簿になるフレーム
        int land = NEVER;    // 攻めが確定するフレーム（もう確定していれば0）
        int falls = NEVER;   // 相手が窒息するフレーム
        int soonest = NEVER; // 自分が相殺して早まる時も、これより前には確定しない（相手も窒息しない）
        int settled = 0;     // 相手の物が全部着いて、確定し終わるフレーム（自分の相殺で遅れる分も見て）
        int confirmAt = NEVER; // 決まっている確定のフレーム
        int confirmed = 0;
        bool sent = false;   // 相手へ向かっている物がある
        bool struck = false; // 攻めが確定している
        bool over = false;   // 相手が窒息した
    };

    // 連鎖が作る個数。端数の点を a に残す。check：最初の波のフレーム。
    int fire(Line& a, const GameField& before, Pair pair, int id, int check, const ai::Trial& chain) {
        if (chain.chains < rules_->chainRequirement) return 0;
        const int points = chain.points + (a.bonus ? rules_->allClearBonus : 0), rate = rateAt(check);
        if (check + chain.frames < change_ || rateAt(check + chain.frames) == rate) {
            const int pool = a.pool + points, made = pool / rate;
            return a.pool = pool - made * rate, made;
        }
        // 連鎖の途中でレートが変わる：波ごとに直す
        const Waves& waves = wavesOf(before, pair, id);
        int pool = a.pool + (a.bonus ? rules_->allClearBonus : 0), made = 0;
        for (int k = 0; k < waves.count; ++k) {
            const int per = rateAt(check + waves.at[size_t(k)]), sent = (pool + waves.points[size_t(k)]) / per;
            pool += waves.points[size_t(k)] - sent * per, made += sent;
        }
        return a.pool = pool, made;
    }
    // 連鎖の、個数を作る波ごとの、始まるフレーム（最初の波から）と点（全消しの上乗せは入れない）。
    struct Waves {
        GameField before;
        Pair pair{};
        int id = -1, count = 0;
        std::array<int, W * 14 / 2> at{}, points{};
    };
    // （同じ手を、違う来方から続けて数えるので、最後の1つを覚えておく。ぞろ目の2つの向きは、同じ盤になる）
    const Waves& wavesOf(const GameField& before, Pair pair, int id) {
        if (pair.axis == pair.child) id %= PLACEMENTS / 2;
        if (waves_.id == id && waves_.pair.axis == pair.axis && waves_.pair.child == pair.child && waves_.before == before) return waves_;
        PlayerCore own;
        Incoming none;
        ChainState state;
        WaveReport wave;
        waves_.before = before, waves_.pair = pair, waves_.id = id, waves_.count = 0;
        own.field = before;
        place(own.field, placement(id), pair);
        for (int at = 0, held = 0; chainWave(own, none, *rules_, 1, state, wave); at += wave.frames(*timing_)) {
            held += wave.points;
            if (state.chains < rules_->chainRequirement) continue; // （決まりの連鎖数に届いた波で、まとめて数える）
            waves_.at[size_t(waves_.count)] = at, waves_.points[size_t(waves_.count++)] = held, held = 0;
        }
        return waves_;
    }

    // 次の出来事まで進める。相手に端数のおじゃまが降って、見えない列によって窒息が変わり得る時は、hidden_ を立てる。
    void play(ai::Duel& d) {
        const size_t him = size_t(1 - me_);
        const int fallen = d.player[him].fallen;
        const bool seen = d.nextGarbageOrder[him].has_value();
        d.run(feat::nextEvent(d) + 1);
        if (d.player[him].fallen == fallen || seen || (d.player[him].fallen - fallen) % W == 0) return;
        int heights[W];
        d.player[him].field.heights(heights);
        if (heights[DEATH_X] == H_DEAD - 1 || heights[DEATH_X] == H_DEAD) hidden_ = true; // （列によって、高さは1段だけ違う）
    }

    // 中身の要約。時刻は、根からの差で入れる。
    uint64_t keyOf(const ai::Duel& d, int old) const {
        env::KeyMixer m;
        const ai::DuelPlayer& his = d.player[1 - me_];
        const auto since = [&](int64_t frame) { return frame < 0 ? -1 : int(frame - S_); };
        const auto add = [&](const Incoming& in, bool done) {
            m.add(in.pending, in.confirmed);
            m.add(in.flyCount | in.airCount << 4 | in.ownCount << 8 | int(done) << 12, since(in.confirmAt));
            for (int k = 0; k < in.flyCount; ++k) m.add(since(in.fly[size_t(k)].at), in.fly[size_t(k)].amount);
            for (int k = 0; k < in.airCount; ++k) m.add(since(in.air[size_t(k)].at), in.air[size_t(k)].amount);
            for (int k = 0; k < in.ownCount; ++k) m.add(since(in.own[size_t(k)].at), in.own[size_t(k)].amount);
        };
        const Incoming& mine = d.player[me_].incoming;
        add(mine, mine.chainDone);
        // （自分の連鎖はもう終わっている。相手の側の chainDone は、まだ着いていない物がある時だけ意味を持つ）
        add(his.incoming, his.incoming.chainDone && (his.incoming.flyCount || his.incoming.airCount || mine.ownCount));
        const bool still = his.phase == ai::DuelPhase::Control || his.phase == ai::DuelPhase::Dead;
        m.add(int(his.phase) | int(d.state) << 4, still ? 0 : since(his.at));
        m.add(his.fallen, old);
        if (old) { // （残っている分が降る列）
            Rng columns = d.garbageRng[me_];
            m.add(columns.next());
            uint64_t order = 1;
            if (const auto& seen = d.nextGarbageOrder[size_t(me_)])
                for (const uint8_t x : *seen) order = order << 3 | x;
            m.add(order);
            if (const auto& c = d.columns[size_t(me_)]) m.add(c->key());
        }
        return m.done().a;
    }
    // 要約 key の入る所（まだ無ければ −1 が入っている）。
    int* slot(uint64_t key) {
        const size_t mask = slots_.size() - 1;
        for (size_t i = size_t(key >> 16) & mask;; i = (i + 1) & mask)
            if (slots_[i] < 0 || states_[size_t(slots_[i])].key == key) return &slots_[i];
    }
    int found(uint64_t key) { return *slot(key); }
    int add(uint64_t key, const ai::Duel& d, int old, int snap) {
        if ((states_.size() + 1) * 2 > slots_.size()) {
            slots_.assign(slots_.size() * 2, -1);
            for (size_t n = 0; n < states_.size(); ++n) *slot(states_[n].key) = int(n);
        }
        const Incoming &in = d.player[me_].incoming, &his = d.player[1 - me_].incoming;
        State s;
        s.key = key, s.snap = snap, s.frame = int(d.frame - 1 - S_);
        s.sent = his.total() > 0 || his.confirmAt >= 0;
        s.struck = in.confirmed > old, s.over = d.state != RoundState::Playing;
        s.confirmed = in.confirmed;
        if (in.confirmAt >= 0) s.confirmAt = int(in.confirmAt - S_);
        // （自分の相殺で遅れるのは、相手の波の放たれるフレームだけ：最後の波から、相殺待ち・予告に出る・着く、まで）
        s.settled = int(d.player[1 - me_].chain.lastWave - S_) + timing_->attackOffset + 2 * timing_->attackFlight;
        *slot(key) = int(states_.size());
        states_.push_back(s);
        return int(states_.size()) - 1;
    }
    // d（自分の組が出た所）の帳簿。old：確定している分のうち、向かって来る攻めでない個数。
    int enter(const ai::Duel& from, int old) {
        const uint64_t key = keyOf(from, old);
        if (const int n = found(key); n >= 0) return n;
        const int snap = int(snaps_.size());
        snaps_.push_back(Snap{from, old, {}, -1});
        if (old > 0) {
            ai::Duel next = from;
            auto& order = next.nextGarbageOrder[size_t(me_)];
            Drop drop;
            GameField empty;
            Incoming in;
            int placed[W];
            in.confirmed = old;
            drop.taken = dropGarbage(empty, in, *rules_, next.garbageRng[me_], placed, order ? &*order : nullptr);
            drop.hidden = drop.taken % W && !order;
            for (int x = 0; x < W; ++x) drop.count[size_t(x)] = int8_t(placed[x]);
            next.player[me_].incoming.confirmed -= drop.taken, next.usedOrder(me_, drop.taken);
            const int fell = enter(next, old - drop.taken);
            snaps_[size_t(snap)].drop = drop, snaps_[size_t(snap)].fell = fell;
        }
        ai::Duel d = from;
        const int first = add(key, d, old, snap);
        // 出来事ごとに進める。もうある中身になったら、その先は同じ。
        path_.assign(1, first);
        while (d.state == RoundState::Playing && feat::nextEvent(d) >= 0) {
            play(d);
            const uint64_t now = keyOf(d, old);
            const int at = path_.back(), known = found(now);
            if (known == at) continue; // （何も変わらない）
            const int to = known >= 0 ? known : add(now, d, old, snap);
            states_[size_t(at)].next = to, states_[size_t(at)].nextAt = int(d.frame - 1 - S_);
            if (known >= 0) break;
            path_.push_back(to);
        }
        for (size_t k = path_.size(); k-- > 0;) { // 後ろから：その先で起きる事
            State& s = states_[size_t(path_[k])];
            s.end = path_[k];
            if (s.next >= 0) {
                const State& n = states_[size_t(s.next)];
                s.end = n.end;
                s.land = n.struck ? s.nextAt : n.land, s.falls = n.over ? s.nextAt : n.falls;
                if (!n.struck && !n.over) s.soonest = n.soonest;
                s.settled = std::max(n.settled, n.confirmed > s.confirmed ? s.nextAt : 0);
            }
            if (s.struck) s.land = 0;
            s.soonest = std::min({s.soonest, s.confirmAt, s.land, s.falls});
        }
        return first;
    }
    // 帳簿 state の始まりの控え（無ければ、前の控えから進めて作る）。
    int snapOf(int state) {
        const State& s = states_[size_t(state)];
        const Snap& from = snaps_[size_t(s.snap)];
        const int64_t until = S_ + s.frame + 1;
        if (from.d.frame >= until) return s.snap;
        Snap next = from;
        runTo(next.d, until);
        if (next.old) next.fell = later(from.fell, s.frame);
        snaps_.push_back(next);
        return states_[size_t(state)].snap = int(snaps_.size()) - 1;
    }

    int me_ = 0;
    int64_t S_ = 0;
    const Rules* rules_ = nullptr;
    const Timing* timing_ = nullptr;
    int rate_ = 70, change_ = NEVER; // 根のレートと、次に変わるフレーム
    int coming_ = 0, root_ = 0;
    bool fixed_ = true, hidden_ = false;
    Rng columns_[2]{Rng(0), Rng(0)}; // この見本の、席ごとの列の乱数
    RoomyVector<State> states_;
    RoomyVector<Snap> snaps_;
    RoomyVector<int> slots_; // 要約から番号
    RoomyVector<int> path_;
    RoomyVector<int> to_, snapTo_, rest_; // tidy の作業用
    Waves waves_;
    size_t alive_ = 0, aliveSnaps_ = 0; // 前に捨てた後に残った数
};

} // namespace juraic::net::reply
