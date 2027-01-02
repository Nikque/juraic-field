// net/lnet.h の V512 の前に読み込む（組の名前空間の中）。盤の畳み込みの、面64・色1つ12面の時だけの形（AVX-512）。
// 色の塊（12面）は登録簿の幅（16筋）に足りないので、行ごとに書くと、次の行の書き込みと重なって待ちが出る。
// ここでは、4色の和は揃えた1行に、出力は3枚分（12本）をためてから詰めて、どれも揃えて1回だけ書く。
struct Colours512 {
    using I = __m512i;
    static constexpr int K = 12, FACES = 64, REST = FACES - 4 * K, LINE = 32, TOGETHER = 3; // ROW：和12＋共通の面16＋使わない4
    static LV50_INLINE I load(const void* p) { return _mm512_load_si512(p); }
    static LV50_INLINE I pair(const int16_t* p) {
#ifdef _MSC_VER
        return four512(p);
#else
        int x;
        std::memcpy(&x, p, 4);
        return _mm512_set1_epi32(x);
#endif
    }
    static LV50_INLINE I plane(const int16_t* p) { return _mm512_cvtepi16_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p))); }
    // 4色の面の和（後ろの4筋は使わない）
    static LV50_INLINE I total(const int16_t* x) {
        return _mm512_add_epi32(_mm512_add_epi32(plane(x), plane(x + K)), _mm512_add_epi32(plane(x + 2 * K), plane(x + 3 * K)));
    }
    // to [枚][LINE] ＝ 4色の面の和・共通の面。和が16ビットに入らない所があれば偽（to は使えない）
    static bool gather(const int16_t* x, int16_t* to, int tiles) {
        alignas(64) static constexpr int16_t ORDER[32] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 48, 49, 50, 51,
                                                          52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 63, 63, 63, 63};
        const I order = load(ORDER), half = _mm512_set1_epi32(32768);
        I over = _mm512_setzero_si512();
        for (int t = 0; t < tiles; ++t, x += FACES, to += LINE) {
            const I sum = total(x);
            over = _mm512_or_si512(over, _mm512_add_epi32(sum, half));
            _mm512_store_si512(to, _mm512_permutex2var_epi16(_mm512_castsi256_si512(_mm512_cvtepi32_epi16(sum)), order, load(x + 32)));
        }
        return _mm512_mask_test_epi32_mask(0x0FFF, over, _mm512_set1_epi32(int(0xFFFF0000u))) == 0;
    }
    // 和が16ビットに入らない所がある時：和 ＝ 4×high ＋ 残りの2ビット。to [枚][LINE] には残りの2ビットと共通の面、high [枚][16]
    static void gatherWide(const int16_t* x, int16_t* to, int16_t* high, int tiles) {
        alignas(64) static constexpr int16_t ORDER[32] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 48, 49, 50, 51,
                                                          52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 63, 63, 63, 63};
        const I order = load(ORDER), three = _mm512_set1_epi32(3);
        for (int t = 0; t < tiles; ++t, x += FACES, to += LINE, high += 16) {
            const I sum = total(x);
            _mm512_store_si512(to, _mm512_permutex2var_epi16(_mm512_castsi256_si512(_mm512_cvtepi32_epi16(_mm512_and_si512(sum, three))), order, load(x + 32)));
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(high), _mm512_cvtepi32_epi16(_mm512_srai_epi32(sum, 2)));
        }
    }
    // same += 4×more（どちらも [枚][LINE]）
    static void addHigh(int32_t* same, const int32_t* more, int tiles) {
        for (int i = 0; i < tiles * LINE; i += 16) _mm512_store_si512(same + i, _mm512_add_epi32(load(same + i), _mm512_slli_epi32(load(more + i), 2)));
    }
    // y [枚][64] ＝ 色ごとに x × own ＋ same の先頭12、共通の面は same の後ろ16。same [枚][LINE]
    static void spread(const int16_t* x, const int16_t* own, const int32_t* same, int32_t* y, int tiles) {
        alignas(64) static constexpr int32_t FIRST[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 16, 17, 18, 19}, SECOND[16] = {4, 5, 6, 7, 8, 9, 10, 11, 16, 17, 18, 19, 20, 21, 22, 23},
                                             THIRD[16] = {8, 9, 10, 11, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27};
        const I first = load(FIRST), second = load(SECOND), third = load(THIRD);
#define LV50_TILES(X) X(0) X(1) X(2)
        for (int t = 0; t < tiles; t += TOGETHER, x += TOGETHER * FACES, same += TOGETHER * LINE, y += TOGETHER * FACES) {
#define LV50_X(i) I r##i##0 = load(same + LINE * i), r##i##1 = r##i##0, r##i##2 = r##i##0, r##i##3 = r##i##0;
            LV50_TILES(LV50_X)
#undef LV50_X
            for (int j = 0; j < K; j += 2) {
                const I w = load(own + ptrdiff_t(16) * j);
#define LV50_X(i)                                                                                                     \
    r##i##0 = _mm512_dpwssd_epi32(r##i##0, w, pair(x + FACES * i + j));                                               \
    r##i##1 = _mm512_dpwssd_epi32(r##i##1, w, pair(x + FACES * i + K + j));                                           \
    r##i##2 = _mm512_dpwssd_epi32(r##i##2, w, pair(x + FACES * i + 2 * K + j));                                       \
    r##i##3 = _mm512_dpwssd_epi32(r##i##3, w, pair(x + FACES * i + 3 * K + j));
                LV50_TILES(LV50_X)
#undef LV50_X
            }
#define LV50_X(i)                                                                                                     \
    _mm512_store_si512(y + FACES * i, _mm512_permutex2var_epi32(r##i##0, first, r##i##1));                            \
    _mm512_store_si512(y + FACES * i + 16, _mm512_permutex2var_epi32(r##i##1, second, r##i##2));                      \
    _mm512_store_si512(y + FACES * i + 32, _mm512_permutex2var_epi32(r##i##2, third, r##i##3));                       \
    _mm512_store_si512(y + FACES * i + 48, load(same + LINE * i + 16));
            LV50_TILES(LV50_X)
#undef LV50_X
        }
#undef LV50_TILES
    }
};

// The steps of net/lnet_blocks.h.
struct Blocks512 {
    using I = __m512i;
    static constexpr int COLOURS = 64, TILES = 21, TOGETHER = 7;
    static LV50_INLINE I load(const void* p) { return _mm512_load_si512(p); }
    static LV50_INLINE I part(const int16_t* p) { return _mm512_broadcast_i32x4(_mm_load_si128(reinterpret_cast<const __m128i*>(p))); }
    static LV50_INLINE __m512 four(const float* p) { return _mm512_broadcast_f32x4(_mm_loadu_ps(p)); }
    static LV50_INLINE I lostBy(I a, I b, I rest) { return _mm512_xor_si512(rest, _mm512_subs_epi16(a, b)); }
    static LV50_INLINE I packed(const float* x, __m512 k) {
        return _mm512_permutexvar_epi64(_mm512_setr_epi64(0, 2, 4, 6, 1, 3, 5, 7), _mm512_packs_epi32(_mm512_cvtps_epi32(_mm512_mul_ps(_mm512_load_ps(x), k)), _mm512_cvtps_epi32(_mm512_mul_ps(_mm512_load_ps(x + 16), k))));
    }
    // a: two blocks, b: the third one and, above, 16 numbers to keep. Gives the twelve sums over the colours, then those 16.
    static LV50_INLINE I fold(I a, I b) {
        a = _mm512_add_epi16(a, _mm512_shuffle_epi32(a, _MM_PERM_BADC)), b = _mm512_mask_add_epi16(b, 0xFFFF, b, _mm512_shuffle_epi32(b, _MM_PERM_BADC));
        a = _mm512_add_epi16(a, _mm512_permutex_epi64(a, 0x4E)), b = _mm512_mask_add_epi16(b, 0xFFFF, b, _mm512_permutex_epi64(b, 0x4E));
        return _mm512_permutex2var_epi64(a, _mm512_setr_epi64(0, 4, 8, 12, 13, 14, 15, 9), b);
    }
    static void whole(const float* x, float step, int16_t* cells, int16_t* sums) {
        const __m512 k = _mm512_set1_ps(step);
        for (int row = 0; row < 14; ++row, cells += 2 * COLOURS, sums += 2 * 32)
            for (int column = 0; column < 6; ++column, x += 64, cells += COLOURS, sums += 32) {
                const I a = packed(x, k), b = packed(x + 32, k);
                _mm512_store_si512(cells, a), _mm512_store_si512(cells + 32, b), _mm512_store_si512(sums, fold(a, b));
            }
    }
#define LV50_TILES(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6)
    static void both(const int16_t* mixed, const int16_t* points, const int16_t* mix, const int16_t* own, int32_t*, int32_t* y) {
        for (int t = 0; t < TILES; t += TOGETHER) seven(mixed + t * 32, points + t * COLOURS, mix, own, y + t * 64);
    }
    static void mixedOf(const int16_t* mixed, const int16_t* mix, int32_t* same, int32_t* y) {
        for (int t = 0; t < TILES; t += TOGETHER) band(mixed + t * 32, 32, mix, 14, same + t * 16, 16, y + t * 64 + 48, 64);
    }
    static void highOf(const int16_t* high, const int16_t* mix, int32_t* more) {
        for (int t = 0; t < TILES; t += TOGETHER) band(high + t * 16, 16, mix, 6, more + t * 32, 32, more + t * 32 + 16, 32);
    }
    static void split(const int16_t* points, int16_t* mixed, int16_t* high) {
        const I three = _mm512_set1_epi16(3);
        for (int t = 0; t < TILES; ++t, points += COLOURS, mixed += 32, high += 16) {
            const I a = load(points), b = load(points + 32);
            _mm512_store_si512(mixed, _mm512_mask_mov_epi64(load(mixed), 7, fold(_mm512_and_si512(a, three), _mm512_and_si512(b, three))));
            _mm256_store_si256(reinterpret_cast<__m256i*>(high), _mm512_castsi512_si256(fold(_mm512_srai_epi16(a, 2), _mm512_srai_epi16(b, 2))));
        }
    }
    static void ownOf(const int16_t* points, const int16_t* own, const int32_t* same, int32_t* y) {
        for (int t = 0; t < TILES; t += TOGETHER, points += TOGETHER * COLOURS, same += TOGETHER * 16, y += TOGETHER * 64)
            owned(load(same), load(same + 16), load(same + 32), load(same + 48), load(same + 64), load(same + 80), load(same + 96), points, own, y);
    }

private:
    static void band(const int16_t* x, ptrdiff_t xs, const int16_t* w, int pairs, int32_t* first, ptrdiff_t fs, int32_t* second, ptrdiff_t ss) {
#define LV50_X(t) I a##t = _mm512_setzero_si512(), b##t = a##t;
        LV50_TILES(LV50_X)
#undef LV50_X
        for (ptrdiff_t j = 0; j < pairs; ++j, w += 56) { // (28 outputs: the last four lanes of u are not used)
            const I u = _mm512_loadu_si512(w), v = _mm512_loadu_si512(w + 24);
#define LV50_X(t) { const I p = Colours512::pair(x + xs * t + 2 * j); a##t = _mm512_dpwssd_epi32(a##t, p, u), b##t = _mm512_dpwssd_epi32(b##t, p, v); }
            LV50_TILES(LV50_X)
#undef LV50_X
        }
#define LV50_X(t) _mm512_store_si512(first + fs * t, a##t), _mm512_store_si512(second + ss * t, b##t);
        LV50_TILES(LV50_X)
#undef LV50_X
    }
    // Seven tiles at once, both products: what the colours share stays in the registers and is spread over them.
    static void seven(const int16_t* x, const int16_t* points, const int16_t* w, const int16_t* own, int32_t* y) {
#define LV50_X(t) I a##t = _mm512_setzero_si512(), b##t = a##t;
        LV50_TILES(LV50_X)
#undef LV50_X
        for (ptrdiff_t j = 0; j < 14; ++j, w += 56) {
            const I u = _mm512_loadu_si512(w), v = _mm512_loadu_si512(w + 24);
#define LV50_X(t) { const I p = Colours512::pair(x + 32 * t + 2 * j); a##t = _mm512_dpwssd_epi32(a##t, p, u), b##t = _mm512_dpwssd_epi32(b##t, p, v); }
            LV50_TILES(LV50_X)
#undef LV50_X
        }
#define LV50_X(t) _mm512_store_si512(y + 64 * t + 48, b##t);
        LV50_TILES(LV50_X)
#undef LV50_X
        owned(a0, a1, a2, a3, a4, a5, a6, points, own, y);
    }
    // a: the twelve shared sums of each tile. A register holds four planes of the four colours; a pair of inputs goes to the
    // four lanes of its colour.
    static LV50_INLINE void owned(I a0, I a1, I a2, I a3, I a4, I a5, I a6, const int16_t* x, const int16_t* w, int32_t* y) {
        alignas(64) static constexpr int32_t SPREAD[4][16] = {{0, 0, 0, 0, 2, 2, 2, 2, 4, 4, 4, 4, 6, 6, 6, 6},
                                                             {1, 1, 1, 1, 3, 3, 3, 3, 5, 5, 5, 5, 7, 7, 7, 7},
                                                             {8, 8, 8, 8, 10, 10, 10, 10, 12, 12, 12, 12, 14, 14, 14, 14},
                                                             {9, 9, 9, 9, 11, 11, 11, 11, 13, 13, 13, 13, 15, 15, 15, 15}};
#define LV50_X(t) I b##t = _mm512_shuffle_i32x4(a##t, a##t, 0x55), c##t = _mm512_shuffle_i32x4(a##t, a##t, 0xAA); a##t = _mm512_shuffle_i32x4(a##t, a##t, 0);
        LV50_TILES(LV50_X)
#undef LV50_X
        for (int j = 0; j < 6; ++j, w += 24) {
            const I u = part(w), v = part(w + 8), z = part(w + 16), order = load(SPREAD[j % 4]);
            const int16_t* const from = x + j / 4 * 32;
#define LV50_X(t)                                                                                                     \
    {                                                                                                                  \
        const I p = _mm512_permutexvar_epi32(order, load(from + COLOURS * t));                                         \
        a##t = _mm512_dpwssd_epi32(a##t, p, u), b##t = _mm512_dpwssd_epi32(b##t, p, v), c##t = _mm512_dpwssd_epi32(c##t, p, z); \
    }
            LV50_TILES(LV50_X)
#undef LV50_X
        }
#define LV50_X(t) _mm512_store_si512(y + 64 * t, a##t), _mm512_store_si512(y + 64 * t + 16, b##t), _mm512_store_si512(y + 64 * t + 32, c##t);
        LV50_TILES(LV50_X)
#undef LV50_X
    }
};
#undef LV50_TILES
