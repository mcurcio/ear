#include "programme.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <utility>

#include "ear/core/latency.hpp"

namespace ear::nodes::player {
namespace {

constexpr std::array<std::string_view, 19> kAudioSuffixes{"wav", "aif",  "aiff", "aifc", "flac", "mp3", "ogg",
                                                          "oga", "opus", "m4a",  "m4b",  "mp4",  "aac", "alac",
                                                          "caf", "mka",  "wma",  "wv",   "ape"};

char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

} // namespace

bool isAudioName(std::string_view name) noexcept {
	const auto dot = name.rfind('.');
	if (dot == std::string_view::npos || dot == 0) return false;
	const std::string_view suffix = name.substr(dot + 1);
	return std::ranges::any_of(kAudioSuffixes, [&](std::string_view known) {
		return known.size() == suffix.size() &&
		       std::ranges::equal(known, suffix, [](char a, char b) { return a == lower(b); });
	});
}

std::vector<std::string> orderedTracks(std::vector<std::string> names) {
	std::erase_if(names, [](const std::string& name) { return !isAudioName(name); });
	std::ranges::sort(names);
	return names;
}

/// One track sounding: its decoder, and what it decoded ahead and has not yet played (`crossfadeFrames` ahead, so the
/// programme knows a track's last frames before it reaches them and can lay the next one over them).
struct Programme::Deck {
	std::unique_ptr<Track> track;
	std::string name;
	std::size_t index = 0;
	std::uint32_t channels = 0;
	std::vector<float> ahead; // interleaved at `channels`
	std::size_t aheadAt = 0;  // frames of `ahead` already played
	bool ended = false;
	std::uint64_t played = 0; // frames of this track played into the output

	std::uint32_t aheadFrames() const noexcept { return static_cast<std::uint32_t>(ahead.size() / channels - aheadAt); }
};

Programme::Programme(Library& library, Listener& listener, ProgrammeShape shape)
	: library_(library), listener_(listener), shape_(shape) {}

Programme::~Programme() = default;

bool Programme::beginPass() {
	passPlayed_ = false;
	passTried_ = 0;
	auto listed = library_.list();
	if (!listed) {
		failure_ = std::move(listed.error());
		ended_ = true;
		return false;
	}
	list_ = std::move(*listed);
	if (list_.empty()) {
		ended_ = true;
		listener_.ended(true);
		return false;
	}
	return true;
}

bool Programme::openAt(std::size_t index, std::unique_ptr<Deck>& into) {
	++passTried_;
	const std::string& name = list_[index];
	auto opened = library_.open(name);
	if (!opened) {
		listener_.skipped(name, opened.error());
		return false;
	}
	auto deck = std::make_unique<Deck>();
	deck->track = std::move(*opened);
	deck->name = name;
	deck->index = index;
	deck->channels = deck->track->channels();
	if (deck->channels > shape_.outputs && deck->channels > 1)
		listener_.dropsChannels(name, deck->channels, shape_.outputs);
	passPlayed_ = true;
	listener_.started(name, index, list_.size(), deck->track->sourceRate());
	into = std::move(deck);
	return true;
}

// Opens the first track that will play at or after `from + step` (a step back starts one before `from`, but the scan
// for one that opens always runs forward). Past the end, a new pass with `loop`, else nothing. A pass in which every
// track was tried and none opened is the programme's failure, so a folder of files nothing reads never spins.
bool Programme::advance(std::unique_ptr<Deck>& into, std::size_t from, int step) {
	std::size_t index = step < 0 ? (from == 0 ? 0 : from - 1) : (step == 0 ? from : from + 1);
	for (;;) {
		if (index >= list_.size()) {
			if (!passPlayed_ && passTried_ > 0) {
				failure_ = "no track of the list could be played";
				ended_ = true;
				return false;
			}
			if (!loop_) return false;
			if (!beginPass()) return false;
			index = 0;
		}
		if (openAt(index, into)) return true;
		++index;
	}
}

void Programme::restart() {
	current_.reset();
	incoming_.reset();
	fadeDone_ = fadeLength_ = 0;
	ended_ = false;
	failure_.clear();
	if (!beginPass()) return;
	if (!advance(current_, 0, 0)) {
		ended_ = true;
		if (failure_.empty()) listener_.ended(false);
	}
}

void Programme::fill(Deck& deck, std::uint32_t frames) {
	if (deck.aheadAt > 0 && deck.aheadAt * 2 >= deck.ahead.size() / deck.channels) {
		deck.ahead.erase(deck.ahead.begin(),
		                 deck.ahead.begin() + static_cast<std::ptrdiff_t>(deck.aheadAt * deck.channels));
		deck.aheadAt = 0;
	}
	while (!deck.ended && deck.aheadFrames() < frames) {
		const std::uint32_t want = std::max<std::uint32_t>(1024, frames - deck.aheadFrames());
		const std::size_t at = deck.ahead.size();
		deck.ahead.resize(at + static_cast<std::size_t>(want) * deck.channels);
		const std::uint32_t got = deck.track->read(std::span<float>(deck.ahead).subspan(at), want);
		deck.ahead.resize(at + static_cast<std::size_t>(got) * deck.channels);
		if (got == 0) {
			deck.ended = true;
			if (!deck.track->error().empty()) listener_.skipped(deck.name, deck.track->error());
		}
	}
}

// Adds up to `frames` of the deck's frames into `out` from frame `at`, each output its channel (a mono track on every
// output, the channels beyond the outputs not played), weighted by the crossfade when one runs. Returns the frames
// the deck gave; past its end the rest is silence.
std::uint32_t Programme::mixInto(Deck& deck, std::span<float> out, std::uint32_t at, std::uint32_t frames,
                                 bool fadingOut) {
	fill(deck, frames);
	const std::uint32_t given = std::min(frames, deck.aheadFrames());
	const std::uint32_t outputs = shape_.outputs;
	const float* in = deck.ahead.data() + deck.aheadAt * deck.channels;
	for (std::uint32_t i = 0; i < given; ++i) {
		float weight = 1.0f;
		if (incoming_) {
			const double theta =
				(static_cast<double>(fadeDone_ + i) + 0.5) / static_cast<double>(fadeLength_) * std::numbers::pi / 2.0;
			weight = static_cast<float>(fadingOut ? std::cos(theta) : std::sin(theta));
		}
		float* frame = out.data() + static_cast<std::size_t>(at + i) * outputs;
		const float* source = in + static_cast<std::size_t>(i) * deck.channels;
		if (deck.channels == 1) {
			for (std::uint32_t c = 0; c < outputs; ++c) frame[c] += weight * source[0];
		} else {
			const std::uint32_t shared = std::min(deck.channels, outputs);
			for (std::uint32_t c = 0; c < shared; ++c) frame[c] += weight * source[c];
		}
	}
	deck.aheadAt += given;
	deck.played += given;
	return given;
}

std::expected<std::uint32_t, std::string> Programme::render(std::span<float> out, std::uint32_t frames) {
	std::fill_n(out.begin(), static_cast<std::size_t>(frames) * shape_.outputs, 0.0f);
	std::uint32_t at = 0;
	while (at < frames && !ended_) {
		if (incoming_) {
			const std::uint32_t n = std::min(frames - at, fadeLength_ - fadeDone_);
			mixInto(*current_, out, at, n, true);
			mixInto(*incoming_, out, at, n, false);
			fadeDone_ += n;
			at += n;
			if (fadeDone_ == fadeLength_) {
				current_ = std::move(incoming_);
				fadeDone_ = fadeLength_ = 0;
			}
			continue;
		}
		if (!current_) {
			ended_ = true;
			break;
		}
		Deck& deck = *current_;
		const std::uint32_t lookahead = shape_.crossfadeFrames;
		fill(deck, frames - at + lookahead);
		const std::uint32_t ahead = deck.aheadFrames();
		const std::uint32_t playable = ahead > lookahead ? ahead - lookahead : 0;
		const std::uint32_t n = std::min(frames - at, playable);
		at += mixInto(deck, out, at, n, false);
		if (at == frames || !deck.ended) continue;
		// The track's last `lookahead` frames (or fewer) are all that is left: the next track starts over them.
		std::unique_ptr<Deck> next;
		if (!advance(next, deck.index, 1)) {
			// The end of the list (or the programme's failure): what is left plays out alone.
			at += mixInto(deck, out, at, std::min(frames - at, deck.aheadFrames()), false);
			if (deck.aheadFrames() > 0) continue;
			current_.reset();
			if (!failure_.empty()) break;
			ended_ = true;
			listener_.ended(false);
			break;
		}
		if (deck.aheadFrames() == 0) {
			current_ = std::move(next); // gapless: the next track's first frame follows the last one's
		} else {
			incoming_ = std::move(next);
			fadeLength_ = deck.aheadFrames();
			fadeDone_ = 0;
		}
	}
	if (!failure_.empty()) return std::unexpected(failure_);
	return at;
}

// The change both actions make: the track `step` from the current one, laid over it for a crossfade when one is set,
// else a cut.
bool Programme::next() {
	if (ended_ && failure_.empty() && !current_) {
		restart();
		return true;
	}
	if (incoming_) { // a crossfade in flight completes at once: the change is from the track coming in
		current_ = std::move(incoming_);
		fadeDone_ = fadeLength_ = 0;
	}
	if (!current_) return true;
	std::unique_ptr<Deck> next;
	if (!advance(next, current_->index, 1)) {
		current_.reset();
		ended_ = true;
		if (failure_.empty()) listener_.ended(false);
		return true;
	}
	if (shape_.crossfadeFrames == 0) {
		current_ = std::move(next);
		return true;
	}
	incoming_ = std::move(next);
	fadeLength_ = shape_.crossfadeFrames;
	fadeDone_ = 0;
	return false;
}

bool Programme::previous() {
	if (incoming_) {
		current_ = std::move(incoming_);
		fadeDone_ = fadeLength_ = 0;
	}
	if (!current_) {
		restart();
		return true;
	}
	std::unique_ptr<Deck> before;
	if (!advance(before, current_->index, -1)) return true;
	if (shape_.crossfadeFrames == 0) {
		current_ = std::move(before);
		return true;
	}
	incoming_ = std::move(before);
	fadeLength_ = shape_.crossfadeFrames;
	fadeDone_ = 0;
	return false;
}

std::expected<void, std::string> Programme::seek(double seconds) {
	if (incoming_) {
		current_ = std::move(incoming_);
		fadeDone_ = fadeLength_ = 0;
	}
	if (!current_) return std::unexpected(std::string("no track is playing"));
	Deck& deck = *current_;
	if (auto moved = deck.track->seek(seconds); !moved) return moved;
	deck.ahead.clear();
	deck.aheadAt = 0;
	deck.ended = false;
	deck.played = static_cast<std::uint64_t>(FrameClock(shape_.rate)
	                                             .frames(std::chrono::duration_cast<std::chrono::nanoseconds>(
													 std::chrono::duration<double>(std::max(0.0, seconds)))));
	return {};
}

std::optional<double> Programme::position() const noexcept {
	if (!current_) return std::nullopt;
	return static_cast<double>(FrameClock(shape_.rate).ns(static_cast<std::int64_t>(current_->played))) / 1.0e9;
}

std::optional<std::string> Programme::current() const {
	if (!current_) return std::nullopt;
	return current_->name;
}

} // namespace ear::nodes::player
