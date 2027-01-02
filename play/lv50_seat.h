#pragma once
#include "lv50.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace juraic::ai { struct Agent; struct Observation; }
namespace play::realgame {
struct PrimarySample14;


inline lv50::Chance seatChance14; // 実機モードの席の勝率

// 控え（Lv39Ex）に替わる合図：規則が合わない（8）、考える糸が止まった（64）、答えが来ない組が続いた（128）。ほかは記録に残すだけで、Lv50 が打ち続ける。
inline constexpr uint32_t SEAT_LEAVE14 = 8 | 64 | 128;

struct RealSeat14 {
    int netLevel = 50;
    bool farWeight = false;
    // 記録の行を作る側が、各組の差分を取るための累計。
    uint64_t fastestOff = 0, fixed = 0, feedUs = 0, frameUs = 0;
    uint32_t signals = 0;
    bool extraReads = false;
    virtual ~RealSeat14() = default;
    virtual void begin(int me, bool cancel) = 0;
    virtual void settle() = 0;
    virtual void feed(const PrimarySample14& sample) = 0;
    virtual uint32_t fallback() const = 0;
    virtual bool farFallback() const { return false; }
    virtual bool usingFar() const { return false; } // 先の組を全部見る重みで打っている
    virtual int64_t farFallbackPairs() const { return 0; }
    // 局の準備で時計が止まっている間：読み続けさせる（標本が来ないので、席の frame は呼ばれない）。
    virtual void waiting() {}
    virtual void suspend() = 0;
    virtual void rows(uint64_t sessionRound, std::string& out) = 0;
    // 次の局へ訳を残さないために消す。まだ書いていない行がある席は、その行の値を控える。
    virtual void clearSignals() { signals = 0; }
};

// 控え（Lv39Ex）の道の、何も押さないフレームを埋める時の、見終えた道と数。
struct SpareFill14 {
    std::vector<uint8_t> done;
    int pair = -1, step = 0;
    int64_t ways = 0, frames = 0; // 埋めた道、埋めたフレーム
    int64_t downs = 0;            // 埋め切れず、同じ手の全部下の道に替えた道
    int64_t left = 0;             // 埋められずに、何も押さなかったフレーム
    int64_t waiting = 0;          // 道がまだ無く（答え待ち）、何も押さなかったフレーム
    int64_t maxMicros = 0;        // 1回の埋め方に掛かった時間の最大
    int64_t limitMicros = 0;      // 1回の埋め方の時間の上限（0：無し）
    int64_t cut = 0;              // 上限で打ち切った道
};
// 控えが返したボタン buttons を、送るボタンに直す。道は、固定と確かめのフレーム・置き先・向きが同じ物に替える。
// それで何も押さないフレームが残る時だけ、同じ置き先・向きへ全部下を押して届く道に替える（固定のフレームは変わる）。
uint8_t fillSpareFrame14(juraic::ai::Agent& agent, const juraic::ai::Observation& o, uint8_t buttons, SpareFill14& state);

// 実機モードで Lv50 の席が打つ条件：Lv50 を選んでいて、キャンセルあり。
inline bool netSeatEligible14(int level, bool cancel) { return (level == 50 || level == 51) && cancel; }

// 画面に出す訳。画面認識の間は、席の訳の上に重ねる。
inline std::string seatReasonShown14(bool pictures, const std::string& reason) {
    return pictures ? std::string("画面認識へ交代") : reason;
}

// Lv51 can load its extra weights when future pairs become visible during play.
std::unique_ptr<juraic::ai::Agent> makeNetSeat14(std::string& reason, int level = 50, bool listed = false);
// 実機モードと同じ形の1局を、窓を出さずに実時間で打つ（lv50::prepare の後）。0：合格、1：不合格、2：報告を書けない、3：確かめられなかった。
int checkNetSeat(const std::filesystem::path& file);
std::string netSeatSettings14(int level);
// 0：合格、1：不合格、2：報告を書けない、3：返しの局を確かめられなかった（合格ではない）。
int checkNetRounds(const std::filesystem::path& settings, const std::filesystem::path& report);
} // namespace play::realgame
