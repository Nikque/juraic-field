#pragma once
// 組を運ぶ道の表（lv50/ways.bin、約1MB）。
//
// 中身は ai/route_table.h の2つの表 fastest-recorded.jrt・straight-recorded.jrt（合わせて約800MB）と同じ答え。置き方ごとに見ると、答えは道の
// 近くの列の高さだけで決まり、同じ並びが何度も出るので、同じ並びを1つにまとめて4段の番号で引く。作るのは tools/lv50_ways_gen.cpp で、
// 作った後に全部の盤と置き方を元の表と比べる。
#include "ai/route_table.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace juraic::net {

class WayTable {
public:
    // 盤の番号（ai::route::boardIndex）を、右3列・3列目・2列目・1列目に分ける。
    static constexpr uint32_t LINE = ai::route::STATES, BLOCK = LINE * ai::route::STATES, ROW = BLOCK * ai::route::SPAWN_STATES;
    static constexpr uint32_t HIGH = ai::route::BOARDS / ROW, BLOCKS = ROW / BLOCK, LINES = BLOCK / LINE;
    static_assert(HIGH * ROW == ai::route::BOARDS);
    static constexpr char MAGIC[8] = {'L', 'V', '5', '0', 'W', 'A', 'Y', 'S'};

    struct Header {
        char magic[8];
        uint32_t version, rows, blocks, lines, values, probes;
        uint64_t digest; // この後ろの全部の印
    };
    static_assert(sizeof(Header) == 40);
    struct Values { // 最速の道（end 0：無い）と、まっすぐの道（frames 0：置けない）
        int16_t end, lock, soft, frames, held, rested;
        bool operator==(const Values&) const = default;
    };
    static_assert(sizeof(Values) == 12);
    struct Probe { // 開いた時に探し直して照らす見本
        uint32_t board, id;
    };

    static uint64_t digestOf(const uint8_t* p, size_t n) {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
        return h;
    }

    bool open(const std::filesystem::path& path, std::string& error) {
        loaded_ = false;
        std::ifstream in(path, std::ios::binary);
        const std::string name = path.filename().string();
        if (!in) return error = name + "：開けない", false;
        std::vector<char> all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Header h{};
        if (all.size() < sizeof h) return error = name + "：短すぎる", false;
        std::memcpy(&h, all.data(), sizeof h);
        if (std::memcmp(h.magic, MAGIC, sizeof MAGIC) || h.version != 1) return error = name + "：道の表ではない", false;
        constexpr uint32_t MOST = 1u << 16;
        if (h.rows > MOST || h.blocks > MOST || h.lines > MOST || h.values > MOST || h.probes > 4096) return error = name + "：大きさが合わない", false;
        const char* at = all.data() + sizeof h;
        size_t left = all.size() - sizeof h;
        if (digestOf(reinterpret_cast<const uint8_t*>(at), left) != h.digest) return error = name + "：壊れている", false;
        const auto take = [&](auto& part, size_t count) {
            const size_t bytes = count * sizeof part[0];
            if (left < bytes) return false;
            part.resize(count);
            std::memcpy(part.data(), at, bytes);
            at += bytes, left -= bytes;
            return true;
        };
        if (!take(top_, size_t(PLACEMENTS) * HIGH) || !take(rows_, size_t(h.rows) * BLOCKS) || !take(blocks_, size_t(h.blocks) * LINES) ||
            !take(lines_, size_t(h.lines) * LINE) || !take(values_, h.values) || !take(probes_, h.probes) || left)
            return error = name + "：大きさが合わない", false;
        const auto below = [](const std::vector<uint16_t>& part, uint32_t limit) { return std::all_of(part.begin(), part.end(), [&](uint16_t v) { return v < limit; }); };
        if (!below(top_, h.rows) || !below(rows_, h.blocks) || !below(blocks_, h.lines) || !below(lines_, h.values)) return error = name + "：番号が合わない", false;
        for (const Probe& p : probes_)
            if (p.board >= ai::route::BOARDS || p.id >= uint32_t(PLACEMENTS)) return error = name + "：見本の番号が合わない", false;
        return loaded_ = true;
    }
    bool loaded() const { return loaded_; }
    const Values& at(uint32_t board, int id) const {
        const uint32_t low = board % ROW, rest = low % BLOCK;
        const uint32_t row = top_[size_t(id) * HIGH + board / ROW];
        const uint32_t block = rows_[size_t(row) * BLOCKS + low / BLOCK];
        const uint32_t line = blocks_[size_t(block) * LINES + rest / LINE];
        return values_[lines_[size_t(line) * LINE + rest % LINE]];
    }
    const std::vector<Probe>& probes() const { return probes_; }

private:
    std::vector<uint16_t> top_, rows_, blocks_, lines_; // [置き方][右3列]、[行][3列目]、[塊][2列目]、[筋][1列目]
    std::vector<Values> values_;
    std::vector<Probe> probes_;
    bool loaded_ = false;
};

} // namespace juraic::net
