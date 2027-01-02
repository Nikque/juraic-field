#pragma once
// View（席から見える物）から、ネットの入力 Feat を作るただ1つの関数。学習・探索・対戦・実機が同じ物を呼ぶ。
// 欄の意味と数の表し方は net/types.h。中身は net/feat_impl.h に書く。
#include "net/types.h"
#include "net/world.h"

namespace juraic::net {

namespace feat {
class PartShare;
}
// share：何本かで1つの木を読む間の、全員で共有する覚え（空：スレッドごとの覚えだけ）。答えは変わらない。
void makeFeat(const View& v, Feat& out, feat::PartShare* share = nullptr);

} // namespace juraic::net

#include "net/feat_impl.h"
