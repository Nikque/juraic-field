#pragma once
// Lv50 のネットワークを CPU だけで評価する。外の部品は使わない。
// 重み（.lbin）の形（面・段・層・幅）は、ファイルの頭から読む。
//
//   juraic::net::LNet net;
//   std::string error;
//   if (!net.load("lv50/net.lbin", error)) ...;
//   net.eval(&feat, 1, &out);            // Evaluator として（複数のスレッドから同時に呼べる）
//
// 作り
//   ・行列の掛け算は全部16ビットの整数。入力の刻みは、その時の最大の値から毎回決める（前もっての較正が要らず、範囲の外に出ない）。
//     32ビットの和がどの入力でも溢れない事は、重みを詰める時に保証する。
//   ・盤の幹の 3×3 の畳み込みは、Winograd の形にして掛け算を減らす。4色で同じ重みの幹では、4色に共通の分（4色の和と共通の面から）を1回だけ掛ける。
//   ・幹の結果は、色を並べ替えた後の盤を鍵にして覚える（両席で同じ重み）。覚えが有っても無くても、答えは1ビットも変わらない。
//   ・注意の重み・正規化の層・曲がりの関数は float。
//   ・席ごとの形（重みの部品 side=k）：先頭 k 段では、自分の列は自分の列だけ、相手の列は相手の列だけを見る。状況の印は全部を見る。
//     その段では入力の刻みも席ごとに決めるので、相手の盤が変わっても自分の列は1ビットも変わらない。
//     列の答えは（盤、その席の col の欄、自分か相手か）だけで決まるので、覚えて使い回す。状況の印の行は毎回計算する。
//   ・命令の組は実行時に選ぶ：SSE4.1、AVX2＋FMA、それに VNNI の付いた物、AVX-512＋VNNI。AVX2 から上の答えは1ビットも違わない。
#include "net/bone.h"
#include "net/crew.h"
#include "net/types.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#if (defined(_M_X64) || defined(__x86_64__)) && !defined(LV50_NEON_ELSEWHERE)
#define LV50_X64 1
#include <immintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64) || defined(LV50_NEON_ELSEWHERE) // （後ろの物は、arm64 の命令をまねる部品での試験）
#define LV50_X64 0
#include <arm_neon.h>
#if defined(__linux__) && defined(__aarch64__)
#include <sys/auxv.h>
#endif
#else
#error "Lv50 needs x64 or arm64"
#endif
#ifdef _MSC_VER
#include <intrin.h>
#define LV50_INLINE __forceinline
#ifdef __clang__
#define LV50_INLINE_LAMBDA __attribute__((always_inline))
#else
#define LV50_INLINE_LAMBDA [[msvc::forceinline]]
#endif
#else
#if LV50_X64
#include <cpuid.h>
#endif
#define LV50_INLINE inline __attribute__((always_inline))
#define LV50_INLINE_LAMBDA __attribute__((always_inline))
#endif
// AVX2 から上の組も作るか。GCC は、関数ごとに命令を指定する書き方で、1つの実行ファイルに全部を入れる。Clang の x64 は SSE4.1 だけ。
#if LV50_X64 && (defined(_MSC_VER) || !defined(__clang__))
#define LV50_WIDE 1
#else
#define LV50_WIDE 0
#endif
// 8ビットの掛け算（入力 ±127・重み ±127）を使うかの既定。0 なら今までと1ビットも変わらない。
#ifndef LV50_INT8
#define LV50_INT8 0 // 注意の層（qkv・out・wide・back）
#endif
#ifndef LV50_INT8_POLICY
#define LV50_INT8_POLICY 0 // 手の口の隠れ層（own・state・fm・cell）
#endif

namespace juraic::net {
namespace lnet {
#ifdef LV50_SIDE_PROBE
// 試験用（tests でだけ定義する。1スレッドで呼ぶ）：席ごとの段を抜けた直後の列 [2W][d] と、手の口の列の分 [W][2d]
inline std::vector<float> probeCols, probeLane;
#endif

enum class Isa { Sse41, Avx2, AvxVnni, Avx512, Neon, NeonDot };
inline const char* isaName(Isa i) {
    constexpr const char* name[] = {"sse41", "avx2", "avx-vnni", "avx512", "neon", "neon-dot"};
    return name[int(i)];
}

#if LV50_X64
// この機械が持つ命令の組（OS が広い登録簿を保存する事も確かめる）。
struct Caps {
    bool sse41 = false, avx2 = false, avxVnni = false, avx512 = false; // avx512 は F・DQ・BW・VL・VNNI
};
inline Caps cpuCaps() {
    const auto id = [](int leaf, int sub, unsigned (&r)[4]) {
#ifdef _MSC_VER
        int x[4];
        __cpuidex(x, leaf, sub);
        for (int i = 0; i < 4; ++i) r[i] = unsigned(x[i]);
#else
        __cpuid_count(leaf, sub, r[0], r[1], r[2], r[3]);
#endif
    };
    Caps c;
    unsigned r[4];
    id(0, 0, r);
    const unsigned top = r[0];
    id(1, 0, r);
    if (!(r[2] >> 19 & 1)) return c;
    c.sse41 = true;
    const bool fma = r[2] >> 12 & 1, avx = (r[2] >> 27 & 1) && (r[2] >> 28 & 1);
    if (!avx || !fma || top < 7) return c;
#ifdef _MSC_VER
    const unsigned long long os = _xgetbv(0);
#else
    unsigned lo, hi;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    const unsigned long long os = lo;
#endif
    id(7, 0, r);
    if ((os & 6) != 6 || !(r[1] >> 5 & 1)) return c;
    c.avx2 = true;
    const unsigned more = r[0];
    c.avx512 = (r[1] >> 16 & 1) && (r[1] >> 17 & 1) && (r[1] >> 30 & 1) && (r[1] >> 31 & 1) && (r[2] >> 11 & 1) && (os & 0xe6) == 0xe6;
    if (more >= 1) id(7, 1, r), c.avxVnni = r[0] >> 4 & 1;
    return c;
}
// 持つ物の中で一番速い組。SSE4.1 も無ければ false。
inline bool fastest(const Caps& c, Isa& isa) {
    if (!c.sse41) return false;
#if !LV50_WIDE
    return isa = Isa::Sse41, true;
#endif
    isa = c.avx512 ? Isa::Avx512 : c.avxVnni ? Isa::AvxVnni : c.avx2 ? Isa::Avx2 : Isa::Sse41;
    return true;
}
inline bool bestIsa(Isa& isa) { return fastest(cpuCaps(), isa); }
// その組を使えるか（指定の可否）。組ごとに別に見る（AVX-512 があっても AVX-VNNI が無い CPU がある）。
inline bool has(const Caps& c, Isa isa) {
    switch (isa) {
    case Isa::Sse41: return c.sse41;
    case Isa::Avx2: return LV50_WIDE && c.avx2;
    case Isa::AvxVnni: return LV50_WIDE && c.avxVnni;
    case Isa::Avx512: return LV50_WIDE && c.avx512;
    case Isa::Neon: case Isa::NeonDot: return false;
    }
    return false;
}
#else
struct Caps {
    bool dot = false;
};
inline Caps cpuCaps() {
#if defined(__ARM_FEATURE_DOTPROD) || defined(LV50_NEON_ELSEWHERE)
    return {true};
#elif defined(__linux__)
    return {(getauxval(AT_HWCAP) >> 20 & 1) != 0}; // HWCAP_ASIMDDP
#else
    return {};
#endif
}
inline bool fastest(const Caps& c, Isa& isa) { return isa = c.dot ? Isa::NeonDot : Isa::Neon, true; }
inline bool bestIsa(Isa& isa) { return fastest(cpuCaps(), isa); }
inline bool has(const Caps& c, Isa isa) { return isa == Isa::Neon || (isa == Isa::NeonDot && c.dot); }
#endif

// ---- 64バイトにそろえた置き場 -------------------------------------------------------------------------------------

inline void* aligned(size_t bytes) {
#if LV50_X64
    return _mm_malloc(bytes, 64);
#else
    return ::operator new(bytes, std::align_val_t(64), std::nothrow);
#endif
}
inline void release(void* p) {
#if LV50_X64
    _mm_free(p);
#else
    ::operator delete(p, std::align_val_t(64));
#endif
}
template <class T> struct Buf {
    T* p = nullptr;
    size_t n = 0;
    Buf() = default;
    explicit Buf(size_t count, bool zero = true) { make(count, zero); }
    Buf(Buf&& o) noexcept : p(std::exchange(o.p, nullptr)), n(std::exchange(o.n, 0)) {}
    Buf& operator=(Buf&& o) noexcept { return std::swap(p, o.p), std::swap(n, o.n), *this; }
    ~Buf() { release(p); }
    void make(size_t count, bool zero = true) {
        release(p), p = nullptr;
        p = static_cast<T*>(aligned(std::max<size_t>(count, 1) * sizeof(T)));
        if (!p) throw std::bad_alloc();
        n = count;
        if (zero) std::memset(static_cast<void*>(p), 0, count * sizeof(T));
    }
    T* data() { return p; }
    const T* data() const { return p; }
    T& operator[](size_t i) { return p[i]; }
    const T& operator[](size_t i) const { return p[i]; }
};
constexpr int up(int n, int to) { return (n + to - 1) / to * to; }

// 入力の絶対値の上限。重みの絶対値の和は (2^31−1)/QMAX までに収めるので、32ビットの和は溢れない。
constexpr int QMAX = 8191;
constexpr int QBYTE = 127; // 8ビットの層の入力と重みの上限
// 出力1本分の重みを整数にする倍率（k 個の入力。丸めで増える分も引いておく）
inline double weightScale(const double* w, int k, int limit) {
    double sum = 0, top = 0;
    for (int i = 0; i < k; ++i) sum += std::fabs(w[i]), top = std::max(top, std::fabs(w[i]));
    return top > 0 ? std::min(32767.0 / top, (2147483647.0 / limit - k) / sum) : 1.0;
}

// 全結合の1層：出力 = 入力×w×scale×（入力の刻み）＋ b
struct Lin {
    int pairs = 0, n = 0;
    Buf<int16_t> w;
    Buf<float> scale, b;
    int quads = 0; // 0 でなければ 8ビットの重み w8（w は使わない）
    Buf<int8_t> w8;
    Buf<int32_t> off; // [出力]：−128×重みの和
};
constexpr int H = 14, CELLS = H * W;

// ---- 重みのファイル -----------------------------------------------------------------------------------------------

struct Head {
    char magic[8];
    uint32_t format, version, ch, blocks, layers, d, heads, ffn, coln, moven, siden, globn, pe, outs, samples, featSize;
    float vscale;
};
static_assert(sizeof(Head) == 76);

// 書き出しの版2：版1の行列の後ろに、部品の印（u32。1 火力の目の口、2 骨格の入力、4 席ごとの形、16 下の FATAL_PART）と、ある部品の行列が付く。
//   火力の目の口：net/eye.h。
//   骨格の入力（net/bone.h）：評価の直前に Feat から計算して、状況と置き方の欄の1つ目の層に足す。
//   席ごとの形（side=k）：印に 4 が立ち、印のすぐ後ろ（骨格より前）に段の数 k（u32）。行列の形は変わらない。
//   欄 side::fatal を分かっている列で判じた入力で学んだ重み（Evaluator::fatalOrder）：印に 16 が立つ。付く物は無い。
enum Part : uint32_t { EYE_PART = 1, BONE_PART = 2, SIDE_PART = 4, FATAL_PART = 16 };
constexpr int EYE_TIMES = 8, EYE_BIGS = 3, EYE_OUTS = (1 + EYE_BIGS) * 2 * EYE_TIMES; // あと 2・3・4・6・8・10・12・16組
struct Sight {
    float level[2][EYE_TIMES];    // [自分・相手]：撃てる最大の量 log2(1+点/70) の見込み（÷4 の目盛りのまま）
    float reach[EYE_BIGS][2][EYE_TIMES]; // [600・1,200・1,430個][自分・相手]：届く割合 0〜1（先の組を知った上での答えなので、実際より甘い）
};

struct Raw { // PyTorch の並び（出力が先）のまま
    using A = std::vector<float>;
    struct Lin {
        A w, b;
    };
    struct Layer {
        Lin qkv, out, up, down, n1, n2;
    };
    Head head{};
    Lin inp;
    A pos;
    std::vector<Lin> body;
    Lin col, fw0, fw2;
    A pe;
    Lin st0, st2;
    A tok;
    std::vector<Layer> layer;
    Lin ln, fm0, fm2, cell, ph0, ph2, vh0, vh2;
    Lin eh0, eh2, pb;   // 火力の目（eye の時だけ）
    A bs, bm;           // 骨格の入力（bone の時だけ）
    bool eye = false, bone = false, fatal = false;
    uint32_t side = 0;  // 席ごとの形にする先頭の段の数（0：普段の形）
    int answers = PLACEMENTS + 1; // 見本1件の答えの数：方策 PLACEMENTS 個と値（eye の時は、続けて組む手と火力の口の生の値）
    std::vector<Feat> sample;
    A want;
    uint64_t mark = 14695981039346656037ull;
    uint64_t whole = 0; // ファイルの全部のバイト（見本と始めの欄も）の印
    bool keysFit() const { return side && head.d / head.heads % 16 == 0; } // Can pack column keys and values.

    bool read(const std::filesystem::path& path, std::string& error) {
#ifdef _WIN32
        FILE* f = _wfopen(path.c_str(), L"rb");
#else
        FILE* f = std::fopen(path.c_str(), "rb");
#endif
        if (!f) return error = "重みのファイルを開けない", false;
        const char* why = parse(f);
        std::fclose(f);
        if (why) error = std::string("重みのファイル：") + why;
        return !why;
    }

private:
    const char* parse(FILE* f) {
        Head& h = head;
        if (std::fread(&h, sizeof h, 1, f) != 1 || std::memcmp(h.magic, "LV40NLNT", 8) != 0) return "Lv50 の重みのファイルではない";
        if (h.format != 1 && h.format != 2) return "書き出しの版が違う";
        if (h.version != FEAT_VERSION || h.featSize != sizeof(Feat)) return "FEAT_VERSION が違う";
        if (h.coln != COLN || h.moven != MOVEN || h.siden != SIDEN || h.globn != GLOBN) return "入力の数が違う";
        if (h.ch < 8 || h.ch > 512 || h.blocks < 1 || h.blocks > 64 || h.layers < 1 || h.layers > 32 || h.d < 32 || h.d > 1024 || h.d % 32 || h.heads < 1 || h.d % h.heads || h.ffn < 32 ||
            h.ffn > 8192 || h.ffn % 32 || h.pe < 1 || h.pe > 256 || h.outs < 1 || h.outs > 64 || h.samples > 4096)
            return "形がおかしい";
        const size_t ch = h.ch, d = h.d, ff = h.ffn, pairs = (BAND + 3) * 2 * h.pe;
        bool ok = true;
        const auto get = [&](void* p, size_t bytes) {
            ok = ok && std::fread(p, 1, bytes, f) == bytes;
            if (ok)
                for (size_t i = 0; i < bytes; ++i) mark = (mark ^ static_cast<const unsigned char*>(p)[i]) * 1099511628211ull;
        };
        const auto array = [&](A& a, size_t n) { a.assign(n, 0.0f), get(a.data(), n * sizeof(float)); };
        const auto lin = [&](Lin& a, size_t n, size_t k) { array(a.w, n * k), array(a.b, n); };
        lin(inp, ch, 9 * 9), array(pos, ch * CELLS);
        body.resize(size_t(h.blocks) * 2);
        for (Lin& c : body) lin(c, ch, ch * 9);
        lin(col, d, ch * H), lin(fw0, d, COLN), lin(fw2, d, d), array(pe, 7 * size_t(h.pe));
        lin(st0, d, pairs + 2 * SIDEN + GLOBN), lin(st2, d, d), array(tok, (2 * W + 1) * d);
        layer.resize(h.layers);
        for (Layer& l : layer) lin(l.qkv, 3 * d, d), lin(l.out, d, d), lin(l.up, ff, d), lin(l.down, d, ff), lin(l.n1, d, 1), lin(l.n2, d, 1);
        lin(ln, d, 1), lin(fm0, d, MOVEN + PLACEMENTS), lin(fm2, d, d), lin(cell, d, 2 * ch + 2 * h.pe), lin(ph0, d, 5 * d), lin(ph2, 1, d);
        lin(vh0, d, 2 * d), lin(vh2, h.outs, d);
        uint32_t parts = 0;
        if (h.format == 2) get(&parts, sizeof parts);
        if (parts & ~uint32_t(EYE_PART | BONE_PART | SIDE_PART | FATAL_PART)) return "知らない部品がある";
        eye = parts & EYE_PART, bone = parts & BONE_PART, fatal = parts & FATAL_PART;
        if (parts & SIDE_PART) {
            get(&side, sizeof side);
            if (ok && (side < 1 || side > h.layers)) return "席ごとの段の数がおかしい";
        }
        if (bone) {
            uint32_t shape[3]{}; // 版、席の欄の数、置き方の欄の数
            get(shape, sizeof shape);
            if (ok && (shape[0] != bone::BONE_VERSION || shape[1] != uint32_t(bone::BONE_SIDE) || shape[2] != uint32_t(bone::BONE_MOVE))) return "骨格の入力の版が違う";
            array(bs, d * 2 * bone::BONE_SIDE), array(bm, d * bone::BONE_MOVE);
        }
        if (eye) {
            uint32_t outs = 0;
            get(&outs, sizeof outs);
            if (ok && outs != EYE_OUTS) return "火力の目の口の数が違う";
            lin(eh0, d, 3 * d), lin(eh2, EYE_OUTS, d), lin(pb, 1, d);
            answers = PLACEMENTS + 1 + PLACEMENTS + EYE_OUTS;
        }
        if (!ok) return "中身が足りない";
        sample.resize(h.samples), want.resize(size_t(h.samples) * size_t(answers));
        const uint64_t keep = mark;
        get(sample.data(), sample.size() * sizeof(Feat)), get(want.data(), want.size() * sizeof(float));
        whole = mark;
        for (size_t i = 0; i < sizeof h; ++i) whole = (whole ^ reinterpret_cast<const unsigned char*>(&h)[i]) * 1099511628211ull;
        mark = keep;
        char extra;
        if (!ok || std::fread(&extra, 1, 1, f) != 0) return "見本の長さが違う";
        return nullptr;
    }
};

struct Options {
    bool force = false;    // isa を指定する（機械に無い組なら断る）
    Isa isa = Isa::Avx2;
    int remember = 2048;   // 覚える盤の数（スレッドごと）。0 なら覚えない
    int rememberSide = 1024; // Column entries per thread. Zero disables the cache.
    int rememberShared = 0, rememberSideShared = 0; // 全員で共有する覚えもある間（share の後）の、上の2つの数（0：同じ。上より多くはしない）
    int knownShared = 0, placedShared = 0; // 同じ間の、丸ごと同じ入力の答えの数と、手の口の内積の数（Body::KNOWN・PLACED。0：同じ。上より多くはしない）
    bool int8 = LV50_INT8;              // Pack column keys and values at 16 bits for two layers, then 8 bits.
    bool int8Policy = LV50_INT8_POLICY; // 手の口の隠れ層を8ビットで掛ける
};
struct Counts {
    int64_t evals = 0, boards = 0, hits = 0; // hits：覚えていた盤
    int64_t sides = 0, sideHits = 0;         // 席ごとの形で列の答えを引いた数と、覚えていた数
    int64_t trunks = 0;                      // 盤の幹を計算した数
    int64_t asks = 0, solves = 0;            // 4色で同じ重みの幹で、置き方の骨格を盤だけの番号の覚えに聞いた数と、計算した数
};

// 外した置き場（壊すと、メモリーを返す）。
struct Stripped {
    virtual ~Stripped() = default;
};

struct Engine {
    virtual ~Engine() = default;
    virtual void eval(const Feat* in, int n, Eval* out, Sight* sight) = 0; // sight：空でなければ、火力の口も計算する（口のある重みだけ）
    virtual Counts counts() = 0;
    virtual int workspaces() const = 0;      // いま持っている、スレッドごとの置き場の数（終わったスレッドが残した物も。待たずに数える）
    virtual int64_t sharedBytes() const = 0; // 全員で共有する覚えの、書いた分の大きさ
    virtual int colours() const = 0; // 4色で同じ重みの幹の、色1つの面の数（0：普通の幹）
    virtual void share(int threads) = 0;                // 盤の覚えを、全部のスレッドで共有する物も持つ（2回目からは何もしない）
    virtual void reclaim() = 0;
    virtual void leave() = 0;
    virtual std::optional<crew::SharedStore::Counts> shared() const = 0; // 盤の覚えの数え（無ければ空）
    virtual std::optional<crew::SharedStore::Counts> sharedColumns() const = 0; // 席ごとの列の答えの分
    // スレッドごとの置き場と共有の覚えを外して渡す（次の計算と share で作り直す。答えは変わらない）。空：計算している最中で、外せない
    virtual std::unique_ptr<Stripped> strip() = 0;
};

// ---- 命令の組 -----------------------------------------------------------------------------------------------------
// N：float の数。NV：1つの帯（まとめて求める出力）の登録簿の数。

// 1本の筋だけの計算（dots13）と、先に読んでおく命令。
#if LV50_X64
using Lane = __m128;
LV50_INLINE Lane laneZero() { return _mm_setzero_ps(); }
LV50_INLINE Lane laneLoad(const float* p) { return _mm_load_ss(p); }
LV50_INLINE void laneStore(float* p, Lane a) { _mm_store_ss(p, a); }
LV50_INLINE void prefetch(const void* p) { _mm_prefetch(reinterpret_cast<const char*>(p), _MM_HINT_T1); }
LV50_INLINE void fetch(const void* p) { _mm_prefetch(reinterpret_cast<const char*>(p), _MM_HINT_T0); }
#else
using Lane = float;
LV50_INLINE Lane laneZero() { return 0; }
LV50_INLINE Lane laneLoad(const float* p) { return *p; }
LV50_INLINE void laneStore(float* p, Lane a) { *p = a; }
LV50_INLINE void prefetch(const void* p) { __builtin_prefetch(p, 0, 2); }
LV50_INLINE void fetch(const void* p) { __builtin_prefetch(p); }
#endif

#if LV50_X64
// 4バイトを、全部の筋へ広げる。MSVC では、整数の変数に読んでから広げると普通のレジスターを通る（余分に待つ）ので、メモリーから直に広げる。
LV50_INLINE __m128i four128(const void* p) {
#ifdef _MSC_VER
    return _mm_shuffle_epi32(_mm_loadu_si32(p), 0);
#else
    int x;
    std::memcpy(&x, p, 4);
    return _mm_set1_epi32(x);
#endif
}
#ifdef _MSC_VER
LV50_INLINE __m256i four256(const void* p) { return _mm256_castps_si256(_mm256_broadcast_ss(static_cast<const float*>(p))); }
LV50_INLINE __m512i four512(const void* p) { return _mm512_castps_si512(_mm512_set1_ps(*static_cast<const float*>(p))); }
#endif
struct V128 {
    using F = __m128;
    using I = __m128i;
    static constexpr int N = 4, NV = 2;
    static LV50_INLINE F load(const float* p) { return _mm_loadu_ps(p); }
    static LV50_INLINE void store(float* p, F a) { _mm_storeu_ps(p, a); }
    static LV50_INLINE F set(float x) { return _mm_set1_ps(x); }
    static LV50_INLINE F add(F a, F b) { return _mm_add_ps(a, b); }
    static LV50_INLINE F sub(F a, F b) { return _mm_sub_ps(a, b); }
    static LV50_INLINE F mul(F a, F b) { return _mm_mul_ps(a, b); }
    static LV50_INLINE F div(F a, F b) { return _mm_div_ps(a, b); }
    static LV50_INLINE F fma(F a, F b, F c) { return _mm_add_ps(_mm_mul_ps(a, b), c); }
    static LV50_INLINE F max(F a, F b) { return _mm_max_ps(a, b); }
    static LV50_INLINE F min(F a, F b) { return _mm_min_ps(a, b); }
    static LV50_INLINE F abs(F a) { return _mm_andnot_ps(_mm_set1_ps(-0.0f), a); }
    static LV50_INLINE float total(F a, F b, F c, F d) { // 16本の筋の和。どの命令の組でも、8本おき→4本おき→2本おき→隣 の順に足す
        const F x = _mm_add_ps(_mm_add_ps(a, c), _mm_add_ps(b, d)), y = _mm_add_ps(x, _mm_movehl_ps(x, x));
        return _mm_cvtss_f32(_mm_add_ss(y, _mm_shuffle_ps(y, y, 1)));
    }
    static LV50_INLINE F round(F a) { return _mm_round_ps(a, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC); }
    static LV50_INLINE F pow2(F n) { return _mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(_mm_cvtps_epi32(n), _mm_set1_epi32(127)), 23)); }
    static LV50_INLINE I toInt(F a) { return _mm_cvtps_epi32(a); }
    static LV50_INLINE F toFloat(I a) { return _mm_cvtepi32_ps(a); }
    static LV50_INLINE I loadI(const void* p) { return _mm_loadu_si128(static_cast<const __m128i*>(p)); }
    static LV50_INLINE void storeI(void* p, I a) { _mm_storeu_si128(static_cast<__m128i*>(p), a); }
    // ±127 の16ビット 2N 個を1バイトずつにして書く・1バイト N 個を float にして読む
    static LV50_INLINE void storeB(int8_t* p, I a) { _mm_storel_epi64(reinterpret_cast<__m128i*>(p), _mm_packs_epi16(a, a)); }
    static LV50_INLINE F loadB(const int8_t* p) {
#ifdef _MSC_VER
        return _mm_cvtepi32_ps(_mm_cvtepi8_epi32(_mm_loadu_si32(p)));
#else
        int x;
        std::memcpy(&x, p, 4);
        return _mm_cvtepi32_ps(_mm_cvtepi8_epi32(_mm_cvtsi32_si128(x)));
#endif
    }
    static LV50_INLINE I pack(I a, I b) { return _mm_packs_epi32(a, b); }
    static LV50_INLINE I add16(I a, I b) { return _mm_add_epi16(a, b); }
    static LV50_INLINE I sub16(I a, I b) { return _mm_sub_epi16(a, b); }
    static LV50_INLINE I add32(I a, I b) { return _mm_add_epi32(a, b); }
    static LV50_INLINE I or32(I a, I b) { return _mm_or_si128(a, b); }
    // 16ビットの和 sum ＝ a＋b が溢れた筋に、0 でない印を付ける
    static LV50_INLINE I lost(I a, I b, I sum) { return _mm_xor_si128(sum, _mm_adds_epi16(a, b)); }
    static LV50_INLINE bool any(I a, I b) { return !_mm_testz_si128(a, b); } // a と b の両方に立つビットがあるか
    static LV50_INLINE I pair(const int16_t* p) { return four128(p); }
    static LV50_INLINE I dot(I sum, I a, I b) { return _mm_add_epi32(sum, _mm_madd_epi16(a, b)); }
    static LV50_INLINE I zeroI() { return _mm_setzero_si128(); }
    static LV50_INLINE void done() {}
    static constexpr bool BYTES = false; // 8ビットの命令（dpbusd）があるか。無ければ同じ整数を16ビットで掛ける
    static LV50_INLINE void narrow(const int16_t*, uint8_t*, int) {}
    static LV50_INLINE __m128 fma1(__m128 a, const float* b, __m128 c) { return _mm_add_ss(_mm_mul_ss(a, _mm_load_ss(b)), c); } // 先頭の筋だけの fma
};

// SSE4.1 で積和だけを、丸め1回の形で計算する（積は倍精度で誤差なし。和は端数を奇数に寄せて
// から単精度へ丸めるので、二重の丸めが起きない）。
struct V128e : V128 {
    static LV50_INLINE __m128d fused2(__m128d p, __m128d c) {
        const __m128d s = _mm_add_pd(p, c), bv = _mm_sub_pd(s, p), av = _mm_sub_pd(s, bv);
        const __m128d err = _mm_add_pd(_mm_sub_pd(p, av), _mm_sub_pd(c, bv)); // s の丸めで落ちた分（誤差なし）
        const __m128i bits = _mm_castpd_si128(s);
        const __m128d off = _mm_or_pd(_mm_cmplt_pd(err, _mm_setzero_pd()), _mm_cmpgt_pd(err, _mm_setzero_pd())); // 数でない時は偽
        const __m128i need = _mm_andnot_si128(bits, _mm_and_si128(_mm_castpd_si128(off), _mm_set1_epi64x(1))); // 落ちた分があり、末尾が 0 なら 1
        const __m128i away = _mm_sub_epi64(_mm_setzero_si128(), _mm_srli_epi64(_mm_xor_si128(bits, _mm_castpd_si128(err)), 63)); // 符号が違えば全部1
        return _mm_castsi128_pd(_mm_add_epi64(bits, _mm_sub_epi64(_mm_xor_si128(need, away), away)));
    }
    static LV50_INLINE F fma(F a, F b, F c) {
        const __m128d low = fused2(_mm_mul_pd(_mm_cvtps_pd(a), _mm_cvtps_pd(b)), _mm_cvtps_pd(c));
        const __m128d high = fused2(_mm_mul_pd(_mm_cvtps_pd(_mm_movehl_ps(a, a)), _mm_cvtps_pd(_mm_movehl_ps(b, b))), _mm_cvtps_pd(_mm_movehl_ps(c, c)));
        return _mm_movelh_ps(_mm_cvtpd_ps(low), _mm_cvtpd_ps(high));
    }
    static LV50_INLINE __m128 fma1(__m128 a, const float* b, __m128 c) { return fma(a, _mm_load_ss(b), c); }
};

template<class V> using MoveV = std::conditional_t<std::is_same_v<V, V128>, V128e, V>;

#ifdef _MSC_VER
#include "net/lnet_256.h"
struct V256 {
    using Blocks = Blocks256<V256>;
    using F = __m256;
    using I = __m256i;
    static constexpr int N = 8, NV = 2;
    static LV50_INLINE F load(const float* p) { return _mm256_loadu_ps(p); }
    static LV50_INLINE void store(float* p, F a) { _mm256_storeu_ps(p, a); }
    static LV50_INLINE F set(float x) { return _mm256_set1_ps(x); }
    static LV50_INLINE F add(F a, F b) { return _mm256_add_ps(a, b); }
    static LV50_INLINE F sub(F a, F b) { return _mm256_sub_ps(a, b); }
    static LV50_INLINE F mul(F a, F b) { return _mm256_mul_ps(a, b); }
    static LV50_INLINE F div(F a, F b) { return _mm256_div_ps(a, b); }
    static LV50_INLINE F fma(F a, F b, F c) { return _mm256_fmadd_ps(a, b, c); }
    static LV50_INLINE __m128 fma1(__m128 a, const float* b, __m128 c) { return _mm_fmadd_ss(a, _mm_load_ss(b), c); }
    static LV50_INLINE F max(F a, F b) { return _mm256_max_ps(a, b); }
    static LV50_INLINE F min(F a, F b) { return _mm256_min_ps(a, b); }
    static LV50_INLINE F abs(F a) { return _mm256_andnot_ps(_mm256_set1_ps(-0.0f), a); }
    static LV50_INLINE float total(F a, F b, F, F) {
        const F x = _mm256_add_ps(a, b);
        const __m128 z = _mm_setzero_ps();
        return V128::total(_mm256_castps256_ps128(x), z, _mm256_extractf128_ps(x, 1), z);
    }
    static LV50_INLINE F round(F a) { return _mm256_round_ps(a, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC); }
    static LV50_INLINE F pow2(F n) {
        return _mm256_castsi256_ps(_mm256_slli_epi32(_mm256_add_epi32(_mm256_cvtps_epi32(n), _mm256_set1_epi32(127)), 23));
    }
    static LV50_INLINE I toInt(F a) { return _mm256_cvtps_epi32(a); }
    static LV50_INLINE F toFloat(I a) { return _mm256_cvtepi32_ps(a); }
    static LV50_INLINE I loadI(const void* p) { return _mm256_loadu_si256(static_cast<const __m256i*>(p)); }
    static LV50_INLINE void storeI(void* p, I a) { _mm256_storeu_si256(static_cast<__m256i*>(p), a); }
    static LV50_INLINE void storeB(int8_t* p, I a) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_packs_epi16(_mm256_castsi256_si128(a), _mm256_extracti128_si256(a, 1))); }
    static LV50_INLINE F loadB(const int8_t* p) { return _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p)))); }
    static LV50_INLINE I pack(I a, I b) { return _mm256_permute4x64_epi64(_mm256_packs_epi32(a, b), 0xD8); }
    static LV50_INLINE I add16(I a, I b) { return _mm256_add_epi16(a, b); }
    static LV50_INLINE I sub16(I a, I b) { return _mm256_sub_epi16(a, b); }
    static LV50_INLINE I add32(I a, I b) { return _mm256_add_epi32(a, b); }
    static LV50_INLINE I or32(I a, I b) { return _mm256_or_si256(a, b); }
    // 16ビットの和 sum ＝ a＋b が溢れた筋に、0 でない印を付ける
    static LV50_INLINE I lost(I a, I b, I sum) { return _mm256_xor_si256(sum, _mm256_adds_epi16(a, b)); }
    static LV50_INLINE bool any(I a, I b) { return !_mm256_testz_si256(a, b); } // a と b の両方に立つビットがあるか
    static LV50_INLINE I pair(const int16_t* p) { return four256(p); }
    static LV50_INLINE I dot(I sum, I a, I b) { return _mm256_add_epi32(sum, _mm256_madd_epi16(a, b)); }
    static LV50_INLINE I zeroI() { return _mm256_setzero_si256(); }
    static LV50_INLINE void done() { _mm256_zeroupper(); }
    static constexpr bool BYTES = false;
    // ±127 の16ビット n 個（32の倍数）を、128 を足したバイトにする。同じ置き場の上でもよい（書く所は読む所より前）
    static LV50_INLINE void narrow(const int16_t* from, uint8_t* to, int n) {
        const __m256i flip = _mm256_set1_epi8(char(-128));
        for (int i = 0; i < n; i += 32) {
            const __m256i a = loadI(from + i), b = loadI(from + i + 16);
            storeI(to + i, _mm256_xor_si256(_mm256_permute4x64_epi64(_mm256_packs_epi16(a, b), 0xD8), flip));
        }
    }
};

struct V256n : V256 { // AVX-VNNI（12世代以後の Intel、Zen 5）
    using Blocks = Blocks256<V256n>;
    static LV50_INLINE I dot(I sum, I a, I b) { return _mm256_dpwssd_avx_epi32(sum, a, b); }
    static constexpr bool BYTES = true;
    static LV50_INLINE I quad(const uint8_t* p) { return four256(p); }
    static LV50_INLINE I dot8(I sum, I u, I s) { return _mm256_dpbusd_avx_epi32(sum, u, s); }
};

#include "net/lnet_512.h"
struct V512 {
    using Colours = Colours512;
    using Blocks = Blocks512;
    using F = __m512;
    using I = __m512i;
    static constexpr int N = 16, NV = 4;
    static LV50_INLINE F load(const float* p) { return _mm512_loadu_ps(p); }
    static LV50_INLINE void store(float* p, F a) { _mm512_storeu_ps(p, a); }
    static LV50_INLINE F set(float x) { return _mm512_set1_ps(x); }
    static LV50_INLINE F add(F a, F b) { return _mm512_add_ps(a, b); }
    static LV50_INLINE F sub(F a, F b) { return _mm512_sub_ps(a, b); }
    static LV50_INLINE F mul(F a, F b) { return _mm512_mul_ps(a, b); }
    static LV50_INLINE F div(F a, F b) { return _mm512_div_ps(a, b); }
    static LV50_INLINE F fma(F a, F b, F c) { return _mm512_fmadd_ps(a, b, c); }
    static LV50_INLINE __m128 fma1(__m128 a, const float* b, __m128 c) { return V256::fma1(a, b, c); }
    static LV50_INLINE F max(F a, F b) { return _mm512_max_ps(a, b); }
    static LV50_INLINE F min(F a, F b) { return _mm512_min_ps(a, b); }
    static LV50_INLINE F abs(F a) { return _mm512_abs_ps(a); }
    static LV50_INLINE float total(F a, F, F, F) { return V256::total(_mm512_castps512_ps256(a), _mm512_extractf32x8_ps(a, 1), _mm256_setzero_ps(), _mm256_setzero_ps()); }
    static LV50_INLINE F round(F a) { return _mm512_roundscale_ps(a, 0); }
    static LV50_INLINE F pow2(F n) {
        return _mm512_castsi512_ps(_mm512_slli_epi32(_mm512_add_epi32(_mm512_cvtps_epi32(n), _mm512_set1_epi32(127)), 23));
    }
    static LV50_INLINE I toInt(F a) { return _mm512_cvtps_epi32(a); }
    static LV50_INLINE F toFloat(I a) { return _mm512_cvtepi32_ps(a); }
    static LV50_INLINE I loadI(const void* p) { return _mm512_loadu_si512(p); }
    static LV50_INLINE void storeI(void* p, I a) { _mm512_storeu_si512(p, a); }
    static LV50_INLINE void storeB(int8_t* p, I a) { _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), _mm512_cvtepi16_epi8(a)); }
    static LV50_INLINE F loadB(const int8_t* p) { return _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)))); }
    static LV50_INLINE I pack(I a, I b) {
        return _mm512_permutexvar_epi64(_mm512_setr_epi64(0, 2, 4, 6, 1, 3, 5, 7), _mm512_packs_epi32(a, b));
    }
    static LV50_INLINE I add16(I a, I b) { return _mm512_add_epi16(a, b); }
    static LV50_INLINE I sub16(I a, I b) { return _mm512_sub_epi16(a, b); }
    static LV50_INLINE I add32(I a, I b) { return _mm512_add_epi32(a, b); }
    static LV50_INLINE I or32(I a, I b) { return _mm512_or_si512(a, b); }
    // 16ビットの和 sum ＝ a＋b が溢れた筋に、0 でない印を付ける
    static LV50_INLINE I lost(I a, I b, I sum) { return _mm512_xor_si512(sum, _mm512_adds_epi16(a, b)); }
    static LV50_INLINE bool any(I a, I b) { return _mm512_test_epi32_mask(a, b) != 0; } // a と b の両方に立つビットがあるか
    static LV50_INLINE I pair(const int16_t* p) { return four512(p); }
    static LV50_INLINE I dot(I sum, I a, I b) { return _mm512_dpwssd_epi32(sum, a, b); }
    static LV50_INLINE I zeroI() { return _mm512_setzero_si512(); }
    static LV50_INLINE void done() { _mm256_zeroupper(); }
    static constexpr bool BYTES = true;
    static LV50_INLINE I quad(const uint8_t* p) { return four512(p); }
    static LV50_INLINE I dot8(I sum, I u, I s) { return _mm512_dpbusd_epi32(sum, u, s); }
    static LV50_INLINE void narrow(const int16_t* from, uint8_t* to, int n) {
        const __m256i flip = _mm256_set1_epi8(char(-128));
        for (int i = 0; i < n; i += 32) _mm256_storeu_si256(reinterpret_cast<__m256i*>(to + i), _mm256_xor_si256(_mm512_cvtepi16_epi8(_mm512_loadu_si512(from + i)), flip));
    }
};

#include "net/lnet_body.h"
// LV50_KERNELS_APART：網の計算の本体を、別の翻訳単位（net/lnet_kernels.cpp）に置く。Windows の PGO は、実行した回数の多い関数だけを速さ優先で
// 組む。網の計算が一緒だと回数のほとんどを占め、木の探索や返しの読みまで、小ささ優先に回される。
#ifdef LV50_KERNELS_APART
std::unique_ptr<Engine> engineOf(Isa isa, const Raw& raw, const Options& options);
#endif
#if !defined(LV50_KERNELS_APART) || defined(LV50_KERNELS_HERE)
#ifndef LV50_KERNELS_APART
inline
#endif
std::unique_ptr<Engine> engineOf(Isa isa, const Raw& raw, const Options& options) {
    switch (isa) {
    case Isa::Sse41:
        if (options.int8 || options.int8Policy) return std::make_unique<Body<V128e>>(raw, options);
        return std::make_unique<Body<V128>>(raw, options);
    case Isa::Avx2: return std::make_unique<Body<V256>>(raw, options);
    case Isa::AvxVnni: return std::make_unique<Body<V256n>>(raw, options);
    case Isa::Avx512: return std::make_unique<Body<V512>>(raw, options);
    default: return nullptr;
    }
}
#endif
#else
namespace sse41 {
#include "net/lnet_body.h"
} // namespace sse41
#if LV50_WIDE
// 部品ごと命令の指定の中に置く：指定の付いた関数だけが新しい命令を使い、ほかの所（標準の部品など）は古い CPU でも動く形のまま。
#pragma GCC push_options
#pragma GCC target("avx2,fma")
namespace avx2 {
#include "net/lnet_256.h"
struct V256 {
    using Blocks = Blocks256<V256>;
    using F = __m256;
    using I = __m256i;
    static constexpr int N = 8, NV = 2;
    static LV50_INLINE F load(const float* p) { return _mm256_loadu_ps(p); }
    static LV50_INLINE void store(float* p, F a) { _mm256_storeu_ps(p, a); }
    static LV50_INLINE F set(float x) { return _mm256_set1_ps(x); }
    static LV50_INLINE F add(F a, F b) { return _mm256_add_ps(a, b); }
    static LV50_INLINE F sub(F a, F b) { return _mm256_sub_ps(a, b); }
    static LV50_INLINE F mul(F a, F b) { return _mm256_mul_ps(a, b); }
    static LV50_INLINE F div(F a, F b) { return _mm256_div_ps(a, b); }
    static LV50_INLINE F fma(F a, F b, F c) { return _mm256_fmadd_ps(a, b, c); }
    static LV50_INLINE __m128 fma1(__m128 a, const float* b, __m128 c) { return _mm_fmadd_ss(a, _mm_load_ss(b), c); }
    static LV50_INLINE F max(F a, F b) { return _mm256_max_ps(a, b); }
    static LV50_INLINE F min(F a, F b) { return _mm256_min_ps(a, b); }
    static LV50_INLINE F abs(F a) { return _mm256_andnot_ps(_mm256_set1_ps(-0.0f), a); }
    static LV50_INLINE float total(F a, F b, F, F) {
        const F x = _mm256_add_ps(a, b);
        const __m128 z = _mm_setzero_ps();
        return V128::total(_mm256_castps256_ps128(x), z, _mm256_extractf128_ps(x, 1), z);
    }
    static LV50_INLINE F round(F a) { return _mm256_round_ps(a, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC); }
    static LV50_INLINE F pow2(F n) {
        return _mm256_castsi256_ps(_mm256_slli_epi32(_mm256_add_epi32(_mm256_cvtps_epi32(n), _mm256_set1_epi32(127)), 23));
    }
    static LV50_INLINE I toInt(F a) { return _mm256_cvtps_epi32(a); }
    static LV50_INLINE F toFloat(I a) { return _mm256_cvtepi32_ps(a); }
    static LV50_INLINE I loadI(const void* p) { return _mm256_loadu_si256(static_cast<const __m256i*>(p)); }
    static LV50_INLINE void storeI(void* p, I a) { _mm256_storeu_si256(static_cast<__m256i*>(p), a); }
    static LV50_INLINE void storeB(int8_t* p, I a) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_packs_epi16(_mm256_castsi256_si128(a), _mm256_extracti128_si256(a, 1))); }
    static LV50_INLINE F loadB(const int8_t* p) { return _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p)))); }
    static LV50_INLINE I pack(I a, I b) { return _mm256_permute4x64_epi64(_mm256_packs_epi32(a, b), 0xD8); }
    static LV50_INLINE I add16(I a, I b) { return _mm256_add_epi16(a, b); }
    static LV50_INLINE I sub16(I a, I b) { return _mm256_sub_epi16(a, b); }
    static LV50_INLINE I add32(I a, I b) { return _mm256_add_epi32(a, b); }
    static LV50_INLINE I or32(I a, I b) { return _mm256_or_si256(a, b); }
    // 16ビットの和 sum ＝ a＋b が溢れた筋に、0 でない印を付ける
    static LV50_INLINE I lost(I a, I b, I sum) { return _mm256_xor_si256(sum, _mm256_adds_epi16(a, b)); }
    static LV50_INLINE bool any(I a, I b) { return !_mm256_testz_si256(a, b); } // a と b の両方に立つビットがあるか
    static LV50_INLINE I pair(const int16_t* p) {
        int x;
        std::memcpy(&x, p, 4);
        return _mm256_set1_epi32(x);
    }
    static LV50_INLINE I dot(I sum, I a, I b) { return _mm256_add_epi32(sum, _mm256_madd_epi16(a, b)); }
    static LV50_INLINE I zeroI() { return _mm256_setzero_si256(); }
    static LV50_INLINE void done() { _mm256_zeroupper(); }
    static constexpr bool BYTES = false;
    // ±127 の16ビット n 個（32の倍数）を、128 を足したバイトにする。同じ置き場の上でもよい（書く所は読む所より前）
    static LV50_INLINE void narrow(const int16_t* from, uint8_t* to, int n) {
        const __m256i flip = _mm256_set1_epi8(char(-128));
        for (int i = 0; i < n; i += 32) {
            const __m256i a = loadI(from + i), b = loadI(from + i + 16);
            storeI(to + i, _mm256_xor_si256(_mm256_permute4x64_epi64(_mm256_packs_epi16(a, b), 0xD8), flip));
        }
    }
};

#include "net/lnet_body.h"
} // namespace avx2
#pragma GCC pop_options
#pragma GCC push_options
#pragma GCC target("avx2,fma,avxvnni")
namespace vnni {
using avx2::V256;
#include "net/lnet_256.h"
struct V256n : V256 { // AVX-VNNI（12世代以後の Intel、Zen 5）
    using Blocks = Blocks256<V256n>;
    static LV50_INLINE I dot(I sum, I a, I b) { return _mm256_dpwssd_avx_epi32(sum, a, b); }
    static constexpr bool BYTES = true;
    static LV50_INLINE I quad(const uint8_t* p) {
        int x;
        std::memcpy(&x, p, 4);
        return _mm256_set1_epi32(x);
    }
    static LV50_INLINE I dot8(I sum, I u, I s) { return _mm256_dpbusd_avx_epi32(sum, u, s); }
};

#include "net/lnet_body.h"
} // namespace vnni
#pragma GCC pop_options
#pragma GCC push_options
#pragma GCC target("avx2,fma,avx512f,avx512dq,avx512bw,avx512vl,avx512vnni")
namespace avx512 {
using avx2::V256;
#include "net/lnet_512.h"
struct V512 {
    using Colours = Colours512;
    using Blocks = Blocks512;
    using F = __m512;
    using I = __m512i;
    static constexpr int N = 16, NV = 4;
    static LV50_INLINE F load(const float* p) { return _mm512_loadu_ps(p); }
    static LV50_INLINE void store(float* p, F a) { _mm512_storeu_ps(p, a); }
    static LV50_INLINE F set(float x) { return _mm512_set1_ps(x); }
    static LV50_INLINE F add(F a, F b) { return _mm512_add_ps(a, b); }
    static LV50_INLINE F sub(F a, F b) { return _mm512_sub_ps(a, b); }
    static LV50_INLINE F mul(F a, F b) { return _mm512_mul_ps(a, b); }
    static LV50_INLINE F div(F a, F b) { return _mm512_div_ps(a, b); }
    static LV50_INLINE F fma(F a, F b, F c) { return _mm512_fmadd_ps(a, b, c); }
    static LV50_INLINE __m128 fma1(__m128 a, const float* b, __m128 c) { return V256::fma1(a, b, c); }
    static LV50_INLINE F max(F a, F b) { return _mm512_max_ps(a, b); }
    static LV50_INLINE F min(F a, F b) { return _mm512_min_ps(a, b); }
    static LV50_INLINE F abs(F a) { return _mm512_abs_ps(a); }
    static LV50_INLINE float total(F a, F, F, F) { return V256::total(_mm512_castps512_ps256(a), _mm512_extractf32x8_ps(a, 1), _mm256_setzero_ps(), _mm256_setzero_ps()); }
    static LV50_INLINE F round(F a) { return _mm512_roundscale_ps(a, 0); }
    static LV50_INLINE F pow2(F n) {
        return _mm512_castsi512_ps(_mm512_slli_epi32(_mm512_add_epi32(_mm512_cvtps_epi32(n), _mm512_set1_epi32(127)), 23));
    }
    static LV50_INLINE I toInt(F a) { return _mm512_cvtps_epi32(a); }
    static LV50_INLINE F toFloat(I a) { return _mm512_cvtepi32_ps(a); }
    static LV50_INLINE I loadI(const void* p) { return _mm512_loadu_si512(p); }
    static LV50_INLINE void storeI(void* p, I a) { _mm512_storeu_si512(p, a); }
    static LV50_INLINE void storeB(int8_t* p, I a) { _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), _mm512_cvtepi16_epi8(a)); }
    static LV50_INLINE F loadB(const int8_t* p) { return _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)))); }
    static LV50_INLINE I pack(I a, I b) {
        return _mm512_permutexvar_epi64(_mm512_setr_epi64(0, 2, 4, 6, 1, 3, 5, 7), _mm512_packs_epi32(a, b));
    }
    static LV50_INLINE I add16(I a, I b) { return _mm512_add_epi16(a, b); }
    static LV50_INLINE I sub16(I a, I b) { return _mm512_sub_epi16(a, b); }
    static LV50_INLINE I add32(I a, I b) { return _mm512_add_epi32(a, b); }
    static LV50_INLINE I or32(I a, I b) { return _mm512_or_si512(a, b); }
    // 16ビットの和 sum ＝ a＋b が溢れた筋に、0 でない印を付ける
    static LV50_INLINE I lost(I a, I b, I sum) { return _mm512_xor_si512(sum, _mm512_adds_epi16(a, b)); }
    static LV50_INLINE bool any(I a, I b) { return _mm512_test_epi32_mask(a, b) != 0; } // a と b の両方に立つビットがあるか
    static LV50_INLINE I pair(const int16_t* p) {
        int x;
        std::memcpy(&x, p, 4);
        return _mm512_set1_epi32(x);
    }
    static LV50_INLINE I dot(I sum, I a, I b) { return _mm512_dpwssd_epi32(sum, a, b); }
    static LV50_INLINE I zeroI() { return _mm512_setzero_si512(); }
    static LV50_INLINE void done() { _mm256_zeroupper(); }
    static constexpr bool BYTES = true;
    static LV50_INLINE I quad(const uint8_t* p) {
        int x;
        std::memcpy(&x, p, 4);
        return _mm512_set1_epi32(x);
    }
    static LV50_INLINE I dot8(I sum, I u, I s) { return _mm512_dpbusd_epi32(sum, u, s); }
    static LV50_INLINE void narrow(const int16_t* from, uint8_t* to, int n) {
        const __m256i flip = _mm256_set1_epi8(char(-128));
        for (int i = 0; i < n; i += 32) _mm256_storeu_si256(reinterpret_cast<__m256i*>(to + i), _mm256_xor_si256(_mm512_cvtepi16_epi8(_mm512_loadu_si512(from + i)), flip));
    }
};

#include "net/lnet_body.h"
} // namespace avx512
#pragma GCC pop_options
#endif
inline std::unique_ptr<Engine> engineOf(Isa isa, const Raw& raw, const Options& options) {
    switch (isa) {
    case Isa::Sse41:
        if (options.int8 || options.int8Policy) return std::make_unique<sse41::Body<V128e>>(raw, options);
        return std::make_unique<sse41::Body<V128>>(raw, options);
#if LV50_WIDE
    case Isa::Avx2: return std::make_unique<avx2::Body<avx2::V256>>(raw, options);
    case Isa::AvxVnni: return std::make_unique<vnni::Body<vnni::V256n>>(raw, options);
    case Isa::Avx512: return std::make_unique<avx512::Body<avx512::V512>>(raw, options);
#endif
    default: return nullptr;
    }
}
#endif
#else
// arm64。積和は丸め1回なので、答えは AVX2 と1ビットも違わない（足す順も同じ）。
template<class V> using MoveV = V;
struct VNeon {
    using F = float32x4_t;
    using I = int32x4_t;
    static constexpr int N = 4, NV = 2;
    static LV50_INLINE F load(const float* p) { return vld1q_f32(p); }
    static LV50_INLINE void store(float* p, F a) { vst1q_f32(p, a); }
    static LV50_INLINE F set(float x) { return vdupq_n_f32(x); }
    static LV50_INLINE F add(F a, F b) { return vaddq_f32(a, b); }
    static LV50_INLINE F sub(F a, F b) { return vsubq_f32(a, b); }
    static LV50_INLINE F mul(F a, F b) { return vmulq_f32(a, b); }
    static LV50_INLINE F div(F a, F b) { return vdivq_f32(a, b); }
    static LV50_INLINE F fma(F a, F b, F c) { return vfmaq_f32(c, a, b); }
    static LV50_INLINE Lane fma1(Lane a, const float* b, Lane c) { return std::fma(a, *b, c); }
    static LV50_INLINE F max(F a, F b) { return vmaxq_f32(a, b); }
    static LV50_INLINE F min(F a, F b) { return vminq_f32(a, b); }
    static LV50_INLINE F abs(F a) { return vabsq_f32(a); }
    static LV50_INLINE float total(F a, F b, F c, F d) {
        const F x = vaddq_f32(vaddq_f32(a, c), vaddq_f32(b, d));
        const float32x2_t y = vadd_f32(vget_low_f32(x), vget_high_f32(x));
        return vget_lane_f32(y, 0) + vget_lane_f32(y, 1);
    }
    static LV50_INLINE F round(F a) { return vrndnq_f32(a); }
    static LV50_INLINE F pow2(F n) { return vreinterpretq_f32_s32(vshlq_n_s32(vaddq_s32(vcvtnq_s32_f32(n), vdupq_n_s32(127)), 23)); }
    static LV50_INLINE I toInt(F a) { return vcvtnq_s32_f32(a); }
    static LV50_INLINE F toFloat(I a) { return vcvtq_f32_s32(a); }
    static LV50_INLINE I loadI(const void* p) { return vreinterpretq_s32_u8(vld1q_u8(static_cast<const uint8_t*>(p))); }
    static LV50_INLINE void storeI(void* p, I a) { vst1q_u8(static_cast<uint8_t*>(p), vreinterpretq_u8_s32(a)); }
    static LV50_INLINE void storeB(int8_t* p, I a) { vst1_s8(p, vqmovn_s16(vreinterpretq_s16_s32(a))); }
    static LV50_INLINE F loadB(const int8_t* p) {
        int32_t x;
        std::memcpy(&x, p, 4);
        return vcvtq_f32_s32(vmovl_s16(vget_low_s16(vmovl_s8(vreinterpret_s8_s32(vdup_n_s32(x))))));
    }
    static LV50_INLINE I pack(I a, I b) { return vreinterpretq_s32_s16(vcombine_s16(vqmovn_s32(a), vqmovn_s32(b))); }
    static LV50_INLINE I add16(I a, I b) { return vreinterpretq_s32_s16(vaddq_s16(vreinterpretq_s16_s32(a), vreinterpretq_s16_s32(b))); }
    static LV50_INLINE I sub16(I a, I b) { return vreinterpretq_s32_s16(vsubq_s16(vreinterpretq_s16_s32(a), vreinterpretq_s16_s32(b))); }
    static LV50_INLINE I add32(I a, I b) { return vaddq_s32(a, b); }
    static LV50_INLINE I or32(I a, I b) { return vorrq_s32(a, b); }
    // 16ビットの和 sum ＝ a＋b が溢れた筋に、0 でない印を付ける
    static LV50_INLINE I lost(I a, I b, I sum) { return veorq_s32(sum, vreinterpretq_s32_s16(vqaddq_s16(vreinterpretq_s16_s32(a), vreinterpretq_s16_s32(b)))); }
    static LV50_INLINE bool any(I a, I b) { return vmaxvq_u32(vreinterpretq_u32_s32(vandq_s32(a, b))) != 0; } // a と b の両方に立つビットがあるか
    static LV50_INLINE I pair(const int16_t* p) {
        int32_t x;
        std::memcpy(&x, p, 4);
        return vdupq_n_s32(x);
    }
    struct Sum {
        int32x4_t low, high;
    };
    static LV50_INLINE Sum begin(I a) { return {vzip1q_s32(a, vdupq_n_s32(0)), vzip2q_s32(a, vdupq_n_s32(0))}; }
    static LV50_INLINE I end(Sum s) { return vpaddq_s32(s.low, s.high); }
    static LV50_INLINE Sum dot(Sum s, I a, I b) {
        const int16x8_t x = vreinterpretq_s16_s32(a), y = vreinterpretq_s16_s32(b);
        return {vmlal_s16(s.low, vget_low_s16(x), vget_low_s16(y)), vmlal_high_s16(s.high, x, y)};
    }
    static LV50_INLINE I zeroI() { return vdupq_n_s32(0); }
    static LV50_INLINE void done() {}
    static constexpr bool BYTES = false;
    static LV50_INLINE void narrow(const int16_t*, uint8_t*, int) {}
};
namespace plain {
#include "net/lnet_body.h"
} // namespace plain
#if defined(__clang__) && !defined(__ARM_FEATURE_DOTPROD)
#pragma clang attribute push(__attribute__((target("dotprod"))), apply_to = function)
#elif defined(__GNUC__) && defined(__aarch64__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC target("+dotprod")
#endif
namespace dotted {
struct VNeonDot : VNeon {
    static constexpr bool BYTES = true;
    static constexpr int LIFT = 0;
    static LV50_INLINE I quad(const uint8_t* p) {
        int32_t x;
        std::memcpy(&x, p, 4);
        return vdupq_n_s32(x);
    }
    static LV50_INLINE I dot8(I sum, I a, I b) {
        return vdotq_s32(sum, vreinterpretq_s8_s32(a), vreinterpretq_s8_s32(b));
    }
    static LV50_INLINE void narrow(const int16_t* from, uint8_t* to, int n) {
        for (int i = 0; i < n; i += 16)
            vst1q_u8(to + i, vreinterpretq_u8_s8(vcombine_s8(
                vmovn_s16(vld1q_s16(from + i)), vmovn_s16(vld1q_s16(from + i + 8)))));
    }
};
#include "net/lnet_body.h"
} // namespace dotted
#if defined(__clang__) && !defined(__ARM_FEATURE_DOTPROD)
#pragma clang attribute pop
#elif defined(__GNUC__) && defined(__aarch64__) && !defined(__clang__)
#pragma GCC pop_options
#endif
inline std::unique_ptr<Engine> engineOf(Isa isa, const Raw& raw, const Options& options) {
    if (isa == Isa::NeonDot) return std::make_unique<dotted::Body<dotted::VNeonDot>>(raw, options);
    return isa == Isa::Neon ? std::make_unique<plain::Body<VNeon>>(raw, options) : nullptr;
}
#endif

} // namespace lnet

class LNet : public Evaluator, public crew::Sharing {
public:
    void share(int threads) override { engine_->share(threads); }
    void reclaim() override { engine_->reclaim(); }
    void leave() override { engine_->leave(); }
    auto shared() const { return engine_->shared(); }
    auto sharedColumns() const { return engine_->sharedColumns(); }
    std::unique_ptr<lnet::Stripped> strip() { return engine_->strip(); }
#define LV50_SHARED_COLUMNS 1
    bool load(const std::filesystem::path& path, std::string& error, const lnet::Options& options = {}) {
        lnet::Isa best;
        if (!lnet::bestIsa(best)) return error = "SSE4.1 の無い CPU では動かない", false;
        if (options.force && !lnet::has(lnet::cpuCaps(), options.isa)) return error = std::string("この CPU に無い命令：") + lnet::isaName(options.isa), false;
        const auto isa = options.force ? options.isa : best;
        lnet::Raw raw;
        if (!raw.read(path, error)) return false;
        lnet::Options wide = options;
        wide.int8 = wide.int8Policy = false;
        auto engine = lnet::engineOf(isa, raw, wide);
        char text[96];
        std::snprintf(text, sizeof text, "lnet-c%ub%ul%ud%u-%016llx", raw.head.ch, raw.head.blocks, raw.head.layers, raw.head.d,
                      static_cast<unsigned long long>(raw.mark ^ uint64_t(std::llround(raw.head.vscale * 1e6))));
        std::string mark = text;
        if (options.int8) mark += raw.keysFit() ? "-i8-k8" : "-i8";
        if (options.int8Policy) mark += "-p8";
        if (!check(*engine, raw, path.filename().string(), error)) return false;
        if (options.int8 || options.int8Policy) {
            engine.reset();
            engine = lnet::engineOf(isa, raw, options);
        } else engine->strip();
        isa_ = isa, eye_ = raw.eye, fatal_ = raw.fatal, whole_ = raw.whole;
        mark_.swap(mark);
        engine_.swap(engine);
        return true;
    }
    void eval(const Feat* in, int n, Eval* out) override { engine_->eval(in, n, out, nullptr); }
    // 火力の目の口のある重みか。sight は、ある時だけ呼べる。
    bool eye() const { return eye_; }
    void sight(const Feat* in, int n, Eval* out, lnet::Sight* sight) { engine_->eval(in, n, out, eye_ ? sight : nullptr); }
    const char* name() const override { return mark_.c_str(); }
    bool fatalOrder() const override { return fatal_; }
    uint64_t fileMark() const { return whole_; } // 読んだファイルの、全部のバイトの印
    lnet::Isa isa() const { return isa_; }
    lnet::Counts counts() const { return engine_->counts(); }
    int workspaces() const { return engine_->workspaces(); }
    int64_t sharedBytes() const { return engine_->sharedBytes(); }
    int colours() const { return engine_->colours(); }

private:
    // 重みに添えた見本の答えと比べる。
    static bool check(lnet::Engine& engine, const lnet::Raw& raw, const std::string& path, std::string& error) {
        std::vector<Eval> got(raw.sample.size());
        std::vector<lnet::Sight> seen(raw.eye ? got.size() : 0);
        engine.eval(raw.sample.data(), int(raw.sample.size()), got.data(), raw.eye ? seen.data() : nullptr);
        for (size_t i = 0; i < got.size(); ++i) {
            const float *want = &raw.want[i * size_t(raw.answers)], *build = want + PLACEMENTS + 1, *fire = build + PLACEMENTS;
            bool ok = std::fabs(got[i].value - want[PLACEMENTS]) <= 0.01f; // （数でない値も落とす）
            for (int m = 0; m < PLACEMENTS; ++m)
                if (raw.sample[i].legal >> m & 1) ok = ok && std::fabs(got[i].logit[m] - want[m]) <= 0.1f && (!raw.eye || std::fabs(got[i].build[m] - build[m]) <= 0.1f);
            for (int k = 0, m = 0; raw.eye && k < 1 + lnet::EYE_BIGS; ++k)
                for (int s = 0; s < 2; ++s)
                    for (int t = 0; t < lnet::EYE_TIMES; ++t, ++m) ok = ok && std::fabs((k ? seen[i].reach[k - 1][s][t] : seen[i].level[s][t]) - fire[m]) <= 0.02f;
            if (!ok) return error = path + "：見本の答えと合わない（" + std::to_string(i) + " 件目）", false;
        }
        return true;
    }

    lnet::Isa isa_ = lnet::Isa::Sse41;
    bool eye_ = false, fatal_ = false;
    uint64_t whole_ = 0;
    std::unique_ptr<lnet::Engine> engine_;
    std::string mark_ = "lnet-未読込";
};

} // namespace juraic::net
