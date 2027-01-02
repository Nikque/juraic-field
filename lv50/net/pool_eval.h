#pragma once
// 葉を複数のスレッドで分けて評価する包み。名前は pool:<スレッド数>:<中の評価器>（呼んだスレッドも数に入る）。
// 中の評価器は、複数のスレッドから同時に1件ずつ呼ばれる（LNet の答えは、件数の区切りにもスレッドにも依らない）。
// 1つの束を分けている間にほかのスレッドから呼ばれた時は、そのスレッドが1本で計算する（待たせない・答えは同じ）。
#include "net/leaf_pool.h"
#include "net/thread.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#include <immintrin.h>
#endif

namespace juraic::net {

class PoolEvaluator : public Evaluator, public LeafPool {
public:
    // spinMicros：仕事を待つ側が、眠る前に回って待つ時間。
    PoolEvaluator(std::shared_ptr<Evaluator> inner, int threads, int spinMicros = 100) : inner_(std::move(inner)), spin_(spinMicros) {
        threads = std::clamp(threads, 1, 64);
        name_ = "pool" + std::to_string(threads) + ":" + inner_->name();
        try {
            for (int i = 1; i < threads; ++i) workers_.emplace_back([this] { work(); });
        } catch (...) { // （作れた分を終わらせてから投げ直す。動いているスレッドを持つ vector を壊すと、処理ごと落ちる）
            close();
            throw;
        }
    }
    ~PoolEvaluator() override { close(); }
    void eval(const Feat* in, int n, Eval* out) override { run(n, nullptr, nullptr, in, out); }
    void evalMade(int n, void (*make)(void*, int), void* ctx, const Feat* feats, Eval* out) override { run(n, make, ctx, feats, out); }
    const char* name() const override { return name_.c_str(); }
    bool fatalOrder() const override { return inner_->fatalOrder(); }
    int threads() const { return int(workers_.size()) + 1; }

private:
    // 仕事の札：上32ビット＝束の通し番号、次の16ビット＝件数、下16ビット＝次に取る番号。
    static constexpr uint64_t count(uint64_t w) { return w >> 16 & 0xFFFF; }
    static constexpr uint64_t next(uint64_t w) { return w & 0xFFFF; }

    static void relax() {
#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
        _mm_pause();
#else
        std::this_thread::yield();
#endif
    }
    void close() {
        quit_ = true;
        word_.fetch_add(uint64_t(1) << 32);
        word_.notify_all();
        for (Thread& t : workers_) t.join();
    }
    void one(int i) {
        try {
            if (make_) make_(ctx_, i);
            inner_->eval(in_ + i, 1, out_ + i);
        } catch (...) {
            std::lock_guard<std::mutex> g(errorLock_);
            if (!error_) error_ = std::current_exception();
        }
    }
    void take() {
        uint64_t w = word_.load(std::memory_order_acquire);
        while (next(w) < count(w)) {
            if (!word_.compare_exchange_weak(w, w + 1, std::memory_order_acq_rel, std::memory_order_acquire)) continue;
            // （札を取れた束は、この1件が終わるまで終わらないので、make_ などは変わらない）
            one(int(next(w)));
            if (left_.fetch_sub(1, std::memory_order_acq_rel) == 1) left_.notify_all();
            w = word_.load(std::memory_order_acquire);
        }
    }
    void run(int n, void (*make)(void*, int), void* ctx, const Feat* in, Eval* out) {
        std::unique_lock<std::mutex> g(busy_, std::try_to_lock);
        if (!g.owns_lock() || workers_.empty() || n < 2) {
            for (int i = 0; i < n; ++i) {
                if (make) make(ctx, i);
                inner_->eval(in + i, 1, out + i);
            }
            return;
        }
        for (int from = 0; from < n; from += 0xFFFF) {
            const int part = std::min(n - from, 0xFFFF);
            make_ = make, ctx_ = ctx, in_ = in + from, out_ = out + from;
            left_.store(part, std::memory_order_relaxed);
            word_.store((++serial_ << 32) | uint64_t(part) << 16, std::memory_order_release);
            word_.notify_all();
            take();
            wait(left_, [](int v) { return v == 0; });
        }
        if (error_) {
            std::exception_ptr e = error_;
            error_ = nullptr;
            std::rethrow_exception(e);
        }
    }
    // 少しの間は回って待ち、それから眠る。
    template <class T, class Done> void wait(std::atomic<T>& a, const Done& done) const {
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(spin_);
        for (int spins = 0;; ++spins) {
            const T v = a.load(std::memory_order_acquire);
            if (done(v)) return;
            if ((spins & 63) == 63 && std::chrono::steady_clock::now() >= until) a.wait(v, std::memory_order_acquire);
            else relax();
        }
    }
    void work() {
        while (!quit_) {
            take();
            wait(word_, [this](uint64_t w) { return quit_ || next(w) < count(w); });
        }
    }

    std::shared_ptr<Evaluator> inner_;
    const int spin_;
    std::string name_;
    std::mutex busy_, errorLock_;
    std::exception_ptr error_;
    std::atomic<uint64_t> word_{0};
    std::atomic<int> left_{0};
    std::atomic<bool> quit_{false};
    uint64_t serial_ = 0;
    void (*make_)(void*, int) = nullptr;
    void* ctx_ = nullptr;
    const Feat* in_ = nullptr;
    Eval* out_ = nullptr;
    std::vector<Thread> workers_;
};

// "pool:<数>:<中の名前>" を分ける。違う形なら偽。
inline bool poolName(const std::string& kind, int& threads, std::string& inner) {
    if (kind.rfind("pool:", 0) != 0) return false;
    const size_t colon = kind.find(':', 5);
    if (colon == std::string::npos) return false;
    threads = 0;
    for (size_t i = 5; i < colon; ++i) {
        if (kind[i] < '0' || kind[i] > '9') return false;
        threads = std::min(threads * 10 + (kind[i] - '0'), 1000);
    }
    inner = kind.substr(colon + 1);
    return threads >= 1 && !inner.empty();
}

} // namespace juraic::net
