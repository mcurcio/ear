// The logs ring and the ear-wide entries (control_feed.hpp; docs/control-port.md#logs,
// docs/control-port.md#graph-diagnostics). Each line is encoded once, as it is told, and shared by every session that
// reads it: one copy for every reader, a newcomer's history and a slow reader's backlog being the same lines. Nothing
// here blocks: the lock is held only to copy, and the wake is one write to an eventfd.
#include "ear/control/control_feed.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <random>
#include <utility>

#include <nlohmann/json.hpp>

namespace ear::control {

namespace {

using nlohmann::json;

std::string dump(const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); }

std::size_t levelIndex(LogLevel level) noexcept { return static_cast<std::size_t>(level); }

std::string randomEpoch() {
	std::random_device device;
	const std::uint64_t value = (static_cast<std::uint64_t>(device()) << 32) | device();
	return std::format("{:016x}", value);
}

/// A line as the wire carries it: the record's members without its envelope and msg, with the wire's seq.
std::string encodeLine(std::uint64_t seq, const LogLine& line) {
	json out = {{"seq", seq}, {"t", line.t}, {"level", logLevelName(line.level)}, {"source", line.source}};
	if (!line.topic.empty()) out["topic"] = line.topic;
	if (line.node) out["node"] = *line.node;
	out["text"] = line.text;
	if (line.cut) out["cut"] = true;
	if (line.heldBack > 0) out["heldBack"] = line.heldBack;
	return dump(out);
}

std::string array(const std::vector<std::shared_ptr<const std::string>>& lines) {
	std::string text = "[";
	for (const auto& line : lines) {
		if (text.size() > 1) text += ',';
		text += *line;
	}
	return text + ']';
}

} // namespace

std::optional<LogLevel> logLevelNamed(std::string_view name) noexcept {
	for (const LogLevel level : {LogLevel::debug, LogLevel::info, LogLevel::warn, LogLevel::error})
		if (logLevelName(level) == name) return level;
	return std::nullopt;
}

/// One ear-wide entry as told so far.
struct ControlFeed::Kept {
	std::string code;
	std::string subject;
	std::optional<NodeName> node;
	Severity severity = Severity::warning;
	bool active = false;
	std::uint64_t open = 0; // a condition's openings not yet ended (a gone node's leaks, one each)
	std::uint64_t count = 0;
	std::string t;
	std::string msg;
	std::string detail;
	std::vector<std::pair<std::string, std::string>> fields;
	std::uint64_t version = 0;
	std::shared_ptr<const std::string> json;
	std::shared_ptr<const std::string> notification;

	void take(const GraphDiagnosticNote& note) {
		node = note.node;
		severity = note.severity;
		t = note.t;
		msg = note.msg;
		detail = note.detail;
		fields = note.fields;
	}
	void encode(std::uint64_t at) {
		version = at;
		nlohmann::json out = {{"code", code},     {"subject", subject}, {"severity", severityName(severity)},
		                      {"active", active}, {"count", count},     {"t", t},
		                      {"msg", msg}};
		for (const auto& [key, value] : fields) out[key] = nlohmann::json::parse(value);
		out["detail"] = detail;
		if (node) out["node"] = *node;
		json = std::make_shared<const std::string>(dump(out));
		notification = std::make_shared<const std::string>(
			dump({{"jsonrpc", "2.0"}, {"method", "graph.diagnostic"}, {"params", std::move(out)}}));
	}
};

ControlFeed::ControlFeed(FeedWake& wake, std::string epoch)
	: wake_(wake), epoch_(epoch.empty() ? randomEpoch() : std::move(epoch)) {}

ControlFeed::~ControlFeed() = default;

void ControlFeed::logged(const LogLine& line) {
	const std::scoped_lock lock(mutex_);
	const std::uint64_t seq = nextSeq_++;
	auto encoded = std::make_shared<const std::string>(encodeLine(seq, line));
	bytes_ += encoded->size();
	ring_.push_back({seq, line.level, std::move(encoded), dueTotal_});
	for (std::size_t at = 0; at <= levelIndex(line.level); ++at) ++dueTotal_[at];
	while (ring_.size() > ringLines || (bytes_ > ringBytes && ring_.size() > 1)) {
		bytes_ -= ring_.front().encoded->size();
		ring_.pop_front();
	}
	wake_.ring();
}

void ControlFeed::diagnosed(const GraphDiagnosticNote& note) {
	const std::scoped_lock lock(mutex_);
	auto found = std::ranges::find_if(
		kept_, [&](const auto& kept) { return kept->code == note.code && kept->subject == note.subject; });
	if (found == kept_.end()) {
		if (note.kind == GraphDiagnosticNote::Kind::ends) return; // nothing it ends: its opening was never told
		kept_.push_back(std::make_unique<Kept>(Kept{.code = note.code, .subject = note.subject}));
		found = std::prev(kept_.end());
	}
	Kept& kept = **found;
	switch (note.kind) {
	case GraphDiagnosticNote::Kind::observation:
		++kept.count;
		kept.active = false;
		break;
	case GraphDiagnosticNote::Kind::opens:
		if (kept.open++ == 0) {
			kept.active = true;
			++kept.count;
		}
		break;
	case GraphDiagnosticNote::Kind::ends:
		if (kept.open == 0 || --kept.open > 0) return; // still held open by another opening
		kept.active = false;
		break;
	}
	kept.take(note);
	kept.encode(++version_);
	wake_.ring();
}

ControlFeed::Taken ControlFeed::all(LogLevel minLevel) const {
	const std::scoped_lock lock(mutex_);
	Taken taken;
	for (const Line& line : ring_)
		if (line.level >= minLevel) taken.lines.push_back(line.encoded);
	taken.next = {nextSeq_, dueTotal_[levelIndex(minLevel)]};
	return taken;
}

ControlFeed::Taken ControlFeed::take(const Cursor& from, LogLevel minLevel, std::size_t maxLines,
                                     std::size_t maxBytes) const {
	const std::scoped_lock lock(mutex_);
	const std::size_t level = levelIndex(minLevel);
	Taken taken{.next = from};
	if (ring_.empty() || from.seq >= nextSeq_) {
		taken.next = {nextSeq_, dueTotal_[level]};
		return taken;
	}
	// Lines that left the ring before the cursor reached them: those at its level or above were due.
	std::size_t at = 0;
	if (from.seq < ring_.front().seq) {
		taken.missed = ring_.front().dueBefore[level] - from.dueBefore;
	} else {
		at = static_cast<std::size_t>(from.seq - ring_.front().seq);
	}
	std::size_t bytes = 0;
	for (; at < ring_.size(); ++at) {
		const Line& line = ring_[at];
		if (line.level < minLevel) continue;
		if (taken.lines.size() == maxLines || (!taken.lines.empty() && bytes + line.encoded->size() > maxBytes)) break;
		bytes += line.encoded->size();
		taken.lines.push_back(line.encoded);
	}
	taken.next =
		at < ring_.size() ? Cursor{ring_[at].seq, ring_[at].dueBefore[level]} : Cursor{nextSeq_, dueTotal_[level]};
	return taken;
}

ControlFeed::Entries ControlFeed::diagnostics() const {
	const std::scoped_lock lock(mutex_);
	Entries entries{.version = version_};
	for (const auto& kept : kept_)
		entries.entries.push_back({kept->version, kept->code, kept->subject, kept->json, kept->notification});
	return entries;
}

std::string encodeLogs(const std::vector<std::shared_ptr<const std::string>>& lines, std::uint64_t missed) {
	std::string params = "{\"lines\":" + array(lines);
	if (missed > 0) params += std::format(",\"missed\":{}", missed);
	return R"({"jsonrpc":"2.0","method":"logs","params":)" + params + "}}";
}

std::string encodeLogsResult(const RpcId& id, const std::string& epoch,
                             const std::vector<std::shared_ptr<const std::string>>& lines) {
	return R"({"jsonrpc":"2.0","id":)" + dump(id) + R"(,"result":{"epoch":)" + dump(epoch) +
	       ",\"lines\":" + array(lines) + "}}";
}

} // namespace ear::control
