#pragma once
// The mode in which Juraic plays 2P of the real game (play/realgame_win.h): what the screen shows (play/realgame_read.h,
// Tracker) followed with the rules of the game. Where each pair has come to rest is found among the placements of the
// game: the pieces at rest are the field it appeared over with the pair put there. The chain it starts, its points
// and the garbage it sends and offsets are reckoned as the game reckons them (game/turn.h). So the pieces of each side
// are known before the screen shows them again; when it does, standing still as the next pair appears, they are
// checked (only garbage may have come above them). And the notice is checked against what the chains reckoned can have
// sent: a notice of more is taken only when it has read the same for a long time (a light of the screen over the
// notice changes what it shows).
//
// The 13th and 14th rows are not on the screen (it shows twelve): their pieces are those the placements followed put
// there - in the 13th row where the screen shows the column twelve high, in the 14th always (they never move) - and
// garbage that fell into the 13th row of a column twelve high as far as the screen tells (withGarbage). Of the caller's
// own side, a pair the screen shows as other placements would, or not at all, is where the caller tells it locked it
// (tell).
//
// What the screen does not tell: the points of the down key (a point a row, which count towards garbage), so the
// garbage a chain sends is reckoned short by a little at times (Follower::slack).
#include "realgame_read.h"
#include <optional>
#ifndef JURAIC_REALGAME_MEMORY
#define JURAIC_REALGAME_MEMORY 0
#endif
#if JURAIC_REALGAME_MEMORY
#include "memory/primary14.h"
#include "memory/published_next14.h"
#include "../core/diagnostic_trace.h"
#include <tuple>
#endif

namespace play::realgame {

struct SideModel {
    bool known = false;      // the pieces of `core` are those of the game, from the last new pair on
    juraic::PlayerCore core; // the pieces at rest as the game makes them, the points, the garbage above the field
    int followed = -1;       // the number of the last pair whose placement was found
    juraic::Placement placed{};
    int chains = 0;          // of the chain that pair started
    int budget = 0;          // garbage the chains of the other side reckoned have still to bring to the notice of this side
    // ... of the chains of the other side that have ended (its next pair appeared), kept to the frame `leftTill`: the
    // notice can settle after that pair appears
    int left = 0;
    int64_t leftTill = -1;
    int downMost = 0;        // the most points the down key can have added since the last chain of this side (Follower::downMost)
    // A pair came to rest unfound, and the next pair appeared over fewer pieces than it and those before it left: a chain
    // ran that was not followed. What it sent is not known until the frame `unfollowedTill` (Follower::ceiling).
    int64_t unfollowedTill = -1;
    // The pair in play lying where the pieces at rest are the field it appeared over and it: where it would be locked.
    // It may still move; it is locked when the pieces change otherwise (its chain, garbage) or the next pair appears.
    bool lying = false;
    int index = 0;            // its number
    juraic::Placement at{};
    juraic::Pair colors{};
    juraic::GameField base;   // the field it appeared over
    juraic::GameField with;   // ... and it put there
    int sends = 0;            // the garbage its chain would send
    int inAir = 0;            // clear readings in a row with one piece more at rest and a piece of a colour in the air
    // The pair in hand as last seen whole, both its pieces on the screen: the reading, its frame, the pair (as SideTrack::pairs).
    // (SideTrack::lastSeen is the last reading of any of it: one put down with its axis in the 13th row, which the screen does
    //  not show, reads as it lies as well.)
    PairSeen whole;
    int64_t wholeAt = -1;
    int wholePair = -1;
    int hiddenSplit = -1;     // a possible split after both pieces went above a twelve-row layout
    int64_t hiddenSplitSeenAt = -1; // the last pictured pose of that pair
    int restPair = -1;        // the pair (SideTrack::pairs) for which a piece more was first read at rest since it was last seen, and when
    int64_t restAt = -1;
    uint8_t unsure = 0;       // columns read twelve high whose 13th row is a guess (garbage that may have fallen there, or a
                              // piece of a pair that another placement would show alike and put in another column)
    uint8_t unsure14 = 0, alike14 = 0;
    std::vector<juraic::GameField> hiddenBases;
    int hiddenPair = -1;
    uint8_t alike = 0;        // ... those of the pair lying where it was found, the caller not having told where (Follower::find)
    // The pieces the notice of this side went down by in its last fall since its last pair appeared (garbage fallen, or
    // offset by a chain): `falling` while it goes down, `fell` once it has risen again.
    int fell = 0, falling = 0;
    int64_t lyingSince = -1;  // the frame the pair in play was first found lying
    // The chain of the pair last found put, played with the rules of the game from the frame it was found lying, a frame
    // a reading: what the AI is shown of this side while it runs (complete).
    juraic::Player run;
    bool running = false;
    int64_t runAt = -1; // the frame of the clock `run` is of
    // `run` was begun as the pair was found lying, before its lock was seen (a placement that splits: Follower::find),
    // with the placement `runId`
    bool lyingRun = false;
    int runId = -1;
    // The landing of the pair found lying last: the pair (as SideTrack::pairs), the picture it came to rest in and the last
    // that showed it lying, the field with it put, and what it does there. The game counts from the frame a pair comes to
    // rest in, and draws its pieces squashed in a few pictures after it, which read as no pair and no pieces at rest: the
    // pair lies on through them (Follower::LANDING_LOST).
    struct Landing {
        int pair = -1;
        int64_t since = -1, seen = -1;
        juraic::GameField field;
        int split = 0, lockY = 0; // (PlaceResult)
        bool chains = false;
    } landing;
    // The pair in hand as last seen in the air: the picture, where, and whether it came down half a cell a picture to there.
    struct Falling {
        int pair = -1;
        int64_t at = -1;
        juraic::PairControl pose;
        bool fast = false;
    } fallingFrom;
};

// The placements of the pairs a reader of the game's memory saw locked, for Follower::tell: where each pair was last seen
// in the hands as the count of pairs locked went one past it (nothing for a count that went further at once).
class LocksSeen {
public:
    struct Told {
        int side = -1, pair = -1;
        juraic::Placement at{};
    };
    // A read of side s: `locked` pairs locked in the round, and the pair in the hands at column x, turned `dir`, if `inHand`.
    Told see(int s, uint32_t locked, bool inHand, int x, int dir) {
        Last& l = last[s];
        Told out;
        if (l.on && locked == l.pair + 1) out = {s, int(l.pair), l.at};
        if (l.on && locked != l.pair) l.on = false;
        const bool can = x >= 0 && x < juraic::W && dir >= 0 && dir < 4 && !(dir == juraic::RIGHT && x == juraic::W - 1) && !(dir == juraic::LEFT && x == 0);
        if (inHand && can) l = {true, locked, juraic::Placement{uint8_t(x), uint8_t(dir)}};
        return out;
    }
    void reset() { last[0] = last[1] = Last{}; }

private:
    struct Last {
        bool on = false;
        uint32_t pair = 0;
        juraic::Placement at{};
    };
    Last last[2];
};

class Follower {
public:
    Tracker tracker;
    SideSeen seen[2];           // what each side's events have told (taken as each reading is in)
    juraic::Rules rules = juraic::realGameRules(); // those of the real game
    SideModel model[2];
    int notice[2] = {};         // the notice taken (Tracker's, unless more than the chains reckoned can have sent)
    int slack = 3;              // pieces the notice may rise beyond what was reckoned, and a tenth of the notice more
    int noticeLong = 60;        // frames after which a notice that has read the same is taken whatever it shows
    int placements = 0;         // pairs whose placement was found
    int checks = 0, misses = 0; // pieces at rest checked against the game as a new pair appeared, and found other than it
    int held = 0;               // notices held back (more than reckoned) until they had read the same for noticeLong frames
#if JURAIC_REALGAME_MEMORY
    int memoryUpdates = 0;
    // Caller has proved process, round, pair counts and freshness. This last check is transactional:
    // never turn a field including a landed pair into the base of the pair that is still being driven.
    bool useMemoryFields(const std::array<juraic::GameField,2>& fields) {
        clearMemoryFields();
        for(int s=0;s<2;++s){
            const auto& t=tracker.side[s];
            if(!tracker.still(s) || !(shown(fields[size_t(s)])==shown(t.resting)))return false;
            for(int y=0;y<14;++y)for(int x=0;x<6;++x)
                if(unsigned(y==13?fields[size_t(s)].row14[size_t(x)]:fields[size_t(s)].f.get(x,y))>6)return false;
        }
        for(int s=0;s<2;++s){
            memoryFields_[size_t(s)]=fields[size_t(s)];
            const auto& t=tracker.side[s];memoryBase_[size_t(s)]=t.inHand && t.pair.seen && !t.pair.axisHidden && !t.pair.childHidden &&
                t.resting==t.under && model[s].known;
            if(memoryBase_[size_t(s)]){model[s].core.field=fields[size_t(s)];model[s].unsure=model[s].unsure14=0;}
        }
        memoryCurrent_=true;++memoryUpdates;return true;
    }
    // The driver of the pictures takes over: the base of each side's pair in its hands made anew from the memory's last
    // read of that seat (`fields`, nullptr: not read; `lockedPairs`: the pairs it had locked; `held`: it saw a pair in the hands; `readFrame`: the frame of
    // the clock of the pictures it was read in), each side on its own. Taken where the pair in the hands had appeared
    // before the read and was not locked in it - the base stays as it is until that pair locks, however old the read -,
    // and the screen shows that base. A bit for each side taken.
    // Why side s is not taken so (nullptr: it is), for the record.
    static bool validBase(const juraic::GameField& field) {
        for (int y = 0; y < 14; ++y)
            for (int x = 0; x < 6; ++x)
                if (unsigned(y == 13 ? field.row14[size_t(x)] : field.f.get(x, y)) > 6) return false;
        return true;
    }
    void forgetLateBases() { memoryLate_ = {}; }
    const char* memoryBaseRefused(int s, const juraic::GameField* field, uint32_t lockedPairs, bool held, int64_t readFrame) const {
        const SideTrack& t = tracker.side[s];
        if (!field) return "seat not read";
        if (!model[s].known) return "model not known";
        if (!t.inHand || t.pairs < 1 || t.spawnedAt < 0) return "no pair in the hands";
        if (t.loose != 0) return "pieces above the base";
        if (t.spawnedAt > readFrame) return "read before the pair appeared";
        if (int64_t(model[s].followed) + 1 == t.pairs) return "the screen showed the pair locked";
        if (int64_t(lockedPairs) + 1 != t.pairs) return int64_t(lockedPairs) >= t.pairs ? "the memory had locked the pair" : "the memory a pair behind";
        if (!held) return "the memory did not see the pair in the hands";
        if (!(shown(*field) == shown(t.under))) return "the screen shows another base";
        if (!validBase(*field)) return "a cell of no kind";
        return nullptr;
    }
    int useMemoryBases(const std::array<const juraic::GameField*,2>& fields, const std::array<uint32_t,2>& lockedPairs, const std::array<bool,2>& held, int64_t readFrame) {
        forgetLateBases();
        int taken = 0;
        for (int s = 0; s < 2; ++s) {
            const juraic::GameField* field = fields[size_t(s)];
            if (memoryBaseRefused(s, field, lockedPairs[size_t(s)], held[size_t(s)], readFrame)) {
                // (the memory had locked the pair the screen still shows: its field waits for the next pair)
                const SideTrack& t = tracker.side[s];
                if (field && model[s].known && round == tracker.rounds && t.pairs > 0 && t.spawnedAt >= 0 && readFrame >= t.spawnedAt &&
                    int64_t(lockedPairs[size_t(s)]) == t.pairs && validBase(*field)) memoryLate_[size_t(s)] = {true, lockedPairs[size_t(s)], *field};
                continue;
            }
            model[s].core.field = *field;
            model[s].unsure = model[s].unsure14 = 0;
            taken |= 1 << s;
        }
        return taken;
    }
    // ... from a sample of the play by the memory (its seats are the sides), read in frame `readFrame`. `why`: for each side
    // not taken, the reason (memoryBaseRefused).
    int useMemorySample(const PrimarySample14& sample, int64_t readFrame, std::array<std::string, 2>& why) {
        std::array<const juraic::GameField*, 2> fields{};
        std::array<uint32_t, 2> locked{};
        std::array<bool, 2> held{};
        for (size_t s = 0; s < 2; ++s) {
            if (const auto& read = sample.seat[s]) fields[s] = &read->field, locked[s] = read->pose.lockedPairs, held[s] = read->placed && read->pose.operating;
            const char* refused = memoryBaseRefused(int(s), fields[s], locked[s], held[s], readFrame);
            why[s] = refused ? refused : "";
        }
        return useMemoryBases(fields, locked, held, readFrame);
    }
    // As the next pair of side s appears: the memory's field kept by useMemoryBases, read after the pair before it
    // locked, made the base of this one where the screen shows its twelve rows the same (a chain or garbage since: not).
    // True when it was taken.
    bool takeMemoryBaseLate(int s) {
        MemoryLate& l = memoryLate_[size_t(s)];
        const SideTrack& t = tracker.side[s];
        if (!l.on || !tracker.spawned[s]) return false;
        l.on = false;
        if (int64_t(l.locked) + 1 != t.pairs || !model[s].known || !(shown(l.field) == shown(t.under))) return false;
        model[s].core.field = l.field;
        model[s].unsure = model[s].unsure14 = 0;
        return true;
    }
    const juraic::GameField* memoryRestingField(int side) const {return memoryCurrent_ && side>=0 && side<2?&memoryFields_[size_t(side)]:nullptr;}
    const juraic::GameField* memoryField(int side) const {return memoryRestingField(side) && memoryBase_[size_t(side)]?memoryRestingField(side):nullptr;}
    void clearMemoryFields(){memoryCurrent_=false;memoryBase_={};memoryNext_={};}
    bool useMemoryNext(const PublishedNextVerified14& n,const MemoryMotionSample14& m,int seat,uint64_t now,uint32_t pid){
        if(seat<0||seat>1)return false;memoryNext_[size_t(seat)].reset();
        if(!usablePublishedNext14(n,m,tracker,seat,now,pid))return false;
        memoryNext_[size_t(seat)]=n;return true;
    }
    bool memoryNextAvailable(int seat)const{return seat>=0&&seat<2&&bool(memoryNext_[size_t(seat)]);}
    void noteNextUnavailable(int seat){if(seat>=0&&seat<2)nextObservationDiagnostic_[size_t(seat)]={};}
#endif
    // The last notice of each side that began to be held back (takeNotice): the frame, what it read, and what the most
    // it could show was made of (ceiling) - the notice taken before, the garbage the other side's chains were reckoned to
    // bring still, what its pair lying would send, and the slack. `begun`: how many began so; `on`: it is held back now
    // (a notice read otherwise for a frame or two - a light over it - while one is held back begins nothing).
    struct Hold {
        int begun = 0;
        bool on = false;
        int64_t at = -1;
        int read = 0, taken = 0, budget = 0, sends = 0, slack = 0;
    };
    Hold holding[2];

    void reset() {
#if JURAIC_REALGAME_MEMORY
        clearMemoryFields();memoryUpdates=0;memoryLate_={};
#endif
        tracker.reset();
        for (SideModel& m : model) m = SideModel{};
        notice[0] = notice[1] = 0;
        holding[0] = holding[1] = Hold{};
        placements = checks = misses = held = 0;
        for (auto& side : told) side[0] = side[1] = Told{};
        undo[0] = undo[1] = Undo{};
        round = tracker.rounds;
    }

    // Side s is the caller's own, its pairs followed with an engine (Driver): the pair numbered `pair` (from 0 in the
    // round, as SideModel::index) was locked at `p`. Taken where the screen cannot tell: of the placements that show
    // the twelve rows alike (a piece of the pair in the 13th or 14th row), and for a pair put out of sight, its pieces
    // all in those rows. (Taken as the first placement that showed so, a pair put upright on the sixth column, twelve
    // high, was found on the fourth, and pairs planned on the pieces it was taken to leave in the 13th and 14th rows
    // there went down a column short: 7 of 9 pairs elsewhere than the AI chose in 200 rounds drawn as the real game.)
    void tell(int s, int pair, juraic::Placement p) {
        Told* slot = told[s][0].pair == pair ? &told[s][0] : told[s][1].pair == pair ? &told[s][1] : told[s][0].pair <= told[s][1].pair ? &told[s][0] : &told[s][1];
        *slot = {pair, p};
    }

    // The most the notice of side s can show from the chains reckoned; -1: not known (a pair of the other side came to
    // rest and its placement was not found, or a chain of it was not followed a while ago: SideModel::unfollowedTill).
    int ceiling(int s) const {
        const SideTrack& o = tracker.side[1 - s];
        const SideModel& m = model[1 - s];
        const bool reckoned = m.known && (m.followed == o.pairs - 1 || m.lying || (o.inHand && o.resting == o.under)) && tracker.frame >= m.unfollowedTill;
        return reckoned ? reckonedMost(s) : -1;
    }
    // ... as far as the chains reckoned tell, whether or not a pair of the other side came to rest unfound
    int reckonedMost(int s) const {
        const SideModel& m = model[1 - s];
        const int most = notice[s] + model[s].budget + model[s].left + (m.lying ? m.sends : 0);
        return most + slack + most / 10;
    }

    void step(const Reading& r, int64_t at) {
#if JURAIC_REALGAME_MEMORY
        clearMemoryFields();
#endif
        const Before previous[2] = {before(tracker.side[0]), before(tracker.side[1])};
        tracker.step(r, at);
        seen[0].take(tracker, 0), seen[1].take(tracker, 1);
        if (tracker.rounds != round) {
#if JURAIC_REALGAME_MEMORY
            forgetLateBases();
#endif
            round = tracker.rounds;
            for (SideModel& m : model) m = SideModel{};
            notice[0] = notice[1] = 0;
            for (auto& side : told) side[0] = side[1] = Told{};
            undo[0] = undo[1] = Undo{};
        }
        for (int s = 0; s < 2; ++s) {
            const SideTrack& t = tracker.side[s];
            SideModel& m = model[s];
            if (m.running) playOn(m, at);
            if (tracker.spawned[s]) {
                m.running = m.lyingRun = false;
                if (!m.lying && m.known && previous[s].pairs == t.pairs - 1 && m.followed < t.pairs - 2)
                    recover(s, previous[s], at);
                if (!m.lying && m.known && previous[s].pairs == t.pairs - 1 && m.followed < t.pairs - 2 && toldOf(s, t.pairs - 2))
                    outOfSight(s, previous[s], at);
                if (m.lying) lock(s, at);
                const bool putUnseen = m.known && m.followed < t.pairs - 2 && unseen(s, previous[s], at);
                if (m.hiddenPair != t.pairs && !m.hiddenBases.empty()) {
                    if (t.pairs == m.hiddenPair + 1 && previous[s].pairs == m.hiddenPair &&
                        !m.fell && !m.falling && (m.unsure || m.unsure14))
                        narrowHidden(s, t.under, previous[s].colors, at);
                    m.hiddenBases.clear();
                }
                // (pairs come to rest unfound, and the new pair appears over fewer pieces than they and those before them
                //  left: a chain ran that was not followed - what it sent comes to the other side's notice as it ends, or
                //  soon after the new pair appears, and is not known: on the real game the 73 a chain of 1P sent back over
                //  what it offset, held back as more than reckoned, was shown to the AI 100 frames late)
                if (const int unfound = t.pairs - 2 - m.followed; m.known && unfound > 0 && shown(t.under).f.count() < shown(m.core.field).f.count() + 2 * unfound)
                    m.unfollowedTill = at + noticeLong;
                // A new pair: the pieces it appears over, against the game (only garbage may have come above them).
                if (m.known && m.followed == t.pairs - 2) {
                    ++checks;
                    if (!fits(withHidden(t.under, m.core.field), m.core.field)) ++misses;
                }
                // (the 13th and 14th rows are not on the screen: their pieces, put there by the moves followed, stay; and
                //  garbage the screen shows fallen since may have reached the 13th row of a column read twelve high - not as
                //  pairs put unseen were found: whether it fell before or after them is not known, so the 13th rows it can
                //  have reached are unsure)
                const juraic::GameField was = m.core.field;
                m.core.field = withHidden(t.under, was);
                const bool garbage = m.known && t.under.f.count() > shown(was).f.count() && fits(m.core.field, was);
                // (the garbage as the counts have it also after pairs put unseen - a column takes as many pieces whether
                //  they fell before the pair or after it -, its 13th rows not sure all the same: on the real game two
                //  pairs were turned and moved into the 13th row of a column eleven and twelve high that three rows
                //  and one row of garbage had fallen on, taken as empty, and locked a column aside)
                const int fell = m.falling > 0 ? m.falling : m.fell; // (how many fell, as the notice went down by them last)
                if (garbage) {
                    m.core.field = withGarbage(t.under, was, rules.maxGarbagePerDrop / juraic::W, m.unsure);
                } else {
                    m.unsure &= twelveHigh(t.under);
                    // (garbage fell - the notice went down and the rows show more of it - on a field that is otherwise
                    //  than the pairs followed left it too, a chain of a pair put unseen run: what each column took is
                    //  not shown. As the count of the fall has it - every column fell / W, fell % W columns one more -
                    //  the 13th row of a column read twelve high is not sure when what every column took, or one
                    //  more, reaches it (the notice goes down by what a chain offsets too: nothing is taken as
                    //  garbage for it). On a record of the real game nine pieces fell after a pair put unseen had
                    //  made a chain, on a column eleven high among others: a pair moved into the 13th row there,
                    //  taken as empty and sure, and locked a column aside.)
                    if (m.known && fell > 0 && garbageShown(t.under) > garbageShown(shown(was))) {
                        int before[juraic::W];
                        was.heights(before);
                        const int each = fell / juraic::W;
                        for (int x = 0; x < juraic::W; ++x) {
                            if (!(twelveHigh(t.under) >> x & 1) || before[x] > 12 || m.core.field.f.get(x, 12) != juraic::EMPTY) continue;
                            const int need = 13 - before[x]; // (the pieces that put one into the 13th row)
                            if (each + 1 >= need) m.unsure |= uint8_t(1u << x);
                        }
                    }
                }
                if (garbage && putUnseen)
                    for (int x = 0; x < juraic::W; ++x)
                        if ((twelveHigh(t.under) >> x & 1) && was.f.get(x, 12) == juraic::EMPTY) m.unsure |= uint8_t(1u << x);
                if (!m.known) {
                    // The first picture supplies no history above a full column.
                    m.unsure |= twelveHigh(t.under);
                    m.unsure14 |= twelveHigh(t.under);
                }
                m.fell = m.falling = 0;
                // (a pair of the round before it, and it appears over no piece at all, or with the words of an all clear
                //  standing over the field - the game shows them until the next chain takes the bonus, garbage fallen
                //  under them or not -: the bonus goes with the next chain, so too when the chain that cleared the field
                //  was not followed. On the real game the 31 a chain of one sent after such an all clear, garbage fallen
                //  since, was held back as more than reckoned, and fell on the other side before its AI was shown it.)
                const bool bare = m.core.field.f.empty() && std::all_of(m.core.field.row14.begin(), m.core.field.row14.end(), [](juraic::Cell c) { return c == juraic::EMPTY; });
                if (m.known && t.pairs >= 2 && t.clear && (bare || t.words.any)) m.core.scoring.allClear = true;
                m.known = true;
                // (its chain has ended: what it sent is in the notice of the other side, or soon - the notice of the real
                //  game settled after the next pair had appeared, 42 frames after once, and the notice was held back)
                SideModel& o = model[1 - s];
                o.left += o.budget, o.budget = 0, o.leftTill = at + noticeLong;
            }
#if JURAIC_REALGAME_MEMORY
            if (tracker.spawned[s]) takeMemoryBaseLate(s);
#endif
            if (m.leftTill >= 0 && at >= m.leftTill) m.left = 0, m.leftTill = -1;
            undoFalseLock(s, at);
            watchLanding(s, at);
            // (not only while the pair is in hand: a pair that splits is no longer seen as one while a piece falls)
            if (t.clear && m.known && m.followed < t.pairs - 1) find(s, at);
            if ((m.lying || !t.clear) && m.landing.pair == t.pairs) m.landing.seen = at; // (a picture not read tells nothing of it)
            takeNotice(s, at);
        }
    }

    // What the AI of seat `me` is shown as its new pair appears (observeSpawn), with the notices taken here and the
    // points as the game reckons them.
    bool observe(int me, const juraic::Rules& real, juraic::ai::Observation& o) const {
        if (!observeSpawn(tracker, me, real, o)) return false;
        complete(o, tracker.frame);
#if JURAIC_REALGAME_MEMORY
        applyMemoryNext(o);
#endif
        return true;
    }
    // ... and with the own side as the caller follows it at the frame `at` of the clock (observeWith) - the frame its
    // own side is of (the engine of Driver plays ahead of the pictures, to the frame its buttons reach the game).
    void observeAt(int me, const juraic::Rules& real, const juraic::Player& own, int64_t at, juraic::ai::Observation& o) const {
        observeWith(tracker, me, real, &own, at, o);
        complete(o, at);
#if JURAIC_REALGAME_MEMORY
        applyMemoryNext(o);
#endif
    }

private:
#if JURAIC_REALGAME_MEMORY
    std::array<std::optional<PublishedNextVerified14>,2> memoryNext_;
    mutable std::array<std::tuple<uint64_t,int64_t,int,int,int64_t,uint32_t>,2> nextObservationDiagnostic_{};
    void logNextObservation(int seat,const PublishedNextVerified14& n,int status,size_t prefix,int64_t observedFrame)const{
        auto& trace=juraic::inputdiag::trace;if(!trace.active())return;
        auto key=std::tuple{trace.session(),tracker.roundStart,tracker.side[seat].pairs,status,int64_t(n.generation),n.context.process.pid};
        if(key==nextObservationDiagnostic_[size_t(seat)])return;
        nextObservationDiagnostic_[size_t(seat)]=key;
        trace.emit(juraic::inputdiag::NEXT_OBSERVATION,{seat,tracker.roundStart,tracker.side[seat].pairs,tracker.frame,status,
            int64_t(n.generation),n.pair,n.frame,int64_t(n.observedMs),n.tick,observedFrame,int64_t(prefix),n.context.process.pid});
    }
    void applyMemoryNext(juraic::ai::Observation& o)const{
        for(int seat=0;seat<2;++seat)if(const auto& n=memoryNext_[size_t(seat)];n){
            const auto& t=tracker.side[seat];
            if(n->roundStart!=tracker.roundStart||n->pair!=uint32_t(t.pairs)||t.unseen||n->frame>tracker.frame||tracker.frame-n->frame>3||
               !publishedNextMatchesImage14(*n,tracker,seat)){logNextObservation(seat,*n,2,0,o.frame);continue;}
            auto& seen=seat==0?o.tsumo:o.tsumo1;
            // Do not fill an unknown earlier pair to reach these two published indices.
            if(t.pairs<1||seen.pairs.size()<size_t(t.pairs)){logNextObservation(seat,*n,3,seen.pairs.size(),o.frame);continue;}
            const auto prefix=seen.pairs.size();
            if(seen.pairs.size()<size_t(t.pairs+2))seen.pairs.resize(size_t(t.pairs+2));
            seen.pairs[size_t(t.pairs)]=n->next[0];seen.pairs[size_t(t.pairs+1)]=n->next[1];
            logNextObservation(seat,*n,1,prefix,o.frame);
        }
    }
    bool memoryCurrent_=false;
    struct MemoryLate { bool on = false; uint32_t locked = 0; juraic::GameField field; };
    std::array<MemoryLate,2> memoryLate_{};
    std::array<bool,2> memoryBase_{};
    std::array<juraic::GameField,2> memoryFields_;
#endif
    int round = 0;
    struct Told {
        int pair = -1;
        juraic::Placement at{};
    };
    Told told[2][2]; // the last two pairs told of each side (tell)
    const Told* toldOf(int s, int pair) const {
        for (const Told& t : told[s])
            if (t.pair >= 0 && t.pair == pair) return &t;
        return nullptr;
    }
    // A lock taken as the pieces under the pair lying changed (find), until the next pair of that side appears: the
    // side as it was before it, and the garbage it added to the other side's budget.
    struct Undo {
        bool on = false;
        int pairs = 0;
        int64_t at = 0;
        SideModel before;
        int budget = 0;
    };
    Undo undo[2];
    // ... taken back when, before the first wave a lock can start has come (Timing::landFrames and checkFrames after it),
    // a clear reading shows the whole field the pair lay over and the pair elsewhere - a piece at rest that is not where
    // it lay, or the pair seen whole in hand otherwise - with no reading since the lock that showed the pair where it
    // lay over that field: it moved on, drawn over a piece of that field in the reading the lock was taken in. (The pieces
    // of a wave blink before they go: read so, the field and the pair where it lay come back in a reading, a piece of the
    // pair missing in another, or a piece falling where the pair was not.)
    void undoFalseLock(int s, int64_t at) {
        Undo& u = undo[s];
        const SideTrack& t = tracker.side[s];
        if (!u.on) return;
        if (tracker.spawned[s] || t.pairs != u.pairs || at - u.at > tracker.timing.landFrames + tracker.timing.checkFrames ||
            (t.clear && contains(t.resting, shown(u.before.with)))) {
            u.on = false;
            return;
        }
        const bool inHand = t.inHand && t.pair.seen && !t.pair.axisHidden && !t.pair.childHidden && juraic::placementId(t.pair.at.placement()) != juraic::placementId(u.before.at);
        if (!t.clear || !contains(t.resting, shown(u.before.base)) || (contains(shown(u.before.with), t.resting) && !inHand)) return;
        model[s] = u.before;
        notLying(model[s]);
        SideModel& o = model[1 - s];
        o.budget = std::max(0, o.budget - u.budget);
        --placements;
        u.on = false;
    }

    // What recover needs of a side as it was before a reading: its pairs, and the colours of the pair in hand and the
    // field it appeared over.
    struct Before {
        int pairs = 0;
        juraic::Pair colors{};
        juraic::GameField under;
    };
    static Before before(const SideTrack& t) { return {t.pairs, t.colors, t.under}; }

    // Side s runs no chain, so that what it sent is sure to fall: its pieces stand still, or it has a pair in hand, or its
    // last pair has come to rest and makes none - neither read as still for some pictures.
    bool chainOver(int s) const {
        const SideModel& m = model[s];
        return tracker.still(s) || (tracker.side[s].inHand && !m.running) || (m.known && m.landing.pair == tracker.side[s].pairs && !m.landing.chains);
    }

    // The run of the other side (SideModel::run) is of the frame of the last reading; the AI is shown it at the frame `at`
    // its own side is of: played on to it as far as the game's frames alone decide it - its split, its landing, the
    // waves of its chain, garbage falling -, not into what the pictures have not shown yet (the garbage that falls after
    // it, its columns and how much, and the pair after it): there it stays as in the frame before, and how long ago that
    // was is told with it (Observation::overdue).
    void complete(juraic::ai::Observation& o, int64_t at) const {
        for (int s = 0; s < 2; ++s) {
            juraic::Player& p = o.player[s];
#if JURAIC_REALGAME_MEMORY
            const auto ownBefore=p.field;
            const bool currentOwn=s==o.me && p.moves==tracker.side[s].pairs-1 && (p.phase==juraic::Phase::Control || p.phase==juraic::Phase::Next);
#endif
            p.field = withHidden(p.field, model[s].core.field); // (the 13th and 14th rows as the moves followed put them)
            o.unsure13[s] = uint8_t(model[s].unsure | model[s].alike);
            o.unsure14[s] = uint8_t(model[s].unsure14 | model[s].alike14);
            const bool running = s != o.me && model[s].running;
            const auto& side = tracker.side[s];
            // Contact alone does not show a down press or the end of the lock delay.
            o.lockTimeUnknown[s] = s != o.me && side.pairs > 0 && !running &&
                                   (!side.clear || (side.inHand && pairLying(side.lastSeen, side.under)) ||
                                    (!side.inHand && model[s].followed < side.pairs - 1));
            if (running) {
                const juraic::Player run = runTo(model[s], at, o.overdue[s]);
                // (garbage falling: its columns are the screen's - those of a row not filled are a guess in the run)
                if (run.phase != juraic::Phase::Garbage) p.field = run.field;
                p.phase = run.phase, p.wait = run.wait, p.chain = run.chain, p.wave = run.wave, p.placed = run.placed;
                // (the points as they stand in that frame of the run: those of the waves still to come, and an all-clear
                //  bonus its end gives, are not in them yet - Duel plays those waves on)
                if (model[s].known) p.scoring = run.scoring;
            } else if (s != o.me && p.phase != juraic::Phase::Control && landed(s)) {
                // (its pair lies: the landing and the next pair counted from the picture it came to rest in, not from the
                //  last in which its pieces read otherwise - observeWith -; one that makes a chain, not past the landing)
                const SideModel::Landing& l = model[s].landing;
                const int64_t shownAt = std::max(at, tracker.frame);
                p.field = l.field;
                if (l.chains) {
                    const int left = tracker.timing.lockToCheck(l.split, l.lockY) - int(shownAt - l.since);
                    p.phase = juraic::Phase::Land, p.wait = std::max(1, left), o.overdue[s] = p.wait - left;
                } else {
                    // (its split, its landing and the garbage that falls after it, in the frames of the game)
                    SideModel m = model[s];
                    m.lyingSince = l.since;
                    startRun(m, m.core.scoring, tracker.frame, s);
                    const juraic::Player run = m.running ? runTo(m, at, o.overdue[s]) : m.run;
                    // (the garbage falling, or fallen: its columns are the screen's)
                    if (run.field.f.count() > l.field.f.count()) p.field = withHidden(tracker.side[s].resting, run.field);
                    if (byFrames(run.phase)) p.phase = run.phase, p.wait = run.wait, p.placed = run.placed;
                    else p.phase = juraic::Phase::Next, p.wait = std::max(1, run.wait - int(shownAt - m.runAt));
                }
            }
            p.incoming = {};
            (chainOver(1 - s) ? p.incoming.confirmed : p.incoming.pending) = notice[s];
            if (model[s].known && !running) p.scoring = model[s].core.scoring;
#if JURAIC_REALGAME_MEMORY
            if(s==o.me && memoryCurrent_){
                // The input engine may already have locked this pair (including an entirely hidden
                // placement). A fresh earlier picture is still not the base of that future state.
                if(const auto* field=memoryField(s);currentOwn && field && shown(ownBefore)==shown(*field))p.field=*field;
                else p.field=ownBefore;
            } else if (const auto* field = memoryRestingField(s); field && shown(p.field) == shown(*field)) {
                p.field = *field;
                o.unsure13[s] = o.unsure14[s] = 0;
            }
#endif
        }
    }

    // The run of `m` played on from its frame to the frame `at` (complete): only through the phases the game's frames
    // alone decide. (Before its frame: as it is.) overdue: the frames it stopped before `at`.
    juraic::Player runTo(const SideModel& m, int64_t at, int& overdue) const {
        juraic::Player run = m.run;
        const juraic::Tsumo none;
        overdue = 0;
        for (int64_t g = m.runAt; g < at; ++g) {
            juraic::Player next = run;
            juraic::Incoming nobody;
            juraic::advancePlayer(next, nobody, 0, none, rules, tracker.timing, tracker.roundFrame(g));
            if (!byFrames(next.phase)) {
                overdue = int(at - g);
                break;
            }
            run = next;
        }
        return run;
    }

public:
    // The phases in which nothing but the game's frames decides what comes next (no button, no pair, no garbage yet to be
    // decided): a piece splitting off, a landing, the waves of a chain, garbage falling.
    static bool byFrames(juraic::Phase p) {
        return p == juraic::Phase::Split || p == juraic::Phase::Land || p == juraic::Phase::Wave || p == juraic::Phase::Garbage;
    }
    // `read` (the twelve rows the screen shows) with the pieces of `game` in the rows it does not show where they can
    // rest: in the 13th row of a column read twelve high, and in the 14th row.
    static juraic::GameField withHidden(const juraic::GameField& read, const juraic::GameField& game) {
        juraic::GameField g = read;
        int h[juraic::W];
        read.heights(h);
        for (int x = 0; x < juraic::W; ++x)
            if (h[x] == 12 && game.f.get(x, 12) != juraic::EMPTY) g.f.set(x, 12, game.f.get(x, 12));
        g.row14 = game.row14;
        return g;
    }
    // Run the following pair on each possible base. A chain can expose a colour below the ceiling.
    void narrowHidden(int s, const juraic::GameField& read, juraic::Pair colors, int64_t at) {
        if (!colors.axis || !colors.child) return;
        SideModel& m = model[s];
        std::optional<juraic::GameField> first;
        uint8_t different = 0, different14 = 0;
        const auto consider = [&](const juraic::GameField& base, int id) {
            const auto pos = juraic::placement(id);
            if (!fitsOn(base, pos)) return;
            auto core = m.core;
            juraic::Incoming other;
            move(core, other, base, pos, colors, at);
            if (!(shown(core.field) == read)) return;
            if (!first) first = core.field;
            else hiddenDifferences(*first, core.field, different, different14);
        };
        const Told* reported = toldOf(s, m.hiddenPair - 1);
        if (reported) for (const auto& base : m.hiddenBases) consider(base, juraic::placementId(reported->at));
        if (!first) {
            // Keep the original base order when the report cannot explain the picture.
            for (const auto& base : m.hiddenBases)
                for (int id = 0; id < juraic::PLACEMENTS; ++id) consider(base, id);
        }
        if (!first) return;
        m.core.field = *first;
        m.unsure = different;
        m.unsure14 = different14;
    }

    static void hiddenDifferences(const juraic::GameField& a, const juraic::GameField& b,
                                  uint8_t& row13, uint8_t& row14) {
        for (int x = 0; x < juraic::W; ++x) {
            if (a.f.get(x, 12) != b.f.get(x, 12)) row13 |= uint8_t(1u << x);
            if (a.row14[size_t(x)] != b.row14[size_t(x)]) row14 |= uint8_t(1u << x);
        }
    }
    // ... and the twelve rows of `g` alone.
    static juraic::GameField shown(const juraic::GameField& g) {
        juraic::GameField s;
        for (int i = 0; i < 3; ++i) s.f.plane[size_t(i)] = g.f.plane[size_t(i)] & juraic::MASK_12;
        return s;
    }
    // `read` is `game` with garbage above it, or nothing more.
    static bool fits(const juraic::GameField& read, const juraic::GameField& game) {
        if (!contains(read, game)) return false;
        int h[juraic::W], r[juraic::W];
        game.heights(h);
        read.heights(r);
        for (int x = 0; x < juraic::W; ++x)
            for (int y = h[x]; y < r[x]; ++y)
                if (read.f.get(x, y) != juraic::GARBAGE) return false;
        return true;
    }
    // The pieces of garbage in the twelve rows of `read`.
    static int garbageShown(const juraic::GameField& read) {
        int n = 0;
        for (int x = 0; x < juraic::W; ++x)
            for (int y = 0; y < 12; ++y) n += read.f.get(x, y) == juraic::GARBAGE;
        return n;
    }
    // The columns of `read` twelve high.
    static uint8_t twelveHigh(const juraic::GameField& read) {
        int h[juraic::W];
        read.heights(h);
        uint8_t columns = 0;
        for (int x = 0; x < juraic::W; ++x)
            if (h[x] == 12) columns |= uint8_t(1u << x);
        return columns;
    }
    // `read` over `before` with garbage fallen on it since (fits): withHidden, and in the 13th row of a column read twelve
    // high the garbage that reached it as far as the screen tells. Garbage falls as many pieces on every column, the rest
    // one each on as many others (game/turn.h dropGarbage; `most`: the most on every column, Rules::maxGarbagePerDrop / W),
    // up to the 13th row: a column not read twelve high shows how many fell on it, as many as on every column or one more.
    // `unsure`: the columns read twelve high whose 13th row is a guess (garbage when as many as every column took can
    // have reached it).
    static juraic::GameField withGarbage(const juraic::GameField& read, const juraic::GameField& before, int most, uint8_t& unsure) {
        juraic::GameField g = withHidden(read, before);
        unsure &= twelveHigh(read);
        int was[juraic::W], now[juraic::W];
        before.heights(was);
        read.heights(now);
        int lo = 0, hi = most; // the pieces every column took
        for (int x = 0; x < juraic::W; ++x)
            if (now[x] < 12) lo = std::max(lo, now[x] - was[x] - 1), hi = std::min(hi, now[x] - was[x]);
        if (lo > hi) return g; // (not garbage as the game lets it fall)
        for (int x = 0; x < juraic::W; ++x) {
            if (now[x] != 12 || was[x] > 12 || g.f.get(x, 12) != juraic::EMPTY) continue;
            const int need = 13 - was[x]; // (the pieces that put one into the 13th row)
            if (hi >= need) g.f.set(x, 12, juraic::GARBAGE);
            if (lo < need && hi + 1 >= need) unsure |= uint8_t(1u << x);
            else unsure &= uint8_t(~(1u << x));
        }
        return g;
    }

private:
    // The move of side s with the pair put at p over `base`: the chain, the garbage sent and offset (into `core` and
    // `other`, the garbage above the other field).
    juraic::TurnResult move(juraic::PlayerCore& core, juraic::Incoming& other, const juraic::GameField& base, juraic::Placement p,
                            juraic::Pair colors, int64_t at) const {
        core.field = base;
        juraic::place(core.field, p, colors);
        juraic::TurnResult result;
        juraic::resolveChain(core, other, rules, tracker.timing, tracker.roundFrame(at), result);
        return result;
    }

    // The pieces of side s since its pair appeared: the pair lying where it would be locked (which of the placements of
    // the game makes them: the field it appeared over - with the pieces of the rows the screen does not show - and the
    // pair, in the twelve rows the screen shows: two pieces more, or one when the other is in the 13th or 14th row),
    // or locked.
    void find(int s, int64_t at) {
        const SideTrack& t = tracker.side[s];
        SideModel& m = model[s];
        // (one piece more when the other went into the 13th or 14th row, which the screen does not show)
        const int more = t.resting.f.count() - t.under.f.count();
        if (t.lastSeen.seen && t.lastSeenAt >= t.spawnedAt && !t.lastSeen.axisHidden && !t.lastSeen.childHidden) m.whole = t.lastSeen, m.wholeAt = t.lastSeenAt, m.wholePair = t.pairs;
        if (more > 0 && contains(t.resting, t.under) && (m.restPair != t.pairs || (m.wholePair == t.pairs && m.restAt <= m.wholeAt))) m.restPair = t.pairs, m.restAt = at;
        // A pair last pictured with its axis above its child can turn and
        // cross a stack of twelve with both pieces hidden. A newly visible axis
        // just beyond the stack favors a split over a second turn into an
        // upright landing. Keep the hint through noise from the split animation.
        if (!t.inHand && !t.pair.seen && t.lastSeen.axisHidden && t.lastSeen.at.dir == juraic::DOWN &&
            at - t.lastSeenAt <= 2 * tracker.timing.moveFrames + 2) {
            const SideRead& read = tracker.last.side[s];
            const int from = t.lastSeen.at.x;
            for (const int dx : {-1, 1}) {
                const int x = from + 2 * dx, bridge = from + dx;
                if (x < 0 || x >= juraic::W || read.point[x][24] != HIDDEN || read.point[bridge][24] != HIDDEN ||
                    t.under.f.get(bridge, 11) == juraic::EMPTY || t.under.f.get(x, 10) == juraic::EMPTY ||
                    t.under.f.get(x, 11) != juraic::EMPTY || t.resting.f.get(x, 11) != t.colors.axis) continue;
                const juraic::Placement p{uint8_t(x), dx > 0 ? juraic::LEFT : juraic::RIGHT};
                m.hiddenSplit = juraic::placementId(p), m.hiddenSplitSeenAt = t.lastSeenAt;
            }
        }
        // The pair seen whole in the twelve rows, one piece of it at rest - or a piece of a colour shown in the air above
        // the pieces at rest: the other is in the air over a lower column (turned on the ground, to split as it locks),
        // not in the 13th row. A pair lying is taken out of it when two readings in a row show so (a light beginning over
        // the field, or the first picture of its chain, showed pieces in the air in one picture, and the lying pair was
        // lost). Not once the window has moved on: the next pair, about to appear, is seen where pairs appear before it
        // is counted. (Taken as lying so, on the real game, the down button was let go: a turn on its way lifted one
        // pair into the air, and another, turned out of the 13th row, lay 28 frames before it locked.)
        const bool whole = t.inHand && t.pair.seen && !t.pair.childHidden && !t.pair.axisHidden;
        const bool coming = seen[s].movedForNext(tracker.pairGap);
        // If the last seen upright pair has come to rest at the very top, its
        // child remains hidden. Colours elsewhere in the landing animation
        // are not evidence of a second piece of that pair still in the air.
        const int lastAxis = t.lastSeen.at.x;
        const bool uprightAtTop = more == 1 && !t.inHand && t.lastSeen.seen && t.lastSeen.childHidden &&
            t.lastSeen.at.dir == juraic::UP && t.lastSeen.at.y == 11 && at - t.lastSeenAt <= 3 &&
            tracker.last.side[s].point[lastAxis][24] == HIDDEN &&
            t.under.f.get(lastAxis, 10) != juraic::EMPTY && t.under.f.get(lastAxis, 11) == juraic::EMPTY &&
            t.resting.f.get(lastAxis, 11) == t.colors.axis;
        m.inAir = more == 1 && contains(t.resting, t.under) &&
            (whole || (!uprightAtTop && !coming && colouredAbove(tracker.last.side[s], t.resting) > 0)) ? m.inAir + 1 : 0;
        if ((more == 2 || more == 1) && contains(t.resting, t.under)) {
            const bool was = m.lying && m.index == t.pairs - 1;
            const bool lain = was && t.resting == m.with;
            if (m.inAir >= (was ? 2 : 1)) {
                notLying(m);
                return;
            }
            const juraic::GameField seen = shown(t.resting);
            // (the placement the caller told for this pair - tell -, when it shows the twelve rows as they are read)
            const Told* toldNow = toldOf(s, t.pairs - 1);
            const int toldId = toldNow ? juraic::placementId(toldNow->at) : -1;
            // (`on`: the field the placement is put on - for the placement told, where the pair does not fit on `base`,
            //  `base` with nothing in the 13th and 14th rows of its axis's column, then of its child's too: the game
            //  locked it there, so those cells were empty, a piece taken there for a pair found elsewhere or garbage
            //  guessed. Rejected so, the placement told was taken for another, in rounds drawn with garbage)
            // (`part`: the twelve rows so show all of it but one piece - the pair read before it is all at rest, a piece
            //  of it still falling)
            const auto showsSeen = [&](const juraic::GameField& base, int id, juraic::Pair colors, juraic::GameField& on, bool part = false) {
                if (id < 0) return false;
                const juraic::Placement p = juraic::placement(id);
                on = base;
                bool fits = id == toldId ? fitsOn(on, p) : (juraic::legalPlacements(base) >> id & 1) != 0;
                for (int k = 0; k < 2 && !fits && id == toldId; ++k) {
                    const int x = k ? p.childX() : p.x;
                    on.f.set(x, 12, juraic::EMPTY), on.row14[size_t(x)] = juraic::EMPTY;
                    fits = fitsOn(on, p);
                }
                if (!fits) return false;
                juraic::GameField g = on;
                juraic::place(g, p, colors);
                return part ? contains(shown(g), seen) && shown(g).f.count() == seen.f.count() + 1 : shown(g).f == seen.f;
            };
            juraic::GameField on;
            // (the caller telling where it locked each pair - it told the pair before -, a pair it has not told yet is not
            //  taken lying from the screen alone: two pieces read at rest before its engine locked a pair were taken for
            //  it, the pair then put out of sight elsewhere was never found, and the piece it left in the 14th row was
            //  missing from the field followed, in rounds drawn with garbage)
            if (toldId < 0 && toldOf(s, t.pairs - 2)) {
                notLying(m);
                return;
            }
            if (lain) {
                // (found lying elsewhere before the caller told where it locked the pair: taken again so)
                if (toldId >= 0 && toldId != juraic::placementId(m.at) && showsSeen(m.base, toldId, m.colors, on)) take(s, on, toldId, m.colors, was, at);
                return;
            }
            // The pair lying with both pieces shown, read with one of them missing (a piece that moves drawn over it):
            // still where it lay, unless the screen shows it so in the reading after too (its other piece in the 13th
            // row). Taken from one picture, a placement into the 13th row would keep a piece the game does not have.
            if (more == 1 && m.lying && m.index == t.pairs - 1 && m.with.f.count() - t.under.f.count() == 2 && contains(m.with, t.resting) && at == t.changedAt)
                return;
            const juraic::GameField base = withHidden(t.under, m.core.field);
            int found = -1;
            juraic::Pair foundColors{};
            juraic::GameField foundOn;
            for (juraic::Cell child = 0; child <= juraic::MAX_COLORS && !(found >= 0 && found == toldId); ++child) {
                if (child && t.colors.child) break; // (a child not seen: each colour)
                const juraic::Pair colors{t.colors.axis, t.colors.child ? t.colors.child : child};
                if (!colors.child) continue;
                if (showsSeen(base, toldId, colors, on)) {
                    found = toldId, foundColors = colors, foundOn = on;
                    break;
                }
                for (int id = 0; id < juraic::PLACEMENTS && found < 0; ++id)
                    if (showsSeen(base, id, colors, on)) found = id, foundColors = colors, foundOn = on;
            }
            // (read with a piece of the pair still falling - lying across two columns, its child splitting down the
            //  lower -, the placement told, of which the twelve rows show all but that piece, rather than another that
            //  shows them as read: taken so, a pair lying across the second and third columns was found standing on the
            //  third, its axis in the 13th row, and locked so as garbage came, in rounds drawn with garbage; seen whole
            //  before it locks, a placement told otherwise than the game put the pair is found again as the screen shows)
            bool partialHint = false;
            for (juraic::Cell child = 0; child <= juraic::MAX_COLORS && toldId >= 0 && found != toldId; ++child) {
                if (child && t.colors.child) break;
                const juraic::Pair colors{t.colors.axis, t.colors.child ? t.colors.child : child};
                if (colors.child && showsSeen(base, toldId, colors, on, true)) {
                    found = toldId, foundColors = colors, foundOn = on;
                    partialHint = true;
                }
            }
            // Some layouts expose the lower half of row 13. A positive colour at
            // rest there distinguishes landings that have the same twelve full rows.
            // Preserve the told placement and the original guess if none fits the fringe.
            if (found >= 0 && !(seen.f == t.resting.f)) {
                const auto fitsFringe = [&](int id, juraic::Pair colors, juraic::GameField candidate) {
                    juraic::place(candidate, juraic::placement(id), colors);
                    return contains(candidate, t.resting);
                };
                bool matched = fitsFringe(found, foundColors, foundOn);
                const bool keepPosition = found == toldId;
                const int first = keepPosition ? toldId : 0;
                const int last = keepPosition ? toldId + 1 : juraic::PLACEMENTS;
                const auto known = t.colors.child;
                for (juraic::Cell child = known ? known : 1; child <= (known ? known : juraic::MAX_COLORS) && !matched; ++child) {
                    const juraic::Pair colors{t.colors.axis, child};
                    for (int id = first; id < last; ++id) {
                        if (showsSeen(base, id, colors, on, partialHint) && fitsFringe(id, colors, on)) {
                            found = id, foundColors = colors, foundOn = on;
                            matched = true;
                            break;
                        }
                    }
                }
            }
            // Two placements may leave the twelve rows alike, one with a piece of the pair in the 13th row (lying across a
            // column twelve high and one eleven high, its child split down onto the lower; standing on the lower, its axis
            // kicked up): not one the pair seen whole in hand last cannot reach, a turn and a move per frame at most, by the frame a piece more
            // was first read at rest (the game's controller: its moves and turns as stepPair makes them). Not when it was
            // read at rest as it was seen: a pair seen standing, its axis in the 13th row, moved on there out of sight.
            const int64_t budget = m.restPair == t.pairs && m.wholePair == t.pairs ? m.restAt - m.wholeAt : -1;
            if (found >= 0 && toldId < 0 && budget > 0 && budget <= PRESSES_MOST) {
                const std::array<int, juraic::PLACEMENTS> steps = presses(m.whole.at, base, tracker.timing, false);
                const auto reached = [&](int id) { return steps[size_t(id)] >= 0 && steps[size_t(id)] <= budget; };
                if (!reached(found)) {
                    juraic::GameField was = foundOn;
                    juraic::place(was, juraic::placement(found), foundColors);
                    for (int id = 0; id < juraic::PLACEMENTS; ++id) {
                        if (!reached(id) || !showsSeen(base, id, foundColors, on)) continue;
                        juraic::GameField candidate = on;
                        juraic::place(candidate, juraic::placement(id), foundColors);
                        if (candidate == was || !(seen.f == t.resting.f || contains(candidate, t.resting))) continue;
                        found = id, foundOn = on;
                        break;
                    }
                }
            }
            if (found >= 0 && toldId < 0 && more == 1 && m.hiddenSplit >= 0 &&
                m.hiddenSplitSeenAt == t.lastSeenAt && juraic::placement(found).dir == juraic::UP &&
                showsSeen(base, m.hiddenSplit, foundColors, on)) {
                found = m.hiddenSplit, foundOn = on;
            }
            // (the columns whose hidden rows another placement of the pair, one it can have come to, would leave otherwise with the
            //  twelve rows alike: a guess)
            m.alike = m.alike14 = 0;
            if (found >= 0 && toldId < 0 && more == 1) {
                const bool counted = budget > 0 && budget <= PRESSES_MOST;
                const std::array<int, juraic::PLACEMENTS> steps = counted ? presses(m.whole.at, base, tracker.timing, true) : std::array<int, juraic::PLACEMENTS>{};
                juraic::GameField put = foundOn;
                juraic::place(put, juraic::placement(found), foundColors);
                for (int id = 0; id < juraic::PLACEMENTS; ++id) {
                    if (id == found || (counted && (steps[size_t(id)] < 0 || steps[size_t(id)] > budget)) || !showsSeen(base, id, foundColors, on)) continue;
                    juraic::GameField other = on;
                    juraic::place(other, juraic::placement(id), foundColors);
                    if (!(seen.f == t.resting.f || contains(other, t.resting))) continue;
                    hiddenDifferences(put, other, m.alike, m.alike14);
                }
            }
            if (found >= 0) take(s, foundOn, found, foundColors, was, at);
            else notLying(m);
        } else if (m.lying) {
            // Locked: the pieces under it changed (its chain), or more came above them (garbage). Otherwise it is moving
            // still (lifted, or half over a lower column). (Pieces under it read otherwise may be the pair moving on,
            // drawn over them: undoFalseLock.)
            if (t.resting.f.count() > shown(m.base).f.count() + 2) lock(s, at);
            else if (!contains(t.resting, shown(m.base))) {
                const SideModel before = m;
                const int budget = model[1 - s].budget;
                lock(s, at);
                undo[s] = {true, t.pairs, at, before, model[1 - s].budget - budget};
            } else notLying(m);
        }
    }
    // The pair in hand of side s found lying at the placement `id` over `base` (`was`: found lying before).
    void take(int s, const juraic::GameField& base, int id, juraic::Pair colors, bool was, int64_t at) {
        const SideTrack& t = tracker.side[s];
        SideModel& m = model[s];
        SideModel::Landing& landing = m.landing;
        const bool on = landing.pair == t.pairs && (was || at - landing.seen <= LANDING_LOST);
        if (!on) landing.pair = t.pairs, landing.since = restedAt(m, base, juraic::placement(id), at);
        landing.seen = at;
        if (!was) m.lyingSince = landing.since;
        m.lying = true, m.index = t.pairs - 1, m.at = juraic::placement(id), m.colors = colors, m.base = base, m.with = t.resting;
        juraic::PlayerCore core = m.core;
        juraic::Incoming other{0, notice[1 - s]};
        core.incoming = {0, notice[s]};
        const juraic::TurnResult r = move(core, other, m.base, m.at, m.colors, at);
        m.sends = r.sent + (r.chains ? downGarbage(m.downMost + downMost(r.placed), at) : 0);
        // (a placement that splits: its piece falls apart only after the pair has rested a while as it locked, which
        //  the screen shows as the pair lying - shown splitting from the frame it was found so)
        juraic::GameField after = m.base;
        const juraic::PlaceResult put = juraic::place(after, m.at, m.colors);
        landing.field = after, landing.split = put.split, landing.lockY = put.lockY, landing.chains = r.chains > 0;
        const bool splits = put.split > 0;
        if (splits && !(m.running && m.lyingRun && m.runId == id)) m.lyingRun = true, m.runId = id, startRun(m, m.core.scoring, at);
        else if (!splits) notLying(m, false);
    }
    // A pair in hand found lying at `p` over `base` in the picture `at`: the picture it came to rest in - before `at` when it
    // came down half a cell a picture as it was last seen, over that placement, and had to be there by then.
    static int64_t restedAt(const SideModel& m, const juraic::GameField& base, juraic::Placement p, int64_t at) {
        const SideModel::Falling& f = m.fallingFrom;
        if (f.pair != m.landing.pair || !f.fast) return at;
        // (in the same columns: a pair of one colour is found either way round)
        int ax, ah, cx, ch, h[juraic::W];
        pairHalves(f.pose, ax, ah, cx, ch);
        base.heights(h);
        if (std::min(ax, cx) != std::min(int(p.x), p.childX()) || std::max(ax, cx) != std::max(int(p.x), p.childX())) return at;
        const int halves = std::min(ah, ch) - 2 * std::max(h[ax], h[cx]);
        return halves > 0 ? std::min(at, f.at + halves) : at;
    }
    // After each reading of side s, before the pair is looked for (find): the pair seen in the air.
    void watchLanding(int s, int64_t at) {
        const SideTrack& t = tracker.side[s];
        SideModel& m = model[s];
        if ((m.lying && !t.clear) || !t.inHand || !t.pair.seen || pairLying(t.pair, t.under)) return;
        if (m.landing.pair == t.pairs) m.landing.pair = -1; // (lifted, or moved off what it lay on)
        SideModel::Falling& f = m.fallingFrom;
        const juraic::PairControl& now = t.pair.at;
        const auto halves = [](const juraic::PairControl& p) { return 2 * p.y + (p.upper ? 1 : 0); };
        f.fast = f.pair == t.pairs && at > f.at && halves(f.pose) - halves(now) == at - f.at;
        f.pair = t.pairs, f.at = at, f.pose = now;
    }
    // The pair of side s lies, the pictures of its pieces squashed among them (SideModel::landing).
    static constexpr int LANDING_LOST = 4; // (readings that show it not, in a row: two squashed, one of them left out)
    bool landed(int s) const {
        const SideModel& m = model[s];
        return m.known && !m.running && m.landing.pair == tracker.side[s].pairs && tracker.frame - m.landing.seen <= LANDING_LOST;
    }
    // The pair before the new one of side s, never found, was put where the caller told (tell), out of sight: there it
    // leaves the twelve rows the screen shows as they were.
    void outOfSight(int s, const Before& before, int64_t at) {
        SideModel& m = model[s];
        // (its child seen above the screen at most: its colours as the windows showed them)
        const juraic::Pair colors = tracker.knows(s, before.pairs - 1) ? tracker.pairOf(s, before.pairs - 1) : before.colors;
        if (!colors.axis || !colors.child) return;
        const juraic::GameField base = withHidden(before.under, m.core.field);
        const juraic::Placement p = toldOf(s, before.pairs - 1)->at;
        if (!fitsOn(base, p)) return;
        juraic::GameField g = base;
        juraic::place(g, p, colors);
        if (!(shown(g) == shown(base))) return;
        m.base = base, m.at = p, m.colors = colors, m.index = before.pairs - 1, m.lyingSince = -1;
        lock(s, at);
    }
    // Pairs of side s found neither lying nor locked as the next appeared - the pair in hand before, and those Tracker
    // counted put unseen after it -, one or two, their colours known: put as the game can have put them over the field
    // the first appeared over (with the pieces of the rows the screen does not show), without a chain, so that the twelve
    // rows are those the screen shows (garbage may have come above them). Taken when every such way leaves the 13th and
    // 14th rows alike, or as the caller told the last of them (tell); else the columns twelve high whose 13th or 14th row
    // the ways leave otherwise are unsure. (Taken from the screen, the pieces such pairs put into those rows were lost: a
    // pair put upright into the 13th and 14th rows of a column twelve high as the next pair appeared, and one the engine
    // had put elsewhere, half in the 13th row, of which a chain let the piece fall where the field followed had none.)
    // True when they were taken.
    bool unseen(int s, const Before& before, int64_t at) {
        const SideTrack& t = tracker.side[s];
        SideModel& m = model[s];
        // (the field followed is that the pair in hand before appeared over, or with it put, if it was found)
        const int first = m.followed >= before.pairs - 1 ? m.followed + 1 : before.pairs - 1, last = t.pairs - 2, n = last - first + 1;
        if (n < 1 || n > 2 || first < 0) return false;
        juraic::Pair colors[2];
        for (int i = 0; i < n; ++i) {
            const int pair = first + i;
            colors[i] = tracker.knows(s, pair) ? tracker.pairOf(s, pair) : pair == before.pairs - 1 ? before.colors : juraic::Pair{};
            if (!colors[i].axis || !colors[i].child) return false;
        }
        struct Way {
            juraic::GameField field;
            int last, previous;
        };
        std::vector<Way> ways;
        const auto put = [&](auto& self, const juraic::GameField& on, int i, int id, int previous) -> void {
            if (i == n) {
                if (fits(t.under, shown(on))) ways.push_back({on, id, previous});
                return;
            }
            const Told* told = toldOf(s, first + i);
            for (int next = 0; next < juraic::PLACEMENTS; ++next) {
                const juraic::Placement p = juraic::placement(next);
                if (!fitsOn(on, p) || (!told && !comesTo(on, p, m.unsure))) continue;
                juraic::PlayerCore core = m.core;
                juraic::Incoming other;
                if (move(core, other, on, p, colors[i], at).chains) continue;
                self(self, core.field, i + 1, next, id);
            }
        };
        put(put, m.core.field, 0, -1, -1);
        if (ways.empty()) return false;
        // Use a reported lock only when it leaves a possible explanation of the picture.
        for (int pair = last; pair >= first; --pair) {
            const Told* said = toldOf(s, pair);
            if (!said) continue;
            const int id = juraic::placementId(said->at);
            const auto matches = [&](const Way& w) { return (pair == last ? w.last : w.previous) == id; };
            if (std::any_of(ways.begin(), ways.end(), matches))
                std::erase_if(ways, [&](const Way& w) { return !matches(w); });
        }
        uint8_t otherwise = 0, different14 = 0;
        for (const Way& w : ways) hiddenDifferences(w.field, ways[0].field, otherwise, different14);
        if (otherwise || different14) {
            if (!m.unsure && !m.unsure14 && !m.fell && !m.falling && n == 1 &&
                std::all_of(ways.begin(), ways.end(), [&](const Way& w) { return shown(w.field) == t.under; })) {
                m.hiddenBases.clear();
                for (const Way& w : ways) m.hiddenBases.push_back(w.field);
                m.hiddenPair = t.pairs;
            }
            m.unsure14 |= different14;
            m.unsure |= uint8_t(otherwise & twelveHigh(t.under));
            return false;
        }
        m.core.field = ways[0].field;
        m.followed = last, m.placed = juraic::placement(ways[0].last), m.chains = 0, m.lying = false, m.lyingSince = -1;
        m.downMost += n * (12 + tracker.timing.dropLockPoints + tracker.timing.dropLandPoints);
        placements += n;
        return true;
    }
    // A pair fits on `g` at `p`: its pieces on cells that are empty, its axis below the 14th row. (A placement told
    // where the game locked a pair: the moves of the game reach placements legalPlacements does not have - one lying
    // across two columns twelve high, its child in the 13th row of the one beside, was found upright as no other fitted.)
    static bool fitsOn(const juraic::GameField& g, juraic::Placement p) {
        const auto pieces = [](const juraic::GameField& f) {
            int n = f.f.count();
            for (const juraic::Cell c : f.row14) n += c != juraic::EMPTY;
            return n;
        };
        if (p.x >= juraic::W || p.childX() < 0 || p.childX() >= juraic::W) return false;
        juraic::GameField after = g;
        const juraic::PlaceResult r = juraic::place(after, p, juraic::Pair{1, 2});
        return r.axisY < juraic::ROW_14 && pieces(after) == pieces(g) + 2;
    }
    // A pair can come to lie at `p` on `g`: its axis never enters the 14th row, so that it is no higher than the 13th where the
    // pair lies and in every column on the way there. (The columns `unsure` as high as they are read: twelve.)
    static bool comesTo(const juraic::GameField& g, juraic::Placement p, uint8_t unsure) {
        int h[juraic::W];
        g.heights(h);
        for (int x = 0; x < juraic::W; ++x)
            if (unsure >> x & 1) h[x] = std::min(h[x], 12);
        const int lies = p.dir == juraic::DOWN ? h[p.x] + 1 : std::max(h[p.x], h[p.childX()]);
        if (lies >= juraic::ROW_14) return false;
        for (int x = std::min(int(p.x), juraic::SPAWN_X); x <= std::max(int(p.x), juraic::SPAWN_X); ++x)
            if (h[x] >= juraic::ROW_14) return false;
        return true;
    }
    // The fewest frames of presses (PRESSES_MOST at most; `together`: a move and a turn may be of one frame) in which a pair at `from` over `g` reaches each placement,
    // its moves and turns as the game's controller makes them (stepPair, detail::rotate: pushed aside, kicked up from the
    // floor, turned over by two presses with both sides closed), at its height or above (-1: not within PRESSES_MOST).
    static constexpr int PRESSES_MOST = 4;
    static std::array<int, juraic::PLACEMENTS> presses(const juraic::PairControl& from, const juraic::GameField& g, const juraic::Timing& timing, bool together) {
        constexpr int MOST = PRESSES_MOST;
        std::array<int, juraic::PLACEMENTS> out;
        out.fill(-1);
        const juraic::detail::Cells c(g);
        const auto key = [](const juraic::PairControl& p) {
            const int cell = p.x * (juraic::ROW_14 + 1) + p.y;
            return ((cell * 4 + p.dir) * 2 + (p.quickWindow ? 1 : 0)) * 2 + (p.motion == juraic::PairControl::CEILING);
        };
        std::vector<bool> visited(size_t(juraic::W * (juraic::ROW_14 + 1) * 4 * 2 * 2), false);
        juraic::PairControl start = from;
        start.quickWindow = 0;
        if (start.x < 0 || start.x >= juraic::W || start.y < 0 || start.y >= juraic::ROW_14) return out;
        std::vector<juraic::PairControl> now{start}, after;
        visited[size_t(key(start))] = true;
        for (int n = 0; n <= MOST && !now.empty(); ++n) {
            after.clear();
            for (const juraic::PairControl& p : now) {
                // Count the turn while the child still overlaps a piece, before the pair settles.
                const int id = juraic::placementId(p.placement());
                if (id >= 0 && id < juraic::PLACEMENTS && out[size_t(id)] < 0) out[size_t(id)] = n;
                if (n == MOST) continue;
                const auto add = [&](const juraic::PairControl& q) {
                    if (q.x < 0 || q.x >= juraic::W || q.y < 0 || q.y >= juraic::ROW_14) return;
                    if (!visited[size_t(key(q))]) visited[size_t(key(q))] = true, after.push_back(q);
                };
                const auto sideways = [&](const juraic::PairControl& at, bool turned = false) {
                    for (const int want : {-1, 1}) {
                        if (!juraic::detail::canMove(at, c, want, turned)) continue;
                        juraic::PairControl q = at;
                        q.x = int8_t(q.x + want);
                        if (q.motion == juraic::PairControl::OVERLAP) q.motion = juraic::PairControl::NONE;
                        if (!together) q.quickWindow = 0;
                        add(q);
                    }
                };
                sideways(p);
                for (const bool clockwise : {true, false}) {
                    juraic::PairControl q = p;
                    juraic::ControlEvents e;
                    q.motion = juraic::PairControl::NONE;
                    juraic::detail::rotate(q, c, clockwise, timing, 0, false, e);
                    if (!e.rotated) q.motion = p.motion;
                    const bool stopped = e.rotated && timing.floorKickLimit &&
                                         juraic::detail::afterTurn(q, c, p.motion, e);
                    if (e.rotated || q.quickWindow != p.quickWindow) {
                        add(q);
                        if (together && !stopped) sideways(q, e.rotated);
                    }
                }
            }
            now.swap(after);
        }
        return out;
    }
    // The pair is not lying (`lying`: the flag goes too): a run begun as it was found lying is over.
    static void notLying(SideModel& m, bool lying = true) {
        if (lying) m.lying = false;
        if (m.lyingRun) m.running = m.lyingRun = false;
    }
    // `run` begun for the pair of `m` put where it lay, from the frame it was found lying (with `scoring` before it), and
    // played on to the frame `at` of the clock.
    // (s: the side, when `m` is not its model itself)
    void startRun(SideModel& m, const juraic::Scoring& scoring, int64_t at, int s = -1) const {
        juraic::Player& p = m.run;
        p = juraic::Player{};
        p.field = m.base, p.scoring = scoring;
        p.placed = juraic::place(p.field, m.at, m.colors);
        const int split = tracker.timing.splitPhase(p.placed.split, 0);
        p.phase = split ? juraic::Phase::Split : juraic::Phase::Land;
        p.wait = split ? split : tracker.timing.landFrames + tracker.timing.checkFrames;
        m.running = true, m.runAt = m.lyingSince;
        playOn(m, at, s);
    }

    // A landing hidden by an animation can be identified later by the field the next pair appears over. Only a
    // resolved chain whose visible result matches (with possible garbage above it) is accepted. Distinct placements
    // must put the same coloured pieces before resolving, or the move is ambiguous and stays unknown.
    void recover(int s, const Before& before, int64_t at) {
        SideModel& m = model[s];
        if (!before.colors.axis || !before.colors.child) return;
        const juraic::GameField base = withHidden(before.under, m.core.field);
        const juraic::GameField seen = shown(tracker.side[s].under);
        const unsigned legal = juraic::legalPlacements(base);
        int found = -1;
        juraic::GameField placed;
        for (int id = 0; id < juraic::PLACEMENTS; ++id) {
            if (!(legal >> id & 1)) continue;
            juraic::PlayerCore core = m.core;
            juraic::Incoming other;
            const juraic::TurnResult result = move(core, other, base, juraic::placement(id), before.colors, at);
            if (!result.chains || !fits(seen, shown(core.field))) continue;
            juraic::GameField candidate = base;
            juraic::place(candidate, juraic::placement(id), before.colors);
            if (found >= 0 && !(candidate == placed)) return;
            found = id, placed = candidate;
        }
        if (found < 0) return;
        m.base = base, m.at = juraic::placement(found), m.colors = before.colors, m.index = before.pairs - 1;
        lock(s, at);
    }

    // The pair of side s that lay is locked where it lay: its move as the game makes it.
    void lock(int s, int64_t at) {
        SideModel& m = model[s];
        SideModel& o = model[1 - s];
        const juraic::Scoring scoring = m.core.scoring;
        m.core.incoming = {0, notice[s]}, o.core.incoming = {0, notice[1 - s]};
        const juraic::TurnResult result = move(m.core, o.core.incoming, m.base, m.at, m.colors, at);
        // (its chain from the frame it was found lying - not one found only as the next pair appeared, whose frame is
        //  not known - and so its split, a piece falling apart, while it falls: shown landing in its next frame, the AI
        //  was told the other side had its next pair half a second sooner than it did)
        juraic::GameField after = m.base;
        const bool splits = juraic::place(after, m.at, m.colors).split > 0 && !tracker.spawned[s];
        // (and the garbage that falls on it after its move)
        const bool garbage = notice[s] > 0 && chainOver(1 - s) && !tracker.spawned[s];
        m.running = (result.chains > 0 || splits || garbage) && m.lyingSince >= 0 && m.lyingSince <= at && m.followed != m.index;
        m.lyingRun = false;
        if (m.running) startRun(m, scoring, at);
        // A reported upright lock over twelve pieces accounts for both hidden cells.
        const Told* reported = toldOf(s, m.index);
        if (reported && juraic::placementId(reported->at) == juraic::placementId(m.at) &&
            m.at.dir == juraic::UP && result.placed.childY == juraic::ROW_14 && !result.chains) {
            const auto mask = uint8_t(~(1u << m.at.x));
            m.unsure &= mask;
            m.unsure14 &= mask;
        }
        m.unsure |= m.alike, m.alike = 0;
        m.unsure14 |= m.alike14, m.alike14 = 0;
        m.followed = m.index, m.placed = m.at, m.chains = result.chains, m.lying = false, m.lyingSince = -1;
        ++placements;
        o.budget += result.sent;
        m.downMost += downMost(result.placed);
        if (result.chains) o.budget += downGarbage(m.downMost, at), m.downMost = 0;
    }
    // What the screen does not tell of the points (slack): those of the down key, carried over until a chain makes
    // garbage of them (game/turn.h playTurn) - at most a point a row from where pairs appear and those of the lock, for
    // a pair locked as `p` (in rounds drawn of X3 against X3, a chain of one sent 6 where 2 were reckoned) -, and the
    // most garbage `points` of them make more of a chain at the frame `at`, with those carried over before.
    int downMost(const juraic::PlaceResult& p) const {
        return std::max(0, 12 - p.lockY) + tracker.timing.dropLockPoints + tracker.timing.dropLandPoints;
    }
    int downGarbage(int points, int64_t at) const { return points / rules.rateAt(tracker.roundFrame(at)) + 1; }
    // The run of `m` played on to the frame `at` of the clock (no buttons): its split and landing, its chain, then the
    // garbage that falls on it; over as its next pair is due.
    void playOn(SideModel& m, int64_t at, int s = -1) const {
        const juraic::Tsumo none;
        if (s < 0) s = int(&m - model);
        while (m.running && m.runAt < at) {
            juraic::Incoming nobody;
            juraic::advancePlayer(m.run, nobody, 0, none, rules, tracker.timing, tracker.roundFrame(m.runAt));
            ++m.runAt;
            if (m.run.phase == juraic::Phase::Decide) {
                // (the garbage of its notice falls as the game drops it, once the other side's chain is over - the columns
                //  of a row not filled a guess)
                m.run.incoming = {0, chainOver(1 - s) ? notice[s] : 0};
                juraic::Rng guess(uint64_t(m.runAt), 0x6775657373);
                juraic::PlayerEvents e;
                juraic::settlePlayer(m.run, rules, tracker.timing, guess, e);
            }
            const juraic::Phase p = m.run.phase;
            if (p != juraic::Phase::Split && p != juraic::Phase::Land && p != juraic::Phase::Wave && p != juraic::Phase::Garbage) m.running = false;
        }
    }

    // The notice of side s: Tracker's (read the same for a few frames), unless more than can have been sent. (Less is
    // taken - garbage falls, chains offset it - once the side has been read clear for Tracker::noticeFrames frames:
    // under a light over 2P on the real game, the garbage of 1P's chain flying in, its notice read 0 for three frames
    // with 32 on its way, and taken so, the 37 read after it was held back as a rise of more than reckoned.)
    void takeNotice(int s, int64_t at) {
        const SideTrack& t = tracker.side[s];
        if (t.notice == notice[s]) {
            holding[s].on = false;
            return;
        }
        if (t.notice < notice[s] && at - t.unclearAt < tracker.noticeFrames) return;
        const int most = ceiling(s);
        const bool take = most < 0 || t.notice <= most;
        if (!take && (!holding[s].on || holding[s].read != t.notice)) {
            const SideModel& o = model[1 - s];
            const int sends = o.lying ? o.sends : 0, reckoned = notice[s] + model[s].budget + model[s].left + sends;
            holding[s] = {holding[s].begun + 1, true, at, t.notice, notice[s], model[s].budget + model[s].left, sends, most - reckoned};
        }
        if (!take && at - t.noticeSince + 1 < noticeLong) return;
        holding[s].on = false;
        if (!take) ++held;
        // (a rise comes of the chains that ended first; one of more than reckoned - taken as it read so for long, or as a
        //  pair of the other side lay unfound - of none of them: of a light over the notice, a 37 taken so used up a 4
        //  reckoned, and the notice of 7 read after it was held back)
        SideModel& m = model[s];
        if (const int rise = t.notice - notice[s]; rise > 0 && t.notice <= reckonedMost(s)) {
            const int fromLeft = std::min(rise, m.left);
            m.left -= fromLeft, m.budget = std::max(0, m.budget - (rise - fromLeft));
        }
        if (t.notice < notice[s]) m.falling += notice[s] - t.notice;
        else if (m.falling > 0) m.fell = m.falling, m.falling = 0;
        notice[s] = t.notice;
    }
};

} // namespace play::realgame
