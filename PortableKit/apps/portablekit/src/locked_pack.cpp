#include "locked_pack.hpp"

#include "app_home.hpp"
#include "auto_profile.hpp"

#include "app_paths.hpp"
#include "kernel/iso_image.hpp"
#include "profile.hpp"

#include "psprecomp/sha256.hpp"

#include "tiny_aes/aes.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <optional>
#include <span>
#include <random>
#include <vector>

namespace portablekit::app {
namespace {

namespace fs = std::filesystem;

constexpr char kMagic[8] = {'P', 'K', 'L', 'O', 'C', 'K', '0', '1'};
constexpr char kCheck[8] = {'U', 'N', 'L', 'O', 'C', 'K', 'E', 'D'};
constexpr char kKeyLabel[] = "PortableKit locked pack 1\n";
constexpr std::size_t kChunk = 1u << 20;

using Block = std::array<std::uint8_t, 16>;

// AES-128 in counter mode, keeping its place across calls of any length.
class Cipher {
public:
    Cipher(const Block &key, const Block &nonce) : counter_(nonce) { AES_init_ctx(&ctx_, key.data()); }
    void apply(std::uint8_t *bytes, std::size_t length) {
        for (std::size_t i = 0; i < length; ++i) {
            if (used_ == 16u) {
                stream_ = counter_;
                AES_ECB_encrypt(&ctx_, stream_.data());
                for (int b = 15; b >= 0 && ++counter_[static_cast<std::size_t>(b)] == 0u; --b) {
                }
                used_ = 0u;
            }
            bytes[i] ^= stream_[used_++];
        }
    }

private:
    AES_ctx ctx_{};
    Block counter_;
    Block stream_{};
    std::size_t used_{16u};
};

// The key, from the disc file's bytes. Empty when the file is not on the disc.
std::optional<Block> disc_key(const fs::path &iso_path, const std::string &key_file, std::string &message) {
    try {
        IsoImage iso(iso_path);
        const auto entry = iso.find(key_file);
        if (!entry || entry->directory) {
            message = "This disc image does not have " + key_file + ": it is not the game this pack is for.";
            return std::nullopt;
        }
        std::vector<std::uint8_t> bytes(kKeyLabel, kKeyLabel + sizeof(kKeyLabel) - 1u);
        const std::size_t label = bytes.size();
        bytes.resize(label + entry->size);
        const std::size_t got = iso.read(static_cast<std::uint64_t>(entry->lba) * IsoImage::kSectorSize,
                                         std::span<std::uint8_t>(bytes).subspan(label));
        if (got != entry->size) {
            message = "Could not read " + key_file + " from the disc image.";
            return std::nullopt;
        }
        const std::string hex = psprecomp::sha256_bytes(bytes);
        Block key{};
        for (std::size_t i = 0; i < key.size(); ++i)
            key[i] = static_cast<std::uint8_t>(std::stoul(hex.substr(2u * i, 2u), nullptr, 16));
        return key;
    } catch (const std::exception &e) {
        message = std::string("Could not read the disc image: ") + e.what();
        return std::nullopt;
    }
}

template <typename T> void put(std::vector<std::uint8_t> &out, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i) out.push_back(static_cast<std::uint8_t>(value >> (8u * i)));
}

template <typename T> bool take(const std::vector<std::uint8_t> &in, std::size_t &at, T &value) {
    if (at + sizeof(T) > in.size()) return false;
    value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) value |= static_cast<T>(static_cast<T>(in[at + i]) << (8u * i));
    at += sizeof(T);
    return true;
}

std::vector<std::uint8_t> read_whole(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

struct Item {
    std::string path;
    std::uint64_t size{};
    std::string sha256;
};

// Where the stamp of an unlocked archive is kept in a game's data folder.
fs::path stamp_path(const fs::path &data_dir) { return data_dir / "locked_pack.txt"; }

std::string archive_stamp(const fs::path &archive) {
    std::error_code ec;
    const auto size = fs::file_size(archive, ec);
    const auto time = fs::last_write_time(archive, ec).time_since_epoch().count();
    return archive.filename().string() + " " + std::to_string(size) + " " + std::to_string(static_cast<long long>(time));
}

} // namespace

fs::path locked_pack_path() {
    const HandProfile *edition = edition_profile();
    if (edition == nullptr || edition->get().locked_pack == nullptr) return {};
    const fs::path path = executable_directory() / edition->get().locked_pack;
    std::error_code ec;
    return fs::is_regular_file(path, ec) ? path : fs::path{};
}

bool lock_pack(const fs::path &folder, const fs::path &iso, const std::string &key_file, const fs::path &archive,
               std::string &message, const PackProgress &progress) {
    const std::optional<Block> key = disc_key(iso, key_file, message);
    if (!key) return false;
    std::vector<fs::path> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(folder, fs::directory_options::follow_directory_symlink, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec)) files.push_back(it->path());
    if (ec || files.empty()) {
        message = "Nothing to pack in " + path_text(folder) + (ec ? ": " + ec.message() : "");
        return false;
    }
    std::sort(files.begin(), files.end());
    std::vector<std::uint8_t> index(kCheck, kCheck + sizeof(kCheck));
    put<std::uint32_t>(index, static_cast<std::uint32_t>(files.size()));
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (progress) progress("Reading " + files[i].filename().string(), 0.5f * float(i) / float(files.size()));
        // Textual: the folder may reach its files through a link.
        const std::string relative = files[i].lexically_relative(folder).generic_string();
        if (relative.empty() || relative.starts_with("..")) {
            message = "Cannot place " + path_text(files[i]) + " in the pack.";
            return false;
        }
        const std::vector<std::uint8_t> bytes = read_whole(files[i]);
        put<std::uint16_t>(index, static_cast<std::uint16_t>(relative.size()));
        index.insert(index.end(), relative.begin(), relative.end());
        put<std::uint64_t>(index, bytes.size());
        const std::string hash = psprecomp::sha256_bytes(bytes);
        index.insert(index.end(), hash.begin(), hash.end());
    }
    Block nonce{};
    std::random_device random;
    for (auto &b : nonce) b = static_cast<std::uint8_t>(random());
    const fs::path partial = archive.string() + ".partial";
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    out.write(kMagic, sizeof(kMagic));
    out.write(reinterpret_cast<const char *>(nonce.data()), nonce.size());
    Cipher cipher(*key, nonce);
    cipher.apply(index.data(), index.size());
    out.write(reinterpret_cast<const char *>(index.data()), static_cast<std::streamsize>(index.size()));
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (progress) progress("Locking " + files[i].filename().string(), 0.5f + 0.5f * float(i) / float(files.size()));
        std::vector<std::uint8_t> bytes = read_whole(files[i]);
        cipher.apply(bytes.data(), bytes.size());
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    out.close();
    if (!out) {
        message = "Could not write " + path_text(partial);
        return false;
    }
    fs::rename(partial, archive, ec);
    if (ec) {
        message = "Could not write " + path_text(archive) + ": " + ec.message();
        return false;
    }
    message = std::to_string(files.size()) + " files locked into " + path_text(archive);
    return true;
}

bool unlock_pack(const fs::path &archive, const fs::path &iso, const std::string &key_file,
                 const fs::path &destination, const std::string &only_under, std::string &message,
                 const PackProgress &progress) {
    std::ifstream in(archive, std::ios::binary);
    char magic[sizeof(kMagic)]{};
    Block nonce{};
    in.read(magic, sizeof(magic));
    in.read(reinterpret_cast<char *>(nonce.data()), nonce.size());
    if (!in || std::memcmp(magic, kMagic, sizeof(kMagic)) != 0) {
        message = path_text(archive) + " is not a locked pack this program can open.";
        return false;
    }
    if (progress) progress("Reading the disc", 0.0f);
    const std::optional<Block> key = disc_key(iso, key_file, message);
    if (!key) return false;
    Cipher cipher(*key, nonce);

    // The check word and the index.
    std::vector<std::uint8_t> head(sizeof(kCheck) + 4u);
    in.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size()));
    cipher.apply(head.data(), head.size());
    if (!in || std::memcmp(head.data(), kCheck, sizeof(kCheck)) != 0) {
        message = "This disc image does not unlock the pack: it is not the disc the pack is for, or it was changed.";
        return false;
    }
    std::size_t at = sizeof(kCheck);
    std::uint32_t count = 0;
    take(head, at, count);
    std::vector<Item> items;
    items.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::vector<std::uint8_t> field(2u);
        in.read(reinterpret_cast<char *>(field.data()), 2);
        cipher.apply(field.data(), 2u);
        std::size_t p = 0;
        std::uint16_t length = 0;
        take(field, p, length);
        field.assign(length + 8u + 64u, 0u);
        in.read(reinterpret_cast<char *>(field.data()), static_cast<std::streamsize>(field.size()));
        cipher.apply(field.data(), field.size());
        if (!in) {
            message = path_text(archive) + " is cut short.";
            return false;
        }
        Item item;
        item.path.assign(field.begin(), field.begin() + length);
        p = length;
        take(field, p, item.size);
        item.sha256.assign(field.begin() + static_cast<std::ptrdiff_t>(p), field.end());
        // Only plain relative paths: nothing may land outside the destination.
        const fs::path relative = fs::path(item.path).lexically_normal();
        if (relative.is_absolute() || relative.has_root_name() || item.path.empty() ||
            (!relative.empty() && *relative.begin() == "..")) {
            message = path_text(archive) + " holds a path this program does not write: " + item.path;
            return false;
        }
        items.push_back(std::move(item));
    }

    // A wrong disc is told by the check word, before anything is written;
    // each file is written once its own hash matches.
    std::size_t written = 0;
    std::uint64_t total = 0, done = 0;
    for (const Item &item : items) total += item.size;
    for (const Item &item : items) {
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(item.size));
        in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        cipher.apply(bytes.data(), bytes.size());
        if (!in || psprecomp::sha256_bytes(bytes) != item.sha256) {
            message = item.path + " did not open correctly: the pack or the disc image is damaged.";
            return false;
        }
        done += item.size;
        if (progress)
            progress("Unlocking " + fs::path(item.path).filename().string(), total ? float(done) / float(total) : 1.0f);
        fs::path relative = fs::path(item.path).lexically_normal();
        if (!only_under.empty()) {
            auto part = relative.begin();
            if (part == relative.end() || *part != only_under) continue;
            fs::path rest;
            for (++part; part != relative.end(); ++part) rest /= *part;
            relative = rest;
        }
        const fs::path target = destination / relative;
        std::error_code ec;
        fs::create_directories(target.parent_path(), ec);
        std::ofstream file(target, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!file) {
            message = "Could not write " + path_text(target);
            return false;
        }
        ++written;
    }
    message = std::to_string(written) + " files unlocked into " + path_text(destination);
    return true;
}

bool unlock_pack_for_game(const fs::path &iso, const fs::path &data_dir, std::string &message,
                          const PackProgress &progress) {
    const fs::path archive = locked_pack_path();
    if (archive.empty()) return true;
    const std::string stamp = archive_stamp(archive);
    {
        std::ifstream in(stamp_path(data_dir));
        std::string previous;
        std::getline(in, previous);
        if (previous == stamp) return true;
    }
    if (!unlock_pack(archive, iso, edition_profile()->get().locked_pack_key_file, data_dir, "", message, progress))
        return false;
    std::ofstream(stamp_path(data_dir), std::ios::trunc) << stamp << "\n";
    return true;
}

} // namespace portablekit::app
