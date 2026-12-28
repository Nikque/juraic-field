#pragma once
// 道筋（レール）：根の自分の盤から流すビーム。残した盤の全部に「ここから k 組目で撃てる最大の点」の曲線を付け、
// 静かな時（お互いに向かう物なし・相手が連鎖中でない）の自席の節で、候補の割合として方策に混ぜる。手は木の結果で決まる。
//
//   plan   見えている組の先は、色のかたよりの無い8列（reven=1、既定）か、木が使う未来（env::hiddenPair）で続ける。
//   advise 浅い版（rshal=1、既定）：見えている組だけで決まる節まで。全部の列の和で比べるので、1つの先に合わせた手は出ない。
//          rail=木の中の自席の節の割合、rroot=根の割合。相手の節・攻防の節には混ぜない（返しは net/beam.h の ans）。
//   返しの根（rans=）では、時刻・降るおじゃま・相殺を net/reply.h の Race で数え、攻めが降った先は作らない。点の代わりに、作る個数を持つ。
//
// 使う物は、根で見えている組・自分の盤・木の未来の種だけ。局の本当の先（World::seen の known より後、根の World::hidden）は読まない。
// 1つの Planner は1つの Search に付ける。
//
// 太らせる枝（rfat）：盤の評価（ai::buildValue）は連鎖の長さを伸ばす向きなので、骨組み（rbone 連鎖）が出来た盤では、いま1か所に
//   1〜3個足して撃てる点が高い盤を別枠で残す。後ろの段に色を足して大きな同時消しにする組み方が、幅から落ちなくなる。
//
// 点は「おじゃまの個数（その時刻のレート。ねらい raim で頭打ち）× γ^組」。bval=1 なら、個数を勝ちやすさ（tree::winChance）に直して足す。
//
// 試しの設定（既定は切。対局では使わない）：rwalk（深い歩き）・rjudge（根の判じ）・rshal=0（深い節へ、その未来の道筋を混ぜる）。
//   道筋を作った未来そのものを歩くので、先を知った分だけ組む側に甘い（1,200個以上に届く見込みで約2.3倍）。教師に使うなら、
//   歩く未来を別に引いて1手ごとに読み直す形が要る（まだ無い）。
#include "ai/agents.h"
#include "net/reply.h"
#include "net/search.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace juraic::net::rail {

struct Config {
    float mix = 0, walk = 0;  // rail=λ（方策に混ぜる割合）、rwalk=ρ（深い歩きにする試行の割合）
    float root = -1;          // rroot：根だけの割合（負：λ と同じ）
    float answer = 0;         // rans：返しの根での割合（既定は使わない。返しは net/beam.h の ans に任せる）
    bool shallow = true;      // rshal：混ぜるのは、見えている組だけで決まる節まで。全部の未来の和で選ぶ（偽：深い節にも、その未来の道筋を混ぜる）
    bool chance = false;      // bval：勝ちやすさ（tree::winChance）に換算した和で比べる（beam.h と同じ名前）
    int width = 100, depth = 24, quota = 3; // rw、rd、rq（初手ごとに必ず残す数）
    int fat = 0;              // rfat：幅のうち、「太らせる枝」の別枠の本数（0：無し）
    int bones = 7;            // rbone：別枠に入れる盤の、連鎖の骨組みの長さ（この連鎖数から）
    float wave = 0;           // rwave：骨組みより長い1連鎖ごとに引く個数（同じ量なら、相手に返す時間を与えない短い連鎖を上に）
    float tau = 0.05f;        // rtau：候補の割合 exp((点／一番の点 − 1)／tau)
    float decay = 0.97f;      // rgam：1組おそい事の値引き
    int aim = 1;              // raim：方策に混ぜる時のねらい（0：600、1：1,200、2：上限なし）
    int aims = 3;             // raims：歩きのねらいの数（1：raim だけ）
    int least = 6;            // ramin：返しにする個数
    int most = 8;             // rf：道筋を作る未来の数の上限（木の未来のうち先頭から）
    int after = 20;           // rafter：撃った後、相手に何手打たせてから値を取るか
    bool even = true;         // reven：見えない組を、木の未来でなく、Lv39Ex のビームの表（色のかたよりの無い8列。ai::Builder::mixPair）から取る。
                              //         浅い混ぜ方だけの時の既定。深い歩き・判じ・深い節へ混ぜる時は、木の未来を使う
    int judge = 0;            // rjudge：根で深い値を比べる道筋の手の数（0：しない）
    float margin = 0, drop = 0.1f; // rmar、rdrop（net/search_impl.h の Rail）
    int hold = 1;             // rhold：撃つ直前の、持ったままの値も候補にする
    int leak = 0;             // rleak（試験だけ）：1 なら未来の1つを本当の先にする
    // beam.h と同じ名前の設定（先に beam.h が読む）
    void share(const std::string& name, double x) {
        if (name == "bval") chance = x != 0;
    }
    bool on() const { return mix > 0 || walk > 0 || root > 0 || judge > 0; }
    bool set(const std::string& name, double x) {
        if (name == "rail") mix = float(x);
        else if (name == "rwalk") walk = float(x);
        else if (name == "rroot") root = float(x);
        else if (name == "rans") answer = float(x);
        else if (name == "rw") width = std::max(8, int(x));
        else if (name == "rd") depth = std::clamp(int(x), 2, 39);
        else if (name == "rq") quota = std::max(0, int(x));
        else if (name == "reven") even = x != 0;
        else if (name == "rfat") fat = std::max(0, int(x));
        else if (name == "rbone") bones = int(x);
        else if (name == "rwave") wave = float(x);
        else if (name == "rshal") shallow = x != 0;
        else if (name == "rtau") tau = float(x);
        else if (name == "rgam") decay = float(x);
        else if (name == "raim") aim = std::clamp(int(x), 0, 2);
        else if (name == "raims") aims = std::clamp(int(x), 1, 3);
        else if (name == "ramin") least = int(x);
        else if (name == "rafter") after = std::max(0, int(x));
        else if (name == "rjudge") judge = int(x);
        else if (name == "rmar") margin = float(x);
        else if (name == "rdrop") drop = float(x);
        else if (name == "rhold") hold = int(x);
        else if (name == "rf") most = std::max(1, int(x));
        else if (name == "rleak") leak = int(x);
        else return false;
        return true;
    }
};

// 数え物（全部の Planner の合計）
struct Counts {
    std::atomic<int64_t> plans{0}, answers{0}, reused{0}, planMicros{0}, planMax{0}, nodes{0};
    std::atomic<int64_t> asked{0}, found{0};                               // 方策を混ぜようとした節、うち道筋にあった節
    std::atomic<int64_t> walks{0}, plies{0}, evals{0}, kept{0}, micros{0}; // 歩き、その手数（両席）、評価した数、覚えで済んだ数、時間
    std::atomic<int64_t> end[4]{}, sum[4]{};                               // 終わり方（撃った・攻められた／道が無い・終局・長さ）と、値の和（100万分の1）
    std::atomic<int64_t> aim[3]{}, replies{0};
    std::atomic<int64_t> judged{0}, moved{0}, judgedTree{0}, judgedDeep{0}; // 判じた根、道筋へ移った数、木の値・深い値の和
    std::atomic<int64_t> shots[6]{}, worth[6]{}; // 撃った本線の個数（〜299・599・899・1,199・1,799・それ以上）ごとの数と、値の和
};
inline Counts counts;

class Planner : public tree::Rail {
    static constexpr int DEEP = 40, PAIR_FRAMES = 45, MAIN = 100;
    struct Node {
        GameField g;
        int value = 0, lost = 0, order = 0, fat = 0; // fat：骨組みのある盤の、いま1か所に足して撃てる点
        int8_t first = -1;
        reply::Race::Line line; // 返しの時だけ
    };
    struct Link { // 置き方ごと：次の層の番号（−1：無い）と、その手で起きる連鎖の点（返しの時は、そこまでに作る個数。per_ は1）
        std::array<int16_t, PLACEMENTS> child;
        std::array<int8_t, PLACEMENTS> put; // ぞろ目でも、時刻を数えた向きで返す
        std::array<int, PLACEMENTS> points;
    };
    struct Curve { // [k]：ここから k 組を置いた次の組で撃てる最大の点と、いま置く手
        std::array<int, DEEP> points{};
        std::array<int8_t, DEEP> id{};
    };
    struct Layer {
        std::vector<Node> node;
        std::vector<Link> link;
        std::vector<Curve> curve;
        std::vector<std::pair<uint64_t, int>> index; // 盤の鍵の順
    };
    struct Future {
        std::vector<Layer> layer;
        Pair pairs[DEEP + BAND]{};
        reply::Race race; // 返しの時だけ
        uint32_t dies = 0;
    };

public:
    explicit Planner(const Config& c) : c_(c), params_(ai::agentParams("lv39ex", ai::Params{})) {
        mix = c.mix, walk = c.walk, judge = c.judge, margin = c.margin, drop = c.drop;
        slots_ = 1024;
        while (slots_ < size_t(c.width + c.quota * PLACEMENTS) * PLACEMENTS * 2) slots_ *= 2;
        seen_.assign(slots_, {0, 0, 0});
    }

    void clear() override { have_ = false, value_.clear(), policy_.clear(); }

    // base：自席の組が出た所。v：その席から見える物。hidden：木の未来の種。
    void plan(const World& base, const View& v, const uint64_t* hidden, int futures) override {
        futures = std::min(futures, c_.most);
        env::KeyMixer m;
        const ai::DuelPlayer& own = v.pub.player[v.seat];
        const reply::Outlook o = reply::outlookOf(v);
        const bool quiet = !o.chain && !o.coming && !o.sent, answer = o.chain && !o.falls && o.coming >= c_.least && !o.sent;
        if (!quiet && !(answer && c_.answer > 0)) { // 使わない場面（読まない）
            have_ = false, share_ = 0, ++epoch;
            return;
        }
        const double need = answer ? (o.coming + 1) * 1.3 : 0;
        need_ = o.coming + 1;
        env::addField(m, own.field);
        m.add(own.nextPair, base.known), m.add(int(answer), futures);
        if (answer) {
            const Key state = viewKey(v);
            m.add(state.a), m.add(state.b);
            for (const auto* order : {&v.order, &v.opOrder}) {
                uint64_t columns = 0;
                if (*order) {
                    columns = 1;
                    for (uint8_t x : **order) columns = columns << 3 | x;
                }
                m.add(columns);
            }
        }
        m.add(uint64_t(v.S)), m.add(uint64_t(need));
        const bool even = c_.even && c_.shallow && c_.walk <= 0 && c_.judge <= 0 && v.pub.rules->colorsInPlay() == 4;
        for (int k = 0; k < futures && !even; ++k) m.add(hidden[k]);
        for (int i = own.nextPair - 1; i < base.known; ++i) { const Pair p = pairAt(base, i); m.add(p.axis, p.child); }
        const Key key = m.done();
        if (have_ && key == key_) { ++counts.reused; return; }
        have_ = true, key_ = key, ++epoch;
        const auto t0 = std::chrono::steady_clock::now();
        rules_ = v.pub.rules, timing_ = v.pub.timing, setup_ = v.setup;
        first_ = own.nextPair - 1, answer_ = answer, coming_ = own.incoming.total(), S_ = v.S;
        depth_ = std::min(c_.depth, DEEP - 1);
        future_.resize(size_t(futures)), this->futures = futures;
        for (int k = 0; k < futures && answer; ++k) future_[size_t(k)].race.start(v, o.struck(), k);
        // （攻めが確定した後も、前から確定していた分だけが降る手が続く事がある）
        if (answer) depth_ = std::min(depth_, future_[0].race.land() / SHORT_WAY + 2 + own.incoming.confirmed / std::max(1, rules_->maxGarbagePerDrop));
        share_ = answer ? c_.answer : c_.root >= 0 ? c_.root : c_.mix;
        for (int l = 0; l <= depth_; ++l) per_[l] = answer ? 1.0 : 1.0 / rules_->rateAt(v.S + int64_t(l) * PAIR_FRAMES), fade_[l] = std::pow(double(c_.decay), l);
        goal_[0] = 600, goal_[1] = 1200, goal_[2] = 1e9;
        if (answer) goal_[0] = goal_[1] = goal_[2] = need;
        aims.assign(1, c_.aim);
        for (int k = 2; k >= 0 && !answer; --k)
            if (k != c_.aim && int(aims.size()) < c_.aims) aims.push_back(k);
        for (int k = 0; k < 3; ++k) tried_[k] = 0, won_[k] = 0;

        // （見えない列のおじゃまが降る時は、始めから未来ごとに違う盤になる）
        int shared = answer && !future_[0].race.fixed() ? 0 : std::min(base.known - first_, depth_);
        if (answer) {
            std::vector<uint32_t> dies(size_t(futures), 0);
            reply::losing(v, pairAt(base, first_), futures, dies.data());
            for (int k = 0; k < futures; ++k) {
                future_[size_t(k)].dies = dies[size_t(k)];
                if (dies[size_t(k)] != dies[0]) shared = 0;
            }
        }
        shared_ = std::max(shared, 1);
        for (int k = 0; k < futures; ++k) {
            Future& u = future_[size_t(k)];
            for (int i = 0; i < DEEP + BAND; ++i) {
                const int n = first_ + i;
                u.pairs[i] = n < base.known ? pairAt(base, n) : even ? ai::Builder::mixPair(*rules_, k, n - base.known) : env::hiddenPair(*rules_, hidden[k], n);
                if (c_.leak && k == 0 && base.seen) u.pairs[i] = base.seen[n];
            }
            u.layer.resize(size_t(depth_ + 1));
        }
        int h[W];
        own.field.heights(h);
        third_ = (params_.x3ThirdStrict ? h[DEATH_X] > params_.x3ThirdMax : h[DEATH_X] >= params_.x3ThirdMax) ? 12 : params_.x3ThirdMax; // （ai/pace.h の thirdLimit）
        Future& lead = future_[0];
        Node root{own.field};
        if (answer) root.line = lead.race.root(v);
        lead.layer[0].node.assign(1, root);
        for (int l = 0; l < shared; ++l) grow(lead, l);
        for (int k = 1; k < futures; ++k) {
            if (shared) future_[size_t(k)].race = lead.race;
            for (int l = 0; l <= shared; ++l) {
                Layer &to = future_[size_t(k)].layer[size_t(l)], &from = lead.layer[size_t(l)];
                to.node = from.node;
                if (l < shared) to.link = from.link;
            }
        }
        for (Future& u : future_) {
            for (int l = shared; l < depth_; ++l) grow(u, l);
            finish(u);
        }
        ++(answer ? counts.answers : counts.plans);
        const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
        counts.planMicros += us;
        for (int64_t top = counts.planMax.load(); us > top && !counts.planMax.compare_exchange_weak(top, us);) {}
    }
    float rootShare() const override { return share_; }

    // 節で見えている組と合う未来だけで、次の手の割合を作る。偽：どの未来の道筋にも無い盤。
    bool advise(const View& v, uint32_t open, float (&g)[PLACEMENTS]) override {
        ++counts.asked;
        const ai::DuelPlayer& own = v.pub.player[v.seat];
        const int l = own.nextPair - 1 - first_;
        if (!have_ || l < 0 || l >= depth_ || !open) return false;
        const ai::DuelPlayer& op = v.pub.player[1 - v.seat];
        if (!answer_ && (own.incoming.total() || op.incoming.total() || (op.phase == ai::DuelPhase::Check && op.chain.chains > 0))) return false;
        const uint64_t key = keyOf(own);
        const bool twins = v.band[0].axis == v.band[0].child;
        if (c_.shallow || l == 0) return l < shared_ && total(l, own.field, key, twins, open, g);
        double sum[PLACEMENTS]{};
        int used = 0;
        for (const Future& u : future_) {
            bool same = true;
            for (int i = 0; i < v.bandCount && same; ++i) same = u.pairs[l + i].axis == v.band[i].axis && u.pairs[l + i].child == v.band[i].child;
            if (!same) continue;
            const int at = find(u.layer[size_t(l)], own.field, key);
            if (at < 0) continue;
            double w[PLACEMENTS], top = 0, total = 0;
            for (int id = 0; id < PLACEMENTS; ++id) {
                const int k = twins && id >= PLACEMENTS / 2 ? id - PLACEMENTS / 2 : id;
                w[id] = open >> id & 1 ? worth(u, l, at, k, c_.aim) : 0;
                top = std::max(top, w[id]);
            }
            if (top <= 0) continue;
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (w[id] <= 0) continue;
                w[id] = std::exp((w[id] / top - 1) / c_.tau);
                if (twins && (open >> (id < PLACEMENTS / 2 ? id + PLACEMENTS / 2 : id - PLACEMENTS / 2) & 1)) w[id] /= 2;
                total += w[id];
            }
            for (int id = 0; id < PLACEMENTS; ++id) sum[id] += w[id] / total;
            ++used;
        }
        if (!used) return false;
        for (int id = 0; id < PLACEMENTS; ++id) g[id] = float(sum[id] / used);
        return ++counts.found, true;
    }

    // 見えている組だけで決まる節：全部の未来の和（Lv39Ex のビームが列の和で比べるのと同じ）で、手の割合を作る。
    bool total(int l, const GameField& field, uint64_t key, bool twins, uint32_t open, float (&g)[PLACEMENTS]) {
        double w[PLACEMENTS]{}, top = 0, all = 0;
        for (const Future& u : future_) {
            const int at = find(u.layer[size_t(l)], field, key);
            if (at < 0) return false; // （この層までは、どの未来も同じ盤を持つ）
            for (int id = 0; id < PLACEMENTS; ++id)
                if ((open >> id & 1) && !(answer_ && !l && (u.dies >> id & 1)))
                    w[id] += c_.chance ? chanceOf(u, l, at, twins && id >= PLACEMENTS / 2 ? id - PLACEMENTS / 2 : id) : worth(u, l, at, twins && id >= PLACEMENTS / 2 ? id - PLACEMENTS / 2 : id, c_.aim);
        }
        for (const double x : w) top = std::max(top, x);
        if (top <= 0) return false;
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (w[id] <= 0) continue;
            w[id] = std::exp((w[id] / top - 1) / c_.tau);
            if (twins && (open >> (id < PLACEMENTS / 2 ? id + PLACEMENTS / 2 : id - PLACEMENTS / 2) & 1)) w[id] /= 2;
            all += w[id];
        }
        for (int id = 0; id < PLACEMENTS; ++id) g[id] = float(w[id] / all);
        int best = int(std::max_element(g, g + PLACEMENTS) - g);
        if (twins && best >= PLACEMENTS / 2) best -= PLACEMENTS / 2;
        double s = 0;
        for (const Future& u : future_) s += chanceOf(u, l, find(u.layer[size_t(l)], field, key), best);
        promise = float(s / double(future_.size()));
        return ++counts.found, true;
    }

    int next(const World& w, int seat, int future, int aim, bool& fire) override {
        fire = false;
        const ai::DuelPlayer &own = w.d.player[seat], &op = w.d.player[1 - seat];
        const int l = own.nextPair - 1 - first_;
        if (!have_ || l < 0 || l >= depth_ || future >= int(future_.size())) return -1;
        if (!answer_ && (own.incoming.total() > coming_ || (op.phase == ai::DuelPhase::Check && op.chain.chains > 0))) return -1;
        const Future& u = future_[size_t(future)];
        const Layer& layer = u.layer[size_t(l)];
        const int at = find(layer, own.field, keyOf(own));
        if (at < 0) return -1;
        const Curve& c = layer.curve[size_t(at)];
        int best = -1;
        double high = 0;
        for (int k = 0; l + k < depth_; ++k)
            if (const double x = score(l + k, c.points[size_t(k)], aim); x > high) high = x, best = k;
        if (best < 0) return -1;
        const int id = way(own.field, u, l, c.id[size_t(best)]);
        if (id < 0) return -1;
        fire = best == 0;
        if (fire) shot_ = int(c.points[0] * per_[l]);
        return id;
    }
    // 根の手 id が、もう本線を撃つ手か（その先は、道筋でなく木が読む）。
    bool ends(int future, int id) const override {
        if (future >= int(future_.size())) return false;
        const Link& k = future_[size_t(future)].layer[0].link[0];
        const int pair = id >= PLACEMENTS / 2 && future_[0].pairs[0].axis == future_[0].pairs[0].child ? id - PLACEMENTS / 2 : id;
        return k.points[size_t(pair)] * per_[0] >= MAIN;
    }

    void judged(double tree, double deep, bool moved) override {
        ++counts.judged, counts.moved += moved, counts.judgedTree += int64_t(tree * 1e6), counts.judgedDeep += int64_t(deep * 1e6);
    }
    // 攻められた時の返し：道筋の途中の盤から、おじゃまが確定するまでに、向かって来る量を消しきれる連鎖があれば、その手。
    int reply(const World& w, const View& v, int seat, int future, bool& fire) {
        fire = false;
        const ai::DuelPlayer& own = w.d.player[seat];
        const int l = own.nextPair - 1 - first_;
        if (l < 0 || l >= depth_ || future >= int(future_.size())) return -1;
        const Future& u = future_[size_t(future)];
        const int at = find(u.layer[size_t(l)], own.field, ai::fieldKey(own.field));
        if (at < 0) return -1;
        const reply::Outlook o = reply::outlookOf(v);
        const int total = o.coming;
        reply::Race race;
        race.start(v, o.struck(), future);
        const Curve& c = u.layer[size_t(l)].curve[size_t(at)];
        int best = -1;
        double high = 0;
        for (int k = 0; l + k < depth_; ++k) {
            if (!c.points[size_t(k)]) continue;
            const int made = shoots(race, race.root(v), u, l, at, k);
            if (made < total) continue;
            if (const double x = std::min<double>(made, 1.5 * total) * fade_[k]; x > high) high = x, best = k;
        }
        if (best < 0) return -1;
        const int id = way(own.field, u, l, c.id[size_t(best)]);
        fire = id >= 0 && best == 0;
        if (fire) shot_ = int(c.points[0] * per_[l]);
        return id;
    }
    // 手 id に道が無ければ、ぞろ目の写し。どちらも無ければ −1。
    int way(const GameField& field, const Future& u, int l, int id) const {
        if (wayOf(field, id, *setup_).check > 0) return id;
        if (answer_) return -1;
        id = u.pairs[l].axis == u.pairs[l].child ? tree::twinOf(id) : -1;
        return id >= 0 && wayOf(field, id, *setup_).check > 0 ? id : -1;
    }

    int pickAim(uint64_t) override {
        if (answer_ || c_.aims < 2) return c_.aim;
        int best = 0, all = 0;
        double high = -1;
        for (int k = 0; k < c_.aims; ++k) all += tried_[k];
        for (int k = 0; k < c_.aims; ++k) {
            const double x = tried_[k] ? won_[k] / tried_[k] + 0.5 * std::sqrt(std::log(double(all + 1)) / tried_[k]) : 10.0 - k;
            if (x > high) high = x, best = k;
        }
        return best;
    }

    void run(std::vector<tree::Walk>& walks, int seat, Evaluator& evaluator, Decision& count) override {
        const auto t0 = std::chrono::steady_clock::now();
        const int other = 1 - seat;
        struct Ask {
            int walk, seat;
            int kind; // 0 終わりの値、1 相手の手、2 攻められた所の値、3 撃つ直前の値
            Key key;
        };
        std::vector<Ask> asks;
        std::vector<View> views;
        std::vector<Feat> feats;
        std::vector<Eval> evals;
        for (tree::Walk& x : walks) ++counts.aim[x.aim], ++tried_[x.aim];
        const auto close = [&](tree::Walk& x, int end, double v) {
            v = std::max(v, x.floor);
            x.done = true, x.value = v, x.end = end;
            ++counts.walks, ++counts.end[end], counts.sum[end] += int64_t(v * 1e6);
            if (!end) {
                const int bin = x.shot < 300 ? 0 : x.shot < 600 ? 1 : x.shot < 900 ? 2 : x.shot < 1200 ? 3 : x.shot < 1800 ? 4 : 5;
                ++counts.shots[bin], counts.worth[bin] += int64_t(v * 1e6);
            }
            won_[x.aim] += v;
        };
        // その席の値で終わる。覚えに有れば すぐ、無ければ評価を頼む。
        const auto finish = [&](tree::Walk& x, int who, int end) {
            const View v = view(x.w, who);
            const Key key = viewKey(v);
            x.end = end;
            if (const auto it = value_.find(key); it != value_.end()) return ++counts.kept, close(x, end, who == seat ? it->second : 1.0 - it->second);
            asks.push_back({int(&x - walks.data()), who, 0, key}), views.push_back(v);
        };
        const auto step = [&](tree::Walk& x) {
            for (;;) {
                if (!x.bits) {
                    x.bits = advance(x.w);
                    if (!x.bits) {
                        const RoundState r = x.w.d.state;
                        return close(x, 2, r == RoundState::Draw ? 0.5 : (r == RoundState::Won0) == (seat == 0) ? 1.0 : 0.0);
                    }
                    tree::showDrawn(x.w);
                }
                const ai::DuelPlayer &own = x.w.d.player[seat], &op = x.w.d.player[other];
                int id[2] = {-1, -1};
                bool fire = false;
                if (x.bits >> seat & 1) {
                    if (x.fired) return finish(x, seat, 0);
                    if (x.plies >= 2 * DEEP) return finish(x, seat, 3);
                    id[seat] = x.replying ? -1 : next(x.w, seat, x.future, x.aim, fire);
                    if (id[seat] < 0) {
                        // 道筋から外れたか、攻められた：返せる連鎖があれば、その場の値を控えてから返す。
                        const View v = view(x.w, seat);
                        if (id[seat] = answer_ ? -1 : reply(x.w, v, seat, x.future, fire); id[seat] < 0) return finish(x, seat, 1);
                        if (!x.replying) {
                            const Key key = viewKey(v);
                            if (const auto it = value_.find(key); it != value_.end()) x.floor = std::max<double>(x.floor, it->second), x.replying = true, ++counts.replies;
                            else return asks.push_back({int(&x - walks.data()), seat, 2, key}), views.push_back(v);
                        }
                    } else if (fire && !x.held && c_.hold) {
                        // 撃つ直前：撃たずに持ったままの値も控える（道筋の長さが足りない時に、小さいまま撃つ道の値にしないため）。
                        const View v = view(x.w, seat);
                        const Key key = viewKey(v);
                        if (const auto it = value_.find(key); it != value_.end()) x.floor = std::max<double>(x.floor, it->second), x.held = true;
                        else return asks.push_back({int(&x - walks.data()), seat, 3, key}), views.push_back(v);
                    }
                }
                if (x.bits >> other & 1) {
                    const bool loud = own.incoming.total() || op.incoming.total() || (own.phase == ai::DuelPhase::Check && x.loud && !env::unseen(x.w, seat));
                    if (loud && x.fired && x.replies++ >= c_.after) return finish(x, other, 0);
                    if (x.given >= 0) {
                        id[other] = x.given, x.given = -1;
                    } else {
                        Key key;
                        const View v = view(x.w, other);
                        if (loud) key = viewKey(v);
                        else {
                            // 静かな時の相手の手は、相手の盤・組・未来だけで覚える（こちらの盤の細かい違いでは変えない）。
                            env::KeyMixer m;
                            env::addField(m, op.field), m.add(op.nextPair, x.future * 4 + int(op.scoring.allClear) * 2 + int(own.scoring.allClear));
                            key = m.done();
                        }
                        const auto it = policy_.find(key);
                        if (it == policy_.end()) {
                            asks.push_back({int(&x - walks.data()), other, 1, key}), views.push_back(v);
                            return;
                        }
                        ++counts.kept, id[other] = it->second;
                    }
                }
                for (int s = 0; s < 2; ++s)
                    if (id[s] >= 0) {
                        if (s == seat) x.loud = clears(own.field, id[s], handOf(x.w, s)), x.fired = fire, x.shot = fire ? shot_ : 0;
                        put(x.w, s, id[s]), ++x.plies, ++counts.plies;
                    }
                x.bits = 0;
            }
        };
        std::vector<int> active;
        for (size_t i = 0; i < walks.size(); ++i) active.push_back(int(i));
        while (!active.empty()) {
            asks.clear(), views.clear();
            for (const int i : active) step(walks[size_t(i)]);
            if (!asks.empty()) {
                feats.resize(asks.size()), evals.resize(asks.size());
                for (size_t i = 0; i < asks.size(); ++i) makeFeat(views[i], feats[i]);
                evaluator.eval(feats.data(), int(feats.size()), evals.data());
                count.evals += int64_t(feats.size()), ++count.batches, counts.evals += int64_t(feats.size());
                for (size_t i = 0; i < asks.size(); ++i) {
                    const Ask& a = asks[i];
                    tree::Walk& x = walks[size_t(a.walk)];
                    if (a.kind != 1) {
                        if (value_.size() >= 1u << 16) value_.clear();
                        value_[a.key] = evals[i].value;
                        if (a.kind == 2) { x.floor = std::max<double>(x.floor, evals[i].value), x.replying = true, ++counts.replies; continue; }
                        if (a.kind == 3) { x.floor = std::max<double>(x.floor, evals[i].value), x.held = true; continue; }
                        close(x, x.end, a.seat == seat ? evals[i].value : 1.0 - evals[i].value);
                        continue;
                    }
                    tree::Node n;
                    tree::expand(n, feats[i], evals[i], tree::sureLosses(views[i], feats[i]));
                    const uint32_t mask = n.open ? n.open : n.legal;
                    int best = -1;
                    for (int id = 0; id < PLACEMENTS; ++id)
                        if ((mask >> id & 1) && (best < 0 || n.prior[id] > n.prior[best])) best = id;
                    if (best < 0) { close(x, 2, a.seat == seat ? 0.0 : 1.0); continue; } // 置ける手が無い
                    if (policy_.size() >= 1u << 16) policy_.clear();
                    policy_[a.key] = int8_t(best);
                    x.given = best;
                }
            }
            std::erase_if(active, [&](int i) { return walks[size_t(i)].done; });
        }
        counts.micros += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    }

    // ---- 試験と道具が読む物 ----
    // 未来 k の根の曲線（あと n+1 組目で撃てる最大の点）
    const std::array<int, DEEP>& rootCurve(int k) const { return future_[size_t(k)].layer[0].curve[0].points; }
    int depth() const { return depth_; }
    bool answering() const { return answer_; }
    int64_t made() const { return made_; }

private:
    static constexpr int SHORT_WAY = 28; // 1組の時間は、ふつうこれより長い
    // 層を引く鍵。返しの時は、同じ盤でも、組の出るフレームと端数の点が違えば別の節にする。
    uint64_t keyOf(const GameField& g, int frames, int pool) const {
        uint64_t s = uint64_t(uint32_t(frames)) << 32 | uint32_t(pool);
        return uint64_t(ai::fieldKey(g)) ^ (answer_ ? splitmix64(s) : 0);
    }
    uint64_t keyOf(const ai::DuelPlayer& own) const { return keyOf(own.field, int(own.spawnFrame - S_), own.scoring.pool); }
    // 層 l の節 at から、曲線のとおりに k 組置いて、その次の組で撃つ：攻めが降るまでに作れる個数（−1：間に合わない・盤が変わる）。
    int shoots(reply::Race& race, reply::Race::Line line, const Future& u, int l, int at, int k) const {
        for (;; --k, ++l) {
            const Layer& layer = u.layer[size_t(l)];
            const GameField& before = layer.node[size_t(at)].g;
            const Pair pair = u.pairs[l];
            const int id = way(before, u, l, layer.curve[size_t(at)].id[size_t(k)]);
            if (id < 0) return -1;
            GameField after = before, board;
            juraic::place(after, placement(id), pair);
            ai::Trial chain;
            ai::resolveBuildChild(after.f, *rules_, *timing_, chain, true);
            const Way road = wayOf(before, id, *setup_);
            reply::Race::Step s = race.step(line, before, pair, id, road, after, chain, board, k ? reply::NEVER : 0);
            if (!k) return s.made + line.taken;
            if (s.deep && s.end == reply::Race::End::Next) s = race.follow(line, before, pair, id, road, s.made - line.made, board);
            if (s.end != reply::Race::End::Next || s.fell) return -1;
            const int child = layer.link[size_t(at)].child[size_t(id >= PLACEMENTS / 2 && pair.axis == pair.child ? id - PLACEMENTS / 2 : id)];
            if (child < 0) return -1;
            line = s.to, at = child;
        }
    }
    double score(int l, int points, int aim) const { return std::min(points * per_[l], goal_[aim]) * fade_[l]; }
    // 層 l の節 at で、手 id から先の一番の点。
    double worth(const Future& u, int l, int at, int id, int aim) const {
        const Link& k = u.layer[size_t(l)].link[size_t(at)];
        double x = score(l, k.points[size_t(id)], aim);
        if (const int c = k.child[size_t(id)]; c >= 0 && l + 1 < depth_) {
            const Curve& after = u.layer[size_t(l + 1)].curve[size_t(c)];
            for (int n = 0; l + 1 + n < depth_; ++n) x = std::max(x, score(l + 1 + n, after.points[size_t(n)], aim));
        }
        return x;
    }
    // 同じ物を、勝ちやすさで。
    double chanceOf(const Future& u, int l, int at, int id) const {
        const Link& k = u.layer[size_t(l)].link[size_t(at)];
        double x = tree::winChance(k.points[size_t(id)] * per_[l]) * fade_[l];
        if (const int c = k.child[size_t(id)]; c >= 0 && l + 1 < depth_) {
            const Curve& after = u.layer[size_t(l + 1)].curve[size_t(c)];
            for (int n = 0; l + 1 + n < depth_; ++n)
                if (after.points[size_t(n)]) x = std::max(x, tree::winChance(after.points[size_t(n)] * per_[l + 1 + n]) * fade_[l + 1 + n]);
        }
        return x;
    }
    // 鍵が同じでも違う盤の事があるので、盤そのものも見比べる（insert も同じ）。
    static int find(const Layer& layer, const GameField& field, uint64_t key) {
        for (auto it = std::lower_bound(layer.index.begin(), layer.index.end(), std::pair<uint64_t, int>{key, -1}); it != layer.index.end() && it->first == key; ++it)
            if (layer.node[size_t(it->second)].g == field) return it->second;
        return -1;
    }
    bool clears(const GameField& field, int id, Pair pair) const {
        GameField g = field;
        juraic::place(g, placement(id), pair);
        return ai::anyClear(g.f, *rules_);
    }

    // 層 l の盤から、層 l+1 を作る。
    void grow(Future& u, int l) {
        Layer &layer = u.layer[size_t(l)], &below = u.layer[size_t(l + 1)];
        const Pair pair = u.pairs[l];
        const bool last = l + 1 >= depth_;
        WaysHere ways(*setup_);
        next_.clear();
        ++stamp_;
        layer.link.resize(layer.node.size());
        for (size_t i = 0; i < layer.node.size(); ++i) {
            const Node& n = layer.node[i];
            Link& link = layer.link[i];
            link.child.fill(-1), link.points.fill(0);
            int h[W];
            n.g.heights(h);
            if (answer_) ways.look(n.g);
            const unsigned every = legalPlacements(n.g, h);
            unsigned legal = ai::differentFields(every, pair);
            for (int id = 0; legal; ++id, legal >>= 1) {
                if (!(legal & 1)) continue;
                ++made_;
                Node c;
                c.g = n.g;
                const Placement target = placement(id);
                const PlaceResult placed = placeAtHeights(c.g, target, pair, h[target.x], h[target.childX()]);
                ai::Trial chain;
                ai::resolveBuildChild(c.g.f, *rules_, *timing_, chain, answer_);
                if (c.g.dead()) continue;
                if (third_ < 12 && detail::countBits(c.g.f.occupied().column(DEATH_X)) > third_) continue;
                link.put[size_t(id)] = int8_t(id);
                if (answer_) {
                    // ぞろ目は、早い方（同じなら、下入力の点の多い方）の向きで置く
                    Way way = ways.of(id, placed);
                    int put = id;
                    if (const int twin = id + PLACEMENTS / 2; pair.axis == pair.child && (every >> twin & 1)) {
                        const Placement t = placement(twin);
                        GameField same = n.g;
                        const Way other = ways.of(twin, placeAtHeights(same, t, pair, h[t.x], h[t.childX()]));
                        if (other.check > 0 && (way.check <= 0 || other.check < way.check || (other.check == way.check && other.soft > way.soft))) way = other, put = twin;
                    }
                    if (way.check <= 0 || (!l && (u.dies >> put & 1))) continue;
                    link.put[size_t(id)] = int8_t(put);
                    GameField board;
                    reply::Race::Step s = u.race.step(n.line, n.g, pair, put, way, c.g, chain, board, last || chain.points >= params_.beamEndPoints ? 0 : need_);
                    if (chain.chains) link.points[size_t(id)] = reply::Race::told(s.made, n.line.taken, need_);
                    if (s.deep && s.end == reply::Race::End::Next) s = u.race.follow(n.line, n.g, pair, put, way, s.made - n.line.made, board);
                    if (s.end != reply::Race::End::Next) continue;
                    if (s.fell) c.g = board;
                    c.line = s.to;
                } else if (chain.chains >= rules_->chainRequirement)
                    link.points[size_t(id)] = std::max(1, chain.points - int(c_.wave * float(std::max(0, chain.chains - c_.bones)) / per_[l]));
                if (last || chain.points >= params_.beamEndPoints) continue; // （大きい連鎖は、そこで終わり）
                c.first = l ? n.first : int8_t(id);
                c.lost = n.lost + params_.evWaste * chain.chains;
                if (placed.split) c.lost += params_.evTearFrame * timing_->splitFrames(placed.split, placed.lockY);
                c.order = int(next_.size());
                const int at = insert(keyOf(c.g, c.line.frames, c.line.pool), c);
                link.child[size_t(id)] = int16_t(at < 0 ? c.order : at);
                if (at < 0) next_.push_back(c);
            }
        }
        below.node.clear();
        if (last) return;
        value(next_);
        // 値の順に幅の分、その後は初手ごとに quota 本まで。
        rank_.resize(next_.size());
        for (size_t i = 0; i < next_.size(); ++i) rank_[i] = int(i);
        std::sort(rank_.begin(), rank_.end(), [&](int a, int b) { return next_[size_t(a)].value != next_[size_t(b)].value ? next_[size_t(a)].value > next_[size_t(b)].value : a < b; });
        place_.assign(next_.size(), -1);
        int per[PLACEMENTS]{};
        for (const int i : rank_) {
            const Node& n = next_[size_t(i)];
            if (n.value == INT32_MIN) break;
            if (int(below.node.size()) >= c_.width - c_.fat && per[n.first] >= c_.quota) continue;
            ++per[n.first];
            place_[size_t(i)] = int16_t(below.node.size());
            below.node.push_back(n);
        }
        if (c_.fat) { // 太らせる枝
            std::sort(rank_.begin(), rank_.end(), [&](int a, int b) { return next_[size_t(a)].fat != next_[size_t(b)].fat ? next_[size_t(a)].fat > next_[size_t(b)].fat : a < b; });
            int left = c_.fat;
            for (const int i : rank_) {
                if (!left || !next_[size_t(i)].fat) break;
                if (place_[size_t(i)] >= 0) continue;
                place_[size_t(i)] = int16_t(below.node.size()), --left;
                below.node.push_back(next_[size_t(i)]);
            }
        }
        for (Link& k : layer.link)
            for (int16_t& c : k.child)
                if (c >= 0) c = place_[size_t(c)];
    }
    void value(std::vector<Node>& nodes) {
        static thread_local ai::BuildTrials scratch;
        const bool prune = rules_->clearCount == 4 && params_.keyRuns > 0 && params_.evKeyed && ai::safeFloorWeights(params_) && int(nodes.size()) > c_.width;
        const auto worse = std::greater<int>{};
        top_.clear();
        for (auto& t : firstTop_) t.clear();
        for (Node& n : nodes) {
            std::vector<int>& mine = firstTop_[size_t(n.first)];
            const bool wideFull = int(top_.size()) >= c_.width, mineFull = int(mine.size()) >= c_.quota;
            if (prune && wideFull && mineFull) {
                ai::BuildFloor floor{c_.quota ? std::min(top_.front(), mine.front()) : top_.front(), n.lost};
                const int v = ai::buildValue(scratch, n.g, *rules_, *timing_, params_, nullptr, nullptr, true, nullptr, &floor);
                n.value = floor.rejected ? INT32_MIN : v - n.lost;
            } else
                n.value = ai::buildValue(scratch, n.g, *rules_, *timing_, params_, nullptr, nullptr, true) - n.lost;
            if (c_.fat)
                for (int k = 0; k < scratch.trials.count; ++k)
                    if (const ai::Trial& t = scratch.trials.item[k]; t.chains >= c_.bones)
                        n.fat = std::max(n.fat, int(float(t.points) * (1 - 0.05f * float(t.added))) - int(c_.wave * float(t.chains - c_.bones) * 70));
            const auto keep = [&](std::vector<int>& heap, int most) {
                if (!most) return;
                if (int(heap.size()) < most) heap.push_back(n.value), std::push_heap(heap.begin(), heap.end(), worse);
                else if (n.value > heap.front()) std::pop_heap(heap.begin(), heap.end(), worse), heap.back() = n.value, std::push_heap(heap.begin(), heap.end(), worse);
            };
            keep(top_, c_.width), keep(mine, c_.quota);
        }
    }
    // 後ろの層から、曲線と盤の索引を作る。
    void finish(Future& u) {
        for (int l = depth_ - 1; l >= 0; --l) {
            Layer& layer = u.layer[size_t(l)];
            const Layer& below = u.layer[size_t(l + 1)];
            layer.curve.assign(layer.node.size(), Curve{});
            layer.index.clear();
            for (size_t i = 0; i < layer.node.size(); ++i) {
                Curve& c = layer.curve[i];
                const Link& k = layer.link[i];
                for (int id = 0; id < PLACEMENTS; ++id) {
                    if (k.points[size_t(id)] > c.points[0]) c.points[0] = k.points[size_t(id)], c.id[0] = k.put[size_t(id)];
                    if (k.child[size_t(id)] < 0 || l + 1 >= depth_) continue;
                    const Curve& after = below.curve[size_t(k.child[size_t(id)])];
                    for (int n = 0; l + 1 + n < depth_; ++n)
                        if (after.points[size_t(n)] > c.points[size_t(n + 1)]) c.points[size_t(n + 1)] = after.points[size_t(n)], c.id[size_t(n + 1)] = k.put[size_t(id)];
                }
                layer.index.emplace_back(keyOf(layer.node[i].g, layer.node[i].line.frames, layer.node[i].line.pool), int(i));
            }
            std::sort(layer.index.begin(), layer.index.end());
            counts.nodes += int64_t(layer.node.size());
        }
    }
    struct Slot {
        uint64_t key;
        uint32_t stamp;
        int at;
    };
    int insert(uint64_t key, const Node& c) {
        const size_t mask = slots_ - 1;
        for (size_t i = size_t(key >> 20) & mask;; i = (i + 1) & mask) {
            Slot& s = seen_[i];
            if (s.stamp != stamp_) return s = {key, stamp_, c.order}, -1;
            if (s.key == key && next_[size_t(s.at)].g == c.g) return s.at;
        }
    }
    struct KeyHash {
        size_t operator()(const Key& k) const { return size_t(k.a ^ k.b * 0x9E3779B97F4A7C15ull); }
    };

    Config c_;
    ai::Params params_;
    const Rules* rules_ = nullptr;
    const Timing* timing_ = nullptr;
    const Setup* setup_ = nullptr;
    Key key_;
    bool have_ = false, answer_ = false;
    int shot_ = 0; // 直前の next が撃つ本線の個数
    int first_ = 0, shared_ = 0, depth_ = 0, third_ = 12, coming_ = 0;
    int64_t S_ = 0; // 根のフレーム
    int need_ = 0;  // 返し：これだけ作れば、上回って返せる
    float share_ = 0;
    double per_[DEEP]{}, fade_[DEEP]{}, goal_[3]{}, won_[3]{};
    int tried_[3]{};
    std::vector<Future> future_;
    int64_t made_ = 0;
    // ビームの作業場
    std::vector<Node> next_;
    std::vector<Slot> seen_;
    size_t slots_ = 0;
    uint32_t stamp_ = 0;
    std::vector<int> rank_, top_;
    std::vector<int16_t> place_;
    std::array<std::vector<int>, PLACEMENTS> firstTop_;
    // 歩きの覚え（局の間）
    std::unordered_map<Key, float, KeyHash> value_;
    std::unordered_map<Key, int8_t, KeyHash> policy_;
};

// 設定が使う物なら、木の設定に作り手を付ける（設定を読み終えた所で呼ぶ）。
inline void attach(tree::Extra& extra, const Config& c) {
    if (c.on()) extra.makeRail = [c] { return std::make_shared<Planner>(c); };
}
// 数え物を JSON の1項目に書く。
inline std::string json() {
    const Counts& c = counts;
    const auto per = [](int64_t a, int64_t b) { return double(a) / double(std::max<int64_t>(1, b)); };
    const int64_t plans = c.plans + c.answers, walks = c.walks;
    char b[2048];
    std::snprintf(b, sizeof b,
                  "{\"plans\": %lld, \"answers\": %lld, \"reused\": %lld, \"plan_ms\": %.1f, \"plan_max_ms\": %.1f, \"nodes\": %.0f, \"mixed_nodes\": %lld, \"found\": %.3f,\n"
                  "    \"walks\": %lld, \"walk_ms\": %.3f, \"walk_plies\": %.1f, \"walk_evals\": %.2f, \"walk_kept\": %.2f, \"fired\": %.3f, \"off\": %.3f, \"over\": %.3f, \"long\": %.3f,\n"
                  "    \"value_fired\": %.3f, \"value_off\": %.3f, \"value_over\": %.3f, \"aims\": [%.3f, %.3f, %.3f]}",
                  (long long)c.plans, (long long)c.answers, (long long)c.reused, per(c.planMicros, plans) / 1000, double(c.planMax) / 1000, per(c.nodes, plans), (long long)c.asked, per(c.found, c.asked),
                  (long long)walks, per(c.micros, walks) / 1000, per(c.plies, walks), per(c.evals, walks), per(c.kept, walks), per(c.end[0], walks), per(c.end[1], walks), per(c.end[2], walks), per(c.end[3], walks),
                  per(c.sum[0], c.end[0]) / 1e6, per(c.sum[1], c.end[1]) / 1e6, per(c.sum[2], c.end[2]) / 1e6, per(c.aim[0], walks), per(c.aim[1], walks), per(c.aim[2], walks));
    std::string s = b;
    s.pop_back();
    std::snprintf(b, sizeof b, ",\n    \"replies\": %.3f, \"judged\": %lld, \"moved\": %.3f, \"judged_tree\": %.3f, \"judged_deep\": %.3f", per(c.replies, walks), (long long)c.judged,
                  per(c.moved, c.judged), per(c.judgedTree, c.judged) / 1e6, per(c.judgedDeep, c.judged) / 1e6);
    s += b;
    s += ",\n    \"shots\": [";
    for (int k = 0; k < 6; ++k) std::snprintf(b, sizeof b, "%s[%lld, %.3f]", k ? ", " : "", (long long)c.shots[k], per(c.worth[k], c.shots[k]) / 1e6), s += b;
    return s + "]}";
}

} // namespace juraic::net::rail
