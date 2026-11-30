#pragma once
#include "gaze.h"
#include <algorithm>
#include <array>
#include <tuple>

namespace juraic::ai {

struct ShortClearRead {
    struct Candidate {
        int id = -1, surplus = 0;
        int64_t score = 0;
        int order = 0;
    };
    std::array<Candidate, PLACEMENTS> roots{};
    unsigned legal = 0;
    int arriving = 0, order = 0;
    bool answered = false;

    bool hasCandidate() const { return order > 0; }
    bool open() const { return arriving > 0 && arriving < 30; }

    void consider(const Plan& plan, int cost, int surplus, int64_t score) {
        const int id = plan.id[0];
        if (cost || plan.fireDepth != 1 || plan.chains < 1 || plan.chains > 4 || !(legal >> id & 1u)) return;
        auto& root = roots[id];
        if (root.id < 0 || std::tie(surplus, score) > std::tie(root.surplus, root.score))
            root = {id, surplus, score, order++};
    }

    void plans(const Observation& o, unsigned allowed, const PlanSet& mine, const PlanSet& theirs) {
        legal = mine.firstInAir() ? allowed & mine.firstReach : allowed;
        arriving = theirs.arrivingAfterChain >= 0 ? theirs.arrivingAfterChain : o.self().incoming.total();
        if (!open()) return;
        const bool chain = theirs.arrivingAfterChain >= 0 || chainRunning(o, 1 - o.me);
        for (const auto* list : {&mine.plans, &mine.tactical})
            for (const Plan& plan : *list)
                if (!chain || plan.finalOffsetLoss >= 0)
                    consider(plan, plan.finalOffsetLoss >= 0 ? plan.finalOffsetLoss : plan.fallen, plan.sent, plan.value);
    }

    void scored(const Plan& plan, int cost, int surplus, int64_t score) {
        if (!answered) {
            roots = {};
            order = 0;
            answered = true;
        }
        consider(plan, cost, surplus, score);
    }

    template<class Reach>
    int reachable(Reach reach) const {
        const auto rank = [](const Candidate& c) { return std::tuple(c.id >= 0, c.surplus, c.score, -c.order); };
        auto ranked = roots;
        std::sort(ranked.begin(), ranked.end(), [&](const Candidate& a, const Candidate& b) { return rank(a) > rank(b); });
        for (const auto& root : ranked) {
            if (root.id < 0) break;
            if (reach(root.id)) return root.id;
        }
        return -1;
    }
};

} // namespace juraic::ai
