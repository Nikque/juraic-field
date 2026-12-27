#pragma once

#include <charconv>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

namespace play::realgame {

// Picture driver intervals in events.txt, used when a pad record has no send timing.
class RecordDriveSpans {
public:
    void line(std::string_view text) {
        const auto space = text.find(' ');
        if (space == text.npos || space == 0) return;
        int64_t at;
        const auto end = text.data() + space;
        const auto frame = std::from_chars(text.data(), end, at);
        if (frame.ec != std::errc{} || frame.ptr != end) return;
        const auto event = text.substr(space + 1);
        if (event.starts_with("the AI plays 2P by the memory first:")) {
            memoryFirst_ = true;
            close(at);
        } else if (event.starts_with("the AI plays 2P:")) {
            memoryFirst_ = false;
            open(at);
        } else if (event == "the AI stops") {
            memoryFirst_ = false;
            close(at);
        } else if (memoryFirst_ && event.starts_with("the memory is not read (") &&
                   event.find(" and 2P has a pair in its hands: the driver of the pictures takes over (") != event.npos) {
            open(at);
        } else if (memoryFirst_ && event == "the memory is read again: the play by the memory first goes on") {
            close(at);
        }
    }

    bool drove(int64_t frame) const {
        for (const auto& span : spans_)
            if (span.from <= frame && frame < span.to) return true;
        return false;
    }

private:
    struct Span { int64_t from, to; };
    static constexpr auto openEnd = std::numeric_limits<int64_t>::max();
    // Older picture records have no start event.
    std::vector<Span> spans_{{std::numeric_limits<int64_t>::min(), openEnd}};
    bool memoryFirst_ = false;

    void open(int64_t at) {
        if (spans_.back().to != openEnd) spans_.push_back({at, openEnd});
    }
    void close(int64_t at) {
        if (spans_.back().to == openEnd) spans_.back().to = at;
    }
};

} // namespace play::realgame
