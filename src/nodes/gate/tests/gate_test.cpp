// The "gate" node type through its type harness, by the handles its spec declares (gate_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every gain is read from the audio its
// code writes (the output over its input, frame for frame) and the meters from what its code folds, against a model of
// the peak hold, the decision and the follower written here from the documented rules (docs/node-types.md#gate), and
// every path from the plan its configuration declares. What holds for every type together is test/nodes/'s.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/latency.hpp"
#include "ear/nodes/gate.hpp"
#include "ear/testing/type_harness.hpp"
#include "gate_spec.hpp"

namespace {
namespace gt = ear::nodes::gate;
using Harness = ear::testing::TypeHarness<gt::spec, gt::Gate>;
using ear::NodeSettings;

constexpr double rate = 48000.0;
constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};
/// The peak hold's window at 48 kHz: 20 ms.
constexpr std::size_t window = 960;
constexpr double inf = std::numeric_limits<double>::infinity();

/// A running node with `settings`, past the start's 5 ms fade-in, its inputs silent so far.
void running(Harness& h, const NodeSettings& settings) {
	REQUIRE_FALSE(h.parse(settings));
	h.add();
	h.blockReady();
	if (h.phase() != "running") h->completeBarrier(); // autoComplete off: the start's drive
	REQUIRE(h.phase() == "running");
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(gt::out) == 1.0F);
	(void)h.meter<gt::reduction>(); // the silent blocks' readings
	(void)h.meter<gt::open>();
}

using Signal = std::function<float(std::size_t, std::uint64_t)>;
using Frames = std::vector<std::vector<float>>;

double factorOf(double db) { return std::pow(10.0, db / 20.0); }
double dbOf(double factor) { return 20.0 * std::log10(std::abs(factor)); }

Signal silence() {
	return [](std::size_t, std::uint64_t) { return 0.0F; };
}
/// `db` dBFS on every frame of every channel.
Signal dc(double db) {
	return [=](std::size_t, std::uint64_t) { return static_cast<float>(factorOf(db)); };
}
/// A sine of peak `db` dBFS at `hz` on every channel, its phase per channel apart.
Signal sine(double hz, double db) {
	return [=](std::size_t c, std::uint64_t n) {
		return static_cast<float>(factorOf(db) * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(n) / rate +
		                                                  static_cast<double>(c)));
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
/// `loud` dBFS on frames [from, to), `quiet` dBFS elsewhere, on every channel.
Signal burst(std::uint64_t from, std::uint64_t to, double loud, double quiet) {
	return
		[=](std::size_t, std::uint64_t n) { return static_cast<float>(factorOf(n >= from && n < to ? loud : quiet)); };
}

/// Feeds every `in` channel `in(c, n)` and, while the node has a key bank, every `key` channel `key(c, n)`, n counted
/// from the player's first frame, in blocks of `block`, and keeps every output channel's frames and each block's
/// readings.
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
				const std::span<float> input = h_.input(gt::in, c);
				for (std::uint32_t i = 0; i < size; ++i) input[i] = in(c, at_ + i);
				if (!keyed) continue;
				const std::span<float> sidechain = h_.input(gt::key, c);
				for (std::uint32_t i = 0; i < size; ++i) sidechain[i] = key(c, at_ + i);
			}
			h_.process(size);
			for (std::size_t c = 0; c < channels; ++c) {
				const std::span<const float> played = h_.output(gt::out, c);
				frames[c].insert(frames[c].end(), played.begin(), played.begin() + size);
			}
			blocks_.push_back({at_, size, h_.meter<gt::reduction>(), h_.meter<gt::open>()});
			at_ += size;
		}
		return frames;
	}
	std::uint64_t at() const noexcept { return at_; }
	struct Block {
		std::uint64_t at;
		std::uint32_t frames;
		std::optional<double> reduction;
		std::optional<bool> open;
	};
	const std::vector<Block>& blocks() const noexcept { return blocks_; }

private:
	Harness& h_;
	std::uint64_t at_ = 0;
	std::vector<Block> blocks_;
};

/// The reduction in dB channel c's output got on each frame, read from the audio: the output over its input `in` as dB
/// below 0 (the player's frame `first` onward), infinity for exact zeros out of a sounding input.
std::vector<double> reductionsOf(const std::vector<float>& played, const Signal& in, std::size_t c,
                                 std::uint64_t first = 0) {
	std::vector<double> reductions(played.size(), std::nan(""));
	for (std::size_t n = 0; n < played.size(); ++n) {
		const float x = in(c, first + n);
		if (x == 0.0F) continue;
		reductions[n] = played[n] == 0.0F ? inf : -dbOf(static_cast<double>(played[n]) / x);
	}
	return reductions;
}

/// A follower's pole for `ms` at 48 kHz: e^(-1 / (ms × rate / 1000)).
double pole(double ms) { return std::exp(-1000.0 / (ms * rate)); }

/// The gate's settings as the model reads them, each frame's threshold and range from the player's frame.
struct Rules {
	std::function<double(std::size_t)> thresholdDb = [](std::size_t) { return -60.0; };
	double hysteresisDb = 3.0;
	std::function<double(std::size_t)> rangeDb = [](std::size_t) { return -90.0; };
	double attackMs = 1.0;
	double holdMs = 50.0;
	double releaseMs = 200.0;
	bool link = true;
};

/// What the model gives per channel per frame: the reduction in dB (infinity for silence) and whether the gate that
/// channel follows is open.
struct Modelled {
	std::vector<std::vector<double>> reductions;
	std::vector<std::vector<bool>> open;
};

/// One gate's decision, written from the documented rule: open above the threshold, held open while the level is at
/// or above the close level, closed once it has been below it for more than the hold's frames.
struct Decision {
	bool open = false;
	std::size_t below = 0;
	bool step(double peakDb, double thresholdDb, double closeDb, std::size_t hold) {
		if (peakDb > thresholdDb) {
			open = true;
			below = 0;
		} else if (open) {
			if (peakDb >= closeDb) below = 0;
			else if (below >= hold) open = false;
			else ++below;
		}
		return open;
	}
};

/// The largest |x| over the last 20 ms on each frame, from silence before the first: a running maximum kept as a
/// queue of the frames no later one is at or above.
std::vector<double> peakHolds(const std::vector<float>& x) {
	std::vector<double> holds(x.size());
	std::deque<std::size_t> candidates;
	for (std::size_t n = 0; n < x.size(); ++n) {
		while (!candidates.empty() && std::abs(x[candidates.back()]) <= std::abs(x[n])) candidates.pop_back();
		candidates.push_back(n);
		while (candidates.front() + window <= n) candidates.pop_front();
		holds[n] = std::abs(static_cast<double>(x[candidates.front()]));
	}
	return holds;
}

/// The gate, frame for frame from rest (closed at the range, its peak holds silent), on what each channel detects
/// `detected[c]`: each channel's peak hold the largest |x| over the last 20 ms, linked the largest of those, the
/// decision on it, and the follower on the reduction, rising at the release and falling at the attack, a closed gate
/// at -90 snapped to silence within 0.1 dB.
Modelled model(const std::vector<std::vector<float>>& detected, const Rules& rules, std::size_t from = 0,
               std::vector<double> start = {}) {
	const std::size_t channels = detected.size();
	const std::size_t frames = detected[0].size();
	const auto hold = static_cast<std::size_t>(std::llround(rules.holdMs * rate / 1000.0));
	Modelled m{std::vector<std::vector<double>>(channels, std::vector<double>(frames)),
	           std::vector<std::vector<bool>>(channels, std::vector<bool>(frames))};
	std::vector<std::vector<double>> holds;
	for (const std::vector<float>& one : detected) holds.push_back(peakHolds(one));
	std::vector<Decision> own(channels);
	Decision linked;
	std::vector<double> v = start;
	for (std::size_t n = 0; n < frames; ++n) {
		const double threshold = rules.thresholdDb(from + n);
		const double range = rules.rangeDb(from + n);
		const double closed = range <= -90.0 ? 90.0 : -range;
		std::vector<double> peaks(channels);
		double loudest = -inf;
		for (std::size_t c = 0; c < channels; ++c) {
			peaks[c] = dbOf(holds[c][n]);
			loudest = std::max(loudest, peaks[c]);
		}
		const bool linkedOpen = linked.step(loudest, threshold, threshold - rules.hysteresisDb, hold);
		for (std::size_t c = 0; c < channels; ++c) {
			const bool ownOpen = own[c].step(peaks[c], threshold, threshold - rules.hysteresisDb, hold);
			const bool open = rules.link ? linkedOpen : ownOpen;
			if (v.size() <= c) v.push_back(closed);
			const double target = open ? 0.0 : closed;
			const double p = target > v[c] ? pole(rules.releaseMs) : pole(rules.attackMs);
			v[c] = target + p * (v[c] - target);
			if (!open && closed >= 90.0 && v[c] >= 89.9) v[c] = 90.0;
			m.reductions[c][n] = v[c] >= 90.0 ? inf : v[c];
			m.open[c][n] = open;
		}
	}
	return m;
}

/// `signal` for `channels` channels over `frames` frames from the player's frame `from`.
std::vector<std::vector<float>> framesOf(const Signal& signal, std::size_t channels, std::size_t frames,
                                         std::uint64_t from = 0) {
	std::vector<std::vector<float>> out(channels, std::vector<float>(frames));
	for (std::size_t c = 0; c < channels; ++c)
		for (std::size_t n = 0; n < frames; ++n) out[c][n] = signal(c, from + n);
	return out;
}

/// Frames [from, from + model.size()) of `measured` against `model`, within `margin` dB, silence exactly.
void matches(const std::vector<double>& measured, std::size_t from, const std::vector<double>& model, double margin) {
	for (std::size_t k = 0; k < model.size(); ++k) {
		if (std::isnan(measured[from + k])) continue;
		INFO("frame " << from + k);
		if (std::isinf(model[k])) REQUIRE(std::isinf(measured[from + k]));
		else REQUIRE(measured[from + k] == Approx(model[k]).margin(margin));
	}
}

/// Each block's reduction is the largest the model gives on its frames and its light whether any channel's gate was
/// open on one, the player's frame `from` the model's first.
void metersMatch(const Player& player, const Modelled& m, double margin, std::uint64_t from = 0) {
	for (const Player::Block& block : player.blocks()) {
		if (block.at < from || block.at + block.frames > from + m.reductions[0].size()) continue;
		double most = 0.0;
		bool open = false;
		for (std::size_t c = 0; c < m.reductions.size(); ++c)
			for (std::uint32_t i = 0; i < block.frames; ++i) {
				const std::size_t n = block.at - from + i;
				most = std::max(most, std::isinf(m.reductions[c][n]) ? 90.0 : m.reductions[c][n]);
				open = open || m.open[c][n];
			}
		INFO("block at " << block.at);
		REQUIRE(block.reduction.has_value());
		REQUIRE(block.open.has_value());
		CHECK(*block.reduction == Approx(most).margin(margin));
		CHECK(*block.open == open);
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

TEST_CASE("Gate declares in and out of channels members and a key bank with key, every row live but channels and key, "
          "and its two meters",
          "[gate]") {
	CHECK(ear::nodes::makeGateNodeType()->name() == "gate");
	Harness h;
	REQUIRE_FALSE(h.parse(NodeSettings::object()));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2"});
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1", "out.2"});
	REQUIRE_FALSE(h.parse({{"key", true}, {"channels", 3}}));
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2", "in.3", "key.1", "key.2", "key.3"});
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1", "out.2", "out.3"});
	REQUIRE_FALSE(h.parse({{"channels", 64}}));
	CHECK(h->ports().outputs().back() == "out.64");

	const auto type = ear::nodes::makeGateNodeType();
	for (const char* key : {"channels", "key"}) {
		INFO(key);
		CHECK(type->changeOf(key) == ear::setting::Change::inPlace);
		CHECK_FALSE(type->liveIndexOf(key));
	}
	for (const char* key : {"thresholdDb", "hysteresisDb", "rangeDb", "attackMs", "holdMs", "releaseMs", "link"}) {
		INFO(key);
		CHECK(type->changeOf(key) == ear::setting::Change::live);
	}
	const ear::TypeSchema schema = type->schema();
	REQUIRE(schema.meters.size() == 2);
	CHECK(schema.meters[0].name == "reduction");
	CHECK(schema.meters[0].kind == ear::MeterKind::reduction);
	CHECK(schema.meters[0].max == 90.0);
	CHECK(schema.meters[1].name == "open");
	CHECK(schema.meters[1].kind == ear::MeterKind::light);
	CHECK(h.parse({{"holdMs", -1.0}}) == "holdMs: must be a number of ms from 0 to 2000");
}

TEST_CASE("A burst opens it at the attack, the hold keeps it open, and the level below the close level closes it at "
          "the release",
          "[gate]") {
	// Threshold -40, closing below -43; the range -60. A burst at -20 dBFS on frames 4800 to 14400 over -70 dBFS.
	const NodeSettings settings{{"channels", 1},   {"thresholdDb", -40.0}, {"hysteresisDb", 3.0}, {"rangeDb", -60.0},
	                            {"attackMs", 1.0}, {"holdMs", 50.0},       {"releaseMs", 200.0}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	const Signal in = burst(4800, 14400, -20.0, -70.0);
	const Frames played = player.play(48000, in);
	const std::vector<double> reductions = reductionsOf(played[0], in, 0);
	const Modelled m = model(framesOf(in, 1, 48000), {.thresholdDb = [](std::size_t) { return -40.0; },
	                                                  .rangeDb = [](std::size_t) { return -60.0; }});
	matches(reductions, 0, m.reductions[0], 1e-3);
	metersMatch(player, m, 0.01);
	// Closed at the range before the burst; opened on the burst's first frame, one attack step from 60 dB.
	CHECK(reductions[4799] == Approx(60.0).margin(1e-3));
	CHECK(reductions[4800] == Approx(60.0 * pole(1.0)).margin(1e-3));
	CHECK(reductions[4800 + 47] == Approx(60.0 / std::numbers::e).margin(1e-3));
	// The peak hold keeps the burst's last frame (14399) through frame 15358, then the hold's 2400 frames below the
	// close level: open to frame 17758, closing on frame 17759.
	CHECK(m.open[0][17758]);
	CHECK_FALSE(m.open[0][17759]);
	CHECK(reductions[17758] < 1e-6);
	CHECK(reductions[17759] == Approx(60.0 * (1.0 - pole(200.0))).margin(1e-6));
	// 1 - 1/e of the way to the range in releaseMs.
	CHECK(reductions[17759 + 9599] == Approx(60.0 * (1.0 - 1.0 / std::numbers::e)).margin(1e-3));
	// Its light is on for the blocks of the burst and its hold, and off after; the bar settles on the range.
	for (const Player::Block& block : player.blocks()) {
		INFO("block at " << block.at);
		if (block.at + block.frames <= 4800 || block.at >= 17759) CHECK(*block.open == false);
		else CHECK(*block.open == true);
	}
	CHECK(*player.blocks().back().reduction ==
	      Approx(60.0 - 60.0 * std::exp(-(48000.0 - 17759.0) / 9600.0)).margin(1e-2));
	// Every frame-to-frame step of the gain is the follower's, at most (1 - pole) of the distance.
	double largest = 0.0;
	for (std::size_t n = 1; n < reductions.size(); ++n)
		largest = std::max(largest, std::abs(reductions[n] - reductions[n - 1]));
	CHECK(largest <= (1.0 - pole(1.0)) * 60.0 + 1e-3);
}

TEST_CASE("A level between the two thresholds never chatters, nor does a 50 Hz sine just above the threshold",
          "[gate]") {
	// Threshold -40, closing below -46.
	const NodeSettings settings{
		{"channels", 1}, {"thresholdDb", -40.0}, {"hysteresisDb", 6.0}, {"rangeDb", -60.0}, {"holdMs", 0.0}};
	{
		// Opened by a burst at -30, then -43 for a second and a half: open throughout, the input exactly.
		Harness h({.format = format});
		running(h, settings);
		Player player(h);
		const Signal in = burst(0, 4800, -30.0, -43.0);
		const Frames played = player.play(76800, in);
		const Modelled m = model(framesOf(in, 1, 76800), {.thresholdDb = [](std::size_t) { return -40.0; },
		                                                  .hysteresisDb = 6.0,
		                                                  .rangeDb = [](std::size_t) { return -60.0; },
		                                                  .holdMs = 0.0});
		matches(reductionsOf(played[0], in, 0), 0, m.reductions[0], 1e-3);
		CHECK(std::ranges::all_of(m.open[0], [](bool open) { return open; }));
		for (const Player::Block& block : player.blocks()) CHECK(*block.open == true);
		for (std::size_t n = 48000; n < played[0].size(); ++n) REQUIRE(played[0][n] == in(0, n));
	}
	{
		// From closed, -43 never opens it: it stays at the range.
		Harness h({.format = format});
		running(h, settings);
		Player player(h);
		const Signal in = dc(-43.0);
		const std::vector<double> reductions = reductionsOf(player.play(48000, in)[0], in, 0);
		for (const double r : reductions) REQUIRE(r == Approx(60.0).margin(1e-3));
		for (const Player::Block& block : player.blocks()) CHECK(*block.open == false);
	}
	{
		// A 50 Hz sine whose peak is 1 dB over the threshold, with no hysteresis and no hold: the 20 ms peak hold spans
		// a whole period, so the level never falls between its peaks and the gate stays open from its first frame.
		NodeSettings tight = settings;
		tight["hysteresisDb"] = 0.0;
		Harness h({.format = format});
		running(h, tight);
		Player player(h);
		const Signal in = sine(50.0, -39.0);
		const Frames played = player.play(96000, in);
		const Modelled m = model(framesOf(in, 1, 96000), {.thresholdDb = [](std::size_t) { return -40.0; },
		                                                  .hysteresisDb = 0.0,
		                                                  .rangeDb = [](std::size_t) { return -60.0; },
		                                                  .holdMs = 0.0});
		const auto first = std::ranges::find(m.open[0], true) - m.open[0].begin();
		CHECK(first < 960);
		CHECK(std::all_of(m.open[0].begin() + first, m.open[0].end(), [](bool open) { return open; }));
		matches(reductionsOf(played[0], in, 0), 0, m.reductions[0], 1e-3);
		for (const Player::Block& block : player.blocks())
			if (block.at >= 960) CHECK(*block.open == true);
	}
}

TEST_CASE("A step of hysteresisDb that closes it moves the gain at releaseMs, not at once", "[gate]") {
	// Threshold -40: opened by a burst at -30, held open at -43 by a hysteresis of 6; a hysteresis of 0 then closes it
	// after its 20 ms hold.
	const NodeSettings settings{{"channels", 1},    {"thresholdDb", -40.0}, {"hysteresisDb", 6.0},
	                            {"rangeDb", -50.0}, {"holdMs", 20.0},       {"releaseMs", 100.0}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	const Signal in = burst(0, 4800, -30.0, -43.0);
	Frames played = player.play(19200, in);
	const std::uint64_t stepped = player.at();
	h.live<gt::hysteresisRow>(0.0);
	append(played, player.play(28800, in));
	const std::vector<double> reductions = reductionsOf(played[0], in, 0);
	// The model: the first part at a hysteresis of 6, from the step on at 0, the decision and follower carried on.
	Rules before{.thresholdDb = [](std::size_t) { return -40.0; },
	             .hysteresisDb = 6.0,
	             .rangeDb = [](std::size_t) { return -50.0; },
	             .holdMs = 20.0,
	             .releaseMs = 100.0};
	const Modelled first = model(framesOf(in, 1, stepped), before);
	matches(reductions, 0, first.reductions[0], 1e-3);
	CHECK(reductions[stepped - 1] < 1e-6);
	// From the step: the level -43 is below -40 now, so after the hold's 960 frames the gate closes and the gain falls
	// toward -50 at the release, frame for frame, its first step (1 - pole) of the way.
	const std::size_t closes = stepped + 960;
	for (std::size_t n = stepped; n < closes; ++n) REQUIRE(reductions[n] < 1e-6);
	double v = 0.0;
	for (std::size_t n = closes; n < reductions.size(); ++n) {
		v = 50.0 + pole(100.0) * (v - 50.0);
		INFO("frame " << n);
		REQUIRE(reductions[n] == Approx(v).margin(1e-3));
	}
	CHECK(reductions[closes] == Approx(50.0 * (1.0 - pole(100.0))).margin(1e-6));
	for (const Player::Block& block : player.blocks()) {
		INFO("block at " << block.at);
		CHECK(*block.open == (block.at < closes));
	}
}

TEST_CASE("At rangeDb -90 a closed gate plays exact zeros, its reduction reading 90, and a range ramps at the attack "
          "and release",
          "[gate]") {
	// A burst opens it; once closed the gain falls at a 20 ms release until it is within 0.1 dB of silence, then plays
	// exact zeros.
	const NodeSettings settings{{"channels", 2}, {"thresholdDb", -50.0}, {"holdMs", 0.0}, {"releaseMs", 20.0}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	const Signal in = burst(2400, 4800, -20.0, -60.0);
	const Frames before = player.play(24000, in);
	// From rest it is closed at silence: exact zeros out of a sounding input, reading 90.
	for (std::size_t c = 0; c < 2; ++c)
		for (std::size_t n = 0; n < 2400; ++n) REQUIRE(before[c][n] == 0.0F);
	const Modelled m = model(framesOf(in, 2, 24000),
	                         {.thresholdDb = [](std::size_t) { return -50.0; }, .holdMs = 0.0, .releaseMs = 20.0});
	for (std::size_t c = 0; c < 2; ++c) matches(reductionsOf(before[c], in, c), 0, m.reductions[c], 1e-3);
	metersMatch(player, m, 0.01);
	// The closing: once the burst's last frame (4799) has left the peak hold, at frame 5759, the gain falls; frame
	// closes + j is 90 (1 - e^(-(j + 1) / 960)), at least 89.9 from j + 1 = 960 ln 900 on, and zeros from there.
	const std::size_t closes = 4800 + 959;
	const auto n = static_cast<std::size_t>(std::ceil(960.0 * std::log(900.0) - 1.0));
	for (std::size_t c = 0; c < 2; ++c) {
		INFO("channel " << c);
		CHECK(before[c][closes + n - 1] != 0.0F);
		CHECK(std::abs(before[c][closes + n - 1]) <= factorOf(-89.9) * factorOf(-60.0) * 1.0001);
		for (std::size_t k = closes + n; k < before[c].size(); ++k) REQUIRE(before[c][k] == 0.0F);
	}
	for (const Player::Block& block : player.blocks())
		if (block.at >= closes + n) CHECK(*block.reduction == 90.0);

	// The range ramps to -30 over 20 ms: the closed gain rises to it at the attack, and back to -60 at the release.
	const std::uint64_t raised = player.at();
	h.live<gt::rangeRow>(-30.0);
	Frames after = player.play(9600, in);
	const std::uint64_t lowered = player.at();
	h.live<gt::rangeRow>(-60.0);
	append(after, player.play(24000, in));
	const auto range = [&](std::size_t frame) {
		if (frame < lowered) return frame - raised + 1 >= 960 ? -30.0 : -90.0 + 60.0 * (frame - raised + 1) / 960.0;
		return frame - lowered + 1 >= 960 ? -60.0 : -30.0 - 30.0 * (frame - lowered + 1) / 960.0;
	};
	const Modelled ramped =
		model(framesOf(in, 2, after[0].size(), raised),
	          {.thresholdDb = [](std::size_t) { return -50.0; }, .rangeDb = range, .holdMs = 0.0, .releaseMs = 20.0},
	          raised, {90.0, 90.0});
	for (std::size_t c = 0; c < 2; ++c) matches(reductionsOf(after[c], in, c, raised), 0, ramped.reductions[c], 1e-3);
	CHECK(reductionsOf(after[0], in, 0, raised)[lowered - raised - 1] == Approx(30.0).margin(1e-3));
	CHECK(reductionsOf(after[0], in, 0, raised).back() == Approx(60.0).margin(1e-3));
	CHECK(*player.blocks().back().reduction == Approx(60.0).margin(1e-3));
	CHECK_FALSE(*player.blocks().back().open);
}

TEST_CASE("A threshold that ramps opens it on the frame it passes the level", "[gate]") {
	// -50.01 dBFS against a threshold ramped from -40 to -60 over 960 frames: frame k of the ramp is
	// -40 - 20 (k + 1) / 960, below the level from k = 480.
	Harness h({.format = format});
	running(h, {{"channels", 1}, {"thresholdDb", -40.0}, {"rangeDb", -40.0}});
	Player player(h);
	const Signal in = dc(-50.01);
	Frames played = player.play(4800, in);
	const std::uint64_t moved = player.at();
	h.live<gt::thresholdRow>(-60.0);
	append(played, player.play(4800, in));
	const std::vector<double> reductions = reductionsOf(played[0], in, 0);
	for (std::size_t n = 0; n < moved + 480; ++n) REQUIRE(reductions[n] == Approx(40.0).margin(1e-3));
	CHECK(reductions[moved + 480] == Approx(40.0 * pole(1.0)).margin(1e-3));
	const Modelled m = model(framesOf(in, 1, 4800, moved),
	                         {.thresholdDb =
	                              [&](std::size_t frame) {
									  const double k = static_cast<double>(frame - moved);
									  return k + 1 >= 960 ? -60.0 : -40.0 - 20.0 * (k + 1) / 960.0;
								  },
	                          .rangeDb = [](std::size_t) { return -40.0; }},
	                         moved, {40.0});
	matches(reductions, moved, m.reductions[0], 1e-3);
}

TEST_CASE("A step of link moves each channel's gain at the attack and the release, one gate linked and its own "
          "without",
          "[gate]") {
	// Channel 1 at -20 dBFS (open), channel 2 at -70 (below the threshold of -50): linked both open, unlinked channel
	// 2 closes at the release after its hold, linked again it opens at the attack.
	const NodeSettings settings{{"channels", 2},   {"thresholdDb", -50.0}, {"rangeDb", -40.0},
	                            {"attackMs", 2.0}, {"holdMs", 10.0},       {"releaseMs", 40.0}};
	Harness h({.format = format});
	running(h, settings);
	const Signal in = [](std::size_t c, std::uint64_t) { return static_cast<float>(factorOf(c == 0 ? -20.0 : -70.0)); };
	Player player(h);
	Frames played = player.play(9600, in);
	const std::uint64_t off = player.at();
	h.live<gt::linkRow>(false);
	append(played, player.play(19200, in));
	const std::uint64_t on = player.at();
	h.live<gt::linkRow>(true);
	append(played, player.play(9600, in));
	const Rules linked{.thresholdDb = [](std::size_t) { return -50.0; },
	                   .rangeDb = [](std::size_t) { return -40.0; },
	                   .attackMs = 2.0,
	                   .holdMs = 10.0,
	                   .releaseMs = 40.0};
	Rules unlinked = linked;
	unlinked.link = false;
	const Modelled a = model(framesOf(in, 2, off), linked);
	const Modelled b =
		model(framesOf(in, 2, on - off, off), unlinked, off, {a.reductions[0].back(), a.reductions[1].back()});
	const Modelled c = model(framesOf(in, 2, 9600, on), linked, on, {b.reductions[0].back(), b.reductions[1].back()});
	for (std::size_t ch = 0; ch < 2; ++ch) {
		INFO("channel " << ch);
		const std::vector<double> reductions = reductionsOf(played[ch], in, ch);
		matches(reductions, 0, a.reductions[ch], 1e-3);
		matches(reductions, off, b.reductions[ch], 1e-3);
		matches(reductions, on, c.reductions[ch], 1e-3);
	}
	// Unlinked, channel 2's own gate, which its -70 dBFS never opened, is the one it follows: its gain falls toward
	// 40 dB at the release from the step's first frame; linked again it rises at the attack.
	const std::vector<double> quiet = reductionsOf(played[1], in, 1);
	CHECK(quiet[off - 1] < 1e-6);
	CHECK(quiet[off] == Approx(40.0 * (1.0 - pole(40.0))).margin(1e-6));
	CHECK(quiet[on - 1] > 39.9);
	CHECK(quiet[on] == Approx(quiet[on - 1] * pole(2.0)).margin(1e-6));
	CHECK(quiet.back() < 1e-6);
	// Channel 1 stays open, the input exactly, and the node's light is on throughout: channel 1's gate is open.
	for (std::size_t n = 9600; n < played[0].size(); ++n) REQUIRE(played[0][n] == in(0, n));
	for (const Player::Block& block : player.blocks()) CHECK(*block.open == true);
}

TEST_CASE("With key the level is read from the key bank, in played through at its gain", "[gate][key]") {
	// Threshold -40, the range -60: in is a loud sine, the key 1 at -20 dBFS from frame 4800 to 14400, key 2 silent.
	const NodeSettings settings{{"channels", 2}, {"key", true}, {"thresholdDb", -40.0}, {"rangeDb", -60.0}};
	for (const bool link : {true, false}) {
		INFO("link " << link);
		NodeSettings linked = settings;
		linked["link"] = link;
		Harness h({.format = format});
		running(h, linked);
		pathsAre(h, true);
		Player player(h);
		const Signal in = sine(440.0, -3.0);
		const Signal key = [](std::size_t c, std::uint64_t n) {
			return c == 0 && n >= 4800 && n < 14400 ? static_cast<float>(factorOf(-20.0)) : 0.0F;
		};
		const Frames played = player.play(48000, in, key);
		const Modelled m = model(framesOf(key, 2, 48000), {.thresholdDb = [](std::size_t) { return -40.0; },
		                                                   .rangeDb = [](std::size_t) { return -60.0; },
		                                                   .link = link});
		for (std::size_t c = 0; c < 2; ++c) matches(reductionsOf(played[c], in, c), 0, m.reductions[c], 1e-3);
		metersMatch(player, m, 0.01);
		// The key silent at first: in at -3 dBFS, far over the threshold, is held at the range.
		CHECK(reductionsOf(played[0], in, 0)[4000] == Approx(60.0).margin(1e-3));
		// Linked, key 1 opens both channels; unlinked, channel 2's own key is silent, so it stays at the range.
		const std::vector<double> second = reductionsOf(played[1], in, 1);
		if (link) CHECK(second[12000] < 1e-3);
		else
			for (const double r : second)
				if (!std::isnan(r)) REQUIRE(r == Approx(60.0).margin(1e-3));
	}
}

TEST_CASE("Key turned on and off while playing is a reshape in place, the level read from the new bank from the new "
          "code's first block, the peak hold carried",
          "[gate][key][reshape]") {
	// Threshold -40, the range -60, no hold, a 20 ms release: in at -20 dBFS opens it; the key is silent.
	const NodeSettings plain{
		{"channels", 2}, {"thresholdDb", -40.0}, {"rangeDb", -60.0}, {"holdMs", 0.0}, {"releaseMs", 20.0}};
	Harness h({.format = format});
	running(h, plain);
	const Signal in = sine(440.0, -20.0);
	Player player(h);
	Frames played = player.play(9600, in);
	const std::uint64_t on = player.at();
	NodeSettings keyed = plain;
	keyed["key"] = true;
	CHECK(h.change(keyed) == ear::NodeOutcome::reshape);
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2", "key.1", "key.2"});
	pathsAre(h, true);
	// The key's routes link 9600 frames later, at -30 dBFS: zeros until then, as an unlinked input reads.
	const std::uint64_t linked = on + 9600;
	const Signal key = [=](std::size_t, std::uint64_t n) {
		return n >= linked ? static_cast<float>(factorOf(-30.0)) : 0.0F;
	};
	append(played, player.play(19200, in, key));
	const std::uint64_t off = player.at();
	keyed["key"] = false;
	CHECK(h.change(keyed) == ear::NodeOutcome::reshape);
	CHECK(h->ports().inputs() == std::vector<ear::PortName>{"in.1", "in.2"});
	pathsAre(h, false);
	append(played, player.play(9600, in));
	CHECK(h.phase() == "running");
	CHECK(told(h, ear::NodePhase::reconfiguring));
	CHECK_FALSE(told(h, ear::NodePhase::stopping));
	// What each channel detected: in, then the key (zeros, then -30 dBFS), then in again, through one peak hold.
	const auto detected = [&](std::size_t c, std::uint64_t n) { return n >= on && n < off ? key(c, n) : in(c, n); };
	const Modelled m = model(framesOf(detected, 2, played[0].size()), {.thresholdDb = [](std::size_t) { return -40.0; },
	                                                                   .rangeDb = [](std::size_t) { return -60.0; },
	                                                                   .holdMs = 0.0,
	                                                                   .releaseMs = 20.0});
	for (std::size_t c = 0; c < 2; ++c) {
		INFO("channel " << c);
		const std::vector<double> reductions = reductionsOf(played[c], in, c);
		matches(reductions, 0, m.reductions[c], 1e-3);
		// Open on in; the silent key closes it once in's peaks over the close level have left the 20 ms hold; the key
		// opens it.
		CHECK(reductions[on - 1] < 1e-6);
		const auto closes = static_cast<std::uint64_t>(
			std::find(m.open[c].begin() + static_cast<std::ptrdiff_t>(on), m.open[c].end(), false) - m.open[c].begin());
		CHECK(closes > on);
		CHECK(closes < on + 960);
		CHECK(reductions[closes - 1] < 1e-6);
		CHECK(reductions[closes] == Approx(60.0 * (1.0 - pole(20.0))).margin(1e-3));
		CHECK(reductions[linked - 1] > 59.0);
		CHECK(reductions[off - 1] < 1e-6);
		CHECK(reductions.back() < 1e-6);
	}
}

TEST_CASE("Gate's channels go from 2 to 4 and back in place, the kept channels playing on sample for sample, never "
          "stopping",
          "[gate][reshape]") {
	const NodeSettings settings{
		{"channels", 2}, {"link", false}, {"thresholdDb", -30.0}, {"rangeDb", -60.0}, {"holdMs", 5.0}};
	const Signal in = [](std::size_t c, std::uint64_t n) {
		return noise(1.0)(c, n) * static_cast<float>((n / 2000 + c) % 2 == 0 ? 1.0 : factorOf(-50.0));
	};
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
	// A channel added starts closed at the range, its peak hold silent: its own frames from the reshape on, modelled
	// from rest.
	const Modelled added = model(framesOf(in, 4, 4800, 4800), {.thresholdDb = [](std::size_t) { return -30.0; },
	                                                           .rangeDb = [](std::size_t) { return -60.0; },
	                                                           .holdMs = 5.0,
	                                                           .link = false});
	for (std::size_t c = 2; c < 4; ++c) {
		INFO(c);
		matches(reductionsOf(reshaped[c], in, c, 4800), 0, added.reductions[c], 1e-3);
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

TEST_CASE("A change of every live key is a retune, with no hook, no restart and no swap", "[gate]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const std::size_t healths = h->healths().size();
	CHECK(h.change({{"thresholdDb", -30.0},
	                {"hysteresisDb", 6.0},
	                {"rangeDb", -20.0},
	                {"attackMs", 5.0},
	                {"holdMs", 100.0},
	                {"releaseMs", 20.0},
	                {"link", false}}) == ear::NodeOutcome::retune);
	h.process();
	CHECK(h->healths().size() == healths);
	CHECK(h.swaps() == 0);
}

TEST_CASE("A start after a stop plays from rest, as a new node does", "[gate]") {
	const NodeSettings settings{{"channels", 2}, {"thresholdDb", -30.0}, {"rangeDb", -40.0}, {"releaseMs", 2000.0}};
	Harness h({.format = format});
	running(h, settings);
	Player player(h);
	(void)player.play(4800, noise(1.0), silence(), 256);
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");
	for (std::size_t c = 0; c < 2; ++c) std::ranges::fill(h.input(gt::in, c), 0.0F);
	h.process();
	h.process();
	REQUIRE(h.lastFadeGain(gt::out) == 1.0F);
	(void)h.meter<gt::reduction>();
	(void)h.meter<gt::open>();

	Harness fresh({.format = format});
	running(fresh, settings);
	Player restarted(h);
	Player freshPlayer(fresh);
	CHECK(restarted.play(4800, noise(1.0), silence(), 256) == freshPlayer.play(4800, noise(1.0), silence(), 256));
}

TEST_CASE("Latency crosses it unchanged from in and key to out, and an impulse leaves on its own frame", "[gate]") {
	// A range of 0 dB: closed or open, the gain is exactly 1.
	Harness h({.format = format});
	running(h, {{"channels", 2}, {"key", true}, {"rangeDb", 0.0}});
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

TEST_CASE("Gate at 64 channels with key writes every output", "[gate]") {
	for (const bool link : {true, false}) {
		INFO("link " << link);
		Harness h({.format = format});
		running(h, {{"channels", 64}, {"key", true}, {"link", link}, {"thresholdDb", -30.0}, {"rangeDb", -40.0}});
		Player player(h);
		const Frames played = player.play(4800, noise(1.0), noise(0.5), 256);
		REQUIRE(played.size() == 64);
		for (std::size_t c = 0; c < 64; ++c) {
			INFO(c);
			CHECK(std::any_of(played[c].begin(), played[c].end(), [](float y) { return y != 0.0F; }));
			CHECK(std::all_of(played[c].begin(), played[c].end(), [](float y) { return std::isfinite(y); }));
		}
		CHECK(h.unwritten() == 0);
		CHECK(*player.blocks().back().open);
		CHECK(*player.blocks().front().reduction > 0.0);
	}
}
