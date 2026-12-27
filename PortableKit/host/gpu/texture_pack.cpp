#include "../profile.hpp"
#include "texture_pack.hpp"

#include "../background_thread.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <system_error>

#define XXH_INLINE_ALL
#include "xxhash/xxhash.h"

#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace portablekit::gpu {
namespace {

// Seeds the format uses: one for texture data, one for the palette.
constexpr std::uint32_t kDataSeed = 0xBACD7814u;
constexpr std::uint32_t kClutSeed = 0xC0108888u;
// Decoded images waiting for the renderer, at most.
constexpr std::size_t kMaxDecodedBytes = 256u * 1024u * 1024u;
// The same while a whole textures.bc7 is loaded ahead: enough to keep the
// uploads busy without holding the file in memory twice.
constexpr std::size_t kMaxBundledBytes = 48u * 1024u * 1024u;
// The largest image side the loader accepts. Every Vulkan device samples 4096;
// packs for this game stay well below it.
constexpr int kMaxImageSide = 8192;

} // namespace

bool texture_pack_trace() {
    static const bool trace = [] {
        const char *value = portablekit::env("TRACE_TEXTURE_PACK");
        return value != nullptr && *value != '\0' && std::strcmp(value, "0") != 0;
    }();
    return trace;
}

namespace {

std::string trim(std::string_view text) {
    std::size_t begin = 0u;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1u])) != 0) --end;
    return std::string(text.substr(begin, end - begin));
}

std::string lower(std::string text) {
    for (char &c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool parse_bool(const std::string &value) {
    const std::string v = lower(value);
    return v == "true" || v == "1" || v == "yes" || v == "on";
}

bool parse_uint(const std::string &text, std::uint32_t &value, int base = 10) {
    if (text.empty()) return false;
    char *end = nullptr;
    const unsigned long parsed = std::strtoul(text.c_str(), &end, base);
    if (end == text.c_str() || *end != '\0') return false;
    value = static_cast<std::uint32_t>(parsed);
    return true;
}

std::vector<std::string> split(const std::string &text, char separator) {
    std::vector<std::string> parts;
    std::string part;
    std::istringstream stream(text);
    while (std::getline(stream, part, separator)) parts.push_back(trim(part));
    return parts;
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// A key as the ini writes it: up to 16 hex digits of cache key, up to 8 of
// data hash, then an optional _<mip level>. Shorter keys leave the rest zero.
bool parse_key(const std::string &text, TexturePackKey &key, int &level) {
    key = {};
    level = 0;
    std::size_t at = 0u;
    for (; at < text.size() && at < 16u && hex_digit(text[at]) >= 0; ++at)
        key.cache_key = key.cache_key << 4u | static_cast<std::uint64_t>(hex_digit(text[at]));
    if (at == 0u) return false;
    const std::size_t hash_start = at;
    for (; at < text.size() && at - hash_start < 8u && hex_digit(text[at]) >= 0; ++at)
        key.data_hash = key.data_hash << 4u | static_cast<std::uint32_t>(hex_digit(text[at]));
    if (at < text.size() && text[at] == '_') level = std::atoi(text.c_str() + at + 1u);
    return true;
}

// Bits per texel as the format hashes them, DXT included.
std::uint32_t hash_bits_per_texel(TextureFormat format) {
    switch (format) {
    case TextureFormat::Rgba5650:
    case TextureFormat::Rgba5551:
    case TextureFormat::Rgba4444:
    case TextureFormat::Clut16: return 16u;
    case TextureFormat::Rgba8888:
    case TextureFormat::Clut32: return 32u;
    case TextureFormat::Clut4:
    case TextureFormat::Dxt1: return 4u;
    case TextureFormat::Clut8:
    case TextureFormat::Dxt3:
    case TextureFormat::Dxt5: return 8u;
    default: return 0u;
    }
}

bool is_paletted(TextureFormat format) {
    return format == TextureFormat::Clut4 || format == TextureFormat::Clut8 || format == TextureFormat::Clut16 ||
           format == TextureFormat::Clut32;
}

std::uint32_t data_hash(const std::uint8_t *data, std::size_t size, TexturePackHash hash) {
    // xxh64 keys keep the low 32 bits of the 64-bit hash.
    return hash == TexturePackHash::Xxh32 ? XXH32(data, size, kDataSeed)
                                          : static_cast<std::uint32_t>(XXH64(data, size, kDataSeed));
}

bool is_hex_name(const std::string &stem) {
    const bool levelled = stem.size() >= 26u && stem.size() <= 27u && stem[24] == '_';
    if (stem.size() != 24u && !levelled) return false;
    for (std::size_t i = 0; i < 24u; ++i)
        if (hex_digit(stem[i]) < 0) return false;
    return true;
}

// Reads a whole file; empty on failure.
std::vector<std::uint8_t> read_file(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

} // namespace

std::string format_texture_pack_key(const TexturePackKey &key) {
    char text[32];
    std::snprintf(text, sizeof(text), "%016llx%08x", static_cast<unsigned long long>(key.cache_key),
                  static_cast<unsigned>(key.data_hash));
    return text;
}

bool compute_texture_pack_key(const GuestMemory &memory, const TextureState &texture, std::uint16_t max_seen_v,
                              const TexturePackOptions &options, TexturePackKey &key, std::uint32_t &covered_width,
                              std::uint32_t &covered_height) {
    const std::uint32_t bits = hash_bits_per_texel(texture.format);
    if (bits == 0u || texture.width == 0u || texture.height == 0u) return false;

    // The address the GE sees: 28 bits, 16-byte aligned.
    const std::uint32_t address = texture.address & 0x0FFFFFF0u;
    // The buffer width register keeps only whole 16-byte units; zero means
    // one unit.
    const std::uint32_t unit_texels = 128u / bits;
    std::uint32_t buffer_width = texture.buffer_width & 0x7FFu & ~(unit_texels - 1u);
    if (buffer_width == 0u) buffer_width = unit_texels;

    std::uint32_t width = texture.width;
    std::uint32_t height = texture.height;
    const std::uint64_t range_key = static_cast<std::uint64_t>(address) << 32u |
                                    static_cast<std::uint64_t>(width) << 16u | height;
    if (const auto range = options.hash_ranges.find(range_key); range != options.hash_ranges.end()) {
        // The pack replaces only this part of the texture.
        width = range->second.first;
        height = range->second.second;
        covered_width = width;
        covered_height = height;
    } else {
        covered_width = width;
        covered_height = height;
        // 512-tall textures drawn in through mode are hashed only down to the
        // lowest row a draw has used; their image still covers all of it.
        if (height == 512u && max_seen_v != 0u && max_seen_v < 512u) height = max_seen_v;
    }

    float reduce = 1.0f;
    if (options.reduce_hash) {
        const auto found = options.reduce_hash_ranges.find(width << 16u | height);
        reduce = found != options.reduce_hash_ranges.end() ? found->second : options.reduce_hash_default;
    }
    reduce = std::clamp(reduce, 0.0f, 1.0f);

    std::uint32_t hash = 0u;
    if (buffer_width <= width) {
        // Contiguous: the rows follow one another with no gap.
        const std::uint32_t texels = buffer_width * height + (width - buffer_width);
        std::uint32_t size = static_cast<std::uint32_t>(static_cast<float>(bits * texels / 8u) * reduce);
        if (texture.format == TextureFormat::Dxt1 && texture.width == 128u) {
            const std::uint32_t skip = texture.height == 64u    ? options.skip_last_dxt1_blocks_128x64
                                       : texture.height == 128u ? options.skip_last_dxt1_blocks_128x128
                                                                : 0u;
            size -= std::min(size, skip * 8u);
        }
        const std::uint8_t *data = memory.raw_pointer(address, size);
        if (data == nullptr) return false;
        hash = data_hash(data, size, options.hash);
    } else {
        // Rows narrower than the buffer: each row is hashed on its own and the
        // row hashes are folded together.
        const std::uint32_t row_bytes = static_cast<std::uint32_t>(static_cast<float>(bits * width / 8u) * reduce);
        const std::uint32_t stride = bits * buffer_width / 8u;
        const std::uint32_t span = height > 0u ? (height - 1u) * stride + row_bytes : 0u;
        const std::uint8_t *data = memory.raw_pointer(address, span);
        if (data == nullptr) return false;
        for (std::uint32_t row = 0; row < height; ++row)
            hash = (hash * 11u) ^ data_hash(data + static_cast<std::size_t>(row) * stride, row_bytes, options.hash);
    }

    // Dimension word: log2 height in bits 8-11, log2 width in bits 0-3.
    const std::uint32_t dimension = static_cast<std::uint32_t>(std::countr_zero(texture.height)) << 8u |
                                    static_cast<std::uint32_t>(std::countr_zero(texture.width));
    std::uint64_t cache_key = options.ignore_address ? 0u : static_cast<std::uint64_t>(address & 0x3FFFFFFFu) << 32u;
    cache_key |= dimension;
    if (is_paletted(texture.format)) {
        // The palette as the last CLUT load read it, plus the entries that the
        // index offset reaches beyond it, up to the most any load has read.
        const std::uint32_t entry_bytes = texture.clut_format == 3u ? 4u : 2u;
        const std::uint32_t base_bytes = ((texture.clut_format_word >> 16u) & 0x1Fu) * 16u * entry_bytes;
        const std::uint32_t clut_bytes = std::min(texture.clut_load_bytes + base_bytes, texture.clut_max_bytes);
        const std::uint8_t *clut = clut_bytes != 0u ? memory.raw_pointer(texture.clut_address & 0x0FFFFFF0u, clut_bytes)
                                                    : nullptr;
        std::uint32_t clut_hash = XXH32(clut, clut != nullptr ? clut_bytes : 0u, kClutSeed);
        // The CLUT format command word itself, command byte and all, is mixed in.
        clut_hash ^= texture.clut_format_word;
        cache_key ^= clut_hash;
    }
    key.cache_key = cache_key;
    key.data_hash = hash;
    return true;
}

std::unique_ptr<TexturePack> TexturePack::open(const std::filesystem::path &directory, const std::string &game_id,
                                               std::string &error, const std::string &variant, TextureBundle bundle) {
    std::unique_ptr<TexturePack> pack = parse(directory, game_id, error, variant);
    if (!pack) return nullptr;
    if (bundle != TextureBundle::None && !portablekit::env_set("NO_TEXTURE_BUNDLE")) pack->open_bundle(bundle);
    pack->queue_preloads();
#if defined(__SWITCH__)
    const unsigned threads = 2u;  // three cores, one of them mostly idle
#else
    const unsigned threads = std::clamp(std::thread::hardware_concurrency() / 4u, 1u, 2u);
#endif
    for (unsigned i = 0; i < threads; ++i) pack->loaders_.emplace_back([p = pack.get()] { p->loader_main(); });
    return pack;
}

bool TexturePack::inspect(const std::filesystem::path &directory, const std::string &game_id, TexturePackInfo &info,
                          std::string &error) {
    info = {};
    const std::unique_ptr<TexturePack> pack = parse(directory, game_id, error);
    if (!pack) return false;
    info.options = pack->options_;
    info.keys = pack->entries_.size();
    info.games = pack->games_;
    std::vector<std::string> files;
    files.reserve(pack->entries_.size());
    for (const auto &[key, name] : pack->entries_)
        if (!name.empty()) files.push_back(name);
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    info.files = std::move(files);
    return true;
}

std::vector<std::string> texture_pack_games(const std::filesystem::path &ini) {
    std::vector<std::string> games;
    std::ifstream file(ini);
    std::string line;
    bool in_games = false;
    while (std::getline(file, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[') {
            in_games = lower(line) == "[games]";
            continue;
        }
        const std::size_t equals = line.find('=');
        if (in_games && equals != std::string::npos) games.push_back(trim(line.substr(0, equals)));
    }
    return games;
}

std::vector<std::string> TexturePack::variants(const std::filesystem::path &directory) {
    std::vector<std::string> names;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(directory, ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        const std::string file = it->path().filename().string();
        if (it->is_regular_file(ec) && file.size() > 12u && lower(file).rfind("variant-", 0) == 0 &&
            lower(file).substr(file.size() - 4u) == ".ini")
            names.push_back(file.substr(8u, file.size() - 12u));
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::unique_ptr<TexturePack> TexturePack::parse(const std::filesystem::path &directory, const std::string &game_id,
                                                std::string &error, const std::string &variant) {
    std::unique_ptr<TexturePack> pack(new TexturePack());
    pack->directory_ = directory;
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec)) {
        error = "no texture pack folder at " + directory.string();
        return nullptr;
    }
    if (std::filesystem::exists(directory / "textures.zip", ec) && !std::filesystem::exists(directory / "textures.ini", ec)) {
        error = "zipped packs (textures.zip) are not supported; unpack it into " + directory.string();
        return nullptr;
    }
    const std::filesystem::path ini = directory / "textures.ini";
    if (std::filesystem::exists(ini, ec)) {
        if (!pack->load_ini(ini, false, error)) return nullptr;
        // [games] can name another ini with settings for one game.
        std::ifstream file(ini);
        std::string line;
        bool in_games = false;
        while (std::getline(file, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#' || line[0] == ';') continue;
            if (line.front() == '[') {
                in_games = lower(line) == "[games]";
                continue;
            }
            if (!in_games) continue;
            const std::size_t equals = line.find('=');
            if (equals == std::string::npos) continue;
            pack->games_.push_back(trim(line.substr(0, equals)));
            if (pack->games_.back() != game_id) continue;
            const std::string name = trim(line.substr(equals + 1u));
            if (name.empty() || name == "true" || name == "textures.ini") continue;
            if (name.find("..") != std::string::npos) {
                error = "textures.ini: [games] names a file outside the pack: " + name;
                return nullptr;
            }
            if (!pack->load_ini(directory / name, true, error)) return nullptr;
        }
    }
    // A variant chosen in the menu, read last so its entries win.
    if (!variant.empty() && variant.find_first_of("/\\.") == std::string::npos) {
        const std::filesystem::path file = directory / ("variant-" + variant + ".ini");
        if (std::filesystem::exists(file, ec) && !pack->load_ini(file, true, error)) return nullptr;
    }
    // Every variant on its own as well, for set_prompt_variant(). One that
    // cannot be read is left out.
    for (const std::string &name : variants(directory)) {
        auto own = std::move(pack->entries_);
        pack->entries_.clear();
        std::string ignored;
        if (pack->load_ini(directory / ("variant-" + name + ".ini"), true, ignored))
            pack->prompt_entries_[name] = std::move(pack->entries_);
        pack->entries_ = std::move(own);
    }
    pack->load_keycaps(directory / "keycaps.ini");
    pack->scan_hash_named_files();
    if (pack->entries_.empty()) {
        error = "no textures.ini and no hash-named images in " + directory.string();
        return nullptr;
    }
    return pack;
}

TexturePack::~TexturePack() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    room_.notify_all();
    for (std::thread &loader : loaders_) loader.join();
}

bool TexturePack::load_ini(const std::filesystem::path &path, bool is_override, std::string &error) {
    std::ifstream file(path);
    if (!file) {
        error = "cannot read " + path.string();
        return false;
    }
    std::string section;
    std::string line;
    bool hash_given = false;
    std::size_t line_number = 0u;
    while (std::getline(file, line)) {
        ++line_number;
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[') {
            const std::size_t close = line.find(']');
            section = lower(line.substr(1u, close == std::string::npos ? std::string::npos : close - 1u));
            continue;
        }
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string name = trim(line.substr(0, equals));
        const std::string value = trim(line.substr(equals + 1u));

        if (section == "options") {
            const std::string option = lower(name);
            if (option == "hash") {
                const std::string kind = lower(value);
                if (kind == "xxh64") options_.hash = TexturePackHash::Xxh64;
                else if (kind == "xxh32") options_.hash = TexturePackHash::Xxh32;
                else if (!value.empty() || !is_override) {
                    // "quick" was the format's first hash; packs made with it
                    // are rare, and it is not implemented here.
                    error = "textures.ini: hash = " + value + " is not supported (xxh64 and xxh32 are)";
                    return false;
                }
                hash_given = hash_given || !value.empty();
            } else if (option == "ignoreaddress") {
                options_.ignore_address = parse_bool(value);
            } else if (option == "reducehash") {
                options_.reduce_hash = parse_bool(value);
            } else if (option == "ignoremipmap") {
                options_.ignore_mipmap = parse_bool(value);
            } else if (option == "skiplastdxt1blocks128x64") {
                parse_uint(value, options_.skip_last_dxt1_blocks_128x64);
            } else if (option == "skiplastdxt1blocks128x128") {
                parse_uint(value, options_.skip_last_dxt1_blocks_128x128);
            }
            // version and video need nothing here.
        } else if (section == "hashes") {
            TexturePackKey key;
            int level = 0;
            if (!parse_key(name, key, level)) {
                std::cerr << "[texpack] " << path.filename().string() << ":" << line_number
                          << ": not a texture key: " << name << "\n";
                continue;
            }
            // Mip levels come from the base image; a pack's own are not used.
            if (level != 0) continue;
            std::string file_name = value;
            std::replace(file_name.begin(), file_name.end(), '\\', '/');
            if (file_name.find("..") != std::string::npos) {
                std::cerr << "[texpack] ignoring a path outside the pack: " << value << "\n";
                continue;
            }
            entries_[key] = file_name;
        } else if (section == "hashranges") {
            const std::vector<std::string> from = split(name, ',');
            const std::vector<std::string> to = split(value, ',');
            std::uint32_t address = 0u, width = 0u, height = 0u, new_width = 0u, new_height = 0u;
            std::string address_text = from.empty() ? std::string{} : from[0];
            if (address_text.rfind("0x", 0) == 0 || address_text.rfind("0X", 0) == 0) address_text.erase(0, 2);
            if (from.size() != 3u || to.size() != 2u || !parse_uint(address_text, address, 16) ||
                !parse_uint(from[1], width) || !parse_uint(from[2], height) || !parse_uint(to[0], new_width) ||
                !parse_uint(to[1], new_height) || new_width == 0u || new_height == 0u || new_width > width ||
                new_height > height) {
                std::cerr << "[texpack] ignoring hash range " << name << " = " << value << "\n";
                continue;
            }
            options_.hash_ranges[static_cast<std::uint64_t>(address) << 32u |
                                 static_cast<std::uint64_t>(width) << 16u | height] = {new_width, new_height};
        } else if (section == "filtering") {
            TexturePackKey key;
            int level = 0;
            if (!parse_key(name, key, level)) continue;
            const std::string mode = lower(value);
            if (mode == "nearest") filters_[key] = ReplacementFilter::Nearest;
            else if (mode == "linear") filters_[key] = ReplacementFilter::Linear;
            else if (mode == "auto") filters_[key] = ReplacementFilter::Auto;
        } else if ((section == "animations" || section == "sounds") && !portablekit::env_set("NO_TEXTURE_ANIMATIONS")) {
            // key = file ms, file ms, ...   or, for a sound, key = file ms
            TexturePackKey key;
            int level = 0;
            if (!parse_key(name, key, level) || level != 0) continue;
            Animation &animation = animations_[key];
            for (std::string part : split(value, ',')) {
                part = trim(part);
                const std::size_t space = part.find_last_of(" \t");
                std::uint32_t milliseconds = 0u;
                if (space == std::string::npos || !parse_uint(trim(part.substr(space + 1u)), milliseconds)) {
                    std::cerr << "[texpack] " << path.filename().string() << ":" << line_number
                              << ": expected <file> <milliseconds>: " << part << "\n";
                    continue;
                }
                std::string file_name = trim(part.substr(0, space));
                std::replace(file_name.begin(), file_name.end(), '\\', '/');
                if (file_name.find("..") != std::string::npos) continue;
                if (section == "sounds") {
                    animation.sound = file_name;
                    animation.sound_delay = milliseconds;
                } else {
                    animation.frames.emplace_back(file_name, std::max<std::uint32_t>(milliseconds, 1u));
                }
            }
        } else if (section == "preload") {
            // key = true: decode this image as soon as the pack opens.
            TexturePackKey key;
            int level = 0;
            if (parse_key(name, key, level) && level == 0 && parse_bool(value)) preload_keys_.push_back(key);
        } else if (section == "reducehashranges") {
            const std::vector<std::string> size = split(name, ',');
            std::uint32_t width = 0u, height = 0u;
            char *end = nullptr;
            const float factor = std::strtof(value.c_str(), &end);
            if (size.size() != 2u || !parse_uint(size[0], width) || !parse_uint(size[1], height) || factor == 0.0f)
                continue;
            options_.reduce_hash_ranges[width << 16u | height] = factor;
        }
    }
    if (!hash_given && !is_override) {
        error = "textures.ini: [options] does not say which hash the pack uses";
        return false;
    }
    return true;
}

void TexturePack::scan_hash_named_files() {
    // Images named by their key may sit in the pack's top folder without an
    // ini line; an ini line for the same key wins.
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(directory_, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::filesystem::path &path = entry.path();
        if (lower(path.extension().string()) != ".png") continue;
        const std::string stem = path.stem().string();
        if (!is_hex_name(stem)) continue;
        TexturePackKey key;
        int level = 0;
        if (!parse_key(stem, key, level) || level != 0) continue;
        entries_.try_emplace(key, path.filename().string());
    }
}

template <typename Map>
typename Map::const_iterator TexturePack::lookup(const Map &map, const TexturePackKey &key) const {
    // The exact key, then the wildcard forms, most specific first. A zero
    // half of a pack key matches anything.
    const std::uint64_t low = key.cache_key & 0xFFFFFFFFull;
    const std::uint64_t high = key.cache_key & ~0xFFFFFFFFull;
    const bool with_address = !options_.ignore_address;
    const TexturePackKey candidates[] = {
        key,
        {low, 0u},                  // dimension and palette only
        {key.cache_key, 0u},        // address, dimension and palette
        {low, key.data_hash},       // any address
        {high, key.data_hash},      // address and data, any palette
        {high, 0u},                 // address only
        {0u, key.data_hash},        // data only
    };
    const bool allowed[] = {true, true, with_address, true, with_address, with_address, true};
    for (std::size_t i = 0; i < std::size(candidates); ++i) {
        if (!allowed[i]) continue;
        if (const auto found = map.find(candidates[i]); found != map.end()) return found;
    }
    return map.end();
}

std::shared_ptr<Replacement> TexturePack::find(const GuestMemory &memory, const TextureState &texture,
                                               std::uint16_t max_seen_v, bool *prompt_dependent) {
    if (prompt_dependent != nullptr) *prompt_dependent = false;
    TexturePackKey key;
    std::uint32_t covered_width = 0u, covered_height = 0u;
    if (!compute_texture_pack_key(memory, texture, max_seen_v, options_, key, covered_width, covered_height))
        return nullptr;
    if (const auto animated = lookup(animations_, key); animated != animations_.end() && !animated->second.frames.empty()) {
        const std::string name = "animation " + format_texture_pack_key(key);
        auto [file, inserted] = files_.try_emplace(name);
        if (inserted) {
            auto replacement = std::make_shared<Replacement>();
            replacement->name = name;
            replacement->texture_width = texture.width;
            replacement->texture_height = texture.height;
            replacement->covered_width = covered_width;
            replacement->covered_height = covered_height;
            replacement->state.store(Replacement::State::Failed, std::memory_order_release);  // nothing of its own
            for (const auto &[frame, milliseconds] : animated->second.frames)
                replacement->animation.push_back({image_for(frame, key, texture, covered_width, covered_height), milliseconds});
            if (!animated->second.sound.empty()) {
                replacement->sound = directory_ / std::filesystem::path(animated->second.sound);
                replacement->sound_delay = animated->second.sound_delay;
            }
            if (texture_pack_trace())
                std::cout << "[texpack] " << name << ": " << replacement->animation.size() << " images\n";
            file->second = std::move(replacement);
        }
        return file->second;
    }
    if (prompt_dependent != nullptr)
        for (const auto &[name, entries] : prompt_entries_)
            if (lookup(entries, key) != entries.end()) *prompt_dependent = true;
    // The prompt variant in use first, then the pack.
    const std::string *name = nullptr;
    if (prompt_active_ != nullptr) {
        const auto prompt = lookup(*prompt_active_, key);
        if (prompt != prompt_active_->end()) name = &prompt->second;
    }
    if (name == nullptr) {
        const auto entry = lookup(entries_, key);
        if (entry != entries_.end()) name = &entry->second;
    }
    const bool found = name != nullptr && !name->empty();
    if (texture_pack_trace()) {
        std::cout << "[texpack] 0x" << std::hex << texture.address << std::dec << " " << texture.width << "x"
                  << texture.height << " fmt=" << static_cast<int>(texture.format) << " key "
                  << format_texture_pack_key(key)
                  << (found                        ? " -> " + *name
                      : name != nullptr            ? " (kept by the pack)"
                                                   : " (not in the pack)")
                  << "\n";
    }
    if (!found) return nullptr;
    return image_for(*name, key, texture, covered_width, covered_height);
}

std::shared_ptr<Replacement> TexturePack::image_for(const std::string &name, const TexturePackKey &key,
                                                   const TextureState &texture, std::uint32_t covered_width,
                                                   std::uint32_t covered_height) {
    auto [file, inserted] = files_.try_emplace(name);
    // A preloaded image meets its texture for the first time: it was decoded
    // whole, so a texture that only part of the image covers gets its own.
    if (!inserted && file->second->preloaded && file->second->texture_width == 0u) {
        if (covered_width < texture.width || covered_height < texture.height) {
            // (a loader may still hold it: kept alive, its pixels let go)
            if (file->second->state.load(std::memory_order_acquire) == Replacement::State::Decoded)
                consumed(*file->second);
            retired_preloads_.push_back(std::move(file->second));
            inserted = true;
        } else {
            Replacement &replacement = *file->second;
            replacement.texture_width = texture.width;
            replacement.texture_height = texture.height;
            replacement.covered_width = covered_width;
            replacement.covered_height = covered_height;
            auto filter = lookup(filters_, key);
            if (filter == filters_.end()) filter = filters_.find(TexturePackKey{});
            if (filter != filters_.end()) replacement.filter = filter->second;
        }
    }
    if (inserted) {
        auto replacement = std::make_shared<Replacement>();
        replacement->name = name;
        replacement->file = directory_ / std::filesystem::path(name);
        replacement->texture_width = texture.width;
        replacement->texture_height = texture.height;
        replacement->covered_width = covered_width;
        replacement->covered_height = covered_height;
        auto filter = lookup(filters_, key);
        if (filter == filters_.end()) filter = filters_.find(TexturePackKey{});
        if (filter != filters_.end()) replacement->filter = filter->second;
        file->second = std::move(replacement);
    }
    return file->second;
}

void TexturePack::load_keycaps(const std::filesystem::path &file) {
    std::ifstream in(file);
    if (!in) return;
    std::string section, line;
    bool texture = false;
    while (std::getline(in, line)) {
        if (const std::size_t comment = line.find(';'); comment != std::string::npos) line.erase(comment);
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line.front() == '[') {
            const std::size_t close = line.find(']');
            section = lower(line.substr(1u, close == std::string::npos ? std::string::npos : close - 1u));
            continue;
        }
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string name = lower(trim(line.substr(0, equals)));
        const std::string value = trim(line.substr(equals + 1u));
        if (section == "keycaps") {
            int level = 0;
            if (name == "texture") {
                texture = parse_key(value, keycap_texture_, level);
            } else if (name == "size") {
                unsigned width = 0u, height = 0u;
                if (std::sscanf(value.c_str(), "%ux%u", &width, &height) == 2) {
                    keycap_width_ = width;
                    keycap_height_ = height;
                }
            } else if (name == "scale") {
                keycap_scale_ = std::clamp<std::uint32_t>(
                    static_cast<std::uint32_t>(std::strtoul(value.c_str(), nullptr, 10)), 1u, 16u);
            } else if (name == "legends" && value.find("..") == std::string::npos) {
                keycap_legends_ = value;
            } else if (name == "base" && value.find("..") == std::string::npos) {
                keycap_base_ = value;
            }
        } else if (section == "boxes") {
            KeycapBox box{name};
            if (std::sscanf(value.c_str(), "%f,%f,%f,%f", &box.x, &box.y, &box.width, &box.height) == 4)
                keycap_boxes_.push_back(box);
        }
    }
    if (!texture || keycap_width_ == 0u || keycap_height_ == 0u || keycap_width_ * keycap_scale_ > kMaxImageSide ||
        keycap_height_ * keycap_scale_ > kMaxImageSide)
        keycap_boxes_.clear();
}

std::string TexturePack::keycap_file_name(const std::string &legend) {
    std::string out;
    for (const unsigned char c : legend) {
        if (c < 0x80u && std::isalnum(c) != 0) {
            out += static_cast<char>(c);
        } else if (c == ' ') {
            out += '_';
        } else {
            char hex[4];
            std::snprintf(hex, sizeof hex, "x%02X", c);
            out += hex;
        }
    }
    return out + ".png";
}

namespace {

// Straight-alpha RGBA8 drawing for the keycaps.
struct Canvas {
    std::uint32_t width{};
    std::uint32_t height{};
    std::vector<std::uint8_t> pixels;

    void over(int x, int y, float r, float g, float b, float a) {
        if (x < 0 || y < 0 || x >= static_cast<int>(width) || y >= static_cast<int>(height) || a <= 0.0f) return;
        std::uint8_t *p = pixels.data() + (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4u;
        const float da = p[3] / 255.0f;
        const float oa = a + da * (1.0f - a);
        if (oa <= 0.0f) return;
        const auto mix = [&](std::uint8_t d, float s) {
            return static_cast<std::uint8_t>(
                std::clamp((s * a + d / 255.0f * da * (1.0f - a)) / oa * 255.0f + 0.5f, 0.0f, 255.0f));
        };
        p[0] = mix(p[0], r);
        p[1] = mix(p[1], g);
        p[2] = mix(p[2], b);
        p[3] = static_cast<std::uint8_t>(std::clamp(oa * 255.0f + 0.5f, 0.0f, 255.0f));
    }

    // A rounded rectangle, antialiased.
    void round_rect(float x, float y, float w, float h, float radius, std::uint32_t rgb) {
        const float r = static_cast<float>(rgb >> 16 & 255u) / 255.0f;
        const float g = static_cast<float>(rgb >> 8 & 255u) / 255.0f;
        const float b = static_cast<float>(rgb & 255u) / 255.0f;
        radius = std::max(0.0f, std::min(radius, std::min(w, h) * 0.5f));
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        for (int py = static_cast<int>(std::floor(y)); py < static_cast<int>(std::ceil(y + h)); ++py)
            for (int px = static_cast<int>(std::floor(x)); px < static_cast<int>(std::ceil(x + w)); ++px) {
                const float qx = std::abs(px + 0.5f - cx) - (w * 0.5f - radius);
                const float qy = std::abs(py + 0.5f - cy) - (h * 0.5f - radius);
                const float outside = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f));
                const float distance = outside + std::min(std::max(qx, qy), 0.0f) - radius;
                over(px, py, r, g, b, std::clamp(0.5f - distance, 0.0f, 1.0f));
            }
    }

    // An RGBA8 image scaled into the rectangle, bilinear.
    void image(const std::uint8_t *src, int sw, int sh, float x, float y, float w, float h) {
        for (int py = static_cast<int>(std::floor(y)); py < static_cast<int>(std::ceil(y + h)); ++py)
            for (int px = static_cast<int>(std::floor(x)); px < static_cast<int>(std::ceil(x + w)); ++px) {
                const float u = (px + 0.5f - x) / w * static_cast<float>(sw) - 0.5f;
                const float v = (py + 0.5f - y) / h * static_cast<float>(sh) - 0.5f;
                if (u < -0.5f || v < -0.5f || u > sw - 0.5f || v > sh - 0.5f) continue;
                const int u0 = std::clamp(static_cast<int>(std::floor(u)), 0, sw - 1);
                const int v0 = std::clamp(static_cast<int>(std::floor(v)), 0, sh - 1);
                const int u1 = std::min(u0 + 1, sw - 1), v1 = std::min(v0 + 1, sh - 1);
                const float fu = std::clamp(u - static_cast<float>(u0), 0.0f, 1.0f);
                const float fv = std::clamp(v - static_cast<float>(v0), 0.0f, 1.0f);
                const float weights[4] = {(1 - fu) * (1 - fv), fu * (1 - fv), (1 - fu) * fv, fu * fv};
                const int at[4] = {v0 * sw + u0, v0 * sw + u1, v1 * sw + u0, v1 * sw + u1};
                float c[4] = {};
                for (int k = 0; k < 4; ++k) {
                    const std::uint8_t *s = src + static_cast<std::size_t>(at[k]) * 4u;
                    const float a = s[3] / 255.0f * weights[k];
                    c[0] += s[0] * a;
                    c[1] += s[1] * a;
                    c[2] += s[2] * a;
                    c[3] += a;
                }
                if (c[3] > 0.0f)
                    over(px, py, c[0] / c[3] / 255.0f, c[1] / c[3] / 255.0f, c[2] / c[3] / 255.0f, c[3]);
            }
    }
};

} // namespace

bool TexturePack::build_keycaps(const std::string &signature,
                                const std::function<std::string(const std::string &)> &legend) {
    if (keycap_boxes_.empty() || signature == keycap_signature_) return false;
    keycap_signature_ = signature;
    const float scale = static_cast<float>(keycap_scale_);
    Canvas canvas{keycap_width_ * keycap_scale_, keycap_height_ * keycap_scale_, {}};
    canvas.pixels.assign(static_cast<std::size_t>(canvas.width) * canvas.height * 4u, 0u);
    // The pack's own blank keys (shaded as its other button sheets are),
    // when it has them at the canvas's size; else plain keys drawn here.
    bool drawn_keys = false;
    if (!keycap_base_.empty()) {
        const std::vector<std::uint8_t> bytes = read_file(directory_ / keycap_base_);
        int bw = 0, bh = 0, channels = 0;
        stbi_uc *base = bytes.empty() ? nullptr
                                      : stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &bw, &bh,
                                                              &channels, 4);
        if (base != nullptr && bw == static_cast<int>(canvas.width) && bh == static_cast<int>(canvas.height)) {
            std::memcpy(canvas.pixels.data(), base, canvas.pixels.size());
            drawn_keys = true;
        } else {
            std::cout << "[texpack] keycap base " << keycap_base_ << " not used: it must be " << canvas.width << "x"
                      << canvas.height << "\n";
        }
        if (base != nullptr) stbi_image_free(base);
    }
    for (const KeycapBox &box : keycap_boxes_) {
        // A light key with a darker front edge, outlined.
        const float x = (box.x + 0.4f) * scale, y = (box.y + 0.4f) * scale;
        const float w = (box.width - 0.8f) * scale, h = (box.height - 0.8f) * scale;
        const float radius = std::min(w, h) * 0.2f;
        if (!drawn_keys) canvas.round_rect(x - 0.35f * scale, y - 0.35f * scale, w + 0.7f * scale, h + 0.7f * scale,
                          radius + 0.35f * scale, 0x141418u);
        if (!drawn_keys)
            canvas.round_rect(x + 0.35f * scale, y + 0.35f * scale, w - 0.7f * scale, h - 0.7f * scale,
                              radius - 0.35f * scale, 0x9698A2u);
        const float edge = std::max(1.6f * scale, h * 0.14f);
        const float fx = x + 0.9f * scale, fy = y + 0.7f * scale;
        const float fw = w - 1.8f * scale, fh = h - 0.7f * scale - edge;
        if (!drawn_keys) canvas.round_rect(fx, fy, fw, fh, radius * 0.8f, 0xEEEEF2u);
        const std::string name = legend(box.name);
        if (name.empty()) continue;
        const std::vector<std::uint8_t> bytes = read_file(directory_ / keycap_legends_ / keycap_file_name(name));
        int lw = 0, lh = 0, channels = 0;
        stbi_uc *image = bytes.empty() ? nullptr
                                       : stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &lw,
                                                               &lh, &channels, 4);
        if (image == nullptr || lw <= 0 || lh <= 0) {
            if (image != nullptr) stbi_image_free(image);
            std::cout << "[texpack] no keycap legend for " << name << " (" << keycap_file_name(name) << ")\n";
            continue;
        }
        // Words smaller than single letters, all within the key's face.
        const float aspect = static_cast<float>(lw) / static_cast<float>(lh);
        float th = fh * (aspect > 1.6f ? 0.42f : 0.6f);
        float tw = th * aspect;
        if (tw > fw * 0.84f) {
            tw = fw * 0.84f;
            th = tw / aspect;
        }
        canvas.image(image, lw, lh, fx + (fw - tw) * 0.5f, fy + (fh - th) * 0.5f, tw, th);
        stbi_image_free(image);
    }
    auto replacement = std::make_shared<Replacement>();
    replacement->name = "keycaps #" + std::to_string(++keycap_builds_);
    replacement->texture_width = keycap_width_;
    replacement->texture_height = keycap_height_;
    replacement->covered_width = keycap_width_;
    replacement->covered_height = keycap_height_;
    replacement->width = canvas.width;
    replacement->height = canvas.height;
    {
        std::lock_guard lock(mutex_);
        decoded_bytes_ += canvas.pixels.size();
    }
    replacement->pixels = std::move(canvas.pixels);
    replacement->state.store(Replacement::State::Decoded, std::memory_order_release);
    files_[replacement->name] = replacement;
    auto &keyboard = prompt_entries_["keyboard"];
    keyboard[keycap_texture_] = replacement->name;
    if (prompt_variant_ == "keyboard") prompt_active_ = &keyboard;
    return true;
}

void TexturePack::set_prompt_variant(const std::string &name) {
    prompt_variant_ = name;
    const auto found = prompt_entries_.find(name);
    prompt_active_ = found != prompt_entries_.end() ? &found->second : nullptr;
}

void TexturePack::queue_preloads() {
    // The [preload] images first, in the order the file lists them: they are
    // shown first (a game's boot logos), so on a slow machine they must not
    // wait behind a long animation.
    if (!portablekit::env_set("NO_TEXTURE_PRELOAD")) {
        for (const TexturePackKey &key : preload_keys_) {
            const auto entry = lookup(entries_, key);
            if (entry == entries_.end() || entry->second.empty()) continue;
            auto [file, inserted] = files_.try_emplace(entry->second);
            if (!inserted) continue;
            auto replacement = std::make_shared<Replacement>();
            replacement->name = entry->second;
            replacement->file = directory_ / std::filesystem::path(entry->second);
            replacement->preloaded = true;
            file->second = replacement;
            request(*replacement);
        }
    }
    // Then every animation's images: each is shown for a moment only.
    for (const auto &[key, animation] : animations_) {
        for (const auto &[frame, milliseconds] : animation.frames) {
            auto [file, inserted] = files_.try_emplace(frame);
            if (!inserted) continue;
            auto replacement = std::make_shared<Replacement>();
            replacement->name = frame;
            replacement->file = directory_ / std::filesystem::path(frame);
            replacement->preloaded = true;
            file->second = replacement;
            request(*replacement);
        }
    }
    // Then everything in textures.bc7, in the order it lies there.
    std::vector<std::pair<std::uint64_t, const std::string *>> order;
    for (const auto &[name, image] : bundled_) order.emplace_back(image.offset, &name);
    std::sort(order.begin(), order.end());
    for (const auto &[offset, name] : order) {
        auto [file, inserted] = files_.try_emplace(*name);
        if (inserted) {
            auto replacement = std::make_shared<Replacement>();
            replacement->name = *name;
            replacement->file = directory_ / std::filesystem::path(*name);
            replacement->preloaded = true;
            file->second = replacement;
            request(*replacement);
        }
        ahead_.push_back(file->second.get());
    }
    if (texture_pack_trace() && !queue_.empty())
        std::cout << "[texpack] preloading " << queue_.size() << " images\n";
}

void TexturePack::open_bundle(TextureBundle kind) {
    bundle_astc_ = kind == TextureBundle::Astc;
    const char *const file = bundle_astc_ ? "textures.astc" : "textures.bc7";
    bundle_.open(directory_ / file, std::ios::binary);
    if (!bundle_) return;
    char magic[8]{};
    std::uint32_t counts[2]{};
    bundle_.read(magic, sizeof(magic));
    bundle_.read(reinterpret_cast<char *>(counts), sizeof(counts));
    std::string index;
    if (bundle_ && std::memcmp(magic, bundle_astc_ ? "PKASTC\0\1" : "PKBC7\0\0\1", 8) == 0 && counts[1] < (64u << 20u)) {
        index.resize(counts[1]);
        bundle_.read(index.data(), static_cast<std::streamsize>(index.size()));
    }
    bool good = static_cast<bool>(bundle_) && !index.empty();
    std::size_t at = 0u;
    const auto take = [&](auto &value) {
        if (at + sizeof(value) > index.size()) return void(good = false);
        std::memcpy(&value, index.data() + at, sizeof(value));
        at += sizeof(value);
    };
    for (std::uint32_t i = 0; good && i < counts[0]; ++i) {
        std::uint16_t length = 0u, size[4]{};
        take(length);
        if (!good || at + length > index.size()) {
            good = false;
            break;
        }
        std::string name = index.substr(at, length);
        at += length;
        Bundled image;
        take(size);
        take(image.offset);
        take(image.bytes);
        image.width = size[0], image.height = size[1], image.levels = size[2];
        image.compressed = size[3] == 0u;
        // The levels must fill the bytes exactly: the renderer copies by them.
        std::uint64_t expected = 0u;
        for (std::uint32_t level = 0; level < std::min(image.levels, 16u); ++level) {
            const std::uint64_t w = std::max(image.width >> level, 1u), h = std::max(image.height >> level, 1u);
            expected += image.compressed ? (w + 3u) / 4u * ((h + 3u) / 4u) * 16u : w * h * 4u;
        }
        if (!good || image.width == 0u || image.height == 0u || image.width > kMaxImageSide ||
            image.height > kMaxImageSide || image.levels != std::bit_width(std::max(image.width, image.height)) ||
            expected != image.bytes)
            good = false;
        else
            bundled_.emplace(std::move(name), image);
    }
    if (!good) {
        std::cerr << "[texpack] " << file << " is damaged or of another version; the PNG files are used\n";
        bundled_.clear();
        bundle_.close();
        return;
    }
    std::cout << "[texpack] " << bundled_.size() << " images from " << file << "\n";
}

bool TexturePack::read_bundled(Replacement &replacement) {
    const auto found = bundled_.find(replacement.name);
    if (found == bundled_.end()) return false;
    // Padded for [hashranges]: only from the PNG file (see decode()).
    if (!replacement.preloaded && (replacement.covered_width < replacement.texture_width ||
                                   replacement.covered_height < replacement.texture_height))
        return false;
    const Bundled &image = found->second;
    std::vector<std::uint8_t> pixels(image.bytes);
    {
        std::lock_guard lock(bundle_mutex_);
        bundle_.clear();
        bundle_.seekg(static_cast<std::streamoff>(image.offset));
        bundle_.read(reinterpret_cast<char *>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        if (!bundle_) return false;
    }
    replacement.width = image.width;
    replacement.height = image.height;
    replacement.levels = image.levels;
    replacement.compressed = image.compressed;
    replacement.astc = bundle_astc_;
    {
        std::lock_guard lock(mutex_);
        decoded_bytes_ += pixels.size();
    }
    replacement.pixels = std::move(pixels);
    if (texture_pack_trace())
        std::cout << "[texpack] read " << replacement.name << " " << image.width << "x" << image.height << "\n";
    replacement.state.store(Replacement::State::Decoded, std::memory_order_release);
    return true;
}

void TexturePack::hurry(Replacement &replacement) {
    if (replacement.hurried) return;
    replacement.hurried = true;
    std::lock_guard lock(mutex_);
    const auto found = std::find(queue_.begin(), queue_.end(), &replacement);
    if (found == queue_.end()) return;
    queue_.erase(found);
    queue_.push_front(&replacement);
}

void TexturePack::request(Replacement &replacement) {
    if (replacement.state.load(std::memory_order_acquire) != Replacement::State::Unloaded) return;
    replacement.state.store(Replacement::State::Queued, std::memory_order_release);
    {
        std::lock_guard lock(mutex_);
        queue_.push_back(&replacement);
    }
    wake_.notify_one();
}

void TexturePack::consumed(Replacement &replacement) {
    std::size_t freed = replacement.pixels.size();
    std::vector<std::uint8_t>().swap(replacement.pixels);
    replacement.state.store(Replacement::State::Resident, std::memory_order_release);
    {
        std::lock_guard lock(mutex_);
        decoded_bytes_ -= std::min(decoded_bytes_, freed);
    }
    room_.notify_all();
}

std::filesystem::path TexturePack::resolve(const std::string &name) {
    // Only the loader threads call this, one at a time under resolve_mutex_.
    if (!folded_scanned_) {
        folded_scanned_ = true;
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator(directory_, ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::string relative = std::filesystem::relative(it->path(), directory_, ec).generic_string();
            folded_names_.emplace(lower(relative), it->path());
        }
    }
    const auto found = folded_names_.find(lower(name));
    return found != folded_names_.end() ? found->second : std::filesystem::path{};
}

void TexturePack::loader_main() {
    place_thread(ThreadRole::Loading);
    for (;;) {
        Replacement *replacement = nullptr;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            room_.wait(lock, [&] { return stopping_ || decoded_bytes_ < (bundled_.empty() ? kMaxDecodedBytes : kMaxBundledBytes);
            });
            if (stopping_) return;
            if (queue_.empty()) continue;
            replacement = queue_.front();
            queue_.pop_front();
        }
        decode(*replacement);
    }
}

void TexturePack::decode(Replacement &replacement) {
    if (!bundled_.empty() && read_bundled(replacement)) return;
    replacement.levels = 0u;
    replacement.compressed = false;
    std::vector<std::uint8_t> bytes = read_file(replacement.file);
    if (bytes.empty()) {
        std::filesystem::path folded;
        {
            std::lock_guard lock(resolve_mutex_);
            folded = resolve(replacement.name);
        }
        if (!folded.empty()) bytes = read_file(folded);
    }
    int width = 0, height = 0, channels = 0;
    stbi_uc *image = bytes.empty() ? nullptr
                                   : stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width,
                                                           &height, &channels, 4);
    if (image == nullptr || width <= 0 || height <= 0 || width > kMaxImageSide || height > kMaxImageSide) {
        std::cerr << "[texpack] cannot use " << replacement.name << ": "
                  << (bytes.empty() ? "missing or unreadable"
                      : image == nullptr ? stbi_failure_reason()
                                         : "too large")
                  << "\n";
        if (image != nullptr) stbi_image_free(image);
        replacement.state.store(Replacement::State::Failed, std::memory_order_release);
        return;
    }
    // A [hashranges] image covers only part of the texture: pad it to the
    // size the whole texture would have at the same scale.
    std::uint32_t full_width = static_cast<std::uint32_t>(width);
    std::uint32_t full_height = static_cast<std::uint32_t>(height);
    if (!replacement.preloaded && replacement.covered_width != 0u && replacement.covered_width < replacement.texture_width)
        full_width = full_width * replacement.texture_width / replacement.covered_width;
    if (!replacement.preloaded && replacement.covered_height != 0u && replacement.covered_height < replacement.texture_height)
        full_height = full_height * replacement.texture_height / replacement.covered_height;
    full_width = std::min<std::uint32_t>(full_width, kMaxImageSide);
    full_height = std::min<std::uint32_t>(full_height, kMaxImageSide);
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(full_width) * full_height * 4u, 0u);
    for (int row = 0; row < height && static_cast<std::uint32_t>(row) < full_height; ++row)
        std::memcpy(pixels.data() + static_cast<std::size_t>(row) * full_width * 4u,
                    image + static_cast<std::size_t>(row) * static_cast<std::size_t>(width) * 4u,
                    static_cast<std::size_t>(std::min<std::uint32_t>(static_cast<std::uint32_t>(width), full_width)) * 4u);
    stbi_image_free(image);

    replacement.width = full_width;
    replacement.height = full_height;
    {
        std::lock_guard lock(mutex_);
        decoded_bytes_ += pixels.size();
    }
    replacement.pixels = std::move(pixels);
    if (texture_pack_trace())
        std::cout << "[texpack] decoded " << replacement.name << " " << full_width << "x" << full_height << "\n";
    replacement.state.store(Replacement::State::Decoded, std::memory_order_release);
}

TextureDumper::TextureDumper(std::filesystem::path directory) : directory_(std::move(directory)) {
    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    const std::filesystem::path ini = directory_ / "textures.ini";
    if (!std::filesystem::exists(ini, ec)) {
        // Images named by their key need no ini line; this makes the folder a
        // pack as it is.
        std::ofstream out(ini);
        out << "[options]\nversion = 1\nhash = xxh64\nignoreAddress = true\n\n[hashes]\n";
    }
    writer_ = std::thread([this] { writer_main(); });
}

TextureDumper::~TextureDumper() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    writer_.join();
}

void TextureDumper::dump(const GuestMemory &memory, const TextureState &texture, std::uint16_t max_seen_v,
                         const TexturePackOptions &options, const std::uint32_t *pixels) {
    TexturePackKey key;
    std::uint32_t covered_width = 0u, covered_height = 0u;
    if (!compute_texture_pack_key(memory, texture, max_seen_v, options, key, covered_width, covered_height)) return;
    const std::string name = format_texture_pack_key(key);
    std::lock_guard lock(mutex_);
    if (!written_.try_emplace(name, true).second) return;
    // Hundreds of textures load in the first seconds; drop rather than queue
    // without bound.
    if (jobs_.size() > 256u) return;
    Job job;
    job.path = directory_ / (name + ".png");
    job.width = covered_width;
    job.height = covered_height;
    job.pixels.resize(static_cast<std::size_t>(covered_width) * covered_height);
    for (std::uint32_t row = 0; row < covered_height; ++row)
        std::memcpy(job.pixels.data() + static_cast<std::size_t>(row) * covered_width,
                    pixels + static_cast<std::size_t>(row) * texture.width, covered_width * 4u);
    jobs_.push_back(std::move(job));
    wake_.notify_one();
}

void TextureDumper::writer_main() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
            if (jobs_.empty()) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        std::error_code ec;
        if (std::filesystem::exists(job.path, ec)) continue;
        int length = 0;
        unsigned char *png = stbi_write_png_to_mem(reinterpret_cast<const unsigned char *>(job.pixels.data()),
                                                   static_cast<int>(job.width * 4u), static_cast<int>(job.width),
                                                   static_cast<int>(job.height), 4, &length);
        if (png == nullptr) continue;
        std::ofstream out(job.path, std::ios::binary);
        out.write(reinterpret_cast<const char *>(png), length);
        STBIW_FREE(png);
    }
}

} // namespace portablekit::gpu
