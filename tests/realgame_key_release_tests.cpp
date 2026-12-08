// The keys of the real game's buttons (play/realgame_keys_win.h) let go as the keys stop, with the system's input
// replaced here: a key the system did not take as let go is let go the next time the keys are begun, before anything
// else is sent. No window is made and no key is sent: the desktop's window stands for the real game's.
#include "../play/realgame_keys_win.h"
#include <cstdio>
#include <vector>

static int failures = 0, checks = 0;
static void check(bool ok, const char* what) {
    ++checks;
    if (!ok) ++failures, std::printf("FAILED: %s\n", what);
}

static HWND foreground = nullptr;
static bool acceptAll = true;
static std::vector<INPUT> attempted;
static HWND WINAPI testForeground() { return foreground; }
static UINT WINAPI testSend(UINT count, LPINPUT input, int) {
    attempted.insert(attempted.end(), input, input + count);
    return acceptAll ? count : 0;
}

static bool letGo(const std::vector<INPUT>& inputs, size_t at, int key) {
    return at < inputs.size() && inputs[at].type == INPUT_KEYBOARD && inputs[at].ki.wScan == play::KeySender::scanOf(key) &&
           (inputs[at].ki.dwFlags & KEYEVENTF_KEYUP) != 0;
}

int main() {
    const HWND game = GetDesktopWindow();
    foreground = game;
    play::KeySender keys(testForeground, testSend, [](HWND) { return FALSE; });
    std::wstring error;
    check(keys.start(game, L"", play::KeySender::SCAN, error), "the keys are not begun");
    const int left = keys.keys.left, right = keys.keys.right;
    check(keys.hold({left}) && keys.held()[size_t(left)], "the left is not held");
    // The system takes nothing as the keys stop: the left stays down for the whole system.
    acceptAll = false, attempted.clear();
    keys.stop();
    check(letGo(attempted, 0, left), "the left is not let go as the keys stop");
    // Begun again, the system taking the keys: the left is let go first, then the right is pressed.
    acceptAll = true, attempted.clear();
    check(keys.start(game, L"", play::KeySender::SCAN, error), "the keys are not begun again");
    const size_t before = attempted.size();
    check(before == 1 && letGo(attempted, 0, left), "a left not taken as let go is not let go as the keys are begun again");
    check(keys.hold({right}) && attempted.size() == before + 1 && !letGo(attempted, before, right) &&
              attempted[before].ki.wScan == play::KeySender::scanOf(right),
          "after the left let go, the right is not pressed alone");
    // Taken at once: nothing is sent again.
    keys.hold({});
    attempted.clear();
    keys.stop();
    check(keys.start(game, L"", play::KeySender::SCAN, error) && attempted.empty(), "keys let go are let go again");
    keys.stop();
    if (failures) return std::printf("%d of %d checks failed\n", failures, checks), 1;
    std::printf("keys not taken as let go are let go again (%d checks)\n", checks);
    return 0;
}
