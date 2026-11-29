// LinkwitzRiley (ear/dsp/linkwitz_riley.hpp), read from the samples it plays: at each slope low plus high flat in
// magnitude within 0.01 dB from 20 Hz to 20 kHz and the allpass the Butterworth square makes, each output down 6 dB at
// the frequency and on its Butterworth-squared magnitude elsewhere, LR2's high negated (low − high of its high-pass
// would notch), a reset to rest, and none of it allocating as it plays.
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include "allocation_count.hpp"
#include "catch2/catch.hpp"
#include "ear/core/latency.hpp"
#include "ear/core/sample_rate.hpp"
#include "ear/dsp/linkwitz_riley.hpp"

namespace {
using ear::dsp::LinkwitzRiley;
using ear::dsp::Slope;
using ear::dsp::Split;
using Complex = std::complex<double>;

constexpr double rate = 48000.0;
constexpr ear::FrameClock at48k{ear::SampleRate::fixed<48000>()};
constexpr double pi = std::numbers::pi;
constexpr std::size_t irFrames = std::size_t{1} << 16;

/// The Butterworth order squared at each slope.
int order(Slope slope) { return slope == Slope::lr2 ? 1 : (slope == Slope::lr4 ? 2 : 4); }
const char* name(Slope slope) { return slope == Slope::lr2 ? "lr2" : (slope == Slope::lr4 ? "lr4" : "lr8"); }

/// The analog Butterworth polynomial of order n at s (in s over the frequency), from its poles.
Complex butterworth(int n, Complex s) {
	Complex b = 1.0;
	for (int k = 0; k < n; ++k) b *= s - std::polar(1.0, pi * (2.0 * k + n + 1.0) / (2.0 * n));
	return b;
}

/// The digital frequency at `hz` of a split at `fc`, prewarped: s = j·tan(π·f/fs) / tan(π·fc/fs).
Complex at(double fc, double hz) { return {0.0, std::tan(pi * hz / rate) / std::tan(pi * fc / rate)}; }

struct Responses {
	std::vector<float> low, high;
};

Responses impulse(Slope slope, double fc) {
	const auto c = ear::dsp::linkwitzRiley(slope, at48k.cyclesPerFrame(fc));
	LinkwitzRiley split;
	Responses r{std::vector<float>(irFrames), std::vector<float>(irFrames)};
	for (std::size_t i = 0; i < irFrames; ++i) {
		const Split s = split.process(c, i == 0 ? 1.0F : 0.0F);
		r.low[i] = s.low;
		r.high[i] = s.high;
	}
	return r;
}

/// The response at `hz` of `a` plus `sign` times `b`, impulse responses: their discrete-time Fourier transform.
Complex measured(const std::vector<float>& a, const std::vector<float>& b, double sign, double hz) {
	const double w = 2.0 * pi * hz / rate;
	Complex sum = 0.0;
	for (std::size_t n = 0; n < a.size(); ++n)
		sum += (static_cast<double>(a[n]) + sign * static_cast<double>(b[n])) * std::polar(1.0, -w * n);
	return sum;
}
Complex measured(const std::vector<float>& a, double hz) { return measured(a, a, 0.0, hz); }

double db(Complex h) { return 20.0 * std::log10(std::abs(h)); }

} // namespace

TEST_CASE("At every slope low plus high is flat within 0.01 dB from 20 Hz to 20 kHz, the Butterworth square's allpass",
          "[dsp][crossover]") {
	for (const Slope slope : {Slope::lr2, Slope::lr4, Slope::lr8}) {
		for (const double fc : {80.0, 1000.0, 5000.0}) {
			INFO(name(slope) << " at " << fc << " Hz");
			const Responses r = impulse(slope, fc);
			const int n = order(slope);
			for (std::size_t i = 0; i <= 48; ++i) {
				const double hz = 20.0 * std::pow(1000.0, static_cast<double>(i) / 48.0);
				INFO("read at " << hz << " Hz");
				const Complex sum = measured(r.low, r.high, 1.0, hz);
				REQUIRE(std::abs(db(sum)) <= 0.01);
				// What the sum is: B(−s) / B(s) for LR4 and LR8, and (1 − s) / (1 + s), low − high of a first-order
				// Butterworth squared, for LR2.
				const Complex s = at(fc, hz);
				const Complex want = n == 1 ? (1.0 - s) / (1.0 + s) : butterworth(n, -s) / butterworth(n, s);
				REQUIRE(std::abs(sum / want - 1.0) <= 0.00115);
			}
		}
	}
}

TEST_CASE("Each output is down 6 dB at the frequency, and on its Butterworth-squared magnitude elsewhere",
          "[dsp][crossover]") {
	for (const Slope slope : {Slope::lr2, Slope::lr4, Slope::lr8}) {
		for (const double fc : {80.0, 2500.0}) {
			INFO(name(slope) << " at " << fc << " Hz");
			const Responses r = impulse(slope, fc);
			const int n = order(slope);
			CHECK(db(measured(r.low, fc)) == Approx(-6.0206).margin(0.01));
			CHECK(db(measured(r.high, fc)) == Approx(-6.0206).margin(0.01));
			for (const double hz : {fc / 4.0, fc / 2.0, 2.0 * fc, 4.0 * fc}) { // 12, 24 or 48 dB an octave beyond fc
				INFO("read at " << hz << " Hz");
				const double w2n = std::pow(std::abs(at(fc, hz)), 2.0 * n); // |B(jw)|² = 1 + w^2n
				CHECK(db(measured(r.low, hz)) == Approx(20.0 * std::log10(1.0 / (1.0 + w2n))).margin(0.01));
				CHECK(db(measured(r.high, hz)) == Approx(20.0 * std::log10(w2n / (1.0 + w2n))).margin(0.01));
			}
		}
	}
}

TEST_CASE("At LR2 the high output is the high-pass negated: low minus it would notch at the frequency",
          "[dsp][crossover]") {
	const Responses r = impulse(Slope::lr2, 1000.0);
	const Complex s = at(1000.0, 1000.0);
	// The high output is −s² / (1 + s)², so the in-phase sum of the two filters, low − high here, has its null at fc.
	CHECK(std::abs(measured(r.high, 1000.0) / (-(s * s) / ((1.0 + s) * (1.0 + s))) - 1.0) <= 0.00115);
	CHECK(std::abs(measured(r.low, r.high, -1.0, 1000.0)) < 1e-5);
	// LR4 and LR8 are in phase: low − high is what notches there instead of low + high.
	for (const Slope slope : {Slope::lr4, Slope::lr8}) {
		INFO(name(slope));
		const Responses inPhase = impulse(slope, 1000.0);
		CHECK(std::abs(measured(inPhase.low, inPhase.high, 1.0, 1000.0)) == Approx(1.0).margin(1e-3));
		CHECK(std::abs(measured(inPhase.low, inPhase.high, -1.0, 1000.0)) < 1e-5);
	}
}

TEST_CASE("A split reset plays what a new one plays, and it allocates nothing as it plays and retunes",
          "[dsp][crossover]") {
	std::vector<float> in(4096);
	std::uint32_t state = 12345;
	for (float& sample : in) {
		state = state * 1664525U + 1013904223U;
		sample = static_cast<float>(state >> 8) / static_cast<float>(1U << 23) - 1.0F;
	}
	for (const Slope slope : {Slope::lr2, Slope::lr4, Slope::lr8}) {
		INFO(name(slope));
		LinkwitzRiley played;
		const std::uint64_t allocated = ear::testing::countedAllocations();
		ear::testing::countAllocationsOnThisThread(true);
		for (std::size_t at = 0; at < in.size(); at += 32) {
			const auto c = ear::dsp::linkwitzRiley(slope, at48k.cyclesPerFrame(80.0 + static_cast<double>(at)));
			for (std::size_t i = at; i < at + 32; ++i) played.process(c, in[i]);
		}
		played.reset();
		ear::testing::countAllocationsOnThisThread(false);
		CHECK(ear::testing::countedAllocations() == allocated);

		LinkwitzRiley fresh;
		const auto c = ear::dsp::linkwitzRiley(slope, at48k.cyclesPerFrame(300.0));
		for (const float x : in) {
			const Split a = played.process(c, x);
			const Split b = fresh.process(c, x);
			REQUIRE(a.low == b.low);
			REQUIRE(a.high == b.high);
		}
	}
}
