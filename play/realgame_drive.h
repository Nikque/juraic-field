#pragma once
// The mode in which Juraic plays 2P of the real game (play/realgame_win.h): the AI plays one side of the real game
// through the buttons of a pad (on Windows sent as keys or by a virtual pad: play/realgame_input_win.h), frame after frame. Plain C++, tested on every system
// (tests/realgame_tests.cpp, against rounds of this program drawn, read and played through a pad that is late).
//
// The own pair is followed with the engine (game/player.h): from the frame its new pair is seen (Tracker), as the game
// moves it with the buttons sent, each taken by the game `lag` frames after it was sent. The real game shows the height
// of its pair in the frame it is in, its column from the frame after a move (the pair, between two columns, is not to be
// read in the frame it moves) and the way of its child some frames after a turn (MOVE_SHOWN, TURN_SHOWN). Every clear
// picture of the pair is checked against the engine so: when it shows the pair elsewhere (a button taken late or early,
// or not taken) the engine's pair is put where the picture shows it, the frames since are played again with the buttons
// sent for them, and the way to the placement chosen is planned again from there (ai::PlacementAgent::steer). Once the
// engine has put the pair, the down button is held until the screen shows it lying or the next pair is about to come
// (holdDown), and nothing else is pressed until the next pair is begun: as the screen shows it, as the engine foresees it
// when the screen is sure (beginEarly), or unseen when the window tells it has come (beginBlind); the AI is still shown
// every frame (an AI of a lower level sees the other side as it was some frames before: ai/pace.h).
//
// The lag and the way the two turns go are taken from the pictures: as a pair is over, the buttons that went to the pad
// for it are given to the engine from where the pair began, with each lag near the driver's and the two turns either way
// round; the one whose pair the pictures show where it is most often, over the last pairs, is the driver's from the next
// pair on (fit). So, with the pictures of the six records of the real game, 96 to 99% of the pictures of a record show
// the pair where the engine has it, each pair at its best lag nearly all of them. (A lag taken from the first picture
// that showed a move was a frame more than the game's; turns found the other way round from two such pictures in a row
// were never found so, each put right as it came, and the turns stayed the wrong way round through four records.)
#include "../ai/agent.h"
#include "../ai/pace.h"
#include "realgame_follow.h"
#if JURAIC_REALGAME_MEMORY
#include "memory/motion_sample14.h"
#endif
#include <algorithm>
#include <array>
#include <deque>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

// The notes that tell why the driver did what it did (a pair not begun early, the kind of the AI's choice and the
// garbage it saw coming, the screen unclear as a pair appeared): with JURAIC_REALGAME_REASONS (the mode of the real game
// sets it to JURAIC_REALGAME_DEBUG, so that the program's own build has none of them; on for the tests and the tools).
#ifndef JURAIC_REALGAME_REASONS
#define JURAIC_REALGAME_REASONS 1
#endif

namespace play::realgame {

// The pad is released under the same lock as the last check by its previous owner.
class PadAccess {
    std::mutex lock_;
public:
    template<class Blocked, class Send> auto send(Blocked blocked, Send write) {
        std::lock_guard<std::mutex> hold(lock_);
        return write(blocked());
    }
    template<class Change> void change(Change update) {
        std::lock_guard<std::mutex> hold(lock_);
        update();
    }
};

class Driver {
public:
    int me = 1;                               // the seat played
    const char* seatName() const { return me ? "2P" : "1P"; } // (as the notes name it)
    // A clear picture of the frame `frame` shows the pair put still in the air, its axis `height` half cells up (overdue):
    // true when it is the second of two such pictures in a row - pictures of two frames of the game, at most two frames
    // apart, the second no higher. `seenAt` and `seenHeight` keep the last such picture (-1: none). (A picture driven
    // again in a frame no picture came in is the same picture: it is not a second one.)
    static bool secondInAir(int64_t frame, int height, int64_t& seenAt, int& seenHeight) {
        const bool twice = seenAt >= 0 && frame > seenAt && frame - seenAt <= 2 && height <= seenHeight;
        if (frame != seenAt) seenAt = frame, seenHeight = height;
        return twice;
    }
    // Frames from a button sent to the frame of the game that takes it. The driver begins with it and takes the lag that
    // fits the pictures best (fit) from the next pair on, unless takeLag is false.
    int lag = 2;
    bool takeLag = true;
#if JURAIC_REALGAME_MEMORY
    int memoryPoseCorrections=0,memoryPoseSamples=0;
    int nativeRecoveryState=0,nativeRecoveries=0;
    // Evidence comes only from accepted, public images of this side's pair.
    // A new host timestamp on a frozen image is not evidence of game progress.
    void updateImageGateEvidence(const Follower& f,int64_t now){
        const auto& t=f.tracker;const auto& a=t.side[me];
        const bool valid=t.fromStart && a.pairs==pairsSeen && a.clear && a.inHand && a.pair.seen &&
            t.frame<=now+1 && now-t.frame<=4 && a.colors.axis && a.colors.child;
        imageGateCurrent_=valid;
        if(!valid || t.frame==imageGateFrame_)return;
        const bool same=imageGatePair_==a.pairs && imageGateColors_.axis==a.colors.axis && imageGateColors_.child==a.colors.child;
        if(imageGateFrame_>=0 && t.frame>imageGateFrame_ && t.frame-imageGateFrame_<=4){
            const bool moved=same && (imageGateAt_.x!=a.pair.at.x || imageGateAt_.y!=a.pair.at.y ||
                imageGateAt_.upper!=a.pair.at.upper || imageGateAt_.dir!=a.pair.at.dir);
            const bool appeared=a.pairs==imageGatePair_+1 && a.spawnedAt>imageGateFrame_;
            if(moved || appeared)imageGateProgress_=t.frame;
        }
        imageGatePair_=a.pairs;imageGateFrame_=t.frame;imageGateAt_=a.pair.at;imageGateColors_=a.colors;
    }
    bool imageGateReady(int64_t now)const{
        return nativeFallbackPair_==pairsSeen && imageGateCurrent_ && imageGatePair_==pairsSeen &&
            imageGateFrame_<=now+1 && now-imageGateFrame_<=4 && imageGateProgress_<=now+1 && now-imageGateProgress_<=12;
    }
    int inputGateReasons(int64_t now,bool enabled,bool bound,bool advancing,uint64_t nativePair,bool nativeFresh,bool holdNothing){
        nativeStreamExpired_=enabled && bound && !nativeFresh;
        int reasons=juraic::inputdiag::gateReasons(enabled,bound,advancing,pairsSeen,nativePair,holdNothing);
        // An expired stream has no authority over a separately recovered image
        // controller. Fresh native stop/pair disagreement remains authoritative.
        if(enabled && bound && !nativeFresh && imageGateReady(now))reasons&=~3;
        if(reasons && nativeFallbackPair_==pairsSeen)nativeRecoveryState=4;
        else if(!reasons && nativeRecoveryState==4 && nativeFallbackPair_==pairsSeen)nativeRecoveryState=3;
        return reasons;
    }
    void useMemoryPose(std::optional<MemoryControlPose14> pose,bool bound,bool operating=false,uint32_t nativePair=0){
        if(bound!=memoryBound_){shots.clear();fits.clear();fitted.reset();lags.clear();memoryFitPair_=-1;
            nativeRecoveryAt_=-1;nativeContradictionAt_=-1;nativeFallbackPair_=-1;nativeRecoveryState=0;}
        nativeObservedOperating_=operating || bool(pose);
        nativeObservedPair_=nativePair?nativePair:(pose?uint32_t(pose->pair):0);
        // Keep the interface restricted to public geometry even in synthetic
        // tests. Control timers and buttons are reconstructed from sent input.
        if(pose){juraic::PairControl geometry;geometry.x=pose->at.x;geometry.y=pose->at.y;
            geometry.upper=pose->at.upper;geometry.dir=pose->at.dir;pose->at=geometry;}
        memoryBound_=bound;memoryPose_=std::move(pose);
        if(bound)lag=std::max(1,lag);
    }
#endif
    juraic::Rules rules = juraic::realGameRules(); // the real game's
    std::unique_ptr<juraic::ai::Agent> agent; // a PlacementAgent
    uint64_t seed = 1;                        // of the agent's rounds
    int played = 0;                           // pairs played
    int corrected = 0;                        // pictures that showed the pair elsewhere than the engine had it
    int explained = 0;                        // ... of the others, those a cell of the 13th or 14th row not sure of explained (explain)
    long walledHeld = 0;                      // frames a turn was not sent for a pair not shown yet, to come between two columns twelve high (play)
    int replans = 0;                          // ways to the placement planned again from where the engine had the pair (steer)
    int begunByFrame = 0;                     // pairs begun early by the frame the engine foresaw them in (beginEarly)
    bool unsureWays = true; // the AI plans its ways with the cells not sure of (tellUnsure), and a picture can tell them (explain)
    std::vector<int> lags;                    // the lag the pictures of each pair fitted best, the last ones (at most 15)
    // The buttons of the two turns are sent the other way round: the game turns its pair so (fit).
    bool turnsSwapped = false;
    // What the real game shows of a move and of a turn of its pair, frames after it took them (its records: the column
    // of the frame before in a picture, the way of the child of two frames before, sometimes three).
    static constexpr int MOVE_SHOWN = 1, TURN_SHOWN = 2;
    // A pair begun unseen (beginBlind): this many frames after the engine foresaw it, and taken again from the screen
    // when the screen shows it more than BLIND_SLACK frames from then.
    static constexpr int BLIND_AFTER = 3, BLIND_SLACK = 8;
    // A turn taken in the frame of a move or just after another turn is shown later still: the way before it was seen 5
    // or 6 frames after it in a fifth of the pictures of those frames of the eighth record (8 frames twice). A picture of
    // the pair turned the way the engine had it up to TURN_LATEST frames before puts nothing right.
    static constexpr int TURN_LATEST = 6, TURN_RUN = 3;
    // A picture that reads the pair upside down with its axis above the screen puts nothing right up to TURN_ROUND frames
    // after the engine's pair turned (correct).
    static constexpr int TURN_ROUND = 10;
    // A turn that changes the column of the pair in its frame (pushed aside from a wall or a higher column, a move with
    // it) is shown later than a move: the column before in the frame of the turn, the column between in the next, the
    // column after in the one after (on the real game, turned so in the 12th row, its child in the hidden 13th row).
    // A picture up to KICK_SHOWN frames after such a turn showing any column from the one before it to the one after
    // puts nothing right. (Put right for it on the real game, the pair was turned once more: 13 pairs in a record went
    // down with the child below or in another column than the AI chose, at the end of rounds with the field nearly full.)
    static constexpr int KICK_SHOWN = 2;
    // The fit: lags from FIT_REACH less to FIT_REACH more than the driver's are tried, a pair with fewer than FIT_SHOTS
    // clear pictures is not counted; the pictures of the last FIT_KEEP pairs are added up, and a lag is taken when its
    // engine shows FIT_MARGIN pictures more right than the driver's (early begins wait for FIT_PAIRS pairs measured).
    // The way of the turns, which does not change, is told
    // by every pair since the driver began (the pair is not to be read while it turns, and is soon locked after: a picture
    // or two of a pair tell of it, its records): the pictures more right with the turns the other way round, and
    // PLACED_WEIGHT for each pair locked where only that way brings it; at TURN_MARGIN the turns go the other way round
    // (the records played again: at 2 the turns of one record went to and fro seven times, at 3 and 4 never).
    // A pair whose axis went up into the 13th row tells TURN_STEP at most either way (there a turn the other way round,
    // with a kick or a quick turn, can bring a pair to where the pictures show it: one such pair turned them the other
    // way round at the end of a round drawn with a pad a frame early or late now and then, 10 pictures of 15 and the
    // lock, and they stayed so). Capped for every pair, a pad that turns the other way round from the start was found a
    // pair later, and 2 pairs of 80 went elsewhere for it.
    static constexpr int FIT_REACH = 3, FIT_SHOTS = 4, FIT_PAIRS = 3, FIT_KEEP = 8, FIT_MARGIN = 4, PLACED_WEIGHT = 4, TURN_MARGIN = 3, TURN_STEP = 2;
    // When set: what the driver does, as lines with the frame of the clock they are of (the record of a reading,
    // play/realgame_log.h) - each pair begun, the placement it is brought to, a pair put where the picture shows it,
    // the lag the pictures of a pair fitted.
    std::vector<std::pair<int64_t, std::string>>* notes = nullptr;
    // ... and with them why (JURAIC_REALGAME_REASONS): a pair begun from the screen, not early, and what kept it from
    // being begun so (earlyDue: its words as the tools count them - settle, notice, side, unclear, other, field, blind);
    // each placement noted with the kind of the AI's choice and the garbage it saw coming; a pair that appears with the
    // own side not read, and the readings until it is read again.
    static constexpr bool REASONS = JURAIC_REALGAME_REASONS != 0;
    // When set: the buttons that go to the pad from the frame of the clock `now` on, given those the driver decided (the
    // two turns as the agent names them). The engine takes what this gives, so that it plays the buttons that went out:
    // none while the pad is to hold nothing (a menu read, the pictures stopped), or those of a record played again.
    std::function<uint8_t(int64_t now, uint8_t decided)> gate;

    // Another AI to play from the next pair on (the level changed while the AI plays): it takes over when no pair is in
    // play, the one before let go on a thread of its own (it waits for a search it may have begun, as long as its
    // level lets it think: the pad is not to wait for that).
    void replaceAgent(std::unique_ptr<juraic::ai::Agent> given) {
        prepare(given.get());
        nextAgent = std::move(given);
    }
    // The agent kept when the driver is let go: the one waiting to take over (replaceAgent), otherwise the one playing.
    std::unique_ptr<juraic::ai::Agent> takeAgent() {
        if (!nextAgent) return std::move(agent);
        if (agent) std::thread([before = std::move(agent)]() mutable { before.reset(); }).detach();
        return std::move(nextAgent);
    }

    // An AI that plays 2P of the real game: while its second choice is on its way, the pair goes straight down in every
    // frame in which that loses nothing (PlacementAgent::holdSecond, Params::thinkHold). The third pair is known only as
    // the pair appears (the window of the next pairs moves until then), so the second choice comes after the pair has
    // set out for the first (on the real game 26 pairs of 147 changed their placement 1 to 6 frames after they were seen).
    // Its taps are pressed two frames and let go two (PlacementAgent::tapHold): on a machine under load the real game's
    // frames take the buttons of the frame before or after now and then, and a tap of one frame is then lost or runs into
    // the next one (rounds drawn as the real game, a frame sooner or later in one frame of 8: 83.7% of the pairs where
    // the AI chose with taps of one frame, 97.7% with taps of two; 98.4% and 97.8% with no frame sooner or later).
    // No turn is pressed while a quick turn's lock lasts (PlacementAgent::waitQuickLock): the real game takes turns again
    // 4 to 7 frames after a quick turn, the engine 8 frames after (realGameTiming), and a turn pressed in between, one the
    // engine does not take, turned the pair once more on a round that takes turns again sooner.
    // No way is taken that a frame of the clock the driver is not called in leaves with no way to the placement, when the
    // way that holds the down button later has none such (PlacementAgent::spareFrame): the next call plans the way again
    // from where the pair is (steer), but not when that frame was the last before it would lock (in a record of the real
    // game, the driver not called in 14% of its frames: 3 pairs of 590 went down a column short so).
    // A pair begun before it appears (early) is chosen before the third pair shows in the own window: the second choice
    // is asked for in the air too, when the screen shows that pair after the pair has appeared (PlacementAgent::
    // askInAir; in rounds drawn of X3 against X3 the choices that knew two pairs only went from 25% to 0.6%).
    // The frame counts the own seat is played with, by the engine of this driver and in the AI's reading (observeWith):
    // with the cancels (Rules::cancel: the ways over soonest) the rules read off records of the real game, as the play by
    // the memory has them; the other seat is followed with the tracker's, as its player presses its buttons.
    juraic::Timing ownTiming(const Tracker& t) const { return rules.cancel ? juraic::recordedRules(t.timing) : t.timing; }

    void setPictureRules(const juraic::ai::Agent* selected) {
        const auto* placing = dynamic_cast<const juraic::ai::PlacementAgent*>(selected);
        rules.cancel = placing && placing->fastestWays && !placing->ordinaryFastest;
    }

    static void prepare(juraic::ai::Agent* agent) {
        if (auto* placing = dynamic_cast<juraic::ai::PlacementAgent*>(agent)) {
            placing->holdSecond = true, placing->tapHold = 2, placing->waitQuickLock = true;
            placing->spareFrame = true, placing->askInAir = true;
            if (dynamic_cast<juraic::ai::X3Pace*>(placing)) placing->retryInAir = true;
        }
    }
    // Agents about to be handed over: how fast this machine searches is measured now (ai/pace.h learnSpeed, in the first startRound),
    // not on the thread of the play in the middle of a round. Their rounds begin with a startRound of their own.
    static void measure(std::initializer_list<juraic::ai::Agent*> agents, int seat) {
        for (juraic::ai::Agent* agent : agents)
            if (agent) agent->startRound(seat, 1);
    }

    // The next pair is begun before the screen shows it, when the engine foresees the frame it appears in (beginEarly):
    // its first button reaches the game in that frame. (Begun as the screen showed it, every pair took its first button
    // 4 frames after it appeared, the pad 5 frames late, and handled so a pair took 18.9 frames to 14.7 played directly:
    // in rounds drawn of X3 against X3, 2P won 109 of 360 so, 116 begun early.) Taken again from the screen when it
    // shows the pair appear in another frame.
    bool early = true;
    // The number of the pair last begun (as Tracker counts the pairs of a round: the first 1), in play or put.
    int begunPair() const { return pairsSeen; }
    // The engine has had that pair in the 13th row (for the film of the top of the field, play/realgame_topfilm.h).
    bool beenAloft() const { return wentHigh; }

    // The middle of the lags the pictures of the last pairs fitted best; -1: none yet.
    int measuredLag() const {
        if (lags.empty()) return -1;
        std::vector<int> sorted = lags;
        std::sort(sorted.begin(), sorted.end());
        return sorted[sorted.size() / 2];
    }

    // Nothing is pressed from the next frame on until a new own pair is seen (the buttons of this frame are sent: the
    // pair locks with them).
    void stop() { active = false; }
    bool playing() const { return active; }
    // The field a pair is begun with: `followed` (the twelve rows the screen shows; the 13th and 14th, which it does not,
    // as Follower made them out) with the 13th and 14th rows of `engine` (the field the engine left: it put the pairs,
    // where the screen cannot tell one piece in the 13th row of one column from one in another, nor see a pair put whole
    // into those rows) on every column whose twelve rows are the same in both.
    // Not garbage in the 13th row: the engine knows of none, and garbage there is what Follower guessed when a pair was
    // begun (Follower::withGarbage) - taken back so after Follower had found it was not there, a pair was planned over it
    // and went down a column short, in rounds drawn with garbage.
    static juraic::GameField hiddenFromEngine(const juraic::GameField& followed, const juraic::GameField& engine) {
        juraic::GameField g = followed;
        for (int x = 0; x < juraic::W; ++x) {
            bool same = true;
            for (int y = 0; y < 12 && same; ++y) same = followed.f.get(x, y) == engine.f.get(x, y);
            if (!same) continue;
            if (engine.f.get(x, 12) != juraic::GARBAGE) g.f.set(x, 12, engine.f.get(x, 12));
            g.row14[size_t(x)] = engine.row14[size_t(x)];
        }
        return g;
    }

    // The columns whose 13th or 14th row the pair in play was begun with is not sure of (shareHidden), and the field it
    // was begun with.
    uint8_t unsureColumns() const { return uint8_t(unsure13 | unsure14); }
    // The number (from 0 in the round) of the own pair the engine locked last (-1: none), and where: what tick tells
    // Follower.
    int toldPair() const { return lockedPair; }
    juraic::Placement toldPlacement() const { return lockedPlacement; }
    // What the driver has taken of the own side from the tracker's events (SideSeen, taken as each call begins), as
    // SideTrack has it (the tests check it after each call).
    bool seenAsTracker(const Tracker& t) const { return seen.asTracker(t.side[me]); }
    // The buttons `b` with the two turns the other way round (as they go to the pad when turnsSwapped).
    static uint8_t otherTurns(uint8_t b) { return swapTurns(b); }
    const juraic::GameField& begunField() const { return startOwn.field; }
    // For tools: the engine's own side as it stands (after the frame engineFrame() - 1 of the game).
    const juraic::Player& engine() const { return own; }
    int64_t engineFrame() const { return next; }

    // The placement the pair in play is brought to (-1: none); once the engine has put it, the one it was brought to then,
    // until the next pair is begun. (Told only while it was in play, a placement the AI chose again in the call in which
    // the engine put the pair was never told: tools counted the pair against the placement before.)
    int target() const {
        const auto* placing = placer();
        return active && placing ? placing->targetPlacement() : putAim;
    }

    // In each frame of the clock `now`, after the readings of the screen up to it are in `f`: the buttons to hold on
    // the pad from now on (the game takes them in its frame now + lag). `f` is told where the engine locked the pairs
    // (Follower::tell).
    uint8_t tick(Follower& f, int64_t now) {
        const uint8_t out = drive(f, now);
        if (lockedPair >= 0) f.tell(me, lockedPair, lockedPlacement);
        return out;
    }

private:
#if JURAIC_REALGAME_MEMORY
    void takeMemory(const Follower& f) {
        const auto* field=f.memoryField(me);
        if(!field || own.phase!=juraic::Phase::Control || pairsSeen!=f.tracker.side[me].pairs || own.moves!=f.tracker.side[me].pairs-1 ||
           !(Follower::shown(own.field)==Follower::shown(*field)))return;
        const bool changed=!(own.field==*field);
        own.field=*field;unsure13=unsure14=0;found.clear();unsureRows=Follower::shown(*field);tellUnsure();
        if(changed){
#if JURAIC_REALGAME_MEMORY
            memoryFitPair_=-1;
#endif
            // History from before the hidden rows were corrected must not fit a lag or undo those rows.
            past.clear();shots.clear();fitted.reset();
            if(Follower::shown(startOwn.field)==Follower::shown(*field))startOwn.field=*field;
            if(active && own.phase==juraic::Phase::Control)steer(f);
            note(f.tracker.frame,std::string(seatName())+" base corrected from read-only memory (14 rows)");
        }
    }
#endif
    uint8_t drive(const Follower& f, int64_t now) {
#if JURAIC_REALGAME_MEMORY
        memoryNow_=now;
#endif
        const Tracker& t = f.tracker;
        takeEvents(t);
        if (nextAgent && !active) {
            if (agent) std::thread([before = std::move(agent)]() mutable { before.reset(); }).detach();
            agent = std::move(nextAgent);
            setPictureRules(agent.get());
            agent->startRound(me, seed++);
            noted = -2;
        }
        if (!agent) return held = 0;
        if (t.rounds != round) beginRound(t);
        undoBegunAgain(f);
        takePair(f);
#if JURAIC_REALGAME_MEMORY
        takeMemory(f);
#endif
#if JURAIC_REALGAME_MEMORY
        updateImageGateEvidence(f,now);
#endif
        keepShot(f);
        watchFitted(f);
        watchWindow(t);
        watchOther(t);
        watchStop(t);
        if (holdForStillPicture(f, now)) return press(now, held = downAfterStill(f) ? juraic::BTN_DOWN : 0);
        if (stoppedFor == pairsSeen && otherMovedAt == t.frame) stoppedFor = -1; // (the game goes on: the pair begun again is played on)
        if (!t.side[me].clear) unclearAt = now;
        if constexpr (REASONS) watchLight(t);
        if (!active) {
            wait(f, now);
            if constexpr (REASONS) watchEarly(f, now);
            if (blindDue(f, now)) beginBlind(f, now);
            else if (earlyDue(f, now)) beginEarly(f, now);
            else if (windowDue(f, now)) beginByWindow(f, now);
            else if (stoppedFor == pairsSeen && following && unshown() && windowWaits(t.side[me])) beginAgain(f, now);
            else if (stoppedFor != pairsSeen && stopped(f, now)) {
                stoppedFor = pairsSeen;
                note(t.frame, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " not shown, the game stopped: the window and the other side stand still");
                beginAgain(f, now);
            }
        }
        if (!active && overdue(f)) resume(f, now);
        if (!active && stoppedInHand(f, now)) resumeAsStopped(f, now);
#if JURAIC_REALGAME_MEMORY
        if(!active && nativeProjectionCalibrated_ && nativeControlEnabled())correctMemoryPose(f);
        if(!active && nativeContradictionAt_>=0)recoverNativeControl(f,now,64);
#endif
        if (!active) return holdDown(f, now);
        knowColours(t);
        const int rightBefore = corrected;
        correct(f);
        // (put right from a picture: the turns and moves from there are those to be shown taken)
        if (corrected != rightBefore) retakeTapAt = -1;
        confirmRetaken(f, now);
#if JURAIC_REALGAME_MEMORY
        if(nativeStreamExpired_ && nativeControlEnabled() && !memoryPose_ && nativeContradictionAt_<0)nativeContradictionAt_=now;
        if(nativeControlEnabled() && memoryPose_ && memoryPose_->pair==pairsSeen &&
           memoryPose_->frame<=now+1 && now-memoryPose_->frame<=lag+3 && now-nativeLastMotion()>lag+2 &&
           (memoryPose_->at.x!=own.pair.x || memoryPose_->at.dir!=own.pair.dir) && nativeContradictionAt_<0)nativeContradictionAt_=now;
        if(nativeContradictionAt_>=0)recoverNativeControl(f,now,64);
        if(active && (nativeRecoveryState==1 || nativeRecoveryState==4 || nativeRecoveryState==5) && nativeContradictionAt_<0){nativeRecoveryState=0;nativeRecoveryAt_=-1;}
#endif
        if (!active) return holdDown(f, now);
        const int64_t at = now + lag;
        // (frames of the game whose buttons were sent before: they took what was held. A frame the clock went past without
        //  a call - the thread of the play a frame late - had the agent's buttons chosen for it and not sent: the way to
        //  the placement is planned again from where the engine has the pair, so that a move chosen for it is not lost)
        bool same = !highHeld;
        highHeld = false;
        while (active && next < at) same = play(f, false) && same;
        if (!same && active) steer(f);
        if (active && next == at) play(f, true);
        noteAim(now);
        return press(now, held);
    }

    // The own side as its events tell it (SideSeen): the frame its last pair appeared in, seen late or not, the frame its
    // window last moved on, the frame the window last went away from where it stood.
    SideSeen seen;
    void takeEvents(const Tracker& t) { seen.take(t, me); }
    // The window has moved on since the pair in play was begun (or since its move then, for a pair begun early: takePair).
    bool movedSinceBegun() const { return seen.movedAt > shiftBegun; }
    // (Tracker counts the pairs of a round from 0 only as a new round begins.)
    void beginRound(const Tracker& t) {
#if JURAIC_REALGAME_MEMORY
        memoryTick_=UINT32_MAX;memoryPair_=-1;memoryFitPair_=-1;
        nativeRecoveryAt_=nativeContradictionAt_=-1;nativeRecoveryPair_=nativeFallbackPair_=-1;nativeRecoveryState=0;
        imageGateFrame_=-1;imageGateProgress_=-1000000;imageGatePair_=-1;imageGateCurrent_=false;nativeStreamExpired_=false;
#endif
        following = untilLocked = false;
        lockedPair = -1;
        liftedFor = shownAt = doubtAt = -1;
        windowReadAt = windowPauseAt = -1;
        frozenPair = -1;
        otherSamples = 0;
        stillFrom = stopEnd = -1, stillCount = 0, stopPair = unfitFor = -1;
        own = juraic::Player{};
        past.clear();
        lockedHigh = -1;
        round = t.rounds, pairsSeen = 0, blindFor = -1, earlyFor = -1, againFor = -1, stoppedFor = -1, shiftBegun = -1, spawnTaken = -1, putAim = -1, unsure13 = unsure14 = 0;
        whyFor = lightFor = lightChecked = -1;
        found.clear();
        agent->startRound(me, seed++);
        if constexpr (REASONS) noteThinking(t.frame);
        stop();
        shots.clear(), fitted.reset(); // (a pair of the round before is not fitted: its pictures may be cut short)
    }
    // (REASONS) The AI's thinking since the last round began, as X3Pace counts it - its choices, the searches the clock
    // stopped or made narrower to end in time (Params::thinkBudget: a machine busy with other work), the choices whose
    // plans knew two pairs only, the second choices made and those the clock left poor -, noted as the next round begins
    // (startRound has ended any search: the counts are not written while they are read).
    std::array<int64_t, 6> thoughtBefore{};
    void noteThinking(int64_t at) {
        const auto* pace = dynamic_cast<const juraic::ai::X3Pace*>(agent.get());
        if (!pace) return;
        const std::array<int64_t, 6> now{pace->thinkCount, pace->cutSearches, pace->narrowSearches, pace->shortPlans, pace->againMade, pace->againPoor};
        if (now[0] < thoughtBefore[0]) thoughtBefore = {}; // (another AI took over: counted from its first choice)
        std::array<int64_t, 6> d{};
        for (size_t i = 0; i < now.size(); ++i) d[i] = now[i] - thoughtBefore[i];
        thoughtBefore = now;
        if (d[0] == 0) return;
        note(at, std::string(seatName()) + " the AI's thinking in the round before: " +std::to_string(d[0]) + " choices, " + std::to_string(d[1]) + " searches stopped by the clock, " + std::to_string(d[2]) +
                     " made narrower, " + std::to_string(d[3]) + " choices with two pairs known, second choices " + std::to_string(d[4]) + " made and " + std::to_string(d[5]) + " poor");
    }
    // A pair seen, or one the window tells has come (the pair begun unseen let go): begun.
    void takePair(const Follower& f) {
        const Tracker& t = f.tracker;
        const SideTrack& side = t.side[me];
        // (a pair begun unseen is numbered one past those Tracker has counted, and stays so when the window moving on -
        //  not its count - tells it has been put)
        const int counted = side.pairs + side.unseen; // (with the pairs the window tells were put unseen)
        // (a new pair seen since the last call - not Tracker::spawned, which tells of the last reading only: the thread of
        //  the play on Windows reads the pictures that came and then drives once: in rounds drawn so, with pairs that came
        //  later than foreseen, pairs were begun from the screen 145 times read so and 165 times read one by one)
        const bool spawned = seen.appearedAt != spawnTaken;
        spawnTaken = seen.appearedAt;
        // (a pair begun early: the window moving on as it appears tells no other pair has come; the screen showing it
        //  appear in another frame than the engine foresaw - garbage it knows nothing of fell first -, it is taken from it.
        //  Seen late within BLIND_SLACK frames after that frame - moved as it appeared, first seen aside -, it is the one
        //  begun: taken from the screen again, 19 pairs of a play test of the real game lost what was done for them.)
        if (earlyFor >= 0 && movedSinceBegun() && !earlyShifted) shiftBegun = seen.movedAt, earlyShifted = true;
        if (earlyFor >= 0 && side.pairs == earlyFor && spawned) {
            const bool off = seen.late ? seen.appearedAt < earlyAt || seen.appearedAt - earlyAt > BLIND_SLACK : seen.appearedAt != earlyAt;
            earlyFor = -1, blindFor = -1;
            if (off) {
                shots.clear();
                if (!retime(f, side)) begin(f, side);
            }
        } else if (side.pairs > pairsSeen) {
            if constexpr (REASONS) noteNotEarly(t, side.pairs);
            pairsSeen = side.pairs, blindFor = -1, earlyFor = -1;
            begin(f, side);
        } else if (blindFor >= 0 && side.pairs == blindFor && spawned) {
            // (the screen shows the pair begun unseen: taken from it if it came at another time than foreseen, or the
            //  engine has put it already)
            blindFor = -1;
            // (seen late over the field it was begun over - lit as it appeared -: the frame it is first seen in is not
            //  the frame it appeared in, the engine has done for it what was sent, and the pictures put it right where
            //  they show it otherwise. Begun from the screen then, the AI chose again and a turn sent under the light
            //  was sent once more: a pair of a record of the real game, seen ten frames after it appeared, went down
            //  turned once too often.)
            const bool lateOverSame = seen.late && active && Follower::shown(startOwn.field) == Follower::shown(side.under);
            if (!active || (!lateOverSame && std::abs(seen.appearedAt - blindAt) > BLIND_SLACK)) begin(f, side);
        } else if (blindFor >= 0 && ((side.unseen > 0 && counted >= blindFor) || movedSinceBegun())) {
            // (the window tells the pair begun unseen has been put, the screen never showing it: the next one may be
            //  begun unseen too - kept waiting for the screen to show this one, the next pair under the same light, 80
            //  frames long, was left alone 11 times in a round of 34 pairs drawn so. The window moving on again tells
            //  so too, when what it was counted by was one ahead.)
            blindFor = -1;
        }
    }
    // The window of the next pairs as it last stood still, and the readings in a row since that showed it otherwise.
    void watchWindow(const Tracker& t) {
        const SideTrack& side = t.side[me];
        if (side.nextRead[0] && side.nextRead[1] && side.nextStill >= t.windowStill) windowReadAt = t.frame, standing[0] = side.next[0], standing[1] = side.next[1];
        if (t.frame != oddAt) {
            // (readings in a row of the window otherwise than it last stood, or not read whole)
            const auto same = [](juraic::Pair a, juraic::Pair b) { return a.axis == b.axis && a.child == b.child; };
            const bool asStood = side.nextRead[0] && side.nextRead[1] && same(side.next[0], standing[0]) && same(side.next[1], standing[1]);
            oddAt = t.frame, windowOddFor = asStood ? 0 : windowOddFor + 1;
        }
    }
    // No pair in play in the engine: the down button for the pair it has put, until the screen shows it lying (or the
    // window tells the next pair is coming).
    uint8_t holdDown(const Follower& f, int64_t now) {
        const Tracker& t = f.tracker;
        const SideTrack& side = t.side[me];
        // (whether or not the screen's pair is followed: a pair not found - turned otherwise than the engine has it, a
        //  field read wrong - is still in the air, and let go it fell by itself for 45 frames on the real game. So
        //  too a pair begun unseen, which the screen has not shown: the engine, which knows of no garbage, may have
        //  put it on a column the game's garbage made higher, the game's pair still in the air - let go, it fell by
        //  itself once in 31 pairs of rounds drawn so. Not followed on the screen, it is held until a clear picture
        //  shows nothing above the pieces at rest: held on to the engine's next pair, a few frames late, the button
        //  reached the next pair as it appeared, 11 times in 44 pairs. So too a pair begun early the screen has not shown:
        //  the game may have stopped before it appeared, the engine going on - and it is put only once a clear picture
        //  shows the pieces at rest otherwise than the field it was begun over: a pair begun by the window on a field nearly
        //  full was put by the engine in two frames, the round stopped two frames before the pair appeared, a clear
        //  picture then showed nothing above the pieces at rest, and the pair, lit as the game went on, fell by itself, in
        //  a round drawn so.
        //  So too a pair begun unseen, while the pieces at rest are those it was begun over: turned up into the 13th row
        //  on a field nearly full, both its pieces were above the screen for some frames - nothing above the pieces at
        //  rest -, and let go then, the pair of the real game came down by itself for 30 frames.
        //  The pieces at rest are those it was begun over when no column has a piece of a colour above that field's - garbage
        //  that fell before the pair is not the pair put - and one piece at most is not there yet - the last piece of the
        //  pair before, read at rest a little later: taken as put for either, 10 pairs of 39 out of sight after a light
        //  took no button for 10 frames, in rounds drawn so.)
        const bool restingAsBegun = unshown() && restsAsBegun(side);
        const bool unseenInAir = unshown() && !(side.clear && side.loose == 0 && !restingAsBegun);
        // (the game stopped: it takes no button, and the down button held on went on to the pair as it appeared)
        if (stoppedFor == pairsSeen) return press(now, held = sendable(now, tapToEnd(now, 0)));
        if (stoppedAstray(t)) return press(now, held = sendable(now, tapToEnd(now, 0)));
        // (a clear picture shows the pair in the air long after the engine put it: the game stood still, and the pair is
        //  taken up again from the next such picture (overdue). Nothing is pressed for it before that: held down as the
        //  screen was read again, the real game, which took no button for ten frames more, took the down button as it
        //  went on - the pair went down as it was, in three frames.)
        if (shownInAir(f) && t.frame - lockedAt > RESUME_AFTER) return press(now, held = sendable(now, tapToEnd(now, 0)));
        // A pair read as lying can lift again while earlier buttons arrive. Resume its down button when a clear
        // picture shows it in the air; one such pair was left for 10 frames after a light of 80 frames.
        const bool heldBefore = untilLocked;
        if (shownInAir(f)) untilLocked = true;
        if (!heldBefore && untilLocked) note(t.frame, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " held down again: the screen shows it in the air");
        // So too, the window not moved on since the pair appeared, a pair Follower no longer finds lying, or takes as
        // put with no chain and nothing of it at rest: a clear picture that shows pieces of a colour above the pieces
        // at rest shows it in the air still (read lying, lifted by a turn on its way, let go by Tracker on a picture
        // of the turn: on the real game it fell by itself for 35 frames; turned out of the 13th row over a lower
        // column, another lay 28 frames before it locked). Held down until Follower finds it lying - put, until a
        // clear picture shows nothing of a colour above the pieces at rest. Not once pieces of the field it appeared
        // over have gone, nor for pieces in the air with a pair put at rest: a chain Follower did not reckon (held
        // so, the button went on to the next pair, 5 times in the records).
        const SideModel& m = f.model[me];
        bool airShown = false; // (this picture shows it so)
        if (following && side.pairs == pairsSeen && side.clear && !seen.movedForNext(t.pairGap) && contains(side.resting, side.under)) {
            const bool put = m.followed == pairsSeen - 1;
            const bool air = colouredAbove(t.last.side[me], side.resting) > 0;
            if (air && (put ? m.chains == 0 && side.resting == side.under : !m.lying)) {
                if (!untilLocked) note(t.frame, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " held down again: pieces of a colour in the air after it was taken as " + (put ? "put" : "lying"));
                untilLocked = true, liftedFor = pairsSeen, airShown = true;
            }
            else if (!air && put && liftedFor == pairsSeen) untilLocked = false, liftedFor = -1;
        }
        if (untilLocked && (side.pairs == pairsSeen || unseenInAir) && !lies(f, airShown)) {
            // The window starts moving before the next pair appears. Release while it moves: waiting for it to
            // stand still sent the old down button to 26 next pairs in 16 rounds with lights of 30 to 120 frames.
            // An unread window alone cannot prove a lock. Keep untilLocked, and resume after nextSlide frames if
            // neither the field nor the window has confirmed it (a window hidden for longer must not leave a pair).
            // (as the real game draws it, the window moving shows one of its pairs read otherwise and the other not
            //  read, never both unread: 9 frames before a pair, the down button held on went on to that pair)
            const bool moving = (!side.nextRead[0] && !side.nextRead[1]) || windowOddFor >= 2;
            if (moving && windowReadAt > startNext && windowReadAt > windowPauseAt) windowPauseAt = t.frame;
            if (windowPauseAt >= startNext && now < windowPauseAt + t.timing.nextSlide) return press(now, held = sendable(now, tapToEnd(now, 0)));
            // (nor from the button that would reach the next pair, once the window has moved on since the pair in play was
            //  begun and tells the frame the next one appears in: the pair is put, the window moves on only after that -
            //  held again after the window moved, the engine running a chain the game did not have, the down button went on
            //  to the next pair in a round drawn with words over the field. Not for a move of the window before the pair
            //  was begun: for a pair begun unseen that move was its own coming, and let go so it fell by itself.)
            const int64_t comes = appeared(t);
            if (comes >= 0 && movedSinceBegun() && now + lag >= comes) return press(now, held = sendable(now, tapToEnd(now, 0)));
#if JURAIC_REALGAME_MEMORY
            if(const int issue=nativeDropIssue(f,now)){
                recoverNativeControl(f,now,issue);
                juraic::inputdiag::trace.emit(juraic::inputdiag::NATIVE_GUARD,{2,now,pairsSeen,memoryPose_?int64_t(memoryPose_->nativeTick):-1,
                    memoryPose_?memoryPose_->frame:-1,issue,memoryPose_?memoryPose_->at.x:-1,memoryPose_?memoryPose_->at.dir:-1,
                    own.pair.x,own.pair.dir,own.pair.x,own.pair.dir,-1,putAim,lag});
                return press(now,held=sendable(now,0));
            }
#endif
            return press(now, held = sendable(now, tapToEnd(now, juraic::BTN_DOWN)));
        }
        if constexpr (REASONS)
            if (untilLocked) {
                int rest[juraic::W], begun[juraic::W];
                Follower::shown(side.resting).heights(rest), Follower::shown(startOwn.field).heights(begun);
                std::string columns;
                for (int x = 0; x < juraic::W; ++x) columns += " " + std::to_string(rest[x]) + "/" + std::to_string(begun[x]);
                note(t.frame, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " let go (columns at rest / begun over:" + columns + "): " +
                                  (side.pairs == pairsSeen || unseenInAir ? std::string("it lies, or the next pair is foreseen")
                                                                          : "the screen counts " + std::to_string(side.pairs) + " pairs and " + std::to_string(side.unseen) +
                                                                                " unseen, and the pair is not one the screen has yet to show in the air (begun unseen " +
                                                                                std::to_string(blindFor) + ", early " + std::to_string(earlyFor) + ", clear " +
                                                                                std::to_string(int(side.clear)) + ", loose " + std::to_string(side.loose) + ", at rest as begun " +
                                                                                std::to_string(int(restingAsBegun)) + ")"));
            }
        untilLocked = false;
        return press(now, held = sendable(now, tapToEnd(now, 0)));
    }
    struct Past {
        int64_t frame;        // the state after this frame of the game,
        juraic::Player state; // ... and the buttons it took
        uint8_t buttons;
    };
    struct Shot {
        int64_t frame;           // a clear picture of the pair in play
        juraic::PairControl at;  // ... where it shows it
        bool native=false;
    };
    juraic::Player own;
#if JURAIC_REALGAME_MEMORY
    // Native sample time is not independently calibrated for history replay.
    // Keep image correction; native current-pair gates, shots/fit and recovery remain enabled.
    static constexpr bool nativeProjectionCalibrated_=false;
    bool memoryBound_=false,nativeObservedOperating_=false,imageGateCurrent_=false,nativeStreamExpired_=false;
    int64_t imageGateFrame_=-1,imageGateProgress_=-1000000;
    int imageGatePair_=-1;
    juraic::PairControl imageGateAt_;
    juraic::Pair imageGateColors_;
    uint32_t nativeObservedPair_=0;
    int64_t nativeRecoveryAt_=-1,nativeContradictionAt_=-1,nativeRecoveryNoted_=-1000000;
    int nativeRecoveryPair_=-1,nativeFallbackPair_=-1,nativeRecoveryGoal_=-1;
    uint64_t nativeRecoveryDecision_=0,putDecision_=0;
    bool nativeControlEnabled()const{return memoryBound_ && nativeFallbackPair_!=pairsSeen;}
    bool nativeImageCurrent(const Follower& f,int64_t now)const{
        const auto& side=f.tracker.side[me];return side.pairs==pairsSeen && side.clear && side.inHand && side.pair.seen &&
            f.tracker.frame>=now-4 && f.tracker.frame<=now+1 && f.tracker.frame>=nativeLastMotion()+lag+TURN_SHOWN;
    }
    int64_t nativeLastMotion()const{
        for(auto it=pads.rbegin();it!=pads.rend();++it)if(it->second&(juraic::BTN_LEFT|juraic::BTN_RIGHT|juraic::BTN_CW|juraic::BTN_CCW))return it->first;
        return -1000000;
    }
    int nativeDropIssue(const Follower& f,int64_t now)const{
        if(!memoryBound_ || !untilLocked)return 0;
        if(nativeObservedPair_ && nativeObservedPair_!=uint32_t(pairsSeen))return 2;
        if(putAim<0)return 4;
        const auto goal=juraic::placement(putAim);
        const bool quiet=now-nativeLastMotion()>lag+2;
        if(memoryPose_ && memoryPose_->pair==pairsSeen && memoryPose_->frame<=now+1 && now-memoryPose_->frame<=3 &&
            memoryPose_->frame>=nativeLastMotion()+lag+1){
            if(memoryPose_->at.x!=goal.x || memoryPose_->at.dir!=goal.dir)return 8;
            return quiet?0:32;
        }
        if(nativeFallbackPair_==pairsSeen && nativeImageCurrent(f,now)){
            const auto& at=f.tracker.side[me].pair.at;
            if(at.x==goal.x && at.dir==goal.dir)return quiet?0:32;
        }
        return 1;
    }
    bool recoverNativeControl(const Follower& f,int64_t now,int reason){
        if(nativeRecoveryPair_!=pairsSeen || nativeRecoveryAt_<0){
            nativeRecoveryPair_=pairsSeen;nativeRecoveryAt_=now;
            const auto* a=placer();nativeRecoveryGoal_=active && a?a->targetPlacement():putAim;
            nativeRecoveryDecision_=active && a?a->diagnosticTargetDecision:putDecision_;
        }
        if(nativeObservedPair_ && nativeObservedPair_!=uint32_t(pairsSeen)){
            nativeRecoveryState=now-nativeRecoveryAt_>=RESUME_AFTER?4:5;
        }else{
            const int settle=std::clamp(lag+2,3,15);
            const bool quiet=now-nativeLastMotion()>lag+2;
            const bool native=quiet && memoryPose_ && memoryPose_->pair==pairsSeen && memoryPose_->frame<=now+1 && now-memoryPose_->frame<=3 &&
            memoryPose_->frame>=nativeLastMotion()+lag+1;
            const bool image=quiet && now-nativeRecoveryAt_>=settle && nativeImageCurrent(f,now);
            const auto* placing=placer();
            if((native || image) && (!placing || placing->recoveryReady())){
                const auto& side=f.tracker.side[me];
                auto actual=native?memoryPose_->at:side.pair.at;
                auto colors=native?memoryPose_->colors:side.colors;
                own=startOwn;own.phase=juraic::Phase::Control;own.nextPair=pairsSeen;own.moves=pairsSeen-1;own.colors=colors;
                own.field=hiddenFromEngine(side.under,startOwn.field);
                if(const auto* field=f.memoryField(me))own.field=*field;
                own.pair=juraic::PairControl{};own.pair.x=actual.x;own.pair.y=actual.y;own.pair.upper=actual.upper;own.pair.dir=actual.dir;
                const juraic::detail::Cells cells(own.field);own.pair.grounded=!own.pair.upper && !cells.canStepDown(own.pair);
                own.pair.held=givenAt(now);
                next=now+1;past.clear();past.push_back({now,own,0});
                active=true;following=false;untilLocked=false;lockedPair=-1;stoppedFor=-1;
                nativeFallbackPair_=pairsSeen;nativeContradictionAt_=-1;nativeRecoveryAt_=-1;
                shots.clear();fits.clear();fitted.reset();memoryFitPair_=-1;
                carefulDown(true);
                if(auto* a=placer()){
                    juraic::ai::Observation o;observe(f,own,next,o);tellHeld();
                    a->recoverKnownPair(o,nativeRecoveryGoal_,nativeRecoveryDecision_);
                }
                ++nativeRecoveries;nativeRecoveryState=native?2:3;
                juraic::inputdiag::trace.emit(juraic::inputdiag::RECOVERY,{now,pairsSeen,reason,nativeRecoveryState,nativeRecoveryGoal_,own.pair.x,own.pair.y,own.pair.dir,next});
                note(now,native?"native feedback recovery: current pair replanned; image control for the rest of this pair":"native feedback recovery: fresh image fallback replanned the current pair");
                return true;
            }
            nativeRecoveryState=now-nativeRecoveryAt_>=settle?4:1;
        }
        if(nativeRecoveryState==4 && now-nativeRecoveryNoted_>=60){nativeRecoveryNoted_=now;
            note(now,"native recovery waiting for a fresh current-pair observation; no blind down input");}
        return false;
    }
    std::optional<MemoryControlPose14> memoryPose_;
    uint32_t memoryTick_=UINT32_MAX;
    int memoryPair_=-1;
    int64_t memoryNow_=-1;
    juraic::Player memoryStart_;
    int64_t memoryStartNext_=0;
    int memoryFitPair_=-1;
#endif
    juraic::Tsumo tsumo;
    int64_t next = 0; // the frame of the game the engine plays next
    // shareHidden: the columns whose 13th and whose 14th row the pair in play was begun with is not sure of, and the
    // twelve rows it was begun with
    uint8_t unsure13 = 0, unsure14 = 0;
    juraic::GameField unsureRows;
    // A cell of the 13th or 14th row a picture told (explain), with the twelve rows of its column then.
    struct Found {
        int x;
        bool row14;
        juraic::Cell cell;
        uint16_t rows;
    };
    std::vector<Found> found;
    std::deque<Past> past;
    bool active = false;
    uint8_t held = 0;
    int round = -1, pairsSeen = 0;
    int begunRound = -1; // the round of the last pair begun (the engine's field is of it)
    int blindFor = -1;      // the pair begun unseen, until the screen shows it (-1: none)
    int64_t blindAt = -1;   // ... the frame the engine had it appear
    int earlyFor = -1;          // the pair begun early, until the screen shows it (-1: none)
    int64_t earlyAt = -1;       // ... the frame the engine had it appear
    bool earlyShifted = false;  // ... the window has moved on since it was begun
    int stoppedFor = -1;        // the pair not shown when the game stopped (stopped), until the game goes on (-1: none)
    int againFor = -1;          // the pair begun again (beginAgain), until the screen shows it (-1: none)
    int64_t otherMovedAt = -1;  // the frame of the last picture that read the other side otherwise than before, or not clear
    juraic::GameField otherResting; // ... and as it was read then: the pieces at rest,
    bool otherInHand = false;       // ... a pair in hand,
    juraic::PairControl otherAt{};  // ... and where
    juraic::Player putOwn;      // ... the engine as it had put it,
    int64_t putNext = 0;        // ... and the frame of the game it played next then
    juraic::Placement putPlacement{}; // ... and where it had put it (told to Follower)
    int64_t unclearAt = -1000000; // the last frame of the clock the own side was read unclear (earlyDue)
    int64_t shiftBegun = -1; // the window's last move on (Seen::movedAt) as the pair in play was begun
    int64_t spawnTaken = -1; // Seen::appearedAt as the last call found it (takePair)
    int64_t checked = -1;
    int64_t shownAt = -1;       // the last clear picture of the pair in play that showed it where the engine had it (correct)
    int64_t doubtAt = -1;       // the last clear picture of the pair in play showed it otherwise than the engine (correct)
    juraic::PairControl doubt{}; // ... where
    int noted = -2; // the placement last noted (notes)
    int64_t steeredSeen = 0, againSeen = 0; // the agent's counts of the nearest placements taken and the second choices taken, as last noted
    // After its pair is locked the engine goes on without buttons (its chain, then the wait for the next pair), so that
    // the AI is shown when the next pair comes and chooses before it appears, as in a match of this program - not as it
    // appears, the pair waiting for the choice (long on a machine under load). It stops two frames before the pair it
    // foresees (the pair may come later: garbage the engine does not know of falls first).
    bool following = false;
    // The engine has the pair locked: until the screen shows it lying where it locks (or the engine foresees the next
    // pair as the button would come) the down button is held. The engine ahead of the game, or its pictures not to be
    // read just then, the pair let go of it fell on slowly by itself (seen on the real game: 100 frames for one pair).
    bool untilLocked = false;
    int64_t lockedAt = -1; // the frame of the clock the engine locked the pair in (lies)
    int putAim = -1;       // ... the placement it was brought to then (target)
    bool sentFor = false;   // a frame of buttons has been sent for the pair in play (play)
    int lockedPair = -1;                 // the number (from 0) of the pair the engine locked last in the round (-1: none),
    juraic::Placement lockedPlacement{}; // ... and where (told to Follower: tick)
    int lockedHigh = -1;                 // the pair (as pairsSeen) the engine locked with a piece in the 12th row or above (earlyDue)
    // watchStop: the own side as it stands still: its last reading looked at, the reading it stands as, the frame of the first
    // that showed it so, with a light over it or not, the pair begun last then, and the engine's own side in that frame;
    int64_t stillRead = -1, stillFrom = -1;
    int stillCount = 0;
    SideRead still, otherPicture;
    int otherSamples = 0;
    int frozenPair = -1;
    int64_t frozenFrom = -1, thawAt = -1;
    // A covered field that stands still together with the other side can hide a suspended pair.
    bool holdForStillPicture(const Follower& f, int64_t now) {
        const Tracker& t = f.tracker;
        const SideTrack& side = t.side[me];
        if (frozenPair != pairsSeen || side.pairs != pairsSeen) frozenPair = -1;
        if (frozenPair < 0) {
            constexpr int samples = 6;
            if (!stillLit || stillPair != pairsSeen || side.pairs != pairsSeen || stillCount < samples ||
                otherSamples < samples || stillOwn.phase != juraic::Phase::Control ||
                (!active && !following))
                return false;
            frozenPair = pairsSeen;
            frozenFrom = stillFrom;
            thawAt = -1;
            stopOwn = stillOwn;
            stopPair = pairsSeen;
            shots.clear();
            unfitFor = pairsSeen;
            note(t.frame, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " held for a still picture");
        }
        if (stillFrom == frozenFrom && otherSamples >= 2 && thawAt < 0) return true;
        if (thawAt < 0) thawAt = t.frame;
        if (!side.clear || !side.inHand || !side.pair.seen) {
            if (t.frame - thawAt < RESUME_WITHIN && !seen.movedForNext(t.pairGap)) return true;
            frozenPair = -1;
            return false;
        }
        frozenPair = -1;
        stopEnd = thawAt;
        resume(f, now);
        return false;
    }
    // The picture goes on and is clear, the pair in it not told from the field yet: one that stood where it is to go has
    // only the down button left.
    bool downAfterStill(const Follower& f) const {
        return thawAt >= 0 && f.tracker.side[me].clear && stopOwn.phase == juraic::Phase::Control &&
               juraic::placementId(stopOwn.pair.placement()) == target();
    }
    bool stillLit = false;
    int stillPair = -1;
    juraic::Player stillOwn;
    // ... the first reading after it stood still for STOP_FRAMES frames (-1: none), and the engine's own side as it began to.
    int64_t stopEnd = -1;
    juraic::Player stopOwn;
    int stopPair = -1; // ... and the pair begun last then
    int64_t airSeenAt = -1; // overdue: the last clear picture that showed the pair put in the air,
    int airHeight = 0;      // ... the half cells of its axis then
    int liftedFor = -1; // the pair held down again as a clear picture showed pieces of a colour in the air after it was put
    int64_t windowReadAt = -1, windowPauseAt = -1; // last stable window, and the bounded release when it became unread
    juraic::Pair standing[2]{};                     // ... the window as it stood then
    int64_t oddAt = -1;                             // the reading windowOddFor last counted
    int windowOddFor = 0;                           // readings in a row of the window otherwise than it stood (or not read whole)
    std::unique_ptr<juraic::ai::Agent> nextAgent; // (replaceAgent)
    juraic::Rng noGarbage{1, 1}; // (settlePlayer lets garbage fall by it: there is none in the engine)

    // For the fit: the engine as the pair was begun and the frame it began with, the clear pictures of the pair, the
    // buttons that went to the pad by the frame of the clock they were sent in (the last of them), the pictures each
    // engine tried showed right for each of the last pairs.
    juraic::Player startOwn;
    int64_t startNext = 0;
    std::vector<Shot> shots;
    // The pair taken up after the game stopped (takeUp, resumeAsStopped): no picture of it is fitted. The game may take no
    // button for some frames after its pictures are clear again (confirmRetaken), and the pictures of the pair then fit a
    // lag as much longer: taken for the pad's, 9 frames for 3, the pairs after it went elsewhere than the AI chose in rounds
    // drawn so.
    int unfitFor = -1;
    std::deque<std::pair<int64_t, uint8_t>> pads;
    using FitTable = std::array<std::array<int, 2>, 2 * FIT_REACH + 1>; // [lag - driver's + FIT_REACH][turns the other way]
    std::deque<std::pair<int, FitTable>> fits; // (each with the driver's lag it was measured at)
    int turnsOther = 0; // what the pairs since the driver began tell for the turns the other way round (fit)

    // The agent as one that brings its pairs to placements (null for another).
    juraic::ai::PlacementAgent* placer() { return dynamic_cast<juraic::ai::PlacementAgent*>(agent.get()); }
    const juraic::ai::PlacementAgent* placer() const { return dynamic_cast<const juraic::ai::PlacementAgent*>(agent.get()); }
    static constexpr uint8_t TAP_KINDS[2] = {juraic::BTN_CW | juraic::BTN_CCW, juraic::BTN_LEFT | juraic::BTN_RIGHT}; // (turns, moves)
    static constexpr const char* WAYS[4] = {"up", "right", "down", "left"}; // (of the child)

    static uint8_t swapTurns(uint8_t b) {
        return uint8_t((b & ~(juraic::BTN_CW | juraic::BTN_CCW)) | (b & juraic::BTN_CW ? juraic::BTN_CCW : 0) | (b & juraic::BTN_CCW ? juraic::BTN_CW : 0));
    }
    // The buttons held as they go to the pad (the two turns the other way round when the game turns so), kept for the fit.
    static constexpr size_t PADS_KEPT = 600;
    uint8_t press(int64_t now, uint8_t b) {
        const uint8_t out = turnsSwapped ? swapTurns(b) : b;
        if (!pads.empty() && pads.back().first >= now) pads.back() = {now, out};
        else pads.emplace_back(now, out);
        while (pads.size() > PADS_KEPT) pads.pop_front();
        return out;
    }
    // A turn or a move held in the frame before, for fewer frames than a tap is held
    // (PlacementAgent::tapHold), is held on to its end. (The last tap of a way, in the frame the engine locks the pair, went
    // out for one frame: lost by a frame of the game under load, the pair locked turned otherwise or a column short.) So
    // too one given earlier in this frame (the driver called twice in a frame: taken back by the second call, the last
    // turn of a way, given as the engine locked the pair, lasted part of a frame, and the real game did not take it).
    uint8_t tapToEnd(int64_t now, uint8_t b) const {
        const auto* placing = placer();
        const int hold = placing ? placing->tapHold : 1;
        for (int k = 0; k < 2 && hold > 1; ++k) {
            const uint8_t given = !pads.empty() && pads.back().first == now ? pads.back().second & TAP_KINDS[k] : 0;
            if (given && !(b & TAP_KINDS[k])) {
                b |= uint8_t((turnsSwapped ? swapTurns(given) : given) & TAP_KINDS[k]);
                continue;
            }
            const uint8_t last = padAt(now - 1) & TAP_KINDS[k];
            if (!last || (b & TAP_KINDS[k])) continue;
            int run = 0;
            for (int64_t q = now - 1; run < hold && (padAt(q) & TAP_KINDS[k]) == last; --q) ++run;
            if (run < hold) b |= uint8_t((turnsSwapped ? swapTurns(last) : last) & TAP_KINDS[k]);
        }
        return b;
    }
    // The buttons decided for the frame `now` of the clock as they go out (gate).
    uint8_t sendable(int64_t now, uint8_t decided) const {
#if JURAIC_REALGAME_MEMORY
        // A contradictory fresh pose must not be accelerated downward while
        // the bounded recovery lets earlier motion commands settle.
        if(nativeContradictionAt_>=0)decided=0;
#endif
        return gate ? gate(now, decided) : decided;
    }
    // The buttons the pad held in the frame `at` of the clock (0 before any). (pads: by the frame, one after the other)
    uint8_t padAt(int64_t at) const {
        const auto after = std::upper_bound(pads.begin(), pads.end(), at, [](int64_t frame, const std::pair<int64_t, uint8_t>& p) { return frame < p.first; });
        return after == pads.begin() ? 0 : std::prev(after)->second;
    }
    // ... as the agent gave them (the two turns as it names them).
    uint8_t givenAt(int64_t at) const { return turnsSwapped ? swapTurns(padAt(at)) : padAt(at); }
    // Where the state after the frame `frame` of the game is in past (past.size(): not there). (The frames of past follow
    // one another: the place is told by the first of them.)
    size_t pastIndex(int64_t frame) const { return indexIn(past, frame); }
    static size_t indexIn(const std::deque<Past>& in, int64_t frame) {
        if (in.empty() || frame < in.front().frame || frame > in.back().frame) return in.size();
        const size_t i = size_t(frame - in.front().frame);
        if (i < in.size() && in[i].frame == frame) return i;
        for (size_t k = 0; k < in.size(); ++k)
            if (in[k].frame == frame) return k;
        return in.size();
    }

    void note(int64_t at, const std::string& line) {
        if (notes) notes->emplace_back(at, line);
    }
    // The placement the pair in play is brought to, noted when it changed - also when the engine locked the pair in the
    // frame it changed (noted before the engine went on, 2 pairs of a record had none noted as they went down) - with why:
    // the AI's second choice, or the nearest one when no way led to the one before any more.
    void noteAim(int64_t now) {
        const auto* placing = placer();
        if (!notes || !placing) return;
        const int aim = placing->targetPlacement();
        juraic::inputdiag::trace.emit(juraic::inputdiag::DRIVER_TARGET,{round,now,pairsSeen,aim,int64_t(placing->diagnosticAgent),
            int64_t(placing->diagnosticRound),int64_t(placing->diagnosticTargetDecision),placing->diagnosticTargetPair,
            placing->diagnosticTargetPair==pairsSeen,placing->steered,placing->againSwitched});
        if (aim != noted) {
            std::string why;
            if (noted >= 0 && aim >= 0)
                why = placing->steered != steeredSeen ? " (no way to the one before: the nearest)" : placing->againSwitched != againSeen ? " (the second choice)" : "";
            if constexpr (REASONS) why += choiceText();
            noted = aim, note(now, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + ": brought to " + placementText(aim) + why);
        }
        steeredSeen = placing->steered, againSeen = placing->againSwitched;
    }
    // Two places of a pair of colours `c` cover the same cells (a pair of one colour either way round).
    static bool samePlace(const juraic::PairControl& a, const juraic::PairControl& b, juraic::Pair c) {
        int ax, ah, cx, ch, sx, sh, tx, th;
        pairHalves(a, ax, ah, cx, ch);
        pairHalves(b, sx, sh, tx, th);
        return (ax == sx && ah == sh && cx == tx && ch == th) || (c.axis == c.child && ax == tx && ah == th && cx == sx && ch == sh);
    }
    static std::string placementText(int id) {
        if (id < 0) return "nothing";
        const juraic::Placement p = juraic::placement(id);
        return "column " + std::to_string(p.x + 1) + ", child " + WAYS[p.dir];
    }
    static std::string controlText(const juraic::PairControl& p) {
        return "column " + std::to_string(p.x + 1) + " row " + std::to_string(p.y + 1) + (p.upper ? " (half up)" : "") + " child " + WAYS[p.dir];
    }

    // A pair begun unseen goes down by itself until it is turned and moved where it goes (PlacementAgent::
    // downWhenPlaced): the engine knows of no garbage that fell while the screen could not be read, and the game's
    // pair, on a field higher than the engine's, lay down before its last move (in rounds drawn with the screen lit as
    // one pair in three appears, the pairs elsewhere than the AI chose were all begun unseen, garbage under most of them).
    void carefulDown(bool on) {
        if (auto* placing = placer()) placing->downWhenPlaced = on;
    }
    // The engine's pairs: those either side has shown (one not known: of the first colour).
    void learnPairs(const Tracker& t) {
        tsumo = juraic::Tsumo{};
        for (size_t i = 0; i < t.pairsLearnt(); ++i) {
            const juraic::Pair p = t.knows(me, int(i)) ? t.pairOf(me, int(i)) : juraic::Pair{1, 1};
            tsumo.piece[(i % juraic::TSUMO_PAIRS) * 2] = p.axis, tsumo.piece[(i % juraic::TSUMO_PAIRS) * 2 + 1] = p.child;
        }
    }

    // The pairs the screen has shown since the pair in play was begun, and that pair's colours once they are known (begun
    // before the screen showed it, of the first colour - learnPairs: the AI then waits for it, ai::PlacementAgent).
    void knowColours(const Tracker& t) {
        const std::tuple<size_t, size_t, int> now{t.pairsLearnt(), t.knownCount(), t.aligns};
        // (a pair read again otherwise at the same place leaves the three counts as they were: its colours are compared too)
        std::vector<uint16_t> shown = t.pairsShown(me);
        if (now == learntAt && shown == coloursShown) return;
        learntAt = now, coloursShown = std::move(shown);
        learnPairs(t);
        const int i = own.nextPair - 1;
        if (own.phase != juraic::Phase::Control || !t.knows(me, i)) return;
        const juraic::Pair c = t.pairOf(me, i);
        own.colors = c;
        for (Past& q : past)
            if (q.state.phase == juraic::Phase::Control && q.state.nextPair - 1 == i) q.state.colors = c;
    }
    std::tuple<size_t, size_t, int> learntAt{0, 0, 0}; // (knowColours: what the screen had shown as it last looked)
    std::vector<uint16_t> coloursShown;                 // (... and the pairs as the own side was shown them, Tracker::pairsShown)

    // The engine begins pair `pair` with the 13th and 14th rows the AI is shown (Follower::withHidden: those Follower
    // made out, and the engine's own in the 13th row where Follower has none there), not those the engine made by
    // putting the pairs, which knows of no garbage: in rounds drawn as the real game, of the pieces in those rows one of
    // them had where the other had none, the engine was right in 49 of 233, Follower in 184. The cells where they
    // differ, those of columns Follower guessed garbage in (SideModel::unsure) and of `guessed` are not sure (unsure13,
    // unsure14), and stay so while their columns' twelve rows stay as they were (begun with the same rows, the engine no
    // longer differs there) - but for those a picture told since (found). The AI plans its ways with them so
    // (PlacementAgent::unsure13).
    void shareHidden(const Follower& f, int pair, uint8_t guessed) {
#if JURAIC_REALGAME_MEMORY
        if(f.memoryRestingField(me) && pair!=f.tracker.side[me].pairs){tellUnsure();return;}
        if(const auto* field=f.memoryField(me);pair==f.tracker.side[me].pairs && field && Follower::shown(own.field)==Follower::shown(*field)){
            own.field=*field;unsure13=unsure14=0;found.clear();unsureRows=Follower::shown(*field);tellUnsure();return;
        }
#endif
        const SideModel& m = f.model[me];
        const juraic::GameField rows = Follower::shown(own.field);
        const uint8_t high = Follower::twelveHigh(rows);
        uint8_t kept = 0;
        for (int x = 0; x < juraic::W; ++x)
            if (rows.f.occupied().column(x) == unsureRows.f.occupied().column(x)) kept |= uint8_t(1u << x);
        unsure13 = uint8_t(guessed | (unsure13 & kept & high)), unsure14 &= kept;
        unsureRows = rows;
        if (m.known) {
            const juraic::GameField& made = m.core.field;
            const uint8_t both = uint8_t(high & Follower::twelveHigh(Follower::shown(made)));
            // A piece in row 14 can float above fewer than twelve visible pieces.
            uint8_t different13 = 0;
            Follower::hiddenDifferences(own.field, made, different13, unsure14);
            unsure13 |= uint8_t((different13 & both) | (m.unsure & high));
            unsure14 |= m.unsure14;
            own.field = Follower::withHidden(own.field, made);
        }
        std::erase_if(found, [&](const Found& c) { return rows.f.occupied().column(c.x) != c.rows; });
        for (const Found& c : found) (c.row14 ? unsure14 : unsure13) &= uint8_t(~(1u << c.x));
        withFound(own.field);
        tellUnsure();
        if (!unsureColumns()) return;
        std::string columns;
        for (int x = 0; x < juraic::W; ++x)
            if (unsureColumns() >> x & 1) columns += " " + std::to_string(x + 1);
        note(f.tracker.frame, std::string(seatName()) + " pair " + std::to_string(pair) + ": the 13th and 14th rows not sure over columns" + columns);
    }
    // The cells pictures told (found) in `g`, where their columns' twelve rows are as they were then.
    void withFound(juraic::GameField& g) const {
        const juraic::GameField rows = Follower::shown(g);
        for (const Found& c : found) {
            if (rows.f.occupied().column(c.x) != c.rows) continue;
            if (c.row14) g.row14[size_t(c.x)] = c.cell;
            else g.f.set(c.x, 12, c.cell);
        }
    }
    // What the AI is shown with the own side `p` at the frame `at` (Follower::observeAt), with the cells pictures told.
    void observe(const Follower& f, const juraic::Player& p, int64_t at, juraic::ai::Observation& o) const {
        f.observeAt(me, rules, p, at, o);
#if JURAIC_REALGAME_MEMORY
        // Keep the recovered pair's already-public colours available on every
        // observation; an unread NEXT must not erase the current pair again.
        if(nativeFallbackPair_==pairsSeen && p.phase==juraic::Phase::Control && p.nextPair==pairsSeen && p.colors.axis && p.colors.child){
            const int current=p.nextPair-1;
            if(current>=0 && !o.mine().known(current)){
                auto& visible=o.ownTsumo && o.me==1?o.tsumo1:o.tsumo;
                visible.pairs.resize(size_t(current)+1,juraic::Pair{o.rules.palette[0],o.rules.palette[0]});
                visible.pairs[size_t(current)]=p.colors;
            }
        }
        if(f.memoryRestingField(me)){
            if(!f.memoryField(me) || pairsSeen!=f.tracker.side[me].pairs || p.moves!=f.tracker.side[me].pairs-1)o.player[me].field=p.field;
            return;
        }
#endif
        withFound(o.player[me].field);
        if constexpr (REASONS) shownIncoming = o.player[me].incoming;
    }
    mutable juraic::Incoming shownIncoming; // (REASONS: the garbage coming to the own side, as the AI was last shown it)
    // The kind of the AI's last choice (ai::X3Pace::kind) and the garbage coming as it was shown, for the note of a
    // placement (REASONS).
    std::string choiceText() const {
        static constexpr const char* KIND_WORDS[] = {"none", "win", "answer", "answer-build", "poke", "build", "fire", "clear", "crush", "crush-build"};
        static_assert(std::size(KIND_WORDS) == size_t(juraic::ai::X3Pace::KINDS), "a word for every kind of choice");
        const auto* pace = dynamic_cast<const juraic::ai::X3Pace*>(agent.get());
        const std::string coming = "coming " + std::to_string(shownIncoming.pending) + " pending " + std::to_string(shownIncoming.confirmed) + " confirmed";
        if (!pace) return " [" + coming + "]";
        const int k = int(pace->kind);
        return std::string(" [") + (k >= 0 && k < juraic::ai::X3Pace::KINDS ? KIND_WORDS[k] : "?") + (pace->guardedNow ? ", guarded" : "") + "; " + coming + "]";
    }
    // The cells not sure of, for the ways of the AI (PlacementAgent::unsure13, seenAfter: a way planned again after a
    // picture showed the pair otherwise begins lag + SEEN_AFTER frames after the frame shown - the next picture, and the
    // frame the way is planned in).
    static constexpr int SEEN_AFTER = 3;
    void tellUnsure() {
        if (auto* placing = placer())
            placing->unsure13 = unsureWays ? unsure13 : 0, placing->unsure14 = unsureWays ? unsure14 : 0, placing->seenAfter = lag + SEEN_AFTER;
    }
    // A new own pair was seen: the engine takes the side as it was then (the pair about to appear), with the pairs
    // the screen has shown.
    void begin(const Follower& f, const SideTrack& side) {
        const Tracker& t = f.tracker;
        fit(f); // (the pair before, whose pictures are all in)
        const juraic::GameField engine = own.field; // (as the engine left it after the pair before)
        const bool sameRound = begunRound == t.rounds;
        begunRound = t.rounds;
        own = juraic::Player{};
        own.field = f.model[me].known ? f.model[me].core.field : side.under; // (with the 13th and 14th rows the moves followed put there)
        if (sameRound
#if JURAIC_REALGAME_MEMORY
            && !f.memoryField(me)
#endif
        ) own.field = hiddenFromEngine(own.field, engine);
        shareHidden(f, side.pairs, 0);
        own.phase = juraic::Phase::Next;
        own.wait = 1;
        own.nextPair = own.moves = side.pairs - 1;
        if (f.model[me].known) own.scoring = f.model[me].core.scoring;
        learnPairs(t);
        carefulDown(false);
        // (seen late, it was in play already in the frame of the picture: it is taken as appearing in that frame)
        next = seen.appearedAt + (seen.late ? 0 : 1);
        // (the frames from the picture to now have passed: at least the frames the picture is behind)
        start(f, t.frame + lag, std::string(seatName()) + " pair " + std::to_string(side.pairs) + " begun" + (seen.late ? " (seen late)" : "") + ": seen in frame " +
                                    std::to_string(seen.appearedAt) + ", the engine from frame " + std::to_string(next) + ", lag " + std::to_string(lag));
        begunAt = active ? t.frame : -1;
    }
    // What the buttons asked of the pair to come while it had not appeared (Rules::preInput: a turn pressed, a move pressed
    // or held to its repeat, up to Timing::preFrames frames before a pair can be moved, is done in its first frame), kept
    // in `p`, which waits for its pair, to appear in the frame `first`: the frames before it played with what the pad held
    // for them, as the game took it. (Begun with none of it, a pair begun early that appeared later than foreseen had the
    // turn sent for its first frame taken by the game before it appeared, and done as it appeared: the engine, begun
    // again from the screen, knew of no turn, sent it once more, and the pair went down turned once too often - six pairs
    // of a record of the real game.)
    void remembered(juraic::Player& p, int64_t first, const juraic::Timing& timing) const {
        if (!rules.preInput || p.phase != juraic::Phase::Next) return;
        const int frames = timing.preFrames + timing.repeatDelay;
        juraic::Player q = p;
        q.turnQueued = q.sideQueued = q.turnAge = q.sideAge = q.sideHeld = 0;
        q.buttons = givenAt(first - frames - 1 - lag);
        q.wait = frames + 1;
        for (int64_t g = first - frames; g < first; ++g) {
            juraic::Incoming nobody;
            juraic::advancePlayer(q, nobody, givenAt(g - lag), tsumo, rules, timing, 0);
        }
        if (q.phase == juraic::Phase::Next && q.wait == 1) p = q;
    }
    // A pair begun early that the screen shows appear in another frame than the engine foresaw, over the field it was begun
    // over, at most RETIME_EARLY frames sooner or RETIME_LATE later: the engine is set to the frame it appeared in - what
    // the pad held before that frame asked of it as the game took it (remembered), the frames since played with the
    // buttons that went out for them -, and the placement chosen for it stands: its way there is planned again from where
    // the engine has the pair now. False: not so, and the pair is begun from the screen (begin). (Begun from the screen,
    // the AI chose again while the pair fell - on the real game the placement of 172 pairs of 176 taken so was gone for
    // some frames, the pair held down meanwhile, and its last move came as it lay. In a record of the real game driven
    // so, 69 pairs seen a frame sooner or one or two later than foreseen were set to that frame and all went where the
    // AI chose; of 14 seen three to nine frames later, begun from the screen then, 6 went elsewhere - the turn sent
    // before they appeared done as they appeared, and sent once more. Later than RETIME_LATE the pair is begun from the
    // screen: the game stood still, or garbage the engine knows nothing of fell first.)
    static constexpr int RETIME_EARLY = 2, RETIME_LATE = 10;
    bool retime(const Follower& f, const SideTrack& side) {
        const Tracker& t = f.tracker;
        const int64_t first = seen.appearedAt + (seen.late ? 0 : 1);
        const int64_t foreseen = earlyAt, off = seen.appearedAt - foreseen;
        if (!placer() || againFor == pairsSeen || startNext != earlyAt + 1 || startOwn.phase != juraic::Phase::Next) return false;
        if (off < -RETIME_EARLY || off > RETIME_LATE || first >= t.frame + lag) return false;
        if (!(Follower::shown(startOwn.field) == Follower::shown(side.under))) return false;
        own = startOwn;
        own.wait = 1;
        next = first;
        remembered(own, next, ownTiming(t));
        startOwn = own, startNext = next, shiftBegun = seen.movedAt, putAim = -1;
        earlyAt = next - 1; // (the picture of that frame shows it as it appears: correct)
        past.clear();
        checked = shownAt = doubtAt = -1;
        begunAt = seen.late ? -1 : t.frame;
        active = true, following = false, untilLocked = false;
        note(t.frame, std::string(seatName()) + " pair " + std::to_string(side.pairs) + " set to the frame it appeared in" + (seen.late ? " (seen late)" : "") + ": seen in frame " +
                          std::to_string(seen.appearedAt) + ", foreseen in frame " + std::to_string(foreseen) + ", the engine from frame " + std::to_string(next) +
                          " with what the pad held, lag " + std::to_string(lag));
        while (active && next < t.frame + lag) {
            const uint8_t took = givenAt(next - lag);
            juraic::Incoming nobody;
            juraic::advancePlayer(own, nobody, took, tsumo, rules, ownTiming(t), t.roundFrame(next));
            past.push_back({next, own, took});
            ++next;
            if (own.phase != juraic::Phase::Next && own.phase != juraic::Phase::Control) lockEngine(t.frame);
        }
        if (active) steer(f);
        return true;
    }
    // The frame of the picture the pair in play was begun from, as the screen showed it (-1: not begun so). That picture
    // shows it where the engine has it: one picture after it that shows the pair in the 13th row puts nothing right until
    // a second one shows it alike (correct). (Put right for one picture, pairs read upside down in the 13th row a column
    // aside went down there, 3 of the pairs elsewhere than the AI chose in 1440 rounds drawn as the real game. Not for a
    // picture lower: under garbage the engine has the pair a row off at times, and waited for, a pair was left alone.)
    int64_t begunAt = -1;

    // The frame the next pair appeared in (as the screen would show it first), when the window of the next pairs has
    // moved on since the last pair appeared (it moves on only after that pair is put): as the engine foresees it, waiting
    // for it, or else the frame after the window stood still moved on (on the real game it stands still a frame before
    // the pair shows - the engine may still run a chain the game did not have). Never before that frame: garbage the
    // engine knows nothing of falls first at times, and the pair comes later than the engine foresees it (begun at the
    // frame foreseen, the engine ran the pair down by itself to where it locks, and nothing was pressed while the
    // game's pair was in the air: in rounds drawn so, pairs left alone 9 times in 32, 1 in 31 after). Nor more than a
    // frame after it: the engine, its field made by pairs begun unseen, may wait longer than the game (5 frames late
    // after three pairs unseen in a row, and the pair was left alone for more than 10 frames, in a round drawn with a
    // light of 120 frames). -1: no pair has come.
    // The first pair of a round, followed from its beginning, appears in the frame the round's first pairs appear in on
    // both sides (Tracker::roundStart: the first pair of either side seen), or else the frame after the window stood still
    // moved on. (Begun only once the screen showed it, a first pair under a light of 80 frames fell by itself for 76 frames
    // in a round drawn so.)
    int64_t appeared(const Tracker& t) const {
        const SideTrack& side = t.side[me];
        if (pairsSeen == 0) {
            if (!t.fromStart || side.pairs > 0 || side.unseen > 0) return -1;
            return t.roundStart >= 0 ? t.roundStart + t.timing.firstSpawn : seen.movedAt >= 0 ? seen.movedAt + 1 : -1;
        }
        // (Two pairs alike in the window, moved on to a third alike, tell of no move by the pairs shown, and such a pair,
        //  lit as it appears, is begun only as the screen shows it. The window gone away for a few readings and standing
        //  again as it stood is not taken for that move: played again so, four records of the real game had one to
        //  three pairs each begun unseen that had not come - as a round ended, under a long light.)
        if (!following || own.phase == juraic::Phase::Control || !seen.movedForNext(t.pairGap)) return -1;
        const int64_t shown = seen.movedAt + 1;
        return own.phase == juraic::Phase::Next && own.wait <= 2 ? std::clamp(next + own.wait - 2, shown, shown + 1) : shown;
    }
    // The next pair has come and the screen does not show it: BLIND_AFTER frames after it appeared, the screen of the own
    // side not read (a light over it). On the real game the screen of 2P read nothing for 30 frames as a pair appeared,
    // and nothing played the pair until the screen showed it. So too with the side read clear: words drawn over the field
    // read as pieces above them, and the pair is not found under them. On the real game the words of an all clear stood
    // over the field of 2P for more than 900 frames, read clear, and every pair that came was left to fall by itself.
    // A pair has come when the window has moved on since the pair in play was begun. (Counted by the pairs the window
    // tells were put unseen, a window of two pairs alike read otherwise for three pictures put that count one ahead, and
    // the window moving on after it was taken for no pair: no pair was begun to the end of the round.)
    bool blindDue(const Follower& f, int64_t now) const {
        const Tracker& t = f.tracker;
        const int64_t appears = appeared(t);
        return blindFor < 0 && (pairsSeen == 0 || movedSinceBegun()) && appears >= 0 && now >= appears + BLIND_AFTER;
    }
    // The next pair, begun unseen, of the colours learnt: the engine goes on from where it stopped (a chain it still ran
    // run to its end at once), the pair appearing in the frame it came; the screen puts it right when it shows it.
    void beginBlind(const Follower& f, int64_t now) {
        const Tracker& t = f.tracker;
        const int64_t appears = appeared(t);
        // (as wait: the field dead only as the pair would appear)
        for (int k = 0; k < 600 && own.phase != juraic::Phase::Next && own.phase != juraic::Phase::Control && own.phase != juraic::Phase::Dead; ++k) {
            juraic::Incoming nobody;
            juraic::PlayerEvents e = juraic::advancePlayer(own, nobody, 0, tsumo, rules, ownTiming(t), t.roundFrame(next));
            juraic::settlePlayer(own, rules, ownTiming(t), noGarbage, e);
        }
        if (own.phase != juraic::Phase::Next) return;
        // (garbage the screen showed come to rest after the pair before: the field as the last clear picture showed it,
        //  standing, with the engine's 13th and 14th rows, and garbage in the 13th row of a column read twelve high as
        //  far as the screen tells - begun on the engine's field, which knows of no garbage, the pair was planned over a
        //  column the garbage had made twelve high and locked where it appeared, 3 pairs of 78 in rounds drawn so; with
        //  the 13th row as the engine had it, over a column the garbage had made thirteen high, and went two columns
        //  short)
        const SideTrack& side = t.side[me];
        const juraic::GameField engineShown = Follower::shown(own.field);
        uint8_t guessed = 0;
        if (side.loose == 0 && !(side.resting == engineShown) && Follower::fits(side.resting, engineShown)) {
            own.field = Follower::withGarbage(side.resting, own.field, rules.maxGarbagePerDrop / juraic::W, guessed);
            note(t.frame, std::string(seatName()) + " pair " + std::to_string(side.pairs + side.unseen + 1) + ": the field with the garbage the screen showed");
        }
        shareHidden(f, side.pairs + side.unseen + 1, guessed);
        // (the colours learnt since the last pair begun: from the third pair begun unseen in a row on, the engine had
        //  none, put pairs of no colour, and its field stayed lower than the game's)
        learnPairs(t);
        carefulDown(true);
        own.wait = 1;
        next = appears + 1;
        pairsSeen = t.side[me].pairs + t.side[me].unseen + 1;
        blindFor = pairsSeen, blindAt = appears;
        earlyFor = -1;
        start(f, now + lag, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " begun unseen: the screen not showing it, the engine had it appear in frame " +
                                std::to_string(appears) + ", lag " + std::to_string(lag));
    }
    // The next pair is begun early (early) when its first button, sent now, reaches the game in the frame the engine
    // foresees it in, and the engine is sure of it: the pair before begun as the screen showed it and put where the
    // engine has it - twelve rows as the screen shows them, nothing of it in the air -, no garbage on its way, every
    // picture of the own side clear for EARLY_CLEAR frames, and the other side still. (Under a light garbage fell on
    // 2P: the engine, which knows of none, foresaw the pair as it fell and put it, and the screen showed the pair
    // appear only after the light; it was not taken again, and fell by itself, in rounds drawn so. A chain of the other
    // side may send garbage the notice does not show yet.)
    static constexpr int EARLY_CLEAR = 30;
    bool earlyDue(const Follower& f, int64_t now) const {
        const Tracker& t = f.tracker;
        const SideTrack& side = t.side[me];
        if (!early || pairsSeen == 0 || blindFor >= 0 || earlyFor >= 0 || !following || own.phase != juraic::Phase::Next || own.wait > 2) return false;
        if (f.notice[me] != 0 || side.loose != 0 || side.pairs != pairsSeen || side.unseen != 0) return false;
        if (now - unclearAt < EARLY_CLEAR || !t.still(1 - me)) return false;
        // (nor after a pair locked with a piece in the 12th row or above: the game shows the next pair later than the
        //  engine has it - three records of the real game: of 41 pairs begun early that appeared five to nine frames
        //  after the frame foreseen, 32 came after a pair with a piece in the 13th row or above, and in a fourth the
        //  two that still came so late after pairs whose highest piece lay in the 12th; a quick turn sent for one, its
        //  first press before the pair and lost, turned it once, and it locked as it appeared, the down button held.
        //  The window tells when it comes: beginByWindow.)
        if (lockedHigh == pairsSeen) return false;
        // (nor before the pictures have told the lag and the way of the turns as the driver has them: the first turn of a
        //  pair begun early is taken in the frame it appears in and shown late, and a turn the other way round, or a frame
        //  late, was put right too late - pairs begun so went down turned otherwise, 3 of 77 in rounds drawn with the turns
        //  of the pad the other way round, the lag a frame off as they began, turns shown 6 frames late). A lag measured a
        //  frame off will do: the pair is begun as its first button reaches it with the shorter of the two, so that it
        //  reaches the pair a frame after it appeared with the longer, never before it - on the real game a pair's
        //  pictures fit one lag or the next, and the lags measured were a frame off the driver's for long.
        if (!settled()) return false;
        if (!side.clear || !(Follower::shown(own.field) == Follower::shown(side.resting))) return false;
        return now + std::min(lag, measuredLag()) >= next + own.wait - 1; // (the frame the engine has the pair appear in)
    }
    bool settled() const { return turnsOther <= -TURN_MARGIN && int(lags.size()) >= FIT_PAIRS && std::abs(measuredLag() - lag) <= 1; }
    // ... begun with the engine as it stands, the pair appearing in the frame foreseen (as begin: the pair before fitted).
    void beginEarly(const Follower& f, int64_t now) {
        const Tracker& t = f.tracker;
        const int64_t appears = next + own.wait - 2;
        pairsSeen = t.side[me].pairs + 1;
        ++begunByFrame;
        // (the pair before, whose pictures are all in, kept before start clears its engine - fitted after, as begin does,
        //  its pictures were set against the engine of the pair begun, and the lag of a pad 5 late was taken as 6 -, and
        //  fitted as the next pair is begun: the screen shows where it lies only later)
        fitLater(f);
        fitted = std::make_unique<Fitted>(toFit(pairsSeen - 1));
        shots.clear();
        watchFitted(f);
        learnPairs(t);
        carefulDown(false);
        own.wait = 1;
        next = appears + 1;
        earlyFor = pairsSeen, earlyAt = appears, earlyShifted = false;
        start(f, std::max(now + lag, next), std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " begun early: the engine has it appear in frame " + std::to_string(appears) + ", lag " +
                                                std::to_string(lag));
    }
    // The next pair is begun early by the window too (beginByWindow) when the engine could not foresee it - garbage on its
    // way or falling, the other side moving, a light over the own side a while before, the engine's field not the
    // screen's: the window of the next pairs goes away from where it stood WINDOW_SLIDE frames before the screen shows the
    // pair. (In the four play tests of 11-03 and 11-04, the window of 2P read away from where it stood for WINDOW_AWAY
    // readings in a row with the pair before found put and the own side still: the pair seen 7 frames after for 2120
    // pairs of 2311, 6 or 8 for 137 of them - 8 for 66 -; no pair seen in 20 frames 80 times, the pair coming unseen or
    // seen late at most of them.) Begun so with the own side read clear and still - the garbage that fell on it at
    // rest -, the pair before found put, and the lag and the way of the turns told as for a pair begun early, on the
    // field the screen shows; its first button reaching the pair WINDOW_SPARE frames after the frame after it appears,
    // so that a pair seen a frame later than WINDOW_SLIDE does not take it before it is there (a pair taking its first
    // turn before it appears may not turn: begun early with the lag a frame off, 3 pairs of 77 went down turned
    // otherwise in rounds drawn so).
    static constexpr int WINDOW_SLIDE = 7, WINDOW_AWAY = 2, WINDOW_SPARE = 1;
    bool windowDue(const Follower& f, int64_t now) const {
        const Tracker& t = f.tracker;
        const SideTrack& side = t.side[me];
        const SideModel& m = f.model[me];
        if (!early || pairsSeen == 0 || blindFor >= 0 || earlyFor >= 0 || !following) return false;
        if (side.pairs != pairsSeen || side.unseen != 0 || side.loose != 0 || !t.still(me) || side.words.any) return false;
        if (m.followed != pairsSeen - 1 && !(m.lying && m.index == pairsSeen - 1)) return false;
        if (windowOddFor < WINDOW_AWAY || side.asStood || !seen.awayForNext(t.pairGap) || !settled()) return false;
        // (not long after: the screen shows the pair then, or the window tells it came unseen)
        const int64_t first = seen.awayAt + WINDOW_SLIDE + 1 + WINDOW_SPARE, at = now + std::min(lag, measuredLag());
        return at >= first && at <= first + 2;
    }
    void beginByWindow(const Follower& f, int64_t now) {
        const Tracker& t = f.tracker;
        const SideTrack& side = t.side[me];
        // (the engine on to the frame its next pair would appear in, a chain it still ran run to its end: as beginBlind)
        for (int k = 0; k < 600 && own.phase != juraic::Phase::Next && own.phase != juraic::Phase::Control && own.phase != juraic::Phase::Dead; ++k) {
            juraic::Incoming nobody;
            juraic::PlayerEvents e = juraic::advancePlayer(own, nobody, 0, tsumo, rules, ownTiming(t), t.roundFrame(next));
            juraic::settlePlayer(own, rules, ownTiming(t), noGarbage, e);
        }
        if (own.phase != juraic::Phase::Next) return;
        // (the twelve rows as the screen shows them: the engine's with the garbage that fell, its 13th row as far as the
        //  screen tells; the engine otherwise than that, the pair is begun from the screen)
        const juraic::GameField engineShown = Follower::shown(own.field);
        uint8_t guessed = 0;
        if (!(side.resting == engineShown)) {
            if (!Follower::fits(side.resting, engineShown)) return;
            own.field = Follower::withGarbage(side.resting, own.field, rules.maxGarbagePerDrop / juraic::W, guessed);
        }
        const int64_t appears = seen.awayAt + WINDOW_SLIDE;
        pairsSeen = side.pairs + 1;
        fitLater(f); // (as beginEarly)
        fitted = std::make_unique<Fitted>(toFit(pairsSeen - 1));
        shots.clear();
        watchFitted(f);
        shareHidden(f, pairsSeen, guessed);
        learnPairs(t);
        carefulDown(guessed != 0);
        own.wait = 1;
        next = appears + 1;
        earlyFor = pairsSeen, earlyAt = appears, earlyShifted = false;
        start(f, std::max(now + lag, next), std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " begun early by the window: it went away in frame " + std::to_string(seen.awayAt) +
                                                ", the pair to appear in frame " + std::to_string(appears) + ", lag " + std::to_string(lag));
    }
    // (REASONS) In the first frame the next pair would be begun early (its first button reaching the frame the engine
    // foresees), what of earlyDue kept it from it - every condition that did, not the first only -, kept for the note
    // of the pair as it is begun from the screen (noteNotEarly).
    int whyFor = -1;         // the pair (pairsSeen) after which the next one was looked at so
    std::string whyNotEarly; // ... and what kept it from being begun early ("" : nothing)
    void watchEarly(const Follower& f, int64_t now) {
        const Tracker& t = f.tracker;
        const SideTrack& side = t.side[me];
        const int lead = lags.empty() ? lag : std::min(lag, measuredLag());
        if (!early || pairsSeen == 0 || whyFor == pairsSeen || !following || own.phase != juraic::Phase::Next || own.wait > 2 || now + lead < next + own.wait - 1) return;
        whyFor = pairsSeen;
        std::string w;
        const auto add = [&](const std::string& s) { w += (w.empty() ? "" : ", ") + s; };
        if (blindFor >= 0 || earlyFor >= 0) add(std::string("blind (the pair before begun ") + (blindFor >= 0 ? "unseen" : "early") + ", not shown)");
        if (turnsOther > -TURN_MARGIN) add("settle (the way of the turns " + std::to_string(turnsOther) + ")");
        if (int(lags.size()) < FIT_PAIRS) add("settle (" + std::to_string(lags.size()) + " lags measured)");
        else if (std::abs(measuredLag() - lag) > 1) add("settle (lag " + std::to_string(lag) + ", measured " + std::to_string(measuredLag()) + ")");
        if (f.notice[me] != 0) add("notice (" + std::to_string(f.notice[me]) + ")");
        if (side.loose != 0 || side.pairs != pairsSeen || side.unseen != 0)
            add("side (" + std::to_string(side.loose) + " in the air, counted " + std::to_string(side.pairs) + " unseen " + std::to_string(side.unseen) + ")");
        if (now - unclearAt < EARLY_CLEAR) add("unclear (" + std::to_string(now - unclearAt) + " frames ago)");
        if (!t.still(1 - me))
            add(std::string("other (") + (f.model[1 - me].running ? "its chain or garbage" : !t.side[1 - me].clear ? "not read" : t.side[1 - me].loose ? "pieces in the air" : "its field changed") + ")");
        if (!side.clear || !(Follower::shown(own.field) == Follower::shown(side.resting))) add(side.clear ? "field (not as the engine's)" : "field (not read)");
        whyNotEarly = w;
    }
    // ... noted as pair `pair` is begun from the screen.
    void noteNotEarly(const Tracker& t, int pair) {
        if (!early || pair < 2) return;
        const std::string why = whyFor == pair - 1 ? (whyNotEarly.empty() ? "none (begun from the screen first)" : whyNotEarly) : "foreseen (the engine did not foresee it in time)";
        note(t.frame, std::string(seatName()) + " pair " + std::to_string(pair) + " not begun early: " + why);
    }
    // (REASONS) The next pair appears with the own side not read (the frame appeared tells): noted with the points read
    // unsure, and again as the side is read clear, with the readings in between (how long a light lasts as pairs come).
    int lightChecked = -1;  // the pair (pairsSeen) after which the next one's appearing was looked at
    int lightFor = -1;      // the pair that appeared so, until the side is read clear (-1: none)
    int64_t lightFrom = -1, lightRead = -1;
    int lightReadings = 0, lightPoints = 0;
    void watchLight(const Tracker& t) {
        const SideTrack& side = t.side[me];
        if (lightFor >= 0) {
            if (t.frame == lightRead) return;
            lightRead = t.frame;
            if (!side.clear) {
                ++lightReadings, lightPoints = std::max(lightPoints, t.last.side[me].unsure);
                return;
            }
            note(t.frame, std::string(seatName()) + " pair " + std::to_string(lightFor) + ": the own side read clear again after " + std::to_string(lightReadings) + " readings not clear, " +
                              std::to_string(t.frame - lightFrom) + " frames after it appeared (" + std::to_string(lightPoints) + " points unsure at most)");
            lightFor = -1;
            return;
        }
        if (lightChecked == pairsSeen) return;
        const int64_t comes = appeared(t);
        if (comes < 0 || t.frame < comes) return;
        lightChecked = pairsSeen;
        if (side.clear) return;
        lightFor = pairsSeen + 1, lightFrom = comes, lightRead = t.frame, lightReadings = 1, lightPoints = t.last.side[me].unsure;
        note(t.frame, std::string(seatName()) + " pair " + std::to_string(lightFor) + " appears with the own side not read: " + std::to_string(lightPoints) + " points unsure");
    }
    // The pair in play begun (begin, beginBlind, beginEarly) with the engine as it is set, noted so (`line`): the frames
    // of the game before `at` have passed - the agent decides them, the game took what the pad held.
    void start(const Follower& f, int64_t at, const std::string& line) {
#if JURAIC_REALGAME_MEMORY
        if(nativeRecoveryPair_!=pairsSeen){nativeRecoveryAt_=nativeContradictionAt_=-1;nativeRecoveryState=0;}
#endif
        {const auto* a=placer();juraic::inputdiag::trace.emit(juraic::inputdiag::DRIVER_START,{
            f.tracker.rounds,pairsSeen,f.tracker.frame,at,next,a?a->targetPlacement():-1,
            a?a->diagnosticTargetPair:-1,a?int64_t(a->diagnosticTargetDecision):0});}
        startOwn = own, startNext = next, shiftBegun = seen.movedAt, putAim = -1, sentFor = false, retaking = false;
        wentHigh = false, stripped = 0;
        past.clear();
        checked = shownAt = doubtAt = begunAt = -1;
        active = true, following = false, untilLocked = false;
        ++played;
        noted = -2;
        note(f.tracker.frame, line);
        bool same = true;
        while (active && next < at) same = play(f, false) && same;
        if (!same) steer(f);
    }

    // The engine's pair is in the column and turned the way of the placement chosen for it (none chosen: taken as there).
    bool overTarget() const {
        const auto* placing = placer();
        const int id = placing ? placing->targetPlacement() : -1;
        if (id < 0) return true;
        const juraic::Placement want = juraic::placement(id);
        if (own.pair.x == int(want.x) && own.pair.dir == want.dir) return true;
        // (a pair of one colour: the same two columns, upright or lying, either way round)
        if (own.colors.axis != own.colors.child) return false;
        const bool upright = own.pair.dir == juraic::UP || own.pair.dir == juraic::DOWN, wantUpright = want.dir == juraic::UP || want.dir == juraic::DOWN;
        if (upright != wantUpright) return false;
        return upright ? own.pair.x == int(want.x) : std::min(int(own.pair.x), own.pair.childX()) == std::min(int(want.x), want.childX());
    }
    bool highHeld = false; // the down button the agent asked for was not sent for a pair that has been in the 13th row (play)
    bool wentHigh = false; // the engine has had the pair in play in the 13th row since it was begun (start)
    // Frames in a row in which nothing was sent for a pair in play because a button the agent asked for was held back
    // (play), and how many there may be; the frames after the one a pair was foreseen in for which its turns wait (play).
    int stripped = 0;
    static constexpr int STRIP_MAX = 6, WALLED_WAIT = 6;
    // Pairs appear between two columns twelve high in `g`: a turn there is a quick turn.
    static bool walled(const juraic::GameField& g) {
        const juraic::detail::Cells c(g);
        return !c.free(juraic::SPAWN_X - 1, juraic::SPAWN_Y) && !c.free(juraic::SPAWN_X + 1, juraic::SPAWN_Y);
    }

    // One frame of the game: the agent decides it (its buttons are sent), or it took what was held. False when the
    // agent decided other buttons than those the frame took.
    bool play(const Follower& f, bool send) {
        juraic::ai::Observation o;
        observe(f, own, next, o);
        tellHeld();
        const auto* placing = placer();
        const int64_t revisions = placing ? placing->revisedChoices : 0;
        const uint8_t wanted = uint8_t(agent->frame(o) & ~juraic::BTN_DROP);
        const auto diagnosticNext=next;
        if (placing && placing->revisedChoices != revisions)
            note(next, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " choice renewed: the field or known pairs changed");
        // (a tap the agent lets go before its end - its way planned again, a picture put right - is held to its end: one
        //  that went out for a frame as a pair was put right was lost by a frame of the game under load now and then)
        // (retaking: the down button of a pair taken up again waits, once a turn or a move went out for it, for a picture
        //  that shows them taken - confirmRetaken)
        uint8_t out = wanted;
        // Resume the final drop once the picture confirms the last tap.
        if (send && !out && !retaking && rules.cancel && placing && own.phase == juraic::Phase::Control &&
            placing->waitingToDrop(own.nextPair)) {
            const auto& side = f.tracker.side[me];
            const auto& pose = side.pair.at;
            if (side.pairs == pairsSeen && side.inHand && side.clear && side.pair.seen &&
                pose.x == own.pair.x && pose.y == own.pair.y && pose.dir == own.pair.dir &&
                juraic::placementId(own.pair.placement()) == placing->targetPlacement())
                out = juraic::BTN_DOWN;
        }
        if (send && retaking) {
            if (wanted & (TAP_KINDS[0] | TAP_KINDS[1])) retakeTapAt = next - lag;
            if (retakeTapAt >= 0) out = uint8_t(out & ~juraic::BTN_DOWN);
        }
        // (no turn for a pair begun early that the screen has not shown yet, where pairs come between two columns twelve
        //  high: a turn that reaches the game before the pair - it appeared a frame or two later than foreseen - begins
        //  a quick turn that leaves the axis where it is (Timing::queuedTurnBelow), and the way up into the 13th row is
        //  lost: two pairs of two records of the real game went down where they had appeared. The turns go out once the
        //  screen has shown the pair, or for the frame WALLED_WAIT + 1 frames after the one it was foreseen in - lit as it
        //  appears, the screen does not show it for long; the way is planned again then. Not for a pair begun unseen: it
        //  is begun after the frame it was foreseen in.)
        // (What is held back here and below leaves no pair without a button for long: at most STRIP_MAX frames in a row
        //  with nothing sent for a pair in play because of it - held back longer, a pair lit as it appeared took no
        //  button for ten frames in rounds drawn so.)
        const bool may = send && stripped < STRIP_MAX;
        const uint8_t asked = out;
        if (may && (out & (juraic::BTN_CW | juraic::BTN_CCW)) && earlyFor == pairsSeen && next <= earlyAt + WALLED_WAIT && walled(own.field))
            out = uint8_t(out & ~(juraic::BTN_CW | juraic::BTN_CCW)), highHeld = true, ++walledHeld;
        // (no down button for a pair that has been up in the 13th row and is not yet over its column, turned its way:
        //  aloft, a pair steps down half a cell 13 frames after its last step, and the way over a column twelve high must
        //  be made before that - a down button taken there, while a second choice was on its way, left one frame for the
        //  first move on a record of the real game, and the three moves over the column came to nothing. Nor once the
        //  engine has it a step lower again: where the game's pair is half a cell off the engine's, it may be up there
        //  still. The way is planned again from where the pair is then: highHeld, drive.)
        if (own.phase == juraic::Phase::Control && own.pair.y >= 12) wentHigh = true;
        if (may && (out & juraic::BTN_DOWN) && own.phase == juraic::Phase::Control && wentHigh && !overTarget()) out = uint8_t(out & ~juraic::BTN_DOWN), highHeld = true;
        // (nor in the two frames after a quick turn: on a record of the real game a down button sent for one frame, in the
        //  frame after the quick turn, was not taken - the pair stood half a cell above the engine's for twelve frames;
        //  of 44 others sent for one frame, 43 were taken as the engine had it)
        if (may && (out & juraic::BTN_DOWN) && own.phase == juraic::Phase::Control && own.pair.quickLock > 0 && own.pair.quickLock + 1 >= f.tracker.timing.quickTurnLock)
            out = uint8_t(out & ~juraic::BTN_DOWN), highHeld = true;
        if (send) stripped = own.phase == juraic::Phase::Control && !out && asked ? stripped + 1 : 0;
        if (send) held = sendable(next - lag, tapToEnd(next - lag, out)), sentFor = true;
        // (a frame whose buttons went out before took what the pad held lag frames before it: a pair begun early and
        //  taken again from the screen, as it was held now, had its first move played twice, a column too far)
        const uint8_t took = send ? held : givenAt(next - lag);
        juraic::Incoming nobody;
        juraic::advancePlayer(own, nobody, took, tsumo, rules, ownTiming(f.tracker), f.tracker.roundFrame(next));
        past.push_back({next, own, took});
        if (past.size() > 240) past.pop_front();
        ++next;
        {const auto* a=placer();juraic::inputdiag::trace.emit(juraic::inputdiag::AGENT_FRAME,{f.tracker.rounds,pairsSeen,o.frame,
            a?int64_t(a->diagnosticAgent):0,a?int64_t(a->diagnosticRound):0,a?int64_t(a->diagnosticTargetDecision):0,
            a?a->diagnosticTargetPair:-1,a?a->targetPlacement():-1,wanted,took,send,diagnosticNext,next});}
        if (own.phase != juraic::Phase::Next && own.phase != juraic::Phase::Control) lockEngine(f.tracker.frame);
        return wanted == took;
    }

    // The engine has locked the pair in play, in the frame `at` of the clock: nothing is pressed for it but the down
    // button (holdDown), where it locked it is kept for Follower (tick), and the placement it was brought to (target).
    void lockEngine(int64_t at) {
        // (not when no button has been sent for it since it was begun: the placement chosen then moved none - a pair seen
        //  late, put as the frames that had passed were played again, was counted against a placement chosen after it was put)
        const auto* placing = placer();
        putAim = placing && sentFor ? placing->targetPlacement() : -1;
#if JURAIC_REALGAME_MEMORY
        putDecision_=placing?placing->diagnosticTargetDecision:0;
#endif
        stop(), following = true, untilLocked = true, lockedAt = at;
        lockedPair = pairsSeen - 1, lockedPlacement = own.pair.placement();
        // A lock can fill a previously empty hidden cell without changing the twelve visible rows.
        std::erase_if(found, [&](const Found& c) {
            const int y = c.row14 ? juraic::ROW_14 : juraic::ROW_14 - 1;
            return c.cell == juraic::EMPTY && ((own.pair.x == c.x && own.pair.y == y) ||
                                              (own.pair.childX() == c.x && own.pair.childY() == y));
        });
        lockedHigh = own.pair.y >= juraic::CLEAR_H - 1 || own.pair.childY() >= juraic::CLEAR_H - 1 ? pairsSeen : -1;
    }

    // Between the own pairs the AI is shown each frame all the same, the own side waiting for its pair; nothing it
    // asks for is pressed.
    void wait(const Follower& f, int64_t now) {
        const Tracker& t = f.tracker;
        if (following) {
            const int64_t at = now + lag;
            // (the field is dead only as the next pair would appear, as the game tells it: a pair locked where pairs
            //  appear may go in its chain - stopped there, the engine foresaw no pair, no pair was begun unseen, and the
            //  game's pair was left alone, in rounds drawn with the screen of 2P lit as pairs appear)
            while (next < at && !(own.phase == juraic::Phase::Next && own.wait <= 2) && own.phase != juraic::Phase::Dead) {
                juraic::Incoming nobody;
                juraic::PlayerEvents e = juraic::advancePlayer(own, nobody, 0, tsumo, rules, ownTiming(t), t.roundFrame(next));
                juraic::settlePlayer(own, rules, ownTiming(t), noGarbage, e); // (the garbage it does not know of: none)
                ++next;
            }
            if (own.phase == juraic::Phase::Control) {
                following = false; // (it appeared in the engine after all: as below)
            } else {
                juraic::ai::Observation o;
                observe(f, own, now, o);
                agent->frame(o);
                return;
            }
        }
        // Only plan the opening move while the first two pairs stand over an empty field.
        // The driver still starts sending its inputs when the pair is detected.
        const auto* placing = dynamic_cast<const juraic::ai::PlacementAgent*>(agent.get());
        const bool opening = placing && placing->thinking == juraic::ai::Thinking::Free && placing->ahead > 1 &&
                             t.fromStart && !pairsSeen && !t.side[me].pairs && t.side[me].clear &&
                             t.side[me].resting.f.empty() && t.knows(me, 0) && t.knows(me, 1);
        if (!opening && (t.roundStart < 0 || now <= t.roundStart)) return;
        juraic::Player waiting;
        waiting.field = f.model[me].known ? f.model[me].core.field : t.side[me].resting;
        waiting.phase = juraic::Phase::Next;
        waiting.wait = opening ? placing->ahead : 60;
        waiting.nextPair = waiting.moves = t.side[me].pairs;
        juraic::ai::Observation o;
        observe(f, waiting, now, o);
        agent->frame(o);
    }

    // The pair the engine has locked needs the down button no longer: the screen shows it lying where it locks, or the
    // engine foresees the next pair by the frame the button would reach the game. (Held until the next pair was seen, the
    // button reached that pair in its first frames - on the real game 22 pairs of 39 in a record -, and a pair that had
    // fallen by it found no way to its placement behind a high column: four pairs went down where they appeared.)
    // Shown lying, a pair the engine has locked is held down LOCK_DOWN frames of the clock more: the frame of the game the
    // engine locked it in may have taken the buttons of the frame after, the down button lost (let go as the screen showed
    // it lying, a pair whose down button was lost so lay unlocked with no button for 10 frames, in a round drawn with a
    // pad a frame early or late now and then). The next pair comes 13 frames after a lock at the soonest.
    static constexpr int LOCK_DOWN = 2;
    // airShown: a clear picture shows pieces of a colour in the air above the pieces at rest, the pair not found lying
    // (holdDown).
    bool lies(const Follower& f, bool airShown = false) const {
        const SideModel& m = f.model[me];
        // (a turn sent and not yet taken by the game can lift a pair read lying: not lying until it has been)
        bool turnOnItsWay = false;
        for (int k = 0; k <= lag && !turnOnItsWay; ++k) turnOnItsWay = (padAt(f.tracker.frame - k) & (juraic::BTN_CW | juraic::BTN_CCW)) != 0;
        // (under the words of an all clear the words read as pieces under a pair in the air: not taken as lying there -
        //  let go so, a pair the engine had locked a row higher fell by itself for 10 frames, three rounds drawn so)
        const bool words = f.tracker.side[me].words.any;
        // Contact can look like a lock. Cover the unmeasured lead over a pad taking down in one frame.
        const int extra = takeLag && lags.empty() ? std::clamp(lag - 1, 0, FIT_REACH) : 0;
        if (m.lying && m.index == pairsSeen - 1 && !turnOnItsWay && !words &&
            f.tracker.frame >= lockedAt + LOCK_DOWN + extra)
            return true;
        // (a clear picture shows the pair in the air: the next pair comes only after it lies, whatever the engine foresees
        //  - the game stopped for 390 frames, the engine went on and foresaw the next pair, and the pair fell by itself
        //  for 320 frames on the real game once it went on)
        if (shownInAir(f)) return false;
        // (nor for a pair the screen has not shown, while the window stands as it stood when the pair was begun: the next
        //  pair comes only after the window has moved on - the game stopped two frames before a pair appeared, the engine
        //  went on and foresaw the next pair, and the pair, lit as the game went on, fell by itself in rounds drawn so)
        if (unshown() && windowWaits(f.tracker.side[me])) return false;
        // (nor for a pair the screen has not shown while a clear picture shows the pieces at rest as it was begun over:
        //  put, its pieces would be at rest in that picture, and the next pair comes 13 frames after that at the soonest
        //  - the window not read whole for a few pictures, a pair out of sight after a light was let go as the engine
        //  foresaw the next one, and took no button for 10 frames, in rounds drawn so)
        if (unshown() && f.tracker.side[me].clear && f.tracker.side[me].loose == 0 && restsAsBegun(f.tracker.side[me])) return false;
        // (nor while a clear picture shows pieces of a colour in the air above the pieces at rest: the game stopped for
        //  120 frames with the pair on a full column in the 13th row, the engine went on and had it put, and let go so
        //  the pair lay 10 frames and more before it locked, in a round drawn in time)
        if (airShown) return false;
        return following && own.phase == juraic::Phase::Next && own.wait <= 2;
    }
    // The pieces at rest are those the pair in play was begun over (holdDown): no piece of a colour above that field's in
    // any column, one piece at most not there yet.
    bool restsAsBegun(const SideTrack& side) const {
        const juraic::GameField rest = Follower::shown(side.resting), begun = Follower::shown(startOwn.field);
        int high[juraic::W], was[juraic::W], fewer = 0;
        bool put = false;
        rest.heights(high), begun.heights(was);
        for (int x = 0; x < juraic::W; ++x) {
            for (int y = was[x]; y < high[x]; ++y) put = put || rest.f.get(x, y) != juraic::GARBAGE;
            fewer += std::max(0, was[x] - high[x]);
        }
        return !put && fewer <= 1;
    }
    // The pair in play was begun before the screen showed it (early, or unseen), and the screen has not shown it yet.
    bool unshown() const { return pairsSeen > 0 && (earlyFor == pairsSeen || blindFor == pairsSeen); }
    // The window of the next pairs is read as it last stood still, and has not moved on since the pair in play was begun.
    bool windowWaits(const SideTrack& side) const { return !movedSinceBegun() && side.nextRead[0] && side.nextRead[1] && windowOddFor == 0; }
    // The game has stopped: the engine has put a pair the screen has not shown (begun early, or unseen) and foresaw the next
    // one BLIND_SLACK frames ago, the window still stands as it stood when the pair was begun - it moves on only after the
    // pair is put -, the own side is not read, and the other side, read, has not changed for STOP_FRAMES frames (on the
    // real game the round stopped for 390 frames and for a minute; the other side's pair or chain goes on otherwise - with
    // the own side under a light and the other side not looked at, a chain the engine did not know of made the next pair
    // 70 frames later than foreseen, and the pair taken as stopped was begun again for nothing).
    static constexpr int STOP_FRAMES = 30;
    bool stopped(const Follower& f, int64_t now) const {
        const SideTrack& side = f.tracker.side[me];
        if (!unshown() || !following || side.clear || !windowWaits(side) || side.pairs + side.unseen >= pairsSeen) return false;
        return own.phase == juraic::Phase::Next && own.wait <= 2 && now >= next + own.wait - 2 + BLIND_SLACK && f.tracker.frame - otherMovedAt >= STOP_FRAMES;
    }
    // The other side as last read clear (watchOther): the pieces at rest, the pair in hand and where it is - by the frames
    // of the pictures (no picture coming for a while is not the other side standing still).
    void watchOther(const Tracker& t) {
        const SideTrack& o = t.side[1 - me];
        const bool same = o.clear && o.resting == otherResting && o.inHand == otherInHand &&
                          (!o.inHand || (o.pair.seen && o.pair.at.x == otherAt.x && o.pair.at.y == otherAt.y && o.pair.at.upper == otherAt.upper && o.pair.at.dir == otherAt.dir));
        if (same) return;
        otherMovedAt = t.frame; // (not read clear: not known to stand still)
        if (o.clear) otherResting = o.resting, otherInHand = o.inHand, otherAt = o.pair.at;
    }
    // ... the pair is begun again as the engine began it, appearing in the frame the button sent now reaches the game, the
    // down button only once it is turned and moved where it goes, and again each time the engine has put it, until the
    // other side changes (the game goes on: the pair begun again then is played on, and the screen puts it right when it
    // shows it). The engine as it had put the pair first is kept (undoBegunAgain). (Played as the engine had foreseen it,
    // the pair was put while the game stood still, and the game's pair, lit as the game went on, fell by itself; begun
    // again only once the other side changed, 12 frames after the game went on at times, it was left alone until then.)
    void beginAgain(const Follower& f, int64_t now) {
        const int64_t foreseen = next + own.wait - 2;
        const int64_t appears = now + lag - 1;
        if (againFor != pairsSeen) putOwn = own, putNext = next, putPlacement = lockedPlacement, againFor = pairsSeen;
        own = startOwn;
        own.wait = 1;
        next = appears + 1;
        if (earlyFor == pairsSeen) earlyAt = appears;
        else blindAt = appears;
        shots.clear(); // (not fitted: its engine is not begun as it appeared)
        carefulDown(true);
        start(f, now + lag, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " begun again: the game went on after it stopped, the engine had the next pair come in frame " +
                                std::to_string(foreseen) + ", lag " + std::to_string(lag));
    }
    // A pair begun again (beginAgain) and not shown yet, and the window starts moving on: the pair had been put (the next
    // pair comes 8 frames after the window starts moving). The engine is taken back to where it had put it, and nothing is
    // pressed for it any more. (Taken back as the window had moved on, a frame before the next pair appeared, the buttons
    // of the pair begun again went on to it, in a round drawn with a chain the engine did not know of under a light.)
    void undoBegunAgain(const Follower& f) {
        const SideTrack& side = f.tracker.side[me];
        if (againFor != pairsSeen || !unshown()) return;
        if (earlyFor == pairsSeen && !earlyShifted) return; // (the window moving on as the pair begun early appears: takePair)
        const bool moving = (!side.nextRead[0] && !side.nextRead[1]) || windowOddFor >= 2;
        if (!moving && !movedSinceBegun()) return;
        own = putOwn, next = putNext, lockedPair = pairsSeen - 1, lockedPlacement = putPlacement;
        againFor = -1;
        stop(), following = true, untilLocked = false;
        note(f.tracker.frame, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " not begun again after all: the window moved on, the engine as it had put it");
    }
    // A clear picture shows the pair the engine has put (it still in hand on the screen) in the air.
    bool shownInAir(const Follower& f) const {
        const SideTrack& side = f.tracker.side[me];
        return following && side.pairs == pairsSeen && side.inHand && side.clear && side.pair.seen && !pairLying(side.pair, side.under);
    }
    // The game has stopped and gone on (or is far behind the engine for another reason): RESUME_AFTER frames of the clock
    // after the engine put the pair, two clear pictures in a row - the second no higher than the first - still show it in
    // the air. (On the real game the round stopped for 390 frames, a pair in play: the engine went on and put it, and the
    // game's pair was then in the air for 320 frames.) The pictures show a pair locked for a few frames at most: the
    // lag, the frames a picture is behind.
    static constexpr int RESUME_AFTER = 30;
    bool overdue(const Follower& f) {
        const Tracker& t = f.tracker;
        if (!shownInAir(f) || t.frame - lockedAt <= RESUME_AFTER) {
            airSeenAt = -1;
            return false;
        }
        const juraic::PairControl& seen = t.side[me].pair.at;
        return secondInAir(t.frame, 2 * seen.y + (seen.upper ? 1 : 0), airSeenAt, airHeight);
    }
    // ... the engine takes the pair from the last picture, on the field it was begun on, and the way to the placement the
    // agent chose for it is planned again from there (held down where it was, the pair went down elsewhere than the AI
    // chose, 6 of 24 pairs in rounds drawn so).
    void resume(const Follower& f, int64_t now) {
        if (shownAsStopped(f)) {
            resumeAsStopped(f, now);
            return;
        }
        const std::string line = std::string(seatName()) + " pair " + std::to_string(pairsSeen) +
                                 " taken up again: the picture shows " + controlText(f.tracker.side[me].pair.at);
        if (takeUp(f, now, line)) retaking = active, retakes = 0, retakeTapAt = -1, retakeUnseen = 0;
    }
    // The readings of the own side as it stands still: from `stillFrom` on they show the same field and window, points under
    // a light left out - a light that comes over the side begins anew (the game that stops draws one over the field) and
    // its end is an end. Stood still so for STOP_FRAMES frames, the game may have stopped: the engine's own side in the
    // frame it stood still from, and the first reading after it, are kept (stoppedInHand).
    // Count actual readings too: gaps longer than STOP_GAP_MAX missing frames restart the count, while 1-2 missing frames do not.
    static constexpr int STOP_GAP_MAX = 3, STOP_SAMPLES = 10;
    void watchStop(const Tracker& t) {
        if (t.frame == stillRead) return;
        const int64_t seen = std::exchange(stillRead, t.frame); // (the picture read before this one)
        const SideRead& now = t.last.side[me];
        const bool lit = !t.side[me].clear;
        const bool gapTooLong = seen >= 0 && (t.frame < seen || t.frame - seen - 1 > STOP_GAP_MAX);
        const SideRead& other = t.last.side[1 - me];
        if (!gapTooLong && otherSamples && other.notice == otherPicture.notice &&
            other.unsure == otherPicture.unsure && sameUnderLight(other, otherPicture)) {
            ++otherSamples;
        } else {
            otherPicture = other;
            otherSamples = 1;
        }
        if (stillFrom >= 0 && !gapTooLong && lit == stillLit && sameUnderLight(now, still)) {
            ++stillCount;
            return;
        }
        if (stillFrom >= 0 && !gapTooLong && seen + 1 - stillFrom >= STOP_FRAMES && stillCount >= STOP_SAMPLES && stillPair == pairsSeen && stillOwn.phase == juraic::Phase::Control)
            stopEnd = t.frame, stopOwn = stillOwn, stopPair = pairsSeen;
        still = now, stillFrom = t.frame, stillLit = lit, stillPair = pairsSeen, stillCount = 1;
        const size_t i = pastIndex(t.frame);
        stillOwn = i < past.size() ? past[i].state : juraic::Player{};
    }
    static bool sameUnderLight(const SideRead& a, const SideRead& b) {
        const auto same = [](juraic::Pair p, juraic::Pair q) { return p.axis == q.axis && p.child == q.child; };
        for (int n = 0; n < 2; ++n)
            if (a.nextRead[n] != b.nextRead[n] || (a.nextRead[n] && !same(a.next[n], b.next[n]))) return false;
        for (int x = 0; x < juraic::W; ++x)
            for (int k = 0; k < POINTS; ++k)
                if (a.point[x][k] != b.point[x][k] && a.point[x][k] != UNSURE && b.point[x][k] != UNSURE) return false;
        return true;
    }
    // The game stopped with the pair in play in hand, and has gone on: the own side stood still for STOP_FRAMES frames or
    // more (watchStop), the engine meanwhile put the pair and foresaw the next one BLIND_SLACK frames ago or more, but the
    // window stands as it stood when the pair was begun - it moves on only after the pair is put. So the pair is where the
    // engine had it as the game stopped, whether a picture shows it there or not (in the 13th row, or lying on the pieces:
    // one shown in the air is taken from the picture, overdue).
    bool stoppedInHand(const Follower& f, int64_t now) const {
        const SideTrack& side = f.tracker.side[me];
        if (stopEnd < 0 || stopPair != pairsSeen || !following || unshown() || side.pairs != pairsSeen || !side.clear || shownInAir(f) || !windowWaits(side)) return false;
#if JURAIC_REALGAME_MEMORY
        if (nativeControlEnabled()) return false;
#endif
        // (one in the air that the screen can show - not read just then, on its way to another column -: from a picture, if
        //  the next two show it)
        const juraic::PairControl& at = stopOwn.pair;
        if (!at.grounded && std::min(int(at.y), at.childY()) < 12 && f.tracker.frame - stopEnd < 2) return false;
        if (f.tracker.frame - stopEnd > RESUME_WITHIN) return false;
        // (or the engine still runs a chain of it, RESUME_AFTER frames after it put the pair: the pieces that were to go in
        //  it are there)
        if (own.phase != juraic::Phase::Next)
            return f.tracker.frame - lockedAt > RESUME_AFTER && contains(side.resting, side.under) && side.resting.f.count() <= side.under.f.count() + 2;
        return own.wait <= 2 && now >= next + own.wait - 2 + BLIND_SLACK;
    }
    // The game stands stopped as far as the pictures tell - the own side and the other stand still for STOP_FRAMES frames -
    // with the pair elsewhere than it is to go: the down button is not held on for it (holdDown), to put it there as the
    // game goes on. (Held on through a stop, the engine running a chain the pair was to make, it did so in a round drawn.)
    bool stoppedAstray(const Tracker& t) const {
        if (stillPair != pairsSeen || stillOwn.phase != juraic::Phase::Control || t.frame - stillFrom < STOP_FRAMES || stillCount < STOP_SAMPLES || t.frame - otherMovedAt < STOP_FRAMES || putAim < 0) return false;
        const juraic::Placement want = juraic::placement(putAim);
        return !(stillOwn.pair.x == int(want.x) && stillOwn.pair.dir == want.dir);
    }
    static constexpr int RESUME_WITHIN = 8; // the frames after the first reading of the game going on in which that is told
    // The picture shows the pair where the engine has it from where it was as the game stopped (a pair of one colour: either
    // way round): the engine's own side of then is taken up with all it counts, which no picture tells - the fall since the
    // last half cell, the frames on the ground. (Begun again at nothing, the way over a column twelve high was missed after a
    // stop in a round drawn with the cancels.)
    bool shownAsStopped(const Follower& f) const {
        const Tracker& t = f.tracker;
        if (stopEnd < 0 || stopPair != pairsSeen || t.frame - stopEnd > RESUME_WITHIN) return false;
        juraic::Player p = stopOwn;
        juraic::Incoming nobody;
        for (int64_t g = stopEnd + 1; g <= t.frame && p.phase == juraic::Phase::Control; ++g)
            juraic::advancePlayer(p, nobody, givenAt(g - lag), tsumo, rules, ownTiming(t), t.roundFrame(g));
        if (p.phase != juraic::Phase::Control) return false;
        const auto as = [&](const juraic::PairControl& q) { return q.x == p.pair.x && q.y == p.pair.y && q.upper == p.pair.upper && q.dir == p.pair.dir; };
        const juraic::PairControl& seen = t.side[me].pair.at;
        return as(seen) || (p.colors.axis == p.colors.child && as(swappedAxis(seen)));
    }
    // ... the engine has the pair there again, and the way to the placement chosen for it is planned from there. (Let go as
    // put, it was left as it lay: on its way over columns twelve high it locked beside its column or turned otherwise, 11
    // times in 1153 stops of rounds drawn, and where it was to go, 12 times, later than it could.)
    void resumeAsStopped(const Follower& f, int64_t now) {
        const std::string line = std::string(seatName()) + " pair " + std::to_string(pairsSeen) +
                                 " taken up as the game stopped: the game stopped with it at " + controlText(stopOwn.pair);
        own = stopOwn;
        next = stopEnd + 1, stopEnd = -1;
        shots.clear(), unfitFor = pairsSeen;
        airSeenAt = -1;
        if (auto* placing = placer()) {
            juraic::ai::Observation o;
            observe(f, own, next, o);
            tellHeld();
            placing->resume(o);
        }
        start(f, now + lag, line);
        retaking = active, retakes = 0, retakeTapAt = -1, retakeUnseen = 0;
    }
    // The engine takes the pair in play from the last picture, on the field it has, the placement chosen for it kept.
    bool takeUp(const Follower& f, int64_t now, const std::string& line) {
        const Tracker& t = f.tracker;
        size_t i = past.size();
        while (i > 0 && past[i - 1].state.phase != juraic::Phase::Control) --i;
        if (i == 0) return false;
        juraic::Player again = past[i - 1].state;
        // (a pair of one colour: which piece is its axis no picture tells - the one it was as the game stopped, where the
        //  picture shows it there still: taken the other way round, pairs went a column aside or turned otherwise after 10 of
        //  566 stops of rounds drawn)
        juraic::PairControl seen = t.side[me].pair.at;
        if (stopPair == pairsSeen && again.colors.axis == again.colors.child) {
            const juraic::PairControl other = swappedAxis(seen);
            if (other.x == stopOwn.pair.x && other.dir == stopOwn.pair.dir && other.y == stopOwn.pair.y) seen = other;
        }
        juraic::PairControl& p = again.pair;
        p = juraic::PairControl{};
        p.x = seen.x, p.y = seen.y, p.dir = seen.dir, p.upper = seen.upper;
        own = again;
        next = t.frame + 1;
        shots.clear(), unfitFor = pairsSeen;
        airSeenAt = -1;
        if (auto* placing = placer()) {
            juraic::ai::Observation o;
            observe(f, own, next, o);
            tellHeld();
            placing->resume(o);
        }
        start(f, now + lag, line);
        return true;
    }
    // A pair taken up again (resume): the game that stood still may not take buttons yet as its pictures are read again
    // - on the real game it took none for ten frames after the screen was clear, the turn sent as the pair was taken up
    // was lost, and the down button then took the pair down as it was. Once a turn or a move has been sent for it, the
    // down button waits until a picture of the frame the last of them reached the game in, or after, shows the pair in
    // the column and turned the way the engine has it there: the game takes buttons. A picture that shows it otherwise -
    // they were lost - has the pair taken up once more from that picture, and they are sent again (RETAKES times at
    // most). With no turn or move to send, the down button goes out at once: lost or taken, the pair goes down where it
    // is. Not waited for through more than RETAKE_UNSEEN frames in a row with no clear picture of the pair.
    static constexpr int RETAKES = 6, RETAKE_SHOWN = 2, RETAKE_UNSEEN = 6;
    bool retaking = false;        // the pair in play was taken up again, and the game is not known to take buttons yet
    int retakes = 0;              // ... the times it was taken up once more
    int64_t retakeTapAt = -1;     // ... the frame of the pad the last turn or move for it went out in (-1: none yet)
    int retakeUnseen = 0;         // ... the calls in a row with no clear picture of it
    void confirmRetaken(const Follower& f, int64_t now) {
        if (!retaking || !active) return;
        const Tracker& t = f.tracker;
        const SideTrack& side = t.side[me];
        if (retakeTapAt < 0) return;
        const bool pictured = side.clear && side.pair.seen && side.inHand && side.pairs == pairsSeen;
        retakeUnseen = pictured ? 0 : retakeUnseen + 1;
        if (retakeUnseen > RETAKE_UNSEEN) retaking = false;
        // (a piece of the pair above the twelve rows the screen shows, the frame a picture of the last turn or move would
        //  show it in gone by: no picture shows the pair whole up there, and what was sent for it is taken as taken - the
        //  way goes on with the down button, and a picture that shows the pair elsewhere once it is in sight puts it right)
        if (!pictured && own.phase == juraic::Phase::Control && (own.pair.y >= 12 || own.pair.childY() >= 12) &&
            t.frame >= retakeTapAt + lag + RETAKE_SHOWN) {
            retaking = false;
            return;
        }
        if (!pictured || t.frame < retakeTapAt + lag + RETAKE_SHOWN) return;
        const size_t i = pastIndex(t.frame);
        if (i == past.size() || past[i].state.phase != juraic::Phase::Control) return;
        const juraic::PairControl& had = past[i].state.pair;
        const juraic::PairControl& seen = side.pair.at;
        const juraic::Pair c = past[i].state.colors;
        const auto as = [&](const juraic::PairControl& p) { return p.x == had.x && p.dir == had.dir; };
        if (as(seen) || (c.axis == c.child && seen.childY() < juraic::ROW_14 && as(swappedAxis(seen)))) {
            retaking = false;
            return;
        }
        if (++retakes > RETAKES) {
            retaking = false;
            return;
        }
        const int tries = retakes;
        if (takeUp(f, now, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " taken up once more: the picture shows " + controlText(seen) + ", the engine had " + controlText(had) +
                               " - the buttons sent for it were not taken"))
            retaking = active, retakes = tries, retakeTapAt = -1, retakeUnseen = 0;
    }

    void steer(const Follower& f) {
        ++replans;
        if (auto* placing = placer()) {
            juraic::ai::Observation o;
            observe(f, own, next, o);
            tellHeld();
            placing->steer(o);
        }
    }
    // The agent is told how many frames the turn and the move the engine's pair held in its last frame have been held
    // (PlacementAgent::tapsHeldFor): a way planned again while a tap is held holds it to the end of its tapHold frames.
    // (Let go at once, a tap was cut to one frame when a second choice came or a pair was put right: on the real game
    // 103 pairs of 465 had such a tap, and one lost by a frame of the game left a pair short of its placement.)
    void tellHeld() {
        auto* placing = placer();
        if (!placing) return;
        for (int k = 0; k < 2; ++k) {
            const uint8_t h = own.pair.held & TAP_KINDS[k];
            int run = 0;
            for (size_t i = past.size(); h && i-- > 0 && (past[i].buttons & TAP_KINDS[k]) == h;) ++run;
            placing->tapsHeldFor[k] = run;
        }
    }

    // A clear picture of the pair in play, kept for the fit.
    void keepShot(const Follower& f) {
#if JURAIC_REALGAME_MEMORY
        if(nativeControlEnabled()){
            if(memoryPose_ && memoryPose_->pair==pairsSeen && (shots.empty() || shots.back().frame<memoryPose_->frame))
                shots.push_back({memoryPose_->frame,memoryPose_->at,true});
            return;
        }
#endif
        const SideTrack& s = f.tracker.side[me];
        if (pairsSeen <= 0 || s.pairs != pairsSeen || !s.inHand || !s.pair.seen || !s.clear) return;
        if (unfitFor == pairsSeen) return;
        if (!shots.empty() && shots.back().frame >= f.tracker.frame) return;
        // (not a picture up to TURN_LATEST frames after a turn that changed the column or the row of the engine's pair: a
        //  kick or a lift is shown late, and such pictures took the lag to 8 frames for a pad 5 late in rounds drawn so)
        for (size_t i = past.size(); i-- > 1 && past[i].frame > f.tracker.frame - TURN_LATEST;) {
            const juraic::PairControl& a = past[i].state.pair;
            const juraic::PairControl& b = past[i - 1].state.pair;
            if (past[i].frame <= f.tracker.frame && past[i].state.phase == juraic::Phase::Control && past[i - 1].state.phase == juraic::Phase::Control &&
                a.dir != b.dir && (a.x != b.x || a.y != b.y || a.upper != b.upper))
                return;
        }
        shots.push_back({f.tracker.frame, s.pair.at});
    }

    // What an engine shows of the pair last played, given the buttons that went to the pad `by` frames late, the turns as
    // they are named (swap false) or the other way round: the pictures it shows right, and whether it locks the pair
    // where the screen found it locked (`placed`, -1: not found). pictures -1: a pair of one colour (its way does not show).
    struct Fit {
        int pictures = 0;
        bool placed = false;
        int distinct = 0;
    };
    // A pair whose pictures are fitted: the engine as it was begun and the frame it began with, its clear pictures, the
    // pairs the engine knew, its number, whether the engine had its axis in the 13th row or above, and where the screen
    // found it locked (-1: not found).
    struct Fitted {
        juraic::Player own;
        int64_t next = 0;
        std::vector<Shot> shots;
        juraic::Tsumo tsumo;
        int pair = 0;
        bool high = false;
        int placed = -1;
    };
    // The pair in play so, numbered `pair`.
    Fitted toFit(int pair) const {
        Fitted p{startOwn, startNext, shots, tsumo, pair, false, -1};
#if JURAIC_REALGAME_MEMORY
        if(memoryBound_ && memoryFitPair_==pair+1){p.own=memoryStart_;p.next=memoryStartNext_;}
#endif
        for (const Past& q : past) p.high = p.high || (q.state.phase == juraic::Phase::Control && q.state.pair.y >= 12);
        return p;
    }
    Fit fitScore(const Follower& f, const Fitted& fitted, int by, bool swap) const {
        const Tracker& t = f.tracker;
        juraic::Player p = fitted.own;
        std::vector<juraic::Player> states; // by the frame of the game from fitted.next on
        const int64_t last = fitted.shots.back().frame;
        Fit out;
        // (on to the lock, at most up to the frame the next pair was seen in)
        for (int64_t g = fitted.next; g <= std::max(last, t.frame); ++g) {
            uint8_t b = padAt(g - by);
            if (swap) b = swapTurns(b);
            juraic::Incoming nobody;
            const juraic::PlayerEvents e = juraic::advancePlayer(p, nobody, b, fitted.tsumo, rules, ownTiming(t), t.roundFrame(g));
            if (e.locked) out.placed = fitted.placed >= 0 && juraic::placementId(p.pair.placement()) == fitted.placed;
            if (g <= last) states.push_back(p);
            if (p.phase != juraic::Phase::Next && p.phase != juraic::Phase::Control) break;
        }
        const auto at = [&](int64_t g) -> const juraic::Player* {
            if (g < fitted.next || g - fitted.next >= int64_t(states.size())) return nullptr;
            const juraic::Player& s = states[size_t(g - fitted.next)];
            return s.phase == juraic::Phase::Control ? &s : nullptr;
        };
        const juraic::PairControl* previous = nullptr;
        for (const Shot& s : fitted.shots) {
            const juraic::Player* row = at(s.frame);
            if(s.native){
                if(row)out.pictures+=row->pair.x==s.at.x && row->pair.y==s.at.y && row->pair.upper==s.at.upper && row->pair.dir==s.at.dir;
                continue;
            }
            const juraic::Player* column = at(s.frame - MOVE_SHOWN);
            const juraic::Player* way = at(s.frame - TURN_SHOWN);
            if (!row || !column || !way) continue;
            if (row->colors.axis == row->colors.child) return {-1, false};
            const auto& pose = s.at;
            const bool match = row->pair.y == pose.y && row->pair.upper == pose.upper &&
                               column->pair.x == pose.x && way->pair.dir == pose.dir;
            out.pictures += match;
            // A stationary landing can look like a pair still under control for many frames.
            if (!previous || pose.x != previous->x || pose.y != previous->y ||
                pose.upper != previous->upper || pose.dir != previous->dir)
                out.distinct += match;
            previous = &pose;
        }
        return out;
    }

    // The lag and the way of the turns that fit the pictures of the last pairs (fit), taken when they fit them better: the
    // pair before the one begun now (pairsSeen), where the screen found it locked. A pair begun early (beginEarly) is begun
    // before the screen shows where the pair before it lies: that pair is fitted as the next one is begun (fitLater), with
    // where the screen found it locked in the meantime (watchFitted). (Fitted as the pair after it was begun early, 1 of
    // the first 9 pairs fitted had been found locked in a round drawn with the turns of the pad the other way round, 8 of
    // 9 fitted so; told by the pictures alone, the turns the other way round were found 7 pairs later than in the round
    // with no pair begun early.)
    void fit(const Follower& f) {
        fitLater(f);
        Fitted p = toFit(pairsSeen - 1);
        shots.clear();
        const SideModel& m = f.model[me];
        if (m.followed == pairsSeen - 2) p.placed = juraic::placementId(m.placed);
        fitPair(f, p);
    }
    std::unique_ptr<Fitted> fitted; // a pair begun before the pair begun early, to be fitted (fitLater)
    void fitLater(const Follower& f) {
        if (!fitted) return;
        const std::unique_ptr<Fitted> p = std::move(fitted);
        fitPair(f, *p);
    }
    void watchFitted(const Follower& f) {
        const SideModel& m = f.model[me];
        if (fitted && fitted->placed < 0 && m.followed == fitted->pair - 1) fitted->placed = juraic::placementId(m.placed);
    }
    void fitPair(const Follower& f, const Fitted& p) {
        if (!takeLag || int(p.shots.size()) < FIT_SHOTS) return;
#if JURAIC_REALGAME_MEMORY
        if(memoryBound_ && !p.shots.empty() && std::all_of(p.shots.begin(),p.shots.end(),[](const Shot& s){return s.native;})){
            const auto diagnosticBegin=juraic::inputdiag::clock();const bool oldSwap=turnsSwapped;
            std::array<std::array<int,2>,13> diagnosticScores{};
            const int old=lag;const auto current=fitScore(f,p,lag,turnsSwapped);
            int best=lag,bestScore=current.pictures;bool other=false;
            // Native timestamp uncertainty must not be mistaken for reversed
            // physical buttons. Preserve the configured/image-verified mapping;
            // measure lag with that mapping only. Opposite scores stay diagnostic.
            // Logical native poses have no image move/turn rendering delay.
            // Search the physical queue range directly; the image fit's local
            // +/-3 window cannot reach 2 from a startup guess of 6 reliably.
            for(int by=1;by<=12;++by)for(int flip=0;flip<2;++flip){
                const auto score=fitScore(f,p,by,turnsSwapped!=(flip!=0));
                diagnosticScores[size_t(by)][size_t(flip)]=score.pictures;
                if(flip==0 && score.pictures>bestScore){best=by;bestScore=score.pictures;}
            }
            lags.push_back(best);if(lags.size()>15)lags.erase(lags.begin());
            if(bestScore>=FIT_SHOTS && bestScore>=current.pictures+FIT_MARGIN){lag=best;fits.clear();
                note(f.tracker.frame,"native input lag measured: "+std::to_string(lag)+" (was "+std::to_string(old)+"), logical poses "+std::to_string(bestScore)+"/"+std::to_string(p.shots.size()));}
            for(int by=1;by<=12;++by)juraic::inputdiag::trace.emit(juraic::inputdiag::CAL_ROW,{
                f.tracker.rounds,p.pair+1,f.tracker.frame,old,oldSwap,by,diagnosticScores[size_t(by)][0],diagnosticScores[size_t(by)][1],int64_t(p.shots.size())});
            juraic::inputdiag::trace.emit(juraic::inputdiag::CAL_APPLY,{f.tracker.rounds,p.pair+1,f.tracker.frame,old,oldSwap,lag,turnsSwapped,
                current.pictures,bestScore,best,other,bestScore>=FIT_SHOTS && bestScore>=current.pictures+FIT_MARGIN,
                diagnosticScores[size_t(best)][0],diagnosticScores[size_t(best)][1],int64_t(p.shots.size()),1,(juraic::inputdiag::clock()-diagnosticBegin)/10});
            return;
        }
#endif
        const int placed = p.placed;
        FitTable table{};
        std::array<std::array<bool, 2>, 2 * FIT_REACH + 1> lockedThere{};
        decltype(table) distinct{};
        int bestHere = 0, bestHereScore = -1;
        for (int d = -FIT_REACH; d <= FIT_REACH; ++d)
            for (int flip = 0; flip < 2; ++flip) {
                const int by = lag + d;
                const Fit score = by < 0 ? Fit{} : fitScore(f, p, by, turnsSwapped != (flip != 0));
                if (score.pictures < 0) return; // (a pair of one colour tells nothing of the turns)
                table[size_t(d + FIT_REACH)][size_t(flip)] = score.pictures;
                distinct[size_t(d + FIT_REACH)][size_t(flip)] = score.distinct;
                lockedThere[size_t(d + FIT_REACH)][size_t(flip)] = score.placed;
                if (flip == 0 && (score.pictures > bestHereScore || (score.pictures == bestHereScore && std::abs(d) < std::abs(bestHere))))
                    bestHere = d, bestHereScore = score.pictures;
            }
        const int64_t at = f.tracker.frame;
        const size_t here = size_t(bestHere + FIT_REACH);
        note(at, "lag measured: " + std::to_string(lag + bestHere) + " frames (pictures of pair " + std::to_string(p.pair) + ": " + std::to_string(bestHereScore) +
                     " of " + std::to_string(p.shots.size()) + " right, " + std::to_string(table[size_t(FIT_REACH)][0]) + " with the lag " + std::to_string(lag) +
                     "; the turns the other way round " + std::to_string(table[here][1]) + (placed >= 0 ? std::string(", locked where found: ") + (lockedThere[here][0] ? "as sent" : "-") +
                     (lockedThere[here][1] ? " other way" : "") : std::string()) + ")");
        lags.push_back(lag + bestHere);
        if (lags.size() > 15) lags.erase(lags.begin());
        // The way of the turns, at the lag that fits this pair best.
        const bool confirmed = turnsOther <= -TURN_MARGIN;
        const auto& votes = confirmed ? distinct[here] : table[here];
        const int locks = int(lockedThere[here][1]) - int(lockedThere[here][0]);
        const int told = votes[1] - votes[0] + PLACED_WEIGHT * locks;
        turnsOther += (confirmed || p.high) ? std::clamp(told, -TURN_STEP, TURN_STEP) : told;
        turnsOther = std::max(turnsOther, -2 * TURN_MARGIN); // (a long run as it is does not keep a change from being found)
        if (turnsOther >= TURN_MARGIN) {
            turnsSwapped = !turnsSwapped, turnsOther = 0;
            note(at, std::string("the turns are taken the other way round: the buttons of the two turns are now sent ") + (turnsSwapped ? "swapped" : "as they are"));
            fits.clear(); // (the tables were of the turns before)
            return;
        }
        // The lag, with the turns as they are: of the last FIT_KEEP pairs, those that tried both the driver's lag and
        // another, the pictures more right with the other, added up - each table kept by the lags it tried, not let go
        // as the lag is taken (let go so, the lag went to and fro between 4 and 5 every pair or two on the real game, 72
        // and 65 times in two records - the pictures of a pair fit one lag or the next as the game shows its pairs, 36%
        // of them right at the best -, and no pair was begun early while the lags measured differed from it).
        fits.emplace_back(lag, table);
        if (fits.size() > size_t(FIT_KEEP)) fits.pop_front();
        const auto score = [&](const std::pair<int, FitTable>& one, int l) {
            const int i = l - one.first + FIT_REACH;
            return i >= 0 && i <= 2 * FIT_REACH ? one.second[size_t(i)][0] : -1;
        };
        int bestD = 0, bestMore = 0;
        for (int d = -FIT_REACH; d <= FIT_REACH; ++d) {
            if (d == 0 || lag + d < 0) continue;
            int more = 0;
            for (const auto& one : fits)
                if (const int s = score(one, lag + d), here = score(one, lag); s >= 0 && here >= 0) more += s - here;
            if (more > bestMore || (more == bestMore && more > 0 && std::abs(d) < std::abs(bestD))) bestD = d, bestMore = more;
        }
        if (bestD == 0 || bestMore < FIT_MARGIN) return;
        note(at, "the lag taken from the pictures: " + std::to_string(lag + bestD) + " frames (was " + std::to_string(lag) + ")");
        lag += bestD;
    }

    // The picture `seen` (pair colours `c`) of the frame g of the game shows the pair where the engine had it (`in`: the
    // engine's states, past): its row as in g, its column as in g or MOVE_SHOWN frames before, the way of its child as in g
    // or up to TURN_LATEST frames before.
    bool shows(int64_t g, const juraic::PairControl& seen, juraic::Pair c) const { return shows(past, g, seen, c); }
    bool shows(const std::deque<Past>& in, int64_t g, const juraic::PairControl& seen, juraic::Pair c) const {
        // (in the frame before the first one the engine played the pair is as it appears, before the buttons of its first
        //  frame: a pair begun early takes its first turn in the frame it appears in, and a turn with the move after it
        //  is shown late, the pair still as it appeared - put right for that picture, 10 pairs of 151 went down turned
        //  otherwise in rounds drawn with such turns shown 6 frames late, 5 of 155 taken so)
        static const juraic::PairControl appearing{};
        const auto at = [&](int64_t frame) -> const juraic::PairControl* {
            const size_t i = indexIn(in, frame);
            if (i < in.size()) return in[i].state.phase == juraic::Phase::Control ? &in[i].state.pair : nullptr;
            return frame == startNext - 1 && !in.empty() && in.front().frame == startNext && in.front().state.phase == juraic::Phase::Control ? &appearing : nullptr;
        };
        const juraic::PairControl* row = at(g);
        if (!row) return false;
        if (samePlace(*row, seen, c)) return true;
        // (the row: as in g, or as before a turn that changed it up to TURN_LATEST frames before - a quick turn or a floor
        //  kick is shown late as a turn is: on the real game a quick turn in the 12th row showed its lifted child 6 frames
        //  after the engine had it, and put right for the picture before it, the pair was turned again and went down in
        //  the third column)
        bool rowShown = row->y == seen.y && row->upper == seen.upper;
        for (int64_t q = g; q > g - TURN_LATEST && !rowShown; --q) {
            const juraic::PairControl* after = at(q);
            const juraic::PairControl* before = at(q - 1);
            if (after && before && after->dir != before->dir && (after->y != before->y || after->upper != before->upper)) {
                if (samePlace(*before, seen, c)) return true; // (as it was before that turn: a pair of one colour either way round)
                rowShown = before->y == seen.y && before->upper == seen.upper;
            }
        }
        if (!rowShown) return false;
        bool column = false;
        for (int k = 0; k <= MOVE_SHOWN && !column; ++k)
            if (const juraic::PairControl* p = at(g - k)) column = p->x == seen.x;
        // (KICK_SHOWN frames after such a turn; TURN_LATEST when it changed the row too, shown as late as the row)
        for (int k = 0; k <= TURN_LATEST && !column; ++k) {
            const juraic::PairControl* after = at(g - k);
            const juraic::PairControl* before = at(g - k - 1);
            if (after && before && after->dir != before->dir && after->x != before->x &&
                (k <= KICK_SHOWN || after->y != before->y || after->upper != before->upper))
                column = seen.x >= std::min(before->x, after->x) && seen.x <= std::max(before->x, after->x);
        }
        if (!column) return false;
        // (the way: as the engine had it from TURN_LATEST frames before on, and back through turns that came one after the
        //  other into that time, each within TURN_RUN frames of the next - the way before the first of them included: the
        //  real game shows such turns one after the other)
        // (taps held longer - PlacementAgent::tapHold - space the turns of a way so much more)
        const auto* placing = placer();
        const int run = TURN_RUN + (placing ? 2 * (placing->tapHold - 1) : 0);
        int64_t from = g - TURN_LATEST;
        for (int extended = 0, more = 1; more && extended < 30; ++extended) {
            more = 0;
            for (int64_t q = from; q > from - run && !more; --q) {
                const juraic::PairControl* before = at(q - 1);
                const juraic::PairControl* after = at(q);
                if (before && after && before->dir != after->dir) from = q - 1, more = 1;
            }
        }
        for (int64_t q = from; q <= g; ++q)
            if (const juraic::PairControl* p = at(q); p && p->dir == seen.dir) return true;
        return false;
    }

    // A pair the pictures showed where the engine had it, up to DOUBT_FRAMES frames before, is put right only on two
    // clear pictures in a row that show it alike - in the same column, turned the same way, the later one at most as many
    // half cells lower as frames came between - each otherwise than the engine has it. (Put right on one picture, a pair
    // read where it was not as it turned was turned once more: on the real game 8 pairs of a record went down upright; of
    // its pictures that put a pair right and were followed by no picture of it for three frames, 10 of 26 ended so, of
    // those followed by a picture alike 4 of 52.) A pair not shown so - begun unseen, garbage the engine knows nothing of
    // under it - is put right on its first picture: waiting for a second, in rounds drawn with garbage under the pairs
    // begun unseen 13 pairs of 155 went elsewhere than the AI chose, 9 of 154 put right at once.
    static constexpr int DOUBT_FRAMES = 8;
    static bool alike(const juraic::PairControl& before, const juraic::PairControl& after, juraic::Pair c, int frames) {
        const auto same = [&](const juraic::PairControl& p) {
            const int fell = 2 * (before.y - p.y) + (before.upper ? 1 : 0) - (p.upper ? 1 : 0);
            return p.x == before.x && p.dir == before.dir && fell >= 0 && fell <= frames;
        };
        if (same(after)) return true;
        if (c.axis != c.child || after.childY() >= juraic::ROW_14) return false;
        return same(swappedAxis(after)); // (a pair of one colour read the other way round)
    }
    // A pair of one colour taken the other way round: its child as its axis.
    static juraic::PairControl swappedAxis(const juraic::PairControl& p) {
        juraic::PairControl other = p;
        other.x = int8_t(p.childX()), other.y = int8_t(p.childY()), other.dir = uint8_t((p.dir + 2) % 4);
        return other;
    }

    // A picture to put the pair right for, explained by one cell of the 13th or 14th row not sure of (unsure13, unsure14)
    // the other way: the engine played again from the pair's beginning with that cell so shows the pair where the picture
    // does, and with no other such cell. The engine takes that field, the cell is found (found), and the way to the
    // placement chosen is planned again from where the pair is (put right for the picture, the pair was planned again on
    // the field that had made it go astray: InputPlanner::planSure counts on this).
    bool explain(const Follower& f, const juraic::PairControl& seen, juraic::Pair c) {
        if (!unsureWays || (!unsure13 && !unsure14) || past.empty() || past.front().frame != startNext) return false;
        const Tracker& t = f.tracker;
        std::deque<Past> again, taken;
        juraic::GameField field;
        int x = -1, ways = 0;
        bool row14 = false;
        for (int k = 0; k < 2 * juraic::W; ++k) {
            const int cx = k % juraic::W;
            const bool r14 = k >= juraic::W;
            if (!((r14 ? unsure14 : unsure13) >> cx & 1)) continue;
            juraic::Player p = startOwn;
            if (r14) p.field.row14[size_t(cx)] = p.field.row14[size_t(cx)] == juraic::EMPTY ? juraic::GARBAGE : juraic::EMPTY;
            else p.field.f.set(cx, 12, p.field.f.get(cx, 12) == juraic::EMPTY ? juraic::GARBAGE : juraic::EMPTY);
            const juraic::GameField flipped = p.field;
            again.clear();
            for (const Past& q : past) {
                juraic::Incoming nobody;
                juraic::advancePlayer(p, nobody, q.buttons, tsumo, rules, ownTiming(t), t.roundFrame(q.frame));
                again.push_back({q.frame, p, q.buttons});
            }
            bool shown = false;
            for (const int by : {0, 1, -1, 2, -2}) shown = shown || shows(again, t.frame + by, seen, c);
            if (!shown) continue;
            if (++ways > 1) return false;
            taken = again, field = flipped, x = cx, row14 = r14;
        }
        if (ways != 1) return false;
        ++explained;
        past = taken, own = past.back().state, startOwn.field = field;
        const juraic::Cell cell = row14 ? field.row14[size_t(x)] : field.f.get(x, 12);
        found.push_back({x, row14, cell, Follower::shown(field).f.occupied().column(x)});
        (row14 ? unsure14 : unsure13) &= uint8_t(~(1u << x));
        tellUnsure();
        note(t.frame, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + ": the picture tells the " + (row14 ? "14th" : "13th") + " row of column " + std::to_string(x + 1) + " is " +
                          (cell == juraic::EMPTY ? "empty" : "not empty") + " (the picture shows " + controlText(seen) + ")");
        if (own.phase != juraic::Phase::Control) {
            lockEngine(t.frame);
            return true;
        }
        steer(f);
        return true;
    }
    // A clear picture of the pair against the engine in the frame of the picture (or up to two frames either side: the
    // pad is a frame early or late now and then, 7% of the frames of a record of the real game, and the pair put right
    // for it had the buttons in flight played again for the wrong frames, sent to and fro). Shown right a little before,
    // put right only when the clear picture before showed it alike (DOUBT_FRAMES, alike).
#if JURAIC_REALGAME_MEMORY
    void correctMemoryPose(const Follower& f){
        const auto diagnosticBegin=juraic::inputdiag::clock();const auto before=own.pair;const auto nextBefore=next;
        const int usedBefore=memoryPoseSamples,correctedBefore=memoryPoseCorrections;int outcome=0;
        juraic::inputdiag::ScopeExit correctionLog{[&]{const auto& p=memoryPose_;
            juraic::inputdiag::trace.emit(juraic::inputdiag::CORRECT,{f.tracker.rounds,pairsSeen,p?p->pair:-1,p?int64_t(p->nativeTick):-1,
                p?p->frame:-1,memoryNow_,lag,outcome,nextBefore,next,before.x,before.y,before.upper,before.dir,
                own.pair.x,own.pair.y,own.pair.upper,own.pair.dir,memoryPoseSamples-usedBefore,memoryPoseCorrections-correctedBefore,
                p?p->readBegin100ns:0,p?p->readEnd100ns:0,before.gain,before.moveWait,own.pair.gain,own.pair.moveWait,
                (juraic::inputdiag::clock()-diagnosticBegin)/10});}};
        if(!memoryPose_)return;
        if(memoryPose_->pair!=pairsSeen){outcome=1;return;}
        if(memoryPose_->frame<0){outcome=2;return;}
        if(memoryPose_->frame>=memoryNow_+lag){outcome=3;return;}
        if(memoryPair_==memoryPose_->pair && memoryTick_==memoryPose_->nativeTick){outcome=4;return;}
        const auto& sample=*memoryPose_;memoryPair_=sample.pair;memoryTick_=sample.nativeTick;++memoryPoseSamples;
        if(sample.at.x==own.pair.x && sample.at.dir==own.pair.dir)nativeContradictionAt_=-1;
        size_t i=pastIndex(sample.frame);
        if(i==past.size()){
            // A pause or a long scheduling gap invalidates the old wall-clock
            // history. Re-anchor the already identified pair, never a new one,
            // keeping its independently followed base and visible colours.
            if(startOwn.nextPair!=sample.pair && startOwn.nextPair!=sample.pair-1){outcome=6;return;}
            if(nativeContradictionAt_<0)nativeContradictionAt_=memoryNow_;
            outcome=13;return;
        }
        auto base=past[i].state;
        if(base.phase!=juraic::Phase::Control){
            size_t before=i;
            while(before>0 && (past[before].state.phase!=juraic::Phase::Control || past[before].state.nextPair!=sample.pair))--before;
            if(past[before].state.phase!=juraic::Phase::Control || past[before].state.nextPair!=sample.pair){outcome=7;return;}
            base=past[before].state;
        }
        if(base.nextPair!=sample.pair || base.colors.axis!=sample.colors.axis || base.colors.child!=sample.colors.child){outcome=8;return;}
        if(memoryFitPair_!=sample.pair){
            memoryStart_=base;memoryStart_.pair.x=sample.at.x;memoryStart_.pair.y=sample.at.y;
            memoryStart_.pair.upper=sample.at.upper;memoryStart_.pair.dir=sample.at.dir;
            memoryStartNext_=sample.frame+1;memoryFitPair_=sample.pair;
        }
        const auto equal=[&](const Past& p){return p.state.phase==juraic::Phase::Control && p.state.nextPair==sample.pair &&
            p.state.pair.x==sample.at.x && p.state.pair.y==sample.at.y && p.state.pair.upper==sample.at.upper && p.state.pair.dir==sample.at.dir;};
        // Polling the native update against the host frame can straddle a
        // boundary. An already explained adjacent frame must not cause jitter.
        for(int by:{0,-1,1}){const auto k=pastIndex(sample.frame+by);if(k<past.size() && equal(past[k])){outcome=9;return;}}
        // Work transactionally: a timestamp mismatch must not apply an already
        // observed move/turn a second time in the projected state.
        auto anchor=base;auto& had=anchor.pair;
        const bool vertical=had.y!=sample.at.y || had.upper!=sample.at.upper;
        had.x=sample.at.x;had.y=sample.at.y;had.upper=sample.at.upper;had.dir=sample.at.dir;
        had.moveWait=0;
        if(vertical)had.gain=0,had.groundFrames=0,had.unrested=0;
        const juraic::detail::Cells cells(anchor.field);
        had.grounded=!had.upper && !cells.canStepDown(had);
        if(!had.grounded)had.groundFrames=0,had.unrested=0;
        auto projected=anchor;
        std::vector<juraic::Player> projectedStates;projectedStates.reserve(past.size()-i-1);
        // Reuse only the buttons actually sent (including the output gate).
        for(size_t k=i+1;k<past.size();++k){juraic::Incoming nobody;
            juraic::advancePlayer(projected,nobody,past[k].buttons,tsumo,rules,ownTiming(f.tracker),f.tracker.roundFrame(past[k].frame));
            projectedStates.push_back(projected);
        }
        int64_t explainedAt=-1;
        for(size_t k=i?i-1:0;k<past.size();++k){const auto& q=past[k];
            if(q.frame>sample.frame+lag+2)break;
            if(q.state.phase==juraic::Phase::Control && q.state.nextPair==sample.pair && q.state.colors.axis==sample.colors.axis &&
               q.state.colors.child==sample.colors.child && q.state.pair.x==sample.at.x && q.state.pair.dir==sample.at.dir){explainedAt=q.frame;break;}
        }
        const bool wouldChangeMotion=projected.pair.x!=own.pair.x || projected.pair.dir!=own.pair.dir;
        if(explainedAt>=0 && wouldChangeMotion){
            outcome=12;
            if(sample.at.x!=own.pair.x || sample.at.dir!=own.pair.dir){if(nativeContradictionAt_<0)nativeContradictionAt_=memoryNow_;}
            juraic::inputdiag::trace.emit(juraic::inputdiag::NATIVE_GUARD,{1,memoryNow_,pairsSeen,int64_t(sample.nativeTick),sample.frame,
                (projected.pair.x!=own.pair.x?1:0)|(projected.pair.dir!=own.pair.dir?2:0),sample.at.x,sample.at.dir,
                own.pair.x,own.pair.dir,projected.pair.x,projected.pair.dir,explainedAt,putAim,lag});
            return;
        }
        past[i].state=anchor;
        for(size_t k=i+1;k<past.size();++k)past[k].state=projectedStates[k-i-1];
        own=projected;
        // The replay ends at past.back(); wait() may have advanced old next.
        next=past.back().frame+1;
        outcome=10;++corrected;++memoryPoseCorrections;
        note(sample.frame,"current pair corrected from read-only native pose, pair "+std::to_string(sample.pair));
        if(own.phase!=juraic::Phase::Control){outcome=11;lockEngine(sample.frame);return;}
        active=true;lockedPair=-1;untilLocked=false;steer(f);
    }
#endif
    void correct(const Follower& f) {
#if JURAIC_REALGAME_MEMORY
        if(nativeProjectionCalibrated_ && nativeControlEnabled()){correctMemoryPose(f);return;}
#endif
        const Tracker& t = f.tracker;
        const SideTrack& side = t.side[me];
        if (!side.pair.seen || !side.clear || t.frame <= checked) return;
        // (nor while Tracker has not counted the pair the engine plays - begun early or unseen -: its pair in play is the
        //  one before, at rest where it was put. In rounds drawn in time, a pair begun early appeared a frame sooner than
        //  the engine foresaw and turned at once, not drawn then, and one picture of the pair before put it right there:
        //  in its target column, it went down a column short with only the down button pressed.)
        if (side.pairs + side.unseen < pairsSeen) return;
        checked = t.frame;
        const size_t i = pastIndex(t.frame);
        if (i == past.size() || past[i].state.phase != juraic::Phase::Control) {
            // (a pair begun early: the picture of it as it appears, before the first frame the engine played, shows it where
            //  the engine has it, so that one picture after it that shows the pair elsewhere puts nothing right - its first
            //  pictures hidden as it turned, one was put right for a picture of the stack read as a pair, in a round drawn
            //  so, and went down turned otherwise. A pair begun as the screen showed it is begun from that picture, which
            //  tells nothing of the engine.)
            if (earlyAt == startNext - 1 && t.frame == earlyAt && !past.empty() && shows(t.frame, side.pair.at, past.front().state.colors)) shownAt = t.frame, doubtAt = -1;
            return;
        }
        juraic::PairControl& had = past[i].state.pair;
        const juraic::PairControl& seen = side.pair.at;
        const juraic::Pair c = past[i].state.colors;
        // (a pair of one colour: which piece is its axis no picture tells, and the picture is taken either way round -
        //  read the other way round from the engine, a turned pair shown the way before its turn put right, and on the
        //  real game it was turned again and went down with its child up, not right)
        const bool either = c.axis == c.child && seen.childY() < juraic::ROW_14;
        const juraic::PairControl other = either ? swappedAxis(seen) : seen;
        for (const int by : {0, 1, -1, 2, -2})
            if (shows(t.frame + by, seen, c) || (either && shows(t.frame + by, other, c))) {
                shownAt = t.frame, doubtAt = -1;
                return;
            }
        // (a picture read as the pair upside down, its axis above the screen - one piece of the child's colour in the
        //  twelve rows, the place above it beyond the screen: PairSeen::axisHidden -, while the engine's pair turned up
        //  to TURN_ROUND frames before: the child on its way round near the top of the screen reads so for some pictures
        //  in a row. In two records of the real game the engine had the pair where the next pictures showed it - both
        //  pieces above the screen after a turn in the 13th row; a column aside in the 11th row, the child halfway from
        //  above to the side -, the pair was put right "in the third column, the 13th row, child down" all the same,
        //  its way planned again from there, and it went elsewhere than the AI chose.)
        if (side.pair.axisHidden) {
            for (size_t k = past.size(); k-- > 1 && past[k].frame > t.frame - TURN_ROUND;)
                if (past[k].frame <= t.frame + 2 && past[k].state.phase == juraic::Phase::Control && past[k - 1].state.phase == juraic::Phase::Control &&
                    past[k].state.pair.dir != past[k - 1].state.pair.dir)
                    return;
        }
        // (a picture up to TURN_ROUND frames after the engine's pair turned quickly - its child from above to below in
        //  one frame, the axis lifted -: the game draws the child round the side for some pictures, the axis on its way
        //  up, and the pair reads as it was, a little higher, its child not shown. On a record of the real game the
        //  engine had the pair where the pictures after showed it - in the 12th row half up, child down -, two
        //  pictures of it on its way read "in the 12th row, child up" put it right, its way was planned from there,
        //  and the placement chosen was out of reach when the next picture put it back.)
        for (size_t k = past.size(); k-- > 1 && past[k].frame > t.frame - TURN_ROUND;)
            if (past[k].frame <= t.frame + 2 && past[k].state.phase == juraic::Phase::Control && past[k - 1].state.phase == juraic::Phase::Control &&
                ((past[k].state.pair.dir - past[k - 1].state.pair.dir) & 3) == 2)
                return;
        // (a picture read as the pair with its child up above the screen - one piece of the axis's colour, the place
        //  above it beyond the screen: PairSeen::childHidden - puts nothing right
        //  - while the engine's pair is in the 13th row, or was up to TURN_ROUND frames before: a pair up there is
        //    above the screen, and turning or moving it is drawn for a picture or two with one piece in the upper half
        //    of the 12th row, which reads so. On a record of the real game pairs on their way over a column twelve
        //    high were put right "in the 12th row, child up" for it, where they had appeared or a column beside, their
        //    way sent again from there - with nothing put right, the pair after each appeared as the engine foresaw;
        //  - in the cell of the game's mark, the 12th row of the third column, with no piece of the engine's pair in
        //    that column in the 12th row or above: the mark is read as a piece of a colour now and then - of the
        //    axis's, it reads so. On that record a pair that had left the column eight frames before was put right
        //    there, turned again and went down turned otherwise than the AI chose.)
        if (side.pair.childHidden) {
            for (size_t k = past.size(); k-- > 0 && past[k].frame > t.frame - TURN_ROUND;)
                if (past[k].frame <= t.frame + 2 && past[k].state.phase == juraic::Phase::Control && past[k].state.pair.y >= 12) return;
            if (seen.x == juraic::DEATH_X && seen.y == juraic::DEATH_Y && !seen.upper) {
                bool there = false;
                for (size_t k = past.size(); k-- > 0 && past[k].frame >= t.frame - 2 && !there;) {
                    const juraic::PairControl& p = past[k].state.pair;
                    there = past[k].frame <= t.frame + 2 && past[k].state.phase == juraic::Phase::Control &&
                            ((p.x == juraic::DEATH_X && p.y >= juraic::DEATH_Y) || (p.childX() == juraic::DEATH_X && p.childY() >= juraic::DEATH_Y));
                }
                if (!there) return;
            }
        }
        // (a picture that shows the pair turned, and no turn asked of it can show yet - none since the frames before it
        //  appeared in which the game keeps one for it (Timing::preFrames) up to the last button the picture can show,
        //  sent `lag` frames before it, or a frame later: the pair is as it appeared, its child up, and what reads as
        //  its child beside it is something else. On a record of the real game the light of an attack of
        //  the other side crossed the top of the field as a pair of its colour appeared: read "child right" in the
        //  frame it appeared in, the pair was put right, turned back and moved from there, and locked a column aside.)
        if (seen.dir != had.dir && !(either && other.dir == had.dir)) {
            // (the buttons of those frames no longer kept - a pair in hand for long, the round standing still -: not known)
            const int64_t from = startNext - lag - t.timing.preFrames - 2;
            bool asked = pads.size() >= PADS_KEPT && pads.front().first > from;
            for (int64_t g = from; g <= t.frame - lag + 1 && !asked; ++g) asked = givenAt(g) & (juraic::BTN_CW | juraic::BTN_CCW);
            if (!asked) return;
        }
        if ((shownAt >= 0 && t.frame - shownAt <= DOUBT_FRAMES) || (begunAt >= 0 && t.frame - begunAt <= DOUBT_FRAMES && seen.y >= 12)) {
            const bool twice = doubtAt >= 0 && t.frame - doubtAt <= DOUBT_FRAMES && alike(doubt, seen, c, int(t.frame - doubtAt));
            doubtAt = t.frame, doubt = seen;
            if (!twice) return;
        }
        doubtAt = -1;
        if (explain(f, seen, c) || (either && explain(f, other, c))) return;
        ++corrected;
        note(t.frame, std::string(seatName()) + " pair " + std::to_string(pairsSeen) + " put right: the engine had " + controlText(had) + ", the picture shows " + controlText(seen));
        // (put right, a pair of one colour keeps the way the engine has it, and so the piece it has as its axis: the
        //  picture's way, its axis taken where it was seen last, was the other way round for a pair gone down since,
        //  and on the real game its way to a placement was two turns longer, turned at the wall it went down a column
        //  short. Turned in the last TURN_LATEST frames - the turn perhaps taken the other way round -, the axis is the
        //  piece nearer the engine's axis, which a turn leaves where it is, and the way the engine's only as near.)
        bool turned = false;
        for (size_t k = i; k > 0 && k + TURN_LATEST > i && !turned; --k) turned = past[k].state.pair.dir != past[k - 1].state.pair.dir;
        const auto apart = [&](const juraic::PairControl& p) {
            return 2 * std::abs(p.x - had.x) + std::abs(2 * p.y + (p.upper ? 1 : 0) - 2 * had.y - (had.upper ? 1 : 0));
        };
        const bool asEngine = either && (turned ? apart(other) < apart(seen) || (apart(other) == apart(seen) && other.dir == had.dir) : other.dir == had.dir);
        const juraic::PairControl& to = asEngine ? other : seen;
        had.x = to.x, had.y = to.y, had.dir = to.dir, had.upper = to.upper;
        had.grounded = false, had.moveWait = 0;
        // (the frames since played again with the buttons they took)
        own = past[i].state;
        for (size_t k = i + 1; k < past.size(); ++k) {
            juraic::Incoming nobody;
            juraic::advancePlayer(own, nobody, past[k].buttons, tsumo, rules, ownTiming(t), t.roundFrame(past[k].frame));
            past[k].state = own;
        }
        if (own.phase != juraic::Phase::Control) {
            // (put right, the pair has come to rest in the engine: held down as after any pair the engine has put)
            lockEngine(t.frame);
            return;
        }
        steer(f);
    }
};

// Settings laid over those the AI that plays 2P is made with (as the settings of 2P's AI are given to
// tools/realgame_strength.cpp, P2PARAMS: name=value,...; "" lays none): false, with the setting not read in `error`,
// when one is not a setting of the AI - then none is laid.
inline bool overlayParams(juraic::ai::Params& p, const std::string& settings, std::string& error) {
    std::string lines(settings);
    std::replace(lines.begin(), lines.end(), ',', '\n');
    std::istringstream in(lines);
    return juraic::ai::loadParams(in, p, error);
}

} // namespace play::realgame
