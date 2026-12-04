#pragma once
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "ear/core/claims.hpp"
#include "ear/core/companions.hpp"
#include "ear/core/counter_watch.hpp"
#include "ear/core/cycle_counters.hpp"
#include "ear/core/desired_graph.hpp"
#include "ear/core/executor.hpp"
#include "ear/core/internal_error.hpp"
#include "ear/core/latency.hpp"
#include "ear/core/log.hpp"
#include "ear/core/loop.hpp"
#include "ear/core/media.hpp"
#include "ear/core/node_lifecycle.hpp"
#include "ear/core/node_status.hpp"
#include "ear/core/program.hpp"
#include "ear/core/realtime_channels.hpp"
#include "ear/core/recording.hpp"
#include "ear/core/sink.hpp"
#include "ear/core/source.hpp"
#include "ear/core/store.hpp"
#include "ear/core/timers.hpp"
namespace ear {
/// What a node still waits for, once its phase has lasted 2 s (docs/control-port.md#node-health): an older node of its
/// name still closing (`name` its name), the engine's block (`block`), a companion (`name`: an engine companion's
/// engine name, `<node>.<suffix>`), a sink's consumer (`consumer`), one of its loops to start (`loop`, `name` the
/// loop's), one of its stores to open (`store`, `name` its file's), one of its recordings to open (`recording`, `name`
/// its path, as asked), one of its claims to be granted (`claim`, `name` its key: "udp:5004";
/// docs/writing-a-node-type.md#claims), its program to start (`program`, `name` the program's: ProgramPath::name();
/// docs/writing-a-node-type.md#programs), or, while recovering, the engine's data loop to answer before its attempt
/// (`dataLoop`; docs/architecture.md#recovery).
struct WaitingFor {
	enum class Kind { olderNode, block, companion, consumer, loop, store, recording, claim, program, dataLoop };
	Kind kind;
	std::string name{}; // olderNode, companion, loop, store, recording, claim and program only
	friend bool operator==(const WaitingFor&, const WaitingFor&) = default;
};
/// "older-node" | "block" | "companion" | "consumer" | "loop" | "store" | "recording" | "claim" | "program" |
/// "data-loop"
std::string_view waitingKindName(WaitingFor::Kind kind) noexcept;
/// A node's health, the framework's judgement alone (docs/architecture.md#the-node-lifecycle; on the wire:
/// docs/control-port.md#node-health): its state (the phase's
/// colour), why it failed (while failed), its exact phase, what the graph wants of it, why it is stopping or
/// configuring again, what it still waits for (absent until its phase has lasted 2 s, then changed at most once a
/// second), and whether its block is lost. `since` is each listener's, stamped when it is told.
struct NodeHealth {
	NodeName name;
	NodeState state = NodeState::starting;
	std::optional<FailureReason> reason{};
	NodePhase phase = NodePhase::added;
	Wanted wanted = Wanted::running;
	std::optional<NodeCause> cause{};
	std::vector<WaitingFor> waitingFor{};
	bool blockLost = false;
	/// An older node of the name, still closing after a newer node of that name was added: told only to listeners that
	/// hear a superseded node (NodeHealthListener::hearsSuperseded), first with the health it has when superseded.
	bool superseded = false;
	/// reconfiguring only (docs/control-port.md#node-health): the keys the change in flight applies, and the keys changed
	/// since its commit point, which the node takes once it ends.
	std::vector<std::string> keys{};
	std::vector<std::string> next{};
	/// recovering only (docs/architecture.md#recovery): the attempt its wait leads to, from 1, and the wait's length.
	std::uint32_t attempt = 0;
	std::optional<std::chrono::milliseconds> retryIn{};
	/// The newest failure, in every phase after it (once the node runs again too), and when NodeHost heard it, on its
	/// timers' clock.
	struct LastFailure {
		FailureReason failure;
		std::chrono::steady_clock::time_point at;
		friend bool operator==(const LastFailure&, const LastFailure&) = default;
	};
	std::optional<LastFailure> lastFailure{};
	/// failed only: it will not try again by itself, and waits to be asked (docs/architecture.md#recovery).
	bool waitsForStart = false;
	/// recovering only: when its attempt is due, on NodeHost's timers' clock, so whoever sends it says what is left.
	std::optional<std::chrono::steady_clock::time_point> retryAt{};
	friend bool operator==(const NodeHealth&, const NodeHealth&) = default;
};
/// Told after every machine transition that changes any member of a node's health
/// (docs/architecture.md#the-node-lifecycle), so a turn that walks several phases tells each, in order.
class NodeHealthListener {
public:
	virtual void nodeChanged(const NodeHealth& health) = 0;
	/// Everything the node made is gone (its `removed`). droppedFrames: frames its sinks refused (ring full).
	virtual void nodeGone(const NodeName& node, std::uint64_t droppedFrames) = 0;
	/// Whether this listener hears a superseded node: an older node of a name still closing once a newer node of that
	/// name was added (another type, or a name added back by a later commit). The wire keys health by name and holds
	/// the newer node, so the gateway does not; standard output does
	/// (docs/architecture.md#phases-states-and-what-is-wanted).
	virtual bool hearsSuperseded() const noexcept { return true; }
	/// A superseded node is gone (told only to listeners that hear one). The default tells nodeGone.
	virtual void supersededGone(const NodeName& node, std::uint64_t droppedFrames) { nodeGone(node, droppedFrames); }

protected:
	~NodeHealthListener() = default;
};
/// The operator's requests that edit nothing: a node's stop (held in memory, never written), its start, and a restart
/// (docs/architecture.md#the-node-lifecycle; docs/control-port.md#methods). Main thread, never inside another of
/// NodeHost's calls. Each reply comes in the call, after every health change it caused was told; core names no wire
/// code. Each call takes a callback the judged reply reaches before anything it causes, so its `action` record
/// precedes the `node` records (docs/output-records.md#action).
class NodeOperations {
public:
	/// Called once, inside the call, with the reply the aggregate judged, before any hook, barrier or health change it
	/// causes; null: nobody is told. A refusal calls it too (no health change follows).
	using OperationJudged = std::move_only_function<void(const LifecycleReply& reply)>;
	virtual LifecycleReply start(const NodeName& node, OperationJudged judged = {}) = 0;
	virtual LifecycleReply stop(const NodeName& node, OperationJudged judged = {}) = 0;
	virtual LifecycleReply restart(const NodeName& node, OperationJudged judged = {}) = 0;

protected:
	~NodeOperations() = default;
};
/// Why a type action was not done (docs/writing-a-node-type.md#actions): no such node (`unknownNode`), no such action
/// of its type (`unknownAction`), arguments its table refuses (`invalidArgs`, with the key and the walk's text), a node
/// that cannot take it now (`notRunning`, with its phase: a trigger needs the code driving, a call a configuration
/// configured and not tearing down), a configuration torn down before a queued call ran (`restarted`), ear stopping
/// (`stopping`), the handler's refusal (`failed`, its text) and no answer within actionDeadline (`timeout`). Core names
/// no wire code.
struct ActionRefusal {
	enum class Code { unknownNode, unknownAction, invalidArgs, notRunning, restarted, stopping, failed, timeout };
	Code code;
	std::string key{};
	std::string detail{};
	std::optional<NodePhase> phase{};
	friend bool operator==(const ActionRefusal&, const ActionRefusal&) = default;
};
using ActionReply = std::expected<void, ActionRefusal>;
/// How long a call's handler may take to answer: past it the call is answered `timeout` and the handler's late
/// answer is dropped (docs/architecture.md#rates-and-bounds).
inline constexpr std::chrono::milliseconds actionDeadline{10000};
/// A client's request to run one of a node's type actions (docs/writing-a-node-type.md#actions). Main thread, never
/// inside another of NodeHost's calls.
class NodeActions {
public:
	/// Called once, on the main loop: inside the call for a refusal and a trigger, later for a call (its handler's
	/// answer, `restarted` or `stopping` when its configuration was torn down first, `timeout` at actionDeadline).
	using ActionAnswered = std::move_only_function<void(const ActionReply& reply)>;
	/// Action `action` of node `node`'s type, with `args` (an object, or null for none).
	virtual void invoke(const NodeName& node, std::string_view action, const NodeSettings& args,
	                    ActionAnswered answered) = 0;

protected:
	~NodeActions() = default;
};
/// What a node's run says: a sentence, never a state (NodeHandle::say), paced as it says.
class NodeNoteListener {
public:
	virtual void nodeSays(const NodeName& node, const std::string& text) = 0; // main thread
protected:
	~NodeNoteListener() = default;
};
/// One structured field a framework diagnostic carries beside its detail (docs/output-records.md#diagnostic Fields
/// column): a key (a string literal) and a whole number.
struct DiagnosticField {
	std::string_view key;
	std::int64_t value;
	friend bool operator==(const DiagnosticField&, const DiagnosticField&) = default;
};
/// One text field a framework diagnostic carries beside its detail (ear.sink-dropped's `companion`).
struct DiagnosticText {
	std::string_view key;
	std::string value;
	friend bool operator==(const DiagnosticText&, const DiagnosticText&) = default;
};
/// What the framework itself observes about a node (docs/output-records.md#diagnostic), kept per node by code and
/// subject (docs/output-records.md#diagnostic): "ear.close-overdue" (a configuration that did not close within the
/// close deadline, leaked past the close deadline; no field), "ear.close-late" (that configuration closed after all;
/// `ms` since its close began), "ear.claim-wait" (a condition, subject the claim's key: active while a claim waits for
/// its holder, which is closing, "<key> held by node <n>, which is closing"; inactive once it is judged otherwise or its
/// configuration's teardown begins), "ear.fade-unacknowledged" (a planned silence's fade not acknowledged within 100
/// ms, so the barrier was taken unfaded; `ms`), "ear.barrier-overdue" (a barrier not completed within 5 s: the node's
/// configuration and block are leaked; `ms`), "ear.hook-slow" (subject the hook, "configure ran 31 ms", ran past
/// hookSlowBound on the main loop; `ms`; once per node and hook for the node's life:
/// docs/writing-a-node-type.md#rules-the-framework-enforces), "ear.loop-slow" and "ear.loop-source-left" (subject the
/// loop), "ear.reconfigure-fell-back" (a change in place that falls back to a restart; `elapsedMs`),
/// "ear.reconfigure-superseded" (one superseded before its commit point; no field), "ear.retiring-lost" (subject the
/// engine companion a change replaces, lost while it retired: docs/architecture.md#changes-in-place), and
/// "ear.sink-dropped" and "ear.source-shortfall" (subject the companion, from CounterWatch: `companion`, `frames`,
/// `totalFrames`). `code` is a string literal. A condition code is said active, then inactive with the same code and
/// subject; an observation code is never active. `count` is how often a condition became active, or an observation
/// was seen, for the node's life (a restart keeps it); `at` is when NodeHost said it, on its timers' clock.
struct NodeDiagnostic {
	std::string_view code;
	std::string subject{};
	bool condition = false;
	bool active = false;
	std::uint64_t count = 1;
	std::string detail{};
	std::vector<DiagnosticText> texts{};
	std::vector<DiagnosticField> fields{};
	std::chrono::steady_clock::time_point at{};
	friend bool operator==(const NodeDiagnostic&, const NodeDiagnostic&) = default;
};
class NodeDiagnosticListener {
public:
	virtual void nodeDiagnostic(const NodeName& node, const NodeDiagnostic& diagnostic) = 0; // main thread
	/// A superseded node's (or a gone node's leaked configuration's) diagnostic, told in nodeDiagnostic's place to a
	/// listener that hears them, as NodeHealthListener::supersededGone is: standard output's encoder tells these apart,
	/// as the node the wire holds of the name is another (docs/control-port.md#graph-diagnostics). The default tells
	/// nodeDiagnostic. Main thread.
	virtual void supersededDiagnostic(const NodeName& node, const NodeDiagnostic& diagnostic) {
		nodeDiagnostic(node, diagnostic);
	}
	/// Whether this listener hears a superseded node's (or a gone node's leaked configuration's) diagnostics, as
	/// NodeHealthListener::hearsSuperseded: standard output does, the wire does not.
	virtual bool hearsSuperseded() const noexcept { return true; }

protected:
	~NodeDiagnosticListener() = default;
};
/// A framework diagnostic that names no node (docs/architecture.md#bounds-the-wedged-data-loop-and-the-watchdog;
/// docs/output-records.md#diagnostic): "ear.data-loop-wedged", once, when a barrier's invoke has not run within 5
/// s (its detail names the node whose barrier tripped it; `ms` the time it waited).
struct EngineDiagnostic {
	std::string_view code;
	std::string detail;
	std::vector<DiagnosticField> fields;
};
class EngineDiagnosticListener {
public:
	virtual void engineDiagnostic(const EngineDiagnostic& diagnostic) = 0; // main thread
protected:
	~EngineDiagnosticListener() = default;
};
/// What an asynchronous drive hands a block (docs/engine.md#drive-and-fade): the code (null: silence) and which outputs
/// its fades touch, one flag per output in process()'s order (outputs, then inside outputs; a shorter span leaves the
/// rest unfaded), and the ring companions: the sinks (docs/writing-a-node-type.md#sinks), whose taps the block writes
/// after the code (and after the fade, which never touches a sink's bank), and the sources
/// (docs/writing-a-node-type.md#sources), which it plays into their inside input banks before the code, every cycle it
/// runs that code. All are bound in the invoke that applies the request, with the code, and unbound by the next
/// request's (a silence binds none), so a sink takes and a source plays exactly the cycles its code drove. All of it
/// outlives the drive's completion or the block. `ports` are the ports the code was laid out for, whose order its spans
/// come in (docs/engine.md#reshapes): null, the block's own (its last reshape's, else its making's).
struct DriveRequest {
	AudioCode* code = nullptr;
	std::span<const bool> faded;
	std::span<const SinkBinding> sinks{};
	std::span<const SourceBinding> sources{};
	const Ports* ports = nullptr;
};
/// Engine side of a port block. Silent until a drive applies a code. Destroying it removes its ports and their links;
/// after the destructor returns, no process() of any code is running or will run, and no `done` of its requests runs.
class PortBlock {
public:
	virtual ~PortBlock() = default;
	/// Main thread. Carries latency through the block by `plan` from now on, replacing the last plan, and tells the
	/// linked ports what changed, as workOut works it out (docs/engine.md#latency-per-bank-pair). A plan that does not
	/// fit the block's ports is workOut's std::logic_error, thrown here and never later from a peer's report. Ignored by
	/// a block that carries no latency (a test's fake).
	virtual void carryLatency(const LatencyPlan& plan) { static_cast<void>(plan); }
	/// Main thread; returns at once (docs/engine.md#drive-and-fade). The data loop applies the
	/// request inside an invoke, between two cycles, whatever the block's state (PAUSED, its driver gone, its engine
	/// node destroyed): the code, its sinks and sources, and a fade gain reset to the fade-in's start for the faded
	/// outputs together, any
	/// pending fade-out cancelled (its `done` is dropped, never run). From the next cycle no process() of the previous
	/// code runs. `done(P)` then runs on the main loop, never inside this call, with P the position the request takes
	/// effect from (the next cycle's expected position, as takenAt). A block with no data loop applies it on the main
	/// thread and still completes by signal. What `request` points to outlives `done` or the block. Requests to one
	/// block complete in the order they were made, whichever of drive and fadeOut made them.
	virtual void drive(DriveRequest request, std::move_only_function<void(std::uint64_t taken)> done) = 0;
	/// Main thread; returns at once. From the next cycle every faded output ramps linearly to zero over 5 ms
	/// (FrameClock::frames, at least 1 frame) and stays there, the code still running; `done()` runs on the main loop
	/// once a cycle ended at zero (a cycle too large to run counts as one). A block that is not processing (not
	/// STREAMING, or no data loop) completes it by signal, never inline, and so does a block that leaves STREAMING
	/// before the fade ended.
	virtual void fadeOut(std::move_only_function<void()> done) = 0;
	/// Main thread; returns at once (docs/engine.md#holds-and-swaps). From the next cycle every output `outputs` marks
	/// (one entry per output, outputs then inside outputs) ramps to zero over 5 ms and stays there, after the fade and
	/// before the meters, the code still running; `acknowledged()` runs on the main loop once a cycle ended with every
	/// held output at zero (at once, by signal, on a block not processing). Until a release or the next drive. Never asked
	/// while a fade-out waits. The default (a test's fake) acknowledges at once.
	virtual void hold(std::vector<std::uint8_t> outputs, std::move_only_function<void()> acknowledged) {
		static_cast<void>(outputs);
		acknowledged();
	}
	/// Main thread; returns at once: the outputs `outputs` marks ramp back to full gain over 5 ms.
	virtual void release(std::vector<std::uint8_t> outputs) { static_cast<void>(outputs); }
	/// Main thread; returns at once (docs/engine.md#holds-and-swaps): as drive, but the fade and the holds are kept, so
	/// the new code takes the cycles from the next one on with no fade-in: the swap at one position a change in place
	/// commits. `done(P)` as drive's. The default (a test's fake) drives.
	virtual void swap(DriveRequest request, std::move_only_function<void(std::uint64_t taken)> done) {
		drive(request, std::move(done));
	}
	/// Main thread; returns at once (docs/engine.md#reshapes): the block's ports become `next`, its links on the ports
	/// both name kept. A port `next` adds is in the engine on return, silent and metered from its first window; the code
	/// last asked keeps the spans it was laid out for until a drive or swap brings the code for `next`, and a port
	/// `next` drops leaves the engine once no layout the data loop may read names it. Applied in order with the block's
	/// other requests. The default (a test's fake) does nothing.
	virtual void reshape(const Ports& next) { static_cast<void>(next); }
	/// Main thread: runs every `done` whose request the data loop already completed, as the block's completion event
	/// would. A caller calls it before judging any bound, so a main loop that stalled never mistakes a
	/// late dispatch for a late data loop.
	virtual void settle() = 0;
	/// Any thread: the position from which the block runs what it was last driven with (0 before any cycle ran).
	virtual std::uint64_t takenAt() const noexcept = 0;
	/// Main thread: the block's engine node's global id, read once the block was first STREAMING
	/// (pw_filter_get_node_id), so an engine companion links it by id, not by name; before that, or on a
	/// block with no engine node, 0xFFFFFFFF (no id).
	virtual std::uint32_t blockId() const noexcept = 0;
	/// Any thread: the node counters this block's cycles stated, every cycle its process saw (docs/engine.md#counters);
	/// zero before its first cycle.
	virtual NodeCounts counts() const noexcept = 0;
};
class PortBlockEvents { // main thread
public:
	virtual void ready() = 0;                  // processing in the engine; at most once
	virtual void lost(std::string detail) = 0; // engine refused or dropped the block
	/// The block's own callback threw (ear's bug; docs/architecture.md#faults-by-owner): the block is lost for good, and
	/// its node fails lost with `detail` (internalErrorDetail's). At most once, instead of lost.
	virtual void faulted(std::string detail) { lost(std::move(detail)); }

protected:
	~PortBlockEvents() = default;
};
class PortBlockFactory {
public:
	/// Main thread. One engine node named `node` with one 32-bit float mono port per name in
	/// `ports` (public and inside), in EAR's graph group, always processing, silent until a drive.
	/// Its public ports' levels are published through the factory's LevelReader. Refusal is told
	/// via events.lost later, never thrown or told inside this call. events outlives the block. `meters` are the
	/// type's (static storage, docs/writing-a-node-type.md#meters): the block reads them from the code in it in each
	/// level window and publishes them with its ports' levels.
	virtual std::unique_ptr<PortBlock> make(const NodeName& node, const Ports& ports, const AudioFormat& format,
	                                        PortBlockEvents& events, std::span<const MeterDeclaration> meters) = 0;

protected:
	~PortBlockFactory() = default;
};
/// The adapter of each kind of companion and resource a host has
/// (docs/writing-a-node-type.md#configure-and-createof): one member per kind, each null where the host has none, so a
/// new kind is one member here and a host that does not need it (a test's) leaves it out. All given outlive the
/// registry.
struct ResourceAdapters {
	SoundCardCompanions* cards = nullptr;
	RtpReceiverCompanions* receivers = nullptr;
	SinkAdapter* sinks = nullptr;
	SourceAdapter* sources = nullptr;
	RecordingAdapter* recordings = nullptr;
	LoopAdapter* loops = nullptr;
	StoreAdapter* stores = nullptr;
	/// The ports' probe (docs/writing-a-node-type.md#claims); null: a port claim is judged between the host's nodes
	/// only, never against the kernel (a test's host).
	PortProbe* ports = nullptr;
	/// The pipe receivers' adapter (docs/engine.md#pipe-receivers); null: the host has none.
	PipeReceiverCompanions* pipeReceivers = nullptr;
	/// The programs' adapter (docs/writing-a-node-type.md#programs); null: the host has none.
	ProgramAdapter* programs = nullptr;
	/// Where every configuration's runtime files go (runtimePath: a pipe receiver's FIFO, a program's feed and files):
	/// ear's runtime folder, main.cpp's (docs/architecture.md#boot-and-stop). Empty: the host has none, and a pipe
	/// receiver or a program is refused at its call, "no runtime folder in this host".
	std::string runtimeFolder{};
	/// The media folder (docs/writing-a-node-type.md#the-media-folder); null: the host has none, and cx.media() throws
	/// "no media folder in this host".
	MediaFolder* media = nullptr;
};
/// The resource registry (docs/writing-a-node-type.md#configure-and-createof): one adapter per kind of companion and
/// resource, so a new kind is one adapter here and nothing more in NodeHost's constructor. A kind the host
/// has no adapter for is refused at the context call that asks for it, as an adapter's refusal is: the node fails
/// start-failed "no <kind> in this host" (a recording: "cannot open <path>: no recordings folder", as a recordings
/// adapter tells why a path cannot be opened).
class ResourceRegistry {
public:
	explicit ResourceRegistry(const ResourceAdapters& adapters) noexcept : adapters_(adapters) {}
	/// Every kind given.
	ResourceRegistry(SoundCardCompanions& cards, RtpReceiverCompanions& receivers, SinkAdapter& sinks,
	                 SourceAdapter& sources, RecordingAdapter& recordings) noexcept
		: ResourceRegistry(ResourceAdapters{&cards, &receivers, &sinks, &sources, &recordings}) {}
	/// Every kind but recordings, for hosts that run no "file" node (tests).
	ResourceRegistry(SoundCardCompanions& cards, RtpReceiverCompanions& receivers, SinkAdapter& sinks,
	                 SourceAdapter& sources) noexcept
		: ResourceRegistry(ResourceAdapters{&cards, &receivers, &sinks, &sources, nullptr}) {}
	/// The engine companions' adapters (docs/engine.md#engine-companions); null: the host has none.
	SoundCardCompanions* adapterFor(const SoundCardShape&) const noexcept { return adapters_.cards; }
	RtpReceiverCompanions* adapterFor(const RtpReceiverShape&) const noexcept { return adapters_.receivers; }
	/// The recordings' adapter (CreateOf::recording; docs/writing-a-node-type.md#recordings); null: the host has none,
	/// and every recording is refused "no recordings folder".
	RecordingAdapter* recordings() const noexcept { return adapters_.recordings; }
	/// The sinks' adapter (CreateOf::attach; docs/writing-a-node-type.md#sinks); null: the host has none.
	SinkAdapter* sinks() const noexcept { return adapters_.sinks; }
	/// The sources' adapter (CreateOf::attach; docs/writing-a-node-type.md#sources); null: the host has none.
	SourceAdapter* sources() const noexcept { return adapters_.sources; }
	/// The loops' adapter (a spec's loops; docs/writing-a-node-type.md#loops); null: the host has none.
	LoopAdapter* loops() const noexcept { return adapters_.loops; }
	/// The stores' adapter (a spec's stores; docs/writing-a-node-type.md#stores); null: the host has none.
	StoreAdapter* stores() const noexcept { return adapters_.stores; }
	/// The ports' probe (claims); null: the host probes no port.
	PortProbe* ports() const noexcept { return adapters_.ports; }
	PipeReceiverCompanions* adapterFor(const PipeReceiverShape&) const noexcept { return adapters_.pipeReceivers; }
	/// The programs' adapter (CreateOf::program; docs/writing-a-node-type.md#programs); null: the host has none.
	ProgramAdapter* programs() const noexcept { return adapters_.programs; }
	/// ear's runtime folder; empty: the host has none.
	const std::string& runtimeFolder() const noexcept { return adapters_.runtimeFolder; }
	/// The media folder (CreateOf::media); null: the host has none.
	MediaFolder* media() const noexcept { return adapters_.media; }

private:
	ResourceAdapters adapters_;
};
/// How long a run's teardown may wait on other threads (teardown steps 3 and 4) before the framework stops waiting.
inline constexpr std::chrono::milliseconds defaultCloseDeadline{10'000};
/// How long a planned silence's fade-out may go unacknowledged before the barrier is taken unfaded
/// (docs/architecture.md#bounds-the-wedged-data-loop-and-the-watchdog; ear.fade-unacknowledged). It judges one block,
/// never the data loop.
inline constexpr std::chrono::milliseconds fadeAcknowledgeBound{100};
/// How long a barrier (a drive or a silence, applied inside its invoke) may go uncompleted before the data loop is
/// judged wedged (ear.barrier-overdue, ear.data-loop-wedged).
inline constexpr std::chrono::milliseconds barrierCompletionBound{5'000};
/// How long a phase lasts before its waitingFor reaches health, and how often it may change after
/// (docs/control-port.md#node-health, docs/architecture.md#the-node-lifecycle).
inline constexpr std::chrono::milliseconds waitingForDelay{2'000};
inline constexpr std::chrono::milliseconds waitingForPace{1'000};
/// A hook that ran longer than this on the main loop is ear.hook-slow (docs/writing-a-node-type.md#the-class;
/// docs/output-records.md#diagnostic).
inline constexpr std::chrono::milliseconds hookSlowBound{20};
/// The status tick's pace: at most one tick per 33 ms, all nodes together (docs/architecture.md#rates-and-bounds).
inline constexpr std::chrono::milliseconds statusTickPace{33};
/// One live member's new value (NodeHost::setLive): its index among the type's live members
/// (AnySettingsTable::liveIndexOf) and its slot's bits.
struct LiveWrite {
	std::size_t member;
	std::uint64_t bits;
};
/// Why a gesture's tick may not play (docs/architecture.md#gestures): the key it names and the refusal's whole text.
struct LiveRefusal {
	std::string key;
	std::string detail;
};
/// The nodes' live values as a gesture moves them (docs/architecture.md#gestures): NodeHost's, a fake in a test. Main
/// thread.
class LiveTarget {
public:
	/// As NodeHost::setLive.
	virtual void setLive(const NodeName& node, std::span<const LiveWrite> writes) = 0;
	/// Whether wanted node `node` may play its live values with `writes` in place: each written value against its
	/// row's range, then its type's check of its newest committed settings with those live values
	/// (NodeConfig::checkLive). A refusal of the type's check names `writes`' first key. Nothing to refuse for a node
	/// with no committed settings, or no wanted node of the name.
	virtual std::expected<void, LiveRefusal> checkLive(const NodeName& node,
	                                                   std::span<const LiveWrite> writes) const = 0;
	/// Live member `member`'s value as wanted node `node`'s newest committed settings hold it (NodeConfig::liveValues):
	/// what a gesture's end or abort returns the slot to; nothing when there is no wanted node of the name or it holds
	/// no committed settings.
	virtual std::optional<std::uint64_t> committedLive(const NodeName& node, std::size_t member) const = 0;

protected:
	~LiveTarget() = default;
};

class NodeHost final : public DesiredNodeListener,
					   public NodeOperations,
					   public NodeActions,
					   public NodeCounterSource,
					   public CounterListener,
					   public LiveTarget {
public:
	/// All outlive it. `mainLoop` runs on the thread that calls everything below; a run reaches it through there (its
	/// events, its sinks' and loops' `closed`). `timers` run there too. Made on that thread, which it marks as
	/// the main loop's (onMainLoop, loop.hpp).
	NodeHost(AudioFormat format, PortBlockFactory& blocks, ResourceRegistry& resources, Executor& mainLoop,
	         Timers& timers, std::chrono::milliseconds closeDeadline = defaultCloseDeadline);
	~NodeHost(); // precondition: stopAll completed (or no node was ever added)
	void subscribe(NodeHealthListener& listener);
	void subscribeNotes(NodeNoteListener& listener);
	void subscribeDiagnostics(NodeDiagnosticListener& listener);
	/// Where each node's status and events go (docs/architecture.md#status-and-events): its changes as standard output
	/// writes them, the wire's coalesced changes, its resets and its events. Main thread, before the first node.
	void subscribeStatus(NodeStatusListener& listener);
	/// The bell every configuration's realtime channels ring after a cycle its code wrote in
	/// (docs/architecture.md#the-realtime-channels); it outlives the host. Main thread, before the first node.
	void ringWith(RealtimeBell& bell);
	/// The bell rang (its owner's call, on the main loop): the tick is armed, which drains every node's realtime
	/// channels with its queue.
	void realtimeRung();
	/// Whether the engine's data loop answers (docs/architecture.md#recovery): told at each main-loop heartbeat, true
	/// when the data loop ran the ping posted at the beat before. While it does not, a recovery attempt whose wait
	/// ended is held, its node waiting for `data-loop`, and made at the first beat that says it answers again; an
	/// operator's request and a change are not held. Main thread. Before the first beat it answers.
	void dataLoopAnswers(bool answers);
	void subscribeEngineDiagnostics(EngineDiagnosticListener& listener);
	/// Where each span of counts begins and ends (docs/engine.md#reporting-the-counters): countsBegan when a node is added,
	/// its serial the span; countsEnded with its final counts as it goes, before its nodeGone or supersededGone. Main
	/// thread, before the first node. Also companionsEnded, with a configuration's sinks' and
	/// sources' final counts, as it ends (teardown step 5, or a leak).
	void subscribeCounts(NodeCountsListener& listener);
	/// Where a node's companion list goes whenever an entry is added or removed or its `ready` changes
	/// (docs/engine.md#companions-in-a-nodes-list): told at configure's applied return (a source ready, the rest not),
	/// before the health a companion's readiness allows, and empty at teardown step 1, after the health that began
	/// the teardown; a stop keeps it. Only the node a client holds tells: never a superseded node. A move of a counter alone is CounterWatch's to tell. Main thread, before the first node.
	void subscribeCompanions(NodeCompanionsListener& listener);
	/// Where log entries attributed to a node go: the framework's own (source "ear", on the main thread: a stop() that
	/// threw during a teardown, whose fault is dropped, docs/writing-a-node-type.md#rules-the-framework-enforces), and
	/// each node handle's log (docs/writing-a-node-type.md#the-node-handle), called on the thread that logs, so `sink`
	/// takes entries from any thread. Main thread, before the first node: each configuration keeps the sinks it began
	/// with.
	void subscribeLog(LogSink& sink);
	/// Where a bug of an adapter's that NodeHost caught is told, before its node fails lost
	/// (docs/architecture.md#faults-by-owner): a sink or source adapter's std::logic_error inside a context
	/// call, a port block factory's or engine companion adapter's throw in the flush, a store adapter's throw in one of a
	/// store's I/O jobs and a recording adapter's std::logic_error (or no file) in a recording's open, each told once
	/// its completion lands. Main thread.
	void subscribeInternalErrors(InternalErrorListener& listener);
	/// starting; port block made (in the turn's flush, once no older block of the name exists); then a configuration
	/// (docs/architecture.md#the-node-lifecycle; docs/writing-a-node-type.md#configure-and-createof):
	/// config.make(context) makes its instance (the type's class), whose
	/// configure acquires only, through CreateContext, and gives the code
	/// (every rule the type breaks, caught by it or not, and a configure that throws, fail the node
	/// start-failed); the engine companions it asked for are made once the block is
	/// ready, in request order, named "<node>.<suffix>" ("playback" / "capture" for cards, "rtp" for the receiver);
	/// once every resource is ready the code is prepared; once the block is
	/// ready the code drives it (PortBlock's asynchronous drive, fading in every output the code writes: public outputs
	/// and inside outputs, which feed a card), and the node is running once that drive completed, when the instance's
	/// start() is called; its stop() is called once before each silence that follows a start() that returned
	/// (docs/writing-a-node-type.md#the-class). The making and configure (timed together as `configure`), start() and
	/// stop() are each timed: one past hookSlowBound is ear.hook-slow, once per node and hook. Every planned silence (a
	/// restart, a removal, a failure, stopAll) first fades those outputs out over 5 ms (unacknowledged within 100 ms:
	/// ear.fade-unacknowledged and the silence unfaded); a drive or silence not completed within 5 s marks the data
	/// loop wedged (ear.barrier-overdue, then ear.data-loop-wedged once): from then on NodeHost makes no PipeWire call,
	/// every configuration, block and engine companion it would end is leaked (leaked()), and a node added fails
	/// engine-refused "the data loop is wedged" without a block. Every bound first settles the block, so a completion a
	/// stalled main loop has not yet dispatched is never judged late. A failure fails the node and tears its
	/// configuration down; its port block stays. A name added back gets its block in the flush that destroys the older
	/// block of the name (T1), and its configuration once the older node of the name is gone.
	///
	/// Health is told after every transition that changes any of its members, what the node waits for once its
	/// phase has lasted 2 s and then at most once a second. A node added disabled keeps its block, silent, and is
	/// never configured (T19).
	void nodeAdded(const NodeSpec& node, std::shared_ptr<const NodeConfig> config) override;
	/// Restart: the barrier (a drive with no code, once it completed), release(); engine companions destroyed; sinks
	/// closed; loops finished and closed; then, on the main loop, the code destroyed, then the instance, the
	/// recordings and the config; then a new configuration from `config` as in nodeAdded. The port block and routes
	/// stay. An update arriving during a restart replaces the config to start; one on a failed node configures it again
	/// once its failed configuration is gone. If the block was lost: nothing starts, the node stays failed.
	void nodeUpdated(const NodeSpec& node, std::shared_ptr<const NodeConfig> config) override;
	/// The plan's outcome (docs/architecture.md#restarts-and-changes-of-settings): restart as nodeUpdated (a stopped
	/// node rests stopped again); disable tears the configuration down (stop() and the fade if it runs), drops the
	/// node's stop and keeps its block and routes (T20, T21); enable configures it afresh (T22); stored keeps the
	/// config for the enable; reshape restarts it with its block reshaped between the configurations, or takes it in
	/// place (docs/architecture.md#reshapes); a node with no configuration reshapes its block at once; unchanged does
	/// nothing.
	void nodeChanged(const NodeSpec& node, std::shared_ptr<const NodeConfig> config, const NodeChange& change) override;
	/// stopping; the barrier, then the port block's destruction queued into the turn's flush and the configuration torn
	/// down as the restart's; nodeGone once both are gone (the flush ran the destruction). Others untouched.
	void nodeRemoved(const NodeName& node) override;
	/// A replace (another type under the name) is a removal and an addition of the name; the older node tells only the
	/// listeners that hear a superseded node. A change of ports is no replace: nodeChanged, a reshape
	/// (docs/architecture.md#reshapes).
	void nodeReplacing(const NodeName& node, const NodeChange& change) override;
	void nodeReplaced(const NodeSpec& node, std::shared_ptr<const NodeConfig> config,
	                  const NodeChange& change) override;
	/// NodeOperations: stop holds the node's stop (a running node fades, is silenced and rests stopped keeping its
	/// configuration), start clears it (a failed node retries), restart tears the configuration down and configures it
	/// again. Refused: stopping during stopAll, unknown-node for a name no wanted node has, node-disabled, and
	/// not-restartable (docs/control-port.md#error-codes).
	/// `judged` is called right after the aggregate judged, before what it caused is carried out.
	LifecycleReply start(const NodeName& node, OperationJudged judged = {}) override;
	LifecycleReply stop(const NodeName& node, OperationJudged judged = {}) override;
	LifecycleReply restart(const NodeName& node, OperationJudged judged = {}) override;
	/// NodeActions (docs/writing-a-node-type.md#actions): a trigger moves its counter in the configuration's realtime
	/// channels and is answered at once; a call is posted to its loop as work from outside (NodeLoop::postFromOutside)
	/// and answered with its handler's answer, on the main loop. Refused: stopping during stopAll, unknown-node,
	/// unknown-action, invalid-args, not-running.
	void invoke(const NodeName& node, std::string_view action, const NodeSettings& args,
	            ActionAnswered answered) override;
	/// `closed` proves the graph takes no more edits, so no nodeAdded, nodeUpdated or nodeRemoved
	/// can follow (one would throw std::logic_error: a wiring bug). Every node: stopping; torn
	/// down; gone. `allGone` runs once on the main thread after the last (at once if none).
	void stopAll(GraphClosed closed, std::move_only_function<void()> allGone);
	/// Nodes not gone, in arrival order (a removed node still stopping comes before a newer node
	/// of the same name).
	std::vector<NodeHealth> health() const;
	/// The node counters of the newest node of this name not yet gone, from its add (docs/engine.md#counters): what its
	/// block counts now, or counted before it went, so they never step back (a change of ports keeps the block); none
	/// when no such node is left.
	std::optional<NodeCounts> counts(const NodeName& node) const override;
	/// The counts of this span of counts (NodeCountsListener): its newest node not yet gone's; none once the span
	/// ended.
	std::optional<NodeCounts> spanCounts(std::uint64_t span) const override;
	/// The companions of the newest node of this name not yet gone (docs/engine.md#companions-in-a-nodes-list): its
	/// configuration's, in request order, each sink's `dropped` and source's `shortfall` read now; empty when there is
	/// no such node, it has no configuration, its configure failed, or its teardown began. Main thread.
	std::vector<CompanionView> companionsOf(const NodeName& node) const;
	/// The same for the newest node of this span of counts not yet gone.
	std::vector<CompanionView> spanCompanions(std::uint64_t span) const override;
	/// The diagnostics the newest node of this name not yet gone has been told, one per code and subject in the order
	/// each was first said, each as last said (docs/output-records.md#diagnostic); empty when there is no such node.
	/// Main thread.
	std::vector<NodeDiagnostic> diagnosticsOf(const NodeName& node) const;
	/// The status view of the newest node of this name not yet gone (docs/architecture.md#status-and-events): every
	/// field in declaration order; empty when there is no such node or it never configured. Main thread.
	std::vector<FieldValue> statusOf(const NodeName& node) const;
	/// The status tick now, whatever its pace: every node's records drained and its book's paces judged. The type
	/// harness's (docs/writing-a-node-type.md#testing-a-type). Main thread.
	void drainStatus();
	/// CounterWatch's ear.sink-dropped or ear.source-shortfall (CounterListener), kept on the newest node of the name
	/// not yet gone and told every NodeDiagnosticListener, as NodeHost's own are. Main thread.
	void companionFramesLost(const NodeName& node, const CompanionView& companion, std::uint64_t frames,
	                         std::uint64_t totalFrames) override;
	/// What was leaked and may still be reached, never freed: configurations left running past the close deadline or on
	/// a wedged data loop, and the blocks and engine companions a wedged loop kept. Their threads may still post to
	/// `mainLoop` or touch engine objects at any time, so while any counts the process must end without destroying
	/// those (main.cpp ends with std::_Exit). A configuration leaked at the close deadline that closed late
	/// (ear.close-late, docs/architecture.md#teardown-by-dependency) no longer counts: nothing of it runs, and it
	/// is freed in a later turn.
	std::size_t leaked() const noexcept;
	/// Moves live members of wanted node `node` (docs/architecture.md#live-values): its live values and its
	/// configuration's slots at once, published as one batch, in any phase; with no configuration only the live values,
	/// which seed the next. Main thread. An unknown node or member is a caller's bug: std::logic_error.
	void setLive(const NodeName& node, std::span<const LiveWrite> writes) override;
	std::expected<void, LiveRefusal> checkLive(const NodeName& node, std::span<const LiveWrite> writes) const override;
	std::optional<std::uint64_t> committedLive(const NodeName& node, std::size_t member) const override;
	/// The newest node of name `node`'s live values, every live member's slot bits in order; none for a name no node
	/// has.
	std::vector<std::uint64_t> liveValues(const NodeName& node) const;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};
} // namespace ear
