#include "../play/realgame_drive.h"
#include <iostream>
using namespace juraic;
using namespace play::realgame;

struct Delay final : ai::X3Pace {
    using X3Pace::X3Pace;
    using X3Pace::remember;
    using X3Pace::sight;
    int decide(const ai::Observation&, unsigned) override { return 0; }
};

template<class O> bool uncertain(const O& o) {
    if constexpr (requires { o.lockTimeUnknown[1]; }) return o.lockTimeUnknown[1];
    return false;
}

int main() {
    Follower f;
    f.tracker.frame = 100;
    auto& side = f.tracker.side[1];
    side.pairs = 1;
    side.inHand = side.clear = side.lastSeen.seen = true;
    side.changedAt = 99;
    side.lastSeen.at.x = 1;
    side.lastSeen.at.y = 0;
    side.lastSeen.at.dir = UP;
    side.lastSeen.at.upper = false;
    ai::Observation o;
    f.observeAt(0, Rules{}, Player{}, 100, o);
    o.frame = 100;
    o.overdue[1] = 3;
    o.unsure14[1] = 8;
    ai::Params params;
    params.seeLate = 1;
    Delay agent(params);
    agent.remember(o);
    const bool lying = uncertain(o);
    side.lastSeen.at.y = 10;
    side.pairs = 2;
    f.tracker.frame = 101;
    f.observeAt(0, Rules{}, Player{}, 101, o);
    o.frame = 101;
    agent.remember(o);
    const auto& view = agent.sight(o);
    std::cout << lying << " " << uncertain(o) << " " << uncertain(view) << " " << view.overdue[1] << std::endl;
    return !lying || uncertain(o) || !uncertain(view) || view.overdue[1] != 3 || view.unsure14[1] != 8;
}
