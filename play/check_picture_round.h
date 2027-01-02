#pragma once
#include "../ai/agents.h"
#include "../ai/route_table.h"
#include "realgame_drive.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace play {

// The AI that plays the real game from its pictures (realgame::Driver::prepare), alone on its field for `moves` pairs
// at each level from 36 up, with and without the cancels (Ex): the code of that way and the tables beside the game
// (the picture Ex's own), for a PGO training (tools/native_training.py). No limit of time and one thread, so the same
// buttons every time: each round's placements, buttons and frames are written to `report` as one sum, with the way the
// fields were valued (JURAIC_BOARDS) and the lookups of the tables at the end (JURAIC_ROUTE_COUNT).
inline int checkPictureRounds(const std::filesystem::path& report, int moves = 40) {
    using namespace juraic;
    std::ofstream out(report);
    if (!out) return 2;
    ai::route::countFromEnvironment();
    for (int level = 36; level <= ai::LAST_LEVEL; ++level) {
        for (int ex = 0; ex <= 1; ++ex) {
            std::string name = "lv" + std::to_string(level) + (ex ? "ex" : "");
            // (an Ex with no agent of its own: the level with the soonest ways and the cancels, as the screen sets it)
            const bool screenEx = ex && !ai::namedEx(name);
            if (screenEx) name.resize(name.size() - 2);
            Rules rules = realGameRules();
            rules.cancel = ex != 0;
            const uint64_t seed = 961000 + uint64_t(10 * level + ex);
            Round round;
            round.start(rules, seed, 1);
            ai::Params p = ai::agentParams(name, {});
            p.thinkBudget = 0, p.thinkAhead = 0, p.searchThreads = 1;
            auto engine = ai::makeConfiguredAgent(name, p);
            auto* driver = dynamic_cast<ai::PlacementAgent*>(engine.get());
            if (!driver) return 2;
            driver->thinking = ai::Thinking::AtOnce;
            if (screenEx) driver->fastestWays = true;
            realgame::Driver::prepare(engine.get());
            engine->startRound(0, seed);
            auto& player = round.player[0];
            ai::Observation o;
            uint64_t sum = 0, locks = 0;
            while (round.frame < 60000 && round.state == RoundState::Playing && player.moves < moves && !player.field.dead()) {
                ai::observe(round, 0, o);
                const uint8_t buttons[2]{engine->frame(o), 0};
                sum = sum * 0x9E3779B97F4A7C15ull + buttons[0];
                PlayerEvents events[2];
                round.step(buttons, events);
                if (events[0].locked) sum = sum * 0x9E3779B97F4A7C15ull + uint64_t(placementId(player.pair.placement())), ++locks;
            }
            out << "Lv" << level << (ex ? "Ex" : "") << " pictures: " << locks << " placed in " << round.frame << " frames, sum " << sum << '\n';
        }
    }
    out << ai::boardsLine() << ai::route::countLine();
    return out.good() ? 0 : 2;
}

} // namespace play
