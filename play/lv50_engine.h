#pragma once
// Lv50 の本体を読み込む部分。lv50_engine.cpp（アプリの中の対戦）と lv50_seat.cpp（実機モード）だけが使う。
#include "../ai/agents.h"
#include "lv50.h"
#include "lv50_lend.h"
#include "net/net_agent.h"
#include <algorithm>
#include <charconv>
#include <stdexcept>

// 道の表は、重みの隣の ways.bin を開く（waysReady が、開けるまで呼ぶ）。
namespace juraic::net::seat {
inline std::filesystem::path tableFolder;
inline bool loadWays(const char*, std::string& error) {
    if (tableFolder.empty()) return error = "道の表の置き場が未指定です", false;
    return net::loadWays(tableFolder, error);
}
} // namespace juraic::net::seat
#include "real/net_seat.h"

namespace play::lv50 {
namespace net = juraic::net;
namespace seat = net::seat;
namespace fs = std::filesystem;

struct Prepared {
    seat::Config config;
    std::string settings, about;
    std::shared_ptr<Lender> lender; // 評価器の大きい置き場（スレッドごとの置き場と、共有の覚え）を貸し出す
};
inline constexpr std::chrono::seconds KEEP{30}; // どの席にも貸していない間がこれだけ続いたら、大きい置き場を返す
// tables：道の表の置き場。settings：席の設定。
std::shared_ptr<const Prepared> load(const fs::path& tables, const fs::path& weight, const std::string& settings);
std::shared_ptr<const Prepared> prepared(int level);
// 席に渡す設定：評価器は、席が（考えるスレッドまで全部）無くなるまでの札を兼ねる。extra：先の組まで見える間に使う、専用の重み。
inline seat::Config seatConfig(const Prepared& p, const std::shared_ptr<const Prepared>& extra = {}) {
    seat::Config config = p.config;
    if (p.lender) config.room.evaluator = std::shared_ptr<net::Evaluator>(p.lender->lend(), p.config.room.evaluator.get());
    if (extra) {
        config.room.farEvaluator = seatConfig(*extra).room.evaluator;
        config.knownOrder = true;
    }
    return config;
}
// 専用の重みを、先の組が見えてから受け取る席にする（実機の 2P モード：打っている途中でオンにしても、重みの準備が後から済んでも切り替わる）。
inline void takeFarLater(seat::Config& config) {
    config.room.farReady = &farAvailable;
    config.room.loadFar = []() -> std::shared_ptr<net::Evaluator> {
        if (const auto extra = prepared(FAR_WEIGHT)) return seatConfig(*extra).room.evaluator;
        return {};
    };
}

// 先の組を全部見る重みで読む事がある席か。
inline bool mayShow(const seat::Config& config) { return config.room.farEvaluator || config.room.loadFar; }
// この PC と、席が1つの時に、この設定の席が使えるメモリー（評価器がもう持っていて、取り直さずに使う分も）。
Machine machineFor(const seat::Config& config);
// 席の設定に、読む本数・置き場の希望・覚える表の大きさを入れる（設定 wantedThreads と m から）。real：実機の 2P モード
void applyReading(seat::Config& config, const Machine& m, int seats, bool real);

inline void configure(Prepared& p, const fs::path& weight, net::lnet::Options options = {}) {
    // 木を分ける本数（threads=）と置き場の希望（cpus=0:2:4）は、設定の作り手の外で渡す。
    // netEvaluator は名前が同じなら最初の重みを返す。設定だけを読み、評価器はファイルごとに作る。
    std::string text = "dummy";
    int tree = 8;
    std::vector<int> cpus;
    bool threads = false, placed = false;
    size_t begin = 0;
    while (begin <= p.settings.size()) {
        const auto end = p.settings.find(',', begin);
        const auto part = p.settings.substr(begin, end - begin);
        if (part.starts_with("threads=")) {
            int n = 0;
            const auto last = part.data() + part.size();
            auto result = std::from_chars(part.data() + 8, last, n);
            if (threads || result.ec != std::errc{} || result.ptr != last || n < 1 || n > 64)
                throw std::runtime_error("threads は1回だけ、1から64の整数で指定してください");
            tree = n;
            threads = true;
        } else if (part.starts_with("cpus=")) {
            auto bad = [] { throw std::runtime_error("cpus は1回だけ、0から63の番号を : で区切り、重ねずに指定してください"); };
            if (placed) bad();
            placed = true;
            const char* at = part.data() + 5;
            const char* const last = part.data() + part.size();
            for (;;) {
                int n = 0;
                const auto result = std::from_chars(at, last, n);
                if (result.ec != std::errc{} || n < 0 || n > 63 || std::find(cpus.begin(), cpus.end(), n) != cpus.end()) bad();
                cpus.push_back(n);
                if (result.ptr == last) break;
                if (*result.ptr != ':') bad();
                at = result.ptr + 1;
            }
        } else {
            text += "," + part;
        }
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    std::string error;
    if (!seat::configFrom(text, p.config, error)) throw std::runtime_error(error);
    auto model = std::make_shared<net::LNet>();
    if (!model->load(weight, error, options)) throw std::runtime_error(error);
    p.config.room.evaluator = std::move(model);
    // threads は1つの木を分けて読む本数。葉の本数は1（古い「葉を分ける」形にしない）。
    p.config.room.params.threads = tree;
    p.config.room.threads = 1;
    p.config.room.cpus = cpus;
    if (p.config.mix.wait && p.config.mix.on()) throw std::runtime_error("bwait=1 は使えません");
    if (p.config.states != 4000) throw std::runtime_error("道の表には states=4000 が必要です");
}

// 選んだ直後の控えと設定だけを読む口（明示的実体化）。
struct ReadHeld {};
const seat::Held& heldOf(ReadHeld, const seat::NetSeat&);
template<auto Member> struct OpenHeld {
    friend const seat::Held& heldOf(ReadHeld, const seat::NetSeat& s) { return s.*Member; }
};
template struct OpenHeld<&seat::NetSeat::held_>;
seat::Config& configOf(ReadHeld, seat::NetSeat&);
template<auto Member> struct OpenConfig {
    friend seat::Config& configOf(ReadHeld, seat::NetSeat& s) { return s.*Member; }
};
template struct OpenConfig<&seat::NetSeat::config_>;
net::room::Config& roomConfigOf(ReadHeld, net::room::ThinkRoom&);
template<auto Member> struct OpenRoomConfig {
    friend net::room::Config& roomConfigOf(ReadHeld, net::room::ThinkRoom& r) { return r.*Member; }
};
template struct OpenRoomConfig<&net::room::ThinkRoom::config_>;

// この組を決めるのに使った答え。確かでない時は nullptr。
inline const net::room::Answer* answerOf(const seat::PairLog& row, const seat::Held& held) {
    const net::room::Answer* answer = nullptr;
    switch (row.from) {
    case seat::From::Current: answer = &held.last; break;
    case seat::From::Held: answer = &held.deep; break;
    case seat::From::Older: answer = held.deep.mark.pair == row.pair &&
        held.deep.trials == row.trials && held.deep.carried == row.carried &&
        !(held.deep.mark.seen & 0xffff) ? &held.deep : &held.older; break;
    case seat::From::Policy:
        for (auto* a : {&held.last, &held.deep, &held.older}) {
            if (a->mark.game == row.game && a->mark.pair == row.pair &&
                a->trials == row.trials && a->carried == row.carried && a->count) {
                if (answer && answer->ticket != a->ticket) return nullptr;
                answer = a;
            }
        }
        break;
    default: break;
    }
    if (!answer || answer->mark.game != row.game || answer->mark.pair != row.pair ||
        answer->trials != row.trials || answer->carried != row.carried) return nullptr;
    return answer;
}
} // namespace play::lv50
