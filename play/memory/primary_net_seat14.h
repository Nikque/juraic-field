#pragma once
#include "primary_play14.h"
#include <chrono>
#include <fstream>
#include <future>
#include <mutex>
#include <vector>

namespace play::realgame {

// net-seat.tsv の見出し。席の行（lv50_seat.cpp）と控えの行（下の rows）は、この列の数に合わせる。
inline constexpr char kPrimaryNetSeatHeader14[] =
    "session_round\tpair\tdecide_tick\tagent\tfrom\ttrials\tcarried\tvalue\ttop5\tbeam"
    "\tthird_frames\tswitched\tlock_diff\tspawn_diff\trebuilt\tfastest_off\tfixed"
    "\tfeed_us\tframe_us\tsignals\textra_reads"
    "\tway\tplaced\tbeam_arrived\tbeam_dropped\tearly_hit\tearly_miss\tair_way"
    "\tair_read\tair_depth\tair_lost\tair_gain\tread\trest_ms\troots\tframes"
    "\tmissed\twaited\trootless\tspawn_remade\tspawn_trued\n"; // 出る直前が見えず決め直した組：1、その時に答えを待ったフレーム、根が作れない：1 控えで答えた・2 答え無し。出る前に根を渡し直した数、World の盤を合わせた数

// 操作側が現役を持ち、この部品は交代相手を持つ。書き手だけが記録をファイルへ出す。
class PrimaryNetSeat14 {
    using Agent = juraic::ai::Agent;
    using Clock = std::chrono::steady_clock;
    std::unique_ptr<Agent> spare_;
    RealSeat14* seat_ = nullptr;
    PrimaryPlayer14* player_ = nullptr;
    std::unique_ptr<Agent>* active_ = nullptr;
    int me_ = 0, slow_ = 0;
    bool returning_ = false, newRound_ = false;
    uint32_t pending_ = 0; // 控えに替わる合図（SEAT_LEAVE14 の中）
    uint32_t noted_ = 0;   // 記録に残すだけの合図（標本の例外 1、操作の遅れ 4）
    std::optional<uint32_t> deferredPair_;
    std::optional<uint32_t> lastTick_, lastLocked_;
    // 停止を挟んでも、同じ局の途中からなら控えを続ける。
    struct Interrupted {
        int me;
        uint32_t tick, locked;
        uint64_t round;
        uint32_t signals;
    };
    std::optional<Interrupted> interrupted_;
    uint64_t sessionRound_ = 0;
    std::vector<std::future<void>> retired_;
    // 操作の糸が積み、書く糸がまとめて取り出して順を戻す。
    struct Record {
        Record* next = nullptr;
        std::string rows, message;
        int64_t frame = -1;
        bool away = false;
        int level = 50;
    };
    std::atomic<Record*> records_{nullptr};
    void post(Record& record) noexcept {
        auto* row = new (std::nothrow) Record(std::move(record));
        if (!row) return;
        row->next = records_.load(std::memory_order_relaxed);
        while (!records_.compare_exchange_weak(row->next, row, std::memory_order_release,
                                               std::memory_order_relaxed)) {}
    }

    Record* takeRecords() {
        Record* first = nullptr;
        auto* row = records_.exchange(nullptr, std::memory_order_acquire);
        while (row) {
            auto* next = row->next;
            row->next = first;
            first = row;
            row = next;
        }
        return first;
    }
    int fastestStates_ = 0;
    std::optional<int> sparePair_;
    int64_t spareTick_ = -1;
    bool spareReads_ = false;
    SpareFill14 fill_;

    // 控えが打つ間だけ、控えの道の、何も押さないフレームを埋める。
    void refine() {
        fill_.limitMicros = stoppedClock ? stoppedMicros : 8000;
        if (returning_ && fillSpare)
            player_->refineButtons([this](const juraic::ai::Observation& o, uint8_t buttons) { return fillSpareFrame14(**active_, o, buttons, fill_); });
        else player_->refineButtons({});
    }

    void watch() {
        auto* a = dynamic_cast<juraic::ai::PlacementAgent*>(active_->get());
        if (!a) return;
        // 列が分からないおじゃまの上では、早い道を切ったままにする。
        if (a->thinking != juraic::ai::Thinking::AtOnce || a->ahead != 1 ||
            !a->ordinaryFastest || a->fastestStates != fastestStates_ ||
            a->fastestAhead || a->fastestAgain || a->askInAir || a->retryInAir ||
            a->searchWhileSecond || a->againFresh || a->holdKeepsWay || a->cutStale ||
            !a->holdSecond || !a->waitQuickLock || a->tapHold != 1) {
            const bool fastest = a->fastestWays;
            seat_->settle();
            a->fastestWays = fastest;
            ++seat_->fixed;
        }
    }

    void collect(bool last = true) {
        if (!seat_) return;
        Record record;
        seat_->rows(last ? 0 : sessionRound_, record.rows);
        if (!record.rows.empty()) post(record);
    }

    void exchange(bool starting) {
        std::swap(*active_, spare_);
        player_->takeAgent(**active_, true, starting);
        returning_ = !returning_;
        refine();
        sparePair_.reset();
        try {
            Record record;
            record.away = returning_;
            record.level = seat_->netLevel;
            record.frame = screenFrame ? screenFrame->load(std::memory_order_relaxed) : -1;
            record.message = returning_ ? "合図 " + std::to_string(pending_) : "";
            post(record);
        } catch (...) {
            // 記録の失敗で交代を止めない。
        }
        deferredPair_.reset();
        pending_ = noted_ = 0;
        slow_ = 0;
    }

    // 新しい局の頭では、何度替わっていても必ず Lv50 に戻す。
    void restore(bool starting) {
        if (!seat_ || !returning_) return;
        exchange(starting);
        seat_->clearSignals();
    }

    void beforeStep(const PrimarySample14& sample, bool starting) {
        const auto& pose = sample.seat[size_t(me_)]->pose;
        // 局の頭（準備中の標本か、数えが戻った後の最初の局）。同じ頭を、局の途中の結び直しでもう一度使わない。
        if (starting && (newRound_ || PrimaryObserver14::ready(pose))) {
            newRound_ = false;
            lastTick_.reset();
            lastLocked_.reset();
            restore(true);
            pending_ = noted_ = 0;
            seat_->clearSignals(); // 交代しないまま終えた局の訳を、次の局の行に残さない
            deferredPair_.reset();
            slow_ = 0;
        }
        if (!seat_ || returning_) return;
        if (!starting) pending_ |= seat_->fallback() & SEAT_LEAVE14;
        if (const auto& mine = player_->observedSelf();
            pending_ && !pose.operating && (mine.phase == juraic::Phase::Next || (deferredPair_ && pose.lockedPairs > *deferredPair_))) {
            // wait は最初に動かせるフレームまで。手に出るのはその一つ前。
            // 延ばすのは1組だけ：延ばした組が固定したら、残りがどれだけでも替わる（壊れた席に打たせ続けない）。連鎖や落下の途中は、Next になるのを待つ。
            if (!deferredPair_ && mine.wait - 1 < 12) deferredPair_ = pose.lockedPairs;
            if (!deferredPair_ || pose.lockedPairs > *deferredPair_) {
                seat_->signals |= pending_;
                seat_->suspend();
                exchange(starting);
                return;
            }
        }
        watch();
    }

    void retire(std::unique_ptr<Agent> agent) {
        if (!agent) return;
        retired_.push_back(std::async(std::launch::async, [gone = std::move(agent)]() mutable {
            gone.reset();
        }));
    }

public:
    std::function<void(const std::string&)> status;
    std::function<void(int64_t, const std::string&)> event;
    std::atomic<int64_t>* screenFrame = nullptr;
    ~PrimaryNetSeat14() { stop(); }
    bool stoppedClock = false;
    bool fillSpare = true; // 切るのは試験だけ
    int64_t stoppedMicros = 0; // stoppedClock の時の、控えの埋め方の時間の上限（0：無し。付けるのは試験だけ）
    const SpareFill14& spareFill() const { return fill_; }
    bool enabled() const { return seat_ != nullptr; }
    bool returning() const { return returning_; }
    bool canUseFar() const { return seat_ && seat_->netLevel == 51; }
    // 先の組を読み取れないので、普通の重みで打っている。1組目を待つ間は数えない（窓がそろう、1組目の出る前のフレームまでは、まだ読めないのが普通）。
    bool farFallback() const {
        if (!seat_ || returning_ || !seat_->farFallback()) return false;
        const auto& mine = player_->observedSelf();
        return mine.moves || mine.phase != juraic::Phase::Next;
    }
    bool usingFar() const { return seat_ && !returning_ && seat_->usingFar(); }
    int64_t farFallbackPairs() const { return seat_ ? seat_->farFallbackPairs() : 0; }
    // 局の準備の間（両席とも時計が0のまま2秒あまり止まり、その間は新しい標本が来ないか、来ても同じ時計）に呼ぶ：席に読み続けさせる。last：最後の標本。
    void waiting(const PrimarySample14& last) {
        if (!seat_ || returning_ || !player_->playingRound()) return;
        for (const auto& one : last.seat)
            if (!one || !PrimaryObserver14::ready(one->pose)) return;
        seat_->waiting();
    }
    // 画面側の準備の後に呼ぶ。控えは、速さ測り（最初の startRound の中）を操作の糸が始まる前に済ませる。
    void begin(std::unique_ptr<Agent>& active, std::unique_ptr<Agent> spare, int me, bool cancel, int level = 50) {
        // 席を使わない始め方（別のレベル）では、止めた局の控えの印を残しておく
        const auto interrupted = spare ? std::exchange(interrupted_, std::nullopt) : std::nullopt;
        active_ = &active;
        me_ = me;
        const bool resume = interrupted && interrupted->me == me;
        if (!spare) return;
        seat_ = dynamic_cast<RealSeat14*>(active.get());
        if (!seat_) {
            if (status) status("Lv" + std::to_string(level) + " を使えません");
            seat_ = nullptr;
            active = std::move(spare);
            preparePrimaryAgent14(active.get(), cancel);
            return;
        }
        // 局の状態は、交代の時の startRound で作り直す。
        spare->startRound(me, 1);
        spare_ = std::move(spare);
        seat_->begin(me, cancel);
        if (auto* a = dynamic_cast<juraic::ai::PlacementAgent*>(active.get()))
            fastestStates_ = a->fastestStates;
        if (resume) {
            lastTick_ = interrupted->tick;
            lastLocked_ = interrupted->locked;
            seat_->signals = interrupted->signals;
            std::swap(active, spare_);
            returning_ = true;
        }
        if (status) status(resume ? "合図 " + std::to_string(seat_->signals) : "");
    }

    void attach(PrimaryPlayer14& player) {
        if (!seat_) return;
        player_ = &player;
        player.beforeStep = [this](const PrimarySample14& s, bool starting) { beforeStep(s, starting); };
        player.onEnded = [this] { newRound_ = true; restore(true); };
        refine();
    }

    // 最新の標本だけで操作する。席の観測には途中の標本も欠かさない。
    uint8_t frame(PrimaryPlayer14& player, const std::vector<PrimarySample14>& fresh,
                  const std::array<int, 2>& waiting) {
        if (!seat_) return player.frame(fresh.back(), waiting);
        const auto start = Clock::now();
        for (const auto& sample : fresh) {
            try {
                if (seat_) seat_->feed(sample);
            } catch (...) {
                noted_ |= 1;
            }
            if (&sample != &fresh.back() && player.endedSample(sample)) {
                newRound_ = true;
                restore(true);
            }
            const auto& own = sample.seat[size_t(me_)];
            if (!own || !PrimaryObserver14::playing(own->pose)) continue;
            const auto& pose = own->pose;
            if (lastTick_ && (pose.count108 < *lastTick_ || pose.lockedPairs < *lastLocked_))
                newRound_ = true;
            lastTick_ = pose.count108;
            lastLocked_ = pose.lockedPairs;
        }
        const auto fed = Clock::now();
        if (seat_) seat_->extraReads = primaryListedPairs14.load() || primaryGarbageRandom14.load() ||
                                      primaryInputSeat14.load() >= 0;
        const bool playingSeat = seat_ && !returning_;
        const auto buttons = player.frame(fresh.back(), waiting);
        this->waiting(fresh.back()); // （同じ時計の標本では、席の frame は呼ばれない）
        const auto end = Clock::now();
        if (playingSeat && !returning_) {
            seat_->fastestOff = player.fastestOff;
            seat_->feedUs += std::chrono::duration_cast<std::chrono::microseconds>(fed - start).count();
            seat_->frameUs += std::chrono::duration_cast<std::chrono::microseconds>(end - fed).count();
            if (!stoppedClock && end - start > std::chrono::milliseconds(12) && ++slow_ >= 2) noted_ |= 4;
            // 局の外の標本では、席の合図は前の局の物のまま（次の startRound まで残る）。
            if (player.playingRound()) {
                const uint32_t signals = seat_->fallback();
                pending_ |= signals & SEAT_LEAVE14;
                seat_->signals |= signals | noted_ | pending_;
            }
        } else if (returning_ && player.foreseenWhole()) {
            const auto& o = player.foreseen();
            const auto& p = o.self();
            auto* agent = dynamic_cast<juraic::ai::PlacementAgent*>(active_->get());
            if (agent && agent->targetPlacement() >= 0 &&
                (p.phase == juraic::Phase::Control || (p.phase == juraic::Phase::Next && p.wait == 1))) {
                const int pair = p.nextPair - int(p.phase == juraic::Phase::Control);
                if (pair >= 0 && pair != sparePair_) {
                    sparePair_ = pair;
                    spareTick_ = o.frame;
                    spareReads_ = seat_->extraReads;
                }
            }
        }
        return buttons;
    }

    void rows(uint64_t sessionRound) {
        if (sessionRound) sessionRound_ = sessionRound;
        if (!seat_) return; // （レベル変更で席を外した後。控えの行は replace が書いてある）
        collect(!sessionRound);
        spareRow();
    }

    void spareRow() {
        if (spareTick_ >= 0 && sparePair_) {
            Record record;
            auto& rows = record.rows;
            rows += std::to_string(sessionRound_) + "\t" + std::to_string(*sparePair_) + "\t" +
                        std::to_string(spareTick_) + "\tLv39Ex";
            for (int i = 0; i < 15; ++i) rows += "\t-";
            rows += "\t" + std::to_string(seat_->signals) + "\t" + std::to_string(spareReads_);
            for (int i = 0; i < 20; ++i) rows += "\t-"; // 席だけの欄（使った道・先読み・空中の読み足し・読んだ量・決め直し・照らし合わせ）
            rows += "\n";
            post(record);
            spareTick_ = -1;
        }
    }

    void write(std::ostream& out) {
        bool wrote = false;
        for (auto* next = takeRecords(); next;) {
            std::unique_ptr<Record> record(next);
            next = record->next;
            if (!record->rows.empty()) {
                out << record->rows;
                wrote = true;
                continue;
            }
            if (status) status(record->message);
            const auto line = record->away ? "席　Lv39Ex　" + record->message : "席　Lv" + std::to_string(record->level) + "　新しい局で復帰";
            if (event) event(record->frame, line);
        }
        if (wrote) out.flush();
    }

    // 交代中は席が控えにいる。両方とも操作側の外で片づける。
    void replace(std::unique_ptr<Agent> old) {
        if (seat_) {
            collect();
            spareRow();
            player_->beforeStep = {};
            player_->onEnded = {};
            player_->refineButtons({});
            seat_ = nullptr;
            retire(std::move(spare_));
            // 控えへ交代したままレベルを替えた時に、無くなった席を指す道を残さない
            returning_ = newRound_ = false;
            pending_ = noted_ = 0, slow_ = 0, spareTick_ = -1;
            deferredPair_.reset(), sparePair_.reset();
        }
        retire(std::move(old));
    }

    void stop() {
        for (auto* row = takeRecords(); row;) {
            auto* next = row->next;
            delete row;
            row = next;
        }
        for (auto& job : retired_) job.wait();
        retired_.clear();
        if (seat_ && returning_ && lastTick_ && lastLocked_)
            interrupted_ = Interrupted{me_, *lastTick_, *lastLocked_, sessionRound_, seat_->signals};
        spare_.reset();
        seat_ = nullptr;
        active_ = nullptr;
        player_ = nullptr;
        returning_ = newRound_ = false;
        pending_ = noted_ = 0;
        slow_ = 0;
        sessionRound_ = 0;
        deferredPair_.reset();
        lastTick_.reset();
        lastLocked_.reset();
        sparePair_.reset();
        spareTick_ = -1;
        fill_ = {};
    }
};
} // namespace play::realgame

