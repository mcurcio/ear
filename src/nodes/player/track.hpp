// One audio file decoded by FFmpeg (libavformat, libavcodec) and resampled by libswresample to the graph rate
// (docs/node-types.md#player). It knows nothing of the framework: it reads a descriptor it is handed, so a file is
// opened beneath the media folder by the framework and never by path here. No FFmpeg type appears in this header.
#pragma once
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>

#include "ear/core/sample_rate.hpp"

namespace ear::nodes::player {

/// Every track comes out as stereo, left then right: the player's two outputs (docs/node-types.md#player).
inline constexpr std::uint32_t kStereo = 2;

/// A file's audio at the graph rate, as interleaved float stereo whatever the file's own channels. Blocking (it reads the disk and
/// decodes), so it runs on the player's dedicated loop and never on a strand, the main loop or the realtime thread.
class Track {
public:
	/// Takes `fd` (closed with the track, or at once on a refusal) and reads it as one audio file, its first audio stream
	/// (FFmpeg's best), resampled to `outRate`. The refusal is FFmpeg's words, or `no audio stream`, or `<n> channels
	/// (at most 64)`.
	static std::expected<std::unique_ptr<Track>, std::string> open(int fd, SampleRate outRate);

	virtual ~Track() = default;

	/// The file's own channel count (1 to 64), before it is made stereo.
	virtual std::uint32_t sourceChannels() const noexcept = 0;
	/// The file's own rate, in hertz, as its stream declares it.
	virtual std::uint32_t sourceRate() const noexcept = 0;
	/// Fills `out` (at least `frames * kStereo` floats) with up to `frames` frames at the graph rate. Fewer only at
	/// the end of the file, 0 once it ended. A decode error mid-file ends it as the end would, and is kept in
	/// error() (a damaged frame FFmpeg skips is no error).
	virtual std::uint32_t read(std::span<float> out, std::uint32_t frames) = 0;
	/// Plays on from `seconds` into the file, to the frame: past the end is the end. A refusal is FFmpeg's words, the
	/// track left where it was.
	virtual std::expected<void, std::string> seek(double seconds) = 0;
	/// The decode error that ended the track early, or empty.
	virtual const std::string& error() const noexcept = 0;
};

} // namespace ear::nodes::player
