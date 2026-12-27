#pragma once
// View（席から見える物）から、ネットの入力 Feat を作るただ1つの関数。学習・探索・対戦・実機が同じ物を呼ぶ。
// 欄の意味と数の表し方は net/types.h。中身は net/feat_impl.h に書く。
#include "net/types.h"
#include "net/world.h"

namespace juraic::net {

void makeFeat(const View& v, Feat& out);

} // namespace juraic::net

#include "net/feat_impl.h"
