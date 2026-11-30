// The sound cards the kernel lists, as the control port's soundCards.get answers them (docs/control-port.md#sound-cards):
// read from procfs and /dev/snd, never by opening a device, with no PipeWire call and no alsa-lib. Its home is beside
// AlsaSoundCards (sound_cards.hpp), the one home of which device ear opens (hw:CARD=<id>,DEV=0), so a card's
// directions here are its PCM device 0's.
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
namespace ear::pipewire {
/// Where the list is read: ALSA's procfs folder and the device folder. The defaults are the host's; another pair is
/// a test seam (a fake tree under a temporary folder, docs/testing.md#a-fake-sound-card-tree).
struct SoundCardRoots {
	std::filesystem::path asound = "/proc/asound";
	std::filesystem::path devices = "/dev/snd";
};
/// One direction of a card's PCM device 0. `open`: a substream's status is not "closed" (a status that cannot be read
/// counts as closed). `channels` (the most across its altsets) and `rates` (every discrete rate across them, ascending)
/// only where the kernel says them without opening the device: a USB card's stream0. A continuous range adds no rate.
struct SeenDirection {
	bool open = false;
	std::optional<std::uint32_t> channels;
	std::vector<std::uint32_t> rates;
};
/// One card as /proc/asound/cards lists it. `driver`, `name` and `longName` made safe as a status text is (safeText);
/// `settable`: CardId takes `id`; `reachable`: the device folder holds controlC<n> and each listed direction's
/// pcmC<n>D0p or pcmC<n>D0c.
struct SeenCard {
	std::uint32_t index = 0;
	std::string id;
	std::string driver;
	std::string name;
	std::string longName;
	bool settable = true;
	bool reachable = false;
	std::optional<SeenDirection> playback;
	std::optional<SeenDirection> capture;
};
/// `alsa`: the procfs folder exists (the kernel has ALSA loaded); `cards` in the order the cards file lists them.
struct SeenCards {
	bool alsa = false;
	std::vector<SeenCard> cards;
};
/// Reads the list afresh. Any thread but the main loop and the control thread: a read of a USB card's stream0 or of a
/// substream's status waits on the driver's locks, which a card mid-open or mid-close holds across USB control
/// transfers (seconds on a card that stops answering), so its caller runs it on a thread of its own
/// (docs/architecture.md#threads). Never throws on what it reads: a file it cannot read gives what it would without it,
/// a line of the cards file it cannot parse is skipped.
SeenCards soundCardsSeen(const SoundCardRoots& roots = {});
} // namespace ear::pipewire
