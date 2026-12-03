// Every node type's settings refusals, byte for byte and in order, through NodeType::parse: the texts a user reads and
// which of several problems is told first. It says nothing of how a type checks its settings.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "all_types.hpp"
#include "catch2/catch.hpp"
#include "ear/core/node_catalogue.hpp"

namespace {

using ear::NodeSettings;

constexpr std::string_view accepted = "(accepted)";

const std::map<std::string, std::unique_ptr<const ear::NodeType>, std::less<>>& types() {
	static const auto made = [] {
		std::map<std::string, std::unique_ptr<const ear::NodeType>, std::less<>> all;
		for (auto& type : ear::test::allTypes()) {
			std::string name(type->name());
			all.emplace(std::move(name), std::move(type));
		}
		return all;
	}();
	return made;
}

/// What `type` says of the settings: the refusal's text, or `accepted`.
std::string answer(std::string_view type, const NodeSettings& settings) {
	const auto found = types().find(type);
	if (found == types().end()) FAIL("no node type " << type << ": remove its refusals from this file");
	const auto parsed = found->second->parse("n", settings);
	return parsed ? std::string(accepted) : parsed.error().detail;
}

/// As answer, the settings written as JSON text: big numbers are exactly what a parser makes of them.
std::string says(std::string_view type, std::string_view json) {
	INFO(type << " " << json);
	return answer(type, NodeSettings::parse(json));
}

constexpr std::string_view cardText =
	"card: must be an ALSA card id, 1-15 characters of [A-Za-z0-9_-] (as in /proc/asound/cards)";
constexpr std::string_view playbackText = "playback: must be a whole number of channels, 0-64";
constexpr std::string_view captureText = "capture: must be a whole number of channels, 0-64";
constexpr std::string_view addressText =
	R"(address: must be "0.0.0.0" or an IPv4 multicast group (224.0.0.0-239.255.255.255), as a dotted quad)";
constexpr std::string_view portText = "port: must be a whole number, 1-65535";
constexpr std::string_view formatText = R"(format: must be "L16" or "L24")";
constexpr std::string_view channelsText = "channels: must be a whole number, 1-64";
constexpr std::string_view rateText =
	"rate: must be a rate from 8khz to 192khz (on the control port, a whole number of Hz)";
constexpr std::string_view latencyText = "latencyMs: must be a whole number of milliseconds, 1-1000";
constexpr std::string_view serverText = "server: must be ws://<host>[:<port>]/<path>";
constexpr std::string_view acrossText = R"(port: only without "server")";
constexpr std::string_view nameText = "name: must be 1 to 64 bytes of UTF-8 with no control characters";
constexpr std::string_view pathText = "path: must be a non-empty string";
constexpr std::string_view relativeText = R"(path: must be relative to the recordings folder, without "..")";

/// Valid settings of each type but for one key's value, the value written as JSON text.
std::string rtpWith(std::string_view port, std::string_view format = R"("L24")", std::string_view channels = "2") {
	return std::string(R"({"address":"0.0.0.0","port":)") + std::string(port) + R"(,"format":)" + std::string(format) +
	       R"(,"channels":)" + std::string(channels) + "}";
}
std::string rtpWithExtra(std::string_view key, std::string_view value) {
	return std::string(R"({"address":"0.0.0.0","port":5004,"format":"L24","channels":2,")") + std::string(key) +
	       R"(":)" + std::string(value) + "}";
}
std::string cardWith(std::string_view key, std::string_view value) {
	return std::string(R"({"card":"Pro24",")") + std::string(key) + R"(":)" + std::string(value) + "}";
}
std::string with(std::string_view key, std::string_view value) {
	return std::string(R"({")") + std::string(key) + R"(":)" + std::string(value) + "}";
}

/// Numbers no whole-number key takes, in any range below: each kind that is not one, and each size a careless compare
/// lets through: wrapped negative above INT64_MAX, a float above UINT64_MAX, and 1 when cut to 32 bits.
const std::vector<std::string_view> notAWholeNumber{R"("5004")",
                                                    "5004.5",
                                                    "48000.0",
                                                    "true",
                                                    "null",
                                                    "[]",
                                                    "{}",
                                                    "-1",
                                                    "9223372036854775808",
                                                    "18446744073709551615",
                                                    "18446744073709551616",
                                                    "4294967297"};

} // namespace

TEST_CASE("White takes no settings: null and an empty object, nothing else", "[nodes][settings]") {
	CHECK(says("white", "null") == accepted);
	CHECK(says("white", "{}") == accepted);
	for (const std::string_view bad : {"true", "3", "1.5", R"("x")", "[]", "[1]"}) {
		CHECK(says("white", bad) == "settings: must be an object");
	}
	CHECK(says("white", R"({"gain":1})") == "unknown key gain (white takes no settings)");
	CHECK(says("white", R"({"zeta":1,"alpha":2})") == "unknown key alpha (white takes no settings)");
}

TEST_CASE("File's refusals, in order", "[nodes][settings]") {
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("file", bad) == R"(settings: must be an object with "path")");
	}
	CHECK(says("file", R"({"gain":1})") == "unknown key gain");
	CHECK(says("file", "{}") == "path: missing");
	CHECK(says("file", R"({"path":null})") == pathText);
	CHECK(says("file", R"({"path":7})") == pathText);
	CHECK(says("file", R"({"path":""})") == pathText);
	CHECK(says("file", R"({"path":"/a"})") == relativeText);
	CHECK(says("file", R"({"path":"a/../b"})") == relativeText);
	CHECK(says("file", R"({"path":"take1.wav"})") == accepted);
	// Several problems: the first in order is told.
	CHECK(says("file", R"({"path":7,"zeta":1})") == "unknown key zeta");
	CHECK(says("file", R"({"zeta":1,"alpha":2,"path":""})") == "unknown key alpha");
}

TEST_CASE("Player's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view mediaText = R"(path: must be relative to the media folder, without "..")";
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-8";
	constexpr std::string_view crossfadeText = "crossfadeS: must be a number of s from 0 to 10";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("player", bad) == R"(settings: must be an object with "path")");
	}
	CHECK(says("player", R"({"gain":1})") == "unknown key gain");
	CHECK(says("player", "{}") == "path: missing");
	CHECK(says("player", R"({"path":null})") == pathText);
	CHECK(says("player", R"({"path":7})") == pathText);
	CHECK(says("player", R"({"path":""})") == pathText);
	CHECK(says("player", R"({"path":"/srv/a.flac"})") == mediaText);
	CHECK(says("player", R"({"path":"a/../b"})") == mediaText);
	CHECK(says("player", R"({"path":"albums/x"})") == accepted);
	CHECK(says("player", R"({"path":"a","channels":0})") == channelsText);
	CHECK(says("player", R"({"path":"a","channels":9})") == channelsText);
	CHECK(says("player", R"({"path":"a","channels":2.5})") == channelsText);
	CHECK(says("player", R"({"path":"a","channels":1})") == accepted);
	CHECK(says("player", R"({"path":"a","loop":1})") == "loop: must be true or false");
	CHECK(says("player", R"({"path":"a","loop":true})") == accepted);
	CHECK(says("player", R"({"path":"a","crossfadeS":-0.1})") == crossfadeText);
	CHECK(says("player", R"({"path":"a","crossfadeS":10.5})") == crossfadeText);
	CHECK(says("player", R"({"path":"a","crossfadeS":"1"})") == crossfadeText);
	CHECK(says("player", R"({"path":"a","crossfadeS":10})") == accepted);
	// Several problems: the first in order is told; the media rule is the type's own, after every row.
	CHECK(says("player", R"({"path":"/a","channels":0})") == channelsText);
	CHECK(says("player", R"({"path":7,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Card's refusals, in order", "[nodes][settings]") {
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("card", bad) == R"(settings: must be an object with "card")");
	}
	CHECK(says("card", R"({"gain":1})") == "unknown key gain");
	CHECK(says("card", "{}") == "card: missing");
	CHECK(says("card", R"({"playback":2})") == "card: missing");
	CHECK(says("card", R"({"card":null})") == cardText);
	CHECK(says("card", R"({"card":3})") == cardText);
	CHECK(says("card", R"({"card":"hw:0"})") == cardText);
	CHECK(says("card", cardWith("playback", "65")) == playbackText);
	CHECK(says("card", cardWith("capture", "65")) == captureText);
	CHECK(says("card", R"({"card":"Pro24"})") == "playback or capture: at least one must be above 0");
	CHECK(says("card", R"({"card":"Pro24","playback":0,"capture":0})") ==
	      "playback or capture: at least one must be above 0");
	CHECK(says("card", cardWith("playback", "64")) == accepted);
	CHECK(says("card", cardWith("capture", "1")) == accepted);
	for (const std::string_view bad : notAWholeNumber) {
		CHECK(says("card", cardWith("playback", bad)) == playbackText);
		CHECK(says("card", cardWith("capture", bad)) == captureText);
	}
	// Several problems: the first in order is told.
	CHECK(says("card", R"({"card":"hw:0","playback":65})") == cardText);
	CHECK(says("card", R"({"card":"Pro24","playback":65,"capture":-1})") == playbackText);
	CHECK(says("card", R"({"card":"hw:0","playback":65,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("RTP's refusals, in order", "[nodes][settings]") {
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("rtp", bad) == R"(settings: must be an object with "address", "port", "format" and "channels")");
	}
	CHECK(says("rtp", R"({"gain":1})") == "unknown key gain");
	CHECK(says("rtp", "{}") == "address: missing");
	CHECK(says("rtp", R"({"address":null})") == addressText);
	CHECK(says("rtp", R"({"address":239})") == addressText);
	CHECK(says("rtp", R"({"address":"192.168.1.1"})") == addressText);
	CHECK(says("rtp", R"({"address":"0.0.0.0"})") == "port: missing");
	CHECK(says("rtp", R"({"address":"0.0.0.0","port":5004})") == "format: missing");
	CHECK(says("rtp", R"({"address":"0.0.0.0","port":5004,"format":"L24"})") == "channels: missing");
	CHECK(says("rtp", rtpWith("0")) == portText);
	CHECK(says("rtp", rtpWith("65536")) == portText);
	CHECK(says("rtp", rtpWith("5004", "null")) == formatText);
	CHECK(says("rtp", rtpWith("5004", "24")) == formatText);
	CHECK(says("rtp", rtpWith("5004", R"("l24")")) == formatText);
	CHECK(says("rtp", rtpWith("5004", R"("L24")", "0")) == channelsText);
	CHECK(says("rtp", rtpWith("5004", R"("L24")", "65")) == channelsText);
	CHECK(says("rtp", rtpWithExtra("rate", "7999")) == rateText);
	CHECK(says("rtp", rtpWithExtra("rate", "192001")) == rateText);
	CHECK(says("rtp", rtpWithExtra("latencyMs", "0")) == latencyText);
	CHECK(says("rtp", rtpWithExtra("latencyMs", "1001")) == latencyText);
	CHECK(says("rtp", rtpWith("5004")) == accepted);
	CHECK(says("rtp", rtpWith("1", R"("L16")", "64")) == accepted);
	CHECK(says("rtp", rtpWithExtra("rate", "8000")) == accepted);
	CHECK(says("rtp", rtpWithExtra("latencyMs", "1000")) == accepted);
	for (const std::string_view bad : notAWholeNumber) {
		CHECK(says("rtp", rtpWith(bad)) == portText);
		CHECK(says("rtp", rtpWith("5004", R"("L24")", bad)) == channelsText);
		CHECK(says("rtp", rtpWithExtra("rate", bad)) == rateText);
		CHECK(says("rtp", rtpWithExtra("latencyMs", bad)) == latencyText);
	}
	// Several problems: the first in order is told.
	CHECK(says("rtp", R"({"address":"1.2.3.4","port":0})") == addressText);
	CHECK(says("rtp", R"({"address":"0.0.0.0","port":null})") == portText);
	CHECK(says("rtp", R"({"address":"0.0.0.0","port":0,"format":"x","channels":0})") == portText);
	CHECK(says("rtp", rtpWith("5004", R"("x")", "0")) == formatText);
	CHECK(says("rtp", R"({"address":"1.2.3.4","port":0,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Sendspin's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view url = "ws://10.0.0.1:8927/sendspin";
	const auto serverAnd = [&](std::string_view rest) {
		return std::string(R"({"server":")") + std::string(url) + R"(",)" + std::string(rest) + "}";
	};
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("sendspin", bad) == R"(settings: must be an object with optional "server", "port" and "name")");
	}
	CHECK(says("sendspin", R"({"gain":1})") == "unknown key gain");
	CHECK(says("sendspin", R"({"server":5})") == serverText);
	CHECK(says("sendspin", R"({"server":null})") == serverText);
	CHECK(says("sendspin", R"({"name":5})") == nameText);
	CHECK(says("sendspin", R"({"name":null})") == nameText);
	CHECK(says("sendspin", R"({"port":0})") == portText);
	CHECK(says("sendspin", R"({"port":65536})") == portText);
	CHECK(says("sendspin", "{}") == accepted);
	CHECK(says("sendspin", R"({"port":65535})") == accepted);
	CHECK(says("sendspin", serverAnd(R"("name":"Kitchen")")) == accepted);
	for (const std::string_view bad : notAWholeNumber) {
		CHECK(says("sendspin", with("port", bad)) == portText);
	}
	// Several problems: the first in order is told.
	CHECK(says("sendspin", R"({"server":"wss://a/b","port":0})") == serverText);
	CHECK(says("sendspin", serverAnd(R"("port":8928)")) == acrossText);
	CHECK(says("sendspin", serverAnd(R"("port":"x","name":"")")) == acrossText);
	CHECK(says("sendspin", serverAnd(R"("port":null)")) == acrossText);
	CHECK(says("sendspin", R"({"server":5,"port":8928})") == serverText);
	CHECK(says("sendspin", R"({"port":0,"name":""})") == portText);
	CHECK(says("sendspin", serverAnd(R"("name":"")")) == nameText);
	CHECK(says("sendspin", R"({"server":5,"port":0,"name":"","zeta":1})") == "unknown key zeta");
}

TEST_CASE("Airplay's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view nameText =
		"name: must be a speaker name: 1 to 50 bytes, no control characters, no %, @ or dot";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("airplay", bad) ==
		      R"(settings: must be an object with optional "name", "airplay2" and "volumeRangeDb")");
	}
	CHECK(says("airplay", R"({"gain":1})") == "unknown key gain");
	CHECK(says("airplay", R"({"name":5})") == nameText);
	CHECK(says("airplay", R"({"name":null})") == nameText);
	CHECK(says("airplay", R"({"name":""})") == nameText);
	CHECK(says("airplay", R"({"name":"100%"})") == nameText);
	CHECK(says("airplay", R"({"name":"a@b"})") == nameText);
	CHECK(says("airplay", R"({"name":"a\nb"})") == nameText);
	CHECK(says("airplay", R"({"name":"Mr. K"})") == nameText);
	CHECK(says("airplay", "{}") == accepted);
	CHECK(says("airplay", R"({"name":"Kitchen"})") == accepted);
	constexpr std::string_view airplay2Text = "airplay2: must be true or false";
	CHECK(says("airplay", R"({"airplay2":"yes"})") == airplay2Text);
	CHECK(says("airplay", R"({"airplay2":1})") == airplay2Text);
	CHECK(says("airplay", R"({"airplay2":null})") == airplay2Text);
	CHECK(says("airplay", R"({"airplay2":true})") == accepted);
	CHECK(says("airplay", R"({"name":"Kitchen","airplay2":false})") == accepted);
	constexpr std::string_view volumeRangeText = "volumeRangeDb: must be a whole number of dB, 30-150";
	CHECK(says("airplay", R"({"volumeRangeDb":29})") == volumeRangeText);
	CHECK(says("airplay", R"({"volumeRangeDb":151})") == volumeRangeText);
	CHECK(says("airplay", R"({"volumeRangeDb":50.5})") == volumeRangeText);
	CHECK(says("airplay", R"({"volumeRangeDb":"50"})") == volumeRangeText);
	CHECK(says("airplay", R"({"volumeRangeDb":null})") == volumeRangeText);
	CHECK(says("airplay", R"({"volumeRangeDb":30})") == accepted);
	CHECK(says("airplay", R"({"volumeRangeDb":150})") == accepted);
	CHECK(says("airplay", R"({"name":"Kitchen","airplay2":true,"volumeRangeDb":60})") == accepted);
	// Several problems: the first in order is told.
	CHECK(says("airplay", R"({"name":"","zeta":1})") == "unknown key zeta");
}

TEST_CASE("Gain's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view gainText = "gainDb: must be a number of dB from -90 to 24";
	constexpr std::string_view gainChannelsText = "channels: must be a whole number of channels, 1-64";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("gain", bad) ==
		      R"(settings: must be an object with optional "channels", "gainDb", "mute", "trimDb" and "invert")");
	}
	CHECK(says("gain", "{}") == accepted);
	CHECK(says("gain", R"({"level":1})") == "unknown key level");
	CHECK(says("gain", with("channels", "0")) == gainChannelsText);
	CHECK(says("gain", with("channels", "65")) == gainChannelsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("gain", with("channels", bad)) == gainChannelsText);
	CHECK(says("gain", with("gainDb", "-90.5")) == gainText);
	CHECK(says("gain", with("gainDb", "24.01")) == gainText);
	CHECK(says("gain", with("gainDb", R"("-6")")) == gainText);
	CHECK(says("gain", with("gainDb", "true")) == gainText);
	CHECK(says("gain", with("gainDb", "null")) == gainText);
	CHECK(says("gain", with("gainDb", "-90")) == accepted);
	CHECK(says("gain", with("gainDb", "24")) == accepted);
	CHECK(says("gain", with("gainDb", "-3.25")) == accepted);
	CHECK(says("gain", with("mute", "1")) == "mute: must be true or false");
	CHECK(says("gain", with("trimDb.1", "-24.5")) == "trimDb.1: must be a number of dB from -24 to 24");
	CHECK(says("gain", with("trimDb.64", "24")) == accepted);
	CHECK(says("gain", with("trimDb.65", "0")) == "trimDb.65: no such member (channels is at most 64)");
	CHECK(says("gain", with("trimDb.0", "0")) == "unknown key trimDb.0");
	CHECK(says("gain", with("trimDb.01", "0")) == "unknown key trimDb.01");
	CHECK(says("gain", with("trimDb", "0")) == "unknown key trimDb");
	CHECK(says("gain", with("invert.2", R"("yes")")) == "invert.2: must be true or false");
	// A member above the count is kept, inactive: never refused.
	CHECK(says("gain", R"({"channels":1,"trimDb.3":-6,"invert.64":true})") == accepted);
	// Several problems: the first in order is told, members in number order.
	CHECK(says("gain", R"({"channels":0,"gainDb":99})") == gainChannelsText);
	CHECK(says("gain", R"({"gainDb":99,"mute":3})") == gainText);
	CHECK(says("gain", R"({"trimDb.10":99,"trimDb.2":99})") == "trimDb.2: must be a number of dB from -24 to 24");
	CHECK(says("gain", R"({"invert.1":0,"trimDb.1":99})") == "trimDb.1: must be a number of dB from -24 to 24");
	CHECK(says("gain", R"({"gainDb":99,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Mix's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view inputsText = "inputs: must be a whole number of inputs, 1-8";
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-64";
	constexpr std::string_view masterText = "masterDb: must be a number of dB from -90 to 12";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("mix", bad) ==
		      R"(settings: must be an object with optional "inputs", "channels", "levelDb", "mute" and "masterDb")");
	}
	CHECK(says("mix", "{}") == accepted);
	CHECK(says("mix", R"({"gainDb":1})") == "unknown key gainDb");
	CHECK(says("mix", with("inputs", "0")) == inputsText);
	CHECK(says("mix", with("inputs", "9")) == inputsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("mix", with("inputs", bad)) == inputsText);
	CHECK(says("mix", with("channels", "65")) == channelsText);
	CHECK(says("mix", with("masterDb", "-90.5")) == masterText);
	CHECK(says("mix", with("masterDb", "12.01")) == masterText);
	CHECK(says("mix", with("masterDb", R"("-6")")) == masterText);
	CHECK(says("mix", with("masterDb", "-90")) == accepted);
	CHECK(says("mix", with("masterDb", "12")) == accepted);
	CHECK(says("mix", with("levelDb.1", "12.5")) == "levelDb.1: must be a number of dB from -90 to 12");
	CHECK(says("mix", with("levelDb.8", "-90")) == accepted);
	CHECK(says("mix", with("levelDb.9", "0")) == "levelDb.9: no such member (inputs is at most 8)");
	CHECK(says("mix", with("levelDb", "0")) == "unknown key levelDb");
	CHECK(says("mix", with("mute.2", "1")) == "mute.2: must be true or false");
	CHECK(says("mix", with("mute.9", "true")) == "mute.9: no such member (inputs is at most 8)");
	// A member above the count is kept, inactive: never refused.
	CHECK(says("mix", R"({"inputs":1,"levelDb.3":-6,"mute.8":true})") == accepted);
	// Several problems: the first in order is told.
	CHECK(says("mix", R"({"inputs":0,"channels":0})") == inputsText);
	CHECK(says("mix", R"({"levelDb.2":99,"masterDb":99})") == "levelDb.2: must be a number of dB from -90 to 12");
	CHECK(says("mix", R"({"masterDb":99,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Select's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view inputsText = "inputs: must be a whole number of inputs, 2-8";
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-64";
	constexpr std::string_view inputText =
		R"(input: must be one of "none", "in1", "in2", "in3", "in4", "in5", "in6", "in7" and "in8")";
	constexpr std::string_view fadeText = "fadeMs: must be a whole number of ms, 0-2000";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("select", bad) ==
		      R"(settings: must be an object with optional "inputs", "channels", "input" and "fadeMs")");
	}
	CHECK(says("select", "{}") == accepted);
	CHECK(says("select", with("inputs", "1")) == inputsText);
	CHECK(says("select", with("inputs", "9")) == inputsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("select", with("inputs", bad)) == inputsText);
	CHECK(says("select", with("channels", "0")) == channelsText);
	for (const std::string_view bad : {R"("in9")", R"("In1")", R"("")", "1", "true", "null"})
		CHECK(says("select", with("input", bad)) == inputText);
	CHECK(says("select", with("input", R"("none")")) == accepted);
	// An input beyond inputs plays as none: never refused.
	CHECK(says("select", R"({"inputs":2,"input":"in8"})") == accepted);
	CHECK(says("select", with("fadeMs", "2001")) == fadeText);
	CHECK(says("select", with("fadeMs", "-1")) == fadeText);
	CHECK(says("select", with("fadeMs", "0.5")) == fadeText);
	CHECK(says("select", with("fadeMs", "0")) == accepted);
	CHECK(says("select", with("fadeMs", "2000")) == accepted);
	// Several problems: the first in order is told.
	CHECK(says("select", R"({"input":"x","fadeMs":-1})") == inputText);
	CHECK(says("select", R"({"fadeMs":-1,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Eq's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-64";
	constexpr std::string_view bandsText = "bands: must be a whole number of bands, 1-8";
	constexpr std::string_view typeText = R"(type.2: must be one of "peak", "lowShelf", "highShelf", "lowPass", )"
										  R"("highPass", "notch", "bandPass" and "allPass")";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("eq", bad) ==
		      R"(settings: must be an object with optional "channels", "bands", "type", "freqHz", "gainDb" and "q")");
	}
	CHECK(says("eq", "{}") == accepted);
	CHECK(says("eq", with("channels", "0")) == channelsText);
	CHECK(says("eq", with("bands", "0")) == bandsText);
	CHECK(says("eq", with("bands", "9")) == bandsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("eq", with("bands", bad)) == bandsText);
	for (const std::string_view bad : {R"("Peak")", R"("shelf")", R"("")", "1", "true", "null"})
		CHECK(says("eq", with("type.2", bad)) == typeText);
	CHECK(says("eq", with("type.8", R"("allPass")")) == accepted);
	CHECK(says("eq", with("type.9", R"("peak")")) == "type.9: no such member (bands is at most 8)");
	CHECK(says("eq", with("freqHz.1", "9.99")) == "freqHz.1: must be a number of Hz from 10 to 24000");
	CHECK(says("eq", with("freqHz.1", "24000.5")) == "freqHz.1: must be a number of Hz from 10 to 24000");
	CHECK(says("eq", with("freqHz.1", "24000")) == accepted);
	CHECK(says("eq", with("gainDb.3", "-24.1")) == "gainDb.3: must be a number of dB from -24 to 24");
	CHECK(says("eq", with("gainDb.3", "24")) == accepted);
	CHECK(says("eq", with("q.4", "0.09")) == "q.4: must be a number from 0.1 to 24");
	CHECK(says("eq", with("q.4", R"("2")")) == "q.4: must be a number from 0.1 to 24");
	CHECK(says("eq", with("q.4", "24")) == accepted);
	CHECK(says("eq", with("q", "1")) == "unknown key q");
	// A band above the count is kept, inactive: never refused.
	CHECK(says("eq", R"({"bands":1,"type.5":"notch","freqHz.8":100})") == accepted);
	// Several problems: the first in order is told.
	CHECK(says("eq", R"({"q.1":99,"bands":0})") == bandsText);
	CHECK(says("eq", R"({"gainDb.1":99,"freqHz.2":1})") == "freqHz.2: must be a number of Hz from 10 to 24000");
	CHECK(says("eq", R"({"q.1":99,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Crossover's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-64";
	constexpr std::string_view freqText = "freqHz: must be a number of Hz from 20 to 20000";
	constexpr std::string_view slopeText = R"(slope: must be one of "lr2", "lr4" and "lr8")";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("crossover", bad) ==
		      R"(settings: must be an object with optional "channels", "freqHz" and "slope")");
	}
	CHECK(says("crossover", "{}") == accepted);
	CHECK(says("crossover", with("channels", "0")) == channelsText);
	CHECK(says("crossover", with("channels", "65")) == channelsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("crossover", with("channels", bad)) == channelsText);
	CHECK(says("crossover", with("freqHz", "19.9")) == freqText);
	CHECK(says("crossover", with("freqHz", "20000.5")) == freqText);
	CHECK(says("crossover", with("freqHz", R"("80")")) == freqText);
	CHECK(says("crossover", with("freqHz", "20")) == accepted);
	CHECK(says("crossover", with("freqHz", "20000")) == accepted);
	for (const std::string_view bad : {R"("LR4")", R"("lr6")", R"("")", "4", "true", "null"})
		CHECK(says("crossover", with("slope", bad)) == slopeText);
	CHECK(says("crossover", with("slope", R"("lr2")")) == accepted);
	CHECK(says("crossover", with("freqHz.1", "80")) == "unknown key freqHz.1");
	// Several problems: the first in order is told.
	CHECK(says("crossover", R"({"slope":"x","freqHz":1})") == freqText);
	CHECK(says("crossover", R"({"slope":"x","zeta":1})") == "unknown key zeta");
}

TEST_CASE("Delay's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-64";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"})
		CHECK(says("delay", bad) == R"(settings: must be an object with optional "channels" and "ms")");
	CHECK(says("delay", "{}") == accepted);
	CHECK(says("delay", with("channels", "0")) == channelsText);
	CHECK(says("delay", with("channels", "65")) == channelsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("delay", with("channels", bad)) == channelsText);
	CHECK(says("delay", with("ms.1", "-0.01")) == "ms.1: must be a number of ms from 0 to 1000");
	CHECK(says("delay", with("ms.2", "1000.5")) == "ms.2: must be a number of ms from 0 to 1000");
	CHECK(says("delay", with("ms.2", R"("5")")) == "ms.2: must be a number of ms from 0 to 1000");
	CHECK(says("delay", with("ms.2", "true")) == "ms.2: must be a number of ms from 0 to 1000");
	CHECK(says("delay", with("ms.1", "0")) == accepted);
	CHECK(says("delay", with("ms.1", "1000")) == accepted);
	CHECK(says("delay", with("ms.1", "0.125")) == accepted);
	CHECK(says("delay", with("ms", "5")) == "unknown key ms");
	CHECK(says("delay", with("ms.0", "5")) == "unknown key ms.0");
	CHECK(says("delay", with("ms.65", "5")) == "ms.65: no such member (channels is at most 64)");
	// A delay above the count is kept, inactive: never refused.
	CHECK(says("delay", R"({"channels":1,"ms.64":500})") == accepted);
	// Several problems: the first in order is told.
	CHECK(says("delay", R"({"ms.1":-1,"channels":0})") == channelsText);
	CHECK(says("delay", R"({"ms.2":-1,"ms.1":2000})") == "ms.1: must be a number of ms from 0 to 1000");
	CHECK(says("delay", R"({"ms.1":-1,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Limiter's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-64";
	constexpr std::string_view ceilingText = "ceilingDb: must be a number of dB from -30 to 0";
	constexpr std::string_view releaseText = "releaseMs: must be a number of ms from 1 to 2000";
	constexpr std::string_view lookaheadText = "lookaheadMs: must be a number of ms from 0 to 20";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("limiter", bad) == R"(settings: must be an object with optional "channels", "ceilingDb", )"
		                              R"("releaseMs", "lookaheadMs" and "link")");
	}
	CHECK(says("limiter", "{}") == accepted);
	CHECK(says("limiter", with("channels", "0")) == channelsText);
	CHECK(says("limiter", with("channels", "65")) == channelsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("limiter", with("channels", bad)) == channelsText);
	CHECK(says("limiter", with("ceilingDb", "-30.5")) == ceilingText);
	CHECK(says("limiter", with("ceilingDb", "0.1")) == ceilingText);
	CHECK(says("limiter", with("ceilingDb", R"("-1")")) == ceilingText);
	CHECK(says("limiter", with("ceilingDb", "-30")) == accepted);
	CHECK(says("limiter", with("ceilingDb", "0")) == accepted);
	CHECK(says("limiter", with("releaseMs", "0.5")) == releaseText);
	CHECK(says("limiter", with("releaseMs", "2001")) == releaseText);
	CHECK(says("limiter", with("releaseMs", "1")) == accepted);
	CHECK(says("limiter", with("lookaheadMs", "-0.01")) == lookaheadText);
	CHECK(says("limiter", with("lookaheadMs", "20.01")) == lookaheadText);
	CHECK(says("limiter", with("lookaheadMs", "true")) == lookaheadText);
	CHECK(says("limiter", with("lookaheadMs", "0")) == accepted);
	CHECK(says("limiter", with("lookaheadMs", "20")) == accepted);
	CHECK(says("limiter", with("link", "1")) == "link: must be true or false");
	CHECK(says("limiter", with("link", "false")) == accepted);
	CHECK(says("limiter", with("link.1", "true")) == "unknown key link.1");
	// Several problems: the first in order is told.
	CHECK(says("limiter", R"({"link":1,"ceilingDb":1})") == ceilingText);
	CHECK(says("limiter", R"({"lookaheadMs":30,"releaseMs":0})") == releaseText);
	CHECK(says("limiter", R"({"link":1,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Compressor's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-64";
	constexpr std::string_view thresholdText = "thresholdDb: must be a number of dB from -60 to 0";
	constexpr std::string_view ratioText = "ratio: must be a number from 1 to 20";
	constexpr std::string_view kneeText = "kneeDb: must be a number of dB from 0 to 24";
	constexpr std::string_view attackText = "attackMs: must be a number of ms from 0.1 to 200";
	constexpr std::string_view releaseText = "releaseMs: must be a number of ms from 1 to 5000";
	constexpr std::string_view makeupText = "makeupDb: must be a number of dB from -24 to 24";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("compressor", bad) == R"(settings: must be an object with optional "channels", "thresholdDb", )"
		                                 R"("ratio", "kneeDb", "attackMs", "releaseMs", "makeupDb", "link" and "key")");
	}
	CHECK(says("compressor", "{}") == accepted);
	CHECK(says("compressor", with("channels", "0")) == channelsText);
	CHECK(says("compressor", with("channels", "65")) == channelsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("compressor", with("channels", bad)) == channelsText);
	CHECK(says("compressor", with("thresholdDb", "-60.5")) == thresholdText);
	CHECK(says("compressor", with("thresholdDb", "0.1")) == thresholdText);
	CHECK(says("compressor", with("thresholdDb", R"("-20")")) == thresholdText);
	CHECK(says("compressor", with("thresholdDb", "-60")) == accepted);
	CHECK(says("compressor", with("thresholdDb", "0")) == accepted);
	CHECK(says("compressor", with("ratio", "0.99")) == ratioText);
	CHECK(says("compressor", with("ratio", "20.5")) == ratioText);
	CHECK(says("compressor", with("ratio", "1")) == accepted);
	CHECK(says("compressor", with("ratio", "20")) == accepted);
	CHECK(says("compressor", with("kneeDb", "-0.1")) == kneeText);
	CHECK(says("compressor", with("kneeDb", "24.1")) == kneeText);
	CHECK(says("compressor", with("kneeDb", "0")) == accepted);
	CHECK(says("compressor", with("attackMs", "0.05")) == attackText);
	CHECK(says("compressor", with("attackMs", "201")) == attackText);
	CHECK(says("compressor", with("attackMs", "0.1")) == accepted);
	CHECK(says("compressor", with("releaseMs", "0.5")) == releaseText);
	CHECK(says("compressor", with("releaseMs", "5001")) == releaseText);
	CHECK(says("compressor", with("releaseMs", "5000")) == accepted);
	CHECK(says("compressor", with("makeupDb", "-24.5")) == makeupText);
	CHECK(says("compressor", with("makeupDb", "24.5")) == makeupText);
	CHECK(says("compressor", with("makeupDb", "24")) == accepted);
	CHECK(says("compressor", with("link", "1")) == "link: must be true or false");
	CHECK(says("compressor", with("key", R"("on")")) == "key: must be true or false");
	CHECK(says("compressor", with("key", "true")) == accepted);
	CHECK(says("compressor", with("key.1", "true")) == "unknown key key.1");
	// Several problems: the first in order is told.
	CHECK(says("compressor", R"({"key":1,"ratio":0})") == ratioText);
	CHECK(says("compressor", R"({"makeupDb":30,"attackMs":0})") == attackText);
	CHECK(says("compressor", R"({"key":1,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Gate's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-64";
	constexpr std::string_view thresholdText = "thresholdDb: must be a number of dB from -90 to 0";
	constexpr std::string_view hysteresisText = "hysteresisDb: must be a number of dB from 0 to 20";
	constexpr std::string_view rangeText = "rangeDb: must be a number of dB from -90 to 0";
	constexpr std::string_view attackText = "attackMs: must be a number of ms from 0.1 to 50";
	constexpr std::string_view holdText = "holdMs: must be a number of ms from 0 to 2000";
	constexpr std::string_view releaseText = "releaseMs: must be a number of ms from 1 to 5000";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"}) {
		CHECK(says("gate", bad) == R"(settings: must be an object with optional "channels", "thresholdDb", )"
		                           R"("hysteresisDb", "rangeDb", "attackMs", "holdMs", "releaseMs", "link" and "key")");
	}
	CHECK(says("gate", "{}") == accepted);
	CHECK(says("gate", with("channels", "0")) == channelsText);
	CHECK(says("gate", with("channels", "65")) == channelsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("gate", with("channels", bad)) == channelsText);
	CHECK(says("gate", with("thresholdDb", "-90.5")) == thresholdText);
	CHECK(says("gate", with("thresholdDb", "0.1")) == thresholdText);
	CHECK(says("gate", with("thresholdDb", R"("-60")")) == thresholdText);
	CHECK(says("gate", with("thresholdDb", "-90")) == accepted);
	CHECK(says("gate", with("thresholdDb", "0")) == accepted);
	CHECK(says("gate", with("hysteresisDb", "-0.1")) == hysteresisText);
	CHECK(says("gate", with("hysteresisDb", "20.1")) == hysteresisText);
	CHECK(says("gate", with("hysteresisDb", "0")) == accepted);
	CHECK(says("gate", with("rangeDb", "-91")) == rangeText);
	CHECK(says("gate", with("rangeDb", "0.5")) == rangeText);
	CHECK(says("gate", with("rangeDb", "-90")) == accepted);
	CHECK(says("gate", with("attackMs", "0.05")) == attackText);
	CHECK(says("gate", with("attackMs", "51")) == attackText);
	CHECK(says("gate", with("attackMs", "50")) == accepted);
	CHECK(says("gate", with("holdMs", "-1")) == holdText);
	CHECK(says("gate", with("holdMs", "2001")) == holdText);
	CHECK(says("gate", with("holdMs", "0")) == accepted);
	CHECK(says("gate", with("releaseMs", "0.5")) == releaseText);
	CHECK(says("gate", with("releaseMs", "5001")) == releaseText);
	CHECK(says("gate", with("releaseMs", "5000")) == accepted);
	CHECK(says("gate", with("link", "1")) == "link: must be true or false");
	CHECK(says("gate", with("key", R"("on")")) == "key: must be true or false");
	CHECK(says("gate", with("key", "true")) == accepted);
	CHECK(says("gate", with("key.1", "true")) == "unknown key key.1");
	// Several problems: the first in order is told.
	CHECK(says("gate", R"({"key":1,"rangeDb":1})") == rangeText);
	CHECK(says("gate", R"({"releaseMs":0,"attackMs":0})") == attackText);
	CHECK(says("gate", R"({"key":1,"zeta":1})") == "unknown key zeta");
}

TEST_CASE("Tone's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view freqText = "freqHz: must be a number of Hz from 10 to 24000";
	constexpr std::string_view levelText = "levelDb: must be a number of dB from -90 to 0";
	constexpr std::string_view channelsText = "channels: must be a whole number of channels, 1-64";
	for (const std::string_view bad : {"null", "true", "3", R"("x")", "[]"})
		CHECK(says("tone", bad) == R"(settings: must be an object with optional "freqHz", "levelDb" and "channels")");
	CHECK(says("tone", "{}") == accepted);
	CHECK(says("tone", with("freqHz", "9.5")) == freqText);
	CHECK(says("tone", with("freqHz", "24000.5")) == freqText);
	CHECK(says("tone", with("freqHz", R"("440")")) == freqText);
	CHECK(says("tone", with("freqHz", "10")) == accepted);
	CHECK(says("tone", with("freqHz", "24000")) == accepted);
	CHECK(says("tone", with("levelDb", "-90.5")) == levelText);
	CHECK(says("tone", with("levelDb", "0.1")) == levelText);
	CHECK(says("tone", with("levelDb", "true")) == levelText);
	CHECK(says("tone", with("levelDb", "-90")) == accepted);
	CHECK(says("tone", with("levelDb", "0")) == accepted);
	CHECK(says("tone", with("channels", "0")) == channelsText);
	CHECK(says("tone", with("channels", "65")) == channelsText);
	for (const std::string_view bad : notAWholeNumber) CHECK(says("tone", with("channels", bad)) == channelsText);
	CHECK(says("tone", with("freqHz.1", "440")) == "unknown key freqHz.1");
	// Several problems: the first in order is told.
	CHECK(says("tone", R"({"channels":0,"freqHz":1})") == freqText);
	CHECK(says("tone", R"({"levelDb":1,"zeta":1})") == "unknown key zeta");
}

// Removing a type leaves its refusals here: a failure naming it, never a crash that hides the other tests' results.
TEST_CASE("A refusal asked of a type that is gone fails, naming it", "[nodes][settings][!shouldfail]") {
	CHECK(answer("gone", NodeSettings::object()) == accepted);
}

TEST_CASE("Unknown keys are told in the object's sorted order, not as written", "[nodes][settings]") {
	for (const std::string_view type : {"file", "card", "rtp", "sendspin", "gain", "mix", "select", "eq", "crossover",
	                                    "delay", "limiter", "compressor", "gate", "tone"}) {
		CHECK(says(type, R"({"zeta":1,"alpha":2})") == "unknown key alpha");
	}
}

TEST_CASE("Each type's setting kinds are what its parse checks", "[nodes][settings]") {
	// Settings each type accepts, and the same with one key at a time set wrongly for its declared kind: a key parse did
	// not know would be told as unknown, and a kind it did not check would pass.
	for (const auto& [name, type] : types()) {
		INFO(name);
		const NodeSettings& good = ear::test::validSettings(name).front();
		CHECK(answer(name, good) == accepted);
		CHECK(type->settingKinds().data() == type->settingKinds().data());
		for (const auto& [key, kind] : type->settingKinds()) {
			const std::string spelled = ear::test::givenKey(*type, key, good);
			INFO(spelled);
			NodeSettings bad = good;
			const bool string = kind == ear::SettingKind::text || kind == ear::SettingKind::choice;
			bad[spelled] = string ? NodeSettings(5) : NodeSettings("5");
			const std::string told = answer(name, bad);
			CHECK(told.starts_with(spelled + ": must be "));
			if (kind == ear::SettingKind::wholeNumber) {
				bad[spelled] = 5.5;
				CHECK(answer(name, bad).starts_with(spelled + ": must be a whole number"));
			}
			if (kind == ear::SettingKind::choice) { // a string, and only one of its names
				bad[spelled] = "not one of its names";
				CHECK(answer(name, bad).starts_with(spelled + ": must be one of "));
			}
			if (kind == ear::SettingKind::decimal) { // a JSON number, never a boolean
				bad[spelled] = true;
				CHECK(answer(name, bad).starts_with(spelled + ": must be a number"));
			}
			if (kind == ear::SettingKind::rate) { // a whole number of Hz on the wire, never ear.conf's unit form
				bad[spelled] = "48khz";
				CHECK(answer(name, bad).starts_with(spelled + ": must be a rate from "));
				bad[spelled] = 48'000.5;
				CHECK(answer(name, bad).starts_with(spelled + ": must be a rate from "));
			}
			// A key left out is missing or optional, never unknown.
			NodeSettings without = good;
			without.erase(spelled);
			CHECK_FALSE(answer(name, without).starts_with("unknown key"));
		}
		// Nothing but the declared keys is taken.
		NodeSettings extra = good;
		extra["undeclared"] = 1;
		CHECK(answer(name, extra).starts_with("unknown key undeclared"));
	}
}
