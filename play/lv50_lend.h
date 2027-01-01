#pragma once
// Lv50 の席が使う大きい置き場の、使い終わりの見張り。
// 席は、考えるスレッドまで全部無くなるまで lend() の札を持つ。札が1枚も無い間が rest だけ続いたら、裏のスレッドが置き場を返す
// （すぐ次の対戦を始めた時は、前の物を使い、作り直しで待たせない）。
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace play::lv50 {
class Lender : public std::enable_shared_from_this<Lender> {
public:
    using Millis = std::chrono::milliseconds;
    // strip：置き場を外して渡す。錠の中で呼ぶので、短く終わり、lend を呼ばない事（捨てるのは錠の外）。空：使っている最中で、外せない（例外の時も、後でもう一度呼ぶ）。
    Lender(std::function<std::shared_ptr<void>()> strip, Millis rest) : strip_(std::move(strip)), rest_(rest) {}
    ~Lender() {
        {
            std::lock_guard<std::mutex> hold(lock_);
            quit_ = true;
        }
        wake_.notify_all();
        if (worker_.joinable()) worker_.join();
    }
    Lender(const Lender&) = delete;
    Lender& operator=(const Lender&) = delete;

    // 札。戻った時には、置き場は残っているか、もう外してあるかのどちらかで、持っている間は外さない。札は見張りより長く残ってよい。
    std::shared_ptr<void> lend() {
        auto card = std::shared_ptr<Lender>(shared_from_this());
        {
            std::lock_guard<std::mutex> hold(lock_);
            if (!worker_.joinable()) startWatchLocked();
            ++out_, due_.reset();
        }
        return std::shared_ptr<void>(static_cast<void*>(this), [card = std::move(card)](void*) { card->back(); }); // （作れない時は、その場で back が呼ばれる）
    }
    // 返すまでの間を替える。戻り値：前の値。
    Millis rest(Millis next) {
        std::lock_guard<std::mutex> hold(lock_);
        if (due_) due_ = *due_ - rest_ + next, wake_.notify_all();
        return std::exchange(rest_, next);
    }
    // 見張りを作れなかったまま最後の席が消えた時も、返す時刻はそのままに、画面の側で作り直す。
    void retryWatch() {
        std::unique_lock<std::mutex> hold(lock_, std::try_to_lock);
        if (hold && due_ && !worker_.joinable()) startWatchLocked();
    }
    // 出ている札の数。
    int lent() const {
        std::lock_guard<std::mutex> hold(lock_);
        return out_;
    }
    // 返した回数。
    int64_t returned() const {
        std::lock_guard<std::mutex> hold(lock_);
        return returned_;
    }

private:
    using Clock = std::chrono::steady_clock;
    void startWatchLocked() {
        try {
#ifdef LV50_START_WATCH
            worker_ = LV50_START_WATCH([this] { work(); });
#else
            worker_ = std::thread([this] { work(); });
#endif
        } catch (...) { // 作れない時は持ち続ける。画面の更新か次の貸し出しでまた試す
        }
    }
    void back() noexcept {
        std::lock_guard<std::mutex> hold(lock_);
        if (--out_) return;
        due_ = Clock::now() + rest_;
        wake_.notify_all();
    }
    std::shared_ptr<void> taken() const noexcept {
        try {
            return strip_();
        } catch (...) { // （メモリーが足りない時など。後でもう一度試す）
            return nullptr;
        }
    }
    void work() {
        std::unique_lock<std::mutex> hold(lock_);
        while (!quit_) {
            if (!due_) {
                wake_.wait(hold);
            } else if (const auto due = *due_; Clock::now() < due) {
                wake_.wait_until(hold, due);
            } else if (std::shared_ptr<void> gone = taken(); !gone) {
                due_ = Clock::now() + std::max(rest_, Millis(1));
            } else {
                due_.reset();
                hold.unlock();
                gone.reset();
                hold.lock();
                ++returned_;
            }
        }
    }

    const std::function<std::shared_ptr<void>()> strip_;
    mutable std::mutex lock_;
    std::condition_variable wake_;
    Millis rest_;
    std::optional<Clock::time_point> due_; // 返す時刻（空：貸しているか、もう返した）
    int out_ = 0;                          // 出ている札
    int64_t returned_ = 0;
    bool quit_ = false;
    std::thread worker_;
};
} // namespace play::lv50
