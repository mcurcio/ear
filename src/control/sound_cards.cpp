// soundCards.get's answer on the wire (docs/control-port.md#sound-cards).
#include "ear/control/sound_cards.hpp"

namespace ear::control {
namespace {

using nlohmann::json;

json encodeDirection(const SoundCardDirection& direction) {
	json out = {{"open", direction.open}};
	if (direction.channels) out["channels"] = *direction.channels;
	if (!direction.rates.empty()) out["rates"] = direction.rates;
	return out;
}

} // namespace

json encodeSoundCards(const SoundCardList& list) {
	json cards = json::array();
	for (const SoundCardEntry& card : list.cards) {
		json out = {{"index", card.index},       {"id", card.id},
		            {"driver", card.driver},     {"name", card.name},
		            {"longName", card.longName}, {"reachable", card.reachable}};
		if (!card.settable) out["settable"] = false;
		if (card.playback) out["playback"] = encodeDirection(*card.playback);
		if (card.capture) out["capture"] = encodeDirection(*card.capture);
		cards.push_back(std::move(out));
	}
	return {{"alsa", list.alsa}, {"cards", std::move(cards)}};
}

} // namespace ear::control
