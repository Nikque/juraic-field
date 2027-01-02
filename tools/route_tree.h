#pragma once
#include "../ai/route_tables.h"
#include <array>
#include <stdexcept>
#include <unordered_map>

namespace juraic::ai::route::tree {

// One dictionary per level. A list is inserted only on its first occurrence.
struct Hash {
    template<class T> size_t operator()(const T& v) const {
        return size_t(digestOf(reinterpret_cast<const uint8_t*>(&v), sizeof v));
    }
};
template<class T> struct Dictionary {
    std::unordered_map<T, uint32_t, Hash> ids;
    std::vector<T> items;
    uint32_t add(const T& item) {
        const auto [pos, fresh] = ids.emplace(item, uint32_t(items.size()));
        if (fresh) items.push_back(item);
        return pos->second;
    }
};

using Line = std::array<uint32_t, STATES>;
using Row = std::array<uint32_t, SPAWN>;
constexpr Value ABSENT{-32768, 0, 0};
using Slice = std::array<Value, LOW>;

// The parts use the same alignment as the flat tables.
using Bytes = std::vector<uint8_t>;
template<class T> void append(Bytes& out, const T* data, size_t count) {
    out.resize(aligned(out.size()));
    const auto* p = reinterpret_cast<const uint8_t*>(data);
    out.insert(out.end(), p, p + count * sizeof(T));
}

struct Builder {
    Dictionary<Value> values;
    Dictionary<Line> lines, blocks, groups;
    Dictionary<Row> rows;
    std::vector<uint32_t> roots = std::vector<uint32_t>(PLACEMENTS * WIDTH[4]);
    std::vector<Probe> probes;
    PackedHeader head{};

    Builder(Kind kind, Clock clock) {
        head.kind = uint32_t(kind);
        head.clock = uint32_t(clock);
        head.speed = SPEED;
        head.limit = kind == Kind::Fastest ? FASTEST_LIMIT : 0;
        if (kind == Kind::Picture) head.policy = picturePlanner().routePolicy();
        values.add(ABSENT);
        lines.add({});
        blocks.add({});
        rows.add({});
        groups.add({});
    }

    uint32_t add(const Slice& slice, uint32_t high, uint32_t id) {
        Row row{};
        uint32_t low = 0;
        for (auto& blockId : row) {
            Line block{};
            for (auto& lineId : block) {
                Line line{};
                for (auto& code : line) {
                    const Value v = slice[low];
                    code = values.add(v);
                    if (code && probes.size() <= id)
                        probes.push_back({high * LOW + low, id, {v.a, v.b, v.c, 0}});
                    ++low;
                }
                lineId = lines.add(line);
            }
            blockId = blocks.add(block);
        }
        return rows.add(row);
    }

    template<class T> static uint32_t level(Bytes& out, const std::vector<T>& items, size_t i, uint32_t limit) {
        const size_t width = WIDTH[i];
        const size_t n = items.size() * sizeof(T) / sizeof(uint32_t);
        if (n > MOST_CELLS || n % width) throw std::runtime_error("invalid level size");
        const uint32_t count = uint32_t(n / width);
        append(out, &count, 1);
        if (limit <= 65536) {
            std::vector<uint16_t> small;
            small.reserve(n);
            for (const auto& item : items) {
                if constexpr (std::is_same_v<T, uint32_t>) small.push_back(uint16_t(item));
                else for (uint32_t child : item) small.push_back(uint16_t(child));
            }
            append(out, small.data(), n);
        } else {
            append(out, items.data(), items.size());
        }
        return count;
    }

    void write(Bytes& out, size_t slot) {
        if (probes.empty()) throw std::runtime_error("empty table");
        head.cells = uint32_t(values.items.size());
        head.probes = uint32_t(probes.size());
        std::memcpy(out.data() + sizeof(FileHeader) + slot * sizeof(PackedHeader), &head, sizeof head);
        append(out, values.items.data(), head.cells);
        append(out, probes.data(), head.probes);
        uint32_t limit = level(out, lines.items, 0, head.cells);
        limit = level(out, blocks.items, 1, limit);
        limit = level(out, rows.items, 2, limit);
        limit = level(out, groups.items, 3, limit);
        level(out, roots, 4, limit);
    }
};

inline uint64_t save(const std::filesystem::path& file, Bytes& bytes, uint32_t tables) {
    FileHeader h{};
    std::memcpy(h.magic, "JROUTES2", 8);
    h.version = VERSION;
    h.fileSize = bytes.size();
    h.tables = tables;
    std::memcpy(bytes.data(), &h, sizeof h);
    h.digest = digestOf(bytes.data() + DIGEST_FROM, bytes.size() - DIGEST_FROM);
    std::memcpy(bytes.data(), &h, sizeof h);
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    out.close();
    if (!out) throw std::runtime_error("cannot write routes");
    return h.digest;
}
} // namespace juraic::ai::route::tree
