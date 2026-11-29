// The dynamics types' blocks (docs/architecture.md#packages): a gain computer with a soft knee, a peak follower that
// smooths a gain reduction in dB with its own attack and release, and a sliding minimum over any window up to its
// length (docs/writing-a-node-type.md#dynamics). What a type keeps of them per channel lives in its instance, as any
// signal state does (docs/writing-a-node-type.md#state-across-a-change-and-a-start). Every call but the constructors is
// realtime-safe: no allocation, no lock, noexcept.
#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ear/core/latency.hpp"

namespace ear::dsp {

/// The static curve of a compressor in dB (docs/writing-a-node-type.md#dynamics): how far a level above `thresholdDb`
/// is brought down at `ratio`, with a quadratic knee `kneeDb` wide centred on the threshold. A value, so a code may
/// make one per piece from its ramped rows.
struct GainComputer {
	float thresholdDb = 0.0F;
	/// 1 (no reduction) or more; a lower one is taken as 1.
	float ratio = 1.0F;
	/// 0 (a hard knee) or more; a negative one is taken as 0.
	float kneeDb = 0.0F;

	/// The reduction in dB, 0 or more, of a level in dB: 0 below the knee, `(level - threshold) × (1 - 1/ratio)` above
	/// it, and between them the quadratic that meets both with their slopes. Minus infinity (silence), plus infinity
	/// and NaN read 0.
	float reductionDb(float levelDb) const noexcept;
};

/// A follower's two poles: the share of its last value it keeps each frame, while what it follows is above it
/// (`attack`) and while it is below or level (`release`). 0 follows at once.
struct PeakFollowerCoefficients {
	double attack = 0.0;
	double release = 0.0;
};

/// The poles of an attack and a release given in milliseconds at the graph's rate: each `exp(-1 / (ms × rate / 1000))`,
/// so a step is followed to 1 - 1/e of the way in `ms` (docs/writing-a-node-type.md#dynamics). 0 ms or less follows at
/// once.
PeakFollowerCoefficients peakFollower(FrameClock clock, double attackMs, double releaseMs) noexcept;

/// One channel's (or one link's) smoothed gain reduction in dB: a one-pole follower that rises at the attack and falls
/// at the release, run after the gain computer, so whatever moves the computed reduction (a level, a threshold, a knee,
/// a link) reaches the output no faster than they allow. It holds only its value, so a code may change its times
/// every block: the coefficients are the caller's, passed to each call.
class PeakFollower {
public:
	/// One frame: `reductionDb` followed from the last value, the new value returned.
	double process(const PeakFollowerCoefficients& c, double reductionDb) noexcept {
		const double pole = reductionDb > value_ ? c.attack : c.release;
		value_ = reductionDb + pole * (value_ - reductionDb);
		return value_;
	}
	/// The value now: the last frame's, or 0 at rest.
	double value() const noexcept { return value_; }
	/// To rest: no reduction.
	void reset() noexcept { value_ = 0.0; }

private:
	double value_ = 0.0;
};

/// The minimum of the last `window` values pushed, for any window from 1 to its length, asked afresh each frame: a
/// limiter's needed gain over its lookahead, and on `-|x|` a gate's peak hold. Its length is fixed at construction (on
/// the main loop: it allocates). It keeps, oldest first, each value that no later one is at or below, so the front of
/// those within a window is the window's minimum: a push costs constant time on average (each value is dropped once)
/// and at most its length, a read a binary search.
class SlidingMin {
public:
	/// One that reads windows of 1 to `longest` values (at least 1), at rest on `rest`.
	explicit SlidingMin(std::size_t longest, float rest = 0.0F);
	/// The same, its length the frames of `longest` at the graph's rate rounded up.
	SlidingMin(FrameClock clock, std::chrono::nanoseconds longest, float rest = 0.0F);

	/// The longest window it reads.
	std::size_t longest() const noexcept { return entries_.size() - 1; }
	/// The next value in: every window reads it from now on.
	void push(float value) noexcept;
	/// The least of the last `window` values pushed (clamped to 1 to longest()); a window reaching before the last
	/// reset reads its rest value there.
	float min(std::size_t window) const noexcept;
	/// To rest: every value before now `rest`.
	void reset(float rest) noexcept;

private:
	struct Entry {
		float value;
		std::uint64_t index; // the push it came in on; a rest value's is the last push before its reset
	};
	const Entry& at(std::size_t i) const noexcept { return entries_[(front_ + i) % entries_.size()]; }

	std::vector<Entry> entries_; // a ring of at most longest() + 1, oldest at front_
	std::size_t front_ = 0;
	std::size_t count_ = 0;
	std::uint64_t pushed_ = 0;
};

} // namespace ear::dsp
