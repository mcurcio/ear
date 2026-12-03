// The decoder loop's state (docs/node-types.md#player): the media folder and FFmpeg as the programme's Library, the
// status and events as its Listener, and the pump that renders the programme into the source. Every member function
// runs on the decoder loop, one handler at a time, so it holds no lock.
#pragma once
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "player_spec.hpp"
#include "programme.hpp"

namespace ear::nodes::player {

struct DecoderParts {
	Report<spec> report;  // the configuration's: its status, events and losses
	SourceWriter& writer; // the source's, written by the pump
	Loop& self;           // the decoder loop: the pump reposts itself on it
	MediaFolder& media;   // ear's, for its whole life
	AudioFormat format;
	std::uint32_t outputs;
	PlayerSettings settings;
};

class Decoder final : Library, Listener {
public:
	/// Made in configure: no I/O; the position timer is staged until the node is configured.
	explicit Decoder(DecoderParts parts);
	~Decoder();
	Decoder(const Decoder&) = delete;
	Decoder& operator=(const Decoder&) = delete;

	/// A start: the list from its top, playing.
	void begin();
	/// A stop: no more writes; the source drops what its ring holds.
	void end();
	/// A change in place: a new path plays its list from the top; `loop` and the crossfade from the next change of
	/// track.
	void retune(PlayerSettings now);

	std::expected<void, std::string> act(Invoked<actions::next>, const CheckedOf<actions::nextArgs>&);
	std::expected<void, std::string> act(Invoked<actions::previous>, const CheckedOf<actions::previousArgs>&);
	std::expected<void, std::string> act(Invoked<actions::pause>, const CheckedOf<actions::pauseArgs>&);
	std::expected<void, std::string> act(Invoked<actions::resume>, const CheckedOf<actions::resumeArgs>&);
	std::expected<void, std::string> act(Invoked<actions::seek>, const CheckedOf<actions::seekArgs>& args);

private:
	std::expected<std::vector<std::string>, std::string> list() override;
	std::expected<std::unique_ptr<Track>, std::string> open(const std::string& name) override;
	void started(const std::string& name, std::size_t index, std::size_t count, std::uint32_t sourceRate) override;
	void skipped(const std::string& name, const std::string& why) override;
	void dropsChannels(const std::string& name, std::uint32_t channels, std::uint32_t outputs) override;
	void ended(bool empty) override;

	/// Posts the pump unless it is posted already.
	void schedule();
	/// One block rendered (or what the last one left) written into the source, then posted again while playing.
	void pump();
	/// What the ring holds and the block not yet written are dropped: a cut (next, previous or seek without a
	/// crossfade, a new path).
	void cut();
	void reportPosition();

	Report<spec> report_;
	SourceWriter& writer_;
	Loop& self_;
	MediaFolder& media_;
	AudioFormat format_;
	std::uint32_t outputs_;
	PlayerSettings settings_;
	Programme programme_;
	std::vector<float> block_;
	std::uint32_t blockFrames_ = 0;
	std::uint32_t blockAt_ = 0;
	bool running_ = false;
	bool paused_ = false;
	bool posted_ = false;
	bool failed_ = false;
	double lastPosition_ = -1.0;
	std::unique_ptr<Timer> positionTimer_;
	std::unique_ptr<Timer> retry_;
};

} // namespace ear::nodes::player
