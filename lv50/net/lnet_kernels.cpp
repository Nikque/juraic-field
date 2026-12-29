// 網の計算の本体だけの翻訳単位（LV50_KERNELS_APART の時）。命令ごとの本体は手で書いてあるので、いつもの速さ優先の組み立てにする。
// Windows の PGO の数えには入れない（CMakeLists.txt。訳は net/lnet.h の engineOf の所）。
#define LV50_KERNELS_HERE
#include "net/lnet.h"
