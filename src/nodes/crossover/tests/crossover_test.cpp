// The "crossover" node type through its type harness, by the handles its spec declares (crossover_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every claim is read from the audio
// its code writes: each output's response and their sum's from the node's impulse responses, a change of slope against
// a model of ear_dsp's split with the weights docs/node-types.md#crossover gives, each output's level through a fade
// from the sine it plays, and no click as a bounded step from one frame to the next. What holds for every type
// together is test/nodes/'s.
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "catch2/catch.hpp"
#include "crossover_spec.hpp"
#include "ear/core/latency.hpp"
#include "ear/dsp/linkwitz_riley.hpp"
#include "ear/nodes/crossover.hpp"
#include "ear/testing/type_harness.hpp"

namespace {
namespace xo = ear::nodes::crossover;
using Harness = ear::testing::TypeHarness<xo::spec, xo::Crossover>;
using ear::NodeSettings;
using ear::dsp::Slope;
using Complex = std::complex<double>;

constexpr double pi = std::numbers::pi;
constexpr double rate = 48000.0;
constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};
/// 50 ms at 48 kHz: a change of slope's fade.
constexpr std::uint32_t full = 2400;
/// 20 ms at 48 kHz: a frequency's ramp.
constexpr std::uint32_t ramp = 960;
const ear::FrameClock clock48k(ear::SampleRate::fixed<48000>());
constexpr std::array<Slope, 3> everySlope{Slope::lr2, Slope::lr4, Slope::lr8};

const char* name(Slope slope) { return slope == Slope::lr2 ? "lr2" : (slope == Slope::lr4 ? "lr4" : "lr8"); }
int order(Slope slope) { return slope == Slope::lr2 ? 1 : (slope == Slope::lr4 ? 2 : 4); }

/// The analog Butterworth polynomial of order n at s, from its poles.
Complex butterworth(int n, Complex s) {
	Complex b = 1.0;
	for (int k = 0; k < n; ++k) b *= s - std::polar(1.0, pi * (2.0 * k + n + 1.0) / (2.0 * n));
	return b;
}
/// s at `hz` for a split at `fc`, prewarped.
Complex sAt(double fc, double hz) { return {0.0, std::tan(pi * hz / rate) / std::tan(pi * fc / rate)}; }
/// Each output's response as docs/node-types.md#crossover gives it: a Butterworth squared, lr2's high negated.
Complex lowWanted(Slope slope, double fc, double hz) {
	const Complex b = butterworth(order(slope), sAt(fc, hz));
	return 1.0 / (b * b);
}
Complex highWanted(Slope slope, double fc, double hz) {
	const Complex s = sAt(fc, hz);
	const Complex h = std::pow(s, order(slope)) / butterworth(order(slope), s);
	return slope == Slope::lr2 ? -(h * h) : h * h;
}

double db(Complex h) { return 20.0 * std::log10(std::abs(h)); }

/// The response at `hz` read from an impulse response: its discrete-time Fourier transform there.
Complex measured(const std::vector<float>& ir, double hz) {
	const double w = 2.0 * pi * hz / rate;
	Complex sum = 0.0;
	for (std::size_t n = 0; n < ir.size(); ++n) sum += static_cast<double>(ir[n]) * std::polar(1.0, -w * n);
	return sum;
}

/// A running node with `settings`, past the start's 5 ms fade-in, its inputs silent so far.
void running(Harness& h, const NodeSettings& settings) {
	REQUIRE_FALSE(h.parse(settings));
	h.add();
	h.blockReady();
	if (h.phase() != "running") h->completeBarrier(); // autoComplete off: the start's drive
	REQUIRE(h.phase() == "running");
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(xo::low) == 1.0F);
	REQUIRE(h.lastFadeGain(xo::high) == 1.0F);
}

using Frames = std::vector<std::vector<float>>;
/// Every channel's frames of both outputs.
struct Split {
	Frames low;
	Frames high;
	friend bool operator==(const Split&, const Split&) = default;
};

/// Feeds every input channel `signal(c, n)`, n counted from the node's first fed frame, in blocks of `block`, and keeps
/// every output channel's frames.
class Player {
public:
	explicit Player(Harness& h) : h_(h) {}
	template <class Signal> Split play(std::uint32_t total, Signal signal, std::uint32_t block = 120) {
		const std::size_t channels = h_->ports().inputs().size();
		Split split{Frames(channels), Frames(channels)};
		for (std::uint32_t done = 0; done < total; done += block) {
			const std::uint32_t size = std::min(block, total - done);
			for (std::size_t c = 0; c < channels; ++c) {
				const std::span<float> input = h_.input(xo::in, c);
				for (std::uint32_t i = 0; i < size; ++i) input[i] = signal(c, at_ + i);
			}
			h_.process(size);
			for (std::size_t c = 0; c < channels; ++c) {
				const std::span<const float> l = h_.output(xo::low, c);
				const std::span<const float> hi = h_.output(xo::high, c);
				split.low[c].insert(split.low[c].end(), l.begin(), l.begin() + size);
				split.high[c].insert(split.high[c].end(), hi.begin(), hi.begin() + size);
			}
			at_ += size;
		}
		return split;
	}
	std::uint64_t at() const noexcept { return at_; }

private:
	Harness& h_;
	std::uint64_t at_ = 0;
};

/// A sine of `amplitude` at `hz` on every channel.
auto sine(double hz, double amplitude) {
	return [=](std::size_t, std::uint64_t n) {
		return static_cast<float>(amplitude * std::sin(2.0 * pi * hz * static_cast<double>(n) / rate));
	};
}
/// A sum of sines at `a` and `b` Hz, each of `amplitude`.
auto twoSines(double a, double b, double amplitude) {
	return [=](std::size_t, std::uint64_t n) {
		const double t = static_cast<double>(n) / rate;
		return static_cast<float>(amplitude * (std::sin(2.0 * pi * a * t) + std::sin(2.0 * pi * b * t)));
	};
}
/// Repeatable white noise of peak 1, a stream per channel.
float noise(std::size_t c, std::uint64_t n) {
	std::uint32_t state = static_cast<std::uint32_t>(n * 2654435761U + c * 40503U + 12345U);
	state = state * 1664525U + 1013904223U;
	return static_cast<float>(state >> 8) / static_cast<float>(1U << 23) - 1.0F;
}

/// Appends channel 1's frames of `more`, kept by value: a range-for over a member of a temporary would outlive it.
void append(std::vector<float>& to, const std::vector<float>& more) { to.insert(to.end(), more.begin(), more.end()); }
std::vector<float> sum(const std::vector<float>& a, const std::vector<float>& b) {
	std::vector<float> s(a.size());
	for (std::size_t i = 0; i < a.size(); ++i) s[i] = a[i] + b[i];
	return s;
}

/// The largest step from one frame to the next, starting from `before`.
float largestStep(std::span<const float> frames, float before) {
	float largest = 0.0F;
	for (const float sample : frames) {
		largest = std::max(largest, std::abs(sample - before));
		before = sample;
	}
	return largest;
}
/// The most a sine of peak `amplitude` at `hz` steps in a frame.
double sineStep(double hz, double amplitude) { return 2.0 * std::sin(pi * hz / rate) * amplitude; }

/// The amplitude of the sine at `hz` in frames [from, from + frames): its Fourier component there, over whole periods.
double amplitudeAt(std::span<const float> y, double hz, std::size_t from, std::size_t frames) {
	const double w = 2.0 * pi * hz / rate;
	Complex acc = 0.0;
	for (std::size_t n = from; n < from + frames; ++n) acc += static_cast<double>(y[n]) * std::polar(1.0, -w * n);
	return 2.0 * std::abs(acc) / static_cast<double>(frames);
}

/// The split as docs/node-types.md#crossover says it plays, on ear_dsp's own LinkwitzRiley: every slope run on every
/// frame, each output the weighted sum, the target's weight rising by 1/full a frame and the others falling in
/// proportion, so they sum to 1.
struct Model {
	std::array<ear::dsp::LinkwitzRiley, 3> splits{};
	std::array<ear::dsp::LinkwitzRileyCoefficients, 3> tuning{};
	std::array<double, 3> weight{};
	std::size_t target = 0;

	Model(double fc, Slope settled) {
		for (std::size_t s = 0; s < 3; ++s)
			tuning[s] = ear::dsp::linkwitzRiley(everySlope[s], clock48k.cyclesPerFrame(static_cast<float>(fc)));
		target = static_cast<std::size_t>(settled);
		weight[target] = 1.0;
	}
	ear::dsp::Split play(float x) {
		if (weight[target] < 1.0) {
			const double before = weight[target];
			weight[target] = before + 1.0 / full;
			if (weight[target] >= 1.0 - 1e-12) {
				weight = {};
				weight[target] = 1.0;
			} else {
				for (std::size_t s = 0; s < 3; ++s)
					if (s != target) weight[s] *= (1.0 - weight[target]) / (1.0 - before);
			}
		}
		ear::dsp::Split out;
		for (std::size_t s = 0; s < 3; ++s) {
			const ear::dsp::Split one = splits[s].process(tuning[s], x);
			out.low += static_cast<float>(weight[s]) * one.low;
			out.high += static_cast<float>(weight[s]) * one.high;
		}
		return out;
	}
};

/// Frames equal `want` within `margin`, frame by frame.
void requireEqual(const std::vector<float>& got, const std::vector<float>& want, float margin = 1e-6F) {
	REQUIRE(got.size() == want.size());
	for (std::size_t i = 0; i < got.size(); ++i) {
		INFO("frame " << i);
		REQUIRE(std::abs(got[i] - want[i]) <= margin);
	}
}

bool told(Harness& h, ear::NodePhase phase) {
	return std::ranges::any_of(h->healths(), [&](const ear::NodeHealth& one) { return one.phase == phase; });
}
bool clampedNow(const Harness& h) { return std::get<bool>(h.status<xo::clamped>()); }
std::size_t clampedChanges(const Harness& h) {
	return static_cast<std::size_t>(std::ranges::count_if(
		h.statusRecord(), [](const ear::testing::SeenStatus& seen) { return seen.field == "clamped" && !seen.reset; }));
}

/// The node's impulse responses on low.1 and high.1 over `frames`, from a node settled on silence.
Split impulseResponse(const NodeSettings& settings, std::uint32_t frames = 1U << 16) {
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	return player.play(frames, [](std::size_t, std::uint64_t n) { return n == 0 ? 1.0F : 0.0F; }, 256);
}

std::vector<double> logSteps(double from, double to, std::size_t steps) {
	std::vector<double> values;
	for (std::size_t s = 0; s <= steps; ++s)
		values.push_back(from * std::pow(to / from, static_cast<double>(s) / static_cast<double>(steps)));
	return values;
}

} // namespace

TEST_CASE("Crossover declares in, low and high by channels, freqHz and slope live", "[crossover]") {
	CHECK(ear::nodes::makeCrossoverNodeType()->name() == "crossover");
	Harness h;
	REQUIRE_FALSE(h.parse(NodeSettings::object()));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2"});
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"low.1", "low.2", "high.1", "high.2"});
	REQUIRE_FALSE(h.parse({{"channels", 64}}));
	CHECK(h->ports().inputs().size() == 64);
	CHECK(h->ports().outputs().size() == 128);

	const auto type = ear::nodes::makeCrossoverNodeType();
	CHECK(type->changeOf("channels") == ear::setting::Change::inPlace);
	CHECK(type->changeOf("freqHz") == ear::setting::Change::live);
	CHECK(type->changeOf("slope") == ear::setting::Change::live);
}

TEST_CASE("At every slope low plus high is flat within 0.01 dB from 20 Hz to 20 kHz, each output down 6 dB at the "
          "frequency, a Butterworth squared, and lr2's high inverted",
          "[crossover]") {
	for (const Slope slope : everySlope) {
		for (const double fc : {80.0, 1000.0, 5000.0}) {
			INFO(name(slope) << " at " << fc << " Hz");
			const Split ir = impulseResponse({{"channels", 1}, {"freqHz", fc}, {"slope", name(slope)}});
			const std::vector<float> both = sum(ir.low[0], ir.high[0]);
			for (const double hz : logSteps(20.0, 20000.0, 40)) {
				INFO(hz << " Hz");
				CHECK(std::abs(db(measured(both, hz))) <= 0.01);
			}
			CHECK(std::abs(db(measured(ir.low[0], fc)) - 20.0 * std::log10(0.5)) <= 0.01);
			CHECK(std::abs(db(measured(ir.high[0], fc)) - 20.0 * std::log10(0.5)) <= 0.01);
			// Each output's complex response, its sign included, at an octave and two either side.
			for (const double hz : {fc / 4.0, fc / 2.0, 2.0 * fc, 4.0 * fc}) {
				if (hz >= 20000.0) continue;
				INFO(hz << " Hz");
				CHECK(std::abs(measured(ir.low[0], hz) - lowWanted(slope, fc, hz)) <= 1e-4);
				CHECK(std::abs(measured(ir.high[0], hz) - highWanted(slope, fc, hz)) <= 1e-4);
			}
		}
	}
	// Far above the frequency lr2's high is the input negated, lr4's and lr8's the input itself.
	for (const Slope slope : everySlope) {
		const Split ir = impulseResponse({{"channels", 1}, {"freqHz", 200.0}, {"slope", name(slope)}});
		const Complex far = measured(ir.high[0], 10000.0);
		CHECK((slope == Slope::lr2 ? far.real() < -0.99 : far.real() > 0.99));
	}
}

TEST_CASE("Crossover declares in to low and in to high, and an impulse leaves on its own frame",
          "[crossover][latency]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const ear::LatencyPlan& plan = h->latencyPlan();
	CHECK(plan.pairs == std::vector<ear::BankPair>{{"in", "low"}, {"in", "high"}});
	REQUIRE(plan.onPair.size() == 2);
	for (const auto& [pair, delay] : plan.onPair) CHECK(delay == ear::Delay{ear::Latency{0, 0}});
	CHECK(plan.onBank.empty());
	CHECK(plan.beyond.empty());

	const ear::Ports& ports = h->ports();
	std::vector<std::optional<ear::Latency>> inputPeers(ports.inputs().size());
	std::vector<std::optional<ear::Latency>> outputPeers(ports.outputs().size());
	// Beyond low.1 256 frames, beyond high.2 512: in is told both, side by side.
	outputPeers[0] = ear::Latency{256, 256};
	outputPeers[3] = ear::Latency{512, 512};
	inputPeers[0] = ear::Latency{480, 480};
	const ear::LatencyFacts facts = ear::workOut(ports, plan, inputPeers, outputPeers);
	REQUIRE(facts.told.size() == 6);
	CHECK(facts.told[0] == ear::Latency{256, 512});
	CHECK(facts.told[1] == ear::Latency{256, 512});
	for (std::size_t p = 2; p < 6; ++p) CHECK(facts.told[p] == ear::Latency{480, 480});

	h.input(xo::in, 0)[100] = 1.0F;
	h.process();
	const std::span<const float> l = h.output(xo::low, 0);
	const std::span<const float> hi = h.output(xo::high, 0);
	for (std::size_t i = 0; i < 100; ++i) {
		INFO(i);
		CHECK(l[i] == 0.0F);
		CHECK(hi[i] == 0.0F);
	}
	CHECK(l[100] + hi[100] > 0.5F); // a filter's phase, no held audio: the sum is mostly the impulse itself
}

TEST_CASE("A change of slope crossfades both outputs over 50 ms, every slope having run, then plays the new slope "
          "exactly",
          "[crossover]") {
	constexpr double fc = 1000.0;
	const auto input = twoSines(300.0, 3000.0, 0.25);
	Harness h({.format = format});
	Harness always({.format = format});
	running(h, {{"channels", 1}, {"freqHz", fc}, {"slope", "lr4"}});
	running(always, {{"channels", 1}, {"freqHz", fc}, {"slope", "lr8"}});
	Player player(h);
	Player alwaysPlayer(always);
	Model model(fc, Slope::lr4);
	std::vector<float> wantLow, wantHigh;
	const auto modelOver = [&](std::uint64_t from, std::uint32_t frames) {
		for (std::uint32_t i = 0; i < frames; ++i) {
			const ear::dsp::Split s = model.play(input(0, from + i));
			wantLow.push_back(s.low);
			wantHigh.push_back(s.high);
		}
	};
	Split got = player.play(4800, input);
	alwaysPlayer.play(4800, input);
	modelOver(0, 4800);

	h.live<xo::slopeRow>(Slope::lr8);
	model.target = 2;
	const Split fade = player.play(full, input);
	const Split alwaysFade = alwaysPlayer.play(full, input);
	modelOver(4800, full);
	CHECK(model.weight[2] == 1.0); // landed on the fade's last frame
	append(got.low[0], fade.low[0]);
	append(got.high[0], fade.high[0]);
	const Split after = player.play(4800, input);
	const Split alwaysAfter = alwaysPlayer.play(4800, input);
	modelOver(4800 + full, 4800);
	append(got.low[0], after.low[0]);
	append(got.high[0], after.high[0]);
	requireEqual(got.low[0], wantLow);
	requireEqual(got.high[0], wantHigh);
	// The fade ends on its 2400th frame: from there it is the lr8 split exactly, one that had always played.
	CHECK(after == alwaysAfter);
	CHECK(fade.low[0].back() == alwaysFade.low[0].back());
	CHECK(fade.high[0].back() == alwaysFade.high[0].back());

	// No click: a frame steps no further than the louder slope's sines plus the fade's 1/2400 of both.
	const double most = 0.25 * 2.0 * 1.05;
	CHECK(largestStep(fade.low[0], got.low[0][4799]) <= sineStep(3000.0, most) + 2.0 * most / full);
	CHECK(largestStep(fade.high[0], got.high[0][4799]) <= sineStep(3000.0, most) + 2.0 * most / full);
}

TEST_CASE("A step of slope mid-fade turns the weights around from where they are, and a third keeps them summing to 1",
          "[crossover]") {
	constexpr double fc = 1000.0;
	const auto input = [](std::size_t c, std::uint64_t n) { return 0.5F * noise(c, n); };
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"freqHz", fc}, {"slope", "lr4"}});
	Player player(h);
	Model model(fc, Slope::lr4);
	std::vector<float> got, want;
	const auto both = [&](std::uint32_t frames) {
		const std::uint64_t from = player.at();
		const Split s = player.play(frames, input);
		append(got, s.low[0]);
		append(got, s.high[0]);
		std::vector<float> l, hi;
		for (std::uint32_t i = 0; i < frames; ++i) {
			const ear::dsp::Split m = model.play(input(0, from + i));
			l.push_back(m.low);
			hi.push_back(m.high);
		}
		append(want, l);
		append(want, hi);
	};
	both(2400);

	// lr4 → lr8, and back to lr4 halfway: lr4 rises from 0.5, landing 1200 frames on.
	h.live<xo::slopeRow>(Slope::lr8);
	model.target = 2;
	both(1200);
	CHECK(std::abs(model.weight[1] - 0.5) <= 1e-9);
	h.live<xo::slopeRow>(Slope::lr4);
	model.target = 1;
	both(1080);
	CHECK(model.weight[1] < 1.0);
	both(120);
	CHECK(model.weight[1] == 1.0);
	CHECK(model.weight[2] == 0.0);

	// lr4 → lr8, then lr2 halfway: lr2 rises from 0 over 2400 frames, lr4 and lr8 falling from a half each in
	// proportion, so the three sum to 1 on every frame.
	h.live<xo::slopeRow>(Slope::lr8);
	model.target = 2;
	both(1200);
	h.live<xo::slopeRow>(Slope::lr2);
	model.target = 0;
	for (int block = 0; block < 20; ++block) {
		both(120);
		CHECK(std::abs(model.weight[0] + model.weight[1] + model.weight[2] - 1.0) <= 1e-9);
		CHECK(std::abs(model.weight[1] - model.weight[2]) <= 1e-9);
	}
	CHECK(model.weight[0] == 1.0);
	both(2400);
	requireEqual(got, want);
}

namespace {

/// Each output's level through a fade from `from` to `to` at fc 1 kHz, period by period of a sine at `hz` (each a
/// whole number of periods): the most it falls below the lower of the two slopes' steady levels, in dB, and the most
/// it rises above the higher; and the lowest level it reaches over the steady, in dB.
struct Through {
	double below = 0.0;
	double above = 0.0;
	double lowest = 0.0;
};
Through levelThrough(Slope from, Slope to, bool lowOutput, double hz, std::size_t window) {
	constexpr double fc = 1000.0;
	constexpr double amplitude = 0.25;
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"freqHz", fc}, {"slope", name(from)}});
	Player player(h);
	player.play(48000, sine(hz, amplitude));
	h.live<xo::slopeRow>(to);
	const std::uint64_t at = player.at();
	const Split fade = player.play(full, sine(hz, amplitude));
	const std::vector<float>& y = lowOutput ? fade.low[0] : fade.high[0];
	const auto wanted = lowOutput ? lowWanted : highWanted;
	const double a = amplitude * std::abs(wanted(from, fc, hz));
	const double b = amplitude * std::abs(wanted(to, fc, hz));
	Through through{.lowest = 0.0};
	// The fade's frames counted from the node's frame 0, so each window's phase is the sine's own.
	std::vector<float> placed(at, 0.0F);
	placed.insert(placed.end(), y.begin(), y.end());
	for (std::size_t w = at; w + window <= placed.size(); w += window) {
		const double level = amplitudeAt(placed, hz, w, window);
		through.below = std::max(through.below, 20.0 * std::log10(std::min(a, b) / level));
		through.above = std::max(through.above, 20.0 * std::log10(level / std::max(a, b)));
		through.lowest = std::min(through.lowest, 20.0 * std::log10(level / std::min(a, b)));
	}
	return through;
}

} // namespace

TEST_CASE("Through a change of slope each output's level in its own band stays between the two slopes' steady levels "
          "within the bounds node-types.md gives, and lr2's inverted high passes through silence",
          "[crossover]") {
	// A window of whole periods: 125 Hz in 384 frames, 500 Hz in 96, 2 kHz in 24, 8 kHz in 6.
	for (const auto& [from, to] : {std::pair{Slope::lr4, Slope::lr8}, std::pair{Slope::lr8, Slope::lr4}}) {
		INFO(name(from) << " to " << name(to));
		const Through farLow = levelThrough(from, to, true, 125.0, 384);
		const Through farHigh = levelThrough(from, to, false, 8000.0, 48);
		const Through nearLow = levelThrough(from, to, true, 500.0, 96);
		const Through nearHigh = levelThrough(from, to, false, 2000.0, 24);
		CHECK(farLow.below <= 0.15);
		CHECK(farHigh.below <= 0.15);
		CHECK(nearLow.below <= 1.5);
		CHECK(nearHigh.below <= 1.5);
		for (const Through& t : {farLow, farHigh, nearLow, nearHigh}) CHECK(t.above <= 0.01);
	}
	for (const auto& [from, to] : {std::pair{Slope::lr2, Slope::lr8}, std::pair{Slope::lr8, Slope::lr2}}) {
		INFO(name(from) << " to " << name(to));
		CHECK(levelThrough(from, to, true, 125.0, 384).below <= 0.15);
		CHECK(levelThrough(from, to, true, 500.0, 96).below <= 3.3);
	}
	for (const auto& [from, to] : {std::pair{Slope::lr2, Slope::lr4}, std::pair{Slope::lr4, Slope::lr2}}) {
		INFO(name(from) << " to " << name(to));
		CHECK(levelThrough(from, to, true, 125.0, 384).below <= 0.02);
		CHECK(levelThrough(from, to, true, 500.0, 96).below <= 0.02);
	}
	// lr2's high is the others' inverted far above the frequency, so a fade between them takes it through a null at
	// its middle there: three octaves up, 25 dB down against lr4 and 14 dB against lr8.
	for (const auto& [from, to] : {std::pair{Slope::lr2, Slope::lr4}, std::pair{Slope::lr4, Slope::lr2}}) {
		INFO(name(from) << " to " << name(to));
		CHECK(levelThrough(from, to, false, 8000.0, 48).lowest <= -20.0);
	}
	for (const auto& [from, to] : {std::pair{Slope::lr2, Slope::lr8}, std::pair{Slope::lr8, Slope::lr2}}) {
		INFO(name(from) << " to " << name(to));
		CHECK(levelThrough(from, to, false, 8000.0, 48).lowest <= -12.0);
	}
}

namespace {

/// A sine of 0.25 at `hz` through a split whose frequency is moved by retunes 20 ms apart along `fcs`, each a 20 ms
/// ramp on the logarithm: low plus high is held within `spare` dB of the sine, frame by frame and period by period
/// (`window` frames), and each output's step from one frame to the next to the sine's.
void requireSumFlatWhileRamping(double hz, std::size_t window, const std::vector<double>& fcs, Slope slope,
                                double spare) {
	constexpr double amplitude = 0.25;
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"freqHz", fcs[0]}, {"slope", name(slope)}});
	Player player(h);
	const Split settle = player.play(48000, sine(hz, amplitude));
	float beforeLow = settle.low[0].back();
	float beforeHigh = settle.high[0].back();
	const double bound = amplitude * std::pow(10.0, spare / 20.0);
	for (std::size_t s = 1; s < fcs.size(); ++s) {
		h.live<xo::freqRow>(fcs[s]);
		const std::uint64_t at = player.at();
		const Split frames = player.play(ramp, sine(hz, amplitude));
		INFO(name(slope) << ", step " << s << ": to " << fcs[s] << " Hz");
		const std::vector<float> both = sum(frames.low[0], frames.high[0]);
		for (const float y : both) REQUIRE(std::abs(y) <= bound);
		std::vector<float> placed(at, 0.0F);
		placed.insert(placed.end(), both.begin(), both.end());
		for (std::size_t w = at; w + window <= placed.size(); w += window)
			REQUIRE(std::abs(20.0 * std::log10(amplitudeAt(placed, hz, w, window) / amplitude)) <= spare);
		REQUIRE(largestStep(frames.low[0], beforeLow) <= sineStep(hz, bound));
		REQUIRE(largestStep(frames.high[0], beforeHigh) <= sineStep(hz, bound));
		beforeLow = frames.low[0].back();
		beforeHigh = frames.high[0].back();
	}
}

} // namespace

TEST_CASE("A frequency swept from 20 Hz to 20 kHz and back by live ramps within a second keeps low plus high within "
          "0.1 dB of a sine through it",
          "[crossover]") {
	for (const Slope slope : everySlope) {
		requireSumFlatWhileRamping(1000.0, 48, logSteps(20.0, 20000.0, 50), slope, 0.1);
		requireSumFlatWhileRamping(1000.0, 48, logSteps(20000.0, 20.0, 50), slope, 0.1);
	}
}

TEST_CASE("A frequency moved over its whole range in one 20 ms ramp stays finite and rings out to its steady split",
          "[crossover]") {
	for (const Slope slope : everySlope) {
		INFO(name(slope));
		Harness h({.format = format});
		running(h, {{"channels", 1}, {"freqHz", 20.0}, {"slope", name(slope)}});
		Player player(h);
		player.play(48000, sine(1000.0, 0.25));
		h.live<xo::freqRow>(20000.0);
		const Split moved = player.play(4800, sine(1000.0, 0.25));
		for (const auto* out : {&moved.low[0], &moved.high[0]})
			CHECK(std::ranges::all_of(*out, [](float y) { return std::isfinite(y) && std::abs(y) < 1.0F; }));
		const std::uint64_t at = player.at();
		const Split after = player.play(4800, sine(1000.0, 0.25));
		std::vector<float> low(at, 0.0F), high(at, 0.0F);
		append(low, after.low[0]);
		append(high, after.high[0]);
		const std::size_t tail = low.size() - 960;
		// Within 0.01 dB, or 1e-6 for lr4's and lr8's high, 100 dB and more down, where float rounding is the level.
		for (const auto& [y, wanted] : {std::pair{&low, lowWanted(slope, 20000.0, 1000.0)},
		                                std::pair{&high, highWanted(slope, 20000.0, 1000.0)}}) {
			const double want = 0.25 * std::abs(wanted);
			CHECK(std::abs(amplitudeAt(*y, 1000.0, tail, 960) - want) <= std::max(want * 0.00115, 1e-6));
		}
	}
}

TEST_CASE("clamped changes once as a set frequency crosses half the graph rate, never during a ramp, and a clamped "
          "split plays finite",
          "[crossover]") {
	// At 32 kHz, 20 kHz is above half the rate.
	constexpr ear::AudioFormat slow{.rate = ear::SampleRate::fixed<32000>(), .maxBlock = 256};
	Harness h({.format = slow});
	running(h, {{"channels", 1}, {"freqHz", 10000.0}});
	Player player(h);
	CHECK_FALSE(clampedNow(h));
	const std::size_t changes = clampedChanges(h);

	h.live<xo::freqRow>(20000.0);
	player.play(120, sine(1000.0, 0.5));
	CHECK(clampedNow(h));
	const Split clampedFrames = player.play(3200, sine(1000.0, 0.5));
	const std::vector<float> both = sum(clampedFrames.low[0], clampedFrames.high[0]);
	CHECK(std::ranges::all_of(both, [](float y) { return std::isfinite(y) && std::abs(y) <= 1.0F; }));
	CHECK(clampedChanges(h) == changes + 1);
	h.live<xo::freqRow>(15000.0);
	player.play(120, sine(1000.0, 0.5));
	CHECK_FALSE(clampedNow(h));
	player.play(3200, sine(1000.0, 0.5));
	CHECK(clampedChanges(h) == changes + 2);
}

TEST_CASE("A change of freqHz and slope is a retune: no hook, no restart, no swap", "[crossover]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const std::size_t healths = h->healths().size();
	CHECK(h.change({{"freqHz", 120.0}, {"slope", "lr8"}}) == ear::NodeOutcome::retune);
	h.process();
	CHECK(h->healths().size() == healths);
	CHECK(h.swaps() == 0);
}

TEST_CASE("A reshape of channels mid-fade plays the kept channels on sample for sample, never stopping",
          "[crossover][reshape]") {
	const NodeSettings settings{{"channels", 2}, {"freqHz", 400.0}, {"slope", "lr4"}};
	Harness plain({.format = format});
	Harness shaped({.format = format, .autoComplete = false});
	running(plain, settings);
	running(shaped, settings);
	Player plainPlayer(plain);
	Player shapedPlayer(shaped);
	REQUIRE(shapedPlayer.play(4800, noise) == plainPlayer.play(4800, noise));
	// A slope fade in flight, too.
	plain.live<xo::slopeRow>(Slope::lr8);
	shaped.live<xo::slopeRow>(Slope::lr8);
	REQUIRE(shapedPlayer.play(600, noise) == plainPlayer.play(600, noise));

	NodeSettings wider = settings;
	wider["channels"] = 4;
	wider["slope"] = "lr8";
	CHECK(shaped.change(wider) == ear::NodeOutcome::reshape);
	CHECK(shaped.phase() == "reconfiguring");
	Split reshaped = shapedPlayer.play(120, noise);
	shaped->completeBarrier();
	CHECK(shaped.phase() == "running");
	const Split more = shapedPlayer.play(4800, noise);
	const Split expected = plainPlayer.play(4920, noise);
	REQUIRE(reshaped.low.size() == 4);
	for (std::size_t c = 0; c < 4; ++c) {
		append(reshaped.low[c], more.low[c]);
		append(reshaped.high[c], more.high[c]);
	}
	for (std::size_t c = 0; c < 2; ++c) {
		INFO(c);
		CHECK(reshaped.low[c] == expected.low[c]);
		CHECK(reshaped.high[c] == expected.high[c]);
	}
	CHECK(std::ranges::any_of(reshaped.low[3], [](float y) { return y != 0.0F; }));
	CHECK(shaped.swaps() == 1);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));
	CHECK(shaped->latencyPlan().pairs == std::vector<ear::BankPair>{{"in", "low"}, {"in", "high"}});

	NodeSettings narrower = wider;
	narrower["channels"] = 2;
	CHECK(shaped.change(narrower) == ear::NodeOutcome::reshape);
	shaped->completeBarrier();
	const Split back = shapedPlayer.play(2400, noise);
	const Split backExpected = plainPlayer.play(2400, noise);
	for (std::size_t c = 0; c < 2; ++c) {
		CHECK(back.low[c] == backExpected.low[c]);
		CHECK(back.high[c] == backExpected.high[c]);
	}
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));
}

TEST_CASE("A start after a stop plays from rest, as a new node does, settled on the slope it reads then",
          "[crossover]") {
	const NodeSettings settings{{"channels", 1}, {"freqHz", 100.0}, {"slope", "lr2"}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	player.play(4800, [](std::size_t, std::uint64_t) { return 0.9F; });
	h.live<xo::slopeRow>(Slope::lr8); // a fade in flight when it stops
	player.play(240, [](std::size_t, std::uint64_t) { return 0.9F; });
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	h.live<xo::slopeRow>(Slope::lr4);
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");

	NodeSettings now = settings;
	now["slope"] = "lr4";
	Harness fresh({.format = format});
	REQUIRE_FALSE(fresh.parse(now));
	fresh.add();
	fresh.blockReady();
	if (fresh.phase() != "running") fresh->completeBarrier();
	REQUIRE(fresh.phase() == "running");
	Player restarted(h);
	Player anew(fresh);
	CHECK(restarted.play(4800, sine(440.0, 0.5)) == anew.play(4800, sine(440.0, 0.5)));
}

TEST_CASE("Crossover runs 64 channels with every output written while its frequency ramps and its slope fades",
          "[crossover]") {
	Harness h({.format = format});
	REQUIRE_FALSE(h.parse({{"channels", 64}}));
	h.add();
	h.blockReady();
	REQUIRE(h.phase() == "running");
	h.live<xo::freqRow>(2000.0);
	h.live<xo::slopeRow>(Slope::lr8);
	Player player(h);
	const Split frames = player.play(256 * 12, sine(1000.0, 0.25), 256);
	CHECK(h.unwritten() == 0);
	for (const Frames* out : {&frames.low, &frames.high})
		for (const std::vector<float>& channel : *out)
			CHECK(std::ranges::all_of(channel, [](float y) { return std::isfinite(y); }));
	CHECK(frames.low[0] == frames.low[63]);
	CHECK(frames.high[0] == frames.high[63]);
}
