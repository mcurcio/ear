// The "player" node type: audio files from the media folder, decoded and resampled by FFmpeg (docs/node-types.md#player,
// ear/nodes/player.hpp). Its spec and class are player_spec.hpp's; the decoder loop's state is decoder.hpp's.
#include "ear/nodes/player.hpp"

#include <memory>

#include "decoder.hpp"
#include "player_spec.hpp"

namespace ear::nodes::player {

Configured Player::configure(CreateOf<spec>& cx, const Checked& s) {
	const AudioFormat format = cx.format();
	// A file has no clock: the source plays its ring on the tick, and after a stall plays on from where it was, which is
	// the timing model's rule for a source with none (docs/architecture.md#the-timing-model). The ring paces the decoder.
	SourceWriter& writer = cx.attach(fromFile, SourceShape{.frames = ringFramesFor(format)});
	auto decoding = cx.state(decoder, DecoderParts{.report = node_.report(),
	                                               .writer = writer,
	                                               .self = cx.executor(decoder),
	                                               .media = cx.media(),
	                                               .format = format,
	                                               .outputs = s.get<channelsRow>(),
	                                               .settings = settingsFrom(format, s)});
	return cx.applied(passThrough(bankPair(fromFile, out)), std::move(decoding));
}

Changed Player::configure(ChangeOf<spec>& cx, const Checked&, const Checked& now) {
	cx.post(decoder,
	        [settings = settingsFrom(cx.format(), now)](Decoder& state) mutable { state.retune(std::move(settings)); });
	return cx.applied();
}

void Player::start() {
	node_.post(decoder, [](Decoder& state) { state.begin(); });
}

void Player::stop() {
	node_.post(decoder, [](Decoder& state) { state.end(); });
}

} // namespace ear::nodes::player

namespace ear::nodes {

std::unique_ptr<const NodeType> makePlayerNodeType() { return makeNodeType<player::spec, player::Player>(); }

} // namespace ear::nodes
