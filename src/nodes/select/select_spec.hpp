// The "select" node type's spec and class (docs/node-types.md#select; docs/writing-a-node-type.md#the-class): a source
// selector of up to 8 inputs of `channels` channels each into one output bank, crossfading at equal power from what
// plays to the input chosen, every adjustment live but the two counts, which reshape the node in place. Private to the
// type, shared by select.cpp and its tests, which run it through ear::testing::TypeHarness<spec, Select> by the same
// handles. In the type's own named namespace, never an unnamed one (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>

#include "ear/core/latency.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/dsp/equal_power_fade.hpp"

namespace ear::nodes::select {

inline constexpr std::uint32_t maxInputs = 8;

/// What `input` names: no input, or a bank. Declared in the order of the names, so an enumerator's value is its name's
/// index, which is also `playing`'s.
enum class Input : std::uint8_t { none, in1, in2, in3, in4, in5, in6, in7, in8 };

inline constexpr auto inputsRow =
	setting::defaulted("inputs", setting::number(2, maxInputs, "inputs"), 2u).shapesPorts().inPlace();
inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, 64, "channels"), 2u).shapesPorts().inPlace();
inline constexpr auto inputRow = setting::defaulted("input",
                                                    setting::choice<Input>({{"none", Input::none},
                                                                            {"in1", Input::in1},
                                                                            {"in2", Input::in2},
                                                                            {"in3", Input::in3},
                                                                            {"in4", Input::in4},
                                                                            {"in5", Input::in5},
                                                                            {"in6", Input::in6},
                                                                            {"in7", Input::in7},
                                                                            {"in8", Input::in8}}),
                                                    Input::in1)
                                     .live(setting::step)
                                     .help("the input to play; one above inputs plays as none");
inline constexpr auto fadeRow = setting::defaulted("fadeMs", setting::number(0, 2000, "ms"), 50u)
                                    .live(setting::step)
                                    .help("the next crossfade's length; 0 cuts");

inline constexpr std::string_view playingNames[] = {"none", "in1", "in2", "in3", "in4", "in5", "in6", "in7", "in8"};
inline constexpr auto playing = status::choice<"playing">(writer::rt, playingNames)
                                    .display(Display::box)
                                    .help("the input the latest step fades to");

// A spec's banks are fixed at compile time, so all 8 inputs are declared and those beyond `inputs` have no members
// (docs/node-types.md#select): one bank per input keeps a route readable (`zone:in2.1`).
inline constexpr auto in1 = bank::input<"in1">;
inline constexpr auto in2 = bank::input<"in2">;
inline constexpr auto in3 = bank::input<"in3">;
inline constexpr auto in4 = bank::input<"in4">;
inline constexpr auto in5 = bank::input<"in5">;
inline constexpr auto in6 = bank::input<"in6">;
inline constexpr auto in7 = bank::input<"in7">;
inline constexpr auto in8 = bank::input<"in8">;
inline constexpr auto out = bank::output<"out">;

inline constexpr TypeSpec spec{.settings = SettingsTable<inputsRow, channelsRow, inputRow, fadeRow>{"select"},
                               .banks = Banks<in1, in2, in3, in4, in5, in6, in7, in8, out>{},
                               .status = StatusTable<playing>{}};
using Checked = CheckedOf<spec>;

/// Calls fn(k, handle) for each input bank, k from 0, in order.
template <class Fn> constexpr void forEachInput(Fn&& fn) {
	[&]<std::size_t... K>(std::index_sequence<K...>) {
		constexpr auto handles = std::tuple{in1, in2, in3, in4, in5, in6, in7, in8};
		(fn(K, std::get<K>(handles)), ...);
	}(std::make_index_sequence<maxInputs>{});
}

using Weights = dsp::EqualPowerFade<maxInputs>;

/// The weights, kept by the instance and viewed by each code, so a code a reshape swaps in carries a fade on sample for
/// sample (docs/writing-a-node-type.md#state-across-a-change-and-a-start). A start brings it to rest: its first block
/// settles on the input chosen then, with no fade from what played before the stop (the start's own fade-in is the
/// framework's).
struct Fade {
	Weights weights;
	bool atRest = true;
	void reset() noexcept { atRest = true; }
};

/// `input` as the code plays it: a bank from 0, or silence for `none` and for an input beyond `inputs`.
constexpr std::size_t targetOf(Input chosen, std::uint32_t inputs) noexcept {
	const auto index = static_cast<std::size_t>(chosen);
	return index == 0 || index > inputs ? Weights::silence : index - 1;
}

/// `fadeMs` in frames at the graph rate, rounded to the nearest.
constexpr std::uint32_t fadeFrames(std::uint32_t ms, const FrameClock& clock) noexcept {
	return static_cast<std::uint32_t>(clock.framesNearest(std::chrono::milliseconds{ms}));
}

class SelectCode {
public:
	/// Frames whose weights are worked out at once while a fade runs: 8 inputs of 64 floats on the stack.
	static constexpr std::uint32_t piece = 64;

	SelectCode(dsp::ChannelStates<Fade>::View view, std::uint32_t inputs, FrameClock clock) noexcept
		: view_(std::move(view)), inputs_(inputs), clock_(clock) {}

	void prepare(const AudioFormat&) noexcept { view_.prepare(); }
	void release() noexcept { view_.release(); }

	void process(Io<spec> io, const GraphCycle&) noexcept {
		const std::array<std::span<const std::span<const float>>, maxInputs> ins{io[in1], io[in2], io[in3], io[in4],
		                                                                         io[in5], io[in6], io[in7], io[in8]};
		const auto outs = io[out];
		Fade& fade = view_[0];

		// The target is compared with the weights' own each block rather than read from the step's edge, so a step a
		// code swapped in mid-fade turns around from where the weights are, never from Stepped's before
		// (docs/writing-a-node-type.md#state-across-a-change-and-a-start); and a reshape that makes the chosen input
		// active, or takes it away, fades to it or to silence like a step.
		const std::size_t target = targetOf(io.param<inputRow>().value(), inputs_);
		if (fade.atRest) {
			fade.weights = Weights(target);
			fade.atRest = false;
		} else if (target != fade.weights.target()) {
			// fadeMs 0 sets the weights at once: the fade computes no rate, so nothing divides by it.
			fade.weights.retarget(target, fadeFrames(io.param<fadeRow>().value(), clock_));
		}
		io.set<playing>(Choice{target == Weights::silence ? 0 : target + 1});

		// weights[k * piece + i]: input k's weight on frame begin + i. A fade's frame i is its (i + 1)th step, so a fade
		// of N frames from a step lands on its target on the step block's frame N - 1, as a ramp does
		// (docs/writing-a-node-type.md#live-rows).
		std::array<float, maxInputs * piece> weights{};
		for (std::uint32_t begin = 0; begin < io.frames(); begin += piece) {
			const std::uint32_t frames = std::min(piece, io.frames() - begin);
			const bool steady = !fade.weights.fading();
			if (steady)
				for (std::size_t k = 0; k < maxInputs; ++k)
					std::fill_n(weights.data() + k * piece, frames, fade.weights.weight(k));
			else
				for (std::uint32_t i = 0; i < frames; ++i) {
					fade.weights.advance();
					for (std::size_t k = 0; k < maxInputs; ++k) weights[k * piece + i] = fade.weights.weight(k);
				}
			for (std::size_t c = 0; c < outs.size(); ++c) {
				float* const sink = outs[c].data() + begin;
				std::fill_n(sink, frames, 0.0F);
				for (std::size_t k = 0; k < maxInputs; ++k) {
					if (c >= ins[k].size()) continue;
					const float* const weight = weights.data() + k * piece;
					if (steady && weight[0] == 0.0F) continue;
					const float* const source = ins[k][c].data() + begin;
					for (std::uint32_t i = 0; i < frames; ++i) sink[i] += source[i] * weight[i];
				}
			}
		}
	}

private:
	dsp::ChannelStates<Fade>::View view_;
	std::uint32_t inputs_;
	FrameClock clock_;
};

/// Each active input bank to `out` is a path with no delay: in1 to out ... inK to out.
template <class Context> void declarePaths(Context& cx, std::uint32_t inputs) {
	forEachInput([&](std::size_t k, auto handle) {
		if (k < inputs) cx.declareLatency(handle, out, Latency{0, 0});
	});
}

struct Select {
	/// One block, what every channel shares: the weights are the inputs', not a channel's.
	dsp::ChannelStates<Fade> fades;

	static Members<spec> ports(const Checked& s) {
		const std::uint32_t inputs = s.get<inputsRow>();
		const std::uint32_t channels = s.get<channelsRow>();
		const auto bankOf = [&](std::uint32_t k) { return members(k < inputs ? channels : 0); };
		return {in1(bankOf(0)), in2(bankOf(1)), in3(bankOf(2)), in4(bankOf(3)),        in5(bankOf(4)),
		        in6(bankOf(5)), in7(bankOf(6)), in8(bankOf(7)), out(members(channels))};
	}

	/// Every active input to `out` is a path with no delay, so the code is no latency barrier
	/// (docs/writing-a-node-type.md#latency).
	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		declarePaths(cx, s.get<inputsRow>());
		return cx.applied(SelectCode(fades.create(1, [](std::size_t) { return Fade{}; }), s.get<inputsRow>(),
		                             FrameClock(cx.format().rate)));
	}
	/// Called for a change of `inputs` or `channels`, its rows that are not live: a code for the new ports, viewing the
	/// same weights, so a fade in flight carries on across the swap. A change of `inputs` declares every active input's
	/// path again (a change version that declares any path replaces the plan); one of `channels` alone declares none.
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
		if (old.get<inputsRow>() != now.get<inputsRow>()) declarePaths(cx, now.get<inputsRow>());
		return cx.applied(SelectCode(fades.change(1, 1, [](std::size_t) { return Fade{}; }), now.get<inputsRow>(),
		                             FrameClock(cx.format().rate)));
	}
};

} // namespace ear::nodes::select
