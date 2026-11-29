// The "delay" node type's spec and class (docs/node-types.md#delay; docs/writing-a-node-type.md#the-class): every
// channel delayed by its own whole frames, each delay a change in place that crossfades from the old tap and declares
// the new latency, its channel count a reshape in place. Private to the type, shared by delay.cpp and its tests, which
// run it through ear::testing::TypeHarness<spec, Delay> by the same handles. In the type's own named namespace, never
// an unnamed one (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "ear/core/latency.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/dsp/delay_line.hpp"

namespace ear::nodes::delay {

inline constexpr std::uint32_t maxChannels = 64;
/// The longest delay a channel plays, and so its line's length at the graph rate.
inline constexpr std::chrono::milliseconds longest{1000};
/// How long a change of a channel's delay crossfades from the old tap to the new.
inline constexpr std::chrono::milliseconds fade{20};

inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, maxChannels, "channels"), 2u).shapesPorts().inPlace();
inline constexpr auto msRow =
	setting::indexed("ms", channelsRow, setting::decimal(0.0, 1000.0, "ms", {.decimals = 2}), 0.0)
		.inPlace()
		.help("the channel's delay, played to the nearest whole frame; a change crossfades from the old delay over "
              "20 ms");

inline constexpr auto in = bank::input<"in">;
inline constexpr auto out = bank::output<"out">;

inline constexpr TypeSpec spec{.settings = SettingsTable<channelsRow, msRow>{"delay"}, .banks = Banks<in, out>{}};
using Checked = CheckedOf<spec>;

/// A delay in ms as the nearest whole frame at the graph rate: round(ms × rate / 1000).
inline std::size_t framesOf(const FrameClock& clock, double ms) noexcept {
	const auto ns = std::chrono::nanoseconds{std::llround(ms * 1e6)};
	return static_cast<std::size_t>(std::max<std::int64_t>(0, clock.framesNearest(ns)));
}

/// Each active channel's delay in frames, channel c at [c].
inline std::array<std::size_t, maxChannels> tapsOf(const FrameClock& clock, const Checked& s) {
	std::array<std::size_t, maxChannels> taps{};
	for (std::uint32_t c = 0; c < s.count<msRow>(); ++c) taps[c] = framesOf(clock, s.get<msRow>(c));
	return taps;
}

/// The smallest and largest delay of the active channels: the latency on `in` to `out`.
inline Latency latencyOf(const std::array<std::size_t, maxChannels>& taps, std::uint32_t channels) noexcept {
	const auto active = std::span(taps).first(channels);
	const auto [least, most] = std::ranges::minmax(active);
	return Latency{static_cast<std::uint32_t>(least), static_cast<std::uint32_t>(most)};
}

/// One channel's line, its write position and the crossfade between its taps, kept by the instance and viewed by each
/// code, so a code a change swaps in reads the same line on from its new tap
/// (docs/writing-a-node-type.md#state-across-a-change-and-a-start). A start brings it to rest: a silent line, and its
/// first block settles on the tap it reads then, with no fade.
struct Channel {
	dsp::DelayLine line;
	dsp::TapCrossfade taps;
	bool atRest = true;
	void reset() noexcept {
		line.reset();
		taps.reset();
		atRest = true;
	}
};

/// The crossfade's length in whole frames at the graph rate.
inline std::uint32_t fadeOf(const FrameClock& clock) noexcept {
	return static_cast<std::uint32_t>(std::max<std::int64_t>(0, clock.frames(fade)));
}

/// Channel c's block, made on the main loop: a silent line long enough for the longest delay, sounding its tap.
inline auto maker(const FrameClock& clock, const std::array<std::size_t, maxChannels>& taps) {
	return [clock, taps](std::size_t c) {
		return Channel{.line = dsp::DelayLine(clock, longest), .taps = dsp::TapCrossfade(taps[c], fadeOf(clock))};
	};
}

class DelayCode {
public:
	DelayCode(dsp::ChannelStates<Channel>::View channels, std::array<std::size_t, maxChannels> taps,
	          std::uint32_t fadeFrames) noexcept
		: channels_(std::move(channels)), taps_(taps), fadeFrames_(fadeFrames) {}

	void prepare(const AudioFormat&) noexcept { channels_.prepare(); }
	void release() noexcept { channels_.release(); }

	void process(Io<spec> io, const GraphCycle&) noexcept {
		const auto ins = io[in];
		const auto outs = io[out];
		for (std::size_t c = 0; c < ins.size(); ++c) {
			Channel& channel = channels_[c];
			if (channel.atRest) {
				channel.taps = dsp::TapCrossfade(taps_[c], fadeFrames_);
				channel.atRest = false;
			} else {
				// The code's tap asked each block: a fade in flight finishes first and this one waits for it
				// (docs/writing-a-node-type.md#state-across-a-change-and-a-start); the tap sounding asks nothing.
				channel.taps.retarget(taps_[c]);
			}
			// Each sample is pushed before its frame is written, so an output may share its input's buffer.
			channel.taps.process(channel.line, ins[c], outs[c]);
		}
	}

private:
	dsp::ChannelStates<Channel>::View channels_;
	std::array<std::size_t, maxChannels> taps_;
	std::uint32_t fadeFrames_;
};

struct Delay {
	/// A block per channel: its line and taps.
	dsp::ChannelStates<Channel> channels;

	static Members<spec> ports(const Checked& s) {
		const std::uint32_t n = s.get<channelsRow>();
		return {in(members(n)), out(members(n))};
	}

	/// `in` to `out` is a path of the active channels' smallest to largest delay, so latency beyond either side
	/// reaches the other with the audio held (docs/writing-a-node-type.md#latency).
	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		const FrameClock clock(cx.format().rate);
		const auto taps = tapsOf(clock, s);
		cx.declareLatency(in, out, latencyOf(taps, s.get<channelsRow>()));
		return cx.applied(DelayCode(channels.create(s.get<channelsRow>(), maker(clock, taps)), taps, fadeOf(clock)));
	}
	/// A change of a delay or of the channel count: a code on the same lines reading the new taps, the kept channels'
	/// lines and fades carried, and the latency declared again from the new taps at the commit point.
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
		const FrameClock clock(cx.format().rate);
		const auto taps = tapsOf(clock, now);
		cx.declareLatency(in, out, latencyOf(taps, now.get<channelsRow>()));
		return cx.applied(DelayCode(channels.change(old.get<channelsRow>(), now.get<channelsRow>(), maker(clock, taps)),
		                            taps, fadeOf(clock)));
	}
};

} // namespace ear::nodes::delay
