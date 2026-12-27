#pragma once
// ネットの無い仮の評価器。木と対局器の間違いを洗うための物で、強さは求めない。
// 使う欄：col の a1p・a2p、side の fatal・total・r1p・r2p・r2q・h3、move の made・sent・left・dead・h3・p1p・p2p・allClear。
//
// 値：1/(1+e^(−z))。z は「自分の欄 − 相手の欄」だけで出来ているので、両席から同じ物が見えていれば、2つの値の和は1。
#include "net/types.h"
#include <algorithm>
#include <cmath>

namespace juraic::net {

static_assert(col::a1p2 == col::a1p1 + 2 && col::a2p4 == col::a2p1 + 6);

class DummyEvaluator : public Evaluator {
public:
    enum class Policy { Uniform, Simple };
    explicit DummyEvaluator(Policy policy = Policy::Simple) : policy(policy) {}

    void eval(const Feat* in, int n, Eval* out) override {
        for (int i = 0; i < n; ++i) one(in[i], out[i]);
    }
    const char* name() const override { return policy == Policy::Simple ? "dummy-simple-2" : "dummy-uniform-2"; }

private:
    static float gar(int8_t raw) { return float(raw) / 11.0f; } // log2(1+個)
    static float pts(int8_t raw) { return float(raw) / 9.0f; }  // log2(1+点/40)

    // 1席の良さ：連鎖の見込み ＋ 撃てる量 − 向かって来る量 − 3列目の高さ − 確定した窒息。
    static float good(const Feat& f, int k) {
        const int8_t* s = f.side[k];
        float grow = 0;
        for (int x = 0; x < W; ++x)
            for (int c = 0; c < 4; ++c)
                grow = std::max({grow, pts(f.col[k][x][col::a1p1 + 2 * c]), 0.9f * pts(f.col[k][x][col::a2p1 + 2 * c])});
        const float fire = std::max(pts(s[side::r1p]), 0.9f * pts(s[side::r2p])), coming = gar(s[side::total]);
        const float h = float(s[side::h3]) * 12.0f / 64.0f;
        return 0.30f * grow + 0.15f * fire + 0.10f * gar(s[side::r2q]) - 0.55f * coming - (h > 6.0f ? 0.25f * (h - 6.0f) : 0.0f) - (s[side::fatal] ? 2.0f : 0.0f);
    }
    void one(const Feat& f, Eval& e) const {
        e.value = 1.0f / (1.0f + std::exp(-(good(f, 0) - good(f, 1))));
        for (int id = 0; id < PLACEMENTS; ++id) {
            const int8_t* m = f.move[id];
            float x = 0;
            if (policy == Policy::Simple && (f.legal >> id & 1)) {
                const float h = float(m[mv::h3]) * 12.0f / 64.0f;
                x = 0.25f * gar(m[mv::made]) + 0.25f * gar(m[mv::sent]) - 0.35f * gar(m[mv::left]) + 0.20f * std::max(pts(m[mv::p1p]), pts(m[mv::p2p])) -
                    (h > 7.0f ? 0.3f * (h - 7.0f) : 0.0f) + (m[mv::allClear] ? 1.0f : 0.0f) - (m[mv::dead] ? 4.0f : 0.0f);
            }
            e.logit[id] = x;
        }
    }
    Policy policy;
};

} // namespace juraic::net
