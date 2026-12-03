// The player's programme (docs/node-types.md#player): which track plays, in what order, gapless or crossfaded, and the
// actions that move it. Pure logic over two interfaces (where tracks come from, who hears what happened), so it is
// tested with fake tracks and runs on the player's dedicated loop with the media folder and FFmpeg behind them. It
// keeps no time: it makes frames when asked, and the source ring it writes into paces it.
#pragma once
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "track.hpp"

namespace ear::nodes::player {

/// Whether a file name is one the player lists from a folder: its suffix, compared without case, is one FFmpeg's
/// demuxers read as audio (wav, aif, aiff, aifc, flac, mp3, ogg, oga, opus, m4a, m4b, mp4, aac, alac, caf, mka, wma, wv,
/// ape). A file named by `path` itself is tried whatever its name.
bool isAudioName(std::string_view name) noexcept;

/// A folder's list from its entries' names: the audio ones, in byte order.
std::vector<std::string> orderedTracks(std::vector<std::string> names);

/// Where the programme's tracks come from: the media folder and FFmpeg, or a test's fakes.
class Library {
public:
	/// The list for a new pass, read afresh each time (files added to a folder play on the next pass). A refusal ends
	/// the programme with its words.
	virtual std::expected<std::vector<std::string>, std::string> list() = 0;
	/// One track of the list, at the graph rate. A refusal skips it with its words.
	virtual std::expected<std::unique_ptr<Track>, std::string> open(const std::string& name) = 0;

protected:
	~Library() = default;
};

/// Who hears what the programme did, on the loop that renders it.
class Listener {
public:
	/// A track began to sound (its first frame is in the next render's output), its place in the list and its rate.
	virtual void started(const std::string& name, std::size_t index, std::size_t count, std::uint32_t sourceRate) = 0;
	/// A track was skipped: it would not open, or it ended early on a decode error.
	virtual void skipped(const std::string& name, const std::string& why) = 0;
	/// A track has more channels than the outputs: the rest are not played.
	virtual void dropsChannels(const std::string& name, std::uint32_t channels, std::uint32_t outputs) = 0;
	/// The list ended (past its last track without `loop`, or empty): the programme renders nothing until moved.
	virtual void ended(bool empty) = 0;

protected:
	~Listener() = default;
};

struct ProgrammeShape {
	std::uint32_t rate;            // the graph rate, the tracks' after resampling
	std::uint32_t outputs;         // the node's channel count, 1 to 8
	std::uint32_t crossfadeFrames; // 0 is gapless; otherwise the overlap at every change of track
};

/// The tracks of one configuration, rendered into interleaved frames over `outputs` channels at the graph rate.
class Programme {
public:
	Programme(Library& library, Listener& listener, ProgrammeShape shape);
	~Programme();
	Programme(const Programme&) = delete;
	Programme& operator=(const Programme&) = delete;

	/// Fills `out` (at least `frames * outputs`) with up to `frames` frames; fewer only once the list ended (0 then, until
	/// an action moves it). A failure (the list unreadable, or no track of a non-empty pass would play) is returned as
	/// its words, the programme then ended.
	std::expected<std::uint32_t, std::string> render(std::span<float> out, std::uint32_t frames);

	/// Plays the list from its first track (a start, or a new pass).
	void restart();
	/// The next track, crossfaded when `crossfadeFrames` is set; past the last, the first with `loop`, else the end.
	/// Returns whether the change is a cut (the ring's audio should be cleared: no crossfade to carry it).
	bool next();
	/// The track before; the first stays the first (played again from its start).
	bool previous();
	/// The current track from `seconds`, a cut. A refusal is FFmpeg's words; past the end plays the next track.
	std::expected<void, std::string> seek(double seconds);
	/// Read at the end of the list.
	void setLoop(bool loop) noexcept { loop_ = loop; }
	/// From the next change of track (a crossfade in flight runs its course).
	void setCrossfade(std::uint32_t frames) noexcept { shape_.crossfadeFrames = frames; }
	/// Seconds of the current track made so far (where the next render begins), or nothing between tracks.
	std::optional<double> position() const noexcept;
	/// The current track's name and place, or nothing.
	std::optional<std::string> current() const;

private:
	struct Deck;

	bool beginPass();
	bool openAt(std::size_t index, std::unique_ptr<Deck>& into);
	bool advance(std::unique_ptr<Deck>& into, std::size_t from, int step);
	void fill(Deck& deck, std::uint32_t frames);
	std::uint32_t mixInto(Deck& deck, std::span<float> out, std::uint32_t at, std::uint32_t frames, bool fadingOut);

	Library& library_;
	Listener& listener_;
	ProgrammeShape shape_;
	bool loop_ = false;
	std::vector<std::string> list_;
	std::unique_ptr<Deck> current_;
	std::unique_ptr<Deck> incoming_; // during a crossfade
	std::uint32_t fadeDone_ = 0;
	std::uint32_t fadeLength_ = 0;
	bool ended_ = false;
	bool passPlayed_ = false; // a track of this pass opened
	std::size_t passTried_ = 0;
	std::string failure_;
	std::vector<float> scratch_;
};

} // namespace ear::nodes::player
