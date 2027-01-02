#include "../play/realgame_drive.h"
#include <iostream>
#include <string_view>
using namespace juraic;
using namespace play::realgame;

struct Fixed final : ai::PlacementAgent {
    std::promise<void> release;
    int choose(const ai::Observation&, Pair, unsigned) override {
        if (!choosingAgain) release.get_future().wait();
        return placementId({2, UP});
    }
    bool again(const ai::Observation&) override { return true; }
};

template<class O> bool doubts(const O& o) {
    if constexpr (requires { o.unsure13[1]; o.unsure14[1]; }) return o.unsure13[1] == 1 && o.unsure14[1] == 8;
    return false;
}

int hidden() {
    int wrong = 0, total = 0;
    const Timing t = recordedRules(DEFAULT_TIMING);
    for (int mask = 0; mask < 32; ++mask) {
        GameField base;
        for (int x = 0; x < W; ++x) {
            const int h = x == 2 ? 10 : x == 1 || x == 3 ? 12 : 9 + ((mask >> x) & 1);
            for (int y = 0; y < h; ++y) base.f.set(x, y, GARBAGE);
        }
        if (mask & 4) base.row14[0] = GARBAGE;
        for (int id = 0; id < PLACEMENTS; ++id) {
            if (!(legalPlacements(base) >> id & 1)) continue;
            ai::InputPlanner plan;
            plan.tapHold = 2;
            plan.waitQuickLock = plan.spareFrame = true;
            plan.unsure13 = plan.unsure14 = 10;
            ai::InputPath path;
            if (!plan.planSure(base, spawnPair(t), placement(id), t, 100, path)) continue;
            for (int bits = 0; bits < 16; ++bits) {
                GameField g = base;
                if (bits & 1) g.f.set(1, 12, GARBAGE);
                if (bits & 2) g.f.set(3, 12, GARBAGE);
                if (bits & 4) g.row14[1] = GARBAGE;
                if (bits & 8) g.row14[3] = GARBAGE;
                if (!(legalPlacements(g) >> id & 1)) continue;
                auto p = spawnPair(t);
                for (auto b : path.buttons) if (!p.locked) stepPair(p, g, b, t);
                for (int i = 0; i < 120 && !p.locked; ++i) stepPair(p, g, BTN_DOWN, t);
                ++total;
                wrong += !p.locked || placementId(p.placement()) != id;
            }
        }
    }
    std::cout << "hidden " << wrong << "/" << total << std::endl;
    return wrong;
}

int main(int argc, char** argv) {
    Fixed a;
    Driver::prepare(&a);
    a.fastestWays = a.fastestWaits = true;
    a.thinking = ai::Thinking::Thread;
    a.ahead = 6;
    a.againLate = 4;
    a.startRound(0, 1);
    ai::Observation o;
    o.timing = recordedRules(DEFAULT_TIMING);
    o.tsumo.pairs = {{1, 2}, {2, 3}};
    auto& p = o.player[0];
    p.phase = Phase::Next;
    for (int i = 6; i; --i) {
        p.wait = i;
        if (i == 5) {
            o.tsumo.pairs.push_back({3, 4});
            a.release.set_value();
        }
        if (i == 1) a.seenAfter = 5;
        a.frame(o);
        ++o.frame;
    }
    Follower follow;
    follow.model[1].known = true;
    follow.model[1].unsure = 1;
    follow.model[1].unsure14 = 8;
    follow.observeAt(0, o.rules, p, 7, o);
    std::cout << "prepared " << a.ways().pictureReady << " missing " << a.ways().pictureMissed
              << " seenAfter " << a.ways().routePolicy().seenAfter << " opponent " << doubts(o) << std::endl;
    const bool missed = !a.ways().pictureReady || a.ways().pictureMissed || !doubts(o);
    if (argc == 2 && std::string_view(argv[1]) == "--prepare") return missed;
    return hidden() || missed;
}
