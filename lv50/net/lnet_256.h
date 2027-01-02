// Included inside the namespaces of the 256-bit instruction sets. The steps of net/lnet_blocks.h; V: V256 or V256n.
template <class V> struct Blocks256 {
    using I = __m256i;
    static constexpr int COLOURS = 48, TILES = 21;
    static LV50_INLINE I load(const void* p) { return _mm256_load_si256(static_cast<const I*>(p)); }
    static LV50_INLINE void store(void* p, I a) { _mm256_store_si256(static_cast<I*>(p), a); }
    static LV50_INLINE __m256 four(const float* p) { return _mm256_broadcast_ps(reinterpret_cast<const __m128*>(p)); }
    static LV50_INLINE I part(const int16_t* p) { return _mm256_broadcastsi128_si256(_mm_load_si128(reinterpret_cast<const __m128i*>(p))); }
    static LV50_INLINE I lostBy(I a, I b, I rest) { return _mm256_xor_si256(rest, _mm256_subs_epi16(a, b)); }
    // The sums over the colours of three blocks: [4][4][4] and four zeros.
    static LV50_INLINE I fold(I a, I b, I c) {
        const I zero = _mm256_setzero_si256();
        const I t = _mm256_add_epi16(_mm256_unpacklo_epi64(a, b), _mm256_unpackhi_epi64(a, b)), u = _mm256_add_epi16(_mm256_unpacklo_epi64(c, zero), _mm256_unpackhi_epi64(c, zero));
        return _mm256_add_epi16(_mm256_permute2x128_si256(t, u, 0x20), _mm256_permute2x128_si256(t, u, 0x31));
    }
    static void whole(const float* x, float step, int16_t* cells, int16_t* sums) {
        const __m256 k = _mm256_set1_ps(step);
        for (int row = 0; row < 14; ++row, cells += 2 * COLOURS, sums += 2 * 32)
            for (int column = 0; column < 6; ++column, x += 64, cells += COLOURS, sums += 32) {
#define LV50_X(i) V::pack(_mm256_cvtps_epi32(_mm256_mul_ps(_mm256_load_ps(x + i), k)), _mm256_cvtps_epi32(_mm256_mul_ps(_mm256_load_ps(x + i + 8), k)))
                const I a = LV50_X(0), b = LV50_X(16), c = LV50_X(32), common = LV50_X(48);
#undef LV50_X
                store(cells, a), store(cells + 16, b), store(cells + 32, c);
                store(sums, fold(a, b, c)), store(sums + 16, common);
            }
    }
    static void both(const int16_t* mixed, const int16_t* points, const int16_t* mix, const int16_t* own, int32_t* same, int32_t* y) { mixedOf(mixed, mix, same, y), ownOf(points, own, same, y); }
    static void mixedOf(const int16_t* mixed, const int16_t* mix, int32_t* same, int32_t* y) { bands(mixed, 32, mix, 14, same, 16), bands(mixed, 32, mix + 24, 14, y + 48, 64); }
    static void highOf(const int16_t* high, const int16_t* mix, int32_t* more) { bands(high, 16, mix, 6, more, 32), bands(high, 16, mix + 24, 6, more + 16, 32); }
    static void split(const int16_t* points, int16_t* mixed, int16_t* high) {
        const I three = _mm256_set1_epi16(3);
        for (int t = 0; t < TILES; ++t, points += COLOURS, mixed += 32, high += 16) {
            const I a = load(points), b = load(points + 16), c = load(points + 32);
            store(mixed, fold(_mm256_and_si256(a, three), _mm256_and_si256(b, three), _mm256_and_si256(c, three)));
            store(high, fold(_mm256_srai_epi16(a, 2), _mm256_srai_epi16(b, 2), _mm256_srai_epi16(c, 2)));
        }
    }
    static void ownOf(const int16_t* points, const int16_t* own, const int32_t* same, int32_t* y) {
        int t = 0;
        for (; t + 2 <= TILES; t += 2) own_<2>(points + t * COLOURS, own, same + t * 16, y + t * 64);
        own_<1>(points + t * COLOURS, own, same + t * 16, y + t * 64);
    }

private:
#define LV50_TILES(X) X(0) X(1) X(2) X(3) X(4) X(5)
    static void bands(const int16_t* x, ptrdiff_t xs, const int16_t* w, int pairs, int32_t* y, ptrdiff_t ys) {
        band<6>(x, xs, w, pairs, y, ys), band<5>(x + 6 * xs, xs, w, pairs, y + 6 * ys, ys);
        band<5>(x + 11 * xs, xs, w, pairs, y + 11 * ys, ys), band<5>(x + 16 * xs, xs, w, pairs, y + 16 * ys, ys);
    }
    // M tiles, 16 outputs of the 28 (after the twelve sums come four that are not used). Four unused inputs stand after the sums.
    template <int M> static void band(const int16_t* x, ptrdiff_t xs, const int16_t* w, int pairs, int32_t* y, ptrdiff_t ys) {
#define LV50_X(t) I a##t = _mm256_setzero_si256(), b##t = a##t;
        LV50_TILES(LV50_X)
#undef LV50_X
        for (int j = 0; j < pairs; ++j, w += 56, x += j == 6 ? 6 : 2) {
#define LV50_X(t)                                                                                                     \
    if constexpr (t < M) {                                                                                             \
        const I p = V::pair(x + xs * t);                                                                               \
        a##t = V::dot(a##t, p, V::loadI(w)), b##t = V::dot(b##t, p, V::loadI(w + 16));                                 \
    }
            LV50_TILES(LV50_X)
#undef LV50_X
        }
#define LV50_X(t) if constexpr (t < M) store(y + ys * t, a##t), store(y + ys * t + 8, b##t);
        LV50_TILES(LV50_X)
#undef LV50_X
    }
#undef LV50_TILES
    // M tiles. A register holds four planes of two colours; a pair of inputs goes to the four lanes of its colour.
    template <int M> static void own_(const int16_t* x, const int16_t* w, const int32_t* same, int32_t* y) {
        alignas(32) static constexpr int32_t SPREAD[4][8] = {{0, 0, 0, 0, 2, 2, 2, 2}, {1, 1, 1, 1, 3, 3, 3, 3}, {4, 4, 4, 4, 6, 6, 6, 6}, {5, 5, 5, 5, 7, 7, 7, 7}};
#define LV50_HALVES(X) X(0, 0) X(0, 1) X(1, 0) X(1, 1)
#define LV50_X(t, h)                                                                                                  \
    I a##t##h{}, b##t##h{}, c##t##h{};                                                                                 \
    if constexpr (t < M) {                                                                                             \
        const __m128i* const from = reinterpret_cast<const __m128i*>(same + 16 * t);                                   \
        a##t##h = _mm256_broadcastsi128_si256(_mm_load_si128(from)), b##t##h = _mm256_broadcastsi128_si256(_mm_load_si128(from + 1)), c##t##h = _mm256_broadcastsi128_si256(_mm_load_si128(from + 2)); \
    }
        LV50_HALVES(LV50_X)
#undef LV50_X
        for (int j = 0; j < 6; ++j, w += 24) {
            const int16_t* const from = x + j / 2 * 16;
#define LV50_X(t, h)                                                                                                  \
    if constexpr (t < M) {                                                                                             \
        const I p = _mm256_permutevar8x32_epi32(load(from + COLOURS * t), load(SPREAD[j % 2 + 2 * h]));                \
        a##t##h = V::dot(a##t##h, p, part(w)), b##t##h = V::dot(b##t##h, p, part(w + 8)), c##t##h = V::dot(c##t##h, p, part(w + 16)); \
    }
            LV50_HALVES(LV50_X)
#undef LV50_X
        }
#define LV50_X(t, h) if constexpr (t < M) store(y + 64 * t + 8 * h, a##t##h), store(y + 64 * t + 16 + 8 * h, b##t##h), store(y + 64 * t + 32 + 8 * h, c##t##h);
        LV50_HALVES(LV50_X)
#undef LV50_X
#undef LV50_HALVES
    }
};
