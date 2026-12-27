#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace portablekit::audio {

// A whole audio file decoded to interleaved 16-bit samples at 44.1 kHz, the
// rate of a PSP's music, with one or two channels.
struct DecodedAudio {
    unsigned channels{1u};
    std::vector<std::int16_t> samples;  // frames * channels

    [[nodiscard]] std::size_t frames() const noexcept { return channels == 0u ? 0u : samples.size() / channels; }
    // Frame `frame` as mono (the mean of its channels), 0 past the end.
    [[nodiscard]] std::int16_t mono(std::size_t frame) const noexcept;
    // Channel `channel` (0 left, 1 right) of frame `frame`; a mono file plays
    // on both. 0 past the end.
    [[nodiscard]] std::int16_t channel(std::size_t frame, unsigned channel) const noexcept;
};

// Decodes `file`, keeping its channels when it has one or two and mixing
// anything wider down to stereo. A 16-, 24- or 32-bit PCM or 32-bit float WAV
// at 44.1 kHz is read directly in every build; other formats and rates need
// a build with FFmpeg's avformat and swresample (PORTABLEKIT_HAS_AVFORMAT).
// Null on failure, with the reason in `error` when given.
[[nodiscard]] std::shared_ptr<const DecodedAudio> decode_audio_file(const std::filesystem::path &file,
                                                                    std::string *error = nullptr);

// True when decode_audio_file reads more than WAV.
[[nodiscard]] bool audio_files_beyond_wav() noexcept;

} // namespace portablekit::audio
