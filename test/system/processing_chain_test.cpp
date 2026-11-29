// A chain of the processing types through the real out/ear (docs/node-types.md#eq, #crossover, #delay, #limiter):
// white noise through an eq, a crossover's low and high into a delay's two channels, then a linked limiter, into a
// file node, while a second file node records the crossover's outputs as they leave it. While it records, the eq is
// retuned by a node.set, the crossover's frequency moved by a gesture, the delay's ms.1 changed in place and the
// limiter's channels reshaped in place: none restarts (docs/architecture.md#changes-in-place, #reshapes). The WAV is
// judged under the ceiling on every frame and with no gap, and against the second WAV: its high channel over the
// crossover's is the limiter's gain, which never steps, and its low channel is that gain times the crossover's low,
// undelayed, then crossfaded, then delayed. The records come in order, and the limiter's `reduction` meter reads
// above 0 in `levels` while the noise is over the ceiling (docs/control-port.md#levels).
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ear_system.hpp"

namespace {

using namespace ear::test;

constexpr double ceilingDb = -6.0;
const double ceiling = std::pow(10.0, ceilingDb / 20.0);
constexpr std::size_t faded = 480;   // frames past the first sound before every node's 5 ms fade-in has ended
constexpr std::size_t delayed = 240; // ms.1 5 at 48 kHz

const std::string chain = "node white noise;\n"
						  "node eq room { channels 1; gainDb.1 6; }\n"
						  "node crossover xo { channels 1; freqHz 1000; }\n"
						  "node delay align { channels 2; ms.1 0; ms.2 0; }\n"
						  "node limiter guard { channels 2; ceilingDb -6; lookaheadMs 5; }\n"
						  "node file rec { path \"rec.wav\"; }\n"
						  "node file tap { path \"tap.wav\"; }\n"
						  "route noise:noise.mono room:in.1;\n"
						  "route room:out.1 xo:in.1;\n"
						  "route xo:low.1 align:in.1;\n"
						  "route xo:high.1 align:in.2;\n"
						  "route align:out.1 guard:in.1;\n"
						  "route align:out.2 guard:in.2;\n"
						  "route guard:out.1 rec:record.left;\n"
						  "route guard:out.2 rec:record.right;\n"
						  "route xo:low.1 tap:record.left;\n"
						  "route xo:high.1 tap:record.right;\n";

/// Until the WAV at `path` holds `frames` frames past the first one with sound on both channels. Every frame read is
/// counted in `followed`.
bool waitForSound(const std::filesystem::path& path, std::size_t frames, std::size_t& followed) {
	std::optional<std::size_t> sound;
	bool left = false;
	bool right = false;
	followed = 0;
	return waitForWav(
		path,
		[&](std::span<const float> fresh, std::size_t channels) {
			for (std::size_t at = 0; at + 1 < fresh.size(); at += channels) {
				++followed;
				if (sound) {
					++*sound;
					continue;
				}
				left = left || fresh[at] != 0.0F;
				right = right || fresh[at + 1] != 0.0F;
				if (left && right) sound = 0;
			}
			return sound.value_or(0) >= frames;
		},
		4 * deadline);
}

/// The lag k in [from, to] at which channel `channel` of `rec` over its frames [at, at + length) best matches the same
/// channel of `tap` at frame + k, by normalised correlation, and that correlation. The limiter's gain scales `rec`
/// slowly, so the peak stays where the delay puts it.
struct Lag {
	std::ptrdiff_t lag = 0;
	double correlation = -1.0;
};

Lag bestLag(const Wav& rec, const Wav& tap, int channel, std::size_t at, std::size_t length, std::ptrdiff_t from,
            std::ptrdiff_t to) {
	const auto recFrames = static_cast<std::ptrdiff_t>(rec.info.frames);
	const auto tapFrames = static_cast<std::ptrdiff_t>(tap.info.frames);
	const auto sample = [](const Wav& wav, std::ptrdiff_t frame, int c) {
		return static_cast<double>(wav.samples[static_cast<std::size_t>(frame) * 2 + static_cast<std::size_t>(c)]);
	};
	double recEnergy = 0.0;
	for (std::size_t i = 0; i < length; ++i) {
		const double x = sample(rec, static_cast<std::ptrdiff_t>(at + i), channel);
		recEnergy += x * x;
	}
	Lag best;
	for (std::ptrdiff_t k = from; k <= to; ++k) {
		const std::ptrdiff_t first = static_cast<std::ptrdiff_t>(at) + k;
		if (first < 0 || first + static_cast<std::ptrdiff_t>(length) > tapFrames) continue;
		if (static_cast<std::ptrdiff_t>(at + length) > recFrames) continue;
		double sum = 0.0;
		double tapEnergy = 0.0;
		for (std::size_t i = 0; i < length; ++i) {
			const double y = sample(tap, first + static_cast<std::ptrdiff_t>(i), channel);
			sum += sample(rec, static_cast<std::ptrdiff_t>(at + i), channel) * y;
			tapEnergy += y * y;
		}
		const double correlation = recEnergy > 0.0 && tapEnergy > 0.0 ? sum / std::sqrt(recEnergy * tapEnergy) : 0.0;
		if (correlation > best.correlation) best = {k, correlation};
	}
	return best;
}

bool isNodeState(const json& m, const std::string& name, const std::string& state) {
	return Rpc::matches(m, "node.state", {{"name", name}, {"state", state}});
}

/// A node.set of `settings` on `name`, a change in place: answered `applied`, `reconfiguring` with `keys`, then
/// `running`, and no `stopping` among the notifications since. The answer.
json changeInPlace(Rpc& rpc, const std::string& name, const json& settings, const std::string& applied,
                   const json& keys) {
	const std::size_t from = rpc.notifications.size();
	const json set = rpc.call("node.set", {{"name", name}, {"settings", settings}});
	INFO(set.dump());
	REQUIRE(set.contains("result"));
	CHECK(set["result"]["applied"] == applied);
	const json changing = rpc.waitFor([&](const json& m) { return isNodeState(m, name, "reconfiguring"); }, from);
	CHECK(changing["params"]["keys"] == keys);
	const json settled = rpc.waitFor(
		[&](const json& m) { return isNodeState(m, name, "running") || isNodeState(m, name, "failed"); }, from);
	REQUIRE(settled["params"]["state"] == "running");
	for (std::size_t at = from; at < rpc.notifications.size(); ++at)
		CHECK_FALSE(isNodeState(rpc.notifications[at], name, "stopping"));
	return set;
}

/// Until a `levels` snapshot after index `from` gives guard a reduction above 0: the noise over the ceiling, limited.
json waitForReduction(Rpc& rpc, std::size_t from) {
	return rpc.waitFor(
		[](const json& m) {
			if (m.value("method", "") != "levels") return false;
			const json& meters = m["params"]["meters"];
			return meters.contains("guard") && meters["guard"].contains("reduction") &&
		           meters["guard"]["reduction"].get<double>() > 0.0;
		},
		from);
}

} // namespace

TEST_CASE("Noise through eq, crossover, delay and limiter, retuned, a gesture, a delay and channels changed in place "
          "while it records, keeps the WAV continuous and under the ceiling, with a reduction in levels",
          "[system][processing]") {
	TempDirectory directory;
	writeGraphFile(directory, graphFileText(chain));
	Ear ear(directory, {linkedLine("xo:high.1", "tap:record.right")});
	ChildProcess& process = ear.process();
	for (const std::string node : {"noise", "room", "xo", "align", "guard", "rec", "tap"})
		REQUIRE(process.waitForLine("node " + node + " running", deadline));
	REQUIRE(process.waitForLine(linkedLine("guard:out.2", "rec:record.right"), deadline));
	const auto recPath = directory.recordings() / "rec.wav";
	const auto tapPath = directory.recordings() / "tap.wav";
	std::size_t followed = 0;
	REQUIRE(waitForSound(recPath, 24000, followed)); // half a second of the chain before the first edit

	Rpc rpc(ear.port());
	REQUIRE(rpc.call("graph.subscribe").contains("result"));
	REQUIRE(rpc.call("levels.subscribe").contains("result"));
	{
		// The noise is over the ceiling: the meter reads a reduction, and the limiter's outputs' peaks are under it.
		const json levels = waitForReduction(rpc, 0);
		INFO(levels.dump());
		const json& guard = levels["params"]["nodes"]["guard"];
		CHECK(levels["params"]["meters"]["guard"]["reduction"].get<double>() <= 40.0);
		CHECK(guard["out.1"][0].get<double>() <= 0.5012); // -6 dBFS, 0.50119, to 4 decimals
		CHECK(guard["out.2"][0].get<double>() <= 0.5012);
		CHECK(guard["in.2"][0].get<double>() > 0.5012); // and over it before
	}

	// A retune by node.set.
	const json retuned = rpc.call("node.set", {{"name", "room"}, {"settings", {{"gainDb.1", 12}}}});
	INFO(retuned.dump());
	REQUIRE(retuned.contains("result"));
	CHECK(retuned["result"]["applied"] == "retune");
	CHECK(retuned["result"]["retuned"] == json::array({"gainDb.1"}));
	REQUIRE(process.waitForLine("node room gainDb.1 6 -> 12", deadline));

	// A gesture on the crossover's frequency from a second client, its ticks moving the audio and its end committing:
	// the owner is never told its own ticks, so the first client watches them.
	std::string gesture;
	{
		Rpc hand(ear.port());
		const json begun = hand.call("gesture.begin", {{"name", "xo"}, {"key", "freqHz"}});
		INFO(begun.dump());
		REQUIRE(begun.contains("result"));
		CHECK(begun["result"]["value"] == 1000);
		gesture = begun["result"]["gesture"].get<std::string>();
		hand.notify("gesture.change", {{"gesture", gesture}, {"seq", 1}, {"value", 1400}});
		hand.notify("gesture.change", {{"gesture", gesture}, {"seq", 2}, {"value", 2000}});
		rpc.waitFor(
			[](const json& m) { return Rpc::matches(m, "gesture.changed", {{"phase", "change"}, {"value", 2000}}); });
		const json ended = hand.call("gesture.end", {{"gesture", gesture}, {"value", 2000}});
		INFO(ended.dump());
		REQUIRE(ended.contains("result"));
		CHECK(ended["result"]["value"] == 2000);
	} // a client that stops reading holds ear's stop (docs/control-port.md#traps)
	CHECK(rpc.waitFor([](const json& m) {
		return Rpc::matches(m, "gesture.changed", {{"phase", "end"}});
	})["params"]["value"] == 2000);
	REQUIRE(process.waitForLine("node xo freqHz 1000 -> 2000", deadline));

	// The delay's ms.1 changed in place, then the limiter's channels reshaped in place.
	changeInPlace(rpc, "align", {{"ms.1", 5}}, "reconfigure", json::array({"ms.1"}));
	const json reshaped = changeInPlace(rpc, "guard", {{"channels", 3}}, "reshape", json::array({"channels"}));
	CHECK(reshaped["result"]["inPlace"] == true);
	CHECK(reshaped["result"]["ports"] == json({{"added", {"in.3", "out.3"}}, {"removed", json::array()}}));
	{
		// Still limiting after both changes, and the new channel silent.
		const json levels = waitForReduction(rpc, rpc.notifications.size());
		INFO(levels.dump());
		const json& guard = levels["params"]["nodes"]["guard"];
		CHECK(guard["out.1"][0].get<double>() <= 0.5012);
		CHECK(guard["out.2"][0].get<double>() <= 0.5012);
		REQUIRE(guard.contains("out.3"));
		CHECK(guard["out.3"][0].get<double>() == 0.0);
	}
	const std::size_t heard = rpc.notifications.size();

	// A second more of the WAV after the last change: the frames judged end there.
	std::size_t more = 0;
	REQUIRE(waitForSound(recPath, followed + 48000, more));
	followed = more;
	REQUIRE(ear.stop(rpc) == 0);
	INFO("ear printed:\n" << process.output());

	// No node.state of a processing node but the two changes' before the stop.
	for (std::size_t at = 0; at < heard; ++at) {
		const json& m = rpc.notifications[at];
		if (m.value("method", "") != "node.state") continue;
		const std::string name = m["params"].value("name", "");
		const std::string state = m["params"].value("state", "");
		INFO(m.dump());
		CHECK((name == "align" || name == "guard"));
		CHECK((state == "reconfiguring" || state == "running"));
	}

	// The records in order: the retune's, the gesture's, each change in place's begin and end, and no node record of
	// the chain between its running and the stop's removal but those.
	const auto& records = process.records();
	const auto find = [&](auto from, const std::function<bool(const json&)>& wanted) {
		return std::find_if(from, records.end(), wanted);
	};
	const auto msgIs = [](std::string msg) { return [msg](const json& r) { return r.value("msg", "") == msg; }; };
	const auto msgStarts = [](std::string prefix) {
		return [prefix](const json& r) { return r.value("msg", "").starts_with(prefix); };
	};
	const auto gain = find(records.begin(), msgIs("node room gainDb.1 6 -> 12"));
	REQUIRE(gain != records.end());
	CHECK((*gain)["kind"] == "param");
	CHECK((*gain)["cause"] == "edit");
	const auto freq = find(gain + 1, msgIs("node xo freqHz 1000 -> 2000"));
	REQUIRE(freq != records.end());
	CHECK((*freq)["cause"] == "gesture");
	CHECK((*freq)["gesture"] == gesture);
	const auto delayBegan = find(freq + 1, msgIs("node align reconfiguring: ms.1"));
	REQUIRE(delayBegan != records.end());
	const auto delayEnded = find(delayBegan + 1, msgStarts("node align running after reconfiguring for "));
	REQUIRE(delayEnded != records.end());
	const auto reshapeBegan = find(delayEnded + 1, msgIs("node guard reconfiguring: channels"));
	REQUIRE(reshapeBegan != records.end());
	const auto reshapeEnded = find(reshapeBegan + 1, msgStarts("node guard running after reconfiguring for "));
	REQUIRE(reshapeEnded != records.end());
	for (const std::string node : {"noise", "room", "xo", "align", "guard", "rec", "tap"}) {
		const auto running = find(records.begin(), msgIs("node " + node + " running"));
		REQUIRE(running != records.end());
		for (auto at = running + 1; at != records.end(); ++at) {
			if (at->value("kind", "") != "node" || at->value("node", "") != node) continue;
			const std::string msg = at->value("msg", "");
			if (msg.starts_with("node " + node + " stopping: removing")) break; // ear's stop
			INFO(msg);
			CHECK((at == delayBegan || at == delayEnded || at == reshapeBegan || at == reshapeEnded));
		}
	}
	// ear.conf holds every change, written where each value is.
	const std::string file = readText(directory.graphFile());
	INFO(file);
	CHECK(file.find("node eq room { channels 1; gainDb.1 12; }") != std::string::npos);
	CHECK(file.find("node crossover xo { channels 1; freqHz 2000; }") != std::string::npos);
	CHECK(file.find("node delay align { channels 2; ms.1 5; ms.2 0; }") != std::string::npos);
	CHECK(file.find("node limiter guard { channels 3; ceilingDb -6; lookaheadMs 5; }") != std::string::npos);

	REQUIRE(headerFinished(recPath));
	REQUIRE(headerFinished(tapPath));
	const Wav rec = readWav(recPath);
	const Wav tap = readWav(tapPath);
	REQUIRE(rec.info.channels == 2);
	REQUIRE(rec.info.samplerate == 48000);
	REQUIRE(tap.info.channels == 2);
	// Under the ceiling on every frame of the WAV, its fades and the stop's included, but by a float's rounding.
	float peak = 0.0F;
	for (const float s : rec.samples) peak = std::max(peak, std::abs(s));
	INFO("the WAV's peak " << peak << " against the ceiling " << ceiling);
	CHECK(static_cast<double>(peak) <= ceiling * (1.0 + 1e-6));

	// The frames read before the stop was asked, past the first with sound on both channels and every node's 5 ms fade
	// in (each ended before the chain's first sound left the limiter's line: docs/architecture.md#fades).
	REQUIRE(static_cast<std::size_t>(rec.info.frames) >= followed);
	const std::size_t frames = followed;
	const auto at = [&](std::size_t frame, int channel) {
		return rec.samples[2 * frame + static_cast<std::size_t>(channel)];
	};
	std::size_t first = 0;
	while (first < frames && (at(first, 0) == 0.0F || at(first, 1) == 0.0F)) ++first;
	const std::size_t settled = first + faded;
	REQUIRE(settled + 48000 < frames);
	// The limiter is at work from the start: the ceiling met within half a dB.
	float earlyPeak = 0.0F;
	for (std::size_t frame = settled; frame < settled + 12000; ++frame)
		earlyPeak = std::max({earlyPeak, std::abs(at(frame, 0)), std::abs(at(frame, 1))});
	CHECK(static_cast<double>(earlyPeak) >= ceiling * std::pow(10.0, -0.5 / 20.0));
	// No gap: never two exact zeros in a row on either channel.
	for (int channel = 0; channel < 2; ++channel) {
		std::size_t gaps = 0;
		for (std::size_t frame = settled; frame < frames; ++frame)
			if (at(frame, channel) == 0.0F && at(frame - 1, channel) == 0.0F) ++gaps;
		INFO("channel " << channel);
		CHECK(gaps == 0);
	}

	// The audio against what left the crossover. The two files began at their own drives, so rec's frame n is tap's
	// frame n + k, k their offset less the limiter's lookahead; k is found from the high channel (whose delay never
	// changes) per chunk, as a cycle the driver cut short after one file node ran it but before the other did takes a
	// block out of one WAV (docs/engine.md#the-one-data-loop-and-invokes), and a chunk such a cut falls in is passed
	// over. Linked, one gain g goes to both channels, so rec's high over tap's is g, frame by frame.
	const auto tapAt = [&](std::ptrdiff_t frame, int channel) {
		if (frame < 0 || frame >= static_cast<std::ptrdiff_t>(tap.info.frames))
			return std::numeric_limits<float>::quiet_NaN();
		return tap.samples[2 * static_cast<std::size_t>(frame) + static_cast<std::size_t>(channel)];
	};
	const Lag found = bestLag(rec, tap, 1, settled, 1024, -48000, 48000);
	INFO("the high channel matched tap at lag " << found.lag << " by " << found.correlation);
	REQUIRE(found.correlation > 0.5);
	constexpr std::size_t chunk = 2048;
	std::ptrdiff_t lag = found.lag;
	std::size_t passedOver = 0;
	std::size_t gains = 0;
	std::size_t before = 0;     // left frames that are the low channel undelayed, times g
	std::size_t after = 0;      // left frames that are it 240 frames late, times g
	std::size_t outOfOrder = 0; // undelayed after a delayed one
	std::optional<std::size_t> lastBefore;
	std::optional<std::size_t> firstAfter;
	struct Mixed {
		std::size_t frame;
		double weight; // of the new tap
	};
	std::vector<Mixed> mixed;
	double steepest = 0.0; // the gain's largest step a frame
	double highest = 0.0;  // and its largest value
	for (std::size_t from = settled; from + chunk <= frames; from += chunk) {
		const Lag here = bestLag(rec, tap, 1, from, chunk, lag - 768, lag + 768);
		if (here.correlation < 0.9) {
			++passedOver;
			continue;
		}
		lag = here.lag;
		std::optional<std::pair<std::size_t, double>> last; // the last frame whose gain was read, and it
		for (std::size_t n = from; n < from + chunk; ++n) {
			const auto k = static_cast<std::ptrdiff_t>(n) + lag;
			const float high = tapAt(k, 1);
			if (!(std::abs(high) > 0.05F)) continue; // the ratio is too coarse to read near zero
			const double g = static_cast<double>(at(n, 1)) / static_cast<double>(high);
			++gains;
			highest = std::max(highest, g);
			REQUIRE(g > 0.0);
			if (last) steepest = std::max(steepest, std::abs(g - last->second) / static_cast<double>(n - last->first));
			last = {n, g};
			const double a = tapAt(k, 0);
			const double b = tapAt(k - static_cast<std::ptrdiff_t>(delayed), 0);
			const double left = at(n, 0);
			if (std::abs(a - b) < 0.05) continue; // the two taps too alike to tell apart
			// The new tap's weight in the left frame: 0 undelayed, 1 delayed, read to 1e-5 or so.
			const double weight = (left / g - a) / (b - a);
			if (std::abs(weight) <= 2e-4) {
				++before;
				lastBefore = n;
				if (firstAfter) ++outOfOrder;
			} else if (std::abs(weight - 1.0) <= 2e-4) {
				++after;
				if (!firstAfter) firstAfter = n;
			} else {
				mixed.push_back({n, weight});
			}
		}
	}
	INFO(passedOver << " chunks passed over, " << gains << " gains read, the steepest step " << steepest
	                << " a frame, the highest " << highest);
	CHECK(passedOver <= 4);
	REQUIRE(gains > 48000);
	// The gain never above 1, and never a step: a limiter's gain falls at most 1/(L + 1) a frame, L its 240 frames of
	// lookahead, and rises slower, through the retune, the gesture, the change of ms.1 and the reshape alike.
	CHECK(highest <= 1.0 + 1e-6);
	CHECK(steepest <= 1.0 / 241.0 + 1e-5);
	// Left: the low channel undelayed, then for 960 frames the tap crossfade, then 240 frames late, and nothing else.
	INFO(before << " frames undelayed, the last at " << lastBefore.value_or(0) << "; " << after
	            << " delayed, the first at " << firstAfter.value_or(0) << "; " << mixed.size() << " mixed");
	CHECK(before > 12000);
	CHECK(after > 12000);
	CHECK(outOfOrder == 0);
	REQUIRE(lastBefore);
	REQUIRE(firstAfter);
	// Every frame between is the fade's, its weight (i + 1)/960 on its frame i (docs/node-types.md#delay), the fade
	// placed by its first frame read; and the frames before it are undelayed and those after it delayed, but for the
	// few too quiet to read.
	REQUIRE(mixed.size() > 480);
	CHECK(mixed.size() <= 959);
	const double placed = static_cast<double>(mixed.front().frame) - (mixed.front().weight * 960.0 - 1.0);
	INFO("the fade's frame 0 at " << placed);
	for (const Mixed& m : mixed) {
		INFO("frame " << m.frame << " weight " << m.weight);
		CHECK(m.weight == Approx((static_cast<double>(m.frame) - placed + 1.0) / 960.0).margin(1e-3));
	}
	CHECK(static_cast<double>(*lastBefore) < placed);
	CHECK(static_cast<double>(*lastBefore) > placed - 50.0);
	CHECK(static_cast<double>(*firstAfter) >= placed + 958.5);
	CHECK(static_cast<double>(*firstAfter) < placed + 959.0 + 50.0);
}
