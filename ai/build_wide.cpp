// The value of a field of the beam search (plainValue of ai/build.h) made with the AVX-512 instructions for registers of 16
// bytes. ai/build.h calls it where the processor has them (wideProcessor).
//
// The whole of ai/build.h is taken in once more under another name: a function made here under the name it has elsewhere
// could be the one the linker keeps for the whole program, which must run without these instructions. For the same reason
// no function of the library may be left here outside our own, and nothing here may run as the program starts
// (tests/wide_names.cmake looks for both).
#if !defined(JURAIC_FORCE_PORTABLE) && (defined(_M_X64) || defined(__SSE4_1__)) // (as JURAIC_SSE of core/field_bits.h)
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <bitset>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <istream>
#include <iterator>
#include <memory>
#include <mutex>
#include <ostream>
#include <sstream>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#else
#include <cpuid.h>
// (the library above stays as it is for every processor)
#pragma GCC push_options
#ifdef JURAIC_WIDE2
#pragma GCC target("avx2,bmi,bmi2,lzcnt,popcnt")
#else
#pragma GCC target("avx2,bmi,bmi2,lzcnt,popcnt,avx512f,avx512cd,avx512bw,avx512dq,avx512vl,avx512bitalg")
#endif
#endif
// (what a program counts is counted on the plain way, ai/build.h)
#undef JURAIC_BUILD_WIDE
#undef JURAIC_DECISION_METRICS
#undef JURAIC_COUNT_COMPONENTS
#undef JURAIC_LV38_PART_AUDIT
#define JURAIC_WIDE 1
#ifdef JURAIC_WIDE2
#define juraic juraic_wide2
#else
#define JURAIC_BITALG 1
#define juraic juraic_wide
#endif
#include "build.h"

namespace juraic::ai {
int wideValue(void* scratch, const void* field, const void* rules, const void* timing, const void* params, int* mainPoints,
              void* mainTrigger, bool building, void* cuts, void* floor, bool mainOnly, int* lightValue) {
    BuildTrials& room = *static_cast<BuildTrials*>(scratch);
    const GameField& g = *static_cast<const GameField*>(field);
    const Rules& r = *static_cast<const Rules*>(rules);
    const Timing& t = *static_cast<const Timing*>(timing);
    const Params& p = *static_cast<const Params*>(params);
    KeyPlan* const trigger = static_cast<KeyPlan*>(mainTrigger);
    BuildCuts* const cut = static_cast<BuildCuts*>(cuts);
    BuildFloor* const least = static_cast<BuildFloor*>(floor);
    return mainOnly ? plainValue<true>(room, g, r, t, p, mainPoints, trigger, building, cut, least, lightValue)
                    : plainValue<false>(room, g, r, t, p, mainPoints, trigger, building, cut, least, lightValue);
}
} // namespace juraic::ai
#ifndef _MSC_VER
#pragma GCC pop_options
#endif
#endif
