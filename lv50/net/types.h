#pragma once
// Lv50 の共通の口。学習・探索・対戦・実機のすべてが、この型だけでやり取りする。
//
// 決まり
//  1. 置き方の番号は game/field.h の placementId（上0〜5・右6〜10・下11〜16・左17〜21）。学習側も同じ番号を使う。
//  2. 時刻は「この席の組が動かせるようになったフレーム S」からの差。正は未来。
//  3. Feat を作るのは net/feat.h の makeFeat ただ1つ。Python では特徴を作らない（生の値を 1/64 にして食べるだけ）。
//  4. Feat は net/world.h の View（席から見える物だけ）からしか作れない。
//  5. 欄を変えたら FEAT_VERSION を上げる。重み・行のファイルは版が違えば読み込みを拒む。
#include "game/field.h"
#include <cstdint>
#include <cstring>

namespace juraic::net {

constexpr uint32_t FEAT_VERSION = 2;
constexpr int RAW_ONE = 64; // int8 の生の値 64 が 1.0。範囲は −127〜127（約 ±1.98）
constexpr int BAND = 8;     // 自分の組の帯：今・次・次の次・…・+7

// ---- 欄の一覧（名前, 意味）。生の値の作り方は下の「数の表し方」の名前で書く ---------------------------------------
// 数の表し方（入力 v → int8）。すべて round して −127〜127 に切る。
//   FLAG  : 0 か 64
//   N(d)  : 64·v/d                       例 N(12) は 12 で 1.0
//   PTS   : 9·log2(1+点/40)              点。0〜126
//   GAR   : 11·log2(1+個)                おじゃまの個数。0〜127（約3,000個）
//   T1    : 6.4·F                        時刻の細かい目盛り。±20F で切れる（1F で 6 変わる）
//   T2    : 64·F/60                      時刻の中くらいの目盛り。±119F
//   T3    : 64·F/600                     時刻の粗い目盛り。±1,190F（約20秒）
//   PAIRS : 64·組/8                      組の数。±15組

// 列ごと（両席×6列）。盤は「いま決まっている連鎖が全部終わった後」の盤で数える。
#define LV50_COL(X)                                                                                                   \
    X(a1w1) X(a1p1) X(a1w2) X(a1p2) X(a1w3) X(a1p3) X(a1w4) X(a1p4) /* 1個足し：色1〜4 の（連鎖数 N(6)、点 PTS） */     \
    X(a2w1) X(a2p1) X(a2w2) X(a2p2) X(a2w3) X(a2p3) X(a2w4) X(a2p4) /* 2個足し：同じ */                                 \
    X(height)   /* 列の高さ N(12) */                                                                                   \
    X(junkTop)  /* その列のいちばん上から続くおじゃまの段数 N(6) */

// 置き方ごと（22通り）。「その手を置き、相手は新しい手を打たず、いま走っている物だけが進む」として Duel を自分の次の出現まで進めた結果。
#define LV50_MOVE(X)                                                                                                  \
    X(legal)      /* 置ける（legalPlacements かつ道がある）FLAG。0 の時、ほかの欄は全部0 */                            \
    X(check)      /* S から最初に消えるかを見るフレームまで N(48) */                                                   \
    X(lock)       /* S から固定まで N(48) */                                                                           \
    X(split)      /* ちぎりの段数 N(6) */                                                                              \
    X(nextT2)     /* S から次の自分の出現まで T2 */                                                                    \
    X(nextT3)     /* 同 T3 */                                                                                          \
    X(waves)      /* 起こる連鎖数 N(6) */                                                                              \
    X(points)     /* その点（全消しの上乗せ込み）PTS */                                                                \
    X(made)       /* 作るおじゃま GAR */                                                                               \
    X(offset)     /* うち相殺に使う GAR */                                                                             \
    X(sent)       /* うち相手へ抜ける GAR */                                                                           \
    X(over)       /* 抜ける − まだ自分に残る（符号つき）sign·GAR。返しの余り */                                        \
    X(drop)       /* 次の出現までに自分に降る個数 GAR */                                                               \
    X(left)       /* 次の出現の時点で、まだ自分へ向かっている合計（これから作られる分も）GAR */                        \
    X(dead)       /* この手の後、確定している個数だけで必ず窒息する FLAG */                                            \
    X(allClear)   /* 全消し FLAG */                                                                                    \
    X(more)       /* いま向かって来ている分が降る前に、もう1組固定できる FLAG（向かって来る物が無ければ0） */          \
    X(gap1T1)     /* （自分への攻めが確定するフレーム − この手で降りの判定をするフレーム）T1。攻めが無ければ0 */       \
    X(gap1T2)     /* 同 T2 */                                                                                          \
    X(gap2T1)     /* （自分の攻めが相手に降り得るフレーム − 相手が次に組を動かせるフレーム）T1。抜けが無ければ0 */      \
    X(gap2T2)     /* 同 T2 */                                                                                          \
    X(gap2T3)     /* 同 T3 */                                                                                          \
    X(oppPairs)   /* 自分の攻めが降る前に相手が固定できる組の数 PAIRS（抜けが無ければ0） */                            \
    X(p1w) X(p1p) /* 置いた後（連鎖の後）の盤の1個足しの最大：連鎖数 N(6)・点 PTS */                                   \
    X(p2w) X(p2p) /* 2個足しの最大 */                                                                                  \
    X(h3)         /* 置いた後の3列目の高さ N(12) */                                                                    \
    X(hmax)       /* 置いた後の一番高い列 N(13) */                                                                     \
    X(yAxis) X(yChild) /* 着く段（0が底）N(13) */                                                                      \
    X(axL0) X(axL1) X(axL2) X(axR0) X(axR1) X(axR2) X(axD0) X(axD1) X(axD2) /* 軸の左・右・下が：同じ色／違う色／おじゃま FLAG */ \
    X(chL0) X(chL1) X(chL2) X(chR0) X(chR1) X(chR2) X(chD0) X(chD1) X(chD2) /* 子の左・右・下（置く前の盤と相方で見る） */ \
    X(axGroup) X(chGroup) /* 置いた直後に、その駒がつながる同じ色の数（自分込み）N(4) */

// 席ごと（自分・相手の順に2回）
#define LV50_SIDE(X)                                                                                                  \
    X(confirmed)  /* この席へ向かう：確定済み GAR */                                                                   \
    X(landed)     /* 着いたが未確定 GAR */                                                                             \
    X(flying)     /* 予告に出て飛行中 GAR */                                                                           \
    X(released)   /* 放たれて、まだ予告に出ていない GAR */                                                             \
    X(coming)     /* 走っている連鎖の残りの波・相殺待ちが、この先この席へ抜けて来る GAR */                             \
    X(total)      /* 上の合計 GAR */                                                                                   \
    X(few)        /* 合計 N(6)（6個までを細かく） */                                                                   \
    X(landNone)   /* 向かって来る物が無い FLAG。1 の時、下の3つは0 */                                                  \
    X(landT1) X(landT2) X(landT3) /* その合計が最初に降り得る（確定する）フレーム */                                    \
    X(landPairs)  /* それまでにこの席が固定できる組の数 PAIRS */                                                       \
    X(fatal)      /* いま確定している分だけで、次に降る時に必ず窒息する FLAG */                                        \
    X(pool)       /* 端数の点/今のレート N(1) */                                                                       \
    X(allClear)   /* 全消しの権利 FLAG */                                                                              \
    X(colours)    /* 色駒の数 N(48) */                                                                               \
    X(junk)       /* おじゃまの数 N(36) */                                                                             \
    X(h3)         /* 3列目の高さ N(12) */                                                                              \
    X(hmax)       /* 一番高い列 N(13) */                                                                               \
    X(moves)      /* 置いた組の数（60で切る）N(30) */                                                                  \
    X(r1p) X(r1g) /* 次に置ける1組で撃てる最大の点 PTS・そのおじゃま（今のレート）GAR */                               \
    X(r1q)        /* 1組・2連鎖以下で撃てる最大のおじゃま GAR */                                                       \
    X(r2p) X(r2g) /* 見えている2組で撃てる最大 PTS・GAR */                                                             \
    X(r2q)        /* 2組・2連鎖以下で撃てる最大 GAR */                                                                 \
    X(r2over)     /* 2組で撃てる最大 − この席へ向かう合計（符号つき）sign·GAR */

// 全体（相手の状態・レート・見え方）
#define LV50_GLOBAL(X)                                                                                                \
    X(opHand)     /* 相手は組を操作中（置き先は見えない）FLAG */                                                       \
    X(opCheck)    /* 固定した後の着地・連鎖の途中 FLAG */                                                              \
    X(opChain)    /* うち連鎖中（もう1波以上起きたか、これから起きる）FLAG */                                          \
    X(opWait)     /* 落下・次の組待ち FLAG */                                                                          \
    X(opT1) X(opT2) X(opT3) /* 相手が次に組を動かせるフレーム（操作中は、組が出てからの経過を負で） */                 \
    X(opNow) X(opLeft) /* 相手の連鎖：終わった波の数・残りの波の数 N(6) */                                             \
    X(opLeftP)    /* 残りの波の点 PTS */                                                                               \
    X(opEndT1) X(opEndT2) X(opEndT3) /* 相手の連鎖が終わるフレーム（連鎖中でなければ0） */                             \
    X(rate)       /* 16·log2(70/レート)：70点で0、1点で98 */                                                           \
    X(rateNext)   /* 次のレート 同じ式 */                                                                              \
    X(rateT2) X(rateT3) /* 次に変わるまで（もう変わらなければ127） */                                                  \
    X(rate5) X(rate20) /* 5秒後・20秒後のレート 同じ式 */                                                              \
    X(gap)        /* 次の組までが 11F の規則（対局の再生）なら FLAG、10F なら0 */                                        \
    X(lead)       /* 相手の置いた組の数 − 自分の置いた組の数 N(4) */                                                   \
    X(known)      /* 自分の帯で見えている組の数（今の組も数える）N(4) */

#define LV50_ENUM(name) name,
#define LV50_ONE(name) +1
namespace col { enum : int { LV50_COL(LV50_ENUM) N }; }
namespace mv { enum : int { LV50_MOVE(LV50_ENUM) N }; }
namespace side { enum : int { LV50_SIDE(LV50_ENUM) N }; }
namespace glob { enum : int { LV50_GLOBAL(LV50_ENUM) N }; }
constexpr int COLN = col::N, MOVEN = mv::N, SIDEN = side::N, GLOBN = glob::N;

// ネットの入力。1つの判断（ある席の組が出た瞬間）に1つ。詰め物なしの塊で、そのままファイルに書く。
// 色は 1〜4 に付け替えてある：今の組の軸→子→次の軸→…と、見えている帯に出た順。残りは自分の盤に多い順（同数は、相手の盤に多い順 → 自分・相手の盤で下の段・左の列に先に出る順）。
#pragma pack(push, 1)
struct Feat {
    uint32_t legal = 0;          // 22ビット。mv::legal と同じ
    uint8_t board[2][14 * W]{};  // [0] 自分、[1] 相手（いま決まっている連鎖が終わった後）。[(13-段)*6+列]＝上の段から。0空・1〜4色・6おじゃま
    uint8_t band[BAND][2]{};     // 自分の組の帯（軸, 子）。見えていない組は 0
    uint8_t opPairs[3][2]{};     // 相手の操作中の組（無ければ0）・次・次の次
    uint8_t cell[PLACEMENTS][4]{}; // 置き方ごとの 軸の段・軸の列・子の段・子の列（段は 0〜13。置けない時は全部0）
    int8_t col[2][W][COLN]{};
    int8_t move[PLACEMENTS][MOVEN]{};
    int8_t side[2][SIDEN]{};
    int8_t glob[GLOBN]{};
};

// 学習の行の答え。Feat と同じ並びで別のファイルに書く。
struct Label {
    uint64_t tsumoKey = 0;  // 先頭8組を「色の出た順」に付け直した列の要約。学習と検証はこの鍵で分ける
    uint32_t game = 0;      // 書庫の中の通し番号（同じファイルの中で一意）
    uint16_t gen = 0;       // 対局の世代（Elo 戦は、この席の世代）
    uint8_t kind = 0;       // 0 採否判定、1 自己対戦、2 Elo 戦、3 そのほか
    uint8_t seat = 0;       // 0 か 1
    int32_t frame = 0;      // S（局の始めからのフレーム）
    int32_t total = 0;      // 局の終わりのフレーム
    uint16_t moveNo = 0;    // この席の何手目か（0から）
    int8_t win = 0;         // この席が勝ち 1、負け −1、引き分け・不明 0
    uint8_t move = 255;     // 置いた手（置き方の番号）
    uint8_t twin = 255;     // ぞろ目の時、同じ結果になるもう1つの番号（無ければ 255）
    uint8_t flags = 0;      // 1 待ってから置いた、2 この行より前に再生の外れがあった、4 最後の手、8 自己対戦の先頭8手
    int16_t q = -1, nn = -1;       // この判断の後の、探索後の勝率・ネットの勝率（‰、この席から見た値。無ければ −1）
    int16_t q4 = -1, q12 = -1;     // この席の4手先・12手先の判断の q（局が先に終われば勝敗 0/1000）
    int16_t fell10 = 0, fell30 = 0; // 10秒後・30秒後までに（相手に降った個数 − 自分に降った個数）
    int16_t opNext = 0;     // 相手が次に撃つ連鎖で作るおじゃまの個数（撃たずに終われば0）
    uint8_t lockLate = 0;   // 記録の固定 − 表の固定（+100 して入れる。0 は不明）
    uint8_t spare[3]{};
};
#pragma pack(pop)

static_assert(sizeof(Feat) == 4 + 2 * 84 + BAND * 2 + 6 + PLACEMENTS * 4 + 2 * W * COLN + PLACEMENTS * MOVEN + 2 * SIDEN + GLOBN);
static_assert(sizeof(Label) == 48);

// ネットの答え。
struct Eval {
    float logit[PLACEMENTS]; // 方策（softmax の前）。置けない手の値は読まない
    float value;             // この席が勝つ見込み 0〜1（較正の後）
    // ここから後ろは、火力の目の口のある重み（net/lnet.h の版2）だけが入れる。遠い評価器（net/remote.h）は、ここまでをやり取りする。
    float build[PLACEMENTS]; // 「組む手」（softmax の前）。大きい本線をねらう時の良い手。eye が 0 の時は読まない
    uint32_t eye = 0;        // 1：build が入っている
};
constexpr size_t EVAL_WIRE = sizeof(float) * (PLACEMENTS + 1);

// 評価器。n 件をまとめて評価し、終わるまで戻らない。複数のスレッドから同時に呼んでよい。
struct Evaluator {
    virtual ~Evaluator() = default;
    virtual void eval(const Feat* in, int n, Eval* out) = 0;
    virtual const char* name() const = 0; // 重みの印（結果に必ず書く）
    // 欄 side::fatal を、分かっている列で判じた入力で学んだ重みか（net/world.h の World::fatalOrder）。評価器を包む物は、中の答えをそのまま返す。
    virtual bool fatalOrder() const { return false; }
};

// 行のファイル（.feat / .lab）の頭。続けて count 件の Feat または Label。
struct RowHeader {
    char magic[8] = {'L', 'V', '4', '0', 'N', 'R', 'O', 'W'};
    uint32_t version = FEAT_VERSION, itemSize = 0;
    uint64_t count = 0;
    char note[40]{}; // 作った道具と元の書庫
};
static_assert(sizeof(RowHeader) == 64);

} // namespace juraic::net
