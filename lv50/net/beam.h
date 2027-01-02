#pragma once
// Lv39Ex のビーム（ai/build.h。Lv39Ex と同じ設定＝幅250・深さ16・仮のツモ8列）の答えを、木の根の候補として渡す。
//
// ビームは手を決めない。根の方策に割合 share で混ぜるだけで、手は木の訪問で決まる（net/search_impl.h の tree::Guide）。
//   静か（beam=）：お互いに向かう物が無く、相手が連鎖中でない時。深さ16までに撃てる最大の点（8列の合計）の大きい手。
//     時刻は、いまの組だけを道の表で数え、2組目からは、まっすぐの道の時間（game/timing.h の表）で数える。
//   返し（ans=） ：相手が連鎖中で amin 個以上（既定6）が向かい、こちらはまだ撃っていない時。その攻めが降るまでに撃てる個数の大きい手。
//     相殺しきる個数の CAP 倍で頭打ちにして8列で足す（1列だけの大当たりより、多くの列で間に合う手を上に）。
//     幅・深さ・列は同じで、時刻・降るおじゃま・相殺を対局の決まりどおりに数える（net/reply.h・net/reply_beam.h）。
//     aexact=N：N 個以上の本線が来る時は、手ごとの「上回って返せる列の割合」を over() で木へ渡す（木は fover の重みで根の値に足す）。
//     afull=M なら、M 個未満の時は割合を半分に数える。N 個未満と、静かな時は渡さない。
// どちらも、その時に見える物（View）だけを使う。1つの Guide は1つの Search に付ける。
//
// 時間（1スレッド）：静かな時は1回 約0.3秒。返しは、多くは数ミリ秒、平均 0.01〜0.05秒、長い局面（要る個数がとても大きい時）で 0.5秒ほど。根の1回だけで、読みに効く物（keyOf）が同じなら使い回す。
//   bwait=1（既定）：読み終わるまで待つ（時計の止まっている対局器用。答えは何回流しても同じ）。
//   bwait=0        ：裏のスレッドで読み、終わるまでは混ぜない。木は束の切れ目ごとに fresher() を見て、答えが出来ていれば聞き直す（実時間用）。
//     3組が見える前（出現の10F前より前）の根では始めない。bknown=2 なら見える2組だけで読むので、前の組の手を決めた直後
//     （early。つなぎが、次の組の出る姿の見込みを渡す）から始められる。bthreads=本数で、1回の読みを分ける。
//     頼みは2つまで待つ：木の根が待つ読みと、先読み。根の方を先に読む。根の答えは、先読みを続けていても、出来た所で混ざる。
//     bpart=N（既定1）：返しの読みが終わる前に、見本（仮のツモの列）を N 個読んだ所から、そこまでの見本だけの答えを混ぜ、見本が増えるたびに替える。
//       全部読み終われば、bpart=0（全部読み終えてから混ぜる）と同じ答えになる。
//     bstop=1（既定）：返しを読んでいる途中で別の頼みが来たら、いまの読みをやめて、そちらを読む（根が待つ読みは、先読みの頼みではやめない）。
//     裏の読みで例外が出た時（メモリーが足りないなど）は、その局面では混ぜずに進む（late も偽）。failed に数えるので、つなぎが見て合図にする。
//   bmore=1        ：返しで、窓の先の組が分かっている時（bsee）、答えを渡した後も、別のスレッドで同じ局面を読み続ける（further を始めた時だけ）。
//     先に、攻めが降るまで（分かっている組の限り）深く。次に、幅を2倍ずつ広げて。読み残しが無くなるか、次の頼みが来るか、木が休むまで。
//     前の組の続きの読みで残った盤は、幅の外でも残す（reply::Kept）ので、打った手の先を、前に読んだ所から広げる。
//     手ごとに、見つかった一番多い個数を残し、増えた時だけ渡す（木は fresher() を見て聞き直す）。初めの読みは待たせない。
#include "ai/agents.h"
#include "net/reply_beam.h"
#include "net/search.h"
#include "net/thread.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>

namespace juraic::net::beam {

struct Mix {
    float quiet = 0, answer = 0; // 混ぜる割合（0：使わない）
    float tau = 0.05f;           // 候補の割合：exp((その手の点／一番の点 − 1)／tau)
    bool chance = false;         // bval：静かな時、点の和でなく、勝ちやすさ（tree::winChance）に換算した和で比べる
    float partial = 1;           // aval：返しで、向かって来る量を消しきれない連鎖の点に掛ける割合（1：点のまま数える）
    int least = 6;               // 返し：向かって来る合計が何個以上の時に使うか
    bool wait = true;            // 読み終わるまで待つ
    int threads = 1;             // ビームのスレッドの数（答えは何本でも同じ）
    int known = BAND;            // ビームに見せる組の数の上限（今の組も数える）
    bool ahead = false;          // bsee：窓の先の組が分かっている時（View::aheadCount）、ビームにも全部見せる
    int exact = 0;               // aexact：これだけ以上の個数が向かう時、上回って返せる見込み（over）を木へ渡す（0：切）
    bool more = false;           // bmore：返しの答えを渡した後も、次の頼みが来るまで、深く・広く読み続ける
    bool stop = true;            // bstop：裏の返しの読みを、別の頼みが来たら途中でやめる
    int part = 1;                // bpart：裏の返しの読みの、途中までの答えを、見本をこの数だけ読んだ所から混ぜる（0：全部読み終えてから）
    bool deal = false;      // Sample the remaining pieces without replacement.
    bool third = false;     // Use the third pair as soon as a sample is ready.
    bool together = false;  // Use one visible line across all samples.
    int full = 0;                // afull：aexact の時、来る個数がこれより少なければ、over() の見込みを半分に数える（少ない量は、返し切れなくても負けとは限らない。0：いつもそのまま）
    bool on() const { return quiet > 0 || answer > 0; }
    // 設定の「名前=値」。自分の名前なら入れて真。
    bool set(const std::string& name, double x) {
        if (name == "beam") quiet = float(x);
        else if (name == "ans") answer = float(x);
        else if (name == "tau") tau = float(x);
        else if (name == "bsee") ahead = x != 0;
        else if (name == "bmore") more = x != 0;
        else if (name == "bstop") stop = x != 0;
        else if (name == "bpart") part = int(x);
        else if (name == "bdeal") deal = x != 0;
        else if (name == "bthird") third = x != 0;
        else if (name == "btogether") together = x != 0;
        else if (name == "bval") chance = x != 0;
        else if (name == "aval") partial = float(x);
        else if (name == "amin") least = int(x);
        else if (name == "aexact") exact = int(x);
        else if (name == "afull") full = int(x);
        else if (name == "bwait") wait = x != 0;
        else if (name == "bthreads") threads = std::max(1, int(x));
        else if (name == "bknown") known = std::clamp(int(x), 1, BAND);
        else return false;
        return true;
    }
};

// 数え物（全部の Guide の合計）
struct Counts {
    std::atomic<int64_t> quiet{0}, answer{0}, reused{0}, micros{0}, maxMicros{0};
    std::atomic<int64_t> arrived{0}, dropped{0}; // bwait=0：裏の読みのうち混ぜた物、始める前に新しい頼みに替わった物
    std::atomic<int64_t> early{0}, earlyHit{0}, earlyMiss{0}; // 先読み（early）を頼んだ数、うち次の自分の根で読む局面が同じだった数・違ったか要らなかった数
    std::atomic<int64_t> earlyDropped{0}; // 先読みのうち、次の自分の根で使う前に、別の先読みに替わった数（捨てた先読み）
    std::atomic<int64_t> parts{0};   // bpart：途中までの見本の答えを混ぜた数
    std::atomic<int64_t> twos{0};
    std::atomic<int64_t> stopped{0}; // 途中でやめた裏の読みの数（bstop と、終わる時）
    std::atomic<int64_t> failed{0}; // 裏の読みが例外で終わった数
    std::atomic<int64_t> further{0}, furtherMicros{0}, better{0}, reached{0}, cut{0}; // bmore：続きの読みをした根の数と時間、差し替えた数、読み残しが無くなった根の数、例外でやめた数
};
inline Counts counts;

class Guide : public tree::Guide {
    static constexpr double CAP = 1.3;   // 相殺しきる個数の何倍で頭打ちにするか
    static constexpr int WIDEST = 16000;   // 続きの読みの幅の上限（メモリーの限り）
    static constexpr int THIRD = 3;
    static constexpr int FIRE_AHEAD = 480; // 静かな時の点を個数に直すレート：平均して約11組先に撃つと見る
public:
    // どちらの場面か。share 0：使わない。
    struct Look {
        float share = 0;
        bool quiet = true;
        bool struck = false; // 返し：根で確定している分のほかに、向かって来る物が無い（最初の手の終わりに降る。net/reply.h の Outlook）
        int need = 0;        // 返し：これだけ作れば、上回って返せる
        bool exact = false;  // 返し：over を木へ渡す
        int shown = 0;
    };
    explicit Guide(const Mix& m) : mix_(m), params_(ai::agentParams("lv39ex", ai::Params{})) {
        params_.beamLastValues = 0;
        if (!mix_.wait && mix_.part > 0) {
            reply_.firstSample = mix_.part;
            reply_.some = [this](const ai::BuildResult& r) { share(r); };
        }
    }

    Guide(const Guide&) = delete;
    Guide& operator=(const Guide&) = delete;
    ~Guide() override {
        if (thread_.joinable()) {
            {
                std::lock_guard<std::mutex> g(lock_);
                quit_ = true, ++call_;
            }
            wake_.notify_all();
            thread_.join();
        }
        if (further_.joinable()) { // （頼む側のスレッドが終わってから）
            closing_ = true, ++turn_, ++bell_;
            bell_.notify_all();
            further_.join();
        }
        delete next_.exchange(nullptr);
    }
    Counts mine; // この Guide の分（どのスレッドから読んでもよい）
    bool late() const override { return late_; }
    bool fresher() const override { return made_.load(std::memory_order_acquire) != taken_; }
    void generation(uint32_t epoch) override {
        settle();
        epoch_ = epoch, ++turn_;
        have_ = haveTwo_ = early_ = false;
    }
    void leave() override { settle(); }
    void rest() override {
        resume_ = true;
        asked_.store(false), ++turn_, ++bell_, bell_.notify_one();
        values_->release(); // （盤の値の控えも、休む間は持たない）
    }
    // 続きの読みのスレッドを始める（bwait=0・bmore=1 の時だけ。優先度と置き場は、呼んだ側が付ける）。
    // lower：そのスレッドの優先度を下げる（真）・戻す（偽）。下げるのは計算の間だけで、受け渡しとメモリーの確保・返しは戻してする（net/thread.h の
    // Lowered）。始める前に入れる。空：いつも同じ優先度。
    std::function<void(bool)> lower;
    std::function<void()> begins; // 試験用：裏のスレッドが、読みを始める時に呼ぶ
    bool goesOn() const { return mix_.more && !mix_.wait && mix_.answer > 0; }
    Thread& further() {
        if (!further_.joinable()) further_ = Thread([this] { goOn(); });
        return further_;
    }
    bool enough(const View& v) const { return beyond(v) || pairs(v) >= mix_.known; }
    bool busy() const override { return running_.load(std::memory_order_acquire); }
    float promise() const override { return promise_; }
    const float* over() const override { return over_; }
    // PairLog also records transitions during the extra reading in flight.
    enum : int { Unused, Reading, Mixed, Partly = 4, Older = 6 };
    int state() const { return state_.load(std::memory_order_relaxed); }

    // 静かな時は、手ごとの本線の点（Lv39Ex のビーム）。返しの時は、手ごとの、攻めが降るまでに作れる個数（net/reply_beam.h の search）。
    ai::BuildResult read(const View& v, const Look& look) { return read(v, look, params_, reply_); }
    ai::BuildResult read(const View& v, const Look& look, ai::Params q, reply::Beam& reply) {
        const ai::DuelPlayer& own = v.pub.player[v.seat];
        const int known = std::min(look.shown, q.depth());
        int h[W];
        own.field.heights(h);
        q.beamThirdMax = (q.x3ThirdStrict ? h[DEATH_X] > q.x3ThirdMax : h[DEATH_X] >= q.x3ThirdMax) ? 12 : q.x3ThirdMax; // （ai/pace.h の thirdLimit）
        q.reachClearHeld = q.reach && q.reachClear > 0 && own.scoring.allClear;
        if (!look.quiet) {
            reply.deal = mix_.deal && !beyond(v);
            reply.together = mix_.together && !beyond(v);
            return reply.search(v, look.need, look.struck, seen(v), known, q, mix_.threads, plenty(look)); // （mix は、CAP 倍から先を同じに数える）
        }
        // いまの組の時刻は道の表から（ai/setup_speed.h の reachFirstFrames と同じ数え方）。
        std::array<int, PLACEMENTS> first{};
        for (int id = 0; id < PLACEMENTS; ++id)
            if (const Way way = wayOf(own.field, id, *v.setup); way.check > 0) first[size_t(id)] = way.check + v.setup->timing.nextFrames;
        builder_.reachFirst = first.data();
        ai::BuildResult r = builder_.search(own.field, seen(v), known, v.setup->rules, v.setup->timing, q, 1, mix_.threads);
        builder_.reachFirst = nullptr;
        return r;
    }

    // ぞろ目で、同じ盤になる2つの向きのうち、確かめが遅い方（ビット）。ビームは同じ盤を速い方の時刻で一度だけ読むので、遅い方にはその見込みを渡さない
    //（盤が同じなら速い方が必ず得。読み直しは1回分の時間を丸ごと使うのでしない）。
    static uint32_t slowerTwins(const View& v) {
        uint32_t out = 0;
        if (v.band[0].axis != v.band[0].child) return out;
        const GameField& field = v.pub.player[v.seat].field;
        for (int id = 0; id < PLACEMENTS / 2; ++id) {
            const int twin = tree::twinOf(id), a = wayOf(field, id, *v.setup).check, b = wayOf(field, twin, *v.setup).check;
            if (a > 0 && b > 0 && a != b) out |= 1u << (a > b ? id : twin);
        }
        return out;
    }

    float mix(const View& v, uint32_t open, float (&g)[PLACEMENTS]) override {
        late_ = false, promise_ = 0, asked_.store(true, std::memory_order_relaxed), taken_ = made_.load(std::memory_order_acquire);
        std::fill(std::begin(over_), std::end(over_), 0.0f);
        const Look look = lookAt(v);
        const bool use = look.share > 0 && (!look.quiet || quietOk);
        const Key key = use ? keyOf(v, look) : Key{};
        if (early_) early_ = false, tick(use && key == earlyKey_ ? &Counts::earlyHit : &Counts::earlyMiss);
        if (!use) return ++turn_, settle(), state_.store(Unused, std::memory_order_relaxed), 0.0f;
        Look all = look;
        if (mix_.third && !look.quiet && !beyond(v)) all.shown = std::max(look.shown, std::min(v.bandCount, THIRD));
        const bool third = all.shown > look.shown;
        const Got got = third ? ask(keyOf(v, all), v, all, &key) : ask(key, v, look);
        const bool mine = got == Got::Ready || got == Got::Part;
        const bool fallback = third && !mine && haveTwo_;
        const int state = got == Got::Ready ? Mixed : mine ? Partly : fallback ? Older : Reading;
        state_.store(state, std::memory_order_relaxed);
        late_ = waits_;
        if (!mine && !fallback) return 0;
        if (fallback) tick(&Counts::twos);
        const bool quiet = look.quiet;
        const ai::BuildResult& r = fallback ? two_ : last_;
        const double cap = CAP * look.need, rate = v.pub.rules->rateAt(v.S + FIRE_AHEAD);
        const bool twins = v.band[0].axis == v.band[0].child;
        const uint32_t slower = twins && !quiet ? slowerTwins(v) : 0;
        const auto beaten = [&](int id) { return (slower >> id & 1) && (open >> tree::twinOf(id) & 1); }; // 同じ盤の速い向きが候補にある
        // （ぞろ目：静かなビームは番号 0〜10 だけを読むので、木が残した方へ渡す。返しは、向きごとに読んである。
        //   両方残っていれば、同じ速さなら半分ずつ、返しで速さが違えば速い方だけ）
        const auto worth = [&](int id) -> double {
            const int k = twins && quiet && id >= PLACEMENTS / 2 ? id - PLACEMENTS / 2 : id;
            if (!(open >> id & 1) || !(r.alive >> k & 1)) return -1;
            if (quiet && mix_.chance) {
                double s = 0;
                for (int q = 0; q < r.told; ++q) s += tree::winChance(std::max(0, r.each[q][k]) / rate);
                return s;
            }
            if (quiet) return double(r.sum[k]);
            if (beaten(id)) return -1;
            double s = 0;
            for (int q = 0; q < r.told; ++q) {
                const int made = std::max(0, r.each[q][id]);
                s += made < look.need ? made * double(mix_.partial) : std::min(cap, double(made));
            }
            return s;
        };
        double top = 0, total = 0, w[PLACEMENTS]{};
        for (int id = 0; id < PLACEMENTS; ++id) {
            w[id] = worth(id);
            top = std::max(top, w[id]);
        }
        if (top <= 0) return 0;
        for (int id = 0; id < PLACEMENTS; ++id) {
            const double x = w[id];
            if (x < 0) {
                w[id] = 0;
                continue;
            }
            w[id] = std::exp((x / top - 1) / mix_.tau);
            if (twins && (open >> tree::twinOf(id) & 1) && (quiet || !beaten(tree::twinOf(id)))) w[id] /= 2;
            total += w[id];
        }
        for (int id = 0; id < PLACEMENTS; ++id) g[id] = float(w[id] / total);
        if (look.exact && r.told > 0) {
            int tops[PLACEMENTS]{}, moves = 0, all = 0; // 手ごとの、上回って返せる見本の数
            const auto stands = [&](int id) { return (open & r.alive) >> id & 1 && !beaten(id); };
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (!stands(id)) continue;
                for (int q = 0; q < r.told; ++q) tops[id] += r.each[q][id] >= look.need;
                ++moves, all += tops[id];
            }
            // 途中までの答えは、どの手にも、手の平均の見本が1つ余分にあると見る（見本1つや2つでは、割合が 0 か 1 に振れ過ぎる）
            const bool partial = fallback ? two_.told < params_.queues() : part_;
            const float more = partial ? 1.0f : 0.0f;
            const float mean = float(all) / float(std::max(1, moves) * r.told);
            for (int id = 0; id < PLACEMENTS; ++id)
                if (stands(id)) over_[id] = (float(tops[id]) + more * mean) / (float(r.told) + more) * (look.need <= mix_.full ? 0.5f : 1.0f);
        }
        if (quiet) {
            int best = int(std::max_element(g, g + PLACEMENTS) - g);
            if (twins && best >= PLACEMENTS / 2) best -= PLACEMENTS / 2;
            double s = 0;
            for (int q = 0; q < r.told; ++q) s += tree::winChance(std::max(0, r.each[q][best]) / rate);
            promise_ = float(s / std::max(1, r.told));
        }
        return look.share;
    }

    // 前の組を置いた直後に、次の根の読みを始める（bwait=0 の時だけ）。見込みが外れたら、出現の時に読み直す。
    void early(const View& v) override {
        if (mix_.wait) return;
        const Look look = lookAt(v);
        if (!(look.share > 0) || (look.quiet && !quietOk)) return void(++turn_);
        asked_.store(true, std::memory_order_relaxed);
        const Key key = keyOf(v, look);
        if (!(early_ && key == earlyKey_)) { // （同じ見込みを続けて渡された時は、1回と数える）
            tick(&Counts::early);
            if (early_) tick(&Counts::earlyDropped);
        }
        early_ = true, earlyKey_ = key;
        if (have_ && !part_ && key == key_) return;
        std::lock_guard<std::mutex> g(lock_);
        if (!completed(key)) order(key, v, look, false); // （出来ている物は、使う時に mix が受け取る）
    }

private:
    static int plenty(const Look& look) { return int(std::ceil(CAP * look.need)); }
    Look lookAt(const View& v) const {
        const reply::Outlook o = reply::outlookOf(v);
        Look k;
        k.shown = pairs(v);
        k.quiet = !o.chain && !o.coming && !o.sent;
        if (k.quiet) return k.share = mix_.quiet, k;
        if (!o.chain || o.falls) return k;
        // 本線：相手の上に残っている小さい予告は、相手の連鎖が相殺するので、全部終わった後の個数で見る。
        k.struck = o.struck();
        k.exact = mix_.exact > 0 && o.left >= mix_.exact && !o.onHim && o.confirmed * 2 <= o.left;
        if (!k.exact && (o.coming < mix_.least || o.sent > 0)) return k;
        k.need = (k.exact ? o.left : o.coming) + 1;
        return k.share = mix_.answer, k;
    }
    bool beyond(const View& v) const { return mix_.ahead && v.aheadCount > 0; }
    int pairs(const View& v) const { return beyond(v) ? v.aheadCount : std::min(v.bandCount, mix_.known); }
    const Pair* seen(const View& v) const { return beyond(v) ? v.ahead : v.band; }
    // 読みに要る物だけの要約。静かな時は、自分の盤・見える組・全消しの権利。返しの時は、そのほかに、両席の帳簿と相手の連鎖・端数の点・
    // レート・降る列の順（根のフレームからの差で入れるので、同じ局面なら同じ鍵）。
    Key keyOf(const View& v, const Look& look) const {
        env::KeyMixer m;
        if (epoch_) m.add(epoch_);
        const ai::DuelPlayer& own = v.pub.player[v.seat];
        env::addField(m, own.field);
        const int n = goesOn() && !look.quiet ? look.shown : std::min(look.shown, params_.depth());
        m.add(int(look.quiet) << 1 | int(look.struck), n * 2 + int(own.scoring.allClear));
        m.add(uint64_t(look.need));
        uint64_t colours = 0; // （見えない組は、使う色から引く。4色目が分かるまでは、見込みの色）
        for (const Cell c : v.pub.rules->palette) colours = colours << 3 | uint64_t(c);
        m.add(colours);
        const Pair* p = seen(v);
        uint64_t word = 0;
        for (int k = 0; k < n; ++k) {
            word = word << 6 | uint64_t(p[k].axis) << 3 | p[k].child;
            if (k % 10 == 9) m.add(word), word = 0; // （64ビットに入るのは10組まで）
        }
        m.add(word);
        if (!look.quiet && mix_.deal && !beyond(v) && n < params_.depth()) {
            // The same visible pairs may occur at different offsets in a repeated cycle.
            m.add(v.past, own.nextPair);
            for (int i = 0; i < v.past; i += 8) {
                uint64_t before = 0;
                for (int j = i; j < std::min(i + 8, v.past); ++j) before = before << 8 | v.dealt[size_t(j)];
                m.add(before);
            }
        }
        if (!look.quiet) {
            const Key state = env::replyStateKey(v);
            m.add(state.a), m.add(state.b);
            if (const auto& c = v.pub.columns[size_t(v.seat)];
                c && own.incoming.confirmed > v.pub.rules->maxGarbagePerDrop) m.add(c->key());
            uint64_t columns = 1;
            if (v.order && (own.incoming.confirmed > 0 || reply::mayDie(v)))
                for (const uint8_t x : *v.order) columns = columns << 3 | x;
            m.add(columns), columns = 1;
            if (v.opOrder)
                for (const uint8_t x : *v.opOrder) columns = columns << 3 | x;
            m.add(columns);
        }
        return m.done();
    }
    void timed(const View& v, const Look& look, ai::BuildResult& out) {
        const auto t0 = std::chrono::steady_clock::now();
        out = read(v, look);
        ++(look.quiet ? counts.quiet : counts.answer);
        const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
        counts.micros += us;
        for (int64_t m = counts.maxMicros.load(); us > m && !counts.maxMicros.compare_exchange_weak(m, us);) {}
    }
    void tick(std::atomic<int64_t> Counts::*what) { ++(counts.*what), ++(mine.*what); }
    // Ready：last_ がこの局面の答えになった。Reading：裏で読んでいる。Broken：この局面の読みは例外で終わった（もう頼まない）。
    // Part：last_ は、途中までの見本の答え（裏で読んでいるか、例外で終わった）。
    enum class Got { Ready, Reading, Broken, Part };
    const ai::BuildResult* completed(const Key& key) const {
        if (ready_ && key == readyKey_) return &result_;
        return saved_ && key == savedKey_ ? &savedResult_ : nullptr;
    }
    // Keep an active two-pair reading until a three-pair answer is available.
    Got ask(const Key& key, const View& v, const Look& look, const Key* two = nullptr) {
        const bool resume = std::exchange(resume_, false);
        if (have_ && !part_ && key == key_) {
            settle();
            improve();
            if (resume) resumeFurther(v, look);
            return ++counts.reused, Got::Ready;
        }
        if (mix_.wait) {
            have_ = false; // （読みの途中で例外が出た時に、前の答えをこの局面の物にしない）
            timed(v, look, last_);
            return key_ = key, have_ = true, part_ = false, Got::Ready;
        }
        if (two) {
            if (!haveTwo_ || !(twoKey_ == *two)) haveTwo_ = false, twoKey_ = *two;
            if (have_ && key_ == *two && !(haveTwo_ && two_.told >= last_.told)) two_ = last_, haveTwo_ = true;
        }
        std::lock_guard<std::mutex> g(lock_);
        const bool repeat = waits_ && key == waitKey_;
        if (const auto* answer = completed(key)) {
            last_ = *answer;
            key_ = key, have_ = true, part_ = false, got_ = 0;
            waits_ = saved_ = false;
            improve();
            if (resume) resumeFurther(v, look);
            tick(&Counts::arrived);
            return Got::Ready;
        }
        waits_ = false, waitsTwo_ = two != nullptr;
        if (two) {
            waitTwo_ = *two;
            if (const auto* answer = completed(*two)) two_ = *answer, haveTwo_ = true;
            else if (some_ && someKey_ == *two && !(haveTwo_ && two_.told >= someResult_.told))
                two_ = someResult_, haveTwo_ = true;
        }
        saved_ = false;
        if (!(broken_ && key == brokenKey_)) {
            waitKey_ = key;
            const bool pending = (busy_ && !left_ && busyKey_ == key) || (want_[0] && want_[0]->key == key);
            if (!repeat || !pending) order(key, v, look, true);
            waits_ = true;
        }
        const bool had = have_ && key == key_; // （途中までの答えを、もう持っている）
        if (some_ && key == someKey_ && !(had && last_.told >= someResult_.told)) return last_ = someResult_, key_ = key, have_ = part_ = true, tick(&Counts::parts), Got::Part;
        return had ? Got::Part : waits_ ? Got::Reading : Got::Broken;
    }
    // 裏のスレッド：読んでいる物の、そこまでの見本の答えを、木が受け取れる所に置く。
    void share(const ai::BuildResult& r) {
        if (r.told < mix_.part) return;
        std::lock_guard<std::mutex> g(lock_);
        if (left_ || (some_ && busyKey_ == someKey_ && someResult_.told >= r.told)) return; // （やめて読み直した時は、前の方が進んでいる事がある）
        if (waits_ && some_ && someKey_ == waitKey_ && !(busyKey_ == waitKey_)) return;
        someResult_ = r, someKey_ = busyKey_, some_ = true;
        if (wanted()) made_.fetch_add(1, std::memory_order_release);
    }
    // Called with lock_ held.
    bool wanted() const { return waits_ && (waitKey_ == busyKey_ || (waitsTwo_ && waitTwo_ == busyKey_)); }
    // 木の根は、もう答えを待っていない。
    void settle() {
        if (!waits_) return; // （書くのは、木の持ち主だけ）
        std::lock_guard<std::mutex> g(lock_);
        waits_ = saved_ = false;
    }
    // 裏のスレッドに頼む（lock_ を持って呼ぶ）。root：木の根が待つ読み（偽：先読み）。始めていない前の頼みと替わる。ただし先読みは、根の頼みを残して、
    // その後に読む。読んでいる物・待っている物と同じなら、読み直さない。
    void order(const Key& key, const View& v, const Look& look, bool root) {
        if (broken_ && key == brokenKey_) return;
        const bool reading = busy_ && !left_ && key == busyKey_, first = !root && !reading && want_[0] && key == want_[0]->key;
        std::unique_ptr<Job> job;
        if (!reading && !first) {
            for (std::unique_ptr<Job>& w : want_)
                if (w && key == w->key) job = std::move(w);
            if (!job) job = std::make_unique<Job>(Job{key, v, *v.setup, look}), job->epoch = epoch_;
            if (!thread_.joinable()) thread_ = Thread([this] { work(); });
        }
        // Keep a queued root only while the tree waits for it or the preview needs it.
        for (int k = root || (!waits_ && !first) ? 0 : 1; k < 2; ++k)
            if (want_[k]) want_[k].reset(), tick(&Counts::dropped);
        const uint32_t turn = ++turn_; // （前の続きの読みは、もう要らない）
        if (reading) return void(busyTurn_ = turn);
        if (first) return void(want_[0]->turn = turn);
        job->turn = turn, want_[root ? 0 : 1] = std::move(job);
        const bool keeps = root ? waitsTwo_ && waitTwo_ == busyKey_ : wanted();
        if (busy_ && stops_ && !left_ && !keeps) left_ = true, ++call_;
        running_.store(true, std::memory_order_release);
        wake_.notify_one();
    }
    // 裏のスレッド：根の頼み、先読みの順に読む（静かな時のビームは途中でやめない。止められる形で始めると、Lv39Ex の足切りが使えず遅くなる。
    // 返しのビームは、止められても同じ速さ）。
    void work() {
        std::unique_lock<std::mutex> g(lock_);
        for (;;) {
            wake_.wait(g, [this] { return quit_ || want_[0] || want_[1]; });
            if (quit_) return;
            std::unique_ptr<Job> job = std::move(want_[want_[0] ? 0 : 1]);
            busy_ = true, busyKey_ = job->key, busyTurn_ = job->turn, left_ = false, stops_ = mix_.stop && !job->look.quiet;
            reply_.turn = &call_, reply_.mine = call_;
            g.unlock();
            if (begins) begins();
            // （規則は写しを使う：読んでいる間に局が終わって、元が消える事がある）
            job->view.setup = &job->setup, job->view.pub.rules = &job->setup.rules, job->view.pub.timing = &job->setup.timing;
            ai::BuildResult r;
            bool done = false, halted = false;
            const bool on = goesOn() && !job->look.quiet && beyond(job->view); // （続きの読みに渡す）
            try {
                if (on) job->kept = reply::Kept(job->view.pub.player[job->view.seat].nextPair - 1);
                reply_.leaves = on ? &job->kept : nullptr;
                timed(job->view, job->look, r), halted = !job->look.quiet && reply_.halted, done = !halted;
            } catch (...) { // （外へ抜けると、ゲームごと落ちる）
            }
            g.lock();
            if (done) {
                // Keep a requested result across previews until the owner collects it or leaves.
                if (waits_ && ready_ && !(job->key == readyKey_) &&
                    (readyKey_ == waitKey_ || (waitsTwo_ && readyKey_ == waitTwo_ && !saved_))) {
                    savedResult_ = result_;
                    savedKey_ = readyKey_;
                    saved_ = true;
                }
                result_ = r, readyKey_ = job->key, ready_ = true;
                job->turn = busyTurn_;
                if (on && !want_[0] && !want_[1] && further_.joinable() && asked_) handOver(job, r);
            }
            else if (halted) tick(&Counts::stopped);
            else brokenKey_ = busyKey_, broken_ = true, tick(&Counts::failed);
            if (!halted && wanted()) made_.fetch_add(1, std::memory_order_release);
            busy_ = false; // （失敗した時も必ず下ろす。残すと、木の手伝いの1本が休んだままになる）
            running_.store(want_[0] || want_[1], std::memory_order_release);
            g.unlock();
            job.reset();
            g.lock();
        }
    }
    struct Job {
        Key key;
        View view;
        Setup setup;
        Look look;
        // 続きの読みに渡す時だけ：初めの答えと、残った盤、読み残し、番号（turn_ がこの番号の間だけ読む）
        ai::BuildResult first{};
        reply::Kept kept{};
        bool deeper = false, wider = false;
        uint32_t turn = 0, epoch = 0;
    };

    bool resume_ = false;
    void resumeFurther(const View& v, const Look& look) {
        if (!further_.joinable() || look.quiet || !beyond(v) || whole(last_, look)) return;
        auto job = std::make_unique<Job>(Job{key_, v, *v.setup, look});
        job->epoch = epoch_, job->turn = ++turn_;
        job->first = last_, job->deeper = job->wider = true;
        job.reset(next_.exchange(job.release()));
        ++bell_, bell_.notify_one();
    }
    // ---- 続きの読み（bmore）
    // 初めの読みのスレッドが、答えを渡した後に頼む（lock_ を持って呼ぶ）。
    void handOver(std::unique_ptr<Job>& job, const ai::BuildResult& r) {
        if (!asked_ || job->turn != turn_) return;
        if (!reply_.deeper && !reply_.wider) return tick(&Counts::reached);
        job->first = r, job->deeper = reply_.deeper, job->wider = reply_.wider;
        job.reset(next_.exchange(job.release())); // （受け取られなかった前の依頼は、錠を外してから捨てる）
        ++bell_, bell_.notify_one();
    }
    void goOn() {
        if (lower) lowerThread = &lower;
        for (;;) {
            const uint32_t seen = bell_.load();
            if (closing_) return;
            const std::unique_ptr<Job> job(next_.exchange(nullptr));
            if (!job) {
                if (!asked_) deep_.release(), kept_ = reply::Kept(), now_ = reply::Kept(); // （木が休む時だけ、置き場を返す。局の間は使い回す）
                bell_.wait(seen);
                continue;
            }
            if (!asked_ || job->turn != turn_) continue;
            tick(&Counts::further);
            const auto t0 = std::chrono::steady_clock::now();
            try {
                if (deepen(*job)) tick(&Counts::reached);
            } catch (...) { // （メモリーが足りない時など。初めの答えはもう渡してあるので、続きをやめるだけ）
                tick(&Counts::cut);
            }
            const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
            counts.furtherMicros += us, mine.furtherMicros += us;
        }
    }
    // どの手も、どの見本でも、木に渡る値がもう変わらない所（plenty）に届いた。
    static bool whole(const ai::BuildResult& r, const Look& look) {
        for (int q = 0; q < r.told; ++q)
            for (int id = 0; id < PLACEMENTS; ++id)
                if (r.each[q][id] >= 0 && r.each[q][id] < plenty(look)) return false;
        return true;
    }
    // 真：読み残しが無くなった。
    bool deepen(Job& job) {
        job.view.setup = &job.setup, job.view.pub.rules = &job.setup.rules, job.view.pub.timing = &job.setup.timing;
        deep_.turn = &turn_, deep_.mine = job.turn, deep_.held = &kept_; // （控えを使うのは1段目だけ：見つけた物は best に入り、後の段は幅で広がる）
        const int root = job.view.pub.player[job.view.seat].nextPair - 1;
        kept_.resume(root, job.epoch);
        kept_.add(job.kept);
        if (whole(job.first, job.look)) return true;
        ai::Params q = params_;
        q.beamDepth = std::max(params_.depth(), job.look.shown);
        ai::BuildResult best = job.first;
        bool wider = job.wider, deeper = job.deeper;
        for (bool same = deeper && q.depth() > params_.depth();; same = false) { // same：幅はそのままで、深くするだけ
            if (!same && !wider) return !deeper;
            if (!same && (q.beamWidth *= 2) > WIDEST) return false;
            if (deep_.held) now_.begin(root), now_.epoch = job.epoch;
            deep_.leaves = deep_.held ? &now_ : &kept_;
            ai::BuildResult r;
            {
                const Lowered low;
                r = read(job.view, job.look, q, deep_);
            }
            if (deep_.halted) return false;
            if (deep_.held) std::swap(kept_, now_), deep_.held = nullptr, q.beamWidth = std::clamp(deep_.most / 2, q.beamWidth, WIDEST); // （次の段は、残した盤より広く）
            wider = deep_.wider, deeper = deep_.deeper;
            if (!add(best, r, plenty(job.look))) continue;
            if (whole(best, job.look)) wider = deeper = false;
            {
                std::lock_guard<std::mutex> g(bestLock_);
                if (!asked_ || job.turn != turn_) return false;
                best_ = best, bestKey_ = job.key, bestNo_ = made_.fetch_add(1, std::memory_order_release) + 1;
            }
        }
    }
    // 手ごと・見本ごとに、多い方を残す（どの読みで見つけた並びも、同じ列で本当に撃てる）。cap から先は同じと見る。真：増えた物がある。
    static bool add(ai::BuildResult& to, const ai::BuildResult& r, int cap) {
        bool more = false;
        for (int q = 0; q < r.told; ++q)
            for (int id = 0; id < PLACEMENTS; ++id)
                if (r.each[q][id] > to.each[q][id] && to.each[q][id] < cap) to.sum[id] += r.each[q][id] - std::max(0, to.each[q][id]), to.each[q][id] = r.each[q][id], more = true;
        return more;
    }
    // last_ の局面の、続きの読みで増えた答えがあれば、差し替える。
    void improve() {
        if (!mix_.more) return;
        std::unique_lock<std::mutex> g(bestLock_, std::try_to_lock);
        if (!g) return void(--taken_); // （待たない。次の試行の合間に、もう一度聞かれる）
        if (bestNo_ != got_ && bestKey_ == key_) {
            add(last_, best_, std::numeric_limits<int>::max());
            got_ = bestNo_, tick(&Counts::better);
        }
    }

    Mix mix_;
    ai::Params params_;
    ai::Builder builder_;
    std::shared_ptr<reply::ValueStore> values_ = std::make_shared<reply::ValueStore>(); // 初めの読みと続きの読みで使う、1つの控え
    reply::Beam reply_{values_};
    ai::BuildResult last_;
    Key key_;
    bool have_ = false, late_ = false, part_ = false; // part_：last_ は、途中までの見本の答え
    ai::BuildResult two_;
    Key twoKey_;
    bool haveTwo_ = false;
    Key earlyKey_;       // 先に頼んだ読み（次の mix で、当たり外れを数えるまで early_ が真）
    bool early_ = false;
    std::atomic<int> state_{Unused};
    float promise_ = 0;
    float over_[PLACEMENTS]{};
    // bwait=0 の時だけ使う。builder_ は裏のスレッドだけが触り、下の欄は lock_ で守る。
    std::mutex lock_;
    std::condition_variable wake_;
    std::unique_ptr<Job> want_[2]; // 始めていない頼み：木の根が待つ読み、先読み
    ai::BuildResult result_, savedResult_;
    Key savedKey_;
    bool saved_ = false;
    ai::BuildResult someResult_; // someKey_ の局面の、途中までの見本の答え（some_ が真の時）
    Key readyKey_, busyKey_, brokenKey_, waitKey_, someKey_;
    bool ready_ = false, busy_ = false, broken_ = false, some_ = false, quit_ = false;
    bool waits_ = false;     // 木の根が waitKey_ の答えを待っている（書くのは、木の持ち主だけ）
    bool waitsTwo_ = false;
    Key waitTwo_;
    uint32_t busyTurn_ = 0;  // 読んでいる物の、いまの番号（同じ頼みが戻って来ると、新しくなる）
    bool stops_ = false, left_ = false; // 読んでいる物は：途中でやめられる、もうやめさせた（その答えは出ない）
    std::atomic<uint32_t> call_{0};     // 返しの読みをやめさせる合図（読みは、始めた時の番号と違えばやめる）
    std::atomic<bool> running_{false}; // 裏の読みが残っているか（want_ か busy_）。錠を取らずに見るための写し
    Thread thread_;
    // 続きの読み。taken_・got_ は木の持ち主だけが触る。best_・bestKey_・bestNo_ は、続きのスレッドだけが書き、
    // bestLock_ で守る（木は、取れなければ待たない）。
    reply::Beam deep_{values_};  // 続きの読み（kept_ と同じく、続きのスレッドだけが触る）
    reply::Kept kept_, now_; // 続きの読みで残った盤の控え（now_ は、読んでいる間の書く所）
    uint32_t epoch_ = 0;
    std::atomic<Job*> next_{nullptr};
    std::atomic<uint32_t> turn_{0}, bell_{0}, made_{0}; // 続きを読んでよい番号、頼みが来た合図、出来た答えの番号（根が待つ読みと、続きの読み）
    std::atomic<bool> closing_{false}, asked_{false};   // asked_：木が動いていて、差し替えを受け取れる
    uint32_t taken_ = 0, got_ = 0; // 直前の mix の時に見た made_、last_ に入れた答えの番号（0：初めの答え）
    uint32_t bestNo_ = 0;
    std::mutex bestLock_;
    ai::BuildResult best_;
    Key bestKey_;
    Thread further_;
};

// 設定が使う物なら、木の設定に付ける（Search を作る直前に呼ぶ）。
inline tree::Extra attach(tree::Extra extra, const Mix& m) {
    if (m.on()) extra.guide = std::make_shared<Guide>(m);
    return extra;
}

} // namespace juraic::net::beam
