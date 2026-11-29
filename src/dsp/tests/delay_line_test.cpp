// DelayLine and TapCrossfade (ear/dsp/delay_line.hpp), read from the samples they play: a delay in exact frames, the
// same output at block sizes 1, 7, 256 and 1000, a change of tap crossfaded with no click, and a second change made
// while a fade runs waiting for it.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <vector>

#include "allocation_count.hpp"
#include "catch2/catch.hpp"
#include "ear/core/sample_rate.hpp"
#include "ear/dsp/delay_line.hpp"

namespace {
using ear::dsp::DelayLine;
using ear::dsp::TapCrossfade;

constexpr ear::FrameClock at48k{ear::SampleRate::fixed<48000>()};

/// Uniform noise in [-1, 1), the same every run.
std::vector<float> noise(std::size_t frames) {
	std::vector<float> samples(frames);
	std::uint32_t state = 12345;
	for (float& sample : samples) {
		state = state * 1664525U + 1013904223U;
		sample = static_cast<float>(state >> 8) / static_cast<float>(1U << 23) - 1.0F;
	}
	return samples;
}

std::vector<float> sine(std::size_t frames, double hz, double rate = 48000.0) {
	std::vector<float> samples(frames);
	for (std::size_t i = 0; i < frames; ++i)
		samples[i] = static_cast<float>(std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / rate));
	return samples;
}

/// A tap asked for at a frame: retarget(tap) before that frame plays.
struct Ask {
	std::size_t frame;
	std::size_t tap;
};

/// `in` through a line of `longest` frames sounding tap `first`, fading over `fade`, in blocks of `block` frames (each
/// cut at an ask's frame, so every block size asks at the same frame), the asks made between blocks.
std::vector<float> through(std::span<const float> in, std::size_t longest, std::size_t first, std::uint32_t fade,
                           std::vector<Ask> asks, std::size_t block) {
	DelayLine line(longest);
	TapCrossfade taps(first, fade);
	std::vector<float> out(in.size(), std::nanf(""));
	std::size_t at = 0;
	auto ask = asks.begin();
	while (at < in.size()) {
		while (ask != asks.end() && ask->frame == at) taps.retarget((ask++)->tap);
		std::size_t size = std::min(block, in.size() - at);
		if (ask != asks.end()) size = std::min(size, ask->frame - at);
		taps.process(line, in.subspan(at, size), std::span(out).subspan(at, size));
		at += size;
	}
	return out;
}

/// The input `delay` frames before frame i (0 before the first).
float before(std::span<const float> in, std::size_t i, std::size_t delay) { return i >= delay ? in[i - delay] : 0.0F; }

/// The largest step from one sample to the next.
float largestStep(std::span<const float> samples) {
	float most = 0.0F;
	for (std::size_t i = 1; i < samples.size(); ++i) most = std::max(most, std::abs(samples[i] - samples[i - 1]));
	return most;
}

} // namespace

TEST_CASE("An impulse comes out exactly its delay in frames later, with zeros everywhere else", "[dsp][delay]") {
	for (const std::size_t delay : {0UZ, 1UZ, 7UZ, 480UZ, 1000UZ}) {
		std::vector<float> in(3000, 0.0F);
		in[100] = 1.0F;
		const std::vector<float> out = through(in, 1000, delay, 960, {}, 256);
		for (std::size_t i = 0; i < out.size(); ++i) {
			INFO("delay " << delay << ", frame " << i);
			CHECK(out[i] == (i == 100 + delay ? 1.0F : 0.0F));
		}
	}
}

TEST_CASE("A delay above the line's length reads its longest", "[dsp][delay]") {
	DelayLine line(4);
	for (int i = 1; i <= 10; ++i) line.push(static_cast<float>(i));
	CHECK(line.longest() == 4);
	CHECK(line.tap(0) == 10.0F);
	CHECK(line.tap(4) == 6.0F);
	CHECK(line.tap(100) == 6.0F);
}

TEST_CASE("A line and a fade play the same samples at block sizes 1, 7, 256 and 1000", "[dsp][delay]") {
	const std::vector<float> in = noise(20000);
	const std::vector<Ask> asks{{3001, 480}, {3500, 37}, {9000, 0}, {12345, 999}};
	const std::vector<float> reference = through(in, 1000, 120, 960, asks, 1);
	for (const std::size_t block : {7UZ, 256UZ, 1000UZ}) {
		INFO("block " << block);
		CHECK(through(in, 1000, 120, 960, asks, block) == reference);
	}
	// And it is the mix it says: before the first ask tap 120 alone, after the last fade tap 999 alone.
	for (std::size_t i = 0; i < 3001; ++i) REQUIRE(reference[i] == before(in, i, 120));
	for (std::size_t i = 12345 + 960; i < in.size(); ++i) REQUIRE(reference[i] == before(in, i, 999));
}

TEST_CASE("A change of tap fades linearly over its frames with no click, and a cut steps", "[dsp][delay]") {
	const std::vector<float> in = sine(9600, 1000.0);
	// A 1 kHz sine moves at most 2π × 1000 / 48000 per frame; two of them faded linearly over 960 frames move at most
	// that plus the weight's 1/960 times their largest difference, 2.
	const float sineStep = static_cast<float>(2.0 * std::numbers::pi * 1000.0 / 48000.0);
	const std::vector<float> faded = through(in, 1000, 0, 960, {{2000, 504}}, 256);
	CHECK(largestStep(faded) <= sineStep + 2.0F / 960.0F + 1e-5F);
	for (std::size_t i = 0; i < faded.size(); ++i) {
		const float expected = [&] {
			if (i < 2000) return before(in, i, 0);
			if (i >= 2000 + 959) return before(in, i, 504);
			const float w = static_cast<float>(i - 2000 + 1) / 960.0F;
			return (1.0F - w) * before(in, i, 0) + w * before(in, i, 504);
		}();
		INFO("frame " << i);
		REQUIRE(faded[i] == Approx(expected).margin(1e-6));
	}
	// The same change as a cut, to a tap 10.5 periods of the sine back, jumps across it: the click the fade bounds.
	const std::vector<float> cut = through(in, 1000, 0, 0, {{2000, 504}}, 256);
	CHECK(largestStep(cut) > 1.0F);
	CHECK(cut[2000] == before(in, 2000, 504));
}

TEST_CASE("A tap asked for while a fade runs waits for it to end, the latest winning, so two taps at most sound",
          "[dsp][delay]") {
	const std::vector<float> in = noise(8000);
	// Fading 0 to 480 from frame 1000; 100 and then 240 asked for at 1300 and 1500, mid-fade: 240 alone follows.
	const std::vector<float> out = through(in, 1000, 0, 960, {{1000, 480}, {1300, 100}, {1500, 240}}, 7);
	for (std::size_t i = 0; i < out.size(); ++i) {
		const float expected = [&] {
			if (i < 1000) return before(in, i, 0);
			if (i < 1000 + 959) {
				const float w = static_cast<float>(i - 1000 + 1) / 960.0F;
				return (1.0F - w) * before(in, i, 0) + w * before(in, i, 480);
			}
			if (i == 1000 + 959) return before(in, i, 480);
			if (i < 1960 + 959) {
				const float w = static_cast<float>(i - 1960 + 1) / 960.0F;
				return (1.0F - w) * before(in, i, 480) + w * before(in, i, 240);
			}
			return before(in, i, 240);
		}();
		INFO("frame " << i);
		REQUIRE(out[i] == Approx(expected).margin(1e-6));
	}
}

TEST_CASE("Asking for the tap that sounds does nothing, and a reset settles on the target with the line at zeros",
          "[dsp][delay]") {
	DelayLine line(100);
	TapCrossfade taps(10, 48);
	taps.retarget(10);
	CHECK_FALSE(taps.fading());
	taps.retarget(50);
	for (int i = 0; i < 5; ++i) static_cast<void>(taps.next());
	taps.retarget(70);
	CHECK(taps.fading());
	CHECK(taps.target() == 70);
	for (int i = 0; i < 200; ++i) line.push(1.0F);
	taps.reset();
	line.reset();
	CHECK_FALSE(taps.fading());
	const ear::dsp::TapMix mix = taps.next();
	CHECK(mix.from == 70);
	CHECK(mix.weight == 0.0F);
	for (const std::size_t delay : {0UZ, 50UZ, 100UZ}) CHECK(line.tap(delay) == 0.0F);
}

TEST_CASE("A line sized by time holds the nearest frame of its longest delay, and a fade by time is its whole frames",
          "[dsp][delay]") {
	using std::chrono::milliseconds;
	CHECK(DelayLine(at48k, milliseconds(1000)).longest() == 48000);
	CHECK(DelayLine(ear::FrameClock(ear::SampleRate::fixed<44100>()), milliseconds(20)).longest() == 882);
	// 11025 Hz × 5 ms is 55.125 frames: 56, so 55 (the nearest) fits.
	CHECK(DelayLine(ear::FrameClock(ear::SampleRate::fixed<11025>()), milliseconds(5)).longest() == 56);
	TapCrossfade taps(0, at48k, milliseconds(20));
	taps.retarget(1);
	std::uint32_t frames = 0;
	while (taps.fading()) {
		static_cast<void>(taps.next());
		++frames;
	}
	CHECK(frames == 960);
}

TEST_CASE("A line and its fade allocate nothing as they play", "[dsp][delay]") {
	const std::vector<float> in = noise(4096);
	std::vector<float> out(in.size());
	DelayLine line(at48k, std::chrono::milliseconds(1000));
	TapCrossfade taps(0, 960);
	const std::uint64_t allocated = ear::testing::countedAllocations();
	ear::testing::countAllocationsOnThisThread(true);
	taps.retarget(2000);
	taps.process(line, std::span(in).first(1000), std::span(out).first(1000));
	taps.retarget(10);
	taps.process(line, std::span(in).subspan(1000), std::span(out).subspan(1000));
	line.reset();
	taps.reset();
	ear::testing::countAllocationsOnThisThread(false);
	CHECK(ear::testing::countedAllocations() == allocated);
}
