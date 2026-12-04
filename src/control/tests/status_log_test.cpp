// The one encoder of standard output (docs/output-records.md): every kind of record, byte for byte
// against test/protocol/output-records.json, and what it does with a full queue, bad text and many threads.
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "catch2/catch.hpp"
#include "ear/control/status_log.hpp"

using namespace ear::control;
using Json = nlohmann::json;

namespace {

/// Keeps every line offered, and refuses the ones it is told to (a full queue).
struct Lines final : OutputLines {
	std::vector<std::string> kept;
	int refuseNext = 0;
	bool offer(std::string line) override {
		if (refuseNext > 0) {
			--refuseNext;
			return false;
		}
		kept.push_back(std::move(line));
		return true;
	}
};

/// 2026-11-07T17:42:03.512094Z, and a few nanoseconds the record does not show.
std::chrono::system_clock::time_point fixedTime() {
	using namespace std::chrono;
	return sys_days{year{2026} / 11 / 7} + 17h + 42min + 3s + 512094us + 999ns;
}

/// A node diagnostic as NodeHost tells one: an observation seen once, unless said otherwise.
ear::NodeDiagnostic said(std::string_view code, std::string detail, std::span<const ear::DiagnosticField> fields = {},
                         std::string subject = {}, bool active = false, std::uint64_t count = 1) {
	return {.code = code,
	        .subject = std::move(subject),
	        .condition = active,
	        .active = active,
	        .count = count,
	        .detail = std::move(detail),
	        .fields = {fields.begin(), fields.end()}};
}

/// The pace clock, moved by hand.
std::chrono::steady_clock::time_point paceNow{};
std::chrono::steady_clock::time_point pacedTime() { return paceNow; }

std::string fixtureText() {
	std::ifstream file(EAR_PROTOCOL_DIR "/output-records.json");
	return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

Json fixture() { return Json::parse(fixtureText()); }

/// Every key of each object a SAX parse captures, in document order (the vendored nlohmann/json sorts its own keys,
/// so this is how a test sees the order a record's fields are written in). With `recordsOnly`, one list per fixture
/// record (the object under each entry's "record"); otherwise one list for the whole text.
struct KeyOrder : nlohmann::json_sax<Json> {
	explicit KeyOrder(bool recordsOnly) : recordsOnly_(recordsOnly) {
		if (!recordsOnly) lists.emplace_back();
	}
	std::vector<std::vector<std::string>> lists;
	bool null() override { return true; }
	bool boolean(bool) override { return true; }
	bool number_integer(number_integer_t) override { return true; }
	bool number_unsigned(number_unsigned_t) override { return true; }
	bool number_float(number_float_t, const string_t&) override { return true; }
	bool string(string_t&) override { return true; }
	bool start_object(std::size_t) override {
		++depth_;
		if (recordsOnly_ && pendingRecord_) {
			pendingRecord_ = false;
			capturingFrom_ = depth_;
			lists.emplace_back();
		}
		return true;
	}
	bool key(string_t& key) override {
		if (!recordsOnly_ || capturingFrom_ > 0) lists.back().push_back(key);
		else if (depth_ == 2 && key == "record") pendingRecord_ = true;
		return true;
	}
	bool end_object() override {
		if (depth_ == capturingFrom_) capturingFrom_ = 0;
		--depth_;
		return true;
	}
	bool start_array(std::size_t) override { return true; }
	bool end_array() override { return true; }
	bool parse_error(std::size_t, const std::string&, const nlohmann::detail::exception&) override { return false; }

private:
	bool recordsOnly_;
	int depth_ = 0;
	int capturingFrom_ = 0;
	bool pendingRecord_ = false;
};

std::vector<std::vector<std::string>> keyOrders(const std::string& text, bool recordsOnly) {
	KeyOrder order(recordsOnly);
	REQUIRE(Json::sax_parse(text, &order));
	return order.lists;
}

/// A node's health in one phase, as NodeHost tells it.
ear::NodeHealth health(const std::string& node, ear::NodePhase phase, std::optional<ear::NodeCause> cause = {},
                       std::optional<ear::FailureReason> reason = {}, std::vector<ear::WaitingFor> waits = {}) {
	ear::NodeHealth told{node, ear::stateOf(phase), std::move(reason), phase};
	told.cause = std::move(cause);
	told.waitingFor = std::move(waits);
	return told;
}

/// A node reconfiguring: the keys its change applies, and those next.
ear::NodeHealth changing(const std::string& node, std::vector<std::string> keys, std::vector<std::string> next = {}) {
	ear::NodeHealth told = health(node, ear::NodePhase::reconfiguring);
	told.keys = std::move(keys);
	told.next = std::move(next);
	return told;
}

ear::NodeCause cause(ear::NodeCause::Kind kind, std::vector<std::string> keys = {}) {
	return {kind, std::nullopt, keys};
}

ear::NodeCause restarting(ear::NodeCause::Kind kind, std::vector<std::string> keys = {}) {
	return {ear::NodeCause::Kind::restarting, kind, std::move(keys)};
}

GraphFile file(std::string version, std::optional<std::string> running) {
	return GraphFile{std::move(version), "text", {}, std::move(running), std::nullopt, {}, std::nullopt};
}

/// The fixture's records, made in its order.
std::vector<std::function<void(StatusLog&, Lines&)>> fixtureCalls() {
	using ear::FailureReason;
	using ear::NodePhase;
	using ear::RouteMatch;
	using Kind = ear::NodeCause::Kind;
	GraphFile everything = file("v9", std::nullopt);
	everything.diagnostics = {
		Diagnostic{Severity::error, "E2001", "unexpected token: \"}\"", TextPlace{9, 34}},
		Diagnostic{Severity::warning, "W3005", "nothing matched", TextPlace{10, 1}},
	};
	everything.refusal = Refusal{ear::UnknownPort{{"rec", "FX"}}, TextPlace{14, 1}};
	everything.pendingRestart = {FormatKey::graphFrequency, FormatKey::blockSize};
	everything.writeFailed = "ear.conf: No space left on device";
	const ear::Route toRec{{"noise", "noise.mono"}, {"rec", "record.left"}};
	const ear::Route toDesk{{"noise", "noise.mono"}, {"desk", "play.1"}};
	return {
		[](StatusLog& log, Lines&) { log.engineScheduling(true, "SCHED_FIFO 88"); },
		[](StatusLog& log, Lines&) { log.engineScheduling(false, "SCHED_OTHER"); },
		[](StatusLog& log, Lines&) { log.controlListening("127.0.0.1", 7777); },
		[](StatusLog& log, Lines&) { log.nodeChanged(health("desk", NodePhase::added)); },
		[](StatusLog& log, Lines&) {
			log.nodeChanged(
				health("desk", NodePhase::failed, {}, FailureReason{FailureReason::Code::engineRefused, "card lost"}));
		},
		[](StatusLog& log, Lines&) { log.nodeGone("rec", 0); },
		[](StatusLog& log, Lines&) { log.nodeSays("rec", "write-short rec.wav: No space left on device"); },
		[toRec](StatusLog& log, Lines&) { log.routeChanged({toRec, RouteMatch::linked, ""}); },
		[toDesk](StatusLog& log, Lines&) { log.routeChanged({toDesk, RouteMatch::refused, "link failed"}); },
		[](StatusLog& log, Lines&) { log.graphFileChanged({file("v2", "v2"), FileChangeCause::edit, 0}); },
		[everything](StatusLog& log, Lines&) { log.graphFileChanged({everything, FileChangeCause::disk, 2}); },
		[](StatusLog& log, Lines&) { log.graphFileWritten("v7"); },
		[](StatusLog& log, Lines&) { log.graphFileWriteFailed("ear.conf: No space left on device"); },
		[](StatusLog& log, Lines&) {
			log.log({.level = ear::LogLevel::warn,
		             .source = "stderr",
		             .text = "W sendspin.client: \x1b[1mtime\x1b[0m skew"});
		},
		[](StatusLog& log, Lines&) {
			log.log({.level = ear::LogLevel::error,
		             .source = "pipewire",
		             .text = "'hw:Pro24': playback open failed: No such file or directory",
		             .topic = "spa.alsa"});
		},
		[](StatusLog& log, Lines&) {
			log.log({.level = ear::LogLevel::info,
		             .source = "sendspin",
		             .text = "key file narrowed",
		             .node = "kitchen",
		             .cut = true});
		},
		[](StatusLog& log, Lines&) { log.exiting(1, "control port: cannot bind 0.0.0.0:7777: Address in use"); },
		[](StatusLog& log, Lines& lines) {
			lines.refuseNext = 1;
			log.nodeChanged(health("desk", NodePhase::stopping, cause(Kind::stop))); // dropped: seq 18 never appears
			log.nodeChanged(health("desk", NodePhase::running));
		},
		[](StatusLog& log, Lines& lines) {
			// A flood from one source: StatusLog::logBurst pass (seq 20 to 51, not the fixture's, so set aside), the
			// rest are held back, and a second later the next passes and counts them.
			const std::size_t before = lines.kept.size();
			for (int i = 0; i < StatusLog::logBurst + 9; ++i)
				log.log({.level = ear::LogLevel::error, .source = "alsa-lib", .text = "flood"});
			REQUIRE(lines.kept.size() == before + StatusLog::logBurst);
			lines.kept.resize(before);
			paceNow += std::chrono::seconds(1);
			log.log({.level = ear::LogLevel::error,
		             .source = "alsa-lib",
		             .text = "pcm.c:2664:(snd_pcm_open_noupdate) Unknown PCM hw:Pro24"});
		},
		[](StatusLog& log, Lines&) {
			log.nodeDiagnostic("kitchen",
		                       said("ear.close-overdue", "its run did not close within 10 s, so it was leaked", {}));
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"ms", 100}};
			log.nodeDiagnostic(
				"desk", said("ear.fade-unacknowledged",
		                     "the fade before its silence was not acknowledged within 100 ms, so the silence was "
		                     "taken unfaded",
		                     fields));
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"ms", 5000}};
			log.nodeDiagnostic("desk", said("ear.barrier-overdue",
		                                    "a barrier posted to the data loop did not complete within 5000 ms, so its "
		                                    "configuration and block are leaked",
		                                    fields));
		},
		[](StatusLog& log, Lines&) {
			log.engineDiagnostic({"ear.data-loop-wedged",
		                          "node desk's barrier did not complete within 5000 ms: the data loop runs no invoke, "
		                          "so no further engine change is applied; restart ear to recover",
		                          {ear::DiagnosticField{"ms", 5000}}});
		},
		[](StatusLog& log, Lines&) { log.mainLoopStalled(612, "pw_filter_destroy desk"); },
		[](StatusLog& log, Lines&) { log.mainLoopStalled(503, ""); },
		[](StatusLog& log, Lines&) { log.mainLoopResumed(1840); },
		// The lifecycle's records (docs/output-records.md#node), one per row of the lifecycle and per cause.kind: a record when
		// the state changes, `starting: <cause>` for configuring after a restart, a retry or an enable, and none for
		// the colour's other phases (configured, starting) or a change of the other members alone.
		[](StatusLog& log, Lines&) {
			log.nodeChanged(health("porch", NodePhase::configuring)); // no record: configuring with no cause
			log.nodeChanged(health("porch", NodePhase::configured));
			log.nodeChanged(health("porch", NodePhase::starting));
			log.nodeChanged(health("porch", NodePhase::running));
		},
		[](StatusLog& log, Lines&) { log.nodeChanged(health("porch", NodePhase::stopping, cause(Kind::stop))); },
		[](StatusLog& log, Lines&) { log.nodeChanged(health("porch", NodePhase::stopped)); },
		[](StatusLog& log, Lines&) { log.nodeChanged(health("porch", NodePhase::stopping, cause(Kind::disabling))); },
		[](StatusLog& log, Lines&) { log.nodeChanged(health("porch", NodePhase::disabled)); },
		[](StatusLog& log, Lines&) { log.nodeChanged(health("porch", NodePhase::configuring, cause(Kind::enabling))); },
		[](StatusLog& log, Lines&) {
			log.nodeChanged(health("rec", NodePhase::stopping, restarting(Kind::settings, {"path"})));
		},
		[](StatusLog& log, Lines&) {
			log.nodeChanged(health("rec", NodePhase::configuring, cause(Kind::settings, {"path"})));
		},
		[](StatusLog& log, Lines&) {
			log.nodeChanged(health("rec", NodePhase::starting));
			log.nodeChanged(health("rec", NodePhase::running));
		},
		[](StatusLog& log, Lines&) { log.nodeChanged(health("rec", NodePhase::stopping, restarting(Kind::action))); },
		[](StatusLog& log, Lines&) { log.nodeChanged(health("rec", NodePhase::configuring, cause(Kind::action))); },
		[](StatusLog& log, Lines&) {
			log.nodeChanged(
				health("kitchen", NodePhase::failed, {}, FailureReason{FailureReason::Code::lost, "the library died"}));
		},
		[](StatusLog& log, Lines&) { log.nodeChanged(health("kitchen", NodePhase::configuring, cause(Kind::retry))); },
		[](StatusLog& log, Lines&) { log.nodeChanged(health("kitchen", NodePhase::stopping, cause(Kind::removing))); },
		[](StatusLog& log, Lines&) {
			// Its phase began 2 s ago: NodeHost adds what it waits for only then, and the record says how long.
			log.nodeChanged(health("fpp", NodePhase::configuring));
			paceNow += std::chrono::seconds(2);
			log.nodeChanged(
				health("fpp", NodePhase::configuring, {}, {}, {{ear::WaitingFor::Kind::companion, "fpp.rtp"}}));
		},
		[](StatusLog& log, Lines&) {
			// A change within 10 s of the last still record writes none; the first tell after the pace writes the newest
			// list if it differs from the one written, though the list itself did not change again.
			const std::vector<ear::WaitingFor> newest{{ear::WaitingFor::Kind::olderNode, "fpp"},
		                                              {ear::WaitingFor::Kind::consumer}};
			log.nodeChanged(health("fpp", NodePhase::configuring, {}, {},
		                           {{ear::WaitingFor::Kind::block}, {ear::WaitingFor::Kind::companion, "fpp.rtp"}}));
			log.nodeChanged(health("fpp", NodePhase::configuring, {}, {}, newest));
			paceNow += std::chrono::seconds(10);
			ear::NodeHealth again = health("fpp", NodePhase::configuring, {}, {}, newest);
			again.wanted = ear::Wanted::stopped; // another member changed: a tell with the same list
			log.nodeChanged(again);
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"ms", 31}};
			log.nodeDiagnostic("rec", said("ear.hook-slow", "configure ran 31 ms", fields, "configure"));
		},
		[](StatusLog& log, Lines&) { log.actionAnswered({"desk", "restart", "ok", std::nullopt}); },
		[](StatusLog& log, Lines&) { log.actionAnswered({"desk", "restart", "not-restartable", "block-lost"}); },
		[](StatusLog& log, Lines&) { log.actionAnswered({"porch", "start", "node-disabled", std::nullopt}); },
		// A type action's (node.invoke), written when it is answered (docs/output-records.md#action).
		[](StatusLog& log, Lines&) { log.actionAnswered({"amp", "reset-clip", "ok", std::nullopt}); },
		[](StatusLog& log, Lines&) {
			log.actionAnswered({"kitchen", "forget-pairing", "action-failed", "no pairing with ma-0000"});
		},
		[](StatusLog& log, Lines&) {
			log.internalError(
				{.callback = "FilterPortBlock::onStateChanged", .node = "hall", .where = {}, .what = "bad state"});
		},
		[](StatusLog& log, Lines&) {
			log.internalError({.callback = "MainLoopExecutor's posted work",
		                       .node = {},
		                       .where = "make block hall",
		                       .what = "a block made twice",
		                       .fatal = true});
		},
		[](StatusLog& log, Lines&) {
			log.internalError({.callback = "LinkProxy::onInfo", .node = {}, .where = {}, .what = "bad info"});
		},
		[](StatusLog& log, Lines&) {
			log.graphLostCycles({.cycles = 18750, .cutCycles = 39, .stalls = 1},
		                        {.cycles = 900, .cutCycles = 39, .stalls = 1}, 208);
		},
		[](StatusLog& log, Lines&) {
			log.nodeMissedCycles("rec", {.missedCycles = 33, .overruns = 2, .repositions = 1},
		                         {.missedCycles = 33, .overruns = 1, .repositions = 1});
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"frames", 4096}, ear::DiagnosticField{"totalFrames", 8192}};
			ear::NodeDiagnostic dropped = said("ear.sink-dropped",
		                                       "rec.writer dropped 4096 frames its ring had no room for; 8192 since it "
		                                       "was made",
		                                       fields, "rec.writer");
			dropped.texts = {{"companion", "rec.writer"}};
			log.nodeDiagnostic("rec", dropped);
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"frames", 1}, ear::DiagnosticField{"totalFrames", 256}};
			ear::NodeDiagnostic shortfall = said("ear.source-shortfall",
		                                         "kitchen.from_server played 1 frame short while its writer was not "
		                                         "idle; 256 since it was made",
		                                         fields, "kitchen.from_server");
			shortfall.texts = {{"companion", "kitchen.from_server"}};
			log.nodeDiagnostic("kitchen", shortfall);
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"ms", 140}};
			log.nodeDiagnostic("porch",
		                       said("ear.loop-slow", "loop control ran one handler for 140 ms", fields, "control"));
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"sources", 2}};
			log.nodeDiagnostic("kitchen",
		                       said("ear.loop-source-left",
		                            "2 sources were still armed on loop sendspin when the node's configuration closed",
		                            fields, "sendspin"));
		},
		[](StatusLog& log, Lines&) {
			// fpp is still configuring (above); 10 s after its last still record, a new list is written.
			paceNow += std::chrono::seconds(10);
			log.nodeChanged(health("fpp", NodePhase::configuring, {}, {}, {{ear::WaitingFor::Kind::loop, "sendspin"}}));
		},
		[](StatusLog& log, Lines&) {
			// Still configuring, 10 s on: now it waits for one of its stores to open, by its file's name.
			paceNow += std::chrono::seconds(10);
			log.nodeChanged(
				health("fpp", NodePhase::configuring, {}, {}, {{ear::WaitingFor::Kind::store, "sendspin-fpp.key"}}));
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"ms", 14250}};
			log.nodeDiagnostic(
				"kitchen",
				said("ear.close-late",
		             "the configuration leaked at the close deadline closed 14250 ms after its close began", fields));
		},
		[](StatusLog& log, Lines&) {
			// Still configuring, 10 s on: now it waits for one of its claims, whose holder is closing, by its key.
			paceNow += std::chrono::seconds(10);
			log.nodeChanged(
				health("fpp", NodePhase::configuring, {}, {}, {{ear::WaitingFor::Kind::claim, "udp:5004"}}));
		},
		[](StatusLog& log, Lines&) {
			log.nodeDiagnostic(
				"fpp2", said("ear.claim-wait", "udp:5004 held by node fpp, which is closing", {}, "udp:5004", true));
		},
		[](StatusLog& log, Lines&) {
			// Still configuring, 10 s on: now it waits for one of its recordings to open, by its path.
			paceNow += std::chrono::seconds(10);
			log.nodeChanged(
				health("fpp", NodePhase::configuring, {}, {}, {{ear::WaitingFor::Kind::recording, "take1.wav"}}));
		},
		[](StatusLog& log, Lines&) { log.nodeChanged(health("tv", NodePhase::running)); },
		[](StatusLog& log, Lines&) { log.nodeChanged(changing("tv", {"port"})); },
		[](StatusLog& log, Lines&) { log.nodeChanged(changing("tv", {"format", "port"}, {"latencyMs"})); },
		[](StatusLog& log, Lines&) {
			paceNow += std::chrono::milliseconds(312);
			log.nodeChanged(health("tv", NodePhase::running));
		},
		[](StatusLog& log, Lines&) { log.nodeChanged(changing("tv", {"port"})); },
		[](StatusLog& log, Lines&) {
			log.nodeChanged(health("tv", NodePhase::stopping,
		                           ear::NodeCause{Kind::restarting,
		                                          Kind::fellBack,
		                                          {"port"},
		                                          ear::NodeCause::FellBack::deadline,
		                                          "deadline 10s passed"}));
		},
		[](StatusLog& log, Lines&) {
			log.nodeChanged(health("tv", NodePhase::configuring,
		                           ear::NodeCause{Kind::fellBack,
		                                          std::nullopt,
		                                          {"port"},
		                                          ear::NodeCause::FellBack::deadline,
		                                          "deadline 10s passed"}));
		},
		[](StatusLog& log, Lines&) {
			ear::NodeCause restarting{Kind::restarting, Kind::reshape, {"playback"}};
			restarting.ports = ear::PortsMoved{{"play.3"}, {}};
			log.nodeChanged(health("desk", NodePhase::stopping, restarting));
		},
		[](StatusLog& log, Lines&) {
			ear::NodeCause reshape{Kind::reshape, std::nullopt, {"playback"}};
			reshape.ports = ear::PortsMoved{{"play.3"}, {}};
			log.nodeChanged(health("desk", NodePhase::configuring, reshape));
		},
		[](StatusLog& log, Lines&) {
			log.nodeDiagnostic("tv", said("ear.reconfigure-superseded",
		                                  "a newer change superseded the change of port before its commit point", {}));
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"elapsedMs", 10000}};
			log.nodeDiagnostic("tv", said("ear.reconfigure-fell-back",
		                                  "could not apply port in place (deadline): deadline 10s passed", fields));
		},
		[](StatusLog& log, Lines&) {
			log.nodeDiagnostic(
				"tv", said("ear.retiring-lost",
		                   "tv.rtp, which a change in place replaces, was lost: the RTP receiver's node went away", {},
		                   "tv.rtp"));
		},
		[](StatusLog& log, Lines&) {
			log.statusWritten("kitchen", {"connection", std::string("dialling"), std::string("connected")});
		},
		[](StatusLog& log, Lines&) {
			log.statusWritten("kitchen", {"pairingCode", std::string(), std::string("123-456")});
		},
		[](StatusLog& log, Lines&) {
			log.statusWritten("kitchen", {"connection", std::string("dialling"), std::string("connected"), 9});
		},
		[](StatusLog& log, Lines&) { log.statusReset("kitchen", {}); },
		[](StatusLog& log, Lines&) {
			log.eventRaised("kitchen", {.code = "pairing-failed",
		                                .severity = ear::EventSeverity::warn,
		                                .args = {{"reason", std::string("pairing-code-mismatch")}},
		                                .msg = "pairing failed: pairing-code-mismatch"});
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"transitions", 14}, ear::DiagnosticField{"windowMs", 10000}};
			log.nodeDiagnostic("kitchen", said("ear.status-flapping", "connection flapping: 14 changes in 10s", fields,
		                                       "connection", true, 2));
		},
		// A live key a committed change retuned (docs/output-records.md#param): its cause the graph-file record's last
		// told (a disk change, above); a decimal as ear.conf writes it.
		[](StatusLog& log, Lines&) {
			log.nodeChanged(
				ear::NodeSpec{"amp", "gain", {{"gainDb", -3.5}}}, nullptr,
				ear::NodeChange{.outcome = ear::NodeOutcome::retune, .retuned = {ear::Retuned{"gainDb", -6.0, -3.5}}});
		},
		[](StatusLog& log, Lines&) {
			log.nodeChanged(ear::NodeSpec{"amp", "gain", {{"mute", true}}}, nullptr,
		                    ear::NodeChange{.outcome = ear::NodeOutcome::reconfigure,
		                                    .keys = {"channels"},
		                                    .retuned = {ear::Retuned{"mute", false, true}}});
		},
		// A gesture's abort (docs/output-records.md#param): one record per reached key.
		[](StatusLog& log, Lines&) {
			log.gestureChanged(ear::GestureNote{.gesture = "g4",
		                                        .phase = ear::GesturePhase::aborted,
		                                        .owner = 1,
		                                        .value = -6.0,
		                                        .reach = {{"amp", "gainDb"}},
		                                        .reason = "cancelled",
		                                        .handValue = -4.25});
		},
		// Recovery (docs/output-records.md#node): waiting to try again, then the attempt; its diagnostics.
		[](StatusLog& log, Lines&) {
			ear::NodeHealth told = health("desk", NodePhase::recovering, {},
		                                  FailureReason{FailureReason::Code::engineRefused, "card lost"});
			told.attempt = 3;
			told.retryIn = std::chrono::seconds(4);
			log.nodeChanged(told);
		},
		[](StatusLog& log, Lines&) {
			// Its wait ended while the data loop did not answer: the attempt is held, and 2 s on it says so.
			paceNow += std::chrono::seconds(2);
			ear::NodeHealth told = health("desk", NodePhase::recovering, {},
		                                  FailureReason{FailureReason::Code::engineRefused, "card lost"},
		                                  {{ear::WaitingFor::Kind::dataLoop}});
			told.attempt = 3;
			log.nodeChanged(told);
		},
		[](StatusLog& log, Lines&) {
			ear::NodeCause recovery = cause(Kind::recovery);
			recovery.attempt = 3;
			log.nodeChanged(health("desk", NodePhase::configuring, recovery));
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"attempt", 3}, ear::DiagnosticField{"waitMs", 4000}};
			log.nodeDiagnostic("desk", said("ear.recovery-attempt", "recovery attempt 3 in 4s", fields));
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"ms", 10000}};
			log.nodeDiagnostic("desk",
		                       said("ear.readiness-missed", "the card never started: Pro24", fields, "desk.playback"));
		},
		[](StatusLog& log, Lines&) {
			const std::array fields{ear::DiagnosticField{"transitions", 4}, ear::DiagnosticField{"windowMs", 600000}};
			log.nodeDiagnostic("desk",
		                       said("ear.health-flapping", "failed after running 4 times in 10 min", fields, {}, true));
		},
		[](StatusLog& log, Lines&) { log.stopped(); },
	};
}

} // namespace

TEST_CASE("Every kind of record is the fixture's, field for field and in its order", "[status_log]") {
	const Json records = fixture()["records"];
	const auto orders = keyOrders(fixtureText(), true);
	const auto calls = fixtureCalls();
	REQUIRE(records.size() == calls.size());
	REQUIRE(orders.size() == calls.size());
	Lines lines;
	StatusLog log(lines, &fixedTime, &pacedTime);
	for (std::size_t i = 0; i < calls.size(); ++i) {
		INFO(records[i]["case"].get<std::string>());
		calls[i](log, lines);
		REQUIRE(lines.kept.size() == i + 1);
		CHECK(Json::parse(lines.kept[i]) == records[i]["record"]);
		CHECK(keyOrders(lines.kept[i], false).front() == orders[i]);
	}
}

TEST_CASE("A gesture's end commits its param records as cause gesture, naming it, and a release with its reason",
          "[status_log]") {
	Lines lines;
	StatusLog log(lines, &fixedTime, &pacedTime);
	log.graphFileChanged(GraphFileChanged{GraphFile{"v2", "", {}, std::string("v2")}, FileChangeCause::edit, 0,
	                                      std::string("g4"), "stale"});
	log.nodeChanged(
		ear::NodeSpec{"amp", "gain", {{"gainDb", -3.5}}}, nullptr,
		ear::NodeChange{.outcome = ear::NodeOutcome::retune, .retuned = {ear::Retuned{"gainDb", -6.0, -3.5}}});
	REQUIRE(lines.kept.size() == 2);
	const Json param = Json::parse(lines.kept[1]);
	CHECK(param["cause"] == "gesture");
	CHECK(param["gesture"] == "g4");
	CHECK(param["reason"] == "stale");
	CHECK(param["msg"] == "node amp gainDb -6 -> -3.5");
	log.graphFileChanged(GraphFileChanged{GraphFile{"v3", "", {}, std::string("v3")}, FileChangeCause::edit, 0});
	log.nodeChanged(
		ear::NodeSpec{"amp", "gain", {{"gainDb", -3}}}, nullptr,
		ear::NodeChange{.outcome = ear::NodeOutcome::retune, .retuned = {ear::Retuned{"gainDb", -3.5, -3.0}}});
	REQUIRE(lines.kept.size() == 4);
	CHECK(Json::parse(lines.kept[3])["cause"] == "edit");
	CHECK_FALSE(Json::parse(lines.kept[3]).contains("gesture"));
}

TEST_CASE("Every kind the fixture shows is made, and each record is one line", "[status_log]") {
	std::set<std::string> kinds;
	const Json records = fixture()["records"];
	for (const Json& entry : records) kinds.insert(entry["record"]["kind"].get<std::string>());
	CHECK(kinds == std::set<std::string>{"engine", "control", "node", "note", "route", "graph-file",
	                                     "graph-file-written", "graph-file-write-failed", "log", "exit", "diagnostic",
	                                     "action", "status", "event", "param"});
	Lines lines;
	StatusLog log(lines, &fixedTime, &pacedTime);
	for (const auto& call : fixtureCalls()) call(log, lines);
	for (const std::string& line : lines.kept) CHECK(line.find('\n') == std::string::npos);
}

TEST_CASE("Text that is no UTF-8 is replaced, never thrown or passed through", "[status_log]") {
	Lines lines;
	StatusLog log(lines, &fixedTime);
	log.nodeSays("a", std::string("bad \xff\xfe byte"));
	REQUIRE(lines.kept.size() == 1);
	const Json record = Json::parse(lines.kept[0]);
	CHECK(record["text"] == "bad \xEF\xBF\xBD\xEF\xBF\xBD byte");
}

TEST_CASE("Drops are counted until a record gets through, and only that record says so", "[status_log]") {
	Lines lines;
	StatusLog log(lines, &fixedTime);
	lines.refuseNext = 3;
	for (int i = 0; i < 4; ++i) log.graphFileWritten("v" + std::to_string(i));
	log.graphFileWritten("v4");
	REQUIRE(lines.kept.size() == 2);
	const Json first = Json::parse(lines.kept[0]);
	CHECK(first["seq"] == 4);
	CHECK(first["dropped"] == 3);
	CHECK(first["msg"] == "graph-file written v3 (3 records dropped before this)");
	const Json second = Json::parse(lines.kept[1]);
	CHECK(second["seq"] == 5);
	CHECK_FALSE(second.contains("dropped"));
}

TEST_CASE("Records from many threads keep one order: seq rises by one a line", "[status_log]") {
	Lines lines;
	StatusLog log(lines);
	std::vector<std::thread> threads;
	for (int t = 0; t < 4; ++t)
		threads.emplace_back([&log, t] {
			for (int i = 0; i < 250; ++i) log.nodeSays("n" + std::to_string(t), std::to_string(i));
		});
	for (std::thread& thread : threads) thread.join();
	REQUIRE(lines.kept.size() == 1000);
	for (std::size_t i = 0; i < lines.kept.size(); ++i) CHECK(Json::parse(lines.kept[i])["seq"] == i + 1);
}

TEST_CASE("The watchdog's stall records, from its own thread, keep one order with the main thread's", "[status_log]") {
	Lines lines;
	StatusLog log(lines);
	std::thread watchdog([&log] {
		for (int i = 0; i < 200; ++i) {
			log.mainLoopStalled(500 + i, "configure kitchen");
			log.mainLoopResumed(600 + i);
		}
	});
	for (int i = 0; i < 400; ++i) log.nodeSays("kitchen", std::to_string(i));
	watchdog.join();
	REQUIRE(lines.kept.size() == 800);
	std::int64_t nextStall = 500;
	std::int64_t nextResume = 600;
	bool stalled = false;
	for (std::size_t i = 0; i < lines.kept.size(); ++i) {
		const Json record = Json::parse(lines.kept[i]);
		CHECK(record["seq"] == i + 1);
		if (record["kind"] != "diagnostic") continue;
		if (record["code"] == "ear.main-loop-stalled") {
			CHECK_FALSE(stalled);
			CHECK(record["ms"] == nextStall++);
			stalled = true;
		} else {
			CHECK(stalled);
			CHECK(record["ms"] == nextResume++);
			stalled = false;
		}
	}
	CHECK(nextStall == 700);
}

TEST_CASE("A source that floods its log is paced: node states, routes and notes still get through", "[status_log]") {
	/// A queue of 100 lines that nobody reads while the flood lasts.
	struct Bounded final : OutputLines {
		std::vector<std::string> kept;
		bool offer(std::string line) override {
			if (kept.size() >= 100) return false;
			kept.push_back(std::move(line));
			return true;
		}
	} lines;
	StatusLog log(lines, &fixedTime, &pacedTime);
	for (int i = 0; i < 10000; ++i) {
		log.log({.level = ear::LogLevel::warn, .source = "stderr", .text = "E sendspin.client: chatter"});
		log.log({.level = ear::LogLevel::error, .source = "pipewire", .text = "xrun", .topic = "spa.driver"});
	}
	log.log({.level = ear::LogLevel::info, .source = "sendspin", .text = "a node's own", .node = "kitchen"});
	log.nodeSays("kitchen", "pairing-code 123-456");
	log.nodeChanged({"desk", ear::NodeState::running, std::nullopt, ear::NodePhase::running});
	REQUIRE(lines.kept.size() == 2 * StatusLog::logBurst + 3);
	CHECK(Json::parse(lines.kept[lines.kept.size() - 3])["node"] == "kitchen");
	const Json note = Json::parse(lines.kept[lines.kept.size() - 2]);
	CHECK(note["kind"] == "note");
	CHECK(note["text"] == "pairing-code 123-456");
	CHECK_FALSE(note.contains("dropped"));
	CHECK(Json::parse(lines.kept.back())["state"] == "running");

	// A second on, each source passes one more, counting what it held back.
	paceNow += std::chrono::seconds(1);
	lines.kept.clear();
	log.log({.level = ear::LogLevel::warn, .source = "stderr", .text = "still here"});
	log.log({.level = ear::LogLevel::warn, .source = "stderr", .text = "held"});
	REQUIRE(lines.kept.size() == 1);
	const Json counted = Json::parse(lines.kept[0]);
	CHECK(counted["heldBack"] == 10000 - StatusLog::logBurst);
	CHECK(counted["msg"] == "stderr warn: still here (9968 more held back before this: over 32 at once)");
}

TEST_CASE("A superseded node's records are kept apart from the newer node of its name", "[status_log]") {
	using ear::NodePhase;
	Lines lines;
	StatusLog log(lines, &fixedTime, &pacedTime);
	const auto removing = cause(ear::NodeCause::Kind::removing);
	log.nodeChanged(health("x", NodePhase::running));
	ear::NodeHealth old = health("x", NodePhase::stopping, removing);
	old.superseded = true;
	log.nodeChanged(old);                                 // the older node stops (another type replaced it)
	log.nodeChanged(health("x", NodePhase::added));       // the newer node
	log.nodeChanged(old);                                 // the older node told again: nothing new
	log.supersededGone("x", 3);                           // its removed, leaving the newer node's state alone
	log.nodeChanged(health("x", NodePhase::configuring)); // still starting: no record
	log.nodeChanged(health("x", NodePhase::running));
	std::vector<std::string> msgs;
	for (const std::string& line : lines.kept) msgs.push_back(Json::parse(line)["msg"]);
	CHECK(msgs == std::vector<std::string>{"node x running", "node x stopping: removing", "node x starting",
	                                       "node x removed dropped=3", "node x running"});
}

namespace {

/// What the encoder told its wire listeners (docs/control-port.md#logs, docs/control-port.md#graph-diagnostics).
struct Told final : LogLineListener, GraphDiagnosticListener {
	std::vector<LogLine> lines;
	std::vector<GraphDiagnosticNote> notes;
	void logged(const LogLine& line) override { lines.push_back(line); }
	void diagnosed(const GraphDiagnosticNote& note) override { notes.push_back(note); }
};

/// A record's members a wire line carries: every one but the envelope, msg and unattributed.
Json lineMembers(const Json& record) {
	Json members = record;
	for (const char* key : {"v", "seq", "kind", "msg", "unattributed", "dropped"}) members.erase(key);
	return members;
}

Json lineJson(const LogLine& line) {
	Json out = {{"t", line.t}, {"level", ear::logLevelName(line.level)}, {"source", line.source}, {"text", line.text}};
	if (!line.topic.empty()) out["topic"] = line.topic;
	if (line.node) out["node"] = *line.node;
	if (line.cut) out["cut"] = true;
	if (line.heldBack > 0) out["heldBack"] = line.heldBack;
	return out;
}

using Kind = GraphDiagnosticNote::Kind;

} // namespace

TEST_CASE("Every log record is told as a line, member for member, a flood's heldBack on the same line in both, and "
          "a record the queue refused too",
          "[status_log][logs]") {
	Lines lines;
	StatusLog log(lines, &fixedTime, &pacedTime);
	Told told;
	log.subscribeLines(told);
	log.log({.level = ear::LogLevel::error,
	         .source = "pipewire",
	         .text = "'hw:CARD=D24Ao,DEV=0': playback open failed: No such device",
	         .topic = "spa.alsa"});
	log.log({.level = ear::LogLevel::warn,
	         .source = "shairport-sync",
	         .text = "warning: could not set realtime priority",
	         .topic = "stderr",
	         .node = "kitchen",
	         .cut = true});
	lines.refuseNext = 1; // the wire is not standard output's queue
	log.log({.level = ear::LogLevel::info, .source = "stderr", .text = "dropped from standard output only"});
	for (int i = 0; i < StatusLog::logBurst + 9; ++i)
		log.log({.level = ear::LogLevel::warn, .source = "flood", .text = "again"});
	paceNow += std::chrono::seconds(1);
	log.log({.level = ear::LogLevel::warn, .source = "flood", .text = "after the flood"});
	log.nodeSays("kitchen", "not a log record");

	REQUIRE(told.lines.size() == 3 + StatusLog::logBurst + 1);
	CHECK(told.lines[2].text == "dropped from standard output only");
	CHECK(told.lines.back().heldBack == 9);
	// Every line standard output wrote is the line told, member for member, in order.
	std::vector<Json> records;
	for (const std::string& line : lines.kept)
		if (Json record = Json::parse(line); record["kind"] == "log") records.push_back(std::move(record));
	REQUIRE(records.size() == told.lines.size() - 1);
	std::size_t at = 0;
	for (std::size_t each = 0; each < told.lines.size(); ++each) {
		if (each == 2) continue; // the record the queue refused
		INFO("line " << each);
		CHECK(lineJson(told.lines[each]) == lineMembers(records[at++]));
	}
	CHECK(records.back()["heldBack"] == 9);
}

TEST_CASE("Ear-wide diagnostics are told as notes: the stall and its resume one condition, the wedge, lost cycles, an "
          "internal error with no node",
          "[status_log][graph-diagnostics]") {
	Lines lines;
	StatusLog log(lines, &fixedTime, &pacedTime);
	Told told;
	log.subscribeGraphDiagnostics(told);
	log.mainLoopStalled(612, "pw_filter_destroy desk");
	log.mainLoopResumed(1840);
	log.engineDiagnostic({"ear.data-loop-wedged", "node desk's barrier did not complete", {{"ms", 5000}}});
	log.graphLostCycles({.cutCycles = 40, .stalls = 2}, {.cutCycles = 9, .stalls = 1}, 1000);
	log.internalError({.callback = "on_process", .node = "", .where = "", .what = "boom"});
	log.internalError({.callback = "on_process", .node = "desk", .where = "", .what = "a node's own"});
	log.nodeDiagnostic("desk", said("ear.hook-slow", "configure ran 31 ms", {}, "configure"));

	REQUIRE(told.notes.size() == 5);
	CHECK(told.notes[0].kind == Kind::opens);
	CHECK(told.notes[0].code == "ear.main-loop-stalled");
	CHECK(told.notes[0].fields ==
	      std::vector<std::pair<std::string, std::string>>{{"ms", "612"}, {"in", "\"pw_filter_destroy desk\""}});
	CHECK(told.notes[1].kind == Kind::ends);
	CHECK(told.notes[1].code == "ear.main-loop-stalled");
	CHECK(told.notes[1].msg == "ear.main-loop-resumed: the main-loop heartbeat came back after a gap of 1840 ms");
	CHECK(told.notes[2].kind == Kind::opens);
	CHECK(told.notes[2].code == "ear.data-loop-wedged");
	CHECK(told.notes[3].kind == Kind::observation);
	CHECK(told.notes[3].fields.back() == std::pair<std::string, std::string>{"totalCycles", "40"});
	CHECK(told.notes[4].code == "ear.internal-error");
	CHECK(told.notes[4].subject == "on_process");
	// Each code's severity: only the wedge, which only a restart of ear recovers, is an error.
	for (std::size_t each = 0; each < told.notes.size(); ++each)
		CHECK(told.notes[each].severity == (each == 2 ? Severity::error : Severity::warning));
	// Each note's t and msg are its record's.
	std::vector<Json> diagnostics;
	for (const std::string& line : lines.kept)
		if (Json record = Json::parse(line); record["kind"] == "diagnostic" && !record.contains("node"))
			diagnostics.push_back(std::move(record));
	REQUIRE(diagnostics.size() == told.notes.size());
	for (std::size_t each = 0; each < told.notes.size(); ++each) {
		CHECK(told.notes[each].t == diagnostics[each]["t"]);
		CHECK(told.notes[each].msg == diagnostics[each]["msg"]);
		CHECK(told.notes[each].detail == diagnostics[each]["detail"]);
	}
}

TEST_CASE("A node-less internal error is an error when it is fatal, else a warning",
          "[status_log][graph-diagnostics]") {
	Lines lines;
	StatusLog log(lines, &fixedTime, &pacedTime);
	Told told;
	log.subscribeGraphDiagnostics(told);
	log.internalError({.callback = "LinkProxy::onInfo", .node = "", .where = "", .what = "bad info"});
	log.internalError({.callback = "MainLoopExecutor's posted work",
	                   .node = "",
	                   .where = "make block hall",
	                   .what = "a block made twice",
	                   .fatal = true});

	REQUIRE(told.notes.size() == 2);
	CHECK(told.notes[0].code == "ear.internal-error");
	CHECK(told.notes[0].severity == Severity::warning);
	CHECK(told.notes[1].code == "ear.internal-error");
	CHECK(told.notes[1].severity == Severity::error);
	CHECK(told.notes[1].fields.back() == std::pair<std::string, std::string>{"fatal", "true"});
}

TEST_CASE("A leaked configuration of a node the wire no longer holds is an ear-wide condition under its name",
          "[status_log][graph-diagnostics]") {
	Lines lines;
	StatusLog log(lines, &fixedTime, &pacedTime);
	Told told;
	log.subscribeGraphDiagnostics(told);
	const std::array late{ear::DiagnosticField{"ms", 2400}};
	const auto overdue = said("ear.close-overdue", "the configuration did not close within 2000 ms");
	const auto closedLate = said("ear.close-late", "closed 2400 ms after its close began", late);
	log.nodeAdded({"porch", "white", Json::object()}, nullptr);
	log.nodeAdded({"desk", "white", Json::object()}, nullptr);

	SECTION("a held node's leak is its own, and becomes ear-wide once its name is no longer wanted") {
		log.nodeDiagnostic("porch", overdue);
		CHECK(told.notes.empty());
		log.nodeRemoved("porch");
		REQUIRE(told.notes.size() == 1);
		CHECK(told.notes[0].kind == Kind::opens);
		CHECK(told.notes[0].code == "ear.close-overdue");
		CHECK(told.notes[0].subject == "porch");
		CHECK(told.notes[0].node == "porch");
		CHECK(told.notes[0].severity == Severity::warning);
		CHECK(told.notes[0].msg == "node porch ear.close-overdue: the configuration did not close within 2000 ms");
		log.supersededDiagnostic("porch", closedLate); // a gone node's late close
		REQUIRE(told.notes.size() == 2);
		CHECK(told.notes[1].kind == Kind::ends);
		CHECK(told.notes[1].fields == std::vector<std::pair<std::string, std::string>>{{"ms", "2400"}});
	}
	SECTION("a held node's leak that closes while it is held stays its own") {
		log.nodeDiagnostic("porch", overdue);
		log.nodeDiagnostic("porch", closedLate);
		log.nodeRemoved("porch");
		CHECK(told.notes.empty());
	}
	SECTION("a removed node's teardown, and a superseded node's, leak as ear-wide entries") {
		log.nodeRemoved("porch");
		log.nodeDiagnostic("porch", overdue);
		log.supersededDiagnostic("desk", overdue); // a replaced node's older one: the wire holds the newer
		REQUIRE(told.notes.size() == 2);
		CHECK(told.notes[0].subject == "porch");
		CHECK(told.notes[1].subject == "desk");
		CHECK(told.notes[1].kind == Kind::opens);
	}
	SECTION("a held node's other diagnostics are never ear-wide") {
		log.nodeRemoved("porch");
		log.nodeDiagnostic("porch", said("ear.hook-slow", "stop ran 31 ms", {}, "stop"));
		CHECK(told.notes.empty());
	}
	// Standard output writes each record as it always did.
	for (const std::string& line : lines.kept) CHECK(Json::parse(line)["kind"] == "diagnostic");
}
