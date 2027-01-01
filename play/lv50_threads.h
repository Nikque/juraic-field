#pragma once
// Lv50・Lv51 が1手を読むスレッドの数を、設定の値と PC のコアから決める（置き場の希望と、読んだ局面を覚える表の大きさも）。
#include <algorithm>
#include <cstdint>
#include <vector>

namespace play::lv50 {

inline constexpr int THREADS_AUTO = 0;      // 物理コアの数から、画面と入力の分の1つを残す。多くて AUTO_MOST
inline constexpr int THREADS_AUTO_SMT = -1; // 丸ごと空けるコアを残し、ほかのコアは、同じコアの論理コアを全部使う（SMT）
inline constexpr int AUTO_MOST = 12, THREADS_LIMIT = 64;

struct Core { int first = 0, count = 0; }; // 物理コア1つ：使ってよい論理コアの、一番小さい番号と数
struct Machine {
    int physical = 1;             // 物理コアの数（使ってよいかは見ない）
    int usable = 1;               // 使ってよい論理コアの数
    std::vector<Core> cores;      // 使ってよい論理コアのある物理コア（分からない時は空）
    int64_t freeBytes = -1;       // 空いているメモリー（分からない時は −1）
};
struct Reading {
    int threads = 1;              // 木を読む本数
    std::vector<int> cpus;        // 置き場の希望（空：OS に任せる）
    int tableBits = 16;           // 読んだ局面を覚える表：2 の何乗
    bool further = true;          // 返しの続きの読みに、もう1本使ってよいか
    bool fullCrew = false;        // 返しを読んでいる間も、木を読む本数を減らさない
};

inline int automaticThreads(const Machine& m, int seats) {
    const int each = std::max(1, seats);
    return std::clamp(std::min((m.physical - 1) / each, m.usable / each), 1, AUTO_MOST);
}
inline int mostThreads(const Machine& m) { return std::clamp(m.usable, 1, THREADS_LIMIT); }

// wanted：設定の値（THREADS_AUTO・THREADS_AUTO_SMT・本数）。seats：Lv50・Lv51 の席の数。real：実機の 2P モード（同じ PC でゲームも動く）
inline Reading readingOf(const Machine& m, int wanted, int seats, bool real) {
    const int each = std::max(1, seats), automatic = automaticThreads(m, seats);
    Reading out;
    out.threads = automatic;
    if (wanted > 0) {
        out.threads = std::clamp(wanted, 1, std::max(1, mostThreads(m) / each));
    } else if (wanted == THREADS_AUTO_SMT) {
        // 使うコアは、論理コアの多い物から。実機のゲームが同じ PC で動く時は、丸ごと空けるコアを増やす。
        std::vector<Core> cores = m.cores;
        std::stable_sort(cores.begin(), cores.end(), [](const Core& a, const Core& b) { return a.count > b.count; });
        const int all = int(cores.size()), spare = real ? std::max(2, all / 4) : all >= 12 ? 2 : 1;
        cores.resize(size_t(std::max(0, all - spare)));
        int logical = 0;
        for (const Core& c : cores) logical += c.count;
        const int n = std::min(logical, THREADS_LIMIT) / each;
        // 同じコアの2本は、合わせて1本の約1.3倍しか読めない。それで自動より多く読めない時は、自動のまま。
        if (n * 13 > automatic * 20) {
            out.threads = n;
            if (real)
                for (const Core& c : cores) out.cpus.push_back(c.first);
        }
    }
    // 1本ごとに約 0.12 GB 使うので、自動より多い分は、空いているメモリーに入るだけ。
    if (out.threads > automatic && m.freeBytes >= 0) {
        const int64_t fits = (m.freeBytes - (int64_t(1) << 30)) / (int64_t(120) << 20) / each;
        if (fits < out.threads) out.threads = int(std::max<int64_t>(automatic, fits));
    }
    // 1組の間に読む局面は、12本で6万〜13万。表が足りないと、読んだ局面を捨てて評価からやり直す。
    if (m.freeBytes < 0 || m.freeBytes >= int64_t(3) << 30) out.tableBits = out.threads >= 8 ? 18 : out.threads >= 4 ? 17 : 16;
    // 席ごとに、木を読む本数と、返しの読み・その続きの2本が、別々の物理コアに乗り、その上で空くコアが残る時だけ。
    out.fullCrew = (m.cores.empty() ? m.physical : int(m.cores.size())) >= each * (out.threads + 2) + (real ? 4 : 2);
    if (out.threads != automatic) out.further = m.usable >= out.threads * each + (wanted == THREADS_AUTO_SMT ? 4 : 2);
    return out;
}

} // namespace play::lv50
