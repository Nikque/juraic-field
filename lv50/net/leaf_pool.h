#pragma once
// 木が、葉の「特徴づくり＋推論」を評価器の側のスレッドに任せる口。評価器がこれも継いでいれば、木は使う（net/search_impl.h）。
#include "net/types.h"

namespace juraic::net {

struct LeafPool {
    virtual ~LeafPool() = default;
    // i = 0…n−1 について、make(ctx, i) で feats[i] を作ってから out[i] に評価する。順も並びも問わない。全部終わるまで戻らない。
    // make と評価が投げた例外は、全部終わった後に呼んだ側へ投げ直す。
    virtual void evalMade(int n, void (*make)(void*, int), void* ctx, const Feat* feats, Eval* out) = 0;
};

} // namespace juraic::net
