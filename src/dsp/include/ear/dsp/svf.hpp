// A state-variable filter in its topology-preserving (TPT) form with the RBJ Audio EQ Cookbook's eight responses, a
// first-order TPT section, and cascades of either (docs/architecture.md#packages): what a tone type keeps per channel in
// its instance (docs/writing-a-node-type.md#state-across-a-change-and-a-start). Its coefficients may change every piece
// of a block while its state carries on, so a ramped frequency, gain or Q is retuned per piece of at most 32 frames and
// stays stable (docs/writing-a-node-type.md#filters). Every call is realtime-safe: no allocation, no lock, noexcept;
// working out coefficients costs a tan and an exp2.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ear::dsp {

/// The cookbook's responses (docs/writing-a-node-type.md#filters). `bandPass` is its constant 0 dB peak form.
enum class Response : std::uint8_t { peak, lowShelf, highShelf, lowPass, highPass, notch, bandPass, allPass };

/// The highest and lowest frequency a filter is tuned to, as cycles per frame (a frequency over the graph's rate,
/// FrameClock::cyclesPerFrame): one at or above half the rate has no response and is tuned just below it, one at or
/// below 0 just above it. A type that says so compares its frequency's cycles with `maxCycles`.
inline constexpr double maxCycles = 0.499;
inline constexpr double minCycles = 1e-6;
/// The lowest Q a filter is tuned to; a lower one (or none) is tuned there.
inline constexpr double minQ = 0.01;

/// One tuning of a TPT state-variable filter: the core's (a1 to a3, from its frequency and damping) and the mix of the
/// core's three outputs that makes the response (m0 the input, m1 the band, m2 the low).
struct SvfCoefficients {
	double a1 = 1.0, a2 = 0.0, a3 = 0.0;
	double m0 = 1.0, m1 = 0.0, m2 = 0.0;
};

/// The cookbook's `response` at `cycles` (frequency over the graph's rate, clamped to minCycles..maxCycles), `q`
/// (at least minQ) and `gainDb` (read by peak and the shelves alone): the bilinear transform of its analog prototype
/// with the frequency prewarped, so the magnitude and phase at every frequency are the cookbook biquad's.
SvfCoefficients svfCoefficients(Response response, double cycles, double q, double gainDb = 0.0) noexcept;

/// A core's state: its two integrators' (Simper's ic1eq and ic2eq). Every response of a core is a mix of the same
/// state, so a core of one response seeded with another's state at the same frequency and damping plays on as if it
/// had always been that response.
struct SvfState {
	double ic1 = 0.0;
	double ic2 = 0.0;
	friend bool operator==(const SvfState&, const SvfState&) = default;
};

/// One channel's TPT state-variable filter. It holds only its state, so a code may retune it every piece: the
/// coefficients are the caller's, passed to each call.
class Svf {
public:
	/// One sample through it.
	float process(const SvfCoefficients& c, float x) noexcept {
		const double v0 = x;
		const double v3 = v0 - s_.ic2;
		const double v1 = c.a1 * s_.ic1 + c.a2 * v3;
		const double v2 = s_.ic2 + c.a2 * s_.ic1 + c.a3 * v3;
		s_.ic1 = 2.0 * v1 - s_.ic1;
		s_.ic2 = 2.0 * v2 - s_.ic2;
		return static_cast<float>(c.m0 * v0 + c.m1 * v1 + c.m2 * v2);
	}
	/// A piece through it: `out` may be `in` (in place); both the same length.
	void process(const SvfCoefficients& c, std::span<const float> in, std::span<float> out) noexcept {
		for (std::size_t i = 0; i < in.size(); ++i) out[i] = process(c, in[i]);
	}
	/// Its state now, to seed another core.
	SvfState state() const noexcept { return s_; }
	/// Plays on from `state` (another core's).
	void seed(SvfState state) noexcept { s_ = state; }
	/// To rest: both integrators 0.
	void reset() noexcept { s_ = {}; }

private:
	SvfState s_{};
};

/// One tuning of a first-order TPT section: its integrator's gain, g / (1 + g), and the mix of its low and high
/// outputs.
struct OnePoleCoefficients {
	double gain = 0.0;
	double low = 1.0;
	double high = 0.0;
};

/// A first-order low-pass (`highPass` false) or high-pass at `cycles`, clamped as svfCoefficients clamps: the bilinear
/// transform of 1 / (1 + s) or s / (1 + s), prewarped.
OnePoleCoefficients onePoleCoefficients(bool highPass, double cycles) noexcept;

/// One channel's first-order TPT section, holding only its integrator's state.
class OnePole {
public:
	float process(const OnePoleCoefficients& c, float x) noexcept {
		const double v = (x - s_) * c.gain;
		const double low = v + s_;
		s_ = low + v;
		return static_cast<float>(c.low * low + c.high * (x - low));
	}
	double state() const noexcept { return s_; }
	void seed(double state) noexcept { s_ = state; }
	void reset() noexcept { s_ = 0.0; }

private:
	double s_ = 0.0;
};

/// Up to N sections of one kind (Svf or OnePole) in series, one channel's: each call runs as many as it is given
/// coefficients for (the first that many, in order), so one cascade plays every order up to N.
template <class Section, std::size_t N> class Cascade {
public:
	template <class Coefficients> float process(std::span<const Coefficients> c, float x) noexcept {
		for (std::size_t i = 0; i < c.size() && i < N; ++i) x = sections_[i].process(c[i], x);
		return x;
	}
	Section& section(std::size_t i) noexcept { return sections_[i]; }
	const Section& section(std::size_t i) const noexcept { return sections_[i]; }
	void reset() noexcept {
		for (Section& s : sections_) s.reset();
	}

private:
	std::array<Section, N> sections_{};
};

} // namespace ear::dsp
