#pragma once
// ボタン列の先作り。自分の盤が決まったら、訪問の多い手から順に、次の組の道を別のスレッドで作っておく。
//
//   prepare(盤, 組, 手の順位)     操作スレッドから。待たない。同じ盤なら作った分を残して順番と組を足す。盤が替われば前の分は捨てる。
//   take(盤, 組, 手, 列)          操作スレッドから。待たない。今の盤・組・出現の姿の列があれば写して true、無ければ false。
//
// prepare・take・clear は1本のスレッド（操作スレッド）だけが呼ぶ。作る側は1本で、鍵は使わない。
// 道は ai::InputPlanner::planSure（tapHold=1、不確かな升なし）と同じ手順：まっすぐ（無ければ打ち直しの探索）の道を出し、
// それより早く終わる道を ai::FastestSearch が見つけたら替える。早い道の探索は、盤が替わればすぐやめる。
// 道は盤と出現の姿と時計で決まり、組の色には依らない。組は、頼まれた組にだけ返すために持つ。
// noWaits（既定は入）：読み落とし中にも下が残るよう、全フレームで下を押す道だけを返す。
// 先に元の列に下を足して試し、届かない時はまっすぐの道と下を押す探索を試す。
// 下を押す道が見つからない列は返さない（waited に数える）。
// InputPlanner::planSure の頭で、この部品の列をもらえるのは、次が全部そろう時だけ（ほかの時は守りの道を通り抜ける）：
//   tapHold==1、unsure13==0 と unsure14==0、downWhenPlaced が切、waitQuickLock が入、速さと時計がこの部品と同じ。
// 差し替えは、回転を受けない間（quickLock）に回転を新しく押す列を採らない（早い道の探索と同じ決まり）。
//
// 席（real/net_seat.h）が、決めた手の道を選ぶ順（ownWay・otherWay）も、ここに置く：
//   ① 全フレームで下を押す道　② 選んだ手の、元の道（下を離すフレームを含む）に waits::fill を掛けた物。何も押さないフレームが残れば使わない
//   ③ 網の控えの次の手（①の道があり、窒息しない物）　④ 列の近い手（①の道があり、窒息しない物。3列目に触れる手は後回し、同じ近さは番号の小さい方）
//   ⑤ 窒息する手しか届かない時だけ、その中で④と同じ順（どこへも行かないと、3列目へまっすぐ落ちる）
// 実時間の空中の引き直しは、時間の上限（Deadline）付きの timedWay・otherWay を使う。順は同じで、探す順だけが違う（①を先に探す）。
#include "ai/input.h"
#include "net/thread.h"
#include "net/world.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace juraic::net::plan {

struct PlanConfig {
    ai::InputSettings settings; // fastestStates＝早い道の探索の状態の上限
    int speedPercent = 100;
    bool noWaits = true;          // 下を押す道に限る
    std::function<void()> onStart; // 作るスレッドの始めに1回（優先度・置き場の指定用。無くてよい）
    PlanConfig() {
        settings.tapHold = 1;
        settings.waitQuickLock = true; // （preparePrimaryAgent14 と同じ）
        settings.fastest = true;
        settings.fastestStates = 4000;
    }
};

// 時間の上限。cut：過ぎたので、まだ探せる所を残してやめた。
struct Deadline {
    std::chrono::steady_clock::time_point until{};
    bool cut = false;
    bool stops() { return cut = cut || std::chrono::steady_clock::now() >= until; } // （まだ探す物がある時に聞く）
};

namespace waits {

// 列を流した結果。lock・check は出た瞬間のフレームを0とする。
struct Result {
    bool ok = false; // 最後のボタンで目当てに固定した
    int lock = -1, check = -1;
    int idle = 0; // 落ちられる姿で何も押さないフレーム
    int downless = 0, soft = 0;
    int locked = 0; // 回転を受けない間（quickLock）に回転を新しく押した回数
};

inline int checkOf(const GameField& field, Placement target, const PairControl& locked, int lock, const Timing& timing) {
    GameField settled = field;
    const PlaceResult drop = place(settled, target, Pair{GARBAGE, GARBAGE});
    return lock + timing.lockToCheck(drop.split, drop.lockY, drop.split ? 0 : restedFrames(locked, timing));
}

inline Result run(const GameField& field, PairControl p, Placement target, const Timing& timing, int speedPercent, const std::vector<uint8_t>& buttons) {
    Result r;
    const detail::Cells cells(field);
    size_t i = 0;
    for (; i < buttons.size() && !p.locked; ++i) {
        if (!buttons[i] && cells.canStepDown(p)) ++r.idle;
        if (p.quickLock && (buttons[i] & (BTN_CW | BTN_CCW) & ~p.held)) ++r.locked;
        const bool down = (buttons[i] & BTN_DOWN) != 0;
        r.soft += stepPair(p, cells, buttons[i], timing, speedPercent).dropBonus;
        // 読み落とすと前の入力が続く。接地中も下を離さない。
        if (!down) ++r.downless;
    }
    if (!p.locked || i != buttons.size() || p.x != target.x || p.dir != target.dir) return r;
    r.ok = true, r.lock = int(i) - 1, r.check = checkOf(field, target, p, r.lock, timing);
    return r;
}

// 何も押さないフレームを、何かを押すフレームに差し替える（1つで足りなければ、もう1フレームも一緒に）。
// その後、下を押していないフレームに下を足す。どれも固定と確かめのフレームが元と同じ物だけを採る。
// 戻り値：差し替えた後に残った、何も押さないフレームの数。
// tries：もう1フレームも一緒に替える輪で、流し直す回数の上限（負：無し）。1つの空きに、最大で長さ×17×17回になる。
inline int fill(const GameField& field, const PairControl& pose, Placement target, const Timing& timing, int speedPercent, std::vector<uint8_t>& buttons, int tries = -1, Deadline* limit = nullptr) {
    Result now = run(field, pose, target, timing, speedPercent, buttons);
    if (!now.ok) return now.idle;
    // 下を押す形から先に。0（何も押さない）は入れない。
    std::array<uint8_t, 17> any{};
    int count = 0;
    for (const uint8_t down : {uint8_t(BTN_DOWN), uint8_t(0)})
        for (const uint8_t side : {uint8_t(0), uint8_t(BTN_LEFT), uint8_t(BTN_RIGHT)})
            for (const uint8_t turn : {uint8_t(0), uint8_t(BTN_CW), uint8_t(BTN_CCW)})
                if (down | side | turn) any[size_t(count++)] = uint8_t(down | side | turn);
    std::vector<uint8_t> trial;
    const auto take = [&](int less) {
        const Result r = run(field, pose, target, timing, speedPercent, trial);
        if (!r.ok || r.locked > now.locked || r.lock != now.lock || r.check != now.check || r.idle > now.idle - less) return false;
        buttons.swap(trial), now = r;
        return true;
    };
    for (size_t i = 0; i < buttons.size() && now.idle; ++i) {
        if (buttons[i]) continue;
        for (int k = 0; k < count; ++k) {
            trial = buttons, trial[i] = any[size_t(k)];
            if (take(1)) break;
        }
    }
    for (size_t i = 0; tries && i < buttons.size() && now.idle; ++i) {
        if (buttons[i]) continue;
        bool done = false;
        for (size_t j = 0; j < buttons.size() && !done; ++j)
            for (int k = 0; k < count && !done && j != i; ++k)
                for (int m = 0; m < count && !done && tries && !(limit && limit->stops()); ++m) {
                    if (tries > 0) --tries;
                    trial = buttons, trial[i] = any[size_t(k)], trial[j] = any[size_t(m)];
                    done = take(1);
                }
    }
    for (size_t i = 0; i < buttons.size(); ++i) {
        if (buttons[i] & BTN_DOWN) continue;
        trial = buttons, trial[i] |= BTN_DOWN;
        take(0);
    }
    return now.idle;
}

// Supply a lower bound only for known clocks and poses in the table. Keep the bound alive during the search.
// Allow extra states for the change in search order, especially for small midair searches.
// False means no path can finish within the frame limit.
inline bool mayEnd(ai::FastestSearch& search, WayBound& bound, const GameField& field, const PairControl& pose, Placement target, const Timing& timing, int speed, int limit) {
    struct Clock {
        Timing timing{};
        int speed = -1;
        bool known = false;
    };
    static thread_local Clock last;
    if (last.speed != speed || std::memcmp(&last.timing, &timing, sizeof(Timing))) {
        std::memcpy(&last.timing, &timing, sizeof(Timing));
        last.speed = speed, last.known = env::knownMoves(env::routeTiming(timing), speed);
    }
    search.bound = nullptr;
    if (search.estimate(field, pose, target, timing, speed) > limit) return false;
    if (!last.known || pose.y < 0 || pose.y >= ROW_14) return true;
    search.maxStates += std::max(search.maxStates / 8, std::min(search.maxStates, 600) * 2 / 3);
    bound.set(field, target, timing, std::min(limit, 250)); // （1バイトで持つ）
    search.bound = &bound;
    return bound(pose) <= limit;
}

// まず元の道をそのまま検証し、下を付けるだけで間に合えば採る。
inline bool withDown(const GameField& field, const PairControl& pose, Placement target, const Timing& timing, int speed,
                     const std::vector<uint8_t>& original, ai::InputPath& out) {
    std::vector<uint8_t> buttons = original;
    for (uint8_t& b : buttons) b |= BTN_DOWN;
    const Result played = run(field, pose, target, timing, speed, buttons);
    if (!played.ok || played.downless || played.locked) return false;
    out.buttons = std::move(buttons), out.softDropRows = played.soft;
    return true;
}

// 手元の道が使えない場合だけ、下を押し続けて届く道を探す。届かなければ呼び手が別の置き先を選ぶ。
inline bool requireDown(const GameField& field, const PairControl& pose, Placement target, const Timing& timing, int speed,
                        ai::InputPath& out, int states, const std::atomic<bool>* stop = nullptr, Deadline* limit = nullptr) {
    const Result before = run(field, pose, target, timing, speed, out.buttons);
    if (before.ok && !before.downless && !before.locked) return true;
    ai::InputPath best;
    Result result;
    const auto consider = [&](const std::vector<uint8_t>& buttons) {
        const Result played = run(field, pose, target, timing, speed, buttons);
        if (!played.ok || played.downless || played.locked) return;
        if (result.ok && (result.check < played.check || (result.check == played.check && result.lock <= played.lock))) return;
        best.buttons = buttons, best.softDropRows = played.soft, result = played;
    };
    ai::InputPath trial;
    if (before.ok && withDown(field, pose, target, timing, speed, out.buttons, trial)) consider(trial.buttons);
    if (!result.ok || result.check > before.check) {
        ai::InputPlanner straight;
        straight.waitQuickLock = true;
        ai::InputPath direct;
        if (straight.plan(field, pose, target, timing, speed, direct) &&
            withDown(field, pose, target, timing, speed, direct.buttons, trial)) consider(trial.buttons);
    }
    // 同じ手に届いても、着地の残りが長くなれば、別の道を探す。
    if (!result.ok || (before.ok && result.check > before.check)) {
        ai::FastestSearch search;
        search.downOnPath = true, search.maxStates = states, search.stop = stop;
        if (limit) search.until = limit->until;
        WayBound bound;
        const int latest = std::max(64, before.check + 16);
        int soft = 0, end = 0;
        if (mayEnd(search, bound, field, pose, target, timing, speed, latest) && search.find(field, pose, target, timing, speed, latest, trial.buttons, soft, end))
            consider(trial.buttons);
        out.states += search.states;
        if (limit) limit->cut = limit->cut || search.timedOut;
    }
    if (!result.ok) return false;
    out.buttons = std::move(best.buttons), out.softDropRows = best.softDropRows;
    return true;
}

// 今の姿から、全フレームで下を押して、一番早く終わる道。早い道の探索は1回だけ（空中で、操作スレッドが引いてみる時に使う）。
// A state or time limit leaves the existence of a path uncertain.
inline bool quickestDown(const GameField& field, const PairControl& pose, Placement target, const Timing& timing,
                         int speed, int states, ai::InputPath& out, Deadline* limit = nullptr, bool* unsure = nullptr) {
    ai::InputPlanner straight;
    straight.waitQuickLock = true;
    ai::InputPath direct;
    out.buttons.clear(), out.softDropRows = 0;
    bool ok = straight.plan(field, pose, target, timing, speed, direct) && withDown(field, pose, target, timing, speed, direct.buttons, out);
    const int now = ok ? ai::FastestSearch::over(field, pose, out.buttons, timing, speed) : 0;
    ai::FastestSearch search;
    search.downOnPath = true, search.maxStates = states;
    if (limit) search.until = limit->until;
    WayBound bound;
    const int latest = ok ? now - 1 : 64;
    int soft = 0, end = 0;
    if (latest > 0 && mayEnd(search, bound, field, pose, target, timing, speed, latest) && search.find(field, pose, target, timing, speed, latest, direct.buttons, soft, end)) {
        const Result played = run(field, pose, target, timing, speed, direct.buttons);
        if (played.ok && !played.downless && !played.locked) out.buttons = std::move(direct.buttons), out.softDropRows = played.soft, ok = true;
    }
    if (limit) limit->cut = limit->cut || search.timedOut;
    if (unsure) *unsure = search.gaveUp;
    return ok;
}

} // namespace waits

// ---- 決めた手の道を選ぶ順（頭の注の①〜⑤） -------------------------------------------------------------------------------

enum class Kind : uint8_t { None = 0, Down = 1, Loose = 2, Next = 3, Near = 4, Doomed = 5 };

// ②で、2フレームを一緒に替えて流し直す回数の上限（操作スレッドで回すので、時間を抑える）。
inline constexpr int FILL_TRIES = 4000;

// ①②：選んだ手そのものの道。path は、元の道（ai::InputPlanner::planSure。無ければ空）を入れて渡し、使う道を受け取る。None の時は空にする。
inline Kind ownWay(const GameField& field, const PairControl& pose, int id, const Timing& timing, int speed, int states, ai::InputPath& path) {
    const Placement target = placement(id);
    if (waits::requireDown(field, pose, target, timing, speed, path, states)) return Kind::Down;
    // （requireDown は、道が無い時 path.buttons を変えない）
    if (!path.buttons.empty()) {
        waits::fill(field, pose, target, timing, speed, path.buttons, FILL_TRIES);
        const waits::Result played = waits::run(field, pose, target, timing, speed, path.buttons);
        if (played.ok && !played.idle && !played.locked) return path.softDropRows = played.soft, Kind::Loose;
    }
    path.buttons.clear(), path.softDropRows = 0;
    return Kind::None;
}

// ①②を、limit までの時間で（実時間の空中の引き直し）。①を先に、早い道の探索1回で探し、無い時だけ②を探す。
// 時間が来たら、それまでに見つけた一番早い①。無ければ None（limit.cut が立つ）。
// none：①の道が無いと分かった手（番号の旗）。下を押して下がる間は、後で届くようにはならないので、もう探さない。
// settings：②の元の道（ai::InputPlanner::planSure）の設定。
inline Kind timedWay(const GameField& field, const PairControl& pose, int id, const Timing& timing, int speed, int states, const ai::InputSettings& settings, Deadline& limit, unsigned& none, ai::InputPath& path) {
    const Placement target = placement(id);
    if (!(none >> id & 1)) {
        bool unsure = false;
        if (waits::quickestDown(field, pose, target, timing, speed, states, path, &limit, &unsure)) return Kind::Down;
        if (!limit.cut && !unsure) none |= 1u << id;
    }
    ai::InputPlanner planner;
    static_cast<ai::InputSettings&>(planner) = settings;
    planner.fastest = false;
    if (!limit.cut && planner.planSure(field, pose, target, timing, speed, path)) {
        const int now = ai::FastestSearch::ends(field, pose, path.buttons, timing, speed);
        ai::FastestSearch search;
        search.maxStates = settings.fastestStates, search.until = limit.until;
        WayBound bound;
        ai::InputPath sooner;
        int end = 0;
        if (settings.fastest && now > 1 && waits::mayEnd(search, bound, field, pose, target, timing, speed, now - 1) && search.find(field, pose, target, timing, speed, now - 1, sooner.buttons, sooner.softDropRows, end)) path.buttons = std::move(sooner.buttons);
        limit.cut = limit.cut || search.timedOut;
        waits::fill(field, pose, target, timing, speed, path.buttons, FILL_TRIES, &limit);
        const waits::Result played = waits::run(field, pose, target, timing, speed, path.buttons);
        if (played.ok && !played.idle && !played.locked) return path.softDropRows = played.soft, played.downless ? Kind::Loose : Kind::Down;
    }
    path.buttons.clear(), path.softDropRows = 0;
    return Kind::None;
}

// id に置くと窒息するか（消える分は消してから見る）。色の分からない組は、消えない {GARBAGE, GARBAGE} で見る。
inline bool suffocates(GameField field, int id, Pair pair) {
    juraic::place(field, placement(id), pair.axis == EMPTY || pair.child == EMPTY ? Pair{GARBAGE, GARBAGE} : pair);
    for (Wave wave; stepWave(field.f, wave, false);) {}
    return field.dead();
}

struct Other {
    Kind kind = Kind::None;
    int id = -1;
};
// ③〜⑤：選んだ手へ行けない時に、代わりに置く手とその道。order：網の控えの手をよい順に（id が入っていてもよい）。
// states は、全部の手の探索の合計の上限（手ごとに使うと、操作スレッドで12ミリ秒を超え得る）。使い切った後も、まっすぐの道に下を足して届く手は見つける。
// limit・none：timedWay と同じ（2つ一緒に渡す。空：時間の上限は無い）。時間が来るまでに届く手が無ければ None。
inline Other otherWay(const GameField& field, const PairControl& pose, int id, Pair pair, const Timing& timing, int speed, int states,
                      const int* order, int count, ai::InputPath& path, Deadline* limit = nullptr, unsigned* none = nullptr) {
    const unsigned legal = legalPlacements(field);
    unsigned tried = 1u << id | (none ? *none : 0); // （同じ姿・同じ手の全下押しの道は、ownWay で探して無かった）
    int left = states;
    const auto reach = [&](int other) {
        ai::InputPath trial;
        tried |= 1u << other;
        if (limit && limit->stops()) return false;
        const bool found = waits::requireDown(field, pose, placement(other), timing, speed, trial, left, nullptr, limit);
        left = std::max(0, left - trial.states);
        if (!found && none && left > 0 && !limit->cut) *none |= 1u << other;
        if (!found) return false;
        path = std::move(trial);
        return true;
    };
    unsigned dead = 0;
    for (int other = 0; other < PLACEMENTS; ++other)
        if ((legal >> other & 1) && suffocates(field, other, pair)) dead |= 1u << other;
    for (int k = 0; k < count; ++k) {
        const int other = order[k];
        if (other >= 0 && other < PLACEMENTS && (legal & ~dead & ~tried) >> other & 1 && reach(other)) return {Kind::Next, other};
    }
    const Placement want = placement(id);
    const auto closest = [&](unsigned open) {
        for (;;) { // 近い順（3列目は後）に、最初に届いた手
            int best = -1, bestScore = 0;
            for (int other = 0; other < PLACEMENTS; ++other) {
                if (!((open & ~tried) >> other & 1)) continue;
                const Placement p = placement(other);
                const int score = (p.x == DEATH_X || p.childX() == DEATH_X ? 100 : 0) + std::abs(int(p.x) - int(want.x)) + std::abs(p.childX() - want.childX());
                if (best < 0 || score < bestScore) best = other, bestScore = score;
            }
            if (best < 0 || reach(best)) return best;
        }
    };
    if (const int other = closest(legal & ~dead); other >= 0) return {Kind::Near, other};
    if (const int other = closest(legal & dead); other >= 0) return {Kind::Doomed, other};
    return {};
}

class ButtonPlan {
public:
    explicit ButtonPlan(const Timing& timing, PlanConfig config = {}) : timing_(timing), config_(std::move(config)), worker_([this] { loop(); }) {}
    ~ButtonPlan() {
        quit_.store(true);
        if (current_) current_->stop.store(true);
        wake();
        worker_.join();
        delete mail_.exchange(nullptr);
    }
    ButtonPlan(const ButtonPlan&) = delete;
    ButtonPlan& operator=(const ButtonPlan&) = delete;

    // 組が出る時の姿（前のフレームにボタンが無い）。
    PairControl appearing() const { return spawnPair(timing_); }

    // order：訪問の多い順の手（置ける物だけを使う。足りない置ける手は、番号の順で後ろに足す）。
    void prepare(const GameField& field, Pair pair, const int* order, int count) { prepare(field, pair, order, count, appearing()); }
    void prepare(const GameField& field, Pair pair, const int* order, int count, const PairControl& pose) {
        const unsigned legal = legalPlacements(field);
        std::array<int, PLACEMENTS> list{};
        int n = 0;
        unsigned in = 0;
        const auto add = [&](int id) {
            if (id >= 0 && id < PLACEMENTS && (legal >> id & 1) && !(in >> id & 1)) list[size_t(n++)] = id, in |= 1u << id;
        };
        for (int i = 0; i < count; ++i) add(order[i]);
        for (int id = 0; id < PLACEMENTS; ++id) add(id);

        const bool same = current_ && current_->is(field, pose, timing_);
        std::shared_ptr<Job> job = current_;
        if (!same) {
            job = std::make_shared<Job>();
            job->field = field, job->pose = pose, job->timing = timing_;
        }
        for (int i = 0; i < n; ++i) job->order[size_t(i)].store(int8_t(list[size_t(i)]), std::memory_order_relaxed);
        job->count.store(n, std::memory_order_release);
        if (!has(*job, pair)) job->pairs.push_back(pair);
        if (!same) {
            if (current_) current_->stop.store(true);
            current_ = job;
            delete mail_.exchange(new std::shared_ptr<Job>(std::move(job)));
        }
        wake();
    }

    bool take(const GameField& field, Pair pair, int id, ai::InputPath& out) const { return take(field, pair, id, appearing(), out); }
    bool take(const GameField& field, Pair pair, int id, const PairControl& pose, ai::InputPath& out) const {
        if (id < 0 || id >= PLACEMENTS || !current_ || !current_->is(field, pose, timing_) || !has(*current_, pair)) return false;
        if (current_->state[size_t(id)].load(std::memory_order_acquire) != READY) return false;
        const ai::InputPath& made = current_->path[size_t(id)];
        out.buttons.assign(made.buttons.begin(), made.buttons.end());
        out.softDropRows = made.softDropRows, out.states = made.states;
        return true;
    }

    // 持っている分を捨てる（局の終わりなど）。
    void clear() {
        if (current_) current_->stop.store(true);
        current_.reset();
        delete mail_.exchange(new std::shared_ptr<Job>());
        wake();
    }

    // 今の盤の置ける手が、全部できた（道が無い手も「できた」に数える）。試験と記録用。
    bool finished() const {
        if (!current_) return true;
        const int n = current_->count.load(std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
            if (current_->state[size_t(current_->order[size_t(i)].load(std::memory_order_relaxed))].load(std::memory_order_acquire) == PENDING)
                return false;
        return true;
    }
    uint64_t made() const { return made_.load(); }     // 作った列の数
    uint64_t failed() const { return failed_.load(); } // 作る途中で例外が出た数
    uint64_t replaced() const { return replaced_.load(); } // 差し替えた列の数
    uint64_t waited() const { return waited_.load(); }     // 下を押す道が見つからなかった手の数

private:
    static constexpr uint8_t PENDING = 0, READY = 1, NONE = 2;
    struct Job {
        GameField field{};
        PairControl pose{};
        Timing timing{};
        std::array<std::atomic<int8_t>, PLACEMENTS> order{};
        std::atomic<int> count{0};
        std::array<std::atomic<uint8_t>, PLACEMENTS> state{};
        std::array<ai::InputPath, PLACEMENTS> path{}; // state が READY になった後は書き替えない
        std::atomic<bool> stop{false};
        std::vector<Pair> pairs; // 操作スレッドだけが読み書きする
        bool is(const GameField& f, const PairControl& p, const Timing& t) const { return field == f && pose == p && timing == t; }
    };

    static bool has(const Job& job, Pair pair) {
        for (const Pair p : job.pairs)
            if (p.axis == pair.axis && p.child == pair.child) return true;
        return false;
    }

    void wake() {
        signal_.fetch_add(1);
        signal_.notify_one();
    }

    void loop() {
        if (config_.onStart) config_.onStart();
        ai::InputPlanner straight;
        static_cast<ai::InputSettings&>(straight) = config_.settings;
        straight.fastest = false; // （早い道は、下の quickest が途中でやめられる形で探す）
        ai::FastestSearch quickest;
        std::shared_ptr<Job> job;
        for (;;) {
            const uint32_t signal = signal_.load(); // （quit_ と郵便受けを見る前に読む。後の知らせを逃さない）
            if (quit_.load()) break;
            if (std::shared_ptr<Job>* next = mail_.exchange(nullptr)) {
                job = std::move(*next);
                delete next;
            }
            int id = -1;
            if (job && !job->stop.load()) {
                const int n = job->count.load(std::memory_order_acquire);
                for (int i = 0; i < n && id < 0; ++i) {
                    const int at = job->order[size_t(i)].load(std::memory_order_relaxed);
                    if (job->state[size_t(at)].load(std::memory_order_relaxed) == PENDING) id = at;
                }
            }
            if (id < 0) {
                signal_.wait(signal);
                continue;
            }
            try {
                make(*job, id, straight, quickest);
            } catch (...) {
                ++failed_;
                job->state[size_t(id)].store(NONE, std::memory_order_release);
            }
        }
    }

    void make(Job& job, int id, ai::InputPlanner& straight, ai::FastestSearch& quickest) {
        const Placement target = placement(id);
        const int speed = config_.speedPercent;
        ai::InputPath& out = job.path[size_t(id)];
        if (!straight.planSure(job.field, job.pose, target, job.timing, speed, out)) {
            job.state[size_t(id)].store(NONE, std::memory_order_release);
            return;
        }
        if (config_.settings.fastest && config_.settings.tapHold == 1) {
            const int now = ai::FastestSearch::ends(job.field, job.pose, out.buttons, job.timing, speed);
            if (now > 1) {
                std::vector<uint8_t> buttons;
                int soft = 0, end = 0;
                quickest.maxStates = config_.settings.fastestStates, quickest.stop = &job.stop;
                const bool found = quickest.find(job.field, job.pose, target, job.timing, speed, now - 1, buttons, soft, end);
                if (job.stop.load()) return; // （途中でやめた分は出さない）
                out.states += quickest.states;
                if (found && end < now) out.buttons = std::move(buttons), out.softDropRows = soft;
            }
        }
        if (config_.noWaits) {
            const std::vector<uint8_t> plain = out.buttons;
            if (!waits::requireDown(job.field, job.pose, target, job.timing, speed, out, config_.settings.fastestStates, &job.stop)) {
                if (!job.stop.load()) {
                    ++waited_;
                    job.state[size_t(id)].store(NONE, std::memory_order_release);
                }
                return;
            }
            if (out.buttons != plain) ++replaced_;
        }
        ++made_;
        job.state[size_t(id)].store(READY, std::memory_order_release);
    }

    const Timing timing_;
    const PlanConfig config_;
    std::shared_ptr<Job> current_; // 操作スレッドの物
    std::atomic<std::shared_ptr<Job>*> mail_{nullptr};
    std::atomic<uint32_t> signal_{0};
    std::atomic<bool> quit_{false};
    std::atomic<uint64_t> made_{0}, failed_{0}, replaced_{0}, waited_{0};
    Thread worker_; // （最後に置く：上の欄ができてから始まる）
};

} // namespace juraic::net::plan
