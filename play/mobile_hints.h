#pragma once
#include "../core/mobile_cpu.h"
#include <android/performance_hint.h>
#include <android/thermal.h>
#include <dlfcn.h>
#include <SDL3/SDL.h>

namespace play {
struct MobileHints {
    void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    template<class T> T find(const char* name) {
        return lib ? reinterpret_cast<T>(dlsym(lib, name)) : nullptr;
    }
    using Manager = APerformanceHintManager;
    using Session = APerformanceHintSession;
    using Create = Session* (*)(Manager*, const int32_t*, size_t, int64_t);
    using Report = int (*)(Session*, int64_t);
    using Status = AThermalStatus (*)(AThermalManager*);
    Report report = find<Report>("APerformanceHint_reportActualWorkDuration");
    void (*close)(Session*) = find<void (*)(Session*)>("APerformanceHint_closeSession");
    Status status = find<Status>("AThermal_getCurrentThermalStatus");
    void (*release)(AThermalManager*) = find<void (*)(AThermalManager*)>("AThermal_releaseManager");
    Session* session = nullptr;
    AThermalManager* thermal = nullptr;
    bool hot = false;
    int over = 0, spare = 0;

    MobileHints() {
        auto manager = find<Manager* (*)()>("APerformanceHint_getManager");
        auto create = find<Create>("APerformanceHint_createSession");
        auto acquire = find<AThermalManager* (*)()>("AThermal_acquireManager");
        const int32_t tid = gettid();
        if (manager && create && report && close)
            if (auto* m = manager()) session = create(m, &tid, 1, 14000000);
        if (acquire && release && status) thermal = acquire();
    }
    ~MobileHints() {
        if (session) close(session);
        if (thermal) release(thermal);
        if (lib) dlclose(lib);
    }
    void update(double ms, double median) {
        if (session && ms > 0 && !hot) report(session, std::max<int64_t>(1, int64_t(ms * 1e6)));
        if (median < 0) return;
        if (thermal) hot = status(thermal) >= ATHERMAL_STATUS_SEVERE;
        const int capacity = mobile_cpu::offered.exchange(0);
        const int before = mobile_cpu::reduction.load();
        over = hot || median > 14 ? over + 1 : 0;
        spare = !hot && median < 11 ? spare + 1 : 0;
        int next = before;
        if (over >= 4 && before < capacity) ++next;
        if (spare >= 16 && before) --next;
        if (next != before) {
            mobile_cpu::reduction.store(next);
            SDL_Log("Search helper reduction per pool: %d (%.2f ms, thermal=%d)", next, median, int(hot));
            over = spare = 0;
        }
    }
};
} // namespace play
