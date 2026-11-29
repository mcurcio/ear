// The "limiter" node type through its type harness, by the handles its spec declares (limiter_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every ceiling, gain, fade and
// latency is read from the audio its code writes, the meter its code folds and the plan its configuration declares.
// What holds for every type together is test/nodes/'s.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/latency.hpp"
#include "ear/nodes/limiter.hpp"
#include "ear/testing/type_harness.hpp"
#include "limiter_spec.hpp"

namespace {
namespace lim = ear::nodes::limiter;
using Harness = ear::testing::TypeHarness<lim::spec, lim::Limiter>;
using ear::NodeSettings;

constexpr double rate = 48000.0;
constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};
/// 20 ms at 48 kHz: a change of lookahead's tap crossfade, and a step of link's gain crossfade.
constexpr std::uint32_t fadeFrames = 960;
/// How far above the ceiling a sample may come out: a float's rounding of the gain and of the product, never more.
constexpr double rounding = 1e-6;

/// A running node with `settings`, past the start's 5 ms fade-in, its inputs silent so far.
void running(Harness& h, const NodeSettings& settings) {
	REQUIRE_FALSE(h.parse(settings));
	h.add();
	h.blockReady();
	if (h.phase() != "running") h->completeBarrier(); // autoComplete off: the start's drive
	REQUIRE(h.phase() == "running");
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(lim::out) == 1.0F);
	(void)h.meter<lim::reduction>(); // the silent blocks' reading
}

using Signal = std::function<float(std::size_t, std::uint64_t)>;
using Frames = std::vector<std::vector<float>>;

/// Feeds every input channel `signal(c, n)`, n counted from the player's first frame (the line holding zeros before
/// it), in blocks of `block`, and keeps every output channel's frames and each block's meter reading.
class Player {
public:
	explicit Player(Harness& h) : h_(h) {}
	Frames play(std::uint32_t total, const Signal& signal, std::uint32_t block = 120) {
		const std::size_t channels = h_->ports().inputs().size();
		Frames frames(channels);
		for (std::uint32_t done = 0; done < total; done += block) {
			const std::uint32_t size = std::min(block, total - done);
			for (std::size_t c = 0; c < channels; ++c) {
				const std::span<float> input = h_.input(lim::in, c);
				for (std::uint32_t i = 0; i < size; ++i) input[i] = signal(c, at_ + i);
			}
			h_.process(size);
			for (std::size_t c = 0; c < channels; ++c) {
				const std::span<const float> played = h_.output(lim::out, c);
				frames[c].insert(frames[c].end(), played.begin(), played.begin() + size);
			}
			blocks_.push_back({at_, size, h_.meter<lim::reduction>()});
			at_ += size;
		}
		return frames;
	}
	std::uint64_t at() const noexcept { return at_; }
	struct Block {
		std::uint64_t at;
		std::uint32_t frames;
		std::optional<double> reading;
	};
	const std::vector<Block>& blocks() const noexcept { return blocks_; }

private:
	Harness& h_;
	std::uint64_t at_ = 0;
	std::vector<Block> blocks_;
};

/// Repeatable white noise of peak 1, a stream per channel.
float noise(std::size_t c, std::uint64_t n) {
	std::uint32_t state = static_cast<std::uint32_t>(n * 2654435761U + c * 40503U + 12345U);
	state = state * 1664525U + 1013904223U;
	return static_cast<float>(state >> 8) / static_cast<float>(1U << 23) - 1.0F;
}
/// White noise at +12 dBFS: a peak of 4, its channels at levels 1, 1/2, 1/4 … of that, so an unlinked gain differs
/// per channel.
float loud(std::size_t c, std::uint64_t n) { return 4.0F * noise(c, n) / static_cast<float>(1U << (c % 3)); }
/// The same, but never quieter than a tenth of its peak, so the gain applied can be read from every frame.
float readable(std::size_t c, std::uint64_t n) {
	const float y = noise(c, n);
	return (y < 0.0F ? -1.0F : 1.0F) * (0.4F + 3.6F * std::abs(y)) / static_cast<float>(1U << (c % 3));
}
/// A sine of `amplitude` at `hz` on every channel, its phase per channel apart.
Signal sine(double hz, double amplitude) {
	return [=](std::size_t c, std::uint64_t n) {
		return static_cast<float>(
			amplitude * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(n) / rate + static_cast<double>(c)));
	};
}

double factorOf(double db) { return std::pow(10.0, db / 20.0); }

/// Every sample of every channel at or below `ceiling` (linear), within rounding.
void underCeiling(const Frames& frames, double ceiling) {
	for (std::size_t c = 0; c < frames.size(); ++c)
		for (std::size_t n = 0; n < frames[c].size(); ++n) {
			if (std::abs(frames[c][n]) <= ceiling * (1.0 + rounding)) continue;
			INFO("channel " << c << ", frame " << n << ": " << frames[c][n] << " above " << ceiling);
			FAIL();
		}
}

/// Frames [from, to) of one channel's output against its input `tap` frames earlier: the gain applied, where that
/// input is loud enough to read it.
std::vector<double> gainsOf(const std::vector<float>& played, const Signal& signal, std::size_t c, std::uint64_t first,
                            std::size_t tap) {
	std::vector<double> gains(played.size(), std::nan(""));
	for (std::size_t n = 0; n < played.size(); ++n) {
		const std::int64_t at = static_cast<std::int64_t>(first + n) - static_cast<std::int64_t>(tap);
		if (at < 0) continue;
		const float x = signal(c, static_cast<std::uint64_t>(at));
		if (std::abs(x) >= 0.05F) gains[n] = static_cast<double>(played[n]) / static_cast<double>(x);
	}
	return gains;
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

/// The plan: one path, in to out, of `frames` both ways.
void pathIs(Harness& h, std::uint32_t frames) {
	const ear::LatencyPlan& plan = h->latencyPlan();
	CHECK(plan.pairs == std::vector<ear::BankPair>{{"in", "out"}});
	REQUIRE(plan.onPair.size() == 1);
	CHECK(plan.onPair[0].second == ear::Delay{ear::Latency{frames, frames}});
	CHECK(plan.onBank.empty());
	CHECK(plan.beyond.empty());
}

/// One tap of the line in the model: `signal`'s frame `n - tap`, 0 before the player's first frame.
float tapOf(const Signal& signal, std::size_t c, std::int64_t n, std::size_t tap) {
	const std::int64_t at = n - static_cast<std::int64_t>(tap);
	return at < 0 ? 0.0F : signal(c, static_cast<std::uint64_t>(at));
}
/// What the line plays at frame `n` for a fade from tap `from` to tap `to` begun at frame `begin`: frame begin + i is
/// its (i + 1)th step, the weight reaching 1 on frame begin + N - 1, as `TapCrossfade`'s.
float fadeAt(const Signal& signal, std::size_t c, std::int64_t n, std::int64_t begin, std::size_t from,
             std::size_t to) {
	if (n < begin) return tapOf(signal, c, n, from);
	const std::int64_t step = n - begin + 1;
	if (step >= fadeFrames) return tapOf(signal, c, n, to);
	const float weight = static_cast<float>(step) / static_cast<float>(fadeFrames);
	return (1.0F - weight) * tapOf(signal, c, n, from) + weight * tapOf(signal, c, n, to);
}

void append(Frames& to, const Frames& more) {
	for (std::size_t c = 0; c < to.size(); ++c) to[c].insert(to[c].end(), more[c].begin(), more[c].end());
}

} // namespace

TEST_CASE("Limiter declares in and out of channels members, its ceiling, release and link live, its lookahead in "
          "place",
          "[limiter]") {
	CHECK(ear::nodes::makeLimiterNodeType()->name() == "limiter");
	Harness h;
	REQUIRE_FALSE(h.parse(NodeSettings::object()));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2"});
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1", "out.2"});
	REQUIRE_FALSE(h.parse({{"channels", 64}}));
	CHECK(h->ports().outputs().back() == "out.64");

	const auto type = ear::nodes::makeLimiterNodeType();
	CHECK(type->changeOf("channels") == ear::setting::Change::inPlace);
	CHECK(type->changeOf("lookaheadMs") == ear::setting::Change::inPlace);
	CHECK_FALSE(type->liveIndexOf("lookaheadMs"));
	for (const char* key : {"ceilingDb", "releaseMs", "link"}) {
		INFO(key);
		CHECK(type->changeOf(key) == ear::setting::Change::live);
	}
	const ear::TypeSchema schema = type->schema();
	REQUIRE(schema.meters.size() == 1);
	CHECK(schema.meters[0].name == "reduction");
	CHECK(schema.meters[0].kind == ear::MeterKind::reduction);
	CHECK(schema.meters[0].max == 40.0);
	CHECK(h.parse({{"lookaheadMs", 20.5}}) == "lookaheadMs: must be a number of ms from 0 to 20");
}

TEST_CASE("Noise at +12 dB never goes above the ceiling, linked or not, and the latency is the lookahead's frames",
          "[limiter][ceiling]") {
	// 48 kHz: 5 ms is 240 frames, 0.0104 ms 0.4992 (0), 20 ms 960, 1.5 ms 72.
	for (const double ms : {5.0, 0.0104, 20.0, 1.5}) {
		for (const bool link : {true, false}) {
			INFO(ms << " ms, link " << link);
			const auto tap = static_cast<std::uint32_t>(std::lround(ms * rate / 1000.0));
			Harness h({.format = format});
			running(h, {{"channels", 3}, {"lookaheadMs", ms}, {"link", link}, {"ceilingDb", -3.0}});
			pathIs(h, tap);
			Player player(h);
			const Frames played = player.play(24000, loud, 256);
			underCeiling(played, factorOf(-3.0));
			// It limits, not mutes: the loudest channel comes within 0.5 dB of the ceiling.
			const float loudest = std::ranges::max(played[0], {}, [](float y) { return std::abs(y); });
			CHECK(std::abs(loudest) >= factorOf(-3.5));
			// Every gain is the same on every channel with link, and each channel's own without it.
			const auto g0 = gainsOf(played[0], loud, 0, 0, tap);
			const auto g2 = gainsOf(played[2], loud, 2, 0, tap);
			std::size_t apart = 0;
			for (std::size_t n = 0; n < g0.size(); ++n)
				if (!std::isnan(g0[n]) && !std::isnan(g2[n]) && std::abs(g0[n] - g2[n]) > 1e-5) ++apart;
			if (link) CHECK(apart == 0);
			else CHECK(apart > 1000);
		}
	}

	// Under the ceiling it is the input exactly, `tap` frames late: an impulse at frame 100 leaves on 100 + 240.
	Harness h({.format = format});
	running(h, {{"channels", 2}});
	Player player(h);
	const Frames played =
		player.play(2400, [](std::size_t c, std::uint64_t n) { return n == 100 ? (c == 0 ? 0.5F : -0.875F) : 0.0F; });
	for (std::size_t n = 0; n < played[0].size(); ++n) {
		INFO(n);
		REQUIRE(played[0][n] == (n == 340 ? 0.5F : 0.0F));
		REQUIRE(played[1][n] == (n == 340 ? -0.875F : 0.0F));
	}
	for (const Player::Block& block : player.blocks()) CHECK(block.reading == 0.0);

	// The plan through the engine's model: beyond out.2 256 frames, so each input is told 256 + 240; beyond in.1 480,
	// so each output is told 480 + 240.
	const ear::Ports& ports = h->ports();
	std::vector<std::optional<ear::Latency>> inputPeers(ports.inputs().size());
	std::vector<std::optional<ear::Latency>> outputPeers(ports.outputs().size());
	outputPeers[1] = ear::Latency{256, 256};
	inputPeers[0] = ear::Latency{480, 480};
	const ear::LatencyFacts facts = ear::workOut(ports, h->latencyPlan(), inputPeers, outputPeers);
	REQUIRE(facts.told.size() == 4);
	CHECK(facts.told[0] == ear::Latency{496, 496});
	CHECK(facts.told[1] == ear::Latency{496, 496});
	CHECK(facts.told[2] == ear::Latency{720, 720});
	CHECK(facts.told[3] == ear::Latency{720, 720});
}

TEST_CASE("The gain ramps down over the lookahead to reach a peak as it plays, then releases at releaseMs",
          "[limiter][envelope]") {
	// 0.5 everywhere but one sample of 4 at frame 1000, with a ceiling of 0 dB: that sample needs a gain of 1/4.
	constexpr std::uint64_t peakAt = 1000;
	const Signal signal = [](std::size_t, std::uint64_t n) { return n == peakAt ? 4.0F : 0.5F; };
	constexpr std::size_t tap = 240;
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"ceilingDb", 0.0}, {"lookaheadMs", 5.0}, {"releaseMs", 50.0}});
	Player player(h);
	const Frames played = player.play(12000, signal);
	const auto gains = gainsOf(played[0], signal, 0, 0, tap);
	// The peak plays on frame 1240. The gain falls linearly over the 241 frames ending there, the window's average of
	// the needed gain's minimum: frame 1000 + k is 1 - (3/4)·(k + 1)/241, the peak played at exactly 1/4.
	for (std::size_t n = tap; n < peakAt; ++n) REQUIRE(gains[n] == 1.0);
	for (std::size_t k = 0; k <= tap; ++k) {
		INFO(k);
		REQUIRE(gains[peakAt + k] == Approx(1.0 - 0.75 * static_cast<double>(k + 1) / (tap + 1)).margin(1e-6));
	}
	CHECK(played[0][peakAt + tap] == Approx(1.0F).margin(1e-6));
	// Then the window's average climbs back over 241 frames, and the gain follows it at the release's pole, rising
	// 1 - 1/e of the way left each 50 ms (2400 frames): the model of both, frame for frame.
	const double pole = std::exp(-1.0 / 2400.0);
	double model = 0.25;
	for (std::size_t k = 1; k < 9000; ++k) {
		const std::size_t n = peakAt + tap + k;
		const double ramp = k <= tap ? 0.25 + 0.75 * static_cast<double>(k) / (tap + 1) : 1.0;
		model = ramp <= model ? ramp : ramp + pole * (model - ramp);
		INFO(k);
		REQUIRE(gains[n] == Approx(model).margin(1e-6));
	}
	// 50 ms after the window has passed, it is 1 - 1/e of the way back.
	const double at = gains[peakAt + 2 * tap + 1 + 2400];
	CHECK(at > 0.25 + 0.75 * (1.0 - std::exp(-1.0)) - 0.01);
	CHECK(at < 1.0);

	// With no lookahead the gain falls in the sample itself: the peak plays at the ceiling on its own frame.
	Harness none({.format = format});
	running(none, {{"channels", 1}, {"ceilingDb", 0.0}, {"lookaheadMs", 0.0}});
	pathIs(none, 0);
	Player nonePlayer(none);
	const Frames instant = nonePlayer.play(2000, signal);
	CHECK(instant[0][peakAt - 1] == 0.5F);
	CHECK(instant[0][peakAt] == Approx(1.0F).margin(1e-6));
	CHECK(instant[0][peakAt + 1] < 0.5F); // releasing
}

TEST_CASE("A step of releaseMs takes the release's new pole from the next block, the gain carried on",
          "[limiter][envelope]") {
	const Signal signal = [](std::size_t, std::uint64_t n) { return n < 4800 ? 2.0F : 0.5F; };
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"ceilingDb", 0.0}, {"lookaheadMs", 0.0}, {"releaseMs", 1000.0}});
	Player player(h);
	Frames played = player.play(6000, signal);
	auto gains = gainsOf(played[0], signal, 0, 0, 0);
	// At 2.0 the gain is 1/2; from frame 4800 it releases from 1/2 toward 1 at the 1000 ms pole.
	CHECK(gains[4799] == Approx(0.5).margin(1e-6));
	double model = 0.5;
	for (std::size_t n = 4800; n < 6000; ++n) {
		model = 1.0 + std::exp(-1.0 / 48000.0) * (model - 1.0);
		REQUIRE(gains[n] == Approx(model).margin(1e-6));
	}
	h.live<lim::releaseRow>(10.0);
	played = player.play(2400, signal);
	gains = gainsOf(played[0], signal, 0, 6000, 0);
	for (std::size_t n = 0; n < 2400; ++n) {
		model = 1.0 + std::exp(-1.0 / 480.0) * (model - 1.0);
		INFO(n);
		REQUIRE(gains[n] == Approx(model).margin(1e-6));
	}
}

TEST_CASE("Its reduction reads the block's largest applied reduction within 0.1 dB, and 0 under the ceiling",
          "[limiter][meter]") {
	for (const bool link : {true, false}) {
		INFO("link " << link);
		Harness h({.format = format});
		running(h, {{"channels", 2}, {"link", link}, {"ceilingDb", -6.0}, {"lookaheadMs", 2.0}});
		Player player(h);
		const Frames played = player.play(19200, readable, 128);
		const std::size_t tap = 96;
		std::vector<std::vector<double>> gains{gainsOf(played[0], readable, 0, 0, tap),
		                                       gainsOf(played[1], readable, 1, 0, tap)};
		std::size_t read = 0;
		for (const Player::Block& block : player.blocks()) {
			if (block.at < 2 * tap) continue;
			// The applied gain is read from every frame; a block's own lowest gain is its reduction.
			double most = 0.0;
			for (const auto& channel : gains)
				for (std::uint32_t i = 0; i < block.frames; ++i) {
					const double g = channel[block.at + i];
					REQUIRE_FALSE(std::isnan(g));
					most = std::max(most, -20.0 * std::log10(g));
				}
			REQUIRE(block.reading.has_value());
			INFO("block at " << block.at);
			CHECK(*block.reading >= most - 0.1);
			CHECK(*block.reading <= most + 0.1);
			if (most > 1.0) ++read;
		}
		CHECK(read > 100);
	}

	// A steady 2.0 under a ceiling of -1 dB settles at a reduction of 6.02 + 1 dB.
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"ceilingDb", -1.0}});
	Player player(h);
	(void)player.play(4800, [](std::size_t, std::uint64_t) { return 2.0F; });
	CHECK(*player.blocks().back().reading == Approx(20.0 * std::log10(2.0) + 1.0).margin(0.01));
	// A sine under the ceiling reads 0.
	Harness quiet({.format = format});
	running(quiet, {{"channels", 2}});
	Player quietPlayer(quiet);
	(void)quietPlayer.play(4800, sine(1000.0, 0.8));
	for (const Player::Block& block : quietPlayer.blocks()) CHECK(block.reading == 0.0);
}

TEST_CASE("It holds the ceiling on every sample while ceilingDb ramps down and up", "[limiter][ceiling]") {
	for (const double ms : {5.0, 0.0, 20.0}) {
		INFO(ms << " ms");
		Harness h({.format = format});
		running(h, {{"channels", 2}, {"ceilingDb", -1.0}, {"lookaheadMs", ms}});
		Player player(h);
		Frames played = player.play(4800, loud, 128);
		underCeiling(played, factorOf(-1.0));
		// Down to -24 dB in one 20 ms ramp: frame k after the edit plays under -1 - 23·(k + 1)/960 dB, and from frame
		// 959 under -24.
		h.live<lim::ceilingRow>(-24.0);
		played = player.play(4800, loud, 128);
		for (std::size_t c = 0; c < 2; ++c)
			for (std::size_t k = 0; k < played[c].size(); ++k) {
				const double db = k + 1 >= fadeFrames ? -24.0 : -1.0 - 23.0 * static_cast<double>(k + 1) / fadeFrames;
				if (std::abs(played[c][k]) <= factorOf(db) * (1.0 + rounding)) continue;
				INFO("channel " << c << ", frame " << k << ": " << played[c][k] << " above " << db << " dB");
				FAIL();
			}
		// Back up to -6: every sample under the ceiling it ramps from, never above -6.
		h.live<lim::ceilingRow>(-6.0);
		played = player.play(4800, loud, 128);
		for (std::size_t c = 0; c < 2; ++c)
			for (std::size_t k = 0; k < played[c].size(); ++k) {
				const double db = k + 1 >= fadeFrames ? -6.0 : -24.0 + 18.0 * static_cast<double>(k + 1) / fadeFrames;
				if (std::abs(played[c][k]) <= factorOf(db) * (1.0 + rounding)) continue;
				INFO("channel " << c << ", frame " << k << ": " << played[c][k] << " above " << db << " dB");
				FAIL();
			}
	}
}

TEST_CASE("A step of link crossfades the applied gain linearly over 20 ms both ways, the ceiling held throughout",
          "[limiter][link]") {
	// Channel 1 at 2.0 needs 1/2 under 0 dB; channel 2 at 0.5 needs nothing. Linked both get 1/2, unlinked channel 2
	// gets 1.
	const Signal steady = [](std::size_t c, std::uint64_t) { return c == 0 ? 2.0F : 0.5F; };
	Harness h({.format = format});
	running(h, {{"channels", 2}, {"ceilingDb", 0.0}, {"lookaheadMs", 1.0}});
	Player player(h);
	Frames played = player.play(9600, steady);
	CHECK(played[0].back() == Approx(1.0F).margin(1e-6));
	CHECK(played[1].back() == Approx(0.25F).margin(1e-6));

	h.live<lim::linkRow>(false);
	played = player.play(2400, steady);
	for (std::size_t k = 0; k < played[0].size(); ++k) {
		INFO(k);
		const double weight = std::min(1.0, static_cast<double>(k + 1) / fadeFrames);
		REQUIRE(played[0][k] == Approx(1.0F).margin(1e-6));
		REQUIRE(played[1][k] == Approx(0.5 * (0.5 + 0.5 * weight)).margin(1e-6));
	}
	h.live<lim::linkRow>(true);
	played = player.play(2400, steady);
	for (std::size_t k = 0; k < played[0].size(); ++k) {
		INFO(k);
		const double weight = std::min(1.0, static_cast<double>(k + 1) / fadeFrames);
		REQUIRE(played[0][k] == Approx(1.0F).margin(1e-6));
		REQUIRE(played[1][k] == Approx(0.5 * (1.0 - 0.5 * weight)).margin(1e-6));
	}

	// A step back mid-fade turns it around from where it is: 300 frames off, then on, back in 300.
	h.live<lim::linkRow>(false);
	played = player.play(300, steady);
	CHECK(played[1].back() == Approx(0.5 * (0.5 + 0.5 * 300.0 / fadeFrames)).margin(1e-6));
	h.live<lim::linkRow>(true);
	played = player.play(600, steady);
	CHECK(played[1][298] == Approx(0.25 + 0.5 * 0.5 * 1.0 / fadeFrames).margin(1e-6));
	CHECK(played[1][299] == Approx(0.25F).margin(1e-6));

	// Noise over the ceiling through steps both ways, one mid-fade: every sample under it.
	Harness noisy({.format = format});
	running(noisy, {{"channels", 3}, {"ceilingDb", -2.0}});
	Player noisyPlayer(noisy);
	Frames all = noisyPlayer.play(4800, loud, 128);
	for (const bool link : {false, true, false, true}) {
		noisy.live<lim::linkRow>(link);
		append(all, noisyPlayer.play(link ? 480 : 2400, loud, 128));
	}
	append(all, noisyPlayer.play(2400, loud, 128));
	underCeiling(all, factorOf(-2.0));
}

TEST_CASE("A change of lookaheadMs crossfades the tap over 20 ms, reconfiguring then running, the latency moved at "
          "the commit",
          "[limiter][change]") {
	// A 1 kHz sine of 0.5, under the ceiling, plays through the line alone: the tap's fade read frame for frame, and no
	// frame steps further than the sine's own step plus 1/960 of a fade.
	const Signal signal = sine(1000.0, 0.5);
	const float sineStep = static_cast<float>(2.0 * std::numbers::pi * 1000.0 / rate * 0.5);
	const float bound = sineStep + 1.0F / static_cast<float>(fadeFrames) + 1e-6F;
	Harness h({.format = format, .autoComplete = false});
	running(h, {{"channels", 2}, {"lookaheadMs", 5.0}});
	pathIs(h, 240);
	Player player(h);
	Frames frames = player.play(2400, signal);
	const float last = frames[0].back();
	const std::int64_t begin = static_cast<std::int64_t>(player.at());

	CHECK(h.change({{"channels", 2}, {"lookaheadMs", 20.0}}) == ear::NodeOutcome::reconfigure);
	CHECK(h.phase() == "reconfiguring");
	pathIs(h, 960);
	frames = player.play(120, signal);
	h->completeBarrier();
	CHECK(h.phase() == "running");
	append(frames, player.play(2280, signal));
	CHECK(h.swaps() == 1);
	CHECK(told(h, ear::NodePhase::reconfiguring));
	CHECK_FALSE(told(h, ear::NodePhase::stopping));
	for (std::size_t c = 0; c < 2; ++c)
		for (std::size_t n = 0; n < frames[c].size(); ++n) {
			INFO(c << ", " << n);
			const std::int64_t at = begin + static_cast<std::int64_t>(n);
			REQUIRE(frames[c][n] == Approx(fadeAt(signal, c, at, begin, 240, 960)).margin(1e-6));
		}
	CHECK(largestStep(frames[0], last) <= bound);
	CHECK(frames[0][fadeFrames - 1] == tapOf(signal, 0, begin + fadeFrames - 1, 960));

	// Down to 0 ms, then a second change to 5 ms committed 400 frames into that fade: it waits, then fades 0 → 240.
	const float before = frames[0].back();
	const std::int64_t down = static_cast<std::int64_t>(player.at());
	CHECK(h.change({{"channels", 2}, {"lookaheadMs", 0.0}}) == ear::NodeOutcome::reconfigure);
	h->completeBarrier();
	pathIs(h, 0);
	frames = player.play(400, signal);
	CHECK(h.change({{"channels", 2}, {"lookaheadMs", 5.0}}) == ear::NodeOutcome::reconfigure);
	h->completeBarrier();
	pathIs(h, 240);
	append(frames, player.play(4400, signal));
	const std::int64_t second = down + fadeFrames;
	for (std::size_t n = 0; n < frames[0].size(); ++n) {
		INFO(n);
		const std::int64_t at = down + static_cast<std::int64_t>(n);
		const float expected =
			at < second ? fadeAt(signal, 0, at, down, 960, 0) : fadeAt(signal, 0, at, second, 0, 240);
		REQUIRE(frames[0][n] == Approx(expected).margin(1e-6));
	}
	CHECK(largestStep(frames[0], before) <= bound);
	CHECK(h.swaps() == 3);
	CHECK_FALSE(told(h, ear::NodePhase::stopping));
}

TEST_CASE("It holds the ceiling on every sample through changes of lookaheadMs 5 to 20, 20 to 0 and 0 to 5, each "
          "with a second change mid-fade",
          "[limiter][change][ceiling]") {
	struct Step {
		double first;
		double second;
	};
	for (const bool link : {true, false}) {
		for (const Step step : {Step{20.0, 0.0}, Step{0.0, 5.0}, Step{5.0, 20.0}}) {
			for (const std::uint32_t into : {1u, 300u, 959u}) {
				INFO("link " << link << ", to " << step.first << " then " << step.second << ", " << into
				             << " frames into the fade");
				const double startMs = step.first == 20.0 ? 5.0 : (step.first == 0.0 ? 20.0 : 0.0);
				Harness h({.format = format, .autoComplete = false});
				running(h, {{"channels", 2}, {"link", link}, {"ceilingDb", -1.0}, {"lookaheadMs", startMs}});
				Player player(h);
				Frames all = player.play(4800, loud, 128);
				CHECK(h.change({{"channels", 2}, {"link", link}, {"ceilingDb", -1.0}, {"lookaheadMs", step.first}}) ==
				      ear::NodeOutcome::reconfigure);
				h->completeBarrier();
				append(all, player.play(into, loud, 64));
				CHECK(h.change({{"channels", 2}, {"link", link}, {"ceilingDb", -1.0}, {"lookaheadMs", step.second}}) ==
				      ear::NodeOutcome::reconfigure);
				h->completeBarrier();
				CHECK(h.phase() == "running");
				append(all, player.play(4800, loud, 128));
				underCeiling(all, factorOf(-1.0));
				// The meter reads throughout: never "no reading", and reducing.
				for (const Player::Block& block : player.blocks()) REQUIRE(block.reading.has_value());
				CHECK(*player.blocks().back().reading > 1.0);
				CHECK_FALSE(told(h, ear::NodePhase::stopping));
			}
		}
	}
}

TEST_CASE("A longer lookahead's envelope is primed from the line, so a peak the old tap already played plays under "
          "the ceiling again through the new tap",
          "[limiter][change][ceiling]") {
	// One sample of 4 in 0.5, a 0 dB ceiling and a 1 ms release: once the peak has played through the 5 ms tap the gain
	// is back at 1 within a few ms, and a change to 20 ms 400 frames later plays the peak again through the new tap
	// 560 frames into its fade, at a weight of 0.58.
	constexpr std::uint64_t peakAt = 2000;
	const Signal signal = [](std::size_t, std::uint64_t n) { return n == peakAt ? 4.0F : 0.5F; };
	Harness h({.format = format, .autoComplete = false});
	running(h, {{"channels", 1}, {"ceilingDb", 0.0}, {"releaseMs", 1.0}, {"lookaheadMs", 5.0}});
	Player player(h);
	Frames all = player.play(static_cast<std::uint32_t>(peakAt + 240 + 400), signal, 40);
	CHECK(all[0].back() == Approx(0.5F).margin(0.01)); // all but released
	CHECK(h.change({{"channels", 1}, {"ceilingDb", 0.0}, {"releaseMs", 1.0}, {"lookaheadMs", 20.0}}) ==
	      ear::NodeOutcome::reconfigure);
	h->completeBarrier();
	append(all, player.play(2400, signal, 40));
	underCeiling(all, 1.0);
	// The peak's frame through the new tap: reduced, the mix at the ceiling or under it.
	CHECK(std::abs(all[0][peakAt + 960]) <= 1.0F + 1e-6F);
	CHECK(*std::ranges::max_element(player.blocks(), {}, [](const Player::Block& b) {
			   return b.reading.value_or(0);
		   })->reading > 1.0);
}

TEST_CASE("A change of ceilingDb, releaseMs and link is a retune: no hook, no restart, no swap", "[limiter]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const std::size_t healths = h->healths().size();
	CHECK(h.change({{"ceilingDb", -6.0}, {"releaseMs", 20.0}, {"link", false}}) == ear::NodeOutcome::retune);
	h.process();
	CHECK(h->healths().size() == healths);
	CHECK(h.swaps() == 0);
}

TEST_CASE("Limiter's channels go from 2 to 4 and back in place, the kept channels playing on sample for sample, never "
          "stopping",
          "[limiter][reshape]") {
	const NodeSettings settings{{"channels", 2}, {"link", false}, {"ceilingDb", -3.0}, {"lookaheadMs", 3.0}};
	Harness plain({.format = format});
	Harness shaped({.format = format, .autoComplete = false});
	running(plain, settings);
	running(shaped, settings);
	Player plainPlayer(plain);
	Player shapedPlayer(shaped);
	REQUIRE(shapedPlayer.play(4800, loud) == plainPlayer.play(4800, loud));
	// A tap fade in flight, too: both to 10 ms.
	NodeSettings longer = settings;
	longer["lookaheadMs"] = 10.0;
	CHECK(plain.change(longer) == ear::NodeOutcome::reconfigure);
	CHECK(shaped.change(longer) == ear::NodeOutcome::reconfigure);
	shaped->completeBarrier();
	REQUIRE(shapedPlayer.play(360, loud) == plainPlayer.play(360, loud));

	NodeSettings wider = longer;
	wider["channels"] = 4;
	CHECK(shaped.change(wider) == ear::NodeOutcome::reshape);
	CHECK(shaped.phase() == "reconfiguring");
	Frames reshaped = shapedPlayer.play(120, loud);
	shaped->completeBarrier();
	CHECK(shaped.phase() == "running");
	pathIs(shaped, 480);
	append(reshaped, shapedPlayer.play(4800, loud));
	const Frames expected = plainPlayer.play(4920, loud);
	REQUIRE(reshaped.size() == 4);
	for (std::size_t c = 0; c < 2; ++c) {
		INFO(c);
		CHECK(reshaped[c] == expected[c]);
	}
	// A channel added starts from rest, its line silent: in the harness the reshape's code plays from the change's
	// first block, the fade from 144 frames to 480 halfway through, so zeros until the shorter tap has passed, then
	// limited.
	for (std::size_t c = 2; c < 4; ++c) {
		INFO(c);
		const auto first = std::ranges::find_if(reshaped[c], [](float y) { return y != 0.0F; }) - reshaped[c].begin();
		CHECK(first == 144);
	}
	underCeiling(reshaped, factorOf(-3.0));
	CHECK(shaped.swaps() == 2);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));

	NodeSettings narrower = wider;
	narrower["channels"] = 2;
	CHECK(shaped.change(narrower) == ear::NodeOutcome::reshape);
	shaped->completeBarrier();
	CHECK(shapedPlayer.play(2400, loud) == plainPlayer.play(2400, loud));
	CHECK(shaped->ports().outputs().size() == 2);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));

	// Linked, a reshape adds channels to the one detector: the ceiling holds through it.
	Harness linked({.format = format});
	running(linked, {{"channels", 2}, {"ceilingDb", -3.0}});
	Player linkedPlayer(linked);
	Frames all = linkedPlayer.play(4800, loud);
	CHECK(linked.change({{"channels", 4}, {"ceilingDb", -3.0}}) == ear::NodeOutcome::reshape);
	Frames more = linkedPlayer.play(4800, loud);
	underCeiling(all, factorOf(-3.0));
	underCeiling(more, factorOf(-3.0));
}

TEST_CASE("A start after a stop plays from rest, as a new node does", "[limiter]") {
	const NodeSettings settings{{"channels", 2}, {"ceilingDb", -3.0}, {"lookaheadMs", 10.0}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	(void)player.play(4800, loud, 256);
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	h.live<lim::linkRow>(false); // a link changed while stopped is taken at the start with no fade
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");
	// Past the start's fade-in on silence, as running() takes the fresh node.
	for (std::size_t c = 0; c < 2; ++c) std::ranges::fill(h.input(lim::in, c), 0.0F);
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(lim::out) == 1.0F);
	(void)h.meter<lim::reduction>();

	NodeSettings unlinked = settings;
	unlinked["link"] = false;
	Harness fresh({.format = format});
	running(fresh, unlinked);
	// The restarted node is fed from its own frame 0, as the fresh one: nothing from before the stop comes out.
	Player restarted(h);
	Player freshPlayer(fresh);
	const Frames a = restarted.play(4800, loud, 256);
	const Frames b = freshPlayer.play(4800, loud, 256);
	CHECK(a == b);
	CHECK(std::all_of(a[0].begin(), a[0].begin() + 480, [](float y) { return y == 0.0F; }));
}

TEST_CASE("Limiter at 64 channels writes every output and holds the ceiling on each", "[limiter]") {
	for (const bool link : {true, false}) {
		INFO("link " << link);
		Harness h({.format = format});
		running(h, {{"channels", 64}, {"link", link}, {"lookaheadMs", 20.0}, {"ceilingDb", -1.0}});
		Player player(h);
		const Frames played = player.play(4800, loud, 256);
		REQUIRE(played.size() == 64);
		for (std::size_t c = 0; c < 64; ++c) {
			INFO(c);
			CHECK(std::any_of(played[c].begin() + 960, played[c].end(), [](float y) { return y != 0.0F; }));
		}
		underCeiling(played, factorOf(-1.0));
		CHECK(h.unwritten() == 0);
	}
}
