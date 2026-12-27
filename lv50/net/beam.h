#pragma once
// Lv39Ex のビーム（ai/build.h。Lv39Ex と同じ設定＝幅250・深さ16・仮のツモ8列）の答えを、木の根の候補として渡す。
//
// ビームは手を決めない。根の方策に割合 share で混ぜるだけで、手は木の訪問で決まる（net/search_impl.h の tree::Guide）。
//   静か（beam=）：お互いに向かう物が無く、相手が連鎖中でない時。深さ16までに撃てる最大の点（8列の合計）の大きい手。
//   返し（ans=） ：相手が連鎖中で amin 個以上（既定6）が向かい、こちらはまだ撃っていない時。おじゃまが確定するまでに撃てる点の大きい手。
//     相殺しきる点の CAP 倍で頭打ちにして8列で足す（1列だけの大当たりより、多くの列で間に合う手を上に）。
//     幅・深さ・列は同じで、撃つのが間に合う連鎖だけを数える窓（Params::reachFrames）を付ける。
//     aexact=N：N 個以上の本線が来る時は、来る個数と確定のフレームを Duel を最後まで進めて数え、手ごとの「上回って返せる列の割合」を
//     over() で木へ渡す（木は fover の重みで根の値に足す）。afull=M なら、M 個未満の時は割合を半分に数える。N 個未満と、静かな時は変わらない。
// どちらも、その時に見える物（View）だけを使う。1つの Guide は1つの Search に付ける。
//
// 時間：1回 約0.28秒の CPU（1スレッド）。根の1回だけで、自分の盤・見える組・窓が同じなら使い回す。
//   bwait=1（既定）：読み終わるまで待つ（時計の止まっている対局器用。答えは何回流しても同じ）。
//   bwait=0        ：裏のスレッドで読み、終わるまでは混ぜない。木は束の切れ目ごとに late() を見て聞き直す（実時間用）。
//     3組が見える前（出現の10F前より前）の根では始めない。bknown=2 なら見える2組だけで読むので、前の組の手を決めた直後
//     （early。つなぎが、次の組の出る姿の見込みを渡す）から始められる。bthreads=本数で、1回の読みを分ける。
//     裏の読みで例外が出た時（メモリーが足りないなど）は、その局面では混ぜずに進む（late も偽）。failed に数えるので、つなぎが見て合図にする。
#include "ai/agents.h"
#include "net/search.h"
#include "net/thread.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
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
    int exact = 0;               // aexact：これだけ以上の個数が向かう時、来る個数・こちらの抜け・確定のフレームを、相手の連鎖を最後まで進めて数える（0：切）
    int full = 0;                // afull：aexact の時、来る個数がこれより少なければ、over() の見込みを半分に数える（少ない量は、返し切れなくても負けとは限らない。0：いつもそのまま）
    bool on() const { return quiet > 0 || answer > 0; }
    // 設定の「名前=値」。自分の名前なら入れて真。
    bool set(const std::string& name, double x) {
        if (name == "beam") quiet = float(x);
        else if (name == "ans") answer = float(x);
        else if (name == "tau") tau = float(x);
        else if (name == "bsee") ahead = x != 0;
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
    std::atomic<int64_t> failed{0}; // 裏の読みが例外で終わった数
};
inline Counts counts;

class Guide : public tree::Guide {
    static constexpr double CAP = 1.3;   // 相殺しきる点の何倍で頭打ちにするか
    static constexpr int FIRE_AHEAD = 480; // 個数に直す時のレート：平均して約11組先に撃つと見る
    static constexpr int LAST_PAIR = 45; // 確定の瞬間に手にある組が、まだ撃てる分（ふつうの1手の長さ）
public:
    static int GAR(int n) { return int(std::floor(11 * std::log2(1.0 + n))); } // 特徴の目盛り（net/types.h）
    explicit Guide(const Mix& m) : mix_(m), params_(ai::agentParams("lv39ex", ai::Params{})) { params_.beamLastValues = 0; }

    Guide(const Guide&) = delete;
    Guide& operator=(const Guide&) = delete;
    ~Guide() override {
        if (!thread_.joinable()) return;
        {
            std::lock_guard<std::mutex> g(lock_);
            quit_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }
    Counts mine; // この Guide の分（どのスレッドから読んでもよい）
    bool late() const override { return late_; }
    bool enough(const View& v) const { return beyond(v) || pairs(v) >= mix_.known; }
    bool busy() const override { return running_.load(std::memory_order_acquire); }
    float promise() const override { return promise_; }
    const float* over() const override { return over_; }
    // 最後に混ぜようとした根で：0 使わない場面、1 まだ読んでいる、2 混ざった（どのスレッドから読んでもよい）
    enum : int { Unused, Reading, Mixed };
    int state() const { return state_.load(std::memory_order_relaxed); }

    // window：この組が出てから window フレームまでに置き終えて撃つ連鎖だけを数える（0：Lv39Ex の窓）。
    ai::BuildResult read(const View& v, int window = 0) {
        const ai::DuelPlayer& own = v.pub.player[v.seat];
        ai::Params q = params_;
        int h[W];
        own.field.heights(h);
        q.beamThirdMax = (q.x3ThirdStrict ? h[DEATH_X] > q.x3ThirdMax : h[DEATH_X] >= q.x3ThirdMax) ? 12 : q.x3ThirdMax; // （ai/pace.h の thirdLimit）
        q.reachClearHeld = q.reach && q.reachClear > 0 && own.scoring.allClear;
        q.reachFrames = window;
        // いまの組の時刻は道の表から（ai/setup_speed.h の reachFirstFrames と同じ数え方。まっすぐの方が早ければビームがそちらを使う）。
        std::array<int, PLACEMENTS> first{};
        for (int id = 0; id < PLACEMENTS; ++id)
            if (const Way way = wayOf(own.field, id, *v.setup); way.check > 0) first[size_t(id)] = way.check + v.setup->timing.nextFrames;
        builder_.reachFirst = first.data();
        ai::BuildResult r = builder_.search(own.field, seen(v), pairs(v), v.setup->rules, v.setup->timing, q, 1, mix_.threads);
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
        late_ = false, promise_ = 0;
        std::fill(std::begin(over_), std::end(over_), 0.0f);
        const Look look = lookAt(v);
        const bool use = look.share > 0 && (!look.quiet || quietOk);
        const Key key = use ? keyOf(v, look.window) : Key{};
        if (early_) early_ = false, tick(use && key == earlyKey_ ? &Counts::earlyHit : &Counts::earlyMiss);
        if (!use) return state_.store(Unused, std::memory_order_relaxed), 0.0f;
        const Got got = ask(key, v, look.quiet, look.window);
        state_.store(got == Got::Ready ? Mixed : Reading, std::memory_order_relaxed);
        late_ = got == Got::Reading;
        if (got != Got::Ready) return 0;
        const bool quiet = look.quiet;
        const ai::BuildResult& r = last_;
        const double goal = double(look.need) * v.pub.rules->rateAt(v.S + look.land); // 上回るのに要る点（整数どうしの積なので、丸めが無い）
        const double cap = CAP * look.need * v.pub.rules->rateAt(v.S + look.land), rate = v.pub.rules->rateAt(v.S + FIRE_AHEAD);
        const bool twins = v.band[0].axis == v.band[0].child;
        const uint32_t slower = twins && look.window > 0 ? slowerTwins(v) : 0;
        const auto beaten = [&](int id) { return (slower >> id & 1) && (open >> tree::twinOf(id) & 1); }; // 同じ盤の速い向きが候補にある
        // （ぞろ目はビームが番号 0〜10 だけを読む。木が残した方へ渡し、両方残っていれば、同じ速さなら半分ずつ、違えば速い方だけ）
        const auto worth = [&](int id) -> double {
            const int k = twins && id >= PLACEMENTS / 2 ? id - PLACEMENTS / 2 : id;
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
                const double points = std::max(0, r.each[q][k]);
                s += points < goal ? points * mix_.partial : std::min(cap, points);
            }
            return s;
        };
        double top = 0, total = 0, w[PLACEMENTS]{};
        for (int id = 0; id < PLACEMENTS; ++id) top = std::max(top, worth(id));
        if (top <= 0) return 0;
        for (int id = 0; id < PLACEMENTS; ++id) {
            const double x = worth(id);
            if (x < 0) continue;
            w[id] = std::exp((x / top - 1) / mix_.tau);
            if (twins && (open >> tree::twinOf(id) & 1) && (quiet || !beaten(tree::twinOf(id)))) w[id] /= 2;
            total += w[id];
        }
        for (int id = 0; id < PLACEMENTS; ++id) g[id] = float(w[id] / total);
        if (look.exact && r.told > 0)
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (!(open >> id & 1) || beaten(id)) continue;
                int n = 0;
                for (int q = 0; q < r.told; ++q) n += r.each[q][twins && id >= PLACEMENTS / 2 ? id - PLACEMENTS / 2 : id] >= goal;
                over_[id] = float(n) / float(r.told) * (look.need <= mix_.full ? 0.5f : 1.0f);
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
        if (!(look.share > 0) || (look.quiet && !quietOk)) return;
        const Key key = keyOf(v, look.window);
        if (!(early_ && key == earlyKey_)) { // （同じ見込みを続けて渡された時は、1回と数える）
            tick(&Counts::early);
            if (early_) tick(&Counts::earlyDropped);
        }
        early_ = true, earlyKey_ = key;
        if (have_ && key == key_) return;
        std::lock_guard<std::mutex> g(lock_);
        if (!(ready_ && key == readyKey_)) order(key, v, look.quiet, look.window); // （出来ている物は、使う時に mix が受け取る）
    }

private:
    // どちらの場面か。share 0：使わない。
    struct Look {
        float share = 0;
        bool quiet = true;
        int land = 0, window = 0; // 向かって来る合計が最初に降り得る（確定する）フレーム（S からの差）、撃つのが間に合う窓
        double need = 0;          // 向かって来る個数
        bool exact = false;       // 最後まで進めて数えた
    };
    // 新しい手を誰も打たずに、相手の連鎖を最後まで進めて数える。相手の盤に残っている小さい予告は、相手の連鎖が相殺するので「こちらの抜け」に入れない。
    bool lookExact(const View& v, Look& k) const {
        const int me = v.seat, him = 1 - me;
        if (v.pub.player[him].phase != ai::DuelPhase::Check) return false;
        ai::Duel d = v.pub;
        const int already = d.player[me].incoming.confirmed;
        int64_t land = -1, end = v.S + 3000;
        for (bool done = false; d.state == RoundState::Playing && d.frame < end; d.run(d.frame + 1)) {
            if (land < 0 && d.player[me].incoming.confirmed > already) land = d.frame - 1;
            if (!done && d.player[him].phase == ai::DuelPhase::Control) done = true, end = d.frame + 90;
        }
        const int coming = d.player[me].incoming.total();
        if (already * 2 > coming) return false; // （もう大半が確定していて、次の手で降る。前の読みに任せる）
        if (coming < mix_.exact || d.player[him].incoming.total() > 0 || !d.player[him].chain.chains) return false;
        k.quiet = false, k.exact = true, k.need = coming + 1;
        k.land = land >= 0 ? int(land - v.S) : 0, k.window = k.land + LAST_PAIR, k.share = mix_.answer;
        return true;
    }
    Look lookAt(const View& v) const {
        if (Look k; mix_.exact > 0 && mix_.answer > 0 && lookExact(v, k)) return k;
        Feat f;
        makeFeat(v, f);
        Look k;
        const int coming = f.side[0][side::total], sent = f.side[1][side::total];
        const bool chain = f.glob[glob::opChain] != 0;
        k.quiet = !chain && !coming && !sent;
        if (k.quiet) return k.share = mix_.quiet, k;
        if (!chain || coming < GAR(mix_.least) || sent > 0) return k;
        const int t2 = f.side[0][side::landT2], t3 = f.side[0][side::landT3];
        k.land = std::max(0, std::abs(t2) < 127 ? t2 * 60 / RAW_ONE : t3 * 600 / RAW_ONE);
        k.share = mix_.answer, k.window = k.land + LAST_PAIR, k.need = std::exp2(coming / 11.0) - 1;
        return k;
    }
    bool beyond(const View& v) const { return mix_.ahead && v.aheadCount > 0; }
    int pairs(const View& v) const { return beyond(v) ? v.aheadCount : std::min(v.bandCount, mix_.known); }
    const Pair* seen(const View& v) const { return beyond(v) ? v.ahead : v.band; }
    // 読みに要る物（自分の盤・見える組・全消しの権利・窓）だけの要約
    Key keyOf(const View& v, int window) const {
        env::KeyMixer m;
        const ai::DuelPlayer& own = v.pub.player[v.seat];
        m.add(uint64_t(ai::fieldKey(own.field)));
        const int n = pairs(v);
        m.add(window, n * 2 + int(own.scoring.allClear));
        const Pair* p = seen(v);
        uint64_t word = 0;
        for (int k = 0; k < n; ++k) {
            word = word << 6 | uint64_t(p[k].axis) << 3 | p[k].child;
            if (k % 10 == 9) m.add(word), word = 0; // （64ビットに入るのは10組まで）
        }
        m.add(word);
        return m.done();
    }
    void timed(const View& v, bool quiet, int window, ai::BuildResult& out) {
        const auto t0 = std::chrono::steady_clock::now();
        out = read(v, window);
        ++(quiet ? counts.quiet : counts.answer);
        const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
        counts.micros += us;
        for (int64_t m = counts.maxMicros.load(); us > m && !counts.maxMicros.compare_exchange_weak(m, us);) {}
    }
    void tick(std::atomic<int64_t> Counts::*what) { ++(counts.*what), ++(mine.*what); }
    // Ready：last_ がこの局面の答えになった。Reading：裏で読んでいる。Broken：この局面の読みは例外で終わった（もう頼まない）。
    enum class Got { Ready, Reading, Broken };
    Got ask(const Key& key, const View& v, bool quiet, int window) {
        if (have_ && key == key_) return ++counts.reused, Got::Ready;
        if (mix_.wait) {
            have_ = false; // （読みの途中で例外が出た時に、前の答えをこの局面の物にしない）
            timed(v, quiet, window, last_);
            return key_ = key, have_ = true, Got::Ready;
        }
        std::lock_guard<std::mutex> g(lock_);
        if (ready_ && key == readyKey_) return last_ = result_, key_ = key, have_ = true, tick(&Counts::arrived), Got::Ready;
        if (broken_ && key == brokenKey_) return Got::Broken;
        order(key, v, quiet, window);
        return Got::Reading;
    }
    // 裏のスレッドに頼む（lock_ を持って呼ぶ）。読んでいる物・待っている物と同じなら何もしない。
    void order(const Key& key, const View& v, bool quiet, int window) {
        if ((busy_ && key == busyKey_) || (want_ && key == want_->key) || (broken_ && key == brokenKey_)) return;
        auto job = std::make_unique<Job>(Job{key, v, *v.setup, quiet, window});
        if (!thread_.joinable()) thread_ = Thread([this] { work(); });
        if (want_) tick(&Counts::dropped);
        want_ = std::move(job);
        running_.store(true, std::memory_order_release);
        wake_.notify_one();
    }
    // 裏のスレッド：頼まれた物のうち一番新しい1つを読む（途中の読みは止めない。止められる形で始めると、Lv39Ex の足切りが使えず遅くなる）。
    void work() {
        std::unique_lock<std::mutex> g(lock_);
        for (;;) {
            wake_.wait(g, [this] { return quit_ || want_; });
            if (quit_) return;
            const std::unique_ptr<Job> job = std::move(want_);
            busy_ = true, busyKey_ = job->key;
            g.unlock();
            // （規則は写しを使う：読んでいる間に局が終わって、元が消える事がある）
            job->view.setup = &job->setup, job->view.pub.rules = &job->setup.rules, job->view.pub.timing = &job->setup.timing;
            ai::BuildResult r;
            bool done = false;
            try {
                timed(job->view, job->quiet, job->window, r), done = true;
            } catch (...) { // （外へ抜けると、ゲームごと落ちる）
            }
            g.lock();
            if (done) result_ = r, readyKey_ = job->key, ready_ = true;
            else brokenKey_ = job->key, broken_ = true, tick(&Counts::failed);
            busy_ = false; // （失敗した時も必ず下ろす。残すと、木の手伝いの1本が休んだままになる）
            running_.store(want_ != nullptr, std::memory_order_release);
        }
    }
    struct Job {
        Key key;
        View view;
        Setup setup;
        bool quiet;
        int window;
    };

    Mix mix_;
    ai::Params params_;
    ai::Builder builder_;
    ai::BuildResult last_;
    Key key_;
    bool have_ = false, late_ = false;
    Key earlyKey_;       // 先に頼んだ読み（次の mix で、当たり外れを数えるまで early_ が真）
    bool early_ = false;
    std::atomic<int> state_{Unused};
    float promise_ = 0;
    float over_[PLACEMENTS]{};
    // bwait=0 の時だけ使う。builder_ は裏のスレッドだけが触り、下の欄は lock_ で守る。
    std::mutex lock_;
    std::condition_variable wake_;
    std::unique_ptr<Job> want_;
    ai::BuildResult result_;
    Key readyKey_, busyKey_, brokenKey_;
    bool ready_ = false, busy_ = false, broken_ = false, quit_ = false;
    std::atomic<bool> running_{false}; // 裏の読みが残っているか（want_ か busy_）。錠を取らずに見るための写し
    Thread thread_;
};

// 設定が使う物なら、木の設定に付ける（Search を作る直前に呼ぶ）。
inline tree::Extra attach(tree::Extra extra, const Mix& m) {
    if (m.on()) extra.guide = std::make_shared<Guide>(m);
    return extra;
}

} // namespace juraic::net::beam
