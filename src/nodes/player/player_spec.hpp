// The "player" node type's spec and class (docs/node-types.md#player): private to the type, shared by player.cpp and its
// tests. In the type's own named namespace, never an unnamed one (type_spec.hpp says why). Its configure asks for a
// source on the inside bank `from_file` (no clock: a file has none), the media folder, and the decoder's state on its
// dedicated loop, which renders the programme (programme.hpp) into the source; its code is the framework's
// pass-through from `from_file` to `out`.
#pragma once
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "ear/core/lifecycle.hpp"

namespace ear::nodes::player {

class Decoder;

/// The path as given, nothing when empty.
inline std::optional<std::string> nonEmpty(std::string_view value) {
	if (value.empty()) return std::nullopt;
	return std::string(value);
}

inline constexpr auto pathRow =
	setting::required("path", setting::text<nonEmpty>("a non-empty string"))
		.inPlace()
		.help("a file, or a folder whose audio files play in name order, relative to the media folder");
inline constexpr auto channelsRow = setting::defaulted("channels", setting::number(1, 8, "channels"), 2u)
                                        .shapesPorts()
                                        .restarts("a companion on a resized bank cannot be replaced in place yet");
inline constexpr auto loopRow =
	setting::defaulted("loop", setting::boolean(), false).inPlace().help("start the list again after its last track");
inline constexpr auto crossfadeRow =
	setting::defaulted("crossfadeS", setting::decimal(0.0, 10.0, "s", {.decimals = 1}), 0.0)
		.inPlace()
		.help("each change of track overlaps the next by this long; 0 is gapless");

inline constexpr auto out = bank::output<"out">;
/// The source's bank: what the decoder renders, passed straight to `out`; no route names it, never faded.
inline constexpr auto fromFile = bank::insideInput<"from_file">;
/// The decoder: the media folder, FFmpeg and the programme (`ear-decoder <node>`). Dedicated, as it blocks on the disk
/// and in the source's write.
inline constexpr auto decoder = loop::dedicated<"decoder", Decoder>;

namespace fields {
inline constexpr std::uint32_t mostOfAPath = 1024;
inline constexpr std::string_view states[] = {"playing", "paused", "ended", "empty"};
inline constexpr auto state = status::choice<"state">(writer::loop(decoder), states)
                                  .initially("ended")
                                  .display(Display::box)
                                  .help("ended: past the list's last track; empty: the path holds no audio file");
inline constexpr auto track =
	status::text<"track">(writer::loop(decoder), mostOfAPath).help("the track playing, its path in the media folder");
inline constexpr auto index = status::number<"index">(writer::loop(decoder), 0, 1 << 20, "")
                                  .help("the track's place in the list, from 1; 0 between tracks");
inline constexpr auto count =
	status::number<"count">(writer::loop(decoder), 0, 1 << 20, "").help("how many audio files the list holds");
inline constexpr auto rate = status::number<"rate">(writer::loop(decoder), 0, 1 << 22, "Hz")
                                 .help("the track's own rate, resampled to the graph's");
inline constexpr auto position =
	status::decimal<"positionS">(writer::loop(decoder), 0.0, 1.0e7, "s", 1)
		.help("how far into the track the decoder is; what is heard trails it by the ring");
} // namespace fields

namespace events {
inline constexpr auto trackStarted =
	event::of<"track-started">(EventSeverity::info, "playing {track}", arg::text<"track">(fields::mostOfAPath));
inline constexpr auto trackSkipped = event::of<"track-skipped">(
	EventSeverity::warn, "skipped {track}: {reason}", arg::text<"track">(fields::mostOfAPath), arg::text<"reason">());
inline constexpr auto channelsDropped = event::of<"channels-dropped">(
	EventSeverity::info, "{track} has {channels} channels: those past {outputs} not played",
	arg::text<"track">(fields::mostOfAPath), arg::number<"channels">(1, 64), arg::number<"outputs">(1, 8));
inline constexpr auto listEnded = event::of<"list-ended">(EventSeverity::info, "the list ended");
} // namespace events

namespace actions {
inline constexpr SettingsTable<> nextArgs{"next"};
inline constexpr SettingsTable<> previousArgs{"previous"};
inline constexpr SettingsTable<> pauseArgs{"pause"};
inline constexpr SettingsTable<> resumeArgs{"resume"};
inline constexpr auto secondsRow = setting::required("seconds", setting::decimal(0.0, 1.0e7, "s", {.decimals = 3}));
inline constexpr SettingsTable<secondsRow> seekArgs{"seek"};
inline constexpr auto next = action::call<"next", nextArgs, decoder>("play the next track");
inline constexpr auto previous = action::call<"previous", previousArgs, decoder>("play the track before");
inline constexpr auto pause = action::call<"pause", pauseArgs, decoder>("pause where it is");
inline constexpr auto resume = action::call<"resume", resumeArgs, decoder>("play on from where it paused");
inline constexpr auto seek = action::call<"seek", seekArgs, decoder>("play the track from a time, in seconds");
} // namespace actions

inline constexpr TypeSpec spec{
	.settings = SettingsTable<pathRow, channelsRow, loopRow, crossfadeRow>{"player"},
	.banks = Banks<out, fromFile>{},
	.loops = Loops<decoder>{},
	.status = StatusTable<fields::state, fields::track, fields::index, fields::count, fields::rate, fields::position>{},
	.events = EventTable<events::trackStarted, events::trackSkipped, events::channelsDropped, events::listEnded>{},
	.actions = ActionTable<actions::next, actions::previous, actions::pause, actions::resume, actions::seek>{}};
using Checked = CheckedOf<spec>;

/// The source's ring: 200 ms at the graph rate (rounded up to a power of two), so an action is heard within it and a
/// slow disk read of that much is no gap.
inline std::uint32_t ringFramesFor(const AudioFormat& format) {
	const auto fifth = static_cast<std::uint32_t>(FrameClock(format.rate).frames(std::chrono::milliseconds{200}));
	return std::bit_ceil(std::max(fifth, 2 * format.maxBlock));
}

/// The crossfade in graph frames.
inline std::uint32_t crossfadeFramesFor(const AudioFormat& format, double seconds) {
	return static_cast<std::uint32_t>(
		FrameClock(format.rate)
			.frames(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(seconds))));
}

/// What the decoder plays by: the settings it can take while it runs.
struct PlayerSettings {
	std::string path;
	bool loop = false;
	std::uint32_t crossfadeFrames = 0;
};

inline PlayerSettings settingsFrom(const AudioFormat& format, const Checked& s) {
	return PlayerSettings{.path = s.get<pathRow>(),
	                      .loop = s.get<loopRow>(),
	                      .crossfadeFrames = crossfadeFramesFor(format, s.get<crossfadeRow>())};
}

class Player {
public:
	explicit Player(NodeOf<spec>& node) : node_(node) {}

	static Members<spec> ports(const Checked& s) {
		return {out(members(s.get<channelsRow>())), fromFile(members(s.get<channelsRow>()))};
	}

	/// The media path rule (mediaPathRefused), checked at parse so the mistake is an invalid-settings error.
	static std::expected<void, std::string> check(const Checked& s) {
		if (auto refused = mediaPathRefused(s.get<pathRow>())) return std::unexpected("path: " + *refused);
		return {};
	}

	/// The source on `from_file`, the media folder and the decoder's state; the pass-through to `out`.
	Configured configure(CreateOf<spec>& cx, const Checked& s);
	/// A change of `path`, `loop` or `crossfadeS`, taken by the decoder on its loop at the commit point: a new path
	/// plays its list from the top, the other two from the next change of track.
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now);
	/// The programme plays from the top of its list.
	void start();
	/// The decoder stops writing; the source drops what its ring holds.
	void stop();

private:
	NodeOf<spec>& node_;
};

} // namespace ear::nodes::player
