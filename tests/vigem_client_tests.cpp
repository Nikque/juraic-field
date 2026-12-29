// Tests of the client of the driver ViGEmBus (third_party/ViGEmClient), which the mode of the real game plugs its pad in
// with (play/realgame_pad_win.h: vigem_alloc, vigem_connect, ..., vigem_disconnect, vigem_free each time). The driver is
// not called (vigem_connect is left out: it can wait on the machine's devices): a client allocated, disconnected and
// freed again and again keeps no handle - vigem_disconnect leaves the client the event vigem_free closes. With a driver
// made up here: a pad plugged in that does not get ready is unplugged again, and the call tells that it failed; the next
// one plugged in at once leaves no pad without an owner - the driver has one when the serial number of a pad still going
// is plugged in again. (Left in, it took the first number of the pads, and the game read no other.) A pad that gets ready
// late is plugged in.
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <set>

static std::set<unsigned long> plugged, going; // the serial numbers of the pads in, and of those just unplugged
static DWORD asked = 0;
static unsigned long serial = 0;
static BOOL madeUpControl(HANDLE, DWORD code, LPVOID in, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED) {
    asked = code;
    serial = static_cast<unsigned long*>(in)[1]; // (every request begins with its size and the serial number)
    return SetLastError(ERROR_IO_PENDING), FALSE;
}
static BOOL madeUpResult(HANDLE, LPOVERLAPPED, LPDWORD, BOOL);
#define DeviceIoControl madeUpControl
#define GetOverlappedResult madeUpResult
#include "../third_party/ViGEmClient/src/ViGEmClient.cpp"
#undef GetOverlappedResult
#undef DeviceIoControl

static int waitsLost = 0; // the waits for a pad to get ready that fail (-1: all)
static int waitCalls = 0;
static DWORD waitFailCode = ERROR_SEM_TIMEOUT;
static BOOL madeUpResult(HANDLE, LPOVERLAPPED, LPDWORD, BOOL) {
    if (asked == IOCTL_VIGEM_PLUGIN_TARGET) {
        if (!plugged.count(serial) && !going.count(serial)) return plugged.insert(serial), TRUE;
        plugged.insert(serial); // (one still going stays in for good, and the request fails)
        return SetLastError(ERROR_INVALID_PARAMETER), FALSE;
    }
    if (asked == IOCTL_VIGEM_UNPLUG_TARGET) return plugged.erase(serial), going.insert(serial), TRUE;
    if (asked == IOCTL_VIGEM_WAIT_DEVICE_READY) {
        ++waitCalls;
        if (!waitsLost) return TRUE;
        if (waitsLost > 0) --waitsLost;
        return SetLastError(waitFailCode), FALSE;
    }
    return SetLastError(ERROR_SEM_TIMEOUT), FALSE;
}

// A pad plugged in with the driver made up above: whether the call says that it is in, and the pads left in after it.
static bool plug(int lost, int& left, DWORD code = ERROR_SEM_TIMEOUT, unsigned long* assigned = nullptr) {
    waitsLost = lost, waitCalls = 0, waitFailCode = code;
    const PVIGEM_CLIENT client = vigem_alloc();
    const PVIGEM_TARGET target = vigem_target_x360_alloc();
    client->hBusDevice = reinterpret_cast<HANDLE>(LONG_PTR(1));
    const bool in = VIGEM_SUCCESS(vigem_target_add(client, target));
    if (assigned) *assigned = target->SerialNo;
    left = int(plugged.size());
    client->hBusDevice = INVALID_HANDLE_VALUE;
    vigem_target_free(target);
    vigem_free(client);
    return in;
}

static void cycle() {
    const PVIGEM_CLIENT client = vigem_alloc();
    if (!client) return;
    vigem_disconnect(client);
    vigem_free(client);
}

int main() {
    for (int i = 0; i < 10; ++i) cycle(); // (what the first calls keep for good)
    DWORD before = 0, after = 0;
    GetProcessHandleCount(GetCurrentProcess(), &before);
    constexpr int CYCLES = 1000;
    for (int i = 0; i < CYCLES; ++i) cycle();
    GetProcessHandleCount(GetCurrentProcess(), &after);
    const long kept = long(after) - long(before);
    std::printf("%d clients allocated, disconnected and freed: %ld handles more than before\n", CYCLES, kept);
    if (kept > 20) {
        std::printf("FAILED: a client disconnected and freed keeps a handle\n");
        return 1;
    }
    int left = 0;
    unsigned long firstSerial = 0;
    const unsigned long wantFirst = (((GetCurrentProcessId() >> 2) ^ GetCurrentProcessId()) % 8) + 1;
    if (!plug(0, left, ERROR_SEM_TIMEOUT, &firstSerial) || left != 1 || firstSerial != wantFirst)
        return std::printf("FAILED: first serial %lu != pid start %lu (left %d)\n", firstSerial, wantFirst, left), 1;
    plugged.clear();
    bool in = plug(1, left);
    if (!in || left != 1) return std::printf("FAILED: a pad that gets ready late: told as in %d, left in %d\n", in, left), 1;
    plugged.clear();
    in = plug(1, left, 0x12345);
    if (!in || left != 1 || waitCalls != 2) return std::printf("FAILED: unknown error code did not retry (in %d, calls %d)\n", in, waitCalls), 1;
    // Unrecoverable errors stop waiting immediately instead of spinning for 4 seconds.
    for (const DWORD fatal : {DWORD(ERROR_NOT_SUPPORTED), DWORD(ERROR_ACCESS_DENIED)}) {
        plugged.clear();
        const ULONGLONG t0 = GetTickCount64();
        in = plug(-1, left, fatal);
        const ULONGLONG ms = GetTickCount64() - t0;
        if (in || left || waitCalls != 1 || ms > 500)
            return std::printf("FAILED: fatal error %lu did not stop immediately (in %d, left %d, calls %d, %llu ms)\n", fatal, in, left, waitCalls, (unsigned long long)ms), 1;
    }
    plugged.clear();
    in = plug(-1, left);
    if (in || left) return std::printf("FAILED: a pad that does not get ready: told as in %d, left in %d\n", in, left), 1;
    in = plug(0, left);
    if (!in || left != 1) return std::printf("FAILED: a pad plugged in as the one before goes: told as in %d, left in %d\n", in, left), 1;
    std::printf("vigem client tests passed\n");
    return 0;
}
