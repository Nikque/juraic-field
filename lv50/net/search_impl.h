#pragma once
#ifdef __ANDROID__
#include "../../core/mobile_cpu.h"
#endif
// net/search.h の中身。
//
// 1試行：根の World を写し、見えない物を引き直し、組が出た席の節を鍵で引いて手を選び、置いて、進める。
//   - 両席が同時に出た時は、先に両方の View を作ってから選ぶ（互いの置き先を知らない）。
//   - 初めて来た節があれば、そこが葉。評価器の値を、道の節へ「その席から見た値」に直して戻す。両席が同時なら2つの値の平均
//     （片席の負けが決まっていれば、その負けの値。tree::joint）。
//   - 確定の窒息の手（mv::dead）は、選べる手から外す。ただし、相手が先に（同じフレームに）窒息し得る時は外さず、Duel を進めて
//     確かめる（tree::sureLosses）。
// 根：相手の組が空中なら、置き先を消して「操作中」に戻し、相手の節（その組が出た瞬間の View）の統計で毎回引き直す。
//     木が slack で読む時（実機と対戦の席）は、置ける置き先を全部候補に残し、今までのどの組よりも遅くないと打てない物の割合だけを下げる（rivalPrior）。
//     席の組がまだ出ていない World（置いた直後・連鎖中）も think へ渡せる。その時は進めてから選び始める。
//
// 何本かで読む時（SearchParams::threads が2以上。実機だけ）：持ち主1本と手伝いが、同じ木に「降りる → 葉を評価 → 戻す」を別々にくり返す。
//   - 1本ごとに Impl を1つ持つ（道・葉・特徴・数え物は自分の物）。共有するのは、表（tree::Table）と持ち主の根だけ。
//   - 節に触る時は、その組の錠（tree::Hold）を持つ。節の中からあふれた手の数の箱（tree::Kept）も、同じ錠の中だけで触る。錠は同時に1つだけ持ち、評価や盤を進める間は持たない。
//   - 引いた節は、錠を放すと捨てられ得る。使う時に鍵を見直し、違えば試行を戻してやり直す（道の節は pins が守る）。
//   - ほかの1本が評価中の節に着いたら、試行を戻し、どれか1試行が終わるのを待って、同じ番号でやり直す。
//   - 止める時（halt）は、出ている試行を全部戻し終える。始めの合図で起きるのが間に合わなかった手伝いは待たず、止めた後は入れない（Team::gate）。根を替える仕事（prepare・leave・clear）は、必ず止めてから始める。
#include "net/crew.h"
#include "net/leaf_pool.h"
#include "net/style.h"
#include "net/thread.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstdint>
#include <exception>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace juraic::net {

namespace tree {

// 本線の個数を、先に撃った側の勝ちやすさに直す（対局の表：900個 0.63、1,200個 0.81、1,430個 0.95。間は直線）。
// 900個未満は、早く撃つ得が無いので低く取る（0個で0、600個で0.25）。1,430個より上は、少しだけ増やす（同点を大きい方へ）。
inline double winChance(double amount) {
    static constexpr double AT[][2] = {{0, 0}, {600, 0.25}, {900, 0.63}, {1200, 0.81}, {1430, 0.95}, {2500, 1.0}};
    for (size_t k = 1; k < std::size(AT); ++k)
        if (amount < AT[k][0]) return AT[k - 1][1] + (AT[k][1] - AT[k - 1][1]) * (amount - AT[k - 1][0]) / (AT[k][0] - AT[k - 1][0]);
    return 1.0;
}

// 根の方策に、外から候補を混ぜる口（net/beam.h）。
struct Guide {
    virtual ~Guide() = default;
    // v：手番の席の局面、open：選べる手。g に候補の割合（open の中で和が1）を入れ、混ぜる割合（0：混ぜない）を返す。
    virtual float mix(const View& v, uint32_t open, float (&g)[PLACEMENTS]) = 0;
    // 直前の mix の答えが、まだ出来ていない（木は、試行の束の切れ目でもう一度 mix を呼ぶ）。
    virtual bool late() const { return false; }
    // 直前の mix の後に、待っていた答えか、もっと良い答えが出来た（木は、試行の束の切れ目でもう一度 mix を呼ぶ）。答えを渡した後も続く読みは、busy には
    // 数えない。
    virtual bool fresher() const { return false; }
    // 木が休む（次の根が来るまで mix を呼ばない）。
    virtual void rest() {}
    // 木が、mix を呼んだ根を離れた（その答えは、もう待たない。次の根が手番の席の組を持っていなければ、mix は呼ばれない）。
    virtual void leave() {}
    virtual void generation(uint32_t) {}
    // 裏のスレッドで読んでいる（ほかのスレッドから聞いてよい）。何本かで読む木は、その間は手伝いを1本休ませて、合わせた本数を保つ。
    virtual bool busy() const { return false; }
    // 直前の mix の一番の手の見込み：本線の勝ちやすさ（winChance）の、列の平均。静かな時だけ（ほかは0）。
    virtual float promise() const { return 0; }
    // 直前の mix（返し）で、手ごとに、向かって来る量を上回って返せる見込み（0〜1。無ければ空）。
    virtual const float* over() const { return nullptr; }
    // 次の自分の組が出た時の見込みの姿。先に読み始められる物だけが使う。
    virtual void early(const View& v) { (void)v; }
    // 静かな時の候補（大きく組む手）を出してよいか。札の機能を使う時は、組む札で読む根だけ。相手の連鎖への返しは、札によらずいつも出す。
    bool quietOk = true;
};

// 深い歩き1つ（net/rail.h）：木の道の先を、評価の節で止めずに進める。
struct Walk {
    World w;
    int bits = 0;               // いま組が出ている席
    int future = 0, aim = 0;    // どの未来の、どのねらいの道筋か
    double value = 0;           // 答え：根の席から見た値
    int plies = 0, given = -1, replies = 0, end = 0, shot = 0; // （歩く側の作業用。shot：本線の個数）
    bool fired = false, loud = false, done = false, replying = false, held = false;
    double floor = -1;          // 攻められた所・撃つ直前の、その場の値（撃たずにいる値。先の値と、良い方を取る）
};
// 道筋（net/rail.h）：根の自席の盤から、木と同じ未来で前もって探した置き方の列。
struct Rail {
    virtual ~Rail() = default;
    float mix = 0, walk = 0; // 節の方策に混ぜる割合、深い歩きにする試行の割合
    int futures = 0;         // 道筋を持つ未来の数（木の未来の先頭から）
    int judge = 0;           // 判じ：根で深い値を比べる手の数（0：しない）
    float margin = 0, drop = 0.1f; // 深い値が木の値をどれだけ上回れば移るか、木の値がどれだけ低い手まで移るか
    uint64_t epoch = 0;      // plan が道筋を作り直した回数
    float promise = 0;       // 直前の advise の一番の手の見込み（Guide::promise と同じ）
    virtual void clear() = 0;
    virtual void plan(const World& base, const View& v, const uint64_t* hidden, int futures) = 0;
    virtual float rootShare() const = 0;
    virtual bool advise(const View& v, uint32_t open, float (&g)[PLACEMENTS]) = 0;
    // その未来の道筋での次の手（−1：道筋に無い）。fire：本線を撃つ手。
    virtual int next(const World& w, int seat, int future, int aim, bool& fire) = 0;
    virtual bool ends(int future, int id) const = 0;
    virtual int pickAim(uint64_t number) = 0;
    virtual void run(std::vector<Walk>& walks, int seat, Evaluator& evaluator, Decision& count) = 0;
    virtual void judged(double tree, double deep, bool moved) = 0; // 数えるだけ
    std::vector<int> aims;   // 判じで試すねらい
};

// 口（SearchParams）に無い設定。Search を作る時に、そのスレッドの値を読む。
// 見えない間（3組目を10種に当てて読んだ間）の、手ごとの訪問・値（根の平均との差＋0.5）・値の散らばり。3組目が見えた根で、木が自分で集める。
struct Lent {
    float visits[PLACEMENTS]{}, q[PLACEMENTS]{}, var[PLACEMENTS]{};
};
struct Extra {
    // 木の中でも、窓に入る時刻に次の組を見せる（showWindow と同じ時刻。中身は引いた組）。学習の行と同じ見え方になる。
    // 偽：見えていない組は、手に出た時に初めて見える（木の深い所で、学習の行に無い「次の組が空」の入力になる）。
    bool window = true;
    // 相手の組が空中の節（互いの置き先を知らずに選ぶ節）で、方策の項に掛ける揺れ：1 ± shake の一様。
    // 0 だと、両席が足並みをそろえて同じ順に手を試し、組み合わせの一部だけを見て値が決まる（鏡の局面では全部の手が0.5になる）。
    float shake = 0.5f;
    // 必ず負ける手（tree::sureLosses）を、評価の時に外す。偽：外さずに、Duel を進めた結果だけで見分ける（試験用）。
    bool trustDead = true;
    // ---- 試しの設定（既定のままなら、足す前と同じ動き）----
    float temp = 1.0f;  // 方策の温度（ロジットを割る）
    // 静かな節（お互いに向かう物が無く、相手が連鎖中でない。普段の札だけ）の補正。自分どうしの対局では、両方がちぎって遅くなっても
    // 勝敗に損が出ないので、学習を重ねるほど手の口が平らになり、ちぎりの値が甘くなる。その分を戻す。
    float calmTemp = 1.0f; // qtemp：静かな節の方策の温度（temp に掛ける）
    float calmCost = 0;    // qcost：静かな節で、ちぎる手（2つの段が違う横の置き方）の値から引く量（選ぶ時だけ。戻す値は変えない）
    float eye = 0;      // 火力の目：根の席の静かな節（お互いに向かう物が無く、相手が連鎖中でない）で、方策に「組む手」（Eval::build）を混ぜる割合。口の無い重みでは効かない
    int draws = 0;      // 1回の決定で引く見えない物を何通りに限るか（0：毎回引き直す）
    bool keep = false;  // draws の引き方を、決定ごとに替えず局の間ずっと同じにする（考え続けた分と、前の決定の木が、そのまま使える）
    // 見えていない最初の組を、試行の通し番号を（色数の二乗）で割った余りの組み合わせに固定する（4色なら16通りを順に）。
    // 手番の席の「3組目」まで見えている根では何もしない。その先の見えない物は draws／keep の決まりのまま。
    //   1：いつも。並び違い（赤青と青赤）は別の物。
    //   2：手番の席の組がまだ出ていない根（先に読む時）だけ。3組目が見えていれば、その次の組。手に来る前の組は、並び違いを同じ節にまとめる
    //      （本当の組が見えた時、先に読んだ分の 2/16〔ぞろ目は 1/16〕が、どの組でも必ず残る）。16通りと draws の組み合わせは全部を順に回る。
    int fan = 0;
    // 実機だけ：相手の固定や自分の固定の後も、前の根の木が続きとして使えるようにする（0：しない）。鍵が細かいずれを見ず（viewKey の slack）、
    // 相手の組は実機の相手と同じに、確かめの少し前まで手元に見えている（env::heldWay）。固定がこちらに届くのは、数フレーム遅れる事がある（place）。
    int slack = 0;
    // fan=2 の時だけ：3組目が見えた根で、見えない間に読んだ10種の節の平均を使う。lend：根の手の割合に混ぜる強さ（0：切）。
    // lendCap：最後の手選びで、その平均の値を、見えた後の訪問の多くても何回分に数えるか。
    float lend = 0, lendCap = 200;
    const Lent* lent = nullptr; // （木が入れる。外からは入れない）
    int final = 0;      // 0 訪問の最多、1 Q の下限（訪問が最多の1割以上の中）、2 Q の最大（同じ）、3 混ぜた手に甘い1（下の ease・bonus）
    float lcb = 1.96f;  // final=1・3 の幅
    // final=3：final=1 と同じ選び方で、外から混ぜた手（guide・道筋）だけ、下限の割り引きを弱めて、値に上乗せを足す。
    // 重み lift は、混ぜた候補の一番の手で1、ほかは混ぜた割合に比例。混ぜていない根では final=1 と同じ手になる。
    float ease = 1.0f, bonus = 0.01f; // 割り引きを弱める割合（1：混ぜた一番の手には付けない）、値の上乗せ
    // 上乗せの追加：big ×（混ぜた候補の見込み − 0.5。下限0）。ネットは、大きい本線を持って待つ静かな盤を低く見るので、その分を戻す。
    float big = 0;
    float back = -1; // 返しの候補（見込みの無い、静かでない時の混ぜ物）の上乗せ。負：bonus と同じ
    float over = 0;     // fover：返しで、値に足す「上回って返せる見込み」の重み（根の試行の配り方と、final=1〜3 の答え選びに）
    float shrink = 0;   // 未訪問でない手の Q を、親の値へ寄せる重み（訪問 shrink 回分）
    std::shared_ptr<Guide> guide; // 根の方策に混ぜる候補（空：混ぜない）
    bool fullCrew = false; // guide が裏で読んでいる間も、木の手伝いを休ませない（コアが余る時だけ）
    std::function<std::shared_ptr<Rail>()> makeRail; // 道筋の作り手（空：使わない）。Search ごとに1つ作る。draws と keep=1 が要る
    std::shared_ptr<Rail> rail;                      // （Search が makeRail で作った物。外からは入れない）
    // ---- 時間 ----
    double deadline = 0; // 1回の decide の締め切り（ミリ秒。0：無し）。次の束が間に合いそうにない所で試行を止める（think には効かない）
    // ---- 早撃ちの相手（early=0 なら何もしない）----
    float early = 0;    // 撃つ手（作るおじゃま6個以上）の方策の口に足す量（木の全部の節。負なら撃つのを嫌う）
    float lean = 0.03f; // 決めた手が撃たない手（負なら撃つ手）の時、値の差がこの値までなら替える
};
inline thread_local Extra extra;

// 節の、手ごとの数のほかの物。
struct Head {
    enum State : uint8_t { Waiting, Ready };
    Key key;
    int32_t pins = 0;    // いまの周の道・根で使っている数。0でない間は捨てない
    uint32_t legal = 0, dead = 0, open = 0; // open：選べる手（確定の窒息と、ぞろ目の写しを除いた物）
    uint32_t slow = 0;   // 静かな節の、ちぎる手（Extra::calmCost を引く手。補正が切なら0）
    uint32_t board = WaysHere::NOWHERE; // 手番の席の盤の、道の表の中の番号（手を置く時刻を引くたびに、盤から数え直さない）
    double sum = 0;      // 戻した値の和
    float value = 0;     // 評価器の値
    int32_t visits = 0;  // 戻した回数
    uint32_t tried = 0;  // 1度でも選んだ手
    State state = Waiting;
    bool lost = false;   // 選べる手が無い（全部が確定の窒息）
    bool twins = false;  // 手の組がぞろ目（twinOf の2つは同じ盤になる）
    bool grouped = false; // The current occupant has been tracked as an own root.
    float prior[PLACEMENTS]{};
    double mean() const { return (double(value) + sum) / (1.0 + visits); }
};
// 手ごとの数を、手の番号で引ける形（表から写して、答えを読むのに使う）。
struct Node : Head {
    int32_t n[PLACEMENTS]{};
    int32_t loss[PLACEMENTS]{}; // 仮の負け
    double w[PLACEMENTS]{}, w2[PLACEMENTS]{};
};
// 1つの手の数。
struct Tally {
    double w = 0, w2 = 0;
    int32_t n = 0, loss = 0;
};
// 表に置く形。多くの節は少しの手しか選ばないので、選んだ手の数だけを、番号の順に詰めて持つ。FEW 手までは節の中、超えたら全部を別の箱に置く。
struct alignas(64) Kept : Head {
    static constexpr int FEW = 4;
    const Tally* tallies() const { return many ? many.get() : few; } // 選んだ手（tried）の、番号の順
    // 手 id の数。無ければ0で作る（箱が取れない時は例外。その時も、節は前のまま）。
    Tally& of(int id) {
        const int at = std::popcount(tried & ((1u << id) - 1)), count = std::popcount(tried);
        if (!(tried >> id & 1)) {
            if (count == FEW) {
                auto box = std::make_unique<Tally[]>(PLACEMENTS);
                std::copy_n(few, FEW, box.get()), many = std::move(box);
            }
            Tally* const t = many ? many.get() : few;
            std::move_backward(t + at, t + count, t + count + 1);
            t[at] = Tally{}, tried |= 1u << id;
        }
        return (many ? many.get() : few)[at];
    }
    Node whole() const {
        Node n;
        static_cast<Head&>(n) = *this;
        const Tally* t = tallies();
        for (uint32_t left = tried; left; left &= left - 1, ++t) {
            const int id = std::countr_zero(left);
            n.n[id] = t->n, n.loss[id] = t->loss, n.w[id] = t->w, n.w2[id] = t->w2;
        }
        return n;
    }

private:
    friend class Table;
    Tally few[FEW];
    std::unique_ptr<Tally[]> many;
};
static_assert(sizeof(Kept) == 256);

// ぞろ目で同じ盤になる、もう1つの置き方（上⇔下、右⇔左）。
constexpr int twinOf(int id) { return id < 6 ? id + 11 : id < 11 ? id + 11 : id < 17 ? id - 11 : id - 11; }
static_assert(twinOf(0) == 11 && twinOf(6) == 17 && twinOf(10) == 21 && twinOf(16) == 5 && twinOf(17) == 6);

// 決まった大きさの表。鍵の下位で8個ずつの組を選び、その中で、空き → 世代の古い物 → 訪問の少ない物 の順に使う。
class Table {
public:
    static constexpr int WAYS = 8;
    void resize(int bits) {
        const size_t count = size_t(1) << std::clamp(bits, 3, 24);
        auto next = std::make_unique<Set[]>(count / WAYS);
        nodes = std::vector<Kept>(count);
        sets = std::move(next);
        now = floor = 1;
    }
    void clear() {
        floor = ++now;
        for (size_t i = 0; i < nodes.size() / WAYS; ++i) // （箱を返す。ほかの節は、次に使う時に空にする）
            for (unsigned left = std::exchange(sets[i].boxed, uint8_t(0)); left; left &= left - 1) nodes[i * WAYS + size_t(std::countr_zero(left))] = Kept{};
    }
    void nextGeneration() { ++now; }
    Kept& operator[](int i) { return nodes[size_t(i)]; }
    int size() const { return int(nodes.size()); }
    uint32_t stampAt(int i) const { return sets[size_t(i) / WAYS].stamp[i % WAYS]; }
    bool live(int i) const { return stampAt(i) >= floor; } // clear の後に作った節
    bool boxed(int i) const { return nodes[size_t(i)].many != nullptr; }
    bool marked(int i) const { return sets[size_t(i) / WAYS].boxed >> i % WAYS & 1; }
    // 節 i の、手 id の数（Kept::of）。
    Tally& of(int i, int id) {
        Tally& t = nodes[size_t(i)].of(id);
        if (boxed(i)) sets[size_t(i) / WAYS].boxed |= uint8_t(1 << i % WAYS);
        return t;
    }
    int find(const Key& key) {
        const size_t base = size_t(key.a) & (nodes.size() - 1) & ~size_t(WAYS - 1);
        Set& set = sets[base / WAYS];
        for (int k = 0; k < WAYS; ++k)
            if (set.stamp[k] >= floor && set.tag[k] == tagOf(key) && nodes[base + size_t(k)].key == key) return set.stamp[k] = now, int(base) + k;
        return -1;
    }
    // 新しい節の場所（−1：その組が全部使用中）。
    int make(const Key& key) {
        const size_t base = size_t(key.a) & (nodes.size() - 1) & ~size_t(WAYS - 1);
        Set& set = sets[base / WAYS];
        const Kept* const n = &nodes[base];
        int at = -1;
        for (int k = 0; k < WAYS && at < 0; ++k)
            if (set.stamp[k] < floor) at = k;
        if (at < 0)
            for (int k = 0; k < WAYS; ++k) {
                if (at >= 0 && set.stamp[k] > set.stamp[at]) continue; // （節の中は、要る時だけ見る）
                if (!n[k].pins && (at < 0 || set.stamp[k] < set.stamp[at] || n[k].visits < n[at].visits)) at = k;
            }
        if (at < 0) return -1;
        set.stamp[at] = now, set.tag[at] = tagOf(key), set.boxed &= uint8_t(~(1 << at));
        nodes[base + size_t(at)] = Kept{}, nodes[base + size_t(at)].key = key;
        return int(base) + at;
    }
    void drop(int i) {
        Set& set = sets[size_t(i) / WAYS];
        nodes[size_t(i)] = Kept{}, set.stamp[i % WAYS] = 0, set.boxed &= uint8_t(~(1 << i % WAYS));
    }

    bool shared = false; // 何本かで読んでいる（替えるのは、持ち主が、手伝いの止まっている時だけ）

private:
    friend class Hold;
    // 組ごとの錠と、節を引く時に見る物。1つのキャッシュ行に収め、ほとんどの外れは、節の中を見ずに分かる。
    struct alignas(64) Set {
        crew::Latch latch;
        uint32_t stamp[WAYS]{}; // 節が最後に通った世代。0：空き
        uint16_t tag[WAYS]{};   // 鍵の一部（組を選ぶのに使わない所）
        uint8_t boxed = 0;      // 箱を持つ節（消す時に、節の中を見ずに済ませる）
    };
    static_assert(sizeof(Set) == 64);
    static uint16_t tagOf(const Key& key) { return uint16_t(key.b); }
    std::vector<Kept> nodes;
    std::unique_ptr<Set[]> sets;
    uint32_t now = 1, floor = 1;
};

// 節（または、鍵の入る組）の錠。1本で読む時と、節の無い時（−1）は何もしない。
class Hold {
public:
    Hold(Table& t, int node) : table(t), latch(t.shared && node >= 0 ? &t.sets[size_t(node) / Table::WAYS].latch : nullptr) { if (latch) latch->lock(); }
    Hold(Table& t, const Key& key) : Hold(t, int(size_t(key.a) & (t.nodes.size() - 1))) {}
    ~Hold() { release(); }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
    void release() {
        if (latch) latch->unlock();
        latch = nullptr;
    }
    void move(int node) { // 放してから、別の節の錠を取る
        release();
        if (table.shared) latch = &table.sets[size_t(node) / Table::WAYS].latch, latch->lock();
    }

private:
    Table& table;
    crew::Latch* latch;
};

// 相手が、これから動かせる組を全部3列目へ積んだ時に窒息する、一番早いフレーム（limit までに窒息しなければ limit + 1）。
// 縦に積む（1組で2段）。残りが奇数の段なら、どれか1組を、3列目に片方だけが乗る横の置き方にしても、組の数は同じ：何組目を横にするかと、左右の
// どちらへ出すかの全部を数えて、一番早い物を取る。
// 消えない組で数えるので、相手へ向かうおじゃまが無ければ、本当の組ではこれより早くならない。こちらは新しい手を打たない。
inline int64_t stacksOut(const View& v, int64_t limit) {
    struct Line { // 積み方の1つ
        ai::Duel d;
        int64_t held;  // いま空中の組が、最後に手元に見えていたフレーム
        int64_t ahead; // 相手が d より何フレーム先まで進んでいる事があり得るか：次の組が出る時刻の幅（v.loose）と、確かめがもう過ぎている分（v.behind の根）
    };
    // 同じ盤になる2つの向き：縦、左の列へ出る横、右の列へ出る横
    static constexpr int ON[3][2] = {{DEATH_X, DEATH_X + 11}, {DEATH_X + 5, DEATH_X + 16}, {DEATH_X + 6, DEATH_X + 17}};
    static_assert(placement(ON[1][0]).childX() == DEATH_X && placement(ON[1][1]).x == DEATH_X && placement(ON[2][0]).x == DEATH_X && placement(ON[2][1]).childX() == DEATH_X);
    int64_t soonest = limit + 1;
    const auto stack = [&](const auto& self, Line l) -> void {
        ai::DuelPlayer& p = l.d.player[1 - v.seat];
        // （今までの一番より早くならない所で、やめる）
        while (l.d.state == RoundState::Playing && l.d.frame <= std::min(limit, soonest - 1 + l.ahead)) {
            if (p.phase == ai::DuelPhase::Control) {
                if (l.ahead) p.spawnFrame -= std::exchange(l.ahead, 0), l.held = std::min(l.held, p.spawnFrame);
                int h[W], id[3] = {-1, -1, -1}, count = 0;
                p.field.heights(h);
                Way way[3];
                const int left = DEATH_Y + 1 - h[DEATH_X];
                for (int n = 0; n < (left % 2 ? 3 : 1); ++n, count += id[count] >= 0)
                    for (const int k : ON[n]) {
                        const Way road = seatWay(p.field, k, *v.setup, 1 - v.seat);
                        const Way w = env::airWay(v.held, 1 - v.seat, road, p.spawnFrame, l.held);
                        if (w.check > 0 && (id[count] < 0 || w.check < way[count].check)) way[count] = w, id[count] = k;
                    }
                if (!count) return;
                const auto put = [&](Line& to, int n) {
                    ai::DuelPlayer& q = to.d.player[1 - v.seat];
                    feat::putPair(to.d, 1 - v.seat, id[n], Pair{GARBAGE, GARBAGE}, way[n]), to.held = q.spawnFrame;
                    if (const int64_t gone = to.d.frame - q.at; gone > 0) { // （過ぎている分だけ、次の組も早く出る）
                        to.d.run(to.d.frame + 1);
                        if (q.phase == ai::DuelPhase::Spawn) {
                            const int64_t back = std::min(gone, q.at - to.d.frame);
                            q.at -= back, to.ahead = gone - back;
                        }
                    }
                };
                int first = 0; // 一番早く終わる置き方から先に見る
                for (int n = 1; n < count; ++n)
                    if (way[n].check < way[first].check) first = n;
                // （残りが1段なら、どれも最後の組：おじゃまが降らなければ、一番早い物だけでよい）
                if (count > 1 && (left > 1 || p.incoming.total() > 0)) {
                    const Line here = l;
                    put(l, first), self(self, l);
                    for (int n = 0; n < count; ++n)
                        if (n != first) l = here, put(l, n), self(self, l);
                    return;
                }
                put(l, first);
                continue;
            }
            l.d.run(limit + 1);
        }
        if (l.d.state != RoundState::Playing) soonest = std::min(soonest, l.d.frame - 1 - l.ahead);
    };
    stack(stack, Line{v.pub, v.held >= 0 ? v.S - v.behind : v.pub.frame - 1, v.loose});
    return soonest;
}

// 確定の窒息（mv::dead）の手のうち、必ず負けるので選べる手から外す物。相手が先に（同じフレームに）窒息し得る手は入れない：
//   - 相手へ向かう物が残る時（side::total か mv::sent が0でない）
//   - こちらが窒息するフレームまでに、相手が自分の組を積むだけで窒息できる時
inline uint32_t sureLosses(const View& v, const Feat& f) {
    if (f.side[1][side::total] > 0) return 0;
    uint32_t sure = 0;
    int last = 0; // こちらの窒息のフレーム（S からの差。mv::nextT2・nextT3）の一番遅い物
    for (int id = 0; id < PLACEMENTS; ++id)
        if ((f.legal >> id & 1) && f.move[id][mv::dead] && f.move[id][mv::sent] <= 0) sure |= 1u << id, last = std::max<int>(last, f.move[id][mv::nextT3]);
    if (!sure) return 0;
    // 1〜5個だけが降る手は、降る列で窒息が遅れる事がある：列による違いの最大だけ、相手の方を早く見る。
    // 組を置いた後に14段目まで詰まった列があれば、そこへ向かう1個は落ちない（1フレームで済む）ので、違いはその分だけ大きい。
    static const int8_t ROW = feat::GAR(W);
    const auto& cell = v.pub.timing->garbageCell;
    const auto [low, high] = std::minmax_element(&cell[0][0], &cell[0][0] + 14 * W);
    const int least = v.pub.timing->emptyDrop[1], spread = *high - std::min<int>(*low, least);
    const auto margin = [&](int id) {
        GameField g = v.pub.player[v.seat].field;
        place(g, placement(id), v.band[0]);
        return std::any_of(g.row14.begin(), g.row14.end(), [](Cell c) { return c != EMPTY; }) ? spread : *high - *low;
    };
    const bool known = v.knownOrder && v.order;
    const int64_t limit = last >= 127 ? feat::FOREVER : (last + 1) * 600 / RAW_ONE + 1 + (known ? 0 : spread), rival = stacksOut(v, v.S + limit) - v.S;
    for (uint32_t left = sure; left; left &= left - 1) {
        const int id = std::countr_zero(left);
        const int8_t* m = f.move[id];
        const int64_t first = rival - (!known && m[mv::drop] > 0 && m[mv::drop] < ROW ? margin(id) : 0);
        // （特徴と同じ目盛りで比べる。目盛りが切れて見分けられない時は外さない）
        if (!(m[mv::nextT2] < feat::T2(first) || m[mv::nextT3] < feat::T3(first))) sure &= ~(1u << id);
    }
    return sure;
}

// 評価の答えから、選べる手と方策を作る。sure：選べる手から外す手（sureLosses）。戻り値：外した手の数。
inline int expand(Head& n, const Feat& f, const Eval& e, uint32_t sure, float temp = 1.0f, float eye = 0.0f, float calmTemp = 1.0f, bool calmCost = false) {
    if ((calmTemp != 1.0f || calmCost) && !f.side[0][side::total] && !f.side[1][side::total] && !f.glob[glob::opChain] && !f.glob[glob::gap]) {
        temp *= calmTemp;
        for (int id = 0; calmCost && id < PLACEMENTS; ++id) // 欄 cell：軸の段・軸の列・子の段・子の列
            if ((f.legal >> id & 1) && f.cell[id][1] != f.cell[id][3] && f.cell[id][0] != f.cell[id][2]) n.slow |= 1u << id;
    }
    if (!(e.value >= 0.0f && e.value <= 1.0f)) throw std::runtime_error("木：評価器の値が0〜1の外");
    n.value = e.value;
    n.legal = f.legal;
    n.twins = f.band[0][0] == f.band[0][1];
    for (int id = 0; id < PLACEMENTS; ++id)
        if ((n.legal >> id & 1) && f.move[id][mv::dead]) n.dead |= 1u << id;
    n.open = n.legal & ~sure;
    n.lost = !n.open;
    // （全部が確定の窒息の時も、答えを出せるように方策は作る）
    uint32_t use = n.open ? n.open : n.legal;
    float top = -INFINITY;
    for (int id = 0; id < PLACEMENTS; ++id) {
        if (!(use >> id & 1)) continue;
        if (!std::isfinite(e.logit[id])) throw std::runtime_error("木：評価器の方策が数でない");
        top = std::max(top, e.logit[id]);
    }
    double total = 0, p[PLACEMENTS]{};
    for (int id = 0; id < PLACEMENTS; ++id)
        if (use >> id & 1) total += p[id] = std::exp((double(e.logit[id]) - top) / temp);
    if (eye > 0 && e.eye && !f.side[0][side::total] && !f.side[1][side::total] && !f.glob[glob::opChain]) {
        double high = -INFINITY, sum = 0, g[PLACEMENTS]{};
        for (int id = 0; id < PLACEMENTS; ++id)
            if (use >> id & 1) high = std::max(high, double(e.build[id]));
        for (int id = 0; id < PLACEMENTS; ++id)
            if (use >> id & 1) sum += g[id] = std::exp(double(e.build[id]) - high);
        if (!std::isfinite(sum)) throw std::runtime_error("木：評価器の「組む手」が数でない");
        for (int id = 0; id < PLACEMENTS; ++id) p[id] = (1 - double(eye)) * p[id] / total + double(eye) * g[id] / sum;
        total = 1;
    }
    // ぞろ目：同じ盤になる2つは、早く終わる方（確かめ、固定の順。同じなら番号の小さい方）だけを残し、方策の和を付ける
    // （学習は2つの和だけを合わせるので、2つの間の配り方に意味は無い）。
    if (n.twins)
        for (int id = 0; id < 11; ++id) {
            const int other = twinOf(id);
            if (!(use >> id & 1) || !(use >> other & 1)) continue;
            const int8_t *a = f.move[id], *b = f.move[other];
            const bool second = b[mv::check] < a[mv::check] || (b[mv::check] == a[mv::check] && b[mv::lock] < a[mv::lock]);
            const int keep = second ? other : id, drop = second ? id : other;
            p[keep] += p[drop], p[drop] = 0, use &= ~(1u << drop);
        }
    if (n.open) n.open = use;
    for (int id = 0; id < PLACEMENTS; ++id) n.prior[id] = use >> id & 1 ? float(p[id] / total) : 0.0f;
    n.state = Head::Ready;
    return std::popcount(sure);
}

// Q + c·P·√N/(1+n)。N は、この節の訪問（最初の評価を1と数える）。未訪問の Q は 親の値 − firstPlay·√(訪問済みの方策の和)。
// shake：方策の項の揺れの幅（0：揺らさない）。draw は揺れを引く状態（手ごとの揺れは、選べる手の、番号の順で何番目かで決まる）。
// 同じ値なら、方策の大きい手、それも同じなら番号の小さい手。
inline int select(const Kept& n, uint32_t mask, const float* prior, float c, float firstPlay, float shake = 0, uint64_t draw = 0, float shrink = 0, const float* over = nullptr, float push = 0, float calmCost = 0) {
    if (std::has_single_bit(mask)) return std::countr_zero(mask);
    int visits = 1;
    double seen = 0;
    const Tally* t = n.tallies();
    for (uint32_t left = n.tried; left; left &= left - 1, ++t)
        if (const int id = std::countr_zero(left); mask >> id & 1)
            if (const int k = t->n + t->loss) visits += k, seen += prior[id];
    const double mean = n.mean(), root = std::sqrt(double(visits)), fresh = mean - firstPlay * std::sqrt(seen), widest = 1.0 + shake;
    int best = -1;
    double high = -INFINITY;
    const auto look = [&](int id, double q, double part) { // part：方策の項
        const double plus = over ? push * over[id] : 0.0f, less = n.slow >> id & 1 ? calmCost : 0.0f;
        if (shake > 0) {
            if (q + part * widest + plus - less < high) return; // （揺れの最大でも、今の1番に届かない）
            uint64_t at = draw + uint64_t(std::popcount(mask & ((1u << id) - 1))) * 0x9E3779B97F4A7C15ull; // （splitmix64 を1回引くごとに進む量）
            part *= 1.0 + shake * (double(splitmix64(at) >> 11) / 4503599627370496.0 - 1.0);
        }
        const double score = q + part + plus - less;
        if (best < 0 || score > high || (score == high && (prior[id] > prior[best] || (prior[id] == prior[best] && id < best)))) high = score, best = id;
    };
    // 1度でも選んだ手から見る（1番はたいていこの中にあり、残りの手を早く飛ばせる）
    t = n.tallies();
    for (uint32_t left = n.tried; left; left &= left - 1, ++t) {
        const int id = std::countr_zero(left), k = t->n + t->loss;
        if (mask >> id & 1) look(id, k ? (t->w + shrink * mean) / (k + shrink) : fresh, c * prior[id] * root / (1 + k));
    }
    for (uint32_t left = mask & ~n.tried; left; left &= left - 1) {
        const int id = std::countr_zero(left);
        look(id, fresh, c * prior[id] * root);
    }
    return best;
}

// 同時に出た節の値を、根の席 seat から見た1つの値にする。負けが決まった席（選べる手が無い）がある時は、その席の負けだけで
// 決める（両席なら引き分け）。無ければ、出た席の値の平均。value はその席から見た値。
inline double joint(int bits, int seat, const bool (&lost)[2], const double (&value)[2]) {
    const bool decided = ((bits & 1) && lost[0]) || ((bits & 2) && lost[1]);
    double x = 0;
    int sides = 0;
    for (int s = 0; s < 2; ++s) {
        if (!(bits >> s & 1) || (decided && !lost[s])) continue;
        const double v = decided ? 0.0 : value[s];
        x += s == seat ? v : 1.0 - v, ++sides;
    }
    return x / sides;
}

// 窓に入った組を、引いた組で見せる（Extra::window の時だけ）。
inline void showDrawn(World& w) {
    for (const int seen = windowKnown(w.d); w.known < seen; ++w.known)
        env::Drawn::add(w.d, w.known, env::guessPair(w, w.known));
}

// 形 alpha の対称なディリクレ（自己対戦の根の乱れ）。
inline double uniform(Rng& rng) { return (double(rng.next() >> 11) + 0.5) / 9007199254740992.0; }
inline double gammaDraw(double alpha, Rng& rng) {
    if (alpha < 1.0) return gammaDraw(alpha + 1.0, rng) * std::pow(uniform(rng), 1.0 / alpha);
    const double d = alpha - 1.0 / 3.0, c = 1.0 / std::sqrt(9.0 * d);
    for (;;) {
        const double x = std::sqrt(-2.0 * std::log(uniform(rng))) * std::cos(6.283185307179586 * uniform(rng)), v = 1.0 + c * x;
        if (v <= 0) continue;
        const double cube = v * v * v;
        if (std::log(uniform(rng)) < 0.5 * x * x + d - d * cube + d * std::log(cube)) return d * cube;
    }
}

} // namespace tree

namespace tree {
constexpr int8_t FIRE = 31; // mv::made：作るおじゃま6個以上
inline bool fires(const Feat& f, int id) { return f.move[id][mv::made] >= FIRE; }

// 撃つ手の方策の口に足す評価器（Extra::early）。
struct Tilted : Evaluator, crew::Sharing {
    Evaluator& net;
    float tilt;
    Tilted(Evaluator& net, float tilt) : net(net), tilt(tilt) {}
    void share(int threads) override {
        if (auto* e = dynamic_cast<crew::Sharing*>(&net)) e->share(threads);
    }
    void eval(const Feat* in, int n, Eval* out) override {
        net.eval(in, n, out);
        for (int i = 0; i < n; ++i)
            for (int id = 0; id < PLACEMENTS; ++id)
                if (fires(in[i], id)) out[i].logit[id] += tilt;
    }
    const char* name() const override { return net.name(); }
    bool fatalOrder() const override { return net.fatalOrder(); }
};

// 値の差が lean までなら、撃つ手（early が偽なら撃たない手）の中で訪問が一番多い物に替える。
inline int swayed(const Decision& d, const Feat& f, bool early, double lean) {
    if (d.id < 0 || fires(f, d.id) == early) return d.id;
    int64_t total = 0;
    for (const MoveStat& m : d.move) total += m.visits;
    int best = -1;
    for (int id = 0; id < PLACEMENTS; ++id)
        if (const MoveStat& m = d.move[id]; fires(f, id) == early && m.visits * 25 >= total && m.visits > 0 && !m.dead && (best < 0 || m.visits > d.move[best].visits)) best = id;
    return best >= 0 && d.move[best].q >= d.move[d.id].q - lean ? best : d.id;
}
} // namespace tree

struct Search::Impl {
    using Node = tree::Node;
    struct Step {
        int node, move, seat;
        uint32_t revision;
    };
    struct Leaf {
        size_t from, to;       // steps の範囲
        int node[2] = {-1, -1}; // 評価を待つ節（−1：表に置けなかった、または評価しない席）
        int feat[2] = {-1, -1}; // feats の番号
        double ready[2]{};     // 評価しない席の値（節が既にある）
        bool lost[2]{};        // 評価しない席の、負けが決まった印
        uint32_t sure[2]{};    // 評価する席の、必ず負ける手
        uint32_t board[2]{};   // 評価する席の、盤の番号（tree::Head::board）
        int bits = 0;
    };

    std::unique_ptr<tree::Tilted> tilted; // early が 0 でない時だけ
    Evaluator& evaluator;
    tree::Extra extra;
    Impl* const top;    // 木と根の持ち主（ふつうは自分。手伝いの1本では、頼んだ側）
    tree::Table store;  // （手伝いの物は使わない）
    tree::Table& table; // 持ち主の表
    int tableBits = 0;
    uint64_t turnNo = 0; // 決定の通し番号（draws の時だけ使う）
    uint64_t serial = 0; // clear からの試行の通し番号（見えない物の種）
    Key last;            // 前の根
    bool any = false;

    // いまの根
    World base;
    int seat = 0, rootBits = 0, own = -1, rival = -1;
    tree::Style style;            // 打ち方の札
    uint32_t rivalMask = 0;       // 相手の、まだ固定が見えていないはずの置き先（slack の時は、いつも全部）
    bool rivalDone = false;       // 相手はもう、必ず負ける手にしか届かない（rivalMask は、その手だけ）
    int rivalBehind = 0;          // Root::rivalBehind（slack が0なら0）
    std::optional<World> past;    // Root::past
    std::optional<RivalNow> rivalNow; // Root::rivalNow
    struct Columns {
        Key key{};
        int node = -1;
        int seat = -1, pair = -1;
        int64_t spawn = -1;
        tree::Tally cell[PLACEMENTS][PLACEMENTS]{};
        uint32_t version[PLACEMENTS]{}, accepted[PLACEMENTS]{};
        int64_t check[PLACEMENTS]{};
        uint32_t gone = 0;
        bool started = false;
    };
    std::unique_ptr<Columns> columns;
    bool rivalLate = false;       // どの置き先も、最速ならもう固定が見えているはず（put が「今」の固定にする。試験が読む）
    uint32_t rivalSlow = 0;       // 相手が、今までのどの組よりも遅くないと打てない置き先（slack の時だけ）
    float rivalPrior[PLACEMENTS]{}; // 相手の根の方策：節の方策の、rivalSlow の分を下げた物（節の方は書き換えない）
    float rootPrior[PLACEMENTS]{}, rootLift[PLACEMENTS]{}; // rootLift：混ぜた候補の割合（一番の手で1。混ぜていなければ0）
    std::optional<WaysHere> ways; // いまの規則と時計の、道の表
    std::array<Way, PLACEMENTS> rivalWays{};
    bool haveRivalWays = false;
    Way rivalWay(int id) const {
        if (haveRivalWays) return rivalWays[size_t(id)];
        return seatWay(base.d.player[1 - seat].field, id, *base.setup, 1 - seat);
    }
    uint32_t rootBoard[2]{};      // 根の盤の番号
    View rootView;          // 手番の席の根（guide がある時だけ）
    bool guideLate = false; // 候補をまだ読んでいる
    float rootPromise = 0;  // 混ぜた候補の見込み（Guide::promise）
    float rootOver[PLACEMENTS]{}; // 上回って返せる見込み（Guide::over）
    float rootCalm[PLACEMENTS]{}; // 乱れを足す前の rootPrior

    // いまの周
    std::vector<Step> steps;
    std::vector<Leaf> leaves; // steps は、葉の道を順に並べた物（最後に、降りている途中の道が続く）
    Key met;                  // 直前にぶつかった節の鍵
    size_t settled = 0;       // うち、値を戻し終えた葉の数
    std::vector<Feat> feats;
    std::vector<Eval> evals;
    View views[2];
    Decision count; // 数え物
    // 評価器が葉を分けて計算できる時（LeafPool）：特徴づくりを後に回し、View を控える（later[i] は feats[i] の分）
    LeafPool* pool;
    std::vector<View> later;
    std::vector<uint32_t> laterSure;
    // 道筋（extra.rail がある時だけ）
    static constexpr size_t WALKS = 8; // まとめて歩く数
    struct Railed { // 節ごとの、道筋を混ぜた方策
        Key key;
        uint64_t epoch = 0;
        bool have = false;
        float prior[PLACEMENTS];
    };
    bool railOn = false; // いまの根で使える
    std::vector<Railed> railed;
    std::vector<tree::Walk> walks;        // 歩くのを待つ試行と、その木の中の道（仮の負けは付けたまま）
    std::vector<std::vector<Step>> trails;

    // ---- 何本かで読む ----
    struct Helper {};
    struct Team {
        std::vector<std::unique_ptr<Impl>> lanes; // 手伝いの1本ごとの物
        SearchParams params;                      // ここから下の5つは、全員が止まっている時に持ち主が書く
        int64_t first = 0, limit = 0;             // 最初の試行の番号、いまの根で始めてよい試行の数
        int64_t wanted = 0;                       // いまの根で戻し終えたい試行の数
        bool timed = false, running = false;
        std::chrono::steady_clock::time_point until;
        // （全員が試行ごとに書く数は、読むだけの物と別のキャッシュ行に置く）
        alignas(64) std::atomic<int64_t> claimed{0}; // いまの根で、番号を取った試行
        alignas(64) std::atomic<int64_t> done{0};    // いまの根で、戻し終えた試行
        alignas(64) std::atomic<uint32_t> waiting{0}; // ぶつかって、ほかの1本の終わりを待っている本数
        std::atomic<uint32_t> ticks{0};               // 待っている本がある間、1試行が終わるたびに増える
        alignas(64) std::atomic<uint32_t> go{0}, nudge{0}; // 始めの合図、休んでいる1本を起こす合図
        // 読んでいる手伝いの数と、だれも入れない印（CLOSED。止まっている間）。起きるのが遅れて入れなかった手伝いは、何も持っていないので待たない。
        static constexpr uint32_t CLOSED = 1u << 31;
        std::atomic<uint32_t> gate{CLOSED};
        std::atomic<bool> stop{false}, quit{false}, resting{false};
        std::atomic<bool> lost{false};  // 置き場が取れず、番号を取ったまま休んだ本がある
        std::atomic<bool> hurry{false}; // 急いで止める（根の入れ替えなど）：ぶつかって待っている試行は、やり直さずにやめる
        std::mutex errorLock;
        std::exception_ptr error;
        std::vector<Thread> threads; // （最後に置く）

        Team(Impl& top, int helpers) {
            for (int i = 0; i < helpers; ++i) lanes.push_back(std::make_unique<Impl>(top, Helper{}));
            try {
                for (int i = 0; i < helpers; ++i) threads.emplace_back([this, i] { serve(*lanes[size_t(i)], i == int(lanes.size()) - 1); });
            } catch (...) {
                close();
                throw;
            }
        }
        ~Team() { close(); } // （止まっている時に壊す）
        void close() {
            quit = true;
            signal(go);
            for (Thread& t : threads) t.join();
        }
        static void signal(std::atomic<uint32_t>& a) { a.fetch_add(1, std::memory_order_acq_rel), a.notify_all(); }
        // ぶつかった1本が、待つ前に名乗る。名乗りを見なかった本の終わりは、もう done に出ている（名乗ってから done を読むので、その本が
        // 評価した節も見える）：だから、名乗った後にもう1度節を見て、まだ評価中なら、その終わりは必ず ticks で知らされる。
        struct Waiter {
            Team& team;
            bool on = false;
            void tell() {
                if (std::exchange(on, true)) return;
                team.waiting.fetch_add(1), (void)team.done.load();
            }
            ~Waiter() {
                if (on) team.waiting.fetch_sub(1, std::memory_order_relaxed);
            }
        };
        void fail(std::exception_ptr e) {
            {
                std::lock_guard<std::mutex> g(errorLock);
                if (!error) error = e;
            }
            stop.store(true, std::memory_order_release);
            signal(ticks), signal(nudge);
        }
        bool enter() {
            for (uint32_t n = gate.load(std::memory_order_acquire); !(n & CLOSED);)
                if (gate.compare_exchange_weak(n, n + 1, std::memory_order_acq_rel, std::memory_order_acquire)) return true;
            return false;
        }
        void serve(Impl& lane, bool last) {
#ifdef __ANDROID__
            mobile_cpu::lowerPriority();
            const int helpers = int(lanes.size());
            int index = 0;
            while (index < helpers && lanes[size_t(index)].get() != &lane) ++index;
#endif
            if (const auto& born = lane.top->born) born();
            for (uint32_t seen = 0;;) {
                crew::waitChange(go, seen, 4000);
                seen = go.load(std::memory_order_acquire); // （眠っている間に何回始まっていても、読むのは今の物だけ）
                if (quit) return;
                if (!enter()) continue;
                try {
                    for (bool more = !lane.rests; more; more = lane.turn()) {
#ifdef __ANDROID__
                        if (index >= mobile_cpu::available(helpers)) break;
#endif
                        if (last) giveWay(lane);
                    }
                } catch (const std::bad_alloc&) { // （この1本の置き場が取れない。この根は休み、ほかの本で読み続ける。取った番号の分は、drive が読み足す）
                    lane.abandon(), lane.rests = true, lost = true, signal(ticks);
                } catch (...) {
                    lane.abandon(), fail(std::current_exception());
                }
                if (gate.fetch_sub(1, std::memory_order_acq_rel) == (CLOSED | 1)) gate.notify_all();
            }
        }
        // ビームが裏で読んでいる間は休む（ビームを入れて threads 本を保つ）。
        void giveWay(const Impl& lane) {
            if (!lane.extra.guide || lane.extra.fullCrew || !lane.extra.guide->busy()) return;
            for (;;) {
                const uint32_t seen = nudge.load(std::memory_order_acquire);
                resting.store(true);
                if (stop.load() || !lane.extra.guide->busy()) break;
                crew::waitChange(nudge, seen, 0);
            }
            resting.store(false);
        }
    };
    std::chrono::steady_clock::duration lap{}; // 直前の試行にかかった時間
    std::function<void(std::vector<Thread>&, bool)> urge; // 全員が止まるのを待つ間（真）と、止まった後（偽）に、手伝いのスレッドを渡して呼ぶ（考える部屋が優先度を替える）
    std::function<void()> born; // 手伝いのスレッドが、読み始める前に1回呼ぶ（考える部屋が優先度と置き場を付ける）
    bool rests = false;         // （手伝いの1本だけ）置き場が取れなかったので、この根は休む
    std::unique_ptr<feat::PartShare> parts; // 網の入力の、片側の分を全員で共有する覚え（何本かで読む木の持ち主だけ）
    std::unique_ptr<Team> team; // （最後に壊れると困るので、壊すのは ~Impl の頭）

    ~Impl() { halt(), team.reset(); }
    Impl(Impl& boss, Helper) : evaluator(boss.evaluator), extra(boss.extra), top(&boss), table(boss.store), pool(nullptr) {} // 手伝いの1本
    void follow() { // 根を写す（全員が止まっている時）
        base = top->base, seat = top->seat, rootBits = top->rootBits, own = top->own, rival = top->rival;
        style = top->style, rivalMask = top->rivalMask, rivalDone = top->rivalDone, rivalBehind = top->rivalBehind, rivalLate = top->rivalLate, turnNo = top->turnNo;
        ways.emplace(*top->ways);
        count = Decision{}, lap = {};
    }
    // 入力の部品を全員で共有する覚えを用意する（全員が止まっている時）。メモリーが足りなければ無いまま読み、次に始める時にまた試す。
    void shareParts() {
        if (parts) return;
        try {
            parts = std::make_unique<feat::PartShare>();
        } catch (const std::bad_alloc&) {
        }
    }
    // 全員で読み始める。left：足す試行の上限。
    void start(const SearchParams& p, int64_t left, const std::chrono::steady_clock::time_point* until) {
        halt();
        const int helpers = std::clamp(p.threads, 2, 64) - 1;
        if (extra.rail) throw std::runtime_error("木：道筋（rail・rwalk）は、何本かで読む木（threads）では使えない");
        if (!team || int(team->lanes.size()) != helpers) {
            const int64_t claimed = team ? team->claimed.load() : 0, done = team ? team->done.load() : 0;
            team.reset(), team = std::make_unique<Team>(*this, helpers), team->claimed = claimed, team->done = done;
            if (auto* e = dynamic_cast<crew::Sharing*>(&evaluator)) e->share(helpers + 1);
        }
        shareParts();
        Team& t = *team;
        t.params = p, t.first = int64_t(serial) - t.claimed, t.limit = t.claimed + left, t.wanted = t.done + left, t.timed = until != nullptr;
        if (until) t.until = *until;
        t.stop = false, t.hurry = false, t.lost = false, t.error = nullptr, lap = {};
        for (auto& lane : t.lanes) lane->follow();
        table.shared = t.running = true;
        t.gate.store(0, std::memory_order_release);
        Team::signal(t.go);
    }
    // 全員を止める。出ている試行は戻し終える（だから仮の負けは残らない）。止まっている時は何もしない。
    // hurry：根を替える時など。まだ降りている途中の物は戻し終えるが、ぶつかって待っている物はやめる
    void halt(bool hurry = false) {
        if (!team || !team->running) return;
        Team& t = *team;
        if (hurry) t.hurry.store(true, std::memory_order_release);
        t.stop.store(true, std::memory_order_release);
        if (hurry) Team::signal(t.ticks);
        Team::signal(t.nudge);
        if (t.gate.fetch_or(Team::CLOSED, std::memory_order_acq_rel)) { // （読んでいる途中の手伝いがいる）
            if (urge) urge(t.threads, true);
            for (int k = 0; k < 4000 && t.gate.load(std::memory_order_acquire) != Team::CLOSED; ++k) crew::relax();
            for (uint32_t n; (n = t.gate.load(std::memory_order_acquire)) != Team::CLOSED;) t.gate.wait(n, std::memory_order_acquire);
            if (urge) urge(t.threads, false);
        }
        table.shared = t.running = false;
        serial = uint64_t(t.first + t.claimed);
        for (auto& lane : t.lanes) {
            Decision& c = lane->count;
            count.evals += c.evals, count.batches += c.batches, count.collisions += c.collisions, count.terminal += c.terminal;
            count.deadMoves += c.deadMoves, count.hitMax += c.hitMax, count.depthSum += c.depthSum, count.nodes += c.nodes;
            c = Decision{};
        }
    }
    // 1試行して戻す。偽：止める印・数の上限・締め切り。
    bool turn() {
        Team& t = *top->team;
        if (t.stop.load(std::memory_order_acquire)) return false;
        std::chrono::steady_clock::time_point from;
        if (t.timed && (from = std::chrono::steady_clock::now()) + lap >= t.until) return false;
        int64_t k = t.claimed.load(std::memory_order_relaxed);
        do {
            if (k >= t.limit) return false;
        } while (!t.claimed.compare_exchange_weak(k, k + 1, std::memory_order_relaxed));
        for (Team::Waiter me{t}; descend(t.params, uint64_t(t.first + k)) == Went::Collided;) {
            me.tell();
            const uint32_t seen = t.ticks.load(std::memory_order_acquire); // （節を見る前に読む：ぶつかった相手の終わりを見落とさない）
            if (evaluating(met)) crew::waitChange(t.ticks, seen, 2000);
            // 待つ間に急いで止める印が出たか、締め切りが来たら、もう1度は降りない（この番号の試行は無しになる。戻した試行の数は done が数える）。
            // 数の上限で終わる時は、頼まれた回数をちょうど読むために、やり直して終える
            if (t.hurry.load(std::memory_order_acquire) || (t.timed && std::chrono::steady_clock::now() >= t.until)) return false;
        }
        flush();
        t.done.fetch_add(1);
        if (t.waiting.load()) Team::signal(t.ticks);
        if (t.timed) lap = std::chrono::steady_clock::now() - from;
        return true;
    }
    bool evaluating(const Key& key) const { // その鍵の節を、ほかの1本が評価している
        const tree::Hold g(table, key);
        const int at = table.find(key);
        return at >= 0 && table[at].state == Node::Waiting;
    }
    // 持ち主だけ、試行の合間に：出来たビームの答えを根に混ぜ、休んでいる1本を起こす。
    void tend() {
        if (!extra.guide) return;
        if (stale() && own >= 0 && !team->params.noise) { // （混ぜる計算は長いので手元に作り、写す時だけ錠を取る）
            float prior[PLACEMENTS], over[PLACEMENTS];
            guideRoot(peek(own), prior, over);
            const tree::Hold g(table, own);
            for (int id = 0; id < PLACEMENTS; ++id) rootPrior[id] = rootCalm[id] = prior[id], rootOver[id] = over[id];
        }
        if (team->resting.load() && !extra.guide->busy()) Team::signal(team->nudge);
    }
    // 全員を走らせたまま、持ち主が1試行だけ手伝って戻る（考える部屋が使う）。left：始める時の、足す試行の上限。偽：終わった（全員止まっている）。
    bool drive(const SearchParams& p, int64_t left, const std::chrono::steady_clock::time_point* until = nullptr) {
        if (team && !team->running && team->error) std::rethrow_exception(std::exchange(team->error, nullptr)); // 止めるのと重なった、手伝いの失敗
        if (!team || !team->running) start(p, left, until);
        bool more = false;
        try {
            tend(), more = turn();
        } catch (...) {
            abandon(), team->fail(std::current_exception());
        }
        if (more) return true;
        halt();
        if (team->error) std::rethrow_exception(std::exchange(team->error, nullptr));
        return team->lost && team->done < team->wanted; // （休んだ本が取った番号の分だけ足りない：残りの本で、もう一度始める）
    }
    bool dropError() { return team && !team->running && std::exchange(team->error, nullptr) != nullptr; } // 止めた後に残っていた失敗を捨てる。真：あった
    int64_t finished() const { return team ? team->done.load(std::memory_order_acquire) : 0; } // いまの根で戻し終えた試行
    Node peek(int at) { // 走っている間に、節を1つ写す
        const tree::Hold g(table, at);
        return table[at].whole();
    }

    explicit Impl(Evaluator& e)
        : tilted(tree::extra.early != 0 ? std::make_unique<tree::Tilted>(e, tree::extra.early) : nullptr), evaluator(tilted ? *tilted : e), extra(tree::extra), top(this), table(store), pool(tilted ? nullptr : dynamic_cast<LeafPool*>(&e)) {
        extra.rail = extra.makeRail ? extra.makeRail() : nullptr;
        if (extra.rail && (extra.draws <= 0 || !extra.keep)) throw std::runtime_error("木：道筋（rail・rwalk）には draws と keep=1 が要る");
    }

    // 控えた View から、特徴を作って評価する。
    void evaluateLater() {
        if (feats.empty()) return;
        evals.resize(feats.size()), laterSure.resize(feats.size());
        pool->evalMade(
            int(feats.size()),
            [](void* self, int i) {
                Impl& m = *static_cast<Impl*>(self);
                m.input(m.later[size_t(i)], m.feats[size_t(i)]), m.style.mark(m.feats[size_t(i)], m.later[size_t(i)].seat == m.seat), m.laterSure[size_t(i)] = m.sureOf(m.later[size_t(i)], m.feats[size_t(i)]);
            },
            this, feats.data(), evals.data());
        count.evals += int64_t(feats.size()), ++count.batches;
        for (Leaf& leaf : leaves)
            for (int s = 0; s < 2; ++s)
                if (leaf.feat[s] >= 0) leaf.sure[s] = laterSure[size_t(leaf.feat[s])];
    }

    // 網の入力。先に読む時（fan=2）の鍵は、まだ誰の手にも無い組の並びを見ないので、入力も決まった並びで作る
    // （見たままの並びで作ると、同じ節の値と方策が、先に読んだ並びの物になる）。
    bool anyOrder() const { return extra.fan == 2 && !base.farShown; }
    void input(const View& v, Feat& out) const {
        // Present future pairs in the order used for training, even when the key distinguishes them.
        if (extra.fan != 2) return makeFeat(v, out, top->parts.get());
        Pair band[BAND], opPairs[3];
        env::plainOrder(v.band, band);
        env::plainOrder(v.opPairs, opPairs);
        makeFeatWithPairs(v, out, top->parts.get(), band, opPairs);
    }
    Key keyOf(const View& v) const { return mixed(viewKey(v, anyOrder(), extra.slack), v.behind, v.loose); }
    Key keyOf(const World& w, int s) const { // view(w, s) の鍵
        return mixed(env::worldKey(w, s, anyOrder(), extra.slack), 0, env::looseOf(w, 1 - s));
    }
    Key mixed(const Key& key, int behind, int loose) const {
        Key k = style.key(key);
        k.b ^= uint64_t(int64_t(behind)) * 0x9E3779B97F4A7C15ull ^ uint64_t(int64_t(loose)) * 0xD1342543DE82EF95ull;
        return k;
    }
    // 根の自席の姿に、相手の時計の遅れ behind（View::behind）を入れるか。木の中で作った節は、遅れていない時の姿なので、
    // 網の入力か「必ず負ける手」が遅れで変わる時だけ、別の節にする。
    bool lagged(View v, int behind) const {
        if (!behind) return false;
        Feat f[2];
        input(v, f[0]);
        const uint32_t sure = sureOf(v, f[0]);
        v.behind = behind, input(v, f[1]);
        return std::memcmp(&f[0], &f[1], sizeof(Feat)) != 0 || sureOf(v, f[1]) != sure;
    }
    // behind：根で、相手の組が最後に見えていたのが何フレーム前か（Root::rivalBehind）。
    // now：根で、相手の組の今の姿から分かっている事（Root::rivalNow。無ければ空）。board：その席の盤の番号（WaysHere::numberOf。無くてもよい）。
    void place(World& w, int s, int id, uint64_t mix, int behind = 0, const RivalNow* now = nullptr,
               uint32_t board = WaysHere::NOWHERE, bool atRivalRoot = false) const {
        placeAt(w, s, id, mix, behind, now ? now->check[id] : 0, board, atRivalRoot);
    }
    static Way timedWay(Way way, int64_t spawn, int64_t now, int64_t check, int held, int s) {
        if (const int64_t later = check - (spawn + way.check); check && way.check > 0 && later > 0)
            way.check = int16_t(way.check + later), way.lock = int16_t(way.lock + later);
        return env::airWay(held, s, way, spawn, now);
    }
    void placeAt(World& w, int s, int id, uint64_t mix, int behind, int64_t check,
                 uint32_t board, bool atRivalRoot) const {
        const ai::DuelPlayer& p = w.d.player[s];
        Way way = atRivalRoot ? top->rivalWay(id) : ways->at(p.field, board, id);
        if (s == w.setup->dropSeat) {
            if (!atRivalRoot) way = dropWay(p.field, id, *w.setup, way);
            const int64_t observed = check ? check - (way.check - way.lock) : 0;
            const int64_t now = std::max(observed, w.d.frame - 1 - behind);
            return putWay(w, s, id, env::notBefore(way, p.spawnFrame, now));
        }
        if (!extra.slack || s == seat) return putWay(w, s, id, env::notBefore(way, p.spawnFrame, w.d.frame - 1));
        way = timedWay(way, p.spawnFrame, w.d.frame - 1 - behind, check, w.held, s);
        if (const int64_t gone = w.d.frame - (p.spawnFrame + way.check); gone > 0) {
            if (placeBack(w, s, id, way)) return;
            way.check = int16_t(way.check + gone);
        }
        putWay(w, s, id, way);
        static constexpr int LATE[8] = {0, 0, 0, 0, 4, 4, 5, 8}; // 固定が見えるまでの遅れ（半分は遅れない。ちぎる手はいつも遅れない）。盤の進みは変わらない
        w.before[s].lock = p.spawnFrame + env::noticeLock(way, LATE[mix >> 45 & 7]);
    }
    // 確かめがもう過ぎている置き方（相手の時計が遅れている根だけ）：相手の組が最後に見えていた姿（past）で置き、今まで進めた相手の姿にする。
    // 偽：past が無い、またはそこから進めた自席の連鎖が、根の自席と合わない。
    bool placeBack(World& w, int s, int id, const Way& way) const {
        if (!top->past) return false;
        World x = *top->past;
        const int64_t S = w.d.player[s].spawnFrame, now = w.d.frame;
        x.hidden = w.hidden, x.order[s] = w.order[s], x.d.columns[s] = w.d.columns[s];
        x.d.garbageRng[s] = w.d.garbageRng[s], x.d.nextGarbageOrder[size_t(s)] = w.d.nextGarbageOrder[size_t(s)];
        ai::DuelPlayer& p = x.d.player[s];
        const ai::DuelPlayer &me = x.d.player[1 - s], &root = top->base.d.player[1 - s];
        const auto holds = [&] { return p.phase == ai::DuelPhase::Control && p.nextPair == w.d.player[s].nextPair; };
        while (!holds() && x.d.state == RoundState::Playing && x.d.frame < now) advanceUntil(x, now);
        if (!holds()) return false;
        p.spawnFrame = S; // （出たフレームに幅がある組は、根の方が早く数えている事がある）
        putWay(x, s, id, way);
        while (x.d.state == RoundState::Playing && x.d.frame < now) advanceUntil(x, now);
        const auto waves = [](const ai::DuelPlayer& q) { return q.phase == ai::DuelPhase::Check ? q.chain.chains : 0; };
        const bool dead = p.phase == ai::DuelPhase::Dead; // （相手が、もう窒息している：局はそこで終わる）
        if (dead) w.d.state = x.d.state;
        else if (x.d.state != RoundState::Playing || waves(me) != waves(root)) return false;
        w.d.player[s] = p, w.before[s] = x.before[s], w.order[s] = x.order[s], w.d.columns[s] = x.d.columns[s];
        w.d.garbageRng[s] = x.d.garbageRng[s], w.d.nextGarbageOrder[size_t(s)] = x.d.nextGarbageOrder[size_t(s)];
        if (p.chain.chains) w.d.player[1 - s].incoming = me.incoming; // （撃った手が、自席へ送り始めている）
        return true;
    }
    uint64_t drawSeed(uint64_t seed, uint64_t number) const {
        uint64_t s = seed * 0x9E3779B97F4A7C15ull ^ (number + 1) * 0xD1342543DE82EF95ull;
        return splitmix64(s);
    }
    uint32_t sureOf(const View& v, const Feat& f) const { return extra.trustDead ? tree::sureLosses(v, f) : 0; }
    void draw(World& w, uint64_t hidden) const {
        w.hidden = hidden;
        for (int i = 0; i < 2; ++i) {
            w.d.nextGarbageOrder[i] = w.order[i];
            // Finite observations still consume draws before the first unknown drop.
            const auto& columns = w.d.columns[i];
            if (w.order[i] && columns && !columns->left) continue;
            w.d.garbageRng[i] = Rng(hidden, env::GARBAGE_COLUMNS + uint64_t(i ^ seat));
        }
    }

    // 根の方策（rootPrior）を作る：評価器の方策に、外の候補（Extra::guide）を混ぜる。
    // 見えない間に読んだ分を集める。前の根と同じ組（自分の盤と見えている組が同じ）なら、始めに集めた物を使い続ける。
    tree::Lent lentNow;
    Key lentFor{};
    bool lentHave = false;
    void gatherLent() {
        extra.lent = nullptr;
        if (!(extra.lend > 0) || extra.fan != 2 || base.beyond || !(rootBits >> seat & 1)) return;
        const ai::DuelPlayer& me = base.d.player[seat];
        const int third = me.nextPair + 1; // （手に持っている組は nextPair − 1）
        const Rules& r = *base.d.rules;
        if (base.known != third + 1 || r.colorsInPlay() != 4) return;
        env::KeyMixer m;
        m.add(seat, me.nextPair);
        for (const FieldBits& plane : me.field.f.plane) m.add(plane.low()), m.add(plane.high());
        for (int k = me.nextPair - 1; k <= third; ++k) m.add(int(base.seen[k].axis), int(base.seen[k].child));
        const Key now = m.done();
        if (lentHave && lentFor == now) {
            extra.lent = &lentNow;
            return;
        }
        std::vector<Pair> pairs(base.seen, base.seen + base.known);
        World w = base;
        w.seen = pairs.data();
        const Pair real = base.seen[third];
        double n[PLACEMENTS]{}, sum[PLACEMENTS]{}, spread[PLACEMENTS]{}, others = 0;
        for (int a = 0; a < 4; ++a)
            for (int b = a; b < 4; ++b) {
                const Pair p{r.palette[size_t(a)], r.palette[size_t(b)]};
                const bool same = (p.axis == real.axis && p.child == real.child) || (p.axis == real.child && p.child == real.axis);
                pairs[size_t(third)] = same ? real : p;
                const int at = table.find(keyOf(view(w, seat, false)));
                if (at < 0 || table[at].state != Node::Ready) continue;
                const Node t = table[at].whole();
                double c = 0, v = 0;
                for (int id = 0; id < PLACEMENTS; ++id) c += t.n[id], v += t.w[id];
                if (c < 50) continue;
                if (!same) others += c;
                for (int id = 0; id < PLACEMENTS; ++id)
                    if (const double k = t.n[id]; k > 0) {
                        const double q = t.w[id] / k;
                        n[id] += k, sum[id] += k * (q - v / c), spread[id] += k * std::max(0.0, t.w2[id] / k - q * q);
                    }
            }
        if (others <= 0) return; // （3組目が前から見えていた、または先に読む間が無かった）
        lentNow = tree::Lent{};
        for (int id = 0; id < PLACEMENTS; ++id)
            if (n[id] > 0) lentNow.visits[id] = float(n[id]), lentNow.q[id] = float(sum[id] / n[id] + 0.5), lentNow.var[id] = float(std::max(1e-5, spread[id] / n[id]));
        lentFor = now, lentHave = true, extra.lent = &lentNow;
    }
    void guideRoot() { guideRoot(table[own], rootPrior, rootOver); }
    // 根に混ぜた候補が、まだ無いか古い。裏で読んでいる間は、新しい答えが出来た時だけ（何も無いのに聞き直さない）。
    bool stale() const { return extra.guide && (extra.guide->fresher() || (guideLate && !extra.guide->busy())); }
    void guideRoot(const tree::Head& n, float (&prior)[PLACEMENTS], float (&over)[PLACEMENTS]) { // n：根の節（か、その写し）。prior・over：書く所
        std::copy(std::begin(n.prior), std::end(n.prior), prior);
        if (extra.lent && n.open) {
            float total = 0;
            for (int id = 0; id < PLACEMENTS; ++id) if (n.open >> id & 1) total += extra.lent->visits[id];
            for (int id = 0; total > 0 && id < PLACEMENTS; ++id) prior[id] = (1 - extra.lend) * n.prior[id] + (n.open >> id & 1 ? extra.lend * extra.lent->visits[id] / total : 0.0f);
        }
        float from[PLACEMENTS];
        std::copy(prior, prior + PLACEMENTS, std::begin(from));
        std::fill(std::begin(rootLift), std::end(rootLift), 0.0f), std::fill(std::begin(over), std::end(over), 0.0f);
        const auto lift = [&](const float (&g)[PLACEMENTS]) {
            const float top = *std::max_element(std::begin(g), std::end(g));
            for (int id = 0; id < PLACEMENTS; ++id) rootLift[id] = top > 0 ? g[id] / top : 0.0f;
        };
        guideLate = false, rootPromise = 0;
        if (railOn && n.open) {
            float g[PLACEMENTS]{};
            if (const float share = extra.rail->rootShare(); share > 0 && extra.rail->advise(rootView, n.open, g)) {
                for (int id = 0; id < PLACEMENTS; ++id) prior[id] = (1 - share) * from[id] + share * g[id];
                lift(g), rootPromise = extra.rail->promise;
            }
        }
        if (!extra.guide || !n.open) return;
        extra.guide->quietOk = style.builds();
        float g[PLACEMENTS]{};
        if (const float share = extra.guide->mix(rootView, n.open, g); share > 0) {
            for (int id = 0; id < PLACEMENTS; ++id) prior[id] = (1 - share) * from[id] + share * g[id];
            lift(g), rootPromise = extra.guide->promise();
            if (const float* x = extra.guide->over()) std::copy_n(x, PLACEMENTS, over);
        }
        guideLate = extra.guide->late();
    }
    // 根で相手が選べる手（n：相手の根の節）。
    uint32_t rivalMoves(const tree::Head& n) const {
        const uint32_t mask = n.open && !rivalDone ? n.open : n.legal;
        return mask & rivalMask ? mask & rivalMask : mask;
    }
    // 相手の根の方策（rivalPrior）を作る：節の方策の、rivalSlow の置き方だけを 1 /（遅れを測れた組の数 + 1）倍に下げて、合計を1に直す。
    // 何度も読まれて良いと分かった手は、割合が下がっていても選ばれる（下げるのは、方策の項だけ）。
    void rivalRoot(int pairs) {
        const tree::Head& n = table[rival];
        if (rivalDone) { // （必ず負ける手には、節の方策が無い。等しく配る）
            for (int id = 0; id < PLACEMENTS; ++id) rivalPrior[id] = rivalMask >> id & 1 ? 1.0f / float(std::popcount(rivalMask)) : 0.0f;
            return;
        }
        std::copy(std::begin(n.prior), std::end(n.prior), rivalPrior);
        const uint32_t use = n.open ? n.open : n.legal;
        if (!rivalNow && (!(use & rivalSlow) || pairs <= 0)) return;
        double total = 0;
        for (int id = 0; id < PLACEMENTS; ++id)
            if (use >> id & 1) total += rivalPrior[id] = rivalNow ? rivalPrior[id] * rivalNow->share[size_t(id)] : rivalSlow >> id & 1 ? rivalPrior[id] / float(pairs + 1) : rivalPrior[id];
        for (int id = 0; total > 0 && id < PLACEMENTS; ++id) rivalPrior[id] = float(rivalPrior[id] / total);
    }
    // 木の未来 k の種。
    uint64_t futureSeed(const SearchParams& p, uint64_t k) const { return drawSeed(p.seed ^ 0x5D1F, (extra.keep ? 0 : turnNo) * 4096 + k); }
    void planRail(const SearchParams& p) {
        railOn = !table[own].lost;
        if (!railOn) return;
        std::vector<uint64_t> hidden(size_t(extra.draws));
        for (size_t k = 0; k < hidden.size(); ++k) hidden[k] = futureSeed(p, k);
        extra.rail->plan(base, rootView, hidden.data(), int(hidden.size()));
        if (railed.size() != size_t(1) << std::clamp(tableBits, 3, 24)) railed.assign(size_t(1) << std::clamp(tableBits, 3, 24), Railed{});
    }
    // 自席の節 at の方策に、道筋の次の手を混ぜた物。
    const float* railPrior(int at, const View& v) {
        const tree::Head& n = table[at];
        Railed& r = railed[size_t(at)];
        if (r.epoch != extra.rail->epoch || !(r.key == n.key)) {
            r.key = n.key, r.epoch = extra.rail->epoch;
            float g[PLACEMENTS]{};
            const float share = extra.rail->mix;
            r.have = n.open && extra.rail->advise(v, n.open, g);
            for (int id = 0; r.have && id < PLACEMENTS; ++id) r.prior[id] = (1 - share) * n.prior[id] + share * g[id];
        }
        return r.have ? r.prior : n.prior;
    }
    // 待っている試行を歩かせ、値を木へ戻す。
    void walkAll() {
        if (walks.empty()) return;
        extra.rail->run(walks, seat, evaluator, count);
        for (size_t i = 0; i < walks.size(); ++i) {
            const size_t from = steps.size();
            steps.insert(steps.end(), trails[i].begin(), trails[i].end());
            backup(from, steps.size(), walks[i].value), steps.resize(from);
        }
        walks.clear(), trails.clear();
    }

    // ---- 根 -----------------------------------------------------------------------------------------------------

    bool prepare(const Root& root, const SearchParams& p, bool = false) {
        halt();
        if (team) team->claimed = team->done = 0;
        if (team) for (auto& lane : team->lanes) lane->rests = false;
        if (tableBits != p.tableBits) table.resize(p.tableBits), tableBits = p.tableBits, any = false;
        if (!any) columns.reset();
        base = root.world, base.fatalOrder = evaluator.fatalOrder(); // （網の入力の形は、いつも今の重みに合わせる）
        base.d.exchangeTrace = nullptr, base.d.firstDrops = nullptr;
        seat = root.seat, rootBits = 0, own = rival = -1, rivalBehind = 0, rivalSlow = 0, rivalDone = false, past.reset(), rivalNow.reset();
        style.begin(p, base.d, seat);
        base.held = int8_t(extra.slack && base.setup->dropSeat != 1 - seat ? 1 - seat : -1);
        if (!extra.slack || base.d.player[1 - seat].phase == ai::DuelPhase::Control) base.loose = 0;
        base.fanAt = -1, railOn = false;
        if (extra.fan && !base.beyond) { // （先の組が分かっている時は、分けて先に読む物が無い）
            const ai::DuelPlayer& p = base.d.player[seat];
            // 手番の席の、いま持っている組（持っていなければ次に出る組）から2つ先が「3組目」
            const int third = p.nextPair - (p.phase == ai::DuelPhase::Control ? 1 : 0) + 2;
            // （3色に限る初めの数組は一様でないので固定しない。実機の規則では、初めから見えている2組だけ）
            if ((extra.fan == 2 ? p.phase != ai::DuelPhase::Control : base.known <= third) && base.known * 2 >= base.d.rules->correctedPieces()) base.fanAt = base.known;
        }
        if (base.d.state != RoundState::Playing) return false;
        const int other = 1 - seat;
        ai::DuelPlayer& q = base.d.player[other];
        const Before& b = base.before[other];
        if (env::unseen(base, other)) { // 置き先を消して、操作中に戻す
            q.field = b.field, q.scoring = b.scoring, q.chain = b.chain, q.moves = b.moves;
            q.phase = ai::DuelPhase::Control, q.spawnFrame = q.at = b.spawn, q.lockFrame = -1;
        }
        ways.emplace(*base.setup);
        for (int s = 0; s < 2; ++s) rootBoard[s] = WaysHere::numberOf(base.d.player[s].field);
        if (q.phase == ai::DuelPhase::Control) rootBits |= 1 << other, base.before[other] = {};
        if (base.d.player[seat].phase == ai::DuelPhase::Control) rootBits |= 1 << seat;
        if (!rootBits) return true;

        const bool together = q.spawnFrame == base.d.frame - 1;
        if (rootBits >> other & 1) {
            rivalNow = root.rivalNow;
            // Keep off-table path searches on demand.
            haveRivalWays = rootBoard[other] != WaysHere::NOWHERE && waysFit(*base.setup);
            if (haveRivalWays)
                for (int id = 0; id < PLACEMENTS; ++id) {
                    const Way way = ways->at(q.field, rootBoard[other], id);
                    rivalWays[size_t(id)] = other == base.setup->dropSeat ? dropWay(q.field, id, *base.setup, way) : way;
                }
        }
        if (extra.slack && (rootBits >> other & 1)) {
            if (!together) {
                rivalBehind = root.rivalBehind;
                if (rivalBehind >= env::HELD_LAST && root.past) {
                    past = root.past;
                    past->setup = base.setup, past->d.rules = base.d.rules, past->d.timing = base.d.timing;
                    past->d.exchangeTrace = nullptr, past->d.firstDrops = nullptr;
                    past->seen = base.seen, past->known = base.known, past->held = base.held;
                }
            }
        }
        Key key[2];
        if (rootBits >> seat & 1) {
            views[seat] = view(base, seat);
            // （View::behind は S から数える。自席の組が今より前に出ている根もある）
            const int behind = extra.slack && rootBits == 3 && !together ? rivalBehind - int(base.d.frame - 1 - views[seat].S) : 0;
            if (lagged(views[seat], behind)) views[seat].behind = behind;
            style.choose(p, views[seat], evaluator, count), key[seat] = keyOf(views[seat]);
        }
        if (rootBits >> other & 1) {
            if (!together && root.rivalInAir && root.rivalKnown) {
                views[other] = root.rivalView, views[other].held = base.held, views[other].fatalOrder = base.fatalOrder;
            } else {
                // 同時に出た（正しい姿）か、出た瞬間の姿を知らない（いま出たとみなす、近い物）。
                World w = base;
                w.d.player[other].spawnFrame = w.d.frame - 1;
                views[other] = view(w, other);
            }
            key[other] = keyOf(views[other]);
            const uint32_t all = (1u << PLACEMENTS) - 1;
            rivalMask = all, rivalLate = false;
            const bool twins = views[other].band[0].axis != EMPTY && views[other].band[0].axis == views[other].band[0].child;
            if (extra.slack) {
                // 今までのどの組よりも遅くないと打てない置き先：今までで一番大きい遅れで打っても、最後に見えた時より前に固定している物。
                // 遅れがまだ分からない間は、1つも入れない（表の時刻が正確でない時計では、遅れは測れない）。
                if (!together && root.rivalPairs > 0 && root.rivalDelay >= 0) {
                    const int64_t held = base.d.frame - 1 - rivalBehind; // 相手の組が最後に手元に見えていたフレーム
                    for (int id = 0; id < PLACEMENTS; ++id) {
                        const Way way = rivalWay(id);
                        if (way.check > 0 && q.spawnFrame + env::lastLock(way) + root.rivalDelay < held)
                            rivalSlow |= 1u << id;
                    }
                    // （ぞろ目：遅れは、同じ盤になる2つの向きの早い方で測ってある）
                    if (twins) rivalSlow |= rivalSlow >> 11 | (rivalSlow << 11 & all);
                }
            } else if (!together) {
                // もう置けない置き先を外す：表の時刻で打ったなら、固定がもう見えているはずの物（まだ見えない固定かどうかは、環境の判定に聞く）。
                World t = base;
                uint32_t air = 0;
                for (int id = 0; id < PLACEMENTS; ++id)
                    if (const Way way = rivalWay(id); way.check > 0) {
                        t.before[other].on = true, t.before[other].lock = q.spawnFrame + way.lock;
                        t.d.player[other].phase = ai::DuelPhase::Check, t.d.player[other].at = q.spawnFrame + way.check;
                        if (env::unseen(t, other)) air |= 1u << id;
                    }
                // （ぞろ目：木は同じ盤になる2つの向きの早い方だけを手に持つ。遅い方だけがまだ見えない間も、その盤を残す）
                if (twins) air |= air >> 11 | (air << 11 & all);
                if (air) rivalMask = air;
                else rivalLate = true;
            }
        }
        const Key& now = key[rootBits >> seat & 1 ? seat : other];
        if (!any || !(now == last)) table.nextGeneration(), last = now, any = true;

        // 根は、試行の前に必ず評価する。
        feats.clear();
        int fresh[2] = {-1, -1};
        uint32_t sure[2] = {0, 0};
        try {
            for (int s = 0; s < 2; ++s) {
                if (!(rootBits >> s & 1)) continue;
                int& at = s == seat ? own : rival;
                if (at = table.find(key[s]); at < 0) at = table.make(key[s]), fresh[s] = int(feats.size());
                ++table[at].pins;
                if (fresh[s] >= 0) table[at].board = WaysHere::numberOf(views[s].pub.player[s].field);
                if (fresh[s] < 0) continue;
                feats.emplace_back();
                input(views[s], feats.back()), style.mark(feats.back(), s == seat), sure[s] = sureOf(views[s], feats.back());
                ++count.nodes;
            }
            evaluate();
            for (int s = 0; s < 2; ++s)
                if (fresh[s] >= 0) count.deadMoves += tree::expand(table[s == seat ? own : rival], feats[size_t(fresh[s])], evals[size_t(fresh[s])], sure[s], extra.temp, s == seat && style.builds() ? extra.eye : 0.0f, extra.calmTemp, extra.calmCost != 0);
        } catch (...) {
            for (const int at : {own, rival}) if (at >= 0 && table[at].state == Node::Waiting) table.drop(at);
            leave(), feats.clear();
            throw;
        }
        feats.clear();
        if (rival >= 0) {
            applyRival(root.rivalPairs);
            if (extra.slack) {
                const auto& op = base.d.player[other];
                // Keep the predicted own root while only the opponent can move.
                const bool same = columns && columns->seat == seat && columns->pair == op.nextPair &&
                                  columns->spawn == op.spawnFrame;
                if (!same || (own >= 0 && (columns->node != own || !table[own].grouped ||
                                           columns->key != table[own].key))) {
                    columns = std::make_unique<Columns>();
                    columns->seat = seat;
                    columns->pair = op.nextPair;
                    columns->spawn = op.spawnFrame;
                    if (own >= 0) {
                        columns->node = own;
                        columns->key = table[own].key;
                        table[own].grouped = true;
                    }
                }
                filterColumns(rivalNow ? &*rivalNow : nullptr);
            }
        }
        if (own >= 0) {
            const tree::Head& n = table[own];
            if (extra.guide || extra.rail) rootView = views[seat];
            if (extra.rail && style.builds()) planRail(p);
            gatherLent();
            guideRoot();
            std::copy(std::begin(rootPrior), std::end(rootPrior), rootCalm);
            if (p.noise && n.open) {
                Rng rng(p.seed, 0x6E6F697365 + serial);
                double draw[PLACEMENTS]{}, total = 0;
                for (int id = 0; id < PLACEMENTS; ++id)
                    if (n.open >> id & 1) total += draw[id] = tree::gammaDraw(p.noiseAlpha, rng);
                for (int id = 0; id < PLACEMENTS; ++id)
                    if (total > 0 && (n.open >> id & 1)) rootPrior[id] = float((1.0 - p.noiseShare) * rootPrior[id] + p.noiseShare * draw[id] / total);
            }
        }
        return true;
    }
    void applyRival(int pairs) {
        if (rivalNow && rivalNow->gone) {
            const tree::Head& n = table[rival];
            const uint32_t use = n.open ? n.open : n.legal;
            if (use & rivalMask & ~rivalNow->gone) rivalMask &= ~rivalNow->gone;
            else if (const uint32_t left = n.legal & rivalMask & ~rivalNow->gone)
                rivalMask = left, rivalDone = true;
        }
        rivalRoot(pairs);
    }
    // Own cells and accepted versions use the own root lock. Publish new versions under the rival lock.
    int filterColumns(const RivalNow* now, int pairs = -1) {
        auto& c = *columns;
        const uint32_t gone = now ? now->gone : 0;
        uint32_t discard = gone & ~c.gone;
        c.gone = gone;
        const int s = 1 - seat;
        const int64_t spawn = base.d.player[s].spawnFrame;
        const int64_t held = base.d.frame - 1 - rivalBehind;
        for (int j = 0; j < PLACEMENTS; ++j) {
            const int64_t lower = now ? now->check[j] : 0;
            if (!haveRivalWays && !lower && !c.check[j]) continue;
            const Way route = rivalWay(j);
            if (route.check <= 0) continue;
            const auto at = [&](int64_t bound) {
                const auto way = timedWay(route, spawn, held, bound, base.held, s);
                const int64_t frame = spawn + way.check;
                return past || s == base.setup->dropSeat ? frame : std::max(frame, base.d.frame);
            };
            const int64_t check = at(lower);
            if (!c.check[j]) c.check[j] = c.started ? at(0) : check;
            if (std::abs(check - c.check[j]) >= extra.slack) discard |= 1u << j;
            if (discard >> j & 1) c.check[j] = check;
        }
        c.started = true;
        int carried = 0;
        if (c.node >= 0) {
            const tree::Hold lock(table, c.node);
            auto& n = table[c.node];
            const bool live = table.live(c.node) && n.grouped && n.key == c.key;
            for (unsigned left = live ? discard : 0; left; left &= left - 1) {
                const int j = std::countr_zero(left);
                ++c.accepted[j];
                for (int i = 0; i < PLACEMENTS; ++i) {
                    auto& old = c.cell[j][i];
                    if (!old.n) continue;
                    auto& t = n.of(i);
                    t.n -= old.n, t.w -= old.w, t.w2 -= old.w2;
                    n.visits -= old.n, n.sum -= old.w;
                    old = {};
                }
            }
            if (own >= 0) carried = n.visits;
        }
        const tree::Hold lock(table, rival);
        auto& n = table[rival];
        for (unsigned left = discard; left; left &= left - 1) {
            const int j = std::countr_zero(left);
            ++c.version[j];
            if (!(n.tried >> j & 1)) continue;
            auto& t = n.of(j);
            n.visits -= t.n, n.sum -= t.w;
            t.n = 0, t.w = t.w2 = 0;
        }
        if (pairs >= 0) {
            if (now) rivalNow = *now;
            else rivalNow.reset();
            rivalMask = (1u << PLACEMENTS) - 1, rivalDone = false;
            applyRival(pairs);
        }
        return carried;
    }
    int revise(const std::optional<RivalNow>& now, int pairs) {
        return filterColumns(now ? &*now : nullptr, pairs);
    }
    void leave() {
        halt();
        if (extra.guide && own >= 0) extra.guide->leave();
        for (int* at : {&own, &rival}) {
            if (*at >= 0 && table[*at].pins > 0) --table[*at].pins;
            *at = -1;
        }
    }

    void evaluate() {
        if (feats.empty()) return;
        evals.resize(feats.size());
        evaluator.eval(feats.data(), int(feats.size()), evals.data());
        count.evals += int64_t(feats.size()), ++count.batches;
    }

    // ---- 1試行 --------------------------------------------------------------------------------------------------

    enum class Went { Leaf, Done, Collided, Walk };

    double seenFrom(int s, double v) const { return s == seat ? v : 1.0 - v; } // 根の席から見た値へ
    void backup(size_t from, size_t to, double x) {
        const bool tracked = rival >= 0 && extra.slack && to > from;
        const Step* other = tracked ? &steps[from + (own >= 0 ? 1 - seat : 0)] : nullptr;
        for (size_t i = from; i < to; ++i) {
            const Step& s = steps[i];
            const tree::Hold g(table, s.node);
            tree::Kept& n = table[s.node];
            tree::Tally& t = n.of(s.move);
            const double v = seenFrom(s.seat, x);
            const bool predicted = other && own < 0 && s.seat == seat && s.node == top->columns->node &&
                                   n.grouped && n.key == top->columns->key;
            if (other && (i < from + (own >= 0 ? 2 : 1) || predicted)) {
                auto& c = *top->columns;
                const int j = other->move;
                const bool mine = s.seat == seat;
                if (other->revision != (mine ? c.accepted[j] : c.version[j])) {
                    --t.loss, --n.pins;
                    continue;
                }
                if (mine) {
                    auto& cell = c.cell[j][s.move];
                    ++cell.n, cell.w += v, cell.w2 += v * v;
                }
            }
            ++t.n, t.w += v, t.w2 += v * v;
            ++n.visits, n.sum += v;
            --t.loss, --n.pins;
        }
        count.depthSum += int64_t(to - from);
    }
    void undo(size_t from) {
        for (size_t i = from; i < steps.size(); ++i) {
            const tree::Hold g(table, steps[i].node);
            --table[steps[i].node].of(steps[i].move).loss, --table[steps[i].node].pins;
        }
        steps.resize(from);
    }

    Went descend(const SearchParams& p, uint64_t number) {
        World w = base;
        const int colors = w.fanAt >= 0 ? w.d.rules->colorsInPlay() : 0;
        const uint64_t round = extra.fan == 2 && colors ? number / uint64_t(colors * colors) : number; // （fan=2：見えない組の中身を一回りするごとに、次の未来へ）
        const uint64_t mix = drawSeed(p.seed, number), drawn = extra.draws > 0 ? drawSeed(p.seed ^ 0x5D1F, (extra.keep ? 0 : turnNo) * 4096 + round % uint64_t(extra.draws)) : mix;
        draw(w, drawn);
        if (colors) {
            const Rules& r = *w.d.rules;
            const int k = int(number % uint64_t(colors * colors));
            w.fan = {r.palette[size_t(k / colors)], r.palette[size_t(k % colors)]};
        }
        const size_t from = steps.size();
        int bits = rootBits;
        bool atRoot = bits != 0;
        // 深い歩きにする試行：根の手だけを木が選び、その先の自分は道筋で動く。
        const int future = railOn ? int(round % uint64_t(extra.draws)) : 0;
        bool walking = false;
        int aim = 0;
        if (railOn && extra.rail->walk > 0) {
            uint64_t s = mix ^ 0x77616C6B;
            walking = future < extra.rail->futures && double(splitmix64(s) >> 11) / 9007199254740992.0 < extra.rail->walk;
            if (walking) aim = extra.rail->pickAim(number);
        }
        for (;;) {
            if (!bits) {
                bits = advance(w);
                if (!bits) {
                    const RoundState r = w.d.state;
                    if (r == RoundState::Playing) throw std::runtime_error("木：局が終わらないのに、組が出ない");
                    ++count.terminal;
                    const double x = r == RoundState::Draw ? 0.5 : (r == RoundState::Won0) == (seat == 0) ? 1.0 : 0.0;
                    backup(from, steps.size(), x), steps.resize(from);
                    return Went::Done;
                }
                if (extra.window) tree::showDrawn(w);
            }
            // 出た席の節。置く前に、両方の View を先に作る。
            int node[2] = {-1, -1};
            double value[2]{};        // 既にある節の値と、負けが決まった印
            bool lost[2]{};           // （新しい節の挿入で追い出される事があるので、先に控える）
            Key key[2];
            if (atRoot) {
                node[seat] = own, node[1 - seat] = rival;
            } else {
                bool fresh = false;
                for (int s = 0; s < 2; ++s) {
                    if (!(bits >> s & 1)) continue;
                    key[s] = keyOf(w, s);
                    tree::Hold g(table, key[s]);
                    node[s] = table.find(key[s]);
                    if (node[s] < 0) fresh = true;
                    else if (table[node[s]].state == Node::Waiting) return g.release(), met = key[s], undo(from), ++count.collisions, Went::Collided;
                    else lost[s] = table[node[s]].lost, value[s] = table[node[s]].mean();
                }
                if (fresh || railOn) // （節がもうある時は、鍵のほかに要る物は無い）
                    for (int s = 0; s < 2; ++s)
                        if (bits >> s & 1) views[s] = view(w, s, false);
                if (fresh && walking) {
                    bool fire;
                    if (!(bits >> seat & 1) || extra.rail->next(w, seat, future, aim, fire) >= 0) {
                        tree::Walk& x = walks.emplace_back();
                        x.w = w, x.bits = bits, x.future = future, x.aim = aim;
                        trails.emplace_back(steps.begin() + std::ptrdiff_t(from), steps.end());
                        steps.resize(from);
                        return Went::Walk;
                    }
                }
                if (fresh) {
                    Leaf& leaf = leaves.emplace_back(); // （途中で例外が出ても、作った節が分かるように、先に並べる）
                    leaf.from = from, leaf.to = steps.size(), leaf.bits = bits;
                    // 評価を待つ節を先に置く。何本かで読む時、ほかの1本が先に置いていれば、戻ってやり直す。
                    for (int s = 0; s < 2; ++s) {
                        if (!(bits >> s & 1) || node[s] >= 0) continue;
                        tree::Hold g(table, key[s]);
                        if (table.shared)
                            if (table.find(key[s]) >= 0) {
                                g.release();
                                if (leaf.node[0] >= 0) { // （この節を待ち始めた本がいるかもしれないので、知らせる）
                                    g.move(leaf.node[0]), table.drop(leaf.node[0]), --count.nodes, g.release();
                                    if (top->team) Team::signal(top->team->ticks);
                                }
                                return leaves.pop_back(), met = key[s], undo(from), ++count.collisions, Went::Collided;
                            }
                        if (leaf.node[s] = table.make(key[s]); leaf.node[s] >= 0) ++table[leaf.node[s]].pins, ++count.nodes;
                    }
                    for (int s = 0; s < 2; ++s) {
                        if (!(bits >> s & 1)) continue;
                        if (node[s] >= 0) {
                            leaf.ready[s] = value[s], leaf.lost[s] = lost[s];
                            continue;
                        }
                        leaf.feat[s] = int(feats.size()), leaf.board[s] = WaysHere::numberOf(views[s].pub.player[s].field);
                        feats.emplace_back();
                        if (pool) {
                            if (later.size() < feats.size()) later.resize(feats.size());
                            later[feats.size() - 1] = views[s];
                        } else {
                            input(views[s], feats.back()), style.mark(feats.back(), s == seat), leaf.sure[s] = sureOf(views[s], feats.back());
                        }
                    }
                    return Went::Leaf;
                }
                // 全部の手が確定の窒息の節：その席の負け（両席なら引き分け）。
                if (lost[0] || lost[1]) {
                    ++count.terminal;
                    backup(from, steps.size(), tree::joint(bits, seat, lost, value)), steps.resize(from);
                    return Went::Done;
                }
            }
            if (int(steps.size() - from) + std::popcount(unsigned(bits)) > p.maxPlies) {
                double x = 0;
                for (int s = 0; s < 2; ++s) if (bits >> s & 1) x += seenFrom(s, atRoot ? peek(node[s]).mean() : value[s]);
                ++count.hitMax;
                backup(from, steps.size(), x / std::popcount(unsigned(bits))), steps.resize(from);
                return Went::Done;
            }
            const int ply = int(steps.size() - from);
            const bool hidden = bits == 3 || env::unseen(w, bits & 1 ? 1 : 0);
            for (int s = 0; s < 2; ++s) {
                if (!(bits >> s & 1)) continue;
                tree::Hold g(table, node[s]);
                tree::Kept& n = table[node[s]];
                // （引いてからここまでに、ほかの1本がこの場所を別の節に使った）
                if (table.shared && !atRoot && !(n.state == Node::Ready && n.key == key[s])) return g.release(), met = key[s], undo(from), ++count.collisions, Went::Collided;
                const uint32_t mask = atRoot && s != seat ? top->rivalMoves(n) : n.open ? n.open : n.legal;
                int id = -1;
                bool fire = false;
                if (walking && s == seat && !atRoot) {
                    id = extra.rail->next(w, seat, future, aim, fire);
                    if (id >= 0 && !(mask >> id & 1)) id = n.twins && (mask >> tree::twinOf(id) & 1) ? tree::twinOf(id) : -1;
                    if (id < 0 || fire) walking = false; // （道筋から外れた所と、本線を撃った後は、ふつうの試行）
                }
                const float* prior = atRoot ? s == seat ? top->rootPrior : top->rivalPrior : railOn && s == seat && extra.rail->mix > 0 ? railPrior(node[s], views[s]) : n.prior;
                if (id < 0)
                    id = tree::select(n, mask, prior, p.c, p.firstPlay, hidden ? extra.shake : 0.0f,
                                      mix + uint64_t(ply * 2 + (s == seat)) * 0xA24BAED4963EE407ull, extra.shrink, atRoot && s == seat && extra.over > 0 ? top->rootOver : nullptr, extra.over, extra.calmCost);
                if (walking && atRoot && s == seat && extra.rail->ends(future, id)) walking = false;
                if (id < 0) throw std::runtime_error("木：選べる手の無い節");
                tree::Tally& t = table.of(node[s], id); // （メモリーが足りなければ、道に足す前に例外が出る）
                const auto version = atRoot && s != seat && extra.slack ? top->columns->version[id] : 0u;
                steps.push_back({node[s], id, s, version});
                ++t.loss, ++n.pins;
                const uint32_t board = atRoot ? top->rootBoard[s] : n.board;
                const int64_t check = atRoot && s != seat && top->rivalNow ? top->rivalNow->check[id] : 0;
                g.release();
                const bool atRivalRoot = atRoot && s != seat;
                const int behind = atRoot ? rivalBehind : int(w.d.frame - 1 - w.d.player[s].spawnFrame);
                placeAt(w, s, id, mix, behind, check, board, atRivalRoot);
            }
            atRoot = false, bits = 0;
            // （相手の時計が長く遅れている根：今までに確かめが終わり、次の組まで手に持っている事がある。その組も、ここで選ぶ）
            if (w.d.state == RoundState::Playing && w.d.player[1 - seat].phase == ai::DuelPhase::Control) {
                bits = 1 << (1 - seat);
                if (extra.window) tree::showDrawn(w);
            }
        }
    }

    // 溜めた葉を評価して戻す。
    void flush() {
        if (pool) evaluateLater();
        else evaluate();
        for (; settled < leaves.size(); ++settled) {
            const Leaf& leaf = leaves[settled];
            double value[2] = {leaf.ready[0], leaf.ready[1]};
            bool lost[2] = {leaf.lost[0], leaf.lost[1]};
            for (int s = 0; s < 2; ++s) {
                if (!(leaf.bits >> s & 1) || leaf.feat[s] < 0) continue;
                tree::Head none;
                const tree::Hold g(table, leaf.node[s]);
                tree::Head& n = leaf.node[s] >= 0 ? table[leaf.node[s]] : none;
                count.deadMoves += tree::expand(n, feats[size_t(leaf.feat[s])], evals[size_t(leaf.feat[s])], leaf.sure[s], extra.temp, s == seat && style.builds() ? extra.eye : 0.0f, extra.calmTemp, extra.calmCost != 0);
                value[s] = double(n.value), lost[s] = n.lost, n.board = leaf.board[s];
            }
            backup(leaf.from, leaf.to, tree::joint(leaf.bits, seat, lost, value));
            for (const int at : leaf.node)
                if (at >= 0) {
                    const tree::Hold g(table, at);
                    --table[at].pins;
                }
        }
        steps.clear(), leaves.clear(), feats.clear(), settled = 0;
    }
    // 途中で例外が出た周の後始末：まだ値を戻していない道（降りている途中の道も）の仮の負けと使用中の数を引き、評価の無い節を捨てる。
    void abandon() {
        undo(settled ? leaves[settled - 1].to : 0);
        for (const std::vector<Step>& t : trails)
            for (const Step& s : t) --table[s.node].of(s.move).loss, --table[s.node].pins;
        walks.clear(), trails.clear();
        for (; settled < leaves.size(); ++settled)
            for (const int at : leaves[settled].node) {
                if (at < 0) continue;
                const tree::Hold g(table, at);
                if (table[at].state == Node::Waiting) table.drop(at);
                else --table[at].pins;
            }
        steps.clear(), leaves.clear(), feats.clear(), settled = 0;
    }

    // until：この時刻を過ぎそうなら、束の切れ目で止める。戻り値：足した試行。
    int run(const SearchParams& p, int simulations, const std::chrono::steady_clock::time_point* until = nullptr) {
        if (p.threads > 1) { // 何本かで読む
            const int64_t before = finished();
            while (drive(p, simulations - (finished() - before), until)) {}
            return int(finished() - before);
        }
        const size_t batch = size_t(std::max(1, p.batch));
        int done = 0;
        try {
            std::chrono::steady_clock::duration lap{}; // 直前の束にかかった時間
            while (done < simulations) {
                std::chrono::steady_clock::time_point from;
                if (until) {
                    from = std::chrono::steady_clock::now();
                    if (from + lap >= *until) break;
                }
                if (stale() && own >= 0 && !p.noise) guideRoot(), std::copy(std::begin(rootPrior), std::end(rootPrior), rootCalm);
                int here = 0;
                while (done + here < simulations && feats.size() < batch && walks.size() < WALKS) {
                    if (descend(p, serial) == Went::Collided) break;
                    ++serial, ++here;
                    // （終局ばかりの木は葉が溜まらないので、束の途中でも締め切りを見る）
                    if (until && (here & 15) == 15 && std::chrono::steady_clock::now() >= *until) break;
                }
                flush();
                if (walks.size() >= WALKS) walkAll();
                done += here;
                if (until) lap = std::chrono::steady_clock::now() - from;
            }
            walkAll();
        } catch (...) {
            abandon();
            throw;
        }
        return done;
    }

    // 根の判じ。同じ手でも、その後に「木（ネット）の打ち方を続ける」か「道筋を最後まで行く」かで値が違う。手の値は2つの良い方なので、
    // 道筋の値を木の平均に混ぜず、根で比べる：候補の手ごとに、全部の未来・ねらいで道筋を最後まで歩かせた平均が、木の値を上回れば、その手にする。
    // pick：木が選んだ手。戻り値：打つ手。
    int judge(const SearchParams& p, int pick) {
        const Node n = table[own].whole();
        tree::Rail& rail = *extra.rail;
        if (!railOn || rail.judge <= 0 || pick < 0 || !n.open) return pick;
        std::vector<int> moves;
        const auto add = [&](int id) {
            if (id >= 0 && std::find(moves.begin(), moves.end(), id) == moves.end()) moves.push_back(id);
        };
        float g[PLACEMENTS]{};
        if (!rail.advise(rootView, n.open, g)) return pick;
        for (int k = 0; k < rail.judge; ++k) {
            int best = -1;
            for (int id = 0; id < PLACEMENTS; ++id)
                if (g[id] > 0.02f && (best < 0 || g[id] > g[best])) best = id;
            if (best >= 0) add(best), g[best] = 0;
        }
        add(pick);
        std::vector<tree::Walk> tries;
        for (int k = 0; k < rail.futures; ++k) {
            World w = base;
            draw(w, futureSeed(p, uint64_t(k)));
            if (rootBits >> (1 - seat) & 1) { // 相手の置き先は、相手の節の訪問の割合から、未来ごとに1つ引く（手どうしで同じ物）
                const Node r = table[rival].whole();
                const uint32_t mask = rivalMoves(r);
                double total = 0;
                for (int id = 0; id < PLACEMENTS; ++id) if (mask >> id & 1) total += r.n[id] + rivalPrior[id];
                uint64_t s = futureSeed(p, uint64_t(k)) ^ 0x72697661;
                double x = double(splitmix64(s) >> 11) / 9007199254740992.0 * total;
                int id = -1;
                for (int j = 0; j < PLACEMENTS; ++j)
                    if (mask >> j & 1) { id = j; if ((x -= r.n[j] + rivalPrior[j]) < 0) break; }
                place(w, 1 - seat, id, futureSeed(p, uint64_t(k)), rivalBehind, nullptr,
                      rootBoard[1 - seat], true);
            }
            for (const int id : moves)
                for (const int aim : rail.aims) {
                    tree::Walk& x = tries.emplace_back();
                    x.w = w, x.future = k, x.aim = aim;
                    put(x.w, seat, id);
                }
        }
        rail.run(tries, seat, evaluator, count);
        const size_t aims = rail.aims.size();
        std::vector<double> sum(moves.size() * aims, 0.0);
        for (size_t i = 0; i < tries.size(); ++i) sum[i % sum.size()] += tries[i].value / rail.futures;
        const auto shallow = [&](int id) { return n.n[id] ? n.w[id] / n.n[id] : -1.0; };
        const double now = shallow(pick) < 0 ? n.mean() : shallow(pick);
        int best = pick;
        double high = -1;
        for (size_t i = 0; i < moves.size(); ++i) {
            if (moves[i] != pick && (n.n[moves[i]] < 4 || shallow(moves[i]) < now - rail.drop)) continue;
            for (size_t a = 0; a < aims; ++a)
                if (sum[i * aims + a] > high) high = sum[i * aims + a], best = moves[i];
        }
        const bool move = high > now + rail.margin;
        rail.judged(now, high, move);
        return move ? best : pick;
    }

    // ---- 答え ---------------------------------------------------------------------------------------------------

    // 手 id の、訪問・値の平均・値の散らばり（標準偏差）。見えない間の平均がある根では、それを多くても lendCap 回分だけ足した物。
    // （3組目が分かって根全体が上下した分は、どの手からも同じだけ除く）
    static void worth(const Node& n, const tree::Extra& extra, int id, double& k, double& q, double& sd) {
        k = n.n[id];
        double w = n.w[id], w2 = n.w2[id];
        if (extra.lent && extra.lendCap > 0 && n.visits > 0 && extra.lent->visits[id] >= 2) {
            const double m = 1.0 / (1.0 / extra.lent->visits[id] + 1.0 / extra.lendCap), x = extra.lent->q[id] + (n.sum / n.visits - 0.5);
            k += m, w += m * x, w2 += m * (extra.lent->var[id] + x * x);
        }
        q = w / k, sd = std::sqrt(std::max(1e-4, w2 / k - q * q));
    }
    // 訪問の最多（同数は Q、方策、番号の順）。訪問が0なら方策の1位。
    // ぞろ目の2つの置き方は、まず2つの和でほかの手と比べ、その中で多い方を選ぶ（票が割れて、ほかの手に負けないように）。
    // 確定の窒息の印がある手（相手へ向かう物が残るので木に任せた手）は、値が0より大きいと分かった時だけ入れる。
    static int pick(const Node& n, const tree::Extra& extra, const float* lift = nullptr, float promise = 0, const float* over = nullptr) {
        const double bonus = promise <= 0 && extra.back >= 0 ? extra.back : extra.bonus + extra.big * std::max(0.0f, promise - 0.5f);
        uint32_t from = n.open ? n.open : n.legal, good = 0;
        for (int id = 0; id < PLACEMENTS; ++id)
            if ((from >> id & 1) && (!(n.dead >> id & 1) || n.w[id] > 0)) good |= 1u << id;
        if (good) from = good; // （候補や見込みの上乗せで、負けると分かっている手を選ばないように、値で選ぶ時も同じ物を外す）
        if (extra.final) {
            const int top = *std::max_element(n.n, n.n + PLACEMENTS);
            int best = -1;
            double high = -INFINITY;
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (!(from >> id & 1) || n.n[id] < 2 || n.n[id] * 10 < top) continue;
                double k, q, sd;
                worth(n, extra, id, k, q, sd);
                const double up = extra.final == 3 && lift ? lift[id] : 0.0;
                double x = extra.final == 2 ? q : q - extra.lcb * (1.0 - extra.ease * up) * sd / std::sqrt(k) + bonus * up + (over ? extra.over * over[id] : 0.0f);
                if (n.slow >> id & 1) x -= extra.calmCost;
                if (x > high) high = x, best = id;
            }
            if (best >= 0) return best;
        }
        struct Rank {
            int both, visits;
            double q;
            float prior, own;
            auto operator<=>(const Rank&) const = default;
        };
        const auto rank = [&](int id) {
            const int twin = tree::twinOf(id), other = n.twins && (from >> twin & 1) ? twin : -1;
            return Rank{n.n[id] + (other >= 0 ? n.n[other] : 0), n.n[id], n.n[id] ? n.w[id] / n.n[id] : 0.0, n.prior[id] + (other >= 0 ? n.prior[other] : 0.0f), n.prior[id]};
        };
        int best = -1;
        for (int id = 0; id < PLACEMENTS; ++id)
            if ((from >> id & 1) && (best < 0 || rank(id) > rank(best))) best = id;
        return best;
    }
    // pick が手 id の点に足した分（混ぜた候補とビームの上乗せ。無ければ0）。値の平均にこれを足した物どうしを比べれば、上乗せは手選びと同じになる。
    static double extraPoint(const Node& n, const tree::Extra& extra, int id, const float* lift, float promise, const float* over) {
        if (extra.lent && n.n[id] > 0 && (extra.final == 1 || extra.final == 3)) { // （席は、値の平均にこの分を足して比べるので、平均が動いた分も入れる）
            double k, q, sd;
            worth(n, extra, id, k, q, sd);
            const double moved = q - n.w[id] / n.n[id], slow = n.slow >> id & 1 ? extra.calmCost : 0.0f, more = over ? extra.over * over[id] : 0.0f;
            if (extra.final == 1 || !lift) return moved + more - slow;
            const double bonus = promise <= 0 && extra.back >= 0 ? extra.back : extra.bonus + extra.big * std::max(0.0f, promise - 0.5f);
            return moved + extra.lcb * extra.ease * lift[id] * sd / std::sqrt(k) + bonus * lift[id] + more - slow;
        }
        const double k = n.n[id];
        if (extra.final != 1 && extra.final != 3) return extra.final == 2 && (n.slow >> id & 1) ? -extra.calmCost : 0.0f;
        const double slow = n.slow >> id & 1 ? extra.calmCost : 0.0f, more = over ? extra.over * over[id] : 0.0f;
        if (extra.final == 1 || !lift || k < 1) return more - slow;
        const double bonus = promise <= 0 && extra.back >= 0 ? extra.back : extra.bonus + extra.big * std::max(0.0f, promise - 0.5f);
        const double q = n.w[id] / k, sd = std::sqrt(std::max(1e-4, n.w2[id] / k - q * q));
        return extra.lcb * extra.ease * lift[id] * sd / std::sqrt(k) + bonus * lift[id] + more - slow;
    }
};

inline Search::Search(Evaluator& evaluator, const SearchParams& p) : params(p), impl(std::make_unique<Impl>(evaluator)) {
    impl->table.resize(impl->tableBits = p.tableBits);
    if (p.threads > 1) impl->shareParts();
}
inline Search::~Search() = default;

inline void Search::clear() {
    impl->halt();
    impl->style.clear(), impl->table.clear(), impl->serial = 0, impl->turnNo = 0, impl->any = false, impl->lentHave = false, impl->extra.lent = nullptr;
    if (impl->extra.rail) impl->extra.rail->clear();
}

inline Decision Search::decide(const Root& root) {
    Impl& m = *impl;
    m.count = Decision{};
    std::chrono::steady_clock::time_point until;
    if (m.extra.deadline > 0) until = std::chrono::steady_clock::now() + std::chrono::microseconds(int64_t(m.extra.deadline * 1000.0));
    if (!m.prepare(root, params)) return m.count;
    if (m.own < 0) {
        m.leave();
        throw std::runtime_error("木：手番の席が組を持っていない根で decide を呼んだ");
    }
    try {
        ++m.turnNo;
        m.count.carried = m.table[m.own].visits;
        if (const int n = m.table[m.own].lost ? 0 : std::max(0, params.simulations)) {
            const int done = m.run(params, n, m.extra.deadline > 0 ? &until : nullptr);
            m.count.simulations = done;
        }
    } catch (...) {
        m.leave();
        throw;
    }
    const tree::Node n = m.table[m.own].whole();
    int id = Impl::pick(n, m.extra, m.rootLift, m.rootPromise, m.rootOver);
    if (m.extra.rail && !n.lost) {
        try {
            id = m.judge(params, id);
        } catch (...) {
            m.leave();
            throw;
        }
    }
    Decision d = m.count;
    d.id = id;
    d.value = n.lost ? 0.0f : float(n.mean());
    for (int id = 0; id < PLACEMENTS; ++id)
        d.move[id] = {n.n[id], n.n[id] ? float(n.w[id] / n.n[id]) : 0.0f, n.prior[id], bool(n.dead >> id & 1), m.rootCalm[id], m.extra.over > 0 ? m.rootOver[id] : 0.0f, n.slow >> id & 1 ? m.extra.calmCost : 0.0f};
    if (m.extra.early != 0) {
        Feat f;
        makeFeat(view(root.world, root.seat), f); // （m.views は試行で深い節の物に替わる）
        d.id = tree::swayed(d, f, m.extra.early > 0, m.extra.lean);
    }
    m.leave();
    return d;
}

inline void Search::think(const Root& root, int simulations) {
    Impl& m = *impl;
    m.count = Decision{};
    if (!m.prepare(root, params)) return;
    try {
        if (m.own < 0 || !m.table[m.own].lost) m.run(params, std::max(0, simulations));
    } catch (...) {
        m.leave();
        throw;
    }
    m.leave();
}

} // namespace juraic::net
