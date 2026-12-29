// Lv50's world of the real game begun anew (lv50/real/real_world.h, RealWorld::restart): samples that do not come for a while,
// and a round joined on its way.
//
// Rounds of the engine with the frame counts of the real game, both seats putting random pairs the straight way - torn, firing
// chains, up to seventy pieces of garbage above them - are shown a row a frame as the memory shows them (RowsOf). The world
// reads them with rows left out, and from a row in the middle on. From the row a fall of garbage begins in, and from the row a
// field goes quiet in, when that row is seen after the row before it, the world has the seat's next pair in the frame the
// round has it in, over a field of as many pieces with the colours where they are - whatever it reckoned on before, not having
// seen the pair put; as the garbage begins to fall, with as much left sure above the field.
//
// And rows read wrong, one in a hundred and fifty: the world goes on as the one that reads them right.
#include "ai/agents.h"
#include "play/memory/primary_madeup14.h"
#include "play/memory/primary_play14.h"
#include "lv50/real/real_world.h"
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>
using namespace juraic;
using namespace play::realgame;
#include "pairs_beyond_tests.h"

namespace {

int pieces(const GameField& g) {
    int n = g.f.count();
    for (int x = 0; x < W; ++x) n += g.row14[size_t(x)] != EMPTY;
    return n;
}
// The pieces of a colour are the same, each in its place (the columns of garbage left over a whole row are not looked at).
bool sameColours(const GameField& a, const GameField& b) {
    const auto colour = [](Cell c) { return c != EMPTY && c != GARBAGE; };
    for (int x = 0; x < W; ++x)
        for (int y = 0; y < 13; ++y)
            if (const Cell p = a.f.get(x, y), q = b.f.get(x, y); (colour(p) || colour(q)) && p != q) return false;
    return true;
}

// A round, with what it shows in each row.
struct Shown {
    std::vector<Round> round;
    std::vector<PrimarySample14> sample;
    // By seat, the row since which what comes is known from the rows alone: that of the first frame of a fall, or the first quiet
    // one after a landing, a chain or a fall (-1: not so, or a pair in the hands).
    std::vector<std::array<int, 2>> since;
    long falls = 0, more = 0, chains = 0; // falls of garbage, those with some left above the field
};
Shown playShown(uint64_t seed, bool network, int limit) {
    Shown out;
    const Rules rules = primaryRules14(true);
    Round r;
    r.start(rules, seed, 2, network ? overNetwork(primaryTiming14(true)) : primaryTiming14(true));
    Rng rng(seed, 55);
    for (int s = 0; s < 2; ++s)
        for (int x = 0; x < W; ++x) addGarbage(r.player[s].field, x, int(rng.below(3)));
    RowsOf rows;
    struct Hand {
        ai::InputPath path;
        Placement target;
        int step = 0;
        bool given = false;
    } hand[2];
    std::array<int, 2> since{-1, -1};
    std::array<bool, 2> busy{};
    while (int(out.round.size()) < limit) {
        for (int s = 0; s < 2; ++s)
            if (r.player[s].phase == Phase::Control && !r.player[s].incoming.total() && rng.below(200) == 0) r.player[s].incoming.confirmed = 6 * (1 + int(rng.below(12)));
        uint8_t buttons[2]{};
        for (int s = 0; s < 2; ++s) {
            const Player& p = r.player[s];
            const bool comes = p.phase == Phase::Next && p.wait == 1 && !p.field.dead();
            if (comes) hand[s].step = 0, hand[s].given = scripted(seed, s, p.nextPair, p.field, r.tsumo.pair(p.nextPair), r.timing, hand[s].target, hand[s].path);
            if ((p.phase == Phase::Control || comes) && hand[s].given && hand[s].step < hand[s].path.frames()) buttons[s] = hand[s].path.buttons[size_t(hand[s].step++)];
        }
        const Round before = r;
        PlayerEvents e[2];
        r.step(buttons, e);
        if (r.state != RoundState::Playing) break;
        PrimarySample14 s = rows.row(r, before, buttons, e);
        for (int i = 0; i < 2; ++i) {
            OwnedPublicPose14& p = s.seat[size_t(i)]->pose;
            ++p.count108; // (the counter of the real game: 10 as the first pair is in the hands)
            const int at = int(out.round.size());
            const bool falling = p.phase == 10, fell = !out.sample.empty() && out.sample.back().seat[size_t(i)]->pose.phase == 10;
            if (p.operating) since[size_t(i)] = -1;
            else if (falling && !fell) since[size_t(i)] = at, out.falls += 1, out.more += r.player[i].incoming.confirmed > 0;
            else if (busy[size_t(i)] && !p.fieldActive) since[size_t(i)] = at;
            busy[size_t(i)] = !p.operating && p.fieldActive;
            out.chains += e[i].chainEnded;
        }
        out.round.push_back(r), out.sample.push_back(s), out.since.push_back(since);
    }
    return out;
}

struct Count {
    long rows = 0, frame = 0, field = 0, above = 0, anew = 0;
};
// The seats of the world against those of the round in the row `at`, where the round alone tells what comes: `from` the first
// row read without a gap.
void compare(const Shown& shown, size_t at, size_t from, const juraic::net::real::Sim& now, Count& n) {
    const Round& real = shown.round[at];
    for (int i = 0; i < 2; ++i) {
        const Player& p = real.player[i];
        const int since = shown.since[at][size_t(i)];
        if (since <= int(from) || p.phase == Phase::Control || (p.phase == Phase::Next && p.wait <= 1)) continue;
        if (p.field.dead() || real.player[1 - i].field.dead()) continue; // (the round ends as a pair cannot come)
        ++n.rows;
        juraic::net::World w = now.w;
        int64_t read = -1;
        // (the other seat's pair is not put)
        for (int g = 0; g < 8 && read < 0 && w.d.state == RoundState::Playing; ++g)
            if (juraic::net::advanceUntil(w, w.d.frame + 400) >> i & 1) read = w.d.player[i].spawnFrame;
        const int64_t comes = real.frame + (p.phase == Phase::Next ? p.wait : p.wait + real.timing.nextFrames) - 1;
        const bool frame = read == comes, field = read >= 0 && pieces(w.d.player[i].field) == pieces(p.field) && sameColours(w.d.player[i].field, p.field);
        if (read < 0 && w.d.player[1 - i].phase == ai::DuelPhase::Dead) continue; // (the other seat, whose field is not known so, ends the round)
        // (later on an attack of the other seat may land or be taken off; one that landed in rows left out is known a few rows
        //  after them)
        const bool above = p.phase != Phase::Garbage || int(at) > since + 3 || at < from + 4 || now.w.d.player[i].incoming.confirmed == p.incoming.confirmed;
        n.frame += !frame, n.field += !field, n.above += !above;
        if ((!frame || !field || !above) && n.frame + n.field + n.above <= 6)
            std::printf("  frame %lld, seat %d, phase %d wait %d: the pair in %lld, read in %lld; pieces %d and %d; above %d and %d\n", (long long)real.frame, i, int(p.phase), p.wait,
                        (long long)comes, (long long)read, pieces(p.field), read >= 0 ? pieces(w.d.player[i].field) : -1, p.incoming.confirmed, now.w.d.player[i].incoming.confirmed);
    }
}

// A row of a seat read wrong; false: the row shows that already.
enum class Wrong { Quiet, Garbage, Busy, Falling };
constexpr std::array<const char*, 4> WRONG{"a busy field read as quiet", "a piece of garbage too many", "a quiet field read as busy", "garbage read as falling"};
bool misread(PrimarySeat14& t, Wrong wrong, Rng& rng) {
    OwnedPublicPose14& p = t.pose;
    if (wrong == Wrong::Garbage) return ++t.garbagePieces, ++t.pieces, ++t.columnPieces[size_t(rng.below(W))], true;
    if (p.operating || !p.lockedPairs) return false;
    if (wrong == Wrong::Quiet) return std::exchange(p.fieldActive, uint8_t(0)) != 0;
    if (wrong == Wrong::Busy) return std::exchange(p.fieldActive, uint8_t(1)) == 0;
    p.fieldActive = 1;
    return std::exchange(p.phase, 10u) != 10;
}
// The frame the next pair of seat i comes in as the world has it, and the pieces of the field it comes over (-1: in the hands, or none).
std::pair<int64_t, int> nextPair(const juraic::net::real::Sim& now, int i) {
    juraic::net::World w = now.w;
    if (w.d.player[i].phase == ai::DuelPhase::Control) return {-1, -1};
    for (int g = 0; g < 8 && w.d.state == RoundState::Playing; ++g)
        if (juraic::net::advanceUntil(w, w.d.frame + 400) >> i & 1) return {w.d.player[i].spawnFrame, pieces(w.d.player[i].field)};
    return {-1, -1};
}
// The rows of `shown` read right and, one in a hundred and fifty, wrong: the rows in which the two worlds have another next pair.
struct WrongCount {
    long rows = 0, misreads = 0, off = 0;
};
void readWrong(const Shown& shown, Wrong wrong, uint64_t seed, WrongCount& n) {
    juraic::net::real::RealWorld right(1, true, true), other(1, true, true);
    Rng rng(seed, 150 + uint64_t(wrong));
    for (const PrimarySample14& row : shown.sample) {
        PrimarySample14 s = row;
        if (rng.below(150) == 0) n.misreads += misread(*s.seat[size_t(rng.below(2))], wrong, rng);
        right.feed(row), other.feed(s);
        if (!right.ready()) continue;
        for (int i = 0; i < 2; ++i) {
            const auto next = nextPair(right.now(), i);
            if (next.first >= 0) ++n.rows, n.off += !other.ready() || nextPair(other.now(), i) != next;
        }
    }
}

// Full-column emptyDrop timing must not be used when row-14-full columns cannot absorb all missing pieces,
// or when a sample gap leaves it ambiguous whether pieces vanished on an open row-13 column.
bool testFallNextEmptyDrop() {
    const Timing timing = primaryTiming14(true);
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
    auto makeSeat = [&](int seat, uint32_t tick, uint32_t locked, bool operating, uint32_t phase, bool active,
                        const GameField& field, int confirmed) {
        PrimarySeat14 s;
        s.pose.seat = seat;
        s.pose.count108 = tick;
        s.pose.fieldState = 1, s.pose.playerState = 1;
        s.pose.lockedPairs = locked;
        s.pose.operating = operating ? 1 : 0;
        s.pose.fieldActive = active ? 1 : 0;
        s.pose.phase = phase;
        s.field = field;
        s.placed = operating;
        s.pairsKnown = operating;
        if (operating) s.pairs = pairs, s.pose.currentColors = {int(pairs[0].axis), int(pairs[0].child)};
        else s.windowKnown = true, s.window = pairs;
        s.counted = s.columnsKnown = s.trayKnown = true;
        s.trayConfirmed = confirmed;
        s.pieces = s.garbagePieces = 0;
        for (int x = 0; x < W; ++x) {
            int col = field.row14[size_t(x)] != EMPTY ? 1 : 0;
            for (int y = 0; y < 13; ++y) {
                const Cell c = field.f.get(x, y);
                if (c != EMPTY) ++col, s.garbagePieces += c == GARBAGE;
            }
            if (field.row14[size_t(x)] == GARBAGE) ++s.garbagePieces;
            s.columnPieces[size_t(x)] = uint8_t(col);
            s.pieces += col;
        }
        return s;
    };
    auto buildField = [](int full14Cols, int open13Cols) {
        GameField g;
        for (int x = 0; x < full14Cols + open13Cols; ++x) {
            for (int y = 0; y < 13; ++y) g.f.set(x, y, Cell(1 + (x + y) % 2));
            if (x < full14Cols) g.row14[size_t(x)] = Cell(3);
        }
        return g;
    };
    auto runCase = [&](int full14Cols, int open13Cols, int taken, uint32_t gap) -> int64_t {
        juraic::net::real::RealWorld world(1, true, true);
        const GameField before = buildField(full14Cols, open13Cols);
        GameField after = before;
        // Put one harmless piece in column 5 (height 0 -> 2) so pair 0 is solved.
        after.f.set(5, 0, pairs[0].axis), after.f.set(5, 1, pairs[0].child);
        auto step = [&](uint32_t tick, uint32_t locked, bool op, uint32_t phase, bool active, const GameField& f, int conf) {
            PrimarySample14 sample;
            sample.generation = 1, sample.serial = tick;
            sample.seat[0] = makeSeat(0, tick, 0, true, 0, false, GameField{}, 0);
            sample.seat[1] = makeSeat(1, tick, locked, op, phase, active, f, conf);
            world.feed(sample);
        };
        step(10, 0, true, 0, false, before, taken);
        step(11, 1, false, 0, true, after, taken);
        step(12, 1, false, 8, true, after, taken);
        step(13 + gap, 1, false, 10, true, after, 0);
        const auto* pf = world.fact(1, 0);
        return pf ? pf->next : -2;
    };
    bool ok = true;
    auto expect = [&](const char* name, int64_t got, int64_t want) {
        if (got != want) {
            std::printf("FAILED %s: got %lld, want %lld\n", name, (long long)got, (long long)want);
            ok = false;
        }
    };
    // 0 full14 columns, 1 open13 column, taken=1, gapped: cannot use emptyDrop -> -1.
    expect("fallNext: open13 only gapped", runCase(0, 1, 1, 20), -1);
    // 1 full14 column, 1 open13 column, taken=2: full14 can absorb at most 1 -> -1.
    expect("fallNext: full14 insufficient for taken=2", runCase(1, 1, 2, 0), -1);
    // 1 full14 column, 1 open13 column, taken=1, gapped: ambiguous whether piece vanished on open13 -> -1.
    expect("fallNext: full14+open13 gapped ambiguous", runCase(1, 1, 1, 20), -1);
    // 1 full14 column, 1 open13 column, taken=1, no gap: open13 would show in columnPieces, so emptyDrop applies.
    expect("fallNext: full14+open13 no gap uses emptyDrop", runCase(1, 1, 1, 0), 13 - 2 + timing.emptyDrop[1] + timing.nextFrames);
    // 2 full14 columns, 0 open13 columns, taken=2, gapped: only full14 can have hidden pieces -> emptyDrop applies.
    expect("fallNext: full14 only gapped uses emptyDrop", runCase(2, 0, 2, 5), 13 - 2 + timing.emptyDrop[2] + timing.nextFrames);
    return ok;
}

// Only columns whose 14th row is full after the counted pieces can hide an extra piece in fallOrder.
bool testFallOrderHiddenRow14() {
    const std::array<Pair, 3> pairs{{{Cell(1), Cell(2)}, {Cell(3), Cell(4)}, {Cell(2), Cell(3)}}};
    auto makeSeat = [&](int seat, uint32_t tick, uint32_t locked, bool operating, uint32_t phase, bool active,
                        const GameField& field, int confirmed, const std::array<int, W>& extra) {
        PrimarySeat14 s;
        s.pose.seat = seat;
        s.pose.count108 = tick;
        s.pose.fieldState = 1, s.pose.playerState = 1;
        s.pose.lockedPairs = locked;
        s.pose.operating = operating ? 1 : 0;
        s.pose.fieldActive = active ? 1 : 0;
        s.pose.phase = phase;
        s.field = field;
        s.placed = operating;
        s.pairsKnown = operating;
        if (operating) s.pairs = pairs, s.pose.currentColors = {int(pairs[0].axis), int(pairs[0].child)};
        else s.windowKnown = true, s.window = pairs;
        s.counted = s.columnsKnown = s.trayKnown = true;
        s.trayConfirmed = confirmed;
        s.pieces = s.garbagePieces = 0;
        for (int x = 0; x < W; ++x) {
            int col = field.row14[size_t(x)] != EMPTY ? 1 : 0;
            for (int y = 0; y < 13; ++y) {
                const Cell c = field.f.get(x, y);
                if (c != EMPTY) ++col, s.garbagePieces += c == GARBAGE;
            }
            if (field.row14[size_t(x)] == GARBAGE) ++s.garbagePieces;
            col += extra[size_t(x)];
            s.garbagePieces += extra[size_t(x)];
            s.columnPieces[size_t(x)] = uint8_t(col);
            s.pieces += col;
        }
        return s;
    };
    auto runOrder = [&](const GameField& before, int taken, const std::array<int, W>& extra) -> std::optional<std::array<uint8_t, W>> {
        juraic::net::real::RealWorld world(1, true, true);
        GameField after = before;
        after.f.set(5, 0, pairs[0].axis), after.f.set(5, 1, pairs[0].child);
        const std::array<int, W> zero{};
        auto step = [&](uint32_t tick, uint32_t locked, bool op, uint32_t phase, bool active, const GameField& f, int conf, const std::array<int, W>& ex) {
            PrimarySample14 sample;
            sample.generation = 1, sample.serial = tick;
            sample.seat[0] = makeSeat(0, tick, 0, true, 0, false, GameField{}, 0, zero);
            sample.seat[1] = makeSeat(1, tick, locked, op, phase, active, f, conf, ex);
            world.feed(sample);
        };
        step(10, 0, true, 0, false, before, taken, zero);
        step(11, 1, false, 0, true, after, taken, zero);
        step(12, 1, false, 8, true, after, taken, zero);
        step(13, 1, false, 10, true, after, 0, extra);
        const auto* pf = world.fact(1, 0);
        return pf ? pf->order : std::nullopt;
    };
    bool ok = true;
    auto checkFirst = [&](const char* name, const std::optional<std::array<uint8_t, W>>& ord, int wantFirst) {
        if (!ord || int((*ord)[0]) != wantFirst) {
            std::printf("FAILED %s: got %d, want %d\n", name, ord ? int((*ord)[0]) : -1, wantFirst);
            ok = false;
        }
    };
    // Column 0 is 13 high (row 14 empty), column 1 is 14 high (row 14 full); taken=1 with extra=0 -> only column 1 is hidden.
    {
        GameField g;
        for (int y = 0; y < 13; ++y) g.f.set(0, y, Cell(1 + y % 2)), g.f.set(1, y, Cell(1 + y % 2));
        g.row14[1] = Cell(3);
        checkFirst("fallOrder: open13 is visible, full14 is hidden (taken=1)", runOrder(g, 1, {0, 0, 0, 0, 0, 0}), 1);
        checkFirst("fallOrder: open13 saw piece (taken=1)", runOrder(g, 1, {1, 0, 0, 0, 0, 0}), 0);
    }
    // Column 0 is 12 high (row 14 empty) and receives 1 piece (reaches 13), column 1 is full14 (receives 0 counted);
    // taken=7 (1 row + 1 extra): column 0 did not reach 14, so only column 1 could have hidden the extra piece.
    {
        GameField g;
        for (int y = 0; y < 12; ++y) g.f.set(0, y, Cell(1 + y % 2));
        for (int y = 0; y < 13; ++y) g.f.set(1, y, Cell(1 + y % 2));
        g.row14[1] = Cell(3);
        checkFirst("fallOrder: col0 reaches 13 (not 14), full14 is hidden (taken=7)", runOrder(g, 7, {1, 0, 1, 1, 1, 1}), 1);
    }
    // Column 0 is 13 high (row 14 empty) and receives 1 counted piece (reaches 14); taken=7 (rows=1): column 0 can hide the extra.
    {
        GameField g;
        for (int y = 0; y < 13; ++y) g.f.set(0, y, Cell(1 + y % 2));
        checkFirst("fallOrder: open13 reaches 14 with rows=1, becomes hidden (taken=7)", runOrder(g, 7, {1, 1, 1, 1, 1, 1}), 0);
    }
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    if (!testFallNextEmptyDrop()) return 1;
    if (!testFallOrderHiddenRow14()) return 1;
    if (argc == 2 && std::string(argv[1]) == "--fall-edge") return 0;
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 24, limit = 1500;
    Count whole, gaps, joined;
    std::array<WrongCount, WRONG.size()> misreads;
    long falls = 0, more = 0, chains = 0;
    for (int k = 0; k < rounds; ++k) {
        const uint64_t seed = 3000 + uint64_t(k);
        const Shown shown = playShown(seed, k & 1, limit);
        falls += shown.falls, more += shown.more, chains += shown.chains;
        for (size_t w = 0; w < WRONG.size(); ++w) readWrong(shown, Wrong(w), seed, misreads[w]);
        Rng rng(seed, 77);
        for (int way = 0; way < 12; ++way) {
            Count& n = way == 0 ? whole : way < 5 ? gaps : joined;
            juraic::net::real::RealWorld world(1, true, true);
            size_t at = way < 5 ? 0 : 30 + size_t(rng.below(uint64_t(std::max<size_t>(shown.round.size(), 80) - 50))), from = at;
            for (int fed = 0; at < shown.round.size() && (way < 5 || fed < 200); ++at, ++fed) {
                // (rows left out: up to eighty, of a landing, a chain, a fall and the pair put before them)
                if (way > 0 && way < 5 && fed > 30 && rng.below(60) == 0) {
                    at += 1 + size_t(rng.below(80)), from = at;
                    if (at >= shown.round.size()) break;
                }
                const auto step = world.feed(shown.sample[at]);
                n.anew += step.restarted;
                if (world.ready()) compare(shown, at, from, world.now(), n);
            }
        }
    }
    const auto told = [](const char* what, const Count& n) {
        std::printf("%s: %ld times begun anew, %ld rows with the next pair to come: in another frame %ld, over another field %ld, with something else left above %ld\n", what, n.anew, n.rows, n.frame, n.field, n.above);
        return n.rows > 1000 && !n.frame && !n.field && !n.above;
    };
    std::printf("%ld falls of garbage (%ld with more left above), %ld chains\n", falls, more, chains);
    bool good = falls > 50 && more > 10 && chains > 20;
    good = told("read whole", whole) && good;
    good = told("rows left out", gaps) && good && gaps.anew > 20;
    good = told("joined on its way", joined) && good && joined.anew > 20;
    for (size_t w = 0; w < WRONG.size(); ++w) {
        const WrongCount& n = misreads[w];
        std::printf("%s: %ld rows read so; of %ld rows with the next pair to come, another one in %ld\n", WRONG[w], n.misreads, n.rows, n.off);
        good = good && n.misreads > 20 && n.off * 100 <= n.rows;
    }
    std::printf("%s\n", good ? "passed" : "FAILED");
    return good ? 0 : 1;
}
