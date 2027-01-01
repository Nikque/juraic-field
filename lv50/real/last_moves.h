#pragma once
// 相手の窒息がもう決まっているかの判じと、その間に自席が打つ「何も消えない手」。席（real/net_seat.h）だけが使う。
//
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
    bool hand(const ai::Duel& d, int at, Pair pair, const Moves& m) {
        const ai::DuelPlayer& p = d.player[him_];
        std::array<int64_t, PLACEMENTS> first{};
        unsigned firing = 0, open = 0;
        for (unsigned left = m.legal; left; left &= left - 1) {
            const int id = std::countr_zero(left), twin = pair.axis == pair.child ? tree::twinOf(id) : id;
            if (twin < id && (m.legal >> twin & 1)) { // （ぞろ目：同じ盤になる向きは1つにまとめ、早い方の時刻を使う）
                first[size_t(twin)] = std::min(first[size_t(twin)], soonest(d, id, m));
                continue;
            }
            first[size_t(id)] = soonest(d, id, m), open |= 1u << id;
            GameField g = p.field;
            juraic::place(g, placement(id), pair);
            Wave wave;
            if (findWaveFor(g.f, wave, rules_->clearCount, false)) firing |= 1u << id;
        }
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
        const End a = play(most, THIRD_LAST);
        if (a.back) return false;
        if (a.dead) return true; // （残る個数がこれより多くても、3列目に降る段は減らない）
        const End b = play(least, THIRD_LAST);
        const int more = b.left - a.left;
        if (more < 0 || more > SPREAD) return false;
        for (int k = 0; k <= more; ++k) {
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

// 盤 field に組 pairs[0 .. count-1] を順に置く時、最初の手のうち、何も消えず窒息せず、残りの組も同じように打ち続けられる物。
// open：最初の手に使ってよい置き方。any：1つ見つかればやめる。
inline unsigned quietMoves(const GameField& field, const Pair* pairs, int count, unsigned open, bool any = false) {
    unsigned out = 0;
    for (unsigned left = open & legalPlacements(field); left; left &= left - 1) {
        const int id = std::countr_zero(left);
        GameField g = field;
        juraic::place(g, placement(id), pairs[0]);
        Wave wave;
        if (g.dead() || findWaveFor(g.f, wave, 4, false)) continue;
        if (count > 1 && !quietMoves(g, pairs + 1, count - 1, ~0u, true)) continue;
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
