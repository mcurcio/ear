// EqualPowerFade (ear/dsp/equal_power_fade.hpp), read from the mix it makes of DC sources: the sum of the weights'
// squares held at 1 through a fade, a step mid-fade turning around from where it is with no jump, a cut, fades to and
// from silence, and the same mix at block sizes 1, 7, 256 and 1000.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include "allocation_count.hpp"
#include "catch2/catch.hpp"
#include "ear/dsp/equal_power_fade.hpp"

namespace {
using Fade = ear::dsp::EqualPowerFade<3>;

/// Three DC sources at 1, -1 and 0.5: a frame's mix tells each weight's share.
constexpr std::array<float, 3> levels{1.0F, -1.0F, 0.5F};

float sumOfSquares(const Fade& fade) {
	double sum = 0.0;
	for (std::size_t k = 0; k < 3; ++k) sum += static_cast<double>(fade.weight(k)) * fade.weight(k);
	return static_cast<float>(sum);
}

float mix(const Fade& fade) {
	float out = 0.0F;
	for (std::size_t k = 0; k < 3; ++k) out += levels[k] * fade.weight(k);
	return out;
}

/// A step asked for at a frame.
struct Ask {
	std::size_t frame;
	std::size_t target;
	std::uint32_t frames;
};

/// The mix over `total` frames in blocks of `block` (each cut at an ask's frame), advancing once per frame before it is
/// read, as a code does.
std::vector<float> mixOver(std::size_t total, std::vector<Ask> asks, std::size_t block) {
	Fade fade(0);
	std::vector<float> out;
	auto ask = asks.begin();
	std::size_t at = 0;
	while (at < total) {
		while (ask != asks.end() && ask->frame == at) {
			fade.retarget(ask->target, ask->frames);
			++ask;
		}
		std::size_t size = std::min(block, total - at);
		if (ask != asks.end()) size = std::min(size, ask->frame - at);
		for (std::size_t i = 0; i < size; ++i) {
			fade.advance();
			out.push_back(mix(fade));
		}
		at += size;
	}
	return out;
}

} // namespace

TEST_CASE("Through a fade from one source to another the weights' squares sum to 1, on a quarter cosine",
          "[dsp][fade]") {
	Fade fade(0);
	CHECK(fade.weight(0) == 1.0F);
	CHECK(mix(fade) == 1.0F);
	fade.retarget(1, 2400);
	for (std::uint32_t i = 1; i <= 2400; ++i) {
		fade.advance();
		INFO("frame " << i);
		REQUIRE(sumOfSquares(fade) == Approx(1.0F).margin(1e-6));
		const double theta = std::numbers::pi / 2.0 * i / 2400.0;
		REQUIRE(fade.weight(0) == Approx(std::cos(theta)).margin(1e-6));
		REQUIRE(fade.weight(1) == Approx(std::sin(theta)).margin(1e-6));
		REQUIRE(fade.weight(2) == 0.0F);
	}
	// At the fade's end exactly the new source: DC -1.
	CHECK_FALSE(fade.fading());
	CHECK(fade.weight(0) == 0.0F);
	CHECK(fade.weight(1) == 1.0F);
	CHECK(mix(fade) == -1.0F);
}

TEST_CASE("A step mid-fade turns around from the weights it has, never jumping, the sum of squares still 1",
          "[dsp][fade]") {
	Fade fade(0);
	fade.retarget(1, 2400);
	for (int i = 0; i < 800; ++i) fade.advance();
	const std::array<float, 3> at{fade.weight(0), fade.weight(1), fade.weight(2)};
	fade.retarget(2, 2400);
	// Until the next frame the weights are the ones it had: the turn begins from them.
	CHECK(fade.weight(0) == at[0]);
	CHECK(fade.weight(1) == at[1]);
	float largest = 0.0F;
	std::array<float, 3> last = at;
	for (int i = 0; i < 2400; ++i) {
		fade.advance();
		REQUIRE(sumOfSquares(fade) == Approx(1.0F).margin(1e-6));
		for (std::size_t k = 0; k < 3; ++k) largest = std::max(largest, std::abs(fade.weight(k) - last[k]));
		last = {fade.weight(0), fade.weight(1), fade.weight(2)};
	}
	// A quarter cosine over 2400 frames moves a weight at most π/2 / 2400 a frame.
	CHECK(largest <= static_cast<float>(std::numbers::pi / 2.0 / 2400.0) + 1e-5F);
	CHECK(fade.weight(2) == 1.0F);
	CHECK(mix(fade) == 0.5F);
	// Turning back to the source already faded to does nothing.
	fade.retarget(2, 2400);
	CHECK_FALSE(fade.fading());
}

TEST_CASE("A fade of 0 frames is a cut, the new weights from the step's first frame", "[dsp][fade]") {
	Fade fade(0);
	fade.retarget(1, 2400);
	fade.advance();
	fade.retarget(2, 0);
	CHECK_FALSE(fade.fading());
	CHECK(fade.weight(0) == 0.0F);
	CHECK(fade.weight(1) == 0.0F);
	CHECK(fade.weight(2) == 1.0F);
	fade.advance();
	CHECK(mix(fade) == 0.5F);
	CHECK(std::isfinite(mix(fade)));
}

TEST_CASE("A fade to silence falls on a cosine, one from silence rises on a sine, and a reset settles", "[dsp][fade]") {
	Fade fade(0);
	fade.retarget(Fade::silence, 480);
	for (std::uint32_t i = 1; i <= 480; ++i) {
		fade.advance();
		const double c = std::cos(std::numbers::pi / 2.0 * i / 480.0);
		REQUIRE(sumOfSquares(fade) == Approx(c * c).margin(1e-6));
	}
	CHECK(sumOfSquares(fade) == 0.0F);
	CHECK(mix(fade) == 0.0F);
	fade.retarget(2, 480);
	for (std::uint32_t i = 1; i <= 480; ++i) {
		fade.advance();
		REQUIRE(fade.weight(2) == Approx(std::sin(std::numbers::pi / 2.0 * i / 480.0)).margin(1e-6));
	}
	CHECK(fade.weight(2) == 1.0F);
	fade.retarget(0, 480);
	fade.advance();
	REQUIRE(fade.fading());
	fade.reset();
	CHECK_FALSE(fade.fading());
	CHECK(fade.weight(0) == 1.0F);
	CHECK(fade.weight(2) == 0.0F);
	CHECK(Fade().weight(0) == 0.0F); // made on silence
}

TEST_CASE("A fade gives the same mix at block sizes 1, 7, 256 and 1000, allocating nothing", "[dsp][fade]") {
	const std::vector<Ask> asks{{500, 1, 2400}, {1700, 2, 2400}, {6000, Fade::silence, 960}, {7000, 0, 0}};
	const std::vector<float> reference = mixOver(9000, asks, 1);
	for (const std::size_t block : {7UZ, 256UZ, 1000UZ}) {
		INFO("block " << block);
		CHECK(mixOver(9000, asks, block) == reference);
	}
	Fade fade(0);
	const std::uint64_t allocated = ear::testing::countedAllocations();
	ear::testing::countAllocationsOnThisThread(true);
	fade.retarget(1, 2400);
	for (int i = 0; i < 3000; ++i) fade.advance();
	ear::testing::countAllocationsOnThisThread(false);
	CHECK(ear::testing::countedAllocations() == allocated);
}
