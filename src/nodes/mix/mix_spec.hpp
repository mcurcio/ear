// The "mix" node type's spec and class (docs/node-types.md#mix; docs/writing-a-node-type.md#the-class): a console of up
// to 8 inputs of `channels` channels each into one output bank, each input with its own level and mute, and a master
// level, every adjustment live but the two counts, which reshape the node in place. Private to the type, shared by
// mix.cpp and its tests, which run it through ear::testing::TypeHarness<spec, Mix> by the same handles. In the type's
// own named namespace, never an unnamed one (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <utility>

#include "ear/core/lifecycle.hpp"
#include "ear/dsp/level.hpp"

namespace ear::nodes::mix {

inline constexpr std::uint32_t maxInputs = 8;

inline constexpr auto inputsRow =
	setting::defaulted("inputs", setting::number(1, maxInputs, "inputs"), 2u).shapesPorts().inPlace();
inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, 64, "channels"), 2u).shapesPorts().inPlace();
inline constexpr auto levelRow =
	setting::indexed(
		"levelDb", inputsRow,
		setting::decimal(-90.0, 12.0, "dB", {.decimals = 1, .taper = setting::Taper::db, .minIsSilence = true}), 0.0)
		.live(setting::ramp(20));
inline constexpr auto muteRow = setting::indexed("mute", inputsRow, setting::boolean(), false).live(setting::ramp(10));
inline constexpr auto masterRow =
	setting::defaulted(
		"masterDb",
		setting::decimal(-90.0, 12.0, "dB", {.decimals = 1, .taper = setting::Taper::db, .minIsSilence = true}), 0.0)
		.live(setting::ramp(20));

// A spec's banks are fixed at compile time, so all 8 inputs are declared and those at or above `inputs` have no members
// (docs/node-types.md#mix): one bank per input keeps a route readable (`zone:in2.1`).
inline constexpr auto in1 = bank::input<"in1">;
inline constexpr auto in2 = bank::input<"in2">;
inline constexpr auto in3 = bank::input<"in3">;
inline constexpr auto in4 = bank::input<"in4">;
inline constexpr auto in5 = bank::input<"in5">;
inline constexpr auto in6 = bank::input<"in6">;
inline constexpr auto in7 = bank::input<"in7">;
inline constexpr auto in8 = bank::input<"in8">;
inline constexpr auto out = bank::output<"out">;

inline constexpr TypeSpec spec{.settings = SettingsTable<inputsRow, channelsRow, levelRow, muteRow, masterRow>{"mix"},
                               .banks = Banks<in1, in2, in3, in4, in5, in6, in7, in8, out>{}};
using Checked = CheckedOf<spec>;

/// Calls fn(k, handle) for each input bank, k from 0, in order.
template <class Fn> constexpr void forEachInput(Fn&& fn) {
	[&]<std::size_t... K>(std::index_sequence<K...>) {
		constexpr auto handles = std::tuple{in1, in2, in3, in4, in5, in6, in7, in8};
		(fn(K, std::get<K>(handles)), ...);
	}(std::make_index_sequence<maxInputs>{});
}

/// A level at its minimum is silence (its row's minIsSilence): exact zeros, never 10^(-90/20).
inline float levelToFactor(float db) noexcept { return dsp::dbToFactorOrSilence(db, -90.0F); }

/// The code holds nothing between blocks: every factor is a live slot's, read afresh each block, so a code a reshape
/// swaps in carries on with no state to hand over.
struct MixCode {
	/// Frames whose factors are worked out at once while something ramps: 8 inputs of 64 floats on the stack.
	static constexpr std::uint32_t piece = 64;

	void process(Io<spec> io, const GraphCycle&) noexcept {
		const std::array<std::span<const std::span<const float>>, maxInputs> ins{io[in1], io[in2], io[in3], io[in4],
		                                                                         io[in5], io[in6], io[in7], io[in8]};
		const auto outs = io[out];
		const std::uint32_t active = std::min(io.count<levelRow>(), maxInputs);
		const Smoothed master = io.param<masterRow>();
		bool steady = master.steady();
		for (std::uint32_t k = 0; k < active; ++k)
			steady = steady && io.param<levelRow>(k).steady() && io.param<muteRow>(k).steady();

		// factors[k * piece + i]: input k's whole factor on frame begin + i, its level times its mute's weight
		// (a ramped boolean, docs/writing-a-node-type.md#live-rows) times the master.
		std::array<float, maxInputs * piece> factors{};
		const auto factorAt = [&](std::uint32_t k, std::uint32_t frame) {
			const Smoothed level = io.param<levelRow>(k);
			const Smoothed mute = io.param<muteRow>(k);
			return levelToFactor(level[frame]) * (1.0F - mute[frame]) * levelToFactor(master[frame]);
		};
		for (std::uint32_t begin = 0; begin < io.frames(); begin += piece) {
			const std::uint32_t frames = std::min(piece, io.frames() - begin);
			for (std::uint32_t k = 0; k < active; ++k) {
				float* const factor = factors.data() + std::size_t{k} * piece;
				if (steady) std::fill_n(factor, frames, factorAt(k, 0));
				else
					for (std::uint32_t i = 0; i < frames; ++i) factor[i] = factorAt(k, begin + i);
			}
			for (std::size_t c = 0; c < outs.size(); ++c) {
				float* const sink = outs[c].data() + begin;
				std::fill_n(sink, frames, 0.0F);
				for (std::uint32_t k = 0; k < active; ++k) {
					if (c >= ins[k].size()) continue;
					const float* const source = ins[k][c].data() + begin;
					const float* const factor = factors.data() + std::size_t{k} * piece;
					for (std::uint32_t i = 0; i < frames; ++i) sink[i] += source[i] * factor[i];
				}
			}
		}
	}
};

/// Each active input bank to `out` is a path with no delay: in1 to out ... inK to out.
template <class Context> void declarePaths(Context& cx, std::uint32_t inputs) {
	forEachInput([&](std::size_t k, auto handle) {
		if (k < inputs) cx.declareLatency(handle, out, Latency{0, 0});
	});
}

struct Mix {
	static Members<spec> ports(const Checked& s) {
		const std::uint32_t inputs = s.get<inputsRow>();
		const std::uint32_t channels = s.get<channelsRow>();
		const auto bankOf = [&](std::uint32_t k) { return members(k < inputs ? channels : 0); };
		return {in1(bankOf(0)), in2(bankOf(1)), in3(bankOf(2)), in4(bankOf(3)),        in5(bankOf(4)),
		        in6(bankOf(5)), in7(bankOf(6)), in8(bankOf(7)), out(members(channels))};
	}

	/// Every active input to `out` is a path with no delay, so the code is no latency barrier: a sink behind it stamps
	/// with what lies upstream of each input, and a source before any input is told what lies downstream of `out`
	/// (docs/writing-a-node-type.md#latency).
	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		declarePaths(cx, s.get<inputsRow>());
		return cx.applied(MixCode{});
	}
	/// Called for a change of `inputs` or `channels`, its rows that are not live: a code for the new ports. A change
	/// version that declares any path replaces the plan, so a change of `inputs` declares every active input's path
	/// again; one of `channels` alone declares none and the configuration's paths stay. The live rows' slots stay with
	/// the configuration, so every ramp in flight goes on across the swap.
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
		if (old.get<inputsRow>() != now.get<inputsRow>()) declarePaths(cx, now.get<inputsRow>());
		return cx.applied(MixCode{});
	}
};

} // namespace ear::nodes::mix
