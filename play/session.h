#pragma once
#include "english.h"
#include <optional>
// What the game plays, without a window or a device of the system: a round with what is drawn of it (Game), toko,
// a match on one machine with its AI seats (Versus), the viewer of a replay, and the two checks that run without a
// window (--check-replay, --net-test). play/main.cpp gives them the buttons of the frame and draws them.
#include "../ai/agents.h"
#include "netplay.h"
#include "replay.h"
#include "settings.h"
#include "udp.h"
#include "view_state.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <thread>

namespace play {
using namespace juraic;

// ---- a round being played, recorded and drawn ------------------------------------------
struct Game {
    Round round;
    View view[2];
    RoundLog log;
    // The replay of a match of two machines (Replay::linkDelay): its rounds are played with the garbage late, both
    // seats in step; `round` is then a copy of the linked round after every frame.
    std::unique_ptr<LinkedRound> linked;

    // timing: the frame counts of now, or those a replay was recorded with (Replay::timing).
    void start(const Rules& rules, uint64_t seed, int players, const GameField* board = nullptr, const Timing& timing = DEFAULT_TIMING, int linkDelay = 0) {
        round.start(rules, seed, players, timing);
        linked.reset();
        if (linkDelay > 0 && players == 2) linked = std::make_unique<LinkedRound>(), linked->start(rules, seed, linkDelay, timing);
        log = RoundLog{};
        log.seed = seed;
        if (board) round.player[0].field = *board, log.hasBoard = true, log.board = *board;
        for (int i = 0; i < 2; ++i) view[i].reset(round.player[i]);
    }
    // A round of a replay as it was recorded: its seed, the board it began on if it had one, and - a match of two
    // machines - the delay its garbage travelled with. Whatever plays a replay starts its rounds here.
    void startReplay(const Replay& replay, const RoundLog& of) {
        start(replay.settings.rules, of.seed, replay.players, of.hasBoard ? &of.board : nullptr, replay.timing(), replay.linkDelay);
    }
    void step(const uint8_t buttons[2], PlayerEvents events[2]) {
        if (round.state != RoundState::Playing) return;
        log.frames.push_back(uint16_t(buttons[0] | buttons[1] << 8));
        if (linked) {
            for (int i = 0; i < 2; ++i) linked->play(i, buttons[i], events[i]);
            round = linked->round;
        } else {
            round.step(buttons, events);
        }
        for (int i = 0; i < round.players; ++i) view[i].update(round.player[i], events[i]);
    }
};

// Plays random legal placements with plain key presses (self test only).
struct ScriptBot {
    Rng rng{7};
    Placement goal{};
    int moves = -1, taps = 0;
    bool early = false; // true: a direction is held also while no pair is in the hands, by turns (what pre-input takes up)
    uint8_t operator()(const Player& p, int64_t frame) {
        if (p.phase != Phase::Control) return early ? uint8_t(frame / 32 % 3 == 0 ? BTN_LEFT : frame / 32 % 3 == 1 ? BTN_RIGHT : BTN_CW) : uint8_t(0);
        if (p.moves != moves) {
            moves = p.moves, taps = 0;
            const unsigned legal = legalPlacements(p.field);
            int id = 0;
            if (legal) do id = int(rng.below(PLACEMENTS)); while (!(legal >> id & 1));
            goal = placement(id);
        }
        uint8_t b = frame % 3 ? BTN_DOWN : 0;
        if (taps++ % 2 == 0) {
            if (goal.dir == RIGHT && p.pair.dir == UP) b |= BTN_CW;
            if (goal.dir == LEFT && p.pair.dir == UP) b |= BTN_CCW;
            if (goal.dir == DOWN && p.pair.dir != DOWN) b |= BTN_CW;
            if (p.pair.x < goal.x) b |= BTN_RIGHT;
            if (p.pair.x > goal.x) b |= BTN_LEFT;
        }
        return b;
    }
};

struct Prediction {
    int chains = 0, points = 0;         // the placement the pair is over now
    int bestChains = 0, bestPoints = 0; // the best of all placements of this pair
};

// ---- toko -------------------------------------------------------------------
// The start of a move, to go back to: the round, what is drawn of it, and how many frames of buttons were
// recorded by then. Not the record itself: it only grows at its end, so cutting it to that length gives the
// record of then. (A whole Game kept here would have its record copied every frame, and once more for every
// move of the history.)
struct MoveStart {
    Round round;
    View view[2];
    size_t frames = 0;
    int maxChain = 0, lastChain = 0, lastPoints = 0; // the chains shown beside the field then (Toko)
    void take(const Game& g) {
        round = g.round, view[0] = g.view[0], view[1] = g.view[1];
        frames = g.log.frames.size();
    }
    void give(Game& g) const {
        g.round = round, g.view[0] = view[0], g.view[1] = view[1];
        g.log.frames.resize(frames);
    }
};
struct Toko {
    Game game;
    MoveStart before;               // one frame ago (to save a move's start)
    std::vector<MoveStart> history; // the start of every move
    uint64_t seed = 1;
    bool hasBoard = false; // practice: start from startField
    GameField startField;
    std::wstring boardName;
    int maxChain = 0, lastChain = 0, lastPoints = 0;
    Prediction prediction;
    bool paused = false;

    void start(const Settings& s) {
        game.start(s.rules, seed, 1, hasBoard ? &startField : nullptr);
        history.clear();
        maxChain = lastChain = lastPoints = 0;
        keepBefore();
        prediction = {};
        paused = false;
    }
    // The state of now as the start of a move: the round, and the chains shown beside the field.
    void keepBefore() {
        before.take(game);
        before.maxChain = maxChain, before.lastChain = lastChain, before.lastPoints = lastPoints;
    }
    static void outcome(const Player& p, const Rules& rules, Placement at, int& chains, int& points) {
        PlayerCore core = p;
        Incoming nobody;
        Rng rng(1);
        const TurnResult t = playTurn(core, nobody, at, p.colors, rules, DEFAULT_TIMING, 0, rng);
        chains = t.chains, points = t.points;
    }
    void predict() {
        const Player& p = game.round.player[0];
        prediction = {};
        if (p.phase != Phase::Control) return;
        const unsigned legal = legalPlacements(p.field);
        const int here = placementId(p.pair.placement());
        if (legal >> here & 1) outcome(p, game.round.rules, p.pair.placement(), prediction.chains, prediction.points);
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (!(legal >> id & 1)) continue;
            int chains, points;
            outcome(p, game.round.rules, placement(id), chains, points);
            if (points > prediction.bestPoints) prediction.bestChains = chains, prediction.bestPoints = points;
        }
    }
    PlayerEvents step(uint8_t buttons) {
        PlayerEvents e[2];
        if (paused || game.round.state != RoundState::Playing) return e[0];
        keepBefore();
        const uint8_t b[2] = {buttons, 0};
        game.step(b, e);
        const Player& p = game.round.player[0];
        if (e[0].spawned) history.push_back(before);
        if (e[0].waveStarted) {
            lastChain = p.chain.chains;
            lastPoints = p.chain.chains == 1 ? p.wave.points : lastPoints + p.wave.points;
            maxChain = std::max(maxChain, lastChain);
        }
        return e[0];
    }
    // Back to the start of the current move; a second press soon after goes one move further back.
    void undo() {
        if (history.empty()) return;
        if (history.size() > 1 && game.round.frame - history.back().round.frame < 40) history.pop_back();
        const MoveStart& back = history.back();
        back.give(game); // the recorded buttons go back with it
        maxChain = back.maxChain, lastChain = back.lastChain, lastPoints = back.lastPoints;
        history.pop_back();
        keepBefore();
        paused = false;
    }
};

// The name of the AI of a seat (ai/agents.h) for the settings: `style` says which of the two AIs it is - Juraic as it
// is, or the one that hardly pokes -, `level` its level. At the top level they are x3 and x3q; below it lv1 to
// lv35, and lv1q to lv35q.
inline std::string aiOfLevel(int level, int style) {
    if (style) return "x3q";
    if (level == ai::LEVELS) return "x3";
    return "lv" + std::to_string(styleLevel(level, 0));
}

// The AI of a seat as the screen names it, by its name in the sources and the replays (ai/agents.h; Lv50, Lv51 and Lv51Ex
// have the names "lv50", "lv51" and those of netExRecord there). ex: the seat is marked for the Ex of its level (play/level_ex.h).
inline std::wstring aiSeatName(const std::string& name, bool ex) {
    if (netExOf(name)) return L"Lv51Ex";
    if (name == "lv50" || name == "lv51") return L"Lv" + std::wstring(name.begin() + 2, name.end());
    // (the AI of the game is called Juraic; in the tools, the replays and the sources it is x3, x3q for the one
    //  that hardly pokes, and lv1 to lv35 and lv1q to lv35q for their levels below the top. The two names on the
    //  screen are 催促（小） for x3 and 催促（極小） for x3q.)
    const int named = ai::levelOf(name), level = named ? named : ai::LEVELS;
    const bool quiet = ai::quietOf(name);
    if (name == "x3" || name == "x3q" || named) return aiLevelName(level, quiet, !quiet && level >= LEVEL_EX_FROM && ex);
    return ui::tr(L"AI（") + std::wstring(name.begin(), name.end()) + ui::tr(L"）");
}

// ---- versus ------------------------------------------------------------------------------
inline bool boostScreen(bool real, int cores) { return !real && cores > 1; }

template<class Say, class Log>
void reportMissing(const std::wstring& missing, const std::wstring& why, bool real, Say say, Log log) {
    if (missing.empty()) return;
    const auto notice = ui::format(L"{0} の代わりに Lv51 が打ちます（{1}）", {missing, why});
    say(notice, 51);
    if (real) log(notice);
}

template<class Load> void retryRoutes(bool asked, bool routes, bool ways, bool defaults, Load load) {
    if (!asked) return;
    if (!routes) load(0);
    if (!ways) load(1);
    if (!defaults) load(2);
}

struct Versus {
    // (SetEnd: a set is won and the match goes on - only with Rules::setsNeeded above 1)
    enum State { Ready, Play, RoundEnd, SetEnd, MatchEnd } state = Ready;
    Game game;
    Replay replay; // the rounds played so far
    int wins[2]{}, timer = 0, device[2]{};
    int sets[2]{};     // the sets won so far (wins: the rounds won in the set that is played)
    bool weak = false; // in the round that ended last an AI was short of time (App::judgeThinking): said on the screen
    bool picked[2]{};  // the AI of the seat was changed at the end of the match: it is seated anew for the next
    bool paused = false;
    Rng seeds{1};
    // A seat is played by a person (null) or by an AI.
    std::unique_ptr<ai::Agent> agent[2];
    // The AI of a seat begins its round on a thread of its own: up to Lv 39Ex it measures, before the first round of a match,
    // how fast this machine searches - a tenth of a second and more, in which no frame would be played. The countdown before
    // the round is longer. Nobody looks into the agent before began(i). (After `agent`: waited for before that goes.)
    std::future<void> beginning[2];
    void (*beforeLaunch)() = nullptr;
    template<class F> static void measureHere(F start) {
#ifdef _WIN32
        const int prior = GetThreadPriority(GetCurrentThread());
        struct Restore {
            int level;
            ~Restore() {
                if (level != THREAD_PRIORITY_NORMAL) SetThreadPriority(GetCurrentThread(), level);
            }
        } restore{prior != THREAD_PRIORITY_ERROR_RETURN && prior != THREAD_PRIORITY_NORMAL &&
                  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL) ? prior : THREAD_PRIORITY_NORMAL};
#endif
        start();
    }
    void began(int i) {
        if (!beginning[i].valid()) return;
        std::exchange(beginning[i], {}).get();
        noteAhead(i);
    }
    // (the moment of its choices in this round, which an AI may set as the round begins: for the replay)
    void noteAhead(int i) {
        if (const ai::PlacementAgent* placing = dynamic_cast<const ai::PlacementAgent*>(agent[i].get())) seatLog[i].ahead = placing->ahead;
    }
    std::wstring agentName[2];
    bool watching = false; // two AIs are watched: a seat may be told more than the screen shows (Settings::aiPairs and those after it)
    struct Told {
        bool pairs = false, columns = false, rival = false;
    } told[2];
    static Told toldOf(const Settings& s, int seat) {
        return seat ? Told{s.aiPairs != 0, s.aiColumns != 0, s.aiRival != 0} : Told{s.aiPairs1 != 0, s.aiColumns1 != 0, s.aiRival1 != 0};
    }
    static std::wstring toldText(const Told& t) {
        std::wstring text;
        for (const auto& [on, name] : {std::pair{t.pairs, ui::tr(L"先の組")}, std::pair{t.columns, ui::tr(L"おじゃま")},
                                       std::pair{t.rival, ui::tr(L"相手")}})
            if (on) text += (text.empty() ? L"" : ui::tr(L"・")) + std::wstring(name);
        return text.empty() ? text : ui::tr(L"＋") + text;
    }
    // The columns the next garbage of a seat falls in, in the order the game draws them (dropGarbage).
    static std::array<uint8_t, juraic::W> comingColumns(juraic::Rng rng) {
        std::array<uint8_t, juraic::W> column{0, 1, 2, 3, 4, 5};
        rng.partialShuffle(column.data(), column.size(), column.size() - 1);
        return column;
    }
    struct ColumnCache {
        std::optional<Rng> source;
        std::array<uint8_t, W> order{};
        ai::GarbageColumns columns;

        void show(const Rng& rng, ai::Observation& out, size_t seat) {
            if (!source || *source != rng) {
                source = rng;
                order = comingColumns(rng);
                columns = ai::GarbageColumns::of(rng);
            }
            out.nextGarbageOrder[seat] = order;
            out.garbageColumns[seat] = columns;
        }
    } columnCache[2];
    Rng agentSeeds{1};
    ai::Observation seen;
    AiLog seatLog[2];       // the AI of each seat as the replay names it, with the seed of its round
    bool notesKept = true;  // the round kept last has its AI's notes (keepNotes)
    int64_t logged[2][5]{}; // what the AI of each seat had counted of its thinking when a round was judged last (App::judgeThinking)
    // When set: given the settings of the AI of a seat as they are made (seat), before the AI is made with them.
    std::function<void(int seat, ai::Params&)> adjust;
    // The win chance as Lv50 on a seat reads it, for the screen (none: another AI, or a person).
    std::shared_ptr<lv50::Chance> chance[2];
    bool lv50Away[2]{}; // (Lv39Ex plays the rest of the round there: lv50::replaced)
    bool farAway[2]{};  // (normal Lv51 plays while future pairs are unreadable: lv50::farFallenBack)
    int64_t farAwayRound[2]{}, farAwayMatch[2]{}; // (the pairs each seat played so)
    int lv50Seats[2]{}; // (how many seats of Lv50 its threads were shared out for)
    // Lv50 on a seat: asked for, but not playing (the words for the screen; empty: it plays, or was not asked for).
    std::string lv50Missing[2];
    // The settings adjust gives by name (as loadParams reads them): they keep their values over those of the AI's name
    // and level.
    ai::ParamGiven adjusted;

    // name = one of ai/agents.h, or empty for a person. live: the match is played at the speed of
    // the screen (a self-test plays its frames as fast as they come).
    void seat(int i, const std::string& requested, const Settings& s, bool live = true,
              std::optional<bool> realGameEx = std::nullopt) {
        began(0), began(1);
        const bool selectedEx = realGameEx.value_or(s.rules.cancel &&
            (ai::namedEx(requested) || (i ? s.aiEx : s.aiEx1)));
        const int requestedLevel = ai::levelOf(requested);
        const std::string name = requestedLevel >= 38 ? "lv" + std::to_string(requestedLevel) + (selectedEx ? "ex" : "") : requested;
        // One choice of the AI takes far longer than a frame (40 x 10, three queues: about 90 ms,
        // at most about 300 seen). So the AI chooses in the pause before
        // its pair appears (twelve frames, thinkAhead) and on a thread of its own: no frame waits
        // for it, and a pair whose choice is not made when it appears is left alone until it is
        // (ai/agent.h, Thinking::Free). In a self-test the frame waits for the choice instead,
        // which gives the buttons of the tools whatever the speed of the machine.
        ai::Params params = ai::namedDefaults(name);
        params.beamWidth = 40, params.beamDepth = 10, params.beamQueues = 3;
        // (a match on the screen: the search of the settings. Automatic = the search the AI is measured
        // with (ai/params.h: 250 wide, 16 deep, eight queues), begun 40 wide and made as wide as the machine
        // has time for, up to that width; its depth and its queues are not cut: against Ama a search 10 deep
        // with three queues won 137 of 240 rounds where the measured one won 168 (10 deep with six queues
        // 147, 16 deep with three 138). By hand = the values set, neither wider nor narrower.)
        const ai::Params measured;
        if (live && s.aiAuto) params.beamDepth = measured.beamDepth, params.beamQueues = measured.beamQueues, params.thinkWidthMax = measured.beamWidth;
        if (live && !s.aiAuto) params.beamWidth = s.aiWidth, params.beamDepth = s.aiDepth, params.beamQueues = s.aiQueues, params.thinkFit = 0, params.thinkPlans = 0;
        // (when a choice is begun: the frames of the settings, or — 0, automatic — as late as this
        // machine's searches still get their full width, which the AI sets for every round
        // (ai/pace.h, chooseAhead). A self-test: 12 frames before the pair.)
        params.thinkAhead = live ? s.aiLead : 12;
        // A level below the top plays with the search of its level, whatever the settings above say, and never a
        // wider one (ai/level.h; on a machine too slow for it the clock still makes it narrower). The threads below
        // follow its number of queues.
        params = ai::configuredParams(name, params);
        // (each queue of the beam search on a thread of its own: the same choice in about a third of
        // the time; on a machine with fewer threads than that, one of them is left to the game)
        const int cores = int(std::thread::hardware_concurrency());
        params.searchThreads = cores > 0 ? std::max(1, std::min(params.beamQueues, cores - 1)) : params.beamQueues;
        // (the automatic search: every thread of the machine but one — but two from eight on —, and
        // three a queue at most. The choices are the same with any number, and since the threads share
        // the work of all queues (ai/build.h, Crew) every one of them helps.)
        if (live && s.aiAuto && cores > 0) params.searchThreads = std::max(1, std::min(3 * params.beamQueues, cores - (cores >= 8 ? 2 : 1)));
        // (set by hand: as many as said. Those beyond one a queue help to value the fields of a layer,
        // ai/build.h; the choices are the same, a wide search takes less time)
        if (live && s.aiThreads > 0) params.searchThreads = s.aiThreads;
        // On a slower machine the searches are cut short rather than the pair kept waiting: they stop
        // 180 ms after the choice was begun at the latest, and early enough for the choice to be made before
        // the frame its pair appears in (ai/params.h thinkSpare; the choice begins in the first of the 11 frames
        // before the pair). (Not in a self-test: there the buttons must not depend on the machine.)
        // (with aiLead: what is left 20 ms before the pair, if that is less)
        if (live) params.thinkBudget = liveThinkBudget(s.aiLead, s.aiBudget);
        if (adjust) adjust(i, params);
        agent[i] = name.empty() ? nullptr : ai::makeConfiguredAgent(name, params, &adjusted);
        // (for the replay: what the AI needs to make its choices again, replay.h)
        seatLog[i] = AiLog{name, 0, params.beamWidth, params.beamDepth, params.beamQueues, params.thinkAhead, {}};
        if (ai::X3Agent* x3 = dynamic_cast<ai::X3Agent*>(agent[i].get())) x3->noting = true;
        for (int64_t& held : logged[i]) held = 0;
        const int namedLevel = ai::levelOf(name);
        const int level = namedLevel ? namedLevel : ai::LEVELS;
        const bool quiet = ai::quietOf(name);
        const bool ex = !quiet && level >= LEVEL_EX_FROM && selectedEx;
        if (ai::PlacementAgent* placing = dynamic_cast<ai::PlacementAgent*>(agent[i].get())) {
            placing->thinking = live ? ai::Thinking::Free : ai::Thinking::Thread;
            if (placing->ahead < 1) placing->ahead = 12; // (an AI that does not choose the moment itself)
            // (the Ex of a level, play/level_ex.h: the way that is over soonest - with the cancel, from Lv 36 up, where
            //  the seat is marked so; seat 1 is the 2P side)
            placing->fastestWays = ex || placing->ordinaryFastest;
            // (played live: the way of the pair to come is searched on a thread of its own once its placement is chosen, and the
            //  frame the pair appears in finds it there. As many states as the search made in that frame, so the way is the
            //  same one; a search not done by then is made in the frame as before. The mode of the real game sets its own.)
            if (live && !realGameEx && placing->fastestWays) placing->fastestAhead = placing->fastestStates;
        }
        agentName[i] = aiSeatName(name, selectedEx);
        told[i] = watching && live && !name.empty() ? toldOf(s, i) : Told{};

        if (auto* placing = dynamic_cast<ai::PlacementAgent*>(agent[i].get()); placing && told[i].pairs) placing->againFresh = true;
        chance[i].reset(), lv50Missing[i].clear();
        lv50Away[i] = farAway[i] = false;
        // (Lv50: the match on the screen only - the Ex of the last level, made above, plays where Lv50 cannot)
        if (live && !realGameEx && !name.empty() && seatNetLevel(s, i)) {
            // (watched: the other seat is counted as the settings have it, as it may be seated only after this one)
            const bool both = watching ? netComes(s, 1 - i) != 0 : chance[1 - i] != nullptr;
            seatLv50(i, s, both ? 2 : 1);
            if (both && chance[i] && chance[1 - i] && lv50Seats[1 - i] != 2) seatLv50(1 - i, s, 2); // (two of them: the threads are shared out)
        }
        if (live && !chance[i] && chance[1 - i] && lv50Seats[1 - i] == 2) seatLv50(1 - i, s, 1); // (one left: all of them again)
        nameTold();
    }
    void nameTold() {
        for (int k = 0; k < 2; ++k)
            if (const auto mark = toldText(told[k]); !mark.empty() && agent[k] && agentName[k].find(mark) == std::wstring::npos) agentName[k] += mark;
    }
    // The level of Lv50 or Lv51 that plays on a seat as the settings have it (0: another AI, or not to be had).
    static int netComes(const Settings& s, int i) {
        const int net = seatNetLevel(s, i);
        return net && lv50::ready(net) && lv50::fits(net, s.rules) ? net : 0;
    }
    void seatLv50([[maybe_unused]] int i, [[maybe_unused]] const Settings& s, [[maybe_unused]] int seats) {
#if JURAIC_NET_SEAT
        const int net = seatNetLevel(s, i);
        if (!lv50::ready(net)) lv50Missing[i] = "準備ができていません";
        else if (!lv50::fits(net, s.rules)) lv50Missing[i] = "4色・4個で消えるルール・通常の速さの時だけ打ちます";
        else {
            auto shown = std::make_shared<lv50::Chance>();
            lv50::wantedThreads = s.aiNetThreads, lv50::fireLost = s.aiFireLost != 0;
            const auto exOf = [&](int k, bool pairs) {
                return pairs && seatEx(s, k) && lv50::farAvailable;
            };
            const bool ex = exOf(i, told[i].pairs);
            lv50::Coming coming;
            if (watching) coming = {netComes(s, 1 - i), exOf(1 - i, toldOf(s, 1 - i).pairs)};
            else coming.quickDrop = s.quickDrop != 0 && !agent[1 - i];
            if (auto made = lv50::makeMatchAgent(net, shown, seats, lv50Missing[i], agent[i], told[i].rival, ex, agent[1 - i].get(), coming)) { // （いまの席の Lv39Ex は、Lv50 が打てなくなった時の控えになる）
                agent[i] = std::move(made), chance[i] = std::move(shown), lv50Seats[i] = seats;
                agentName[i] = ex ? L"Lv51Ex" : L"Lv" + std::to_wstring(net);
                seatLog[i] = AiLog{};
                seatLog[i].name = ex ? "lv51ex" : "lv" + std::to_string(net);
            }
        }
#endif
    }
    // The match is left: Lv50 is let go of, with the large memory it thinks in (another AI stays until the next match
    // seats its own).
    void leave() {
        for (int i = 0; i < 2; ++i) {
            picked[i] = false; // (a level changed at its end was for the match after it)
            if (chance[i]) began(i), agent[i].reset(), chance[i].reset();
        }
    }
    void startMatch(const Settings& s, uint64_t seed) {
        seeds = Rng(seed);
        agentSeeds = Rng(seed, ai::AGENT_STREAM);
        wins[0] = wins[1] = sets[0] = sets[1] = 0;
        weak = false;
        for (int i = 0; i < 2; ++i) farAwayRound[i] = farAwayMatch[i] = 0;
        replay = Replay{s, 2, TIMING_VERSION, {}};
        notesKept = true;
        // (a seat made for two of them whose other one could not be made: all the threads are its own)
        for (int i = 0; i < 2; ++i)
            if (chance[i] && lv50Seats[i] != (chance[1 - i] ? 2 : 1)) seatLv50(i, s, chance[1 - i] ? 2 : 1), nameTold();
        startRound(s);
    }
    void startRound(const Settings& s) {
        began(0), began(1);
        keepNotes();
        game.start(s.rules, seeds.next() % 1000000000ull, 2);
        for (int i = 0; i < 2; ++i) {
            lv50Away[i] = farAway[i] = false;
            if (!agent[i]) continue;
            const uint64_t seed = seatLog[i].seed = agentSeeds.next();
            if (const ai::X3Agent* x3 = dynamic_cast<const ai::X3Agent*>(agent[i].get()); x3 && x3->budgetMs() > 0) {
                try {
                    if (beforeLaunch) beforeLaunch();
                    beginning[i] = ai::thinkAside([mine = agent[i].get(), i, seed] { mine->startRound(i, seed); });
                    continue;
                } catch (const std::system_error&) {
                } catch (const std::bad_alloc&) {
                }
                measureHere([&] { agent[i]->startRound(i, seed); });
            } else agent[i]->startRound(i, seed);
            noteAhead(i);
        }
        state = Ready, timer = 90, paused = false;
    }
    // The round is over (or left): it goes to the replay, with how it stands, the AI of its seats and the win chances they read.
    void keepRound() {
        began(0), began(1);
        int64_t reads = 0;
        game.log.result = roundSummary(game.round);
        for (int i = 0; i < 2; ++i) {
            if (agent[i]) game.log.ai[i] = seatLog[i];
            if (chance[i]) game.log.chance[i] = chance[i]->read(reads);
        }
        replay.rounds.push_back(game.log);
        notesKept = false;
    }
    // The round has ended: its win is counted and it goes to the replay.
    void roundOver() {
        if (game.round.state == RoundState::Won0) ++wins[0];
        if (game.round.state == RoundState::Won1) ++wins[1];
        keepRound();
        state = RoundEnd;
    }
    // After a round: the seat that has won the set with it (the set is counted, here), or -1 while the set goes on.
    int setWon(const Rules& rules) {
        const int seat = wins[0] >= rules.winsNeeded ? 0 : wins[1] >= rules.winsNeeded ? 1 : -1;
        if (seat >= 0) ++sets[seat];
        return seat;
    }
    // What the AI seats decided by the clock in the round kept last, for the replay. Before the
    // next round begins and before the replay is saved, not as the round ends: an AI may be in
    // the middle of a choice then, and this waits for it.
    void keepNotes() {
        if (notesKept || replay.rounds.empty()) return;
        notesKept = true;
        for (int i = 0; i < 2; ++i) {
            ai::X3Agent* x3 = dynamic_cast<ai::X3Agent*>(agent[i].get());
            AiLog& a = replay.rounds.back().ai[i];
            if (!x3 || a.name.empty()) continue;
            for (const ai::X3Agent::Note& n : x3->takeNotes()) a.choices.push_back(AiChoice{n.move, n.pairs, n.id, 0, n.cut, n.widths});
            for (size_t k = 0; k + 1 < x3->lateLog.size(); k += 2)
                for (AiChoice& c : a.choices)
                    if (c.move == x3->lateLog[k]) c.late = x3->lateLog[k + 1];
            // (a second choice of a move, the note after that of its first: the frames after the pair appeared at which it came)
            for (size_t k = 0; k + 1 < x3->againLog.size(); k += 2)
                for (size_t c = a.choices.size(); c-- > 1;)
                    if (a.choices[c].move == x3->againLog[k] && a.choices[c - 1].move == x3->againLog[k]) {
                        a.choices[c].late = x3->againLog[k + 1];
                        break;
                    }
        }
    }
    void countdown() {
        if (paused || state != Ready || (!chance[0] && !chance[1])) return;
        for (int i = 0; i < 2; ++i) {
            if (beginning[i].valid() && beginning[i].wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;
            if (chance[i] && !lv50::begun(agent[i].get())) return;
        }
        for (int i = 0; i < 2; ++i) {
            if (!chance[i]) continue;
            ai::observe(game.round, i, seen);
            lv50::waiting(*agent[i], seen);
        }
    }
    // The buttons of an AI seat for the frame that is played next.
    uint8_t agentButtons(int i) {
        began(i);
        ai::observe(game.round, i, seen);
        if (told[i].pairs) { // (every pair of the round: the 128 of the table, from the one that appears next on)
            const int n = std::max(game.round.player[0].nextPair, game.round.player[1].nextPair) + TSUMO_PAIRS;
            const auto more = [n](const Tsumo& from, auto& to) {
                const int had = int(to.pairs.size());
                to.pairs.resize(size_t(std::max(n, had)));
                for (int k = had; k < n; ++k) to.pairs[size_t(k)] = from.pair(k);
            };
            more(game.round.tsumo, seen.tsumo);
            seen.fixedPairs = !seen.ownTsumo;
            if (seen.ownTsumo) more(game.round.tsumo1, seen.tsumo1);
        }
        if (told[i].columns)
            for (size_t k = 0; k < size_t(game.round.players); ++k)
                columnCache[k].show(game.round.garbageRng[k], seen, k);
        return agent[i]->frame(seen);
    }
};

// ---- watching a replay --------------------------------------------------------------------
struct Viewer {
    Replay replay;
    Game game;
    size_t round = 0, frame = 0;
    bool paused = false, finished = false;
    bool differs = false;

    const wchar_t* openingNotice(std::optional<bool> same) {
        differs = same == false;
        if (replay.timingVersion < TIMING_VERSION)
            return ui::tr(L"前の版で保存したリプレイです。記録した時と違う進み方をするかもしれません");
        if (differs) return ui::tr(L"記録と違う進み方になりました");
        if (!same && replay.timingVersion > TIMING_VERSION)
            return ui::tr(L"このソフトより新しい版で保存したリプレイです。記録した時と違う進み方をするかもしれません");
        return nullptr;
    }
    const wchar_t* finish() {
        finished = true;
        if (differs && replay.timingVersion < TIMING_VERSION) return ui::tr(L"記録と違う進み方になりました");
        return nullptr;
    }
    std::wstring name;
    int wins[2]{};        // rounds won so far in the set on the screen, for the stars between the fields
    int sets[2]{};        // the sets that are over (a replay with Rules::setsNeeded above 1)
    bool counted = false; // the round on the screen is in `wins`
    // A round that is over stays on the screen for two seconds, with the seat that won it; then the next begins by itself.
    static constexpr int ROUND_REST = 2 * FPS;
    int rest = 0; // the frames it has stayed so far

    // The frames of the round on the screen that are kept to go back to: its first, every one a pair appeared in, and one
    // every MARK_EVERY frames at least. What lies after one is played again from it, with what is drawn: the same frames.
    struct Mark : MoveStart {
        bool pair = false;                   // a pair appeared in it, or the round began
        std::unique_ptr<LinkedRound> linked; // (a match of two machines: Game::linked)
    };
    static constexpr size_t MARK_EVERY = 300;
    std::vector<Mark> marks;
    struct Standing {
        int wins[2]{}, sets[2]{};
    };
    std::vector<Standing> began; // the wins and sets as each round began, up to the one on the screen

    std::optional<size_t> lastUndo;

    void startRound() {
        lastUndo.reset();
        game.startReplay(replay, replay.rounds[round]);
        frame = 0, rest = 0, counted = false;
        began.resize(round);
        began.push_back({{wins[0], wins[1]}, {sets[0], sets[1]}});
        marks.clear(), keep(true);
    }
    void keep(bool pair) {
        Mark& mark = marks.emplace_back();
        mark.take(game), mark.pair = pair;
        if (game.linked) mark.linked = std::make_unique<LinkedRound>(*game.linked);
    }
    // Plays the next frame of the round on the screen, which is not played() yet.
    void step(PlayerEvents events[2]) {
        const uint16_t f = replay.rounds[round].frames[frame++];
        const uint8_t buttons[2] = {uint8_t(f & 255), uint8_t(f >> 8)};
        game.step(buttons, events);
        countRound();
        // (played again after going back: what was kept then still is)
        const bool pair = events[0].spawned || events[1].spawned;
        if (frame > marks.back().frames && (pair || frame >= marks.back().frames + MARK_EVERY)) keep(pair);
    }
    // To a frame of the round on the screen that was shown before.
    void seek(size_t to) {
        lastUndo.reset();
        size_t at = marks.size() - 1;
        while (marks[at].frames > to) --at;
        marks[at].give(game);
        if (marks[at].linked) *game.linked = *marks[at].linked;
        frame = marks[at].frames, rest = 0, counted = finished = false;
        for (int i = 0; i < 2; ++i) wins[i] = began[round].wins[i], sets[i] = began[round].sets[i];
        PlayerEvents events[2];
        while (frame < to) step(events);
        countRound(); // (a pair can appear in the frame that ends the round)
    }
    // To the end of the round before the one on the screen.
    void roundBefore() {
        --round, finished = false;
        for (int i = 0; i < 2; ++i) wins[i] = began[round].wins[i], sets[i] = began[round].sets[i];
        startRound();
        PlayerEvents events[2];
        while (!played()) step(events);
    }
    // Back by `frames` frames, and no further than the first of the round; from there to the end of the round before.
    // False: at the first frame of the replay.
    bool back(size_t frames) {
        if (frame) seek(frame > frames ? frame - frames : 0);
        else if (round) roundBefore();
        else return false;
        return true;
    }
    // A repeated press starts from the last jump, even if playback has advanced in between. speed: frames an update plays.
    bool backPair(int speed = 1) {
        // Only the interval between presses matters. Never discard recent spawns on the first press.
        size_t before = lastUndo && frame - *lastUndo <= size_t(speed) * FPS / 2 ? *lastUndo : frame;
        for (;;) {
            for (size_t at = marks.size(); at-- > 1;) {
                if (!marks[at].pair || marks[at].frames >= before) continue;
                seek(marks[at].frames);
                lastUndo = frame;
                return true;
            }
            if (!round) return back(frame);
            roundBefore();
            before = frame + 1;
        }
    }
    // The round on the screen has been played to its end; true once it has stayed for its time as well.
    bool played() const { return frame >= replay.rounds[round].frames.size() || game.round.state != RoundState::Playing; }
    bool rested() { return ++rest > ROUND_REST; }
    // A seat of the round as a match names it: the AI that played it, with what it was told beyond the screen (two AIs
    // that were watched). Empty: a person, or a replay without the lines of the AI.
    std::wstring seatName(int seat) const {
        const RoundLog& log = replay.rounds[round];
        const std::string& name = log.ai[seat].name;
        if (name.empty()) return {};
        const Settings& s = replay.settings;
        std::wstring text = aiSeatName(name, s.rules.cancel && (ai::namedEx(name) || (seat ? s.aiEx : s.aiEx1)));
        if (!log.ai[1 - seat].name.empty()) text += Versus::toldText(Versus::toldOf(s, seat));
        return text;
    }
    // The win chance the AI of a seat had read by the frame on the screen.
    std::span<const lv50::Chance::Point> chance(int seat) const {
        const auto& all = replay.rounds[round].chance[seat];
        const auto end = std::upper_bound(all.begin(), all.end(), game.round.frame, [](int64_t now, const lv50::Chance::Point& p) { return now < p.frame; });
        return {all.begin(), end};
    }
    // From the first round again.
    void restart() {
        round = 0, finished = false, wins[0] = wins[1] = sets[0] = sets[1] = 0;
        startRound();
    }
    // On to the next round. A set that is over is counted, and the rounds are counted anew (Versus::setWon).
    void nextRound() {
        const Rules& rules = replay.settings.rules;
        if (rules.setsNeeded > 1 && std::max(wins[0], wins[1]) >= rules.winsNeeded) ++sets[wins[1] > wins[0]], wins[0] = wins[1] = 0;
        ++round;
        startRound();
    }
    // The round on the screen is over: its winner gets his star, as in the match (Versus::roundOver).
    void countRound() {
        const RoundState s = game.round.state;
        if (counted || s == RoundState::Playing) return;
        counted = true;
        if (s == RoundState::Won0) ++wins[0];
        if (s == RoundState::Won1) ++wins[1];
    }
};

// A round of a replay played from its buttons without a window: how it ended (roundSummary).
inline std::string roundPlayed(Game& game, const Replay& replay, const RoundLog& log) {
    game.startReplay(replay, log);
    for (const uint16_t f : log.frames) {
        const uint8_t buttons[2] = {uint8_t(f & 255), uint8_t(f >> 8)};
        PlayerEvents e[2];
        game.step(buttons, e);
    }
    return roundSummary(game.round);
}
inline bool resultMatches(const RoundLog& log, const Round& round, const std::string& summary) {
    if (round.players == 1 && log.result.find(" pair ") != std::string::npos)
        return log.result == soloResult(round, summary);
    return log.result == summary;
}

// Play each round once and compare recorded results while the final position is available.
inline std::string replayResult(const Replay& replay, bool* differs = nullptr) {
    const auto game = std::make_unique<Game>();
    std::string result;
    if (differs) *differs = false;
    for (const RoundLog& log : replay.rounds) {
        const auto line = roundPlayed(*game, replay, log);
        if (differs && !log.result.empty() && !resultMatches(log, game->round, line)) *differs = true;
        result += line + '\n';
    }
    return result;
}
// Does a replay go as the game did that it records: does every round end as its line says (RoundLog::result)?
// Nothing when none ends otherwise but one has no such line (a version before 1.3).
inline std::optional<bool> asRecorded(const Replay& replay) {
    const auto game = std::make_unique<Game>();
    bool all = true;
    for (const RoundLog& log : replay.rounds) {
        if (log.result.empty()) all = false;
        else {
            const auto line = roundPlayed(*game, replay, log);
            if (!resultMatches(log, game->round, line)) return false;
        }
    }
    return all ? std::optional<bool>(true) : std::nullopt;
}

// Plays a replay without a window, the way the viewer does (loadReplay, then
// Game::step with the recorded buttons), and writes how every round ended to
// <file>.result. Returns 0; 7 when the file cannot be read; 8 when a round ends
// otherwise than the file says (asRecorded), or when
// <file>.expected exists and says something else (tools/ai_match writes it);
// 9 when requireExpected is set and <file>.expected is missing or cannot be read;
// 10 when <file>.result cannot be written whole.
inline int checkReplay(const std::filesystem::path& file, bool requireExpected = false) {
    Replay replay;
    if (!loadReplay(file, replay)) return 7;
    bool other = false;
    const std::string result = replayResult(replay, &other);
    std::filesystem::path resultFile = file, expectedFile = file;
    {
        std::ofstream out(resultFile += ".result", std::ios::binary);
        out << result;
        out.close();
        if (!out) return 10;
    }
    std::ifstream expected(expectedFile += ".expected", std::ios::binary);
    if (!expected) return requireExpected ? 9 : other ? 8 : 0;
    std::stringstream text;
    text << expected.rdbuf();
    return text.str() == result && !other ? 0 : 8;
}

// A match over UDP without a window, a script in the own seat (--net-test): the host listens on this machine only
// (host 1: at ::1, 2: at 127.0.0.1) or, 3, at every address of it (for a guest on another machine); the guest calls.
// Ticks come every two milliseconds instead of sixty a second. Writes how every round ended and what both seats
// pressed to `out`; the files of the two programs must be equal. Returns 0 when the match was played to its end.
inline int netTest(NetPlay& n, int host, const std::string& address, int port, const std::filesystem::path& out) {
    auto line = std::make_unique<UdpLine>();
    if (host ? !line->listen(port, host == 3 ? 0 : host) : !line->call(address, port)) return 2;
    Settings s;
    s.rules.winsNeeded = 2;
    if (host) n.host(std::move(line), s, "host", 4242, 0);
    else n.join(std::move(line), s, "guest");
    n.peer.silenceLimit = 5000;
    ScriptBot bot;
    bot.rng = Rng(host ? 7 : 99);
    const auto nothing = [](int, const PlayerEvents&) {};
    using Clock = std::chrono::steady_clock;
    const Clock::time_point begun = Clock::now();
    int linger = 1500; // (after the end: the other program may still need the last buttons)
    for (int64_t tick = 0; linger > 0; ++tick) {
#ifdef _WIN32
        while (Clock::now() < begun + std::chrono::milliseconds(2 * tick)) Sleep(1);
#else
        while (Clock::now() < begun + std::chrono::milliseconds(2 * tick)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
#endif
        if (tick > 2 * 60 * 500) return 3; // (two minutes with nobody, or a match that does not end)
        if ((n.stage == NetPlay::Ready || n.stage == NetPlay::RoundEnd || n.stage == NetPlay::SetEnd) && n.timer > 2) n.timer = 2;
        n.tick(bot(n.link.round.player[n.seat()], tick), nothing);
        if (n.stage == NetPlay::Over && linger == 1500) return 4;
        if (n.stage == NetPlay::Over) break; // (the other program has left after the end of the match)
        if (n.stage == NetPlay::MatchEnd) --linger;
    }
    std::ofstream file(out, std::ios::binary);
    file << "delay " << n.peer.match.delay << " rounds " << n.replay.rounds.size() << " sets " << n.sets[0] << ' ' << n.sets[1] << '\n';
    for (const RoundLog& log : n.replay.rounds) {
        uint64_t h = log.seed;
        for (const uint16_t b : log.frames) h = (h ^ b) * 0x9E3779B97F4A7C15ull, h ^= h >> 29;
        file << "round seed " << log.seed << " frames " << log.frames.size() << " buttons " << std::hex << h << std::dec << '\n';
    }
    n.leave();
    return 0;
}

} // namespace play
