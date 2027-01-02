#pragma once
#include "way_table.h"
#include "way_search.h"
#include <memory>
#include <mutex>

namespace juraic::net {
inline constexpr uint64_t CHECKED_WAYS = 0x3e9358629ec92cb7ull;
inline constexpr uint64_t CHECKED_DEFAULT = 0xbbffeb909a651491ull;
template<class Table>
inline std::atomic<const Table*> currentWays{nullptr};

inline const WayTable* acquireWays() { return currentWays<WayTable>.load(std::memory_order_acquire); }

template<class Table>
inline bool publishWays(const std::filesystem::path& file, std::string& error, bool searchAgain,
                        uint64_t checked, std::atomic<ai::route::SpawnWay>& lookup) {
    // Never destroyed: threads of a seat that was let go may still look a way up as the program ends.
    static auto& owners = *new std::vector<std::unique_ptr<const Table>>;
    static std::mutex mutex;
    static std::filesystem::path source;
    std::lock_guard guard(mutex);
    const auto old = currentWays<Table>.load(std::memory_order_acquire);
    typename Table::Header header{};
    if (!searchAgain && old && file == source &&
        std::ifstream(file, std::ios::binary).read(reinterpret_cast<char*>(&header), sizeof header) &&
        header.version == Table::VERSION && header.digest == old->digest()) return true;
    auto next = std::make_unique<Table>();
    if (!next->open(file, error)) return false;
    if (searchAgain || next->digest() != checked) {
        if (next->probes().empty()) return error = "ways.bin: missing probes", false;
        for (const typename Table::Probe& p : next->probes()) {
            const GameField field = Table::boardOf(p.board);
            const auto& held = next->at(p.board, int(p.id), int(p.clock));
            const Timing clock = Table::clock(int(p.clock));
            const Placement target = placement(int(p.id));
            WaySearch search;
            FoundWay way;
            PairControl from = spawnPair(clock);
            bool same = search.find(field, from, target, clock, way) && !search.gaveUp &&
                        way.end == held.end && way.lock == held.lock && way.soft == held.soft;
            const std::vector<uint8_t> buttons = next->path(held);
            same = same && ai::FastestSearch::over(field, from, buttons, clock, ai::route::SPEED) == held.end;
            int soft = 0;
            for (const auto b : buttons) soft += stepPair(from, field, b, clock).dropBonus;
            if (!same || !from.locked || from.x != target.x || from.dir != target.dir || soft != held.soft)
                return error = "ways.bin: probe mismatch", false;
        }
    }
    owners.push_back(std::move(next));
    source = file;
    currentWays<Table>.store(owners.back().get(), std::memory_order_release);
    lookup.store([](const GameField& g, int id, ai::route::Value& v, std::vector<uint8_t>* b) {
        const auto table = currentWays<Table>.load(std::memory_order_acquire);
        return table && table->lookup(g, id, v, b);
    });
    return true;
}

inline bool readWays(const std::filesystem::path& folder, std::string& error, bool searchAgain = false) {
    return publishWays<WayTable>(folder / "ways.bin", error, searchAgain, CHECKED_WAYS, ai::route::spawnWays);
}

inline bool readDefaultWays(const std::filesystem::path& folder, std::string& error, bool searchAgain = false) {
    return publishWays<DefaultWays>(folder / "default.bin", error, searchAgain, CHECKED_DEFAULT,
                                    ai::route::defaultSpawnWays);
}
} // namespace juraic::net
