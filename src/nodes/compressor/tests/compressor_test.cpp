// The "compressor" node type through its type harness, by the handles its spec declares (compressor_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every gain reduction is read from the
// audio its code writes (the output over its input, frame for frame) and from the meter its code folds, against a model
// of the curve and the follower written here from the documented rules, and every path from the plan its configuration
// declares. What holds for every type together is test/nodes/'s.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "catch2/catch.hpp"
#include "compressor_spec.hpp"
#include "ear/core/latency.hpp"
#include "ear/nodes/compressor.hpp"
#include "ear/testing/type_harness.hpp"

namespace {
namespace cmp = ear::nodes::compressor;
using Harness = ear::testing::TypeHarness<cmp::spec, cmp::Compressor>;
using ear::NodeSettings;

constexpr double rate = 48000.0;
constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};

/// A running node with `settings`, past the start's 5 ms fade-in, its inputs silent so far.
void running(Harness& h, const NodeSettings& settings) {
	REQUIRE_FALSE(h.parse(settings));
	h.add();
	h.blockReady();
	if (h.phase() != "running") h->completeBarrier(); // autoComplete off: the start's drive
	REQUIRE(h.phase() == "running");
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(cmp::out) == 1.0F);
	(void)h.meter<cmp::reduction>(); // the silent blocks' reading
}

using Signal = std::function<float(std::size_t, std::uint64_t)>;
using Frames = std::vector<std::vector<float>>;

Signal silence() {
	return [](std::size_t, std::uint64_t) { return 0.0F; };
}
/// `amplitude` on every frame of every channel.
Signal dc(double amplitude) {
	return [=](std::size_t, std::uint64_t) { return static_cast<float>(amplitude); };
}
/// A sine of `amplitude` at `hz` on every channel, its phase per channel apart.
Signal sine(double hz, double amplitude) {
	return [=](std::size_t c, std::uint64_t n) {
		return static_cast<float>(
			amplitude * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(n) / rate + static_cast<double>(c)));
	};
}
/// Repeatable white noise of peak `amplitude`, a stream per channel.
Signal noise(double amplitude) {
	return [=](std::size_t c, std::uint64_t n) {
		std::uint32_t state = static_cast<std::uint32_t>(n * 2654435761U + c * 40503U + 12345U);
		state = state * 1664525U + 1013904223U;
		return static_cast<float>(amplitude * (static_cast<double>(state >> 8) / static_cast<double>(1U << 23) - 1.0));
	};
}

double factorOf(double db) { return std::pow(10.0, db / 20.0); }
double dbOf(double factor) { return 20.0 * std::log10(std::abs(factor)); }

/// Feeds every `in` channel `in(c, n)` and, while the node has a key bank, every `key` channel `key(c, n)`, n counted
/// from the player's first frame, in blocks of `block`, and keeps every output channel's frames, every input frame and
/// each block's meter reading.
class Player {
public:
	explicit Player(Harness& h) : h_(h) {}
	Frames play(std::uint32_t total, const Signal& in, const Signal& key = silence(), std::uint32_t block = 128) {
		const std::size_t channels = h_->ports().outputs().size();
		const bool keyed = h_->ports().inputs().size() > channels;
		Frames frames(channels);
		for (std::uint32_t done = 0; done < total; done += block) {
			const std::uint32_t size = std::min(block, total - done);
			for (std::size_t c = 0; c < channels; ++c) {
				const std::span<float> input = h_.input(cmp::in, c);
				for (std::uint32_t i = 0; i < size; ++i) input[i] = in(c, at_ + i);
				if (!keyed) continue;
				const std::span<float> sidechain = h_.input(cmp::key, c);
				for (std::uint32_t i = 0; i < size; ++i) sidechain[i] = key(c, at_ + i);
			}
			h_.process(size);
			for (std::size_t c = 0; c < channels; ++c) {
				const std::span<const float> played = h_.output(cmp::out, c);
				frames[c].insert(frames[c].end(), played.begin(), played.begin() + size);
			}
			blocks_.push_back({at_, size, h_.meter<cmp::reduction>()});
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

/// The reduction in dB channel c's output got on each frame, read from the audio: `makeupDb` less the output over its
/// input `in` as dB (the player's frame `first` onward); NaN where the input is too quiet to read it.
std::vector<double> reductionsOf(const std::vector<float>& played, const Signal& in, std::size_t c, std::uint64_t first,
                                 double makeupDb = 0.0) {
	std::vector<double> reductions(played.size(), std::nan(""));
	for (std::size_t n = 0; n < played.size(); ++n) {
		const float x = in(c, first + n);
		if (std::abs(x) >= 1e-3F) reductions[n] = makeupDb - dbOf(static_cast<double>(played[n]) / x);
	}
	return reductions;
}

/// The static curve, written from the documented rule (docs/writing-a-node-type.md#dynamics): with o = level - T, 0
/// where 2o <= -W, o (1 - 1/R) where 2o >= W, (1 - 1/R) (o + W/2)^2 / (2W) between.
double curve(double level, double threshold, double ratio, double knee) {
	const double over = level - threshold;
	const double slope = 1.0 - 1.0 / ratio;
	if (2.0 * over <= -knee) return 0.0;
	if (2.0 * over >= knee) return over * slope;
	const double into = over + knee / 2.0;
	return slope * into * into / (2.0 * knee);
}
/// A follower's pole for `ms` at 48 kHz: e^(-1 / (ms × rate / 1000)).
double pole(double ms) { return std::exp(-1000.0 / (ms * rate)); }

/// The follower, frame for frame: from `from`, toward each frame's `target(n)`, at the attack's pole while the target is
/// above it and the release's otherwise.
std::vector<double> follow(double from, std::size_t frames, const std::function<double(std::size_t)>& target,
                           double attackMs, double releaseMs) {
	std::vector<double> values(frames);
	double v = from;
	for (std::size_t n = 0; n < frames; ++n) {
		const double t = target(n);
		const double p = t > v ? pole(attackMs) : pole(releaseMs);
		v = t + p * (v - t);
		values[n] = v;
	}
	return values;
}

/// Frames [from, from + model.size()) of `measured` against `model`, within `margin` dB.
void matches(const std::vector<double>& measured, std::size_t from, const std::vector<double>& model, double margin) {
	for (std::size_t k = 0; k < model.size(); ++k) {
		INFO("frame " << from + k);
		REQUIRE_FALSE(std::isnan(measured[from + k]));
		REQUIRE(measured[from + k] == Approx(model[k]).margin(margin));
	}
}

bool told(Harness& h, ear::NodePhase phase) {
	return std::ranges::any_of(h->healths(), [&](const ear::NodeHealth& one) { return one.phase == phase; });
}

/// The plan: in to out, and with `keyed` key to out, each a path with no delay.
void pathsAre(Harness& h, bool keyed) {
	const ear::LatencyPlan& plan = h->latencyPlan();
	std::vector<ear::BankPair> pairs{{"in", "out"}};
	if (keyed) pairs.push_back({"key", "out"});
	CHECK(plan.pairs == pairs);
	REQUIRE(plan.onPair.size() == pairs.size());
	for (const auto& [pair, delay] : plan.onPair) CHECK(delay == ear::Delay{ear::Latency{0, 0}});
	CHECK(plan.onBank.empty());
	CHECK(plan.beyond.empty());
}

void append(Frames& to, const Frames& more) {
	for (std::size_t c = 0; c < to.size(); ++c) to[c].insert(to[c].end(), more[c].begin(), more[c].end());
}

} // namespace

TEST_CASE("Compressor declares in and out of channels members and a key bank with key, every row live but channels "
          "and key",
          "[compressor]") {
	CHECK(ear::nodes::makeCompressorNodeType()->name() == "compressor");
	Harness h;
	REQUIRE_FALSE(h.parse(NodeSettings::object()));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2"});
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1", "out.2"});
	REQUIRE_FALSE(h.parse({{"key", true}, {"channels", 3}}));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2", "in.3", "key.1", "key.2", "key.3"});
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1", "out.2", "out.3"});
	REQUIRE_FALSE(h.parse({{"channels", 64}}));
	CHECK(h->ports().outputs().back() == "out.64");

	const auto type = ear::nodes::makeCompressorNodeType();
	for (const char* key : {"channels", "key"}) {
		INFO(key);
		CHECK(type->changeOf(key) == ear::setting::Change::inPlace);
		CHECK_FALSE(type->liveIndexOf(key));
	}
	for (const char* key : {"thresholdDb", "ratio", "kneeDb", "attackMs", "releaseMs", "makeupDb", "link"}) {
		INFO(key);
		CHECK(type->changeOf(key) == ear::setting::Change::live);
	}
	const ear::TypeSchema schema = type->schema();
	REQUIRE(schema.meters.size() == 1);
	CHECK(schema.meters[0].name == "reduction");
	CHECK(schema.meters[0].kind == ear::MeterKind::reduction);
	CHECK(schema.meters[0].max == 40.0);
	CHECK(h.parse({{"ratio", 0.5}}) == "ratio: must be a number from 1 to 20");
}

TEST_CASE("Steady levels across the knee come out on the computed curve, the reduction meter reading it before makeup",
          "[compressor][curve]") {
	// threshold -20, ratio 4, a knee 6 dB wide (from -23 to -17), makeup +6.
	const NodeSettings settings{{"channels", 2},   {"thresholdDb", -20.0}, {"ratio", 4.0},     {"kneeDb", 6.0},
	                            {"makeupDb", 6.0}, {"attackMs", 1.0},      {"releaseMs", 50.0}};
	for (const double level : {-40.0, -26.0, -23.0, -22.0, -21.0, -20.0, -19.0, -17.5, -17.0, -14.0, -6.0, 0.0}) {
		const double expected = curve(level, -20.0, 4.0, 6.0);
		{
			// A constant level: the computed reduction is the curve's on every frame, and the follower settles on it.
			INFO("dc at " << level << " dB, expecting " << expected << " dB");
			Harness h({.format = format});
			running(h, settings);
			Player player(h);
			const Signal in = dc(factorOf(level));
			const Frames played = player.play(9600, in);
			for (std::size_t c = 0; c < 2; ++c) {
				const double reduction = reductionsOf(played[c], in, c, 0, 6.0).back();
				CHECK(reduction == Approx(expected).margin(0.01));
			}
			CHECK(*player.blocks().back().reading == Approx(expected).margin(0.01));
		}
		{
			// A 1 kHz sine of that peak, its sample peaks read with a fast attack and a slow release: within 0.1 dB.
			INFO("sine at " << level << " dB, expecting " << expected << " dB");
			Harness h({.format = format});
			NodeSettings sineSettings = settings;
			sineSettings["attackMs"] = 0.1;
			sineSettings["releaseMs"] = 5000.0;
			running(h, sineSettings);
			Player player(h);
			const Signal in = sine(1000.0, factorOf(level));
			const Frames played = player.play(48000, in);
			for (std::size_t c = 0; c < 2; ++c) {
				const std::vector<double> reductions = reductionsOf(played[c], in, c, 0, 6.0);
				for (std::size_t n = 47520; n < reductions.size(); ++n) {
					if (std::isnan(reductions[n])) continue;
					INFO("channel " << c << ", frame " << n);
					REQUIRE(reductions[n] == Approx(expected).margin(0.1));
				}
			}
			for (std::size_t b = player.blocks().size() - 4; b < player.blocks().size(); ++b)
				CHECK(*player.blocks()[b].reading == Approx(expected).margin(0.1));
		}
	}
}

TEST_CASE("The reduction follows a step at attackMs and releases at releaseMs, frame for frame", "[compressor]") {
	// threshold -20, ratio 4, a hard knee: 0 dBFS is 15 dB of reduction, -40 none.
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"kneeDb", 0.0}, {"attackMs", 10.0}, {"releaseMs", 100.0}});
	const Signal in = [](std::size_t, std::uint64_t n) { return n < 4800 || n >= 28800 ? 0.01F : 1.0F; };
	Player player(h);
	const Frames played = player.play(76800, in);
	const std::vector<double> reductions = reductionsOf(played[0], in, 0, 0);
	const std::vector<double> model =
		follow(0.0, 76800, [](std::size_t n) { return n < 4800 || n >= 28800 ? 0.0 : 15.0; }, 10.0, 100.0);
	matches(reductions, 0, model, 1e-3);
	// 1 - 1/e of the way in the row's milliseconds: 480 frames after the step up, 4800 after the step down.
	CHECK(reductions[4800 + 479] == Approx(15.0 * (1.0 - 1.0 / std::numbers::e)).margin(0.01));
	CHECK(reductions[28800 + 4799] == Approx(15.0 / std::numbers::e).margin(0.01));
	// Each block's reading is that block's largest reduction, read from the audio.
	for (const Player::Block& block : player.blocks()) {
		double most = 0.0;
		for (std::uint32_t i = 0; i < block.frames; ++i) most = std::max(most, reductions[block.at + i]);
		REQUIRE(block.reading.has_value());
		INFO("block at " << block.at);
		CHECK(*block.reading == Approx(most).margin(0.01));
	}
	// Under the threshold the input comes out exactly, and reads 0.
	Harness quiet({.format = format});
	running(quiet, {{"channels", 2}});
	Player quietPlayer(quiet);
	const Signal low = sine(1000.0, factorOf(-24.0));
	const Frames out = quietPlayer.play(4800, low);
	for (std::size_t c = 0; c < 2; ++c)
		for (std::size_t n = 0; n < out[c].size(); ++n) REQUIRE(out[c][n] == low(c, n));
	for (const Player::Block& block : quietPlayer.blocks()) CHECK(block.reading == 0.0);
}

TEST_CASE("A step of kneeDb at a level on the knee moves the gain at the attack and the release, never at once",
          "[compressor]") {
	// On the threshold (-20, ratio 4): a 6 dB knee reduces 0.5625 dB, a hard knee none, a 24 dB knee 2.25 dB.
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"kneeDb", 6.0}, {"attackMs", 5.0}, {"releaseMs", 50.0}});
	const Signal in = dc(factorOf(-20.0));
	Player player(h);
	Frames played = player.play(9600, in);
	const std::uint64_t first = player.at();
	h.live<cmp::kneeRow>(0.0);
	append(played, player.play(9600, in));
	const std::uint64_t second = player.at();
	h.live<cmp::kneeRow>(24.0);
	append(played, player.play(9600, in));
	const std::vector<double> reductions = reductionsOf(played[0], in, 0, 0);
	CHECK(reductions[first - 1] == Approx(0.5625).margin(1e-3));
	const std::vector<double> down = follow(0.5625, 9600, [](std::size_t) { return 0.0; }, 5.0, 50.0);
	matches(reductions, first, down, 1e-3);
	const std::vector<double> up = follow(down.back(), 9600, [](std::size_t) { return 2.25; }, 5.0, 50.0);
	matches(reductions, second, up, 1e-3);
	// The largest step from one frame to the next is the follower's first, (1 - pole) of the distance.
	double largest = 0.0;
	for (std::size_t n = 1; n < reductions.size(); ++n)
		largest = std::max(largest, std::abs(reductions[n] - reductions[n - 1]));
	CHECK(largest <= (1.0 - pole(5.0)) * 2.25 + 1e-3);
}

TEST_CASE("A step of link moves each channel's gain at the attack and the release, one gain linked and its own "
          "without",
          "[compressor]") {
	// Channel 1 at 0 dBFS (15 dB of reduction), channel 2 at -30 (under the threshold, its own reduction none).
	Harness h({.format = format});
	running(h, {{"channels", 2}, {"kneeDb", 0.0}, {"attackMs", 2.0}, {"releaseMs", 40.0}});
	const Signal in = [](std::size_t c, std::uint64_t) { return c == 0 ? 1.0F : static_cast<float>(factorOf(-30.0)); };
	Player player(h);
	Frames played = player.play(9600, in);
	const std::uint64_t off = player.at();
	h.live<cmp::linkRow>(false);
	append(played, player.play(19200, in));
	const std::uint64_t on = player.at();
	h.live<cmp::linkRow>(true);
	append(played, player.play(9600, in));
	const std::vector<double> loud = reductionsOf(played[0], in, 0, 0);
	const std::vector<double> quiet = reductionsOf(played[1], in, 1, 0);
	// Linked, both channels get the loud one's reduction.
	const std::vector<double> linked = follow(0.0, off, [](std::size_t) { return 15.0; }, 2.0, 40.0);
	matches(loud, 0, linked, 1e-3);
	matches(quiet, 0, linked, 1e-3);
	// Unlinked, the loud channel keeps its 15 dB and the quiet one releases to none; linked again, it attacks back.
	matches(loud, off, std::vector<double>(on - off + 9600, 15.0), 1e-3);
	const std::vector<double> released = follow(linked.back(), on - off, [](std::size_t) { return 0.0; }, 2.0, 40.0);
	matches(quiet, off, released, 1e-3);
	matches(quiet, on, follow(released.back(), 9600, [](std::size_t) { return 15.0; }, 2.0, 40.0), 1e-3);
	// The meter is the node's: the most any channel reduced, 15 dB throughout.
	for (const Player::Block& block : player.blocks())
		if (block.at >= 4800) CHECK(*block.reading == Approx(15.0).margin(0.01));
}

TEST_CASE("A threshold that ramps moves the gain at the attack, and makeup ramps over 20 ms", "[compressor]") {
	// -10 dBFS against threshold -20, ratio 4, hard knee: 7.5 dB, and 22.5 once the threshold is -40.
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"kneeDb", 0.0}, {"attackMs", 10.0}, {"releaseMs", 100.0}});
	const Signal in = dc(factorOf(-10.0));
	Player player(h);
	Frames played = player.play(24000, in);
	const std::uint64_t moved = player.at();
	h.live<cmp::thresholdRow>(-40.0);
	append(played, player.play(24000, in));
	const std::vector<double> reductions = reductionsOf(played[0], in, 0, 0);
	// The threshold's ramp: frame k of it is -20 + (-40 - -20)(k + 1) / 960, then -40.
	const auto threshold = [](std::size_t k) { return k + 1 >= 960 ? -40.0 : -20.0 - 20.0 * (k + 1) / 960.0; };
	const std::vector<double> model = follow(
		reductions[moved - 1], 24000, [&](std::size_t k) { return curve(-10.0, threshold(k), 4.0, 0.0); }, 10.0, 100.0);
	CHECK(reductions[moved - 1] == Approx(7.5).margin(1e-3));
	matches(reductions, moved, model, 1e-3);
	CHECK(reductions.back() == Approx(22.5).margin(1e-3));

	// Makeup under the threshold: the gain in dB is linear over the ramp's 960 frames, then exactly the target's.
	Harness made({.format = format});
	running(made, {{"channels", 1}});
	const Signal low = dc(factorOf(-30.0));
	Player madePlayer(made);
	Frames before = madePlayer.play(1200, low);
	CHECK(before[0].back() == low(0, 0));
	made.live<cmp::makeupRow>(12.0);
	const Frames after = madePlayer.play(2400, low);
	for (std::size_t k = 0; k < after[0].size(); ++k) {
		INFO(k);
		const double expected = k + 1 >= 960 ? 12.0 : 12.0 * (k + 1) / 960.0;
		REQUIRE(dbOf(after[0][k] / low(0, 0)) == Approx(expected).margin(1e-4));
	}
}

TEST_CASE("With key the level is read from the key bank, in played through at its gain", "[compressor][key]") {
	// threshold -40, ratio 10, hard knee: a key at 0 dBFS is 36 dB of reduction, a silent one none, whatever `in` is.
	const NodeSettings settings{{"channels", 2}, {"key", true},     {"thresholdDb", -40.0}, {"ratio", 10.0},
	                            {"kneeDb", 0.0}, {"attackMs", 5.0}, {"releaseMs", 400.0}};
	for (const bool link : {true, false}) {
		INFO("link " << link);
		NodeSettings linked = settings;
		linked["link"] = link;
		Harness h({.format = format});
		running(h, linked);
		pathsAre(h, true);
		Player player(h);
		const Signal in = sine(440.0, 0.9);
		// Key 1 at 0 dBFS from frame 4800 to 28800, key 2 silent throughout.
		const Signal key = [](std::size_t c, std::uint64_t n) {
			return c == 0 && n >= 4800 && n < 28800 ? 1.0F : 0.0F;
		};
		const Frames played = player.play(48000, in, key);
		// The key silent at first: `in` at 0.9, far over the threshold, comes out exactly.
		for (std::size_t c = 0; c < 2; ++c)
			for (std::size_t n = 0; n < 4800; ++n) REQUIRE(played[c][n] == in(c, n));
		const auto target = [](std::size_t n) { return n >= 4800 && n < 28800 ? 36.0 : 0.0; };
		const std::vector<double> model = follow(0.0, 48000, target, 5.0, 400.0);
		const std::vector<double> first = reductionsOf(played[0], in, 0, 0);
		const std::vector<double> second = reductionsOf(played[1], in, 1, 0);
		for (std::size_t n = 0; n < 48000; ++n) {
			if (std::isnan(first[n]) || std::isnan(second[n])) continue;
			INFO("frame " << n);
			REQUIRE(first[n] == Approx(model[n]).margin(1e-3));
			// Linked, key 1 ducks both channels; unlinked, channel 2's own key is silent, so it plays exactly.
			if (link) REQUIRE(second[n] == Approx(model[n]).margin(1e-3));
			else REQUIRE(played[1][n] == in(1, n));
		}
	}
}

TEST_CASE("Key turned off while playing releases the gain at releaseMs, the level read from in from the new code's "
          "first block",
          "[compressor][key][reshape]") {
	// threshold -20, ratio 4, hard knee: the key at 0 dBFS is 15 dB, `in` at -30 under the threshold none.
	const NodeSettings keyed{{"channels", 2},        {"key", true},     {"kneeDb", 0.0},
	                         {"thresholdDb", -20.0}, {"attackMs", 5.0}, {"releaseMs", 100.0}};
	Harness h({.format = format});
	running(h, keyed);
	const Signal in = sine(440.0, factorOf(-30.0));
	Player player(h);
	Frames played = player.play(9600, in, dc(1.0));
	const std::uint64_t off = player.at();
	NodeSettings plain = keyed;
	plain["key"] = false;
	CHECK(h.change(plain) == ear::NodeOutcome::reshape);
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2"});
	pathsAre(h, false);
	append(played, player.play(24000, in));
	CHECK(h.phase() == "running");
	CHECK(told(h, ear::NodePhase::reconfiguring));
	CHECK_FALSE(told(h, ear::NodePhase::stopping));
	const std::vector<double> model =
		follow(0.0, off + 24000, [&](std::size_t n) { return n < off ? 15.0 : 0.0; }, 5.0, 100.0);
	for (std::size_t c = 0; c < 2; ++c) {
		INFO("channel " << c);
		const std::vector<double> reductions = reductionsOf(played[c], in, c, 0);
		for (std::size_t n = 0; n < model.size(); ++n)
			if (!std::isnan(reductions[n])) REQUIRE(reductions[n] == Approx(model[n]).margin(1e-3));
	}
}

TEST_CASE("Key turned on while playing releases the gain while the new bank is unlinked, then the key takes it down "
          "at the attack",
          "[compressor][key][reshape]") {
	// threshold -20, ratio 4, hard knee: `in` at 0 dBFS is 15 dB from in; the key at -10 dBFS is 7.5 dB.
	const NodeSettings plain{{"channels", 2}, {"kneeDb", 0.0}, {"attackMs", 5.0}, {"releaseMs", 100.0}};
	Harness h({.format = format});
	running(h, plain);
	const Signal in = sine(440.0, 1.0);
	Player player(h);
	Frames played = player.play(9600, in);
	const std::uint64_t on = player.at();
	NodeSettings keyed = plain;
	keyed["key"] = true;
	CHECK(h.change(keyed) == ear::NodeOutcome::reshape);
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2", "key.1", "key.2"});
	pathsAre(h, true);
	// The key's routes link 9600 frames later: zeros until then, as an unlinked input reads.
	const std::uint64_t linked = on + 9600;
	const Signal key = [=](std::size_t, std::uint64_t n) {
		return n >= linked ? static_cast<float>(factorOf(-10.0)) : 0.0F;
	};
	append(played, player.play(19200, in, key));
	CHECK_FALSE(told(h, ear::NodePhase::stopping));
	// Before the change the level is `in`'s, the louder of the two channels' samples on each frame (linked); from the
	// change it is the key's, zeros until its routes link. The follower carries on across the swap.
	const auto target = [&](std::size_t n) {
		if (n >= on) return n >= linked ? 7.5 : 0.0;
		const double loudest = std::max(std::abs(in(0, n)), std::abs(in(1, n)));
		return curve(dbOf(static_cast<float>(loudest)), -20.0, 4.0, 0.0);
	};
	const std::vector<double> model = follow(0.0, on + 19200, target, 5.0, 100.0);
	CHECK(model[on - 1] > 14.5);
	for (std::size_t c = 0; c < 2; ++c) {
		INFO("channel " << c);
		const std::vector<double> reductions = reductionsOf(played[c], in, c, 0);
		for (std::size_t n = 0; n < model.size(); ++n) {
			if (std::isnan(reductions[n])) continue;
			INFO("frame " << n);
			REQUIRE(reductions[n] == Approx(model[n]).margin(1e-3));
		}
		// While the key is unlinked the gain releases toward none: below the 15 dB it carried, never at once.
		CHECK(reductions[linked - 1] < 2.5);
		CHECK(reductions.back() == Approx(7.5).margin(1e-3));
	}
}

TEST_CASE("Compressor's channels go from 2 to 4 and back in place, the kept channels playing on sample for sample, "
          "never stopping",
          "[compressor][reshape]") {
	const NodeSettings settings{{"channels", 2}, {"link", false}, {"thresholdDb", -30.0}, {"releaseMs", 200.0}};
	const Signal in = noise(1.0);
	Harness plain({.format = format});
	Harness shaped({.format = format});
	running(plain, settings);
	running(shaped, settings);
	Player plainPlayer(plain);
	Player shapedPlayer(shaped);
	REQUIRE(shapedPlayer.play(4800, in) == plainPlayer.play(4800, in));

	NodeSettings wider = settings;
	wider["channels"] = 4;
	CHECK(shaped.change(wider) == ear::NodeOutcome::reshape);
	pathsAre(shaped, false);
	const Frames reshaped = shapedPlayer.play(4800, in);
	const Frames expected = plainPlayer.play(4800, in);
	REQUIRE(reshaped.size() == 4);
	for (std::size_t c = 0; c < 2; ++c) {
		INFO(c);
		CHECK(reshaped[c] == expected[c]);
	}
	// A channel added starts at no reduction: its first frame's gain is its first computed reduction's attack step.
	for (std::size_t c = 2; c < 4; ++c) {
		INFO(c);
		const double x = in(c, 4800);
		const double computed = curve(dbOf(x), -30.0, 4.0, 6.0);
		const double first = (1.0 - pole(10.0)) * computed;
		CHECK(-dbOf(reshaped[c][0] / x) == Approx(first).margin(1e-3));
	}
	CHECK(shaped.swaps() == 1);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));

	NodeSettings narrower = wider;
	narrower["channels"] = 2;
	CHECK(shaped.change(narrower) == ear::NodeOutcome::reshape);
	CHECK(shapedPlayer.play(4800, in) == plainPlayer.play(4800, in));
	CHECK(shaped->ports().outputs().size() == 2);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));

	// With key, the key bank grows and shrinks with it.
	Harness keyed({.format = format});
	running(keyed, {{"channels", 2}, {"key", true}});
	CHECK(keyed.change({{"channels", 3}, {"key", true}}) == ear::NodeOutcome::reshape);
	CHECK(keyed->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2", "in.3", "key.1", "key.2", "key.3"});
	pathsAre(keyed, true);
}

TEST_CASE("A change of every live key is a retune, with no hook, no restart and no swap", "[compressor]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const std::size_t healths = h->healths().size();
	CHECK(h.change({{"thresholdDb", -30.0},
	                {"ratio", 8.0},
	                {"kneeDb", 0.0},
	                {"attackMs", 1.0},
	                {"releaseMs", 20.0},
	                {"makeupDb", 3.0},
	                {"link", false}}) == ear::NodeOutcome::retune);
	h.process();
	CHECK(h->healths().size() == healths);
	CHECK(h.swaps() == 0);
}

TEST_CASE("One infinite sample on in or key leaves every other frame finite and the gain back on its curve",
          "[compressor]") {
	// An infinite sample is no level to read (docs/writing-a-node-type.md#dynamics): its frame plays it at the gain the
	// follower had, and the follower carries on finite, so the node plays as one that never had it once its release
	// has passed.
	constexpr std::uint64_t bad = 2400;
	const float infinity = std::numeric_limits<float>::infinity();
	const Signal clean = sine(440.0, 0.5);
	const Signal spoilt = [&](std::size_t c, std::uint64_t n) { return c == 0 && n == bad ? infinity : clean(c, n); };
	for (const bool keyed : {false, true}) {
		for (const bool link : {true, false}) {
			INFO("key " << keyed << ", link " << link);
			const NodeSettings settings{{"channels", 2}, {"key", keyed},    {"link", link},     {"thresholdDb", -20.0},
			                            {"ratio", 4.0},  {"attackMs", 1.0}, {"releaseMs", 50.0}};
			Harness h({.format = format});
			running(h, settings);
			Harness reference({.format = format});
			running(reference, settings);
			Player player(h);
			Player referencePlayer(reference);
			const Frames played = keyed ? player.play(48000, clean, spoilt) : player.play(48000, spoilt);
			const Frames expected =
				keyed ? referencePlayer.play(48000, clean, clean) : referencePlayer.play(48000, clean);
			for (std::size_t c = 0; c < 2; ++c) {
				for (std::size_t n = 0; n < played[c].size(); ++n) {
					if (!keyed && c == 0 && n == bad) continue; // the infinite sample itself, played at a finite gain
					INFO("channel " << c << ", frame " << n);
					REQUIRE(std::isfinite(played[c][n]));
				}
				// Ten releases on, the follower is where it would have been.
				for (std::size_t n = bad + 24000; n < played[c].size(); ++n) {
					INFO("channel " << c << ", frame " << n);
					REQUIRE(played[c][n] == Approx(expected[c][n]).margin(1e-5));
				}
			}
			REQUIRE(player.blocks().back().reading.has_value());
			CHECK(*player.blocks().back().reading == Approx(*referencePlayer.blocks().back().reading).margin(1e-4));
		}
	}
}

TEST_CASE("A start after a stop plays from rest, as a new node does", "[compressor]") {
	const NodeSettings settings{{"channels", 2}, {"thresholdDb", -30.0}, {"releaseMs", 2000.0}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	(void)player.play(4800, noise(1.0), silence(), 256);
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");
	for (std::size_t c = 0; c < 2; ++c) std::ranges::fill(h.input(cmp::in, c), 0.0F);
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(cmp::out) == 1.0F);
	(void)h.meter<cmp::reduction>();

	Harness fresh({.format = format});
	running(fresh, settings);
	Player restarted(h);
	Player freshPlayer(fresh);
	CHECK(restarted.play(4800, noise(1.0), silence(), 256) == freshPlayer.play(4800, noise(1.0), silence(), 256));
}

TEST_CASE("Latency crosses it unchanged from in and key to out, and an impulse leaves on its own frame",
          "[compressor]") {
	Harness h({.format = format});
	running(h, {{"channels", 2}, {"key", true}, {"thresholdDb", 0.0}});
	Player player(h);
	const Frames played =
		player.play(2400, [](std::size_t c, std::uint64_t n) { return n == 100 ? (c == 0 ? 0.5F : -0.875F) : 0.0F; });
	for (std::size_t n = 0; n < played[0].size(); ++n) {
		INFO(n);
		REQUIRE(played[0][n] == (n == 100 ? 0.5F : 0.0F));
		REQUIRE(played[1][n] == (n == 100 ? -0.875F : 0.0F));
	}
	// Beyond out.2 256 frames: told on every in and key port; beyond key.1 480: told on each output.
	const ear::Ports& ports = h->ports();
	std::vector<std::optional<ear::Latency>> inputPeers(ports.inputs().size());
	std::vector<std::optional<ear::Latency>> outputPeers(ports.outputs().size());
	outputPeers[1] = ear::Latency{256, 256};
	inputPeers[2] = ear::Latency{480, 480};
	const ear::LatencyFacts facts = ear::workOut(ports, h->latencyPlan(), inputPeers, outputPeers);
	REQUIRE(facts.told.size() == 6);
	for (std::size_t p = 0; p < 4; ++p) CHECK(facts.told[p] == ear::Latency{256, 256});
	CHECK(facts.told[4] == ear::Latency{0, 480});
	CHECK(facts.told[5] == ear::Latency{0, 480});
}

TEST_CASE("Compressor at 64 channels with key writes every output", "[compressor]") {
	for (const bool link : {true, false}) {
		INFO("link " << link);
		Harness h({.format = format});
		running(h, {{"channels", 64}, {"key", true}, {"link", link}, {"thresholdDb", -30.0}});
		Player player(h);
		const Frames played = player.play(4800, noise(1.0), noise(0.5), 256);
		REQUIRE(played.size() == 64);
		for (std::size_t c = 0; c < 64; ++c) {
			INFO(c);
			CHECK(std::any_of(played[c].begin(), played[c].end(), [](float y) { return y != 0.0F; }));
			CHECK(std::all_of(played[c].begin(), played[c].end(), [](float y) { return std::isfinite(y); }));
		}
		CHECK(h.unwritten() == 0);
		CHECK(*player.blocks().back().reading > 0.0);
	}
}
