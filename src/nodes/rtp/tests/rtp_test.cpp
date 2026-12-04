// The "rtp" node type through its type harness, by the banks its spec declares (rtp_spec.hpp), whose fakes record the
// receiver it asks for (docs/node-types.md#rtp;
// docs/writing-a-node-type.md#testing-a-type: its class, over a real NodeHost). The engine side of a receiver
// (RtpReceivers) is tested in src/pipewire/tests/rtp_receiver_test.cpp.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/nodes/rtp.hpp"
#include "ear/testing/type_harness.hpp"
#include "rtp_spec.hpp"

namespace {

namespace rtp = ear::nodes::rtp;
using Harness = ear::testing::TypeHarness<rtp::spec, rtp::Rtp>;

using Names = std::vector<ear::PortName>;
using ear::NodeSettings;

const ear::NodeType& rtpType() {
	static const auto type = ear::nodes::makeRtpNodeType();
	return *type;
}

/// Valid settings: every key, then `change` applied (a null value removes the key).
NodeSettings settingsWith(const NodeSettings& change = NodeSettings::object()) {
	NodeSettings settings = {{"address", "239.69.0.1"}, {"port", 5004},  {"format", "L24"},
	                         {"channels", 2},           {"rate", 48000}, {"latencyMs", 100}};
	for (const auto& [key, value] : change.items()) {
		if (value.is_null()) {
			settings.erase(key);
		} else {
			settings[key] = value;
		}
	}
	return settings;
}

/// A harness on a node named "fpp" at `graphRate`, whose settings parsed.
Harness parseOk(const NodeSettings& settings, std::uint32_t graphRate = 48000) {
	Harness harness({.format = {*ear::SampleRate::of(graphRate), 256}, .node = "fpp"});
	const auto refused = harness.parse(settings);
	INFO(settings.dump());
	if (refused) FAIL("refused: " << *refused);
	return harness;
}

/// The node added and its block ready: its receiver made.
Harness addedOk(const NodeSettings& settings, std::uint32_t graphRate = 48000) {
	auto harness = parseOk(settings, graphRate);
	harness.add();
	harness.blockReady();
	return harness;
}

ear::RtpReceiverShape startOk(const NodeSettings& settings, std::uint32_t graphRate = 48000) {
	auto harness = addedOk(settings, graphRate);
	REQUIRE(harness->companions().size() == 1);
	REQUIRE(harness.companion(rtp::fromRtp).name == "fpp.rtp");
	REQUIRE(harness.companion(rtp::fromRtp).kind == ear::CompanionKind::rtpReceiver);
	return std::get<ear::RtpReceiverShape>(harness.companion(rtp::fromRtp).shape);
}

} // namespace

TEST_CASE("Rtp accepts a full settings object, and its ports are stream.i out and the inside bank from_rtp", "[rtp]") {
	CHECK(rtpType().name() == "rtp");
	auto config = parseOk(settingsWith({{"channels", 3}}));
	const ear::Ports& ports = config->ports();
	CHECK(ports.inputs().empty());
	CHECK(ports.outputs() == Names{"stream.1", "stream.2", "stream.3"});
	CHECK(ports.insideInputs() == Names{"from_rtp.1", "from_rtp.2", "from_rtp.3"});
	CHECK(ports.insideOutputs().empty());
	CHECK(ports.bank(rtp::fromRtp.name).reach == ear::PortBank::Reach::inside);

	auto wide = parseOk(settingsWith({{"channels", 64}, {"address", "0.0.0.0"}}));
	CHECK(wide->ports().outputs().size() == 64);
	CHECK(wide->ports().insideInputs().back() == "from_rtp.64");
}

TEST_CASE("Rtp's configure asks for exactly one receiver with its settings, joined to its inside bank", "[rtp]") {
	const auto shape = startOk(settingsWith({{"port", 6000}, {"rate", 96000}, {"latencyMs", 250}}));
	CHECK(shape.address == *ear::RtpAddress::parse("239.69.0.1"));
	CHECK(shape.port == 6000);
	CHECK(shape.encoding == ear::RtpEncoding::l24);
	CHECK(shape.rate.hz() == 96000);
	CHECK(shape.latencyMs == 250);

	SECTION("an absent rate is the graph frequency, taken at configure") {
		const auto defaulted = startOk(settingsWith({{"rate", nullptr}}), 44100);
		CHECK(defaulted.rate.hz() == 44100);
	}
	SECTION("an absent latencyMs is 100") { CHECK(startOk(settingsWith({{"latencyMs", nullptr}})).latencyMs == 100); }
}

TEST_CASE("Rtp's receive buffer is latency beyond its from_rtp bank, in frames of the graph, carried to stream by "
          "the pass-through",
          "[rtp][latency]") {
	auto harness = addedOk(settingsWith({{"latencyMs", 250}, {"rate", 96000}}), 44100);
	CHECK(harness->latencyPlan().beyond.empty()); // carried with the drive, not before
	harness.ready(rtp::fromRtp);
	CHECK(harness.phase() == "running");
	CHECK(harness->latencyPlan().onPair.empty()); // the type declares nothing
	CHECK(harness->latencyPlan().onBank.empty());
	const auto& beyond = harness->latencyPlan().beyond;
	REQUIRE(beyond.size() == 1);
	CHECK(beyond[0].first == rtp::fromRtp.name);
	CHECK(beyond[0].second == ear::Delay{{11025, 11025}}); // 250 ms at the graph's 44100 Hz
	REQUIRE(harness->latencyPlan().pairs.size() == 1);
	CHECK(harness->latencyPlan().pairs[0] == ear::BankPair{"from_rtp", "stream"});
}

TEST_CASE("Rtp maps L24 to l24 and L16 to l16", "[rtp]") {
	CHECK(startOk(settingsWith({{"format", "L24"}})).encoding == ear::RtpEncoding::l24);
	CHECK(startOk(settingsWith({{"format", "L16"}})).encoding == ear::RtpEncoding::l16);
}

TEST_CASE("Rtp refuses each setting outside its grammar with exactly its detail", "[rtp]") {
	const std::string notObject = R"(settings: must be an object with "address", "port", "format" and "channels")";
	const std::string badAddress =
		R"(address: must be "0.0.0.0" or an IPv4 multicast group (224.0.0.0-239.255.255.255), as a dotted quad)";
	const std::string badPort = "port: must be a whole number, 1-65535";
	const std::string badFormat = R"(format: must be "L16" or "L24")";
	const std::string badChannels = "channels: must be a whole number, 1-64";
	const std::string badRate = "rate: must be a rate from 8khz to 192khz (on the control port, a whole number of Hz)";
	const std::string badLatency = "latencyMs: must be a whole number of milliseconds, 1-1000";

	const std::vector<std::pair<NodeSettings, std::string>> cases{
		{NodeSettings{}, notObject},
		{NodeSettings(3), notObject},
		{NodeSettings::array({1}), notObject},
		{settingsWith({{"device", "x"}}), "unknown key device"},
		{settingsWith({{"address", nullptr}}), "address: missing"},
		{settingsWith({{"address", "192.168.1.10"}}), badAddress},
		{settingsWith({{"address", "fpp.local"}}), badAddress},
		{settingsWith({{"address", 239}}), badAddress},
		{settingsWith({{"port", nullptr}}), "port: missing"},
		{settingsWith({{"port", 0}}), badPort},
		{settingsWith({{"port", 65536}}), badPort},
		{settingsWith({{"port", "5004"}}), badPort},
		{settingsWith({{"port", 5004.5}}), badPort},
		{settingsWith({{"format", nullptr}}), "format: missing"},
		{settingsWith({{"format", "l24"}}), badFormat},
		{settingsWith({{"format", "S24BE"}}), badFormat},
		{settingsWith({{"format", 24}}), badFormat},
		{settingsWith({{"channels", nullptr}}), "channels: missing"},
		{settingsWith({{"channels", 0}}), badChannels},
		{settingsWith({{"channels", 65}}), badChannels},
		{settingsWith({{"channels", "2"}}), badChannels},
		{settingsWith({{"rate", 7999}}), badRate},
		{settingsWith({{"rate", 192001}}), badRate},
		{settingsWith({{"rate", 48000.5}}), badRate},
		{settingsWith({{"rate", "48khz"}}), badRate}, // ear.conf's form; the wire's is a number of Hz
		{settingsWith({{"latencyMs", 0}}), badLatency},
		{settingsWith({{"latencyMs", 1001}}), badLatency},
		{settingsWith({{"latencyMs", true}}), badLatency},
	};
	const ear::NodeType* type = &rtpType();
	for (const auto& [settings, detail] : cases) {
		INFO(settings.dump());
		const auto config = type->parse("fpp", settings);
		REQUIRE_FALSE(config.has_value());
		CHECK(config.error().node == "fpp");
		CHECK(config.error().detail == detail);
	}

	// The ends of every range are accepted.
	for (const auto& edge :
	     {settingsWith({{"port", 1}, {"channels", 1}, {"rate", 8000}, {"latencyMs", 1}}),
	      settingsWith({{"port", 65535}, {"channels", 64}, {"rate", 192000}, {"latencyMs", 1000}})}) {
		INFO(edge.dump());
		CHECK(type->parse("fpp", edge).has_value());
	}

	// Checks run in the table's order: the first failure is the one told.
	CHECK(type->parse("fpp", settingsWith({{"address", "1.2.3.4"}, {"port", 0}, {"other", 1}})).error().detail ==
	      "unknown key other");
	CHECK(type->parse("fpp", settingsWith({{"address", "1.2.3.4"}, {"port", 0}})).error().detail == badAddress);
	CHECK(type->parse("fpp", settingsWith({{"port", 0}, {"format", "x"}})).error().detail == badPort);
	CHECK(type->parse("fpp", settingsWith({{"format", "x"}, {"channels", 0}})).error().detail == badFormat);
	CHECK(type->parse("fpp", settingsWith({{"channels", 0}, {"rate", 1}})).error().detail == badChannels);
	CHECK(type->parse("fpp", settingsWith({{"rate", 1}, {"latencyMs", 0}})).error().detail == badRate);
}

TEST_CASE("Rtp writes no audio code: the framework's pass-through carries from_rtp.i to stream.i sample for sample",
          "[rtp]") {
	for (const std::uint32_t channels : {1U, 3U}) {
		INFO(channels << " channels");
		constexpr std::uint32_t frames = 200;
		auto harness = addedOk(settingsWith({{"channels", channels}}));
		CHECK(harness.phase() == "configuring");
		harness.ready(rtp::fromRtp);
		CHECK(harness.phase() == "running");
		harness.process(); // past the drive's 5 ms fade-in

		// Each from_rtp.i its own ramp; stream.i must carry it.
		const auto ramp = [](std::uint32_t c, std::uint32_t f) {
			return static_cast<float>(c + 1) + static_cast<float>(f) / 1000.0F;
		};
		for (std::uint32_t c = 0; c < channels; ++c) {
			const std::span<float> buffer = harness.input(rtp::fromRtp, c);
			for (std::uint32_t f = 0; f < buffer.size(); ++f) buffer[f] = ramp(c, f);
		}
		harness.process(frames);
		CHECK(harness->unwritten() == 0);

		for (std::uint32_t c = 0; c < channels; ++c) {
			INFO("from_rtp." << c + 1 << " -> stream." << c + 1);
			const std::span<const float> out = harness.output(rtp::stream, c);
			for (std::uint32_t f = 0; f < frames; ++f) CHECK(out[f] == ramp(c, f));
		}
	}
}

// docs/engine.md#readiness-deadlines, on the harness's clock.
TEST_CASE("Rtp: a receiver that never runs fails the node engine-refused after 5 s, naming its UDP port",
          "[rtp][deadline]") {
	auto harness = addedOk(settingsWith({{"port", 6000}}));
	harness->advance(std::chrono::milliseconds(4'999));
	CHECK(harness.phase() == "configuring");
	harness->advance(std::chrono::milliseconds(1));
	// It failed, and waits to try again by itself, its reason kept (docs/architecture.md#recovery).
	CHECK(harness.phase() == "recovering");
	REQUIRE(harness.health().reason);
	CHECK(harness.health().reason->code == ear::FailureReason::Code::engineRefused);
	CHECK(harness.health().reason->detail == "the RTP receiver never ran (UDP port 6000 held?)");
	CHECK(harness.companion(rtp::fromRtp).destroyed);
}

TEST_CASE("Rtp: a receiver ready within 5 s keeps the node running past its deadline", "[rtp][deadline]") {
	auto harness = addedOk(settingsWith());
	harness->advance(std::chrono::milliseconds(4'999));
	harness.ready(rtp::fromRtp);
	CHECK(harness.phase() == "running");
	harness->advance(std::chrono::milliseconds(60'000));
	CHECK(harness.phase() == "running");
}

namespace {
/// Running with `settings`, its receiver ready.
Harness runningOk(const NodeSettings& settings, ear::testing::HarnessOptions options = {}) {
	options.node = "fpp";
	Harness harness(std::move(options));
	REQUIRE_FALSE(harness.parse(settings));
	harness.add();
	harness.blockReady();
	harness.ready(rtp::fromRtp);
	REQUIRE(harness.phase() == "running");
	return harness;
}

bool toldReconfiguring(Harness& harness) {
	return std::ranges::any_of(harness->healths(),
	                           [](const ear::NodeHealth& one) { return one.phase == ear::NodePhase::reconfiguring; });
}
bool toldStopping(Harness& harness) {
	return std::ranges::any_of(harness->healths(),
	                           [](const ear::NodeHealth& one) { return one.phase == ear::NodePhase::stopping; });
}
} // namespace

TEST_CASE("Rtp: receiving is what its receiver tells, a status the framework copies, never its health",
          "[rtp][status]") {
	auto harness = runningOk(settingsWith());
	harness.drain();
	CHECK(harness.status<rtp::receiving>() == ear::StatusValue(false)); // nothing told yet: its initial value
	harness->told("from_rtp", ear::CompanionFact::receiving, true);
	harness.drain();
	CHECK(harness.status<rtp::receiving>() == ear::StatusValue(true));
	harness->told("from_rtp", ear::CompanionFact::receiving, false);
	harness.drain();
	CHECK(harness.status<rtp::receiving>() == ear::StatusValue(false));
	// No sender is not a failure: the node runs on, silent.
	CHECK(harness.phase() == "running");
	// A restart makes a new receiver and puts the field back to its initial value until that one tells.
	harness->told("from_rtp", ear::CompanionFact::receiving, true);
	harness.drain();
	REQUIRE(harness.restart().has_value());
	harness.ready(rtp::fromRtp);
	harness.drain();
	CHECK(harness.phase() == "running");
	CHECK(harness.status<rtp::receiving>() == ear::StatusValue(false));
}

TEST_CASE("Rtp: receiving follows the receiver that holds the bank, never a dropped replacement's word",
          "[rtp][status][reconfigure]") {
	auto harness = runningOk(settingsWith());
	harness->told("from_rtp", ear::CompanionFact::receiving, false); // no sender on the old port
	harness.drain();
	REQUIRE(harness.status<rtp::receiving>() == ear::StatusValue(false));
	REQUIRE(harness.change(settingsWith({{"port", 5006}})) == ear::NodeOutcome::reconfigure);
	REQUIRE(harness.phase() == "reconfiguring");
	// The replacement holds the bank from its making: it told nothing yet, so the field is its initial value.
	harness.drain();
	CHECK(harness.status<rtp::receiving>() == ear::StatusValue(false));
	harness->told("from_rtp", ear::CompanionFact::receiving, true); // the module's own "true" before any packet
	harness.drain();
	CHECK(harness.status<rtp::receiving>() == ear::StatusValue(true));
	// A newer change back to the applied port supersedes it before its commit point. The replacement that said true
	// goes, and every rtp change attaches a receiver of its own, so a third one holds the bank: it has told nothing,
	// so the field is its initial value again, never the dropped replacement's true.
	const auto made = harness->companions().size();
	REQUIRE(harness.change(settingsWith()) != ear::NodeOutcome::restart);
	harness.drain();
	REQUIRE(harness->companions().size() == made + 1);
	CHECK(harness->companions()[made - 1].destroyed);
	CHECK(harness.status<rtp::receiving>() == ear::StatusValue(false));
}

TEST_CASE("Rtp: a port changed in place replaces the receiver make-before-break, stream held until the new one is "
          "ready, the old one destroyed then",
          "[rtp][reconfigure]") {
	auto harness = runningOk(settingsWith());
	CHECK(harness.change(settingsWith({{"port", 5006}})) == ear::NodeOutcome::reconfigure);
	CHECK(harness.phase() == "reconfiguring");
	CHECK(harness.held(rtp::stream, 0));
	CHECK(harness.held(rtp::stream, 1));
	REQUIRE(harness->companions().size() == 2);
	CHECK_FALSE(harness->companions()[0].destroyed); // made before break: the old one runs on beside it
	CHECK(std::get<ear::RtpReceiverShape>(harness.companion(rtp::fromRtp).shape).port == 5006);
	harness.ready(rtp::fromRtp);
	CHECK(harness.phase() == "running");
	CHECK(harness->companions()[0].destroyed); // at the commit point
	CHECK_FALSE(harness.held(rtp::stream, 0));
	CHECK(toldReconfiguring(harness));
	CHECK_FALSE(toldStopping(harness));
	const auto& health = harness->healths();
	const auto changing = std::ranges::find_if(
		health, [](const ear::NodeHealth& one) { return one.phase == ear::NodePhase::reconfiguring; });
	CHECK(changing->keys == std::vector<std::string>{"port"});
}

TEST_CASE("Rtp: format, rate, address and latencyMs change in place on the same port, latencyMs re-carried",
          "[rtp][reconfigure][latency]") {
	auto harness = runningOk(settingsWith());
	CHECK(harness.change(
			  settingsWith({{"format", "L16"}, {"rate", 44100}, {"address", "0.0.0.0"}, {"latencyMs", 250}})) ==
	      ear::NodeOutcome::reconfigure);
	harness.ready(rtp::fromRtp);
	CHECK(harness.phase() == "running");
	const auto shape = std::get<ear::RtpReceiverShape>(harness.companion(rtp::fromRtp).shape);
	CHECK(shape.port == 5004);
	CHECK(shape.encoding == ear::RtpEncoding::l16);
	CHECK(shape.rate.hz() == 44100);
	CHECK(shape.latencyMs == 250);
	const auto& beyond = harness->latencyPlan().beyond;
	REQUIRE(beyond.size() == 1);
	CHECK(beyond[0].second == ear::Delay{{12000, 12000}}); // 250 ms at the graph's 48 kHz
	CHECK_FALSE(toldStopping(harness));
}

TEST_CASE("Rtp: channels still restarts, and a refused new port falls back to a restart", "[rtp][reconfigure]") {
	SECTION("channels makes the ports: a reshape, restarting the node behind its block") {
		auto harness = runningOk(settingsWith());
		CHECK(harness.change(settingsWith({{"channels", 3}})) == ear::NodeOutcome::reshape);
		CHECK_FALSE(toldReconfiguring(harness));
		CHECK(toldStopping(harness)); // restarted: channels is restart-only
	}
	SECTION("a new port the kernel refuses") {
		auto harness = runningOk(settingsWith(), {.refusedPorts = {"udp:5006"}});
		harness.change(settingsWith({{"port", 5006}}));
		const auto stopped = std::ranges::find_if(harness->healths(), [](const ear::NodeHealth& one) {
			return one.phase == ear::NodePhase::stopping && one.cause &&
			       one.cause->reason == ear::NodeCause::FellBack::resourceRefused;
		});
		CHECK(stopped != harness->healths().end());
		// It failed, and waits to try again by itself, its reason kept (docs/architecture.md#recovery).
		CHECK(harness.phase() == "recovering");
		CHECK(harness.health().reason->detail.find("5006") != std::string::npos);
	}
}
