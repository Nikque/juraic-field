#pragma once
// 考えるスレッド。macOS と Android では、std::thread のスタックが小さい（約0.5〜1MB）ので、Windows 版・Linux 版と同じ 8MB で作る。
#include <functional>
#include <memory>
#include <thread>
#include <vector>
#if defined(__APPLE__) || defined(__ANDROID__) || defined(LV50_OWN_THREADS)
#include <functional>
#include <memory>
#include <pthread.h>
#include <system_error>
#include <utility>

namespace juraic::net {
class Thread {
public:
    Thread() = default;
    template <class F, class = std::enable_if_t<!std::is_same_v<std::decay_t<F>, Thread>>> explicit Thread(F&& f) {
        auto work = std::make_unique<std::function<void()>>(std::forward<F>(f));
        pthread_attr_t how;
        int failed = pthread_attr_init(&how);
        if (!failed) {
            failed = pthread_attr_setstacksize(&how, size_t(8) << 20);
            if (!failed) failed = pthread_create(&id_, &how, run, work.get());
            pthread_attr_destroy(&how);
        }
        if (failed) throw std::system_error(failed, std::generic_category(), "thread");
        work.release(), on_ = true;
    }
    Thread(Thread&& o) noexcept : id_(o.id_), on_(std::exchange(o.on_, false)) {}
    Thread& operator=(Thread&& o) noexcept {
        if (on_) std::terminate(); // （std::thread と同じ）
        id_ = o.id_, on_ = std::exchange(o.on_, false);
        return *this;
    }
    ~Thread() {
        if (on_) std::terminate();
    }
    bool joinable() const { return on_; }
    pthread_t native_handle() const { return id_; }
    void join() {
        pthread_join(id_, nullptr);
        on_ = false;
    }

private:
    static void* run(void* p) {
        const std::unique_ptr<std::function<void()>> work(static_cast<std::function<void()>*>(p));
        (*work)();
        return nullptr;
    }
    pthread_t id_{};
    bool on_ = false;
};
} // namespace juraic::net
#else
namespace juraic::net {
using Thread = std::thread;
}
#endif

namespace juraic::net {
// 優先度の低いスレッドが、メモリーの確保・返しの錠を持ったまま順番を失うと、その錠を待つ優先度の高いスレッドまで止まる。
// そこで、低い優先度でするのは計算だけにし（Lowered）、大きい確保・返しの間は元へ戻す（Raised・RoomyVector）。
// lowerThread：このスレッドの優先度を下げる（真）・戻す（偽）。空のスレッドでは、どれも何もしない。
inline thread_local const std::function<void(bool)>* lowerThread = nullptr;
inline thread_local bool threadIsLow = false;
class Lowered {
public:
    Lowered() {
        if (lowerThread) (*lowerThread)(true), threadIsLow = true;
    }
    ~Lowered() {
        if (lowerThread) (*lowerThread)(false), threadIsLow = false;
    }
    Lowered(const Lowered&) = delete;
    Lowered& operator=(const Lowered&) = delete;
};
class Raised {
public:
    Raised() : was_(threadIsLow) {
        if (was_) (*lowerThread)(false), threadIsLow = false;
    }
    ~Raised() {
        if (was_) (*lowerThread)(true), threadIsLow = true;
    }
    Raised(const Raised&) = delete;
    Raised& operator=(const Raised&) = delete;

private:
    bool was_;
};
template <class T> struct RaisedAllocator {
    using value_type = T;
    static constexpr size_t BIG = 4096; // これより小さい物は、そのまま取る（バイト）
    RaisedAllocator() = default;
    template <class U> RaisedAllocator(const RaisedAllocator<U>&) {}
    T* allocate(size_t n) {
        if (!threadIsLow || n * sizeof(T) < BIG) return std::allocator<T>().allocate(n);
        const Raised up;
        return std::allocator<T>().allocate(n);
    }
    void deallocate(T* p, size_t n) {
        if (!threadIsLow || n * sizeof(T) < BIG) return std::allocator<T>().deallocate(p, n);
        const Raised up;
        std::allocator<T>().deallocate(p, n);
    }
    template <class U> bool operator==(const RaisedAllocator<U>&) const { return true; }
};
template <class T> using RoomyVector = std::vector<T, RaisedAllocator<T>>;
} // namespace juraic::net
