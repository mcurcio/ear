// The "delay" node type through its type harness, by the handles its spec declares (delay_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every delay, fade and latency is
// read from the audio its code writes and the plan its configuration declares. What holds for every type together is
// test/nodes/'s.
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
#include "delay_spec.hpp"
#include "ear/core/latency.hpp"
#include "ear/nodes/delay.hpp"
#include "ear/testing/type_harness.hpp"

namespace {
namespace dl = ear::nodes::delay;
using Harness = ear::testing::TypeHarness<dl::spec, dl::Delay>;
using ear::NodeSettings;

constexpr double rate = 48000.0;
constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};
/// 20 ms at 48 kHz: a change's crossfade.
constexpr std::uint32_t fadeFrames = 960;

/// A running node with `settings`, past the start's 5 ms fade-in, its inputs silent so far.
void running(Harness& h, const NodeSettings& settings) {
	REQUIRE_FALSE(h.parse(settings));
	h.add();
	h.blockReady();
	if (h.phase() != "running") h->completeBarrier(); // autoComplete off: the start's drive
	REQUIRE(h.phase() == "running");
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(dl::out) == 1.0F);
}

using Frames = std::vector<std::vector<float>>;

/// Feeds every input channel `signal(c, n)`, n counted from the player's first frame (the line holding zeros before
/// it), in blocks of `block`, and keeps every output channel's frames.
class Player {
public:
	explicit Player(Harness& h) : h_(h) {}
	template <class Signal> Frames play(std::uint32_t total, Signal signal, std::uint32_t block = 120) {
		const std::size_t channels = h_->ports().inputs().size();
		Frames frames(channels);
		for (std::uint32_t done = 0; done < total; done += block) {
			const std::uint32_t size = std::min(block, total - done);
			for (std::size_t c = 0; c < channels; ++c) {
				const std::span<float> input = h_.input(dl::in, c);
				for (std::uint32_t i = 0; i < size; ++i) input[i] = signal(c, at_ + i);
			}
			h_.process(size);
			for (std::size_t c = 0; c < channels; ++c) {
				const std::span<const float> played = h_.output(dl::out, c);
				frames[c].insert(frames[c].end(), played.begin(), played.begin() + size);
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

/// A sine of `amplitude` at `hz` on every channel, its phase per channel apart.
auto sine(double hz, double amplitude) {
	return [=](std::size_t c, std::uint64_t n) {
		return static_cast<float>(
			amplitude * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(n) / rate + static_cast<double>(c)));
	};
}
/// Repeatable white noise of peak 1, a stream per channel.
float noise(std::size_t c, std::uint64_t n) {
	std::uint32_t state = static_cast<std::uint32_t>(n * 2654435761U + c * 40503U + 12345U);
	state = state * 1664525U + 1013904223U;
	return static_cast<float>(state >> 8) / static_cast<float>(1U << 23) - 1.0F;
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

bool told(Harness& h, ear::NodePhase phase) {
	return std::ranges::any_of(h->healths(), [&](const ear::NodeHealth& one) { return one.phase == phase; });
}

/// The plan: one path, in to out, of `delay`.
void pathIs(Harness& h, ear::Latency delay) {
	const ear::LatencyPlan& plan = h->latencyPlan();
	CHECK(plan.pairs == std::vector<ear::BankPair>{{"in", "out"}});
	REQUIRE(plan.onPair.size() == 1);
	CHECK(plan.onPair[0].second == ear::Delay{delay});
	CHECK(plan.onBank.empty());
	CHECK(plan.beyond.empty());
}

/// One tap of a line in the model: `signal`'s frame `n - tap`, 0 before the player's first frame.
template <class Signal> float tapOf(Signal signal, std::size_t c, std::int64_t n, std::size_t tap) {
	const std::int64_t at = n - static_cast<std::int64_t>(tap);
	return at < 0 ? 0.0F : signal(c, static_cast<std::uint64_t>(at));
}

/// What the model plays at frame `n` (the player's count) for a fade from tap `from` to tap `to` begun at frame
/// `begin`: frame begin + i is its (i + 1)th step, the weight reaching 1 on frame begin + N - 1, as `TapCrossfade`'s.
template <class Signal>
float fadeAt(Signal signal, std::size_t c, std::int64_t n, std::int64_t begin, std::size_t from, std::size_t to) {
	if (n < begin) return tapOf(signal, c, n, from);
	const std::int64_t step = n - begin + 1;
	if (step >= fadeFrames) return tapOf(signal, c, n, to);
	const float weight = static_cast<float>(step) / static_cast<float>(fadeFrames);
	return (1.0F - weight) * tapOf(signal, c, n, from) + weight * tapOf(signal, c, n, to);
}

} // namespace

TEST_CASE("Delay declares in and out of channels members, its delays in place and channels a reshape in place",
          "[delay]") {
	CHECK(ear::nodes::makeDelayNodeType()->name() == "delay");
	Harness h;
	REQUIRE_FALSE(h.parse(NodeSettings::object()));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2"});
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1", "out.2"});
	REQUIRE_FALSE(h.parse({{"channels", 64}, {"ms.64", 1000.0}}));
	CHECK(h->ports().inputs().size() == 64);
	CHECK(h->ports().outputs().back() == "out.64");

	const auto type = ear::nodes::makeDelayNodeType();
	CHECK(type->changeOf("channels") == ear::setting::Change::inPlace);
	CHECK(type->changeOf("ms.1") == ear::setting::Change::inPlace);
	CHECK(type->changeOf("ms.64") == ear::setting::Change::inPlace);
	CHECK_FALSE(type->liveIndexOf("ms.1"));
	CHECK(h.parse({{"ms.65", 0.0}}) == "ms.65: no such member (channels is at most 64)");
}

TEST_CASE("Each channel is delayed by the nearest whole frame of its ms, and the latency is the least and the most",
          "[delay][latency]") {
	// 48 kHz: 1.5 ms is 72 frames, 10.0104 ms 480.4992 (480), 10.0105 ms 480.504 (481), 1000 ms 48000.
	const std::vector<double> ms{0.0, 1.5, 10.0104, 10.0105, 1000.0};
	const std::vector<std::size_t> frames{0, 72, 480, 481, 48000};
	NodeSettings settings{{"channels", 5}};
	for (std::size_t c = 0; c < ms.size(); ++c) settings["ms." + std::to_string(c + 1)] = ms[c];
	Harness h({.format = format});
	running(h, settings);
	pathIs(h, ear::Latency{0, 48000});

	// An impulse on every channel at the player's frame 100 comes out on frame 100 + delay, and only there.
	Player player(h);
	const Frames played =
		player.play(48000 + 400, [](std::size_t, std::uint64_t n) { return n == 100 ? 1.0F : 0.0F; }, 256);
	for (std::size_t c = 0; c < ms.size(); ++c) {
		INFO(c);
		const auto at = static_cast<std::size_t>(std::ranges::find(played[c], 1.0F) - played[c].begin());
		CHECK(at == 100 + frames[c]);
		CHECK(std::ranges::count(played[c], 0.0F) == static_cast<std::ptrdiff_t>(played[c].size() - 1));
	}

	// At 44.1 kHz the same delays are 66.15 (66), 441.459 (441), 441.463 (441) and 44100 frames.
	Harness other({.format = {.rate = ear::SampleRate::fixed<44100>(), .maxBlock = 256}});
	running(other, settings);
	pathIs(other, ear::Latency{0, 44100});
	Player otherPlayer(other);
	const Frames otherPlayed =
		otherPlayer.play(44100 + 400, [](std::size_t, std::uint64_t n) { return n == 7 ? -0.5F : 0.0F; }, 256);
	const std::vector<std::size_t> otherFrames{0, 66, 441, 441, 44100};
	for (std::size_t c = 0; c < ms.size(); ++c) {
		INFO(c);
		CHECK(std::ranges::find(otherPlayed[c], -0.5F) - otherPlayed[c].begin() ==
		      static_cast<std::ptrdiff_t>(7 + otherFrames[c]));
	}

	// The plan carried through the engine's model: beyond out.2 256 frames (out.1 has no peer, so counts nothing), so
	// every input is told 256 plus the delays' range; beyond in.1 a receiver's 480, so every output is told 480 plus
	// that range.
	Harness two({.format = format});
	running(two, {{"ms.1", 5.0}, {"ms.2", 12.5}});
	pathIs(two, ear::Latency{240, 600});
	const ear::Ports& ports = two->ports();
	std::vector<std::optional<ear::Latency>> inputPeers(ports.inputs().size());
	std::vector<std::optional<ear::Latency>> outputPeers(ports.outputs().size());
	outputPeers[1] = ear::Latency{256, 256};
	inputPeers[0] = ear::Latency{480, 480};
	const ear::LatencyFacts facts = ear::workOut(ports, two->latencyPlan(), inputPeers, outputPeers);
	REQUIRE(facts.told.size() == 4);
	CHECK(facts.told[0] == ear::Latency{496, 856});
	CHECK(facts.told[1] == ear::Latency{496, 856});
	CHECK(facts.told[2] == ear::Latency{720, 1080});
	CHECK(facts.told[3] == ear::Latency{720, 1080});
}

TEST_CASE("A start after a stop plays from rest: nothing from before the stop comes out", "[delay]") {
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"ms.1", 500.0}});
	Player player(h);
	// Noise for a second fills the line, and its last 500 ms is still in it at the stop.
	const Frames before = player.play(48000, noise, 256);
	REQUIRE(std::ranges::any_of(before[0], [](float y) { return y != 0.0F; }));
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");
	// Silence in after the start: a second of zeros out, none of the noise the line held.
	const Frames after = player.play(48000, [](std::size_t, std::uint64_t) { return 0.0F; }, 256);
	CHECK(std::ranges::all_of(after[0], [](float y) { return y == 0.0F; }));

	// A delay changed while stopped is taken at the start with no fade: the impulse lands on the new tap alone.
	REQUIRE(h.stop().has_value());
	CHECK(h.change({{"channels", 1}, {"ms.1", 2.0}}) == ear::NodeOutcome::reconfigure);
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");
	pathIs(h, ear::Latency{96, 96});
	Player restarted(h);
	const Frames impulse =
		restarted.play(4800, [](std::size_t, std::uint64_t n) { return n == 1000 ? 1.0F : 0.0F; }, 256);
	for (std::size_t n = 0; n < impulse[0].size(); ++n) {
		INFO(n);
		CHECK(impulse[0][n] == (n == 1096 ? 1.0F : 0.0F));
	}
}

TEST_CASE("A change of ms crossfades from the old tap over 20 ms, reconfiguring then running, the latency moved at the "
          "commit",
          "[delay][change]") {
	// A 1 kHz sine of 0.5 steps at most 2π·1000/48000·0.5 a frame; a fade's weight moves 1/960 a frame across two
	// samples at most 1 apart, so no frame steps further than their sum. A jump of the tap would step up to 1.
	const auto signal = sine(1000.0, 0.5);
	const float sineStep = static_cast<float>(2.0 * std::numbers::pi * 1000.0 / rate * 0.5);
	const float bound = sineStep + 1.0F / static_cast<float>(fadeFrames) + 1e-6F;

	Harness h({.format = format, .autoComplete = false});
	running(h, {{"channels", 2}, {"ms.1", 5.0}, {"ms.2", 1.0}});
	pathIs(h, ear::Latency{48, 240});
	Player player(h);
	Frames frames = player.play(2400, signal);
	const float last = frames[0].back();
	const std::int64_t begin = static_cast<std::int64_t>(player.at());

	// 5 ms to 12.5 ms: 240 frames to 600.
	CHECK(h.change({{"channels", 2}, {"ms.1", 12.5}, {"ms.2", 1.0}}) == ear::NodeOutcome::reconfigure);
	// Nothing to hold or wait for, so the change reaches its commit point at once: the new latency is carried and the
	// new code's swap asked together, the code playing from the next cycle, whose first frame begins the fade.
	CHECK(h.phase() == "reconfiguring");
	pathIs(h, ear::Latency{48, 600});
	frames = player.play(120, signal);
	h->completeBarrier(); // the swap done
	CHECK(h.phase() == "running");
	const Frames rest = player.play(4680, signal);
	for (std::size_t c = 0; c < 2; ++c) frames[c].insert(frames[c].end(), rest[c].begin(), rest[c].end());
	CHECK(h.swaps() == 1);
	CHECK(told(h, ear::NodePhase::reconfiguring));
	CHECK_FALSE(told(h, ear::NodePhase::stopping));

	for (std::size_t n = 0; n < frames[0].size(); ++n) {
		INFO(n);
		const std::int64_t at = begin + static_cast<std::int64_t>(n);
		REQUIRE(frames[0][n] == Approx(fadeAt(signal, 0, at, begin, 240, 600)).margin(1e-6));
		REQUIRE(frames[1][n] == Approx(tapOf(signal, 1, at, 48)).margin(1e-6)); // the other channel untouched
	}
	CHECK(largestStep(frames[0], last) <= bound);
	// The fade ended on frame N − 1: from there it is the new tap exactly.
	CHECK(frames[0][fadeFrames - 1] == tapOf(signal, 0, begin + fadeFrames - 1, 600));
	CHECK(frames[0][fadeFrames - 2] != tapOf(signal, 0, begin + fadeFrames - 2, 600));

	// Down to 0 ms, the line's newest sample: the same fade, the other way.
	const float before = frames[0].back();
	const std::int64_t down = static_cast<std::int64_t>(player.at());
	CHECK(h.change({{"channels", 2}, {"ms.1", 0.0}, {"ms.2", 1.0}}) == ear::NodeOutcome::reconfigure);
	h->completeBarrier();
	pathIs(h, ear::Latency{0, 48});
	frames = player.play(2400, signal);
	for (std::size_t n = 0; n < frames[0].size(); ++n) {
		INFO(n);
		const std::int64_t at = down + static_cast<std::int64_t>(n);
		REQUIRE(frames[0][n] == Approx(fadeAt(signal, 0, at, down, 600, 0)).margin(1e-6));
	}
	CHECK(largestStep(frames[0], before) <= bound);
	CHECK(h.swaps() == 2);
	CHECK_FALSE(told(h, ear::NodePhase::stopping));
}

TEST_CASE("A second change committed mid-fade waits for the first fade to end, then fades from its tap",
          "[delay][change]") {
	const auto signal = sine(1000.0, 0.5);
	const float sineStep = static_cast<float>(2.0 * std::numbers::pi * 1000.0 / rate * 0.5);
	const float bound = sineStep + 1.0F / static_cast<float>(fadeFrames) + 1e-6F;

	Harness h({.format = format, .autoComplete = false});
	running(h, {{"channels", 1}, {"ms.1", 5.0}});
	Player player(h);
	Frames frames = player.play(2400, signal);
	const float last = frames[0].back();
	const std::int64_t first = static_cast<std::int64_t>(player.at());

	CHECK(h.change({{"channels", 1}, {"ms.1", 10.0}}) == ear::NodeOutcome::reconfigure);
	h->completeBarrier();
	Frames played = player.play(360, signal); // 360 frames into the first fade
	// The second commits mid-fade: 10 ms to 2 ms is asked while 5 ms to 10 ms runs.
	CHECK(h.change({{"channels", 1}, {"ms.1", 2.0}}) == ear::NodeOutcome::reconfigure);
	CHECK(h.phase() == "reconfiguring");
	h->completeBarrier();
	CHECK(h.phase() == "running");
	pathIs(h, ear::Latency{96, 96});
	frames = player.play(4800, signal);
	played[0].insert(played[0].end(), frames[0].begin(), frames[0].end());

	// 240 → 480 over frames [first, first + 960), then 480 → 96 from the frame after: never three taps at once.
	const std::int64_t second = first + fadeFrames;
	for (std::size_t n = 0; n < played[0].size(); ++n) {
		INFO(n);
		const std::int64_t at = first + static_cast<std::int64_t>(n);
		const float expected =
			at < second ? fadeAt(signal, 0, at, first, 240, 480) : fadeAt(signal, 0, at, second, 480, 96);
		REQUIRE(played[0][n] == Approx(expected).margin(1e-6));
	}
	CHECK(largestStep(played[0], last) <= bound);
	CHECK(played[0][2 * fadeFrames - 1] == tapOf(signal, 0, first + 2 * fadeFrames - 1, 96));
	CHECK(h.swaps() == 2);
	CHECK_FALSE(told(h, ear::NodePhase::stopping));

	// Two changes in a row, the first's code overtaken before a cycle ran: only the newest is faded to.
	Harness quick({.format = format, .autoComplete = false});
	running(quick, {{"channels", 1}, {"ms.1", 5.0}});
	Player quickPlayer(quick);
	frames = quickPlayer.play(2400, signal);
	const std::int64_t begin = static_cast<std::int64_t>(quickPlayer.at());
	CHECK(quick.change({{"channels", 1}, {"ms.1", 10.0}}) == ear::NodeOutcome::reconfigure);
	CHECK(quick.change({{"channels", 1}, {"ms.1", 20.0}}) == ear::NodeOutcome::reconfigure);
	quick->completeBarrier();
	if (quick.phase() != "running") quick->completeBarrier();
	REQUIRE(quick.phase() == "running");
	pathIs(quick, ear::Latency{960, 960});
	frames = quickPlayer.play(2400, signal);
	for (std::size_t n = 0; n < frames[0].size(); ++n) {
		INFO(n);
		const std::int64_t at = begin + static_cast<std::int64_t>(n);
		REQUIRE(frames[0][n] == Approx(fadeAt(signal, 0, at, begin, 240, 960)).margin(1e-6));
	}
}

TEST_CASE("Delay's channels go from 2 to 4 and back in place, the kept lines playing on sample for sample, never "
          "stopping",
          "[delay][reshape]") {
	const NodeSettings settings{{"channels", 2}, {"ms.1", 3.0}, {"ms.2", 7.0}, {"ms.3", 15.0}, {"ms.4", 1.0}};
	Harness plain({.format = format});
	Harness shaped({.format = format, .autoComplete = false});
	running(plain, settings);
	running(shaped, settings);
	pathIs(shaped, ear::Latency{144, 336});
	Player plainPlayer(plain);
	Player shapedPlayer(shaped);
	REQUIRE(shapedPlayer.play(4800, noise) == plainPlayer.play(4800, noise));

	NodeSettings wider = settings;
	wider["channels"] = 4;
	CHECK(shaped.change(wider) == ear::NodeOutcome::reshape);
	CHECK(shaped.phase() == "reconfiguring");
	Frames reshaped = shapedPlayer.play(120, noise);
	shaped->completeBarrier();
	CHECK(shaped.phase() == "running");
	// The latency declared again over the four channels: 1 ms to 15 ms.
	pathIs(shaped, ear::Latency{48, 720});
	const Frames more = shapedPlayer.play(4800, noise);
	const Frames expected = plainPlayer.play(4920, noise);
	REQUIRE(reshaped.size() == 4);
	for (std::size_t c = 0; c < 4; ++c) reshaped[c].insert(reshaped[c].end(), more[c].begin(), more[c].end());
	for (std::size_t c = 0; c < 2; ++c) {
		INFO(c);
		CHECK(reshaped[c] == expected[c]);
	}
	// A channel added starts from rest: zeros until its delay has passed since its first frame, then its input.
	const std::int64_t added = 4800;
	for (std::size_t n = 0; n < reshaped[2].size(); ++n) {
		INFO(n);
		const std::int64_t at = added + static_cast<std::int64_t>(n);
		REQUIRE(reshaped[2][n] == (n < 720 ? 0.0F : noise(2, static_cast<std::uint64_t>(at - 720))));
		REQUIRE(reshaped[3][n] == (n < 48 ? 0.0F : noise(3, static_cast<std::uint64_t>(at - 48))));
	}
	CHECK(shaped.swaps() == 1);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));

	NodeSettings narrower = wider;
	narrower["channels"] = 2;
	CHECK(shaped.change(narrower) == ear::NodeOutcome::reshape);
	shaped->completeBarrier();
	pathIs(shaped, ear::Latency{144, 336});
	CHECK(shapedPlayer.play(2400, noise) == plainPlayer.play(2400, noise));
	CHECK(shaped->ports().outputs().size() == 2);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));
}

TEST_CASE("A change of a delay above channels is taken in place and moves neither the audio nor the latency",
          "[delay][change]") {
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"ms.1", 4.0}});
	Player player(h);
	Frames frames = player.play(2400, noise);
	const std::int64_t begin = static_cast<std::int64_t>(player.at());
	CHECK(h.change({{"channels", 1}, {"ms.1", 4.0}, {"ms.2", 900.0}}) == ear::NodeOutcome::reconfigure);
	pathIs(h, ear::Latency{192, 192});
	frames = player.play(2400, noise);
	for (std::size_t n = 0; n < frames[0].size(); ++n) {
		INFO(n);
		REQUIRE(frames[0][n] == noise(0, static_cast<std::uint64_t>(begin + static_cast<std::int64_t>(n) - 192)));
	}
}

TEST_CASE("Delay runs 64 channels at 1000 ms with every output written, through a change of every channel's delay",
          "[delay]") {
	NodeSettings settings{{"channels", 64}};
	for (std::size_t c = 1; c <= 64; ++c) settings["ms." + std::to_string(c)] = 1000.0;
	Harness h({.format = format});
	running(h, settings);
	pathIs(h, ear::Latency{48000, 48000});
	Player player(h);
	player.play(48000 + 512, noise, 256);
	CHECK(h.unwritten() == 0);
	NodeSettings changed{{"channels", 64}};
	for (std::size_t c = 1; c <= 64; ++c) changed["ms." + std::to_string(c)] = static_cast<double>(c);
	CHECK(h.change(changed) == ear::NodeOutcome::reconfigure);
	pathIs(h, ear::Latency{48, 3072});
	const Frames frames = player.play(4800, noise, 256);
	CHECK(h.unwritten() == 0);
	for (std::size_t c = 0; c < 64; ++c) {
		INFO(c);
		const std::int64_t end = static_cast<std::int64_t>(player.at()) - 1;
		CHECK(frames[c].back() == noise(c, static_cast<std::uint64_t>(end - static_cast<std::int64_t>(48 * (c + 1)))));
	}
}
