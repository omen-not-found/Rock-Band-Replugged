#pragma once

#include "ge_state.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// HD texture packs in the replacement format PPSSPP defined: a folder of PNG
// files and a textures.ini that maps texture hashes to them.
//
//   [options]
//   version = 1
//   hash = xxh64
//   ignoreAddress = true
//
//   [hashes]
//   0000000022585cbda625131a = ui/capcom.png
//
// A key is 24 hex digits. The first 16 are a 64-bit cache key: the texture's
// address in the high 32 bits (zero when the pack sets ignoreAddress), and in
// the low 32 bits its dimension word (log2 height << 8 | log2 width), XORed
// with the palette's hash for paletted formats. The last 8 are the hash of
// the texture's bytes as they sit in guest memory. The code here was written
// for this project from the format's public description and from the keys
// real packs use; see docs/SOURCE_PROVENANCE.md.
//
// This file knows nothing about Vulkan: it hashes textures, finds their
// replacement files and decodes those on worker threads. The renderer uploads
// the decoded images (replacement_textures.hpp).
namespace portablekit::gpu {

enum class ReplacementFilter : std::uint8_t { Auto, Nearest, Linear };

// One image file of a pack. Every texture whose key leads to the same file
// shares one of these, and so one GPU image.
struct Replacement {
    enum class State : std::uint8_t {
        Unloaded,  // nothing in memory; the renderer may request it
        Queued,    // waiting for a loader thread
        Decoded,   // pixels below are ready for the renderer to upload
        Resident,  // uploaded; the pixels have been freed
        Failed,    // missing or unreadable; never tried again
    };

    std::filesystem::path file;  // absolute
    std::string name;            // as the pack names it, for messages
    ReplacementFilter filter{ReplacementFilter::Auto};
    // [hashranges] let a pack replace only the top-left covered_width x
    // covered_height texels of a texture_width x texture_height texture; the
    // loader pads the image so it still covers the whole texture.
    std::uint32_t texture_width{};
    std::uint32_t texture_height{};
    std::uint32_t covered_width{};
    std::uint32_t covered_height{};

    // Loaded at start from textures.ini [preload] before the game asked for
    // it, so it is decoded as a whole image, never padded for [hashranges].
    bool preloaded{};

    // The renderer's: the frame it was first wanted and not yet on the GPU
    // (0 when it is there, or not wanted).
    std::uint64_t waiting_since{};
    bool hurried{};  // moved to the front of the queue once (TexturePack::hurry())

    std::atomic<State> state{State::Unloaded};
    // Written by a loader thread before it publishes Decoded, then read and
    // freed by the renderer's thread.
    std::uint32_t width{};
    std::uint32_t height{};
    std::vector<std::uint8_t> pixels;  // RGBA8, rows packed
    // From textures.bc7: `pixels` holds this many levels one after another,
    // largest first, in BC7 blocks or as RGBA8. 0: the one level of a PNG.
    std::uint32_t levels{};
    bool compressed{};
    bool astc{};  // compressed: ASTC 4x4 blocks from textures.astc, not BC7 ones

    // Owned by the renderer's thread: its GPU copy, or null.
    void *gpu{};

    // textures.ini [animations]: the texture is shown as a series of images,
    // once, from when it is first drawn, and the last image stays. Each image
    // is a replacement of its own; this one only times them.
    struct Frame {
        std::shared_ptr<Replacement> image;
        std::uint32_t milliseconds{};
    };
    std::vector<Frame> animation;
    // textures.ini [sounds]: played when the animation starts, after a delay.
    std::filesystem::path sound;
    std::uint32_t sound_delay{};
    // The renderer's: when this showing of the animation began, and when the
    // texture was last drawn (a texture away for a while plays it again).
    std::chrono::steady_clock::time_point started{};
    std::chrono::steady_clock::time_point seen{};
    bool running{};
};

// The two halves of a pack key.
struct TexturePackKey {
    std::uint64_t cache_key{};
    std::uint32_t data_hash{};
    bool operator==(const TexturePackKey &) const = default;
};

// <prefix>_TRACE_TEXTURE_PACK: log every lookup, decode and upload.
// textures.ini may list keys to decode as soon as the pack opens, for images
// the game shows the moment it starts (a title logo), before the queue of
// first-seconds textures would reach them:
//   [preload]
//   0000000022585cbda625131a = true
// <prefix>_NO_TEXTURE_PRELOAD turns that off.
// It may also animate a texture: a series of images, each shown so many
// milliseconds, played once from when the game first draws the texture (and
// again when it comes back after two seconds away); the last image stays.
// A sound may start with it, after a delay. The images are decoded when the
// pack opens.
//   [animations]
//   0000000022585cbda625131a = intro/a.png 1500, intro/b.png 80, intro/c.png 1
//   [sounds]
//   0000000022585cbda625131a = intro/power.wav 1500
// (a WAV at 44.1 kHz plays in every build; other formats need FFmpeg)
// <prefix>_NO_TEXTURE_ANIMATIONS shows the texture's plain replacement.
//
// A pack may also hold textures.bc7, made from its PNG files by
// tools/texture_bundle.py: the same images compressed for the GPU with their
// smaller sizes, in one file. Where the GPU reads BC7, they are used instead
// of the PNG files, and all of them are loaded and uploaded ahead, a few a
// frame from the start, so no texture appears late.
// For phones, whose GPUs read ASTC instead, textures.astc is the same file with
// 4x4 ASTC blocks (texture_bundle.py --astc).
// <prefix>_NO_TEXTURE_BUNDLE reads the PNG files.
enum class TextureBundle : std::uint8_t { None, Bc7, Astc };
[[nodiscard]] bool texture_pack_trace();

// "0000000022585cbda625131a"
[[nodiscard]] std::string format_texture_pack_key(const TexturePackKey &key);

enum class TexturePackHash : std::uint8_t { Xxh32, Xxh64 };

// What [options] says, plus the parts of the other sections that change a
// texture's key.
struct TexturePackOptions {
    TexturePackHash hash{TexturePackHash::Xxh64};
    bool ignore_address{};
    bool reduce_hash{};
    float reduce_hash_default{0.5f};
    bool ignore_mipmap{};
    std::uint32_t skip_last_dxt1_blocks_128x64{};
    std::uint32_t skip_last_dxt1_blocks_128x128{};
    // [hashranges] address,w,h = w,h
    std::unordered_map<std::uint64_t, std::pair<std::uint32_t, std::uint32_t>> hash_ranges;
    // [reducehashranges] w,h = factor
    std::unordered_map<std::uint32_t, float> reduce_hash_ranges;
};

// Hashes a texture the way the format defines. `max_seen_v` is the highest
// V a through-mode draw has read from a 512-texel-tall texture, which limits
// how many rows are hashed (0: not known, hash them all). Returns false when
// the texture cannot be hashed. Sets `covered_width` and `covered_height` to
// the part of the texture a [hashranges] entry names, or its full size.
bool compute_texture_pack_key(const GuestMemory &memory, const TextureState &texture, std::uint16_t max_seen_v,
                              const TexturePackOptions &options, TexturePackKey &key, std::uint32_t &covered_width,
                              std::uint32_t &covered_height);

// What a pack holds, for checking one before it is installed.
struct TexturePackInfo {
    TexturePackOptions options;
    std::size_t keys{};               // texture keys, from textures.ini and hash-named images
    std::vector<std::string> files;   // image files the keys name, relative to the pack, each once
    std::vector<std::string> games;   // the game IDs textures.ini's [games] lists
};

// The game IDs a textures.ini's [games] section lists; empty when it has none
// or cannot be read.
[[nodiscard]] std::vector<std::string> texture_pack_games(const std::filesystem::path &ini);

class TexturePack {
public:
    // Reads textures.ini (and the hash-named images in the folder itself) from
    // `directory`. Returns null with `error` set when there is no usable pack.
    // `variant` names a variant-<variant>.ini in the folder, read after
    // textures.ini so its entries replace the pack's own (alternative
    // button prompts, say); empty or missing reads none.
    static std::unique_ptr<TexturePack> open(const std::filesystem::path &directory, const std::string &game_id,
                                             std::string &error, const std::string &variant = {},
                                             TextureBundle bundle = TextureBundle::None);
    // The variants a pack folder offers: the <name> of each variant-<name>.ini.
    [[nodiscard]] static std::vector<std::string> variants(const std::filesystem::path &directory);
    // Reads a pack as open() does, without starting anything. False with
    // `error` set when open() would refuse it.
    static bool inspect(const std::filesystem::path &directory, const std::string &game_id, TexturePackInfo &info,
                        std::string &error);
    ~TexturePack();
    TexturePack(const TexturePack &) = delete;
    TexturePack &operator=(const TexturePack &) = delete;

    // Hashes `texture` and finds its replacement: null when the pack has none
    // or says to leave the texture alone. Hashing reads the whole texture, so
    // call it once per texture upload, never per draw.
    // `prompt_dependent`, when given, is set when a prompt variant names the
    // texture, so the renderer looks it up again when the variant changes.
    std::shared_ptr<Replacement> find(const GuestMemory &memory, const TextureState &texture,
                                      std::uint16_t max_seen_v, bool *prompt_dependent = nullptr);

    // Every variant-<name>.ini is also kept on its own, and one of them can
    // be put over the pack while the game runs: button prompts that follow
    // the device the player is using. Empty puts none. Takes effect on the
    // next find(); only the renderer's thread calls it.
    void set_prompt_variant(const std::string &name);
    [[nodiscard]] const std::string &prompt_variant() const noexcept { return prompt_variant_; }

    // keycaps.ini: a button atlas drawn as keyboard keys from the keys in
    // use, so its legends follow the player's bindings and keyboard layout.
    //
    //   [keycaps]
    //   texture = 0000000046bfc4eb2e3cc0e4   ; the atlas's key
    //   size = 128x64                        ; in texels
    //   scale = 8                            ; drawn at this many pixels a texel
    //   legends = keycaps                    ; folder of legend images
    //   base = keycaps/base.png              ; optional: the blank keys, drawn
    //                                        ; (size x scale), else plain keys
    //   [boxes]
    //   cross = 74,2,16,16                   ; x, y, width, height in texels
    //
    // Boxes are named as settings.ini binds them (input.bind.<name>). A
    // legend is an image named by keycap_file_name() of the key's name.
    [[nodiscard]] bool has_keycaps() const noexcept { return !keycap_boxes_.empty(); }
    // Draws the atlas with `legend(box name)` on each key ("A", "Space",
    // "Mouse Left"; empty: a blank key) and makes it the "keyboard" prompt
    // variant's image. Does nothing and returns false when `signature` is
    // the one it was last drawn for.
    bool build_keycaps(const std::string &signature, const std::function<std::string(const std::string &)> &legend);
    // "A" -> "A.png", "Left Shift" -> "Left_Shift.png"; any other byte as xHH.
    [[nodiscard]] static std::string keycap_file_name(const std::string &legend);

    // Starts decoding an Unloaded replacement on a loader thread. Only the
    // renderer's thread calls this and consumed().
    void request(Replacement &replacement);
    // Moves a queued image to the front: something on the screen waits for it.
    void hurry(Replacement &replacement);
    // The renderer has uploaded a Decoded replacement: frees its pixels and
    // marks it Resident.
    void consumed(Replacement &replacement);

    // The images of textures.bc7 still to be put on the GPU before a draw asks
    // for them; the renderer takes out those that are done.
    [[nodiscard]] std::vector<Replacement *> &ahead() noexcept { return ahead_; }

    [[nodiscard]] const std::filesystem::path &directory() const noexcept { return directory_; }
    [[nodiscard]] const TexturePackOptions &options() const noexcept { return options_; }
    [[nodiscard]] std::size_t entry_count() const noexcept { return entries_.size(); }

private:
    TexturePack() = default;
    // open() without the loader threads.
    static std::unique_ptr<TexturePack> parse(const std::filesystem::path &directory, const std::string &game_id,
                                              std::string &error, const std::string &variant = {});
    struct KeyHash {
        std::size_t operator()(const TexturePackKey &key) const noexcept {
            return static_cast<std::size_t>(key.cache_key * 0x9E3779B97F4A7C15ull ^ key.data_hash);
        }
    };
    bool load_ini(const std::filesystem::path &file, bool is_override, std::string &error);
    void scan_hash_named_files();
    // The pack's rule for a key, trying the wildcard forms the format allows
    // in its order; null when there is none.
    template <typename Map>
    [[nodiscard]] typename Map::const_iterator lookup(const Map &map, const TexturePackKey &key) const;
    [[nodiscard]] std::filesystem::path resolve(const std::string &name);
    void loader_main();
    void decode(Replacement &replacement);

    std::filesystem::path directory_;
    TexturePackOptions options_;
    std::vector<std::string> games_;  // [games]
    // Key -> file name relative to the pack; an empty name means "keep the
    // original texture".
    std::unordered_map<TexturePackKey, std::string, KeyHash> entries_;
    std::unordered_map<TexturePackKey, ReplacementFilter, KeyHash> filters_;
    // Each variant's own entries, by variant name, and the one in use.
    std::unordered_map<std::string, std::unordered_map<TexturePackKey, std::string, KeyHash>> prompt_entries_;
    const std::unordered_map<TexturePackKey, std::string, KeyHash> *prompt_active_{};
    std::string prompt_variant_;
    struct KeycapBox {
        std::string name;
        float x{}, y{}, width{}, height{};
    };
    void load_keycaps(const std::filesystem::path &file);
    std::vector<KeycapBox> keycap_boxes_;
    TexturePackKey keycap_texture_{};
    std::uint32_t keycap_width_{};
    std::uint32_t keycap_height_{};
    std::uint32_t keycap_scale_{4u};
    std::string keycap_legends_{"keycaps"};
    std::string keycap_base_;
    std::string keycap_signature_;
    std::uint32_t keycap_builds_{};
    // One Replacement per file name.
    std::unordered_map<std::string, std::shared_ptr<Replacement>> files_;
    // textures.ini [preload]: keys whose images are decoded when the pack
    // opens, ahead of the textures the game asks for in its first seconds.
    std::vector<TexturePackKey> preload_keys_;
    void queue_preloads();
    // textures.bc7: where each image lies in it.
    struct Bundled {
        std::uint32_t width{}, height{}, levels{}, bytes{};
        bool compressed{};
        std::uint64_t offset{};
    };
    std::unordered_map<std::string, Bundled> bundled_;
    std::ifstream bundle_;
    std::mutex bundle_mutex_;
    std::vector<Replacement *> ahead_;
    bool bundle_astc_{};
    void open_bundle(TextureBundle kind);
    bool read_bundled(Replacement &replacement);
    std::vector<std::shared_ptr<Replacement>> retired_preloads_;
    // The replacement for one image file, made on first use.
    std::shared_ptr<Replacement> image_for(const std::string &name, const TexturePackKey &key,
                                           const TextureState &texture, std::uint32_t covered_width,
                                           std::uint32_t covered_height);
    struct Animation {
        std::vector<std::pair<std::string, std::uint32_t>> frames;  // file, milliseconds
        std::string sound;
        std::uint32_t sound_delay{};
    };
    std::unordered_map<TexturePackKey, Animation, KeyHash> animations_;
    // Lower-case relative path -> path on disk, filled on the first name that
    // does not open as written: packs made on Windows do not always match
    // their files' case, and Linux file systems care.
    std::unordered_map<std::string, std::filesystem::path> folded_names_;
    bool folded_scanned_{};
    std::mutex resolve_mutex_;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable room_;
    std::deque<Replacement *> queue_;
    std::vector<std::thread> loaders_;
    bool stopping_{};
    // Bytes decoded but not yet taken by the renderer; the loaders pause above
    // a limit so a burst of requests cannot fill the host's memory.
    std::size_t decoded_bytes_{};
};

// <prefix>_TEXTURE_DUMP=<folder>: writes every texture the game uploads, once,
// as <key>.png into the folder, keyed the way a pack with `options` would key
// it, so a pack can be started from the dump. Runs on a background thread.
class TextureDumper {
public:
    explicit TextureDumper(std::filesystem::path directory);
    ~TextureDumper();
    TextureDumper(const TextureDumper &) = delete;
    TextureDumper &operator=(const TextureDumper &) = delete;
    // `pixels` is width x height RGBA8 (red in the low byte).
    void dump(const GuestMemory &memory, const TextureState &texture, std::uint16_t max_seen_v,
              const TexturePackOptions &options, const std::uint32_t *pixels);

private:
    struct Job {
        std::filesystem::path path;
        std::uint32_t width{};
        std::uint32_t height{};
        std::vector<std::uint32_t> pixels;
    };
    void writer_main();

    std::filesystem::path directory_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::unordered_map<std::string, bool> written_;
    bool stopping_{};
    std::thread writer_;
};

} // namespace portablekit::gpu
