#pragma once
// 1局の本当の状態（World）と、ある席から見える物（View）。
//
// 物理は ai/duel.h の Duel を実際に進めるだけで、式の写しを作らない。
// World には見えない物（相手がまだ固定していない置き先、先のツモ、おじゃまの落ちる列の種）が入っている。
// View にはそれらが入らない。特徴（net/feat.h）と木の鍵（viewKey）は View しか受け取れない。
//
// この口（名前・引数・意味）は決まり。中身は net/world_impl.h に書く。
#include "ai/duel.h"
#include "net/types.h"
#include <filesystem>
#include <optional>
#include <vector>

namespace juraic::net {

// 規則の組。数を書く場所はここの実装1か所（world_impl.h の Setup::make）。
//   RealOld : 前の時計。recordedRules、cancel=true、nextFrames 10、マージン 96秒から32秒ごと
//   Public  : 対局の再生。RealOld と同じで、nextFrames だけ 11
//   Real    : 実機の通信対戦・自己対戦・対戦。RealOld に、nextFrames 11・着地の残りの下限1・早い確定（overNetwork）・マージン95秒
enum class Physics : uint8_t { RealOld, Public, Real };
struct Setup {
    Rules rules;
    Timing timing;
    Physics physics = Physics::Real;
    int dropSeat = -1; // Seat with a quick drop button.
    static Setup make(Physics p);
    // 対戦器・実機の観測が渡す規則と時計をそのまま使う（置く時刻は表から引けるかを確かめる）。
    static Setup of(const Rules& rules, const Timing& timing);
};

// 出現からのフレーム数。確かめ＝最初に消えるかを見るフレーム（S + check）、固定＝S + lock。
struct Way {
    int16_t check = 0, lock = 0, soft = 0; // check 0：道が無い
};
// 経路の表（ways.bin）を、folder から開く。置き場の既定は lv50。
// searchAgain：この源の表でも、中の見本を探し直して確かめる。
bool loadWays(const std::filesystem::path& folder, std::string& error, bool searchAgain = false);
// 今の組を、出た瞬間から置き方 id へ最速で運ぶ道。表に無い時（表のどれとも違う時計など）だけ探して、結果を覚えておく（スレッドごと）。
// timing.nextFrames・確定の規則など、経路に効かない値の違いでは表を外さない。
Way wayOf(const GameField& field, int id, const Setup& setup);

// 相手の組が空中の間（固定のフレームを過ぎるまで）、相手に見せる「置く前の姿」。
struct Before {
    bool on = false;
    GameField field;
    Scoring scoring;
    ChainState chain;
    int moves = 0;
    int64_t spawn = 0, lock = 0;
    int id = -1; // 本当の置き先（見せない）
};

struct World {
    const Setup* setup = nullptr;  // 局の外に1つ。World より長生きする
    ai::Duel d;                    // d.rules・d.timing は setup の物を指す
    Before before[2];
    const Pair* seen = nullptr;    // 見えている組（通し番号0から）。World より長生きする
    int known = 0;                 // うち見えている数。見えていない組を誰かが手に持ったら増える
    uint64_t hidden = 0;           // 見えない物（known 以後のツモ、端数のおじゃまの列）の種
    int fanAt = -1;                // 通し番号 fanAt の組（known 以後の時だけ）は、hidden から引かずに fan にする。-1：切
    Pair fan{};
    // 追加の読み取りが入の時だけ（切の時は、どれも空のまま）。
    bool knownOrder = false; // 網でも分かっている列を使う
    bool fatalOrder = false; // knownOrder の時、欄 side::fatal も分かっている列で判じる。木の中では、使う重みの Evaluator::fatalOrder が決める（外から入れた値は使わない）
    bool beyond = false;              // known が窓より先まである。木の中では本物の組で進め、網と鍵には窓までしか見せない
    bool farShown = false; // beyond の時、窓の先の組（帯の8組まで）を網と鍵にも見せる。先の組を見て学んだ重みだけに使う
    std::optional<std::array<uint8_t, W>> order[2]; // その席に次に降る端数のおじゃまの列の順。redraw でも消さない
    int8_t held = -1; // この席の空中の組は、確かめの少し前まで手元に見えている（env::heldWay）。-1：両席とも、道の表の固定のとおり
    int16_t loose = 0; // 席 held がまだ次の組を持っていない時：その組が出たのは、World が出すフレームより何フレーム早い事があり得るか（標本で見る相手の時刻の幅）
};

// 局の始め（両席とも最初の組が出る前）。
World startWorld(const Setup& setup, const Pair* pairs, int known, uint64_t hidden);

// 通し番号 index の組。known より先は hidden から決まる（両席で同じ組、同じ hidden なら同じ組）。
Pair pairAt(const World& w, int index);
// その席が手に持っている組（操作中の時だけ意味がある）。
Pair handOf(const World& w, int seat);

// 見えない物を全部引き直す（訪問のたびに呼ぶ）。置き先が未公開の相手の組はそのまま。
void redraw(World& w, uint64_t hidden);

// 出来事を進め、新しい組が出た席（ビット i）が決まった所で止まる。0：局が終わった（w.d.state）。
// 戻った時、w.d.frame − 1 がその組の S。見えていない組を手に持った席があれば known を増やす。
int advance(World& w);
// until（このフレームより前を全部済ませる）で止まる形。0：until に着いたか、局が終わった。
int advanceUntil(World& w, int64_t until);

// 操作中の席の組を置く（最速の道）。way を渡すとその時刻を使う（対局の再生：記録の固定・確かめのフレーム）。
void put(World& w, int seat, int id);
void putWay(World& w, int seat, int id, const Way& way);

// ある席の組が出た瞬間に、その席から見える物。
struct View {
    int seat = 0;
    int64_t S = 0;       // この席の組が動かせるようになったフレーム
    const Setup* setup = nullptr;
    // 見える状態だけの Duel：相手の組が空中なら、相手は操作中で「置く前の姿」。乱数の種は 0。
    // この Duel を進めても（相手は新しい手を打たない）、見えない物は使われない。
    ai::Duel pub;
    int64_t opSpawn = 0; // 相手が操作中の時、その組の S
    Pair band[BAND];     // 自分の帯：今・次・…。見えていない所は {0, 0}
    Pair opPairs[3];     // 相手の操作中の組（無ければ {0,0}）・次・次の次
    int bandCount = 0;   // 帯で見えている数
    // 窓の先まで分かっている組（今の組から。World::beyond の時だけ）。ビームだけが読む。網の入力と木の鍵には入れない
    static constexpr int AHEAD = 64; // （攻めが降るまでに置ける組より多い数）
    Pair ahead[AHEAD];
    int aheadCount = 0;
    // Public pairs from the first cycle, packed in deal order.
    std::array<uint8_t, TSUMO_PAIRS> dealt{};
    int past = 0;
    // 次に降る端数の列。ビームと、knownOrder が真の時だけ網も使う。
    std::optional<std::array<uint8_t, W>> order;
    // Subsequent drops use pub.columns.
    std::optional<std::array<uint8_t, W>> opOrder; // 相手に次に降る分の順
    bool knownOrder = false;
    bool fatalOrder = false; // World::fatalOrder の写し
    // The tree plays known drops even when the evaluator cannot see them.
    static uint64_t treeOrderKey(bool known, bool fatal, const std::optional<std::array<uint8_t, W>>& own,
                                 const std::optional<std::array<uint8_t, W>>& other) {
        const uint64_t key = orderKey(true, known && fatal, own, other);
        return known || !key ? key : key | (1ull << 63);
    }
    uint64_t orderKey() const { return orderKey(knownOrder, fatalOrder, order, opOrder); }
    static uint64_t orderKey(bool knownOrder, bool fatalOrder, const std::optional<std::array<uint8_t, W>>& order, const std::optional<std::array<uint8_t, W>>& opOrder) {
        if (!knownOrder || (!order && !opOrder)) return 0;
        uint64_t key = 1;
        for (const auto* o : {&order, &opOrder}) {
            key = key << 1 | uint64_t(o->has_value());
            if (*o) for (uint8_t x : **o) key = key << 3 | x;
        }
        return fatalOrder ? key ^ 0x464154414C000000ull : key;
    }
    int8_t held = -1; // World::held の写し（網の入力の、空中の組の時刻に使う。木の鍵には入れない）
    int loose = 0;    // 相手がまだ次の組を持っていない時の、World::loose
    int behind = 0;   // 相手の組が最後に手元に見えていたのは、S の何フレーム前か（net/search.h の Root::rivalBehind。根だけ）
};
// 前提：seat は操作中で、その組はちょうど今（w.d.frame − 1）出た。両席が同時に出た時、相手は「操作中・置く前」に見える。
// ahead：窓の先の組（View::ahead）も写す。木の途中の節は使わないので、偽でよい。
View view(const World& w, int seat, bool ahead = true);

// 木の鍵：View の中の意味のある値だけの128ビットの要約。S そのものは入れず、時刻は S からの差で入れる
// （レートが変わるまでのフレームは入る）。見えない物が違うだけの World からは必ず同じ鍵になる。
struct Key {
    uint64_t a = 0, b = 0;
    bool operator==(const Key&) const = default;
};
Key viewKey(const View& v);
// anyOrder：まだ誰の手にも無い組（帯と相手の組の2つ目から）の、軸と子の並びを見ない鍵。並びは、手に来るまで何にも効かない。
// slack：0 でなければ、実機で必ず起きる細かいずれを見ない鍵。端数の点は SLACK_POOL 点ごとにまとめ（下入力の点は、道の表と1点ほどずれる）、
//   静かな局面（お互いに向かう物が無く、相手が連鎖中でもこれから消えもしない）では、相手の時刻を slack フレームごとにまとめる。
constexpr int SLACK_POOL = 35;
Key viewKey(const View& v, bool anyOrder, int slack = 0);

} // namespace juraic::net

#include "net/world_impl.h"
