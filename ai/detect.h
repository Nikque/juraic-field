#pragma once
// Trial drops: what chain would start if a few pieces of one colour were added
// on top of one column? For every column and colour the smallest number (one
// up to maxAdd) that makes something clear is found, and that chain is run.
// Few pieces needed = a chain that can be fired soon; the largest of them = the
// chain being built. (The idea is takapt's and Ama's "quiet" search.)
//
// The field must be settled. A piece is only added in the twelve visible rows.
// Any clear count and colour count of Rules; integers only.
//
// The usual field (four clear, no group of four standing, no colour the rules
// do not have) goes a shorter way to the same answer: see detect and addKey.
// The plain way stays for every other field, and the tests compare the two.
#include "../game/field.h"
#include "../game/timing.h"
#include <cstring>
#include <type_traits>

namespace juraic::ai {

struct Trial {
    int8_t x = 0;     // the column
    Cell color = 0;
    int8_t added = 0; // pieces added
    int8_t y = 0;     // row of the first piece added (the height of the column)
    int chains = 0;
    int points = 0;   // score of the chain (no all clear bonus)
    int frames = 0;   // from the start of the first wave to the end of the chain
    int cleared = 0;  // coloured pieces cleared, the added ones included
};

struct Trials {
    int count = 0;
    Trial item[W * MAX_COLORS]; // at most one for a column and a colour
    // Set by detect on the usual field (see above): alone[x] has bit c set when a single piece of
    // colour c on column x clears. addKey, given these trials, then has less to try.
    bool quiet = false;
    uint8_t alone[W]{};

    // The chain with the most points; equal points: the first found. Null when there is none.
    const Trial* best() const {
        const Trial* b = nullptr;
        for (int i = 0; i < count; ++i)
            if (!b || item[i].points > b->points) b = &item[i];
        return b;
    }
};

// The first wave of every trial, for addKey (filled by detect on the usual field only, when asked for).
struct FirstWaves {
    BitField field[W * MAX_COLORS]; // the field after it
    uint8_t size[W * MAX_COLORS];   // the pieces it clears
    // Wave 2 already has its board above. The last board and totals are the
    // ordinary trial result; only intermediate boards for waves 3–12 are saved.
    struct Checkpoint {
        std::byte board[sizeof(BitField)];
        int points, cleared;
    };
    static constexpr int savedWaves = 12;
    Checkpoint prefix[W * MAX_COLORS][savedWaves - 2];
    struct KeyIncrease {
        int chains, points, cleared;
    };
    struct KeyTrials {
        int count;
        int8_t column[3 * W];
        Cell color[3 * W];
        unsigned known;
        KeyIncrease increase[3 * W];
    };
    uint8_t representative[W * MAX_COLORS];
    unsigned duplicates; // representatives with at least two equivalent trials
    KeyTrials keys[W * MAX_COLORS];
};

inline bool quickTrials = true; // tests switch it off: every field then goes the plain way
// Bit 8 * x of COLUMN_BYTES[u] is set when bit x of u is.
inline constexpr auto COLUMN_BYTES = [] {
    std::array<uint64_t, 1 << W> spread{};
    for (unsigned u = 0; u < (1u << W); ++u)
        for (int x = 0; x < W; ++x)
            if (u >> x & 1) spread[u] |= uint64_t(1) << (8 * x);
    return spread;
}();
// The cells and their neighbours above, below, left and right.
inline FieldBits around(FieldBits b) { return inAny(inAny(b, b.up(), b.down()), b.left(), b.right()); }
// The lowest free cell of every column, within the twelve rows.
inline FieldBits lowestFree(FieldBits occupied) { return (occupied.up() | FieldBits::fill(1)).without(occupied) & MASK_12; }

// On a field where no group of four stands, by the links of its pieces (BitField::links): the pieces of a group of two
// or three, and the pieces of a group of three.
struct Groups {
    FieldBits linked, three;
};
inline Groups groupsOf(const Links& k) {
    const FieldBits upDown = k.u | k.d, leftRight = k.l | k.r;
    const FieldBits middle = (k.u & k.d) | (k.l & k.r) | (upDown & leftRight); // the middle one of three
    return {upDown | leftRight, middle | (middle & k.u).up() | (middle & k.d).down() | (middle & k.r).right() | (middle & k.l).left()};
}

// Does something clear on `f`? (four: the test without a flood fill; any other clear count: the full search)
inline bool anyClear(const BitField& f, const Rules& rules) {
    Wave w;
    return rules.clearCount == 4 ? f.hasClear() : findWaveFor(f, w, rules.clearCount, false);
}

// Runs the chain of a field in which something may clear. Returns the number of waves.
// timed = false: the frames are not counted (Trial::frames stays as it is).
template<bool Garbage
         , bool SavePrefix = false
         >
inline int trialChain(BitField& f, const Rules& rules, const Timing& timing, Trial& t, bool timed
                      , FirstWaves::Checkpoint* prefix = nullptr
                      ) {
    Wave w;
    while (Garbage ? findWaveFor(f, w, rules.clearCount) : findWave<false>(f, w)) {
        if constexpr (SavePrefix) {
            if (t.chains >= 2 && t.chains < FirstWaves::savedWaves) {
                static_assert(std::is_trivially_copyable_v<BitField>);
                auto& saved = prefix[t.chains - 2];
                std::memcpy(saved.board, &f, sizeof(f));
                saved.points = t.points;
                saved.cleared = t.cleared;
            }
        }
        if constexpr (Garbage) if (rules.clearTopGarbage) addTopGarbage(f, w);
        ++t.chains;
        const FieldBits erased = w.cleared | w.garbage;
        if (timed) t.frames += waveFramesOf(timing, f, erased);
        t.points += gameWaveScore(w, t.chains);
        t.cleared += w.pieces;
        // When nothing falls, no further group has formed.
        if (!f.eraseDrop(erased)) break;
    }
    return t.chains;
}

inline int runTrialChain(BitField& f, const Rules& rules, const Timing& timing, Trial& t, bool timed = true) {
    if (rules.clearCount == 4 && f.garbage().empty()) return trialChain<false>(f, rules, timing, t, timed);
    return trialChain<true>(f, rules, timing, t, timed);
}

// The child builder needs the wave scores even on the blind last layer.
// timed: Trial::frames counted too (Params::reach).
inline void resolveBuildChild(BitField& field, const Rules& rules, const Timing& timing, Trial& chain, bool timed = false) {
        runTrialChain(field, rules, timing, chain, timed);
}

// Params::reach. The frames of `pairs` pairs placed one after the other from a field of `cells` cells, each straight
// and none torn: the mean over the columns of Timing::straightFrames, its axis on the row the cells fill when they lie
// flat (every pair adds two cells).
inline int64_t reachWindow(const Timing& timing, int cells, int pairs) {
    int64_t all = 0;
    for (int k = 0; k < pairs; ++k) {
        const int row = std::min((cells + 2 * k) / W, 12);
        for (int x = 0; x < W; ++x) all += timing.straightFrames(x, row, 0);
    }
    return all / W;
}

// The plain way of detect: every piece is put on a copy of the field, and the field is looked at.
inline int detectPlain(const GameField& g, const Rules& rules, const Timing& timing, int maxAdd, Trials& out, BitField* after = nullptr, bool timed = true) {
    out.count = 0;
    out.quiet = false;
    int h[W];
    g.heights(h);
    const int colors = rules.colorsInPlay();
    // Fewer pieces than clear cannot clear by themselves: a colour none of whose pieces touches the
    // cells that would be filled on a column starts nothing there, and need not be tried. (The
    // same answer in less time: on most fields most colours touch few columns.)
    const bool touchOnly = maxAdd < rules.clearCount;
    FieldBits ofColor[MAX_COLORS];
    if (touchOnly)
        for (int c = 0; c < colors; ++c) ofColor[c] = g.f.colorMask(rules.palette[size_t(c)]);
    for (int x = 0; x < W; ++x) {
        FieldBits beside;
        if (touchOnly) {
            const int room = 12 - h[x] < maxAdd ? 12 - h[x] : maxAdd;
            if (room <= 0) continue;
            uint16_t column[W]{};
            column[x] = uint16_t(((1u << room) - 1) << h[x]);
            const FieldBits cells = FieldBits::fromColumns(column);
            beside = cells.left() | cells.right() | cells.down();
        }
        for (int c = 0; c < colors; ++c) {
            if (touchOnly && beside.disjoint(ofColor[c])) continue;
            const Cell color = rules.palette[size_t(c)];
            BitField f = g.f;
            for (int n = 1; n <= maxAdd && h[x] + n <= 12; ++n) {
                f.set(x, h[x] + n - 1, color);
                if (!anyClear(f, rules)) continue;
                Trial& t = out.item[out.count];
                t = Trial{int8_t(x), color, int8_t(n), int8_t(h[x])};
                runTrialChain(f, rules, timing, t, timed);
                if (after) after[out.count] = f;
                ++out.count;
                break;
            }
        }
    }
    return out.count;
}

// Fills `out` with every trial drop that starts a chain. Returns their number.
// `after`, when given, receives the field after the chain of each trial.
// timed = false: Trial::frames is not filled in.
//
// On the usual field nothing is put and looked at. No group has more than three pieces there, so
// how many pieces of a colour a column needs follows from the groups of that colour beside the cells
// they would fill: one piece clears when the groups it touches hold three pieces or more together,
// two when they hold two or more, three when there is any. That is worked out for all columns at
// once, by colour. The pieces added then are one group with the groups they touch: it is the first
// wave, and the only thing in it.
inline int detect(const GameField& g, const Rules& rules, const Timing& timing, int maxAdd, Trials& out, BitField* after = nullptr, bool timed = true,
                  FirstWaves* first = nullptr, const Links* fieldLinks = nullptr, const int* heights = nullptr) {
    if (!quickTrials || rules.clearCount != 4 || maxAdd >= 4 || maxAdd < 1) return detectPlain(g, rules, timing, maxAdd, out, after, timed);
    const Links k = fieldLinks ? *fieldLinks : g.f.links();
    const FieldBits occ = g.f.occupied(), floor = FieldBits::fill(1);
    const BitField::Seeds seed = BitField::seeds(k);
    if ((seed.three | seed.pairU | seed.pairR).any()) return detectPlain(g, rules, timing, maxAdd, out, after, timed);
    if (!occ.subsetOf(occ.up() | floor)) return detectPlain(g, rules, timing, maxAdd, out, after, timed);
    const int colors = rules.colorsInPlay();
    FieldBits ofColor[MAX_COLORS], known;
    for (int c = 0; c < colors; ++c) {
        const Cell color = rules.palette[size_t(c)];
        if (color < 1 || color > MAX_COLORS) return detectPlain(g, rules, timing, maxAdd, out, after, timed);
        ofColor[c] = g.f.colorMask(color) & MASK_12;
        known |= ofColor[c];
    }
    if (!(g.f.normal() & MASK_12).subsetOf(known)) return detectPlain(g, rules, timing, maxAdd, out, after, timed);
    out.count = 0;
    out.quiet = true;
    const auto [linked, three] = groupsOf(k);
    // The cells the first, second and third piece added to a column would fill (within the twelve rows).
    const FieldBits top1 = lowestFree(occ), top2 = top1.up() & MASK_12, top3 = top2.up() & MASK_12;
    const FieldBits has2 = top2.down(), has3 = top3.down().down(); // the first cell of the columns that have a second, a third
    uint64_t needs[3] = {0, 0, 0}; // bit 8 * x + c of needs[n - 1]: n pieces of colour number c are the fewest that clear on column x
    for (int c = 0; c < colors; ++c) {
        const FieldBits two = ofColor[c] & linked, all = ofColor[c] & three;
        // Seen from a free cell: a piece of the colour on its left (l), on its right (r), below it (b).
        const FieldBits l = ofColor[c].right(), r = ofColor[c].left(), b = ofColor[c].up();
        const FieldBits side = l | r, both = l & r, any = side | b, pair = both | (side & b);
        const FieldBits side2 = two.right() | two.left(), any2 = side2 | two.up(), any3 = all.right() | all.left() | all.up();
        const FieldBits one = (any3 | (pair & any2) | (both & b)) & top1;
        // ... and seen from the second and the third cell, told at the first one.
        const FieldBits sideOf2 = (side & top2).down(), sideOf3 = (side & top3).down().down();
        FieldBits twice, thrice;
        if (maxAdd >= 2) twice = ((any2 | pair | (side2 & top2).down() | (both & top2).down() | (any & sideOf2)) & has2).without(one);
        if (maxAdd >= 3) thrice = ((any | sideOf2 | sideOf3) & has3).without(one | twice);
        needs[0] |= COLUMN_BYTES[one.columnsUsed()] << c, needs[1] |= COLUMN_BYTES[twice.columnsUsed()] << c, needs[2] |= COLUMN_BYTES[thrice.columnsUsed()] << c;
    }
    int localHeights[W];
    if (!heights) {
        g.heights(localHeights);
        heights = localHeights;
    }
    for (int x = 0; x < W; ++x) out.alone[x] = 0;
    const FieldBits garbage = g.f.garbage();
    const bool hasGarbage = garbage.any();
    const bool share = !timed && first && after;
    FieldBits originalErased[W * MAX_COLORS];
    unsigned byColor[MAX_COLORS]{};
    if (first) first->duplicates = 0;
    // (by column, and by colour on a column, as the plain way finds them)
    for (uint64_t left = needs[0] | needs[1] | needs[2]; left; left &= left - 1) {
        const int at = juraic::detail::lowest(left), x = at >> 3, c = at & 7;
        const int n = 3 - 2 * int(needs[0] >> at & 1) - int(needs[1] >> at & 1);
        const Cell color = rules.palette[size_t(c)];
        if (n == 1) out.alone[x] |= uint8_t(1u << color);
        const FieldBits added = FieldBits::columnCells(x, uint16_t(((1u << n) - 1) << heights[x])), within = ofColor[c] | added;
        // (three steps reach every piece of the groups the added ones touch: none has more than three)
        FieldBits group = added;
        for (int step = 0; step < 3; ++step) group = around(group) & within;
        const int size = BitField::cells(group);
        Trial& t = out.item[out.count];
        t = Trial{int8_t(x), color, int8_t(n), int8_t(heights[x])};
        Wave w;
        w.cleared = group, w.pieces = size, w.colors = w.groups = 1, w.groupBonus = groupBonus(size);
        if (hasGarbage) {
            w.garbage = garbage & (group.up() | group.down() | group.left() | group.right()) & MASK_12;
            if (rules.clearTopGarbage) w.garbage |= (group.up() & garbage).without(MASK_12);
        }
        const FieldBits erased = group | w.garbage;
        t.chains = 1;
        if (timed) t.frames = waveFramesOf(timing, g.f, erased); // (the added pieces lie on top: nothing falls because of them)
        t.points = gameWaveScore(w, 1);
        t.cleared = size;
        const int index = out.count++;
        if (first) first->size[index] = uint8_t(size);
        if (first) first->representative[index] = uint8_t(index);
        if (share) {
            const FieldBits gone = erased & occ;
            int previous = -1;
            for (unsigned candidates = byColor[c]; candidates; candidates &= candidates - 1) {
                const int at = juraic::detail::lowest(candidates);
                if (gone == originalErased[at]) { previous = at; break; }
            }
            if (previous >= 0) {
                first->representative[index] = uint8_t(previous);
                first->duplicates |= 1u << previous;
                const Trial& reused = out.item[previous];
                const int originalSize = first->size[previous];
                t.chains = reused.chains;
                t.points += reused.points - 10 * originalSize * std::max(1, groupBonus(originalSize));
                t.cleared += reused.cleared - originalSize;
                after[index] = after[previous];
                continue;
            }
            originalErased[index] = gone;
            byColor[c] |= 1u << index;
            first->keys[index].count = -1;
        }
        BitField local;
        BitField& f = after ? after[index] : local;
        f = g.f;
        const bool falls = f.eraseDrop(erased, occ);
        if (first) first->field[index] = f;
        if (falls) {
            if (!timed && first) {
                if (!hasGarbage) trialChain<false, true>(f, rules, timing, t, false, first->prefix[index]);
                else
                    trialChain<true, true>(f, rules, timing, t, false, first->prefix[index]);
            } else
                runTrialChain(f, rules, timing, t, timed);
        }
    }
    return out.count;
}

// ---- key pieces ------------------------------------------------------------------
// A chain a human player builds stays cut for most of the time it is built: the
// groups stand ready, and the one piece that makes the next group clear when the
// chain reaches it (the key piece) is put in late, or left out to keep the front
// part of the chain as a small one. A trial drop alone sees only the part before
// the cut. Here the chain of a trial drop is carried on: where it has stopped,
// every piece that would make a group clear from the top of a column is a key
// piece to try; it is put on top of that column of the field as it is now, and
// the whole trial is run again. It counts only when the chain really becomes
// longer, and when the key piece clears nothing by itself (that would be a
// trigger, and a trial drop of its own). One key piece at most is tried for a
// chain.

struct KeyPlan {
    Trial t;          // the chain, with the key piece in place when there is one; x, color, added and y are the trigger's
    bool key = false; // a key piece is part of the plan: keyColor on top of column keyX
    int8_t keyX = 0;
    Cell keyColor = EMPTY;
};

// Runs the trial of `k.t` (added pieces of color on column x) with the key piece
// of k on the field: on another column it is there first, on the trigger's
// column it lies on top of the trigger. heights = of `field`.
// False when it cannot be done (no room, a key piece that clears something).
inline bool runWithKey(const BitField& field, const int heights[W], const Rules& rules, const Timing& timing, const KeyPlan& k, Trial& t,
                       BitField& after, bool timed = true, int* trialsLeft = nullptr) {
    BitField f = field;
    int h[W];
    for (int i = 0; i < W; ++i) h[i] = heights[i];
    const int x = k.t.x;
    if (k.key && k.keyX != x) {
        if (h[k.keyX] >= 12) return false;
        f.set(k.keyX, h[k.keyX]++, k.keyColor);
    }
    if (k.key && anyClear(f, rules)) return false;
    for (int j = 0; j < k.t.added; ++j) {
        if (h[x] >= 12) return false;
        f.set(x, h[x]++, k.t.color);
    }
    if (k.key && k.keyX == x) {
        if (h[x] >= 12 || k.keyColor == k.t.color) return false;
        f.set(x, h[x]++, k.keyColor);
    }
    t = Trial{k.t.x, k.t.color, k.t.added, k.t.y};
    if (trialsLeft) --*trialsLeft;
    runTrialChain(f, rules, timing, t, timed);
    after = f;
    return t.chains > 0;
}

// Where a chain has stopped (a settled field): the pieces that, on top of a
// column, would make a group clear. Returns their number (at most `most`).
inline int stallKeys(const BitField& stall, const Rules& rules, int8_t keyX[], Cell keyColor[], int most) {
    int h[W];
    stall.heights(h);
    int count = 0;
    for (int x = 0; x < W; ++x) {
        if (h[x] >= 12) continue;
        const Cell next[3] = {x > 0 ? stall.get(x - 1, h[x]) : EMPTY, x + 1 < W ? stall.get(x + 1, h[x]) : EMPTY, h[x] > 0 ? stall.get(x, h[x] - 1) : EMPTY};
        for (int i = 0; i < 3 && count < most; ++i) {
            const Cell c = next[i];
            if (c == EMPTY || c == GARBAGE || (i > 0 && c == next[0]) || (i > 1 && c == next[1])) continue;
            BitField f = stall;
            f.set(x, h[x], c);
            if (anyClear(f, rules)) keyX[count] = int8_t(x), keyColor[count] = c, ++count;
        }
    }
    return count;
}

// The same where four clear and no group of four stands (a chain has just ended there), without
// putting a piece: every group has three pieces at most, and a piece on top of a column joins the
// groups of its colour on its left, on its right and below it. It clears when they hold three
// pieces or more together. All columns at once; the answers come in the order of stallKeys (by
// column: the colour of the piece on the left, then of the one on the right, then of the one below).
inline int stallKeysQuiet(const BitField& stall, int8_t keyX[], Cell keyColor[], int most) {
    const auto [linked, three] = groupsOf(stall.links());
    const FieldBits top = lowestFree(stall.occupied());
    const FieldBits normal = stall.normal() & MASK_12;
    // Seen from a free cell: the piece on its left (l), on its right (r) and below it (b).
    const FieldBits nl = normal.right(), nr = normal.left(), nb = normal.up();
    FieldBits lr, lb, rb; // those two are not of one colour
    for (const FieldBits& p : stall.plane) {
        const FieldBits l = p.right(), r = p.left(), b = p.up();
        lr |= l ^ r, lb |= l ^ b, rb |= r ^ b;
    }
    const FieldBits sameLR = (nl & nr).without(lr), sameLB = (nl & nb).without(lb), sameRB = (nr & nb).without(rb);
    const FieldBits l3 = three.right(), r3 = three.left(), b3 = three.up();
    const FieldBits l2 = linked.right(), r2 = linked.left(), b2 = linked.up();
    // A piece of the colour on the left: with a group of three; or with two pieces beside it of which
    // one has a partner; or with all three.
    const FieldBits byLeft = (l3 | (sameLR & r3) | (sameLB & b3) | ((sameLR | sameLB) & (l2 | (sameLR & r2) | (sameLB & b2))) | (sameLR & sameLB)) & top;
    // ... of the colour on the right, when that is another one; of the colour below, when that is a third.
    const FieldBits byRight = (r3 | (sameRB & (b3 | r2 | b2))).without(sameLR) & top;
    const FieldBits byBelow = b3.without(sameLB | sameRB) & top;
    if ((byLeft | byRight | byBelow).empty()) return 0;
    uint16_t left[W], right[W], below[W];
    byLeft.columns(left), byRight.columns(right), byBelow.columns(below);
    int count = 0;
    for (int x = 0; x < W; ++x) {
        const unsigned any = unsigned(left[x]) | right[x] | below[x];
        if (!any) continue;
        const int y = juraic::detail::lowest(any);
        if (left[x] && count < most) keyX[count] = int8_t(x), keyColor[count] = stall.get(x - 1, y), ++count;
        if (right[x] && count < most) keyX[count] = int8_t(x), keyColor[count] = stall.get(x + 1, y), ++count;
        if (below[x] && count < most) keyX[count] = int8_t(x), keyColor[count] = stall.get(x, y - 1), ++count;
    }
    return count;
}

inline FieldBits keyGroup(const BitField& field, int column, int y, Cell color) {
    const FieldBits key = FieldBits::cell(column, y);
    const FieldBits same = field.colorMask(color) & MASK_12;
    if (around(key).disjoint(same)) return key;
    const FieldBits inside = same | key;
    FieldBits group = key;
    for (int step = 0; step < 3; ++step) group = around(group) & inside;
    return group;
}

// Advance a key past unaffected waves. All scores remain in the numbering of
// the original chain, including the first wave of this particular trigger.
inline void runQuietKey(const FirstWaves& first, int index, int representative, const BitField& stalled,
                        const Rules& rules, const Timing& timing, const Trial& original, int kx, Cell color,
                        BitField& after, Trial& t) {
    const int firstSize = first.size[index];
    t.chains = 1;
    t.points = 10 * firstSize * std::max(1, groupBonus(firstSize));
    t.cleared = firstSize;
    after = first.field[representative];
    bool stopped = original.chains == 1;
    if (original.chains >= 2 && original.chains <= FirstWaves::savedWaves) {
        while (BitField::cells(keyGroup(after, kx, detail::countBits(after.occupied().column(kx)), color)) < 4) {
            if (t.chains + 1 == original.chains) {
                after = stalled;
                t.chains = original.chains;
                t.points = original.points;
                t.cleared = original.cleared;
                stopped = true;
                break;
            }
            const auto& saved = first.prefix[representative][t.chains - 1];
            const int representativeSize = first.size[representative];
            std::memcpy(&after, saved.board, sizeof(after));
            ++t.chains;
            t.points = saved.points + 10 * (firstSize * std::max(1, groupBonus(firstSize)) -
                                            representativeSize * std::max(1, groupBonus(representativeSize)));
            t.cleared = saved.cleared + firstSize - representativeSize;
        }
    }
    const int y = detail::countBits(after.occupied().column(kx));
    if (stopped) {
        // The quiet board has no existing group of four. All pieces in any
        // new group are within three steps of the piece just added.
        const FieldBits group = keyGroup(after, kx, y, color);
        const int size = BitField::cells(group);
        if (size < 4) return;
        Wave wave;
        wave.cleared = group;
        wave.pieces = size;
        wave.colors = wave.groups = 1;
        wave.groupBonus = groupBonus(size);
        wave.garbage = after.garbageNextTo(group);
        if (rules.clearTopGarbage) addTopGarbage(after, wave);
        t.points += gameWaveScore(wave, ++t.chains);
        t.cleared += size;
        // The added piece is in the erased group and need never be written.
        if (!after.eraseDrop(group | wave.garbage)) return;
    } else
        after.set(kx, y, color);
    runTrialChain(after, rules, timing, t, false);
}

// Carries the plan `cur` (a trial drop, without a key piece), whose chain left the field `stall`,
// on with one key piece. `best` receives the longest chain there is with one (more points on
// equal waves); when there is none it stays a plan without a key piece.
// `runs` is the number of trials that may still be run; it is counted down.
// known: the trials of detect for this field and these heights, of which cur.t is one (null: not
// at hand). When they say the field is the usual one, the key pieces are found without putting
// them (stallKeysQuiet), and the key piece is run without looking first whether it clears
// by itself: the trials have told. timed = false: Trial::frames is not filled in.
// first, index: the first waves of those trials (detect), and which of them cur.t is. A key piece
// that has no part in the first wave (on another column: of another colour than the trigger, or of
// its colour without touching the trigger's group; on the trigger's column: in a group of fewer
// than four) comes to rest on top of its column of the field after that wave, and the chain is
// run from there.
// (Only without the frames: the fall of the key piece may be the longest of that wave.)
inline void addKey(const BitField& field, const int heights[W], const Rules& rules, const Timing& timing, const KeyPlan& cur, const BitField& stall,
                   int& runs, KeyPlan& best, const Trials* known = nullptr, bool timed = true, FirstWaves* first = nullptr,
                   int index = -1, bool countTrialsOnly = false) {
    const bool quick = known && known->quiet && rules.clearCount == 4 && quickTrials;
    int8_t localX[3 * W];
    Cell localColor[3 * W];
    const int8_t* keyX = localX;
    const Cell* keyColor = localColor;
    int representative = index;
    int n;
    FirstWaves::KeyTrials* shared = nullptr;
    if (quick && first && !timed) {
        representative = first->representative[index];
        if (first->duplicates >> representative & 1u) {
            shared = &first->keys[representative];
            if (shared->count < 0) {
                shared->count = stallKeysQuiet(stall, shared->column, shared->color, 3 * W);
                shared->known = 0;
            }
            keyX = shared->column;
            keyColor = shared->color;
        }
    }
    if (shared) n = shared->count;
    else
        n = quick ? stallKeysQuiet(stall, localX, localColor, 3 * W) : stallKeys(stall, rules, localX, localColor, 3 * W);
    const int x = cur.t.x;
    for (int i = 0; i < n && runs > 0; ++i) {
        KeyPlan next = cur;
        next.key = true, next.keyX = keyX[i], next.keyColor = keyColor[i];
        if (!countTrialsOnly) --runs;
        Trial t;
        BitField after;
        if (quick && heights[x] + cur.t.added <= 12) {
            // The key piece on the usual field. On another column: no room, or it clears by itself
            // (a trial drop of one piece has said so). On the trigger's column: no room above the
            // trigger, or the trigger's own colour.
            const int kx = keyX[i];
            const Cell color = keyColor[i];
            if (kx != x ? heights[kx] >= 12 || (known->alone[kx] >> color & 1) : heights[x] + cur.t.added >= 12 || color == cur.t.color) continue;
            if (countTrialsOnly) --runs;
            t = Trial{cur.t.x, cur.t.color, cur.t.added, cur.t.y};
            bool quietKey = first && !timed && kx != x && color != cur.t.color;
            if (!quietKey && first && !timed) {
                if (kx != x) {
                    const FieldBits added = FieldBits::columnCells(x, uint16_t(((1u << cur.t.added) - 1) << heights[x]));
                    const FieldBits within = (field.colorMask(color) & MASK_12) | added;
                    FieldBits group = added;
                    for (int step = 0; step < 3; ++step) group = around(group) & within;
                    quietKey = around(FieldBits::cell(kx, heights[kx])).disjoint(group);
                } else
                    quietKey = BitField::cells(keyGroup(field, x, heights[x] + cur.t.added, color)) < 4;
            }
            if (quietKey) {
                if (shared && (shared->known >> i & 1u)) {
                    const auto& saved = shared->increase[i];
                    const int size = first->size[index];
                    t.chains = saved.chains;
                    t.points = saved.points + 10 * size * std::max(1, groupBonus(size));
                    t.cleared = saved.cleared + size;
                } else {
                    runQuietKey(*first, index, representative, stall, rules, timing, cur.t, kx, color, after, t);
                    if (shared) {
                        const int size = first->size[index];
                        shared->increase[i] = {t.chains, t.points - 10 * size * std::max(1, groupBonus(size)), t.cleared - size};
                        shared->known |= 1u << i;
                    }
                }
            } else {
                BitField f = field;
                if (kx != x) f.set(kx, heights[kx], color);
                for (int j = 0; j < cur.t.added; ++j) f.set(x, heights[x] + j, cur.t.color);
                if (kx == x) f.set(x, heights[x] + cur.t.added, color);
                runTrialChain(f, rules, timing, t, timed);
                after = f;
            }
            if (t.chains <= 0) continue;
        } else if (!runWithKey(field, heights, rules, timing, next, t, after, timed, countTrialsOnly ? &runs : nullptr)) {
            continue;
        }
        if (t.chains <= cur.t.chains) continue;
        next.t = t;
        if (!best.key || t.chains > best.t.chains || (t.chains == best.t.chains && t.points > best.t.points)) best = next;
    }
}

} // namespace juraic::ai
