#include "../play/memory/primary_timing14.h"
#include "../tools/realgame_fall_check.h"
#include "../tools/realgame_replay_drive.h"
#include <cstdio>
#include <string>

using namespace play::realgame;

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* name) {
        if (!ok) {
            std::printf("FAIL %s\n", name);
            ++failures;
        }
    };
    {
        RecordDriveSpans plain;
        plain.line("lag 5 to begin with");
        check(plain.drove(-1) && plain.drove(100), "legacy picture record");
        RecordDriveSpans spans;
        spans.line("-1 the AI plays 2P by the memory first: the ways over soonest (cancels), delay 0");
        spans.line("100 the memory is not read (bound) and 2P has a pair in its hands: the driver of the pictures takes over (seat read 9 us ago)");
        spans.line("105 the memory is read again: the play by the memory first goes on");
        check(!spans.drove(-1) && !spans.drove(99) && spans.drove(100) && spans.drove(104) && !spans.drove(105),
              "picture drive starts at takeover and ends at handback");
        spans.line("110 the memory is not read (bound) and 2P has a pair in its hands: the driver of the pictures takes over (seat read 9 us ago)");
        spans.line("150 the AI stops");
        spans.line("160 the AI plays 2P by the memory first: the straight ways, delay 0");
        spans.line("170 the memory is not read (bound) and 2P has a pair in its hands: the driver of the pictures takes over (seat read 9 us ago)");
        check(spans.drove(149) && !spans.drove(150) && !spans.drove(165) && spans.drove(170) && spans.drove(400),
              "stop closes the interval; takeover without handback extends through the record");
        spans.line("450 the AI stops");
        spans.line("500 the AI plays 2P: lag 3");
        spans.line("950 the AI plays 2P by the memory first: the straight ways, delay 0");
        check(!spans.drove(499) && spans.drove(500) && spans.drove(949) && !spans.drove(950),
              "picture-only start and later memory-first start");
    }
    {
        std::string digits = "010000" + std::string(36, '0');
        for (int row = 0; row < 7; ++row) digits += "110000";
        juraic::GameField field;
        check(recordedField(digits, field) && field.row14[1] == 1 && field.f.get(0, 0) == 1 &&
                  field.f.get(1, 6) == 1 && field.f.get(1, 7) == 0, "decode the field with the 14th row first");
        const auto timing = primaryTiming14(true);
        const int columns[juraic::W]{7, 9, 0, 0, 0, 0};
        const int heights[juraic::W]{7, 7, 0, 0, 0, 0}, placed[juraic::W]{0, 1, 0, 0, 0, 0};
        const auto fall = recordedFall(field, columns, 1, timing);
        check(fall.frames == timing.garbageFrames(heights, placed, 1) && !fall.landsNothing,
              "use the height below the 14th row");
        const int same[juraic::W]{7, 8, 0, 0, 0, 0};
        const auto empty = recordedFall(field, same, 2, timing);
        check(empty.frames == timing.emptyDrop[2] && empty.landsNothing, "count the 14th row among pieces already on the field");
        check(!recordedField("12", field) && !recordedField(std::string(84, '7'), field), "reject an invalid board");
        check(matchFall(100, 100, 0) == FallMatch::Exact && matchFall(99, 100, 0) == FallMatch::Off &&
                  matchFall(99, 100, 1) == FallMatch::StartUnread && matchFall(97, 100, 2) == FallMatch::Off &&
                  matchFall(101, 100, 3) == FallMatch::Off, "classify an early pair only within the gap before the fall");
    }
    return failures ? 1 : 0;
}
