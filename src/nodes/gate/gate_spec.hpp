// The "gate" node type's spec and class (docs/node-types.md#gate; docs/writing-a-node-type.md#the-class): a noise gate
// on every channel, its level a 20 ms peak hold of `in` or, with `key`, of the `key` bank; every adjustment live but its
// channel count and `key`, which reshape it in place. Private to the type, shared by gate.cpp and its tests, which run
// it through ear::testing::TypeHarness<spec, Gate> by the same handles. In the type's own named namespace, never an
// unnamed one (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "ear/core/latency.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/dsp/dynamics.hpp"
#include "ear/dsp/level.hpp"

namespace ear::nodes::gate {

inline constexpr std::uint32_t maxChannels = 64;
/// The detector's peak hold: the largest |x| over this long, so a sine of 50 Hz or above never falls between its peaks.
inline constexpr std::chrono::milliseconds peakHold{20};
/// A closed gate at `rangeDb -90` is silence: its reduction reads 90 and it plays exact zeros once the follower is
/// within `snapDb` of it (docs/node-types.md#gate).
inline constexpr double silenceDb = 90.0;
inline constexpr double snapDb = 0.1;

inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, maxChannels, "channels"), 2u).shapesPorts().inPlace();
inline constexpr auto thresholdRow =
	setting::defaulted("thresholdDb", setting::decimal(-90.0, 0.0, "dB", {.decimals = 1, .taper = setting::Taper::db}),
                       -60.0)
		.live(setting::ramp(20))
		.help("the level in dBFS above which it opens");
inline constexpr auto hysteresisRow =
	setting::defaulted("hysteresisDb", setting::decimal(0.0, 20.0, "dB", {.decimals = 1}), 3.0)
		.live(setting::step)
		.help("how far below the threshold the level must fall before it closes");
inline constexpr auto rangeRow =
	setting::defaulted("rangeDb", setting::decimal(-90.0, 0.0, "dB", {.decimals = 1, .taper = setting::Taper::db}),
                       -90.0)
		.live(setting::ramp(20))
		.help("the gain while closed in dB; -90 is silence");
inline constexpr auto attackRow =
	setting::defaulted("attackMs", setting::decimal(0.1, 50.0, "ms", {.decimals = 1}), 1.0)
		.live(setting::step)
		.help("how fast it opens: 1 - 1/e of the way in this time");
inline constexpr auto holdRow = setting::defaulted("holdMs", setting::decimal(0.0, 2000.0, "ms", {.decimals = 0}), 50.0)
                                    .live(setting::step)
                                    .help("how long it stays open once the level has fallen below the close level");
inline constexpr auto releaseRow =
	setting::defaulted("releaseMs", setting::decimal(1.0, 5000.0, "ms", {.decimals = 0}), 200.0)
		.live(setting::step)
		.help("how fast it closes: 1 - 1/e of the way in this time");
inline constexpr auto linkRow = setting::defaulted("link", setting::boolean(), true)
                                    .live(setting::step)
                                    .help("one gate for every channel, from the loudest, so the image never shifts");
inline constexpr auto keyRow =
	setting::defaulted("key", setting::boolean(), false)
		.shapesPorts()
		.inPlace()
		.help("read the level from the key inputs instead of in, so another signal opens it");

inline constexpr auto in = bank::input<"in">;
/// The sidechain: `channels` members with `key`, none without (docs/node-types.md#gate).
inline constexpr auto key = bank::input<"key">;
inline constexpr auto out = bank::output<"out">;

inline constexpr auto reduction =
	meter::reduction<"reduction">(silenceDb).help("the most the gain was below 0 dB in the window, in dB");
inline constexpr auto open = meter::light<"open">().help("whether the gate was open in the window, its hold counted");

inline constexpr TypeSpec spec{.settings = SettingsTable<channelsRow, thresholdRow, hysteresisRow, rangeRow, attackRow,
                                                         holdRow, releaseRow, linkRow, keyRow>{"gate"},
                               .banks = Banks<in, key, out>{},
                               .meters = MeterTable<reduction, open>{}};
using Checked = CheckedOf<spec>;

/// One gate's decision, from its level frame by frame: open above the open level, closed once the level has been
/// below the close level for more than the hold (docs/node-types.md#gate).
struct Detector {
	bool open = false;
	/// Frames in a row the level has been below the close level while open.
	std::uint32_t below = 0;

	bool step(float peak, float openAt, float closeAt, std::uint32_t hold) noexcept {
		if (peak > openAt) {
			open = true;
			below = 0;
		} else if (open) {
			if (peak >= closeAt) below = 0;
			else if (below >= hold) open = false;
			else ++below;
		}
		return open;
	}
	void reset() noexcept { *this = Detector{}; }
};

/// The linked gate's decision, one for the node, kept by the instance as the channels' state is.
struct Shared {
	Detector linked;
	void reset() noexcept { linked.reset(); }
};

/// One channel's state, kept by the instance (docs/writing-a-node-type.md#state-across-a-change-and-a-start): its peak
/// hold on -|x| of what it detects, its own gate's decision and its gain's follower. A code a change or a reshape swaps
/// in carries it on; a channel a reshape adds and a start begin closed at the range, with a silent peak hold.
struct Channel {
	dsp::SlidingMin hold;
	Detector own;
	dsp::PeakFollower follower;
	bool atRest = true;
	void reset() noexcept {
		hold.reset(0.0F);
		own.reset();
		follower.reset();
		atRest = true;
	}
};

/// The gain's follower runs on its reduction in dB, after the decision (docs/writing-a-node-type.md#dynamics): the
/// reduction rises as the gate closes, at `releaseMs`, and falls as it opens, at `attackMs`.
inline dsp::PeakFollowerCoefficients gainTimes(FrameClock clock, double attackMs, double releaseMs) noexcept {
	return dsp::peakFollower(clock, releaseMs, attackMs);
}

/// `holdMs` as the nearest whole frame at the graph rate.
inline std::uint32_t holdFramesOf(const FrameClock& clock, double ms) noexcept {
	const auto ns = std::chrono::nanoseconds{std::llround(ms * 1e6)};
	return static_cast<std::uint32_t>(std::max<std::int64_t>(0, clock.framesNearest(ns)));
}

class GateCode {
public:
	GateCode(dsp::ChannelStates<Shared>::View shared, dsp::ChannelStates<Channel>::View channels, bool keyed,
	         FrameClock clock) noexcept
		: shared_(std::move(shared)), channels_(std::move(channels)), keyed_(keyed), clock_(clock) {}

	void prepare(const AudioFormat&) noexcept {
		shared_.prepare();
		channels_.prepare();
	}
	void release() noexcept {
		shared_.release();
		channels_.release();
	}

	void process(Io<spec> io, const GraphCycle&) noexcept {
		const auto ins = io[in];
		const auto keys = io[key];
		const auto outs = io[out];
		// The level is read from the key bank with `key`: this code's from its first block, as its ports are.
		const auto detected = keyed_ ? keys : ins;
		const std::size_t channels = std::min(ins.size(), outs.size());
		Detector& linked = shared_[0].linked;
		const bool link = io.param<linkRow>().value();
		const float hysteresis = io.param<hysteresisRow>().value();
		const std::uint32_t hold = holdFramesOf(clock_, static_cast<double>(io.param<holdRow>().value()));
		const dsp::PeakFollowerCoefficients times =
			gainTimes(clock_, static_cast<double>(io.param<attackRow>().value()),
		              static_cast<double>(io.param<releaseRow>().value()));
		const Smoothed threshold = io.param<thresholdRow>();
		const Smoothed range = io.param<rangeRow>();
		const bool steady = threshold.steady() && range.steady();
		Levels levels = levelsAt(threshold.value(), hysteresis, range.value());
		double most = 0.0;
		bool anyOpen = false;
		for (std::uint32_t i = 0; i < io.frames(); ++i) {
			if (!steady) levels = levelsAt(threshold[i], hysteresis, range[i]);
			// Every input of the frame is read first: with link, every channel's level decides each channel's gate.
			float loudest = 0.0F;
			for (std::size_t c = 0; c < channels; ++c) {
				Channel& ch = channels_[c];
				samples_[c] = ins[c][i];
				ch.hold.push(c < detected.size() ? -std::abs(detected[c][i]) : 0.0F);
				peaks_[c] = -ch.hold.min(ch.hold.longest());
				loudest = std::max(loudest, peaks_[c]);
			}
			// Both decisions run on every frame, so a step of link changes only which one each gain follows.
			const bool linkedOpen = linked.step(loudest, levels.openAt, levels.closeAt, hold);
			for (std::size_t c = 0; c < channels; ++c) {
				Channel& ch = channels_[c];
				const bool ownOpen = ch.own.step(peaks_[c], levels.openAt, levels.closeAt, hold);
				const bool isOpen = link ? linkedOpen : ownOpen;
				if (ch.atRest) {
					// A start, or a channel a reshape adds: closed at the range.
					(void)ch.follower.process(atOnce, levels.closedDb);
					ch.atRest = false;
				}
				// The follower on the gain's reduction, after the decision (docs/node-types.md#gate): opening, closing
				// and whatever moves the decision (the threshold, a step of the hysteresis, the hold or the link) reach
				// the gain at the attack or the release, never at once.
				double r = ch.follower.process(times, isOpen ? 0.0 : levels.closedDb);
				if (!isOpen && levels.closedDb >= silenceDb && r >= silenceDb - snapDb)
					r = ch.follower.process(atOnce, silenceDb);
				most = std::max(most, r);
				anyOpen = anyOpen || isOpen;
				outs[c][i] = r >= silenceDb ? 0.0F : samples_[c] * dsp::dbToFactor(-static_cast<float>(r));
			}
		}
		io.meter<reduction>(most);
		io.meter<open>(anyOpen);
	}

private:
	/// The two levels the decision compares a peak with, as factors, and the closed gain's reduction in dB.
	struct Levels {
		float openAt;
		float closeAt;
		double closedDb;
	};
	static Levels levelsAt(float thresholdDb, float hysteresisDb, float rangeDb) noexcept {
		return {.openAt = dsp::dbToFactor(thresholdDb),
		        .closeAt = dsp::dbToFactor(thresholdDb - hysteresisDb),
		        .closedDb = rangeDb <= -silenceDb ? silenceDb : -static_cast<double>(rangeDb)};
	}
	static constexpr dsp::PeakFollowerCoefficients atOnce{};

	dsp::ChannelStates<Shared>::View shared_;
	dsp::ChannelStates<Channel>::View channels_;
	bool keyed_;
	FrameClock clock_;
	/// The frame's inputs and peaks. Derived within a frame, never signal state, so a code keeps its own.
	std::array<float, maxChannels> samples_{};
	std::array<float, maxChannels> peaks_{};
};

/// `in` to `out` is a path with no delay, and with `key` so is `key` to `out`, so the key's source is told the latency
/// downstream (docs/writing-a-node-type.md#latency). A bank with no members has no path.
template <class Context> void declarePaths(Context& cx, bool keyed) {
	cx.declareLatency(in, out, Latency{0, 0});
	if (keyed) cx.declareLatency(key, out, Latency{0, 0});
}

/// A channel's block, made on the main loop (its peak hold allocates): at rest, closed, its peak hold silent.
inline auto channelMaker(const FrameClock& clock) {
	return [clock](std::size_t) {
		return Channel{.hold = dsp::SlidingMin(clock, peakHold, 0.0F), .own = {}, .follower = {}, .atRest = true};
	};
}

struct Gate {
	/// One block: the linked decision.
	dsp::ChannelStates<Shared> shared;
	/// A block per channel: its peak hold, its own decision and its follower.
	dsp::ChannelStates<Channel> channels;

	static Members<spec> ports(const Checked& s) {
		const std::uint32_t n = s.get<channelsRow>();
		return {in(members(n)), key(members(s.get<keyRow>() ? n : 0)), out(members(n))};
	}

	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		declarePaths(cx, s.get<keyRow>());
		const FrameClock clock(cx.format().rate);
		return cx.applied(GateCode(shared.create(1, [](std::size_t) { return Shared{}; }),
		                           channels.create(s.get<channelsRow>(), channelMaker(clock)), s.get<keyRow>(), clock));
	}
	/// A change of `channels` or `key`, its rows that are not live: a code for the new ports on the same state, the
	/// kept channels' carried. A change version that declares any path replaces the plan, so a change of `key` declares
	/// both paths again, or `in`'s alone; one of `channels` alone declares none and the paths stay.
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
		if (old.get<keyRow>() != now.get<keyRow>()) declarePaths(cx, now.get<keyRow>());
		const FrameClock clock(cx.format().rate);
		return cx.applied(GateCode(shared.change(1, 1, [](std::size_t) { return Shared{}; }),
		                           channels.change(old.get<channelsRow>(), now.get<channelsRow>(), channelMaker(clock)),
		                           now.get<keyRow>(), clock));
	}
};

} // namespace ear::nodes::gate
