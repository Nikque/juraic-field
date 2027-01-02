// Tests of the reading of the real game's screen (play/realgame_read.h), with pictures drawn here from rounds of this
// program as the table says the screen shows them:
//
//  1. The table as text: written and read again it is the same; a line not understood is named.
//  2. Pictures of every frame of rounds of two AIs and of random buttons, drawn at four sizes: the pieces at rest, the
//     pair in play (where it is, which way it turns, its colours), the window of the next pairs and the garbage
//     notice read are those of the round.
//  3. The same pictures followed frame after frame (Tracker): a new pair is seen in the frame before the one in which
//     it can be moved, of each side and of no other frame; what the AI is then shown (observeSpawn) is what the round
//     shows it (ai/observe.h) - the own field and phase, the frame, the pairs, the other side as far as one picture
//     tells. Pieces of a chain that move keep a field from standing still.
//  5. The AI plays 2P of rounds of this program through their screen and a pad (Driver), its buttons reaching the round
//     `lag` frames after they are sent: every pair goes where the AI chose; with a pad that is now and then a frame
//     early or late, the pair is found elsewhere at times, put right and still brought where the AI chose. The lag
//     measured from the screen is that of the pad.
//  6. The record of a reading (play/realgame_log.h): the readings and the buttons written are read back the same, the
//     lines of events.txt are there, pictures are kept every PICTURE_EVERY frames and when asked for (at most one in
//     PICTURE_GAP frames, MAX_PICTURES in all) and written as they were; the driver noting what it does sends the same
//     buttons as without, and notes each pair begun, the placement chosen, a pair put right and the lag measured.
//  7. The real game's menus (play/realgame_menu.h): the screens of the players and of the characters and their states
//     told by the colours of their points at any size of the picture, nothing else taken for them; the pad of 2P
//     presses A while the row of 2P is to be taken or 2P is to decide, MenuPresser::GAP pictures apart.
//  4. A pair of one colour is read the way it was turned before; a picture saved and read again is the same.
//     Followed with the rules of the game (Follower): where each pair came to rest is found, the pieces reckoned are
//     those read as the next pair appears, and a notice of more than the chains can have sent is held back.
//  5. A point of the table measured on the real game (measuredLayout): a piece with its face and shine is read, a
//     small dot, the background and the mark where the pair appears (red or orange) are not, a piece over that mark is
//     (red with its shine, green without), pale grey (bright or dim) is garbage, a bright light of the screen of no
//     colour of a piece is UNSURE. A reading with such a point takes nothing of that side's field.
#ifdef _WIN32
// (as in play/main.cpp the headers come after those of Windows, whose macros - near, far, small - are no names there)
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#endif
#define JURAIC_LV38_PART_AUDIT
#include "../ai/agents.h"
#include "../play/realgame_drive.h"
#include "../play/realgame_film.h"
#include "../play/realgame_log.h"
#include "../play/realgame_menu.h"
#include "../play/realgame_pace.h"
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

using namespace juraic;
using namespace play::realgame;

// The rounds drawn stand for the real game: they are played in its frames, as realGameTiming has them.
static const Timing DRAWN = Timing{};

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

// ---- pictures drawn as the table says ----------------------------------------------------------------------------

struct Canvas {
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;
    float sx = 1, sy = 1; // base pixels to pixels
    Canvas(int w, int h, const Layout& l) : width(w), height(h), pixels(size_t(w) * size_t(h) * 4, 0), sx(float(w) / float(l.baseWidth)), sy(float(h) / float(l.baseHeight)) {}
    Picture picture() const { return {pixels.data(), width, height, width * 4}; }
    // The base rectangle (x0, y0) - (x1, y1), cut below `top` (in base pixels: nothing above it is drawn).
    void fill(float x0, float y0, float x1, float y1, Rgb c, float top = -1e9f) {
        y0 = std::max(y0, top);
        const int i0 = std::max(0, int(std::lround(x0 * sx))), i1 = std::min(width, int(std::lround(x1 * sx)));
        const int j0 = std::max(0, int(std::lround(y0 * sy))), j1 = std::min(height, int(std::lround(y1 * sy)));
        for (int j = j0; j < j1; ++j)
            for (int i = i0; i < i1; ++i) {
                uint8_t* p = &pixels[(size_t(j) * size_t(width) + size_t(i)) * 4];
                p[0] = uint8_t(c.b), p[1] = uint8_t(c.g), p[2] = uint8_t(c.r), p[3] = 255;
            }
    }
};

static Rgb colorOf(const Layout& l, Cell cell) {
    for (const ColorRef& c : l.colors)
        if (c.cell == cell) return c.rgb;
    throw std::runtime_error("no colour in the table for a piece");
}

const Rgb ABOVE{40, 40, 60};    // what the screen shows above the field (no colour of the table)
const Rgb LIGHT{120, 230, 230}; // a light the screen draws over the field

// A piece of the field whose middle is `height` cells above the floor of the field.
static void piece(Canvas& c, const Layout& l, const SideLayout& d, int x, float height, Cell cell) {
    const float cx = d.left + (float(x) + 0.5f) * d.cellWidth, cy = d.bottom - height * d.cellHeight;
    const float hw = d.cellWidth * 0.43f, hh = d.cellHeight * 0.43f;
    c.fill(cx - hw, cy - hh, cx + hw, cy + hh, colorOf(l, cell), d.bottom - d.shownRows * d.cellHeight);
}

static void mark(Canvas& c, const Layout& l, Spot at, const Mark& m) {
    for (const Probe& q : m.probes) {
        const float r = l.patch + 2;
        if (q.rgb != Rgb{}) c.fill(at.x + q.dx - r, at.y + q.dy - r, at.x + q.dx + r, at.y + q.dy + r, q.rgb);
    }
}

// The marks that show `total` garbage pieces, the largest first, as many as there are places (false: more is waiting
// than the places show).
static bool marksFor(const Layout& l, int total, size_t places, std::vector<const Mark*>& out) {
    std::vector<const Mark*> byValue;
    for (const Mark& m : l.marks) byValue.push_back(&m);
    std::sort(byValue.begin(), byValue.end(), [](const Mark* a, const Mark* b) { return a->value > b->value; });
    out.clear();
    for (const Mark* m : byValue)
        while (total >= m->value && out.size() < places) out.push_back(m), total -= m->value;
    return total == 0;
}

// The words of an all clear as a record of the real game read them over the field of 2P (its pieces drawn in front of
// them): points 16 to 20 of columns 1 to 6, the lowest first (. nothing, 1 and 4 the colours, g garbage).
const char* const WORDS[5] = {"..44..", ".4444.", ".1414.", ".44g4.", ".4444."};

static void drawWords(Canvas& c, const Layout& l, const SideLayout& d) {
    for (int k = 16; k <= 20; ++k)
        for (int x = 0; x < W; ++x) {
            const char w = WORDS[k - 16][x];
            if (w == '.') continue;
            const float h = pointHeight(k), x0 = d.left + float(x) * d.cellWidth;
            c.fill(x0, d.bottom - (h + 0.25f) * d.cellHeight, x0 + d.cellWidth, d.bottom - (h - 0.25f) * d.cellHeight, colorOf(l, w == 'g' ? GARBAGE : Cell(w - '0')));
        }
}

struct Drawn {
    bool nextShown[2] = {};     // the window stood (not moving)
    Pair next[2][2]{};          // [side][next, next-next]
    bool noticeFits[2] = {};
    bool moving[2] = {};        // a chain or a lock: pieces drawn that move
};

// One frame of the round `r` as the screen would show it. `ready`: the screen before the round, the window standing.
// `noise`: pieces that move in the phases in which the screen shows them moving (a lock, a chain, garbage).
// quietLanding: a pair that has come to rest whole is drawn still where it lies (the real game shows it so until the
// next pair, a lock that starts no chain: its records), not as pieces that move. words: the words of an all clear over
// the field of 2P, behind its pieces (WORDS).
static Drawn draw(Canvas& c, const Layout& l, const Round& r, bool ready, Rng& noise, bool quietLanding = false, bool words = false) {
    Drawn out;
    std::fill(c.pixels.begin(), c.pixels.end(), uint8_t(0));
    for (int s = 0; s < 2; ++s) {
        const SideLayout& d = l.side[s];
        const Player& p = r.player[s];
        const float top = d.bottom - d.shownRows * d.cellHeight;
        c.fill(d.left, top - 3 * d.cellHeight, d.left + W * d.cellWidth, top, ABOVE);
        if (words && s == 1) drawWords(c, l, d);
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < H; ++y)
                if (const Cell cell = p.field.f.get(x, y)) piece(c, l, d, x, float(y) + 0.5f, cell);
        const auto pair = [&](const PairControl& at, Pair colors) {
            const float lift = at.upper ? 0.5f : 0.f;
            piece(c, l, d, at.x, float(at.y) + 0.5f + lift, colors.axis);
            piece(c, l, d, at.childX(), float(at.childY()) + 0.5f + lift, colors.child);
        };
        if (p.phase == Phase::Control) pair(p.pair, p.colors);
        else if (p.phase == Phase::Next && p.wait <= 1 && !ready && !p.field.dead()) pair(spawnPair(r.timing), r.tsumo.pair(p.nextPair)); // (one frame before it can be moved)
        // (the check after the landing, Timing::checkFrames at the end of Phase::Land: nothing moves on the screen)
        const bool landing = p.phase == Phase::Land && p.wait > r.timing.checkFrames;
        if (!ready && (p.phase == Phase::Split || (landing && !quietLanding) || p.phase == Phase::Wave || p.phase == Phase::Garbage)) {
            // Something moves: a piece between two places, a piece at rest hidden.
            out.moving[s] = true;
            int h[W];
            p.field.heights(h);
            const int x = int(noise.below(W));
            if (h[x] < 11) {
                // (one after the other: the order in which the arguments of a call are worked out is not fixed by C++)
                const Cell colour = l.colors[noise.below(5)].cell;
                const float half = 0.5f * float(noise.below(4));
                piece(c, l, d, x, float(h[x]) + 1.f + half, colour);
            } else {
                // (the column is too high for it: the piece over the lowest column instead, so that every picture of pieces
                //  that move shows one - of the first colour of the table and half a cell above, as the noise draws no more)
                const int low = int(std::min_element(h, h + W) - h);
                if (h[low] < 11) piece(c, l, d, low, float(h[low]) + 1.f, l.colors[0].cell);
            }
            const int y = int(noise.below(W));
            if (h[y] && noise.below(2)) {
                const float cx = d.left + (float(y) + 0.5f) * d.cellWidth, cy = d.bottom - (float(h[y]) - 0.5f) * d.cellHeight;
                c.fill(cx - d.cellWidth / 2, cy - d.cellHeight / 2, cx + d.cellWidth / 2, cy + d.cellHeight / 2, Rgb{}, top);
            }
            if (noise.below(3) == 0) {
                // A light the screen draws over the field: bright, of no colour of a piece.
                const float cx = d.left + float(noise.below(W - 1)) * d.cellWidth, cy = d.bottom - float(noise.below(12)) * d.cellHeight;
                c.fill(cx, cy - 2 * d.cellHeight, cx + 2 * d.cellWidth, cy, LIGHT, top);
            }
        }
        // The window: it moves on shortly before a pair appears (play/view.h drawNext).
        const int first = p.phase == Phase::Next && p.wait <= r.timing.nextShown && !ready ? 1 : 0;
        out.nextShown[s] = ready || !(p.phase == Phase::Next && p.wait <= r.timing.nextSlide && p.wait > r.timing.nextShown);
        if (out.nextShown[s])
            for (int n = 0; n < 2; ++n) {
                const Pair q = r.tsumo.pair(p.nextPair + first + n);
                out.next[s][n] = q;
                const float size = d.cellWidth * 0.35f;
                for (int k = 0; k < 2; ++k) {
                    const Spot at = d.next[n][k];
                    c.fill(at.x - size, at.y - size, at.x + size, at.y + size, colorOf(l, k ? q.child : q.axis));
                }
            }
        std::vector<const Mark*> marks;
        out.noticeFits[s] = marksFor(l, p.incoming.total(), d.notice.size(), marks);
        for (size_t k = 0; k < marks.size(); ++k) mark(c, l, d.notice[k], *marks[k]);
    }
    return out;
}

// The rounds of `seeds`, each played on its own by play(seed, counts), four at a time at most: their counts, in the order
// of the seeds.
template <class Counts, class Play> static std::vector<Counts> playedApart(const std::vector<uint64_t>& seeds, const Play& play) {
    std::vector<Counts> counts(seeds.size());
    std::atomic<size_t> next{0};
    const auto some = [&] {
        for (size_t i = next++; i < seeds.size(); i = next++) play(seeds[i], counts[i]);
    };
    std::vector<std::future<void>> others;
    for (unsigned k = 1; k < std::min(4u, std::thread::hardware_concurrency()); ++k) others.push_back(std::async(std::launch::async, some));
    some();
    for (std::future<void>& other : others) other.get();
    return counts;
}
static std::vector<uint64_t> seedsFrom(uint64_t first, size_t count) {
    std::vector<uint64_t> seeds(count);
    for (size_t i = 0; i < count; ++i) seeds[i] = first + i;
    return seeds;
}

// A scene of a round drawn, laid out here: 1P's field, the pairs that come over it, and the buttons 1P takes for each of
// them - from the frame before the pair can be moved, a frame each, the last of them held until the pair has locked - with
// the placement they bring it to. 2P takes no button. So it is the same scene whatever the AI plays and however long the
// next pair takes to come.
struct Scene {
    struct Move {
        Pair pair;
        std::vector<uint8_t> buttons;
        Placement at;
    };
    std::vector<const char*> rows; // 1P's field, the lowest row last (0: empty)
    std::vector<Move> moves;
    std::vector<Pair> after; // the pairs that come after those
};
// Plays it on the screen `l`, read and followed, with the noise of `stream` on the pictures; each(round, clock): after each
// picture followed, before the frame after it. Over once 1P has the pair after the last move. quietLanding: as draw.
template <class Each> static void playScene(const Layout& l, const Scene& scene, uint64_t stream, Follower& follow, const Each& each, bool quietLanding = false) {
    Round r;
    r.start(Rules{}, 120, 2, DRAWN);
    size_t piece = 0;
    const auto deal = [&](Pair p) { r.tsumo.piece[piece++] = p.axis, r.tsumo.piece[piece++] = p.child; };
    for (const Scene::Move& m : scene.moves) deal(m.pair);
    for (const Pair p : scene.after) deal(p);
    Canvas canvas(1280, 720, l);
    Rng noise(120, stream);
    int64_t clock = 1000;
    const auto show = [&](bool ready) {
        draw(canvas, l, r, ready, noise, quietLanding);
        follow.step(read(canvas.picture(), l), clock);
    };
    for (int f = 0; f < 45; ++f, ++clock) show(true);
    for (size_t k = 0; k < scene.rows.size(); ++k)
        for (int x = 0; x < W; ++x) r.player[0].field.f.set(x, int(scene.rows.size() - 1 - k), Cell(scene.rows[k][x] - '0'));
    const Player& p = r.player[0];
    size_t taken = 0; // (the buttons of the pair in play taken)
    PlayerEvents e[2];
    for (int f = 0; f < 4000; ++f, ++clock) {
        show(false);
        each(r, clock);
        const size_t move = size_t(p.moves);
        if (move == scene.moves.size() && p.phase == Phase::Control) return;
        uint8_t buttons[2] = {0, 0};
        if (move < scene.moves.size() && (p.phase == Phase::Control || (p.phase == Phase::Next && p.wait <= 1))) {
            const std::vector<uint8_t>& asked = scene.moves[move].buttons;
            buttons[0] = asked[std::min(taken++, asked.size() - 1)];
        }
        r.step(buttons, e);
        check(r.state == RoundState::Playing, "the round of the scene ends");
        if (!e[0].locked) continue;
        taken = 0;
        check(placementId(p.pair.placement()) == placementId(scene.moves[move].at), "the scene goes otherwise: its pair " + std::to_string(move + 1) + " put at placement " +
                                                                                       std::to_string(placementId(p.pair.placement())));
    }
    check(false, "the scene does not end");
}

// The cells a pair covers, in half cells, with their colours (a pair of one colour turned the other way is the same).
static bool sameCells(const PairControl& a, Pair ca, const PairControl& b, Pair cb) {
    int ax[2], ah[2], bx[2], bh[2];
    pairHalves(a, ax[0], ah[0], ax[1], ah[1]);
    pairHalves(b, bx[0], bh[0], bx[1], bh[1]);
    const Cell ac[2] = {ca.axis, ca.child}, bc[2] = {cb.axis, cb.child};
    const auto has = [&](int x, int h, Cell c) { return (bx[0] == x && bh[0] == h && bc[0] == c) || (bx[1] == x && bh[1] == h && bc[1] == c); };
    return has(ax[0], ah[0], ac[0]) && has(ax[1], ah[1], ac[1]);
}

static bool lyingOn(const PairControl& at, const GameField& g) {
    PairSeen s;
    s.seen = true, s.at = at;
    return pairLying(s, g);
}

// ---- 1. the table as text ----------------------------------------------------------------------------------------

static void testTableText() {
    Layout back;
    std::string error;
    for (const Layout& l : {sampleLayout(), measuredLayout()}) {
        const std::string text = formatLayout(l);
        check(parseLayout(text, back, &error), "the table written as text is not read again: " + error);
        check(formatLayout(back) == text, "the table read again from its text is another one");
    }
    {
        const Layout l = sampleLayout();
        check(parseLayout(formatLayout(l), back) && back == l, "the plain table read again from its text is another one");
    }
    check(parseLayout("# remark only\n\n  base 1920 1080  # and a remark\n", back, &error) && back.baseWidth == 1920 && back.colors.empty(), "a short table is not read");
    for (const char* bad : {"base 0 100", "color 9 1 2 3", "color 1 1 2", "color 1 1 2 300", "mark 6", "mark 6 1 2 3 4", "field 3 1 2 3 4 5",
                            "next 1 3 1 2 3 4", "notice 1 5", "pieces 4", "still 0", "base 10 10 10", "share 8 45", "share 8 45 101", "marked 1 7 1 5 1 2 3",
                            "marked 1 1 14 5 1 2 3", "marked 3 1 1 5 1 2 3", "marked 1 1 1 5", "marked 1 1 1 5 1 2", "markpatch -1"}) {
        check(!parseLayout(std::string("still 2\n") + bad + "\n", back, &error), std::string("a wrong line is read: ") + bad);
        check(error.rfind("line 2:", 0) == 0, std::string("a wrong line is not named: ") + bad + " -> " + error);
    }
    // (a table given in a file is used as it is read: with shares of nothing, a black point reads as no colour)
    check(parseLayout(formatLayout(sampleLayout()) + "share 0 0 0 0\n", back, &error), "a table with shares of nothing is not read: " + error);
    const uint8_t black[4] = {0, 0, 0, 255};
    Picture dark;
    dark.pixels = black, dark.width = dark.height = 1, dark.stride = 4;
    const Cell seen = piece(dark, back, Scale(dark, back), 0, 0);
    check(seen == EMPTY || seen == GARBAGE || seen == UNSURE, "a black point read with shares of nothing is a colour: " + std::to_string(int(seen)));
    std::cout << "the table as text: written and read again the same (the plain one and the measured one); wrong lines named\n";
}

// ---- 2. and 3. rounds drawn and read ------------------------------------------------------------------------------

struct Counts {
    long frames = 0, resting = 0, pairs = 0, nexts = 0, notices = 0, spawns = 0, observed = 0, otherInAir = 0, garbageShown = 0, movingFrames = 0, unclear = 0, moves = 0, placed = 0, checks = 0, misses = 0, held = 0;
};

// One frame of the round, the buttons of the AIs (null: random buttons).
static void stepRound(Round& r, ai::Agent* const agents[2], ai::Observation& o, Rng& hands, uint8_t held[2]) {
    uint8_t buttons[2];
    for (int s = 0; s < 2; ++s) {
        if (agents[s]) {
            ai::observe(r, s, o);
            buttons[s] = agents[s]->frame(o);
        } else {
            if (hands.below(4) == 0) {
                // (one after the other, as above)
                const uint8_t move = uint8_t(hands.below(32));
                const bool down = hands.below(3) != 0;
                held[s] = uint8_t(move | (down ? BTN_DOWN : 0));
            }
            buttons[s] = held[s];
        }
    }
    PlayerEvents e[2];
    r.step(buttons, e);
}

// Plays a round, draws every frame at width x height, reads it and follows it. `a`, `b`: the AIs of the two seats
// (null: random buttons).
static void playAndRead(const Layout& l, int width, int height, uint64_t seed, ai::Agent* a, ai::Agent* b, int frames, Counts& n) {
    const Rules rules;
    Round r;
    r.start(rules, seed, 2, DRAWN);
    Canvas canvas(width, height, l);
    Rng noise(seed, 7), hands(seed, 8);
    ai::Agent* agents[2] = {a, b};
    for (int s = 0; s < 2; ++s)
        if (agents[s]) agents[s]->startRound(s, seed + uint64_t(s));
    Follower follow;
    const Tracker& tracker = follow.tracker;
    int64_t clock = 1000; // (the frames of the clock do not begin at 0)
    // The screen before the round: both fields empty, the windows standing.
    for (int f = 0; f < 45; ++f) {
        draw(canvas, l, r, true, noise);
        follow.step(read(canvas.picture(), l), clock++);
        check(!tracker.spawned[0] && !tracker.spawned[1], "a pair seen before the round");
    }
    check(tracker.fromStart && tracker.knows(1, 0) && tracker.knows(1, 1) && !tracker.knows(1, 2), "the first two pairs are not learnt before the round");
    uint8_t held[2] = {};
    int total[2] = {}; // the garbage above each field, and the frame of the clock since which it has been so
    int64_t totalSince[2] = {clock, clock};
    ai::Observation o, mine;
    for (int f = 0; f < frames && r.state == RoundState::Playing; ++f, ++clock) {
        // (now and then a frame is not taken, as by a capture that misses one; not one in which a pair appears)
        const bool appears = (r.player[0].phase == Phase::Next && r.player[0].wait <= 2) || (r.player[1].phase == Phase::Next && r.player[1].wait <= 2);
        if (f % 97 == 13 && !appears) {
            stepRound(r, agents, o, hands, held);
            continue;
        }
        for (int s = 0; s < 2; ++s)
            if (r.player[s].incoming.total() != total[s]) total[s] = r.player[s].incoming.total(), totalSince[s] = clock;
        const Drawn shown = draw(canvas, l, r, false, noise);
        const Reading got = read(canvas.picture(), l);
        follow.step(got, clock);
        ++n.frames;
        for (int s = 0; s < 2; ++s) {
            const Player& p = r.player[s];
            const SideRead& g = got.side[s];
            const std::string where = "seed " + std::to_string(seed) + ", " + std::to_string(width) + "x" + std::to_string(height) + ", frame " + std::to_string(f) + ", side " + std::to_string(s) + ": ";
            n.movingFrames += shown.moving[s];
            n.unclear += g.unsure > 0;
            check(g.unsure == 0 || shown.moving[s], where + "a point not sure where no light is drawn");
            // The pieces at rest, where nothing moves.
            if (!shown.moving[s]) {
                GameField expected = p.field;
                expected.row14 = {};
                if (p.phase == Phase::Control && !p.pair.upper) {
                    // (a piece of the pair lying on the pieces is among them as one picture shows it)
                    const PairControl& q = p.pair;
                    const int lower = q.dir == DOWN ? 1 : 0;
                    const int x[2] = {lower ? q.childX() : q.x, lower ? q.x : q.childX()}, y[2] = {lower ? q.childY() : q.y, lower ? q.y : q.childY()};
                    const Cell c[2] = {lower ? p.colors.child : p.colors.axis, lower ? p.colors.axis : p.colors.child};
                    for (int k = 0; k < 2; ++k) {
                        int h[W];
                        expected.heights(h);
                        if (y[k] == h[x[k]] && y[k] < H) expected.f.set(x[k], y[k], c[k]);
                    }
                }
                check(restingField(g) == expected, where + "the pieces at rest are not read");
                ++n.resting;
            }
            // The pair in play, where it shows whole (or upright with its child above the screen).
            if (p.phase == Phase::Control) {
                const SideLayout& d = l.side[s];
                const auto visible = [&](int k) { return pointHeight(k) <= d.shownRows; };
                int ax, ah, cx, ch;
                pairHalves(p.pair, ax, ah, cx, ch);
                const bool whole = (visible(ah + 1) && visible(ch + 1)) || (p.pair.dir == UP && visible(ah));
                if (whole && !shown.moving[s]) {
                    const PairSeen seen = readPair(g, p.field, p.colors);
                    check(seen.seen, where + "the pair in play is not seen");
                    const Pair colors{seen.colors.axis, seen.childHidden ? p.colors.child : seen.colors.child};
                    check(sameCells(seen.at, colors, p.pair, p.colors), where + "the pair in play is not read where it is");
                    if (p.colors.axis != p.colors.child) check(seen.at.x == p.pair.x && seen.at.y == p.pair.y && seen.at.dir == p.pair.dir && seen.at.upper == p.pair.upper, where + "the pair is read turned another way");
                    ++n.pairs;
                }
            }
            if (shown.nextShown[s]) {
                for (int k = 0; k < 2; ++k)
                    check(g.nextRead[k] && g.next[k].axis == shown.next[s][k].axis && g.next[k].child == shown.next[s][k].child, where + "the window of the next pairs is not read");
                ++n.nexts;
            } else {
                check(!g.nextRead[0] && !g.nextRead[1], where + "a moving window is read");
            }
            if (shown.noticeFits[s]) {
                check(g.notice == p.incoming.total(), where + "the garbage notice reads " + std::to_string(g.notice) + " for " + std::to_string(p.incoming.total()));
                ++n.notices, n.garbageShown += p.incoming.total() > 0;
            }
            // Followed: a new pair in the frame before it can be moved, and in no other.
            const bool coming = p.phase == Phase::Next && p.wait == 1 && !p.field.dead();
            check(tracker.spawned[s] == coming, where + (coming ? "the new pair is not seen" : "a new pair is seen where none is"));
            if (!coming) continue;
            ++n.spawns;
            check(tracker.side[s].pairs == p.nextPair + 1, where + "the pairs given are not counted");
            check(follow.observe(s, rules, o), where + "nothing is observed");
            ai::observe(r, s, mine);
            const Player& me = o.self();
            check(o.me == s && o.frame == r.frame && me.phase == Phase::Next && me.wait == 1 && me.nextPair == p.nextPair, where + "the own phase or the frame is not observed");
            check(me.field.f == p.field.f, where + "the own field is not observed");
            for (int k = 0; k < 3; ++k) {
                const int i = p.nextPair + k;
                check(o.mine().known(i) && o.mine().pair(i).axis == mine.mine().pair(i).axis && o.mine().pair(i).child == mine.mine().pair(i).child, where + "a pair shown is not observed");
            }
            if (shown.noticeFits[s] && clock - totalSince[s] + 1 >= tracker.noticeFrames) {
                // (the notice is taken when it has read the same for Tracker::noticeFrames frames)
                check(me.incoming.total() == p.incoming.total(), where + "the garbage above the own field is not observed");
                // (garbage of a chain that still runs: the other side moves, and it waits for the chain)
                if (p.incoming.pending) check(me.incoming.pending == p.incoming.total(), where + "garbage of a chain that runs is observed as falling");
            }
            const Player& his = r.player[1 - s];
            const Player& seen = o.opponent();
            if (his.phase == Phase::Control && !lyingOn(his.pair, his.field) && tracker.side[1 - s].pair.seen) {
                check(seen.phase == Phase::Control && seen.field.f == his.field.f && sameCells(seen.pair, seen.colors, his.pair, his.colors), where + "the other side's pair in the air is not observed");
                ++n.otherInAir;
            }
            if (his.phase == Phase::Next && his.wait > 1 && !shown.moving[1 - s]) check(seen.field.f == his.field.f && seen.phase != Phase::Control, where + "the other side waiting for a pair is not observed");
            ++n.observed;
        }
        stepRound(r, agents, o, hands, held);
    }
    n.moves += r.player[0].moves + r.player[1].moves, n.placed += follow.placements;
    n.checks += follow.checks, n.misses += follow.misses, n.held += follow.held;
}

static void testRounds() {
    const auto started = std::chrono::steady_clock::now();
    const Layout l = sampleLayout();
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    Counts n;
    const int sizes[4][2] = {{BASE_WIDTH, BASE_HEIGHT}, {1920, 1080}, {2560, 1440}, {1280, 720}};
    for (int k = 0; k < 4; ++k) {
        const std::unique_ptr<ai::Agent> x3 = ai::makeAgent("x3", narrow), random = ai::makeAgent("random");
        check(x3 && random, "the agents x3 and random are not there");
        playAndRead(l, sizes[k][0], sizes[k][1], 31 + uint64_t(k), x3.get(), random.get(), 2500, n);
        playAndRead(l, sizes[k][0], sizes[k][1], 41 + uint64_t(k), nullptr, random.get(), 1500, n);
    }
    check(n.spawns > 300 && n.otherInAir > 50 && n.garbageShown > 50 && n.movingFrames > 1000 && n.unclear > 300, "the rounds read show too little");
    check(n.placed * 10 >= n.moves * 9, "the placements of fewer than nine pairs in ten are found: " + std::to_string(n.placed) + " of " + std::to_string(n.moves));
    check(n.checks > 200 && n.misses == 0, "the pieces reckoned are not those read as the next pair appears: " + std::to_string(n.misses) + " of " + std::to_string(n.checks));
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::cout << "rounds drawn at four sizes and read (" << n.frames << " frames, " << seconds << " s): the pieces at rest " << n.resting << " times, the pair in play " << n.pairs
              << ", the window " << n.nexts << ", the notice " << n.notices << " (" << n.garbageShown << " with garbage); " << n.spawns
              << " new pairs seen in the frame before they can be moved, and observed as the round shows them (the other side's pair in the air "
              << n.otherInAir << " times); " << n.unclear << " readings of a side under a light, not taken; the placements of " << n.placed << " pairs of "
              << n.moves << " found, the pieces reckoned as read " << n.checks - n.misses << " times of " << n.checks << ", " << n.held << " notices held back\n";
}

// The window of one side read as other pairs of the round. On the real game the person's side (1P) counted its pairs
// three short after pieces read wrong (its thirteenth record, fourth round) and learnt what its window showed at the
// wrong places; 2P, which is given the same pairs, then waited for colours that did not come, counted none of its
// pairs from its fifteenth on, and four of them fell with nothing played. Each side follows the pairs its own window
// showed; those the other side learnt are taken only where it has learnt none.
static void testSidesLearnApart() {
    const Layout l = sampleLayout();
    const Rules rules;
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    int seen = 0, missed = 0, shifted = 0;
    for (const uint64_t seed : {77, 78}) {
        const std::unique_ptr<ai::Agent> one = ai::makeAgent("x3", narrow), two = ai::makeAgent("x3", narrow);
        ai::Agent* agents[2] = {one.get(), two.get()};
        Round r;
        r.start(rules, seed, 2, DRAWN);
        for (int s = 0; s < 2; ++s) agents[s]->startRound(s, seed + uint64_t(s));
        Canvas canvas(1280, 720, l);
        Rng noise(seed, 7), hands(seed, 8);
        Follower follow;
        const Tracker& t = follow.tracker;
        int64_t clock = 1000;
        for (int f = 0; f < 45; ++f, ++clock) {
            draw(canvas, l, r, true, noise);
            follow.step(read(canvas.picture(), l), clock);
        }
        uint8_t held[2] = {};
        ai::Observation o;
        for (int f = 0; f < 2500 && r.state == RoundState::Playing; ++f, ++clock) {
            const Drawn shown = draw(canvas, l, r, false, noise);
            // (1P's window from its sixth pair on: the pairs three after those the round shows there)
            const Player& p1 = r.player[0];
            if (p1.nextPair >= 6 && shown.nextShown[0]) {
                const SideLayout& d = l.side[0];
                const int first = p1.phase == Phase::Next && p1.wait <= r.timing.nextShown ? 1 : 0;
                const float size = d.cellWidth * 0.35f;
                for (int n = 0; n < 2; ++n) {
                    const Pair q = r.tsumo.pair(p1.nextPair + first + n + 3);
                    for (int k = 0; k < 2; ++k)
                        canvas.fill(d.next[n][k].x - size, d.next[n][k].y - size, d.next[n][k].x + size, d.next[n][k].y + size, colorOf(l, k ? q.child : q.axis));
                }
                ++shifted;
            }
            follow.step(read(canvas.picture(), l), clock);
            const Player& p2 = r.player[1];
            if (p2.phase == Phase::Next && p2.wait == 1 && !p2.field.dead()) {
                ++seen;
                missed += !(t.spawned[1] && t.side[1].pairs == p2.nextPair + 1);
            }
            stepRound(r, agents, o, hands, held);
        }
    }
    check(shifted > 500 && seen >= 40 && missed == 0,
          "with the window of 1P read as other pairs, pairs of 2P not counted as they appear: " + std::to_string(missed) + " of " + std::to_string(seen));
    std::cout << "the window of 1P read as other pairs: the " << seen << " pairs of 2P counted as they appear\n";
}

// ---- 4. small things ---------------------------------------------------------------------------------------------

static void testOneColour() {
    // A pair of one colour upside down, in the air: read so while it was so before, and the other way round when it was.
    SideRead s;
    for (auto& column : s.point)
        for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = k >= 25 ? HIDDEN : EMPTY;
    s.point[3][10] = s.point[3][11] = s.point[3][12] = s.point[3][13] = 2; // (cells 5 and 6 of column 4)
    const GameField none;
    PairSeen before;
    before.seen = true, before.at.x = 3, before.at.y = 6, before.at.dir = DOWN, before.at.upper = false;
    const PairSeen down = readPair(s, none, {2, 2}, &before);
    check(down.seen && down.at.x == 3 && down.at.y == 6 && down.at.dir == DOWN, "a pair of one colour turned upside down is read the other way");
    before.at.y = 5, before.at.dir = UP;
    const PairSeen up = readPair(s, none, {2, 2}, &before);
    check(up.seen && up.at.y == 5 && up.at.dir == UP, "a pair of one colour standing up is read the other way");
    // Not the pair: its colours are others, or three pieces, or one piece between two places.
    check(!readPair(s, none, {3, 2}).seen, "pieces of other colours are read as the pair");
    s.point[0][0] = s.point[0][1] = 1;
    check(!readPair(s, none, {}).seen, "three pieces are read as a pair");
    s.point[0][0] = s.point[0][1] = EMPTY, s.point[3][13] = EMPTY;
    check(!readPair(s, none, {}).seen, "a piece between two places is read");
    std::cout << "a pair of one colour is read the way it was turned; other pieces are not read as the pair\n";
}

static void testPointRules() {
    const Layout l = measuredLayout();
    const SideLayout& d = l.side[1];
    // A square of the size of the picture the table was measured on, around the lower point of a cell: `colour` over
    // the given share of it (from its left), `white` over the next share, the rest the background of the field.
    const auto at = [&](int x, int y, Rgb colour, int share, Rgb white, int whiteShare) {
        Canvas c(2000, 1125, l);
        const Spot p = pointSpot(d, x, 2 * y);
        const float half = l.patch, from = p.x - half, width = 2 * half + 1;
        c.fill(p.x - 3 * half, p.y - 3 * half, p.x + 3 * half, p.y + 3 * half, Rgb{38, 46, 72});
        c.fill(from, p.y - half, from + width * float(share) / 100, p.y + half + 1, colour);
        c.fill(from + width * float(share) / 100, p.y - half, from + width * float(share + whiteShare) / 100, p.y + half + 1, white);
        return read(c.picture(), l).side[1].point[x][2 * y];
    };
    const Rgb red{158, 23, 24}, green{54, 185, 37}, white{240, 240, 245}, dim{140, 140, 150}, mark{200, 56, 54};
    check(at(0, 0, red, 50, white, 20) == 1 && at(4, 3, green, 60, white, 0) == 2, "a piece with its face and shine is not read");
    check(at(1, 2, green, 15, white, 50) == 2, "the upper part of a piece (its eyes) is not read");
    check(at(0, 0, red, 25, white, 5) == EMPTY, "a small dot of colour is read as a piece");
    check(at(0, 0, Rgb{38, 46, 72}, 100, white, 0) == EMPTY, "the background is read as a piece");
    check(at(DEATH_X, DEATH_Y, mark, 85, white, 0) == EMPTY && at(DEATH_X, DEATH_Y, Rgb{200, 145, 66}, 85, white, 0) == EMPTY,
          "the mark where the pair appears is read as a piece");
    check(at(DEATH_X, DEATH_Y, red, 60, white, 20) == 1 && at(DEATH_X, DEATH_Y, green, 60, white, 0) == 2, "a piece where the mark is is not read");
    check(at(2, 4, red, 70, white, 0) == 1, "two red pieces joined (no white between them) are not read away from the mark");
    check(at(3, 1, white, 60, white, 0) == GARBAGE && at(3, 1, dim, 40, dim, 0) == GARBAGE, "garbage is not read");
    check(at(2, 6, Rgb{120, 230, 230}, 60, white, 0) == UNSURE && at(2, 6, Rgb{230, 150, 200}, 70, white, 0) == UNSURE,
          "a light of the screen over the field is not read as not sure");
    check(at(2, 6, Rgb{60, 60, 70}, 100, white, 0) == EMPTY, "the dark of the field is read as not sure");
    // The eyes of a face of joined red pieces, under the shine: the strong colour lighter than the table's red (mean
    // 219 67 64 in a picture of the real game, 85 away from it), with the piece's warm white face. As not sure, the
    // reading of that side was taken by Tracker in none of 313 frames, and four pairs fell with nothing played.
    const Rgb shine{219, 67, 64}, face{250, 238, 230}, yellow{233, 143, 21};
    // Both points of a cell, drawn as `at` draws one: the lower point, then the upper one.
    const auto cell = [&](int x, int y, Rgb low, int lowShare, Rgb high, int highShare, int whiteShare) {
        Canvas c(2000, 1125, l);
        const float half = l.patch, width = 2 * half + 1;
        const Spot a = pointSpot(d, x, 2 * y), b = pointSpot(d, x, 2 * y + 1);
        c.fill(a.x - 3 * half, b.y - 3 * half, a.x + 3 * half, a.y + 3 * half, Rgb{38, 46, 72});
        for (const auto& [p, colour, share] : {std::tuple{a, low, lowShare}, std::tuple{b, high, highShare}}) {
            const float from = p.x - half;
            c.fill(from, p.y - half, from + width * float(share) / 100, p.y + half + 1, colour);
            if (share) c.fill(from + width * float(share) / 100, p.y - half, from + width * float(share + whiteShare) / 100, p.y + half + 1, face);
        }
        const SideRead r = read(c.picture(), l).side[1];
        return std::pair{r.point[x][2 * y], r.point[x][2 * y + 1]};
    };
    check(cell(0, 1, red, 50, shine, 40, 40) == std::pair<Cell, Cell>{1, 1}, "the eyes of a face of red pieces (the strong colour lighter than the table) are not read as red");
    // (lighter still, 237 77 74: 108 from the red of the table and 85 from its yellow; by its hue it is red. A point
    //  on the border of a yellow piece and a green one, 165 202 62, is near neither by its hue)
    check(cell(3, 1, red, 50, Rgb{237, 77, 74}, 30, 50) == std::pair<Cell, Cell>{1, 1}, "a red piece lit lighter still is read as yellow");
    check(at(3, 1, Rgb{165, 202, 62}, 25, face, 50) == UNSURE, "a point between a yellow piece and a green one is read as a piece");
    // (the hue alone is not enough: the edge of a red piece above the screen over the face of a yellow one, and words
    //  the screen draws over the field, have the hue of a colour too; the other point of the cell has to be a piece of
    //  that colour)
    check(cell(2, 11, yellow, 50, shine, 40, 40) == std::pair<Cell, Cell>{4, UNSURE}, "the edge of a red piece over the face of a yellow one is read as red");
    check(cell(2, 3, shine, 40, Rgb{38, 46, 72}, 0, 40) == std::pair<Cell, Cell>{UNSURE, EMPTY}, "a lit red with no piece in the rest of its cell is read as red");
    check(at(2, 6, shine, 70, white, 0) == UNSURE && at(2, 6, shine, 70, Rgb{235, 235, 245}, 20) == UNSURE,
          "a bright colour near no colour of the table, without the warm white of a piece's face, is read as a piece");
    check(at(DEATH_X, DEATH_Y, Rgb{227, 64, 64}, 85, white, 0) == EMPTY && at(DEATH_X, DEATH_Y, Rgb{222, 63, 61}, 85, white, 0) == EMPTY,
          "the mark where the pair appears, in its lighter reds, is read as a piece");
    std::cout << "the measured table: pieces, small dots, the background, the mark where the pair appears and garbage read as they should\n";
}

// A reading with a point not sure (a light of the screen) takes nothing of that side's field: the pieces neither
// change nor stand still in it, no new pair is seen in it, and the frames after it go on as if it had not been. The
// notice is taken when it has read the same for Tracker::noticeFrames frames.
static void testUnclearFrames() {
    Reading clear;
    for (SideRead& side : clear.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {2, 3}, side.next[1] = {4, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    clear.side[1].point[0][0] = clear.side[1].point[0][1] = clear.side[1].point[0][2] = clear.side[1].point[0][3] = 1;
    Reading fog = clear;
    fog.side[1].point[4][9] = UNSURE, fog.side[1].unsure = 1;
    Reading coming = clear;
    coming.side[1].point[SPAWN_X][23] = 3; // (the pair where pairs appear: its axis half a cell up, its child above the screen)
    Reading comingInFog = coming;
    comingInFog.side[1].point[4][9] = UNSURE, comingInFog.side[1].unsure = 1;
    Tracker t;
    int64_t at = 100;
    for (int f = 0; f < 5; ++f) t.step(clear, at++);
    const GameField before = t.side[1].resting;
    check(t.still(1) && before.f.get(0, 1) == 1, "a field read clear does not stand still");
    t.step(fog, at++);
    check(!t.still(1) && t.side[1].resting == before && !t.side[1].clear, "a reading with a point not sure is taken for the field");
    t.step(clear, at++);
    check(t.still(1), "after a reading with a point not sure the field does not stand still again at once");
    t.step(comingInFog, at++);
    check(!t.spawned[1] && t.side[1].pairs == 0, "a new pair is seen in a reading with a point not sure");
    t.step(coming, at++);
    check(t.spawned[1] && t.side[1].pairs == 1 && t.side[1].lastSeen.colors.axis == 3, "the new pair is not seen in the clear reading after it");
    // The notice: a value read for fewer frames than noticeFrames is not taken.
    Reading noted = clear;
    noted.side[0].notice = 720;
    t.step(noted, at++), t.step(clear, at++);
    check(t.side[0].notice == 0, "a notice read for one frame is taken");
    for (int f = 0; f < t.noticeFrames; ++f) t.step(noted, at++);
    check(t.side[0].notice == 720, "a notice read for noticeFrames frames is not taken");
    // A new pair hidden by a light as it appeared: taken when it is seen after it, moved already; not without the light.
    Reading empty = clear;
    for (auto& column : empty.side[1].point)
        for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
    Reading moved = empty;
    moved.side[1].point[3][21] = moved.side[1].point[3][22] = 2, moved.side[1].point[3][23] = 3; // (axis 2 half a cell up in the fourth column, child 3 above it)
    Reading movedInFog = moved;
    movedInFog.side[1].point[0][3] = UNSURE, movedInFog.side[1].unsure = 1;
    for (int light = 0; light < 2; ++light) {
        Tracker u;
        for (int f = 0; f < u.roundGap + 5; ++f) u.step(empty, at++);
        check(u.fromStart && u.knows(1, 0) && u.pairOf(1, 0).axis == 2 && u.pairOf(1, 0).child == 3, "the first pairs are not learnt before the round");
        if (light) u.step(movedInFog, at++);
        u.step(moved, at++);
        check(u.spawned[1] == (light == 1) && u.late[1] == (light == 1) && u.side[1].pairs == light, light ? "a pair hidden as it appeared is not taken when seen after the light"
                                                                                                          : "a pair away from where pairs appear is taken for a new one without a light");
    }
    std::cout << "a reading with a point not sure takes nothing of the field and does not stop what follows; the notice is taken when it has stayed\n";
}

// What the real game showed (its record of 2026-10-16): a pair just appeared, moved at once, its axis read as another
// colour in one picture - it is still the pair in hand, not a new one. And the window of the next pairs moves for some
// frames as a pair appears, reading as other pairs on its way: the pairs after a new one are learnt from the window once
// it stands still.
static void testPairsSeenOnce() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {1, 5}, side.next[1] = {3, 1};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [](Reading r, Pair next, Pair after) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
        return r;
    };
    int64_t at = 5000;
    Tracker t;
    for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
    check(t.knows(1, 0) && t.knows(1, 1) && t.pairOf(1, 0).axis == 1 && t.pairOf(1, 1).axis == 3, "the first pairs are not learnt before the round");
    // The first pair of 1P appears (axis 1 half a cell up where pairs appear, its child above the screen) as the window
    // moves on: on its way it reads as 3 1 / 4 4, then stands still at 3 1 / 2 2.
    Reading coming = window(empty, {3, 4}, {4, 4});
    coming.side[0].point[SPAWN_X][23] = 1;
    coming.side[1] = empty.side[1];
    t.step(coming, at++);
    check(t.spawned[0] && t.side[0].pairs == 1, "the first pair is not seen");
    Reading wrong = window(coming, {3, 1}, {2, 2}); // (the axis read in one picture as the colour of the pair that comes next)
    wrong.side[0].point[SPAWN_X][23] = 3;
    t.step(wrong, at++);
    Reading moved = window(empty, {3, 1}, {2, 2});
    moved.side[0].point[SPAWN_X - 1][23] = 1;
    for (int f = 0; f < 3; ++f) t.step(moved, at++);
    check(t.side[0].pairs == 1, "a pair in hand read as another colour in one picture is taken for a new pair (" + std::to_string(t.side[0].pairs) + " pairs)");
    check(t.knows(1, 1) && t.knows(1, 2) && t.pairOf(1, 1).axis == 3 && t.pairOf(1, 1).child == 1 && t.pairOf(1, 2).axis == 2 && t.pairOf(1, 2).child == 2 && t.doubts == 0,
          "the pairs after the new one are learnt from the window on its way (" + std::to_string(t.doubts) + " readings did not fit)");
    // Between two rounds both fields stand empty, a point read as a piece in one picture of it (a light): the next round
    // is seen begin all the same.
    Tracker u;
    for (int f = 0; f < u.roundGap + 5; ++f) u.step(empty, at++);
    Reading played = empty;
    played.side[0].point[0][0] = played.side[0].point[0][1] = played.side[1].point[2][0] = played.side[1].point[2][1] = 4;
    Reading first = empty;
    first.side[0].point[SPAWN_X][23] = 1; // (the round has a pair: a round ends only after one)
    u.step(first, at++);
    for (int f = 0; f < 40; ++f) u.step(played, at++);
    const int rounds = u.rounds;
    Reading stray = empty;
    stray.side[0].point[4][9] = 2;
    for (int f = 0; f < u.roundGap / 2; ++f) u.step(empty, at++);
    u.step(stray, at++);
    for (int f = 0; f < u.roundGap / 2 + 5; ++f) u.step(empty, at++);
    check(u.rounds == rounds + 1, "a point read as a piece in one picture between two rounds hides the round that begins");
    // A pair that appears under a light, first seen when the light is gone half a cell below where pairs appear, its
    // child still above the screen, falling by itself: it is the pair that came. (On the real game, after a chain, such a
    // pair was taken for none - its own points counted as pieces falling, there being no pair in hand to leave them out -
    // and no pair of 2P was seen for the rest of the round: 20 seconds that nothing played.)
    {
        Tracker v;
        for (int f = 0; f < v.roundGap + 5; ++f) v.step(empty, at++);
        Reading still = empty;
        still.side[1].point[0][0] = still.side[1].point[0][1] = 4; // (a piece at rest)
        for (int f = 0; f < 10; ++f) v.step(still, at++);
        Reading lit = still;
        lit.side[1].unsure = 3;
        for (int f = 0; f < 4; ++f) v.step(lit, at++);
        Reading pair = still;
        pair.side[1].point[SPAWN_X][22] = pair.side[1].point[SPAWN_X][23] = 1; // (the axis, 1, a cell below the top; its child above the screen)
        for (int f = 0; f < 6; ++f) v.step(pair, at++);
        check(v.side[1].pairs == 1 && v.side[1].inHand, "a pair first seen half a cell below where pairs appear after a light, its child above the screen, is not seen");
    }
    // ... and not one above where pairs appear: on a screen that shows a part of the 13th row, a piece there after a light,
    // of the colour of the axis that comes, its point above beyond the screen, is no pair (in a round drawn and read, a
    // piece drawn moving over a column eleven high as garbage fell was taken for one).
    {
        Reading tall = empty;
        for (SideRead& side : tall.side)
            for (auto& column : side.point)
                for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12.4f ? HIDDEN : EMPTY;
        Tracker v;
        for (int f = 0; f < v.roundGap + 5; ++f) v.step(tall, at++);
        Reading still = tall;
        for (int k = 0; k < 22; ++k) still.side[1].point[SPAWN_X][k] = k / 2 % 2 ? 3 : 4; // (the third column eleven high)
        for (int f = 0; f < 10; ++f) v.step(still, at++);
        Reading lit = still;
        lit.side[1].unsure = 3;
        for (int f = 0; f < 4; ++f) v.step(lit, at++);
        Reading above = still;
        above.side[1].point[SPAWN_X][24] = 1; // (the lower half of the 13th row, the point above it beyond the screen)
        for (int f = 0; f < 6; ++f) v.step(above, at++);
        check(v.knows(1, 0) && v.pairOf(1, 0).axis == 1 && v.side[1].pairs == 0, "a piece above where pairs appear after a light, the point above it beyond the screen, is taken for a pair");
    }
    // The pair in hand not shown in one picture (turning), a piece at rest missing in that picture (a piece moving drawn
    // over it): the pair is still in hand - the pieces under a pair in play do not go -, not a new pair when it shows
    // again where pairs appear. (In a round drawn and read the pair, turned up into the 13th row where pairs appear, its
    // child alone showing there, was counted again.)
    {
        Tracker v;
        for (int f = 0; f < v.roundGap + 5; ++f) v.step(empty, at++);
        Reading still = empty;
        still.side[1].point[0][0] = still.side[1].point[0][1] = 4, still.side[1].point[0][2] = still.side[1].point[0][3] = 2; // (two pieces at rest)
        for (int f = 0; f < 10; ++f) v.step(still, at++);
        Reading pair = still;
        pair.side[1].point[SPAWN_X][23] = 1; // (where pairs appear, its child above the screen)
        for (int f = 0; f < 3; ++f) v.step(pair, at++);
        check(v.side[1].pairs == 1 && v.side[1].inHand, "the first pair is not seen");
        Reading missing = still;
        missing.side[1].point[0][2] = missing.side[1].point[0][3] = EMPTY;
        v.step(missing, at++);
        for (int f = 0; f < 4; ++f) v.step(pair, at++);
        check(v.side[1].pairs == 1 && v.side[1].inHand, "the pair in hand, not shown in a picture with a piece at rest missing, is counted again (" + std::to_string(v.side[1].pairs) + " pairs)");
        // (the pieces missing in readings in a row: gone - a chain, the pair put unseen - and the pair is let go)
        for (int f = 0; f < 2; ++f) v.step(missing, at++);
        check(!v.side[1].inHand, "the pair in hand is kept with the pieces under it gone");
    }
    std::cout << "a pair read as another colour in one picture is the same pair; the window of the next pairs is read once it stands still; a round is seen begin through a point read wrong in one picture; a pair first seen after a light, its child above the screen, is the pair that came, a piece above where pairs appear none; the pair in hand kept through a picture with a piece missing\n";
}

// The screens before a round (the title, the menus) may read as two empty fields and a window standing still. On the
// real game (a record of a reading) the first two pairs were learnt so from a menu, the first pair of the round, of
// other colours, was taken for none, and nothing played 2P through the whole round. The window taken is the one that
// stands still last before the first pair: one read for a few pictures (moving) is not; the window moved on as the
// first pair comes (the second pair first) gives the third. A first pair of other colours than those learnt, seen
// where pairs appear in two clear readings in a row, is the first pair all the same; seen in one only, it is none.
static void testWindowBeforeRound() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [](Reading r, Pair next, Pair after) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
        return r;
    };
    const auto is = [](const Tracker& t, int i, Pair p) { return t.knows(1, i) && t.pairOf(1, i).axis == p.axis && t.pairOf(1, i).child == p.child; };
    const Reading menu = window(empty, {1, 4}, {4, 4});
    Reading lit = menu;
    lit.side[0].unsure = lit.side[1].unsure = 5;
    Reading unread = empty;
    for (SideRead& side : unread.side) side.nextRead[0] = side.nextRead[1] = false;
    int64_t at = 20000;
    {
        Tracker t;
        for (int f = 0; f < t.roundGap + 5; ++f) t.step(menu, at++);
        check(is(t, 0, {1, 4}) && is(t, 1, {4, 4}), "the window of a screen before the round is not learnt as it was on the real game");
        for (int f = 0; f < 20; ++f) t.step(lit, at++);
        // The round's screen: the window stands at 5 5 / 3 5, reads for three pictures as 5 5 / 5 5 and 3 3 / 3 3 (moving).
        for (int f = 0; f < 20; ++f) t.step(window(empty, {5, 5}, {3, 5}), at++);
        for (int f = 0; f < 3; ++f) t.step(window(empty, {5, 5}, {5, 5}), at++);
        for (int f = 0; f < 3; ++f) t.step(window(empty, {3, 3}, {3, 3}), at++);
        for (int f = 0; f < 20; ++f) t.step(window(empty, {5, 5}, {3, 5}), at++);
        check(is(t, 0, {5, 5}) && is(t, 1, {3, 5}), "the first pairs are not those of the window that stood last before the round");
        // The window moves on as the first pair comes, and stands at 3 5 / 5 1 for nine pictures before it appears.
        for (int f = 0; f < 9; ++f) t.step(window(empty, {3, 5}, {5, 1}), at++);
        check(is(t, 0, {5, 5}) && is(t, 1, {3, 5}) && is(t, 2, {5, 1}), "the window moved on before the first pair is taken for the first pairs");
        Reading first = window(empty, {3, 5}, {5, 1});
        first.side[0].point[SPAWN_X][23] = first.side[1].point[SPAWN_X][23] = 5; // (the axis half a cell up where pairs appear, its child above the screen)
        t.step(first, at++);
        check(t.spawned[0] && t.spawned[1] && t.side[0].pairs == 1 && t.side[1].pairs == 1, "the first pair of a round is not seen after a window learnt on a screen before it");
    }
    {
        // No window read on the round's screen: the first pair, of other colours than those learnt, is the first pair.
        Tracker t;
        for (int f = 0; f < t.roundGap + 5; ++f) t.step(menu, at++);
        for (int f = 0; f < 20; ++f) t.step(lit, at++);
        for (int f = 0; f < 20; ++f) t.step(unread, at++);
        Reading first = unread;
        first.side[0].point[SPAWN_X][23] = first.side[1].point[SPAWN_X][23] = 5;
        t.step(first, at++);
        check(!t.spawned[0] && !t.spawned[1], "a first pair of other colours than those learnt is taken in one reading");
        const int64_t seen = at - 1;
        t.step(first, at++);
        check(t.side[0].pairs == 1 && t.side[1].pairs == 1 && t.side[1].inHand && t.side[1].spawnedAt == seen,
              "a first pair of other colours than those learnt, seen where pairs appear in two readings, is not the first pair");
        check(t.side[1].colors.axis == 5 && !is(t, 0, {1, 4}), "the pairs learnt on a screen before the round are kept after its first pair showed them wrong");
    }
    {
        // ... seen in one reading only (a light, a point read wrong): no pair, and what was learnt stays.
        Tracker t;
        for (int f = 0; f < t.roundGap + 5; ++f) t.step(menu, at++);
        Reading stray = menu;
        stray.side[1].point[SPAWN_X][23] = 5;
        t.step(stray, at++);
        for (int f = 0; f < 10; ++f) t.step(menu, at++);
        check(t.side[1].pairs == 0 && is(t, 0, {1, 4}), "a point read where pairs appear in one reading is taken for the first pair");
    }
    std::cout << "the window taken before a round is the one that stood last; the first pair of other colours than learnt is seen in two readings\n";
}

// After garbage fell under a light (on the real game: the other side's chain), the next pair was first seen in a clear
// reading half a cell below where pairs appear, both pieces showing, of the colours of the pair that comes: it is the
// pair that came. (Its own pieces, with no pair in hand, counted as pieces above the field, and the pieces that fell
// before the light were still counted so in the first reading after it: no pair of 2P was seen to the end of the round.)
// And the window moves on before a pair appears: the pair after the two it showed is learnt then.
static void testPairsAfterLight() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {1, 5}, side.next[1] = {3, 1};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [](Reading r, Pair next, Pair after) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
        return r;
    };
    const auto is = [](const Tracker& t, int i, Pair p) { return t.knows(1, i) && t.pairOf(1, i).axis == p.axis && t.pairOf(1, i).child == p.child; };
    int64_t at = 40000;
    Tracker t;
    for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
    // The first pair of 2P (1 5) appears; the window moves on to 3 1 / 2 2 and stands.
    Reading first = window(empty, {3, 1}, {2, 2});
    first.side[1].point[SPAWN_X][23] = 1;
    for (int f = 0; f < 4; ++f) t.step(first, at++);
    check(t.side[1].pairs == 1 && is(t, 1, {3, 1}) && is(t, 2, {2, 2}), "the pairs after the first one are not learnt");
    // It comes to rest in the first column; then, before the next pair appears, the window moves on to 2 2 / 4 5.
    Reading rest = window(empty, {3, 1}, {2, 2});
    rest.side[1].point[0][0] = rest.side[1].point[0][1] = 1, rest.side[1].point[0][2] = rest.side[1].point[0][3] = 5;
    for (int f = 0; f < 30; ++f) t.step(rest, at++);
    // (no pair seen with it: taken as moved on once it has stood windowMove readings)
    for (int f = 0; f < t.windowMove + 1; ++f) t.step(window(rest, {2, 2}, {4, 5}), at++);
    check(t.side[1].pairs == 1 && is(t, 3, {4, 5}), "the pair the window shows as it moves on before a pair appears is not learnt");
    // Garbage falls (pieces above the field), under a light it comes to rest, and the next pair (3 1) is first seen
    // after the light a cell and a half below where pairs appear, both pieces showing.
    Reading falling = window(rest, {2, 2}, {4, 5});
    for (int x = 1; x < W; ++x) falling.side[1].point[x][12] = falling.side[1].point[x][13] = GARBAGE;
    for (int f = 0; f < 3; ++f) t.step(falling, at++);
    Reading landed = window(rest, {2, 2}, {4, 5});
    for (int x = 1; x < W; ++x) landed.side[1].point[x][0] = landed.side[1].point[x][1] = GARBAGE;
    Reading lit = landed;
    lit.side[1].unsure = 4;
    for (int f = 0; f < 6; ++f) t.step(lit, at++);
    Reading seen = landed;
    seen.side[1].point[SPAWN_X][19] = seen.side[1].point[SPAWN_X][20] = 3; // (the axis, its child above it)
    seen.side[1].point[SPAWN_X][21] = seen.side[1].point[SPAWN_X][22] = 1;
    for (int f = 0; f < 4; ++f) t.step(seen, at++);
    check(t.side[1].pairs == 2 && t.side[1].inHand && t.side[1].late, "a pair first seen after a light below where pairs appear, both pieces showing, is not seen");
    check(t.doubts == 0, "the pairs learnt did not fit (" + std::to_string(t.doubts) + " readings)");
    // That pair comes to rest on the garbage; the next one (2 2) appears where pairs appear, a piece still read above
    // the field in the reading before: it is seen in its second reading there, as the pair that came in the first.
    Reading rested = landed;
    rested.side[1].point[SPAWN_X][2] = rested.side[1].point[SPAWN_X][3] = 3, rested.side[1].point[SPAWN_X][4] = rested.side[1].point[SPAWN_X][5] = 1;
    for (int f = 0; f < 10; ++f) t.step(rested, at++);
    // (the window moves on to 4 5 / 1 1 before it appears, as it does before every pair)
    rested = window(rested, {4, 5}, {1, 1});
    for (int f = 0; f < 3; ++f) t.step(rested, at++);
    Reading leftover = rested;
    leftover.side[1].point[4][14] = leftover.side[1].point[4][15] = GARBAGE; // (a piece above the field)
    t.step(leftover, at++);
    Reading next = rested;
    next.side[1].point[SPAWN_X][23] = 2; // (the axis half a cell up where pairs appear, its child above the screen)
    const int64_t came = at;
    t.step(next, at++);
    t.step(next, at++);
    check(t.side[1].pairs == 3 && t.side[1].inHand && t.side[1].spawnedAt == came, "a pair where pairs appear, a piece above the field in the reading before, is not seen in its second reading (" +
                                                                                      std::to_string(t.side[1].pairs) + " pairs, in hand " + std::to_string(t.side[1].inHand) + ", seen " +
                                                                                      std::to_string(t.side[1].spawnedAt - came) + " frames after it came)");
    std::cout << "a pair first seen after a light, both pieces showing, is the pair that came; the pair the window shows as it moves on is learnt\n";
}

// A pair seen late, the window moved on since the pair before it appeared and standing: the window shows the two pairs
// after it then. Waited for (windowWait), the window moved on again for the next pair, not seen yet, and the pairs it
// showed were learnt a place before their own (on the real game 1P's pair seen late lying, the next put soon after it).
static void testLateWindowNotWaited() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {1, 5}, side.next[1] = {3, 1};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [](Reading r, Pair next, Pair after) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
        return r;
    };
    const auto is = [](const Tracker& t, int i, Pair p) { return t.knows(1, i) && t.pairOf(1, i).axis == p.axis && t.pairOf(1, i).child == p.child; };
    int64_t at = 40000;
    Tracker t;
    for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
    Reading first = window(empty, {3, 1}, {2, 2});
    first.side[1].point[SPAWN_X][23] = 1;
    for (int f = 0; f < 4; ++f) t.step(first, at++);
    Reading rest = window(empty, {3, 1}, {2, 2});
    rest.side[1].point[0][0] = rest.side[1].point[0][1] = 1, rest.side[1].point[0][2] = rest.side[1].point[0][3] = 5;
    for (int f = 0; f < 30; ++f) t.step(rest, at++);
    // (the window moves on as the next pair (3 1) comes; a light; the pair is first seen after it, a cell and a half down)
    Reading landed = window(rest, {2, 2}, {4, 5});
    for (int f = 0; f < 5; ++f) t.step(landed, at++);
    Reading lit = landed;
    lit.side[1].unsure = 4;
    for (int f = 0; f < 9; ++f) t.step(lit, at++);
    Reading seen = landed;
    seen.side[1].point[SPAWN_X][19] = seen.side[1].point[SPAWN_X][20] = 3;
    seen.side[1].point[SPAWN_X][21] = seen.side[1].point[SPAWN_X][22] = 1;
    for (int f = 0; f < 4; ++f) t.step(seen, at++);
    check(t.side[1].pairs == 2 && t.side[1].late, "the pair seen late is not seen");
    // (it is put; the window moves on as the next pair (2 2) comes, which is not seen for a while)
    Reading rested = landed;
    rested.side[1].point[SPAWN_X][0] = rested.side[1].point[SPAWN_X][1] = 3, rested.side[1].point[SPAWN_X][2] = rested.side[1].point[SPAWN_X][3] = 1;
    for (int f = 0; f < 10; ++f) t.step(rested, at++);
    rested = window(rested, {4, 5}, {1, 1});
    for (int f = 0; f < 40; ++f) t.step(rested, at++);
    check(is(t, 2, {2, 2}) && is(t, 3, {4, 5}) && t.relearnt[1] == 0,
          "the window moved on again was learnt for the pair seen late: " + std::to_string(int(t.pairOf(1, 2).axis)) + std::to_string(int(t.pairOf(1, 2).child)));
    std::cout << "a pair seen late takes the window that moved on before it was seen\n";
}

// A pair of 2P is never left alone. (1) A pair put out of sight - both pieces in the 13th and 14th rows - changes nothing
// the screen shows, and the next pair, of the same colour below, appears where it appeared: once the window has moved
// on after the pair in hand appeared, that pair is put (on the real game, its thirteenth record, fifth round, the next
// pair was taken for it, still where pairs appear, and fell with nothing played). (2) A pair where pairs appear, after
// the window moved on, of other colours than those learnt (a window read wrong): seen there in two readings in a row
// over pieces standing still, it is the pair that came, of the colours read.
static void testPairsNeverLeft() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 4}, side.next[1] = {5, 3};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    // (the fifth column twelve high)
    for (int k = 0; k < 24; ++k) empty.side[1].point[4][k] = k / 2 % 2 ? 1 : 2;
    // (once the round has begun, 1P's window not read: 2P's alone shows the pairs, and may be read wrong)
    const auto window = [](Reading r, Pair next, Pair after) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
        r.side[0].nextRead[0] = r.side[0].nextRead[1] = false;
        return r;
    };
    int64_t at = 50000;
    Tracker t;
    for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
    // The first pair (5 4) appears, its child above the screen; the window moves on to 5 3 / 2 2.
    Reading first = window(empty, {5, 3}, {2, 2});
    first.side[1].point[SPAWN_X][23] = 5;
    for (int f = 0; f < 4; ++f) t.step(first, at++);
    check(t.side[1].pairs == 1 && t.side[1].inHand, "the first pair is not seen");
    // It goes up the fifth column, out of sight (the screen shows no change), and is put there.
    Reading gone = window(empty, {5, 3}, {2, 2});
    for (int f = 0; f < 40; ++f) t.step(gone, at++);
    // The window moves on to 2 2 / 4 1, and the next pair (5 3) appears where pairs appear, its child above the screen.
    for (int f = 0; f < 6; ++f) t.step(window(empty, {2, 2}, {4, 1}), at++);
    Reading second = window(empty, {2, 2}, {4, 1});
    second.side[1].point[SPAWN_X][23] = 5;
    for (int f = 0; f < 3; ++f) t.step(second, at++);
    check(t.side[1].pairs == 2 && t.side[1].inHand, "a pair after one put out of sight, where pairs appear as that one did, is not seen");
    // It comes to rest in the first column. The window moves on to 4 1 / 3 3 and the next pair appears: 2 2 for the
    // window read before, but of another axis on the screen (3). Taken as the pair that came either way: with the
    // colours learnt for sure from the window standing (on the real game a red mark drawn above the third column was
    // read as the axis of a pair the window had shown for 21 readings), with those seen when the pair was learnt as the
    // window may have been moving (as if it had been read wrong).
    for (const bool sure : {true, false}) {
        Tracker k = t;
        Reading rest = window(empty, {2, 2}, {4, 1});
        rest.side[1].point[0][0] = rest.side[1].point[0][1] = 5, rest.side[1].point[0][2] = rest.side[1].point[0][3] = 3;
        for (int f = 0; f < 30; ++f) k.step(rest, at + f);
        if (!sure) k.knownOf[1][2] = 2;
        for (int f = 0; f < 6; ++f) k.step(window(rest, {4, 1}, {3, 3}), at + 30 + f);
        Reading other = window(rest, {4, 1}, {3, 3});
        other.side[1].point[SPAWN_X][23] = 3;
        for (int f = 0; f < 3; ++f) k.step(other, at + 36 + f);
        const Pair c = k.side[1].colors;
        check(k.side[1].pairs == 3 && k.side[1].inHand && c.axis == (sure ? 2 : 3),
              std::string("a pair of other colours than learnt, where pairs appear after the window moved on, is not taken as it should be (learnt ") +
                  (sure ? "for sure" : "as the window may have been moving") + "; " + std::to_string(k.side[1].pairs) + " pairs, axis " + std::to_string(int(c.axis)) + ")");
        if (sure) check(k.knows(1, 2) && k.pairOf(1, 2).axis == 2 && k.pairOf(1, 2).child == 2, "a pair learnt for sure from the window standing is learnt again from one picture of it");
    }
    at += 40;
    // (3) As (1), the window not read (a light over it): the pair in hand, not seen in many clear readings in a row over
    // the field it appeared over with nothing above it, has been put out of sight. (In a record of the real game a pair
    // of 1P put so was let go only by a picture read with a piece missing, and the next one seen.)
    {
        Reading unread = empty;
        for (SideRead& side : unread.side) side.nextRead[0] = side.nextRead[1] = false;
        Tracker u;
        for (int f = 0; f < u.roundGap + 5; ++f) u.step(empty, at++);
        Reading coming = unread;
        coming.side[1].point[SPAWN_X][23] = 5;
        for (int f = 0; f < 4; ++f) u.step(coming, at++);
        check(u.side[1].pairs == 1 && u.side[1].inHand, "the first pair is not seen with the window not read");
        for (int f = 0; f < 40; ++f) u.step(unread, at++);
        for (int f = 0; f < 3; ++f) u.step(coming, at++);
        check(u.side[1].pairs == 2 && u.side[1].inHand, "a pair after one put out of sight, the window not read, is not seen (" + std::to_string(u.side[1].pairs) + " pairs)");
    }
    std::cout << "a pair of 2P is never left alone: after one put out of sight (the window read or not), and of other colours than learnt\n";
}

// The real game shows twelve rows; a piece rests in the 13th too (the AI builds into it). A pair put there, one piece
// in the 12th row of one column and the other in the 13th of a column twelve high, is found (the screen does not tell
// it from the pair standing on the second column, its child in the 13th row there), and a piece in the 13th row stays
// in the field followed and in what the AI is shown, as the next pair appears. The driver takes the 13th and 14th rows
// of a column from its engine, which put the pair, where the twelve rows the screen shows are the engine's.
static void testRow13Kept() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 5}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [](Reading r, Pair next, Pair after) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
        return r;
    };
    Follower f;
    int64_t at = 50000;
    for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
    // 2P's field: the first column twelve high, the second eleven (two colours in turn: nothing clears).
    Reading tall = empty;
    for (int y = 0; y < 12; ++y) tall.side[1].point[0][2 * y] = tall.side[1].point[0][2 * y + 1] = Cell(1 + y % 2);
    for (int y = 0; y < 11; ++y) tall.side[1].point[1][2 * y] = tall.side[1].point[1][2 * y + 1] = Cell(3 + y % 2);
    for (int k = 0; k < 5; ++k) f.step(tall, at++);
    // The first pair (5 5) appears, and comes to rest lying across the first two columns: one piece in the 12th row of
    // the second column, the other in the 13th of the first, which the screen does not show.
    Reading first = window(tall, {1, 2}, {3, 3});
    first.side[1].point[SPAWN_X][23] = 5;
    for (int k = 0; k < 3; ++k) f.step(first, at++);
    check(f.tracker.side[1].pairs == 1, "the first pair is not seen");
    Reading landed = window(tall, {1, 2}, {3, 3});
    landed.side[1].point[1][22] = landed.side[1].point[1][23] = 5;
    // A layout showing a quarter-cell above row 12 directly identifies which
    // column took the hidden child. On the twelve-row layout below it is ambiguous.
    {
        Follower partial = f;
        int64_t frame = at;
        Reading top = landed;
        top.side[1].point[0][24] = 5;
        top.side[1].point[1][24] = EMPTY;
        for (int k = 0; k < 6; ++k) partial.step(top, frame++);
        Reading spawn = window(top, {3, 3}, {4, 4});
        spawn.side[1].point[SPAWN_X][23] = 1;
        partial.step(spawn, frame);
        const auto& field = partial.model[1].core.field;
        check(partial.model[1].followed == 0 && field.f.get(0, 12) == 5 && field.f.get(1, 12) == EMPTY,
              "the partly visible thirteenth row puts the child in the wrong column");
    }
    // The window did not show the child. Its colour is visible only on row 13.
    // A valid placement hint fixes position; an incompatible hint must allow another position.
    for (const int hint : {-1, placementId({1, LEFT}), placementId({4, UP})}) {
        Follower partial = f;
        partial.tracker.side[1].colors.child = EMPTY;
        if (hint >= 0) partial.tell(1, 0, placement(hint));
        Reading top = landed;
        top.side[1].point[0][24] = 3;
        top.side[1].point[1][24] = EMPTY;
        int64_t frame = at;
        for (int k = 0; k < 6; ++k) partial.step(top, frame++);
        Reading spawn = window(top, {3, 3}, {4, 4});
        spawn.side[1].point[SPAWN_X][23] = 1;
        partial.step(spawn, frame);
        const auto& field = partial.model[1].core.field;
        check(partial.model[1].followed == 0 && field.f.get(0, 12) == 3 && field.f.get(1, 12) == EMPTY,
              "unknown child colour from the thirteenth row lost with hint " + std::to_string(hint));
    }
    {
        Follower split = f;
        split.tracker.side[1].colors.child = EMPTY;
        split.tell(1, 0, {1, LEFT});
        Reading part = window(tall, {1, 2}, {3, 3});
        part.side[1].point[0][24] = 3; // child visible before the axis reaches column two
        int64_t frame = at;
        for (int k = 0; k < 4; ++k) split.step(part, frame++);
        const auto& model = split.model[1];
        check(model.lying && placementId(model.at) == placementId({1, LEFT}) && model.colors.child == 3,
              "a partly landed hinted pair lost the child's visible colour");
    }
    for (int k = 0; k < 6; ++k) f.step(landed, at++);
    // The next pair (1 2) appears.
    Reading next = window(landed, {3, 3}, {4, 4});
    next.side[1].point[SPAWN_X][23] = 1;
    f.step(next, at++);
    check(f.tracker.spawned[1] && f.tracker.side[1].pairs == 2, "the second pair is not seen");
    check(f.model[1].followed == 0, "a pair put with a piece in the 13th row is not found where it was put");
    const auto row13 = [](const GameField& g) {
        int n = 0;
        for (int x = 0; x < W; ++x) n += g.f.get(x, 12) == 5;
        return n;
    };
    check(row13(f.model[1].core.field) == 1, "the piece in the 13th row is not in the field followed");
    ai::Observation o;
    check(f.observe(1, f.rules, o) && row13(o.self().field) == 1, "the piece in the 13th row is not in what the AI is shown");
    // The engine put the pair lying, its child in the 13th row of the first column; its row 14 holds a piece the screen
    // knows nothing of. The fourth column the engine has otherwise than the screen: there it is the field followed.
    GameField engine = f.model[1].core.field;
    for (int x = 0; x < W; ++x) engine.f.set(x, 12, EMPTY);
    engine.f.set(0, 12, 5), engine.row14[0] = 3;
    GameField followed = f.model[1].core.field;
    followed.f.set(3, 0, 4);
    engine.f.set(3, 0, 2), engine.f.set(3, 1, 2);
    const GameField taken = Driver::hiddenFromEngine(followed, engine);
    check(taken.f.get(0, 12) == 5 && taken.f.get(1, 12) == EMPTY && taken.row14[0] == 3, "the driver does not take the 13th and 14th rows from its engine");
    check(taken.f.get(3, 0) == 4 && taken.f.get(3, 1) == EMPTY, "the driver takes a column from its engine that the screen shows otherwise");
    std::cout << "a pair put with a piece in the 13th row, which the screen does not show, is found and the piece kept\n";
}

// Two placements that leave the twelve rows alike: a pair seen lying across the second and third columns, the first
// column twelve high and the second eleven, turned down there in the frame after - its axis kicked up into the 13th row
// of the second column, its child on the stack -, shows its child in the 12th row of the second column, as the pair
// lying across the first two columns does with its child split down there. That one it reaches from where it was seen
// last only by a turn, a turn back and a move: not in the one frame before the piece showed at rest (in a round drawn, the
// twelve rows alone shown: found lying across the first two columns, put standing on the second; that scene, laid out).
static void testRow13ReachedFromLastSeen() {
    Layout l = sampleLayout();
    for (SideLayout& side : l.side) side.shownRows = 12;
    const Scene scene{{"400243", "320434", "320342", "310322", "220131", "124434", "133322", "121232", "244244", "112343", "431113", "224422"},
                      {{{2, 4}, {BTN_CW, 0, BTN_CW | BTN_DOWN}, {1, DOWN}}},
                      {{2, 2}, {1, 1}}};
    // (the pieces drawn moving over the field as the pair locks can hide its piece in a few pictures: judged where it is
    //  read at rest within two frames of the last picture of the pair, fewer than the three presses to the other placement)
    const int put = placementId(scene.moves[0].at);
    int soon = 0;
    for (uint64_t stream = 1; stream <= 40; ++stream) {
        Follower follow;
        int found = -1;
        int64_t frames = -1; // from the last picture of the pair to the first of its piece at rest
        playScene(l, scene, stream, follow, [&](const Round&, int64_t) {
            const SideModel& m = follow.model[0];
            if (m.followed == 0) found = placementId(m.placed);
            else if (follow.tracker.side[0].pairs == 1 && m.restPair == 1) frames = m.restAt - follow.tracker.side[0].lastSeenAt;
        });
        if (frames < 1 || frames > 2) continue;
        ++soon;
        check(found == put, "a pair turned down onto a column eleven high, its axis into the 13th row, is found at placement " + std::to_string(found) + ", not " + std::to_string(put) +
                                " (noise " + std::to_string(stream) + ")");
    }
    check(soon >= 10, "the piece of the pair turned down is read at rest within two frames only " + std::to_string(soon) + " times of 40");
    // (... and with the pair that lies drawn still, as the real game shows it: it reads as a pair with its axis above the
    //  screen then, which either placement would show)
    for (uint64_t stream = 1; stream <= 10; ++stream) {
        Follower follow;
        int found = -1;
        playScene(l, scene, stream, follow, [&](const Round&, int64_t) {
            if (follow.model[0].followed == 0) found = placementId(follow.model[0].placed);
        }, true);
        check(found == put, "a pair turned down onto a column eleven high, its axis into the 13th row, drawn still where it lies, is found at placement " + std::to_string(found) + ", not " + std::to_string(put));
    }
    std::cout << "of two placements that leave the twelve rows alike, not the one the pair seen last could not reach is found (" << soon << " times)\n";
}

// The placements Follower::presses counts as reached in so many frames of presses are those the game's controller (stepPair) reaches
// with every button in as many, all that takes time between two presses taken away: the fall, the frames of a move, the wait
// after a quick turn. Pairs in the rows 11 to 13 over fields nearly as high, pieces in the 14th row over columns of any height:
// such a piece is a wall for the child of a pair in the 13th row.
using Presses = std::array<int, PLACEMENTS>;
Presses pressesOf(const PairControl&, const GameField&, const Timing&, bool);
// (a private function of the class, named in an explicit instantiation)
template <auto Function> struct PressesOf {
    friend Presses pressesOf(const PairControl& from, const GameField& g, const Timing& t, bool together) { return Function(from, g, t, together); }
};
template struct PressesOf<&Follower::presses>;
static Presses pressesPlayed(const PairControl& from, const GameField& g, Timing t, bool together) {
    constexpr int MOST = 4; // (Follower::PRESSES_MOST)
    t.quickTurnGain = t.liftGain = t.quickFall = 0;
    Presses out;
    out.fill(-1);
    const detail::Cells cells(g);
    std::vector<PairControl> now{from}, next;
    std::set<std::tuple<int, int, int, bool, bool>> seen;
    for (int n = 0; n <= MOST; ++n, now.swap(next)) {
        next.clear();
        for (const PairControl& p : now) {
            if (int& at = out[size_t(placementId(p.placement()))]; at < 0) at = n;
            for (const int side : {0, int(BTN_LEFT), int(BTN_RIGHT)})
                for (const int turn : {0, int(BTN_CW), int(BTN_CCW)}) {
                    if (!(side | turn) || (!together && side && turn)) continue;
                    PairControl q = p;
                    const ControlEvents e = stepPair(q, cells, uint8_t(side | turn), t, 0);
                    q.held = 0, q.repeat = 0, q.moveWait = 0, q.quickLock = 0, q.gain = 0;
                    if (!together && e.moved) q.quickWindow = 0; // (one press a frame: a move between the two of a quick turn has it begin anew)
                    if (seen.emplace(q.x, q.y, q.dir, q.upper, q.quickWindow > 0).second) next.push_back(q);
                }
        }
    }
    return out;
}
static void testPressesAsTheGame() {
    const auto text = [](const PairControl& p, const GameField& g) {
        int h[W];
        g.heights(h);
        std::string s = " (columns";
        for (int x = 0; x < W; ++x) s += " " + std::to_string(h[x]) + (g.row14[size_t(x)] ? "+" : "");
        return s + ", the pair in column " + std::to_string(p.x) + ", row " + std::to_string(p.y) + ", turned " + std::to_string(p.dir) + (p.upper ? ", upper half)" : ")");
    };
    const auto fieldOf = [](const int (&h)[W], unsigned row14) {
        GameField g;
        for (int x = 0; x < W; ++x) {
            for (int y = 0; y < h[x]; ++y) g.f.set(x, y, GARBAGE);
            if (row14 >> x & 1) g.row14[size_t(x)] = GARBAGE;
        }
        return g;
    };
    // The child right of the axis, a piece in the 14th row over it: turned to stand, the pair does not move right in that frame. It lies
    // one column on, the child left of the axis, after a second turn.
    const Timing rules[] = {realGameTiming(), recordedRules(Timing{})};
    for (const Timing& t : rules) {
        const GameField g = fieldOf({11, 10, 11, 10, 11, 11}, 0b110100);
        PairControl p = spawnPair(t);
        p.x = 3, p.y = 12, p.dir = RIGHT, p.upper = false, p.gain = 0;
        const int n = pressesOf(p, g, t, true)[size_t(placementId({4, LEFT}))];
        check(n == 2, "a pair turned and moved into a piece of the 14th row is counted " + std::to_string(n) + " frames of presses away, not 2" + text(p, g));
    }
    Rng rng(20270102, 15);
    int pairs = 0, stopped = 0;
    while (pairs < 20000) {
        const Timing& t = rules[pairs & 1];
        int h[W];
        for (int& c : h) c = 9 + int(rng.below(4));
        const unsigned row14 = unsigned(rng.below(64));
        const GameField g = fieldOf(h, row14), open = fieldOf(h, 0);
        PairControl p = spawnPair(t);
        p.x = int8_t(rng.below(W)), p.y = int8_t(10 + rng.below(3)), p.dir = uint8_t(rng.below(4)), p.upper = rng.below(2), p.gain = 0;
        const detail::Cells cells(g);
        if (!cells.free(p.x, p.y) || !cells.free(p.childX(), p.childY())) continue;
        ++pairs;
        for (const bool together : {false, true}) {
            const Presses counted = pressesOf(p, g, t, together), played = pressesPlayed(p, g, t, together);
            for (int id = 0; id < PLACEMENTS; ++id)
                check(counted[size_t(id)] == played[size_t(id)],
                      "placement " + std::to_string(id) + " is counted " + std::to_string(counted[size_t(id)]) + " frames of presses away, the game's controller reaches it in " +
                          std::to_string(played[size_t(id)]) + (together ? ", a move and a turn in one frame" : ", one press a frame") + text(p, g));
            stopped += counted != pressesOf(p, open, t, together);
        }
    }
    check(stopped > 5000, "the pieces of the 14th row stop too few of the pairs drawn: " + std::to_string(stopped));
    std::cout << "frames of presses to each placement: those of the game's controller for " << pairs << " pairs (" << stopped << " of the " << 2 * pairs << " counts are others without the pieces of the 14th row)\n";
}

// Garbage that falls on a column twelve high goes into its 13th row, which the screen does not show (on rounds drawn as
// the real game, a pair begun over such a column was planned as if the 13th row were empty and locked two columns
// short). Fields with columns twelve high and garbage let fall as the game lets it (dropGarbage): the 13th rows
// Follower::withGarbage tells for certain are those of the game, and its guesses are counted.
static void testGarbageIntoRow13() {
    Rng rng(20261022, 3);
    const Rules rules;
    const int most = rules.maxGarbagePerDrop / W;
    long told = 0, guessed = 0, guessedRight = 0, filled = 0;
    for (int i = 0; i < 20000; ++i) {
        GameField before;
        for (int x = 0; x < W; ++x) addGarbage(before, x, rng.below(3) ? 12 - int(rng.below(3)) : int(rng.below(12)));
        GameField after = before;
        Incoming in{0, 1 + int(rng.below(30))};
        Rng fall(uint64_t(i), 5);
        int placed[W];
        dropGarbage(after, in, rules, fall, placed);
        const GameField read = Follower::shown(after);
        if (!(read.f.count() > Follower::shown(before).f.count()) || !Follower::fits(read, Follower::shown(before))) continue;
        uint8_t unsure = 0;
        const GameField g = Follower::withGarbage(read, before, most, unsure);
        for (int x = 0; x < W; ++x) {
            if (!(Follower::twelveHigh(read) >> x & 1) || before.f.get(x, 12) != EMPTY) continue;
            const bool game = after.f.get(x, 12) != EMPTY, made = g.f.get(x, 12) != EMPTY;
            filled += game;
            if (unsure >> x & 1) {
                ++guessed, guessedRight += game == made;
                continue;
            }
            ++told;
            check(game == made, "garbage in the 13th row told for certain otherwise than it fell (field " + std::to_string(i) + ", column " + std::to_string(x + 1) + ")");
        }
    }
    check(told > 0 && guessed > 0 && guessedRight * 100 >= guessed * 79, "garbage into the 13th row: " + std::to_string(guessedRight) + " of " + std::to_string(guessed) + " guesses right");
    std::cout << "garbage into the 13th row of a column twelve high (" << filled << " of " << told + guessed << " columns): " << told << " told for certain, "
              << guessedRight << " of " << guessed << " guesses right\n";
}

// A pair lying with both pieces shown, then one picture of it with a piece missing (a piece that moves drawn over it,
// as in a lock or the first picture of a chain), where a placement with the other piece in the 13th row of a column
// twelve high fits too: the pair is still where it lay, and nothing is put in the 13th row. The same picture read in
// readings in a row is the pair as the screen shows it, its other piece in the 13th row.
static void testLyingPieceHidden() {
    for (const int partials : {1, 3}) {
        Reading empty;
        for (SideRead& side : empty.side) {
            for (auto& column : side.point)
                for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
            side.next[0] = {5, 5}, side.next[1] = {1, 2};
            side.nextRead[0] = side.nextRead[1] = true;
        }
        const auto window = [](Reading r, Pair next, Pair after) {
            for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
            return r;
        };
        Follower f;
        int64_t at = 50000;
        for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
        // 2P's field: the second column twelve high, the third two high, the fourth eleven (a pair lifted on it reaches
        // the 13th row of the second; colours in turn: nothing clears).
        Reading base = empty;
        for (int y = 0; y < 12; ++y) base.side[1].point[1][2 * y] = base.side[1].point[1][2 * y + 1] = Cell(1 + y % 2);
        for (int y = 0; y < 11; ++y) base.side[1].point[3][2 * y] = base.side[1].point[3][2 * y + 1] = Cell(1 + y % 2);
        for (int y = 0; y < 2; ++y) base.side[1].point[2][2 * y] = base.side[1].point[2][2 * y + 1] = Cell(3 + y % 2);
        for (int k = 0; k < 5; ++k) f.step(base, at++);
        // The first pair (5 5) appears and comes to rest upright on the third column, in its third and fourth rows.
        Reading first = window(base, {1, 2}, {3, 3});
        first.side[1].point[SPAWN_X][23] = 5;
        for (int k = 0; k < 3; ++k) f.step(first, at++);
        check(f.tracker.side[1].pairs == 1, "the first pair is not seen");
        Reading landed = window(base, {1, 2}, {3, 3});
        for (int k = 4; k < 8; ++k) landed.side[1].point[2][k] = 5;
        for (int k = 0; k < 4; ++k) f.step(landed, at++);
        check(f.model[1].lying && f.model[1].at.x == 2 && f.model[1].at.dir == UP, "the pair lying upright on the third column is not found");
        // Its upper piece not shown: as the pair lying across the second and third columns, one piece in the 13th row of
        // the second.
        Reading partial = landed;
        partial.side[1].point[2][6] = partial.side[1].point[2][7] = EMPTY;
        for (int k = 0; k < partials; ++k) f.step(partial, at++);
        // A piece at rest under it not shown (a piece that moves): the pair is locked where it lay.
        Reading locked = partials == 1 ? landed : partial;
        locked.side[1].point[1][22] = locked.side[1].point[1][23] = EMPTY;
        f.step(locked, at++);
        check(f.model[1].followed == 0, "the pair is not locked where it lay");
        for (int k = 0; k < 6; ++k) f.step(partials == 1 ? landed : partial, at++);
        Reading next = window(partials == 1 ? landed : partial, {3, 3}, {4, 4});
        next.side[1].point[SPAWN_X][23] = 1;
        f.step(next, at++);
        check(f.tracker.spawned[1] && f.tracker.side[1].pairs == 2, "the second pair is not seen");
        int row13 = 0;
        for (int x = 0; x < W; ++x) row13 += f.model[1].core.field.f.get(x, 12) != EMPTY;
        ai::Observation o;
        check(f.observe(1, f.rules, o), "nothing is observed as the second pair appears");
        if (partials == 1) {
            check(row13 == 0 && f.misses == 0, "one picture of the pair lying with a piece missing puts a piece in the 13th row");
            check(o.self().field.f == f.model[1].core.field.f && o.self().field.f.get(2, 3) == 5 && o.self().field.f.get(1, 12) == EMPTY,
                  "the AI is shown a piece in the 13th row that the pair lying did not put there");
        } else {
            check(row13 == 1 && f.model[1].core.field.f.get(1, 12) == 5 && f.misses == 0,
                  "the pair shown with a piece missing in readings in a row is not taken with its other piece in the 13th row");
        }
    }
    std::cout << "one picture of a pair lying with a piece missing does not move it into the 13th row; readings in a row do\n";
}

// The AI that plays 2P of the real game learns its third pair only as the pair appears (the window moves until then),
// so its second choice comes after the pair has set out: while it is on its way the pair goes straight down where that
// loses nothing (PlacementAgent::holdSecond) - for the AI the driver is given and the one that takes over from it.
static void testSecondChoiceHeld() {
    const std::unique_ptr<ai::Agent> given = ai::makeAgent("x3");
    Driver::prepare(given.get());
    const auto* placing = dynamic_cast<const ai::PlacementAgent*>(given.get());
    check(placing && placing->holdSecond, "the AI given to the driver does not go straight down while its second choice is on its way");
    Driver d;
    d.replaceAgent(ai::makeAgent("lv5"));
    Follower f;
    d.tick(f, 100);
    const auto* taken = dynamic_cast<const ai::PlacementAgent*>(d.agent.get());
    check(taken && taken->holdSecond, "the AI that takes over does not go straight down while its second choice is on its way");
    std::cout << "the AI playing 2P goes straight down while its second choice is on its way\n";
}

// The AI of the mode with the ways over soonest (Ex: tapHold 2, spareFrame, fastestWays): from its second pair on, the
// frame in which a pair appears makes no search for a shorter way (InputPlanner::shortenPictureWay) - such a search took
// longer than the frame, and the first button of the pair was late.
// With the ways made ahead (InputPlanner::pictureAhead) and a clock that waits for them (fastestWaits), every button
// is the one without them.
struct PictureAheadRun {
    int appeared = 0, searchedThen = 0;
    int64_t ready = 0, missed = 0;
    std::vector<uint8_t> buttons;
};
static PictureAheadRun pictureAheadRun(bool ahead) {
    const bool was = ai::InputPlanner::pictureAhead;
    ai::InputPlanner::pictureAhead = ahead;
    PictureAheadRun run;
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    Rules rules = realGameRules();
    rules.cancel = true;
    int& appeared = run.appeared;
    int& searchedThen = run.searchedThen;
    for (const uint64_t seed : {141, 142}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        auto* placing = dynamic_cast<ai::PlacementAgent*>(a.get());
        check(placing != nullptr, "the AI of the mode places pairs");
        placing->fastestWays = true, placing->exFlip = true, placing->ahead = 12, placing->fastestWaits = true;
        Round r;
        r.start(rules, seed, 1, DRAWN);
        a->startRound(0, seed + 1);
        ai::Observation o;
        PlayerEvents e[2];
        for (int f = 0; f < 20000 && r.state == RoundState::Playing && r.player[0].moves < 30; ++f) {
            ai::observe(r, 0, o);
            const bool appears = o.self().phase == Phase::Next && o.self().wait == 1 && o.self().nextPair > 0;
            const int64_t before = placing->ways().pictureSearches;
            const uint8_t now[2] = {a->frame(o), 0};
            if (appears) ++appeared, searchedThen += placing->ways().pictureSearches > before;
            run.buttons.push_back(now[0]);
            r.step(now, e);
        }
        run.ready += placing->ways().pictureReady, run.missed += placing->ways().pictureMissed;
    }
    ai::InputPlanner::pictureAhead = was;
    return run;
}

static void testPictureWayAhead() {
    const PictureAheadRun on = pictureAheadRun(true), off = pictureAheadRun(false);
    check(on.appeared >= 50, "the test of the ways made ahead is not exercised: " + std::to_string(on.appeared) + " pairs");
    check(off.searchedThen > 0, "without the ways made ahead no pair searched as it appeared (the test shows nothing)");
    check(on.searchedThen == 0, "a search for a shorter way in the frame a pair appears: " + std::to_string(on.searchedThen) + " of " +
                                    std::to_string(on.appeared) + " pairs");
    check(on.ready >= on.appeared && on.missed == 0, "ways made ahead taken " + std::to_string(on.ready) + ", not " + std::to_string(on.missed));
    check(on.buttons == off.buttons, "the ways made ahead press other buttons than the search as the pair appears");
    std::cout << "the AI of the mode: no search for a shorter way as a pair appears (" << on.appeared << " pairs, " << off.searchedThen
              << " searched so without the ways made ahead), the same buttons\n";
}

// A corrected field or known pair invalidates a choice, including a choice still running on another thread.
static void testChoiceAfterCorrection() {
    struct Choosing : ai::PlacementAgent {
        std::atomic<int> choices{0};
        std::atomic<bool> blocked{false}, entered{false};
        int choose(const ai::Observation& o, Pair pair, unsigned) override {
            ++choices;
            entered = true;
            while (blocked) std::this_thread::yield();
            return o.self().field.f.empty() && pair.axis == 1 ? 0 : 1;
        }
        ~Choosing() override { blocked = false; finish(); }
    };
    ai::Observation o;
    o.me = 1;
    o.tsumo.pairs = {{1, 2}, {3, 4}, {2, 1}};
    Player& p = o.player[1];
    p.phase = Phase::Next, p.wait = 8;
    Choosing a;
    a.ahead = 10;
    a.startRound(1, 1);
    a.frame(o);
    check(a.choices == 1, "the first choice was not made");
    p.field.f.set(5, 0, GARBAGE);
    p.wait = 1;
    a.frame(o);
    check(a.choices == 2 && a.targetPlacement() == 1, "a choice of the field before garbage fell is used on the corrected field");
    a.startRound(1, 2);
    p.field = {}, p.wait = 8;
    a.frame(o);
    o.tsumo.pairs[0] = {3, 2};
    p.wait = 1;
    a.frame(o);
    check(a.choices == 4 && a.targetPlacement() == 1, "a choice of other pair colours is used after the colours are corrected");
    // An unfinished choice of the old field cannot block the pad or be used when it returns.
    Choosing slow;
    slow.ahead = 10, slow.thinking = ai::Thinking::Free, slow.holdSecond = true;
    slow.startRound(1, 3);
    slow.blocked = true;
    o.tsumo.pairs[0] = {1, 2};
    p.field = {}, p.wait = 8;
    slow.frame(o);
    while (!slow.entered) std::this_thread::yield();
    p.field.f.set(5, 0, GARBAGE), p.wait = 1;
    const uint8_t held = slow.frame(o);
    check(held != 0, "the pair is left alone while a stale asynchronous choice is being replaced");
    p.phase = Phase::Control, p.nextPair = 1, p.colors = {1, 2}, p.pair = spawnPair(o.timing);
    for (int k = 0; k < 20; ++k)
        check(slow.frame(o) != 0, "the pair is left alone during an unfinished stale choice");
    slow.blocked = false;
    for (int k = 0; k < 100000 && slow.targetPlacement() < 0; ++k) {
        slow.frame(o);
        std::this_thread::yield();
    }
    check(slow.choices == 2 && slow.targetPlacement() == 1, "the asynchronous choice of the old field survives its correction");
    std::cout << "choices are renewed after the field or pair colours change, without waiting for an unfinished choice\n";
}

// The frame counts of the own seat with the cancels (the ways over soonest of an Ex level): the rules read off records of
// the real game on the tracker's, in the AI's reading (observeWith) and in the driver's engine (Driver::ownTiming) alike;
// without them the tracker's, and the other seat is followed with the tracker's either way.
static void testOwnTimingWithCancels() {
    Tracker t;
    const Timing picture = realGameTiming(), recorded = recordedRules(picture);
    ai::Observation o;
    Rules cancel;
    cancel.cancel = true;
    observeWith(t, 1, cancel, nullptr, 0, o);
    check(o.timing.landThenLock && o.timing.restBoth && o.timing.firstOwnLanding && o.timing.turnLockFrames == recorded.turnLockFrames &&
              o.timing.quickFall == recorded.quickFall && o.timing.nextShown == recorded.nextShown,
          "with the cancels the AI reads with the rules read off records of the real game");
    observeWith(t, 1, Rules{}, nullptr, 0, o);
    check(!o.timing.landThenLock && !o.timing.restBoth && o.timing.quickTurnLock == picture.quickTurnLock && o.timing.nextShown == picture.nextShown,
          "without the cancels the AI reads with the tracker's frame counts");
    check(!t.timing.landThenLock, "the tracker follows the other seat with its own frame counts");
    // (from pair to pair both have the frames of the game: 28 at the cell pairs appear in, the split's more with a split)
    for (const Timing& counts : {picture, recorded})
        for (int x = 0; x < W; ++x)
            for (int y = 0; y < 12; ++y)
                for (int split = 0; split <= y; ++split)
                    check(counts.straightFrames(x, y, split) == 28 + 2 * std::abs(x - 2) + 2 * (11 - y) + (split ? Timing{}.split[split] : 0),
                          "from pair to pair the frame counts read by are not those of the game");
    for (const char* name : {"lv38ex", "lv39ex", "lv39", "lv30"}) {
        Driver d;
        d.agent = ai::makeAgent(name);
        Driver::prepare(d.agent.get());
        check(d.agent != nullptr, std::string("the level is known: ") + name);
        d.setPictureRules(d.agent.get());
        const bool ex = std::string(name).size() > 4 && std::string(name).substr(4) == "ex";
        const Timing own = d.ownTiming(t);
        check(d.rules.cancel == ex && own.landThenLock == ex && own.restBoth == ex && own.quickTurnLock == picture.quickTurnLock,
              std::string("the driver plays the own seat with the frame counts the AI reads with: ") + name);
    }
    std::cout << "with the cancels the own seat is played and read with the rules read off records of the real game; the other seat followed as before\n";
}

// The pairs of the own seat after the one that appears, as the AI reads them from the pictures' observation (observeWith), put
// the straight way: in the frames a round of the real game has them in, one after the other - with the cancels and without.
static void testOwnPairsBeyond() {
    int pairs = 0, torn = 0;
    for (const bool cancel : {false, true})
        for (uint64_t seed = 1; seed <= 150; ++seed) {
            Rules rules;
            rules.cancel = cancel;
            Round r;
            r.start(rules, seed, 2, realGameTiming());
            Rng rng(seed, 21);
            for (int x = 0; x < W; ++x) addGarbage(r.player[1].field, x, int(rng.below(6)));
            PlayerEvents e[2];
            const uint8_t none[2] = {0, 0};
            while (r.player[1].wait > 1) r.step(none, e);
            Tracker t;
            ai::Observation o;
            observeWith(t, 1, rules, &r.player[1], t.frame, o);
            check(o.timing == r.timing, "the AI reads the pictures by other frame counts than those of the game");
            ai::Duel d(o);
            d.tallPaths = 1;
            const int64_t first = r.frame;
            ai::InputPlanner planner;
            ai::InputPath path;
            for (int k = 0; k < 5; ++k) {
                Player& p = r.player[1];
                while (!(d.run(o.frame + 4000) >> 1 & 1) && d.frame < o.frame + 4000) {} // (the other side's pairs are not put)
                check(d.player[1].spawnFrame - o.frame == r.frame - first,
                      "the pair " + std::to_string(k) + " after the one that appears, " + (cancel ? "with" : "without") + " the cancels, seed " + std::to_string(seed) + ": in the frame " +
                          std::to_string(r.frame - first) + ", read in " + std::to_string(d.player[1].spawnFrame - o.frame));
                ++pairs;
                const unsigned legal = legalPlacements(p.field);
                int id = int(rng.below(PLACEMENTS)), tried = 0;
                while (tried < PLACEMENTS && !((legal >> id & 1) && planner.plan(p.field, spawnPair(r.timing), placement(id), r.timing, rules.speedPercent, path))) id = (id + 1) % PLACEMENTS, ++tried;
                if (tried == PLACEMENTS) break;
                d.placeFast(1, placement(id), r.tsumo.pair(p.nextPair));
                const int moves = p.moves;
                for (int f = 0; f < 4000 && (p.moves == moves || p.phase != Phase::Next || p.wait > 1); ++f) {
                    const uint8_t buttons[2] = {0, f < path.frames() ? path.buttons[size_t(f)] : uint8_t(0)};
                    r.step(buttons, e);
                    torn += e[1].locked && p.placed.split > 0;
                }
                if (p.field.dead() || r.state != RoundState::Playing || r.player[1].incoming.total()) break;
            }
        }
    check(pairs > 1000 && torn > 100, "the own pairs beyond: too few, " + std::to_string(pairs) + " pairs, " + std::to_string(torn) + " torn");
    std::cout << "the own pairs after the one that appears, read from the pictures' observation with the cancels and without: " << pairs << " in the frames of the round (" << torn << " torn before them)\n";
}

static void testViewsOfBothSides() {
    Tracker t;
    t.pairsOf[0] = {{1, 2}, {2, 3}, {3, 4}};
    t.pairsOf[1] = {{3, 4}, {4, 1}, {1, 2}};
    t.knownOf[0] = t.knownOf[1] = {1, 1, 1};
    ai::Observation o;
    for (int me = 0; me < 2; ++me) {
        observeWith(t, me, Rules{}, nullptr, 0, o);
        for (int s = 0; s < 2; ++s)
            for (int k = 0; k < 3; ++k) {
                const Pair got = o.pairsOf(s).pair(k), expected = t.pairOf(s, k);
                check(got.axis == expected.axis && got.child == expected.child, "the AI sees the other side's window through its own pair numbering");
            }
    }
    std::cout << "the AI sees the pairs of both sides as each side's window showed them\n";
}

// A side that counted its pairs wrong learns them at other places than the other side (both draw from one tsumo): the
// other side's window is read where the two windows agree (Tracker::align), and not while they do not.
static void testSidesCountedApart() {
    const Pair a[] = {{1, 2}, {3, 1}, {2, 2}, {4, 3}, {1, 4}, {2, 3}, {3, 3}, {4, 1}, {2, 4}, {1, 1}, {3, 2}, {4, 4}, {1, 3}, {2, 1}};
    const auto is = [](const Tracker& t, int s, int i, Pair p) { return t.knows(s, i) && t.pairOf(s, i).axis == p.axis && t.pairOf(s, i).child == p.child; };
    {
        // (2P counted a pair too many from pair 5 on: what it learnt after that is one place on)
        Tracker t;
        for (int i = 0; i < 12; ++i) t.pairsOf[0].push_back(a[i]), t.knownOf[0].push_back(1);
        for (int i = 0; i < 6; ++i) t.pairsOf[1].push_back(a[i]), t.knownOf[1].push_back(1);
        for (int i = 5; i < 13; ++i) t.pairsOf[1].push_back(a[i]), t.knownOf[1].push_back(1);
        t.align();
        check(is(t, 0, 12, a[12]), "1P is shown a pair 2P's window showed at another place than 2P counts it");
        check(!t.knows(0, 13), "1P is shown a pair after those 2P's window showed");
        check(is(t, 1, 13, a[12]) && is(t, 1, 3, a[3]), "2P's own pairs are not its own");
        check(t.pairsLearnt() >= 13, "the pairs learnt end before a pair 1P knows of");
        // (5 pairs agreeing at the other place - as the window of a side lit long read 4 in a round drawn and read -: the
        //  shift stays)
        Tracker u;
        for (int i = 0; i < 8; ++i) u.pairsOf[0].push_back(a[i]), u.knownOf[0].push_back(1);
        for (int i = 0; i < 4; ++i) u.pairsOf[1].push_back(a[i]), u.knownOf[1].push_back(1);
        for (int i = 3; i < 8; ++i) u.pairsOf[1].push_back(a[i]), u.knownOf[1].push_back(1);
        u.align();
        check(u.shift == 0, "the shift moves on 5 pairs agreeing at another place");
    }
    {
        // (2P read one pair wrong - under a light, say: the pairs after it are where they were, and a side that is not
        //  shown them counts a pair hidden as it appeared no more, Tracker::lookForPair)
        Tracker t;
        for (int i = 0; i < 8; ++i) t.pairsOf[0].push_back(a[i]), t.knownOf[0].push_back(1);
        for (int i = 0; i < 12; ++i) t.pairsOf[1].push_back(i == 7 ? Pair{4, 4} : a[i]), t.knownOf[1].push_back(1);
        t.align();
        check(t.shift == 0 && is(t, 0, 8, a[8]) && is(t, 0, 11, a[11]), "1P is not shown the pairs of 2P's window after one pair 2P read wrong");
    }
    std::cout << "a side that counted its pairs apart from the other is shown the other side's window where the two agree\n";
}

// A pair of one colour on its way up the window reads in both of its places for a few readings (in the records of the
// real game 1P's window read so for 3 to 7 readings 217 times, and the pair after it was learnt as that colour for 6
// frames, then again): taken only when the window stands so long. Two pairs of one colour, alike, one after the
// other are learnt so all the same.
static void testOneColourSliding() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {3, 3};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [&](Pair a, Pair b) {
        Reading r = empty;
        r.side[0].next[0] = a, r.side[0].next[1] = b;
        return r;
    };
    const auto is = [](const Tracker& t, int i, Pair p) {
        return i < int(t.knownOf[0].size()) && t.knownOf[0][size_t(i)] && t.pairsOf[0][size_t(i)].axis == p.axis && t.pairsOf[0][size_t(i)].child == p.child;
    };
    {
        Tracker t;
        int64_t at = 50000;
        for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
        check(is(t, 0, {5, 1}) && is(t, 1, {3, 3}), "the first two pairs are not learnt before the round");
        bool wrong = false;
        for (int f = 0; f < 2; ++f) t.step(window({3, 5}, {3, 3}), at++), wrong = wrong || is(t, 2, {3, 3});
        for (int f = 0; f < 4; ++f) t.step(window({3, 3}, {3, 3}), at++), wrong = wrong || is(t, 2, {3, 3});
        for (int f = 0; f < 6; ++f) t.step(window({3, 3}, {4, 3}), at++), wrong = wrong || is(t, 2, {3, 3});
        check(!wrong, "a pair of one colour on its way up the window is learnt for the pair after it");
        check(is(t, 2, {4, 3}) && t.doubts == 0, "the pair after a pair of one colour is not learnt as the window stands");
    }
    {
        Tracker t;
        int64_t at = 60000;
        for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
        for (int f = 0; f < 2; ++f) t.step(window({3, 5}, {3, 3}), at++);
        for (int f = 0; f < 30; ++f) t.step(window({3, 3}, {3, 3}), at++);
        check(is(t, 2, {3, 3}) && t.doubts == 0, "two pairs of one colour, alike, one after the other are not learnt so");
    }
    std::cout << "a pair of one colour on its way up the window is no pair after it; two alike in a row are learnt\n";
}

// A pair put under a light, and the next one appearing as the window, moving on, is read with its second place not
// read: the next one, seen where pairs appear of the colours of the pair after the one that came, the window showing
// the pair after that first, is that pair - the one that came was put unseen (in the records of the real game three
// such pairs, one of 2P, were taken for the pair that came and its colours learnt again: the pairs after them one place
// off). Of other colours the pair that came is learnt again as before (testPairsNeverLeft).
// A window on its way read as other pairs for a few readings in a row, and taken as standing: the pair it showed second
// was learnt so; the window then standing long shows it otherwise, and it is learnt again from it - not only as the
// next pair appears (in the records of the real game such pairs stood wrong for 80 to 190 frames as the median).
static void testWindowStandingLongLearnt() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {1, 4}, side.next[1] = {2, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [](Reading r, Pair next, Pair after) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
        return r;
    };
    const auto is = [](const Tracker& t, int i, Pair p) { return t.knows(1, i) && t.pairOf(1, i).axis == p.axis && t.pairOf(1, i).child == p.child; };
    int64_t at = 80000;
    Tracker t;
    for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
    // Pair 0 (1 4) appears; the window on its way reads 2 2 / 3 4 three times, then stands at 2 2 / 3 1.
    Reading first = window(empty, {2, 2}, {3, 4});
    first.side[1].point[SPAWN_X][23] = 1;
    for (int f = 0; f < 3; ++f) t.step(first, at++);
    check(t.side[1].pairs == 1 && is(t, 2, {3, 4}), "the window read three times on its way is not learnt");
    Reading stands = window(first, {2, 2}, {3, 1});
    for (int f = 0; f < 20; ++f) t.step(stands, at++);
    check(is(t, 2, {3, 1}), "the pair the window shows standing long after it was learnt otherwise is not learnt again");
    std::cout << "the pairs a window shows standing long are learnt again from it\n";
}

static void testPutUnseenWindowHalfRead() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 4}, side.next[1] = {5, 3};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [](Reading r, Pair next, Pair after, bool afterRead = true) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after, side.nextRead[1] = afterRead;
        return r;
    };
    const auto is = [](const Tracker& t, int i, Pair p) { return t.knows(1, i) && t.pairOf(1, i).axis == p.axis && t.pairOf(1, i).child == p.child; };
    int64_t at = 70000;
    Tracker t;
    for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
    // Pair 0 (5 4) appears; the window moves on to 5 3 / 2 2.
    Reading first = window(empty, {5, 3}, {2, 2});
    first.side[1].point[SPAWN_X][23] = 5;
    for (int f = 0; f < 4; ++f) t.step(first, at++);
    check(t.side[1].pairs == 1 && is(t, 1, {5, 3}) && is(t, 2, {2, 2}), "the pairs after the first one are not learnt");
    // It comes to rest in the first column.
    Reading rest = window(empty, {5, 3}, {2, 2});
    rest.side[1].point[0][0] = rest.side[1].point[0][1] = 5, rest.side[1].point[0][2] = rest.side[1].point[0][3] = 4;
    for (int f = 0; f < 30; ++f) t.step(rest, at++);
    // A light over the field: the window moves on to 2 2 / 4 1 (pair 1, 5 3, appears) and stands; pair 1 is put under
    // the light in the sixth column.
    Reading lit = window(rest, {2, 2}, {4, 1});
    lit.side[1].unsure = 6;
    for (int f = 0; f < 40; ++f) t.step(lit, at++);
    check(is(t, 3, {4, 1}), "the pair the window shows as it moves on under a light is not learnt");
    // Pair 2 (2 2) appears as the window moves on, read 4 1 / not read; the light goes, and pair 2 is seen where pairs
    // appear, its child above the screen.
    Reading put = rest;
    put.side[1].point[5][0] = put.side[1].point[5][1] = 5, put.side[1].point[5][2] = put.side[1].point[5][3] = 3;
    Reading litMoving = window(lit, {4, 1}, {}, false);
    for (int f = 0; f < 3; ++f) t.step(litMoving, at++);
    Reading second = window(put, {4, 1}, {}, false);
    second.side[1].point[SPAWN_X][23] = 2;
    for (int f = 0; f < 4; ++f) t.step(second, at++);
    check(t.side[1].pairs + t.side[1].unseen == 3 && t.side[1].inHand && t.side[1].colors.axis == 2,
          "a pair seen after one put under a light, the window half read, is not the pair after it (" + std::to_string(t.side[1].pairs) + "+" + std::to_string(t.side[1].unseen) + " pairs)");
    check(is(t, 1, {5, 3}) && is(t, 2, {2, 2}) && t.doubts == 0, "the pair put under a light is learnt again as the one seen after it");
    std::cout << "a pair seen after one put under a light, the window half read, is the pair after it\n";
}

// Two pairs alike in the window: the first of them put under a light, the window moving on for it unseen as the light
// goes - or not read at all under the light -; the second seen where pairs appear before the window's move for it is read.
// The pieces at rest are those the pair before appeared over and the pieces of that pair and of the one put unseen: the
// pair seen is the second of the two (on the real game 1P put pairs so in lights of 30 and 70 frames, and the one after
// was taken for it: the pieces at rest were found other than followed).
static void testPutUnseenAlikeInWindow() {
    for (const bool windowRead : {true, false}) {
        Reading empty;
        for (SideRead& side : empty.side) {
            for (auto& column : side.point)
                for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
            side.next[0] = {5, 4}, side.next[1] = {3, 2};
            side.nextRead[0] = side.nextRead[1] = true;
        }
        const auto window = [](Reading r, Pair next, Pair after, bool read = true) {
            for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after, side.nextRead[0] = side.nextRead[1] = read;
            return r;
        };
        const auto is = [](const Tracker& t, int i, Pair p) { return t.knows(1, i) && t.pairOf(1, i).axis == p.axis && t.pairOf(1, i).child == p.child; };
        const std::string how = windowRead ? " (the window read under the light)" : " (the window not read under the light)";
        // (not read, the pair after the two alike is a third alike, as on the real game: the window seen after the pair
        //  showing it first)
        const Pair third = windowRead ? Pair{4, 1} : Pair{3, 2}, fourth = windowRead ? Pair{1, 1} : Pair{4, 1};
        int64_t at = 90000;
        Tracker t;
        for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
        // Pair 0 (5 4) appears; the window moves on to 3 2 / 3 2.
        Reading first = window(empty, {3, 2}, {3, 2});
        first.side[1].point[SPAWN_X][23] = 5;
        for (int f = 0; f < 4; ++f) t.step(first, at++);
        check(t.side[1].pairs == 1 && is(t, 1, {3, 2}) && is(t, 2, {3, 2}), "the pairs after the first one are not learnt" + how);
        // It comes to rest in the first column.
        Reading rest = window(empty, {3, 2}, {3, 2});
        rest.side[1].point[0][0] = rest.side[1].point[0][1] = 5, rest.side[1].point[0][2] = rest.side[1].point[0][3] = 4;
        for (int f = 0; f < 30; ++f) t.step(rest, at++);
        // A light over the field for 30 frames: pair 1 (3 2) appears and is put in the sixth column under it, the window
        // moving on to 3 2 / 4 1 - alike as it stood but for its second place -, or not read.
        Reading lit = windowRead ? window(rest, {3, 2}, {4, 1}) : window(rest, {}, {}, false);
        lit.side[1].unsure = 6;
        for (int f = 0; f < 30; ++f) t.step(lit, at++);
        // The light goes, the window moving on for pair 2 (not read); pair 2 (3 2) is seen where pairs appear over pair 0 and
        // pair 1; the window is read standing after it.
        Reading put = rest;
        put.side[1].point[5][0] = put.side[1].point[5][1] = 3, put.side[1].point[5][2] = put.side[1].point[5][3] = 2;
        Reading second = window(put, {}, {}, false);
        for (int f = 0; f < 2; ++f) t.step(second, at++);
        second.side[1].point[SPAWN_X][23] = 3;
        t.step(second, at++);
        check(t.side[1].pairs + t.side[1].unseen == 3 && t.side[1].inHand,
              "a pair seen after one alike put under a light, over the pieces of both, is not the pair after it (" + std::to_string(t.side[1].pairs) + "+" +
                  std::to_string(t.side[1].unseen) + " pairs)" + how);
        Reading moved = window(second, third, fourth);
        for (int f = 0; f < 16; ++f) t.step(moved, at++);
        check(t.side[1].pairs + t.side[1].unseen == 3 && t.side[1].inHand && t.doubts == 0, "the window's move read after it does not number it again" + how);
        check(is(t, 3, third) && is(t, 4, fourth), "the window read after it is learnt as the pairs after the one seen" + how);
        // One pair put since the pair before appeared: the pair seen is the one that comes.
        Tracker u;
        at = 95000;
        for (int f = 0; f < u.roundGap + 5; ++f) u.step(empty, at++);
        for (int f = 0; f < 4; ++f) u.step(first, at++);
        for (int f = 0; f < 30; ++f) u.step(rest, at++);
        for (int f = 0; f < 30; ++f) u.step(lit, at++);
        Reading one = window(rest, {}, {}, false);
        for (int f = 0; f < 2; ++f) u.step(one, at++);
        one.side[1].point[SPAWN_X][23] = 3;
        u.step(one, at++);
        check(u.side[1].pairs + u.side[1].unseen == 2 && u.side[1].inHand, "a pair seen over the pieces of the pair before alone is numbered as before (" +
              std::to_string(u.side[1].pairs) + "+" + std::to_string(u.side[1].unseen) + " pairs)" + how);
    }
    std::cout << "a pair seen after one alike put under a light, over the pieces of both, is the pair after it\n";
}

// A pair of 2P put into the 13th and 14th rows under a light, the next pair seen (Follower): of the ways the game can
// have put it over the field it appeared over - its colours as the window showed them - those that leave the twelve rows
// as the screen shows them; taken when they leave the 13th and 14th rows alike, or as the caller told; their columns
// unsure else. (Taken from the screen, the pieces it put there were lost: one fell where the field followed had none as
// a chain cleared below it, in the fourth play test.)
static void testPutUnseenIntoHiddenRows() {
    for (int scenario = 0; scenario < 5; ++scenario) {
        // (4: the fifth twelve high and the sixth thirteen, pair 0 having put its child into the 13th row there: a pair
        //  lying over both would have its axis in the 14th row, where the game lets none go)
        // (0: the fifth column twelve high; 1: the fifth and sixth, not told; 2: the same, told the sixth; 3: the same, and
        //  garbage fallen, one on each column, as pair 1 was put - which came first is not known, so the 13th row of the
        //  fifth column is unsure; it is taken as garbage, as many pieces fallen on it either way)
        Reading empty;
        for (SideRead& side : empty.side) {
            for (auto& column : side.point)
                for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
            side.next[0] = {5, 4}, side.next[1] = {5, 3};
            side.nextRead[0] = side.nextRead[1] = true;
        }
        for (int y = 0; y < 12; ++y) {
            empty.side[1].point[4][2 * y] = empty.side[1].point[4][2 * y + 1] = Cell(1 + y % 2);
            if (scenario && (scenario < 4 || y < 11)) empty.side[1].point[5][2 * y] = empty.side[1].point[5][2 * y + 1] = Cell(3 + y % 2);
        }
        const auto window = [](Reading r, Pair next, Pair after) {
            for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
            return r;
        };
        Follower f;
        int64_t at = 70000;
        for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
        // Pair 0 (5 4) appears and comes to rest in the first column.
        Reading first = window(empty, {5, 3}, {2, 2});
        first.side[1].point[SPAWN_X][23] = 5;
        for (int k = 0; k < 4; ++k) f.step(first, at++);
        Reading rest = window(empty, {5, 3}, {2, 2});
        if (scenario == 4) rest.side[1].point[5][22] = rest.side[1].point[5][23] = 5;
        else rest.side[1].point[0][0] = rest.side[1].point[0][1] = 5, rest.side[1].point[0][2] = rest.side[1].point[0][3] = 4;
        for (int k = 0; k < 30; ++k) f.step(rest, at++);
        f.tell(1, 0, juraic::placement(scenario == 4 ? 5 : 0));
        for (int k = 0; k < 4; ++k) f.step(rest, at++);
        check(f.tracker.side[1].pairs == 1, "the first pair is not seen");
        // A light: the window moves on to 2 2 / 4 1 (pair 1, 5 3, appears), and pair 1 is put upright on the fifth (or sixth)
        // column, into its 13th and 14th rows.
        Reading lit = window(rest, {2, 2}, {4, 1});
        lit.side[1].unsure = 6;
        for (int k = 0; k < 40; ++k) f.step(lit, at++);
        if (scenario == 2 || scenario == 3) f.tell(1, 1, juraic::placement(5));
        // The light goes: pair 2 (2 2) appears.
        Reading second = window(rest, {4, 1}, {3, 3});
        if (scenario == 3) {
            second.side[1].point[0][4] = second.side[1].point[0][5] = GARBAGE;
            for (int c = 1; c < 4; ++c) second.side[1].point[c][0] = second.side[1].point[c][1] = GARBAGE;
        }
        second.side[1].point[SPAWN_X][23] = 2;
        for (int k = 0; k < 4; ++k) f.step(second, at++);
        const SideModel& m = f.model[1];
        check(f.tracker.side[1].pairs == 3, "the pair after the one put under a light is not counted as the third (" + std::to_string(f.tracker.side[1].pairs) + ")");
        const int x = scenario == 2 || scenario == 3 ? 5 : 4;
        if (scenario == 1) {
            check(m.followed == 0 && (m.unsure >> 4 & 1) && (m.unsure >> 5 & 1), "a pair the 13th and 14th rows of two columns can have taken is not left unsure");
            continue;
        }
        if (scenario == 3) {
            check(m.followed == 1 && m.core.field.f.get(5, 12) == 5 && m.core.field.row14[5] == 3 && m.core.field.f.get(4, 12) == GARBAGE && (m.unsure >> 4 & 1),
                  "the 13th row of a column twelve high, garbage fallen as a pair put unseen was found, is not garbage and unsure (followed " + std::to_string(m.followed) +
                      ", unsure " + std::to_string(m.unsure) + ", row 13 of the fifth column " + std::to_string(int(m.core.field.f.get(4, 12))) + ")");
            continue;
        }
        check(m.followed == 1 && m.core.field.f.get(x, 12) == 5 && m.core.field.row14[size_t(x)] == 3,
              "the pair put under a light into the 13th and 14th rows is not found there (scenario " + std::to_string(scenario) + ": followed " + std::to_string(m.followed) +
                  ", known " + std::to_string(m.known) + ", unsure " + std::to_string(m.unsure) + ", lying " + std::to_string(m.lying) + ", pair 1 known " +
                  std::to_string(f.tracker.knows(1, 1)) + ")");
    }
    std::cout << "a pair put unseen into the 13th and 14th rows is found there as the next pair appears\n";
}

static void testPredictionResetAtRound() {
    struct Watching : ai::PlacementAgent {
        GameField lastField;
        uint8_t frame(const ai::Observation& o) override {
            lastField = o.self().field;
            return PlacementAgent::frame(o);
        }
        int choose(const ai::Observation&, Pair, unsigned legal) override { return std::countr_zero(legal); }
    };
    Follower f;
    f.tracker.rounds = 1, f.tracker.roundStart = 0;
    f.tracker.pairsOf[1] = {{1, 2}, {3, 4}};
    f.tracker.knownOf[1] = {1, 1};
    f.tracker.side[1].pairs = 1;
    f.tracker.side[1].spawnedAt = 0;
    f.model[1].known = true;
    Driver d;
    auto agent = std::make_unique<Watching>();
    Watching* watching = agent.get();
    d.agent = std::move(agent);
    for (int at = 0; at < 100; ++at) {
        f.tracker.frame = at;
        d.tick(f, at);
    }
    check(watching->lastField.f.count() == 2, "the previous round has no predicted placement");
    f.tracker.rounds = 2, f.tracker.roundStart = 100, f.tracker.frame = 101;
    f.tracker.side[1] = {};
    f.model[1] = {};
    d.tick(f, 101);
    check(watching->lastField.f.empty(), "the AI is shown the previous round's predicted field after a new round begins");
    std::cout << "a new round discards the previous round's predicted field\n";
}

static void testChainAfterMissedLanding() {
    for (int scenario = 0; scenario < 3; ++scenario) {
        Reading r;
        for (SideRead& side : r.side) {
            for (auto& column : side.point)
                for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
            side.next[0] = {1, 2}, side.next[1] = {3, 4};
            side.nextRead[0] = side.nextRead[1] = true;
        }
        Follower f;
        int64_t at = 50000;
        for (int k = 0; k < 40; ++k) f.step(r, at++);
        for (int k = 0; k < 6; ++k) r.side[1].point[0][k] = 1;
        if (scenario != 1)
            for (int k = 0; k < 12; ++k) r.side[1].point[1][k] = GARBAGE;
        for (int k = 0; k < 5; ++k) f.step(r, at++);
        r.side[1].next[0] = {3, 4}, r.side[1].next[1] = {2, 2};
        r.side[1].point[SPAWN_X][23] = 1;
        for (int k = 0; k < 4; ++k) f.step(r, at++);
        check(f.tracker.side[1].pairs == 1, "the firing pair was not seen");
        // The landing and the whole chain are hidden. Only its result and the next pair are seen.
        at += 120;
        for (int k = 0; k < 6; ++k) r.side[1].point[0][k] = k < 2 ? 2 : EMPTY;
        if (scenario == 2) r.side[1].point[0][0] = r.side[1].point[0][1] = 5;
        r.side[1].point[SPAWN_X][23] = 3;
        r.side[1].next[0] = {2, 2}, r.side[1].next[1] = {4, 4};
        for (int k = 0; k < 4; ++k) f.step(r, at++);
        check(f.tracker.side[1].pairs == 2, "the pair after the hidden chain was not seen");
        if (scenario != 0) {
            check(f.model[1].followed < 0, "an ambiguous or mismatching field was accepted as a recovered placement");
            continue;
        }
        check(f.model[1].followed == 0 && f.model[1].chains == 1, "a chain whose landing was hidden is lost even though its resulting field identifies the move");
        check(f.model[1].core.scoring.score == 40, "the hidden chain's score was not recovered");
    }
    std::cout << "a hidden landing is recovered from the next field only when its resolved move is identified\n";
}

// Before the pair appears, the AI sees only the pairs the screen has shown. The third pair is learnt afterwards.
static void testShownPairsOnly() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {2, 3}, side.next[1] = {4, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 30000;
    for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
    // The first pair of 2P appears; the window moves on to 4 2 / 1 5 and stands there.
    Reading first = empty;
    for (SideRead& side : first.side) side.next[0] = {4, 2}, side.next[1] = {1, 5};
    first.side[1].point[SPAWN_X][23] = 2;
    for (int f = 0; f < 5; ++f) t.step(first, at++);
    check(t.side[1].pairs == 1 && t.knows(1, 2) && t.pairOf(1, 2).axis == 1 && t.pairOf(1, 2).child == 5, "the pairs after the first one are not learnt");
    // The driver's engine has the pair at rest and waits for the next (pair 1), 20 frames before it appears.
    Player own;
    own.phase = Phase::Next, own.wait = 20, own.nextPair = own.moves = 1;
    ai::Observation o;
    observeWith(t, 1, Rules{}, &own, at, o);
    check(o.mine().count() == 3, "the AI waiting for its pair is shown " + std::to_string(o.mine().count()) + " pairs, of which the screen has shown 3");
    for (int i = 0; i < o.mine().count(); ++i)
        check(o.mine().pair(i).axis == t.pairOf(1, i).axis && o.mine().pair(i).child == t.pairOf(1, i).child, "a pair the AI is shown is not the one the screen showed");
    std::cout << "the AI is shown the pairs the screen has shown and no other\n";
}

// The notice against what the chains followed can have sent (Follower): with nothing sent, a notice of a few pieces is
// taken at once, one of many (a light over it) only when it has read the same for noticeLong frames.
static void testNoticeCeiling() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {2, 3}, side.next[1] = {4, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Reading coming = empty;
    coming.side[0].point[SPAWN_X][23] = 2; // (the first pair of 1P where pairs appear)
    Follower f;
    int64_t at = 10;
    for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
    f.step(coming, at++);
    check(f.tracker.spawned[0] && f.ceiling(1) == f.slack, "the notice of 2P has no ceiling while 1P has sent nothing");
    Reading lit = coming;
    lit.side[1].notice = 720;
    for (int k = 0; k < 10; ++k) f.step(lit, at++);
    check(f.notice[1] == 0 && f.tracker.side[1].notice == 720, "a notice of more than can have been sent is taken at once");
    // (what the most it could show was made of, kept as it began to be held back: once)
    const Follower::Hold& h = f.holding[1];
    check(h.begun == 1 && h.read == 720 && h.taken == 0 && h.budget == 0 && h.sends == 0 && h.slack == f.slack && h.at >= f.tracker.side[1].noticeSince,
          "the notice held back is not kept with what its ceiling was made of: begun " + std::to_string(h.begun) + ", read " + std::to_string(h.read) + ", slack " + std::to_string(h.slack));
    // (read otherwise for a frame, a light over it, while it is held back: still the one held back, begun once)
    Reading flicker = lit;
    flicker.side[1].notice = 700;
    f.step(flicker, at++);
    for (int k = 0; k < f.noticeLong; ++k) f.step(lit, at++);
    check(f.notice[1] == 720 && f.held == 1 && f.holding[1].begun == 1, "a notice of more than can have been sent is not taken when it stays");
    Reading few = coming;
    few.side[1].notice = 2;
    for (int k = 0; k < f.tracker.noticeFrames; ++k) f.step(few, at++);
    check(f.notice[1] == 2 && f.held == 1, "a notice of less is not taken at once");
    std::cout << "the notice: more than the chains followed can have sent is held back until it stays\n";
}

// What 1P's chain was reckoned to send, the notice of 2P read only after the next pair of 1P has appeared (Follower):
// taken at once in the noticeLong frames after it appeared, held back after them.
static void testNoticeAfterNextPair() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {2, 3}, side.next[1] = {4, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    int64_t at = 10;
    for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
    Reading first = empty;
    first.side[0].next[0] = {4, 2}, first.side[0].next[1] = {1, 5};
    first.side[0].point[SPAWN_X][23] = 2;
    for (int k = 0; k < 5; ++k) f.step(first, at++);
    check(f.tracker.side[0].pairs == 1, "the first pair of 1P is not seen");
    f.model[1].budget = 6; // (as a chain of 1P reckoned to send 6 would leave it)
    Reading landed = first;
    landed.side[0].point[SPAWN_X][23] = EMPTY;
    landed.side[0].point[0][0] = landed.side[0].point[0][1] = 2, landed.side[0].point[0][2] = landed.side[0].point[0][3] = 3;
    for (int k = 0; k < 6; ++k) f.step(landed, at++);
    Reading second = landed;
    second.side[0].next[0] = {1, 5}, second.side[0].next[1] = {3, 3};
    second.side[0].point[SPAWN_X][23] = 4;
    f.step(second, at++);
    check(f.tracker.spawned[0] && f.tracker.side[0].pairs == 2 && f.model[0].followed == 0, "the second pair of 1P is not seen after the first found put");
    for (int k = 0; k < 20; ++k) f.step(second, at++);
    Reading six = second;
    six.side[1].notice = 6;
    for (int k = 0; k < f.tracker.noticeFrames; ++k) f.step(six, at++);
    check(f.notice[1] == 6 && f.holding[1].begun == 0, "the notice 1P's chain was reckoned to send, read after its next pair appeared, is held back");
    // (a notice of many - a light over it - taken as it read so for noticeLong frames uses up nothing reckoned: the notice
    //  then read again as before, and the chain's rest after it, are taken at once)
    {
        Follower g = f;
        g.model[1].budget = 4;
        Reading lit = six;
        lit.side[1].notice = 37;
        for (int k = 0; k < g.noticeLong + 2; ++k) g.step(lit, at + k);
        check(g.notice[1] == 37, "a notice of many is not taken when it stays");
        for (int k = 0; k < g.tracker.noticeFrames; ++k) g.step(six, at + g.noticeLong + 2 + k);
        Reading rest = six;
        rest.side[1].notice = 10;
        for (int k = 0; k < g.tracker.noticeFrames; ++k) g.step(rest, at + g.noticeLong + 10 + k);
        check(g.notice[1] == 10, "a notice of many taken after it stayed used up what the chain was reckoned to send");
        // (... taken at once as a pair of 1P came to rest where no placement shows it: the most is not known then)
        Follower u = f;
        u.model[1].budget = 4;
        Reading unfound = six;
        unfound.side[0].point[SPAWN_X][23] = EMPTY;
        unfound.side[0].point[5][0] = unfound.side[0].point[5][1] = 1, unfound.side[0].point[5][2] = unfound.side[0].point[5][3] = 1;
        unfound.side[0].point[4][0] = unfound.side[0].point[4][1] = 1;
        Reading litUnfound = unfound;
        litUnfound.side[1].notice = 37;
        for (int k = 0; k < u.tracker.noticeFrames + 1; ++k) u.step(litUnfound, at + k);
        check(u.ceiling(1) < 0 && u.notice[1] == 37, "a notice of many is not taken while the most is not known");
        // (the next pair of 1P appears: the most is known again)
        Reading third = litUnfound;
        third.side[0].next[0] = {3, 3}, third.side[0].next[1] = {2, 5};
        third.side[0].point[SPAWN_X][23] = 1;
        for (int k = 0; k < 3; ++k) u.step(third, at + 8 + k);
        check(u.tracker.side[0].pairs == 3 && u.ceiling(1) >= 0, "the third pair of 1P is not seen");
        third.side[1].notice = 6;
        for (int k = 0; k < u.tracker.noticeFrames; ++k) u.step(third, at + 11 + k);
        third.side[1].notice = 10;
        for (int k = 0; k < u.tracker.noticeFrames; ++k) u.step(third, at + 20 + k);
        check(u.notice[1] == 10, "a notice of many taken while the most was not known used up what the chain was reckoned to send");
    }
    for (int k = 0; k < f.noticeLong; ++k) f.step(six, at++);
    Reading more = six;
    more.side[1].notice = 12;
    for (int k = 0; k < f.tracker.noticeFrames; ++k) f.step(more, at++);
    check(f.notice[1] == 6 && f.holding[1].on, "a notice of more than reckoned, long after the chain's next pair appeared, is taken at once");
    std::cout << "the notice a chain was reckoned to send is taken a while after its next pair appears\n";
}

// A chain of 1P not followed (Follower): its pair came to rest where no placement shows it, and the next pair appeared
// over fewer pieces than were there before it - what the chain sent is not known, and the notice of 2P is taken at once
// for noticeLong frames after that pair appeared. (Held back as more than reckoned, the 73 a chain of 1P sent back over
// what it offset was shown to the AI 100 frames late on the real game.) Then the most is known again.
static void testNoticeAfterUnfollowedChain() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {2, 3}, side.next[1] = {4, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    int64_t at = 10;
    for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
    Reading first = empty;
    first.side[0].next[0] = {4, 2}, first.side[0].next[1] = {1, 5};
    first.side[0].point[SPAWN_X][23] = 2;
    for (int k = 0; k < 5; ++k) f.step(first, at++);
    Reading landed = first;
    landed.side[0].point[SPAWN_X][23] = EMPTY;
    landed.side[0].point[0][0] = landed.side[0].point[0][1] = 2, landed.side[0].point[0][2] = landed.side[0].point[0][3] = 3;
    for (int k = 0; k < 6; ++k) f.step(landed, at++);
    Reading second = landed;
    second.side[0].next[0] = {1, 5}, second.side[0].next[1] = {3, 3};
    second.side[0].point[SPAWN_X][23] = 4;
    f.step(second, at++);
    check(f.tracker.side[0].pairs == 2 && f.model[0].followed == 0, "the second pair of 1P is not seen after the first found put");
    for (int k = 0; k < 20; ++k) f.step(second, at++);
    // (the second pair lands where no picture shows it, and pieces go: a chain the screen did not show begin)
    Reading gone = second;
    gone.side[0].point[SPAWN_X][23] = EMPTY;
    gone.side[0].point[0][0] = gone.side[0].point[0][1] = 3, gone.side[0].point[0][2] = gone.side[0].point[0][3] = EMPTY;
    for (int k = 0; k < 40; ++k) f.step(gone, at++);
    Reading third = gone;
    third.side[0].next[0] = {3, 3}, third.side[0].next[1] = {2, 5};
    third.side[0].point[SPAWN_X][23] = 1;
    for (int k = 0; k < 3; ++k) f.step(third, at++);
    check(f.tracker.side[0].pairs == 3 && f.model[0].known && f.model[0].followed == 0, "the third pair of 1P is not seen, or the pair before it was taken as found");
    check(f.ceiling(1) < 0, "the most the notice of 2P can show is taken as known after a chain of 1P not followed");
    Reading sentBack = third;
    sentBack.side[1].notice = 73;
    for (int k = 0; k < f.tracker.noticeFrames; ++k) f.step(sentBack, at++);
    check(f.notice[1] == 73 && f.holding[1].begun == 0, "the notice a chain of 1P not followed brought is held back");
    for (int k = 0; k < f.noticeLong; ++k) f.step(sentBack, at++);
    check(f.ceiling(1) >= 0, "the most the notice of 2P can show is not known again long after the pair appeared");
    check(!f.model[0].core.scoring.allClear, "an all clear is taken where pieces were left");
    std::cout << "the notice after a chain not followed is taken at once for a while\n";
}

// An all clear of 1P by a chain not followed (Follower): the next pair appears over no piece at all - the bonus waits for
// the next chain, and what that chain sends is reckoned with it. (Not known so, the 31 a chain of one of 1P sent after
// an all clear on the real game was held back as more than reckoned, and fell on 2P before the AI was shown it.) 2P
// keeps a piece: both fields empty, a round begins.
static void testAllClearUnfollowed() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {2, 3}, side.next[1] = {4, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    int64_t at = 10;
    for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
    Reading first = empty;
    first.side[0].next[0] = {4, 2}, first.side[0].next[1] = {1, 5};
    first.side[0].point[SPAWN_X][23] = 2;
    first.side[1].point[5][0] = first.side[1].point[5][1] = 3; // (a piece of 2P)
    for (int k = 0; k < 5; ++k) f.step(first, at++);
    Reading landed = first;
    landed.side[0].point[SPAWN_X][23] = EMPTY;
    landed.side[0].point[0][0] = landed.side[0].point[0][1] = 2, landed.side[0].point[0][2] = landed.side[0].point[0][3] = 3;
    for (int k = 0; k < 6; ++k) f.step(landed, at++);
    Reading second = landed;
    second.side[0].next[0] = {1, 5}, second.side[0].next[1] = {3, 3};
    second.side[0].point[SPAWN_X][23] = 4;
    f.step(second, at++);
    check(f.tracker.side[0].pairs == 2 && f.model[0].followed == 0 && !f.model[0].core.scoring.allClear, "the second pair of 1P is not seen after the first found put");
    for (int k = 0; k < 20; ++k) f.step(second, at++);
    // (the second pair lands where no picture shows it, and every piece goes)
    Reading cleared = second;
    cleared.side[0].point[SPAWN_X][23] = EMPTY;
    for (int k = 0; k < 4; ++k) cleared.side[0].point[0][k] = EMPTY;
    const int rounds = f.tracker.rounds;
    for (int k = 0; k < 40; ++k) f.step(cleared, at++);
    check(f.tracker.rounds == rounds, "a round begins as the field of 1P is cleared");
    Follower g = f; // (for the words, below)
    int64_t later = at;
    Reading third = cleared;
    third.side[0].next[0] = {3, 3}, third.side[0].next[1] = {2, 5};
    third.side[0].point[SPAWN_X][23] = 1;
    for (int k = 0; k < 3; ++k) f.step(third, at++);
    check(f.tracker.side[0].pairs == 3 && f.model[0].followed == 0, "the third pair of 1P is not seen, or the pair before it was taken as found");
    check(f.model[0].core.scoring.allClear, "the all clear of 1P, by a chain not followed, is not kept for its next chain");
    // (... and with the words of the all clear standing over the field, a row of garbage fallen under them)
    const auto withWords = [](Reading r) {
        for (int k = 16; k <= 20; ++k)
            for (int x = 0; x < W; ++x)
                if (const char w = WORDS[k - 16][x]; w != '.') r.side[0].point[x][k] = w == 'g' ? GARBAGE : Cell(w - '0');
        return r;
    };
    const Reading worded = withWords(cleared);
    for (int k = 0; k < 80; ++k) g.step(worded, later++);
    check(g.tracker.side[0].words.any, "the words of the all clear of 1P are not taken for the words");
    Reading fallen = worded;
    for (int x = 0; x < W; ++x) fallen.side[0].point[x][0] = fallen.side[0].point[x][1] = GARBAGE;
    for (int k = 0; k < 20; ++k) g.step(fallen, later++);
    Reading thirdUnder = fallen;
    thirdUnder.side[0].next[0] = {3, 3}, thirdUnder.side[0].next[1] = {2, 5};
    thirdUnder.side[0].point[SPAWN_X][23] = 1;
    for (int k = 0; k < 3; ++k) g.step(thirdUnder, later++);
    check(g.tracker.side[0].pairs == 3 && g.tracker.side[0].words.any && g.model[0].core.field.f.count() == W, "the third pair of 1P over the garbage, under the words, is not seen");
    check(g.model[0].core.scoring.allClear, "the all clear of 1P, its words standing over garbage fallen since, is not kept for its next chain");
    std::cout << "an all clear by a chain not followed is kept for the next chain\n";
}

// A notice read lower while the side is not read clear (Follower): kept as it was until the side has been read clear
// for Tracker::noticeFrames frames, and then taken. (Under a light over 2P on the real game - the garbage of 1P's
// chain flying in - its notice read 0 for three frames with 32 on its way; taken so, the 37 read after it was held back
// as a rise of more than reckoned, and the AI was shown 1 to 3 coming for 90 frames.)
static void testNoticeDropUnclear() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {2, 3}, side.next[1] = {4, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    int64_t at = 10;
    for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
    Reading first = empty;
    first.side[0].next[0] = {4, 2}, first.side[0].next[1] = {1, 5};
    first.side[0].point[SPAWN_X][23] = 2;
    for (int k = 0; k < 5; ++k) f.step(first, at++);
    f.model[1].budget = 6; // (as a chain of 1P reckoned to send 6 would leave it)
    Reading six = first;
    six.side[1].notice = 6;
    for (int k = 0; k < f.tracker.noticeFrames; ++k) f.step(six, at++);
    check(f.notice[1] == 6, "the notice a chain of 1P was reckoned to send is not taken");
    Reading lit = six;
    lit.side[1].notice = 0;
    lit.side[1].point[4][9] = UNSURE, lit.side[1].unsure = 1;
    for (int k = 0; k < f.tracker.noticeFrames + 5; ++k) f.step(lit, at++);
    check(!f.tracker.side[1].clear && f.tracker.side[1].notice == 0 && f.notice[1] == 6, "a notice read lower under a light is taken");
    // (one clear reading among them: not yet)
    Reading dark = six;
    dark.side[1].notice = 0;
    f.step(dark, at++);
    f.step(lit, at++);
    f.step(dark, at++);
    check(f.notice[1] == 6, "a notice read lower is taken with the side read clear for one frame only");
    for (int k = 0; k < f.tracker.noticeFrames; ++k) f.step(dark, at++);
    check(f.notice[1] == 0, "a notice read lower with the side read clear is not taken");
    std::cout << "a notice read lower is taken only with the side read clear\n";
}

// The notice in rounds drawn of X3 against X3 (Follower), that of 2P read 40 frames late: no notice the game showed is
// held back - the points of the down key, which the screen does not tell, are allowed for (Follower::downMost; without,
// a chain of one sent 6 where 2 were reckoned), and what a chain was reckoned to send is allowed for a while after its
// next pair appears (testNoticeAfterNextPair).
static void testNoticeReadLate() {
    const Layout l = sampleLayout();
    const Rules rules;
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    const int late = 40;
    struct Notices {
        int begun[2] = {}, rises = 0;
    };
    // (eight rounds: one to twenty-five notices of 2P taken higher in a round)
    const std::vector<Notices> rounds = playedApart<Notices>(seedsFrom(120, 8), [&](uint64_t seed, Notices& n) {
        Round r;
        r.start(rules, seed, 2, DRAWN);
        Canvas canvas(1280, 720, l);
        Rng noise(seed, 7);
        const std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow), b = ai::makeAgent("x3", narrow);
        a->startRound(0, seed), b->startRound(1, seed + 1);
        Follower follow;
        std::vector<int> shown;
        int64_t clock = 1000;
        const auto step = [&](bool ready) {
            draw(canvas, l, r, ready, noise);
            Reading rd = read(canvas.picture(), l);
            shown.push_back(rd.side[1].notice);
            rd.side[1].notice = shown[shown.size() > size_t(late) ? shown.size() - 1 - late : 0];
            const int before = follow.notice[1];
            follow.step(rd, clock++);
            n.rises += follow.notice[1] > before;
        };
        for (int f = 0; f < 45; ++f) step(true);
        PlayerEvents e[2];
        for (int f = 0; f < 6000 && r.state == RoundState::Playing; ++f) {
            step(false);
            const uint8_t both[2] = {a->frame(ai::observe(r, 0)), b->frame(ai::observe(r, 1))};
            r.step(both, e);
        }
        n.begun[0] = follow.holding[0].begun, n.begun[1] = follow.holding[1].begun;
    });
    int begun[2] = {}, rises = 0;
    for (const Notices& n : rounds) begun[0] += n.begun[0], begun[1] += n.begun[1], rises += n.rises;
    const std::string counts = "notices of 2P taken higher " + std::to_string(rises) + ", held back " + std::to_string(begun[1]) + " (of 1P, read as drawn: " + std::to_string(begun[0]) + ")";
    check(rises >= 20 && begun[1] == 0, "the notice read late: " + counts);
    std::cout << "the notice read late after the chain's next pair is not held back: " << counts << "\n";
}

// Settings laid over those of the AI of the mode (overlayParams): none laid, the AI's as they are; one laid, that one
// changed and no other; one that is no setting of the AI, false and none laid.
static void testParamsOverlay() {
    const auto same = [](const ai::Params& a, const ai::Params& b, const ai::ParamItem* except) {
        for (const ai::ParamItem& item : ai::PARAM_ITEMS)
            if (&item != except && a.*item.member != b.*item.member) return false;
        return true;
    };
    const ai::Params base;
    ai::Params p = base;
    std::string error;
    check(overlayParams(p, "", error) && same(p, base, nullptr), "no settings laid over the AI's change them");
    const ai::ParamItem& first = ai::PARAM_ITEMS[0];
    const int value = base.*first.member + 1;
    check(overlayParams(p, std::string(first.name) + "=" + std::to_string(value), error) && p.*first.member == value && same(p, base, &first),
          "a setting laid over the AI's is not taken alone");
    ai::Params q = base;
    check(!overlayParams(q, "noSuchSetting=1," + std::string(first.name) + "=" + std::to_string(value), error) && same(q, base, nullptr) && !error.empty(),
          "a setting that is none of the AI's is laid, or the others with it");
    std::cout << "settings laid over the AI's of the mode: as given, none for a setting the AI has not\n";
}

// An agent that chooses the first placement it may, counting its choices.
struct FirstAgent : ai::PlacementAgent {
    int choices = 0;
    FirstAgent() { ahead = 12; }
    ~FirstAgent() override { finish(); }
    int choose(const ai::Observation&, Pair, unsigned legal) override {
        ++choices;
        for (int id = 0; id < PLACEMENTS; ++id)
            if (legal >> id & 1) return id;
        return 0;
    }
};

// A pair neither window showed is not shown to the AI as a pair (observeWith): the pairs known end before it, whatever
// is known after it; one the other side's window showed is known; a pair played before is no matter. The own pair to
// take next not known, the AI waits for it, and chooses once it is (ai::PlacementAgent). (Filled in with the first
// colour in play, a pair not read was a known pair of one colour, and the pair after it counted too.)
static void testUnknownPairsUnknown() {
    Tracker t;
    t.pairsOf[1] = {{2, 3}, {3, 4}, {4, 5}, {5, 2}};
    t.knownOf[1] = {1, 1, 0, 1};
    t.side[1].pairs = 1; // (pair 0 about to appear)
    ai::Observation o;
    observeWith(t, 1, Rules{}, nullptr, t.frame, o);
    check(!t.knows(1, 2) && o.mine().count() == 2 && o.mine().known(1) && !o.mine().known(2) && !o.mine().known(3),
          "a pair no window showed is shown to the AI as known: " + std::to_string(o.mine().count()) + " pairs known");
    check(o.mine().pair(0).axis == 2 && o.mine().pair(0).child == 3 && o.mine().pair(1).axis == 3 && o.mine().pair(1).child == 4, "the pairs known are not those the window showed");
    {
        // (so too as the driver shows its own side: the engine's pair about to appear)
        Player engine;
        engine.phase = Phase::Next, engine.wait = 1, engine.nextPair = 0;
        observeWith(t, 1, Rules{}, &engine, t.frame, o);
        check(o.mine().count() == 2 && !o.mine().known(2), "as the driver shows it, a pair no window showed is known: " + std::to_string(o.mine().count()) + " pairs known");
    }
    // (the other side's window showed it)
    t.pairsOf[0] = {{2, 3}, {3, 4}, {4, 5}};
    t.knownOf[0] = {1, 1, 1};
    observeWith(t, 1, Rules{}, nullptr, t.frame, o);
    check(o.mine().count() == 4 && o.mine().pair(2).axis == 4 && o.mine().pair(2).child == 5 && o.mine().pair(3).axis == 5,
          "a pair the other side's window showed is not known: " + std::to_string(o.mine().count()) + " pairs");
    // (a pair played before not known: no matter)
    t.pairsOf[0].clear(), t.knownOf[0].clear();
    t.knownOf[1] = {0, 1, 1, 1};
    t.side[1].pairs = 3;
    observeWith(t, 1, Rules{}, nullptr, t.frame, o);
    check(o.mine().count() == 4 && o.mine().known(2) && o.mine().pair(2).axis == 4, "a pair played before not known keeps the pairs after it from being known");
    // The own pair about to appear not known: the AI does not choose, waits as the pair is in the air, and chooses for
    // it once the screen shows it.
    t.knownOf[1] = {1, 1, 0, 1};
    FirstAgent a;
    a.startRound(1, 1);
    Player own;
    own.phase = Phase::Next, own.wait = 1, own.nextPair = own.moves = 2;
    observeWith(t, 1, Rules{}, &own, t.frame, o);
    check(!o.mine().known(2), "the own pair not read is known");
    const uint8_t first = a.frame(o);
    check(a.choices == 0 && a.targetPlacement() < 0 && !(first & (BTN_LEFT | BTN_RIGHT | BTN_CW | BTN_CCW)), "the AI chooses for a pair whose colours are not known");
    Round r;
    r.start(Rules{}, 5, 2, DRAWN);
    own.phase = Phase::Control, own.pair = spawnPair(r.timing), own.colors = {4, 5}, own.nextPair = 3, own.moves = 2;
    observeWith(t, 1, Rules{}, &own, t.frame, o);
    a.frame(o);
    check(a.choices == 0 && a.targetPlacement() < 0, "the AI chooses for its pair in the air before its colours are known");
    t.knownOf[1][2] = 1; // (the screen shows it)
    observeWith(t, 1, Rules{}, &own, t.frame, o);
    a.frame(o);
    check(a.choices == 1 && a.targetPlacement() >= 0, "the AI does not choose for its pair once its colours are known (" + std::to_string(a.choices) + " choices)");
    std::cout << "a pair no window showed is not known to the AI: it waits for its own until the screen shows it\n";
}

// The other side's chain as Follower plays it (SideModel::run) is shown to the AI at the frame the AI's own side is of
// (Follower::observeAt): played on to it by the frames of the game, as far as they decide it - not past the end of its
// chain (the garbage that falls after it, the next pair). A picture's frame earlier than the run's: as it is.
static void testOtherSideAtItsFrame() {
    Follower f;
    f.tracker.frame = 100, f.tracker.roundStart = 0;
    f.tracker.side[1].pairs = 3;
    SideModel& m = f.model[0];
    m.running = true, m.runAt = 100;
    m.run.phase = Phase::Wave, m.run.wait = 20;
    Player own;
    own.phase = Phase::Next, own.wait = 10, own.nextPair = own.moves = 2;
    ai::Observation o;
    f.observeAt(1, Rules{}, own, 104, o);
    Player played = m.run;
    for (int64_t g = 100; g < 104; ++g) {
        Incoming nobody;
        advancePlayer(played, nobody, 0, Tsumo{}, f.rules, f.tracker.timing, f.tracker.roundFrame(g));
    }
    check(o.frame == 104 && o.player[0].phase == played.phase && o.player[0].wait == played.wait && played.wait == 16,
          "the other side's chain shown as of the reading: frame " + std::to_string(o.frame) + ", its wait " + std::to_string(o.player[0].wait) + " for " +
              std::to_string(played.wait));
    // (its points as they stand in that frame of the run, not those its whole chain leaves - the all clear its end gives
    //  among them)
    {
        Follower h = f;
        h.model[0].known = true;
        h.model[0].core.scoring = {5000, 30, true};
        h.model[0].run.scoring = {1000, 10, false};
        ai::Observation shown;
        h.observeAt(1, Rules{}, own, 104, shown);
        check(shown.player[0].phase == Phase::Wave && !shown.player[0].scoring.allClear && shown.player[0].scoring.score == 1000 &&
                  shown.player[0].scoring.pool == 10,
              "the other side's chain shown with the points of its end: score " + std::to_string(shown.player[0].scoring.score) +
                  (shown.player[0].scoring.allClear ? ", all clear" : ""));
    }
    // (two frames of it left: shown in its last one, not past it)
    m.run.wait = 2;
    f.observeAt(1, Rules{}, own, 104, o);
    check(o.player[0].phase == Phase::Wave && o.player[0].wait == 1, "the other side's chain shown past its end: phase " + std::to_string(int(o.player[0].phase)) +
                                                                          ", wait " + std::to_string(o.player[0].wait));
    m.run.wait = 20;
    f.observeAt(1, Rules{}, own, 98, o);
    check(o.player[0].wait == 20, "the other side's chain played back for an earlier frame");
    // (its pieces landing, read so: counted to the frame shown, not past the landing)
    Follower g;
    g.tracker.frame = 100, g.tracker.roundStart = 0;
    g.tracker.side[0].changedAt = 98, g.tracker.side[0].clear = true;
    g.tracker.side[1].pairs = 3;
    g.observeAt(1, Rules{}, own, 103, o);
    const int land = g.tracker.timing.lockToCheck(0, 0); // (Phase::Land: the landing and the check)
    check(o.player[0].phase == Phase::Land && o.player[0].wait == std::max(1, land - 2 - 3), "the other side's landing shown as of the reading: wait " + std::to_string(o.player[0].wait));
    g.observeAt(1, Rules{}, own, 100 + land + 5, o);
    check(o.player[0].phase == Phase::Land && o.player[0].wait == 1, "the other side's landing shown past its end");
    std::cout << "the other side's chain and landing shown at the frame of the own side, not past what decides them\n";
}

// The frame the other side's next pair appears in, as the AI is shown it while the pair before lies: told right from the
// first picture that shows it lying on. As the real game draws a pair let down: a half cell a picture, in the picture it
// comes to rest in and in two more some pictures later, squashed, half of each piece reads as garbage - no pair is seen,
// and its pieces are not at rest. With garbage above it (six pieces, the other side's chain over): after they have fallen.
static void testOtherSidesNextPair() {
    for (const int garbage : {0, 6})
        for (const int squashedAfter : {5, 6})
        for (const Cell axis : {Cell(1), Cell(4)}) {
            Reading r;
            for (SideRead& side : r.side) {
                for (auto& column : side.point)
                    for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
                side.next[0] = {axis, 3}, side.next[1] = {4, 2};
                side.nextRead[0] = side.nextRead[1] = true;
            }
            for (int y = 0; y < 3; ++y) r.side[0].point[SPAWN_X][2 * y] = r.side[0].point[SPAWN_X][2 * y + 1] = Cell(1 + y % 2 * 4);
            Follower f;
            int64_t at = 1000;
            for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(r, at++);
            r.side[0].next[0] = {4, 2}, r.side[0].next[1] = {5, 5};
            f.step(r, at++);
            r.side[0].notice = garbage;
            const Reading before = r;
            // (the axis below, its lower half at the point `low`)
            const auto pair = [&](int low, bool squashed) {
                Reading shown = before;
                for (int k = 0; k < 4; ++k)
                    if (low + k < 24) shown.side[0].point[SPAWN_X][low + k] = squashed && k % 2 ? GARBAGE : k < 2 ? axis : Cell(3);
                return shown;
            };
            for (int low = 23; low > 6; --low) {
                f.step(pair(low, false), at++);
                f.model[0].budget = garbage; // (as a chain of 2P reckoned to send as many leaves it)
            }
            check(f.notice[0] == garbage, "the notice above the other side is not taken");
            const int64_t rested = at; // (the picture it comes to rest in)
            const Timing& timing = f.tracker.timing;
            // (and in the first frames of the fall of the garbage, none of it on the screen yet)
            const int64_t checked = rested + timing.lockToCheck(0, 0);
            int heights[W] = {}, pieces[W];
            heights[SPAWN_X] = 5;
            std::fill_n(pieces, W, garbage / W);
            const int64_t appears = checked + timing.nextFrames - 1 + timing.garbageFrames(heights, pieces, garbage);
            for (; at < (garbage ? checked + 6 : appears); ++at) {
                const int since = int(at - rested);
                f.step(pair(6, since == 0 || since == squashedAfter || since == squashedAfter + 1), at);
                if (since == 0) continue;
                Player own;
                own.phase = Phase::Next, own.wait = 40, own.nextPair = own.moves = 1;
                ai::Observation o;
                f.observeAt(1, Rules{}, own, at, o);
                ai::Duel d(o);
                while (d.player[0].phase != ai::DuelPhase::Control && d.frame < o.frame + 200) d.run(d.frame + 1);
                const int64_t told = at + d.player[0].spawnFrame - o.frame;
                check(told == appears, "the other side's next pair " + std::to_string(since) + " pictures after its pair came to rest: told in frame " + std::to_string(told - rested) +
                                           " after it, not " + std::to_string(appears - rested) + " (squashed after " + std::to_string(squashedAfter) + ")");
            }
        }
    std::cout << "the other side's next pair told in the frame it appears in, from the first picture of the pair before lying on\n";
}

// The pace of the thread of the play (PlayPace): a picture of a frame not after the last one followed is not followed;
// with no picture the pad is driven 1.5 frames after the last one came and a frame after each such drive, and after
// STALL_FRAMES frames it holds nothing.
static void testPace() {
    PlayPace p;
    const int64_t F = PlayPace::FRAME;
    check(p.due() < 0 && p.take(100, 100 * F, 100 * F) == 100 && p.take(101, 101 * F, 101 * F) == 101, "pictures one after the other are not followed");
    check(p.take(101, 101 * F, 101 * F + 10) < 0 && p.take(101, 101 * F + F / 4, 101 * F + 20) < 0 && p.take(99, 99 * F, 102 * F) < 0 && p.twice == 2 && p.back == 1,
          "a picture shown when the last one followed was, or before, is followed");
    // (shown near the middle between two frames: of the frame after the last one followed)
    check(p.take(101, 101 * F + F * 6 / 10, 102 * F) == 102 && p.next == 1, "a picture shown later, of the same frame to the nearest, is not of the frame after");
    check(p.take(104, 104 * F, 104 * F) == 104 && p.missing == 1, "a frame left out is not counted");
    // (a frame and three quarters after the last picture was shown: after the buttons of a picture are set, before the
    //  game reads the pad again)
    const int64_t due = 104 * F + F + F * 3 / 4;
    check(p.due() == due, "no drive is due when no picture comes");
    p.filledAt(p.due());
    check(p.due() == due + F && !p.stalled(due + F), "the next drive with no picture is not a frame after");
    check(p.stalled(104 * F + (PlayPace::STALL_FRAMES + 1) * F), "no picture for long, the pad still holds what it held");
    p.filledAt(104 * F + (PlayPace::STALL_FRAMES + 1) * F);
    check(p.stalls == 1 && p.take(120, 120 * F, 120 * F) == 120 && !p.stalled(120 * F + F), "a picture after a stall leaves the pad holding nothing");
    PlayPace off(false);
    off.take(100, 100 * F, 100 * F);
    check(off.due() < 0, "not filling, a drive is due with no picture");
    std::cout << "the pace of the play: pictures not after the last one not followed, the pad driven in frames with none\n";
}

struct DriveCounts {
#if JURAIC_REALGAME_MEMORY
    long memoryUses=0,memoryBases=0,nativeSamples=0,nativeCorrections=0;
#if defined(JURAIC_MEMORY_ROUNDS_ONLY)
    long nativeSupplied=0,nativeRecoveries=0;
#endif
#endif
    long locks = 0, hits = 0, corrected = 0, lagRight = 0, lagRounds = 0;
    // Pictures that put the engine's pair right while Tracker had not counted the pair the driver plays (begun early or
    // unseen): its pair in play then the one before.
    long staleCorrected = 0;
    // Pairs locked elsewhere than the AI chose with garbage fallen on 2P since the pair before, and of them those with no
    // clear picture of 2P since it fell (the engine of the driver knows of no garbage, and the screen showed none of it).
    long garbageMisses = 0, unseenGarbageMisses = 0;
    long untargeted = 0;  // pairs of 2P locked with no placement chosen for them (the field full)
    long mostUnbegun = 0; // the most frames a pair of 2P was in play before a button sent for it reached the game
    long unbegunFrames = 0; // ... such frames in all
    long early = 0;         // pairs of 2P the driver began before they appeared (Driver::early)
    long lagTaken = 0;  // rounds that ended with the driver using the lag of the pad
    long turnsFound = 0; // rounds that ended with the driver turning the other way round (the pad turns so)
    long downAtSpawn = 0; // pairs of 2P that took the down button in the frame they appeared (sent before they were seen)
    long leftAlone = 0;   // times a pair of 2P in the air took no button for 10 frames in a row (left to fall by itself); one
                          // that lies too, but for those of leftLying
    // Times a pair of 2P that lay where the AI chose as the round stopped (pauseFor) took no button for 10 frames in a row once
    // the round went on: brought where it was to go, it only locks later.
    long leftLying = 0;
    std::vector<int64_t> aloneAt; // ... and the frames of the clock it had taken none for 10 frames in
    std::vector<int64_t> missAt;  // the frames of the clock pairs of 2P were put in elsewhere than the AI chose
    long control = 0;     // frames a pair of 2P was in play (Phase::Control)
    long spawnsSeen = 0, miscounted = 0; // new pairs of 2P the screen showed (Tracker), and those of them counted otherwise than the round gave them
    std::vector<int64_t> appeared; // the frames of the clock pairs of 2P appeared in
    // wordsFrom: while the words stand, the pairs of 2P that appeared and those Tracker saw appear, the frames a pair of
    // 2P was in play and those in which Tracker saw it, and the pictures that put the engine's pair right.
    long wordsSpawns = 0, wordsSeen = 0, wordsControl = 0, wordsPairSeen = 0, wordsCorrected = 0;
    // kickShown: the turns of 2P that changed the column of its pair in their frame, the pictures that put the engine's
    // pair right up to 4 frames after one, and the pairs locked after such a turn and those of them where the AI chose.
    long kicks = 0, kickMoves = 0, kickCorrected = 0, kickLocks = 0, kickHits = 0;
    // liftShown: the turns of 2P that changed the row of its pair, the pictures put right up to 8 frames after one,
    // and the pairs locked after such a turn and those of them where the AI chose.
    long lifts = 0, liftCorrected = 0, liftLocks = 0, liftHits = 0;
    // The AI's pairs whose placement had no way from where they were when its choice came, sent elsewhere
    // (PlacementAgent::rerouted, steered).
    long rerouted = 0, steered = 0;
    // The pairs of 2P taken up into the 13th row on their way (a quick turn, a turn that lifts the axis there) by buttons
    // sent for them.
    long highPairs = 0;
    long walledHeld = 0; // Driver::walledHeld of the rounds
    // Of leftAlone and downAtSpawn: the pairs that were the third of three pairs alike (the window tells of them by no
    // pair it shows; lit as they appear, the driver begins them only as the screen shows them).
    long aloneAlike = 0, downAlike = 0;
    long quickBelow = 0; // quick turns of 2P in the round that left the axis where it was, the child below
    long downAfterQuick = 0; // frames of 2P that took the down button, one or two frames after a quick turn of its pair
    long quickTurns = 0;     // quick turns of 2P's pairs in the round
    long glitches = 0, glitchesRead = 0; // glitchAfterTurn: the pictures drawn so, and those Tracker read the pair in as drawn
    long strays = 0;                     // strayAfterLight: the pieces drawn so
    long firstIdle = 0;                  // frames the first pair of a round of 2P was in play and took no button
    // pauseFor: the round stopped so, the pairs in play then locked with a placement chosen before, and of them those
    // locked there
    long pauses = 0, pausedLocks = 0, pausedHits = 0;
    // lateSpawn: the pairs made to come later, those of them locked with a placement chosen, and of them those locked there;
    // unseenAloft: the pairs kept out of sight so
    long lateSpawns = 0, lateLocks = 0, lateHits = 0, aloft = 0;
    long earlyAfterHigh = 0; // lateAfterHigh: of the pairs made to come later, those the driver had begun by the frame its engine foresaw
    long aloftAlone = 0; // ... and of leftAlone, the times such a pair took no button for 10 frames while out of sight
    // topSwing: the turns drawn so, and the pictures that put the engine's pair right while they were drawn (or up to 3
    // frames after)
    long swings = 0, swingCorrected = 0;
    // aloftOne, markRead: the times a pair was drawn so, and the pictures that put the engine's pair right while it was
    // (or up to 3 frames after)
    long aloftOnes = 0, aloftOneCorrected = 0, marks = 0, markCorrected = 0;
    long turnedShown = 0, turnedCorrected = 0; // turnedAsAppears: the pairs drawn so, and the pictures that put the engine's pair right meanwhile
    long quickSwings = 0, quickSwingCorrected = 0; // quickSwing: the quick turns drawn so, and the pictures that put the engine's pair right meanwhile
    // Frames in which a pair of 2P in the 13th row, not over the column chosen for it turned its way, took the down button
    long downAloft = 0;
    // Pairs of 2P turned quickly by buttons sent for them, locked, of them where the AI chose, and of the others those
    // the round was lost with (the last pair locked)
    long quickLocks = 0, quickHits = 0, quickLost = 0;
    // Turns of 2P the round took up to realGameTiming().quickTurnLock frames after a quick turn of its pair (frames in which
    // the driver's engine takes no turn), and the pairs with such a turn
    long quickEarly = 0, quickEarlyPairs = 0;
    // The pieces in the 13th and 14th rows of 2P as each pair was begun, of the columns whose twelve rows the driver had as
    // the round: in the round or in the driver's field, of them otherwise in the driver's, and of those over columns it
    // was not sure of (Driver::unsureColumns)
    long hiddenCells = 0, hiddenWrong = 0, hiddenWrongUnsure = 0;
    // The ways of the AI to the placements it chose over cells of those rows not sure of (InputPlanner::planSure: sure,
    // steady, probing, seen, blind), and the pictures a cell not sure of explained (Driver::explained)
    long ways[5] = {}, explained = 0;
    // The pairs of 2P put where the AI chose whose placement Follower found, and of them those it found elsewhere (the
    // screen showing the twelve rows alike: a piece of the pair in the 13th or 14th row)
    long foundPairs = 0, foundAstray = 0;
    // timed: pictures drawn, followed, not followed (shown as the last followed was, an older one), taken for the frame after
    // the last followed (PlayPace::take), frames left out
    // between those followed; drives of the pad, of them with no picture (PlayPace::fill), times no picture came for
    // PlayPace::STALL_FRAMES frames; buttons sent that no frame of the round took
    long pictures = 0, followed = 0, twice = 0, back = 0, nextFrame = 0, missing = 0, drives = 0, fills = 0, stalls = 0, lost = 0;
    // timed: the taps of turns and of moves as the round took them, by the frames each was held ([0] 1 frame ... [3] 4 or
    // more), with the pair of 2P in play
    long taps[2][4] = {};
};

// The buttons a pair of 2P takes as it appears (driveRound): from the frame it appears in, those sent before the
// driver began it - for the pair before - until a frame takes buttons sent once it had begun it, after it appeared or
// before for that pair (begun early: the driver's last pair as it appears, by its number). A down button among them is
// the pair before's carried on to it (downAtSpawn). Told frame by frame: a shaky pad's frame may take buttons sent
// before those the frame before it took.
struct PairStart {
    int64_t begunAt = -1; // the frame of the clock the driver began its last pair in,
    int begunFor = -1;    // ... that pair's number (Driver::begunPair),
    int64_t firstAt = -1; // ... and the frame it first began that pair in (begun early, or as it appeared, and taken again from the screen)
    int64_t appearedAt = -1, firstBegunAt = -1; // the current pair's appearance and first start (a later restart keeps it)
    int appearedFor = -1;                       // ... its number
    bool leftOver = false;                      // the frame takes buttons sent before the pair that appeared last was begun
    bool counted = false;                       // ... the pair's down button counted (once for a pair)
    void begin(int64_t clock, int pair) {
        if (pair != begunFor) firstAt = clock;
        begunAt = clock, begunFor = pair;
    }
    // The pair numbered `pair` appears in the frame `clock`: true when the driver had begun it before (Driver::early).
    bool appear(int64_t clock, int pair) {
        leftOver = true, counted = false, appearedAt = clock, appearedFor = pair, firstBegunAt = -1;
        const bool early = begunFor == pair && firstAt < clock;
        if (early) firstBegunAt = firstAt;
        return early;
    }
    // A frame of the round takes the buttons sent in the frame `from` of the clock. (A start after the pair appeared counts
    // when it is of that pair: one of the next number is the driver's count gone wrong.)
    void take(int64_t from) {
        if (appearedFor < 0) return;
        if (firstBegunAt < 0 && begunFor == appearedFor && firstAt >= appearedAt) firstBegunAt = firstAt;
        leftOver = firstBegunAt < 0 || from < firstBegunAt;
    }
    // ... `buttons`: true when they are the pair before's down button (once for a pair).
    bool downCarried(uint8_t buttons) {
        if (!leftOver || counted || !(buttons & BTN_DOWN)) return false;
        counted = true;
        return true;
    }
};

// The pictures of a round reaching the reading and the buttons reaching the round in time, as on the real game (DriveScenario
// ::timed): times in frames, frame f of the round taking the pad as it begins, at `phase` + f frames of the clock past
// the frame the round begins in. The picture of frame f is shown `shown` after it begins (the time the capture gives, to
// the nearest frame its frame) and comes in `comes` after that; the thread of the capture reads it (`read`), and the
// thread of the play, woken by it, follows what came and drives the pad (`drive`) as play/realgame_win.h does: in the
// frame of the clock it drives in (PlayPace). A button set at a time reaches the frames of the round that begin `input`
// after it or later. Each time has a spread: up to that much more (shown: either way). Now and then a picture is left
// out (dropOneIn: 0.9% of the frames of the records of the real game), comes twice (twiceOneIn), comes after the one after
// it (backOneIn), none come for stallFor frames (every stallEvery frames), or the thread of the play is late by `slow`
// (slowOneIn). fill and filter: as play/realgame_win.h drives (PlayPace::fill, and the pictures of a frame not after the
// last one followed not followed) - both false as the mode was before them. takeSpread: each frame of the round takes the
// pad as it stood up to that much before the frame begins (never before the frame before took it): the game reading the
// pad at times of its own, the buttons still in the order they were set (inputSpread lets a button set later reach the
// round before one set sooner). drift: each frame of the round is that much of a frame longer than a frame of the clock
// (the real game's frames go round the clock's once in six minutes: 1 / 22500; a negative `comes`, the time the capture
// gives for a picture being later than the picture comes in, as on the real game).
struct TimedRun {
    bool on = false;
    double phase = -1; // (-1: from the seed, in [0, 1))
    double drift = 0;
    double shown = 0.55, shownSpread = 0.005;
    double comes = 0.1, comesSpread = 0.1;
    double read = 0.12, readSpread = 0.08;
    double drive = 0.04, driveSpread = 0.04;
    double input = 2.3, inputSpread = 0.1;
    int dropOneIn = 110, twiceOneIn = 0, backOneIn = 0, stallEvery = 0, stallFor = 0, slowOneIn = 0;
    double slow = 1.5;
    bool fill = true, filter = true;
    double takeSpread = 0;
    double sendAfter = -2; // PlayPace::sendAfter, in frames (-1: at once; -2: as PlayPace has it)
};
// (Driver::gate where the driver has one)
template <class D, class G> static void setGate(D& d, G&& g) {
    if constexpr (requires { d.gate = g; }) d.gate = g;
}
// The frame the pad is driven as when its buttons are set at `setAt`: as the pictures count it (PlayPace::frameSet, where
// the pace has it; never a frame before `last`, the one driven before), else the frame of the clock.
template <class P> static int64_t drivenFrame(const P& pace, int64_t setAt, int64_t last) {
    if constexpr (requires { pace.frameSet(setAt); }) return std::max(last, pace.frameSet(setAt) >= 0 ? pace.frameSet(setAt) : frameAt(setAt));
    else return frameAt(setAt);
}
// (PlayPace::behind where the pace has it)
template <class P> static bool behindNow(const P& pace, int64_t time, int64_t driven) {
    if constexpr (requires { pace.behind(time, driven); }) return pace.behind(time, driven);
    else return false;
}
// The pictures and the pad of one round so (driveRound): picture() as each frame of the round is drawn, run() to the
// beginning of the next one, taken() the buttons that frame takes.
class TimedPipe {
public:
    PlayPace pace;
    long pictures = 0, followed = 0, drives = 0, fills = 0, lost = 0; // (lost: buttons sent that no frame of the round took)
    TimedPipe(const TimedRun& how, uint64_t seed, Follower& f, Driver& d, int64_t start)
        : pace(how.fill), how(how), rng(seed, 21), follow(f), driver(d), start(start) {
        phase = how.phase >= 0 ? how.phase : double(rng.below(1000)) / 1000.0;
        if (how.sendAfter > -2) pace.sendAfter = how.sendAfter >= 0 ? time(how.sendAfter) : -1;
    }
    // The time (in frames of the clock) frame f of the round begins at.
    double begins(int f) const { return double(start) + phase + double(f) * (1.0 + how.drift); }
    // The reading of the picture of frame f of the round.
    void picture(const Reading& r, int f) {
        ++pictures;
        if (how.stallEvery && f > 0 && f % how.stallEvery < how.stallFor) return;
        if (how.dropOneIn && rng.below(uint64_t(how.dropOneIn)) == 0) return;
        const double shownAt = begins(f) + how.shown + (spread(2 * how.shownSpread) - how.shownSpread);
        Coming c{r, shownAt, shownAt + how.comes + spread(how.comesSpread)};
        // (out of their order: this one comes after the one after it, its time older)
        if (how.backOneIn && rng.below(uint64_t(how.backOneIn)) == 0) c.at += 1.3;
        add(c);
        if (how.twiceOneIn && rng.below(uint64_t(how.twiceOneIn)) == 0) c.at += 0.02, add(c);
    }
    // Everything that happens before frame `until` of the round begins; tick(now, corrected, buttons) after each drive
    // (corrected: Driver::corrected before it).
    template <class Tick> void run(int until, Tick&& tick) {
        const double end = begins(until);
        for (;;) {
            // the next of: a picture read on the thread of the capture, the thread of the play woken by one, the pad
            // driven with no picture (fill)
            double readAt = 1e18, wakeAt = 1e18, fillAt = 1e18;
            if (!coming.empty()) readAt = std::max(coming.front().at, captureFree) + how.read;
            if (!ready.empty()) wakeAt = std::max(ready.front().readAt, playFree);
            if (const int64_t due = pace.due(); due >= 0 && ready.empty()) fillAt = std::max(frames(due), playFree);
            const double next = std::min({readAt, wakeAt, fillAt});
            if (next >= end) break;
            if (next == readAt) {
                Coming c = coming.front();
                coming.pop_front();
                c.readAt = readAt + spread(how.readSpread);
                captureFree = c.readAt;
                ready.push_back(c);
                continue;
            }
            const bool woken = next == wakeAt;
            if (woken) {
                while (!ready.empty() && ready.front().readAt <= next) {
                    const Coming c = ready.front();
                    ready.pop_front();
                    const int64_t shown = time(c.shownAt), frame = pace.take(frameShown(shown), shown, time(c.readAt));
                    if (frame >= 0) follow.step(c.reading, frame), ++followed;
                    else if (!how.filter) follow.step(c.reading, frameShown(shown)), ++followed;
                }
            }
            double at = next + how.drive + spread(how.driveSpread);
            if (how.slowOneIn && rng.below(uint64_t(how.slowOneIn)) == 0) at += how.slow;
            const auto driveAt = [&](double setAt) {
                const int64_t now = drivenLast = drivenFrame(pace, time(setAt), drivenLast);
                const bool stalled = how.fill && pace.stalled(time(setAt));
                setGate(driver, [stalled](int64_t, uint8_t b) { return stalled ? uint8_t(0) : b; });
                const int corrected = driver.corrected;
                const uint8_t out = driver.tick(follow, now);
                check(driver.seenAsTracker(follow.tracker) && follow.seen[0].asTracker(follow.tracker.side[0]) && follow.seen[1].asTracker(follow.tracker.side[1]),
                      "the driver or Follower took other frames of a side from the events than the tracker has");
                ++drives;
                sent.push_back({setAt, setAt + how.input + spread(how.inputSpread), now, out, false});
                tick(now, corrected, out);
            };
            // (the picture before the one that came left out, the frame the round takes next not driven: PlayPace::behind)
            if (woken && behindNow(pace, time(at), drivenLast)) driveAt(at), ++fills, at += how.drive;
            if (woken) at = std::max(at, frames(pace.sendAt(time(at))));
            if (!woken) pace.filledAt(time(at)), ++fills;
            driveAt(at);
            playFree = at;
        }
    }
    // The buttons frame f of the round takes (those last sent that have reached it), and the frame of the clock they were
    // sent in (`from`, -1: none yet).
    uint8_t taken(int f, int64_t& from) {
        const double at = takenAt = std::max(takenAt, begins(f) - spread(how.takeSpread));
        size_t best = sent.size();
        for (size_t i = 0; i < sent.size(); ++i)
            if (sent[i].reaches <= at && (best == sent.size() || sent[i].at > sent[best].at)) best = i;
        if (best == sent.size()) return from = -1, 0;
        sent[best].taken = true;
        const Sent last = sent[best];
        // (those sent before it that have reached the round are taken by no frame now: lost when they were other
        //  buttons than those taken before)
        std::deque<Sent> kept;
        for (const Sent& s : sent)
            if (s.reaches > at || s.at >= last.at) kept.push_back(s);
            else lost += !s.taken && s.buttons != lastTaken;
        sent.swap(kept);
        lastTaken = last.buttons;
        from = last.now;
        return last.buttons;
    }

private:
    struct Coming {
        Reading reading;
        double shownAt, at;
        double readAt = 0;
    };
    struct Sent {
        double at, reaches;
        int64_t now;
        uint8_t buttons;
        bool taken;
    };
    const TimedRun how;
    Rng rng;
    Follower& follow;
    Driver& driver;
    int64_t start;
    double phase = 0;
    std::deque<Coming> coming, ready;
    std::deque<Sent> sent;
    double captureFree = 0, playFree = 0;
    int64_t drivenLast = -1; // (the frame the pad was last driven as)
    double takenAt = 0; // (the time the last frame of the round took the pad)
    uint8_t lastTaken = 0;
    double spread(double most) { return most > 0 ? most * double(rng.below(1000)) / 1000.0 : 0.0; }
    // (a picture among those coming, by the time it comes in)
    void add(const Coming& c) {
        auto at = coming.end();
        while (at != coming.begin() && std::prev(at)->at > c.at) --at;
        coming.insert(at, c);
    }
    // (frames of the clock to its times, and back)
    static int64_t time(double frames) { return int64_t(std::llround(frames * double(TIME_SECOND) / 60.0)); }
    static double frames(int64_t time) { return double(time) * 60.0 / double(TIME_SECOND); }
};

// How a round of this program is drawn, read and played (driveRound): its 2P played by the AI through the screen and a
// pad `lag` frames late (shaky: now and then a frame sooner or later). frames: at most so many frames of the round.
// notes, sentOut: the driver's notes, and the buttons it sent by the frame of the clock. given: the AI of the driver
// (X3 when none). keepLag: the driver keeps the lag it begins with. lit: the screen of 2P lit in that many frames of
// every 12. startLag: the lag the driver begins with (-1: the pad's). swapped: the pad turns the other way
// round from what the driver sends (as a real game whose buttons are the other way round). turnShownLate: a pair turned
// is drawn the way it was for that many frames more (as the real game shows a turn: seen in its record). later: the
// AI given to the driver in frame laterAt of the round. hidden: a pair turned is not drawn for that many frames (the
// real game's pair is not to be read while it turns: seen in its record, 9 frames for two turns). movedHidden: a pair
// moved to the side is not drawn for that many frames (the real game's pair, between two columns in the frame it moves,
// is not to be read then: 92 moves of 97 in three of its records). quietLanding: as draw. skipOneIn: in one frame of
// that many (at random) the driver is not called and the pad holds what it held (the thread of the play a frame late:
// 4.6% of the frames of a record of the real game, the next frame called twice). crowdedLate: a turn taken in the frame
// of a move, or up to three frames after another turn, is shown that many frames late, the pair drawn the way it was
// before the first of them (the real game in its eighth record: the way before such a turn still shown 5 or 6 frames
// after it in a fifth of the pictures of those frames). litAsAppears: one pair of 2P in three lit from 8 frames before it
// appears, for that many frames. garbageAsLit: that many pieces of garbage fall on 2P before each of those pairs (sent
// as the pair before is locked: the engine of the driver, which knows of no garbage, foresees the pair sooner).
// noiseStream: the stream of the random noise on the pictures (another stream, the same round read otherwise).
// coveredFrom: from that frame of the round on, a still block of yellow over columns 2 to 5 of 2P, from half a cell
// below the 9th row to half a cell above the 11th (on the real game the words of an all clear stood so over the field
// of 2P for more than 900 frames, read as pieces of a colour above the pieces at rest, in a clear reading). wordsFrom:
// from the first frame of the round from that one on in which columns 2 to 5 of 2P are lower than the 9th row, the
// words of an all clear over the field of 2P, behind its pieces, as the real game draws them (WORDS). kickShown: a turn
// that changes the column of the pair of 2P in its frame (pushed aside from a wall or a stack, a move with it) is drawn
// that many frames late, the pair in the column before and then in the column between, the way it was before (on the
// real game a pair turned so from its child up in the 12th row, a column beside it high, was shown in the column
// before, then in the column between, its child in the hidden 13th row: its records). liftShown: a turn that changes
// the row of the pair of 2P (a quick turn, a floor kick) is drawn that many frames late, the pair where and as it was
// (on the real game a quick turn in the 12th row showed its lifted child 6 frames after the engine had it).
// twiceOneIn: in one frame of that many (at random) the driver is called twice, with the same picture, and the pad
// holds what the second call gave (the thread of the play called twice in a frame of the clock, as the real game's
// pictures come: a tap given by the first call and not by the second was not taken by the real game).
// glitchAfterTurn: after one move of 2P in two that comes up to two frames after a turn, the pair drawn once as it was
// three frames before (on the real game a pair turned and then moved was shown after the move as it was three frames
// before, its column, row and way, and was not read again until it had locked), and then not at all for that many frames.
// litFirst: the first pair of 2P lit from 8 frames before it appears, for that many frames. loseAtGround: as a pair of
// 2P comes to rest on the ground, the pad takes in the frame after the buttons sent a frame later (one frame of them
// lost, as on a machine under load). pauseFor: pauseAfter frames after one pair of 2P in pauseEvery appeared, the round
// stops for that many frames, a light over columns 2 to 4 of 2P from the 10th row to the 12th (on the real game the
// round stopped so for 390 frames and for a minute, something bright that is no piece over the middle of the field, and
// the driver's engine, on in the meantime, had the pair put long before the game went on). pauseBefore: the round stops
// instead two frames before one pair of 2P in pauseEvery appears (the pairs numbered pauseEvery, twice that, ...), and
// as it goes on, the field of 2P is lit for pauseLit frames (nothing of it read). batchAtSpawn: the driver is not called
// in the frame whose picture first shows a new pair of 2P, and is called after the next picture is read (as the thread
// of the play on Windows, woken late, reads the pictures that came and then drives once). quickTurnLock: the round takes
// no turn for that many frames after a quick turn (Timing::quickTurnLock; -1: as the engine's). unsureWays: as
// Driver::unsureWays. hiddenGarbage: as each pair of 2P locks, a piece of garbage in the 13th row of each column of 2P
// twelve high (the screen does not show it), and Follower not sure of it, taking it for empty (a guess of
// Follower::withGarbage gone wrong: SideModel::unsure).
struct DriveScenario {
    int lag = 5;
    bool shaky = false;
    int frames = 2500;
    std::vector<std::pair<int64_t, std::string>>* notes = nullptr;
    std::vector<uint8_t>* sentOut = nullptr;
    int startLag = -1;
    bool swapped = false;
    int turnShownLate = 0;
    std::unique_ptr<ai::Agent> given = nullptr;
    bool keepLag = false;
    int lit = 0;
    std::unique_ptr<ai::Agent> later = nullptr;
    int laterAt = 0, hidden = 0, movedHidden = 0;
    bool quietLanding = false;
    int skipOneIn = 0, crowdedLate = 0, litAsAppears = 0, garbageAsLit = 0;
    uint64_t noiseStream = 7;
    int coveredFrom = -1, wordsFrom = -1, kickShown = 0, liftShown = 0, glitchAfterTurn = 0, twiceOneIn = 0, strayAfterLight = 0;
    int litFirst = 0;
    bool loseAtGround = false;
    int pauseFor = 0, pauseEvery = 4, pauseAfter = 20;
    bool pauseBefore = false;
    int pauseLit = 0;
    bool batchAtSpawn = false;
    int quickTurnLock = -1;
    bool unsureWays = true; // Driver::unsureWays
    bool hiddenGarbage = false;
    bool early = true; // Driver::early
    int misreadAfterSpawn = 0; // one pair of 2P in that many drawn a column aside, in the 13th row, in the picture after the driver began it
#if JURAIC_REALGAME_MEMORY
    bool memoryFields=false;
    bool memoryMotion=false;
    int nativeAfter=0;
#endif
    int hideAppearing = 0;     // the pairs of 2P not drawn as they appear, nor in that many frames after (the first picture shows them moved)
    // One pair of 2P in lateEvery appears that many frames later than the frames of the game tell (the wait for it that much
    // longer from two frames before it): the round takes the buttons meanwhile, and what they ask of the pair to come is done
    // as it appears (Rules::preInput).
    int lateSpawn = 0, lateEvery = 2;
    // The pair after one locked with a piece in the 13th row or above appears that many frames later (as lateSpawn; the
    // real game shows it five to nine frames after the frame the engine has).
    int lateAfterHigh = 0;
    // pauseFor: in the last so many frames of each stop the light is gone (the screen read clear, the round still standing
    // and taking no button: the real game took none for ten frames after its pictures were clear again).
    int pauseClear = 0;
    // litAsAppears: a pair lit as it appears that no picture has shown is not drawn for that many frames after the light,
    // and takes no down button meanwhile (above the screen, falling by itself: turned up into the 13th row on the real
    // game, both pieces out of sight).
    int unseenAloft = 0;
    TimedRun timed = {};       // on: the pictures and the pad in time (lag, shaky, skipOneIn, twiceOneIn, batchAtSpawn and loseAtGround not used)
    // Called after each frame of the clock: the frame, 2P of the round after it, the buttons it took (-1: the round stopped).
    std::function<void(int64_t, const Player&, int)> each = nullptr;
    // A pair of 2P that turns with its axis in the 11th row or above, its two pieces of two colours, is drawn in that
    // many pictures after the turn as one piece of the child's colour at the top of the column its child turns to, the
    // other piece above the screen: Tracker reads the pair upside down there (PairSeen::axisHidden), as it reads the
    // child of the real game on its way round near the top.
    int topSwing = 0;
    // A pair of 2P that moves or turns lying in the 13th row, one of its pieces over a column 11 high or less, is drawn
    // in that many pictures after it as one piece of its axis's colour in the upper half of the 12th row of that column,
    // the other piece above the screen: Tracker reads the pair there, its child up and hidden
    // (PairSeen::childHidden), as it reads a pair of the real game drawn so for a picture or two up there.
    int aloftOne = 0;
    // A pair of 2P that leaves the third column (no piece of it there in the 12th row or above any more), that column
    // 11 high or less, is drawn in that many pictures, from the fourth after it, as one piece of its axis's colour in
    // the 12th row of the third column, the other piece above the screen: as the mark the real game draws in that cell
    // is read now and then, a piece of a colour.
    int markRead = 0;
    // A pair of 2P that turns quickly is drawn in that many pictures after it as it was before, its child up, half a
    // cell below where its axis now is: as the real game draws the axis on its way up and the child round the side.
    int quickSwing = 0;
    // One pair of 2P in three that appears with no turn asked of it (its child up) is drawn in that many pictures from
    // the one it appears in with its child to the right, the cell there empty: as the light of an attack that crosses
    // the top of the field of the real game reads beside a pair of its colour.
    int turnedAsAppears = 0;
    // How much of the fields the screen of the round shows, in cells from their floor (0: as the layout of the tests
    // has it, a part of the 13th row shown; 12: as the real game, nothing of the 13th row).
    float shownRows = 0;
    // The game of the round counts no fall while a pair lies (the frame tables of this game), where the engine of the
    // mode counts it on as the real game does (Timing::fallOnGround): the game's pair half a cell above the engine's now
    // and then, after it lay on something.
    bool tableFall = false;
    int seat = 1; // the seat the driver plays: the round's 2P read as that side of the screen
    bool cancel = false; // the round and the driver with the cancels (Rules::cancel), as an AI of the ways over soonest plays
};
// Such a round from `seed`, counted into n.
static void driveRound(uint64_t seed, DriveCounts& n, DriveScenario how) {
    const Layout l = [&] {
        Layout made = sampleLayout();
        if (how.shownRows > 0)
            for (SideLayout& d : made.side) d.shownRows = how.shownRows;
        return made;
    }();
    // (the round's 2P read as the side of the seat played: for seat 0 the picture is read with the two sides of the table
    //  swapped, so that the pictures and what is read of them are the same whichever the seat)
    const int me = how.seat;
    Layout readAs = l;
    if (me == 0) std::swap(readAs.side[0], readAs.side[1]);
    Rules rules;
    rules.cancel = how.cancel;
    Round r;
    Timing roundTiming = DRAWN;
    roundTiming.fallOnGround = how.tableFall ? 0 : 1, roundTiming.queuedTurnBelow = 1; // (the round stands for the real game: realGameTiming)
    if (how.quickTurnLock >= 0) roundTiming.quickTurnLock = how.quickTurnLock;
    r.start(rules, seed, 2, roundTiming);
    Canvas canvas(1280, 720, l);
    Rng noise(seed, how.noiseStream), shake(seed, 9), skipper(seed, 11), glitcher(seed, 13), twicer(seed, 15);
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    const std::unique_ptr<ai::Agent> other = ai::makeAgent("x3", narrow);
    other->startRound(0, seed);
    Follower follow;
    Driver d;
    d.me = me;
    d.lag = how.startLag >= 0 ? how.startLag : how.lag, d.rules = rules, d.agent = how.given ? std::move(how.given) : ai::makeAgent("x3", narrow);
    d.notes = how.notes;
    d.takeLag = !how.keepLag;
    d.unsureWays = how.unsureWays;
    d.early = how.early;
#if JURAIC_REALGAME_MEMORY
    bool nativePaused=false;
    if(how.memoryMotion)d.gate=[&](int64_t,uint8_t b){return !nativePaused && (r.player[1].nextPair<how.nativeAfter ||
        d.begunPair()==r.player[1].moves+1)?b:uint8_t(0);};
#endif
    int64_t clock = 1000;
    // (timed: frame f of the round begins 1045 + phase + f frames of the clock on, the frames before the round from -45)
    TimedPipe pipe(how.timed, seed, follow, d, 1045);
    for (int f = 0; f < 45; ++f, ++clock) {
        draw(canvas, l, r, true, noise);
        if (how.timed.on) {
            pipe.picture(read(canvas.picture(), readAs), f - 45);
            pipe.run(f - 44, [&](int64_t, int, uint8_t out) { check(out == 0, "buttons before the round"); });
            continue;
        }
        follow.step(read(canvas.picture(), readAs), clock);
        check(d.tick(follow, clock) == 0, "buttons before the round");
    }
    std::vector<uint8_t> sent(size_t(how.frames) + 100, 0); // by the frame of the clock they were sent in
    const int64_t first = clock;
    ai::Observation o;
    int target = -1, played = 0; // (the engine of the Driver plays `lag` frames ahead of the round: the target of the pair it played last)
    int oldFor = 0, hideFor = 0, spawns = 0; // (spawns: pairs of 2P that have appeared in the round)
    int lastTurn = -100;                     // the frame of the round the pair of 2P last turned in
    PairStart ps; // the buttons the pair of 2P that appeared last takes as it appears
    uint8_t oldDir = 0;
    int alone = 0; // frames in a row the pair of 2P in the air took no button
    int litFor = 0; // litAsAppears: frames the light over 2P stays
    int strayPair = -1;        // strayAfterLight: the pair lit as it appeared, whose colour is drawn once after the light
    int64_t litEndedAt = -1;   // ... the frame of the clock the last light went in
    bool words = false;
    int correctedBefore = 0; // the driver's pictures put right before the words came
    int kickFor = 0;         // kickShown: pictures left that show the pair of 2P as before its turn that changed its column
    int8_t kickFrom = 0, kickTo = 0;
    uint8_t kickDir = 0;
    int64_t kickAt = -100;   // the frame of the clock of that turn
    bool kickPair = false;   // the pair in play has turned so
    int liftFor = 0;         // liftShown: pictures left that show the pair of 2P as before its turn that changed its row
    PairControl liftFrom{};
    int64_t liftAt = -100;
    bool liftPair = false;
    bool highPair = false; // the pair in play has been taken up into the 13th row
    bool quickPair = false; // ... turned quickly
    bool quickMissed = false; // the last pair of 2P locked was turned quickly and locked elsewhere than the AI chose
    int sinceQuick = -1;      // frames since the pair of 2P in play last turned quickly (-1: it has not)
    bool earlyPair = false;   // ... and it took a turn sooner after it than the driver's engine takes one
    int64_t garbageAt = -1, clearAt = -1, lockedAt = -1; // the frames of the clock garbage last fell on 2P, its last clear picture, its last lock
    bool beginning = false; // the pair in play has taken no button sent for it yet ...
    long unbegun = 0;       // ... in so many frames
    bool loseNext = false;  // loseAtGround: the next frame takes the buttons sent a frame later
    bool glitchNext = false, glitchDrawn = false; // glitchAfterTurn: the next picture shows the pair at glitchAt; this one does
    PairControl glitchAt{};
    std::deque<PairControl> recent; // the pair of 2P as each of the last frames began
    int turnedAt = -100;            // the frame of the round the pair of 2P last turned in
    int pauseLeft = 0, inPlay = 0;  // pauseFor: frames the round stays stopped; frames the pair of 2P has been in play
    int lateFor = -1;               // lateSpawn: the pair (as spawns numbers it once it has appeared) made to come later
    bool highLocked = false;        // lateAfterHigh: the pair of 2P locked last has a piece in the 13th row or above
    int sinceSpawn = 1000;          // turnedAsAppears: pictures since the pair of 2P appeared
    int quickFor = 0;               // quickSwing: pictures left that show the pair of 2P on its way round
    int64_t quickAt = -100;         // ... and the frame of the clock of the first of them
    int64_t turnedShownAt = -100;   // ... and the frame of the clock of the first picture that drew one turned
    int byFrameAtLock = 0;          // ... and Driver::begunByFrame then
    int swingFor = 0, swingX = 0;   // topSwing: pictures left that show the pair upside down in that column
    int64_t swingAt = -100;         // ... and the frame of the clock of the first of them
    int oneFor = 0, oneX = 0;     // aloftOne: pictures left that show one piece of the pair in the 12th row of that column
    int64_t oneAt = -100;          // ... and the frame of the clock of the first of them
    int markFor = 0, markWait = 0;  // markRead: pictures left that show a piece of the pair in the cell of the mark, after so many
    int64_t markAt = -100;          // ... and the frame of the clock of the first of them
    int aloftFor = 0;               // unseenAloft: frames left in which the pair of 2P takes no down button
    int64_t aloftEndedAt = -100;    // ... and the frame of the clock the last such pair took it again in, or was put
    bool pausedPair = false;        // ... the pair in play was in play as the round stopped,
    int pausedTarget = -1;          // ... and the placement the AI had chosen for it then
    bool pausedLying = false;       // ... where it lay as the round stopped
    std::vector<int> putAsChosen;   // by the number of each pair of 2P locked: its placement when the AI chose it, else -1
    int foundBefore = -1;           // Follower's last pair of 2P found
    // (timed: after each drive of the pad, in the frame of the clock `now` it was driven in)
    const auto driven = [&](int64_t now, int correctedNow, uint8_t) {
        if (now - kickAt <= 4) n.kickCorrected += d.corrected - correctedNow;
        if (now - liftAt <= 8) n.liftCorrected += d.corrected - correctedNow;
        if (d.corrected > correctedNow && follow.tracker.side[me].pairs + follow.tracker.side[me].unseen < d.begunPair()) ++n.staleCorrected;
        if (d.played != played) {
            played = d.played, target = -1, ps.begin(now, d.begunPair());
            const GameField &begun = d.begunField(), &game = r.player[1].field;
            for (int x = 0; x < W; ++x) {
                if (Follower::shown(begun).f.occupied().column(x) != Follower::shown(game).f.occupied().column(x)) continue;
                for (const bool row14 : {false, true}) {
                    const bool there = row14 ? game.row14[size_t(x)] != EMPTY : game.f.get(x, 12) != EMPTY;
                    const bool had = row14 ? begun.row14[size_t(x)] != EMPTY : begun.f.get(x, 12) != EMPTY;
                    if (!there && !had) continue;
                    n.hiddenCells += 1, n.hiddenWrong += there != had, n.hiddenWrongUnsure += there != had && (d.unsureColumns() >> x & 1);
                }
            }
        }
        if (d.target() >= 0) target = d.target();
    };
    uint8_t tapAs[2] = {0, 0}; // timed: the turn and the move the round took in the frame before, and the frames in a row
    int tapFor[2] = {0, 0};
    for (int f = 0; f < how.frames && r.state == RoundState::Playing; ++f, ++clock) {
        if (pauseLeft > 0) {
#if JURAIC_REALGAME_MEMORY
            if(how.memoryMotion){nativePaused=true;d.useMemoryPose({},true);}
#endif
            // (the round stopped: drawn as it stands, the light over it; the driver's clock goes on)
            draw(canvas, l, r, false, noise, how.quietLanding, words);
            const SideLayout& s = l.side[1];
            if (pauseLeft > how.pauseClear) canvas.fill(s.left + s.cellWidth, s.bottom - 12 * s.cellHeight, s.left + 4 * s.cellWidth, s.bottom - 9 * s.cellHeight, LIGHT);
            if (how.timed.on) {
                pipe.picture(read(canvas.picture(), readAs), f);
                pipe.run(f + 1, driven);
                int64_t ignored = 0;
                pipe.taken(f + 1, ignored);
            } else {
                follow.step(read(canvas.picture(), readAs), clock);
                sent[size_t(clock - first)] = d.tick(follow, clock);
                check(d.seenAsTracker(follow.tracker) && follow.seen[0].asTracker(follow.tracker.side[0]) && follow.seen[1].asTracker(follow.tracker.side[1]),
                      "the driver or Follower took other frames of a side from the events than the tracker has");
                if (d.played != played) played = d.played, target = -1, ps.begin(clock, d.begunPair());
                if (d.target() >= 0) target = d.target();
            }
            if (--pauseLeft == 0 && how.pauseLit) litFor = how.pauseLit;
            if (how.each) how.each(clock, r.player[1], -1);
            continue;
        }
#if JURAIC_REALGAME_MEMORY
        nativePaused=false;
#endif
        if (!words && how.wordsFrom >= 0 && f >= how.wordsFrom) {
            int h[W];
            r.player[1].field.heights(h);
            words = std::max({h[1], h[2], h[3], h[4]}) <= 8;
            correctedBefore = d.corrected;
        }
        const bool misread = how.misreadAfterSpawn && clock == ps.begunAt + 1 && ps.begunFor % how.misreadAfterSpawn == 0 && r.player[1].phase == Phase::Control;
        const bool appearing = how.hideAppearing && r.player[1].phase == Phase::Next && r.player[1].wait <= 1;
        bool turned = false;
        if (how.turnedAsAppears && r.player[1].phase == Phase::Control) {
            const PairControl& q = r.player[1].pair;
            turned = sinceSpawn < how.turnedAsAppears && spawns % 3 == 0 && q.dir == UP && q.x < W - 1 && r.player[1].field.f.get(q.x + 1, q.y) == EMPTY;
            if (turned && sinceSpawn == 0) ++n.turnedShown, turnedShownAt = clock;
            ++sinceSpawn;
        }
        if (oldFor > 0 || hideFor > 0 || kickFor > 0 || liftFor > 0 || glitchNext || misread || appearing || swingFor > 0 || oneFor > 0 || markFor > 0 || turned || quickFor > 0) {
            Round shown = r;
            if (turned) shown.player[1].pair.dir = RIGHT;
            if (quickFor > 0) {
                if (shown.player[1].phase == Phase::Control) {
                    PairControl& q = shown.player[1].pair;
                    q.dir = UP;
                    if (q.upper) q.upper = false;
                    else q.y = int8_t(q.y - 1), q.upper = true;
                }
                --quickFor;
            }
            if (appearing) shown.player[1].wait = 2;
            // (topSwing: the child on its way round near the top of the screen, drawn as the one piece Tracker reads as
            //  the pair upside down - its axis above the screen)
            if (swingFor > 0) {
                if (shown.player[1].phase == Phase::Control) {
                    PairControl& q = shown.player[1].pair;
                    q.x = int8_t(swingX), q.y = 12, q.upper = true, q.dir = DOWN;
                }
                --swingFor;
            }
            // (aloftOne, markRead: one piece of the axis's colour, the child above the screen)
            if (oneFor > 0) {
                if (shown.player[1].phase == Phase::Control) {
                    PairControl& q = shown.player[1].pair;
                    q.x = int8_t(oneX), q.y = 11, q.upper = true, q.dir = UP;
                }
                --oneFor;
            }
            if (markFor > 0 && markWait > 0) {
                --markWait;
            } else if (markFor > 0) {
                // (not while a piece of the pair is in that column in the 12th row or above: it covers the mark)
                PairControl& q = shown.player[1].pair;
                if (shown.player[1].phase == Phase::Control && !((q.x == DEATH_X && q.y >= DEATH_Y) || (q.childX() == DEATH_X && q.childY() >= DEATH_Y))) {
                    q.x = DEATH_X, q.y = DEATH_Y, q.upper = false, q.dir = UP;
                }
                --markFor;
            }
            if (misread) {
                PairControl& q = shown.player[1].pair;
                q.x = int8_t(q.x < W - 1 ? q.x + 1 : q.x - 1), q.y = 12, q.upper = false;
            }
            if (oldFor > 0) shown.player[1].pair.dir = oldDir, --oldFor;
            // (a pair turned so in the 12th row is read clear, its child in the hidden 13th row as it turns)
            const bool kickTop = (kickFor > 0 || liftFor > 0) && shown.player[1].phase == Phase::Control && shown.player[1].pair.y >= 11;
            if (liftFor > 0) {
                if (shown.player[1].phase == Phase::Control) {
                    PairControl& q = shown.player[1].pair;
                    q.x = liftFrom.x, q.y = liftFrom.y, q.upper = liftFrom.upper, q.dir = liftFrom.dir;
                }
                --liftFor;
            }
            if (kickFor > 0) {
                if (shown.player[1].phase == Phase::Control)
                    shown.player[1].pair.x = int8_t(kickFor == how.kickShown ? kickFrom : kickFrom + (kickTo > kickFrom ? 1 : -1)), shown.player[1].pair.dir = kickDir;
                --kickFor;
            }
            if (hideFor > 0 && shown.player[1].phase == Phase::Control) {
                if (!kickTop) shown.player[1].phase = Phase::Split;
                --hideFor;
            }
            if (glitchNext) {
                if (r.player[1].phase == Phase::Control) {
                    shown.player[1].phase = Phase::Control;
                    PairControl& q = shown.player[1].pair;
                    q.x = glitchAt.x, q.y = glitchAt.y, q.upper = glitchAt.upper, q.dir = glitchAt.dir;
                    ++n.glitches, hideFor = std::max(hideFor, how.glitchAfterTurn), glitchDrawn = true;
                }
                glitchNext = false;
            }
            draw(canvas, l, shown, false, noise, how.quietLanding, words);
        } else {
            draw(canvas, l, r, false, noise, how.quietLanding, words);
        }
        // (litAsAppears: one pair of 2P in three lit from 8 frames before it appears, for that many frames - on the real game
        //  the screen of 2P read nothing for 30 frames as a pair appeared)
        if (how.litAsAppears && r.player[1].phase == Phase::Next && r.player[1].wait == 8 && spawns % 3 == 2)
            litFor = how.strayAfterLight ? 1000 : how.litAsAppears, strayPair = r.player[1].nextPair;
        if (how.litFirst && spawns == 0 && r.player[1].phase == Phase::Next && r.player[1].wait == 8) litFor = how.litFirst;
        // (strayAfterLight: the light stays until that pair has locked)
        if (how.strayAfterLight && strayPair >= 0 && litFor > 1 && r.player[1].nextPair == strayPair + 1 && r.player[1].phase != Phase::Control) litFor = 1;
        if (f % 12 < how.lit || litFor > 0) {
            // (a light over the field of 2P: nothing of it is read in this picture)
            const SideLayout& s = l.side[1];
            canvas.fill(s.left, s.bottom - 2 * s.cellHeight, s.left + s.cellWidth, s.bottom - s.cellHeight, LIGHT);
            if (litFor > 0 && --litFor == 0) {
                litEndedAt = clock;
                // (unseenAloft: from the next picture on - a pair the screen has not shown, Tracker not having counted it)
                if (how.unseenAloft && r.player[1].phase == Phase::Control && follow.tracker.side[1].pairs + follow.tracker.side[1].unseen < spawns)
                    aloftFor = how.unseenAloft, hideFor = std::max(hideFor, how.unseenAloft), ++n.aloft;
            }
        }
        // (... and once it has gone, the pair unseen: a piece of its colour drawn once where pairs appear - 1 -, half a
        //  cell lower - 2 -, a cell lower - 3 - or in the column beside - 4 -, as a piece of a chain falling past, three
        //  frames or more after the light, the field read
        //  still for three frames, as the pair lands or before the window moves)
        const bool quiet = r.player[1].phase == Phase::Land || (r.player[1].phase == Phase::Next && r.player[1].wait > r.timing.nextSlide);
        if (how.strayAfterLight && strayPair >= 0 && litFor == 0 && litEndedAt >= 0 && clock - litEndedAt >= 3 && r.player[1].nextPair == strayPair + 1 && quiet &&
            clock - follow.tracker.side[me].changedAt >= 3 && follow.tracker.side[me].pairs + follow.tracker.side[me].unseen <= strayPair) {
            int h[W];
            r.player[1].field.heights(h);
            const int sx = how.strayAfterLight == 4 ? SPAWN_X + 1 : SPAWN_X;
            const float sy = how.strayAfterLight == 1 || how.strayAfterLight == 4 ? 12.f : how.strayAfterLight == 2 ? 11.5f : 11.f;
            if (h[sx] <= 10) piece(canvas, l, l.side[1], sx, sy, r.tsumo.pair(strayPair).axis), ++n.strays;
            strayPair = -1;
        }
        if (strayPair >= 0 && r.player[1].nextPair > strayPair + 1) strayPair = -1;
        if (how.coveredFrom >= 0 && f >= how.coveredFrom) {
            const SideLayout& s = l.side[1];
            canvas.fill(s.left + s.cellWidth, s.bottom - 10.75f * s.cellHeight, s.left + 5 * s.cellWidth, s.bottom - 8.25f * s.cellHeight, Rgb{240, 210, 60});
        }
        if (how.timed.on) pipe.picture(read(canvas.picture(), readAs), f), pipe.run(f + 1, driven);
        else follow.step(read(canvas.picture(), readAs), clock);
#if JURAIC_REALGAME_MEMORY
        // Production proof/freshness is tested separately. Here actual simulated fields exercise the
        // consumer and pad end to end, with every seventh sample absent to exercise image fallback.
        if(how.memoryFields && f%7!=0 && follow.useMemoryFields({r.player[0].field,r.player[1].field})){
            ++n.memoryUses;n.memoryBases+=follow.memoryField(1)!=nullptr;
        }
        if(how.memoryMotion && r.player[1].nextPair>=how.nativeAfter){
            const auto& actual=r.player[1];std::optional<MemoryControlPose14> sample;
            if(actual.phase==Phase::Control){MemoryControlPose14 p;p.frame=clock;p.nativeTick=uint32_t(f+1);
                p.pair=actual.nextPair;p.colors=actual.colors;p.at=actual.pair;sample=p;}
#if defined(JURAIC_MEMORY_ROUNDS_ONLY)
            n.nativeSupplied+=bool(sample);
#endif
            d.useMemoryPose(sample,true);
        }
#endif
        if (follow.tracker.side[me].clear) clearAt = clock;
        // (the pair seen as it is about to appear, or in play already when seen late)
        // (... or one that appeared and locked at once - on a full column - before a picture of it was read: the pair it
        //  is, seen once the round has gone on)
        if (follow.tracker.spawned[me]) {
            const int counted = follow.tracker.side[me].pairs, given = r.player[1].nextPair + (r.player[1].phase == Phase::Control ? 0 : 1);
            const bool lockedAtOnce = r.player[1].phase != Phase::Control && counted == r.player[1].nextPair && ps.appearedFor == counted && ps.appearedAt >= clock - 3;
            ++n.spawnsSeen, n.miscounted += counted != given && !lockedAtOnce;
        }
        if (const int k = follow.model[me].followed; k != foundBefore) {
            foundBefore = k;
            if (k >= 0 && k < int(putAsChosen.size()) && putAsChosen[size_t(k)] >= 0)
                n.foundPairs += 1, n.foundAstray += placementId(follow.model[me].placed) != putAsChosen[size_t(k)];
        }
        if (glitchDrawn) {
            const SideTrack& s1 = follow.tracker.side[me];
            n.glitchesRead += s1.pair.seen && s1.clear && s1.pair.at.x == glitchAt.x && s1.pair.at.y == glitchAt.y && s1.pair.at.dir == glitchAt.dir;
            glitchDrawn = false;
        }
        if (words) {
            n.wordsSeen += follow.tracker.spawned[me];
            if (r.player[1].phase == Phase::Control) ++n.wordsControl, n.wordsPairSeen += follow.tracker.side[me].pair.seen;
        }
        if (how.later && f == how.laterAt) d.replaceAgent(std::move(how.later)); // (another AI chosen on the screen of the mode)
        // (a frame the driver is not called in: the pad holds what it held)
        if (how.timed.on) {
        } else if ((how.skipOneIn && f > 0 && skipper.below(uint64_t(how.skipOneIn)) == 0) || (how.batchAtSpawn && f > 0 && follow.tracker.spawned[1])) {
            sent[size_t(clock - first)] = sent[size_t(clock - first - 1)];
        } else {
            const int correctedNow = d.corrected;
            sent[size_t(clock - first)] = d.tick(follow, clock);
            check(d.seenAsTracker(follow.tracker) && follow.seen[0].asTracker(follow.tracker.side[0]) && follow.seen[1].asTracker(follow.tracker.side[1]),
                  "the driver or Follower took other frames of a side from the events than the tracker has");
            if (how.twiceOneIn && twicer.below(uint64_t(how.twiceOneIn)) == 0) sent[size_t(clock - first)] = d.tick(follow, clock);
            check(d.seenAsTracker(follow.tracker) && follow.seen[0].asTracker(follow.tracker.side[0]) && follow.seen[1].asTracker(follow.tracker.side[1]),
                  "the driver or Follower took other frames of a side from the events than the tracker has");
            if (clock - kickAt <= 4) n.kickCorrected += d.corrected - correctedNow;
            if (how.topSwing && clock - swingAt <= how.topSwing + 3) n.swingCorrected += d.corrected - correctedNow;
            if (how.aloftOne && clock - oneAt <= how.aloftOne + 3) n.aloftOneCorrected += d.corrected - correctedNow;
            if (how.turnedAsAppears && clock - turnedShownAt <= how.turnedAsAppears + 3) n.turnedCorrected += d.corrected - correctedNow;
            if (how.quickSwing && clock - quickAt <= how.quickSwing + 3) n.quickSwingCorrected += d.corrected - correctedNow;
            if (how.markRead && clock - markAt <= how.markRead + 3) n.markCorrected += d.corrected - correctedNow;
            if (clock - liftAt <= 8) n.liftCorrected += d.corrected - correctedNow;
            if (d.corrected > correctedNow && follow.tracker.side[me].pairs + follow.tracker.side[me].unseen < d.begunPair()) ++n.staleCorrected;
        }
        if (!how.timed.on && d.played != played) {
            played = d.played, target = -1, ps.begin(clock, d.begunPair());
            const GameField &begun = d.begunField(), &game = r.player[1].field;
            for (int x = 0; x < W; ++x) {
                if (Follower::shown(begun).f.occupied().column(x) != Follower::shown(game).f.occupied().column(x)) continue;
                for (const bool row14 : {false, true}) {
                    const bool there = row14 ? game.row14[size_t(x)] != EMPTY : game.f.get(x, 12) != EMPTY;
                    const bool had = row14 ? begun.row14[size_t(x)] != EMPTY : begun.f.get(x, 12) != EMPTY;
                    if (!there && !had) continue;
                    n.hiddenCells += 1, n.hiddenWrong += there != had, n.hiddenWrongUnsure += there != had && (d.unsureColumns() >> x & 1);
                }
            }
        }
        if (d.target() >= 0) target = d.target();
        // The next frame of the round takes what was sent `lag` frames before it (a shaky pad: now and then a frame
        // sooner or later); timed, what last reached it.
        int64_t from = clock + 1 - how.lag;
        if (how.shaky && shake.below(8) == 0) from += shake.below(2) ? 1 : -1;
        if (loseNext) from += 1, loseNext = false;
        from = std::min(from, clock);
        uint8_t buttons[2];
        ai::observe(r, 0, o);
        buttons[0] = other->frame(o);
        buttons[1] = how.timed.on ? pipe.taken(f + 1, from) : from >= first ? sent[size_t(from - first)] : 0;
        if (how.timed.on && r.player[1].phase == Phase::Control) {
            // (the taps as the round took them: a turn, a move, by the frames each was held)
            static constexpr uint8_t KINDS[2] = {BTN_CW | BTN_CCW, BTN_LEFT | BTN_RIGHT};
            for (int k = 0; k < 2; ++k) {
                const uint8_t now = buttons[1] & KINDS[k];
                if (now != tapAs[k] && tapAs[k]) ++n.taps[k][std::min(3, tapFor[k] - 1)];
                tapFor[k] = now && now == tapAs[k] ? tapFor[k] + 1 : 1;
                tapAs[k] = now;
            }
        }
        if (how.swapped) buttons[1] = uint8_t((buttons[1] & ~(BTN_CW | BTN_CCW)) | (buttons[1] & BTN_CW ? BTN_CCW : 0) | (buttons[1] & BTN_CCW ? BTN_CW : 0));
        PlayerEvents e[2];
        // (the pair of 2P before this frame - as it appears, when it appears in this frame: a turn taken in its first
        //  frame and shown late is drawn the way it appeared, not the way of the pair put before it)
        const PairControl pairBefore = r.player[1].phase == Phase::Control ? r.player[1].pair : PairControl{};
        const uint8_t dirBefore = pairBefore.dir;
        const int8_t columnBefore = pairBefore.x;
        const bool groundedBefore = r.player[1].phase == Phase::Control && r.player[1].pair.grounded;
        const int idleBefore = alone; // (frames in a row the pair of 2P took no button, before this one)
        alone = r.player[1].phase == Phase::Control && buttons[1] == 0 ? alone + 1 : 0;
        n.firstIdle += spawns == 1 && r.player[1].phase == Phase::Control && buttons[1] == 0;
        const bool lyingSinceStop = pausedPair && pausedLying && r.player[1].pair.grounded && placementId(r.player[1].pair.placement()) == pausedTarget;
        const bool left = alone == 10 && !lyingSinceStop;
        n.leftAlone += left, n.leftLying += alone == 10 && lyingSinceStop;
        // (thirdAlike: the pair in play and the two after it are alike - the window of the next pairs showed the same two
        //  pairs before it came and after, and tells of it by no pair it shows)
        const auto alikePairs = [](Pair a, Pair b) { return a.axis == b.axis && a.child == b.child; };
        const bool thirdAlike = r.player[1].phase == Phase::Control && alikePairs(r.player[1].colors, r.tsumo.pair(r.player[1].nextPair)) &&
                                alikePairs(r.tsumo.pair(r.player[1].nextPair), r.tsumo.pair(r.player[1].nextPair + 1));
        if (left) n.aloneAlike += thirdAlike;
        if (left) n.aloneAt.push_back(clock), n.aloftAlone += !thirdAlike && (aloftFor > 0 || clock - aloftEndedAt <= 10);
        // (the down button taken by a pair in the 13th row that is not over the column chosen for it, turned its way -
        //  but after Driver::STRIP_MAX frames with no button, where the driver holds it back no longer)
        if (r.player[1].phase == Phase::Control && r.player[1].pair.y >= 12 && (buttons[1] & BTN_DOWN) && target >= 0 && idleBefore < 6 &&
            r.player[1].colors.axis != r.player[1].colors.child &&
            !(r.player[1].pair.x == int(placement(target).x) && r.player[1].pair.dir == placement(target).dir))
            ++n.downAloft;
        // (the down button taken in the two frames after a quick turn of the round)
        if (r.player[1].phase == Phase::Control && sinceQuick >= 0 && sinceQuick <= 1 && (buttons[1] & BTN_DOWN) && idleBefore < 6) ++n.downAfterQuick;
        n.control += r.player[1].phase == Phase::Control;
        // (unseenAloft: the pair out of sight takes no down button)
        if (aloftFor > 0) {
            if (r.player[1].phase == Phase::Control) buttons[1] = uint8_t(buttons[1] & ~BTN_DOWN), --aloftFor;
            else aloftFor = 0;
            if (aloftFor == 0) aloftEndedAt = clock;
        }
        r.step(buttons, e);
        if (how.each) how.each(clock, r.player[1], buttons[1]);
        if (how.topSwing && e[1].control.rotated && !e[1].spawned && r.player[1].phase == Phase::Control && r.player[1].pair.y >= 10 &&
            r.player[1].colors.axis != r.player[1].colors.child) {
            // (over a column low enough for the piece to be drawn in the 12th row)
            int h[W];
            r.player[1].field.heights(h);
            const int x = r.player[1].pair.childX();
            if (h[x] <= 10) swingFor = how.topSwing, swingX = x, swingAt = clock + 1, ++n.swings;
        }
        if ((how.aloftOne || how.markRead) && !e[1].spawned && r.player[1].phase == Phase::Control && r.player[1].colors.axis != r.player[1].colors.child) {
            int h[W];
            r.player[1].field.heights(h);
            const PairControl& p = r.player[1].pair;
            if (how.aloftOne && oneFor == 0 && (e[1].control.moved || e[1].control.rotated) && p.y >= 12 && (p.dir == LEFT || p.dir == RIGHT)) {
                const int x = h[p.x] <= 11 ? p.x : h[p.childX()] <= 11 ? p.childX() : -1;
                if (x >= 0) oneFor = how.aloftOne, oneX = x, oneAt = clock + 1, ++n.aloftOnes;
            }
            const auto atMark = [](const PairControl& q) { return (q.x == DEATH_X && q.y >= DEATH_Y) || (q.childX() == DEATH_X && q.childY() >= DEATH_Y); };
            if (how.markRead && markFor == 0 && atMark(pairBefore) && !atMark(p) && h[DEATH_X] <= 11) markFor = how.markRead, markWait = 3, markAt = clock + 4, ++n.marks;
        }
        if (e[1].locked && lateFor == spawns) n.lateLocks += target >= 0, n.lateHits += target >= 0 && placementId(r.player[1].pair.placement()) == target;
        if (e[1].locked && how.lateAfterHigh) highLocked = r.player[1].pair.y >= 12 || r.player[1].pair.childY() >= 12, byFrameAtLock = d.begunByFrame;
        if (how.turnShownLate && e[1].control.rotated && r.player[1].phase == Phase::Control) oldDir = dirBefore, oldFor = how.turnShownLate;
        if (how.crowdedLate && e[1].control.rotated && r.player[1].phase == Phase::Control) {
            if (r.player[1].pair.x != columnBefore || f - lastTurn <= 3) {
                if (oldFor == 0) oldDir = dirBefore;
                oldFor = how.crowdedLate;
            }
            lastTurn = f;
        }
        if (how.movedHidden && r.player[1].phase == Phase::Control && r.player[1].pair.x != columnBefore && !e[1].spawned) hideFor = std::max(hideFor, how.movedHidden);
        // (from the frame a pair appears in, until the frames take buttons the driver sent once it had begun that pair)
        if (e[1].spawned) ++spawns, n.early += ps.appear(clock, r.player[1].nextPair), n.appeared.push_back(clock), n.wordsSpawns += words;
        if (e[1].spawned && how.hideAppearing) hideFor = std::max(hideFor, how.hideAppearing);
        ps.take(from);
        if (e[1].spawned) beginning = true, unbegun = 0;
        if (beginning && ps.firstBegunAt >= 0 && from >= ps.firstBegunAt) beginning = false;
        if (beginning && !e[1].spawned && r.player[1].phase == Phase::Control) n.mostUnbegun = std::max(n.mostUnbegun, ++unbegun), ++n.unbegunFrames;
        if (e[1].garbageFell) garbageAt = clock;
        if (how.loseAtGround && r.player[1].phase == Phase::Control && r.player[1].pair.grounded && !groundedBefore) loseNext = true;
        // (a turn taken from buttons the driver sent for the pair in play, not from those sent before it was begun)
        if (how.kickShown && e[1].control.rotated && dirBefore == UP && !ps.leftOver && !e[1].spawned && r.player[1].phase == Phase::Control && r.player[1].pair.x != columnBefore)
            ++n.kicks, n.kickMoves += std::abs(r.player[1].pair.x - columnBefore) > 1, kickFrom = columnBefore, kickTo = r.player[1].pair.x, kickDir = dirBefore, kickFor = how.kickShown, kickAt = clock, kickPair = true;
        const long downsBefore = n.downAtSpawn;
        if (ps.downCarried(buttons[1])) ++n.downAtSpawn;
        n.downAlike += thirdAlike && n.downAtSpawn != downsBefore;
        if (how.hidden && e[1].control.rotated && r.player[1].phase == Phase::Control) hideFor = how.hidden;
        // (a pair the AI found no placement for - the field full - is not counted)
        if (e[1].locked && target >= 0) {
            const bool hit = placementId(r.player[1].pair.placement()) == target;
            n.locks += 1, n.hits += hit;
            if (!hit) n.missAt.push_back(clock);
            n.garbageMisses += !hit && garbageAt > lockedAt, n.unseenGarbageMisses += !hit && garbageAt > lockedAt && clearAt <= garbageAt;
        }
        if (e[1].locked) putAsChosen.push_back(target >= 0 && placementId(r.player[1].pair.placement()) == target ? target : -1);
        if (e[1].locked && target < 0) ++n.untargeted;
        if (e[1].locked && target >= 0 && kickPair) n.kickLocks += 1, n.kickHits += placementId(r.player[1].pair.placement()) == target;
        if (how.liftShown && e[1].control.rotated && !ps.leftOver && !e[1].spawned && r.player[1].phase == Phase::Control &&
            (r.player[1].pair.y != pairBefore.y || r.player[1].pair.upper != pairBefore.upper))
            ++n.lifts, liftFrom = pairBefore, liftFor = how.liftShown, liftAt = clock, liftPair = true;
        if (e[1].locked && target >= 0 && liftPair) n.liftLocks += 1, n.liftHits += placementId(r.player[1].pair.placement()) == target;
        if (!ps.leftOver && !e[1].spawned && (e[1].control.quickTurned || (e[1].control.rotated && r.player[1].pair.y >= 12))) highPair = true;
        recent.push_back(pairBefore);
        if (recent.size() > 3) recent.pop_front();
        if (e[1].spawned) recent.clear();
        turnedAt = e[1].control.rotated ? f : turnedAt;
        if (how.glitchAfterTurn && e[1].control.moved && f - turnedAt <= 2 && !ps.leftOver && !e[1].spawned && r.player[1].phase == Phase::Control && recent.size() == 3 &&
            glitcher.below(2) == 0)
            glitchAt = recent.front(), glitchNext = true;
        if (!ps.leftOver && !e[1].spawned && e[1].control.quickTurned) quickPair = true;
        // (a quick turn of the round that put the child below an axis that stayed: Timing::queuedTurnBelow)
        if (e[1].control.quickTurned && r.player[1].pair.dir == DOWN && r.player[1].pair.y == pairBefore.y) ++n.quickBelow;
        n.quickTurns += e[1].control.quickTurned;
        if (e[1].spawned) sinceQuick = -1;
        else if (sinceQuick >= 0 && ++sinceQuick <= realGameTiming().quickTurnLock && e[1].control.rotated) ++n.quickEarly, earlyPair = true;
        if (!ps.leftOver && !e[1].spawned && e[1].control.quickTurned) sinceQuick = 0;
        if (e[1].locked) n.quickEarlyPairs += earlyPair, earlyPair = false, sinceQuick = -1;
        if (e[1].locked && quickPair && target >= 0) n.quickLocks += 1, n.quickHits += placementId(r.player[1].pair.placement()) == target;
        if (e[1].locked) quickMissed = quickPair && target >= 0 && placementId(r.player[1].pair.placement()) != target;
        if (e[1].locked) quickPair = false;
        if (e[1].locked) n.highPairs += highPair, highPair = false;
        if (e[1].locked) kickPair = false, kickFor = 0, liftPair = false, liftFor = 0, beginning = false, lockedAt = clock;
        if (how.garbageAsLit && e[1].locked && spawns % 3 == 2) r.player[1].incoming.confirmed += how.garbageAsLit;
        if (how.hiddenGarbage && e[1].locked && follow.model[1].known) {
            int h[W];
            r.player[1].field.heights(h);
            for (int x = 0; x < W; ++x)
                if (h[x] == 12 && x != SPAWN_X && (Follower::twelveHigh(follow.model[1].core.field) >> x & 1) && follow.model[1].core.field.f.get(x, 12) == EMPTY)
                    r.player[1].field.f.set(x, 12, GARBAGE), follow.model[1].unsure |= uint8_t(1u << x);
        }
        if (e[1].locked && pausedPair)
            n.pausedLocks += pausedTarget >= 0, n.pausedHits += pausedTarget >= 0 && placementId(r.player[1].pair.placement()) == pausedTarget, pausedPair = false;
        if (e[1].spawned) inPlay = 0, sinceSpawn = 0;
        if (how.quickSwing && e[1].control.quickTurned && !e[1].spawned && r.player[1].phase == Phase::Control) quickFor = how.quickSwing, quickAt = clock + 1, ++n.quickSwings;
        if (e[1].locked) quickFor = 0;
        if (how.pauseFor && !how.pauseBefore && r.player[1].phase == Phase::Control && ++inPlay == how.pauseAfter && spawns % how.pauseEvery == 1)
            pauseLeft = how.pauseFor, ++n.pauses, pausedPair = true, pausedTarget = target,
            pausedLying = target >= 0 && r.player[1].pair.grounded && placementId(r.player[1].pair.placement()) == target;
        if (how.pauseFor && how.pauseBefore && r.player[1].phase == Phase::Next && r.player[1].wait == 2 && (spawns + 1) % how.pauseEvery == 0)
            pauseLeft = how.pauseFor, ++n.pauses;
        // (lateSpawn: once for the pair, numbered spawns + 1 as it appears)
        if (how.lateSpawn && r.player[1].phase == Phase::Next && r.player[1].wait == 2 && spawns > 0 && (spawns + 1) % how.lateEvery == 0 && lateFor != spawns + 1)
            r.player[1].wait += how.lateSpawn, lateFor = spawns + 1, ++n.lateSpawns;
        if (how.lateAfterHigh && highLocked && r.player[1].phase == Phase::Next && r.player[1].wait == 2 && lateFor != spawns + 1)
            r.player[1].wait += how.lateAfterHigh, lateFor = spawns + 1, ++n.lateSpawns, highLocked = false, n.earlyAfterHigh += d.begunByFrame - byFrameAtLock;
    }
    n.corrected += d.corrected;
#if JURAIC_REALGAME_MEMORY
    n.nativeSamples+=d.memoryPoseSamples;n.nativeCorrections+=d.memoryPoseCorrections;
#if defined(JURAIC_MEMORY_ROUNDS_ONLY)
    n.nativeRecoveries+=d.nativeRecoveries;
#endif
#endif
    n.walledHeld += d.walledHeld;
    n.quickLost += quickMissed && r.state != RoundState::Playing && r.state != RoundState::Won1;
    if (const auto* placing = dynamic_cast<const ai::PlacementAgent*>(d.agent.get())) {
        n.rerouted += placing->rerouted, n.steered += placing->steered;
        const ai::InputPlanner& w = placing->ways();
        n.ways[0] += w.sureWays, n.ways[1] += w.steadyWays, n.ways[2] += w.probingWays, n.ways[3] += w.seenWays, n.ways[4] += w.blindWays;
    }
    n.explained += d.explained;
    if (words) n.wordsCorrected += d.corrected - correctedBefore;
    n.lagRounds += 1, n.lagRight += d.measuredLag() == how.lag;
    n.lagTaken += d.lag == how.lag, n.turnsFound += d.turnsSwapped;
    if (how.sentOut) *how.sentOut = sent;
    if (how.timed.on) {
        n.pictures += pipe.pictures, n.followed += pipe.followed, n.drives += pipe.drives, n.fills += pipe.fills, n.lost += pipe.lost;
        n.twice += pipe.pace.twice, n.back += pipe.pace.back, n.nextFrame += pipe.pace.next, n.missing += pipe.pace.missing, n.stalls += pipe.pace.stalls;
    }
}

// Rounds played through the screen and a pad in time (TimedRun), the AI of the mode (Driver::prepare): pictures twice,
// out of their order, left out, none for a while, the thread of the play late, the pad taken a frame sooner or later,
// turns that change the column shown late, the round stopped: no pair is left to fall by itself, and pairs go where the AI
// chose. (A pair in hand as the round stopped is taken up where it was then, Driver::watchStop: let go as put, one in the
// 13th row over a column twelve high, out of sight, was left to lock by itself after 24 of 1153 stops, 11 of them beside
// its column or turned otherwise.) (Printed as they came to be: TIMEDROUNDS=1.)
static void testTimedRounds() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    const auto prepared = [&](bool cancel) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        if (cancel)
            if (auto* placing = dynamic_cast<ai::PlacementAgent*>(a.get())) placing->fastestWays = true, placing->exFlip = true, placing->ahead = 12, placing->fastestWaits = true;
        return a;
    };
    struct Case {
        const char* name;
        TimedRun timed;
        int kickShown = 0, pauseFor = 0;
        // (no picture for a while: a pair that appears meanwhile cannot be begun from the screen, and falls by itself -
        //  1; longer than PlayPace::STALL_FRAMES, the pad holds nothing then - 2)
        int stopping = 0;
        // (the pairs where the AI chose, in hundredths at least: a pad taken a frame sooner or later puts a tap or a frame
        //  of one elsewhere now and then - 59 of 65 so, as through a shaky pad of testTapsHeld)
        int most = 95;
        size_t rounds = 2;
        bool cancel = false;
        int pauseClear = 0; // (as DriveScenario)
    };
    TimedRun twice, back, missing, stopped, gone, slow, shaky, base;
    base.on = true;
    twice = base, twice.twiceOneIn = 10, twice.shownSpread = 0.3;
    back = base, back.backOneIn = 15;
    missing = base, missing.dropOneIn = 8;
    stopped = base, stopped.stallEvery = 600, stopped.stallFor = 25;
    gone = base, gone.stallEvery = 900, gone.stallFor = 90;
    slow = base, slow.slowOneIn = 20, slow.slow = 1.5;
    shaky = base, shaky.input = 1.3, shaky.takeSpread = 2.0, shaky.inputSpread = 0;
    const Case cases[] = {{"pictures twice", twice},  {"out of their order", back}, {"one in eight left out", missing}, {"none for 25 frames", stopped, 0, 0, 1},
                          {"the play late", slow},    {"a pad a frame sooner or later", shaky, 0, 0, 0, 85}, {"kicks shown late", base, 2}, {"the round stopped", base, 0, 120, 0, 98, 64},
                          {"the round stopped, with the cancels", base, 0, 120, 0, 98, 8, true},
                          {"the round stopped, clear before it goes on", base, 0, 120, 0, 98, 16, false, 10},
                          {"none for long", gone, 0, 0, 2}};
    std::string stops;
    for (const Case& c : cases) {
        DriveCounts n;
        for (const DriveCounts& one : playedApart<DriveCounts>(seedsFrom(131, c.rounds), [&](uint64_t seed, DriveCounts& counts) {
                 driveRound(seed, counts, {.lag = 5, .startLag = 6, .given = prepared(c.cancel), .hidden = 2, .movedHidden = 1, .quietLanding = true,
                                           .kickShown = c.kickShown, .pauseFor = c.pauseFor, .pauseClear = c.pauseClear, .timed = c.timed, .cancel = c.cancel});
             })) {
            n.hits += one.hits, n.locks += one.locks, n.leftAlone += one.leftAlone, n.leftLying += one.leftLying, n.pauses += one.pauses, n.stalls += one.stalls;
            n.corrected += one.corrected, n.twice += one.twice, n.back += one.back, n.nextFrame += one.nextFrame, n.missing += one.missing, n.fills += one.fills, n.lost += one.lost;
        }
        if (std::getenv("TIMEDROUNDS"))
            std::printf("TIMED %s: %ld of %ld where chosen, left %ld (lying %ld in %ld stops), put right %ld, twice %ld back %ld next %ld missing %ld fills %ld stalls %ld lost %ld\n", c.name, n.hits, n.locks,
                        n.leftAlone, n.leftLying, n.pauses, n.corrected, n.twice, n.back, n.nextFrame, n.missing, n.fills, n.stalls, n.lost);
        if (c.stopping == 2) {
            check(n.stalls > 0, std::string("in time, ") + c.name + ": the pad is not let go");
            continue;
        }
        check(n.stalls == 0, std::string("in time, ") + c.name + ": the pad let go");
        check(c.stopping || n.leftAlone == 0, std::string("in time, ") + c.name + ": pairs of 2P left to fall by themselves " + std::to_string(n.leftAlone) + " times");
        if (c.pauseClear) {
            // (the game takes no button for ten frames after its pictures are clear: a pair out of sight then, what was sent
            //  for it lost, no picture tells of - the pairs after it go where the AI chose)
            stops += ", " + std::to_string(n.pauses) + " clear before the game went on: " + std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose";
            check(n.locks >= 40 && n.hits * 100 >= n.locks * c.most, std::string("in time, ") + c.name + ": pairs where the AI chose " + std::to_string(n.hits) + " of " + std::to_string(n.locks));
            continue;
        }
        if (c.pauseFor) {
            stops += (stops.empty() ? "" : ", ") + std::to_string(n.pauses) + (c.cancel ? " with the cancels" : " stops");
            check(n.pauses >= (c.cancel ? 20 : 200) && n.leftLying == 0,
                  std::string("in time, ") + c.name + ": " + std::to_string(n.leftLying) + " pairs lying where the AI chose left to lock by themselves after " + std::to_string(n.pauses) + " stops");
        }
        check(n.locks >= 40 && n.hits * 100 >= n.locks * c.most, std::string("in time, ") + c.name + ": pairs where the AI chose " + std::to_string(n.hits) + " of " + std::to_string(n.locks));
    }
    std::cout << "rounds in time: pictures twice, out of order, left out, the play late, the pad shaky, kicks, a stop - none left alone; no picture for long, the pad let go (" << stops << ")\n";
}

// Rounds in time, pairs begun early that appear a frame sooner than the engine foresaw and turn or move at once (not
// drawn then): until Tracker sees such a pair appear, its pair in play is the one before, at rest where it was put. No
// picture puts the engine's pair right so (put right so, the engine had the pair where the one before lies, its target
// column, and it went down a column short with nothing but the down button pressed).
static void testPutRightOfThePairInHand() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    TimedRun base;
    base.on = true;
    DriveCounts n;
    for (const uint64_t seed : {129, 149}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .timed = base});
    }
    check(n.staleCorrected == 0 && n.leftAlone == 0, "in time, pictures of the pair before put the engine's pair right " + std::to_string(n.staleCorrected) + " times (" +
                                                         std::to_string(n.corrected) + " put right, " + std::to_string(n.leftAlone) + " left alone)");
    std::cout << "rounds in time: no picture of the pair before puts the engine's pair right (" << n.corrected << " put right, " << n.hits << " of " << n.locks
              << " where the AI chose)\n";
}

// An agent that chooses the first placement it may, and notes how many frames before its pair appears it chose (the
// wait of its own side then: 1 = in the frame the pair appears). It chooses `ahead` frames before, as the game's AI.
struct EarlyAgent : ai::PlacementAgent {
    std::vector<int>* waits;
    explicit EarlyAgent(std::vector<int>* noted) : waits(noted) { ahead = 12; }
    ~EarlyAgent() override { finish(); }
    int choose(const ai::Observation& o, Pair, unsigned legal) override {
        waits->push_back(o.self().wait);
        for (int id = 0; id < PLACEMENTS; ++id)
            if (legal >> id & 1) return id;
        return 0;
    }
};

// X3 that counts its choices.
struct CountedX3 : ai::X3Agent {
    std::atomic<int>* chosen;
    CountedX3(const ai::Params& p, std::atomic<int>* count) : ai::X3Agent(p), chosen(count) {}
    int choose(const ai::Observation& o, Pair pair, unsigned legal) override {
        ++*chosen;
        return ai::X3Agent::choose(o, pair, legal);
    }
};

static void testDriver() {
    DriveCounts exact, shaky;
    for (int lag = 1; lag <= 3; ++lag) driveRound(60 + uint64_t(lag), exact, {.lag = lag});
    check(exact.lagRight == exact.lagRounds, "the lag measured is not the lag of the pad");
    check(exact.locks >= 60 && exact.hits == exact.locks && exact.corrected == 0,
          "through a pad that is late as said, a pair is not brought where the AI chose (" + std::to_string(exact.hits) + " of " + std::to_string(exact.locks) +
              ") or found elsewhere than the engine had it (" + std::to_string(exact.corrected) + ")");
    for (int k = 0; k < 3; ++k) driveRound(70 + uint64_t(k), shaky, {.lag = 2, .shaky = true});
    check(shaky.locks >= 60 && shaky.corrected > 0 && shaky.hits * 10 >= shaky.locks * 9,
          "through a shaky pad, pairs are not put right: " + std::to_string(shaky.hits) + " of " + std::to_string(shaky.locks) + " where the AI chose, " +
              std::to_string(shaky.corrected) + " found elsewhere");
    // The lag the driver begins with is not the pad's: it takes the lag it measures.
    DriveCounts learnt;
    for (const int padLag : {4, 6}) driveRound(80 + uint64_t(padLag), learnt, {.lag = padLag, .startLag = 2});
    // The lag begun with a frame more than the pad's (as on the real game: 6 for 5): the pictures show the pair a frame
    // ahead of the engine, which takes the lag from the pictures that show it in another column, and puts no pair
    // elsewhere for it (116 times in these rounds when each such picture was put right; the heights and the turns of the
    // rounds drawn here would tell of the lag too, but those of the real game do not, and are not taken).
    DriveCounts over;
    for (int k = 0; k < 2; ++k) driveRound(84 + uint64_t(k), over, {.lag = 5, .startLag = 6});
    check(over.lagTaken == 2 && over.corrected <= 10 && over.hits * 10 >= over.locks * 9,
          "beginning with a lag a frame more than the pad's, pairs are put elsewhere for it (" + std::to_string(over.corrected) + " times), or the lag is not taken (" +
              std::to_string(over.lagTaken) + " of 2 rounds), or pairs are not brought where the AI chose (" + std::to_string(over.hits) + " of " + std::to_string(over.locks) + ")");
    // A turn shown two frames late (as the real game shows it): pictures of the pair the way it was are no pair elsewhere.
    DriveCounts late;
    for (int k = 0; k < 2; ++k) driveRound(96 + uint64_t(k), late, {.lag = 5, .turnShownLate = 2});
    check(late.turnsFound == 0 && late.corrected <= 10 && late.hits * 10 >= late.locks * 9,
          "with turns shown two frames late, pairs are put elsewhere (" + std::to_string(late.corrected) + " times), the turns are taken the other way round (" +
              std::to_string(late.turnsFound) + "), or pairs are not brought where the AI chose (" + std::to_string(late.hits) + " of " + std::to_string(late.locks) + ")");
    // The AI chooses before its pair appears, as in a match of this program (the pair is not kept waiting for its choice,
    // which takes a while on a machine under load): after its pair is locked the engine goes on, and the AI is shown
    // when the next pair comes.
    {
        std::vector<int> waits;
        DriveCounts n;
        std::vector<std::pair<int64_t, std::string>> notes;
        driveRound(101, n, {.lag = 5, .frames = 1500, .notes = &notes, .given = std::make_unique<EarlyAgent>(&waits)});
        int before = 0;
        for (const int wait : waits) before += wait > 1;
        check(waits.size() >= 10 && before * 10 >= int(waits.size()) * 8,
              "the AI chooses as its pair appears, not before (" + std::to_string(before) + " of " + std::to_string(waits.size()) + " choices before)");
        // (begun with the lag of the pad, nothing is to be taken from the pictures: a pair at another height alone - the
        //  real game and the engine a frame apart in when a fall begins - tells nothing of the lag)
        int taken = 0;
        for (const auto& [at, line] : notes) taken += line.find("lag taken from the pictures") != std::string::npos;
        check(taken == 0, "begun with the lag of the pad, another lag is taken from the pictures (" + std::to_string(taken) + " times)");
    }
    // The engine a little ahead of the game, the lag kept 2 frames less than the pad's (on the real game it is 4 to 6
    // frames, the driver's one of them): the pictures show the pair where the engine had it 2 frames before. Each of
    // them put right, the buttons in flight were played again for the wrong frames and the pair sent to and fro - 125
    // times in 27 pairs, a pair 92 frames against 64 (on the real game a pair took 80 frames, 57 for a player). A
    // pair where the engine has it a frame or two before or after is put nowhere else. (A light over the field of 2P in 4
    // frames of 12.) The frames a pair is in play are set against each other: the frames of the round besides - chains,
    // garbage, the round over sooner when 2P loses - are as the choices of the two AIs make them (with the pictures
    // drawn otherwise, 2P lost the round of the lag right at its 1736th frame, nothing chained: 52 frames a pair against
    // 73 with the engine ahead, 19 frames in play for each).
    {
        DriveCounts right, ahead;
        driveRound(106, right, {.lag = 5, .keepLag = true, .lit = 4});
        driveRound(106, ahead, {.lag = 5, .startLag = 3, .keepLag = true, .lit = 4});
        const double perRight = double(right.control) / double(std::max(1L, right.locks)), perAhead = double(ahead.control) / double(std::max(1L, ahead.locks));
        check(right.locks >= 20 && ahead.locks >= 20 && perAhead <= perRight * 1.15 && ahead.corrected <= 10 && ahead.hits * 10 >= ahead.locks * 9,
              "with the engine ahead of the game, a pair is in play " + std::to_string(perAhead) + " frames, with the lag right " + std::to_string(perRight) + ", put elsewhere " +
                  std::to_string(ahead.corrected) + " times, brought where the AI chose " + std::to_string(ahead.hits) + " of " + std::to_string(ahead.locks));
    }
    // The AI or its level changed on the screen of the mode while the AI plays (it plays from the moment the window of
    // the real game is read: changed after that, the level the AI began with went on playing - seen on the real game,
    // the record of a match said level 1 for 36 chosen): the new AI plays from the next pair on.
    {
        ai::Params narrow;
        narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
        std::atomic<int> before{0}, after{0};
        DriveCounts n;
        // (4000 frames: 2P's chains, however long, leave the AI given later pairs to choose)
        driveRound(107, n, {.lag = 5, .frames = 4000, .given = std::make_unique<CountedX3>(narrow, &before), .later = std::make_unique<CountedX3>(narrow, &after), .laterAt = 1200});
        check(before > 0 && after >= 10 && n.hits * 10 >= n.locks * 9,
              "the AI given while the AI plays does not play (" + std::to_string(after.load()) + " choices; the one before " + std::to_string(before.load()) +
                  "), or pairs are not brought where the AI chose (" + std::to_string(n.hits) + " of " + std::to_string(n.locks) + ")");
    }
    // A pair not to be read while it turns (as on the real game: 9 frames for two turns, a move sent with them): the
    // first picture that shows it moved may come long after the move was taken, which is no measure of the lag (its
    // record: 12 frames measured for 5 or 6, the lag taken 11, the pair put right 40 times). A move is measured only from
    // a picture that follows one of the pair not moved.
    {
        DriveCounts n;
        std::vector<std::pair<int64_t, std::string>> notes;
        for (int k = 0; k < 2; ++k) driveRound(108 + uint64_t(k), n, {.lag = 5, .notes = &notes, .hidden = 8});
        int off = 0, measured = 0;
        for (const auto& [at, line] : notes)
            if (line.rfind("lag measured: ", 0) == 0) ++measured, off += std::abs(std::atoi(line.c_str() + 14) - 5) > 1;
        check(measured >= 10 && off == 0 && n.lagTaken == 2 && n.hits * 10 >= n.locks * 9,
              "with the pair not to be read as it turns, " + std::to_string(off) + " lags of " + std::to_string(measured) + " measured far from the pad's, the lag kept in " +
                  std::to_string(n.lagTaken) + " rounds of 2, " + std::to_string(n.hits) + " pairs of " + std::to_string(n.locks) + " brought where the AI chose");
    }
    // A machine under load, all of it at once: a pad now and then a frame early or late, turns shown two frames late, the
    // lag begun a frame more than the pad's. (Eight rounds: a picture put right a frame sooner or later changes the
    // round that follows, and two rounds went from 86% to 85% for that alone; over 36 rounds the pairs where the AI
    // chose were 91.3% either way.)
    DriveCounts heavy;
    for (int k = 0; k < 8; ++k) driveRound(98 + uint64_t(k), heavy, {.lag = 5, .shaky = true, .startLag = 6, .turnShownLate = 2});
    check(heavy.turnsFound == 0 && heavy.hits * 100 >= heavy.locks * 85,
          "on a machine under load the turns are taken the other way round (" + std::to_string(heavy.turnsFound) + "), or pairs are not brought where the AI chose (" +
              std::to_string(heavy.hits) + " of " + std::to_string(heavy.locks) + ")");
    check(learnt.turnsFound == 0, "a pair found elsewhere through a lag not yet taken is taken for turns the other way round (" + std::to_string(learnt.turnsFound) + " of 2 rounds)");
    check(learnt.lagTaken == 2 && learnt.locks >= 40 && learnt.hits * 10 >= learnt.locks * 9,
          "beginning with a lag of 2 through a pad 4 or 6 frames late, the driver does not take the lag measured (" + std::to_string(learnt.lagTaken) + " of 2 rounds) or does not bring the pairs where the AI chose (" +
              std::to_string(learnt.hits) + " of " + std::to_string(learnt.locks) + ")");
    // The pad turns the other way round from what the driver sends: it finds so from the screen and sends the other button.
    DriveCounts swapped;
    for (int k = 0; k < 2; ++k) driveRound(90 + uint64_t(k), swapped, {.lag = 3, .swapped = true});
    check(swapped.turnsFound == 2 && swapped.locks >= 40 && swapped.hits * 10 >= swapped.locks * 9,
          "through a pad that turns the other way round, the driver does not find so (" + std::to_string(swapped.turnsFound) + " of 2 rounds) or does not bring the pairs where the AI chose (" +
              std::to_string(swapped.hits) + " of " + std::to_string(swapped.locks) + ")");
    check(exact.turnsFound == 0 && shaky.turnsFound == 0, "through a pad that turns as sent, the driver takes it to turn the other way round");
    // The real game as its six records showed it, each picture of the pair of 2P set against the engine given the
    // buttons of the record: a button taken 4 frames after it is sent (3 to 6 in the records, the same through a round),
    // the pair not to be read in the frame it moves to the side and in the two after a turn (the height shown at once),
    // the two turns the other way round from what is sent, a pair come to rest shown still where it lies until the next
    // pair; the driver begins with a lag of 6 (with these, 96 to 99% of the pictures of a record are where the engine has
    // the pair).
    DriveCounts real;
    for (int k = 0; k < 2; ++k) driveRound(112 + uint64_t(k), real, {.lag = 4, .startLag = 6, .swapped = true, .hidden = 2, .movedHidden = 1, .quietLanding = true});
    check(real.turnsFound == 2 && real.lagTaken == 2 && real.locks >= 40 && real.hits * 10 >= real.locks * 9,
          "through a pad as the real game: the turns the other way round found in " + std::to_string(real.turnsFound) + " rounds of 2, the lag of 4 taken in " +
              std::to_string(real.lagTaken) + ", pairs brought where the AI chose " + std::to_string(real.hits) + " of " + std::to_string(real.locks) + ", put right " +
              std::to_string(real.corrected) + " times");
    // The down button held for a pair the engine has locked goes no further than that pair: a pair that appears takes
    // none of it (on the real game it reached 22 pairs of 39 in a record, held until the next pair was seen, and a pair
    // that had fallen by it in its first frames found no way to its placement behind a high column: four pairs went
    // down where they appeared).
    check(real.downAtSpawn == 0, "through a pad as the real game, " + std::to_string(real.downAtSpawn) + " pairs of " + std::to_string(real.locks) + " took the down button as they appeared");
    // The thread of the play a frame late now and then (4.6% of the frames of a record of the real game, the next frame
    // called twice): the button the AI chose for a frame the driver was not called in is not lost. (Lost, the engine went
    // on without it as the game did, nothing was put right, and the pair went down a column short of its placement: five
    // pairs of 45 in that record, the one move of their way chosen for such a frame.)
    DriveCounts skipped;
    for (int k = 0; k < 2; ++k) driveRound(112 + uint64_t(k), skipped, {.lag = 5, .startLag = 6, .swapped = true, .hidden = 2, .movedHidden = 1, .quietLanding = true,
                                                                        .skipOneIn = 20});
    check(skipped.locks >= 40 && skipped.hits * 100 >= skipped.locks * 98,
          "with the driver not called in one frame of 20, pairs brought where the AI chose " + std::to_string(skipped.hits) + " of " + std::to_string(skipped.locks));
    // A turn taken with a move, or just after another turn, shown up to 6 frames late (the real game's eighth record):
    // a picture of the pair the way it was before is no pair turned otherwise. (Put right for it, the turns in flight were
    // made again: five pairs of 89 in that record, each to go down in the sixth column with its child below, went down with
    // the child on the left.)
    DriveCounts crowded;
    for (int k = 0; k < 2; ++k)
        driveRound(112 + uint64_t(k), crowded, {.lag = 5, .startLag = 6, .swapped = true, .hidden = 2, .movedHidden = 1, .quietLanding = true, .skipOneIn = 20,
                                                .crowdedLate = 6});
    check(crowded.locks >= 40 && crowded.hits * 100 >= crowded.locks * 98 && crowded.corrected * 4 <= crowded.locks,
          "with turns shown 6 frames late after a move or a turn, pairs brought where the AI chose " + std::to_string(crowded.hits) + " of " + std::to_string(crowded.locks) +
              ", put right " + std::to_string(crowded.corrected) + " times");
    std::cout << "the AI playing 2P through the screen and a pad: late as said, " << exact.hits << " pairs of " << exact.locks
              << " where it chose and none found elsewhere, the lag measured as it was; shaky, " << shaky.corrected << " pictures found a pair elsewhere and " << shaky.hits << " of "
              << shaky.locks << " went where it chose\n";
}

// An agent that looks at its own side alone: of the placements it may, the lowest, the first of them from a place told
// by its pair and the pairs it has put. It chooses alike whichever its seat.
struct OwnSideAgent : ai::PlacementAgent {
    ~OwnSideAgent() override { finish(); }
    int choose(const ai::Observation& o, Pair pair, unsigned legal) override {
        int h[W];
        o.self().field.heights(h);
        const int from = (pair.axis * 5 + pair.child + o.self().moves) % PLACEMENTS;
        int best = -1, bestHeight = 99;
        for (int k = 0; k < PLACEMENTS; ++k) {
            const int id = (from + k) % PLACEMENTS;
            if (!(legal >> id & 1)) continue;
            const Placement p = placement(id);
            const int height = std::max(h[p.x], h[p.childX()]);
            if (height < bestHeight) best = id, bestHeight = height;
        }
        return best < 0 ? 0 : best;
    }
};

// The driver plays either seat alike: the same rounds, their 2P read as the side of the seat played, through a pad as
// the real game, on a machine under load, and with the screen lit as pairs appear. With an AI that looks at its own side
// alone, everything is the same: the pairs where it chose, the pictures put right, the lag and the turns taken. X3 may
// choose otherwise in one seat than in the other from the same things shown (the game moves the two seats in a frame one
// after the other: in these rounds, all it was shown and all it pressed the same up to its 17th pair, its choice was
// another, and the rounds then last for other numbers of pairs), and each seat plays as well: as many pairs not where it
// chose within 2, none left to fall by itself, none taking the down button as it appears.
static void testDriverEitherSeat() {
    const auto scenario = [](int seat, int kind, bool own) {
        DriveScenario s;
        s.seat = seat;
        if (own) s.given = std::make_unique<OwnSideAgent>();
        if (kind == 0) s.lag = 4, s.startLag = 6, s.swapped = true, s.hidden = 2, s.movedHidden = 1, s.quietLanding = true;
        if (kind == 1) s.lag = 5, s.shaky = true, s.startLag = 6, s.turnShownLate = 2;
        if (kind == 2) s.lag = 5, s.litAsAppears = 30, s.garbageAsLit = 6;
        return s;
    };
    const auto text = [](const DriveCounts& c) {
        return std::to_string(c.hits) + " of " + std::to_string(c.locks) + " where the AI chose, " + std::to_string(c.corrected) + " put right, " +
               std::to_string(c.leftAlone) + " left alone, " + std::to_string(c.downAtSpawn) + " down as they appeared, lag kept " + std::to_string(c.lagTaken) +
               ", turns found " + std::to_string(c.turnsFound);
    };
    long ownLocks = 0, x3Hits[2]{}, x3Locks[2]{};
    for (int own = 1; own >= 0; --own)
        for (int kind = 0; kind < 3; ++kind) {
            DriveCounts n[2];
            for (int seat = 0; seat < 2; ++seat)
                for (int k = 0; k < 2; ++k) driveRound(112 + uint64_t(k), n[seat], scenario(seat, kind, own != 0));
            const std::string what = std::string(own ? "an AI of its own side alone" : "X3") + ", rounds of kind " + std::to_string(kind) + ": 1P " + text(n[0]) + "; 2P " + text(n[1]);
            for (int seat = 0; seat < 2; ++seat) check(n[seat].leftAlone == 0 && n[seat].downAtSpawn == 0, "a pair left alone or taken down as it appeared (" + what + ")");
            if (own) {
                const bool same = n[0].locks == n[1].locks && n[0].hits == n[1].hits && n[0].corrected == n[1].corrected && n[0].lagTaken == n[1].lagTaken &&
                                  n[0].turnsFound == n[1].turnsFound && n[0].spawnsSeen == n[1].spawnsSeen && n[0].miscounted == n[1].miscounted;
                check(same && n[0].locks >= 20, "the driver plays 1P otherwise than 2P (" + what + ")");
                ownLocks += n[0].locks;
            } else {
                check(std::abs((n[0].locks - n[0].hits) - (n[1].locks - n[1].hits)) <= 2 && n[0].locks >= 30 && n[1].locks >= 30 && n[0].hits * 100 >= n[0].locks * 85 && n[1].hits * 100 >= n[1].locks * 85,
                      "the driver plays 1P less well than 2P (" + what + ")");
                for (int seat = 0; seat < 2; ++seat) x3Hits[seat] += n[seat].hits, x3Locks[seat] += n[seat].locks;
            }
        }
    std::cout << "either seat through the screen and a pad: an AI of its own side alone the same in " << ownLocks << " pairs of each seat; X3 " << x3Hits[0] << " of "
              << x3Locks[0] << " where it chose as 1P, " << x3Hits[1] << " of " << x3Locks[1] << " as 2P, none left alone\n";
}

// On a machine under load the real game's frames take the buttons of the frame before or after now and then (its
// twelfth record: 79% of the pictures where the engine had the pair, 93 to 98% in the records before), and a tap of
// one frame is then lost or runs into the next one; the driver does not always see it in time (a turn shown late, or
// the engine's pair locked before the picture shows it otherwise). The AI of the mode (Driver::prepare) presses each
// tap two frames and lets go two (PlacementAgent::tapHold), and the driver takes turns that far apart as one run.
static void testTapsHeld() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    const auto prepared = [&] {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        return a;
    };
    // (a pad as the real game - the turns the other way round, a turn and a move not to be read -, a frame sooner or
    //  later in one frame of 8: 83.7% where the AI chose with taps of a frame, over 3 x 6 rounds; 92.1% with taps of two)
    DriveCounts shaken;
    for (int k = 0; k < 2; ++k)
        driveRound(112 + uint64_t(k), shaken, {.lag = 5, .shaky = true, .startLag = 6, .swapped = true, .given = prepared(), .hidden = 2, .movedHidden = 1,
                                               .quietLanding = true});
    check(shaken.locks >= 40 && shaken.hits * 100 >= shaken.locks * 88,
          "through a pad as the real game under load, pairs of the mode's AI brought where it chose " + std::to_string(shaken.hits) + " of " + std::to_string(shaken.locks));
    // (no pair is left to fall by itself: a pair the engine has put, the screen not yet showing it so, is held down
    //  until the screen shows it lying or the next pair is foreseen - whether or not the screen's pair is followed)
    check(shaken.leftAlone == 0, "through a pad as the real game under load, pairs of 2P left to fall by themselves " + std::to_string(shaken.leftAlone) + " times");
    // (turns with a move or after another shown 6 frames late, the way of the turns known as the mode knows it: taps of two
    //  frames space the turns 4 to 5 frames apart, which the driver took for no run - put right, they were turned again:
    //  11 pairs of 361 elsewhere in 10 rounds, none when taken as one run)
    DriveCounts crowded;
    for (const uint64_t seed : {300, 302})
        driveRound(seed, crowded, {.lag = 5, .startLag = 6, .given = prepared(), .hidden = 2, .movedHidden = 1, .quietLanding = true, .skipOneIn = 20, .crowdedLate = 6});
    check(crowded.locks >= 40 && crowded.hits * 100 >= crowded.locks * 98,
          "with turns shown 6 frames late, pairs of the mode's AI brought where it chose " + std::to_string(crowded.hits) + " of " + std::to_string(crowded.locks) +
              ", put right " + std::to_string(crowded.corrected) + " times");
    check(dynamic_cast<ai::PlacementAgent&>(*prepared()).tapHold == 2, "the AI of the mode taps a frame each");
    std::cout << "the AI of the mode holds its taps: under load " << shaken.hits << " of " << shaken.locks << " where it chose, with turns shown late " << crowded.hits
              << " of " << crowded.locks << "\n";
}

// Pairs begun unseen one after the other (a light of 120 frames over the screen of 2P as one pair in three appears): each
// of them is of the colours learnt, and the engine puts it into its field. (The engine took the colours as a pair was
// begun from the screen only: from the third pair begun unseen in a row on it put pairs of no colour, its field lower
// than the game's, and a pair locked on a column the engine had lower than it was - 2 pairs of 58 elsewhere than the AI
// chose; with them, 65 to 74 pairs in these rounds drawn otherwise, one of them elsewhere at most.)
static void testUnseenPairsInARow() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts lit;
    for (int k = 0; k < 2; ++k) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(120 + uint64_t(k), lit, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .litAsAppears = 120});
    }
    check(lit.locks >= 50 && (lit.locks - lit.hits) * 100 <= lit.locks * 2 && lit.leftAlone == 0,
          "with pairs begun unseen one after the other, pairs brought where the AI chose " + std::to_string(lit.hits) + " of " + std::to_string(lit.locks) + ", left alone " +
              std::to_string(lit.leftAlone));
    std::cout << "pairs begun unseen one after the other: " << lit.hits << " of " << lit.locks << " where the AI chose\n";
}

// Pairs begun unseen with garbage falling before them (a light of 30 or 50 frames over the screen of 2P as one pair in
// three appears, 6 pieces of garbage before each of them): the engine knows of no garbage, and the game's pair lies on a
// field higher than the engine's. It goes down by itself until it is turned and moved where it goes, and can still be
// moved as it lies. (Held down from the first frame, 8 pairs of 85 in these rounds lay down before their last move; not
// held down, 3 or 4 of 78 or 79 in rounds drawn otherwise.) A pair begun unseen after garbage the screen showed come to
// rest is planned on the field the screen showed: begun on the engine's field, which knows of no garbage, the last pair
// of a round was planned over a column the garbage had made twelve high and locked where it appeared (2 or 3 such pairs in the rounds drawn otherwise). The garbage that fell on a column twelve
// high went into its 13th row, which the screen does not show: the pairs are begun with it as far as the screen tells
// (Follower::withGarbage), and with the 13th and 14th rows the AI is shown (Driver::shareHidden). (Begun with the
// engine's 13th and 14th rows, 30 of 47 pieces there were otherwise than in the rounds; Follower had 14 otherwise, 11 of
// them garbage.)
// The ways of the AI over cells of the 13th and 14th rows not sure of, and the pictures they explained.
static std::string unsureWays(const DriveCounts& c) {
    return "ways over cells not sure of: " + std::to_string(c.ways[0]) + " sure, " + std::to_string(c.ways[1]) + " steady, " + std::to_string(c.ways[2]) + " probing, " +
           std::to_string(c.ways[3]) + " seen, " + std::to_string(c.ways[4]) + " blind; " + std::to_string(c.explained) + " pictures explained";
}

static void testUnseenPairsUnderGarbage() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const int light : {30, 50})
        for (int k = 0; k < 2; ++k) {
            std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(120 + uint64_t(k), n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true,
                                              .litAsAppears = light, .garbageAsLit = 6});
        }
    const auto counts = [](const DriveCounts& c) {
        return std::to_string(c.hits) + " of " + std::to_string(c.locks) + " where the AI chose (" + std::to_string(c.garbageMisses) + " elsewhere after garbage, " +
               std::to_string(c.unseenGarbageMisses) + " of them after garbage the screen did not show), left alone " + std::to_string(c.leftAlone) + ", the 13th and 14th rows " +
               std::to_string(c.hiddenWrong) + " pieces of " + std::to_string(c.hiddenCells) + " otherwise (" + std::to_string(c.hiddenWrongUnsure) + " of them not sure), " +
               unsureWays(c);
    };
    // (planned on the engine's field, 3 of 78 pairs went elsewhere)
    check(n.locks >= 60 && (n.locks - n.hits) * 100 <= n.locks * 4 && n.leftAlone == 0, "with garbage before pairs begun unseen, " + counts(n));
    check(n.hiddenWrong * 4 <= n.hiddenCells, "with garbage before pairs begun unseen, the 13th and 14th rows: " + counts(n));
    std::cout << "garbage before pairs begun unseen: " << counts(n) << "\n";
}

// The screen of 2P not to be read as a pair appears (a light over it, 30 frames: the real game in its thirteenth record,
// third round). The driver begins no pair the screen has not shown, and the engine, which foresees the pair, stops two
// frames before it (it may come later: garbage the engine does not know of falls first) - so the pair fell by itself
// until the screen showed it, seen late. Once the window has moved on (the pair has come) and the time the engine
// foresaw has gone by with the screen not read, the driver begins the pair it foresees, of the colours learnt; the
// screen puts it right when it shows it.
static void testPairsLitAsTheyAppear() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts lit;
    for (int k = 0; k < 2; ++k) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(120 + uint64_t(k), lit, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .litAsAppears = 30});
    }
    check(lit.locks >= 40 && lit.leftAlone == 0,
          "with the screen of 2P lit as a pair appears, pairs of 2P left to fall by themselves " + std::to_string(lit.leftAlone) + " times (" + std::to_string(lit.locks) + " pairs)");
    check(lit.hits * 100 >= lit.locks * 90, "with the screen of 2P lit as a pair appears, pairs brought where the AI chose " + std::to_string(lit.hits) + " of " + std::to_string(lit.locks));
    // A pair the screen never showed - put while the light was over it - is counted all the same: the window moved on
    // twice with no pair seen between. (Not counted, every pair after it had the number of the one before - the colours
    // learnt from its own window by the same count, but the other side's numbers and what it borrows from them not.)
    check(lit.spawnsSeen >= 30 && lit.miscounted == 0,
          "with the screen of 2P lit as a pair appears, " + std::to_string(lit.miscounted) + " pairs of " + std::to_string(lit.spawnsSeen) + " seen are counted otherwise than the round gave them");
    // Garbage falls on 2P before each of the pairs lit, which the engine does not know of: it foresees the pair sooner
    // than it comes. A pair begun unseen is begun as it appears, after the window of the next pairs moved on (begun at
    // the frame foreseen, the engine ran it down by itself to where it locks while the game's pair was in the air).
    DriveCounts fallen;
    std::vector<std::pair<int64_t, std::string>> notes;
    for (int k = 0; k < 2; ++k) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(120 + uint64_t(k), fallen, {.lag = 5, .notes = &notes, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true,
                                               .litAsAppears = 30, .garbageAsLit = 6});
    }
    int unseen = 0, off = 0;
    const std::string begun = "begun unseen: the screen not showing it, the engine had it appear in frame ";
    for (const auto& [at, line] : notes) {
        const size_t i = line.find(begun);
        if (i == std::string::npos) continue;
        const int64_t foreseen = std::atoll(line.c_str() + i + begun.size());
        int64_t nearest = 1 << 30;
        for (const int64_t frame : fallen.appeared) nearest = std::min(nearest, std::abs(frame - foreseen));
        ++unseen, off += nearest > Driver::BLIND_SLACK;
    }
    check(unseen >= 5 && off == 0, "with garbage falling on 2P before a pair its screen is lit for, " + std::to_string(off) + " pairs of " + std::to_string(unseen) +
                                       " begun unseen are begun more than " + std::to_string(Driver::BLIND_SLACK) + " frames from where they appeared");
    // ... and none is left alone: the engine, which knows of no garbage, puts a pair begun unseen in a few frames where
    // the game's garbage has made a column higher, the game's pair still in the air. It is held down as any pair the
    // engine has put, until a clear picture shows nothing above the pieces at rest (let go, it fell by itself: once in 31
    // pairs of these rounds). The button goes no further than that pair (held on to the frame the engine foresaw the
    // next pair, it reached the next pair as it appeared 11 times in 44 pairs).
    check(fallen.leftAlone == 0, "with garbage falling on 2P before a pair its screen is lit for, pairs of 2P left to fall by themselves " + std::to_string(fallen.leftAlone) +
                                     " times (" + std::to_string(fallen.locks) + " pairs)");
    check(lit.downAtSpawn == 0 && fallen.downAtSpawn == 0, "with the screen of 2P lit as a pair appears, pairs that took the down button as they appeared: " +
                                                               std::to_string(lit.downAtSpawn) + ", with garbage before it " + std::to_string(fallen.downAtSpawn));
    // (no pair waits longer for its first button than one begun unseen: 6 frames at most here)
    check(lit.mostUnbegun <= 10 && fallen.mostUnbegun <= 10, "with the screen of 2P lit as a pair appears, a pair in play waited " + std::to_string(lit.mostUnbegun) +
                                                                 " frames for a button sent for it, with garbage before it " + std::to_string(fallen.mostUnbegun));
    check(fallen.miscounted == 0, "with garbage falling on 2P before a pair its screen is lit for, " + std::to_string(fallen.miscounted) + " pairs of " +
                                      std::to_string(fallen.spawnsSeen) + " seen are counted otherwise than the round gave them");
    std::cout << "the screen of 2P lit as a pair appears: no pair left alone, " << lit.hits << " of " << lit.locks << " where the AI chose, " << lit.spawnsSeen
              << " pairs seen counted as the round gave them; with garbage before it, " << unseen << " pairs begun unseen as they appeared, none left alone; "
              << lit.mostUnbegun << " and " << fallen.mostUnbegun << " frames at most before a button sent for a pair reached it\n";
}

// The first pair of a round lit as it appears is begun unseen as the pairs after it are, once the round has begun (the
// first pair of 1P seen) or the window has moved on. (Begun only once the screen showed it, under a light of 80 frames
// it fell by itself for 76 frames; in these rounds its frames in play with no button were 224 and 4 were left alone.)
static void testFirstPairLit() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n, plain;
    for (const int light : {80, 40, 0})
        for (const uint64_t seed : {120, 121}) {
            std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, light ? n : plain, {.lag = 5, .frames = 600, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true,
                                                  .litFirst = light});
        }
    const auto counts = [](const DriveCounts& c) {
        return std::to_string(c.firstIdle) + " frames of the first pairs in play took no button, " + std::to_string(c.leftAlone) + " pairs left alone, " +
               std::to_string(c.mostUnbegun) + " frames at most before a button sent for a pair reached it; " + std::to_string(c.hits) + " of " +
               std::to_string(c.locks) + " where the AI chose (" + std::to_string(c.untargeted) + " with none chosen)";
    };
    // (a pair begun unseen takes its first button BLIND_AFTER and the lag after it appeared: 7 frames at most here)
    check(n.leftAlone == 0 && n.firstIdle <= plain.firstIdle + 4 * 10 && n.mostUnbegun <= 10 && n.untargeted == 0 && plain.untargeted == 0 &&
              n.hits * 100 >= n.locks * 90,
          "the first pair lit as it appears: " + counts(n) + "; not lit, " + counts(plain));
    std::cout << "the first pair lit as it appears: " << counts(n) << "; not lit, " << counts(plain) << "\n";
}

// An unread window may be a missing picture rather than the next pair. The release must expire while the field is
// still unread, without losing the instruction to hold the current pair down.
static void testWindowReleaseBounded() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 5}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    Driver d;
    std::vector<int> waits;
    d.agent = std::make_unique<EarlyAgent>(&waits);
    d.lag = 5, d.takeLag = false;
    int64_t at = 50000;
    for (int k = 0; k < 40; ++k, ++at) f.step(empty, at), d.tick(f, at);
    Reading first = empty;
    first.side[1].next[0] = {1, 2}, first.side[1].next[1] = {3, 3};
    first.side[1].point[SPAWN_X][23] = 5;
    f.step(first, at), d.tick(f, at), ++at;
    check(d.played == 1 && d.playing(), "the pair for the missing-window test was not begun");
    Reading hidden = first;
    hidden.side[1].unsure = 1;
    // (the picture of the other side goes on changing: with both standing still the game itself would be taken as stopped)
    for (int k = 0; k < 100 && d.playing(); ++k, ++at) hidden.side[0].unsure = k / 2 % 2, f.step(hidden, at), d.tick(f, at);
    hidden.side[0].unsure = 0;
    check(!d.playing(), "the engine did not lock the pair for the missing-window test");
    hidden.side[1].nextRead[0] = hidden.side[1].nextRead[1] = false;
    for (int k = 0; k < f.tracker.timing.nextSlide + 4; ++k, ++at) {
        hidden.side[0].unsure = k / 2 % 2;
        f.step(hidden, at);
        const uint8_t b = d.tick(f, at);
        check(b == (k < f.tracker.timing.nextSlide ? 0 : BTN_DOWN),
              "a missing window does not give a bounded release at frame " + std::to_string(k));
    }
    std::cout << "an unread window releases briefly, then holds the pair again when no lock was confirmed\n";
}

// A pair of one colour is put right for a picture: which piece is its axis no picture tells, and it is put where the
// picture shows its two pieces the way the engine has it. (Put right the other way round, the way to a placement with
// the child up had two turns more: on the real game a pair of one colour to go to the sixth column was turned at the
// wall and went down in the fifth.)
static void testOneColourWayKept() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 5}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    Driver d;
    std::vector<int> waits;
    d.agent = std::make_unique<EarlyAgent>(&waits); // (the first placement: the first column, the child up)
    d.lag = 5, d.takeLag = false;
    int64_t at = 50000;
    std::vector<uint8_t> sent;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k, ++at) f.step(r, at), sent.push_back(d.tick(f, at));
    };
    run(empty, 40);
    Reading first = empty;
    for (SideRead& side : first.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, 1);
    check(d.played == 1 && d.playing(), "the pair of one colour was not begun");
    // Both pieces in the third column lower down than the engine has the pair (a frame of the pad late): read with the
    // axis above, nearer where it was seen. (No picture showed it where the engine had it before: put right on the first.)
    Reading lower = first;
    lower.side[1].point[SPAWN_X][23] = EMPTY;
    for (int k = 16; k <= 19; ++k) lower.side[1].point[SPAWN_X][k] = 5;
    const size_t from = sent.size();
    run(lower, 1);
    check(d.corrected > 0, "the pair of one colour lower down was not put right");
    run(lower, 12);
    bool turned = false;
    for (size_t i = from; i < sent.size(); ++i) turned = turned || (sent[i] & (BTN_CW | BTN_CCW));
    check(!turned, "a pair of one colour put right the other way round was turned on its way to a placement with its child up");
    std::cout << "a pair of one colour put right keeps the way the engine has it\n";
}

// An AI that brings every pair to the third column with its child right.
struct RightAgent : ai::PlacementAgent {
    RightAgent() { ahead = 12; }
    ~RightAgent() override { finish(); }
    int choose(const ai::Observation&, Pair, unsigned legal) override {
        for (int id = 0; id < PLACEMENTS; ++id)
            if ((legal >> id & 1) && placement(id).x == SPAWN_X && placement(id).dir == RIGHT) return id;
        return 0;
    }
};

// A pair of one colour turned is shown the way it was before the turn, where it is now: read with its axis nearer where
// it was seen last (the other way round from that way), the picture puts nothing right. (Put right for it on the real
// game, a pair going down to the third column with its child right was turned once more and went down with it up.)
static void testOneColourTurnShownLate() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {4, 4}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    Driver d;
    d.agent = std::make_unique<RightAgent>();
    Driver::prepare(d.agent.get());
    d.lag = 5, d.takeLag = false;
    int64_t at = 50000;
    std::vector<uint8_t> sent;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k, ++at) f.step(r, at), sent.push_back(d.tick(f, at));
    };
    run(empty, 40);
    Reading first = empty;
    for (SideRead& side : first.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    first.side[1].point[SPAWN_X][23] = 4;
    run(first, 1);
    check(d.played == 1 && d.playing(), "the pair of one colour was not begun");
    // (not seen while it goes down; the engine turns it in the fifth frame, and has it in the 11th row in the seventh)
    Reading none = first;
    none.side[1].point[SPAWN_X][23] = EMPTY;
    run(none, 6);
    Reading upright = none;
    for (int k = 20; k <= 23; ++k) upright.side[1].point[SPAWN_X][k] = 4;
    const size_t from = sent.size();
    run(upright, 1);
    check(d.corrected == 0, "a pair of one colour shown upright before its turn was put right");
    run(none, 8);
    int turns = 0;
    for (size_t i = from; i < sent.size(); ++i) turns += (sent[i] & (BTN_CW | BTN_CCW)) && !(sent[i - 1] & (BTN_CW | BTN_CCW));
    check(turns == 0, "a pair of one colour shown upright before its turn was turned again");
    std::cout << "a pair of one colour shown upright before its turn puts nothing right\n";
}

// The window starts moving as the real game draws it: one of its two pairs read otherwise, the other not read, never
// both unread. Read so in two readings in a row after the engine has locked the pair (the screen not showing it), the
// down button is let go as for an unread window, and held again after nextSlide frames. (Held on, it went on to the
// next pair as it appeared: the real game's window of 2P moved 9 frames before the pair, one of its pairs read all
// the while.) One reading read otherwise lets nothing go.
static void testWindowHalfMoving() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 5}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    Driver d;
    std::vector<int> waits;
    d.agent = std::make_unique<EarlyAgent>(&waits);
    d.lag = 5, d.takeLag = false;
    int64_t at = 50000;
    for (int k = 0; k < 40; ++k, ++at) f.step(empty, at), d.tick(f, at);
    Reading first = empty;
    first.side[1].next[0] = {1, 2}, first.side[1].next[1] = {3, 3};
    first.side[1].point[SPAWN_X][23] = 5;
    f.step(first, at), d.tick(f, at), ++at;
    check(d.played == 1 && d.playing(), "the pair for the half-moving-window test was not begun");
    Reading hidden = first;
    hidden.side[1].unsure = 1;
    // (the picture of the other side goes on changing: with both standing still the game itself would be taken as stopped)
    const auto moving = [&](Reading r) { return r.side[0].unsure = int(at / 2 % 2), r; };
    for (int k = 0; k < 100 && d.playing(); ++k, ++at) f.step(moving(hidden), at), d.tick(f, at);
    check(!d.playing(), "the engine did not lock the pair for the half-moving-window test");
    // One reading otherwise (a picture read wrong): the button is held.
    Reading half = hidden;
    half.side[1].next[0] = {3, 3}, half.side[1].nextRead[1] = false;
    f.step(moving(half), at);
    check(d.tick(f, at) == BTN_DOWN, "one reading of the window otherwise lets the down button go"), ++at;
    for (int k = 0; k < 3; ++k, ++at) f.step(moving(hidden), at), d.tick(f, at);
    // Moving: read otherwise in readings in a row.
    for (int k = 0; k < f.tracker.timing.nextSlide + 5; ++k, ++at) {
        f.step(moving(half), at);
        const uint8_t b = d.tick(f, at);
        check(b == (k >= 1 && k < 1 + f.tracker.timing.nextSlide ? 0 : BTN_DOWN),
              "a window moving with one pair read does not give a bounded release at its reading " + std::to_string(k) + " (" + std::to_string(int(b)) + ")");
    }
    std::cout << "a window moving with one of its pairs read releases briefly, as an unread one\n";
}

// Longer lights cover a pair through its lock and the next window moving on. The down button for that pair must end
// before the next pair takes it, even when garbage has made the engine's field and timing different from the screen.
static void testLongLights() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    for (const int garbage : {0, 6}) {
        for (const int light : {50, 80, 120}) {
            DriveCounts n;
            for (const uint64_t seed : {120, 121}) {
                auto a = ai::makeAgent("x3", narrow);
                Driver::prepare(a.get());
                driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .litAsAppears = light,
                                     .garbageAsLit = garbage});
            }
            const std::string where = "light " + std::to_string(light) + ", garbage " + std::to_string(garbage) + ": ";
            check(n.locks >= 20 && n.leftAlone == 0, where + std::to_string(n.leftAlone) + " pairs left alone in " + std::to_string(n.locks) + " locks");
            check(n.downAtSpawn == 0, where + std::to_string(n.downAtSpawn) + " pairs took the previous pair's down button");
            check(n.miscounted == 0, where + std::to_string(n.miscounted) + " pairs miscounted");
        }
    }
    // (the noise of another stream: a pair read as lying where it locks was lifted again by the buttons still on their
    //  way, and the screen showed it in the air for 10 frames with no button)
    DriveCounts lifted;
    auto a = ai::makeAgent("x3", narrow);
    Driver::prepare(a.get());
    driveRound(121, lifted, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .litAsAppears = 80, .noiseStream = 27});
    check(lifted.locks >= 20 && lifted.leftAlone == 0, "light 80, noise 27: " + std::to_string(lifted.leftAlone) + " pairs left alone in " + std::to_string(lifted.locks) + " locks");
    check(lifted.downAtSpawn == 0 && lifted.miscounted == 0, "light 80, noise 27: the down button carried to the next pair or a pair miscounted");
    // (and of another: a pair came and was put while the screen was lit, and a piece drawn once where pairs appear, of
    //  that pair's colour, after the light was taken for it - the driver played a pair that was not there)
    DriveCounts stray;
    auto b = ai::makeAgent("x3", narrow);
    Driver::prepare(b.get());
    driveRound(120, stray, {.lag = 5, .startLag = 6, .given = std::move(b), .hidden = 2, .movedHidden = 1, .quietLanding = true, .litAsAppears = 80, .garbageAsLit = 6,
                            .noiseStream = 17});
    check(stray.locks >= 10 && stray.leftAlone == 0 && stray.miscounted == 0,
          "light 80, garbage 6, noise 17: " + std::to_string(stray.miscounted) + " pairs miscounted, " + std::to_string(stray.leftAlone) + " left alone in " +
              std::to_string(stray.locks) + " locks");
    std::cout << "long lights: no pair left alone, no down button carried to the next pair, no pair miscounted\n";
}

// A pair of 2P that came while its screen was lit and was put before the light went, never seen: a piece of its colour
// drawn once after the light where pairs appear, or half a cell lower, as a piece of a chain falling past, is not that
// pair coming - the pieces at rest have changed since the window moved on. (Taken for it where pairs appear, 62 times of
// 64 here, the driver played a pair that was not there, in a copy of the tests with the noise of another stream. Half a
// cell lower it was not taken for it before either.) Nor a cell lower, or in the column beside.
static void testStrayAfterLight() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    for (const int where : {1, 2, 3, 4}) {
        DriveCounts n;
        for (const int light : {80, 120})
            for (const uint64_t seed : {120, 121, 122}) {
                auto a = ai::makeAgent("x3", narrow);
                Driver::prepare(a.get());
                driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .litAsAppears = light,
                                     .strayAfterLight = where});
            }
        const std::string place = where == 1   ? "where pairs appear"
                                  : where == 2 ? "half a cell below where pairs appear"
                                  : where == 3 ? "a cell below where pairs appear"
                                               : "beside where pairs appear";
        check(n.strays >= 4 && n.miscounted == 0 && n.leftAlone == 0, "a piece of a pair put under a light drawn once " + place + ": " + std::to_string(n.strays) +
                                                                          " drawn, " + std::to_string(n.miscounted) + " pairs miscounted, " +
                                                                          std::to_string(n.leftAlone) + " left alone");
        std::cout << "a piece of a pair put under a light drawn once " << place << " (" << n.strays << " times): no pair miscounted\n";
    }
}

// A turn that changes the column of the pair in its frame (pushed aside from a wall or a higher column, a move sent
// with it) is shown late: the pair in the column before, then in the column between, its child the way it was (in the
// 12th row it is in the hidden 13th). Those pictures are no pair elsewhere. (Put right for them on the real game, the
// pair was turned once more: 13 pairs in a record, at the end of rounds with the field nearly full, went down with the
// child below or in another column than the AI chose.)
// An AI that stacks the fourth column up to its 12th row, and then puts its pairs on the first or the second column,
// the child to the right: the pair, turned in the 12th row of the third column, is pushed aside by the fourth (and
// moved on in the same frame to the first). Other placements keep away from the third column.
struct KickAgent : ai::PlacementAgent {
    ~KickAgent() override { finish(); }
    int choose(const ai::Observation& o, Pair, unsigned legal) override {
        int h[W];
        o.self().field.heights(h);
        const auto can = [&](int id) { return (legal >> id & 1) != 0; };
        if (h[3] < 12 && can(3)) return 3;
        for (const int id : {6, 7})
            if (can(id) && h[id - 6] <= 10 && h[id - 5] <= 10) return id;
        int best = -1, lowest = 99;
        for (int id = 0; id < PLACEMENTS; ++id) {
            const Placement p = placement(id);
            const int top = std::max(h[p.x], h[p.childX()]);
            if (can(id) && p.x != 2 && p.childX() != 2 && top < lowest) best = id, lowest = top;
        }
        for (int id = 0; id < PLACEMENTS && best < 0; ++id)
            if (can(id)) best = id;
        return std::max(best, 0);
    }
};

// While its choice is late (or a choice is made again for a corrected field) the AI of the mode holds the down button only
// when that takes no placement out of reach: on a field nearly full, a pair that went down at once while the choice was on
// its way lay on a column it was not to go to (on the real game a pair to go up over a column twelve high onto another
// lay on the fifth column for eight frames of the down button). Here every choice comes 8 frames late: no pair finds its
// placement out of reach for it.
static void testLateHoldsNothingAway() {
    static std::vector<int> late;
    if (late.empty())
        for (int m = 0; m < 400; ++m) late.push_back(m), late.push_back(8);
    DriveCounts n;
    for (const uint64_t seed : {120, 121, 122, 123}) {
        auto a = std::make_unique<KickAgent>();
        a->lateScript = &late;
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true});
    }
    // (the pair falls by itself while its choice is late, and that alone takes a placement out of reach now and then: with
    //  the down button held at once 24 pairs of 46 were sent to the nearest placement, held as said 3 of 131)
    const auto counts = [](const DriveCounts& c) {
        return std::to_string(c.rerouted) + " pairs found their placement out of reach as the choice came, " + std::to_string(c.steered) + " sent to the nearest; " +
               std::to_string(c.hits) + " of " + std::to_string(c.locks) + " where the AI chose, " + std::to_string(c.leftAlone) + " left alone";
    };
    check(n.locks >= 40 && n.rerouted == 0 && n.steered * 20 <= n.locks && n.leftAlone == 0, "with every choice 8 frames late: " + counts(n));
    std::cout << "every choice 8 frames late: " << counts(n) << "\n";
}

static void testKicksShownLate() {
    // (the same rounds with such turns shown at once: the pairs of rounds that end with the field full that go elsewhere
    //  than the AI chose all the same)
    DriveCounts n, atOnce;
    for (const uint64_t seed : {120, 121, 122, 123})
        for (const int late : {2, 0}) {
            auto a = std::make_unique<KickAgent>();
            Driver::prepare(a.get());
            driveRound(seed, late ? n : atOnce, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .kickShown = late});
        }
    const std::string counts = std::to_string(n.kicks) + " such turns (" + std::to_string(n.kickMoves) + " two columns), put right " + std::to_string(n.kickCorrected) +
                               " times after them, " + std::to_string(n.kickHits) + " of " + std::to_string(n.kickLocks) + " pairs turned so where the AI chose; all pairs " +
                               std::to_string(n.hits) + " of " + std::to_string(n.locks) + ", with such turns shown at once " + std::to_string(atOnce.hits) + " of " +
                               std::to_string(atOnce.locks);
    // (no turn and move begin in one frame any more - testTurnApartFromMove -: a turn pushes the pair one column aside)
    check(n.kicks >= 50, "too few turns that change the column: " + counts);
    check(n.kickCorrected == 0 && n.locks - n.hits <= atOnce.locks - atOnce.hits && n.leftAlone == 0 && n.downAtSpawn == 0,
          "turns that change the column shown late: " + counts);
    std::cout << "turns that change the column shown late: " << counts << "\n";
}

// Every tap the driver sends is held tapHold frames, also when the way is planned again while a tap is held (a second
// choice, a pair put right): cut to one frame, a tap is lost when the game's frame takes the buttons of the frame after
// (on the real game 103 pairs of 465 had a tap of one frame in their first 12 frames; with the field nearly full, a turn
// so lost left a pair that was to go up onto a column twelve high in the second column, three times in a record).
static void testTapsWhole() {
    int taps = 0, cut = 0;
    std::string where;
    for (const uint64_t seed : {112, 113, 120, 121}) {
        auto a = ai::makeAgent("x3");
        Driver::prepare(a.get());
        DriveCounts n;
        std::vector<uint8_t> sent;
        DriveScenario how{.lag = 4, .sentOut = &sent, .startLag = 6, .swapped = true, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true};
        const size_t frames = size_t(how.frames);
        driveRound(seed, n, std::move(how));
        // (not a tap begun in the last frame drawn: the round drawn no further, nothing is sent after it)
        for (const uint8_t kind : {uint8_t(BTN_CW | BTN_CCW), uint8_t(BTN_LEFT | BTN_RIGHT)})
            for (size_t i = 1; i + 1 < std::min(sent.size(), frames); ++i) {
                const uint8_t b = sent[i] & kind;
                if (!b || (sent[i - 1] & kind) == b) continue; // (a tap begins here)
                ++taps;
                if ((sent[i + 1] & kind) != b) {
                    ++cut;
                    if (where.size() < 200) where += " seed " + std::to_string(seed) + " at " + std::to_string(i);
                }
            }
    }
    check(taps >= 200 && cut == 0, std::to_string(cut) + " taps of " + std::to_string(taps) + " held one frame only:" + where);
    std::cout << "every tap held two frames (" << taps << " taps)\n";
}

// The thread of the play is not called in a frame of the clock now and then (14% of the frames of a record of the real
// game, the next one called twice): the pad holds what it held, and a tap the way begins in that frame begins a frame
// later. The way is planned again from there (Driver::steer), but a tap that was to come in the last frame before the
// pair would lock comes too late: in that record a pair to go to the sixth column over a fifth ten high, its third move
// in the frame it would lock, locked in the fifth (and two more so). The AI of the mode (Driver::prepare) takes no way
// in which a frame a tap begins in, taking the buttons of the frame before, leaves the pair no way to its placement,
// when the way that holds the down button only once the pair is turned and moved where it goes has no such frame
// (InputPlanner::spareFrame).
static void testSpareFrame() {
    const Timing timing = realGameTiming();
    // (a frame of `way` from `from` in which a tap begins, taking the buttons of the frame before, after which the pair
    //  has no way to `target`: its number, -1 none)
    const auto lostAt = [&](const GameField& g, const PairControl& from, Placement target, const ai::InputPath& way) {
        ai::InputPlanner any;
        any.tapHold = 2, any.waitQuickLock = true;
        PairControl p = from;
        for (size_t i = 0; i < way.buttons.size() && !p.locked; ++i) {
            const uint8_t before = i ? way.buttons[i - 1] : from.held;
            if (way.buttons[i] & ~before & (BTN_LEFT | BTN_RIGHT | BTN_CW | BTN_CCW)) {
                PairControl skipped = p;
                stepPair(skipped, g, before, timing);
                ai::InputPath rest;
                if (skipped.locked ? skipped.x != target.x || skipped.dir != target.dir : !any.plan(g, skipped, target, timing, 100, rest)) return int(i);
            }
            stepPair(p, g, way.buttons[i], timing);
        }
        return -1;
    };
    const auto locksAt = [&](const GameField& g, const PairControl& from, Placement target, const ai::InputPath& way) {
        PairControl p = from;
        for (const uint8_t b : way.buttons)
            if (!p.locked) stepPair(p, g, b, timing);
        for (int k = 0; k < 600 && !p.locked; ++k) stepPair(p, g, BTN_DOWN, timing);
        return p.locked && p.x == target.x && p.dir == target.dir;
    };
    ai::InputPlanner planner, plain;
    planner.tapHold = plain.tapHold = 2, planner.waitQuickLock = plain.waitQuickLock = true, planner.spareFrame = true;
    // The pair of the record (the field the engine began it on, three frames gone by before its first button).
    {
        const char* rows[] = {"....5.", "....1.", "...315", "...413", ".44355", ".33445", "141133", "314134", "114514", "331554"};
        GameField g;
        for (int r = 0; r < 10; ++r)
            for (int x = 0; x < W; ++x)
                if (rows[r][x] != '.') g.f.set(x, 9 - r, Cell(rows[r][x] - '0'));
        PairControl from = spawnPair(timing);
        for (int k = 0; k < 3; ++k) stepPair(from, g, 0, timing);
        const Placement sixth{5, UP};
        ai::InputPath before, now;
        check(plain.planSure(g, from, sixth, timing, 100, before) && lostAt(g, from, sixth, before) >= 0, "the way of the record's pair is lost by no frame left out");
        const bool found = planner.planSure(g, from, sixth, timing, 100, now);
        const int lost = lostAt(g, from, sixth, now);
        check(found && locksAt(g, from, sixth, now) && lost < 0, "the record's pair, its frame " + std::to_string(lost) + " left out, has no way to the sixth column");
    }
    // High fields: every way locks the pair at its placement, and few are lost by a frame left out.
    Rng rng(20261023, 7);
    const PairControl from = spawnPair(timing);
    long ways = 0, lostBefore = 0, lostNow = 0, framesBefore = 0, framesNow = 0;
    for (int i = 0; i < 300; ++i) {
        GameField g;
        for (int x = 0; x < W; ++x) addGarbage(g, x, x == SPAWN_X ? 4 + int(rng.below(6)) : 3 + int(rng.below(9)));
        const unsigned legal = legalPlacements(g);
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (!(legal >> id & 1)) continue;
            const Placement target = placement(id);
            ai::InputPath a, b;
            const bool found = plain.planSure(g, from, target, timing, 100, a);
            check(found == planner.planSure(g, from, target, timing, 100, b), "spareFrame finds a way where planSure does not, or none where it does (field " + std::to_string(i) + ")");
            if (!found) continue;
            check(locksAt(g, from, target, b), "a way of spareFrame does not lock the pair at its placement (field " + std::to_string(i) + ")");
            ++ways, lostBefore += lostAt(g, from, target, a) >= 0, lostNow += lostAt(g, from, target, b) >= 0, framesBefore += a.frames(), framesNow += b.frames();
        }
    }
    const std::string counts = std::to_string(ways) + " ways, lost by a frame left out " + std::to_string(lostBefore) + " -> " + std::to_string(lostNow) + ", frames " +
                               std::to_string(framesBefore) + " -> " + std::to_string(framesNow) + ", taken so " + std::to_string(planner.spareWays);
    check(ways >= 1000 && lostBefore > 0 && lostNow * 4 <= lostBefore && planner.spareWays > 0, "ways with a frame to spare: " + counts);
    std::unique_ptr<ai::Agent> a = ai::makeAgent("x3");
    Driver::prepare(a.get());
    check(dynamic_cast<ai::PlacementAgent&>(*a).spareFrame, "the AI of the mode takes ways with a frame to spare");
    std::cout << "ways with a frame to spare: " << counts << "\n";
}

// While the other side's chain runs, the AI is shown it running (Follower: the chain of the pair it found put, played
// on from the frame it lay with the rules of the game): its pieces as they are in that wave, the wave, the chain so far.
// (Shown as pieces landing in their next frame, the field with the pieces let fall, the AI that weighs its moves against
// the other side's chain saw none of it: in rounds drawn of X3 against X3, 2P through the screen and a pad of lag 5 won
// 17 of 120, 33 shown the chain so; X3 by itself, 36 of 60.)
static void testOpponentChainShown() {
    const Layout l = sampleLayout();
    const Rules rules;
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    long wave = 0, shownWave = 0, chainsRight = 0, fieldRight = 0;
    for (const uint64_t seed : {120, 121, 122}) {
        Round r;
        r.start(rules, seed, 2, DRAWN);
        Canvas canvas(1280, 720, l);
        Rng noise(seed, 7);
        const std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow), b = ai::makeAgent("x3", narrow);
        a->startRound(0, seed), b->startRound(1, seed + 1);
        Follower follow;
        int64_t clock = 1000;
        for (int f = 0; f < 45; ++f, ++clock) {
            draw(canvas, l, r, true, noise);
            follow.step(read(canvas.picture(), l), clock);
        }
        const long firstWave = wave, firstRight = fieldRight;
        PlayerEvents e[2];
        for (int f = 0; f < 4000 && r.state == RoundState::Playing; ++f, ++clock) {
            draw(canvas, l, r, false, noise);
            follow.step(read(canvas.picture(), l), clock);
            if (r.player[0].phase == Phase::Wave) {
                ai::Observation o;
                follow.observeAt(1, rules, r.player[1], clock, o);
                ++wave;
                shownWave += o.player[0].phase == Phase::Wave;
                chainsRight += o.player[0].chain.chains == r.player[0].chain.chains;
                fieldRight += Follower::shown(o.player[0].field) == Follower::shown(r.player[0].field);
            }
            const uint8_t both[2] = {a->frame(ai::observe(r, 0)), b->frame(ai::observe(r, 1))};
            r.step(both, e);
        }
        std::cout << "opponent chain, rows " << l.side[0].shownRows << ", seed " << seed
                  << ": " << fieldRight - firstRight << '/' << wave - firstWave << " twelve-row matches\n";
    }
    const std::string counts = std::to_string(wave) + " frames of chains of 1P: shown running " + std::to_string(shownWave) + ", the chain so far right " +
                               std::to_string(chainsRight) + ", the twelve rows right " + std::to_string(fieldRight);
    check(wave >= 300 && shownWave * 100 >= wave * 99 && chainsRight * 100 >= wave * 98 && fieldRight * 100 >= wave * 98, "the other side's chain: " + counts);
    std::cout << "the other side's chain shown as it runs: " << counts << "\n";
}

// ... with the twelve rows alone shown: a pair of 1P turned over the first column, twelve high, lies to the right, its axis
// in the 13th row there, which the screen does not show, and its child down in the 12th row of the second column. Five pairs
// later a chain runs under a piece of another pair in the 13th row of the fifth column, which falls into the twelve rows with
// it: they are shown as they are. (A scene of a round drawn of X3 against X3, laid out.)
static void testOpponentChainOverHiddenPiece() {
    Layout l = sampleLayout();
    for (SideLayout& side : l.side) side.shownRows = 12;
    const uint8_t down = BTN_DOWN;
    const Scene scene{{"100000", "430000", "440000", "210001", "120033", "122311", "311334", "321211", "244231", "342444", "423321", "111311"},
                      {{{2, 4}, {BTN_CW | BTN_LEFT, 0, BTN_CW, 0, BTN_CCW | BTN_DOWN | BTN_LEFT, down}, {0, RIGHT}},
                       {{2, 1}, {BTN_RIGHT, 0, BTN_CCW | BTN_DOWN, down}, {3, LEFT}},
                       {{2, 4}, {BTN_CW | BTN_DOWN | BTN_RIGHT, down}, {3, RIGHT}},
                       {{4, 4}, {BTN_DOWN | BTN_RIGHT, down, BTN_DOWN | BTN_RIGHT, down}, {4, UP}},
                       {{3, 3}, {BTN_DOWN | BTN_RIGHT, down, BTN_DOWN | BTN_RIGHT, down}, {4, UP}},
                       {{4, 1}, {BTN_CCW | BTN_DOWN | BTN_RIGHT, down}, {3, LEFT}}},
                      {{3, 1}, {3, 3}, {3, 2}}};
    long wave = 0, fieldRight = 0;
    for (uint64_t stream = 1; stream <= 20; ++stream) {
        Follower follow;
        bool sawLanding = false;
        Placement landing{};
        Cell hiddenAxis = EMPTY, hidden = EMPTY;
        const long before = wave;
        playScene(l, scene, stream, follow, [&](const Round& r, int64_t clock) {
            const SideModel& opponent = follow.model[0];
            if (r.player[0].moves == 1 && opponent.followed == 0) {
                sawLanding = true;
                landing = opponent.placed;
                hiddenAxis = opponent.core.field.f.get(0, 12), hidden = opponent.core.field.f.get(1, 12);
            }
            if (r.player[0].phase == Phase::Wave) {
                ai::Observation o;
                follow.observeAt(1, r.rules, r.player[1], clock, o);
                ++wave, fieldRight += Follower::shown(o.player[0].field) == Follower::shown(r.player[0].field);
            }
        });
        check(sawLanding && landing.x == 0 && landing.dir == RIGHT && hiddenAxis != EMPTY && hidden == EMPTY,
              "a pair lying to the right over a column twelve high leaves its hidden axis in the wrong column (placement " + std::to_string(sawLanding ? placementId(landing) : -1) +
                  ", noise " + std::to_string(stream) + ")");
        check(wave - before >= 100, "the chain after the piece hidden in the 13th row runs only " + std::to_string(wave - before) + " frames");
    }
    const std::string counts = std::to_string(fieldRight) + "/" + std::to_string(wave) + " twelve-row matches";
    check(fieldRight * 100 >= wave * 98, "the twelve rows of the chain after a piece hidden in the 13th row are read incorrectly: " + counts);
    std::cout << "the other side's chain after a piece hidden in the 13th row: " << counts << "\n";
}

// A pair of the other side that splits as it locks is shown splitting from the frame a piece of it is seen falling apart
// (Follower: the placement whose pieces, let fall, are the pieces the screen shows), and its chain, if it makes one,
// runs from that frame. (Taken as lying only once its falling piece had landed, the AI was shown the pieces landing in
// their next frame while it split - the other side's twelve rows other than the game's in 12 % of the frames, a third
// of them those of the splits, and most of the rest those of chains begun so, run late or not at all. In rounds drawn
// of X3 against X3 played by X3 itself, shown the other side as the screen tells it: 152 of 360 for 181.)
static void testOpponentSplitShown() {
    const Layout l = sampleLayout();
    const Rules rules;
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    struct Shown {
        long frames = 0, fieldRight = 0, split = 0, shownSplit = 0, wave = 0, shownWave = 0, garbage = 0, shownGarbage = 0, lost = 0, shownLost = 0;
    };
    // (sixteen rounds: garbage falls for 0 to 270 frames in a round, a quarter of them to all shown so)
    const std::vector<Shown> rounds = playedApart<Shown>(seedsFrom(120, 16), [&](uint64_t seed, Shown& n) {
        Round r;
        r.start(rules, seed, 2, DRAWN);
        Canvas canvas(1280, 720, l);
        Rng noise(seed, 7);
        const std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow), b = ai::makeAgent("x3", narrow);
        a->startRound(0, seed), b->startRound(1, seed + 1);
        Follower follow;
        int64_t clock = 1000;
        for (int f = 0; f < 45; ++f, ++clock) {
            draw(canvas, l, r, true, noise);
            follow.step(read(canvas.picture(), l), clock);
        }
        PlayerEvents e[2];
        // (a fall every piece of which is lost, on columns 13 high: the screen has nothing of it to show - counted apart)
        bool unseen[2] = {false, false};
        Phase was[2] = {r.player[0].phase, r.player[1].phase};
        int pieces[2] = {0, 0};
        for (int f = 0; f < 4000 && r.state == RoundState::Playing; ++f, ++clock) {
            draw(canvas, l, r, false, noise, true);
            follow.step(read(canvas.picture(), l), clock);
            ai::Observation o;
            follow.observeAt(1, rules, r.player[1], clock, o);
            const Player &shown = o.player[0], &game = r.player[0];
            for (int i = 0; i < 2; ++i) {
                const int now = r.player[i].field.f.occupied().count();
                if (r.player[i].phase == Phase::Garbage && was[i] != Phase::Garbage) unseen[i] = now == pieces[i];
                was[i] = r.player[i].phase, pieces[i] = now;
            }
            ++n.frames;
            n.fieldRight += Follower::shown(shown.field) == Follower::shown(game.field);
            if (game.phase == Phase::Split) ++n.split, n.shownSplit += shown.phase == Phase::Split;
            if (game.phase == Phase::Wave) ++n.wave, n.shownWave += shown.phase == Phase::Wave;
            if (game.phase == Phase::Garbage) ++(unseen[0] ? n.lost : n.garbage), (unseen[0] ? n.shownLost : n.shownGarbage) += shown.phase == Phase::Garbage;
            // (garbage falling on 2P as 1P is shown it too: the rounds bring only a few falls of it on either side)
            if (r.player[1].phase == Phase::Garbage) {
                ai::Observation other;
                follow.observeAt(0, rules, r.player[0], clock, other);
                ++(unseen[1] ? n.lost : n.garbage), (unseen[1] ? n.shownLost : n.shownGarbage) += other.player[1].phase == Phase::Garbage;
            }
            const uint8_t both[2] = {a->frame(ai::observe(r, 0)), b->frame(ai::observe(r, 1))};
            r.step(both, e);
        }
    });
    long frames = 0, fieldRight = 0, split = 0, shownSplit = 0, wave = 0, shownWave = 0, garbage = 0, shownGarbage = 0, lost = 0, shownLost = 0;
    for (const Shown& n : rounds) {
        lost += n.lost, shownLost += n.shownLost;
        frames += n.frames, fieldRight += n.fieldRight, split += n.split, shownSplit += n.shownSplit;
        wave += n.wave, shownWave += n.shownWave, garbage += n.garbage, shownGarbage += n.shownGarbage;
    }
    const std::string counts = std::to_string(frames) + " frames: the twelve rows of 1P right " + std::to_string(fieldRight) + "; splitting " +
                               std::to_string(split) + ", shown so " + std::to_string(shownSplit) + "; chains " + std::to_string(wave) + ", shown so " +
                               std::to_string(shownWave) + "; garbage falling " + std::to_string(garbage) + ", shown so " + std::to_string(shownGarbage) +
                               "; lost as it falls " + std::to_string(lost) + ", shown so " + std::to_string(shownLost);
    check(split >= 300 && shownSplit * 100 >= split * 92 && fieldRight * 100 >= frames * 97 && shownWave * 100 >= wave * 99, "the other side split: " + counts);
    check(garbage >= 40 && shownGarbage * 100 >= garbage * 99, "the other side's garbage: " + counts);
    std::cout << "the other side shown splitting: " << counts << "\n";
}

// The AI of the mode goes straight down while its second choice is on its way (holdSecond), in every frame in which
// that loses nothing: held so to the last frame from which a way still led to its first choice, a frame of the clock
// the driver was not called in then took that way away (in a record of the real game, two pairs of 590 went down
// without a move, their second choice not come: one to the fifth column with its child below lay in the third). It
// goes down no further than a frame left out leaves a way from (PlacementAgent::spareFrame): over the fields of those
// two pairs and 60 fields drawn, each frame of the pair left out in turn (the agent steered after it, as the driver
// steers it), it is brought where it chose every time (before: 32 times of 1860 elsewhere), and it still goes
// straight down (563 frames, 572 before).
static void testWaitWithFrameToSpare() {
    struct Waiting : ai::PlacementAgent {
        int fixed = 0;
        int choose(const ai::Observation&, Pair, unsigned) override { return fixed; }
        bool again(const ai::Observation&) override { return true; } // (its second choice does not come: againLate)
    };
    const Rules rules;
    const Timing timing = realGameTiming();
    // (the pair to `target` on `start`, frame `skip` of it in play left out: where it locked, and the frames it went
    //  straight down for its second choice)
    const auto run = [&](const GameField& start, Placement target, int skip, long& held) {
        Round r;
        r.start(rules, 7, 2, timing);
        r.player[0].field = start;
        Waiting a;
        Driver::prepare(&a);
        a.ahead = 12, a.againLate = 1000, a.fixed = placementId(target);
        a.startRound(0, 5);
        PlayerEvents e[2];
        int control = -1, placed = -1;
        uint8_t last = 0;
        for (int f = 0; f < 3000 && r.state == RoundState::Playing && placed < 0; ++f) {
            if (r.player[0].phase == Phase::Control) ++control;
            uint8_t b = a.frame(ai::observe(r, 0));
            const bool left = control == skip;
            if (left) b = last;
            const uint8_t both[2] = {b, 0};
            r.step(both, e);
            if (e[0].locked) placed = placementId(r.player[0].pair.placement());
            if (left && r.player[0].phase == Phase::Control) a.steer(ai::observe(r, 0));
            last = b;
        }
        held += a.againHeld;
        return placed;
    };
    const auto fieldOf = [](const std::vector<std::string>& rows) {
        GameField g;
        for (size_t k = 0; k < rows.size(); ++k)
            for (int x = 0; x < W; ++x)
                if (rows[k][size_t(x)] != '.') g.f.set(x, int(rows.size() - 1 - k), Cell(rows[k][size_t(x)] - '0'));
        return g;
    };
    std::vector<std::pair<GameField, Placement>> pairs = {
        {fieldOf({"3.....", "64....", "515...", "431...", "445...", "355...", "441...", "414...", "3345..", "3141.5", "513433", "513666"}), Placement{4, DOWN}},
        {fieldOf({"2.....", "1.....", "124...", "322...", "314...", "2443..", "1133..", "144422", "223633", "233422"}), Placement{4, RIGHT}}};
    Rng rng(20261024, 3);
    for (int i = 0; i < 60; ++i) {
        GameField g;
        for (int x = 0; x < W; ++x) addGarbage(g, x, x == SPAWN_X ? 3 + int(rng.below(5)) : 2 + int(rng.below(10)));
        const unsigned legal = legalPlacements(g);
        int id;
        do id = int(rng.below(PLACEMENTS));
        while (!(legal >> id & 1));
        pairs.push_back({g, placement(id)});
    }
    long held = 0, tried = 0, elsewhere = 0;
    std::string where;
    for (size_t i = 0; i < pairs.size(); ++i) {
        const auto& [g, target] = pairs[i];
        long ignored = 0;
        if (run(g, target, -1, ignored) != placementId(target)) continue;
        run(g, target, -1, held);
        for (int k = 0; k < 30; ++k, ++tried)
            if (run(g, target, k, ignored) != placementId(target)) {
                ++elsewhere;
                if (where.size() < 200) where += " pair " + std::to_string(i) + " frame " + std::to_string(k);
            }
    }
    // (straight down: fewer frames than with every way kept alone - a pair is not sent down where its way would then
    //  be two frames longer or go back up)
    check(tried >= 1800 && elsewhere == 0 && held >= 330, "a frame left out while the second choice is on its way: " + std::to_string(elsewhere) + " of " + std::to_string(tried) +
                                                            " elsewhere," + where + "; went straight down " + std::to_string(held) + " frames");
    std::cout << "the second choice waited for with a frame to spare: " << tried << " frames left out, none elsewhere, straight down " << held << " frames\n";
}

// No turn and move begin in the same frame: which the game does first in a frame (the engine turns first) was never
// measured, and a way that needs that order is no way on the real game. (A pair to go up over a column twelve high
// onto another, turned and moved in one frame in the 13th row, stayed in the column before on the real game: the move
// came first there, its child below blocked by the column.)
static void testTurnApartFromMove() {
    long both = 0, frames = 0;
    DriveCounts n;
    for (const uint64_t seed : {112, 113, 120, 121}) {
        std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3");
        Driver::prepare(a.get());
        std::vector<uint8_t> sent;
        driveRound(seed, n, {.lag = 4, .sentOut = &sent, .startLag = 6, .swapped = true, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true});
        for (size_t i = 1; i < sent.size(); ++i) {
            const uint8_t begun = uint8_t(sent[i] & ~sent[i - 1]);
            both += (begun & (BTN_CW | BTN_CCW)) && (begun & (BTN_LEFT | BTN_RIGHT));
            ++frames;
        }
    }
    check(both == 0 && n.leftAlone == 0 && n.hits * 100 >= n.locks * 98,
          std::to_string(both) + " frames in which a turn and a move begin together; " + std::to_string(n.hits) + " of " + std::to_string(n.locks) + " pairs where the AI chose");
    std::cout << "no turn and move begun in one frame (" << frames << " frames), " << n.hits << " of " << n.locks << " pairs where the AI chose\n";
}

// A turn that changes the row of the pair (a quick turn between two high columns, a floor kick) is shown late: the pair
// where and as it was for 6 frames. Those pictures are no pair elsewhere. (Put right for one on the real game, the quick
// turn already sent was lost to the engine and sent again: the pair, kept between two columns twelve high to go up onto
// one of them, went down in the third column with its child below, and 2P lost the round.) One pair more elsewhere than
// with such turns shown at once is let pass: in a round drawn with the noise otherwise, one pair of 151 went to a column
// next to the AI's for a piece in the 13th row Follower and the engine had otherwise (no turn shown late in it; put right
// for such turns, 13 pairs of 142 went elsewhere).
static void testLiftsShownLate() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n, atOnce;
    for (const uint64_t seed : {120, 121, 122, 123})
        for (const int late : {6, 0}) {
            std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, late ? n : atOnce, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .liftShown = late});
        }
    const std::string counts = std::to_string(n.lifts) + " such turns, put right " + std::to_string(n.liftCorrected) + " times after them, " +
                               std::to_string(n.liftHits) + " of " + std::to_string(n.liftLocks) + " pairs turned so where the AI chose; all pairs " + std::to_string(n.hits) +
                               " of " + std::to_string(n.locks) + ", with such turns shown at once " + std::to_string(atOnce.hits) + " of " + std::to_string(atOnce.locks);
    check(n.lifts >= 20, "too few turns that change the row: " + counts);
    check(n.liftCorrected == 0 && n.locks - n.hits <= atOnce.locks - atOnce.hits + 1 && n.leftAlone == 0 && n.downAtSpawn == 0, "turns that change the row shown late: " + counts);
    std::cout << "turns that change the row shown late: " << counts << "\n";
}

// The AI of the mode as the mode plays it (Driver::prepare alone) takes its pairs through the 13th row as the AI of a match
// does: pairs taken up there, none left alone. The pairs are begun with the 13th and 14th
// rows the AI is shown (Driver::shareHidden): with the engine's own, which put the pairs, of the 251 to 325 pieces there
// in the 18 rounds of testTurnAfterQuickTurn with no turn for 3 frames (the noise of four streams), 13 to 34 were
// otherwise than in the round; Follower, whose rows the AI is shown, had 6 to 13 otherwise.
static void testModeUsesThirteenthRow() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {120, 121, 122, 123, 124, 125}) {
        std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true});
    }
    const std::string counts = std::to_string(n.highPairs) + " pairs taken up into the 13th row; " + std::to_string(n.hits) + " of " + std::to_string(n.locks) +
                               " pairs where the AI chose, " + std::to_string(n.leftAlone) + " left alone; the 13th and 14th rows " + std::to_string(n.hiddenWrong) +
                               " pieces of " + std::to_string(n.hiddenCells) + " otherwise (" + std::to_string(n.hiddenWrongUnsure) + " of them not sure), " + unsureWays(n);
    // (with the noise of four streams, 0 to 12 pieces of 87 to 143 otherwise, every one of them over a column not sure; 30%:
    //  since the AI is shown the other side's chains the rounds go otherwise, 31 of 142 and 27 of 106, all not sure)
    check(n.locks >= 150 && n.highPairs > 0 && n.leftAlone == 0 && n.hiddenWrong * 100 <= n.hiddenCells * 30 && (n.hiddenWrong - n.hiddenWrongUnsure) * 20 <= n.hiddenCells,
          "the AI of the mode, the 13th row used: " + counts);
    std::cout << "the AI of the mode, the 13th row used: " << counts << "\n";
}

// A pair turned quickly is drawn for some pictures on its way - its axis half a cell below where it now is, its child
// not yet below it (on a record of the real game it read "child up" there, the child above the screen): the engine's
// pair is not put right for such a picture (Driver::correct). The rounds of testTurnAfterQuickTurn, the screen as the
// real game's: pairs turned quickly, none put right in those pictures, the pairs where the AI chose, none left alone.
static void testQuickTurnDrawnOnItsWay() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (uint64_t seed = 120; seed < 138; ++seed) {
        std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .quickSwing = 5, .shownRows = 12});
    }
    const std::string counts = std::to_string(n.quickSwings) + " quick turns drawn on their way, " + std::to_string(n.quickSwingCorrected) + " pictures put the pair right for it; " +
                               std::to_string(n.hits) + " of " + std::to_string(n.locks) + " pairs where the AI chose, " + std::to_string(n.leftAlone) + " left alone";
    check(n.quickSwings >= 3 && n.quickSwingCorrected == 0 && n.leftAlone == 0 && n.hits * 100 >= n.locks * 97, "a quick turn drawn on its way: " + counts);
    std::cout << "a quick turn drawn on its way: " << counts << "\n";
}

// A pair that has just appeared, no turn asked of it, read with its child beside it (on a record of the real game the
// light of an attack of the other side crossed the top of the field as a pair of its colour appeared, and read so): the
// engine's pair is not put right for such a picture (Driver::correct) - put right, the pair was turned back and moved
// from there and locked a column aside. The pairs go where the AI chose, none is left alone.
static void testPairReadTurnedAsItAppears() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {120, 121, 122, 123, 124, 125}) {
        std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .quietLanding = true, .early = false, .turnedAsAppears = 3, .shownRows = 12});
    }
    const std::string counts = std::to_string(n.turnedShown) + " pairs drawn turned as they appeared, " + std::to_string(n.turnedCorrected) + " pictures put the pair right for it; " +
                               std::to_string(n.hits) + " of " + std::to_string(n.locks) + " pairs where the AI chose, " + std::to_string(n.leftAlone) + " left alone";
    check(n.turnedShown >= 10 && n.turnedCorrected == 0 && n.leftAlone == 0 && n.hits * 100 >= n.locks * 97, "a pair read turned as it appears: " + counts);
    std::cout << "a pair read turned as it appears: " << counts << "\n";
}

// After a pair locked with a piece in the 13th row or above the real game shows the next pair five to nine frames later
// than the engine has it (three records: 32 of the 41 pairs begun early that came so late). The rounds of
// testModeUsesThirteenthRow drawn so, seven frames later: none of those pairs is begun by the frame the engine foresaw
// (Driver::earlyDue), they go where the AI chose as the others do, none is left alone. (Begun by that frame, a quick turn
// sent for one on the real game, its first press before the pair and lost, turned it once, and it locked as it
// appeared with the down button held.)
static void testPairLateAfterTheThirteenthRow() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {120, 121, 122, 123, 124, 125}) {
        std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .lateAfterHigh = 7});
    }
    const std::string counts = std::to_string(n.lateSpawns) + " pairs later after a pair locked in the 13th row or above, " + std::to_string(n.earlyAfterHigh) +
                               " of them begun by the frame foreseen, " + std::to_string(n.lateHits) + " of " + std::to_string(n.lateLocks) + " where the AI chose, " +
                               std::to_string(n.hits) + " of " + std::to_string(n.locks) + " in all, " + std::to_string(n.leftAlone) + " left alone";
    check(n.lateSpawns >= 10 && n.earlyAfterHigh == 0 && n.leftAlone == 0 && n.lateHits * 100 >= n.lateLocks * 95 && n.hits * 100 >= n.locks * 97,
          "pairs that come later after the 13th row: " + counts);
    std::cout << "pairs that come later after the 13th row: " << counts << "\n";
}

// On a screen of twelve rows, the placements of the caller's own pairs it tells (Follower::tell) are taken where the
// screen cannot tell: (1) a pair lying across the first two columns, its child in the 13th row of the first (twelve
// high), shows the twelve rows as it would standing on the second, its child in the 13th row there - the first
// placement that shows so, taken when nothing is told; (2) a pair put upright on the fifth column, twelve high, shows
// nothing: put there as the next pair appears.
static void testToldPlacements() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 4}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [](Reading r, Pair next, Pair after) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
        return r;
    };
    // 2P's field: the first column twelve high, the second eleven, the fourth eleven (a floor kick there lifts a pair onto
    // the fifth), the fifth twelve (two colours in turn: nothing clears).
    Reading tall = empty;
    for (int y = 0; y < 12; ++y) tall.side[1].point[0][2 * y] = tall.side[1].point[0][2 * y + 1] = Cell(1 + y % 2);
    for (int y = 0; y < 11; ++y) tall.side[1].point[1][2 * y] = tall.side[1].point[1][2 * y + 1] = Cell(3 + y % 2);
    for (int y = 0; y < 11; ++y) tall.side[1].point[3][2 * y] = tall.side[1].point[3][2 * y + 1] = Cell(3 + y % 2);
    for (int y = 0; y < 12; ++y) tall.side[1].point[4][2 * y] = tall.side[1].point[4][2 * y + 1] = Cell(1 + (y + 1) % 2);
    // (told by the caller, and told from a reader of the game's memory that saw each pair in the hands as the count of
    //  pairs locked went past it: LocksSeen)
    for (const int mode : {0, 1, 2}) {
        const bool telling = mode != 0;
        Follower f;
        LocksSeen seen;
        const auto tellPair = [&](int pair, Placement p) {
            if (mode == 1) f.tell(1, pair, p);
            if (mode != 2) return;
            seen.see(1, uint32_t(pair), true, p.x, p.dir);
            const LocksSeen::Told t = seen.see(1, uint32_t(pair + 1), false, -1, -1);
            if (t.pair >= 0) f.tell(t.side, t.pair, t.at);
        };
        int64_t at = 50000;
        for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
        for (int k = 0; k < 5; ++k) f.step(tall, at++);
        // (1) The first pair (5 4) appears, and lies with its axis in the 12th row of the second column, its child in
        // the 13th of the first (column 2, child left).
        Reading first = window(tall, {1, 2}, {3, 3});
        first.side[1].point[SPAWN_X][23] = 5;
        for (int k = 0; k < 3; ++k) f.step(first, at++);
        check(f.tracker.side[1].pairs == 1, "the first pair is not seen");
        tellPair(0, placement(placementId({1, LEFT})));
        Reading landed = window(tall, {1, 2}, {3, 3});
        landed.side[1].point[1][22] = landed.side[1].point[1][23] = 5;
        for (int k = 0; k < 6; ++k) f.step(landed, at++);
        // (2) The next pair (1 2) appears, and goes up the fifth column out of sight (column 5, child up).
        Reading next = window(landed, {3, 3}, {4, 4});
        next.side[1].point[SPAWN_X][23] = 1;
        f.step(next, at++);
        check(f.tracker.spawned[1] && f.tracker.side[1].pairs == 2 && f.model[1].followed == 0, "the second pair is not seen, or the first not found");
        const GameField& g = f.model[1].core.field;
        if (telling) check(g.f.get(0, 12) == 4 && g.f.get(1, 12) == EMPTY, "the pair lying as told is not found so");
        else check(g.f.get(1, 12) == 4, "with nothing told, the pair is not found as the first placement that shows the twelve rows so");
        for (int k = 0; k < 2; ++k) f.step(next, at++);
        tellPair(1, placement(placementId({4, UP})));
        for (int k = 0; k < 40; ++k) f.step(window(landed, {3, 3}, {4, 4}), at++);
        for (int k = 0; k < 6; ++k) f.step(window(landed, {4, 4}, {2, 2}), at++);
        Reading third = window(landed, {4, 4}, {2, 2});
        third.side[1].point[SPAWN_X][23] = 3;
        f.step(third, at++);
        check(f.tracker.spawned[1] && f.tracker.side[1].pairs == 3, "the third pair is not seen");
        const GameField& h = f.model[1].core.field;
        if (telling)
            check(f.model[1].followed == 1 && h.f.get(4, 12) == 1 && h.row14[4] == 2,
                  "the pair put out of sight as told is not in the field followed (pair " + std::to_string(f.model[1].followed) + " found, the fifth column's 13th row " +
                      std::to_string(int(h.f.get(4, 12))) + " and 14th " + std::to_string(int(h.row14[4])) + ")");
        else check(f.model[1].followed < 1 && h.f.get(4, 12) == EMPTY && h.row14[4] == EMPTY, "with nothing told, a pair put out of sight is in the field followed");
    }
    {
        LocksSeen seen;
        seen.see(0, 3, true, 2, RIGHT);
        check(seen.see(0, 3, true, 3, RIGHT).pair < 0, "a pair still in the hands is told");
        const LocksSeen::Told t = seen.see(0, 4, true, 2, UP);
        check(t.side == 0 && t.pair == 3 && t.at.x == 3 && t.at.dir == RIGHT, "the place a pair was last seen in the hands at is not told as the count goes past it");
        check(seen.see(0, 6, false, -1, -1).pair < 0, "a count that went past two pairs at once tells one");
        seen.see(0, 0, true, 5, RIGHT);
        check(seen.see(0, 1, false, -1, -1).pair < 0, "a place no pair can be at is told");
    }
    // (3) A piece in the 13th row of the first column that the field followed has and the game does not (garbage guessed
    // there): the pair told lying with its axis there, its child in the 12th row of the second column, is found so - the
    // 13th row of the first column taken as empty before it -, not as the pair standing on the second column, which shows
    // the twelve rows alike.
    {
        Follower f;
        int64_t at = 60000;
        for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
        for (int k = 0; k < 5; ++k) f.step(tall, at++);
        Reading first = window(tall, {1, 2}, {3, 3});
        first.side[1].point[SPAWN_X][23] = 5;
        for (int k = 0; k < 3; ++k) f.step(first, at++);
        check(f.tracker.side[1].pairs == 1 && f.model[1].known, "the first pair is not seen");
        f.model[1].core.field.f.set(0, 12, GARBAGE);
        f.tell(1, 0, placement(placementId({0, RIGHT})));
        Reading landed = window(tall, {1, 2}, {3, 3});
        landed.side[1].point[1][22] = landed.side[1].point[1][23] = 4;
        for (int k = 0; k < 6; ++k) f.step(landed, at++);
        Reading next = window(landed, {3, 3}, {4, 4});
        next.side[1].point[SPAWN_X][23] = 1;
        f.step(next, at++);
        const GameField& g = f.model[1].core.field;
        check(f.model[1].followed == 0 && placementId(f.model[1].placed) == placementId({0, RIGHT}) && g.f.get(0, 12) == 5 && g.f.get(1, 12) == EMPTY,
              "the pair told, over a piece in the 13th row the game does not have, is not found so (found placement " + std::to_string(placementId(f.model[1].placed)) + ")");
    }
    // (4) The second and third columns eleven high: the pair told lying across them, read first with only its child at
    // rest in the third column - as the pair standing on the third column shows it, its axis in the 13th row -, then
    // whole with garbage come on the sixth column (the pair locked as it lay) is found as told, not with a piece in the
    // 13th row of the third column. (In rounds drawn with garbage, pairs read so went on to be planned over that piece.)
    {
        Reading low = empty;
        for (int x = 1; x <= 2; ++x)
            for (int y = 0; y < 11; ++y) low.side[1].point[x][2 * y] = low.side[1].point[x][2 * y + 1] = Cell(1 + (x + y) % 2);
        Follower f;
        int64_t at = 70000;
        for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
        for (int k = 0; k < 5; ++k) f.step(low, at++);
        Reading first = window(low, {1, 2}, {3, 3});
        first.side[1].point[SPAWN_X][23] = 5;
        for (int k = 0; k < 3; ++k) f.step(first, at++);
        check(f.tracker.side[1].pairs == 1 && f.model[1].known, "the first pair is not seen");
        f.tell(1, 0, placement(placementId({1, RIGHT})));
        Reading child = window(low, {1, 2}, {3, 3});
        child.side[1].point[2][22] = child.side[1].point[2][23] = 4;
        for (int k = 0; k < 2; ++k) f.step(child, at++);
        Reading whole = child;
        whole.side[1].point[1][22] = whole.side[1].point[1][23] = 5;
        whole.side[1].point[5][0] = whole.side[1].point[5][1] = GARBAGE;
        f.step(whole, at++);
        const GameField& g = f.model[1].core.field;
        check(f.model[1].followed == 0 && placementId(f.model[1].placed) == placementId({1, RIGHT}) && g.f.get(2, 12) == EMPTY,
              "the pair told, read first with only its child, is not found so (found placement " + std::to_string(placementId(f.model[1].placed)) + ")");
    }
    // (5) The caller told where the pair before was locked: the next pair, read lying before it is told, is not taken
    // lying yet - then it is, where told.
    {
        Follower f;
        int64_t at = 80000;
        for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
        for (int k = 0; k < 5; ++k) f.step(tall, at++);
        Reading first = window(tall, {1, 2}, {3, 3});
        first.side[1].point[SPAWN_X][23] = 5;
        for (int k = 0; k < 3; ++k) f.step(first, at++);
        f.tell(1, 0, placement(placementId({1, LEFT})));
        Reading landed = window(tall, {1, 2}, {3, 3});
        landed.side[1].point[1][22] = landed.side[1].point[1][23] = 5;
        for (int k = 0; k < 6; ++k) f.step(landed, at++);
        Reading next = window(landed, {3, 3}, {4, 4});
        next.side[1].point[SPAWN_X][23] = 1;
        for (int k = 0; k < 3; ++k) f.step(next, at++);
        check(f.tracker.side[1].pairs == 2 && f.model[1].followed == 0, "the second pair is not seen");
        // (it lies on the fourth column, eleven high: its axis in the 12th row, its child in the 13th)
        Reading lying = window(landed, {3, 3}, {4, 4});
        lying.side[1].point[3][22] = lying.side[1].point[3][23] = 1;
        for (int k = 0; k < 3; ++k) f.step(lying, at++);
        check(!f.model[1].lying, "the pair not told yet is taken lying from the screen alone");
        f.tell(1, 1, placement(placementId({3, UP})));
        f.step(lying, at++);
        check(f.model[1].lying && f.model[1].index == 1 && placementId(f.model[1].at) == placementId({3, UP}), "the pair told is not taken lying where told");
    }
    // (6) The driver begins a pair with the 13th row of the engine where its twelve rows are the followed field's - but
    // not garbage there, which the engine has only from a guess of Follower's.
    {
        GameField followed, engine;
        for (int y = 0; y < 12; ++y) followed.f.set(0, y, Cell(1 + y % 2)), followed.f.set(1, y, Cell(1 + (y + 1) % 2));
        engine = followed;
        engine.f.set(0, 12, GARBAGE), engine.f.set(1, 12, 3);
        const GameField g = Driver::hiddenFromEngine(followed, engine);
        check(g.f.get(0, 12) == EMPTY && g.f.get(1, 12) == 3, "the engine's garbage in the 13th row is taken back into the field a pair is begun with");
    }
    std::cout << "the own placements told are taken where the screen cannot tell them\n";
}

// A pair found lying on the third column is moved onto the second, and one picture of it moving draws it over the piece
// there: that picture is not taken for its lock (the pieces under it gone, as a chain takes them) once the pair is seen
// lying elsewhere, and the field followed is as the game made it when the next pair appears.
static void testMovedPairDrawnOverPiece() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 4}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [](Reading r, Pair next, Pair after) {
        for (SideRead& side : r.side) side.next[0] = next, side.next[1] = after;
        return r;
    };
    const auto put = [](Reading& r, int x, int y, Cell c) { r.side[1].point[x][2 * y] = r.side[1].point[x][2 * y + 1] = c; };
    Reading base = empty;
    put(base, 1, 0, 3);
    Follower f;
    int64_t at = 70000;
    for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
    for (int k = 0; k < 5; ++k) f.step(base, at++);
    Reading first = window(base, {1, 2}, {3, 3});
    first.side[1].point[SPAWN_X][23] = 5;
    for (int k = 0; k < 3; ++k) f.step(first, at++);
    Reading third = window(base, {1, 2}, {3, 3});
    put(third, 2, 0, 5), put(third, 2, 1, 4);
    for (int k = 0; k < 3; ++k) f.step(third, at++);
    check(f.tracker.side[1].pairs == 1 && f.model[1].lying && f.model[1].at.x == 2, "the first pair is not found lying on the third column");
    Reading moving = window(base, {1, 2}, {3, 3});
    put(moving, 1, 0, 5), put(moving, 1, 1, 4);
    f.step(moving, at++);
    Reading second = window(base, {1, 2}, {3, 3});
    put(second, 1, 1, 5), put(second, 1, 2, 4);
    for (int k = 0; k < 40; ++k) f.step(second, at++);
    for (int k = 0; k < 6; ++k) f.step(window(second, {3, 3}, {4, 4}), at++);
    Reading next = window(second, {3, 3}, {4, 4});
    next.side[1].point[SPAWN_X][23] = 1;
    f.step(next, at++);
    const GameField& g = f.model[1].core.field;
    check(f.tracker.spawned[1] && f.tracker.side[1].pairs == 2 && f.model[1].followed == 0 && f.checks == 1 && f.misses == 0 &&
              g.f.get(1, 1) == 5 && g.f.get(1, 2) == 4 && g.f.get(2, 0) == EMPTY,
          "a picture of the pair moving drawn over a piece under it is taken for its lock (misses " + std::to_string(f.misses) + ")");
}

// A pair of 2P begun as the screen showed it, read a column aside in the 13th row in the next picture (one pair in two),
// is not put right for that one picture: no more pairs go elsewhere than the AI chose than in the same rounds read
// right. (Put right for it - the picture the pair was begun from not counted as one that showed it where the engine had
// it -, pairs read upside down in the 13th row a column aside went down there: 3 of the pairs elsewhere than the AI
// chose left in 1440 rounds drawn as the real game. Not for a picture lower: Driver::begunAt.)
static void testMisreadAfterSpawn() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts clean, misread;
    for (const int every : {0, 2})
        for (const uint64_t seed : {120, 121, 122, 123}) {
            std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, every ? misread : clean,
                       {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .early = false, .misreadAfterSpawn = every});
        }
    const auto counts = [](const DriveCounts& c) {
        return std::to_string(c.hits) + " of " + std::to_string(c.locks) + " where the AI chose, " + std::to_string(c.corrected) + " pictures put right, " +
               std::to_string(c.leftAlone) + " left alone";
    };
    check(misread.locks >= 100 && misread.locks - misread.hits <= clean.locks - clean.hits + 1 && misread.leftAlone == 0,
          "a pair read a column aside after it was begun: " + counts(misread) + " (read right: " + counts(clean) + ")");
    std::cout << "a pair read a column aside after it was begun: " << counts(misread) << " (read right: " << counts(clean) << ")\n";
}

// A pair of 2P put where the AI chose, a piece of it in the 13th or 14th row, is found where it was put: the screen
// shows its twelve rows as other placements would (put upright on a column twelve high, on the sixth column or the
// fourth; lying with its child in the 13th row of the column beside, or upright with the child in the 13th row of its
// own), and the driver's engine, which put it, tells which. (Found as the first placement that showed so, the pieces it
// left in the 13th and 14th rows of another column were taken for the field's, and pairs planned on them went down a
// column short: 7 of the 9 pairs elsewhere than the AI chose in 200 rounds drawn as the real game; in these 6 rounds 9
// of 239 pairs found elsewhere, and 7 elsewhere than the AI chose.) Left: a pair lying across two columns, its axis in
// the 13th row over the sixth column, its child splitting down the fifth - on a screen that shows a part of the 13th row
// the axis is seen there before the child lands, and only the pair upright, wholly out of sight, shows the twelve rows
// so then: 1 of 242.
static void testOwnPlacementsFound() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {104, 110, 122, 153, 262, 263}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true});
    }
    const std::string counts = std::to_string(n.foundAstray) + " of " + std::to_string(n.foundPairs) + " pairs put where the AI chose found elsewhere; " +
                               std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose, " + std::to_string(n.leftAlone) + " left alone; the 13th and 14th rows " +
                               std::to_string(n.hiddenWrong) + " pieces of " + std::to_string(n.hiddenCells) + " otherwise";
    check(n.foundPairs >= 200 && n.foundAstray * 100 <= n.foundPairs && n.leftAlone == 0, "the own pairs found where they were put: " + counts);
    std::cout << "the own pairs found where they were put: " << counts << "\n";
}

// A way planned again while a quick turn's lock lasts (a second choice, a pair put right): with the engine's lock of the
// real game (realGameTiming, 7 frames) a turn pressed in that lock is not taken, and a way may press one before the turn
// it counts on; the real game, which takes turns again 4 to 7 frames after a quick turn, then turns the pair once more
// (in the rounds drawn as the real game: a pair to lie on the second column with its child to the right locked with its
// child up). The AI of the mode (Driver::prepare) presses no turn in the lock: on high fields, from every frame of a way
// in which a quick turn's lock lasts, the way to every placement locks the pair there with a lock of 3, 4, 5 and 7
// frames (without it: 731 ways of 51727 pressed a turn in the lock, and 471, 306, 204 and 0 locked elsewhere).
static void testWaysInQuickTurnLock() {
    auto agent = ai::makeAgent("x3", ai::Params{});
    const auto* placing = dynamic_cast<const ai::PlacementAgent*>(agent.get());
    check(placing && !placing->waitQuickLock, "an AI not given to the driver waits for no lock of a quick turn");
    Driver::prepare(agent.get());
    check(placing->waitQuickLock && placing->tapHold == 2, "the AI of the mode presses turns in a quick turn's lock");
    const Timing seven = realGameTiming();
    long counted[2][6] = {}; // (without, with) ways, of them pressing a turn in the lock, elsewhere with a lock of 3, 4, 5, 7
    for (const bool wait : {false, true}) {
        Rng rng(20261021, 5);
        ai::InputPlanner planner;
        planner.tapHold = 2, planner.waitQuickLock = wait;
        ai::InputPath path, again;
        long* n = counted[wait];
        for (int i = 0; i < 1000; ++i) {
            GameField g;
            for (int x = 0; x < W; ++x) addGarbage(g, x, rng.below(4) ? 9 + int(rng.below(5)) : int(rng.below(14)));
            if (g.dead()) continue;
            const unsigned legal = legalPlacements(g);
            for (int id = 0; id < PLACEMENTS; ++id) {
                if (!(legal >> id & 1) || !planner.plan(g, spawnPair(seven), placement(id), seven, 100, path)) continue;
                PairControl p = spawnPair(seven);
                for (size_t f = 0; f < path.buttons.size() && !p.locked; ++f) {
                    stepPair(p, g, path.buttons[f], seven);
                    if (!p.quickLock || p.locked) continue;
                    for (int other = 0; other < PLACEMENTS; ++other) {
                        const Placement target = placement(other);
                        if (!(legal >> other & 1) || !planner.plan(g, p, target, seven, 100, again)) continue;
                        ++n[0];
                        PairControl e = p;
                        bool early = false;
                        for (const uint8_t b : again.buttons) early = early || ((b & ~e.held & (BTN_CW | BTN_CCW)) && e.quickLock), stepPair(e, g, b, seven);
                        n[1] += early;
                        int k = 2;
                        for (const int lock : {3, 4, 5, 7}) {
                            Timing t = seven;
                            t.quickTurnLock = lock;
                            PairControl r = p;
                            r.quickLock = uint8_t(std::max(0, p.quickLock - (seven.quickTurnLock - lock))); // (the same quick turn, a shorter lock)
                            for (const uint8_t b : again.buttons)
                                if (!r.locked) stepPair(r, g, b, t);
                            n[k++] += !(r.locked && r.x == target.x && r.dir == target.dir);
                        }
                    }
                }
            }
        }
    }
    const auto text = [](const long* n) {
        return std::to_string(n[1]) + " of " + std::to_string(n[0]) + " ways planned in a quick turn's lock press a turn in it, elsewhere with a lock of 3, 4, 5, 7: " +
               std::to_string(n[2]) + ", " + std::to_string(n[3]) + ", " + std::to_string(n[4]) + ", " + std::to_string(n[5]);
    };
    const long* with = counted[1];
    check(counted[0][1] > 0 && with[0] == counted[0][0] && with[1] == 0 && with[2] + with[3] + with[4] + with[5] == 0,
          "the ways of the mode in a quick turn's lock: " + text(with) + " (without waiting: " + text(counted[0]) + ")");
    std::cout << "the ways of the mode in a quick turn's lock: " << text(with) << " (without waiting: " << text(counted[0]) << ")\n";
}

// Ways over cells of the 13th and 14th rows not sure of (InputPlanner::planSure; the AI of the mode is told them,
// Driver::tellUnsure): on high fields, the 13th and 14th rows of columns twelve high not sure of, there is a way to every
// placement plan() finds a way to, it locks the pair there on the field given, and one taken as locking it there either
// way (sure, steady) does so with each of those cells the other way.
static void testSureWays() {
    Rng rng(20261022, 7);
    const Timing timing = realGameTiming();
    ai::InputPlanner planner, plain;
    planner.tapHold = plain.tapHold = 2, planner.waitQuickLock = plain.waitQuickLock = true, planner.seenAfter = 8;
    const PairControl from = spawnPair(timing);
    long ways = 0, steadyChecked = 0;
    for (int i = 0; i < 300; ++i) {
        GameField g;
        for (int x = 0; x < W; ++x) addGarbage(g, x, x == SPAWN_X ? 6 + int(rng.below(5)) : rng.below(2) ? 12 : 7 + int(rng.below(5)));
        int h[W];
        g.heights(h);
        uint8_t u13 = 0, u14 = 0;
        for (int x = 0; x < W; ++x) {
            if (h[x] != 12) continue;
            if (rng.below(3) == 0) g.f.set(x, 12, GARBAGE);
            if (rng.below(2)) u13 |= uint8_t(1u << x);
            if (rng.below(4) == 0) u14 |= uint8_t(1u << x);
        }
        planner.unsure13 = u13, planner.unsure14 = u14;
        const unsigned legal = legalPlacements(g);
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (!(legal >> id & 1)) continue;
            const Placement target = placement(id);
            ai::InputPath a, b;
            const int64_t before = planner.sureWays + planner.steadyWays;
            const bool found = plain.plan(g, from, target, timing, 100, a);
            check(found == planner.planSure(g, from, target, timing, 100, b), "planSure finds a way where plan does not, or none where it does (field " + std::to_string(i) + ")");
            if (!found) continue;
            ++ways;
            const auto locks = [&](const GameField& on) {
                PairControl p = from;
                for (const uint8_t button : b.buttons)
                    if (!p.locked) stepPair(p, on, button, timing);
                for (int k = 0; k < 600 && !p.locked; ++k) stepPair(p, on, BTN_DOWN, timing);
                return p.locked && p.x == target.x && p.dir == target.dir;
            };
            check(locks(g), "a way of planSure does not lock the pair at its placement (field " + std::to_string(i) + ")");
            if (planner.sureWays + planner.steadyWays == before) continue;
            ++steadyChecked;
            for (int x = 0; x < W; ++x)
                for (const bool row14 : {false, true}) {
                    if (!((row14 ? u14 : u13) >> x & 1)) continue;
                    GameField other = g;
                    if (row14) other.row14[size_t(x)] = other.row14[size_t(x)] == EMPTY ? GARBAGE : EMPTY;
                    else other.f.set(x, 12, other.f.get(x, 12) == EMPTY ? GARBAGE : EMPTY);
                    check(locks(other), "a way taken as sure does not lock the pair at its placement with a cell the other way (field " + std::to_string(i) + ")");
                }
        }
    }
    const std::string counts = std::to_string(ways) + " ways: " + std::to_string(planner.sureWays) + " sure, " + std::to_string(planner.steadyWays) + " steady, " +
                               std::to_string(planner.probingWays) + " probing, " + std::to_string(planner.seenWays) + " seen, " + std::to_string(planner.blindWays) + " blind";
    check(ways > 0 && planner.steadyWays > 0 && steadyChecked == planner.sureWays + planner.steadyWays, "ways over cells not sure of: " + counts);
    std::cout << "ways over cells of the 13th and 14th rows not sure of: " << counts << "\n";
}

// A pair upside down, its axis turned up into the 13th row, its child alone in the 12th row: read as it is while it is
// followed in hand (readPair, upsideDown: on rounds drawn as the real game the pair was lost so after a quick turn, and
// not seen again as it came down), a pair of one colour as before (its child above the screen), and no pair of
// another piece.
static void testUpsideDownPair() {
    SideRead side;
    for (auto& column : side.point)
        for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
    side.point[3][22] = side.point[3][23] = 2;
    const GameField under;
    PairSeen before;
    before.seen = true, before.at.x = 3, before.at.y = 11, before.at.dir = UP, before.colors = {1, 2};
    const PairSeen down = readPair(side, under, {1, 2}, &before, true);
    check(down.seen && down.axisHidden && down.at.x == 3 && down.at.y == 12 && down.at.dir == DOWN && down.colors.axis == 1 && down.colors.child == 2,
          "a pair upside down, its axis above the screen, is not read so");
    check(!readPair(side, under, {1, 2}).seen, "a pair upside down is read where pairs are not followed in hand");
    const PairSeen one = readPair(side, under, {2, 2}, &before, true);
    check(one.seen && one.childHidden && !one.axisHidden && one.at.dir == UP && one.at.y == 11, "a pair of one colour, its child above the screen, is not read as before");
    check(!readPair(side, under, {3, 1}, &before, true).seen, "a piece of no colour of the pair is read as the pair upside down");
    PairSeen away = before;
    away.at.x = 1;
    check(!readPair(side, under, {1, 2}, &away, true).seen, "a piece two columns from where the pair was seen is read as the pair upside down");
    std::cout << "a pair upside down, its axis above the screen, is read as it is while followed in hand\n";
}

// Garbage in the 13th row of columns twelve high that Follower is not sure of and takes for empty (DriveScenario::
// hiddenGarbage): the AI of the mode plans its ways with those cells (InputPlanner::planSure) and a picture can tell
// them (Driver::explain). Not worse than with them taken as they are, and no pair left alone.
static void testUnsureCells() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts on, off;
    for (const bool ways : {true, false})
        for (uint64_t seed = 120; seed < 126; ++seed) {
            std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, ways ? on : off, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .unsureWays = ways, .hiddenGarbage = true});
        }
    const auto counts = [](const DriveCounts& c) {
        return std::to_string(c.hits) + " of " + std::to_string(c.locks) + " where the AI chose, " + std::to_string(c.leftAlone) + " left alone, the 13th and 14th rows " +
               std::to_string(c.hiddenWrong) + " pieces of " + std::to_string(c.hiddenCells) + " otherwise; " + unsureWays(c);
    };
    check(on.leftAlone == 0 && off.leftAlone == 0 && (on.locks - on.hits) * off.locks <= (off.locks - off.hits) * on.locks + on.locks / 50,
          "garbage hidden in the 13th row: " + counts(on) + "; taken as it is " + counts(off));
    std::cout << "garbage hidden in the 13th row: " << counts(on) << "; the cells taken as they are " << counts(off) << "\n";
}

// The real game takes no turn for some frames after a quick turn: of the pairs of its records that turned quickly and
// were turned again 4 frames after, none was turned (the engine's quickTurnLock 3 turned them), and two turned 8 frames
// after were. The rounds of testModeUsesThirteenthRow and more (in copies of the tests with the noise of other streams
// 4 to 7 pairs turned quickly in 12 rounds) drawn with no turn taken for 4 and for 7 frames after a quick turn: nine
// pairs turned quickly in ten at least go where the AI chose, the last pair of a round lost not counted (in 18 rounds,
// with the noise of four streams: 11 to 18 pairs, all of them where the AI chose but one, whose way the AI planned on a
// 13th row of its field other than the driver's engine has - a pair before put into the 13th and 14th rows was taken by
// Follower as put in another column -; turned again 4 frames after a quick turn, 0 of 8).
static void testTurnAfterQuickTurn() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    for (const int lock : {3, 4, 5, 7}) {
        DriveCounts n;
        for (uint64_t seed = 120; seed < 138; ++seed) {
            std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .quickTurnLock = lock});
        }
        const std::string counts = "no turn for " + std::to_string(lock) + " frames after a quick turn: " + std::to_string(n.quickHits) + " of " +
                                   std::to_string(n.quickLocks) + " pairs turned quickly (" + std::to_string(n.quickLost) + " of the others the last of a round lost) and " +
                                   std::to_string(n.hits) + " of " + std::to_string(n.locks) + " in all where the AI chose, " + std::to_string(n.leftAlone) + " left alone, " +
                                   std::to_string(n.quickEarly) + " turns taken in " + std::to_string(n.quickEarlyPairs) + " pairs sooner after a quick turn than the engine takes one";
        // (85%: with pairs begun early the rounds go otherwise, and one more pair turned quickly over a field twelve high,
        //  begun as the screen showed it, went a column short - 16 of 18 with the lock of 7, 15 of 16 with no pair begun
        //  early)
        check(n.quickLocks >= 5 && (n.quickHits + n.quickLost) * 100 >= n.quickLocks * 85 && n.leftAlone == 0 && n.hits * 100 >= n.locks * 98, counts);
        std::cout << counts << "\n";
    }
    // A round in which a turn pressed in the engine's lock was taken (a light as one pair in three appears, no turn for 3
    // frames after a quick turn): the AI of the mode presses none in it (without waiting for the lock, the one pair turned
    // quickly took such a turn and locked elsewhere than the AI chose, 36 of 37 pairs where it chose). (With the noise of
    // another stream a pair turned quickly there locked a column short, kicked from a piece in the 13th row of the
    // engine's field that the round did not have: not counted here.)
    // (that round as it was found, no pair begun early - begun early, its pairs go elsewhere and none is turned quickly -,
    //  and rounds with pairs begun early)
    DriveCounts lit, litEarly;
    const auto litRound = [&](uint64_t seed, DriveCounts& n, bool early) {
        auto a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .litAsAppears = 50, .quickTurnLock = 3,
                             .early = early});
    };
    // (rounds of more seeds with no pair begun early: the notice reckoned otherwise, that round went otherwise and turned no
    //  pair quickly)
    for (uint64_t seed = 120; seed < 132; ++seed) litRound(seed, lit, false);
    for (const uint64_t seed : {120, 121, 122, 123, 124, 125}) litRound(seed, litEarly, true);
    const auto litCounts = [](const DriveCounts& c) {
        return std::to_string(c.quickHits) + " of " + std::to_string(c.quickLocks) + " pairs turned quickly and " + std::to_string(c.hits) + " of " + std::to_string(c.locks) +
               " in all where the AI chose, " + std::to_string(c.quickEarly) + " turns taken sooner after a quick turn than the engine takes one, " + std::to_string(c.leftAlone) +
               " left alone";
    };
    const std::string counts = "lit as pairs appear, no turn for 3 frames after a quick turn: " + litCounts(lit) + "; with pairs begun early " + litCounts(litEarly);
    check(lit.quickLocks > 0 && lit.quickEarly == 0 && lit.leftAlone == 0 && litEarly.quickLocks > 0 && litEarly.quickEarly == 0 && litEarly.leftAlone == 0, counts);
    std::cout << counts << "\n";
}

// The driver called twice in a frame of the clock: a tap the first call gave - the last of a way, as the engine locks the
// pair - is held on in the second (on the real game the second call held the down button only, the turn lasted part of a
// frame and the game did not take it: a pair to go down with its child below locked with its child to the left).
static void testTapsNotTakenBack() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n, once;
    for (const uint64_t seed : {120, 121, 122, 123})
        for (const int twice : {3, 0}) {
            auto a = ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, twice ? n : once, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .twiceOneIn = twice});
        }
    const std::string counts = std::to_string(n.hits) + " of " + std::to_string(n.locks) + " pairs where the AI chose; called once a frame " + std::to_string(once.hits) +
                               " of " + std::to_string(once.locks);
    // (of the rounds drawn otherwise, 159 of 160 or 160 of 161 either way)
    check(n.locks - n.hits <= once.locks - once.hits + 1 && n.hits * 100 >= n.locks * 98 && once.hits * 100 >= once.locks * 98 && n.leftAlone == 0,
          "the driver called twice in a frame now and then: " + counts);
    std::cout << "the driver called twice in a frame now and then: " << counts << "\n";
}

// A pair turned (and moved) is read in one picture where it is not, as it turns - a column back, a row higher, its child
// up - and then not at all for some frames. One picture puts nothing right: on the real game, put right for such a
// picture, a pair the game had turned was turned once more and went down upright (8 pairs in a record, 7 of them of one
// colour); of the pictures that put a pair right in its record and were followed by no picture of the pair for three
// frames, 10 of 26 ended so.
static void testOnePictureOff() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n, plain;
    // (twelve rounds: a pair begun early is moved in its first frames, which draw no such picture - 41 or 42 in six rounds,
    //  45 to 56 in eight; 32 to 36 in eight with the pairs begun by the window too)
    for (const uint64_t seed : {120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131})
        for (const int glitch : {4, 0}) {
            auto a = ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, glitch ? n : plain, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true,
                                                  .glitchAfterTurn = glitch});
        }
    const std::string counts = std::to_string(n.glitches) + " such pictures (" + std::to_string(n.glitchesRead) + " read so), " + std::to_string(n.hits) + " of " + std::to_string(n.locks) +
                               " pairs where the AI chose (pictures put right " + std::to_string(n.corrected) + "); drawn without them " + std::to_string(plain.hits) +
                               " of " + std::to_string(plain.locks) + " (put right " + std::to_string(plain.corrected) + ")";
    // (the pictures are read as drawn, and none of them puts a pair right; of the rounds drawn otherwise, 225 of 225 to 227
    //  of 228 with them, 225 of 226 to 230 of 231 without)
    // (one picture put right more: with the noise of another stream a pair high in a field nearly full, the 13th row
    //  not sure of, was turned with a kick in the engine and not in the round, and put right for it - no picture drawn so)
    check(n.glitches >= 40 && n.glitchesRead * 10 >= n.glitches * 9 && n.corrected <= plain.corrected + 1 && n.locks - n.hits <= plain.locks - plain.hits + 1 &&
              n.hits * 100 >= n.locks * 98 && plain.hits * 100 >= plain.locks * 98 && n.leftAlone == 0,
          "one picture off as a pair turns: " + counts);
    std::cout << "one picture off as a pair turns: " << counts << "\n";
}

// Words the screen draws over the field and leaves there read as pieces in a clear reading, and the pairs that come
// behind them are not seen. None of those pairs may be left alone.
static void testCoveredField() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {120, 121}) {
        auto a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .coveredFrom = 600});
    }
    check(n.locks >= 20 && n.leftAlone == 0, "with words over the field of 2P: " + std::to_string(n.leftAlone) + " pairs left alone in " + std::to_string(n.locks) + " locks");
    check(n.downAtSpawn == 0, "with words over the field of 2P: " + std::to_string(n.downAtSpawn) + " pairs took the previous pair's down button");
    std::cout << "words over the field of 2P: no pair left alone in " << n.locks << " locks\n";
}

// Words over the field (still pieces above where pairs appear, read clear) hide the pairs that come, and the window
// shows two pairs alike. Three pictures of the window read otherwise look like the window moving on; the window moving on
// after them must still begin a pair (on the real game something crossed the window of 2P for two pictures, and no
// pair of 2P was begun after it to the end of the round; three pictures read so in a row are a window standing still).
static void testWindowAlikeUnderWords() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 5}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    Driver d;
    std::vector<int> waits;
    d.agent = std::make_unique<EarlyAgent>(&waits);
    d.lag = 5, d.takeLag = false;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k, ++at) f.step(r, at), d.tick(f, at);
    };
    run(empty, 40);
    Reading first = empty;
    first.side[1].next[0] = {1, 2}, first.side[1].next[1] = {3, 3};
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, 1);
    check(d.played == 1, "the first pair under the words was not begun");
    Reading words = empty;
    words.side[1].next[0] = {1, 2}, words.side[1].next[1] = {3, 3};
    for (int x = 1; x <= 4; ++x)
        for (int k = 16; k <= 20; ++k) words.side[1].point[x][k] = 4;
    run(words, 120);
    check(!d.playing(), "the engine did not put the first pair under the words");
    // (the window moves on as a pair comes: two pictures of it not read, then the new pairs)
    const auto moveOn = [&](Pair a, Pair b) {
        Reading moving = words;
        moving.side[1].nextRead[0] = moving.side[1].nextRead[1] = false;
        run(moving, 2);
        words.side[1].next[0] = a, words.side[1].next[1] = b;
    };
    moveOn({3, 3}, {3, 3});
    const int second = d.played;
    run(words, 12);
    check(d.played == second + 1, "the second pair under the words was not begun");
    run(words, 120);
    Reading crossed = words;
    crossed.side[1].next[1] = {1, 4};
    run(crossed, 3);
    run(words, 120);
    const int third = d.played;
    moveOn({3, 3}, {1, 4});
    run(words, 12);
    check(d.played > third, "after the window was read otherwise for three pictures, the pair that came under the words was not begun");
    std::cout << "a window of two pairs alike read otherwise for three pictures: the pair that comes after it is begun\n";
}

// A pair over a gap: its child on a higher column, its axis in the air over a lower one (turned on the ground, before it
// locks and splits). One piece more than the field it appeared over is at rest, which a placement with the other piece
// in the 13th row of the higher column fits too - but the screen shows the other piece in the air. So too with the pair
// let go by Tracker before (a picture read wrong under it). Once that piece has come down the pair is found where it was
// put.
static void testPairOverAGap() {
    for (const bool letGo : {false, true}) {
        Reading empty;
        for (SideRead& side : empty.side) {
            for (auto& column : side.point)
                for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
            side.next[0] = {5, 4}, side.next[1] = {1, 2};
            side.nextRead[0] = side.nextRead[1] = true;
        }
        Follower f;
        int64_t at = 50000;
        for (int k = 0; k < f.tracker.roundGap + 5; ++k) f.step(empty, at++);
        // 2P's field: the third column eight high, the fourth eleven (colours in turn: nothing clears).
        Reading base = empty;
        for (int y = 0; y < 8; ++y) base.side[1].point[2][2 * y] = base.side[1].point[2][2 * y + 1] = Cell(1 + y % 2);
        for (int y = 0; y < 11; ++y) base.side[1].point[3][2 * y] = base.side[1].point[3][2 * y + 1] = Cell(2 - y % 2);
        for (int k = 0; k < 5; ++k) f.step(base, at++);
        for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
        Reading first = base;
        first.side[1].point[SPAWN_X][23] = 5;
        for (int k = 0; k < 3; ++k) f.step(first, at++);
        check(f.tracker.side[1].pairs == 1, "the pair over a gap does not appear");
        const std::string how = letGo ? " (let go by Tracker)" : "";
        if (letGo) {
            // The top of the fourth column read otherwise, the pair not seen: Tracker lets the pair go.
            Reading wrong = base;
            wrong.side[1].point[3][21] = 3;
            for (int k = 0; k < 2; ++k) f.step(wrong, at++);
            check(!f.tracker.side[1].inHand, "the pair over a gap is not let go");
        }
        // In the 12th row, its child to the right on the fourth column, its axis over the third.
        Reading over = base;
        over.side[1].point[2][22] = over.side[1].point[2][23] = 5;
        over.side[1].point[3][22] = over.side[1].point[3][23] = 4;
        for (int k = 0; k < 4; ++k) f.step(over, at++);
        check(letGo || f.tracker.side[1].pair.seen, "the pair over a gap is not seen");
        check(!f.model[1].lying, "a pair over a gap, its axis in the air, is taken as lying with a piece in the 13th row" + how);
        // The axis comes down on the third column: the pair was put there with its child to the right.
        Reading split = base;
        split.side[1].point[2][16] = split.side[1].point[2][17] = 5;
        split.side[1].point[3][22] = split.side[1].point[3][23] = 4;
        for (int k = 0; k < 4; ++k) f.step(split, at++);
        check(f.model[1].lying && f.model[1].at.x == 2 && f.model[1].at.dir == RIGHT, "the pair split over a gap is not found where it was put" + how);
    }
    std::cout << "a pair over a gap, a piece of it in the air, is not taken as lying, followed or let go; split, it is found where it was put\n";
}

// A pair read lying where it locks is lifted again by a turn on its way, Tracker lets it go on a picture of the turn
// (the piece turning drawn over the column beside it) and Follower takes it as put: the next clear pictures show it in
// the air. The down button is held again until nothing of a colour is above the pieces at rest, and let go then.
static void testLiftedAfterLying() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 4}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    Driver d;
    std::vector<int> waits;
    d.agent = std::make_unique<EarlyAgent>(&waits);
    d.lag = 5, d.takeLag = false;
    int64_t at = 50000;
    std::vector<uint8_t> sent;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k, ++at) f.step(r, at), sent.push_back(d.tick(f, at));
    };
    run(empty, 40);
    // 2P's field: three pieces of 5 in the first column (the engine puts the pair there, its first placement, and
    // clears them: it does not foresee the next pair soon), the third column eight high, the fourth nine.
    Reading base = empty;
    for (int y = 0; y < 3; ++y) base.side[1].point[0][2 * y] = base.side[1].point[0][2 * y + 1] = 5;
    for (int y = 0; y < 8; ++y) base.side[1].point[2][2 * y] = base.side[1].point[2][2 * y + 1] = Cell(1 + y % 2);
    for (int y = 0; y < 9; ++y) base.side[1].point[3][2 * y] = base.side[1].point[3][2 * y + 1] = Cell(2 - y % 2);
    run(base, 5);
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, 1);
    check(d.played == 1 && d.playing(), "the pair to be lifted was not begun");
    Reading hidden = first;
    hidden.side[1].unsure = 1;
    for (int k = 0; k < 100 && d.playing(); ++k) hidden.side[0].unsure = k / 2 % 2, run(hidden, 1); // (the other side goes on moving)
    check(!d.playing(), "the engine did not lock the pair to be lifted");
    // Upright on the third column, its child down.
    Reading lying = base;
    lying.side[1].point[2][16] = lying.side[1].point[2][17] = 4;
    lying.side[1].point[2][18] = lying.side[1].point[2][19] = 5;
    run(lying, 2);
    check(f.model[1].lying && f.model[1].at.x == 2 && f.model[1].at.dir == DOWN, "the pair lying upright on the third column is not found");
    // Turned: kicked up a row, its child drawn over the top of the fourth column.
    Reading turning = base;
    turning.side[1].point[2][20] = turning.side[1].point[2][21] = 5;
    turning.side[1].point[3][17] = 4;
    run(turning, 2);
    check(!f.tracker.side[1].inHand && f.model[1].followed == 0, "the pair is not let go and taken as put on the pictures of its turn");
    // Upright again, a row above where it lay.
    Reading lifted = base;
    lifted.side[1].point[2][18] = lifted.side[1].point[2][19] = 4;
    lifted.side[1].point[2][20] = lifted.side[1].point[2][21] = 5;
    const size_t from = sent.size();
    run(lifted, 20);
    int alone = 0, most = 0;
    for (size_t i = from; i < sent.size(); ++i) alone = sent[i] ? 0 : alone + 1, most = std::max(most, alone);
    check(sent[from + 2] & BTN_DOWN && most < 3, "a pair lifted into the air after it was taken as put took no button for " + std::to_string(most) + " frames");
    // Down where it lay: let go.
    const size_t landed = sent.size();
    run(lying, 3);
    check(sent[landed + 1] == 0 && sent[landed + 2] == 0, "the down button is held on after the pair lifted lies again");
    // A piece of a colour in the air over the sixth column, the pair at rest where it was put (on the real game pieces
    // of a chain Follower did not reckon, with the pair at rest, were pressed down on into the next pair): nothing is
    // pressed.
    Reading other = lying;
    other.side[1].point[5][10] = other.side[1].point[5][11] = 3;
    const size_t still = sent.size();
    run(other, 6);
    bool pressed = false;
    for (size_t i = still; i < sent.size(); ++i) pressed = pressed || sent[i];
    check(!pressed, "the down button is pressed again for a piece in the air with the pair at rest where it was put");
    std::cout << "a pair lifted into the air after it was taken as put is held down again until it lies\n";
}

// A pair lying with its child in the 13th row is turned by a button on its way: its child comes down beside it, in the
// air over a lower column. The pair no longer lies where it locks and the down button is held again (on the real game
// such a pair lay 28 frames before it locked); split, it lies where it was put and the button is let go.
static void testTurnedOverAGap() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 4}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Follower f;
    Driver d;
    std::vector<int> waits;
    d.agent = std::make_unique<EarlyAgent>(&waits);
    d.lag = 5, d.takeLag = false;
    int64_t at = 50000;
    std::vector<uint8_t> sent;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k, ++at) f.step(r, at), sent.push_back(d.tick(f, at));
    };
    run(empty, 40);
    // 2P's field: three pieces of 5 in the first column (the engine puts the pair there and clears them), the second
    // column eleven high, the third eight.
    Reading base = empty;
    for (int y = 0; y < 3; ++y) base.side[1].point[0][2 * y] = base.side[1].point[0][2 * y + 1] = 5;
    for (int y = 0; y < 11; ++y) base.side[1].point[1][2 * y] = base.side[1].point[1][2 * y + 1] = Cell(1 + y % 2);
    for (int y = 0; y < 8; ++y) base.side[1].point[2][2 * y] = base.side[1].point[2][2 * y + 1] = Cell(2 - y % 2);
    run(base, 5);
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, 1);
    check(d.played == 1 && d.playing(), "the pair to be turned was not begun");
    Reading hidden = first;
    hidden.side[1].unsure = 1;
    for (int k = 0; k < 100 && d.playing(); ++k) hidden.side[0].unsure = k / 2 % 2, run(hidden, 1); // (the other side goes on moving)
    check(!d.playing(), "the engine did not lock the pair to be turned");
    // On the second column in its 12th row, its child up in the 13th.
    Reading lying = base;
    lying.side[1].point[1][22] = lying.side[1].point[1][23] = 5;
    run(lying, 3);
    check(f.model[1].lying && f.model[1].at.x == 1 && f.model[1].at.dir == UP, "the pair lying with its child in the 13th row is not found");
    check(sent.back() == 0, "the down button is held on the pair lying with its child in the 13th row");
    // One picture with a piece of a colour over the third column (a light beginning over the field): lying still.
    Reading turned = lying;
    turned.side[1].point[2][22] = turned.side[1].point[2][23] = 4;
    run(turned, 1);
    check(f.model[1].lying && f.model[1].at.x == 1 && f.model[1].at.dir == UP, "one picture with a piece in the air takes the pair lying out of the 13th row");
    run(lying, 2);
    // Turned: its child to the right, in the air over the third column.
    const size_t from = sent.size();
    run(turned, 12);
    int alone = 0, most = 0;
    for (size_t i = from; i < sent.size(); ++i) alone = sent[i] ? 0 : alone + 1, most = std::max(most, alone);
    check(!f.model[1].lying, "the pair turned over a gap is taken as lying still");
    check(sent[from + 2] & BTN_DOWN && most < 3, "the pair turned over a gap took no button for " + std::to_string(most) + " frames");
    // Split: its child on the third column.
    Reading split = lying;
    split.side[1].point[2][16] = split.side[1].point[2][17] = 4;
    const size_t landed = sent.size();
    run(split, 3);
    check(f.model[1].lying && f.model[1].at.x == 1 && f.model[1].at.dir == RIGHT, "the pair turned and split is not found where it was put");
    check(sent[landed + 1] == 0 && sent[landed + 2] == 0, "the down button is held on after the pair turned over a gap lies");
    // A chain Follower did not reckon: two pieces of the third column under the child clear, the child in the air above
    // them. No pair is in the air: nothing is pressed (held, the button went on to the next pair).
    Reading chain = split;
    for (int k = 12; k < 16; ++k) chain.side[1].point[2][k] = EMPTY;
    const size_t popped = sent.size();
    run(chain, 10);
    bool pressed = false;
    for (size_t i = popped; i < sent.size(); ++i) pressed = pressed || sent[i];
    check(!pressed, "the down button is pressed again in a chain that was not reckoned");
    std::cout << "a pair lying with its child in the 13th row, turned over a gap, is held down again until it has split\n";
}

// The words of an all clear, read as pieces standing still in the air over an empty field (WORDS), are no pieces: the
// pair that comes under them is counted where pairs appear and seen in play, a pair in front of them is seen where it
// is, garbage that rises to them does not take them into the pieces at rest, and once they are gone a piece of their
// colour there is a piece.
static void testWordsRead() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {4, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    // (the words `below` points lower than they stand)
    const auto wordsAt = [&](int below) {
        Reading r = empty;
        for (int k = 16; k <= 20; ++k)
            for (int x = 0; x < W; ++x)
                if (const char w = WORDS[k - 16][x]; w != '.') r.side[1].point[x][k - below] = w == 'g' ? GARBAGE : Cell(w - '0');
        return r;
    };
    const Reading words = wordsAt(0);
    // (a piece of `cell` in column x whose lower point is k)
    const auto put = [](Reading& r, int x, int k, Cell cell) { r.side[1].point[x][k] = r.side[1].point[x][k + 1] = cell; };
    Tracker t;
    int64_t at = 1000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, 40);
    const int rounds = t.rounds;
    // (they come up from below as they appear, their points read as other pieces of them first; a piece passes in front
    //  of them as they stand)
    for (int below = 3; below > 0; --below) run(wordsAt(below), 4);
    Reading passing = words;
    put(passing, 1, 17, 3);
    run(words, 40), run(passing, 10), run(words, 40);
    check(t.rounds == rounds, "words standing over an empty field were taken for the screen before a round");
    Reading first = words;
    first.side[1].point[SPAWN_X][23] = 4;
    run(first, 1);
    check(t.spawned[1] && t.side[1].pairs == 1, "a pair that appeared under the words was not counted");
    Reading moved = words;
    put(moved, 0, 12, 4), put(moved, 0, 14, 1);
    run(moved, 1);
    check(t.side[1].pair.seen && t.side[1].pair.at.x == 0 && t.side[1].pair.at.y == 6, "a pair under the words was not seen in play");
    // (a piece falling by itself in front of the words' columns covers a point for 26 frames: it is no words)
    for (int k = 11; k >= 9; --k) {
        Reading falling = words;
        put(falling, 0, k, 3);
        run(falling, 13);
    }
    check(t.side[1].words.at[0][10] == EMPTY, "a piece falling by itself was taken for the words");
    // (the pair in front of the words, its red child over a point of the words read red)
    Reading front = words;
    put(front, 0, 18, 4), put(front, 1, 18, 1);
    run(front, 1);
    check(t.side[1].pair.seen && t.side[1].pair.at.x == 0 && t.side[1].pair.at.y == 9 && !t.side[1].pair.at.upper && t.side[1].pair.at.dir == RIGHT,
          "a pair in front of the words was not seen where it is");
    // Garbage risen to the words: in column 3 up to the 9th row (the words above it read yellow), in column 4 up to the
    // 10th (its point of the words read as garbage covered by garbage).
    Reading risen = words;
    for (int k = 0; k < 18; ++k) risen.side[1].point[2][k] = GARBAGE;
    for (int k = 0; k < 20; ++k) risen.side[1].point[3][k] = GARBAGE;
    run(risen, 3);
    int h[W];
    t.side[1].resting.heights(h);
    check(h[2] == 9 && h[3] == 10, "garbage risen to the words: " + std::to_string(h[2]) + " and " + std::to_string(h[3]) + " pieces at rest in columns 3 and 4, not 9 and 10");
    // The words gone: a yellow piece where they read yellow is a piece.
    Reading gone = empty;
    for (int k = 0; k < 16; ++k) gone.side[1].point[1][k] = GARBAGE;
    run(gone, 3);
    put(gone, 1, 16, 4);
    run(gone, 3);
    t.side[1].resting.heights(h);
    check(h[1] == 9, "a yellow piece where the words were is not taken into the pieces at rest");
    std::cout << "the words of an all clear over the field: no pieces; the pairs under them and in front of them seen\n";
}

// The words read empty for a while, and again over columns 2 to 5 eight high, right on top of them: no point under them
// is empty. They are the words all the same, and a pair that appears is counted. (Taken for pieces in the air, as no
// piece is that stands, the field never stood still and no pair was counted to the end of the round, in a round drawn
// with the words behind the pieces after a chain had brought the columns down to them; on the real game points of the
// words read empty for up to 444 readings in a row.)
static void testWordsOverAStack() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {4, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto withWords = [&](Reading r) {
        for (int k = 16; k <= 20; ++k)
            for (int x = 0; x < W; ++x)
                if (const char w = WORDS[k - 16][x]; w != '.') r.side[1].point[x][k] = w == 'g' ? GARBAGE : Cell(w - '0');
        return r;
    };
    Tracker t;
    int64_t at = 1000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, 40);
    run(withWords(empty), 80);
    check(t.side[1].words.any, "the words over an empty field are not taken for the words");
    // Columns 2 to 5 eight high, of colours in turn (nothing clears), the words read empty over them, then again.
    Reading stack = empty;
    for (int x = 1; x <= 4; ++x)
        for (int y = 0; y < 8; ++y) stack.side[1].point[x][2 * y] = stack.side[1].point[x][2 * y + 1] = Cell(1 + (x + y) % 3);
    run(stack, 5);
    const Reading over = withWords(stack);
    run(over, 100);
    check(t.side[1].loose == 0, "the words right on top of columns eight high are taken for " + std::to_string(t.side[1].loose) + " points of pieces in the air");
    const int before = t.side[1].pairs;
    Reading first = over;
    first.side[1].point[SPAWN_X][23] = 4;
    run(first, 1);
    check(t.spawned[1] && t.side[1].pairs == before + 1, "a pair that appeared with the words right on top of the columns was not counted");
    std::cout << "the words right on top of the columns under them: the words, and the pair that appears counted\n";
}

// A column stacked up through the words, a yellow piece of it right where the words read yellow, pieces of other
// colours right under it and right over it: the words are behind the pieces, and a stack shows nothing of them between
// two of its pieces - that piece is a piece. (Taken for the words, the pieces over it were in the air as a pair, of the
// colours of the pair that came: it was counted as a pair seen late, the driver turned it and held it down where it
// appeared, and 2P lost the round, in a round drawn with the words behind the pieces and the field nearly full.)
static void testWordsInAStack() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {4, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    // (the words behind the pieces: drawn where nothing else is)
    const auto withWords = [&](Reading r) {
        for (int k = 16; k <= 20; ++k)
            for (int x = 0; x < W; ++x)
                if (const char w = WORDS[k - 16][x]; w != '.' && r.side[1].point[x][k] == EMPTY) r.side[1].point[x][k] = w == 'g' ? GARBAGE : Cell(w - '0');
        return r;
    };
    // (the column of the words with a yellow point of them at both points of one cell, and the cell)
    int column = -1, cell = -1;
    for (int x = 0; x < W && column < 0; ++x)
        for (int y = 8; y <= 9 && column < 0; ++y)
            if (WORDS[2 * y - 16][x] == '4' && WORDS[2 * y + 1 - 16][x] == '4') column = x, cell = y;
    check(column >= 0, "the words have no cell of yellow at both its points");
    Tracker t;
    int64_t at = 1000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, 40);
    run(withWords(empty), 80);
    check(t.side[1].words.any, "the words over an empty field are not taken for the words");
    const int before = t.side[1].pairs;
    // That column twelve high: red and blue in turn, the yellow piece in the cell of the words.
    Reading stack = empty;
    for (int y = 0; y < 12; ++y) {
        const Cell c = y == cell ? Cell(4) : Cell(1 + 2 * (y % 2));
        stack.side[1].point[column][2 * y] = stack.side[1].point[column][2 * y + 1] = c;
    }
    run(withWords(stack), 30);
    int h[W];
    t.side[1].resting.heights(h);
    check(h[column] == 12 && t.side[1].loose == 0 && t.side[1].pairs == before,
          "a column twelve high through the words, a yellow piece of it where they read yellow: " + std::to_string(h[column]) + " pieces at rest, " +
              std::to_string(t.side[1].loose) + " points in the air, " + std::to_string(t.side[1].pairs - before) + " pairs counted");
    // So too with the piece above it yellow, where the words do not read yellow: the two read as one run of yellow, its
    // lowest points the words'. (Taken for the words, the two pieces above them stood over a gap, and were taken for a
    // pair seen late, of the colours of the pair that came, in a round drawn so.)
    {
        int col = -1;
        for (int x = 0; x < W && col < 0; ++x)
            if (WORDS[0][x] == '4' && WORDS[1][x] == '4' && !(WORDS[2][x] == '4' && WORDS[3][x] == '4')) col = x;
        check(col >= 0, "the words have no cell of yellow at both its points under one that is not");
        Tracker u;
        int64_t uat = 1000;
        for (int k = 0; k < 40; ++k) u.step(empty, uat++);
        for (int k = 0; k < 80; ++k) u.step(withWords(empty), uat++);
        Reading high = empty;
        for (int y = 0; y < 11; ++y) {
            const Cell c = y == 8 || y == 9 ? Cell(4) : Cell(1 + 2 * (y % 2));
            high.side[1].point[col][2 * y] = high.side[1].point[col][2 * y + 1] = c;
        }
        for (int k = 0; k < 30; ++k) u.step(withWords(high), uat++);
        u.side[1].resting.heights(h);
        check(h[col] == 11 && u.side[1].loose == 0, "a column through the words, two yellow pieces of it the lower where they read yellow: " + std::to_string(h[col]) +
                                                        " pieces at rest, " + std::to_string(u.side[1].loose) + " points in the air");
    }
    std::cout << "a column stacked through the words: its piece where the words read alike is a piece\n";
}

// A pair kept where pairs appear (the columns beside it twelve high) and turned there over and over: a quick turn takes
// its axis up into the hidden 13th row, its child below it showing where pairs appear, of the colour of the next pair's
// axis. The window has not moved on: no pair has come, and none is counted. (Counted, the driver began a pair the game
// did not have, the pair in play still in the air, in a round drawn with the field nearly full.)
static void testNoPairWithoutTheWindow() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    // 2P's field: the second and fourth columns twelve high, the third eleven (colours in turn: nothing clears).
    Reading base = empty;
    for (const int x : {1, 3})
        for (int y = 0; y < 12; ++y) base.side[1].point[x][2 * y] = base.side[1].point[x][2 * y + 1] = Cell(1 + (x + y) % 3);
    for (int y = 0; y < 11; ++y) base.side[1].point[2][2 * y] = base.side[1].point[2][2 * y + 1] = Cell(2 + y % 2);
    run(base, 5);
    // (the window moves on before the pair appears)
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    run(base, 4);
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, 1);
    check(t.side[1].pairs == 1, "the pair where pairs appear is not counted");
    run(first, t.pairGap + 2);
    // Turned over: its axis in the 13th row, its child (1, as the next pair's axis) where the axis was.
    Reading turned = base;
    turned.side[1].point[SPAWN_X][23] = 1;
    run(turned, 10);
    check(t.side[1].pairs == 1, "a pair turned over where pairs appear, the window not moved on, is counted again: " + std::to_string(t.side[1].pairs) + " pairs");
    std::cout << "a pair turned over where pairs appear, the window not moved on: no other pair counted\n";
}

// A window read otherwise for a few readings, as a light passes over it, and then as it stood has not moved on, and the
// tail of the move that came with a pair is no move for the pair after it: pieces of a chain seen where pairs appear are
// no pair. (Counted, the pairs after it were numbered a place out on the real game.) A window that stands otherwise is one
// that moved on, and so is one of a pair of one colour that reads as it stood: the next pair is counted.
static void testLightOverTheWindow() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    for (const int light : {2, 1, 0}) { // (a light that makes it read as another pair, one that leaves it unread, none)
        Tracker t;
        int64_t at = 50000;
        const auto run = [&](const Reading& r, int frames) {
            for (int k = 0; k < frames; ++k) t.step(r, at++);
        };
        run(empty, t.roundGap + 5);
        Reading base = empty;
        for (const int x : {1, 3})
            for (int y = 0; y < 12; ++y) base.side[1].point[x][2 * y] = base.side[1].point[x][2 * y + 1] = Cell(1 + (x + y) % 3);
        for (int y = 0; y < 11; ++y) base.side[1].point[2][2 * y] = base.side[1].point[2][2 * y + 1] = Cell(2 + y % 2);
        run(base, 5);
        for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
        Reading first = base;
        first.side[1].point[SPAWN_X][23] = 5;
        // (the pair appears as the window stops: it reads standing two readings after)
        run(first, 1);
        check(t.side[1].pairs == 1, "the pair for the light over the window is not counted");
        run(first, t.pairGap + 2);
        // (put: the pair lies in the first column)
        Reading put = base;
        for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
        run(put, 5);
        if (light) {
            Reading lit = put;
            lit.side[1].next[0] = {4, 2}, lit.side[1].nextRead[0] = light == 2;
            run(lit, 4), run(put, 5);
        }
        Reading piece = put;
        piece.side[1].point[SPAWN_X][23] = 1;
        run(piece, 2);
        check(t.side[1].pairs == 1, std::string(light ? "a window a light passed over" : "the tail of a window's move") + " let a piece where pairs appear count as a pair: " + std::to_string(t.side[1].pairs) + " pairs");
        run(put, 5);
        // The window moves on: the pair is counted.
        for (SideRead& side : put.side) side.next[0] = {3, 3}, side.next[1] = {2, 4};
        run(put, 4);
        Reading next = put;
        next.side[1].point[SPAWN_X][23] = 1;
        run(next, 2);
        check(t.side[1].pairs == 2, "the pair after a window that moved on is not counted");
    }
    // Pairs of one colour in a row: the window moves on and reads as it stood.
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    Reading alike = empty;
    for (SideRead& side : alike.side) side.next[0] = side.next[1] = {3, 3};
    run(alike, t.roundGap + 5);
    Reading base = alike;
    for (const int x : {1, 3})
        for (int y = 0; y < 12; ++y) base.side[1].point[x][2 * y] = base.side[1].point[x][2 * y + 1] = Cell(1 + (x + y) % 3);
    for (int y = 0; y < 11; ++y) base.side[1].point[2][2 * y] = base.side[1].point[2][2 * y + 1] = Cell(2 + y % 2);
    run(base, 5);
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 3;
    run(first, t.pairGap + 3);
    check(t.side[1].pairs == 1, "the first of the pairs of one colour is not counted");
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = 3 + k / 2;
    run(put, 5);
    Reading sliding = put;
    sliding.side[1].nextRead[0] = false, sliding.side[1].next[0] = {8, 3};
    run(sliding, 4), run(put, 5);
    Reading next = put;
    next.side[1].point[SPAWN_X][23] = 3;
    run(next, 2);
    check(t.side[1].pairs == 2, "the next of the pairs of one colour, the window reading as it stood, is not counted");
    std::cout << "a window a light passed over and the tail of a move are no move for a pair; a window that moved on is\n";
}

// A pair put unseen after the window moved on, and the next one seen as a light passes over the window on its way: the
// window, not read as the pair appears, tells it once it stands. (Numbered as the one put unseen, the pairs after it were
// learnt a place out on the real game.)
static void testUnseenTellsWhenLit() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, t.pairGap + 3);
    check(t.side[1].pairs == 1, "the pair before the one put unseen is not counted");
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
    run(put, 5);
    // (the window moves on, its pair not seen)
    for (SideRead& side : put.side) side.next[0] = {3, 3}, side.next[1] = {2, 4};
    run(put, t.pairGap + 4);
    check(t.side[1].pairs == 1 && t.knows(1, 3), "the pair put unseen is counted, or the window after it not learnt");
    // The window moves on again, a light over it, and the pair after the one put unseen is seen.
    Reading lit = put;
    for (SideRead& side : lit.side) side.next[0] = {2, 4}, side.next[1] = {4, 5};
    lit.side[1].next[0] = {8, 4}, lit.side[1].nextRead[0] = false;
    lit.side[1].point[SPAWN_X][23] = 3;
    run(lit, 3);
    check(t.side[1].pairs >= 2, "the pair seen as a light passes over the window is not counted");
    Reading stands = lit;
    stands.side[1].next[0] = {2, 4}, stands.side[1].nextRead[0] = true;
    run(stands, 4);
    check(t.side[1].pairs == 3, "the pair put unseen before a pair seen under a light is not counted: " + std::to_string(t.side[1].pairs) + " pairs");
    check(t.side[1].colors.axis == 3 && t.side[1].colors.child == 3, "the pair in hand is not the one after the pair put unseen");
    const Pair third = t.pairOf(1, 3), fourth = t.pairOf(1, 4);
    check(third.axis == 2 && third.child == 4 && fourth.axis == 4 && fourth.child == 5, "the pairs after a pair seen under a light are learnt a place out");
    std::cout << "a pair put unseen is counted from the window standing, when a light kept it from telling as the next pair came\n";
}

// The fields empty after a round, the window already shows the next round, before the round is taken to begin: its pairs
// are not those of the round that ended. (Learnt, a pair of it was learnt otherwise on the real game.)
static void testNextRoundsWindow() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    const int rounds = t.rounds;
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, t.pairGap + 3);
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
    run(put, 5);
    for (SideRead& side : put.side) side.next[0] = {3, 3}, side.next[1] = {2, 4};
    run(put, t.pairGap + 3);
    check(t.side[1].pairs == 1 && t.knows(1, 3), "the pairs for the window of the next round are not learnt");
    // The screen before the next round: the fields empty, the window the next round's, first the pair 2 of this one.
    Reading ended = empty;
    for (SideRead& side : ended.side) side.next[0] = {3, 3}, side.next[1] = {5, 5};
    run(ended, 4);
    Reading next = ended;
    next.side[0].nextRead[0] = next.side[1].nextRead[0] = false, next.side[0].next[0] = next.side[1].next[0] = {8, 8};
    run(next, 2), run(ended, t.windowOver + 4);
    check(t.rounds == rounds, "the next round is taken to begin too soon for this test");
    const Pair kept = t.pairOf(1, 3);
    check(kept.axis == 2 && kept.child == 4, "a pair of the round that ended was learnt from the window of the next one");
    std::cout << "the window of the next round is no window of the round that ended\n";
}

// A window on its way, or under a light, reads for three readings in a row as a pair it never showed, and so stands: the
// window that stood long is the one it moves on from. (On the real game the pair put unseen as it moved on was not
// counted, and the pairs after it were learnt two places out.)
static void testShortStandInTheWay() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, t.pairGap + 3);
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
    run(put, t.pairGap + 3);
    // Pair 1 comes unseen: the window moves on. Pair 2 too, the window standing on its way as a pair it never showed.
    for (SideRead& side : put.side) side.next[0] = {3, 3}, side.next[1] = {2, 4};
    run(put, t.pairGap + 3);
    check(t.side[1].unseen == 0 && t.side[1].shiftedAt > t.side[1].spawnedAt + t.pairGap, "the first move of the window is not taken");
    Reading wayside = put;
    wayside.side[1].next[0] = {3, 3}, wayside.side[1].next[1] = {3, 2};
    run(wayside, 3);
    // (moved on with no pair seen: taken once it has stood windowMove readings)
    for (SideRead& side : put.side) side.next[0] = {2, 4}, side.next[1] = {4, 5};
    run(put, t.windowMove + 1);
    check(t.side[1].unseen == 1, "a pair put unseen is not counted past a window standing on its way: " + std::to_string(t.side[1].unseen));
    std::cout << "a window that stood a few readings as a pair it never showed does not hide its move from the one that stood long\n";
}

// A pair both windows showed alike, seen where pairs appear as other colours: the picture of it was read wrong, and the
// pair stays as learnt. (Learnt again, right pairs were put wrong on the real game.)
static void testBothWindowsOverOnePicture() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    for (const bool shownAlike : {true, false}) {
        Tracker t;
        int64_t at = 50000;
        const auto run = [&](const Reading& r, int frames) {
            for (int k = 0; k < frames; ++k) t.step(r, at++);
        };
        run(empty, t.roundGap + 5);
        Reading base = empty;
        for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
        run(base, 4);
        if (!shownAlike) t.pairsOf[0][1] = {4, 4}; // (the other side's window showed it otherwise)
        Reading first = base;
        first.side[1].point[SPAWN_X][23] = 5;
        run(first, 1);
        check(t.side[1].pairs == 1, "the pair before the one read wrong is not counted");
        run(first, t.pairGap + 2);
        Reading put = base;
        for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
        run(put, 5);
        for (SideRead& side : put.side) side.next[0] = {3, 3}, side.next[1] = {2, 4};
        run(put, 4);
        // (the next pair's axis read as 4, not as 1, in two readings)
        Reading wrong = put;
        wrong.side[1].point[SPAWN_X][23] = 4;
        run(wrong, 2);
        check(t.side[1].pairs == 2, "the pair read wrong where pairs appear is not counted");
        const Pair now = t.pairOf(1, 1);
        if (shownAlike) check(now.axis == 1 && now.child == 2, "a pair both windows showed alike was learnt again from a picture of it: " + std::to_string(int(now.axis)) + std::to_string(int(now.child)));
        else check(now.axis == 4, "a pair the windows showed otherwise was not learnt again from a picture of it");
    }
    {
        // Shown as the pair after it, the window not read since it moved on for the pair before it (a light over it): the
        // count is behind - that one was put unseen -, and the colours seen are those of the pair in hand.
        Tracker t;
        int64_t at = 50000;
        const auto run = [&](const Reading& r, int frames) {
            for (int k = 0; k < frames; ++k) t.step(r, at++);
        };
        run(empty, t.roundGap + 5);
        Reading base = empty;
        for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
        run(base, 4);
        Reading first = base;
        first.side[1].point[SPAWN_X][23] = 5;
        run(first, t.pairGap + 3);
        Reading put = base;
        for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
        run(put, 5);
        for (SideRead& side : put.side) side.next[0] = {3, 3}, side.next[1] = {2, 4};
        run(put, t.windowMove + 3);
        Reading lit = put;
        lit.side[1].nextRead[0] = lit.side[1].nextRead[1] = false;
        run(lit, 20);
        Reading ahead = lit;
        ahead.side[1].point[SPAWN_X][23] = 3;
        run(ahead, 2);
        check(t.side[1].pairs == 3 && t.side[1].colors.axis == 3 && t.side[1].colors.child == 3 && t.pairOf(1, 1).axis == 1 && t.pairOf(1, 1).child == 2,
              "a pair seen as the pair after the one learnt, the count behind, is not taken for that pair: " + std::to_string(t.side[1].pairs) + " pairs");
    }
    for (const bool otherLearnt : {true, false}) {
        // Seen with its child hidden, of the colour of the child learnt: the pair may have been turned over as it
        // appeared, its axis up out of sight - not learnt again, even when that colour is also the next pair's axis;
        // so too when the other side's window never showed it (on the real game 1P turned pairs so that 2P had not
        // learnt yet).
        Tracker t;
        int64_t at = 50000;
        const auto run = [&](const Reading& r, int frames) {
            for (int k = 0; k < frames; ++k) t.step(r, at++);
        };
        run(empty, t.roundGap + 5);
        Reading base = empty;
        for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {2, 4};
        run(base, 4);
        Reading first = base;
        first.side[1].point[SPAWN_X][23] = 5;
        run(first, t.pairGap + 3);
        Reading put = base;
        for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
        run(put, 5);
        for (SideRead& side : put.side) side.next[0] = {2, 4}, side.next[1] = {3, 3};
        run(put, 4);
        if (!otherLearnt) t.knownOf[0][1] = 0;
        Reading turned = put;
        turned.side[1].point[SPAWN_X][23] = 2;
        run(turned, 2);
        check(t.side[1].pairs == 2, "a pair turned over as it appeared is not counted");
        const Pair now = t.pairOf(1, 1);
        check(now.axis == 1 && now.child == 2, std::string("a pair turned over as it appeared was learnt again from a picture of it") + (otherLearnt ? "" : ", the other window not showing it") +
                                                   ": " + std::to_string(int(now.axis)) + std::to_string(int(now.child)));
    }
    std::cout << "a pair both windows showed alike is not learnt again from a picture of it, unless it shows the pair after it; a pair turned over is not\n";
}

// A light over the second place of a window that stood long, its first place as it was: for a few readings it reads as
// another pair there and stands so, and is no move of the window. (On the real game the pair after the next was learnt as
// the lit one so, with no pair coming, and learnt again later - two pairs alike in a row first, and the window that had
// moved on before its pair appeared.)
static void testSecondPlaceLit() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    for (const bool alike : {false, true}) {
        Tracker t;
        int64_t at = 50000;
        const auto run = [&](const Reading& r, int frames) {
            for (int k = 0; k < frames; ++k) t.step(r, at++);
        };
        run(empty, t.roundGap + 5);
        // (pairs 1 and 2 alike, or 1 2 / 3 3)
        Reading base = empty;
        for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = alike ? Pair{1, 2} : Pair{3, 3};
        run(base, 4);
        Reading first = base;
        first.side[1].point[SPAWN_X][23] = 5;
        run(first, t.pairGap + 3);
        check(t.side[1].pairs == 1, "the first pair before the light is not counted");
        Reading put = base;
        for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
        if (!alike) put.side[1].next[0] = {3, 3}, put.side[1].next[1] = {2, 4}; // (moved on before the next pair appears)
        run(put, t.windowOver + 12);
        const bool knew = t.knows(1, 3);
        const Pair was = knew ? t.pairOf(1, 3) : Pair{};
        // The second place lit: read as 4 4 for four readings, then as it was.
        Reading lit = put;
        lit.side[1].next[1] = {4, 4};
        run(lit, 5), run(put, 10);
        check(t.relearnt[1] == 0, std::string("a pair was learnt again from a light over the second place") + (alike ? " of two pairs alike" : ""));
        check(knew ? t.knows(1, 3) && t.pairOf(1, 3).axis == was.axis && t.pairOf(1, 3).child == was.child : !(t.knows(1, 3) && t.pairOf(1, 3).axis == 4),
              std::string("the pair after the next was learnt from a light over the second place") + (alike ? " of two pairs alike" : ""));
        if (alike) {
            // The window does move on as the next pair comes: its second place is learnt once it stands.
            Reading moved = put;
            moved.side[1].next[1] = {3, 3};
            run(moved, t.windowOver + 2);
            check(t.knows(1, 3) && t.pairOf(1, 3).axis == 3 && t.pairOf(1, 3).child == 3 && t.relearnt[1] == 0, "two pairs alike moving on are not learnt");
        }
    }
    std::cout << "a light over the second place of a window is no move of it\n";
}

// A pair seen where pairs appear as other colours than learnt - turned over as it appeared - and taken late, under a light,
// after the window moved on for it: the window that stood since is its window, not waited for. (On the real game it was
// waited for, the window moved on again for the next pair, put unseen, and its pairs were learnt a place before their own.)
static void testOtherColoursTakenLate() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    run(base, 4);
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, t.pairGap + 3);
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
    run(put, 5);
    // The window moves on as pair 1 (1 2) comes, a light over the field for 15 readings; then the pair is seen turned over,
    // its child where its axis appears.
    for (SideRead& side : put.side) side.next[0] = {3, 3}, side.next[1] = {2, 4};
    Reading lit = put;
    lit.side[1].unsure = 4;
    run(put, 2), run(lit, 15);
    Reading turned = put;
    turned.side[1].point[SPAWN_X][23] = 2;
    run(turned, 3);
    check(t.side[1].pairs == 2, "the pair turned over under a light is not counted");
    // It is put at once; the window moves on as pair 2 comes, and that one is put unseen.
    Reading put2 = put;
    for (int k = 4; k < 8; ++k) put2.side[1].point[0][k] = k < 6 ? 2 : 1;
    run(put2, 25);
    for (SideRead& side : put2.side) side.next[0] = {2, 4}, side.next[1] = {4, 5};
    run(put2, 10);
    const Pair second = t.pairOf(1, 2), third = t.pairOf(1, 3);
    check(second.axis == 3 && second.child == 3 && third.axis == 2 && third.child == 4 && t.relearnt[1] == 0,
          "the window that moved on before a pair turned over was taken was waited for: " + std::to_string(int(second.axis)) + std::to_string(int(second.child)) + " " +
              std::to_string(int(third.axis)) + std::to_string(int(third.child)));
    std::cout << "a pair turned over and taken late takes the window that moved on before it was taken\n";
}

// The pair before split, its last piece coming to rest in the reading the next pair is first seen in where pairs appear;
// seen there again, the field as it was, the pair is taken then - a light over the screen after it. (Waiting for the field
// to stand a reading more, the pair was not taken before the light, and on the real game nothing played it for 12 frames.)
static void testPairAsTheLastPieceRests() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, t.pairGap + 3);
    check(t.side[1].pairs == 1, "the pair before the split is not counted");
    // Put lying: its axis rests in the first column, its child still falls in the second; the window moves on.
    Reading falling = base;
    falling.side[1].point[0][0] = falling.side[1].point[0][1] = 5;
    falling.side[1].point[1][4] = falling.side[1].point[1][5] = 1;
    falling.side[1].nextRead[0] = falling.side[1].nextRead[1] = false, falling.side[1].next[0] = falling.side[1].next[1] = {8, 8};
    run(falling, 3);
    // The child rests as the next pair (1 2) is seen where pairs appear, its child above the screen; then a light.
    Reading seen = falling;
    seen.side[1].point[1][4] = seen.side[1].point[1][5] = EMPTY;
    seen.side[1].point[1][0] = seen.side[1].point[1][1] = 1;
    seen.side[1].point[SPAWN_X][23] = 1;
    run(seen, 2);
    check(t.side[1].pairs == 2 && t.side[1].inHand, "a pair seen twice where pairs appear, as the last piece of the pair before came to rest, is not taken");
    std::cout << "a pair seen where pairs appear as the pair before comes to rest is taken from the reading after\n";
}

// A window on its way, or under a light, reads for a few readings as another window and then as it stood: as the window
// moved on by one with its second place read wrong (first the pair it showed second), as two pairs it never showed, or,
// two pairs alike in it, as its first pair and another one. It has not moved on: no pair is coming, none was put unseen,
// and nothing of it is learnt. (On the real game a window read so for up to 5 readings in a row, 9 as pairs it never
// showed; taken as a move after 2, the pair after the next was learnt as the one read, and learnt again as the window
// moved on.) The window moving on as the next pair appears is taken.
static void testSlidingAsAnotherWindow() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    for (const int kind : {0, 1, 2}) {
        Tracker t;
        int64_t at = 50000;
        const auto run = [&](const Reading& r, int frames) {
            for (int k = 0; k < frames; ++k) t.step(r, at++);
        };
        const std::string what = kind == 0 ? "moved on with its second place read wrong" : kind == 1 ? "as pairs it never showed" : "two pairs alike, its second place read wrong";
        // (pairs 1 and 2: 1 2 and 3 3, or 3 3 twice)
        const Pair one = kind == 2 ? Pair{3, 3} : Pair{1, 2}, two{3, 3};
        Reading before = empty;
        for (SideRead& side : before.side) side.next[1] = one;
        run(before, t.roundGap + 5);
        Reading base = empty;
        for (SideRead& side : base.side) side.next[0] = one, side.next[1] = two;
        Reading first = base;
        first.side[1].point[SPAWN_X][23] = 5;
        run(first, t.pairGap + 3);
        check(t.side[1].pairs == 1, "the pair before the window read as another is not counted (" + what + ")");
        Reading put = base;
        for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
        run(put, 20);
        Reading way = put;
        way.side[1].next[0] = kind == 1 ? Pair{4, 4} : two, way.side[1].next[1] = kind == 1 ? Pair{1, 5} : Pair{4, 4};
        Reading unread = put;
        unread.side[1].nextRead[0] = unread.side[1].nextRead[1] = false;
        run(unread, 2), run(way, 5), run(unread, 2), run(put, 20);
        check(t.side[1].unseen == 0 && t.side[1].shiftedAt <= t.side[1].spawnedAt + t.pairGap, "a window read a few readings " + what + " was taken for a move of it");
        check(t.relearnt[1] == 0 && !(t.knows(1, 3) && t.pairOf(1, 3).axis == 4), "a pair was learnt from a window read a few readings " + what);
        // The window moves on, and pair 1 appears.
        for (SideRead& side : put.side) side.next[0] = two, side.next[1] = {2, 4};
        run(put, 4);
        Reading next = put;
        next.side[1].point[SPAWN_X][23] = one.axis;
        run(next, 10);
        check(t.side[1].pairs == 2 && t.side[1].unseen == 0 && t.side[1].inHand, "the pair after a window read " + what + " is not counted: " + std::to_string(t.side[1].pairs) + "+" + std::to_string(t.side[1].unseen));
        check(t.knows(1, 3) && t.pairOf(1, 3).axis == 2 && t.pairOf(1, 3).child == 4 && t.relearnt[1] == 0, "the pairs after a window read " + what + " are not learnt");
    }
    std::cout << "a window read a few readings as another window has not moved on\n";
}

// The window before a round, and as the first pair comes it slides and reads for four readings as moved on with its second
// place read wrong, then moves on and the first pair appears: it moved on by one, and the pair is the first. (On the real
// game, read before the window's ground was read, the first pair was numbered as the second, and the pairs of 1P a place
// out until the two windows were set side by side again.)
static void testFirstWindowSlidingAsMoved() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {4, 5}, side.next[1] = {3, 3};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    // (the round taken to begin, and the window learnt, in the reading before it slides)
    run(empty, t.roundGap + 1);
    check(t.fromStart && t.knows(1, 0) && t.knows(1, 1), "the window before the round is not learnt");
    Reading sliding = empty;
    sliding.side[1].nextRead[0] = false;
    run(sliding, 2);
    Reading way = empty;
    way.side[1].next[0] = {3, 3};
    run(way, 4);
    Reading moved = empty;
    for (SideRead& side : moved.side) side.next[0] = {3, 3}, side.next[1] = {5, 3};
    run(moved, 1);
    Reading first = moved;
    first.side[1].point[SPAWN_X][23] = 4;
    run(first, 3);
    check(t.side[1].pairs == 1 && t.side[1].unseen == 0, "the first pair after a window read on its way as moved on is not counted as the first: " + std::to_string(t.side[1].pairs) + "+" +
                                                             std::to_string(t.side[1].unseen));
    check(t.side[1].colors.axis == 4 && t.side[1].colors.child == 5 && t.knows(1, 2) && t.pairOf(1, 2).axis == 5, "the pairs after the first are not learnt from the window that moved on");
    std::cout << "a window read on its way as moved on before the first pair: the first pair is counted as the first\n";
}

// The round taken to begin in the reading in which the windows begin to slide as the first pair comes (the fields empty for
// roundGap frames only then): the first two pairs are those the windows showed standing in the reading before. (Not learnt
// so on the real game, the first pair of 2P, its child above the screen as it appeared, was known to neither side, and the
// AI waited for its colours as it fell by itself where it appeared.)
static void testFirstWindowAsRoundTaken() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = side.next[1] = {2, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto is = [](const Tracker& t, int i, Pair p) { return t.knows(1, i) && t.pairOf(1, i).axis == p.axis && t.pairOf(1, i).child == p.child; };
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    // (pairs 0 and 1: 2 2; pair 2: 3 3)
    run(empty, t.roundGap);
    check(t.rounds == 0, "the round is taken to begin before the fields were empty for roundGap frames");
    Reading sliding = empty;
    for (SideRead& side : sliding.side) side.nextRead[0] = side.nextRead[1] = false;
    run(sliding, 5);
    check(t.rounds == 1 && is(t, 0, {2, 2}) && is(t, 1, {2, 2}), "the round taken as the windows began to slide: the first pairs are not those they showed standing just before");
    Reading moved = empty;
    for (SideRead& side : moved.side) side.next[0] = {2, 2}, side.next[1] = {3, 3};
    run(moved, 1);
    Reading first = moved;
    first.side[1].point[SPAWN_X][23] = 2; // (the axis half a cell up where pairs appear, its child above the screen)
    run(first, 1);
    check(t.side[1].pairs == 1 && t.side[1].unseen == 0 && t.side[1].colors.axis == 2 && t.side[1].colors.child == 2,
          "the first pair, after a window learnt as the round was taken, is not counted as the first of its colours: " + std::to_string(t.side[1].pairs) + "+" +
              std::to_string(t.side[1].unseen));
    run(first, 4);
    check(is(t, 1, {2, 2}) && is(t, 2, {3, 3}), "the pairs after the first are not learnt from the window that moved on as it came");
    std::cout << "the round taken as the windows began to slide: the first pairs are those they showed standing just before\n";
}

// A pair no window showed (the windows not read on the round's screen), its child above the screen as it appears: once a
// picture shows both its pieces, its colours are learnt from it, and the AI plays it. (On the real game the first pairs of
// two rounds were known to neither window: the AI waited for their colours, and they fell by themselves where they
// appeared.)
static void testUnshownPairLearntFromItself() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.nextRead[0] = side.nextRead[1] = false;
    }
    Follower f;
    Driver d;
    std::vector<int> waits;
    d.agent = std::make_unique<EarlyAgent>(&waits); // (the first placement: the first column, the child up)
    d.lag = 5, d.takeLag = false;
    int64_t at = 50000;
    for (int k = 0; k < 40; ++k, ++at) f.step(empty, at), d.tick(f, at);
    // (pair 0: 5 3, its axis half a cell up where pairs appear, its child above the screen)
    Reading first = empty;
    first.side[1].point[SPAWN_X][23] = 5;
    for (int k = 0; k < 2; ++k, ++at) f.step(first, at), d.tick(f, at);
    check(f.tracker.side[1].pairs == 1 && !f.tracker.knows(1, 0) && d.target() < 0, "the first pair, of colours no window showed, is not taken as unknown");
    // A cell lower, both pieces showing.
    Reading lower = empty;
    lower.side[1].point[SPAWN_X][21] = lower.side[1].point[SPAWN_X][22] = 5, lower.side[1].point[SPAWN_X][23] = 3;
    for (int k = 0; k < 6; ++k, ++at) f.step(lower, at), d.tick(f, at);
    check(f.tracker.knows(1, 0) && f.tracker.pairOf(1, 0).axis == 5 && f.tracker.pairOf(1, 0).child == 3, "the colours of a pair no window showed are not learnt from it once both pieces show");
    check(d.target() >= 0 && !waits.empty(), "the AI waits on for a pair no window showed once both its pieces show");
    std::cout << "a pair no window showed, both pieces shown as it falls: its colours learnt from it, and the AI plays it\n";
}

// Three pairs alike after a pair of other colours: the pair in hand is put, the window - two pairs alike - slides and
// stands as it stood, and the next pair goes down at once as it appears, the reading of that frame missing: it is first
// seen in the air a cell below where pairs appear, both pieces showing, as the window stands again. It is the pair that
// came. (On the real game a pair begun early by the window so was not counted, and the pairs of 2P were numbered a place
// behind to the end of the round.)
static void testAlikeAgainSeenBelow() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {1, 5}, side.next[1] = {2, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    // (pair 0: 1 5; pairs 1, 2 and 3: 2 2)
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = side.next[1] = {2, 2};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 1;
    run(first, t.pairGap + 3);
    check(t.side[1].pairs == 1, "the pair before three alike is not counted");
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 1 : 5;
    run(put, 20);
    // The window slides as pair 1 comes, and stands as it stood.
    Reading sliding = put;
    sliding.side[1].nextRead[0] = sliding.side[1].nextRead[1] = false;
    run(sliding, 6), run(put, 1);
    // Pair 1 went down at once: first seen a cell below where pairs appear, then lower.
    Reading below = put;
    for (int k = 20; k < 24; ++k) below.side[1].point[SPAWN_X][k] = 2;
    run(below, 2);
    Reading lower = put;
    for (int k = 18; k < 22; ++k) lower.side[1].point[SPAWN_X][k] = 2;
    run(lower, 2);
    check(t.side[1].pairs == 2 && t.side[1].unseen == 0, "a pair first seen in the air below where pairs appear, as a window of two pairs alike stood again as it stood, is not taken: " +
                                                              std::to_string(t.side[1].pairs) + "+" + std::to_string(t.side[1].unseen));
    std::cout << "a pair first seen below where pairs appear as a window of two pairs alike stands again: taken\n";
}

// A pair put unseen under a light as the window moved on to two pairs alike; the window then slides and stands as it stood,
// and the pair after the one put unseen is seen where pairs appear, of other colours than that one: the window moved on
// once since, not twice. (On the real game the colours of the pair seen and the window's slide were each taken for a move,
// and the pairs of 1P were numbered a place ahead.)
static void testAlikeMovedOnceAfterUnseen() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {1, 5}, side.next[1] = {3, 4};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    // (pair 0: 1 5; pair 1: 3 4; pairs 2, 3 and 4: 1 2)
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {3, 4}, side.next[1] = {1, 2};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 1;
    run(first, t.pairGap + 3);
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 1 : 5;
    run(put, 20);
    // Pair 1 comes under a light over the field and is put unseen; the window moves on to the pairs alike.
    Reading alike = put;
    for (SideRead& side : alike.side) side.next[0] = side.next[1] = {1, 2};
    Reading lit = alike;
    lit.side[1].unsure = 4;
    run(lit, 30);
    Reading put1 = alike;
    put1.side[1].point[1][0] = put1.side[1].point[1][1] = 3, put1.side[1].point[1][2] = put1.side[1].point[1][3] = 4;
    run(put1, 40);
    check(t.side[1].pairs == 1 && t.side[1].dealt == 2, "pair 1, put unseen, is not counted as given before the window moves on again");
    // Pair 2 comes: the window slides and stands as it stood, and the pair is seen where pairs appear.
    Reading sliding = put1;
    sliding.side[1].nextRead[0] = sliding.side[1].nextRead[1] = false;
    run(sliding, 6), run(put1, 1);
    Reading next = put1;
    next.side[1].point[SPAWN_X][23] = 1;
    run(next, 10);
    check(t.side[1].pairs == 3 && t.side[1].unseen == 0 && t.side[1].dealt == 3 && t.side[1].inHand,
          "the pair after one put unseen, seen as the window of two pairs alike stood again, is counted with two moves of the window: " + std::to_string(t.side[1].pairs) + "+" +
              std::to_string(t.side[1].unseen) + ", " + std::to_string(t.side[1].dealt) + " given");
    check(t.side[1].colors.axis == 1 && t.side[1].colors.child == 2, "the pair in hand is not the one after the pair put unseen");
    std::cout << "a pair put unseen, then the window of two pairs alike slid and the next pair seen: the window moved on once\n";
}

// Three pairs alike in a row, the first of them put unseen under a light: the window, two pairs alike, slides on as the
// next pair comes and stands as it stood, and that pair is seen where pairs appear. It is the pair after the one put
// unseen - the window moved on long before for that one -, not that one. (On the real game it was taken for the pair put
// unseen, and the side's pairs were numbered a place behind to the end of the round.)
static void testThreeAlikeOneUnseen() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {2, 1};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    // (pair 0: 5 1; pair 1: 2 1; pairs 2, 3 and 4: 2 3)
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {2, 1}, side.next[1] = {2, 3};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, t.pairGap + 3);
    check(t.side[1].pairs == 1, "the pair before three alike is not counted");
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
    run(put, 20);
    // Pair 1 comes under a light over the field and is put unseen; the window slides on to the pairs alike.
    Reading sliding = put;
    sliding.side[1].nextRead[0] = sliding.side[1].nextRead[1] = false;
    run(sliding, 6);
    Reading alike = put;
    alike.side[1].next[0] = alike.side[1].next[1] = {2, 3};
    Reading lit = alike;
    lit.side[1].unsure = 4;
    run(lit, 30);
    Reading put1 = alike;
    put1.side[1].point[1][0] = put1.side[1].point[1][1] = 2, put1.side[1].point[1][2] = put1.side[1].point[1][3] = 1;
    run(put1, 20);
    check(t.side[1].pairs == 1 && t.side[1].pairs + t.side[1].unseen == 1, "pair 1, put unseen, is counted before the window moves on again");
    // Pair 2 comes: the window slides and stands as it stood, and the pair is seen.
    Reading sliding1 = put1;
    sliding1.side[1].nextRead[0] = sliding1.side[1].nextRead[1] = false;
    run(sliding1, 6), run(put1, 1);
    Reading next = put1;
    next.side[1].point[SPAWN_X][23] = 2;
    run(next, 10);
    check(t.side[1].pairs == 3 && t.side[1].unseen == 0 && t.side[1].inHand, "the pair after one put unseen, three alike in a row, is not counted as pair 2: " + std::to_string(t.side[1].pairs) + "+" + std::to_string(t.side[1].unseen));
    check(t.pairOf(1, 1).axis == 2 && t.pairOf(1, 1).child == 1 && t.relearnt[1] == 0, "the pair put unseen was learnt again from the one after it");
    check(t.side[1].colors.axis == 2 && t.side[1].colors.child == 3, "the pair in hand is not the one after the pair put unseen");
    std::cout << "three pairs alike in a row, one put unseen: the window moving on unseen is counted when the next pair appears as it stands\n";
}

// Three pairs alike in a row, the second of them put unseen under a light, on the side that is behind: its window, two
// pairs alike in it, slides on unseen to the third, and then to that one and the pair after. The other side's window has
// shown those pairs before: read with a pair alike first and the pair after the third second, the window has moved on by
// two (Tracker::moveOf), and the pair put unseen is counted. (Taken as one move, on two records of the real game a pair
// of 1P hidden as it appeared was not counted, and the pairs of 1P were numbered a place behind those of 2P until the
// two sides were put side by side anew - 30 and 35 pairs learnt otherwise meanwhile.)
static void testThirdAlikeToldByTheOtherSide() {
    // (pair 0: 5 1; pair 1: 2 1; pairs 2, 3 and 4: 2 3; pair 5: 4 4; pair 6: 1 5)
    const Pair pairs[7] = {{5, 1}, {2, 1}, {2, 3}, {2, 3}, {2, 3}, {4, 4}, {1, 5}};
    Reading now;
    for (SideRead& side : now.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = pairs[0], side.next[1] = pairs[1];
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 70000;
    const auto run = [&](int frames) {
        for (int k = 0; k < frames; ++k) t.step(now, at++);
    };
    // (the window of side s on to the pairs after pair `k`, sliding; pair `k` shown where pairs appear, or not; put in column k)
    const auto slide = [&](int s, int k) {
        now.side[s].nextRead[0] = now.side[s].nextRead[1] = false;
        run(6);
        now.side[s].next[0] = pairs[k + 1], now.side[s].next[1] = pairs[k + 2], now.side[s].nextRead[0] = now.side[s].nextRead[1] = true;
        run(1);
    };
    const auto shown = [&](int s, int k) {
        now.side[s].point[SPAWN_X][23] = pairs[k].axis;
        run(t.pairGap + 3);
        now.side[s].point[SPAWN_X][23] = EMPTY;
    };
    const auto put = [&](int s, int k) {
        for (int p = 0; p < 4; ++p) now.side[s].point[k][p] = p < 2 ? pairs[k].axis : pairs[k].child;
        run(20);
    };
    run(t.roundGap + 5);
    for (SideRead& side : now.side) side.next[0] = pairs[1], side.next[1] = pairs[2], side.point[SPAWN_X][23] = pairs[0].axis;
    run(t.pairGap + 3);
    for (SideRead& side : now.side) side.point[SPAWN_X][23] = EMPTY;
    for (SideRead& side : now.side)
        for (int p = 0; p < 4; ++p) side.point[0][p] = p < 2 ? pairs[0].axis : pairs[0].child;
    run(20);
    check(t.side[0].pairs == 1 && t.side[1].pairs == 1, "the first pair of both sides is not counted");
    // 2P goes ahead: its pairs 1 to 4, each seen as it appears, its window on to pairs 5 and 6.
    for (int k = 1; k <= 4; ++k) slide(1, k), shown(1, k), put(1, k);
    check(t.side[1].pairs == 5 && t.side[1].unseen == 0 && t.knows(1, 5) && t.pairOf(1, 5).axis == 4, "the pairs of the side ahead, three alike among them, are not counted as they are seen: " +
                                                                                                          std::to_string(t.side[1].pairs) + "+" + std::to_string(t.side[1].unseen));
    // 1P: pair 1 seen; pair 2 comes under a light and is put unseen, the window sliding on unseen; then the window on to
    // pairs 4 and 5, and pair 3 seen.
    slide(0, 1), shown(0, 1), put(0, 1);
    slide(0, 2);
    now.side[0].unsure = 4;
    run(30);
    now.side[0].unsure = 0;
    put(0, 2);
    slide(0, 3);
    shown(0, 3);
    const std::string counts = std::to_string(t.side[0].pairs) + "+" + std::to_string(t.side[0].unseen) + " pairs of 1P, its window at pair " + std::to_string(t.side[0].standAt) +
                               ", the sides " + std::to_string(t.shift) + " apart";
    check(t.side[0].pairs == 4 && t.side[0].unseen == 0 && t.side[0].standAt == 4 && t.shift == 0, "the second of three pairs alike, put unseen, is not counted though the other side tells of the third: " + counts);
    check(t.side[0].colors.axis == 2 && t.side[0].colors.child == 3 && t.side[0].inHand, "the pair in hand is not the third of the three alike");
    std::cout << "three pairs alike, the second put unseen, the other side ahead: " << counts << "\n";
}

// Pairs begun early, not shown as they appear: the first picture shows them already moved, a column aside, its child above
// the screen, and Tracker takes them seen late. A pair so seen within BLIND_SLACK frames after the engine had it appear is
// the one begun early: it is not begun again from the screen (begun again so, 19 pairs in a play test of the real game lost
// what the driver had done for them, and the pairs of 2P came later).
static void testEarlyTakenAside() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    std::vector<std::pair<int64_t, std::string>> notes;
    for (const uint64_t seed : {120, 121, 122}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        DriveScenario how{.lag = 5, .startLag = 6, .given = std::move(a), .quietLanding = true};
        how.notes = &notes, how.hideAppearing = 2;
        driveRound(seed, n, std::move(how));
    }
    std::map<std::string, int64_t> early;
    int begunEarly = 0, again = 0;
    for (const auto& [at, line] : notes) {
        const size_t p = line.find("2P pair "), b = line.find(" begun");
        if (p != 0 || b == std::string::npos) continue;
        const std::string pair = line.substr(8, b - 8);
        if (line.find(" begun early") == b) early[pair] = at, ++begunEarly;
        // (seen late; one seen where pairs appear in another frame than foreseen - here only as the first frames are not
        //  drawn - is begun again from the screen as before: garbage the engine does not know of may have fallen first)
        else if (early.count(pair) && at - early[pair] <= Driver::BLIND_SLACK && line.find("(seen late)") != std::string::npos)
            ++again, early.erase(pair);
    }
    check(begunEarly >= 10 && again == 0 && n.leftAlone == 0 && n.hits * 100 >= n.locks * 95,
          "pairs begun early and seen late, moved as they appeared: " + std::to_string(again) + " of " + std::to_string(begunEarly) + " begun again from the screen seen late, " +
              std::to_string(n.leftAlone) + " left alone, " + std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose");
    std::cout << "pairs begun early and seen late, moved as they appeared: none begun again (" << begunEarly << " begun early), " << n.hits << " of " << n.locks
              << " where the AI chose\n";
}

// A pair the driver began before it appeared, moved a column aside in the frame it appeared: first seen there, its child
// still above the screen, soon after the window moved on. It is the pair that came. (Not taken, it was not followed on
// the real game, the engine had it where it was going, and it fell with nothing pressed for 46 frames.)
static void testMovedAsItAppearsChildHidden() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, t.pairGap + 3);
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
    run(put, 20);
    // The window moves on, and pair 1 (1 2) is first seen a column aside, its axis half a cell up, its child above.
    for (SideRead& side : put.side) side.next[0] = {3, 3}, side.next[1] = {2, 4};
    run(put, 3);
    Reading aside = put;
    aside.side[1].point[SPAWN_X + 1][23] = 1;
    run(aside, 3);
    check(t.side[1].pairs == 2 && t.side[1].inHand && t.side[1].colors.axis == 1, "a pair moved a column aside as it appeared, its child above the screen, is not taken: " +
                                                                                      std::to_string(t.side[1].pairs) + " pairs");
    std::cout << "a pair moved a column aside as it appeared, its child above the screen: taken\n";
}

// The window moved on as a pair appeared, and soon after a light over its second place reads it for three readings as the
// pair of its first place: it does not stand as two pairs alike, and reading as it stood once the light is gone it has not
// moved on. (On the real game it was taken as moved on, and the pairs of 1P were numbered a place ahead.)
static void testSecondPlaceLitAsAlike() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 2};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {1, 2}, side.next[1] = {3, 3};
    run(base, 2);
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, 3);
    // (its second place not read until pairGap frames after it moved on, then lit)
    Reading unread = first;
    unread.side[1].nextRead[1] = false;
    run(unread, t.pairGap);
    Reading lit = first;
    lit.side[1].next[1] = {1, 2};
    run(lit, 3);
    run(first, t.pairGap + 10);
    check(t.side[1].pairs == 1 && t.side[1].unseen == 0 && t.side[1].dealt == 1 && t.side[1].inHand, "a light over the second place of a window just moved on made it move on again: " +
                                                                                                         std::to_string(t.side[1].pairs) + " pairs, " + std::to_string(t.side[1].dealt) + " given");
    check(t.knows(1, 2) && t.pairOf(1, 2).axis == 3 && t.pairOf(1, 2).child == 3, "the pair after the next was learnt from a light over the second place");
    std::cout << "a light over the second place of a window just moved on: it stays where it moved on to\n";
}

// Three pairs alike in a row after a pair put unseen, the window showing two of them and reading so as it moves on (a
// window read before its ground was, sliding, read as two pairs alike): the pair seen late, after a light, of the colours
// of the pair after the one the window moved on for long before - not of that one -, is that pair after it; the one before
// was put unseen, and the window moved on unseen. (Taken for none, the pairs of 1P were numbered a place behind on the
// real game until the two windows were set side by side again.)
static void testAlikeWindowMovedUnseen() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {1, 4};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 50000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    run(empty, t.roundGap + 5);
    // (pair 0: 5 1; pair 1: 1 4; pairs 2, 3 and 4: 3 3; pair 5: 5 5)
    Reading base = empty;
    for (SideRead& side : base.side) side.next[0] = {1, 4}, side.next[1] = {3, 3};
    Reading first = base;
    first.side[1].point[SPAWN_X][23] = 5;
    run(first, t.pairGap + 3);
    Reading put = base;
    for (int k = 0; k < 4; ++k) put.side[1].point[0][k] = k < 2 ? 5 : 1;
    run(put, 20);
    // Pair 1 comes, the field lit, and is put unseen; the window moves on to the pairs alike.
    Reading alike = put;
    for (SideRead& side : alike.side) side.next[0] = side.next[1] = {3, 3};
    Reading lit = alike;
    lit.side[1].unsure = 4;
    run(lit, 30);
    Reading put1 = alike;
    put1.side[1].point[1][0] = put1.side[1].point[1][1] = 1, put1.side[1].point[1][2] = put1.side[1].point[1][3] = 4;
    run(put1, 40);
    // Pair 2 comes, the window reading as it stood; a light, and the pair is seen in the air after it.
    Reading lit2 = put1;
    lit2.side[1].unsure = 4;
    run(lit2, 10);
    Reading late = put1;
    late.side[1].point[SPAWN_X][18] = late.side[1].point[SPAWN_X][19] = late.side[1].point[SPAWN_X][20] = late.side[1].point[SPAWN_X][21] = 3;
    run(late, 3);
    check(t.side[1].pairs == 3 && t.side[1].unseen == 0 && t.side[1].inHand && t.side[1].colors.axis == 3,
          "a pair seen late of the colours of the pair after the one the window moved on for, two pairs alike in it, is not that pair: " + std::to_string(t.side[1].pairs) + "+" +
              std::to_string(t.side[1].unseen));
    check(t.pairOf(1, 1).axis == 1 && t.pairOf(1, 1).child == 4 && t.relearnt[1] == 0, "the pair put unseen was learnt again from the one seen late");
    // It is put; the window moves on to 3 3 / 5 5 and pair 3 appears.
    Reading put2 = put1;
    put2.side[1].point[2][0] = put2.side[1].point[2][1] = put2.side[1].point[2][2] = put2.side[1].point[2][3] = 3;
    run(put2, 20);
    for (SideRead& side : put2.side) side.next[0] = {3, 3}, side.next[1] = {5, 5};
    run(put2, 4);
    Reading next = put2;
    next.side[1].point[SPAWN_X][23] = 3;
    run(next, 3);
    check(t.side[1].pairs == 4 && t.knows(1, 5) && t.pairOf(1, 5).axis == 5, "the pair after it is not numbered after it: " + std::to_string(t.side[1].pairs) + " pairs");
    std::cout << "three pairs alike after a pair put unseen, the window not showing its move: a pair seen late of the next colours is the next pair\n";
}

// The real table: a point of a window that shows the window's own ground, or the edges of two pieces of colours whose mean
// is a third, is no piece; a point that shows a piece is that piece. (The ground of 1P's window is near the blue of the
// table: as a pair moved off a point, the point read blue, and a window on its way stood as pairs it never showed.)
static void testWindowGround() {
    const Layout l = measuredLayout();
    check(l.windowShare > 0 && l.ground.size() == 2, "the table has no grounds for the windows");
    Layout back;
    check(!parseLayout("ground 1 2\n", back) && !parseLayout("ground 300 2 3\n", back) && !parseLayout("windowshare 101\n", back), "a wrong line of the windows is read");
    Canvas c(l.baseWidth, l.baseHeight, l);
    const auto paint = [&](int s, Rgb first, Rgb second) {
        std::fill(c.pixels.begin(), c.pixels.end(), uint8_t(0));
        for (const auto& pair : l.side[s].next)
            for (const Spot& at : pair) {
                const float r = l.patch + 2;
                c.fill(at.x - r, at.y - r, at.x, at.y + r, first), c.fill(at.x, at.y - r, at.x + r, at.y + r, second);
            }
        return read(c.picture(), l).side[s];
    };
    for (int s = 0; s < 2; ++s) {
        // (either window may have either ground)
        for (const Rgb& ground : l.ground) {
            const SideRead onGround = paint(s, ground, ground);
            check(!onGround.nextRead[0] && !onGround.nextRead[1], "a ground in the window of side " + std::to_string(s + 1) + " is read as a piece");
        }
        const SideRead mixed = paint(s, {190, 40, 60}, {70, 60, 255});
        check(!mixed.nextRead[0] && !mixed.nextRead[1], "the edges of a red and a blue piece are read as a piece of a third colour on side " + std::to_string(s + 1));
        for (const ColorRef& ref : l.colors) {
            const SideRead shown = paint(s, ref.rgb, ref.rgb);
            check(shown.nextRead[0] && shown.next[0].axis == ref.cell && shown.next[1].child == ref.cell, "a piece of the table is not read in the window of side " + std::to_string(s + 1));
        }
    }
    std::cout << "the ground of a window and the edges of two pieces are no pieces; the pieces are read\n";
}

// A pair came unseen when the window moved on; the window moves on again and the next pair is seen one reading before
// the window reads standing: it is numbered after the one put unseen (on the real game a pair seen so under the words of
// an all clear was numbered as the one put unseen, and the pairs after it were learnt a place out).
static void testSeenAsWindowSettles() {
    const Pair p[5] = {{1, 2}, {4, 4}, {4, 4}, {3, 5}, {2, 1}};
    Reading base;
    for (SideRead& side : base.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = p[0], side.next[1] = p[1];
        side.nextRead[0] = side.nextRead[1] = true;
    }
    Tracker t;
    int64_t at = 1000;
    const auto run = [&](const Reading& r, int frames) {
        for (int k = 0; k < frames; ++k) t.step(r, at++);
    };
    // (the window of 2P moving, and standing at p[n], p[n + 1])
    const auto window = [&p](Reading r, int n) {
        if (n < 0) r.side[1].nextRead[0] = r.side[1].nextRead[1] = false;
        else r.side[1].next[0] = p[n], r.side[1].next[1] = p[n + 1];
        return r;
    };
    run(base, 40);
    Reading field = base;
    run(window(field, -1), 2), run(window(field, 1), 3);
    Reading first = window(field, 1);
    first.side[1].point[SPAWN_X][23] = p[0].axis;
    run(first, 1);
    check(t.side[1].pairs == 1, "the first pair was not counted");
    // (it lies in column 1; the window moves on, and the second pair comes under a light and lies in column 2)
    field.side[1].point[0][0] = field.side[1].point[0][1] = p[0].axis, field.side[1].point[0][2] = field.side[1].point[0][3] = p[0].child;
    run(window(field, 1), 20);
    run(window(field, -1), 2), run(window(field, 2), 3);
    Reading lit = window(field, 2);
    lit.side[1].point[5][20] = UNSURE;
    run(lit, 30);
    for (int k = 0; k < 4; ++k) field.side[1].point[1][k] = 4;
    run(window(field, 2), 20);
    // (the window moves on again; the third pair is seen in the second reading of the window standing)
    run(window(field, -1), 1), run(window(field, 3), 1);
    Reading third = window(field, 3);
    third.side[1].point[SPAWN_X][23] = p[2].axis;
    run(third, 2);
    check(t.side[1].pairs == 3 && t.side[1].unseen == 0, "the pair seen as the window settles was counted as pair " + std::to_string(t.side[1].pairs) + ", not 3");
    std::cout << "a pair seen as the window settles after a pair put unseen: numbered after it\n";
}

// The pair before's down button carried on to the next pair (PairStart, downAtSpawn): one sent before the driver began
// the pair that appears is counted, whether it began it after it appeared or before (Driver::early); one it sent for
// that pair is not, also when it began it before it appeared. (Counted from the first start after the pair appeared,
// every pair begun early took its own down button for the pair before's.)
static void testPairStartCounted() {
    // (the frames of the clock the driver began pairs in - with their numbers -, the pair 5 appearing in frame 106,
    //  and the frame of the clock the down button that reaches it was sent in)
    const auto carried = [](std::vector<std::pair<int64_t, int>> begun, int64_t downFrom) {
        PairStart ps;
        int64_t clock = 90;
        bool down = false;
        for (; clock <= 130 && !down; ++clock) {
            for (const auto& [at, pair] : begun)
                if (at == clock) ps.begin(clock, pair);
            if (clock == 106) ps.appear(clock, 5);
            const int64_t from = clock + 1 - 5;
            ps.take(from);
            if (clock >= 106) down = ps.downCarried(from == downFrom ? BTN_DOWN : 0);
        }
        return down;
    };
    check(carried({{90, 4}, {110, 5}}, 103), "a down button sent before the pair was begun, after it appeared, is the pair before's");
    check(!carried({{90, 4}, {110, 5}}, 112), "a down button sent once the pair was begun is its own");
    check(!carried({{90, 4}, {104, 5}}, 104), "a down button sent for a pair begun before it appeared is its own");
    check(!carried({{90, 4}, {104, 5}, {109, 5}}, 105), "... taken again from the screen after it appeared, the down button sent for it before is its own");
    check(!carried({{90, 4}, {104, 5}, {106, 5}}, 105), "... taken again from the screen in the frame it appeared, the down button sent for it before is its own");
    check(carried({{90, 4}, {104, 5}}, 103), "a down button sent before a pair begun early was begun is the pair before's");
    check(carried({{90, 4}, {104, 6}}, 104), "a down button sent for a pair begun early that is not the one that appears is the pair before's");
    // (a shaky pad: a frame takes the buttons of a frame sent before those the frame before it took - the down button of
    //  the pair before is counted all the same. Counted once a frame had taken buttons sent for the pair, it was not)
    PairStart shaken;
    shaken.begin(90, 4), shaken.begin(104, 5), shaken.appear(107, 5);
    shaken.take(104);
    check(!shaken.downCarried(0), "the pair begun early takes its own buttons");
    shaken.take(103);
    check(shaken.downCarried(BTN_DOWN), "a down button sent before the pair was begun, taken after one sent for it, is the pair before's");
    // (begun after it appeared, a pair of another number than the one that appeared: what was sent before is not that pair's)
    PairStart other;
    other.begin(90, 4), other.appear(106, 5), other.begin(107, 6);
    other.take(107);
    check(other.downCarried(BTN_DOWN), "a down button sent for another pair than the one that appeared, begun after it appeared, is not its own");
    // (timed: the driver drives the pad more than once in a frame of the round, so that it may begin the pair as it appears
    //  and take it again from the screen before a frame takes the pad: what it sent from the first start is its own)
    PairStart twice;
    twice.begin(90, 4), twice.appear(106, 5), twice.begin(106, 5), twice.begin(107, 5);
    twice.take(106);
    check(!twice.downCarried(BTN_DOWN), "begun as it appeared and again before a frame took the pad, the down button sent from the first start is its own");
    std::cout << "the pair before's down button carried on: counted from the frame the pair that appears was begun\n";
}

// The next pair of 2P begun before it appears (Driver::early), in rounds drawn as the real game: its first button reaches
// the game as it appears, no pair is left alone, and none takes the down button of the pair before.
static void testEarlyBegin() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts on, off;
    for (const uint64_t seed : {120, 121, 122, 123, 124, 125})
        for (const bool early : {true, false}) {
            std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, early ? on : off, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .early = early});
        }
    const auto counts = [](const DriveCounts& c) {
        return std::to_string(c.early) + " of " + std::to_string(c.appeared.size()) + " pairs begun before they appeared, " + std::to_string(c.unbegunFrames) +
               " frames in play before a button sent for them came, " + std::to_string(c.hits) + " of " + std::to_string(c.locks) + " where the AI chose, " +
               std::to_string(c.leftAlone) + " left alone, " + std::to_string(c.downAtSpawn) + " took the down button of the pair before";
    };
    // (not before the pictures have told the lag and the turns: the first pairs of a round are begun as the screen shows them)
    check(on.early * 2 >= long(on.appeared.size()) && on.unbegunFrames * 3 <= off.unbegunFrames * 2 && on.leftAlone == 0 && on.downAtSpawn == 0 &&
              on.hits * 100 >= on.locks * 98,
          "pairs begun early: " + counts(on) + "; not early: " + counts(off));
    std::cout << "pairs begun early: " << counts(on) << "; not early: " << counts(off) << "\n";
}

// A pair the engine does not foresee - garbage on its way or falling first, the other side's chain running - is begun
// early by the window of the next pairs going away from where it stood (Driver::windowDue), the own side still: in
// rounds drawn of X3 against X3, the pairs begun so are begun as their first button reaches them, few taken again from
// the screen, none left alone, as many where the AI chose.
static void testBegunByTheWindow() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    std::vector<std::pair<int64_t, std::string>> notes;
    for (const uint64_t seed : {130, 131, 132, 133, 134, 135}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .frames = 6000, .notes = &notes, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true});
    }
    // (the pairs begun by the window, and those of them begun again as the screen showed them: they came another frame)
    std::set<std::pair<int64_t, int>> byWindow;
    long window = 0, again = 0;
    int round = 0;
    int64_t last = 0;
    for (const auto& [at, line] : notes) {
        if (at < last - 1000) ++round; // (the next round drawn: its clock begins again)
        last = at;
        int pair = 0;
        if (std::sscanf(line.c_str(), "2P pair %d", &pair) != 1) continue;
        if (line.find(" begun early by the window:") != std::string::npos) ++window, byWindow.insert({round, pair});
        else if ((line.find(" begun: seen in frame") != std::string::npos || line.find(" begun (seen late)") != std::string::npos) && byWindow.count({round, pair})) ++again;
    }
    const std::string counts = std::to_string(window) + " pairs begun by the window, " + std::to_string(again) + " of them begun again from the screen; " + std::to_string(n.early) +
                               " of " + std::to_string(n.appeared.size()) + " begun before they appeared, " + std::to_string(n.hits) + " of " + std::to_string(n.locks) +
                               " where the AI chose, " + std::to_string(n.leftAlone) + " left alone, " + std::to_string(n.downAtSpawn) + " took the down button of the pair before";
    check(window >= 10 && again * 5 <= window && n.leftAlone == 0 && n.downAtSpawn == 0 && n.hits * 100 >= n.locks * 98, "pairs begun by the window: " + counts);
    std::cout << "pairs begun by the window: " << counts << "\n";
}

// A frame of the pad lost as the pair of 2P comes to rest on the ground (a machine under load): it may be the down button
// that was to lock it. After its engine has locked the pair the driver holds the down button two frames more, also when
// the screen shows the pair lying (let go as the screen showed it lying, a pair whose down button was lost lay unlocked
// with no button for 10 frames and more: once in the rounds of the words, drawn with the noise otherwise).
static void testDownLostAtLock() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {120, 121, 122, 123}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .loseAtGround = true});
    }
    // (the round in which it was found: the pair put right a frame before its engine locked it, the pad a frame late
    //  in the frame after)
    driveRound(121, n, {.lag = 2, .shaky = true, .noiseStream = 27, .wordsFrom = 300});
    const std::string counts = std::to_string(n.leftAlone) + " pairs left alone, " + std::to_string(n.downAtSpawn) + " took the down button as they appeared; " +
                               std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose";
    check(n.locks >= 100 && n.leftAlone == 0 && n.downAtSpawn == 0 && n.hits * 100 >= n.locks * 95, "a frame of the pad lost as the pair comes to rest: " + counts);
    std::cout << "a frame of the pad lost as the pair comes to rest: " << counts << "\n";
}

// The round stops while a pair of 2P is in play, something bright over the field, and goes on (on the real game for 390
// frames and for a minute). The driver's engine goes on in the meantime and puts the pair; the game's pair is then in the
// air in clear pictures, and is held down until the screen shows it lying (let go as the engine foresaw the next pair,
// one such pair fell by itself for 320 frames on the real game).
static void testPausedRound() {
    DriveCounts n;
    for (const uint64_t seed : {120, 121, 122, 123}) driveRound(seed, n, {.lag = 5, .frames = 9000, .pauseFor = 390});
    for (const uint64_t seed : {124, 125}) driveRound(seed, n, {.lag = 5, .frames = 16000, .pauseFor = 3600, .pauseEvery = 8, .pauseAfter = 3});
    const std::string counts = std::to_string(n.pauses) + " stops, " + std::to_string(n.leftAlone) + " pairs left alone, " + std::to_string(n.leftLying) + " left lying, " + std::to_string(n.downAtSpawn) +
                               " took the down button as they appeared; " + std::to_string(n.pausedHits) + " of " + std::to_string(n.pausedLocks) +
                               " pairs in play as it stopped where the AI had chosen before, " + std::to_string(n.hits) + " of " + std::to_string(n.locks) +
                               " in all where the AI chose";
    check(n.pauses >= 20 && n.leftAlone == 0 && n.leftLying == 0 && n.downAtSpawn == 0, "the round stopped and went on: " + counts);
    check(n.pausedLocks + 2 >= n.pauses && n.pausedHits * 10 >= n.pausedLocks * 9, "the round stopped and went on: " + counts);
    std::cout << "the round stopped and went on: " << counts << "\n";
}

// The second choice in the air (PlacementAgent::askInAir) with the first choice worked out on a thread (Thinking::Free, as
// the mode plays, and Thread): the first choice, fetched from its thread as the pair appears, is kept, and the second one
// is begun when the screen shows a pair the first did not know (not kept, no second choice was begun in the air on a
// thread). An agent that takes the first placement offered and always chooses again.
static void testSecondChoiceInAirOnThreads() {
    struct FirstOffered : ai::PlacementAgent {
        ~FirstOffered() override { finish(); }
        int choose(const ai::Observation&, Pair, unsigned legal) override {
            int id = 0;
            while (!(legal >> id & 1)) ++id;
            return id;
        }
        bool again(const ai::Observation&) override { return true; }
    };
    for (const ai::Thinking mode : {ai::Thinking::AtOnce, ai::Thinking::Free, ai::Thinking::Thread}) {
        FirstOffered a;
        a.ahead = 6, a.thinking = mode, a.askInAir = true;
        a.startRound(0, 1);
        ai::Observation o;
        o.player[0].phase = Phase::Next, o.player[0].wait = 6;
        o.tsumo.pairs = {{1, 2}, {3, 4}};
        a.frame(o);
        std::this_thread::sleep_for(std::chrono::milliseconds(50)); // (the first choice made on its thread)
        o.player[0].wait = 1;
        a.frame(o);
        o.player[0].phase = Phase::Control, o.player[0].nextPair = 1, o.player[0].pair = spawnPair(o.timing);
        o.tsumo.pairs.push_back({2, 3});
        a.frame(o);
        check(a.againAsked == 1 && a.againBegun == 1,
              "the second choice in the air, thinking " + std::to_string(int(mode)) + ": asked " + std::to_string(a.againAsked) + ", begun " + std::to_string(a.againBegun));
    }
    std::cout << "the second choice in the air begun on threads too\n";
}

// The picture that first shows a new pair of 2P is read together with the next one before the driver is called (as the
// thread of the play on Windows does when it is woken late): the driver takes the pair as seen all the same - a pair
// begun early or unseen is taken from the screen when it appeared at another frame than the engine foresaw (missed so,
// it stayed taken as not shown). With garbage before the pairs lit as they appear, and with every other pair coming 3
// frames later than the frames of the game tell (the round taking the buttons meanwhile, as the real game does: a pair
// that comes later than foreseen has done the turn sent before it appeared).
static void testPicturesTakenTogether() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    long takenApart = 0;
    for (const bool together : {false, true}) {
        DriveCounts n;
        std::vector<std::pair<int64_t, std::string>> notes;
        for (const uint64_t seed : {120, 121, 122, 123}) {
            for (const bool stops : {false, true}) {
                std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
                Driver::prepare(a.get());
                driveRound(seed, n, {.lag = 5, .notes = &notes, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true,
                                     .litAsAppears = stops ? 0 : 30, .garbageAsLit = stops ? 0 : 6, .batchAtSpawn = together, .lateSpawn = stops ? 3 : 0});
            }
        }
        long taken = 0; // pairs begun from the screen (seen, or begun before and taken again from it or set to the frame it showed them appear in)
        for (const auto& [at, line] : notes)
            taken += line.find(" begun: seen in frame") != std::string::npos || line.find(" set to the frame it appeared in") != std::string::npos;
        const std::string counts = std::string(together ? "read together" : "read one by one") + ": " + std::to_string(n.leftAlone) + " pairs left alone, " +
                                   std::to_string(n.downAtSpawn) + " took the down button as they appeared, " + std::to_string(n.hits) + " of " + std::to_string(n.locks) +
                                   " where the AI chose, " + std::to_string(taken) + " pairs begun as seen";
        check(n.leftAlone == 0 && n.downAtSpawn == 0 && n.hits * 100 >= n.locks * 95, "pictures read together as a pair appears: " + counts);
        // (the rounds go otherwise read together: the pairs taken from the screen as many, within 5%)
        if (together) check(taken * 100 >= takenApart * 95, "pictures read together as a pair appears: " + counts + " (" + std::to_string(takenApart) + " read one by one)");
        else takenApart = taken;
        std::cout << "pictures read together as a pair appears: " << counts << "\n";
    }
}

// The placement a pair is brought to (Driver::target) is told also after the call in which the engine put it, the AI having
// chosen it again in that call (the second choice in the air): rounds in which a pair of 2P went where the AI had chosen
// last, counted against the placement before that one (2 of the 9 pairs elsewhere than the AI chose in 200 rounds drawn so).
static void testAimKeptAtLock() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {210, 240}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true});
    }
    const std::string counts = std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose, " + std::to_string(n.untargeted) + " with none chosen";
    check(n.hits == n.locks && n.untargeted == 0, "the placement told as the engine puts the pair: " + counts);
    std::cout << "the placement told as the engine puts the pair: " << counts << "\n";
}

// The round stops two frames before a pair of 2P appears, and the field of 2P is lit for 80 frames as it goes on: the
// driver, which began the pair before it appeared (early, or unseen) and whose engine put it in the meantime, plays it all
// the same (begun again: let go as the engine foresaw the next pair, every such pair fell by itself under the light).
// With the pairs begun early and without, the AI of the mode (Driver::prepare).
static void testPausedBeforeAppearing() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    for (const bool early : {true, false}) {
        DriveCounts n;
        for (const uint64_t seed : {120, 121, 122, 123}) {
            std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .pauseFor = 80, .pauseEvery = 6,
                                 .pauseBefore = true, .pauseLit = 80, .early = early});
        }
        const std::string counts = std::string(early ? "early" : "not early") + ": " + std::to_string(n.pauses) + " stops, " + std::to_string(n.leftAlone) +
                                   " pairs left alone, " + std::to_string(n.downAtSpawn) + " took the down button as they appeared, " + std::to_string(n.miscounted) +
                                   " counted wrong; " + std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose";
        check(n.pauses >= 16 && n.leftAlone == 0 && n.downAtSpawn == 0 && n.miscounted == 0, "the round stopped before a pair appeared: " + counts);
        std::cout << "the round stopped before a pair appeared: " << counts << "\n";
    }
}

// The words of an all clear stand over the field of 2P for many frames (on the real game more than 900), behind its
// pieces. The pairs that come under them are counted as they appear and seen in play, and the screen puts right a pair
// the engine has elsewhere (a shaky pad).
static void testWordsBehindPairs() {
    // (sixty-four rounds: the pairs where the AI chose are 61% to all of them in a round, 86% to 95% in eight rounds, and
    //  90.8% in 320)
    DriveCounts n;
    for (const DriveCounts& one : playedApart<DriveCounts>(seedsFrom(120, 64), [](uint64_t seed, DriveCounts& c) { driveRound(seed, c, {.lag = 2, .shaky = true, .wordsFrom = 300}); })) {
        n.hits += one.hits, n.locks += one.locks, n.leftAlone += one.leftAlone, n.downAtSpawn += one.downAtSpawn, n.miscounted += one.miscounted;
        n.wordsSeen += one.wordsSeen, n.wordsSpawns += one.wordsSpawns, n.wordsPairSeen += one.wordsPairSeen, n.wordsControl += one.wordsControl;
        n.wordsCorrected += one.wordsCorrected;
    }
    const std::string counts = std::to_string(n.wordsSeen) + " of " + std::to_string(n.wordsSpawns) + " pairs under the words seen to appear, seen in play in " +
                               std::to_string(n.wordsPairSeen) + " of " + std::to_string(n.wordsControl) + " frames, " + std::to_string(n.wordsCorrected) + " put right";
    check(n.wordsSpawns >= 20 && n.wordsSeen * 10 >= n.wordsSpawns * 9 && n.miscounted == 0, counts + ", " + std::to_string(n.miscounted) + " counted wrong");
    check(n.wordsPairSeen * 2 >= n.wordsControl && n.wordsCorrected > 0, counts);
    check(n.leftAlone == 0 && n.downAtSpawn == 0 && n.hits * 100 >= n.locks * 89,
          "with the words behind the pieces of 2P: " + std::to_string(n.leftAlone) + " pairs left alone, " + std::to_string(n.downAtSpawn) + " took the down button before, " +
              std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose");
    std::cout << "words behind the pieces of 2P: " << counts << "\n";
}

// Under the words of an all clear a pair in the air can read as lying: the words read as pieces under it. The engine,
// its field a row higher, has locked the pair; let go then, the game's pair fell by itself for 10 frames (three rounds
// drawn with the noise otherwise). Under the words the pair is held down until the engine foresees the next pair.
static void testLyingUnderWords() {
    DriveCounts n;
    for (const uint64_t stream : {27, 37, 47, 57}) driveRound(143, n, {.lag = 2, .shaky = true, .noiseStream = stream, .wordsFrom = 300});
    for (const uint64_t stream : {7, 17, 27, 37}) driveRound(128, n, {.lag = 2, .shaky = true, .noiseStream = stream, .wordsFrom = 300});
    const std::string counts = std::to_string(n.leftAlone) + " pairs left alone, " + std::to_string(n.downAtSpawn) + " took the down button as they appeared; " +
                               std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose";
    // (88%: 111 of 125 since the AI is shown the other side's chains - Follower::playOn -, the rounds going otherwise)
    check(n.locks >= 100 && n.leftAlone == 0 && n.downAtSpawn == 0 && n.hits * 100 >= n.locks * 88, "a pair read lying under the words: " + counts);
    std::cout << "a pair read lying under the words: " << counts << "\n";
}

// ---- 7. the menus of the real game --------------------------------------------------------------------------------

static void testMenus() {
    const MenuLayout m = measuredMenus();
    const Layout l = sampleLayout();
    // (each point painted as a square of 11 x 11 pixels in its colour, the rest grey)
    const auto paint = [](std::vector<uint8_t>& px, int w, int h, const std::vector<MenuPoint>& points, int shift) {
        for (const MenuPoint& q : points) {
            const int cx = int(q.x * float(w)), cy = int(q.y * float(h));
            for (int y = cy - 5; y <= cy + 5; ++y)
                for (int x = cx - 5; x <= cx + 5; ++x) {
                    uint8_t* p = &px[(size_t(y) * size_t(w) + size_t(x)) * 4];
                    p[0] = uint8_t(std::min(255, q.rgb.b + shift)), p[1] = uint8_t(q.rgb.g), p[2] = uint8_t(q.rgb.r), p[3] = 255;
                }
        }
    };
    for (const auto& [w, h] : std::vector<std::pair<int, int>>{{2272, 1278}, {2240, 1260}, {1280, 720}}) {
        const auto read = [&](std::initializer_list<const std::vector<MenuPoint>*> parts, int shift = 0) {
            Canvas c(w, h, l);
            for (size_t i = 0; i < c.pixels.size(); i += 4) c.pixels[i] = c.pixels[i + 1] = c.pixels[i + 2] = 90, c.pixels[i + 3] = 255;
            for (const auto* part : parts) paint(c.pixels, w, h, *part, shift);
            return readMenu(c.picture(), m);
        };
        const std::string size = std::to_string(w) + "x" + std::to_string(h);
        check(read({}) == Menu::None, size + ": a grey picture is taken for a menu");
        check(read({&m.players}) == Menu::Players && read({&m.players, &m.waiting}) == Menu::PlayersWaiting, size + ": the screen of the players is not read");
        check(read({&m.players, &m.waiting, &m.padded}) == Menu::Players, size + ": the row of 2P taken by a pad is taken to be still to take");
        check(read({&m.characters}) == Menu::Characters && read({&m.characters, &m.decided}) == Menu::Decided, size + ": the screen of the characters is not read");
        check(read({&m.players, &m.waiting}, 80) == Menu::None, size + ": a screen of other colours is taken for the screen of the players");
        check(read({&m.waiting}) == Menu::None && read({&m.decided}) == Menu::None, size + ": a part of a screen alone is taken for the screen");
    }
    MenuPresser presser;
    int presses = 0, first = -1;
    for (int f = 0; f < MenuPresser::STEADY + 3 * (MenuPresser::GAP + 1); ++f)
        if (presser.step(Menu::PlayersWaiting)) presses += 1, first = first < 0 ? f : first;
    check(first == MenuPresser::STEADY - 1 && presses == 4,
          "on the screen of the players with 2P to be taken, A is not pressed once it has read so STEADY times, and every GAP pictures after (" + std::to_string(presses) + ")");
    MenuPresser idle;
    int none = 0;
    for (const Menu menu : {Menu::None, Menu::Players, Menu::Decided})
        for (int f = 0; f < 100; ++f) none += idle.step(menu);
    check(none == 0, "A is pressed where 2P has nothing to do");
    MenuPresser characters;
    int when = -1;
    for (int f = 0; f < MenuPresser::STEADY + 3 && when < 0; ++f)
        if (characters.step(Menu::Characters)) when = f;
    check(when == MenuPresser::STEADY - 1 && !characters.step(Menu::Characters), "on the screen of the characters with 2P to decide, A is not pressed, or pressed again at once");
    // (the screen moving on after 2P decided read once as 2P to decide - seen on the real game: no press)
    MenuPresser leaving;
    int stray = 0;
    for (int f = 0; f < 30; ++f) stray += leaving.step(Menu::Decided);
    stray += leaving.step(Menu::Characters);
    for (int f = 0; f < 30; ++f) stray += leaving.step(Menu::None);
    check(stray == 0, "a screen read once as a menu where 2P has to is pressed");
    std::cout << "the menus of the real game read by their points at three sizes; A pressed only where 2P has to\n";
}

// ---- 6. the record of a reading -----------------------------------------------------------------------------------

static bool hasNote(const std::vector<std::pair<int64_t, std::string>>& notes, const std::string& part) {
    for (const auto& [at, line] : notes)
        if (line.find(part) != std::string::npos) return true;
    return false;
}

static void testRecord(const std::string& folder) {
    const std::filesystem::path dir = std::filesystem::path(folder) / "realgame-record-test";
    std::filesystem::remove_all(dir);
    Rng rng(11);
    Reading a, b;
    for (int s = 0; s < 2; ++s)
        for (int x = 0; x < W; ++x)
            for (int k = 0; k < play::realgame::POINTS; ++k) a.side[s].point[x][k] = Cell(rng.below(9)), b.side[s].point[x][k] = Cell(rng.below(9));
    a.side[1].notice = 17, a.side[0].next[1] = {3, 4}, a.side[0].nextRead[1] = true, b.side[0].unsure = 5;
    const Layout l = sampleLayout();
    Canvas pic(40, 24, l);
    for (uint8_t& v : pic.pixels) v = uint8_t(rng.below(256));
    for (size_t i = 3; i < pic.pixels.size(); i += 4) pic.pixels[i] = 255; // (a picture of a window is opaque; BMP keeps no opacity)
    {
        Record r;
        check(r.open(dir, "the head\nof the record"), "the record is not made");
        r.reading(a, 1000, 2240, 1260);
        r.pad({1000, BTN_LEFT | BTN_CW, 0x1004, 1});
        r.reading(b, 1001, 2240, 1260);
        r.event(1001, "a line");
        // Pictures: frame 1000 kept (none before), 1010 not (too soon), 1020 asked for and kept, 1030 asked for and not
        // (too soon after 1020), then 1000 + PICTURE_EVERY kept.
        check(r.offer(pic.picture(), 1000) && !r.offer(pic.picture(), 1010), "the pictures at any time are not kept every PICTURE_EVERY frames");
        r.ask("miss");
        check(r.offer(pic.picture(), 1020), "the picture asked for is not kept");
        r.ask("doubt");
        check(!r.offer(pic.picture(), 1030), "a picture asked for is kept sooner than PICTURE_GAP frames after the last");
        check(r.offer(pic.picture(), 1000 + Record::PICTURE_EVERY), "the picture at any time is not kept after PICTURE_EVERY frames");
        r.close();
    }
    RecordReader in;
    check(in.open(dir / "readings.bin"), "readings.bin is not read back");
    Reading back;
    int64_t frame = 0;
    int w = 0, h = 0;
    PadRecord p;
    const auto same = [](const Reading& x, const Reading& y) { return std::memcmp(&x.side[0], &y.side[0], sizeof(SideRead)) == 0 && std::memcmp(&x.side[1], &y.side[1], sizeof(SideRead)) == 0; };
    check(in.next(back, frame, w, h, p) == RECORD_READING && frame == 1000 && w == 2240 && h == 1260 && same(back, a), "the first reading is read back otherwise");
    check(in.next(back, frame, w, h, p) == RECORD_PAD && p.frame == 1000 && p.buttons == (BTN_LEFT | BTN_CW) && p.pad == 0x1004 && p.by == 1, "the buttons are read back otherwise");
    check(in.next(back, frame, w, h, p) == RECORD_READING && frame == 1001 && same(back, b), "the second reading is read back otherwise");
    check(in.next(back, frame, w, h, p) == 0, "readings.bin has more than was written");
    in.close();
    std::ifstream events(dir / "events.txt", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(events)), std::istreambuf_iterator<char>());
    events.close();
    check(text.rfind("the head\nof the record\n", 0) == 0 && text.find("1001 a line\n") != std::string::npos, "events.txt does not have the head and the line");
    for (const std::string& name : std::vector<std::string>{"1000.bmp", "1020-miss.bmp", std::to_string(1000 + Record::PICTURE_EVERY) + ".bmp"}) {
        std::vector<uint8_t> pixels;
        check(loadBmp(dir / name, pixels, w, h) && w == pic.width && h == pic.height && pixels == pic.pixels, "the picture " + name + " is not written as it was");
        check(text.find("picture " + name) != std::string::npos, "events.txt does not name the picture " + name);
    }
    check(!std::filesystem::exists(dir / "1010.bmp") && !std::filesystem::exists(dir / "1030-doubt.bmp"), "a picture is kept that was not wanted");
    // At most MAX_PICTURES.
    {
        Record r;
        check(r.open(dir / "many", ""), "the record is not made");
        int taken = 0;
        for (int i = 0; i < Record::MAX_PICTURES + 20; ++i) {
            bool kept = r.offer(pic.picture(), int64_t(i) * Record::PICTURE_EVERY);
            // (a picture dropped as the writer is four behind is offered again once it has caught up: waiting 3 ms after
            //  each, 177 of 200 were kept with eight copies of these tests running at once)
            for (int k = 0; k < 5000 && !kept && r.picturesTaken() < Record::MAX_PICTURES; ++k) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                kept = r.offer(pic.picture(), int64_t(i) * Record::PICTURE_EVERY);
            }
            taken += kept;
        }
        r.close();
        int files = 0;
        for (const auto& e : std::filesystem::directory_iterator(dir / "many")) files += e.path().extension() == ".bmp";
        check(taken == Record::MAX_PICTURES && files == Record::MAX_PICTURES, "not MAX_PICTURES pictures are kept: " + std::to_string(taken) + ", " + std::to_string(files) + " written");
    }
    std::filesystem::remove_all(dir);
    // The driver noting what it does: the same buttons, and the notes.
    DriveCounts plain, noted, shakyNoted;
    std::vector<uint8_t> sentPlain, sentNoted;
    std::vector<std::pair<int64_t, std::string>> notes, shakyNotes;
    driveRound(62, plain, {.lag = 2, .frames = 1500, .sentOut = &sentPlain});
    driveRound(62, noted, {.lag = 2, .frames = 1500, .notes = &notes, .sentOut = &sentNoted});
    check(sentPlain == sentNoted && plain.hits == noted.hits, "the driver noting what it does sends other buttons");
    check(hasNote(notes, " begun") && hasNote(notes, "brought to column") && hasNote(notes, "lag measured: 2 frames"), "the driver does not note the pairs begun, the placements or the lag");
    driveRound(71, shakyNoted, {.lag = 2, .shaky = true, .frames = 1500, .notes = &shakyNotes});
    check(shakyNoted.corrected == 0 || hasNote(shakyNotes, "put right: the engine had"), "the driver does not note a pair put right");
    // ... and why (Driver::REASONS): in a round with the screen of 2P lit as one pair in three appears and garbage falling
    // before them, the pairs begun from the screen and what kept them from being begun early, the kind of each choice and
    // the garbage coming, and the pairs that appeared with the own side not read and how long it was so.
    if constexpr (Driver::REASONS) {
        DriveCounts lit;
        std::vector<std::pair<int64_t, std::string>> why;
        driveRound(63, lit, {.lag = 5, .frames = 2500, .notes = &why, .litAsAppears = 30, .garbageAsLit = 6});
        int notEarly = 0, kinds = 0, lights = 0, cleared = 0;
        for (const auto& [at, line] : why) {
            notEarly += line.find(" not begun early: ") != std::string::npos;
            kinds += line.find("brought to column") != std::string::npos && line.find(" confirmed]") != std::string::npos;
            lights += line.find(" appears with the own side not read: ") != std::string::npos;
            cleared += line.find(": the own side read clear again after ") != std::string::npos;
        }
        check(notEarly > 0 && kinds > 0 && lights > 0 && cleared > 0, "the driver does not note why: not begun early " + std::to_string(notEarly) + ", choices with their kind " + std::to_string(kinds) +
                                                                          ", pairs appearing unread " + std::to_string(lights) + ", read clear again " + std::to_string(cleared));
    }
    std::cout << "the record of a reading: read back the same, pictures kept as they should be; the driver noting sends the same buttons (" << notes.size() << " notes)\n";
}

// Trackers made and reset on several threads at once are numbered once each (Tracker::id: the image thread and the
// memory worker both make them).
static void testTrackerIdsOnThreads() {
    constexpr int THREADS = 8, RESETS = 50000;
    std::vector<std::vector<uint64_t>> ids(THREADS);
    std::atomic<int> ready{0};
    std::vector<std::thread> threads;
    for (int k = 0; k < THREADS; ++k)
        threads.emplace_back([&, k] {
            Tracker t;
            ids[size_t(k)].reserve(RESETS);
            ++ready;
            while (ready.load() < THREADS) std::this_thread::yield();
            for (int i = 0; i < RESETS; ++i) t.reset(), ids[size_t(k)].push_back(t.id);
        });
    for (std::thread& th : threads) th.join();
    std::set<uint64_t> all;
    for (const auto& v : ids) all.insert(v.begin(), v.end());
    check(all.size() == size_t(THREADS) * RESETS, "trackers reset on several threads at once share a number: " + std::to_string(size_t(THREADS) * RESETS - all.size()) + " twice");
    std::cout << "trackers made on several threads at once are numbered once each\n";
}

// What a pair learnt and learnt otherwise leaves for the film of the windows: the frame it was learnt wrong in, and the
// frame the other window showed it in when the two differ.
static void testLearntAgainNoted() {
    Reading empty;
    for (SideRead& side : empty.side) {
        for (auto& column : side.point)
            for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
        side.next[0] = {5, 1}, side.next[1] = {3, 3};
        side.nextRead[0] = side.nextRead[1] = true;
    }
    const auto window = [&](int s, Pair a, Pair b) {
        Reading r = empty;
        r.side[s].next[0] = a, r.side[s].next[1] = b;
        return r;
    };
    {
        Tracker t;
        int64_t at = 70000;
        for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
        check(t.relearnt[0] == 0 && t.relearnt[1] == 0 && t.unlike == 0, "pairs read alike are noted as learnt again");
        // (the window moved on, no pair seen: taken once it has stood windowMove readings, its pairs sure pairGap frames
        //  after it moved on; learnt otherwise once it has stood longer than it showed them)
        const int64_t wrong = at;
        for (int f = 0; f < t.windowMove + t.pairGap; ++f) t.step(window(0, {3, 3}, {4, 1}), at++);
        const int64_t learntAt = t.learntAt[0][2];
        check(learntAt >= wrong && learntAt < at, "the frame a pair was learnt in is not kept");
        const std::tuple<size_t, size_t, int> countsWere{t.pairsLearnt(), t.knownCount(), t.aligns};
        const std::vector<uint16_t> shownWere = t.pairsShown(0);
        for (int f = 0; f < 30; ++f) t.step(window(0, {3, 3}, {2, 1}), at++);
        check(t.relearnt[0] == 1 && t.relearnt[1] == 0 && t.doubts == 1, "a pair learnt otherwise is not noted for its side");
        // (what Driver::knowColours compares: the three counts stay, the pairs shown do not)
        const std::tuple<size_t, size_t, int> countsNow{t.pairsLearnt(), t.knownCount(), t.aligns};
        check(countsNow == countsWere && t.pairOf(0, 2).axis == 2 && t.pairOf(0, 2).child == 1, "the pair read again otherwise is not the case the counts miss");
        check(t.pairsShown(0) != shownWere && t.pairsShown(0)[2] == uint16_t(256 + 2 * 16 + 1), "a pair read again otherwise at the same place leaves the pairs shown as they were");
        check(t.relearntFrom[0] == learntAt, "a pair learnt otherwise does not give the frame it was learnt wrong in");
        check(t.learntAt[0][2] > learntAt, "the frame a pair was learnt in is not that of the last time");
    }
    {
        Tracker t;
        int64_t at = 80000;
        for (int f = 0; f < t.roundGap + 5; ++f) t.step(empty, at++);
        for (int f = 0; f < t.windowMove + t.pairGap; ++f) t.step(window(0, {3, 3}, {4, 1}), at++);
        const int64_t first = t.learntAt[0][2];
        Reading both = window(0, {3, 3}, {4, 1});
        both.side[1].next[0] = {3, 3}, both.side[1].next[1] = {2, 1};
        for (int f = 0; f < t.windowMove + t.pairGap; ++f) t.step(both, at++);
        check(t.unlike == 1 && t.unlikeFrom == first, "a pair the two windows show otherwise is not noted with the frame the other showed it in");
    }
    std::cout << "a pair learnt again or shown otherwise by the other window is noted with its frames\n";
}

// A picture all of one value (the fourth byte 255, as a window's).
static void fillPicture(Canvas& c, uint8_t value) {
    std::fill(c.pixels.begin(), c.pixels.end(), value);
    for (size_t i = 3; i < c.pixels.size(); i += 4) c.pixels[i] = 255;
}

static void testWindowFilm(const std::string& folder) {
    const std::filesystem::path dir = std::filesystem::path(folder) / "realgame-film-test";
    std::filesystem::remove_all(dir);
    const Layout l = measuredLayout();
    Canvas pic(1080, 608, l);
    const auto value = [](int64_t frame) { return uint8_t(frame % 251); };
    Reading r;
    r.side[0].next[0] = {1, 2}, r.side[0].next[1] = {3, 4};
    r.side[0].nextRead[0] = r.side[0].nextRead[1] = true;
    r.side[1].next[0] = {2, 2}, r.side[1].nextRead[0] = true;
    const auto play = [&](WindowFilm& f, int64_t from, int64_t to) {
        for (int64_t k = from; k < to; ++k) fillPicture(pic, value(k)), f.take(pic.picture(), k, r, l);
    };
    {
        // Not open (the build without the parts for finding faults): nothing kept and nothing written.
        WindowFilm f;
        play(f, 0, 3);
        check(!f.isOpen() && f.framesHeld() == 0 && !f.ask(WindowFilm::RELEARNT, 1), "a film not open keeps pictures");
    }
    {
        WindowFilm f;
        check(f.open(dir), "the film is not made");
        play(f, 1000, 1021);
        check(f.ask(WindowFilm::RELEARNT, 1020), "a frame asked for is refused");
        check(!f.ask(WindowFilm::RELEARNT, 1022), "a frame inside the sheet asked for last is asked for again");
        play(f, 1021, 1030);
        const std::filesystem::path sheet = dir / "1020-relearnt.bmp";
        // (the frames after it have not all come)
        check(!std::filesystem::exists(sheet), "a sheet is written before the frames after it came");
        play(f, 1030, 1032);
        f.close();
        std::vector<uint8_t> pixels;
        int w = 0, h = 0;
        check(loadBmp(sheet, pixels, w, h), "the sheet is not written");
        const WindowFilm::Box a = WindowFilm::boxOf(l.side[0], l, pic.width, pic.height), b = WindowFilm::boxOf(l.side[1], l, pic.width, pic.height);
        check(a.w > 0 && b.w > 0 && a.h > 0, "a window has no box");
        const int cellW = a.w + b.w + WindowFilm::SIDE_GAP, cellH = std::max(a.h, b.h) + WindowFilm::BAR + WindowFilm::ROW_GAP;
        const int frames = WindowFilm::BEFORE + WindowFilm::AFTER + 1, rows = (frames + WindowFilm::COLUMNS - 1) / WindowFilm::COLUMNS;
        check(w == WindowFilm::COLUMNS * (cellW + WindowFilm::ROW_GAP) && h == rows * cellH, "the sheet is of another size: " + std::to_string(w) + " x " + std::to_string(h));
        // Each cell the two windows of its frame, in the order of the frames; the bar over the frame asked for red.
        const auto at = [&](int x, int y, int c) { return pixels[(size_t(y) * size_t(w) + size_t(x)) * 4 + size_t(c)]; };
        for (int i = 0; i < frames; ++i) {
            const int x = i % WindowFilm::COLUMNS * (cellW + WindowFilm::ROW_GAP), y = i / WindowFilm::COLUMNS * cellH;
            const uint8_t want = value(1020 - WindowFilm::BEFORE + i);
            check(at(x + 1, y + WindowFilm::BAR + 1, 0) == want && at(x + a.w + WindowFilm::SIDE_GAP + 1, y + WindowFilm::BAR + 1, 0) == want, "cell " + std::to_string(i) + " is not of its frame");
            const bool red = at(x + 1, y + 1, 2) == 255 && at(x + 1, y + 1, 0) == 0;
            check(red == (i == WindowFilm::BEFORE), "the bar of cell " + std::to_string(i) + " tells otherwise");
        }
        std::ifstream notes(dir / "1020-relearnt.txt", std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(notes)), std::istreambuf_iterator<char>());
        notes.close();
        check(text.find("1000 1P 12 34 2P 22 ?\n") != std::string::npos && text.find("1030 1P 12 34 2P 22 ?\n") != std::string::npos, "the notes do not give what each frame read");
        check(text.find("box 1P " + std::to_string(a.x) + ' ' + std::to_string(a.y) + ' ' + std::to_string(a.w) + ' ' + std::to_string(a.h)) != std::string::npos, "the notes do not give the box of a window");
    }
    {
        // A pair learnt long before: two sheets; close by: one, with both frames marked. Frames not held any more are left out.
        WindowFilm f;
        check(f.open(dir / "two"), "the film is not made");
        play(f, 2000, 2100);
        f.askBetween(WindowFilm::UNLIKE, 2010, 2090);
        f.askBetween(WindowFilm::RELEARNT, 2085, 2090);
        play(f, 2100, 2101);
        f.close();
        check(std::filesystem::exists(dir / "two" / "2010-unlike.bmp") && std::filesystem::exists(dir / "two" / "2090-unlike.bmp"), "a pair learnt long before does not give two sheets");
        check(std::filesystem::exists(dir / "two" / "2090-relearnt.bmp") && !std::filesystem::exists(dir / "two" / "2085-relearnt.bmp"), "a pair learnt just before does not give one sheet");
        std::ifstream notes(dir / "two" / "2090-relearnt.txt", std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(notes)), std::istreambuf_iterator<char>());
        check(text.find("2065 1P") != std::string::npos && text.find("2100 1P") != std::string::npos && text.find("marks 2085 2090") != std::string::npos, "the one sheet does not cover both frames");
    }
    {
        // Pictures of another size: the frames held go, a sheet of one size. The film stays bounded.
        WindowFilm f;
        check(f.open(dir / "size"), "the film is not made");
        play(f, 3000, 3005);
        Canvas other(540, 304, l);
        fillPicture(other, 9);
        f.take(other.picture(), 3005, r, l);
        check(f.framesHeld() == 1, "the frames of another size stay");
        f.close();
        WindowFilm g;
        check(g.open(dir / "bound"), "the film is not made");
        const int most = WindowFilm::framesFor(pic.width, pic.height, l);
        check(most > 0 && most <= WindowFilm::MOST_FRAMES, "the film holds no frames");
        play(g, 4000, 4000 + most + 25);
        check(g.framesHeld() == most, "the film holds more than it may: " + std::to_string(g.framesHeld()));
        g.close();
        // At most so many sheets of a kind.
        WindowFilm m;
        check(m.open(dir / "many"), "the film is not made");
        play(m, 5000, 5001);
        int asked = 0;
        for (int i = 0; i < WindowFilm::MOST_SHEETS[WindowFilm::SLIDING] + 5; ++i) asked += m.ask(WindowFilm::SLIDING, 5000 + int64_t(i) * 1000);
        check(asked == WindowFilm::MOST_SHEETS[WindowFilm::SLIDING], "not so many sheets of a kind are asked for: " + std::to_string(asked));
        check(m.ask(WindowFilm::UNSEEN, 5000), "a kind counts against another");
    }
    {
        // What the tracker notes asks for the sheets: a pair learnt otherwise, a window sliding; a pair alike in a row
        // standing long does not.
        Reading empty;
        for (SideRead& side : empty.side) {
            for (auto& column : side.point)
                for (int k = 0; k < play::realgame::POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : EMPTY;
            side.next[0] = {5, 1}, side.next[1] = {3, 3};
            side.nextRead[0] = side.nextRead[1] = true;
        }
        Tracker t;
        WindowFilm f;
        check(f.open(dir / "noted"), "the film is not made");
        int64_t at = 90000;
        const auto show = [&](Pair a, Pair b, int times) {
            Reading w = empty;
            w.side[0].next[0] = a, w.side[0].next[1] = b;
            for (int n = 0; n < times; ++n) {
                fillPicture(pic, value(at));
                t.step(w, at), f.take(pic.picture(), at, w, l), f.note(t, at);
                ++at;
            }
        };
        show({5, 1}, {3, 3}, t.roundGap + 5);
        // (moved on, no pair seen: its pairs sure windowMove + pairGap readings on; learnt otherwise by a window standing
        //  longer than it showed them)
        show({3, 3}, {4, 1}, t.windowMove + t.pairGap);
        show({3, 3}, {2, 1}, 30);
        show({2, 2}, {2, 2}, 4);
        show({2, 1}, {4, 4}, 40);
        show({4, 4}, {4, 4}, 40);
        show({4, 4}, {1, 2}, 40);
        f.close();
        std::map<std::string, int> kinds;
        for (const auto& e : std::filesystem::directory_iterator(dir / "noted"))
            if (e.path().extension() == ".bmp") ++kinds[e.path().stem().string().substr(e.path().stem().string().find('-') + 1)];
        // (the window moving on three times more with no pair seen: the pairs before were put unseen, a sheet each)
        check(kinds["relearnt"] == 1 && kinds["sliding"] == 1 && kinds["unlike"] == 0 && kinds["doubt"] == 0 && kinds["unseen"] == 3,
              "the tracker's notes ask for other sheets: relearnt " + std::to_string(kinds["relearnt"]) + ", sliding " + std::to_string(kinds["sliding"]) + ", unlike " +
                  std::to_string(kinds["unlike"]) + ", doubt " + std::to_string(kinds["doubt"]) + ", unseen " + std::to_string(kinds["unseen"]));
    }
    std::filesystem::remove_all(dir);
    // The picture the real game gives, as long as the capture's thread takes for one.
    {
        Canvas full(2161, 1216, l);
        fillPicture(full, 7);
        WindowFilm f;
        check(f.open(dir), "the film is not made");
        const auto began = std::chrono::steady_clock::now();
        const int n = 2000;
        for (int k = 0; k < n; ++k) f.take(full.picture(), k, r, l);
        const auto took = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count();
        f.close();
        std::filesystem::remove_all(dir);
        std::cout << "the film of the windows: frames kept, sheets written as they should be (" << took / n << " us a picture of the real game's size)\n";
    }
}

static void testPicture(const std::string& folder) {
    const Layout l = sampleLayout();
    Canvas c(301, 173, l); // (rows of an odd length)
    Rng rng(5);
    for (uint8_t& b : c.pixels) b = uint8_t(rng.below(256));
    for (size_t i = 3; i < c.pixels.size(); i += 4) c.pixels[i] = 255;
    const std::filesystem::path file = std::filesystem::path(folder) / "realgame-picture.bmp";
    check(saveBmp(file, c.picture()), "the picture is not saved");
    std::vector<uint8_t> back;
    int w = 0, h = 0;
    check(loadBmp(file, back, w, h) && w == c.width && h == c.height && back == c.pixels, "the picture saved and read again is another one");
    std::filesystem::remove(file);
    std::cout << "a picture saved and read again is the same\n";
}

// The pad is driven as the frame of the game that reads its buttons, counted as the pictures count: the frame of the
// last picture followed, one on for each time the game has read the pad since that picture was shown (just after each
// frame of 1/60 s from it) - not as the frame of the clock it is driven in, which is cut at another point of a frame than
// the pictures' and goes a frame off them as their time goes round it. The buttons for a picture are set away from where
// the game reads them, and those of a frame with no picture after the time a picture's would have been set and before
// the game reads the pad again. (PlayPace::frameSet; a pace without it drives as the clock.)
static void testDrivenAsThePicturesCount() {
    PlayPace p;
    const int64_t F = PlayPace::FRAME;
    // (the time the capture gives for a picture, 0.4 frames after the clock's frame 200 began, is later than the picture
    //  comes in: in the clock's frame 199)
    const int64_t shown = 200 * F + F * 4 / 10, came = 199 * F + F * 9 / 10;
    check(p.take(200, shown, came) == 200, "a picture is not followed as the frame it was shown in");
    check(drivenFrame(p, came + F / 10, -1) == 200 && drivenFrame(p, shown, -1) == 200,
          "buttons set before the picture followed last is shown are not driven as its frame: the game reads them as it shows it");
    check(drivenFrame(p, shown + F * 3 / 20, -1) == 201 && drivenFrame(p, shown + F, -1) == 201 && drivenFrame(p, shown + F + F * 3 / 20, -1) == 202,
          "buttons set after the game has read the pad are not driven as the frame after");
    // (the buttons of a picture: set after the game has read the pad for the picture's frame, and well before it reads
    //  it again - not within a fifth of a frame of either)
    const int64_t set = p.sendAt(came + F / 10);
    check(set - shown >= F / 5 && shown + F - set >= F / 2 && drivenFrame(p, set, -1) == 201, "the buttons of a picture are set near where the game reads the pad");
    // (no picture in the next frame: driven after the buttons of its picture would have been set, a fifth of a frame or
    //  more before the game reads the pad again, as the frame after)
    const int64_t due = p.due();
    check(due > set + F && shown + 2 * F - due >= F / 5, "a frame with no picture is driven before a picture's buttons would be set, or as the game reads the pad");
    p.filledAt(due);
    check(drivenFrame(p, due, 201) == 202, "a drive with no picture is not driven as the frame after the last one");
    check(p.due() == due + F, "the frame after one with no picture is not driven a frame later");
    // (the picture of that frame comes in after all: its buttons, set at once, are of the same frame)
    const int64_t late = due + F / 20;
    check(p.take(201, shown + F, late) == 201 && drivenFrame(p, p.sendAt(late), 202) == 202, "a picture that comes in after its frame was driven with none is driven as another frame");
    check(p.take(203, shown + 3 * F, shown + 3 * F - F / 2) == 203 && drivenFrame(p, p.sendAt(shown + 3 * F - F / 2), 202) == 204,
          "a frame left out between two pictures is left out of the frames driven");
    std::cout << "the pad driven as the frames of the game that read its buttons, counted as the pictures count\n";
}

// Rounds in time whose frames go round the clock's (TimedRun::drift), the time the capture gives for a picture later than
// the picture comes in, as on the real game: the lag the pictures of the pairs fit stays that of the pad as the pictures'
// time passes the points the frames of the clock are cut at. (Driven as the frame of the clock, the buttons reached the
// round a frame sooner or later as the driver counted them from there on, and the lag was taken anew some pairs later: on
// the real game five pairs of a round went elsewhere than the AI chose between two such changes.)
static void testFramesGoingRoundTheClock() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    long well = 0, otherwise = 0;
    for (const uint64_t seed : {130, 131, 132}) {
        std::vector<std::pair<int64_t, std::string>> notes;
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        DriveScenario how{.lag = 3, .frames = 4000, .given = std::move(a), .quietLanding = true};
        how.notes = &notes;
        how.timed.on = true, how.timed.phase = 0.45, how.timed.drift = 1.0 / 3000, how.timed.comes = -0.5, how.timed.dropOneIn = 0;
        driveRound(seed, n, std::move(how));
        // (the pairs whose pictures fitted a lag well - eight pictures or more, four in five of them right: the lag they
        //  fitted is that of the pad throughout)
        for (const auto& [at, line] : notes) {
            int lag = 0, pair = 0, right = 0, shots = 0;
            if (std::sscanf(line.c_str(), "lag measured: %d frames (pictures of pair %d: %d of %d right", &lag, &pair, &right, &shots) != 4) continue;
            if (shots >= 8 && right * 5 >= shots * 4) ++well, otherwise += lag != 3;
        }
    }
    const std::string counts = std::to_string(otherwise) + " of " + std::to_string(well) + " pairs whose pictures fitted a lag well fitted another than the pad's, " +
                               std::to_string(n.leftAlone) + " pairs left alone, " + std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose";
    check(n.locks >= 60 && well >= 5 && otherwise == 0 && n.leftAlone == 0 && n.hits * 100 >= n.locks * 95, "the frames of the round going round the clock's: " + counts);
    std::cout << "the frames of the round going round the clock's: " << counts << "\n";
}

// A pair the driver began before it appeared comes one to six frames later than the frames of the game tell, over the
// field it was begun over (in the records of the real game nine in ten of the pairs that came at another frame than
// foreseen came a frame or two off, the others three to nine frames later):
// the buttons sent for its first frames reach the round before it appears, and what they ask is done as it appears
// (Rules::preInput). The engine is set to the frame the screen shows it appear in, with what the pad held before; the
// placement chosen stands. (Begun again from the screen, the engine knew nothing of a turn the round had done as the
// pair appeared and sent it once more: six pairs of a record of the real game went down turned once too often.)
static void testPairLaterThanForeseen() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    std::vector<std::pair<int64_t, std::string>> notes;
    for (const uint64_t seed : {140, 141, 142, 143})
        for (const int late : {1, 2, 4, 6}) {
            std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            DriveScenario how{.lag = 5, .given = std::move(a), .hidden = 3, .movedHidden = 1, .quietLanding = true};
            how.notes = &notes, how.lateSpawn = late;
            driveRound(seed, n, std::move(how));
        }
    long set = 0;
    for (const auto& [at, line] : notes) set += line.find(" set to the frame it appeared in") != std::string::npos;
    const std::string counts = std::to_string(n.lateSpawns) + " pairs later than foreseen, " + std::to_string(set) + " set to the frame they appeared in, " +
                               std::to_string(n.lateHits) + " of " + std::to_string(n.lateLocks) + " of them where the AI chose, " + std::to_string(n.hits) + " of " +
                               std::to_string(n.locks) + " in all, " + std::to_string(n.leftAlone) + " left alone";
    check(n.lateSpawns >= 60 && set * 2 >= n.lateSpawns && n.leftAlone == 0 && n.lateHits * 100 >= n.lateLocks * 97 && n.hits * 100 >= n.locks * 97,
          "pairs that come later than foreseen: " + counts);
    std::cout << "pairs that come later than foreseen: " << counts << "\n";
}

// A pair put by the engine and still shown in the air is taken up again after two pictures in a row show it so
// (Driver::secondInAir): the same picture driven again in a frame no picture came in is not a second one; two pictures
// of frames one or two apart are, the second no higher.
static void testSecondInAirNeedsTwoPictures() {
    int64_t at = -1;
    int height = 0;
    const bool first = !play::realgame::Driver::secondInAir(500, 20, at, height);
    const bool same = !play::realgame::Driver::secondInAir(500, 20, at, height) && !play::realgame::Driver::secondInAir(500, 20, at, height);
    check(first && same, "a pair shown in the air: the same picture driven again is taken as the second picture of it");
    const bool next = play::realgame::Driver::secondInAir(501, 20, at, height);
    int64_t at2 = -1;
    int height2 = 0;
    play::realgame::Driver::secondInAir(500, 20, at2, height2);
    const bool twoApart = play::realgame::Driver::secondInAir(502, 19, at2, height2);
    int64_t at3 = -1;
    int height3 = 0;
    play::realgame::Driver::secondInAir(500, 20, at3, height3);
    const bool higher = !play::realgame::Driver::secondInAir(501, 21, at3, height3), threeApart = !play::realgame::Driver::secondInAir(504, 21, at3, height3);
    check(next && twoApart && higher && threeApart,"a pair shown in the air: two pictures of it in a row are not told so");
}

// The round stops with a pair of 2P a few frames in play, turns and moves for it still on their way, and stands still for
// some frames more after its pictures are clear again, taking no button (on the real game for ten frames): the pair, in
// the air long after the engine put it, is not held down before it is taken up again, and once a turn or a move has been
// sent for it then, the down button waits for a picture that shows them taken - one that shows them lost has the pair
// taken up once more, and they are sent again. (Held down as the screen was read again, the pair of the real game lost
// the turn sent as it was taken up and went down as it was.)
static void testStillAfterTheStop() {
    DriveCounts n;
    for (const uint64_t seed : {120, 121, 122, 123, 124, 125})
        driveRound(seed, n, {.lag = 5, .frames = 9000, .pauseFor = 200, .pauseEvery = 3, .pauseAfter = 5, .pauseClear = 11});
    const std::string counts = std::to_string(n.pauses) + " stops, " + std::to_string(n.leftAlone) + " pairs left alone, " + std::to_string(n.leftLying) + " left lying, " + std::to_string(n.downAtSpawn) +
                               " took the down button as they appeared; " + std::to_string(n.pausedHits) + " of " + std::to_string(n.pausedLocks) +
                               " pairs in play as it stopped where the AI had chosen before, " + std::to_string(n.hits) + " of " + std::to_string(n.locks) +
                               " in all where the AI chose";
    check(n.pauses >= 30 && n.leftAlone == 0 && n.leftLying == 0 && n.downAtSpawn == 0 && n.pausedLocks + 2 >= n.pauses && n.pausedHits * 100 >= n.pausedLocks * 95,
          "the round still for a while after a stop: " + counts);
    std::cout << "the round still for a while after a stop: " << counts << "\n";
}

// A pair begun unseen, under a light, is out of sight for a while after the light and takes no down button meanwhile
// (turned up into the 13th row, both pieces above the screen), the engine having put it: the pieces at rest are still those
// it was begun over, and the down button is held on until the screen shows it come to rest. (Let go as a clear picture
// showed nothing above the pieces at rest, the pair of the real game came down by itself for 30 frames.)
static void testUnseenPairOutOfSight() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {150, 151, 152, 153}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        DriveScenario how{.lag = 5, .given = std::move(a), .quietLanding = true, .litAsAppears = 20};
        how.unseenAloft = 30;
        driveRound(seed, n, std::move(how));
    }
    // (left alone otherwise: a pair lit as it appears that the window does not tell of by the pairs it shows - the third
    //  of three pairs alike - is not begun unseen: 2 of some 130 pairs lit so in these rounds, counted apart. Taking the
    //  window's slide for its move - away a few readings, standing again as it stood - began pairs that had not come
    //  on four records of the real game, and counted pairs too many: Driver::appeared, Tracker::readWindow.)
    const std::string counts = std::to_string(n.aloft) + " pairs out of sight after a light, " + std::to_string(n.aloftAlone) + " of them left alone (" +
                               std::to_string(n.leftAlone) + " pairs in all, " + std::to_string(n.aloneAlike) + " of them the third of three pairs alike), " +
                               std::to_string(n.downAtSpawn) + " took the down button as they appeared (" + std::to_string(n.downAlike) + " of them such a third pair), " +
                               std::to_string(n.hits) + " of " + std::to_string(n.locks) + " where the AI chose";
    check(n.aloft >= 12 && n.aloftAlone == 0 && n.leftAlone == n.aloneAlike && n.downAtSpawn == n.downAlike && n.hits * 100 >= n.locks * 97,
          "pairs begun unseen and out of sight after the light: " + counts);
    std::cout << "pairs begun unseen and out of sight after the light: " << counts << "\n";
}

// A pair that turns near the top of the screen is read for some pictures as the pair upside down, its axis above the
// screen (the child on its way round: one piece of its colour at the top of a column, nothing above it on the screen):
// the engine's pair, which turned a few frames before, is not put right for such pictures. (Put right "in the 13th row,
// child down" from two of them alike, its way planned again from there, pairs of two records of the real game went
// elsewhere than the AI chose - the engine had had them where the pictures after showed them.)
static void testTurnNearTheTopReadUpsideDown() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {160, 161, 162, 163, 164, 165}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .quietLanding = true, .topSwing = 4});
    }
    const std::string counts = std::to_string(n.swings) + " turns near the top drawn as the pair upside down, " + std::to_string(n.swingCorrected) +
                               " pictures of them put the engine's pair right; " + std::to_string(n.hits) + " of " + std::to_string(n.locks) + " pairs where the AI chose, " +
                               std::to_string(n.leftAlone) + " left alone";
    check(n.swings >= 30 && n.swingCorrected == 0 && n.leftAlone == 0 && n.hits * 100 >= n.locks * 97, "turns near the top read as the pair upside down: " + counts);
    std::cout << "turns near the top read as the pair upside down: " << counts << "\n";
}

// A pair in the 13th row is above the screen; turning or moving up there it is drawn for a picture or two with one
// piece in the upper half of the 12th row, and Tracker reads one piece with the place above it beyond the screen as
// the pair with its child up there: the engine's pair, in the 13th row then or a few frames before, is not put right
// for such a picture. (Put right so "in the 12th row, half up, child up", pairs on their way over a column twelve
// high had that way sent again from there, on a record of the real game; with nothing put right, the pair after each
// appeared in the frame the engine foresaw it in, 3 to 21 frames from it otherwise - one next pair went down where it
// appeared.)
static void testOnePieceReadWhilePairAloft() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {120, 121, 122, 123, 124, 125}) {
        std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .quietLanding = true, .aloftOne = 3});
    }
    const std::string counts = std::to_string(n.aloftOnes) + " pairs lying in the 13th row drawn as one piece in the 12th, " + std::to_string(n.aloftOneCorrected) +
                               " pictures of them put the engine's pair right; " + std::to_string(n.hits) + " of " + std::to_string(n.locks) + " pairs where the AI chose, " +
                               std::to_string(n.leftAlone) + " left alone";
    check(n.aloftOnes >= 10 && n.aloftOneCorrected == 0 && n.leftAlone == 0 && n.hits * 100 >= n.locks * 97, "one piece read as the pair while it is in the 13th row: " + counts);
    std::cout << "one piece read as the pair while it is in the 13th row: " << counts << "\n";
}

// The mark the real game draws in the 12th row of the third column is read as a piece of a colour now and then; of
// the colour of the axis of the pair in play, Tracker reads the pair there, its child up above the screen. The
// engine's pair, no piece of it in that column in the 12th row or above, is not put right for such a picture. (Put
// right so, a pair that had left the column eight frames before was turned again from there and went down turned
// otherwise than the AI chose, on a record of the real game.)
static void testMarkOfTheGameReadAsPair() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const uint64_t seed : {160, 161, 162, 163, 164, 165}) {
        std::unique_ptr<ai::Agent> a = ai::makeAgent("x3", narrow);
        Driver::prepare(a.get());
        driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .quietLanding = true, .markRead = 3, .shownRows = 12});
    }
    const std::string counts = std::to_string(n.marks) + " pairs that left the third column drawn as a piece in the cell of the mark, " + std::to_string(n.markCorrected) +
                               " pictures of them put the engine's pair right; " + std::to_string(n.hits) + " of " + std::to_string(n.locks) + " pairs where the AI chose, " +
                               std::to_string(n.leftAlone) + " left alone";
    check(n.marks >= 30 && n.markCorrected == 0 && n.leftAlone == 0 && n.hits * 100 >= n.locks * 97, "the mark of the game read as the pair: " + counts);
    std::cout << "the mark of the game read as the pair: " << counts << "\n";
}

// A pair in the 13th row that has turns or moves yet to make takes no down button: aloft it steps down half a cell 13
// frames after its last step, and the way over a column twelve high must be made before that. (The AI of the mode sends
// the down button while a second choice is on its way, in every frame in which that loses nothing as the engine has it:
// taken in the 13th row on a record of the real game, it left one frame for the first move over the column, and the
// three moves came to nothing.) The same rounds as testModeUsesThirteenthRow; and those rounds with the game's pair
// half a cell above the engine's now and then (DriveScenario::tableFall), where the engine has the pair a step lower
// while the game has it in the 13th row still.
static void testNoDownAloftInTheThirteenthRow() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    std::string counts;
    for (const bool off : {false, true}) {
        DriveCounts n;
        for (const uint64_t seed : {120, 121, 122, 123, 124, 125}) {
            std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            driveRound(seed, n, {.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true, .tableFall = off});
        }
        const std::string here = std::string(off ? "; the game's pair half a cell above the engine's now and then: " : "") + std::to_string(n.highPairs) +
                                 " pairs taken up into the 13th row, " + std::to_string(n.downAloft) + " frames of them took the down button there before they were over their column; " +
                                 std::to_string(n.downAfterQuick) + " frames took it one or two frames after one of " + std::to_string(n.quickTurns) + " quick turns; " +
                                 std::to_string(n.hits) + " of " + std::to_string(n.locks) + " pairs where the AI chose, " + std::to_string(n.leftAlone) + " left alone";
        counts += here;
        // (the frames after a quick turn, where Driver::play holds the down button back too - one sent so was not taken on
        //  a record of the real game -, are counted and printed)
        check(n.highPairs >= 20 && n.downAloft == 0 && n.leftAlone == 0 && n.hits * 100 >= n.locks * (off ? 95 : 98), "no down button aloft in the 13th row: " + counts);
    }
    std::cout << "no down button aloft in the 13th row: " << counts << "\n";
}

// The fall is counted on while a pair lies (Timing::fallOnGround, the real game: realGameTiming): a pair that loses its
// ground has fallen what it would have fallen meanwhile. (A record of the real game: a pair that lay on the higher of two
// columns with 70 of its step fallen was turned upright five frames later and stepped down in that frame - 70 + 6 x 10 =
// 130 -; the engine, which began the count again at 70, had it step down five frames later, and the move over the higher
// column it sent in between came to nothing.) With the tables of this game nothing is counted.
static void testFallCountedWhileLying() {
    const Timing real = realGameTiming(), plain;
    check(real.fallOnGround && !plain.fallOnGround, "the fall counted while a pair lies: the real game only");
    GameField g;
    addGarbage(g, 3, 8), addGarbage(g, 4, 9);
    // (frames from the turn to the step down, the turn's frame counted; the pair after one frame more)
    const auto freed = [&](const Timing& t, int lain, PairControl* next = nullptr) {
        PairControl p;
        p.x = 3, p.y = 9, p.upper = false, p.dir = RIGHT, p.gain = 70;
        for (int k = 0; k < lain; ++k) stepPair(p, g, 0, t);
        check(p.grounded && !p.locked && p.groundFrames == lain && p.y == 9 && !p.upper, "the pair of the test does not lie on the higher column");
        int frames = 0;
        for (uint8_t b = BTN_CCW; frames < 40 && p.y == 9 && !p.upper; b = 0) stepPair(p, g, b, t), ++frames;
        check(p.dir == UP && p.x == 3 && p.y == 8 && p.upper && !p.locked, "the pair of the test, turned upright, does not step down into its column");
        if (next) *next = p, stepPair(*next, g, 0, t);
        return frames;
    };
    const int now = freed(real, 5), before = freed(plain, 5), early = freed(real, 2), earlyBefore = freed(plain, 2);
    PairControl late, lateBefore;
    const int afterLong = freed(real, 30, &late), longBefore = freed(plain, 30, &lateBefore);
    const std::string counts = "after 5 frames " + std::to_string(now) + " (as this game's tables have it " + std::to_string(before) + "), after 2 frames " + std::to_string(early) +
                               " (" + std::to_string(earlyBefore) + "), after 30 frames " + std::to_string(afterLong) + " ("+ std::to_string(longBefore) + ")";
    // (70 + 5 x 10 lain + 10: the step in the turn's frame; 70 + 2 x 10 lain: 100, 110, 120, 130; without the count 80 ... 130)
    check(now == 1 && early == 4 && before == 6 && earlyBefore == 6 && longBefore == 6, "frames from losing the ground to the step down: " + counts);
    // A pair that lay until a step had come due steps down in the frame it loses its ground, once (70 + 30 x 10 = 370:
    // the step in the turn's frame, and none in the frame after that). (A record of the real game: a pair that lay
    // four frames with 100 of its step fallen - 140 - was half a cell lower in the frame it was moved off the column
    // it lay on; with the count gone round, 12 of the step due next, the engine had it step down eleven frames later
    // and a picture put it right.)
    check(afterLong == 1 && late.y == 8 && late.upper && lateBefore.y == 8 && lateBefore.upper, "a pair that lay until a step had come due steps down as it loses its ground, once");
    // A floor kick of a pair that lies leaves the count as it is. (The record: two columns of a height, the pair lying
    // across them four frames with 2/256 left of its last step, kicked upright, turned on to lie over the lower column
    // beside it four frames later - 42 + 4 x 10, then 92, 102, 112, 122, 132: the step in the fifth frame from that
    // turn, and a move in the fifth frame, made before the fall, still finds the pair a row up. From liftGain: 64 + 40,
    // 114, 124, 134, the third frame. With the tables of this game: 64, then 74 ... 134, the seventh.)
    GameField flat;
    addGarbage(flat, 2, 8), addGarbage(flat, 3, 8), addGarbage(flat, 4, 8);
    const auto kicked = [&](const Timing& t, int gain = 2, int lain = 4) {
        PairControl p;
        p.x = 3, p.y = 8, p.upper = false, p.dir = RIGHT, p.gain = int16_t(gain);
        for (int k = 0; k < lain; ++k) stepPair(p, flat, 0, t);
        check(p.grounded && p.groundFrames == lain, "the pair of the test does not lie across the two columns");
        const ControlEvents kick = stepPair(p, flat, BTN_CW, t);
        check(kick.kicked && p.dir == DOWN && p.y == 9 && !p.upper && p.grounded, "the pair of the test is not kicked upright");
        for (int k = 0; k < 3; ++k) stepPair(p, flat, 0, t);
        int frames = 0;
        for (uint8_t b = BTN_CW; frames < 40 && p.y == 9 && !p.upper; b = 0) stepPair(p, flat, b, t), ++frames;
        check(p.dir == LEFT && p.x == 3 && p.y == 8 && p.upper && !p.locked, "the pair of the test, turned on, does not step down beside the column it stood on");
        return frames;
    };
    const int kickNow = kicked(real), kickBefore = kicked(plain);
    check(kickNow == 5 && kickBefore == 7, "frames from the turn after a floor kick to the step down: " + std::to_string(kickNow) + " (as this game's tables have it " + std::to_string(kickBefore) + ")");
    // A step that came due while the pair lay is kept through the floor kick and made as the pair loses the ground
    // its child gives it: in the frame of the turn. (The record: a pair that lay eight frames with 50/256 of its step
    // fallen - 130 -, kicked upright, turned on four frames later; the move over the column beside it, twelve high,
    // sent four frames after that turn came to nothing. With the count gone round at the kick: 2 + 40, then 52 ... 132,
    // the ninth frame.)
    const int kickDue = kicked(real, 50, 8), kickDueBefore = kicked(plain, 50, 8);
    check(kickDue == 1 && kickDueBefore == 7, "frames from the turn after a floor kick to the step down, a step due as the pair lay: " + std::to_string(kickDue) +
                                                  " (as this game's tables have it " + std::to_string(kickDueBefore) + ")");
    std::cout << "the fall counted while a pair lies, frames to the step down: " << counts << "; after a floor kick " << kickNow << " (" << kickBefore << "), a step due as it lay "
              << kickDue << " (" << kickDueBefore << ")\n";
}

// A quick turn whose first press was asked for before the pair appeared (Timing::queuedTurnBelow, the real game:
// realGameTiming): the child goes below the axis, which stays, when the cell below it is empty and the second press
// comes while the first is still known as one asked for before; otherwise, and with the tables of this game, the axis is
// lifted a row as by any quick turn. (Two records of the real game: pairs that appeared a frame or two later than the
// buttons were sent for, between two columns twelve high, their first press taken before they were there.)
static void testQuickTurnAskedBeforeThePair() {
    const Timing real = realGameTiming(), plain;
    check(real.queuedTurnBelow && !plain.queuedTurnBelow, "the quick turn asked for before the pair: the real game only");
    // (the pair after the second press: `before` the first asked for before it appeared, else pressed in its first
    //  frame; `wait` frames with nothing pressed between the two; `under` pieces more on the column it appears over)
    const auto turned = [&](const Timing& t, bool before, int wait, int under) {
        GameField g;
        addGarbage(g, SPAWN_X - 1, 12), addGarbage(g, SPAWN_X + 1, 12), addGarbage(g, SPAWN_X, 9 + under);
        PairControl p = spawnPair(t);
        if (before) p.queued = BTN_CW;
        stepPair(p, g, before ? 0 : BTN_CW, t);
        check(p.dir == UP && p.quickWindow > 0 && p.y == SPAWN_Y && p.upper, "the first press between two columns twelve high does not begin a quick turn");
        for (int k = 0; k < wait; ++k) stepPair(p, g, 0, t);
        stepPair(p, g, BTN_CW, t);
        return p;
    };
    const PairControl below = turned(real, true, 3, 0), inFrame = turned(real, false, 3, 0), filled = turned(real, true, 3, 2), tables = turned(plain, true, 3, 0),
                      later = turned(real, true, 11, 0), over = turned(real, true, 20, 0);
    check(below.dir == DOWN && below.y == SPAWN_Y && below.upper && below.gain <= real.fallPerFrame, "the first press asked for before the pair: the child does not go below an axis that stays");
    check(inFrame.dir == DOWN && inFrame.y == SPAWN_Y + 1 && inFrame.upper, "the first press in the pair's first frame: the axis is not lifted a row");
    check(filled.dir == DOWN && filled.y == SPAWN_Y + 1, "no room below the axis: the axis is not lifted a row");
    check(tables.dir == DOWN && tables.y == SPAWN_Y + 1, "the tables of this game: the axis is not lifted a row");
    // (later in the window, where the real game is not known: no turn, and no window left)
    check(later.dir == UP && later.y == SPAWN_Y && later.quickWindow == 0, "the second press later in the window of a first press asked for before: a turn is taken");
    check(over.dir == UP && over.quickWindow > 0 && !detail::queuedFirst(over, real), "the press after the window: no quick turn begins anew");
    std::cout << "a quick turn asked for before the pair appeared: the child below, the axis in row " << int(below.y) + 1 << " (pressed in its first frame: row " << int(inFrame.y) + 1 << ")\n";
}

// A pair begun early that comes between two columns twelve high takes no turn before the screen has shown it: one that
// appears a frame or two later than foreseen would have its first press taken before it is there, and the quick turn
// that is to lift it into the 13th row leaves it where it appeared (Timing::queuedTurnBelow). The rounds of
// testModeUsesThirteenthRow, every other pair a frame or two later than foreseen: no quick turn of a round leaves the
// axis where it was.
static void testNoTurnBeforeAPairBetweenWalls() {
    ai::Params narrow;
    narrow.beamWidth = 30, narrow.beamDepth = 8, narrow.beamQueues = 3;
    DriveCounts n;
    for (const int late : {1, 2})
        for (const uint64_t seed : {120, 121, 122, 123, 124, 125}) {
            std::unique_ptr<ai::Agent> a = seed % 2 ? std::unique_ptr<ai::Agent>(std::make_unique<KickAgent>()) : ai::makeAgent("x3", narrow);
            Driver::prepare(a.get());
            DriveScenario how{.lag = 5, .startLag = 6, .given = std::move(a), .hidden = 2, .movedHidden = 1, .quietLanding = true};
            how.lateSpawn = late;
            driveRound(seed, n, std::move(how));
        }
    const std::string counts = std::to_string(n.lateSpawns) + " pairs later than foreseen, " + std::to_string(n.lateHits) + " of " + std::to_string(n.lateLocks) +
                               " of them where the AI chose; " + std::to_string(n.walledHeld) + " frames a turn was held back for a pair not shown yet, " +
                               std::to_string(n.quickBelow) + " quick turns left the axis where it was; " + std::to_string(n.highPairs) +
                               " pairs taken up into the 13th row; " + std::to_string(n.hits) + " of " + std::to_string(n.locks) + " pairs where the AI chose, " +
                               std::to_string(n.leftAlone) + " left alone";
    check(n.lateSpawns >= 120 && n.walledHeld > 0 && n.quickBelow == 0 && n.highPairs >= 10 && n.leftAlone == 0 && n.lateHits * 100 >= n.lateLocks * 97 &&
              n.hits * 100 >= n.locks * 97,
          "no turn before a pair between two columns twelve high: " + counts);
    std::cout << "no turn before a pair between two columns twelve high: " << counts << "\n";
}

#include "image_tail_tests.h"

struct Lift { friend void testLift(Lift); };
template<auto watch, auto take> struct LiftTest {
    friend void testLift(Lift) { run(); }
    static void run() {
        Follower f;
        auto& m = f.model[0];
        auto& t = f.tracker.side[0];
        m.lying = true;
        m.landing.pair = t.pairs = 1;
        m.landing.since = m.landing.seen = 100;
        t.clear = t.inHand = t.pair.seen = true;
        t.under.f.set(0, 0, Cell(1));
        t.pair.at.x = 1, t.pair.at.y = 1, t.pair.at.dir = UP;
        (f.*watch)(0, 101);
        check(m.landing.pair < 0, "one picture off the ground kept the old landing");
        m.lying = false;
        Pair colors{Cell(1), Cell(2)};
        t.resting = t.under;
        place(t.resting, {1, UP}, colors);
        (f.*take)(0, t.under, placementId({1, UP}), colors, false, 102);
        check(m.landing.since == 102, "landing started before the pair returned to the ground");
    }
};
template struct LiftTest<&Follower::watchLanding, &Follower::take>;

struct KickMove { friend void testKickMove(KickMove); };
template<auto presses> struct KickTest {
    friend void testKickMove(KickMove) { run(); }
    static void run() {
        GameField field;
        for (int x = 0; x < 4; ++x)
            for (int y = 0; y < (x ? 11 : 12); ++y) field.f.set(x, y, GARBAGE);
        PairControl p;
        p.x = 2, p.y = 11, p.dir = RIGHT, p.upper = false;
        const auto steps = presses(p, field, DRAWN, true), apart = presses(p, field, DRAWN, false);
        stepPair(p, field, BTN_CW | BTN_LEFT, DRAWN);
        check(p.x == 1 && p.dir == DOWN && steps[size_t(placementId(p.placement()))] == 1 && apart[size_t(placementId(p.placement()))] == 2, "a turn with a move took two frames");
    }
};
template struct KickTest<&Follower::presses>;

struct StopGap { friend void testStopGap(StopGap); };
template<auto watch, auto still, auto end, auto stoppedHand, auto stopPairMem, auto stillPairMem, auto pairsSeenMem, auto followingMem, auto ownMem, auto nextMem>
struct GapTest {
    friend void testStopGap(StopGap) { run(); }
    static void run() {
        for (bool gap : {false, true}) {
            Driver d;
            Tracker t;
            t.frame = 100;
            (d.*watch)(t);
            (d.*still).phase = Phase::Control;
            if (!gap) for (t.frame = 101; t.frame <= 130; ++t.frame) (d.*watch)(t);
            t.frame = 131;
            t.side[d.me].clear = !t.side[d.me].clear;
            (d.*watch)(t);
            check(d.*end == (gap ? -1 : 131), "missing pictures counted as a stop");
        }
        // Two identical frames across a large gap must not be taken as STOP_FRAMES of stillness.
        {
            Driver d;
            Tracker t;
            t.frame = 100;
            (d.*watch)(t);
            (d.*still).phase = Phase::Control;
            t.frame = 130;
            (d.*watch)(t);
            t.frame = 131;
            t.side[d.me].clear = !t.side[d.me].clear;
            (d.*watch)(t);
            check(d.*end == -1, "two identical frames separated by a large gap counted as a stop");
        }
        // A gap longer than 3 missing frames restarts the stillness count.
        {
            Driver d;
            Tracker t;
            t.frame = 100;
            (d.*watch)(t);
            (d.*still).phase = Phase::Control;
            for (t.frame = 101; t.frame <= 110; ++t.frame) (d.*watch)(t);
            for (t.frame = 115; t.frame <= 135; ++t.frame) (d.*watch)(t);
            t.frame = 136;
            t.side[d.me].clear = !t.side[d.me].clear;
            (d.*watch)(t);
            check(d.*end == -1, "a gap longer than 3 frames did not restart watchStop");
        }
        // Short 1-2 frame gaps must not reset a genuine stop.
        {
            Driver d;
            Tracker t;
            t.frame = 100;
            (d.*watch)(t);
            (d.*still).phase = Phase::Control;
            for (int64_t f : {int64_t(102), int64_t(105)}) {
                t.frame = f;
                (d.*watch)(t);
            }
            for (t.frame = 106; t.frame <= 130; ++t.frame) (d.*watch)(t);
            t.frame = 131;
            t.side[d.me].clear = !t.side[d.me].clear;
            (d.*watch)(t);
            check(d.*end == 131, "1-2 frame gaps broke detection of a real stop");
        }
        // Repeated 2-frame gaps across 30+ frames still detect a real stop.
        {
            Driver d;
            Tracker t;
            t.frame = 100;
            (d.*watch)(t);
            (d.*still).phase = Phase::Control;
            for (t.frame = 103; t.frame <= 130; t.frame += 3) (d.*watch)(t);
            t.frame = 131;
            t.side[d.me].clear = !t.side[d.me].clear;
            (d.*watch)(t);
            check(d.*end == 131, "repeated 2-frame gaps broke detection of a real stop");
        }
        // stoppedInHand must be false when stopPair differs from pairsSeen, even if stillPair has moved on.
        {
            Driver d;
            Follower f;
            f.tracker.frame = 133;
            SideTrack& side = f.tracker.side[d.me];
            side.pairs = 2;
            side.clear = true;
            side.nextRead[0] = side.nextRead[1] = true;
            d.*end = 131;
            d.*stopPairMem = 1;
            d.*stillPairMem = 2;
            d.*pairsSeenMem = 2;
            d.*followingMem = true;
            (d.*ownMem).phase = Phase::Next;
            (d.*ownMem).wait = 1;
            d.*nextMem = 100;
            check(!(d.*stoppedHand)(f, 133), "stoppedInHand returned true when stopPair differed from pairsSeen");
            d.*stopPairMem = 2;
            check((d.*stoppedHand)(f, 133), "stoppedInHand returned false when stopPair matched pairsSeen");
        }
    }
};
template struct GapTest<&Driver::watchStop, &Driver::stillOwn, &Driver::stopEnd, &Driver::stoppedInHand, &Driver::stopPair, &Driver::stillPair, &Driver::pairsSeen, &Driver::following, &Driver::own, &Driver::next>;

#if JURAIC_REALGAME_MEMORY
static void testLateBase() {
    for (int read : {400, 500, 501}) {
        Follower f;
        auto& t = f.tracker.side[0];
        t.pairs = 5, t.spawnedAt = 500;
        f.model[0].known = true;
        GameField field;
        field.row14[0] = read == 501 ? Cell(7) : Cell(1);
        f.useMemoryBases({&field, nullptr}, {5, 0}, {}, read);
        f.tracker.spawned[0] = true;
        ++t.pairs;
        check(f.takeMemoryBaseLate(0) == (read == 500), "a late base must match the pair's time and have valid cells");
    }
}
#endif

static void testPadSwitch() {
    PadAccess access;
    bool fallback = false;
    int buttons = 0;
    const auto send = [&] {
        return access.send([&] { return fallback; }, [&](bool blocked) {
            if (!blocked) buttons = BTN_DOWN;
            return !blocked;
        });
    };
    check(send(), "the memory driver could not send");
    const bool allowed = !fallback;
    access.change([&] { fallback = true; buttons = 0; });
    check(allowed && !send() && !buttons, "an old press reached the pad after release");
}

struct HiddenResume { friend void testHiddenResume(HiddenResume); };
template<auto resume, auto end, auto waiting, auto tries, auto stopOwnMem, auto stopPairMem, auto pairsSeenMem, auto roundMem> struct ResumeTest {
    friend void testHiddenResume(HiddenResume) { run(); }
    static void run() {
        {
            Driver d;
            Follower f;
            d.lag = 0;
            d.*end = 100;
            d.*tries = 3;
            (d.*resume)(f, 101);
            check(d.*waiting && d.*tries == 0, "a hidden pair resumed without waiting for the first tap");
        }
        struct TapThenDown : ai::Agent {
            void startRound(int, uint64_t) override {}
            uint8_t frame(const ai::Observation& o) override {
                if (o.self().phase != Phase::Control) return 0;
                return o.self().pair.x > 1 ? BTN_LEFT : BTN_DOWN;
            }
        };
        const auto runCase = [&](int lag, int y, bool seen, bool movePicture, int& zeroRun, int& maxZeroRun, int& retryCount, uint8_t& atRetry) {
            Driver d;
            Follower f;
            d.lag = lag, d.takeLag = false, d.early = false, d.turnsSwapped = false;
            d.agent = std::make_unique<TapThenDown>();
            d.*roundMem = f.tracker.rounds;
            d.*pairsSeenMem = 1;
            d.*stopPairMem = 1;
            d.*end = 100;
            Player p;
            p.phase = Phase::Control;
            p.nextPair = 1;
            p.colors = {Cell(1), Cell(2)};
            p.pair.x = 2, p.pair.y = int8_t(y), p.pair.dir = UP;
            d.*stopOwnMem = p;
            SideTrack& side = f.tracker.side[d.me];
            side.pairs = 1, side.inHand = true, side.clear = true;
            side.pair.seen = seen;
            side.pair.at = p.pair;
            f.tracker.frame = 101;
            (d.*resume)(f, 101);
            zeroRun = maxZeroRun = 0;
            atRetry = 0;
            bool tappedSent = false;
            for (int64_t now = 101; now <= 116; ++now) {
                f.tracker.frame = now;
                side.pair.seen = seen;
                if (seen && movePicture && now >= 101 + lag + 2) side.pair.at.x = 1;
                const uint8_t b = d.tick(f, now);
                if (!tappedSent && (b & BTN_LEFT)) {
                    tappedSent = true;
                    continue;
                }
                if (tappedSent) {
                    if (b == 0) ++zeroRun, maxZeroRun = std::max(maxZeroRun, zeroRun);
                    else zeroRun = 0;
                    if (now == 101 + lag + 2) atRetry = b;
                }
            }
            retryCount = d.*tries;
        };
        // Unseen pair after resumeAsStopped: no picture can show its tap taken, so down waits for few frames only (RETAKE_UNSEEN).
        {
            int zr = 0, mzr = 0, rc = 0;
            uint8_t ar = 0;
            runCase(5, 10, false, false, zr, mzr, rc, ar);
            check(mzr <= 7, "down stalled for an unseen pair after resumeAsStopped: " + std::to_string(mzr) + " frames");
        }
        // Pair above row 12 and unseen: the same.
        {
            int zr = 0, mzr = 0, rc = 0;
            uint8_t ar = 0;
            runCase(5, 12, false, false, zr, mzr, rc, ar);
            check(mzr <= 7, "down stalled for a row-13 unseen pair after resumeAsStopped: " + std::to_string(mzr) + " frames");
        }
        // Visible pair with a long lag: down waits for the first picture that can show the tap, and no longer.
        {
            int zr = 0, mzr = 0, rc = 0;
            uint8_t ar = 0;
            runCase(10, 10, true, false, zr, mzr, rc, ar);
            check(mzr <= 12, "down held back on a visible retaken pair past the picture that shows its tap: " + std::to_string(mzr));
        }
        // Visible pair whose tap was dropped by the game (lag 5): down waits until confirmation and retries the tap.
        {
            int zr = 0, mzr = 0, rc = 0;
            uint8_t ar = 0;
            runCase(5, 10, true, false, zr, mzr, rc, ar);
            check(mzr <= 7 && rc >= 1 && (ar & BTN_LEFT), "a dropped tap on a visible retaken pair was not retried before pressing down");
        }
    }
};
template struct ResumeTest<&Driver::resumeAsStopped, &Driver::stopEnd, &Driver::retaking, &Driver::retakes, &Driver::stopOwn, &Driver::stopPair, &Driver::pairsSeen, &Driver::round>;

static PixelTotals oldPixels(const Picture& p, const Patch& q) {
    long r = 0, g = 0, b = 0, strong = 0, light = 0, all = 0, pr = 0, pb = 0, bright = 0;
    for (int j = q.y0; j <= q.y1; ++j) {
        const uint8_t* row = p.pixels + size_t(j) * size_t(p.stride);
        for (int i = q.x0; i <= q.x1; ++i) {
            const int cb = row[4 * i], cg = row[4 * i + 1], cr = row[4 * i + 2];
            const int high = std::max(cr, std::max(cg, cb)), low = std::min(cr, std::min(cg, cb));
            ++all;
            if (100 * high > 45 * 255) ++bright;
            if (strongColour(high, low)) r += cr, g += cg, b += cb, ++strong;
            else if (4 * (high - low) < high && 10 * high > 4 * 255) ++light, pr += cr, pb += cb;
        }
    }
    return {r,g,b,strong,light,all,pr,pb,bright};
}

static void testPixelTotals(bool speed) {
    std::vector<uint8_t> data(37*37*4);
    Picture p{data.data(),37,37,37*4};
    uint32_t seed = 1;
    std::vector<Patch> patches;
    for (int n = 0; n < 296; ++n) {
        for (auto& c : data) c = uint8_t((seed = seed*1664525u + 1013904223u) >> 24);
        Patch q(p, Scale{}, 17, 17, 16);
        q.x0 = n%4, q.x1 = q.x0 + (n < 34 ? n : 31+n%2);
        if (n < 34) {
            for (int i = 0; i < 37*37; ++i) {
                data[4*i] = data[4*i+1] = uint8_t((i/4)%128);
                data[4*i+2] = uint8_t(i%4 < 2 ? 102+i%2 : 114+i%2);
            }
        }
        check(pixelTotals(p,q) == oldPixels(p,q), "pixel totals");
        patches.push_back(q);
    }
    if (!speed) return;
    using Clock = std::chrono::steady_clock;
    long long best[2]{INT64_MAX, INT64_MAX};
    std::vector<PixelTotals> results[2];
    for (auto& r : results) r.resize(patches.size());
    for (int n = 0; n < 100; ++n) {
        const int k = n%2;
        const auto start = Clock::now();
        for (size_t i = 0; i < patches.size(); ++i) results[k][i] = k ? pixelTotals(p,patches[i]) : oldPixels(p,patches[i]);
        best[k] = std::min<long long>(best[k], (Clock::now()-start).count());
        if (k) check(results[0] == results[1], "timed pixels");
    }
    std::printf("pixels %.5fx\n", double(best[0])/double(best[1]));
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--after-stop") return testStillAfterTheStop(), 0;
    if (argc == 2 && std::string(argv[1]) == "--other-side") return testOpponentSplitShown(), 0;
    if (argc == 2 && std::string(argv[1]) == "--presses") {
        try {
            testPressesAsTheGame();
        } catch (const std::exception& e) {
            std::cout << "FAILED: " << e.what() << '\n';
            return 1;
        }
        return 0;
    }
    const bool speedPixels = argc == 2 && std::string(argv[1]) == "--speed";
    testPixelTotals(speedPixels);
    if (speedPixels || (argc == 2 && std::string(argv[1]) == "--pixels")) return 0;
    testLift(Lift{});
    testKickMove(KickMove{});
    testStopGap(StopGap{});
#if JURAIC_REALGAME_MEMORY
    testLateBase();
#endif
    testPadSwitch();
    testHiddenResume(HiddenResume{});
    if (argc == 2 && std::string(argv[1]) == "--screen-resume") return 0;
    if (argc == 2 && std::string(argv[1]) == "--image-tail") {
        testImageTail();
        testSpareFrame();
        std::cout << "image tail and spare-frame tests passed\n";
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--pair-frames") {
        try {
            testOtherSidesNextPair();
            testOwnTimingWithCancels();
            testOwnPairsBeyond();
        } catch (const std::exception& e) {
            std::cout << "FAILED: " << e.what() << '\n';
            return 1;
        }
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--learnt-again") {
        try {
            testLearntAgainNoted();
        } catch (const std::exception& e) {
            std::cout << "FAILED: " << e.what() << '\n';
            return 1;
        }
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--put-unseen") {
        try {
            testPutUnseenWindowHalfRead();
            testPutUnseenAlikeInWindow();
        } catch (const std::exception& e) {
            std::cout << "FAILED: " << e.what() << '\n';
            return 1;
        }
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--picture-ahead") {
        try {
            testPictureWayAhead();
        } catch (const std::exception& e) {
            std::cout << "FAILED: " << e.what() << '\n';
            return 1;
        }
        return 0;
    }
    try {
#if JURAIC_REALGAME_MEMORY && defined(JURAIC_MEMORY_ROUNDS_ONLY)
        DriveCounts exact,shaky;
        for(int lag:{2,6})driveRound(60+uint64_t(lag),exact,{.lag=lag,.memoryFields=true});
        check(exact.memoryUses>20 && exact.memoryBases>10,"memory bases not exercised");
        check(exact.locks>=40 && exact.hits==exact.locks,"memory fields changed a deterministic placement");
        for(int k=0;k<2;++k)driveRound(70+uint64_t(k),shaky,{.lag=2,.shaky=true,.memoryFields=true});
        check(shaky.memoryBases>10 && shaky.locks>=40 && shaky.hits*10>=shaky.locks*9,"memory driver fails with jittered input");
        std::cout<<"memory simulated pad: exact "<<exact.hits<<'/'<<exact.locks<<", jittered "<<shaky.hits<<'/'<<shaky.locks
                 <<", accepted fields "<<exact.memoryUses+shaky.memoryUses<<", own bases "<<exact.memoryBases+shaky.memoryBases<<'\n';
        DriveCounts motion;
        for(int k=0;k<6;++k){DriveScenario how;how.lag=2;how.shaky=k==2 || k==4;how.memoryFields=how.memoryMotion=true;
            if(k==3 || k==4)how.startLag=6;
            if(k==4)how.nativeAfter=8;
            if(k==5)how.pauseFor=45;
            const auto before=motion;driveRound(80+uint64_t(k),motion,std::move(how));
            std::cout<<"native case "<<k<<": "<<motion.hits-before.hits<<'/'<<motion.locks-before.locks
                     <<", supplied "<<motion.nativeSupplied-before.nativeSupplied<<", recoveries "<<motion.nativeRecoveries-before.nativeRecoveries<<", history samples "<<motion.nativeSamples-before.nativeSamples<<", corrections "<<motion.nativeCorrections-before.nativeCorrections<<'\n';
        }
        std::cout<<"memory current pose simulated pad: "<<motion.hits<<'/'<<motion.locks<<", samples "<<motion.nativeSamples<<", corrections "<<motion.nativeCorrections<<'\n';
        // E keeps public current-pair recovery but prohibits uncalibrated history projection.
        check(motion.nativeSupplied>200 && motion.nativeRecoveries>0,"native current-pair supply/recovery was not exercised");
        check(motion.nativeSamples==0 && motion.nativeCorrections==0,"uncalibrated native history projection was enabled");
        check(motion.locks>=40 && motion.hits*100>=motion.locks*95,"current-pose input path misses too many placements");
        return 0;
#endif
        if (argc == 2 && std::string(argv[1]) == "--opponent-chain") {
            testOpponentChainShown();
            testOpponentChainOverHiddenPiece();
            return 0;
        }
        testTableText();
        testOneColour();
        testPointRules();
        testUnclearFrames();
        testNoticeCeiling();
        testNoticeReadLate();
        testNoticeAfterNextPair();
        testNoticeAfterUnfollowedChain();
        testAllClearUnfollowed();
        testNoticeDropUnclear();
        testParamsOverlay();
        testUnknownPairsUnknown();
        testOtherSideAtItsFrame();
        testOtherSidesNextPair();
        testPace();
        testPairsSeenOnce();
        testWindowBeforeRound();
        testShownPairsOnly();
        testChoiceAfterCorrection();
        testViewsOfBothSides();
        testOwnTimingWithCancels();
        testOwnPairsBeyond();
        testSidesCountedApart();
        testOneColourSliding();
        testPutUnseenWindowHalfRead();
        testPutUnseenAlikeInWindow();
        testWindowStandingLongLearnt();
        testPredictionResetAtRound();
        testPutUnseenIntoHiddenRows();
        testChainAfterMissedLanding();
        testPairsAfterLight();
        testRow13Kept();
        testRow13ReachedFromLastSeen();
        testGarbageIntoRow13();
        testLyingPieceHidden();
        testSecondChoiceHeld();
        testPictureWayAhead();
        testDriver();
        testDriverEitherSeat();
        testTapsHeld();
        testPairsLitAsTheyAppear();
        testFirstPairLit();
        testLongLights();
        testStrayAfterLight();
        testWindowReleaseBounded();
        testWindowHalfMoving();
        testOneColourWayKept();
        testOneColourTurnShownLate();
        testUnseenPairsInARow();
        testUnseenPairsUnderGarbage();
        testCoveredField();
        testWindowAlikeUnderWords();
        testPairOverAGap();
        testLiftedAfterLying();
        testTurnedOverAGap();
        testWordsRead();
        testWordsOverAStack();
        testWordsInAStack();
        testNoPairWithoutTheWindow();
        testSeenAsWindowSettles();
        testWordsBehindPairs();
        testLyingUnderWords();
        testDownLostAtLock();
        testPausedRound();
        testPausedBeforeAppearing();
        testDrivenAsThePicturesCount();
        testFramesGoingRoundTheClock();
        testPairLaterThanForeseen();
        testSecondInAirNeedsTwoPictures();
        testStillAfterTheStop();
        testUnseenPairOutOfSight();
        testTurnNearTheTopReadUpsideDown();
        testOnePieceReadWhilePairAloft();
        testMarkOfTheGameReadAsPair();
        testNoDownAloftInTheThirteenthRow();
        testThirdAlikeToldByTheOtherSide();
        testFallCountedWhileLying();
        testQuickTurnAskedBeforeThePair();
        testNoTurnBeforeAPairBetweenWalls();
        testTimedRounds();
        testPutRightOfThePairInHand();
        testSecondChoiceInAirOnThreads();
        testPicturesTakenTogether();
        testAimKeptAtLock();
        testPairStartCounted();
        testEarlyBegin();
        testBegunByTheWindow();
        testKicksShownLate();
        testLiftsShownLate();
        testModeUsesThirteenthRow();
        testPairLateAfterTheThirteenthRow();
        testPairReadTurnedAsItAppears();
        testQuickTurnDrawnOnItsWay();
        testToldPlacements();
        testMovedPairDrawnOverPiece();
        testOwnPlacementsFound();
        testMisreadAfterSpawn();
        testWaysInQuickTurnLock();
        testSureWays();
        testUpsideDownPair();
        testUnsureCells();
        testTurnAfterQuickTurn();
        testOnePictureOff();
        testTapsNotTakenBack();
        testTapsWhole();
        testSpareFrame();
        testImageTail();
        testWaitWithFrameToSpare();
        testOpponentChainShown();
        testOpponentChainOverHiddenPiece();
        testOpponentSplitShown();
        testTurnApartFromMove();
        testLateHoldsNothingAway();
        testPicture(argc > 1 ? argv[1] : ".");
        testRecord(argc > 1 ? argv[1] : ".");
        testLearntAgainNoted();
        testTrackerIdsOnThreads();
        testLightOverTheWindow();
        testUnseenTellsWhenLit();
        testNextRoundsWindow();
        testShortStandInTheWay();
        testBothWindowsOverOnePicture();
        testSecondPlaceLit();
        testOtherColoursTakenLate();
        testPairAsTheLastPieceRests();
        testSlidingAsAnotherWindow();
        testThreeAlikeOneUnseen();
        testFirstWindowSlidingAsMoved();
        testFirstWindowAsRoundTaken();
        testUnshownPairLearntFromItself();
        testAlikeAgainSeenBelow();
        testAlikeMovedOnceAfterUnseen();
        testAlikeWindowMovedUnseen();
        testSecondPlaceLitAsAlike();
        testMovedAsItAppearsChildHidden();
        testEarlyTakenAside();
        testWindowGround();
        testLateWindowNotWaited();
        testWindowFilm(argc > 1 ? argv[1] : ".");
        testMenus();
        testRounds();
        testSidesLearnApart();
        testPairsNeverLeft();
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << '\n';
        return 1;
    }
    std::cout << "all realgame tests passed\n";
    return 0;
}
