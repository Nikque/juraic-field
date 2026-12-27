#pragma once
// 常時思考：裏のスレッドで、1つの Search に試行を足し続ける。
//
// 決まり（古い根の答えを新しい組に当てないための作り）：
//   - 裏のスレッドは Search::think だけを呼び、答えは一切作らない（表に訪問が足されるだけ）。
//   - 答えは、呼んだ側が hold() で Search を借りて、「いまの根」で decide して作る。節は View の鍵で引くので、
//     別の局面に足した訪問は、この根の答えに混じらない。
//   - 根（Job）は World が指す組の写し（pairs）を自分で持つ。setup は Job より長生きすること（替える前に drop()）。
#include "net/search.h"
#include "net/thread.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace juraic::net {

class Ponder {
public:
    struct Job {
        std::vector<Pair> pairs;
        Root root; // root.world.seen は post の時に pairs へ付け直す
    };
    struct Counts {
        int64_t posts = 0, rounds = 0, sims = 0, errors = 0; // sims：think に頼んだ試行の和
    };
    // cap：1つの根に足す試行の上限（着いたら次の根まで休む）。
    Ponder(Search& search, int cap) : search_(search), cap_(cap), thread_([this] { work(); }) {}
    ~Ponder() {
        {
            Hold h(*this);
            quit_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }
    Ponder(const Ponder&) = delete;
    Ponder& operator=(const Ponder&) = delete;

    // Search を借りる。持っている間、裏のスレッドは Search に触らない。
    class Hold {
    public:
        explicit Hold(Ponder& p) : p_(p) {
            ++p_.wanted_; // （裏のスレッドが続けて取り直さないように、先に知らせる）
            lock_ = std::unique_lock<std::mutex>(p_.lock_);
        }
        ~Hold() {
            --p_.wanted_;
            lock_.unlock();
            p_.wake_.notify_all();
        }
        void post(std::unique_ptr<Job> job) {
            job->root.world.seen = job->pairs.data();
            p_.job_ = std::move(job), p_.spent_ = 0;
            ++p_.counts.posts;
        }
        void drop() { p_.job_.reset(); }
        Counts counts() const { return p_.counts; }

    private:
        Ponder& p_;
        std::unique_lock<std::mutex> lock_;
    };

private:
    void work() {
        std::unique_lock<std::mutex> g(lock_);
        for (;;) {
            wake_.wait(g, [this] { return quit_ || (job_ && !wanted_ && spent_ < cap_); });
            if (quit_) return;
            const int n = search_.params.batch > 0 ? search_.params.batch : 1;
            try {
                search_.think(job_->root, n);
                ++counts.rounds, counts.sims += n, spent_ += n;
            } catch (...) {
                ++counts.errors;
                search_.clear(); // （壊れた答えの混じった木を使い続けない）
                job_.reset();
            }
        }
    }

    Search& search_;
    const int cap_;
    std::mutex lock_;
    std::condition_variable wake_;
    std::atomic<int> wanted_{0};
    std::unique_ptr<Job> job_;
    Counts counts;
    int spent_ = 0;
    bool quit_ = false;
    Thread thread_;
};

// 時計を使わない常時思考：裏のスレッドを作らず、呼んだ側が毎フレーム step で決まった量を足す。
// 根の持ち方・上限・例外の扱いは Ponder と同じ。結果は呼び出しの順だけで決まる。
class FramePonder {
public:
    FramePonder(Search& search, int cap) : search_(search), cap_(cap) {}
    void post(std::unique_ptr<Ponder::Job> job) {
        job->root.world.seen = job->pairs.data();
        job_ = std::move(job), spent_ = 0;
        ++counts.posts;
    }
    void drop() { job_.reset(); }
    // このフレームに n 回まで足す。戻り値：頼んだ回数（根が無い・上限なら0）。
    int step(int n) {
        if (!job_ || spent_ >= cap_) return 0;
        n = n < cap_ - spent_ ? n : cap_ - spent_;
        if (n <= 0) return 0;
        try {
            // 裏のスレッドと同じく束の単位で呼ぶ（1回で呼ぶと、束の中の衝突の後の区切りがずれて、答えが変わる）。
            const int batch = search_.params.batch > 0 ? search_.params.batch : 1;
            for (int left = n; left > 0; left -= batch) search_.think(job_->root, left < batch ? left : batch);
            ++counts.rounds, counts.sims += n, spent_ += n;
            return n;
        } catch (...) {
            ++counts.errors;
            search_.clear(); // （壊れた答えの混じった木を使い続けない）
            job_.reset();
            return 0;
        }
    }
    Ponder::Counts counts;

private:
    Search& search_;
    const int cap_;
    std::unique_ptr<Ponder::Job> job_;
    int spent_ = 0;
};

} // namespace juraic::net
