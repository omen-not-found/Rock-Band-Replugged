#include "my_songs.hpp"
#include "music_video.hpp"
#include "song_lookup_js.hpp"

#if defined(PORTABLEKIT_HAS_RENDERER)

#include "app_paths.hpp"
#include "install/user_data.hpp"
#include "audio/audio_file.hpp"
#include "hle/hle_common.hpp"
#include "profile.hpp"
#include "gpu/vulkan_renderer.hpp"
#include "ui/layer.hpp"
#include "ui/save_screen.hpp"
#include "ui/text_input.hpp"
#include "ui/widgets.hpp"

#include "imgui.h"
#include "imgui_internal.h"
// A private PNG reader, as the texture pack has its own.
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <SDL3/SDL.h>

#include <atomic>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(PORTABLEKIT_HAS_AVFORMAT)
extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
}
#endif

#include <map>
#include <set>

#if defined(PORTABLEKIT_ANDROID_APP)
#include "platform/android_documents.hpp"
#endif

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace portablekit::unplugged {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

// A path as UTF-8. Never path::string() on Windows: it converts to the ANSI
// code page and throws on a name it cannot hold (a song named with a triangle, say).
std::string utf8(const fs::path &p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

// The screen is laid out on the game's own 960x544 song list (its capture is
// the background), so every position below is in those pixels.
constexpr float kScreenW = 960.0f;
constexpr float kScreenH = 544.0f;
constexpr float kListX0 = 318.0f, kListX1 = 893.0f;
constexpr float kRowTop = 137.0f, kRowPitch = 40.0f;
constexpr int kVisibleRows = 7;
constexpr float kTextX = 354.0f, kRightX = 890.0f;

const ImU32 kWhite = IM_COL32(238, 233, 218, 255);
const ImU32 kLabel = IM_COL32(160, 186, 190, 255);
const ImU32 kNew = IM_COL32(233, 214, 120, 255);
const ImU32 kBuilding = IM_COL32(150, 200, 205, 255);
const ImU32 kInGame = IM_COL32(150, 165, 168, 255);
const ImU32 kFailed = IM_COL32(230, 120, 100, 255);

constexpr const char *kAudioExtensions[] = {".mp3", ".flac", ".ogg", ".opus", ".m4a", ".wav"};
// Music videos: the song is made from their sound, and the video plays behind
// the highway (music_video.hpp). UNPLUGGED_NO_MUSIC_VIDEO: not offered.
constexpr const char *kVideoExtensions[] = {".mp4", ".mkv", ".webm", ".mov", ".m4v"};
// The build's tool runs, for its progress (Pocket Encore's one-file build
// runs about this many).
constexpr int kBuildSteps = 23;

// --- Places ------------------------------------------------------------------

// Whether songs can be made here. The tools need a PC: on a phone or a Switch
// the screen lists the songs and says how to bring more over.
// UNPLUGGED_MY_SONGS_DEVICE=1 shows that screen on a PC, 0 the PC's on a device.
bool makes_songs() {
    static const bool value = [] {
        if (const char *v = portablekit::env("MY_SONGS_DEVICE"); v != nullptr && *v != '\0') return *v == '0';
#if defined(__ANDROID__) || defined(__SWITCH__)
        return false;
#else
        return true;
#endif
    }();
    return value;
}

// A phone: songs come from a folder the player picks, and the prompts are
// buttons to tap. UNPLUGGED_MY_SONGS_DEVICE=phone shows it on a PC.
bool on_phone() {
#if defined(__ANDROID__)
    return true;
#else
    static const bool value = [] {
        const char *v = portablekit::env("MY_SONGS_DEVICE");
        return v != nullptr && std::string(v) == "phone";
    }();
    return value;
#endif
}

// On a device it is beside the saves' ms0: a Switch program may sit straight
// in the "switch" folder, and an app cannot write next to its own code.
fs::path inbox() {
    if (!makes_songs()) return portablekit::memory_stick_root().parent_path() / "My Songs";
    return portablekit::executable_directory() / "My Songs";
}
fs::path music() { return portablekit::memory_stick_root() / "PSP" / "GAME" / "ULUS10418" / "MUSIC"; }

// The song-tools folder beside the game (tools/make_song_tools.py): Pocket
// Encore, Node.js, Python with Demucs and its model, and the encoders, so
// nothing has to be installed. Empty when it is not there, or with
// <prefix>_NO_SONG_TOOLS=1.
fs::path song_tools() {
    std::error_code ec;
    if (portablekit::env("NO_SONG_TOOLS") != nullptr) return {};
    const fs::path place = portablekit::executable_directory() / "song-tools";
    return fs::is_regular_file(place / "pocket-encore" / "scripts" / "mksong.js", ec) ? place : fs::path{};
}

// Pocket Encore: <prefix>_POCKET_ENCORE, a "pocket-encore" folder next to the
// program, or the one in song-tools. Empty when there is none.
fs::path encore() {
    std::error_code ec;
    std::vector<fs::path> places;
    if (const char *named = portablekit::env("POCKET_ENCORE"); named != nullptr && *named != '\0') places.emplace_back(named);
    places.push_back(portablekit::executable_directory() / "pocket-encore");
    if (const fs::path tools = song_tools(); !tools.empty()) places.push_back(tools / "pocket-encore");
    for (const fs::path &place : places)
        if (fs::is_regular_file(place / "scripts" / "mksong.js", ec)) return place;
    return {};
}

// Node.js: a node folder next to Pocket Encore (how its portable copy is set
// up), or node on PATH.
fs::path node_program(const fs::path &encore_dir) {
    std::error_code ec;
#if defined(_WIN32)
    const char *exe = "node.exe";
    const char separator = ';';
#else
    const char *exe = "node";
    const char separator = ':';
#endif
    if (fs::is_regular_file(encore_dir / "node" / exe, ec)) return encore_dir / "node" / exe;
    // Next to the real folder, when the one next to the game is a link to it.
    const fs::path real = fs::weakly_canonical(encore_dir, ec);
    for (const fs::directory_entry &entry : fs::directory_iterator((ec ? encore_dir : real).parent_path(), ec)) {
        const std::string name = utf8(entry.path().filename());
        if (name.rfind("node", 0) == 0 && fs::is_regular_file(entry.path() / exe, ec)) return entry.path() / exe;
    }
    if (const char *path = std::getenv("PATH")) {
        std::stringstream parts(path);
        std::string dir;
        while (std::getline(parts, dir, separator))
            if (!dir.empty() && fs::is_regular_file(fs::path(dir) / exe, ec)) return fs::path(dir) / exe;
    }
    return {};
}

// --- Songs -------------------------------------------------------------------

struct Song {
    std::string id;      // the game's folder name
    std::string title;
    std::string artist;
    std::string album;
    int year{};
    std::string genre;   // one of the game's genres (kGenres)
    fs::path source;     // the file in My Songs, if there is one
    bool installed{};
    bool video{};        // a music video comes with it
    bool dlc{};          // a downloaded song: nothing of it can be changed here
    bool on{true};       // shown in Quickplay
};

// The genres the game's song list knows.
constexpr const char *kGenres[] = {"ALTERNATIVE", "BLUES", "CLASSIC ROCK", "COUNTRY", "EMO", "FUSION", "GLAM",
                                   "GRUNGE", "INDIE ROCK", "JAZZ", "METAL", "NOVELTY", "NU-METAL", "POP-ROCK",
                                   "PROG", "PUNK", "ROCK", "SOUTHERN ROCK", "URBAN"};

std::string upper(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

// The folder a file becomes: Z and up to 15 letters and digits of its name.
// Z keeps it apart from the official songs, which never start with one.
std::string song_id(const std::string &name) {
    std::string id = "Z";
    for (const unsigned char c : name) {
        if (std::isalnum(c) && c < 0x80) id += static_cast<char>(std::toupper(c));
        if (id.size() == 16u) break;
    }
    if (id.size() == 1u) id += "SONG";
    if (id == "ZZCUSTOMDB") id += "1";
    return id;
}

std::string trim(std::string text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    std::size_t start = 0;
    while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start]))) ++start;
    return text.substr(start);
}

// "Artist - Title.mp3" names both; anything else is the title alone.
void title_and_artist(const fs::path &file, std::string &title, std::string &artist) {
    const std::u8string u8 = file.stem().u8string();
    const std::string stem(u8.begin(), u8.end());
    if (const auto dash = stem.find(" - "); dash != std::string::npos) {
        artist = trim(stem.substr(0, dash));
        title = trim(stem.substr(dash + 3));
    } else {
        title = trim(stem);
        artist = "Unknown artist";
    }
    if (title.empty()) title = "Untitled";
}

// A string field of a small JSON file, unescaped enough for names.
std::string json_string(const std::string &text, const std::string &key) {
    const std::string marker = "\"" + key + "\"";
    std::size_t at = text.find(marker);
    if (at == std::string::npos) return {};
    at = text.find(':', at + marker.size());
    if (at == std::string::npos) return {};
    at = text.find('"', at);
    if (at == std::string::npos) return {};
    std::string value;
    for (std::size_t i = at + 1; i < text.size() && text[i] != '"'; ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) ++i;
        value += text[i];
    }
    return value;
}

std::string json_escape(const std::string &text) {
    std::string out;
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) < 0x20) continue;
        out += c;
    }
    return out;
}

std::string read_file(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

int current_year();

// A number field of a small JSON file, 0 when it has none.
int json_int(const std::string &text, const std::string &key) {
    const std::string marker = "\"" + key + "\"";
    std::size_t at = text.find(marker);
    if (at == std::string::npos) return 0;
    at = text.find(':', at + marker.size());
    return at == std::string::npos ? 0 : std::atoi(text.c_str() + at + 1);
}

// `text` with the string field `key` set to `value` (added after the first
// brace when it is missing).
std::string with_json_string(std::string text, const std::string &key, const std::string &value) {
    const std::string marker = "\"" + key + "\"";
    const std::string quoted = "\"" + json_escape(value) + "\"";
    std::size_t at = text.find(marker);
    std::size_t open = at == std::string::npos ? at : text.find('"', text.find(':', at + marker.size()));
    if (open == std::string::npos) {
        const std::size_t brace = text.find('{');
        if (brace == std::string::npos) return text;
        return text.insert(brace + 1, "\n " + marker + ": " + quoted + ",");
    }
    std::size_t close = open + 1;
    while (close < text.size() && text[close] != '"') close += text[close] == '\\' ? 2 : 1;
    return text.replace(open, close + 1 - open, quoted);
}

// `text` with the number field `key` set to `value`.
std::string with_json_int(std::string text, const std::string &key, int value) {
    const std::string marker = "\"" + key + "\"";
    std::size_t at = text.find(marker);
    if (at == std::string::npos) {
        const std::size_t brace = text.find('{');
        if (brace == std::string::npos) return text;
        return text.insert(brace + 1, "\n " + marker + ": " + std::to_string(value) + ",");
    }
    std::size_t start = text.find(':', at + marker.size());
    if (start == std::string::npos) return text;
    ++start;
    while (start < text.size() && text[start] == ' ') ++start;
    std::size_t end = start;
    while (end < text.size() && (std::isdigit(static_cast<unsigned char>(text[end])) || text[end] == '-')) ++end;
    return text.replace(start, end - start, std::to_string(value));
}

// A file's genre tag as one of the game's genres: the same name, then what
// the common ones are closest to, then ROCK.
std::string game_genre(const std::string &tag) {
    std::string g = upper(trim(tag));
    for (char &c : g)
        if (c == '_') c = ' ';
    for (const char *genre : kGenres)
        if (g == genre) return genre;
    const auto has = [&](const char *part) { return g.find(part) != std::string::npos; };
    if (has("NU METAL") || has("NU-METAL")) return "NU-METAL";
    if (has("METAL") || has("CORE")) return "METAL";
    if (has("PUNK")) return "PUNK";
    if (has("EMO")) return "EMO";
    if (has("GRUNGE")) return "GRUNGE";
    if (has("INDIE")) return "INDIE ROCK";
    if (has("ALTERNATIVE") || has("ALT")) return "ALTERNATIVE";
    if (has("PROG")) return "PROG";
    if (has("CLASSIC")) return "CLASSIC ROCK";
    if (has("SOUTHERN")) return "SOUTHERN ROCK";
    if (has("GLAM")) return "GLAM";
    if (has("JAZZ")) return "JAZZ";
    if (has("BLUES")) return "BLUES";
    if (has("COUNTRY") || has("FOLK")) return "COUNTRY";
    if (has("HIP") || has("RAP") || has("R&B") || has("RNB") || has("SOUL") || has("FUNK")) return "URBAN";
    if (has("FUSION")) return "FUSION";
    if (has("POP")) return "POP-ROCK";
    return "ROCK";
}

// The tags in a music file (title, artist, album, year, genre), read once
// per file and version: the screen looks at the folder every second.
struct Tags {
    std::string title, artist, album, genre;
    int year{};
};

Tags read_tags(const fs::path &file) {
    static std::map<std::string, std::pair<fs::file_time_type, Tags>> cache;
    std::error_code ec;
    const fs::file_time_type stamp = fs::last_write_time(file, ec);
    const std::u8string u8 = file.u8string();
    const std::string key(u8.begin(), u8.end());
    if (const auto hit = cache.find(key); hit != cache.end() && hit->second.first == stamp) return hit->second.second;
    Tags tags;
#if defined(PORTABLEKIT_HAS_AVFORMAT)
    AVFormatContext *format = nullptr;
    if (avformat_open_input(&format, key.c_str(), nullptr, nullptr) == 0) {
        // The container's tags, else the first stream's (as Ogg keeps them).
        const auto tag = [&](const char *name) -> std::string {
            const AVDictionaryEntry *e = av_dict_get(format->metadata, name, nullptr, AV_DICT_IGNORE_SUFFIX);
            for (unsigned i = 0; e == nullptr && i < format->nb_streams; ++i)
                e = av_dict_get(format->streams[i]->metadata, name, nullptr, AV_DICT_IGNORE_SUFFIX);
            return e != nullptr && e->value != nullptr ? trim(e->value) : std::string{};
        };
        tags.title = tag("title");
        tags.artist = tag("artist");
        if (tags.artist.empty()) tags.artist = tag("album_artist");
        tags.album = tag("album");
        tags.genre = tag("genre");
        const std::string date = tag("date").empty() ? tag("year") : tag("date");
        if (date.size() >= 4u && std::isdigit(static_cast<unsigned char>(date[0])))
            tags.year = std::atoi(date.substr(0, 4).c_str());
        avformat_close_input(&format);
    }
#endif
    cache[key] = {stamp, tags};
    return tags;
}

std::string lower_extension(const fs::path &file) {
    std::string e = utf8(file.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

bool videos_on() {
    static const bool off = portablekit::env("NO_MUSIC_VIDEO") != nullptr;
    return !off;
}

bool is_video(const fs::path &file) {
    const std::string extension = lower_extension(file);
    return videos_on() &&
           std::find(std::begin(kVideoExtensions), std::end(kVideoExtensions), extension) != std::end(kVideoExtensions);
}

// A file My Songs takes: music, or a music video.
bool is_audio(const fs::path &file) {
    const std::string extension = lower_extension(file);
    return std::find(std::begin(kAudioExtensions), std::end(kAudioExtensions), extension) != std::end(kAudioExtensions) ||
           is_video(file);
}

// The details the player set for a song not in the game yet, in
// My Songs\details\<ID>.json: they win over the file's tags and name.
fs::path details_file(const std::string &id) { return inbox() / "details" / (id + ".json"); }

void apply_details(Song &song) {
    std::error_code ec;
    const fs::path file = details_file(song.id);
    if (!fs::is_regular_file(file, ec)) return;
    const std::string text = read_file(file);
    if (const std::string v = json_string(text, "title"); !v.empty()) song.title = v;
    if (const std::string v = json_string(text, "artist"); !v.empty()) song.artist = v;
    if (const std::string v = json_string(text, "album"); !v.empty()) song.album = v;
    if (const int v = json_int(text, "year"); v > 0) song.year = v;
    if (const std::string v = json_string(text, "genre"); !v.empty()) song.genre = v;
}

void save_details(const Song &song) {
    std::error_code ec;
    fs::create_directories(details_file(song.id).parent_path(), ec);
    std::ofstream(details_file(song.id), std::ios::binary)
        << "{\n \"title\": \"" << json_escape(song.title) << "\",\n \"artist\": \"" << json_escape(song.artist)
        << "\",\n \"album\": \"" << json_escape(song.album) << "\",\n \"year\": " << song.year
        << ",\n \"genre\": \"" << json_escape(song.genre) << "\"\n}\n";
}

// --- Songs switched off --------------------------------------------------------

// The songs in the game that Quickplay does not show, by folder name, one a
// line in songs_off.txt beside the settings. Their folders stay in MUSIC
// (song_hidden keeps the game from seeing them), so a song is back at once and
// Pocket Encore's list of songs still has it. Any song not named is on.
// UNPLUGGED_NO_SONG_SWITCH=1: every song is on and the DLC is not listed.
bool song_switch() {
    static const bool off = portablekit::env("NO_SONG_SWITCH") != nullptr;
    return !off;
}

struct SongsOff {
    std::mutex mutex;
    std::set<std::string> ids;
};

fs::path songs_off_file() { return portablekit::install::user_data_directory() / "songs_off.txt"; }

SongsOff &songs_off() {
    static SongsOff value;
    static const bool loaded = [] {
        std::ifstream in(songs_off_file());
        std::string line;
        while (std::getline(in, line))
            if (const std::string id = upper(trim(line)); !id.empty() && id[0] != '#') value.ids.insert(id);
        return true;
    }();
    (void)loaded;
    return value;
}

bool song_on(const std::string &id) {
    if (!song_switch()) return true;
    SongsOff &off = songs_off();
    std::lock_guard lock(off.mutex);
    return !off.ids.contains(id);
}

// Returns whether it could be written down; it counts for this run either way.
bool switch_songs(const std::vector<std::string> &ids, bool on) {
    SongsOff &off = songs_off();
    std::lock_guard lock(off.mutex);
    bool changed = false;
    for (const std::string &id : ids) changed |= on ? off.ids.erase(id) != 0u : off.ids.insert(id).second;
    if (!changed) return true;
    std::ofstream out(songs_off_file(), std::ios::binary | std::ios::trunc);
    out << "# Songs switched off in My Songs, by folder name.\n";
    for (const std::string &id : off.ids) out << id << "\n";
    out.close();
    return static_cast<bool>(out);
}

// --- Downloaded songs ------------------------------------------------------------

struct Listed {
    std::string title, artist, album;
    int year{};
};

// The CRC-32 a song is listed under in the game's song lists.
std::uint32_t song_crc(const std::string &id) {
    std::uint32_t c = 0xffffffffu;
    for (const unsigned char byte : id) {
        c ^= byte;
        for (int k = 0; k < 8; ++k) c = (c & 1u) != 0u ? 0xedb88320u ^ (c >> 1u) : c >> 1u;
    }
    return ~c;
}

// Some of the game's texts were made UTF-8 twice (Motorhead's o).
std::string once_utf8(const std::string &text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c < 0x80u) { out += text[i]; continue; }
        if ((c != 0xc2u && c != 0xc3u) || i + 1u == text.size()) return text;
        out += static_cast<char>((c & 3u) << 6u | (static_cast<unsigned char>(text[++i]) & 0x3fu));
    }
    // Twice only if what is left is UTF-8 again.
    for (std::size_t i = 0; i < out.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(out[i]);
        const int more = c < 0x80u ? 0 : (c & 0xe0u) == 0xc0u ? 1 : (c & 0xf0u) == 0xe0u ? 2 : -1;
        if (more < 0 || i + static_cast<std::size_t>(more) >= out.size()) return text;
        for (int k = 0; k < more; ++k)
            if ((static_cast<unsigned char>(out[++i]) & 0xc0u) != 0x80u) return text;
    }
    return out;
}

// Every DLC folder has a list of all songs up to it: JBxxxxxx.STR.EDAT, 276
// bytes a song from 0x34 (the CRC-32 of the folder's name, the numbers of its
// title, artist and album in TEXT/STR_EN_jukebox.txt.EDAT at +0x10, the year at
// +0xa8). Reads one into `songs`; leaves out what it cannot read.
void read_song_list(const fs::path &folder, std::map<std::uint32_t, Listed> &songs) {
    std::error_code ec;
    std::string list;
    for (const fs::directory_entry &entry : fs::directory_iterator(folder, ec)) {
        const std::string name = upper(utf8(entry.path().filename()));
        if (name.starts_with("JB") && name.ends_with(".STR.EDAT")) list = read_file(entry.path());
    }
    std::vector<std::string> texts;
    std::istringstream lines(read_file(folder / "TEXT" / "STR_EN_jukebox.txt.EDAT"));
    std::string line;
    while (std::getline(lines, line)) texts.push_back(trim(line));
    constexpr std::size_t kFirst = 0x34u, kSize = 0x114u, kMost = 300u;
    if (list.size() < kFirst + kSize * kMost || texts.size() < 2u) return;
    const auto word = [&](std::size_t at) {
        const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(list[at + i])); };
        return byte(0) | byte(1) << 8u | byte(2) << 16u | byte(3) << 24u;
    };
    // The first line is a count, so text n is on line n + 1.
    const auto name = [&](std::uint32_t n) { return n > 0u && n + 1u < texts.size() ? once_utf8(texts[n + 1u]) : std::string{}; };
    const std::size_t count = std::min<std::size_t>(word(0), kMost);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = kFirst + i * kSize;
        Listed song{name(word(at + 0x10u)), name(word(at + 0x14u)), name(word(at + 0x18u)), static_cast<int>(word(at + 0xa8u))};
        if (song.year < 1900 || song.year > 2100) song.year = 0;
        if (!song.title.empty()) songs.emplace(word(at), std::move(song));
    }
}

// A downloaded song's names, from the lists read so far or its folder's own.
// The folder's name when there are none. Lists are read once: they are large
// for an SD card, and the screen looks every second.
Listed downloaded(const fs::path &folder, const std::string &id) {
    static std::map<std::uint32_t, Listed> songs;
    const std::uint32_t crc = song_crc(id);
    auto found = songs.find(crc);
    if (found == songs.end()) {
        read_song_list(folder, songs);
        found = songs.find(crc);
        if (found == songs.end()) found = songs.emplace(crc, Listed{id, {}, {}, 0}).first;
    }
    return found->second;
}

// The file every song folder of the game has.
constexpr const char *kSongFile = "BEATMATCH.STR.EDAT";
// The song database Pocket Encore keeps beside its songs, listing them all:
// without it the game does not show them.
constexpr const char *kDatabaseFolder = "ZZCUSTOMDB";
constexpr const char *kDatabaseFile = "PEDB.JSON";

// Moves a song out of the game, into My Songs/Removed.
std::error_code move_to_removed(const std::string &id) {
    std::error_code ec;
    const fs::path removed = inbox() / "Removed";
    fs::create_directories(removed, ec);
    fs::path target = removed / id;
    for (int n = 2; fs::exists(target, ec); ++n) target = removed / (id + "_" + std::to_string(n));
    fs::rename(music() / id, target, ec);
    return ec;
}

// Song folders copied into My Songs, on their own or in a MUSIC, GAME or PSP
// folder: into the game. One it has already goes to Removed. Returns how many.
int take_song_folders(const fs::path &from, std::string &problem, int depth = 0) {
    std::error_code ec;
    std::vector<fs::path> folders;
    for (fs::directory_iterator it(from, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const std::string name = utf8(it->path().filename());
        std::error_code e;
        if (it->is_directory(e) && !name.starts_with('.') && !(depth == 0 && (name == "Removed" || name == "logs" || name == "details")))
            folders.push_back(it->path());
    }
    int taken = 0;
    for (const fs::path &folder : folders) {
        const bool database = fs::is_regular_file(folder / kDatabaseFile, ec);
        if (!database && !fs::is_regular_file(folder / kSongFile, ec)) {
            if (depth < 4) taken += take_song_folders(folder, problem, depth + 1);
            continue;
        }
        const std::string id = database ? std::string(kDatabaseFolder) : upper(utf8(folder.filename()));
        fs::create_directories(music(), ec);
        std::error_code failed;
        if (fs::exists(music() / id, ec)) failed = move_to_removed(id);
        if (!failed) fs::rename(folder, music() / id, failed);
        if (!failed && !database) (void)switch_songs({id}, true);
        if (failed) problem = "Could not add " + id + ": " + failed.message();
        else if (!database) ++taken;
    }
    return taken;
}

// The songs in the game: those made with Pocket Encore (its PESONG.JSON in the
// folder) and the downloaded ones. Before them, every music file in My Songs not in the game yet.
std::vector<Song> scan() {
    std::vector<Song> songs;
    std::error_code ec;
    for (const fs::directory_entry &entry : fs::directory_iterator(music(), ec)) {
        if (!entry.is_directory(ec)) continue;
        const fs::path info = entry.path() / "PESONG.JSON";
        Song song;
        song.id = upper(utf8(entry.path().filename()));
        song.on = song_on(song.id);
        if (!fs::is_regular_file(info, ec)) {
            if (!song_switch() || song.id == kDatabaseFolder || !fs::is_regular_file(entry.path() / kSongFile, ec)) continue;
            const Listed listed = downloaded(entry.path(), song.id);
            song.title = listed.title;
            song.artist = listed.artist;
            song.album = listed.album;
            song.year = listed.year;
            song.installed = song.dlc = true;
            songs.push_back(std::move(song));
            continue;
        }
        const std::string text = read_file(info);
        song.title = json_string(text, "title");
        song.artist = json_string(text, "artist");
        song.album = json_string(text, "album");
        song.year = json_int(text, "year");
        song.genre = json_string(text, "genre");
        song.installed = true;
        song.video = !::unplugged::music_video::video_in(entry.path()).empty();
        if (song.title.empty()) song.title = song.id;
        songs.push_back(std::move(song));
    }
    std::vector<Song> ready;
    if (makes_songs()) for (const fs::directory_entry &entry : fs::directory_iterator(inbox(), ec)) {
        if (!entry.is_regular_file(ec) || !is_audio(entry.path())) continue;
        Song song;
        title_and_artist(entry.path(), song.title, song.artist);
        // The file's own tags win over its name.
        const Tags tags = read_tags(entry.path());
        if (!tags.title.empty()) song.title = tags.title;
        if (!tags.artist.empty()) song.artist = tags.artist;
        song.album = tags.album.empty() ? "My Songs" : tags.album;
        song.year = tags.year >= 1950 && tags.year <= 2100 ? tags.year : current_year();
        song.genre = game_genre(tags.genre);
        song.id = song_id(utf8(entry.path().stem()));
        song.source = entry.path();
        song.video = is_video(entry.path());
        apply_details(song);
        const auto in_game = std::find_if(songs.begin(), songs.end(), [&](const Song &s) { return s.id == song.id; });
        if (in_game != songs.end()) {
            in_game->source = entry.path();
            continue;
        }
        ready.push_back(std::move(song));
    }
    const auto by_title = [](const Song &a, const Song &b) {
        return a.dlc != b.dlc ? b.dlc : upper(a.title) < upper(b.title);
    };
    std::sort(ready.begin(), ready.end(), by_title);
    std::sort(songs.begin(), songs.end(), by_title);
    ready.insert(ready.end(), songs.begin(), songs.end());
    return ready;
}

// --- Building ----------------------------------------------------------------

// One build at a time, on a thread of its own; it carries on if the player
// leaves, and the song is in the game once it is done.
struct BuildState {
    std::mutex mutex;
    std::string id;       // the song being built, or the last one
    std::string title;
    fs::path log;         // Pocket Encore's build
    fs::path split_log;   // Demucs, when the song is split first
    bool splitting{};     // Demucs is running
    bool split{};         // the song is built from separated instruments
    bool running{};
    bool failed{};
    bool updating{};      // new details for a song in the game, not a build
    Clock::time_point started{};
};

BuildState &build_state() {
    static BuildState state;
    return state;
}

#if defined(_WIN32)
std::wstring quoted(const fs::path &path) { return L"\"" + path.wstring() + L"\""; }

// Runs a program without a console window, its output into `log`.
int run_logged(const std::wstring &command, const fs::path &directory, const fs::path &log) {
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, TRUE};
    HANDLE out = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return -1;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = out;
    startup.hStdError = out;
    startup.hStdInput = nullptr;
    PROCESS_INFORMATION process{};
    std::wstring line = command;
    const BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                        directory.c_str(), &startup, &process);
    CloseHandle(out);
    if (!started) return -1;
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(code);
}
#endif

int current_year() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    return local.tm_year + 1900;
}

// Demucs, to split a song into its instruments first: <prefix>_DEMUCS_PYTHON
// (a Python with demucs installed), or a demucs-venv folder next to Pocket
// Encore. Empty when there is none; songs are then built from the whole mix.
fs::path demucs_python(const fs::path &encore_dir) {
    std::error_code ec;
    if (const char *named = portablekit::env("DEMUCS_PYTHON"); named != nullptr && *named != '\0' &&
        fs::is_regular_file(named, ec))
        return named;
#if defined(_WIN32)
    if (const fs::path own = encore_dir.parent_path() / "python"; encore_dir.parent_path() == song_tools() &&
        fs::is_directory(own / "Lib" / "site-packages" / "demucs", ec))
        return own / "python.exe";
#endif
    const fs::path real = fs::weakly_canonical(encore_dir, ec);
    for (const fs::path &venv : {real.parent_path() / "demucs-venv", encore_dir.parent_path() / "demucs-venv",
                                 portablekit::executable_directory() / "demucs-venv"}) {
#if defined(_WIN32)
        const fs::path python = venv / "Scripts" / "python.exe";
#else
        const fs::path python = venv / "bin" / "python";
#endif
        if (fs::is_regular_file(python, ec)) return python;
    }
    return {};
}

// The disc this copy of the game plays from.
fs::path disc_image() {
    std::error_code ec;
    const fs::path beside = portablekit::executable_directory() / "game" / "disc.iso";
    if (fs::is_regular_file(beside, ec)) return beside;
    const auto installed = portablekit::install::find_installation(portablekit::install::user_data_directory());
    return installed ? installed->disc_image : fs::path{};
}

// The song-tools folder can be anywhere, and moves with the game: where its
// parts are now is written down for Pocket Encore before each run, and Python
// and Demucs are told to use nothing but what is in it.
void set_up_tools(const fs::path &encore_dir) {
    const fs::path tools = song_tools();
    if (tools.empty() || encore_dir != tools / "pocket-encore") return;
    const auto path = [](const fs::path &p) {
        const std::u8string u8 = p.generic_u8string();
        return json_escape(std::string(u8.begin(), u8.end()));
    };
    std::ofstream(encore_dir / "settings.json", std::ios::binary)
        << "{\n  \"music\": \"" << path(music()) << "\",\n  \"iso\": \"" << path(disc_image())
        << "\",\n  \"python\": \"" << path(tools / "python" / "python.exe") << "\",\n  \"at3tool\": \""
        << path(tools / "encoders" / "at3tool_compat.py") << "\",\n  \"mid2rbu\": \""
        << path(tools / "encoders" / "midi_to_rbu.py") << "\",\n  \"ffmpeg\": \""
        << path(tools / "encoders" / "flac_copy.py") << "\"\n}\n";
#if defined(_WIN32)
    SetEnvironmentVariableW(L"PYTHONNOUSERSITE", L"1");
    SetEnvironmentVariableW(L"PYTHONHOME", nullptr);
    SetEnvironmentVariableW(L"PYTHONPATH", nullptr);
    SetEnvironmentVariableW(L"HF_HOME", (tools / "model").c_str());
    // Without the model in the folder, Demucs fetches it the first time.
    std::error_code ec;
    const bool model = fs::is_directory(tools / "model" / "hub" / "models--adefossez--HTDemucs-6s" / "snapshots", ec);
    SetEnvironmentVariableW(L"HF_HUB_OFFLINE", model ? L"1" : nullptr);
#endif
}

// a + b, sample for sample, as a 16-bit 44.1 kHz WAV: Demucs' guitar and its
// "other" track, where rhythm guitars often land, become the game's guitar.
bool write_wav(const std::vector<std::int16_t> &pcm, unsigned channels, const fs::path &out);

bool mix_wavs(const fs::path &a, const fs::path &b, const fs::path &out) {
    const auto first = audio::decode_audio_file(a);
    const auto second = audio::decode_audio_file(b);
    if (first == nullptr || second == nullptr) return false;
    const unsigned channels = std::max(first->channels, second->channels);
    const std::size_t frames = std::max(first->frames(), second->frames());
    std::vector<std::int16_t> pcm(frames * channels);
    for (std::size_t f = 0; f < frames; ++f)
        for (unsigned c = 0; c < channels; ++c) {
            const int v = first->channel(f, c) + second->channel(f, c);
            pcm[f * channels + c] = static_cast<std::int16_t>(std::clamp(v, -32768, 32767));
        }
    return write_wav(pcm, channels, out);
}

// A video's sound as a 16-bit 44.1 kHz WAV, for the song build.
bool extract_audio(const fs::path &video, const fs::path &out) {
    const auto sound = audio::decode_audio_file(video);
    if (sound == nullptr || sound->frames() == 0u) return false;
    return write_wav(sound->samples, sound->channels, out);
}

bool write_wav(const std::vector<std::int16_t> &pcm, unsigned channels, const fs::path &out) {
    std::ofstream file(out, std::ios::binary);
    const auto u32 = [&](std::uint32_t v) { file.write(reinterpret_cast<const char *>(&v), 4); };
    const auto u16 = [&](std::uint16_t v) { file.write(reinterpret_cast<const char *>(&v), 2); };
    const std::uint32_t bytes = static_cast<std::uint32_t>(pcm.size() * 2u);
    file.write("RIFF", 4); u32(36u + bytes); file.write("WAVEfmt ", 8);
    u32(16u); u16(1u); u16(static_cast<std::uint16_t>(channels)); u32(44100u); u32(44100u * channels * 2u);
    u16(static_cast<std::uint16_t>(channels * 2u)); u16(16u);
    file.write("data", 4); u32(bytes);
    file.write(reinterpret_cast<const char *>(pcm.data()), bytes);
    return static_cast<bool>(file);
}

// The song's song.json in Pocket Encore's library: from separated stems when
// `stems` holds them (drums, bass, guitar, vocals, fill), else from the
// whole file, every part charted from the mix.
bool write_song_json(const Song &song, const fs::path &folder, const std::vector<std::pair<std::string, fs::path>> &stems) {
    const auto path = [](const fs::path &p) {
        const std::u8string u8 = p.generic_u8string();
        return json_escape(std::string(u8.begin(), u8.end()));
    };
    std::ofstream json(folder / "song.json", std::ios::binary);
    json << "{\n"
         << " \"folder\": \"" << song.id << "\",\n"
         << " \"title\": \"" << json_escape(song.title) << "\",\n"
         << " \"artist\": \"" << json_escape(song.artist) << "\",\n"
         << " \"album\": \"" << json_escape(song.album) << "\",\n"
         << " \"year\": " << song.year << ",\n"
         << " \"genre\": \"" << song.genre << "\",\n";
    if (stems.empty()) {
        json << " \"tiers\": { \"drums\": 1, \"guitar\": 1, \"bass\": 1, \"vocals\": 0, \"band\": 1 },\n"
             << " \"vocals\": 1,\n"
             << " \"stems\": { \"fill\": \"" << path(song.source) << "\" },\n"
             << " \"stemSource\": { \"type\": \"unknown\", \"quality\": \"medium\", \"notes\": \"added from the "
                "game's My Songs screen\" }\n";
    } else {
        json << " \"tiers\": { \"drums\": 2, \"guitar\": 2, \"bass\": 2, \"vocals\": 2, \"band\": 2 },\n"
             << " \"vocals\": 1,\n"
             << " \"stems\": { ";
        for (std::size_t i = 0; i < stems.size(); ++i)
            json << (i ? ", " : "") << "\"" << stems[i].first << "\": \"" << path(stems[i].second) << "\"";
        json << " },\n"
             << " \"stemSource\": { \"type\": \"ai\", \"tool\": \"demucs htdemucs_6s\", \"quality\": \"medium\", "
                "\"notes\": \"added from the game's My Songs screen; guitar = Demucs guitar + other; fill = piano\" }\n";
    }
    json << "}\n";
    return static_cast<bool>(json);
}

int run_command(const fs::path &program, const std::vector<std::string> &arguments, const fs::path &directory,
                const fs::path &log) {
#if defined(_WIN32)
    std::wstring command = quoted(program);
    for (const std::string &a : arguments) {
        const std::u8string u8(a.begin(), a.end());
        command += L" " + quoted(fs::path(u8));
    }
    return run_logged(command, directory, log);
#else
    std::string command = "cd \"" + directory.string() + "\" && \"" + program.string() + "\"";
    for (const std::string &a : arguments) command += " \"" + a + "\"";
    command += " > \"" + log.string() + "\" 2>&1";
    return std::system(command.c_str());
#endif
}


// Adds a song: split with Demucs when it is installed, then Pocket Encore
// builds it straight into the game's MUSIC folder, on a thread of its own.
// The video next to the built song (music_video.hpp), and video.ini with the
// silence the build put before the music, from its log ("lead-in: 3.00 s").
void keep_video(const fs::path &video, const fs::path &song_folder, const fs::path &log) {
    double lead = 0.0;
    std::ifstream in(log);
    for (std::string line; std::getline(in, line);)
        if (const auto at = line.find("lead-in: "); at != std::string::npos) lead = std::atof(line.c_str() + at + 9);
    std::error_code ec;
    fs::copy_file(video, song_folder / ("video" + lower_extension(video)), fs::copy_options::overwrite_existing, ec);
    std::ofstream(song_folder / "video.ini") << "offset = " << lead << "\n";
    (void)::unplugged::music_video::make_device_copy(song_folder);
}

// False when it cannot start.
bool start_build(const Song &song, std::string &problem) {
    const fs::path pe = encore();
    if (pe.empty()) {
        problem = "Pocket Encore is not next to the game (a pocket-encore folder).";
        return false;
    }
    const fs::path node = node_program(pe);
    if (node.empty()) {
        problem = "Node.js, which Pocket Encore needs, was not found.";
        return false;
    }
    BuildState &state = build_state();
    {
        std::lock_guard lock(state.mutex);
        if (state.running) {
            problem = "Another song is being added; wait for it to finish.";
            return false;
        }
    }
    std::error_code ec;
    const fs::path folder = pe / "songs" / song.id;
    fs::create_directories(folder, ec);
    const fs::path logs = inbox() / "logs";
    fs::create_directories(logs, ec);
    const fs::path python = demucs_python(pe);
    const fs::path log = logs / (song.id + ".log");
    const fs::path split_log = logs / (song.id + ".split.log");
    {
        std::lock_guard lock(state.mutex);
        state.id = song.id;
        state.title = song.title;
        state.log = log;
        state.split_log = split_log;
        state.splitting = !python.empty();
        state.split = !python.empty();
        state.running = true;
        state.failed = false;
        state.started = Clock::now();
    }
    std::error_code clear;
    fs::remove(log, clear);
    set_up_tools(pe);
    std::thread([original = song, pe, node, python, folder, log, split_log] {
        std::vector<std::pair<std::string, fs::path>> stems;
        const fs::path work = inbox() / "work" / original.id;
        std::error_code e;
        fs::remove_all(work, e);
        fs::create_directories(work, e);
        // A music video: the song is built from its sound.
        Song song = original;
        const bool video = is_video(original.source);
        if (video) {
            song.source = work / "video_sound.wav";
            if (!extract_audio(original.source, song.source)) {
                std::ofstream(log, std::ios::app) << "The video has no sound that can be read.\n";
                BuildState &s = build_state();
                std::lock_guard lock(s.mutex);
                s.splitting = s.running = false;
                s.failed = true;
                return;
            }
        }
        if (!python.empty()) {
            // htdemucs_6s: drums, bass, guitar, vocals, piano and other.
            const int split = run_command(python, {"-m", "demucs", "-n", "htdemucs_6s", "-o", utf8(work),
                                                   "--filename", "{stem}.{ext}", utf8(song.source)},
                                          work, split_log);
            const fs::path d = work / "htdemucs_6s";
            if (split == 0 && mix_wavs(d / "guitar.wav", d / "other.wav", work / "guitar.wav"))
                stems = {{"drums", d / "drums.wav"}, {"bass", d / "bass.wav"}, {"guitar", work / "guitar.wav"},
                         {"vocals", d / "vocals.wav"}, {"fill", d / "piano.wav"}};
            std::lock_guard lock(build_state().mutex);
            build_state().splitting = false;
            build_state().split = !stems.empty();
        }
        int code = write_song_json(song, folder, stems) ? 0 : 1;
        if (code == 0)
            code = run_command(node, {utf8(pe / "scripts" / "mksong.js"), utf8(folder / "song.json"), "--music",
                                      utf8(music()), "--out", utf8(music())},
                               pe, log);
        if (code == 0 && video) keep_video(original.source, music() / song.id, log);
        if (code == 0) fs::remove_all(work, e);
        BuildState &s = build_state();
        std::lock_guard lock(s.mutex);
        s.running = false;
        s.failed = code != 0;
    }).detach();
    return true;
}

// New details for a song already in the game: they go into its song.json in
// Pocket Encore's library, and Pocket Encore makes the song list again
// (--db-only). That rebuilds the song's folder in MUSIC, so a music video in
// it is set aside first and put back after. False when it cannot start.
bool start_update(const Song &song, std::string &problem) {
    const fs::path pe = encore();
    const fs::path node = pe.empty() ? fs::path{} : node_program(pe);
    const fs::path json = pe / "songs" / song.id / "song.json";
    std::error_code ec;
    if (pe.empty() || node.empty()) {
        problem = "Pocket Encore and Node.js are needed to change a song in the game.";
        return false;
    }
    if (!fs::is_regular_file(json, ec)) {
        problem = "This song was not made on this computer (no song.json in Pocket Encore's library).";
        return false;
    }
    BuildState &state = build_state();
    {
        std::lock_guard lock(state.mutex);
        if (state.running) {
            problem = "Another song is being added; wait for it to finish.";
            return false;
        }
        state.id = song.id;
        state.title = song.title;
        state.log = inbox() / "logs" / (song.id + ".details.log");
        state.split_log.clear();
        state.splitting = state.split = false;
        state.running = state.updating = true;
        state.failed = false;
        state.started = Clock::now();
    }
    fs::create_directories(inbox() / "logs", ec);
    std::string text = read_file(json);
    text = with_json_string(text, "title", song.title);
    text = with_json_string(text, "artist", song.artist);
    text = with_json_string(text, "album", song.album);
    text = with_json_int(text, "year", song.year);
    text = with_json_string(text, "genre", song.genre);
    std::ofstream(json, std::ios::binary) << text;
    set_up_tools(pe);
    std::thread([id = song.id, pe, node, json, log = state.log] {
        std::error_code e;
        const fs::path folder = music() / id;
        const fs::path aside = inbox() / "work" / (id + "_video");
        fs::remove_all(aside, e);
        fs::create_directories(aside, e);
        std::vector<fs::path> kept;
        for (const fs::directory_entry &entry : fs::directory_iterator(folder, e)) {
            const std::string name = utf8(entry.path().filename());
            if (name.rfind("video.", 0) != 0) continue;
            fs::rename(entry.path(), aside / entry.path().filename(), e);
            if (!e) kept.push_back(aside / entry.path().filename());
        }
        const int code = run_command(node, {utf8(pe / "scripts" / "mksong.js"), utf8(json), "--music", utf8(music()),
                                            "--out", utf8(music()), "--db-only"},
                                     pe, log);
        fs::create_directories(folder, e);
        for (const fs::path &file : kept) fs::rename(file, folder / file.filename(), e);
        fs::remove_all(aside, e);
        BuildState &s = build_state();
        std::lock_guard lock(s.mutex);
        s.running = s.updating = false;
        s.failed = code != 0;
    }).detach();
    return true;
}

// FIND DETAILS: MusicBrainz' best matches for a title and artist, found by
// song_lookup.js (tools/) with Node.js on a thread of its own.
struct Match {
    std::string title, artist, album, genre;
    int year{};
};

struct Lookup {
    std::mutex mutex;
    bool running{};
    std::string id;              // the song it is for
    std::vector<Match> matches;
    std::string error;
    int serial{};                // counts finished lookups
    Clock::time_point started{};
};

Lookup &lookup_state() {
    static Lookup state;
    return state;
}

// The game's genre for MusicBrainz' genres, most voted first: the first that
// names one of the game's, else the first's closest.
std::string genre_from(const std::vector<std::string> &genres) {
    for (const std::string &g : genres) {
        const std::string game = game_genre(g);
        if (game != "ROCK" || upper(g).find("ROCK") != std::string::npos) return game;
    }
    return genres.empty() ? std::string("ROCK") : game_genre(genres.front());
}

std::vector<Match> parse_matches(const std::string &text) {
    std::vector<Match> out;
    for (std::size_t at = text.find("{\"title\""); at != std::string::npos; at = text.find("{\"title\"", at + 1)) {
        const std::size_t end = text.find("]}", at);
        const std::string one = text.substr(at, end == std::string::npos ? std::string::npos : end + 2 - at);
        Match m;
        m.title = json_string(one, "title");
        m.artist = json_string(one, "artist");
        m.album = json_string(one, "album");
        m.year = json_int(one, "year");
        std::vector<std::string> genres;
        if (const std::size_t list = one.find("\"genres\""); list != std::string::npos) {
            const std::size_t open = one.find('[', list), close = one.find(']', list);
            for (std::size_t q = one.find('"', open); open != std::string::npos && q < close; ) {
                const std::size_t r = one.find('"', q + 1);
                if (r == std::string::npos || r > close) break;
                genres.push_back(one.substr(q + 1, r - q - 1));
                q = one.find('"', r + 1);
            }
        }
        m.genre = genre_from(genres);
        if (!m.title.empty()) out.push_back(std::move(m));
    }
    return out;
}

bool start_lookup(const std::string &id, const std::string &title, const std::string &artist, std::string &problem) {
    const fs::path pe = encore();
    const fs::path node = pe.empty() ? fs::path{} : node_program(pe);
    if (node.empty()) {
        problem = "Finding details needs Node.js (it comes with Pocket Encore).";
        return false;
    }
    Lookup &state = lookup_state();
    {
        std::lock_guard lock(state.mutex);
        if (state.running) return true;
        state.running = true;
        state.started = Clock::now();
        state.id = id;
        state.matches.clear();
        state.error.clear();
    }
    std::thread([id, title, artist, node] {
        std::error_code e;
        const fs::path work = inbox() / "work";
        fs::create_directories(work, e);
        const fs::path script = work / "song_lookup.js", out = work / (id + ".lookup.txt");
        std::ofstream(script, std::ios::binary) << kSongLookupJs;
        fs::remove(out, e);
        const int code = run_command(node, {utf8(script), title, artist}, work, out);
        const std::string text = read_file(out);
        Lookup &s = lookup_state();
        std::lock_guard lock(s.mutex);
        s.running = false;
        ++s.serial;
        s.matches = parse_matches(text);
        if (s.matches.empty())
            s.error = code != 0 || text.find("\"error\"") != std::string::npos
                          ? "Couldn't reach MusicBrainz. Check the internet connection."
                          : "Nothing found. Try the title and artist by hand, then FIND again.";
    }).detach();
    return true;
}

// The build's progress from its log: the tool runs so far, and the stage.
struct Progress {
    int percent{};
    std::string stage;
};

// Demucs' progress bar ("NN%|") in its log, 0-100.
int split_percent(const fs::path &log) {
    std::ifstream in(log, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t bar = text.rfind("%|");
    if (bar == std::string::npos) return 0;
    std::size_t start = bar;
    while (start > 0 && std::isdigit(static_cast<unsigned char>(text[start - 1]))) --start;
    return start < bar ? std::atoi(text.substr(start, bar - start).c_str()) : 0;
}

Progress read_progress(const fs::path &log) {
    Progress progress;
    std::ifstream in(log);
    std::string line;
    int steps = 0;
    while (std::getline(in, line)) {
        if (line.rfind("  $ ", 0) == 0) ++steps;
        if (line == "[audio]") progress.stage = "Encoding the audio";
        else if (line == "[preview]") progress.stage = "Making the preview";
        else if (line == "[chart]") progress.stage = "Charting the notes";
        else if (line == "[song database]") progress.stage = "Adding it to the song list";
    }
    progress.percent = std::min(97, steps * 100 / kBuildSteps);
    return progress;
}

// The log's last lines, for a build that failed.
std::string log_tail(const fs::path &log) {
    std::ifstream in(log);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line))
        if (!trim(line).empty()) lines.push_back(trim(line));
    std::string tail;
    for (std::size_t i = lines.size() > 2u ? lines.size() - 2u : 0u; i < lines.size(); ++i) tail += lines[i] + "\n";
    return tail;
}

// Takes a song out of the game: its folder goes to My Songs\Removed, so
// nothing is lost, and the game leaves out a song whose files are gone.
bool remove_song(const Song &song, std::string &problem) {
    if (const std::error_code ec = move_to_removed(song.id)) {
        problem = "Could not move the song out of the game: " + ec.message();
        return false;
    }
    (void)switch_songs({song.id}, true);
    return true;
}

// --- Art ---------------------------------------------------------------------

// The screen's art, made from the player's own game by
// tools/make_my_songs_art.py into the ui folder next to the program. Without
// it the panels are drawn plain.
struct Art {
    ImTextureData *background{};
    ImTextureData *header{};
};

ImTextureData *load_texture(const fs::path &file) {
    int w = 0, h = 0, channels = 0;
    const std::string bytes = read_file(file);
    if (bytes.empty()) return nullptr;
    stbi_uc *pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()), static_cast<int>(bytes.size()),
                                            &w, &h, &channels, 4);
    if (pixels == nullptr) return nullptr;
    auto *texture = IM_NEW(ImTextureData)();
    texture->Create(ImTextureFormat_RGBA32, w, h);
    std::copy_n(pixels, static_cast<std::size_t>(w) * h * 4u, static_cast<unsigned char *>(texture->GetPixels()));
    texture->UseColors = true;
    stbi_image_free(pixels);
    ImGui::RegisterUserTexture(texture);
    return texture;
}

const Art &art() {
    static const Art value = [] {
        return Art{load_texture(portablekit::install::ui_file("my_songs_background.png")),
                   load_texture(portablekit::install::ui_file("my_songs_header.png"))};
    }();
    return value;
}

// The game's own button sheet in the texture pack, as its prompts draw it:
// the PlayStation one, or the variant for the pad in use (variants/xbox/...).
// Null without a pack, or with UNPLUGGED_MY_SONGS_PLAIN_BUTTONS (the buttons
// are then drawn plain, as before).
constexpr const char *kButtonSheet = "0000000090aa250a3cae5523.png";
// The face buttons on the sheet (1024x512 layout; the uv works at any size),
// by where they sit on the pad: south, east, west, north.
struct SheetBox { float x0, y0, x1, y1; };
constexpr SheetBox kFaceBoxes[4] = {{590, 14, 722, 146}, {734, 14, 866, 146}, {878, 14, 1010, 146}, {14, 166, 146, 298}};

ImTextureData *button_sheet() {
    static const bool plain = portablekit::env("MY_SONGS_PLAIN_BUTTONS") != nullptr;
    if (plain) return nullptr;
    gpu::VulkanRenderer &renderer = ui::Layer::get().renderer();
    if (!renderer.texture_pack_open()) return nullptr;
    const std::string variant = renderer.texture_pack_prompt_variant();
    const std::string folder = renderer.texture_pack_folder();
    static std::map<std::string, ImTextureData *> sheets;
    const std::string key = folder + '|' + variant;
    if (const auto it = sheets.find(key); it != sheets.end()) return it->second;
    const fs::path dir = fs::path(std::u8string(folder.begin(), folder.end()));
    ImTextureData *sheet = nullptr;
    if (!variant.empty()) sheet = load_texture(dir / "variants" / variant / kButtonSheet);
    if (sheet == nullptr) sheet = load_texture(dir / kButtonSheet);
    sheets[key] = sheet;
    return sheet;
}

// --- Preview ---------------------------------------------------------------------

// Thirty seconds of a song, from about a third of the way in, on a sound
// stream of its own: the game's sound is paused while the screen is up.
class Preview {
public:
    ~Preview() { stop(); }

    void play(const fs::path &file) {
        stop();
        playing_ = file;
        job_ = std::make_shared<Job>();
        std::thread([job = job_, file] {
            job->audio = audio::decode_audio_file(file);
            job->done = true;
        }).detach();
    }

    void stop() {
        if (stream_ != nullptr) SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
        job_.reset();
        playing_.clear();
    }

    [[nodiscard]] bool playing(const fs::path &file) const { return !playing_.empty() && playing_ == file; }
    [[nodiscard]] bool loading() const { return job_ != nullptr && stream_ == nullptr; }

    // Starts the sound once the file is decoded; ends the preview after it.
    void tick() {
        if (job_ != nullptr && job_->done && stream_ == nullptr) start();
        if (stream_ != nullptr && SDL_GetAudioStreamQueued(stream_) == 0) stop();
    }

private:
    struct Job {
        std::atomic<bool> done{false};
        std::shared_ptr<const audio::DecodedAudio> audio;
    };

    void start() {
        const std::shared_ptr<const audio::DecodedAudio> decoded = job_->audio;
        if (decoded == nullptr || decoded->frames() == 0u) {
            stop();
            return;
        }
        constexpr std::size_t kRate = 44100u, kLength = 30u * kRate, kFade = kRate;
        const std::size_t total = decoded->frames();
        const std::size_t from = total > kLength ? std::min(total / 3u, total - kLength) : 0u;
        const std::size_t count = std::min(kLength, total - from);
        const unsigned channels = decoded->channels;
        std::vector<std::int16_t> pcm(decoded->samples.begin() + static_cast<std::ptrdiff_t>(from * channels),
                                      decoded->samples.begin() + static_cast<std::ptrdiff_t>((from + count) * channels));
        // A second's fade at each end, a little quieter than the game.
        for (std::size_t i = 0; i < count; ++i) {
            const float edge = std::min({1.0f, static_cast<float>(i) / kFade, static_cast<float>(count - i) / kFade});
            for (unsigned c = 0; c < channels; ++c) {
                std::int16_t &v = pcm[i * channels + c];
                v = static_cast<std::int16_t>(v * edge * 0.8f);
            }
        }
        SDL_AudioSpec spec{};
        spec.format = SDL_AUDIO_S16;
        spec.channels = static_cast<int>(channels);
        spec.freq = static_cast<int>(kRate);
        stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (stream_ == nullptr) {
            stop();
            return;
        }
        SDL_PutAudioStreamData(stream_, pcm.data(), static_cast<int>(pcm.size() * sizeof(std::int16_t)));
        SDL_FlushAudioStream(stream_);
        SDL_ResumeAudioStreamDevice(stream_);
    }

    fs::path playing_;
    std::shared_ptr<Job> job_;
    SDL_AudioStream *stream_{};
};

#if defined(PORTABLEKIT_ANDROID_APP)
// Songs being copied from a folder the player picked; it carries on when the
// screen is left.
struct Bringing {
    std::atomic<bool> running{false};
    std::atomic<int> copied{0};
    std::mutex mutex;
    std::string error;
};
Bringing &bringing() {
    static Bringing value;
    return value;
}
#endif

struct Sharing {
    std::atomic<bool> running{false};
    std::atomic<int> done{0}, total{0}, failed{0};
};
Sharing &sharing() {
    static Sharing value;
    return value;
}

// --- The screen ----------------------------------------------------------------

struct Row {
    enum class Kind { OpenFolder, HowTo, Bring, Share, Videos, VideoLook, AllDownloaded, Header, Song } kind{};
    int song{-1};
    std::string left;
    std::string right;
};

class Screen {
public:
    Screen() {
        if (!makes_songs()) take_copied();
        refresh();
        help_ = !makes_songs() && std::none_of(rows_.begin(), rows_.end(), [](const Row &r) { return r.kind == Row::Kind::Song; });
    }

    bool frame() {
        ui::Layer &layer = ui::Layer::get();
        const ImGuiIO &io = ImGui::GetIO();
        // Where the game's picture is: 960x544 scaled into the window.
        const float scale = std::min(io.DisplaySize.x / kScreenW, io.DisplaySize.y / kScreenH);
        origin_ = ImVec2((io.DisplaySize.x - kScreenW * scale) * 0.5f, 
                         // held upright: lower, nearer the thumbs
                         (io.DisplaySize.y - kScreenH * scale) * (io.DisplaySize.y > io.DisplaySize.x * 1.6f ? 0.75f : 0.5f));
        scale_ = scale;

        if (Clock::now() - last_scan_ > std::chrono::seconds(1)) {
#if defined(PORTABLEKIT_ANDROID_APP)
            check_bringing();
#endif
            refresh();
        }
        preview_.tick();
        check_sharing();
        if (const auto dropped = layer.take_dropped_file(); dropped && makes_songs()) add_dropped(*dropped);

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##my_songs", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
        draw_ = ImGui::GetWindowDrawList();
        bool keep = true;
        if (ui::text_input_open()) {
            ui::text_input_frame();
        } else if (details_) {
            details_input(layer);
            draw();
            draw_details();
        } else if (help_) {
            keep = help_input(layer);
            draw();
            if (help_) draw_help();
        } else {
            keep = handle_input(layer);
            draw();
        }
        ImGui::End();
        return keep;
    }

private:
    // --- Data
    void refresh() {
        songs_ = scan();
        last_scan_ = Clock::now();
        rows_.clear();
        if (makes_songs()) {
            rows_.push_back({Row::Kind::OpenFolder, -1, "(Open The Songs Folder)", {}});
            rows_.push_back({Row::Kind::Share, -1, "(Songs For Switch Or Phone)", {}});
        } else {
            if (on_phone()) rows_.push_back({Row::Kind::Bring, -1, "(Choose A Songs Folder)", {}});
            rows_.push_back({Row::Kind::HowTo, -1, "(How To Add Songs)", {}});
        }
        if (videos_on()) {
            rows_.push_back({Row::Kind::Videos, -1, "Music Videos", {}});
            rows_.push_back({Row::Kind::VideoLook, -1, "Video Look", {}});
        }
        int ready = 0, in_game = 0, in_game_on = 0, dlc = 0, dlc_on = 0;
        for (const Song &song : songs_) {
            (song.dlc ? dlc : song.installed ? in_game : ready)++;
            if (song.on) (song.dlc ? dlc_on : in_game_on) += song.installed ? 1 : 0;
        }
        const auto count = [](int on, int all) {
            if (on < all) return "(" + std::to_string(on) + " OF " + std::to_string(all) + " ON)";
            return "(" + std::to_string(all) + (all == 1 ? " SONG)" : " SONGS)");
        };
        any_dlc_on_ = dlc_on > 0;
        if (makes_songs()) rows_.push_back({Row::Kind::Header, -1, "READY TO ADD", "(" + std::to_string(ready) + (ready == 1 ? " SONG)" : " SONGS)")});
        for (int i = 0; i < static_cast<int>(songs_.size()); ++i)
            if (!songs_[i].installed) rows_.push_back({Row::Kind::Song, i, songs_[i].title, {}});
        rows_.push_back({Row::Kind::Header, -1, "IN THE GAME", count(in_game_on, in_game)});
        for (int i = 0; i < static_cast<int>(songs_.size()); ++i)
            if (songs_[i].installed && !songs_[i].dlc) rows_.push_back({Row::Kind::Song, i, songs_[i].title, {}});
        if (dlc > 0) {
            rows_.push_back({Row::Kind::Header, -1, "DLC", count(dlc_on, dlc)});
            rows_.push_back({Row::Kind::AllDownloaded, -1, "(All DLC Songs)", {}});
            for (int i = 0; i < static_cast<int>(songs_.size()); ++i)
                if (songs_[i].dlc) rows_.push_back({Row::Kind::Song, i, songs_[i].title, {}});
        }
        // Keep the same song selected across a refresh, also once it has
        // moved from ready to in the game.
        if (!selected_id_.empty()) {
            int same = -1, moved = -1;
            for (int r = 0; r < static_cast<int>(rows_.size()); ++r) {
                if (rows_[r].kind != Row::Kind::Song || songs_[rows_[r].song].id != selected_id_) continue;
                (songs_[rows_[r].song].installed == selected_installed_ ? same : moved) = r;
            }
            if (same >= 0 || moved >= 0) selected_ = same >= 0 ? same : moved;
        }
        selected_ = std::clamp(selected_, 0, static_cast<int>(rows_.size()) - 1);
        if (rows_[selected_].kind == Row::Kind::Header) move(1);
    }

    const Song *selected_song() const {
        const Row &row = rows_[selected_];
        return row.kind == Row::Kind::Song ? &songs_[row.song] : nullptr;
    }

    void remember_selection() {
        const Song *song = selected_song();
        selected_id_ = song != nullptr ? song->id : std::string{};
        selected_installed_ = song != nullptr && song->installed;
    }

    void move(int step) {
        int r = selected_;
        for (int tries = 0; tries < static_cast<int>(rows_.size()); ++tries) {
            r = std::clamp(r + step, 0, static_cast<int>(rows_.size()) - 1);
            if (rows_[r].kind != Row::Kind::Header) break;
            if (r == 0 || r == static_cast<int>(rows_.size()) - 1) step = -step;
        }
        if (rows_[r].kind != Row::Kind::Header && r != selected_) preview_.stop();
        if (rows_[r].kind != Row::Kind::Header) selected_ = r;
        confirm_remove_.clear();
        message_.clear();
        remember_selection();
    }

    void add_dropped(const fs::path &file) {
        if (!is_audio(file)) {
            message_ = videos_on() ? "Only music or video files can be added: MP3, FLAC, OGG, Opus, M4A, WAV, MP4, MKV, WebM or MOV."
                                   : "Only music files can be added: MP3, FLAC, OGG, Opus, M4A or WAV.";
            return;
        }
        std::error_code ec;
        fs::create_directories(inbox(), ec);
        fs::copy_file(file, inbox() / file.filename(), fs::copy_options::skip_existing, ec);
        message_ = ec ? "Could not copy the file into My Songs: " + ec.message() : "Added to My Songs: " + utf8(file.filename());
        refresh();
    }

    // The game's songs, for a Switch or a phone: those with a video first get
    // the small copy of it that plays there, then their folder opens.
    void share() {
        Sharing &state = sharing();
        if (state.running) return;
        std::vector<fs::path> folders;
        std::error_code ec;
        for (const fs::directory_entry &entry : fs::directory_iterator(music(), ec))
            if (entry.is_directory(ec) && videos_on() && ::unplugged::music_video::needs_device_copy(entry.path()))
                folders.push_back(entry.path());
        if (folders.empty()) {
            if (!ui::open_folder(music())) message_ = "Could not open " + utf8(music());
            return;
        }
        state.done = 0;
        state.failed = 0;
        state.total = static_cast<int>(folders.size());
        state.running = true;
        shared_ = true;
        std::thread([folders] {
            for (const fs::path &folder : folders) {
                if (!::unplugged::music_video::make_device_copy(folder)) ++sharing().failed;
                ++sharing().done;
            }
            sharing().running = false;
        }).detach();
    }

    void check_sharing() {
        Sharing &state = sharing();
        if (state.running) {
            shared_ = true;
            message_ = "Making small videos: " + std::to_string(std::min(state.done + 1, state.total.load())) + " of " +
                       std::to_string(state.total) + ". The folder opens when done.";
            return;
        }
        if (!shared_) return;
        shared_ = false;
        message_ = state.failed > 0 ? std::to_string(state.failed) + " video could not be made smaller." : "Ready: copy all its folders over.";
        if (!ui::open_folder(music())) message_ = "Could not open " + utf8(music());
    }
    bool shared_{};

    // --- A phone or a Switch: songs made on a PC, brought over.
    static std::string missing_database() {
        std::error_code ec;
        if (fs::exists(music() / kDatabaseFolder, ec)) return {};
        for (const Song &song : scan())
            if (song.installed && !song.dlc) return "Copy the ZZCUSTOMDB folder over too, or your songs stay hidden.";
        return {};
    }

    void take_copied() {
        std::string problem;
        const int taken = take_song_folders(inbox(), problem);
        if (problem.empty()) problem = missing_database();
        if (taken > 0) message_ = std::to_string(taken) + (taken == 1 ? " song added." : " songs added.");
        if (!problem.empty()) message_ = problem;
        if (taken > 0 || !problem.empty()) std::cout << "[songs] " << message_ << std::endl;
    }

#if defined(PORTABLEKIT_ANDROID_APP)
    void bring() {
        Bringing &state = bringing();
        if (state.running) return;
        const std::optional<std::string> picked = portablekit::android::pick_any_folder();
        if (!picked) return;
        state.copied = 0;
        state.running = true;
        help_ = false;
        brought_ = true;
        {
            std::lock_guard lock(state.mutex);
            state.error.clear();
        }
        std::thread([folder = *picked, target = inbox()] {
            std::string error;
            (void)portablekit::android::copy_folders_holding(folder, {kSongFile, kDatabaseFile}, target, bringing().copied, error);
            {
                std::lock_guard lock(bringing().mutex);
                bringing().error = error;
            }
            bringing().running = false;
        }).detach();
    }

    void check_bringing() {
        Bringing &state = bringing();
        const bool running = state.running;
        if (running) brought_ = true;
        if (!brought_) return;
        std::string problem;
        taken_ += take_song_folders(inbox(), problem);
        const int copied = taken_;
        if (running) {
            message_ = "Copying songs... " + std::to_string(copied) + " done. Keep the game open.";
            return;
        }
        brought_ = false;
        taken_ = 0;
        if (problem.empty()) problem = missing_database();
        std::lock_guard lock(state.mutex);
        if (!state.error.empty()) message_ = "Stopped after " + std::to_string(copied) + ": " + state.error;
        else if (!problem.empty()) message_ = problem;
        else if (copied == 0) message_ = "No songs in that folder. See How To Add Songs.";
        else message_ = std::to_string(copied) + (copied == 1 ? " song added." : " songs added.");
        std::cout << "[songs] " << message_ << std::endl;
    }
    bool brought_{};
    int taken_{};
#endif

    bool help_input(ui::Layer &layer) {
        if (!armed_) return handle_input(layer);
        const bool south = layer.confirm_south();
        const std::string hit = clicked_prompt();
        if (layer.take_back() || hit == "BACK" ||
            pressed({ImGuiKey_K, ImGuiKey_Backspace, ImGuiKey_Escape, south ? ImGuiKey_GamepadFaceRight : ImGuiKey_GamepadFaceDown})) {
            help_ = false;
            // Without songs there is nothing behind the instructions.
            return std::any_of(rows_.begin(), rows_.end(), [](const Row &r) { return r.kind == Row::Kind::Song; });
        }
        if (hit == "OK" || hit == "CHOOSE FOLDER" ||
            pressed({ImGuiKey_Space, ImGuiKey_Enter, ImGuiKey_KeypadEnter, south ? ImGuiKey_GamepadFaceDown : ImGuiKey_GamepadFaceRight})) {
#if defined(PORTABLEKIT_ANDROID_APP)
            bring();
#else
            help_ = false;
#endif
        }
        return true;
    }

    void draw_help() const {
        ImFont *body = ImGui::GetFont();
        draw_->AddRectFilled(at(kListX0, kRowTop), at(kListX1, kRowTop + kRowPitch * kVisibleRows), IM_COL32(10, 18, 22, 255));
        const bool phone = on_phone();
        const char *steps[] = {"On your PC, add the song in My Songs.", "There, open Songs For Switch Or Phone.",
                               phone ? "Copy all those folders to your phone, into Download/Songs."
                                     : "Copy all those folders to the SD card, into switch/Unplugged/My Songs.",
                               phone ? "Press CHOOSE FOLDER here and pick that Songs folder."
                                     : "Put the card back and open this screen."};
        float y = kRowTop + 38.0f;
        int number = 1;
        for (const char *step : steps) {
            draw_->AddCircleFilled(at(kListX0 + 40.0f, y), 19.0f * scale_, IM_COL32(20, 96, 98, 255));
            text(body, 25.0f, kListX0 + 40.0f, y, kWhite, std::to_string(number++), 0.5f);
            const float width = kListX1 - kListX0 - 100.0f;
            ImGui::PushFont(body, 28.0f * scale_);
            const float height = ImGui::CalcTextSize(step, nullptr, false, width * scale_).y / scale_;
            ImGui::PopFont();
            // text() centres the first line on y; two lines go up by half of one.
            text(body, 28.0f, kListX0 + 78.0f, y - (height > 44.0f ? height * 0.25f : 0.0f), kWhite, step, 0.0f, width);
            y += 68.0f;
        }
    }

    void activate() {
        const Row &row = rows_[selected_];
        if (row.kind == Row::Kind::HowTo) {
            help_ = true;
            message_.clear();
            return;
        }
        if (row.kind == Row::Kind::Share) {
            std::error_code ec;
            fs::create_directories(music(), ec);
            share();
            return;
        }
        if (row.kind == Row::Kind::Bring) {
#if defined(PORTABLEKIT_ANDROID_APP)
            bring();
#endif
            return;
        }
        if (row.kind == Row::Kind::Videos) {
            ::unplugged::music_video::set_enabled(!::unplugged::music_video::enabled());
            return;
        }
        if (row.kind == Row::Kind::VideoLook) {
            using ::unplugged::music_video::Look;
            const Look now = ::unplugged::music_video::look();
            ::unplugged::music_video::set_look(now == Look::Plain ? Look::Vignette : Look::Plain);
            return;
        }
        if (row.kind == Row::Kind::OpenFolder) {
            std::error_code ec;
            fs::create_directories(inbox(), ec);
            if (!ui::open_folder(inbox())) message_ = "Could not open " + utf8(inbox());
            return;
        }
        if (row.kind == Row::Kind::AllDownloaded) {
            std::vector<std::string> ids;
            for (const Song &song : songs_)
                if (song.dlc) ids.push_back(song.id);
            switch_to(ids, !any_dlc_on_);
            return;
        }
        const Song *song = selected_song();
        if (song == nullptr) return;
        if (song->installed && song_switch()) switch_to({song->id}, !song->on);
        else if (makes_songs()) open_details(*song);
    }

    // Songs shown in Quickplay, or not.
    void switch_to(const std::vector<std::string> &ids, bool on) {
        message_.clear();
        if (!switch_songs(ids, on)) message_ = "Could not save this. It counts until you close the game.";
        std::cout << "[songs] " << ids.size() << (ids.size() == 1u ? " song " : " songs ") << (on ? "on" : "off") << std::endl;
        refresh();
    }

    // The details page is for songs made here.
    static bool has_details(const Song *song) { return song != nullptr && makes_songs() && !song->dlc; }

    // --- The details page: a song's details, each editable, FIND DETAILS
    // to fill them from MusicBrainz, and SAVE (or ADD TO GAME).
    enum Field { kTitle, kArtist, kAlbum, kYear, kGenre, kFind, kSave, kFields };

    void set_field(int field, const std::string &text) { fields_[field] = text; }

    void open_details(const Song &song) {
        edit_ = song;
        if (edit_.genre.empty()) edit_.genre = "ROCK";
        if (edit_.year <= 0) edit_.year = current_year();
        set_field(kTitle, edit_.title);
        set_field(kArtist, edit_.artist);
        set_field(kAlbum, edit_.album);
        set_field(kYear, std::to_string(edit_.year));
        focus_ = edit_.installed ? kTitle : kSave;
        match_ = -1;
        seen_lookup_ = -1;
        details_ = true;
        message_.clear();
        preview_.stop();
    }

    // The fields' text into edit_.
    void take_fields() {
        edit_.title = trim(fields_[kTitle]);
        edit_.artist = trim(fields_[kArtist]);
        edit_.album = trim(fields_[kAlbum]);
        const int year = std::atoi(fields_[kYear].c_str());
        if (year >= 1900 && year <= 2100) edit_.year = year;
        if (edit_.title.empty()) edit_.title = "Untitled";
        if (edit_.artist.empty()) edit_.artist = "Unknown artist";
        if (edit_.album.empty()) edit_.album = "My Songs";
    }

    void use_match(int index) {
        std::lock_guard lock(lookup_state().mutex);
        const std::vector<Match> &matches = lookup_state().matches;
        if (index < 0 || index >= static_cast<int>(matches.size())) return;
        const Match &m = matches[index];
        match_ = index;
        set_field(kTitle, m.title);
        set_field(kArtist, m.artist);
        if (!m.album.empty()) set_field(kAlbum, m.album);
        if (m.year > 0) set_field(kYear, std::to_string(m.year));
        edit_.genre = m.genre;
        message_ = "Match " + std::to_string(index + 1) + " of " + std::to_string(matches.size()) +
                   (matches.size() > 1 ? ". Not this one? FIND DETAILS again shows the next." : ".");
    }

    void details_activate(int field) {
        focus_ = field;
        if (field <= kYear) {
            // The game's own keyboard: it takes a gamepad, the keyboard and
            // the mouse alike.
            static const char *titles[] = {"Song Name", "Artist", "Album", "Year"};
            ui::TextInputRequest request;
            request.title = titles[field];
            request.initial = fields_[field];
            request.max_length = field == kYear ? 4u : 60u;
            if (field == kYear) request.allowed = [](char32_t c) { return c >= U'0' && c <= U'9'; };
            else request.allowed = [](char32_t c) { return c >= 0x20 && c != 0x7f; };
            ui::open_text_input(std::move(request), [this, field](std::optional<std::string> text) {
                if (text) fields_[field] = trim(*text);
            });
            return;
        }
        if (field == kGenre) {
            step_genre(1);
            return;
        }
        if (field == kFind) {
            int count = 0;
            {
                std::lock_guard lock(lookup_state().mutex);
                if (lookup_state().running) return;
                if (lookup_state().id == edit_.id && lookup_state().serial == seen_lookup_)
                    count = static_cast<int>(lookup_state().matches.size());
            }
            if (count > 1) {
                use_match((match_ + 1) % count);
                return;
            }
            take_fields();
            match_ = -1;
            std::string problem;
            if (!start_lookup(edit_.id, edit_.title, edit_.artist, problem)) message_ = problem;
            else message_ = "Looking on MusicBrainz...";
            return;
        }
        // Save, or add to the game with these details.
        take_fields();
        save_details(edit_);
        std::string problem;
        if (edit_.installed) {
            if (start_update(edit_, problem)) {
                message_.clear();
                details_ = false;
            } else {
                message_ = problem;
            }
        } else if (!start_build(edit_, problem)) {
            message_ = problem;
        } else {
            details_ = false;
        }
        refresh();
    }

    void step_genre(int step) {
        constexpr int count = static_cast<int>(std::size(kGenres));
        int at = 0;
        for (int i = 0; i < count; ++i)
            if (edit_.genre == kGenres[i]) at = i;
        edit_.genre = kGenres[(at + step + count) % count];
    }

    // Where a field's row is, and which row is under a point.
    float field_top(int field) const { return kRowTop + kRowPitch * field; }
    int field_at(ImVec2 point) const {
        const float x = (point.x - origin_.x) / scale_, y = (point.y - origin_.y) / scale_;
        if (x < kListX0 || x > kListX1 || y < kRowTop || y >= kRowTop + kRowPitch * kFields) return -1;
        return static_cast<int>((y - kRowTop) / kRowPitch);
    }

    void details_input(ui::Layer &layer) {
        // A lookup that finished: its first match fills the fields.
        {
            int serial = 0;
            bool mine = false;
            std::string error;
            {
                std::lock_guard lock(lookup_state().mutex);
                serial = lookup_state().serial;
                mine = lookup_state().id == edit_.id && !lookup_state().running;
                error = lookup_state().error;
            }
            if (mine && serial != seen_lookup_ && match_ < 0 && message_ == "Looking on MusicBrainz...") {
                seen_lookup_ = serial;
                if (!error.empty()) message_ = error;
                else use_match(0);
            }
        }
        const bool south = layer.confirm_south();
        const ImGuiKey pad_confirm = south ? ImGuiKey_GamepadFaceDown : ImGuiKey_GamepadFaceRight;
        const ImGuiKey pad_back = south ? ImGuiKey_GamepadFaceRight : ImGuiKey_GamepadFaceDown;
        const std::string prompt_hit = clicked_prompt();
        if (layer.take_back() || prompt_hit == "BACK" || pressed({ImGuiKey_Backspace, ImGuiKey_Escape, pad_back}) ||
            ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            details_ = false;
            message_.clear();
            return;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp))
            focus_ = std::max(0, focus_ - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown))
            focus_ = std::min(kFields - 1, focus_ + 1);
        if (focus_ == kGenre) {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft)) step_genre(-1);
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight)) step_genre(1);
        }
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const int hovered = field_at(mouse);
        if (hovered >= 0 && (ImGui::GetIO().MouseDelta.x != 0.0f || ImGui::GetIO().MouseDelta.y != 0.0f)) focus_ = hovered;
        if (pressed({ImGuiKey_Space, ImGuiKey_Enter, ImGuiKey_KeypadEnter, pad_confirm}))
            details_activate(focus_);
        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered >= 0 && hovered != kGenre)
            details_activate(hovered);
        else if (!prompt_hit.empty() && prompt_hit != "FIND DETAILS")
            details_activate(focus_);
        if (prompt_hit == "FIND DETAILS" || pressed({ImGuiKey_F, ImGuiKey_GamepadFaceUp})) details_activate(kFind);
    }

    void draw_details() {
        ImFont *body = ImGui::GetFont();
        // Over the list: a panel with a row per field.
        draw_->AddRectFilled(at(kListX0, kRowTop), at(kListX1, kRowTop + kRowPitch * kFields), IM_COL32(10, 18, 22, 255));
        const char *labels[kFields] = {"Song Name", "Artist", "Album", "Year", "Genre", "", ""};
        bool looking = false;
        long long seconds = 0;
        {
            std::lock_guard lock(lookup_state().mutex);
            looking = lookup_state().running;
            seconds = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - lookup_state().started).count();
        }
        for (int f = 0; f < kFields; ++f) {
            const float top = field_top(f), mid = top + kRowPitch * 0.5f + 1.0f;
            if (f == focus_) {
                draw_->AddRectFilled(at(kListX0, top), at(kListX1, top + kRowPitch), IM_COL32(68, 70, 8, 255));
                draw_->AddRectFilled(at(kListX0, top), at(kListX1, top + 1.5f), IM_COL32(240, 240, 240, 255));
                draw_->AddRectFilled(at(kListX0, top + kRowPitch - 1.5f), at(kListX1, top + kRowPitch), IM_COL32(240, 240, 240, 255));
            }
            if (f == kFind) {
                text(body, 34.0f, (kListX0 + kListX1) * 0.5f, mid, kNew, looking ? "LOOKING... " + std::to_string(seconds) + " S" : std::string("FIND DETAILS ONLINE"), 0.5f);
                continue;
            }
            if (f == kSave) {
                text(body, 34.0f, (kListX0 + kListX1) * 0.5f, mid, kNew, edit_.installed ? "SAVE CHANGES" : "ADD TO GAME", 0.5f);
                continue;
            }
            text(body, 30.0f, kTextX - 20.0f, mid, kLabel, labels[f]);
            const float x0 = 486.0f, x1 = kListX1 - 12.0f;
            if (f == kGenre) {
                draw_->AddRectFilled(at(x0, top + 5.0f), at(x1, top + kRowPitch - 5.0f), IM_COL32(28, 36, 40, 255), 3.0f * scale_);
                text(body, 28.0f, x0 + 10.0f, mid, kWhite, "<  " + edit_.genre + "  >");
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && field_at(ImGui::GetIO().MousePos) == kGenre) {
                    const float mx = (ImGui::GetIO().MousePos.x - origin_.x) / scale_;
                    if (mx >= x0) step_genre(mx < (x0 + x1) * 0.5f ? -1 : 1);
                }
                continue;
            }
            // The box with the field's text; confirm or a click opens the keyboard.
            draw_->AddRectFilled(at(x0, top + 5.0f), at(x1, top + kRowPitch - 5.0f), IM_COL32(28, 36, 40, 255), 3.0f * scale_);
            draw_->AddRect(at(x0, top + 5.0f), at(x1, top + kRowPitch - 5.0f), IM_COL32(90, 110, 116, 255), 3.0f * scale_, 0, scale_);
            text(body, 28.0f, x0 + 10.0f, mid, kWhite, fitted(body, 28.0f, fields_[f], x1 - x0 - 20.0f, 1));
        }
    }

    // The file a preview plays: the song's own, else the preview the game has.
    fs::path preview_file() const {
        const Song *song = selected_song();
        if (song == nullptr) return {};
        std::error_code ec;
        if (!song->source.empty() && fs::is_regular_file(song->source, ec)) return song->source;
        const fs::path built = music() / song->id / "preview.flac";
        return fs::is_regular_file(built, ec) ? built : fs::path{};
    }

    void toggle_preview() {
        const fs::path file = preview_file();
        if (file.empty()) return;
        if (preview_.playing(file)) preview_.stop();
        else preview_.play(file);
    }

    void remove_selected() {
        const Song *song = selected_song();
        if (song == nullptr || !song->installed || song->dlc) return;
        {
            BuildState &state = build_state();
            std::lock_guard lock(state.mutex);
            if (state.running && state.id == song->id) return;
        }
        if (confirm_remove_ != song->id) {
            confirm_remove_ = song->id;
            return;
        }
        std::string problem;
        message_ = remove_song(*song, problem) ? "Taken out of the game. Its folder is in My Songs/Removed." : problem;
        confirm_remove_.clear();
        refresh();
    }

    // --- Input
    // The prompt clicked or tapped, by its label; empty for none.
    std::string clicked_prompt() const {
        if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return {};
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        for (const PromptBox &box : prompt_boxes_)
            if (mouse.x >= box.low.x && mouse.x < box.high.x && mouse.y >= box.low.y && mouse.y < box.high.y) return box.label;
        return {};
    }

    bool pressed(std::initializer_list<ImGuiKey> keys) const {
        for (const ImGuiKey key : keys)
            if (ImGui::IsKeyPressed(key, false)) return true;
        return false;
    }

    bool handle_input(ui::Layer &layer) {
        // Nothing counts until the button that opened the screen is let go.
        if (!armed_) {
            last_pointer_ = ImGui::GetIO().MousePos;
            armed_ = !ImGui::IsKeyDown(ImGuiKey_Space) && !ImGui::IsKeyDown(ImGuiKey_Enter) &&
                     !ImGui::IsKeyDown(ImGuiKey_GamepadFaceDown) && !ImGui::IsKeyDown(ImGuiKey_GamepadFaceRight) &&
                     !ImGui::IsMouseDown(ImGuiMouseButton_Left) && layer.gamepad_armed();
            (void)layer.take_back();
            return true;
        }
        const bool south = layer.confirm_south();
        const ImGuiKey pad_confirm = south ? ImGuiKey_GamepadFaceDown : ImGuiKey_GamepadFaceRight;
        const ImGuiKey pad_back = south ? ImGuiKey_GamepadFaceRight : ImGuiKey_GamepadFaceDown;
        const std::string prompt_hit = clicked_prompt();
        const bool preview_hit = prompt_hit == "PREVIEW" || prompt_hit == "STOP" || prompt_hit == "LOADING...";
        if (layer.take_back() || prompt_hit == "BACK" || pressed({ImGuiKey_K, ImGuiKey_Backspace, pad_back}) ||
            ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            return false;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp))
            move(-1);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown))
            move(1);
        if (const float wheel = ImGui::GetIO().MouseWheel; wheel != 0.0f) move(wheel > 0.0f ? -1 : 1);
        // The pointer selects the row under it when it moves, and a click
        // there activates it.
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const int hovered = row_at(mouse);
        // Not MouseDelta: a phone's first touch has none, there was no pointer before it.
        const bool pointer_moved = mouse.x != last_pointer_.x || mouse.y != last_pointer_.y;
        last_pointer_ = mouse;
        if (hovered >= 0 && pointer_moved &&
            rows_[hovered].kind != Row::Kind::Header && hovered != selected_) {
            preview_.stop();
            selected_ = hovered;
            pointed_ = Clock::now();
            confirm_remove_.clear();
            message_.clear();
            remember_selection();
        }
        if (pressed({ImGuiKey_Space, ImGuiKey_Enter, ImGuiKey_KeypadEnter, pad_confirm}) ||
            (!prompt_hit.empty() && prompt_hit != "REMOVE" && prompt_hit != "DETAILS" && !preview_hit) ||
            (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hovered == selected_ &&
             // A finger's first tap on a song only selects it: it does not switch it off by chance.
             (rows_[hovered].kind != Row::Kind::Song || Clock::now() - pointed_ > std::chrono::milliseconds(150))))
            activate();
        else if (const Song *song = selected_song();
                 has_details(song) && (prompt_hit == "DETAILS" || pressed({ImGuiKey_D, ImGuiKey_GamepadL1})))
            open_details(*song);
        if (details_) return true;
        if (pressed({ImGuiKey_J, ImGuiKey_Delete, ImGuiKey_GamepadFaceUp}) || prompt_hit == "REMOVE") remove_selected();
        if (pressed({ImGuiKey_E, ImGuiKey_P, ImGuiKey_GamepadFaceLeft}) || preview_hit) toggle_preview();
        if (pressed({ImGuiKey_LeftShift, ImGuiKey_RightShift, ImGuiKey_GamepadR1})) {
            selected_ = 0;
            activate();
        }
        return true;
    }

    // --- Drawing
    ImVec2 at(float x, float y) const { return ImVec2(origin_.x + x * scale_, origin_.y + y * scale_); }

    int first_visible() const {
        const int count = static_cast<int>(rows_.size());
        int first = std::clamp(selected_ - kVisibleRows / 2, 0, std::max(0, count - kVisibleRows));
        return first;
    }

    int row_at(ImVec2 point) const {
        const float x = (point.x - origin_.x) / scale_;
        const float y = (point.y - origin_.y) / scale_;
        if (x < kListX0 || x > kListX1 || y < kRowTop || y >= kRowTop + kRowPitch * kVisibleRows) return -1;
        const int r = first_visible() + static_cast<int>((y - kRowTop) / kRowPitch);
        return r < static_cast<int>(rows_.size()) ? r : -1;
    }

    void text(ImFont *font, float size, float x, float y, ImU32 color, const std::string &s, float align = 0.0f,
              float wrap = 0.0f) const {
        ImGui::PushFont(font, size * scale_);
        ImVec2 extent = ImGui::CalcTextSize(s.c_str(), nullptr, false, wrap > 0.0f ? wrap * scale_ : -1.0f);
        ImVec2 p = at(x, y);
        p.x -= extent.x * align;
        p.y -= ImGui::GetFontSize() * 0.5f;
        // A soft shadow, as the game's own text has.
        const ImU32 shadow = IM_COL32(0, 0, 0, 160);
        draw_->AddText(nullptr, 0.0f, ImVec2(p.x + scale_, p.y + scale_), shadow, s.c_str(), nullptr,
                       wrap > 0.0f ? wrap * scale_ : 0.0f);
        draw_->AddText(nullptr, 0.0f, p, color, s.c_str(), nullptr, wrap > 0.0f ? wrap * scale_ : 0.0f);
        ImGui::PopFont();
    }

    // A key or button, as the game draws its prompts: a white keycap with
    // the key's name, or a gamepad's coloured face button. Returns its width.
    float glyph(float x, float y, const std::string &key, ImU32 face, bool gamepad, float align) const {
        ImFont *font = ImGui::GetFont();
        const float size = 24.0f;
        ImGui::PushFont(font, size * scale_);
        const ImVec2 label = ImGui::CalcTextSize(key.c_str());
        ImGui::PopFont();
        const float h = 36.0f;
        if (touch_only(gamepad)) return 0.0f;
        const float w = gamepad ? h : std::max(h, label.x / scale_ + 14.0f);
        const float left = x - w * align;
        const int slot = key == "A" ? 0 : key == "B" ? 1 : key == "X" ? 2 : key == "Y" ? 3 : -1;
        if (gamepad && slot >= 0) {
            if (ImTextureData *sheet = button_sheet()) {
                const SheetBox &b = kFaceBoxes[slot];
                const float big = h * 1.15f, cx = left + w * 0.5f;
                draw_->AddImage(sheet->GetTexRef(), at(cx - big * 0.5f, y - big * 0.5f), at(cx + big * 0.5f, y + big * 0.5f),
                                ImVec2(b.x0 / 1024.0f, b.y0 / 512.0f), ImVec2(b.x1 / 1024.0f, b.y1 / 512.0f));
                return w;
            }
        }
        if (gamepad) {
            draw_->AddCircleFilled(at(left + w * 0.5f, y), h * 0.5f * scale_, IM_COL32(40, 40, 40, 255));
            draw_->AddCircle(at(left + w * 0.5f, y), h * 0.5f * scale_, IM_COL32(200, 200, 200, 255), 0, 1.5f * scale_);
            text(font, size, left + w * 0.5f, y, face, key, 0.5f);
        } else {
            draw_->AddRectFilled(at(left, y - h * 0.5f + 2.0f), at(left + w, y + h * 0.5f + 2.0f), IM_COL32(120, 120, 120, 255),
                                 4.0f * scale_);
            draw_->AddRectFilled(at(left, y - h * 0.5f), at(left + w, y + h * 0.5f), IM_COL32(236, 236, 230, 255), 4.0f * scale_);
            ImGui::PushFont(font, size * scale_);
            const ImVec2 p = at(left + w * 0.5f, y);
            draw_->AddText(ImVec2(p.x - label.x * 0.5f, p.y - ImGui::GetFontSize() * 0.5f), IM_COL32(30, 36, 40, 255),
                           key.c_str());
            ImGui::PopFont();
        }
        return w;
    }

    // A phone without a controller: the prompts are buttons to tap, with no key.
    static bool touch_only(bool gamepad) {
        return on_phone() && !gamepad;
    }

    // A prompt: its key, then its label at `size`. Returns its width.
    float prompt(float x, float y, bool right, const std::string &key, ImU32 face, const std::string &label,
                 float size = 38.0f) const {
        const bool gamepad = ui::Layer::get().input_device() == ui::InputDevice::Gamepad;
        ImFont *font = ImGui::GetFont();
        const float width = prompt_width(key, label, size);
        const float left = right ? x - width : x;
        prompt_boxes_.push_back({label, at(left - 12.0f, y - 28.0f), at(left + width + 12.0f, y + 28.0f)});
        if (touch_only(gamepad))
            draw_->AddRect(at(right ? left - 12.0f : left - 2.0f, y - 21.0f), at(left + width + (right ? 2.0f : 12.0f), y + 21.0f), IM_COL32(150, 165, 168, 255),
                           8.0f * scale_, 0, 1.5f * scale_);
        if (!right) {
            const float w = glyph(x, y, key, face, gamepad, 0.0f);
            text(font, size, x + w + 10.0f, y, kWhite, label);
        } else {
            const float w = glyph(x, y, key, face, gamepad, 1.0f);
            text(font, size, x - w - 10.0f, y, kWhite, label, 1.0f);
        }
        return width;
    }

    float prompt_width(const std::string &key, const std::string &label, float size) const {
        const bool gamepad = ui::Layer::get().input_device() == ui::InputDevice::Gamepad;
        ImFont *font = ImGui::GetFont();
        ImGui::PushFont(font, 24.0f * scale_);
        const float key_w = touch_only(gamepad) ? 0.0f : gamepad ? 36.0f : std::max(36.0f, ImGui::CalcTextSize(key.c_str()).x / scale_ + 14.0f);
        ImGui::PopFont();
        ImGui::PushFont(font, size * scale_);
        const float label_w = ImGui::CalcTextSize(label.c_str()).x / scale_;
        ImGui::PopFont();
        return key_w + 10.0f + label_w;
    }

    // The largest size, from `size` down to `smallest`, `value` fits a line of `width` at.
    float fitting_size(ImFont *font, float size, float smallest, const std::string &value, float width) const {
        ImGui::PushFont(font, size * scale_);
        const float wide = ImGui::CalcTextSize(value.c_str()).x / scale_;
        ImGui::PopFont();
        return wide <= width ? size : std::max(smallest, size * width / wide * 0.99f);
    }

    // `value` cut to at most `lines` lines of `width` at `size`, with "..." at
    // the end of what was cut.
    std::string fitted(ImFont *font, float size, const std::string &value, float width, int lines) const {
        ImGui::PushFont(font, size * scale_);
        const auto height = [&](const std::string &s) {
            return ImGui::CalcTextSize(s.c_str(), nullptr, false, width * scale_).y;
        };
        const float limit = ImGui::GetFontSize() * static_cast<float>(lines) + 1.0f;
        std::string out = value;
        if (height(out) > limit) {
            // Cut a UTF-8 character at a time until it fits with the dots.
            while (!out.empty()) {
                do out.pop_back();
                while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0u) == 0x80u);
                if (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0u) == 0xC0u) out.pop_back();
                while (!out.empty() && out.back() == ' ') out.pop_back();
                if (height(out + "...") <= limit) break;
            }
            out += "...";
        }
        ImGui::PopFont();
        return out;
    }

    void draw() const {
        ImFont *body = ImGui::GetFont();
        ImFont *title = ui::title_font() != nullptr ? ui::title_font() : body;
        const Art &images = art();
        draw_->AddRectFilled(ImVec2(0, 0), ImGui::GetIO().DisplaySize, IM_COL32(0, 0, 0, 255));
        if (images.background != nullptr) {
            draw_->AddImage(images.background->GetTexRef(), at(0, 0), at(kScreenW, kScreenH));
        } else {
            draw_->AddRectFilled(at(0, 0), at(kScreenW, kScreenH), IM_COL32(12, 26, 31, 255));
            draw_->AddRectFilled(at(0, 92), at(kScreenW, 122), IM_COL32(170, 170, 170, 255));
            draw_->AddRectFilled(at(64, 139), at(264, 434), IM_COL32(14, 22, 28, 255));
            draw_->AddRectFilled(at(kListX0, 139), at(kListX1, 421), IM_COL32(14, 22, 28, 255));
            draw_->AddRectFilled(at(0, 470), at(kScreenW, kScreenH), IM_COL32(18, 18, 18, 255));
        }

        text(title, 42.0f, 204.0f, 75.0f, IM_COL32(206, 226, 222, 255), "MY SONGS");
        text(body, 32.0f, 202.0f, 108.0f, IM_COL32(18, 18, 18, 255), makes_songs() ? "ADD YOUR OWN MUSIC" : "SONGS FROM YOUR PC");

        // The list.
        BuildState &state = build_state();
        std::string building_id;
        bool building = false, failed = false, splitting = false, split = false, updating = false;
        fs::path log, split_log;
        Clock::time_point started{};
        {
            std::lock_guard lock(state.mutex);
            building_id = state.id;
            building = state.running;
            failed = state.failed;
            log = state.log;
            split_log = state.split_log;
            splitting = state.splitting;
            split = state.split;
            updating = state.updating;
            started = state.started;
        }
        // Splitting is the first 40% of the bar when there is one.
        Progress progress;
        if (building && splitting) {
            progress.percent = split_percent(split_log) * 40 / 100;
            progress.stage = "Splitting the instruments";
        } else if (building) {
            progress = read_progress(log);
            if (split) progress.percent = 40 + progress.percent * 60 / 100;
            if (progress.stage.empty()) progress.stage = "Starting the build";
        }
        const int first = first_visible();
        for (int i = 0; i < kVisibleRows && first + i < static_cast<int>(rows_.size()); ++i) {
            const Row &row = rows_[first + i];
            const float top = kRowTop + kRowPitch * i;
            const float mid = top + kRowPitch * 0.5f + 1.0f;
            if (row.kind == Row::Kind::Header) {
                if (images.header != nullptr) draw_->AddImage(images.header->GetTexRef(), at(kListX0, top), at(kListX1, top + kRowPitch + 1));
                else draw_->AddRectFilled(at(kListX0, top), at(kListX1, top + kRowPitch), IM_COL32(20, 96, 98, 255));
                text(body, 42.0f, kTextX, mid, kWhite, row.left);
                text(body, 42.0f, kRightX, mid, kWhite, row.right, 1.0f);
                continue;
            }
            if (first + i == selected_) {
                draw_->AddRectFilled(at(kListX0, top), at(kListX1, top + kRowPitch), IM_COL32(68, 70, 8, 255));
                draw_->AddRectFilled(at(kListX0, top), at(kListX1, top + 1.5f), IM_COL32(240, 240, 240, 255));
                draw_->AddRectFilled(at(kListX0, top + kRowPitch - 1.5f), at(kListX1, top + kRowPitch), IM_COL32(240, 240, 240, 255));
            }
            const auto row_text = [&](float right, ImU32 color = kWhite) {
                const float width = right - kTextX;
                const float size = fitting_size(body, 38.0f, 27.0f, row.left, width);
                text(body, size, kTextX, mid, color, fitted(body, size, row.left, width, 1));
            };
            if (row.kind != Row::Kind::Song) row_text(kRightX - (row.right.empty() ? 0.0f : 90.0f));
            if (row.kind == Row::Kind::Videos) {
                const bool on = ::unplugged::music_video::enabled();
                text(body, 32.0f, kRightX, mid, on ? kNew : kInGame, on ? "ON" : "OFF", 1.0f);
            }
            if (row.kind == Row::Kind::VideoLook) {
                using ::unplugged::music_video::Look;
                const Look now = ::unplugged::music_video::look();
                text(body, 32.0f, kRightX, mid, kNew, now == Look::Plain ? "PLAIN" : "VIGNETTE", 1.0f);
            }
            if (row.kind == Row::Kind::AllDownloaded)
                text(body, 32.0f, kRightX, mid, any_dlc_on_ ? kNew : kInGame, any_dlc_on_ ? "ON" : "OFF", 1.0f);
            if (row.kind != Row::Kind::Song) continue;
            const Song &song = songs_[row.song];
            std::string tag, second;
            ImU32 color = kNew;
            if (song.id == building_id && building) {
                tag = updating ? std::string("UPDATING") : "BUILDING " + std::to_string(progress.percent) + "%";
                color = kBuilding;
            } else if (song.id == building_id && failed && !song.installed) {
                tag = "COULDN'T ADD";
                color = kFailed;
            } else {
                // The section header already says whether it is in the game;
                // only a video is worth a word.
                if (song.video) tag = "VIDEO";
                if (song.installed) color = kInGame;
                if (song.installed && song_switch()) {
                    second = tag;
                    tag = song.on ? "ON" : "OFF";
                    if (song.on) color = kNew;
                }
            }
            ImGui::PushFont(body, 32.0f * scale_);
            // ON and OFF take the same room, so nothing moves.
            const float tag_width = tag.empty() ? 0.0f : ImGui::CalcTextSize(tag == "ON" ? "OFF" : tag.c_str()).x / scale_ + 16.0f;
            const float second_width = second.empty() ? 0.0f : ImGui::CalcTextSize(second.c_str()).x / scale_ + 16.0f;
            ImGui::PopFont();
            row_text(kRightX - tag_width - second_width, song.on ? kWhite : kInGame);
            if (!second.empty()) text(body, 32.0f, kRightX - tag_width, mid, kInGame, second, 1.0f);
            if (!tag.empty()) text(body, 32.0f, kRightX, mid, color, tag, 1.0f);
        }

        // The details of the selected row.
        const Song *song = selected_song();
        float y = 158.0f;
        // A label, and its value under it, as tall as its wrapped lines.
        // Each value at most two lines: the list on the right has the rest.
        const auto field = [&](const std::string &label, const std::string &full) {
            // Two lines, in smaller letters before anything is cut.
            float size = 30.0f;
            while (size > 21.0f && fitted(body, size, full, 192.0f, 2) != full) size -= 1.5f;
            const std::string value = fitted(body, size, full, 192.0f, 2);
            text(body, 30.0f, 72.0f, y, kLabel, label);
            y += 30.0f;
            text(body, size, 72.0f, y, kWhite, value, 0.0f, 192.0f);
            ImGui::PushFont(body, size * scale_);
            const float height = ImGui::CalcTextSize(value.c_str(), nullptr, false, 192.0f * scale_).y / scale_;
            ImGui::PopFont();
            y += height + 14.0f;
        };
        if (details_) {
            field("Details:", "Edit a box, or find them online.");
            field("Then:", edit_.installed ? "Save to update the song." : "Add it to the game.");
        } else if (song == nullptr && !makes_songs()) {
            field("My Songs:", "Made on your PC, played here.");
            field("In the game:", "They are in Quickplay.");
        } else if (rows_[selected_].kind == Row::Kind::Share) {
            field("Take them along:", "Opens the game's songs.");
            field("Then:", "Copy all its folders over.");
        } else if (rows_[selected_].kind == Row::Kind::AllDownloaded) {
            field("DLC:", "Show or hide all of them in Quickplay.");
        } else if (song == nullptr) {
            field("My Songs folder:", "Put music here, or drop it on this window.");
            field("Formats:", videos_on() ? "Most music and video files."
                                          : "MP3, FLAC, OGG, Opus, M4A, WAV");
        } else {
            field("Song Name:", song->title);
            if (!song->artist.empty()) field("Artist:", song->artist);
            if (song->year > 0) field("Year:", std::to_string(song->year));
            // Whether it is in the game and has a video, the list shows; only
            // a song being added, or that could not be, says more here.
            if (song->id == building_id && building)
                field(updating ? "Updating:" : "Adding:", (progress.stage.empty() ? std::string("Starting") : progress.stage) + "... " +
                                     std::to_string(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - started).count()) + " s");
            else if (song->id == building_id && failed && !song->installed)
                field("Problem:", "Couldn't add it. See My Songs\\logs.");
            else if (!song->on)
                field("Off:", "Not in Quickplay. Nothing is deleted.");
        }

        // A message for the player, over the bottom of the list.
        std::string note = message_;
        if (song != nullptr && confirm_remove_ == song->id)
            note = "Press again to take this song out of the game. Its folder goes to My Songs/Removed.";
        if (!note.empty()) {
            draw_->AddRectFilled(at(kListX0 + 2, 424), at(kListX1 - 2, 458), IM_COL32(0, 0, 0, 200));
            text(body, 24.0f, kTextX - 20.0f, 441.0f, kNew, note, 0.0f, 540.0f);
        }

        // The prompts.
        prompt_boxes_.clear();
        const bool gamepad = ui::Layer::get().input_device() == ui::InputDevice::Gamepad;
        const bool south = ui::Layer::get().confirm_south();
        const std::string back_key = gamepad ? (south ? "B" : "A") : "Backspace";
        const std::string confirm_key = gamepad ? (south ? "A" : "B") : "Space";
        const ImU32 back_face = south ? IM_COL32(230, 80, 70, 255) : IM_COL32(110, 200, 90, 255);
        const ImU32 confirm_face = south ? IM_COL32(110, 200, 90, 255) : IM_COL32(230, 80, 70, 255);
        // The prompts along the bottom: the others from the left, confirm on the
        // right; smaller when they would not fit side by side.
        struct Prompt { std::string key; ImU32 face; std::string label; };
        std::vector<Prompt> left{{back_key, back_face, "BACK"}};
        if (details_) {
            left.push_back({gamepad ? "Y" : "F", IM_COL32(235, 200, 60, 255), "FIND DETAILS"});
            const char *labels[kFields] = {"EDIT", "EDIT", "EDIT", "EDIT", "CHANGE", "FIND", "SAVE"};
            std::string label = labels[focus_];
            if (focus_ == kSave && !edit_.installed) label = "ADD TO GAME";
            float x = 16.0f;
            for (const Prompt &p : left) x += prompt(x, 489.0f, false, p.key, p.face, p.label, 34.0f) + 34.0f;
            prompt(944.0f, 489.0f, true, confirm_key, confirm_face, label, 34.0f);
            return;
        }
        if (help_) {
            prompt(16.0f, 489.0f, false, back_key, back_face, "BACK", 34.0f);
            prompt(944.0f, 489.0f, true, confirm_key, confirm_face, on_phone() ? "CHOOSE FOLDER" : "OK", 34.0f);
            return;
        }
        if (song != nullptr && song->installed && !song->dlc) left.push_back({gamepad ? "Y" : "J", IM_COL32(235, 200, 60, 255), "REMOVE"});
        if (!preview_file().empty())
            left.push_back({gamepad ? "X" : "E", IM_COL32(90, 150, 230, 255),
                            preview_.playing(preview_file()) ? (preview_.loading() ? "LOADING..." : "STOP") : "PREVIEW"});
        if (song_switch() && has_details(song) && song->installed && !(building && song->id == building_id))
            left.push_back({gamepad ? "LB" : "D", IM_COL32(220, 220, 220, 255), "DETAILS"});
        std::string confirm_label;
        if (rows_[selected_].kind == Row::Kind::OpenFolder || rows_[selected_].kind == Row::Kind::Share)
            confirm_label = "OPEN FOLDER";
        else if (rows_[selected_].kind == Row::Kind::Bring)
            confirm_label = "CHOOSE";
        else if (rows_[selected_].kind == Row::Kind::HowTo)
            confirm_label = "SHOW";
        else if (rows_[selected_].kind == Row::Kind::Videos)
            confirm_label = ::unplugged::music_video::enabled() ? "TURN OFF" : "TURN ON";
        else if (rows_[selected_].kind == Row::Kind::VideoLook)
            confirm_label = "CHANGE";
        else if (rows_[selected_].kind == Row::Kind::AllDownloaded)
            confirm_label = any_dlc_on_ ? "TURN OFF" : "TURN ON";
        else if (song != nullptr && song->installed && song_switch())
            confirm_label = song->on ? "TURN OFF" : "TURN ON";
        else if (has_details(song) && !(building && song->id == building_id)) confirm_label = "DETAILS";
        constexpr float kGap = 34.0f, kLeft = 16.0f, kRight = 944.0f;
        float size = 38.0f;
        for (; size > 24.0f; size -= 2.0f) {
            float width = kLeft + (confirm_label.empty() ? 0.0f : prompt_width(confirm_key, confirm_label, size) + kGap);
            for (const Prompt &p : left) width += prompt_width(p.key, p.label, size) + kGap;
            if (width <= kRight) break;
        }
        float x = kLeft;
        for (const Prompt &p : left) x += prompt(x, 489.0f, false, p.key, p.face, p.label, size) + kGap;
        if (!confirm_label.empty()) prompt(kRight, 489.0f, true, confirm_key, confirm_face, confirm_label, size);
        text(body, 21.0f, 480.0f, 526.0f, kInGame,
             building ? (split ? "Splitting and charting each instrument takes a few minutes. You can leave; it carries on."
                               : "Adding a song takes about half a minute. You can leave; it carries on.")
                      : song_switch() ? "Quickplay shows the songs that are on. It changes when you leave this screen."
                                      : "New songs appear in Quickplay when you leave this screen.",
             0.5f);
    }

    struct PromptBox {
        std::string label;
        ImVec2 low, high;
    };
    mutable std::vector<PromptBox> prompt_boxes_;  // as last drawn
    bool details_{};
    bool help_{};  // the instructions of a phone or a Switch
    Song edit_;
    std::string fields_[kYear + 1];
    int focus_{};
    int match_{-1};
    int seen_lookup_{-1};
    std::vector<Song> songs_;
    std::vector<Row> rows_;
    mutable Preview preview_;
    int selected_{0};
    std::string selected_id_;
    bool selected_installed_{};
    std::string confirm_remove_;
    bool any_dlc_on_{};
    ImVec2 last_pointer_{};
    Clock::time_point pointed_{};  // when the pointer last selected a row
    std::string message_;
    bool armed_{};
    Clock::time_point last_scan_{};
    ImDrawList *draw_{};
    ImVec2 origin_{};
    float scale_{1.0f};
};

} // namespace

bool song_hidden(const std::filesystem::path &file) {
    if (!song_switch()) return false;
    SongsOff &off = songs_off();
    std::lock_guard lock(off.mutex);
    if (off.ids.empty()) return false;
    // The part of the path right under MUSIC is the song's folder.
    for (fs::path part = file; part.has_filename() && part.has_parent_path(); part = part.parent_path())
        if (upper(utf8(part.parent_path().filename())) == "MUSIC") return off.ids.contains(upper(utf8(part.filename())));
    return false;
}

void show_my_songs() {
    ui::Layer &layer = ui::Layer::get();
    if (!layer.attached()) return;
    std::error_code ec;
    fs::create_directories(inbox(), ec);
    Screen screen;
    layer.set_interactive(true);
    (void)layer.run([&] { return screen.frame(); }, true);
    layer.set_interactive(false);
}

} // namespace portablekit::unplugged

#else

namespace portablekit::unplugged {
void show_my_songs() {}
bool song_hidden(const std::filesystem::path &) { return false; }
}

#endif
