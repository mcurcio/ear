// The owner's end-to-end tests of the airplay node (docs/node-types.md#airplay): the real out/ear runs airplay nodes
// routed into file nodes; the scripted AirPlay 1 sender (test/support/airplay_sender.py,
// docs/testing.md#the-airplay-sender) finds a speaker by a multicast mDNS browse, as a phone does, and plays a tone to
// it, which the WAV must hold channel for channel at the level shairport-sync's volume curve gives the sender's volume
// over the node's volumeRangeDb. Removing the node must leave no process, no runtime file and no listing; two nodes of
// one speaker name are told apart by probing.
// The listing and the session are judged by the type's status fields and events
// (docs/node-types.md#airplays-status-and-events): on standard output's records, and the session on the control port as
// a client hears it.
// With airplay2 the tests run nqptp as an operator would (test/system/nqptp.hpp) and judge the listings, the identity
// across a restart and both ways nqptp's absence fails the node; AirPlay 2's sound is checked by hand
// (docs/testing.md#what-ci-does-not-prove). Every wait is for an event (a line ear prints, a notification, a line the
// sender prints, a file nqptp makes, ear's exit); a deadline only fails the test.
#include <sndfile.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "ear_system.hpp"
#include "nqptp.hpp"
#include "rtp_tone.hpp"

namespace {

using namespace ear::test;

constexpr std::uint32_t graphFrequency = 48000;
constexpr std::uint32_t senderFrequency = 44100; // AirPlay 1's
constexpr double amplitude = 0.5;
/// The sender's connect, a 5 s tone sent at its pace, and shairport-sync's session around it: only fails the test.
constexpr auto playDeadline = std::chrono::seconds(60);
/// A browse's first answer, and a goodbye's arrival: only fail the test.
constexpr auto browseDeadline = std::chrono::seconds(30);

/// airplay node "kitchen" (speaker name "Kitchen") routed channel for channel into file node "rec" (rec.wav).
void writeGraph(const TempDirectory& directory) {
	writeGraphFile(directory, graphFileText("node airplay kitchen { name \"Kitchen\"; }\n"
	                                        "node file rec { path \"rec.wav\"; }\n"
	                                        "route kitchen:out.1 rec:record.left;\n"
	                                        "route kitchen:out.2 rec:record.right;\n",
	                                        graphFrequency));
}

/// A 16-bit stereo WAV at AirPlay 1's rate: `left` Hz on channel 1, `right` Hz on channel 2, `seconds` long.
void writeTone(const std::filesystem::path& path, double left, double right, int seconds) {
	SF_INFO info{};
	info.samplerate = static_cast<int>(senderFrequency);
	info.channels = 2;
	info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
	SNDFILE* file = sf_open(path.c_str(), SFM_WRITE, &info);
	REQUIRE(file != nullptr);
	std::vector<float> frames;
	const std::size_t count = static_cast<std::size_t>(seconds) * senderFrequency;
	frames.reserve(count * 2);
	for (std::size_t i = 0; i < count; ++i) {
		const double t = static_cast<double>(i) / senderFrequency;
		frames.push_back(static_cast<float>(amplitude * std::sin(2 * std::numbers::pi * left * t)));
		frames.push_back(static_cast<float>(amplitude * std::sin(2 * std::numbers::pi * right * t)));
	}
	REQUIRE(sf_writef_float(file, frames.data(), static_cast<sf_count_t>(count)) == static_cast<sf_count_t>(count));
	REQUIRE(sf_close(file) == 0);
}

/// The scripted sender, run by the image's venv (EAR_AIRPLAY_SENDER_PYTHON) in isolated mode.
ChildProcess sender(const std::vector<std::string>& arguments) {
	std::vector<std::string> all{"-I", EAR_AIRPLAY_SENDER_SCRIPT};
	all.insert(all.end(), arguments.begin(), arguments.end());
	return ChildProcess(EAR_AIRPLAY_SENDER_PYTHON, all);
}

/// The sender's next event `event` (one JSON object a line), once it printed it.
std::optional<json> waitForEvent(ChildProcess& process, std::string_view event, std::chrono::milliseconds patience) {
	const auto line = process.waitForLineStartingWith(R"({"event": ")" + std::string(event) + "\"", patience);
	if (!line) return std::nullopt;
	return json::parse(*line);
}

/// Every process whose parent is `parent`, and every one named `name`, by /proc/<pid>/stat: "<pid> (<comm>) <state>
/// <ppid> ...", the comm read up to its last ')'.
std::vector<std::string> processesOf(pid_t parent, std::string_view name) {
	std::vector<std::string> found;
	for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
		const std::string pid = entry.path().filename().string();
		if (pid.find_first_not_of("0123456789") != std::string::npos) continue;
		std::ifstream stat(entry.path() / "stat");
		std::string text;
		if (!std::getline(stat, text)) continue; // it ended meanwhile
		const auto open = text.find('(');
		const auto close = text.rfind(')');
		if (open == std::string::npos || close == std::string::npos) continue;
		const std::string comm = text.substr(open + 1, close - open - 1);
		std::istringstream rest(text.substr(close + 2));
		std::string state;
		pid_t ppid = 0;
		rest >> state >> ppid;
		if (ppid == parent || comm == name) found.push_back(pid + " (" + comm + ") parent " + std::to_string(ppid));
	}
	return found;
}

/// Every file beneath `given`, the folder given as --runtime-dir, inside which ear makes its own runtime folder
/// (docs/architecture.md#boot-and-stop): a FIFO, feed or config a node left behind.
std::vector<std::string> runtimeFilesIn(const std::filesystem::path& given) {
	std::vector<std::string> found;
	for (const auto& entry : std::filesystem::recursive_directory_iterator(given))
		if (!entry.is_directory()) found.push_back(entry.path().string());
	return found;
}

/// Channel `channel` of a stereo WAV, frames [from, from + frames).
std::vector<float> channelOf(const Wav& wav, int channel, std::size_t from, std::size_t frames) {
	std::vector<float> samples;
	samples.reserve(frames);
	for (std::size_t frame = from; frame < from + frames; ++frame) samples.push_back(wav.samples[frame * 2 + channel]);
	return samples;
}

constexpr std::size_t tenth = graphFrequency / 10;
/// The tenths judged: three seconds of the five-second tone, from half a second after it is first heard, so neither
/// the session's start nor its end is inside.
constexpr std::size_t judgedTenths = 30;
/// The sender's volumes the tests play at, as a phone's slider (0 to 100): pyatv sends AirPlay's -30 to 0 dB
/// linearly, so 100 is 0 dB and 20 is -24 dB.
const std::string fullVolume = "100";
const std::string lowVolume = "20";
/// What shairport-sync attenuates the tone by (its vol2attn, the standard profile, at SHAIRPORT_SYNC_COMMIT): the
/// lowest of three lines over AirPlay's volume v from 0 to -30 and the range R in dB, -R/2 * v/-30,
/// -3R/4 * (v + 5)/-25 and -R * (v + 17)/-13. At 0 dB (fullVolume) every line is 0; at -24 dB (lowVolume) the second
/// is lowest: 0.57 R, -28.5 dB over the default 50 dB range and -17.1 dB over 30 dB.
constexpr double atFull = 1.0;
constexpr double atLowOver50 = 0.03758; // 10^(-28.5 / 20)
constexpr double atLowOver30 = 0.13964; // 10^(-17.1 / 20)
/// Each tenth's fitted tone must be within these of its expected level (the tone, sent at 0.5, attenuated as above),
/// and the other channel's frequency below a tenth of it: AirPlay 1 is lossless (ALAC), but shairport-sync keeps its
/// own sync by inserting and dropping frames, and the pipe module resamples 44.1 kHz to the graph's 48 kHz, so a band
/// and a separation are judged, not an exact amplitude. A tenth may lose half its fit to those (-6 dB); none gains
/// more than 2 dB. The band keeps each test's levels apart: the sender's volume ignored would leave the low tone 17 dB
/// or more above it, and shairport-sync's own 96.3 dB range in place of the node's would leave it 26 dB or more below.
constexpr double levelLowest = 0.5;
constexpr double levelHighest = 1.26;

/// The best fit of a tone within 1% of `hz` (steps of 0.025%): the pipe module steers its resampler by its ring's fill
/// (docs/engine.md#pipe-receivers), so a tenth's pitch wanders by up to a few tenths of a percent, which a fit at
/// exactly `hz` would read as a level lost (a 0.4% wander halves a 1.5 kHz tone's fit over a tenth). A level or a
/// leak is judged at the tone's own pitch, as module_converter_test.cpp's tone test judges it.
SineFit nearestFit(std::span<const float> window, double hz) {
	SineFit best{0.0, INFINITY};
	for (int step = -40; step <= 40; ++step) {
		const auto fit = fitSine(window, hz * (1.0 + step * 0.00025), graphFrequency);
		if (fit.amplitude > best.amplitude) best = fit;
	}
	return best;
}

void checkTone(const Wav& wav, int channel, std::size_t from, double wanted, double other, double level) {
	INFO("channel " << channel + 1 << ": " << wanted << " Hz at " << level << ", not " << other << " Hz, from frame "
	                << from);
	std::string profile;
	double weakest = 1.0;
	double strongest = 0.0;
	double strongestOther = 0.0;
	for (std::size_t i = 0; i < judgedTenths; ++i) {
		const std::vector<float> samples = channelOf(wav, channel, from + i * tenth, tenth);
		const std::span<const float> window(samples);
		const auto fit = nearestFit(window, wanted);
		const auto leak = nearestFit(window, other);
		profile += std::to_string(fit.amplitude) + "/" + std::to_string(leak.amplitude) + " ";
		weakest = std::min(weakest, fit.amplitude);
		strongest = std::max(strongest, fit.amplitude);
		strongestOther = std::max(strongestOther, leak.amplitude);
	}
	INFO("wanted/other amplitude per tenth: " << profile);
	CHECK(weakest > level * levelLowest);
	CHECK(strongest < level * levelHighest);
	CHECK(strongestOther < weakest / 10);
}

/// The recording at `path` holds `left` Hz on channel 1 and `right` Hz on channel 2 at the graph's rate, each at the
/// tone's amplitude times `attenuation`, judged over judgedTenths from half a second after its first sound.
void checkRecording(const std::filesystem::path& path, double left, double right, double attenuation) {
	INFO("recording " << path);
	const Wav wav = readWav(path);
	REQUIRE(wav.info.channels == 2);
	CHECK(wav.info.samplerate == static_cast<int>(graphFrequency));
	const auto frames = static_cast<std::size_t>(wav.info.frames);
	std::size_t first = frames;
	for (std::size_t frame = 0; frame < frames && first == frames; ++frame)
		if (std::abs(wav.samples[frame * 2]) > 0.005F || std::abs(wav.samples[frame * 2 + 1]) > 0.005F) first = frame;
	REQUIRE(first < frames);
	const std::size_t from = first + graphFrequency / 2;
	REQUIRE(from + judgedTenths * tenth <= frames);
	checkTone(wav, 0, from, left, right, amplitude * attenuation);
	checkTone(wav, 1, from, right, left, amplitude * attenuation);
}

/// A listing as the node's status says it: an instance field's value and its rtspPort.
struct Listed {
	std::string instance;
	int port = 0;
};

/// Node `node`'s status record of `field` that `to` a value other than `""`, at or after record `from`.
std::optional<json> instanceRecord(ChildProcess& process, const std::string& node, const std::string& field,
                                   std::size_t from = 0) {
	return process.waitForRecord(
		[&](const json& r) {
			return r.value("kind", "") == "status" && r.value("node", "") == node && r.value("field", "") == field &&
		           r["to"].is_string() && !r["to"].get<std::string>().empty();
		},
		deadline, from);
}

/// Node `node`'s rtspPort as its last status record of it says.
int rtspPortOf(const ChildProcess& process, const std::string& node) {
	int port = 0;
	for (const json& r : process.records())
		if (r.value("kind", "") == "status" && r.value("node", "") == node && r.value("field", "") == "rtspPort")
			port = r["to"].get<int>();
	return port;
}

/// Node `node`'s listing of `field` (raopInstance or airplayInstance), once ear printed it: rtspPort is written before
/// it, so it is in by then.
Listed listedBy(ChildProcess& process, const std::string& node, const std::string& field = "raopInstance",
                std::size_t from = 0) {
	const auto record = instanceRecord(process, node, field, from);
	INFO("ear printed:\n" << process.output());
	REQUIRE(record);
	const int port = rtspPortOf(process, node);
	CHECK(port > 0);
	return {(*record)["to"].get<std::string>(), port};
}

/// Node `node`'s `renamed` event records.
std::vector<json> renamesOf(const ChildProcess& process, const std::string& node) {
	std::vector<json> found;
	for (const json& r : process.records())
		if (r.value("kind", "") == "event" && r.value("node", "") == node && r.value("code", "") == "renamed")
			found.push_back(r);
	return found;
}

/// Is `message` node.statusChanged saying node `node`'s session is now `session`?
bool sessionIs(const json& message, const std::string& node, const std::string& session) {
	if (message.value("method", "") != "node.statusChanged") return false;
	const json& params = message["params"];
	return params.value("name", "") == node && params.contains("fields") && params["fields"].contains("session") &&
	       params["fields"]["session"] == session;
}

/// Node `name`'s node in a Graph.
json nodeIn(const json& graph, const std::string& name) {
	for (const json& node : graph["nodes"])
		if (node["name"] == name) return node;
	FAIL("no node " << name << " in " << graph.dump());
	return {};
}

/// The sender playing `wav` to the speaker `discovered` found, named `speaker`, at the sender's `volume`.
ChildProcess playTo(const std::filesystem::path& wav, const json& discovered, int port, const std::string& speaker,
                    const std::string& volume) {
	return sender({"--play", wav.string(), "--address", discovered["address"].get<std::string>(), "--port",
	               std::to_string(port), "--txt", discovered["txt"].dump(), "--speaker", speaker, "--volume", volume});
}

/// AirPlay 2's two listings of node `node`, its raopInstance and its airplayInstance, once ear printed both (at or
/// after record `from`).
std::vector<Listed> listingsBy(ChildProcess& process, const std::string& node, std::size_t from = 0) {
	return {listedBy(process, node, "raopInstance", from), listedBy(process, node, "airplayInstance", from)};
}

/// AirPlay 2's RAOP instance's device id, from the two listings: "<12 uppercase hex>@<speaker>", the other the speaker.
std::string raopPrefixOf(const std::vector<Listed>& listings, const std::string& speaker) {
	std::vector<std::string> instances;
	for (const Listed& one : listings) instances.push_back(one.instance);
	REQUIRE(instances.size() == 2);
	const auto raop = std::ranges::find_if(instances, [&](const std::string& i) { return i.ends_with("@" + speaker); });
	REQUIRE(raop != instances.end());
	CHECK(std::ranges::count(instances, speaker) == 1);
	const std::string prefix = raop->substr(0, raop->size() - speaker.size() - 1);
	CHECK(prefix.size() == 12);
	CHECK(std::ranges::all_of(prefix, [](char c) { return std::isdigit(c) || (c >= 'A' && c <= 'F'); }));
	return prefix;
}

/// The airplay node "kitchen" (speaker name "Kitchen") with airplay2, alone.
void writeAirplay2Graph(const TempDirectory& directory) {
	writeGraphFile(directory,
	               graphFileText("node airplay kitchen { name \"Kitchen\"; airplay2 true; }\n", graphFrequency));
}

/// nqptp's start, its control port's first answer and its stop: only fail the test.
constexpr auto nqptpDeadline = std::chrono::seconds(10);

} // namespace

TEST_CASE("An airplay node is found by an mDNS browse, plays an AirPlay 1 tone into a file node channel for channel "
          "at the sender's low volume over the default range, and leaves no process, runtime file or listing once "
          "removed",
          "[system][airplay]") {
	TempDirectory directory;
	const std::filesystem::path runtime = directory.path() / "runtime";
	std::filesystem::create_directories(runtime);
	writeTone(directory.path() / "tone.wav", 1000.0, 1500.0, 5);
	writeGraph(directory);
	Ear ear(directory, {"node kitchen running"}, {"--runtime-dir", runtime.string()});
	ChildProcess& process = ear.process();

	// Its listing, once probed: the instance shairport-sync named, `<device id>@Kitchen`, on the port ear picked for it.
	const Listed listed = listedBy(process, "kitchen");
	CHECK(listed.instance.ends_with("@Kitchen"));
	const int port = listed.port;
	CHECK(renamesOf(process, "kitchen").empty());

	// A client's view of it: the same fields in its snapshot, and AirPlay 1 lists no _airplay._tcp.
	Rpc rpc(ear.port());
	const json subscribed = rpc.call("graph.subscribe");
	REQUIRE(subscribed.contains("result"));
	const json fields = nodeIn(subscribed["result"], "kitchen")["status"];
	CHECK(fields["raopInstance"] == listed.instance);
	CHECK(fields["rtspPort"] == port);
	CHECK(fields["airplayInstance"] == "");
	CHECK(fields["session"] == "idle");

	// Found as a phone finds it: by multicast, on the port its status named.
	auto browser = sender({"--browse", "Kitchen"});
	const auto discovered = waitForEvent(browser, "discovered", browseDeadline);
	INFO("browser printed:\n" << browser.output());
	REQUIRE(discovered);
	CHECK((*discovered)["port"] == port);

	{
		auto player = playTo(directory.path() / "tone.wav", *discovered, port, "Kitchen", lowVolume);
		rpc.waitFor([](const json& m) { return sessionIs(m, "kitchen", "playing"); });
		const std::size_t played = rpc.notifications.size();
		const auto finished = waitForEvent(player, "finished", playDeadline);
		INFO("player printed:\n" << player.output());
		INFO("ear printed:\n" << process.output());
		REQUIRE(finished);
		rpc.waitFor([](const json& m) { return sessionIs(m, "kitchen", "idle"); }, played);
		CHECK(player.waitForExit(deadline) == 0);
		CHECK(nodeIn(rpc.call("graph.get")["result"], "kitchen")["status"]["session"] == "idle");
	}

	REQUIRE(rpc.call("node.remove", {{"name", "kitchen"}}).contains("result"));
	rpc.waitFor([](const json& m) { return Rpc::matches(m, "node.gone", {{"name", "kitchen"}}); });

	// Gone from the network (the advertiser's goodbye at the teardown), from the process table (shairport-sync reaped)
	// and from the runtime folder (its FIFO, feed and config removed).
	const auto removed = waitForEvent(browser, "removed", browseDeadline);
	INFO("browser printed:\n" << browser.output());
	CHECK(removed);
	CHECK(processesOf(process.pid(), "shairport-sync") == std::vector<std::string>{});
	CHECK(runtimeFilesIn(runtime) == std::vector<std::string>{});

	const auto status = ear.stop(rpc);
	INFO("ear printed:\n" << process.output());
	REQUIRE(status == 0);

	checkRecording(directory.recordings() / "rec.wav", 1000.0, 1500.0, atLowOver50);
}

TEST_CASE("Two airplay nodes of one speaker name are told apart by probing: one renamed, both found, both play at once "
          "into their own file nodes, one at the sender's full volume and one at its low volume over a 30 dB range",
          "[system][airplay]") {
	TempDirectory directory;
	const std::filesystem::path runtime = directory.path() / "runtime";
	std::filesystem::create_directories(runtime);
	writeTone(directory.path() / "kitchen.wav", 1000.0, 1500.0, 5);
	writeTone(directory.path() / "porch.wav", 700.0, 1100.0, 5);
	// AirPlay 1's instance is MD5(speaker name, MAC)@<speaker name>: the two nodes ask for the same one.
	writeGraphFile(directory, graphFileText("node airplay kitchen { name \"Kitchen\"; }\n"
	                                        "node airplay porch { name \"Kitchen\"; volumeRangeDb 30; }\n"
	                                        "node file rec1 { path \"rec1.wav\"; }\n"
	                                        "node file rec2 { path \"rec2.wav\"; }\n"
	                                        "route kitchen:out.1 rec1:record.left;\n"
	                                        "route kitchen:out.2 rec1:record.right;\n"
	                                        "route porch:out.1 rec2:record.left;\n"
	                                        "route porch:out.2 rec2:record.right;\n",
	                                        graphFrequency));
	Ear ear(directory, {"node kitchen running"}, {"--runtime-dir", runtime.string()});
	ChildProcess& process = ear.process();
	REQUIRE(process.waitForLine("node porch running", deadline));

	Rpc rpc(ear.port());
	REQUIRE(rpc.call("graph.subscribe").contains("result"));
	const Listed kitchen = listedBy(process, "kitchen");
	const Listed porch = listedBy(process, "porch");
	INFO("ear printed:\n" << process.output());
	CHECK(kitchen.port != porch.port);
	// A rename is raised before its instance field is written, so both are in by now: exactly one node's, of the
	// other's instance.
	const std::vector<json> kitchenRenames = renamesOf(process, "kitchen");
	const std::vector<json> porchRenames = renamesOf(process, "porch");
	REQUIRE(kitchenRenames.size() + porchRenames.size() == 1);
	const bool kitchenRenamed = !kitchenRenames.empty();
	const Listed& kept = kitchenRenamed ? porch : kitchen;
	const Listed& renamed = kitchenRenamed ? kitchen : porch;
	REQUIRE(kept.instance.ends_with("@Kitchen"));
	CHECK(renamed.instance == kept.instance + " (2)");
	const json& event = kitchenRenamed ? kitchenRenames[0] : porchRenames[0];
	CHECK(event["severity"] == "info");
	CHECK(event["args"] == json{{"service", "raop"}, {"asked", kept.instance}, {"published", renamed.instance}});
	CHECK(event["msg"] == "node " + std::string(kitchenRenamed ? "kitchen" : "porch") + " listed raop as " +
	                          renamed.instance + ", as another responder holds " + kept.instance);

	// Each found by its own name, on its own port.
	auto keptBrowser = sender({"--browse", "Kitchen"});
	auto renamedBrowser = sender({"--browse", "Kitchen (2)"});
	const auto keptFound = waitForEvent(keptBrowser, "discovered", browseDeadline);
	const auto renamedFound = waitForEvent(renamedBrowser, "discovered", browseDeadline);
	INFO("browsers printed:\n" << keptBrowser.output() << renamedBrowser.output());
	REQUIRE(keptFound);
	REQUIRE(renamedFound);
	CHECK((*keptFound)["instance"] == kept.instance + "._raop._tcp.local.");
	CHECK((*keptFound)["port"] == kept.port);
	CHECK((*renamedFound)["instance"] == renamed.instance + "._raop._tcp.local.");
	CHECK((*renamedFound)["port"] == renamed.port);

	// Both at once, a tone each: kitchen's to the kitchen node, porch's to the porch node.
	const json& kitchenFound = kitchenRenamed ? *renamedFound : *keptFound;
	const json& porchFound = kitchenRenamed ? *keptFound : *renamedFound;
	{
		const std::size_t before = rpc.notifications.size();
		auto toKitchen = playTo(directory.path() / "kitchen.wav", kitchenFound, kitchen.port, "Kitchen", fullVolume);
		auto toPorch = playTo(directory.path() / "porch.wav", porchFound, porch.port, "Kitchen", lowVolume);
		rpc.waitFor([](const json& m) { return sessionIs(m, "kitchen", "playing"); }, before);
		rpc.waitFor([](const json& m) { return sessionIs(m, "porch", "playing"); }, before);
		const auto kitchenFinished = waitForEvent(toKitchen, "finished", playDeadline);
		const auto porchFinished = waitForEvent(toPorch, "finished", playDeadline);
		INFO("players printed:\n" << toKitchen.output() << toPorch.output());
		INFO("ear printed:\n" << process.output());
		REQUIRE(kitchenFinished);
		REQUIRE(porchFinished);
		const auto playingAt = [&](const std::string& node) {
			std::size_t at = before;
			while (at < rpc.notifications.size() && !sessionIs(rpc.notifications[at], node, "playing")) ++at;
			return at;
		};
		rpc.waitFor([](const json& m) { return sessionIs(m, "kitchen", "idle"); }, playingAt("kitchen"));
		rpc.waitFor([](const json& m) { return sessionIs(m, "porch", "idle"); }, playingAt("porch"));
		CHECK(toKitchen.waitForExit(deadline) == 0);
		CHECK(toPorch.waitForExit(deadline) == 0);
	}
	keptBrowser.signal(SIGTERM);
	renamedBrowser.signal(SIGTERM);
	CHECK(keptBrowser.waitForExit(deadline) == 0);
	CHECK(renamedBrowser.waitForExit(deadline) == 0);

	const auto status = ear.stop(rpc);
	INFO("ear printed:\n" << process.output());
	REQUIRE(status == 0);
	checkRecording(directory.recordings() / "rec1.wav", 1000.0, 1500.0, atFull);
	checkRecording(directory.recordings() / "rec2.wav", 700.0, 1100.0, atLowOver30);
}

TEST_CASE("With airplay2 and nqptp running, an airplay node lists _raop._tcp and _airplay._tcp under one device id, "
          "kept across a restart, and leaves no process or runtime file once removed",
          "[system][airplay][nqptp]") {
	Nqptp nqptp(nqptpDeadline);
	TempDirectory directory;
	const std::filesystem::path runtime = directory.path() / "runtime";
	std::filesystem::create_directories(runtime);
	writeAirplay2Graph(directory);
	std::string prefix;
	{
		Ear ear(directory, {"node kitchen running"}, {"--runtime-dir", runtime.string()});
		ChildProcess& process = ear.process();
		const std::vector<Listed> listings = listingsBy(process, "kitchen");
		prefix = raopPrefixOf(listings, "Kitchen");
		CHECK(sharedMemoryExists("/ear-kitchen"));

		// Found as AirPlay 2 senders find it: _airplay._tcp, its TXT deviceid the RAOP instance's prefix.
		auto browser = sender({"--browse", "Kitchen", "--service", "airplay"});
		const auto discovered = waitForEvent(browser, "discovered", browseDeadline);
		INFO("browser printed:\n" << browser.output());
		REQUIRE(discovered);
		CHECK((*discovered)["instance"] == "Kitchen._airplay._tcp.local.");
		std::string deviceid = (*discovered)["txt"].value("deviceid", "");
		std::erase(deviceid, ':');
		std::ranges::transform(deviceid, deviceid.begin(), [](unsigned char c) { return std::toupper(c); });
		CHECK(deviceid == prefix);
		browser.signal(SIGTERM);
		CHECK(browser.waitForExit(deadline) == 0);

		const auto status = ear.stop();
		INFO("ear printed:\n" << process.output());
		REQUIRE(status == 0);
	}

	// The same host and node: the same device id, so a sender knows the speaker again.
	Ear ear(directory, {"node kitchen running"}, {"--runtime-dir", runtime.string()});
	ChildProcess& process = ear.process();
	CHECK(raopPrefixOf(listingsBy(process, "kitchen"), "Kitchen") == prefix);

	Rpc rpc(ear.port());
	REQUIRE(rpc.call("graph.subscribe").contains("result"));
	REQUIRE(rpc.call("node.remove", {{"name", "kitchen"}}).contains("result"));
	rpc.waitFor([](const json& m) { return Rpc::matches(m, "node.gone", {{"name", "kitchen"}}); });
	CHECK(processesOf(process.pid(), "shairport-sync") == std::vector<std::string>{});
	CHECK(runtimeFilesIn(runtime) == std::vector<std::string>{});

	const auto status = ear.stop(rpc);
	INFO("ear printed:\n" << process.output());
	REQUIRE(status == 0);
}

TEST_CASE("An airplay node whose shairport-sync is killed after it ran fails lost and tries again by itself a second "
          "later, running again with a new shairport-sync",
          "[system][airplay][recovery]") {
	TempDirectory directory;
	writeGraph(directory);
	Ear ear(directory, {"node kitchen running"});
	ChildProcess& process = ear.process();
	// The program is ear's child: setpriv, which executes shairport-sync in its place (docs/writing-a-node-type.md#programs),
	// so either name is the one process.
	const auto programOf = [&] {
		std::vector<pid_t> found;
		const std::string parent = ") parent " + std::to_string(process.pid());
		for (const std::string& entry : processesOf(process.pid(), "shairport-sync"))
			if (entry.ends_with("(shairport-sync" + parent) || entry.ends_with("(setpriv" + parent))
				found.push_back(static_cast<pid_t>(std::stol(entry)));
		return found;
	};
	const std::vector<pid_t> before = programOf();
	INFO("ear (" << process.pid() << ") printed:\n" << process.output());
	REQUIRE(before.size() == 1);
	const std::optional<pid_t> first = before.front();
	const std::size_t from = process.records().size();
	::kill(*first, SIGKILL);
	const auto lost = process.waitForLineStartingWith("node kitchen failed lost: ", deadline);
	INFO("ear printed:\n" << process.output());
	REQUIRE(lost);
	CHECK(lost->find("shairport-sync was killed by signal 9") != std::string::npos);
	// It had run, so the cause is likely passing: the shortest wait (docs/architecture.md#recovery).
	CHECK(process.waitForLineStartingWith("node kitchen recovering in 1s (attempt 1): ", deadline));
	CHECK(process.waitForLine("node kitchen starting: recovery attempt 1", deadline));
	const auto running = process.waitForRecord(
		[](const json& r) { return r.value("msg", "") == "node kitchen running"; }, deadline, from);
	INFO("ear printed:\n" << process.output());
	REQUIRE(running);
	const std::vector<pid_t> now = programOf();
	REQUIRE(now.size() == 1);
	CHECK(now.front() != *first);
	REQUIRE(ear.stop() == 0);
}

TEST_CASE("With airplay2 and no nqptp, an airplay node fails start-failed in shairport-sync's own words",
          "[system][airplay][nqptp]") {
	TempDirectory directory;
	writeAirplay2Graph(directory);
	Ear ear(directory, {"node kitchen failed ", true});
	const auto failed = ear.process().lineStartingWith("node kitchen failed ");
	INFO("ear printed:\n" << ear.process().output());
	REQUIRE(failed);
	const std::string start = "node kitchen failed start-failed: shairport-sync exited with status ";
	CHECK(failed->starts_with(start));
	const auto colon = failed->find(": ", start.size());
	REQUIRE(colon != std::string::npos);
	CHECK(failed->find("The NQPTP service can not be found", colon) != std::string::npos);
	CHECK(processesOf(ear.process().pid(), "shairport-sync") == std::vector<std::string>{});
	REQUIRE(ear.stop() == 0);
}

TEST_CASE(
	"With airplay2, nqptp stopping removes the node's channel, and ear ends shairport-sync and fails the node "
	"lost in the removal's words, then its own retry fails without nqptp and node.restart brings it back once it runs",
	"[system][airplay][nqptp]") {
	Nqptp nqptp(nqptpDeadline);
	TempDirectory directory;
	writeAirplay2Graph(directory);
	Ear ear(directory, {"node kitchen running"});
	ChildProcess& process = ear.process();
	REQUIRE(sharedMemoryExists("/ear-kitchen"));

	CHECK(nqptp.stop(nqptpDeadline) == 0);
	const bool lost = process.waitForLine(
		"node kitchen failed lost: shairport-sync was ended: shared memory /ear-kitchen, which it needs, was removed",
		deadline);
	INFO("ear printed:\n" << process.output());
	CHECK(lost);
	CHECK(processesOf(process.pid(), "shairport-sync") == std::vector<std::string>{});

	// It had run, so it tries again by itself after 1 s; without nqptp that attempt fails before it rests, so it then
	// waits 60 s (docs/architecture.md#recovery). Once it waits, nothing of it runs until asked or that minute ends.
	REQUIRE(process.waitForLineStartingWith("node kitchen recovering in 1s (attempt 1): ", deadline));
	const auto waiting = process.waitForLineStartingWith("node kitchen recovering in 60s (attempt 2): ", deadline);
	INFO("ear printed:\n" << process.output());
	REQUIRE(waiting);
	CHECK(processesOf(process.pid(), "shairport-sync") == std::vector<std::string>{});

	// The operator's quicker way back (docs/node-types.md#airplay-2-and-nqptp): nqptp started again, then
	// node.restart, which skips the wait.
	Nqptp again(nqptpDeadline);
	const std::size_t from = process.records().size();
	Rpc rpc(ear.port());
	REQUIRE(rpc.call("node.restart", {{"name", "kitchen"}}).contains("result"));
	const auto running = process.waitForRecord(
		[](const json& r) { return r.value("msg", "") == "node kitchen running"; }, deadline, from);
	INFO("ear printed:\n" << process.output());
	REQUIRE(running);
	// The restart reset its status, so both instance fields are written anew.
	CHECK(raopPrefixOf(listingsBy(process, "kitchen", from), "Kitchen").size() == 12);
	CHECK(sharedMemoryExists("/ear-kitchen"));
	REQUIRE(ear.stop(rpc) == 0);
}
