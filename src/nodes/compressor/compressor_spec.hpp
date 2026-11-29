// The "compressor" node type's spec and class (docs/node-types.md#compressor; docs/writing-a-node-type.md#the-class): a
// feed-forward compressor on every channel, its level read from `in` or, with `key`, from the `key` bank, so it ducks;
// every adjustment live but its channel count and `key`, which reshape it in place. Private to the type, shared by
// compressor.cpp and its tests, which run it through ear::testing::TypeHarness<spec, Compressor> by the same handles.
// In the type's own named namespace, never an unnamed one (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "ear/core/latency.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/dsp/dynamics.hpp"
#include "ear/dsp/level.hpp"

namespace ear::nodes::compressor {

inline constexpr std::uint32_t maxChannels = 64;

inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, maxChannels, "channels"), 2u).shapesPorts().inPlace();
inline constexpr auto thresholdRow =
	setting::defaulted("thresholdDb", setting::decimal(-60.0, 0.0, "dB", {.decimals = 1, .taper = setting::Taper::db}),
                       -20.0)
		.live(setting::ramp(20))
		.help("the level in dBFS above which it reduces the gain");
inline constexpr auto ratioRow =
	setting::defaulted("ratio", setting::decimal(1.0, 20.0, {}, {.decimals = 2, .taper = setting::Taper::log}), 4.0)
		.live(setting::ramp(20))
		.help("how many dB a level rises above the threshold for each dB the output rises");
inline constexpr auto kneeRow = setting::defaulted("kneeDb", setting::decimal(0.0, 24.0, "dB", {.decimals = 1}), 6.0)
                                    .live(setting::step)
                                    .help("how wide the soft knee centred on the threshold is, 0 for a hard knee");
inline constexpr auto attackRow =
	setting::defaulted("attackMs", setting::decimal(0.1, 200.0, "ms", {.decimals = 1}), 10.0)
		.live(setting::step)
		.help("how fast the gain falls once the level is over: 1 - 1/e of the way in this time");
inline constexpr auto releaseRow =
	setting::defaulted("releaseMs", setting::decimal(1.0, 5000.0, "ms", {.decimals = 0}), 150.0)
		.live(setting::step)
		.help("how fast the gain recovers once the level falls: 1 - 1/e of the way in this time");
inline constexpr auto makeupRow =
	setting::defaulted("makeupDb", setting::decimal(-24.0, 24.0, "dB", {.decimals = 1}), 0.0)
		.live(setting::ramp(20))
		.help("a gain in dB after the reduction");
inline constexpr auto linkRow = setting::defaulted("link", setting::boolean(), true)
                                    .live(setting::step)
                                    .help("one level for every channel, from the loudest, so the image never shifts");
inline constexpr auto keyRow =
	setting::defaulted("key", setting::boolean(), false)
		.shapesPorts()
		.inPlace()
		.help("read the level from the key inputs instead of in, so another signal ducks this one");

inline constexpr auto in = bank::input<"in">;
/// The sidechain: `channels` members with `key`, none without (docs/node-types.md#compressor).
inline constexpr auto key = bank::input<"key">;
inline constexpr auto out = bank::output<"out">;

inline constexpr auto reduction =
	meter::reduction<"reduction">(40.0).help("the most gain reduction in the window in dB, before makeup");

inline constexpr TypeSpec spec{
	.settings =
		SettingsTable<channelsRow, thresholdRow, ratioRow, kneeRow, attackRow, releaseRow, makeupRow, linkRow, keyRow>{
			"compressor"},
	.banks = Banks<in, key, out>{},
	.meters = MeterTable<reduction>{}};
using Checked = CheckedOf<spec>;

/// One channel's smoothed gain reduction, kept by the instance (docs/writing-a-node-type.md#state-across-a-change-and-a-start):
/// a code a change or a reshape swaps in carries it on, a channel a reshape adds starts at no reduction, and a start
/// begins from rest.
struct Channel {
	dsp::PeakFollower follower;
	void reset() noexcept { follower.reset(); }
};

class CompressorCode {
public:
	CompressorCode(dsp::ChannelStates<Channel>::View channels, bool keyed, FrameClock clock) noexcept
		: channels_(std::move(channels)), keyed_(keyed), clock_(clock) {}

	void prepare(const AudioFormat&) noexcept { channels_.prepare(); }
	void release() noexcept { channels_.release(); }

	void process(Io<spec> io, const GraphCycle&) noexcept {
		const auto ins = io[in];
		const auto keys = io[key];
		const auto outs = io[out];
		// The level is read from the key bank with `key`: this code's from its first block, as its ports are.
		const auto detected = keyed_ ? keys : ins;
		const std::size_t channels = std::min(ins.size(), outs.size());
		const bool link = io.param<linkRow>().value();
		const dsp::PeakFollowerCoefficients times =
			dsp::peakFollower(clock_, static_cast<double>(io.param<attackRow>().value()),
		                      static_cast<double>(io.param<releaseRow>().value()));
		const Smoothed threshold = io.param<thresholdRow>();
		const Smoothed ratio = io.param<ratioRow>();
		const Smoothed makeup = io.param<makeupRow>();
		const bool steady = threshold.steady() && ratio.steady() && makeup.steady();
		dsp::GainComputer computer{
			.thresholdDb = threshold.value(), .ratio = ratio.value(), .kneeDb = io.param<kneeRow>().value()};
		float makeupDb = makeup.value();
		double most = 0.0;
		for (std::uint32_t i = 0; i < io.frames(); ++i) {
			if (!steady) {
				computer.thresholdDb = threshold[i];
				computer.ratio = ratio[i];
				makeupDb = makeup[i];
			}
			// Every input of the frame is read before any output is written: an output may share an input's buffer.
			float loudest = 0.0F;
			for (std::size_t c = 0; c < channels; ++c) {
				samples_[c] = ins[c][i];
				levels_[c] = c < detected.size() ? std::abs(detected[c][i]) : 0.0F;
				loudest = std::max(loudest, levels_[c]);
			}
			// The gain computer, then the follower on its reduction, after it (docs/node-types.md#compressor): whatever
			// moves the computed reduction (a level, the threshold, the ratio, a step of the knee or the link) reaches
			// the gain no faster than the attack and release allow.
			const float linked = link ? computer.reductionDb(dsp::factorToDb(loudest)) : 0.0F;
			for (std::size_t c = 0; c < channels; ++c) {
				const float computed = link ? linked : computer.reductionDb(dsp::factorToDb(levels_[c]));
				const double smoothed = channels_[c].follower.process(times, computed);
				most = std::max(most, smoothed);
				outs[c][i] = samples_[c] * dsp::dbToFactor(makeupDb - static_cast<float>(smoothed));
			}
		}
		io.meter<reduction>(most);
	}

private:
	dsp::ChannelStates<Channel>::View channels_;
	bool keyed_;
	FrameClock clock_;
	/// The frame's inputs and levels. Derived within a frame, never signal state, so a code keeps its own.
	std::array<float, maxChannels> samples_{};
	std::array<float, maxChannels> levels_{};
};

/// `in` to `out` is a path with no delay, and with `key` so is `key` to `out`, so the key's source is told the latency
/// downstream (docs/writing-a-node-type.md#latency). A bank with no members has no path.
template <class Context> void declarePaths(Context& cx, bool keyed) {
	cx.declareLatency(in, out, Latency{0, 0});
	if (keyed) cx.declareLatency(key, out, Latency{0, 0});
}

struct Compressor {
	/// A block per channel: its follower.
	dsp::ChannelStates<Channel> channels;

	static Members<spec> ports(const Checked& s) {
		const std::uint32_t n = s.get<channelsRow>();
		return {in(members(n)), key(members(s.get<keyRow>() ? n : 0)), out(members(n))};
	}

	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		declarePaths(cx, s.get<keyRow>());
		return cx.applied(CompressorCode(channels.create(s.get<channelsRow>(), [](std::size_t) { return Channel{}; }),
		                                 s.get<keyRow>(), FrameClock(cx.format().rate)));
	}
	/// A change of `channels` or `key`, its rows that are not live: a code for the new ports on the same followers,
	/// the kept channels' carried. A change version that declares any path replaces the plan, so a change of `key`
	/// declares both paths again, or `in`'s alone; one of `channels` alone declares none and the paths stay.
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
		if (old.get<keyRow>() != now.get<keyRow>()) declarePaths(cx, now.get<keyRow>());
		return cx.applied(CompressorCode(
			channels.change(old.get<channelsRow>(), now.get<channelsRow>(), [](std::size_t) { return Channel{}; }),
			now.get<keyRow>(), FrameClock(cx.format().rate)));
	}
};

} // namespace ear::nodes::compressor
