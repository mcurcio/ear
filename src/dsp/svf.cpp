// The coefficients of Svf, OnePole (ear/dsp/svf.hpp) and LinkwitzRiley (ear/dsp/linkwitz_riley.hpp): Simper's linear trapezoidal state-variable filter, whose
// mixes of the core's outputs give each of the RBJ cookbook's responses exactly (docs/writing-a-node-type.md#filters).
#include "ear/dsp/svf.hpp"

#include "ear/dsp/linkwitz_riley.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ear::dsp {

namespace {
/// tan(π × cycles), the prewarped frequency of the bilinear transform, clamped below half the rate.
double prewarped(double cycles) noexcept {
	return std::tan(std::numbers::pi * std::clamp(cycles, minCycles, maxCycles));
}
} // namespace

SvfCoefficients svfCoefficients(Response response, double cycles, double q, double gainDb) noexcept {
	double g = prewarped(cycles);
	double k = 1.0 / std::max(q, minQ); // the damping: s² + k·s + 1 is the denominator, in s over the frequency
	const double a = std::exp2(gainDb * (std::numbers::ln10 / std::numbers::ln2 / 40.0)); // the cookbook's A
	SvfCoefficients c;
	switch (response) {
	case Response::peak: // (s² + s·kA² + 1) / (s² + s·k + 1), k = 1 / (Q·A)
		k /= a;
		c.m0 = 1.0;
		c.m1 = k * (a * a - 1.0);
		c.m2 = 0.0;
		break;
	case Response::lowShelf: // the frequency over √A, so A at DC, 1 above, and √A at the frequency
		g /= std::sqrt(a);
		c.m0 = 1.0;
		c.m1 = k * (a - 1.0);
		c.m2 = a * a - 1.0;
		break;
	case Response::highShelf:
		g *= std::sqrt(a);
		c.m0 = a * a;
		c.m1 = k * (1.0 - a) * a;
		c.m2 = 1.0 - a * a;
		break;
	case Response::lowPass: // 1 / D
		c.m0 = 0.0;
		c.m1 = 0.0;
		c.m2 = 1.0;
		break;
	case Response::highPass: // s² / D
		c.m0 = 1.0;
		c.m1 = -k;
		c.m2 = -1.0;
		break;
	case Response::notch: // (s² + 1) / D
		c.m0 = 1.0;
		c.m1 = -k;
		c.m2 = 0.0;
		break;
	case Response::bandPass: // k·s / D: 0 dB at the frequency
		c.m0 = 0.0;
		c.m1 = k;
		c.m2 = 0.0;
		break;
	case Response::allPass: // (s² − k·s + 1) / D
		c.m0 = 1.0;
		c.m1 = -2.0 * k;
		c.m2 = 0.0;
		break;
	}
	c.a1 = 1.0 / (1.0 + g * (g + k));
	c.a2 = g * c.a1;
	c.a3 = g * c.a2;
	return c;
}

OnePoleCoefficients onePoleCoefficients(bool highPass, double cycles) noexcept {
	const double g = prewarped(cycles);
	return {.gain = g / (1.0 + g), .low = highPass ? 0.0 : 1.0, .high = highPass ? 1.0 : 0.0};
}

LinkwitzRileyCoefficients linkwitzRiley(Slope slope, double cycles) noexcept {
	LinkwitzRileyCoefficients c{.slope = slope};
	switch (slope) {
	case Slope::lr2:
		c.lowFirst.fill(onePoleCoefficients(false, cycles));
		c.highFirst.fill(onePoleCoefficients(true, cycles));
		c.sections = 0;
		break;
	case Slope::lr4: // Butterworth 2 (Q 1/√2), squared
		c.low[0] = c.low[1] = svfCoefficients(Response::lowPass, cycles, std::numbers::sqrt2 / 2.0);
		c.high[0] = c.high[1] = svfCoefficients(Response::highPass, cycles, std::numbers::sqrt2 / 2.0);
		c.sections = 2;
		break;
	case Slope::lr8: { // Butterworth 4 (Q 1/(2·cos(π/8)) and 1/(2·cos(3π/8))), squared
		const double q1 = 0.5 / std::cos(std::numbers::pi / 8.0);
		const double q2 = 0.5 / std::cos(3.0 * std::numbers::pi / 8.0);
		c.low[0] = c.low[2] = svfCoefficients(Response::lowPass, cycles, q1);
		c.low[1] = c.low[3] = svfCoefficients(Response::lowPass, cycles, q2);
		c.high[0] = c.high[2] = svfCoefficients(Response::highPass, cycles, q1);
		c.high[1] = c.high[3] = svfCoefficients(Response::highPass, cycles, q2);
		c.sections = 4;
		break;
	}
	}
	return c;
}

} // namespace ear::dsp
