#pragma once
// 組を運ぶ道の表（lv50/ways.bin）。
//
// 出た瞬間の組を、手ごとに一番早く次へ進める道（net/way_search.h）。盤（各列の高さと14段目の駒。浮いて残った物も）と置き方と、2つの時計の
// 全部を持つ。
// 時計は、game/timing.h の recordedRules で、quickDownDrag が 0 の物（アプリの対戦）と 32 の物（実機）。操作の列（1フレームに1つのボタン）も持つ。
// 置き方ごとに見ると、答えは道の近くの列の高さだけで決まり、同じ並びが何度も出るので、同じ並びを1つにまとめて5段の番号で引く。
#include "../../ai/route_table.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace juraic::net {

template<bool Flat>
class BasicWayTable {
public:
    // 列の状態：0〜13 は高さ、14 は13段と14段目の駒、15〜27 は高さ 0〜12 で、14段目に駒が浮いて残っている物（連鎖の後にできる）。
    // 3列目（11段まで）は、0〜11 と、浮いた駒のある 12〜23。
    static constexpr uint32_t STATES = Flat ? 15 : 28, SPAWN_STATES = Flat ? 12 : 24;
    static uint32_t stateOf(int x, int height, bool top) {
        if constexpr (Flat) return uint32_t(height) + (top && height == ROW_14);
        if (x == DEATH_X) return uint32_t(height) + (top ? SPAWN_STATES / 2 : 0);
        return uint32_t(height) + (!top ? 0u : height == ROW_14 ? 1u : 15u);
    }
    static int heightOf(int x, uint32_t state) {
        if (x == DEATH_X) return int(Flat ? state : state % (SPAWN_STATES / 2));
        return int(state < 14 ? state : state == 14 ? ROW_14 : state - 15);
    }
    static bool topOf(int x, uint32_t state) {
        return state >= (x == DEATH_X && !Flat ? SPAWN_STATES / 2 : 14u);
    }
    // 盤の番号（1列目が一番低い桁）を、右3列・3列目・2列目・1列目に分ける。
    static constexpr uint32_t LINE = STATES, BLOCK = LINE * STATES, ROW = BLOCK * SPAWN_STATES;
    static constexpr uint32_t HIGH = STATES * STATES * STATES, BLOCKS = ROW / BLOCK, LINES = BLOCK / LINE, BOARDS = HIGH * ROW;
    // Pack column states in five bits each, starting with the leftmost column.
    static constexpr int DIGIT = 5;
    static uint32_t digit(uint32_t key, int x) { return key >> (DIGIT * x) & 31; }
    static bool boardKey(const GameField& g, uint32_t& key) {
        uint16_t occ[W];
        g.f.occupied().columns(occ);
        uint32_t k = 0;
        for (int x = W; x-- > 0;) {
            const unsigned column = occ[x];
            const int height = std::popcount(column);
            if ((column & (column + 1)) || (x == DEATH_X && height > DEATH_Y)) return false;
            if constexpr (Flat) {
                if (g.row14[size_t(x)] != EMPTY && height != ROW_14) return false;
            }
            k = k << DIGIT | stateOf(x, height, g.row14[size_t(x)] != EMPTY);
        }
        key = k;
        return true;
    }
    static uint32_t keyOf(uint32_t index) {
        uint32_t key = 0;
        for (int x = 0; x < W; ++x) {
            const uint32_t states = x == DEATH_X ? SPAWN_STATES : STATES;
            key |= index % states << (DIGIT * x), index /= states;
        }
        return key;
    }
    static bool boardIndex(const GameField& g, uint32_t& index) {
        uint32_t key;
        if (!boardKey(g, key)) return false;
        index = 0;
        for (int x = W; x-- > 0;) index = index * (x == DEATH_X ? SPAWN_STATES : STATES) + digit(key, x);
        return true;
    }
    static GameField boardOf(uint32_t index) {
        if constexpr (Flat) return ai::route::boardOf(index, STATES);
        GameField g;
        for (int x = 0; x < W; ++x) {
            const uint32_t states = x == DEATH_X ? SPAWN_STATES : STATES, state = index % states;
            index /= states;
            for (int y = 0; y < heightOf(x, state); ++y) detail::putCell(g, x, y, GARBAGE);
            if (topOf(x, state)) g.row14[size_t(x)] = GARBAGE;
        }
        return g;
    }
    static constexpr char MAGIC[8] = {Flat ? 'D' : 'L', 'V', '5', '0', 'W', 'A', 'Y', 'S'};
    static constexpr uint32_t VERSION = 7;
    static constexpr int CLOCKS = Flat ? 1 : 2;
    static constexpr int QUICK_DRAG[2] = {0, 32};
    static constexpr int LOCK_WAIT = 1;                   // 着地の残りの最短（実機と同じ）
    static Timing clock(int k) {
        if constexpr (Flat) return DEFAULT_TIMING;
        Timing t = ai::route::clockTiming(ai::route::Clock::Recorded);
        t.lockWait = LOCK_WAIT, t.quickDownDrag = QUICK_DRAG[k];
        return t;
    }

    struct Header {
        char magic[8];
        uint32_t version, sets, rows, blocks, lines, values, probes, paths, buttons, zero; // buttons：道のボタンの合計
        uint64_t digest; // この後ろの全部の印
    };
    static_assert(sizeof(Header) == 56);
    static constexpr uint32_t SIDE = CLOCKS * PLACEMENTS, FIRST = STATES * STATES * SIDE;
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
        loaded_ = false, digest_ = 0;
        std::ifstream in(path, std::ios::binary);
        const std::string name = path.filename().string();
        if (!in) return error = name + "：開けない", false;
        return read(in, name, error);
    }
    bool read(std::istream& in, const std::string& name, std::string& error) {
        loaded_ = false, digest_ = 0;
        Header h{};
        if (!in.read(reinterpret_cast<char*>(&h), sizeof h)) return error = name + "：短すぎる", false;
        if (std::memcmp(h.magic, MAGIC, sizeof MAGIC) || h.version != VERSION)
            return error = name + "：この版の道の表ではない", false;
        constexpr uint32_t MOST = 1u << 16;
        if (h.zero || h.sets > FIRST || h.rows > MOST || h.blocks > MOST || h.lines > MOST || h.values > MOST ||
            h.probes > 4096 || h.paths >= MOST || h.buttons > MOST * 64)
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
        bool exact = take(first_, FIRST) && take(sets_, size_t(h.sets) * STATES) &&
                     take(rows_, size_t(h.rows) * BLOCKS) && take(blocks_, size_t(h.blocks) * LINES) &&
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
        if (!below(first_, h.sets) || !below(sets_, h.rows) || !below(rows_, h.blocks) ||
            !below(blocks_, h.lines) || !below(lines_, h.values))
            return error = name + "：番号が合わない", false;
        // Index each level by column state first so its base address is independent of the preceding load.
        const auto transpose = [](std::vector<uint16_t>& data, uint32_t count, uint32_t width) {
            std::vector<uint16_t> byColumn(data.size());
            for (uint32_t i = 0; i < count; ++i)
                for (uint32_t x = 0; x < width; ++x) byColumn[x * count + i] = data[i * width + x];
            data.swap(byColumn);
        };
        transpose(sets_, setCount_ = h.sets, STATES);
        transpose(rows_, rowCount_ = h.rows, BLOCKS);
        transpose(blocks_, blockCount_ = h.blocks, LINES);
        transpose(lines_, lineCount_ = h.lines, LINE);
        starts_.reserve(frames.size() + 1);
        starts_.assign(1, 0);
        for (const uint8_t n : frames) starts_.push_back(starts_.back() + n);
        if (starts_.back() != buttons_.size()) return error = name + "：道の長さが合わない", false;
        for (const Values& v : values_)
            if ((v.end > 0) != (v.path > 0) || v.path > h.paths || (v.path && int(frames[size_t(v.path) - 1]) != v.lock)) return error = name + "：道の番号が合わない", false;
        for (const Probe& p : probes_)
            if (p.board >= BOARDS || p.id >= uint32_t(PLACEMENTS) || p.clock >= uint32_t(CLOCKS)) return error = name + "：見本の番号が合わない", false;
        digest_ = digest;
        return loaded_ = true;
    }
    bool loaded() const { return loaded_; }
    bool lookup(const GameField& g, int id, ai::route::Value& v, std::vector<uint8_t>* buttons) const {
        uint32_t key;
        if (!loaded_ || !boardKey(g, key)) return false;
        const auto& w = way(key, id, 0);
        if (!w.path) return false;
        v = {w.end, w.lock, w.soft};
        if (buttons) *buttons = path(w);
        return true;
    }
    uint64_t digest() const { return digest_; }

    const Values& at(uint32_t board, int id, int clock) const { return way(keyOf(board), id, clock); }
    uint32_t number(uint32_t board, int id, int clock) const { return numberForKey(keyOf(board), id, clock); }
    const Values& way(uint32_t key, int id, int clock) const { return values_[numberForKey(key, id, clock)]; }
    uint32_t rowForKey(uint32_t key, int id, int clock) const {
        static_assert(W == 6 && STATES <= 1u << DIGIT && FIRST <= 65536);
        const uint32_t pair = digit(key, 4) + STATES * digit(key, 5);
        const uint32_t set = first_[pair * SIDE + uint32_t(clock * PLACEMENTS + id)];
        return sets_[digit(key, 3) * setCount_ + set];
    }
    uint32_t numberForKey(uint32_t key, int id, int clock) const {
        const uint32_t row = rowForKey(key, id, clock);
        const uint32_t block = rows_[digit(key, 2) * rowCount_ + row];
        const uint32_t line = blocks_[digit(key, 1) * blockCount_ + block];
        return lines_[digit(key, 0) * lineCount_ + line];
    }
    const std::vector<Values>& values() const { return values_; }
    // 操作の列（v.path が0なら空）。
    std::vector<uint8_t> path(const Values& v) const {
        return v.path ? std::vector<uint8_t>(buttons_.begin() + starts_[size_t(v.path) - 1], buttons_.begin() + starts_[v.path]) : std::vector<uint8_t>{};
    }
    const std::vector<Probe>& probes() const { return probes_; }

private:
    uint32_t setCount_ = 0, rowCount_ = 0, blockCount_ = 0, lineCount_ = 0;
    std::vector<uint16_t> first_, sets_, rows_, blocks_, lines_;
    std::vector<Values> values_;
    std::vector<Probe> probes_;
    std::vector<uint8_t> buttons_;
    std::vector<uint32_t> starts_;
    uint64_t digest_ = 0; // 開いた表の印
    bool loaded_ = false;
};

using WayTable = BasicWayTable<false>;
using DefaultWays = BasicWayTable<true>;
} // namespace juraic::net
