// An equal-power crossfade between up to N sources and silence (docs/architecture.md#packages): what a source selector
// keeps in its instance, so a step in the middle of a fade turns around from where it is and a code a change swaps in
// carries it on (docs/writing-a-node-type.md#state-across-a-change-and-a-start). Header-only; every call is
// realtime-safe: no allocation, no lock, noexcept.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace ear::dsp {

/// A weight per source, their squares summing to 1 but for the share of silence. A change of target fades over its
/// frames on a quarter cosine: each other source's weight (and silence's share) falls as cos θ from where it was, and
/// the target's rises to keep the sum of squares at 1, θ going from 0 to π/2. So a fade from a source played alone
/// keeps the power at 1 throughout, a fade from silence rises from it, and one to silence falls to it, never dipping
/// 3 dB in the middle as two linear ramps do.
template <std::size_t N> class EqualPowerFade {
	static_assert(N > 0, "an equal-power fade has a source to fade to");

public:
	/// The target that is no source: every weight falls to 0.
	static constexpr std::size_t silence = N;

	/// Settled on `sounding`, a source from 0 or silence.
	explicit EqualPowerFade(std::size_t sounding = silence) noexcept : target_(std::min(sounding, silence)) {
		settle();
	}

	/// Fades to `target` (a source from 0, or silence) over `fadeFrames` from the weights it has now, turning around a
	/// fade in flight from where it is; 0 frames is a cut, the weights set at once. The target already faded to, or
	/// settled on, does nothing.
	void retarget(std::size_t target, std::uint32_t fadeFrames) noexcept {
		target = std::min(target, silence);
		if (target == target_) return;
		target_ = target;
		if (fadeFrames == 0) {
			settle();
			return;
		}
		double sum = 0.0;
		for (std::size_t k = 0; k < N; ++k) {
			start_[k] = weights_[k];
			sum += static_cast<double>(weights_[k]) * weights_[k];
		}
		// What the target takes over: every square but its own, silence's share among them.
		const double own =
			target_ == silence ? std::max(0.0, 1.0 - sum) : static_cast<double>(start_[target_]) * start_[target_];
		taken_ = std::max(0.0, 1.0 - own);
		fade_ = fadeFrames;
		done_ = 0;
	}

	/// One frame on: the weights of the next frame. A settled fade does nothing.
	void advance() noexcept {
		if (!fading()) return;
		if (++done_ == fade_) {
			settle();
			return;
		}
		const double c = std::cos(std::numbers::pi / 2.0 * static_cast<double>(done_) / static_cast<double>(fade_));
		for (std::size_t k = 0; k < N; ++k) weights_[k] = static_cast<float>(start_[k] * c);
		if (target_ != silence) weights_[target_] = static_cast<float>(std::sqrt(std::max(0.0, 1.0 - c * c * taken_)));
	}

	/// Source k's weight now.
	float weight(std::size_t k) const noexcept { return k < N ? weights_[k] : 0.0F; }
	/// The source it fades to or is settled on (silence for none).
	std::size_t target() const noexcept { return target_; }
	/// Whether a fade runs now.
	bool fading() const noexcept { return fade_ != 0; }
	/// To rest: settled on its target (a start).
	void reset() noexcept { settle(); }

private:
	void settle() noexcept {
		weights_.fill(0.0F);
		if (target_ != silence) weights_[target_] = 1.0F;
		fade_ = 0;
		done_ = 0;
	}

	std::array<float, N> weights_{};
	std::array<float, N> start_{}; // the weights when the fade in flight began
	double taken_ = 0.0;           // the share of the sum of squares the target takes over in that fade
	std::size_t target_;
	std::uint32_t fade_ = 0; // the fade in flight's frames, 0 when settled
	std::uint32_t done_ = 0;
};

} // namespace ear::dsp
