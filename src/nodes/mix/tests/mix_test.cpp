// The "mix" node type through its type harness, by the handles its spec declares (mix_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every value is read from the audio
// its code writes. What holds for every type together is test/nodes/'s.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/latency.hpp"
#include "ear/dsp/level.hpp"
#include "ear/nodes/mix.hpp"
#include "ear/testing/type_harness.hpp"
#include "mix_spec.hpp"

namespace {
namespace mix = ear::nodes::mix;
using Harness = ear::testing::TypeHarness<mix::spec, mix::Mix>;
using ear::NodeSettings;
using ear::dsp::dbToFactor;

constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};

/// Every channel of input bank `in<input + 1>` holds `level` on every frame.
void feedInput(Harness& h, std::size_t input, float level) {
	const std::string bank = "in" + std::to_string(input + 1);
	for (const ear::PortName& port : h->ports().bank(bank).ports) std::ranges::fill(h->input(port), level);
}

/// Input k (from 0) holds levels[k] on every channel; the inputs beyond the list hold zeros.
void feed(Harness& h, const std::vector<float>& levels) {
	for (std::size_t k = 0; k < mix::maxInputs; ++k) feedInput(h, k, k < levels.size() ? levels[k] : 0.0F);
}

/// A running node with `settings`, its inputs fed `levels`, past the start's 5 ms fade-in (nothing ramps at the first
/// drive: the slots are seeded).
void running(Harness& h, const NodeSettings& settings, const std::vector<float>& levels) {
	REQUIRE_FALSE(h.parse(settings));
	h.add();
	h.blockReady();
	if (h.phase() != "running") h->completeBarrier(); // autoComplete off: the start's drive
	REQUIRE(h.phase() == "running");
	feed(h, levels);
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(mix::out) == 1.0F);
}

/// Every frame of out.<channel + 1> over the last cycle is `value` within `margin` (0: exactly).
bool plays(const Harness& h, std::size_t channel, float value, float margin = 0.0F) {
	return std::ranges::all_of(h.output(mix::out, channel),
	                           [&](float sample) { return std::abs(sample - value) <= margin; });
}

/// Runs `total` frames in blocks of `block`, collecting out.<channel + 1> frame by frame.
std::vector<float> outputOver(Harness& h, std::uint32_t total, std::uint32_t block = 256, std::size_t channel = 0) {
	std::vector<float> frames;
	for (std::uint32_t done = 0; done < total; done += block) {
		const std::uint32_t size = std::min(block, total - done);
		h.process(size);
		const std::span<const float> part = h.output(mix::out, channel);
		frames.insert(frames.end(), part.begin(), part.begin() + size);
	}
	return frames;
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

TEST_CASE("Mix declares in1 to in8 and out, the banks beyond inputs with no members, and every row but the counts live",
          "[mix]") {
	CHECK(ear::nodes::makeMixNodeType()->name() == "mix");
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
	CHECK(h->ports().inputs().back() == "in8.64");
	CHECK(h->ports().outputs().size() == 64);

	const auto type = ear::nodes::makeMixNodeType();
	CHECK(type->changeOf("inputs") == ear::setting::Change::inPlace);
	CHECK(type->changeOf("channels") == ear::setting::Change::inPlace);
	for (const std::string_view key : {"levelDb.1", "levelDb.8", "mute.1", "mute.8", "masterDb"}) {
		INFO(key);
		CHECK(type->changeOf(key) == ear::setting::Change::live);
	}
	CHECK_FALSE(type->liveIndexOf("levelDb.9"));
	CHECK_FALSE(type->liveIndexOf("mute.9"));
}

TEST_CASE("Mix sums its inputs channel by channel, each at its level, times the master", "[mix]") {
	Harness h({.format = format});
	running(h, {{"inputs", 3}, {"levelDb.1", -6.0}, {"levelDb.3", 6.0}, {"masterDb", -3.0}}, {0.5F, 0.25F, -0.125F});
	const float expected = (0.5F * dbToFactor(-6.0F) + 0.25F + -0.125F * dbToFactor(6.0F)) * dbToFactor(-3.0F);
	CHECK(expected == Approx((0.5 * 0.501187 + 0.25 - 0.125 * 1.995262) * 0.707946).epsilon(1e-5));
	CHECK(plays(h, 0, expected, 1e-6F));
	CHECK(plays(h, 1, expected, 1e-6F));

	// Channels stay apart: out.2 is the sum of every input's second channel alone.
	feed(h, {0.0F, 0.0F, 0.0F});
	std::ranges::fill(h.input(mix::in2, 1), 0.5F);
	h.process();
	CHECK(plays(h, 0, 0.0F));
	CHECK(plays(h, 1, 0.5F * dbToFactor(-3.0F), 1e-6F));

	// At unity everything, it is the plain sum.
	Harness unity({.format = format});
	running(unity, NodeSettings::object(), {0.25F, 0.5F});
	CHECK(plays(unity, 0, 0.75F));
	CHECK(plays(unity, 1, 0.75F));
}

TEST_CASE("A muted input drops out of the sum, and an input or the master at -90 dB is exact zeros", "[mix]") {
	Harness muted({.format = format});
	running(muted, {{"mute.2", true}}, {0.25F, 0.5F});
	CHECK(plays(muted, 0, 0.25F));

	Harness level({.format = format});
	running(level, {{"levelDb.1", -90.0}, {"levelDb.2", 12.0}}, {1.0F, 0.0F});
	CHECK(plays(level, 0, 0.0F));
	CHECK(plays(level, 1, 0.0F));

	Harness master({.format = format});
	running(master, {{"masterDb", -90.0}, {"levelDb.1", 12.0}, {"levelDb.2", 12.0}}, {1.0F, -1.0F});
	for (int block = 0; block < 4; ++block) {
		master.process();
		CHECK(plays(master, 0, 0.0F));
		CHECK(plays(master, 1, 0.0F));
	}
	// Moved there live, the ramp ends on exact zeros too.
	Harness live({.format = format});
	running(live, NodeSettings::object(), {1.0F, 0.0F});
	live.live<mix::masterRow>(-90.0);
	const std::vector<float> frames = outputOver(live, 960 + 256);
	CHECK(frames[958] > 0.0F);
	CHECK(std::all_of(frames.begin() + 959, frames.end(), [](float sample) { return sample == 0.0F; }));
}

TEST_CASE("Mix's mute ramps over 10 ms and its levels over 20 ms, one input's alone, never a click", "[mix]") {
	// 10 ms at 48 kHz is 480 frames: a mute's weight moves 1/480 a frame, so an input at 0.5 moves the sum 0.5/480.
	Harness h({.format = format});
	running(h, NodeSettings::object(), {0.25F, 0.5F});
	h.live<mix::muteRow>(1, true);
	std::vector<float> frames = outputOver(h, 768, 7);
	CHECK(frames[0] == Approx(0.75 - 0.5 / 480.0).margin(1e-6));
	CHECK(frames[478] > 0.25F);
	CHECK(frames[479] == 0.25F);
	CHECK(largestStep(frames, 0.75F) <= 0.5F / 480.0F + 1e-6F);
	h.process();
	CHECK(plays(h, 0, 0.25F));
	CHECK(plays(h, 1, 0.25F)); // out.2 too: a mute is the input's, every channel

	// A level moved live moves its input's share alone over 20 ms (960 frames), linear in dB, so each frame's step is
	// bounded by the ramp's steepest, at its top: 0.25 × 10^(6/20) × ln(10)/20 × 6/960 a frame.
	h.live<mix::muteRow>(1, false);
	h.live<mix::levelRow>(0, 6.0);
	frames = outputOver(h, 1024 + 256, 256);
	// The mute's fade back in and the level's ramp run together; both end by frame 959.
	CHECK(frames[959] == 0.25F * dbToFactor(6.0F) + 0.5F);
	CHECK(frames.back() == frames[959]);
	CHECK(largestStep(frames, 0.25F) <= 0.5F / 480.0F + 0.25F * dbToFactor(6.0F) * 0.1151293F * 6.0F / 960.0F + 1e-6F);
}

TEST_CASE("A change of a level, a mute or the master is a retune: no hook, no restart, no swap", "[mix]") {
	Harness h({.format = format});
	running(h, NodeSettings::object(), {0.25F, 0.5F});
	const std::size_t healths = h->healths().size();
	CHECK(h.change({{"levelDb.1", -6.0}, {"mute.2", true}, {"masterDb", -3.0}}) == ear::NodeOutcome::retune);
	const std::vector<float> frames = outputOver(h, 1024);
	CHECK(frames[959] == Approx(0.25 * 0.501187 * 0.707946).epsilon(1e-5));
	CHECK(h->healths().size() == healths);
	CHECK(h.swaps() == 0);
}

TEST_CASE("Mix's inputs go from 2 to 3 and back in place, the kept inputs playing on and never stopping",
          "[mix][reshape]") {
	Harness h({.format = format, .autoComplete = false});
	running(h, {{"levelDb.3", -6.0}}, {0.25F, 0.5F});
	CHECK(h.change({{"inputs", 3}, {"levelDb.3", -6.0}}) == ear::NodeOutcome::reshape);
	CHECK(h.phase() == "reconfiguring");
	feed(h, {0.25F, 0.5F, 1.0F});
	// The input made active plays at its level from its first sample, with no ramp from 0 dB, and the kept inputs play
	// on at theirs.
	h.process();
	CHECK(plays(h, 0, 0.75F + dbToFactor(-6.0F)));
	CHECK(plays(h, 1, 0.75F + dbToFactor(-6.0F)));
	h->completeBarrier(); // the commit
	CHECK(h.phase() == "running");
	h.process();
	CHECK(plays(h, 0, 0.75F + dbToFactor(-6.0F)));
	pathsAre(h, 3);

	CHECK(h.change({{"inputs", 2}, {"levelDb.3", -6.0}}) == ear::NodeOutcome::reshape);
	feed(h, {0.25F, 0.5F});
	h.process();
	CHECK(plays(h, 0, 0.75F));
	h->completeBarrier();
	h.process();
	CHECK(plays(h, 0, 0.75F));
	CHECK(plays(h, 1, 0.75F));
	CHECK(h->ports().bank("in3").ports.empty());
	pathsAre(h, 2);
	CHECK(h.swaps() == 2);
	CHECK_FALSE(told(h, ear::NodePhase::stopping));
}

TEST_CASE("Mix's channels go from 2 to 4 and back in place, the paths staying the configuration's", "[mix][reshape]") {
	Harness h({.format = format, .autoComplete = false});
	running(h, {{"inputs", 3}, {"levelDb.2", -6.0}}, {0.25F, 0.5F, 0.125F});
	const float level = 0.25F + 0.5F * dbToFactor(-6.0F) + 0.125F;
	CHECK(plays(h, 0, level, 1e-6F));
	CHECK(h.change({{"inputs", 3}, {"channels", 4}, {"levelDb.2", -6.0}}) == ear::NodeOutcome::reshape);
	feed(h, {0.25F, 0.5F, 0.125F});
	h.process();
	CHECK(plays(h, 0, level, 1e-6F));
	CHECK(plays(h, 1, level, 1e-6F));
	h->completeBarrier();
	feed(h, {0.25F, 0.5F, 0.125F});
	for (int block = 0; block < 3; ++block) {
		h.process();
		for (std::size_t c = 0; c < 4; ++c) CHECK(plays(h, c, level, 1e-6F));
	}
	pathsAre(h, 3);
	CHECK(h.change({{"inputs", 3}, {"channels", 2}, {"levelDb.2", -6.0}}) == ear::NodeOutcome::reshape);
	h->completeBarrier();
	h.process();
	CHECK(plays(h, 0, level, 1e-6F));
	CHECK(h->ports().outputs().size() == 2);
	pathsAre(h, 3);
	CHECK_FALSE(told(h, ear::NodePhase::stopping));
}

TEST_CASE("Mix's paths run from each active input to out with no delay, and an input of no members has none",
          "[mix][latency]") {
	Harness h({.format = format});
	running(h, {{"inputs", 3}}, {0.0F, 0.0F, 0.0F});
	pathsAre(h, 3);

	// A card behind out.2 and a receiver's 480 frames ahead of in2.1, as the engine's peers report them: every active
	// input hears the card's playback latency, and every output reaches the receiver's capture latency at most.
	const ear::Ports& ports = h->ports();
	REQUIRE(ports.inputs().size() == 6);
	std::vector<std::optional<ear::Latency>> inputPeers(ports.inputs().size());
	std::vector<std::optional<ear::Latency>> outputPeers(ports.outputs().size());
	inputPeers[2] = ear::Latency{480, 480}; // in2.1
	outputPeers[1] = ear::Latency{256, 512};
	const ear::LatencyFacts facts = ear::workOut(ports, h->latencyPlan(), inputPeers, outputPeers);
	REQUIRE(facts.told.size() == 8);
	for (std::size_t port = 0; port < 6; ++port) CHECK(facts.told[port] == ear::Latency{256, 512});
	// out's paths side by side: in1 and in3 with nothing beyond them, in2 with the receiver.
	CHECK(facts.told[6] == ear::Latency{0, 480});
	CHECK(facts.told[7] == ear::Latency{0, 480});

	// It holds no audio: an impulse at frame 100 of a block leaves at frame 100.
	h.input(mix::in3, 0)[100] = 1.0F;
	h.process();
	const std::span<const float> played = h.output(mix::out, 0);
	for (std::size_t i = 0; i < format.maxBlock; ++i) {
		INFO(i);
		CHECK(played[i] == (i == 100 ? 1.0F : 0.0F));
	}
}

TEST_CASE("Mix runs 8 inputs of 64 channels, 576 ports, with every output written", "[mix]") {
	Harness h({.format = format});
	REQUIRE_FALSE(h.parse({{"inputs", 8}, {"channels", 64}}));
	h.add();
	h.blockReady();
	REQUIRE(h.phase() == "running");
	REQUIRE(h->ports().inputs().size() + h->ports().outputs().size() == 576);
	// Input k's channel c holds (k + 1) / 64 + c / 4096: each output is its own channel's sum over the 8 inputs.
	for (std::size_t k = 0; k < mix::maxInputs; ++k) {
		const std::string bank = "in" + std::to_string(k + 1);
		const auto& names = h->ports().bank(bank).ports;
		for (std::size_t c = 0; c < names.size(); ++c)
			std::ranges::fill(h->input(names[c]), static_cast<float>(k + 1) / 64.0F + static_cast<float>(c) / 4096.0F);
	}
	h.live<mix::levelRow>(7, -6.0); // ramping during the run, so the per-frame path runs at full size too
	for (int block = 0; block < 6; ++block) {
		h.process();
		CHECK(h.unwritten() == 0);
	}
	for (std::size_t c = 0; c < 64; ++c) {
		INFO(c);
		const float channel = static_cast<float>(c) / 4096.0F;
		float sum = 0.0F;
		for (std::size_t k = 0; k < 7; ++k) sum += static_cast<float>(k + 1) / 64.0F + channel;
		sum += (8.0F / 64.0F + channel) * dbToFactor(-6.0F);
		CHECK(plays(h, c, sum, 1e-6F));
	}
}
