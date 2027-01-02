#pragma once
// 空いているメモリー（どの処理も使っていないか、すぐに空けられる分）。
#include <algorithm>
#include <cstdint>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__linux__)
#include <fstream>
#include <string>
#endif

namespace play {
// バイトの数。分からない時は −1。
inline int64_t freeMemory() {
#ifdef _WIN32
    MEMORYSTATUSEX now{};
    now.dwLength = sizeof now;
    if (GlobalMemoryStatusEx(&now)) return int64_t(std::min(now.ullAvailPhys, now.ullAvailPageFile));
#elif defined(__APPLE__)
    const mach_port_t host = mach_host_self();
    vm_statistics64_data_t now{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    vm_size_t page = 0;
    const bool known = host_page_size(host, &page) == KERN_SUCCESS && host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&now), &count) == KERN_SUCCESS;
    mach_port_deallocate(mach_task_self(), host);
    if (known) return (int64_t(now.free_count) + int64_t(now.inactive_count)) * int64_t(page); // （しばらく使われていない分 inactive は、要る時に空く）
#elif defined(__linux__)
    std::ifstream in("/proc/meminfo");
    for (std::string name, unit; in >> name;) {
        int64_t kilobytes = 0;
        if (!(in >> kilobytes)) break;
        std::getline(in, unit);
        if (name == "MemAvailable:") return kilobytes * 1024;
    }
#endif
    return -1;
}
} // namespace play
