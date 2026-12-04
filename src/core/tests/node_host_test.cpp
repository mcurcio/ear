// The node framework driven through fake engine adapters: how a node starts, what makes it running or failed, and the
// order a configuration is torn down in (docs/architecture.md#the-node-lifecycle): the port block made first; restart,
// sound cards, a lost block, removal; RTP receivers on the same engine-companion path; the resource registry, named
// inside banks, the framework's pass-through, and teardown by dependency with its close deadline
// (docs/architecture.md#teardown-by-dependency). NodeHost runs on the lifecycle machines: every drive and silence is
// asynchronous, its completion posted to the main loop by the fake block (or held for the test to run), every test
// type is a class (an ErasedInstance configured through CreateContext, as SpecInstance hands a type's class on), and a
// failed node's configuration is torn down at once.
// Every step a fake engine would take later (ready, lost, a completion, a sink closing, a loop finishing, a card or
// receiver ready or lost, a close deadline passing) is an event the test sends.
#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <expected>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/core/main_loop_activity.hpp"
#include "ear/core/node_host.hpp"
#include "ear/testing/erased.hpp"
#include "ear/core/sink_ring.hpp"
#include "ear/core/source_ring.hpp"

using namespace ear;
using ear::testing::Erased;

namespace {

using Log = std::vector<std::string>;

struct TestAudioCode final : AudioCode {
	Log& log;
	explicit TestAudioCode(Log& l) : log(l) {}
	void prepare(const AudioFormat& format) override {
		log.push_back("prepare " + std::to_string(format.rate.hz()) + "/" + std::to_string(format.maxBlock));
	}
	void process(std::span<const std::span<const float>>, std::span<const std::span<float>>, std::uint32_t,
	             const ear::GraphCycle&) noexcept override {}
	void release() noexcept override { log.push_back("release"); }
};

/// A sink's consumer that says nothing: the sinks a TestConfig asks for are there for what their close holds up.
struct QuietConsumer final : SinkConsumer {
	void consume(const Chunk&) override {}
	void finish() override {}
};

/// Routable inputs record.left and record.right; the inside input bank "cap" (one port) and the inside output bank
/// "pb" (two); then, for each of `sinks` sinks, the inside output bank "tap<n>" (two), counting from 1.
Ports testPorts(int sinks = 0, bool wide = false) {
	std::vector<std::string> record{"left", "right"};
	if (wide) record.emplace_back("extra"); // a reshape's other ports
	std::vector<PortBank> banks{{Direction::input, "record", record},
	                            {Direction::input, "cap", {"1"}, PortBank::Reach::inside},
	                            {Direction::output, "pb", {"1", "2"}, PortBank::Reach::inside}};
	static const std::vector<std::string> taps{"tap1", "tap2", "tap3"};
	for (int i = 0; i < sinks; ++i)
		banks.push_back({Direction::output, taps.at(static_cast<std::size_t>(i)), {"1", "2"}, PortBank::Reach::inside});
	return Ports{banks};
}

/// A sound card a TestConfig asks for: the inside bank it joins (its direction is the card's) and its shape.
struct CardAsk {
	std::string bank;
	SoundCardShape shape;
};
/// An RTP receiver a TestConfig asks for, likewise.
struct ReceiverAsk {
	std::string bank;
	RtpReceiverShape shape;
};

/// A config of a type's class (CreateContext, as SpecInstance hands it on): its configure asks for `sinks` sinks (on
/// tap1, tap2, ...: each a 1024-frame ring, two channels, its consumer quiet), then succeeds or fails; then a card per
/// CardAsk and a receiver per ReceiverAsk, in that order, and its code. A config with a tag logs its configure and its
/// destruction with that tag. Its instance logs its destruction unless it asked for an engine companion. The sinks'
/// closes wait for the test (Fixture::finishSink), as a sink's thread drains later.
struct TestConfig final : NodeConfig {
	Log& log;
	std::string tag;
	Ports ports_ = testPorts();
	int sinks = 0;
	std::vector<CardAsk> cards;
	std::vector<ReceiverAsk> receivers;
	bool fail = false;
	RecoveryPolicy recovers{RecoveryPolicy::Kind::none}; // what its node does once failed (none: failed until asked)
	explicit TestConfig(Log& l, std::string t = {}) : log(l), tag(std::move(t)) {}
	~TestConfig() override {
		if (!tag.empty()) log.push_back("config " + tag + " destroyed");
	}
	/// `count` sinks, and their banks.
	void withSinks(int count) {
		sinks = count;
		ports_ = testPorts(count);
	}
	/// Other ports: a third routable input, record.extra.
	void widen() { ports_ = testPorts(sinks, true); }
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext& node) const override;
	RecoveryPolicy recovery() const noexcept override { return recovers; }
};

/// A TestConfig's instance, made per configuration.
struct TestInstance final : ErasedInstance {
	const TestConfig& config; // outlives the instance: teardown step 5 frees the config last
	explicit TestInstance(const TestConfig& c) : config(c) {}
	~TestInstance() override {
		if (config.cards.empty() && config.receivers.empty()) config.log.push_back("instance destroyed");
	}
	Configured configure(CreateContext& cx) override {
		CreateContext& create = cx;
		config.log.push_back("configure " + std::to_string(create.format().rate.hz()) +
		                     (config.tag.empty() ? "" : " " + config.tag));
		for (int i = 1; i <= config.sinks; ++i)
			create.sink("tap" + std::to_string(i), SinkShape{.frames = 1024}, std::make_unique<QuietConsumer>());
		if (config.fail) return Configured::failed("cannot open /nope");
		for (const auto& card : config.cards) create.attachEngine(card.bank, card.shape);
		for (const auto& receiver : config.receivers) create.attachEngine(receiver.bank, receiver.shape);
		return Erased::applied(std::make_unique<TestAudioCode>(config.log));
	}
};

std::unique_ptr<ErasedInstance> TestConfig::make(NodeContext&) const { return std::make_unique<TestInstance>(*this); }

const CardAsk motuOut{"pb", SoundCardShape{*CardId::parse("Pro24")}};
const CardAsk motuIn{"cap", SoundCardShape{*CardId::parse("Pro24")}};

std::shared_ptr<TestConfig> withCards(Log& log, std::string tag = {}) {
	auto config = std::make_shared<TestConfig>(log, std::move(tag));
	config->cards = {motuOut, motuIn};
	return config;
}

const RtpReceiverShape fppStream{*RtpAddress::parse("239.69.0.1"), 5004, RtpEncoding::l24, SampleRate::fixed<44100>(),
                                 100};

std::shared_ptr<TestConfig> withReceiver(Log& log, std::string tag = {}) {
	auto config = std::make_shared<TestConfig>(log, std::move(tag));
	config->receivers = {{"cap", fppStream}};
	return config;
}

/// The main loop as a test turns it: work waits here, from any thread, until the test runs it.
struct QueueExecutor final : Executor {
	void post(std::move_only_function<void()> work) override {
		const std::scoped_lock lock(mutex);
		queue.push_back(std::move(work));
		changed.notify_all();
	}
	/// Runs everything posted so far, in order, on this thread.
	void runPosted() {
		std::deque<std::move_only_function<void()>> batch;
		{
			const std::scoped_lock lock(mutex);
			batch.swap(queue);
		}
		for (auto& work : batch) work();
	}
	/// Runs everything posted, and what that posts, until nothing is left.
	void settle() {
		for (;;) {
			{
				const std::scoped_lock lock(mutex);
				if (queue.empty()) return;
			}
			runPosted();
		}
	}
	/// Waits for `count` items; the deadline only fails a test.
	bool waitFor(std::size_t count) {
		std::unique_lock lock(mutex);
		return changed.wait_for(lock, std::chrono::seconds(5), [&] { return queue.size() >= count; });
	}
	std::mutex mutex;
	std::condition_variable changed;
	std::deque<std::move_only_function<void()>> queue;
};

/// Completions a block holds until the test runs them (TestBlocks::hold).
using Held = std::vector<std::move_only_function<void()>>;

/// How the fake blocks complete what they are asked (TestBlocks): posted to the main loop, held for the test, or
/// applied with their event not yet dispatched, so only settle() runs them (a main loop that stalled).
struct BlockModes {
	bool hold = false;         // completions wait in TestBlocks::held until the test runs them
	bool stall = false;        // completions wait in the block until its settle()
	bool throwInCarry = false; // carryLatency throws, as a block that disagrees with NodeHost's plan check
	std::size_t settles = 0;
	std::vector<std::vector<bool>> faded;            // each drive's faded flags, in order
	std::vector<std::vector<SinkBinding>> sinks;     // each drive's taps (a silence's none), in order
	std::vector<std::vector<SourceBinding>> sources; // each drive's sources (a silence's none), in order
};

/// A block as docs/engine.md#drive-and-fade has it: a drive is applied at once (the code it runs is recorded) and its
/// `done` runs later on the main loop, posted there, never inside the call; or, when held, when the test says; or,
/// stalled, when settle() is called.
struct TestBlock final : PortBlock {
	Log& log;
	AudioCode** driven;
	std::vector<LatencyPlan>* plans;
	Executor& mainLoop;
	BlockModes& modes;
	Held& held;
	Held applied;       // completed, their event not yet dispatched
	NodeCounts counted; // what counts() answers: the test sets it, as a real block's cycles would
	TestBlock(Log& l, AudioCode** d, std::vector<LatencyPlan>* p, Executor& m, BlockModes& b, Held& hd)
		: log(l), driven(d), plans(p), mainLoop(m), modes(b), held(hd) {}
	~TestBlock() override { log.push_back("block destroyed"); }
	void carryLatency(const LatencyPlan& plan) override {
		if (modes.throwInCarry) throw std::logic_error("a plan the block cannot carry");
		plans->push_back(plan);
	}
	void drive(DriveRequest request, std::move_only_function<void(std::uint64_t)> done) override {
		*driven = request.code;
		log.push_back(request.code != nullptr ? "drive code" : "drive nothing");
		if (request.code != nullptr) modes.faded.emplace_back(request.faded.begin(), request.faded.end());
		modes.sinks.emplace_back(request.sinks.begin(), request.sinks.end());
		modes.sources.emplace_back(request.sources.begin(), request.sources.end());
		complete([done = std::move(done)]() mutable { done(0); });
	}
	void fadeOut(std::move_only_function<void()> done) override {
		log.push_back("fade");
		complete(std::move(done));
	}
	void reshape(const Ports& next) override {
		log.push_back("reshape " + std::to_string(next.inputs().size() + next.insideInputs().size() +
		                                          next.outputs().size() + next.insideOutputs().size()));
	}
	void settle() override {
		++modes.settles;
		Held now = std::exchange(applied, {});
		for (auto& done : now) done();
	}
	std::uint64_t takenAt() const noexcept override { return 0; }
	std::uint32_t blockId() const noexcept override { return 0xFFFFFFFFU; }
	NodeCounts counts() const noexcept override { return counted; }

private:
	void complete(std::move_only_function<void()> done) {
		if (modes.hold) held.push_back(std::move(done));
		else if (modes.stall) applied.push_back(std::move(done));
		else mainLoop.post(std::move(done));
	}
};

struct TestBlocks final : PortBlockFactory {
	Log& log;
	Executor& mainLoop;
	std::vector<PortBlockEvents*> events;
	std::deque<AudioCode*> driven;              // what each block runs now, in make order
	std::deque<std::vector<LatencyPlan>> plans; // every latency plan each block was given, in make order
	BlockModes modes;
	bool& hold = modes.hold; // completions wait in `held` instead of being posted
	Held held;
	std::vector<std::string> activities; // MainLoopActivity::current() inside each make
	bool throwInMake = false;            // make() throws, as a factory with a bug
	bool breakRuleInMake = false;        // make() throws std::logic_error, as ear's own broken rule
	std::vector<TestBlock*> made;        // every block made, in make order (a destroyed one dangles: unused)
	TestBlocks(Log& l, Executor& m) : log(l), mainLoop(m) {}
	std::unique_ptr<PortBlock> make(const NodeName& node, const Ports& ports, const AudioFormat&, PortBlockEvents& e,
	                                std::span<const MeterDeclaration>) override {
		if (throwInMake) throw std::runtime_error("no memory for " + node);
		if (breakRuleInMake) throw std::logic_error("a block made twice for " + node);
		log.push_back("make " + node + " " + std::to_string(ports.inputs().size()) + " inputs");
		activities.push_back(MainLoopActivity::current());
		events.push_back(&e);
		auto block = std::make_unique<TestBlock>(log, &driven.emplace_back(nullptr), &plans.emplace_back(), mainLoop,
		                                         modes, held);
		made.push_back(block.get());
		return block;
	}
	/// The held completion `index` was completed by the data loop, its event not yet dispatched: block `block`'s
	/// settle() runs it.
	void applyHeld(std::size_t index, std::size_t block) {
		auto done = std::move(held.at(index));
		held.erase(held.begin() + static_cast<std::ptrdiff_t>(index));
		made.at(block)->applied.push_back(std::move(done));
	}
	/// Runs the held completion `index`, as the block's event would on the main loop.
	void complete(std::size_t index) {
		auto done = std::move(held.at(index));
		held.erase(held.begin() + static_cast<std::ptrdiff_t>(index));
		done();
	}
};

/// A sink's consumer that logs its calls; one given a NodeHandle says lost in begin, as a WAV it cannot open; one
/// given a call's name throws in that call, as one with a bug.
struct TestSinkConsumer final : SinkConsumer {
	Log& log;
	NodeHandle* loseInBegin = nullptr;
	std::string throwIn;
	explicit TestSinkConsumer(Log& l, NodeHandle* lose = nullptr, std::string t = {})
		: log(l), loseInBegin(lose), throwIn(std::move(t)) {}
	~TestSinkConsumer() override { log.push_back("consumer destroyed"); }
	void begin() override {
		log.push_back("consumer begin");
		if (loseInBegin != nullptr) loseInBegin->lost("cannot open take.wav");
		if (throwIn == "begin") throw std::runtime_error("no such folder");
	}
	void consume(const Chunk& chunk) override {
		log.push_back("consume " + std::to_string(chunk.frames));
		if (throwIn == "consume") throw std::runtime_error("disk full");
	}
	void finish() override {
		log.push_back("consumer finish");
		if (throwIn == "finish") throw std::runtime_error("cannot write the header");
	}
};

/// Sinks as docs/engine.md#sinks has them, on the test's thread: begin runs the consumer's begin and posts `begun`
/// (or, held, waits for the test); close finishes a consumer that began and posts `closed` (or, held, waits, queued
/// in `pending` in the order the closes came).
struct TestSink final : Sink, SinkTap {
	Log& log;
	Executor& mainLoop;
	std::deque<TestSink*>& pending;
	std::string name;
	std::uint64_t dropped;
	bool holdBegin;
	bool holdClose;
	std::unique_ptr<SinkConsumer> consumer;
	std::move_only_function<void()> begun;
	std::move_only_function<void(std::uint64_t)> closed;
	bool began = false;
	TestSink(Log& l, Executor& m, std::deque<TestSink*>& p, std::string n, std::uint64_t d, bool hb, bool hc)
		: log(l), mainLoop(m), pending(p), name(std::move(n)), dropped(d), holdBegin(hb), holdClose(hc) {}
	~TestSink() override {
		log.push_back("sink " + name + " destroyed");
		std::erase(pending, this);
	}
	SinkTap& tap() noexcept override { return *this; }
	void begin(std::unique_ptr<SinkConsumer> c, std::move_only_function<void()> b) override {
		log.push_back("sink " + name + " begin");
		consumer = std::move(c);
		begun = std::move(b);
		if (!holdBegin) runBegin();
	}
	/// The sink's thread runs the consumer's begin, then posts `begun`.
	void runBegin() {
		consumer->begin();
		began = true;
		mainLoop.post(std::exchange(begun, nullptr));
	}
	void close(std::move_only_function<void(std::uint64_t)> c) override {
		log.push_back("sink " + name + " close");
		closed = std::move(c);
		if (holdClose) pending.push_back(this);
		else runClose();
	}
	/// The sink's thread hands its consumer one chunk of `frames` silent frames.
	void feed(std::uint32_t frames) {
		const std::vector<float> interleaved(static_cast<std::size_t>(frames) * 2, 0.0F);
		consumer->consume(Chunk{.interleaved = interleaved,
		                        .frames = frames,
		                        .position = 0,
		                        .startNs = 0,
		                        .startRawNs = 0,
		                        .upstreamFrames = 0,
		                        .causes = {},
		                        .lostFrames = 0});
	}
	void runClose() {
		std::erase(pending, this);
		if (began) consumer->finish();
		mainLoop.post([closed = std::exchange(closed, nullptr), dropped = dropped]() mutable { closed(dropped); });
	}
	std::uint64_t droppedFrames() const noexcept override { return dropped; }
	SinkControl& control() noexcept override { return pause; }
	SinkPause pause;
	void write(std::span<const std::span<const float>>, std::uint32_t, const ChunkStamp&) noexcept override {}
};

/// Sinks on a bank "tap<n>" (a TestConfig's) close only when the test says (finishOne), whatever holdClose says.
struct TestSinks final : SinkAdapter {
	Log& log;
	Executor& mainLoop;
	bool throwInMake = false;            // make() throws, as an adapter that cannot start a thread
	bool breakRuleInMake = false;        // make() throws std::logic_error, as an adapter with a bug of its own
	bool nullInMake = false;             // make() makes nothing, as an adapter with a bug
	bool holdBegin = false;              // a consumer begins only when the test says (TestSink::runBegin)
	bool holdClose = false;              // a close reports only when the test says (TestSink::runClose)
	std::uint64_t dropped = 0;           // what each sink reports refused at its close
	std::vector<TestSink*> made;         // every sink made, in order (a destroyed one dangles: unused)
	std::deque<TestSink*> pendingCloses; // every sink told to close whose close is held, in the order told
	TestSinks(Log& l, Executor& m) : log(l), mainLoop(m) {}
	std::unique_ptr<Sink> make(const NodeName& node, std::string_view bank, std::uint32_t channels,
	                           std::uint32_t capacityFrames, SampleRate /*rate*/) override {
		if (throwInMake) throw std::system_error(EAGAIN, std::generic_category(), "no thread for " + node);
		if (breakRuleInMake) throw std::logic_error("the sink adapter broke its own rule for " + node);
		if (nullInMake) return nullptr;
		const std::string name = node + "." + std::string(bank);
		log.push_back("sink " + name + " " + std::to_string(channels) + " channels " + std::to_string(capacityFrames) +
		              " frames");
		auto sink = std::make_unique<TestSink>(log, mainLoop, pendingCloses, name, dropped, holdBegin,
		                                       holdClose || bank.starts_with("tap"));
		made.push_back(sink.get());
		return sink;
	}
	/// The oldest held close drains, its sink reporting `droppedFrames` refused: its `closed` is posted.
	void finishOne(std::uint64_t droppedFrames) {
		REQUIRE_FALSE(pendingCloses.empty());
		TestSink* sink = pendingCloses.front();
		sink->dropped = droppedFrames;
		sink->runClose();
	}
};

/// Sources over core's SourceRing (docs/writing-a-node-type.md#sources), logging what NodeHost does to them: stopped,
/// closed, destroyed, and its clock's freeing. The writer never waits: it offers what fits.
struct TestSource final : Source, SourceWriter, SourceTap, SourceRing::Signals {
	Log& log;
	std::string name;
	SourceRing ring;
	TestSource(Log& l, std::string n, std::uint32_t channels, std::uint32_t frames, SampleRate rate,
	           std::unique_ptr<SourceClock> own)
		: log(l), name(std::move(n)), ring(channels, frames, rate, *this), clock(std::move(own)) {}
	~TestSource() override { log.push_back("source " + name + " destroyed"); }
	SourceWriter& writer() noexcept override { return *this; }
	SourceTap& tap() noexcept override { return *this; }
	void play(std::span<const std::span<float>> bank, const SourceTick& tick) noexcept override {
		ring.play(bank, tick, clock.get());
	}
	void stopped() noexcept override {
		log.push_back("source " + name + " stopped");
		ring.dropForStop();
	}
	void stopping() noexcept override {
		log.push_back("source " + name + " stopping");
		ring.markIdle();
	}
	void close() noexcept override {
		log.push_back("source " + name + " close");
		ring.close();
	}
	std::uint64_t shortfallFrames() const noexcept override { return ring.shortfallFrames(); }
	std::uint64_t droppedFrames() const noexcept override { return ring.droppedFrames(); }
	std::uint32_t write(std::span<const float> interleaved, std::uint32_t frames, std::chrono::milliseconds) override {
		return ring.offer(interleaved, frames);
	}
	void idle(std::chrono::milliseconds) override { ring.markIdle(); }
	void clear() noexcept override { ring.clear(); }
	bool closed() const noexcept override { return ring.closed(); }
	std::uint32_t capacityFrames() const noexcept override { return ring.capacityFrames(); }
	Wake& clockWake() noexcept override { std::terminate(); } // no test watches it here
	void roomFreed() noexcept override {}
	void clockAsked() noexcept override {}
	std::unique_ptr<SourceClock> clock; // freed with the source (its destructor runs after the log line above)
};

struct TestSources final : SourceAdapter {
	Log& log;
	bool throwInMake = false;      // make() throws, as an adapter that cannot make an eventfd
	std::vector<TestSource*> made; // every source made, in order (a destroyed one dangles: unused)
	explicit TestSources(Log& l) : log(l) {}
	std::unique_ptr<Source> make(const NodeName& node, std::string_view bank, std::uint32_t channels,
	                             std::uint32_t capacityFrames, ear::SampleRate rate,
	                             std::unique_ptr<SourceClock> clock) override {
		if (throwInMake) throw std::system_error(EMFILE, std::generic_category(), "no eventfd for " + node);
		const std::string name = node + "." + std::string(bank);
		log.push_back("source " + name + " " + std::to_string(channels) + " channels " +
		              std::to_string(capacityFrames) + " frames at " + std::to_string(rate.hz()));
		auto source = std::make_unique<TestSource>(log, name, channels, capacityFrames, rate, std::move(clock));
		made.push_back(source.get());
		return source;
	}
};

struct TestCompanion final : EngineCompanion {
	Log& log;
	std::string what;
	TestCompanion(Log& l, std::string w) : log(l), what(std::move(w)) {}
	~TestCompanion() override { log.push_back(what + " destroyed"); }
};

std::string joined(const std::vector<PortName>& ports) {
	std::string all;
	for (const auto& port : ports) all += (all.empty() ? "" : ",") + port;
	return all;
}

/// Cards whose readiness and loss the test tells, as a real card's PCM and links report later.
struct TestCards final : SoundCardCompanions {
	Log& log;
	std::vector<EngineCompanionEvents*> events;
	bool readyInMake = false;            // tells ready() inside make(), as a card already running might
	bool throwInMake = false;            // make() throws, as an adapter with a bug
	std::vector<std::string> activities; // MainLoopActivity::current() inside each make
	std::vector<CompanionTarget> targets;
	explicit TestCards(Log& l) : log(l) {}
	std::unique_ptr<EngineCompanion> make(const CompanionTarget& target, const SoundCardShape& shape,
	                                      EngineCompanionEvents& e) override {
		if (throwInMake) throw std::runtime_error("no card " + shape.card.text());
		activities.push_back(MainLoopActivity::current());
		targets.push_back(target);
		log.push_back("card " + target.engineNode + " of " + target.blockNode + " " + shape.card.text() + " " +
		              joined(target.blockPorts) + " at " + std::to_string(target.format.rate.hz()));
		events.push_back(&e);
		if (readyInMake) {
			e.ready(); // heard once make() returned
			log.push_back("card " + target.engineNode + " made");
		}
		return std::make_unique<TestCompanion>(log, "card " + target.engineNode);
	}
};

/// RTP receivers whose readiness and loss the test tells; each shape and target is kept as it was given.
struct TestReceivers final : RtpReceiverCompanions {
	Log& log;
	std::vector<EngineCompanionEvents*> events;
	std::vector<RtpReceiverShape> shapes;
	std::vector<CompanionTarget> targets;
	explicit TestReceivers(Log& l) : log(l) {}
	std::unique_ptr<EngineCompanion> make(const CompanionTarget& target, const RtpReceiverShape& shape,
	                                      EngineCompanionEvents& e) override {
		log.push_back("receiver " + target.engineNode + " of " + target.blockNode);
		events.push_back(&e);
		shapes.push_back(shape);
		targets.push_back(target);
		return std::make_unique<TestCompanion>(log, "receiver " + target.engineNode);
	}
};

/// The node's state (the phase's colour) and failure, logged when either changes, as standard output's records are
/// written (docs/output-records.md#node); every health told is kept whole in `told`.
struct TestListener final : NodeHealthListener {
	Log& log;
	std::vector<NodeHealth> told;
	std::map<NodeName, std::string> last;
	explicit TestListener(Log& l) : log(l) {}
	void nodeChanged(const NodeHealth& health) override {
		told.push_back(health);
		std::string line = "node " + health.name + " " + std::string(stateName(health.state));
		if (health.reason) line += " " + std::string(failureCode(health.reason->code)) + ": " + health.reason->detail;
		if (std::exchange(last[health.name], line) != line) log.push_back(line);
	}
	void nodeGone(const NodeName& node, std::uint64_t dropped) override {
		log.push_back("node " + node + " gone dropped=" + std::to_string(dropped));
	}
	/// Every phase told for `node`, with its cause, in order: "added", "stopping (restarting settings)".
	std::vector<std::string> phases(const NodeName& node) const {
		std::vector<std::string> out;
		for (const NodeHealth& health : told) {
			if (health.name != node) continue;
			std::string line(phaseName(health.phase));
			if (health.cause) {
				line += " (" + std::string(causeName(health.cause->kind));
				if (health.cause->restart) line += " " + std::string(causeName(*health.cause->restart));
				line += ")";
			}
			out.push_back(line);
		}
		return out;
	}
};

/// Main-loop timers on a clock the test moves. The clock is atomic: Timers::now() may be read from any thread (a node
/// handle's note rate reads it on the thread that says), while only the test's thread moves it.
struct FakeTimers final : Timers {
	struct Armed {
		std::chrono::milliseconds at;
		std::move_only_function<void()> due;
		bool cancelled = false;
	};
	struct Handle final : Timer {
		std::shared_ptr<Armed> armed;
		explicit Handle(std::shared_ptr<Armed> a) : armed(std::move(a)) {}
		~Handle() override { armed->cancelled = true; }
	};
	std::atomic<std::chrono::milliseconds> clock{std::chrono::milliseconds{0}};
	std::vector<std::shared_ptr<Armed>> armed;
	std::unique_ptr<Timer> after(std::chrono::milliseconds delay, std::move_only_function<void()> due) override {
		auto timer = std::make_shared<Armed>(Armed{clock.load() + delay, std::move(due)});
		armed.push_back(timer);
		return std::make_unique<Handle>(timer);
	}
	std::chrono::steady_clock::time_point now() const override {
		return std::chrono::steady_clock::time_point{clock.load()};
	}
	/// Timers still armed (not cancelled, not yet due).
	std::size_t live() const {
		return static_cast<std::size_t>(
			std::ranges::count_if(armed, [](const auto& timer) { return !timer->cancelled && timer->due; }));
	}
	/// Moves the clock and runs what came due, in arming order.
	void advance(std::chrono::milliseconds by) {
		clock.store(clock.load() + by);
		auto due = armed; // a due timer may arm or cancel others
		for (const auto& timer : due) {
			if (timer->cancelled || !timer->due || timer->at > clock.load()) continue;
			auto call = std::move(timer->due);
			timer->due = nullptr;
			call();
		}
	}
};

struct TestNotes final : NodeNoteListener {
	Log& log;
	explicit TestNotes(Log& l) : log(l) {}
	void nodeSays(const NodeName& node, const std::string& text) override {
		log.push_back("note " + node + " " + text);
	}
};

struct TestDiagnostics final : NodeDiagnosticListener, EngineDiagnosticListener {
	Log& log;
	std::vector<std::string> details;
	explicit TestDiagnostics(Log& l) : log(l) {}
	/// A condition that ended is "diagnostic-ended <node> <code> <subject>", so a count of "diagnostic <node> <code>"
	/// lines counts what was said active or seen.
	void nodeDiagnostic(const NodeName& node, const NodeDiagnostic& diagnostic) override {
		const bool ended = diagnostic.condition && !diagnostic.active;
		std::string line = (ended ? "diagnostic-ended " : "diagnostic ") + node + " " + std::string(diagnostic.code);
		if (ended) line += " " + diagnostic.subject;
		for (const DiagnosticField& field : diagnostic.fields)
			line += " " + std::string(field.key) + "=" + std::to_string(field.value);
		log.push_back(line);
		details.push_back(diagnostic.detail);
		said.push_back(diagnostic);
	}
	std::vector<NodeDiagnostic> said;
	void engineDiagnostic(const EngineDiagnostic& diagnostic) override {
		std::string line = "engine diagnostic " + std::string(diagnostic.code);
		for (const DiagnosticField& field : diagnostic.fields)
			line += " " + std::string(field.key) + "=" + std::to_string(field.value);
		log.push_back(line);
		details.push_back(diagnostic.detail);
	}
};

/// Every ear.internal-error NodeHost tells (docs/architecture.md#faults-by-owner), as "<callback>|<node>|<where>|<what>".
struct TestInternalErrors final : InternalErrorListener {
	std::vector<std::string> told;
	void internalError(const InternalError& error) override {
		told.push_back(std::string(error.callback) + "|" + std::string(error.node) + "|" + std::string(error.where) +
		               "|" + std::string(error.what));
	}
};

constexpr std::chrono::milliseconds closeDeadline{10'000};

/// The loops' adapter as a test drives it (docs/writing-a-node-type.md#loops): each loop made is logged, and told ready
/// at once (autoReady) or when the test tells its events; its finish and close run at once (autoClose: the work queued,
/// then the last call, as a loop's thread would) or never.
struct TestLoops final : LoopAdapter {
	struct One final : NodeLoop {
		struct Mark final : Timer {};
		One(TestLoops& o, std::string n, LoopKind k) : owner(o), name(std::move(n)), loopKind(k) {}
		~One() override { owner.log.push_back("loop " + name + " freed"); }
		void post(std::move_only_function<void()> work) override { queue.push_back(std::move(work)); }
		std::unique_ptr<Timer> after(std::chrono::milliseconds, std::move_only_function<void()>) override {
			return std::make_unique<Mark>();
		}
		std::unique_ptr<Timer> every(std::chrono::milliseconds, std::move_only_function<void()> due) override {
			auto armed = std::make_shared<Armed>(Armed{std::move(due)});
			timers.push_back(armed);
			return std::make_unique<Held>(armed);
		}
		/// Every `every` whose handle lives fires once, as the loop's thread would.
		void fireTimers() {
			for (const auto& armed : timers)
				if (!armed->cancelled) armed->due();
		}
		struct Armed {
			std::move_only_function<void()> due;
			bool cancelled = false;
		};
		struct Held final : Timer {
			explicit Held(std::shared_ptr<Armed> a) : armed(std::move(a)) {}
			~Held() override { armed->cancelled = true; }
			std::shared_ptr<Armed> armed;
		};
		std::vector<std::shared_ptr<Armed>> timers;
		std::unique_ptr<Timer> onWake(Wake&, std::move_only_function<void()>) override {
			return std::make_unique<Mark>();
		}
		std::unique_ptr<Timer> onReadable(int, std::move_only_function<void()>) override {
			return std::make_unique<Mark>();
		}
		LoopKind kind() const noexcept override { return loopKind; }
		bool inLoop() const noexcept override { return false; }
		void postFromOutside(std::move_only_function<void()>) override {}
		void closeToOthers() override {
			if (!std::exchange(closedToOthers, true)) owner.log.push_back("loop " + name + " closed to others");
		}
		bool closedToOthers = false;
		void finish(std::move_only_function<void()> last, std::move_only_function<void()> finished) override {
			owner.log.push_back("loop " + name + " finish");
			if (owner.holdFinish) {
				heldLast = std::move(last);
				heldFinished = std::move(finished);
				return;
			}
			if (!owner.autoClose) return;
			runFinish(last, finished);
		}
		/// With holdFinish: the finish held runs now, as the loop's thread would once what held it let go.
		void finishNow() { runFinish(heldLast, heldFinished); }
		void runFinish(std::move_only_function<void()>& last, std::move_only_function<void()>& finished) {
			while (!queue.empty()) {
				auto work = std::move(queue.front());
				queue.pop_front();
				work();
			}
			last();
			owner.mainLoop.post(std::move(finished));
		}
		std::move_only_function<void()> heldLast;
		std::move_only_function<void()> heldFinished;
		void close(std::move_only_function<void()> closed) override {
			owner.log.push_back("loop " + name + " close");
			if (owner.closedInTurn) {
				closed(); // inside the turn that asked: its report waits behind this turn's input
				owner.closedInTurn();
				return;
			}
			if (owner.holdClose) {
				heldClose = std::move(closed);
				return;
			}
			if (owner.autoClose) owner.mainLoop.post(std::move(closed));
		}
		/// With holdClose: the close held runs, cancelling every timer left, as a loop's close does.
		void closeNow() {
			for (const auto& armed : timers) armed->cancelled = true;
			owner.mainLoop.post(std::move(heldClose));
		}
		std::move_only_function<void()> heldClose;
		TestLoops& owner;
		std::string name;
		LoopKind loopKind;
		std::deque<std::move_only_function<void()>> queue;
	};
	TestLoops(Log& l, QueueExecutor& m) : log(l), mainLoop(m) {}
	std::unique_ptr<NodeLoop> make(const NodeName& node, std::string_view name, LoopKind kind,
	                               LoopEvents& events) override {
		log.push_back("loop " + node + "." + std::string(name) + " made");
		told.push_back(&events);
		if (autoReady) mainLoop.post([&events] { events.ready(); });
		auto one = std::make_unique<One>(*this, node + "." + std::string(name), kind);
		made.push_back(one.get());
		return one;
	}
	Log& log;
	QueueExecutor& mainLoop;
	bool autoReady = true;
	bool autoClose = true;
	bool holdClose = false; // a finished loop's close waits for One::closeNow()
	/// Set: a loop's close reports inside the turn that asked for it, and then this runs, still inside that turn.
	std::function<void()> closedInTurn;
	bool holdFinish = false;       // a loop's finish waits for One::finishNow() (its close then runs as autoClose says)
	std::vector<One*> made;        // each loop made, in order; valid while its configuration lives
	std::vector<LoopEvents*> told; // each loop's, in making order; valid while its configuration lives
};

/// The stores' disk and I/O executor as a test drives them (docs/writing-a-node-type.md#stores): one text per file in
/// memory, no mode kept; each job run as it is posted, or, held, at runIo() (each logged "io <job>").
struct TestStores final : StoreAdapter, IoExecutor {
	Log& log;
	bool hold = false;
	std::map<std::string, std::string, std::less<>> files;
	std::deque<std::pair<std::string, std::move_only_function<void()>>> jobs;
	explicit TestStores(Log& l) : log(l) {}
	IoExecutor& io() noexcept override { return *this; }
	void post(std::move_only_function<void()> work) override { post("a job", std::move(work)); }
	void post(std::string job, std::move_only_function<void()> work) override {
		jobs.emplace_back(std::move(job), std::move(work));
		if (!hold) runIo();
	}
	/// Every job queued runs, and what each posts, in order.
	void runIo() {
		while (!jobs.empty()) {
			auto [job, work] = std::move(jobs.front());
			jobs.pop_front();
			log.push_back("io " + job);
			work();
		}
	}
	JobWait await(std::string job, std::move_only_function<void()> work, std::chrono::milliseconds) override {
		log.push_back("io " + job);
		work();
		return JobWait::ran;
	}
	std::expected<std::optional<std::string>, std::string> read(const std::string& file, std::uint32_t) override {
		const auto found = files.find(file);
		if (found == files.end()) return std::optional<std::string>{};
		return std::optional<std::string>{found->second};
	}
	std::expected<std::optional<std::string>, std::string> readNarrowed(const std::string& file, std::uint32_t maxBytes,
	                                                                    std::uint32_t) override {
		return read(file, maxBytes);
	}
	std::expected<void, std::string> narrow(const std::string&, std::uint32_t) override { return {}; }
	std::expected<StoreWrite, std::string> replaceIf(const std::string& file,
	                                                 const std::optional<std::string>& expected, std::string_view text,
	                                                 std::uint32_t, std::uint32_t) override {
		const auto found = files.find(file);
		const std::optional<std::string> now =
			found == files.end() ? std::nullopt : std::optional<std::string>{found->second};
		if (now != expected) return StoreWrite::changed;
		files[file] = std::string(text);
		return StoreWrite::replaced;
	}
};

/// The kernel's word on a port, as the test sets it: each probe logged ("probe udp:5004"), and refused with the reason
/// `refused` gives its key, else passed.
struct TestProbe final : PortProbe {
	Log& log;
	std::map<std::string, std::string, std::less<>> refused;
	explicit TestProbe(Log& l) : log(l) {}
	std::expected<void, std::string> answer(const std::string& key) {
		log.push_back("probe " + key);
		if (const auto found = refused.find(key); found != refused.end()) return std::unexpected(found->second);
		return {};
	}
	std::expected<void, std::string> tcpListen(std::uint16_t port) override {
		return answer("tcp:" + std::to_string(port));
	}
	std::expected<void, std::string> udp(std::uint16_t port, std::string_view group) override {
		groups.emplace_back(group);
		return answer("udp:" + std::to_string(port));
	}
	/// The next of `offered`, logged ("free tcp 50000"); the last again once they run out; `freeRefused` instead when
	/// set.
	std::expected<std::uint16_t, std::string> freeTcp() override {
		if (freeRefused) {
			log.push_back("free tcp refused");
			return std::unexpected(*freeRefused);
		}
		const std::uint16_t port = offered.at(std::min(nextOffered++, offered.size() - 1));
		log.push_back("free tcp " + std::to_string(port));
		return port;
	}
	std::vector<std::string> groups; // each UDP probe's group, in order ("" for every address)
	std::vector<std::uint16_t> offered{50'000};
	std::size_t nextOffered = 0;
	std::optional<std::string> freeRefused;
};

/// The recordings' disk as a test drives it (docs/writing-a-node-type.md#recordings), on the stores' I/O executor: each
/// open logged ("recording <node> <path>") and each file's close ("recording closed <path>"); "missing/..." refused as
/// a folder would refuse it, and other prefixes make the adapter refuse or break.
struct TestRecordings final : RecordingAdapter {
	Log& log;
	IoExecutor& executor;
	TestRecordings(Log& l, IoExecutor& io) : log(l), executor(io) {}
	struct File final : RecordingFile {
		Log& log;
		std::string path;
		File(Log& l, std::string p) : log(l), path(std::move(p)) {}
		~File() override { log.push_back("recording closed " + path); }
		int descriptor() const noexcept override { return 42; }
	};
	IoExecutor& io() noexcept override { return executor; }
	std::expected<std::unique_ptr<RecordingFile>, std::string> open(const NodeName& node,
	                                                                const std::string& path) override {
		log.push_back("recording " + node + " " + path);
		if (path.starts_with("missing/")) return std::unexpected(std::string("no such folder"));
		if (path.starts_with("emfile/")) throw std::system_error(EMFILE, std::generic_category(), "no descriptor");
		if (path.starts_with("bug/")) throw std::logic_error("the folder adapter broke its own rule");
		if (path.starts_with("null/")) return nullptr;
		return std::make_unique<File>(log, path);
	}
};

/// How a Fixture's host is made: whether it probes ports (a host without a probe judges them between its nodes only),
/// whether it has a recordings folder, and its close deadline.
struct HostShape {
	bool probing = false;
	bool recordings = true;
	std::chrono::milliseconds closeDeadline = ::closeDeadline;
};

struct Fixture {
	Log log;
	QueueExecutor mainLoop;
	TestBlocks blocks{log, mainLoop};
	TestCards cards{log};
	TestReceivers receivers{log};
	TestSinks sinks{log, mainLoop};
	TestSources sources{log};
	TestLoops loops{log, mainLoop};
	TestStores stores{log};
	TestRecordings recordings{log, stores};
	TestProbe probe{log};
	ResourceRegistry resources;
	TestListener listener{log};
	NodeCatalogue catalogue{{}};
	DesiredGraph graph{catalogue}; // only for close(), the proof stopAll takes
	FakeTimers timers;
	TestNotes notes{log};
	TestDiagnostics diagnostics{log};
	TestInternalErrors internalErrors;
	NodeHost host;
	int allGone = 0; // how often stopAll's callback has run
	explicit Fixture(HostShape shape = {})
		: resources(ResourceAdapters{.cards = &cards,
	                                 .receivers = &receivers,
	                                 .sinks = &sinks,
	                                 .sources = &sources,
	                                 .recordings = shape.recordings ? &recordings : nullptr,
	                                 .loops = &loops,
	                                 .stores = &stores,
	                                 .ports = shape.probing ? &probe : nullptr}),
		  host(AudioFormat{ear::SampleRate::fixed<44100>(), 256}, blocks, resources, mainLoop, timers,
	           shape.closeDeadline) {
		host.subscribe(listener);
		host.subscribeNotes(notes);
		host.subscribeDiagnostics(diagnostics);
		host.subscribeEngineDiagnostics(diagnostics);
		host.subscribeInternalErrors(internalErrors);
	}
	/// The node added, then the turn ends: what it posted runs (its flush makes its block).
	void add(const NodeName& name, std::shared_ptr<const NodeConfig> config) {
		try {
			addInTurn(name, std::move(config));
		} catch (...) {
			mainLoop.runPosted(); // the turn ends all the same
			throw;
		}
		mainLoop.runPosted();
	}
	/// The node added; the turn goes on (nothing posted runs yet).
	void addInTurn(const NodeName& name, std::shared_ptr<const NodeConfig> config) {
		host.nodeAdded(NodeSpec{name, "test", {}}, std::move(config));
	}
	void update(const NodeName& name, std::shared_ptr<const NodeConfig> config) {
		host.nodeUpdated(NodeSpec{name, "test", {{"new", true}}}, std::move(config));
	}
	void stopAll() {
		host.stopAll(graph.close(), [this] {
			++allGone;
			log.push_back("all gone");
		});
	}
	/// The main loop turns until nothing is left: every completion the blocks posted, and what follows from it.
	void settle() { mainLoop.settle(); }
	/// The turn ends: what was posted so far runs (the turn's flush among it), and nothing it posts.
	void endTurn() { mainLoop.runPosted(); }
	/// The oldest sink whose close is held drains and reports closed with `dropped` frames refused, and the main loop
	/// runs what that posted, as a sink's thread finishing.
	void finishSink(std::uint64_t dropped) {
		sinks.finishOne(dropped);
		mainLoop.runPosted();
	}
	/// With loops.holdFinish: loop `index` (in making order) finishes what it was told to, as its thread would once
	/// what held it let go; it posts its `finished` (then, as autoClose says, its close's `closed`). Any thread.
	void finishLoop(std::size_t index) { loops.made.at(index)->finishNow(); }
};

std::ptrdiff_t indexOf(const Log& log, const std::string& line) {
	return std::find(log.begin(), log.end(), line) - log.begin();
}

/// The failure a node's configure gave, "<code>: <detail>", or "" while it has none.
std::string failureOf(const Fixture& f, const NodeName& node) {
	for (const NodeHealth& health : f.host.health())
		if (health.name == node && health.reason)
			return std::string(failureCode(health.reason->code)) + ": " + health.reason->detail;
	return {};
}

} // namespace

TEST_CASE(
	"A node gets its port block, then configures, its sink's consumer begins, it prepares its code, and drives the "
	"block once it is ready",
	"[node_host]") {
	Fixture f;
	auto rec = std::make_shared<TestConfig>(f.log);
	rec->withSinks(1);

	f.add("rec", rec);

	// T2, then T3 once the sink's consumer began (its `begun` posted behind the turn's flush, no engine companion);
	// the block is made in the turn's flush: nothing drives a block that is not ready.
	CHECK(f.log == Log{"node rec starting", "configure 44100", "sink rec.tap1 2 channels 1024 frames",
	                   "sink rec.tap1 begin", "make rec 2 inputs", "prepare 44100/256"});
	CHECK(f.blocks.driven.at(0) == nullptr);
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].state == NodeState::starting);
	f.log.clear();

	f.blocks.events.at(0)->ready();
	CHECK(f.log == Log{"drive code"});
	CHECK(f.blocks.driven.at(0) != nullptr);

	f.stopAll();
	f.settle();
	f.finishSink(0);
	CHECK(f.allGone == 1);
}

TEST_CASE("A drive's completion arrives later than the call, and the node is running only then", "[node_host]") {
	Fixture f;
	f.add("rec", std::make_shared<TestConfig>(f.log));
	f.log.clear();

	f.blocks.events.at(0)->ready();
	f.blocks.events.at(0)->ready(); // at most once; a repeat changes nothing

	CHECK(f.log == Log{"drive code"}); // the call returned; its completion waits on the main loop
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].state == NodeState::starting);
	f.log.clear();

	f.settle();
	CHECK(f.log == Log{"node rec running"});
	CHECK(f.host.health()[0].state == NodeState::running);
	f.stopAll();
	f.settle();
}

TEST_CASE("A node whose start fails is failed with start-failed and keeps its port block", "[node_host]") {
	Fixture f;
	auto rec = std::make_shared<TestConfig>(f.log);
	rec->withSinks(1);
	rec->fail = true;

	f.add("rec", rec);

	// The sink it asked for goes at once (nothing ever wrote to it, its consumer never began), and so does the
	// instance; no prepare, no drive.
	CHECK(f.log == Log{"node rec starting", "configure 44100", "sink rec.tap1 2 channels 1024 frames",
	                   "sink rec.tap1 destroyed", "node rec failed start-failed: cannot open /nope",
	                   "instance destroyed", "make rec 2 inputs"});
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].state == NodeState::failed);
	REQUIRE(f.host.health()[0].reason.has_value());
	CHECK(f.host.health()[0].reason->code == FailureReason::Code::startFailed);

	// The block becoming ready leaves the node failed, and drives nothing.
	f.log.clear();
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(f.log.empty());

	// Nothing was driven, so the removal needs no barrier; the node is gone once the flush destroyed its block.
	f.stopAll();
	CHECK(f.log == Log{"node rec stopping"});
	f.settle();
	CHECK(f.log == Log{"node rec stopping", "block destroyed", "node rec gone dropped=0", "all gone"});
}

TEST_CASE("A node whose port block is lost is failed with engine-refused, and its configuration is torn down",
          "[node_host]") {
	Fixture f;
	f.add("rec", std::make_shared<TestConfig>(f.log));
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();

	f.blocks.events.at(0)->lost("driver gone");

	// No barrier can wait on a lost block, but the silence completes by signal (T13).
	CHECK(f.log == Log{"node rec failed engine-refused: driver gone", "drive nothing"});
	f.log.clear();
	f.settle();
	CHECK(f.log == Log{"release", "instance destroyed"});
	f.log.clear();
	f.stopAll();
	f.settle();
	CHECK(f.log == Log{"node rec stopping", "block destroyed", "node rec gone dropped=0", "all gone"});
}

TEST_CASE("stopAll takes a node down in order: the barrier, release, sinks, block, instance, gone", "[node_host]") {
	Fixture f;
	auto rec = std::make_shared<TestConfig>(f.log);
	rec->withSinks(2);
	f.add("rec", rec);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();

	f.stopAll();
	CHECK(f.log == Log{"node rec stopping", "fade"}); // its inside output pb fades before the silence
	f.log.clear();
	f.settle();

	// Nothing of the configuration goes until every sink has closed; the block goes once the silence completed.
	CHECK(f.log == Log{"drive nothing", "release", "sink rec.tap1 close", "sink rec.tap2 close", "block destroyed"});
	f.log.clear();

	f.finishSink(3);
	CHECK(f.log.empty());
	CHECK(f.allGone == 0);
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].state == NodeState::stopping);

	f.finishSink(4);
	CHECK(f.log == Log{"sink rec.tap1 destroyed", "sink rec.tap2 destroyed", "instance destroyed",
	                   "node rec gone dropped=7", "all gone"});
	CHECK(f.allGone == 1);
	CHECK(f.host.health().empty());
	CHECK(f.timers.live() == 0); // the close deadline went with the configuration
}

TEST_CASE("allGone runs once, after the last node is gone", "[node_host]") {
	Fixture f;
	auto rec = std::make_shared<TestConfig>(f.log);
	rec->withSinks(1);
	f.add("rec", rec);
	f.add("noise", std::make_shared<TestConfig>(f.log));
	f.log.clear();

	f.stopAll();

	// Neither was ever driven: noise has no sink, so it is gone once the flush destroyed its block; rec waits for its
	// sink.
	f.settle();
	CHECK(f.allGone == 0);
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].name == "rec");

	f.finishSink(0);
	CHECK(f.allGone == 1);
	CHECK(f.log.back() == "all gone");
}

TEST_CASE("stopAll with no node runs allGone at once", "[node_host]") {
	Fixture f;
	f.stopAll();
	CHECK(f.allGone == 1);
	CHECK(f.log == Log{"all gone"});
}

TEST_CASE("An update restarts the configuration behind the same port block, letting the old config go last",
          "[node_host]") {
	Fixture f;
	{
		auto a = std::make_shared<TestConfig>(f.log, "A");
		a->withSinks(1);
		f.add("rec", std::move(a)); // the host holds the only reference
	}
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();

	auto b = std::make_shared<TestConfig>(f.log, "B");
	b->withSinks(1);
	f.update("rec", std::move(b));

	// The block fades and stops running the old code before release(); the sink then closes. Health is told after
	// the transition's actions: stopping (restarting).
	CHECK(f.log == Log{"fade", "node rec stopping"});
	f.log.clear();
	f.settle();
	CHECK(f.log == Log{"drive nothing", "release", "sink rec.tap1 close"});
	f.log.clear();

	SECTION("the old configuration goes, then its config, then the new config starts") {
		f.finishSink(0);
		CHECK(f.log == Log{"sink rec.tap1 destroyed", "instance destroyed", "config A destroyed", "configure 44100 B",
		                   "sink rec.tap1 2 channels 1024 frames", "sink rec.tap1 begin", "node rec starting"});
		f.log.clear();
		f.settle(); // its sink's consumer began: T3, then the drive
		CHECK(f.log == Log{"prepare 44100/256", "drive code", "node rec running"});
	}
	SECTION("two updates during one restart start only the latest config") {
		auto c = std::make_shared<TestConfig>(f.log, "C");
		f.update("rec", std::move(c));
		CHECK(f.log == Log{"config B destroyed"}); // B never started; nothing else happened
		f.log.clear();
		f.finishSink(0);
		f.settle();
		CHECK(f.log == Log{"sink rec.tap1 destroyed", "instance destroyed", "config A destroyed", "reshape 5",
		                   "configure 44100 C", "node rec starting", "prepare 44100/256", "drive code",
		                   "node rec running"});
	}
	SECTION("a removal during a restart stops the node and starts nothing") {
		f.host.nodeRemoved("rec");
		// Silenced already, so the block goes in this turn's flush; stopping already (restarting, now removing).
		CHECK(f.log == Log{"config B destroyed"});
		f.settle();
		CHECK(f.log == Log{"config B destroyed", "block destroyed"});
		f.log.clear();
		f.finishSink(2);
		CHECK(f.log ==
		      Log{"sink rec.tap1 destroyed", "instance destroyed", "config A destroyed", "node rec gone dropped=2"});
		CHECK(f.host.health().empty());
		f.log.clear();
		f.stopAll();
		CHECK(f.log == Log{"all gone"});
		return;
	}
	// The port block was never destroyed or made again.
	CHECK(f.blocks.events.size() == 1);
	f.log.clear();
	f.stopAll();
	f.settle();
	CHECK(f.log.at(1) == "fade");
	CHECK(f.log.at(2) == "drive nothing");
	while (!f.sinks.pendingCloses.empty()) f.finishSink(0);
	CHECK(f.allGone == 1);
}

TEST_CASE("An update of a node whose start failed configures the new config", "[node_host]") {
	Fixture f;
	auto a = std::make_shared<TestConfig>(f.log, "A");
	a->fail = true;
	f.add("rec", std::move(a));
	f.blocks.events.at(0)->ready();
	f.log.clear();

	f.update("rec", std::make_shared<TestConfig>(f.log, "B"));

	CHECK(f.log ==
	      Log{"config A destroyed", "configure 44100 B", "node rec starting", "prepare 44100/256", "drive code"});
	f.log.clear();
	f.settle();
	CHECK(f.log == Log{"node rec running"});
	f.stopAll();
	f.settle();
}

TEST_CASE("A node's sound cards are made once its port block is ready, and it is driven and running once every card "
          "is ready",
          "[node_host]") {
	Fixture f;
	f.add("motu", withCards(f.log));

	// No card before the block is ready, whatever the configuration asked for; nothing is prepared or driven yet.
	CHECK(f.log == Log{"node motu starting", "configure 44100", "make motu 2 inputs"});
	CHECK(f.cards.events.empty());
	f.log.clear();

	f.blocks.events.at(0)->ready();
	CHECK(f.cards.events.empty()); // made in the turn's flush
	f.endTurn();
	// Each card joins the ports of the inside bank it named, under its one name.
	CHECK(f.log ==
	      Log{"card motu.playback of motu Pro24 pb.1,pb.2 at 44100", "card motu.capture of motu Pro24 cap.1 at 44100"});
	REQUIRE(f.cards.events.size() == 2);
	CHECK(f.host.health().at(0).state == NodeState::starting);
	f.log.clear();

	f.cards.events[1]->ready();
	CHECK(f.log.empty()); // T3 waits for every resource
	f.cards.events[0]->ready();
	CHECK(f.log == Log{"prepare 44100/256", "drive code"});
	f.log.clear();
	f.settle();
	CHECK(f.log == Log{"node motu running"});
	f.log.clear();

	SECTION("a lost card fails the node with the card's detail, and the configuration is torn down") {
		f.cards.events[0]->lost("unplugged");
		CHECK(f.log == Log{"fade", "node motu failed engine-refused: unplugged"}); // to_card's pb fades first
		f.log.clear();
		f.settle();
		CHECK(f.log == Log{"drive nothing", "release", "card motu.playback destroyed", "card motu.capture destroyed"});
		f.log.clear();
	}
	SECTION("a restart remakes the cards at once, the block being ready, in the flush that destroys the old ones") {
		f.update("motu", withCards(f.log, "B"));
		f.settle();
		CHECK(f.log == Log{"fade", "node motu stopping", "drive nothing", "release", "configure 44100 B",
		                   "node motu starting", "card motu.playback destroyed", "card motu.capture destroyed",
		                   "card motu.playback of motu Pro24 pb.1,pb.2 at 44100",
		                   "card motu.capture of motu Pro24 cap.1 at 44100"});
		REQUIRE(f.cards.events.size() == 4);
		f.cards.events[2]->ready();
		f.cards.events[3]->ready();
		f.settle();
		CHECK(f.log.back() == "node motu running");
		f.log.clear();
	}

	// Teardown takes the cards after the barrier and release().
	f.stopAll();
	f.settle();
	CHECK(f.log.back() == "all gone");
	if (f.cards.events.size() == 4) {
		CHECK(f.log.at(1) == "fade");
		CHECK(f.log.at(2) == "drive nothing");
		CHECK(indexOf(f.log, "release") < indexOf(f.log, "card motu.playback destroyed"));
		CHECK(indexOf(f.log, "card motu.capture destroyed") < indexOf(f.log, "node motu gone dropped=0"));
	}
}

TEST_CASE("Cards that say ready inside make() let T3 run only once every card is made (7.2)", "[node_host]") {
	Fixture f;
	f.cards.readyInMake = true;
	f.add("motu", withCards(f.log));
	f.log.clear();
	f.blocks.events.at(0)->ready();
	f.endTurn();
	CHECK(f.log == Log{"card motu.playback of motu Pro24 pb.1,pb.2 at 44100", "card motu.playback made",
	                   "card motu.capture of motu Pro24 cap.1 at 44100", "card motu.capture made", "prepare 44100/256",
	                   "drive code"});
	f.settle();
	CHECK(f.log.back() == "node motu running");
	f.stopAll();
	f.settle();
	CHECK(f.log.back() == "all gone");
}

TEST_CASE("A node whose start fails makes none of the cards it asked for", "[node_host]") {
	Fixture f;
	auto config = withCards(f.log);
	config->fail = true;
	f.add("motu", config);
	f.blocks.events.at(0)->ready();
	CHECK(f.cards.events.empty());
	CHECK(f.host.health().at(0).state == NodeState::failed);
	f.stopAll();
}

TEST_CASE("A lost port block is final: the node stays failed through updates and later failures", "[node_host]") {
	Fixture f;
	{
		auto a = withCards(f.log, "A");
		a->withSinks(1);
		f.add("motu", std::move(a));
	}
	f.blocks.events.at(0)->ready();
	f.endTurn();
	f.cards.events.at(0)->ready();
	f.cards.events.at(1)->ready();
	f.settle();
	REQUIRE(f.host.health().at(0).state == NodeState::running);
	f.log.clear();

	f.blocks.events.at(0)->lost("driver gone");
	CHECK(f.log == Log{"node motu failed engine-refused: driver gone", "drive nothing"});
	f.log.clear();

	// A card failing afterwards, during the silence, changes nothing: the block's reason stands.
	f.cards.events.at(0)->lost("unplugged");
	CHECK(f.log.empty());
	f.settle();
	f.finishSink(0);
	// The cards' destruction is queued into the turn's flush, which runs after the sinks were told to close.
	CHECK(f.log == Log{"release", "sink motu.tap1 close", "card motu.playback destroyed", "card motu.capture destroyed",
	                   "sink motu.tap1 destroyed", "config A destroyed"});
	f.log.clear();

	// An update starts nothing; no starting health.
	f.update("motu", withCards(f.log, "B"));
	f.settle();
	CHECK(f.log == Log{"config B destroyed"});
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].state == NodeState::failed);
	REQUIRE(f.host.health()[0].reason.has_value());
	CHECK(f.host.health()[0].reason->detail == "driver gone");
	CHECK(f.cards.events.size() == 2);
	f.log.clear();

	// Removal still ends with nodeGone.
	f.host.nodeRemoved("motu");
	f.settle();
	CHECK(f.log == Log{"node motu stopping", "block destroyed", "node motu gone dropped=0"});
	CHECK(f.host.health().empty());
	f.stopAll();
}

TEST_CASE("nodeRemoved stops only that node and ends with nodeGone", "[node_host]") {
	Fixture f;
	auto rec = std::make_shared<TestConfig>(f.log);
	rec->withSinks(1);
	f.add("rec", rec);
	f.add("noise", std::make_shared<TestConfig>(f.log));
	f.blocks.events.at(0)->ready();
	f.blocks.events.at(1)->ready();
	f.settle();
	f.log.clear();

	f.host.nodeRemoved("noise");
	f.settle();
	// The block's destruction waits for the turn's flush; the configuration goes meanwhile.
	CHECK(f.log == Log{"node noise stopping", "fade", "drive nothing", "release", "instance destroyed",
	                   "block destroyed", "node noise gone dropped=0"});
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].name == "rec");
	CHECK(f.host.health()[0].state == NodeState::running);
	f.log.clear();

	SECTION("a removed node still stopping comes before a newer node of the same name") {
		f.host.nodeRemoved("rec");
		f.add("rec", std::make_shared<TestConfig>(f.log));
		const auto health = f.host.health();
		REQUIRE(health.size() == 2);
		CHECK(health[0].state == NodeState::stopping);
		CHECK(health[1].state == NodeState::starting);
		// An update names the newer one.
		f.update("rec", std::make_shared<TestConfig>(f.log));
		f.settle();
		f.finishSink(5);
		CHECK(std::ranges::find(f.log, "node rec gone dropped=5") != f.log.end());
		CHECK(f.log.back() == "prepare 44100/256"); // the newer one waited for it; its block is not ready
		REQUIRE(f.host.health().size() == 1);
		CHECK(f.host.health()[0].state == NodeState::starting);
	}
	SECTION("stopAll after a removal still waits for it") {
		f.host.nodeRemoved("rec");
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 0);
		f.finishSink(0);
		CHECK(f.allGone == 1);
		return;
	}
	f.stopAll();
	f.settle();
	while (!f.sinks.pendingCloses.empty()) f.finishSink(0);
	CHECK(f.allGone == 1);
}

TEST_CASE("After stopAll no node event can reach the node framework", "[node_host]") {
	Fixture f;
	f.add("rec", std::make_shared<TestConfig>(f.log));
	f.stopAll();
	CHECK_THROWS_AS(f.add("noise", std::make_shared<TestConfig>(f.log)), std::logic_error);
	CHECK_THROWS_AS(f.update("rec", std::make_shared<TestConfig>(f.log)), std::logic_error);
	CHECK_THROWS_AS(f.host.nodeRemoved("rec"), std::logic_error);
}

TEST_CASE("A node's RTP receiver is made once its port block is ready, named <node>.rtp, with the "
          "shape unchanged and the ports of the bank it named",
          "[node_host][rtp]") {
	Fixture f;
	f.add("fpp", withReceiver(f.log));
	CHECK(f.receivers.events.empty()); // nothing before the block is ready
	f.log.clear();

	f.blocks.events.at(0)->ready();
	f.endTurn();
	CHECK(f.log == Log{"receiver fpp.rtp of fpp"});
	REQUIRE(f.receivers.shapes.size() == 1);
	const RtpReceiverShape& made = f.receivers.shapes[0];
	CHECK(made.address == fppStream.address);
	CHECK(made.port == fppStream.port);
	CHECK(made.encoding == fppStream.encoding);
	CHECK(made.rate == fppStream.rate);
	CHECK(made.latencyMs == fppStream.latencyMs);
	CHECK(f.receivers.targets[0].bank == Direction::input);
	CHECK(f.receivers.targets[0].blockPorts == std::vector<PortName>{"cap.1"});
	CHECK(f.receivers.targets[0].format.rate.hz() == 44100);
	CHECK(f.host.health().at(0).state == NodeState::starting);
	f.log.clear();

	f.receivers.events[0]->ready();
	f.settle();
	CHECK(f.log == Log{"prepare 44100/256", "drive code", "node fpp running"});
	f.stopAll();
	f.settle();
}

TEST_CASE("A node with a card and a receiver runs only once both are ready, in either order", "[node_host][rtp]") {
	Fixture f;
	auto config = std::make_shared<TestConfig>(f.log);
	config->cards = {motuOut};
	config->receivers = {{"cap", fppStream}};
	f.add("mix", config);
	f.log.clear();
	f.blocks.events.at(0)->ready();
	f.endTurn();
	// Request order: the card first, then the receiver.
	CHECK(f.log == Log{"card mix.playback of mix Pro24 pb.1,pb.2 at 44100", "receiver mix.rtp of mix"});
	REQUIRE(f.cards.events.size() == 1);
	REQUIRE(f.receivers.events.size() == 1);
	f.log.clear();

	SECTION("the receiver first") {
		f.receivers.events[0]->ready();
		CHECK(f.log.empty());
		f.cards.events[0]->ready();
	}
	SECTION("the card first") {
		f.cards.events[0]->ready();
		CHECK(f.log.empty());
		f.receivers.events[0]->ready();
	}
	f.settle();
	CHECK(f.log == Log{"prepare 44100/256", "drive code", "node mix running"});
	f.stopAll();
	f.settle();
}

TEST_CASE("A receiver lost after the node ran fails it, and an update makes a new receiver behind the "
          "same block",
          "[node_host][rtp]") {
	Fixture f;
	{
		auto a = withReceiver(f.log, "A");
		a->withSinks(1);
		f.add("fpp", std::move(a));
	}
	f.blocks.events.at(0)->ready();
	f.endTurn();
	f.receivers.events.at(0)->ready();
	f.settle();
	REQUIRE(f.host.health().at(0).state == NodeState::running);
	f.log.clear();

	f.receivers.events[0]->lost("the engine removed the RTP receiver");
	CHECK(f.log == Log{"fade", "node fpp failed engine-refused: the engine removed the RTP receiver"});
	f.log.clear();
	f.settle();
	CHECK(f.log == Log{"drive nothing", "release", "sink fpp.tap1 close", "receiver fpp.rtp destroyed"});
	f.log.clear();
	f.finishSink(0);
	CHECK(f.log == Log{"sink fpp.tap1 destroyed"}); // A stays the node's newest config until B replaces it
	f.log.clear();

	f.update("fpp", withReceiver(f.log, "B"));
	f.endTurn();
	CHECK(f.log ==
	      Log{"config A destroyed", "reshape 5", "configure 44100 B", "node fpp starting", "receiver fpp.rtp of fpp"});
	REQUIRE(f.receivers.events.size() == 2); // made once more, not twice
	CHECK(f.blocks.events.size() == 1);      // the block stayed
	f.log.clear();
	f.receivers.events[1]->ready();
	f.settle();
	CHECK(f.log == Log{"prepare 44100/256", "drive code", "node fpp running"});
	f.stopAll();
	f.settle();
}

TEST_CASE("An engine companion lost before the node ran fails it with engine-refused and the companion's "
          "detail, and its code is never prepared or driven",
          "[node_host][rtp]") {
	Fixture f;
	auto config = std::make_shared<TestConfig>(f.log);
	config->cards = {motuOut};
	config->receivers = {{"cap", fppStream}};
	f.add("mix", config);
	f.blocks.events.at(0)->ready();
	f.endTurn();
	REQUIRE(f.cards.events.size() == 1);
	REQUIRE(f.receivers.events.size() == 1);
	f.log.clear();

	// Never driven: torn down at once, with no barrier; the engine companions go in the turn's flush.
	SECTION("the receiver, with the card ready") {
		f.cards.events[0]->ready();
		f.receivers.events[0]->lost("cannot load PipeWire's rtp-source module: No such file or directory");
		CHECK(f.log == Log{"node mix failed engine-refused: cannot load PipeWire's rtp-source module: "
		                   "No such file or directory"});
	}
	SECTION("the card, with the receiver ready") {
		f.receivers.events[0]->ready();
		f.cards.events[0]->lost("the card failed: busy");
		CHECK(f.log == Log{"node mix failed engine-refused: the card failed: busy"});
	}
	SECTION("the receiver, nothing ready") {
		f.receivers.events[0]->lost("the engine removed the RTP receiver's module");
		CHECK(f.log == Log{"node mix failed engine-refused: the engine removed the RTP receiver's module"});
	}
	CHECK(f.host.health().at(0).state == NodeState::failed);
	f.log.clear();
	f.settle();
	CHECK(f.log == Log{"card mix.playback destroyed", "receiver mix.rtp destroyed"});
	f.stopAll();
	f.settle();
	CHECK(std::ranges::count(f.log, std::string("prepare 44100/256")) == 0);
	CHECK(std::ranges::count(f.log, std::string("drive code")) == 0);
	CHECK(std::ranges::count(f.log, std::string("drive nothing")) == 0);
	CHECK(f.allGone == 1);
}

TEST_CASE("One configuration names each engine object once: a second of a name, or a bank of the wrong kind, is a "
          "type bug that fails the node start-failed",
          "[node_host][rtp]") {
	Fixture f;
	auto twice = std::make_shared<TestConfig>(f.log);
	twice->receivers = {{"cap", fppStream}, {"cap", fppStream}};
	f.add("fpp", twice); // never thrown out of NodeHost: one type's bug never takes ear down
	CHECK(failureOf(f, "fpp") == "start-failed: configure threw: a second resource named fpp.rtp in one configuration");

	auto twoPlayback = std::make_shared<TestConfig>(f.log);
	twoPlayback->cards = {motuOut, motuOut};
	f.add("motu", twoPlayback);
	CHECK(failureOf(f, "motu") ==
	      "start-failed: configure threw: a second resource named motu.playback in one configuration");

	auto routable = std::make_shared<TestConfig>(f.log);
	routable->receivers = {{"record", fppStream}};
	f.add("routable", routable);
	CHECK(failureOf(f, "routable") ==
	      "start-failed: configure threw: an RTP receiver joins an inside input bank, not \"record\"");

	auto routableCard = std::make_shared<TestConfig>(f.log);
	routableCard->cards = {{"record", motuIn.shape}};
	f.add("routablecard", routableCard);
	CHECK(failureOf(f, "routablecard") ==
	      "start-failed: configure threw: a sound card joins an inside bank, not \"record\"");

	// One companion per inside bank, whatever their kinds and names.
	auto shared = std::make_shared<TestConfig>(f.log);
	shared->cards = {motuIn};
	shared->receivers = {{"cap", fppStream}};
	f.add("shared", shared);
	CHECK(failureOf(f, "shared") == "start-failed: configure threw: a second companion on bank cap");

	auto missing = std::make_shared<TestConfig>(f.log);
	missing->cards = {{"nope", motuIn.shape}};
	f.add("missing", missing);
	CHECK(failureOf(f, "missing").starts_with("start-failed: configure threw: "));

	// A configuration a type bug was thrown out of asks for nothing more.
	for (auto* events : f.blocks.events) events->ready();
	CHECK(f.receivers.events.empty());
	CHECK(f.cards.events.empty());
	// They still stop: ~NodeHost's precondition.
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("Restart and removal destroy the receiver after the barrier, in the turn's flush, before the sinks finish "
          "and the config goes",
          "[node_host][rtp]") {
	Fixture f;
	auto a = withReceiver(f.log, "A");
	a->withSinks(1);
	f.add("fpp", std::move(a));
	f.blocks.events.at(0)->ready();
	f.endTurn();
	f.receivers.events.at(0)->ready();
	f.settle();
	f.log.clear();

	SECTION("restart") {
		f.update("fpp", withReceiver(f.log, "B"));
		f.settle();
		f.finishSink(0);
	}
	SECTION("removal") {
		f.host.nodeRemoved("fpp");
		f.settle();
		f.finishSink(0);
		CHECK(f.log.back() == "node fpp gone dropped=0");
	}
	const auto destroyed = indexOf(f.log, "receiver fpp.rtp destroyed");
	CHECK(destroyed < static_cast<std::ptrdiff_t>(f.log.size()));
	CHECK(indexOf(f.log, "drive nothing") < indexOf(f.log, "release"));
	CHECK(indexOf(f.log, "release") < destroyed);
	CHECK(indexOf(f.log, "sink fpp.tap1 close") < destroyed); // told to close in the teardown, the flush after it
	CHECK(destroyed < indexOf(f.log, "sink fpp.tap1 destroyed"));
	CHECK(indexOf(f.log, "sink fpp.tap1 destroyed") < indexOf(f.log, "config A destroyed"));
	f.log.clear();
	f.stopAll();
	f.settle();
	while (!f.sinks.pendingCloses.empty()) f.finishSink(0);
	CHECK(f.allGone == 1);
}

namespace {

/// A class whose configure uses the framework's pass-through between its banks: routable "play" (2) to inside "out"
/// (2), inside "in" (1) to routable "capture" (1), and an output bank "spare" no pair names.
struct PassConfig final : NodeConfig {
	struct Instance final : ErasedInstance {
		std::vector<BankPair> pairs;
		explicit Instance(std::vector<BankPair> p) : pairs(std::move(p)) {}
		Configured configure(CreateContext& cx) override { return Erased::applied(NodeCode::passThrough(pairs)); }
	};
	Ports ports_{{{Direction::input, "play", numbered(2)},
	              {Direction::output, "capture", numbered(1)},
	              {Direction::output, "spare", numbered(1)},
	              {Direction::input, "in", numbered(1), PortBank::Reach::inside},
	              {Direction::output, "out", numbered(2), PortBank::Reach::inside}}};
	std::vector<BankPair> pairs{{"play", "out"}, {"in", "capture"}};
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext&) const override { return std::make_unique<Instance>(pairs); }
};

} // namespace

TEST_CASE("The framework's pass-through copies each bank to its pair and silences every output no pair names",
          "[node_host][pass_through]") {
	Fixture f;
	f.add("card", std::make_shared<PassConfig>());
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(f.host.health().at(0).state == NodeState::running); // running once its drive completed
	AudioCode* code = f.blocks.driven.at(0);
	REQUIRE(code != nullptr);

	// Inputs: play.1, play.2, then in.1. Outputs: capture.1, spare.1, then out.1, out.2.
	constexpr std::uint32_t frames = 4;
	std::array<std::array<float, frames>, 3> in{{{1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}}};
	std::array<std::array<float, frames>, 4> out{};
	for (auto& channel : out) channel.fill(-1.0F);
	const std::array<std::span<const float>, 3> inputs{in[0], in[1], in[2]};
	const std::array<std::span<float>, 4> outputs{out[0], out[1], out[2], out[3]};
	code->prepare({ear::SampleRate::fixed<44100>(), 256});
	code->process(inputs, outputs, frames, GraphCycle{0, 0});

	CHECK(out[0] == in[2]);                                 // in.1 -> capture.1
	CHECK(out[1] == std::array<float, frames>{0, 0, 0, 0}); // spare.1: silent
	CHECK(out[2] == in[0]);                                 // play.1 -> out.1
	CHECK(out[3] == in[1]);                                 // play.2 -> out.2
	f.stopAll();
	f.settle();
}

TEST_CASE("A pass-through between banks of different sizes, the wrong way or of an unknown bank is a type bug",
          "[node_host][pass_through]") {
	const std::vector<std::vector<BankPair>> bad{
		{{"play", "capture"}},             // 2 ports to 1
		{{"capture", "play"}},             // an output to an input
		{{"play", "nope"}},                // no such bank
		{{"play", "out"}, {"play", "out"}} // one output bank written twice
	};
	const auto which = GENERATE(range(0, 4));
	Fixture f;
	auto config = std::make_shared<PassConfig>();
	config->pairs = bad.at(static_cast<std::size_t>(which));
	f.add("card", config); // checked at configure's return, against the node's ports, never thrown out
	CHECK(failureOf(f, "card").starts_with("start-failed: configure gave a pass-through: "));
	f.blocks.events.at(0)->ready();
	CHECK(f.blocks.driven.at(0) == nullptr);
	CHECK(f.blocks.plans.at(0).empty()); // never driven, so no latency plan was carried
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// The asynchronous barrier (docs/architecture.md#the-node-lifecycle).

TEST_CASE("A stale completion (an older barrier, a removed node) changes nothing", "[node_host][async]") {
	Fixture f;
	f.blocks.hold = true;
	f.add("rec", std::make_shared<TestConfig>(f.log));
	f.blocks.events.at(0)->ready();
	REQUIRE(f.blocks.held.size() == 1); // the drive's completion
	f.log.clear();

	// The block is lost with the drive in flight: a silence is asked for behind it.
	f.blocks.events.at(0)->lost("driver gone");
	REQUIRE(f.blocks.held.size() == 2);
	f.log.clear();

	// The drive's completion, heard after the silence was asked for, is an older barrier's: no running, nothing.
	f.blocks.complete(0);
	CHECK(f.log.empty());
	CHECK(f.host.health().at(0).state == NodeState::failed);

	// The silence's is current: the configuration is torn down.
	f.blocks.complete(0);
	CHECK(f.log == Log{"release", "instance destroyed"});
	f.log.clear();

	// A completion that outlives its node finds nothing: a new node of the name never hears it.
	f.blocks.hold = true;
	f.host.nodeRemoved("rec");
	f.add("other", std::make_shared<TestConfig>(f.log));
	f.blocks.events.at(1)->ready();
	REQUIRE(f.blocks.held.size() == 1);
	f.host.nodeRemoved("other"); // its drive in flight: the silence waits for its completion
	CHECK(f.blocks.held.size() == 1);
	f.add("other", std::make_shared<TestConfig>(f.log));
	f.log.clear();
	f.blocks.complete(0); // the old node's drive: it fades and silences that node, never the new one
	CHECK(f.log == Log{"fade"});
	CHECK(f.host.health().back().state == NodeState::starting);
	f.blocks.hold = false;
	f.blocks.complete(0);
	f.settle();
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A restart while the drive is in flight silences it at its completion and never reports running",
          "[node_host][async]") {
	Fixture f;
	f.blocks.hold = true;
	f.add("rec", std::make_shared<TestConfig>(f.log, "A"));
	f.blocks.events.at(0)->ready();
	f.log.clear();

	f.update("rec", std::make_shared<TestConfig>(f.log, "B"));
	// Nothing to silence until the drive is applied (6.3's "stop in starting"); stopping (restarting) at once (4.3 row 6).
	CHECK(f.log == Log{"node rec stopping"});
	f.blocks.complete(0);
	CHECK(f.log == Log{"node rec stopping", "fade"});
	f.blocks.complete(0);
	CHECK(f.log == Log{"node rec stopping", "fade", "drive nothing"});
	f.blocks.complete(0);
	CHECK(f.log == Log{"node rec stopping", "fade", "drive nothing", "release", "instance destroyed",
	                   "config A destroyed", "configure 44100 B", "node rec starting", "prepare 44100/256",
	                   "drive code"});
	f.blocks.complete(0);
	CHECK(f.log.back() == "node rec running");
	CHECK(std::ranges::count(f.log, std::string("node rec running")) == 1);
	f.blocks.hold = false;
	f.stopAll();
	f.settle();
}

TEST_CASE("Removal silences before it destroys the block, and a node never driven is destroyed in the turn's flush",
          "[node_host][async]") {
	Fixture f;
	f.add("noise", std::make_shared<TestConfig>(f.log));
	f.add("idle", std::make_shared<TestConfig>(f.log));
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();

	f.host.nodeRemoved("noise");
	CHECK(f.log == Log{"node noise stopping", "fade"}); // the block stays until the fade and the silence completed
	f.log.clear();
	f.settle();
	// The block goes in the flush, the configuration meanwhile; the node is gone once both are.
	CHECK(f.log ==
	      Log{"drive nothing", "release", "instance destroyed", "block destroyed", "node noise gone dropped=0"});
	f.log.clear();

	f.host.nodeRemoved("idle"); // no code was driven since its last silence
	CHECK(f.log == Log{"node idle stopping", "release", "instance destroyed"});
	f.endTurn();
	CHECK(f.log ==
	      Log{"node idle stopping", "release", "instance destroyed", "block destroyed", "node idle gone dropped=0"});
	f.stopAll();
	CHECK(f.allGone == 1);
}

namespace {

const LoopDeclaration workerLoop{"worker", LoopKind::dedicated, false};

/// A config of a type's class with its own thread, as a network node's: a dedicated loop "worker" (no state), which
/// finishes when the test says (TestLoops::holdFinish, then the loop's finishNow(), as that thread would), and the
/// configuration's handle, kept for that thread from the instance's making on. With `sinks`, one sink on the inside
/// output bank tap1 (one port), its close held as a TestConfig's.
struct WorkerConfig final : NodeConfig {
	Log& log;
	Ports ports_{{{Direction::input, "in", {"a"}}}};
	int sinks = 0;
	mutable NodeHandle* events = nullptr; // the latest configuration's handle
	explicit WorkerConfig(Log& l) : log(l) {}
	void withSink() {
		sinks = 1;
		ports_ = Ports{{{Direction::input, "in", {"a"}}, {Direction::output, "tap1", {"1"}, PortBank::Reach::inside}}};
	}
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext& node) const override;
};

struct WorkerInstance final : ErasedInstance {
	const WorkerConfig& config;
	explicit WorkerInstance(const WorkerConfig& c) : config(c) {}
	~WorkerInstance() override { config.log.push_back("instance destroyed"); }
	std::span<const LoopDeclaration> loops() const noexcept override { return {&workerLoop, 1}; }
	Configured configure(CreateContext& cx) override {
		if (config.sinks > 0) cx.sink("tap1", SinkShape{.frames = 1024}, std::make_unique<QuietConsumer>());
		return Erased::applied(std::make_unique<TestAudioCode>(config.log));
	}
};

std::unique_ptr<ErasedInstance> WorkerConfig::make(NodeContext& node) const {
	events = &node.handle();
	return std::make_unique<WorkerInstance>(*this);
}

} // namespace

TEST_CASE("A fault while a restart's drive is in flight is dropped, and the restart configures the new config",
          "[node_host][async]") {
	SECTION("the node's own thread says it died") {
		Fixture f;
		f.blocks.hold = true;
		f.loops.holdFinish = true; // its loop finishes when the test says
		auto old = std::make_shared<WorkerConfig>(f.log);
		f.add("net", old);
		f.blocks.events.at(0)->ready(); // the drive is in flight
		REQUIRE(f.blocks.held.size() == 1);
		f.update("net", std::make_shared<TestConfig>(f.log, "next"));
		std::thread([&] { old->events->lost("died"); }).join();
		f.blocks.complete(0);   // the drive: its completion silences it (no output to fade)
		f.mainLoop.runPosted(); // the loss, told once the restart began
		f.blocks.complete(0);   // the silence
		f.blocks.hold = false;
		f.finishLoop(0);
		f.settle();
		CHECK(std::ranges::count(f.log, std::string("node net failed start-failed: died")) == 0);
		CHECK(std::ranges::find(f.log, std::string("configure 44100 next")) != f.log.end());
		CHECK(f.log.back() == "node net running");
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
	SECTION("a card is lost") {
		Fixture f;
		f.blocks.hold = true;
		f.add("motu", withCards(f.log, "A"));
		f.blocks.events.at(0)->ready();
		f.endTurn();
		f.cards.events.at(0)->ready();
		f.cards.events.at(1)->ready();
		REQUIRE(f.blocks.held.size() == 1);
		f.update("motu", withCards(f.log, "B"));
		f.cards.events.at(0)->lost("unplugged");
		f.blocks.complete(0); // the drive
		f.blocks.complete(0); // the fade
		f.blocks.complete(0); // the silence
		f.blocks.hold = false;
		CHECK(std::ranges::count(f.log, std::string("node motu failed engine-refused: unplugged")) == 0);
		CHECK(std::ranges::find(f.log, std::string("configure 44100 B")) != f.log.end());
		f.endTurn();
		REQUIRE(f.cards.events.size() == 4);
		f.cards.events.at(2)->ready();
		f.cards.events.at(3)->ready();
		f.settle();
		CHECK(f.log.back() == "node motu running");
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
}

TEST_CASE("A loop finishes after every sink has closed, and the configuration goes only after the loop closed",
          "[node_host]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto config = std::make_shared<WorkerConfig>(f.log);
	config->withSink();
	f.add("net", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();

	f.stopAll();
	f.settle();
	CHECK(f.log == Log{"node net stopping", "loop net.worker closed to others", "drive nothing", "release",
	                   "sink net.tap1 close", "block destroyed"}); // its one output is the sink's: nothing to fade
	f.log.clear();

	f.finishSink(7);
	CHECK(f.log == Log{"loop net.worker finish"});
	f.log.clear();
	f.mainLoop.runPosted();
	CHECK(f.log.empty()); // nothing goes until it says so

	// From the loop's own thread: it crosses to the main loop, so nothing happens there yet.
	std::thread([&] { f.finishLoop(0); }).join();
	CHECK(f.log.empty());
	CHECK(f.allGone == 0);
	f.settle(); // finished, then the loop's close and its closed
	CHECK(f.log == Log{"loop net.worker close", "sink net.tap1 destroyed", "instance destroyed",
	                   "loop net.worker freed", "node net gone dropped=7", "all gone"});
}

TEST_CASE("A restart waits for the old configuration to close before it configures the new one", "[node_host]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto old = std::make_shared<WorkerConfig>(f.log);
	f.add("net", old);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();

	auto next = std::make_shared<TestConfig>(f.log, "next");
	f.update("net", next);
	f.settle();
	CHECK(f.log == Log{"loop net.worker closed to others", "drive nothing", "node net stopping", "release",
	                   "loop net.worker finish"});
	f.log.clear();

	std::thread([&] { f.finishLoop(0); }).join();
	CHECK(f.log.empty());
	f.settle();
	CHECK(f.log == Log{"loop net.worker close", "instance destroyed", "loop net.worker freed", "reshape 5",
	                   "configure 44100 next", "node net starting", "prepare 44100/256", "drive code",
	                   "node net running"});
	f.stopAll();
	f.settle();
}

TEST_CASE("A name added back while its old configuration is closing configures only once it is gone", "[node_host]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto old = std::make_shared<WorkerConfig>(f.log);
	f.add("net", old);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.host.nodeRemoved("net");
	f.settle();
	f.log.clear();

	auto next = std::make_shared<TestConfig>(f.log, "next");
	f.add("net", next);
	// Its block comes at once, the older block being destroyed already (T1); its configuration waits.
	CHECK(f.log == Log{"node net starting", "make net 2 inputs"});
	f.log.clear();

	SECTION("then it configures, after the old node is gone") {
		std::thread([&] { f.finishLoop(0); }).join();
		f.settle();
		CHECK(f.log == Log{"loop net.worker close", "instance destroyed", "loop net.worker freed",
		                   "node net gone dropped=0", "configure 44100 next", "prepare 44100/256"});
	}
	SECTION("an update while it waits replaces what will configure, and nothing configures yet") {
		auto newer = std::make_shared<TestConfig>(f.log, "newer");
		f.update("net", newer);
		CHECK(f.log.empty());
		std::thread([&] { f.finishLoop(0); }).join();
		f.settle();
		CHECK(f.log == Log{"loop net.worker close", "instance destroyed", "loop net.worker freed",
		                   "node net gone dropped=0", "configure 44100 newer", "prepare 44100/256"});
	}
	SECTION("removed again while it waits, it never configures") {
		f.host.nodeRemoved("net");
		f.endTurn();
		CHECK(f.log == Log{"node net stopping", "block destroyed", "node net gone dropped=0"});
		f.log.clear();
		std::thread([&] { f.finishLoop(0); }).join();
		f.settle();
		CHECK(f.log ==
		      Log{"loop net.worker close", "instance destroyed", "loop net.worker freed", "node net gone dropped=0"});
	}
	SECTION("removed and added back while it waits, only the newest configures") {
		f.host.nodeRemoved("net");
		f.log.clear();
		auto newest = std::make_shared<TestConfig>(f.log, "newest");
		f.add("net", newest);
		f.log.clear();
		std::thread([&] { f.finishLoop(0); }).join();
		f.settle();
		CHECK(f.log == Log{"loop net.worker close", "instance destroyed", "loop net.worker freed",
		                   "node net gone dropped=0", "configure 44100 newest", "prepare 44100/256"});
	}
	f.stopAll();
	f.settle();
}

TEST_CASE("A name added back whose block is lost while it waits never configures", "[node_host]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto old = std::make_shared<WorkerConfig>(f.log);
	f.add("net", old);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.host.nodeRemoved("net");
	f.settle();
	f.add("net", std::make_shared<TestConfig>(f.log, "next"));
	f.log.clear();
	f.blocks.events.at(1)->lost("the engine refused the block");
	CHECK(f.log == Log{"node net failed engine-refused: the engine refused the block", "config next destroyed"});
	f.log.clear();

	std::thread([&] { f.finishLoop(0); }).join();
	f.settle();
	CHECK(f.log ==
	      Log{"loop net.worker close", "instance destroyed", "loop net.worker freed", "node net gone dropped=0"});
	CHECK(f.host.health().at(0).state == NodeState::failed);
	f.log.clear();
	f.stopAll();
	f.settle();
	CHECK(f.log == Log{"node net stopping", "block destroyed", "node net gone dropped=0", "all gone"});
}

TEST_CASE("A name added back after its old node has gone configures at once", "[node_host]") {
	Fixture f;
	f.add("net", std::make_shared<TestConfig>(f.log));
	f.host.nodeRemoved("net");
	f.endTurn(); // the old block destroyed: the old node is gone
	f.log.clear();
	f.add("net", std::make_shared<TestConfig>(f.log, "next"));
	CHECK(f.log == Log{"node net starting", "configure 44100 next", "prepare 44100/256", "make net 2 inputs"});
	f.stopAll();
}

TEST_CASE("Stopping while a name waits for its old configuration stops both, in order", "[node_host]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto old = std::make_shared<WorkerConfig>(f.log);
	f.add("net", old);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.host.nodeRemoved("net");
	f.settle();
	f.add("net", std::make_shared<TestConfig>(f.log, "next"));
	f.log.clear();
	f.stopAll();
	CHECK(f.allGone == 0);
	std::thread([&] { f.finishLoop(0); }).join();
	f.settle();
	CHECK(f.allGone == 1);
	CHECK(std::ranges::count(f.log, std::string("configure 44100 next")) == 0);
}

TEST_CASE("What a node's thread says reaches the note listeners on the main loop, in order, and nothing after its "
          "loop closed",
          "[node_host]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto config = std::make_shared<WorkerConfig>(f.log);
	f.add("net", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();

	// Within the note rate's burst of 32 (docs/writing-a-node-type.md#the-node-handle), with two left for the close's
	// notes below: the rate itself is node_handle_test.cpp's.
	constexpr int notes = 30;
	std::thread talker([&] {
		for (int i = 0; i < notes; ++i) config->events->say(std::to_string(i));
	});
	talker.join();
	CHECK(f.log.empty()); // never inline
	f.mainLoop.runPosted();
	REQUIRE(f.log.size() == notes);
	for (int i = 0; i < notes; ++i) CHECK(f.log[static_cast<std::size_t>(i)] == "note net " + std::to_string(i));
	f.log.clear();

	f.stopAll();
	f.settle(); // the loop is told to finish
	f.log.clear();
	// Still heard while closing; a note posted after the loop's `closed` was never told.
	NodeHandle* events = config->events;
	events->say("closing");
	f.finishLoop(0);
	f.mainLoop.runPosted(); // the note, then `finished`: the loop is closed, and posts `closed`
	events->say("too late");
	f.settle();
	CHECK(f.log == Log{"note net closing", "loop net.worker close", "instance destroyed", "loop net.worker freed",
	                   "node net gone dropped=0", "all gone"});
}

TEST_CASE("A note still queued when its node has gone reaches nothing", "[node_host]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto config = std::make_shared<WorkerConfig>(f.log);
	f.add("net", config);
	f.host.nodeRemoved("net");
	f.finishLoop(0);
	f.mainLoop.runPosted();
	// The node is pruned at the next add; what its thread left behind holds no pointer to it.
	f.add("other", std::make_shared<TestConfig>(f.log));
	f.log.clear();
	f.mainLoop.runPosted();
	CHECK(f.log.empty());
	f.stopAll();
}

TEST_CASE("A loss told from a node's own thread fails a running node with lost and tears its configuration down, "
          "and its block and routes stay",
          "[node_host]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto config = std::make_shared<WorkerConfig>(f.log);
	f.add("net", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();

	std::thread([&] { config->events->lost("the client died"); }).join();
	CHECK(f.log.empty());
	f.mainLoop.runPosted();
	CHECK(f.log == Log{"loop net.worker closed to others", "drive nothing",
	                   "node net failed lost: the client died"}); // it had rested
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].state == NodeState::failed);
	f.log.clear();
	f.settle();
	CHECK(f.log == Log{"release", "loop net.worker finish"});

	f.log.clear();
	f.stopAll();
	f.endTurn();
	CHECK(f.log == Log{"node net stopping", "block destroyed"});
	f.log.clear();
	f.finishLoop(0);
	f.settle();
	CHECK(f.log == Log{"loop net.worker close", "instance destroyed", "loop net.worker freed",
	                   "node net gone dropped=0", "all gone"});
}

TEST_CASE("A loss told once close began changes nothing", "[node_host]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto config = std::make_shared<WorkerConfig>(f.log);
	f.add("net", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();

	// Told before the restart, heard after it began: the node must not fail behind the restart.
	config->events->lost("late");
	f.update("net", std::make_shared<TestConfig>(f.log, "next"));
	f.settle();
	CHECK(f.log == Log{"loop net.worker closed to others", "drive nothing", "node net stopping", "release",
	                   "loop net.worker finish"});
	f.log.clear();
	f.finishLoop(0);
	f.settle();
	CHECK(std::ranges::find(f.log, std::string("node net running")) != f.log.end());
	CHECK(f.host.health().at(0).state == NodeState::running);
	f.stopAll();
	f.settle();
}

// Teardown by dependency, with asynchronous close (docs/architecture.md#the-node-lifecycle).

namespace {

/// A sink whose own thread drains into a consumer that blocks, as libsndfile on a hung disk would: close() starts the
/// thread, which calls finish() and then posts `closed` to the main loop, as ThreadSinks does.
struct BlockingSink final : Sink, SinkTap {
	Executor& mainLoop;
	std::unique_ptr<SinkConsumer> consumer;
	std::thread thread;
	explicit BlockingSink(Executor& m) : mainLoop(m) {}
	~BlockingSink() override {
		if (thread.joinable()) thread.join();
	}
	SinkTap& tap() noexcept override { return *this; }
	void begin(std::unique_ptr<SinkConsumer> c, std::move_only_function<void()> begun) override {
		consumer = std::move(c);
		consumer->begin();
		mainLoop.post(std::move(begun));
	}
	void close(std::move_only_function<void(std::uint64_t)> closed) override {
		thread = std::thread([this, closed = std::move(closed)]() mutable {
			consumer->finish();
			mainLoop.post([closed = std::move(closed)]() mutable { closed(0); });
		});
	}
	std::uint64_t droppedFrames() const noexcept override { return 0; }
	SinkControl& control() noexcept override { return pause; }
	SinkPause pause;
	void write(std::span<const std::span<const float>>, std::uint32_t, const ChunkStamp&) noexcept override {}
};

struct BlockingSinks final : SinkAdapter {
	Executor& mainLoop;
	explicit BlockingSinks(Executor& m) : mainLoop(m) {}
	std::unique_ptr<Sink> make(const NodeName&, std::string_view, std::uint32_t, std::uint32_t, SampleRate) override {
		return std::make_unique<BlockingSink>(mainLoop);
	}
};

/// A consumer whose finish() blocks until the test lets it go, telling `entered` first; past 10 s it returns all the
/// same, so a test whose release never comes fails rather than hangs.
struct BlockedConsumer final : SinkConsumer {
	std::promise<void>& entered;
	std::shared_future<void> release;
	BlockedConsumer(std::promise<void>& e, std::shared_future<void> r) : entered(e), release(std::move(r)) {}
	void consume(const Chunk&) override {}
	void finish() override {
		entered.set_value();
		static_cast<void>(release.wait_for(std::chrono::seconds(10)));
	}
};

/// A class whose one sink, on the inside output bank tap1, is consumed by a BlockedConsumer; its instance logs its
/// destruction. The config outlives the configuration, so `entered` outlives the consumer.
struct BlockedConfig final : NodeConfig {
	struct Instance final : ErasedInstance {
		const BlockedConfig& config;
		explicit Instance(const BlockedConfig& c) : config(c) {}
		~Instance() override { config.log.push_back("instance destroyed"); }
		Configured configure(CreateContext& cx) override {
			cx.sink("tap1", SinkShape{.frames = 1024},
			        std::make_unique<BlockedConsumer>(config.entered, config.release));
			return Erased::applied(std::make_unique<TestAudioCode>(config.log));
		}
	};
	Log& log;
	std::shared_future<void> release;
	mutable std::promise<void> entered;
	Ports ports_{{{Direction::input, "record", {"left", "right"}},
	              {Direction::output, "tap1", {"left", "right"}, PortBank::Reach::inside}}};
	BlockedConfig(Log& l, std::shared_future<void> r) : log(l), release(std::move(r)) {}
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext&) const override { return std::make_unique<Instance>(*this); }
};

/// The fixture with sinks that run real threads.
struct ThreadedFixture {
	Log log;
	QueueExecutor mainLoop;
	TestBlocks blocks{log, mainLoop};
	BlockingSinks sinks{mainLoop};
	TestCards cards{log};
	TestReceivers receivers{log};
	TestSources sources{log};
	ResourceRegistry resources{
		ResourceAdapters{.cards = &cards, .receivers = &receivers, .sinks = &sinks, .sources = &sources}};
	TestListener listener{log};
	NodeCatalogue catalogue{{}};
	DesiredGraph graph{catalogue};
	FakeTimers timers;
	TestDiagnostics diagnostics{log};
	TestInternalErrors internalErrors;
	NodeHost host{
		AudioFormat{ear::SampleRate::fixed<44100>(), 256}, blocks, resources, mainLoop, timers, closeDeadline};
	ThreadedFixture() {
		host.subscribe(listener);
		host.subscribeDiagnostics(diagnostics);
		host.subscribeEngineDiagnostics(diagnostics);
		host.subscribeInternalErrors(internalErrors);
	}
};

} // namespace

TEST_CASE("A sink consumer blocked at teardown blocks no main-loop turn, and the configuration waits for it, then "
          "closes",
          "[node_host][teardown]") {
	ThreadedFixture f;
	std::promise<void> letGo;
	auto config = std::make_shared<BlockedConfig>(f.log, letGo.get_future().share());
	f.host.nodeAdded(NodeSpec{"rec", "test", {}}, config);
	f.host.nodeAdded(NodeSpec{"noise", "test", {}}, std::make_shared<TestConfig>(f.log));
	f.mainLoop.runPosted(); // the turn's flush makes the blocks
	f.blocks.events.at(0)->ready();
	f.blocks.events.at(1)->ready();
	f.mainLoop.settle();
	f.log.clear();

	f.host.nodeRemoved("rec");
	f.mainLoop.settle(); // returns although the consumer is stuck
	REQUIRE(config->entered.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready);
	CHECK(f.log == Log{"node rec stopping", "drive nothing", "release", "block destroyed"}); // nothing to fade
	f.log.clear();

	// The main loop keeps serving other nodes meanwhile.
	f.host.nodeRemoved("noise");
	f.mainLoop.settle();
	CHECK(f.log.back() == "node noise gone dropped=0");
	f.log.clear();
	f.mainLoop.runPosted();
	CHECK(f.log.empty()); // nothing of the configuration goes while its sink drains

	letGo.set_value();
	REQUIRE(f.mainLoop.waitFor(1));
	f.mainLoop.runPosted();
	CHECK(f.log == Log{"instance destroyed", "node rec gone dropped=0"});
	CHECK(f.diagnostics.details.empty());
	f.host.stopAll(f.graph.close(), [] {});
}

TEST_CASE("A sink consumer blocked past the close deadline leaks the configuration and the node moves on",
          "[node_host][teardown]") {
	ThreadedFixture f;
	std::promise<void> letGo;
	auto config = std::make_shared<BlockedConfig>(f.log, letGo.get_future().share());
	f.host.nodeAdded(NodeSpec{"rec", "test", {}}, config);
	f.mainLoop.runPosted();
	f.blocks.events.at(0)->ready();
	f.mainLoop.settle();
	f.log.clear();

	int allGone = 0;
	f.host.stopAll(f.graph.close(), [&] { ++allGone; });
	f.mainLoop.settle();
	REQUIRE(config->entered.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready);
	f.timers.advance(closeDeadline - std::chrono::milliseconds(1));
	CHECK(allGone == 0);

	CHECK(f.host.leaked() == 0);
	f.timers.advance(std::chrono::milliseconds(1));
	// Stop proceeds past the bound: the node is gone, its configuration (the instance) never freed.
	CHECK(allGone == 1);
	CHECK(f.host.leaked() == 1); // main.cpp then ends without destroying the main loop under the leaked one
	CHECK(f.log == Log{"node rec stopping", "drive nothing", "release", "block destroyed",
	                   "diagnostic rec ear.close-overdue", "node rec gone dropped=0"});
	REQUIRE(f.diagnostics.details.size() == 1);
	CHECK(f.diagnostics.details[0].find("1 sinks open") != std::string::npos);
	f.log.clear();
	// The sink's thread finally finishes: its `closed` reaches the leaked record, never the node, which carries the
	// teardown on and says the late close; the consumer it used is still alive.
	letGo.set_value();
	REQUIRE(f.mainLoop.waitFor(1));
	f.mainLoop.runPosted();
	CHECK(f.log == Log{"diagnostic rec ear.close-late ms=10000"});
	CHECK(f.host.leaked() == 0);
}

TEST_CASE("A loop never finishing past the deadline is leaked, and a restart then configures the next one",
          "[node_host][teardown]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto old = std::make_shared<WorkerConfig>(f.log);
	f.add("net", old);
	f.blocks.events.at(0)->ready();
	f.settle();
	NodeHandle* oldEvents = old->events;
	f.log.clear();

	f.update("net", std::make_shared<TestConfig>(f.log, "next"));
	f.settle();
	CHECK(f.log == Log{"loop net.worker closed to others", "drive nothing", "node net stopping", "release",
	                   "loop net.worker finish"});
	f.log.clear();
	CHECK(f.timers.live() == 1);

	f.timers.advance(closeDeadline);
	// The old configuration is leaked (never freed: its thread may still touch it); the next configuration begins.
	CHECK(f.log == Log{"diagnostic net ear.close-overdue", "reshape 5", "configure 44100 next", "node net starting",
	                   "prepare 44100/256", "drive code"});
	CHECK(std::ranges::count(f.log, std::string("instance destroyed")) == 0);
	CHECK(f.host.leaked() == 1);
	f.settle();
	CHECK(f.log.back() == "node net running");
	f.log.clear();

	// What the leaked configuration tells late reaches nothing of the node: not the new configuration, and without
	// touching freed memory. Only its late close is heard, on its leaked record
	// (docs/architecture.md#teardown-by-dependency).
	oldEvents->say("still here");
	oldEvents->lost("the client died");
	f.finishLoop(0);
	f.settle(); // its loop's finished, then its close's closed
	CHECK(f.log == Log{"loop net.worker close", "diagnostic net ear.close-late ms=10000", "instance destroyed",
	                   "loop net.worker freed"});
	CHECK(f.host.leaked() == 0);
	CHECK(f.host.health().at(0).state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A loop mid-handler at teardown finishes off the main loop: finish returns at once, a fact it tells is "
          "dropped and its frees wait for closed",
          "[node_host][teardown]") {
	Fixture f;
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto config = std::make_shared<WorkerConfig>(f.log);
	f.add("net", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	NodeHandle* events = config->events;
	f.log.clear();

	std::promise<void> inHandler;
	std::promise<void> finishHandler;
	std::thread loop([&] {
		inHandler.set_value();
		// the handler is still running when close() is called; past 10 s it goes on, and the test fails
		static_cast<void>(finishHandler.get_future().wait_for(std::chrono::seconds(10)));
		events->say("handler done");
		events->lost("the handler failed on the way out");
		f.finishLoop(0);
	});
	REQUIRE(inHandler.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready);

	f.host.nodeRemoved("net");
	f.settle();
	CHECK(f.log == Log{"node net stopping", "loop net.worker closed to others", "drive nothing", "release",
	                   "loop net.worker finish", "block destroyed"});
	CHECK(f.host.health().at(0).state == NodeState::stopping);
	f.log.clear();

	finishHandler.set_value();
	loop.join();
	CHECK(f.log.empty()); // all of it crosses to the main loop first
	f.settle();
	// The note is heard (notes last until closed); the loss is not, as the configuration's close had begun.
	CHECK(f.log == Log{"note net handler done", "loop net.worker close", "instance destroyed", "loop net.worker freed",
	                   "node net gone dropped=0"});
	f.stopAll();
}

namespace {

/// Every log entry NodeHost hands its sinks, kept apart from the fixture's log.
struct TestLogs final : LogSink {
	std::vector<LogEntry> entries;
	void log(const LogEntry& entry) override { entries.push_back(entry); }
};

} // namespace

TEST_CASE("An old configuration's handle kept past a restart that returned says, logs and loses nothing, and the new "
          "configuration is untouched",
          "[node_handle][node_host][teardown]") {
	Fixture f;
	TestLogs logs;
	f.host.subscribeLog(logs);
	f.loops.holdFinish = true; // its loop finishes when the test says
	auto old = std::make_shared<WorkerConfig>(f.log);
	f.add("net", old);
	f.blocks.events.at(0)->ready();
	f.settle();
	// Its thread never finishes, so its configuration is leaked at the close deadline and its handle stays valid: a
	// handle may be called only until its configuration's teardown ended, so a leak is the one way an old handle is
	// still callable once the restart has returned (docs/writing-a-node-type.md#the-node-handle).
	NodeHandle* oldHandle = old->events;
	REQUIRE(oldHandle != nullptr);

	auto next = std::make_shared<WorkerConfig>(f.log);
	f.update("net", next);
	f.settle();
	f.timers.advance(closeDeadline);
	f.settle();
	REQUIRE(f.host.leaked() == 1);
	REQUIRE(next->events != nullptr);
	REQUIRE(next->events != oldHandle);
	REQUIRE(f.host.health().at(0).state == NodeState::running);
	f.log.clear();
	logs.entries.clear();

	oldHandle->say("from the old configuration");
	oldHandle->warn("logged by the old configuration");
	oldHandle->lost("lost by the old configuration");
	f.mainLoop.runPosted();
	CHECK(f.log.empty());
	CHECK(logs.entries.empty());
	CHECK(f.host.health().at(0).state == NodeState::running);
	CHECK_FALSE(f.host.health().at(0).reason);

	// The new configuration's handle is heard, with its own whole note rate.
	for (int i = 0; i < 32; ++i) next->events->say("new " + std::to_string(i));
	next->events->info("new log");
	f.mainLoop.runPosted();
	REQUIRE(f.log.size() == 32);
	CHECK(f.log.front() == "note net new 0");
	CHECK(f.log.back() == "note net new 31");
	REQUIRE(logs.entries.size() == 1);
	CHECK(logs.entries[0].text == "new log");
	CHECK(logs.entries[0].node == std::optional<NodeName>("net"));
	CHECK(logs.entries[0].source == "test");

	f.stopAll();
	f.settle();
	f.finishLoop(1);
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("Nothing from an old configuration lands on a new one, even when its loop closed at once and the next "
          "configuration began in the turn that freed it",
          "[node_host][teardown]") {
	Fixture f;
	auto old = std::make_shared<WorkerConfig>(f.log); // its loop not held: it finishes and closes at once
	f.add("net", old);
	f.blocks.events.at(0)->ready();
	f.settle();
	NodeHandle* oldEvents = old->events;
	f.log.clear();

	f.blocks.hold = true;
	auto next = std::make_shared<WorkerConfig>(f.log);
	f.update("net", next);
	f.blocks.complete(0);   // the silence: the old loop finishes, its `finished` posted
	f.mainLoop.runPosted(); // `finished`: the loop is closed, its `closed` posted
	// Written by the old configuration's thread just before its close was heard; heard on the main loop only after the
	// turn that freed it began the next configuration.
	std::thread([&] {
		oldEvents->say("from the old run");
		oldEvents->lost("old run failed");
	}).join();
	f.mainLoop.runPosted();
	CHECK(f.log == Log{"loop net.worker closed to others", "drive nothing", "node net stopping", "release",
	                   "loop net.worker finish", "loop net.worker close", "instance destroyed", "loop net.worker freed",
	                   "loop net.worker made", "node net starting"});
	f.log.clear();

	f.settle(); // its loop ready: prepared and driven
	CHECK(f.log == Log{"prepare 44100/256", "drive code"});
	f.log.clear();
	f.blocks.complete(0); // the new drive
	CHECK(f.log == Log{"node net running"});
	f.log.clear();
	f.blocks.hold = false;

	// The new configuration's own writes land.
	next->events->say("from the new run");
	f.mainLoop.runPosted();
	CHECK(f.log == Log{"note net from the new run"});
	f.loops.holdFinish = true; // the new loop finishes when the test says
	f.stopAll();
	f.settle();
	f.finishLoop(1);
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("Every teardown starts with the barrier, a drive of no code, for a restart and a removal, before release, "
          "before anything is freed and before the block is destroyed",
          "[node_host][teardown]") {
	Fixture f;
	auto rec = withCards(f.log);
	rec->withSinks(1);
	f.add("rec", rec);
	f.blocks.events.at(0)->ready();
	f.endTurn();
	f.cards.events.at(0)->ready();
	f.cards.events.at(1)->ready();
	f.settle();
	f.log.clear();

	f.update("rec", withCards(f.log, "B"));
	f.settle();
	f.finishSink(0);
	CHECK(f.log.at(0) == "fade");              // the barrier comes after the fade of what the code wrote
	CHECK(f.log.at(1) == "node rec stopping"); // told after the transition's actions
	CHECK(f.log.at(2) == "drive nothing");
	CHECK(f.log.at(3) == "release");
	CHECK(indexOf(f.log, "release") < indexOf(f.log, "card rec.playback destroyed"));
	// The cards go in the turn's flush, after the sinks were told to close and before they finished.
	CHECK(indexOf(f.log, "sink rec.tap1 close") < indexOf(f.log, "card rec.playback destroyed"));
	CHECK(indexOf(f.log, "card rec.capture destroyed") < indexOf(f.log, "sink rec.tap1 destroyed"));
	CHECK(indexOf(f.log, "sink rec.tap1 destroyed") < indexOf(f.log, "configure 44100 B"));
	f.endTurn(); // B's cards
	f.cards.events.at(2)->ready();
	f.cards.events.at(3)->ready();
	f.settle();
	f.log.clear();

	f.host.nodeRemoved("rec");
	CHECK(f.log.at(0) == "node rec stopping");
	CHECK(f.log.at(1) == "fade");
	f.settle();
	CHECK(f.log.at(2) == "drive nothing");
	CHECK(indexOf(f.log, "release") < indexOf(f.log, "block destroyed"));
	CHECK(indexOf(f.log, "card rec.capture destroyed") < indexOf(f.log, "block destroyed"));
	f.stopAll();
	while (!f.sinks.pendingCloses.empty()) f.finishSink(0);
	CHECK(f.allGone == 1);
}

namespace {

/// Code that reads what its instance holds (as a code may read its type's state), so it must go first.
struct ReadingCode final : AudioCode {
	Log& log;
	explicit ReadingCode(Log& l) : log(l) {}
	~ReadingCode() override { log.push_back("code destroyed"); }
	void prepare(const AudioFormat&) override {}
	void process(std::span<const std::span<const float>>, std::span<const std::span<float>>, std::uint32_t,
	             const ear::GraphCycle&) noexcept override {}
	void release() noexcept override {}
};

struct ReadingConfig final : NodeConfig {
	struct Instance final : ErasedInstance {
		Log& log;
		explicit Instance(Log& l) : log(l) {}
		~Instance() override { log.push_back("instance destroyed"); }
		Configured configure(CreateContext& cx) override { return Erased::applied(std::make_unique<ReadingCode>(log)); }
	};
	Log& log;
	Ports ports_{{{Direction::input, "in", {"a"}}}};
	explicit ReadingConfig(Log& l) : log(l) {}
	~ReadingConfig() override { log.push_back("config destroyed"); }
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext&) const override { return std::make_unique<Instance>(log); }
};

} // namespace

TEST_CASE("Step 5 frees the code before the instance it reads, and the config last", "[node_host][teardown]") {
	Fixture f;
	f.add("net", std::make_shared<ReadingConfig>(f.log));
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();
	f.host.nodeRemoved("net");
	f.settle();
	// The configuration goes in its own input; the block in the turn's flush, after it.
	CHECK(f.log == Log{"node net stopping", "drive nothing", "code destroyed", "instance destroyed", "config destroyed",
	                   "block destroyed", "node net gone dropped=0"});
	f.stopAll();
}

// Recordings (docs/writing-a-node-type.md#recordings): asked for in configure, their path claimed at readiness step
// `claims`, opened on the I/O executor at step `opens` before the sink's consumer begins, and closed there at teardown
// step 5, after the sinks and the instance; a leaked configuration keeps its recording's claim.

namespace {

/// A sink consumer that reads its recording's descriptor in begin, as file's WavWriter does.
struct DescriptorConsumer final : SinkConsumer {
	Log& log;
	const Recording& recording;
	DescriptorConsumer(Log& l, const Recording& r) : log(l), recording(r) {}
	void begin() override {
		log.push_back("descriptor " + std::to_string(recording.descriptor()) + " " + recording.path());
	}
	void consume(const Chunk&) override {}
	void finish() override {}
};

/// A class that asks for the recording at `path`, then for a sink on tap1 (its close held, as a TestConfig's) whose
/// consumer reads it, as "file" does. Its instance logs its destruction.
struct RecordingConfig final : NodeConfig {
	struct Instance final : ErasedInstance {
		const RecordingConfig& config;
		explicit Instance(const RecordingConfig& c) : config(c) {}
		~Instance() override { config.log.push_back("instance destroyed"); }
		Configured configure(CreateContext& cx) override {
			const Recording& recording = cx.recording(RecordingRequest{config.path});
			cx.sink("tap1", SinkShape{.frames = 1024}, std::make_unique<DescriptorConsumer>(config.log, recording));
			return Erased::applied(std::make_unique<TestAudioCode>(config.log));
		}
	};
	Log& log;
	std::string path;
	Ports ports_ = testPorts(1);
	RecordingConfig(Log& l, std::string p) : log(l), path(std::move(p)) {}
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext&) const override { return std::make_unique<Instance>(*this); }
};

std::shared_ptr<RecordingConfig> recordingConfig(Log& log, std::string path) {
	return std::make_shared<RecordingConfig>(log, std::move(path));
}

/// Node `name` added recording `path`, its block ready: as far as readiness goes.
void addRecording(Fixture& f, const NodeName& name, const std::string& path) {
	const std::size_t block = f.blocks.events.size();
	f.add(name, recordingConfig(f.log, path));
	f.blocks.events.at(block)->ready();
	f.settle();
}

/// The newest node of `name`'s health.
NodeHealth newestOf(const Fixture& f, const NodeName& name) {
	const std::vector<NodeHealth> all = f.host.health();
	for (auto it = all.rbegin(); it != all.rend(); ++it)
		if (it->name == name) return *it;
	FAIL("no node " << name);
	return {};
}

/// Every sink whose close is held drains, as its thread would.
void finishEverySink(Fixture& f) {
	for (f.settle(); !f.sinks.pendingCloses.empty(); f.settle()) f.finishSink(0);
}

std::size_t linesOf(const Log& log, const std::string& line) {
	return static_cast<std::size_t>(std::ranges::count(log, line));
}

} // namespace

TEST_CASE("A recording is opened on the I/O executor before its sink's consumer begins, and closed there at teardown "
          "step 5, after its sink and its instance",
          "[node_host][recording]") {
	Fixture f;
	addRecording(f, "rec", "take.wav");
	CHECK(newestOf(f, "rec").state == NodeState::running);
	CHECK(indexOf(f.log, "io open recording take.wav") < indexOf(f.log, "recording rec take.wav"));
	CHECK(indexOf(f.log, "recording rec take.wav") < indexOf(f.log, "descriptor 42 take.wav"));
	f.log.clear();
	f.stopAll();
	f.settle();
	CHECK(linesOf(f.log, "recording closed take.wav") == 0); // its sink still writes it
	finishEverySink(f);
	const auto sinkGone = indexOf(f.log, "sink rec.tap1 destroyed");
	const auto instanceGone = indexOf(f.log, "instance destroyed");
	const auto closing = indexOf(f.log, "io close recording take.wav");
	const auto closed = indexOf(f.log, "recording closed take.wav");
	REQUIRE(closed < static_cast<std::ptrdiff_t>(f.log.size()));
	CHECK(sinkGone < instanceGone);
	CHECK(instanceGone < closing);
	CHECK(closing < closed); // closed by the I/O executor's job
	CHECK(f.allGone == 1);
}

TEST_CASE("A recording's open held on the I/O executor holds its node configuring, waitingFor naming it, and its "
          "consumer unbegun",
          "[node_host][recording]") {
	Fixture f;
	f.stores.hold = true;
	addRecording(f, "rec", "take.wav");
	CHECK(newestOf(f, "rec").phase == NodePhase::configuring);
	CHECK(linesOf(f.log, "descriptor 42 take.wav") == 0);
	f.timers.advance(waitingForDelay);
	f.settle();
	CHECK(newestOf(f, "rec").waitingFor ==
	      std::vector<WaitingFor>{{WaitingFor::Kind::recording, "take.wav"}, {WaitingFor::Kind::consumer, ""}});
	f.stores.runIo();
	f.settle();
	CHECK(linesOf(f.log, "descriptor 42 take.wav") == 1);
	CHECK(newestOf(f, "rec").state == NodeState::running);
	f.stores.hold = false;
	f.stopAll();
	f.settle();
	finishEverySink(f);
	CHECK(f.allGone == 1);
}

TEST_CASE("A recording not opened within 5 s fails its node start-failed, and the late open's file is released on the "
          "I/O executor",
          "[node_host][recording][deadline]") {
	Fixture f;
	f.stores.hold = true;
	addRecording(f, "rec", "take.wav");
	f.timers.advance(recordingBound - std::chrono::milliseconds{1});
	f.settle();
	CHECK(failureOf(f, "rec").empty());
	f.timers.advance(std::chrono::milliseconds{1});
	f.settle();
	CHECK(failureOf(f, "rec") == "start-failed: cannot open take.wav: not opened within 5 s");
	finishEverySink(f); // its teardown: the sink drains, then step 5 queues the recording's close
	f.log.clear();
	f.stores.runIo(); // the open runs at last; its completion lands on no configuration
	f.settle();
	f.stores.runIo();
	CHECK(indexOf(f.log, "recording rec take.wav") < indexOf(f.log, "io release recording take.wav"));
	CHECK(indexOf(f.log, "io release recording take.wav") < indexOf(f.log, "recording closed take.wav"));
	CHECK(linesOf(f.log, "descriptor 42 take.wav") == 0);
	f.stores.hold = false;
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A recording the folder refuses fails its node start-failed cannot open <path>, its consumer never begun, "
          "and a host with no recordings folder refuses every one",
          "[node_host][recording]") {
	SECTION("the folder's reason") {
		Fixture f;
		addRecording(f, "rec", "missing/take.wav");
		CHECK(failureOf(f, "rec") == "start-failed: cannot open missing/take.wav: no such folder");
		CHECK(linesOf(f.log, "descriptor 42 missing/take.wav") == 0);
		CHECK(f.internalErrors.told.empty());
		f.stopAll();
		finishEverySink(f);
		CHECK(f.allGone == 1);
	}
	SECTION("an adapter that cannot make a descriptor: a refusal, never ear's bug") {
		Fixture f;
		addRecording(f, "rec", "emfile/take.wav");
		CHECK(failureOf(f, "rec").starts_with("start-failed: cannot open emfile/take.wav: no descriptor"));
		CHECK(f.internalErrors.told.empty());
		f.stopAll();
		finishEverySink(f);
		CHECK(f.allGone == 1);
	}
	SECTION("no recordings folder") {
		Fixture f(HostShape{.recordings = false});
		addRecording(f, "rec", "take.wav");
		CHECK(failureOf(f, "rec") == "start-failed: cannot open take.wav: no recordings folder");
		CHECK(linesOf(f.log, "io open recording take.wav") == 0);
		f.stopAll();
		finishEverySink(f);
		CHECK(f.allGone == 1);
	}
}

TEST_CASE("A recording adapter's bug: its std::logic_error, or no file made, loses its node and is a "
          "record",
          "[node_host][recording][type-throw]") {
	const std::vector<std::pair<std::string, std::string>> cases{
		{"null/take.wav", "the recording adapter opened no file"},
		{"bug/take.wav", "the folder adapter broke its own rule"}};
	for (const auto& [path, what] : cases) {
		INFO(path);
		Fixture f;
		addRecording(f, "rec", path);
		CHECK_FALSE(MainLoopActivity::takeThrown());
		CHECK(f.internalErrors.told ==
		      std::vector<std::string>{"RecordingAdapter::open|rec|the I/O job open recording " + path + "|" + what});
		CHECK(failureOf(f, "rec") == "lost: internal error in RecordingAdapter::open: " + what);
		f.stopAll();
		finishEverySink(f);
		CHECK(f.allGone == 1);
	}
}

TEST_CASE("Two nodes recording to one path: the second is refused held by node <first> before its file is opened, "
          "however the path is spelled, and once the first is gone a retry runs",
          "[node_host][recording][claims]") {
	Fixture f;
	addRecording(f, "a", "take.wav");
	REQUIRE(newestOf(f, "a").state == NodeState::running);
	std::string spelling;
	SECTION("the same spelling") { spelling = "take.wav"; }
	SECTION("another spelling of it") { spelling = "./take.wav"; }
	addRecording(f, "b", spelling);
	CHECK(failureOf(f, "b") == "start-failed: cannot open take.wav: held by node a");
	CHECK(linesOf(f.log, "recording b " + spelling) == 0); // nothing of b opened, a's file never truncated
	CHECK(newestOf(f, "a").state == NodeState::running);
	f.host.nodeRemoved("a");
	finishEverySink(f);
	REQUIRE(f.host.start("b").has_value()); // a retry: the path is free now
	f.settle();
	CHECK(newestOf(f, "b").state == NodeState::running);
	CHECK(indexOf(f.log, "recording closed take.wav") < indexOf(f.log, "recording b " + spelling));
	f.stopAll();
	finishEverySink(f);
	CHECK(f.allGone == 1);
}

TEST_CASE("A removed file node and an added one on its path in one plan: the new one waits, said by ear.claim-wait and "
          "waitingFor, and opens the path once the old one closed it at its teardown's last step",
          "[node_host][recording][claims]") {
	Fixture f;
	addRecording(f, "a", "take.wav");
	f.log.clear();
	f.host.nodeRemoved("a");
	f.addInTurn("b", recordingConfig(f.log, "take.wav"));
	f.endTurn();
	f.blocks.events.at(1)->ready();
	f.settle();
	CHECK(linesOf(f.log, "diagnostic b ear.claim-wait") == 1);
	CHECK(f.diagnostics.details.back() == "recording:take.wav held by node a, which is closing");
	CHECK(linesOf(f.log, "recording b take.wav") == 0);
	f.timers.advance(waitingForDelay);
	f.settle();
	CHECK(newestOf(f, "b").waitingFor == std::vector<WaitingFor>{{WaitingFor::Kind::claim, "recording:take.wav"},
	                                                             {WaitingFor::Kind::recording, "take.wav"},
	                                                             {WaitingFor::Kind::consumer, ""}});
	REQUIRE(f.host.diagnosticsOf("b").size() == 1);
	CHECK(f.host.diagnosticsOf("b")[0].active);
	CHECK(f.host.diagnosticsOf("b")[0].subject == "recording:take.wav");
	finishEverySink(f); // a's teardown finishes: its step 5 closes the file and releases the path
	CHECK(indexOf(f.log, "node a gone dropped=0") < indexOf(f.log, "recording b take.wav"));
	// The wait is a condition: it ends at the grant, the same code and subject, its count kept.
	CHECK(linesOf(f.log, "diagnostic-ended b ear.claim-wait recording:take.wav") == 1);
	REQUIRE(f.host.diagnosticsOf("b").size() == 1);
	CHECK_FALSE(f.host.diagnosticsOf("b")[0].active);
	CHECK(f.host.diagnosticsOf("b")[0].count == 1);
	CHECK(f.host.diagnosticsOf("b")[0].detail == "recording:take.wav no longer waits for its holder");
	CHECK(indexOf(f.log, "io close recording take.wav") < indexOf(f.log, "io open recording take.wav"));
	CHECK(newestOf(f, "b").state == NodeState::running);
	f.stopAll();
	finishEverySink(f);
	CHECK(f.allGone == 1);
}

TEST_CASE("A recording a configuration leaked at the close deadline keeps refuses another node its path, naming it, "
          "and the late close starts the refused node",
          "[node_host][recording][claims][leak]") {
	Fixture f;
	addRecording(f, "a", "take.wav");
	f.host.nodeRemoved("a");
	addRecording(f, "b", "take.wav");
	REQUIRE(linesOf(f.log, "diagnostic b ear.claim-wait") == 1);
	f.timers.advance(closeDeadline);
	f.settle();
	REQUIRE(linesOf(f.log, "diagnostic a ear.close-overdue") == 1);
	REQUIRE(f.host.leaked() == 1);
	CHECK(failureOf(f, "b") == "start-failed: cannot open take.wav: held by node a's earlier configuration, which did "
	                           "not close; it starts when that closes");
	CHECK(linesOf(f.log, "recording b take.wav") == 0);      // nothing of it opened, the file never truncated
	CHECK(linesOf(f.log, "recording closed take.wav") == 0); // the leaked configuration's sink may still write it
	REQUIRE(f.sinks.made.size() == 2);
	f.sinks.made[1]->runClose(); // the refused node's failed configuration is gone first, so its restart is at once
	f.settle();
	f.log.clear();

	finishEverySink(f); // the leaked configuration's sink finally drains
	CHECK(linesOf(f.log, "diagnostic a ear.close-late ms=10000") == 1);
	CHECK(std::ranges::count(f.diagnostics.details, std::string("the configuration leaked at the close deadline closed "
	                                                            "10000 ms after its close began; its claims are "
	                                                            "released")) == 1);
	CHECK(linesOf(f.log, "recording closed take.wav") == 1); // closed at its late close, on the I/O executor
	CHECK(indexOf(f.log, "diagnostic a ear.close-late ms=10000") < indexOf(f.log, "recording b take.wav"));
	// The leaked file's close is on the I/O executor before the refused node's open truncates the path.
	CHECK(indexOf(f.log, "io close recording take.wav") < indexOf(f.log, "io open recording take.wav"));
	CHECK(indexOf(f.log, "recording closed take.wav") < indexOf(f.log, "recording b take.wav"));
	CHECK(newestOf(f, "b").state == NodeState::running);
	CHECK(std::ranges::count(f.listener.phases("b"), std::string("configuring (retry)")) == 1);
	CHECK(f.host.leaked() == 0);
	f.stopAll();
	finishEverySink(f);
	CHECK(f.allGone == 1);
}

TEST_CASE("A host destroyed with a recording node still running frees its instance before the recording, which closes "
          "on the I/O executor",
          "[node_host][recording]") {
	for (const bool driven : {true, false}) {
		INFO((driven ? "driven" : "never driven"));
		Fixture f;
		auto host = std::make_unique<NodeHost>(AudioFormat{ear::SampleRate::fixed<44100>(), 256}, f.blocks, f.resources,
		                                       f.mainLoop, f.timers, closeDeadline);
		host->nodeAdded(NodeSpec{"rec", "test", {}}, recordingConfig(f.log, "take.wav"));
		f.mainLoop.settle(); // its block made, its recording opened
		if (driven) {
			f.blocks.events.at(0)->ready();
			f.mainLoop.settle();
		}
		f.log.clear();
		host.reset(); // no stopAll: the configuration goes by its own destruction, as when a test throws or a boot fails
		const auto instanceGone = indexOf(f.log, "instance destroyed");
		const auto closed = indexOf(f.log, "recording closed take.wav");
		REQUIRE(instanceGone < static_cast<std::ptrdiff_t>(f.log.size()));
		REQUIRE(closed < static_cast<std::ptrdiff_t>(f.log.size()));
		CHECK(instanceGone < closed);
	}
}

// The per-turn flush of PipeWire's object changes (docs/architecture.md#isolation), T1's wait
// for an older block of the name and MainLoopActivity.

namespace {

/// A config asking for the playback card only.
std::shared_ptr<TestConfig> withPlayback(Log& log, std::string tag = {}) {
	auto config = std::make_shared<TestConfig>(log, std::move(tag));
	config->cards = {motuOut};
	return config;
}

/// Adds a node and runs it: its block made and ready, its cards ready, its drive completed.
void addRunning(Fixture& f, const NodeName& name, std::shared_ptr<const NodeConfig> config) {
	const std::size_t block = f.blocks.events.size();
	const std::size_t cards = f.cards.events.size();
	f.add(name, std::move(config));
	f.blocks.events.at(block)->ready();
	f.endTurn();
	for (std::size_t i = cards; i < f.cards.events.size(); ++i) f.cards.events[i]->ready();
	f.settle();
	REQUIRE(f.host.health().back().state == NodeState::running);
}

} // namespace

TEST_CASE("PipeWire's object changes of one turn run together in one flush, destroys first (engine companions, then "
          "blocks), then makes",
          "[node_host][flush]") {
	Fixture f;
	addRunning(f, "a", withPlayback(f.log));
	addRunning(f, "b", std::make_shared<TestConfig>(f.log, "b"));
	f.blocks.hold = true;
	f.log.clear();

	// One turn: c is added first, then a and b are removed and their silences complete.
	f.addInTurn("c", std::make_shared<TestConfig>(f.log, "c"));
	f.host.nodeRemoved("a");
	f.host.nodeRemoved("b");
	f.blocks.complete(0);                                                  // a's fade
	f.blocks.complete(0);                                                  // b's fade
	f.blocks.complete(0);                                                  // a's silence
	f.blocks.complete(0);                                                  // b's silence
	CHECK(std::ranges::count(f.log, std::string("make c 2 inputs")) == 0); // nothing made inside an input
	CHECK(std::ranges::count(f.log, std::string("block destroyed")) == 0);
	CHECK(std::ranges::count(f.log, std::string("card a.playback destroyed")) == 0);
	REQUIRE(f.mainLoop.queue.size() == 1); // one flush posted for the turn
	f.log.clear();

	f.endTurn();
	CHECK(f.log == Log{"card a.playback destroyed", "block destroyed", "node a gone dropped=0", "block destroyed",
	                   "node b gone dropped=0", "make c 2 inputs"});
	CHECK(f.mainLoop.queue.empty());
	f.blocks.hold = false;
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A block whose removal comes in the turn its making was queued is never made", "[node_host][flush]") {
	Fixture f;
	f.addInTurn("x", std::make_shared<TestConfig>(f.log));
	f.host.nodeRemoved("x");            // never driven: its destruction is queued behind its making
	CHECK(f.host.health().size() == 1); // stopping until the flush ran
	f.log.clear();
	f.endTurn();
	CHECK(f.log == Log{"node x gone dropped=0"});
	CHECK(f.blocks.events.empty());
	CHECK(f.host.health().empty());
	f.stopAll();
	CHECK(f.allGone == 1);
}

TEST_CASE("A name added back gets its block only once the older block is destroyed, in the same flush, and its "
          "configuration once the older node is gone",
          "[node_host][flush]") {
	Fixture f;
	auto old = std::make_shared<TestConfig>(f.log, "old");
	old->withSinks(1); // the old configuration closes only when the test says
	addRunning(f, "rec", old);
	old.reset();
	f.log.clear();

	f.host.nodeRemoved("rec");
	f.addInTurn("rec", std::make_shared<TestConfig>(f.log, "next"));
	CHECK(f.log == Log{"node rec stopping", "fade", "node rec starting"}); // waiting: no block, no start
	f.log.clear();

	f.endTurn(); // the fade completes: the silence is posted
	CHECK(f.log == Log{"drive nothing"});
	f.log.clear();
	f.endTurn(); // the silence completes: the old block's destruction is queued
	CHECK(f.log == Log{"release", "sink rec.tap1 close"});
	f.log.clear();
	f.endTurn(); // one flush: the old block destroyed, then the new one made behind it
	CHECK(f.log == Log{"block destroyed", "make rec 2 inputs"});
	CHECK(f.mainLoop.queue.empty());
	CHECK(f.blocks.activities.back() == "make block rec");
	CHECK(MainLoopActivity::current().empty());
	f.log.clear();

	f.finishSink(0); // the old node is gone: the new one configures
	CHECK(f.log == Log{"sink rec.tap1 destroyed", "instance destroyed", "config old destroyed",
	                   "node rec gone dropped=0", "configure 44100 next", "prepare 44100/256"});
	f.log.clear();
	f.blocks.events.at(1)->ready();
	f.settle();
	CHECK(f.log == Log{"drive code", "node rec running"});
	CHECK(f.blocks.events.size() == 2);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A name added back three times in one turn has one block at a time, and only the newest configures",
          "[node_host][flush]") {
	Fixture f;
	auto old = std::make_shared<TestConfig>(f.log, "one");
	old->withSinks(1);
	addRunning(f, "rec", old);
	old.reset();
	f.log.clear();

	f.host.nodeRemoved("rec");
	f.addInTurn("rec", std::make_shared<TestConfig>(f.log, "two"));
	f.host.nodeRemoved("rec");
	f.addInTurn("rec", std::make_shared<TestConfig>(f.log, "three"));
	f.host.nodeRemoved("rec");
	f.addInTurn("rec", std::make_shared<TestConfig>(f.log, "four"));
	// Two and three waited behind the first block and were removed with nothing to destroy.
	CHECK(std::ranges::count(f.log, std::string("node rec gone dropped=0")) == 2);
	REQUIRE(f.host.health().size() == 2);
	CHECK(f.host.health()[0].state == NodeState::stopping);
	CHECK(f.host.health()[1].state == NodeState::starting);
	f.log.clear();

	f.settle();
	CHECK(f.log == Log{"drive nothing", "release", "sink rec.tap1 close", "block destroyed", "make rec 2 inputs"});
	CHECK(f.blocks.events.size() == 2);
	f.log.clear();
	f.finishSink(0);
	CHECK(f.log == Log{"sink rec.tap1 destroyed", "instance destroyed", "config one destroyed",
	                   "node rec gone dropped=0", "configure 44100 four", "prepare 44100/256"});
	f.blocks.events.at(1)->ready();
	f.settle();
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("An engine companion's ready told inside its making, during the flush, is handled after that flush item, "
          "and a block a destroy frees is made in the same flush",
          "[node_host][flush]") {
	Fixture f;
	f.cards.readyInMake = true;
	f.add("c", withPlayback(f.log));
	addRunning(f, "a", std::make_shared<TestConfig>(f.log));
	f.host.nodeRemoved("a");
	f.endTurn(); // a's fade completes: its silence is posted
	f.endTurn(); // a's silence completes: its block's destruction is queued
	f.log.clear();

	// The same turn: a added back (its block waits for the old one), and c's block ready (its card's making queued).
	f.addInTurn("a", std::make_shared<TestConfig>(f.log, "back"));
	f.blocks.events.at(0)->ready();
	CHECK(f.cards.events.empty());
	f.log.clear();

	f.endTurn();
	CHECK(f.log == Log{"block destroyed", "node a gone dropped=0", "configure 44100 back", "prepare 44100/256",
	                   "card c.playback of c Pro24 pb.1,pb.2 at 44100", "card c.playback made", "prepare 44100/256",
	                   "drive code", "make a 2 inputs"});
	REQUIRE(f.cards.targets.size() == 1);
	CHECK(f.cards.targets[0].blockId == 0xFFFFFFFFU); // TestBlock has no engine id
	CHECK(f.cards.activities == std::vector<std::string>{"make engine companion c"});
	CHECK(f.blocks.activities.back() == "make block a");
	CHECK(MainLoopActivity::current().empty());
	CHECK(f.mainLoop.queue.size() == 1); // c's drive completion; no second flush
	f.settle();
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

namespace {

/// A block whose id is given, as FilterPortBlock reads its engine node's id once STREAMING.
struct IdBlocks final : PortBlockFactory {
	struct Block final : PortBlock {
		std::uint32_t id;
		Executor& mainLoop;
		Block(std::uint32_t i, Executor& m) : id(i), mainLoop(m) {}
		void drive(DriveRequest, std::move_only_function<void(std::uint64_t)> done) override {
			mainLoop.post([done = std::move(done)]() mutable { done(0); });
		}
		void fadeOut(std::move_only_function<void()> done) override { mainLoop.post(std::move(done)); }
		void settle() override {}
		std::uint64_t takenAt() const noexcept override { return 0; }
		std::uint32_t blockId() const noexcept override { return id; }
		NodeCounts counts() const noexcept override { return {}; }
	};
	Executor& mainLoop;
	std::uint32_t next = 40;
	std::vector<PortBlockEvents*> events;
	explicit IdBlocks(Executor& m) : mainLoop(m) {}
	std::unique_ptr<PortBlock> make(const NodeName&, const Ports&, const AudioFormat&, PortBlockEvents& e,
	                                std::span<const MeterDeclaration>) override {
		events.push_back(&e);
		return std::make_unique<Block>(next++, mainLoop);
	}
};

/// A class whose configure records what it sees in MainLoopActivity.
struct ActivityConfig final : NodeConfig {
	struct Instance final : ErasedInstance {
		Log& log;
		explicit Instance(Log& l) : log(l) {}
		Configured configure(CreateContext& cx) override {
			log.push_back("configure in " + MainLoopActivity::current());
			return Erased::applied(std::make_unique<TestAudioCode>(log));
		}
	};
	Log& log;
	Ports ports_ = testPorts();
	explicit ActivityConfig(Log& l) : log(l) {}
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext&) const override { return std::make_unique<Instance>(log); }
};

} // namespace

TEST_CASE("An engine companion is made with its block's id, read once the block is ready (5.7)", "[node_host][flush]") {
	Log log;
	QueueExecutor mainLoop;
	IdBlocks blocks{mainLoop};
	TestCards cards{log};
	TestReceivers receivers{log};
	TestSinks sinks{log, mainLoop};
	TestSources sources{log};
	ResourceRegistry resources{
		ResourceAdapters{.cards = &cards, .receivers = &receivers, .sinks = &sinks, .sources = &sources}};
	NodeCatalogue catalogue{{}};
	DesiredGraph graph{catalogue};
	FakeTimers timers;
	NodeHost host{
		AudioFormat{ear::SampleRate::fixed<44100>(), 256}, blocks, resources, mainLoop, timers, closeDeadline};
	host.nodeAdded(NodeSpec{"motu", "test", {}}, withCards(log));
	host.nodeAdded(NodeSpec{"fpp", "test", {}}, withReceiver(log));
	mainLoop.runPosted();
	REQUIRE(blocks.events.size() == 2);
	blocks.events[1]->ready();
	blocks.events[0]->ready();
	mainLoop.runPosted();
	REQUIRE(cards.targets.size() == 2);
	CHECK(cards.targets[0].blockId == 40);
	CHECK(cards.targets[1].blockId == 40);
	REQUIRE(receivers.targets.size() == 1);
	CHECK(receivers.targets[0].blockId == 41);
	CHECK(receivers.targets[0].blockNode == "fpp");
	host.stopAll(graph.close(), [] {});
	mainLoop.settle();
}

TEST_CASE("MainLoopActivity names each type hook while it runs, and is empty between inputs", "[node_host][flush]") {
	Fixture f;
	f.add("net", std::make_shared<ActivityConfig>(f.log));
	CHECK(f.log.at(1) == "configure in configure net");
	CHECK(f.blocks.activities == std::vector<std::string>{"make block net"});
	CHECK(MainLoopActivity::current().empty());
	f.stopAll();
	f.settle();
	CHECK(MainLoopActivity::current().empty());
}

// Fades, bounds and the wedged data loop (docs/architecture.md#the-node-lifecycle).

namespace {

/// The calls into PipeWire a fake block or adapter logs: none may follow a wedge.
bool isEngineCall(const std::string& line) {
	return line.starts_with("make ") || line == "fade" || line.starts_with("drive ") || line == "block destroyed" ||
	       line.starts_with("card ") || line.starts_with("receiver ");
}

std::size_t engineCalls(const Log& log) { return static_cast<std::size_t>(std::ranges::count_if(log, isEngineCall)); }

/// A class with the routable output bank "out" (two) and the inside output bank "pb" (two), as a card's.
struct OutputConfig final : NodeConfig {
	struct Instance final : ErasedInstance {
		Log& log;
		explicit Instance(Log& l) : log(l) {}
		Configured configure(CreateContext& cx) override {
			return Erased::applied(std::make_unique<TestAudioCode>(log));
		}
	};
	Log& log;
	Ports ports_{{{Direction::input, "in", {"1"}},
	              {Direction::output, "out", {"left", "right"}},
	              {Direction::output, "pb", {"1", "2"}, PortBank::Reach::inside}}};
	explicit OutputConfig(Log& l) : log(l) {}
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext&) const override { return std::make_unique<Instance>(log); }
};

} // namespace

TEST_CASE("Every output the code writes is faded in at its drive and out before a silence, and a node with no output "
          "is silenced unfaded",
          "[node_host][fade]") {
	Fixture f;
	addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
	auto rec = std::make_shared<TestConfig>(f.log);
	rec->ports_ = Ports{{{Direction::input, "in", {"a"}}}}; // inputs only
	addRunning(f, "rec", rec);
	// Public outputs, then inside outputs (process()'s order): all four faded; the input-only node has none.
	REQUIRE(f.blocks.modes.faded.size() == 2);
	CHECK(f.blocks.modes.faded[0] == std::vector<bool>{true, true, true, true});
	CHECK(f.blocks.modes.faded[1].empty());
	f.log.clear();

	f.update("amp", std::make_shared<OutputConfig>(f.log));
	CHECK(f.log == Log{"fade", "node amp stopping"}); // the barrier waits for the fade's acknowledgement
	f.log.clear();
	f.settle();
	CHECK(f.log.at(0) == "drive nothing");
	CHECK(f.log.back() == "node amp running");
	CHECK(f.blocks.modes.faded.back() == std::vector<bool>{true, true, true, true}); // the restart fades in again
	f.log.clear();

	f.host.nodeRemoved("rec");
	CHECK(f.log == Log{"node rec stopping", "drive nothing"}); // nothing to fade: the silence at once
	f.settle();
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
	CHECK(f.diagnostics.details.empty());
}

TEST_CASE("A fade unacknowledged for 100 ms is silenced unfaded, with ear.fade-unacknowledged", "[node_host][fade]") {
	Fixture f;
	addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
	f.blocks.hold = true;
	f.log.clear();

	f.host.nodeRemoved("amp");
	REQUIRE(f.blocks.held.size() == 1); // the fade, never acknowledged (its block is STREAMING and silent)
	f.timers.advance(std::chrono::milliseconds(99));
	CHECK(f.log == Log{"node amp stopping", "fade"});
	f.timers.advance(std::chrono::milliseconds(1));
	CHECK(f.log == Log{"node amp stopping", "fade", "diagnostic amp ear.fade-unacknowledged ms=100", "drive nothing"});
	CHECK(f.blocks.modes.settles == 1); // settled before it judged
	CHECK(f.diagnostics.details.back() ==
	      "the fade before its silence was not acknowledged within 100 ms, so the silence was taken unfaded");
	f.log.clear();

	f.blocks.complete(0); // a late acknowledgement is stale: dropped
	CHECK(f.log.empty());
	f.blocks.complete(0); // the silence
	f.endTurn();
	CHECK(f.log == Log{"release", "block destroyed", "node amp gone dropped=0"});
	CHECK(f.host.leaked() == 0);
	CHECK(f.timers.live() == 0);
	f.stopAll();
	CHECK(f.allGone == 1);
}

TEST_CASE("A bound that fires before its completion was dispatched completes it from settle() and judges nothing",
          "[node_host][fade]") {
	Fixture f;
	addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
	f.blocks.modes.stall = true; // the data loop completes everything; the main loop stalls before its events
	f.log.clear();

	f.host.nodeRemoved("amp");
	// The main loop stalls 6 s: the fade's timer fires first, settles the block and hears the fade done.
	f.timers.advance(std::chrono::milliseconds(6'000));
	CHECK(f.log == Log{"node amp stopping", "fade", "drive nothing"});
	// It stalls again past the barrier's bound: the silence completed meanwhile, so nothing is judged.
	f.timers.advance(std::chrono::milliseconds(6'000));
	f.endTurn();
	CHECK(f.log ==
	      Log{"node amp stopping", "fade", "drive nothing", "release", "block destroyed", "node amp gone dropped=0"});
	CHECK(f.diagnostics.details.empty()); // no fade unacknowledged, no barrier overdue, no wedge
	CHECK(f.host.leaked() == 0);

	// The data loop is not wedged: a node added afterwards gets its block.
	f.blocks.modes.stall = false;
	f.add("next", std::make_shared<OutputConfig>(f.log));
	CHECK(f.log.back() == "make next 1 inputs");
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// The fake cannot model STREAMING: a block that leaves it completes by signal, which port_block_test.cpp's "A block that
// is PAUSED takes a drive in its invoke and completes it" and "A fade-out on a block that is not processing, or that
// leaves STREAMING mid-fade, is acknowledged by signal" show on the real engine (B1). Here: such completions, late but
// inside their bounds, judge nothing.
TEST_CASE("A drive or a fade completed late but inside its bound judges nothing, and the loop is not judged wedged",
          "[node_host][fade]") {
	Fixture f;
	f.blocks.hold = true;
	f.add("amp", std::make_shared<OutputConfig>(f.log));
	f.blocks.events.at(0)->ready();
	REQUIRE(f.blocks.held.size() == 1); // the drive, in flight as the block goes PAUSED
	f.timers.advance(std::chrono::milliseconds(4'000));
	f.blocks.complete(0); // completed by signal, applied in its invoke, before the bound
	CHECK(f.host.health().at(0).state == NodeState::running);
	f.host.nodeRemoved("amp");
	REQUIRE(f.blocks.held.size() == 1); // the fade, acknowledged by signal on a block no longer processing
	f.timers.advance(std::chrono::milliseconds(50));
	f.blocks.complete(0);
	f.timers.advance(std::chrono::milliseconds(4'900));
	f.blocks.complete(0); // the silence, inside its bound
	f.timers.advance(std::chrono::milliseconds(10'000));
	f.endTurn();
	CHECK(f.diagnostics.details.empty());
	CHECK(f.host.health().empty());
	CHECK(f.host.leaked() == 0);
	f.blocks.hold = false;
	f.stopAll();
	CHECK(f.allGone == 1);
}

TEST_CASE("A barrier overdue for 5 s marks the data loop wedged: every later teardown is leaked and no PipeWire call "
          "is made",
          "[node_host][wedge]") {
	Fixture f;
	addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
	addRunning(f, "desk", withPlayback(f.log));
	addRunning(f, "rec", std::make_shared<WorkerConfig>(f.log));
	f.blocks.hold = true; // the data loop runs no invoke from here on
	f.log.clear();

	f.host.nodeRemoved("amp");
	f.timers.advance(std::chrono::milliseconds(100)); // the fade unacknowledged: the silence posted unfaded
	f.timers.advance(std::chrono::milliseconds(4'999));
	CHECK(std::ranges::count(f.log, std::string("engine diagnostic ear.data-loop-wedged ms=5000")) == 0);
	f.log.clear();
	f.timers.advance(std::chrono::milliseconds(1));
	// The barrier overdue names the node, the wedge is said once with no node, then the removal goes on, leaking.
	CHECK(f.log == Log{"diagnostic amp ear.barrier-overdue ms=5000", "engine diagnostic ear.data-loop-wedged ms=5000"});
	CHECK(f.diagnostics.details.back() == "node amp's barrier did not complete within 5000 ms: the data loop runs no "
	                                      "invoke, so no further engine change is applied; restart ear to recover");
	f.log.clear();
	f.endTurn(); // the flush: amp's block is leaked, not destroyed, and amp is gone
	CHECK(f.log == Log{"node amp gone dropped=0"});
	CHECK(f.host.leaked() == 2); // its configuration and its block
	f.log.clear();

	SECTION("a running node goes on running, and its removal leaks it with no fade, silence or destroy") {
		REQUIRE(f.host.health().size() == 2);
		CHECK(f.host.health()[0].state == NodeState::running);
		f.host.nodeRemoved("desk");
		f.host.nodeRemoved("rec");
		f.endTurn();
		CHECK(engineCalls(f.log) == 0);
		CHECK(f.host.health().empty());
		CHECK(std::ranges::count(f.log, std::string("node desk gone dropped=0")) == 1);
		CHECK(std::ranges::count(f.log, std::string("node rec gone dropped=0")) == 1);
		CHECK(f.host.leaked() ==
		      6); // and desk's configuration (its card with it) and block; rec's configuration and block
		CHECK(f.diagnostics.details.size() == 3); // nothing more said: fade, barrier, wedge
	}
	SECTION("a restart fails engine-refused: nothing is configured on a wedged loop") {
		f.update("desk", withPlayback(f.log, "B"));
		f.endTurn();
		CHECK(engineCalls(f.log) == 0);
		CHECK(f.log.back() == "node desk failed engine-refused: the data loop is wedged");
		CHECK(std::ranges::count(f.log, std::string("configure 44100 B")) == 0);
	}
	SECTION("a drive whose invoke never runs is a barrier overdue too") {
		Fixture g;
		g.blocks.hold = true;
		g.add("amp", std::make_shared<OutputConfig>(g.log));
		g.blocks.events.at(0)->ready(); // the drive posted, never completed
		g.log.clear();
		g.timers.advance(std::chrono::milliseconds(5'000));
		CHECK(g.log == Log{"diagnostic amp ear.barrier-overdue ms=5000",
		                   "engine diagnostic ear.data-loop-wedged ms=5000",
		                   "node amp failed engine-refused: the data loop is wedged"});
		g.stopAll();
		g.endTurn();
		CHECK(g.allGone == 1);
		CHECK(engineCalls(g.log) == 0);
	}
	f.stopAll();
	f.endTurn();
	CHECK(f.allGone == 1);
	CHECK(engineCalls(f.log) == 0);
}

TEST_CASE("A node added after the wedge fails engine-refused without a block", "[node_host][wedge]") {
	Fixture f;
	addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
	f.blocks.hold = true;
	f.host.nodeRemoved("amp");
	f.timers.advance(std::chrono::milliseconds(100));
	f.timers.advance(std::chrono::milliseconds(5'000));
	f.endTurn();
	f.log.clear();

	f.add("late", std::make_shared<OutputConfig>(f.log));
	CHECK(f.log == Log{"node late failed engine-refused: the data loop is wedged"}); // no start, no block
	CHECK(f.blocks.events.size() == 1);
	f.host.nodeRemoved("late");
	f.endTurn();
	CHECK(f.log.back() == "node late gone dropped=0");
	CHECK(engineCalls(f.log) == 0);
	f.stopAll();
	CHECK(f.allGone == 1);
}

TEST_CASE("stopAll after the wedge reaches allGone at once and makes no PipeWire call", "[node_host][wedge]") {
	Fixture f;
	auto rec = std::make_shared<TestConfig>(f.log); // with a sink: a teardown closes it on its thread
	rec->withSinks(1);
	addRunning(f, "rec", rec);
	addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
	f.add("fpp", withReceiver(f.log));
	f.blocks.events.back()->ready();
	f.endTurn();
	f.receivers.events.back()->ready();
	f.settle();
	REQUIRE(f.host.health().back().state == NodeState::running);
	f.blocks.hold = true;
	f.update("amp", std::make_shared<OutputConfig>(f.log)); // a restart's fade in flight when the loop wedges
	f.host.nodeRemoved("fpp");
	f.timers.advance(std::chrono::milliseconds(100));
	f.log.clear();
	f.timers.advance(std::chrono::milliseconds(5'000)); // fpp's silence overdue: wedged
	REQUIRE(std::ranges::count(f.log, std::string("engine diagnostic ear.data-loop-wedged ms=5000")) == 1);
	f.log.clear();

	f.stopAll();
	f.endTurn();
	CHECK(f.allGone == 1);
	CHECK(engineCalls(f.log) == 0);
	CHECK(f.host.health().empty());
	CHECK(f.sinks.pendingCloses.empty()); // a leaked configuration's sink is never closed: its tap may be written
	CHECK(f.host.leaked() > 0);           // main.cpp then leaves through std::_Exit
}

TEST_CASE("Stopping 16 nodes posts every fade at once", "[node_host][fade]") {
	Fixture f;
	for (int i = 0; i < 16; ++i) addRunning(f, "n" + std::to_string(i), std::make_shared<OutputConfig>(f.log));
	f.log.clear();
	f.stopAll();
	CHECK(std::ranges::count(f.log, std::string("fade")) == 16);
	CHECK(std::ranges::count(f.log, std::string("drive nothing")) == 0);
	f.endTurn(); // one turn: every acknowledgement, then every silence
	CHECK(std::ranges::count(f.log, std::string("drive nothing")) == 16);
	f.settle();
	CHECK(f.allGone == 1);
	CHECK(std::ranges::count(f.log, std::string("block destroyed")) == 16);
}

// docs/architecture.md#faults-by-owner: a factory refuses through lost(), never by a throw, so one that throws has a bug
// of its own; NodeHost changed nothing yet where it calls it, so the fault is its node's alone.
TEST_CASE("A factory or an adapter that throws inside the flush is told as ear's bug and fails only its node lost",
          "[node_host][flush]") {
	SECTION("the port block's factory") {
		Fixture f;
		addRunning(f, "ok", std::make_shared<OutputConfig>(f.log));
		f.blocks.throwInMake = true;
		f.addInTurn("amp", std::make_shared<OutputConfig>(f.log));
		f.endTurn(); // nothing thrown out of NodeHost
		CHECK_FALSE(MainLoopActivity::takeThrown());
		CHECK(f.internalErrors.told ==
		      std::vector<std::string>{"PortBlockFactory::make|amp|make block amp|no memory for amp"});
		CHECK(failureOf(f, "amp") == "lost: internal error in PortBlockFactory::make: no memory for amp");
		CHECK(f.host.health().at(1).blockLost);
		CHECK(f.host.health().at(0).state == NodeState::running); // the rest of the graph runs on
		CHECK(MainLoopActivity::current().empty());
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
	SECTION("an engine companion's adapter") {
		Fixture f;
		f.cards.throwInMake = true;
		f.add("desk", withPlayback(f.log));
		f.blocks.events.at(0)->ready();
		f.endTurn(); // nothing thrown out of NodeHost
		CHECK_FALSE(MainLoopActivity::takeThrown());
		CHECK(f.internalErrors.told == std::vector<std::string>{"SoundCardCompanions::make|desk|make engine companion "
		                                                        "desk|no card Pro24"});
		CHECK(failureOf(f, "desk") == "lost: internal error in SoundCardCompanions::make: no card Pro24");
		CHECK_FALSE(f.host.health().at(0).blockLost); // a retry makes the companion afresh
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
}

TEST_CASE("A bound whose settle ran an earlier completion gives the request a grace instead of a judgement",
          "[node_host][wedge]") {
	Fixture f;
	addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
	f.blocks.hold = true;
	f.host.nodeRemoved("amp");
	f.timers.advance(std::chrono::milliseconds(100)); // the fade unacknowledged: the silence posted behind it
	REQUIRE(f.blocks.held.size() == 2);               // the fade, then the silence
	// The fade's invoke ran late, its event not yet dispatched: the silence's invoke is posted only by the settle
	// the barrier's bound makes, so the data loop has had no chance at it.
	f.blocks.applyHeld(0, 0);
	f.log.clear();
	SECTION("the silence completes within the grace") {
		f.timers.advance(std::chrono::milliseconds(5'000));
		CHECK(f.log.empty());
		f.timers.advance(std::chrono::milliseconds(900));
		f.blocks.complete(0);
		f.endTurn();
		CHECK(f.log == Log{"release", "block destroyed", "node amp gone dropped=0"});
		CHECK(f.host.leaked() == 0);
	}
	SECTION("it does not: judged at the grace's end, with the whole wait") {
		f.timers.advance(std::chrono::milliseconds(5'000));
		f.timers.advance(std::chrono::milliseconds(1'000));
		CHECK(f.log ==
		      Log{"diagnostic amp ear.barrier-overdue ms=6000", "engine diagnostic ear.data-loop-wedged ms=6000"});
	}
	f.stopAll();
	f.endTurn();
	CHECK(f.allGone == 1);
}

TEST_CASE("A bound whose timer fires late (the whole process stalled) gives the request a grace instead of a judgement",
          "[node_host][wedge]") {
	Fixture f;
	addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
	f.blocks.hold = true;
	f.host.nodeRemoved("amp");
	f.log.clear();
	f.timers.advance(std::chrono::milliseconds(6'000)); // frozen 6 s: the fade's timer fires 5.9 s late
	CHECK(f.log.empty());
	f.timers.advance(std::chrono::milliseconds(100)); // then on time, after its grace
	CHECK(f.log == Log{"diagnostic amp ear.fade-unacknowledged ms=6100", "drive nothing"});
	f.log.clear();
	f.timers.advance(std::chrono::milliseconds(7'000)); // frozen again past the barrier's bound
	CHECK(f.log.empty());                               // no wedge: the data loop was frozen with the rest
	f.blocks.complete(1);                               // the silence, inside its grace
	f.endTurn();
	CHECK(f.log == Log{"release", "block destroyed", "node amp gone dropped=0"});
	CHECK(f.diagnostics.details.size() == 1);
	f.blocks.complete(0); // the late fade's acknowledgement finds nothing
	f.stopAll();
	CHECK(f.allGone == 1);
}

TEST_CASE("A node whose block was leaked on a wedged loop is never freed: the block may still tell it",
          "[node_host][wedge]") {
	Fixture f;
	addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
	f.blocks.hold = true;
	f.host.nodeRemoved("amp");
	f.timers.advance(std::chrono::milliseconds(100));
	f.timers.advance(std::chrono::milliseconds(5'000));
	f.endTurn();
	REQUIRE(f.host.health().empty());
	f.add("next", std::make_shared<OutputConfig>(f.log)); // prunes removed nodes, but keeps amp's for its block
	f.blocks.events.at(0)->lost("the engine removed it"); // amp's leaked block tells it: nothing is freed, nothing told
	f.blocks.events.at(0)->ready();
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].name == "next");
	f.stopAll();
	f.endTurn();
	CHECK(f.allGone == 1);
}

TEST_CASE("A card's playback bank, an inside output, fades in at every drive and out before a restart's and a "
          "removal's silence",
          "[node_host][fade]") {
	Fixture f;
	addRunning(f, "desk", withPlayback(f.log, "A"));
	REQUIRE(f.blocks.modes.faded.size() == 1);
	CHECK(f.blocks.modes.faded[0] == std::vector<bool>{true, true}); // pb.1 and pb.2, which feed desk.playback
	f.log.clear();
	f.update("desk", withPlayback(f.log, "B"));
	CHECK(f.log.at(0) == "fade");
	f.settle();
	CHECK(indexOf(f.log, "fade") < indexOf(f.log, "drive nothing"));
	f.cards.events.back()->ready();
	f.settle();
	REQUIRE(f.blocks.modes.faded.size() == 2);
	CHECK(f.blocks.modes.faded[1] == std::vector<bool>{true, true});
	f.log.clear();
	f.host.nodeRemoved("desk");
	CHECK(f.log == Log{"node desk stopping", "fade"});
	f.settle();
	CHECK(f.log.at(2) == "drive nothing");
	CHECK(f.log.back() == "node desk gone dropped=0");
	f.stopAll();
	CHECK(f.allGone == 1);
}

// ---- The node's health (docs/architecture.md#the-node-lifecycle): the wanted state, health per transition,
// waitingFor's pacing, the operations and the change of ports.

namespace {

using Phases = std::vector<std::string>;

NodeChange outcome(NodeOutcome what, std::vector<std::string> keys = {}) { return NodeChange{what, std::move(keys)}; }

void change(Fixture& f, const NodeName& name, std::shared_ptr<const NodeConfig> config, NodeOutcome what,
            bool disabled) {
	f.host.nodeChanged(NodeSpec{name, "test", {{"new", true}}, disabled}, std::move(config), outcome(what, {"new"}));
}

std::string replyText(const LifecycleReply& reply) {
	if (reply) return std::string(appliedName(*reply));
	switch (reply.error().code) {
	case LifecycleRefusal::Code::unknownNode:
		return "unknown-node";
	case LifecycleRefusal::Code::nodeDisabled:
		return "node-disabled";
	case LifecycleRefusal::Code::notRestartable:
		return reply.error().reason == LifecycleRefusal::Reason::blockLost ? "not-restartable block-lost"
		                                                                   : "not-restartable not-started";
	case LifecycleRefusal::Code::stopping:
		return "stopping";
	}
	return "?";
}

} // namespace

TEST_CASE("A health notification for every change of any member, in order: a normal start is added, configuring, "
          "configured, starting, running",
          "[node_host][health]") {
	Fixture f;
	addRunning(f, "noise", std::make_shared<OutputConfig>(f.log));
	CHECK(f.listener.phases("noise") == Phases{"added", "configuring", "configured", "starting", "running"});
	for (const NodeHealth& told : f.listener.told) {
		CHECK(told.wanted == Wanted::running);
		CHECK(told.waitingFor.empty());
		CHECK(told.state == stateOf(told.phase));
	}
	f.stopAll();
	f.settle();
	CHECK(f.listener.phases("noise").back() == "stopping (removing)");
	CHECK(f.allGone == 1);
}

TEST_CASE("A stop keeps the configuration: no resource released, and start drives it again",
          "[node_host][operations]") {
	Fixture f;
	addRunning(f, "desk", withPlayback(f.log));
	f.log.clear();
	f.listener.told.clear();

	CHECK(replyText(f.host.stop("desk")) == "stop");
	CHECK(f.log == Log{"fade", "node desk stopping"});
	f.settle();
	// Silenced, released and prepared afresh; the card stays.
	CHECK(f.log ==
	      Log{"fade", "node desk stopping", "drive nothing", "release", "prepare 44100/256", "node desk stopped"});
	CHECK(f.listener.phases("desk") == Phases{"stopping (stop)", "stopped"});
	CHECK(f.host.health()[0].wanted == Wanted::stopped);
	CHECK(replyText(f.host.stop("desk")) == "unchanged");
	f.log.clear();
	f.listener.told.clear();

	CHECK(replyText(f.host.start("desk")) == "start");
	f.settle();
	CHECK(f.log == Log{"drive code", "node desk starting", "node desk running"});
	CHECK(f.listener.phases("desk") == Phases{"starting", "running"});
	REQUIRE(f.blocks.modes.faded.size() == 2);
	CHECK(f.blocks.modes.faded[1] == std::vector<bool>{true, true}); // the card's bank fades in again
	CHECK(replyText(f.host.start("desk")) == "unchanged");
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("An operation's judged callback hears the reply before the stop's fade and health, and a refusal's too",
          "[node_host][operations]") {
	Fixture f;
	addRunning(f, "desk", withPlayback(f.log));
	f.log.clear();
	f.listener.told.clear();
	const auto judged = [&f](const LifecycleReply& reply) { f.log.push_back("judged " + replyText(reply)); };

	CHECK(replyText(f.host.stop("desk", judged)) == "stop");
	CHECK(f.log == Log{"judged stop", "fade", "node desk stopping"});
	f.settle();
	f.log.clear();
	CHECK(replyText(f.host.start("desk", judged)) == "start");
	CHECK(f.log.front() == "judged start");
	CHECK(replyText(f.host.restart("ghost", judged)) == "unknown-node");
	CHECK(f.log.back() == "judged unknown-node");
	f.stopAll();
	CHECK(replyText(f.host.stop("desk", judged)) == "stopping");
	CHECK(f.log.back() == "judged stopping");
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A card's playback bank fades out before a stop's and a disable's silence too", "[node_host][fade]") {
	Fixture f;
	addRunning(f, "desk", withPlayback(f.log, "A"));
	f.log.clear();
	REQUIRE(replyText(f.host.stop("desk")) == "stop");
	f.settle();
	CHECK(indexOf(f.log, "fade") < indexOf(f.log, "drive nothing"));
	REQUIRE(replyText(f.host.start("desk")) == "start");
	f.settle();
	f.log.clear();
	change(f, "desk", withPlayback(f.log, "A"), NodeOutcome::disable, true);
	CHECK(f.log.at(0) == "fade");
	f.settle();
	CHECK(indexOf(f.log, "fade") < indexOf(f.log, "drive nothing"));
	CHECK(indexOf(f.log, "drive nothing") < indexOf(f.log, "node desk disabled"));
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE(
	"disable tears the whole configuration down, keeps the block and drops the stop, and enable configures afresh",
	"[node_host][disabled]") {
	Fixture f;
	addRunning(f, "desk", withPlayback(f.log, "A"));
	REQUIRE(replyText(f.host.stop("desk")) == "stop");
	f.settle();
	f.log.clear();
	f.listener.told.clear();

	change(f, "desk", withPlayback(f.log, "B"), NodeOutcome::disable, true);
	f.settle();
	// Stopped already, so no fade or barrier (T20); the configuration goes, its card in the turn's flush; the block stays.
	CHECK(f.log == Log{"release", "node desk stopping", "config A destroyed", "node desk disabled",
	                   "card desk.playback destroyed"});
	CHECK(f.listener.phases("desk") == Phases{"stopping (disabling)", "disabled"});
	CHECK(f.host.health()[0].wanted == Wanted::disabled);
	CHECK(replyText(f.host.stop("desk")) == "node-disabled");
	CHECK(replyText(f.host.start("desk")) == "node-disabled");
	CHECK(replyText(f.host.restart("desk")) == "node-disabled");
	f.log.clear();
	f.listener.told.clear();

	// A change while disabled is stored; the enable takes the newest, and the stop was dropped: it runs.
	change(f, "desk", withPlayback(f.log, "C"), NodeOutcome::stored, true);
	CHECK(f.log == Log{"config B destroyed"});
	f.log.clear();
	change(f, "desk", withPlayback(f.log, "D"), NodeOutcome::enable, false);
	f.endTurn();
	f.cards.events.back()->ready();
	f.settle();
	CHECK(f.log == Log{"config C destroyed", "configure 44100 D", "node desk starting",
	                   "card desk.playback of desk Pro24 pb.1,pb.2 at 44100", "prepare 44100/256", "drive code",
	                   "node desk running"});
	CHECK(f.listener.phases("desk") == Phases{"configuring (enabling)", "configured", "starting", "running"});
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A node added disabled is never configured, and its removal needs no barrier", "[node_host][disabled]") {
	Fixture f;
	f.host.nodeAdded(NodeSpec{"porch", "test", {}, true}, std::make_shared<TestConfig>(f.log, "P"));
	f.endTurn();
	CHECK(f.log == Log{"node porch disabled", "make porch 2 inputs"}); // only disabled told (T19), the block made
	CHECK(f.listener.phases("porch") == Phases{"disabled"});
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(f.log.size() == 2);
	f.log.clear();
	f.host.nodeRemoved("porch");
	f.endTurn();
	CHECK(f.log == Log{"config P destroyed", "node porch stopping", "block destroyed", "node porch gone dropped=0"});
	f.stopAll();
	CHECK(f.allGone == 1);
}

TEST_CASE("Every phase a turn passes is told, in order: a restart of a stopped node tells stopping, configuring and "
          "stopped",
          "[node_host][health]") {
	Fixture f;
	addRunning(f, "noise", std::make_shared<OutputConfig>(f.log));
	REQUIRE(replyText(f.host.stop("noise")) == "stop");
	f.settle();
	f.listener.told.clear();
	CHECK(replyText(f.host.restart("noise")) == "restart");
	f.settle();
	CHECK(f.listener.phases("noise") == Phases{"stopping (restarting action)", "configuring (action)", "stopped"});
	CHECK(f.host.health()[0].phase == NodePhase::stopped);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("start on a failed node retries and clears the stop, and stop on a failed node changes only wanted",
          "[node_host][operations]") {
	Fixture f;
	auto bad = std::make_shared<TestConfig>(f.log, "bad");
	bad->fail = true;
	f.add("rec", bad);
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(f.host.health()[0].phase == NodePhase::failed);
	f.listener.told.clear();
	CHECK(replyText(f.host.stop("rec")) == "stop");
	REQUIRE(f.listener.told.size() == 1); // wanted alone changed: one notification
	CHECK(f.listener.told[0].phase == NodePhase::failed);
	CHECK(f.listener.told[0].wanted == Wanted::stopped);
	bad->fail = false;
	CHECK(replyText(f.host.start("rec")) == "retry");
	f.settle();
	CHECK(f.listener.phases("rec") == Phases{"failed", "configuring (retry)", "configured", "starting", "running"});
	CHECK(f.host.health()[0].wanted == Wanted::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("lost(detail) is start-failed before the node rested and lost after", "[node_host][health]") {
	Fixture f;
	auto config = std::make_shared<WorkerConfig>(f.log);
	f.add("net", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(f.host.health()[0].state == NodeState::running);
	config->events->lost("the library died");
	f.settle();
	REQUIRE(f.host.health()[0].reason.has_value());
	CHECK(f.host.health()[0].reason->code == FailureReason::Code::lost);
	CHECK(std::ranges::count(f.log, std::string("node net failed lost: the library died")) == 1);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A node removed by an edit refuses start, stop and restart unknown-node, and during stopAll every operation "
          "is stopping",
          "[node_host][operations]") {
	Fixture f;
	addRunning(f, "noise", std::make_shared<OutputConfig>(f.log));
	addRunning(f, "rec", std::make_shared<TestConfig>(f.log));
	f.host.nodeRemoved("noise"); // still stopping: its fade is posted
	CHECK(replyText(f.host.start("noise")) == "unknown-node");
	CHECK(replyText(f.host.stop("noise")) == "unknown-node");
	CHECK(replyText(f.host.restart("noise")) == "unknown-node");
	CHECK(replyText(f.host.stop("nobody")) == "unknown-node");
	f.stopAll();
	CHECK(replyText(f.host.stop("rec")) == "stopping");
	CHECK(replyText(f.host.start("rec")) == "stopping");
	CHECK(replyText(f.host.restart("rec")) == "stopping");
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("waitingFor reaches health only after 2 s in the phase, then changes at most once a second",
          "[node_host][health]") {
	Fixture f;
	auto config = std::make_shared<TestConfig>(f.log);
	config->cards = {motuOut, motuIn};
	f.add("desk", config);
	f.blocks.events.at(0)->ready();
	f.endTurn(); // both cards made, neither ready: configuring
	REQUIRE(f.host.health()[0].phase == NodePhase::configuring);
	CHECK(f.host.health()[0].waitingFor.empty());
	f.listener.told.clear();

	f.timers.advance(std::chrono::milliseconds(1'999));
	CHECK(f.listener.told.empty());
	f.timers.advance(std::chrono::milliseconds(1));
	REQUIRE(f.listener.told.size() == 1);
	CHECK(f.listener.told[0].waitingFor == std::vector<WaitingFor>{{WaitingFor::Kind::companion, "desk.playback"},
	                                                               {WaitingFor::Kind::companion, "desk.capture"}});

	// A change within the second waits for it; then the newest list is told.
	f.cards.events[0]->ready();
	f.settle();
	CHECK(f.listener.told.size() == 1);
	f.timers.advance(std::chrono::milliseconds(1'000));
	REQUIRE(f.listener.told.size() == 2);
	CHECK(f.listener.told[1].waitingFor == std::vector<WaitingFor>{{WaitingFor::Kind::companion, "desk.capture"}});

	// The phase ends: the list goes with it.
	f.cards.events[1]->ready();
	f.settle();
	CHECK(f.host.health()[0].phase == NodePhase::running);
	CHECK(f.host.health()[0].waitingFor.empty());
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A name added back says it waits for the older node after 2 s", "[node_host][health]") {
	Fixture f;
	addRunning(f, "rec", std::make_shared<TestConfig>(f.log, "old"));
	f.blocks.hold = true;
	f.host.nodeRemoved("rec");
	f.add("rec", std::make_shared<TestConfig>(f.log, "new"));
	REQUIRE(f.host.health().back().phase == NodePhase::added);
	f.timers.advance(waitingForDelay);
	CHECK(f.host.health().back().waitingFor == std::vector<WaitingFor>{{WaitingFor::Kind::olderNode, "rec"}});
	f.blocks.hold = false;
	while (!f.blocks.held.empty()) {
		f.blocks.complete(0);
		f.settle();
	}
	f.settle();
	CHECK(f.host.health().back().waitingFor.empty());
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

/// A reshape's change (docs/architecture.md#reshapes): `next`'s ports, widened from the test ports.
NodeChange reshapeTo(const TestConfig& next, bool inPlace = false) {
	return NodeChange{.outcome = NodeOutcome::reshape,
	                  .keys = {"playback"},
	                  .oldPorts = testPorts(),
	                  .ports = next.ports(),
	                  .inPlace = inPlace};
}

TEST_CASE("A change of ports restarts the node behind its one block, reshaped between the two configurations, and "
          "keeps its stop",
          "[node_host][reshape]") {
	Fixture f;
	addRunning(f, "desk", std::make_shared<TestConfig>(f.log, "two"));
	REQUIRE(replyText(f.host.stop("desk")) == "stop");
	f.settle();
	f.log.clear();
	f.listener.told.clear();

	auto four = std::make_shared<TestConfig>(f.log, "four");
	four->widen();
	f.host.nodeChanged(NodeSpec{"desk", "test", {{"playback", 4}}}, four, reshapeTo(*four));
	f.settle();
	CHECK(f.listener.phases("desk") == Phases{"stopping (restarting reshape)", "configuring (reshape)", "stopped"});
	CHECK(f.blocks.made.size() == 1); // the block is kept
	CHECK(std::ranges::count(f.log, std::string("block destroyed")) == 0);
	// Reshaped once, after the old configuration went and before the new one's configure.
	REQUIRE(std::ranges::count(f.log, std::string("reshape 6")) == 1);
	CHECK(indexOf(f.log, "config two destroyed") < indexOf(f.log, "reshape 6"));
	CHECK(indexOf(f.log, "reshape 6") < indexOf(f.log, "configure 48000 four"));
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].wanted == Wanted::stopped);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A change of ports to a disabled node reshapes its block alone, and its enable configures the ports the "
          "block has",
          "[node_host][reshape]") {
	Fixture f;
	addRunning(f, "desk", std::make_shared<TestConfig>(f.log));
	f.host.nodeChanged(NodeSpec{"desk", "test", {}, true}, std::make_shared<TestConfig>(f.log),
	                   NodeChange{NodeOutcome::disable, {}});
	f.settle();
	REQUIRE(f.host.health()[0].phase == NodePhase::disabled);
	f.log.clear();
	auto four = std::make_shared<TestConfig>(f.log);
	four->widen();
	NodeChange stored = reshapeTo(*four);
	stored.outcome = NodeOutcome::stored;
	f.host.nodeChanged(NodeSpec{"desk", "test", {{"playback", 4}}, true}, four, stored);
	f.settle();
	CHECK(f.log == Log{"reshape 6"}); // nothing else: no hook, no configuration
	CHECK(f.host.health()[0].phase == NodePhase::disabled);
	f.host.nodeChanged(NodeSpec{"desk", "test", {{"playback", 4}}}, four, NodeChange{NodeOutcome::enable, {}});
	f.settle();
	CHECK(std::ranges::count(f.log, std::string("reshape 6")) == 1); // the block has them already
	CHECK(f.host.health()[0].phase == NodePhase::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

/// What NodeHost tells of each name's span of counts (docs/engine.md#reporting-the-counters), in order.
struct CountsSpans final : NodeCountsListener {
	std::vector<std::string> told;
	void countsBegan(const NodeName& node, std::uint64_t span) override {
		told.push_back(std::format("began {} {}", node, span));
	}
	void countsEnded(const NodeName& node, std::uint64_t span, const NodeCounts& total) override {
		told.push_back(std::format("ended {} {} {},{},{},{}", node, span, total.missedCycles, total.overruns,
		                           total.repositions, total.driverChanges));
	}
};

// docs/engine.md#counters: a node's counters run from its add, its block's kept when the block goes; a change of ports
// keeps the block (a reshape), so they go on; a replace by another type is a new node, from zero.
TEST_CASE("A node's counters are its block's, kept when the block goes and across a change of ports",
          "[node_host][reshape][counters]") {
	Fixture f;
	CountsSpans spans;
	f.host.subscribeCounts(spans);
	CHECK_FALSE(f.host.counts("desk"));
	addRunning(f, "desk", std::make_shared<TestConfig>(f.log, "two"));
	CHECK(f.host.counts("desk") == NodeCounts{});
	TestBlock* block = f.blocks.made.at(0);
	block->counted = NodeCounts{.missedCycles = 1, .overruns = 2, .repositions = 3, .driverChanges = 4};
	CHECK(f.host.counts("desk") == block->counted);

	auto four = std::make_shared<TestConfig>(f.log, "four");
	four->widen();
	f.host.nodeChanged(NodeSpec{"desk", "test", {{"playback", 4}}}, four, reshapeTo(*four));
	f.settle();
	REQUIRE(f.blocks.made.size() == 1);
	block->counted.overruns = 5;
	CHECK(f.host.counts("desk") == NodeCounts{1, 5, 3, 4});
	CHECK(f.host.spanCounts(1) == NodeCounts{1, 5, 3, 4});

	// Removed: still its counts while it stops, its block's kept past the block; none once it is gone, when its span
	// ends with them.
	f.host.nodeRemoved("desk");
	CHECK(f.host.counts("desk") == NodeCounts{1, 5, 3, 4});
	f.settle();
	CHECK_FALSE(f.host.counts("desk"));
	CHECK_FALSE(f.host.spanCounts(1));
	CHECK(spans.told == std::vector<std::string>{"began desk 1", "ended desk 1 1,5,3,4"});
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A replace by another type starts the name's counters from zero", "[node_host][replace][counters]") {
	Fixture f;
	CountsSpans spans;
	f.host.subscribeCounts(spans);
	addRunning(f, "x", std::make_shared<TestConfig>(f.log, "old"));
	f.blocks.made.at(0)->counted = NodeCounts{.missedCycles = 7};
	const NodeChange type{NodeOutcome::restart, {}};
	f.host.nodeReplacing("x", type);
	f.host.nodeReplaced(NodeSpec{"x", "other", {}}, std::make_shared<TestConfig>(f.log, "new"), type);
	CHECK(f.host.counts("x") == NodeCounts{}); // the newer node's, though the older still closes
	f.settle();
	f.blocks.events.back()->ready();
	f.settle();
	CHECK(f.host.counts("x") == NodeCounts{});
	f.blocks.made.back()->counted = NodeCounts{.overruns = 2};
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
	// A span each, the superseded older node's ended with its final counts as it went.
	CHECK(spans.told == std::vector<std::string>{"began x 1", "began x 2", "ended x 1 7,0,0,0", "ended x 2 0,2,0,0"});
}

TEST_CASE("A hand edit that keeps a node keeps its stop, and one that renames it drops it", "[node_host][replace]") {
	Fixture f;
	addRunning(f, "a", std::make_shared<TestConfig>(f.log, "a"));
	REQUIRE(replyText(f.host.stop("a")) == "stop");
	f.settle();
	change(f, "a", std::make_shared<TestConfig>(f.log, "a2"), NodeOutcome::restart, false);
	f.settle();
	CHECK(f.host.health()[0].phase == NodePhase::stopped);
	f.host.nodeRemoved("a");
	f.add("b", std::make_shared<TestConfig>(f.log, "b"));
	f.blocks.events.back()->ready();
	f.settle();
	CHECK(f.host.health().back().name == "b");
	CHECK(f.host.health().back().phase == NodePhase::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A replace of another type sends the older node's health to standard output alone", "[node_host][replace]") {
	struct WireListener final : NodeHealthListener {
		Log& log;
		explicit WireListener(Log& l) : log(l) {}
		void nodeChanged(const NodeHealth& health) override {
			log.push_back("wire " + health.name + " " + std::string(phaseName(health.phase)));
		}
		void nodeGone(const NodeName& node, std::uint64_t) override { log.push_back("wire " + node + " gone"); }
		bool hearsSuperseded() const noexcept override { return false; }
	};
	Fixture f;
	WireListener wire{f.log};
	f.host.subscribe(wire);
	addRunning(f, "x", std::make_shared<TestConfig>(f.log, "old"));
	f.log.clear();
	const NodeChange type{NodeOutcome::restart, {}};
	f.host.nodeReplacing("x", type);
	f.host.nodeReplaced(NodeSpec{"x", "other", {}}, std::make_shared<TestConfig>(f.log, "new"), type);
	f.settle();
	f.blocks.events.back()->ready();
	f.settle();
	// Standard output hears the older node stopping and gone; the wire hears only the newer node.
	CHECK(indexOf(f.log, "node x stopping") < indexOf(f.log, "node x gone dropped=0"));
	CHECK(indexOf(f.log, "wire x stopping") == static_cast<std::ptrdiff_t>(f.log.size()));
	CHECK(indexOf(f.log, "wire x gone") == static_cast<std::ptrdiff_t>(f.log.size()));
	CHECK(indexOf(f.log, "wire x added") < indexOf(f.log, "wire x running"));
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A change of ports keeps the frames its sinks dropped for the node's removal", "[node_host][reshape]") {
	Fixture f;
	auto two = std::make_shared<TestConfig>(f.log, "two");
	two->withSinks(1);
	addRunning(f, "desk", two);
	auto four = std::make_shared<TestConfig>(f.log, "four");
	four->widen();
	f.host.nodeChanged(NodeSpec{"desk", "test", {{"playback", 4}}}, four, reshapeTo(*four));
	f.settle();
	f.finishSink(5); // the old configuration's sink closes, having dropped 5 frames
	f.settle();
	REQUIRE(f.host.health().back().phase == NodePhase::running);
	f.log.clear();
	f.stopAll();
	f.settle();
	CHECK(f.log.back() == "all gone");
	CHECK(std::ranges::count(f.log, std::string("node desk gone dropped=5")) == 1);
}

// The type's class, configure and its contexts, and the hooks (docs/writing-a-node-type.md): an
// instance a config makes (NodeConfig::make), the rules a type breaks failing its node start-failed,
// start() and stop() paired (docs/writing-a-node-type.md#the-class; tested here with a probe), and every hook timed
// (ear.hook-slow).

namespace {

/// Log entries NodeHost writes (subscribeLog).
struct TestLog final : LogSink {
	std::vector<LogEntry> entries;
	void log(const LogEntry& entry) override { entries.push_back(entry); }
};

/// An instance whose hooks log themselves and do what the test says: what NodeHost drives for the new SPI.
struct ProbeInstance final : ErasedInstance {
	Log& log;
	std::function<Configured(CreateContext&)> onConfigure;
	std::function<void()> onStart;
	std::function<void()> onStop;
	CreateContext** kept;
	ProbeInstance(Log& l, std::function<Configured(CreateContext&)> c, std::function<void()> s, std::function<void()> t,
	              CreateContext** k)
		: log(l), onConfigure(std::move(c)), onStart(std::move(s)), onStop(std::move(t)), kept(k) {}
	~ProbeInstance() override { log.push_back("instance destroyed"); }
	Configured configure(CreateContext& cx) override {
		log.push_back("configure");
		*kept = &cx;
		if (onConfigure) return onConfigure(cx);
		return Erased::applied(std::make_unique<TestAudioCode>(log));
	}
	void start() override {
		log.push_back("start()");
		if (onStart) onStart();
	}
	void stop() override {
		log.push_back("stop()");
		if (onStop) onStop();
	}
};

/// A config of the new SPI: it makes a ProbeInstance per configuration and has no start.
struct ProbeConfig final : NodeConfig {
	Log& log;
	Ports ports_ = testPorts();
	std::function<Configured(CreateContext&)> onConfigure;
	std::function<void()> onStart;
	std::function<void()> onStop;
	mutable CreateContext* kept = nullptr; // the context configure was handed, kept to misuse it later
	mutable NodeContext* node = nullptr;   // the latest instance's
	explicit ProbeConfig(Log& l) : log(l) {}
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext& context) const override {
		node = &context;
		return std::make_unique<ProbeInstance>(log, onConfigure, onStart, onStop, &kept);
	}
};

std::size_t countOf(const Log& log, const std::string& line) {
	return static_cast<std::size_t>(std::ranges::count(log, line));
}

} // namespace

TEST_CASE("A config of the new SPI makes an instance per configuration: configure, start() once driven, stop() before "
          "each silence after a start() that returned",
          "[node_host][class]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	addRunning(f, "probe", config);
	CHECK(countOf(f.log, "configure") == 1);
	CHECK(countOf(f.log, "start()") == 1);
	CHECK(countOf(f.log, "stop()") == 0);
	CHECK(indexOf(f.log, "start()") > indexOf(f.log, "drive code"));

	// A stop: stop() before its fade, and the instance kept; a start: start() again, once driven.
	f.log.clear();
	REQUIRE(f.host.stop("probe"));
	f.settle();
	CHECK(f.log.at(0) == "stop()");
	CHECK(indexOf(f.log, "stop()") < indexOf(f.log, "fade"));
	CHECK(countOf(f.log, "instance destroyed") == 0);
	REQUIRE(f.host.start("probe"));
	f.settle();
	CHECK(countOf(f.log, "start()") == 1);

	// A restart: stop(), the teardown (the code freed before the instance), a new instance configured and started.
	f.log.clear();
	REQUIRE(f.host.restart("probe"));
	f.settle();
	CHECK(f.log.at(0) == "stop()");
	CHECK(indexOf(f.log, "release") < indexOf(f.log, "instance destroyed"));
	CHECK(indexOf(f.log, "instance destroyed") < indexOf(f.log, "configure"));
	CHECK(countOf(f.log, "start()") == 1);

	// A stop of a stopped node calls no stop(); a removal of a running one calls it once.
	REQUIRE(f.host.stop("probe"));
	f.settle();
	f.log.clear();
	REQUIRE(f.host.stop("probe"));
	f.settle();
	CHECK(countOf(f.log, "stop()") == 0);
	REQUIRE(f.host.start("probe"));
	f.settle();
	f.log.clear();
	f.host.nodeRemoved("probe");
	f.settle();
	CHECK(countOf(f.log, "stop()") == 1);
	CHECK(countOf(f.log, "instance destroyed") == 1);
	f.stopAll();
	CHECK(f.allGone == 1);
}

TEST_CASE("stop() pairs only with a start() that returned: a failure stops a started node once, and a start() that "
          "threw gets none",
          "[node_host][class]") {
	SECTION("a card lost while running") {
		Fixture f;
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onConfigure = [&](CreateContext& cx) {
			cx.attachEngine("pb", motuOut.shape);
			return Erased::applied(std::make_unique<TestAudioCode>(f.log));
		};
		addRunning(f, "probe", config);
		f.log.clear();
		f.cards.events.at(0)->lost("unplugged");
		f.settle();
		CHECK(countOf(f.log, "stop()") == 1);
		CHECK(failureOf(f, "probe") == "engine-refused: unplugged");
		f.stopAll();
		f.settle();
		CHECK(countOf(f.log, "stop()") == 1); // nothing more to pair
	}
	SECTION("a start() that threw: start-failed, not lost (it never reached running), and no stop()") {
		Fixture f;
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onStart = [] { throw std::runtime_error("no device"); };
		f.add("probe", config);
		f.blocks.events.at(0)->ready();
		f.settle();
		CHECK(failureOf(f, "probe") == "start-failed: start threw: no device");
		CHECK(countOf(f.log, "stop()") == 0);
		CHECK(countOf(f.log, "node probe running") == 0); // the running its batch would have told was never told
		CHECK(countOf(f.log, "instance destroyed") == 1); // torn down at once
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
}

TEST_CASE("A stop() that throws during a stop is a fault held until the node rests, and during a teardown a log "
          "record and the teardown goes on",
          "[node_host][class]") {
	SECTION("during a stop") {
		Fixture f;
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onStop = [] { throw std::runtime_error("stuck"); };
		addRunning(f, "probe", config);
		REQUIRE(f.host.stop("probe"));
		f.settle();
		CHECK(failureOf(f, "probe") == "lost: stop threw: stuck"); // it had rested: lost (4.2's code by fact)
		f.stopAll();
		f.settle();
	}
	SECTION("during a removal") {
		Fixture f;
		TestLog logs;
		f.host.subscribeLog(logs);
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onStop = [] { throw std::runtime_error("stuck"); };
		addRunning(f, "probe", config);
		f.host.nodeRemoved("probe");
		f.settle();
		CHECK(countOf(f.log, "node probe gone dropped=0") == 1);
		REQUIRE(logs.entries.size() == 1);
		CHECK(logs.entries[0].level == LogLevel::error);
		CHECK(logs.entries[0].source == "ear");
		CHECK(logs.entries[0].text == "stop() threw: stuck");
		CHECK(logs.entries[0].node == NodeName("probe"));
		f.stopAll();
	}
}

TEST_CASE("A hook past 20 ms on the main loop is ear.hook-slow, naming the hook, once per node and hook",
          "[node_host][class]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = [&](CreateContext& cx) {
		f.timers.advance(std::chrono::milliseconds(31)); // the hook takes 31 ms of the main loop's clock
		return Erased::applied(std::make_unique<TestAudioCode>(f.log));
	};
	config->onStart = [&] { f.timers.advance(std::chrono::milliseconds(20)); }; // at the bound: not slow
	addRunning(f, "rec", config);
	CHECK(countOf(f.log, "diagnostic rec ear.hook-slow ms=31") == 1);
	CHECK(f.diagnostics.details == std::vector<std::string>{"configure ran 31 ms"});

	// Slow again after a restart: said once for the node's life.
	REQUIRE(f.host.restart("rec"));
	f.settle();
	CHECK(f.diagnostics.details.size() == 1);

	// Another hook is its own.
	config->onStop = [&] { f.timers.advance(std::chrono::milliseconds(25)); };
	REQUIRE(f.host.restart("rec")); // the instance it stops was made with no onStop; the next one has it
	f.settle();
	REQUIRE(f.host.stop("rec"));
	f.settle();
	CHECK(countOf(f.log, "diagnostic rec ear.hook-slow ms=25") == 1);
	CHECK(f.diagnostics.details.back() == "stop ran 25 ms");
	// Kept per code and subject across the restarts (docs/output-records.md#diagnostic): two subjects, two
	// entries, each an observation seen once.
	const std::vector<NodeDiagnostic> kept = f.host.diagnosticsOf("rec");
	REQUIRE(kept.size() == 2);
	CHECK(kept[0].code == "ear.hook-slow");
	CHECK(kept[0].subject == "configure");
	CHECK(kept[1].subject == "stop");
	CHECK_FALSE(kept[0].condition);
	CHECK_FALSE(kept[1].active);
	CHECK(kept[0].count == 1);
	CHECK(kept[1].count == 1);
	CHECK(kept[1] == f.diagnostics.said.back());
	f.stopAll();
	f.settle();
}

TEST_CASE("Every rule a type breaks at a call or at configure's return fails its node start-failed with the rule's "
          "text, never thrown out of NodeHost",
          "[node_host][class]") {
	using Configure = std::function<Configured(CreateContext&)>;
	Log codes; // the codes' own log, apart from f.log's order
	const std::vector<std::pair<Configure, std::string>> cases{
		{[](CreateContext&) { return Configured::failed("cannot open /nope"); }, "start-failed: cannot open /nope"},
		{[](CreateContext&) -> Configured { throw std::runtime_error("bad state"); },
	     "start-failed: configure threw: bad state"},
		{[](CreateContext&) -> Configured { throw 7; },
	     "start-failed: configure threw: an exception that is no "
	     "std::exception"},
		{[&](CreateContext& cx) {
			 cx.attachEngine("record", motuIn.shape);
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: a sound card joins an inside bank, not \"record\""},
		{[&](CreateContext& cx) {
			 cx.sink("pb", SinkShape{.frames = 64}, std::make_unique<TestSinkConsumer>(codes));
			 cx.attachEngine("pb", motuOut.shape);
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: a second companion on bank pb"},
		{[&](CreateContext& cx) {
			 cx.attachEngine("pb", motuOut.shape);
			 cx.sink("pb", SinkShape{.frames = 64}, std::make_unique<TestSinkConsumer>(codes));
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: a second companion on bank pb"},
		{[&](CreateContext& cx) {
			 cx.declareLatency("record", "pb", Latency{1, 1});
			 cx.declareLatency("record", "pb", Latency{2, 2});
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: latency declared twice for the path record to pb"},
		{[&](CreateContext& cx) {
			 cx.declareLatency("cap", "pb", Latency{2, 2});
			 return Erased::applied(NodeCode::passThrough({{"record", "pb"}}));
		 },
	     "start-failed: configure declared latency on cap to pb, a path its pass-through does not copy"},
		{[&](CreateContext& cx) {
			 cx.declareLatency("pb", "record", Latency{1, 1});
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: declareLatency names a pair: an input bank, then an output bank"},
		{[](CreateContext& cx) { return Erased::applied(NodeCode::passThrough({{"record", "pb"}, {"record", "pb"}})); },
	     "start-failed: configure gave a pass-through: "},
	};
	for (std::size_t which = 0; which < cases.size(); ++which) {
		INFO("case " << which);
		Fixture f;
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onConfigure = cases[which].first;
		f.add("probe", config);
		CHECK(failureOf(f, "probe").starts_with(cases[which].second));
		CHECK(countOf(f.log, "instance destroyed") == 1); // its configuration torn down at once, the block kept
		f.blocks.events.at(0)->ready();
		f.settle();
		CHECK(f.blocks.driven.at(0) == nullptr);
		CHECK(f.cards.events.empty());
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
}

// Regression (the class of 6c1299b556): a type's own code declares its delay from `record` to `pb`; with no
// pass-through to name the pair, the delay must still lie on that path, so it reaches what `record` tells upstream
// (and a source there tells its clock enough playback latency), not only what `pb` tells.
TEST_CASE("A typed declareLatency is a latency path: carried as a pair with its delay on it, for a code of the type's "
          "own as for a pass-through",
          "[node_host][latency][class]") {
	Log codes;
	const BankPair path{"record", "pb"};
	for (const bool own : {true, false}) {
		INFO((own ? "the type's own code" : "a pass-through of the same pair"));
		Fixture f;
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onConfigure = [&](CreateContext& cx) {
			cx.declareLatency("record", "pb", Latency{3, 5});
			if (own) return Erased::applied(std::make_unique<TestAudioCode>(codes));
			return Erased::applied(NodeCode::passThrough({{"record", "pb"}}));
		};
		f.add("probe", config);
		CHECK(f.blocks.plans.at(0).empty()); // nothing is carried before the drive
		f.blocks.events.at(0)->ready();
		f.settle();
		REQUIRE(f.host.health()[0].state == NodeState::running);
		REQUIRE(f.blocks.plans.at(0).size() == 1); // carried once, with the drive
		const LatencyPlan plan = f.blocks.plans.at(0).back();
		CHECK(plan.pairs == std::vector<BankPair>{path});
		REQUIRE(plan.onPair.size() == 1);
		CHECK(plan.onPair[0].first == path);
		CHECK(plan.onPair[0].second == Delay{{3, 5}});
		CHECK(plan.onBank.empty());
		// What the block works out from it with no peers: the delay in both banks' told latency.
		const LatencyFacts facts = workOut(config->ports(), plan, std::vector<std::optional<Latency>>(3),
		                                   std::vector<std::optional<Latency>>(2));
		CHECK(facts.told == std::vector<Latency>{{3, 5}, {3, 5}, {0, 0}, {3, 5}, {3, 5}});

		// A change of settings: the old configuration's release clears the plan, so the block tells nothing of a
		// configuration that is gone, and the next configuration's plan is carried with its own drive.
		auto next = std::make_shared<ProbeConfig>(f.log);
		next->onConfigure = config->onConfigure;
		f.update("probe", next);
		f.settle();
		REQUIRE(f.blocks.plans.at(0).size() == 3);
		const LatencyPlan& cleared = f.blocks.plans.at(0).at(1);
		CHECK(cleared.pairs.empty());
		CHECK(cleared.onPair.empty());
		CHECK(cleared.onBank.empty());
		CHECK(cleared.beyond.empty());
		CHECK(f.blocks.plans.at(0).at(2).pairs == std::vector<BankPair>{path});
		CHECK(f.blocks.plans.at(0).at(2).onPair.size() == 1);
		f.stopAll();
		f.settle();
	}
}

// A mixer: two inputs into one output, each path declared with its own delay. A typed declaration is keyed by its
// path, so both are carried, each both ways: in what pb tells and in what its own input tells.
TEST_CASE("A code with two inputs into one output declares each path's delay, each carried both ways",
          "[node_host][latency][class]") {
	Log codes;
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = [&](CreateContext& cx) {
		cx.declareLatency("record", "pb", Latency{3, 5});
		cx.declareLatency("cap", "pb", Latency{7, 7});
		return Erased::applied(std::make_unique<TestAudioCode>(codes));
	};
	f.add("probe", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(f.host.health()[0].state == NodeState::running);
	REQUIRE_FALSE(f.blocks.plans.at(0).empty());
	const LatencyPlan& plan = f.blocks.plans.at(0).back();
	const BankPair fromRecord{"record", "pb"}, fromCap{"cap", "pb"};
	CHECK(plan.pairs == std::vector<BankPair>{fromRecord, fromCap});
	REQUIRE(plan.onPair.size() == 2);
	CHECK(plan.onPair[0] == std::pair<BankPair, Delay>{fromRecord, Delay{{3, 5}}});
	CHECK(plan.onPair[1] == std::pair<BankPair, Delay>{fromCap, Delay{{7, 7}}});
	CHECK(plan.onBank.empty());
	// With no peers: each input tells its own path's delay; pb tells both paths side by side.
	const LatencyFacts facts =
		workOut(config->ports(), plan, std::vector<std::optional<Latency>>(3), std::vector<std::optional<Latency>>(2));
	CHECK(facts.told == std::vector<Latency>{{3, 5}, {3, 5}, {7, 7}, {3, 7}, {3, 7}});
	f.stopAll();
	f.settle();
}

TEST_CASE("A context kept past its configure is refused at the call: from start() the node fails",
          "[node_host][class]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onStart = [&] { config->kept->declareLatency("record", "pb", Latency{1, 1}); };
	f.add("probe", config);
	REQUIRE(config->kept != nullptr);
	CHECK_THROWS_WITH(config->kept->recording(RecordingRequest{"x.wav"}), "recording outside configure");
	CHECK_THROWS_WITH(config->kept->attachEngine("pb", motuOut.shape), "attach outside configure");
	CHECK_THROWS_WITH(config->kept->attachEngine("cap", fppStream), "attach outside configure");
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(failureOf(f, "probe") == "start-failed: start threw: declareLatency outside configure");
	CHECK(f.cards.events.empty());
	CHECK(f.receivers.events.empty());
	f.stopAll();
	f.settle();
}

TEST_CASE("One companion per inside bank, whatever the kinds: a card and a sink on one inside output bank, or a source "
          "and a receiver on one inside input bank, in either order, fail the node start-failed",
          "[node_host][class]") {
	using Configure = std::function<Configured(CreateContext&)>;
	Log codes;
	const auto sink = [&](CreateContext& cx) {
		cx.sink("pb", SinkShape{.frames = 64}, std::make_unique<TestSinkConsumer>(codes));
	};
	const auto source = [](CreateContext& cx) { static_cast<void>(cx.source("cap", SourceShape{64}, nullptr)); };
	const auto then = [&](CreateContext& cx) { return Erased::applied(std::make_unique<TestAudioCode>(codes)); };
	const std::vector<std::pair<Configure, std::string>> cases{
		{[&](CreateContext& cx) {
			 cx.attachEngine("pb", motuOut.shape);
			 sink(cx);
			 return then(cx);
		 },
	     "pb"},
		{[&](CreateContext& cx) {
			 sink(cx);
			 cx.attachEngine("pb", motuOut.shape);
			 return then(cx);
		 },
	     "pb"},
		{[&](CreateContext& cx) {
			 source(cx);
			 cx.attachEngine("cap", fppStream);
			 return then(cx);
		 },
	     "cap"},
		{[&](CreateContext& cx) {
			 cx.attachEngine("cap", fppStream);
			 source(cx);
			 return then(cx);
		 },
	     "cap"},
	};
	for (std::size_t which = 0; which < cases.size(); ++which) {
		INFO("case " << which);
		Fixture f;
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onConfigure = cases[which].first;
		f.add("probe", config);
		f.settle();
		CHECK(failureOf(f, "probe") ==
		      "start-failed: configure threw: a second companion on bank " + cases[which].second);
		f.blocks.events.at(0)->ready();
		f.settle();
		CHECK(f.cards.events.empty());
		CHECK(f.receivers.events.empty());
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
}

TEST_CASE("A configure that threw after it asked for a recording opens nothing: its path is never claimed or opened",
          "[node_host][class][recording]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = [&](CreateContext& cx) -> Configured {
		static_cast<void>(cx.recording(RecordingRequest{"take.wav"}));
		throw std::runtime_error("after the recording");
	};
	f.add("rec", config);
	f.settle();
	CHECK(failureOf(f, "rec") == "start-failed: configure threw: after the recording");
	CHECK(countOf(f.log, "io open recording take.wav") == 0);
	CHECK(countOf(f.log, "recording rec take.wav") == 0);
	f.add("other", recordingConfig(f.log, "take.wav")); // the path is free
	f.blocks.events.at(1)->ready();
	f.settle();
	CHECK(f.host.health().back().state == NodeState::running);
	f.stopAll();
	finishEverySink(f);
	CHECK(f.allGone == 1);
}

TEST_CASE("A recording path that is absolute or has a .. component fails its node start-failed, nothing claimed or "
          "opened, whatever the type checked",
          "[node_host][recording]") {
	const std::string why = R"(must be relative to the recordings folder, without "..")";
	for (const std::string path : {"/tmp/take.wav", "../take.wav", "sub/../take.wav", "sub/..", ".."}) {
		INFO(path);
		CHECK(recordingPathRefused(path) == why);
		Fixture f;
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onConfigure = [&](CreateContext& cx) -> Configured {
			static_cast<void>(cx.recording(RecordingRequest{path}));
			return Erased::applied(std::make_unique<TestAudioCode>(f.log));
		};
		f.add("rec", config);
		f.settle();
		CHECK(failureOf(f, "rec") == "start-failed: cannot open " + path + ": " + why);
		CHECK(std::ranges::none_of(f.log, [](const std::string& line) { return line.starts_with("io "); }));
		f.add("other", recordingConfig(f.log, "take.wav")); // "sub/../take.wav" claimed nothing
		f.blocks.events.at(1)->ready();
		f.settle();
		CHECK(f.host.health().back().state == NodeState::running);
		f.stopAll();
		finishEverySink(f);
		CHECK(f.allGone == 1);
	}
	for (const std::string path : {"take.wav", "./take.wav", "sub/take.wav", "..take.wav", "take..wav"}) {
		INFO(path);
		CHECK_FALSE(recordingPathRefused(path));
	}
}

TEST_CASE("One path asked for twice in one configuration is the type's bug, however it is spelled",
          "[node_host][recording]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = [&](CreateContext& cx) -> Configured {
		static_cast<void>(cx.recording(RecordingRequest{"take/1.wav"}));
		static_cast<void>(cx.recording(RecordingRequest{"./take//1.wav"}));
		return Erased::applied(std::make_unique<TestAudioCode>(f.log));
	};
	f.add("rec", config);
	f.settle();
	CHECK(failureOf(f, "rec") == "start-failed: configure threw: recording:take/1.wav claimed twice");
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A broken rule the type catches still fails its node with the rule's text", "[node_host][class]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = [&](CreateContext& cx) {
		try {
			cx.attachEngine("record", motuIn.shape);
		} catch (const std::exception&) {
			// swallowed: the type goes on half-acquired
		}
		return Erased::applied(std::make_unique<TestAudioCode>(f.log));
	};
	f.add("probe", config);
	CHECK(failureOf(f, "probe") == "start-failed: configure threw: a sound card joins an inside bank, not \"record\"");
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(f.blocks.driven.at(0) == nullptr);
	f.stopAll();
	f.settle();
}

TEST_CASE("A context call caught inside start() still fails the node", "[node_host][class]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onStart = [&] {
		try {
			config->kept->declareLatency("record", "pb", Latency{1, 1});
		} catch (const std::logic_error&) {
		}
	};
	f.add("probe", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(failureOf(f, "probe") == "start-failed: start threw: declareLatency outside configure");
	f.stopAll();
	f.settle();
}

TEST_CASE("A failed answer with no detail is refused with the rule's text", "[node_host][class]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = [](CreateContext&) { return Configured::failed(""); };
	f.add("probe", config);
	CHECK(failureOf(f, "probe") == "start-failed: configure answered failed with no detail");
	f.stopAll();
	f.settle();
}

TEST_CASE("A stop() that throws during a disable or a failure is a log record, and the teardown goes on",
          "[node_host][class]") {
	for (const bool disable : {true, false}) {
		INFO((disable ? "disable" : "failure"));
		Fixture f;
		TestLog logs;
		f.host.subscribeLog(logs);
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onStop = [] { throw std::runtime_error("stuck"); };
		config->onConfigure = [&](CreateContext& cx) {
			cx.attachEngine("pb", motuOut.shape);
			return Erased::applied(std::make_unique<TestAudioCode>(f.log));
		};
		addRunning(f, "probe", config);
		if (disable) f.host.nodeChanged(NodeSpec{"probe", "test", {}, true}, config, {NodeOutcome::disable, {}});
		else f.cards.events.at(0)->lost("unplugged");
		f.settle();
		CHECK(f.host.health().at(0).phase == (disable ? NodePhase::disabled : NodePhase::failed));
		if (!disable) CHECK(failureOf(f, "probe") == "engine-refused: unplugged");
		REQUIRE(logs.entries.size() == 1);
		CHECK(logs.entries[0].text == "stop() threw: stuck");
		CHECK(countOf(f.log, "instance destroyed") == 1);
		f.stopAll();
		f.settle();
	}
}

TEST_CASE("A start() that throws on a start after a stop fails the node start-failed, with no stop()",
          "[node_host][class]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	bool failing = false;
	config->onStart = [&] {
		if (failing) throw std::runtime_error("no device");
	};
	addRunning(f, "probe", config);
	REQUIRE(f.host.stop("probe"));
	f.settle();
	f.log.clear();
	failing = true;
	REQUIRE(f.host.start("probe"));
	f.settle();
	CHECK(failureOf(f, "probe") == "start-failed: start threw: no device");
	CHECK(countOf(f.log, "stop()") == 0);
	CHECK(countOf(f.log, "node probe running") == 0);
	f.stopAll();
	f.settle();
}

// ---------------------------------------------------------------------------------------------------------------------
// The sink (docs/engine.md#sinks, docs/writing-a-node-type.md#sinks): made at configure,
// its consumer begun before the node is configured, its tap bound by every drive and by no silence, its bank never
// faded, closed at the teardown (its drops the node's), and every rule about it a failure of the node.

namespace {

/// configure on the probe: a sink on "pb" (two ports, a 1024-frame ring) consumed by a TestSinkConsumer (one that says
/// lost in begin through the handle of the probe's NodeContext when given its config), and a code.
std::function<Configured(CreateContext&)> withSink(Log& log, const ProbeConfig* loseInBegin = nullptr) {
	return [&log, loseInBegin](CreateContext& cx) {
		cx.sink(
			"pb", SinkShape{.frames = 1024},
			std::make_unique<TestSinkConsumer>(log, loseInBegin != nullptr ? &loseInBegin->node->handle() : nullptr));
		return Erased::applied(std::make_unique<TestAudioCode>(log));
	};
}

} // namespace

TEST_CASE("A sink's consumer begins before the node is configured, its bank is never faded, every drive binds its tap "
          "and no silence does, and a stop closes nothing",
          "[node_host][sink]") {
	Fixture f;
	f.sinks.holdBegin = true;
	f.sinks.dropped = 7;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withSink(f.log);
	f.add("rec", config);
	CHECK(indexOf(f.log, "sink rec.pb 2 channels 1024 frames") < indexOf(f.log, "sink rec.pb begin"));
	f.blocks.events.at(0)->ready();
	f.settle();
	// Not begun: the configuration waits (readiness 4'), nothing is driven.
	CHECK(f.blocks.driven.at(0) == nullptr);
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].phase == NodePhase::configuring);
	CHECK(countOf(f.log, "consumer begin") == 0);

	f.sinks.made.at(0)->runBegin();
	f.settle();
	CHECK(indexOf(f.log, "consumer begin") < indexOf(f.log, "drive code"));
	CHECK(f.host.health()[0].state == NodeState::running);
	REQUIRE_FALSE(f.blocks.modes.faded.empty());
	CHECK(f.blocks.modes.faded.back() == std::vector<bool>{false, false}); // pb is the sink's: never faded
	REQUIRE(f.blocks.modes.sinks.back().size() == 1);
	const SinkBinding bound = f.blocks.modes.sinks.back()[0];
	CHECK(bound.tap == &f.sinks.made.at(0)->tap());
	CHECK(bound.firstOutput == 0);
	CHECK(bound.channels == 2);

	// A stop: the silence binds no tap, and the sink is not closed; a start binds the same tap again.
	REQUIRE(f.host.stop("rec"));
	f.settle();
	CHECK(f.blocks.driven.at(0) == nullptr);
	CHECK(f.blocks.modes.sinks.back().empty());
	CHECK(countOf(f.log, "sink rec.pb close") == 0);
	REQUIRE(f.host.start("rec"));
	f.settle();
	REQUIRE(f.blocks.modes.sinks.back().size() == 1);
	CHECK(f.blocks.modes.sinks.back()[0].tap == bound.tap);
	CHECK(f.sinks.made.size() == 1);

	// The teardown closes it (the consumer finished), then frees the code, the sink (its consumer with it) and the
	// instance, in that order; its drops are the node's.
	f.log.clear();
	f.stopAll();
	f.settle();
	CHECK(indexOf(f.log, "sink rec.pb close") < indexOf(f.log, "consumer finish"));
	CHECK(indexOf(f.log, "consumer finish") < indexOf(f.log, "sink rec.pb destroyed"));
	CHECK(indexOf(f.log, "sink rec.pb destroyed") < indexOf(f.log, "consumer destroyed"));
	CHECK(indexOf(f.log, "consumer destroyed") < indexOf(f.log, "instance destroyed"));
	CHECK(countOf(f.log, "node rec gone dropped=7") == 1);
	CHECK(f.allGone == 1);
}

TEST_CASE("A lost said in a sink consumer's begin fails the node start-failed before it is configured, and its close "
          "still finishes the consumer that began",
          "[node_host][sink]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withSink(f.log, config.get());
	f.add("rec", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(failureOf(f, "rec") == "start-failed: cannot open take.wav");
	CHECK(f.blocks.driven.at(0) == nullptr);
	CHECK(countOf(f.log, "drive code") == 0);
	CHECK(indexOf(f.log, "consumer begin") < indexOf(f.log, "sink rec.pb close"));
	CHECK(indexOf(f.log, "sink rec.pb close") < indexOf(f.log, "consumer finish"));
	CHECK(countOf(f.log, "sink rec.pb destroyed") == 1);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A sink given no consumer, on a bank that is no inside output, beside a resource of its name, or with no "
          "thread fails the node start-failed, and a sink never begun is freed without a close",
          "[node_host][sink]") {
	using Configure = std::function<Configured(CreateContext&)>;
	Log codes;
	const auto sink = [](CreateContext& cx, const char* bank, std::unique_ptr<SinkConsumer> consumer) {
		cx.sink(bank, SinkShape{.frames = 1024}, std::move(consumer));
	};
	struct Case {
		Configure configure;
		std::string failure;
		bool throwInMake = false;
	};
	const std::vector<Case> cases{
		{[&](CreateContext& cx) {
			 sink(cx, "pb", nullptr);
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: sink pb given no consumer"},
		{[&](CreateContext& cx) {
			 sink(cx, "record", std::make_unique<TestSinkConsumer>(codes));
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: a sink joins an inside output bank, not \"record\""},
		{[&](CreateContext& cx) {
			 sink(cx, "pb", std::make_unique<TestSinkConsumer>(codes));
			 sink(cx, "pb", std::make_unique<TestSinkConsumer>(codes));
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: a second resource named rec.pb in one configuration"},
		{[&](CreateContext& cx) -> Configured {
			 sink(cx, "pb", std::make_unique<TestSinkConsumer>(codes));
			 throw std::runtime_error("after the sink");
		 },
	     "start-failed: configure threw: after the sink"},
		{[&](CreateContext& cx) {
			 sink(cx, "pb", std::make_unique<TestSinkConsumer>(codes));
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: no thread for rec", true},
		{[&](CreateContext& cx) {
			 try {
				 sink(cx, "pb", std::make_unique<TestSinkConsumer>(codes));
			 } catch (const std::exception&) {
				 // swallowed: the type goes on with no sink
			 }
			 return Erased::applied(std::make_unique<TestAudioCode>(codes));
		 },
	     "start-failed: configure threw: no thread for rec", true},
	};
	for (std::size_t which = 0; which < cases.size(); ++which) {
		INFO("case " << which);
		Fixture f;
		f.sinks.throwInMake = cases[which].throwInMake;
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onConfigure = cases[which].configure;
		f.add("rec", config);
		CHECK(failureOf(f, "rec").starts_with(cases[which].failure));
		CHECK(countOf(f.log, "sink rec.pb begin") == 0);
		CHECK(countOf(f.log, "sink rec.pb close") == 0);
		CHECK(countOf(f.log, "sink rec.pb destroyed") == f.sinks.made.size());
		CHECK(countOf(codes, "consumer begin") == 0);
		f.blocks.events.at(0)->ready();
		f.settle();
		CHECK(f.blocks.driven.at(0) == nullptr);
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
}

// docs/writing-a-node-type.md#configure-and-createof: a host with no adapter of a kind (a test's) refuses it where it is
// asked, as an adapter's refusal is.
TEST_CASE("A kind the host has no adapter for fails the node that asks for it start-failed \"no <kind> in this host\"",
          "[node_host][resources]") {
	Log codes;
	struct Case {
		std::string kind;
		std::function<void(CreateContext&)> ask;
	};
	const std::vector<Case> cases{
		{"sinks",
	     [&](CreateContext& cx) { cx.sink("pb", SinkShape{.frames = 64}, std::make_unique<TestSinkConsumer>(codes)); }},
		{"sources", [](CreateContext& cx) { static_cast<void>(cx.source("cap", SourceShape{.frames = 64}, nullptr)); }},
		{"sound cards", [](CreateContext& cx) { cx.attachEngine("pb", motuOut.shape); }},
		{"RTP receivers", [](CreateContext& cx) { cx.attachEngine("cap", fppStream); }},
	};
	for (const Case& asked : cases) {
		INFO(asked.kind);
		Log log;
		QueueExecutor mainLoop;
		TestBlocks blocks{log, mainLoop};
		FakeTimers timers;
		ResourceRegistry resources{ResourceAdapters{}};
		NodeCatalogue catalogue{{}};
		DesiredGraph graph{catalogue};
		NodeHost host{
			AudioFormat{ear::SampleRate::fixed<44100>(), 256}, blocks, resources, mainLoop, timers, closeDeadline};
		auto config = std::make_shared<ProbeConfig>(log);
		config->onConfigure = [&](CreateContext& cx) {
			asked.ask(cx);
			return Erased::applied(std::make_unique<TestAudioCode>(codes));
		};
		host.nodeAdded(NodeSpec{"n", "test", {}}, config);
		mainLoop.runPosted();
		REQUIRE(host.health().size() == 1);
		CHECK(host.health()[0].state == NodeState::failed);
		REQUIRE(host.health()[0].reason);
		CHECK(host.health()[0].reason->code == FailureReason::Code::startFailed);
		CHECK(host.health()[0].reason->detail == "configure threw: no " + asked.kind + " in this host");
		host.stopAll(graph.close(), [] {});
		mainLoop.settle();
		CHECK(host.health().empty());
	}
}

TEST_CASE("A sink's engine name is one of its configuration's: a sink on bank playback beside a playback card is "
          "refused",
          "[node_host][sink]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->ports_ = Ports{{{Direction::output, "playback", {"1"}, PortBank::Reach::inside},
	                        {Direction::output, "pb", {"1"}, PortBank::Reach::inside}}};
	config->onConfigure = [&](CreateContext& cx) {
		cx.attachEngine("pb", motuOut.shape);
		cx.sink("playback", SinkShape{.frames = 1024}, std::make_unique<TestSinkConsumer>(f.log));
		return Erased::applied(std::make_unique<TestAudioCode>(f.log));
	};
	f.add("rec", config);
	CHECK(failureOf(f, "rec") == "start-failed: configure threw: a second resource named rec.playback in one "
	                             "configuration");
	CHECK(f.sinks.made.empty());
	f.stopAll();
	f.settle();
}

namespace {

/// A class whose sink's consumer reads its instance as it goes: the instance's destructor sets a flag the test owns,
/// and the consumer's destructor says whether the instance was still there (docs/writing-a-node-type.md#sinks).
struct InstanceReadingConfig final : NodeConfig {
	struct Consumer final : SinkConsumer {
		Log& log;
		const bool& instanceGone;
		Consumer(Log& l, const bool& gone) : log(l), instanceGone(gone) {}
		~Consumer() override {
			log.push_back(instanceGone ? "consumer destroyed after its instance"
			                           : "consumer destroyed, instance alive");
		}
		void consume(const Chunk&) override {}
		void finish() override {}
	};
	struct Instance final : ErasedInstance {
		const InstanceReadingConfig& config;
		explicit Instance(const InstanceReadingConfig& c) : config(c) {}
		~Instance() override { config.instanceGone = true; }
		Configured configure(CreateContext& cx) override {
			config.instanceGone = false;
			cx.sink("pb", SinkShape{.frames = 1024}, std::make_unique<Consumer>(config.log, config.instanceGone));
			return Erased::applied(std::make_unique<TestAudioCode>(config.log));
		}
	};
	Log& log;
	Ports ports_ = testPorts();
	mutable bool instanceGone = false;
	explicit InstanceReadingConfig(Log& l) : log(l) {}
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext&) const override { return std::make_unique<Instance>(*this); }
};

} // namespace

TEST_CASE("A node whose only output is a sink's bank is silenced at once, with no fade, at a stop and a teardown",
          "[node_host][sink][fade]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log); // testPorts: its one output bank, pb, is the sink's
	config->onConfigure = withSink(f.log);
	addRunning(f, "rec", config);
	REQUIRE_FALSE(f.blocks.modes.faded.empty());
	CHECK(f.blocks.modes.faded.back() == std::vector<bool>{false, false});
	f.log.clear();

	REQUIRE(f.host.stop("rec"));
	CHECK(f.log == Log{"stop()", "drive nothing", "node rec stopping"}); // the silence at once: no fade round trip
	f.settle();
	REQUIRE(f.host.start("rec"));
	f.settle();
	f.log.clear();
	f.host.nodeRemoved("rec");
	f.settle();
	CHECK(countOf(f.log, "fade") == 0);
	CHECK(f.diagnostics.details.empty()); // no ear.fade-unacknowledged either
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("Step 5 frees a sink's consumer before the instance it may read", "[node_host][sink][teardown]") {
	Fixture f;
	auto config = std::make_shared<InstanceReadingConfig>(f.log);
	addRunning(f, "rec", config);
	f.host.nodeRemoved("rec");
	f.settle();
	CHECK(countOf(f.log, "consumer destroyed, instance alive") == 1);
	CHECK(countOf(f.log, "consumer destroyed after its instance") == 0);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A restart waits for its sink's close before it frees the configuration, then makes a new sink",
          "[node_host][sink]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withSink(f.log);
	addRunning(f, "rec", config);
	f.sinks.made.at(0)->holdClose = true;
	f.log.clear();
	REQUIRE(f.host.restart("rec"));
	f.settle();
	CHECK(countOf(f.log, "sink rec.pb close") == 1);
	CHECK(countOf(f.log, "instance destroyed") == 0); // step 4 waits for every sink
	CHECK(f.sinks.made.size() == 1);
	f.sinks.made.at(0)->runClose();
	f.settle();
	CHECK(indexOf(f.log, "consumer finish") < indexOf(f.log, "instance destroyed"));
	REQUIRE(f.sinks.made.size() == 2);
	CHECK(f.host.health()[0].state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A node waits for its sink's consumer, says so as waitingFor consumer after 2 s, and a sink's frames dropped "
          "reach nodeGone once its held close reports",
          "[node_host][sink]") {
	Fixture f;
	f.sinks.holdBegin = true;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withSink(f.log);
	f.add("rec", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.timers.advance(waitingForDelay);
	f.settle();
	REQUIRE(f.host.health().size() == 1);
	CHECK(f.host.health()[0].phase == NodePhase::configuring);
	CHECK(f.host.health()[0].waitingFor == std::vector<WaitingFor>{{WaitingFor::Kind::consumer}});
	CHECK(waitingKindName(WaitingFor::Kind::consumer) == "consumer");

	f.sinks.made.at(0)->runBegin();
	f.settle();
	CHECK(f.host.health()[0].state == NodeState::running);
	CHECK(f.host.health()[0].waitingFor.empty());

	// The sink refused 5 frames over its life; its close is held: the node is gone only once it reports.
	f.sinks.made.at(0)->dropped = 5;
	f.sinks.made.at(0)->holdClose = true;
	f.stopAll();
	f.settle();
	CHECK(countOf(f.log, "sink rec.pb close") == 1);
	CHECK(f.allGone == 0);
	f.sinks.made.at(0)->runClose();
	f.settle();
	CHECK(countOf(f.log, "node rec gone dropped=5") == 1);
	CHECK(f.allGone == 1);
}

TEST_CASE("A sink whose close never reports is said by ear.close-overdue, counted among what is open, and leaked",
          "[node_host][sink]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withSink(f.log);
	addRunning(f, "rec", config);
	f.sinks.made.at(0)->holdClose = true; // its consumer's finish hangs
	f.log.clear();
	f.stopAll();
	f.settle();
	CHECK(countOf(f.log, "sink rec.pb close") == 1);
	CHECK(f.allGone == 0);
	f.timers.advance(closeDeadline);
	f.settle();
	CHECK(f.allGone == 1);
	CHECK(f.host.leaked() == 1);
	CHECK(countOf(f.log, "diagnostic rec ear.close-overdue") == 1);
	REQUIRE_FALSE(f.diagnostics.details.empty());
	CHECK(f.diagnostics.details.back().find("(1 sinks open)") != std::string::npos);
	CHECK(countOf(f.log, "sink rec.pb destroyed") == 0); // leaked, never freed: its thread may still run
	CHECK(countOf(f.log, "instance destroyed") == 0);
	// The close reports at last: on the leaked configuration's record, never on the node, which is gone.
	f.sinks.made.at(0)->runClose();
	f.settle();
	CHECK(countOf(f.log, "node rec gone dropped=0") == 1);
}

// ---------------------------------------------------------------------------------------------------------------------
// Sources (docs/writing-a-node-type.md#sources): made at configure and ready at once, bound by every drive and by no
// silence, their capacity declared beyond their bank, their ring dropped once a stop's silence completed, closed at the
// teardown's first step and freed after the instance, and every rule about them a failure of the node.

namespace {

/// A source's clock that skips nothing and logs its freeing.
struct LoggedClock final : SourceClock {
	Log& log;
	explicit LoggedClock(Log& l) : log(l) {}
	~LoggedClock() override { log.push_back("source clock freed"); }
	std::uint64_t skipBefore(const SourceTick&, SourceHeld) noexcept override { return 0; }
	bool played(const SourceTick&, const SourcePlayed&) noexcept override { return false; }
};

/// configure on the probe: a source on "cap" (one port, 1000 frames asked) with a clock, and a code; the writer kept in
/// `writer`.
std::function<Configured(CreateContext&)> withSource(Log& log, SourceWriter** writer) {
	return [&log, writer](CreateContext& cx) {
		*writer = &cx.source("cap", SourceShape{.frames = 1000}, std::make_unique<LoggedClock>(log));
		return Erased::applied(std::make_unique<TestAudioCode>(log));
	};
}

} // namespace

TEST_CASE("A source is ready at once, every drive binds it with its capacity beyond its bank, a stop's silence binds "
          "none and drops its ring, and a start binds it again",
          "[node_host][source]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	SourceWriter* writer = nullptr;
	config->onConfigure = withSource(f.log, &writer);
	f.add("rx", config);
	CHECK(countOf(f.log, "source rx.cap 1 channels 1000 frames at 44100") == 1);
	REQUIRE(writer != nullptr);
	REQUIRE(f.sources.made.size() == 1);
	CHECK(writer->capacityFrames() == 1024);
	f.blocks.events.at(0)->ready();
	f.settle();
	// Nothing to wait for: driven and running.
	CHECK(f.host.health()[0].state == NodeState::running);
	REQUIRE_FALSE(f.blocks.modes.sources.empty());
	REQUIRE(f.blocks.modes.sources.back().size() == 1);
	const SourceBinding bound = f.blocks.modes.sources.back()[0];
	CHECK(bound.tap == &f.sources.made.at(0)->tap());
	CHECK(bound.firstInput == 2); // record.left, record.right, then cap.1
	CHECK(bound.channels == 1);
	REQUIRE_FALSE(f.blocks.plans.at(0).empty());
	const LatencyPlan& plan = f.blocks.plans.at(0).back();
	REQUIRE(plan.beyond.size() == 1);
	CHECK(plan.beyond[0].first == "cap");
	CHECK(plan.beyond[0].second == Delay{{0, 1024}});

	// Written, then stopped: the silence binds none, and once it completed the ring is dropped and writes wait.
	const std::vector<float> frames(300, 0.5F);
	REQUIRE(writer->write(frames, 300, std::chrono::milliseconds(0)) == 300);
	f.log.clear();
	REQUIRE(f.host.stop("rx"));
	f.settle();
	CHECK(f.blocks.modes.sources.back().empty());
	CHECK(indexOf(f.log, "source rx.cap stopping") < indexOf(f.log, "stop()")); // its writer idle before stop()
	CHECK(indexOf(f.log, "stop()") < indexOf(f.log, "fade"));
	CHECK(indexOf(f.log, "drive nothing") < indexOf(f.log, "source rx.cap stopped"));
	CHECK(f.sources.made.at(0)->droppedFrames() == 300);
	CHECK(writer->write(frames, 300, std::chrono::milliseconds(0)) == 0);
	CHECK_FALSE(writer->closed());
	REQUIRE(f.host.start("rx"));
	f.settle();
	REQUIRE(f.blocks.modes.sources.back().size() == 1);
	CHECK(f.blocks.modes.sources.back()[0].tap == bound.tap);
	CHECK(f.sources.made.size() == 1);

	// The teardown: the writer closed at its first step, before the type's stop(); the source freed after the
	// instance.
	f.log.clear();
	f.stopAll();
	f.settle();
	CHECK(indexOf(f.log, "source rx.cap close") < indexOf(f.log, "stop()"));
	CHECK(indexOf(f.log, "stop()") < indexOf(f.log, "drive nothing"));
	CHECK(indexOf(f.log, "instance destroyed") < indexOf(f.log, "source rx.cap destroyed"));
	CHECK(countOf(f.log, "source rx.cap destroyed") == 1);
	// The source's clock is freed with it, after the instance, so a reference the type's threads kept never dangles.
	CHECK(indexOf(f.log, "source rx.cap destroyed") < indexOf(f.log, "source clock freed"));
	CHECK(countOf(f.log, "source clock freed") == 1);
	CHECK(f.allGone == 1);
}

TEST_CASE("A restart closes its source, frees it after the instance and makes a new one", "[node_host][source]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	SourceWriter* writer = nullptr;
	config->onConfigure = withSource(f.log, &writer);
	addRunning(f, "rx", config);
	f.log.clear();
	REQUIRE(f.host.restart("rx"));
	f.settle();
	CHECK(indexOf(f.log, "source rx.cap close") < indexOf(f.log, "release"));
	CHECK(indexOf(f.log, "instance destroyed") < indexOf(f.log, "source rx.cap destroyed"));
	CHECK(indexOf(f.log, "source rx.cap destroyed") < indexOf(f.log, "configure"));
	REQUIRE(f.sources.made.size() == 2);
	CHECK(writer == &f.sources.made.at(1)->writer()); // the new configuration's
	CHECK(f.blocks.modes.sources.back().at(0).tap == &f.sources.made.at(1)->tap());
	CHECK(f.host.health()[0].state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A source on a bank that is no inside input, a second companion on its bank, no frames, or no eventfd fails "
          "the node start-failed, and a source made is closed and freed after the instance",
          "[node_host][source]") {
	using Configure = std::function<Configured(CreateContext&)>;
	Log codes;
	const auto source = [](CreateContext& cx, const char* bank, std::uint32_t frames = 1000) -> SourceWriter& {
		return cx.source(bank, SourceShape{.frames = frames}, nullptr);
	};
	struct Case {
		Configure configure;
		std::string failure;
		bool throwInMake = false;
	};
	const auto then = [&](CreateContext& cx) { return Erased::applied(std::make_unique<TestAudioCode>(codes)); };
	const std::vector<Case> cases{
		{[&](CreateContext& cx) {
			 source(cx, "record");
			 return then(cx);
		 },
	     "start-failed: configure threw: a source joins an inside input bank, not \"record\""},
		{[&](CreateContext& cx) {
			 source(cx, "pb");
			 return then(cx);
		 },
	     "start-failed: configure threw: a source joins an inside input bank, not \"pb\""},
		{[&](CreateContext& cx) {
			 source(cx, "cap", 0);
			 return then(cx);
		 },
	     "start-failed: configure threw: a source on bank cap holds no frames"},
		{[&](CreateContext& cx) {
			 source(cx, "cap", maxSourceFrames + 1);
			 return then(cx);
		 },
	     "start-failed: configure threw: a source on bank cap holds more than 16777216 frames"},
		{[&](CreateContext& cx) {
			 source(cx, "cap");
			 source(cx, "cap");
			 return then(cx);
		 },
	     "start-failed: configure threw: a second resource named rx.cap in one configuration"},
		{[&](CreateContext& cx) {
			 cx.attachEngine("cap", fppStream);
			 source(cx, "cap");
			 return then(cx);
		 },
	     "start-failed: configure threw: a second companion on bank cap"},
		{[&](CreateContext& cx) {
			 source(cx, "cap");
			 cx.attachEngine("cap", fppStream);
			 return then(cx);
		 },
	     "start-failed: configure threw: a second companion on bank cap"},
		{[&](CreateContext& cx) -> Configured {
			 source(cx, "cap");
			 throw std::runtime_error("after the source");
		 },
	     "start-failed: configure threw: after the source"},
		{[&](CreateContext& cx) {
			 source(cx, "cap");
			 return then(cx);
		 },
	     "start-failed: configure threw: no eventfd for rx", true},
		{[&](CreateContext& cx) {
			 try {
				 source(cx, "cap");
			 } catch (const std::exception&) {
				 // swallowed: the type goes on with no source
			 }
			 return then(cx);
		 },
	     "start-failed: configure threw: no eventfd for rx", true},
	};
	for (std::size_t which = 0; which < cases.size(); ++which) {
		INFO("case " << which);
		Fixture f;
		f.sources.throwInMake = cases[which].throwInMake;
		auto config = std::make_shared<ProbeConfig>(f.log);
		config->onConfigure = cases[which].configure;
		f.add("rx", config);
		f.settle();
		CHECK(failureOf(f, "rx").starts_with(cases[which].failure));
		CHECK(countOf(f.log, "source rx.cap destroyed") == f.sources.made.size());
		if (!f.sources.made.empty()) {
			CHECK(indexOf(f.log, "source rx.cap close") < indexOf(f.log, "instance destroyed"));
			CHECK(indexOf(f.log, "instance destroyed") < indexOf(f.log, "source rx.cap destroyed"));
		}
		f.blocks.events.at(0)->ready();
		f.settle();
		CHECK(f.blocks.driven.at(0) == nullptr);
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
}

// docs/engine.md#readiness-deadlines: each engine companion and each sink's consumer has its kind's deadline from its
// request, on the main loop's timers; past it the node fails with the kind's text.

TEST_CASE("A card that never starts fails its node engine-refused at 10 s naming the card, and the teardown destroys "
          "every card it made",
          "[node_host][deadline]") {
	Fixture f;
	f.add("desk", withCards(f.log));
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(f.cards.events.size() == 2);
	f.cards.events[0]->ready(); // the playback card runs; the capture card never does
	f.settle();
	f.timers.advance(cardReadinessBound - std::chrono::milliseconds(1));
	f.settle();
	CHECK(f.host.health().at(0).phase == NodePhase::configuring);
	CHECK(failureOf(f, "desk").empty());
	f.log.clear();
	f.timers.advance(std::chrono::milliseconds(1));
	// The miss is said first, subject the card that missed it, then the failure it causes.
	CHECK(f.log == Log{"diagnostic desk ear.readiness-missed ms=10000",
	                   "node desk failed engine-refused: the card never started: Pro24"});
	const auto missed =
		std::ranges::find(f.diagnostics.said, std::string_view("ear.readiness-missed"), &NodeDiagnostic::code);
	REQUIRE(missed != f.diagnostics.said.end());
	CHECK(missed->subject == "desk.capture");
	f.settle();
	CHECK(countOf(f.log, "card desk.playback destroyed") == 1);
	CHECK(countOf(f.log, "card desk.capture destroyed") == 1);
	CHECK(countOf(f.log, "drive code") == 0);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("An RTP receiver that never runs fails its node engine-refused at 5 s naming its UDP port, counted from its "
          "request, and one never made blames the block that was not ready",
          "[node_host][deadline][rtp]") {
	Fixture f;
	f.add("fpp", withReceiver(f.log));
	std::string expected;
	SECTION("its block ready, the receiver made and never ready") {
		f.blocks.events.at(0)->ready();
		f.settle();
		REQUIRE(f.receivers.events.size() == 1);
		expected = "engine-refused: the RTP receiver never ran (UDP port 5004 held?)";
	}
	SECTION("its block never ready, so the receiver is never made") {
		expected = "engine-refused: fpp.rtp was never made: the node's block was not ready within 5 s";
	}
	f.timers.advance(rtpReceiverReadinessBound - std::chrono::milliseconds(1));
	f.settle();
	CHECK(failureOf(f, "fpp").empty());
	f.timers.advance(std::chrono::milliseconds(1));
	f.settle();
	CHECK(failureOf(f, "fpp") == expected);
	CHECK(f.host.health().at(0).state == NodeState::failed);
	CHECK(countOf(f.log, "receiver fpp.rtp destroyed") == f.receivers.events.size());
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("Companions ready before their deadlines cancel them: the node runs and later deadlines fail nothing",
          "[node_host][deadline]") {
	Fixture f;
	auto config = std::make_shared<TestConfig>(f.log);
	config->cards = {motuOut};
	config->receivers = {{"cap", fppStream}};
	f.add("mix", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(f.cards.events.size() == 1);
	REQUIRE(f.receivers.events.size() == 1);
	f.timers.advance(std::chrono::milliseconds(4'000));
	f.receivers.events[0]->ready();
	f.timers.advance(std::chrono::milliseconds(5'000));
	f.cards.events[0]->ready();
	f.settle();
	CHECK(f.host.health().at(0).state == NodeState::running);
	f.timers.advance(std::chrono::milliseconds(60'000));
	f.settle();
	CHECK(f.host.health().at(0).state == NodeState::running);
	CHECK(failureOf(f, "mix").empty());
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A companion ready in the turn its deadline comes due wins over the deadline", "[node_host][deadline]") {
	Fixture f;
	// Armed before the node's own deadline, so it runs first when the clock reaches them both.
	const auto readyFirst = f.timers.after(rtpReceiverReadinessBound, [&f] { f.receivers.events.at(0)->ready(); });
	f.add("fpp", withReceiver(f.log));
	f.blocks.events.at(0)->ready();
	f.settle();
	f.timers.advance(rtpReceiverReadinessBound);
	f.settle();
	CHECK(failureOf(f, "fpp").empty());
	CHECK(f.host.health().at(0).state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A restart gives the new configuration's companions deadlines of their own, and the old ones fail nothing",
          "[node_host][deadline][rtp]") {
	Fixture f;
	f.add("fpp", withReceiver(f.log));
	f.blocks.events.at(0)->ready();
	f.settle();
	f.timers.advance(std::chrono::milliseconds(4'000));
	REQUIRE(f.host.restart("fpp"));
	f.settle();
	REQUIRE(f.receivers.events.size() == 2); // the old one destroyed, a new one made
	f.timers.advance(std::chrono::milliseconds(2'000));
	f.settle();
	CHECK(failureOf(f, "fpp").empty());
	f.timers.advance(std::chrono::milliseconds(3'000));
	f.settle();
	CHECK(failureOf(f, "fpp") == "engine-refused: the RTP receiver never ran (UDP port 5004 held?)");
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A sink whose consumer has not begun within 5 s fails its node start-failed naming its bank, and the "
          "teardown closes the sink with no finish",
          "[node_host][deadline][sink]") {
	Fixture f;
	f.sinks.holdBegin = true;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withSink(f.log);
	f.add("rec", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.timers.advance(sinkReadinessBound - std::chrono::milliseconds(1));
	f.settle();
	CHECK(failureOf(f, "rec").empty());
	f.log.clear();
	f.timers.advance(std::chrono::milliseconds(1));
	f.settle();
	CHECK(failureOf(f, "rec") == "start-failed: the sink pb's consumer did not begin within 5 s");
	CHECK(countOf(f.log, "sink rec.pb close") == 1);
	CHECK(countOf(f.log, "consumer finish") == 0);
	CHECK(countOf(f.log, "drive code") == 0);
	CHECK(countOf(f.log, "sink rec.pb destroyed") == 1); // freed once closed: its begin never runs
	CHECK(f.host.health().at(0).state == NodeState::failed);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A sink's consumer that began in time cancels its deadline, and a source has none",
          "[node_host][deadline][sink]") {
	Fixture f;
	f.sinks.holdBegin = true;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = [&log = f.log](CreateContext& cx) {
		cx.sink("pb", SinkShape{.frames = 1024}, std::make_unique<TestSinkConsumer>(log));
		static_cast<void>(cx.source("cap", SourceShape{.frames = 64}, nullptr));
		return Erased::applied(std::make_unique<TestAudioCode>(log));
	};
	f.add("rec", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.timers.advance(std::chrono::milliseconds(4'999));
	f.sinks.made.at(0)->runBegin();
	f.settle();
	CHECK(f.host.health().at(0).state == NodeState::running);
	f.timers.advance(std::chrono::milliseconds(60'000));
	f.settle();
	CHECK(f.host.health().at(0).state == NodeState::running);
	CHECK(failureOf(f, "rec").empty());
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("Each kind's readiness bound is the one the design gives, and a source has none", "[node_host][deadline]") {
	CHECK(readinessBound(CompanionKind::cardPlayback) == cardReadinessBound);
	CHECK(readinessBound(CompanionKind::cardCapture) == cardReadinessBound);
	CHECK(readinessBound(CompanionKind::rtpReceiver) == rtpReceiverReadinessBound);
	CHECK(readinessBound(CompanionKind::sink) == sinkReadinessBound);
	CHECK_FALSE(readinessBound(CompanionKind::source).has_value());
	CHECK(cardReadinessBound == std::chrono::milliseconds(10'000));
	CHECK(rtpReceiverReadinessBound == std::chrono::milliseconds(5'000));
	CHECK(sinkReadinessBound == std::chrono::milliseconds(5'000));
	CHECK(companionKindName(CompanionKind::rtpReceiver) == "rtp-receiver");
}

TEST_CASE("A deadline whose timer fires late, after a main-loop stall, lets a ready the stall held back land first",
          "[node_host][deadline]") {
	Fixture f;
	f.add("fpp", withReceiver(f.log));
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(f.receivers.events.size() == 1);
	// The receiver ran during the stall: its ready waits on the main loop, dispatched behind the timer.
	f.mainLoop.post([&f] { f.receivers.events.at(0)->ready(); });
	SECTION("the timer fires late: the judgement waits behind the held ready, which wins") {
		f.timers.advance(rtpReceiverReadinessBound + std::chrono::milliseconds(2'000));
		CHECK(failureOf(f, "fpp").empty());
		f.settle();
		CHECK(failureOf(f, "fpp").empty());
		CHECK(f.host.health().at(0).state == NodeState::running);
	}
	SECTION("the timer fires on time: it judges at once") {
		f.timers.advance(rtpReceiverReadinessBound);
		CHECK(failureOf(f, "fpp") == "engine-refused: the RTP receiver never ran (UDP port 5004 held?)");
		f.settle();
		CHECK(f.host.health().at(0).state == NodeState::failed);
	}
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A late deadline whose companion never became ready still fails the node, once the stall's events landed",
          "[node_host][deadline]") {
	Fixture f;
	f.add("fpp", withReceiver(f.log));
	f.blocks.events.at(0)->ready();
	f.settle();
	f.timers.advance(rtpReceiverReadinessBound + std::chrono::milliseconds(2'000));
	CHECK(failureOf(f, "fpp").empty());
	f.settle();
	CHECK(failureOf(f, "fpp") == "engine-refused: the RTP receiver never ran (UDP port 5004 held?)");
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// ---------------------------------------------------------------------------------------------------------------------
// A type's throw is a fact about its node (docs/writing-a-node-type.md#rules-the-framework-enforces): every call into a
// type's code goes through one catch, on the main loop (callType) or on a consumer's own thread, so the node fails with
// what threw and the rest of the graph runs on; what ear itself throws still leaves NodeHost for the callback boundary.

namespace {

/// A code whose prepare throws while `failing` says so, as one that cannot allocate its buffers.
struct PrepareFails final : AudioCode {
	Log& log;
	const bool& failing;
	PrepareFails(Log& l, const bool& f) : log(l), failing(f) {}
	void prepare(const AudioFormat&) override {
		log.push_back("prepare");
		if (failing) throw std::runtime_error("no buffers");
	}
	void process(std::span<const std::span<const float>>, std::span<const std::span<float>>, std::uint32_t,
	             const ear::GraphCycle&) noexcept override {}
	void release() noexcept override { log.push_back("release"); }
};

/// configure on the probe: a sink on "pb" whose consumer throws in `call`, and a code.
std::function<Configured(CreateContext&)> withThrowingSink(Log& log, std::string call) {
	return [&log, call = std::move(call)](CreateContext& cx) {
		cx.sink("pb", SinkShape{.frames = 1024}, std::make_unique<TestSinkConsumer>(log, nullptr, call));
		return Erased::applied(std::make_unique<TestAudioCode>(log));
	};
}

} // namespace

TEST_CASE("A code whose prepare throws fails its node, is never run, and the rest of the graph runs on",
          "[node_host][type-throw]") {
	Fixture f;
	addRunning(f, "ok", std::make_shared<ProbeConfig>(f.log));
	bool failing = true;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = [&](CreateContext& cx) {
		cx.attachEngine("pb", motuOut.shape); // ready only after the block: the drive comes in prepare's batch
		return Erased::applied(std::make_unique<PrepareFails>(f.log, failing));
	};
	SECTION("its first prepare: start-failed, and the drive of its batch runs no code") {
		f.log.clear();
		f.add("bad", config);
		f.blocks.events.at(1)->ready();
		f.endTurn();
		f.cards.events.at(0)->ready();
		f.settle(); // nothing thrown out of NodeHost
		CHECK(failureOf(f, "bad") == "start-failed: prepare threw: no buffers");
		CHECK_FALSE(MainLoopActivity::takeThrown()); // caught where it was thrown, so no place left for the boundary
		CHECK(countOf(f.log, "prepare") == 1);
		CHECK(countOf(f.log, "drive nothing") >= 1);
		CHECK(countOf(f.log, "drive code") == 0);
		CHECK(countOf(f.log, "start()") == 0);
		CHECK(countOf(f.log, "release") == 0); // never prepared, never released
		CHECK(countOf(f.log, "instance destroyed") == 1);
	}
	SECTION("its prepare after a stop: lost, since it had rested") {
		failing = false;
		addRunning(f, "bad", config);
		failing = true;
		f.log.clear();
		REQUIRE(f.host.stop("bad"));
		f.settle();
		CHECK(failureOf(f, "bad") == "lost: prepare threw: no buffers");
		CHECK(indexOf(f.log, "release") < indexOf(f.log, "prepare"));
		CHECK(countOf(f.log, "release") == 1); // the code whose prepare threw is not released again
		CHECK(countOf(f.log, "instance destroyed") == 1);
	}
	CHECK(failureOf(f, "ok").empty());
	CHECK(f.host.health().at(0).state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A sink's consumer that throws fails its node with what it threw, never its sink's thread, and the rest of "
          "the graph runs on",
          "[node_host][sink][type-throw]") {
	Fixture f;
	addRunning(f, "ok", std::make_shared<ProbeConfig>(f.log));
	TestLog logs;
	f.host.subscribeLog(logs);
	auto config = std::make_shared<ProbeConfig>(f.log);
	SECTION("in begin: start-failed before the node is configured, and nothing more is called") {
		config->onConfigure = withThrowingSink(f.log, "begin");
		f.log.clear();
		f.add("rec", config); // the fake sink's thread begins its consumer at once, inside this call
		f.blocks.events.at(1)->ready();
		f.settle();
		CHECK(failureOf(f, "rec") == "start-failed: the sink pb's consumer threw in begin: no such folder");
		CHECK(countOf(f.log, "drive code") == 0);
		CHECK(countOf(f.log, "sink rec.pb close") == 1);
		CHECK(countOf(f.log, "consumer finish") == 0); // its begin never returned: nothing to finish
		CHECK(logs.entries.empty());
	}
	SECTION("in consume: lost once running, no further chunk handed to it, and finished at the teardown") {
		config->onConfigure = withThrowingSink(f.log, "consume");
		addRunning(f, "rec", config);
		f.log.clear();
		f.sinks.made.at(0)->feed(64);
		f.sinks.made.at(0)->feed(64); // the sink's thread goes on; the consumer is not called again
		f.settle();
		CHECK(failureOf(f, "rec") == "lost: the sink pb's consumer threw in consume: disk full");
		CHECK(countOf(f.log, "consume 64") == 1);
		CHECK(indexOf(f.log, "sink rec.pb close") < indexOf(f.log, "consumer finish"));
		CHECK(countOf(f.log, "consumer finish") == 1);
		CHECK(logs.entries.empty());
	}
	SECTION("in finish, at the teardown: a log record, and the teardown goes on") {
		config->onConfigure = withThrowingSink(f.log, "finish");
		addRunning(f, "rec", config);
		f.host.nodeRemoved("rec");
		f.settle();
		CHECK(countOf(f.log, "node rec gone dropped=0") == 1);
		REQUIRE(logs.entries.size() == 1);
		CHECK(logs.entries[0].level == LogLevel::error);
		CHECK(logs.entries[0].source == "ear");
		CHECK(logs.entries[0].text == "the sink pb's consumer threw in finish: cannot write the header");
		CHECK(logs.entries[0].node == NodeName("rec"));
	}
	CHECK(failureOf(f, "ok").empty());
	CHECK(f.host.health().at(0).state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A type's std::logic_error is a fact about its node, while NodeHost's own still leaves NodeHost for the "
          "callback boundary, marked as NodeHost's",
          "[node_host][type-throw]") {
	Fixture f;
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onStart = [] { throw std::logic_error("bad state"); };
	f.add("probe", config);
	f.blocks.events.at(0)->ready();
	f.settle(); // nothing thrown out of NodeHost
	CHECK(failureOf(f, "probe") == "start-failed: start threw: bad state");
	CHECK_FALSE(MainLoopActivity::takeThrown());
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);

	// A block that throws as NodeHost carries out its own actions (the drive's latency plan) interrupts NodeHost's own
	// update, so it is NodeHost's to answer (docs/architecture.md#faults-by-owner): it leaves, carrying a place, which
	// tells the callback boundary it came out of NodeHost, and ear ends. No stopAll: the fixture goes by destruction.
	Fixture g;
	g.blocks.modes.throwInCarry = true;
	g.add("amp", std::make_shared<ProbeConfig>(g.log));
	CHECK_THROWS_WITH(g.blocks.events.at(0)->ready(), "a plan the block cannot carry");
	CHECK(MainLoopActivity::takeThrown());
	CHECK(g.internalErrors.told.empty()); // the boundary tells it, not NodeHost
}

TEST_CASE("A consumer's throw the machine would drop, during a removal's fade, is a log record",
          "[node_host][sink][type-throw]") {
	Fixture f;
	TestLog logs;
	f.host.subscribeLog(logs);
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withThrowingSink(f.log, "consume");
	addRunning(f, "rec", config);
	f.blocks.hold = true; // the fade's acknowledgement waits for the test
	f.host.nodeRemoved("rec");
	f.settle();
	REQUIRE(f.blocks.held.size() == 1); // fading: the channel still takes facts
	f.sinks.made.at(0)->feed(64);       // the sink's thread hands it the fade's chunk; it throws
	f.settle();
	REQUIRE(logs.entries.size() == 1);
	CHECK(logs.entries[0].text == "the sink pb's consumer threw in consume: disk full");
	CHECK(logs.entries[0].node == NodeName("rec"));
	f.blocks.hold = false;
	while (!f.blocks.held.empty()) {
		f.blocks.complete(0);
		f.settle();
	}
	CHECK(countOf(f.log, "node rec gone dropped=0") == 1);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A consumer's throw from a configuration being torn down for a restart lands nothing on the next one",
          "[node_host][sink][type-throw]") {
	Fixture f;
	TestLog logs;
	f.host.subscribeLog(logs);
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withThrowingSink(f.log, "consume");
	f.sinks.holdClose = true; // every sink drains on its thread until the test says
	addRunning(f, "rec", config);
	REQUIRE(f.host.restart("rec"));
	f.settle();
	REQUIRE(countOf(f.log, "sink rec.pb close") == 1);
	TestSink& old = *f.sinks.made.at(0);
	old.feed(64); // a chunk drained at the close throws
	old.runClose();
	f.settle();
	REQUIRE(f.sinks.made.size() == 2); // the next configuration's sink, made once the old one closed
	CHECK(failureOf(f, "rec").empty());
	CHECK(f.host.health().at(0).state == NodeState::running);
	REQUIRE(logs.entries.size() == 1);
	CHECK(logs.entries[0].text == "the sink pb's consumer threw in consume: disk full");
	f.stopAll();
	f.settle();
	f.sinks.made.at(1)->runClose();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A consumer's throw during a restart's fade is a log record, and the restart completes without a failure",
          "[node_host][sink][type-throw]") {
	Fixture f;
	TestLog logs;
	f.host.subscribeLog(logs);
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withThrowingSink(f.log, "consume");
	addRunning(f, "rec", config);
	f.blocks.hold = true; // the fade's acknowledgement waits for the test
	REQUIRE(f.host.restart("rec"));
	f.settle();
	REQUIRE(f.blocks.held.size() == 1);
	f.sinks.made.at(0)->feed(64); // the fade's chunk: it throws, and the machine drops it (a restart outranks it)
	f.settle();
	REQUIRE(logs.entries.size() == 1);
	CHECK(logs.entries[0].text == "the sink pb's consumer threw in consume: disk full");
	f.blocks.hold = false;
	while (!f.blocks.held.empty()) {
		f.blocks.complete(0);
		f.settle();
	}
	CHECK(failureOf(f, "rec").empty());
	CHECK(f.host.health().at(0).state == NodeState::running); // the next configuration
	CHECK(f.sinks.made.size() == 2);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A second consumer throw during a stop's fade is a log record, and the first, held, fails the node once it "
          "rests",
          "[node_host][sink][type-throw]") {
	Fixture f;
	TestLog logs;
	f.host.subscribeLog(logs);
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withThrowingSink(f.log, "consume");
	config->onStop = [] { throw std::runtime_error("stuck"); }; // the stop's first fault, held
	addRunning(f, "rec", config);
	f.blocks.hold = true;
	REQUIRE(f.host.stop("rec"));
	f.settle();
	REQUIRE(f.blocks.held.size() == 1);
	CHECK(logs.entries.empty());
	f.sinks.made.at(0)->feed(64); // the fade's chunk throws: a second fault of the stop, dropped
	f.settle();
	REQUIRE(logs.entries.size() == 1);
	CHECK(logs.entries[0].text == "the sink pb's consumer threw in consume: disk full");
	f.blocks.hold = false;
	while (!f.blocks.held.empty()) {
		f.blocks.complete(0);
		f.settle();
	}
	CHECK(failureOf(f, "rec") == "lost: stop threw: stuck");
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// docs/architecture.md#faults-by-owner: an adapter's std::logic_error is its bug, not a rule the type broke; its state
// is the node's alone, so the node fails lost, told as ear.internal-error, and the rest of the graph runs on.
TEST_CASE("An adapter's own std::logic_error inside a context call is told as ear's bug and fails only its node lost, "
          "even when the type catches it",
          "[node_host][sink][type-throw]") {
	for (const bool caught : {false, true}) {
		INFO("caught by the type: " << caught);
		Fixture f;
		addRunning(f, "ok", std::make_shared<OutputConfig>(f.log));
		f.sinks.breakRuleInMake = true;
		auto config = std::make_shared<ProbeConfig>(f.log);
		const auto configure = withSink(f.log);
		config->onConfigure = [&, configure](CreateContext& cx) -> Configured {
			if (!caught) return configure(cx);
			try {
				return configure(cx);
			} catch (const std::exception&) {
				return Erased::applied(std::make_unique<TestAudioCode>(f.log)); // swallowed: it goes on with no sink
			}
		};
		f.add("rec", config); // nothing thrown out of NodeHost
		CHECK_FALSE(MainLoopActivity::takeThrown());
		CHECK(f.internalErrors.told ==
		      std::vector<std::string>{
				  "SinkAdapter::make|rec|configure rec|the sink adapter broke its own rule for rec"});
		CHECK(failureOf(f, "rec") ==
		      "lost: internal error in SinkAdapter::make: the sink adapter broke its own rule for "
		      "rec");
		CHECK(f.host.health().at(0).state == NodeState::running);
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
}

TEST_CASE("An adapter's refusal inside a context call is the node's start-failed, not ear's bug",
          "[node_host][sink][type-throw]") {
	Fixture f;
	f.sinks.throwInMake = true; // std::system_error: no thread
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withSink(f.log);
	f.add("rec", config);
	CHECK(failureOf(f, "rec").starts_with("start-failed: configure threw: no thread for rec"));
	CHECK(f.internalErrors.told.empty());
	CHECK_FALSE(MainLoopActivity::takeThrown());
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// docs/architecture.md#faults-by-owner: an adapter whose own callback threw tells its events faulted; the node fails
// lost, a block for good and an engine companion so that a retry makes it afresh.
TEST_CASE("A block or an engine companion told faulted fails its node lost: the block for good, the companion retried",
          "[node_host][type-throw]") {
	SECTION("a block") {
		Fixture f;
		addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
		f.blocks.events.at(0)->faulted("internal error in FilterPortBlock::onStateChanged: bad state");
		f.settle();
		CHECK(failureOf(f, "amp") == "lost: internal error in FilterPortBlock::onStateChanged: bad state");
		CHECK(f.host.health().at(0).blockLost);
		CHECK_FALSE(f.host.start("amp").has_value()); // not-restartable: block-lost
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
	SECTION("an engine companion") {
		Fixture f;
		f.add("desk", withPlayback(f.log));
		f.blocks.events.at(0)->ready();
		f.settle();
		REQUIRE(f.cards.events.size() == 1);
		f.cards.events.at(0)->faulted("internal error in AlsaCardBody::onInfo: bad info");
		f.settle();
		CHECK(failureOf(f, "desk") == "lost: internal error in AlsaCardBody::onInfo: bad info");
		CHECK_FALSE(f.host.health().at(0).blockLost);
		REQUIRE(f.host.start("desk").has_value()); // a retry makes the companion afresh
		f.settle();
		CHECK(f.cards.events.size() == 2);
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
	}
}

namespace {

/// Each companion list NodeHost tells (docs/engine.md#companions-in-a-nodes-list), as a line in the fixture's log:
/// "list <node> [<phase last told>] <companion>[?]..." ('?' not ready), so its order against the health is seen.
struct LoggedLists final : NodeCompanionsListener {
	Log& log;
	const TestListener& health;
	LoggedLists(Log& l, const TestListener& h) : log(l), health(h) {}
	void companionsChanged(const NodeName& node, std::span<const CompanionView> companions) override {
		std::string line = "list " + node;
		for (auto it = health.told.rbegin(); it != health.told.rend(); ++it)
			if (it->name == node) {
				line += " [" + std::string(phaseName(it->phase)) + "]";
				break;
			}
		for (const CompanionView& companion : companions) line += " " + companion.name + (companion.ready ? "" : "?");
		log.push_back(std::move(line));
	}
};

/// What NodeHost tells of a configuration's end, with its ring companions' final counts.
struct EndedCompanions final : NodeCountsListener {
	std::vector<std::string> told;
	void countsBegan(const NodeName&, std::uint64_t) override {}
	void countsEnded(const NodeName&, std::uint64_t, const NodeCounts&) override {}
	void companionsEnded(const NodeName& node, std::uint64_t span, std::span<const CompanionView> finals) override {
		std::string line = std::format("ended {} {}", node, span);
		for (const CompanionView& companion : finals)
			line += std::format(" {}={}", companion.name, companion.dropped.value_or(companion.shortfall.value_or(0)));
		told.push_back(std::move(line));
	}
};

/// configure on the probe: a playback card on "pb", then a source on "cap" with no clock, and a code.
std::function<Configured(CreateContext&)> withCardAndSource(Log& log) {
	return [&log](CreateContext& cx) {
		cx.attachEngine("pb", SoundCardShape{*CardId::parse("Pro24")});
		static_cast<void>(cx.source("cap", SourceShape{.frames = 1000}, nullptr));
		return Erased::applied(std::make_unique<TestAudioCode>(log));
	};
}

/// configure on the probe: a source on "cap", then a sink on "pb", and a code.
std::function<Configured(CreateContext&)> withSourceAndSink(Log& log) {
	return [&log](CreateContext& cx) {
		static_cast<void>(cx.source("cap", SourceShape{.frames = 1000}, nullptr));
		cx.sink("pb", SinkShape{.frames = 1024}, std::make_unique<TestSinkConsumer>(log, nullptr));
		return Erased::applied(std::make_unique<TestAudioCode>(log));
	};
}

std::vector<std::string> listsOf(const Log& log) {
	std::vector<std::string> lists;
	for (const std::string& line : log)
		if (line.starts_with("list ")) lists.push_back(line);
	return lists;
}

} // namespace

TEST_CASE("A node's companion list is told at configure's return in request order, a companion ready before the health "
          "its readiness allows, kept across a stop, and empty after the health that began a teardown",
          "[node_host][companions]") {
	Fixture f;
	LoggedLists lists(f.log, f.listener);
	f.host.subscribeCompanions(lists);
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withCardAndSource(f.log);
	CHECK(f.host.companionsOf("probe").empty());
	f.add("probe", config);
	// At configure's return: the card asked first, not ready; the source ready when made.
	CHECK(listsOf(f.log) == std::vector<std::string>{"list probe [configuring] probe.playback? probe.cap"});
	const std::vector<CompanionView> asked = f.host.companionsOf("probe");
	REQUIRE(asked.size() == 2);
	CHECK(asked[0] ==
	      CompanionView{.name = "probe.playback", .kind = CompanionKind::cardPlayback, .bank = "pb", .ready = false});
	CHECK(asked[1] ==
	      CompanionView{
			  .name = "probe.cap", .kind = CompanionKind::source, .bank = "cap", .ready = true, .shortfall = 0});
	CHECK(f.host.companionsOf("nobody").empty());
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(f.cards.events.size() == 1);
	f.log.clear();

	SECTION("ready: the list showing it precedes every health its readiness allowed") {
		f.cards.events[0]->ready();
		f.settle();
		CHECK(listsOf(f.log) == std::vector<std::string>{"list probe [configuring] probe.playback probe.cap"});
		CHECK(indexOf(f.log, "list probe [configuring] probe.playback probe.cap") <
		      indexOf(f.log, "prepare 44100/256"));
		CHECK(f.host.health().at(0).state == NodeState::running);
		// A stop and a start keep the configuration, so its list: nothing told.
		f.log.clear();
		REQUIRE(f.host.stop("probe"));
		f.settle();
		REQUIRE(f.host.start("probe"));
		f.settle();
		CHECK(listsOf(f.log).empty());
		CHECK(f.host.companionsOf("probe").size() == 2);
		// A restart: empty after its stopping, then the next configuration's.
		f.log.clear();
		REQUIRE(f.host.restart("probe"));
		f.settle();
		CHECK(listsOf(f.log) ==
		      std::vector<std::string>{"list probe [stopping]", "list probe [configuring] probe.playback? probe.cap"});
		CHECK(indexOf(f.log, "node probe stopping") < indexOf(f.log, "list probe [stopping]"));
		CHECK(indexOf(f.log, "list probe [stopping]") < indexOf(f.log, "drive nothing")); // at teardown step 1
	}
	SECTION("its deadline: empty after the failure") {
		f.timers.advance(cardReadinessBound);
		f.settle();
		CHECK(listsOf(f.log) == std::vector<std::string>{"list probe [failed]"});
		CHECK(indexOf(f.log, "node probe failed engine-refused: the card never started: Pro24") <
		      indexOf(f.log, "list probe [failed]"));
		CHECK(f.host.companionsOf("probe").empty());
	}
	f.log.clear();
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
	CHECK(f.host.companionsOf("probe").empty());
}

TEST_CASE("A sink's list entry is ready once its consumer began, and a configuration's end tells its ring companions' "
          "final counts, but NodeHost re-tells no list for a counter alone",
          "[node_host][companions]") {
	Fixture f;
	f.sinks.holdBegin = true;
	LoggedLists lists(f.log, f.listener);
	f.host.subscribeCompanions(lists);
	EndedCompanions ended;
	f.host.subscribeCounts(ended);
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withSourceAndSink(f.log);
	f.add("probe", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(listsOf(f.log) == std::vector<std::string>{"list probe [configuring] probe.cap probe.pb?"});
	f.sinks.made.at(0)->runBegin();
	f.settle();
	CHECK(listsOf(f.log).back() == "list probe [configuring] probe.cap probe.pb");
	CHECK(indexOf(f.log, "list probe [configuring] probe.cap probe.pb") < indexOf(f.log, "drive code"));
	CHECK(f.host.health().at(0).state == NodeState::running);

	// The counters are read whenever the list is: a sink's drops, a source's shortfall.
	f.sinks.made.at(0)->dropped = 4096;
	const std::vector<CompanionView> now = f.host.companionsOf("probe");
	REQUIRE(now.size() == 2);
	CHECK(now[0].shortfall == 0);
	CHECK_FALSE(now[0].dropped);
	CHECK(now[1].dropped == 4096);
	CHECK_FALSE(now[1].shortfall);
	CHECK(f.host.spanCompanions(1) == now);
	CHECK(f.host.spanCompanions(2).empty());
	f.log.clear();
	REQUIRE(f.host.stop("probe"));
	f.settle();
	CHECK(listsOf(f.log).empty()); // a counter alone is CounterWatch's to re-tell

	// A restart: the configuration's end tells its final counts, after its sink closed and before the next one.
	CHECK(ended.told.empty());
	REQUIRE(f.host.restart("probe"));
	f.settle();
	CHECK(ended.told == std::vector<std::string>{"ended probe 1 probe.pb=4096 probe.cap=0"});
	f.sinks.made.at(1)->runBegin();
	f.settle();
	f.stopAll();
	f.settle();
	CHECK(ended.told.size() == 2);
	CHECK(f.allGone == 1);
}

TEST_CASE("Only the node a client holds tells its list: a replaced node's teardown tells nothing, and its newer node "
          "tells its own",
          "[node_host][companions][replace]") {
	Fixture f;
	LoggedLists lists(f.log, f.listener);
	f.host.subscribeCompanions(lists);
	auto config = std::make_shared<ProbeConfig>(f.log);
	config->onConfigure = withCardAndSource(f.log);
	f.add("x", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(listsOf(f.log) == std::vector<std::string>{"list x [configuring] x.playback? x.cap"});
	f.log.clear();
	const NodeChange change{NodeOutcome::restart, {}};
	f.host.nodeReplacing("x", change);
	f.host.nodeReplaced(NodeSpec{"x", "test", {}}, config, change);
	f.settle();
	f.blocks.events.back()->ready();
	f.settle();
	// The older node's empty list is never told; the newer node's is, once configured.
	CHECK(listsOf(f.log) == std::vector<std::string>{"list x [configuring] x.playback? x.cap"});
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// docs/writing-a-node-type.md#loops: a configuration's loops, an item of the readiness list's step `loops`, made by their
// adapter, closed by teardown step 4.

namespace {

/// A state that says where it went.
struct LoggedState {
	Log& log;
	explicit LoggedState(Log& l) : log(l) {}
	~LoggedState() { log.push_back("state destroyed"); }
};

/// An instance with declared loops: its configure does what the test says; its stop() posts the test's goodbye.
struct LoopProbeInstance final : ErasedInstance {
	Log& log;
	NodeContext& node;
	std::vector<LoopDeclaration> declared;
	std::function<Configured(CreateContext&)> onConfigure;
	std::function<void(NodeContext&)> onStop;
	LoopProbeInstance(Log& l, NodeContext& n, std::vector<LoopDeclaration> d,
	                  std::function<Configured(CreateContext&)> c, std::function<void(NodeContext&)> s)
		: log(l), node(n), declared(std::move(d)), onConfigure(std::move(c)), onStop(std::move(s)) {}
	~LoopProbeInstance() override { log.push_back("instance destroyed"); }
	std::span<const LoopDeclaration> loops() const noexcept override { return declared; }
	std::span<const StoreDeclaration> stores() const noexcept override { return kept; }
	Configured configure(CreateContext& cx) override { return onConfigure(cx); }
	void stop() override {
		log.push_back("stop()");
		if (onStop) onStop(node);
	}
	std::vector<StoreDeclaration> kept; // its declared stores
};
struct LoopProbeConfig final : NodeConfig {
	Log& log;
	Ports ports_ = testPorts();
	std::vector<LoopDeclaration> declared;
	std::vector<StoreDeclaration> kept;
	std::function<Configured(CreateContext&)> onConfigure;
	std::function<void(NodeContext&)> onStop;
	LoopProbeConfig(Log& l, std::vector<LoopDeclaration> d, std::vector<StoreDeclaration> s = {})
		: log(l), declared(std::move(d)), kept(std::move(s)) {}
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext& node) const override {
		auto instance = std::make_unique<LoopProbeInstance>(log, node, declared, onConfigure, onStop);
		instance->kept = kept;
		return instance;
	}
};

const LoopDeclaration plainWorker{"worker", LoopKind::dedicated, false};
const LoopDeclaration statefulWorker{"worker", LoopKind::dedicated, true};

} // namespace

TEST_CASE(
	"A companion's readiness deadline starts only once the earlier step, the loops, is ready, and its making waits "
	"for it too",
	"[node_host][loops][deadline]") {
	Fixture f;
	f.loops.autoReady = false;
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{plainWorker});
	config->onConfigure = [&f](CreateContext& cx) {
		cx.attachEngine("cap", fppStream);
		return Erased::applied(std::make_unique<TestAudioCode>(f.log));
	};
	f.add("fpp", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(f.loops.told.size() == 1);
	CHECK(f.receivers.events.empty()); // its step is not asked while the loop is not running
	f.timers.advance(rtpReceiverReadinessBound + std::chrono::milliseconds(1'000));
	f.settle();
	CHECK(failureOf(f, "fpp").empty());
	CHECK(f.host.health().at(0).phase == NodePhase::configuring);

	f.loops.told[0]->ready(); // the loops' step is ready: the receiver's is asked now, and its bound runs from here
	f.settle();
	REQUIRE(f.receivers.events.size() == 1);
	f.timers.advance(rtpReceiverReadinessBound - std::chrono::milliseconds(1));
	f.settle();
	CHECK(failureOf(f, "fpp").empty());
	f.timers.advance(std::chrono::milliseconds(1));
	f.settle();
	CHECK(failureOf(f, "fpp") == "engine-refused: the RTP receiver never ran (UDP port 5004 held?)");
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

namespace {

/// A class whose one loop's state reads its instance: the instance's destructor sets a flag the test owns, and the
/// state's destructor says whether the instance was still there. Its answer fails at configure's return when told.
/// It declares one store, so its loop is made only once the store opened (the loops' step comes after the opens').
/// With `sink`, a sink on pb whose consumer says the same of the instance as it goes.
struct StateReadingConfig final : NodeConfig {
	struct State {
		Log& log;
		const bool& instanceGone;
		~State() {
			log.push_back(instanceGone ? "state destroyed after its instance" : "state destroyed, instance alive");
		}
	};
	struct Consumer final : SinkConsumer {
		Log& log;
		const bool& instanceGone;
		Consumer(Log& l, const bool& gone) : log(l), instanceGone(gone) {}
		~Consumer() override {
			log.push_back(instanceGone ? "consumer destroyed after its instance"
			                           : "consumer destroyed, instance alive");
		}
		void consume(const Chunk&) override {}
		void finish() override {}
	};
	struct Instance final : ErasedInstance {
		const StateReadingConfig& config;
		explicit Instance(const StateReadingConfig& c) : config(c) {}
		~Instance() override { config.instanceGone = true; }
		std::span<const LoopDeclaration> loops() const noexcept override { return {&statefulWorker, 1}; }
		std::span<const StoreDeclaration> stores() const noexcept override { return {&config.store, 1}; }
		Configured configure(CreateContext& cx) override {
			config.instanceGone = false;
			if (config.sink)
				cx.sink("pb", SinkShape{.frames = 1024}, std::make_unique<Consumer>(config.log, config.instanceGone));
			ErasedLoopState state = ErasedLoopState::of(0, std::make_unique<State>(config.log, config.instanceGone));
			// A pass-through the ports refuse fails the node at configure's return, the state already the framework's.
			if (config.failAtReturn)
				return Erased::applied(NodeCode::passThrough({{"record", "pb"}, {"record", "pb"}}), std::move(state));
			return Erased::applied(std::make_unique<TestAudioCode>(config.log), std::move(state));
		}
	};
	Log& log;
	Ports ports_ = testPorts();
	bool failAtReturn = false;
	bool sink = false;
	mutable bool instanceGone = false;
	StoreDeclaration store{
		"key",
		StoreRule{.mode = 0600, .maxBytes = 64, .initial = [] { return std::string("key 1"); }, .distrust = nullptr}};
	explicit StateReadingConfig(Log& l) : log(l) {}
	const Ports& ports() const override { return ports_; }
	std::unique_ptr<ErasedInstance> make(NodeContext&) const override { return std::make_unique<Instance>(*this); }
};

} // namespace

TEST_CASE("A loop state whose loop never started is destroyed at step 5 before the instance it may read",
          "[node_host][loops][teardown]") {
	Fixture f;
	auto config = std::make_shared<StateReadingConfig>(f.log);
	SECTION("its answer, state and all, failed at configure's return") {
		config->failAtReturn = true;
		f.add("porch", config);
		f.settle();
		CHECK(failureOf(f, "porch").starts_with("start-failed: configure gave a pass-through: "));
	}
	SECTION("removed while readying, its store still opening, so its loop never made") {
		f.stores.hold = true;
		f.add("porch", config);
		f.host.nodeRemoved("porch");
		f.settle();
		CHECK(countOf(f.log, "loop porch.worker made") == 0);
		f.stores.hold = false;
		f.stores.runIo(); // the open lands on a configuration that ended: dropped
		f.settle();
	}
	CHECK(countOf(f.log, "loop porch.worker finish") == 0);
	CHECK(countOf(f.log, "state destroyed, instance alive") == 1);
	CHECK(countOf(f.log, "state destroyed after its instance") == 0);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A configuration freed with its node, its host destroyed while the node still ran, goes in teardown step "
          "5's order",
          "[node_host][loops][teardown]") {
	// Only a test destroys a host whose nodes it did not stop (~NodeHost wants stopAll completed). The order holds all
	// the same: the sink before the state, the state before the instance it may read.
	Log order; // outlives the host
	const auto config = std::make_shared<StateReadingConfig>(order);
	config->sink = true;
	{
		Fixture f;
		addRunning(f, "porch", config);
		REQUIRE(countOf(f.log, "loop porch.worker made") == 1);
		REQUIRE(countOf(f.log, "loop porch.worker finish") == 0); // never torn down
	}
	REQUIRE(countOf(order, "consumer destroyed, instance alive") == 1);
	REQUIRE(countOf(order, "state destroyed, instance alive") == 1);
	CHECK(countOf(order, "consumer destroyed after its instance") == 0);
	CHECK(countOf(order, "state destroyed after its instance") == 0);
	CHECK(indexOf(order, "consumer destroyed, instance alive") < indexOf(order, "state destroyed, instance alive"));
}

// A type's class cannot make these answers (CreateOf::applied holds the answer to its spec at compile time), so one
// that arrives is the bug of whoever made the instance: ear's own, the node's alone.
TEST_CASE("An applied answer that does not hold a code and exactly its loops' states fails its node lost, told as "
          "ear's own bug",
          "[node_host][class][loops]") {
	using Answer = std::function<Configured(Log&)>;
	const auto state = [](std::size_t loop, Log& log) {
		return ErasedLoopState::of(loop, std::make_unique<LoggedState>(log));
	};
	// How many states each refused answer held: each is destroyed with the answer, before the instance.
	const std::vector<std::size_t> statesHeld{0, 0, 0, 2, 2, 2, 0};
	const std::vector<std::pair<Answer, std::string>> cases{
		{[&](Log&) {
			 return Erased::applied(std::unique_ptr<TestAudioCode>(), ErasedLoopState{0, {nullptr, nullptr}});
		 },
	     "the answer holds no code: a null code or a pass-through of no pair"},
		{[&](Log&) { return Erased::applied(NodeCode::passThrough({})); },
	     "the answer holds no code: a null code or a pass-through of no pair"},
		{[&](Log& log) { return Erased::applied(std::make_unique<TestAudioCode>(log)); },
	     "the answer holds no state for loop worker"},
		{[&](Log& log) { return Erased::applied(std::make_unique<TestAudioCode>(log), state(0, log), state(0, log)); },
	     "the answer holds two states for loop worker"},
		{[&](Log& log) { return Erased::applied(std::make_unique<TestAudioCode>(log), state(0, log), state(1, log)); },
	     "the answer holds a state for loop helper, which takes none"},
		{[&](Log& log) { return Erased::applied(std::make_unique<TestAudioCode>(log), state(0, log), state(2, log)); },
	     "the answer holds a state for loop 2, which is not declared"},
		{[&](Log& log) {
			 return Erased::applied(std::make_unique<TestAudioCode>(log), ErasedLoopState{0, {nullptr, [](void*) {}}});
		 },
	     "the answer holds a null state for loop worker"},
	};
	for (std::size_t which = 0; which < cases.size(); ++which) {
		INFO("case " << which);
		Fixture f;
		addRunning(f, "ok", std::make_shared<OutputConfig>(f.log));
		auto config = std::make_shared<LoopProbeConfig>(
			f.log, std::vector{statefulWorker, LoopDeclaration{"helper", LoopKind::strand, false}});
		config->onConfigure = [&](CreateContext&) { return cases[which].first(f.log); };
		f.add("porch", config); // nothing thrown out of NodeHost
		CHECK_FALSE(MainLoopActivity::takeThrown());
		CHECK(failureOf(f, "porch") == "lost: internal error in ErasedInstance::configure: " + cases[which].second);
		CHECK(f.internalErrors.told ==
		      std::vector<std::string>{"ErasedInstance::configure|porch|configure porch|" + cases[which].second});
		CHECK(countOf(f.log, "loop porch.worker made") == 0);
		CHECK(f.host.health().at(0).state == NodeState::running); // the rest of the graph runs on
		f.stopAll();
		f.settle();
		CHECK(f.allGone == 1);
		CHECK(countOf(f.log, "state destroyed") == statesHeld.at(which));
		REQUIRE(countOf(f.log, "instance destroyed") == 1);
		const auto instanceGone = std::ranges::find(f.log, std::string("instance destroyed"));
		CHECK(std::ranges::find(instanceGone, f.log.end(), std::string("state destroyed")) == f.log.end());
	}
}

TEST_CASE(
	"A loop that cannot start fails its node start-failed naming it, nothing is finished or closed, and its state "
	"is destroyed on the main loop",
	"[node_host][loops]") {
	Fixture f;
	f.loops.autoReady = false;
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{statefulWorker});
	config->onConfigure = [&f](CreateContext& cx) {
		return Erased::applied(std::make_unique<TestAudioCode>(f.log),
		                       ErasedLoopState::of(0, std::make_unique<LoggedState>(f.log)));
	};
	f.add("porch", config);
	REQUIRE(f.loops.told.size() == 1);
	f.loops.told[0]->failed("Resource temporarily unavailable");
	f.settle();
	CHECK(failureOf(f, "porch") == "start-failed: cannot start loop worker: Resource temporarily unavailable");
	CHECK(countOf(f.log, "loop porch.worker finish") == 0);
	CHECK(countOf(f.log, "loop porch.worker close") == 0);
	CHECK(countOf(f.log, "state destroyed") == 1);
	CHECK(indexOf(f.log, "state destroyed") < indexOf(f.log, "instance destroyed")); // it may read the instance
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("Teardown: loops closed to others at step 1, at step 4 each finishes (the stop's goodbye, then its state on "
          "its loop), then each closes, then the instance and the loops are freed",
          "[node_host][loops]") {
	Fixture f;
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{statefulWorker});
	config->onConfigure = [&f](CreateContext& cx) {
		return Erased::applied(std::make_unique<TestAudioCode>(f.log),
		                       ErasedLoopState::of(0, std::make_unique<LoggedState>(f.log)));
	};
	config->onStop = [&f](NodeContext& node) {
		node.postToLoop(0, [&f](void* state) {
			CHECK(state != nullptr);
			f.log.push_back("goodbye");
		});
	};
	addRunning(f, "probe", config);
	CHECK(countOf(f.log, "loop probe.worker made") == 1);
	f.log.clear();
	REQUIRE(f.host.restart("probe"));
	f.settle();
	const std::vector<std::string> order{"loop probe.worker closed to others",
	                                     "stop()",
	                                     "loop probe.worker finish",
	                                     "goodbye",
	                                     "state destroyed",
	                                     "loop probe.worker close",
	                                     "instance destroyed",
	                                     "loop probe.worker freed"};
	for (std::size_t i = 0; i + 1 < order.size(); ++i) {
		INFO(order[i] << " before " << order[i + 1]);
		CHECK(indexOf(f.log, order[i]) < indexOf(f.log, order[i + 1]));
	}
	CHECK(indexOf(f.log, "loop probe.worker freed") < static_cast<std::ptrdiff_t>(f.log.size()));
	CHECK(countOf(f.log, "loop probe.worker made") == 1); // the restart's own
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A loop that never finishes is leaked at the close deadline, the diagnostic counting it open",
          "[node_host][loops]") {
	Fixture f;
	f.loops.autoClose = false;
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{plainWorker});
	config->onConfigure = [&f](CreateContext& cx) { return Erased::applied(std::make_unique<TestAudioCode>(f.log)); };
	addRunning(f, "porch", config);
	f.host.nodeRemoved("porch");
	f.settle();
	CHECK(countOf(f.log, "loop porch.worker finish") == 1);
	f.timers.advance(closeDeadline);
	f.settle();
	REQUIRE(countOf(f.log, "diagnostic porch ear.close-overdue") == 1);
	CHECK(f.diagnostics.details.back() ==
	      "the configuration did not close within 10000 ms and is left running (1 loops open)");
	CHECK(f.host.leaked() == 1);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A loop that never started is not counted open at the close deadline: only what still has to close is",
          "[node_host][loops]") {
	Fixture f;
	f.loops.autoReady = false;
	f.sinks.holdClose = true; // its sink never reports closed
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{plainWorker});
	config->onConfigure = [&f](CreateContext& cx) {
		cx.sink("pb", SinkShape{.frames = 1024}, std::make_unique<QuietConsumer>());
		return Erased::applied(std::make_unique<TestAudioCode>(f.log));
	};
	f.add("porch", config);
	REQUIRE(f.loops.told.size() == 1);
	f.loops.told[0]->failed("Resource temporarily unavailable");
	f.settle();
	REQUIRE(failureOf(f, "porch") == "start-failed: cannot start loop worker: Resource temporarily unavailable");
	f.timers.advance(closeDeadline);
	f.settle();
	REQUIRE(countOf(f.log, "diagnostic porch ear.close-overdue") == 1);
	// The loop was made and could not start, so nothing of it runs or will be asked to close: the sink alone is open.
	CHECK(f.diagnostics.details.back() ==
	      "the configuration did not close within 10000 ms and is left running (1 sinks open)");
	CHECK(f.host.leaked() == 1);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A close that completed is never judged overdue: a close deadline heard just ahead of the configuration's "
          "own close leaks nothing and says nothing",
          "[node_host][loops]") {
	Fixture f;
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{plainWorker});
	config->onConfigure = [&f](CreateContext& cx) { return Erased::applied(std::make_unique<TestAudioCode>(f.log)); };
	addRunning(f, "porch", config);
	// The loop's close reports inside the turn that asked for it, and the deadline's timer fires in that same turn: the
	// close is heard first and queues the machine's `closed` behind the deadline's input, which finds every step done.
	f.loops.closedInTurn = [&f] { f.timers.advance(closeDeadline); };
	f.host.nodeRemoved("porch");
	f.settle();
	f.loops.closedInTurn = nullptr;
	CHECK(countOf(f.log, "diagnostic porch ear.close-overdue") == 0);
	CHECK(f.host.leaked() == 0);
	CHECK(countOf(f.log, "instance destroyed") == 1); // freed, as any configuration that closed
	CHECK(countOf(f.log, "node porch gone dropped=0") == 1);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// The leaked configuration (docs/architecture.md#teardown-by-dependency): its Channel re-pointed at its record, which
// hears its late close and carries its teardown on; nothing it says reaches the node or a newer configuration.

TEST_CASE("A configuration leaked at the close deadline is said ear.close-late once its loop finally finishes, and "
          "leaked() drops to 0",
          "[node_host][loops][leak]") {
	Fixture f;
	f.loops.holdFinish = true;
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{plainWorker});
	config->onConfigure = [&f](CreateContext& cx) { return Erased::applied(std::make_unique<TestAudioCode>(f.log)); };
	addRunning(f, "porch", config);
	f.host.nodeRemoved("porch");
	f.settle();
	REQUIRE(countOf(f.log, "loop porch.worker finish") == 1);
	f.timers.advance(closeDeadline);
	f.settle();
	REQUIRE(countOf(f.log, "diagnostic porch ear.close-overdue") == 1);
	REQUIRE(f.host.leaked() == 1);
	CHECK(countOf(f.log, "node porch gone dropped=0") == 1);
	f.timers.advance(std::chrono::milliseconds{2'500});
	f.log.clear();

	f.loops.made.at(0)->finishNow(); // what held the loop's thread lets go
	f.settle();
	// Said, then freed in a turn of its own, in teardown step 5's order.
	CHECK(f.log == Log{"loop porch.worker close", "diagnostic porch ear.close-late ms=12500", "instance destroyed",
	                   "loop porch.worker freed"});
	CHECK(f.diagnostics.details.back() == "the configuration leaked at the close deadline closed 12500 ms after its "
	                                      "close began");
	CHECK(f.host.leaked() == 0); // so a stop now ends normally, not through std::_Exit
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE(
	"A leaked configuration's late reports land on its record in order: its sink's close, its consumer's throw "
	"as a log record, then its loop's finish and close, then ear.close-late, and the newer configuration hears none",
	"[node_host][loops][sink][leak]") {
	Fixture f;
	TestLog logs;
	f.host.subscribeLog(logs);
	f.sinks.holdClose = true; // every sink drains on its thread until the test says
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{plainWorker});
	config->onConfigure = [&f](CreateContext& cx) {
		cx.sink("pb", SinkShape{.frames = 1024}, std::make_unique<TestSinkConsumer>(f.log, nullptr, "finish"));
		return Erased::applied(std::make_unique<TestAudioCode>(f.log));
	};
	addRunning(f, "porch", config);
	REQUIRE(f.host.restart("porch"));
	f.settle();
	REQUIRE(countOf(f.log, "sink porch.pb close") == 1);
	CHECK(countOf(f.log, "loop porch.worker finish") == 0); // its loops wait for its sink (teardown step 3)
	f.timers.advance(closeDeadline);
	f.settle();
	REQUIRE(f.host.leaked() == 1);
	CHECK(f.diagnostics.details.back() ==
	      "the configuration did not close within 10000 ms and is left running (1 sinks open, 1 loops open)");
	// The newer configuration runs, with its own sink and loop.
	REQUIRE(f.host.health().at(0).state == NodeState::running);
	REQUIRE(f.sinks.made.size() == 2);
	REQUIRE(f.loops.made.size() == 2);
	f.log.clear();
	REQUIRE(logs.entries.empty());

	f.sinks.made.at(0)->runClose(); // the old sink drains at last; its consumer's finish throws
	f.settle();
	CHECK(f.log == Log{"consumer finish", "loop porch.worker finish", "loop porch.worker close",
	                   "diagnostic porch ear.close-late ms=10000", "sink porch.pb destroyed", "consumer destroyed",
	                   "instance destroyed", "loop porch.worker freed"});
	REQUIRE(logs.entries.size() == 1);
	CHECK(logs.entries[0].level == LogLevel::error);
	CHECK(logs.entries[0].source == "ear");
	CHECK(logs.entries[0].text == "the sink pb's consumer threw in finish: cannot write the header");
	CHECK(logs.entries[0].node == NodeName("porch"));
	CHECK(f.host.leaked() == 0);
	// Nothing reached the node or its newer configuration: no fault, its loop and sink untouched.
	CHECK(f.host.health().at(0).state == NodeState::running);
	CHECK_FALSE(f.host.health().at(0).reason);
	f.sinks.holdClose = false;
	f.sinks.made.at(1)->holdClose = false;
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}
TEST_CASE(
	"A leaked configuration's handle and store writes reach nothing: its notes, losses and log entries dropped, "
	"a store write it asked for dropped unwritten with its completion, the newer configuration, refused while the "
	"leaked one keeps the store, opens it once that closes, keeping its text",
	"[node_host][loops][stores][leak]") {
	Fixture f;
	TestLog logs;
	f.host.subscribeLog(logs);
	const StoreRule rule{
		.mode = 0600, .maxBytes = 64, .initial = [] { return std::string("key 1"); }, .distrust = nullptr};
	auto config =
		std::make_shared<LoopProbeConfig>(f.log, std::vector{plainWorker}, std::vector{StoreDeclaration{"key", rule}});
	// Each configuration's store and loop, as its configure finds them; its stop() writes the store later.
	std::vector<std::pair<Store*, Loop*>> made;
	config->onConfigure = [&f, &made](CreateContext& cx) {
		made.emplace_back(&cx.store(0), &cx.loopExecutor(0));
		return Erased::applied(std::make_unique<TestAudioCode>(f.log));
	};
	NodeHandle* oldHandle = nullptr;
	config->onStop = [&f, &made, &oldHandle](NodeContext& node) {
		if (oldHandle == nullptr) oldHandle = &node.handle();
		auto [store, loop] = made.at(made.size() - 1);
		store->replaceLater("key 2", *loop, [&f](StoreWritten) { f.log.push_back("late write done"); });
	};
	addRunning(f, "porch", config);
	REQUIRE(f.stores.files.at("test-porch.key") == "key 1");
	f.stores.hold = true;
	f.loops.holdFinish = true;
	REQUIRE(f.host.restart("porch"));
	f.settle();
	REQUIRE(f.stores.jobs.size() == 1); // stop()'s write, held
	REQUIRE(countOf(f.log, "loop porch.worker finish") == 1);
	f.timers.advance(closeDeadline);
	f.settle();
	REQUIRE(f.host.leaked() == 1);
	REQUIRE(made.size() == 2); // the newer configuration, refused at its claims: the leaked one keeps the store
	REQUIRE(f.stores.jobs.size() == 1); // so it opened nothing
	REQUIRE(failureOf(f, "porch") == "start-failed: test-porch.key: held by node porch's earlier configuration, "
	                                 "which did not close; it starts when that closes");
	REQUIRE(oldHandle != nullptr);
	f.log.clear();

	oldHandle->say("from the leaked configuration");
	oldHandle->warn("logged by the leaked configuration");
	oldHandle->lost("lost by the leaked configuration");
	f.stores.runIo(); // the old write is dropped unwritten, so is its completion
	f.settle();
	CHECK(f.stores.files.at("test-porch.key") == "key 1");
	CHECK(countOf(f.log, "io write store test-porch.key") == 1);
	CHECK(countOf(f.log, "late write done") == 0);
	CHECK(countOf(f.log, "note porch from the leaked configuration") == 0);
	CHECK(logs.entries.empty());
	CHECK(f.host.leaked() == 1);

	f.loops.holdFinish = false;
	f.loops.made.at(0)->finishNow();
	f.settle();
	CHECK(countOf(f.log, "diagnostic porch ear.close-late ms=10000") == 1);
	CHECK(f.host.leaked() == 0);
	CHECK(countOf(f.log, "late write done") == 0); // the old loop ran what it held; the write's `done` never reached it
	REQUIRE(made.size() == 3); // the late close started the node again: its store's open waits on the I/O executor
	f.stores.runIo();
	f.settle();
	CHECK(f.stores.files.at("test-porch.key") == "key 1"); // what the newer configuration opened, kept
	CHECK(f.host.health().at(0).state == NodeState::running);
	CHECK_FALSE(f.host.health().at(0).reason);
	f.stores.hold = false;
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A loop's events: a slow strand handler is ear.loop-slow, a handler's throw fails the node as a hook's does",
          "[node_host][loops]") {
	Fixture f;
	auto config =
		std::make_shared<LoopProbeConfig>(f.log, std::vector{LoopDeclaration{"helper", LoopKind::strand, false}});
	config->onConfigure = [&f](CreateContext& cx) { return Erased::applied(std::make_unique<TestAudioCode>(f.log)); };
	addRunning(f, "porch", config);
	REQUIRE(f.loops.told.size() == 1);
	f.loops.told[0]->slow(150);
	f.settle();
	CHECK(countOf(f.log, "diagnostic porch ear.loop-slow ms=150") == 1);
	CHECK(f.diagnostics.details.back() == "loop helper ran one handler for 150 ms");
	f.loops.told[0]->threw("the library's bad day");
	f.settle();
	CHECK(failureOf(f, "porch") == "lost: loop helper's handler threw: the library's bad day");
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A timer a state left armed never runs its handler once the state is gone, in the window between the loop's "
          "finish and its close",
          "[node_host][loops]") {
	Fixture f;
	f.loops.holdClose = true;
	static bool gone = false;
	static bool touchedAfterGone = false;
	gone = false;
	touchedAfterGone = false;
	/// Says, by a flag its destructor sets, whether anything reached it after it was destroyed.
	struct Touched {
		~Touched() { gone = true; }
		void touch() {
			if (gone) touchedAfterGone = true;
		}
	};
	std::unique_ptr<Timer> left; // held past the state, as a careless type might: the source left armed
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{statefulWorker});
	config->onConfigure = [&f, &left](CreateContext& cx) {
		auto owned = std::make_unique<Touched>();
		Touched* state = owned.get();
		left = cx.loopExecutor(0).every(std::chrono::milliseconds(1), [state] { state->touch(); });
		return Erased::applied(std::make_unique<TestAudioCode>(f.log), ErasedLoopState::of(0, std::move(owned)));
	};
	addRunning(f, "porch", config);
	REQUIRE(f.loops.made.size() == 1);
	TestLoops::One& loop = *f.loops.made[0];
	f.host.nodeRemoved("porch");
	f.settle(); // finished: the staged arming ran, then the state was destroyed; the close is held
	REQUIRE(gone);
	REQUIRE(loop.timers.size() == 1);
	loop.fireTimers(); // the left timer fires before the close cancels it
	CHECK_FALSE(touchedAfterGone);
	loop.closeNow();
	f.settle();
	CHECK(countOf(f.log, "diagnostic porch ear.loop-source-left sources=1") == 1);
	left.reset();
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// Claims (docs/writing-a-node-type.md#claims): judged at readiness step `claims`, before anything of a configuration is
// opened, made or started; held until teardown step 5; a closing holder waited for; a leaked holder's ports abandoned
// and its stores kept, its late close starting the nodes they refused.

namespace {

/// The node `name` added with an RTP receiver on `cap` (its block ready, its claims judged, its receiver ready), running.
void addReceiving(Fixture& f, const NodeName& name, std::shared_ptr<const NodeConfig> config) {
	const std::size_t block = f.blocks.events.size();
	const std::size_t receivers = f.receivers.events.size();
	f.add(name, std::move(config));
	f.blocks.events.at(block)->ready();
	f.settle();
	REQUIRE(f.receivers.events.size() == receivers + 1);
	f.receivers.events.back()->ready();
	f.settle();
	REQUIRE(f.host.health().back().state == NodeState::running);
}

/// The health of the newest node of `name`.
NodeHealth healthOf(const Fixture& f, const NodeName& name) {
	const std::vector<NodeHealth> all = f.host.health();
	const auto found = std::ranges::find(all | std::views::reverse, name, &NodeHealth::name);
	REQUIRE(found != (all | std::views::reverse).end());
	return *found;
}

/// A receiver config on `port`, with one sink whose close the test holds, so its teardown waits for the test.
std::shared_ptr<TestConfig> heldReceiver(Log& log, std::uint16_t port) {
	auto config = std::make_shared<TestConfig>(log);
	RtpReceiverShape shape = fppStream;
	shape.port = port;
	config->receivers = {{"cap", shape}};
	config->withSinks(1);
	return config;
}

/// A class of its own that claims a port and gives a code.
std::shared_ptr<LoopProbeConfig> claiming(Log& log, Claim port) {
	auto config = std::make_shared<LoopProbeConfig>(log, std::vector<LoopDeclaration>{});
	config->onConfigure = [&log, port](CreateContext& cx) {
		cx.claim(port);
		return Erased::applied(std::make_unique<TestAudioCode>(log));
	};
	return config;
}

} // namespace

TEST_CASE("Two rtp nodes on one UDP port: the second is refused held by node <first> before anything of it is made, "
          "whatever its type, once the first is gone a retry runs",
          "[node_host][claims]") {
	Fixture f;
	addReceiving(f, "a", withReceiver(f.log));
	SECTION("another rtp node") { f.add("b", withReceiver(f.log)); }
	SECTION("a type of its own that claims the port") { f.add("b", claiming(f.log, claim::of(claim::Udp(5004)))); }
	f.blocks.events.at(1)->ready();
	f.settle();
	CHECK(failureOf(f, "b") == "start-failed: cannot bind UDP port 5004: held by node a");
	CHECK(f.receivers.events.size() == 1); // nothing of b was made
	CHECK(healthOf(f, "a").state == NodeState::running);
	f.host.nodeRemoved("a");
	f.settle();
	REQUIRE(f.host.start("b").has_value()); // a retry: the port is free now
	f.settle();
	for (std::size_t i = 1; i < f.receivers.events.size(); ++i) f.receivers.events[i]->ready();
	f.settle();
	CHECK(healthOf(f, "b").state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A port the kernel refuses fails the node at once with the kernel's reason, nothing of it opened or made (an "
          "rtp node's UDP port, a TCP port a type listens on)",
          "[node_host][claims]") {
	Fixture f(HostShape{.probing = true});
	f.probe.refused = {{"udp:5004", "Address already in use"}, {"tcp:8928", "Address already in use"}};
	SECTION("an rtp node's receiver") {
		f.add("fpp", withReceiver(f.log));
		f.blocks.events.at(0)->ready();
		f.settle();
		CHECK(failureOf(f, "fpp") == "start-failed: cannot bind UDP port 5004: Address already in use");
		CHECK(f.receivers.events.empty());
		CHECK(countOf(f.log, "probe udp:5004") == 1);
		CHECK(f.probe.groups == std::vector<std::string>{"239.69.0.1"}); // probed on its group, as it binds
	}
	SECTION("a listening port, judged before the type's store is opened or its loop started") {
		const StoreRule rule{
			.mode = 0600, .maxBytes = 64, .initial = [] { return std::string("key 1"); }, .distrust = nullptr};
		auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector{plainWorker},
		                                                std::vector{StoreDeclaration{"key", rule}});
		config->onConfigure = [&f](CreateContext& cx) {
			cx.claim(claim::of(claim::TcpListen(8928)));
			return Erased::applied(std::make_unique<TestAudioCode>(f.log));
		};
		f.add("ma", config);
		f.blocks.events.at(0)->ready();
		f.settle();
		CHECK(failureOf(f, "ma") == "start-failed: cannot listen on port 8928: Address already in use");
		CHECK(countOf(f.log, "io open store test-ma.key") == 0);
		CHECK(f.loops.made.empty());
	}
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A port claimed twice in one configuration is the type's bug: the node fails start-failed naming the key, "
          "whether the type claims it twice or claims its own receiver's port",
          "[node_host][claims]") {
	Fixture f;
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector<LoopDeclaration>{});
	SECTION("claimed twice by the type") {
		config->onConfigure = [&f](CreateContext& cx) {
			cx.claim(claim::of(claim::TcpListen(8928)));
			cx.claim(claim::of(claim::TcpListen(8928)));
			return Erased::applied(std::make_unique<TestAudioCode>(f.log));
		};
		f.add("ma", config);
		CHECK(failureOf(f, "ma") == "start-failed: configure threw: tcp:8928 claimed twice");
	}
	SECTION("the type's claim and its receiver's, caught by the type") {
		config->onConfigure = [&f](CreateContext& cx) {
			cx.claim(claim::of(claim::Udp(5004)));
			try {
				cx.attachEngine("cap", fppStream);
			} catch (const std::logic_error&) {
			}
			return Erased::applied(std::make_unique<TestAudioCode>(f.log));
		};
		f.add("ma", config);
		CHECK(failureOf(f, "ma") == "start-failed: configure threw: udp:5004 claimed twice");
	}
	f.blocks.events.at(0)->ready();
	f.settle();
	CHECK(f.receivers.events.empty());
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A removed rtp node and an added one on its port in one plan: the new one waits, said by ear.claim-wait and "
          "waitingFor, and runs once the old one let go at its teardown's last step, its port probed then",
          "[node_host][claims]") {
	Fixture f(HostShape{.probing = true});
	addReceiving(f, "a", heldReceiver(f.log, 5004));
	f.log.clear();
	f.host.nodeRemoved("a");
	f.addInTurn("b", withReceiver(f.log));
	f.endTurn();
	f.blocks.events.at(1)->ready();
	f.settle();
	CHECK(countOf(f.log, "diagnostic b ear.claim-wait") == 1);
	CHECK(f.diagnostics.details.back() == "udp:5004 held by node a, which is closing");
	CHECK(countOf(f.log, "probe udp:5004") == 0);
	CHECK(f.receivers.events.size() == 1);
	f.timers.advance(waitingForDelay);
	f.settle();
	CHECK(healthOf(f, "b").waitingFor ==
	      std::vector<WaitingFor>{{WaitingFor::Kind::claim, "udp:5004"}, {WaitingFor::Kind::companion, "b.rtp"}});
	f.finishSink(0); // a's teardown finishes: its step 5 releases the port
	f.settle();
	REQUIRE(f.receivers.events.size() == 2);
	CHECK(indexOf(f.log, "node a gone dropped=0") < indexOf(f.log, "probe udp:5004"));
	CHECK(indexOf(f.log, "probe udp:5004") < indexOf(f.log, "receiver b.rtp of b"));
	f.receivers.events[1]->ready();
	f.settle();
	CHECK(healthOf(f, "b").state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A claim still waiting after 15 s fails its node held by node <n>, which did not let go within 15 s, the "
          "holder's later release grants nothing",
          "[node_host][claims][deadline]") {
	Fixture f(HostShape{.closeDeadline = std::chrono::milliseconds{20'000}}); // the holder's close outlasts the wait
	addReceiving(f, "a", heldReceiver(f.log, 5004));
	f.host.nodeRemoved("a");
	f.add("b", withReceiver(f.log));
	f.blocks.events.at(1)->ready();
	f.settle();
	REQUIRE(countOf(f.log, "diagnostic b ear.claim-wait") == 1);
	f.timers.advance(claimWaitBound - std::chrono::milliseconds{1});
	f.settle();
	CHECK(failureOf(f, "b").empty());
	f.timers.advance(std::chrono::milliseconds{1});
	f.settle();
	CHECK(failureOf(f, "b") ==
	      "start-failed: cannot bind UDP port 5004: held by node a, which did not let go within 15 s");
	f.finishSink(0);
	f.settle();
	CHECK(f.receivers.events.size() == 1); // b's wait left the queue at its teardown
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("Two rtp nodes whose restarts swap their ports both run, whichever teardown finishes first",
          "[node_host][claims]") {
	Fixture f;
	addReceiving(f, "a", heldReceiver(f.log, 5004));
	addReceiving(f, "b", heldReceiver(f.log, 5006));
	f.update("a", heldReceiver(f.log, 5006));
	f.update("b", heldReceiver(f.log, 5004));
	f.settle();
	REQUIRE(f.sinks.made.size() == 2);
	SECTION("a's first") {
		f.sinks.made[0]->runClose();
		f.settle();
		f.sinks.made[1]->runClose();
	}
	SECTION("b's first") {
		f.sinks.made[1]->runClose();
		f.settle();
		f.sinks.made[0]->runClose();
	}
	f.settle();
	REQUIRE(f.receivers.events.size() == 4);
	f.receivers.events[2]->ready();
	f.receivers.events[3]->ready();
	f.settle();
	CHECK(healthOf(f, "a").state == NodeState::running);
	CHECK(healthOf(f, "b").state == NodeState::running);
	CHECK(f.receivers.shapes[2].port + f.receivers.shapes[3].port == 5004 + 5006);
	f.stopAll();
	f.settle();
	f.finishSink(0); // each new configuration's sink drains
	f.finishSink(0);
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A port a configuration leaked at the close deadline held is abandoned, so the node waiting for it probes it "
          "afresh and runs if it passes, refused, it is started again by the leaked configuration's late close",
          "[node_host][claims][leak]") {
	Fixture f(HostShape{.probing = true});
	addReceiving(f, "a", heldReceiver(f.log, 5004));
	f.host.nodeRemoved("a");
	f.add("b", withReceiver(f.log));
	f.blocks.events.at(1)->ready();
	f.settle();
	REQUIRE(countOf(f.log, "diagnostic b ear.claim-wait") == 1);
	SECTION("the probe passes") {
		f.timers.advance(closeDeadline);
		f.settle();
		REQUIRE(countOf(f.log, "diagnostic a ear.close-overdue") == 1);
		REQUIRE(f.receivers.events.size() == 2);
		f.receivers.events[1]->ready();
		f.settle();
		CHECK(healthOf(f, "b").state == NodeState::running);
		f.finishSink(0); // a closes late, holding nothing now: its port went to b
		f.settle();
		CHECK(f.diagnostics.details.back() ==
		      "the configuration leaked at the close deadline closed 10000 ms after its close began");
		CHECK(healthOf(f, "b").state == NodeState::running);
	}
	SECTION("the probe refuses: the late close starts it") {
		f.probe.refused["udp:5004"] = "Address already in use"; // the leaked receiver still bound, say
		f.timers.advance(closeDeadline);
		f.settle();
		CHECK(failureOf(f, "b") == "start-failed: cannot bind UDP port 5004: Address already in use");
		CHECK(f.receivers.events.size() == 1);
		f.probe.refused.clear();
		f.log.clear();
		f.finishSink(0);
		f.settle();
		CHECK(countOf(f.log, "diagnostic a ear.close-late ms=10000") == 1);
		REQUIRE(f.receivers.events.size() == 2);
		f.receivers.events[1]->ready();
		f.settle();
		CHECK(healthOf(f, "b").state == NodeState::running);
		CHECK(f.listener.phases("b").back() == "running");
		CHECK(std::ranges::count(f.listener.phases("b"), std::string("configuring (retry)")) == 1);
	}
	CHECK(f.host.leaked() == 0);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A store a configuration leaked at the close deadline keeps refuses the node's next configuration, naming "
          "it, and the late close starts the refused node",
          "[node_host][claims][stores][leak]") {
	Fixture f;
	f.loops.holdFinish = true;
	const StoreRule rule{
		.mode = 0600, .maxBytes = 64, .initial = [] { return std::string("key 1"); }, .distrust = nullptr};
	auto config =
		std::make_shared<LoopProbeConfig>(f.log, std::vector{plainWorker}, std::vector{StoreDeclaration{"key", rule}});
	config->onConfigure = [&f](CreateContext& cx) { return Erased::applied(std::make_unique<TestAudioCode>(f.log)); };
	addRunning(f, "porch", config);
	REQUIRE(f.host.restart("porch"));
	f.settle();
	REQUIRE(countOf(f.log, "loop porch.worker finish") == 1);
	f.timers.advance(closeDeadline);
	f.settle();
	REQUIRE(f.host.leaked() == 1);
	CHECK(failureOf(f, "porch") == "start-failed: test-porch.key: held by node porch's earlier configuration, which "
	                               "did not close; it starts when that closes");
	CHECK(countOf(f.log, "io open store test-porch.key") ==
	      1);                        // the first configuration's: the refused one opened none
	CHECK(f.loops.made.size() == 1); // and started no loop
	f.log.clear();

	f.loops.holdFinish = false;
	f.finishLoop(0); // what held the leaked configuration's loop lets go
	f.settle();
	CHECK(countOf(f.log, "diagnostic porch ear.close-late ms=10000") == 1);
	CHECK(std::ranges::count(f.diagnostics.details, std::string("the configuration leaked at the close deadline closed "
	                                                            "10000 ms after its close began; its claims are "
	                                                            "released")) == 1);
	CHECK(indexOf(f.log, "diagnostic porch ear.close-late ms=10000") < indexOf(f.log, "io open store test-porch.key"));
	CHECK(f.loops.made.size() == 2);
	CHECK(healthOf(f, "porch").state == NodeState::running);
	CHECK(std::ranges::count(f.listener.phases("porch"), std::string("configuring (retry)")) == 1);
	CHECK(f.host.leaked() == 0);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

namespace {

/// A class of its own that asks for a port nobody holds (claim::AnyTcp), or, given `port`, claims that one.
std::shared_ptr<LoopProbeConfig> anyPort(Log& log, std::optional<std::uint16_t> port = std::nullopt) {
	auto config = std::make_shared<LoopProbeConfig>(log, std::vector<LoopDeclaration>{});
	config->onConfigure = [&log, port](CreateContext& cx) {
		if (port) cx.claim(claim::of(claim::TcpListen(*port)));
		else static_cast<void>(cx.claimAnyTcp());
		return Erased::applied(std::make_unique<TestAudioCode>(log));
	};
	return config;
}

/// Node `name` added and its block ready.
void addReady(Fixture& f, const NodeName& name, std::shared_ptr<const NodeConfig> config) {
	const std::size_t blocks = f.blocks.events.size();
	f.add(name, std::move(config));
	f.blocks.events.at(blocks)->ready();
	f.settle();
}

} // namespace

TEST_CASE("AnyTcp grants each node a port no claim holds: from 49152 up in a host with no probe, held as a TcpListen "
          "of it",
          "[node_host][claims]") {
	Fixture f;
	addReady(f, "a", anyPort(f.log));
	addReady(f, "b", anyPort(f.log));
	CHECK(healthOf(f, "a").state == NodeState::running);
	CHECK(healthOf(f, "b").state == NodeState::running);
	addReady(f, "c", anyPort(f.log, 49152));
	addReady(f, "d", anyPort(f.log, 49153));
	CHECK(failureOf(f, "c") == "start-failed: cannot listen on port 49152: held by node a");
	CHECK(failureOf(f, "d") == "start-failed: cannot listen on port 49153: held by node b");
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("AnyTcp through the probe: the kernel's free port granted, unprobed, one a node holds skipped, refused "
          "after 8 tries, or with the probe's own reason",
          "[node_host][claims]") {
	Fixture f(HostShape{.probing = true});
	SECTION("granted, a held port skipped") {
		f.probe.offered = {50'000, 50'000, 50'001};
		addReady(f, "a", anyPort(f.log));
		addReady(f, "b", anyPort(f.log));
		CHECK(healthOf(f, "a").state == NodeState::running);
		CHECK(healthOf(f, "b").state == NodeState::running);
		CHECK(std::ranges::count(f.log, std::string("free tcp 50000")) == 2);
		CHECK(std::ranges::count(f.log, std::string("free tcp 50001")) == 1);
		CHECK(std::ranges::count(f.log, std::string("probe tcp:50000")) == 0); // freeTcp was its probe
		addReady(f, "c", anyPort(f.log, 50'001));
		CHECK(failureOf(f, "c") == "start-failed: cannot listen on port 50001: held by node b");
	}
	SECTION("refused after 8 tries") {
		addReady(f, "a", anyPort(f.log));
		addReady(f, "b", anyPort(f.log));
		CHECK(std::ranges::count(f.log, std::string("free tcp 50000")) == 1 + 8);
		CHECK(failureOf(f, "b") ==
		      "start-failed: cannot find a free TCP port: every port the kernel offered is held by a node");
	}
	SECTION("refused with the probe's reason") {
		f.probe.freeRefused = "Too many open files";
		addReady(f, "a", anyPort(f.log));
		CHECK(failureOf(f, "a") == "start-failed: cannot find a free TCP port: Too many open files");
	}
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A host with no pipe receivers' or programs' adapter refuses them at the call", "[node_host][program]") {
	Fixture f;
	auto config = std::make_shared<LoopProbeConfig>(f.log, std::vector<LoopDeclaration>{});
	SECTION("a pipe receiver") {
		config->onConfigure = [&f](CreateContext& cx) {
			cx.attachEngine("cap", PipeReceiverShape{PipeFormat::s16le, SampleRate::fixed<44100>()});
			return Erased::applied(std::make_unique<TestAudioCode>(f.log));
		};
		f.add("a", config);
		CHECK(failureOf(f, "a") == "start-failed: configure threw: no pipe receivers in this host");
	}
	SECTION("a program") {
		config->onConfigure = [&f](CreateContext& cx) {
			cx.program(ProgramShape{.executable = "/usr/bin/true"}, std::nullopt);
			return Erased::applied(std::make_unique<TestAudioCode>(f.log));
		};
		f.add("a", config);
		CHECK(failureOf(f, "a") == "start-failed: configure threw: no programs in this host");
	}
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// ---- Claims in a change in place (docs/writing-a-node-type.md#claims-in-a-change) ----

namespace {

/// A class that listens on `port` (cx.claim) and changes it in place: the new port claimed, the old one unclaimed. With
/// `sinks`, one sink on tap1 whose close the test holds, so its teardown waits for the test.
struct ListenConfig final : NodeConfig {
	Log& log;
	std::uint16_t port;
	Ports ports_;
	bool sink;
	ListenConfig(Log& l, std::uint16_t p, bool s = false) : log(l), port(p), ports_(testPorts(s ? 1 : 0)), sink(s) {}
	const Ports& ports() const override { return ports_; }
	struct Instance final : ErasedInstance {
		const ListenConfig* applied;
		explicit Instance(const ListenConfig& c) : applied(&c) {}
		Configured configure(CreateContext& cx) override {
			cx.claim(claim::of(claim::TcpListen(applied->port)));
			if (applied->sink) cx.sink("tap1", SinkShape{.frames = 1024}, std::make_unique<QuietConsumer>());
			return Erased::applied(std::make_unique<TestAudioCode>(applied->log));
		}
		bool changes() const noexcept override { return true; }
		Changed change(ChangeContext& cx, const NodeConfig& now) override {
			const auto& next = static_cast<const ListenConfig&>(now);
			cx.claim(claim::of(claim::TcpListen(next.port)));
			cx.unclaim(claim::of(claim::TcpListen(applied->port)));
			return Erased::changed();
		}
		void adopt(const NodeConfig& now) override { applied = &static_cast<const ListenConfig&>(now); }
	};
	std::unique_ptr<ErasedInstance> make(NodeContext&) const override { return std::make_unique<Instance>(*this); }
};

std::shared_ptr<ListenConfig> listening(Log& log, std::uint16_t port, bool sink = false) {
	return std::make_shared<ListenConfig>(log, port, sink);
}

/// A change in place of `name` to `config`, told as the plan tells a change of `port` alone; the turn goes on.
void changePort(Fixture& f, const NodeName& name, std::shared_ptr<const NodeConfig> config) {
	f.host.nodeChanged(NodeSpec{name, "test", {}}, std::move(config), NodeChange{NodeOutcome::reconfigure, {"port"}});
}

/// Whether node `name`'s phases told a fallback restart.
bool fellBack(const Fixture& f, const NodeName& name) {
	return std::ranges::any_of(f.listener.told, [&](const NodeHealth& health) {
		return health.name == name && health.cause && health.cause->restart == NodeCause::Kind::fellBack;
	});
}

} // namespace

TEST_CASE("A port claimed in a change is held beside the old one, which is released at the commit point, last, and a "
          "change waiting for a closing holder keeps the old port, and another node takes it only once the change "
          "committed",
          "[node_host][claims][reconfigure]") {
	Fixture f(HostShape{.probing = true});
	addRunning(f, "c", listening(f.log, 8929, true)); // its teardown waits for the test
	addRunning(f, "a", listening(f.log, 8928));
	f.host.nodeRemoved("c");
	f.settle();
	changePort(f, "a", listening(f.log, 8929));
	f.settle();
	CHECK(healthOf(f, "a").phase == NodePhase::reconfiguring);
	CHECK(countOf(f.log, "diagnostic a ear.claim-wait") == 1);
	f.add("b", listening(f.log, 8928));
	f.blocks.events.back()->ready();
	f.settle();
	CHECK(failureOf(f, "b") == "start-failed: cannot listen on port 8928: held by node a");
	f.log.clear();
	f.finishSink(0); // c's teardown ends: 8929 goes to a's change, probed, and the change commits
	f.settle();
	CHECK(indexOf(f.log, "probe tcp:8929") < indexOf(f.log, "node a running"));
	CHECK(healthOf(f, "a").state == NodeState::running);
	CHECK_FALSE(fellBack(f, "a"));
	REQUIRE(f.host.restart("b"));
	f.settle();
	f.blocks.events.back()->ready();
	f.settle();
	CHECK(countOf(f.log, "probe tcp:8928") == 1); // granted now, a having let go of it
	CHECK(healthOf(f, "b").state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A port claimed in a change that another running node holds falls the change back before anything else, "
          "resource-refused, and the restart's own claim is refused",
          "[node_host][claims][reconfigure]") {
	Fixture f;
	addRunning(f, "a", listening(f.log, 8928));
	addRunning(f, "b", listening(f.log, 8929));
	changePort(f, "a", listening(f.log, 8929));
	f.settle();
	CHECK(fellBack(f, "a"));
	CHECK(countOf(f.log, "diagnostic a ear.reconfigure-fell-back elapsedMs=0") == 1);
	CHECK(failureOf(f, "a") == "start-failed: cannot listen on port 8929: held by node b");
	CHECK(healthOf(f, "b").state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("Two nodes whose changes in one edit swap their ports are each refused by the other's running "
          "configuration, fall back, and both run on their new ports after a restart each",
          "[node_host][claims][reconfigure]") {
	Fixture f;
	addRunning(f, "a", listening(f.log, 8928));
	addRunning(f, "b", listening(f.log, 8929));
	changePort(f, "a", listening(f.log, 8929));
	changePort(f, "b", listening(f.log, 8928));
	f.settle();
	CHECK(fellBack(f, "a"));
	CHECK(fellBack(f, "b"));
	for (std::size_t i = 2; i < f.blocks.events.size(); ++i) f.blocks.events[i]->ready();
	f.settle();
	CHECK(healthOf(f, "a").state == NodeState::running);
	CHECK(healthOf(f, "b").state == NodeState::running);
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A change's claim of a port its configuration holds is granted unprobed",
          "[node_host][claims][reconfigure]") {
	Fixture f(HostShape{.probing = true});
	addRunning(f, "a", listening(f.log, 8928));
	f.log.clear();
	changePort(f, "a", listening(f.log, 8928));
	f.settle();
	CHECK(countOf(f.log, "probe tcp:8928") == 0);
	CHECK(healthOf(f, "a").state == NodeState::running);
	CHECK_FALSE(fellBack(f, "a"));
	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

// ---- Recovery (docs/architecture.md#recovery) ----

namespace {

using namespace std::chrono_literals;

/// A node whose configure always fails (start-failed, before it rested) and whose type recovers by `policy`.
std::shared_ptr<TestConfig> failing(Log& log, RecoveryPolicy policy = {}) {
	auto config = std::make_shared<TestConfig>(log);
	config->fail = true;
	config->recovers = policy;
	return config;
}

/// A node with a playback and a capture card whose type recovers by `policy`, added and running.
void runningCards(Fixture& f, RecoveryPolicy policy = {}) {
	auto config = withCards(f.log);
	config->recovers = policy;
	f.add("motu", config);
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(f.cards.events.size() == 2);
	f.cards.events[0]->ready();
	f.cards.events[1]->ready();
	f.settle();
	REQUIRE(healthOf(f, "motu").state == NodeState::running);
	f.log.clear();
}

/// The newest configuration's cards are ready: the node runs again.
void newestCardsReady(Fixture& f) {
	const std::size_t made = f.cards.events.size();
	REQUIRE(made >= 2);
	f.cards.events[made - 2]->ready();
	f.cards.events[made - 1]->ready();
	f.settle();
}

/// The newest configuration's playback card is unplugged: the node fails engine-refused after it rested.
void unplugged(Fixture& f) {
	f.cards.events.at(f.cards.events.size() - 2)->lost("unplugged");
	f.settle();
}

} // namespace

TEST_CASE("A node that failed before it rested says ear.recovery-attempt, waits 60 s and configures again, until it "
          "runs",
          "[node_host][recovery]") {
	Fixture f;
	auto rec = failing(f.log);
	f.add("rec", rec);
	f.blocks.events.at(0)->ready();
	f.settle();

	NodeHealth h = healthOf(f, "rec");
	CHECK(h.state == NodeState::recovering);
	CHECK(h.phase == NodePhase::recovering);
	CHECK(h.attempt == 1);
	CHECK(h.retryIn == 60s);
	CHECK(h.reason == FailureReason{FailureReason::Code::startFailed, "cannot open /nope"});
	REQUIRE(h.lastFailure.has_value());
	CHECK(h.lastFailure->failure == FailureReason{FailureReason::Code::startFailed, "cannot open /nope"});
	CHECK(h.lastFailure->at == f.timers.now());
	CHECK(countOf(f.log, "diagnostic rec ear.recovery-attempt attempt=1 waitMs=60000") == 1);
	CHECK(f.log == Log{"node rec starting", "configure 44100", "node rec failed start-failed: cannot open /nope",
	                   "instance destroyed", "node rec recovering start-failed: cannot open /nope",
	                   "diagnostic rec ear.recovery-attempt attempt=1 waitMs=60000", "make rec 2 inputs"});
	f.log.clear();

	f.timers.advance(60s - 1ms);
	f.settle();
	CHECK(f.log.empty());
	f.timers.advance(1ms);
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 1);
	h = healthOf(f, "rec");
	CHECK(h.state == NodeState::recovering);
	CHECK(h.attempt == 2);
	CHECK(h.retryIn == 60s); // a failure before the node rested waits the longest from the first attempt
	CHECK(h.lastFailure->at == f.timers.now());
	const auto phases = f.listener.phases("rec");
	CHECK(std::ranges::count(phases, "configuring (recovery)") == 1);
	f.log.clear();

	rec->fail = false; // the cause was fixed by hand
	f.timers.advance(60s);
	f.settle();
	h = healthOf(f, "rec");
	CHECK(h.state == NodeState::running);
	CHECK(h.attempt == 0);
	CHECK_FALSE(h.retryIn.has_value());
	REQUIRE(h.lastFailure.has_value()); // kept once it runs again
	CHECK(h.lastFailure->failure.detail == "cannot open /nope");

	f.stopAll();
	f.settle();
	CHECK(f.allGone == 1);
}

TEST_CASE("A node that failed after it ran waits 1 s doubling, and a minute running unbroken resets the wait",
          "[node_host][recovery]") {
	Fixture f;
	runningCards(f);
	std::vector<std::chrono::milliseconds> waits;
	for (int i = 0; i < 4; ++i) {
		unplugged(f);
		const NodeHealth h = healthOf(f, "motu");
		REQUIRE(h.state == NodeState::recovering);
		CHECK(h.reason == FailureReason{FailureReason::Code::engineRefused, "unplugged"});
		waits.push_back(*h.retryIn);
		f.timers.advance(*h.retryIn);
		f.settle();
		newestCardsReady(f);
		REQUIRE(healthOf(f, "motu").state == NodeState::running);
	}
	CHECK(waits == std::vector<std::chrono::milliseconds>{1s, 2s, 4s, 8s});

	SECTION("a minute unbroken resets it") {
		f.timers.advance(60s);
		f.settle();
		unplugged(f);
		CHECK(healthOf(f, "motu").attempt == 1);
		CHECK(healthOf(f, "motu").retryIn == 1s);
	}
	SECTION("less than a minute keeps doubling") {
		f.timers.advance(59s);
		f.settle();
		unplugged(f);
		CHECK(healthOf(f, "motu").attempt == 5);
		CHECK(healthOf(f, "motu").retryIn == 16s);
	}
	f.stopAll();
	f.settle();
}

TEST_CASE("A start, a restart or a change of a key that is not live skips the wait and keeps the count, and a retune "
          "skips nothing",
          "[node_host][recovery]") {
	Fixture f;
	auto rec = failing(f.log);
	f.add("rec", rec);
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(healthOf(f, "rec").attempt == 1);
	f.timers.advance(30s); // halfway through the first wait, so its end and the new wait's are 30 s apart
	f.settle();
	f.log.clear();

	SECTION("start") { CHECK(replyText(f.host.start("rec")) == "retry"); }
	SECTION("restart") { CHECK(replyText(f.host.restart("rec")) == "retry"); }
	SECTION("a change") { change(f, "rec", rec, NodeOutcome::restart, false); }
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 1); // at once, not after 60 s
	CHECK(healthOf(f, "rec").attempt == 2);        // the count was kept
	f.log.clear();
	// The skipped wait never fires (it would have 30 s from the skip): only the new wait does, 60 s from the skip.
	f.timers.advance(60s - 1ms);
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 0);
	f.timers.advance(1ms);
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 1);

	f.stopAll();
	f.settle();
}

TEST_CASE("A recovery attempt whose wait ends while the data loop does not answer is held, waiting for data-loop, "
          "and made at the first beat that says it answers",
          "[node_host][recovery]") {
	Fixture f;
	auto rec = failing(f.log);
	f.add("rec", rec);
	f.blocks.events.at(0)->ready();
	f.settle();
	REQUIRE(healthOf(f, "rec").state == NodeState::recovering);
	f.log.clear();

	f.host.dataLoopAnswers(false); // a beat found last beat's ping unanswered: a node's cycle holds the data thread
	f.timers.advance(60s);
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 0); // its configure would wait on the data loop
	NodeHealth h = healthOf(f, "rec");
	CHECK(h.state == NodeState::recovering);
	CHECK(h.attempt == 1);
	CHECK(h.waitingFor == std::vector<WaitingFor>{{WaitingFor::Kind::dataLoop}}); // the phase has lasted 60 s

	f.timers.advance(10min); // however long the loop holds, nothing is made
	f.host.dataLoopAnswers(false);
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 0);

	f.host.dataLoopAnswers(true);
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 1);
	CHECK(std::ranges::count(f.listener.phases("rec"), "configuring (recovery)") == 1);
	h = healthOf(f, "rec");
	CHECK(h.attempt == 2);
	CHECK(h.waitingFor.empty());
	f.host.dataLoopAnswers(true); // a beat that says it again makes nothing more
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 1);

	f.stopAll();
	f.settle();
}

TEST_CASE("A wait that ends while the data loop answers is not held, and a held attempt shows its wait only once the "
          "phase lasted 2 s",
          "[node_host][recovery]") {
	Fixture f;
	runningCards(f); // fails after it rested: its first wait is 1 s
	unplugged(f);
	REQUIRE(healthOf(f, "motu").retryIn == 1s);
	f.log.clear();
	SECTION("answering") {
		f.host.dataLoopAnswers(true);
		f.timers.advance(1s);
		f.settle();
		CHECK(f.cards.events.size() == 4); // configured again: its two cards asked anew
	}
	SECTION("not answering") {
		f.host.dataLoopAnswers(false);
		f.timers.advance(1s);
		f.settle();
		CHECK(f.cards.events.size() == 2);
		CHECK(healthOf(f, "motu").waitingFor.empty()); // recovering for 1 s: waits are shown from 2 s
		f.timers.advance(1s);
		f.settle();
		CHECK(healthOf(f, "motu").waitingFor == std::vector<WaitingFor>{{WaitingFor::Kind::dataLoop}});
		f.host.dataLoopAnswers(true);
		f.settle();
		CHECK(f.cards.events.size() == 4);
	}
	f.stopAll();
	f.settle();
}

TEST_CASE("A held attempt is never made once a start skipped it, the node was removed or the wedge was judged",
          "[node_host][recovery]") {
	Fixture f;
	auto rec = failing(f.log);
	f.add("rec", rec);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.host.dataLoopAnswers(false);
	f.timers.advance(60s);
	f.settle();
	REQUIRE(healthOf(f, "rec").waitingFor == std::vector<WaitingFor>{{WaitingFor::Kind::dataLoop}});
	f.log.clear();
	SECTION("a start, the operator's word, is not held") {
		CHECK(replyText(f.host.start("rec")) == "retry");
		f.settle();
		CHECK(countOf(f.log, "configure 44100") == 1);
		CHECK(healthOf(f, "rec").attempt == 2); // it failed again: a new wait, not the held attempt
		f.log.clear();
		f.host.dataLoopAnswers(true);
		f.settle();
		CHECK(countOf(f.log, "configure 44100") == 0);
		f.stopAll();
		f.settle();
	}
	SECTION("removed") {
		f.host.nodeRemoved("rec");
		f.settle();
		f.host.dataLoopAnswers(true);
		f.settle();
		CHECK(countOf(f.log, "configure 44100") == 0);
		f.stopAll();
		f.settle();
	}
	SECTION("the wedge judged") {
		addRunning(f, "amp", std::make_shared<OutputConfig>(f.log));
		f.blocks.hold = true; // the data loop runs no invoke from here on
		f.host.nodeRemoved("amp");
		f.timers.advance(100ms);
		f.timers.advance(5s); // amp's silence overdue: wedged
		REQUIRE(countOf(f.log, "engine diagnostic ear.data-loop-wedged ms=5000") == 1);
		f.log.clear();
		f.host.dataLoopAnswers(true);
		f.settle();
		CHECK(countOf(f.log, "configure 44100") == 0);
		CHECK(healthOf(f, "rec").state == NodeState::failed);
		f.stopAll();
		f.endTurn();
	}
}

TEST_CASE("A retune of a recovering node starts nothing and skips no wait", "[node_host][recovery]") {
	Fixture f;
	auto rec = failing(f.log);
	f.add("rec", rec);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();
	f.host.nodeChanged(NodeSpec{"rec", "test", {{"gainDb", -3}}}, rec, NodeChange{NodeOutcome::retune, {}});
	f.settle();
	CHECK(f.log.empty());
	CHECK(healthOf(f, "rec").state == NodeState::recovering);
	f.timers.advance(60s);
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 1);
	f.stopAll();
	f.settle();
}

TEST_CASE("A disable or a removal cancels the wait, and a lost block never recovers", "[node_host][recovery]") {
	Fixture f;
	auto rec = failing(f.log);
	f.add("rec", rec);
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();
	SECTION("disable") {
		change(f, "rec", rec, NodeOutcome::disable, true);
		f.settle();
		CHECK(healthOf(f, "rec").state == NodeState::disabled);
		f.timers.advance(10min);
		f.settle();
		CHECK(countOf(f.log, "configure 44100") == 0);
		f.stopAll();
		f.settle();
	}
	SECTION("removal") {
		f.host.nodeRemoved("rec");
		f.settle();
		f.timers.advance(10min);
		f.settle();
		CHECK(countOf(f.log, "configure 44100") == 0);
		CHECK(countOf(f.log, "node rec gone dropped=0") == 1);
		f.stopAll();
		f.settle();
	}
	SECTION("a lost block") {
		f.blocks.events.at(0)->lost("driver gone");
		f.settle();
		CHECK(healthOf(f, "rec").state == NodeState::failed);
		CHECK(healthOf(f, "rec").blockLost);
		f.timers.advance(10min);
		f.settle();
		CHECK(countOf(f.log, "configure 44100") == 0);
		f.stopAll();
		f.settle();
	}
	CHECK(f.allGone == 1);
}

TEST_CASE("A stop held while a node recovers makes its attempt rest stopped", "[node_host][recovery]") {
	Fixture f;
	runningCards(f);
	unplugged(f);
	REQUIRE(healthOf(f, "motu").state == NodeState::recovering);
	CHECK(replyText(f.host.stop("motu")) == "stop");
	CHECK(healthOf(f, "motu").state == NodeState::recovering);
	CHECK(healthOf(f, "motu").wanted == Wanted::stopped);
	f.timers.advance(1s);
	f.settle();
	newestCardsReady(f);
	CHECK(healthOf(f, "motu").state == NodeState::stopped);
	f.stopAll();
	f.settle();
}

TEST_CASE("A type's policy: none keeps a failed node failed until asked, and a cap stops after its attempts in a row",
          "[node_host][recovery]") {
	Fixture f;
	SECTION("none") {
		f.add("rec", failing(f.log, RecoveryPolicy{RecoveryPolicy::Kind::none}));
		f.blocks.events.at(0)->ready();
		f.settle();
		CHECK(healthOf(f, "rec").state == NodeState::failed);
		f.log.clear();
		f.timers.advance(10min);
		f.settle();
		CHECK(f.log.empty());
		CHECK(replyText(f.host.start("rec")) == "retry");
	}
	SECTION("a cap of two attempts") {
		f.add("rec", failing(f.log, RecoveryPolicy{RecoveryPolicy::Kind::attempts, 2}));
		f.blocks.events.at(0)->ready();
		f.settle();
		CHECK(healthOf(f, "rec").attempt == 1);
		f.timers.advance(60s);
		f.settle();
		CHECK(healthOf(f, "rec").attempt == 2);
		f.timers.advance(60s);
		f.settle();
		CHECK(healthOf(f, "rec").state == NodeState::failed);
		f.log.clear();
		f.timers.advance(10min);
		f.settle();
		CHECK(f.log.empty());
	}
	f.stopAll();
	f.settle();
}

TEST_CASE("One node's backoff never delays another's", "[node_host][recovery]") {
	Fixture f;
	f.add("a", failing(f.log));
	f.timers.advance(30s);
	f.add("b", failing(f.log));
	f.settle();
	f.log.clear();
	f.timers.advance(30s); // a's 60 s
	f.settle();
	CHECK(healthOf(f, "a").attempt == 2);
	CHECK(healthOf(f, "b").attempt == 1);
	f.timers.advance(30s); // b's 60 s
	f.settle();
	CHECK(healthOf(f, "a").attempt == 2);
	CHECK(healthOf(f, "b").attempt == 2);
	f.stopAll();
	f.settle();
}

TEST_CASE("ear.health-flapping is active once a node failed after running more than 3 times in 10 min, and inactive "
          "after a whole window at or below that",
          "[node_host][recovery]") {
	Fixture f;
	runningCards(f);
	for (int i = 0; i < 4; ++i) {
		unplugged(f);
		f.timers.advance(*healthOf(f, "motu").retryIn);
		f.settle();
		newestCardsReady(f);
	}
	REQUIRE(f.diagnostics.said.size() >= 1);
	CHECK(countOf(f.log, "diagnostic motu ear.health-flapping transitions=4 windowMs=600000") == 1);
	CHECK(std::ranges::count(f.diagnostics.details, std::string("failed after running 4 times in 10 min")) == 1);
	f.log.clear();
	f.timers.advance(9min);
	f.settle();
	CHECK(countOf(f.log, "diagnostic-ended motu ear.health-flapping  transitions=0 windowMs=600000") == 0);
	f.timers.advance(2min);
	f.settle();
	CHECK(countOf(f.log, "diagnostic-ended motu ear.health-flapping  transitions=0 windowMs=600000") == 1);
	f.stopAll();
	f.settle();
}

TEST_CASE("A node removed while flapping and while waiting says nothing more: its recovery's timers go with it",
          "[node_host][recovery]") {
	Fixture f;
	runningCards(f);
	for (int i = 0; i < 4; ++i) {
		unplugged(f);
		f.timers.advance(*healthOf(f, "motu").retryIn);
		f.settle();
		newestCardsReady(f);
	}
	REQUIRE(countOf(f.log, "diagnostic motu ear.health-flapping transitions=4 windowMs=600000") == 1);
	unplugged(f); // a wait pending too
	REQUIRE(healthOf(f, "motu").state == NodeState::recovering);
	f.host.nodeRemoved("motu");
	f.endTurn();
	f.settle();
	f.log.clear();
	f.timers.advance(11min);
	f.settle();
	CHECK(std::ranges::none_of(f.log, [](const std::string& line) { return line.find("motu") != std::string::npos; }));
	f.stopAll();
	f.settle();
}

TEST_CASE("A node removed during its wait and added again under its name starts afresh, with no wait and no count",
          "[node_host][recovery]") {
	Fixture f;
	runningCards(f);
	unplugged(f);
	REQUIRE(healthOf(f, "motu").state == NodeState::recovering);
	REQUIRE(healthOf(f, "motu").attempt == 1);
	f.host.nodeRemoved("motu");
	f.endTurn();
	f.settle();
	auto config = withCards(f.log);
	config->recovers = RecoveryPolicy{};
	f.add("motu", config);
	f.blocks.events.back()->ready();
	f.settle();
	REQUIRE(f.cards.events.size() >= 2);
	newestCardsReady(f);
	CHECK(healthOf(f, "motu").state == NodeState::running);
	CHECK(healthOf(f, "motu").attempt == 0);
	CHECK_FALSE(healthOf(f, "motu").lastFailure.has_value());
	f.log.clear();
	f.timers.advance(2s); // the old node's 1 s wait, had it been inherited
	f.settle();
	CHECK(countOf(f.log, "configure 44100") == 0); // nothing configured it again
	CHECK(healthOf(f, "motu").state == NodeState::running);
	// Its first failure after running is attempt 1 again, 1 s: no count carried over.
	unplugged(f);
	CHECK(healthOf(f, "motu").attempt == 1);
	CHECK(healthOf(f, "motu").retryIn == std::chrono::milliseconds{1000});
	f.stopAll();
	f.settle();
}

TEST_CASE("A companion that misses its readiness deadline is said ear.readiness-missed, before the failure it causes",
          "[node_host][recovery]") {
	Fixture f;
	f.add("motu", withCards(f.log));
	f.blocks.events.at(0)->ready();
	f.settle();
	f.log.clear();
	f.timers.advance(60s);
	f.settle();
	const auto said = std::ranges::find_if(
		f.log, [](const std::string& line) { return line.starts_with("diagnostic motu ear.readiness-missed"); });
	REQUIRE(said != f.log.end());
	const auto failed = std::ranges::find_if(
		f.log, [](const std::string& line) { return line.starts_with("node motu failed engine-refused"); });
	REQUIRE(failed != f.log.end());
	CHECK(said < failed);
	const auto seen = std::ranges::find_if(f.diagnostics.said,
	                                       [](const NodeDiagnostic& d) { return d.code == "ear.readiness-missed"; });
	REQUIRE(seen != f.diagnostics.said.end());
	CHECK(seen->subject == "motu.playback");
	CHECK_FALSE(seen->condition);
	f.stopAll();
	f.settle();
}
