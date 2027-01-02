// play/memory/primary_runtime14_win.h on a program of its own: this test starts a copy of itself that carries the header
// of the verified build and lays out the objects of made-up rounds in its memory, and the reader finds, binds and follows
// them as those of the real game - by a whole scan, near where those of the rounds before were, and not by what an
// earlier round left there.
//   realgame_memory_runtime_tests            the checks
//   realgame_memory_runtime_tests measure    the time of a whole scan of 500 MiB, of a look near, and of a read of the seats
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../play/memory/primary_runtime14_win.h"
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
using namespace play::realgame;

namespace {

// What the test asks of the program, one thing at a time.
struct Control {
    enum Ask : LONG { Nothing, Make, Free, Hide, Show, Go, Stand, End };
    volatile LONG ask, done;
    uint32_t seat, slot, tick;
};
constexpr uint64_t SLOT = 0x8000, PLAYER = 0x1000, OPERATE = 0x3000, FIELD = 0x5000, INPUT = 0x7000; // (a seat in 32 KiB)

// ---- the program read ----
struct Program {
    uint8_t* arena = nullptr;
    uint64_t image = uint64_t(uintptr_t(GetModuleHandleW(nullptr)));
    std::vector<uint32_t> live; // the slots whose counters go on
    bool going = false;

    template <class T> void put(uint64_t at, T value) { std::memcpy(reinterpret_cast<void*>(uintptr_t(at)), &value, sizeof value); }
    uint64_t at(uint32_t slot) const { return uint64_t(uintptr_t(arena)) + slot * SLOT; }
    void header() {
        auto* base = reinterpret_cast<uint8_t*>(uintptr_t(image));
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
        DWORD was = 0;
        VirtualProtect(nt, sizeof *nt, PAGE_READWRITE, &was);
        nt->FileHeader.TimeDateStamp = 0x66a8c684, nt->OptionalHeader.SizeOfImage = 0x6fd000;
        VirtualProtect(nt, sizeof *nt, was, &was);
    }
    void make(uint32_t slot, uint32_t seat, uint32_t tick) {
        std::memset(reinterpret_cast<void*>(uintptr_t(at(slot))), 0, SLOT);
        const uint64_t player = at(slot) + PLAYER, operate = at(slot) + OPERATE, field = at(slot) + FIELD, top = operate + 0x400, input = at(slot) + INPUT;
        put(player + 64, operate), put(player + 152, operate), put(player + 128, field), put(player + 0x50, uint32_t(1)), put(player + 0x5e, uint8_t(seat));
        put(operate, image + PRIMARY_LOCAL_OPERATE14), put(operate + 40, player), put(operate + 48, field);
        put(field, image + 0x2b1470), put(field + 80, player), put(field + 0x108, tick), put(field + 0x2d0, uint32_t(1));
        for (uint32_t r = 0; r < 14; ++r)
            for (uint32_t x = 0; x < 6; ++x) put(top - 64 + r * 32 + x * 4, (9 + r * 8 + x) << 16);
        put(player + 0x88, input), put(input, image + 0x2aac18), put(input + 0x20, player), put(input + 0x28, seat), put(input + 0x54, uint8_t(1));
        put(player, image + 0x2ac500);
        live.push_back(slot);
    }
    void run(const wchar_t* name, uint64_t bytes) {
        header();
        const HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
        auto* control = map ? static_cast<Control*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Control))) : nullptr;
        arena = static_cast<uint8_t*>(VirtualAlloc(nullptr, size_t(bytes), MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_READWRITE));
        if (!control || !arena) return;
        for (size_t at = 0; at < bytes; at += 4096) arena[at] = 0; // (every page used, as a program that has run for long)
        timeBeginPeriod_();
        uint64_t next = PrimaryRuntime14::clockUs();
        for (;;) {
            if (const uint64_t now = PrimaryRuntime14::clockUs(); now >= next) {
                next = now + 16667;
                for (const uint32_t slot : live) {
                    uint32_t tick = 0;
                    std::memcpy(&tick, reinterpret_cast<void*>(uintptr_t(at(slot) + FIELD + 0x108)), 4);
                    if (going && tick < 600) put(at(slot) + FIELD + 0x108, tick + 1); // (what a round left stands at more)
                }
            }
            if (const LONG ask = control->ask; ask != Control::Nothing) {
                const uint64_t player = at(control->slot) + PLAYER;
                switch (ask) {
                case Control::Make: make(control->slot, control->seat, control->tick); break;
                case Control::Free:
                    std::memset(reinterpret_cast<void*>(uintptr_t(at(control->slot))), 0, SLOT);
                    std::erase(live, control->slot);
                    break;
                case Control::Hide: put(player, uint64_t(0)); break;
                case Control::Show: put(player, image + 0x2ac500); break;
                case Control::Go: going = true; break;
                case Control::Stand: going = false; break;
                default: control->done = 1; return;
                }
                control->ask = Control::Nothing;
                InterlockedExchange(&control->done, 1);
            }
            Sleep(1);
        }
    }
    static void timeBeginPeriod_() {
        // (waits of a millisecond, where the system gives them: nothing here depends on it)
        if (const HMODULE m = LoadLibraryW(L"winmm.dll"))
            if (const auto f = reinterpret_cast<UINT(WINAPI*)(UINT)>(GetProcAddress(m, "timeBeginPeriod"))) f(1);
    }
};

// ---- the test ----
struct Game {
    std::wstring program;
    PROCESS_INFORMATION process{};
    HANDLE map = nullptr, job = nullptr;
    Control* control = nullptr;
    explicit Game(uint64_t bytes) {
        wchar_t self[MAX_PATH * 2]{};
        GetModuleFileNameW(nullptr, self, DWORD(std::size(self)));
        const std::filesystem::path from(self);
        const std::wstring own = std::to_wstring(GetCurrentProcessId());
        program = (from.parent_path() / (L"realgame_runtime_read_" + own + L".exe")).wstring();
        CopyFileW(self, program.c_str(), FALSE);
        const std::wstring name = L"Local\\juraic-runtime-" + own;
        map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Control), name.c_str());
        control = map ? static_cast<Control*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Control))) : nullptr;
        std::wstring line = L"\"" + program + L"\" read " + name + L" " + std::to_wstring(bytes);
        STARTUPINFOW start{};
        start.cb = sizeof start;
        // (it ends with this test, however this one ends)
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
        if (CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &start, &process))
            AssignProcessToJobObject(job, process.hProcess), ResumeThread(process.hThread);
    }
    ~Game() {
        if (process.hProcess) {
            if (WaitForSingleObject(process.hProcess, 0) != WAIT_OBJECT_0) ask(Control::End);
            if (WaitForSingleObject(process.hProcess, 3000) != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 1), WaitForSingleObject(process.hProcess, 3000);
            CloseHandle(process.hThread), CloseHandle(process.hProcess);
        }
        if (control) UnmapViewOfFile(control);
        if (map) CloseHandle(map);
        if (job) CloseHandle(job);
        for (int k = 0; k < 50 && !DeleteFileW(program.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND; ++k) Sleep(20);
    }
    bool ask(Control::Ask what, uint32_t slot = 0, uint32_t seat = 0, uint32_t tick = 0) {
        if (!control) return false;
        control->slot = slot, control->seat = seat, control->tick = tick, control->done = 0;
        InterlockedExchange(&control->ask, what);
        for (int k = 0; k < 5000 && !control->done; ++k) Sleep(1);
        return control->done != 0;
    }
    // The two seats of a round, in two slots.
    bool round(uint32_t slot, uint32_t tick = 0) { return ask(Control::Make, slot, 0, tick) && ask(Control::Make, slot + 1, 1, tick); }
    bool free(uint32_t slot) { return ask(Control::Free, slot) && ask(Control::Free, slot + 1); }
};
bool until(int ms, const std::function<bool()>& good) {
    const uint64_t end = GetTickCount64() + uint64_t(ms);
    while (!good())
        if (GetTickCount64() > end) return false;
        else Sleep(2);
    return true;
}
int64_t tickOf(const PrimaryRuntime14& r) {
    const auto s = r.sample();
    return s && s->seat[0] && s->seat[1] ? int64_t(s->seat[1]->pose.count108) : -1;
}

int measure() {
    Game game(uint64_t(500) << 20);
    PrimaryRuntime14 runtime;
    if (!game.round(0)) return std::printf("the program read did not start\n"), 1;
    runtime.start(game.program);
    for (int k = 0; k < 6; ++k) {
        const uint64_t binds = runtime.status().binds;
        if (k) game.round(uint32_t(k) * 2), game.free(uint32_t(k - 1) * 2);
        const uint64_t from = PrimaryRuntime14::clockUs();
        if (!until(20000, [&] { return runtime.status().binds > (k ? binds : 0); })) return std::printf("not bound\n"), 1;
        const auto s = runtime.status();
        std::printf("round %d: whole scans %llu, near %llu, the last look took %llu ms for %.1f MiB, bound %.0f ms after the seats before were gone\n", k + 1, s.scans, s.nearBinds, s.scanMs,
                    double(s.scanBytes) / (1 << 20), double(PrimaryRuntime14::clockUs() - from) / 1000);
    }
    game.ask(Control::Go);
    for (const int seat : {-1, 1, -1, 1}) {
        primaryOwnInputSeat14 = seat;
        Sleep(100);
        std::vector<uint64_t> us;
        for (uint64_t whole = runtime.status().whole; us.size() < 200; Sleep(1))
            if (const auto s = runtime.status(); s.whole != whole) whole = s.whole, us.push_back(s.wholeUs);
        std::sort(us.begin(), us.end());
        std::printf("a read of both seats, the own input %s: %llu us (the middle of 200), %llu (the tenth)\n", seat < 0 ? "not read" : "read    ", us[100], us[20]);
    }
    primaryOwnInputSeat14 = -1;
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 4 && std::wstring(argv[1]) == L"read") return Program{}.run(argv[2], std::wcstoull(argv[3], nullptr, 10)), 0;
    if (argc == 2 && std::wstring(argv[1]) == L"measure") return measure();
    int checks = 0, failed = 0;
    const auto check = [&](bool b, const char* s) {
        ++checks;
        if (!b) ++failed, std::printf("FAIL %s\n", s);
    };
    {
        // Where to look, reckoned alone.
        PrimaryNear14 nearby;
        PrimaryBinding14 b;
        check(!nearby.any() && nearby.windows().empty(), "no place known: nowhere to look");
        const uint64_t a = uint64_t(1) << 32;
        b.seat[0] = {a, a + 0x1000, a + 0x2000, a + 0x3000}, b.seat[1] = {a + 0x900000, a + 0x901000, a + 0x902000, 0};
        nearby.found(b);
        const auto w = nearby.windows();
        check(w.size() == 2 && w[0] == PrimaryNear14::Window{a - PrimaryNear14::SPAN, a + 0x3000 + PrimaryNear14::SPAN} &&
                  w[1] == PrimaryNear14::Window{a + 0x900000 - PrimaryNear14::SPAN, a + 0x902000 + PrimaryNear14::SPAN},
              "around each place, those beside each other as one, an operator not known left out");
        for (size_t k = 0; k < PrimaryNear14::KEPT; ++k) b.seat[0].player = a + 0x10000000 * (k + 1), b.seat[0].field = b.seat[0].top = b.seat[0].operate = 0, nearby.found(b);
        check(nearby.windows().size() == PrimaryNear14::KEPT + 1 && nearby.windows()[1].from == a + 0x10000000 - PrimaryNear14::SPAN, "the places of the last bindings only");
        check(!nearby.refused(b) && (nearby.refuse(b), nearby.refused(b)) && (nearby.sure(b), !nearby.refused(b)), "seats refused, until they are known for those of a round");
        PrimaryNear14::Seats seats{PrimarySeat14{}, PrimarySeat14{}};
        check(PrimaryNear14::unbegun(seats) && !PrimaryNear14::unbegun({seats[0], std::nullopt}), "a round that has not begun: both seats read, nothing done yet");
        auto other = seats;
        other[1]->pose.count108 = 2;
        check(!PrimaryNear14::unbegun(other) && !PrimaryNear14::goes(seats, other), "... not with a counter that has gone on; one counter alone is no round that goes on");
        other[0]->pose.count108 = 2;
        check(PrimaryNear14::goes(seats, other) && !PrimaryNear14::goes(other, seats) && !PrimaryNear14::goes(other, other), "both counters gone on: a round that goes on");
        other[1]->pose.fieldState = 5;
        check(!PrimaryNear14::goes(seats, other), "a terminal seat cannot confirm a nearby round");
        other = seats;
        other[0]->pose.fieldState = 8;
        check(!PrimaryNear14::unbegun(other), "an empty terminal field is not a new round");
        PrimaryNear14 edges;
        PrimaryBinding14 ends;
        ends.seat[0].player = 65536;
        ends.seat[1].player = UINT64_MAX - 1;
        edges.found(ends);
        const auto limits = edges.windows();
        check(limits.size() == 2 && limits.front().from > 0 && limits.front().from <= 65536 &&
                  limits.back().to == UINT64_MAX, "windows neither start at null nor wrap past the last address");
        other = seats, other[0]->field.row14[3] = juraic::Cell(1);
        check(!PrimaryNear14::unbegun(other), "... nor with a piece in a field");
    }
    Game game(uint64_t(192) << 20);
    PrimaryRuntime14 runtime;
    runtime.nearWaitUs = 700000, runtime.nearApartUs = 1000;
    const auto status = [&] { return runtime.status(); };
    // (much longer than it takes: a busy machine)
    constexpr int LONG = 60000;
    const auto settled = [&](uint64_t binds) { return until(LONG, [&] { return status().binds == binds && status().state == "bound" && tickOf(runtime) >= 0; }); };
    check(game.round(0), "the program read has started");
    runtime.start(game.program);
    check(settled(1) && status().scans == 1 && !status().nearBinds && tickOf(runtime) == 0, "the seats of the first round are bound by a whole scan");
    game.ask(Control::Go);
    check(until(LONG, [&] { return tickOf(runtime) > 5; }), "... and followed");
    // (each round is there before the last is gone, as the reader may look at any moment)
    {
        // The next round beside the last.
        const uint64_t before = runtime.sample()->generation;
        game.ask(Control::Stand), game.round(2), game.free(0);
        check(settled(2) && status().nearBinds == 1 && status().scans == 1 && runtime.sample()->generation != before && tickOf(runtime) == 0,
              "the seats of a round beside the last are found near, with no whole scan");
        const auto pending = runtime.since(0);
        check(!pending.empty() && pending.front().generation != before, "no queued input from the previous binding");
        check(status().scanBytes < (uint64_t(2) << 20), "... by a small part of the data");
        game.ask(Control::Go);
        check(until(LONG, [&] { return tickOf(runtime) > 5; }), "... and followed");
        Sleep(900);
        check(status().scans == 1 && status().binds == 2 && status().state == "bound", "... a round that goes on is not held against a whole scan");
    }
    {
        // A round far from those before: as the first.
        game.ask(Control::Stand), game.round(100), game.free(2);
        check(settled(3) && status().nearBinds == 1 && status().scans >= 2 && tickOf(runtime) == 0, "a round made elsewhere is bound by a whole scan");
    }
    {
        // What a round that is over left near, its counters standing, and the new round elsewhere.
        game.round(2, 777), game.round(140), game.free(100);
        bool old = false;
        until(1500, [&] { return old = old || tickOf(runtime) == 777, false; });
        check(!old && status().nearBinds == 1 && status().binds == 3, "what a round that is over left near is not followed");
        game.free(2);
        check(settled(4) && status().nearBinds == 1 && tickOf(runtime) == 0, "... and the new round is bound once it is gone");
    }
    {
        // Seats left by a round that never began, near; the new round elsewhere.
        game.round(100), game.free(140);
        check(settled(5) && status().nearBinds == 2 && tickOf(runtime) == 0, "a round not begun is followed");
        const uint64_t scans = status().scans;
        game.round(200);
        check(until(LONG, [&] { return status().state == "unbound"; }) && status().scans > scans, "... one that does not begin is held against a whole scan, and let go as another is there");
        const uint64_t binds = status().binds;
        Sleep(900);
        check(status().binds == binds, "... and not taken again");
        game.free(100), game.ask(Control::Go);
        check(until(LONG, [&] { return tickOf(runtime) > 5; }) && status().nearBinds == 2, "... the other is followed once it is the only one");
    }
    {
        // A round that begins late.
        const uint64_t binds = status().binds + 1, scans = status().scans;
        game.ask(Control::Stand), game.round(202), game.free(200);
        check(settled(binds) && status().nearBinds == 3 && tickOf(runtime) == 0, "a round beside the last once more");
        const uint64_t generation = runtime.sample()->generation;
        check(until(LONG, [&] { return status().scans == scans + 1; }), "... that begins late is held against one whole scan");
        Sleep(900);
        check(status().scans == scans + 1 && status().binds == binds && status().state == "bound" && runtime.sample()->generation == generation, "... and followed on as it was");
        game.ask(Control::Go);
        check(until(LONG, [&] { return tickOf(runtime) > 5; }) && runtime.sample()->generation == generation, "... as it begins too");
    }
    {
        // The seats lost for a moment in the middle of a round: near when both counters are seen to go on before the whole
        // scan is over (on a busy machine they may not be: once more then).
        const uint64_t nears = status().nearBinds;
        bool gone = true, back = true;
        for (int k = 0; k < 10 && gone && back && status().nearBinds == nears; ++k) {
            const uint64_t rebinds = status().rebinds;
            game.ask(Control::Hide, 202), game.ask(Control::Hide, 203);
            gone = until(LONG, [&] { return status().rebinds > rebinds; });
            game.ask(Control::Show, 202), game.ask(Control::Show, 203);
            back = until(LONG, [&] { return status().state == "bound" && tickOf(runtime) > 5; });
        }
        check(gone, "seats that are gone are let go");
        check(back && status().nearBinds == nears + 1, "... and bound again as they are back, near while the whole scan still runs");
    }
    game.ask(Control::End);
    check(until(LONG, [&] { return status().state == "no_process"; }) && !runtime.sample(), "a program that has ended is not read on");
    check(runtime.since(0).empty() && !runtime.wait(0, 0), "no pending samples from an ended program");
    runtime.stop();
    std::printf("memory first, the reader: %d checks, %d failures (whole scans %llu, near %llu, bindings %llu)\n", checks, failed, runtime.status().scans, runtime.status().nearBinds,
                runtime.status().binds);
    return failed ? 1 : 0;
}
