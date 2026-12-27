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

// 16ビットの整数。入力は2個ずつ組にして掛け、32ビットの和を c に書く。
template <class V, int M, int NV> void mulI(const int16_t* a, ptrdiff_t as, const int16_t* w, int pairs, int32_t* c, ptrdiff_t cs) {
    using I = typename V::I;
    constexpr int N = V::N;
#define LV50_X(i)                                                                                                     \
    const int16_t* const a##i = a + as * (i < M ? i : 0);                                                              \
    I r##i##0 = V::zeroI(), r##i##1 = V::zeroI(), r##i##2 = V::zeroI(), r##i##3 = V::zeroI();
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
        V::storeI(c##i, r##i##0);                                                                                      \
        if constexpr (NV > 1) V::storeI(c##i + N, r##i##1);                                                            \
        if constexpr (NV > 2) V::storeI(c##i + 2 * N, r##i##2);                                                        \
        if constexpr (NV > 3) V::storeI(c##i + 3 * N, r##i##3);                                                        \
    }
    LV50_ROWS(LV50_X)
#undef LV50_X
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
// c（m 行、間隔 cs）= 層の出力。keep なら c に足す。q：整数の入力（間隔 qs）、unit：その刻み、y：置き場（m×n）
template <class V, bool keep = false> void apply(const Lin& l, int m, const int16_t* q, ptrdiff_t qs, float unit, float* c, ptrdiff_t cs, int32_t* y) {
    gemmI<V>(m, q, qs, l.pairs, l.w.data(), l.n, y, l.n);
    const auto u = V::set(unit);
    for (int r = 0; r < m; ++r, y += l.n, c += cs)
        for (int i = 0; i < l.n; i += V::N) {
            auto v = V::load(l.b.data() + i);
            if constexpr (keep) v = V::add(v, V::load(c + i));
            V::store(c + i, V::fma(V::toFloat(V::loadI(y + i)), V::mul(V::load(l.scale.data() + i), u), v));
        }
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
        if constexpr (V::BYTES) l.off[size_t(o)] = -128 * sum;
    }
    return l;
}
// 16ビットの層にも8ビットの層にも使う apply。8ビットの層では q（±127 の16ビット、行の間隔は入力の数）をその場でバイトに詰め直すので、q は壊れる。
template <class V, bool keep = false> void run(const Lin& l, int m, int16_t* q, ptrdiff_t qs, float unit, float* c, ptrdiff_t cs, int32_t* y) {
    if constexpr (V::BYTES)
        if (l.quads) {
            const int k = l.quads * 4;
            uint8_t* const bytes = reinterpret_cast<uint8_t*>(q);
            for (int r = 0; r < m; ++r) V::narrow(q + qs * r, bytes + ptrdiff_t(k) * r, k);
            gemmB<V>(m, bytes, k, l.quads, l.w8.data(), l.off.data(), l.n, y, l.n);
            const auto u = V::set(unit);
            for (int r = 0; r < m; ++r, y += l.n, c += cs)
                for (int i = 0; i < l.n; i += V::N) {
                    auto v = V::load(l.b.data() + i);
                    if constexpr (keep) v = V::add(v, V::load(c + i));
                    V::store(c + i, V::fma(V::toFloat(V::loadI(y + i)), V::mul(V::load(l.scale.data() + i), u), v));
                }
            return;
        }
    apply<V, keep>(l, m, q, qs, unit, c, cs, y);
}
// x（rows 行×n、n は32の倍数）を ±limit の整数にして、刻みを返す
template <class V> float quant(const float* x, ptrdiff_t xs, int rows, int n, int16_t* q, ptrdiff_t qs, int limit = QMAX) {
    auto most = V::set(0.0f);
    for (int r = 0; r < rows; ++r)
        for (int i = 0; i < n; i += V::N) most = V::max(most, V::abs(V::load(x + xs * r + i)));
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
};

struct Scratch {
    Buf<int16_t> q, tmp, x;
    Buf<int32_t> y;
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
    static void size(Scratch& s, int cp) {
        s.q.make(size_t(G::PR) * size_t(G::PC) * size_t(cp));
        s.tmp.make(size_t(R::LEN) * size_t(G::PC) * size_t(cp));
        s.x.make(size_t(G::POINTS) * size_t(G::TILES) * size_t(cp));
        s.y.make(size_t(G::POINTS) * size_t(G::TILES) * size_t(cp));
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
        for (int p = 0; p < G::POINTS; ++p)
            gemmI<V>(G::TILES, s.x.data() + size_t(p) * G::TILES * size_t(cp), cp, cp / 2, c.w.data() + size_t(p) * size_t(cp) * size_t(cp), cp,
                     s.y.data() + size_t(p) * G::TILES * size_t(cp), cp);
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
    struct Ctx {
        std::thread::id owner;
        Scratch s;
        Buf<float> x, y, h, n, a, b, c;
        Buf<int16_t> q, side, flat; // side・flat：盤1枚の面（列ごと・段ごとの並び）
        Buf<int32_t> sum;
        // 覚えた盤：鍵（1マス3ビット）、列のトークンに足す値 [列][幅]、置き先を読む面 [列×H＋段][面] とその刻み
        Buf<uint64_t> key;
        Buf<uint32_t> used;
        Buf<float> cols, unit;
        Buf<int16_t> face; // 手の口が16ビットの時だけ（8ビットの時は face8 だけを読む）
        Buf<float> unit8; // 手の口が8ビットの時の、置き先を読む面（±127）とその刻み
        Buf<int16_t> face8;
        // 4色で同じ重みの幹の時：盤だけで決まる色の番号で計算した幹の答え（面とその刻み）。鍵もその番号の盤
        Buf<uint64_t> toneKey;
        Buf<uint32_t> toneUsed;
        Buf<float> toneUnit, toneUnit8;
        Buf<int16_t> tone, tone8;
        // 骨格の欄は、色の番号を入れ替えても同じ値（一番の塊を選ぶ決まりは 点・連鎖数・太い段・上に載っている数 だけで、出す数もその4つと塊の数だけ）。
        // だから盤の分は幹の答えと一緒に、置き方の分は「盤だけの番号の盤と組・置ける手」を鍵に覚える
        Buf<int8_t> toneBone;           // [盤][bone::BONE_SIDE]
        Buf<uint64_t> toneOf;           // 置き場ごとの、盤だけの番号の盤の鍵 [置き場][KEY]
        Buf<uint8_t> toneMap;           // 置き場ごとの、いまの色 → 盤だけの番号 [置き場][8]
        struct Moves {
            uint64_t key[KEY + 1]{}; // 盤と、組・置ける手（0：空き）
            int8_t move[PLACEMENTS][bone::BONE_MOVE];
        };
        std::vector<Moves> moves;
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
        Buf<uint32_t> sideUsed;
        Buf<float> sideData;
        uint32_t sideNow = 0;
        uint32_t now = 0;
        Counts counts;
        // 覚えた答え：入力が1バイトも違わない時だけ使う
        struct Known {
            bool have = false;
            Feat in;
            Eval out;
        };
        std::vector<Known> known;
        int64_t reused = 0;
    };
    static constexpr size_t KNOWN = 4096;
    static constexpr size_t TONE_MOVES = 4096; // 盤だけの番号で覚える、置き方の骨格の数
    // 列の答えに入る物の全部（重みと命令の組は置き場ごと）：盤（幹に入る 14×W マスを6で切った物）、その席の col の欄、席。
    // 組・予告・時刻・帯・骨格は状況の印の行と手の口の置き方の欄にだけ入る。
    struct SideKey {
        uint64_t board[KEY];
        int8_t col[W][COLN];
        uint8_t seat;
    };
    struct Use {
        float* data = nullptr; // 覚えの中身：[段][列][鍵と値 2d]・[列][d]・[列][2d]
        uint8_t* lane = nullptr;
        int at = -1;
        bool hit = false;
        bool fresh = false; // 共有の覚えにも無かった：計算の後で入れる
    };
    static size_t mixOf(const Feat& f) {
        constexpr int LANES = 8, WORDS = int(sizeof(Feat) / 8);
        uint64_t w[WORDS + 1]{}, h[LANES]{1, 2, 3, 4, 5, 6, 7, 8};
        std::memcpy(w, &f, sizeof f);
        for (int i = 0; i < WORDS + 1; ++i) h[i % LANES] = (h[i % LANES] ^ w[i]) * 0x9E3779B97F4A7C15ull, h[i % LANES] ^= h[i % LANES] >> 29;
        uint64_t all = 0;
        for (const uint64_t x : h) all = (all ^ x) * 0xD6E8FEB86659FD93ull, all ^= all >> 32;
        return size_t(all) & (KNOWN - 1);
    }

    const int ch, cp, blocks, d, heads, hd, hp, ffn; // cp：面を32の倍数に。hp：頭1つの幅を16の倍数に
    int sets = 0, sideSets = 0, sideWays = 0;
    size_t sideSize = 0; // 列の答え1件の float の数
    const bool byte, bytePolicy; // 8ビットの層：注意の層、手の口の隠れ層
    const float vscale;
    float ph2b, vh2b;
    Buf<float> base, spread; // 入り口の表：何も無い盤の答え（位置の表込み） [マス][面]、隣の色の違い [9][7][面]
    std::vector<Conv> conv;
    Lin col, fw0, fw2, st0, st2, vh0;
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
    static constexpr int SHARED_BOARDS = 8192, SHARED_SIDES = 8192;
    std::unique_ptr<crew::SharedStore> boards, columns; // 盤の幹、席ごとの列の答え
    std::atomic<crew::SharedStore*> lent{nullptr}, lentColumns{nullptr};

    std::mutex lock;
    std::vector<std::unique_ptr<Ctx>> idle;
    Counts total; // 返された置き場の数え物の合計（lock の中で足す）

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
          byte(o.int8), bytePolicy(o.int8Policy), vscale(r.head.vscale), ph2b(r.ph2.b[0]), vh2b(r.vh2.b[0]), eye(r.eye), boned(r.bone), side(int(r.side)), planes(colourPlanes(r)) {
        for (sets = o.remember > 0 ? 1 : 0; sets && sets * 2 * WAYS <= o.remember;) sets *= 2;
#ifndef LV50_SIDE_PROBE
        if (side && sets && o.rememberSide > 0) {
            sideWays = std::min(WAYS, std::max(o.rememberSide, 2)); // 同じ局面の2つの席が同時に入る
            for (sideSets = 1; sideSets * 2 * WAYS <= o.rememberSide;) sideSets *= 2;
            sideSize = size_t(W) * size_t(d) * size_t(2 * side + 1 + 2);
        }
#endif
        entry(r);
        conv.resize(r.body.size());
        for (size_t i = 0; i < conv.size(); ++i) Tile::pack(conv[i], r.body[i].w.data(), r.body[i].b.data(), ch, cp);
        col = pack<V>(d, H * cp, [&](int out, int in) { return in % cp < ch ? r.col.w[size_t(out) * size_t(ch * H) + size_t(in % cp * H + in / cp)] : 0.0f; },
                      [&](int out) { return r.col.b[size_t(out)]; });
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
        std::unique_ptr<Ctx> c = take();
        for (int i = 0; i < n; ++i) {
            if (sight || !sets) {
                one(*c, in[i], out[i], sight ? sight + i : nullptr);
                continue;
            }
            if (c->known.empty()) c->known.resize(KNOWN);
            typename Ctx::Known& k = c->known[mixOf(in[i])];
            if (k.have && !std::memcmp(&k.in, &in[i], sizeof(Feat))) {
                out[i] = k.out, ++c->counts.evals, ++c->reused;
                continue;
            }
            one(*c, in[i], out[i], nullptr);
            k.have = true, k.in = in[i], k.out = out[i];
        }
        V::done();
        give(std::move(c));
    }
    Counts counts() override {
        std::lock_guard<std::mutex> g(lock);
        return total;
    }

    void share(int) override {
        std::lock_guard<std::mutex> g(lock);
        if (boards || !sets) return;
        boards = std::make_unique<crew::SharedStore>(SHARED_BOARDS, KEY * sizeof(uint64_t), (planes && boned ? size_t(bone::BONE_SIDE) : 0) + sizeof(float) * (1 + (planes ? 0 : size_t(W) * size_t(d))) + sizeof(int16_t) * size_t(CELLS) * size_t(cp) + (bytePolicy ? sizeof(float) + sizeof(int16_t) * size_t(CELLS) * size_t(cp) : 0));
        lent.store(boards.get(), std::memory_order_release);
        if (!sideSets) return;
        columns = std::make_unique<crew::SharedStore>(SHARED_SIDES, sizeof(SideKey), sideSize * sizeof(float) + 1); // 中身と、手の口の列の分があるか
        lentColumns.store(columns.get(), std::memory_order_release);
    }
    const crew::SharedStore* shared() const override { return lent.load(std::memory_order_acquire); }
    const crew::SharedStore* sharedColumns() const override { return lentColumns.load(std::memory_order_acquire); }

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
    std::unique_ptr<Ctx> take() {
        const auto me = std::this_thread::get_id();
        {
            std::lock_guard<std::mutex> g(lock);
            for (size_t i = idle.size(); i-- > 0;)
                if (idle[i]->owner == me || i == 0) { // 前に自分が使った物。無ければ、いちばん長く空いている物
                    std::unique_ptr<Ctx> c = std::move(idle[i]);
                    idle.erase(idle.begin() + ptrdiff_t(i));
                    c->owner = me;
                    return c;
                }
        }
        auto c = std::make_unique<Ctx>();
        c->owner = me;
        Tile::size(c->s, cp);
        const size_t D = size_t(d), board = size_t(CELLS) * size_t(cp), n = size_t(std::max(sets * WAYS, 2));
        c->x.make(board), c->y.make(board), c->side.make(board), c->flat.make(board);
        c->h.make(T * D), c->n.make(T * D);
        const size_t most = size_t(std::max({3 * d, ffn, 2 * cp, 128})) * PLACEMENTS;
        c->a.make(most), c->b.make(most), c->c.make(most), c->q.make(most), c->sum.make(most);
        c->key.make(n * KEY), c->used.make(n), c->unit.make(n);
        c->cols.make(n * W * D, false);
        if (bytePolicy) c->unit8.make(n), c->face8.make(n * board, false);
        else c->face.make(n * board, false);
        if (planes) {
            c->toneKey.make(n * KEY), c->toneUsed.make(n), c->toneUnit.make(n), c->tone.make(n * board, false);
            if (bytePolicy) c->toneUnit8.make(n), c->tone8.make(n * board, false);
            if (boned) c->toneBone.make(n * size_t(bone::BONE_SIDE)), c->toneOf.make(n * KEY), c->toneMap.make(n * 8), c->moves.resize(sets ? TONE_MOVES : 0);
        }
        if (boned) c->bones.resize(n);
        if (sideSets) {
            const size_t m = size_t(sideSets * sideWays);
            c->sideKey.make(m * sizeof(SideKey)), c->sideUsed.make(m), c->sideLane.make(m), c->sideData.make(m * sideSize, false);
        }
        return c;
    }
    void give(std::unique_ptr<Ctx> c) {
        std::lock_guard<std::mutex> g(lock);
        const Counts x = std::exchange(c->counts, Counts{}); // （貸している間は、借りた1本だけが数える）
        total.evals += x.evals, total.boards += x.boards, total.hits += x.hits, total.sides += x.sides, total.sideHits += x.sideHits, total.trunks += x.trunks, total.asks += x.asks, total.solves += x.solves;
        idle.push_back(std::move(c));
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
            const int first = int(h & uint64_t(sets - 1)) * WAYS;
            at = -1;
            for (int i = first; i < first + WAYS; ++i) {
                if (std::memcmp(&c.key[size_t(i) * KEY], key, sizeof key) == 0) return ++c.counts.hits, c.used[size_t(i)] = ++c.now, i;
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
        const size_t part[3] = {sizeof(float), size_t(W) * size_t(d) * sizeof(float), size_t(CELLS) * size_t(cp) * sizeof(int16_t)}; // 刻み・列の値・面
        if (store && store->get(key, [&](const unsigned char* p) {
                std::memcpy(&c.unit[size_t(at)], p, part[0]), std::memcpy(&c.cols[size_t(at) * size_t(W) * size_t(d)], p + part[0], part[1]);
                if (!bytePolicy) std::memcpy(&c.face[size_t(at) * size_t(CELLS) * size_t(cp)], p + part[0] + part[1], part[2]);
                else std::memcpy(&c.unit8[size_t(at)], p + part[0] + part[1] + part[2], part[0]), std::memcpy(&c.face8[size_t(at) * size_t(CELLS) * size_t(cp)], p + 2 * part[0] + part[1] + part[2], part[2]);
            }))
            return at;
        const float* x = trunk(c, b);
        int16_t* const face = faceOf(c, at);
        const float unit = c.unit[size_t(at)] = quant<V>(x, 0, 1, CELLS * cp, c.flat.data(), 0);
        byColumn(c.flat.data(), face), columnsOf(c, at);
        if (bytePolicy) c.unit8[size_t(at)] = quant<V>(x, 0, 1, CELLS * cp, c.flat.data(), 0, QBYTE), byColumn(c.flat.data(), &c.face8[size_t(at) * size_t(CELLS) * size_t(cp)]);
        if (store)
            store->put(key, [&](unsigned char* p) {
                std::memcpy(p, &unit, part[0]), std::memcpy(p + part[0], &c.cols[size_t(at) * size_t(W) * size_t(d)], part[1]);
                std::memcpy(p + part[0] + part[1], face, part[2]);
                if (bytePolicy) std::memcpy(p + part[0] + part[1] + part[2], &c.unit8[size_t(at)], part[0]), std::memcpy(p + 2 * part[0] + part[1] + part[2], &c.face8[size_t(at) * size_t(CELLS) * size_t(cp)], part[2]);
            });
        return at;
    }
    // 置き場 at の、16ビットの面（列ごとの並び）を書く所。手の口が8ビットなら、列の値を作る間だけ要る
    int16_t* faceOf(Ctx& c, int at) const { return bytePolicy ? c.side.data() : &c.face[size_t(at) * size_t(CELLS) * size_t(cp)]; }
    void byColumn(const int16_t* from, int16_t* into) const { // 段ごとの並び → 列ごとの並び
        for (int i = 0; i < H; ++i)
            for (int k = 0; k < W; ++k, from += cp) std::memcpy(into + size_t(k * H + i) * size_t(cp), from, size_t(cp) * sizeof(int16_t));
    }
    // 並べ替えと byColumn を1回で：色 a の面は、盤だけの番号 to[a] の塊にある
    void turn(const int16_t* from, int16_t* into, const uint8_t (&to)[7]) const {
        const int k = planes, rest = cp - 4 * k;
        const int at[4] = {(to[1] - 1) * k, (to[2] - 1) * k, (to[3] - 1) * k, (to[4] - 1) * k};
        if (k == 12 && cp == 64) { // 普段の幅：16個ずつ写し、はみ出した4個は次の塊で上書きする（読む側も 36＋16 までで、マスの外へ出ない）
            constexpr size_t PART = 16 * sizeof(int16_t);
            for (int i = 0; i < H; ++i)
                for (int x = 0; x < W; ++x, from += 64) {
                    int16_t* const o = into + size_t(x * H + i) * 64;
                    std::memcpy(o, from + at[0], PART), std::memcpy(o + 12, from + at[1], PART), std::memcpy(o + 24, from + at[2], PART), std::memcpy(o + 36, from + at[3], PART);
                    std::memcpy(o + 48, from + 48, PART);
                }
            return;
        }
        for (int i = 0; i < H; ++i)
            for (int x = 0; x < W; ++x, from += cp) {
                int16_t* const o = into + size_t(x * H + i) * size_t(cp);
                for (int a = 0; a < 4; ++a) std::memcpy(o + a * k, from + at[a], size_t(k) * sizeof(int16_t));
                std::memcpy(o + 4 * k, from + 4 * k, size_t(rest) * sizeof(int16_t));
            }
    }
    // 置き場 at の面から、列のトークンに足す値を作る。
    void columnsOf(Ctx& c, int at) const {
        apply<V>(col, W, faceOf(c, at), ptrdiff_t(H) * cp, c.unit[size_t(at)], &c.cols[size_t(at) * size_t(W) * size_t(d)], d, c.sum.data());
    }
    // 4色で同じ重みの幹：盤だけで決まる色の番号（下の段から見て、初めて出た順）で幹を計算して覚え、色の面の塊をいまの番号の順へ並べ替えて置き場 at に入れる。
    // いまの番号は手の組に出る順なので、同じ盤でも手が替わると別の番号になる。いつもこの番号で計算するので、覚えの有無で答えは変わらない。
    void repaint(Ctx& c, const uint8_t (&b)[14 * W], int at) const {
        uint8_t to[7]{0, 0, 0, 0, 0, 5, 6}, plain[14 * W]{};
        int seen = 0;
        for (int i = CELLS; i-- > 0;)
            if (const int v = b[i]; v >= 1 && v <= 4 && !to[v]) to[v] = uint8_t(++seen);
        for (int v = 1; v <= 4; ++v)
            if (!to[v]) to[v] = uint8_t(++seen); // 盤に無い色どうしは、どの順でも面が同じ値になる
        uint64_t key[KEY]{};
        for (int i = 0; i < CELLS; ++i) plain[i] = to[std::min<int>(b[i], 6)], key[i / 21] |= uint64_t(plain[i]) << (i % 21 * 3);
        key[0] |= 1ull << 63;
        const size_t size = size_t(CELLS) * size_t(cp);
        int slot_ = 0;
        bool hit = false;
        if (sets) {
            uint64_t h = 0;
            for (const uint64_t k : key) h = (h ^ k) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
            const int first = int(h & uint64_t(sets - 1)) * WAYS;
            slot_ = first;
            for (int i = first; i < first + WAYS && !hit; ++i) {
                hit = std::memcmp(&c.toneKey[size_t(i) * KEY], key, sizeof key) == 0;
                if (hit || c.toneUsed[size_t(i)] < c.toneUsed[size_t(slot_)]) slot_ = i;
            }
            std::memcpy(&c.toneKey[size_t(slot_) * KEY], key, sizeof key);
            c.toneUsed[size_t(slot_)] = ++c.now;
        }
        int16_t *const tone = &c.tone[size_t(slot_) * size], *const tone8 = bytePolicy ? &c.tone8[size_t(slot_) * size] : nullptr;
        float *const unit = &c.toneUnit[size_t(slot_)], *const unit8 = bytePolicy ? &c.toneUnit8[size_t(slot_)] : nullptr;
        int8_t* const mine = boned ? &c.toneBone[size_t(slot_) * size_t(bone::BONE_SIDE)] : nullptr;
        if (!hit) {
            crew::SharedStore* const store = lent.load(std::memory_order_acquire);
            const size_t one = sizeof(float), face = size * sizeof(int16_t), last = (one + face) * (tone8 ? 2 : 1); // last：骨格の始まり
            if (!store || !store->get(key, [&](const unsigned char* p) {
                    std::memcpy(unit, p, one), std::memcpy(tone, p + one, face);
                    if (tone8) std::memcpy(unit8, p + one + face, one), std::memcpy(tone8, p + 2 * one + face, face);
                    if (mine) std::memcpy(mine, p + last, size_t(bone::BONE_SIDE));
                })) {
                const float* x = trunk(c, plain);
                *unit = quant<V>(x, 0, 1, CELLS * cp, tone, 0);
                if (tone8) *unit8 = quant<V>(x, 0, 1, CELLS * cp, tone8, 0, QBYTE);
                if (mine) {
                    int8_t made[bone::BONE_SIDE];
                    bone::makeSide(plain, made), std::memcpy(mine, made, sizeof made);
                }
                if (store)
                    store->put(key, [&](unsigned char* p) {
                        std::memcpy(p, unit, one), std::memcpy(p + one, tone, face);
                        if (tone8) std::memcpy(p + one + face, unit8, one), std::memcpy(p + 2 * one + face, tone8, face);
                        if (mine) std::memcpy(p + last, mine, size_t(bone::BONE_SIDE));
                    });
            }
        }
        turn(tone, faceOf(c, at), to), c.unit[size_t(at)] = *unit;
        if (tone8) turn(tone8, &c.face8[size_t(at) * size], to), c.unit8[size_t(at)] = *unit8;
        if (mine) {
            std::memcpy(c.bones[size_t(at)].side, mine, size_t(bone::BONE_SIDE));
            std::memcpy(&c.toneOf[size_t(at) * KEY], key, sizeof key), std::memcpy(&c.toneMap[size_t(at) * 8], to, sizeof to);
        }
        columnsOf(c, at);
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
        const int first = int(h & uint64_t(sideSets - 1)) * sideWays;
        Use u;
        ++c.counts.sides;
        for (int i = first; i < first + sideWays; ++i) {
            if (!std::memcmp(&c.sideKey[size_t(i) * sizeof k], &k, sizeof k)) {
                u.at = i, u.hit = true, ++c.counts.sideHits;
                break;
            }
            if (i != keep && (u.at < 0 || c.sideUsed[size_t(i)] < c.sideUsed[size_t(u.at)])) u.at = i;
        }
        if (!u.hit) std::memcpy(&c.sideKey[size_t(u.at) * sizeof k], &k, sizeof k), c.sideLane[size_t(u.at)] = 0;
        c.sideUsed[size_t(u.at)] = ++c.sideNow;
        u.data = &c.sideData[size_t(u.at) * sideSize], u.lane = &c.sideLane[size_t(u.at)];
        const size_t used = sideUse(s);
        if (crew::SharedStore* const store = u.hit ? nullptr : lentColumns.load(std::memory_order_acquire)) {
            u.hit = store->get(&k, [&](const unsigned char* p) { std::memcpy(u.data, p, used * sizeof(float)), *u.lane = p[sideSize * sizeof(float)]; });
            u.fresh = !u.hit;
        }
        if (u.hit)
            for (size_t i = 0; i < used; i += 16) prefetch(u.data + i);
        return u;
    }
    // 席 s の中身のうち使う分。手の口の列の分（最後の [列][2d]）は自分の席だけが使う（席は鍵に入っているので、混ざらない）
    size_t sideUse(int s) const { return sideSize - (s ? size_t(W) * 2 * size_t(d) : 0); }
    void sideLend(Ctx& c, const Use& u, int s) const { // 計算し終えた列の答えを、共有の覚えへ
        if (!u.fresh) return;
        lentColumns.load(std::memory_order_acquire)->put(&c.sideKey[size_t(u.at) * sizeof(SideKey)], [&](unsigned char* p) {
            std::memcpy(p, u.data, sideUse(s) * sizeof(float)), p[sideSize * sizeof(float)] = *u.lane;
        });
    }
    float* sideRows(const Use& u) const { return u.data + size_t(side) * W * 2 * size_t(d); }   // 列の行 [列][d]
    float* sideLanes(const Use& u) const { return sideRows(u) + size_t(W) * size_t(d); }      // 手の口の列の分 [列][2d]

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
        const bool have[2] = {use[0].hit, use[1].hit};
        const bool last = sideSets && side == int(layer.size()); // 全部の段が席ごと：最後の行と手の口の列の分まで覚える
        {
            constexpr int CN = COLN + COLN % 2;
            for (int i = 0; i < 2 * W; ++i)
                for (int j = 0; j < COLN; ++j) q[i * CN + j] = f.col[i / W][i % W][j];
            if constexpr (COLN % 2)
                for (int i = 0; i < 2 * W; ++i) q[i * CN + COLN] = 0;
            for (int s = 0; s < 2; ++s)
                if (!have[s]) apply<V>(fw0, W, q + s * W * CN, CN, RAW, a + s * W * D, d, c.sum.data());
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
            for (int s = 0; s < 2; ++s)
                if (!have[s]) gelu<V>(a + s * W * D, W * d);
            gelu<V>(s, d);
            for (int s = 0; s < 2; ++s) // 覚えていた席の列の行は、どの段も読まない（最後に覚えから写す）
                if (!have[s]) {
                    std::memcpy(h + s * W * D, tok.data() + s * W * D, W * D * sizeof(float));
                    addTo<V>(h + s * W * D, &c.cols[size_t(s ? rival : me) * W * D], W * d);
                }
            std::memcpy(h + 2 * W * D, tok.data() + 2 * W * D, D * sizeof(float));
            for (int from = 0, m = side ? W : 2 * W; from < 2 * W; from += m) // 席ごとの形では、刻みも席ごと
                if (!side || !have[from / W])
                    apply<V, true>(fw2, m, q + from * D, d, quant<V>(a + from * D, d, m, d, q + from * D, d), h + from * D, d, c.sum.data());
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
        moves(c, f, me, out, last ? &use[0] : nullptr);
        sideLend(c, use[0], 0), sideLend(c, use[1], 1);
    }
    // apart：席ごとの段。自分の列・相手の列は同じ席の列だけを見る。状況の印は全部を見る
    // 状況の行の問いだけの注意の頭（b の状況の行に書く）。鍵と値は、列は2席の覚えから、状況は今の行から読む。
    // 足す順と丸めは attend の13行の道と同じ（問いが状況の行の列には「見ない組」が無い）。hd は 16 の倍数の時だけ。
    void stateHeads(Ctx& c, const Use (&sides)[2], int depth) const {
        static_assert(W == 6 && T == 13);
        constexpr int TN = up(T, V::N);
        const ptrdiff_t row = 3 * ptrdiff_t(d);
        const float* const mine = c.a.data() + size_t(2 * W) * size_t(row);
        float* const b = c.b.data() + size_t(2 * W) * size_t(d);
        const F root = V::set(1.0f / std::sqrt(float(hd)));
        const float* const kv[2] = {sides[0].data + size_t(depth) * W * 2 * size_t(d), sides[1].data + size_t(depth) * W * 2 * size_t(d)};
        for (int k = 0; k < heads; ++k) {
            alignas(64) float score[TN];
            dots13<V>(mine + k * hd, kv[0] + k * hd, kv[1] + k * hd, 2 * ptrdiff_t(d), mine + d + k * hd, hd, score);
            float top = score[0];
            for (int j = 1; j < T; ++j) top = std::max(top, score[j]);
            for (int j = T; j < TN; ++j) score[j] = top;
            for (int j = 0; j < TN; j += V::N) V::store(score + j, expV<V>(V::mul(V::sub(V::load(score + j), V::set(top)), root)));
            float sum = 0.0f;
            for (int j = 0; j < T; ++j) sum += score[j];
            const float u = 1.0f / sum;
            for (int j = 0; j < T; ++j) score[j] *= u;
            for (int s = 0; s < 2; ++s) gemmF<V>(1, score + s * W, 1, 1, W, kv[s] + d + k * hd, 2 * d, hd, b + k * hd, d);
            gemmF<V>(1, score + 2 * W, 1, 1, 1, mine + 2 * d + k * hd, row, hd, b + k * hd, d);
        }
    }
    // sides：覚えていた席の列の行は計算しない（鍵と値は覚えから写す）。depth：何段目か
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
        const bool only = skip[0] && skip[1] && hd == hp; // 両席とも覚えにある：状況の1行だけ、鍵と値は覚えから直に読む
        if (apart && !only)
            for (int s = 0; s < 2; ++s) {
                if (!sides[s].data) continue;
                float* kv = sides[s].data + size_t(depth) * W * 2 * size_t(d);
                for (int r = s * W; r < (s + 1) * W; ++r, kv += 2 * d) {
                    if (!sides[s].hit) std::memcpy(kv, a + r * row + d, size_t(2 * d) * sizeof(float));
                    else {
                        std::memset(a + r * row, 0, size_t(d) * sizeof(float)); // 使わない問い
                        std::memcpy(a + r * row + d, kv, size_t(2 * d) * sizeof(float));
                    }
                }
            }
        // 点の表は [鍵][問い] の向きに作る（正規化を縦に数えられる）
        constexpr int TP = up(T, 16), P = V::N * V::NV;
        const F root = V::set(1.0f / std::sqrt(float(hd)));
        float *turned = c.c.data(), *score = turned + TP * hp, *seen = score + T * TP, *part = seen + T * hp;
        std::memset(only ? b + size_t(2 * W) * size_t(d) : b, 0, size_t(only ? T - 2 * W : T) * size_t(d) * sizeof(float));
        if (only) stateHeads(c, sides, depth);
        for (int k = only ? heads : 0; k < heads; ++k) {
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
    // mine：自分の列の覚え（全部の段が席ごとの時だけ）
    void moves(Ctx& c, const Feat& f, int me, Eval& out, const Use* mine) const {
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
        if (kept) std::memcpy(lane, sideLanes(*mine), W * 2 * D * sizeof(float));
        else {
            run<V>(own, W, q, d, unit, lane, 2 * ptrdiff_t(d), y);
            if (mine) std::memcpy(sideLanes(*mine), lane, W * 2 * D * sizeof(float)), *mine->lane = 1;
        }
#ifdef LV50_SIDE_PROBE
        probeLane.assign(lane, lane + 2 * W * D);
#endif
        run<V>(state, 1, q + 2 * W * D, 0, whole_unit, whole, 0, y);
        for (int s = 0; s < 2; ++s) addTo<V>(whole, &hand[size_t(s * 7 + std::min<int>(f.band[0][s], 6)) * D], d);
        // 置き方の欄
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
        for (int i = 0; i < count; ++i) {
            const uint8_t* p = f.cell[id[i]];
            const float *axis = lane + size_t(std::min<int>(p[1], W - 1)) * 2 * D, *child = lane + size_t(std::min<int>(p[3], W - 1)) * 2 * D + D;
            float* t = b + i * D;
            for (int j = 0; j < d; j += V::N) V::store(t + j, V::add(V::add(V::load(axis + j), V::load(child + j)), V::load(whole + j)));
        }
        run<V, true>(fm, count, q, d, quant<V>(a, d, count, d, q, d, limit), b, d, y);
        // 置き先の2マスの面
        const int16_t* face = &(bytePolicy ? c.face8 : c.face)[size_t(me) * size_t(CELLS) * size_t(cp)];
        for (int i = 0; i < count; ++i)
            for (int s = 0; s < 2; ++s) {
                const uint8_t* p = f.cell[id[i]] + 2 * s;
                std::memcpy(q + (2 * i + s) * cp, face + (std::min<int>(p[1], W - 1) * H + 13 - std::min<int>(p[0], 13)) * cp, size_t(cp) * sizeof(int16_t));
            }
        run<V, true>(cell, count, q, 2 * ptrdiff_t(cp), bytePolicy ? c.unit8[size_t(me)] : c.unit[size_t(me)], b, d, y);
        gelu<V>(b, count * d);
        for (int i = 0; i < count; ++i) out.logit[id[i]] = dot<V>(b + i * D, ph2w.data(), d) + ph2b;
        if (eye)
            for (int i = 0; i < count; ++i) out.build[id[i]] = dot<V>(b + i * D, pbw.data(), d) + pbb;
    }
};

