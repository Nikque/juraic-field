#pragma once
// 相手の窒息・自席の窒息がもう決まっているかの判じと、その間に自席が打つ「何も消えない手」。席（real/net_seat.h）だけが使う。
//
// OwnLoss::certain：自席の窒息。下の LastMoves とは別の部品（こちらは、助かる道を1つでも見落とすと、勝てた局を落とす）。
// LastMoves::certain：相手がこれからどう打っても必ず窒息する時だけ真（向かっているおじゃまで埋まる・もう埋まっている・3列目にしか置けない）。
//   相手の全部の置き方を、ai/duel.h の Duel で実際に進めて確かめる。1つでも生き残る道があれば偽。上限までに調べ終わらない時も偽。
//   組      相手の手の中の組と見えている組は本当の色。その先は、多くて UNSEEN 組まで、使う色の全部の組み合わせ。
//   速さ    おじゃまの帳簿がまだ動いている間（着く・確定する前）は、固定の時刻を分けて全部試す：消えない手は、いちばん早い時と、帳簿が動く
//           フレームごと。消える手は、毎フレーム。いちばん早い時は、道の表の時刻より JITTER フレーム早く見る。
//   相殺    1つの連鎖を、いちばん多く相殺できる場合（組ごとに STALL 秒まで粘ってレートが下がった後・下入力の点が多い・端数の点が最大）と、
//           いちばん少ない場合の両方で進める。残る個数が違えば、その間の全部の個数で確かめる（SPREAD 個より広ければ偽）。
//   列      1段に満たないおじゃまの列は、全部の選び方で確かめる。次に降る分の順が読めていれば（World::order）、その1回だけは、その順で確かめる。
//   自席    何も消さず、何も送らないと置く。相手の連鎖から自席へ1個でも届くなら偽。
// quietMoves：何も消えず、窒息せず、見えている組（多くて3組）を同じように打ち続けられる手（ビット）。plainMoves：うち、3列目を高くしない手。
#include "net/search.h" // （ぞろ目の2つの向き：tree::twinOf）
#include "net/world.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>

namespace juraic::net::seat {

class LastMoves {
public:
    static constexpr int DEPTH = 8, UNSEEN = 1, JITTER = 2, STALL = 10, SPREAD = 12, SOFT_MOST = 20; // SOFT_MOST：1組で入る下入力の点は、これより多くない
    static constexpr int LEAST_CHECK = 12; // どの道の確かめも、出てからこれより早くない

    int steps = 0;    // 進めた手の数
    bool cut = false; // 上限で打ち切った
    int depth = 0;    // 見た一番先の組（0：相手のいまの組）

    // me は操作中で、その組はちょうど今出た（または、空中にある）。micros 0：時間では打ち切らない。
    bool certain(const World& w, int me, int maxSteps, int64_t micros = 0) {
        steps = 0, cut = false, depth = 0;
        const ai::DuelPlayer &own = w.d.player[me], &his = w.d.player[1 - me];
        if (w.d.state != RoundState::Playing || own.phase != ai::DuelPhase::Control || own.incoming.total() > 0) return false;
        if (his.phase == ai::DuelPhase::Control && !narrow(his)) return false;
        w_ = &w, me_ = me, him_ = 1 - me, limit_ = maxSteps, rules_ = w.d.rules;
        until_ = micros > 0 ? Clock::now() + std::chrono::microseconds(micros) : Clock::time_point::max();
        for (int k = 0; k < DEPTH; ++k) late_[size_t(k)] = *rules_, late_[size_t(k)].marginSeconds -= STALL * (k + 1);
        ai::Duel d = view(w, me).pub; // （まだ見えていない固定は、手の中の組として扱う）
        d.nextGarbageOrder[size_t(him_)] = w.order[him_];
        d.columns = {};
        if (w.order[him_]) d.columns[size_t(him_)] = w.d.columns[size_t(him_)];
        received_ = d.player[me_].incoming.received;
        ai::DuelPlayer& p = d.player[him_];
        if (p.phase == ai::DuelPhase::Control) return appears(d, 0);
        if (p.phase != ai::DuelPhase::Check || settled(d)) return ends(d, -1);
        for (int late = -JITTER; late <= JITTER; ++late) { // （着地の時刻が1、2フレーム違うと、降る前にもう1組打てる事がある）
            ai::Duel b = d;
            b.player[him_].at = std::max(d.frame, p.at + late);
            if (!ends(b, -1)) return false;
        }
        return true;
    }

private:
    using Clock = std::chrono::steady_clock;
    using Order = std::array<uint8_t, W>;
    static constexpr int ROOM = 8; // 3列目のほかに、これより多く空いていれば、おじゃま無しでは窒息しないとみる
    static constexpr Order THIRD_LAST{0, 1, 3, 4, 5, 2}; // 端数が3列目に降らない順

    bool spend() {
        if (cut || ++steps > limit_ || (until_ != Clock::time_point::max() && !(steps & 31) && Clock::now() >= until_)) return cut = true, false;
        return true;
    }
    static bool settled(const ai::Duel& d) { return ledgerNext(d.player[0].incoming, d.frame) < 0 && ledgerNext(d.player[1].incoming, d.frame) < 0; }

    // 相手の次の組が出るまで（か、局が終わるまで）進めた所。
    struct End {
        ai::Duel d;
        bool dead = false, back = false; // back：自席へおじゃまが届く
        int dropped = 0, left = 0;       // 降った個数、降る前に相手の上にあった個数（相殺の後）
    };
    // order：次に降る分の順が読めていない時に、代わりに使う順。
    End play(const ai::Duel& from, const Order& order) const {
        End e;
        e.d = from;
        auto& next = e.d.nextGarbageOrder[size_t(him_)];
        const bool read = next.has_value();
        if (!read) next = order;
        const ai::DuelPlayer& p = e.d.player[him_];
        const int fallen = p.fallen;
        while (e.d.state == RoundState::Playing && p.phase != ai::DuelPhase::Control)
            if (!e.d.run(e.d.frame + (int64_t(1) << 30))) break;
        e.dead = p.phase == ai::DuelPhase::Dead;
        e.back = e.d.player[me_].incoming.received != received_ || (!e.dead && p.phase != ai::DuelPhase::Control);
        e.dropped = p.fallen - fallen, e.left = p.incoming.total() + e.dropped;
        if (!read) next.reset(); // （降らなければ、代わりの順が残っている）
        return e;
    }

    // 相手の手（depth 番目）が固定した後：どの列に降っても窒息するか、その先のどの手でも窒息するか。
    bool ends(const ai::Duel& d, int at) {
        if (!spend()) return false;
        End e = play(d, THIRD_LAST);
        return afterPlay(d, at, e);
    }
    bool afterPlay(const ai::Duel& d, int at, End& e) {
        if (e.back) return false;
        if (e.dead) return true; // （3列目に端数が降らなくても窒息する。降ればなおさら）
        const int part = e.dropped % W;
        if (!part || d.nextGarbageOrder[size_t(him_)]) return next(e.d, at);
        for (unsigned columns = 0; columns < 1u << W; ++columns) {
            if (std::popcount(columns) != part) continue;
            Order order{};
            int n = 0;
            for (const unsigned in : {columns, ~columns & ((1u << W) - 1)})
                for (unsigned left = in; left; left &= left - 1) order[size_t(n++)] = uint8_t(std::countr_zero(left));
            if (!spend()) return false;
            End o = play(d, order);
            if (!o.dead && (o.back || !next(o.d, at))) return false;
        }
        return true;
    }
    bool next(ai::Duel& d, int at) {
        ai::DuelPlayer& p = d.player[him_];
        if (p.chain.chains > 0) p.scoring.pool = std::max(p.scoring.pool, rules_->rateAt(d.frame) - 1); // （端数の点は、連鎖の時刻で変わる）
        return appears(d, at + 1);
    }

    // 窒息が決まっている見込みがあるか：向かっているおじゃまが3列目に届くか、3列目のほかがほとんど空いていない（早く外すため。偽なら調べない）。
    static bool narrow(const ai::DuelPlayer& p) {
        int h[W], room = 0;
        p.field.heights(h);
        for (int x = 0; x < W; ++x) room += x == DEATH_X ? 0 : std::max(0, H - h[x]);
        return h[DEATH_X] + p.incoming.total() / W > DEATH_Y || room <= ROOM;
    }

    // 相手の組（at 番目）が手の中にある所。
    bool appears(const ai::Duel& d, int at) {
        const ai::DuelPlayer& p = d.player[him_];
        int h[W];
        p.field.heights(h);
        if (at >= DEPTH || !narrow(p)) return false;
        depth = std::max(depth, at);
        Moves m;
        m.legal = legalPlacements(p.field, h);
        if (!m.legal || !times(d, m)) return false;
        const int index = p.nextPair - 1;
        if (index < w_->known) return hand(d, at, pairAt(*w_, index), m);
        if (index >= w_->known + UNSEEN) return false;
        bool top = false; // 軸と子の並びで違いが出るのは、14段目に置ける列がある時だけ
        for (int x = 0; x < W; ++x) top = top || (h[x] == 12 && !p.field.row14[size_t(x)]);
        for (int a = 0; a < rules_->colorsInPlay(); ++a)
            for (int b = top ? 0 : a; b < rules_->colorsInPlay(); ++b)
                if (!hand(d, at, Pair{rules_->palette[size_t(a)], rules_->palette[size_t(b)]}, m)) return false;
        return true;
    }

    struct Moves {
        unsigned legal = 0;
        std::array<int64_t, 24> event{}; // 帳簿が動くフレーム（相手が置かずに待つ時）
        int events = 0;
        std::array<int64_t, PLACEMENTS> check;
        bool ready = false;
    };
    // 偽：確定しないままの分があるなど、数えられない。
    bool times(const ai::Duel& d, Moves& m) const {
        ai::Duel e = d;
        for (;;) {
            const int64_t a = ledgerNext(e.player[0].incoming, e.frame), b = ledgerNext(e.player[1].incoming, e.frame);
            const int64_t at = a < 0 ? b : b < 0 ? a : std::min(a, b);
            if (at < 0) break;
            if (m.events == int(m.event.size()) || at > d.frame + 300) return false;
            m.event[size_t(m.events++)] = at;
            e.run(at + 1);
        }
        return !e.player[him_].incoming.pending && e.player[me_].incoming.received == received_;
    }

    // 組 pair を、置けるどこへ・いつ置いても窒息するか。
    bool hand(const ai::Duel& d, int at, Pair pair, Moves& m) {
        const ai::DuelPlayer& p = d.player[him_];
        std::array<int64_t, PLACEMENTS> first;
        const int64_t common = std::max(d.frame, p.spawnFrame + LEAST_CHECK);
        unsigned firing = 0, open = 0;
        for (unsigned left = m.legal; left; left &= left - 1) {
            const int id = std::countr_zero(left), twin = pair.axis == pair.child ? tree::twinOf(id) : id;
            int64_t when = common;
            if (m.events) {
                if (!m.ready) m.check[size_t(id)] = soonest(d, id, m);
                when = m.check[size_t(id)];
            }
            if (twin < id && (m.legal >> twin & 1)) { // （ぞろ目：同じ盤になる向きは1つにまとめ、早い方の時刻を使う）
                first[size_t(twin)] = std::min(first[size_t(twin)], when);
                continue;
            }
            first[size_t(id)] = when, open |= 1u << id;
            GameField g = p.field;
            juraic::place(g, placement(id), pair);
            Wave wave;
            if (findWaveFor(g.f, wave, rules_->clearCount, false)) firing |= 1u << id;
        }
        m.ready = true;
        const int64_t last = m.events ? m.event[size_t(m.events - 1)] : -1;
        for (unsigned left = firing; left; left &= left - 1) { // （助かる道は、消える手にある事が多いので先に見る）
            const int id = std::countr_zero(left);
            for (int64_t check = first[size_t(id)];; ++check) {
                if (!fires(d, at, id, pair, check)) return false;
                if (check > last) break;
            }
        }
        for (unsigned left = open & ~firing; left; left &= left - 1) {
            const int id = std::countr_zero(left);
            if (!ends(put(d, id, pair, first[size_t(id)], SOFT_MOST), at)) return false;
            for (int k = 0; k < m.events; ++k)
                if (m.event[size_t(k)] > first[size_t(id)] && !ends(put(d, id, pair, m.event[size_t(k)], SOFT_MOST), at)) return false;
        }
        return true;
    }
    // いちばん早い確かめ。帳簿がもう動かなければ、時刻はレートにしか効かないので、道は引かない。
    int64_t soonest(const ai::Duel& d, int id, const Moves& m) const {
        const ai::DuelPlayer& p = d.player[him_];
        int check = LEAST_CHECK;
        if (m.events)
            if (const Way way = wayOf(p.field, id, *w_->setup); way.check > 0) check = std::max(check, way.check - JITTER);
        return std::max(d.frame, p.spawnFrame + check);
    }
    ai::Duel put(const ai::Duel& d, int id, Pair pair, int64_t check, int soft) const {
        ai::Duel b = d;
        b.place(him_, placement(id), pair, std::max<int64_t>(0, check - 3), soft);
        b.player[him_].at = check;
        return b;
    }
    // 消える手。
    bool fires(const ai::Duel& d, int at, int id, Pair pair, int64_t check) {
        ai::Duel most = put(d, id, pair, check, SOFT_MOST), least = put(d, id, pair, check, 0);
        most.rules = &late_[size_t(at)];
        least.player[him_].scoring.pool = 0;
        if (!spend() || !spend()) return false;
        End a = play(most, THIRD_LAST);
        if (a.back) return false;
        if (a.dead) return true; // （残る個数がこれより多くても、3列目に降る段は減らない）
        const End b = play(least, THIRD_LAST);
        const int more = b.left - a.left;
        if (more < 0 || more > SPREAD) return false;
        if (!spend() || !afterPlay(most, at, a)) return false;
        for (int k = 1; k <= more; ++k) {
            ai::Duel c = most;
            c.player[him_].incoming.confirmed += k;
            if (!ends(c, at)) return false;
        }
        return true;
    }

    const World* w_ = nullptr;
    const Rules* rules_ = nullptr;
    std::array<Rules, DEPTH> late_{};
    int me_ = 0, him_ = 1, limit_ = 0;
    int64_t received_ = 0;
    Clock::time_point until_{};
};

// 自席がこれからどこへ・いつ置いても必ず窒息する時だけ真。「少なくともこれだけは降る」事だけを使い、少しでも確かめ切れない時は偽。
//   降る物    もう自分の上に着いている分だけを数える（飛んでいる分・相手の連鎖のこの先の分は、無いと置く）。1回の上限（30個＝5段）がそろって降る時
//             だけ先へ進むので、列の選び方・端数は出て来ない。足りなくなり得る所で偽。相手が後から何個送って来ても、降る形は変わらない
//             （相殺は、後から来た分が先に減る）。
//   確定      もう確定している分。exact（相手の連鎖が見えている盤のとおりに進むと言い切れる席＝ゲームの中の対戦）の時は、着いていてまだ確定していない
//             分も使う：相手の連鎖を進めて、確定するフレーム（due）を出し、それより前に着け得る組は「降らない」と「降る」の両方を調べる。
//   相殺      1つの連鎖で、いちばん多く減らせる数だけ減ったと置く：持ち越しの点はレート1つ分、下入力の点は SOFT 点、レートは、組ごとに HOLD 秒まで
//             粘った後の一番低い物。全消しの加点も入れる（exact でない時は、いつも持っていると置く）。
//   置き方    届くかどうかは見ず、形として置ける所の全部。
//   組        窓に見えている組は本当の色、その先は、5色の全部の並び。
//   相手      新しく何を打ってもよい（上のとおり、降る形は変わらない）。こちらより先に窒息させられ得る時は偽：上に1個でもある時、3列目が LOW 段より高い
//             時、3列目からまっすぐ歩いて行ける列に、縦に ROOM 組を置けない時、こちらが ROOM 組 × HOLDS 秒より長く生き延び得る時。
//   読み違い  自席の盤に浮いた駒や、もう消えるはずの並びがある時、組の色が読めていない時は偽。
//   数えない物  反転の往復で同じ組を HOLD 秒より長く持ち続ける道と、相手が自分から3列目へ積んで窒息する道。
class OwnLoss {
public:
    static constexpr int HOLD = 32; // 組を手に持っている時間（秒）。反転の往復を除けば、落ちる・床蹴り8回・段を下りて着き直す分を全部足しても30秒に届かない
    static constexpr int SOFT = 260; // その間に入る下入力の点：11段、床蹴りで上がった8段、反転（9フレームに1回まで）で上がった段、着地の2点
    static constexpr int ROOM = 16, LOW = 6, HOLDS = 11; // HOLDS：組は、いちばん高い盤でも、この秒数までは（反転なしで）手に持っていられる
    static constexpr int DEPTH = 8;
    static constexpr int LEAST_CHECK = 12, EARLIER = 4; // 出てから、着いて消えるかを見るまで：どの道もこれより長い、道の表の一番早い物からこれだけ早く見る
    static constexpr int DUE_MOST = 120, LATE = 2;      // 確定まで待つのは、これより先まではしない。確定を、これだけ遅く見る

    int steps = 0;    // 置いてみた数
    bool cut = false; // 上限で打ち切った
    struct Used {
        int64_t covered = 0, waited = 0, unseen = 0, chains = 0;
    } used; // 数え物（ためて行く）：何色でも消えないので調べずに済ませた、確定前に着け得るので両方を調べた、見えていない組、連鎖

    // me は操作中。sure：確定していると読めている個数（w の中の確定がこれより多い時は、これだけを数える）。micros 0：時間では打ち切らない。
    bool certain(const World& w, int me, bool exact, int maxSteps, int64_t micros = 0, int sure = 1 << 30) {
        steps = 0, cut = false;
        w_ = &w, rules_ = w.d.rules, limit_ = maxSteps;
        until_ = micros > 0 ? Clock::now() + std::chrono::microseconds(micros) : Clock::time_point::max();
        full_ = rules_->maxGarbagePerDrop, start_ = w.d.frame, known_ = std::min(w.known, windowKnown(w.d));
        if (w.d.state != RoundState::Playing || w.d.player[me].phase != ai::DuelPhase::Control || rules_->clearCount != 4 || full_ < W || full_ % W) return false;
        ai::Duel d = view(w, me).pub;
        d.columns = {};
        const ai::DuelPlayer &own = d.player[me], &his = d.player[1 - me];
        if (his.phase == ai::DuelPhase::Dead || his.incoming.total() > 0 || !roomy(his.field) || !settled(own.field)) return false;
        State s{own, std::min(own.incoming.confirmed, sure), 0, own.nextPair - 1, 0, own.spawnFrame};
        if (s.sure < full_) { // 確定している分だけでは足りない
            if (!exact || s.sure || !confirmed(d, me, s.due)) return false;
            s.sure = own.incoming.pending;
        }
        for (int k = 0; k < own.incoming.ownCount; ++k) s.sure -= own.incoming.own[size_t(k)].amount; // （前の連鎖の、まだ引いていない相殺）
        s.core.scoring.pool = std::max(s.core.scoring.pool, rules_->targetPoints);
        s.core.scoring.allClear |= !exact;
        return lost(s, 0);
    }
    // Keep a firing move if the rival can stack out before or on our next spawn.
    bool firstToLose(const World& w, int me, unsigned legal) {
        const View v = view(w, me);
        const auto& own = v.pub.player[me];
        int64_t latest = -1;
        for (unsigned left = legal; left; left &= left - 1) {
            const int id = std::countr_zero(left);
            GameField after = own.field;
            juraic::place(after, placement(id), v.band[0]);
            Wave wave;
            if (!findWaveFor(after.f, wave, w.d.rules->clearCount, false)) continue;
            if (!spend()) return false;
            const Way road = wayOf(own.field, id, *w.setup);
            if (!road.check) continue;
            auto d = v.pub;
            feat::putPair(d, me, id, v.band[0], env::notBefore(road, own.spawnFrame, d.frame - 1));
            feat::runToSpawn(d, me);
            if (d.player[me].phase != ai::DuelPhase::Dead) return false;
            latest = std::max(latest, d.frame - 1);
        }
        return latest < 0 || tree::stacksOut(v, latest) > latest;
    }


    // 列の上に置いた2個が、色の駒の隣に来得るか。来なければ、2個の組は何色でも消えない（消えるのは4個から。置く前の盤に、消える物は無い）。
    static bool touches(const GameField& field, const int (&h)[W]) {
        uint16_t color[W];
        field.f.normal().columns(color);
        for (int x = 0; x < W; ++x) {
            const unsigned beside = (x ? color[x - 1] : 0u) | (x + 1 < W ? color[x + 1] : 0u);
            if ((beside & (3u << h[x])) || (h[x] && (color[x] >> (h[x] - 1) & 1))) return true;
        }
        return false;
    }

private:
    using Clock = std::chrono::steady_clock;
    struct State {
        PlayerCore core; // 盤と、点（incoming は使わない）
        int sure = 0;    // 少なくともこれだけは、自分の上に残っている
        int64_t due = 0; // このフレームからは、その全部が確定している（それより前は、1個も確定していない）
        int pair = 0;    // 手の中の組
        int64_t spent = 0, born = 0; // 始めから、遅くてもここまで（フレーム数。レートに使う）。この組が出る、一番早いフレーム
    };

    bool spend() {
        if (cut || ++steps > limit_ || (until_ != Clock::time_point::max() && !(steps & 31) && Clock::now() >= until_)) return cut = true, false;
        return true;
    }
    // 組が出た所の盤か：浮いた駒が無く、消える並びも無い。
    bool settled(const GameField& field) const {
        uint16_t column[W];
        field.f.occupied().columns(column);
        for (const unsigned c : column)
            if (c & (c + 1)) return false;
        Wave wave;
        return !findWaveFor(field.f, wave, rules_->clearCount, false);
    }
    // 相手が、こちらより先に窒息させられる事の無い盤か。
    static bool roomy(const GameField& field) {
        int h[W], pairs = 0;
        field.heights(h);
        for (const int step : {-1, 1})
            for (int x = DEATH_X + step; x >= 0 && x < W && h[x] <= 10; x += step) pairs += (12 - h[x]) / 2;
        return h[DEATH_X] <= LOW && pairs >= ROOM;
    }
    // 着いている分が全部確定するフレーム。偽：すぐには確定しない、着いている分が無い。
    static bool confirmed(ai::Duel d, int me, int64_t& due) {
        const Incoming& in = d.player[me].incoming;
        const int64_t most = d.frame + DUE_MOST;
        if (in.pending <= 0) return false;
        while (in.pending > 0) {
            if (d.state != RoundState::Playing || d.frame > most) return false;
            d.run(d.frame + 1);
        }
        return due = d.frame - 1 + LATE, d.state == RoundState::Playing;
    }
    // そのフレームまでの、一番低いレート。
    int rate(int64_t spent) const {
        int least = rules_->targetPoints;
        for (int k = 0; k < rules_->marginSteps; ++k)
            if (start_ + spent >= (int64_t(rules_->marginSeconds) + int64_t(k) * rules_->marginStepSeconds) * FPS) least = std::min(least, rules_->marginRates[size_t(k)]);
        return std::max(1, least);
    }
    // 出てから、着いて消えるかを見るまでの、一番短いフレーム数。
    int soonest(const GameField& field) const {
        int least = 0;
        for (unsigned left = legalPlacements(field); left; left &= left - 1)
            if (const Way way = wayOf(field, std::countr_zero(left), *w_->setup); way.check > 0 && (!least || way.check < least)) least = way.check;
        return std::max(LEAST_CHECK, least - EARLIER);
    }

    // 手の中の組を、どこへ・いつ置いても窒息するか。
    bool lost(const State& s, int depth) {
        if (s.sure < full_ || depth >= DEPTH || s.spent > int64_t(ROOM) * HOLDS * FPS) return false;
        int h[W];
        s.core.field.heights(h);
        const int64_t check = s.due ? s.born + soonest(s.core.field) : 0;
        const bool early = check < s.due; // 確定する前に着け得る（この組の後には降らない事がある）
        const bool last = !early && h[DEATH_X] + full_ / W > DEATH_Y; // 消えなければ、この組の後に必ず埋まる
        if (last && !touches(s.core.field, h)) return ++used.covered, true;
        if (s.pair < known_) return placed(s, depth, h, pairAt(*w_, s.pair), early, last, check);
        ++used.unseen;
        for (int a = 1; a <= MAX_COLORS; ++a)
            for (int b = 1; b <= MAX_COLORS; ++b)
                if (!placed(s, depth, h, Pair{Cell(a), Cell(b)}, early, last, check)) return false;
        return true;
    }
    bool placed(const State& s, int depth, const int (&h)[W], Pair pair, bool early, bool last, int64_t check) {
        if (pair.axis == EMPTY || pair.child == EMPTY) return false;
        for (int id = 0; id < PLACEMENTS; ++id) {
            const Placement at = placement(id);
            // （軸は13段目まで、子は14段目まで。14段目に残った駒の上には置けない）
            const bool fits = at.dir == UP ? h[at.x] < 12 || (h[at.x] == 12 && s.core.field.row14[size_t(at.x)] == EMPTY) : at.dir == DOWN ? h[at.x] < 12 : h[at.x] <= 12 && h[at.childX()] <= 12;
            if (!fits) continue;
            if (!spend()) return false;
            State n = s;
            juraic::place(n.core.field, at, pair);
            n.pair = s.pair + 1, n.spent = s.spent + (HOLD * FPS + EACH);
            int64_t over = check; // 連鎖が終わる、一番早いフレーム
            Wave wave;
            if (findWaveFor(n.core.field.f, wave, rules_->clearCount, false)) {
                ChainState chain;
                WaveReport w;
                Incoming none;
                int points = n.core.scoring.pool + SOFT;
                ++used.chains;
                while (chainWave<false>(n.core, none, *rules_, 1 << 30, chain, w)) points += w.points, n.spent += w.frames(*w_->d.timing), over += w.frames(*w_->d.timing);
                n.sure -= points / rate(n.spent);
                n.core.scoring.pool = chain.chains < rules_->chainRequirement ? s.core.scoring.pool + SOFT : rules_->targetPoints; // （連鎖しばりに届かない連鎖は、持ち越しの点を使わない）
                n.core.scoring.allClear |= n.core.field.f.empty();
            } else {
                if (last) continue;
                n.core.scoring.pool += SOFT;
            }
            if (n.core.field.dead()) continue;
            if (n.sure < full_) return false;
            if (early && over < s.due) { // 降らずに次の組
                State next = n;
                ++used.waited;
                next.born = over + w_->d.timing->nextFrames;
                if (!lost(next, depth + 1)) return false;
            }
            for (int x = 0; x < W; ++x) addGarbage(n.core.field, x, full_ / W);
            n.sure -= full_, n.due = 0;
            if (!n.core.field.dead() && !lost(n, depth + 1)) return false;
        }
        return true;
    }
    static constexpr int EACH = 240; // ちぎり・着地・おじゃまが降る間・次の組が出るまで（どれも一番長い時の和より多い）

    const World* w_ = nullptr;
    const Rules* rules_ = nullptr;
    int limit_ = 0, full_ = 0, known_ = 0;
    int64_t start_ = 0;
    Clock::time_point until_{};
};

// 盤 field に組 pairs[0 .. count-1] を順に置く時、最初の手のうち、何も消えず窒息せず、残りの組も同じように打ち続けられる物。
// open：最初の手に使ってよい置き方。any：1つ見つかればやめる。choke：最初の手は、窒息する物でもよい。clearCount：消える個数（Rules::clearCount）。
inline unsigned quietMoves(const GameField& field, const Pair* pairs, int count, unsigned open, bool any = false, bool choke = false, int clearCount = 4) {
    unsigned out = 0;
    for (unsigned left = open & legalPlacements(field); left; left &= left - 1) {
        const int id = std::countr_zero(left);
        GameField g = field;
        juraic::place(g, placement(id), pairs[0]);
        Wave wave;
        if ((g.dead() && !choke) || findWaveFor(g.f, wave, clearCount, false)) continue;
        if (count > 1 && !quietMoves(g, pairs + 1, count - 1, ~0u, true, false, clearCount)) continue;
        out |= 1u << id;
        if (any) break;
    }
    return out;
}
// open のうち、3列目を THIRD_LOW 段より高くしない手（無ければ、open のまま）。
constexpr int THIRD_LOW = 8;
inline unsigned plainMoves(const GameField& field, unsigned open) {
    int h[W];
    field.heights(h);
    unsigned out = 0;
    for (unsigned left = open; left; left &= left - 1) {
        const int id = std::countr_zero(left);
        const Placement at = placement(id);
        const int more = int(at.x == DEATH_X) + int(at.childX() == DEATH_X);
        if (!more || h[DEATH_X] + more <= THIRD_LOW) out |= 1u << id;
    }
    return out ? out : open;
}

} // namespace juraic::net::seat
