// GainComputer, PeakFollower's coefficients and SlidingMin (ear/dsp/dynamics.hpp).
#include "ear/dsp/dynamics.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ear::dsp {

float GainComputer::reductionDb(float levelDb) const noexcept {
	const float slope = 1.0F - 1.0F / std::max(ratio, 1.0F);
	// Plus infinity and NaN are no level to read: 0, so one bad sample never stays in a follower's value
	// (docs/writing-a-node-type.md#dynamics). Minus infinity is silence, 0 by the curve.
	if (slope == 0.0F || std::isnan(levelDb) || levelDb == std::numeric_limits<float>::infinity()) return 0.0F;
	const float knee = std::max(kneeDb, 0.0F);
	const float over = levelDb - thresholdDb;
	if (2.0F * over <= -knee) return 0.0F;
	if (2.0F * over >= knee) return over * slope;
	const float into = over + knee / 2.0F; // how far into the knee, 0 to knee
	return slope * into * into / (2.0F * knee);
}

namespace {
double pole(FrameClock clock, double ms) noexcept {
	// 1 / (ms × rate / 1000) is (1000 / ms) hertz as cycles per frame: the rate stays in FrameClock (docs/engine.md#dating).
	return ms > 0.0 ? std::exp(-clock.cyclesPerFrame(1000.0 / ms)) : 0.0;
}
} // namespace

PeakFollowerCoefficients peakFollower(FrameClock clock, double attackMs, double releaseMs) noexcept {
	return {.attack = pole(clock, attackMs), .release = pole(clock, releaseMs)};
}

SlidingMin::SlidingMin(std::size_t longest, float rest) : entries_(std::max<std::size_t>(longest, 1) + 1) {
	reset(rest);
}

SlidingMin::SlidingMin(FrameClock clock, std::chrono::nanoseconds longest, float rest)
	: SlidingMin(static_cast<std::size_t>(std::max<std::int64_t>(1, clock.framesCeil(longest))), rest) {}

void SlidingMin::push(float value) noexcept {
	++pushed_;
	// Out of the longest window: its index is longest() or more pushes back.
	while (count_ > 0 && at(0).index + longest() <= pushed_) {
		front_ = (front_ + 1) % entries_.size();
		--count_;
	}
	// A value at or above this one is never a window's minimum again: every window that holds it holds this one.
	while (count_ > 0 && at(count_ - 1).value >= value) --count_;
	entries_[(front_ + count_) % entries_.size()] = {.value = value, .index = pushed_};
	++count_;
}

float SlidingMin::min(std::size_t window) const noexcept {
	window = std::clamp<std::size_t>(window, 1, longest());
	// The kept values rise from the front, so the window's minimum is the first within it: the first whose index is
	// above pushed_ - window. The newest is always within it.
	std::size_t low = 0;
	std::size_t high = count_ - 1;
	while (low < high) {
		const std::size_t middle = low + (high - low) / 2;
		if (at(middle).index + window > pushed_) high = middle;
		else low = middle + 1;
	}
	return at(low).value;
}

void SlidingMin::reset(float rest) noexcept {
	front_ = 0;
	count_ = 1;
	entries_[0] = {.value = rest, .index = pushed_};
}

} // namespace ear::dsp
