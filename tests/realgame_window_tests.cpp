// The window the mode of the real game reads (play/memory/window_watch14.h), built with and without the memory read:
// only a window of the real game's build is found, whichever window is in front, and the file of the program kept
// (RealGameMode::WINDOW_FILE) is never what decides.
#include "../play/memory/window_watch14.h"
#include <windows.h>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
int checks = 0, failures = 0;
void check(bool ok, const char* what) {
    ++checks;
    if (!ok) ++failures, std::printf("FAILED: %s\n", what);
}
}

int main() {
    using namespace play::realgame;
    const auto dir = std::filesystem::temp_directory_path() / ("juraic-window-choice-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(dir);
    const auto write = [&](const wchar_t* name, uint32_t stamp) {
        std::array<uint8_t, 4096> b{};
        const auto put = [&](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) b[at + size_t(i)] = uint8_t(v >> (8 * i)); };
        put(0, 0x5a4d, 2); put(0x3c, 0x80, 4); put(0x80, 0x4550, 4); put(0x84, 0x8664, 2); put(0x86, 1, 2); put(0x88, stamp, 4);
        put(0x94, 0xf0, 2); put(0x98, 0x20b, 2); put(0x80 + 24 + 56, 0x6fd000, 4);
        const auto path = dir / name;
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
        return path.wstring();
    };
    const std::wstring game = write(L"game.exe", 0x66a8c684), other = write(L"viewer.exe", 0x66a8c685);
    {
        // A larger window of another program that shows the real game's pictures (in front or not) is not read.
        std::vector<GameWindowCandidate14> windows{{other, 1920L * 1080L}, {game, 1280L * 720L}, {other, 3840L * 2160L}};
        check(pickGameWindow14(windows) == 1, "only the window of the real game's build is read");
    }
    {
        std::vector<GameWindowCandidate14> windows{{game, 640L * 360L}, {game, 1280L * 720L}};
        check(pickGameWindow14(windows) == 1, "of the real game's windows, the largest");
    }
    {
        std::vector<GameWindowCandidate14> windows{{other, 1920L * 1080L}, {L"", 1280L * 720L}, {(dir / L"missing.exe").wstring(), 1280L * 720L}};
        check(pickGameWindow14(windows) == -1, "no window of the real game's build: none is read");
    }
    check(pickGameWindow14({}) == -1, "no window: none is read");
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::printf("window of the real game: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
