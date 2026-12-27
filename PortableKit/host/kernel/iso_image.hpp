#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace portablekit {

// Read-only ISO9660 view of a PSP UMD image. Paths are case-insensitive and
// use '/' separators relative to the image root (e.g. "PSP_GAME/USRDIR/DATA.BIN").
// Listings keep each name as the disc spells it: a game may hash the names
// it reads from a directory (God of War does) and look them up by its own
// mixed-case paths.
//
// The file may also be a ZIP (an Android app) that holds the image as
// assets/disc.iso, stored and not compressed: it is read where it lies.
class IsoImage {
public:
    static constexpr std::uint32_t kSectorSize = 2048u;

    struct Entry {
        std::uint32_t lba{};
        std::uint32_t size{};
        bool directory{};
        std::string name;  // the last component, as on the disc
    };

    explicit IsoImage(const std::filesystem::path &path);
    ~IsoImage();
    IsoImage(const IsoImage &) = delete;
    IsoImage &operator=(const IsoImage &) = delete;

    // From now on, a read that starts where an earlier one ended (a song or a
    // movie streamed in pieces) has the piece after it read on another
    // thread, so that the next read is a copy and not a wait for the drive.
    void enable_read_ahead();

    [[nodiscard]] std::optional<Entry> find(std::string path) const;
    [[nodiscard]] std::uint64_t size_bytes() const noexcept { return size_bytes_; }
    // Reads up to output.size() bytes at an absolute image offset.
    std::size_t read(std::uint64_t offset, std::span<std::uint8_t> output);
    [[nodiscard]] std::vector<std::string> list(std::string directory) const;

private:
    void scan_directory(std::uint32_t lba, std::uint32_t size, const std::string &prefix, int depth);
    [[nodiscard]] static std::string normalize(std::string path);

    struct ReadAhead;

    std::size_t read_now(std::uint64_t offset, std::span<std::uint8_t> output);

    std::filesystem::path path_;
    std::unique_ptr<ReadAhead> ahead_;
    std::ifstream file_;
    std::uint64_t base_{};  // where the image starts in the file
    std::uint64_t size_bytes_{};
    std::map<std::string, Entry> entries_;
};

} // namespace portablekit
