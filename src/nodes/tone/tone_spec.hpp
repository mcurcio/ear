// The "tone" node type's spec and class (docs/node-types.md#tone; docs/writing-a-node-type.md#the-class): the same sine
// on every output channel, its frequency and level live, its channel count a reshape in place. Private to the type,
// shared by tone.cpp and its tests, which run it through ear::testing::TypeHarness<spec, Tone> by the same handles. In
// the type's own named namespace, never an unnamed one (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <utility>

#include "ear/core/latency.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/dsp/level.hpp"
#include "ear/dsp/svf.hpp"

namespace ear::nodes::tone {

// A log taper ramps on the logarithm, so a change of frequency glides by equal musical steps
// (docs/writing-a-node-type.md#live-rows).
inline constexpr auto freqRow =
	setting::defaulted("freqHz", setting::decimal(10.0, 24000.0, "Hz", {.decimals = 0, .taper = setting::Taper::log}),
                       1000.0)
		.live(setting::ramp(20))
		.help("the sine's frequency, a change gliding over 20 ms; at or above half the graph rate it plays just below "
              "it");
inline constexpr auto levelRow =
	setting::defaulted(
		"levelDb",
		setting::decimal(-90.0, 0.0, "dB", {.decimals = 1, .taper = setting::Taper::db, .minIsSilence = true}), -20.0)
		.live(setting::ramp(20))
		.help("the sine's peak in dB of full scale; -90 is silence");
inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, 64, "channels"), 1u).shapesPorts().inPlace();

inline constexpr auto out = bank::output<"out">;

inline constexpr auto clamped =
	status::flag<"clamped">(writer::rt).help("the frequency is at or above half the graph rate: it plays below it");

inline constexpr TypeSpec spec{.settings = SettingsTable<freqRow, levelRow, channelsRow>{"tone"},
                               .banks = Banks<out>{},
                               .status = StatusTable<clamped>{}};
using Checked = CheckedOf<spec>;

/// Where the sine is, in cycles from 0 up to 1: one block, every channel's, kept by the instance and viewed by each
/// code, so a code a reshape swaps in carries the sine on sample for sample
/// (docs/writing-a-node-type.md#state-across-a-change-and-a-start). A start brings it to 0.
struct Phase {
	double cycles = 0.0;
	void reset() noexcept { cycles = 0.0; }
};

/// The most a frame moves the sine: just below half the graph rate, where it still has a frequency, as a filter's is
/// (docs/writing-a-node-type.md#filters).
inline double stepOf(const FrameClock& clock, double hertz) noexcept {
	return std::min(clock.cyclesPerFrame(hertz), dsp::maxCycles);
}

/// The frequency plays above dsp::maxCycles of the rate: it plays just below half the rate instead.
inline bool clampedAt(const FrameClock& clock, double hertz) noexcept {
	return clock.cyclesPerFrame(hertz) > dsp::maxCycles;
}

/// levelDb's minimum is silence (its row's minIsSilence): exact zeros, never 10^(-90/20).
inline float levelToFactor(float db) noexcept { return dsp::dbToFactorOrSilence(db, -90.0F); }

/// Runs on the realtime thread: reads no clock, allocates nothing, writes every output sample.
class ToneCode {
public:
	ToneCode(dsp::ChannelStates<Phase>::View phase, FrameClock clock) noexcept
		: phase_(std::move(phase)), clock_(clock) {}

	void prepare(const AudioFormat&) noexcept { phase_.prepare(); }
	void release() noexcept { phase_.release(); }

	void process(Io<spec> io, const GraphCycle&) noexcept {
		const Smoothed freq = io.param<freqRow>();
		const Smoothed level = io.param<levelRow>();
		// From the row's target, never its ramped frames, so it changes only when a value set crosses the bound.
		io.set<clamped>(clampedAt(clock_, freq.target()));
		const auto outs = io[out];
		const std::span<float> first = outs[0];
		double& at = phase_[0].cycles;
		const bool steady = freq.steady() && level.steady();
		const double steadyStep = stepOf(clock_, freq.value());
		const float steadyFactor = levelToFactor(level.value());
		for (std::uint32_t i = 0; i < io.frames(); ++i) {
			const float factor = steady ? steadyFactor : levelToFactor(level[i]);
			first[i] = factor * static_cast<float>(std::sin(2.0 * std::numbers::pi * at));
			at += steady ? steadyStep : stepOf(clock_, freq[i]);
			if (at >= 1.0) at -= 1.0;
		}
		for (std::size_t c = 1; c < outs.size(); ++c) std::ranges::copy(first, outs[c].begin());
	}

private:
	dsp::ChannelStates<Phase>::View phase_;
	FrameClock clock_;
};

struct Tone {
	/// One block, what every channel shares: the sine's phase.
	dsp::ChannelStates<Phase> phase;

	static Members<spec> ports(const Checked& s) { return {out(members(s.get<channelsRow>()))}; }

	/// It has no input, so it declares no latency path (docs/writing-a-node-type.md#latency).
	Configured configure(CreateOf<spec>& cx, const Checked&) {
		return cx.applied(ToneCode(phase.create(1, [](std::size_t) { return Phase{}; }), FrameClock(cx.format().rate)));
	}
	/// Called only for a change of channels, its one row that is not live: a code for the new ports on the same phase,
	/// so the sine carries on across the swap and an added channel plays it from its first sample in step with the
	/// others. The live rows' slots stay with the configuration, so a glide in flight goes on.
	Changed configure(ChangeOf<spec>& cx, const Checked&, const Checked&) {
		return cx.applied(
			ToneCode(phase.change(1, 1, [](std::size_t) { return Phase{}; }), FrameClock(cx.format().rate)));
	}
};

} // namespace ear::nodes::tone
