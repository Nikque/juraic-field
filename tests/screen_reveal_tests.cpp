#include "../play/realgame_follow.h"
#include <iostream>
using namespace juraic;
using namespace play::realgame;
bool check(Follower& f) {
    GameField a, b;
    for (int y = 0; y < 12; ++y) {
        a.f.set(4, y, y >= 9 ? 1 : GARBAGE);
        a.f.set(5, y, GARBAGE);
    }
    b = a;
    a.f.set(4, 12, 2);
    a.row14[4] = 3;
    b.f.set(5, 12, 2);
    b.row14[5] = 3;
    for (int y = 0; y < 9; ++y) a.f.set(3, y, GARBAGE), b.f.set(3, y, GARBAGE);
    PlayerCore c;
    c.field = a;
    place(c.field, {3, UP}, {1, 4});
    TurnResult result;
    Incoming other;
    resolveChain(c, other, f.rules, f.tracker.timing, 500, result);
    if (!result.chains) return false;
    GameField read = Follower::shown(c.field);
    auto& m = f.model[1];
    m.unsure = m.unsure14 = 48;
    m.hiddenBases = {a, b};
    f.narrowHidden(1, read, Pair{1, 4}, 500);
    std::cout << int(m.unsure) << " " << int(m.unsure14) << " " << int(m.core.field.row14[4]) << std::endl;
    return !m.unsure && !m.unsure14 && m.core.field.row14[4] == 3;
}
int main() {
    Follower f;
    if (!check(f)) return 1;
    ai::Observation o;
    o.unsure13[0] = o.unsure14[1] = 48;
    Round round;
    round.start(Rules{}, 141, 2, DEFAULT_TIMING);
    ai::observe(round, 0, o);
    std::cout << "exact " << int(o.unsure13[0]) << " " << int(o.unsure14[1]) << std::endl;
    return o.unsure13[0] || o.unsure14[1];
}
