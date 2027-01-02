// Included by net/lnet_body.h, inside the namespace of an instruction set. The convolutions of a trunk of 64 planes whose four
// colours share their weights (12 planes each, 16 common ones), for the sets that have a type Blocks (net/lnet_256.h and
// net/lnet_512.h). The answers are those of Wino, bit for bit: the integer sums are the same, and the floating-point steps
// come in the same order.
//
// Inside, the planes stand in another order: plane p of colour c is number p / 4 * 16 + c * 4 + p % 4, so a product of one
// colour fills four lanes and no lane is wasted. What the colours share is fed by their sum, which is taken once a cell,
// before the cells are turned into points.
struct BlockTrunk {
    int convs = 0;
    // [convolution][point]: first [14 pairs of inputs][28 outputs][2], from the sum over the colours and the common planes to
    // what every colour gets and the common planes; then [6 pairs][12 outputs][2], from the planes of a colour to the same
    // colour. All in the order of reading, because a trunk is mostly computed when its weights are far away.
    Buf<int16_t> w;
    Buf<float> scale; // [convolution][point][28]: as the outputs above
    Buf<float> bias;  // [convolution][plane]
};
struct BlockRoom {
    Buf<int16_t> cells, sums;  // [row -1..14][column 0..7][plane]: the planes of the colours; their sum and the common planes
    Buf<int16_t> points, mixed; // the same after the transform, [point][tile][plane]
    Buf<int32_t> same, y;
};
template <class V> struct Blocked {
    using B = typename V::Blocks;
    static constexpr int K = 12, FACES = 64, TILES = 21, POINTS = 16, COLOURS = B::COLOURS; // COLOURS: the stride of the planes of the colours
    static constexpr int MIX = 14 * 28 * 2, OWN = 6 * 12 * 2, POINT = MIX + OWN, AHEAD = 2; // AHEAD: points to fetch before their turn
    static_assert(H == 14 && W == 6);

    static constexpr int place(int plane) { return plane >= 4 * K ? plane : plane % K / 4 * 16 + plane / K * 4 + plane % 4; }
    static bool fits(const std::vector<Conv>& all, int cp) {
        return cp == FACES && !all.empty() && std::all_of(all.begin(), all.end(), [](const Conv& c) { return c.k == K; });
    }
    static BlockTrunk pack(const std::vector<Conv>& all) {
        constexpr int WIDE = up(K, V::N), P = V::N * V::NV;
        BlockTrunk t;
        t.convs = int(all.size());
        t.w.make(all.size() * POINTS * POINT + AHEAD * POINT), t.scale.make(all.size() * POINTS * 28 + 4), t.bias.make(all.size() * FACES);
        int16_t* w = t.w.data();
        float* scale = t.scale.data();
        for (size_t n = 0; n < all.size(); ++n) {
            const Conv& c = all[n];
            for (int p = 0; p < POINTS; ++p, w += POINT, scale += 28) {
                for (int i = 0; i < 28; ++i)
                    for (int o = 0; o < 28; ++o) { // (in Conv::mix, the common outputs stand after WIDE)
                        const int from = o < K ? o : o - K + WIDE, band = from / P * P, width = std::min(P, WIDE + 16 - band);
                        w[i / 2 * 56 + o * 2 + i % 2] = c.mix[size_t((p * (WIDE + 16) + band) * 28 + i / 2 * 2 * width + (from - band) * 2 + i % 2)];
                    }
                for (int i = 0; i < K; ++i)
                    for (int o = 0; o < K; ++o) w[MIX + i / 2 * 24 + o * 2 + i % 2] = c.own[size_t((p * K + i / 2 * 2) * WIDE + o * 2 + i % 2)];
                for (int o = 0; o < 28; ++o) scale[o] = c.scale[size_t(p * FACES + (o < K ? o : o + 3 * K))];
            }
            for (int o = 0; o < FACES; ++o) t.bias[n * FACES + size_t(place(o))] = c.bias[size_t(o)];
        }
        return t;
    }
    static Buf<float> ordered(const Buf<float>& from) {
        Buf<float> to(from.n, false);
        for (size_t i = 0; i < from.n; ++i) to[i / FACES * FACES + size_t(place(int(i % FACES)))] = from[i];
        return to;
    }
    static void size(BlockRoom& r) {
        r.cells.make(size_t((H + 4) * (W + 2) * COLOURS)), r.sums.make(size_t((H + 4) * (W + 2) * 32));
        r.points.make(size_t(POINTS * TILES * COLOURS)), r.mixed.make(size_t(POINTS * TILES * 32));
        r.same.make(size_t(TILES * 16)), r.y.make(size_t(POINTS * TILES * FACES));
    }
    // Back to the order of the weights.
    static void plain(const float* from, float* to) {
        for (int i = 0; i < CELLS; ++i, from += FACES, to += FACES) {
            for (int c = 0; c < 4; ++c)
                for (int b = 0; b < 3; ++b) std::memcpy(to + c * K + b * 4, from + b * 16 + c * 4, 4 * sizeof(float));
            for (int b = 0; b < 16; b += V::N) V::store(to + 4 * K + b, V::load(from + 4 * K + b));
        }
    }
    static float largest(const float* x) { // of numbers that are not negative
        auto a = V::set(0.0f), b = a;
        for (int i = 0; i < CELLS * FACES; i += 2 * V::N) a = V::max(a, V::load(x + i)), b = V::max(b, V::load(x + i + V::N));
        return top(V::max(a, b));
    }
    static float top(typename V::F a) {
        alignas(64) float lane[V::N];
        V::store(lane, a);
        return *std::max_element(lane, lane + V::N);
    }
    // y = relu(convolution n of x + bias + skip). most: the largest of x. Returns the largest of y.
    static float run(const BlockTrunk& c, int n, const float* x, float most, const float* skip, float* y, BlockRoom& r) {
        const float step = most > 0 ? float(Grid<F23, F23>::LIMIT) / most : 1.0f;
        const int16_t* weights = c.w.data() + n * POINTS * POINT;
        for (int i = 0; i < AHEAD * POINT; i += 32) fetch(weights + i);
        B::whole(x, step, r.cells.data() + (8 + 1) * COLOURS, r.sums.data() + (8 + 1) * 32);
        multiply(weights, r, into(r));
        const float *const scale = c.scale.data() + n * POINTS * 28, *const bias = c.bias.data() + n * FACES;
        return top(skip ? out<true>(scale, bias, r, 1.0f / step, skip, y) : out<false>(scale, bias, r, 1.0f / step, nullptr, y));
    }

private:
    using I = typename V::I;
    using F = typename V::F;
    static constexpr int N2 = 2 * V::N;
    // Into the points. Returns a bit for every point where a sum of the colours may not have fitted in 16 bits.
    static unsigned into(BlockRoom& r) {
        alignas(64) int32_t lost[POINTS][V::N]{};
        for (int row = 0; row < H / 2; ++row) {
            const int16_t *const cells = r.cells.data() + row * 2 * 8 * COLOURS, *const sums = r.sums.data() + row * 2 * 8 * 32;
            int16_t *const points = r.points.data() + row * 3 * COLOURS, *const mixed = r.mixed.data() + row * 3 * 32;
            for (int i = 0; i < COLOURS; i += N2)
                line<0, false>(cells + i, COLOURS, points + i, nullptr), line<1, false>(cells + i, COLOURS, points + i, nullptr), line<2, false>(cells + i, COLOURS, points + i, nullptr),
                    line<3, false>(cells + i, COLOURS, points + i, nullptr);
            line<0, true>(sums, 32, mixed, lost[0]), line<1, true>(sums, 32, mixed, lost[4]), line<2, true>(sums, 32, mixed, lost[8]), line<3, true>(sums, 32, mixed, lost[12]);
            for (int i = N2; i < 32; i += N2)
                line<0, false>(sums + i, 32, mixed + i, nullptr), line<1, false>(sums + i, 32, mixed + i, nullptr), line<2, false>(sums + i, 32, mixed + i, nullptr), line<3, false>(sums + i, 32, mixed + i, nullptr);
        }
        unsigned mark = 0;
        for (int p = 0; p < POINTS; ++p) mark |= unsigned(V::any(V::loadI(lost[p]), V::loadI(lost[p]))) << p;
        return mark;
    }
    template <bool CHECK> static LV50_INLINE I plus(I a, I b, I& lost) {
        const I sum = V::add16(a, b);
        if constexpr (CHECK) lost = V::or32(lost, V::lost(a, b, sum));
        return sum;
    }
    template <bool CHECK> static LV50_INLINE I minus(I a, I b, I& lost) {
        const I rest = V::sub16(a, b);
        if constexpr (CHECK) lost = V::or32(lost, B::lostBy(a, b, rest));
        return rest;
    }
    // Point P of the rows, for the three tiles and the four points of the columns. Columns 0 and 7 are outside the field.
    template <int P, bool CHECK> static LV50_INLINE void line(const int16_t* from, ptrdiff_t cell, int16_t* to, int32_t* marks) {
        const ptrdiff_t down = 8 * cell, next = TILES * cell;
        const I zero = V::zeroI();
        I lost = zero, lost0 = zero, lost1 = zero, lost2 = zero, lost3 = zero;
#define LV50_X(n)                                                                                                     \
    I c##n;                                                                                                            \
    if constexpr (P == 0) c##n = V::sub16(V::loadI(from + cell * n), V::loadI(from + cell * n + 2 * down));            \
    else if constexpr (P == 1) c##n = plus<CHECK>(V::loadI(from + cell * n + down), V::loadI(from + cell * n + 2 * down), lost); \
    else if constexpr (P == 2) c##n = V::sub16(V::loadI(from + cell * n + 2 * down), V::loadI(from + cell * n + down)); \
    else c##n = V::sub16(V::loadI(from + cell * n + down), V::loadI(from + cell * n + 3 * down));
#define LV50_TILE(t, a, b, c, d)                                                                                      \
    V::storeI(o + t * cell, minus<CHECK>(a, c, lost0)), V::storeI(o + next + t * cell, plus<CHECK>(b, c, lost1));      \
    V::storeI(o + 2 * next + t * cell, minus<CHECK>(c, b, lost2)), V::storeI(o + 3 * next + t * cell, minus<CHECK>(b, d, lost3));
        int16_t* const o = to + P * F23::LEN * next;
        LV50_X(1) LV50_X(2) LV50_X(3)
        LV50_TILE(0, zero, c1, c2, c3)
        LV50_X(4) LV50_X(5)
        LV50_TILE(1, c2, c3, c4, c5)
        LV50_X(6)
        LV50_TILE(2, c4, c5, c6, zero)
#undef LV50_TILE
#undef LV50_X
        if constexpr (CHECK) {
            V::storeI(marks, V::or32(V::loadI(marks), V::or32(lost, lost0))), V::storeI(marks + V::N, V::or32(V::loadI(marks + V::N), V::or32(lost, lost1)));
            V::storeI(marks + 2 * V::N, V::or32(V::loadI(marks + 2 * V::N), V::or32(lost, lost2))), V::storeI(marks + 3 * V::N, V::or32(V::loadI(marks + 3 * V::N), V::or32(lost, lost3)));
        }
    }
    static void multiply(const int16_t* w, BlockRoom& r, unsigned marks) {
        alignas(64) int16_t high[TILES * 16];
        alignas(64) int32_t more[TILES * 32];
        for (int p = 0; p < POINTS; ++p, w += POINT) {
            if (p + AHEAD < POINTS)
                for (int i = 0; i < POINT; i += 32) fetch(w + AHEAD * POINT + i);
            const int16_t *const mix = w, *const own = w + MIX, *const points = r.points.data() + p * TILES * COLOURS;
            int16_t* const mixed = r.mixed.data() + p * TILES * 32;
            int32_t* const y = r.y.data() + p * TILES * FACES;
            if (!(marks >> p & 1)) {
                B::both(mixed, points, mix, own, r.same.data(), y);
                continue;
            }
            // sum = 4 x high + the two bits below
            B::split(points, mixed, high);
            B::mixedOf(mixed, mix, r.same.data(), y), B::highOf(high, mix, more);
            for (int t = 0; t < TILES; ++t)
                for (int i = 0; i < 16; ++i) {
                    int32_t &a = r.same[size_t(t * 16 + i)], &b = y[t * FACES + 4 * K + i];
                    a = int32_t(uint32_t(a) + 4 * uint32_t(more[t * 32 + i])), b = int32_t(uint32_t(b) + 4 * uint32_t(more[t * 32 + 16 + i]));
                }
            B::ownOf(points, own, r.same.data(), y);
        }
    }
    // Out of the points: along the columns, then along the rows, without a stop in memory between the two.
    template <bool SKIP> static F out(const float* scales, const float* biases, const BlockRoom& r, float unit, const float* skip, float* y) {
        const F back = V::set(unit), zero = V::set(0.0f);
        F most = zero;
        constexpr ptrdiff_t next = ptrdiff_t(TILES) * FACES, down = ptrdiff_t(W) * FACES;
        for (int t = 0; t < TILES; ++t)
            for (int i = 0; i < FACES; i += V::N) {
                const int32_t* const from = r.y.data() + t * FACES + i;
                const float* const bias = biases + i;
                const bool common = i >= 4 * K;
                const float* const scale = scales + (common ? i - 3 * K : i / 16 * 4);
                const auto of = [&](int p) LV50_INLINE_LAMBDA { return common ? V::load(scale + 28 * p) : B::four(scale + 28 * p); };
#define LV50_X(n)                                                                                                     \
    F l##n, m##n;                                                                                                      \
    {                                                                                                                  \
        const F a = V::mul(V::toFloat(V::loadI(from + next * (4 * n))), of(4 * n));             \
        const F b = V::mul(V::toFloat(V::loadI(from + next * (4 * n + 1))), of(4 * n + 1));     \
        const F d = V::mul(V::toFloat(V::loadI(from + next * (4 * n + 2))), of(4 * n + 2));     \
        const F e = V::mul(V::toFloat(V::loadI(from + next * (4 * n + 3))), of(4 * n + 3));     \
        l##n = V::add(V::add(a, b), d), m##n = V::sub(V::sub(b, d), e);                                                \
    }
                LV50_X(0) LV50_X(1) LV50_X(2) LV50_X(3)
#undef LV50_X
                const ptrdiff_t cell = ptrdiff_t(t / 3 * 2 * W + t % 3 * 2) * FACES + i;
#define LV50_X(to, sum)                                                                                               \
    {                                                                                                                  \
        F v = V::fma(sum, back, V::load(bias));                                                                        \
        if constexpr (SKIP) v = V::add(v, V::load(skip + to));                                                         \
        v = V::max(v, zero), most = V::max(most, v);                                                                   \
        V::store(y + to, v);                                                                                           \
    }
                LV50_X(cell, V::add(V::add(l0, l1), l2))
                LV50_X(cell + down, V::sub(V::sub(l1, l2), l3))
                LV50_X(cell + FACES, V::add(V::add(m0, m1), m2))
                LV50_X(cell + FACES + down, V::sub(V::sub(m1, m2), m3))
#undef LV50_X
            }
        return most;
    }
};
template <class V, class = void> constexpr bool BLOCKED = false;
template <class V> constexpr bool BLOCKED<V, std::void_t<typename V::Blocks>> = true;
