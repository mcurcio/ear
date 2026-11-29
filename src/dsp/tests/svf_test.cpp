// Svf, OnePole and Cascade (ear/dsp/svf.hpp), read from the samples they play: each of the eight responses' magnitude
// and phase at its frequency and at others, from the impulse response, against the cookbook's analog transfer
// function through the prewarped bilinear transform, within 0.01 dB; a band retuned every 32 frames while a sine
// plays never going above its steady response nor stepping faster than it allows (no burst); a core's state read,
// seeded into another and reset; the same output at block sizes 1, 7, 256 and 1000; none of it allocating as it plays.
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <string>
#include <vector>

#include "allocation_count.hpp"
#include "catch2/catch.hpp"
#include "ear/core/latency.hpp"
#include "ear/core/sample_rate.hpp"
#include "ear/dsp/svf.hpp"

namespace {
using ear::dsp::Cascade;
using ear::dsp::OnePole;
using ear::dsp::Response;
using ear::dsp::Svf;
using ear::dsp::SvfCoefficients;
using Complex = std::complex<double>;

constexpr double rate = 48000.0;
constexpr ear::FrameClock at48k{ear::SampleRate::fixed<48000>()};
constexpr double pi = std::numbers::pi;

const char* name(Response r) {
	switch (r) {
	case Response::peak:
		return "peak";
	case Response::lowShelf:
		return "lowShelf";
	case Response::highShelf:
		return "highShelf";
	case Response::lowPass:
		return "lowPass";
	case Response::highPass:
		return "highPass";
	case Response::notch:
		return "notch";
	case Response::bandPass:
		return "bandPass";
	case Response::allPass:
		return "allPass";
	}
	return "?";
}

/// The cookbook's analog prototype at `s` (in s over the band's frequency), written from its formulas, not from the
/// filter's mixes.
Complex cookbook(Response r, Complex s, double q, double gainDb) {
	const double a = std::pow(10.0, gainDb / 40.0);
	const double sa = std::sqrt(a);
	const Complex d = s * s + s / q + 1.0;
	switch (r) {
	case Response::lowPass:
		return 1.0 / d;
	case Response::highPass:
		return s * s / d;
	case Response::bandPass:
		return (s / q) / d;
	case Response::notch:
		return (s * s + 1.0) / d;
	case Response::allPass:
		return (s * s - s / q + 1.0) / d;
	case Response::peak:
		return (s * s + s * (a / q) + 1.0) / (s * s + s / (a * q) + 1.0);
	case Response::lowShelf:
		return a * (s * s + (sa / q) * s + a) / (a * s * s + (sa / q) * s + 1.0);
	case Response::highShelf:
		return a * (a * s * s + (sa / q) * s + 1.0) / (s * s + (sa / q) * s + a);
	}
	return 0.0;
}

/// The digital response at `hz` of a band at `f0`: the prototype at s = j·tan(π·f/fs) / tan(π·f0/fs).
Complex analytic(Response r, double f0, double q, double gainDb, double hz) {
	return cookbook(r, Complex(0.0, std::tan(pi * hz / rate) / std::tan(pi * f0 / rate)), q, gainDb);
}

/// The first `frames` samples a filter plays for a unit impulse.
template <class Play> std::vector<float> impulseResponse(std::size_t frames, Play play) {
	std::vector<float> out(frames);
	for (std::size_t i = 0; i < frames; ++i) out[i] = play(i == 0 ? 1.0F : 0.0F);
	return out;
}

/// The response at `hz` read from an impulse response: its discrete-time Fourier transform there.
Complex measured(const std::vector<float>& ir, double hz) {
	const double w = 2.0 * pi * hz / rate;
	Complex sum = 0.0;
	for (std::size_t n = 0; n < ir.size(); ++n) sum += static_cast<double>(ir[n]) * std::polar(1.0, -w * n);
	return sum;
}

double db(Complex h) { return 20.0 * std::log10(std::abs(h)); }

/// Within 0.01 dB and as close in phase (a relative error of 0.00115, what 0.01 dB is) where the response is above
/// -60 dB; within 1e-5 of it below, where a dB is no measure (a notch's null).
void requireMatches(Complex got, Complex want) {
	if (std::abs(want) >= 1e-3) {
		REQUIRE(std::abs(db(got) - db(want)) <= 0.01);
		REQUIRE(std::abs(got / want - 1.0) <= 0.00115);
	} else {
		REQUIRE(std::abs(got - want) <= 1e-5);
	}
}

std::vector<float> noise(std::size_t frames) {
	std::vector<float> samples(frames);
	std::uint32_t state = 12345;
	for (float& sample : samples) {
		state = state * 1664525U + 1013904223U;
		sample = static_cast<float>(state >> 8) / static_cast<float>(1U << 23) - 1.0F;
	}
	return samples;
}

constexpr std::size_t irFrames = std::size_t{1} << 16;

} // namespace

TEST_CASE("Each response's magnitude and phase are the cookbook's within 0.01 dB, at its frequency and others",
          "[dsp][svf]") {
	const std::vector<Response> responses{Response::peak,     Response::lowShelf, Response::highShelf,
	                                      Response::lowPass,  Response::highPass, Response::notch,
	                                      Response::bandPass, Response::allPass};
	for (const Response r : responses) {
		for (const double f0 : {50.0, 1000.0, 12000.0}) {
			for (const double q : {0.707, 3.0}) {
				for (const double gainDb : {9.0, -15.0}) {
					const SvfCoefficients c = ear::dsp::svfCoefficients(r, at48k.cyclesPerFrame(f0), q, gainDb);
					Svf svf;
					const std::vector<float> ir = impulseResponse(irFrames, [&](float x) { return svf.process(c, x); });
					// It has rung out: what is left beyond the response read is below what the check could see.
					float tail = 0.0F;
					for (std::size_t n = irFrames - 1000; n < irFrames; ++n) tail = std::max(tail, std::abs(ir[n]));
					INFO(name(r) << " at " << f0 << " Hz, Q " << q << ", " << gainDb << " dB");
					REQUIRE(tail < 1e-9F);
					for (const double hz : {f0, f0 / 3.0, std::min(3.0 * f0, 23000.0), 20.0, 20000.0}) {
						INFO("read at " << hz << " Hz");
						requireMatches(measured(ir, hz), analytic(r, f0, q, gainDb, hz));
					}
				}
			}
		}
	}
}

TEST_CASE("The responses at their frequency: a peak and the shelves' gain, the pass bands' -3 dB, a notch's null",
          "[dsp][svf]") {
	const auto at = [](Response r, double q, double gainDb, double hz) {
		const SvfCoefficients c = ear::dsp::svfCoefficients(r, at48k.cyclesPerFrame(1000.0), q, gainDb);
		Svf svf;
		return measured(impulseResponse(irFrames, [&](float x) { return svf.process(c, x); }), hz);
	};
	CHECK(db(at(Response::peak, 2.0, 6.0, 1000.0)) == Approx(6.0).margin(0.01));
	CHECK(db(at(Response::peak, 2.0, -6.0, 1000.0)) == Approx(-6.0).margin(0.01));
	CHECK(db(at(Response::lowShelf, 0.707, 6.0, 1000.0)) == Approx(3.0).margin(0.01)); // half the gain at f0
	CHECK(db(at(Response::lowShelf, 0.707, 6.0, 20.0)) == Approx(6.0).margin(0.01));
	CHECK(db(at(Response::highShelf, 0.707, 6.0, 20000.0)) == Approx(6.0).margin(0.05));
	CHECK(db(at(Response::lowPass, 0.707, 0.0, 1000.0)) == Approx(-3.0103).margin(0.01));
	CHECK(db(at(Response::highPass, 0.707, 0.0, 1000.0)) == Approx(-3.0103).margin(0.01));
	CHECK(db(at(Response::bandPass, 5.0, 0.0, 1000.0)) == Approx(0.0).margin(0.01)); // the constant 0 dB peak form
	CHECK(std::abs(at(Response::notch, 2.0, 0.0, 1000.0)) < 1e-5);
	CHECK(db(at(Response::allPass, 2.0, 0.0, 300.0)) == Approx(0.0).margin(0.01));
	CHECK(std::abs(std::arg(at(Response::allPass, 2.0, 0.0, 1000.0))) == Approx(pi).margin(1e-3)); // 180° at f0
}

TEST_CASE("A frequency at or above half the rate is tuned just below it, and none is unstable", "[dsp][svf]") {
	for (const double hz : {24000.0, 30000.0, 1e9, 0.0, -5.0}) {
		INFO(hz << " Hz");
		for (const Response r : {Response::peak, Response::lowPass, Response::highShelf}) {
			const SvfCoefficients c = ear::dsp::svfCoefficients(r, at48k.cyclesPerFrame(hz), 0.0, 12.0);
			Svf svf;
			float most = 0.0F;
			for (const float x : noise(48000)) {
				const float y = svf.process(c, x);
				REQUIRE(std::isfinite(y));
				most = std::max(most, std::abs(y));
			}
			CHECK(most < 1000.0F);
		}
	}
	CHECK(at48k.cyclesPerFrame(24000.0) > ear::dsp::maxCycles);
	CHECK(at48k.cyclesPerFrame(23900.0) < ear::dsp::maxCycles);
}

namespace {

/// A sine of 0.5 at `hz` through a band of `r` retuned every 32 frames by `tune(piece)`, after a second at the first
/// tuning for the sine's own onset to ring out (at least a second): each sample is held to the largest steady response
/// the band has had (the most of |H| at `hz` over every tuning so far) with `spareDb` to spare, above a floor 80 dB under the
/// sine, where a dB is no measure of a burst.
template <class Tune> void requireNoBurst(Response r, double hz, std::size_t pieces, Tune tune, double spareDb = 1.0) {
	constexpr std::size_t piece = 32;
	const double spare = std::pow(10.0, spareDb / 20.0);
	const double floor = 0.5e-4;
	const auto sine = [&](std::size_t n) {
		return static_cast<float>(0.5 * std::sin(2.0 * pi * hz * static_cast<double>(n) / rate));
	};
	Svf svf;
	std::size_t n = 0;
	{
		// Long enough for the slowest band's own ringing (Q / (π·f0) seconds a time constant) to fall 30 of them.
		const auto [f0, q, gainDb] = tune(0);
		const double slowest = q * std::max(1.0, std::pow(10.0, std::abs(gainDb) / 40.0)) / (pi * f0);
		const auto settle = std::max<std::size_t>(48000, static_cast<std::size_t>(30.0 * slowest * rate));
		const SvfCoefficients c = ear::dsp::svfCoefficients(r, at48k.cyclesPerFrame(f0), q, gainDb);
		for (; n < settle; ++n) svf.process(c, sine(n));
	}
	const std::size_t settled = n;
	double most = 0.0;
	for (std::size_t p = 0; p < pieces; ++p) {
		const auto [f0, q, gainDb] = tune(p);
		const SvfCoefficients c = ear::dsp::svfCoefficients(r, at48k.cyclesPerFrame(f0), q, gainDb);
		most = std::max(most, std::abs(analytic(r, f0, q, gainDb, hz)));
		for (std::size_t i = 0; i < piece; ++i, ++n) {
			const float y = svf.process(c, sine(n));
			if (std::abs(y) <= 0.5 * most * spare + floor) continue;
			INFO(name(r) << ": frame " << n - settled << " of the sweep, the band at " << f0 << " Hz, Q " << q << ", "
			             << gainDb << " dB");
			REQUIRE(std::abs(y) <= 0.5 * most * spare + floor);
		}
	}
}

struct Tuning {
	double f0;
	double q;
	double gainDb;
};

/// From `from` to `to` on the logarithm over `pieces`, piece `p`'s.
double logSweep(double from, double to, std::size_t p, std::size_t pieces) {
	return from * std::pow(to / from, static_cast<double>(p) / static_cast<double>(pieces - 1));
}

constexpr std::size_t secondOfPieces = 1500; // 32 frames each

} // namespace

TEST_CASE("A band swept from 20 Hz to 20 kHz and back within a second past a sine, retuned every 32 frames, never "
          "bursts",
          "[dsp][svf]") {
	const std::vector<Response> responses{Response::peak,     Response::lowShelf, Response::highShelf,
	                                      Response::lowPass,  Response::highPass, Response::notch,
	                                      Response::bandPass, Response::allPass};
	for (const Response r : responses) {
		for (const double q : {0.707, 4.0, 24.0}) {
			// A notch's and an all-pass's phase turn half a cycle and a whole one across a band 1/Q wide, so at Q 24 the
			// sweep past the sine is a transient of its own, as through any filter: held to 6 dB there, 1 dB elsewhere.
			const double spareDb = (r == Response::allPass || r == Response::notch) && q == 24.0 ? 6.0 : 1.0;
			INFO(name(r) << ", Q " << q);
			requireNoBurst(
				r, 1000.0, secondOfPieces,
				[&](std::size_t p) { return Tuning{logSweep(20.0, 20000.0, p, secondOfPieces), q, 12.0}; }, spareDb);
			requireNoBurst(
				r, 1000.0, secondOfPieces,
				[&](std::size_t p) { return Tuning{logSweep(20000.0, 20.0, p, secondOfPieces), q, 12.0}; }, spareDb);
		}
	}
}

TEST_CASE("A band's Q swept from 0.1 to 24 and back, and its gain from -24 to +24 dB and back, within a second at a "
          "sine's frequency never bursts",
          "[dsp][svf]") {
	// At its own frequency a peak's response is its gain, a band-pass's 0 dB and an all-pass's 180° whatever the Q.
	for (const Response r : {Response::peak, Response::bandPass, Response::lowShelf, Response::allPass}) {
		INFO(name(r));
		requireNoBurst(r, 1000.0, secondOfPieces,
		               [](std::size_t p) { return Tuning{1000.0, logSweep(0.1, 24.0, p, secondOfPieces), 6.0}; });
		requireNoBurst(r, 1000.0, secondOfPieces,
		               [](std::size_t p) { return Tuning{1000.0, logSweep(24.0, 0.1, p, secondOfPieces), 6.0}; });
	}
	for (const Response r : {Response::peak, Response::lowShelf, Response::highShelf}) {
		INFO(name(r));
		const auto gain = [](std::size_t p) {
			return -24.0 + 48.0 * static_cast<double>(p) / static_cast<double>(secondOfPieces - 1);
		};
		requireNoBurst(r, 1000.0, secondOfPieces, [&](std::size_t p) { return Tuning{1000.0, 2.0, gain(p)}; });
		requireNoBurst(r, 1000.0, secondOfPieces,
		               [&](std::size_t p) { return Tuning{1000.0, 2.0, gain(secondOfPieces - 1 - p)}; });
	}
}

TEST_CASE("Retuned at random every piece and every frame, a band never plays above the largest steady gain of its "
          "tunings, and rings out once its input stops",
          "[dsp][svf]") {
	// Any response, frequency (10 Hz to beyond half the rate), Q (0.1 to 24) and gain (-24 to +24 dB): noise of peak 1
	// in (two seconds retuned every piece, half a second every frame), held to the largest gain over 10 Hz to 24 kHz of
	// any tuning drawn, from the cookbook.
	const std::vector<float> in = noise(96000);
	for (const std::size_t piece : {32U, 1U}) {
		INFO("retuned every " << piece << " frames");
		std::uint32_t state = 7919;
		const auto uniform = [&] {
			state = state * 1664525U + 1013904223U;
			return static_cast<double>(state >> 8) / static_cast<double>(1U << 24);
		};
		struct Drawn {
			Response r;
			Tuning t;
		};
		std::vector<Drawn> drawn;
		double most = 0.0;
		const std::size_t frames = piece == 1 ? in.size() / 4 : in.size(); // half a second retuned every frame
		for (std::size_t at = 0; at < frames; at += piece) {
			const auto r = static_cast<Response>(std::min(7, static_cast<int>(uniform() * 8.0)));
			const Tuning t{10.0 * std::pow(3000.0, uniform()), 0.1 * std::pow(240.0, uniform()),
			               -24.0 + 48.0 * uniform()};
			drawn.push_back({r, t});
			const double tuned = std::min(t.f0, rate * ear::dsp::maxCycles);
			for (std::size_t i = 0; i <= 200; ++i) {
				const double hz = 10.0 * std::pow(2400.0, static_cast<double>(i) / 200.0);
				most = std::max(most, std::abs(analytic(r, tuned, t.q, t.gainDb, hz)));
			}
		}
		Svf svf;
		for (std::size_t p = 0; p < drawn.size(); ++p) {
			const auto& [r, t] = drawn[p];
			const SvfCoefficients c = ear::dsp::svfCoefficients(r, at48k.cyclesPerFrame(t.f0), t.q, t.gainDb);
			for (std::size_t i = p * piece; i < (p + 1) * piece; ++i) {
				const float y = svf.process(c, in[i]);
				if (std::isfinite(y) && std::abs(y) <= most) continue;
				INFO("frame " << i << ": " << name(r) << " at " << t.f0 << " Hz, Q " << t.q << ", " << t.gainDb
				              << " dB");
				REQUIRE(std::isfinite(y));
				REQUIRE(std::abs(y) <= most);
			}
		}
		const SvfCoefficients c = ear::dsp::svfCoefficients(Response::lowPass, at48k.cyclesPerFrame(1000.0), 0.707);
		for (std::size_t i = 0; i < 4800; ++i) svf.process(c, 0.0F);
		CHECK(std::abs(svf.process(c, 0.0F)) < 1e-9F);
	}
}

TEST_CASE("Every response is a mix of one core's state: a core seeded with another's plays on as if it had been",
          "[dsp][svf]") {
	const std::vector<float> in = noise(9600);
	const double cycles = at48k.cyclesPerFrame(700.0);
	const SvfCoefficients low = ear::dsp::svfCoefficients(Response::lowPass, cycles, 2.0);
	const SvfCoefficients band = ear::dsp::svfCoefficients(Response::bandPass, cycles, 2.0);
	Svf played; // a low-pass from the start
	Svf always; // a band-pass from the start
	for (std::size_t i = 0; i < 4800; ++i) {
		played.process(low, in[i]);
		always.process(band, in[i]);
	}
	REQUIRE(played.state() == always.state()); // the same frequency and damping: the same state

	// A band-pass core seeded from the low-pass at frame 4800 plays what the band-pass that ran all along plays,
	// sample for sample: a warm start, not a burst.
	Svf seeded;
	seeded.seed(played.state());
	for (std::size_t i = 4800; i < in.size(); ++i) {
		INFO("frame " << i);
		REQUIRE(seeded.process(band, in[i]) == always.process(band, in[i]));
	}

	// Reset is rest: it plays what a new core plays.
	seeded.reset();
	CHECK(seeded.state() == ear::dsp::SvfState{});
	Svf fresh;
	for (std::size_t i = 0; i < 1000; ++i) REQUIRE(seeded.process(band, in[i]) == fresh.process(band, in[i]));
}

TEST_CASE("A first-order section is 1/(1+s) and s/(1+s), and a cascade runs as many sections as it is given",
          "[dsp][svf]") {
	const double f0 = 500.0;
	const auto first = [&](bool highPass, double hz) {
		const auto c = ear::dsp::onePoleCoefficients(highPass, at48k.cyclesPerFrame(f0));
		OnePole pole;
		return measured(impulseResponse(irFrames, [&](float x) { return pole.process(c, x); }), hz);
	};
	for (const double hz : {f0, 50.0, 5000.0}) {
		INFO(hz << " Hz");
		const Complex s(0.0, std::tan(pi * hz / rate) / std::tan(pi * f0 / rate));
		requireMatches(first(false, hz), 1.0 / (1.0 + s));
		requireMatches(first(true, hz), s / (1.0 + s));
	}

	// Two Butterworth low-passes in a cascade of four: the response squared; none given, the input itself.
	const SvfCoefficients c = ear::dsp::svfCoefficients(Response::lowPass, at48k.cyclesPerFrame(f0), 0.5);
	const std::vector<SvfCoefficients> two{c, c};
	Cascade<Svf, 4> cascade;
	const std::vector<float> ir =
		impulseResponse(irFrames, [&](float x) { return cascade.process(std::span<const SvfCoefficients>(two), x); });
	for (const double hz : {f0, 100.0, 2000.0}) {
		const Complex one = analytic(Response::lowPass, f0, 0.5, 0.0, hz);
		requireMatches(measured(ir, hz), one * one);
	}
	cascade.reset();
	CHECK(cascade.process(std::span<const SvfCoefficients>(), 0.25F) == 0.25F);
}

TEST_CASE("A band plays the same at block sizes 1, 7, 256 and 1000, in place or not", "[dsp][svf]") {
	const std::vector<float> in = noise(10000);
	const SvfCoefficients c = ear::dsp::svfCoefficients(Response::peak, at48k.cyclesPerFrame(2000.0), 3.0, 8.0);
	Svf reference;
	std::vector<float> want(in.size());
	for (std::size_t i = 0; i < in.size(); ++i) want[i] = reference.process(c, in[i]);
	for (const std::size_t block : {1U, 7U, 256U, 1000U}) {
		INFO("block of " << block);
		Svf svf;
		std::vector<float> got = in; // in place
		for (std::size_t at = 0; at < got.size(); at += block) {
			const std::size_t size = std::min(block, got.size() - at);
			const std::span<float> piece = std::span(got).subspan(at, size);
			svf.process(c, piece, piece);
		}
		CHECK(got == want);
	}
}

TEST_CASE("A band and a cascade allocate nothing as they play and retune", "[dsp][svf]") {
	const std::vector<float> in = noise(4096);
	std::vector<float> out(in.size());
	Svf svf;
	Cascade<OnePole, 2> poles;
	const std::uint64_t allocated = ear::testing::countedAllocations();
	ear::testing::countAllocationsOnThisThread(true);
	for (std::size_t at = 0; at < in.size(); at += 32) {
		const double hz = 100.0 + static_cast<double>(at);
		const SvfCoefficients c = ear::dsp::svfCoefficients(Response::lowShelf, at48k.cyclesPerFrame(hz), 1.0, 3.0);
		svf.process(c, std::span(in).subspan(at, 32), std::span(out).subspan(at, 32));
		const std::array<ear::dsp::OnePoleCoefficients, 2> pc{ear::dsp::onePoleCoefficients(true, 0.01),
		                                                      ear::dsp::onePoleCoefficients(true, 0.01)};
		out[at] = poles.process(std::span<const ear::dsp::OnePoleCoefficients>(pc), out[at]);
	}
	svf.reset();
	poles.reset();
	ear::testing::countAllocationsOnThisThread(false);
	CHECK(ear::testing::countedAllocations() == allocated);
}
