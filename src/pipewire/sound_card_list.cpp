// The sound cards the kernel lists (sound_card_list.hpp, docs/control-port.md#sound-cards): /proc/asound/cards for the
// cards, each card's pcm0p and pcm0c for its device 0's directions, their substreams' status for whether one is open,
// a USB card's stream0 for its channels and rates, and a stat of each device node for whether ear's own /dev/snd can
// reach it. The formats are the kernel's (sound/core/init.c's card list, sound/core/pcm.c's substream status,
// sound/usb/proc.c's stream0); nothing here opens a device.
#include "ear/pipewire/sound_card_list.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

#include "ear/core/node_status.hpp"
#include "ear/core/sound_card.hpp"

namespace ear::pipewire {
namespace {

namespace fs = std::filesystem;

/// The most of a card's texts kept (the kernel's own are at most 80 bytes); safeText cuts past it.
constexpr std::size_t textBytes = 256;
/// The most of a procfs file read: stream0 is the longest, about 1 KiB per altset.
constexpr std::size_t fileBytes = 64 * 1024;

/// The file's text, up to fileBytes, or nothing when it cannot be opened or read (a folder, a missing file, a mode
/// that refuses). A plain read: a procfs file holds no data until read, so it has no size to check first.
std::optional<std::string> readText(const fs::path& path) {
	const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOCTTY);
	if (fd < 0) return std::nullopt;
	std::string text;
	char buffer[4096];
	for (;;) {
		const ssize_t got = ::read(fd, buffer, sizeof buffer);
		if (got < 0) {
			if (errno == EINTR) continue;
			::close(fd);
			return std::nullopt;
		}
		if (got == 0) break;
		text.append(buffer, static_cast<std::size_t>(got));
		if (text.size() >= fileBytes) break;
	}
	::close(fd);
	return text;
}

std::vector<std::string_view> linesOf(std::string_view text) {
	std::vector<std::string_view> lines;
	while (!text.empty()) {
		const std::size_t end = text.find('\n');
		lines.push_back(text.substr(0, end));
		if (end == std::string_view::npos) break;
		text.remove_prefix(end + 1);
	}
	return lines;
}

std::string_view trimmed(std::string_view text) {
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
	return text;
}

std::optional<std::uint32_t> wholeNumber(std::string_view text) {
	text = trimmed(text);
	std::uint32_t value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (error != std::errc{} || end != text.data() + text.size() || text.empty()) return std::nullopt;
	return value;
}

/// A card's first line in /proc/asound/cards, "%2i [%-15s]: %s - %s" (index, id padded, driver, short name); nothing
/// for any other line.
std::optional<SeenCard> cardLine(std::string_view line) {
	const std::size_t open = line.find(" [");
	const std::size_t close = line.find("]: ");
	if (open == std::string_view::npos || close == std::string_view::npos || close < open) return std::nullopt;
	const auto index = wholeNumber(line.substr(0, open));
	if (!index) return std::nullopt;
	const std::string_view id = trimmed(line.substr(open + 2, close - open - 2));
	const std::string_view rest = line.substr(close + 3);
	const std::size_t dash = rest.find(" - ");
	if (id.empty() || dash == std::string_view::npos) return std::nullopt;
	SeenCard card;
	card.index = *index;
	card.id = safeText(id, textBytes);
	card.driver = safeText(trimmed(rest.substr(0, dash)), textBytes);
	card.name = safeText(trimmed(rest.substr(dash + 3)), textBytes);
	card.settable = card.id == id && CardId::parse(id).has_value();
	return card;
}

/// Every card the cards file lists, each with the long name on its second line. "--- no soundcards ---" and any
/// other line that is no card's first are skipped.
std::vector<SeenCard> cardsListed(std::string_view text) {
	std::vector<SeenCard> cards;
	const std::vector<std::string_view> lines = linesOf(text);
	for (std::size_t i = 0; i < lines.size(); ++i) {
		auto card = cardLine(lines[i]);
		if (!card) continue;
		if (i + 1 < lines.size() && !cardLine(lines[i + 1])) card->longName = safeText(trimmed(lines[++i]), textBytes);
		cards.push_back(std::move(*card));
	}
	return cards;
}

/// A direction of device 0 (pcm0p or pcm0c): whether any of its substreams is open. Nothing when the card has no such
/// folder.
std::optional<SeenDirection> directionOf(const fs::path& pcm) {
	std::error_code error;
	if (!fs::is_directory(pcm, error)) return std::nullopt;
	SeenDirection direction;
	for (fs::directory_iterator entries(pcm, error); !error && entries != fs::directory_iterator();
	     entries.increment(error)) {
		const std::string name = entries->path().filename().string();
		if (!name.starts_with("sub")) continue;
		// "closed" while no process holds the substream; its state and pointers while one does.
		const auto status = readText(entries->path() / "status");
		if (status && trimmed(*status) != "closed") direction.open = true;
	}
	return direction;
}

/// What a USB card's stream0 says of one direction ("Playback:" or "Capture:", each altset's "Channels: n" and
/// "Rates: a, b, c" or "Rates: a - b (continuous)"), folded into `direction`.
void readStream(std::string_view text, std::string_view section, SeenDirection& direction) {
	bool in = false;
	for (const std::string_view line : linesOf(text)) {
		if (!line.empty() && !std::isspace(static_cast<unsigned char>(line.front()))) {
			in = trimmed(line) == section;
			continue;
		}
		if (!in) continue;
		const std::string_view entry = trimmed(line);
		if (entry.starts_with("Channels:")) {
			if (const auto channels = wholeNumber(entry.substr(9)))
				direction.channels = std::max(direction.channels.value_or(0), *channels);
		} else if (entry.starts_with("Rates:") && entry.find("continuous") == std::string_view::npos) {
			std::string_view rates = entry.substr(6);
			while (!rates.empty()) {
				const std::size_t comma = rates.find(',');
				if (const auto rate = wholeNumber(rates.substr(0, comma)))
					if (std::ranges::find(direction.rates, *rate) == direction.rates.end())
						direction.rates.push_back(*rate);
				if (comma == std::string_view::npos) break;
				rates.remove_prefix(comma + 1);
			}
		}
	}
	std::ranges::sort(direction.rates);
}

bool present(const fs::path& path) {
	std::error_code error;
	return fs::exists(path, error);
}

} // namespace

SeenCards soundCardsSeen(const SoundCardRoots& roots) {
	SeenCards seen;
	std::error_code error;
	seen.alsa = fs::is_directory(roots.asound, error);
	if (!seen.alsa) return seen;
	const auto listed = readText(roots.asound / "cards");
	if (!listed) return seen;
	seen.cards = cardsListed(*listed);
	for (SeenCard& card : seen.cards) {
		const std::string n = std::to_string(card.index);
		const fs::path folder = roots.asound / ("card" + n);
		card.playback = directionOf(folder / "pcm0p");
		card.capture = directionOf(folder / "pcm0c");
		// Only a USB card has it; device 0 is its first stream (sound/usb/proc.c names stream<pcm index>).
		if (const auto stream = readText(folder / "stream0")) {
			if (card.playback) readStream(*stream, "Playback:", *card.playback);
			if (card.capture) readStream(*stream, "Capture:", *card.capture);
		}
		card.reachable = present(roots.devices / ("controlC" + n)) &&
		                 (!card.playback || present(roots.devices / ("pcmC" + n + "D0p"))) &&
		                 (!card.capture || present(roots.devices / ("pcmC" + n + "D0c")));
	}
	return seen;
}

} // namespace ear::pipewire
