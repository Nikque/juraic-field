#pragma once
// 実機の標本から World（net/world.h）を出来事で進める部品。
//
// 作り：標本から席ごとの「事実」（組が出た時刻・置いた手と固定の時刻・降った列・予告に攻めが見えた時刻）だけを取り出して控え、
// 少し前の姿（控えの World）から事実を順に当てて Duel に進めさせる。事実が後から分かっても（相手の時計の遅れ、標本の抜け）、
// 当て直すだけで正しいフレームに入る。標本は1つずつ feed に渡す。後の標本を見る口は無い。
//
// 番号の約束（実機の記録で確かめた物）
//   標本の時計 c（count108）に見える物は、フレーム c − 1 まで済ませた姿（これから進めるのがフレーム c）。
//   組が手に入った標本の時計＝その組の S（最初にボタンが効くフレーム）。手元から消えた標本の時計 − 1＝固定。
//   盤の物の段階が1になった標本の時計 − 1＝波の始まり。段階8の標本の時計 − 1＝連鎖（着地）の終わり D。降った物は D の2つ後の標本に見える。
//   次の組は D ＋ 11（画面側の観測は D を1つ後ろに数えて 10 と書くが、同じ事。道の表の「確かめ」とは 11 で合う）。
//   攻めは、攻めた席の時計で出発して相手の予告に見え、受けた席の時計でその24F後に着く。
//
// 2つの席の時計は同じ番号（同じ0から始まる）。相手の時計は遅れて届くことがあり、World は両方が分かっている所（小さい方の時計）まで
// 事実で進め、その先は自席の事実だけを当てて、相手は「新しい手を打たない」として進める。
#include "net/rival_reach.h"
#include "net/search.h"
#include "play/memory/primary_play14.h"
#include <deque>
#include <memory>
#include <optional>
#include <vector>

namespace juraic::net::real {

using play::realgame::OwnedPublicPose14;
using play::realgame::PrimaryObserver14;
using play::realgame::PrimarySample14;
using play::realgame::PrimarySeat14;
using play::realgame::PrimaryWindow14;

// 直した事の種類。番号の小さい方（TIMES 未満）は時刻だけの直し（出来事の届いた時刻に合わせた物）、残りは観測の値での作り直し。
enum class Fix : uint8_t {
    CheckAt,   // 着地の終わり（最初の波）の時刻を、見えた時刻に合わせた
    SpawnAt,   // 出現の時刻を、見えた時刻に合わせた
    LandAt,    // 攻めの到着の時刻を、受けた席の時計で見えた時刻＋24F に合わせた
    TIMES,
    Board = TIMES, // 出た組の盤
    Score,         // 出た組の点・端数・全消しの待ち
    Ledger,        // 予告の内訳
    Force,         // 組が出たのに、World の席はまだ前の手の途中だった
    Restart,       // 局の途中から、観測で作り直した
    COUNT,
};
constexpr int FIXES = int(Fix::COUNT);
inline const char* fixName(int k) {
    static const char* names[] = {"着地の終わりの時刻", "出現の時刻", "到着の時刻", "盤", "点", "予告の内訳", "途中を打ち切り", "作り直し"};
    return names[k];
}

// 予告の3つの内訳（読めた席の1標本ぶん）。
struct Tray {
    int confirmed = 0, pending = 0, flying = 0;
    bool operator==(const Tray&) const = default;
};
inline Tray trayOf(const PrimarySeat14& s) { return {s.trayConfirmed, s.trayPending, s.trayFlying}; }
inline Tray trayOf(const Incoming& in) { return {in.confirmed, in.pending, in.flying()}; }

// 固定の前の盤 before に組 pair を置いて連鎖させると after になる置き方。
struct Solved {
    int id = -1;       // 選んだ置き方。-1：無い
    uint32_t ids = 0;  // after になる置き方の全部（ビット）
    int answers = 0;   // 結果（ちぎり・波の長さ・点）の違う答えの数。1：盤だけで決まる
    bool byPose = false; // 答えが2つ以上あり、最後に見えた位置で決めた
    int split = 0, lockY = 0, waves = 0;
    std::array<int16_t, 20> frames{}; // 波ごとのフレーム数
    int first = 0;                    // 最初の波の点
    int spread = 0;                   // 答えが2つ以上ある時の、連鎖の長さ（全部の波のフレーム数）の違い
};
inline Solved solvePut(const GameField& before, Pair pair, const GameField& after, const Rules& rules, const Timing& timing, int last, unsigned allowed = ~0u, bool gap = false) {
    struct Way1 {
        int id, split, waves, points;
        decltype(Solved::frames) frames;
        int top;
    };
    std::array<Way1, PLACEMENTS> found{};
    int count = 0, shortest = 0, longest = 0;
    const unsigned legal = legalPlacements(before) & allowed;
    for (int id = 0; id < PLACEMENTS; ++id) {
        if (!(legal >> id & 1)) continue;
        PlayerCore core;
        core.field = before;
        const PlaceResult r = juraic::place(core.field, placement(id), pair);
        Incoming none;
        ChainState chain;
        WaveReport w;
        decltype(Solved::frames) frames{};
        int total = 0;
        while (chainWave(core, none, rules, 70, chain, w)) {
            if (chain.chains <= int(frames.size())) frames[size_t(chain.chains - 1)] = int16_t(w.frames(timing));
            total += w.frames(timing);
        }
        if (!(core.field == after)) continue;
        if (gap) total += timing.lockToCheck(r.split, r.lockY);
        shortest = count ? std::min(shortest, total) : total, longest = std::max(longest, total);
        found[size_t(count++)] = {id, r.split, chain.chains, core.scoring.score, frames, r.lockY};
    }
    Solved s;
    s.spread = longest - shortest;
    int best = -1;
    for (int k = 0; k < count; ++k) {
        s.ids |= 1u << found[size_t(k)].id;
        bool fresh = true;
        for (int j = 0; j < k; ++j)
            fresh = fresh && !(found[size_t(j)].split == found[size_t(k)].split && (found[size_t(j)].top >= 12) == (found[size_t(k)].top >= 12) && found[size_t(j)].waves == found[size_t(k)].waves &&
                               found[size_t(j)].points == found[size_t(k)].points && found[size_t(j)].frames == found[size_t(k)].frames);
        s.answers += fresh;
        if (best < 0 || found[size_t(k)].id == last) best = k;
    }
    if (best < 0) return s;
    s.id = found[size_t(best)].id, s.split = found[size_t(best)].split, s.waves = found[size_t(best)].waves, s.lockY = found[size_t(best)].top;
    s.byPose = s.answers > 1 && s.id == last;
    if (s.waves) {
        PlayerCore core;
        core.field = before;
        juraic::place(core.field, placement(s.id), pair);
        Incoming none;
        ChainState chain;
        WaveReport w;
        while (chainWave(core, none, rules, 70, chain, w)) {
            if (chain.chains == 1) s.first = w.points;
            if (chain.chains <= int(s.frames.size())) s.frames[size_t(chain.chains - 1)] = int16_t(w.frames(timing));
        }
    }
    return s;
}

// 手に入った組1つについて分かっている事実。
struct PairFact {
    // 出現（S）。標本が続いていれば lo == hi。続いていなければ、その間のどこか。
    int64_t lo = -1, hi = -1;
    bool boardSure = false; // board（降った物も含む）の列が全部分かっている
    GameField board;
    bool scoreRead = false, bonusRead = false, bonus = false;
    int score = 0, pool = 0;
    bool late = false; // 出た標本が抜けて、動き始めてから見えた（点に下入力の分が混じるので、照らし合わせに使わない）
    bool joined = false; // 途中から見た相手の組：出たフレームは分からない（lo は、どの置き方もとっくに打ち終えられるほど前）
    int total = -1;    // 固定を見た標本の点（最初の波の分を除く）
    // 置いた手
    bool put = false;
    Solved solved;
    Pair hand{}; // 置いた組の色
    int64_t lockLo = -1, lock = -1, lockHi = -1; // 固定のフレーム（標本が続いていれば同じ。lockLo〜lockHi の間の、一番ありそうな所が lock）
    int64_t check = -1;             // 最初の波か着地の終わりのフレーム：固定と着地の時計から
    int64_t soonest = -1, latest = -1; // 同：標本の間のどこで横たわり、固定したとしても、soonest より早くも、latest より遅くもならない
    int64_t seenLo = -1, seenHi = -1; // 同：見えた物から（標本が続いていれば lo == hi）
    int64_t notBefore = -1;           // 同：この前にはまだ終わっていない（続いた標本で、終わりの印がまだ見えない）
    bool blind = false;               // 標本の抜けの間に、終わりの印が過ぎたかもしれない
    bool gapped = false;              // 固定が標本の抜けの中にあった
    bool uncertain = false;           // 抜けの後の静かな盤が、着地前か確かめ後かまだ分かっていない
    int64_t quietFirst = -1;          // 抜けの後に初めて盤が静か（印0）に見えた標本の時計
    int16_t minDelay = 0, maxDelay = 0; // 同じ盤になる置き方の、固定から確かめまでの最小・最大フレーム
    int soft = 0, rested = 0; // 下入力の点、固定までに横たわったフレーム数（0：横たわる所が見えなかった）
    GameField after; // 固定を見た標本の盤（連鎖の終わりの形）
    // 降った列（降り始めの標本で分かる）
    int fell = 0;
    int64_t fellAt = -1; // 降り始めが見えた標本の時計（降ったフレームは、その2つ前）
    std::optional<std::array<uint8_t, W>> order;
    ai::Duel::Columns columns{};
    std::optional<std::array<uint8_t, W>> coming; // 降る前に読めた、この手の後（降らなければ、その次）に降る列の順（乱数の読み取りが入の時だけ）
    int64_t next = -1; // 降り始めの列の数から、または盤が静かになった標本から出した、次の組の S（-1：出せない）
    // 降り始めか、盤が静かになった標本で分かる（置いた所を見ていない組でも）：D はこのフレームか、その前（-1：まだ）。次の組が出る時の盤（降った物も
    // 入る。列が決まらない物があれば、無い）と、その時に上に残っている、降る事が決まっているおじゃま（-1：読めていない）
    int64_t done = -1;
    std::optional<GameField> still;
    int left = -1;
};
// 予告に見えた攻め：見えたフレーム（受けた席の時計）。
struct ShownFact {
    int64_t at = -1;
    int amount = 0;
};
// 予告の内訳を観測の値に合わせる（時刻は World の番号）。
struct LedgerFact {
    int64_t frame = -1;
    Tray tray;
    std::array<Flight, Incoming::FLY> fly{};
    int flyCount = 0;
};

// 1つの姿：World と、相手の組が出た瞬間に相手から見えた姿、直した数。
struct Sim {
    World w;
    View rival;
    int64_t rivalAt = -1;
    int late = -1, lateCount = 0; // 相手の手の遅れの、この局で一番大きい物と、測れた組の数（net/search.h の Root::rivalDelay・rivalPairs）
    env::Lates lates;             // 同じ物の、遅れごとの数
    std::array<int, 2> loose{};   // いま着地・連鎖・降りの途中の手の終わりが、World の時刻よりどれだけ早い事があり得るか（見えた幅の分）
    int over = 0;                 // 同じ物の、相手の手の終わりがどれだけ遅い事があり得るか
    int64_t last = -1;            // 相手の次の組が出るのは、遅くてもいつか（-1：まだ、出るのを待つ間でない）
    int wide = 0;                 // 相手のいまの組が出たのは、spawnFrame から何フレーム後までの事があり得るか（見えた幅の分）
    std::array<int, FIXES> fixes{};
    int delay() const { return late < 0 ? -1 : late + wide; } // いまの組の spawnFrame から数えた時の、遅れ（Root::rivalDelay）
    int rebuilt() const {
        int n = 0;
        for (int k = int(Fix::TIMES); k < FIXES; ++k) n += fixes[size_t(k)];
        return n;
    }
    int timed() const {
        int n = 0;
        for (int k = 0; k < int(Fix::TIMES); ++k) n += fixes[size_t(k)];
        return n;
    }
};

// feed の答え：この標本で起きた事。
struct Step {
    bool playing = false;  // World が使える
    bool began = false;    // 新しい局
    bool restarted = false; // 局の途中から観測で作り直した
    int spawned = 0;       // 組が手に入った席（ビット）
    int locked = 0;        // 組を置いた席（ビット）
    int solvedLate = 0;    // うち、固定の次の標本で置き先が解けた席（ビット。固定の標本では盤がまだ前の形）
    int fell = 0;          // おじゃまが降り始めた席（ビット）
    bool pairs = false;    // 見えている組が増えた
    bool rules = false;    // 使う色の並びが変わった（根の規則が変わる。木を消す）
};

class RealWorld {
public:
    static constexpr int NEXT = 11; // 着地・連鎖の終わりから、次の組の S まで
    // 1〜5個のおじゃまが別々の列に1個ずつ降る（列は分からない）時の、降る時間の一番短い所と長い所。floors：降る前の列の高さ（garbageFloors）。
    // 14段目まで詰まった列の物は落ちない。全部がそういう列に向かう降り方もあり得れば、その時間（Timing::emptyDrop）も入れる。
    struct FallRange {
        int soonest, latest;
    };
    static FallRange fallRange(const int floors[W], int count, const Timing& timing) {
        int frames[W], full = 0;
        for (int x = 0; x < W; ++x) frames[x] = floors[x] <= 13 ? timing.garbageCell[floors[x]][x] : 0, full += !frames[x];
        std::sort(frames, frames + W);
        const int shake = timing.garbageShake[count], none = timing.emptyDrop[count];
        if (full == W) return {none, none};
        const int last = frames[W - 1] + shake;
        if (full < count) return {frames[count - 1] + shake, last};
        return {std::min(none, frames[full] + shake), std::max(none, last)};
    }
    // cancel：キャンセル有り（Ex）。lobby：通信の部屋（席ごとの組の列を別々に覚える）。next：試験のためだけに変える。
    explicit RealWorld(int me, bool cancel = true, bool lobby = true, int next = NEXT) : me_(me) {
        base_ = play::realgame::primaryRules14(cancel);
        clock_ = play::realgame::primaryTiming14(cancel);
        // 木と World の時計。着地の残りの下限は、自己対戦の時計（net::Setup::make の Real）と同じ1F。
        // 次の組まで 11F にすると makeFeat の glob.gap が立つが、重みはこの欄を見ない（学習で0にしてある）。
        treeClock_ = clock_, treeClock_.nextFrames = next, treeClock_.lockWait = 1;
        observer_ = PrimaryObserver14(base_, clock_);
        clear();
    }
    RealWorld(const RealWorld&) = delete;
    RealWorld& operator=(const RealWorld&) = delete;

    // 標本を1つ受け取る。made：実際には読んでいない、計算で埋めたフレーム（出来事には使わない）。
    Step feed(const PrimarySample14& s, bool made = false) {
        Step step;
        step.playing = ready();
        if (made) return step;
        step = {};
        if (fresh(s)) clear();
        PrimarySample14 cleanBuf;
        const PrimarySample14& sample = sanitizeOpponent(s, cleanBuf);
        watch(sample);
        if (!inRound(sample)) return step.playing = ready(), step;
        if (live_ && over_) over_ = false, lost_ = true; // （終わりの印が、局の途中で外れて読めただけだった。今の姿から作り直す）
        askReads(step);
        clash_ = same_ = listBad_ = false;
        for (int i = 0; i < 2; ++i)
            if (sample.seat[size_t(i)]) take(i, *sample.seat[size_t(i)], step);
        clashes_ = clash_ ? std::min(clashes_ + 1, 4) : same_ ? std::max(clashes_ - 1, 0) : clashes_;
        separate_ = clashes_ >= 2;
        recount();
        if (step.rules = colours(sample); step.rules) rebind(), recount();
        if (!live_) {
            if (!begin(sample)) return step;
            step.began = true, step.restarted = joined_;
        } else if (lost_) {
            step.restarted = restart();
            if (!step.restarted) return step;
        }
        settleLedger(sample);
        advance();
        step.playing = ready();
        return step;
    }

    // World が使える（局の中で、両席の組の列が同じ）。
    bool ready() const { return live_ && !over_ && !separate_ && !lost_; }
    bool overNetwork() const { return network_; }
    const char* whyNot() const { return !live_ ? "局の外" : over_ ? "局が終わった" : separate_ ? "両席の組の列が違う" : lost_ ? "見失って、まだ作り直せていない" : ""; }
    int me() const { return me_; }
    bool farReady() const { return listedOn_ && listedSome_ && !listBad_; }
    bool listedOn() const { return listedOn_; }
    uint32_t game() const { return game_; }
    int64_t tick(int seat) const { return track_[size_t(seat)].tick; }
    // 相手の組 pair が、手元に見えていた最後の標本の時計（まだ見えていない組なら、相手の最後の標本の時計）。組は、それより前のフレームには固定していない。
    int64_t heldAt(int pair) const {
        const Track& t = track_[size_t(1 - me_)];
        const PairFact* f = t.pairs > pair ? fact(1 - me_, pair) : nullptr; // （もう置いたが、置き先がまだ解けていない組）
        return f && f->put ? f->lockLo : t.tick;
    }
    // 相手の組 pair が手にある間の、最後に見えた姿と、その組を置く盤（降った物も入る。列が決まらない物があれば、空）。
    const GameField* rivalHand(int pair, env::InHand& hand) const {
        const Track& t = track_[size_t(1 - me_)];
        if (!t.poseRead || !t.beforeSure || t.pose.y < 0 || t.pose.y >= ROW_14 || (t.operating ? t.pairs : t.pairs - 1) != pair) return nullptr;
        hand.input = inputOn_ ? t.input : std::nullopt;
        hand.moved = t.moved;
        hand.pose = t.pose, hand.at = t.poseAt, hand.rested = int(std::max<int64_t>(0, t.poseAt - t.handAloft));
        hand.may = &t.unseen.may();
        return &t.before;
    }
    // 相手の空中の組の見え方を、根に書く。at：いま席が見ているフレーム。それより先まで進めた根は、そこまで固定が見えなかった時の物で、
    // それまでに相手の時計の遅れが1フレーム増えても作り直さずに済むように、1フレーム早く見ておく。
    void sight(Root& root, int64_t at) const {
        const World& w = root.world;
        const int64_t now = w.d.frame - 1;
        root.rivalBehind = int(std::clamp<int64_t>(std::min(now, at) - heldAt(w.d.player[1 - me_].nextPair - 1) + (now > at), -600, 600));
        if (root.rivalBehind >= env::HELD_LAST) root.past = pastOf(now - root.rivalBehind - 1);
    }
    // 両席の事実がそろっているフレーム（小さい方の時計の標本で見えている所）。
    int64_t bothKnown() const { return std::min(track_[0].tick, track_[1].tick) - 1; }
    const PairFact* fact(int seat, int pair) const {
        const auto& f = track_[size_t(seat)].pair;
        return pair >= 0 && size_t(pair) < f.size() ? &f[size_t(pair)] : nullptr;
    }
    // 追加の読み取りで知った物を捨てた回数（切られた・先の組の読み違いが直った）。減らない。増えたら、それで読んだ木も捨てる。
    uint32_t forgot() const { return forgot_; }
    // おじゃまの列が分からない状態から分かる状態へ変わった回数。減らない。
    uint32_t orderFound() const { return orderFound_; }
    int pairInPlay(int seat) const { return track_[size_t(seat)].pairs; }
    // World w の席 seat に次に降る端数の列の順。読めた後に、w の中でもう降っていれば、無い。
    std::optional<std::array<uint8_t, W>> comingOrder(const World& w, int seat, std::optional<ai::Duel::Columns>* columns = nullptr) const {
        const Track& t = track_[size_t(seat)];
        const ai::DuelPlayer& p = w.d.player[seat];
        const PairFact* f = fact(seat, t.orderFor);
        if (!f || !f->coming) return {};
        const int next = p.nextPair - (p.phase == ai::DuelPhase::Spawn ? 0 : 1); // 次の降りの前に置く組
        if (next != t.orderFor && !(next == t.orderFor + 1 && !p.dropped && f->fellAt < 0)) return {};
        if (columns) *columns = f->columns;
        return f->coming;
    }
    bool holding(int seat) const { return track_[size_t(seat)].operating; }
    int sureAbove() const { return std::max(0, track_[size_t(me_)].confirmed); } // 最後の標本の予告で、自席の上に確定していた個数（読めていない時は0）
    int knownPairs() const { return count_; }
    const Pair* pairs() const { return pairs_.data(); }
    const Setup& setup() const { return *setup_; }

    // 両席の事実がそろっている所（小さい方の時計）まで済ませた姿。
    Sim settled() const {
        Sim s = check_;
        run(s, bothKnown());
        return s;
    }
    // 今：自席の時計 c のフレームまで進めた姿（自席の組がこの標本で手に入ったなら、その組がちょうど出た所）。
    // 相手の時計が遅れている分は、相手が新しい手を打たないとして進める。
    // planned：自席の組が手にある時、決めた手をその道で置いた事にする（-1：置かない）。
    Sim now(int planned = -1, const Way* way = nullptr) const {
        Sim s = settled();
        run(s, track_[size_t(me_)].tick);
        if (planned >= 0 && way && way->check > 0 && s.w.d.state == RoundState::Playing) {
            const ai::DuelPlayer& p = s.w.d.player[me_];
            if (p.phase == ai::DuelPhase::Control && p.spawnFrame >= 0) putWay(s.w, me_, planned, env::notBefore(*way, p.spawnFrame, s.w.d.frame - 1));
        }
        return s;
    }
    // いま実機の画面の中にある姿：相手の時計が d 遅れている時、相手の出来事を d 遅らせて自席の時計まで進めた物。予告の照らし合わせに使う。
    Sim shown() const {
        Sim s = settled();
        const int64_t t[2] = {track_[0].tick, track_[1].tick};
        if (t[0] == t[1]) return s;
        const int late = t[0] < t[1] ? 0 : 1;
        delay(s.w, late, t[1 - late] - t[late]);
        run(s, t[1 - late] - 1, late);
        return s;
    }

    // 根：自席の手にある組が出た所（S）。標本が続いていれば S は今（その組のボタンを、これから押すフレーム）。
    // 出た標本が抜けていた時は、出たフレームまで戻した姿を渡す。late：S から今までのフレーム数。
    bool spawnedRoot(Root& root, int* late = nullptr) const {
        if (!ready() || !holding(me_)) return false;
        Sim s = now();
        if (s.w.d.state != RoundState::Playing || s.w.d.player[me_].phase != ai::DuelPhase::Control) return false;
        const int64_t S = s.w.d.player[me_].spawnFrame, gone = s.w.d.frame - 1 - S;
        if (late) *late = int(gone);
        if (gone > 0) {
            if (check_.w.d.frame > S) return false;
            s = check_, run(s, S);
            if (s.w.d.player[me_].phase != ai::DuelPhase::Control || s.w.d.player[me_].spawnFrame != S || s.w.d.frame != S + 1) return false;
        }
        fill(root, s);
        return true;
    }
    // 根：自分の手 id を道 way で置いた後（まだ手にある組に、決めた手を当てた姿）。
    bool plannedRoot(int id, const Way& way, Root& root) const {
        if (!ready() || !holding(me_)) return false;
        const Sim s = now(id, &way);
        if (s.w.d.state != RoundState::Playing || s.w.d.player[me_].phase == ai::DuelPhase::Control) return false;
        fill(root, s);
        return true;
    }
    // 根：今の姿（自席は置いた後・連鎖中・降っている間のどれか。組を持っている時は偽）。
    bool currentRoot(Root& root) const {
        if (!ready() || holding(me_)) return false;
        const Sim s = now();
        if (s.w.d.state != RoundState::Playing || s.w.d.player[me_].phase == ai::DuelPhase::Control) return false;
        fill(root, s);
        return true;
    }

    // now() の World を、呼ぶ側が先へ進めた物 w（自席は、手を置くなど変えてあってよい）の、相手の次の組の出るフレームを直す：World だけを進めると、
    // 見えた幅の分（Sim::loose）が落ちて、出るのが遅くなる。まだ出ていなければ、幅を w に書く（World::loose。木が、出た時に引く）。
    // 戻り値：幅を持ったまま、同じフレームまで進めた姿。
    Sim lead(World& w) const {
        Sim s = settled();
        run(s, std::max(track_[size_t(me_)].tick, w.d.frame - 1));
        ai::DuelPlayer& q = w.d.player[1 - me_];
        const ai::DuelPlayer& p = s.w.d.player[1 - me_];
        if (w.d.state != RoundState::Playing || s.w.d.state != RoundState::Playing || s.w.d.frame != w.d.frame || !(p.field == q.field)) return s;
        const bool out = p.phase == ai::DuelPhase::Control, waits = q.phase == ai::DuelPhase::Spawn;
        if (out && q.phase == ai::DuelPhase::Control && p.nextPair == q.nextPair) q.spawnFrame = p.spawnFrame;
        else if (out && waits && p.nextPair == q.nextPair + 1) q = p, w.known = std::max(w.known, std::min(count_, windowKnown(w.d)));
        else if (waits && p.phase == ai::DuelPhase::Spawn && p.nextPair == q.nextPair) q.at = std::min(q.at, p.at);
        w.loose = p.phase == q.phase && !out ? int16_t(s.loose[size_t(1 - me_)]) : int16_t(0);
        return s;
    }
    // フレーム upTo まで済ませた姿（Root::past）。自席の手にある組を、その後に置いたと分かっていれば、置いておく（時刻は本当の物）。
    World pastOf(int64_t upTo) const {
        Sim s = check_;
        run(s, upTo);
        s.w.d.frame = std::min(s.w.d.frame, upTo + 1); // （途中から作り直した所より前には戻せない：相手の組はその前から手にあるので、時計だけを戻す）
        if (const ai::DuelPlayer& p = s.w.d.player[me_]; s.w.d.state == RoundState::Playing && p.phase == ai::DuelPhase::Control)
            if (const PairFact* f = fact(me_, p.nextPair - 1); f && f->put && f->solved.id >= 0) place(s, me_, *f);
        return s.w;
    }

    // 席 seat の次の出現まで、いま分かっている事だけで進めた見込み（どちらの席も新しい手を打たない）。
    struct Ahead {
        bool ok = false;
        int64_t spawn = -1, end = -1; // 次の出現と、連鎖（着地）の終わり
        GameField board;
        int fell = 0; // それまでに降る個数
        Key key;      // その席から見た鍵（net/world.h）
    };
    Ahead ahead(int seat) const {
        Sim s = settled();
        run(s, track_[size_t(me_)].tick);
        return aheadOf(s, seat);
    }
    Ahead aheadOf(const Sim& from, int seat) const {
        Ahead a;
        Sim s = from;
        const ai::DuelPlayer& p = s.w.d.player[seat];
        if (p.phase == ai::DuelPhase::Control) return a;
        const int fallen = p.fallen, pair = p.nextPair;
        for (int k = 0; k < 4096 && s.w.d.state == RoundState::Playing; ++k) {
            const int bits = advanceUntil(s.w, s.w.d.frame + 100000);
            window(s.w);
            if (bits >> seat & 1) break;
            if (!bits) return a;
        }
        if (p.nextPair != pair + 1 || p.phase != ai::DuelPhase::Control) return a;
        a.ok = true, a.spawn = p.spawnFrame, a.end = p.settleFrame, a.board = p.field, a.fell = p.fallen - fallen;
        a.key = viewKey(view(s.w, seat));
        return a;
    }

    // いまの観測から作り直す（呼ぶ側が World を疑う時・試験）。偽：観測が使えない。
    bool rebuild() { return live_ && !over_ && restart(); }

    // 数え物（局の中の合計は Sim::fixes）。
    struct Counts {
        int64_t rounds = 0, joined = 0, restarts = 0, puts[2]{}, unsolved[2]{}, many[2]{}, byPose[2]{}, unsureBefore[2]{}, solvedLate[2]{}, ledgerFixes = 0, lostPairs = 0;
    } counts;
    int64_t checkFrame() const { return check_.w.d.frame; }

private:
    struct Track {
        std::optional<uint8_t> input;
        bool moved = false;
        bool have = false, operating = false, beforeSure = false, poseRead = false, slid = false;
        bool busy = false; // 前の標本で、組が手に無く、盤が動いていた
        int falls = 0;     // 続けて「降っている」印だった標本の数（標本が抜けた後の初めの1つは、2と数える）
        int64_t tick = -1;
        int pairs = 0, garbage = -1;
        uint32_t phase = 0;
        GameField before;
        bool rawHave = false, rawFromOperating = false; // 相手席の仮置き判定に使う基準盤（rawFromOperating：操作中に拾った盤）
        int rawPairs = -1;
        GameField raw;
        Pair hand{};
        PairControl pose;
        int64_t lay = -1, ground = -1, poseAt = -1; // lay：横たわり始めた時計
        int64_t aloft = -1; // 着地の時計がまだ動いていないと分かる、最後の標本の時計（標本の間で段に触れると、横たわるのが見えないまま動き出す）
        int64_t handAloft = -1; // rivalHand だけの着地の時計の基準（回転・床蹴りで進める。aloft は変えない）
        bool restless = false;
        env::Unseen unseen; // 相手の組の、見えた姿の続きと合う姿（rivalHand だけが使う）
        int scoreAt = -1, scoreLast = -1; // 組が出た時と、前の標本の点
        int flying = 0, landed = 0, confirmed = -1;
        bool trayRead = false;
        PrimaryObserver14::FallColumns fall;
        int orderFor = -1; // 次に降る列の順が最後に読めたのは、どの組の後の降りの分か（PairFact::coming）
        int randomMiss = 0; // Count missing seeds on distinct ticks since the last installed order.
        std::vector<PairFact> pair;
        std::vector<ShownFact> shown;
        std::vector<LedgerFact> ledger;
        int differs = 0; // 予告の内訳が続けて違った標本の数
        PairFact& at(int k) {
            if (int(pair.size()) <= k) pair.resize(size_t(k) + 1);
            return pair[size_t(k)];
        }
    };
    static constexpr int KEEP = 90, MOVE = 150, RANDOM_MISS = 3; // 控えの姿は、KEEP フレーム前から後の事実を当て直せるように置く
    static constexpr size_t PAIRS = 4096;

    int me_;
    Rules base_;
    Timing clock_, treeClock_;
    std::vector<std::unique_ptr<Setup>> setups_; // 渡した根の World が指しているので、消さずに同じ物を使い回す（色の並び×通信の有無だけある）
    Setup* setup_ = nullptr;
    std::array<Track, 2> track_;
    std::vector<Pair> pairs_;
    std::vector<uint8_t> learned_;
    int count_ = 0; // 抜けなく分かっている組の数
    struct Own { // 席ごとに、窓か手の中で見た組と、続けて同じに読めた標本の数（2まで）
        Pair pair{EMPTY, EMPTY};
        int times = 0;
    };
    std::array<std::vector<Own>, 2> own_;
    int clashes_ = 0; // 両席の組が違った標本の続き（2つで separate_。合った標本で戻る）
    bool clash_ = false, same_ = false, listBad_ = false; // この標本で：違った・合った・先の列を捨てた
    bool listedOn_ = false, randomOn_ = false, inputOn_ = false; // 追加の読み取りの設定（最後の標本で見た物）
    uint32_t forgot_ = 0, orderFound_ = 0;
    int cycleStart_ = -1;
    bool listedSome_ = false; // 先の列だけで知った組を持っているかもしれない
    bool separate_ = false, network_ = false, live_ = false, over_ = false, joined_ = false, lost_ = false;
    uint64_t generation_ = 0;
    uint32_t game_ = 0;
    std::array<bool, MAX_COLORS + 1> colour_{};
    Sim check_; // 控えの姿
    PrimaryObserver14 observer_;
    ai::Observation seenObservation_;
    bool observed_ = false;
    std::array<int, 2> trayLast_{-1, -1};

    // ---- 局の切れ目 ----------------------------------------------------------------------------------------------
    void clear() {
        track_ = {};
        cycleStart_ = -1;
        pairs_.assign(0, {}), pairs_.reserve(PAIRS), learned_.assign(0, 0), count_ = 0;
        separate_ = live_ = over_ = joined_ = lost_ = clash_ = same_ = listBad_ = listedSome_ = false;
        clashes_ = 0;
        for (auto& own : own_) own.clear();
        colour_ = {};
        observed_ = false;
        makeSetup();
    }
    bool fresh(const PrimarySample14& s) const {
        if (s.generation != generation_) return true;
        for (size_t i = 0; i < 2; ++i) {
            if (!s.seat[i] || !track_[i].have) continue;
            const OwnedPublicPose14& p = s.seat[i]->pose;
            if (int64_t(p.count108) < track_[i].tick || int(p.lockedPairs) < track_[i].pairs) return true;
        }
        return false;
    }
    // 観測の部品にも同じ標本を渡しておく（途中から作り直す時にだけ使う）。
    void watch(const PrimarySample14& s) {
        generation_ = s.generation;
        std::array<int, 2> waiting{0, 0};
        for (size_t i = 0; i < 2; ++i) {
            if (s.seat[i]) trayLast_[i] = s.seat[i]->noticeKnown ? s.seat[i]->notice : -1;
            if (trayLast_[i] >= 0) waiting[i] = trayLast_[i];
        }
        observed_ = observer_.observe(s, me_, waiting, seenObservation_);
    }
    bool inRound(const PrimarySample14& s) {
        bool any = false;
        for (const auto& seat : s.seat) {
            if (!seat) continue;
            any = true;
            if (PrimaryObserver14::playing(seat->pose) || PrimaryObserver14::ready(seat->pose)) continue;
            over_ = over_ || live_;
            return false;
        }
        return any;
    }
    bool begin(const PrimarySample14& s) {
        if (!track_[0].have || !track_[1].have) return false;
        if (separate_) return false;
        network_ = s.overNetwork;
        makeSetup();
        recount(); // （色が決まった後の規則で、見ていない組を埋め直す）
        // 初めから：どちらの席もまだ組を持っていない（または1組目がちょうど出た）
        const bool opening = track_[0].pairs == 0 && track_[1].pairs == 0 && track_[size_t(me_)].tick <= clock_.firstSpawn && track_[size_t(1 - me_)].tick <= clock_.firstSpawn;
        if (!opening) {
            joined_ = true, check_.late = -1, check_.lateCount = 0, check_.lates = {};
            if (!restart()) return false;
            ++counts.joined;
        } else {
            if (count_ < 1) return false;
            check_ = Sim{};
            check_.w = startWorld(*setup_, pairs_.data(), count_, hidden());
        }
        live_ = true, over_ = false, ++game_, ++counts.rounds;
        return true;
    }
    uint64_t hidden() const {
        uint64_t h = 0x9E3779B97F4A7C15ull * (uint64_t(game_) + 1);
        return splitmix64(h);
    }

    // ---- 規則と時計（使う色が分かるたびに作り直す）----------------------------------------------------------------
    void makeSetup() {
        const Rules& rules = base_;
        Rules mine = rules;
        if (colour_ != std::array<bool, MAX_COLORS + 1>{}) PrimaryObserver14::coloursInPlay(colour_, mine);
        const Timing timing = network_ ? juraic::overNetwork(treeClock_) : treeClock_;
        for (const auto& one : setups_)
            if (one->rules.palette == mine.palette && one->rules.marginSeconds == mine.marginSeconds && one->timing == timing) {
                setup_ = one.get();
                return;
            }
        setups_.push_back(std::make_unique<Setup>(Setup::of(mine, timing)));
        setup_ = setups_.back().get();
    }
    bool colours(const PrimarySample14& s) {
        const auto was = colour_;
        for (const auto& seat : s.seat)
            if (seat) PrimaryObserver14::coloursOf(seat->field, colour_);
        for (size_t k = 0; k < pairs_.size(); ++k)
            if (learned_[k]) colour_[size_t(pairs_[k].axis)] = colour_[size_t(pairs_[k].child)] = true;
        colour_[0] = false;
        if (was == colour_ || !live_) return false;
        const auto palette = setup_->rules.palette;
        makeSetup();
        return palette != setup_->rules.palette;
    }
    void rebind() {
        const auto point = [&](ai::Duel& d) { d.rules = &setup_->rules, d.timing = &setup_->timing; };
        check_.w.setup = setup_, point(check_.w.d);
        check_.rival.setup = setup_, point(check_.rival.pub);
    }

    // ---- 組の列 --------------------------------------------------------------------------------------------------
    // learned_：0 まだ、1 先の列だけで知った、2 窓か手の中で見た。席 i が窓で見た組は own_ に残し、両席の同じ番号の組が違うかを見る。
    // 一度の読み違いは、後の標本の窓で直す。先の列は、食い違ったらその標本の分まで捨て、次の標本から受け直す。
    void learn(int i, int index, Pair p, bool sure, Step& step) {
        if (index < 0 || size_t(index) >= PAIRS || !p.axis || !p.child || (!sure && listBad_)) return;
        const auto differ = [](const Pair& a, const Pair& b) { return a.axis != b.axis || a.child != b.child; };
        if (sure) {
            for (auto& own : own_)
                if (int(own.size()) <= index) own.resize(size_t(index) + 1);
            // 比べるのは、両席とも2標本続けて同じに読めた組だけ（1標本だけの読み違いは、読み直すまで残るので、もう片方の席の標本ごとに「違う」と数えてしまう）
            Own& own = own_[size_t(i)][size_t(index)];
            own = {p, differ(own.pair, p) ? 1 : std::min(own.times + 1, 2)};
            if (const Own& his = own_[size_t(1 - i)][size_t(index)]; own.times >= 2 && his.times >= 2) (differ(his.pair, p) ? clash_ : same_) = true;
        }
        if (int(pairs_.size()) <= index) pairs_.resize(size_t(index) + 1, Pair{Cell(1), Cell(1)}), learned_.resize(size_t(index) + 1, 0);
        uint8_t& known = learned_[size_t(index)];
        if (known && !differ(pairs_[size_t(index)], p)) {
            if (sure) known = 2;
            return;
        }
        if (known) {
            if (!sure && known == 2) return dropListed(step); // （窓の方が確か）
            if (known == 1) dropListed(step);
            colour_ = {}; // （違っていた組の色を残さない。colours が、盤と分かっている組から数え直す）
            if (!sure) return;
        }
        pairs_[size_t(index)] = p, known = sure ? 2 : 1;
        listedSome_ |= !sure;
        step.pairs = true;
    }
    void dropListed(Step& step) {
        listBad_ = step.pairs = true;
        cycleStart_ = -1;
        listedSome_ = false;
        bool some = false;
        for (uint8_t& known : learned_)
            if (known == 1) known = 0, some = true;
        colour_ = {}, forgot_ += some;
    }
    // 追加の読み取りの設定を、標本ごとに1回見る。切られていたら、それで知った物を両席とも忘れる（この標本が、切る前に読んだ物でも、片席が抜けていても）。
    void askReads(Step& step) {
        listedOn_ = play::realgame::primaryListedPairs14.load(std::memory_order_relaxed), randomOn_ = play::realgame::primaryGarbageRandom14.load(std::memory_order_relaxed);
        const bool input = play::realgame::primaryInputSeat14.load(std::memory_order_relaxed) == 1 - me_;
        if (!listedOn_ && listedSome_) dropListed(step), listedSome_ = false;
        bool some = std::exchange(inputOn_, input) && !input;
        if (!randomOn_) {
            for (Track& t : track_) {
                if (t.orderFor >= 0) t.orderFor = -1, some = true;
                t.randomMiss = 0;
                for (PairFact& f : t.pair) f.coming.reset();
            }
            check_.rival.order.reset(), check_.rival.opOrder.reset(), check_.rival.pub.columns = {};
        }
        forgot_ += some;
    }
    // 見えている組の数：両席の「いまの組」の小さい方から、抜けなく分かっている所まで。
    // （途中から入った局では、両席の番号の間に見ていない組が残る。自席が遅れていれば、そこから先は、見えていない組として扱う）
    void recount() {
        int n = std::clamp(std::min(track_[0].pairs, track_[1].pairs), 0, int(PAIRS));
        if (int(pairs_.size()) < n) pairs_.resize(size_t(n), Pair{Cell(1), Cell(1)}), learned_.resize(size_t(n), 0); // （途中から入った局の、見ていない組。渡す時の場所だけ取る）
        while (n < int(learned_.size()) && learned_[size_t(n)]) ++n;
        // 途中から入った局で相手の組数が遅れていると、相手だけがこれから引く、見ていない組が残る。そこで数えを止めると、自分の手と窓の組まで
        // 見えていない事になるので、自席の組までは埋めて先へ進む：1周先（128組先）を先の列で知っていればその組、無ければ引いた組
        // （learned_ は0のまま。本物が見えたら learn が入れ替える）。
        if (const int mine = std::min(track_[size_t(me_)].pairs, int(PAIRS)); n < mine) {
            if (int(pairs_.size()) < mine) pairs_.resize(size_t(mine)), learned_.resize(size_t(mine), 0);
            for (size_t k = size_t(n); k < size_t(mine); ++k) {
                if (learned_[k]) continue;
                if (const size_t later = k + TSUMO_PAIRS; later < learned_.size() && learned_[later]) pairs_[k] = pairs_[later], learned_[k] = 1;
                else pairs_[k] = env::hiddenPair(setup_->rules, hidden(), int(k));
            }
            for (n = mine; n < int(learned_.size()) && learned_[size_t(n)];) ++n;
        }
        // 全列の読み取りに成功した時だけ、128組の周期で末尾の先を補う。
        if (cycleStart_ >= 0 && n >= cycleStart_ + TSUMO_PAIRS && farReady()) {
            const int end = std::min<int>(int(PAIRS), std::max(track_[0].pairs, track_[1].pairs) + TSUMO_PAIRS);
            while (n < end && n >= TSUMO_PAIRS && learned_[size_t(n - TSUMO_PAIRS)]) {
                const Pair next = pairs_[size_t(n - TSUMO_PAIRS)];
                if (size_t(n) == pairs_.size()) pairs_.push_back(next), learned_.push_back(1);
                else pairs_[size_t(n)] = next, learned_[size_t(n)] = 1;
                ++n;
            }
        }
        count_ = n;
    }

    // ---- 標本から事実を取り出す（1席ぶん）-------------------------------------------------------------------------
    // 相手の組が手の中にある間（operating が1で組の数が増えていない）に盤メモリーへ現れた仮置きの駒は、固定されるまで盤に入れない。
    // 自席には掛けない。仮置きが無い標本（基準盤と一致）はそのまま返す。
    const PrimarySample14& sanitizeOpponent(const PrimarySample14& s, PrimarySample14& copy) const {
        const int opp = 1 - me_;
        if (!s.seat[size_t(opp)]) return s;
        const PrimarySeat14& orig = *s.seat[size_t(opp)];
        const OwnedPublicPose14& p = orig.pose;
        const Track& t = track_[size_t(opp)];
        if (!PrimaryObserver14::playing(p) || !p.operating || !t.rawHave || t.rawPairs != int(p.lockedPairs) || orig.field == t.raw) return s;
        int rawPieces = 0, rawGarbage = 0, rawCol[W]{};
        int curPieces = 0, curGarbage = 0, curCol[W]{};
        bool addedOnly = true, removedOnly = true;
        int addedColor = 0, addedGarbage = 0;
        for (int x = 0; x < W; ++x) {
            for (int y = 0; y < 13; ++y) {
                const Cell a = t.raw.f.get(x, y), b = orig.field.f.get(x, y);
                if (a != EMPTY) ++rawPieces, rawGarbage += a == GARBAGE, ++rawCol[x];
                if (b != EMPTY) ++curPieces, curGarbage += b == GARBAGE, ++curCol[x];
                if (a != b) {
                    if (a != EMPTY) addedOnly = false;
                    else addedColor += b != GARBAGE, addedGarbage += b == GARBAGE;
                    if (b != EMPTY) removedOnly = false;
                }
            }
            const Cell a = t.raw.row14[size_t(x)], b = orig.field.row14[size_t(x)];
            if (a != EMPTY) ++rawPieces, rawGarbage += a == GARBAGE, ++rawCol[x];
            if (b != EMPTY) ++curPieces, curGarbage += b == GARBAGE, ++curCol[x];
            if (a != b) {
                if (a != EMPTY) addedOnly = false;
                else addedColor += b != GARBAGE, addedGarbage += b == GARBAGE;
                if (b != EMPTY) removedOnly = false;
            }
        }
        // 数えの無い標本で、操作前の抜けの間におじゃまだけが盤へ直接増えた場合は本当の降り。
        if (!t.operating && !orig.counted && addedOnly && addedColor == 0 && addedGarbage > 0) return s;
        // 途中参加・抜け直後に操作中で拾った盤から仮置きが消えた場合は、減った後の盤を基準へ戻す。
        if (t.rawFromOperating && removedOnly && curPieces < rawPieces) return s;
        copy = s;
        PrimarySeat14& seat = *copy.seat[size_t(opp)];
        seat.field = t.raw;
        if (seat.counted) {
            const int dPieces = curPieces - rawPieces, dGarbage = curGarbage - rawGarbage;
            const auto countsFit = [&](int pieces, int garbage, const int col[W]) {
                const int extra = pieces - rawPieces;
                if (extra < 0 || garbage - rawGarbage != extra) return false;
                if (!seat.columnsKnown) return true;
                int sum = 0;
                for (int x = 0; x < W; ++x) {
                    const int more = col[x] - rawCol[x];
                    if (more < 0) return false;
                    sum += more;
                }
                return sum == extra;
            };
            int rawC[W]{}, adjC[W]{};
            for (int x = 0; x < W; ++x) rawC[x] = int(seat.columnPieces[size_t(x)]), adjC[x] = rawC[x] - (curCol[x] - rawCol[x]);
            const bool rawOk = countsFit(seat.pieces, seat.garbagePieces, rawC);
            const bool adjOk = countsFit(seat.pieces - dPieces, seat.garbagePieces - dGarbage, adjC);
            const bool useAdj = adjOk && (!rawOk || (dGarbage > 0 && t.operating && t.garbage >= 0 && seat.garbagePieces - dGarbage == t.garbage));
            if (useAdj) {
                seat.pieces -= dPieces;
                seat.garbagePieces -= dGarbage;
                if (seat.columnsKnown)
                    for (int x = 0; x < W; ++x) seat.columnPieces[size_t(x)] = uint8_t(adjC[x]);
                if (const int d5 = curCol[5] - rawCol[5]; d5 > 0) seat.sixthHeight = std::max(0, seat.sixthHeight - d5);
            }
        }
        return copy;
    }
    void take(int i, const PrimarySeat14& seat, Step& step) {
        Track& t = track_[size_t(i)];
        const OwnedPublicPose14& p = seat.pose;
        const int64_t c = int64_t(p.count108);
        const int pairs = int(p.lockedPairs);
        const bool begun = t.have, next = begun && c == t.tick + 1, same = begun && c == t.tick;
        const int64_t was = t.tick;
        GameField field;
        const PrimaryObserver14::Hidden fallen = PrimaryObserver14::withFallen(seat, field, &t.fall);
        // 見えている組
        if (!p.operating && !p.lockedPairs) {
            if (seat.windowKnown) {
                for (int k = 0; k < 3; ++k) learn(i, k, seat.window[size_t(k)], true, step);
                if (seat.listedKnown && listedOn_) {
                    for (size_t k = 0; k < seat.listed.size(); ++k) learn(i, 3 + int(k), seat.listed[k], false, step);
                    if (!listBad_) cycleStart_ = 0;
                }
            } else if (const auto two = PrimaryObserver14::firstPairs(seat.windowRead)) learn(i, 0, (*two)[0], true, step), learn(i, 1, (*two)[1], true, step);
        } else if (!p.operating) {
            if (pairs != t.pairs) t.slid = false;
            if (seat.windowRead.stage == PrimaryWindow14::Sliding) t.slid = true;
            else if (seat.windowKnown && t.slid)
                for (int k = 0; k < 3; ++k) learn(i, pairs + k, seat.window[size_t(k)], true, step);
        } else {
            t.slid = false;
            if (seat.placed) learn(i, pairs, {Cell(p.currentColors[0]), Cell(p.currentColors[1])}, true, step);
            if (seat.pairsKnown) learn(i, pairs + 1, seat.pairs[1], true, step), learn(i, pairs + 2, seat.pairs[2], true, step);
            // （先の組の読み取りが入の時だけ、標本に入っている。木に見せる数は、席の seeMore が決める）
            if (seat.pairsKnown && seat.listedKnown && listedOn_) {
                if (!seat.placed) learn(i, pairs, seat.pairs[0], true, step);
                for (size_t k = 0; k < seat.listed.size(); ++k) learn(i, pairs + 3 + int(k), seat.listed[k], false, step);
                if (!listBad_) cycleStart_ = cycleStart_ < 0 ? pairs : std::min(cycleStart_, pairs);
            }
        }
        // 置いた
        if (begun && pairs == t.pairs + 1 && t.operating) {
            PairFact& f = t.at(pairs - 1);
            lock(i, t, seat, f, c);
            step.locked |= 1 << i;
        } else if (begun && pairs > t.pairs) {
            lost_ = live_, ++counts.lostPairs; // （置いた所を2つ以上見ていない、または組を持つ所を見ていない）
        }
        // 出た
        if (p.operating && (!t.operating || pairs != t.pairs || !begun)) {
            PairFact& f = t.at(pairs);
            const bool born = seat.placed && PrimaryObserver14::appearing(p);
            f.hi = c, f.lo = !begun || next || same ? c : was + 1;
            // （途中から：時刻は分からない。出た所のまま見えていても、下を押さない組は何フレームかそこにいる）
            if (!begun && i != me_) f.joined = true, f.lo = std::max(std::min<int64_t>(c, clock_.firstSpawn), c - LONGEST);
            f.board = field, f.boardSure = fallen.sure;
            f.late = begun && !next && !same && !born;
            if (seat.score && !f.late) f.scoreRead = true, f.score = int(seat.score->total), f.pool = int(seat.score->pool);
            f.bonusRead = seat.bonusKnown, f.bonus = seat.bonusWaits;
            // 実機は全消しの点を、全消しになった時に点と端数へ入れて、次の連鎖まで印を立てておく。Duel は次の連鎖の最初の波で足す。
            if (f.scoreRead && f.bonusRead && f.bonus && f.pool >= base_.allClearBonus) f.score -= base_.allClearBonus, f.pool -= base_.allClearBonus;
            t.scoreAt = seat.score ? int(seat.score->total) : -1;
            t.lay = t.ground = -1, t.aloft = t.handAloft = f.lo - 1, t.restless = false, t.pose = PairControl{}, t.poseRead = false, t.unseen.lose();
            t.before = field, t.beforeSure = fallen.sure;
            // 前の組の固定が標本の抜けの中にあった時、次の組の出現時刻から着地の終わりと固定時刻をさかのぼって絞る。
            if (begun && pairs > 0) {
                PairFact& prev = t.at(pairs - 1);
                if (prev.put && prev.gapped && prev.solved.id >= 0 && prev.fellAt < 0 && prev.solved.waves <= int(prev.solved.frames.size())) {
                    const int64_t wf = waveFrames(prev), nextF = setup_->timing.nextFrames;
                    const int64_t sp = prev.solved.waves ? prev.solved.spread : 0;
                    if (fallen.sure && field == prev.after && allBelow13(prev.after))
                        tightenLock(prev, f.lo - nextF - wf - sp, f.hi - nextF - wf + sp);
                    else if (const int gf = fallen.sure ? gapFallFrames(prev.after, field) : -1; gf > 0)
                        tightenLock(prev, f.lo - nextF - gf - wf - sp, f.hi - nextF - gf - wf + sp);
                    else
                        tightenLock(prev, prev.soonest, f.hi - nextF - wf + sp);
                }
            }
            step.spawned |= 1 << i;
        }
        if (p.operating) {
            const bool taken = !t.operating || pairs != t.pairs;
            const PairControl old = t.pose;
            if (seat.placed) {
                t.input = inputOn_ && i != me_ ? seat.input : std::nullopt;
                if (!same || taken || !t.poseRead || old.x != int(p.x) || old.dir != p.dir)
                    t.moved = !taken && t.poseRead && t.poseAt + 1 == c && old.dir == p.dir && std::abs(int(old.x) - int(p.x)) == 1;
                const int64_t prevAt = !taken && t.poseRead ? t.poseAt : -1;
                t.pose = control(p), t.poseRead = true, t.poseAt = c;
                t.hand = {Cell(p.currentColors[0]), Cell(p.currentColors[1])};
                if (inputOn_ && i != me_ && fallen.sure) {
                    if (const PairFact& f = t.at(pairs); taken && f.lo == c && f.hi == c && !f.joined) t.unseen.begin(setup_->timing);
                    t.unseen.see(field, t.pose, setup_->timing, setup_->rules.speedPercent, taken ? 0 : prevAt < 0 ? -1 : int(std::min<int64_t>(c - prevAt, 99)));
                } else t.unseen.lose();
                const int64_t lay = t.lay; // （横たわり始めた時計）
                lie(t, c, field, old, !taken, prevAt);
                // 下を押して下がった半段には点が付く
                const bool pressed = seat.score && t.scoreLast >= 0 && int(seat.score->total) > t.scoreLast;
                if (t.lay != lay && t.lay == c && !taken) {
                    if (c - was == 2 && landedBetween(old, t.pose, pressed)) t.lay = c - 1;
                    else if (c - was == 4 && pressed && halvesDown(old, t.pose) >= 0 && halvesDown(old, t.pose) <= 2) t.lay = was + halvesDown(old, t.pose) + 1;
                }
            }
            t.before = field, t.beforeSure = fallen.sure;
        } else if (pairs > 0) {
            PairFact& f = t.at(pairs - 1);
            // 固定を見た標本の盤が、まだ置く前の形だった（同じフレームの中で、組の数が先に変わる）：次の標本の盤で解き直す。
            if (f.put && f.solved.id < 0 && t.beforeSure && f.fellAt < 0 && !(seat.field == f.after) && c <= f.lock + LAG) {
                solve(i, t, seat, f, f.lock + 1);
                if (f.solved.id >= 0) ++counts.solvedLate[i], step.locked |= 1 << i, step.solvedLate |= 1 << i;
            }
            if (f.put && f.lockLo < f.lockHi && f.solved.answers > 1 && f.seenLo < 0 && p.phase <= 1 && !same) {
                const Timing& timing = setup_->timing;
                const int64_t lo = p.phase == 1 ? was : c + (p.fieldActive ? 0 : timing.checkFrames);
                const int64_t hi = c - 1 + (p.phase == 1 ? 0 : timing.checkFrames);
                unsigned keep = 0;
                for (unsigned bits = f.solved.ids; bits; bits &= bits - 1) {
                    GameField g = t.before;
                    const auto a = juraic::place(g, placement(std::countr_zero(bits)), f.hand);
                    const int delay = a.split ? timing.lockToCheck(a.split, a.lockY) : timing.landFrames - 1 + timing.checkFrames;
                    if (f.lockHi + delay >= lo && (!p.fieldActive || f.lockLo + (a.split ? delay : 1 + timing.checkFrames) <= hi))
                        keep |= bits & -bits;
                }
                if (keep && keep != f.solved.ids) {
                    f.solved = solvePut(t.before, f.hand, f.after, setup_->rules, timing, f.solved.id, keep, true);
                    f.check = f.lock + (f.solved.split ? timing.lockToCheck(f.solved.split, f.solved.lockY) :
                        std::max(1, timing.landFrames - std::max(1, f.rested)) + timing.checkFrames);
                }
            }
            // 着地の終わり直前（fieldActive で印0）：固定が抜けの中にあった組の確かめと固定時刻を絞る。
            if (f.put && f.gapped && f.solved.id >= 0 && !same && f.fellAt < 0 && f.done < 0 && t.phase == 0 && p.fieldActive && p.phase == 0) {
                const int cf = setup_->timing.checkFrames;
                const int64_t lo = next && !t.busy && !t.operating ? c + cf - 1 : c;
                f.blind = false, f.uncertain = false;
                tightenLock(f, lo, c + cf - 1);
            }
            // 抜けの後に盤が静か（印0）：1フレームも抜けずに nextFrames − 2 フレーム以上続いたら着地の前と確定する。
            if (f.put && f.gapped && f.solved.id >= 0 && f.fellAt < 0 && f.done < 0 && !p.fieldActive && p.phase == 0) {
                if (begun && !next && !same) {
                    f.quietFirst = f.seenLo < 0 ? c : -1;
                    if (f.seenLo < 0 && f.soonest <= c - 2) f.uncertain = true;
                }
                if (f.quietFirst >= 0 && !field.dead() && c >= f.quietFirst - 2 + setup_->timing.nextFrames) {
                    f.blind = false, f.uncertain = false;
                    tightenLock(f, c + setup_->timing.checkFrames, f.latest);
                }
            } else if (f.put && f.gapped) {
                f.quietFirst = -1;
            }
            // 着地の終わり（最初の波、または波の無い終わり）が見えた。後の波の始まりからも、波の長さを引いて分かる。
            if (f.put && begun && !same && f.solved.id >= 0) {
                if (f.gapped) {
                    if (p.phase == 1 && t.phase != 1) {
                        int64_t back = 0, uLo = INT64_MAX, uHi = INT64_MIN;
                        for (int n = 0; n < std::min(f.solved.waves, int(f.solved.frames.size())); back += f.solved.frames[size_t(n++)]) {
                            const int64_t lo = std::max(was - back - f.solved.spread, f.soonest), hi = std::min(c - 1 - back + f.solved.spread, f.latest);
                            if (lo <= hi) uLo = std::min(uLo, lo), uHi = std::max(uHi, hi);
                        }
                        if (uLo <= uHi) tightenLock(f, uLo, uHi);
                    } else if (p.phase == 8 && t.phase != 8 && f.solved.waves <= int(f.solved.frames.size())) {
                        const int64_t wf = waveFrames(f), sp = f.solved.waves ? f.solved.spread : 0;
                        tightenLock(f, was - wf - sp, c - 1 - wf + sp);
                    }
                } else {
                    if (p.phase == 1 && t.phase != 1) {
                        int64_t back = 0;
                        for (int n = 0; n < std::min(f.solved.waves, int(f.solved.frames.size())); back += f.solved.frames[size_t(n++)]) narrow(f, was - back, c - 1 - back);
                    } else if (p.phase == 8 && t.phase != 8 && f.solved.waves == 0) narrow(f, was, c - 1);
                }
            }
            if (f.put && f.seenLo < 0 && f.fellAt < 0) {
                f.blind = f.blind || (begun && !next && !same && f.check < c - 1);
                if (next && !f.blind && p.phase == 0) f.notBefore = c;
            }
            // 盤が静かになった：次の組は、忙しかった最後の標本の NEXT − 1 後の標本で手に入る（着地・連鎖・降りの、どの後でも）。忙しい最後の標本の印は、
            // いつも確かめ（8）か降り（10）：ほかの印の後の静かと、降り始めの見えていない1つだけの降りの印は、読み違いと見る。降り始めから出した時刻はそのまま
            const bool ends = t.phase == 8 || (t.phase == 10 && (f.fellAt >= 0 ? f.next < 0 : t.falls > 1));
            if (next && t.busy && !p.fieldActive && ends) {
                f.next = c - 1 + NEXT - 1, f.done = c - 2, f.left = seat.trayKnown ? seat.trayConfirmed : -1;
                if (fallen.sure) f.still = field;
            }
            // 降り始め：降っている印で個数が増えた標本（抜けた後は、印が済んでいる事もある）。または、連鎖の終わりの次の標本で確定が減った（全部が13段の列の上で消えて、個数が増えない）。
            const int gone = seat.trayKnown && t.confirmed > seat.trayConfirmed ? t.confirmed - seat.trayConfirmed : 0;
            const int more = seat.counted && t.garbage >= 0 ? seat.garbagePieces - t.garbage : 0;
            if (f.fellAt < 0 && (f.put ? (more > 0 && (p.phase == 10 || !next)) || (gone > 0 && t.phase == 8) : next && more > 0 && p.phase == 10 && t.phase != 10)) {
                f.fell = std::max(more, 0), f.fellAt = begun && t.phase == 8 && was < c ? was + 1 : c;
                f.order = fallOrder(seat, std::max(gone, f.fell));
                if (next || f.fellAt < c) f.next = fallNext(seat, std::max(gone, f.fell), f.fellAt, !next);
                if (f.next >= 0 && fallen.sure) f.done = f.fellAt - 2, f.still = field, f.left = seat.trayKnown ? seat.trayConfirmed : -1;
                if (f.put && f.gapped && f.solved.id >= 0 && f.solved.waves <= int(f.solved.frames.size())) {
                    const int64_t wf = waveFrames(f), sp = f.solved.waves ? f.solved.spread : 0;
                    const int64_t lo = (next || f.fellAt < c) ? f.fellAt - 2 - wf - sp : f.soonest;
                    tightenLock(f, lo, f.fellAt - 2 - wf + sp);
                }
                step.fell |= 1 << i;
            }
        }
        // 次に降る列の順：着地の終わりの標本までは、これから降る分の物。降り始めの標本から、その次の分の物（実機の記録：243回の降りの全部）
        if (randomOn_ && seat.garbageRandom && seat.garbageCursor) {
            const PairFact* f = p.operating ? nullptr : fact(i, pairs - 1);
            const bool after = p.operating || !f || f->fellAt >= 0; // pairs - 1 番の組の後の降りは、もう済んだ（か、始まっている）
            if (after || p.phase != 10) {
                const int missed = std::exchange(t.randomMiss, 0);
                const int nextFor = after ? pairs : pairs - 1;
                if (t.orderFor < 0 || (missed > 0 && t.orderFor != nextFor)) ++orderFound_;
                t.orderFor = nextFor;
                t.at(t.orderFor).columns = {*seat.garbageRandom, uint8_t(*seat.garbageCursor)};
                t.at(t.orderFor).coming = play::realgame::primaryGarbageOrder14(*seat.garbageRandom, *seat.garbageCursor);
            }
        }
        else if (randomOn_ && t.orderFor >= 0) {
            const PairFact& old = t.at(t.orderFor);
            const bool gap = begun && c > was + 1 && pairs > t.orderFor && old.fellAt < 0 &&
                             old.done < 0 && (old.soonest < 0 || c > old.soonest);
            if (gap || (!same && ++t.randomMiss >= RANDOM_MISS)) {
                t.at(t.orderFor).coming.reset();
                t.orderFor = -1;
                t.randomMiss = 0;
                ++forgot_;
            }
        }
        // 予告に攻めが見えた（増えた分）
        if (seat.trayKnown) {
            const int landed = seat.trayPending + seat.trayConfirmed;
            // （前の波が着いたのと同じ間に次の波が出た時は、いま飛んでいる物が全部新しい）
            const bool arrived = t.trayRead && t.flying > 0 && landed - t.landed >= t.flying;
            const int more = !t.trayRead ? seat.trayFlying : arrived ? seat.trayFlying : seat.trayFlying - t.flying;
            if (more > 0) t.shown.push_back({c - 1, more});
            t.flying = seat.trayFlying, t.landed = landed, t.trayRead = true;
        }
        if (i != me_) {
            if (!p.operating) {
                const PairFact* pf = pairs > 0 ? fact(i, pairs - 1) : nullptr;
                const bool staleLock = pf && pf->put && pf->solved.id < 0 &&
                    (seat.field == t.before || (t.rawHave && t.rawPairs == pairs - 1 && seat.field == t.raw));
                const bool midChain = !seat.counted && (p.phase == 1 || p.phase == 2);
                if (!staleLock && !midChain) t.raw = seat.field, t.rawPairs = pairs, t.rawHave = true, t.rawFromOperating = false;
                else t.rawHave = false, t.rawPairs = -1, t.rawFromOperating = false;
            } else if (!t.rawHave || t.rawPairs != pairs) {
                t.raw = seat.field, t.rawPairs = pairs, t.rawHave = true, t.rawFromOperating = true;
            } else if (!(seat.field == t.raw)) {
                t.raw = seat.field;
                if (t.rawFromOperating && t.operating && pairs == t.pairs) {
                    PairFact& f = t.at(pairs);
                    f.board = field, f.boardSure = fallen.sure;
                }
            }
        }
        t.confirmed = seat.trayKnown ? seat.trayConfirmed : -1;
        t.scoreLast = seat.score ? int(seat.score->total) : -1;
        t.have = true, t.tick = c, t.operating = p.operating, t.pairs = pairs, t.phase = p.phase, t.busy = !p.operating && p.fieldActive;
        t.falls = !t.busy || p.phase != 10 ? 0 : next ? t.falls + 1 : same ? std::max(t.falls, 1) : 2;
        t.garbage = seat.counted ? seat.garbagePieces : -1;
    }
    // 相手の時計は、操作中は2F ずつ届く（標本が1つ抜けると4F）。見えた2つの所と点から、横たわったのが見えなかった間のフレームかを決める。
    static int halvesDown(const PairControl& old, const PairControl& now) { return 2 * (old.y - now.y) + int(old.upper) - int(now.upper); }
    static bool landedBetween(const PairControl& old, const PairControl& now, bool pressed) {
        const int halves = halvesDown(old, now);
        const bool moved = old.x != now.x, turned = old.dir != now.dir;
        // 下を押して2F で半段だけ：どちらか1F は下がれなかった
        if (moved && turned && halves == 1 && pressed) return true;
        // 回しただけで、点の付かない半段：自然に下がった段で着いた
        if (!moved && turned && halves == 1 && !pressed) return false;
        if (turned && !moved) return halves != 2 && halves != 4;
        return moved ? halves <= 0 : halves <= 1;
    }
    // 連鎖の全波のフレーム数。
    static int64_t waveFrames(const PairFact& f) {
        int64_t sum = 0;
        for (int n = 0; n < std::min(f.solved.waves, int(f.solved.frames.size())); ++n) sum += f.solved.frames[size_t(n)];
        return sum;
    }
    // 盤の全列が13段未満（おじゃまが1個でも降れば盤面が変わる）。
    static bool allBelow13(const GameField& g) {
        for (int x = 0; x < W; ++x)
            if (g.f.get(x, 12) != EMPTY || g.row14[size_t(x)] != EMPTY) return false;
        return true;
    }
    // 前の組の後に降ったおじゃまのフレーム数（1回分で、全列13段未満に収まる時だけ出す。出せなければ -1）。
    int gapFallFrames(const GameField& before, const GameField& after) const {
        int more[W]{}, floors[W]{}, total = 0;
        garbageFloors(before, floors);
        for (int x = 0; x < W; ++x) {
            int h0 = 0, h1 = 0;
            for (int y = 0; y < 13; ++y) {
                const Cell a = before.f.get(x, y), b = after.f.get(x, y);
                if (a != EMPTY) {
                    if (a != b) return -1;
                    h0 = y + 1;
                } else if (b != EMPTY) {
                    if (b != GARBAGE) return -1;
                    ++more[x];
                }
                if (b != EMPTY) h1 = y + 1;
            }
            if (before.row14[size_t(x)] != after.row14[size_t(x)] || h1 >= 13 || h0 + more[x] != h1) return -1;
            total += more[x];
        }
        if (total <= 0 || total > base_.maxGarbagePerDrop) return -1;
        return setup_->timing.garbageFrames(floors, more, total);
    }
    // 固定が標本の抜けの中にあった組について、後から分かった着地の終わり（lo〜hi）から確かめと固定時刻をさかのぼって絞る。
    void tightenLock(PairFact& f, int64_t lo, int64_t hi) const {
        if (!f.put || !f.gapped || f.solved.id < 0 || f.minDelay <= 0) return;
        lo = std::max(lo, f.soonest), hi = std::min(hi, f.latest);
        if (lo > hi) return;
        if (f.seenLo < 0) f.seenLo = lo, f.seenHi = hi;
        else if (lo <= f.seenHi && hi >= f.seenLo) f.seenLo = std::max(f.seenLo, lo), f.seenHi = std::min(f.seenHi, hi);
        else return;
        f.uncertain = false;
        f.check = std::clamp(std::max(f.check, f.notBefore), f.seenLo, f.seenHi);
        const int64_t lLo = std::max(f.lockLo, f.seenLo - f.maxDelay);
        const int64_t lHi = std::min(f.lockHi, f.seenHi - f.minDelay);
        if (lLo <= lHi) f.lockLo = lLo, f.lockHi = lHi;
        if (f.lock < f.lockLo) f.lock = f.solved.split == 0 && setup_->timing.dropRested() >= 2 ? std::min(f.lockLo + 1, f.lockHi) : f.lockLo;
        else if (f.lock > f.lockHi) f.lock = f.lockHi;
    }
    // 着地の終わりは lo 以上 hi 以下。いまの見込みから離れた物（別の波）は使わない。
    static void narrow(PairFact& f, int64_t lo, int64_t hi) {
        const int64_t guess = std::max(f.check, f.notBefore); // （印がまだ見えないまま延びた分も含める）
        if (hi < guess - EARLY || lo > guess + LAG) return;
        if (f.seenLo < 0) f.seenLo = lo, f.seenHi = hi;
        else if (lo <= f.seenHi && hi >= f.seenLo) f.seenLo = std::max(f.seenLo, lo), f.seenHi = std::min(f.seenHi, hi);
    }
    static PairControl control(const OwnedPublicPose14& p) {
        PairControl c;
        c.x = int8_t(p.x), c.y = int8_t(p.y), c.upper = p.upper, c.dir = uint8_t(p.dir);
        return c;
    }
    void lock(int i, Track& t, const PrimarySeat14& seat, PairFact& f, int64_t c) {
        ++counts.puts[i];
        f.put = true;
        f.lock = f.lockHi = c - 1, f.lockLo = std::min<int64_t>(t.tick, c - 1);
        f.gapped = f.lockLo < f.lockHi;
        if (!t.beforeSure) ++counts.unsureBefore[i];
        solve(i, t, seat, f, c);
        if (f.solved.answers > 1) f.solved.byPose ? ++counts.byPose[i] : ++counts.many[i];
        if (f.solved.id < 0) ++counts.unsolved[i];
    }
    // 置き先を盤から解き、着地の終わりと下入力の点を出す。
    void solve(int, Track& t, const PrimarySeat14& seat, PairFact& f, int64_t c) const {
        const Timing& timing = setup_->timing;
        const int last = t.poseRead ? placementId(t.pose.placement()) : -1;
        f.after = seat.field, f.hand = t.hand;
        if (t.beforeSure) f.solved = solvePut(t.before, t.hand, seat.field, setup_->rules, timing, last, ~0u, f.lockLo < f.lockHi);
        // 着地の残り：着地の時計は、組の下が地面の間（Timing::firstOwnLanding）を固定のフレームまで数える。
        // （記録：ちぎりの無い自席の組 3,681 のうち 3,680 でぴったり。残りの下限は1F：Timing::lockWait の2より1つ短い）
        int64_t from = timing.firstOwnLanding ? t.lay : t.ground;
        // 固定が標本の抜けの中：最後に見えた所から、下を押し続けて（1F に半段）落ち切った時に横たわり、その次のフレームの標本で消えたと見る。
        // （置き先へまだ動いていなければ、次のフレームで着いたと見る。相手の時計は、置いた後は4F ずつ進んで追いつく）
        if (f.lockLo < c - 1 && t.poseRead) {
            int halves = 1;
            if (last == f.solved.id) {
                const juraic::detail::Cells cells(t.before);
                PairControl q = t.pose;
                for (halves = 0; cells.canStepDown(q) && halves < 40; ++halves) {
                    if (!q.upper) --q.y;
                    q.upper = !q.upper;
                }
            }
            const int64_t down = std::min(t.poseAt + halves, c - 1);
            if (f.solved.split > 0 || from < 0) from = down, f.lock = std::clamp(down, f.lockLo, f.lock);
            else f.lock = std::clamp(t.poseAt + 1, f.lockLo, f.lock);
        }
        const int rested = from >= 0 ? int(std::clamp<int64_t>(f.lock + 1 - from + 1, 2, 255)) : 1; // （横たわる所が無いまま固定：固定のフレームだけ）
        f.rested = from >= 0 ? rested : 0;
        f.check = f.lock + (f.solved.split > 0 ? timing.lockToCheck(f.solved.split, f.solved.lockY) : std::max(1, timing.landFrames - rested) + timing.checkFrames);
        // 一番早い終わり：同じ盤になる置き方のどれかで打ち、着地の時計が aloft のすぐ後に動き出した時（固定した後の残りの最短は1F：lockWait）。
        // 一番遅い終わり：固定が一番遅く、着地の時計も固定のフレームに動き出した時。
        f.soonest = f.latest = f.check;
        int minD = 1 << 14, maxD = 0;
        for (uint32_t left = f.solved.ids; left; left &= left - 1) {
            GameField g = t.before;
            const PlaceResult r = juraic::place(g, placement(std::countr_zero(left)), t.hand);
            const int loD = r.split > 0 ? timing.lockToCheck(r.split, r.lockY) : 1 + timing.checkFrames;
            const int hiD = r.split > 0 ? timing.lockToCheck(r.split, r.lockY) : timing.landFrames - 1 + timing.checkFrames;
            minD = std::min(minD, loD), maxD = std::max(maxD, hiD);
            f.soonest = std::min(f.soonest, r.split > 0 ? f.lockLo + timing.lockToCheck(r.split, r.lockY) : std::max(f.lockLo + 1, timing.firstOwnLanding ? t.aloft + timing.landFrames - 1 : 0) + timing.checkFrames);
            f.latest = std::max(f.latest, f.lockHi + (r.split > 0 ? timing.lockToCheck(r.split, r.lockY) : timing.landFrames - 1 + timing.checkFrames));
        }
        if (minD <= maxD) f.minDelay = int16_t(minD), f.maxDelay = int16_t(maxD);
        f.soft = seat.score && t.scoreAt >= 0 ? std::max(0, int(seat.score->total) - t.scoreAt) : 0;
        // （標本が抜けて、固定を見た標本でもう最初の波が始まっている：その波の点を除く）
        const int begunWave = seat.pose.phase == 1 && f.solved.waves > 0 ? f.solved.first : 0;
        if (f.soft >= begunWave) f.soft -= begunWave;
        f.total = seat.score ? int(seat.score->total) - begunWave : -1;
    }
    // 手にある組が横たわっている時計（primary_play14.h の lie と同じ数え方）。
    void lie(Track& t, int64_t c, const GameField& field, const PairControl& was, bool same, int64_t prevAt) const {
        const Timing& timing = setup_->timing;
        const juraic::detail::Cells cells(field);
        const PairControl& h = t.pose;
        const bool grounded = t.ground >= 0;
        const bool lifted = same && 2 * h.y + int(h.upper) > 2 * was.y + int(was.upper);
        const bool quick = same && ((h.dir == UP && was.dir == DOWN) || (h.dir == DOWN && was.dir == UP));
        const bool turned = same && h.dir != was.dir && !quick, kicked = lifted && turned && h.dir == DOWN;
        if (cells.canStepDown(h)) t.ground = -1;
        else if (t.ground < 0 || lifted) t.ground = c;
        if (kicked && grounded && timing.liftEndsRest) t.restless = true;
        else if (turned || (same && h.x != was.x)) t.restless = false;
        const auto own = [&](const PairControl& q) {
            if (timing.restBoth && (q.dir == LEFT || q.dir == RIGHT)) return !cells.free(q.x, q.y - 1) && !cells.free(q.childX(), q.y - 1);
            return q.dir == DOWN ? !cells.free(q.x, q.y - 2) : !cells.free(q.x, q.y - 1);
        };
        const bool lies = !cells.canStepDown(h) && own(h);
        bool within = lies;
        if (!lies && h.upper) {
            PairControl q = h;
            q.upper = false;
            within = !cells.canStepDown(q) && own(q);
        }
        if (!within || (t.lay < 0 && t.aloft == c - 1 && !lies)) t.aloft = c;
        if (t.restless) t.lay = -1;
        else if (turned && timing.turnDropsRest) t.lay = lies ? c : -1;
        else if (t.lay < 0) t.lay = lies ? c : -1;
        else if (!within) t.lay = -1;
        t.handAloft = std::max(t.handAloft, t.aloft);
        if (t.restless && prevAt >= 0) {
            t.handAloft = std::max(t.handAloft, prevAt + 1 == c ? c : prevAt);
        } else if (turned && timing.turnDropsRest && prevAt >= 0) {
            t.handAloft = std::max(t.handAloft, !lies ? c : prevAt);
        }
    }
    // 降り始めの標本の、盤（降った物はまだ無い）より多い数。
    static void fallen(const PrimarySeat14& seat, int more[W], int had[W]) {
        for (int x = 0; x < W; ++x) {
            had[x] = seat.field.row14[size_t(x)] != EMPTY ? 1 : 0;
            for (int y = 0; y < 13; ++y) had[x] += seat.field.f.get(x, y) != EMPTY;
            more[x] = std::max(0, int(seat.columnPieces[size_t(x)]) - had[x]);
        }
    }
    // 降った列：dropGarbage は、並びの前から端数を置く。予告から取った個数 taken の段数より1個多い列が先。
    // 14段目まで詰まった列は、それ以上に向かった物が数に出ないので、端数だったかもしれない列として次に置く。
    static std::optional<std::array<uint8_t, W>> fallOrder(const PrimarySeat14& seat, int taken) {
        if (!seat.columnsKnown || taken <= 0) return {};
        int more[W], had[W], floors[W];
        fallen(seat, more, had);
        garbageFloors(seat.field, floors);
        const int rows = taken / W;
        std::array<uint8_t, W> order{};
        int n = 0;
        for (int turn = 0; turn < 3; ++turn)
            for (int x = 0; x < W; ++x)
                if ((more[x] > rows ? 0 : floors[x] > 13 ? 1 : 2) == turn) order[size_t(n++)] = uint8_t(x);
        return order;
    }
    // 降り始めの標本（時計 c）で分かる、次の組の S：盤の列の高さと、列ごとに見えた数で Timing::garbageFrames を引く。
    // （13段の列の上に落ちて消える物も、落ちている間は列の個数に入っている。14段目まで詰まった列に向かった物は、数に出ない）
    int64_t fallNext(const PrimarySeat14& seat, int taken, int64_t c, bool gapped = false) const {
        if (!seat.columnsKnown) return -1;
        int more[W], had[W], floors[W], all = 0;
        fallen(seat, more, had);
        garbageFloors(seat.field, floors);
        bool anyFall = false;
        for (int x = 0; x < W; ++x) {
            all += more[x];
            if (more[x] > 0 && floors[x] <= 13) anyFall = true;
        }
        const int total = std::max(taken, all);
        if (total <= 0) return -1;
        if (!anyFall) {
            // 14段目まで詰まった列が足りない個数を受けられるだけある時だけ短い時間を使う。
            // 標本が抜けていて13段で14段目が空の列もある時は、そこで落ちて消えた物を見逃したか分からないため -1。
            int full = 0, open13 = 0;
            for (int x = 0; x < W; ++x) {
                if (floors[x] > 13) ++full;
                else if (floors[x] == 13) ++open13;
            }
            const int cap = full * (total / W) + std::min(full, total % W);
            if (cap < total - all || (gapped && open13 > 0)) return -1;
        }
        const int frames = setup_->timing.garbageFrames(floors, more, total);
        return frames ? c - 2 + frames + setup_->timing.nextFrames : -1;
    }

    // ---- 事実を当てて進める ---------------------------------------------------------------------------------------
    void window(World& w) const {
        w.known = std::max(w.known, std::min(count_, windowKnown(w.d)));
        // 見ていない組を World が作っていたら捨てる（本当の組が後から見えた時に、作った組を使い続けないため）
        if (w.known > count_ || env::Drawn::upTo(w.d)) w.known = std::min(w.known, count_), env::Drawn::from(w.d) = env::Drawn::upTo(w.d) = 0;
    }
    static int64_t nextEvent(const ai::Duel& d) {
        int64_t next = INT64_MAX;
        for (const ai::DuelPlayer& p : d.player) {
            if (p.phase != ai::DuelPhase::Control && p.phase != ai::DuelPhase::Dead) next = std::min(next, std::max(p.at, d.frame));
            if (const int64_t k = ledgerNext(p.incoming, d.frame); k >= 0) next = std::min(next, k);
        }
        return next;
    }
    // フレーム upTo まで済ませる。frozen：その席の事実は、もう当てない（時計が止まっている席）。
    void run(Sim& s, int64_t upTo, int frozen = -1) const {
        World& w = s.w;
        w.seen = pairs_.data();
        for (int guard = 0; guard < 100000 && w.d.state == RoundState::Playing; ++guard) {
            int64_t until = upTo + 1;
            for (int i = 0; i < 2; ++i) {
                if (i == frozen) continue;
                ai::DuelPlayer& p = w.d.player[i];
                const Track& t = track_[size_t(i)];
                int above = -1; // 観測で分かった、降った後に上に残っているおじゃま（PairFact::left。前の標本までの内訳より後の物）
                // 置いた手
                if (p.phase == ai::DuelPhase::Control) {
                    const int k = p.nextPair - 1;
                    const PairFact* f = fact(i, k);
                    if (f && f->put && f->solved.id >= 0) {
                        if (w.d.frame > lockOf(*f)) {
                            place(s, i, *f);
                        } else until = std::min(until, lockOf(*f) + 1);
                    }
                }
                // 降る列（この手の後に降る物）
                if (const PairFact* f = fact(i, p.nextPair - 1); f && (f->put || f->done >= 0)) {
                    if (f->done >= w.d.frame) until = std::min(until, f->done + 1);
                    // （もう終わった手の、まだ途中：途中から作り直した時の終わりは、早くてもの見込みなので、遅い事がある。置き先の分からない手は、まだ手にある）
                    const bool lost = p.phase == ai::DuelPhase::Control && f->put && f->solved.id < 0;
                    if ((lost || p.phase == ai::DuelPhase::Check || p.phase == ai::DuelPhase::Settle) && f->still && f->done >= 0 && w.d.frame > f->done && f->next >= w.d.frame) {
                        if (lost) ++p.moves;
                        end(s, i, f->next, f->next, *f->still), above = f->left;
                    }
                    if (p.phase == ai::DuelPhase::Check || p.phase == ai::DuelPhase::Settle) w.d.nextGarbageOrder[size_t(i)] = f->order ? f->order : f->coming;
                    else if (p.phase == ai::DuelPhase::Spawn && f->next >= w.d.frame) {
                        if (f->next != p.at) p.at = f->next, ++s.fixes[size_t(Fix::SpawnAt)];
                        if (f->still && !(p.field == *f->still)) p.field = *f->still, above = f->left, ++s.fixes[size_t(Fix::Board)];
                        if (w.d.frame == f->done + 1) above = f->left;
                        s.loose[size_t(i)] = 0;
                        if (i != me_) s.over = 0, s.last = p.at;
                    }
                }
                if (i != me_) earliest(s, i);
                else if (p.phase == ai::DuelPhase::Spawn && t.pairs == p.nextPair && !t.operating && p.at <= t.tick) p.at = t.tick + 1, ++s.fixes[size_t(Fix::SpawnAt)]; // （最後の標本で、まだ出ていない）
                // 次の組が出た事実：時刻が合わなければ合わせる。まだ前の手の途中なら打ち切る。
                if (p.phase != ai::DuelPhase::Dead) {
                    const int k = p.nextPair;
                    if (const PairFact* f = fact(i, k); f && f->hi >= 0) {
                        if (p.phase == ai::DuelPhase::Spawn) {
                            const int64_t at = std::max(w.d.frame, std::clamp(p.at, f->lo, f->hi));
                            if (at != p.at) p.at = at, ++s.fixes[size_t(Fix::SpawnAt)];
                            if (f->boardSure && !(p.field == f->board)) p.field = f->board, ++s.fixes[size_t(Fix::Board)];
                        } else if (w.d.frame >= f->hi) {
                            finish(s, i, *f);
                        } else until = std::min(until, f->hi);
                    }
                }
                // 予告の内訳を観測に合わせる
                for (const LedgerFact& f : t.ledger) {
                    if (f.frame + 1 == w.d.frame) setLedger(s, i, f);
                    else if (f.frame + 1 > w.d.frame) until = std::min(until, f.frame + 1);
                }
                if (above >= 0) p.incoming.confirmed = std::min(p.incoming.confirmed, above);
            }
            if (w.d.frame > upTo) break;
            const int64_t next = nextEvent(w.d);
            if (next < INT64_MAX) until = std::min(until, next + 1);
            if (until <= w.d.frame) continue;
            step(s, until);
        }
    }
    // 相手の次の組が出るのを待つ間：出るフレームに幅が残っていれば、その中で一番早いフレームにする（出た組の「早くてもいつ」を、遅く数えない）。
    // 早くできるのは、前の手の終わりの見えた幅の分まで。出たのが見えていれば、見えた幅（lo〜hi）の中。まだ見えていなければ、最後の標本より後。
    // World がもうその先まで進んでいる分は loose に残し、出た時に spawnFrame から引く（step）。
    void earliest(Sim& s, int i) const {
        ai::DuelPlayer& p = s.w.d.player[i];
        int& loose = s.loose[size_t(i)];
        if (p.phase != ai::DuelPhase::Spawn) return;
        const Track& t = track_[size_t(i)];
        const PairFact* f = fact(i, p.nextPair);
        const bool seen = f && f->hi >= 0;
        if (p.field.dead()) loose = 0; // （次の組は無い。局の終わりは早めない）
        if (s.last < 0) s.last = p.at + s.over;
        int64_t first = p.at - loose;
        if (seen) first = first > f->hi ? f->lo : std::max(first, f->lo);
        else if (t.pairs == p.nextPair && !t.operating) first = std::max(first, t.tick + 1);
        p.at = std::max(s.w.d.frame, first), s.last = std::max(s.last, p.at);
        loose = int(p.at - first);
    }
    // 相手に6個より少なく降り、降った列がまだ分からない時：降る時間は列で変わるので、一番早い列・遅い列に降った時との差だけ、次の組は早い事も遅い事も
    // あり得る。before：降る前の盤。
    void fallsUnseen(Sim& s, const GameField& before) const {
        const ai::DuelPlayer& p = s.w.d.player[1 - me_];
        if (p.phase != ai::DuelPhase::Spawn || p.settleFrame != s.w.d.frame - 1 || p.dropped <= 0 || p.dropped >= W) return;
        if (const PairFact* f = fact(1 - me_, p.nextPair - 1); f && (f->order || f->coming)) return;
        const Timing& timing = setup_->timing;
        int floors[W];
        garbageFloors(before, floors);
        const auto [soonest, latest] = fallRange(floors, p.dropped, timing);
        const int64_t takes = p.at - p.settleFrame - timing.nextFrames;
        s.loose[size_t(1 - me_)] += int(std::max<int64_t>(0, takes - soonest));
        s.over += int(std::max<int64_t>(0, latest - takes));
    }
    void step(Sim& s, int64_t until) const {
        World& w = s.w;
        const int fly[2] = {w.d.player[0].incoming.flyCount, w.d.player[1].incoming.flyCount};
        const GameField before = w.d.player[1 - me_].field;
        const int bits = advanceObserved(w, me_, until);
        const int64_t frame = w.d.frame - 1;
        fallsUnseen(s, before);
        for (int i = 0; i < 2; ++i) {
            // 予告に見えた攻め：到着は、受けた席の時計で見えた標本の24F後
            Incoming& in = w.d.player[i].incoming;
            if (in.flyCount && (in.flyCount >= fly[i] || in.fly[size_t(in.flyCount - 1)].at == frame + setup_->timing.attackFlight))
                for (int k = 0; k < in.flyCount; ++k) {
                    Flight& f = in.fly[size_t(k)];
                    if (f.at != frame + setup_->timing.attackFlight) continue;
                    for (const ShownFact& shown : track_[size_t(i)].shown) {
                        // （受けた席の時計で、遅れは前後12Fまで）
                        if (shown.amount != f.amount || shown.at < frame - LAG || shown.at > frame + LAG) continue;
                        const int64_t lands = std::max<int64_t>(shown.at + setup_->timing.attackFlight, w.d.frame);
                        if (lands != f.at) f.at = int32_t(lands), ++s.fixes[size_t(Fix::LandAt)];
                        break;
                    }
                }
            if (!(bits >> i & 1)) continue;
            // 出た組の点を、観測と照らす
            ai::DuelPlayer& p = w.d.player[i];
            if (const PairFact* f = fact(i, p.nextPair - 1); f && f->hi >= 0) {
                bool differs = false;
                if (f->scoreRead && (p.scoring.score != f->score || p.scoring.pool != f->pool)) p.scoring.score = f->score, p.scoring.pool = f->pool, differs = true;
                if (f->bonusRead && p.scoring.allClear != f->bonus) p.scoring.allClear = f->bonus, differs = true;
                s.fixes[size_t(Fix::Score)] += differs;
            }
        }
        window(w);
        if (const int i = 1 - me_; bits >> i & 1) {
            int64_t& S = w.d.player[i].spawnFrame;
            S = std::max(S - std::exchange(s.loose[size_t(i)], 0), std::min<int64_t>(S, clock_.firstSpawn)); // （局の最初の組より早く出る組は無い）
            const PairFact* f = fact(i, w.d.player[i].nextPair - 1);
            s.wide = int(std::max<int64_t>(0, (f && f->hi >= 0 ? f->hi : std::exchange(s.last, -1)) - S)), s.last = -1;
            s.rival = rivalView(w, i), s.rivalAt = S;
        }
    }
    // 相手の組が出た瞬間に、相手から見えた姿。
    View rivalView(const World& from, int seat) const {
        World seen = from;
        if (listedSome_) seen.known = std::min(seen.known, windowKnown(seen.d));
        if (randomOn_)
            for (int k = 0; k < 2; ++k) {
                const ai::DuelPlayer& p = seen.d.player[k];
                const int next = p.nextPair - (p.phase == ai::DuelPhase::Spawn ? 0 : 1);
                const PairFact* f = fact(k, next);
                if ((!f || !f->coming) && !p.dropped)
                    if (const PairFact* prev = fact(k, next - 1); prev && prev->fellAt < 0 && prev->coming) f = prev;
                if (f && f->coming) seen.order[k] = f->coming, seen.d.nextGarbageOrder[size_t(k)] = f->coming, seen.d.columns[size_t(k)] = f->columns;
            }
        return view(seen, seat);
    }
    static constexpr int SURE = 4; // 相手の時計が1回に進む幅（置いた後は4F ずつ）
    static constexpr int LONGEST = 100; // 道の表の一番遅い確かめより長い（見ていない物の時刻の幅に使う）
    static constexpr int LAG = 12, EARLY = 30; // 相手の時計の遅れ、固定が標本の抜けの中にあった時に早まる分（波の長さ55F より短く）
    // 固定のフレーム。標本の抜けの中なら、着地の終わりの3F以上前（着地の残り1F＋確かめ2F）。
    static int64_t lockOf(const PairFact& f) { return f.seenHi < 0 ? f.lock : std::min(f.lock, std::max(f.lockLo, f.seenHi - 3)); }
    void place(Sim& s, int i, const PairFact& f) const {
        World& w = s.w;
        ai::DuelPlayer& p = w.d.player[i];
        int64_t check = f.check;
        if (const int64_t at = f.seenLo >= 0 ? std::clamp(check, f.seenLo, f.seenHi) : std::max(check, f.notBefore); at != check) check = at, ++s.fixes[size_t(Fix::CheckAt)];
        check = std::max(check, w.d.frame);
        const int64_t S = p.spawnFrame;
        // 終わりは、見えた幅の中（まだ見えていなければ、固定と着地の時計から）で、どれだけ早い事があり得るか。
        // 同じ盤になる置き方が2つ以上あれば、連鎖の長さの違いの分も。
        if (i != me_) s.over = int(std::max<int64_t>(0, (f.seenHi >= 0 ? f.seenHi : f.latest) - check)) + f.solved.spread, s.last = -1;
        s.loose[size_t(i)] = int(std::max<int64_t>(0, check - (f.seenLo >= 0 ? f.seenLo : f.uncertain ? f.soonest : std::max(f.notBefore, f.soonest)))) + f.solved.spread;
        // 相手の手の遅れ：出た時の盤が分かり、着地の終わりが SURE フレームより狭い幅で見えた組だけ（連鎖の長さが決まらない組は、終わりも決まらない）。
        // 出たのは幅の一番早い方（earliest）、終わりは遅い方で数えるので、本当の遅れより小さくは測らない。
        if (i != me_ && !f.late && !f.joined && !f.solved.spread && f.boardSure && p.field == f.board &&
            f.seenLo >= 0 && f.seenHi - f.seenLo < SURE && acquireWays())
            if (const int late = env::lateBy(p.field, f.solved.ids, int(f.seenHi - S), *setup_); late >= 0) s.late = std::max(s.late, late), ++s.lateCount, s.lates.add(late);
        // （net/world.h の putWay と同じ。色だけは、番号から引かずに見た色を使う）
        const int64_t lock = std::max(S, lockOf(f));
        w.before[i] = {true, p.field, p.scoring, p.chain, p.moves, S, lock, f.solved.id};
        // （出た所を見ていない組の下入力の点は、World の点との差から出す。全消しの待ちの2,100点は、実機の点にだけ入っている）
        const int soft = f.late && f.total >= 0 ? std::clamp(f.total - p.scoring.score - (p.scoring.allClear ? w.d.rules->allClearBonus : 0), 0, 60) : f.soft;
        w.d.place(i, placement(f.solved.id), f.hand, lock, soft);
        p.at = check;
    }
    // 前の手の途中（または置き先の分からない手）のまま次の組が出た：盤と確定を観測に合わせて、出現の手前まで進める。
    void finish(Sim& s, int i, const PairFact& f) const {
        if (s.w.d.player[i].phase == ai::DuelPhase::Control) ++s.w.d.player[i].moves;
        end(s, i, f.hi, f.lo, f.board);
    }
    // 前の手はもう終わっている：次の組は S（早くて lo）に出る。盤は board。
    void end(Sim& s, int i, int64_t S, int64_t lo, const GameField& board) const {
        ai::Duel& d = s.w.d;
        ai::DuelPlayer& p = d.player[i];
        Incoming& other = d.player[1 - i].incoming;
        if (p.chain.chains && !other.chainDone) confirmChain(other);
        p.chain = {}, p.phase = ai::DuelPhase::Spawn, p.at = std::max(d.frame, S), p.settleFrame = d.frame - 1;
        p.field = board;
        s.loose[size_t(i)] = int(p.at - lo);
        if (i != me_) s.over = 0, s.last = -1;
        s.w.before[i].on = false;
        ++s.fixes[size_t(Fix::Force)];
    }
    void setLedger(Sim& s, int i, const LedgerFact& f) const {
        Incoming& in = s.w.d.player[i].incoming;
        if (trayOf(in) == f.tray) return;
        in.confirmed = f.tray.confirmed, in.pending = f.tray.pending;
        in.fly = f.fly, in.flyCount = int8_t(f.flyCount);
        for (int k = 0; k < in.flyCount; ++k) in.fly[size_t(k)].at = std::max(in.fly[size_t(k)].at, int32_t(s.w.d.frame));
        ++s.fixes[size_t(Fix::Ledger)];
    }
    // 席 late の時計が by だけ遅れて見える姿にする：その席の時計で起きる物を後ろへずらす。
    static void delay(World& w, int late, int64_t by) {
        ai::DuelPlayer &p = w.d.player[late], &q = w.d.player[1 - late];
        const auto move = [&](int64_t& at) {
            if (at >= 0) at += by;
        };
        if (p.phase != ai::DuelPhase::Control) p.at += by;
        move(p.spawnFrame), move(p.lockFrame), move(p.settleFrame), move(p.confirmFrame), move(p.chain.lastWave), move(p.chain.confirmAt);
        for (int k = 0; k < p.incoming.ownCount; ++k) p.incoming.own[size_t(k)].at += int32_t(by);
        for (int k = 0; k < p.incoming.flyCount; ++k) p.incoming.fly[size_t(k)].at += int32_t(by);
        for (int k = 0; k < q.incoming.airCount; ++k) q.incoming.air[size_t(k)].at += int32_t(by);
        move(q.incoming.confirmAt);
        w.before[late].lock += by, w.before[late].spawn += by;
    }

    // ---- 予告の照らし合わせ ----------------------------------------------------------------------------------------
    void settleLedger(const PrimarySample14& s) {
        if (!live_ || lost_ || !s.seat[0] || !s.seat[1]) return;
        const Sim now = shown();
        if (now.w.d.state != RoundState::Playing) return;
        for (int i = 0; i < 2; ++i) {
            Track& t = track_[size_t(i)];
            const PrimarySeat14& seat = *s.seat[size_t(i)];
            if (!seat.trayKnown) continue;
            const ai::DuelPlayer& p = now.w.d.player[i];
            Tray mine = trayOf(p.incoming);
            const Tray read = trayOf(seat);
            // （降った物は、次の標本で予告から消える）
            if (p.phase == ai::DuelPhase::Spawn && p.settleFrame == now.w.d.frame - 1) mine.confirmed += p.dropped;
            if (mine == read) {
                t.differs = 0;
                continue;
            }
            // （飛んでいる分だけの違いは、着くまで待つ：同じフレームに向かい合わせに出た攻めを、画面は打ち消す前の数で24F見せる）
            const int wait = mine.confirmed == read.confirmed && mine.pending == read.pending ? setup_->timing.attackFlight + LEDGER_WAIT : LEDGER_WAIT;
            if (++t.differs < wait || track_[0].tick != track_[1].tick) continue;
            LedgerFact f;
            f.frame = bothKnown(), f.tray = read;
            // 飛んでいる物の到着：見えた標本の24F後（新しい方から）
            int left = read.flying;
            for (size_t k = t.shown.size(); k-- > 0 && left > 0 && f.flyCount < Incoming::FLY;) {
                const int amount = std::min(left, t.shown[k].amount);
                f.fly[size_t(f.flyCount++)] = {int32_t(t.shown[k].at + setup_->timing.attackFlight), amount}, left -= amount;
            }
            if (left > 0 && f.flyCount) f.fly[0].amount += left;
            else if (left > 0) f.fly[0] = {int32_t(f.frame + setup_->timing.attackFlight), left}, f.flyCount = 1;
            std::reverse(f.fly.begin(), f.fly.begin() + f.flyCount);
            t.ledger.push_back(f), t.differs = 0, ++counts.ledgerFixes;
        }
    }
    static constexpr int LEDGER_WAIT = 3; // 内訳が続けてこれだけの標本で違えば、観測の値にする

    // 控えの姿を進める。
    void advance() {
        if (bothKnown() - (check_.w.d.frame - 1) <= MOVE) return;
        run(check_, bothKnown() - KEEP);
    }
    // 観測で作り直す（局の途中から・置いた所を見ていない組がある時）。
    bool restart() {
        if (!observed_ || separate_) return false;
        const ai::Observation& o = seenObservation_;
        InAir air[2];
        for (int i = 0; i < 2; ++i)
            if (o.player[i].phase == Phase::Control) {
                const Track& t = track_[size_t(i)];
                const PairFact* f = fact(i, t.pairs);
                air[i] = {f && f->hi >= 0 ? i == me_ ? f->hi : f->lo : -1, t.scoreAt >= 0 ? std::max(0, o.player[i].scoring.score + (o.player[i].scoring.allClear ? base_.allClearBonus : 0) - t.scoreAt) : 0};
            }
        const auto kept = check_.fixes;
        const int late = check_.late, lateCount = check_.lateCount;
        const env::Lates lates = check_.lates;
        check_ = Sim{};
        check_.lates = lates;
        check_.late = late, check_.lateCount = lateCount, check_.loose = {LONGEST, LONGEST}, check_.over = 1 << 20; // （いま途中の手の時刻は、分からない。連鎖の残りの長さも）
        if (const PairFact* f = fact(1 - me_, track_[size_t(1 - me_)].pairs); f && f->hi >= 0) check_.wide = int(f->hi - f->lo);
        const ai::Duel d(o);
        check_.w = worldFromDuel(*setup_, d, pairs_.data(), count_, hidden(), air);
        // 標本 c の姿には、フレーム c − 1 が D だった席の「降り」がまだ入っていないので、フレーム c − 1 から始める（その席の D だけが、そこで進む）。
        // 観測の番号はここの番号と同じ。D がフレーム c − 1 だった席は Observation::overdue が 1 で、予告の時刻は観測の物（Duel は次のフレームより前の物を次のフレームに置く）。
        check_.w.d.frame = o.frame - 1;
        for (int i = 0; i < 2; ++i) {
            ai::DuelPlayer& p = check_.w.d.player[i];
            if (p.phase == ai::DuelPhase::Check || p.phase == ai::DuelPhase::Settle) p.at = std::max(p.at - d.overdue[i], check_.w.d.frame);
            check_.w.d.overdue[i] = 0;
            Incoming& in = p.incoming;
            in = o.ledgers.on ? o.ledgers.incoming[i] : o.player[i].incoming;
        }
        // 相手が組を持っている：出た所は標本の抜けの間（か、局に加わる前）で、見ていない。初めて見えたこの標本の姿を、相手から見える姿として控える
        // （根を作るたびに「いま出た」と置くと、自席がその後に動いた分が、相手の決めた時の姿に混じる）。
        if (const ai::DuelPlayer& q = check_.w.d.player[1 - me_]; q.phase == ai::DuelPhase::Control) {
            World seen = check_.w;
            seen.d.player[1 - me_].spawnFrame = seen.d.frame - 1;
            check_.rival = rivalView(seen, 1 - me_), check_.rivalAt = q.spawnFrame;
        }
        check_.fixes = kept, ++check_.fixes[size_t(Fix::Restart)];
        for (Track& t : track_) t.ledger.clear();
        lost_ = false, ++counts.restarts;
        return true;
    }
    void fill(Root& root, const Sim& s) const {
        root = Root{};
        root.world = s.w, root.seat = me_, root.world.loose = int16_t(s.loose[size_t(1 - me_)]);
        const ai::DuelPlayer& q = s.w.d.player[1 - me_];
        if (q.phase == ai::DuelPhase::Control && q.spawnFrame != s.w.d.frame - 1) {
            root.rivalInAir = true;
            root.rivalKnown = s.rivalAt >= 0 && s.rivalAt == q.spawnFrame;
            if (root.rivalKnown) root.rivalView = s.rival;
            root.rivalDelay = s.delay(), root.rivalPairs = s.lateCount;
            sight(root, track_[size_t(me_)].tick);
        }
    }
};

} // namespace juraic::net::real
