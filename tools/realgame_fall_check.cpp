// Compares the observed next-pair frame with the garbage fall computed from a 2P primary-play.tsv.
#include "realgame_fall_check.h"
#include "../play/memory/primary_play14.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::vector<std::string_view> split(std::string_view line, char separator) {
    std::vector<std::string_view> cells;
    while (true) {
        const auto next = line.find(separator);
        cells.push_back(line.substr(0, next));
        if (next == line.npos) return cells;
        line.remove_prefix(next + 1);
    }
}

long long number(std::string_view cell) {
    if (cell.empty()) return -1;
    long long value;
    const auto end = cell.data() + cell.size();
    const auto result = std::from_chars(cell.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end ? value : -1;
}

struct Fall {
    long long from = -1, due = -1, unread = 0;
    int taken = 0, frames = 0;
    bool landsNothing = false;
};

struct Counts {
    long exact = 0, startUnread = 0, landsNothing = 0, off = 0, notReckoned = 0, unended = 0;
};

} // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::fprintf(stderr, "realgame_fall_check <primary-play.tsv> [from round]\n");
        return 2;
    }
    const long long fromRound = argc == 3 ? number(argv[2]) : 1;
    std::ifstream in(argv[1]);
    std::string line;
    if (fromRound < 1 || !std::getline(in, line)) {
        std::fprintf(stderr, "cannot read the record or the starting round\n");
        return 2;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto head = split(line, '\t');
    std::array<size_t, 8> columns{};
    const std::array<std::string_view, 8> names{"tick", "pairs", "operating", "active", "phase", "chain", "tray_confirmed", "columns"};
    for (size_t i = 0; i < names.size(); ++i) {
        const auto found = std::find(head.begin(), head.end(), names[i]);
        if (found == head.end()) {
            std::fprintf(stderr, "missing column: %s\n", names[i].data());
            return 2;
        }
        columns[i] = size_t(found - head.begin());
    }
    const auto boardColumn = std::find(head.begin(), head.end(), "field");
    if (boardColumn == head.end()) {
        std::fprintf(stderr, "missing column: field\n");
        return 2;
    }
    const size_t board = size_t(boardColumn - head.begin());
    const juraic::Timing timing = play::realgame::primaryTiming14(true);
    const int quietFrames = play::realgame::PrimaryObserver14{}.quietFrames;
    juraic::GameField field;
    bool fieldKnown = false;
    long long round = 1, lastTick = -1, lastPairs = -1;
    int confirmedWas = -1;
    Fall fall;
    Counts counts;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto row = split(line, '\t');
        const auto cell = [&row](size_t col) { return col < row.size() ? row[col] : std::string_view{}; };
        const auto [tickCol, pairsCol, opCol, activeCol, phaseCol, chainCol, confirmedCol, countsCol] = columns;
        const auto tick = number(cell(tickCol)), pairs = number(cell(pairsCol)), operating = number(cell(opCol));
        if (tick < 0 || pairs < 0 || (operating != 0 && operating != 1)) continue;
        if (tick < lastTick || pairs < lastPairs) {
            ++round;
            if (fall.from >= 0) ++counts.unended;
            fall = {};
            lastTick = lastPairs = -1;
            confirmedWas = -1;
        }
        // The writer compresses identical boards even across a round boundary.
        if (cell(board) != "=") fieldKnown = play::realgame::recordedField(cell(board), field);
        const auto tray = number(cell(confirmedCol));
        const int confirmed = tray >= 0 && tray <= std::numeric_limits<int>::max() ? int(tray) : -1;
        if (round >= fromRound) {
            if (fall.from >= 0 && pairs != lastPairs) {
                ++counts.unended;
                fall = {};
            }
            if (operating && fall.from >= 0) {
                if (fall.landsNothing) ++counts.landsNothing;
                else if (fall.due < 0) ++counts.notReckoned;
                else {
                    const auto match = play::realgame::matchFall(tick, fall.due, fall.unread);
                    if (match == play::realgame::FallMatch::Exact) ++counts.exact;
                    else {
                        const bool startUnread = match == play::realgame::FallMatch::StartUnread;
                        if (startUnread) ++counts.startUnread;
                        else ++counts.off;
                        std::printf("%s: round %lld, fall from %lld (%lld frames unread before it), %d frames reckoned, "
                                    "next pair seen at %lld, reckoned %lld\n",
                                    startUnread ? "start unread" : "off", round, fall.from, fall.unread, fall.frames, tick, fall.due);
                    }
                }
                fall = {};
            } else if (!operating && number(cell(activeCol)) == 1 && number(cell(phaseCol)) == 10 && number(cell(chainCol)) == 0) {
                if (fall.from < 0) {
                    fall.from = tick;
                    fall.unread = lastTick >= 0 ? std::max(0LL, tick - lastTick - 1) : 0;
                    fall.taken = confirmedWas >= 0 && confirmed >= 0 ? confirmedWas - confirmed : 0;
                }
                if (fall.due < 0 && fieldKnown) {
                    const auto counted = split(cell(countsCol), '.');
                    if (counted.size() == juraic::W) {
                        int pieces[juraic::W];
                        bool known = true;
                        for (int x = 0; x < juraic::W; ++x) {
                            const auto count = number(counted[size_t(x)]);
                            known &= count >= 0 && count <= 14;
                            pieces[x] = int(count >= 0 && count <= 14 ? count : 0);
                        }
                        if (known) {
                            const auto result = play::realgame::recordedFall(field, pieces, fall.taken, timing);
                            fall.landsNothing = result.landsNothing;
                            if (result.frames > 0) {
                                fall.frames = result.frames;
                                fall.due = fall.from + fall.frames - 1 + quietFrames;
                            }
                        }
                    }
                }
            }
        }
        lastTick = tick;
        lastPairs = pairs;
        confirmedWas = confirmed;
    }
    if (in.bad()) {
        std::fprintf(stderr, "error reading the record\n");
        return 2;
    }
    if (fall.from >= 0) ++counts.unended;
    const long ended = counts.exact + counts.startUnread + counts.landsNothing + counts.off + counts.notReckoned;
    std::printf("2P: falls ended by a pair %ld: as reckoned %ld, begun in frames unread %ld, put nothing on the field %ld, "
                "off %ld, not reckoned %ld; falls not ended %ld\n",
                ended, counts.exact, counts.startUnread, counts.landsNothing, counts.off, counts.notReckoned, counts.unended);
    return 0;
}
