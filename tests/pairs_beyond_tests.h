// The frames of the pairs the AI reckons on when it plays the real game by its memory, held against a round: included by
// realgame_memory_primary_play_tests.cpp.
//
// A round of this program's engine with the frame counts of the real game (primaryTiming14), both seats putting random
// pairs the straight way - torn, lying before they lock, firing chains, garbage falling on them - is shown a row a frame
// as the memory of the real game shows it (rowsOf). In every row the AI's reading (Duel) of what it is shown
// (PrimaryObserver14) goes on with the placements both seats are to put, and so does the round: the pair to come and the
// four after it appear in the same frames for both seats. (With a clock a frame short from pair to pair each of them was
// read a frame sooner than the one before it.)

// The rows of the memory of one round: madeUpSample14 with what the game shows otherwise than the engine has it - the end
// of a chain in the board from the row its pair is put, fallen garbage in the counts alone and from the row after that
// of the check, an attack released and not shown yet nowhere, the points of an all clear in the score and the pool from the
// row it is made in (its mark stands to the row before the next chain's first wave), and of a wave its marks and the pieces
// counted: gone PRIMARY_ERASE_SHOWN14 rows after it began.
struct RowsOf {
    bool set[2]{}, chain[2]{}, bonus[2]{}, falling[2]{};
    GameField board[2];
    int all[2]{}; // the garbage of the chain
    int counted[2]{}, full[2]{}; // the pieces counted in the last row, and as the wave that runs began
    // `r` after the frame the events are of, `before` the round before that frame, `buttons` those of the frame.
    PrimarySample14 row(const Round& r, const Round& before, const uint8_t buttons[2], const PlayerEvents e[2]) {
        Round shown = r;
        if (e[0].garbageFell || e[1].garbageFell) {
            // (the row of the check: the garbage that falls after it is above the field still)
            Round kept = before;
            kept.rules.maxGarbagePerDrop = 0;
            PlayerEvents none[2];
            kept.step(buttons, none);
            for (int i = 0; i < 2; ++i)
                if (e[i].garbageFell) shown.player[i] = kept.player[i];
        }
        PrimarySample14 s = madeUpSample14(shown, 1, 10, true);
        s.overNetwork = r.timing.earlyConfirm;
        for (int i = 0; i < 2; ++i) {
            const Player& q = shown.player[i];
            if (e[i].locked) {
                PlayerCore core;
                core.field = q.field, core.scoring = q.scoring;
                all[i] = 0, chain[i] = false;
                core.scoring.allClear = false; // (the bonus is not in the game's count of the chain's garbage)
                Incoming nobody;
                ChainState run;
                WaveReport w;
                while (chainWave(core, nobody, r.rules, r.rules.rateAt(r.frame), run, w)) all[i] += w.made, chain[i] = true;
                board[i] = core.field, set[i] = true;
            }
            if (e[i].waveStarted) bonus[i] = false;
            if (e[i].chainEnded) chain[i] = false;
            if (e[i].allClear) bonus[i] = true;
            if (e[i].garbageFell) falling[i] = true;
            PrimarySeat14& t = *s.seat[size_t(i)];
            if (e[i].garbageFell) t.pose.phase = 9, t.pose.fieldActive = 1; // (busy, and no 8 before a fall: a number nothing is read from)
            else if (falling[i]) {
                // (marked so to the row of the last frame of the fall, the frame before which the engine waits for the pair)
                t.pose.phase = 10, t.pose.fieldActive = 1;
                if (q.phase == Phase::Next) falling[i] = false;
            }
            if (set[i]) t.field = board[i];
            t.counted = t.columnsKnown = t.bonusKnown = t.noticeKnown = t.trayKnown = t.rateKnown = true;
            if (chain[i]) t.chainGarbage = uint32_t(all[i]);
            for (int x = 0; x < W; ++x) {
                int n = 0;
                for (int y = 0; y < 13; ++y) {
                    const Cell c = q.field.f.get(x, y);
                    n += c != EMPTY, t.garbagePieces += c == GARBAGE;
                    if (x == 5 && c != EMPTY) t.sixthHeight = y + 1;
                }
                n += q.field.row14[size_t(x)] != EMPTY, t.garbagePieces += q.field.row14[size_t(x)] == GARBAGE;
                t.columnPieces[size_t(x)] = uint8_t(n), t.pieces += n;
            }
            if (e[i].waveStarted) full[i] = counted[i];
            if (q.phase == Phase::Wave) {
                const int since = q.wave.frames(r.timing) - q.wait;
                t.pose.phase = since < PRIMARY_ERASE_FRAMES14 ? 1 : 2;
                if (since < PRIMARY_ERASE_SHOWN14) t.pieces = full[i];
            }
            counted[i] = t.pieces;
            t.bonusWaits = bonus[i], t.rate = r.rules.rateAt(r.frame);
            t.score = PrimaryScore14{};
            const int clear = q.scoring.allClear ? r.rules.allClearBonus : 0;
            t.score->total = decltype(t.score->total)(q.scoring.score + clear), t.score->pool = decltype(t.score->pool)(q.scoring.pool + clear);
            t.trayFlying = q.incoming.flying(), t.trayPending = q.incoming.pending, t.trayConfirmed = q.incoming.confirmed;
            t.trayChain = chain[1 - i], t.notice = q.incoming.shown();
        }
        return s;
    }
};

// Where seat s puts its pair `index` on `field`, and the buttons of the straight way there: the first placement from a
// random one on that has one, two times in three one that clears something where there is one. False: none.
static bool scripted(uint64_t seed, int s, int index, const GameField& field, Pair pair, const Timing& t, Placement& target, ai::InputPath& path) {
    static ai::InputPlanner planner;
    Rng rng(seed * 977 + uint64_t(s), 1000 + uint64_t(index));
    const unsigned legal = legalPlacements(field);
    const int first = int(rng.below(PLACEMENTS));
    for (int any = rng.below(3) ? 0 : 1; any < 2; ++any)
        for (int k = 0; k < PLACEMENTS; ++k) {
            const int id = (first + k) % PLACEMENTS;
            if (!(legal >> id & 1)) continue;
            target = placement(id);
            GameField put = field;
            place(put, target, pair);
            Wave wave;
            if (!any && !findWaveFor(put.f, wave, Rules{}.clearCount)) continue;
            if (planner.plan(field, spawnPair(t), target, t, 100, path)) return true;
        }
    return false;
}

constexpr int BEYOND_TOLD = 20;
struct BeyondCount {
    long rows = 0, pairs[5]{}, off[5]{}, most = 0, sum[5]{}; // by the pairs from the one to come on
    long torn = 0, chains = 0, fell = 0, chainRows = 0, fallRows = 0, checkRows = 0, frameOff = 0, bothRows = 0, offsetRows = 0, laterRows = 0, laterOff = 0;
    long gaps = 0, gapRows = 0, gapFar = 0, gapTold = 0, gapToldOff = 0; // (rows not read: a pair put in them, to its next one)
};

// `limit` frames of a round from `seed`; `told`: failures written.
static void pairsBeyond(uint64_t seed, bool cancel, bool network, int limit, BeyondCount& n, int& told) {
    const Rules rules = primaryRules14(cancel);
    // (what the round is played by, whatever the reader is told: the frame counts of the game)
    Timing game = recordedRules(Timing{});
    game.quickDownDrag = 32;
    Round r;
    r.start(rules, seed, 2, network ? overNetwork(game) : game);
    const Timing& t = r.timing;
    Rng rng(seed, 55);
    for (int s = 0; s < 2; ++s) {
        // (three colours over garbage: chains of the pairs put at random)
        for (int x = 0; x < W; ++x) addGarbage(r.player[s].field, x, int(rng.below(3)));
    }
    PrimaryObserver14 seen(rules, primaryTiming14(cancel));
    seen.firstTick = t.firstSpawn - 1; // (the row of the frame before the first pair can be moved, in the frames of this round)
    ai::Observation o;
    RowsOf rows;
    // The same rows with some not read.
    PrimaryObserver14 broken(rules, primaryTiming14(cancel));
    broken.firstTick = seen.firstTick;
    ai::Observation partly;
    Rng gapRng(seed, 91);
    int unread = 0;
    struct Lost {
        uint32_t put = 0, mark = 0, tick = 0;
        bool hands = false, lost = false, told = false;
    } lost[2];
    int64_t wrong[2][2]{};
    struct Hand {
        ai::InputPath path;
        Placement target;
        int step = 0;
        bool given = false;
    };
    const auto press = [&](const Round& round, Hand (&hand)[2], uint8_t (&buttons)[2]) {
        for (int s = 0; s < 2; ++s) {
            const Player& p = round.player[s];
            buttons[s] = 0;
            if (p.phase == Phase::Next && p.wait == 1 && !p.field.dead())
                hand[s].step = 0, hand[s].given = scripted(seed, s, p.nextPair, p.field, round.tsumo.pair(p.nextPair), round.timing, hand[s].target, hand[s].path);
            const bool plays = p.phase == Phase::Control || (p.phase == Phase::Next && p.wait == 1);
            if (plays && hand[s].given && hand[s].step < hand[s].path.frames()) buttons[s] = hand[s].path.buttons[size_t(hand[s].step++)];
        }
    };
    Hand hand[2];
    for (int f = 0; f < limit && r.state == RoundState::Playing; ++f) {
        // (garbage sure above a seat now and then, more than falls at once too: as of a chain long over)
        for (int s = 0; s < 2; ++s)
            if (r.player[s].phase == Phase::Control && !r.player[s].incoming.total() && rng.below(260) == 0)
                r.player[s].incoming.confirmed = 1 + int(rng.below(40));
        uint8_t buttons[2];
        press(r, hand, buttons);
        const Round before = r;
        PlayerEvents e[2];
        r.step(buttons, e);
        for (int s = 0; s < 2; ++s) n.torn += e[s].locked && r.player[s].placed.split > 0, n.chains += e[s].chainEnded, n.fell += e[s].garbageFell;
        const PrimarySample14 s = rows.row(r, before, buttons, e);
        const std::array<int, 2> notice{s.seat[0]->notice, s.seat[1]->notice};
        bool partlyRead = false;
        if (unread > 0) --unread;
        else if (r.frame > 60 && gapRng.below(80) == 0) unread = 8 + int(gapRng.below(50)), ++n.gaps;
        else {
            partlyRead = broken.observe(s, 1, notice, partly);
            for (int i = 0; i < 2; ++i) {
                const OwnedPublicPose14& p = s.seat[size_t(i)]->pose;
                Lost& a = lost[i];
                const uint32_t mark = p.phase * 2 + p.fieldActive;
                if (p.operating) a.lost = false;
                else if (a.hands || p.lockedPairs != a.put) a.lost = !e[i].locked && p.lockedPairs == a.put + 1, a.told = false;
                else a.told = p.count108 == a.tick + 1 && (a.told || mark != a.mark); // (the field's mark was seen to change)
                a.hands = p.operating, a.put = p.lockedPairs, a.mark = mark, a.tick = p.count108;
            }
        }
        if (!seen.observe(s, 1, notice, o) || r.state != RoundState::Playing || r.frame < 12) continue;
        if (o.frame != r.frame) ++n.frameOff;
        // The round and the reading, each from here on.
        constexpr int AHEAD = 5;
        const auto done = [&](const int (&count)[2]) { return count[0] >= AHEAD && count[1] >= AHEAD; };
        int64_t real[2][AHEAD]{}, read[2][AHEAD]{};
        int realCount[2]{}, readCount[2]{};
        int64_t fallsAt = INT64_MAX;
        {
            Round on = r;
            Hand next[2] = {hand[0], hand[1]};
            for (int k = 0; k < 4000 && on.state == RoundState::Playing && !done(realCount); ++k) {
                uint8_t b[2];
                press(on, next, b);
                PlayerEvents events[2];
                on.step(b, events);
                for (int i = 0; i < 2; ++i)
                    if (events[i].spawned && realCount[i] < AHEAD) real[i][realCount[i]++] = on.frame - 1;
                if (events[0].garbageFell || events[1].garbageFell) fallsAt = std::min(fallsAt, on.frame - 1);
            }
        }
        // (`shown`: the observation the reading starts from; false: a pair in the hands locks before its first frame)
        const auto readOn = [&](const ai::Observation& shown, int64_t (&into)[2][AHEAD], int (&count)[2]) {
            ai::Duel d(shown);
            d.tallPaths = 1;
            for (int i = 0; i < 2; ++i) d.garbageRng[i] = (e[i].garbageFell ? before : r).garbageRng[i]; // (the columns the round lets it fall in)
            for (int i = 0; i < 2; ++i) {
                const Player& p = r.player[i];
                if (d.player[i].phase != ai::DuelPhase::Control) continue;
                // (the pair in the hands goes on with its buttons)
                PairControl q = p.pair;
                int step = hand[i].step, frames = 0, soft = 0;
                while (!q.locked && frames < 400) {
                    soft += stepPair(q, p.field, hand[i].given && step < hand[i].path.frames() ? hand[i].path.buttons[size_t(step)] : uint8_t(0), t, 100).dropBonus;
                    ++step, ++frames;
                }
                if (o.frame + frames - 1 < shown.frame) return false;
                d.place(i, q.placement(), p.colors, o.frame + frames - 1, soft, restedFrames(q, t));
            }
            while (d.state == RoundState::Playing && !done(count) && d.frame < o.frame + 4000) {
                const int spawned = d.run(o.frame + 4000);
                if (!spawned) break;
                for (int i = 0; i < 2; ++i) {
                    if (!(spawned >> i & 1)) continue;
                    if (count[i] < AHEAD) into[i][count[i]++] = d.player[i].spawnFrame;
                    Placement target;
                    ai::InputPath path;
                    const int index = d.player[i].nextPair - 1;
                    if (!scripted(seed, i, index, d.player[i].field, r.tsumo.pair(index), t, target, path)) { d.state = RoundState::Draw; break; }
                    d.placeFast(i, target, r.tsumo.pair(index));
                }
            }
            return true;
        };
        readOn(o, read, readCount);
        // (with rows not read, a pair put in them: from the first change of the field's mark after them on, its next pair is
        //  known to the frame)
        if (partlyRead && (lost[0].lost || lost[1].lost)) {
            int64_t into[2][AHEAD]{};
            int count[2]{};
            readOn(partly, into, count);
            for (int i = 0; i < 2; ++i) {
                if (!lost[i].lost || !realCount[i] || fallsAt <= real[i][0] || r.player[i].phase == Phase::Garbage) continue; // (garbage that falls before it: its frames too)
                const int64_t off = count[i] ? into[i][0] - real[i][0] : 1000;
                ++n.gapRows, n.gapFar += std::llabs(off) > 2, n.gapTold += lost[i].told, n.gapToldOff += lost[i].told && off;
                if (lost[i].told && off && told < BEYOND_TOLD)
                    ++told, std::printf("  seed %llu, rows not read, frame %lld, seat %d: frame %lld, read %lld (phase %d wait %d, mark %d %d, shown %d wait %d)\n", (unsigned long long)seed, (long long)r.frame, i,
                                        (long long)real[i][0], (long long)(count[i] ? into[i][0] : -1), int(r.player[i].phase), r.player[i].wait, int(s.seat[size_t(i)]->pose.phase), int(s.seat[size_t(i)]->pose.fieldActive),
                                        int(partly.player[i].phase), partly.player[i].wait);
            }
        }
        // (the same from a few frames on, as the buttons of a match over a network are for: no pair and no garbage in them)
        if (const int later = 1 + int(rng.below(5)); !e[0].garbageFell && !e[1].garbageFell && real[0][0] > o.frame + later && real[1][0] > o.frame + later && fallsAt > o.frame + later) {
            ai::Observation shown = o;
            ageUnplayed(shown, later);
            if (Player& mine = shown.player[1]; mine.phase == Phase::Next) mine.wait -= later;
            shown.frame += later;
            int64_t into[2][AHEAD]{};
            int count[2]{};
            if (readOn(shown, into, count)) {
                ++n.laterRows;
                for (int i = 0; i < 2; ++i)
                    for (int k = 0; k < std::min(realCount[i], count[i]); ++k)
                        if (into[i][k] != real[i][k]) { ++n.laterOff; break; }
            }
        }
        ++n.rows;
        n.bothRows += rows.chain[0] && rows.chain[1];
        n.offsetRows += (rows.chain[0] && r.player[0].incoming.total()) || (rows.chain[1] && r.player[1].incoming.total());
        n.chainRows += rows.chain[0] || rows.chain[1], n.fallRows += r.player[0].phase == Phase::Garbage || r.player[1].phase == Phase::Garbage;
        n.checkRows += e[0].chainEnded || e[1].chainEnded || e[0].garbageFell || e[1].garbageFell;
        for (int i = 0; i < 2; ++i)
            for (int k = 0; k < std::min(realCount[i], readCount[i]); ++k) {
                const int64_t off = read[i][k] - real[i][k];
                ++n.pairs[k], n.off[k] += off != 0, n.sum[k] += off, n.most = std::max<long>(n.most, long(std::llabs(off)));
                if (off && told < BEYOND_TOLD && !(wrong[i][0] == real[i][k] && wrong[i][1] == read[i][k])) {
                    ++told, wrong[i][0] = real[i][k], wrong[i][1] = read[i][k]; // (once for the rows alike)
                    std::printf("  seed %llu, %s%s, frame %lld, seat %d, pair %d: frame %lld, read %lld (phases %d %d waits %d %d, shown %d %d waits %d %d, chains %d %d, above %d %d)\n",
                                (unsigned long long)seed, cancel ? "cancel" : "plain", network ? ", network" : "", (long long)r.frame, i, k, (long long)real[i][k], (long long)read[i][k],
                                int(r.player[0].phase), int(r.player[1].phase), r.player[0].wait, r.player[1].wait, int(o.player[0].phase), int(o.player[1].phase),
                                o.player[0].wait, o.player[1].wait, int(rows.chain[0]), int(rows.chain[1]), r.player[0].incoming.total(), r.player[1].incoming.total()),
                        std::printf("    sure %d %d pending %d %d, shown sure %d %d pending %d %d flying %d %d, the chain's garbage %d %d, pools %d %d\n", r.player[0].incoming.confirmed, r.player[1].incoming.confirmed,
                                    r.player[0].incoming.pending, r.player[1].incoming.pending, o.player[0].incoming.confirmed, o.player[1].incoming.confirmed, o.player[0].incoming.pending,
                                    o.player[1].incoming.pending, o.player[0].incoming.flying(), o.player[1].incoming.flying(), rows.all[0], rows.all[1], r.player[0].scoring.pool, r.player[1].scoring.pool);
                }
                if (off) break; // (the pairs after one that is off go by another field, or are off with it)
            }
    }
}

static bool testPairsBeyond(int rounds = 8, int limit = 1200) {
    bool good = true;
    for (int kind = 0; kind < 4; ++kind) {
        BeyondCount n;
        int told = 0;
        for (int k = 0; k < rounds; ++k) pairsBeyond(uint64_t(700 + k), kind & 1, kind & 2, limit, n, told);
        long off = 0;
        for (int k = 0; k < 5; ++k) off += n.off[k];
        std::printf("the pairs beyond, %s%s: %ld rows (%ld in a chain, %ld of both, %ld with garbage above it, %ld with garbage falling, %ld of a check that ends a chain or lets garbage fall), %ld torn, %ld chains, %ld falls;",
                    kind & 1 ? "cancel" : "plain", kind & 2 ? ", network" : "", n.rows, n.chainRows, n.bothRows, n.offsetRows, n.fallRows, n.checkRows, n.torn, n.chains, n.fell);
        for (int k = 0; k < 5; ++k) std::printf(" %d: %ld of %ld off (%+.2f)", k, n.off[k], n.pairs[k], n.pairs[k] ? double(n.sum[k]) / double(n.pairs[k]) : 0.0);
        std::printf(", at most %ld frames; from some frames on %ld of %ld rows off; %ld gaps, %ld of %ld rows after them more than 2 off, %ld of %ld off once told\n", n.most, n.laterOff, n.laterRows,
                    n.gaps, n.gapFar, n.gapRows, n.gapToldOff, n.gapTold);
        good = good && !off && !n.laterOff && !n.gapToldOff && n.gapTold > 100 && n.laterRows > n.rows / 2 && !n.frameOff && n.rows > 500 * rounds / 2 && n.torn > rounds && n.fell > rounds && n.bothRows > 100 && n.offsetRows > 100;
    }
    return good;
}
