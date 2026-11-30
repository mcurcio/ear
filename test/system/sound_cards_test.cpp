// soundCards.get against the real out/ear (docs/control-port.md#sound-cards): what it answers on this host, judged by
// what the test reads from /proc/asound and /dev/snd itself (CI's runners have no sound module, so there it proves
// alsa: false; wherever a card exists, the same ids in the same order); and, through the test-only --sound-card-root
// (docs/testing.md#a-fake-sound-card-tree), a read the kernel holds: a stream0 that is a FIFO blocks its read in open()
// as a USB card's driver lock can, and ear refuses sound-cards-timeout at its bound, answers everything else meanwhile,
// shares the held read rather than piling another behind it, and answers afresh once the read is let go.
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ear_system.hpp"

namespace {

using namespace ear::test;
namespace fs = std::filesystem;

fs::path writeWebRoot(const TempDirectory& directory) {
	const auto root = directory.path() / "web";
	fs::create_directory(root);
	std::ofstream(root / "index.html") << "<!doctype html><title>ear system test</title>\n";
	return root;
}

Ear startEar(const TempDirectory& directory, std::vector<std::string> extra = {}) {
	writeGraphFile(directory, noiseToRec());
	extra.insert(extra.begin(), {"--web-root", writeWebRoot(directory).string()});
	return Ear(directory, {linkedLine("noise:noise.mono", "rec:record.left")}, extra);
}

/// The ids /proc/asound/cards lists, in its order: each card's first line is "%2i [%-15s]: ...".
std::vector<std::string> hostCardIds() {
	std::vector<std::string> ids;
	std::ifstream cards("/proc/asound/cards");
	for (std::string line; std::getline(cards, line);) {
		const auto open = line.find(" [");
		const auto close = line.find("]: ");
		if (open == std::string::npos || close == std::string::npos || close < open) continue;
		std::string id = line.substr(open + 2, close - open - 2);
		while (!id.empty() && id.back() == ' ') id.pop_back();
		ids.push_back(id);
	}
	return ids;
}

std::string usbStream(std::uint32_t channels) {
	return "Fake at usb-1, high speed : USB Audio\n\nPlayback:\n  Status: Stop\n  Interface 1\n    Altset 1\n"
	       "    Channels: " +
	       std::to_string(channels) + "\n    Rates: 48000\n";
}

} // namespace

TEST_CASE("soundCards.get answers what this host's /proc/asound and /dev/snd say", "[system][control][sound-cards]") {
	TempDirectory directory;
	Ear ear = startEar(directory);
	{
		Rpc rpc(ear.port());
		const json graph = rpc.call("graph.get")["result"];
		CHECK(std::ranges::find(graph["features"], json("sound-cards")) != graph["features"].end());
		const json reply = rpc.call("soundCards.get");
		INFO(reply.dump());
		REQUIRE(reply.contains("result"));
		const json& result = reply["result"];
		const bool alsa = fs::is_directory("/proc/asound");
		CHECK(result["alsa"] == alsa);
		std::vector<std::string> ids;
		for (const json& card : result["cards"]) {
			ids.push_back(card["id"]);
			const std::string n = std::to_string(card["index"].get<int>());
			// reachable as ear's own /dev/snd says it: its control node and device 0's node of each listed direction.
			bool reachable = fs::exists("/dev/snd/controlC" + n);
			if (card.contains("playback")) reachable = reachable && fs::exists("/dev/snd/pcmC" + n + "D0p");
			if (card.contains("capture")) reachable = reachable && fs::exists("/dev/snd/pcmC" + n + "D0c");
			CHECK(card["reachable"] == reachable);
		}
		CHECK(ids == hostCardIds());
		if (!alsa) CHECK(result["cards"].empty());
	}
	CHECK(ear.stop() == 0);
}

TEST_CASE("A sound-card read the kernel holds is refused sound-cards-timeout at its bound, holds nothing else, and "
          "ear answers afresh once it is let go",
          "[system][control][sound-cards]") {
	TempDirectory directory;
	const fs::path root = directory.path() / "host";
	const fs::path card = root / "proc" / "asound" / "card0";
	fs::create_directories(card / "pcm0p" / "sub0");
	fs::create_directories(root / "dev" / "snd");
	std::ofstream(root / "proc" / "asound" / "cards")
		<< " 0 [Held           ]: USB-Audio - Held\n                      Held at usb-1, high speed\n";
	std::ofstream(card / "pcm0p" / "sub0" / "status") << "closed\n";
	std::ofstream(root / "dev" / "snd" / "controlC0");
	std::ofstream(root / "dev" / "snd" / "pcmC0D0p");
	// Its read blocks in open() until a writer comes, as a read of a USB card's stream0 waits on the driver's lock.
	REQUIRE(::mkfifo((card / "stream0").c_str(), 0600) == 0);

	Ear ear = startEar(directory, {"--sound-card-root", root.string()});
	{
		WsClient held(ear.port());
		Rpc rpc(ear.port());
		const auto asked = std::chrono::steady_clock::now();
		held.send(R"({"jsonrpc":"2.0","id":1,"method":"soundCards.get"})");
		// The control thread is not held: another client's request is answered while the read waits.
		CHECK(rpc.call("graph.get").contains("result"));
		const json refused = json::parse(held.read());
		const auto waited = std::chrono::steady_clock::now() - asked;
		INFO(refused.dump());
		CHECK(refused["id"] == 1);
		CHECK(refused["error"]["code"] == -32000);
		CHECK(refused["error"]["data"]["code"] == "sound-cards-timeout");
		CHECK(waited >= std::chrono::milliseconds(1'900)); // its bound, 2 s, on the control thread's clock

		// The read is still held: a new request waits on it rather than starting another read behind it, and is refused
		// at its own bound.
		CHECK(rpc.call("soundCards.get")["error"]["data"]["code"] == "sound-cards-timeout");

		// Let it go: the held open() returns once a writer opens the FIFO (non-blocking: the reader is there), and stream0
		// becomes a plain file for every later read.
		const int writer = ::open((card / "stream0").c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
		REQUIRE(writer >= 0);
		std::ofstream(card / "stream0.new") << usbStream(2);
		fs::rename(card / "stream0.new", card / "stream0");
		const std::string text = usbStream(2);
		CHECK(::write(writer, text.data(), text.size()) == static_cast<ssize_t>(text.size()));
		::close(writer);

		const json answered = rpc.call("soundCards.get");
		INFO(answered.dump());
		REQUIRE(answered.contains("result"));
		CHECK(answered["result"] == json::parse(R"({"alsa": true, "cards": [{"index": 0, "id": "Held",
	  "driver": "USB-Audio", "name": "Held", "longName": "Held at usb-1, high speed", "reachable": true,
	  "playback": {"open": false, "channels": 2, "rates": [48000]}}]})"));
	} // the clients go: ear's stop waits for no close handshake
	CHECK(ear.stop() == 0);
}
