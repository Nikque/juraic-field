#pragma once
// 1つの木の探索。節は「ある席の組が出た瞬間に、その席から見える局面」（net/world.h の viewKey）。
//
// この口は決まり。中身は net/search_impl.h に書く。1つの Search を同時に使うのは1スレッドだけ
// （評価器は複数の Search から同時に呼ばれてよい）。
#include "net/feat.h"
#include "net/world.h"
#include <memory>

namespace juraic::net {

struct SearchParams {
    int simulations = 512; // 1回の decide で足す試行
    int batch = 8;         // まとめて評価する葉の数（同じ周の中の仮の負けで散らす）
    float c = 1.5f;        // 方策の重み
    float firstPlay = 0.25f; // まだ訪問していない手の値＝親の値 − firstPlay·√（訪問した手の方策の和）
    int maxPlies = 128;    // 1試行で決める手の上限（着いたら最後の節の値で戻し、数えて報告する）
    int tableBits = 16;    // 表の大きさ 2^n 節
    uint64_t seed = 1;     // 見えない物を引く種
    bool noise = false;    // 自己対戦だけ：根の方策に乱れを混ぜる
    float noiseShare = 0.25f, noiseAlpha = 0.5f;
    // 打ち方の札（net/style.h。札を学んだ重みだけに効く）
    bool styled = false;     // 札の機能を使う（style が 0 でない時は、いつも使う）：beam・ans・eye・rail は、組む札で読む根だけに効く。真で style=0 なら、普段の札
    int style = 0;           // 0 普段（札なしと同じ）、1 いつも大きく組む、2 決定のたびに値で選ぶ
    float styleGap = 0.02f;  // 値の差がこれを超えたら札を替える
    int styleHold = 2;       // 攻防の根（自分に予告・相手が連鎖中）：0 静かな時と同じに選ぶ、1 今の札のまま、2 その間だけ普段の札で読み、静かになったら元の札に戻す
    // 1つの木を同時に読む本数（呼んだスレッドも数に入る）。2以上：束を作らず、1本ずつ「降りる → 葉を評価 → 戻す」をくり返す（batch は使わない）。
    // 出ている葉は多くて threads 個。答えは毎回同じとは限らないので、実機だけで使う（自己対戦と比べは 1）。
    int threads = 1;
};

struct MoveStat {
    int visits = 0;
    float q = 0, prior = 0;
    bool dead = false; // 確定の窒息
    float root = 0;    // 根の試行を配った方策：外の候補を混ぜた物（乱れは入れない）
    float over = 0;    // 上回って返せる見込み（fover で上乗せした根だけ）
    float slow = 0;    // 静かな時のちぎる手から引く量（qcost。選ぶ時と教師だけ。q には入れていない）
};

struct Decision {
    int id = -1;               // 選んだ手
    float value = 0;           // 根の値（手番の席の勝つ見込み）
    MoveStat move[PLACEMENTS]; // 根の統計
    int simulations = 0;       // この決定で足した試行
    int carried = 0;           // 始める前から根に残っていた訪問
    int style = 0, styleWill = 0; // この決定で実際に読んだ打ち方の札と、決めている札（styleHold=2 の攻防の根だけ違う）
    bool styleTurned = false, styleHeld = false; // 札を替えた、攻防なので比べなかった
    float styleGain = 0;       // 根のネットの値の差（組む − 普段。比べた時だけ）
    // 数え物（働いていない部品に後から気づくのを防ぐ）
    int64_t evals = 0, batches = 0, collisions = 0, terminal = 0, deadMoves = 0, hitMax = 0, depthSum = 0, nodes = 0;
};

// 相手の空中の組の、いま見えている姿から分かる事（net/rival_reach.h）。
struct RivalNow {
    std::array<int64_t, PLACEMENTS> check{}; // Lower bounds on absolute check frames. Zero means no route.
    std::array<float, PLACEMENTS> share{};   // 置き方ごとの、割合の倍率
    uint32_t gone = 0;                       // いまの姿からは届かない置き方（ビット）
    bool operator==(const RivalNow&) const = default;
};

// 根の相手が組を操作中の時、その組が出た瞬間の相手の View（分かっていれば）。相手の置き先は、その節の統計で引く。
struct Root {
    World world;           // seat の組がちょうど出た所
    int seat = 0;
    bool rivalInAir = false;
    View rivalView;        // rivalInAir の時だけ
    bool rivalKnown = false; // false：操作中だが、出た瞬間の姿を知らない（今の View から近い物を作る）
    // 相手の組が操作中の時の、相手の手の時刻（木が slack で読む時だけ使う）。
    // 相手が道の表より何フレームまで遅れて打ったか（env::Lateness。-1：まだ分からない）と、それを測れた組の数。
    // 置き先は1つも外さず、今までのどの組よりも遅くないと打てない置き方の割合を、1 /（組の数 + 1）倍に下げる（次の1組が、今までで一番遅くなる見込み）
    int rivalDelay = 0, rivalPairs = 0;
    // 相手の組が最後に手元に見えていたのは、World の今（d.frame − 1）の何フレーム前か：それより前には固定していない。-1：今の次のフレームまで見えている
    int rivalBehind = 0;
    // rivalBehind が env::HELD_LAST 以上の時（今までに、もう確かめが過ぎた手があり得る時）に要る：相手の組が最後に見えていたフレームの前まで済ませた姿
    // （d.frame ＝ 今 − rivalBehind）。自席が今までに置いた手は、置いてある
    std::optional<World> past;
    // 実機モードの「相手の入力の読み取り」が入の時だけ：手の時刻をこれより早くは数えず、割合は rivalDelay の決まりの代わりに、これで下げる。空：今までどおり
    std::optional<RivalNow> rivalNow;
};

class Search {
public:
    Search(Evaluator& evaluator, const SearchParams& params);
    ~Search();
    void clear(); // 表を消す（局の始め）
    // 根に試行を足し、手を決める。根が一度も評価されていなければ、まず1回評価する（答えが無い事は起きない）。
    Decision decide(const Root& root);
    // 決めずに試行だけ足す（常時思考）。
    void think(const Root& root, int simulations);
    SearchParams params;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace juraic::net

#include "net/search_impl.h"
