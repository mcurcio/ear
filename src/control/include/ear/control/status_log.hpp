// The one encoder of standard output (docs/output-records.md): every record ear prints, a node's notes among them. The
// records' schema is the fixture test/protocol/output-records.json.
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "ear/control/lifecycle_wire.hpp"
#include "ear/control/requests.hpp"
#include "ear/core/counter_watch.hpp"
#include "ear/core/gestures.hpp"
#include "ear/core/desired_graph.hpp"
#include "ear/core/log.hpp"
#include "ear/core/node_host.hpp"
#include "ear/core/reconciler.hpp"
namespace ear::control {
/// Where the encoder's lines go, one record a line, without its newline. Never blocks: false when the line was
/// dropped (a full queue). Called with the encoder's lock held, from any thread.
class OutputLines {
public:
	virtual bool offer(std::string line) = 0;

protected:
	~OutputLines() = default;
};
/// What paces log records: steady, so a wall clock set back never holds a source's records for good.
using PaceClock = std::function<std::chrono::steady_clock::time_point()>;
/// One `log` record as standard output writes it, after its pace (docs/control-port.md#logs): the wire's line is this,
/// member for member, with the wire's own seq.
struct LogLine {
	std::string t; // the record's t
	LogLevel level = LogLevel::info;
	std::string source;
	std::string topic;              // empty: none
	std::optional<NodeName> node{}; // absent: unattributed
	std::string text;               // as the record writes it: cut to its bound
	bool cut = false;
	std::uint64_t heldBack = 0; // lines of its node or source the pace held back just before it
};
/// Told every log record, under the encoder's lock, whether or not standard output's queue took it. Any thread; never
/// blocks and never calls the encoder.
class LogLineListener {
public:
	virtual void logged(const LogLine& line) = 0;

protected:
	~LogLineListener() = default;
};
/// One ear-wide diagnostic as its record says it (docs/control-port.md#graph-diagnostics): what no node the wire holds
/// carries. Which wire entry it is (its code and subject) and whether it is an observation, opens a condition or ends
/// one: the main loop's stall and its resume are one condition, ear.main-loop-stalled; a gone or superseded node's
/// leaked configuration and its late close one, ear.close-overdue with the node's name as subject. Its severity is its
/// code's, set where the code is made: an error only for a wedged data loop, which only a restart of ear recovers, and a
/// fatal internal error, which ends the process (docs/control-port.md#graph-diagnostics).
struct GraphDiagnosticNote {
	enum class Kind { observation, opens, ends };
	Kind kind = Kind::observation;
	Severity severity = Severity::warning;
	std::string code{}; // the wire's code: ear.main-loop-stalled for a resume too
	std::string subject{};
	std::optional<NodeName> node{};
	std::string t{};      // the record's t
	std::string msg{};    // the record's msg, without its dropped records' note
	std::string detail{}; // the sentence alone
	/// The code's fields as the record writes them, in order: each a key and its value as JSON text.
	std::vector<std::pair<std::string, std::string>> fields{};
};
/// Told every ear-wide diagnostic, under the encoder's lock, whether or not standard output's queue took its record.
/// Any thread (the watchdog's, the main loop, CounterWatch's, a thread that caught a fault); never blocks and never
/// calls the encoder.
class GraphDiagnosticListener {
public:
	virtual void diagnosed(const GraphDiagnosticNote& note) = 0;

protected:
	~GraphDiagnosticListener() = default;
};
/// Every line ear writes on standard output, one JSON object each:
///   {"v":1,"seq":<n>,"t":"<UTC, microseconds>","kind":"<kind>",<the kind's fields>,"msg":"<a human sentence>"}
/// msg is today's plain line, so `jq -r .msg` reads as ear always did:
///   engine              engine: realtime <detail> | engine: not realtime (<detail>)
///   control             control listening on <address>:<port>
///   node                node <n> starting | node <n> starting: <cause> | node <n> running | node <n> stopping[: <cause>]
///                       | node <n> stopped | node <n> disabled | node <n> failed <code>: <detail>
///                       | node <n> still <phase> after <s>s: waiting for <what> | node <n> removed dropped=<frames>
///                       (docs/output-records.md#node: a record when the state, the phase's colour,
///                       changes, or a failure's reason does; `starting` for the added phase alone, `starting: <cause>` for configuring after
///                       a restart, a retry or an enable; `still` when what a node waits for first reaches its health,
///                       then at most once per 10 s while it changes; each with "phase", and "cause", "failure",
///                       "waitingFor" or "droppedFrames" as it has them)
///   note                node <n> says <text>
///   status              node <n> <field> <from> -> <to> | node <n> <field> now <to> (<k> changes held back)
///                       | node <n> status reset   (docs/output-records.md#status: a field's change as NodeHost paces
///                       it, its trailing record with "heldBack", a configuration's reset with "reset": true)
///   event               node <n> <the event's sentence, filled>   ("code", "severity", "args")
///   route               route <a>:<p> -> <b>:<q> pending|linked|refused[: <detail>]
///   graph-file          one record per change, every diagnostic in it; msg is its lines, joined by newlines:
///                         graph-file <edit|disk|write> <version> running=<version|none>
///                         graph-file error <line>:<column> <code>: <message>      (one per error)
///                         graph-file refused <code>[ at <line>:<column>]
///                         graph-file dropped <n> edits
///                         graph-file pending-restart <graphFrequency|blockSize>...
///                         graph-file write-failed <detail>
///   param               node <n> <key> <from> -> <to>   (docs/output-records.md#param: a live key a committed change
///                       retuned, with "node", "key", "from", "to" and "cause", told after its graph-file record)
///   graph-file-written  graph-file written <version>
///   graph-file-write-failed  graph-file write-failed <detail>   (the last write's, as ear exits)
///   log                 [node <n> ]<source>[ <topic>] <level>: <text>
///   exit                ear: <reason>
///   action              node <n> <action> invoked | node <n> <action> refused: <result>[ (<detail>)]
///                       (docs/output-records.md#action: an operator's node.start, node.stop or node.restart,
///                       answered; fields "node", "action", "result" (ok or the refusal's code), "detail" when set; told before the
///                       node records the request causes)
///   diagnostic          node <n> <code>: <detail>   (the framework's own observation about a node: ear.close-overdue,
///                       ear.close-late, ear.fade-unacknowledged, ear.barrier-overdue; its fields, such as "ms", between
///                       code and detail)
///                       | <code>: <detail>   (one that names no node: ear.data-loop-wedged, with no "node" field;
///                       ear.main-loop-stalled with "ms" and "in" (the call the main loop is in, when known) and
///                       ear.main-loop-resumed with "ms", the stall's length, both from the watchdog's thread)
///                       with "subject" when the code has one, "active" and "count" (NodeDiagnostic)
///                       | ear.internal-error: ear's own bug, caught, with "callback" and, when it fails one, "node"
///                       (docs/output-records.md#diagnostic; its detail "<callback> threw[ during <where>]: <what>")
///                       | ear.graph-lost-cycles (no node: "cycles", "stalls", "ms" since the last, "totalCycles") and
///                       node <n> ear.node-missed-cycles ("missed", "overruns" since the last, "totalMissed",
///                       "totalOverruns"), as CounterWatch paces it, and node <n> ear.sink-dropped or
///                       ear.source-shortfall ("companion", "frames" since the last, "totalFrames"), which CounterWatch
///                       paces and NodeHost keeps and tells as its own
///                       (docs/engine.md#reporting-the-counters)
/// Records a full queue dropped are counted: the next record carries "dropped":<n>, and its msg says so.
/// Log records are paced per node, or per source when unattributed (captured stderr, PipeWire, a library): a burst of
/// logBurst passes, then one a second, so a library that floods its output cannot push node states, routes and notes
/// out of the queue. What was held back is counted: the source's next record that passes carries "heldBack":<n>, and
/// its msg says so (a flood that stops is counted on that source's next line, not before).
/// Every log record is also told to the line listeners, and every diagnostic that no node the wire holds carries to
/// the graph diagnostic listeners (docs/control-port.md#logs, docs/control-port.md#graph-diagnostics): one pace, so the
/// wire's lines are standard output's line for line, and one home for each diagnostic's sentence.
/// Thread-safe: every call takes one lock while it encodes and offers, never while anything is written.
class StatusLog final : public NodeHealthListener,
						public NodeNoteListener,
						public RouteStatusListener,
						public GraphFileListener,
						public NodeDiagnosticListener,
						public NodeStatusListener,
						public EngineDiagnosticListener,
						public ActionListener,
						public InternalErrorListener,
						public CounterListener,
						public DesiredNodeListener,
						public GestureListener,
						public LogSink {
public:
	static constexpr int logBurst = 32;
	/// How often a node's still record may follow its last while what it waits for changes
	/// (docs/output-records.md#node).
	static constexpr std::chrono::seconds stillPace{10};
	explicit StatusLog(OutputLines& out, WallClock clock = &std::chrono::system_clock::now,
	                   PaceClock pace = &std::chrono::steady_clock::now);
	void nodeChanged(const NodeHealth& health) override;
	void nodeGone(const NodeName& node, std::uint64_t droppedFrames) override;
	void supersededGone(const NodeName& node, std::uint64_t droppedFrames) override;
	void nodeSays(const NodeName& node, const std::string& text) override;
	void nodeDiagnostic(const NodeName& node, const NodeDiagnostic& diagnostic) override;
	/// A superseded or gone node's: the same record, and its leaked configuration's close-overdue and close-late are an
	/// ear-wide entry (docs/control-port.md#graph-diagnostics).
	void supersededDiagnostic(const NodeName& node, const NodeDiagnostic& diagnostic) override;
	/// Any thread, before or while records are told: each record from then on is told to `listener` too, which
	/// outlives this encoder.
	void subscribeLines(LogLineListener& listener);
	void subscribeGraphDiagnostics(GraphDiagnosticListener& listener);
	/// A node's status records and events (docs/output-records.md#status, docs/output-records.md#event), as NodeHost
	/// paces them; every node's, a superseded one's included.
	void statusWritten(const NodeName& node, const StatusWrite& write) override;
	void statusReset(const NodeName& node, std::span<const FieldValue> fields) override;
	void eventRaised(const NodeName& node, const RaisedEvent& event) override;
	/// Standard output hears every node, as its health listener does.
	bool hearsSuperseded() const noexcept override { return true; }
	void engineDiagnostic(const EngineDiagnostic& diagnostic) override;
	void routeChanged(const RouteStatus& status) override;
	void graphFileChanged(const GraphFileChanged& change) override;
	void graphFileWritten(const std::string& version) override;
	/// The desired graph's changes, observed: one param record per retuned key (docs/output-records.md#param), its
	/// cause the graph-file record's told just before the commit. Nothing else of the graph is written from here.
	void nodeAdded(const NodeSpec& node, std::shared_ptr<const NodeConfig> config) override;
	void nodeUpdated(const NodeSpec& node, std::shared_ptr<const NodeConfig> config) override;
	void nodeChanged(const NodeSpec& node, std::shared_ptr<const NodeConfig> config, const NodeChange& change) override;
	/// A gesture's abort: one param record per reached key, cause aborted (docs/output-records.md#param).
	void gestureChanged(const GestureNote& note) override;
	void nodeRemoved(const NodeName& node) override;
	void graphFileWriteFailed(const std::string& detail);
	void log(const LogEntry& entry) override;
	void actionAnswered(const ActionRecord& record) override;
	/// A bug of ear's own, caught (docs/architecture.md#faults-by-owner), from the thread that caught it.
	void internalError(const InternalError& error) override;
	/// The main-loop watchdog (StallWatch, docs/architecture.md#bounds-the-wedged-data-loop-and-the-watchdog), from its
	/// own thread: a look found the heartbeat
	/// `ms` old, the main loop `in` a call (MainLoopActivity::current(); empty when between calls); and the beats back
	/// after a gap of `ms` between the beats either side.
	/// CounterWatch's records (docs/output-records.md#diagnostic): what the graph lost, and what a node missed or
	/// overran, since the last such record.
	void graphLostCycles(const GraphCounts& total, const GraphCounts& since, std::uint64_t sinceMs) override;
	void nodeMissedCycles(const NodeName& node, const NodeCounts& total, const NodeCounts& since) override;
	void mainLoopStalled(std::int64_t ms, std::string_view in);
	void mainLoopResumed(std::int64_t ms);
	void engineScheduling(bool realtime, std::string_view detail);
	void controlListening(std::string_view address, std::uint16_t port);
	/// Why ear exits with `status` (a folder it cannot open, a port it cannot bind).
	void exiting(int status, std::string_view reason);
	/// A stop has done all ear does (every node removed, the control port closed, ear.conf's last write made): status
	/// 0, reason `stopped`, ear's last record of a clean exit (a library may still log from its teardown after it).
	void stopped();

private:
	/// A record's own fields, in order: each a key and its value as JSON text.
	using Fields = std::vector<std::pair<std::string, std::string>>;
	/// The record's envelope around `fields`, offered under the lock.
	void emit(std::string_view kind, Fields fields, std::string msg);
	/// emit, then `tell(t)` under the same lock with the record's t, so the listeners hear records in their order.
	template <class Tell> void emit(std::string_view kind, Fields fields, std::string msg, const Tell& tell);
	/// A node-less diagnostic's record and its note to the graph diagnostic listeners (`note`'s t and msg filled).
	void emitGraphDiagnostic(Fields record, std::string msg, GraphDiagnosticNote note);
	/// A node diagnostic's record; one the wire does not hold (`superseded`, or a name no longer wanted) of
	/// ear.close-overdue or ear.close-late also an ear-wide entry.
	void diagnosticRecord(const NodeName& node, const NodeDiagnostic& diagnostic, bool superseded);

	/// A node's health as last told, when its phase began and its last still record, on the pace clock.
	struct Seen {
		NodeHealth health;
		std::chrono::steady_clock::time_point since;
		std::optional<std::chrono::steady_clock::time_point> still{};
		std::vector<WaitingFor> written{}; // the list the last still record wrote, in this phase
		std::optional<std::chrono::steady_clock::time_point> changeBegan{}; // a change in place's first reconfiguring
	};
	/// A node's removed record.
	void removed(const NodeName& node, std::uint64_t droppedFrames);
	/// One node's or source's pace: tokens up to logBurst, one more a second.
	struct Pace {
		double tokens;
		std::chrono::steady_clock::time_point at;
		std::uint64_t heldBack = 0;
	};

	OutputLines& out_;
	WallClock clock_;
	PaceClock pace_;
	std::map<std::string, Pace, std::less<>> paces_;   // under mutex_
	std::map<NodeName, Seen, std::less<>> nodes_;      // under mutex_
	std::map<NodeName, Seen, std::less<>> superseded_; // under mutex_: superseded nodes still closing
	std::mutex mutex_;
	FileChangeCause lastCause_ = FileChangeCause::edit; // under mutex_: the last graph-file record's cause
	std::optional<std::string> lastGesture_;            // under mutex_: the gesture whose end it committed
	std::string lastGestureReason_;                     // under mutex_: that end's release reason
	std::uint64_t seq_ = 0;
	std::uint64_t dropped_ = 0;
	std::vector<LogLineListener*> lineListeners_;               // under mutex_
	std::vector<GraphDiagnosticListener*> diagnosticListeners_; // under mutex_
	std::set<NodeName, std::less<>> held_;                      // under mutex_: the names the wire holds
	/// Under mutex_: a held node's configurations leaked at the close deadline and not yet closed, with the record that
	/// said the last; once its name is no longer wanted they are ear-wide entries (docs/control-port.md#graph-diagnostics).
	struct HeldLeaks {
		std::uint64_t open = 0;
		GraphDiagnosticNote last;
	};
	std::map<NodeName, HeldLeaks, std::less<>> heldLeaks_;
};
} // namespace ear::control
