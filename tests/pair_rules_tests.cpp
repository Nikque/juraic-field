#include "../game/control.h"
#include <cstdio>

using namespace juraic;

int main() {
    int errors = 0;
    const Timing t = recordedRules({});
    auto check = [&](int rule, bool ok) {
        if (!ok) ++errors, std::printf("rule %d failed\n", rule);
    };
    GameField g;
    g.row14[2] = Cell(1);
    PairControl a;
    a.y = 12, a.dir = RIGHT, a.gain = 41;
    PairControl p = a;
    auto step = [&](int b = 0) { return stepPair(p, g, uint8_t(b), t); };
    check(1, step(BTN_CCW | BTN_DOWN).rotated && p.dir == UP);
    for (int i = 2; i <= 7; ++i) step(BTN_DOWN);
    check(1, p.y == 12 && p.gain == 41 && p.upper && !p.locked && !p.groundFrames && !p.landings);
    step(BTN_DOWN);
    check(1, p.y == 11 && !p.upper && p.gain == 41);
    p = a, p.upper = false;
    step(BTN_CCW);
    for (int i = 2; i <= 8; ++i) step(BTN_DOWN);
    check(1, p.y == 10 && p.upper && p.gain == 41);
    addGarbage(g, 2, 12);
    p = a;
    check(1, !step(BTN_CCW).rotated && p.dir == RIGHT);
    g = {}, g.row14[2] = Cell(1);
    addGarbage(g, 3, 12);
    p = a;
    step(BTN_CCW);
    check(2, step(BTN_CW).rotated && p.y == 11 && p.gain == 51);
    for (int i = 2; i <= 7; ++i) step();
    check(2, p.y == 11);
    step();
    check(2, p.y == 12 && p.gain == 121);
    p = a;
    step(BTN_CCW);
    check(2, step(BTN_CW | BTN_LEFT).moved && p.y == 11 && p.x == 1);
    for (int i = 2; i <= 8; ++i) step();
    check(2, p.y == 11);
    p = a;
    check(3, !step(BTN_CCW | BTN_RIGHT).moved && p.dir == UP);
    step();
    check(3, step(BTN_RIGHT).moved && p.y == 12 && p.gain == 41);
    g.row14[1] = Cell(1);
    p = a;
    check(3, step(BTN_CCW | BTN_LEFT).moved && p.x == 1 && p.dir == UP);
    p = a;
    step(BTN_CCW);
    check(3, !step(BTN_LEFT).moved);
    g = {}, g.row14[2] = Cell(1);
    addGarbage(g, 1, 12), addGarbage(g, 3, 13);
    p = a, p.dir = LEFT;
    step(BTN_CW);
    auto kick = step(BTN_CCW);
    check(2, kick.rotated && !kick.kicked && p.y == 11);
    p = a, p.dir = LEFT;
    step(BTN_CW);
    step();
    kick = step(BTN_CW | BTN_LEFT);
    check(3, kick.kicked && !kick.moved && p.y == 12 && p.x == 1);
    p = a, p.dir = LEFT;
    step(BTN_CW);
    for (int i = 2; i <= 7; ++i) step();
    check(2, step(BTN_CCW).rotated && p.y == 11 && p.gain == 51);
    p = a, p.dir = LEFT;
    check(1, !stepPair(p, g, BTN_CW, DEFAULT_TIMING).rotated);
    g = {}, g.row14[2] = Cell(1);
    p = a, p.x = 0, p.dir = UP;
    check(4, step(BTN_CCW).kicked);
    for (int i = 2; i <= 7; ++i) step();
    check(4, step(BTN_RIGHT).moved && p.x == 2 && p.y == 11 && p.gain == 121);
    addGarbage(g, 1, 12);
    p = a, p.x = 0, p.dir = UP;
    step(BTN_CCW);
    for (int i = 2; i <= 7; ++i) step();
    check(4, step(BTN_RIGHT).moved && p.y == 12);
    p = a, p.x = 1, p.dir = UP;
    check(4, !step(BTN_RIGHT).moved);
    g = {}, g.row14[4] = g.row14[1] = Cell(1);
    addGarbage(g, 3, 12), addGarbage(g, 5, 13);
    p = a, p.x = 4, p.dir = LEFT;
    step(BTN_CW);
    step();
    check(3, step(BTN_CW | BTN_LEFT).kicked && p.x == 3);
    step();
    check(4, step(BTN_LEFT).moved && p.x == 2);
    for (int i = 4; i <= 7; ++i) step();
    check(4, step(BTN_LEFT).moved && p.x == 1 && p.y == 11);
    g = {};
    check(5, addGarbage(g, 2, 14) == 13 && !g.row14[2]);
    g = {};
    addGarbage(g, 2, 4);
    a = {}, a.y = 4, a.dir = RIGHT, a.gain = 31;
    p = a;
    check(6, step(BTN_CW | BTN_DOWN).kicked);
    for (int i = 2; i <= 7; ++i) step(BTN_DOWN);
    check(6, p.upper && p.gain == 31 && !p.locked);
    step(BTN_DOWN);
    check(6, !p.upper && p.gain == 31);
    p = a, p.upper = false, p.grounded = true, p.groundFrames = 3;
    step(BTN_CW);
    step(BTN_CCW);
    check(6, p.gain == 71 && !p.upper);
    p = a, p.upper = false, p.grounded = true, p.gain = 122, p.groundFrames = 2;
    step(BTN_CW);
    for (int i = 2; i <= 7; ++i) step(BTN_DOWN);
    check(6, p.gain == 127 && !p.locked && !p.upper);
    step(BTN_DOWN);
    check(6, p.locked && p.landings == 1);
    p = a, p.y = 5, p.landings = 8;
    step(BTN_CW | BTN_LEFT);
    check(7, p.landings == 9 && p.x == 2 && p.locking);
    for (int i = 2; i <= 7; ++i) step(i % 2 ? BTN_RIGHT : BTN_CCW);
    check(7, !p.locked && p.dir == DOWN && p.x == 2);
    check(7, step().locked);
    p = a, p.upper = false, p.grounded = true, p.gain = 117;
    step();
    check(7, !p.landings);
    step();
    step();
    check(7, p.landings == 1);
    p = a, p.upper = false, p.grounded = true, p.gain = 120;
    step(BTN_CW);
    for (int i = 2; i <= 10; ++i) step();
    check(7, p.landings == 1);
    p = a, p.y = 5, p.upper = false, p.gain = 120;
    step(BTN_CW);
    check(7, p.landings == 1 && p.full);
    step(BTN_CCW);
    check(7, !p.full && p.upper);
    step(BTN_DOWN);
    check(7, p.grounded && p.gain == 9);
    for (int i = 0; i < 11; ++i) step();
    check(7, p.landings == 1);
    step();
    check(7, p.landings == 2);
    g = {};
    addGarbage(g, 1, 13), addGarbage(g, 3, 13);
    p = {}, p.y = 5;
    for (int i = 0; i < 7; ++i) {
        p.dir = UP, p.y = 5, p.quickWindow = 2, p.quickLock = p.held = 0;
        check(8, step(BTN_CW).quickTurned && p.y == 6);
    }
    p.dir = UP, p.y = 5, p.quickWindow = 2, p.quickLock = p.held = 0, p.gain = 80, p.upper = true;
    auto q = p;
    check(8, step(BTN_CW).quickTurned && p.y == 5 && p.gain == 58 && !p.landings);
    p = q;
    check(8, step(BTN_CW | BTN_DOWN).quickTurned && p.y == 5 && !p.upper && p.gain == 48);
    p = q;
    addGarbage(g, 2, 5);
    check(8, step(BTN_CW).quickTurned && p.y == 6 && p.landings == 1);
    // With no previous buttons, pressing both turns is a no-op through the general path.
    for (auto clock : {DEFAULT_TIMING, t}) {
        for (int y : {0, 1, 5, 6, 12}) {
            for (int gain = 0; gain < HALF_STEP; ++gain) {
                for (int down : {0, int(BTN_DOWN)}) {
                    PairControl slow;
                    slow.y = int8_t(y), slow.gain = int16_t(gain), slow.upper = gain % 2 != 0;
                    slow.turnWait = gain % 7;
                    auto fast = slow;
                    auto a1 = stepPair(fast, g, uint8_t(down), clock);
                    auto a2 = stepPair(slow, g, uint8_t(down | BTN_CW | BTN_CCW), clock);
                    slow.held = fast.held;
                    check(6, fast == slow && a1.dropBonus == a2.dropBonus && a1.landed == a2.landed);
                }
            }
        }
    }
    return errors;
}
