#pragma once
#include "english.h"
// The mode in which Juraic plays 2P of the real game (play/realgame_win.h), the Windows build: the pad Juraic presses
// the real game's buttons with. An Xbox 360 pad of the driver ViGEmBus (installed by the person; this program carries
// only its client, ViGEmClient, third_party/), plugged in by the mode and pulled out when the mode is left or the
// program ends. This program does not read it as a pad of its own (Pads::skipXInput).
#include "../game/control.h"
#include "../core/diagnostic_trace.h"
#include <windows.h>
#include <ViGEm/Client.h>
#include <atomic>
#include <mutex>
#include <string>

namespace play {

class VirtualPad {
public:
    VirtualPad() = default;
    VirtualPad(const VirtualPad&) = delete;
    VirtualPad& operator=(const VirtualPad&) = delete;
    ~VirtualPad() { stop(); }

    // Plugs the pad in. False, with the reason in `error`, when it cannot be.
    bool start(std::wstring& error) {
        stop();
        client = vigem_alloc();
        if (!client) return error = ui::tr(L"仮想パッドを作成できません（メモリ不足）"), false;
        VIGEM_ERROR e = vigem_connect(client);
        if (e == VIGEM_ERROR_BUS_NOT_FOUND)
            return stop(),
                   error = ui::tr(
                       L"ViGEmBus ドライバーがインストールされていません（インストール後に、もう一度選択してください）"),
                   false;
        if (!VIGEM_SUCCESS(e))
            return stop(), error = ui::tr(L"ViGEmBus ドライバーに接続できません（") + code(e) + ui::tr(L"）"), false;
        pad = vigem_target_x360_alloc();
        if (!pad) return stop(), error = ui::tr(L"仮想パッドを作成できません"), false;
        e = vigem_target_add(client, pad);
        if (!VIGEM_SUCCESS(e)) return stop(), error = ui::tr(L"仮想パッドを接続できません（") + code(e) + ui::tr(L"）"), false;
        added = true;
        findSlot(GetTickCount64());
        last = 0xFFFF;
        press(0);
        return true;
    }
    void stop() {
        if (client && pad && added) {
            XUSB_REPORT report{};
            vigem_target_x360_update(client, pad, report); // (nothing held as it goes)
            vigem_target_remove(client, pad);
        }
        if (pad) vigem_target_free(pad);
        if (client) {
            vigem_disconnect(client);
            vigem_free(client);
        }
        client = nullptr, pad = nullptr, added = false, slot = -1;
    }
    bool running() const { return added; }
    // The buttons the pad holds now (XUSB_GAMEPAD_*).
    USHORT heldButtons() const { return last == 0xFFFF ? 0 : last; }
    // The number XInput gives the pad (-1: not known).
    int xinputSlot() const { return slot.load(); }
    // The number asked again while it is not known: a pad just plugged in may take time to be given one.
    void retryXInputSlot(ULONGLONG now) {
        const std::lock_guard<std::mutex> one(setting);
        retrySlotLocked(now);
    }

    // Holds the buttons of the game (game/control.h Button bits: the directions on the cross, a turn to the right on A and
    // one to the left on B; when the real game turns the other way round the driver sends the other turn:
    // realgame::Driver::turnsSwapped).
    bool press(uint8_t buttons) {
        unsigned b = 0;
        if (buttons & juraic::BTN_LEFT) b |= XUSB_GAMEPAD_DPAD_LEFT;
        if (buttons & juraic::BTN_RIGHT) b |= XUSB_GAMEPAD_DPAD_RIGHT;
        if (buttons & juraic::BTN_DOWN) b |= XUSB_GAMEPAD_DPAD_DOWN;
        if (buttons & juraic::BTN_CW) b |= XUSB_GAMEPAD_A;
        if (buttons & juraic::BTN_CCW) b |= XUSB_GAMEPAD_B;
        return hold(USHORT(b));
    }
    // Holds buttons of the pad as they are (XUSB_GAMEPAD_*): for pressing through the menus of the real game by hand.
    // false: the pad is not plugged in, or the report was not sent.
    bool hold(USHORT buttons) {
        // (the thread that plays by the pictures and the one that plays by the memory may both set the pad)
        const std::lock_guard<std::mutex> one(setting);
        retrySlotLocked(GetTickCount64());
        const auto diagnosticBegin=juraic::inputdiag::clock();const auto previous=heldButtons();
        if (!added || buttons == last) {
            juraic::inputdiag::trace.emit(juraic::inputdiag::PAD,{buttons,previous,heldButtons(),added?0:3,0,diagnosticBegin,juraic::inputdiag::clock()});return added;}
        XUSB_REPORT report{};
        report.wButtons = buttons;
        const auto diagnosticResult=vigem_target_x360_update(client,pad,report);
        // (a report not sent leaves what the pad holds unknown: the next one asked for is sent, whatever it is)
        last = VIGEM_SUCCESS(diagnosticResult) ? buttons : USHORT(0xFFFF);
        juraic::inputdiag::trace.emit(juraic::inputdiag::PAD,{buttons,previous,heldButtons(),VIGEM_SUCCESS(diagnosticResult)?1:2,
            int64_t(diagnosticResult),diagnosticBegin,juraic::inputdiag::clock()});
        return VIGEM_SUCCESS(diagnosticResult);
    }

private:
    PVIGEM_CLIENT client = nullptr;
    PVIGEM_TARGET pad = nullptr;
    bool added = false;
    std::atomic<int> slot{-1};
    ULONGLONG nextSlotQuery = 0;
    USHORT last = 0xFFFF;
    std::mutex setting;

    void findSlot(ULONGLONG now) {
        nextSlotQuery = now + 250;
        ULONG index = 0;
        if (VIGEM_SUCCESS(vigem_target_x360_get_user_index(client, pad, &index)) && index < 4)
            slot = int(index);
    }
    void retrySlotLocked(ULONGLONG now) {
        if (added && slot.load() < 0 && now >= nextSlotQuery) findSlot(now);
    }

    static std::wstring code(VIGEM_ERROR e) {
        wchar_t text[16];
        swprintf_s(text, L"%08X", unsigned(e));
        return text;
    }
};

} // namespace play
