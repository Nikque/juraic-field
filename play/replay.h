#pragma once
// A replay is the seed, the rules and the buttons of every frame; playing it
// back runs the same game again (game/match.h is deterministic).
//
// Text file:
//   JURAIC_FIELD_REPLAY <1|2> <version>      (2: a match of two machines, which has the line "link")
//   players <1|2>
//   link <delay>                  a match of two machines: the frames by which garbage is late (game/link.h)
//   <name>=<value> ...            the rule settings (settings.h)
//   ROUND <seed> <frames> [BOARD <84 digits>]
//   <count>x<buttons0>,<buttons1> ...   runs of equal frames
//   END
//   RESULT <roundSummary> [pair none | pair <x> <y> <direction> <upper> <gain>]   (the pair is for solo saves)
//   AI <seat 0|1> <name> <seed> <width> <depth> <queues> <ahead> <choices>      (a seat an AI played; after the END of its round)
//   <moves>:<pairs>:<placement>:<frames late>:<searches cut>[:<width>.<width>...] ...   one for every choice
//   AIEND
//   CHANCE <seat 0|1> <count>      (a seat whose AI read its win chance, Lv50 and Lv51; after the END of its round)
//   <frame>:<win chance, in ten thousandths>:<positions read, -1 = unknown> ...      one for every choice
//   CHANCEEND
//
// The RESULT line tells whether the replay goes as the game did that it records (play/session.h, asRecorded): a file
// that was damaged, or one of a version with other rules, may end otherwise. A replay without it (before 1.3) says nothing.
// The CHANCE lines are shown as the replay is played (play/main.cpp, drawViewer) and change nothing of it. A version
// that does not know either passes over them, as over the AI lines.
// The AI lines are what the game's AI needs to make its choices again (in a measuring tool): the
// seed of the agent, the search it was given, and what the clock decided in each choice (ai/pace.h,
// X3Pace::Note; frames late = the frames the pair waited for its choice, ai/agent.h). Playing a
// replay back does not need them, and a replay without them is read as before. A reader that does
// not know them passes over them: they hold no '=' and none of its words.
// Two choices in a row with the same <moves>: the pair's first choice and its
// second, made when the third pair came into the window (Params::thinkAgain). <frames late> of the
// second: the frames after the pair appeared at which that choice came (0 = before it appeared,
// -1 = not while the pair was in the air), PlacementAgent::againLog.
#include <charconv>
#include "../game/link.h"
#include "settings.h"
#include <sstream>

namespace play {

// The version of a replay. It is raised when Timing or the control rules change - a replay is played with the
// frame counts of the game that reads it, so one recorded with other frame counts cannot be read any more - and
// when the game's AI chooses otherwise: a tool that makes the choices of a replay again
// reads the version to know which AI wrote the AI lines.
//   5: the frame counts and the control rules as measured on the real game (the auto-repeat after 10 frames,
//     a pair left alone locking by Timing::lockGain, the wait after a lock, pre-input, the points of a lock by
//     the down key, the pair that comes into the window of the next pairs shown four frames before a pair
//     appears).
//   6: the rules of 5. The game's AI lets its pair go straight down while its second
//     choice is on its way (ai/agent.h, holdSecond); a tool that makes the choices of a replay again
//     plays one of version 5 without that.
//   7: the rules of 5 and 6. The game's AI sets out for its first choice at once
//     (Params::thinkHold 0): the tool plays a replay of version 6, and only that, with the straight drop.
//   8: the rules of 5 to 7. In its reading the game's AI takes the frame of a lock on a
//     tall field from the buttons (Params::x3TallPaths 10), and it counts one key piece at most.
//     The AI of the versions before counted two on some fields; that code is not in these sources,
//     so a tool built from them does not make the choices of a replay before 8 again.
//   9: the rules of 5 to 8. The game's AI counts the moves that fit into a stretch of
//     frames with the length of a move taken from the cells on the field (Params::x3MoveFramesMid 46,
//     x3MoveFramesLate 40), and so the frames of a pair that does not help in its reading of an exchange
//     (xWildFramesMid, xWildFramesLate); it takes the average over the queues for the chain the opponent
//     can build while its own runs (x3OutlastMean 1); and it values a field with numbers of its own
//     (evKey 160, evFireHeight 300, evValley 75, evHill 75); and it takes the placement with the largest
//     sum without chance (b0Noise 0). The tool plays a replay of version 8 with one length of a move
//     (x3MoveFramesMid, x3MoveFramesLate, xWildFramesMid and xWildFramesLate 0), x3OutlastMean 0, evKey 200,
//     evFireHeight 289, evValley 100, evHill 100 and b0Noise 5.
//  10: the rules of 5 to 9. The game's AI pokes with a chain that sends four pieces of garbage or more
//     (x3MinPoke 4), judges a poke with the values of ai/params.h (x3PokeGain 0 and the six named with it
//     there) and values a field with evFireHeight 289. The tool plays a replay of version 9 with x3MinPoke 6
//     and x3PokeGain 150.
//  11: the rules of 5 to 10. In its reading the game's AI takes the frames a pair in the air has
//     lain on the ground off the wait after its lock, as the game does (Params::x3AirRest 1). The tool plays a replay
//     of version 10 with 0.
//  12: the rules of 5 to 11. The game's AI builds with eight made-up sequences of pairs from a table that
//     holds pairs of one colour (Params::beamFixedQueues 4, beamQueues 8). The tool plays a replay of version 11
//     or before with the six fixed sequences, beamFixedQueues 1 (the number of queues is in the replay's AI line).
//  13: the rules of 5 to 12. In a round that is won already the game's AI puts its pairs where its
//     search puts them (Params::x3WinBuild 1). The tool plays a replay of version 12 or before with 0, the first
//     winning placement without a search.
//  14: the rules of 5 to 13. At its top level the game's AI builds on against a running chain by whether the
//     answer will be large enough, and guards against an attack the pair in his hand fires where that costs next
//     to nothing (Params::x3Enough 110, x3Guard 10, x3GuardNear 20, x3GuardMost 50). The tool plays a replay of
//     version 13 or before with x3Enough 0 and x3Guard 0.
//  15: the rules of 5 to 14, and garbage in the 13th row right above a coloured piece that clears is cleared with it
//     (Rules::clearTopGarbage). A replay of version 14 or before is played without that.
//  16: the rules of 5 to 15 with the frame counts of the real game's records: the rate of margin time by its steps
//     (Rules::rateAt), a landing after a lock of LOCK_WAIT_FLOOR frames at least, the frame a pair lies before it
//     locks (Timing::spawnToLock), and a chain confirmed no earlier than its last attack lands
//     (Timing::confirmAfterLanding). A replay of version 15 or before is played with these.
//  17: the rules of 5 to 16, and a match of two machines keeps the preview of the garbage as a round on one machine
//     does, seen `delay` frames late (game/link.h). A replay of a match of two machines of version 16 or before is
//     played with this; a game of version 16 or before is refused as the other side of a match over a network.
//  18: the rules of 5 to 17, and the frames from a lock to the next pair as the real game has them: the next pair can be
//     moved 11 frames after the check that finds nothing or the end of a fall of garbage (Timing::nextFrames), and 1 frame
//     of the landing at least is waited for after a lock (LOCK_WAIT_FLOOR). With the cancel (Rules::cancel) the next pair
//     comes a frame later than before. Without it a pair that fell to where it lies and is not torn takes as long as
//     before, and its chain starts a frame sooner; after one that was moved or turned onto the ground and lay there before
//     its lock the next pair comes a frame later (PairControl::unrested), after one that lay where it was kicked up from the
//     floor as many frames later as it lay there (Timing::liftEndsRest), after one that fell and lay before a quick drop a
//     frame sooner, and after a torn one a frame later, two when it locked in the frame it landed in (Timing::lockLag). A replay
//     of version 17 or before is played with these; a game of version 17 or before is refused as the other side of a match
//     over a network.
//  19: the rules of 5 to 18, and garbage whose every piece falls on columns 13 high, where it is lost, takes the time of
//     its fall to the 14th row (Timing::garbageFrames), not a frame, and two pieces and more of which each falls on a
//     column full to that row take 15 frames and more (Timing::emptyDrop). A replay of version 18 or before is played with these;
//     a game of version 18 or before is refused as the other side of a match over a network.
//  20: the rules of 5 to 19, and a pair whose child would come into a piece of the 14th row does not move to that side, as
//     with a piece in any other row (stepPair, game/control.h). Before, the child was pushed to the side and the pair moved on.
//     A replay of version 19 or before is played with this; a game of version 19 or before is refused as the other side of a
//     match over a network.
//     With cancel, use the eight-frame ceiling and kick rules, preserve the fall across floor kicks,
//     count supported turns and full falls to nine, and limit voluntary quick rises to seven.
// Replays of the versions before 5 are refused, and so is a file that begins with another first word.
constexpr int TIMING_VERSION = 20;
constexpr int OLDEST_VERSION = 5; // the oldest version that is read

// One choice of an AI seat, and the AI of a seat in a round (name empty = a person, or a replay without AI lines).
struct AiChoice {
    int move = 0, pairs = 0, id = -1, late = 0, cut = 0;
    std::vector<int> widths;
};
struct AiLog {
    std::string name;
    uint64_t seed = 0;
    int width = 0, depth = 0, queues = 0, ahead = 0; // beamWidth, beamDepth, beamQueues, thinkAhead
    std::vector<AiChoice> choices;
};

struct RoundLog {
    uint64_t seed = 0;
    bool hasBoard = false;
    juraic::GameField board; // start field of player 1 (practice)
    std::vector<uint16_t> frames; // buttons of player 1 | buttons of player 2 << 8
    std::string result;           // Final summary and optional solo pair. Empty if no result was recorded.
    AiLog ai[2];
    std::vector<lv50::Chance::Point> chance[2]; // the win chance the AI of a seat read, by the frames (none: no such AI)
};

struct Replay {
    Settings settings;
    int players = 1;
    int timingVersion = TIMING_VERSION;
    std::vector<RoundLog> rounds;
    // A match of two machines (play/netplay.h): the frames by which the garbage of one seat reaches the other
    // (game/link.h), 0 = a match on one machine. Its rounds are played back as the two machines played them.
    // Such a replay has another number after its first word, so that a program from before does not play it
    // as a match of one machine.
    int linkDelay = 0;
    juraic::Timing timing() const { return juraic::Timing{}; } // the frame counts its rounds are played with: those of today for every version that is read
};

// One line that tells how a round stands: for comparing a round played again
// with the round as it was played (the game against a replay, a tool against the game).
inline std::string roundSummary(const juraic::Round& r) {
    std::ostringstream s;
    s << "state " << int(r.state) << " frames " << r.frame;
    for (int i = 0; i < r.players; ++i) {
        const juraic::Player& p = r.player[i];
        s << " | score " << p.scoring.score << " moves " << p.moves << " field " << std::hex
          << uint64_t(juraic::KeyHash()(p.field.f.key())) << std::dec << ' ';
        for (int x = 0; x < juraic::W; ++x) s << int(p.field.row14[size_t(x)]);
    }
    return s.str();
}

// Include the falling pair in a solo save, keeping the text used by external replay checks unchanged.
inline std::string soloResult(const juraic::Round& r, std::string summary) {
    const auto& p = r.player[0];
    if (p.phase != juraic::Phase::Control) return summary + " pair none";
    const auto& q = p.pair;
    std::ostringstream s;
    s << summary << " pair " << int(q.x) << ' ' << int(q.y) << ' ' << int(q.dir) << ' ' << q.upper << ' ' << q.gain;
    return s.str();
}

inline bool saveReplay(const std::filesystem::path& path, Replay& r) {
    std::error_code ignored;
    std::filesystem::create_directories(path.parent_path(), ignored);
    std::ofstream out(path, std::ios::binary);
    if (!out) return false; // (nothing of ours is there to take away)
    out << "JURAIC_FIELD_REPLAY " << (r.linkDelay ? 2 : 1) << ' ' << TIMING_VERSION << "\nplayers " << r.players << '\n';
    if (r.linkDelay) out << "link " << r.linkDelay << '\n';
    SettingsTable table(r.settings);
    for (auto& item : table.items)
        if (item.key != "language" && item.key != "aiChanceVersus" && item.key != "aiChanceWatch")
            out << item.key << '=' << item.value(r.settings) << '\n';
    for (const RoundLog& round : r.rounds) {
        out << "ROUND " << round.seed << ' ' << round.frames.size();
        if (round.hasBoard) {
            out << " BOARD ";
            for (int x = 0; x < juraic::W; ++x)
                for (int y = 0; y < juraic::H; ++y) out << int(round.board.f.get(x, y));
            for (int x = 0; x < juraic::W; ++x) out << int(round.board.row14[size_t(x)]);
        }
        out << '\n';
        for (size_t i = 0, column = 0; i < round.frames.size(); ++column) {
            size_t j = i;
            while (j < round.frames.size() && round.frames[j] == round.frames[i]) ++j;
            out << j - i << 'x' << (round.frames[i] & 255) << ',' << (round.frames[i] >> 8) << (column % 12 == 11 ? '\n' : ' ');
            i = j;
        }
        out << "\nEND\n";
        if (!round.result.empty()) out << "RESULT " << round.result << '\n';
        for (int seat = 0; seat < 2; ++seat) {
            const AiLog& a = round.ai[seat];
            if (a.name.empty()) continue;
            out << "AI " << seat << ' ' << a.name << ' ' << a.seed << ' ' << a.width << ' ' << a.depth << ' ' << a.queues << ' ' << a.ahead << ' ' << a.choices.size() << '\n';
            for (size_t i = 0; i < a.choices.size(); ++i) {
                const AiChoice& c = a.choices[i];
                out << c.move << ':' << c.pairs << ':' << c.id << ':' << c.late << ':' << c.cut;
                for (size_t k = 0; k < c.widths.size(); ++k) out << (k ? '.' : ':') << c.widths[k];
                out << (i % 8 == 7 ? '\n' : ' ');
            }
            out << "\nAIEND\n";
        }
        for (int seat = 0; seat < 2; ++seat) {
            const auto& points = round.chance[seat];
            if (points.empty()) continue;
            out << "CHANCE " << seat << ' ' << points.size() << '\n';
            for (size_t i = 0; i < points.size(); ++i)
                out << points[i].frame << ':' << int(std::clamp(points[i].value, 0.0f, 1.0f) * 10000.0f + 0.5f) << ':' << points[i].reads << (i % 8 == 7 ? '\n' : ' ');
            out << "\nCHANCEEND\n";
        }
    }
    out.close();
    if (out) return true;
    std::filesystem::remove(path, ignored); // (cut short - a full disk: it could not be read)
    return false;
}

// The longest round that is read: a day. (A game alone goes on for as long as its player lives; versions before 1.3 read an
// hour and no more, though a longer one was saved.)
constexpr size_t MOST_FRAMES = size_t(24) * 60 * 60 * 60;

// Read signed decimal fields directly from a replay token, including an optional leading plus.
struct Numbers {
    const char *at, *end;
    explicit Numbers(const std::string& word) : at(word.data()), end(word.data() + word.size()) {}
    template <class T> bool take(T& n) {
        if (end - at > 1 && *at == '+' && at[1] != '-') ++at;
        const auto read = std::from_chars(at, end, n);
        at = read.ptr;
        return read.ec == std::errc{};
    }
    bool skip(char sign) { return at != end && *at++ == sign; }
    bool over() const { return at == end; }
};

enum class ReplayIssue { Open, Header, Format, Old, Data };

inline bool readReplayFile(const std::filesystem::path& path, Replay& r, ReplayIssue& issue) {
    issue = ReplayIssue::Open;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string word;
    int version = 0;
    issue = ReplayIssue::Header;
    if (!(in >> word) || word != "JURAIC_FIELD_REPLAY") return false;
    issue = ReplayIssue::Data;
    if (!(in >> version >> r.timingVersion)) return false;
    if (version != 1 && version != 2) {
        issue = ReplayIssue::Format;
        return false;
    }
    if (r.timingVersion < OLDEST_VERSION) {
        if (r.timingVersion > 0) issue = ReplayIssue::Old;
        return false;
    }
    r = Replay{r.settings, 1, r.timingVersion, {}};
    r.settings.rules.setsNeeded = 1; // (a replay from before there were sets does not name them: its match was one set)
    r.settings.rules.cancel = false; // (... nor the cancel: its rounds were played without)
    r.settings.aiEx = r.settings.aiEx1 = 0;
    r.settings.aiFireLost = Settings{}.aiFireLost; // (... nor what Lv50 does in a lost round)
    for (int Settings::*told : {&Settings::aiPairs, &Settings::aiPairs1, &Settings::aiColumns, &Settings::aiColumns1, &Settings::aiRival, &Settings::aiRival1})
        r.settings.*told = 0;
    r.settings.rules.clearTopGarbage = r.timingVersion >= 15; // (before: garbage in the 13th row never cleared)
    SettingsTable table(r.settings);
    while (in >> word) {
        if (word == "players") {
            if (!(in >> r.players)) return false; // (a file cut off here)
        } else if (word == "link") {
            if (!(in >> r.linkDelay) || r.linkDelay < 1 || r.linkDelay > juraic::MAX_LINK_DELAY) return false;
        } else if (word == "ROUND") {
            RoundLog round;
            size_t frames = 0;
            if (!(in >> round.seed >> frames) || frames > MOST_FRAMES) return false;
            std::string line, boardTag, cells, extra;
            std::getline(in, line);
            std::istringstream header(line);
            if (header >> boardTag) {
                constexpr size_t visible = juraic::W * juraic::H;
                if (boardTag != "BOARD" || !(header >> cells) || cells.size() != visible + juraic::W ||
                    cells.find_first_not_of("0123456") != std::string::npos || (header >> extra)) return false;
                round.hasBoard = true;
                size_t cell = 0;
                for (int x = 0; x < juraic::W; ++x)
                    for (int y = 0; y < juraic::H; ++y)
                        round.board.f.set(x, y, juraic::Cell(cells[cell++] - '0'));
                for (int x = 0; x < juraic::W; ++x)
                    round.board.row14[size_t(x)] = juraic::Cell(cells[cell++] - '0');
            }
            while (in >> word && word != "END") {
                unsigned count = 0, b0 = 0, b1 = 0;
                const char* const end = word.data() + word.size();
                const auto runs = std::from_chars(word.data(), end, count);
                if (runs.ec != std::errc{} || runs.ptr == end || *runs.ptr != 'x' || count == 0 ||
                    count > frames - round.frames.size()) return false;
                const auto first = std::from_chars(runs.ptr + 1, end, b0);
                if (first.ec != std::errc{} || first.ptr == end || *first.ptr != ',' || b0 > 255) return false;
                const auto second = std::from_chars(first.ptr + 1, end, b1);
                if (second.ec != std::errc{} || second.ptr != end || b1 > 255) return false;
                round.frames.insert(round.frames.end(), count, uint16_t(b0 | b1 << 8));
            }
            if (word != "END" || round.frames.size() != frames) return false; // (a file cut off in the middle has no END)
            r.rounds.push_back(std::move(round));
        } else if (word == "RESULT") {
            std::string line;
            if (r.rounds.empty() || !std::getline(in, line) || in.eof()) return false; // (a file cut off in this line)
            line.erase(0, line.find_first_not_of(' '));
            line.erase(line.find_last_not_of(" \r") + 1);
            r.rounds.back().result = std::move(line);
        } else if (word == "AI") {
            int seat = -1;
            size_t choices = 0;
            AiLog a;
            if (!(in >> seat >> a.name >> a.seed >> a.width >> a.depth >> a.queues >> a.ahead >> choices) || seat < 0 || seat > 1 || r.rounds.empty()) return false;
            while (in >> word && word != "AIEND") {
                AiChoice c;
                Numbers part(word);
                if (!part.take(c.move) || !part.skip(':') || !part.take(c.pairs) || !part.skip(':') ||
                    !part.take(c.id) || !part.skip(':') ||
                    !part.take(c.late) || !part.skip(':') || !part.take(c.cut)) return false;
                while (!part.over()) {
                    int width = 0;
                    if (!part.skip(c.widths.empty() ? ':' : '.') || !part.take(width)) return false;
                    c.widths.push_back(width);
                }
                a.choices.push_back(std::move(c));
            }
            if (word != "AIEND" || a.choices.size() != choices) return false;
            r.rounds.back().ai[seat] = std::move(a);
        } else if (word == "CHANCE") {
            int seat = -1;
            size_t count = 0;
            if (!(in >> seat >> count) || seat < 0 || seat > 1 || r.rounds.empty()) return false;
            std::vector<lv50::Chance::Point> points;
            while (in >> word && word != "CHANCEEND") {
                if (points.size() >= count) return false;
                Numbers part(word);
                lv50::Chance::Point p{};
                int value = 0;
                if (!part.take(p.frame) || !part.skip(':') || !part.take(value) || !part.skip(':') ||
                    !part.take(p.reads) || !part.over() ||
                    p.reads < -1 || value < 0 || value > 10000 ||
                    p.frame < (points.empty() ? 0 : points.back().frame)) return false;
                p.value = float(value) / 10000.0f;
                points.push_back(p);
            }
            if (word != "CHANCEEND" || points.size() != count) return false;
            r.rounds.back().chance[seat] = std::move(points);
        } else {
            const size_t eq = word.find('=');
            if (eq == std::string::npos) continue;
            for (auto& item : table.items)
                if (item.key == word.substr(0, eq)) {
                    item.value(r.settings) = item.taken(atoi(word.c_str() + eq + 1));
                }
        }
    }
    table.apply(r.settings);
    // (the two kinds: a match of two machines has two players and names the delay it was played with - without
    //  it the buttons would be played as a match of one machine, which is another game; any other replay names none)
    if (version == 2 ? r.players != 2 || r.linkDelay < 1 : r.linkDelay != 0) return false;
    return (r.players == 1 || r.players == 2) && !r.rounds.empty();
}

inline bool loadReplay(const std::filesystem::path& path, Replay& r) {
    ReplayIssue issue;
    return readReplayFile(path, r, issue);
}

} // namespace play
