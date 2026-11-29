// A delay line of a fixed length and the crossfade between two of its read taps (docs/architecture.md#packages): what a
// type that holds audio (a delay, a limiter's lookahead) keeps per channel in its instance, so a code a change swaps in
// reads the same line on from a new tap (docs/writing-a-node-type.md#state-across-a-change-and-a-start). Every call but
// the constructors is realtime-safe: no allocation, no lock, noexcept, at any block size.
#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "ear/core/latency.hpp"

namespace ear::dsp {

/// The last `longest() + 1` samples pushed into it, the newest at tap 0. Its length is fixed at construction (on the
/// main loop: it allocates), and its write position is part of its state, so it carries on across blocks sample for
/// sample.
class DelayLine {
public:
	/// A line that plays any delay from 0 to `longest` frames.
	explicit DelayLine(std::size_t longest);
	/// A line that plays any whole-frame delay up to `longest` at the graph's rate: its frames rounded up, so the nearest
	/// frame of every delay up to it fits.
	DelayLine(FrameClock clock, std::chrono::nanoseconds longest);

	/// The longest delay it plays, in frames.
	std::size_t longest() const noexcept { return samples_.size() - 1; }
	/// The next sample in: tap 0 reads it from now on.
	void push(float sample) noexcept {
		at_ = at_ + 1 == samples_.size() ? 0 : at_ + 1;
		samples_[at_] = sample;
	}
	/// The sample pushed `delay` pushes ago: 0 is the last one pushed. A delay above longest() reads longest().
	float tap(std::size_t delay) const noexcept {
		if (delay > longest()) delay = longest();
		return samples_[at_ >= delay ? at_ - delay : at_ + samples_.size() - delay];
	}
	/// To rest: every sample it holds 0.
	void reset() noexcept;

private:
	std::vector<float> samples_;
	std::size_t at_ = 0; // where the last sample pushed is
};

/// One frame's read of a line: `(1 - weight) × tap(from) + weight × tap(to)`.
struct TapMix {
	std::size_t from = 0;
	std::size_t to = 0;
	float weight = 0.0F;

	float read(const DelayLine& line) const noexcept {
		if (weight == 0.0F) return line.tap(from);
		if (weight == 1.0F) return line.tap(to);
		return (1.0F - weight) * line.tap(from) + weight * line.tap(to);
	}
};

/// Which tap of a line sounds, and the linear crossfade from one tap to another when it changes: a jump of the tap would
/// be a click. A fade in flight finishes first (docs/writing-a-node-type.md#state-across-a-change-and-a-start): a newer
/// tap asked for while one runs waits, the latest winning, and fades from where the first one ended, so at most two
/// taps ever sound at once.
class TapCrossfade {
public:
	/// Sounding `tap`, each change fading over `fadeFrames` (0: a cut, the new tap sounding from the next frame).
	TapCrossfade(std::size_t tap, std::uint32_t fadeFrames) noexcept : from_(tap), to_(tap), fade_(fadeFrames) {}
	/// The same, the fade's length a duration at the graph's rate (its whole frames).
	TapCrossfade(std::size_t tap, FrameClock clock, std::chrono::nanoseconds fade) noexcept;

	/// The tap to sound: faded to from now if no fade runs, else waiting for the fade in flight to end. Asking for the
	/// tap already sounding, with no fade running, does nothing.
	void retarget(std::size_t tap) noexcept;
	/// Whether a fade runs now.
	bool fading() const noexcept { return from_ != to_; }
	/// The tap it ends on: the waiting one, else the one faded to or sounding.
	std::size_t target() const noexcept { return waiting_ ? *waiting_ : to_; }
	/// This frame's read, then on by one frame: the fade's weight reaches 1 on its last frame, which reads the new tap
	/// alone, and a tap waiting starts its fade on the frame after.
	TapMix next() noexcept;
	/// Each sample of `in` pushed into `line` and the frame's read written to `out` (the same length; they may be one
	/// buffer).
	void process(DelayLine& line, std::span<const float> in, std::span<float> out) noexcept;
	/// To rest: the target sounding, with no fade and nothing waiting (a start: the line is reset with it).
	void reset() noexcept;

private:
	std::size_t from_;
	std::size_t to_;
	std::optional<std::size_t> waiting_;
	std::uint32_t fade_;
	std::uint32_t done_ = 0; // frames of the fade in flight played
};

} // namespace ear::dsp
