#pragma once
// Music videos behind the note highway. A song added from a video in My
// Songs keeps the video in its folder (video.mp4, .mkv, .webm, .mov or
// .m4v), with video.ini saying how many seconds of silence the song build
// put before the music (offset = 3.00). While the song plays, the video is
// decoded in time with the song's own audio, and the renderer shows it in
// place of the venue (GameProfile::underlay_instead). It stops when the
// audio stops: pause, the end, or leaving.
//
// UNPLUGGED_NO_MUSIC_VIDEO never plays one.
#include <cstdint>
#include <filesystem>

namespace portablekit {
struct UnderlayPoint;
}

namespace unplugged::music_video {

// A song from `folder` starts: its video, if it has one, is made ready.
void song_started(const std::filesystem::path &folder);
// The game opened a built song's chart: it is about to play that song.
void song_loading(const std::filesystem::path &folder);
// Other music started (a disc song, the menus): a song made ready but never
// heard is not being played.
void other_audio();
// The game decoded more of a replaced song track (`file`) from `sample` on.
void audio_progress(const std::filesystem::path &file, std::int64_t sample);
// The player's choice in My Songs, kept in music_videos.ini in the user data
// folder: on unless turned off.
bool enabled();
void set_enabled(bool on);
// How the video looks behind the highway, also kept in music_videos.ini: as
// it is, or darker towards the edges (the default).
// UNPLUGGED_MUSIC_VIDEO_LOOK=plain or vignette overrides it.
enum class Look { Plain, Vignette };
Look look();
void set_look(Look value);
const char *look_name(Look value);
// A Switch or a phone plays a small copy of the video (video.h264 in the same
// folder), made on the PC. Whether a song still needs one, and making it
// (takes a while: not on the game's thread).
bool needs_device_copy(const std::filesystem::path &folder);
bool make_device_copy(const std::filesystem::path &folder);
// The video in a built song's folder, or empty.
std::filesystem::path video_in(const std::filesystem::path &folder);
// The renderer's question: draw the video in place of this draw?
bool underlay_instead(const portablekit::UnderlayPoint &point);

} // namespace unplugged::music_video
