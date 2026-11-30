// ControlFeed (docs/control-port.md#logs, docs/control-port.md#graph-diagnostics): the ring of lines evicting by lines
// and by bytes, the wire's seq without a gap, a cursor's missed lines counted exactly, the take's bounds, and the
// ear-wide entries folded per code and subject.
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "catch2/catch.hpp"
#include "ear/control/control_feed.hpp"
#include "ear/control/session.hpp"

using namespace ear::control;
using ear::LogLevel;
using nlohmann::json;

namespace {

struct CountingWake final : FeedWake {
	int rings = 0;
	void ring() noexcept override { ++rings; }
};

LogLine line(LogLevel level, std::string text, std::string source = "stderr") {
	return {.t = "2026-11-29T10:00:00.000000Z", .level = level, .source = std::move(source), .text = std::move(text)};
}

std::vector<json> parsed(const std::vector<std::shared_ptr<const std::string>>& lines) {
	std::vector<json> out;
	for (const auto& one : lines) out.push_back(json::parse(*one));
	return out;
}

GraphDiagnosticNote note(GraphDiagnosticNote::Kind kind, std::string code, std::string msg, std::string subject = {}) {
	return {.kind = kind,
	        .code = std::move(code),
	        .subject = std::move(subject),
	        .t = "2026-11-29T10:02:11.120400Z",
	        .msg = msg,
	        .detail = msg};
}

json entry(const ControlFeed& feed, std::size_t at) {
	const auto entries = feed.diagnostics();
	REQUIRE(at < entries.entries.size());
	return json::parse(*entries.entries[at].json);
}

} // namespace

TEST_CASE("A line is encoded as the wire carries it, with the wire's own seq, and rings the wake", "[control_feed]") {
	CountingWake wake;
	ControlFeed feed(wake, "3f9c0a71d2e4b856");
	CHECK(feed.epoch() == "3f9c0a71d2e4b856");
	feed.logged({.t = "2026-11-29T10:00:02.000120Z",
	             .level = LogLevel::warn,
	             .source = "shairport-sync",
	             .topic = "stderr",
	             .node = "kitchen",
	             .text = "warning: could not set realtime priority",
	             .cut = true,
	             .heldBack = 3});
	feed.logged(line(LogLevel::info, "plain"));
	CHECK(wake.rings == 2);
	const auto all = parsed(feed.all(LogLevel::debug).lines);
	REQUIRE(all.size() == 2);
	CHECK(all[0] == json{{"seq", 1},
	                     {"t", "2026-11-29T10:00:02.000120Z"},
	                     {"level", "warn"},
	                     {"source", "shairport-sync"},
	                     {"topic", "stderr"},
	                     {"node", "kitchen"},
	                     {"text", "warning: could not set realtime priority"},
	                     {"cut", true},
	                     {"heldBack", 3}});
	CHECK(all[1] == json{{"seq", 2},
	                     {"t", "2026-11-29T10:00:00.000000Z"},
	                     {"level", "info"},
	                     {"source", "stderr"},
	                     {"text", "plain"}});
	CHECK(ControlFeed(wake).epoch().size() == 16);
}

TEST_CASE("The ring keeps the newest 500 lines and at most 256 KiB, the oldest leaving first, seq without a gap",
          "[control_feed]") {
	CountingWake wake;
	ControlFeed feed(wake);
	for (int i = 0; i < 700; ++i) feed.logged(line(LogLevel::info, std::to_string(i)));
	auto kept = parsed(feed.all(LogLevel::debug).lines);
	REQUIRE(kept.size() == ControlFeed::ringLines);
	CHECK(kept.front()["seq"] == 201);
	CHECK(kept.back()["seq"] == 700);
	for (std::size_t at = 1; at < kept.size(); ++at) CHECK(kept[at]["seq"] == kept[at - 1]["seq"].get<int>() + 1);

	// By bytes: lines of 4 KiB fill 256 KiB in about 60.
	for (int i = 0; i < 100; ++i) feed.logged(line(LogLevel::info, std::string(4096, 'x')));
	kept = parsed(feed.all(LogLevel::debug).lines);
	std::size_t bytes = 0;
	for (const auto& one : feed.all(LogLevel::debug).lines) bytes += one->size();
	CHECK(bytes <= ControlFeed::ringBytes);
	CHECK(bytes > ControlFeed::ringBytes - 4200); // no more left than one line's room
	CHECK(kept.back()["seq"] == 800);
	std::size_t big = 0;
	for (const json& one : kept) big += one["text"].get<std::string>().size() == 4096 ? 1 : 0;
	CHECK(big == ControlFeed::ringBytes / feed.all(LogLevel::debug).lines.back()->size());
}

TEST_CASE("A cursor the ring overtook counts exactly the due lines it missed, and lines below its level are neither "
          "sent nor missed",
          "[control_feed]") {
	CountingWake wake;
	ControlFeed feed(wake);
	feed.logged(line(LogLevel::warn, "seen"));
	const ControlFeed::Cursor cursor = feed.all(LogLevel::warn).next;
	CHECK(cursor.seq == 2);
	for (int i = 0; i < 180; ++i) feed.logged(line(LogLevel::warn, "due " + std::to_string(i)));
	for (int i = 0; i < 30; ++i) feed.logged(line(LogLevel::debug, "not due"));
	for (int i = 0; i < 500; ++i) feed.logged(line(LogLevel::info, "below warn"));
	const ControlFeed::Taken taken = feed.take(cursor, LogLevel::warn, logsLines, logsBytes);
	CHECK(taken.lines.empty());
	CHECK(taken.missed == 180);
	CHECK(taken.next.seq == 712);
	// The same cursor at info: the 180 warn and 10 of the info lines were missed, the debug ones never due.
	const ControlFeed::Taken atInfo = feed.take(feed.all(LogLevel::info).next, LogLevel::info, logsLines, logsBytes);
	CHECK(atInfo.lines.empty());
	ControlFeed::Cursor early{2, 1};
	const ControlFeed::Taken fromStart = feed.take(early, LogLevel::info, logsLines, logsBytes);
	CHECK(fromStart.missed == 180);
	CHECK(fromStart.lines.size() == logsLines);
	CHECK(json::parse(*fromStart.lines.front())["seq"] == 212);
	// And taking on from there misses nothing more.
	const ControlFeed::Taken next = feed.take(fromStart.next, LogLevel::info, logsLines, logsBytes);
	CHECK(next.missed == 0);
	CHECK(json::parse(*next.lines.front())["seq"] == 212 + logsLines);
}

TEST_CASE("A take holds at most 128 lines and 64 KiB, and at least one line", "[control_feed]") {
	CountingWake wake;
	ControlFeed feed(wake);
	const ControlFeed::Cursor start = feed.all(LogLevel::info).next;
	for (int i = 0; i < 40; ++i) feed.logged(line(LogLevel::info, std::string(4000, 'y')));
	const ControlFeed::Taken taken = feed.take(start, LogLevel::info, logsLines, logsBytes);
	std::size_t bytes = 0;
	for (const auto& one : taken.lines) bytes += one->size();
	CHECK(bytes <= logsBytes);
	CHECK(taken.lines.size() == 16);
	CHECK(taken.next.seq == 17);
	const ControlFeed::Taken tight = feed.take(start, LogLevel::info, logsLines, 10);
	CHECK(tight.lines.size() == 1);
}

TEST_CASE("The ear-wide entries: a stall and its resume one condition, a wedge that never ends, an observation's "
          "count, a leak per opening",
          "[control_feed]") {
	using Kind = GraphDiagnosticNote::Kind;
	CountingWake wake;
	ControlFeed feed(wake);
	CHECK(feed.diagnostics().entries.empty());
	feed.diagnosed(note(Kind::ends, "ear.main-loop-stalled", "a resume with no stall told"));
	CHECK(feed.diagnostics().entries.empty());

	auto stalled =
		note(Kind::opens, "ear.main-loop-stalled", "ear.main-loop-stalled: no main-loop heartbeat for 612 ms");
	stalled.fields = {{"ms", "612"}, {"in", "\"pw_filter_destroy desk\""}};
	feed.diagnosed(stalled);
	CHECK(entry(feed, 0) == json{{"code", "ear.main-loop-stalled"},
	                             {"subject", ""},
	                             {"severity", "warning"},
	                             {"active", true},
	                             {"count", 1},
	                             {"t", "2026-11-29T10:02:11.120400Z"},
	                             {"msg", "ear.main-loop-stalled: no main-loop heartbeat for 612 ms"},
	                             {"ms", 612},
	                             {"in", "pw_filter_destroy desk"},
	                             {"detail", "ear.main-loop-stalled: no main-loop heartbeat for 612 ms"}});
	auto resumed = note(Kind::ends, "ear.main-loop-stalled", "ear.main-loop-resumed: back after 1840 ms");
	resumed.fields = {{"ms", "1840"}};
	feed.diagnosed(resumed);
	CHECK(entry(feed, 0)["active"] == false);
	CHECK(entry(feed, 0)["count"] == 1);
	CHECK(entry(feed, 0)["ms"] == 1840);
	CHECK_FALSE(entry(feed, 0).contains("in"));
	feed.diagnosed(stalled);
	CHECK(entry(feed, 0)["count"] == 2);

	auto wedged = note(Kind::opens, "ear.data-loop-wedged", "wedged");
	wedged.severity = Severity::error;
	feed.diagnosed(wedged);
	CHECK(entry(feed, 1)["active"] == true);
	CHECK(entry(feed, 1)["severity"] == "error");

	feed.diagnosed(note(Kind::observation, "ear.graph-lost-cycles", "lost"));
	feed.diagnosed(note(Kind::observation, "ear.graph-lost-cycles", "lost again"));
	CHECK(entry(feed, 2)["count"] == 2);
	CHECK(entry(feed, 2)["active"] == false);

	// Two leaks of one gone node: active until both closed late.
	auto leak = note(Kind::opens, "ear.close-overdue", "node porch ear.close-overdue: leaked", "porch");
	leak.node = "porch";
	feed.diagnosed(leak);
	feed.diagnosed(leak);
	CHECK(entry(feed, 3)["count"] == 1);
	CHECK(entry(feed, 3)["node"] == "porch");
	auto late = note(Kind::ends, "ear.close-overdue", "node porch ear.close-late: closed", "porch");
	late.node = "porch";
	const std::uint64_t before = feed.diagnostics().version;
	feed.diagnosed(late);
	CHECK(feed.diagnostics().version == before); // one leak still open: unchanged
	CHECK(entry(feed, 3)["active"] == true);
	feed.diagnosed(late);
	CHECK(entry(feed, 3)["active"] == false);

	// Each change has its own version, and its graph.diagnostic is the entry as notification params.
	const auto entries = feed.diagnostics();
	CHECK(entries.entries[3].version == entries.version);
	const json notification = json::parse(*entries.entries[3].notification);
	CHECK(notification["method"] == "graph.diagnostic");
	CHECK(notification["params"] == entry(feed, 3));
}

TEST_CASE("logs and the subscribe answer are encoded from the lines as kept", "[control_feed]") {
	const std::vector lines{std::make_shared<const std::string>(R"({"seq":1})"),
	                        std::make_shared<const std::string>(R"({"seq":2})")};
	CHECK(json::parse(encodeLogs(lines, 0)) ==
	      json{{"jsonrpc", "2.0"}, {"method", "logs"}, {"params", {{"lines", {{{"seq", 1}}, {{"seq", 2}}}}}}});
	CHECK(json::parse(encodeLogs({}, 180))["params"] == json{{"lines", json::array()}, {"missed", 180}});
	CHECK(json::parse(encodeLogsResult(4, "3f9c0a71d2e4b856", lines)) ==
	      json{{"jsonrpc", "2.0"},
	           {"id", 4},
	           {"result", {{"epoch", "3f9c0a71d2e4b856"}, {"lines", {{{"seq", 1}}, {{"seq", 2}}}}}}});
	CHECK(logLevelNamed("warn") == LogLevel::warn);
	CHECK_FALSE(logLevelNamed("verbose"));
}
