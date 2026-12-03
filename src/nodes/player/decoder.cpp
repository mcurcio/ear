#include "decoder.hpp"

#include <chrono>
#include <cmath>
#include <utility>

namespace ear::nodes::player {
namespace {

using namespace std::chrono_literals;

constexpr std::uint32_t kBlockFrames = 1024;
/// How long one write waits for room: short, so an action posted behind the pump waits at most this long.
constexpr std::chrono::milliseconds kWritePatience = 20ms;
constexpr std::chrono::milliseconds kPositionPeriod = 250ms;
/// After a write the full ring took nothing of, the pump looks again this much later, by a timer: so it never spins on a
/// ring whose block does not drain (a host that does not tick, a test that runs no cycle).
constexpr std::chrono::milliseconds kFullRetry = 5ms;

} // namespace

Decoder::Decoder(DecoderParts parts)
	: report_(parts.report), writer_(parts.writer), self_(parts.self), media_(parts.media), format_(parts.format),
	  outputs_(parts.outputs), settings_(std::move(parts.settings)),
	  programme_(
		  *this, *this,
		  ProgrammeShape{.rate = format_.rate.hz(), .outputs = outputs_, .crossfadeFrames = settings_.crossfadeFrames}),
	  block_(static_cast<std::size_t>(kBlockFrames) * outputs_) {
	programme_.setLoop(settings_.loop);
	positionTimer_ = self_.every(kPositionPeriod, [this] { reportPosition(); });
}

Decoder::~Decoder() = default;

void Decoder::begin() {
	running_ = true;
	paused_ = false;
	failed_ = false;
	blockFrames_ = blockAt_ = 0;
	programme_.restart();
	schedule();
}

void Decoder::end() { running_ = false; }

void Decoder::retune(PlayerSettings now) {
	programme_.setLoop(now.loop);
	programme_.setCrossfade(now.crossfadeFrames);
	const bool moved = now.path != settings_.path;
	settings_ = std::move(now);
	if (!moved) return;
	cut();
	failed_ = false;
	programme_.restart();
	if (running_) schedule();
}

std::expected<void, std::string> Decoder::act(Invoked<actions::next>, const CheckedOf<actions::nextArgs>&) {
	if (programme_.next()) cut();
	schedule();
	return {};
}

std::expected<void, std::string> Decoder::act(Invoked<actions::previous>, const CheckedOf<actions::previousArgs>&) {
	if (programme_.previous()) cut();
	schedule();
	return {};
}

std::expected<void, std::string> Decoder::act(Invoked<actions::pause>, const CheckedOf<actions::pauseArgs>&) {
	if (paused_) return {};
	paused_ = true;
	report_.set<fields::state>(fields::state("paused"));
	writer_.idle(0ms); // what the ring holds plays out; then silence, which is no shortfall
	return {};
}

std::expected<void, std::string> Decoder::act(Invoked<actions::resume>, const CheckedOf<actions::resumeArgs>&) {
	if (!paused_) return {};
	paused_ = false;
	if (programme_.current()) report_.set<fields::state>(fields::state("playing"));
	schedule();
	return {};
}

std::expected<void, std::string> Decoder::act(Invoked<actions::seek>, const CheckedOf<actions::seekArgs>& args) {
	if (auto moved = programme_.seek(args.get<actions::secondsRow>()); !moved) return moved;
	cut();
	schedule();
	return {};
}

std::expected<std::vector<std::string>, std::string> Decoder::list() {
	auto listed = media_.list(settings_.path);
	if (!listed) return std::unexpected("cannot read " + settings_.path + ": " + listed.error());
	if (!listed->folder) return std::move(listed->files);
	return orderedTracks(std::move(listed->files));
}

std::expected<std::unique_ptr<Track>, std::string> Decoder::open(const std::string& name) {
	auto fd = media_.open(name);
	if (!fd) return std::unexpected(std::move(fd.error()));
	return Track::open(*fd, format_.rate.hz());
}

void Decoder::started(const std::string& name, std::size_t index, std::size_t count, std::uint32_t sourceRate) {
	report_.set<fields::track>(name);
	report_.set<fields::index>(static_cast<std::int64_t>(index + 1));
	report_.set<fields::count>(static_cast<std::int64_t>(count));
	report_.set<fields::rate>(static_cast<std::int64_t>(sourceRate));
	if (paused_) report_.set<fields::state>(fields::state("paused"));
	else report_.set<fields::state>(fields::state("playing"));
	report_.raise<events::trackStarted>(std::string_view(name));
}

void Decoder::skipped(const std::string& name, const std::string& why) {
	report_.raise<events::trackSkipped>(std::string_view(name), std::string_view(why));
}

void Decoder::dropsChannels(const std::string& name, std::uint32_t channels, std::uint32_t outputs) {
	report_.raise<events::channelsDropped>(std::string_view(name), static_cast<std::int64_t>(channels),
	                                       static_cast<std::int64_t>(outputs));
}

void Decoder::ended(bool empty) {
	report_.set<fields::track>(std::string());
	report_.set<fields::index>(0);
	report_.set<fields::rate>(0);
	report_.set<fields::position>(0.0);
	lastPosition_ = 0.0;
	if (empty) {
		report_.set<fields::count>(0);
		report_.set<fields::state>(fields::state("empty"));
		return;
	}
	report_.set<fields::state>(fields::state("ended"));
	report_.raise<events::listEnded>();
}

void Decoder::schedule() {
	if (posted_ || !running_ || paused_ || failed_) return;
	posted_ = true;
	self_.post([this] { pump(); });
}

void Decoder::pump() {
	posted_ = false;
	if (!running_ || paused_ || failed_ || writer_.closed()) return;
	if (blockAt_ == blockFrames_) {
		auto rendered = programme_.render(block_, kBlockFrames);
		if (!rendered) {
			failed_ = true;
			report_.handle().lost(rendered.error());
			return;
		}
		blockFrames_ = *rendered;
		blockAt_ = 0;
		if (blockFrames_ == 0) {
			writer_.idle(0ms); // the list ended: silence from here is no shortfall
			return;
		}
	}
	const std::span<const float> rest(block_.data() + static_cast<std::size_t>(blockAt_) * outputs_,
	                                  static_cast<std::size_t>(blockFrames_ - blockAt_) * outputs_);
	const std::uint32_t taken = writer_.write(rest, blockFrames_ - blockAt_, kWritePatience);
	blockAt_ += taken;
	if (taken > 0) {
		schedule();
		return;
	}
	// The timer only posts: the pump that arms the next one is then never its handler.
	retry_ = self_.after(kFullRetry, [this] { schedule(); });
}

void Decoder::cut() {
	writer_.clear();
	blockFrames_ = blockAt_ = 0;
}

void Decoder::reportPosition() {
	const double now = programme_.position().value_or(0.0);
	const double shown = std::floor(now * 10.0) / 10.0;
	if (shown == lastPosition_) return;
	lastPosition_ = shown;
	report_.set<fields::position>(std::min(shown, 1.0e7));
}

} // namespace ear::nodes::player
