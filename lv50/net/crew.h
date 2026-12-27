#pragma once
// 何本かのスレッドで1つの木を読む時（SearchParams::threads が2以上。実機だけ）の部品：小さな錠と、全員で共有する覚え。
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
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

// 短い仕事を囲む錠。少し回って待ち、それから眠る（持ち主が芯を取り上げられても、待つ側が芯を使い続けない）。
class Latch {
public:
    void lock() {
        for (int k = 0; k < 100; ++k, relax()) {
            uint32_t was = 0;
            if (state_.load(std::memory_order_relaxed) == 0 && state_.compare_exchange_weak(was, 1, std::memory_order_acquire, std::memory_order_relaxed)) return;
        }
        while (state_.exchange(2, std::memory_order_acquire) != 0) state_.wait(2, std::memory_order_relaxed);
    }
    void unlock() {
        if (state_.exchange(0, std::memory_order_release) == 2) state_.notify_one();
    }

private:
    std::atomic<uint32_t> state_{0}; // 0 空き、1 使用中、2 使用中で、眠って待つ者がいる
};

// v が was と違う値になるまで、少し回ってから眠って待つ。
inline void waitChange(const std::atomic<uint32_t>& v, uint32_t was, int spins) {
    for (int k = 0; k < spins; ++k, relax())
        if (v.load(std::memory_order_acquire) != was) return;
    while (v.load(std::memory_order_acquire) == was) v.wait(was, std::memory_order_acquire);
}

// 全員で共有する覚え。中身は、組ごとの錠の中で写して渡し、写して受け取る（指す物を渡さないので、使っている間に消えない）。
// 鍵は全部のバイトを比べる。鍵が同じなら中身も1ビットも違わない物だけを入れる事（だれが作っても同じなので、だれの物を使ってもよい）。
class SharedStore {
public:
    static constexpr int WAYS = 4;
    // items：およその数（2のべきに切り下げる）、keyBytes・bytes：鍵と中身1つの大きさ。中身の場所は、初めて書くまで使われない。
    SharedStore(int items, size_t keyBytes, size_t bytes) : keyBytes_(keyBytes), bytes_(bytes) {
        while (sets_ * 2 * WAYS <= size_t(std::max(items, WAYS))) sets_ *= 2;
        set_ = std::make_unique<Set[]>(sets_), key_ = std::make_unique<unsigned char[]>(sets_ * WAYS * keyBytes_);
        data_ = std::unique_ptr<unsigned char[]>(new unsigned char[sets_ * WAYS * bytes_]);
    }
    // あれば read(中身) を呼んで真。
    template <class Read> bool get(const void* key, Read&& read) {
        asked.fetch_add(1, std::memory_order_relaxed);
        const size_t s = at(key);
        const Hold g(set_[s].latch);
        const int k = find(s, key);
        if (k < 0) return false;
        set_[s].used[k] = ++set_[s].now, found.fetch_add(1, std::memory_order_relaxed);
        read(static_cast<const unsigned char*>(&data_[(s * WAYS + size_t(k)) * bytes_]));
        return true;
    }
    // write(書く場所) で bytes 全部を書く。もうあれば（ほかの1本が同じ物を先に作った）何もしない。
    template <class Write> void put(const void* key, Write&& write) {
        const size_t s = at(key);
        const Hold g(set_[s].latch);
        if (find(s, key) >= 0) {
            twice.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        Set& t = set_[s];
        const size_t k = size_t(std::min_element(t.used, t.used + WAYS) - t.used); // 空き、無ければ、いちばん前に使った物
        std::memcpy(&key_[(s * WAYS + k) * keyBytes_], key, keyBytes_), t.used[k] = ++t.now;
        write(&data_[(s * WAYS + k) * bytes_]);
    }
    std::atomic<int64_t> asked{0}, found{0}, twice{0}; // 聞かれた数、あった数、2本が同じ物を作った数

private:
    struct alignas(64) Set {
        Latch latch;
        uint32_t now = 0, used[WAYS]{}; // used 0：空き
    };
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

    const size_t keyBytes_, bytes_;
    size_t sets_ = 1;
    std::unique_ptr<Set[]> set_;
    std::unique_ptr<unsigned char[]> key_, data_;
};

// 覚えを持つ評価器が継ぐ口：これから threads 本のスレッドが同じ木のために呼ぶ、と知らせる（何度呼んでもよい。計算の途中でもよい）。
struct Sharing {
    virtual ~Sharing() = default;
    virtual void share(int threads) = 0;
};

} // namespace juraic::net::crew
