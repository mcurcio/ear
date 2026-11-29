// soundCardsSeen over fake trees (docs/control-port.md#sound-cards): a /proc/asound and a /dev/snd written under a
// temporary folder in the kernel's own formats (sound/core/init.c's card list, sound/core/pcm.c's substream status,
// sound/usb/proc.c's stream0), so the parsing is proven on any host, whatever cards it has.
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "catch2/catch.hpp"
#include "ear/pipewire/sound_card_list.hpp"
#include "temp_folder.hpp"

namespace {

namespace fs = std::filesystem;
using ear::pipewire::SeenCard;
using ear::pipewire::SeenCards;
using ear::pipewire::SoundCardRoots;
using ear::pipewire::soundCardsSeen;

void write(const fs::path& path, std::string_view text) {
	fs::create_directories(path.parent_path());
	std::ofstream file(path);
	REQUIRE(file);
	file << text;
}

/// A fake host: <folder>/proc/asound and <folder>/dev/snd.
struct Host {
	ear::test::TempFolder folder{"sound-cards"};
	SoundCardRoots roots{folder.path() / "proc" / "asound", folder.path() / "dev" / "snd"};
	Host() {
		fs::create_directories(roots.asound);
		fs::create_directories(roots.devices);
	}
	void cards(std::string_view text) const { write(roots.asound / "cards", text); }
	/// Device 0's substream `sub` in `pcm` (pcm0p or pcm0c) of card `n`, with its status.
	void substream(int n, std::string_view pcm, int sub, std::string_view status) const {
		write(roots.asound / ("card" + std::to_string(n)) / pcm / ("sub" + std::to_string(sub)) / "status", status);
	}
	void file(std::string_view relative, std::string_view text = "") const { write(roots.asound / relative, text); }
	void device(std::string_view name) const { write(roots.devices / name, ""); }
	SeenCards seen() const { return soundCardsSeen(roots); }
};

constexpr std::string_view twoCards = " 0 [PCH            ]: HDA-Intel - HDA Intel PCH\n"
									  "                      HDA Intel PCH at 0xf7f10000 irq 32\n"
									  " 1 [D24Ao          ]: USB-Audio - MOTU 24Ao\n"
									  "                      MOTU 24Ao at usb-0000:00:14.0-7, high speed\n";

/// sound/usb/proc.c's stream0: playback of two altsets (8 channels at 44.1 and 48 kHz; 24 at 48 and 96 kHz), capture
/// of one, continuous.
constexpr std::string_view usbStream = "MOTU 24Ao at usb-0000:00:14.0-7, high speed : USB Audio\n"
									   "\n"
									   "Playback:\n"
									   "  Status: Stop\n"
									   "  Interface 1\n"
									   "    Altset 1\n"
									   "    Format: S24_3LE\n"
									   "    Channels: 8\n"
									   "    Endpoint: 0x01 (1 OUT) (ASYNC)\n"
									   "    Rates: 44100, 48000\n"
									   "    Data packet interval: 125 us\n"
									   "    Bits: 24\n"
									   "  Interface 1\n"
									   "    Altset 2\n"
									   "    Format: S24_3LE\n"
									   "    Channels: 24\n"
									   "    Endpoint: 0x01 (1 OUT) (ASYNC)\n"
									   "    Rates: 48000, 96000\n"
									   "    Bits: 24\n"
									   "\n"
									   "Capture:\n"
									   "  Status: Stop\n"
									   "  Interface 2\n"
									   "    Altset 1\n"
									   "    Format: S24_3LE\n"
									   "    Channels: 2\n"
									   "    Endpoint: 0x82 (2 IN) (ASYNC)\n"
									   "    Rates: 8000 - 192000 (continuous)\n"
									   "    Bits: 24\n";

const SeenCard& card(const SeenCards& seen, std::string_view id) {
	for (const SeenCard& one : seen.cards)
		if (one.id == id) return one;
	FAIL("no card " << id);
	throw;
}

} // namespace

TEST_CASE("Two cards: each as the cards file lists it, a USB card's channels and rates from its stream0, an HDA card's "
          "absent",
          "[sound-card-list]") {
	Host host;
	host.cards(twoCards);
	host.substream(0, "pcm0p", 0, "closed\n");
	host.substream(0, "pcm0c", 0, "closed\n");
	host.substream(1, "pcm0p", 0, "closed\n");
	host.substream(1, "pcm0c", 0, "closed\n");
	host.file("card1/stream0", usbStream);
	for (const std::string_view name : {"controlC0", "pcmC0D0p", "pcmC0D0c", "controlC1", "pcmC1D0p", "pcmC1D0c"})
		host.device(name);

	const SeenCards seen = host.seen();
	CHECK(seen.alsa);
	REQUIRE(seen.cards.size() == 2);
	CHECK(seen.cards[0].id == "PCH"); // the cards file's order
	CHECK(seen.cards[1].id == "D24Ao");

	const SeenCard& pch = seen.cards[0];
	CHECK(pch.index == 0);
	CHECK(pch.driver == "HDA-Intel");
	CHECK(pch.name == "HDA Intel PCH");
	CHECK(pch.longName == "HDA Intel PCH at 0xf7f10000 irq 32");
	CHECK(pch.settable);
	CHECK(pch.reachable);
	REQUIRE(pch.playback);
	CHECK_FALSE(pch.playback->open);
	CHECK_FALSE(pch.playback->channels); // no stream0: nothing said without opening the device
	CHECK(pch.playback->rates.empty());
	REQUIRE(pch.capture);

	const SeenCard& motu = seen.cards[1];
	CHECK(motu.index == 1);
	CHECK(motu.driver == "USB-Audio");
	CHECK(motu.name == "MOTU 24Ao");
	CHECK(motu.longName == "MOTU 24Ao at usb-0000:00:14.0-7, high speed");
	REQUIRE(motu.playback);
	CHECK(motu.playback->channels == 24u); // the most across its altsets
	CHECK(motu.playback->rates == std::vector<std::uint32_t>{44100, 48000, 96000});
	REQUIRE(motu.capture);
	CHECK(motu.capture->channels == 2u);
	CHECK(motu.capture->rates.empty()); // a continuous range adds no rate
}

TEST_CASE("A card with playback only lists no capture, and is reachable without a capture node", "[sound-card-list]") {
	Host host;
	host.cards(" 0 [Out            ]: USB-Audio - Out\n                      Out at usb-1, full speed\n");
	host.substream(0, "pcm0p", 0, "closed\n");
	host.device("controlC0");
	host.device("pcmC0D0p");
	const SeenCards seen = host.seen();
	REQUIRE(seen.cards.size() == 1);
	CHECK(seen.cards[0].playback);
	CHECK_FALSE(seen.cards[0].capture);
	CHECK(seen.cards[0].reachable);
}

TEST_CASE("A substream whose status is not closed makes its direction open, by any process", "[sound-card-list]") {
	Host host;
	host.cards(twoCards);
	host.substream(0, "pcm0p", 0, "closed\n");
	host.substream(0, "pcm0p", 1, "state: RUNNING\nowner_pid   : 4242\ntrigger_time: 1.000\n");
	host.substream(0, "pcm0c", 0, "closed\n");
	const SeenCards seen = host.seen();
	REQUIRE(card(seen, "PCH").playback);
	CHECK(card(seen, "PCH").playback->open);
	CHECK_FALSE(card(seen, "PCH").capture->open);
}

TEST_CASE("A card whose device nodes ear's /dev/snd lacks is listed unreachable", "[sound-card-list]") {
	Host host;
	host.cards(twoCards);
	host.substream(0, "pcm0p", 0, "closed\n");
	host.substream(1, "pcm0p", 0, "closed\n");
	host.substream(1, "pcm0c", 0, "closed\n");
	host.device("controlC0");
	host.device("pcmC0D0p");
	host.device("controlC1"); // the card came on after the container started: its PCM nodes are not here
	host.device("pcmC1D0p");
	const SeenCards seen = host.seen();
	CHECK(card(seen, "PCH").reachable);
	CHECK_FALSE(card(seen, "D24Ao").reachable); // pcmC1D0c is missing
}

TEST_CASE("No /proc/asound: no ALSA, no cards", "[sound-card-list]") {
	ear::test::TempFolder folder{"sound-cards"};
	const SeenCards seen = soundCardsSeen({folder.path() / "proc" / "asound", folder.path() / "dev" / "snd"});
	CHECK_FALSE(seen.alsa);
	CHECK(seen.cards.empty());
}

TEST_CASE("ALSA with no cards, and a malformed line skipped", "[sound-card-list]") {
	Host host;
	host.cards("--- no soundcards ---\n");
	CHECK(host.seen().alsa);
	CHECK(host.seen().cards.empty());

	host.cards(" x [Bad            ]: no index\n"
	           " 0 [PCH            ]: HDA-Intel - HDA Intel PCH\n"
	           "                      HDA Intel PCH at 0xf7f10000 irq 32\n"
	           " 1 [NoDash         ]: USB-Audio\n"
	           " 2 [Last           ]: USB-Audio - Last\n");
	const SeenCards seen = host.seen();
	REQUIRE(seen.cards.size() == 2);
	CHECK(seen.cards[0].id == "PCH");
	CHECK(seen.cards[0].longName == "HDA Intel PCH at 0xf7f10000 irq 32");
	CHECK(seen.cards[1].id == "Last");
	CHECK(seen.cards[1].longName.empty()); // its second line missing
	CHECK_FALSE(seen.cards[1].playback);
	CHECK_FALSE(seen.cards[1].capture);
	CHECK_FALSE(seen.cards[1].reachable); // no controlC2
}

TEST_CASE("An unreadable file gives what the list would say without it", "[sound-card-list]") {
	Host host;
	host.cards(twoCards);
	host.substream(1, "pcm0p", 0, "closed\n");
	// A folder where a file should be: open succeeds, its read fails (EISDIR), on any host and as any user.
	fs::create_directories(host.roots.asound / "card1" / "stream0");
	fs::create_directories(host.roots.asound / "card1" / "pcm0p" / "sub1" / "status");
	const SeenCards seen = host.seen();
	REQUIRE(card(seen, "D24Ao").playback);
	CHECK_FALSE(card(seen, "D24Ao").playback->open);     // a status it cannot read counts as closed
	CHECK_FALSE(card(seen, "D24Ao").playback->channels); // and a stream0 it cannot read says nothing

	SECTION("an unreadable cards file lists none") {
		fs::remove(host.roots.asound / "cards");
		fs::create_directories(host.roots.asound / "cards");
		CHECK(host.seen().alsa);
		CHECK(host.seen().cards.empty());
	}
}

TEST_CASE("An id CardId refuses is listed, marked not settable, and every text made safe", "[sound-card-list]") {
	Host host;
	host.cards(" 0 [my.card        ]: USB-Audio - A\tname\x01\n                      long\x7f name\n");
	const SeenCards seen = host.seen();
	REQUIRE(seen.cards.size() == 1);
	CHECK(seen.cards[0].id == "my.card");
	CHECK_FALSE(seen.cards[0].settable);
	CHECK(seen.cards[0].name == "A name\xEF\xBF\xBD");
	CHECK(seen.cards[0].longName == "long\xEF\xBF\xBD name");
}
