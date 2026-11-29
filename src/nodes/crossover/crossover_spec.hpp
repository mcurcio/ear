// The "crossover" node type's spec and class (docs/node-types.md#crossover; docs/writing-a-node-type.md#the-class): a
// Linkwitz-Riley split of every channel into low and high, its frequency and slope live, its channel count a reshape
// in place. Private to the type, shared by crossover.cpp and its tests, which run it through
// ear::testing::TypeHarness<spec, Crossover> by the same handles. In the type's own named namespace, never an unnamed
// one (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "ear/core/latency.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/dsp/linkwitz_riley.hpp"

namespace ear::nodes::crossover {

using dsp::Slope;
/// lr2, lr4 and lr8: every one runs on every channel at all times.
inline constexpr std::size_t slopes = 3;

inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, 64, "channels"), 2u).shapesPorts().inPlace();
inline constexpr auto freqRow =
	setting::defaulted("freqHz", setting::decimal(20.0, 20000.0, "Hz", {.decimals = 0, .taper = setting::Taper::log}),
                       80.0)
		.live(setting::ramp(20))
		.help("the crossover frequency, low and high moving together; at or above half the graph rate it plays just "
              "below it");
inline constexpr auto slopeRow =
	setting::defaulted("slope", setting::choice<Slope>({{"lr2", Slope::lr2}, {"lr4", Slope::lr4}, {"lr8", Slope::lr8}}),
                       Slope::lr4)
		.live(setting::step)
		.help("12, 24 or 48 dB per octave; a change crossfades both outputs over 50 ms");

inline constexpr auto in = bank::input<"in">;
inline constexpr auto low = bank::output<"low">;
inline constexpr auto high = bank::output<"high">;

inline constexpr auto clamped =
	status::flag<"clamped">(writer::rt).help("the frequency is at or above half the graph rate: it plays below it");

inline constexpr TypeSpec spec{.settings = SettingsTable<channelsRow, freqRow, slopeRow>{"crossover"},
                               .banks = Banks<in, low, high>{},
                               .status = StatusTable<clamped>{}};
using Checked = CheckedOf<spec>;

inline constexpr std::size_t indexOf(Slope slope) noexcept { return static_cast<std::size_t>(slope); }

/// The slopes' weights, what every channel shares, kept by the instance and viewed by each code, so a code a reshape
/// swaps in carries a fade on sample for sample (docs/writing-a-node-type.md#state-across-a-change-and-a-start). The
/// weights sum to 1. A start brings it to rest: its first block settles on the slope it reads then.
struct Weights {
	std::array<double, slopes> weight{};
	Slope target = Slope::lr4;
	bool atRest = true;
	void reset() noexcept { atRest = true; }

	/// One frame of the fade: the target's weight rises by `step`, the others fall in proportion, so the weights keep
	/// summing to 1 however a step mid-fade turned them (docs/node-types.md#crossover). A target that reaches 1 leaves
	/// the others exactly 0.
	void advance(double step) noexcept {
		double& rising = weight[indexOf(target)];
		if (rising >= 1.0) return;
		const double before = rising;
		rising = before + step;
		if (rising >= 1.0 - 1e-12) {
			weight.fill(0.0);
			weight[indexOf(target)] = 1.0;
			return;
		}
		const double scale = (1.0 - rising) / (1.0 - before);
		for (std::size_t s = 0; s < slopes; ++s)
			if (s != indexOf(target)) weight[s] *= scale;
	}
	bool settled() const noexcept { return weight[indexOf(target)] >= 1.0; }
};

/// One channel's splits, one per slope.
struct Channel {
	std::array<dsp::LinkwitzRiley, slopes> splits{};
	void reset() noexcept {
		for (dsp::LinkwitzRiley& split : splits) split.reset();
	}
};

/// 50 ms in frames at the graph rate, rounded to the nearest, at least 1: a change of slope's fade.
inline std::uint32_t fadeFramesAt(const FrameClock& clock) noexcept {
	return static_cast<std::uint32_t>(std::max<std::int64_t>(1, clock.framesNearest(std::chrono::milliseconds{50})));
}

/// The frequency's cycles per frame plays above dsp::maxCycles: tuned just below half the rate.
inline bool clampedAt(const FrameClock& clock, double hertz) noexcept {
	return clock.cyclesPerFrame(hertz) > dsp::maxCycles;
}

class CrossoverCode {
public:
	/// Retuned per piece of at most this many frames while the frequency ramps (docs/writing-a-node-type.md#filters).
	static constexpr std::uint32_t piece = 32;
	/// Frames whose weights are worked out at once, on the stack.
	static constexpr std::uint32_t chunk = 64;

	CrossoverCode(dsp::ChannelStates<Weights>::View weights, dsp::ChannelStates<Channel>::View channels,
	              FrameClock clock) noexcept
		: weights_(std::move(weights)), channels_(std::move(channels)), clock_(clock),
		  step_(1.0 / static_cast<double>(fadeFramesAt(clock))) {}

	void prepare(const AudioFormat&) noexcept {
		weights_.prepare();
		channels_.prepare();
	}
	void release() noexcept {
		weights_.release();
		channels_.release();
	}

	void process(Io<spec> io, const GraphCycle&) noexcept {
		Weights& shared = weights_[0];
		const Slope wanted = io.param<slopeRow>().value();
		if (shared.atRest) {
			shared.weight.fill(0.0);
			shared.weight[indexOf(wanted)] = 1.0;
			shared.atRest = false;
		}
		// The target compared with the weights' own each block, so a step a code swapped in mid-fade turns the fade
		// around from where the weights are, never from Stepped's before
		// (docs/writing-a-node-type.md#state-across-a-change-and-a-start).
		shared.target = wanted;
		const Smoothed freq = io.param<freqRow>();
		// From the row's target, never its ramped frames, so it changes only when a value set crosses the bound.
		io.set<clamped>(clampedAt(clock_, freq.target()));

		const auto ins = io[in];
		const auto lows = io[low];
		const auto highs = io[high];
		forSegments(
			io.frames(), piece,
			[&](std::uint32_t begin, std::uint32_t end) {
				const float hertz = freq[begin + (end - begin - 1) / 2]; // the piece's middle frame
				if (hertz != tunedHertz_) {
					tunedHertz_ = hertz;
					const double cycles = clock_.cyclesPerFrame(hertz);
					for (std::size_t s = 0; s < slopes; ++s)
						tuned_[s] = dsp::linkwitzRiley(static_cast<Slope>(s), cycles);
				}
				for (std::uint32_t from = begin; from < end; from += chunk)
					playChunk(ins, lows, highs, shared, from, std::min(end, from + chunk));
			},
			freq);
	}

private:
	/// Frames [from, to) of every channel: each output the weighted sum of the three slopes' outputs, every slope run
	/// so the one a fade turns to carries no start-up transient. Frame i of a fade is its (i + 1)th step, as a ramp's
	/// is (docs/writing-a-node-type.md#live-rows).
	void playChunk(std::span<const std::span<const float>> ins, std::span<const std::span<float>> lows,
	               std::span<const std::span<float>> highs, Weights& shared, std::uint32_t from,
	               std::uint32_t to) noexcept {
		const std::uint32_t frames = to - from;
		std::array<std::array<float, chunk>, slopes> weights{};
		for (std::uint32_t i = 0; i < frames; ++i) {
			shared.advance(step_);
			for (std::size_t s = 0; s < slopes; ++s) weights[s][i] = static_cast<float>(shared.weight[s]);
		}
		for (std::size_t c = 0; c < ins.size(); ++c) {
			// Read before any write: an output may share the input's buffer.
			std::array<float, chunk> x{};
			std::copy_n(ins[c].data() + from, frames, x.data());
			float* const lowOut = lows[c].data() + from;
			float* const highOut = highs[c].data() + from;
			auto& splits = channels_[c].splits;
			for (std::uint32_t i = 0; i < frames; ++i) {
				float l = 0.0F;
				float h = 0.0F;
				for (std::size_t s = 0; s < slopes; ++s) {
					const dsp::Split split = splits[s].process(tuned_[s], x[i]);
					l += weights[s][i] * split.low;
					h += weights[s][i] * split.high;
				}
				lowOut[i] = l;
				highOut[i] = h;
			}
		}
	}

	dsp::ChannelStates<Weights>::View weights_;
	dsp::ChannelStates<Channel>::View channels_;
	FrameClock clock_;
	double step_;
	/// The last tuning worked out, so a steady frequency costs no tan. Derived, never signal state, so a code keeps
	/// its own.
	float tunedHertz_ = -1.0F;
	std::array<dsp::LinkwitzRileyCoefficients, slopes> tuned_{};
};

struct Crossover {
	/// One block, what every channel shares: the slopes' weights.
	dsp::ChannelStates<Weights> weights;
	/// A block per channel: its three splits.
	dsp::ChannelStates<Channel> channels;

	static Members<spec> ports(const Checked& s) {
		const std::uint32_t n = s.get<channelsRow>();
		return {in(members(n)), low(members(n)), high(members(n))};
	}

	/// `in` to `low` and `in` to `high` are paths with no delay, so the code is no latency barrier
	/// (docs/writing-a-node-type.md#latency).
	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		cx.declareLatency(in, low, Latency{0, 0});
		cx.declareLatency(in, high, Latency{0, 0});
		return cx.applied(CrossoverCode(weights.create(1, [](std::size_t) { return Weights{}; }),
		                                channels.create(s.get<channelsRow>(), [](std::size_t) { return Channel{}; }),
		                                FrameClock(cx.format().rate)));
	}
	/// Called only for a change of channels, its one row that is not live: a code for the new ports on the same
	/// weights and the kept channels' splits, so every filter and fade carries on across the swap. It declares no
	/// latency, so the configuration's paths stay.
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
		return cx.applied(CrossoverCode(
			weights.change(1, 1, [](std::size_t) { return Weights{}; }),
			channels.change(old.get<channelsRow>(), now.get<channelsRow>(), [](std::size_t) { return Channel{}; }),
			FrameClock(cx.format().rate)));
	}
};

} // namespace ear::nodes::crossover
