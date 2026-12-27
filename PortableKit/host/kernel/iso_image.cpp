#include "iso_image.hpp"

#include "background_thread.hpp"
#include "psprecomp/common.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <condition_variable>
#include <mutex>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>

namespace portablekit {
namespace {

std::uint32_t read_le32(const std::vector<std::uint8_t> &data, std::size_t offset) {
    return static_cast<std::uint32_t>(data[offset]) | (static_cast<std::uint32_t>(data[offset + 1]) << 8u) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 16u) | (static_cast<std::uint32_t>(data[offset + 3]) << 24u);
}

std::uint32_t le(const std::uint8_t *data, int bytes) {
    std::uint32_t value = 0u;
    for (int i = bytes; i-- > 0;) value = (value << 8u) | data[i];
    return value;
}

// Where the ZIP `file` keeps `name`, if it does and as it is: offset and size.
std::optional<std::pair<std::uint64_t, std::uint64_t>> stored_in_zip(std::ifstream &file, std::uint64_t file_size, std::string_view name) {
    const auto read = [&](std::uint64_t at, std::size_t size) {
        std::vector<std::uint8_t> data(size);
        file.clear();
        file.seekg(static_cast<std::streamoff>(at));
        file.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(size));
        data.resize(static_cast<std::size_t>(std::max<std::streamsize>(file.gcount(), 0)));
        return data;
    };
    const auto magic = read(0u, 4u);
    if (magic.size() != 4u || le(magic.data(), 4) != 0x04034B50u) return std::nullopt;
    const std::size_t tail_size = static_cast<std::size_t>(std::min<std::uint64_t>(file_size, 65557u));
    const auto tail = read(file_size - tail_size, tail_size);
    std::size_t end = tail.size() >= 22u ? tail.size() - 21u : 0u;
    while (end > 0u && le(tail.data() + end - 1u, 4) != 0x06054B50u) --end;
    if (end == 0u) return std::nullopt;
    const std::uint8_t *record = tail.data() + end - 1u;
    const auto directory = read(le(record + 16, 4), le(record + 12, 4));
    for (std::size_t at = 0u; at + 46u <= directory.size();) {
        const std::uint8_t *entry = directory.data() + at;
        if (le(entry, 4) != 0x02014B50u) break;
        const std::size_t length = le(entry + 28, 2);
        if (at + 46u + length > directory.size()) break;
        if (std::string_view(reinterpret_cast<const char *>(entry + 46), length) == name) {
            const std::uint64_t local = le(entry + 42, 4), size = le(entry + 24, 4);
            const auto head = read(local, 30u);
            if (le(entry + 10, 2) != 0u || head.size() != 30u || le(head.data(), 4) != 0x04034B50u) return std::nullopt;
            const std::uint64_t data = local + 30u + le(head.data() + 26, 2) + le(head.data() + 28, 2);
            if (data + size > file_size) return std::nullopt;
            return std::pair{data, size};
        }
        at += 46u + length + le(entry + 30, 2) + le(entry + 32, 2);
    }
    return std::nullopt;
}

} // namespace

// The piece read ahead, on a thread with its own handle on the image.
struct IsoImage::ReadAhead {
    static constexpr std::size_t kMaxPiece = 512u * 1024u;  // longer reads are loads, not streams

    enum class Stage { Empty, Asked, Reading, Ready };

    std::ifstream file;
    std::uint64_t base;
    std::mutex lock;
    std::condition_variable changed;
    Stage stage{Stage::Empty};
    bool stop{};
    std::uint64_t offset{};
    std::vector<std::uint8_t> data;
    std::array<std::uint64_t, 8> ends{};  // where the last reads ended
    std::size_t next_end{};
    std::thread thread;

    ReadAhead(const std::filesystem::path &path, std::uint64_t image_base) : file(path, std::ios::binary), base(image_base) {
        thread = std::thread([this] { run(); });
    }
    ~ReadAhead() {
        {
            const std::lock_guard guard(lock);
            stop = true;
        }
        changed.notify_all();
        thread.join();
    }

    void run() {
        place_thread(ThreadRole::Decoding);
        std::unique_lock guard(lock);
        while (true) {
            changed.wait(guard, [this] { return stop || stage == Stage::Asked; });
            if (stop) return;
            stage = Stage::Reading;
            guard.unlock();
            // Only this thread touches the data and the file while Reading.
            file.clear();
            file.seekg(static_cast<std::streamoff>(base + offset));
            file.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(data.size()));
            const auto count = static_cast<std::size_t>(file.gcount());
            guard.lock();
            data.resize(count);
            stage = Stage::Ready;
            changed.notify_all();
        }
    }

    // The bytes, if this very piece was read ahead. A piece on its way is
    // waited for; one not started yet is quicker to read at once.
    bool take(std::uint64_t at, std::span<std::uint8_t> output) {
        std::unique_lock guard(lock);
        if (stage == Stage::Empty || offset != at) return false;
        if (stage == Stage::Asked) {
            stage = Stage::Empty;
            return false;
        }
        changed.wait(guard, [this] { return stage == Stage::Ready; });
        if (data.size() < output.size()) return false;
        std::copy_n(data.begin(), output.size(), output.begin());
        stage = Stage::Empty;
        return true;
    }

    void after(std::uint64_t at, std::size_t size, std::uint64_t image_size) {
        const std::uint64_t end = at + size;
        const auto earlier = std::find(ends.begin(), ends.end(), at);
        const bool follows = at != 0u && earlier != ends.end();
        if (follows) *earlier = end;
        else ends[next_end++ % ends.size()] = end;
        if (!follows || size == 0u || size > kMaxPiece || end >= image_size) return;
        {
            const std::lock_guard guard(lock);
            if (stage == Stage::Reading) return;
            offset = end;
            data.resize(static_cast<std::size_t>(std::min<std::uint64_t>(size, image_size - end)));
            stage = Stage::Asked;
        }
        changed.notify_all();
    }
};

IsoImage::~IsoImage() = default;

void IsoImage::enable_read_ahead() {
    if (!ahead_) ahead_ = std::make_unique<ReadAhead>(path_, base_);
}

IsoImage::IsoImage(const std::filesystem::path &path) : path_(path), file_(path, std::ios::binary) {
    if (!file_) throw psprecomp::Error("Cannot open disc image: " + path.string());
    size_bytes_ = std::filesystem::file_size(path);
    if (const auto inside = stored_in_zip(file_, size_bytes_, "assets/disc.iso")) std::tie(base_, size_bytes_) = *inside;
    std::vector<std::uint8_t> primary(kSectorSize);
    if (read(16u * kSectorSize, primary) != primary.size() || primary[1] != 'C' || primary[2] != 'D' ||
        primary[3] != '0' || primary[4] != '0' || primary[5] != '1')
        throw psprecomp::Error("Not an ISO9660 image: " + path.string());
    const std::uint32_t root_lba = read_le32(primary, 156u + 2u);
    const std::uint32_t root_size = read_le32(primary, 156u + 10u);
    entries_[""] = Entry{root_lba, root_size, true};
    scan_directory(root_lba, root_size, "", 0);
}

std::string IsoImage::normalize(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    std::string result;
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (path[i] == '/' && (result.empty() || result.back() == '/')) continue;
        result.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(path[i]))));
    }
    while (!result.empty() && result.back() == '/') result.pop_back();
    return result;
}

void IsoImage::scan_directory(std::uint32_t lba, std::uint32_t size, const std::string &prefix, int depth) {
    if (depth > 16) return;
    std::vector<std::uint8_t> data(size);
    if (read(static_cast<std::uint64_t>(lba) * kSectorSize, data) != data.size()) return;
    std::size_t offset = 0u;
    while (offset < data.size()) {
        const std::uint8_t length = data[offset];
        if (length == 0u) {
            offset = (offset / kSectorSize + 1u) * kSectorSize;
            continue;
        }
        if (offset + length > data.size() || length < 34u) break;
        const std::uint8_t name_length = data[offset + 32u];
        const std::uint32_t entry_lba = read_le32(data, offset + 2u);
        const std::uint32_t entry_size = read_le32(data, offset + 10u);
        const bool directory = (data[offset + 25u] & 2u) != 0u;
        std::string name(reinterpret_cast<const char *>(data.data() + offset + 33u), name_length);
        offset += length;
        if (name_length == 1u && (name[0] == '\0' || name[0] == '\1')) continue;
        if (const auto version = name.find(';'); version != std::string::npos) name.resize(version);
        const std::string full = normalize(prefix.empty() ? name : prefix + "/" + name);
        entries_[full] = Entry{entry_lba, entry_size, directory, name};
        if (directory) scan_directory(entry_lba, entry_size, full, depth + 1);
    }
}

std::optional<IsoImage::Entry> IsoImage::find(std::string path) const {
    const auto found = entries_.find(normalize(std::move(path)));
    if (found == entries_.end()) return std::nullopt;
    return found->second;
}

std::size_t IsoImage::read(std::uint64_t offset, std::span<std::uint8_t> output) {
    if (offset >= size_bytes_) return 0u;
    output = output.first(static_cast<std::size_t>(std::min<std::uint64_t>(output.size(), size_bytes_ - offset)));
    if (!ahead_) return read_now(offset, output);
    const std::size_t count = ahead_->take(offset, output) ? output.size() : read_now(offset, output);
    ahead_->after(offset, count, size_bytes_);
    return count;
}

std::size_t IsoImage::read_now(std::uint64_t offset, std::span<std::uint8_t> output) {
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(base_ + offset));
    file_.read(reinterpret_cast<char *>(output.data()), static_cast<std::streamsize>(output.size()));
    return static_cast<std::size_t>(file_.gcount());
}

std::vector<std::string> IsoImage::list(std::string directory) const {
    const std::string prefix = normalize(std::move(directory));
    std::vector<std::string> names;
    for (const auto &[path, entry] : entries_) {
        if (path.empty() || path.size() <= prefix.size()) continue;
        if (!prefix.empty() && (path.compare(0, prefix.size(), prefix) != 0 || path[prefix.size()] != '/')) continue;
        const std::string rest = prefix.empty() ? path : path.substr(prefix.size() + 1u);
        if (rest.find('/') == std::string::npos) names.push_back(entry.name.empty() ? rest : entry.name);
    }
    return names;
}

} // namespace portablekit
