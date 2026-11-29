// The sound-card list on the wire, feature `sound-cards` (docs/control-port.md#sound-cards): soundCards.get's answer
// and its one refusal, and the interface the control thread reads the list through. The list is the kernel's, read
// off the control thread by whoever implements SoundCardLister (main.cpp's glue over ear_pipewire's reader).
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>
#include "ear/core/timers.hpp"
namespace ear::control {
/// How long soundCards.get waits for the list before it is refused sound-cards-timeout; a later answer is dropped.
inline constexpr std::chrono::milliseconds soundCardsBound{2'000};
inline constexpr std::string_view soundCardsTimeoutCode = "sound-cards-timeout";
/// One direction of a card's device 0: `open` by any process; `channels` and `rates` only where the kernel says them
/// without opening the device.
struct SoundCardDirection {
	bool open = false;
	std::optional<std::uint32_t> channels;
	std::vector<std::uint32_t> rates;
};
struct SoundCardEntry {
	std::uint32_t index = 0;
	std::string id;
	std::string driver;
	std::string name;
	std::string longName;
	bool settable = true;
	bool reachable = false;
	std::optional<SoundCardDirection> playback;
	std::optional<SoundCardDirection> capture;
};
struct SoundCardList {
	bool alsa = false;
	std::vector<SoundCardEntry> cards;
};
/// Implemented by the composition root. Control thread: reads the list afresh, never on the control thread nor the
/// main loop, and runs `done` once on the control executor with it, never inside this call. A read the kernel holds
/// may answer late or never; the hub bounds its wait (soundCardsBound), so `done` may run after nobody waits for it.
class SoundCardLister {
public:
	virtual void list(std::move_only_function<void(SoundCardList)> done) = 0;

protected:
	~SoundCardLister() = default;
};
/// What the hub reads the list through: the lister, and the control thread's timers its 2 s bound runs on (their `due`
/// on the control thread). No lister: soundCards.get is -32601, as for a port made without it (some tests).
struct SoundCardReads {
	SoundCardLister* lister = nullptr;
	Timers* timers = nullptr;
};
/// soundCards.get's result: {"alsa", "cards"}, each card's members as docs/control-port.md#sound-cards says.
nlohmann::json encodeSoundCards(const SoundCardList& list);
} // namespace ear::control
