// DelayLine and TapCrossfade (ear/dsp/delay_line.hpp).
#include "ear/dsp/delay_line.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace ear::dsp {

DelayLine::DelayLine(std::size_t longest) : samples_(longest + 1, 0.0F) {}

DelayLine::DelayLine(FrameClock clock, std::chrono::nanoseconds longest)
	: DelayLine(static_cast<std::size_t>(std::max<std::int64_t>(0, clock.framesCeil(longest)))) {}

void DelayLine::reset() noexcept {
	std::ranges::fill(samples_, 0.0F);
	at_ = 0;
}

TapCrossfade::TapCrossfade(std::size_t tap, FrameClock clock, std::chrono::nanoseconds fade) noexcept
	: TapCrossfade(tap, static_cast<std::uint32_t>(std::clamp<std::int64_t>(
							clock.frames(fade), 0, std::numeric_limits<std::uint32_t>::max()))) {}

void TapCrossfade::retarget(std::size_t tap) noexcept {
	if (fade_ == 0) {
		from_ = to_ = tap;
		return;
	}
	if (fading()) {
		waiting_ = tap;
		return;
	}
	to_ = tap;
	done_ = 0;
}

TapMix TapCrossfade::next() noexcept {
	if (!fading()) return {.from = from_, .to = from_, .weight = 0.0F};
	++done_;
	const TapMix mix{.from = from_,
	                 .to = to_,
	                 .weight = done_ == fade_ ? 1.0F : static_cast<float>(done_) / static_cast<float>(fade_)};
	if (done_ == fade_) {
		from_ = to_;
		done_ = 0;
		if (waiting_) to_ = *std::exchange(waiting_, std::nullopt);
	}
	return mix;
}

void TapCrossfade::process(DelayLine& line, std::span<const float> in, std::span<float> out) noexcept {
	for (std::size_t i = 0; i < out.size(); ++i) {
		line.push(in[i]);
		out[i] = next().read(line);
	}
}

void TapCrossfade::reset() noexcept {
	from_ = to_ = target();
	waiting_.reset();
	done_ = 0;
}

} // namespace ear::dsp
