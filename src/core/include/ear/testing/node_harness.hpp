// Running a node type without PipeWire (docs/writing-a-node-type.md#testing-a-type): one real NodeHost over in-memory
// fakes, so a type's tests and NodeHost cannot disagree on any rule. NodeHarness takes any NodeType by names (the
// all-type tests get theirs from the generated list, typeless);
// TypeHarness (type_harness.hpp) adds the spec's bank handles. The test's thread stands in for the main loop and the
// realtime thread both: every call pumps the harness's manual executor until nothing is queued, so each returns with
// the transition it asked for applied as far as the fakes allow. The harness does not observe a class's start() and
// stop(): their pairing is node_host_test.cpp's. The block fake holds outputs and swaps codes by the real block's rule
// (HoldRamp: docs/engine.md#holds-and-swaps). The store fake is an in-memory disk under the real store policy, its jobs on an I/O executor run on the
// test's thread as each call settles (or, with holdIo, at runIo()). The fake clock (advance) runs every main-loop timer NodeHost arms, each companion's readiness
// deadline included (docs/engine.md#readiness-deadlines), and every loop's timer. The loop fake runs each of the node's
// loops on the test's thread (docs/writing-a-node-type.md#loops): a queue and the fake clock's timers per loop, its
// kind kept (a strand's handlers run with StrandScope, so onStrand() judges them); started when the framework asks (at
// once, or, with holdLoops, at loopsReady()), its work run only by runLoops(), its timers fired only by advance(), its
// watches by runLoops() once rung (a source's clock wake) or readable(fd); a teardown turns each loop until it finished
// and closed, and a source a state left armed fails the call that tore it down (std::logic_error naming the loop)
// unless allowSourcesLeft. Where a fake acts as the engine does it runs the engine's own rule: the block's fade and
// stamps (ear/core/block_rules.hpp), its cycle facts (CycleAccount, over the harness's own cut record: loseCycles), its
// latency (workOut, with no peers), and an engine companion's bank as NodeHost names it. The sink fake is core's own
// SinkRing (every rule of a sink's rings) with its consumer on the test's thread: begin at configure's return (or, with
// holdSinks, at ready(bank)), each chunk drained at once from the tap written after the fade in process(), in two calls
// where it wraps the ring's end (a ring of sinkRingFrames, or the type's own size), finish at the close. The source
// fake is core's own SourceRing (every source rule, by the block's own SourceRing::play, with the type's clock if it
// gave one), its writer never waiting: the test feeds it (feed), process() plays it into its bank before the code, and
// the test reads what its last tick did (lastPlayed, exactly what a clock was told) and its shortfall.
#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>
#include "ear/core/companions.hpp"
#include "ear/core/cycle_counters.hpp"
#include "ear/core/cycle_facts.hpp"
#include "ear/core/desired_graph.hpp"
#include "ear/core/log.hpp"
#include "ear/core/loop.hpp"
#include "ear/core/node_host.hpp"
#include "ear/core/node_lifecycle.hpp"
#include "ear/core/program.hpp"
#include "ear/core/sink.hpp"
#include "ear/core/source.hpp"
namespace ear::testing {

/// A test's own FIFO part for the pipe receiver on `bank`: outside a configure, where no context hands one out. The
/// one maker beside the context's attach (part::Fifo's constructor is private), defined in this library, which no
/// node type links.
struct FifoMaker {
	static part::Fifo on(std::string bank);
};
inline part::Fifo fifoOn(std::string bank) { return FifoMaker::on(std::move(bank)); }

/// One call a sink's fake made of its consumer's consume (on the test's thread, at once), copied, with the stamp it
/// carried: a chunk split at the ring's end is two, the second's stamp advanced (docs/engine.md#sinks).
struct SeenChunk {
	std::vector<float> interleaved;
	std::uint32_t frames;
	ChunkStamp stamp;
};

/// What the fakes made for one companion the configuration asked for (an engine companion, a sink or a source), by
/// bank, in request order.
struct CompanionFake {
	CompanionKind kind;
	std::string bank;
	NodeName
		name; // "<node>.playback", "<node>.capture", "<node>.rtp", "<node>.pipe"; a sink's or source's "<node>.<bank>"
	std::variant<SoundCardShape, RtpReceiverShape, PipeReceiverShape, SinkShape, SourceShape> shape;
	bool made = false;      // an engine companion: the flush made it (the block was ready); a sink, a source: at once
	bool ready = false;     // an engine companion: ready(bank) told it; a sink: its consumer began; a source: at once
	bool destroyed = false; // an engine companion destroyed, a sink closed (its consumer finished), a source freed
	std::vector<SeenChunk> chunks; // a sink's, in order
	std::string fifo{};            // a pipe receiver's CompanionTarget::fifo
};

/// One framework diagnostic the node got (NodeDiagnosticListener), in order.
/// A node's carries its subject, whether active and its count (docs/output-records.md#diagnostic); one that names no
/// node has none and is never active.
struct SeenDiagnostic {
	std::string code;
	std::string detail;
	std::vector<std::pair<std::string, std::int64_t>> fields;
	std::string subject{};
	bool active = false;
	std::uint64_t count = 1;
};

/// One status record standard output would write (NodeStatusListener::statusWritten), or a reset (`reset`, no
/// field), in order (docs/writing-a-node-type.md#testing-a-type).
struct SeenStatus {
	std::string field;
	StatusValue from;
	StatusValue to;
	std::uint64_t heldBack = 0;
	bool reset = false;
};
/// One event the node raised, past its event pace, in order: its arguments by name and its sentence filled.
struct SeenEvent {
	std::string code;
	EventSeverity severity;
	std::vector<std::pair<std::string, StatusValue>> args;
	std::string msg;
	/// When it was written: its writer's stamp on the harness's clock, or, raised from process, its cycle's start
	/// (GraphCycle::startNs on the steady clock).
	std::chrono::steady_clock::time_point at{};
};

/// One bug of an adapter's NodeHost caught and told (InternalErrorListener), before its node failed lost, in order.
struct SeenInternalError {
	std::string callback;
	std::string node;
	std::string where;
	std::string what;
};

/// One program a configuration launched (ProgramAdapter::launch on the harness's fake), in order, over every
/// configuration: what NodeHost resolved for it, and what happened to it.
struct ProgramFake {
	ProgramLaunch launch;
	bool started = false; // told started: at its launch, or with holdPrograms at programStarted
	/// Told ready: at its launch; with holdPrograms at programStarted when it needs nothing, else at programReady.
	bool ready = false;
	bool stopped = false;   // RunningProgram::stop was called: its teardown began
	bool ended = false;     // told refused or exited
	bool destroyed = false; // its RunningProgram was destroyed (teardown step 5)
};

/// How a lost cycle was lost, for NodeHarness::loseCycles (docs/writing-a-node-type.md#lost-cycles).
enum class Lost : std::uint8_t {
	cut,          // the driver cut it short: a stall of the graph
	notScheduled, // the driver ran it whole without the block: the block was paused
};

/// How a harness runs (outside the class, so a default argument can use its member initializers).
struct HarnessOptions {
	AudioFormat format = {.rate = SampleRate::fixed<48000>(), .maxBlock = 256};
	NodeName node = "node";
	/// A host with no recordings folder: every recording is refused ("cannot open <path>: no recordings folder").
	bool noRecordingsFolder = false;
	/// A host with no media folder: cx.media() throws ("no media folder in this host").
	bool noMediaFolder = false;
	bool autoComplete = true; // fades acknowledged and barriers completed as soon as posted
	/// The status tick runs only at drain() and as the fake clock reaches it, not as each call settles.
	bool holdStatus = false;
	bool holdSinks = false; // each sink's consumer begins only at ready(bank), not at configure's return
	/// Each sink's ring in frames, in place of the size the type asked for (rounded up to a power of two, as the
	/// engine's is): a ring that a test's cycles do not divide makes the sink hand chunks split at its end, as the
	/// engine's does (docs/engine.md#sinks).
	std::optional<std::uint32_t> sinkRingFrames;
	/// Each loop starts only at loopsReady(), not when the framework asks.
	bool holdLoops = false;
	/// Every loop the framework asks for cannot start, with this as the adapter's reason.
	std::optional<std::string> refuseLoops{};
	/// A source a loop's state left armed is only said (ear.loop-source-left), not a std::logic_error.
	bool allowSourcesLeft = false;
	/// The I/O executor's jobs (a store's open and writes, a recording's open and close) run only at runIo(), not as
	/// each call settles.
	bool holdIo = false;
	/// Each program is told started only at programStarted(index), not at its launch (and ready with it when it needs
	/// nothing, else only at programReady(index)); and a program stopped is told exited only at programExited(index,
	/// ...), not at once (killed by SIGTERM, as the real one is).
	bool holdPrograms = false;
	/// The host's runtime folder (ResourceAdapters::runtimeFolder), which every runtime path the harness resolves
	/// begins with; empty: none, and pipe receivers and programs are refused "no runtime folder in this host".
	std::string runtimeFolder = "/ear-runtime";
	/// Port claims the host's probe refuses (docs/writing-a-node-type.md#claims), by key ("udp:5006"), with "in use" as
	/// the kernel's reason; empty: the host has no probe, and every port its nodes do not hold is granted unprobed.
	std::vector<std::string> refusedPorts{};
};
/// How add() adds the node.
struct AddOptions {
	bool disabled = false;
};

/// Any NodeType, by names.
/// One type action's answer (NodeHarness::invoke): empty until NodeHost answered it, on the main loop.
class ActionAnswer {
public:
	ActionAnswer() : slot_(std::make_shared<std::optional<ActionReply>>()) {}
	bool answered() const noexcept { return slot_->has_value(); }
	/// The answer; std::logic_error while there is none.
	const ActionReply& reply() const {
		if (!*slot_) throw std::logic_error("the action is not answered yet");
		return **slot_;
	}
	/// Where NodeHost's answer lands.
	NodeActions::ActionAnswered teller() const {
		return [slot = slot_](const ActionReply& reply) { *slot = reply; };
	}

private:
	std::shared_ptr<std::optional<ActionReply>> slot_;
};

class NodeHarness {
public:
	using Options = HarnessOptions;
	/// `type` outlives the harness.
	explicit NodeHarness(const NodeType& type, Options options = {});
	/// Removes a node left in the graph and runs its teardown to the end (completing what autoComplete left), so no
	/// thread of a sink outlives the harness.
	~NodeHarness();
	NodeHarness(const NodeHarness&) = delete;
	NodeHarness& operator=(const NodeHarness&) = delete;

	// Settings.
	/// The type's parse: nothing, or the refusal's whole text. The settings add() and change() use.
	std::optional<std::string> parse(const NodeSettings& settings);
	/// The parsed node's ports, inside banks included; std::logic_error before a parse that passed.
	const Ports& ports() const;

	// Operations and the lifecycle's steps (docs/architecture.md#phases-states-and-what-is-wanted), one call per
	// transition.
	using AddOptions = ear::testing::AddOptions;
	/// T1 and, once the fake block is made, T2: NodeHost::nodeAdded; the instance made, configure called, readiness as
	/// far as the fakes allow. {.disabled = true}: T19, nothing configured. std::logic_error after no or a refused parse.
	void add(AddOptions options = {});
	/// The fake block's PortBlockEvents::ready: T5 follows when wanted running (the drive, then start()).
	void blockReady();
	/// The fake block's PortBlockEvents::lost: T13.
	void blockLost(std::string detail);
	/// The newest companion on `bank` becomes ready: an engine companion is told ready; a sink held by holdSinks has
	/// its consumer begin; a sink that began, or a source (ready when made), is ready already. std::logic_error when
	/// no companion was made on `bank`, or the one made is no longer alive.
	void ready(std::string_view bank);
	/// The engine companion on `bank` is lost: the node fails engine-refused with `detail`. std::logic_error for a sink
	/// or a source, which the framework never loses (their type's code says lost through the node's handle).
	void lose(std::string_view bank, std::string detail);
	/// The engine companion on `bank` tells a fact of its kind (EngineCompanionEvents::told), as an RTP receiver tells
	/// receiving. std::logic_error for a sink or a source, or when no engine companion on `bank` is alive.
	void told(std::string_view bank, CompanionFact fact, bool value);
	/// With autoComplete off: every fade-out waiting is acknowledged (its faded outputs at zero at once, as a block not
	/// processing acknowledges them); the oldest request posted (a drive or a silence) completes. std::logic_error when
	/// none waits: a cycle that ended a fade-out at zero acknowledged it, and a drive applied while it waited cancelled
	/// it (its `done` never ran), both by the real block's rule (BlockFade).
	void acknowledgeFade();
	void completeBarrier();
	/// With autoComplete off: every hold waiting is acknowledged (its outputs at zero at once, as a block not processing
	/// acknowledges them). std::logic_error when none waits. With autoComplete on a hold is acknowledged as it is asked.
	void acknowledgeHolds();
	/// Whether output `port` is held (PortBlock::hold, until a release or a drive), and the hold's gain on it now (1 when
	/// none: the gain the next cycle's first sample takes).
	bool held(std::string_view port) const;
	float lastHoldGain(std::string_view port) const;
	/// How many code swaps the block was asked (PortBlock::swap: a change in place's new code).
	std::size_t swaps() const noexcept;
	/// The fake clock moves on; timers due fire, in time order (the 100 ms, 5 s and 10 s bounds, waitingFor's 2 s, each
	/// companion's readiness deadline: a card's 10 s, an RTP receiver's and a sink's consumer's 5 s; and each loop's
	/// timers, on its loop, an `every` once for each tick the move passes: a handler takes no time on the fake clock).
	void advance(std::chrono::milliseconds by);
	/// Every loop runs what was posted to it, and each watch rung (a wake rung, a descriptor made readable()), and what
	/// that posts, until all are idle; never a timer (advance's). Its handlers' notes and losses land on the main loop
	/// meanwhile.
	void runLoops();
	/// With holdLoops: every loop asked for and not yet started starts (its adapter tells it ready).
	void loopsReady();
	/// Every watch of `fd` (onReadable) runs on the next runLoops().
	void readable(int fd);
	/// The sources armed on the newest loop named `loop` whose handles still live (none: 0).
	std::size_t armed(std::string_view loop) const;
	/// The descriptors the live readable watches (onReadable) of the newest loop named `loop` watch, in arming order: a
	/// test waits on the real ones (poll), then rings them with readable().
	std::vector<int> watchedDescriptors(std::string_view loop) const;
	/// Each loop the framework made, oldest first: its name, whether it closed to others, finished and closed.
	struct SeenLoop {
		std::string name;
		LoopKind kind;
		bool closedToOthers = false;
		bool finished = false;
		bool closed = false;
	};
	std::vector<SeenLoop> loops() const;

	// The stores (docs/writing-a-node-type.md#stores), on an in-memory disk by file name ("<type>-<node>.<suffix>"),
	// opened and written by jobs on the harness's I/O executor, which runs on the test's thread.
	/// With holdIo: every job queued runs, and what each posts, in order.
	void runIo();
	/// Every I/O job run so far, by the name it was posted with ("open store <file>", "write store <file>", "release
	/// store <file>": a dropped open's handle released on the I/O executor; "open recording <path>", "close recording
	/// <path>", "release recording <path>"), in order.
	const std::vector<std::string>& ioJobs() const noexcept;
	/// The file of store `suffix` of the harness's node.
	std::string storeFile(std::string_view suffix) const;
	/// The file holds `text` with `mode` before the node opens it.
	void presetStore(std::string_view suffix, std::string text, std::uint32_t mode = 0600);
	/// What the file holds now (nothing: no file), and its mode (std::logic_error when it has none).
	std::optional<std::string> storeText(std::string_view suffix) const;
	std::uint32_t storeMode(std::string_view suffix) const;
	/// Every open's read of the file is refused with "<file>: <why>"; the next write of it likewise.
	void failStoreOpen(std::string_view suffix, std::string why);
	void failNextWrite(std::string_view suffix, std::string why);
	/// From now on every call of the stores' adapter throws std::logic_error(what): an adapter's bug.
	void breakStores(std::string what);
	/// The next blocking replace's wait gives up (its 5 s passed): `ran` true, after its job ran (it was under way, and
	/// landed); false, before it began (the job is left queued for the I/O executor, where it then writes nothing).
	void overdueNextWrite(bool ran);
	/// Every call the adapter was asked, in order: "readNarrowed <file>", "read <file>", "narrow <file>", "replace
	/// <file>".
	const std::vector<std::string>& storeCalls() const noexcept;
	// The recordings (docs/writing-a-node-type.md#recordings), in memory by path ("./a.wav" is "a.wav"), each a real
	// descriptor (a memfd, so libsndfile seeks and writes it), opened and closed by jobs on the harness's I/O executor.
	/// What the file at `path` holds now (nothing: never made).
	std::optional<std::string> recordingBytes(std::string_view path) const;
	/// The file at `path` holds `bytes` before the node opens it (which truncates it).
	void presetRecording(std::string_view path, std::string bytes);
	/// Every open of `path` is refused with `why` (the folder's reason: "cannot open <path>: <why>").
	void failRecordingOpen(std::string_view path, std::string why);
	/// Every open of `path` gives the write end of a pipe: made, but not a file libsndfile can write a WAV to.
	void pipeRecording(std::string_view path);
	/// From now on every open throws std::logic_error(what): an adapter's bug.
	void breakRecordings(std::string what);
	/// How many recordings' descriptors are open now (made by an open, not yet closed).
	std::size_t openRecordings() const;
	// The media folder (docs/writing-a-node-type.md#the-media-folder), in memory by path: a file is its bytes, and a
	// folder is every path with files directly beneath it. Each open is a real descriptor (a memfd).
	/// The file at `path` (beneath the media folder) holds `bytes`; its parents are folders.
	void presetMedia(std::string_view path, std::string bytes);
	/// Every open of `path` is refused with `why`, the folder's reason.
	void failMediaOpen(std::string_view path, std::string why);
	/// One cycle of `frames` (0: maxBlock) through the code the fake block was driven with, outputs NaN-filled first,
	/// with a GraphCycle the harness advances on its driver, its facts (GraphCycle::facts, and facts()) stated by the
	/// real block's rule,
	/// CycleAccount (a discontinuity on the first cycle, each drive's first, and wherever loseCycles, changeDriver or
	/// reposition made one), each bound source first played into its bank's input buffers (its SourceTick's
	/// playback the latency workOut gives its bank under the plan, with no peers); then the fade on the
	/// faded outputs by the real block's BlockFade (in over 5 ms from each drive; a fade-out ramps down from the next
	/// cycle and, once a cycle ended it at zero, is acknowledged); then each bound sink's tap, its stamp's
	/// upstreamFrames the most capture latency workOut gives its bank, as a real block with no peers tells
	/// (docs/engine.md#latency-per-bank-pair).
	void process(std::uint32_t frames = 0);
	/// `count` graph cycles start without the fake block running them: the next process() comes after them, its
	/// position and time moved on by their frames (that cycle's). `Lost::cut` marks each cut short in the harness's
	/// CutRecord, `Lost::notScheduled` leaves them whole; the next process() states them: on the harness's own clock
	/// (numbered), catchUp, or absent when any was not cut; after changeDriver (unnumbered) always absent, since nothing
	/// is confirmed off the numbered clock. Calls add up until that process(); std::logic_error past 2^32 - 1.
	void loseCycles(std::uint32_t count, Lost how = Lost::cut);
	/// The next process() and those after it run on driver `id` (a card made driver): driverChange, and no graph cycle
	/// numbers but on the harness's own clock (id 0, where it starts).
	void changeDriver(std::uint32_t id);
	/// The next process()'s position moves by `frames` on the same driver with no cycle missed and no time gone:
	/// reposition on the harness's own clock, whose numbers say no cycle was missed. After changeDriver (unnumbered) a
	/// forward move by whole cycles reads as that many missed (absent), any other move as reposition.
	/// std::logic_error for a move before the driver's first frame.
	void reposition(std::int64_t frames);
	/// The CutRecord the fake block's account reads.
	const CutRecord& cuts() const noexcept;
	/// The facts of the last process()'s cycle, as its code's GraphCycle carried them (none before the first).
	const CycleFacts& facts() const noexcept;
	/// The node's counters (docs/engine.md#counters), as NodeHost::counts gives them: its fake block's, counted by the
	/// real block's rule each process() (missed cycles not cut, overruns of the work process() times, repositions,
	/// driver changes); std::logic_error when the node is gone or was never added.
	NodeCounts counts() const;
	/// The graph's counters of the harness's own cut record: cycles started (each process() and each lost cycle), the
	/// cut ones (loseCycles with Lost::cut) and the stalls they made (one per loseCycles run of cuts).
	GraphCounts graphCounts() const noexcept;
	/// A committed change of settings (parse, then NodeHost::nodeChanged with the plan's outcome for the changed keys:
	/// outcomeFor, reconfigure when every one is marked inPlace, stored on a disabled node), settled as every call is:
	/// with autoComplete a change in place runs to its end in the call (holds acknowledged, its commit completed),
	/// else it waits on what the test completes (acknowledgeHolds, completeBarrier, ready, advance past its deadline);
	/// a change that answered whenReady waits for runLoops(), which runs its continuation (and lands its token's answer).
	/// std::logic_error for settings the type refuses.
	NodeOutcome change(const NodeSettings& settings);
	/// Live member `key` (a live row's key, or a family member's) now holds `bits`, as its slot holds them
	/// (setting::liveBits): NodeHost::setLive, then settled. A key that is not a live member is a std::logic_error.
	void live(std::string_view key, std::uint64_t bits);
	/// The node's live values (NodeHost::liveValues).
	std::vector<std::uint64_t> liveValues() const;
	/// The harness's NodeHost as gestures move it, and the timers advance() fires: what a test drives Gestures over
	/// the node with (docs/architecture.md#gestures).
	LiveTarget& liveTarget();
	Timers& timers();
	/// How many blocks the newest configuration's code loaded its slots in (RealtimeChannels::liveReloads): a steady
	/// block loads none. 0 before any configuration; read only while that configuration lives.
	std::uint64_t liveReloads() const noexcept;
	/// With autoComplete off: every hold waiting acknowledged, as acknowledgeHolds, and a change to `settings`, as
	/// change, queued on the main loop right behind the acknowledgements, so it runs after them and before anything
	/// their turn posts (a change that reached the main loop while a hold's acknowledgement was on its way).
	NodeOutcome acknowledgeHoldsThenChange(const NodeSettings& settings);
	LifecycleReply stop();    // NodeOperations::stop
	LifecycleReply start();   // NodeOperations::start
	LifecycleReply restart(); // NodeOperations::restart
	void disable();           // nodeChanged, outcome disable (spec.disabled true)
	void enable();            // nodeChanged, outcome enable
	void remove();            // nodeRemoved
	/// NodeHost::stopAll, to the end: what the harness's destructor does, earlier, for a test of what a stop answers.
	void stopAll();
	/// NodeActions::invoke, settled: a trigger or a refusal is answered at once; a call's handler runs at the next
	/// runLoops().
	ActionAnswer invoke(std::string_view action, const NodeSettings& args = nullptr);

	// What the node shows.
	NodeHealth health() const;                               // as last told; std::logic_error before anything was told
	const std::vector<NodeHealth>& healths() const noexcept; // every health told, in order
	std::string_view phase() const;                          // phaseName of the last told health
	bool gone() const noexcept;                              // nodeGone was told
	std::uint64_t droppedFrames() const;                     // nodeGone's count
	/// The node's companion list as NodeHost lists it for a client (NodeHost::companionsOf): its configuration's
	/// companions in request order, each ready or not, a sink's `dropped` and a source's `shortfall` read now.
	std::vector<CompanionView> companionList() const;
	/// Every note the node said, as the main loop heard it (after the note rate: docs/writing-a-node-type.md#the-node-handle).
	const std::vector<std::string>& notes() const noexcept;
	/// Every log entry attributed to the node (its handle's log, and the framework's own), in the order logged; a copy,
	/// as a type's own thread may log while it is read.
	std::vector<LogEntry> logs() const;
	const std::vector<SeenDiagnostic>& diagnostics() const noexcept;
	/// The node's status and events as the wire would hear them, in order, with its phases between
	/// (docs/writing-a-node-type.md#testing-a-type): "changed <field>=<value> ...", "reset <field>=<value> ...",
	/// "event <code>: <msg>", and "node <phase>" at each change of phase. clearReported() empties it and the two below.
	const std::vector<std::string>& reported() const noexcept;
	void clearReported();
	/// Standard output's status records, each reset among them, in order.
	const std::vector<SeenStatus>& statusRecord() const noexcept;
	const std::vector<SeenEvent>& events() const noexcept;
	/// The status view now (NodeHost::statusOf).
	std::vector<FieldValue> status() const;
	/// The status tick now, then settled.
	void drain();
	/// How many times the node's code rang the realtime bell (docs/architecture.md#the-realtime-channels): a cycle that
	/// wrote, at most once until the next drain. The harness's bell tells NodeHost at once, and process() settles.
	std::uint64_t realtimeRings() const noexcept;
	/// The main loop pumped and settled as after any call.
	void settle();
	/// Every adapter bug told about the node (ear.internal-error's record), in order.
	const std::vector<SeenInternalError>& internalErrors() const noexcept;

	// Buffers and fakes.
	/// A port's buffer (public or inside), maxBlock frames; std::logic_error for a port the node lacks.
	std::span<float> input(std::string_view port);
	std::span<const float> output(std::string_view port) const;
	/// Output samples of the last process() left unwritten (NaN), over every output port.
	std::size_t unwritten() const;
	/// Meter `name`'s fold since the last read (docs/writing-a-node-type.md#meters): the largest reduction, or 1 for a
	/// light on in any block; nothing when no block wrote it. process() throws std::logic_error when the code left a
	/// meter unwritten in a block.
	std::optional<float> meter(std::string_view name);
	/// The fade gain the fake block applied to `port` at the last sample of the last process() (1 when none).
	float lastFadeGain(std::string_view port) const;
	/// The latency plan the fake block was last given (PortBlock::carryLatency, with each drive; cleared at a
	/// release), by role: the pass-through's pairs, what configure declared (onPair, onBank) and what companions add
	/// (beyond). Empty before the first drive.
	const LatencyPlan& latencyPlan() const noexcept;
	const std::vector<CompanionFake>& companions() const noexcept;
	/// The newest companion on `bank`; std::logic_error when none.
	CompanionFake& companion(std::string_view bank);
	/// The newest source on `bank` (std::logic_error when none): its writer takes what fits of `interleaved` (whole
	/// frames of the bank's channels) at once, never waiting; returns the frames taken. lastPlayed and shortfall read
	/// it: what the last process() did with its ring (all zero before the first), as SourceRing::play told its clock.
	std::uint32_t feed(std::string_view bank, std::span<const float> interleaved);
	SourcePlayed lastPlayed(std::string_view bank) const;
	std::uint64_t shortfall(std::string_view bank) const;
	/// The newest live sink on `bank` (std::logic_error when none): whether its consumer is paused
	/// (SinkControl::pause taken: the fake takes a request at once, no consume being in flight on the test's thread),
	/// and the frames it discarded while paused (docs/writing-a-node-type.md#pausing-a-sink).
	bool paused(std::string_view bank) const;
	std::uint64_t pausedFrames(std::string_view bank) const;
	/// Every recording asked for (CreateOf's recording), in order, whether or not the folder opened it.
	const std::vector<RecordingRequest>& recordingRequests() const noexcept;

	// Programs (docs/writing-a-node-type.md#programs), on a fake adapter: launched when the framework asks, each told
	// only what the harness options and the test say, on the test's thread, as the real adapter's thread would.
	/// Every program launched, in order, over every configuration.
	const std::vector<ProgramFake>& programs() const noexcept;
	/// With holdPrograms: program `index` is told started, and ready too when its launch needs nothing.
	/// std::logic_error when it was told anything already.
	void programStarted(std::size_t index = 0);
	/// Program `index` is told ready: every shared-memory name it needs exists. std::logic_error unless it started, is
	/// not ready and has not ended.
	void programReady(std::size_t index = 0);
	/// Program `index` is told refused with `why` instead of started.
	void programRefused(std::size_t index, std::string why);
	/// Program `index`'s report feed delivers `bytes` (at most programFeedChunkBytes); std::logic_error before started.
	void feedProgram(std::size_t index, std::string bytes);
	/// Program `index` writes `line` on its standard output (info) or error (warn), as the adapter tells it.
	void programSays(std::size_t index, LogLevel level, std::string line);
	/// Program `index` is reaped, ending as `exit` says.
	void programExited(std::size_t index, ProgramExit exit);

private:
	NodeOutcome changeTo(const NodeSettings& settings); // change's, unsettled
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace ear::testing
