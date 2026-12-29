// The tool that makes the tables of Lv50's ways (tools/lv50_ways_gen.cpp): two runs that save the same table beside each
// other, and what its check takes as passed.
#define JURAIC_WAYS_GEN 1
#define LV50_WAYS_TEST
#include "../tools/lv50_ways_gen.cpp"

static void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

static void testPushes() {
    namespace fs = std::filesystem;
    const auto folder = fs::temp_directory_path() / ("pushes-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(fs::create_directory(folder), "no work folder");
    const auto name = folder / "pushes-0.bin";
    const Push data[] = {{{}, 3}, {{}, 7}};
    const auto bytes = std::streamsize(sizeof data);
    const auto* body = reinterpret_cast<const char*>(data);
    std::atomic<int> written{0}, done{0};
    auto save = [&](int turn) {
        try {
            savePushes(name, body, bytes, [&] {
                ++written;
                while (written < 2 || (turn && !done)) std::this_thread::yield();
            });
            ++done;
        } catch (const std::exception&) {
            done = -1;
        }
    };
    std::thread one(save, 0), two(save, 1);
    one.join(), two.join();
    std::ifstream in(name, std::ios::binary);
    char saved[sizeof data];
    const bool same = in.read(saved, bytes) && !std::memcmp(saved, body, sizeof data);
    in.close();
    fs::remove(name);
    check(fs::remove(folder) && same && done == 2, "two runs saving the same pushes");
}

static void testPlainNone() {
    GameField g;
    g.row14[0] = GARBAGE;
    const Timing timing = WayTable::clock(0);
    const PairControl born = spawnPair(timing);
    const Placement target = placement(DEATH_X);
    check(floating(g) && (legalPlacements(g) >> DEATH_X & 1), "no straight way to check");
    const int end = plainCheck(g, born, target, timing, 0, true, PLAIN_STATES);
    check(end > 0 && checkStatus(end != 0, 0) == 1, "two missing ways passed");
    const int stopped = plainCheck(g, born, target, timing, 0, true, 0);
    check(stopped < 0 && checkStatus(0, stopped < 0) == 3, "a cut short check passed");
    check(checkStatus(1, 1) == 1 && checkStatus(0, 0) == 0, "the result of the check");
}

// The table read part by part: a file cut short, too long or with a byte changed is refused.
static void testOpen(const std::filesystem::path& path) {
    using namespace juraic::net;
    namespace fs = std::filesystem;
    using Header = WayTable::Header;
    std::string error;
    WayTable table;
    check(table.open(path, error), error);
    const auto oldRead = [&] {
        std::ifstream in(path, std::ios::binary);
        std::vector<char> all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Header h{};
        check(all.size() >= sizeof h, "header");
        std::memcpy(&h, all.data(), sizeof h);
        check(WayTable::digestOf(reinterpret_cast<const uint8_t*>(all.data()+sizeof h), all.size()-sizeof h) == h.digest, "old digest");
        return all;
    };
    auto bytes = oldRead();
    Header h{};
    std::memcpy(&h, bytes.data(), sizeof h);
    check(table.probes().size() == h.probes, "probe count");
    const size_t start = bytes.size() - h.buttons - h.paths - sizeof(WayTable::Probe)*h.probes;
    check(!std::memcmp(bytes.data()+start, table.probes().data(), sizeof(WayTable::Probe)*h.probes), "probe bytes");
    const auto temp = fs::temp_directory_path() / ("ways-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".bin");
    auto reject = [&](size_t n) {
        std::ofstream file(temp, std::ios::binary);
        check(bool(file.write(bytes.data(), std::streamsize(n))), "write bad table");
        file.close();
        WayTable broken;
        check(!broken.open(temp,error) && !broken.loaded(), "bad table accepted");
    };
    reject(0);
    reject(sizeof h - 1);
    reject(bytes.size()-1);
    bytes[8] ^= 1;
    reject(bytes.size());
    bytes[8] ^= 1;
    bytes.back() ^= 1;
    reject(bytes.size());
    bytes.back() ^= 1;
    bytes.push_back(0);
    reject(bytes.size());
    h.digest = WayTable::digestOf(reinterpret_cast<const uint8_t*>(bytes.data()+sizeof h), bytes.size()-sizeof h);
    std::memcpy(bytes.data(), &h, sizeof h);
    reject(bytes.size());
    fs::remove(temp);
}

int main(int argc, char** argv) {
    try {
        testPushes();
        testPlainNone();
        if (argc > 1) testOpen(std::filesystem::path(argv[1]) / "ways.bin");
        std::puts("all passed");
        return 0;
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
}
