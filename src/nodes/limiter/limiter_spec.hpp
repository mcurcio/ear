// The "limiter" node type's spec and class (docs/node-types.md#limiter; docs/writing-a-node-type.md#the-class): a
// brickwall ceiling with lookahead on every channel, its ceiling, release and link live, its lookahead a change in place
// that crossfades the read tap and declares the new latency, its channel count a reshape in place. Private to the type,
// shared by limiter.cpp and its tests, which run it through ear::testing::TypeHarness<spec, Limiter> by the same
// handles. In the type's own named namespace, never an unnamed one (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "ear/core/latency.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/dsp/delay_line.hpp"
#include "ear/dsp/dynamics.hpp"
#include "ear/dsp/level.hpp"

namespace ear::nodes::limiter {

inline constexpr std::uint32_t maxChannels = 64;
/// The longest lookahead, and so the line's length at the graph rate.
inline constexpr std::chrono::milliseconds longest{20};
/// How long a change of lookahead crossfades the read tap, and a step of link the applied gain.
inline constexpr std::chrono::milliseconds fade{20};

inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, maxChannels, "channels"), 2u).shapesPorts().inPlace();
inline constexpr auto ceilingRow =
	setting::defaulted("ceilingDb", setting::decimal(-30.0, 0.0, "dB", {.decimals = 1}), -1.0)
		.live(setting::ramp(20))
		.help("no output sample goes above this level in dBFS");
inline constexpr auto releaseRow =
	setting::defaulted("releaseMs", setting::decimal(1.0, 2000.0, "ms", {.decimals = 0}), 100.0)
		.live(setting::step)
		.help("how fast the gain recovers once a peak has played: 1 - 1/e of the way in this time");
inline constexpr auto lookaheadRow =
	setting::defaulted("lookaheadMs", setting::decimal(0.0, 20.0, "ms", {.decimals = 2}), 5.0)
		.inPlace()
		.help("how long the audio is held so the gain falls before a peak plays: the node's latency; a change "
              "crossfades over 20 ms");
inline constexpr auto linkRow = setting::defaulted("link", setting::boolean(), true)
                                    .live(setting::step)
                                    .help("one gain for every channel, from the loudest, so the image never shifts; a "
                                          "change crossfades over 20 ms");

inline constexpr auto in = bank::input<"in">;
inline constexpr auto out = bank::output<"out">;

inline constexpr auto reduction =
	meter::reduction<"reduction">(40.0).help("the most gain reduction applied in the window, in dB");

inline constexpr TypeSpec spec{.settings =
                                   SettingsTable<channelsRow, ceilingRow, releaseRow, lookaheadRow, linkRow>{"limiter"},
                               .banks = Banks<in, out>{},
                               .meters = MeterTable<reduction>{}};
using Checked = CheckedOf<spec>;

/// The lookahead in ms as the nearest whole frame at the graph rate: round(ms × rate / 1000).
inline std::size_t framesOf(const FrameClock& clock, double ms) noexcept {
	const auto ns = std::chrono::nanoseconds{std::llround(ms * 1e6)};
	return static_cast<std::size_t>(std::max<std::int64_t>(0, clock.framesNearest(ns)));
}

/// The longest lookahead in whole frames at the graph rate, rounded up: the line's longest tap.
inline std::size_t longestTapOf(const FrameClock& clock) noexcept {
	return static_cast<std::size_t>(std::max<std::int64_t>(0, clock.framesCeil(longest)));
}

/// A fade's length in whole frames at the graph rate, at least 1.
inline std::uint32_t fadeOf(const FrameClock& clock) noexcept {
	return static_cast<std::uint32_t>(std::max<std::int64_t>(1, clock.frames(fade)));
}

/// A needed gain in fixed point, 2^30 for 1, rounded down: an envelope's sums are whole numbers, so they never drift
/// and their average is never above the least gain averaged.
inline constexpr std::uint32_t unity = std::uint32_t{1} << 30;
inline std::uint32_t fixedOf(float gain) noexcept {
	return static_cast<std::uint32_t>(std::floor(static_cast<double>(std::clamp(gain, 0.0F, 1.0F)) * unity));
}

/// The gain a sample of magnitude `peak` needs to meet `ceiling` (linear): 1 at or below it.
inline float neededGain(float peak, float ceiling) noexcept { return peak > ceiling ? ceiling / peak : 1.0F; }

/// One tap's envelope over a detector's needed gains (docs/node-types.md#limiter): the window's minimum (lookahead + 1
/// frames, every sample the tap plays before or as it plays this one) averaged over the same window, a ramp down that
/// reaches each minimum by the time its sample plays, then a one-pole release that only ever rises toward it.
class Envelope {
public:
	/// One whose windows are up to `longestWindow` frames.
	explicit Envelope(std::size_t longestWindow) : ring_(longestWindow + 1, unity) {}

	/// Its window `window` frames, every minimum before now `value` and its gain now `gain`.
	void prime(std::size_t window, std::uint32_t value, double gain) noexcept {
		std::ranges::fill(ring_, value);
		window_ = std::clamp<std::size_t>(window, 1, ring_.size() - 1);
		sum_ = static_cast<std::uint64_t>(window_) * value;
		gain_ = gain;
	}
	/// One frame: the window's minimum now in, the gain out, never above the window's average.
	double advance(std::uint32_t minimum, double release) noexcept {
		at_ = at_ + 1 == ring_.size() ? 0 : at_ + 1;
		ring_[at_] = minimum;
		sum_ += minimum;
		sum_ -= ring_[at_ >= window_ ? at_ - window_ : at_ + ring_.size() - window_];
		const double ramp = static_cast<double>(sum_) / static_cast<double>(window_) / unity;
		gain_ = ramp <= gain_ ? ramp : ramp + release * (gain_ - ramp);
		return gain_;
	}
	double gain() const noexcept { return gain_; }
	/// No higher than `gain` from now: always safe, since the gain only rises toward a ramp that meets the ceiling.
	void lower(double gain) noexcept { gain_ = std::min(gain_, gain); }
	std::size_t window() const noexcept { return window_; }

private:
	std::vector<std::uint32_t> ring_; // the last minima, the newest at at_
	std::size_t at_ = 0;
	std::size_t window_ = 1;
	std::uint64_t sum_ = unity;
	double gain_ = 1.0;
};

/// A detector, the linked one or a channel's: the needed gain of every sample that entered the line, its sliding
/// minimum, and an envelope for each tap that may sound (two while the lookahead fades).
struct Detector {
	dsp::SlidingMin needs;
	std::array<Envelope, 2> envelopes;

	explicit Detector(std::size_t longestTap)
		: needs(longestTap + 1, 1.0F), envelopes{Envelope(longestTap + 1), Envelope(longestTap + 1)} {}

	/// At rest on the windows given: nothing needed, no reduction.
	void settle(const std::array<std::size_t, 2>& windows) noexcept {
		needs.reset(1.0F);
		for (std::size_t s = 0; s < 2; ++s) envelopes[s].prime(windows[s], unity, 1.0);
	}
	/// Slot `slot`'s envelope for a tap of `tap` frames, a fade to it beginning before this frame's sample enters:
	/// every minimum before now the least need of the `tap` samples the line holds that the tap plays next, so it meets
	/// the ceiling for each of them, and its gain no higher than the sounding envelope's.
	void prime(std::size_t slot, std::size_t tap, double sounding) noexcept {
		const std::uint32_t value = tap == 0 ? unity : fixedOf(needs.min(tap));
		envelopes[slot].prime(tap + 1, value, std::min(sounding, static_cast<double>(value) / unity));
	}
	/// One frame of the slots sounding: the sample's need in, the lower of their gains out.
	double advance(float need, std::size_t from, bool fading, double release) noexcept {
		needs.push(need);
		const double a = envelopes[from].advance(fixedOf(needs.min(envelopes[from].window())), release);
		if (!fading) return a;
		Envelope& other = envelopes[1 - from];
		return std::min(a, other.advance(fixedOf(needs.min(other.window())), release));
	}
};

/// What every channel shares, kept by the instance and viewed by each code
/// (docs/writing-a-node-type.md#state-across-a-change-and-a-start): the linked detector, the read tap and its
/// crossfade, which envelope slot each sounding tap has, and the link's weight. A start brings it to rest: its first
/// block settles on the tap and the link it reads then, with no fade.
struct Shared {
	Detector linked;
	dsp::TapCrossfade taps;
	/// The ceiling (linear) each sample of the line was limited against as it entered, read at the taps with it.
	dsp::DelayLine ceilings;
	/// Each slot's window: its tap + 1.
	std::array<std::size_t, 2> windows{1, 1};
	/// The slot of the tap sounding, or faded from while a fade runs.
	std::size_t sounding = 0;
	/// Whether the other slot is primed for the fade in flight.
	bool primed = false;
	/// The linked gain's weight against each channel's own, 1 with link.
	double link = 1.0;
	bool atRest = true;
	void reset() noexcept {
		taps.reset();
		ceilings.reset();
		atRest = true;
	}
};

/// One channel's line and its own detector, kept by the instance. A block a reshape adds, or a start rests, is fresh:
/// its line is silent, so its envelopes start at no reduction on the shared windows.
struct Channel {
	dsp::DelayLine line;
	Detector own;
	bool fresh = true;
	void reset() noexcept {
		line.reset();
		fresh = true;
	}
};

class LimiterCode {
public:
	LimiterCode(dsp::ChannelStates<Shared>::View shared, dsp::ChannelStates<Channel>::View channels, std::size_t tap,
	            FrameClock clock) noexcept
		: shared_(std::move(shared)), channels_(std::move(channels)), tap_(tap), clock_(clock),
		  fadeFrames_(fadeOf(clock)) {}

	void prepare(const AudioFormat&) noexcept {
		shared_.prepare();
		channels_.prepare();
	}
	void release() noexcept {
		shared_.release();
		channels_.release();
	}

	void process(Io<spec> io, const GraphCycle&) noexcept {
		Shared& sh = shared_[0];
		const bool linkWanted = io.param<linkRow>().value();
		const double release =
			dsp::peakFollower(clock_, 0.0, static_cast<double>(io.param<releaseRow>().value())).release;
		if (sh.atRest) {
			sh.taps = dsp::TapCrossfade(tap_, fadeFrames_);
			sh.windows = {tap_ + 1, tap_ + 1};
			sh.sounding = 0;
			sh.primed = false;
			sh.link = linkWanted ? 1.0 : 0.0;
			sh.linked.settle(sh.windows);
			sh.atRest = false;
		} else {
			// The code's tap asked each block: a fade in flight finishes first and this one waits for it
			// (docs/writing-a-node-type.md#state-across-a-change-and-a-start).
			sh.taps.retarget(tap_);
		}
		const auto ins = io[in];
		const auto outs = io[out];
		for (std::size_t c = 0; c < ins.size(); ++c) {
			Channel& channel = channels_[c];
			if (!channel.fresh) continue;
			channel.own.settle(sh.windows);
			channel.fresh = false;
		}

		// A sample's need is worked out as it enters, `tap` frames before it plays, so against the lower of the
		// ceiling's value and its target: a ceiling ramping down is met by every sample that enters after the edit
		// (docs/node-types.md#limiter).
		const Smoothed ceiling = io.param<ceilingRow>();
		const float target = ceiling.target();
		const bool steady = ceiling.steady();
		float now = dsp::dbToFactor(ceiling.value());
		float limit = dsp::dbToFactor(std::min(ceiling.value(), target));
		const double linkStep = 1.0 / static_cast<double>(fadeFrames_);
		double lowest = 1.0;
		for (std::uint32_t i = 0; i < io.frames(); ++i) {
			if (!steady) {
				now = dsp::dbToFactor(ceiling[i]);
				limit = dsp::dbToFactor(std::min(ceiling[i], target));
			}
			const dsp::TapMix mix = sh.taps.next();
			const bool fading = mix.from != mix.to;
			const std::size_t from = sh.sounding;
			if (fading && !sh.primed) primeFor(sh, ins.size(), mix.to);
			sh.link = linkWanted ? std::min(1.0, sh.link + linkStep) : std::max(0.0, sh.link - linkStep);

			float peak = 0.0F;
			for (std::size_t c = 0; c < ins.size(); ++c) {
				Channel& channel = channels_[c];
				const float x = ins[c][i];
				channel.line.push(x);
				peak = std::max(peak, std::abs(x));
				gains_[c] = channel.own.advance(neededGain(std::abs(x), limit), from, fading, release);
			}
			const double linkedGain = sh.linked.advance(neededGain(peak, limit), from, fading, release);
			// The samples played were limited against the ceiling as they entered; one that entered before the
			// ceiling was moved lower plays scaled by the ceiling now over that one, a factor that follows the
			// ceiling's own ramp, so no sample plays above the ceiling of the frame it plays on. 1 otherwise, and
			// exactly 1 for a steady ceiling.
			sh.ceilings.push(limit);
			const float entered = mix.weight == 0.0F   ? sh.ceilings.tap(mix.from)
			                      : mix.weight == 1.0F ? sh.ceilings.tap(mix.to)
			                                           : std::max(sh.ceilings.tap(mix.from), sh.ceilings.tap(mix.to));
			const double scale = entered > now ? static_cast<double>(now) / entered : 1.0;
			// Written once every input of the frame is in its line and the frame's gain is known.
			for (std::size_t c = 0; c < ins.size(); ++c) {
				const double g = scale * (gains_[c] + sh.link * (linkedGain - gains_[c]));
				lowest = std::min(lowest, g);
				outs[c][i] = static_cast<float>(g) * mix.read(channels_[c].line);
			}
			if (fading && mix.weight == 1.0F) endFade(sh, ins.size());
		}
		io.meter<reduction>(-dsp::factorToDb(static_cast<float>(lowest)));
	}

private:
	/// A fade to a tap of `tap` frames begins this frame: the other slot of every detector primed for it.
	void primeFor(Shared& sh, std::size_t channels, std::size_t tap) noexcept {
		const std::size_t to = 1 - sh.sounding;
		sh.windows[to] = tap + 1;
		sh.linked.prime(to, tap, sh.linked.envelopes[sh.sounding].gain());
		for (std::size_t c = 0; c < channels; ++c) {
			Detector& own = channels_[c].own;
			own.prime(to, tap, own.envelopes[sh.sounding].gain());
		}
		sh.primed = true;
	}
	/// The fade ended on this frame: the new tap's slot sounds alone, its gain no higher than the lower of the two was,
	/// so the applied gain carries on with no step up.
	void endFade(Shared& sh, std::size_t channels) noexcept {
		const std::size_t to = 1 - sh.sounding;
		sh.linked.envelopes[to].lower(sh.linked.envelopes[sh.sounding].gain());
		for (std::size_t c = 0; c < channels; ++c) {
			Detector& own = channels_[c].own;
			own.envelopes[to].lower(own.envelopes[sh.sounding].gain());
		}
		sh.sounding = to;
		sh.primed = false;
	}

	dsp::ChannelStates<Shared>::View shared_;
	dsp::ChannelStates<Channel>::View channels_;
	std::size_t tap_;
	FrameClock clock_;
	std::uint32_t fadeFrames_;
	/// Each channel's own gain this frame. Derived within a frame, never signal state, so a code keeps its own.
	std::array<double, maxChannels> gains_{};
};

/// The shared block, made on the main loop: the linked detector, sounding `tap`, and a silent line of ceilings.
inline auto sharedMaker(const FrameClock& clock, std::size_t tap) {
	return [clock, tap](std::size_t) {
		return Shared{.linked = Detector(longestTapOf(clock)),
		              .taps = dsp::TapCrossfade(tap, fadeOf(clock)),
		              .ceilings = dsp::DelayLine(longestTapOf(clock))};
	};
}
/// Channel c's block, made on the main loop: a silent line long enough for the longest lookahead, and its detector.
inline auto channelMaker(const FrameClock& clock) {
	return [clock](std::size_t) {
		return Channel{.line = dsp::DelayLine(longestTapOf(clock)), .own = Detector(longestTapOf(clock))};
	};
}

struct Limiter {
	/// One block, what every channel shares: the linked detector, the tap and the link.
	dsp::ChannelStates<Shared> shared;
	/// A block per channel: its line and its own detector.
	dsp::ChannelStates<Channel> channels;

	static Members<spec> ports(const Checked& s) {
		const std::uint32_t n = s.get<channelsRow>();
		return {in(members(n)), out(members(n))};
	}

	/// `in` to `out` is a path of the lookahead's frames, so latency beyond either side reaches the other with the
	/// audio held (docs/writing-a-node-type.md#latency).
	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		const FrameClock clock(cx.format().rate);
		const std::size_t tap = framesOf(clock, s.get<lookaheadRow>());
		cx.declareLatency(in, out, Latency{static_cast<std::uint32_t>(tap), static_cast<std::uint32_t>(tap)});
		return cx.applied(LimiterCode(shared.create(1, sharedMaker(clock, tap)),
		                              channels.create(s.get<channelsRow>(), channelMaker(clock)), tap, clock));
	}
	/// A change of the lookahead or of the channel count: a code on the same lines and detectors reading the new tap,
	/// the kept channels' state carried, and the latency declared again at the commit point.
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
		const FrameClock clock(cx.format().rate);
		const std::size_t tap = framesOf(clock, now.get<lookaheadRow>());
		cx.declareLatency(in, out, Latency{static_cast<std::uint32_t>(tap), static_cast<std::uint32_t>(tap)});
		return cx.applied(LimiterCode(
			shared.change(1, 1, sharedMaker(clock, tap)),
			channels.change(old.get<channelsRow>(), now.get<channelsRow>(), channelMaker(clock)), tap, clock));
	}
};

} // namespace ear::nodes::limiter
