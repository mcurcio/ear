// The "eq" node type through its type harness, by the handles its spec declares (eq_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every claim is read from the audio
// its code writes: a band's response from the node's impulse response, its fades against a model of ear_dsp's filter
// with the weights docs/node-types.md#eq gives, and no click as a bounded step from one frame to the next. What holds
// for every type together is test/nodes/'s.
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <string>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/latency.hpp"
#include "ear/dsp/svf.hpp"
#include "ear/nodes/eq.hpp"
#include "ear/testing/type_harness.hpp"
#include "eq_spec.hpp"

namespace {
namespace eq = ear::nodes::eq;
using Harness = ear::testing::TypeHarness<eq::spec, eq::Eq>;
using ear::NodeSettings;
using ear::dsp::Response;
using Complex = std::complex<double>;

constexpr double pi = std::numbers::pi;
constexpr double rate = 48000.0;
constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};
/// 20 ms at 48 kHz: a band's fade in or out, and a type's fade.
constexpr std::uint32_t full = 960;
const ear::FrameClock clock48k(ear::SampleRate::fixed<48000>());

const std::vector<Response> everyResponse{Response::peak,     Response::lowShelf, Response::highShelf,
                                          Response::lowPass,  Response::highPass, Response::notch,
                                          Response::bandPass, Response::allPass};

const char* name(Response r) {
	switch (r) {
	case Response::peak:
		return "peak";
	case Response::lowShelf:
		return "lowShelf";
	case Response::highShelf:
		return "highShelf";
	case Response::lowPass:
		return "lowPass";
	case Response::highPass:
		return "highPass";
	case Response::notch:
		return "notch";
	case Response::bandPass:
		return "bandPass";
	case Response::allPass:
		return "allPass";
	}
	return "?";
}

/// The RBJ Audio EQ Cookbook's analog prototype of `r` at s, its frequency 1 (docs/writing-a-node-type.md#filters).
Complex cookbook(Response r, Complex s, double q, double gainDb) {
	const double a = std::pow(10.0, gainDb / 40.0);
	const double sa = std::sqrt(a);
	const Complex d = s * s + s / q + 1.0;
	switch (r) {
	case Response::lowPass:
		return 1.0 / d;
	case Response::highPass:
		return s * s / d;
	case Response::bandPass:
		return (s / q) / d;
	case Response::notch:
		return (s * s + 1.0) / d;
	case Response::allPass:
		return (s * s - s / q + 1.0) / d;
	case Response::peak:
		return (s * s + s * (a / q) + 1.0) / (s * s + s / (a * q) + 1.0);
	case Response::lowShelf:
		return a * (s * s + (sa / q) * s + a) / (a * s * s + (sa / q) * s + 1.0);
	case Response::highShelf:
		return a * (a * s * s + (sa / q) * s + 1.0) / (s * s + (sa / q) * s + a);
	}
	return 0.0;
}

/// The digital response at `hz` of a band at `f0`: the prototype at s = j·tan(π·f/fs) / tan(π·f0/fs).
Complex analytic(Response r, double f0, double q, double gainDb, double hz) {
	return cookbook(r, Complex(0.0, std::tan(pi * hz / rate) / std::tan(pi * f0 / rate)), q, gainDb);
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
	REQUIRE(h.lastFadeGain(eq::out) == 1.0F);
}

/// Feeds every input channel `signal(n)`, n counted from the node's first fed frame, in blocks of `block`, and keeps
/// every output channel's frames.
using Frames = std::vector<std::vector<float>>;
class Player {
public:
	explicit Player(Harness& h) : h_(h) {}
	template <class Signal> Frames play(std::uint32_t total, Signal signal, std::uint32_t block = 120) {
		Frames frames(h_->ports().outputs().size());
		for (std::uint32_t done = 0; done < total; done += block) {
			const std::uint32_t size = std::min(block, total - done);
			for (std::size_t c = 0; c < h_->ports().inputs().size(); ++c) {
				const std::span<float> input = h_.input(eq::in, c);
				for (std::uint32_t i = 0; i < size; ++i) input[i] = signal(c, at_ + i);
			}
			h_.process(size);
			for (std::size_t c = 0; c < frames.size(); ++c) {
				const std::span<const float> part = h_.output(eq::out, c);
				frames[c].insert(frames[c].end(), part.begin(), part.begin() + size);
			}
			at_ += size;
		}
		return frames;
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

/// Appends channel 1's frames of `more`, kept by value: a range-for over a member of a temporary would outlive it.
void append(std::vector<float>& to, const Frames& more) { to.insert(to.end(), more[0].begin(), more[0].end()); }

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

/// One band as docs/node-types.md#eq says it plays, on ear_dsp's own filter: its two cores, its weight and type fade in
/// frames of `full`, each frame's output its input plus the weight times (the response minus the input).
struct ModelBand {
	std::array<ear::dsp::Svf, 2> cores{};
	std::uint32_t weight = 0;
	std::uint32_t faded = 0;
	bool fading = false;
	std::uint8_t main = 0;
	ear::dsp::SvfCoefficients now{};
	ear::dsp::SvfCoefficients next{};

	/// The type fade from `now` to `to`, the new core seeded with the old one's state.
	void fadeTo(ear::dsp::SvfCoefficients to) {
		next = to;
		faded = 0;
		fading = true;
		cores[main ^ 1U].seed(cores[main].state());
	}
	float play(float x, bool on) {
		if (weight == 0 && on) cores = {};
		if (on && weight < full) ++weight;
		else if (!on && weight > 0) --weight;
		if (fading && faded < full) ++faded;
		const float w = static_cast<float>(static_cast<double>(weight) / full);
		const float old = cores[main].process(now, x);
		float response = old;
		if (fading) {
			const float f = static_cast<float>(static_cast<double>(faded) / full);
			response = old + f * (cores[main ^ 1U].process(next, x) - old);
		}
		return x + w * (response - x);
	}
	/// A fade that ended on the last frame hands over: what the node does after the chunk it ends in.
	void handOver() {
		if (!fading || faded < full) return;
		now = next;
		main ^= 1U;
		fading = false;
	}
};

/// The tuning the node works out for a band whose rows hold these values: each read through its live slot, a float.
ear::dsp::SvfCoefficients tuned(Response r, double hz, double q, double gainDb) {
	return ear::dsp::svfCoefficients(r, clock48k.cyclesPerFrame(static_cast<float>(hz)), static_cast<float>(q),
	                                 static_cast<float>(gainDb));
}

/// A steady sine's peak amplitude from its frames, whole periods of them: sqrt(2) times their root mean square.
double amplitudeOf(std::span<const float> frames) {
	double sum = 0.0;
	for (const float y : frames) sum += static_cast<double>(y) * y;
	return std::sqrt(2.0 * sum / static_cast<double>(frames.size()));
}

/// Frames `frames[from..]` equal `want` within `margin`, frame by frame.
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

bool clampedNow(const Harness& h) { return std::get<bool>(h.status<eq::clamped>()); }

std::size_t clampedChanges(const Harness& h) {
	return static_cast<std::size_t>(std::ranges::count_if(
		h.statusRecord(), [](const ear::testing::SeenStatus& seen) { return seen.field == "clamped" && !seen.reset; }));
}

/// The node's impulse response on out.1 over `frames`, from a node settled on silence.
std::vector<float> impulseResponse(const NodeSettings& settings, std::uint32_t frames = 1U << 15) {
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	return player.play(frames, [](std::size_t, std::uint64_t n) { return n == 0 ? 1.0F : 0.0F; }, 256)[0];
}

} // namespace

TEST_CASE("Eq declares in and out by channels, bands and its four families live", "[eq]") {
	CHECK(ear::nodes::makeEqNodeType()->name() == "eq");
	Harness h;
	REQUIRE_FALSE(h.parse(NodeSettings::object()));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2"});
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1", "out.2"});
	REQUIRE_FALSE(h.parse({{"channels", 64}, {"bands", 8}}));
	CHECK(h->ports().inputs().size() == 64);
	CHECK(h->ports().outputs().size() == 64);

	const auto type = ear::nodes::makeEqNodeType();
	CHECK(type->changeOf("channels") == ear::setting::Change::inPlace);
	for (const std::string key : {"bands", "type.1", "freqHz.8", "gainDb.3", "q.5"}) {
		INFO(key);
		CHECK(type->changeOf(key) == ear::setting::Change::live);
	}
}

TEST_CASE("Each band type's magnitude at its frequency and two others is the cookbook's within 0.01 dB", "[eq]") {
	constexpr double f0 = 1000.0;
	for (const Response r : everyResponse) {
		for (const double gainDb : {9.0, -15.0}) {
			INFO(name(r) << ", " << gainDb << " dB");
			const std::vector<float> ir = impulseResponse(
				{{"channels", 1}, {"type.1", name(r)}, {"freqHz.1", f0}, {"q.1", 2.0}, {"gainDb.1", gainDb}});
			for (const double hz : {f0, f0 / 3.0, 3.0 * f0}) {
				INFO(hz << " Hz");
				const Complex want = analytic(r, f0, 2.0, gainDb, hz);
				const Complex got = measured(ir, hz);
				if (std::abs(want) >= 1e-3) CHECK(std::abs(db(got) - db(want)) <= 0.01);
				else CHECK(std::abs(got) <= 1e-4); // a notch's null: no dB measures it
			}
		}
	}
}

TEST_CASE("Bands play in series, each band's response multiplied, and band 8 is reached", "[eq]") {
	const NodeSettings settings{{"channels", 1},         {"bands", 3},          {"type.1", "peak"},
	                            {"freqHz.1", 200.0},     {"gainDb.1", 6.0},     {"q.1", 1.0},
	                            {"type.2", "highShelf"}, {"freqHz.2", 5000.0},  {"gainDb.2", -9.0},
	                            {"type.3", "lowPass"},   {"freqHz.3", 15000.0}, {"q.3", 0.707}};
	const std::vector<float> ir = impulseResponse(settings);
	for (const double hz : {50.0, 200.0, 1000.0, 5000.0, 12000.0, 18000.0}) {
		INFO(hz << " Hz");
		const Complex want = analytic(Response::peak, 200.0, 1.0, 6.0, hz) *
		                     analytic(Response::highShelf, 5000.0, 0.707, -9.0, hz) *
		                     analytic(Response::lowPass, 15000.0, 0.707, 0.0, hz);
		CHECK(std::abs(db(measured(ir, hz)) - db(want)) <= 0.01);
	}

	// Seven peaks of 0 dB, each its input exactly, and band 8 a high-pass.
	const std::vector<float> eighth =
		impulseResponse({{"channels", 1}, {"bands", 8}, {"type.8", "highPass"}, {"freqHz.8", 2000.0}, {"q.8", 0.707}});
	for (const double hz : {500.0, 2000.0, 8000.0})
		CHECK(std::abs(db(measured(eighth, hz)) - db(analytic(Response::highPass, 2000.0, 0.707, 0.0, hz))) <= 0.01);
}

TEST_CASE("A peak at 0 dB is its input exactly, and an impulse leaves on its own frame", "[eq][latency]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const ear::LatencyPlan& plan = h->latencyPlan();
	CHECK(plan.pairs == std::vector<ear::BankPair>{{"in", "out"}});
	REQUIRE(plan.onPair.size() == 1);
	CHECK(plan.onPair.begin()->second == ear::Delay{ear::Latency{0, 0}});
	CHECK(plan.onBank.empty());
	CHECK(plan.beyond.empty());

	const ear::Ports& ports = h->ports();
	std::vector<std::optional<ear::Latency>> inputPeers(ports.inputs().size());
	std::vector<std::optional<ear::Latency>> outputPeers(ports.outputs().size());
	outputPeers[1] = ear::Latency{256, 512};
	inputPeers[0] = ear::Latency{480, 480};
	const ear::LatencyFacts facts = ear::workOut(ports, plan, inputPeers, outputPeers);
	REQUIRE(facts.told.size() == 4);
	CHECK(facts.told[0] == ear::Latency{256, 512});
	CHECK(facts.told[1] == ear::Latency{256, 512});
	CHECK(facts.told[2] == ear::Latency{480, 480});
	CHECK(facts.told[3] == ear::Latency{480, 480});

	h.input(eq::in, 0)[100] = 1.0F;
	h.process();
	const std::span<const float> played = h.output(eq::out, 0);
	for (std::size_t i = 0; i < format.maxBlock; ++i) {
		INFO(i);
		CHECK(played[i] == (i == 100 ? 1.0F : 0.0F));
	}
}

namespace {

/// The most |H| at `hz` of a peak band of `gainDb` on the logarithmic path from (f0a, qa) to (f0b, qb), at 64 points.
double mostOnPath(double hz, double gainDb, double f0a, double f0b, double qa, double qb) {
	double most = 0.0;
	for (int p = 0; p <= 64; ++p) {
		const double t = p / 64.0;
		const double f0 = f0a * std::pow(f0b / f0a, t);
		const double q = qa * std::pow(qb / qa, t);
		most = std::max(most, std::abs(analytic(Response::peak, f0, q, gainDb, hz)));
	}
	return most;
}

/// A sine of 0.25 at `hz` through a +12 dB peak whose frequency and Q are moved by `steps` retunes 20 ms apart, each a
/// 20 ms ramp on the logarithm, from (f0s[0], qs[0]): a second of sweep. Each frame is held to the largest steady
/// response the band has passed (1 dB to spare: docs/writing-a-node-type.md#filters), and each step from one frame to
/// the next to that response's sine's.
void requireSweepBounded(double hz, const std::vector<double>& f0s, const std::vector<double>& qs) {
	constexpr double amplitude = 0.25;
	constexpr double gainDb = 12.0;
	const double spare = std::pow(10.0, 1.0 / 20.0);
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"freqHz.1", f0s[0]}, {"q.1", qs[0]}, {"gainDb.1", gainDb}});
	Player player(h);
	const std::vector<float> settle = player.play(48000, sine(hz, amplitude))[0];
	double most = std::abs(analytic(Response::peak, f0s[0], qs[0], gainDb, hz));
	float before = settle.back();
	for (std::size_t s = 1; s < f0s.size(); ++s) {
		h.live<eq::freqRow>(0, f0s[s]);
		h.live<eq::qRow>(0, qs[s]);
		most = std::max(most, mostOnPath(hz, gainDb, f0s[s - 1], f0s[s], qs[s - 1], qs[s]));
		const std::vector<float> frames = player.play(full, sine(hz, amplitude))[0];
		INFO("step " << s << ": to " << f0s[s] << " Hz, Q " << qs[s]);
		for (const float y : frames) REQUIRE(std::abs(y) <= amplitude * most * spare);
		REQUIRE(largestStep(frames, before) <= sineStep(hz, amplitude * most * spare));
		before = frames.back();
	}
}

std::vector<double> logSteps(double from, double to, std::size_t steps) {
	std::vector<double> values;
	for (std::size_t s = 0; s <= steps; ++s)
		values.push_back(from * std::pow(to / from, static_cast<double>(s) / static_cast<double>(steps)));
	return values;
}

} // namespace

TEST_CASE("A band swept from 20 Hz to 20 kHz by live ramps within a second past a sine stays within 1 dB of its "
          "largest steady response, and so does its Q from 0.1 to 24",
          "[eq]") {
	requireSweepBounded(1000.0, logSteps(20.0, 20000.0, 50), std::vector<double>(51, 2.0));
	requireSweepBounded(1000.0, logSteps(20000.0, 20.0, 50), std::vector<double>(51, 2.0));
	requireSweepBounded(1200.0, std::vector<double>(51, 1000.0), logSteps(0.1, 24.0, 50));
	requireSweepBounded(1200.0, std::vector<double>(51, 1000.0), logSteps(24.0, 0.1, 50));
}

TEST_CASE("A band moved over its whole range in one 20 ms ramp stays finite and rings out to its steady response",
          "[eq]") {
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"freqHz.1", 20.0}, {"q.1", 24.0}, {"gainDb.1", 12.0}});
	Player player(h);
	player.play(48000, sine(1000.0, 0.25));
	h.live<eq::freqRow>(0, 20000.0);
	h.live<eq::qRow>(0, 0.1);
	const std::vector<float> moved = player.play(4800, sine(1000.0, 0.25))[0];
	CHECK(std::ranges::all_of(moved, [](float y) { return std::isfinite(y) && std::abs(y) < 4.0F; }));
	const std::vector<float> after = player.play(4800, sine(1000.0, 0.25))[0];
	const double want = 0.25 * std::abs(analytic(Response::peak, 20000.0, 0.1, 12.0, 1000.0));
	CHECK(std::abs(20.0 * std::log10(amplitudeOf(std::span(after).last(960)) / want)) <= 0.01);
}

TEST_CASE("A band added fades in from rest over 20 ms and one removed fades out to its input, with no step", "[eq]") {
	constexpr double hz = 1000.0;
	constexpr double amplitude = 0.25;
	const NodeSettings settings{
		{"channels", 1}, {"type.2", "peak"}, {"freqHz.2", hz}, {"gainDb.2", 12.0}, {"q.2", 1.0}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	const std::vector<float> plain = player.play(4800, sine(hz, amplitude))[0];
	const auto input = sine(hz, amplitude);
	for (std::size_t i = 0; i < plain.size(); ++i) REQUIRE(plain[i] == input(0, i)); // band 1, a 0 dB peak, is exact

	ModelBand band{.now = tuned(Response::peak, hz, 1.0, 12.0)};
	const auto modelOver = [&](std::uint64_t from, std::uint32_t frames, bool on) {
		std::vector<float> out;
		for (std::uint32_t i = 0; i < frames; ++i) out.push_back(band.play(input(0, from + i), on));
		return out;
	};
	const double most = std::pow(10.0, 12.0 / 20.0); // the band's response at its own frequency
	// Its weight's step, 1/960 of (response − input), on top of the sine's own steps.
	const double bound = sineStep(hz, amplitude * most) + amplitude * (most + 1.0) / full;

	h.live<eq::bandsRow>(2u);
	const std::uint64_t in = player.at();
	const std::vector<float> fadeIn = player.play(3 * full, input)[0];
	requireEqual(fadeIn, modelOver(in, 3 * full, true));
	CHECK(largestStep(fadeIn, plain.back()) <= bound * 1.05);
	// Settled at frame 959: the band's response at full weight, +12 dB once its own onset rings out.
	const std::vector<float> on = player.play(9600, input)[0];
	requireEqual(on, modelOver(player.at() - 9600, 9600, true));
	CHECK(std::abs(20.0 * std::log10(amplitudeOf(std::span(on).last(960)) / (amplitude * most))) <= 0.01);

	h.live<eq::bandsRow>(1u);
	const std::uint64_t out = player.at();
	const std::vector<float> fadeOut = player.play(2 * full, input)[0];
	requireEqual(fadeOut, modelOver(out, 2 * full, false));
	CHECK(largestStep(fadeOut, on.back()) <= bound * 1.05);
	for (std::size_t i = full - 1; i < fadeOut.size(); ++i) REQUIRE(fadeOut[i] == input(0, out + i)); // its input
}

TEST_CASE("Bands stepped 3, 5 and 2 within 20 ms turn each weight around from where it is, never jumping", "[eq]") {
	constexpr double hz = 1000.0;
	constexpr double amplitude = 0.25;
	const NodeSettings settings{{"channels", 1},      {"bands", 3},       {"type.1", "peak"},
	                            {"gainDb.1", 0.0},    {"type.2", "peak"}, {"freqHz.2", 1000.0},
	                            {"gainDb.2", 6.0},    {"q.2", 1.0},       {"type.3", "lowShelf"},
	                            {"freqHz.3", 300.0},  {"gainDb.3", 6.0},  {"type.4", "highShelf"},
	                            {"freqHz.4", 3000.0}, {"gainDb.4", -6.0}, {"type.5", "peak"},
	                            {"freqHz.5", 2000.0}, {"gainDb.5", -6.0}, {"q.5", 2.0}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	const auto input = sine(hz, amplitude);

	std::array<ModelBand, 5> bands{};
	bands[0].now = tuned(Response::peak, 1000.0, 0.707, 0.0);
	bands[1].now = tuned(Response::peak, 1000.0, 1.0, 6.0);
	bands[2].now = tuned(Response::lowShelf, 300.0, 0.707, 6.0);
	bands[3].now = tuned(Response::highShelf, 3000.0, 0.707, -6.0);
	bands[4].now = tuned(Response::peak, 2000.0, 2.0, -6.0);
	for (std::size_t k = 0; k < 3; ++k) bands[k].weight = full; // settled at the start
	std::vector<float> want;
	const auto model = [&](std::uint64_t from, std::uint32_t frames, std::uint32_t count) {
		for (std::uint32_t i = 0; i < frames; ++i) {
			float x = input(0, from + i);
			for (std::size_t k = 0; k < bands.size(); ++k)
				if (bands[k].weight > 0 || k < count) x = bands[k].play(x, k < count);
			want.push_back(x);
		}
	};
	std::vector<float> got = player.play(4800, input)[0];
	model(0, 4800, 3);
	const std::uint64_t step = player.at();
	h.live<eq::bandsRow>(5u);
	append(got, player.play(480, input));
	model(step, 480, 5);
	h.live<eq::bandsRow>(2u);
	append(got, player.play(3 * full, input));
	model(step + 480, 3 * full, 2);
	requireEqual(got, want, 2e-6F);

	// Bands 4 and 5 rose for half the fade and fell back from there; band 3 fell from full: a weight is the state.
	CHECK(bands[3].weight == 0);
	CHECK(bands[2].weight == 0);
	const std::span<const float> fades = std::span(got).subspan(step);
	CHECK(largestStep(fades, got[step - 1]) <= sineStep(hz, amplitude * 4.0) + 4.0 * amplitude * 3.0 / full);
}

TEST_CASE("A step of a band's type crossfades two cores over 20 ms, and a step within it waits for it to end", "[eq]") {
	constexpr double hz = 1000.0;
	constexpr double amplitude = 0.25;
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"freqHz.1", hz}, {"gainDb.1", 6.0}, {"q.1", 1.0}});
	Player player(h);
	const auto input = sine(hz, amplitude);
	ModelBand band{.weight = full, .now = tuned(Response::peak, hz, 1.0, 6.0)};
	std::vector<float> want;
	const auto model = [&](std::uint64_t from, std::uint32_t frames) {
		for (std::uint32_t i = 0; i < frames; ++i) {
			want.push_back(band.play(input(0, from + i), true));
			if ((from + i + 1) % 120 == 0) band.handOver(); // at the end of the node's chunk: each block of 120
		}
	};
	std::vector<float> got = player.play(4800, input)[0];
	model(0, 4800);

	// peak → lowShelf, then highPass asked a quarter of the way in: it waits, and fades from lowShelf once that ends.
	h.live<eq::typeRow>(0, Response::lowShelf);
	band.fadeTo(tuned(Response::lowShelf, hz, 1.0, 6.0));
	append(got, player.play(240, input));
	model(4800, 240);
	h.live<eq::typeRow>(0, Response::highPass);
	append(got, player.play(full - 240, input));
	model(5040, full - 240);
	CHECK_FALSE(band.fading); // handed over to lowShelf on the fade's last frame
	band.fadeTo(tuned(Response::highPass, hz, 1.0, 6.0));
	append(got, player.play(3 * full, input));
	model(4800 + full, 3 * full);
	requireEqual(got, want, 2e-6F);

	// No cut: each output frame steps no further than the larger response's sine plus the fade's 1/960 of the two.
	const double most = std::pow(10.0, 6.0 / 20.0) * 1.1;
	CHECK(largestStep(std::span(got).subspan(4800), got[4799]) <=
	      sineStep(hz, amplitude * most) + 2.0 * amplitude * most / full);
	// Settled on the high-pass: at its own frequency one of Q 1 is 0 dB.
	const std::vector<float> settled = player.play(4800, input)[0];
	const double highPass = amplitude * std::abs(analytic(Response::highPass, hz, 1.0, 0.0, hz));
	CHECK(std::abs(20.0 * std::log10(amplitudeOf(std::span(settled).last(960)) / highPass)) <= 0.01);
}

TEST_CASE("A band enabled after a long time off fades in from rest, with no burst of the state it held", "[eq]") {
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"bands", 2}, {"type.2", "lowPass"}, {"freqHz.2", 50.0}, {"q.2", 0.707}});
	Player player(h);
	// Loud DC charges band 2's integrators; then it goes out with its state held, unplayed.
	player.play(48000, [](std::size_t, std::uint64_t) { return 0.9F; });
	h.live<eq::bandsRow>(1u);
	player.play(48000 * 5, [](std::size_t, std::uint64_t) { return 0.0F; }, 256);
	h.live<eq::bandsRow>(2u);
	// Silence in: a band from rest plays exact zeros; its old state would play the charge it held.
	const std::vector<float> back = player.play(4800, [](std::size_t, std::uint64_t) { return 0.0F; })[0];
	CHECK(std::ranges::all_of(back, [](float y) { return y == 0.0F; }));
}

TEST_CASE("A member above bands follows its row, so a band enabled later plays the value its row has reached", "[eq]") {
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"bands", 1}});
	h.live<eq::typeRow>(1, Response::highPass);
	h.live<eq::freqRow>(1, 4000.0);
	h.live<eq::qRow>(1, 0.707);
	Player player(h);
	player.play(4800, [](std::size_t, std::uint64_t) { return 0.0F; });
	h.live<eq::bandsRow>(2u);
	player.play(4800, [](std::size_t, std::uint64_t) { return 0.0F; });
	// A sine at 1 kHz, two octaves under a 4 kHz high-pass: the band's steady response.
	player.play(4800, sine(1000.0, 0.5));
	const std::vector<float> played = player.play(4800, sine(1000.0, 0.5))[0];
	const double want = 0.5 * std::abs(analytic(Response::highPass, 4000.0, 0.707, 0.0, 1000.0));
	CHECK(std::abs(20.0 * std::log10(amplitudeOf(std::span(played).last(960)) / want)) <= 0.01);
}

TEST_CASE("clamped changes once as a set frequency crosses half the graph rate, never during a ramp, and a clamped "
          "band plays finite",
          "[eq]") {
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"bands", 1}, {"freqHz.1", 20000.0}, {"freqHz.2", 24000.0}});
	Player player(h);
	CHECK_FALSE(clampedNow(h));
	const std::size_t changes = clampedChanges(h);

	// 24 kHz is half the rate: told from the step's block, once, while the ramp runs on.
	h.live<eq::freqRow>(0, 24000.0);
	player.play(120, sine(1000.0, 0.5));
	CHECK(clampedNow(h));
	const std::vector<float> clampedFrames = player.play(4800, sine(1000.0, 0.5))[0];
	CHECK(std::ranges::all_of(clampedFrames, [](float y) { return std::isfinite(y) && std::abs(y) <= 1.0F; }));
	CHECK(clampedChanges(h) == changes + 1);
	h.live<eq::freqRow>(0, 23000.0);
	player.play(120, sine(1000.0, 0.5));
	CHECK_FALSE(clampedNow(h));
	player.play(4800, sine(1000.0, 0.5));
	CHECK(clampedChanges(h) == changes + 2);

	// Band 2 at 24 kHz is told only once it is active.
	h.live<eq::bandsRow>(2u);
	player.play(120, sine(1000.0, 0.5));
	CHECK(clampedNow(h));
	CHECK(clampedChanges(h) == changes + 3);
}

TEST_CASE("A change of any band's row or of bands is a retune: no hook, no restart, no swap", "[eq]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const std::size_t healths = h->healths().size();
	CHECK(h.change({{"bands", 3}, {"type.2", "notch"}, {"freqHz.3", 200.0}, {"gainDb.1", -3.0}, {"q.2", 4.0}}) ==
	      ear::NodeOutcome::retune);
	h.process();
	CHECK(h->healths().size() == healths);
	CHECK(h.swaps() == 0);
}

TEST_CASE("A reshape of channels plays the kept channels on sample for sample, never stopping", "[eq][reshape]") {
	const NodeSettings settings{{"channels", 2},      {"bands", 2},       {"type.1", "lowShelf"},
	                            {"freqHz.1", 200.0},  {"gainDb.1", 9.0},  {"type.2", "peak"},
	                            {"freqHz.2", 1500.0}, {"gainDb.2", -6.0}, {"q.2", 4.0}};
	const auto noise = [](std::size_t c, std::uint64_t n) {
		std::uint32_t state = static_cast<std::uint32_t>(n * 2654435761U + c * 40503U + 12345U);
		state = state * 1664525U + 1013904223U;
		return static_cast<float>(state >> 8) / static_cast<float>(1U << 23) - 1.0F;
	};
	Harness plain({.format = format});
	Harness shaped({.format = format, .autoComplete = false});
	running(plain, settings);
	running(shaped, settings);
	Player plainPlayer(plain);
	Player shapedPlayer(shaped);
	REQUIRE(shapedPlayer.play(4800, noise) == plainPlayer.play(4800, noise));
	// A type fade in flight, too.
	plain.live<eq::typeRow>(0, Response::highShelf);
	shaped.live<eq::typeRow>(0, Response::highShelf);
	REQUIRE(shapedPlayer.play(240, noise) == plainPlayer.play(240, noise));

	NodeSettings wider = settings;
	wider["channels"] = 4;
	wider["type.1"] = "highShelf";
	CHECK(shaped.change(wider) == ear::NodeOutcome::reshape);
	CHECK(shaped.phase() == "reconfiguring");
	Frames reshaped = shapedPlayer.play(120, noise);
	shaped->completeBarrier();
	CHECK(shaped.phase() == "running");
	const Frames more = shapedPlayer.play(4800, noise);
	const Frames expected = plainPlayer.play(4920, noise);
	REQUIRE(reshaped.size() == 4);
	for (std::size_t c = 0; c < 4; ++c) reshaped[c].insert(reshaped[c].end(), more[c].begin(), more[c].end());
	for (std::size_t c = 0; c < 2; ++c) {
		INFO(c);
		CHECK(reshaped[c] == expected[c]);
	}
	CHECK(std::ranges::any_of(reshaped[3], [](float y) { return y != 0.0F; }));
	CHECK(shaped.swaps() == 1);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));
	CHECK(shaped->latencyPlan().pairs == std::vector<ear::BankPair>{{"in", "out"}});

	// And back to 2, the kept channels on.
	NodeSettings narrower = wider;
	narrower["channels"] = 2;
	CHECK(shaped.change(narrower) == ear::NodeOutcome::reshape);
	shaped->completeBarrier();
	const Frames back = shapedPlayer.play(2400, noise);
	const Frames backExpected = plainPlayer.play(2400, noise);
	for (std::size_t c = 0; c < 2; ++c) CHECK(back[c] == backExpected[c]);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));
}

TEST_CASE("A start after a stop plays from rest, as a new node does, with nothing left from before the stop", "[eq]") {
	const NodeSettings settings{{"channels", 1}, {"type.1", "lowPass"}, {"freqHz.1", 100.0}, {"q.1", 4.0}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	player.play(4800, [](std::size_t, std::uint64_t) { return 0.9F; });
	h.live<eq::bandsRow>(2u); // a band fading in when it stops
	player.play(240, [](std::size_t, std::uint64_t) { return 0.9F; });
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	h.live<eq::bandsRow>(1u);
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");

	Harness fresh({.format = format});
	REQUIRE_FALSE(fresh.parse(settings));
	fresh.add();
	fresh.blockReady();
	if (fresh.phase() != "running") fresh->completeBarrier();
	REQUIRE(fresh.phase() == "running");
	Player restarted(h);
	Player anew(fresh);
	const auto signal = sine(440.0, 0.5);
	CHECK(restarted.play(4800, signal) == anew.play(4800, signal));
}

TEST_CASE("Eq runs 8 bands on 64 channels with every output written while every row ramps", "[eq]") {
	Harness h({.format = format});
	REQUIRE_FALSE(h.parse({{"channels", 64}, {"bands", 8}}));
	h.add();
	h.blockReady();
	REQUIRE(h.phase() == "running");
	for (std::size_t k = 0; k < eq::maxBands; ++k) {
		h.live<eq::typeRow>(k, everyResponse[k]);
		h.live<eq::freqRow>(k, 100.0 * static_cast<double>(k + 1));
		h.live<eq::gainRow>(k, 3.0);
		h.live<eq::qRow>(k, 2.0);
	}
	Player player(h);
	const Frames frames = player.play(256 * 8, sine(1000.0, 0.25), 256);
	CHECK(h.unwritten() == 0);
	for (const std::vector<float>& channel : frames)
		CHECK(std::ranges::all_of(channel, [](float y) { return std::isfinite(y); }));
	CHECK(frames[0] == frames[63]);
}
