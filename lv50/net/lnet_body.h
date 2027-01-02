// 命令の組（V）ごとに作る計算。lnet.h が、組ごとの名前の中へ取り込む（何度も取り込むので、#pragma once は付けない）。

// ---- 行列の掛け算の芯 ---------------------------------------------------------------------------------------------
// 1度に M 行（5まで。AVX2 の16本の登録簿に収まる）×NV 本の出力。行列の並びは「帯（NV×N 個の出力）ごとに、入力の順」。
// 登録簿に確実に載せるため、配列を使わず名前で書く。

constexpr int ROWS = 5;
#define LV50_ROWS(X) X(0) X(1) X(2) X(3) X(4)

// c（M 行、間隔 cs）に a（M 行、間隔 as、入力 k 個、入力の間隔 ak）×w（入力ごとの間隔 ws）を足す。
template <class V, int M, int NV> void mulF(const float* a, ptrdiff_t as, ptrdiff_t ak, const float* w, ptrdiff_t ws, int k, float* c, ptrdiff_t cs) {
    using F = typename V::F;
    constexpr int N = V::N;
#define LV50_X(i)                                                                                                     \
    const float* const a##i = a + as * (i < M ? i : 0);                                                                \
    float* const c##i = c + cs * (i < M ? i : 0);                                                                      \
    F r##i##0{}, r##i##1{}, r##i##2{}, r##i##3{};                                                                      \
    if constexpr (i < M) {                                                                                             \
        r##i##0 = V::load(c##i);                                                                                       \
        if constexpr (NV > 1) r##i##1 = V::load(c##i + N);                                                             \
        if constexpr (NV > 2) r##i##2 = V::load(c##i + 2 * N);                                                         \
        if constexpr (NV > 3) r##i##3 = V::load(c##i + 3 * N);                                                         \
    }
    LV50_ROWS(LV50_X)
#undef LV50_X
    for (ptrdiff_t j = 0; j < k * ak; j += ak, w += ws) {
        const F w0 = V::load(w);
        F w1{}, w2{}, w3{};
        if constexpr (NV > 1) w1 = V::load(w + N);
        if constexpr (NV > 2) w2 = V::load(w + 2 * N);
        if constexpr (NV > 3) w3 = V::load(w + 3 * N);
#define LV50_X(i)                                                                                                     \
    if constexpr (i < M) {                                                                                             \
        const F x = V::set(a##i[j]);                                                                                   \
        r##i##0 = V::fma(x, w0, r##i##0);                                                                              \
        if constexpr (NV > 1) r##i##1 = V::fma(x, w1, r##i##1);                                                        \
        if constexpr (NV > 2) r##i##2 = V::fma(x, w2, r##i##2);                                                        \
        if constexpr (NV > 3) r##i##3 = V::fma(x, w3, r##i##3);                                                        \
    }
        LV50_ROWS(LV50_X)
#undef LV50_X
    }
#define LV50_X(i)                                                                                                     \
    if constexpr (i < M) {                                                                                             \
        V::store(c##i, r##i##0);                                                                                       \
        if constexpr (NV > 1) V::store(c##i + N, r##i##1);                                                             \
        if constexpr (NV > 2) V::store(c##i + 2 * N, r##i##2);                                                         \
        if constexpr (NV > 3) V::store(c##i + 3 * N, r##i##3);                                                         \
    }
    LV50_ROWS(LV50_X)
#undef LV50_X
}

template <class V, bool byte = false> struct Adding {
    static constexpr bool SPLIT = !byte && requires(typename V::I a) { V::begin(a); };
    static LV50_INLINE auto start(typename V::I a) {
        if constexpr (SPLIT) return V::begin(a);
        else return a;
    }
    static LV50_INLINE typename V::I end(auto s) {
        if constexpr (SPLIT) return V::end(s);
        else return s;
    }
};
template <class V> constexpr int lift() {
    if constexpr (requires { V::LIFT; }) return V::LIFT;
    else return 128;
}

// 16ビットの整数。入力は2個ずつ組にして掛け、32ビットの和を c に書く。
template <class V, int M, int NV> void mulI(const int16_t* a, ptrdiff_t as, const int16_t* w, int pairs, int32_t* c, ptrdiff_t cs) {
    using I = typename V::I;
    constexpr int N = V::N;
#define LV50_X(i)                                                                                                     \
    const int16_t* const a##i = a + as * (i < M ? i : 0);                                                              \
    auto r##i##0 = Adding<V>::start(V::zeroI()), r##i##1 = r##i##0, r##i##2 = r##i##0, r##i##3 = r##i##0;
    LV50_ROWS(LV50_X)
#undef LV50_X
    for (ptrdiff_t j = 0; j < pairs; ++j, w += ptrdiff_t(2) * N * NV) {
        const I w0 = V::loadI(w);
        I w1{}, w2{}, w3{};
        if constexpr (NV > 1) w1 = V::loadI(w + 2 * N);
        if constexpr (NV > 2) w2 = V::loadI(w + 4 * N);
        if constexpr (NV > 3) w3 = V::loadI(w + 6 * N);
#define LV50_X(i)                                                                                                     \
    if constexpr (i < M) {                                                                                             \
        const I x = V::pair(a##i + 2 * j);                                                                             \
        r##i##0 = V::dot(r##i##0, x, w0);                                                                              \
        if constexpr (NV > 1) r##i##1 = V::dot(r##i##1, x, w1);                                                        \
        if constexpr (NV > 2) r##i##2 = V::dot(r##i##2, x, w2);                                                        \
        if constexpr (NV > 3) r##i##3 = V::dot(r##i##3, x, w3);                                                        \
    }
        LV50_ROWS(LV50_X)
#undef LV50_X
    }
#define LV50_X(i)                                                                                                     \
    if constexpr (i < M) {                                                                                             \
        int32_t* const c##i = c + cs * i;                                                                              \
        V::storeI(c##i, Adding<V>::end(r##i##0)); \
        if constexpr (NV > 1) V::storeI(c##i + N, Adding<V>::end(r##i##1)); \
        if constexpr (NV > 2) V::storeI(c##i + 2 * N, Adding<V>::end(r##i##2)); \
        if constexpr (NV > 3) V::storeI(c##i + 3 * N, Adding<V>::end(r##i##3)); \
    }
    LV50_ROWS(LV50_X)
#undef LV50_X
}

// a の4色の塊（k 個ずつ並ぶ）のどれにも同じ重み w（k 個 → NV×N 個）を掛け、4色に共通の和 same を足して c に書く。
// c も k 個ずつ並ぶので、塊の後ろにはみ出した分は、次の塊が上書きする。
template <class V, int NV> void mulColours(const int16_t* a, int k, const int16_t* w, const int32_t* same, int32_t* c) {
    using I = typename V::I;
    constexpr int N = V::N;
#define LV50_COLOURS(X) X(0) X(1) X(2) X(3)
    const I s0 = V::loadI(same);
    I s1{}, s2{};
    if constexpr (NV > 1) s1 = V::loadI(same + N);
    if constexpr (NV > 2) s2 = V::loadI(same + 2 * N);
#define LV50_X(i)                                                                                                     \
    const int16_t* const a##i = a + ptrdiff_t(k) * i;                                                                  \
    auto r##i##0 = Adding<V>::start(s0), r##i##1 = Adding<V>::start(s1), r##i##2 = Adding<V>::start(s2);
    LV50_COLOURS(LV50_X)
#undef LV50_X
    for (ptrdiff_t j = 0; j < k; j += 2, w += ptrdiff_t(2) * N * NV) {
        const I w0 = V::loadI(w);
        I w1{}, w2{};
        if constexpr (NV > 1) w1 = V::loadI(w + 2 * N);
        if constexpr (NV > 2) w2 = V::loadI(w + 4 * N);
#define LV50_X(i)                                                                                                     \
    const I x##i = V::pair(a##i + j);                                                                                  \
    r##i##0 = V::dot(r##i##0, x##i, w0);                                                                               \
    if constexpr (NV > 1) r##i##1 = V::dot(r##i##1, x##i, w1);                                                         \
    if constexpr (NV > 2) r##i##2 = V::dot(r##i##2, x##i, w2);
        LV50_COLOURS(LV50_X)
#undef LV50_X
    }
#define LV50_X(i)                                                                                                     \
    V::storeI(c + ptrdiff_t(k) * i, Adding<V>::end(r##i##0)); \
    if constexpr (NV > 1) V::storeI(c + ptrdiff_t(k) * i + N, Adding<V>::end(r##i##1)); \
    if constexpr (NV > 2) V::storeI(c + ptrdiff_t(k) * i + 2 * N, Adding<V>::end(r##i##2));
    LV50_COLOURS(LV50_X)
#undef LV50_X
#undef LV50_COLOURS
}

// 8ビット。入力は128を足したバイトを4個ずつ組にして重み（±127）と掛ける。128 の分は、和の初めの値 off で引いておく。
template <class V, int M, int NV> void mulB(const uint8_t* a, ptrdiff_t as, const int8_t* w, int quads, const int32_t* off, int32_t* c, ptrdiff_t cs) {
    using I = typename V::I;
    constexpr int N = V::N;
    const I o0 = V::loadI(off);
    I o1 = o0, o2 = o0, o3 = o0;
    if constexpr (NV > 1) o1 = V::loadI(off + N);
    if constexpr (NV > 2) o2 = V::loadI(off + 2 * N);
    if constexpr (NV > 3) o3 = V::loadI(off + 3 * N);
#define LV50_X(i)                                                                                                     \
    const uint8_t* const a##i = a + as * (i < M ? i : 0);                                                              \
    I r##i##0 = o0, r##i##1 = o1, r##i##2 = o2, r##i##3 = o3;
    LV50_ROWS(LV50_X)
#undef LV50_X
    for (ptrdiff_t j = 0; j < quads; ++j, w += ptrdiff_t(4) * N * NV) {
        const I w0 = V::loadI(w);
        I w1{}, w2{}, w3{};
        if constexpr (NV > 1) w1 = V::loadI(w + 4 * N);
        if constexpr (NV > 2) w2 = V::loadI(w + 8 * N);
        if constexpr (NV > 3) w3 = V::loadI(w + 12 * N);
#define LV50_X(i)                                                                                                     \
    if constexpr (i < M) {                                                                                             \
        const I x = V::quad(a##i + 4 * j);                                                                             \
        r##i##0 = V::dot8(r##i##0, x, w0);                                                                             \
        if constexpr (NV > 1) r##i##1 = V::dot8(r##i##1, x, w1);                                                       \
        if constexpr (NV > 2) r##i##2 = V::dot8(r##i##2, x, w2);                                                       \
        if constexpr (NV > 3) r##i##3 = V::dot8(r##i##3, x, w3);                                                       \
    }
        LV50_ROWS(LV50_X)
#undef LV50_X
    }
#define LV50_X(i)                                                                                                     \
    if constexpr (i < M) {                                                                                             \
        int32_t* const c##i = c + cs * i;                                                                              \
        V::storeI(c##i, r##i##0);                                                                                      \
        if constexpr (NV > 1) V::storeI(c##i + N, r##i##1);                                                            \
        if constexpr (NV > 2) V::storeI(c##i + 2 * N, r##i##2);                                                        \
        if constexpr (NV > 3) V::storeI(c##i + 3 * N, r##i##3);                                                        \
    }
    LV50_ROWS(LV50_X)
#undef LV50_X
}

// AVX-512 の6行。1帯の重みを6行で共有する。64出力なら和24本、32出力なら12本。
template <class V, int NV, class A, class Wt>
void mul6(const A* a, ptrdiff_t as, const Wt* w, int groups, const int32_t* off, int32_t* c, ptrdiff_t cs) {
    static_assert(V::N == 16 && (NV == 4 || NV == 2));
    using I = typename V::I;
    constexpr bool byte = std::is_same_v<A, uint8_t>;
    constexpr int step = byte ? 4 : 2;
    constexpr int N = V::N;
    I o0 = V::zeroI(), o1 = o0, o2 = o0, o3 = o0;
    if constexpr (byte) {
        o0 = V::loadI(off);
        o1 = V::loadI(off + N);
        if constexpr (NV == 4) {
            o2 = V::loadI(off + 2 * N);
            o3 = V::loadI(off + 3 * N);
        }
    }
#define LV50_SIX(X) LV50_ROWS(X) X(5)
#define LV50_X(i) I r##i##0 = o0, r##i##1 = o1, r##i##2 = o2, r##i##3 = o3;
    LV50_SIX(LV50_X)
#undef LV50_X
    for (ptrdiff_t j = 0; j < groups; ++j, w += step * N * NV) {
        const I w0 = V::loadI(w), w1 = V::loadI(w + step * N);
        I w2{}, w3{};
        if constexpr (NV == 4) {
            w2 = V::loadI(w + 2 * step * N);
            w3 = V::loadI(w + 3 * step * N);
        }
#define LV50_X(i) { \
    const A* const p = a + as * i + step * j; \
    if constexpr (byte) { \
        const I x = V::quad(p); \
        r##i##0 = V::dot8(r##i##0, x, w0); \
        r##i##1 = V::dot8(r##i##1, x, w1); \
        if constexpr (NV == 4) { \
            r##i##2 = V::dot8(r##i##2, x, w2); \
            r##i##3 = V::dot8(r##i##3, x, w3); \
        } \
    } else { \
        const I x = V::pair(p); \
        r##i##0 = V::dot(r##i##0, x, w0); \
        r##i##1 = V::dot(r##i##1, x, w1); \
        if constexpr (NV == 4) { \
            r##i##2 = V::dot(r##i##2, x, w2); \
            r##i##3 = V::dot(r##i##3, x, w3); \
        } \
    } \
}
        LV50_SIX(LV50_X)
#undef LV50_X
    }
#define LV50_X(i) \
    V::storeI(c + cs * i, r##i##0); \
    V::storeI(c + cs * i + N, r##i##1); \
    if constexpr (NV == 4) { \
        V::storeI(c + cs * i + 2 * N, r##i##2); \
        V::storeI(c + cs * i + 3 * N, r##i##3); \
    }
    LV50_SIX(LV50_X)
#undef LV50_X
#undef LV50_SIX
}

// n は32の倍数。gemmI・gemmB からは64の倍数の時だけ呼ぶ。
template <class V, class A, class Wt>
void gemm6(const A* a, ptrdiff_t as, int groups, const Wt* w, const int32_t* off, int n, int32_t* c, ptrdiff_t cs) {
    constexpr int step = std::is_same_v<A, uint8_t> ? 4 : 2;
    int j = 0;
    for (; j + 64 <= n; j += 64)
        mul6<V, 4>(a, as, w + ptrdiff_t(j) * step * groups, groups, off ? off + j : nullptr, c + j, cs);
    if (j < n)
        mul6<V, 2>(a, as, w + ptrdiff_t(j) * step * groups, groups, off ? off + j : nullptr, c + j, cs);
}

// 1行だけの積：和が NV 本では、前の積を待つ。帯を並べて8本にする（n は 8×N の倍数）。
template <class V, class A, class Wt> void gemm1(const A* a, int groups, const Wt* w, const int32_t* off, int n, int32_t* c) {
    using I = typename V::I;
    constexpr bool byte = std::is_same_v<A, uint8_t>;
    constexpr int step = byte ? 4 : 2, N = V::N, NV = V::NV;
    const ptrdiff_t band = ptrdiff_t(step) * N * NV * groups;
#define LV50_EIGHT(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7)
    for (int o = 0; o < n; o += 8 * N, w += band * (8 / NV), c += 8 * N) {
#define LV50_X(i)                                                                                                     \
    const Wt* const w##i = w + band * (i / NV) + ptrdiff_t(step) * N * (i % NV);                                       \
    auto r##i = Adding<V, byte>::start(byte ? V::loadI(off + o + N * i) : V::zeroI());
        LV50_EIGHT(LV50_X)
#undef LV50_X
        for (ptrdiff_t j = 0; j < groups; ++j) {
            I x;
            if constexpr (byte) x = V::quad(a + 4 * j);
            else x = V::pair(a + 2 * j);
            const ptrdiff_t at = j * step * N * NV;
#define LV50_X(i)                                                                                                     \
    if constexpr (byte) r##i = V::dot8(r##i, x, V::loadI(w##i + at));                                                  \
    else r##i = V::dot(r##i, x, V::loadI(w##i + at));
            LV50_EIGHT(LV50_X)
#undef LV50_X
        }
#define LV50_X(i) V::storeI(c + N * i, Adding<V, byte>::end(r##i));
        LV50_EIGHT(LV50_X)
#undef LV50_X
    }
#undef LV50_EIGHT
}

using MulB = void (*)(const uint8_t*, ptrdiff_t, const int8_t*, int, const int32_t*, int32_t*, ptrdiff_t);
template <class V, int... K> constexpr std::array<MulB, sizeof...(K)> tableB(std::integer_sequence<int, K...>) { return {&mulB<V, K / V::NV + 1, K % V::NV + 1>...}; }

using MulF = void (*)(const float*, ptrdiff_t, ptrdiff_t, const float*, ptrdiff_t, int, float*, ptrdiff_t);
using MulI = void (*)(const int16_t*, ptrdiff_t, const int16_t*, int, int32_t*, ptrdiff_t);
template <class V, int... K> constexpr std::array<MulF, sizeof...(K)> tableF(std::integer_sequence<int, K...>) { return {&mulF<V, K / V::NV + 1, K % V::NV + 1>...}; }
template <class V, int... K> constexpr std::array<MulI, sizeof...(K)> tableI(std::integer_sequence<int, K...>) { return {&mulI<V, K / V::NV + 1, K % V::NV + 1>...}; }

// c += a（m 行×k、行の間隔 as、入力の間隔 ak）× w（k×n）。帯に詰めた行列なら ws=0、そのままの行列（間隔 ws）でもよい。n は N の倍数。
template <class V> void gemmF(int m, const float* a, ptrdiff_t as, ptrdiff_t ak, int k, const float* w, ptrdiff_t ws, int n, float* c, ptrdiff_t cs) {
    static constexpr auto table = tableF<V>(std::make_integer_sequence<int, ROWS * V::NV>{});
    constexpr int P = V::N * V::NV;
    const int groups = (m + ROWS - 1) / ROWS;
    for (int j = 0; j < n; j += P) {
        const int nv = std::min(P, n - j) / V::N;
        for (int g = 0; g < groups; ++g) {
            const int r0 = m * g / groups, r1 = m * (g + 1) / groups;
            table[size_t((r1 - r0 - 1) * V::NV + nv - 1)](a + as * r0, as, ak, ws ? w + j : w + ptrdiff_t(j) * k, ws ? ws : nv * V::N, k, c + cs * r0 + j, cs);
        }
    }
}
template <class V> void gemmI(int m, const int16_t* a, ptrdiff_t as, int pairs, const int16_t* w, int n, int32_t* c, ptrdiff_t cs) {
    if constexpr (V::N == 16 && V::NV == 4)
        if (m == 6 && n % 64 == 0) return gemm6<V>(a, as, pairs, w, nullptr, n, c, cs);
    if constexpr (V::BYTES)
        if (m == 1 && n % (8 * V::N) == 0) return gemm1<V>(a, pairs, w, nullptr, n, c);
    static constexpr auto table = tableI<V>(std::make_integer_sequence<int, ROWS * V::NV>{});
    constexpr int P = V::N * V::NV;
    const int groups = (m + ROWS - 1) / ROWS;
    for (int j = 0; j < n; j += P) {
        const int nv = std::min(P, n - j) / V::N;
        for (int g = 0; g < groups; ++g) {
            const int r0 = m * g / groups, r1 = m * (g + 1) / groups;
            table[size_t((r1 - r0 - 1) * V::NV + nv - 1)](a + as * r0, as, w + ptrdiff_t(j) * 2 * pairs, pairs, c + cs * r0 + j, cs);
        }
    }
}

template <class V> void gemmB(int m, const uint8_t* a, ptrdiff_t as, int quads, const int8_t* w, const int32_t* off, int n, int32_t* c, ptrdiff_t cs) {
    if constexpr (V::N == 16 && V::NV == 4)
        if (m == 6 && n % 64 == 0) return gemm6<V>(a, as, quads, w, off, n, c, cs);
    if (m == 1 && n % (8 * V::N) == 0) return gemm1<V>(a, quads, w, off, n, c);
    static constexpr auto table = tableB<V>(std::make_integer_sequence<int, ROWS * V::NV>{});
    constexpr int P = V::N * V::NV;
    const int groups = (m + ROWS - 1) / ROWS;
    for (int j = 0; j < n; j += P) {
        const int nv = std::min(P, n - j) / V::N;
        for (int g = 0; g < groups; ++g) {
            const int r0 = m * g / groups, r1 = m * (g + 1) / groups;
            table[size_t((r1 - r0 - 1) * V::NV + nv - 1)](a + as * r0, as, w + ptrdiff_t(j) * 4 * quads, quads, off + j, c + cs * r0 + j, cs);
        }
    }
}

// 1つの問い q（n 個）と、6行ずつの鍵 a・b（行の間隔 step）と1行の鍵 c の点（13個）。
// 鍵ごとの足す順は mulF と同じ（0 から、入力の順に積和）。13本を並べて進めるので、前の積和を待つ時間が重ならない。
template <class V> void dots13(const float* q, const float* a, const float* b, ptrdiff_t step, const float* c, int n, float* out) {
#define LV50_KEYS(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12)
#define LV50_X(j) Lane r##j = laneZero();
    LV50_KEYS(LV50_X)
#undef LV50_X
    const float *a3 = a + 3 * step, *b3 = b + 3 * step;
    for (const float* const end = q + n; q < end; ++q, ++a, ++a3, ++b, ++b3, ++c) {
        const Lane x = laneLoad(q);
        r0 = V::fma1(x, a, r0), r1 = V::fma1(x, a + step, r1), r2 = V::fma1(x, a + 2 * step, r2);
        r3 = V::fma1(x, a3, r3), r4 = V::fma1(x, a3 + step, r4), r5 = V::fma1(x, a3 + 2 * step, r5);
        r6 = V::fma1(x, b, r6), r7 = V::fma1(x, b + step, r7), r8 = V::fma1(x, b + 2 * step, r8);
        r9 = V::fma1(x, b3, r9), r10 = V::fma1(x, b3 + step, r10), r11 = V::fma1(x, b3 + 2 * step, r11);
        r12 = V::fma1(x, c, r12);
    }
#define LV50_X(j) laneStore(out + j, r##j);
    LV50_KEYS(LV50_X)
#undef LV50_X
#undef LV50_KEYS
}

// get(出力, 入力)、bias(出力)
template <class V, class Get, class Bias> Lin pack(int n, int k, Get&& get, Bias&& bias) {
    Lin l;
    l.pairs = (k + 1) / 2, l.n = n;
    l.w.make(size_t(n) * size_t(l.pairs) * 2), l.scale.make(size_t(n)), l.b.make(size_t(n));
    constexpr int P = V::N * V::NV;
    std::vector<double> row(static_cast<size_t>(k));
    for (int o = 0; o < n; ++o) {
        for (int i = 0; i < k; ++i) row[size_t(i)] = double(get(o, i));
        const double s = weightScale(row.data(), k, QMAX);
        l.scale[size_t(o)] = float(1.0 / s), l.b[size_t(o)] = float(bias(o));
        const int j = o / P * P, width = std::min(P, n - j);
        for (int i = 0; i < k; ++i) l.w[size_t(j) * size_t(2 * l.pairs) + size_t(i / 2) * size_t(2 * width) + size_t((o - j) * 2 + i % 2)] = int16_t(std::lround(row[size_t(i)] * s));
    }
    return l;
}
// c（m 行、間隔 cs）= 層の出力。keep なら c に足す。y（m×n）：重みと入力の整数の内積、unit：入力の刻み
template <class V, bool keep> void finish(const Lin& l, int m, float unit, float* c, ptrdiff_t cs, const int32_t* y) {
    const auto u = V::set(unit);
    for (int r = 0; r < m; ++r, y += l.n, c += cs)
        for (int i = 0; i < l.n; i += V::N) {
            auto v = V::load(l.b.data() + i);
            if constexpr (keep) v = V::add(v, V::load(c + i));
            V::store(c + i, V::fma(V::toFloat(V::loadI(y + i)), V::mul(V::load(l.scale.data() + i), u), v));
        }
}
// 上の、y も計算する物。q：整数の入力（間隔 qs）、y：置き場
template <class V, bool keep = false> void apply(const Lin& l, int m, const int16_t* q, ptrdiff_t qs, float unit, float* c, ptrdiff_t cs, int32_t* y) {
    gemmI<V>(m, q, qs, l.pairs, l.w.data(), l.n, y, l.n);
    finish<V, keep>(l, m, unit, c, cs, y);
}
// 8ビットの層（重みは出力ごとに ±127）。入力の数 k は32の倍数。dpbusd の無い組では、同じ整数を16ビットの重みの並びに置く（答えは同じ）。
template <class V, class Get, class Bias> Lin pack8(int n, int k, Get&& get, Bias&& bias) {
    Lin l;
    l.pairs = k / 2, l.n = n;
    l.scale.make(size_t(n)), l.b.make(size_t(n));
    if constexpr (V::BYTES) l.quads = k / 4, l.w8.make(size_t(n) * size_t(k)), l.off.make(size_t(n));
    else l.w.make(size_t(n) * size_t(k));
    constexpr int P = V::N * V::NV;
    std::vector<double> row(static_cast<size_t>(k));
    for (int o = 0; o < n; ++o) {
        double top = 0;
        for (int i = 0; i < k; ++i) row[size_t(i)] = double(get(o, i)), top = std::max(top, std::fabs(row[size_t(i)]));
        const double s = top > 0 ? QBYTE / top : 1.0;
        l.scale[size_t(o)] = float(1.0 / s), l.b[size_t(o)] = float(bias(o));
        const int j = o / P * P, width = std::min(P, n - j);
        int32_t sum = 0;
        for (int i = 0; i < k; ++i) {
            const int v = int(std::lround(row[size_t(i)] * s));
            sum += v;
            if constexpr (V::BYTES) l.w8[size_t(j) * size_t(k) + size_t(i / 4) * size_t(4 * width) + size_t((o - j) * 4 + i % 4)] = int8_t(v);
            else l.w[size_t(j) * size_t(k) + size_t(i / 2) * size_t(2 * width) + size_t((o - j) * 2 + i % 2)] = int16_t(v);
        }
        if constexpr (V::BYTES) l.off[size_t(o)] = -lift<V>() * sum;
    }
    return l;
}
// 8ビットの層の、整数の内積 y（m×n）。bytes：128 を足したバイトの入力（行の間隔は入力の数）
template <class V> void productBytes(const Lin& l, int m, const uint8_t* bytes, int32_t* y) {
    gemmB<V>(m, bytes, ptrdiff_t(l.quads) * 4, l.quads, l.w8.data(), l.off.data(), l.n, y, l.n);
}
// 整数の内積 y（m×n）。8ビットの層では q（±127 の16ビット、行の間隔は入力の数）をその場でバイトに詰め直すので、q は壊れる。
template <class V> void product(const Lin& l, int m, int16_t* q, ptrdiff_t qs, int32_t* y) {
    if constexpr (V::BYTES)
        if (l.quads) {
            const int k = l.quads * 4;
            uint8_t* const bytes = reinterpret_cast<uint8_t*>(q);
            for (int r = 0; r < m; ++r) V::narrow(q + qs * r, bytes + ptrdiff_t(k) * r, k);
            return productBytes<V>(l, m, bytes, y);
        }
    gemmI<V>(m, q, qs, l.pairs, l.w.data(), l.n, y, l.n);
}
// 16ビットの層にも8ビットの層にも使う apply（q は壊れる）。
template <class V, bool keep = false> void run(const Lin& l, int m, int16_t* q, ptrdiff_t qs, float unit, float* c, ptrdiff_t cs, int32_t* y) {
    product<V>(l, m, q, qs, y);
    finish<V, keep>(l, m, unit, c, cs, y);
}
// x（rows 行×n、n は32の倍数）を ±limit の整数にして、刻みを返す
template <class V> float quant(const float* x, ptrdiff_t xs, int rows, int n, int16_t* q, ptrdiff_t qs, int limit = QMAX) {
    auto most = V::set(0.0f), b = most, c = most, d = most;
    for (int r = 0; r < rows; ++r) {
        const float* const p = x + xs * r;
        int i = 0;
        for (; i + 4 * V::N <= n; i += 4 * V::N) {
            most = V::max(most, V::abs(V::load(p + i))), b = V::max(b, V::abs(V::load(p + i + V::N)));
            c = V::max(c, V::abs(V::load(p + i + 2 * V::N))), d = V::max(d, V::abs(V::load(p + i + 3 * V::N)));
        }
        for (; i < n; i += V::N) most = V::max(most, V::abs(V::load(p + i)));
    }
    most = V::max(V::max(most, b), V::max(c, d));
    alignas(64) float lane[16];
    V::store(lane, most);
    float top = 0;
    for (int i = 0; i < V::N; ++i) top = std::max(top, lane[i]);
    const float step = top > 0 ? float(limit) / top : 1.0f;
    const auto k = V::set(step);
    for (int r = 0; r < rows; ++r)
        for (int i = 0; i < n; i += 2 * V::N)
            V::storeI(q + qs * r + i, V::pack(V::toInt(V::mul(V::load(x + xs * r + i), k)), V::toInt(V::mul(V::load(x + xs * r + i + V::N), k))));
    return 1.0f / step;
}

// ---- 1要素ずつの関数 ----------------------------------------------------------------------------------------------

template <class V> LV50_INLINE typename V::F expV(typename V::F x) {
    using F = typename V::F;
    x = V::max(x, V::set(-87.0f));
    const F n = V::round(V::mul(x, V::set(1.44269504088896341f)));
    F r = V::fma(n, V::set(-0.693359375f), x);
    r = V::fma(n, V::set(2.12194440e-4f), r);
    F p = V::fma(V::set(1.9875691500e-4f), r, V::set(1.3981999507e-3f));
    p = V::fma(p, r, V::set(8.3334519073e-3f));
    p = V::fma(p, r, V::set(4.1665795894e-2f));
    p = V::fma(p, r, V::set(1.6666665459e-1f));
    p = V::fma(p, r, V::set(5.0000001201e-1f));
    p = V::fma(V::mul(p, r), r, V::add(r, V::set(1.0f)));
    return V::mul(p, V::pow2(n));
}
// x·Φ(x) = max(x, 0) − t(|x|)、t(u) = u·(1−Φ(u))。t は 0〜4.5 の10次の多項式（誤差 1.6e-5 以下。その先の t は 1.5e-5 より小さい）
template <class V> void gelu(float* a, int n) {
    for (int i = 0; i < n; i += V::N) {
        const auto x = V::load(a + i), z = V::fma(V::min(V::abs(x), V::set(4.5f)), V::set(2 / 4.5f), V::set(-1.0f));
        auto p = V::fma(V::set(-0.0442360138f), z, V::set(0.0225840508f));
        p = V::fma(p, z, V::set(0.180277763f)), p = V::fma(p, z, V::set(-0.178053228f)), p = V::fma(p, z, V::set(-0.208082442f));
        p = V::fma(p, z, V::set(0.436025225f)), p = V::fma(p, z, V::set(-0.201935123f)), p = V::fma(p, z, V::set(-0.147540793f));
        p = V::fma(p, z, V::set(0.246478552f)), p = V::fma(p, z, V::set(-0.133017056f)), p = V::fma(p, z, V::set(0.0274990358f));
        V::store(a + i, V::sub(V::max(x, V::set(0.0f)), p));
    }
}

// 16本の筋に分けて足す（どの命令の組でも足す順が同じ）。n は16の倍数。
template <class V, class Get> LV50_INLINE float sum16(int n, Get&& get) {
    using F = typename V::F;
    F s0 = V::set(0.0f), s1 = s0, s2 = s0, s3 = s0;
    for (int i = 0; i < n; i += 16) {
        s0 = get(i, s0);
        if constexpr (V::N <= 8) s1 = get(i + V::N, s1);
        if constexpr (V::N <= 4) s2 = get(i + 2 * V::N, s2), s3 = get(i + 3 * V::N, s3);
    }
    return V::total(s0, s1, s2, s3);
}
template <class V> float dot(const float* a, const float* b, int n) {
    return sum16<V>(n, [&](int i, typename V::F s) { return V::fma(V::load(a + i), V::load(b + i), s); });
}
template <class V> void layerNorm(const float* x, float* y, int rows, int d, ptrdiff_t stride, const float* w, const float* b) {
    using F = typename V::F;
    for (int r = 0; r < rows; ++r, x += stride, y += stride) {
        const float mean = sum16<V>(d, [&](int i, F s) { return V::add(s, V::load(x + i)); }) / float(d);
        const F m = V::set(mean);
        const float var = sum16<V>(d, [&](int i, F s) {
            const F t = V::sub(V::load(x + i), m);
            return V::fma(t, t, s);
        }) / float(d);
        const F k = V::set(1.0f / std::sqrt(var + 1e-5f));
        for (int i = 0; i < d; i += V::N) V::store(y + i, V::fma(V::mul(V::sub(V::load(x + i), m), k), V::load(w + i), V::load(b + i)));
    }
}
template <class V> LV50_INLINE void addTo(float* c, const float* a, int n) {
    for (int i = 0; i < n; i += V::N) V::store(c + i, V::add(V::load(c + i), V::load(a + i)));
}

// ---- Winograd の1方向の変換 ---------------------------------------------------------------------------------------
// LEN 個の点から STEP 個の出力（窓は3）。GROW：入る側の変換で絶対値が大きくなる倍率の上限。G は重みの側。

struct F23 {
    static constexpr int LEN = 4, STEP = 2, GROW = 2;
    static constexpr double G[LEN][3] = {{1, 0, 0}, {0.5, 0.5, 0.5}, {0.5, -0.5, 0.5}, {0, 0, 1}};
    template <class V, class L, class S> static LV50_INLINE void in(L&& l, S&& s) {
        const auto a = l(0), b = l(1), c = l(2), d = l(3);
        s(0, V::sub16(a, c)), s(1, V::add16(b, c)), s(2, V::sub16(c, b)), s(3, V::sub16(b, d));
    }
    template <class V, class L, class S> static LV50_INLINE void out(L&& l, S&& s) {
        const auto a = l(0), b = l(1), c = l(2), d = l(3);
        s(0, V::add(V::add(a, b), c)), s(1, V::sub(V::sub(b, c), d));
    }
};

template <class R, class C> struct Grid {
    static constexpr int TR = (H + R::STEP - 1) / R::STEP, TC = (W + C::STEP - 1) / C::STEP, TILES = TR * TC, POINTS = R::LEN * C::LEN;
    static constexpr int PR = (TR - 1) * R::STEP + R::LEN, PC = (TC - 1) * C::STEP + C::LEN; // 縁の0を含めた入力の段と列
    static constexpr int LIMIT = 32767 / (R::GROW * C::GROW); // 入力の絶対値の上限（変換の後も16ビットに収まる）
};

// 1つの畳み込み（正規化の層と片寄りを溶かした後）
struct Conv {
    Buf<int16_t> w;   // [点][帯][入力の組][出力 P][2]
    Buf<float> scale; // [点][出力]
    Buf<float> bias;  // [出力]
    // 4色で同じ重みの時（k：色1つの面の数。0：分けない）の、分けた重み [点][入力の組][出力][2]
    int k = 0;
    Buf<int16_t> own; // 「自分の色 − ほかの色」：自分の色の面 → その色の面
    Buf<int16_t> mix; // 4色の面の和・共通の面 → どの色の面にも同じだけ足す分・共通の面
};

struct Scratch {
    Buf<int16_t> q, tmp, x, sum;
    Buf<int32_t> y, part;
    Buf<float> z;
};

template <class V, class R, class C> struct Wino {
    using G = Grid<R, C>;
    using F = typename V::F;
    using I = typename V::I;
    static constexpr int N2 = 2 * V::N; // 16ビットの筋の数

    // raw [出力 ch][入力 ch][3][3]。cp：32 の倍数に切り上げた面の数
    static void pack(Conv& c, const float* raw, const float* bias, int ch, int cp) {
        const int pairs = cp / 2;
        c.w.make(size_t(G::POINTS) * size_t(cp) * size_t(cp));
        c.scale.make(size_t(G::POINTS) * size_t(cp));
        c.bias.make(size_t(cp));
        std::copy(bias, bias + ch, c.bias.data());
        constexpr int P = V::N * V::NV;
        std::vector<double> row(size_t(cp), 0.0);
        for (int p = 0; p < G::POINTS; ++p)
            for (int o = 0; o < ch; ++o) {
                for (int i = 0; i < ch; ++i) {
                    const float* k = raw + (size_t(o) * size_t(ch) + size_t(i)) * 9;
                    double v = 0;
                    for (int a = 0; a < 3; ++a)
                        for (int b = 0; b < 3; ++b) v += R::G[p / C::LEN][a] * C::G[p % C::LEN][b] * double(k[a * 3 + b]);
                    row[size_t(i)] = v;
                }
                const double s = weightScale(row.data(), ch, 32767);
                c.scale[size_t(p) * size_t(cp) + size_t(o)] = float(1.0 / s);
                const int j = o / P * P, width = std::min(P, cp - j);
                for (int i = 0; i < ch; ++i)
                    c.w[size_t(p) * size_t(cp) * size_t(cp) + size_t(j) * size_t(2 * pairs) + size_t(i / 2) * size_t(2 * width) + size_t((o - j) * 2 + i % 2)] =
                        int16_t(std::lround(row[size_t(i)] * s));
            }
    }
    // 4色で同じ重みの畳み込み（colourPlanes が確かめた物）の重みを分ける。整数にした重みでも、どの色の行も同じ並びの時だけ。
    //   色 a の面 ＝ 自分×X[a] ＋ ほか×（4色の和 − X[a]）＋ 共通の面の分 ＝ (自分 − ほか)×X[a] ＋ （ほか×4色の和 ＋ 共通の面の分）
    // 後ろの括弧はどの色でも同じなので、1回だけ計算する。32ビットの整数の和は足す順に依らないので、分けない時と答えは同じ。
    static void split(Conv& c, int k, int cp) {
        if constexpr (V::N == 16)
            if (k != V::Colours::K || cp != V::Colours::FACES) return; // （ほかの大きさは、色の塊と登録簿の幅が合わず、分けても速くならない）
        constexpr int P = V::N * V::NV;
        const int colours = 4 * k, rest = cp - colours, wide = up(k, V::N), in = k + rest, out = wide + rest;
        if (k % 4 || wide / V::N > 3 || colours + wide - k > cp || (k > N2 && up(k, N2) > in)) return; // （rest はいつも 16 の倍数）
        const auto at = [&](int p, int o, int i) {
            const int j = o / P * P, width = std::min(P, cp - j);
            return int(c.w[size_t(p) * size_t(cp) * size_t(cp) + size_t(j) * size_t(cp) + size_t(i / 2) * size_t(2 * width) + size_t((o - j) * 2 + i % 2)]);
        };
        Buf<int16_t> own(size_t(G::POINTS) * size_t(k) * size_t(wide)), mix(size_t(G::POINTS) * size_t(in) * size_t(out));
        const auto put = [&](int16_t* w, int o, int i, int v) {
            const int j = o / P * P, width = std::min(P, out - j);
            w[size_t(j) * size_t(in) + size_t(i / 2) * size_t(2 * width) + size_t((o - j) * 2 + i % 2)] = int16_t(v);
        };
        for (int p = 0; p < G::POINTS; ++p) {
            int16_t *const a = &own[size_t(p) * size_t(k) * size_t(wide)], *const b = &mix[size_t(p) * size_t(in) * size_t(out)];
            for (int o = 0; o < cp; ++o)
                for (int i = 0; i < cp; ++i) { // 自分の色からは色1→色1、ほかの色からは色2→色1、共通の面へは色1からと同じか
                    const int column = i >= colours ? i : i % k + (o < colours && i / k != o / k ? k : 0);
                    if (at(p, o, i) != at(p, o < colours ? o % k : o, column)) return;
                }
            for (int o = 0; o < k; ++o) {
                for (int i = 0; i < k; ++i) {
                    const int other = at(p, o, k + i), more = at(p, o, i) - other;
                    if (std::abs(more) > 32767) return;
                    a[size_t(i / 2) * size_t(2 * wide) + size_t(o * 2 + i % 2)] = int16_t(more), put(b, o, i, other);
                }
                for (int i = 0; i < rest; ++i) put(b, o, k + i, at(p, o, colours + i));
            }
            for (int o = 0; o < rest; ++o)
                for (int i = 0; i < in; ++i) put(b, wide + o, i, at(p, colours + o, i < k ? i : colours + i - k));
        }
        c.k = k, c.own = std::move(own), c.mix = std::move(mix);
    }
    // y [点][窓][面] ＝ x [点][窓][面] × 重み
    static void multiply(const Conv& c, Scratch& s, int cp) {
        const int k = c.k;
        if (!k) {
            for (int p = 0; p < G::POINTS; ++p)
                gemmI<V>(G::TILES, s.x.data() + size_t(p) * G::TILES * size_t(cp), cp, cp / 2, c.w.data() + size_t(p) * size_t(cp) * size_t(cp), cp,
                         s.y.data() + size_t(p) * G::TILES * size_t(cp), cp);
            return;
        }
        constexpr int P = V::N * V::NV;
        const int colours = 4 * k, rest = cp - colours, wide = up(k, V::N), in = k + rest, out = wide + rest;
        int16_t* const sum = s.sum.data();
        int32_t* const same = s.part.data();
        alignas(64) int16_t lanes[2 * N2]; // 和の筋のうち、使う所。後ろの半分は最後の塊の分（余った筋は、隣の塊の値）
        for (int i = 0; i < 2 * N2; ++i) lanes[i] = i < N2 || k % N2 == 0 || i - N2 < k % N2 ? -1 : 0;
        for (int p = 0; p < G::POINTS; ++p) {
            const int16_t* const x = s.x.data() + size_t(p) * G::TILES * size_t(cp);
            const int16_t* const mix = c.mix.data() + size_t(p) * size_t(in) * size_t(out);
            if constexpr (V::N == 16) {
                using Colours = typename V::Colours;
                static_assert(G::TILES % Colours::TOGETHER == 0);
                const bool fits = Colours::gather(x, sum, G::TILES);
                int16_t* const high = sum + G::TILES * Colours::LINE;
                if (!fits) Colours::gatherWide(x, sum, high, G::TILES);
                gemmI<V>(G::TILES, sum, Colours::LINE, in / 2, mix, out, same, Colours::LINE);
                if (!fits) {
                    int32_t* const more = same + G::TILES * Colours::LINE;
                    gemmI<V>(G::TILES, high, 16, k / 2, mix, out, more, Colours::LINE);
                    Colours::addHigh(same, more, G::TILES);
                }
                Colours::spread(x, c.own.data() + size_t(p) * size_t(k) * size_t(wide), same, s.y.data() + size_t(p) * G::TILES * size_t(cp), G::TILES);
                continue;
            }
            bool large = false; // 4色の和が16ビットに入らない
            for (int i = 0; i < k; i += N2) {
                I over = V::zeroI();
                const int16_t* from = x + i;
                int16_t* to = sum + i;
                for (int t = 0; t < G::TILES; ++t, from += cp, to += in) { // （後ろの筋がはみ出して書く所は、後で上書きする）
                    const I a = V::loadI(from), b = V::loadI(from + k), d = V::loadI(from + 2 * k), e = V::loadI(from + 3 * k);
                    const I u = V::add16(a, b), v = V::add16(d, e), all = V::add16(u, v);
                    over = V::or32(over, V::or32(V::or32(V::lost(a, b, u), V::lost(d, e, v)), V::lost(u, v, all)));
                    V::storeI(to, all);
                }
                large = large || V::any(over, V::loadI(lanes + (i + N2 >= k ? N2 : 0)));
            }
            for (int t = 0; t < G::TILES; ++t) {
                const int16_t* const from = x + ptrdiff_t(t) * cp;
                int16_t* const to = sum + ptrdiff_t(t) * in;
                for (int i = 0; i < rest; i += 16) std::memcpy(to + k + i, from + colours + i, 16 * sizeof(int16_t));
            }
            int16_t* const high = sum + size_t(G::TILES) * size_t(in);
            if (large) // 和 ＝ 4×high ＋（残りの2ビットの和）に分ける
                for (int t = 0; t < G::TILES; ++t)
                    for (int i = 0; i < k; ++i) {
                        const int16_t* const from = x + ptrdiff_t(t) * cp + i;
                        const int a = from[0], b = from[k], d = from[2 * k], e = from[3 * k];
                        high[t * k + i] = int16_t((a >> 2) + (b >> 2) + (d >> 2) + (e >> 2)), sum[t * in + i] = int16_t((a & 3) + (b & 3) + (d & 3) + (e & 3));
                    }
            gemmI<V>(G::TILES, sum, in, in / 2, mix, out, same, out);
            if (large) {
                int32_t* const more = same + size_t(G::TILES) * size_t(out);
                for (int j = 0; j < out; j += P) gemmI<V>(G::TILES, high, k, k / 2, mix + size_t(j) * size_t(in), std::min(P, out - j), more + j, out);
                for (int i = 0; i < G::TILES * out; ++i) same[i] = int32_t(uint32_t(same[i]) + 4 * uint32_t(more[i]));
            }
            const int16_t* const own = c.own.data() + size_t(p) * size_t(k) * size_t(wide);
            int32_t* const y = s.y.data() + size_t(p) * G::TILES * size_t(cp);
            const auto each = wide / V::N == 1 ? mulColours<V, 1> : wide / V::N == 2 ? mulColours<V, 2> : mulColours<V, 3>;
            for (int t = 0; t < G::TILES; ++t) {
                const int32_t* const from = same + ptrdiff_t(t) * out;
                int32_t* const to = y + ptrdiff_t(t) * cp;
                each(x + ptrdiff_t(t) * cp, k, own, from, to);
                for (int i = 0; i < rest; i += V::N) V::storeI(to + colours + i, V::loadI(from + wide + i));
            }
        }
    }
    static void size(Scratch& s, int cp) {
        s.q.make(size_t(G::PR) * size_t(G::PC) * size_t(cp));
        s.tmp.make(size_t(R::LEN) * size_t(G::PC) * size_t(cp));
        s.x.make(size_t(G::POINTS) * size_t(G::TILES) * size_t(cp) + N2); // （終わりの余りは、4色の和が塊の先まで読む分）
        s.y.make(size_t(G::POINTS) * size_t(G::TILES) * size_t(cp));
        s.sum.make(size_t(2 * G::TILES) * size_t(cp) + N2);
        s.part.make(size_t(2 * G::TILES) * size_t(cp + V::N));
        s.z.make((size_t(R::LEN) * size_t(G::TC * C::STEP) + 1) * size_t(cp)); // 最後の1つは、盤の外の段の捨て場
    }
    // y = relu(畳み込み(x) + 片寄り + skip)。x・skip・y は [段][列][面]
    static void run(const Conv& c, const float* x, const float* skip, float* y, Scratch& s, int cp) {
        const F back = V::set(quant<V>(x, ptrdiff_t(W) * cp, H, W * cp, s.q.data() + size_t(G::PC + 1) * size_t(cp), ptrdiff_t(G::PC) * cp, G::LIMIT)), zero = V::set(0.0f);
        // 入る側：段の向き → 列の向き（縁の列はいつも0）
        for (int tr = 0; tr < G::TR; ++tr) {
            for (int col = 1; col <= W; ++col) {
                const int16_t* from = s.q.data() + (size_t(tr) * R::STEP * G::PC + size_t(col)) * size_t(cp);
                int16_t* to = s.tmp.data() + size_t(col) * size_t(cp);
                const ptrdiff_t down = ptrdiff_t(G::PC) * cp;
                for (int i = 0; i < cp; i += N2)
                    R::template in<V>([&](int j) { return V::loadI(from + down * j + i); }, [&](int j, I v) { V::storeI(to + down * j + i, v); });
            }
            for (int pr = 0; pr < R::LEN; ++pr)
                for (int tc = 0; tc < G::TC; ++tc) {
                    const int16_t* from = s.tmp.data() + (size_t(pr) * G::PC + size_t(tc) * C::STEP) * size_t(cp);
                    int16_t* to = s.x.data() + (size_t(pr) * C::LEN * G::TILES + size_t(tr) * G::TC + size_t(tc)) * size_t(cp);
                    const ptrdiff_t next = ptrdiff_t(G::TILES) * cp;
                    for (int i = 0; i < cp; i += N2)
                        C::template in<V>([&](int j) { return V::loadI(from + ptrdiff_t(cp) * j + i); }, [&](int j, I v) { V::storeI(to + next * j + i, v); });
                }
        }
        multiply(c, s, cp);
        // 出る側：列の向き → 段の向き
        constexpr int ZC = G::TC * C::STEP;
        float* const drop = s.z.data() + size_t(R::LEN) * ZC * size_t(cp);
        for (int tr = 0; tr < G::TR; ++tr) {
            for (int pr = 0; pr < R::LEN; ++pr)
                for (int tc = 0; tc < G::TC; ++tc) {
                    const size_t point = size_t(pr) * C::LEN;
                    const int32_t* from = s.y.data() + (point * G::TILES + size_t(tr) * G::TC + size_t(tc)) * size_t(cp);
                    const float* scale = c.scale.data() + point * size_t(cp);
                    float* to = s.z.data() + (size_t(pr) * ZC + size_t(tc) * C::STEP) * size_t(cp);
                    const ptrdiff_t next = ptrdiff_t(G::TILES) * cp;
                    for (int i = 0; i < cp; i += V::N)
                        C::template out<V>([&](int j) { return V::mul(V::toFloat(V::loadI(from + next * j + i)), V::load(scale + ptrdiff_t(cp) * j + i)); },
                                           [&](int j, F v) { V::store(to + ptrdiff_t(cp) * j + i, v); });
                }
            for (int col = 0; col < W; ++col) {
                const float* from = s.z.data() + size_t(col) * size_t(cp);
                float* to[R::STEP];
                const float* more[R::STEP];
                for (int j = 0; j < R::STEP; ++j) {
                    const int row = tr * R::STEP + j;
                    const size_t at = (size_t(row) * W + size_t(col)) * size_t(cp);
                    to[j] = row < H ? y + at : drop;
                    more[j] = row < H && skip ? skip + at : nullptr;
                }
                const ptrdiff_t down = ptrdiff_t(ZC) * cp;
                const float* bias = c.bias.data();
                if (skip)
                    for (int i = 0; i < cp; i += V::N)
                        R::template out<V>([&](int j) { return V::load(from + down * j + i); }, [&](int j, F v) {
                            v = V::fma(v, back, V::load(bias + i));
                            if (more[j]) v = V::add(v, V::load(more[j] + i));
                            V::store(to[j] + i, V::max(v, zero));
                        });
                else
                    for (int i = 0; i < cp; i += V::N)
                        R::template out<V>([&](int j) { return V::load(from + down * j + i); },
                                           [&](int j, F v) { V::store(to[j] + i, V::max(V::fma(v, back, V::load(bias + i)), zero)); });
            }
        }
    }
};

#include "net/lnet_blocks.h"

// ---- 本体 ---------------------------------------------------------------------------------------------------------

template <class V> class Body final : public Engine {
private:
    using F = typename V::F;
    using Tile = Wino<V, F23, F23>;
    static constexpr int BONES = 4;
    static constexpr int T = 2 * W + 1, SLOTS = (BAND + 3) * 2, WAYS = 4, KEY = 4, DENSE = 2 * SIDEN + GLOBN;

    struct Norm {
        Buf<float> w, b;
    };
    struct Layer {
        Norm n1, n2;
        Lin qkv, out, wide, back;
    };
    // 手の口が8ビットの時の、置き先を読む面の1個：dpbusd のある組では、積に入れる形（128 を足したバイト）のまま持つ
    using Face8 = std::conditional_t<V::BYTES, uint8_t, int16_t>;
    static constexpr int SHARED_BOARDS = 8192, SHARED_SIDES = 8192;
    struct SideKey {
        uint64_t board[KEY];
        int8_t col[W][COLN];
        uint8_t seat;
    };
    struct ColumnPool {
        struct alignas(64) Slot {
            std::atomic<unsigned> pins{0};
            std::atomic<bool> building{false};
            SideKey key{};
            uint64_t age = 0;
            float* data = nullptr;
            uint8_t lane = 0;
        };
        struct Release {
            void operator()(Slot* s) const { s->pins.fetch_sub(1, std::memory_order_release); }
        };
        using Owner = std::unique_ptr<Slot, Release>;
        struct alignas(64) Set {
            std::mutex lock;
            Slot* slots = nullptr;
            uint64_t clock = 0;
            crew::SharedStore::Counts count{};
        };
        static constexpr int sets = SHARED_SIDES / 4;
        std::unique_ptr<Set[]> index = std::make_unique<Set[]>(sets);
        std::unique_ptr<Slot[]> slots;
        Buf<float> data;
        size_t stride, ways;

        ColumnPool(size_t width, size_t count)
            : slots(std::make_unique<Slot[]>(sets * count)), data(sets * count * width, false),
              stride(width), ways(count) {
            for (size_t i = 0; i < sets; ++i)
                index[i].slots = slots.get() + i * ways;
            for (size_t i = 0; i < sets * ways; ++i)
                slots[i].data = data.data() + i * stride;
        }

        Slot* acquire(const SideKey& key, uint64_t hash, bool& hit) {
            Set& set = index[hash & (sets - 1)];
            std::unique_lock lock(set.lock);
            ++set.count.asked;
            Slot* free = nullptr;
            for (size_t j = 0; j < ways; ++j) {
                Slot& slot = set.slots[j];
                if (slot.age && !std::memcmp(&slot.key, &key, sizeof key)) {
                    if (slot.building.load(std::memory_order_acquire)) {
                        if (!slot.pins.load(std::memory_order_acquire)) {
                            free = &slot;
                            break;
                        }
                        lock.unlock();
                        for (int i = 0; i < 4096; ++i) {
                            if (!slot.building.load(std::memory_order_acquire)) break;
                            crew::relax();
                        }
                        lock.lock();
                        if (!slot.building.load(std::memory_order_acquire) &&
                            !std::memcmp(&slot.key, &key, sizeof key)) {
                            slot.pins.fetch_add(1, std::memory_order_relaxed);
                            slot.age = ++set.clock;
                            ++set.count.found;
                            hit = true;
                            return &slot;
                        }
                        ++set.count.twice;
                        return nullptr;
                    }
                    slot.pins.fetch_add(1, std::memory_order_relaxed);
                    slot.age = ++set.clock;
                    ++set.count.found;
                    lock.unlock();
                    hit = true;
                    return &slot;
                }
                if (!slot.pins.load(std::memory_order_acquire) && (!free || slot.age < free->age))
                    free = &slot;
            }
            if (!free) return nullptr;
            std::memcpy(&free->key, &key, sizeof key);
            free->age = ++set.clock;
            free->lane = 0;
            free->pins.store(1, std::memory_order_relaxed);
            free->building.store(true, std::memory_order_relaxed);
            return free;
        }

        crew::SharedStore::Counts counts() const {
            crew::SharedStore::Counts total{};
            for (int i = 0; i < sets; ++i) {
                std::lock_guard lock(index[i].lock);
                const auto& c = index[i].count;
                total.asked += c.asked;
                total.found += c.found;
                total.twice += c.twice;
            }
            return total;
        }

        int64_t filled() const {
            int64_t count = 0;
            for (int i = 0; i < sets; ++i) {
                std::lock_guard lock(index[i].lock);
                for (size_t j = 0; j < ways; ++j) count += index[i].slots[j].age != 0;
            }
            return count * int64_t(sizeof(SideKey) + stride * sizeof(float) + 1);
        }
    };

    struct Ctx {
        Scratch s;
        BlockRoom room; // in place of s, when the trunk is computed by Blocked
        Buf<float> x, y, h, n, a, b, c;
        Buf<int16_t> q, side, flat; // side・flat：盤1枚の面（列ごと・段ごとの並び）
        Buf<int32_t> sum;
        // 覚えた盤：鍵（1マス3ビット）、列のトークンに足す値 [列][幅]、置き先を読む面 [列×H＋段][面] とその刻み
        Buf<uint64_t> key;
        Buf<uint32_t> used;
        Buf<float> cols, unit;
        Buf<int16_t> face; // 手の口が16ビットの時だけ（8ビットの時は face8 だけを読む）。4色で同じ重みの幹の時は、どちらも持たない（tone・tone8 から読む）
        Buf<float> unit8; // 手の口が8ビットの時の、置き先を読む面（±127）とその刻み
        Buf<Face8> face8;
        // 4色で同じ重みの幹の時：盤だけで決まる色の番号で計算した幹の答え（面 [段×W＋列][面] とその刻み）。鍵もその番号の盤
        Buf<uint64_t> toneKey;
        Buf<uint32_t> toneUsed;
        Buf<float> toneUnit, toneUnit8;
        Buf<int16_t> tone;
        std::vector<crew::SharedStore::Face> faces;
        int16_t* toneAtSlot(size_t i, size_t size) {
            return faces.empty() ? &tone[i * size] : faces[i].get();
        }
        Buf<Face8> tone8;
        // 骨格の欄は、色の番号を入れ替えても同じ値（一番の塊を選ぶ決まりは 点・連鎖数・太い段・上に載っている数 だけで、出す数もその4つと塊の数だけ）。
        // だから盤の分は幹の答えと一緒に、置き方の分は「盤だけの番号の盤と組・置ける手」を鍵に覚える
        Buf<int8_t> toneBone;           // [盤][bone::BONE_SIDE]
        Buf<uint64_t> toneOf;           // 置き場ごとの、盤だけの番号の盤の鍵 [置き場][KEY]
        Buf<int> toneAt;                // 置き場ごとの、上の鍵の幹の答えがある所（ほかの盤に替わっている事がある）
        Buf<uint8_t> toneMap;           // 置き場ごとの、いまの色 → 盤だけの番号 [置き場][8]
        // 盤だけの番号の盤ごとに、前に列のトークンを作った時の色の番号（[盤][4]。0：まだ）と、その時の面と重みの整数の内積 [盤][列][幅]
        Buf<uint8_t> toneCols;
        Buf<int32_t> toneSum;
        struct Moves {
            uint64_t key[KEY + 1]{}; // 盤と、組・置ける手（0：空き）
            int8_t move[PLACEMENTS][bone::BONE_MOVE];
        };
        std::vector<Moves> moves;
        // 手の口の隠れ層のうち、置き先の2マスの面からの分は、盤・今の組・置き先だけで、置き方の欄からの分は、それに欄を足した物だけで決まる
        // （先の組・相手の盤だけが違う節で、何度も同じ物が出る）。それぞれ、重みとの整数の内積 [置き場][置ける手][幅] を覚える
        struct Placed {
            uint64_t key[KEY + 1]{}; // いまの番号の盤と、組・置ける手（0：空き）
            uint8_t cell[PLACEMENTS][4]{};
            int8_t move[PLACEMENTS][MOVEN]{}; // 置き先の分では、全部 0
            float unit = 0;          // 置き方の欄の分の刻み
            uint32_t used = 0;
        };
        std::vector<Placed> byCell, byMove;
        Buf<int32_t> cellSum, moveSum;
        uint32_t placedNow = 0;
        // 覚えた盤の骨格：盤の欄と、その盤で前に聞かれた組ごとの置き方の欄（盤1つに BONES 組まで。古い順に替える）
        struct Bones {
            int8_t side[bone::BONE_SIDE];
            uint8_t next = 0;
            uint64_t asked[BONES]{}; // 組と置ける手（0：空き）
            int8_t move[BONES][PLACEMENTS][bone::BONE_MOVE];
        };
        std::vector<Bones> bones;
        // 覚えた列の答え（席ごとの形）：鍵、古さ、中身、手の口の列の分があるか
        Buf<uint8_t> sideKey, sideLane;
        Buf<uint32_t> sideUsed, sideTag, knownTag, cellTag, moveTag;
        Buf<float> sideData;
        struct Projection {
            int8_t col[W][COLN]{};
            float unit = 0;
            bool valid = false;
        };
        std::vector<Projection> projected;
        Buf<int32_t> projection;
        std::vector<typename ColumnPool::Owner> held;
        bool compact = false;
        uint32_t sideNow = 0;
        uint32_t now = 0;
        Counts counts;
        int sets = 0, sideSets = 0; // 盤・列の答えの覚えの、組の数（Body の Memory から、作る時に決める）
        int knownMost = 0, placedMost = 0; // 下の known と、byCell・byMove の数（同じ）
        // 覚えた答え：入力が1バイトも違わない時だけ使う
        struct Known {
            bool have = false;
            Feat in;
            Eval out;
        };
        std::vector<Known> known;
        int64_t reused = 0;
    };
    static constexpr int KNOWN = 4096;
    static constexpr size_t TONE_MOVES = 4096; // 盤だけの番号で覚える、置き方の骨格の数
    static constexpr int PLACED = 512;         // 覚える、手の口の内積の数（置き先の分・置き方の欄の分のそれぞれ。幅128で、合わせて約12MB）
    // 列の答えに入る物の全部（重みと命令の組は置き場ごと）：盤（幹に入る 14×W マスを6で切った物）、その席の col の欄、席。
    // 組・予告・時刻・帯・骨格は状況の印の行と手の口の置き方の欄にだけ入る。
    struct Use {
        float* data = nullptr; // Packed rows and scales precede the column features.
        uint8_t* lane = nullptr;
        int at = -1;
        bool hit = false;
        typename ColumnPool::Slot* block = nullptr;
        bool fresh = false;
    };
    template <class Input> static uint64_t mixOf(const Input& f) {
        constexpr int LANES = 8, WORDS = int(sizeof(f) / 8);
        uint64_t w[WORDS + 1]{}, h[LANES]{1, 2, 3, 4, 5, 6, 7, 8};
        std::memcpy(w, &f, sizeof f);
        for (int i = 0; i < WORDS + 1; ++i) h[i % LANES] = (h[i % LANES] ^ w[i]) * 0x9E3779B97F4A7C15ull, h[i % LANES] ^= h[i % LANES] >> 29;
        uint64_t all = 0;
        for (const uint64_t x : h) all = (all ^ x) * 0xD6E8FEB86659FD93ull, all ^= all >> 32;
        return all;
    }

    const int ch, cp, blocks, d, heads, hd, hp, ffn; // cp：面を32の倍数に。hp：頭1つの幅を16の倍数に
    struct Memory {
        int sets = 0, sideSets = 0, known = KNOWN, placed = PLACED;
    };
    Memory alone, together; // スレッドごとの覚えの大きさ：ふだんと、全員で共有する覚えもある間
    int sets = 0, sideSets = 0, sideWays = 0; // sets・sideSets：alone と同じ数（0：覚えない）
    size_t sideSize = 0, kvSize = 0; // 列の答え1件の float の数、うち鍵と値の分
    const bool byte, bytePolicy; // 8ビットの層：注意の層、手の口の隠れ層
    const bool kv8; // Use packed column keys and values.
    const float vscale;
    float ph2b, vh2b;
    Buf<float> base, spread; // 入り口の表：何も無い盤の答え（位置の表込み） [マス][面]、隣の色の違い [9][7][面]
    std::vector<Conv> conv; // none when the trunk is computed by blocked
    BlockTrunk blocked;
    Lin col, fw0, fw2, st0, st2, vh0;
    Buf<int16_t> colOf[4]; // 4色で同じ重みの幹の時：col の整数の重みのうち、色 a+1 の面の分だけ [帯][入力の組][出力][2]
    std::vector<Layer> layer;
    Norm ln;
    Buf<float> tok, slot, vh2w;
    // 方策の隠れ層 = 軸の列（own の前半）＋子の列（own の後半）＋状況（state）＋今の組（hand）＋置き方の欄（fm0 → fm）＋2マスの面（cell）
    Lin own, state, fm0, fm, cell;
    Buf<float> hand, hot, ph2w;
    // 火力の目・骨格
    bool eye, boned;
    const int side;  // 席ごとの形の段の数
    const int planes; // 4色で同じ重みの幹の、色1つの面の数（0：普通の幹）
    Lin bs, bm;
    Lin eh0;
    Buf<float> eh2w, eh2b, pbw;
    float pbb = 0;

    // 全部のスレッドで共有する覚え（share を呼んだ後だけ）。スレッドごとの覚えが外れた時に見る
    std::unique_ptr<crew::SharedStore> boards;
    std::unique_ptr<ColumnPool> columns;
    std::atomic<crew::SharedStore*> lent{nullptr};
    std::atomic<ColumnPool*> lentColumns{nullptr};

    // スレッドごとの置き場の棚。計算する間（共有の覚えに触る間も）は、自分の番号の棚の錠を持つ。ほかのスレッドは別の棚を使うので、待ち合わない。
    struct alignas(64) Shelf {
        mutable std::mutex lock;
        std::unique_ptr<Ctx> ctx;
        uint64_t user = 0; // 最後に使ったスレッドの通し番号
    };
    std::array<Shelf, crew::ThreadNumber::MOST> shelves;
    mutable std::mutex lock; // 共有の覚えを作る・外す時と、total
    Counts total;            // 外した置き場の数え物の合計

    static Buf<float> vec(const std::vector<float>& a, int n) {
        Buf<float> b(static_cast<size_t>(n));
        std::copy(a.begin(), a.begin() + n, b.data());
        return b;
    }
    static Norm norm(const Raw::Lin& r, int n) { return {vec(r.w, n), vec(r.b, n)}; }
    static Lin linear(const Raw::Lin& r, int n, int k) {
        return pack<V>(n, k, [&](int o, int i) { return r.w[size_t(o) * size_t(k) + size_t(i)]; }, [&](int o) { return r.b[size_t(o)]; });
    }
    static Lin linear8(const Raw::Lin& r, int n, int k, bool bytes) {
        if (!bytes) return linear(r, n, k);
        return pack8<V>(n, k, [&](int o, int i) { return r.w[size_t(o) * size_t(k) + size_t(i)]; }, [&](int o) { return r.b[size_t(o)]; });
    }
    template <class Get, class Bias> static Lin packAs(bool bytes, int n, int k, Get&& get, Bias&& bias) {
        return bytes ? pack8<V>(n, k, get, bias) : pack<V>(n, k, get, bias);
    }

public:
    Body(const Raw& r, const Options& o)
        : ch(int(r.head.ch)), cp(up(ch, 32)), blocks(int(r.head.blocks)), d(int(r.head.d)), heads(int(r.head.heads)), hd(d / heads), hp(up(hd, 16)), ffn(int(r.head.ffn)),
          byte(o.int8), bytePolicy(o.int8Policy), kv8(o.int8 && r.keysFit()), vscale(r.head.vscale), ph2b(r.ph2.b[0]), vh2b(r.vh2.b[0]), eye(r.eye), boned(r.bone), side(int(r.side)), planes(colourPlanes(r)) {
        for (sets = o.remember > 0 ? 1 : 0; sets && sets * 2 * WAYS <= o.remember;) sets *= 2;
        kvSize = size_t(side) * W * 2 * size_t(d);
        if (kv8) kvSize = packedSize(side) / sizeof(float) + size_t(up(side * W * 2, 16));
        sideSize = kvSize + size_t(W) * size_t(d) * (1 + 2);
#ifndef LV50_SIDE_PROBE
        if (side && sets && o.rememberSide > 0) {
            sideWays = std::min(WAYS, std::max(o.rememberSide, 2)); // 同じ局面の2つの席が同時に入る
            for (sideSets = 1; sideSets * 2 * WAYS <= o.rememberSide;) sideSets *= 2;
        }
#endif
        alone = together = {sets, sideSets};
        while (o.rememberShared > 0 && together.sets > 1 && together.sets * WAYS > o.rememberShared) together.sets /= 2;
        while (o.rememberSideShared > 0 && together.sideSets > 1 && together.sideSets * WAYS > o.rememberSideShared) together.sideSets /= 2;
        const auto fewer = [](int most, int wanted) { return wanted > 0 ? int(std::bit_floor(unsigned(std::clamp(wanted, WAYS, most)))) : most; };
        together.known = fewer(KNOWN, o.knownShared), together.placed = fewer(PLACED, o.placedShared);
        entry(r);
        conv.resize(r.body.size());
        for (size_t i = 0; i < conv.size(); ++i) {
            Tile::pack(conv[i], r.body[i].w.data(), r.body[i].b.data(), ch, cp);
            if (planes) Tile::split(conv[i], planes, cp);
        }
        if constexpr (BLOCKED<V>)
            if (Blocked<V>::fits(conv, cp)) {
                blocked = Blocked<V>::pack(conv);
                conv.clear(), conv.shrink_to_fit();
                base = Blocked<V>::ordered(base), spread = Blocked<V>::ordered(spread);
            }
        col = pack<V>(d, H * cp, [&](int out, int in) { return in % cp < ch ? r.col.w[size_t(out) * size_t(ch * H) + size_t(in % cp * H + in / cp)] : 0.0f; },
                      [&](int out) { return r.col.b[size_t(out)]; });
        if (planes % 2 == 0)
            for (int a = 0; planes && a < 4; ++a) {
                constexpr int P = V::N * V::NV;
                colOf[a].make(size_t(d) * size_t(H * planes));
                for (int o = 0; o < d; ++o)
                    for (int i = 0; i < H * planes; ++i) {
                        const int j = o / P * P, width = std::min(P, d - j), from = i / planes * cp + a * planes + i % planes;
                        colOf[a][size_t(j) * size_t(H * planes) + size_t(i / 2) * size_t(2 * width) + size_t((o - j) * 2 + i % 2)] =
                            col.w[size_t(j) * size_t(2 * col.pairs) + size_t(from / 2) * size_t(2 * width) + size_t((o - j) * 2 + from % 2)];
                    }
            }
        tokens(r);
        for (const Raw::Layer& a : r.layer)
            layer.push_back({norm(a.n1, d), norm(a.n2, d), linear8(a.qkv, 3 * d, d, byte), linear8(a.out, d, d, byte), linear8(a.up, ffn, d, byte), linear8(a.down, d, ffn, byte)});
        ln = norm(r.ln, d);
        policy(r);
        vh0 = linear(r.vh0, d, 2 * d), vh2w = vec(r.vh2.w, d);
        if (eye) {
            eh0 = linear(r.eh0, d, 3 * d), eh2w = vec(r.eh2.w, EYE_OUTS * d), eh2b = vec(r.eh2.b, EYE_OUTS);
            pbw = vec(r.pb.w, d), pbb = r.pb.b[0];
        }
        if (boned) {
            const auto added = [&](const std::vector<float>& w, int k) { return pack<V>(d, k, [&](int o, int i) { return w[size_t(o) * size_t(k) + size_t(i)]; }, [](int) { return 0.0f; }); };
            bs = added(r.bs, 2 * bone::BONE_SIDE), bm = added(r.bm, bone::BONE_MOVE);
        }
    }

    void eval(const Feat* in, int n, Eval* out, Sight* sight) override {
        const crew::ThreadNumber& me = crew::ThreadNumber::mine();
        Shelf& mine = shelves[size_t(me.number)];
        const std::lock_guard<std::mutex> g(mine.lock);
        mine.user = me.serial; // （前のスレッドが残した置き場は、そのまま使う）
        if (!mine.ctx) mine.ctx = left(me.number);
        if (!mine.ctx) mine.ctx = fresh(memoryNow());
        else if (const Memory now = memoryNow(); mine.ctx->sets > now.sets ||
                 mine.ctx->sideSets > now.sideSets || mine.ctx->knownMost > now.known ||
                 mine.ctx->placedMost > now.placed || (planes && mine.ctx->faces.empty() && lent.load())) {
            const Counts was = mine.ctx->counts;
            mine.ctx.reset(), mine.ctx = fresh(now), mine.ctx->counts = was;
        }
        Loan c{mine.ctx};
        for (int i = 0; i < n; ++i) {
            if (sight || !sets) {
                one(*c, in[i], out[i], sight ? sight + i : nullptr);
                continue;
            }
            if (c->known.empty()) {
                c->knownTag.make(size_t(c->knownMost));
                c->known.resize(size_t(c->knownMost));
            }
            const uint64_t hash = mixOf(in[i]);
            const size_t slot = size_t(hash) & (c->known.size() - 1);
            typename Ctx::Known& k = c->known[slot];
            if (c->knownTag[slot] == uint32_t(hash >> 32) && k.have && !std::memcmp(&k.in, &in[i], sizeof(Feat))) {
                out[i] = k.out, ++c->counts.evals, ++c->reused;
                continue;
            }
            one(*c, in[i], out[i], nullptr);
            c->knownTag[slot] = uint32_t(hash >> 32);
            k.have = true, k.in = in[i], k.out = out[i];
        }
        V::done();
        c.whole = true;
    }
    int workspaces() const override {
        return int(std::count_if(shelves.begin(), shelves.end(), [](const Shelf& s) {
            const std::unique_lock<std::mutex> g(s.lock, std::try_to_lock);
            return !g || s.ctx; // （錠が取れない棚は、計算に使っている）
        }));
    }
    int64_t sharedBytes() const override {
        std::lock_guard<std::mutex> g(lock);
        return (boards ? boards->filled() : 0) + (columns ? columns->filled() : 0);
    }
    void reclaim() override { releaseIdle(0); }
    void leave() override { releaseIdle(crew::ThreadNumber::mine().serial); }
    void releaseIdle(uint64_t leaving) {
        std::unique_ptr<crew::SharedStore> oldBoards;
        std::unique_ptr<ColumnPool> oldColumns;
        std::array<std::unique_ptr<Ctx>, crew::ThreadNumber::MOST> gone;
        const std::lock_guard<std::mutex> g(lock);
        std::array<std::unique_lock<std::mutex>, crew::ThreadNumber::MOST> held;
        bool idle = true;
        for (size_t i = 0; i < shelves.size(); ++i) {
            Shelf& s = shelves[i];
            held[i] = std::unique_lock<std::mutex>(s.lock, std::try_to_lock);
            if (!held[i] || (s.ctx && s.user != leaving && s.user == crew::ThreadNumber::at(int(i)))) {
                idle = false;
                continue;
            }
            if (!s.ctx) continue;
            add(total, s.ctx->counts);
            s.ctx->held.clear();
            gone[i] = std::move(s.ctx);
        }
        if (idle) {
            lent.store(nullptr, std::memory_order_release);
            lentColumns.store(nullptr, std::memory_order_release);
            oldBoards = std::move(boards);
            oldColumns = std::move(columns);
        }
    }
    Counts counts() override {
        std::lock_guard<std::mutex> g(lock);
        Counts all = total;
        for (Shelf& s : shelves) {
            const std::lock_guard<std::mutex> h(s.lock);
            if (s.ctx) add(all, s.ctx->counts);
        }
        return all;
    }

    void share(int threads) override {
        std::lock_guard<std::mutex> g(lock);
        if (!sets) return;
        if (!boards) {
            const size_t cells = size_t(CELLS) * size_t(cp);
            size_t bytes = sizeof(float) + (planes ? 0 : sizeof(float) * size_t(W) * size_t(d));
            if (planes && boned) bytes += size_t(bone::BONE_SIDE);
            if (bytePolicy) bytes += sizeof(float) + sizeof(Face8) * cells;
            if (!planes && !bytePolicy) bytes += sizeof(int16_t) * cells;
            boards = std::make_unique<crew::SharedStore>(SHARED_BOARDS, KEY * sizeof(uint64_t), bytes,
                                                         planes ? sizeof(int16_t) * cells : 0);
            lent.store(boards.get(), std::memory_order_release);
        }
        if (!sideSets || columns) return;
#ifdef LV50_COLUMNS_PROBE
        LV50_COLUMNS_PROBE();
#endif
        const size_t local = size_t(together.sideSets) * size_t(sideWays);
        const size_t demand = size_t(std::max(1, threads)) * local;
        const size_t ways = demand > 2 * SHARED_SIDES ? 8 : demand > SHARED_SIDES ? 6 : 4;
        columns = std::make_unique<ColumnPool>(sideSize, ways);
        lentColumns.store(columns.get(), std::memory_order_release);
    }
    std::optional<crew::SharedStore::Counts> shared() const override {
        std::lock_guard<std::mutex> g(lock);
        if (!boards) return std::nullopt;
        return boards->counts();
    }
    std::optional<crew::SharedStore::Counts> sharedColumns() const override {
        std::lock_guard<std::mutex> g(lock);
        if (!columns) return std::nullopt;
        return columns->counts();
    }
    std::unique_ptr<Stripped> strip() override {
        auto big = std::make_unique<Big>();
        std::vector<std::unique_lock<std::mutex>> all;
        all.reserve(shelves.size()), big->ctx.reserve(shelves.size());
        std::lock_guard<std::mutex> g(lock);
        for (Shelf& s : shelves)
            if (!all.emplace_back(s.lock, std::try_to_lock)) return nullptr; // （計算している）
        for (Shelf& s : shelves)
            if (s.ctx) add(total, s.ctx->counts), big->ctx.push_back(std::move(s.ctx));
        lent.store(nullptr, std::memory_order_release), lentColumns.store(nullptr, std::memory_order_release);
        big->boards = std::move(boards), big->columns = std::move(columns);
        return big;
    }

    int colours() const override { return planes; }

private:
    // ---- 重みを詰める ----
    // 幹が「色1の k 面・色2・色3・色4・共通」と並び、入力の色の番号を入れ替えると出力の4つの塊が同じに入れ替わるだけの重みなら k（違えば0）。
    // 重みの全部を1つずつ見る（ビットで同じ時だけ）。
    static int colourPlanes(const Raw& r) {
        const int ch = int(r.head.ch);
        for (int k = (ch - 1) / 4; k > 0; --k) {
            const int C = 4 * k;
            const auto first = [&](int o) { return o < C ? o % k : o; }; // 同じ値のはずの、代わりの面（色1の塊）
            // 入力の面 i の代わり。n：色1つの入力の面の数、from：色1の面の始まり。自分の色なら色1、違う色なら色2の塊
            const auto stand = [&](int o, int i, int n, int from) {
                if (i < from || i >= from + 4 * n) return i;
                const int colour = (i - from) / n, plane = (i - from) % n;
                return from + plane + (o < C && colour != o / k ? n : 0);
            };
            const auto fits = [&](const Raw::Lin& a, int in, int n, int from) {
                for (int o = 0; o < ch; ++o) {
                    if (a.b[size_t(o)] != a.b[size_t(first(o))]) return false;
                    for (int i = 0; i < in; ++i)
                        if (std::memcmp(&a.w[size_t(o * in + i) * 9], &a.w[size_t(first(o) * in + stand(o, i, n, from)) * 9], 9 * sizeof(float))) return false;
                }
                return true;
            };
            bool ok = fits(r.inp, 9, 1, 1);
            for (int o = 0; ok && o < C; ++o) ok = !std::memcmp(&r.pos[size_t(o) * CELLS], &r.pos[size_t(first(o)) * CELLS], CELLS * sizeof(float));
            for (const Raw::Lin& a : r.body) ok = ok && fits(a, ch, k, 0);
            if (ok) return k;
        }
        return 0;
    }
    void entry(const Raw& r) {
        base.make(size_t(CELLS) * size_t(cp)), spread.make(size_t(9 * 7) * size_t(cp));
        const auto w = [&](int o, int i, int a, int b) { return double(r.inp.w[(size_t(o) * 9 + size_t(i)) * 9 + size_t(a * 3 + b)]); };
        for (int o = 0; o < ch; ++o) {
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b)
                    for (int c = 0; c < 7; ++c) spread[(size_t(a * 3 + b) * 7 + size_t(c)) * size_t(cp) + size_t(o)] = float(w(o, c, a, b) - w(o, 0, a, b));
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    double v = double(r.inp.b[size_t(o)]) + r.pos[size_t(o) * CELLS + size_t(y * W + x)];
                    for (int a = 0; a < 3; ++a)
                        for (int b = 0; b < 3; ++b) {
                            const int yy = y + a - 1, xx = x + b - 1;
                            if (yy < 0 || yy >= H || xx < 0 || xx >= W) continue;
                            v += w(o, 0, a, b) + w(o, 7, a, b) * (-1.0 + 2.0 * yy / (H - 1)) + w(o, 8, a, b) * (-1.0 + 2.0 * xx / (W - 1));
                        }
                    base[size_t(y * W + x) * size_t(cp) + size_t(o)] = float(v);
                }
        }
    }
    void tokens(const Raw& r) {
        const int pe = int(r.head.pe), pairs = SLOTS * pe;
        fw0 = linear(r.fw0, d, COLN), fw2 = linear(r.fw2, d, d), st2 = linear(r.st2, d, d);
        st0 = pack<V>(d, DENSE, [&](int o, int i) { return r.st0.w[size_t(o) * size_t(pairs + DENSE) + size_t(pairs + i)]; }, [&](int o) { return r.st0.b[size_t(o)]; });
        slot.make(size_t(SLOTS * 7) * size_t(d)), tok = vec(r.tok, T * d);
        for (int s = 0; s < SLOTS; ++s)
            for (int c = 0; c < 7; ++c)
                for (int o = 0; o < d; ++o) {
                    double v = 0;
                    for (int i = 0; i < pe; ++i) v += double(r.st0.w[size_t(o) * size_t(pairs + DENSE) + size_t(s * pe + i)]) * r.pe[size_t(c * pe + i)];
                    slot[size_t(s * 7 + c) * size_t(d) + size_t(o)] = float(v);
                }
    }
    // 隠れ層までの線形の層を、前もって掛け合わせておく。ph0 の入力は、軸の列・子の列・置き方の欄 fm・置き先の面 cell・状況 の順に d 本ずつ
    void policy(const Raw& r) {
        const int pe = int(r.head.pe), k = 2 * ch + 2 * pe;
        const auto ph = [&](int o, int part, int i) { return double(r.ph0.w[size_t(o) * size_t(5 * d) + size_t(part * d + i)]); };
        const auto none = [](int) { return 0.0; };
        std::vector<double> f(size_t(d) * size_t(d), 0.0), c(size_t(d) * size_t(k), 0.0), b(static_cast<size_t>(d));
        for (int o = 0; o < d; ++o) {
            b[size_t(o)] = r.ph0.b[size_t(o)];
            for (int j = 0; j < d; ++j) {
                const double x = ph(o, 2, j), y = ph(o, 3, j);
                b[size_t(o)] += x * r.fm2.b[size_t(j)] + y * r.cell.b[size_t(j)];
                for (int i = 0; i < d; ++i) f[size_t(o) * size_t(d) + size_t(i)] += x * r.fm2.w[size_t(j) * size_t(d) + size_t(i)];
                for (int i = 0; i < k; ++i) c[size_t(o) * size_t(k) + size_t(i)] += y * r.cell.w[size_t(j) * size_t(k) + size_t(i)];
            }
        }
        own = packAs(bytePolicy, 2 * d, d, [&](int o, int i) { return ph(o % d, o / d, i); }, none);
        state = packAs(bytePolicy, d, d, [&](int o, int i) { return ph(o, 4, i); }, [&](int o) { return b[size_t(o)]; });
        fm = packAs(bytePolicy, d, d, [&](int o, int i) { return f[size_t(o) * size_t(d) + size_t(i)]; }, none);
        cell = packAs(bytePolicy, d, 2 * cp, [&](int o, int i) { return i % cp < ch ? c[size_t(o) * size_t(k) + size_t(i / cp * ch + i % cp)] : 0.0; }, none);
        hand.make(size_t(2 * 7) * size_t(d));
        for (int s = 0; s < 2; ++s)
            for (int q = 0; q < 7; ++q)
                for (int o = 0; o < d; ++o) {
                    double v = 0;
                    for (int i = 0; i < pe; ++i) v += c[size_t(o) * size_t(k) + size_t(2 * ch + s * pe + i)] * r.pe[size_t(q * pe + i)];
                    hand[size_t(s * 7 + q) * size_t(d) + size_t(o)] = float(v);
                }
        fm0 = pack<V>(d, MOVEN, [&](int o, int i) { return r.fm0.w[size_t(o) * (MOVEN + PLACEMENTS) + size_t(i)]; }, [&](int o) { return r.fm0.b[size_t(o)]; });
        hot.make(size_t(PLACEMENTS) * size_t(d));
        for (int m = 0; m < PLACEMENTS; ++m)
            for (int o = 0; o < d; ++o) hot[size_t(m) * size_t(d) + size_t(o)] = r.fm0.w[size_t(o) * (MOVEN + PLACEMENTS) + size_t(MOVEN + m)];
        ph2w = vec(r.ph2.w, d);
    }

    // ---- スレッドごとの置き場 ----
    struct Big final : Stripped {
        std::unique_ptr<crew::SharedStore> boards;
        std::unique_ptr<ColumnPool> columns;
        std::vector<std::unique_ptr<Ctx>> ctx;
    };
    struct Loan { // 使っている置き場。計算が例外で終わった時は、書きかけなので捨てる
        std::unique_ptr<Ctx>& ctx;
        bool whole = false;
        ~Loan() {
            if (!whole) ctx.reset();
        }
        Ctx& operator*() const { return *ctx; }
        Ctx* operator->() const { return ctx.get(); }
    };
    // 終わったスレッドが残した置き場（無ければ空）：考えるスレッドが作り直されても、置き場が増えないように使い回す。
    // 同じ番号を、別の重みを計算するスレッドが使い始めていても、残した物と分かる。own：呼んだスレッドの棚（錠を持っている）。
    std::unique_ptr<Ctx> left(int own) {
        for (int i = 0; i < int(shelves.size()); ++i) {
            if (i == own) continue;
            Shelf& s = shelves[size_t(i)];
            const std::unique_lock<std::mutex> g(s.lock, std::try_to_lock);
            if (g && s.ctx && s.user != crew::ThreadNumber::at(i)) return std::move(s.ctx);
        }
        return nullptr;
    }
    Memory memoryNow() const { return lent.load(std::memory_order_acquire) ? together : alone; }
    std::unique_ptr<Ctx> fresh(const Memory& memory) const {
        auto c = std::make_unique<Ctx>();
        c->sets = memory.sets, c->sideSets = memory.sideSets, c->knownMost = memory.known, c->placedMost = memory.placed;
        if (!blocked.convs) Tile::size(c->s, cp);
        else if constexpr (BLOCKED<V>) Blocked<V>::size(c->room);
        const size_t D = size_t(d), board = size_t(CELLS) * size_t(cp), n = size_t(std::max(memory.sets * WAYS, 2));
        c->x.make(board), c->y.make(board), c->side.make(board), c->flat.make(board);
        c->h.make(T * D), c->n.make(T * D);
        const size_t most = size_t(std::max({3 * d, ffn, 2 * cp, 128})) * PLACEMENTS;
        c->a.make(most), c->b.make(most), c->c.make(most), c->q.make(most), c->sum.make(most);
        c->key.make(n * KEY), c->used.make(n), c->unit.make(n);
        c->cols.make(n * W * D, false);
        if (bytePolicy) c->unit8.make(n);
        if (!planes) bytePolicy ? c->face8.make(n * board, false) : c->face.make(n * board, false);
        if (planes) {
            c->toneKey.make(n * KEY), c->toneUsed.make(n), c->toneUnit.make(n);
            if (lent.load(std::memory_order_acquire)) c->faces.resize(n);
            else c->tone.make(n * board, false);
            if (bytePolicy) c->toneUnit8.make(n), c->tone8.make(n * board, false);
            if (sets && planes % 2 == 0) c->toneCols.make(n * 4), c->toneSum.make(n * W * D, false);
            c->toneOf.make(n * KEY), c->toneAt.make(n), c->toneMap.make(n * 8);
            if (boned) c->toneBone.make(n * size_t(bone::BONE_SIDE)), c->moves.resize(sets ? TONE_MOVES : 0);
        }
        if (boned) c->bones.resize(n);
        if (sets) {
            const size_t m = size_t(memory.placed) * size_t(PLACEMENTS) * D;
            c->cellTag.make(size_t(memory.placed)), c->moveTag.make(size_t(memory.placed));
            c->byCell.resize(size_t(memory.placed)), c->byMove.resize(size_t(memory.placed)), c->cellSum.make(m, false), c->moveSum.make(m, false);
        }
        if (sideSets) {
            const size_t m = size_t(memory.sideSets * sideWays);
            c->compact = lentColumns.load(std::memory_order_acquire) != nullptr;
            c->held.resize(m);
            c->projected.resize(std::bit_floor(std::min<size_t>(64, m)));
            c->projection.make(c->projected.size() * W * D, false);
            c->sideKey.make(m * sizeof(SideKey)), c->sideUsed.make(m), c->sideLane.make(m);
            c->sideData.make((c->compact ? 2 : m) * sideSize, false);
            c->sideTag.make(m);
        } else if (kv8) c->sideData.make(2 * sideSize, false);
        return c;
    }
    static void add(Counts& to, const Counts& x) {
        to.evals += x.evals, to.boards += x.boards, to.hits += x.hits, to.sides += x.sides, to.sideHits += x.sideHits, to.trunks += x.trunks, to.asks += x.asks, to.solves += x.solves;
    }

    // ---- 盤 ----
    // 盤の幹の答えの置き場の番号。keep：同じ局面のもう片方の盤が使っている番号（-1 なら無し）
    int board(Ctx& c, const uint8_t (&b)[14 * W], int keep) const {
        uint64_t key[KEY]{};
        for (int i = 0; i < CELLS; ++i) key[i / 21] |= uint64_t(std::min<int>(b[i], 6)) << (i % 21 * 3);
        key[0] |= 1ull << 63; // 使っている印
        ++c.counts.boards;
        int at = keep == 0 ? 1 : 0;
        if (sets) {
            uint64_t h = 0;
            for (const uint64_t k : key) h = (h ^ k) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
            const int first = int(h & uint64_t(c.sets - 1)) * WAYS;
            at = -1;
            for (int i = first; i < first + WAYS; ++i) {
                if (std::memcmp(&c.key[size_t(i) * KEY], key, sizeof key) == 0) {
                    if (planes && toneStays(c, i)) c.toneUsed[size_t(c.toneAt[size_t(i)])] = ++c.now; // （手の口が、また読む事がある）
                    return ++c.counts.hits, c.used[size_t(i)] = ++c.now, i;
                }
                if (i != keep && (at < 0 || c.used[size_t(i)] < c.used[size_t(at)])) at = i;
            }
            std::memcpy(&c.key[size_t(at) * KEY], key, sizeof key);
            c.used[size_t(at)] = ++c.now;
        }
        if (boned) {
            typename Ctx::Bones& o = c.bones[size_t(at)];
            if (!planes) bone::makeSide(b, o.side); // （4色で同じ重みの幹の時は repaint が入れる）
            o.next = 0, std::fill(std::begin(o.asked), std::end(o.asked), 0);
        }
        if (planes) return repaint(c, b, at), at;
        crew::SharedStore* const store = lent.load(std::memory_order_acquire);
        const size_t part[3] = {sizeof(float), size_t(W) * size_t(d) * sizeof(float),
                                bytePolicy ? 0 : size_t(CELLS) * size_t(cp) * sizeof(int16_t)};
        const size_t part8 = size_t(CELLS) * size_t(cp) * sizeof(Face8);
        if (store && store->get(key, [&](const unsigned char* p) {
                std::memcpy(&c.unit[size_t(at)], p, part[0]), std::memcpy(&c.cols[size_t(at) * size_t(W) * size_t(d)], p + part[0], part[1]);
                if (!bytePolicy) std::memcpy(&c.face[size_t(at) * size_t(CELLS) * size_t(cp)], p + part[0] + part[1], part[2]);
                else std::memcpy(&c.unit8[size_t(at)], p + part[0] + part[1] + part[2], part[0]), std::memcpy(&c.face8[size_t(at) * size_t(CELLS) * size_t(cp)], p + 2 * part[0] + part[1] + part[2], part8);
            }))
            return at;
        const float* x = trunk(c, b);
        int16_t* const face = faceOf(c, at);
        const float unit = c.unit[size_t(at)] = quant<V>(x, 0, 1, CELLS * cp, c.flat.data(), 0);
        byColumn(c.flat.data(), face), columnsOf(c, at);
        if (bytePolicy) c.unit8[size_t(at)] = quantFace(c, x, reinterpret_cast<Face8*>(c.flat.data())), byColumn(reinterpret_cast<const Face8*>(c.flat.data()), &c.face8[size_t(at) * size_t(CELLS) * size_t(cp)]);
        if (store)
            store->put(key, [&](unsigned char* p) {
                std::memcpy(p, &unit, part[0]), std::memcpy(p + part[0], &c.cols[size_t(at) * size_t(W) * size_t(d)], part[1]);
                if (!bytePolicy) std::memcpy(p + part[0] + part[1], face, part[2]);
                if (bytePolicy) std::memcpy(p + part[0] + part[1] + part[2], &c.unit8[size_t(at)], part[0]), std::memcpy(p + 2 * part[0] + part[1] + part[2], &c.face8[size_t(at) * size_t(CELLS) * size_t(cp)], part8);
            });
        return at;
    }
    // 置き場 at の、16ビットの面（列ごとの並び）を書く所。手の口が読まない時は、列の値を作る間だけ要る
    int16_t* faceOf(Ctx& c, int at) const { return bytePolicy || planes ? c.side.data() : &c.face[size_t(at) * size_t(CELLS) * size_t(cp)]; }
    // 盤1枚の幹の答え x（段ごとの並び）を ±127 にして into に書き、刻みを返す。into は c.flat の上でもよい
    float quantFace(Ctx& c, const float* x, Face8* into) const {
        if constexpr (!V::BYTES) return quant<V>(x, 0, 1, CELLS * cp, into, 0, QBYTE);
        else {
            const float unit = quant<V>(x, 0, 1, CELLS * cp, c.flat.data(), 0, QBYTE);
            V::narrow(c.flat.data(), into, CELLS * cp);
            return unit;
        }
    }
    template <class T> void byColumn(const T* from, T* into) const { // 段ごとの並び → 列ごとの並び
        for (int i = 0; i < H; ++i)
            for (int k = 0; k < W; ++k, from += cp) std::memcpy(into + size_t(k * H + i) * size_t(cp), from, size_t(cp) * sizeof(T));
    }
    // 4色で同じ重みの幹の、1マスの面を、いまの色の番号の順へ：色 a の面は、盤だけの番号 to[a] の塊にある
    template <class T> LV50_INLINE void recolour(const T* from, T* into, const uint8_t* to) const {
        const int k = planes;
        if (k == 12 && cp == 64) { // 普段の幅：16個ずつ写し、はみ出した4個は次の塊で上書きする（読む側も 36＋16 までで、マスの外へ出ない）
            for (int a = 0; a < 4; ++a) std::memcpy(into + a * 12, from + (to[a + 1] - 1) * 12, 16 * sizeof(T));
            std::memcpy(into + 48, from + 48, 16 * sizeof(T));
            return;
        }
        for (int a = 0; a < 4; ++a) std::memcpy(into + a * k, from + (to[a + 1] - 1) * k, size_t(k) * sizeof(T));
        std::memcpy(into + 4 * k, from + 4 * k, size_t(cp - 4 * k) * sizeof(T));
    }
    // 上の並べ替えと byColumn を、盤1枚に1回で
    template <class T> void turn(const T* from, T* into, const uint8_t (&to)[7]) const {
        for (int i = 0; i < H; ++i)
            for (int x = 0; x < W; ++x, from += cp) recolour(from, into + size_t(x * H + i) * size_t(cp), to);
    }
    // 置き場 at の面から、列のトークンに足す値を作る。
    void columnsOf(Ctx& c, int at) const {
        apply<V>(col, W, faceOf(c, at), ptrdiff_t(H) * cp, c.unit[size_t(at)], &c.cols[size_t(at) * size_t(W) * size_t(d)], d, c.sum.data());
    }
    // 上の、面 tone が盤だけの番号の並びのままの物。同じ盤を前と違う色の番号で聞かれた時は、番号の替わった色の分だけを、前の内積から直す（整数なので、答えは同じ）
    void columnsBy(Ctx& c, int at, int slot_, const int16_t* tone, const uint8_t (&to)[7]) const {
        const int k = planes;
        uint8_t* const was = &c.toneCols[size_t(slot_) * 4];
        int32_t* const sum = &c.toneSum[size_t(slot_) * size_t(W) * size_t(d)];
        int changed = 0;
        for (int a = 0; a < 4; ++a) changed += was[a] != to[a + 1];
        if (!was[0] || changed == 4) {
            turn(tone, faceOf(c, at), to);
            gemmI<V>(W, faceOf(c, at), ptrdiff_t(H) * cp, col.pairs, col.w.data(), d, sum, d);
        } else if (changed) {
            int16_t* const more = c.flat.data(); // [列][段][面]：替わった後の塊 − 前の塊
            int32_t* const y = c.sum.data();
            for (int a = 0; a < 4; ++a) {
                if (was[a] == to[a + 1]) continue;
                for (int i = 0; i < H; ++i)
                    for (int x = 0; x < W; ++x) {
                        const int16_t *const from = tone + size_t(i * W + x) * size_t(cp), *const p = from + (to[a + 1] - 1) * k, *const q = from + (was[a] - 1) * k;
                        int16_t* const o = more + size_t(x * H + i) * size_t(k);
                        for (int j = 0; j < k; ++j) o[j] = int16_t(p[j] - q[j]);
                    }
                gemmI<V>(W, more, ptrdiff_t(H) * k, H * k / 2, colOf[a].data(), d, y, d);
                for (int j = 0; j < W * d; j += V::N) V::storeI(sum + j, V::add32(V::loadI(sum + j), V::loadI(y + j)));
            }
        }
        for (int a = 0; a < 4; ++a) was[a] = to[a + 1];
        finish<V, false>(col, W, c.unit[size_t(at)], &c.cols[size_t(at) * size_t(W) * size_t(d)], d, sum);
    }
    // 4色で同じ重みの幹：盤だけで決まる色の番号（下の段から見て、初めて出た順）で幹を計算して覚え、色の面の塊をいまの番号の順へ並べ替えて置き場 at に入れる。
    // いまの番号は手の組に出る順なので、同じ盤でも手が替わると別の番号になる。いつもこの番号で計算するので、覚えの有無で答えは変わらない。
    void repaint(Ctx& c, const uint8_t (&b)[14 * W], int at) const {
        uint8_t to[7]{0, 0, 0, 0, 0, 5, 6};
        int seen = 0;
        for (int i = CELLS; i-- > 0;)
            if (const int v = b[i]; v >= 1 && v <= 4 && !to[v]) to[v] = uint8_t(++seen);
        for (int v = 1; v <= 4; ++v)
            if (!to[v]) to[v] = uint8_t(++seen); // 盤に無い色どうしは、どの順でも面が同じ値になる
        uint64_t key[KEY]{};
        for (int i = 0; i < CELLS; ++i) key[i / 21] |= uint64_t(to[std::min<int>(b[i], 6)]) << (i % 21 * 3);
        key[0] |= 1ull << 63;
        const int slot_ = toneSlot(c, key, at);
        std::memcpy(&c.toneOf[size_t(at) * KEY], key, sizeof key), std::memcpy(&c.toneMap[size_t(at) * 8], to, sizeof to), c.toneAt[size_t(at)] = slot_;
        const int16_t* const tone = c.toneAtSlot(size_t(slot_), size_t(CELLS) * size_t(cp));
        c.unit[size_t(at)] = c.toneUnit[size_t(slot_)];
        if (bytePolicy) c.unit8[size_t(at)] = c.toneUnit8[size_t(slot_)];
        if (boned) std::memcpy(c.bones[size_t(at)].side, &c.toneBone[size_t(slot_) * size_t(bone::BONE_SIDE)], size_t(bone::BONE_SIDE));
        if (c.toneCols.n) columnsBy(c, at, slot_, tone, to);
        else turn(tone, faceOf(c, at), to), columnsOf(c, at);
    }
    // 置き場 at の盤の、盤だけの番号での幹の答えが、覚えた所にまだあるか
    bool toneStays(const Ctx& c, int at) const { return !std::memcmp(&c.toneKey[size_t(c.toneAt[size_t(at)]) * KEY], &c.toneOf[size_t(at) * KEY], KEY * sizeof(uint64_t)); }
    // 盤だけの番号の盤 key の、幹の答えの場所。無ければ計算して覚える。own：何も覚えない時に使う場所
    int toneSlot(Ctx& c, const uint64_t (&key)[KEY], int own) const {
        const size_t size = size_t(CELLS) * size_t(cp);
        int slot_ = own;
        bool hit = false;
        if (sets) {
            uint64_t h = 0;
            for (const uint64_t k : key) h = (h ^ k) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
            const int first = int(h & uint64_t(c.sets - 1)) * WAYS;
            slot_ = first;
            for (int i = first; i < first + WAYS && !hit; ++i) {
                hit = std::memcmp(&c.toneKey[size_t(i) * KEY], key, sizeof key) == 0;
                if (hit || c.toneUsed[size_t(i)] < c.toneUsed[size_t(slot_)]) slot_ = i;
            }
            c.toneUsed[size_t(slot_)] = ++c.now;
        }
        if (hit) return slot_;
        std::memcpy(&c.toneKey[size_t(slot_) * KEY], key, sizeof key);
        auto* owner = c.faces.empty() ? nullptr : &c.faces[size_t(slot_)];
        Face8* const tone8 = bytePolicy ? &c.tone8[size_t(slot_) * size] : nullptr;
        float *const unit = &c.toneUnit[size_t(slot_)], *const unit8 = bytePolicy ? &c.toneUnit8[size_t(slot_)] : nullptr;
        int8_t* const mine = boned ? &c.toneBone[size_t(slot_) * size_t(bone::BONE_SIDE)] : nullptr;
        if (c.toneCols.n) c.toneCols[size_t(slot_) * 4] = 0;
        auto* const store = owner ? lent.load(std::memory_order_acquire) : nullptr;
        const size_t one = sizeof(float), face8 = size * sizeof(Face8), last = one + (tone8 ? one + face8 : 0);
        if (store && store->get(key, [&](const unsigned char* p) {
                std::memcpy(unit, p, one);
                if (tone8) std::memcpy(unit8, p + one, one), std::memcpy(tone8, p + 2 * one, face8);
                if (mine) std::memcpy(mine, p + last, size_t(bone::BONE_SIDE));
            }, owner))
            return slot_;
        if (owner) owner->reset(new int16_t[size]);
        int16_t* const tone = c.toneAtSlot(size_t(slot_), size);
        uint8_t plain[14 * W]{};
        for (int i = 0; i < CELLS; ++i) plain[i] = uint8_t(key[i / 21] >> (i % 21 * 3) & 7);
        const float* x = trunk(c, plain);
        *unit = quant<V>(x, 0, 1, CELLS * cp, tone, 0);
        if (tone8) *unit8 = quantFace(c, x, tone8);
        if (mine) {
            int8_t made[bone::BONE_SIDE];
            bone::makeSide(plain, made), std::memcpy(mine, made, sizeof made);
        }
        if (store)
            store->put(key, [&](unsigned char* p) {
                std::memcpy(p, unit, one);
                if (tone8) std::memcpy(p + one, unit8, one), std::memcpy(p + 2 * one, tone8, face8);
                if (mine) std::memcpy(p + last, mine, size_t(bone::BONE_SIDE));
            }, owner);
        return slot_;
    }
    const float* trunk(Ctx& c, const uint8_t (&b)[14 * W]) const {
        ++c.counts.trunks;
        float *x = c.x.data(), *y = c.y.data();
        std::memcpy(x, base.data(), size_t(CELLS) * size_t(cp) * sizeof(float));
        for (int r = 0; r < H; ++r)
            for (int q = 0; q < W; ++q) {
                const int v = std::min<int>(b[r * W + q], 6);
                if (!v) continue;
                for (int rr = std::max(0, r - 1); rr <= std::min(H - 1, r + 1); ++rr) // (r, q) は、出力 (rr, qq) から見て (r−rr+1, q−qq+1) の重み
                    for (int qq = std::max(0, q - 1); qq <= std::min(W - 1, q + 1); ++qq)
                        addTo<V>(x + size_t(rr * W + qq) * size_t(cp), &spread[size_t(((r - rr + 1) * 3 + q - qq + 1) * 7 + v) * size_t(cp)], cp);
            }
        const F zero = V::set(0.0f);
        for (int i = 0; i < CELLS * cp; i += V::N) V::store(x + i, V::max(V::load(x + i), zero));
        if constexpr (BLOCKED<V>)
            if (blocked.convs) {
                float most = Blocked<V>::largest(x);
                for (int k = 0; k < blocks; ++k) {
                    most = Blocked<V>::run(blocked, 2 * k, x, most, nullptr, y, c.room);
                    most = Blocked<V>::run(blocked, 2 * k + 1, y, most, x, x, c.room);
                }
                return Blocked<V>::plain(x, y), y;
            }
        for (int k = 0; k < blocks; ++k) {
            Tile::run(conv[size_t(k) * 2], x, nullptr, y, c.s, cp);
            Tile::run(conv[size_t(k) * 2 + 1], y, x, x, c.s, cp);
        }
        return x;
    }

    // 置き方の骨格の欄。me：自分の盤の置き場
    const int8_t (&boneMoves(Ctx& c, const Feat& f, int me) const)[PLACEMENTS][bone::BONE_MOVE] {
        typename Ctx::Bones& o = c.bones[size_t(me)];
        const uint64_t ask = 1ull << 63 | uint64_t(f.band[0][0]) << 40 | uint64_t(f.band[0][1]) << 32 | f.legal;
        for (int k = 0; k < BONES; ++k)
            if (o.asked[k] == ask) return o.move[k];
        const int k = o.next;
        o.next = uint8_t((k + 1) % BONES), o.asked[k] = ask;
        if (!planes || !sets) return bone::makeMoves(f, o.move[k]), o.move[k]; // （覚えを切った時は、ここも覚えない：覚えの有無の照らし合わせが、この覚えの誤りも見つけられるように）
        const uint8_t* const to = &c.toneMap[size_t(me) * 8];
        uint64_t key[KEY + 1], h = 0;
        std::memcpy(key, &c.toneOf[size_t(me) * KEY], KEY * sizeof(uint64_t));
        key[KEY] = 1ull << 63 | uint64_t(to[std::min<int>(f.band[0][0], 6)]) << 40 | uint64_t(to[std::min<int>(f.band[0][1], 6)]) << 32 | f.legal;
        for (const uint64_t x : key) h = (h ^ x) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
        typename Ctx::Moves& kept = c.moves[size_t(h) & (TONE_MOVES - 1)];
        ++c.counts.asks;
        if (std::memcmp(kept.key, key, sizeof key)) ++c.counts.solves, bone::makeMoves(f, kept.move), std::memcpy(kept.key, key, sizeof key);
        std::memcpy(o.move[k], kept.move, sizeof kept.move);
        return o.move[k];
    }

    // ---- 列の答えの覚え ----
    // slot：この席の盤の置き場（鍵はそこから写す）。keep：もう片方の席が使っている番号（追い出さない）
    Use sideFind(Ctx& c, const Feat& f, int s, int slot, int keep) const {
        SideKey k;
        std::memset(&k, 0, sizeof k);
        std::memcpy(k.board, &c.key[size_t(slot) * KEY], sizeof k.board);
        std::memcpy(k.col, f.col[s], sizeof k.col);
        k.seat = uint8_t(s);
        uint64_t word[sizeof(SideKey) / 8], h = 0;
        static_assert(sizeof(SideKey) % 8 == 0);
        std::memcpy(word, &k, sizeof k);
        for (const uint64_t w : word) h = (h ^ w) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
        const int first = int(h & uint64_t(c.sideSets - 1)) * sideWays;
        Use u;
        ++c.counts.sides;
        for (int i = first; i < first + sideWays; ++i) {
            if (c.sideTag[size_t(i)] == uint32_t(h >> 32) &&
                !std::memcmp(&c.sideKey[size_t(i) * sizeof k], &k, sizeof k)) {
                u.at = i, u.hit = true, ++c.counts.sideHits;
                break;
            }
            if (i != keep && (u.at < 0 || c.sideUsed[size_t(i)] < c.sideUsed[size_t(u.at)])) u.at = i;
        }
        if (!u.hit) c.sideTag[size_t(u.at)] = uint32_t(h >> 32);
        if (!u.hit) std::memcpy(&c.sideKey[size_t(u.at) * sizeof k], &k, sizeof k), c.sideLane[size_t(u.at)] = 0;
        c.sideUsed[size_t(u.at)] = ++c.sideNow;
        const size_t at = size_t(u.at), used = sideUse(s);
        auto& owner = c.held[at];
        if (!u.hit) {
            owner.reset();
            if (auto* store = lentColumns.load(std::memory_order_acquire)) {
                owner.reset(store->acquire(k, h, u.hit));
                u.fresh = owner && !u.hit;
                if (!owner && c.compact) c.sideKey[at * sizeof k + offsetof(SideKey, seat)] = 255;
            }
        }
        u.block = owner.get();
        u.data = owner ? owner->data : &c.sideData[(c.compact ? size_t(s) : at) * sideSize];
        u.lane = owner ? &owner->lane : &c.sideLane[at];
        if (u.hit)
            for (size_t i = 0; i < used; i += 16) prefetch(u.data + i);
        return u;
    }
    // 席 s の中身のうち使う分。手の口の列の分（最後の [列][2d]）は自分の席だけが使う（席は鍵に入っているので、混ざらない）
    size_t sideUse(int s) const { return sideSize - (s ? size_t(W) * 2 * size_t(d) : 0); }
    static void publish(const Use& u) {
        if (u.fresh) u.block->building.store(false, std::memory_order_release);
    }
    float* sideRows(const Use& u) const { return u.data + kvSize; }                           // 列の行 [列][d]
    float* sideLanes(const Use& u) const { return sideRows(u) + size_t(W) * size_t(d); }      // 手の口の列の分 [列][2d]
    // Store the first two layers as signed words and the rest as signed bytes.
    // Each column has separate key and value scales after the packed rows.
    size_t packedSize(int layers) const {
        return (size_t(layers) + size_t(std::min(layers, 2))) * W * 2 * size_t(d);
    }
    int8_t* bytesOf(const Use& u, int depth) const {
        return reinterpret_cast<int8_t*>(u.data) + packedSize(depth);
    }
    float* stepsOf(const Use& u, int depth) const {
        return u.data + packedSize(side) / sizeof(float) + ptrdiff_t(depth) * W * 2;
    }
    void keepBytes(const Use& u, int depth, const float* from, ptrdiff_t row, int16_t* q) const {
        int8_t* to = bytesOf(u, depth);
        float* step = stepsOf(u, depth);
        for (int j = 0; j < W; ++j, from += row)
            for (int part = 0; part < 2; ++part) {
                if (depth < 2) {
                    *step++ = quant<V>(from + part * d, 0, 1, d, q, 0, 32767);
                    std::memcpy(to, q, size_t(d) * sizeof(int16_t));
                    to += 2 * d;
                } else {
                    *step++ = quant<V>(from + part * d, 0, 1, d, q, 0, QBYTE);
                    for (int i = 0; i < d; i += 2 * V::N) V::storeB(to + i, V::loadI(q + i));
                    to += d;
                }
            }
    }
    template <int Width> static LV50_INLINE F readKV(const int8_t* p, int i) {
        if constexpr (Width == 1) return V::loadB(p + i);
        p += 2 * i;
#if LV50_X64
        if constexpr (V::N == 4) {
            const auto x = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(p));
            return V::toFloat(_mm_cvtepi16_epi32(x));
        } else if constexpr (V::N == 8) {
            const auto x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            return V::toFloat(_mm256_cvtepi16_epi32(x));
        } else {
            const auto x = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
            return V::toFloat(_mm512_cvtepi16_epi32(x));
        }
#else
        int16x4_t x;
        std::memcpy(&x, p, sizeof x);
        return V::toFloat(vmovl_s16(x));
#endif
    }

    // ---- 1局面 ----
    static constexpr float RAW = 1.0f / RAW_ONE;
    void one(Ctx& c, const Feat& f, Eval& out, Sight* sight) const {
        ++c.counts.evals;
        const int me = board(c, f.board[0], -1), rival = board(c, f.board[1], me);
        const size_t D = size_t(d);
        float *h = c.h.data(), *a = c.a.data();
        int16_t* q = c.q.data();
        Use use[2];
        if (sideSets) use[0] = sideFind(c, f, 0, me, -1), use[1] = sideFind(c, f, 1, rival, use[0].at);
        else if (kv8) use[0].data = c.sideData.data(), use[1].data = use[0].data + sideSize;
        const bool have[2] = {use[0].hit, use[1].hit};
        Kept kept;
        if (sets && f.legal) { // their places are far away: they come while the layers are computed
            kept.cell = placed(c, c.byCell, f, me, false, kept.cells), kept.move = placed(c, c.byMove, f, me, true, kept.moves);
            const size_t n = size_t(std::popcount(f.legal)) * D;
            const int32_t *const x = &c.cellSum[kept.cell * size_t(PLACEMENTS) * D], *const y = &c.moveSum[kept.move * size_t(PLACEMENTS) * D];
            for (size_t i = 0; i < n; i += 16) prefetch(x + i), prefetch(y + i);
        }
        const bool last = sideSets && side == int(layer.size()); // 全部の段が席ごと：最後の行と手の口の列の分まで覚える
        {
            constexpr int CN = COLN + COLN % 2;
            const auto project = [&](int seat) {
                for (int i = 0; i < W; ++i) {
                    for (int j = 0; j < COLN; ++j) q[i * CN + j] = f.col[seat][i][j];
                    if constexpr (COLN % 2) q[i * CN + COLN] = 0;
                }
                apply<V>(fw0, W, q, CN, RAW, a + seat * W * D, d, c.sum.data());
                gelu<V>(a + seat * W * D, W * d);
            };
            for (int s = 0; s < 2; ++s)
                for (int j = 0; j < SIDEN; ++j) q[s * SIDEN + j] = f.side[s][j];
            for (int j = 0; j < GLOBN; ++j) q[2 * SIDEN + j] = f.glob[j];
            q[DENSE] = 0;
            float* s = a + 2 * W * D;
            apply<V>(st0, 1, q, 0, RAW, s, 0, c.sum.data());
            if (boned) {
                static_assert(bone::BONE_SIDE * 2 % 2 == 0 && bone::BONE_MOVE % 2 == 0);
                for (int j = 0; j < 2 * bone::BONE_SIDE; ++j) q[j] = c.bones[size_t(j < bone::BONE_SIDE ? me : rival)].side[j % bone::BONE_SIDE];
                apply<V, true>(bs, 1, q, 0, RAW, s, 0, c.sum.data());
            }
            for (int i = 0; i < SLOTS; ++i) addTo<V>(s, &slot[size_t(i * 7 + std::min<int>(i < BAND * 2 ? f.band[i / 2][i % 2] : f.opPairs[i / 2 - BAND][i % 2], 6)) * D], d);
            gelu<V>(s, d);
            for (int s = 0; s < 2; ++s) // 覚えていた席の列の行は、どの段も読まない（最後に覚えから写す）
                if (!have[s]) {
                    std::memcpy(h + s * W * D, tok.data() + s * W * D, W * D * sizeof(float));
                    addTo<V>(h + s * W * D, &c.cols[size_t(s ? rival : me) * W * D], W * d);
                }
            std::memcpy(h + 2 * W * D, tok.data() + 2 * W * D, D * sizeof(float));
            // Only the integer product and its scale precede the seat-specific addition.
            if (!sideSets) {
                project(0), project(1);
                for (int from = 0, m = side ? W : 2 * W; from < 2 * W; from += m) {
                    const float unit = quant<V>(a + from * D, d, m, d, q, d);
                    apply<V, true>(fw2, m, q, d, unit, h + from * D, d, c.sum.data());
                }
            } else for (int seat = 0; seat < 2; ++seat) {
                if (have[seat]) continue;
                const size_t at = size_t(mixOf(f.col[seat])) & (c.projected.size() - 1);
                auto& item = c.projected[at];
                int32_t* sum = &c.projection[at * W * D];
                if (!item.valid || std::memcmp(item.col, f.col[seat], sizeof item.col)) {
                    project(seat);
                    item.unit = quant<V>(a + seat * W * D, d, W, d, q, d);
                    gemmI<V>(W, q, d, fw2.pairs, fw2.w.data(), d, sum, d);
                    std::memcpy(item.col, f.col[seat], sizeof item.col);
                    item.valid = true;
                }
                finish<V, true>(fw2, W, item.unit, h + seat * W * D, d, sum);
            }
            apply<V, true>(st2, 1, q, 0, quant<V>(s, 0, 1, d, q, 0), h + 2 * W * D, 0, c.sum.data());
        }
        for (int i = 0; i < int(layer.size()); ++i) {
            attend(c, layer[size_t(i)], i < side, use, i);
#ifdef LV50_SIDE_PROBE
            if (i == side - 1) probeCols.assign(h, h + 2 * W * D);
#endif
            if (sideSets && i == side - 1 && !last) // 先の段は全部の行を読むので、ここで列の行を入れ替える
                for (int s = 0; s < 2; ++s) {
                    float* const rows = h + size_t(s) * W * D;
                    if (have[s]) std::memcpy(rows, sideRows(use[s]), W * D * sizeof(float));
                    else std::memcpy(sideRows(use[s]), rows, W * D * sizeof(float));
                }
        }
        float* const norm = c.n.data();
        if (!last) layerNorm<V>(h, norm, T, d, d, ln.w.data(), ln.b.data());
        else {
            for (int s = 0; s < 2; ++s) {
                float* const rows = norm + size_t(s) * W * D;
                if (have[s]) std::memcpy(rows, sideRows(use[s]), W * D * sizeof(float));
                else {
                    layerNorm<V>(h + size_t(s) * W * D, rows, W, d, d, ln.w.data(), ln.b.data());
                    std::memcpy(sideRows(use[s]), rows, W * D * sizeof(float));
                }
            }
            layerNorm<V>(h + 2 * W * D, norm + 2 * W * D, T - 2 * W, d, d, ln.w.data(), ln.b.data());
        }
        value(c, out);
        if (sight) fire(c, *sight);
        moves(c, f, me, out, last ? &use[0] : nullptr, kept);
        publish(use[0]), publish(use[1]);
    }
    // apart：席ごとの段。自分の列・相手の列は同じ席の列だけを見る。状況の印は全部を見る
    // 状況の行の問いだけの注意の頭（b の状況の行に書く）。鍵と値は、列は2席の覚えから、状況は今の行から読む。
    // 足す順と丸めは attend の13行の道と同じ（問いが状況の行の列には「見ない組」が無い。kv8 の時はこの道だけを使う）。hd は 16 の倍数の時だけ。
    template <int Width> void stateHeads(Ctx& c, const Use (&sides)[2], int depth) const {
        static_assert(W == 6 && T == 13);
        constexpr int TN = up(T, V::N);
        const ptrdiff_t row = 3 * ptrdiff_t(d);
        const float* const mine = c.a.data() + size_t(2 * W) * size_t(row);
        float* const b = c.b.data() + size_t(2 * W) * size_t(d);
        const F root = V::set(1.0f / std::sqrt(float(hd)));
        const float* kv[2]{};
        const int8_t* bytes[2]{};
        const float* steps[2]{};
        for (int s = 0; s < 2; ++s) {
            if constexpr (Width == 0) kv[s] = sides[s].data + size_t(depth) * W * 2 * size_t(d);
            else {
                bytes[s] = bytesOf(sides[s], depth);
                steps[s] = stepsOf(sides[s], depth);
            }
        }
        for (int k = 0; k < heads; ++k) {
            alignas(64) float score[TN];
            const float* const query = mine + k * hd;
            if constexpr (Width == 0)
                dots13<V>(query, kv[0] + k * hd, kv[1] + k * hd, 2 * ptrdiff_t(d), query + d, hd, score);
            else {
                for (int j = 0; j < 2 * W; ++j) {
                    const int8_t* key = bytes[j / W] + ptrdiff_t(j % W) * 2 * d * Width;
                    const float dotKey = sum16<V>(hd, [&](int i, F x) {
                        return V::fma(V::load(query + i), readKV<Width>(key, k * hd + i), x);
                    });
                    score[j] = dotKey * steps[j / W][j % W * 2];
                }
                score[2 * W] = dot<V>(query, query + d, hd);
            }
            float top = score[0];
            for (int j = 1; j < T; ++j) top = std::max(top, score[j]);
            for (int j = T; j < TN; ++j) score[j] = top;
            for (int j = 0; j < TN; j += V::N) V::store(score + j, expV<V>(V::mul(V::sub(V::load(score + j), V::set(top)), root)));
            float sum = 0.0f;
            for (int j = 0; j < T; ++j) sum += score[j];
            const float u = 1.0f / sum;
            for (int j = 0; j < T; ++j) score[j] *= u;
            if constexpr (Width == 0) {
                for (int s = 0; s < 2; ++s) gemmF<V>(1, score + s * W, 1, 1, W, kv[s] + d + k * hd, 2 * d, hd, b + k * hd, d);
                gemmF<V>(1, score + 2 * W, 1, 1, 1, mine + 2 * d + k * hd, row, hd, b + k * hd, d);
                continue;
            }
            F share[2 * W];
            for (int j = 0; j < 2 * W; ++j) share[j] = V::set(score[j] * steps[j / W][j % W * 2 + 1]);
            const F own = V::set(score[2 * W]);
            for (int i = 0; i < hd; i += V::N) {
                F x = V::mul(own, V::load(query + 2 * d + i));
                for (int s = 0; s < 2; ++s)
                    for (int j = 0; j < W; ++j) {
                        const int8_t* val = bytes[s] + (ptrdiff_t(j) * 2 + 1) * d * Width;
                        x = V::fma(share[s * W + j], readKV<Width>(val, k * hd + i), x);
                    }
                V::store(b + k * hd + i, x);
            }
        }
    }
    // 席 s の列の問いだけの注意の頭（b のその6行に足す）。見るのは同じ席の6つの鍵だけなので、13×13 の表は作らない。
    // 足す順と丸めは attend の13行の道と同じ（あちらでも、見ない組の重みは 0）。hd は 16 の倍数の時だけ。
    void columnHeads(Ctx& c, int s) const {
        constexpr int Q = up(W, V::N); // 問いの数を、登録簿の幅にそろえた物
        const ptrdiff_t row = 3 * ptrdiff_t(d), at = ptrdiff_t(s) * W;
        float *turned = c.c.data(), *score = turned + size_t(Q) * size_t(hd);
        const F root = V::set(1.0f / std::sqrt(float(hd)));
        for (int k = 0; k < heads; ++k) {
            const float *query = c.a.data() + at * row + k * hd, *key = query + d, *val = key + d;
            for (int i = 0; i < hd; ++i)
                for (int j = 0; j < Q; ++j) turned[i * Q + j] = j < W ? query[row * j + i] : 0.0f;
            std::memset(score, 0, sizeof(float) * size_t(W) * size_t(Q));
            gemmF<V>(W, key, row, 1, hd, turned, 0, Q, score, Q);
            for (int i = 0; i < Q; i += V::N) {
                F top = V::load(score + i), sum = V::set(0.0f);
                for (int j = 1; j < W; ++j) top = V::max(top, V::load(score + j * Q + i));
                for (int j = 0; j < W; ++j) {
                    const F x = expV<V>(V::mul(V::sub(V::load(score + j * Q + i), top), root));
                    V::store(score + j * Q + i, x), sum = V::add(sum, x);
                }
                const F u = V::div(V::set(1.0f), sum);
                for (int j = 0; j < W; ++j) V::store(score + j * Q + i, V::mul(V::load(score + j * Q + i), u));
            }
            gemmF<V>(W, score, 1, Q, W, val, row, hd, c.b.data() + at * d + k * hd, d);
        }
    }
    // sides：覚えていた席の列の行は計算しない（鍵と値は覚えから読む）。depth：何段目か
    void attend(Ctx& c, const Layer& l, bool apart, const Use (&sides)[2], int depth) const {
        float *h = c.h.data(), *n = c.n.data(), *a = c.a.data(), *b = c.b.data();
        int16_t* q = c.q.data();
        const int limit = byte ? QBYTE : QMAX;
        const ptrdiff_t row = 3 * ptrdiff_t(d);
        // 行のまとまりごとに f(最初の行, 行の数)。席ごとの段は 自分の列・相手の列・状況 の3つ（量子化の刻みを分ける）
        const bool skip[2] = {apart && sides[0].hit, apart && sides[1].hit};
        const auto each = [apart, &skip](auto&& f) {
            if (!apart) return void(f(0, T));
            for (int s = 0; s < 2; ++s)
                if (!skip[s]) f(s * W, W);
            f(2 * W, T - 2 * W);
        };
        each([&](int from, int m) { layerNorm<V>(h + from * d, n + from * d, m, d, d, l.n1.w.data(), l.n1.b.data()); });
        each([&](int from, int m) {
            run<V>(l.qkv, m, q + from * d, d, quant<V>(n + from * d, d, m, d, q + from * d, d, limit), a + from * row, row, c.sum.data());
        });
        const bool direct = apart && hd == hp && sides[0].data && sides[1].data; // 見る組だけを計算する（列は同じ席の6行だけ、状況の行は鍵と値を覚えから直に読む）
        if (apart)
            for (int s = 0; s < 2; ++s) {
                if (!sides[s].data) continue;
                if (kv8) {
                    if (!sides[s].hit) keepBytes(sides[s], depth, a + s * W * row + d, row, q);
                    continue;
                }
                float* kv = sides[s].data + size_t(depth) * W * 2 * size_t(d);
                for (int r = s * W; r < (s + 1) * W; ++r, kv += 2 * d) {
                    if (!sides[s].hit) std::memcpy(kv, a + r * row + d, size_t(2 * d) * sizeof(float));
                    else if (!direct) {
                        std::memset(a + r * row, 0, size_t(d) * sizeof(float)); // 使わない問い
                        std::memcpy(a + r * row + d, kv, size_t(2 * d) * sizeof(float));
                    }
                }
            }
        // 点の表は [鍵][問い] の向きに作る（正規化を縦に数えられる）
        constexpr int TP = up(T, 16), P = V::N * V::NV;
        const F root = V::set(1.0f / std::sqrt(float(hd)));
        float *turned = c.c.data(), *score = turned + TP * hp, *seen = score + T * TP, *part = seen + T * hp;
        if (hd == hp) each([&](int from, int rows) {
            std::memset(b + from * d, 0, size_t(rows) * size_t(d) * sizeof(float));
        });
        if (direct) {
            for (int s = 0; s < 2; ++s)
                if (!skip[s]) columnHeads(c, s);
            if (!kv8) stateHeads<0>(c, sides, depth);
            else if (depth < 2) stateHeads<2>(c, sides, depth);
            else stateHeads<1>(c, sides, depth);
        }
        for (int k = direct ? heads : 0; k < heads; ++k) {
            const float *query = a + k * hd, *key = query + d, *val = key + d;
            for (int j = 0; j < TP; ++j) { // 問いの向きを替えて、掛け算の芯の並び（帯ごとに入力の順）にする
                const int from = j / P * P, width = std::min(P, TP - from);
                float* to = turned + from * hd + j - from;
                for (int i = 0; i < hd; ++i) to[i * width] = j < T ? query[row * j + i] : 0.0f;
            }
            std::memset(score, 0, sizeof(float) * T * TP);
            gemmF<V>(T, key, row, 1, hd, turned, 0, TP, score, TP);
            // 見ない組 [鍵 j][問い i]：列の問いは、同じ席でない鍵（状況の印を含む）を見ない
            const auto unseen = [&](float x) {
                for (int i = 0; i < 2 * W; ++i)
                    for (int j = 0; j < T; ++j)
                        if (j / W != i / W) score[j * TP + i] = x;
            };
            if (apart) unseen(-1e30f);  // 一番大きい点を探す時に入らない値
            for (int i = 0; i < TP; i += V::N) {
                F top = V::load(score + i);
                for (int j = 1; j < T; ++j) top = V::max(top, V::load(score + j * TP + i));
                for (int j = 0; j < T; ++j) V::store(score + j * TP + i, expV<V>(V::mul(V::sub(V::load(score + j * TP + i), top), root)));
            }
            if (apart) unseen(0.0f);  // 重みをちょうど 0 にする（足しても値が変わらない）
            for (int i = 0; i < TP; i += V::N) {
                F sum = V::set(0.0f);
                for (int j = 0; j < T; ++j) sum = V::add(sum, V::load(score + j * TP + i));
                const F u = V::div(V::set(1.0f), sum);
                for (int j = 0; j < T; ++j) V::store(score + j * TP + i, V::mul(V::load(score + j * TP + i), u));
            }
            if (hd == hp) {
                each([&](int from, int m) { gemmF<V>(m, score + from, 1, TP, T, val, row, hd, b + from * d + k * hd, d); });
                continue;
            }
            for (int j = 0; j < T; ++j) std::memcpy(seen + j * hp, val + row * j, size_t(hd) * sizeof(float)); // 半端な幅は、隣の頭を壊さないように写しの上で
            std::memset(part, 0, sizeof(float) * size_t(T * hp));
            gemmF<V>(T, score, 1, TP, T, seen, hp, hp, part, hp);
            for (int j = 0; j < T; ++j) std::memcpy(b + j * d + k * hd, part + j * hp, size_t(hd) * sizeof(float));
        }
        each([&](int from, int m) {
            run<V, true>(l.out, m, q + from * d, d, quant<V>(b + from * d, d, m, d, q + from * d, d, limit), h + from * d, d, c.sum.data());
        });
        each([&](int from, int m) { layerNorm<V>(h + from * d, n + from * d, m, d, d, l.n2.w.data(), l.n2.b.data()); });
        each([&](int from, int m) {
            run<V>(l.wide, m, q + from * d, d, quant<V>(n + from * d, d, m, d, q + from * d, d, limit), a + from * ffn, ffn, c.sum.data());
        });
        each([&](int from, int m) { gelu<V>(a + from * ffn, m * ffn); });
        each([&](int from, int m) {
            run<V, true>(l.back, m, q + from * ffn, ffn, quant<V>(a + from * ffn, ffn, m, ffn, q + from * ffn, ffn, limit), h + from * d, d, c.sum.data());
        });
    }
    void value(Ctx& c, Eval& out) const {
        const float* n = c.n.data();
        float *a = c.a.data(), *b = c.b.data();
        std::memcpy(a, n + 2 * W * d, size_t(d) * sizeof(float));
        const F k = V::set(1.0f / (2 * W));
        for (int i = 0; i < d; i += V::N) {
            F s = V::load(n + i);
            for (int j = 1; j < 2 * W; ++j) s = V::add(s, V::load(n + j * d + i));
            V::store(a + d + i, V::mul(s, k));
        }
        apply<V>(vh0, 1, c.q.data(), 0, quant<V>(a, 0, 1, 2 * d, c.q.data(), 0), b, 0, c.sum.data());
        gelu<V>(b, d);
        out.value = 1.0f / (1.0f + std::exp(-(dot<V>(b, vh2w.data(), d) + vh2b) * vscale));
    }
    // 火力の口：状況・自分の列の平均・相手の列の平均から
    void fire(Ctx& c, Sight& out) const {
        const float* n = c.n.data();
        float *a = c.a.data(), *b = c.b.data();
        std::memcpy(a, n + 2 * W * d, size_t(d) * sizeof(float));
        const F k = V::set(1.0f / W);
        for (int s = 0; s < 2; ++s)
            for (int i = 0; i < d; i += V::N) {
                F sum = V::load(n + s * W * d + i);
                for (int j = 1; j < W; ++j) sum = V::add(sum, V::load(n + (s * W + j) * d + i));
                V::store(a + (s + 1) * d + i, V::mul(sum, k));
            }
        apply<V>(eh0, 1, c.q.data(), 0, quant<V>(a, 0, 1, 3 * d, c.q.data(), 0), b, 0, c.sum.data());
        gelu<V>(b, d);
        for (int k = 0, i = 0; k < 1 + EYE_BIGS; ++k)
            for (int s = 0; s < 2; ++s)
                for (int t = 0; t < EYE_TIMES; ++t, ++i) {
                    const float x = dot<V>(b, eh2w.data() + i * d, d) + eh2b[size_t(i)];
                    if (k) out.reach[k - 1][s][t] = 1.0f / (1.0f + std::exp(-x));
                    else out.level[s][t] = x;
                }
    }
    struct Kept { // where the products of the move head stand, and whether they are known
        size_t cell = 0, move = 0;
        bool cells = false, moves = false;
    };
    // 手の口の内積の覚え list の番号。moves：置き方の欄も比べる。無ければ、いちばん前に使った所を空けて know を偽にする（呼んだ側が計算して入れる）
    size_t placed(Ctx& c, std::vector<typename Ctx::Placed>& list, const Feat& f, int me, bool moves, bool& know) const {
        uint64_t key[KEY + 1], h = 0;
        std::memcpy(key, &c.key[size_t(me) * KEY], KEY * sizeof(uint64_t));
        key[KEY] = 1ull << 63 | uint64_t(f.band[0][0]) << 40 | uint64_t(f.band[0][1]) << 32 | f.legal;
        for (const uint64_t x : key) h = (h ^ x) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
        if (moves) {
            constexpr size_t WORDS = sizeof f.move / 32;
            uint64_t w[4], g[4]{h, h ^ 1, h ^ 2, h ^ 3};
            for (size_t i = 0; i < WORDS; ++i) {
                std::memcpy(w, &f.move[0][0] + 32 * i, sizeof w);
                for (int k = 0; k < 4; ++k) g[k] = (g[k] ^ w[k]) * 0x9E3779B97F4A7C15ull, g[k] ^= g[k] >> 29;
            }
            for (const uint64_t x : g) h = (h ^ x) * 0xD6E8FEB86659FD93ull, h ^= h >> 32;
        }
        const size_t first = (size_t(h) & (list.size() / size_t(WAYS) - 1)) * size_t(WAYS);
        size_t at = first;
        for (size_t i = first; i < first + size_t(WAYS); ++i) {
            typename Ctx::Placed& x = list[i];
            if ((moves ? c.moveTag : c.cellTag)[i] == uint32_t(h >> 32) &&
                !std::memcmp(x.key, key, sizeof key) && !std::memcmp(x.cell, f.cell, sizeof x.cell) &&
                (!moves || !std::memcmp(x.move, f.move, sizeof x.move)))
                return know = true, x.used = ++c.placedNow, i;
            if (x.used < list[at].used) at = i;
        }
        (moves ? c.moveTag : c.cellTag)[at] = uint32_t(h >> 32);
        typename Ctx::Placed& x = list[at];
        std::memcpy(x.key, key, sizeof key), std::memcpy(x.cell, f.cell, sizeof x.cell), x.used = ++c.placedNow;
        if (moves) std::memcpy(x.move, f.move, sizeof x.move);
        return at;
    }
    // mine：自分の列の覚え（全部の段が席ごとの時だけ）
    void moves(Ctx& c, const Feat& f, int me, Eval& out, const Use* mine, const Kept& kept_) const {
        const size_t D = size_t(d);
        out.eye = eye;
        if (eye) std::fill(std::begin(out.build), std::end(out.build), 0.0f);
        int id[PLACEMENTS], count = 0;
        for (int m = 0; m < PLACEMENTS; ++m) {
            out.logit[m] = 0.0f; // 置けない手の値は読まれない
            if (f.legal >> m & 1) id[count++] = m;
        }
        if (!count) return;
        float *lane = c.c.data(), *whole = lane + 2 * W * D, *a = c.a.data(), *b = c.b.data();
        int16_t* q = c.q.data();
        const int limit = bytePolicy ? QBYTE : QMAX;
        int32_t* y = c.sum.data();
        // 列ごと・状況の分（置き方によらない）
        float unit = 0, whole_unit;
        const bool kept = mine && *mine->lane; // 自分の列の分を覚えている
        if (!side) unit = whole_unit = quant<V>(c.n.data(), d, T, d, q, d, limit);
        else {  // 自分の列と状況の刻みを分ける（相手の盤が手の口の列の分に届かないように）
            if (!kept) unit = quant<V>(c.n.data(), d, W, d, q, d, limit);
            whole_unit = quant<V>(c.n.data() + 2 * W * D, d, 1, d, q + 2 * W * D, d, limit);
        }
        const bool writable = mine && (!mine->block || mine->fresh);
        if (kept || writable) lane = sideLanes(*mine);
        if (!kept) {
            run<V>(own, W, q, d, unit, lane, 2 * ptrdiff_t(d), y);
            if (writable) *mine->lane = 1;
        }
#ifdef LV50_SIDE_PROBE
        probeLane.assign(lane, lane + 2 * W * D);
#endif
        run<V>(state, 1, q + 2 * W * D, 0, whole_unit, whole, 0, y);
        for (int s = 0; s < 2; ++s) addTo<V>(whole, &hand[size_t(s * 7 + std::min<int>(f.band[0][s], 6)) * D], d);
        // 置き方の欄・置き先の2マスの面からの、整数の内積
        int32_t *byMove = y, *byCell = y + size_t(PLACEMENTS) * D;
        float single = 0, *moveUnit = &single;
        const bool cells = kept_.cells, rows = kept_.moves; // 覚えている
        if (sets) {
            const size_t at = kept_.cell, to = kept_.move;
            byCell = &c.cellSum[at * size_t(PLACEMENTS) * D], byMove = &c.moveSum[to * size_t(PLACEMENTS) * D], moveUnit = &c.byMove[to].unit;
        }
        if (!rows) {
            constexpr int MN = MOVEN + MOVEN % 2;
            for (int i = 0; i < count; ++i) {
                q[i * MN + MN - 1] = 0;
                for (int j = 0; j < MOVEN; ++j) q[i * MN + j] = f.move[id[i]][j];
            }
            apply<V>(fm0, count, q, MN, RAW, a, d, y);
            if (boned) {
                const auto& bones = boneMoves(c, f, me);
                for (int i = 0; i < count; ++i)
                    for (int j = 0; j < bone::BONE_MOVE; ++j) q[i * bone::BONE_MOVE + j] = bones[id[i]][j];
                apply<V, true>(bm, count, q, bone::BONE_MOVE, RAW, a, d, y);
            }
            for (int i = 0; i < count; ++i) addTo<V>(a + i * D, &hot[size_t(id[i]) * D], d);
            gelu<V>(a, count * d);
            *moveUnit = quant<V>(a, d, count, d, q, d, limit);
            product<V>(fm, count, q, d, byMove);
        }
        if (!cells) {
            int from = me;
            if (planes && (from = c.toneAt[size_t(me)], !toneStays(c, me))) {
                uint64_t key[KEY];
                std::memcpy(key, &c.toneOf[size_t(me) * KEY], sizeof key), from = c.toneAt[size_t(me)] = toneSlot(c, key, me);
            }
            const size_t size = size_t(CELLS) * size_t(cp);
            const auto gather = [&](const auto* face, auto* into) {
                for (int i = 0; i < count; ++i)
                    for (int s = 0; s < 2; ++s, into += cp) {
                        const uint8_t* p = f.cell[id[i]] + 2 * s;
                        const int column = std::min<int>(p[1], W - 1), row = 13 - std::min<int>(p[0], 13);
                        if (planes) recolour(face + (row * W + column) * cp, into, &c.toneMap[size_t(me) * 8]);
                        else std::memcpy(into, face + (column * H + row) * cp, size_t(cp) * sizeof *into);
                    }
            };
            if (!bytePolicy) {
                gather(planes ? c.toneAtSlot(size_t(from), size) : &c.face[size_t(from) * size], q);
                product<V>(cell, count, q, 2 * ptrdiff_t(cp), byCell);
            } else {
                const auto* face = &(planes ? c.tone8 : c.face8)[size_t(from) * size];
                if constexpr (V::BYTES) {
                    auto* bytes = reinterpret_cast<uint8_t*>(q);
                    gather(face, bytes);
                    productBytes<V>(cell, count, bytes, byCell);
                } else {
                    gather(face, q);
                    product<V>(cell, count, q, 2 * ptrdiff_t(cp), byCell);
                }
            }
        }
        const float cellUnit = bytePolicy ? c.unit8[size_t(me)] : c.unit[size_t(me)];
        const F u0 = V::set(*moveUnit), u1 = V::set(cellUnit);
        for (int i = 0; i < count; ++i) { // 隠れ層 ＝ 軸の列 ＋ 子の列 ＋ 状況 ＋ 置き方の欄 ＋ 2マスの面（足す順と丸めは finish と同じ）
            const uint8_t* p = f.cell[id[i]];
            const float *axis = lane + size_t(std::min<int>(p[1], W - 1)) * 2 * D, *child = lane + size_t(std::min<int>(p[3], W - 1)) * 2 * D + D;
            const int32_t *m0 = byMove + size_t(i) * D, *m1 = byCell + size_t(i) * D;
            float* to = b + i * D;
            for (int j = 0; j < d; j += V::N) {
                F v = V::add(V::add(V::load(axis + j), V::load(child + j)), V::load(whole + j));
                v = MoveV<V>::fma(V::toFloat(V::loadI(m0 + j)), V::mul(V::load(fm.scale.data() + j), u0), V::add(V::load(fm.b.data() + j), v));
                v = MoveV<V>::fma(V::toFloat(V::loadI(m1 + j)), V::mul(V::load(cell.scale.data() + j), u1), V::add(V::load(cell.b.data() + j), v));
                V::store(to + j, v);
            }
        }
        gelu<V>(b, count * d);
        for (int i = 0; i < count; ++i) out.logit[id[i]] = dot<V>(b + i * D, ph2w.data(), d) + ph2b;
        if (eye)
            for (int i = 0; i < count; ++i) out.build[id[i]] = dot<V>(b + i * D, pbw.data(), d) + pbb;
    }
};

