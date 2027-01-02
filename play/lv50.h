#pragma once
// Lv50：ニューラルネットワークと木の探索で打つ AI（中身は lv50/）。画面と対戦が使う口。
#include "../game/rules.h"
#include "level_ex.h"
#include "lv50_threads.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace juraic::ai { struct Agent; struct Observation; }

namespace play::lv50 {
inline std::atomic<bool> farAvailable{}, farFailed{};
inline constexpr int FAR_WEIGHT = 52;
constexpr bool isFarWeight(int weight) { return weight == FAR_WEIGHT; }
inline constexpr std::array WEIGHTS{50, 51, FAR_WEIGHT};
// Lv50・Lv51 が1手を読む本数の設定（lv50_threads.h）。画面が書き、席を作る時に読む（次の対戦から）。
inline std::atomic<int> wantedThreads{THREADS_AUTO};
// 自分の負けが決まっていても連鎖を撃つか（設定「負けが決まった時の連鎖」）。画面が書き、席は手を決めるたびに読む。
inline std::atomic<bool> fireLost{false};
// 自動の時に、この PC で席1つが使う本数（設定の画面に出す。0：まだ数えていない）。[0]：SMT なし、[1]：SMT も使う
inline std::array<std::atomic<int>, 2> automaticShown{};
inline std::atomic<int> usableShown{0};
#if JURAIC_NET_SEAT
inline constexpr bool BUILT = true;
#else
inline constexpr bool BUILT = false; // この組み立てには Lv50 が無い（選べない）
#endif

// 画面に出す、Lv50 の勝率。席は手を決めるたびに書くだけで、読まない（手の選び方には使わない）。画面は読むだけ。
// 書く側・読む側とも待たない。読んでいる間に局が替わった時は、そのフレームは「無し」になる。
struct Chance {
    static constexpr uint32_t MOST = 1024; // 1局に残す手の数（あふれた分は捨てる）
    struct Point { int64_t frame; float value; int64_t reads = 0; }; // reads：その手で読んだ回数
    void begin() { count_.store(0, std::memory_order_release), round_.fetch_add(1, std::memory_order_release); }
    void add(int64_t frame, float value, int64_t reads) {
        const uint32_t n = count_.load(std::memory_order_relaxed);
        if (n >= MOST || !(value >= 0) || frame < 0) return;
        const uint32_t v = uint32_t((value > 1 ? 1.0f : value) * 1000000.0f + 0.5f);
        point_[n].store(uint64_t(frame) << 32 | v, std::memory_order_relaxed);
        reads_[n].store(reads, std::memory_order_relaxed);
        count_.store(n + 1, std::memory_order_release);
    }
    // いまの局の手の列。reads：最後の手で読んだ回数。
    std::vector<Point> read(int64_t& reads) const {
        const uint32_t round = round_.load(std::memory_order_acquire), n = count_.load(std::memory_order_acquire);
        std::vector<Point> out(n);
        for (uint32_t i = 0; i < n; ++i) {
            const uint64_t p = point_[i].load(std::memory_order_relaxed);
            out[i] = {int64_t(p >> 32), float(uint32_t(p)) / 1000000.0f, reads_[i].load(std::memory_order_relaxed)};
        }
        reads = n ? out[n - 1].reads : 0;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (round_.load(std::memory_order_relaxed) != round) out.clear();
        return out;
    }

private:
    std::atomic<uint32_t> round_{0}, count_{0};
    std::array<std::atomic<uint64_t>, MOST> point_{};
    std::array<std::atomic<int64_t>, MOST> reads_{};
};
// 勝率の文字：1% 未満と 99% より上は、0% と 100% に見えないように小数1桁まで出す（それでも 0・1・99・100 に丸まる物は、小数を付けない）。
inline std::string chanceText(float v) {
    char text[16];
    const double p = double(v) * 100;
    if ((p >= 0.05 && p < 0.95) || (p >= 99.05 && p < 99.95)) std::snprintf(text, sizeof text, "%.1f%%", p);
    else std::snprintf(text, sizeof text, "%d%%", int(p + 0.5));
    return text;
}


#if JURAIC_NET_SEAT
// Load the requested weights and the route table on a worker thread. Return an empty string on success.
std::string prepare(const std::filesystem::path& directory, int level);
bool ready(int level);
void retryWatches();
// 読み込んだ物を手放す。使っている席があれば、その席が無くなった時に消える。
void forget(int level);
// 終わる前に呼ぶ：使い終わった席の後始末と、置き場を返す見張りを待って、読み込んだ物を手放す。
void settle(int level);
// この PC のコアと、空いているメモリー。
Machine machine();
// automaticShown を数える（始めに1回呼ぶ）。
void countThreads();
// この規則で打てるか（キャンセルあり・4色・4個で消える・通常の速さ）。
bool fits(int level, const juraic::Rules& rules);
// アプリの中の対戦の席。seats：Lv50 の席の数（考えるスレッドを分ける）。Lv50 が打てなくなった時（考えるスレッドが止まった、答えが来ない組が続いた）だけ、その局の残りを Lv39Ex が打つ。
// spare：その控え（普段の設定の Lv39Ex）。Lv50 の席を渡した時は、その席の控えを受け取る。作れた時だけ中身を取る。
// rival：相手の組の、いまの位置と操作も読む（観戦の設定。画面に見えている姿から、まだ間に合う置き場所を絞る）
// ex: Lv51 can see future pairs.
// beside：もう片方の席（seats が 2 の時、メモリーを2席の分まとめて数える）
// coming：もう片方の席をこれから作る時の、その席のレベルと専用の重み（level 0：無い）
struct Coming {
    int level = 0;
    bool ex = false;
    bool quickDrop = false;
};
std::unique_ptr<juraic::ai::Agent> makeMatchAgent(int level, std::shared_ptr<Chance> chance, int seats,
    std::string& reason, std::unique_ptr<juraic::ai::Agent>& spare, bool rival = false, bool ex = false,
    const juraic::ai::Agent* beside = nullptr, Coming coming = {});
// Show the opening position while the countdown runs.
void waiting(juraic::ai::Agent& agent, const juraic::ai::Observation& seen);
// Check the calibration of the stand-in.
bool begun(const juraic::ai::Agent* agent);
// このラウンドの残りを、控えの Lv39Ex が打っているか（Lv50 の席でなければ偽）。
bool replaced(const juraic::ai::Agent* agent);
// 専用の重みを使う席で、先の組を読めず通常の Lv51 に外れているか。
bool farFallenBack(const juraic::ai::Agent* agent);
// 前に呼んだ時からの間に、専用の重みから通常の Lv51 へ外れて打った組の数。
int64_t takeFarFallbackPairs(juraic::ai::Agent* agent);
// 終わったラウンドで、Lv50 の答えが間に合わない事が多かったか（ラウンドの後に1回呼ぶ。Lv50 の席でなければ偽）。
bool shortOfTime(juraic::ai::Agent* agent);
inline constexpr int profileFrameMicros(bool training) { return training ? 40000 : 16667; }
// Lv51Ex の決まった局を、その重みで書き出す（tests/fixtures の見本と比べる口）。
int exFixture(const std::filesystem::path& directory, const std::filesystem::path& file);
int checkProfile(const std::filesystem::path& directory, const std::filesystem::path& report, int seconds);
// 窓を出さない確かめ（--check-lv50-match）：どの PC でも同じ手になる決まった局と、実時間の seconds 秒。0：合格。
int checkMatch(const std::filesystem::path& directory, const std::filesystem::path& report, int seconds, int level);
#else
inline std::string prepare(const std::filesystem::path&, int level) { return "この版では Lv" + std::to_string(level) + " を使えません"; }
inline bool ready(int) { return false; }
inline void forget(int) {}
inline void settle(int) {}
inline void countThreads() {}
inline bool fits(int, const juraic::Rules&) { return false; }
inline bool shortOfTime(juraic::ai::Agent*) { return false; }
inline void waiting(juraic::ai::Agent&, const juraic::ai::Observation&) {}
inline bool begun(const juraic::ai::Agent*) { return true; }
inline bool replaced(const juraic::ai::Agent*) { return false; }
inline bool farFallenBack(const juraic::ai::Agent*) { return false; }
inline int64_t takeFarFallbackPairs(juraic::ai::Agent*) { return 0; }
#endif
} // namespace play::lv50
