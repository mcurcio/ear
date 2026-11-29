// GainComputer, PeakFollower and SlidingMin (ear/dsp/dynamics.hpp), read from what they give: the static curve at named
// levels and its slopes meeting at the knee's edges, a level through the computer and the follower settling on the
// curve, attack and release reaching 1 - 1/e of a step in their times, a follower's step bounded by its pole when its
// input steps, its times changed mid-way carrying its value on, and the sliding minimum equal to a brute-force scan
// at every window up to its length, read afresh each frame; none of it allocating as it plays.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

#include "allocation_count.hpp"
#include "catch2/catch.hpp"
#include "ear/core/sample_rate.hpp"
#include "ear/dsp/dynamics.hpp"
#include "ear/dsp/level.hpp"

namespace {
using ear::dsp::GainComputer;
using ear::dsp::PeakFollower;
using ear::dsp::PeakFollowerCoefficients;
using ear::dsp::SlidingMin;
using namespace std::chrono_literals;

constexpr ear::FrameClock at48k{ear::SampleRate::fixed<48000>()};
constexpr ear::FrameClock at44k1{ear::SampleRate::fixed<44100>()};

/// Uniform noise in [-1, 1), the same every run for one seed.
std::vector<float> noise(std::size_t frames, std::uint32_t state = 12345) {
	std::vector<float> samples(frames);
	for (float& sample : samples) {
		state = state * 1664525U + 1013904223U;
		sample = static_cast<float>(state >> 8) / static_cast<float>(1U << 23) - 1.0F;
	}
	return samples;
}

/// The least of the last `window` of `values[0..=i]`, `rest` standing for those before the first.
float scanMin(std::span<const float> values, std::size_t i, std::size_t window, float rest) {
	float least = std::numeric_limits<float>::infinity();
	for (std::size_t back = 0; back < window; ++back) least = std::min(least, i >= back ? values[i - back] : rest);
	return least;
}

} // namespace

TEST_CASE("The gain computer is 0 below the knee, the ratio's line above it and its quadratic within",
          "[dsp][dynamics]") {
	const GainComputer c{.thresholdDb = -20.0F, .ratio = 4.0F, .kneeDb = 6.0F};
	CHECK(c.reductionDb(-60.0F) == 0.0F);
	CHECK(c.reductionDb(-23.0F) == 0.0F);                        // the knee's lower edge
	CHECK(c.reductionDb(-20.0F) == Approx(0.5625).margin(1e-6)); // (3/4) × 3² / 12, at the threshold
	CHECK(c.reductionDb(-17.0F) == Approx(2.25).margin(1e-6));   // the knee's upper edge: 3 × 3/4
	CHECK(c.reductionDb(-10.0F) == Approx(7.5).margin(1e-6));
	CHECK(c.reductionDb(0.0F) == Approx(15.0).margin(1e-6));
	CHECK(c.reductionDb(6.0F) == Approx(19.5).margin(1e-6));
	// The output level, level - reduction, rises 1 dB per dB below the knee and 1/ratio above it.
	CHECK((-5.0F - c.reductionDb(-5.0F)) - (-10.0F - c.reductionDb(-10.0F)) == Approx(5.0 / 4.0).margin(1e-5));
	CHECK((-40.0F - c.reductionDb(-40.0F)) - (-45.0F - c.reductionDb(-45.0F)) == Approx(5.0).margin(1e-5));
}

TEST_CASE("The gain computer's curve and its slope are continuous across the knee's edges", "[dsp][dynamics]") {
	for (const float knee : {0.5F, 6.0F, 24.0F}) {
		for (const float ratio : {1.5F, 4.0F, 20.0F}) {
			const GainComputer c{.thresholdDb = -30.0F, .ratio = ratio, .kneeDb = knee};
			const double slope = 1.0 - 1.0 / ratio;
			for (const float edge : {-30.0F - knee / 2.0F, -30.0F + knee / 2.0F}) {
				const float h = 1e-3F;
				const double below = c.reductionDb(edge - h);
				const double above = c.reductionDb(edge + h);
				INFO("knee " << knee << ", ratio " << ratio << ", edge " << edge);
				CHECK(above - below == Approx(0.0).margin(slope * 2.0 * h * 1.01 + 1e-5)); // no step
				// The slope just inside equals the slope just outside: 0 below, (1 - 1/ratio) above.
				const double inside = edge < -30.0F ? (c.reductionDb(edge + 2 * h) - above) / h
				                                    : (below - c.reductionDb(edge - 2 * h)) / h;
				CHECK(inside == Approx(edge < -30.0F ? 0.0 : slope).margin(0.01));
			}
			// Within the knee the reduction never falls as the level rises, and stays under the hard knee's.
			float last = 0.0F;
			for (float level = -30.0F - knee; level <= -30.0F + knee; level += knee / 64.0F) {
				const float r = c.reductionDb(level);
				CHECK(r >= last);
				CHECK(r >= std::max(0.0F, (level + 30.0F) * static_cast<float>(slope)) - 1e-5F);
				last = r;
			}
		}
	}
}

TEST_CASE("A hard knee, a ratio of 1, silence, plus infinity and NaN give what the curve says", "[dsp][dynamics]") {
	const GainComputer hard{.thresholdDb = -10.0F, .ratio = 2.0F, .kneeDb = 0.0F};
	CHECK(hard.reductionDb(-10.0F) == 0.0F);
	CHECK(hard.reductionDb(-9.0F) == Approx(0.5).margin(1e-6));
	CHECK(hard.reductionDb(-11.0F) == 0.0F);
	CHECK(GainComputer{.thresholdDb = -40.0F, .ratio = 1.0F, .kneeDb = 6.0F}.reductionDb(0.0F) == 0.0F);
	CHECK(GainComputer{.thresholdDb = -40.0F, .ratio = 0.5F, .kneeDb = 6.0F}.reductionDb(0.0F) == 0.0F); // taken as 1
	CHECK(GainComputer{.thresholdDb = -10.0F, .ratio = 2.0F, .kneeDb = -3.0F}.reductionDb(-9.0F) ==
	      Approx(0.5).margin(1e-6)); // a negative knee taken as 0
	CHECK(hard.reductionDb(-std::numeric_limits<float>::infinity()) == 0.0F);
	CHECK(hard.reductionDb(std::nanf("")) == 0.0F);
	CHECK(hard.reductionDb(std::numeric_limits<float>::infinity()) == 0.0F);
	CHECK(hard.reductionDb(ear::dsp::factorToDb(std::numeric_limits<float>::infinity())) == 0.0F); // an infinite sample
	CHECK(hard.reductionDb(ear::dsp::factorToDb(0.0F)) == 0.0F); // a zero sample's level
}

TEST_CASE("A steady level through the computer and the follower settles on the static curve", "[dsp][dynamics]") {
	const GainComputer c{.thresholdDb = -20.0F, .ratio = 4.0F, .kneeDb = 6.0F};
	const PeakFollowerCoefficients times = ear::dsp::peakFollower(at48k, 10.0, 150.0);
	for (const float amplitude : {0.01F, 0.07F, 0.1F, 0.13F, 0.5F, 1.0F}) {
		PeakFollower follower;
		const float level = ear::dsp::factorToDb(amplitude);
		double reduction = 0.0;
		for (int i = 0; i < 48000; ++i) reduction = follower.process(times, c.reductionDb(level));
		INFO("level " << level << " dB");
		CHECK(reduction == Approx(c.reductionDb(level)).margin(1e-6));
		// The output's level is the curve's: below the knee its input, above it the ratio's line.
		const double out = ear::dsp::factorToDb(amplitude * ear::dsp::dbToFactor(-static_cast<float>(reduction)));
		CHECK(out == Approx(level - c.reductionDb(level)).margin(1e-4));
	}
}

TEST_CASE("Attack and release reach 1 - 1/e of a step in their times", "[dsp][dynamics]") {
	struct Case {
		ear::FrameClock clock;
		double attackMs, releaseMs;
		double attackFrames, releaseFrames; // ms × rate / 1000
	};
	for (const Case& k : {Case{at48k, 10.0, 150.0, 480.0, 7200.0}, Case{at44k1, 10.0, 150.0, 441.0, 6615.0},
	                      Case{at48k, 0.1, 5000.0, 4.8, 240000.0}}) {
		const PeakFollowerCoefficients times = ear::dsp::peakFollower(k.clock, k.attackMs, k.releaseMs);
		PeakFollower follower;
		// Frame n of a step from 0 to 12 dB holds 12 × (1 - e^(-n / frames)).
		const auto attackFrames = static_cast<std::size_t>(std::ceil(k.attackFrames * 4));
		std::vector<double> rise;
		for (std::size_t n = 1; n <= attackFrames; ++n) rise.push_back(follower.process(times, 12.0));
		INFO("attack " << k.attackMs << " ms, release " << k.releaseMs << " ms");
		for (std::size_t n = 1; n <= attackFrames; ++n)
			REQUIRE(rise[n - 1] ==
			        Approx(12.0 * (1.0 - std::exp(-static_cast<double>(n) / k.attackFrames))).margin(1e-9));
		if (std::floor(k.attackFrames) == k.attackFrames)
			CHECK(rise[static_cast<std::size_t>(k.attackFrames) - 1] == Approx(12.0 * (1.0 - 1.0 / std::numbers::e)));
		// Its fall from where it is to 0, at the release: e^(-n / frames) of the way left.
		const double from = follower.value();
		const auto releaseFrames = static_cast<std::size_t>(k.releaseFrames);
		double fallen = 0.0;
		for (std::size_t n = 1; n <= releaseFrames; ++n) {
			fallen = follower.process(times, 0.0);
			REQUIRE(fallen == Approx(from * std::exp(-static_cast<double>(n) / k.releaseFrames)).margin(1e-9));
		}
		CHECK(fallen == Approx(from / std::numbers::e));
	}
}

TEST_CASE("A follower rises at the attack only while its input is above it and falls at the release otherwise",
          "[dsp][dynamics]") {
	const PeakFollowerCoefficients times = ear::dsp::peakFollower(at48k, 1.0, 100.0);
	PeakFollower follower;
	for (int i = 0; i < 48; ++i) follower.process(times, 10.0); // one attack time: 6.32 dB
	const double reached = follower.value();
	CHECK(reached == Approx(10.0 * (1.0 - 1.0 / std::numbers::e)));
	// An input below the value now, though above where it started: the value falls toward it at the release.
	const double next = follower.process(times, 4.0);
	CHECK(next == Approx(4.0 + times.release * (reached - 4.0)));
	CHECK(next < reached);
	// Level with it: it stays.
	PeakFollower level;
	level.process(PeakFollowerCoefficients{}, 3.0);
	CHECK(level.process(times, 3.0) == 3.0);
	// 0 ms follows at once both ways.
	const PeakFollowerCoefficients instant = ear::dsp::peakFollower(at48k, 0.0, -1.0);
	CHECK(instant.attack == 0.0);
	CHECK(instant.release == 0.0);
	CHECK(follower.process(instant, 20.0) == 20.0);
	CHECK(follower.process(instant, 0.0) == 0.0);
	follower.process(times, 5.0);
	follower.reset();
	CHECK(follower.value() == 0.0);
}

TEST_CASE("A step of what feeds the computer reaches the follower's output no faster than its attack and release",
          "[dsp][dynamics]") {
	// A level on the knee, then the knee stepped from 6 dB to 0 and back, and the ratio from 4 to 20: the computed
	// reduction steps, and the follower's each frame moves by at most (1 - pole) of the distance left.
	const PeakFollowerCoefficients times = ear::dsp::peakFollower(at48k, 5.0, 200.0);
	const float level = -21.0F;
	PeakFollower follower;
	std::vector<GainComputer> steps{
		{-20.0F, 4.0F, 6.0F}, {-20.0F, 4.0F, 0.0F}, {-20.0F, 4.0F, 6.0F}, {-24.0F, 20.0F, 6.0F}, {-24.0F, 4.0F, 6.0F}};
	double last = 0.0;
	double largest = 0.0;
	for (const GainComputer& c : steps) {
		const double target = c.reductionDb(level);
		for (int i = 0; i < 4800; ++i) {
			const double value = follower.process(times, target);
			const double pole = target > last ? times.attack : times.release;
			REQUIRE(std::abs(value - last) <= (1.0 - pole) * std::abs(target - last) + 1e-12);
			largest = std::max(largest, std::abs(value - last));
			last = value;
		}
	}
	CHECK(largest < 0.03); // a step of 2.6 dB at most, followed over 5 ms or more: under 0.03 dB a frame
}

TEST_CASE("A follower's times changed mid-way carry its value on", "[dsp][dynamics]") {
	PeakFollower follower;
	const PeakFollowerCoefficients slow = ear::dsp::peakFollower(at48k, 50.0, 500.0);
	const PeakFollowerCoefficients fast = ear::dsp::peakFollower(at48k, 2.0, 20.0);
	for (int i = 0; i < 1000; ++i) follower.process(slow, 12.0);
	const double before = follower.value();
	const double after = follower.process(fast, 12.0);
	CHECK(after == Approx(12.0 + fast.attack * (before - 12.0)));
	CHECK(after - before < 12.0 - before); // no jump to the target
}

TEST_CASE("A sliding minimum equals a scan of its window at every window up to its length", "[dsp][dynamics]") {
	const std::vector<float> values = noise(20000);
	for (const std::size_t longest : {1UZ, 2UZ, 7UZ, 960UZ}) {
		SlidingMin sliding(longest, 1.0F);
		REQUIRE(sliding.longest() == longest);
		for (std::size_t i = 0; i < values.size(); ++i) {
			sliding.push(values[i]);
			for (const std::size_t window : {1UZ, 2UZ, 5UZ, 64UZ, 480UZ, 959UZ, 960UZ}) {
				const std::size_t w = std::min(window, longest);
				INFO("longest " << longest << ", frame " << i << ", window " << w);
				REQUIRE(sliding.min(window) == scanMin(values, i, w, 1.0F));
			}
		}
	}
}

TEST_CASE("A sliding minimum's window may change every frame, and a falling and a rising run read right",
          "[dsp][dynamics]") {
	constexpr std::size_t longest = 500;
	SlidingMin sliding(longest);
	std::vector<float> values;
	// A run falling for 600 frames (each value dropping all before it), rising for 600 (each kept until it leaves), noise.
	for (int i = 0; i < 600; ++i) values.push_back(1.0F - static_cast<float>(i) / 600.0F);
	for (int i = 0; i < 600; ++i) values.push_back(static_cast<float>(i) / 600.0F);
	for (const float v : noise(4000, 99)) values.push_back(v);
	std::uint32_t state = 7;
	for (std::size_t i = 0; i < values.size(); ++i) {
		sliding.push(values[i]);
		state = state * 1664525U + 1013904223U;
		const std::size_t window = 1 + (state >> 8) % longest; // any length up to it, a new one each frame
		INFO("frame " << i << ", window " << window);
		REQUIRE(sliding.min(window) == scanMin(values, i, window, 0.0F));
		REQUIRE(sliding.min(longest) == scanMin(values, i, longest, 0.0F));
	}
	CHECK(sliding.min(0) == sliding.min(1));           // a window of 0 reads 1
	CHECK(sliding.min(10000) == sliding.min(longest)); // one above its length reads its length
}

TEST_CASE("After a reset a sliding minimum reads its rest value until a window holds only what came after",
          "[dsp][dynamics]") {
	SlidingMin sliding(at48k, 20ms, 1.0F);
	CHECK(sliding.longest() == 960);
	CHECK(sliding.min(960) == 1.0F);
	for (int i = 0; i < 2000; ++i) sliding.push(0.25F);
	sliding.reset(0.5F);
	CHECK(sliding.min(1) == 0.5F);
	for (std::size_t k = 1; k <= 960; ++k) {
		sliding.push(0.75F);
		REQUIRE(sliding.min(k) == 0.75F);                             // the last k pushes, all after the reset
		REQUIRE(sliding.min(k + 1) == (k + 1 <= 960 ? 0.5F : 0.75F)); // one more reaches the rest value
	}
	sliding.push(0.25F); // below the rest value: it takes its place in every window
	CHECK(sliding.min(1) == 0.25F);
	sliding.reset(-1.0F);
	sliding.push(0.0F);
	CHECK(sliding.min(1) == 0.0F);
	CHECK(sliding.min(2) == -1.0F);
	CHECK(SlidingMin(0).longest() == 1); // at least 1
}

TEST_CASE("A sliding minimum on -|x| is the peak held over its window", "[dsp][dynamics]") {
	// A 50 Hz sine at 0.5: over 20 ms (one period) the held peak never falls between its peaks.
	SlidingMin hold(at48k, 20ms);
	float lowest = 1.0F;
	for (int i = 0; i < 48000; ++i) {
		const auto x = static_cast<float>(0.5 * std::sin(2.0 * std::numbers::pi * 50.0 * i / 48000.0));
		hold.push(-std::abs(x));
		if (i >= 960) lowest = std::min(lowest, -hold.min(960));
	}
	CHECK(lowest == Approx(0.5).margin(1e-4));
}

TEST_CASE("The dynamics blocks allocate nothing as they play", "[dsp][dynamics]") {
	const std::vector<float> in = noise(48000);
	SlidingMin sliding(at48k, 20ms);
	PeakFollower follower;
	const GainComputer c{.thresholdDb = -12.0F, .ratio = 4.0F, .kneeDb = 6.0F};
	const PeakFollowerCoefficients times = ear::dsp::peakFollower(at48k, 1.0, 50.0);
	double sum = 0.0;
	const std::uint64_t allocated = ear::testing::countedAllocations();
	ear::testing::countAllocationsOnThisThread(true);
	for (std::size_t i = 0; i < in.size(); ++i) {
		sliding.push(-std::abs(in[i]));
		sum += sliding.min(1 + i % 960) + follower.process(times, c.reductionDb(ear::dsp::factorToDb(in[i])));
		if (i % 10000 == 0) {
			sliding.reset(0.0F);
			follower.reset();
		}
	}
	ear::testing::countAllocationsOnThisThread(false);
	CHECK(ear::testing::countedAllocations() == allocated);
	CHECK(std::isfinite(sum));
}
