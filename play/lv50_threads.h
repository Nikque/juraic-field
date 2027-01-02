#pragma once
// Lv50・Lv51 が1手を読むスレッドの数を、設定の値と PC のコアから決める（置き場の希望と、読んだ局面を覚える表の大きさも）。
#include <algorithm>
#include <cstdint>
#include <vector>

namespace play::lv50 {

inline constexpr int THREADS_AUTO = 0;      // 物理コアの数から、画面と入力の分の1つを残す。多くて AUTO_MOST
inline constexpr int THREADS_AUTO_SMT = -1; // 丸ごと空けるコアを残し、ほかのコアは、同じコアの論理コアを全部使う（SMT）
inline constexpr int AUTO_MOST = 12, THREADS_LIMIT = 64;

// 評価器の、スレッド1本ごとの置き場の大きさ（少し多めに見た物）。shown：先の組を全部見る重み
// （ほかの重みを1本だけで読む時は、約 0.1 GB。下で大きさを見るのは、自動より多い時＝2本以上の時だけ）
constexpr int64_t placeBytes(bool shown) { return int64_t(shown ? 60 : 20) << 20; }

struct Core { int first = 0, count = 0; std::vector<int> rest{}; }; // 物理コア1つ：使ってよい論理コアの、一番小さい番号、数、残りの番号
struct Machine {
    int physical = 1;             // 物理コアの数（使ってよいかは見ない）
    int usable = 1;               // 使ってよい論理コアの数
    std::vector<Core> cores;      // 使ってよい論理コアのある物理コア（分からない時は空）
    int64_t freeBytes = -1;       // 空いているメモリー（分からない時は −1）
    // 評価器は、終わった席の置き場を持ち続け、次の席がそのまま使う。だから、席を作る時に新しく取るのは、いま持っている数より多い分だけ。
    int held = 0;                 // この席の重みの、いま持っている置き場の数（もう片方の席も同じ重みなら、その席が使っている分も入る）
    int besideHeld = -1;          // もう片方の席の重みが違う時の、その重みの分（−1：同じ重み）
    bool besideShown = false;     // その重みは、先の組を全部見る重みか
    int besideThreads = 0;        // もう片方の席の、もう決まっている本数（0：これから、この席と同じ本数で作る）
};
struct Reading {
    int threads = 1;              // 木を読む本数
    std::vector<int> cpus;        // 置き場の希望（空：OS に任せる）
    bool exact = false;           // cpus の番号だけを、どの1本にも全部許す（偽：番号のあるコアの、ほかの論理コアも許す）
    std::vector<int> beamCpus;    // exact の時の、返しの読みとその続きの置き場
    int tableBits = 16;           // 読んだ局面を覚える表：2 の何乗
    bool further = true;          // 返しの続きの読みに、もう1本使ってよいか
    bool fullCrew = false;        // 返しを読んでいる間も、木を読む本数を減らさない
};

inline int automaticThreads(const Machine& m, int seats) {
    const int each = std::max(1, seats);
    return std::clamp(std::min((m.physical - 1) / each, m.usable / each), 1, AUTO_MOST);
}
inline int mostThreads(const Machine& m) { return std::clamp(m.usable, 1, THREADS_LIMIT); }

// wanted：設定の値（THREADS_AUTO・THREADS_AUTO_SMT・本数）。seats：Lv50・Lv51 の席の数。real：実機の 2P モード（同じ PC でゲームも動く）。
// canShow：先の組を全部見る重みも使う席
inline Reading readingOf(const Machine& m, int wanted, int seats, bool real, bool canShow = false) {
    const int each = std::max(1, seats), automatic = automaticThreads(m, seats);
    Reading out;
    out.threads = automatic;
    if (wanted > 0) {
        out.threads = std::max(1, std::min(wanted, mostThreads(m)) / each);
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
    // 自動より多い分は、新しく取る置き場が、空いているメモリー（1GB は残す）に入るだけ。
    const bool same = m.besideHeld < 0;
    const auto taken = [&](int n) { // 1席 n 本の時に、新しく取る大きさ
        const int beside = (each - 1) * std::max(n, m.besideThreads);
        return std::max(0, n + (same ? beside : 0) - m.held) * placeBytes(canShow) + (same ? 0 : std::max(0, beside - m.besideHeld) * placeBytes(m.besideShown));
    };
    while (m.freeBytes >= 0 && out.threads > automatic && taken(out.threads) > std::max<int64_t>(0, m.freeBytes - (int64_t(1) << 30))) --out.threads;
    // 1組の間に読む局面は、12本で6万〜13万。表が足りないと、読んだ局面を捨てて評価からやり直す。大き過ぎても、読む量は少し減る。
    // 先の組を全部見る時は、捨てる局面が多いので、大きい方がよい。
    const int64_t room = m.freeBytes + m.held * placeBytes(canShow) + std::max(0, m.besideHeld) * placeBytes(m.besideShown);
    if (m.freeBytes < 0 || room >= int64_t(3) << 30) out.tableBits = canShow && out.threads >= 8 ? 18 : out.threads >= 4 ? 17 : 16;
    // 席ごとに、木を読む本数と、返しの読み・その続きの2本が、別々の物理コアに乗り、その上で空くコアが残る時だけ。
    out.fullCrew = (m.cores.empty() ? m.physical : int(m.cores.size())) >= each * (out.threads + 2) + (real ? 4 : 2);
    // 返しの続きの読みは、画面と入力の分も残して、論理コアが2つ余る時だけ。自動の時は、席が2つでも、1つの時の本数で決める。
    const bool smt = wanted == THREADS_AUTO_SMT && out.threads > automatic;
    out.further = m.usable >= (smt ? out.threads * each + 4 : wanted > 0 ? out.threads * each + 2 : automaticThreads(m, 1) + 2);
    // 木を読む本が1つのコアに2本乗ると、コアが空いていても読む量が1〜2割減る。だから、どのコアからも論理コアを1つだけ許す。
    // 1本に1つずつでなく、どの1本にも全部を許す：ほかの処理に取られた時に、空いている所へ移れる。席が2つの時も同じ並びにする
    // （性能の違うコアを、片方の席だけに渡さない）。移る先が無い本数（コアの数以上）と、1つのコアに論理コアが1つの CPU では、OS に任せる。
    const int all = int(m.cores.size());
    if (all > each * out.threads && all < m.usable) {
        out.exact = true, out.cpus.clear();
        for (const Core& c : m.cores) out.cpus.push_back(c.first);
        // 返しの読みとその続きの2本は、コアが足りる時は同じ並び、足りない時は木の本が使わない残りの論理コア。
        if (all >= each * (out.threads + 2)) out.beamCpus = out.cpus;
        else
            for (const Core& c : m.cores) out.beamCpus.insert(out.beamCpus.end(), c.rest.begin(), c.rest.end());
    }
    return out;
}

} // namespace play::lv50
