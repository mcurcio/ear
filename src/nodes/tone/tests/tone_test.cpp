// The "tone" node type through its type harness, by the handles its spec declares (tone_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every claim is read from the audio
// its code writes, frame for frame against a model of the sine docs/node-types.md#tone says it plays, its glides with
// no click as a bounded step from one frame to the next. What holds for every type together is test/nodes/'s.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/nodes/tone.hpp"
#include "ear/testing/type_harness.hpp"
#include "tone_spec.hpp"

namespace {
namespace tone = ear::nodes::tone;
using Harness = ear::testing::TypeHarness<tone::spec, tone::Tone>;
using ear::NodeSettings;
using Frames = std::vector<std::vector<float>>;

constexpr double pi = std::numbers::pi;
constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};
/// 20 ms at 48 kHz: a glide of either row.
constexpr std::uint32_t glide = 960;
/// The frames a running node has played before a test reads it: two blocks of 256, past the start's 5 ms fade-in.
constexpr std::uint32_t settled = 512;

/// A running node with `settings`, past the start's fade-in.
void running(Harness& h, const NodeSettings& settings) {
	REQUIRE_FALSE(h.parse(settings));
	h.add();
	h.blockReady();
	if (h.phase() != "running") h->completeBarrier(); // autoComplete off: the start's drive
	REQUIRE(h.phase() == "running");
	h.process(256);
	h.process(256);
	REQUIRE(h.lastFadeGain(tone::out) == 1.0F);
}

/// Every output channel's next `total` frames, in blocks of `block`.
Frames play(Harness& h, std::uint32_t total, std::uint32_t block = 120) {
	Frames frames(h->ports().outputs().size());
	for (std::uint32_t done = 0; done < total; done += block) {
		const std::uint32_t size = std::min(block, total - done);
		h.process(size);
		for (std::size_t c = 0; c < frames.size(); ++c) {
			const auto part = h.output(tone::out, c);
			frames[c].insert(frames[c].end(), part.begin(), part.begin() + size);
		}
	}
	return frames;
}

/// The sine as docs/node-types.md#tone says it plays: its phase from 0 at the start, moved each frame by that frame's
/// frequency over the rate (at most 0.499 cycles), each frame its level's factor times the sine of its phase.
class Model {
public:
	explicit Model(double rate) : rate_(rate) {}
	float next(float hertz, float levelDb) {
		const float sample = tone::levelToFactor(levelDb) * static_cast<float>(std::sin(2.0 * pi * cycles_));
		cycles_ += std::min(static_cast<double>(hertz) / rate_, 0.499);
		if (cycles_ >= 1.0) cycles_ -= 1.0;
		return sample;
	}
	/// `frames` steady frames.
	std::vector<float> steady(std::uint32_t frames, float hertz, float levelDb) {
		std::vector<float> out(frames);
		for (float& y : out) y = next(hertz, levelDb);
		return out;
	}

private:
	double rate_;
	double cycles_ = 0.0;
};

/// Frame k of a 20 ms ramp from `from` to `to` (docs/writing-a-node-type.md#live-rows): on the logarithm for a log
/// taper, else in the row's unit, computed in double and given as float.
float ramped(double from, double to, std::uint32_t k, bool log) {
	const double t = std::min(1.0, static_cast<double>(k + 1) / glide);
	if (log) return static_cast<float>(std::exp(std::log(from) + (std::log(to) - std::log(from)) * t));
	return static_cast<float>(from + (to - from) * t);
}

/// Frames `got` equal `want` within `margin`, frame by frame.
void requireEqual(const std::vector<float>& got, const std::vector<float>& want, float margin = 1e-6F) {
	REQUIRE(got.size() == want.size());
	for (std::size_t i = 0; i < got.size(); ++i) {
		INFO("frame " << i);
		REQUIRE(std::abs(got[i] - want[i]) <= margin);
	}
}

/// The largest step from one frame to the next.
float largestStep(const std::vector<float>& frames) {
	float largest = 0.0F;
	for (std::size_t i = 1; i < frames.size(); ++i) largest = std::max(largest, std::abs(frames[i] - frames[i - 1]));
	return largest;
}

/// The largest magnitude of any frame.
float largestMagnitude(const std::vector<float>& frames) {
	float largest = 0.0F;
	for (const float y : frames) largest = std::max(largest, std::abs(y));
	return largest;
}

/// The most a sine of peak `amplitude` at `hz` steps in a frame at 48 kHz.
double sineStep(double hz, double amplitude) { return 2.0 * std::sin(pi * hz / 48000.0) * amplitude; }

bool told(Harness& h, ear::NodePhase phase) {
	return std::ranges::any_of(h->healths(), [&](const ear::NodeHealth& one) { return one.phase == phase; });
}

bool clampedNow(const Harness& h) { return std::get<bool>(h.status<tone::clamped>()); }

std::size_t clampedChanges(const Harness& h) {
	return static_cast<std::size_t>(std::ranges::count_if(
		h.statusRecord(), [](const ear::testing::SeenStatus& seen) { return seen.field == "clamped" && !seen.reset; }));
}

} // namespace

TEST_CASE("Tone declares out.1 to out.N by channels, one by default, no inputs and no latency path", "[tone]") {
	CHECK(ear::nodes::makeToneNodeType()->name() == "tone");
	Harness h;
	REQUIRE_FALSE(h.parse(NodeSettings::object())); // {} would be JSON null, which tone refuses
	CHECK(h->ports().inputs().empty());
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1"});
	REQUIRE_FALSE(h.parse({{"channels", 64}}));
	CHECK(h->ports().outputs().size() == 64);

	const auto type = ear::nodes::makeToneNodeType();
	CHECK(type->changeOf("freqHz") == ear::setting::Change::live);
	CHECK(type->changeOf("levelDb") == ear::setting::Change::live);
	CHECK(type->changeOf("channels") == ear::setting::Change::inPlace);

	Harness node({.format = format});
	running(node, NodeSettings::object());
	CHECK(node->latencyPlan().pairs.empty());
}

TEST_CASE("Tone plays a sine at freqHz and levelDb from phase 0, the same on every channel", "[tone]") {
	for (const double hz : {10.0, 440.0, 1000.0, 15000.0, 23900.0}) {
		for (const double db : {-20.0, -6.0, 0.0}) {
			INFO(hz << " Hz at " << db << " dB");
			Harness h({.format = format});
			running(h, {{"freqHz", hz}, {"levelDb", db}, {"channels", 2}});
			Model model(48000.0);
			model.steady(settled, static_cast<float>(hz), static_cast<float>(db));
			const Frames frames = play(h, 4800);
			CHECK(h.unwritten() == 0);
			requireEqual(frames[0], model.steady(4800, static_cast<float>(hz), static_cast<float>(db)));
			CHECK(frames[1] == frames[0]);
			// Its peak is the level: a sine of 10^(db/20), never above it.
			const float peak = largestMagnitude(frames[0]);
			CHECK(peak <= static_cast<float>(std::pow(10.0, db / 20.0)) * (1.0F + 1e-6F));
			if (hz <= 1000.0) CHECK(peak >= static_cast<float>(std::pow(10.0, db / 20.0)) * 0.999F);
		}
	}
	// At 44.1 kHz too: the step is the frequency over that rate.
	Harness h({.format = {.rate = ear::SampleRate::fixed<44100>(), .maxBlock = 256}});
	running(h, NodeSettings::object());
	Model model(44100.0);
	model.steady(settled, 1000.0F, -20.0F);
	requireEqual(play(h, 4410)[0], model.steady(4410, 1000.0F, -20.0F));
}

TEST_CASE("Tone at levelDb -90 is exact zeros, and a level ramped down to it is exact zeros once it lands", "[tone]") {
	Harness silent({.format = format});
	running(silent, {{"levelDb", -90.0}});
	const Frames zeros = play(silent, 4800);
	CHECK(std::ranges::all_of(zeros[0], [](float y) { return y == 0.0F; }));

	Harness h({.format = format});
	running(h, NodeSettings::object());
	h.live<tone::levelRow>(-90.0);
	const std::vector<float> down = play(h, glide + 4800)[0];
	CHECK(std::ranges::any_of(down.begin(), down.begin() + glide - 1, [](float y) { return y != 0.0F; }));
	CHECK(std::ranges::all_of(down.begin() + glide - 1, down.end(), [](float y) { return y == 0.0F; }));
}

TEST_CASE("A change of freqHz glides on its logarithm over 20 ms with no jump of the phase", "[tone]") {
	Harness h({.format = format});
	running(h, {{"levelDb", -6.0}});
	Model model(48000.0);
	model.steady(settled, 1000.0F, -6.0F);
	requireEqual(play(h, 480)[0], model.steady(480, 1000.0F, -6.0F));

	h.live<tone::freqRow>(4000.0);
	const std::vector<float> up = play(h, glide + 960)[0];
	std::vector<float> want;
	Model linear = model; // the same sine glided in Hz rather than on the logarithm, to tell the two apart
	float apart = 0.0F;
	for (std::uint32_t k = 0; k < glide + 960; ++k) {
		want.push_back(model.next(ramped(1000.0, 4000.0, k, true), -6.0F));
		apart = std::max(apart, std::abs(want.back() - linear.next(ramped(1000.0, 4000.0, k, false), -6.0F)));
	}
	requireEqual(up, want);
	CHECK(apart > 0.1F); // the frames above tell a glide on the logarithm from one in Hz
	// No click: no step larger than the fastest sine's own.
	CHECK(largestStep(up) <= sineStep(4000.0, 0.5012) * 1.0001);
	// Halfway in time it is halfway in pitch: at frame 479 the step is that of 2 kHz.
	CHECK(std::abs(ramped(1000.0, 4000.0, glide / 2 - 1, true) - 2000.0F) <= 0.01F);

	// A change mid-glide restarts from where the frequency is, with a whole 20 ms.
	h.live<tone::freqRow>(250.0);
	const std::vector<float> partway = play(h, 240)[0];
	std::vector<float> partwayWant;
	for (std::uint32_t k = 0; k < 240; ++k) partwayWant.push_back(model.next(ramped(4000.0, 250.0, k, true), -6.0F));
	requireEqual(partway, partwayWant);
	const float reached = ramped(4000.0, 250.0, 239, true);
	h.live<tone::freqRow>(8000.0);
	const std::vector<float> turned = play(h, glide + 480)[0];
	std::vector<float> turnedWant;
	for (std::uint32_t k = 0; k < glide + 480; ++k)
		turnedWant.push_back(model.next(ramped(reached, 8000.0, k, true), -6.0F));
	requireEqual(turned, turnedWant);
	CHECK(largestStep(turned) <= sineStep(8000.0, 0.5012) * 1.0001);
}

TEST_CASE("A change of levelDb ramps in dB over 20 ms, every step bounded", "[tone]") {
	Harness h({.format = format});
	running(h, {{"freqHz", 440.0}});
	Model model(48000.0);
	model.steady(settled, 440.0F, -20.0F);
	play(h, 480);
	model.steady(480, 440.0F, -20.0F);

	h.live<tone::levelRow>(0.0);
	const std::vector<float> up = play(h, glide + 480)[0];
	std::vector<float> want;
	float levelStep = 0.0F;
	for (std::uint32_t k = 0; k < glide + 480; ++k) {
		want.push_back(model.next(440.0F, ramped(-20.0, 0.0, k, false)));
		levelStep = std::max(levelStep, tone::levelToFactor(ramped(-20.0, 0.0, k, false)) -
		                                    tone::levelToFactor(ramped(-20.0, 0.0, k == 0 ? 0 : k - 1, false)));
	}
	requireEqual(up, want);
	CHECK(levelStep < 0.0025F); // 0.9 over 960 frames, steepest at the top
	CHECK(largestStep(up) <= sineStep(440.0, 1.0) + levelStep + 1e-6);
	CHECK(std::ranges::all_of(up, [](float y) { return std::abs(y) <= 1.0F; }));
}

TEST_CASE("clamped changes once as a set frequency crosses half the graph rate, never during a glide, and a clamped "
          "tone plays just below it",
          "[tone]") {
	Harness h({.format = format});
	running(h, {{"freqHz", 20000.0}});
	Model model(48000.0);
	model.steady(settled, 20000.0F, -20.0F);
	CHECK_FALSE(clampedNow(h));
	const std::size_t changes = clampedChanges(h);

	h.live<tone::freqRow>(24000.0); // half the rate: told from the change's block, once, while the glide runs on
	const std::vector<float> high = play(h, glide + 4800)[0];
	CHECK(clampedNow(h));
	CHECK(clampedChanges(h) == changes + 1);
	std::vector<float> want;
	for (std::uint32_t k = 0; k < glide + 4800; ++k)
		want.push_back(model.next(ramped(20000.0, 24000.0, k, true), -20.0F));
	requireEqual(high, want);
	// At 0.499 cycles a frame it is a sine of 23952 Hz, its level held: never silent, never above it.
	const std::vector<float> tail(high.end() - 4800, high.end());
	CHECK(largestMagnitude(tail) >= 0.099F);
	CHECK(largestMagnitude(tail) <= tone::levelToFactor(-20.0F));

	h.live<tone::freqRow>(23000.0);
	play(h, 120);
	CHECK_FALSE(clampedNow(h));
	play(h, 4800);
	CHECK(clampedChanges(h) == changes + 2);

	// At 44.1 kHz the bound is 0.499 of 44.1 kHz.
	Harness cd({.format = {.rate = ear::SampleRate::fixed<44100>(), .maxBlock = 256}});
	running(cd, {{"freqHz", 22000.0}});
	CHECK_FALSE(clampedNow(cd));
	cd.live<tone::freqRow>(22050.0);
	play(cd, 120);
	CHECK(clampedNow(cd));
}

TEST_CASE("A change of freqHz and levelDb is a retune: no hook, no restart, no swap", "[tone]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const std::size_t healths = h->healths().size();
	CHECK(h.change({{"freqHz", 220.0}, {"levelDb", -3.0}}) == ear::NodeOutcome::retune);
	h.process();
	CHECK(h->healths().size() == healths);
	CHECK(h.swaps() == 0);
}

TEST_CASE("A reshape of channels mid-glide plays the sine on sample for sample, an added channel in step from its "
          "first frame, never stopping",
          "[tone][reshape]") {
	Harness plain({.format = format});
	Harness shaped({.format = format, .autoComplete = false});
	running(plain, NodeSettings::object());
	running(shaped, NodeSettings::object());
	REQUIRE(play(shaped, 480) == play(plain, 480));
	plain.live<tone::freqRow>(3000.0);
	shaped.live<tone::freqRow>(3000.0);
	REQUIRE(play(shaped, 240) == play(plain, 240));

	CHECK(shaped.change({{"channels", 3}, {"freqHz", 3000.0}}) == ear::NodeOutcome::reshape);
	CHECK(shaped.phase() == "reconfiguring");
	Frames reshaped = play(shaped, 120);
	shaped->completeBarrier();
	CHECK(shaped.phase() == "running");
	const Frames more = play(shaped, glide + 480);
	const Frames expected = play(plain, glide + 600);
	REQUIRE(reshaped.size() == 3);
	for (std::size_t c = 0; c < 3; ++c) {
		reshaped[c].insert(reshaped[c].end(), more[c].begin(), more[c].end());
		INFO(c);
		CHECK(reshaped[c] == expected[0]);
	}
	CHECK(shaped.swaps() == 1);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));

	CHECK(shaped.change({{"channels", 1}, {"freqHz", 3000.0}}) == ear::NodeOutcome::reshape);
	shaped->completeBarrier();
	CHECK(play(shaped, 2400)[0] == play(plain, 2400)[0]);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));
}

TEST_CASE("A start after a stop plays from phase 0, as a new node does, with a value changed while stopped", "[tone]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	play(h, 1000);
	h.live<tone::freqRow>(2000.0); // a glide in flight when it stops
	play(h, 240);
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	h.live<tone::freqRow>(500.0);
	h.live<tone::levelRow>(-12.0);
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");

	Harness fresh({.format = format});
	REQUIRE_FALSE(fresh.parse({{"freqHz", 500.0}, {"levelDb", -12.0}}));
	fresh.add();
	fresh.blockReady();
	if (fresh.phase() != "running") fresh->completeBarrier();
	REQUIRE(fresh.phase() == "running");
	CHECK(play(h, 4800) == play(fresh, 4800));
}

TEST_CASE("Tone writes every output of 64 channels while both rows glide", "[tone]") {
	Harness h({.format = format});
	running(h, {{"channels", 64}});
	h.live<tone::freqRow>(5000.0);
	h.live<tone::levelRow>(-3.0);
	const Frames frames = play(h, 256 * 8, 256);
	CHECK(h.unwritten() == 0);
	for (const std::vector<float>& channel : frames) {
		CHECK(std::ranges::all_of(channel, [](float y) { return std::isfinite(y) && std::abs(y) <= 1.0F; }));
		CHECK(channel == frames[0]);
	}
}
