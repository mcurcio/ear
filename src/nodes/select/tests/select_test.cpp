// The "select" node type through its type harness, by the handles its spec declares (select_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every weight is read from the audio
// its code writes. What holds for every type together is test/nodes/'s.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/latency.hpp"
#include "ear/nodes/select.hpp"
#include "ear/testing/type_harness.hpp"
#include "select_spec.hpp"

namespace {
namespace select = ear::nodes::select;
using Harness = ear::testing::TypeHarness<select::spec, select::Select>;
using ear::NodeSettings;
using select::Input;

constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};
/// fadeMs 50 at 48 kHz.
constexpr std::uint32_t fade50 = 2400;
/// The most a weight may move from one frame to the next in a fade of `frames`: a quarter cosine's steepest step, and
/// the rising weight's, sqrt(1 − taken × cos²θ), is no steeper (its slope in θ is at most 1).
constexpr float stepBound(std::uint32_t frames) { return static_cast<float>(std::numbers::pi / 2.0 / frames) + 1e-6F; }

/// Feeds that make each weight readable from the audio: channel k (k from 0, below the input count) carries input k
/// alone, at 1, so out.<k + 1> is input k's weight; the last channel carries in1 at 1 and in2 at -1, the design's two
/// DC inputs, so it is w1 − w2.
void feedWeights(Harness& h, std::size_t inputs) {
	for (std::size_t k = 0; k < select::maxInputs; ++k) {
		const std::string bank = "in" + std::to_string(k + 1);
		const auto& names = h->ports().bank(bank).ports;
		for (std::size_t c = 0; c < names.size(); ++c) {
			float level = c == k && c < inputs ? 1.0F : 0.0F;
			if (c + 1 == names.size()) level = k == 0 ? 1.0F : (k == 1 ? -1.0F : 0.0F);
			std::ranges::fill(h->input(names[c]), level);
		}
	}
}

/// Every channel of input bank `in<input + 1>` holds `level` on every frame.
void feedInput(Harness& h, std::size_t input, float level) {
	const std::string bank = "in" + std::to_string(input + 1);
	for (const ear::PortName& port : h->ports().bank(bank).ports) std::ranges::fill(h->input(port), level);
}

/// A running node with `settings`, past the start's 5 ms fade-in.
void running(Harness& h, const NodeSettings& settings) {
	REQUIRE_FALSE(h.parse(settings));
	h.add();
	h.blockReady();
	if (h.phase() != "running") h->completeBarrier(); // autoComplete off: the start's drive
	REQUIRE(h.phase() == "running");
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(select::out) == 1.0F);
}

/// Every frame of out.<channel + 1> over the last cycle is `value` within `margin` (0: exactly).
bool plays(const Harness& h, std::size_t channel, float value, float margin = 0.0F) {
	return std::ranges::all_of(h.output(select::out, channel),
	                           [&](float sample) { return std::abs(sample - value) <= margin; });
}

/// Frame by frame, every output channel over `total` frames in blocks of `block`: frames[c][i].
using Frames = std::vector<std::vector<float>>;
Frames outputsOver(Harness& h, std::uint32_t total, std::uint32_t block = 256) {
	Frames frames(h->ports().outputs().size());
	for (std::uint32_t done = 0; done < total; done += block) {
		const std::uint32_t size = std::min(block, total - done);
		h.process(size);
		for (std::size_t c = 0; c < frames.size(); ++c) {
			const std::span<const float> part = h.output(select::out, c);
			frames[c].insert(frames[c].end(), part.begin(), part.begin() + size);
		}
	}
	return frames;
}

void append(Frames& to, const Frames& more) {
	for (std::size_t c = 0; c < to.size(); ++c) to[c].insert(to[c].end(), more[c].begin(), more[c].end());
}

/// The largest step from one frame to the next, starting from `before`.
float largestStep(const std::vector<float>& frames, float before) {
	float largest = 0.0F;
	for (const float sample : frames) {
		largest = std::max(largest, std::abs(sample - before));
		before = sample;
	}
	return largest;
}

/// The sum of the squares of the first `inputs` channels' weights on frame i.
double power(const Frames& frames, std::size_t inputs, std::size_t i) {
	double sum = 0.0;
	for (std::size_t k = 0; k < inputs; ++k) sum += static_cast<double>(frames[k][i]) * frames[k][i];
	return sum;
}

std::string playingNow(const Harness& h) { return std::get<std::string>(h.status<select::playing>()); }

/// How many times `playing` has changed.
std::size_t playingChanges(const Harness& h) {
	return static_cast<std::size_t>(std::ranges::count_if(
		h.statusRecord(), [](const ear::testing::SeenStatus& seen) { return seen.field == "playing" && !seen.reset; }));
}

bool told(Harness& h, ear::NodePhase phase) {
	return std::ranges::any_of(h->healths(), [&](const ear::NodeHealth& one) { return one.phase == phase; });
}

std::vector<ear::BankPair> pathsTo(std::size_t inputs) {
	std::vector<ear::BankPair> pairs;
	for (std::size_t k = 1; k <= inputs; ++k) pairs.push_back({"in" + std::to_string(k), "out"});
	return pairs;
}

/// The plan's paths are in1..in<inputs> to out, each of no delay.
void pathsAre(Harness& h, std::size_t inputs) {
	const ear::LatencyPlan& plan = h->latencyPlan();
	CHECK(plan.pairs == pathsTo(inputs));
	REQUIRE(plan.onPair.size() == inputs);
	for (const auto& [pair, delay] : plan.onPair) CHECK(delay == ear::Delay{ear::Latency{0, 0}});
	CHECK(plan.onBank.empty());
	CHECK(plan.beyond.empty());
}

} // namespace

TEST_CASE("Select declares in1 to in8 and out, the banks beyond inputs with no members, and input and fadeMs live",
          "[select]") {
	CHECK(ear::nodes::makeSelectNodeType()->name() == "select");
	Harness h;
	REQUIRE_FALSE(h.parse(NodeSettings::object()));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in1.1", "in1.2", "in2.1", "in2.2"});
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1", "out.2"});
	REQUIRE_FALSE(h.parse({{"inputs", 3}, {"channels", 1}}));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in1.1", "in2.1", "in3.1"});
	for (const std::string_view bank : {"in4", "in5", "in6", "in7", "in8"}) {
		INFO(bank);
		CHECK(h->ports().bank(bank).ports.empty());
	}
	REQUIRE_FALSE(h.parse({{"inputs", 8}, {"channels", 64}}));
	CHECK(h->ports().inputs().size() == 512);
	CHECK(h->ports().outputs().size() == 64);

	const auto type = ear::nodes::makeSelectNodeType();
	CHECK(type->changeOf("inputs") == ear::setting::Change::inPlace);
	CHECK(type->changeOf("channels") == ear::setting::Change::inPlace);
	CHECK(type->changeOf("input") == ear::setting::Change::live);
	CHECK(type->changeOf("fadeMs") == ear::setting::Change::live);
}

TEST_CASE("Select plays the input chosen alone, channel by channel, and none plays silence", "[select]") {
	Harness h({.format = format});
	running(h, {{"inputs", 3}, {"input", "in2"}});
	feedInput(h, 0, 0.25F);
	feedInput(h, 1, 0.5F);
	feedInput(h, 2, -0.75F);
	std::ranges::fill(h.input(select::in2, 1), -0.125F);
	h.process();
	CHECK(plays(h, 0, 0.5F));
	CHECK(plays(h, 1, -0.125F));
	CHECK(playingNow(h) == "in2");

	Harness none({.format = format});
	running(none, {{"input", "none"}});
	feedInput(none, 0, 1.0F);
	feedInput(none, 1, 1.0F);
	none.process();
	CHECK(plays(none, 0, 0.0F));
	CHECK(plays(none, 1, 0.0F));
	CHECK(playingNow(none) == "none");

	// An input beyond inputs plays as none, never refused.
	Harness beyond({.format = format});
	running(beyond, {{"inputs", 2}, {"input", "in3"}});
	feedInput(beyond, 0, 1.0F);
	feedInput(beyond, 1, 1.0F);
	beyond.process();
	CHECK(plays(beyond, 0, 0.0F));
	CHECK(playingNow(beyond) == "none");
}

TEST_CASE("A step of input crossfades at equal power over fadeMs, landing on its last frame", "[select]") {
	Harness h({.format = format});
	running(h, {{"channels", 3}});
	feedWeights(h, 2);
	h.process();
	REQUIRE(plays(h, 0, 1.0F));
	REQUIRE(plays(h, 1, 0.0F));
	const std::size_t changes = playingChanges(h);

	h.live<select::inputRow>(Input::in2);
	const Frames frames = outputsOver(h, fade50 + 256, 100);
	// Frame i is the fade's (i + 1)th step of 2400: in1 falls as cos θ and in2 rises as sin θ, θ = π/2 × (i + 1)/2400.
	for (const std::size_t i : {std::size_t{0}, std::size_t{599}, std::size_t{1199}, std::size_t{1799}}) {
		INFO(i);
		const double theta = std::numbers::pi / 2.0 * static_cast<double>(i + 1) / fade50;
		CHECK(frames[0][i] == Approx(std::cos(theta)).margin(1e-6));
		CHECK(frames[1][i] == Approx(std::sin(theta)).margin(1e-6));
		CHECK(frames[2][i] == Approx(std::cos(theta) - std::sin(theta)).margin(2e-6));
	}
	CHECK(frames[0][1199] == Approx(std::numbers::sqrt2 / 2.0).margin(1e-6)); // the middle: 3 dB down each, no dip
	CHECK(frames[1][fade50 - 2] < 1.0F);
	CHECK(frames[0][fade50 - 1] == 0.0F);
	CHECK(frames[1][fade50 - 1] == 1.0F);
	for (std::size_t i = 0; i < frames[0].size(); ++i) {
		INFO(i);
		REQUIRE(std::abs(power(frames, 2, i) - 1.0) <= 1e-6);
	}
	CHECK(largestStep(frames[0], 1.0F) <= stepBound(fade50));
	CHECK(largestStep(frames[1], 0.0F) <= stepBound(fade50));
	// playing named in2 from the step's block on, once.
	CHECK(playingNow(h) == "in2");
	CHECK(playingChanges(h) == changes + 1);
}

TEST_CASE("A step in the middle of a fade fades from where the weights are, at equal power throughout", "[select]") {
	Harness h({.format = format});
	running(h, {{"inputs", 3}, {"channels", 4}});
	feedWeights(h, 3);
	h.process();
	const std::size_t changes = playingChanges(h);

	h.live<select::inputRow>(Input::in2);
	Frames frames = outputsOver(h, 1200, 100);
	CHECK(playingNow(h) == "in2");
	const float w1 = frames[0].back();
	const float w2 = frames[1].back();
	REQUIRE(w1 == Approx(std::numbers::sqrt2 / 2.0).margin(1e-6));
	h.live<select::inputRow>(Input::in3);
	append(frames, outputsOver(h, fade50 + 256, 100));
	CHECK(playingNow(h) == "in3");
	CHECK(playingChanges(h) == changes + 2); // once per step, never while a fade runs

	// From where it was: in1 and in2 each fall as cos θ from their weights at the step, in3 rises from 0.
	const double theta = std::numbers::pi / 2.0 / fade50;
	CHECK(frames[0][1200] == Approx(w1 * std::cos(theta)).margin(1e-6));
	CHECK(frames[1][1200] == Approx(w2 * std::cos(theta)).margin(1e-6));
	CHECK(frames[2][1199] == 0.0F);
	CHECK(frames[3][1200] == Approx(frames[0][1200] - frames[1][1200]).margin(2e-6)); // the two DC inputs, 1 and -1
	CHECK(frames[0][1200 + fade50 - 1] == 0.0F);
	CHECK(frames[1][1200 + fade50 - 1] == 0.0F);
	CHECK(frames[2][1200 + fade50 - 1] == 1.0F);
	for (std::size_t i = 0; i < frames[0].size(); ++i) {
		INFO(i);
		REQUIRE(std::abs(power(frames, 3, i) - 1.0) <= 1e-6);
		// in1 only ever falls; in2 rises until the second step and only falls after it.
		if (i > 0) {
			REQUIRE(frames[0][i] <= frames[0][i - 1]);
			if (i < 1200) REQUIRE(frames[1][i] >= frames[1][i - 1]);
			else REQUIRE(frames[1][i] <= frames[1][i - 1]);
		}
	}
	for (std::size_t k = 0; k < 3; ++k) {
		INFO(k);
		CHECK(largestStep(frames[k], k == 0 ? 1.0F : 0.0F) <= stepBound(fade50));
	}
}

TEST_CASE("fadeMs 0 cuts at the step's first frame, and a fade in flight finishes at its own length", "[select]") {
	Harness cut({.format = format});
	running(cut, {{"channels", 3}, {"fadeMs", 0}});
	feedWeights(cut, 2);
	cut.process();
	cut.live<select::inputRow>(Input::in2);
	cut.process();
	CHECK(plays(cut, 0, 0.0F));
	CHECK(plays(cut, 1, 1.0F));
	CHECK(plays(cut, 2, -1.0F));
	CHECK(playingNow(cut) == "in2");
	cut.live<select::inputRow>(Input::none);
	cut.process();
	for (std::size_t c = 0; c < 3; ++c) {
		CHECK(std::ranges::all_of(cut.output(select::out, c), [](float sample) { return std::isfinite(sample); }));
		CHECK(plays(cut, c, 0.0F));
	}
	CHECK(playingNow(cut) == "none");

	// A step of fadeMs mid-fade leaves the fade in flight at its 50 ms; the next step takes the new 10 ms.
	Harness h({.format = format});
	running(h, {{"channels", 3}});
	feedWeights(h, 2);
	h.process();
	h.live<select::inputRow>(Input::in2);
	Frames frames = outputsOver(h, 500, 100);
	h.live<select::fadeRow>(10u);
	append(frames, outputsOver(h, fade50 - 500 + 100, 100));
	CHECK(frames[1][fade50 - 2] < 1.0F);
	CHECK(frames[1][fade50 - 1] == 1.0F);
	h.live<select::inputRow>(Input::in1);
	frames = outputsOver(h, 600, 100);
	CHECK(frames[0][478] < 1.0F);
	CHECK(frames[0][479] == 1.0F);
	CHECK(largestStep(frames[0], 0.0F) <= stepBound(480));
}

TEST_CASE("A change of input or fadeMs is a retune: no hook, no restart, no swap", "[select]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const std::size_t healths = h->healths().size();
	CHECK(h.change({{"input", "in2"}, {"fadeMs", 0}}) == ear::NodeOutcome::retune);
	feedInput(h, 1, 0.5F);
	h.process();
	CHECK(plays(h, 0, 0.5F));
	CHECK(h->healths().size() == healths);
	CHECK(h.swaps() == 0);
}

TEST_CASE("A reshape in the middle of a fade carries the fade on sample for sample, never stopping",
          "[select][reshape]") {
	// The same fade in two nodes, one of them reshaped from 2 inputs to 3 a third of the way in: the kept channels'
	// frames are equal throughout.
	Harness plain({.format = format});
	Harness shaped({.format = format, .autoComplete = false});
	running(plain, {{"channels", 3}});
	running(shaped, {{"channels", 3}});
	feedWeights(plain, 2);
	feedWeights(shaped, 2);
	plain.process();
	shaped.process();
	plain.live<select::inputRow>(Input::in2);
	shaped.live<select::inputRow>(Input::in2);
	const Frames before = outputsOver(plain, 800, 100);
	REQUIRE(outputsOver(shaped, 800, 100) == before);

	CHECK(shaped.change({{"inputs", 3}, {"channels", 3}, {"input", "in2"}}) == ear::NodeOutcome::reshape);
	CHECK(shaped.phase() == "reconfiguring");
	feedWeights(shaped, 2);
	Frames reshaped = outputsOver(shaped, 100, 100);
	shaped->completeBarrier(); // the commit
	CHECK(shaped.phase() == "running");
	append(reshaped, outputsOver(shaped, fade50, 100));
	const Frames expected = outputsOver(plain, fade50 + 100, 100);
	for (std::size_t c = 0; c < 3; ++c) {
		INFO(c);
		CHECK(reshaped[c] == expected[c]);
	}
	CHECK(reshaped[1].back() == 1.0F);
	CHECK(shaped.swaps() == 1);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));
	pathsAre(shaped, 3);

	// Channels too: 3 to 4 while in2 plays, the kept channels on as they were.
	CHECK(shaped.change({{"inputs", 3}, {"channels", 4}, {"input", "in2"}}) == ear::NodeOutcome::reshape);
	shaped->completeBarrier();
	feedWeights(shaped, 3);
	shaped.process();
	CHECK(plays(shaped, 0, 0.0F));
	CHECK(plays(shaped, 1, 1.0F));
	CHECK(shaped->ports().outputs().size() == 4);
	pathsAre(shaped, 3);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));
}

TEST_CASE("Inputs lowered past the one chosen plays none, and raised again fades it back in", "[select][reshape]") {
	Harness h({.format = format});
	running(h, {{"inputs", 3}, {"channels", 4}, {"input", "in3"}});
	feedWeights(h, 3);
	h.process();
	REQUIRE(plays(h, 2, 1.0F));
	REQUIRE(playingNow(h) == "in3");

	CHECK(h.change({{"inputs", 2}, {"channels", 4}, {"input", "in3"}}) == ear::NodeOutcome::reshape);
	feedWeights(h, 2);
	for (int block = 0; block < 12; ++block) h.process();
	for (std::size_t c = 0; c < 3; ++c) CHECK(plays(h, c, 0.0F));
	CHECK(playingNow(h) == "none");

	CHECK(h.change({{"inputs", 3}, {"channels", 4}, {"input", "in3"}}) == ear::NodeOutcome::reshape);
	feedWeights(h, 3);
	const Frames frames = outputsOver(h, fade50 + 256, 100);
	CHECK(playingNow(h) == "in3");
	CHECK(frames[2][0] == Approx(std::sin(std::numbers::pi / 2.0 / fade50)).margin(1e-6)); // from silence
	CHECK(frames[2][fade50 - 1] == 1.0F);
	CHECK(largestStep(frames[2], 0.0F) <= stepBound(fade50));
	CHECK_FALSE(told(h, ear::NodePhase::stopping));
}

TEST_CASE("A start after a stop begins settled on the input chosen, with no fade left from before the stop",
          "[select]") {
	Harness h({.format = format});
	running(h, {{"channels", 3}});
	feedWeights(h, 2);
	h.live<select::inputRow>(Input::in2);
	for (int block = 0; block < 2; ++block) h.process(); // a fade in flight
	REQUIRE(h.output(select::out, 0).back() > 0.0F);
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	h.live<select::inputRow>(Input::in1); // chosen while stopped
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier(); // the start's drive
	REQUIRE(h.phase() == "running");
	feedWeights(h, 2);
	// Under the start's fade-in in1's channel rises, and in2's is exact zeros from the first frame: settled, no fade.
	for (int block = 0; block < 4; ++block) {
		h.process();
		CHECK(plays(h, 1, 0.0F));
	}
	CHECK(plays(h, 0, 1.0F));
	CHECK(playingNow(h) == "in1");
}

TEST_CASE("Select's paths run from each active input to out with no delay", "[select][latency]") {
	Harness h({.format = format});
	running(h, {{"inputs", 3}, {"input", "in3"}});
	pathsAre(h, 3);

	const ear::Ports& ports = h->ports();
	REQUIRE(ports.inputs().size() == 6);
	std::vector<std::optional<ear::Latency>> inputPeers(ports.inputs().size());
	std::vector<std::optional<ear::Latency>> outputPeers(ports.outputs().size());
	inputPeers[2] = ear::Latency{480, 480}; // in2.1
	outputPeers[1] = ear::Latency{256, 512};
	const ear::LatencyFacts facts = ear::workOut(ports, h->latencyPlan(), inputPeers, outputPeers);
	REQUIRE(facts.told.size() == 8);
	for (std::size_t port = 0; port < 6; ++port) CHECK(facts.told[port] == ear::Latency{256, 512});
	CHECK(facts.told[6] == ear::Latency{0, 480});

	// It holds no audio: an impulse at frame 100 of a block leaves at frame 100.
	h.input(select::in3, 0)[100] = 1.0F;
	h.process();
	const std::span<const float> played = h.output(select::out, 0);
	for (std::size_t i = 0; i < format.maxBlock; ++i) {
		INFO(i);
		CHECK(played[i] == (i == 100 ? 1.0F : 0.0F));
	}
}

TEST_CASE("Select runs 8 inputs of 64 channels with every output written through a fade", "[select]") {
	Harness h({.format = format});
	REQUIRE_FALSE(h.parse({{"inputs", 8}, {"channels", 64}, {"input", "in8"}}));
	h.add();
	h.blockReady();
	REQUIRE(h.phase() == "running");
	for (std::size_t k = 0; k < select::maxInputs; ++k) feedInput(h, k, static_cast<float>(k + 1) / 8.0F);
	h.live<select::inputRow>(Input::in4);
	for (int block = 0; block < 12; ++block) {
		h.process();
		CHECK(h.unwritten() == 0);
	}
	for (std::size_t c = 0; c < 64; ++c) CHECK(plays(h, c, 0.5F));
}
