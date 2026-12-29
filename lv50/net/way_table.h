#pragma once
// 組を運ぶ道の表（lv50/ways.bin）。
//
// 出た瞬間の組を、手ごとに一番早く次へ進める道（net/way_search.h）。盤（各列の高さと14段目の駒。浮いて残った物も）と置き方と、2つの時計の
// 全部を持つ。
// 時計は、game/timing.h の recordedRules で、quickDownDrag が 0 の物（アプリの対戦）と 32 の物（実機）。操作の列（1フレームに1つのボタン）も持つ。
// 置き方ごとに見ると、答えは道の近くの列の高さだけで決まり、同じ並びが何度も出るので、同じ並びを1つにまとめて4段の番号で引く。
#include "ai/route_table.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace juraic::net {

class WayTable {
public:
    // 列の状態：0〜13 は高さ、14 は13段と14段目の駒、15〜27 は高さ 0〜12 で、14段目に駒が浮いて残っている物（連鎖の後にできる）。
    // 3列目（11段まで）は、0〜11 と、浮いた駒のある 12〜23。
    static constexpr uint32_t STATES = 28, SPAWN_STATES = 24;
    static uint32_t stateOf(int x, int height, bool top) {
        if (x == DEATH_X) return uint32_t(height) + (top ? SPAWN_STATES / 2 : 0);
        return uint32_t(height) + (!top ? 0u : height == ROW_14 ? 1u : 15u);
    }
    static int heightOf(int x, uint32_t state) { return int(x == DEATH_X ? state % (SPAWN_STATES / 2) : state < 14 ? state : state == 14 ? ROW_14 : state - 15); }
    static bool topOf(int x, uint32_t state) { return state >= (x == DEATH_X ? SPAWN_STATES / 2 : 14u); }
    // 盤の番号（1列目が一番低い桁）を、右3列・3列目・2列目・1列目に分ける。
    static constexpr uint32_t LINE = STATES, BLOCK = LINE * STATES, ROW = BLOCK * SPAWN_STATES;
    static constexpr uint32_t HIGH = STATES * STATES * STATES, BLOCKS = ROW / BLOCK, LINES = BLOCK / LINE, BOARDS = HIGH * ROW;
    // 偽：表に無い盤（穴のある盤と、窒息した盤）。
    static bool boardIndex(const GameField& g, uint32_t& index) {
        uint16_t occ[W];
        g.f.occupied().columns(occ);
        uint32_t key = 0;
        for (int x = W; x-- > 0;) {
            const unsigned column = occ[x];
            const int height = std::popcount(column);
            if ((column & (column + 1)) || (x == DEATH_X && height > DEATH_Y)) return false;
            key = key * (x == DEATH_X ? SPAWN_STATES : STATES) + stateOf(x, height, g.row14[size_t(x)] != EMPTY);
        }
        index = key;
        return true;
    }
    static GameField boardOf(uint32_t index) {
        GameField g;
        for (int x = 0; x < W; ++x) {
            const uint32_t states = x == DEATH_X ? SPAWN_STATES : STATES, state = index % states;
            index /= states;
            for (int y = 0; y < heightOf(x, state); ++y) detail::putCell(g, x, y, GARBAGE);
            if (topOf(x, state)) g.row14[size_t(x)] = GARBAGE;
        }
        return g;
    }
    static constexpr char MAGIC[8] = {'L', 'V', '5', '0', 'W', 'A', 'Y', 'S'};
    static constexpr uint32_t VERSION = 4;
    static constexpr int CLOCKS = 2;                      // 時計の数。QUICK_DRAG：それぞれの quickDownDrag
    static constexpr int QUICK_DRAG[CLOCKS] = {0, 32};
    static constexpr int LOCK_WAIT = 1;                   // 着地の残りの最短（実機と同じ）
    static Timing clock(int k) {
        Timing t = ai::route::clockTiming(ai::route::Clock::Recorded);
        t.lockWait = LOCK_WAIT, t.quickDownDrag = QUICK_DRAG[k];
        return t;
    }

    struct Header {
        char magic[8];
        uint32_t version, rows, blocks, lines, values, probes, paths, buttons; // buttons：道のボタンの合計
        uint64_t digest; // この後ろの全部の印
    };
    static_assert(sizeof(Header) == 48);
    struct Values { // 着地の終わりまで（0：置けない）、固定までのフレームの数、下入力の点、操作の列の番号（1から。0：無い）
        int16_t end, lock, soft;
        uint16_t path;
        bool operator==(const Values&) const = default;
    };
    static_assert(sizeof(Values) == 8);
    struct Probe { // 開いた時に照らす見本
        uint32_t board, id, clock;
    };

    static uint64_t digestOf(const uint8_t* p, size_t n, uint64_t h = 1469598103934665603ull) {
        for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
        return h;
    }

    bool open(const std::filesystem::path& path, std::string& error) {
        loaded_ = false;
        std::ifstream in(path, std::ios::binary);
        const std::string name = path.filename().string();
        if (!in) return error = name + "：開けない", false;
        Header h{};
        if (!in.read(reinterpret_cast<char*>(&h), sizeof h)) return error = name + "：短すぎる", false;
        if (std::memcmp(h.magic, MAGIC, sizeof MAGIC) || h.version != VERSION) return error = name + "：この版の道の表ではない", false;
        constexpr uint32_t MOST = 1u << 16;
        if (h.rows > MOST || h.blocks > MOST || h.lines > MOST || h.values > MOST || h.probes > 4096 || h.paths >= MOST || h.buttons > MOST * 64)
            return error = name + "：大きさが合わない", false;
        uint64_t digest = digestOf(nullptr, 0);
        const auto take = [&](auto& part, size_t count) {
            part.resize(count);
            if (!count) return true;
            in.read(reinterpret_cast<char*>(part.data()), std::streamsize(count * sizeof part[0]));
            digest = digestOf(reinterpret_cast<const uint8_t*>(part.data()), size_t(in.gcount()), digest);
            return bool(in);
        };
        std::vector<uint8_t> frames;
        bool exact = take(top_, size_t(CLOCKS) * PLACEMENTS * HIGH) && take(rows_, size_t(h.rows) * BLOCKS) && take(blocks_, size_t(h.blocks) * LINES) &&
                     take(lines_, size_t(h.lines) * LINE) && take(values_, h.values) && take(probes_, h.probes) && take(frames, h.paths) && take(buttons_, h.buttons);
        // 余分な部分も印に含め、長さより先に破損を知らせる。
        uint8_t tail[4096];
        while (in) {
            in.read(reinterpret_cast<char*>(tail), sizeof tail);
            if (!in.gcount()) break;
            exact = false;
            digest = digestOf(tail, size_t(in.gcount()), digest);
        }
        if (in.bad() || digest != h.digest) return error = name + "：壊れている", false;
        if (!exact) return error = name + "：大きさが合わない", false;
        const auto below = [](const std::vector<uint16_t>& part, uint32_t limit) { return std::all_of(part.begin(), part.end(), [&](uint16_t v) { return v < limit; }); };
        if (!below(top_, h.rows) || !below(rows_, h.blocks) || !below(blocks_, h.lines) || !below(lines_, h.values)) return error = name + "：番号が合わない", false;
        starts_.reserve(frames.size() + 1);
        starts_.assign(1, 0);
        for (const uint8_t n : frames) starts_.push_back(starts_.back() + n);
        if (starts_.back() != buttons_.size()) return error = name + "：道の長さが合わない", false;
        for (const Values& v : values_)
            if ((v.end > 0) != (v.path > 0) || v.path > h.paths || (v.path && int(frames[size_t(v.path) - 1]) != v.lock)) return error = name + "：道の番号が合わない", false;
        for (const Probe& p : probes_)
            if (p.board >= BOARDS || p.id >= uint32_t(PLACEMENTS) || p.clock >= uint32_t(CLOCKS)) return error = name + "：見本の番号が合わない", false;
        return loaded_ = true;
    }
    bool loaded() const { return loaded_; }
    const Values& at(uint32_t board, int id, int clock) const {
        const uint32_t low = board % ROW, rest = low % BLOCK;
        const uint32_t row = top_[(size_t(clock) * PLACEMENTS + size_t(id)) * HIGH + board / ROW];
        const uint32_t block = rows_[size_t(row) * BLOCKS + low / BLOCK];
        const uint32_t line = blocks_[size_t(block) * LINES + rest / LINE];
        return values_[lines_[size_t(line) * LINE + rest % LINE]];
    }
    // 操作の列（v.path が0なら空）。
    std::vector<uint8_t> path(const Values& v) const {
        return v.path ? std::vector<uint8_t>(buttons_.begin() + starts_[size_t(v.path) - 1], buttons_.begin() + starts_[v.path]) : std::vector<uint8_t>{};
    }
    const std::vector<Probe>& probes() const { return probes_; }

private:
    std::vector<uint16_t> top_, rows_, blocks_, lines_; // [時計][置き方][右3列]、[行][3列目]、[塊][2列目]、[筋][1列目]
    std::vector<Values> values_;
    std::vector<Probe> probes_;
    std::vector<uint8_t> buttons_;
    std::vector<uint32_t> starts_;
    bool loaded_ = false;
};

} // namespace juraic::net
