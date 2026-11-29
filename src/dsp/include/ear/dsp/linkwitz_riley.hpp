// A Linkwitz-Riley split into a low and a high output, of 12, 24 or 48 dB per octave, as cascaded Butterworth sections
// of ear/dsp/svf.hpp (docs/writing-a-node-type.md#filters): what a crossover keeps per channel in its instance. Its
// coefficients are shared by every channel and may change every piece, both outputs' together. Every call is
// realtime-safe: no allocation, no lock, noexcept.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "ear/dsp/svf.hpp"

namespace ear::dsp {

/// LR2, LR4 and LR8: a first-, second- and fourth-order Butterworth squared.
enum class Slope : std::uint8_t { lr2, lr4, lr8 };

/// One tuning of a split: the sections of each output, in series.
struct LinkwitzRileyCoefficients {
	Slope slope = Slope::lr4;
	std::array<SvfCoefficients, 4> low{}; // lr4: two sections, lr8: four
	std::array<SvfCoefficients, 4> high{};
	std::array<OnePoleCoefficients, 2> lowFirst{}; // lr2's two first-order sections
	std::array<OnePoleCoefficients, 2> highFirst{};
	std::size_t sections = 2;
};

/// The split at `cycles` (frequency over the graph's rate, clamped as svfCoefficients clamps).
LinkwitzRileyCoefficients linkwitzRiley(Slope slope, double cycles) noexcept;

/// One sample's two outputs.
struct Split {
	float low = 0.0F;
	float high = 0.0F;
};

/// One channel's split. Low plus high is an allpass, flat in magnitude at every frequency, at every slope: at LR2 the
/// high output is the high-pass negated, since only low − high of a first-order Butterworth squared is allpass (its
/// in-phase sum notches at the frequency); LR4's and LR8's are in phase. Each output is down 6 dB at the frequency.
class LinkwitzRiley {
public:
	Split process(const LinkwitzRileyCoefficients& c, float x) noexcept {
		if (c.slope == Slope::lr2) {
			const std::span<const OnePoleCoefficients> lowFirst(c.lowFirst), highFirst(c.highFirst);
			return {lowFirst_.process(lowFirst, x), -highFirst_.process(highFirst, x)};
		}
		const std::span<const SvfCoefficients> low(c.low.data(), c.sections), high(c.high.data(), c.sections);
		return {low_.process(low, x), high_.process(high, x)};
	}
	/// To rest: every section's state 0.
	void reset() noexcept {
		low_.reset();
		high_.reset();
		lowFirst_.reset();
		highFirst_.reset();
	}

private:
	Cascade<Svf, 4> low_, high_;
	Cascade<OnePole, 2> lowFirst_, highFirst_;
};

} // namespace ear::dsp
