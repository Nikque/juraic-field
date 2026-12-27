#pragma once
// Lv50 に、決まった量だけ読ませる（窓を出さない確かめ：どの PC でも同じ手になる）。
#include "real/think_room.h"
#include <condition_variable>
#include <mutex>

namespace fake {
namespace room = juraic::net::room;

struct Gate {
    std::mutex m;
    std::condition_variable cv;
    room::ThinkRoom* room = nullptr;
    uint64_t serial = 0, seen = 0, allowed = 0;
    bool closed = false, parked = false;
    // 考えるスレッドのループの頭。渡した試行を使い切ったら、次の grant まで止まる。
    void atLoop() {
        std::unique_lock<std::mutex> l(m);
        while (!closed) {
            if (room && (room->counts().trials < allowed || seen != serial)) break;
            parked = true;
            cv.notify_all();
            cv.wait(l);
        }
        seen = serial, parked = false;
    }
    void grant(room::ThinkRoom& r, uint64_t trials) {
        std::unique_lock<std::mutex> l(m);
        room = &r;
        allowed = r.counts().trials + trials;
        ++serial;
        parked = false;
        r.resume();
        cv.notify_all();
        while (!closed && !(parked && seen == serial && r.counts().trials >= allowed) && !r.idle()) cv.wait_for(l, std::chrono::milliseconds(2));
        allowed = r.counts().trials; // 使い残し（根を読み終わった時）を捨てる。残すと、次の根を grant の前に読み進めて、結果が毎回変わる
    }
    void close() {
        std::lock_guard<std::mutex> l(m);
        closed = true;
        cv.notify_all();
    }
};
} // namespace fake
