#include "font_metrics.hpp"

#include "install/user_data.hpp"
#include "portablekit/hle_extension.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace unplugged::font_metrics {
namespace {

namespace fs = std::filesystem;
namespace ext = portablekit::hle_extension;

// A letter's record in a font's table (traced in RAM and found in
// UI/UI_0.STR): 16 bytes, little-endian.
//   u16 character, u16 x, u16 y, u16 kerning start   where the letter's box is in the sheet
//   u8 advance, u8 line height, s8 x offset (box left from the pen),
//   u8 y offset, u8 width, u8 height, u16 kerning pairs
// The u16 after the box is where the letter's kerning pairs start, so
// neither it nor the count is zero for a letter that has some (C, D, F...).
constexpr std::size_t kRecord = 16u;

// Which letter (character and box, which together tell the fonts apart).
using Key = std::tuple<std::uint16_t, std::uint16_t, std::uint16_t, std::uint8_t, std::uint8_t>;
struct Spacing {
    std::uint8_t advance;
    std::int8_t offset;
    bool own_kerning;  // its font brings its own kerning table: kerned letters get their advance too
};

// A font's kerning table, written over the game's (tools/kerning_tables.py):
// the pair list, found from one letter's record, and every letter's record
// pointing into it.
struct Record {
    std::uint16_t first_pair;
    std::uint8_t flags;
};
struct Table {
    std::uint32_t pairs_at;  // bytes from the anchor letter's record
    std::uint32_t slots;
    std::vector<std::uint8_t> pairs;  // slots x 6 bytes, the game's layout
};
struct Metrics {
    std::map<Key, Spacing> letters;
    std::map<Key, Record> records;
    std::map<Key, Table> tables;  // by anchor letter
};

bool kerning_on() {
    // UNPLUGGED_FONT_KERNING=0: the game's kerning, and kerned letters keep
    // the game's advance, as before.
    static const bool on = [] {
        const char *v = std::getenv("UNPLUGGED_FONT_KERNING");
        return v == nullptr || std::strcmp(v, "0") != 0;
    }();
    return on;
}

Key read_key(std::istringstream &fields, bool &ok) {
    unsigned c = 0, x = 0, y = 0, w = 0, h = 0;
    ok = static_cast<bool>(fields >> c >> x >> y >> w >> h);
    return Key{static_cast<std::uint16_t>(c), static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y),
               static_cast<std::uint8_t>(w), static_cast<std::uint8_t>(h)};
}

Metrics load_metrics() {
    Metrics out;
    std::error_code ec;
    const fs::path dir = portablekit::install::data_path("textures/ULUS10418/fonts");
    for (const auto &entry : fs::directory_iterator(dir, ec)) {
        if (entry.path().extension() != ".metrics") continue;
        std::ifstream in(entry.path());
        // Each letter line: character x y width height advance offset
        // (decimal; # starts a comment). Then, for a font with its own
        // kerning: @table, @rec and @pair lines (see kerning_tables.py).
        std::vector<std::pair<Key, Spacing>> letters;
        Table table{};
        Key anchor{};
        bool has_table = false;
        for (std::string line; std::getline(in, line);) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream fields(line);
            bool ok = false;
            if (line[0] == '@') {
                std::string kind;
                fields >> kind;
                if (!kerning_on()) continue;
                if (kind == "@table") {
                    anchor = read_key(fields, ok);
                    if (ok && fields >> table.pairs_at >> table.slots) has_table = true;
                } else if (kind == "@rec") {
                    const Key key = read_key(fields, ok);
                    unsigned first = 0, flags = 0;
                    if (ok && fields >> first >> flags)
                        out.records[key] = Record{static_cast<std::uint16_t>(first), static_cast<std::uint8_t>(flags)};
                } else if (kind == "@pair") {
                    unsigned a = 0, b = 0;
                    int v = 0;
                    if (fields >> a >> b >> v) {
                        const std::uint8_t bytes[6] = {static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(a >> 8),
                                                       static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(b >> 8),
                                                       static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8)};
                        table.pairs.insert(table.pairs.end(), bytes, bytes + 6);
                    }
                }
                continue;
            }
            const Key key = read_key(fields, ok);
            unsigned advance = 0;
            int offset = 0;
            if (!ok || !(fields >> advance >> offset)) continue;
            letters.emplace_back(key, Spacing{static_cast<std::uint8_t>(advance), static_cast<std::int8_t>(offset), false});
        }
        // Pairs past the new list's end are cleared, so a letter's run of
        // pairs always ends.
        if (has_table && table.pairs.size() <= std::size_t{table.slots} * 6u) {
            table.pairs.resize(std::size_t{table.slots} * 6u, 0u);
            out.tables[anchor] = std::move(table);
        } else {
            has_table = false;
        }
        for (auto &[key, spacing] : letters) {
            spacing.own_kerning = has_table;
            out.letters[key] = spacing;
        }
    }
    return out;
}

const Metrics &metrics() {
    static const Metrics value = load_metrics();
    return value;
}

std::uint16_t u16(const std::uint8_t *p) { return static_cast<std::uint16_t>(p[0] | p[1] << 8); }

// One byte of the file to replace.
struct Patch {
    std::uint64_t at;
    std::uint8_t value;
};

std::vector<Patch> find_patches(std::uint32_t fd, std::uint64_t size, std::size_t &letters_changed) {
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    data.resize(ext::read_open_file(fd, 0u, data));
    std::vector<Patch> out;
    const Metrics &m = metrics();
    static const bool strict = [] {
        const char *v = std::getenv("UNPLUGGED_FONT_METRICS_STRICT");
        return v != nullptr && std::strcmp(v, "1") == 0;
    }();
    letters_changed = 0u;
    for (std::size_t i = 0; i + kRecord <= data.size(); i += 2u) {
        const std::uint8_t *r = data.data() + i;
        const Key key{u16(r), u16(r + 2), u16(r + 4), r[12], r[13]};
        // A letter with kerning pairs keeps its advance and only moves where
        // it sits, unless its font brings its own kerning: the game lays some
        // lines out in pieces at fixed places ("SORTING BY" and
        // "DIFFICULTY"), and wider letters with the game's kerning ran one
        // piece into the next. UNPLUGGED_FONT_METRICS_STRICT=1 leaves kerned
        // letters alone, as before.
        const bool kerned = r[6] != 0u || r[7] != 0u || r[14] != 0u || r[15] != 0u;
        if (const auto found = m.letters.find(key); found != m.letters.end() && !(strict && kerned)) {
            if (!kerned || found->second.own_kerning) out.push_back(Patch{i + 8u, found->second.advance});
            out.push_back(Patch{i + 10u, static_cast<std::uint8_t>(found->second.offset)});
            ++letters_changed;
        }
        if (const auto found = m.records.find(key); found != m.records.end()) {
            out.push_back(Patch{i + 6u, static_cast<std::uint8_t>(found->second.first_pair)});
            out.push_back(Patch{i + 7u, static_cast<std::uint8_t>(found->second.first_pair >> 8)});
            out.push_back(Patch{i + 15u, found->second.flags});
        }
        if (const auto found = m.tables.find(key); found != m.tables.end()) {
            const Table &t = found->second;
            if (i + t.pairs_at + t.pairs.size() <= data.size())
                for (std::size_t b = 0; b < t.pairs.size(); ++b) out.push_back(Patch{i + t.pairs_at + b, t.pairs[b]});
        }
    }
    std::sort(out.begin(), out.end(), [](const Patch &a, const Patch &b) { return a.at < b.at; });
    return out;
}

class Filter final : public ext::FileFilter {
public:
    Filter(std::uint32_t fd, std::uint64_t size, std::shared_ptr<const std::vector<Patch>> patches)
        : fd_(fd), size_(size), patches_(std::move(patches)) {}
    [[nodiscard]] std::uint64_t size() const override { return size_; }
    std::size_t read(std::uint64_t offset, std::uint8_t *destination, std::size_t length) override {
        const std::size_t got = ext::read_open_file(fd_, offset, {destination, length});
        auto p = std::lower_bound(patches_->begin(), patches_->end(), offset,
                                  [](const Patch &patch, std::uint64_t at) { return patch.at < at; });
        for (; p != patches_->end() && p->at < offset + got; ++p) destination[p->at - offset] = p->value;
        return got;
    }

private:
    std::uint32_t fd_;
    std::uint64_t size_;
    std::shared_ptr<const std::vector<Patch>> patches_;
};

// The game's data on the disc: it opens UI/UI_*.STR by name or, mostly, as
// slices of the disc by sector (disc0:/sce_lbn0x..._size0x...).
bool disc_data(std::string_view path) {
    std::string upper(path);
    std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return std::toupper(c); });
    return upper.rfind("DISC0:", 0) == 0 || upper.rfind("UMD", 0) == 0;
}

} // namespace

void file_opened(const portablekit::OpenedFile &file) {
    static const bool off = [] {
        const char *v = std::getenv("UNPLUGGED_FONT_METRICS");
        return v != nullptr && std::strcmp(v, "0") == 0;
    }();
    if (off || !disc_data(file.guest_path) || metrics().letters.empty()) return;
    // The archives never change: their patches are found once.
    static std::mutex mutex;
    static std::map<std::string, std::pair<std::uint64_t, std::shared_ptr<const std::vector<Patch>>>> known;
    std::lock_guard lock(mutex);
    auto found = known.find(std::string(file.guest_path));
    if (found == known.end()) {
        // The file's size: read to the end in large steps.
        std::uint64_t size = 0u;
        std::vector<std::uint8_t> chunk(1u << 20);
        for (std::size_t got; (got = ext::read_open_file(file.fd, size, chunk)) > 0u;) {
            size += got;
            if (size > (64u << 20)) return;  // not a slice of the game's data
        }
        std::size_t letters = 0u;
        auto patches = std::make_shared<const std::vector<Patch>>(find_patches(file.fd, size, letters));
        if (!patches->empty())
            std::cout << "[fonts] " << file.guest_path << ": " << letters << " letters respaced, " << patches->size()
                      << " bytes changed" << std::endl;
        found = known.emplace(std::string(file.guest_path), std::make_pair(size, std::move(patches))).first;
    }
    if (!found->second.second->empty())
        ext::set_file_filter(file.fd, std::make_shared<Filter>(file.fd, found->second.first, found->second.second));
}

} // namespace unplugged::font_metrics
