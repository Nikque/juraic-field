#include "../play/realgame_drive.h"
#include <iostream>
#include <stdexcept>

using namespace juraic;
using namespace play::realgame;

namespace {
struct Delayed : ai::X3Pace {
    std::promise<void> release;
    std::atomic<int> third{0};
    Delayed() : X3Pace(ai::Params{}) {
        p.thinkBudget = 0;
        ahead = 6;
        thinking = ai::Thinking::Free;
    }
    ~Delayed() override { finish(); }
    int decide(const ai::Observation& o, unsigned) override {
        beginChoice(o, choosingAgain);
        if (!choosingAgain) {
            release.get_future().wait();
        } else if (o.mine().known(2)) {
            ++third;
        }
        return placementId({2, UP});
    }
};

int delayed(bool retry, int delay) {
    auto agent = std::make_unique<Delayed>();
    auto& a = *agent;
    Driver::prepare(&a);
    if (!retry) a.retryInAir = false;
    a.startRound(0, 1);
    ai::Observation o;
    auto& player = o.player[0];
    player.phase = Phase::Next;
    o.tsumo.pairs = {{1, 2}, {3, 4}};
    for (int f = 0; f < 6; ++f) {
        o.frame = f;
        player.wait = 6 - f;
        if (f == delay) o.tsumo.pairs.push_back({2, 3});
        a.frame(o);
    }
    player.phase = Phase::Control;
    player.nextPair = 1;
    player.pair = spawnPair(o.timing);
    player.colors = {1, 2};
    if (delay == 6) o.tsumo.pairs.push_back({2, 3});
    o.frame = 6;
    a.release.set_value();
    const auto start = std::chrono::steady_clock::now();
    for (int f = 6; f < 18 && !player.pair.locked; ++f) {
        std::this_thread::sleep_until(start + std::chrono::microseconds((f - 6) * 1000000 / 60));
        o.frame = f;
        if (f == 7 && delay == 7) o.tsumo.pairs.push_back({2, 3});
        const auto b = a.frame(o);
        stepPair(player.pair, player.field, b, o.timing);
        if (!a.againLog.empty()) return a.third == 1 && a.againLog.back() >= 0;
    }
    if (a.targetPlacement() < 0) throw std::runtime_error("first choice missing");
    return 0;
}
}

int main() {
    for (int height : {11, 12}) {
        Reading r;
        for (auto& side : r.side) {
            for (auto& column : side.point)
                for (int k = 0; k < POINTS; ++k) column[k] = pointHeight(k) > 12 ? HIDDEN : juraic::EMPTY;
            side.next[0] = {2, 3};
            side.next[1] = {4, 2};
            side.nextRead[0] = side.nextRead[1] = true;
        }
        for (int k = 0; k < 2 * height; ++k) r.side[1].point[0][k] = 1 + k / 2 % 2;
        Follower f;
        for (int i = 0; i < 5; ++i) f.step(r, 100 + i);
        r.side[1].point[SPAWN_X][23] = 3;
        f.step(r, 105);
        const int mask = height == 12 ? 1 : 0;
        if (!f.tracker.spawned[1] || f.model[1].unsure != mask || f.model[1].unsure14 != mask)
            throw std::runtime_error("first picture at height " + std::to_string(height));
    }
    for (bool retry : {false, true}) {
        int received = 0;
        for (int delay = 1; delay <= 7; ++delay) received += delayed(retry, delay);
        std::cout << "retry " << retry << " received " << received << "/7" << std::endl;
        if (received != (retry ? 7 : 2)) return 1;
    }
    for (int a = 0; a < 64; ++a)
        for (int b = 0; b < 64; ++b) {
            GameField g;
            for (int x = 0; x < W; ++x) {
                if (a >> x & 1) g.f.set(x, 12, GARBAGE);
                if (b >> x & 1) g.row14[x] = GARBAGE;
            }
            uint8_t lo = 0, hi = 0;
            Follower::hiddenDifferences({}, g, lo, hi);
            if (lo != a || hi != b) return 1;
        }
    std::cout << "4096 hidden row masks OK" << std::endl;
}
