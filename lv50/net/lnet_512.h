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
