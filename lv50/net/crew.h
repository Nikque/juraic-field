#pragma once
// 何本かのスレッドで1つの木を読む時（SearchParams::threads が2以上。実機だけ）の部品：小さな錠と、全員で共有する覚え。
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#include <immintrin.h>
#endif

namespace juraic::net::crew {

inline void relax() {
#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
    _mm_pause();
#endif
}

// このスレッドが、ほかの1本を眠って待つ間に呼ぶ（真：待ち始め、偽：待ち終わり）。空：何もしない。
// 木の持ち主が入れる：手伝いは優先度が低く、ほかの処理が芯を使っている時は順番が来ないので、待つ間だけ手伝いの優先度を上げる。
inline thread_local const std::function<void(bool)>* whileWaiting = nullptr;
class Waiting {
public:
    Waiting() {
        if (whileWaiting) (*whileWaiting)(true);
    }
    ~Waiting() {
        if (whileWaiting) (*whileWaiting)(false);
    }
    Waiting(const Waiting&) = delete;
    Waiting& operator=(const Waiting&) = delete;
};

// 短い仕事を囲む錠。少し回って待ち、それから眠る（持ち主が芯を取り上げられても、待つ側が芯を使い続けない）。
class Latch {
public:
    void lock() {
        for (int k = 0; k < 100; ++k, relax()) {
            uint32_t was = 0;
            if (state_.load(std::memory_order_relaxed) == 0 && state_.compare_exchange_weak(was, 1, std::memory_order_acquire, std::memory_order_relaxed)) return;
        }
        if (state_.exchange(2, std::memory_order_acquire) == 0) return;
        const Waiting asleep;
        do state_.wait(2, std::memory_order_relaxed);
        while (state_.exchange(2, std::memory_order_acquire) != 0);
    }
    void unlock() {
        if (state_.exchange(0, std::memory_order_release) == 2) state_.notify_one();
    }

private:
    std::atomic<uint32_t> state_{0}; // 0 空き、1 使用中、2 使用中で、眠って待つ者がいる
};

// 眠って待つ1本を、待つ相手とは別の用で起こす。起こす側（ring）は待たない。
// due：もう待たなくてよいか（用が来ている）。用は、ring より前に、due が見る所へ書いておく。どちらの読み書きも、全部で1つの順に並ぶ形（seq_cst）でする。
class Alarm {
public:
    explicit Alarm(std::function<bool()> due) : due_(std::move(due)) {}
    // 待つ側：v が was と違う値になるか、用が来るまで眠る。
    void sleep(std::atomic<uint32_t>& v, uint32_t was) {
        mark(&v);
        while (v.load(std::memory_order_acquire) == was && !due_()) v.wait(was, std::memory_order_acquire);
        mark(nullptr);
    }
    // 起こす側（1本だけ）：眠っていれば、待っている値を1つ進めて起こす（待っている物は、変わった事だけを見る数）。
    // 待つ側が印を書き替えている間なら、何もしなくてよい：眠る前にもう一度 due を見るか、もう起きている。
    void ring() {
        if (busy_.exchange(true)) return;
        if (at_) at_->fetch_add(1), at_->notify_all();
        busy_.store(false);
    }

private:
    void mark(std::atomic<uint32_t>* v) {
        while (busy_.exchange(true)) relax();
        at_ = v;
        busy_.store(false);
    }
    std::function<bool()> due_;
    std::atomic<bool> busy_{false};       // at_ を守る
    std::atomic<uint32_t>* at_ = nullptr; // いま待っている物
};
inline thread_local Alarm* alarm = nullptr; // このスレッドの目覚まし（木の持ち主が入れる）

// いま動いているスレッドの番号：0 から、空いている一番小さい物。終わったスレッドの番号は、次のスレッドが使う。
// 通し番号（1 から）は使い回さないので、番号が同じでも、別のスレッドと見分けられる。
class ThreadNumber {
public:
    static constexpr int MOST = 128;
    int number = -1;
    const uint64_t serial = ++made_;
    static const ThreadNumber& mine() {
        static thread_local const ThreadNumber me;
        return me;
    }
    static uint64_t at(int n) { return at_[n].load(std::memory_order_relaxed); } // いまその番号のスレッドの、通し番号（0：空き）

private:
    ThreadNumber() {
        for (int n = 0; n < MOST && number < 0; ++n)
            if (uint64_t none = 0; at_[n].compare_exchange_strong(none, serial)) number = n;
        if (number < 0) number = 0; // （全部使っている時だけ、ほかのスレッドと同じ番号になる）
    }
    ~ThreadNumber() {
        uint64_t me = serial;
        at_[number].compare_exchange_strong(me, 0);
    }
    static inline std::atomic<uint64_t> made_{0}, at_[MOST]{};
};

// v が was と違う値になるまで、少し回ってから眠って待つ。目覚ましのあるスレッドは、用が来た時も戻る。
inline void waitChange(std::atomic<uint32_t>& v, uint32_t was, int spins) {
    for (int k = 0; k < spins; ++k, relax())
        if (v.load(std::memory_order_acquire) != was) return;
    if (v.load(std::memory_order_acquire) != was) return;
    const Waiting asleep;
    if (alarm) return alarm->sleep(v, was);
    while (v.load(std::memory_order_acquire) == was) v.wait(was, std::memory_order_acquire);
}

// Copy metadata and retain immutable faces under the set lock.
// 鍵は全部のバイトを比べる。鍵が同じなら中身も1ビットも違わない物だけを入れる事（だれが作っても同じなので、だれの物を使ってもよい）。
class SharedStore {
public:
    static constexpr int WAYS = 4;
    // items：およその数（2のべきに切り下げる）、keyBytes・bytes：鍵と中身1つの大きさ。中身の場所は、初めて書くまで使われない。
    using Face = std::shared_ptr<int16_t[]>;
    SharedStore(int items, size_t keyBytes, size_t bytes, size_t faceBytes = 0)
        : keyBytes_(keyBytes), bytes_(bytes), faceBytes_(faceBytes) {
        while (sets_ * 2 * WAYS <= size_t(std::max(items, WAYS))) sets_ *= 2;
        set_ = std::make_unique<Set[]>(sets_), key_ = std::make_unique<unsigned char[]>(sets_ * WAYS * keyBytes_);
        if (faceBytes_) faces_ = std::make_unique<Face[]>(sets_ * WAYS);
        data_ = std::unique_ptr<unsigned char[]>(new unsigned char[sets_ * WAYS * bytes_]);
    }
    // あれば read(中身) を呼んで真。
    template <class Read> bool get(const void* key, Read&& read, Face* face = nullptr) {
        const size_t s = at(key);
        const Hold g(set_[s].latch);
        ++set_[s].count.asked;
        const int k = find(s, key);
        if (k < 0) return false;
        set_[s].used[k] = ++set_[s].now, ++set_[s].count.found;
        if (face) *face = faces_[s * WAYS + size_t(k)];
        read(static_cast<const unsigned char*>(&data_[(s * WAYS + size_t(k)) * bytes_]));
        return true;
    }
    // write(書く場所) で bytes 全部を書く。もうあれば（ほかの1本が同じ物を先に作った）何もしない。
    template <class Write> void put(const void* key, Write&& write, Face* face = nullptr) {
        const size_t s = at(key);
        const Hold g(set_[s].latch);
        if (const int hit = find(s, key); hit >= 0) {
            if (face) *face = faces_[s * WAYS + size_t(hit)];
            ++set_[s].count.twice;
            return;
        }
        Set& t = set_[s];
        const size_t k = size_t(std::min_element(t.used, t.used + WAYS) - t.used); // 空き、無ければ、いちばん前に使った物
        std::memcpy(&key_[(s * WAYS + k) * keyBytes_], key, keyBytes_), t.used[k] = ++t.now;
        if (face) faces_[s * WAYS + k] = *face;
        write(&data_[(s * WAYS + k) * bytes_]);
    }
    struct Counts {
        uint64_t asked = 0, found = 0, twice = 0; // 聞かれた数、あった数、2本が同じ物を作った数
    };
    Counts counts() const { // 全部の組の合計（組ごとに錠の中で数えるので、数えるために全員が同じ場所へ書く事は無い）
        Counts all;
        for (size_t s = 0; s < sets_; ++s) {
            const Hold g(set_[s].latch);
            all.asked += set_[s].count.asked, all.found += set_[s].count.found, all.twice += set_[s].count.twice;
        }
        return all;
    }
    // 中身を書いた分の大きさ。
    int64_t filled() const {
        int64_t n = 0;
        for (size_t s = 0; s < sets_; ++s) {
            const Hold g(set_[s].latch);
            n += WAYS - std::count(set_[s].used, set_[s].used + WAYS, 0u);
        }
        return n * int64_t(keyBytes_ + bytes_ + faceBytes_);
    }

private:
#ifdef LV50_LEND_PROBE
    friend struct StoreProbe;
#endif
    struct alignas(64) Set {
        Latch latch;
        uint32_t now = 0, used[WAYS]{}; // used 0：空き
        Counts count;
    };
    static_assert(sizeof(Set) == 64);
    struct Hold {
        Latch& l;
        explicit Hold(Latch& x) : l(x) { l.lock(); }
        ~Hold() { l.unlock(); }
    };
    size_t at(const void* key) const {
        uint64_t h = 0;
        for (size_t i = 0; i < keyBytes_; i += 8) {
            uint64_t w = 0;
            std::memcpy(&w, static_cast<const unsigned char*>(key) + i, std::min<size_t>(8, keyBytes_ - i));
            h = (h ^ w) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
        }
        return size_t(h) & (sets_ - 1);
    }
    int find(size_t s, const void* key) const { // （錠の中で呼ぶ）
        for (int i = 0; i < WAYS; ++i)
            if (set_[s].used[i] && !std::memcmp(&key_[(s * WAYS + size_t(i)) * keyBytes_], key, keyBytes_)) return i;
        return -1;
    }

    const size_t keyBytes_, bytes_, faceBytes_;
    std::unique_ptr<Face[]> faces_;
    size_t sets_ = 1;
    std::unique_ptr<Set[]> set_;
    std::unique_ptr<unsigned char[]> key_, data_;
};

// 覚えを持つ評価器が継ぐ口。
struct Sharing {
    virtual ~Sharing() = default;
    // これから threads 本のスレッドが同じ木のために呼ぶ、と知らせる（何度呼んでもよい。計算の途中でもよい）。
    virtual void share(int threads) = 0;
    // Drop abandoned workspaces without releasing any active owner.
    virtual void reclaim() {}
    // Release the calling thread as well.
    virtual void leave() {}
};

} // namespace juraic::net::crew
