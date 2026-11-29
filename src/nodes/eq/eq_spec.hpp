// The "eq" node type's spec and class (docs/node-types.md#eq; docs/writing-a-node-type.md#the-class): a parametric
// equaliser of 1 to 8 bands in series, the same on every channel, every adjustment live but the channel count, which
// reshapes the node in place. Private to the type, shared by eq.cpp and its tests, which run it through
// ear::testing::TypeHarness<spec, Eq> by the same handles. In the type's own named namespace, never an unnamed one
// (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "ear/core/latency.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/dsp/svf.hpp"

namespace ear::nodes::eq {

inline constexpr std::uint32_t maxBands = 8;
using dsp::Response;

inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, 64, "channels"), 2u).shapesPorts().inPlace();
// The families' count row is live, so a band comes in or goes out with no new code (docs/node-types.md#eq).
inline constexpr auto bandsRow = setting::defaulted("bands", setting::number(1, maxBands, "bands"), 1u)
                                     .live(setting::step)
                                     .help("the bands that sound, from band 1; one added or removed fades over 20 ms");
inline constexpr auto typeRow = setting::indexed("type", bandsRow,
                                                 setting::choice<Response>({{"peak", Response::peak},
                                                                            {"lowShelf", Response::lowShelf},
                                                                            {"highShelf", Response::highShelf},
                                                                            {"lowPass", Response::lowPass},
                                                                            {"highPass", Response::highPass},
                                                                            {"notch", Response::notch},
                                                                            {"bandPass", Response::bandPass},
                                                                            {"allPass", Response::allPass}}),
                                                 Response::peak)
                                    .live(setting::step)
                                    .help("the band's response; a change crossfades over 20 ms");
inline constexpr auto freqRow =
	setting::indexed("freqHz", bandsRow,
                     setting::decimal(10.0, 24000.0, "Hz", {.decimals = 0, .taper = setting::Taper::log}), 1000.0)
		.live(setting::ramp(20))
		.help("the band's frequency; at or above half the graph rate it plays just below it");
inline constexpr auto gainRow =
	setting::indexed("gainDb", bandsRow, setting::decimal(-24.0, 24.0, "dB", {.decimals = 1}), 0.0)
		.live(setting::ramp(20))
		.help("the band's gain: read by peak, lowShelf and highShelf");
inline constexpr auto qRow =
	setting::indexed("q", bandsRow, setting::decimal(0.1, 24.0, {}, {.decimals = 3, .taper = setting::Taper::log}),
                     0.707)
		.live(setting::ramp(20))
		.help("the band's Q");

inline constexpr auto in = bank::input<"in">;
inline constexpr auto out = bank::output<"out">;

inline constexpr auto clamped = status::flag<"clamped">(writer::rt)
                                    .help("a band's frequency is at or above half the graph rate: it plays below it");

inline constexpr TypeSpec spec{.settings = SettingsTable<channelsRow, bandsRow, typeRow, freqRow, gainRow, qRow>{"eq"},
                               .banks = Banks<in, out>{},
                               .status = StatusTable<clamped>{}};
using Checked = CheckedOf<spec>;

/// A band's fades, what every channel shares: its weight between its input (0) and its response (`full`), and its
/// type with the fade from one to the next. Frames, not time, so a weight lands exactly on 0 and on full.
struct Band {
	std::uint32_t weight = 0;
	/// The response the main core plays.
	Response type = Response::peak;
	/// While `fading`: the response the other core plays, and the frames of the fade done.
	Response next = Response::peak;
	std::uint32_t faded = 0;
	bool fading = false;
	/// Which of a channel's two cores is the main one.
	std::uint8_t main = 0;
};

/// The bands' fades, kept by the instance and viewed by each code, so a code a reshape swaps in carries every fade on
/// sample for sample (docs/writing-a-node-type.md#state-across-a-change-and-a-start). A start brings it to rest: its
/// first block settles each band on the count and type it reads then.
struct Bands {
	std::array<Band, maxBands> band{};
	bool atRest = true;
	void reset() noexcept { atRest = true; }
};

/// One channel's filters: two cores per band, the main one and the one a type fade fades to.
struct Channel {
	std::array<std::array<dsp::Svf, 2>, maxBands> cores{};
	void reset() noexcept {
		for (auto& pair : cores)
			for (dsp::Svf& core : pair) core.reset();
	}
};

/// 20 ms in frames at the graph rate, rounded to the nearest, at least 1: a band's fade in or out, and a type's fade.
inline std::uint32_t fadeFramesAt(const FrameClock& clock) noexcept {
	return static_cast<std::uint32_t>(std::max<std::int64_t>(1, clock.framesNearest(std::chrono::milliseconds{20})));
}

/// The frequency's cycles per frame plays above dsp::maxCycles: tuned just below half the rate.
inline bool clampedAt(const FrameClock& clock, double hertz) noexcept {
	return clock.cyclesPerFrame(hertz) > dsp::maxCycles;
}

/// One live member's view, or none: what forSegments cuts pieces by, so a band that does not sound cuts none.
struct Gated {
	const Smoothed* view = nullptr;
	std::uint64_t steadyFrom() const noexcept { return view != nullptr ? view->steadyFrom() : 0; }
};

class EqCode {
public:
	/// Retuned per piece of at most this many frames while a frequency, gain or Q ramps
	/// (docs/writing-a-node-type.md#filters).
	static constexpr std::uint32_t piece = 32;
	/// Frames whose fade weights are worked out at once: 8 bands of 64 floats each, twice, on the stack.
	static constexpr std::uint32_t chunk = 64;

	EqCode(dsp::ChannelStates<Bands>::View bands, dsp::ChannelStates<Channel>::View channels, FrameClock clock) noexcept
		: bands_(std::move(bands)), channels_(std::move(channels)), clock_(clock), full_(fadeFramesAt(clock)) {}

	void prepare(const AudioFormat&) noexcept {
		bands_.prepare();
		channels_.prepare();
	}
	void release() noexcept {
		bands_.release();
		channels_.release();
	}

	void process(Io<spec> io, const GraphCycle&) noexcept {
		const auto ins = io[in];
		const auto outs = io[out];
		Bands& shared = bands_[0];
		const std::uint32_t count = io.count<typeRow>();
		const auto freqs = paramsOf<freqRow>(io);
		const auto gains = paramsOf<gainRow>(io);
		const auto qs = paramsOf<qRow>(io);

		if (shared.atRest) {
			for (std::uint32_t k = 0; k < maxBands; ++k)
				shared.band[k] = Band{.weight = k < count ? full_ : 0, .type = io.param<typeRow>(k).value()};
			shared.atRest = false;
		}

		// Each band's targets, compared with its own state each block rather than read from a step's edge, so a step a
		// code swapped in mid-fade is taken from where the fades are, never from Stepped's before
		// (docs/writing-a-node-type.md#state-across-a-change-and-a-start).
		std::array<bool, maxBands> sounds{};
		bool anyClamped = false;
		for (std::uint32_t k = 0; k < maxBands; ++k) {
			Band& band = shared.band[k];
			const bool on = k < count;
			const Response wanted = io.param<typeRow>(k).value();
			if (band.weight == 0) {
				// A band that does not sound takes its type at once, with nothing to fade; one that comes in starts from
				// rest, never from the state it held when it was last on, possibly minutes ago.
				band.type = wanted;
				band.fading = false;
				if (!on) continue;
				for (std::size_t c = 0; c < channels_.size(); ++c)
					for (dsp::Svf& core : channels_[c].cores[k]) core.reset();
			}
			sounds[k] = true;
			// A type fade in flight finishes first: a newer type waits for it, the latest winning.
			if (!band.fading && wanted != band.type) {
				band.next = wanted;
				band.faded = 0;
				band.fading = true;
				// Every response is a mix of one core's outputs, so the new core seeded with the old one's state starts
				// warm (docs/writing-a-node-type.md#filters).
				for (std::size_t c = 0; c < channels_.size(); ++c) {
					auto& cores = channels_[c].cores[k];
					cores[band.main ^ 1U].seed(cores[band.main].state());
				}
			}
			// From the row's target, never its ramped frames, so it changes only when a value set crosses the bound.
			if (on && clampedAt(clock_, freqs[k].target())) anyClamped = true;
		}
		io.set<clamped>(anyClamped);

		// Only the bands that sound cut pieces: one that is off and ramping costs nothing.
		std::array<Gated, 3 * maxBands> gated{};
		for (std::uint32_t k = 0; k < maxBands; ++k) {
			if (!sounds[k]) continue;
			gated[3 * k] = {&freqs[k]};
			gated[3 * k + 1] = {&gains[k]};
			gated[3 * k + 2] = {&qs[k]};
		}
		const auto run = [&](std::uint32_t begin, std::uint32_t end) {
			std::array<Tuning, maxBands> tunings{};
			const std::uint32_t at = begin + (end - begin - 1) / 2; // the piece's middle frame
			for (std::uint32_t k = 0; k < maxBands; ++k) {
				if (!sounds[k]) continue;
				const Band& band = shared.band[k];
				tunings[k].main = tune(2 * k, band.type, freqs[k][at], qs[k][at], gains[k][at]);
				if (band.fading) tunings[k].next = tune(2 * k + 1, band.next, freqs[k][at], qs[k][at], gains[k][at]);
			}
			for (std::uint32_t from = begin; from < end; from += chunk)
				playChunk(ins, outs, shared, sounds, count, tunings, from, std::min(end, from + chunk));
		};
		[&]<std::size_t... V>(std::index_sequence<V...>) {
			forSegments(io.frames(), piece, run, gated[V]...);
		}(std::make_index_sequence<3 * maxBands>{});
	}

private:
	struct Tuning {
		dsp::SvfCoefficients main;
		dsp::SvfCoefficients next;
	};
	/// The last tuning worked out for a band's main (slot 2k) or next (2k + 1) response, so a steady band costs no tan
	/// once its rows hold still. Derived, never signal state, so a code keeps its own.
	struct Tuned {
		Response response = Response::peak;
		float hertz = -1.0F, q = 0.0F, gainDb = 0.0F;
		dsp::SvfCoefficients coefficients;
	};

	template <const auto& Family> static std::array<Smoothed, maxBands> paramsOf(const Io<spec>& io) noexcept {
		return [&]<std::size_t... K>(std::index_sequence<K...>) {
			return std::array<Smoothed, maxBands>{io.template param<Family>(K)...};
		}(std::make_index_sequence<maxBands>{});
	}

	dsp::SvfCoefficients tune(std::size_t slot, Response response, float hertz, float q, float gainDb) noexcept {
		Tuned& tuned = tuned_[slot];
		if (tuned.response != response || tuned.hertz != hertz || tuned.q != q || tuned.gainDb != gainDb)
			tuned = {.response = response,
			         .hertz = hertz,
			         .q = q,
			         .gainDb = gainDb,
			         .coefficients = dsp::svfCoefficients(response, clock_.cyclesPerFrame(hertz), q, gainDb)};
		return tuned.coefficients;
	}

	/// Frames [from, to) of every channel through the bands that sound, in series. A band's output is its input plus
	/// its weight times (its response minus its input); while its type fades, its response is the old core's plus the
	/// fade's weight times (the new core's minus the old's). Frame i of a fade is its (i + 1)th step, as a ramp's is
	/// (docs/writing-a-node-type.md#live-rows).
	void playChunk(std::span<const std::span<const float>> ins, std::span<const std::span<float>> outs, Bands& shared,
	               const std::array<bool, maxBands>& sounds, std::uint32_t count, std::array<Tuning, maxBands>& tunings,
	               std::uint32_t from, std::uint32_t to) noexcept {
		const std::uint32_t frames = to - from;
		std::array<float, maxBands * chunk> weights{};
		std::array<float, maxBands * chunk> fades{};
		for (std::uint32_t k = 0; k < maxBands; ++k) {
			if (!sounds[k]) continue;
			Band& band = shared.band[k];
			const bool on = k < count;
			for (std::uint32_t i = 0; i < frames; ++i) {
				if (on && band.weight < full_) ++band.weight;
				else if (!on && band.weight > 0) --band.weight;
				weights[k * chunk + i] = static_cast<float>(static_cast<double>(band.weight) / full_);
				if (band.fading && band.faded < full_) ++band.faded;
				fades[k * chunk + i] = band.fading ? static_cast<float>(static_cast<double>(band.faded) / full_) : 0.0F;
			}
		}
		for (std::size_t c = 0; c < outs.size(); ++c) {
			const float* const source = ins[c].data() + from;
			float* const sink = outs[c].data() + from;
			if (sink != source) std::copy_n(source, frames, sink);
			auto& cores = channels_[c].cores;
			for (std::uint32_t k = 0; k < maxBands; ++k) {
				if (!sounds[k]) continue;
				const Band& band = shared.band[k];
				dsp::Svf& main = cores[k][band.main];
				dsp::Svf& next = cores[k][band.main ^ 1U];
				const float* const weight = weights.data() + k * chunk;
				const float* const fade = fades.data() + k * chunk;
				if (band.fading) {
					for (std::uint32_t i = 0; i < frames; ++i) {
						const float x = sink[i];
						const float old = main.process(tunings[k].main, x);
						const float response = old + fade[i] * (next.process(tunings[k].next, x) - old);
						sink[i] = x + weight[i] * (response - x);
					}
				} else {
					for (std::uint32_t i = 0; i < frames; ++i) {
						const float x = sink[i];
						sink[i] = x + weight[i] * (main.process(tunings[k].main, x) - x);
					}
				}
			}
		}
		// A type fade that ended in this chunk hands over: the new core is the main one from the next frame.
		for (std::uint32_t k = 0; k < maxBands; ++k) {
			Band& band = shared.band[k];
			if (!sounds[k] || !band.fading || band.faded < full_) continue;
			band.type = band.next;
			band.main ^= 1U;
			band.fading = false;
			tunings[k].main = tunings[k].next;
		}
	}

	dsp::ChannelStates<Bands>::View bands_;
	dsp::ChannelStates<Channel>::View channels_;
	FrameClock clock_;
	std::uint32_t full_;
	std::array<Tuned, 2 * maxBands> tuned_{};
};

struct Eq {
	/// One block, what every channel shares: the bands' weights and type fades.
	dsp::ChannelStates<Bands> bands;
	/// A block per channel: its bands' cores.
	dsp::ChannelStates<Channel> channels;

	static Members<spec> ports(const Checked& s) {
		return {in(members(s.get<channelsRow>())), out(members(s.get<channelsRow>()))};
	}

	/// `in` to `out` is a path with no delay, so the code is no latency barrier (docs/writing-a-node-type.md#latency).
	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		cx.declareLatency(in, out, Latency{0, 0});
		return cx.applied(EqCode(bands.create(1, [](std::size_t) { return Bands{}; }),
		                         channels.create(s.get<channelsRow>(), [](std::size_t) { return Channel{}; }),
		                         FrameClock(cx.format().rate)));
	}
	/// Called only for a change of channels, its one row that is not live: a code for the new ports on the same bands
	/// and the kept channels' cores, so every filter and fade carries on across the swap. It declares no latency, so
	/// the configuration's path stays.
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
		return cx.applied(EqCode(
			bands.change(1, 1, [](std::size_t) { return Bands{}; }),
			channels.change(old.get<channelsRow>(), now.get<channelsRow>(), [](std::size_t) { return Channel{}; }),
			FrameClock(cx.format().rate)));
	}
};

} // namespace ear::nodes::eq
