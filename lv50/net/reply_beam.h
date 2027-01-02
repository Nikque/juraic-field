#pragma once
// 返しのビーム：向かって来る攻めが降るまでに撃てる、一番多い個数を、手ごと・組の見本ごとに数える（net/beam.h が使う）。
//
// 盤の評価・幅・深さ・見えない組の見本は、Lv39Ex のビーム（ai/build.h）と同じ。違うのは時刻の数え方（net/reply.h の Race）で、
//   ・どの組も、道の表の時刻で置く。間に合うかは、攻めが降ったかで判じる。
//   ・同じ盤へ来る道は1つにまとめるが、来方（組の出るフレーム・端数の点・帳簿と、そう来られる始めの手）は別々に持つ（Arrival）。
//     1つの盤を先まで読んだ答えが、その盤へ来た全部の手に付く。
// 攻めが降った先は読まない。
//
// 来方の減らし方（同じ盤・同じ始めの手の、来方 x があれば y が要らない時）。x と y から同じ手の並びを続けた時の、作った個数の和で比べる：
//   1. 中身が同じ（フレーム・端数・個数・帳簿・全消しの権利）。帳簿は、中身が同じなら同じ番号になる（Race の State）。
//   2. x の方が早い（か同じで）、端数も多い（か同じ）。y のフレームまで何もしなければ帳簿も y と同じで、x の後に撃てる連鎖が全部終わるまで
//      レートが変わらない（Race::lowest）。同じレートでは、作る個数の和は floor((端数 + 点の和) ／ レート) なので、x が y を下回らない。
//   3. フレームも帳簿も同じで、端数が D 多い。レートが途中で R1 から R2 まで下がり得ても、D >= (R1 − R2) × floor((D + R2 − 1) ／ R2) なら、
//      x が下回らない（poolLead）。（i 番目のレート Ri の間が終わった時の、作った個数の和の差を Ai、残る端数の差を r とすると、
//      D = Σ(Ri − Ri+1)Ai + Rj Aj + r、|r| <= Rj − 1。そこまで Ai >= 0 なら Ai <= (D + Ri − 1) ／ Ri で、Aj <= −1 になるには
//      D <= (R1 − Rj) × max Ai − 1 が要る。）D = 0 はいつも成り立つ。
//   早い方が遅いレートに間に合わない事があるので、x の後にレートが変わり得る時は、フレームの違う2つに優劣を付けない。y の後にだけ変わり得る時は、
//   y を落とす：x の後の見込み（どの組も一番長い道で置き、駒が全部消える）は本当に使う時間よりずっと長いので、y の遅れはその余りに収まる
//   （これだけは見込みで、証明ではない）。
//   need に届いた並びはそこで終わるので、先に届く方を良しとする。need 以上の個数は、続けて撃てた並びより少なく出る事がある。
//   ただし need より上（enough）まで個数を比べる時（かつ残り2手以上ある時）は、端数の少ない方が need - 1 で止まらずに次の手で上回り得るため、
//   端数の違う来方を残す。
// それでも1つの盤に ARRIVALS より多く残る時は、同じ層の盤どうしで分け合う余り（SPARE）を使って残す。同じ組やぞろ目が長く続く列で起きる事が
// ある。余りも尽きたら、答えに効きにくい物から落とす（thin）。
#include "ai/build.h"
#include "net/reply.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace juraic::net::reply {

// 読みで残した盤の控え：局の index 番目の組を置いた後の盤の鍵。次の根の読みは、控えにある盤を、幅の外でも残す（Beam::held）。
// （enough に届いた手の先は、読まないので控えに無い。その手を打った後は、引き継がずに読む）
// 控えは残す盤を選ぶだけで、時刻・個数・間に合うかは、いつもその根から数え直す。だから、見込みと違う根になっても、答えは正しい。
class Kept {
public:
    static constexpr size_t MOST = 1 << 16; // 1つの組の後の、盤の数の上限（これより後の盤は控えない）
    explicit Kept(int from = 0) : first(from) {}
    int first; // 根の組の番号
    uint32_t epoch = 0;
    void resume(int from, uint32_t generation) {
        if (generation != epoch || from < first) begin(from);
        epoch = generation;
    }
    // 空にして、根の組の番号を替える。置き場は残す。
    void begin(int from) {
        first = from;
        for (Set& s : sets_)
            if (s.count) std::fill(s.slots.begin(), s.slots.end(), 0), s.count = 0;
    }
    void add(int index, uint64_t key) {
        const size_t at = size_t(index - first);
        if (at >= sets_.size()) sets_.resize(at + 1);
        Set& s = sets_[at];
        if (s.count >= MOST) return;
        if (s.slots.size() < (s.count + 1) * 2) {
            RoomyVector<uint64_t> old(std::max<size_t>(1024, s.slots.size() * 2), 0);
            old.swap(s.slots), s.count = 0;
            for (const uint64_t k : old) if (k) put(s, k);
        }
        put(s, key | 1);
    }
    bool has(int index, uint64_t key) const {
        const size_t at = size_t(index - first);
        if (index < first || at >= sets_.size() || !sets_[at].count) return false;
        const RoomyVector<uint64_t>& s = sets_[at].slots;
        const size_t mask = s.size() - 1;
        for (size_t i = size_t(key >> 20) & mask; s[i]; i = (i + 1) & mask)
            if (s[i] == (key | 1)) return true;
        return false;
    }
    void add(const Kept& o) {
        for (size_t k = 0; k < o.sets_.size(); ++k)
            for (const uint64_t key : o.sets_[k].slots)
                if (key && o.first + int(k) >= first) add(o.first + int(k), key);
    }
    bool any(int index) const { return index >= first && size_t(index - first) < sets_.size() && sets_[size_t(index - first)].count; }

private:
    struct Set {
        RoomyVector<uint64_t> slots; // （大きさは2の累乗、0は空）
        size_t count = 0;
    };
    static void put(Set& s, uint64_t key) {
        const size_t mask = s.slots.size() - 1;
        size_t i = size_t(key >> 20) & mask;
        for (; s.slots[i]; i = (i + 1) & mask)
            if (s.slots[i] == key) return;
        s.slots[i] = key, ++s.count;
    }
    std::vector<Set> sets_;
};

// 盤の値の控え：先まで見えている組の間は、おじゃまの列だけが違う見本どうし（と、続きの読み）で、同じ盤が何度も出る。
// 値は盤と設定だけで決まるので、どのスレッドがいつ入れても答えは変わらない（2語を別々に書くので、食い違った物は無いのと同じに扱う）。
class Values {
public:
    static Key keyOf(const GameField& g) {
        env::KeyMixer m;
        uint64_t top = 0;
        for (const FieldBits& plane : g.f.plane) m.add(plane.low()), m.add(plane.high());
        for (const Cell c : g.row14) top = top << 3 | c;
        m.add(top);
        return m.done();
    }
    Values(const Rules& rules, const Timing& timing, const ai::Params& p)
        : slots_(std::make_unique<Slot[]>(SLOTS)), rules_(rules), timing_(timing), params_(p) {}
    bool matches(const Rules& r, const Timing& t, const ai::Params& p) const { return r == rules_ && t == timing_ && p == params_; }
    bool find(const Key& k, int& value) const {
        const Slot& s = slots_[size_t(k.b) & (SLOTS - 1)];
        const uint64_t data = s.data.load(std::memory_order_relaxed);
        if ((s.mark.load(std::memory_order_relaxed) ^ data) != k.a || (data ^ k.b) >> 32) return false;
        return value = int(uint32_t(data)), true;
    }
    void put(const Key& k, int value) {
        Slot& s = slots_[size_t(k.b) & (SLOTS - 1)];
        const uint64_t data = k.b >> 32 << 32 | uint32_t(value);
        s.data.store(data, std::memory_order_relaxed), s.mark.store(k.a ^ data, std::memory_order_relaxed);
    }

private:
    static constexpr size_t SLOTS = size_t(1) << 17; // 2MB
    struct Slot {
        std::atomic<uint64_t> mark{0}, data{0};
    };
    std::unique_ptr<Slot[]> slots_;
    Rules rules_;
    Timing timing_;
    ai::Params params_;
};

// 盤の値の控えを、初めの読みと続きの読みで1つにする。読んでいる間に返したり、別の設定の物に替えたりしても、読んでいる側は、終わるまで元の物を使う。
class ValueStore {
public:
    std::shared_ptr<Values> open(const Rules& rules, const Timing& timing, ai::Params p) {
        p.beamWidth = p.beamDepth = p.beamQueues = p.beamThirdMax = 0, p.reachClearHeld = false;
        const Raised up; // （錠を持つ間は、優先度を下げない）
        std::lock_guard<std::mutex> g(lock_);
        if (!current_ || !current_->matches(rules, timing, p)) current_ = std::make_shared<Values>(rules, timing, p);
        return current_;
    }
    void release() {
        std::lock_guard<std::mutex> g(lock_);
        current_.reset();
    }
private:
    std::mutex lock_;
    std::shared_ptr<Values> current_;
};

struct Deals {
    int queues = 0;
    std::vector<Pair> pairs;
    Pair at(int q, int n) const { return pairs[size_t(n) * size_t(queues) + size_t(q)]; }
};

// Draw without replacement. Only expose the requested prefix to the sampler.
inline Deals dealsOf(const View& v, const Pair* known, int knownCount, int queues, int count) {
    const Rules& rules = v.setup->rules;
    Tsumo cycle;
    int used[8]{}, size = 0;
    uint64_t seed = 0;
    const auto add = [&](Cell c) {
        if (size == 2 * TSUMO_PAIRS) return;
        cycle.piece[size_t(size++)] = c;
        ++used[c];
        seed = splitmix64(seed) ^ uint64_t(c);
    };
    for (int k = 0; k < v.past; ++k) {
        const auto x = v.dealt[size_t(k)];
        add(Cell(x >> 3)), add(Cell(x & 7));
    }
    for (int k = 0; k < knownCount; ++k) add(known[k].axis), add(known[k].child);
    const int head = rules.correctedPieces();
    int end = size;
    for (int i = 0; i < 4; ++i) {
        const Cell c = rules.palette[size_t(i)];
        for (int j = used[c]; j < TSUMO_PAIRS / 2 && end < 2 * TSUMO_PAIRS; ++j)
            cycle.piece[size_t(end++)] = c;
    }
    Deals d;
    d.queues = queues;
    d.pairs.resize(size_t(count) * size_t(queues));
    Rng rng(splitmix64(seed), 0x6465616C73);
    const int first = std::max(0, v.pub.player[v.seat].nextPair - 1) + knownCount;
    for (int q = 0; q < queues; ++q) {
        Tsumo t = cycle;
        const int take = std::min(end - size, 2 * count);
        rng.partialShuffle(t.piece.data() + size, size_t(end - size), size_t(size < head ? end - size : take));
        if (size < head) {
            bool kept[8]{};
            int colors = 0, from = head;
            for (int i = 0; i < head; ++i) {
                Cell& c = t.piece[size_t(i)];
                if (kept[c]) continue;
                if (colors < 3) kept[c] = true, ++colors;
                else {
                    while (from < end && !kept[t.piece[size_t(from)]]) ++from;
                    if (from < end) std::swap(c, t.piece[size_t(from++)]);
                }
            }
        }
        for (int k = 0; k < count; ++k) d.pairs[size_t(k * queues + q)] = t.pair(first + k);
    }
    return d;
}

class Beam {
public:
    explicit Beam(std::shared_ptr<ValueStore> values = std::make_shared<ValueStore>()) : values_(std::move(values)) {}
    static constexpr int ARRIVALS = 256; // 1つの盤に残す来方の数（始めの手の数より多い事）
    static constexpr int SPARE = 8192; // それより多く要る盤が、1つの層で合わせて使える数
    // 試験用：everyArrival は、来方に優劣を付けず（中身が同じ物だけをまとめる）、盤の値も控えない。limit・spare は、残す来方の数の上限。
    bool everyArrival = false;
    int limit = ARRIVALS, spare = SPARE;
    std::atomic<int64_t> thinned{0}, listed{0}, arrivals{0}; // 上限に当たった盤の数、来方を並べた盤の数、残した来方の数
#ifdef LV50_SAME_CHECK
    bool separateSamples = false;
    std::atomic<int64_t> resumed{0};
    std::atomic<int64_t> disordered{0}; // 来方の並びの順（before）が崩れていた数
#endif
    // 途中でやめる：turn の番号が mine から変わったら、search は読みをやめて halted を立てる（その答えは使えない）。空：やめない。
    const std::atomic<uint32_t>* turn = nullptr;
    uint32_t mine = 0;
    bool halted = false;
    // 前の読みの控え（使う）と、この読みの控え（書く時は1本で読む）。空：使わない、書かない。
    const Kept* held = nullptr;
    Kept* leaves = nullptr;
    bool deal = false, together = false;
    // 1本で読む時：見本を1つ読み終えるたびに（最後の1つのほか）、そこまでの見本だけの答え（told がその数）を渡す。空：渡さない。
    std::function<void(const ai::BuildResult&)> some;
    int firstSample = 1; // Only assemble prefixes the receiver uses.
    bool deeper = false, wider = false; // 直前の search に、読み残しがあったか：深さの限りで（攻めが降る前に組が尽きた）、幅の限りで
    int most = 0; // 直前の search の、1つの層に残した盤の一番多い数
    void release() { idle_.clear(); } // 置き場を返す（盤の値の控えは ValueStore の物なので、ここでは返さない）。読んでいるスレッドが無い時に呼ぶ

    // need：作った個数と降った個数の和がこれ以上なら、上回って返せる（向かって来る合計 + 1）。その並びは、そこで終わる。
    // struck：根で確定している分を、向かって来る攻めとして扱う（Outlook::struck）。
    // each[q][id]：見本 q で、手 id から始めて、攻めが降るまでに作れる一番多い個数（数え方は Race::told。撃てなければ0）。need 以上なら、
    // 上回って返せる。置けない手と、その手の終わりに降る分までで自分が窒息して負ける手（撃っていても。losing）は −1。alive は、どれかの見本で
    // −1 でない手。ぞろ目は、2つの向きを別の手として数える。
    // enough：これ以上の個数は、どれも同じに扱う時に渡す（need 以上）。そこに届いた始めの手は、その見本ではもう先を読まず、空いた幅は、まだ
    // 届いていない手に回る（reached）。
    int workers(int threads) const { return leaves ? 1 : threads; }
    ai::BuildResult search(const View& v, int need, bool struck, const Pair* known, int knownCount, const ai::Params& p, int threads = 1, int enough = NEVER) {
        const int queues = p.queues(), depth = p.depth();
        visible_ = together && knownCount < depth ? std::clamp(knownCount, 1, 3) : 1;
        unseen_ = deal && knownCount < depth && v.setup->rules.colorsInPlay() == 4
                      ? dealsOf(v, known, knownCount, queues, depth - knownCount)
                      : Deals{};
        need_ = need, enough_ = enough, first_ = v.pub.player[v.seat].nextPair - 1;
        deeper = wider = halted = false, most = 0;
        shares_ = knownCount > SHARED && !everyArrival ? knownCount : 0;
        if (shares_) active_ = values_->open(v.setup->rules, v.setup->timing, p);
        struct Done {
            std::shared_ptr<Values>& active;
            ~Done() {
                const Raised up; // （最後の持ち主なら、表をここで返す）
                active.reset();
            }
        } done{active_};
        std::vector<Told> told(static_cast<size_t>(queues));
        std::vector<uint32_t> dies; // （見本ごとの、窒息して負ける手。初めに要る時に数える）
        const auto resultOf = [&](int count) { // 始めの count 個の見本の答え
            if (dies.empty()) {
                dies.resize(size_t(queues));
                if (knownCount > 0) losing(v, known[0], queues, dies.data());
            }
            if (visible_ > 1) choose(told, count);
            ai::BuildResult r;
            r.depth = depth, r.told = std::min(count, ai::QUEUES_TOLD);
            for (int q = 0; q < count; ++q) {
                const Told& t = told[size_t(q)];
                r.nodes += t.nodes;
                for (int id = 0; id < PLACEMENTS; ++id) {
                    const int best = dies[size_t(q)] >> id & 1 ? -1 : t.best[id];
                    if (q < ai::QUEUES_TOLD) r.each[q][id] = best;
                    if (best >= 0) r.alive |= 1u << id, r.sum[id] += best, r.points[id] = std::max(r.points[id], best);
                }
            }
            for (int id = 0; id < PLACEMENTS; ++id)
                if ((r.alive >> id & 1) && (r.best < 0 || r.sum[id] > r.sum[r.best])) r.best = id;
            return r;
        };
        // 見えている組の間は、どの見本も同じ：見えないおじゃまの列が効く所まで、1回だけ読む。
        std::unique_ptr<Work> common = borrow();
        begin(*common, v, struck, 0, p);
        int shared = 0;
        while (shared < std::min(knownCount, depth) && !common->layer.empty() && !common->race.hidden()) {
            const Told before = common->told;
            const unsigned dig = common->digRoots;
            grow(*common, v, shared, known, knownCount, p, 0);
            if (stopped()) return giveBack(std::move(common)), halted = true, ai::BuildResult{};
            if (!common->race.hidden()) {
                ++shared;
            } else {
                common->layer.swap(common->next), common->at.swap(common->atNext), common->begin.swap(common->beginNext);
                common->told = before, common->digRoots = dig;
                break;
            }
        }
        if (shared == depth || common->layer.empty()) std::fill(told.begin(), told.end(), common->told);
        else {
            // Save only prefixes that a later sample can use. Never wait for another reader to finish.
            struct Prefix {
                int source = -1, end = 0;
                std::unique_ptr<Work> saved;
            };
            std::vector<Prefix> prefixes;
            bool reuse = unseen_.queues && shared == knownCount && !common->race.hidden() && queues > 1;
#ifdef LV50_SAME_CHECK
            if (separateSamples) reuse = false;
#endif
            if (reuse) {
                prefixes.resize(size_t(queues));
                for (int q = 1; q < queues; ++q)
                    for (int i = 0; i < q; ++i) {
                        int k = shared;
                        while (k < depth) {
                            const Pair a = unseen_.at(i, k - shared), b = unseen_.at(q, k - shared);
                            if (a.axis != b.axis || a.child != b.child) break;
                            ++k;
                        }
                        auto& prefix = prefixes[size_t(q)];
                        if (k > shared && k > prefix.end) prefix.source = i, prefix.end = k;
                    }
            }
            const auto run = [&](size_t q) {
                std::unique_ptr<Work> w;
                int start = shared;
                if (!prefixes.empty() && prefixes[q].source >= 0) {
                    const std::lock_guard<std::mutex> guard(lock_);
                    if (prefixes[q].saved) {
                        w = std::move(prefixes[q].saved);
                        start = prefixes[q].end;
#ifdef LV50_SAME_CHECK
                        ++resumed;
#endif
                    }
                }
                if (!w) {
                    w = borrow();
                    begin(*w, v, struck, int(q), p);
                    if (shared) resume(*w, *common);
                }
                for (int k = start; k < depth && !w->layer.empty() && !stopped(); ++k) {
                    grow(*w, v, k, known, knownCount, p, int(q));
                    if (w->race.hidden() || stopped()) continue;
                    for (size_t i = q + 1; i < prefixes.size(); ++i) {
                        auto& next = prefixes[i];
                        if (next.source != int(q) || next.end != k + 1) continue;
                        auto save = borrow();
                        begin(*save, v, struck, int(i), p);
                        resume(*save, *w);
                        const std::lock_guard<std::mutex> guard(lock_);
                        next.saved = std::move(save);
                    }
                }
                told[q] = std::move(w->told);
                giveBack(std::move(w));
            };
            const int cores = int(std::thread::hardware_concurrency()), helpers = std::min(workers(threads), cores) - 1;
            if (helpers > 0 && queues > 1) ai::Crew::shared(helpers).each(size_t(queues), run, false, helpers);
            else
                for (int q = 0; q < queues; ++q) {
                    run(size_t(q));
                    if (some && q + 1 >= firstSample && q + 1 < queues && !stopped()) some(resultOf(q + 1));
                }
        }
        giveBack(std::move(common));
        if (stopped()) return halted = true, ai::BuildResult{};
        for (const Told& t : told) deeper = deeper || t.deeper, wider = wider || t.wider, most = std::max(most, t.most);
        return resultOf(queues);
    }

private:
    struct Node {
        GameField g;
        int value = 0; // 盤の評価 − lost
        int lost = 0;  // ここまでに払った物
        int order = 0; // 作った順
        uint32_t firsts = 0; // 来方の始めの手
    };
    // 盤の並べ替えに使う分だけ（at：next の中の番号）。
    struct Rank {
        int value, order, at;
    };
    struct Arrival {
        Race::Line line;
        uint32_t firsts = 0; // 始めの手（ビット）
        int path = 0; // Placements after the first, in visible order.
    };
    // おじゃまが降って盤の変わった来方。clear：帳簿を進め直す手の番号（−1：無い）。
    struct Come {
        int node;
        int clear;
        Arrival a;
        int order; // 作った順
    };
    // 来方の計算を後回しにした手（幅に残った盤の分だけ計算する）。
    struct Edge {
        int node, parent; // 次の層の番号、前の層の番号
        int chain;        // 連鎖の番号（−1：何も消えない）
        int8_t id;
        bool twin; // 同じ盤になる、もう1つの向きもある
        Way way[2];
    };
    struct Clear {
        int parent;
        Race::Line from;
        Way way;
        int8_t id;
        int made;
    };
    struct Scores {
        int best[PLACEMENTS]{};
        uint32_t active = 0, done = 0;
    };
    struct Told {
        std::vector<Scores> paths;
        int best[PLACEMENTS]{};
        int64_t nodes = 0;
        bool deeper = false, wider = false;
        int most = 0;
    };
    // Compare complete visible lines by wins, then by capped output.
    // A shot on a shorter prefix is available to all its continuations.
    void choose(std::vector<Told>& samples, int count) const {
        int wins[PLACEMENTS]{};
        int64_t total[PLACEMENTS]{};
        int selected[PLACEMENTS]{};
        const auto score = [](const Told& t, int path, int id) {
            int made = t.paths[size_t(path)].best[id];
            if (path > PLACEMENTS)
                made = std::max(made, t.paths[size_t((path - 1) / PLACEMENTS)].best[id]);
            return std::max(made, t.paths[0].best[id]);
        };
        for (size_t path = 0; path < samples[0].paths.size(); ++path) {
            uint32_t roots = 0;
            for (int q = 0; q < count; ++q) roots |= samples[size_t(q)].paths[path].active;
            for (; roots; roots &= roots - 1) {
                const int id = std::countr_zero(roots);
                int over = 0;
                int64_t sum = 0;
                for (int q = 0; q < count; ++q) {
                    const int made = score(samples[size_t(q)], int(path), id);
                    over += made >= need_;
                    sum += std::min(int64_t(made) * 10, int64_t(need_) * 13);
                }
                if (over > wins[id] || (over == wins[id] && sum > total[id]))
                    wins[id] = over, total[id] = sum, selected[id] = int(path);
            }
        }
        for (int q = 0; q < count; ++q) {
            Told& t = samples[size_t(q)];
            for (int id = 0; id < PLACEMENTS; ++id)
                if (t.best[id] >= 0) t.best[id] = score(t, selected[id], id);
        }
    }
    int extend(int path, int depth, int id) const {
        return depth && depth < visible_ ? path * PLACEMENTS + id + 1 : path;
    }
    struct Work {
        Race race;
        RoomyVector<Node> layer, next, left; // left は value の作業用
        RoomyVector<Rank> ranks;
        RoomyVector<Arrival> at, atNext; // 盤ごとに続けて並ぶ（順は before）
        RoomyVector<int> begin, beginNext, place, heads, sorted;
        RoomyVector<Come> comes;
        RoomyVector<Clear> clears;
        RoomyVector<Edge> edges;
        RoomyVector<ai::Trial> chains;
        RoomyVector<Arrival> pile, other;
        RoomyVector<int> top;
        RoomyVector<uint64_t> seen;
        RoomyVector<int> seenAt;
        RoomyVector<size_t> occupied;
        RoomyVector<std::pair<uint64_t, int>> carried; // widen の作業用
        unsigned digRoots = 0;
        Told told;
    };
    // 置き場は、同時に読む本数の分だけ持つ。
    std::unique_ptr<Work> borrow() {
        std::lock_guard<std::mutex> g(lock_);
        if (idle_.empty()) return std::make_unique<Work>();
        std::unique_ptr<Work> w = std::move(idle_.back());
        idle_.pop_back();
        return w;
    }
    void giveBack(std::unique_ptr<Work> w) {
        std::lock_guard<std::mutex> g(lock_);
        idle_.push_back(std::move(w));
    }

    // enough に届いた始めの手（ビット）。
    uint32_t reached(const Work& w) const {
        uint32_t firsts = 0;
        const int* best = visible_ > 1 ? w.told.paths[0].best : w.told.best;
        for (int id = 0; id < PLACEMENTS; ++id) firsts |= uint32_t(best[id] >= enough_) << id;
        return firsts;
    }

    void begin(Work& w, const View& v, bool struck, int q, const ai::Params& p) {
        w.race.start(v, struck, q);
        w.layer.assign(1, Node{v.pub.player[v.seat].field});
        w.at.assign(1, Arrival{w.race.root(v), 0});
        w.begin = {0, 1};
        w.digRoots = 0, w.told = {};
        if (visible_ > 1) w.told.paths.resize(1 + PLACEMENTS + (visible_ == 3 ? PLACEMENTS * PLACEMENTS : 0));
        std::fill(std::begin(w.told.best), std::end(w.told.best), -1);
        size_t slots = 1024;
        while (slots < size_t(p.width()) * PLACEMENTS * 2) slots *= 2;
        w.seen.assign(slots, 0), w.seenAt.resize(slots), w.occupied.clear();
    }
    // 共通の読みの続き。帳簿は、この見本の列の物に移す。
    static void resume(Work& w, const Work& from) {
        w.layer = from.layer, w.at = from.at, w.begin = from.begin;
        w.digRoots = from.digRoots, w.told = from.told;
        std::vector<std::pair<int, int>> moved;
        for (Arrival& a : w.at) {
            const int state = a.line.state;
            auto it = std::find_if(moved.begin(), moved.end(), [&](const auto& m) { return m.first == state; });
            if (it == moved.end()) moved.emplace_back(state, w.race.take(from.race, state)), it = moved.end() - 1;
            a.line.state = it->second;
        }
        for (size_t i = 0; i + 1 < w.begin.size(); ++i)
            std::sort(w.at.begin() + w.begin[i], w.at.begin() + w.begin[i + 1], [&](const Arrival& a, const Arrival& b) { return before(w.race, a, b); });
    }
    // 盤 g の、次の層の番号（無ければ index を入れて −1）。鍵が同じでも違う盤の事があるので、盤そのものも見比べる。
    static int insert(Work& w, const GameField& g, int index) {
        const uint64_t key = uint64_t(ai::fieldKey(g)) | 1;
        const size_t mask = w.seen.size() - 1;
        for (size_t i = size_t(key >> 20) & mask;; i = (i + 1) & mask) {
            if (w.seen[i] == key && w.next[size_t(w.seenAt[i])].g == g) return w.seenAt[i];
            if (w.seen[i]) continue;
            // （見本ごとに降り方の違う盤が増えても、表があふれないように広げる）
            if ((w.occupied.size() + 1) * 4 > w.seen.size() * 3) return widen(w), insert(w, g, index);
            w.occupied.push_back(i), w.seen[i] = key, w.seenAt[i] = index;
            return -1;
        }
    }
    static void widen(Work& w) {
        auto& held = w.carried;
        held.clear();
        for (const size_t i : w.occupied) held.emplace_back(w.seen[i], w.seenAt[i]);
        w.seen.assign(w.seen.size() * 2, 0), w.seenAt.resize(w.seen.size()), w.occupied.clear();
        const size_t mask = w.seen.size() - 1;
        for (const auto& [key, index] : held) {
            size_t i = size_t(key >> 20) & mask;
            while (w.seen[i]) i = (i + 1) & mask;
            w.occupied.push_back(i), w.seen[i] = key, w.seenAt[i] = index;
        }
    }

    bool stopped() const { return turn && turn->load(std::memory_order_relaxed) != mine; }
    // 手 id を置いた形（道の時刻に要る分だけ）。
    static PlaceResult shape(int id, const int (&heights)[W]) {
        const Placement p = placement(id);
        GameField g;
        return placeAtHeights(g, p, Pair{GARBAGE, GARBAGE}, heights[p.x], heights[p.childX()]);
    }
    // 始めの手 firsts の答えを、made まで上げる（上がった物があれば真）。
    bool tell(Work& w, uint32_t firsts, int made, int path) const {
        if (visible_ > 1 && made > 0) {
            Scores& row = w.told.paths[size_t(path)];
            row.active |= firsts;
            if (made >= enough_) row.done |= firsts;
            for (uint32_t rest = firsts; rest; rest &= rest - 1) {
                int& x = row.best[std::countr_zero(rest)];
                x = std::max(x, made);
            }
        }
        bool more = false;
        for (; firsts; firsts &= firsts - 1)
            if (int& best = w.told.best[std::countr_zero(firsts)]; best < made) best = made, more = true;
        return more;
    }

    // Race::LONG_WAY だけ余りがあれば、どの道の確かめも間に合うと見て、道は盤が残ってから引く（間に合わない物は、その時に外れる）。
    static constexpr int SOFT = 100;   // 1組の下入力の点より多い数
    static constexpr int H_WHOLE = 14; // 駒のあり得る段の数
    // 層を1つ進める：残した盤の全部に、depth 組目を置く。前の層は、next・atNext・beginNext に残る。
    void grow(Work& w, const View& v, int depth, const Pair* known, int knownCount, const ai::Params& p, int q) {
        const Rules& rules = v.setup->rules;
        const Timing& timing = v.setup->timing;
        Rng draw(uint64_t(depth), ai::QUEUE_STREAM + uint64_t(q)); // （4色の時は使わない）
        const Pair pair = unseen_.queues && depth >= knownCount
                              ? unseen_.at(q, depth - knownCount)
                              : ai::Builder::queuePair(known, knownCount, rules, p, q, depth, draw);
        const bool twins = pair.axis == pair.child, last = depth + 1 >= p.depth();
        for (const size_t i : w.occupied) w.seen[i] = 0;
        w.occupied.clear(), w.next.clear(), w.comes.clear(), w.clears.clear(), w.edges.clear(), w.chains.clear();
        w.race.tidy(w.at);
        WaysHere ways(*v.setup);
        const auto keep = [&](const GameField& g, int lost, uint32_t firsts) {
            const int index = int(w.next.size()), at = insert(w, g, index);
            if (at < 0) w.next.push_back(Node{g, 0, lost, index, 0});
            const int node = at < 0 ? index : at;
            w.next[size_t(node)].firsts |= firsts;
            return node;
        };
        const auto push = [&](int node, size_t parent, int id, bool twin, const ai::Trial& chain) {
            if (chain.chains) w.chains.push_back(chain);
            w.edges.push_back({node, int(parent), chain.chains ? int(w.chains.size()) - 1 : -1, int8_t(id), twin, {}});
        };
        w.told.deeper = w.told.deeper || (last && !w.at.empty());
        for (size_t i = 0; i < w.layer.size(); ++i) {
            if (stopped()) return;
            const Node& n = w.layer[i];
            const Arrival *from = w.at.data() + w.begin[i], *to = w.at.data() + w.begin[i + 1];
            if (from == to) continue; // （道が無かった盤）
            int slack = 0, longest = 0; // どれかの来方が間に合う、手の終わりのフレーム（何も消えない手、個数を作る連鎖の手）
            int late = 0, sum = 0, pool = 0; // 来方のうちで一番大きい、出るフレーム・個数（作った分と降った分）・点
            uint32_t firsts = 0;
            bool waits = false;
            for (const Arrival* a = from; a < to; ++a) {
                const Race::Line& x = a->line;
                slack = std::max(slack, w.race.slack(x)), longest = std::max(longest, w.race.slack(x, true)), waits = waits || w.race.waits(x);
                late = std::max(late, x.frames), sum = std::max(sum, x.made + x.taken), pool = std::max(pool, x.pool + (x.bonus ? rules.allClearBonus : 0));
                firsts |= a->firsts;
            }
            int heights[W];
            n.g.heights(heights);
            const unsigned every = legalPlacements(n.g, heights);
            ways.look(n.g);
            for (unsigned rest = ai::differentFields(every, pair); rest; rest &= rest - 1) {
                const int id = std::countr_zero(rest);
                ++w.told.nodes;
                const Placement target = placement(id);
                GameField g = n.g, fallen;
                const PlaceResult placed = placeAtHeights(g, target, pair, heights[target.x], heights[target.childX()]);
                ai::Trial chain;
                ai::resolveBuildChild(g.f, rules, timing, chain, true);
                const bool closed = last || chain.points >= p.beamEndPoints || (p.beamThirdMax < 12 && detail::countBits(g.f.occupied().column(DEATH_X)) > p.beamThirdMax);
                if (g.dead() || (closed && depth && !chain.chains)) continue;
                const int ids[2] = {id, id + PLACEMENTS / 2};
                const bool twin = twins && (every >> ids[1] & 1); // （ぞろ目で同じ盤になる、もう1つの向き）
                const int lost = n.lost + p.evWaste * chain.chains + (placed.split ? p.evTearFrame * timing.splitFrames(placed.split, placed.lockY) : 0);
                // 上回って返せる個数に届かない手は、個数だけ数えて、来方の計算を後回しにする。
                const int most = chain.chains ? w.race.most(pool + SOFT + chain.points, late + Race::LONG_WAY + chain.frames) : 0; // この連鎖が作る個数は、これ以下
                const bool lazy = depth && !waits && sum + most < std::min(need_, w.race.coming());
                Way way[2];
                int soonest = 1; // （分からない）
                const auto look = [&] {
                    way[0] = ways.of(id, placed);
                    if (twin) way[1] = ways.of(ids[1], shape(ids[1], heights));
                    soonest = way[0].check <= 0 ? way[1].check : way[1].check <= 0 ? way[0].check : std::min(way[0].check, way[1].check);
                };
                // どの来方からでも、この連鎖までに作る個数だけを数える。どの始めの手の答えも上げられない来方は、数えない。
                const auto fireAll = [&] {
                    const auto lowest = [&] {
                        if (visible_ > 1) return 0;
                        int x = NEVER;
                        for (uint32_t b = firsts; b; b &= b - 1) x = std::min(x, w.told.best[std::countr_zero(b)]);
                        return x;
                    };
                    int least = lowest();
                    if (sum + most <= least) return;
                    if (way[0].check <= 0 && way[1].check <= 0) look();
                    const int rate = w.race.rateAt(late + std::max(way[0].check, way[1].check) + chain.frames), soft = std::max(way[0].soft, way[1].soft);
                    for (const Arrival* a = from; a < to; ++a) {
                        const Race::Line& x = a->line;
                        if (x.pool + soft + chain.points + (x.bonus ? rules.allClearBonus : 0) < int64_t(least + 1 - x.made - x.taken) * rate) continue;
                        bool more = false;
                        for (int k = 0; k < 2; ++k)
                            if (way[k].check > 0) {
                                const int made = w.race.fired(x, n.g, pair, ids[k], way[k], chain);
                                more |= tell(w, a->firsts, Race::told(made, x.taken, need_),
                                             extend(a->path, depth, ids[k]));
                            }
                        if (more) least = lowest();
                    }
                };
                if (lazy) {
                    const int room = (most ? longest : slack) - chain.frames;
                    if (room < Race::LONG_WAY) look();
                    if (soonest <= 0) continue;
                    if (most) fireAll();
                    if (closed || soonest >= room) continue;
                    push(keep(g, lost, n.firsts), i, id, twin, chain);
                    continue;
                }
                look();
                if (soonest <= 0) continue;
                if (depth && !waits) { // （盤は1通り。続きのある来方が1つでもあれば、残して値を付ける）
                    if (chain.chains) fireAll();
                    bool goes = false;
                    for (const Arrival* a = from; a < to && !goes && !closed; ++a)
                        for (int k = 0; k < 2 && !goes; ++k)
                            goes = way[k].check > 0 && w.race.step(a->line, n.g, pair, ids[k], way[k], g, chain, fallen, need_, false).end == Race::End::Next;
                    if (goes) push(keep(g, lost, n.firsts), i, id, twin, chain);
                    continue;
                }
                const int stop = closed ? 0 : need_;
                int plain = -1; // 降らなかった時の盤の番号
                for (const Arrival* a = from; a < to; ++a)
                    for (int k = 0; k < 2; ++k) {
                        if (way[k].check <= 0) continue;
                        const uint32_t roots = depth ? a->firsts : 1u << ids[k];
                        const Race::Step s = w.race.step(a->line, n.g, pair, ids[k], way[k], g, chain, fallen, stop, false);
                        const int path = extend(a->path, depth, ids[k]);
                        tell(w, roots, chain.chains ? Race::told(s.made, a->line.taken, need_) : 0, path);
                        if (closed || s.end != Race::End::Next) continue;
                        if (s.fell) {
                            if (s.to.state < 0) w.clears.push_back({int(i), a->line, way[k], int8_t(ids[k]), s.made - a->line.made});
                            const int clear = s.to.state < 0 ? int(w.clears.size()) - 1 : -1;
                            w.comes.push_back({keep(fallen, lost, roots), clear, {s.to, roots, path},
                                               int(w.comes.size())});
                            continue;
                        }
                        if (plain < 0) {
                            push(plain = keep(g, lost, 0), i, id, twin, chain);
                        }
                        w.next[size_t(plain)].firsts |= roots;
                    }
            }
        }
        const size_t made = w.next.size();
        const uint32_t open = ~reached(w); // まだ先を読む始めの手
        std::erase_if(w.next, [open](const Node& n) { return !(n.firsts & open); });
        if (!last) {
            value(w, rules, timing, p, depth, knownCount);
            settle(w, ways, pair, made, p.depth() - depth - 1, open, depth);
        }
        if (stopped()) return;
        if (leaves && !last)
            for (size_t i = 0; i < w.next.size(); ++i)
                if (w.beginNext[i] < w.beginNext[i + 1]) leaves->add(first_ + depth, uint64_t(ai::fieldKey(w.next[i].g)));
        w.layer.swap(w.next), w.at.swap(w.atNext), w.begin.swap(w.beginNext);
        if (last) w.layer.clear();
    }

    // 次の層の盤に値を付け、幅まで残して、値の順に並べる（ai/build.h の Builder と同じ決まり）。
    template <class T> static bool better(const T& a, const T& b) { return a.value != b.value ? a.value > b.value : a.order < b.order; }
    void value(Work& w, const Rules& rules, const Timing& timing, const ai::Params& p, int depth, int knownCount) {
        static thread_local ai::BuildTrials scratch;
        const size_t width = size_t(p.width());
        const bool digs = p.readMidgame && depth == 0 && knownCount > 0 && width >= 16;
        // Reserve a continuation per visible board on the first sampled layer.
        const bool reserve = visible_ > 1 && depth == visible_ && w.next.size() > width;
        const bool prune = rules.clearCount == 4 && p.keyRuns > 0 && p.evKeyed && ai::safeFloorWeights(p) &&
                           !w.digRoots && w.next.size() > width && !digs;
        // A unique child must beat either the global cutoff or its parent's best.
        if (reserve && prune) {
            w.place.assign(w.next.size(), -1);
            w.heads.assign(w.layer.size(), INT32_MIN);
            for (const Edge& e : w.edges) {
                int& owner = w.place[size_t(e.node)];
                owner = owner == -1 ? e.parent : -2;
            }
            for (const Come& c : w.comes) w.place[size_t(c.node)] = -2;
        }
        const auto worse = std::greater<int>{};
        w.top.clear();
        const bool shares = depth < shares_;
        for (Node& n : w.next) {
            if (stopped()) return;
            const bool full = prune && w.top.size() >= width;
            const int owner = reserve && prune ? w.place[size_t(n.order)] : -1;
            int cutoff = full ? w.top.front() : INT32_MIN;
            if (reserve && full) cutoff = owner < 0 ? INT32_MIN : std::min(cutoff, w.heads[size_t(owner)]);
            const Key key = shares ? Values::keyOf(n.g) : Key{};
            if (int x = 0; shares && active_->find(key, x)) n.value = x - n.lost;
            else {
                ai::BuildFloor floor{cutoff, n.lost};
                x = ai::buildValue(scratch, n.g, rules, timing, p, nullptr, nullptr, true, nullptr,
                                   cutoff == INT32_MIN ? nullptr : &floor);
                n.value = floor.rejected ? INT32_MIN : x - n.lost;
                if (shares && !floor.rejected) active_->put(key, x);
            }
            if (owner >= 0) w.heads[size_t(owner)] = std::max(w.heads[size_t(owner)], n.value);
            if (full) {
                if (n.value > w.top.front()) std::pop_heap(w.top.begin(), w.top.end(), worse), w.top.back() = n.value, std::push_heap(w.top.begin(), w.top.end(), worse);
            } else if (prune) w.top.push_back(n.value), std::push_heap(w.top.begin(), w.top.end(), worse);
        }
        if (digs) { // おじゃまを掘る小さい連鎖で始まる手
            const BitField& root = w.layer.front().g.f;
            const int garbage = root.garbage().count(), colours = root.normal().count();
            for (const Node& n : w.next)
                if (n.g.f.garbage().count() < garbage && colours + 2 - n.g.f.normal().count() <= 8) w.digRoots |= n.firsts;
        }
        // （並べ替えるのは値と番号だけ。盤は、残る物を1度だけ写す）
        w.ranks.clear();
        for (const Node& n : w.next) w.ranks.push_back({n.value, n.order, int(w.ranks.size())});
        size_t end = w.ranks.size();
        if (end > width) {
            const Node* digging = nullptr; // （掘る手から始まる盤は、1つは残す）
            for (const Node& n : w.next)
                if ((w.digRoots & n.firsts) && (!digging || better(n, *digging))) digging = &n;
            if (reserve) {
                w.place.assign(w.layer.size(), -1);
                const auto offer = [&](int parent, int node) {
                    int& best = w.place[size_t(parent)];
                    if (best < 0 || better(w.next[size_t(node)], w.next[size_t(best)])) best = node;
                };
                for (const Edge& e : w.edges) offer(e.parent, e.node);
                w.heads.assign(w.next.size(), 0);
                for (int node : w.place)
                    if (node >= 0) w.heads[size_t(node)] = 1;
                for (const Come& c : w.comes) w.heads[size_t(c.node)] = 1;
            }
            const int kept = digging ? digging->order : -1;
            std::nth_element(w.ranks.begin(), w.ranks.begin() + std::ptrdiff_t(width), w.ranks.end(), [&](const Rank& a, const Rank& b) {
                if ((a.order == kept) != (b.order == kept)) return a.order == kept;
                if (reserve && w.heads[size_t(a.order)] != w.heads[size_t(b.order)]) return w.heads[size_t(a.order)] != 0;
                return better(a, b);
            });
            end = width;
            if (held && held->any(first_ + depth))
                for (size_t i = width; i < w.ranks.size(); ++i)
                    if (held->has(first_ + depth, uint64_t(ai::fieldKey(w.next[size_t(w.ranks[i].at)].g)))) std::swap(w.ranks[end++], w.ranks[i]);
            w.told.wider = w.told.wider || end < w.ranks.size();
        }
        w.told.most = std::max(w.told.most, int(end));
        std::sort(w.ranks.begin(), w.ranks.begin() + std::ptrdiff_t(end), better<Rank>);
        w.left.clear();
        for (size_t i = 0; i < end; ++i) w.left.push_back(w.next[size_t(w.ranks[i].at)]);
        w.next.swap(w.left);
    }

    // 来方を並べる順：帳簿の行き着く所・個数・権利の同じ物どうしを続けて、早い順（同じフレームでは、帳簿ごとに端数の多い順）。
    static bool alike(const Race& race, const Arrival& a, const Arrival& b) {
        return a.path == b.path && a.line.made == b.line.made && a.line.taken == b.line.taken &&
               a.line.bonus == b.line.bonus &&
               (a.line.state == b.line.state || race.last(a.line.state) == race.last(b.line.state));
    }
    static bool before(const Race& race, const Arrival& a, const Arrival& b) {
        if (a.path != b.path) return a.path < b.path;
        if (a.line.state != b.line.state)
            if (const int x = race.last(a.line.state), y = race.last(b.line.state); x != y) return x < y;
        if (a.line.made != b.line.made) return a.line.made < b.line.made;
        if (a.line.taken != b.line.taken) return a.line.taken < b.line.taken;
        if (a.line.bonus != b.line.bonus) return a.line.bonus < b.line.bonus;
        if (a.line.frames != b.line.frames) return a.line.frames < b.line.frames;
        if (a.line.state != b.line.state) return a.line.state < b.line.state;
        return a.line.pool > b.line.pool;
    }
    // 並んでいる来方 pile から、要らない物を除く（頭の注釈の 1〜3）。longest：この盤から先で、一番長い連鎖の時間。
    void reduce(Work& w, int longest, int left) const {
        auto& list = w.pile;
        int early[PLACEMENTS]; // 始めの手ごとの、2 の x（list の番号）
        uint32_t held = 0;     // それがある手
        size_t kept = 0;
        // need に届いた並びを途中で止める（enough > need）時は、残り2手以上あると、端数の少ない方が
        // need - 1 で止まらずに次の手で enough まで伸び得るため、端数の違う来方を捨てない。
        const bool keepPools = need_ < enough_ && left > 1;
        for (size_t i = 0, end = 0; i < list.size(); i = end) {
            // フレームも帳簿も同じ物（端数の多い順）を、続けて見る
            const Race::Line at = list[i].line;
            if (!kept || !alike(w.race, list[kept - 1], list[i])) held = 0;
            const int rate = w.race.rateAt(at.frames), lowest = w.race.lowest(at, longest, left), more = poolLead(rate, lowest);
            const size_t start = kept;
            size_t next = kept; // ここより前（start から）は、端数が more 以上多い
            uint32_t covered = 0;
            for (end = i; end < list.size() && list[end].path == list[i].path &&
                          list[end].line.frames == at.frames && list[end].line.state == at.state &&
                          list[end].line.made == at.made &&
                          list[end].line.taken == at.taken && list[end].line.bonus == at.bonus; ++end) {
                Arrival y = list[end];
                const int pool = y.line.pool;
                if (!everyArrival) {
                    if (!keepPools) {
                        for (; next < kept && list[next].line.pool - pool >= more; ++next) covered |= list[next].firsts;
                        y.firsts &= ~covered;
                    }
                    for (uint32_t rest = y.firsts & held; rest; rest &= rest - 1) {
                        const int k = std::countr_zero(rest);
                        const Race::Line& x = list[size_t(early[k])].line;
                        if ((keepPools ? x.pool == pool : x.pool >= pool) && w.race.later(x.state, at.frames) == at.state) y.firsts &= ~(1u << k);
                    }
                    if (!y.firsts) continue;
                }
                if (kept > start && list[kept - 1].line.pool == pool) list[kept - 1].firsts |= y.firsts;
                else list[kept++] = y;
                if (rate != lowest) continue;
                for (uint32_t rest = y.firsts; rest; rest &= rest - 1) {
                    const int k = std::countr_zero(rest);
                    if (!(held >> k & 1) || list[size_t(early[k])].line.pool < pool) early[k] = int(kept) - 1, held |= 1u << k;
                }
            }
        }
        list.resize(kept);
    }
    // 上限を超えた盤の来方を落とす。落とす順は、答えに効きにくい物から：
    //   ・同じ始めの手の、少し早くて端数も少なくない物と、もっと遅い物が残る、間の物（遅いレートに間に合う分だけしか違わない）。間のフレームを
    //     広げていく。それでも多ければ、端数の多い物も同じに落とす。
    //   ・それでも多ければ、始めの手ごとに一番早い物を残し、あとは早い順。
    void thin(Work& w, size_t& extra) { // extra：この層で、limit より多く残せる残り
        auto& list = w.pile;
        const size_t share = size_t(std::max(limit, int(PLACEMENTS))), bound = share + extra;
        ++listed;
        if (everyArrival) return;
        if (list.size() > share) extra -= std::min(extra, list.size() - share);
        if (list.size() <= bound) return;
        ++thinned;
        int kept[PLACEMENTS], pool[PLACEMENTS], final[PLACEMENTS];
        for (int step = 0; list.size() > bound && step < 22; ++step) {
            const int gap = 4 << step % 11;
            const bool richer = step < 11; // 端数の多い物は残す
            size_t n = 0;
            for (size_t i = 0, end = 0; i < list.size(); ++i) {
                if (i == end) {
                    std::fill(std::begin(kept), std::end(kept), -1), std::fill(std::begin(final), std::end(final), -1);
                    for (; end < list.size() && alike(w.race, list[i], list[end]); ++end)
                        for (uint32_t rest = list[end].firsts; rest; rest &= rest - 1) final[std::countr_zero(rest)] = int(end);
                }
                Arrival y = list[i];
                for (uint32_t rest = y.firsts; rest; rest &= rest - 1) {
                    const int k = std::countr_zero(rest);
                    if (kept[k] >= 0 && y.line.frames - kept[k] < gap && final[k] != int(i) && !(richer && y.line.pool > pool[k])) y.firsts &= ~(1u << k);
                    else kept[k] = y.line.frames, pool[k] = y.line.pool;
                }
                if (y.firsts) list[n++] = y;
            }
            list.resize(n);
        }
        if (list.size() <= bound) return;
        std::sort(list.begin(), list.end(), [&](const Arrival& a, const Arrival& b) { return a.line.frames != b.line.frames ? a.line.frames < b.line.frames : before(w.race, a, b); });
        uint32_t reached = 0;
        size_t n = 0, needed = 0;
        for (const Arrival& a : list) needed += (a.firsts & ~reached) != 0, reached |= a.firsts;
        reached = 0;
        for (const Arrival& a : list) {
            const bool only = (a.firsts & ~reached) != 0;
            needed -= only, reached |= a.firsts;
            if (only || n + needed < bound) list[n++] = a;
        }
        list.resize(n);
        std::sort(list.begin(), list.end(), [&](const Arrival& a, const Arrival& b) { return before(w.race, a, b); });
    }

    // 残した盤の来方を、盤ごとに並べる。帳簿の変わった物は、ここで進め直す。left：この後に置く組の数。open：残す始めの手。
    void settle(Work& w, WaysHere& ways, Pair pair, size_t made, int left, uint32_t open, int depth) {
        const Race& race = w.race;
        const auto sooner = [&race](const Arrival& a, const Arrival& b) { return before(race, a, b); };
        w.place.assign(made, -1);
        for (size_t i = 0; i < w.next.size(); ++i) w.place[size_t(w.next[i].order)] = int(i);
        // 残した盤への手だけにして、盤ごとに引けるようにする
        size_t count = 0;
        int looked = -1, heights[W];
        w.heads.assign(w.next.size() + 1, 0);
        for (Edge& c : w.edges) {
            const int i = w.place[size_t(c.node)];
            if (i < 0) continue;
            const GameField& field = w.layer[size_t(c.parent)].g;
            if (looked != c.parent) looked = c.parent, ways.look(field), field.heights(heights);
            for (int k = 0; k < (c.twin ? 2 : 1); ++k) c.way[k] = ways.of(c.id + k * (PLACEMENTS / 2), shape(c.id + k * (PLACEMENTS / 2), heights));
            c.node = i, ++w.heads[size_t(i) + 1];
            w.edges[count++] = c;
        }
        w.edges.resize(count), w.sorted.resize(count);
        for (size_t i = 1; i < w.heads.size(); ++i) w.heads[i] += w.heads[i - 1];
        w.top.assign(w.heads.begin(), w.heads.end());
        for (size_t k = 0; k < count; ++k) w.sorted[size_t(w.top[size_t(w.edges[k].node)]++)] = int(k);
        count = 0;
        for (Come& c : w.comes)
            if (c.node = w.place[size_t(c.node)]; c.node >= 0) w.comes[count++] = c;
        w.comes.erase(w.comes.begin() + std::ptrdiff_t(count), w.comes.end());
        std::sort(w.comes.begin(), w.comes.end(), [](const Come& a, const Come& b) { return a.node != b.node ? a.node < b.node : a.order < b.order; });

        const ai::Trial nothing;
        GameField board;
        w.atNext.clear(), w.beginNext.assign(1, 0);
        size_t come = 0, extra = size_t(spare);
        for (size_t i = 0; i < w.next.size(); ++i) {
            if (stopped()) return;
            const GameField& after = w.next[i].g;
            const int more = 2 * left + W, whole = W * H_WHOLE; // （14段目の駒も、多めに数える）
            const int longest = race.longest(std::min(after.f.normal().count() + more, whole), std::min(after.f.occupied().count() + more, whole));
            w.pile.clear();
            // 前の盤の並びは、何も消えない手では、たいていそのままの順でずれる（番号の違う帳簿が同じ物になった所だけは崩れる）：1本ずつ合わせていく
            const auto join = [&](size_t start) {
                if (start == w.pile.size()) return;
                const auto fresh = w.pile.begin() + std::ptrdiff_t(start);
                if (!std::is_sorted(fresh, w.pile.end(), sooner)) std::sort(fresh, w.pile.end(), sooner);
                if (start) {
                    w.other.resize(w.pile.size());
                    std::merge(w.pile.begin(), fresh, fresh, w.pile.end(), w.other.begin(), sooner);
                    w.pile.swap(w.other);
                }
#ifdef LV50_SAME_CHECK
                disordered += !std::is_sorted(w.pile.begin(), w.pile.end(), sooner);
#endif
                reduce(w, longest, left);
            };
            for (int e = w.heads[i]; e < w.heads[i + 1]; ++e) {
                const Edge& c = w.edges[size_t(w.sorted[size_t(e)])];
                const GameField& field = w.layer[size_t(c.parent)].g;
                for (int k = 0; k < (c.twin ? 2 : 1); ++k) {
                    if (c.way[k].check <= 0) continue;
                    const int id = c.id + k * (PLACEMENTS / 2);
                    const size_t start = w.pile.size();
                    for (int at = w.begin[size_t(c.parent)]; at < w.begin[size_t(c.parent) + 1]; ++at) {
                        const Arrival& a = w.at[size_t(at)];
                        const int path = extend(a.path, depth, id);
                        uint32_t roots = (a.firsts ? a.firsts : 1u << id) & open;
                        if (path) roots &= ~w.told.paths[size_t(path)].done;
                        if (!roots) continue;
                        if (c.chain < 0 && !race.waits(a.line)) {
                            Arrival to{{}, roots, path};
                            if (race.pass(a.line, c.way[k], to.line)) w.pile.push_back(to);
                            continue;
                        }
                        Race::Step s = w.race.step(a.line, field, pair, id, c.way[k], after, c.chain < 0 ? nothing : w.chains[size_t(c.chain)], board, need_);
                        if (s.end == Race::End::Next && s.deep) s = w.race.follow(a.line, field, pair, id, c.way[k], s.made - a.line.made, board);
                        if (s.end == Race::End::Next && !s.fell)
                            w.pile.push_back({s.to, roots, path});
                    }
                    join(start);
                }
            }
            const size_t start = w.pile.size();
            for (; come < w.comes.size() && w.comes[come].node == int(i); ++come) {
                Arrival a = w.comes[come].a;
                if (a.path) a.firsts &= ~w.told.paths[size_t(a.path)].done;
                if (!(a.firsts &= open)) continue;
                if (w.comes[come].clear >= 0) {
                    const Clear& k = w.clears[size_t(w.comes[come].clear)];
                    const Race::Step s = w.race.follow(k.from, w.layer[size_t(k.parent)].g, pair, k.id, k.way, k.made, board);
                    if (s.end != Race::End::Next) continue;
                    a.line = s.to;
                }
                w.pile.push_back(a);
            }
            join(start);
            thin(w, extra);
            w.atNext.insert(w.atNext.end(), w.pile.begin(), w.pile.end());
            w.beginNext.push_back(int(w.atNext.size()));
        }
        arrivals += int64_t(w.atNext.size());
    }

    std::mutex lock_; // idle_ を守る
    std::vector<std::unique_ptr<Work>> idle_;
    int visible_ = 1;
    Deals unseen_;
    int need_ = NEVER, enough_ = NEVER, first_ = 0; // first_：根の組の番号
    static constexpr int SHARED = 3; // 見えている組がこれより多い時だけ、盤の値を控える（少ない時は、見本ごとに違う組が来て、同じ盤にならない）
    int shares_ = 0;                 // 盤の値を控える層の数
    std::shared_ptr<ValueStore> values_;
    std::shared_ptr<Values> active_;
};

} // namespace juraic::net::reply
