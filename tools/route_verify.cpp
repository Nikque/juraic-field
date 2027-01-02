#include "ai/route_tables.h"
#include "net/world.h"
#include <atomic>
#include <iostream>
#include <thread>

int main(int argc, char** argv) {
    using namespace juraic;
    if (argc != 2 && argc != 3) return 2;
    const std::filesystem::path dir(argv[1]);
    std::string error;
    if (!ai::route::load(dir, error) || !net::readWays(dir, error)) return std::cerr << error, 1;
    if (!net::readDefaultWays(dir, error, true)) return std::cerr << error, 1;
    const auto flat = net::currentWays<net::DefaultWays>.load();
    for (const auto& p : flat->probes()) {
        const auto g = net::DefaultWays::boardOf(p.board);
        ai::route::Value v;
        std::vector<uint8_t> buttons;
        if (!ai::route::spawnWay(g, spawnPair(DEFAULT_TIMING), placement(p.id), DEFAULT_TIMING,
                                 100, v, &buttons) || buttons.empty() || v.a != flat->at(p.board, p.id, 0).end)
            return std::cerr << "default.bin failed spawn check at board " << p.board << " id " << p.id << '\n', 1;
    }
    const auto old = net::acquireWays();
    if (!net::loadWays(dir, error)) return std::cerr << error << '\n', 1;
    if (old != net::acquireWays()) return std::cerr << "ways.bin replaced on repeated load\n", 1;
    const auto& r = ai::route::loaded();
    if (!r.straight[0].expanded() || !r.straight[1].expanded())
        return std::cerr << "routes.bin needs expanded straight tables for both clocks\n", 1;
    if (r.picture[1].loaded() != (argc == 2))
        return std::cerr << (argc == 2 ? "missing recorded picture table\n" : "unexpected picture table\n"), 1;
    if (r.fastest[1].loaded()) return std::cerr << "unexpected recorded fastest table\n", 1;
    if (!old || old->probes().empty()) return std::cerr << "ways.bin has no probes\n", 1;
    const auto probe = old->probes().front();
    const auto g = net::WayTable::boardOf(probe.board);
    std::atomic<bool> stop{}, wrong{};
    std::thread reader([&] {
        while (!stop.load()) {
            ai::route::Value v;
            const auto lookup = ai::route::spawnWays.load();
            if (!lookup || !lookup(g, int(probe.id), v, nullptr)) wrong.store(true);
        }
    });
    const bool good = !net::loadWays(dir / "missing", error) && old == net::acquireWays() &&
                      net::loadWays(dir, error, true) && net::acquireWays() != old;
    stop.store(true);
    reader.join();
    if (!good || wrong || !old->loaded()) return std::cerr << "ways.bin reload check failed: " << error << '\n', 1;
    std::cout << "application and seat verified, ways digest " << std::hex << old->digest() << '\n';
}
