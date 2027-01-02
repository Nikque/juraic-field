#pragma once
#define JURAIC_ROOM_PICK_ROOT_GUIDE 1 // pick に上乗せ3つ（rootLift・rootPromise・rootOver）を渡す版の印。real/net_seat.h が見る（無い版では、上乗せの要る設定を断る）
// 考えるスレッド（実機用）。
//
// 木（net/search.h の Search）の持ち主は、この部屋のスレッド1本だけ。操作スレッドは根を渡して、「今ある答え」を読むだけ。
//   post(根, 印[, 先読みの姿]) / keep() / stop() / resume() / clear() / seed() / latest() は、1本のスレッド（操作スレッド）から呼ぶ。どれも待たない。
//   seed(値)：見えない物を引く種（SearchParams::seed）を、次の post から替える。局の頭に呼ぶ。違う種の根が来たら木は消す。
//
// 先読みの姿（任意）：次に自分の組が出る姿の見込み。根を受けて控えを書いた後に、木に付いた Guide（net/beam.h）へ1回だけ渡す
//   （Guide の中は考えるスレッドだけが触るので、操作スレッドから直には呼ばない）。局の切れ目や次の post で、まだ受け取られていない根と一緒に捨てる。
//
// 答え：束（params.batch 試行）ごとに「答えの控え」を二重の場所へ書き、番号で読み損ねを見分ける（読む側は鍵を取らない）。
// latest() が渡すのは、最後に post した根と「局・組・自分の盤・見えている組」が同じ控えだけ：
//   Current：最後に post した根そのものの答え。 Same：同じ組・同じ盤の、前の post の答え（相手の様子が古いことがある）。
//   None：それ以外（out は変えない）。
//
// ある根の控え（試行 D）は、まっさらでない同じ木に Search::decide（simulations = D）を呼んだ答えとビット一致する（params.threads が1の時だけ）
// （束の切り方・見えない物の種・根の引き方が同じ）。
//
// post に渡す Root の world.setup（規則と時計）と、先読みの姿が指す規則と時計は、部屋より長生きさせる。world.seen は部屋が写す。
//
// 呼ぶ側が受け持つ事：
//   ・同じ組でも相手の様子だけ違う根を post し直すと、次の控えは Current・試行0 になり（自分の見え方が変われば方策だけの手）、
//     前の深い答えは部屋から取れなくなる。同じ組の深い答えは呼ぶ側が持ち、trials と carried を見て選ぶ。
//     根の評価で例外が出た時の控え（手が無い。count 0、ERRORED）も、同じように前の答えを上書きする。
//   ・failed() が真なら考えるスレッドは終わっている（木の表などの確保に失敗）。latest() は None のままになる。
#include "net/pool_eval.h"
#include "net/search.h"
#include "net/thread.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace juraic::net::room {

// ---- 印と答え -------------------------------------------------------------------------------------------------------

struct Mark {
    uint32_t game = 0, pair = 0; // 局の番号・組の番号（呼ぶ側が付ける）
    uint64_t board = 0;          // 自分の盤の要約
    uint64_t seen = 0;           // 見えている組（今・次・次の次）
    uint64_t rival = 0;          // 相手の様子（相手の盤・段階・手数・両席の予告）の要約
    bool operator==(const Mark&) const = default;
    bool samePlace(const Mark& o) const { return game == o.game && pair == o.pair && board == o.board && seen == o.seen; }
};

inline void digest(uint64_t& h, uint64_t v) {
    h = (h ^ v) * 0x100000001B3ull;
    h ^= h >> 29;
}
inline uint64_t boardDigest(const GameField& f) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (int y = 0; y < 13; ++y) {
        uint64_t row = 0;
        for (int x = 0; x < W; ++x) row = row << 4 | uint64_t(f.f.get(x, y));
        digest(h, row);
    }
    for (const Cell c : f.row14) digest(h, uint64_t(c));
    return h;
}
inline uint64_t pairDigest(const Pair& two) {
    uint64_t v = 0;
    static_assert(sizeof(Pair) <= sizeof v);
    std::memcpy(&v, &two, sizeof two);
    return v & 0xFFFF;
}
inline void digestIncoming(uint64_t& h, const Incoming& in, bool clear) {
    digest(h, uint64_t(clear)), digest(h, uint64_t(in.pending)), digest(h, uint64_t(in.confirmed));
    if (in.total() || in.ownCount) digest(h, uint64_t(in.chainDone)), digest(h, uint64_t(in.confirmAt));
    const auto flights = [&](const auto& list, int count) {
        digest(h, uint64_t(count));
        for (int k = 0; k < count; ++k) digest(h, uint64_t(list[size_t(k)].amount)), digest(h, uint64_t(list[size_t(k)].at));
    };
    flights(in.fly, in.flyCount), flights(in.air, in.airCount), flights(in.own, in.ownCount);
}
inline uint64_t previewOf(const ai::Duel& d) {
    uint64_t h = 0;
    for (const auto& p : d.player) digestIncoming(h, p.incoming, p.scoring.allClear);
    return h;
}
inline Mark markOf(const Root& root, uint32_t game, uint32_t pair) {
    Mark m;
    m.game = game, m.pair = pair;
    const World& w = root.world;
    const ai::DuelPlayer &p = w.d.player[root.seat], &q = w.d.player[1 - root.seat];
    m.board = boardDigest(p.field);
    const int first = p.phase == ai::DuelPhase::Control ? p.nextPair - 1 : p.nextPair;
    for (int i = 0; i < 3; ++i) {
        const int at = first + i;
        const Pair two = w.seen && at >= 0 && at < w.known ? w.seen[at] : Pair{EMPTY, EMPTY};
        m.seen = m.seen << 16 | pairDigest(two);
    }
    uint64_t h = boardDigest(q.field);
    digest(h, uint64_t(int(q.phase))), digest(h, uint64_t(q.moves)), digest(h, uint64_t(q.chain.chains));
    for (const ai::DuelPlayer* s : {&p, &q}) digestIncoming(h, s->incoming, s->scoring.allClear);
    m.rival = h;
    return m;
}

enum : uint32_t {
    ERRORED = 1,   // この根で例外が出た（木を消してやり直した。count が0なら手は無い）
    THINK_ONLY = 2, // 自分の組がまだ出ていない根（考えるだけ。手は無い）
    FINISHED = 4,  // 上限・締め切りに着いた、または確定の負け（もう増えない）
    ROUND_OVER = 8, // 局が終わっている根
};

struct RankedMove {
    int32_t id = -1, visits = 0;
    float q = 0, prior = 0;
    float plus = 0; // 手選びの点に足した分（混ぜた候補とビームの上乗せ。q + plus で比べる）
};
struct Answer {
    uint64_t ticket = 0; // post の通し番号
    Mark mark;
    uint32_t epoch = 0, flags = 0;
    int64_t madeNanos = 0; // 作った時刻（steady_clock）
    int32_t trials = 0;    // この根に足した試行
    int32_t carried = 0;   // この根を受けた時に残っていた訪問
    int32_t id = -1;       // 選ぶ手（Search::decide と同じ決め方）
    float value = 0;
    int32_t count = 0;     // move に入っている手の数（選ぶ手が先頭、残りは訪問・値・方策の順）
    uint32_t legal = 0;
    uint32_t errors = 0, pad = 0; // errors：部屋を作ってからの例外の数
    RankedMove move[PLACEMENTS];
};
static_assert(std::is_trivially_copyable_v<Answer> && sizeof(Answer) % 8 == 0);

enum class Match { None, Same, Current };

enum class Priority { Idle, Lowest, BelowNormal, Normal, AboveNormal };

struct Config {
    std::shared_ptr<Evaluator> evaluator;
    std::shared_ptr<Evaluator> farEvaluator;
    std::function<std::shared_ptr<Evaluator>()> loadFar;
    int farTableBits = 0;
    const std::atomic<bool>* farReady = nullptr;
    int threads = 8;           // 葉の計算の本数（考えるスレッドも数に入る。0：evaluator をそのまま使い、置き場・優先度は考えるスレッドだけ）
    SearchParams params;       // simulations は使わない（batch が束の大きさ）。params.threads が2以上なら、葉でなく木を分けて読む（上の threads は使わない）
    tree::Extra extra;         // deadline は使わない（下の deadlineMillis）
    int cap = 200000;          // 1つの根に足す試行の上限
    int idleMillis = 200;      // post・keep がこの間無ければ休む（0：休まない）
    double deadlineMillis = 0; // post からこの時間で足すのをやめる（0：無し）
    Priority priority = Priority::BelowNormal;
    std::vector<int> cpus;     // 置き場の希望（番号は 64×プロセッサ グループ＋その中の論理番号。スレッドごとに順に1つ。空：指定しない）
    bool exactCpus = false;    // どの1本にも、cpus の全部を、それだけを許す（付けられなくても、そのまま読む）
    std::vector<int> beamCpus; // exactCpus の時の、返しの読みとその続きの置き場（ほかの時は cpus と同じ）
    std::function<void()> testBeforeSearch, testInLoop; // 試験の差し込み口（既定は空）：Search を作る直前、ループの頭
    bool extendAfterStall = false;
};

struct Counts {
    uint64_t posts = 0, taken = 0, batches = 0, trials = 0, errors = 0, clears = 0, rests = 0;
    uint64_t placed = 0, placeFailed = 0; // 優先度・置き場を付けたスレッドの数、失敗した数
    uint64_t restMicros = 0;              // 読む根が無い・上限に着いた・止めてある、で全員が休んでいた時間の合計
    uint64_t kept = 0;                    // taken のうち、時刻が進んだだけの根で、止めずに読み続けた数
};

// ---- 木の中を束ごとに読むための口（net/search.h は変えない。明示的な実体化は非公開の名前を使える） ----------------------
class ThinkRoom;
namespace detail {
struct ImplTag {};
void enterLoop(ImplTag, ThinkRoom& room, Search& search, const SearchParams& params); // room.loop(search, Search::Impl&, params)
} // namespace detail

// ---- 優先度と置き場 -------------------------------------------------------------------------------------------------
#if defined(_WIN32)
// 論理コアの番号。論理コアが64を超える PC では、番号はプロセッサ グループごとに0から付くので、グループも入れる。
inline int cpuNumber(const SYSTEM_CPU_SET_INFORMATION& info) { return 64 * info.CpuSet.Group + info.CpuSet.LogicalProcessorIndex; }
#endif

struct Placer {
    Placer() = default;
    Placer(const Placer&) = delete;
    Placer& operator=(const Placer&) = delete;
#if defined(_WIN32)
    ~Placer() {
        for (auto& h : helper_)
            if (void* const t = h.load()) CloseHandle(t);
    }
#endif
    Priority priority = Priority::BelowNormal;
    std::vector<int> cpus;
    bool exactCpus = false;
    uint64_t owner = 0; // 部屋の通し番号
    // 木を分けて読む時、手伝い（2本目から）を1段下げ、起こされた時の一時的な優先度上げも切る。同じ優先度だと、芯が足りない時
    // （ゲームが使っている間など）に、根を受け取る考えるスレッドまで順番待ちになり、新しい根の最初の答えが何十ミリ秒も遅れる。
    bool yielding = false;
#if defined(_WIN32)
    int levelOf(bool helper) const {
        static constexpr int LEVEL[] = {THREAD_PRIORITY_IDLE, THREAD_PRIORITY_LOWEST, THREAD_PRIORITY_BELOW_NORMAL, THREAD_PRIORITY_NORMAL, THREAD_PRIORITY_ABOVE_NORMAL};
        return LEVEL[helper && yielding && int(priority) > 1 ? int(priority) - 1 : int(priority)]; // （Idle までは下げない）
    }
#endif
    // 考えるスレッドが手伝いを待つ間は、普通の優先度まで上げる（下げたままだと、ほかのソフトがコアを使い切っている時に、手伝いの番が来ず、
    // 根を替えるたびに待ち続けて、答えが間に合わない）。
    void lift(std::vector<Thread>& helpers, bool up) const {
#if defined(_WIN32)
        for (Thread& t : helpers) SetThreadPriority(t.native_handle(), up ? std::max(THREAD_PRIORITY_NORMAL, levelOf(false)) : levelOf(true));
#else
        (void)helpers, (void)up;
#endif
    }
    // 手伝いを、持ち主と同じ段まで上げる（真）・元へ戻す（偽）。新しい根が来て「ふつう」へ上がった持ち主には、割り込まれる高さ。
    void level(std::vector<Thread>& helpers, bool up) const {
#if defined(_WIN32)
        for (Thread& t : helpers) SetThreadPriority(t.native_handle(), levelOf(!up));
#else
        (void)helpers, (void)up;
#endif
    }
    // 手伝いの全員を、どのスレッドからでも、普通の優先度まで上げる（真）・元へ戻す（偽）。
    void liftAll(bool up) const {
#if defined(_WIN32)
        for (const auto& h : helper_)
            if (void* const t = h.load()) SetThreadPriority(t, up ? std::max(THREAD_PRIORITY_NORMAL, levelOf(false)) : levelOf(true));
#else
        (void)up;
#endif
    }
    std::atomic<uint64_t> next{0}, placed{0}, failed{0};
    // 呼んだスレッドに、1回だけ優先度と置き場の希望を付ける。
    void apply() {
        static thread_local uint64_t done = 0;
        if (done == owner) return;
        done = owner;
        const uint64_t slot = next.fetch_add(1);
        bool ok = true;
#if defined(_WIN32)
        if (HANDLE own = nullptr; yielding && slot > 0 && slot <= helper_.size() && DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &own, 0, FALSE, DUPLICATE_SAME_ACCESS))
            helper_[size_t(slot - 1)].store(own);
        ok = SetThreadPriority(GetCurrentThread(), levelOf(slot > 0)) != 0;
        if (yielding && slot > 0) ok = SetThreadPriorityBoost(GetCurrentThread(), TRUE) && ok;
        if (!cpus.empty()) { // CPU セット：強い固定ではなく「希望」
            // ふつうは1本に番号を1つ。木を分けて読む時は、どの1本にも、並びの番号がある芯の全部の論理番号を許す：番号1つだと、そこをほかの処理に
            // 取られた時に動けず、新しい根の最初の答えが20〜30ミリ秒遅れる（根を受け取る1本だけでなく、止まるのを待つ手伝いの7本でも同じ）。
            // exactCpus なら、並びの番号だけを許す（同じ芯に2本乗らないように選んだ並び）。
            const int want = cpus[size_t(slot % cpus.size())];
            ULONG bytes = 0;
            GetSystemCpuSetInformation(nullptr, 0, &bytes, GetCurrentProcess(), 0);
            std::vector<unsigned char> buffer(bytes);
            std::vector<const SYSTEM_CPU_SET_INFORMATION*> all;
            if (bytes && GetSystemCpuSetInformation(reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(buffer.data()), bytes, &bytes, GetCurrentProcess(), 0))
                for (ULONG at = 0; at < bytes;) {
                    const auto* info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + at);
                    if (info->Type == CpuSetInformation) all.push_back(info);
                    if (!info->Size) break;
                    at += info->Size;
                }
            const auto listed = [&](const SYSTEM_CPU_SET_INFORMATION* x) { return std::find(cpus.begin(), cpus.end(), cpuNumber(*x)) != cpus.end(); };
            std::vector<ULONG> ids;
            bool found = false; // 自分の番号があるか（無い番号を書いた設定は、前と同じに失敗と数える）
            for (const auto* x : all) {
                const bool mine = cpuNumber(*x) == want;
                found = found || mine;
                if (exactCpus ? listed(x) : mine || (yielding && std::any_of(all.begin(), all.end(), [&](const auto* y) { return y->CpuSet.Group == x->CpuSet.Group && y->CpuSet.CoreIndex == x->CpuSet.CoreIndex && listed(y); })))
                    ids.push_back(x->CpuSet.Id);
            }
            found = found && SetThreadSelectedCpuSets(GetCurrentThread(), ids.data(), ULONG(ids.size())) != 0;
            ok = ok && found;
        }
#else
        (void)slot; // （Windows 以外では付けない）
#endif
        ++(ok ? placed : failed);
    }

private:
#if defined(_WIN32)
    std::array<std::atomic<void*>, 64> helper_{}; // 手伝いのスレッド（liftAll が使う。スレッドが終わっていてもよい）
#endif
};

// 葉を計算するスレッドにも優先度と置き場を付けるための包み（答えは中の評価器のまま）。
class PlacedEvaluator : public Evaluator, public crew::Sharing {
public:
    void share(int threads) override {
        if (auto* e = dynamic_cast<crew::Sharing*>(inner_.get())) e->share(threads);
    }
    PlacedEvaluator(std::shared_ptr<Evaluator> inner, std::shared_ptr<Placer> placer) : inner_(std::move(inner)), placer_(std::move(placer)) {}
    void eval(const Feat* in, int n, Eval* out) override {
        placer_->apply();
        inner_->eval(in, n, out);
    }
    const char* name() const override { return inner_->name(); }
    bool fatalOrder() const override { return inner_->fatalOrder(); }

private:
    std::shared_ptr<Evaluator> inner_;
    std::shared_ptr<Placer> placer_;
};

// ---- 部屋 -----------------------------------------------------------------------------------------------------------
class PairEvaluator final : public Evaluator, public crew::Sharing {
    std::shared_ptr<Evaluator> normal_;
    std::shared_ptr<Evaluator> far_;
    Evaluator* current_;
    std::function<std::shared_ptr<Evaluator>()> loadFar_;
    int threads_ = 0;
public:
    explicit PairEvaluator(const Config& config)
        : normal_(config.evaluator), far_(config.farEvaluator), current_(normal_.get()), loadFar_(config.loadFar) {}
    enum class Choice { Same, Changed, Missing }; // Missing：専用の重みを渡せない（使う重みは前のまま）
    Choice select(bool shown) {
        if (shown && !far_ && loadFar_) {
            try {
                far_ = loadFar_();
            } catch (const std::exception&) { // （メモリーが足りない時など。無い時と同じに扱い、次に要る時にもう一度試す）
            }
        }
        if (shown && !far_) return Choice::Missing;
        Evaluator* next = shown ? far_.get() : normal_.get();
        if (next == current_) return Choice::Same;
        if (auto* previous = dynamic_cast<crew::Sharing*>(current_)) previous->reclaim();
        if (threads_) lend(next);
        current_ = next;
        return Choice::Changed;
    }
    // 重みが替わったら、前の重みの、このスレッドの分の置き場を返す。替わった直後は答えを急ぎ、すぐに戻る事もあるので、SETTLED 件計算してから。
    static constexpr int SETTLED = 4096; // （1本で約0.5秒）
    void eval(const Feat* in, int n, Eval* out) override {
        struct Use {
            const Evaluator *now = nullptr, *before = nullptr;
            int count = 0;
        };
        static thread_local Use mine;
        if (mine.now != current_) mine = {current_, mine.now, 0};
        if (mine.before && (mine.count += n) > SETTLED) {
            for (Evaluator* model : {normal_.get(), far_.get()})
                if (auto* shared = model == mine.before ? dynamic_cast<crew::Sharing*>(model) : nullptr) shared->leave();
            mine.before = nullptr;
        }
        current_->eval(in, n, out);
    }
    const char* name() const override { return current_->name(); }
    bool fatalOrder() const override { return current_->fatalOrder(); }
    void share(int threads) override {
        threads_ = threads;
        lend(current_); // （もう片方の分は、替える時に用意させる）
    }

private:
    // 全員で共有する覚えを用意させる。速さのためだけの物なので、メモリーが足りなければ無いまま続ける。
    void lend(Evaluator* model) {
        try {
            if (auto* shared = dynamic_cast<crew::Sharing*>(model)) shared->share(threads_);
        } catch (const std::bad_alloc&) {
        }
    }
};

// 考えるスレッドの優先度。使える論理コアが1つだけの PC で、1本で読む時は「ふつう」にする。席は、返しの読みのスレッドにも同じ物を付ける。
inline Priority priorityOf(const Config& config) {
#if defined(_WIN32)
    if (config.params.threads == 1 && config.threads == 1 && config.priority == Priority::BelowNormal) {
        DWORD_PTR allowed = 0, system = 0;
        if (GetProcessAffinityMask(GetCurrentProcess(), &allowed, &system) && allowed && !(allowed & (allowed - 1))) return Priority::Normal;
    }
#endif
    return config.priority;
}

class ThinkRoom {
public:
    explicit ThinkRoom(Config config) : config_(std::move(config)), placer_(std::make_shared<Placer>()) {
        static std::atomic<uint64_t> rooms{0};
        config_.priority = priorityOf(config_);
        placer_->owner = ++rooms, placer_->priority = config_.priority, placer_->cpus = config_.cpus, placer_->exactCpus = config_.exactCpus;
        config_.extra.deadline = 0;
        if (config_.farEvaluator || config_.loadFar) {
            models_ = std::make_shared<PairEvaluator>(config_);
            config_.evaluator = models_;
        }
        if (config_.params.threads > 1)
            placer_->yielding = true, evaluator_ = std::make_shared<PlacedEvaluator>(config_.evaluator, placer_);
        else if (config_.threads > 0)
            evaluator_ = std::make_shared<PoolEvaluator>(std::make_shared<PlacedEvaluator>(config_.evaluator, placer_), config_.threads);
        else
            evaluator_ = config_.evaluator;
        thread_ = Thread([this] { work(); });
    }
    ~ThinkRoom() {
        quit_ = true;
        wake();
        thread_.join();
        delete box_.exchange(nullptr);
    }
    ThinkRoom(const ThinkRoom&) = delete;
    ThinkRoom& operator=(const ThinkRoom&) = delete;

    // 次の post から使う種。呼ばない間は Config の params.seed。
    void seed(uint64_t value) { seed_ = value; }

    // 根を入れ替える。前の根の束が終わるのは待たない。戻り値：この根の番号（Answer::ticket）。
    uint64_t post(const Root& root, const Mark& mark, const View* ahead = nullptr) {
        auto job = std::make_unique<Job>();
        job->root = root;
        const World& w = root.world;
        if (w.seen && w.known > 0 && w.beyond) {
            // A posted job owns its snapshot until the reader releases it.
            if (!postedPairs_ || postedPairs_->size() != size_t(w.known) ||
                std::memcmp(postedPairs_->data(), w.seen, size_t(w.known) * sizeof(Pair)))
                postedPairs_ = std::make_shared<const std::vector<Pair>>(w.seen, w.seen + w.known);
            job->snapshot = postedPairs_;
            job->root.world.seen = job->snapshot->data();
        } else {
            if (w.seen && w.known > 0) job->pairs.assign(w.seen, w.seen + w.known);
            job->root.world.seen = job->pairs.data();
        }
        job->mark = mark, job->ticket = ++ticket_, job->epoch = epoch_.load(std::memory_order_relaxed);
        job->seed = seed_;
        if (ahead) job->ahead = std::make_unique<View>(*ahead);
        job->posted = Clock::now();
        if (havePosted_ && mark.samePlace(posted_) && observed_ != root.rivalNow) since_ = ticket_;
        observed_ = root.rivalNow;
        job->since = since_;
        posted_ = mark, havePosted_ = true;
        alive();
        delete box_.exchange(job.release()); // （まだ受け取られていない前の根は捨てる）
        urge(), raised_.store(true); // （上げるのが答えの後になっても、受け手が次の1試行か次の束で下げる）
        posts_.fetch_add(1, std::memory_order_relaxed);
        wake();
        return ticket_;
    }
    // 根は同じまま「まだ呼ばれている」と知らせる（毎フレーム呼んでよい）。
    void keep() {
        alive();
        if (raised_.load()) {
            urge(config_.params.threads > 1 && since_ == ticket_ && observed_ && box_.load());
            raised_.store(true);
        }
        if (resting_.load()) wake();
    }
    void stop() {
        stopped_ = true;
        urge(), raised_.store(true);
        wake();
    }
    void resume() {
        alive();
        stopped_ = false;
        if (box_.load()) urge(), raised_.store(true);
        wake();
    }
    // 局の切れ目：木・いまの根・控えを捨てる。
    void clear() {
        epoch_.fetch_add(1);
        havePosted_ = false;
        delete box_.exchange(nullptr, std::memory_order_acq_rel);
        wake();
    }

    // 待たずに控えを写す。None の時は out を変えない。
    Match latest(Answer& out) const {
        if (!havePosted_) return Match::None;
        Answer a;
        if (!read(a) || a.ticket < since_ || a.epoch != epoch_.load(std::memory_order_relaxed) ||
            !a.mark.samePlace(posted_)) return Match::None;
        out = a;
        return a.ticket == ticket_ ? Match::Current : Match::Same;
    }

    // 考えるスレッドが休んでいるか（stop の後、これが真になれば葉の計算は動いていない）。
    bool idle() const { return failed_.load() || (idle_.load() && seen_.load() == signal_.load()); }
    // 考えるスレッドが始められなかった、または続けられなくなった（ゲーム操作の側は落とさない）。
    bool failed() const { return failed_.load(); }
    // 先の組を見る重みを渡せなかったので、その根は読んでいない（呼ぶ側は、先の組を見せない根を渡し直す）。askFar で消える。
    bool farMissing() const { return farMissing_.load(std::memory_order_relaxed) > retryAfter_; }
    void askFar() { retryAfter_ = ticket_; } // （前の局の根の分は、この後に失敗が分かっても数えない）
    bool waitIdle(int millis) const {
        for (const auto until = Clock::now() + std::chrono::milliseconds(millis); !idle();) {
            if (Clock::now() >= until) return false;
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        return true;
    }
    Counts counts() const {
        // （休んでいる途中なら、今までの分も。合計を先に読む：考える側は、印を0にしてから合計に足すので、同じ休みを2回数えない）
        const int64_t rested = restNanos_.load(), since = restSince_.load();
        return {posts_.load(), taken_.load(), batches_.load(), trials_.load(), errors_.load(), clears_.load(), rests_.load(), placer_->placed.load(), placer_->failed.load(),
                uint64_t(rested + (since ? std::max<int64_t>(0, nanos(Clock::now()) - since) : 0)) / 1000, kept_.load()};
    }

private:
    using Clock = std::chrono::steady_clock;
    struct Job {
        std::vector<Pair> pairs;
        std::shared_ptr<const std::vector<Pair>> snapshot;
        Root root;
        std::unique_ptr<View> ahead;
        Mark mark;
        uint64_t ticket = 0, seed = 0;
        uint64_t since = 0;
        bool changed = false;
        uint32_t epoch = 0;
        Clock::time_point posted;
    };
    // b の根は、a の根から時刻が進んだだけか（間に何も起きず、見えている事も同じ）。真なら、a の根で読んでいる木は、そのまま b の木でもある。
    // どちらかの席が組を操作している間は、時刻が進むだけでも置ける手の時刻や相手の割合が変わるので、いつも偽。
    static bool sameRoot(const Job& a, const Job& b, bool air = false) {
        const World &x = a.root.world, &y = b.root.world;
        if (a.seed != b.seed || a.epoch != b.epoch || a.root.seat != b.root.seat || x.setup != y.setup || x.known != y.known || x.beyond != y.beyond || x.order[0] != y.order[0] ||
            x.order[1] != y.order[1] || x.held != y.held || x.loose != y.loose || y.d.frame < x.d.frame || y.d.state != x.d.state || x.d.nextGarbageOrder != y.d.nextGarbageOrder || x.d.columns != y.d.columns)
            return false;
        const int other = 1 - a.root.seat;
        if (air && (x.d.frame != y.d.frame || x.knownOrder != y.knownOrder || a.root.past || b.root.past ||
                    a.root.rivalKnown != b.root.rivalKnown || a.root.rivalInAir != b.root.rivalInAir ||
                    a.root.rivalBehind != b.root.rivalBehind || (!a.root.rivalNow && !b.root.rivalNow) ||
                    a.root.rivalDelay != b.root.rivalDelay || a.root.rivalPairs != b.root.rivalPairs ||
                    y.d.player[other].phase != ai::DuelPhase::Control ||
                    (a.root.rivalKnown && a.root.rivalInAir &&
                     viewKey(a.root.rivalView) != viewKey(b.root.rivalView))))
            return false;
        if (x.farShown != y.farShown || env::unseen(x, other) || env::unseen(y, other)) return false;
        if (!a.snapshot || a.snapshot != b.snapshot) {
            const auto& left = a.snapshot ? *a.snapshot : a.pairs;
            const auto& right = b.snapshot ? *b.snapshot : b.pairs;
            if (!std::equal(left.begin(), left.end(), right.begin(), right.end(), ai::samePair)) return false;
        }
        const auto points = [](const Scoring& p, const Scoring& q) { return p.score == q.score && p.pool == q.pool && p.allClear == q.allClear; };
        const auto chains = [](const ChainState& p, const ChainState& q) {
            return p.chains == q.chains && p.held == q.held && p.lastWave == q.lastWave && p.lastFrames == q.lastFrames && p.confirmAt == q.confirmAt;
        };
        const auto flights = [](const auto& p, const auto& q, int n) { return std::equal(p.begin(), p.begin() + n, q.begin(), [](const Flight& f, const Flight& g) { return f.at == g.at && f.amount == g.amount; }); };
        for (int i = 0; i < 2; ++i) {
            const ai::DuelPlayer &p = x.d.player[i], &q = y.d.player[i];
            if ((!air && p.phase == ai::DuelPhase::Control) || p.phase != q.phase || p.at != q.at ||
                p.spawnFrame != q.spawnFrame || p.lockFrame != q.lockFrame || p.nextPair != q.nextPair ||
                p.moves != q.moves || p.dropped != q.dropped || p.settleFrame != q.settleFrame || p.confirmFrame != q.confirmFrame || !(p.field == q.field) || !points(p.scoring, q.scoring) ||
                !chains(p.chain, q.chain))
                return false;
            const Incoming &f = p.incoming, &g = q.incoming;
            if (f.pending != g.pending || f.confirmed != g.confirmed || f.flyCount != g.flyCount || f.airCount != g.airCount || f.ownCount != g.ownCount || f.owed != g.owed ||
                f.chainDone != g.chainDone || f.confirmAt != g.confirmAt || !flights(f.fly, g.fly, f.flyCount) || !flights(f.air, g.air, f.airCount) || !flights(f.own, g.own, f.ownCount))
                return false;
            const Before &c = x.before[i], &d = y.before[i];
            if (c.on != d.on || (c.on && (!(c.field == d.field) || !points(c.scoring, d.scoring) || !chains(c.chain, d.chain) || c.moves != d.moves || c.spawn != d.spawn || c.lock != d.lock || c.id != d.id)))
                return false;
        }
        return true;
    }
    static constexpr int LONG_BATCH = 4096;
    // Keep the owner at normal priority for the team's first trials at a new root.
    static constexpr int FIRM = 64;
    static constexpr size_t WORDS = sizeof(Answer) / 8;
    struct Slot {
        std::atomic<uint64_t> seq{0}; // 奇数：書いている途中。0：まだ何も無い
        std::atomic<uint64_t> word[WORDS]{};
    };

    static int64_t nanos(Clock::time_point t) { return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count(); }
    void alive() { alive_.store(nanos(Clock::now())); }
    // A rival update still pending at the next keep gets a boost until its first publication.
    template <class Handle> void urgent(Handle thread, bool up, bool delayed = false) {
#if defined(_WIN32)
        const int level = delayed && config_.priority == Priority::BelowNormal ?
                          THREAD_PRIORITY_ABOVE_NORMAL : THREAD_PRIORITY_NORMAL;
        if (config_.priority < Priority::Normal) SetThreadPriority(thread, up ? level : placer_->levelOf(false));
#else
        (void)thread, (void)up, (void)delayed;
#endif
    }
    // 渡す側から：受け手と、受け手が待っている手伝いを、普通の優先度まで上げる。根を渡した時と、その最初の答えが出るまでの間、keep のたびに呼ぶ。
    // 1回では足りない：答えの後に自分を下げる所だった受け手は、上げられた後で自分を下げる事がある。芯が埋まっていると、そのまま、箱を見直す番も来ない
    // （答えが何秒も止まった）。手伝いが下げた優先度のままで、受け手がその手伝いの持つ錠や、止まるのを待って眠っている時も同じ。
    void urge(bool delayed = false) {
        urgent(thread_.native_handle(), true, delayed);
        if (blocked_.load()) lifted_.store(true), placer_->liftAll(true), lifted_.store(true); // （受け手が下げた後に上げ終わる事もあるので、印は後にも付ける。calm で戻す）
    }
    void calm() { // 持ち主が、答えを書いた後と休む前に呼ぶ。次の根が箱にある間は上げたまま
#if defined(_WIN32)
        if (box_.load() && !stopped_.load()) return;
        if (lifted_.load()) lifted_.store(false), placer_->liftAll(false);
        if (!raised_.load()) return;
        raised_.store(false), urgent(GetCurrentThread(), false);
        if (box_.load() && !stopped_.load()) raised_.store(true), urgent(GetCurrentThread(), true);
#endif
    }
    void wake() {
        signal_.fetch_add(1);
        signal_.notify_all();
        alarm_.ring(); // （手伝いの1本を待って眠っている時）
    }
    // 持ち主が、いまの根を読み続けるより先にする用が来ているか。
    bool called() const { return box_.load() || quit_.load() || stopped_.load() || epoch_.load() != epochNow_.load(); }

    void write(const Answer& a) {
        const uint32_t i = (front_.load(std::memory_order_relaxed) + 1) & 1;
        Slot& s = slot_[i];
        const uint64_t seq = s.seq.load(std::memory_order_relaxed);
        s.seq.store(seq + 1, std::memory_order_relaxed);
        uint64_t raw[WORDS];
        std::memcpy(raw, &a, sizeof a);
        for (size_t k = 0; k < WORDS; ++k) s.word[k].store(raw[k], std::memory_order_release);
        s.seq.store(seq + 2, std::memory_order_release);
        front_.store(i, std::memory_order_release);
    }
    bool read(Answer& a) const {
        for (int attempt = 0; attempt < 8; ++attempt) {
            const Slot& s = slot_[front_.load(std::memory_order_acquire)];
            const uint64_t seq = s.seq.load(std::memory_order_acquire);
            if (!seq) return false;
            if (seq & 1) continue;
            uint64_t raw[WORDS];
            for (size_t k = 0; k < WORDS; ++k) raw[k] = s.word[k].load(std::memory_order_acquire);
            if (s.seq.load(std::memory_order_relaxed) != seq) continue;
            std::memcpy(&a, raw, sizeof a);
            return true;
        }
        return false;
    }

    // この根を読む重みに替える（違う重みで育てた木は消す）。偽：その重みが無い。
    template <class Impl> bool modelFor(Search& search, Impl& m, const Job& job) {
        using Choice = PairEvaluator::Choice;
        const Choice got = models_ ? models_->select(job.root.world.farShown) : Choice::Same;
        if (got == Choice::Changed) {
            search.clear();
            if (config_.farTableBits) {
                const int bits = job.root.world.farShown ? config_.farTableBits : config_.params.tableBits;
                if (bits != m.tableBits) {
                    try {
                        m.table.resize(bits);
                        search.params.tableBits = m.tableBits = bits;
                    } catch (const std::bad_alloc&) {
                        // Keep reading with the cleared table.
                    }
                }
            }
        }
        if (got == Choice::Missing) farMissing_.store(job.ticket, std::memory_order_relaxed);
        return got != Choice::Missing;
    }

    // いまの根の控えを作って書く。
    template <class Impl> void publish(Impl& m, const Job& job, Answer& a, uint32_t flags) {
        a.ticket = job.ticket, a.mark = job.mark, a.epoch = job.epoch, a.flags = flags;
        a.errors = uint32_t(errors_.load(std::memory_order_relaxed));
        if (m.own >= 0) {
            const auto n = m.peek(m.own); // （何本かで読む時は、ほかの本が走ったまま写すので、試行の数も写した節から出す）
            if (config_.params.threads > 1) a.trials = n.visits - a.carried;
            a.id = Impl::pick(n, m.extra, m.rootLift, m.rootPromise, m.rootOver); // （上乗せの3つは、この持ち主の1本だけが書く）
            a.value = n.lost ? 0.0f : float(n.mean());
            a.legal = n.legal;
            const uint32_t open = n.open ? n.open : n.legal;
            a.count = 0;
            for (int id = 0; id < PLACEMENTS; ++id)
                if ((open >> id & 1) || id == a.id)
                    a.move[a.count++] = {id, n.n[id], n.n[id] ? float(n.w[id] / n.n[id]) : 0.0f, n.prior[id], float(Impl::extraPoint(n, m.extra, id, m.rootLift, m.rootPromise, m.rootOver))};
            std::sort(a.move, a.move + a.count, [&](const RankedMove& x, const RankedMove& y) {
                if ((x.id == a.id) != (y.id == a.id)) return x.id == a.id;
                if (x.visits != y.visits) return x.visits > y.visits;
                if (x.q != y.q) return x.q > y.q;
                if (x.prior != y.prior) return x.prior > y.prior;
                return x.id < y.id;
            });
        }
        a.madeNanos = nanos(Clock::now());
        write(a);
    }

    void work() {
        try { // （置き場の並びの確保も失敗し得るので、始めから中に入れる）
            placer_->apply();
#if defined(_WIN32)
            if (box_.load()) raised_.store(true), urgent(GetCurrentThread(), true); // （始まる前に根が来ていた時。apply が普段の優先度へ下げている）
#endif
            tree::extra = config_.extra; // （Search は、作るスレッドのこの値を読む）
            SearchParams params = config_.params;
            if (config_.testBeforeSearch) config_.testBeforeSearch();
            Search search(*evaluator_, params); // （木の表の確保。失敗し得る）
            detail::enterLoop(detail::ImplTag{}, *this, search, params);
        } catch (...) {
            errors_.fetch_add(1, std::memory_order_relaxed);
            failed_.store(true);
        }
    }

public:
    // （detail::enterLoop が呼ぶ。外からは呼ばない）
    template <class Impl> void loop(Search& search, Impl& m, const SearchParams& params) {
        std::unique_ptr<Job> job;
        Answer answer;
        uint32_t epoch = 0;
        bool prepared = false, finished = false;
        int done = 0, tries = 0, firm = FIRM;
        const size_t batch = size_t(std::max(1, params.batch));
        if (params.threads > 1) {
            m.urge = [this](std::vector<Thread>& helpers, bool up) { blocked_.store(up), placer_->lift(helpers, up); };
            m.born = [this] {
                try {
                    placer_->apply();
                } catch (...) { // （置き場の並びの確保に失敗。希望が付かないだけ）
                }
            }; // （最初の評価の時まで待つと、止めるために上げてもらった後で、自分を下げてしまう）
        }
        const std::function<void(bool)> hurry = [this, &m](bool up) {
            if (!m.team) return;
            blocked_.store(up);
            if (up && raised_.load()) placer_->lift(m.team->threads, true); // （次の根を待たせている間は、普通の優先度まで）
            else placer_->level(m.team->threads, up);
        };
        bool gaveUp = false; // 用が来て、手伝いを待つのをやめた（読み終わりではない）
        giveUp_ = [&m, &gaveUp] {
            if (m.team) m.team->hurry.store(true, std::memory_order_release);
            gaveUp = true;
        };
        const struct Hook {
            Hook(const std::function<void(bool)>* f, crew::Alarm* a) { crew::whileWaiting = f, crew::alarm = a; }
            ~Hook() { crew::whileWaiting = nullptr, crew::alarm = nullptr; }
        } hook(params.threads > 1 ? &hurry : nullptr, params.threads > 1 ? &alarm_ : nullptr);
        const auto settle = [&] { // 何本かで読む時：全員を止め、まだ数えていない試行を数に入れる
            if (params.threads < 2 || !prepared || finished) return;
            m.halt(true);
            trials_.fetch_add(uint64_t(m.finished() - done), std::memory_order_relaxed), done = int(m.finished());
        };
        const auto rest = [&](uint32_t signal) {
            settle(), calm();
            if (m.extra.guide) m.extra.guide->rest();
            seen_.store(signal);
            const int64_t from = nanos(Clock::now());
            restSince_.store(from);
            idle_.store(true);
            signal_.wait(signal);
            idle_.store(false);
            const int64_t slept = nanos(Clock::now()) - from;
            restSince_.store(0);
            restNanos_.fetch_add(slept);
        };
        const auto drop = [&] {
            settle();
            m.leave();
            if (m.dropError()) search.clear(), errors_.fetch_add(1, std::memory_order_relaxed); // 手伝いの失敗が、次の根や時間切れと重なった時
            job.reset();
            prepared = finished = false;
            done = tries = 0;
        };
        for (;;) {
            // signal を先に読んでから quit を見る（逆だと、間にデストラクタが入った時に起こされず、join が戻らない）。
            const uint32_t signal = signal_.load();
            if (quit_) break;
            if (config_.testInLoop) config_.testInLoop();
            if (stopped_) {
                rest(signal);
                continue;
            }
            std::unique_ptr<Job> fresh(box_.exchange(nullptr, std::memory_order_acq_rel));
            const uint32_t now = fresh ? fresh->epoch : epoch_.load();
            if (now != epoch) {
                drop();
                search.clear();
                if (m.extra.guide) m.extra.guide->generation(now);
                epoch = now, epochNow_.store(now);
                clears_.fetch_add(1, std::memory_order_relaxed);
            }
            // 時刻が進んだだけの根：手伝いを止めずに、番号と先読みの姿だけを替えて読み続ける（盤の置き場は、読んでいる方の物を使い続ける）。
            const bool active = fresh && params.threads > 1 && job && prepared && !finished && !tries;
            const bool air = active && m.extra.slack && m.rival >= 0 && sameRoot(*job, *fresh, true);
            if (active && (air || sameRoot(*job, *fresh))) {
                if (air && job->since != fresh->since) {
                    answer.carried = m.revise(fresh->root.rivalNow, fresh->root.rivalPairs);
                    job->root.rivalNow = fresh->root.rivalNow;
                }
                job->since = fresh->since;
                job->ticket = fresh->ticket, job->mark = fresh->mark, job->posted = fresh->posted;
                const std::unique_ptr<View> ahead = std::move(fresh->ahead);
                fresh.reset();
                taken_.fetch_add(1, std::memory_order_relaxed), kept_.fetch_add(1, std::memory_order_relaxed);
                try {
                    publish(m, *job, answer, answer.flags);
                    if (ahead && m.extra.guide) m.extra.guide->early(*ahead);
                } catch (...) {
                    errors_.fetch_add(1, std::memory_order_relaxed);
                }
                if (!air || m.own < 0 || answer.trials >= firm) calm();
#ifdef _WIN32
                else if (raised_.load()) urgent(GetCurrentThread(), true);
#endif
            }
            if (fresh) {
                // Give the next root more time at normal priority if the last search never got past its first batch.
                const bool stalled = config_.extendAfterStall && job && prepared && !finished && done <= FIRM &&
                                     fresh->posted - job->posted >= std::chrono::milliseconds(8);
                firm = stalled ? 96 : FIRM;
                const bool changed = job && job->since != fresh->since && job->mark.samePlace(fresh->mark);
                drop();
                job = std::move(fresh);
                job->changed = changed;
                if (job->seed != search.params.seed) { // 前の種で育てた木は、引き直しの並びが合わない
                    search.clear();
                    search.params.seed = job->seed;
                }
                answer = Answer{};
                taken_.fetch_add(1, std::memory_order_relaxed);
            }
            if (!job || finished) {
                rest(signal);
                continue;
            }
            if (config_.idleMillis > 0 && nanos(Clock::now()) - alive_.load() > int64_t(config_.idleMillis) * 1000000) {
                resting_.store(true);
                rests_.fetch_add(1, std::memory_order_relaxed);
                // （keep・post は alive を先に書いてから resting を読むので、ここで読み直せば起こし忘れが無い）
                if (nanos(Clock::now()) - alive_.load() > int64_t(config_.idleMillis) * 1000000) rest(signal);
                resting_.store(false);
                continue;
            }
            try {
                const bool late = config_.deadlineMillis > 0 && Clock::now() >= job->posted + std::chrono::microseconds(int64_t(config_.deadlineMillis * 1000));
                if (!prepared && !modelFor(search, m, *job)) {
                    finished = true;
                    publish(m, *job, answer, FINISHED | ERRORED);
                    calm();
                } else if (!prepared) { // 根を受ける（Search::decide の始めと同じ）
                    m.count = Decision{};
                    const bool playing = m.prepare(job->root, search.params, job->changed);
                    prepared = true;
                    answer.carried = 0;
                    done = 0;
                    if (!playing) finished = true;
                    else if (m.own >= 0) {
                        ++m.turnNo;
                        answer.carried = m.table[m.own].visits;
                        finished = m.table[m.own].lost;
                    }
                    finished = finished || config_.cap <= 0 || late;
                    answer.trials = 0;
                    publish(m, *job, answer, (tries ? ERRORED : 0u) | (m.own < 0 ? THINK_ONLY : 0u) | (finished ? FINISHED : 0u) | (playing ? 0u : ROUND_OVER));
                    if (finished || m.own < 0 || done >= firm) calm();
#ifdef _WIN32
                    else if (job->changed && raised_.load()) urgent(GetCurrentThread(), true);
#endif
                    if (const std::unique_ptr<View> ahead = std::move(job->ahead); ahead && playing && m.extra.guide) {
                        try { // （先読みの失敗で、いまの根はやり直さない。数えるだけ）
                            m.extra.guide->early(*ahead);
                        } catch (...) {
                            errors_.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                } else if (late) {
                    settle();
                    finished = true, answer.trials = done;
                    const bool broken = m.dropError(); // 締め切りと重なった、手伝いの失敗：答えに印を付け、木は消す
                    if (broken) errors_.fetch_add(1, std::memory_order_relaxed); // （書く控えの失敗の数にも入るように、先に数える）
                    publish(m, *job, answer, (answer.flags | FINISHED | (broken ? ERRORED : 0u)));
                    if (broken) m.leave(), search.clear();
                } else if (search.params.threads > 1) { // 全員で読み続けたまま、1試行ごとに控えを書く
                    const bool more = m.drive(search.params, config_.cap - done);
                    finished = !std::exchange(gaveUp, false) && !more;
                    const int all = int(m.finished());
                    batches_.fetch_add(1, std::memory_order_relaxed);
                    trials_.fetch_add(uint64_t(all - done), std::memory_order_relaxed);
                    answer.trials = done = all;
                    publish(m, *job, answer, (tries ? ERRORED : 0u) | (m.own < 0 ? THINK_ONLY : 0u) | (finished ? FINISHED : 0u));
                    if (finished || m.own < 0 || answer.trials >= firm) calm();
                } else { // 束を1つ（Search::Impl::run の1周と同じ）
                    const SearchParams& p = search.params;
                    if (m.stale() && m.own >= 0 && !p.noise) m.guideRoot();
                    int here = 0;
                    // （全部の試行が局の終わりまで行く根では、葉が溜まらない。その時も、次の根を見に戻る）
                    while (done + here < config_.cap && here < LONG_BATCH && m.feats.size() < batch) {
                        if (m.descend(p, m.serial) == Impl::Went::Collided) break;
                        ++m.serial, ++here;
                    }
                    m.flush();
                    done += here;
                    finished = done >= config_.cap || !here;
                    answer.trials = done;
                    batches_.fetch_add(1, std::memory_order_relaxed);
                    trials_.fetch_add(uint64_t(here), std::memory_order_relaxed);
                    publish(m, *job, answer, (tries ? ERRORED : 0u) | (m.own < 0 ? THINK_ONLY : 0u) | (finished ? FINISHED : 0u));
                    calm();
                }
                if (finished) m.leave();
            } catch (...) {
                bool lacks = false; // 先の組を見る重みの置き場が取れない：重みが無い時と同じに、先の組を見せない根を待つ
                try {
                    throw;
                } catch (const std::bad_alloc&) {
                    lacks = models_ && job->root.world.farShown;
                } catch (...) {
                }
                // 控えに印を付け、木を消して続ける（同じ根は2回までやり直し、だめなら次の根を待つ）。
                settle(), m.halt(), m.abandon();
                m.leave();
                search.clear();
                if (lacks) farMissing_.store(job->ticket, std::memory_order_relaxed); // （番号は1から）
                else errors_.fetch_add(1, std::memory_order_relaxed);
                prepared = false;
                done = 0;
                finished = ++tries > 2 || lacks;
                Answer marked = answer; // （この根の前の控えがあれば、手は残す）
                marked.ticket = job->ticket, marked.mark = job->mark, marked.epoch = job->epoch;
                marked.flags |= ERRORED | (finished ? FINISHED : 0u);
                marked.errors = uint32_t(errors_.load(std::memory_order_relaxed));
                marked.madeNanos = nanos(Clock::now());
                write(marked);
                calm();
            }
        }
        m.leave();
    }

private:
    Config config_;
    std::shared_ptr<Placer> placer_;
    std::shared_ptr<PairEvaluator> models_;
    std::shared_ptr<Evaluator> evaluator_;

    // 操作スレッドだけが触る
    uint64_t ticket_ = 0, seed_ = config_.params.seed, retryAfter_ = 0; // retryAfter_：askFar の時の、最後の根の番号
    std::shared_ptr<const std::vector<Pair>> postedPairs_;
    Mark posted_;
    uint64_t since_ = 0;
    std::optional<RivalNow> observed_;
    bool havePosted_ = false;

    std::atomic<Job*> box_{nullptr};
    std::atomic<uint32_t> signal_{0}, seen_{0}, epoch_{0}, epochNow_{0}; // epochNow_：持ち主がいま考えている局の切れ目
    std::atomic<int64_t> alive_{0}, restNanos_{0}, restSince_{0};
    std::atomic<bool> quit_{false}, stopped_{false}, idle_{false}, resting_{false}, failed_{false};
    std::function<void()> giveUp_; // ぶつかって待っている試行をやめる（持ち主だけが入れて、呼ぶ）
    crew::Alarm alarm_{[this] { return called() && (giveUp_(), true); }}; // 持ち主が手伝いを待って眠っている間も、次の根などで起こす
    std::atomic<bool> raised_{false}; // 受け取る1本の優先度を上げてある（urgent・calm）
    std::atomic<bool> blocked_{false}, lifted_{false}; // 受け取る1本が、手伝いを待っている。渡す側が、手伝いの優先度を上げた
    std::atomic<uint64_t> farMissing_{0}; // 先の組を見る重みを渡せなかった、最後の根の番号（0：無い）
    std::atomic<uint32_t> front_{0};
    Slot slot_[2];
    std::atomic<uint64_t> posts_{0}, taken_{0}, batches_{0}, trials_{0}, errors_{0}, clears_{0}, rests_{0}, kept_{0};
    Thread thread_;
};

namespace detail {
template <auto M> struct Expose {
    friend void enterLoop(ImplTag, ThinkRoom& room, Search& search, const SearchParams& params) { room.loop(search, *(search.*M), params); }
};
template struct Expose<&Search::impl>;
} // namespace detail

} // namespace juraic::net::room
