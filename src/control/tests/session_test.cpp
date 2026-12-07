// ControlSession and ControlHub (docs/control-port.md), through the real MainLoopGateway on two
// queue executors the test runs by hand, with a scripted graph file keeper that answers each batch
// on the main loop and, like the keeper's main-loop side, DesiredGraph, NodeHost and the Reconciler,
// tells the gateway each file change and graph event first. Every fixture in test/protocol is
// replayed request by request and the session's output must equal its messages exactly.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <deque>
#include <format>
#include <span>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <memory>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/control/gestures_wire.hpp"
#include "ear/control/rpc.hpp"
#include "ear/control/session.hpp"
#include "ear/control/control_feed.hpp"
#include "ear/control/sound_cards.hpp"
#include "ear/control/status_log.hpp"
#include "ear/core/lifecycle.hpp"
#include "graph_file_fixture.hpp"

using namespace ear::control;
using nlohmann::json;
using Result = std::expected<void, ear::CommandError>;

namespace {

json fixture(const std::string& name) {
	std::ifstream file(std::string(EAR_PROTOCOL_DIR) + "/" + name + ".json");
	REQUIRE(file);
	return json::parse(file);
}

using ear::control::testing::health;

class QueueExecutor final : public ear::Executor {
public:
	explicit QueueExecutor(const QueueExecutor*& running) : running_(running) {}
	void post(std::move_only_function<void()> work) override { queue_.push_back(std::move(work)); }
	bool empty() const { return queue_.empty(); }
	void runOne() {
		auto work = std::move(queue_.front());
		queue_.pop_front();
		running_ = this;
		work();
		running_ = nullptr;
	}

private:
	const QueueExecutor*& running_;
	std::deque<std::move_only_function<void()>> queue_;
};

class Config final : public ear::NodeConfig {
public:
	explicit Config(ear::Ports ports) : ports_(std::move(ports)) {}
	const ear::Ports& ports() const override { return ports_; }
	/// Never configured in these tests: the gateway only carries the config.
	std::unique_ptr<ear::ErasedInstance> make(ear::NodeContext&) const override {
		struct Instance final : ear::ErasedInstance {
			ear::Configured configure(ear::CreateContext&) override { return ear::Configured::failed("test config"); }
		};
		return std::make_unique<Instance>();
	}

private:
	ear::Ports ports_;
};

std::string text(const ear::Route& r) { return r.from.node + ":" + r.from.port + "->" + r.to.node + ":" + r.to.port; }

/// A command as the script names it.
std::string describe(const Command& command) {
	return std::visit(
		[](const auto& c) -> std::string {
			using C = std::decay_t<decltype(c)>;
			if constexpr (std::is_same_v<C, GetGraph>) return "read";
			else if constexpr (std::is_same_v<C, GetGraphFile>) return "readFile";
			else if constexpr (std::is_same_v<C, AddNode>)
				return "addNode " + c.node.name + " " + c.node.type + " " + c.node.settings.dump() +
			           (c.node.disabled ? " disabled" : "");
			else if constexpr (std::is_same_v<C, UpdateNode>)
				return "updateNode " + c.node + " " + c.settings.dump() + (c.dropRoutes ? " dropRoutes" : "");
			else if constexpr (std::is_same_v<C, RemoveNode>) return "removeNode " + c.node;
			else if constexpr (std::is_same_v<C, AddRoute>) return "addRoute " + text(c.route);
			else if constexpr (std::is_same_v<C, RemoveRoute>) return "removeRoute " + text(c.route);
			else if constexpr (std::is_same_v<C, StartNode>) return "startNode " + c.node;
			else if constexpr (std::is_same_v<C, StopNode>) return "stopNode " + c.node;
			else if constexpr (std::is_same_v<C, RestartNode>) return "restartNode " + c.node;
			else if constexpr (std::is_same_v<C, DisableNode>) return "disableNode " + c.node;
			else if constexpr (std::is_same_v<C, EnableNode>) return "enableNode " + c.node;
			else if constexpr (std::is_same_v<C, SetNodeText>) return "setNodeText " + c.node + " " + c.version;
			else if constexpr (std::is_same_v<C, AddNodeText>) return "addNodeText " + c.version;
			else if constexpr (std::is_same_v<C, InvokeNode>)
				return "invokeNode " + c.node + " " + c.action + " " + c.args.dump();
			else if constexpr (std::is_same_v<C, SetNode>)
				return "setNode " + c.node + " " + c.settings.dump() + (c.dryRun ? " dryRun" : "") +
			           (c.dropRoutes ? " dropRoutes" : "");
			else if constexpr (std::is_same_v<C, CommitGesture>) return "commitGesture " + c.ending.gesture;
			else if constexpr (std::is_same_v<C, SetTitle>)
				return "setTitle " + c.node + " " + c.title.value_or("null");
			else if constexpr (std::is_same_v<C, SetLabel>)
				return "setLabel " + c.node + " " + c.port + " " + c.label.value_or("null");
			else {
				static_assert(std::is_same_v<C, SetGraphFile>);
				return "setGraphFile " + c.version;
			}
		},
		command);
}

/// The graph file keeper, scripted: each batch is one main-loop step. Reads answer `view` and
/// `file`; every other command must be the next one scripted, and its handler runs inside the
/// step, on the main loop, telling the gateway what the command causes and returning its result.
class ScriptedRequests final : public GraphRequests {
public:
	struct Step {
		std::string call;
		std::function<CommandResult()> handler;
	};
	std::deque<Step> script;
	std::vector<std::string> calls;
	ear::GraphView view{{{ear::SampleRate::fixed<48000>(), 256}, false, ""}, {}, {}, {}};
	GraphFile file{};
	const QueueExecutor* const* running = nullptr;
	const SnapshotStamp* stamp = nullptr; // the gateway: each read's since, filled at the read
	QueueExecutor* mainLoop = nullptr;
	int offLoop = 0;

	void submit(std::vector<Command> commands, BatchReply reply) override {
		mainLoop->post([this, commands = std::move(commands), reply = std::move(reply)]() mutable {
			std::vector<CommandResult> results;
			for (const Command& command : commands) results.push_back(run(command));
			reply(std::move(results));
		});
	}

private:
	CommandResult run(const Command& command) {
		std::string call = describe(command);
		if (*running != mainLoop) ++offLoop;
		calls.push_back(call);
		if (std::holds_alternative<GetGraph>(command)) {
			ear::GraphView read = view;
			if (stamp != nullptr) stamp->stamp(read);
			return read;
		}
		if (std::holds_alternative<GetGraphFile>(command)) return file;
		REQUIRE_FALSE(script.empty());
		Step step = std::move(script.front());
		script.pop_front();
		CHECK(step.call == call);
		return step.handler ? step.handler() : CommandResult{Result{}};
	}
};

class FakeLevels final : public ear::LevelReader {
public:
	std::vector<ear::NodeLevels> latest;
	int reads = 0;
	std::vector<ear::NodeLevels> latestLevels() override {
		++reads;
		return latest;
	}
};

/// Records what the session queues; replacing an unsent levels snapshot is the transport's job.
class RecordingOutbox final : public Outbox {
public:
	std::vector<std::string> all;    // responses, notifications and levels, in order
	std::vector<std::string> levels; // what came through sendLevels
	int sends = 0;
	void send(Message message) override {
		++sends;
		all.push_back(*message);
	}
	void sendLevels(Message message) override {
		levels.push_back(*message);
		all.push_back(*message);
	}
	std::vector<std::string> logs;                          // what came through sendLogs
	std::vector<std::move_only_function<void()>> unwritten; // each logs' written, until the test writes it
	void sendLogs(Message message, std::move_only_function<void()> written) override {
		logs.push_back(*message);
		all.push_back(*message);
		unwritten.push_back(std::move(written));
	}
	/// The transport wrote the logs it holds (control thread).
	void writeLogs() {
		auto written = std::exchange(unwritten, {});
		for (auto& each : written) each();
	}
};

struct World {
	const QueueExecutor* running = nullptr;
	QueueExecutor main{running};
	QueueExecutor control{running};
	ScriptedRequests graph;
	int clockReadings = 0; // the gateway's clock: 10 ms on at each reading, so each since is fixed by the order
	/// The gateway's steady clock, moved only by a test, so a steady stamp moved onto the wall clock (a lastFailure's
	/// t) and what is left of a wait (retryInMs) are fixed too.
	std::chrono::steady_clock::time_point steadyAt = ear::control::testing::fixtureSteady;
	MainLoopGateway gateway{main, control, graph, [this] { return ear::control::testing::reading(clockReadings++); },
	                        [this] { return steadyAt; }};
	FakeLevels levels;
	std::unique_ptr<ControlHub> hub;

	explicit World(SoundCardReads cards = {}, FeedReads feed = {}) {
		graph.running = &running;
		graph.mainLoop = &main;
		graph.stamp = &gateway;
		// The fixtures' placeholder hash (types.json holds the real one): every Graph the session sends carries it.
		onControl([&] {
			hub = std::make_unique<ControlHub>(gateway, levels,
			                                   ear::control::TypeSchemas{std::string(testing::fixtureTypeSchemaHash),
			                                                             json::array({{{"name", "white"}}})},
			                                   cards, feed);
		});
		pump();
	}
	~World() {
		onControl([&] { hub.reset(); });
	}
	/// Runs both loops until neither has work, main loop first.
	void pump() {
		while (!main.empty() || !control.empty()) {
			while (!main.empty()) main.runOne();
			while (!control.empty()) control.runOne();
		}
	}
	void onMain(std::function<void()> work) {
		main.post([work = std::move(work)] { work(); });
		pump();
	}
	void onControl(const std::function<void()>& work) {
		running = &control;
		work();
		running = nullptr;
	}
	/// A message received on the control thread; done must run once its responses are queued.
	void receive(ControlSession& session, const std::string& text, int* doneCount = nullptr) {
		onControl([&] {
			session.received(text, [doneCount] {
				if (doneCount) ++*doneCount;
			});
		});
		pump();
	}
	// The listener calls the keeper's main-loop side and the core make on the main loop.
	void fileChanged(GraphFile file, FileChangeCause cause, std::uint32_t dropped = 0) {
		gateway.graphFileChanged(GraphFileChanged{std::move(file), cause, dropped});
	}
	void nodeAdded(const ear::NodeSpec& node, ear::Ports ports) {
		gateway.nodeAdded(node, std::make_shared<Config>(std::move(ports)));
	}
	/// A health as NodeHost tells it (testing::health: the state's phase, configuring for starting).
	void state(const std::string& node, ear::NodeState now, std::optional<ear::FailureReason> reason = {}) {
		gateway.nodeChanged(health(node, now, std::move(reason)));
	}
	void told(const ear::NodeHealth& health) { gateway.nodeChanged(health); }
	void route(const ear::Route& route, ear::RouteMatch match, std::string detail = "") {
		gateway.routeChanged({route, match, std::move(detail)});
	}
};

std::vector<json> parsed(const std::vector<std::string>& texts) {
	std::vector<json> out;
	for (const auto& text : texts) out.push_back(json::parse(text));
	return out;
}

void checkMessages(const RecordingOutbox& out, const json& expected) {
	const std::vector<json> got = parsed(out.all);
	REQUIRE(got.size() == expected.size());
	for (std::size_t i = 0; i < got.size(); ++i) {
		INFO("message " << i);
		CHECK(got[i] == expected[i]);
	}
}

using ear::NodeState;
using Code = ear::FailureReason::Code;

ear::GraphView baseView() {
	ear::GraphView view{
		{{ear::SampleRate::fixed<48000>(), 256}, false, "SCHED_OTHER"}, {"card", "file", "white"}, {}, {}};
	view.nodes.push_back({{"noise", "white", json::object()},
	                      ear::Ports{{{ear::Direction::output, "noise", {"mono"}}}},
	                      health("noise", NodeState::running)});
	view.nodes.push_back({{"rec", "file", {{"path", "x.wav"}}},
	                      ear::Ports{{{ear::Direction::input, "record", {"left", "right"}}}},
	                      health("rec", NodeState::running)});
	view.routes.push_back({{{"noise", "noise.mono"}, {"rec", "record.left"}}, ear::RouteMatch::linked, ""});
	return view;
}

std::vector<std::string> requestsOf(const json& document) {
	return document["requests"].get<std::vector<std::string>>();
}

} // namespace

TEST_CASE("snapshot.json: graph.get and graph.subscribe answer with the whole graph", "[session][protocol]") {
	const json document = fixture("snapshot");
	World w;
	w.graph.view = ear::control::testing::snapshotView();
	for (ear::NodeView& node : w.graph.view.nodes) { // the gateway fills these
		node.since.reset();
		node.lastFailureAt.reset();
		node.retryLeft.reset();
	}
	w.onMain([&] { w.state("noise", NodeState::running); }); // told: the snapshot carries its since
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	for (const auto& request : requestsOf(document)) w.receive(session, request);
	checkMessages(out, document["messages"]);
	CHECK(w.graph.offLoop == 0);
}

TEST_CASE(
	"counters-changed.json: the snapshot's counters, counters.changed replacing what it names, and a change of ports "
	"keeping the node",
	"[session][protocol][counters]") {
	using ear::NamedCounts;
	using ear::NodeCounts;
	const json document = fixture("counters-changed");
	const auto requests = requestsOf(document);
	World w;
	w.graph.view = ear::GraphView{
		{{ear::SampleRate::fixed<48000>(), 256}, true, "SCHED_FIFO 88"}, {"card", "file", "white"}, {}, {}};
	const auto cardPorts = [](std::uint32_t playback) {
		return ear::Ports{{{ear::Direction::input, "play", ear::numbered(playback)}}};
	};
	w.graph.view.nodes.push_back(
		{{"desk", "card", {{"card", "MOTU"}, {"playback", 2}}}, cardPorts(2), health("desk", NodeState::running)});
	w.graph.view.nodes.push_back({{"rec", "file", {{"path", "x.wav"}}},
	                              ear::Ports{{{ear::Direction::input, "record", {"left", "right"}}}},
	                              health("rec", NodeState::running),
	                              std::nullopt,
	                              NodeCounts{.missedCycles = 33, .overruns = 2}});
	w.graph.view.counts = ear::GraphCounts{.cycles = 18750, .cutCycles = 39, .stalls = 1};
	RecordingOutbox out;
	ControlSession session(*w.hub, out);

	w.receive(session, requests[0]);
	w.onMain([&] {
		const std::vector<NamedCounts> rec{{"rec", {.missedCycles = 33, .overruns = 3}}};
		w.gateway.countersChanged({.cycles = 37500, .cutCycles = 41, .stalls = 2}, 218, rec);
	});
	w.onMain([&] {
		const std::vector<NamedCounts> two{{"desk", {.missedCycles = 12}}, {"ghost", {.missedCycles = 5}}};
		w.gateway.countersChanged({.cycles = 56250, .cutCycles = 44, .stalls = 2}, 234, two);
	});
	// The channel count changes: a reshape, the same node with the counters it has counted
	// (docs/control-port.md#changes-of-ports).
	w.graph.script.push_back({R"(updateNode desk {"card":"MOTU","playback":4})", [&] {
								  const ear::NodeChange ports{.outcome = ear::NodeOutcome::reshape,
		                                                      .keys = {"playback"},
		                                                      .oldPorts = cardPorts(2),
		                                                      .ports = cardPorts(4)};
								  w.gateway.nodeChanged({"desk", "card", {{"card", "MOTU"}, {"playback", 4}}},
		                                                std::make_shared<Config>(cardPorts(4)), ports);
								  return Result{};
							  }});
	w.receive(session, requests[1]);
	w.onMain([&] {
		const std::vector<NamedCounts> desk{{"desk", {.missedCycles = 12, .overruns = 1}}};
		w.gateway.countersChanged({.cycles = 75000, .cutCycles = 44, .stalls = 2}, 234, desk);
	});
	checkMessages(out, document["messages"]);
	CHECK(w.graph.script.empty());
}

TEST_CASE("A replace (another type), and a node added, carry zero counters", "[session][counters]") {
	World w;
	w.graph.view =
		ear::GraphView{{{ear::SampleRate::fixed<48000>(), 256}, false, "SCHED_OTHER"}, {"card", "white"}, {}, {}};
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.receive(session, R"({"jsonrpc":"2.0","id":1,"method":"graph.subscribe"})");
	w.onMain([&] {
		const ear::NodeChange type{ear::NodeOutcome::restart, {}};
		w.gateway.nodeReplacing("x", type);
		w.gateway.nodeReplaced({"x", "white", json::object()},
		                       std::make_shared<Config>(ear::Ports{{{ear::Direction::output, "noise", {"mono"}}}}),
		                       type);
		w.nodeAdded({"y", "white", json::object()}, ear::Ports{{{ear::Direction::output, "noise", {"mono"}}}});
	});
	const std::vector<json> got = parsed(out.all);
	REQUIRE(got.size() == 4); // the snapshot, node.removed, node.added x, node.added y
	const json zero = json::parse(R"({"missedCycles":0,"overruns":0,"repositions":0,"driverChanges":0})");
	CHECK(got[2]["params"]["counters"] == zero);
	CHECK(got[3]["params"]["counters"] == zero);
}

TEST_CASE("edits.json: each change's notification comes before its statuses and the response", "[session][protocol]") {
	const json document = fixture("edits");
	const auto requests = requestsOf(document);
	World w;
	w.graph.view = baseView();
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	const ear::Route n2ToRecFr{{"n2", "noise.mono"}, {"rec", "record.right"}};
	const ear::Route n2ToTapeFl{{"n2", "noise.mono"}, {"tape", "record.left"}};
	const ear::Route noiseToRecFl{{"noise", "noise.mono"}, {"rec", "record.left"}};

	w.receive(session, requests[0]);

	w.graph.script.push_back({R"(addNode n2 white {})", [&] {
								  w.nodeAdded({"n2", "white", json::object()},
		                                      ear::Ports{{{ear::Direction::output, "noise", {"mono"}}}});
								  w.state("n2", NodeState::starting);
								  return Result{};
							  }});
	w.receive(session, requests[1]);
	w.onMain([&] { w.state("n2", NodeState::running); });

	w.graph.script.push_back({"addRoute n2:noise.mono->rec:record.right", [&] {
								  w.gateway.routeAdded(n2ToRecFr);
								  w.route(n2ToRecFr, ear::RouteMatch::pending);
								  return Result{};
							  }});
	w.receive(session, requests[2]);
	w.onMain([&] { w.route(n2ToRecFr, ear::RouteMatch::linked); });

	w.graph.script.push_back(
		{R"(addNode tape file {"path":"nope/t.wav"})", [&] {
			 w.nodeAdded({"tape", "file", {{"path", "nope/t.wav"}}},
		                 ear::Ports{{{ear::Direction::input, "record", {"left", "right"}}}});
			 w.state("tape", NodeState::starting);
			 w.state("tape", NodeState::failed,
		             ear::FailureReason{Code::startFailed, "cannot open nope/t.wav: No such file or directory"});
			 return Result{};
		 }});
	w.receive(session, requests[3]);

	w.graph.script.push_back({"addRoute n2:noise.mono->tape:record.left", [&] {
								  w.gateway.routeAdded(n2ToTapeFl);
								  w.route(n2ToTapeFl, ear::RouteMatch::pending);
								  return Result{};
							  }});
	w.receive(session, requests[4]);
	w.onMain(
		[&] { w.route(n2ToTapeFl, ear::RouteMatch::refused, "the engine removed the link before it was active"); });

	w.graph.script.push_back({R"(updateNode rec {"path":"y.wav"})", [&] {
								  w.gateway.nodeChanged({"rec", "file", {{"path", "y.wav"}}},
		                                                std::make_shared<Config>(ear::Ports{
															{{ear::Direction::input, "record", {"left", "right"}}}}),
		                                                ear::NodeChange{ear::NodeOutcome::restart, {"path"}});
								  using Kind = ear::NodeCause::Kind;
								  auto stopping = health("rec", NodeState::stopping);
								  stopping.cause = ear::NodeCause{Kind::restarting, Kind::settings, {"path"}};
								  w.told(stopping);
								  auto configuring = health("rec", NodeState::starting);
								  configuring.cause = ear::NodeCause{Kind::settings, std::nullopt, {"path"}};
								  w.told(configuring);
								  return Result{};
							  }});
	w.receive(session, requests[5]);
	w.onMain([&] { w.state("rec", NodeState::running); });

	w.graph.script.push_back({"removeRoute n2:noise.mono->rec:record.right", [&] {
								  w.gateway.routeRemoved(n2ToRecFr);
								  return Result{};
							  }});
	w.receive(session, requests[6]);

	w.graph.script.push_back({"removeNode noise", [&] {
								  w.gateway.routeRemoved(noiseToRecFl);
								  w.gateway.nodeRemoved("noise");
								  auto stopping = health("noise", NodeState::stopping);
								  stopping.cause = ear::NodeCause{ear::NodeCause::Kind::removing, std::nullopt, {}};
								  w.told(stopping);
								  return Result{};
							  }});
	w.receive(session, requests[7]);
	w.onMain([&] {
		w.gateway.nodeGone("noise", 0);
		w.state("ghost", NodeState::running);
	});

	checkMessages(out, document["messages"]);
	CHECK(w.graph.script.empty());
	CHECK(w.graph.offLoop == 0);
}

TEST_CASE("errors.json: refusals, stopping and envelope errors", "[session][protocol]") {
	const json document = fixture("errors");
	World w;
	w.graph.view = baseView();
	const std::vector<std::pair<std::string, ear::CommandError>> refusals{
		{"addNode a.b white {}", ear::InvalidName{"a.b"}},
		{"addNode pinky pink {}", ear::UnknownNodeType{"pink"}},
		{"addNode tape file {}", ear::InvalidSettings{"tape", "path: missing", "path"}},
		{R"(addNode noise file {"path":"z.wav"})", ear::DuplicateNode{"noise"}},
		{"updateNode ghost {}", ear::UnknownNode{"ghost"}},
		{"removeNode ghost", ear::UnknownNode{"ghost"}},
		{"addRoute noise:noise.mono->rec:FX", ear::UnknownPort{{"rec", "FX"}}},
		{"addRoute rec:record.left->noise:noise.mono",
	     ear::WrongDirection{{{"rec", "record.left"}, {"noise", "noise.mono"}}}},
		{"removeRoute noise:noise.mono->rec:record.right",
	     ear::UnknownRoute{{{"noise", "noise.mono"}, {"rec", "record.right"}}}},
		{"addNode n3 white {}", ear::Stopping{}},
	};
	for (const auto& [call, error] : refusals)
		w.graph.script.push_back({call, [error] { return Result(std::unexpected(error)); }});
	// The lifecycle's refusals (docs/control-port.md#error-codes), then one more while stopping.
	const auto refused = [](CommandResult result) { return [result] { return result; }; };
	w.graph.script.push_back({"startNode porch", refused(ControlRefusal{NodeDisabled{"porch"}})});
	w.graph.script.push_back(
		{"restartNode desk", refused(ControlRefusal{NotRestartable{"desk", NotRestartable::Reason::blockLost}})});
	w.graph.script.push_back(
		{"restartNode fpp", refused(ControlRefusal{NotRestartable{"fpp", NotRestartable::Reason::notStarted}})});
	w.graph.script.push_back({"stopNode ghost", refused(Result(std::unexpected(ear::UnknownNode{"ghost"})))});
	// A change of ports stranding a route (docs/control-port.md#changes-of-ports).
	w.graph.script.push_back(
		{R"(updateNode desk {"card":"MOTU","playback":1})",
	     refused(ControlRefusal{PortsInUse{"desk", {"play.2"}, {{{"kitchen", "from.left"}, {"desk", "play.2"}}}}})});
	w.graph.script.push_back({"startNode noise", refused(Result(std::unexpected(ear::Stopping{})))});
	// The actions' refusals (docs/control-port.md#actions).
	w.graph.script.push_back({"invokeNode amp forget null", refused(ControlRefusal{UnknownAction{"amp", "forget"}})});
	w.graph.script.push_back(
		{R"(invokeNode amp add {"amount":12})",
	     refused(ControlRefusal{InvalidArgs{"amp", "add", "amount: must be a whole number, 1-10", "amount"}})});
	w.graph.script.push_back(
		{"invokeNode amp reset-clip null", refused(ControlRefusal{NotRunning{"amp", ear::NodePhase::stopped}})});
	w.graph.script.push_back({R"(invokeNode amp add {"amount":2})", refused(ControlRefusal{Restarted{"amp"}})});
	w.graph.script.push_back({R"(invokeNode amp add {"amount":3})",
	                          refused(ControlRefusal{ActionFailed{"amp", "add", "the count is full"}})});
	w.graph.script.push_back(
		{R"(invokeNode amp add {"amount":4})", refused(ControlRefusal{ActionTimeout{"amp", "add"}})});
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	for (const auto& request : requestsOf(document)) w.receive(session, request);
	checkMessages(out, document["messages"]);
	CHECK(w.graph.script.empty());
}

TEST_CASE("actions.json: node.invoke's answers, a batch's reply holding its action's, and every refusal",
          "[session][protocol][actions]") {
	const json document = fixture("actions");
	World w;
	w.graph.view = baseView();
	const auto answer = [](CommandResult result) { return [result] { return result; }; };
	const CommandResult done = Result{};
	w.graph.script.push_back({"invokeNode amp reset-clip null", answer(done)});
	w.graph.script.push_back({R"(invokeNode amp add {"amount":3})", answer(done)});
	w.graph.script.push_back(
		{"invokeNode amp reset-clip null", answer(ControlRefusal{NotRunning{"amp", ear::NodePhase::stopped}})});
	w.graph.script.push_back({R"(invokeNode amp add {"amount":1})", answer(done)});
	w.graph.script.push_back({R"(invokeNode amp add {"amount":5})", answer(done)});
	w.graph.script.push_back(
		{"invokeNode ghost reset-clip null", answer(Result(std::unexpected(ear::UnknownNode{"ghost"})))});
	w.graph.script.push_back({"invokeNode amp forget null", answer(ControlRefusal{UnknownAction{"amp", "forget"}})});
	w.graph.script.push_back(
		{R"(invokeNode amp add {"amount":12})",
	     answer(ControlRefusal{InvalidArgs{"amp", "add", "amount: must be a whole number, 1-10", "amount"}})});
	w.graph.script.push_back(
		{"invokeNode amp reset-clip null", answer(ControlRefusal{NotRunning{"amp", ear::NodePhase::stopped}})});
	w.graph.script.push_back({R"(invokeNode amp add {"amount":2})", answer(ControlRefusal{Restarted{"amp"}})});
	w.graph.script.push_back({R"(invokeNode amp add {"amount":3})",
	                          answer(ControlRefusal{ActionFailed{"amp", "add", "the count is full"}})});
	w.graph.script.push_back(
		{R"(invokeNode amp add {"amount":4})", answer(ControlRefusal{ActionTimeout{"amp", "add"}})});
	w.graph.script.push_back({"invokeNode amp reset-clip null", answer(Result(std::unexpected(ear::Stopping{})))});
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	for (const auto& request : requestsOf(document)) w.receive(session, request);
	checkMessages(out, document["messages"]);
	CHECK(w.graph.script.empty());
}

namespace {

/// A health at `phase` (its state the phase's colour), with what is wanted.
ear::NodeHealth at(const std::string& node, ear::NodePhase phase, ear::Wanted wanted = ear::Wanted::running) {
	ear::NodeHealth h{node};
	h.phase = phase;
	h.state = ear::stateOf(phase);
	h.wanted = wanted;
	return h;
}

ear::NodeHealth because(ear::NodeHealth h, ear::NodeCause::Kind kind,
                        std::optional<ear::NodeCause::Kind> restart = std::nullopt,
                        std::vector<std::string> keys = {}) {
	h.cause = ear::NodeCause{kind, restart, std::move(keys)};
	return h;
}

ear::NodeHealth failedWith(ear::NodeHealth h, ear::FailureReason reason) {
	h.reason = std::move(reason);
	return h;
}

ear::NodeHealth waiting(ear::NodeHealth h, ear::WaitingFor::Kind kind, std::string name) {
	h.waitingFor = {{kind, std::move(name)}};
	return h;
}

} // namespace

TEST_CASE("lifecycle.json: a node's whole life, each health change one node.state, every reply after the node.state "
          "its request caused",
          "[session][protocol][lifecycle]") {
	using ear::NodePhase;
	using ear::Wanted;
	using Kind = ear::NodeCause::Kind;
	using Lifecycle = std::expected<void, ear::CommandError>;
	const json document = fixture("lifecycle");
	const auto requests = requestsOf(document);
	REQUIRE(requests.size() == 33);
	World w;
	const ear::Ports card2{{{ear::Direction::input, "play", {"1", "2"}}}};
	const ear::Ports noisePorts{{{ear::Direction::output, "noise", {"mono"}}}};
	const ear::Ports recPorts{{{ear::Direction::input, "record", {"left", "right"}}}};
	const ear::Ports rtpPorts{{{ear::Direction::output, "stream", {"1", "2"}}}};
	const json deskSettings = {{"card", "MOTU"}, {"playback", 2}};
	const json porchSettings = {{"card", "USB2"}, {"playback", 2}};
	const ear::FailureReason cannotOpen{Code::startFailed, "cannot open nope/t.wav: No such file or directory"};
	w.graph.view = ear::GraphView{
		{{ear::SampleRate::fixed<48000>(), 256}, false, "SCHED_OTHER"}, {"card", "file", "rtp", "white"}, {}, {}};
	w.graph.view.nodes.push_back({{"desk", "card", deskSettings}, card2, at("desk", NodePhase::running)});
	w.graph.view.nodes.push_back({{"porch", "card", porchSettings}, card2, at("porch", NodePhase::running)});
	w.onMain([&] { // both running before the client subscribes: the snapshot carries their since
		w.told(at("desk", NodePhase::running));
		w.told(at("porch", NodePhase::running));
	});
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	const auto applied = [](AppliedKind kind) { return [kind]() -> CommandResult { return Applied{kind}; }; };
	const auto refused = [](CommandResult result) { return [result] { return result; }; };

	w.receive(session, requests[0]); // graph.subscribe

	// A normal start: added (node.added), configuring, configured, starting, then running after the reply.
	w.graph.script.push_back({"addNode noise white {}", [&]() -> CommandResult {
								  w.nodeAdded({"noise", "white", json::object()}, noisePorts);
								  w.told(at("noise", NodePhase::added)); // what node.added said: nothing sent
								  w.told(at("noise", NodePhase::configuring));
								  w.told(at("noise", NodePhase::configured));
								  w.told(at("noise", NodePhase::starting));
								  return Lifecycle{};
							  }});
	w.receive(session, requests[1]);
	w.onMain([&] { w.told(at("noise", NodePhase::running)); });

	// A stop and a start: no file, no node.updated.
	w.graph.script.push_back({"stopNode noise", [&]() -> CommandResult {
								  w.told(because(at("noise", NodePhase::stopping, Wanted::stopped), Kind::stop));
								  return Applied{AppliedKind::stop};
							  }});
	w.receive(session, requests[2]);
	w.onMain([&] { w.told(at("noise", NodePhase::stopped, Wanted::stopped)); });
	w.graph.script.push_back({"startNode noise", [&]() -> CommandResult {
								  w.told(at("noise", NodePhase::starting));
								  return Applied{AppliedKind::start};
							  }});
	w.receive(session, requests[3]);
	w.onMain([&] { w.told(at("noise", NodePhase::running)); });

	// A restart: stopping (restarting, action), the reply, then configuring (action) to running.
	w.graph.script.push_back({"restartNode desk", [&]() -> CommandResult {
								  w.told(because(at("desk", NodePhase::stopping), Kind::restarting, Kind::action));
								  return Applied{AppliedKind::restart};
							  }});
	w.receive(session, requests[4]);
	w.onMain([&] {
		w.told(because(at("desk", NodePhase::configuring), Kind::action));
		w.told(at("desk", NodePhase::configured));
		w.told(at("desk", NodePhase::starting));
		w.told(at("desk", NodePhase::running));
	});

	// A disable: node.updated with applied and disabled, stopping (disabling), the reply, then disabled.
	ear::NodeSpec porchDisabled{"porch", "card", porchSettings};
	porchDisabled.disabled = true;
	w.graph.script.push_back({"disableNode porch", [&]() -> CommandResult {
								  w.gateway.nodeChanged(porchDisabled, std::make_shared<Config>(card2),
		                                                ear::NodeChange{ear::NodeOutcome::disable, {}});
								  w.told(because(at("porch", NodePhase::stopping, Wanted::disabled), Kind::disabling));
								  return Applied{AppliedKind::disable};
							  }});
	w.receive(session, requests[5]);
	w.onMain([&] { w.told(at("porch", NodePhase::disabled, Wanted::disabled)); });
	w.graph.script.push_back({"startNode porch", refused(ControlRefusal{NodeDisabled{"porch"}})});
	w.receive(session, requests[6]);

	// An enable: node.updated (no disabled), configuring (enabling), the reply, then to running.
	w.graph.script.push_back({"enableNode porch", [&]() -> CommandResult {
								  w.gateway.nodeChanged({"porch", "card", porchSettings},
		                                                std::make_shared<Config>(card2),
		                                                ear::NodeChange{ear::NodeOutcome::enable, {}});
								  w.told(because(at("porch", NodePhase::configuring), Kind::enabling));
								  return Applied{AppliedKind::enable};
							  }});
	w.receive(session, requests[7]);
	w.onMain([&] {
		w.told(at("porch", NodePhase::configured));
		w.told(at("porch", NodePhase::starting));
		w.told(at("porch", NodePhase::running));
	});

	// A node configured while stopped rests stopped again; then a start.
	w.graph.script.push_back({"stopNode porch", [&]() -> CommandResult {
								  w.told(because(at("porch", NodePhase::stopping, Wanted::stopped), Kind::stop));
								  return Applied{AppliedKind::stop};
							  }});
	w.receive(session, requests[8]);
	w.onMain([&] { w.told(at("porch", NodePhase::stopped, Wanted::stopped)); });
	const json usb3 = {{"card", "USB3"}, {"playback", 2}};
	w.graph.script.push_back({R"(updateNode porch {"card":"USB3","playback":2})", [&]() -> CommandResult {
								  w.gateway.nodeChanged({"porch", "card", usb3}, std::make_shared<Config>(card2),
		                                                ear::NodeChange{ear::NodeOutcome::restart, {"card"}});
								  w.told(because(at("porch", NodePhase::stopping, Wanted::stopped), Kind::restarting,
		                                         Kind::settings, {"card"}));
								  return Lifecycle{};
							  }});
	w.receive(session, requests[9]);
	w.onMain([&] {
		w.told(because(at("porch", NodePhase::configuring, Wanted::stopped), Kind::settings, std::nullopt, {"card"}));
		w.told(at("porch", NodePhase::configured, Wanted::stopped));
		w.told(at("porch", NodePhase::stopped, Wanted::stopped));
	});
	w.graph.script.push_back({"startNode porch", [&]() -> CommandResult {
								  w.told(at("porch", NodePhase::starting));
								  return Applied{AppliedKind::start};
							  }});
	w.receive(session, requests[10]);
	w.onMain([&] { w.told(at("porch", NodePhase::running)); });

	// A node added disabled: node.added says disabled, and its first node.state says it again (a protocol 0 client).
	ear::NodeSpec quiet{"quiet", "white", json::object()};
	quiet.disabled = true;
	w.graph.script.push_back({"addNode quiet white {} disabled", [&]() -> CommandResult {
								  w.gateway.nodeAdded(quiet, std::make_shared<Config>(noisePorts));
								  w.told(at("quiet", NodePhase::disabled, Wanted::disabled));
								  return Lifecycle{};
							  }});
	w.receive(session, requests[11]);

	// A failed node: stopped (one node.state, wanted stopped), retried by start and by restart.
	w.graph.script.push_back({R"(addNode tape file {"path":"nope/t.wav"})", [&]() -> CommandResult {
								  w.nodeAdded({"tape", "file", {{"path", "nope/t.wav"}}}, recPorts);
								  w.told(at("tape", NodePhase::configuring));
								  w.told(failedWith(at("tape", NodePhase::failed), cannotOpen));
								  return Lifecycle{};
							  }});
	w.receive(session, requests[12]);
	w.graph.script.push_back({"stopNode tape", [&]() -> CommandResult {
								  w.told(failedWith(at("tape", NodePhase::failed, Wanted::stopped), cannotOpen));
								  return Applied{AppliedKind::stop};
							  }});
	w.receive(session, requests[13]);
	w.graph.script.push_back({"startNode tape", [&]() -> CommandResult {
								  w.told(because(at("tape", NodePhase::configuring), Kind::retry));
								  return Applied{AppliedKind::retry};
							  }});
	w.receive(session, requests[14]);
	w.onMain([&] { w.told(failedWith(at("tape", NodePhase::failed), cannotOpen)); });
	w.graph.script.push_back({"restartNode tape", [&]() -> CommandResult {
								  w.told(because(at("tape", NodePhase::configuring), Kind::retry));
								  return Applied{AppliedKind::retry};
							  }});
	w.receive(session, requests[15]);
	w.onMain([&] { w.told(failedWith(at("tape", NodePhase::failed), cannotOpen)); });

	// A restart during a restart: unchanged.
	w.graph.script.push_back({"restartNode desk", [&]() -> CommandResult {
								  w.told(because(at("desk", NodePhase::stopping), Kind::restarting, Kind::action));
								  return Applied{AppliedKind::restart};
							  }});
	w.graph.script.push_back({"restartNode desk", applied(AppliedKind::unchanged)});
	w.receive(session, requests[16]);
	// The card's block is lost: failed, blockLost; neither a restart nor a start brings it back.
	const ear::FailureReason blockGone{Code::engineRefused, "the engine removed the block"};
	w.onMain([&] {
		auto lost = failedWith(at("desk", NodePhase::failed), blockGone);
		lost.blockLost = true;
		w.told(lost);
	});
	w.graph.script.push_back(
		{"restartNode desk", refused(ControlRefusal{NotRestartable{"desk", NotRestartable::Reason::blockLost}})});
	w.receive(session, requests[17]);
	w.graph.script.push_back(
		{"startNode desk", refused(ControlRefusal{NotRestartable{"desk", NotRestartable::Reason::blockLost}})});
	w.receive(session, requests[18]);

	// A name added back waits for its older node, and cannot restart before it was started.
	w.graph.script.push_back({"removeNode tape", [&]() -> CommandResult {
								  w.gateway.nodeRemoved("tape");
								  w.told(because(at("tape", NodePhase::stopping), Kind::removing));
								  return Lifecycle{};
							  }});
	w.receive(session, requests[19]);
	w.graph.script.push_back({R"(addNode tape file {"path":"t.wav"})", [&]() -> CommandResult {
								  w.nodeAdded({"tape", "file", {{"path", "t.wav"}}}, recPorts); // the older one is
								  w.told(at("tape", NodePhase::added)); // superseded: the gateway hears none of it
								  return Lifecycle{};
							  }});
	w.receive(session, requests[20]);
	w.onMain([&] { w.told(waiting(at("tape", NodePhase::added), ear::WaitingFor::Kind::olderNode, "tape")); });
	w.graph.script.push_back(
		{"restartNode tape", refused(ControlRefusal{NotRestartable{"tape", NotRestartable::Reason::notStarted}})});
	w.receive(session, requests[21]);
	w.onMain([&] {
		w.told(at("tape", NodePhase::configuring));
		w.told(at("tape", NodePhase::configured));
		w.told(at("tape", NodePhase::starting));
		w.told(at("tape", NodePhase::running));
	});

	// A removal: node.removed at the commit, then stopping, node.stopped and node.gone, which the client ignores.
	w.graph.script.push_back({"removeNode noise", [&]() -> CommandResult {
								  w.gateway.nodeRemoved("noise");
								  w.told(because(at("noise", NodePhase::stopping), Kind::removing));
								  return Lifecycle{};
							  }});
	w.receive(session, requests[22]);
	w.onMain([&] { w.gateway.nodeGone("noise", 0); });
	w.graph.script.push_back({"restartNode quiet", refused(ControlRefusal{NodeDisabled{"quiet"}})});
	w.receive(session, requests[23]);

	// A stop while configuring: one node.state, the same phase, wanted stopped; it rests stopped once configured.
	const json fppSettings = {{"address", "0.0.0.0"}, {"port", 5004}, {"format", "L24"}, {"channels", 2}};
	w.graph.script.push_back(
		{R"(addNode fpp rtp {"address":"0.0.0.0","channels":2,"format":"L24","port":5004})", [&]() -> CommandResult {
			 w.nodeAdded({"fpp", "rtp", fppSettings}, rtpPorts);
			 w.told(at("fpp", NodePhase::configuring));
			 return Lifecycle{};
		 }});
	w.receive(session, requests[24]);
	w.onMain([&] { w.told(waiting(at("fpp", NodePhase::configuring), ear::WaitingFor::Kind::companion, "fpp.rtp")); });
	w.graph.script.push_back({"stopNode fpp", [&]() -> CommandResult {
								  w.told(waiting(at("fpp", NodePhase::configuring, Wanted::stopped),
		                                         ear::WaitingFor::Kind::companion, "fpp.rtp"));
								  return Applied{AppliedKind::stop};
							  }});
	w.receive(session, requests[25]);
	// Its companion ready, it waits for its program (named by the program), the last of its readiness steps.
	w.onMain([&] {
		w.told(waiting(at("fpp", NodePhase::configuring, Wanted::stopped), ear::WaitingFor::Kind::program, "helper"));
	});
	w.onMain([&] {
		w.told(at("fpp", NodePhase::configured, Wanted::stopped));
		w.told(at("fpp", NodePhase::stopped, Wanted::stopped));
	});

	// Changes in place: node.updated (reconfigure), reconfiguring with its keys, the reply; from stopped it ends
	// stopped, from running running; a newer change during the commit is next, then a fresh change, which falls back.
	const auto rtpAt = [&](int port, const char* format) {
		return json{{"address", "0.0.0.0"}, {"channels", 2}, {"format", format}, {"port", port}};
	};
	const auto changing = [](ear::NodeHealth h, std::vector<std::string> keys, std::vector<std::string> next = {}) {
		h.keys = std::move(keys);
		h.next = std::move(next);
		return h;
	};
	const auto inPlace = [&](int port, const char* format, std::vector<std::string> keys, ear::NodeHealth told) {
		const json settings = rtpAt(port, format);
		w.graph.script.push_back(
			{"updateNode fpp " + settings.dump(), [&w, settings, keys, told, rtpPorts]() -> CommandResult {
				 w.gateway.nodeChanged({"fpp", "rtp", settings}, std::make_shared<Config>(rtpPorts),
			                           ear::NodeChange{ear::NodeOutcome::reconfigure, keys});
				 w.told(told);
				 return Lifecycle{};
			 }});
	};
	inPlace(5006, "L24", {"port"}, changing(at("fpp", NodePhase::reconfiguring, Wanted::stopped), {"port"}));
	w.receive(session, requests[26]);
	w.onMain([&] { w.told(at("fpp", NodePhase::stopped, Wanted::stopped)); });
	w.graph.script.push_back({"startNode fpp", [&]() -> CommandResult {
								  w.told(at("fpp", NodePhase::starting));
								  return Applied{AppliedKind::start};
							  }});
	w.receive(session, requests[27]);
	w.onMain([&] { w.told(at("fpp", NodePhase::running)); });
	inPlace(5008, "L24", {"port"}, changing(at("fpp", NodePhase::reconfiguring), {"port"}));
	w.receive(session, requests[28]);
	inPlace(5008, "L16", {"format"}, changing(at("fpp", NodePhase::reconfiguring), {"port"}, {"format"}));
	w.receive(session, requests[29]);
	w.onMain([&] {
		w.told(changing(at("fpp", NodePhase::reconfiguring), {"format"}));
		const ear::NodeCause fellBack{
			Kind::fellBack, std::nullopt, {"format"}, ear::NodeCause::FellBack::deadline, "deadline 10s passed"};
		ear::NodeCause restarting = fellBack;
		restarting.kind = Kind::restarting;
		restarting.restart = Kind::fellBack;
		auto stopping = at("fpp", NodePhase::stopping);
		stopping.cause = restarting;
		w.told(stopping);
		auto configuring = at("fpp", NodePhase::configuring);
		configuring.cause = fellBack;
		w.told(configuring);
		w.told(at("fpp", NodePhase::configured));
		w.told(at("fpp", NodePhase::starting));
		w.told(at("fpp", NodePhase::running));
	});

	// A change of ports (docs/control-port.md#changes-of-ports): the same node, its ports redrawn, restarted with the
	// cause reshape.
	const ear::Ports card3{{{ear::Direction::input, "play", {"1", "2", "3"}}}};
	const json porch3 = {{"card", "USB3"}, {"playback", 3}};
	w.graph.script.push_back({"updateNode porch " + porch3.dump(), [&]() -> CommandResult {
								  w.gateway.nodeChanged({"porch", "card", porch3}, std::make_shared<Config>(card3),
		                                                ear::NodeChange{.outcome = ear::NodeOutcome::reshape,
		                                                                .keys = {"playback"},
		                                                                .oldPorts = card2,
		                                                                .ports = card3});
								  ear::NodeCause reshape{Kind::reshape, std::nullopt, {"playback"}};
								  reshape.ports = ear::portsMoved(card2, card3);
								  ear::NodeCause restarting = reshape;
								  restarting.kind = Kind::restarting;
								  restarting.restart = Kind::reshape;
								  auto stopping = at("porch", NodePhase::stopping);
								  stopping.cause = restarting;
								  w.told(stopping);
								  return Lifecycle{};
							  }});
	w.receive(session, requests[30]);
	w.onMain([&] {
		ear::NodeCause reshape{Kind::reshape, std::nullopt, {"playback"}};
		reshape.ports = ear::portsMoved(card2, card3);
		auto configuring = at("porch", NodePhase::configuring);
		configuring.cause = reshape;
		w.told(configuring);
		w.told(at("porch", NodePhase::configured));
		w.told(at("porch", NodePhase::starting));
		w.told(at("porch", NodePhase::running));
	});

	// Recovery (feature recovery, docs/control-port.md#node-health): a node that fails before it rested is recovering,
	// its attempt and wait with the failure it keeps as reason; the wait ends in configuring with the cause recovery,
	// which fails again; node.start skips the wait (retry) and the node runs, its lastFailure kept. Each failure's t is
	// the gateway's steady stamp moved onto its wall clock when the failure is first told.
	const ear::Ports dropPorts{{{ear::Direction::input, "record", {"left", "right"}}}};
	const ear::FailureReason cannotOpenU{Code::startFailed, "cannot open nope/u.wav: No such file or directory"};
	// Each failure is stamped when it is heard, on the steady clock, a moment before ear tells its failed phase, so its t
	// falls at or before that phase's since, as in ear (the gateway moves the stamp back from its own later reading).
	const auto withFailure = [](ear::NodeHealth h, const ear::FailureReason& failure,
	                            std::chrono::steady_clock::time_point heard) {
		h.lastFailure = ear::NodeHealth::LastFailure{failure, heard};
		return h;
	};
	const auto recovering = [&](std::uint32_t attempt, std::chrono::steady_clock::time_point heard) {
		auto h = withFailure(failedWith(at("drop", NodePhase::recovering), cannotOpenU), cannotOpenU, heard);
		h.attempt = attempt;
		h.retryIn = std::chrono::seconds(60);
		h.retryAt = w.steadyAt + std::chrono::seconds(60); // its wait begins as it is told
		return h;
	};
	const auto firstHeard = w.steadyAt - std::chrono::milliseconds(20);
	const auto secondHeard = w.steadyAt + std::chrono::seconds(61); // after the first wait ended
	w.graph.script.push_back({"addNode drop file " + json{{"path", "nope/u.wav"}}.dump(), [&]() -> CommandResult {
								  w.nodeAdded({"drop", "file", {{"path", "nope/u.wav"}}}, dropPorts);
								  w.told(at("drop", NodePhase::added));
								  w.told(at("drop", NodePhase::configuring));
								  return Lifecycle{};
							  }});
	w.receive(session, requests[31]);
	w.onMain([&] {
		w.told(withFailure(failedWith(at("drop", NodePhase::failed), cannotOpenU), cannotOpenU, firstHeard));
		w.told(recovering(1, firstHeard));
	});
	w.onMain([&] { // the wait ended: attempt 1, which fails again
		ear::NodeCause recovery{Kind::recovery, std::nullopt, {}};
		recovery.attempt = 1;
		w.steadyAt = secondHeard + std::chrono::milliseconds(20);
		auto configuring = withFailure(at("drop", NodePhase::configuring), cannotOpenU, firstHeard);
		configuring.cause = recovery;
		w.told(configuring);
		w.told(withFailure(failedWith(at("drop", NodePhase::failed), cannotOpenU), cannotOpenU, secondHeard));
		w.told(recovering(2, secondHeard));
	});
	w.graph.script.push_back(
		{"startNode drop", [&]() -> CommandResult {
			 w.told(because(withFailure(at("drop", NodePhase::configuring), cannotOpenU, secondHeard), Kind::retry));
			 return Applied{AppliedKind::retry};
		 }});
	w.receive(session, requests[32]);
	w.onMain([&] {
		w.told(withFailure(at("drop", NodePhase::configured), cannotOpenU, secondHeard));
		w.told(withFailure(at("drop", NodePhase::starting), cannotOpenU, secondHeard));
		w.told(withFailure(at("drop", NodePhase::running), cannotOpenU, secondHeard));
	});

	checkMessages(out, document["messages"]);
	CHECK(w.graph.script.empty());
	CHECK(w.graph.offLoop == 0);
}

TEST_CASE("A snapshot read before a verb in the same batch carries the since of the phase it read",
          "[session][lifecycle]") {
	World w;
	w.graph.view = baseView();
	w.onMain([&] { w.state("noise", NodeState::running); }); // since: reading 0
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.graph.script.push_back({"stopNode noise", [&]() -> CommandResult {
								  auto stopping = health("noise", NodeState::stopping);
								  stopping.cause = ear::NodeCause{ear::NodeCause::Kind::stop, std::nullopt, {}};
								  stopping.wanted = ear::Wanted::stopped;
								  w.told(stopping); // since: reading 1
								  return Applied{AppliedKind::stop};
							  }});
	w.receive(session, R"([{"jsonrpc":"2.0","id":1,"method":"graph.get"},
	                       {"jsonrpc":"2.0","id":2,"method":"node.stop","params":{"name":"noise"}}])");
	REQUIRE(out.all.size() == 1);
	const json batch = json::parse(out.all[0]);
	REQUIRE(batch.size() == 2);
	const json& noise = batch[0]["result"]["nodes"][0];
	CHECK(noise["phase"] == "running");
	CHECK(noise["since"] == "2026-11-09T10:00:00.000000Z");
	CHECK(batch[1]["result"] == json{{"applied", "stop"}});
}

TEST_CASE("levels.json: levels.subscribe, then complete snapshots", "[session][levels][protocol]") {
	const json document = fixture("levels");
	World w;
	w.graph.view = baseView();
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	for (const auto& request : requestsOf(document)) w.receive(session, request);
	w.levels.latest = {{"noise", 1600, {{"noise.mono", {0.99981F, 0.57712F}}}},
	                   {"rec", 1600, {{"record.left", {0.99978F, 0.57709F}}, {"record.right", {0.0F, 0.0F}}}}};
	w.onControl([&] { w.hub->levelsPublished(); });
	w.levels.latest = {{"rec", 3200, {{"record.left", {0.9991F, 0.5779F}}, {"record.right", {0.0F, 0.0F}}}}};
	w.onControl([&] { w.hub->levelsPublished(); });
	// The test type rows's probe: both meters read in one window, then none once it stopped.
	const ear::NodeLevels rec{"rec", 4800, {{"record.left", {0.9991F, 0.5779F}}, {"record.right", {0.0F, 0.0F}}}};
	w.levels.latest = {{"probe",
	                    4800,
	                    {{"out.mono", {0.5F, 0.35362F}}},
	                    {{"reduction", ear::MeterKind::reduction, 4.2F}, {"open", ear::MeterKind::light, 1.0F}}},
	                   rec};
	w.onControl([&] { w.hub->levelsPublished(); });
	w.levels.latest = {{"probe", 6400, {{"out.mono", {0.0F, 0.0F}}}}, rec};
	w.onControl([&] { w.hub->levelsPublished(); });
	checkMessages(out, document["messages"]);
	CHECK(out.levels.size() == 4);
}

TEST_CASE("graph-file.json: file changes come before the events they cause, and both before the response",
          "[session][protocol][graph-file]") {
	namespace fx = ear::control::testing;
	using ear::NodeState;
	using Code = ear::FailureReason::Code;
	const json document = fixture("graph-file");
	const auto requests = requestsOf(document);
	REQUIRE(requests.size() == 15);
	const fx::Texts t;
	const ear::Ports card2{{{ear::Direction::input, "play", {"1", "2"}}}};
	const ear::Ports card4{{{ear::Direction::input, "play", ear::numbered(4)}}};
	const auto config = [](ear::Ports ports) { return std::make_shared<Config>(std::move(ports)); };
	const ear::Ports recPorts{{{ear::Direction::input, "record", {"left", "right"}}}};

	World w;
	w.graph.view = fx::graphView(2, "take1.wav");
	w.graph.file = fx::recordFile("v1", t.t1, "v1");
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	// An edit the keeper accepts: its file change, then rec's update.
	const auto recEdit = [&](GraphFile file, const std::string& path) {
		return [&w, &config, &recPorts, file = std::move(file), path]() -> CommandResult {
			w.fileChanged(file, FileChangeCause::edit);
			w.gateway.nodeUpdated({"rec", "file", {{"path", path}}}, config(recPorts));
			return Result{};
		};
	};
	const auto refused = [](CommandResult result) { return [result] { return result; }; };

	w.receive(session, requests[0]); // graphFile.subscribe
	w.receive(session, requests[1]); // graph.subscribe

	w.graph.script.push_back(
		{R"(updateNode rec {"path":"take2.wav"})", recEdit(fx::recordFile("v2", t.t2, "v2"), "take2.wav")});
	w.receive(session, requests[2]);

	w.graph.script.push_back({"setGraphFile v1", refused(FileRefusal{FileChanged{}})});
	w.receive(session, requests[3]);
	w.graph.script.push_back(
		{"setGraphFile v2", refused(FileRefusal{InvalidText{{Diagnostic{
								Severity::error, "E2001", "unexpected token: \"}\"", TextPlace{11, 34}}}}})});
	w.receive(session, requests[4]);
	w.graph.script.push_back(
		{"addRoute noise:noise.mono->rec:FX", refused(Result(std::unexpected(ear::UnknownPort{{"rec", "FX"}})))});
	w.receive(session, requests[5]);

	GraphFile included = fx::file("v3", t.t3, "v2");
	included.diagnostics = {fx::includeUnsupported};
	w.onMain([&] { w.fileChanged(included, FileChangeCause::disk); }); // a hand edit with @include
	w.graph.script.push_back({R"(updateNode rec {"path":"take3.wav"})", refused(FileRefusal{FileInvalid{}})});
	w.receive(session, requests[6]);
	w.onMain([&] { w.fileChanged(fx::recordFile("v4", t.t2, "v4"), FileChangeCause::disk); }); // the hand fix

	w.graph.script.push_back(
		{R"(updateNode rec {"path":"take3.wav"})", recEdit(fx::recordFile("v5", t.t5, "v5"), "take3.wav")});
	w.receive(session, requests[7]);
	w.onMain([&] { // a hand save over it before it was written: the hand edit wins
		w.fileChanged(fx::recordFile("v6", t.t2, "v6"), FileChangeCause::disk, 1);
		w.gateway.nodeUpdated({"rec", "file", {{"path", "take2.wav"}}}, config(recPorts));
	});

	w.graph.script.push_back({R"(updateNode desk {"card":"MOTU"})", refused(FileRefusal{SharedDefinition{{8, 5}}})});
	w.receive(session, requests[8]);

	w.graph.script.push_back(
		{R"(updateNode desk {"card":"MOTU","playback":4})", [&]() -> CommandResult {
			 // A reshape of both: the same nodes, the route to desk:play.1 kept
			 // (docs/control-port.md#changes-of-ports); each failed card configured afresh.
			 w.fileChanged(fx::recordFile("v7", t.t7, "v7"), FileChangeCause::edit);
			 const ear::NodeChange reshape{
				 .outcome = ear::NodeOutcome::reshape, .keys = {"playback"}, .oldPorts = card2, .ports = card4};
			 w.gateway.nodeChanged({"desk", "card", {{"card", "MOTU"}, {"playback", 4}}}, config(card4), reshape);
			 w.gateway.nodeChanged({"porch", "card", {{"card", "USB2"}, {"playback", 4}}}, config(card4), reshape);
			 for (const char* name : {"desk", "porch"}) {
				 ear::NodeHealth configuring = health(name, NodeState::starting);
				 configuring.cause = ear::NodeCause{ear::NodeCause::Kind::reshape, std::nullopt, {"playback"}};
				 configuring.cause->ports = ear::PortsMoved{{"play.3", "play.4"}, {}};
				 w.told(configuring);
			 }
			 return Result{};
		 }});
	w.receive(session, requests[9]);
	w.onMain([&] {
		w.state("desk", NodeState::failed,
		        ear::FailureReason{Code::engineRefused, "cannot open hw:CARD=MOTU,DEV=0: No such device"});
		w.state("porch", NodeState::failed,
		        ear::FailureReason{Code::engineRefused, "cannot open hw:CARD=USB2,DEV=0: No such device"});
	});
	GraphFile failed = fx::recordFile("v7", t.t7, "v7");
	failed.writeFailed = "ear.conf: No space left on device";
	w.onMain([&] { w.fileChanged(failed, FileChangeCause::write); });
	w.onMain([&] { w.fileChanged(fx::recordFile("v7", t.t7, "v7"), FileChangeCause::write); });

	w.graph.script.push_back(
		{R"(updateNode rec {"path":"take3.wav"})", recEdit(fx::recordFile("v8", t.t8, "v8"), "take3.wav")});
	w.receive(session, requests[10]);
	GraphFile refusedByJudge = fx::recordFile("v9", t.t9, "v8");
	refusedByJudge.refusal = Refusal{ear::UnknownPort{{"rec", "FX"}}, TextPlace{16, 1}};
	w.onMain([&] { w.fileChanged(refusedByJudge, FileChangeCause::disk, 1); });

	GraphFile pending = fx::recordFile("v10", t.t10, "v10");
	pending.pendingRestart = {FormatKey::graphFrequency};
	w.graph.script.push_back({"setGraphFile v9", recEdit(pending, "take2.wav")});
	w.receive(session, requests[11]);

	GraphFile last = fx::recordFile("v11", t.t11, "v11");
	last.pendingRestart = {FormatKey::graphFrequency};
	w.graph.view = fx::graphView(4, "take4.wav");
	w.graph.file = last;
	w.graph.script.push_back({R"(updateNode rec {"path":"take4.wav"})", recEdit(last, "take4.wav")});
	w.receive(session, requests[12]); // [node.update, graph.subscribe]
	w.receive(session, requests[13]); // [graph.subscribe, graphFile.subscribe]
	w.receive(session, requests[14]); // graphFile.get

	checkMessages(out, document["messages"]);
	CHECK(w.graph.script.empty());
	CHECK(w.graph.offLoop == 0);
	// Each batch's snapshots ran after its other commands, in request order; graphFile.get read the file.
	const std::vector<std::string> tail(w.graph.calls.end() - 5, w.graph.calls.end());
	CHECK(tail ==
	      std::vector<std::string>{R"(updateNode rec {"path":"take4.wav"})", "read", "read", "readFile", "readFile"});
}

TEST_CASE("node-set.json: a merge of a node's settings answered with what it applied, dry runs changing nothing, and a "
          "reshape refused ports-in-use, then with dropRoutes",
          "[session][protocol][node-set]") {
	using ear::NodePhase;
	using Kind = ear::NodeCause::Kind;
	const json document = fixture("node-set");
	const auto requests = requestsOf(document);
	REQUIRE(requests.size() == 16);
	World w;
	const ear::Ports card1{{{ear::Direction::input, "play", {"1"}}}};
	const ear::Ports card2{{{ear::Direction::input, "play", {"1", "2"}}}};
	const ear::Ports rtpPorts{{{ear::Direction::output, "stream", {"1", "2"}}}};
	const ear::Route toDesk{{"noise", "noise.mono"}, {"desk", "play.2"}};
	const ear::Route fppToRec{{"fpp", "stream.1"}, {"rec", "record.left"}};
	json fpp = {{"address", "0.0.0.0"}, {"channels", 2}, {"format", "L24"}, {"latencyMs", 40}, {"port", 5004}};
	// gain nodes (docs/node-types.md#gain), whose live keys are retuned: amp and amp2 share one @set for gainDb.
	const ear::Ports gain2{{{ear::Direction::input, "in", {"1", "2"}}, {ear::Direction::output, "out", {"1", "2"}}}};
	const ear::Ports gain4{
		{{ear::Direction::input, "in", {"1", "2", "3", "4"}}, {ear::Direction::output, "out", {"1", "2", "3", "4"}}}};
	w.graph.view = ear::GraphView{{{ear::SampleRate::fixed<48000>(), 256}, false, "SCHED_OTHER"},
	                              {"card", "file", "gain", "rtp", "white"},
	                              {},
	                              {}};
	w.graph.view.nodes.push_back({{"amp", "gain", {{"gainDb", -6}}}, gain2, at("amp", NodePhase::running)});
	w.graph.view.nodes.push_back({{"amp2", "gain", {{"gainDb", -6}}}, gain2, at("amp2", NodePhase::running)});
	w.graph.view.nodes.push_back(
		{{"desk", "card", {{"card", "MOTU"}, {"playback", 2}}}, card2, at("desk", NodePhase::running)});
	w.graph.view.nodes.push_back({{"fpp", "rtp", fpp}, rtpPorts, at("fpp", NodePhase::running)});
	w.graph.view.nodes.push_back({{"noise", "white", json::object()},
	                              ear::Ports{{{ear::Direction::output, "noise", {"mono"}}}},
	                              at("noise", NodePhase::running)});
	w.graph.view.nodes.push_back({{"porch", "card", {{"card", "USB2"}, {"playback", 2}}, true},
	                              card2,
	                              at("porch", NodePhase::disabled, ear::Wanted::disabled)});
	w.graph.view.nodes.push_back({{"rec", "file", {{"path", "take1.wav"}}},
	                              ear::Ports{{{ear::Direction::input, "record", {"left", "right"}}}},
	                              at("rec", NodePhase::running)});
	w.graph.view.nodes.push_back(
		{{"spare", "gain", json::object(), true}, gain2, at("spare", NodePhase::disabled, ear::Wanted::disabled)});
	w.graph.view.routes.push_back({toDesk, ear::RouteMatch::linked, ""});
	w.graph.view.routes.push_back({fppToRec, ear::RouteMatch::linked, ""});
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	const auto answer = [](CommandResult result) { return [result] { return result; }; };
	// node.set's answer always carries retuned and alsoChanged (feature live), [] for none.
	const auto set = [](Applied applied) {
		applied.retuned.emplace();
		applied.alsoChanged.emplace();
		return applied;
	};
	const auto changing = [](ear::NodeHealth h, std::vector<std::string> keys) {
		h.keys = std::move(keys);
		return h;
	};
	// A change in place of fpp: node.updated, reconfiguring with its keys, then the reply; running after it.
	const auto inPlace = [&](const std::string& call, json settings, std::vector<std::string> keys) {
		w.graph.script.push_back({call, [&w, settings, keys, rtpPorts, changing, set]() -> CommandResult {
									  w.gateway.nodeChanged({"fpp", "rtp", settings},
			                                                std::make_shared<Config>(rtpPorts),
			                                                ear::NodeChange{ear::NodeOutcome::reconfigure, keys});
									  w.told(changing(at("fpp", NodePhase::reconfiguring), keys));
									  return set(Applied{AppliedKind::reconfigure});
								  }});
	};

	w.receive(session, requests[0]); // graph.subscribe
	w.graph.script.push_back({R"(setNode fpp {"port":5006} dryRun)", answer(set(Applied{AppliedKind::reconfigure}))});
	w.receive(session, requests[1]);
	fpp["port"] = 5006;
	inPlace(R"(setNode fpp {"port":5006})", fpp, {"port"});
	w.receive(session, requests[2]);
	w.onMain([&] { w.told(at("fpp", NodePhase::running)); });
	w.graph.script.push_back({R"(setNode fpp {"port":5006})", answer(set(Applied{AppliedKind::unchanged}))});
	w.receive(session, requests[3]);
	w.graph.script.push_back({R"(setNode fpp {"port":5006} dryRun)", answer(set(Applied{AppliedKind::unchanged}))});
	w.receive(session, requests[4]);
	fpp.erase("latencyMs");
	inPlace(R"(setNode fpp {"latencyMs":null})", fpp, {"latencyMs"});
	w.receive(session, requests[5]);
	w.onMain([&] { w.told(at("fpp", NodePhase::running)); });
	w.graph.script.push_back({R"(setNode rec {"path":null})",
	                          answer(Result(std::unexpected(ear::InvalidSettings{"rec", "path: missing", "path"})))});
	w.receive(session, requests[6]);
	w.graph.script.push_back(
		{R"(setNode rec {"path":"take2.wav"} dryRun)", answer(set(Applied{AppliedKind::restart}))});
	w.receive(session, requests[7]);
	w.graph.script.push_back(
		{R"(setNode porch {"playback":4} dryRun)",
	     answer(set(Applied{AppliedKind::stored, std::nullopt, ear::PortsMoved{{"play.3", "play.4"}, {}}, std::nullopt,
	                        std::vector<ear::Route>{}}))});
	w.receive(session, requests[8]);
	const ear::PortsMoved moved = ear::portsMoved(card2, card1);
	w.graph.script.push_back(
		{R"(setNode desk {"playback":1} dryRun)",
	     answer(set(Applied{AppliedKind::reshape, false, moved, std::nullopt, std::vector<ear::Route>{toDesk}}))});
	w.receive(session, requests[9]);
	w.graph.script.push_back(
		{R"(setNode desk {"playback":1})", answer(ControlRefusal{PortsInUse{"desk", {"play.2"}, {toDesk}}})});
	w.receive(session, requests[10]);
	ear::NodeCause reshape{Kind::reshape, std::nullopt, {"playback"}};
	reshape.ports = moved;
	w.graph.script.push_back(
		{R"(setNode desk {"playback":1} dropRoutes)", [&]() -> CommandResult {
			 w.gateway.routeRemoved(toDesk);
			 w.gateway.nodeChanged(
				 {"desk", "card", {{"card", "MOTU"}, {"playback", 1}}}, std::make_shared<Config>(card1),
				 ear::NodeChange{
					 .outcome = ear::NodeOutcome::reshape, .keys = {"playback"}, .oldPorts = card2, .ports = card1});
			 ear::NodeCause restarting = reshape;
			 restarting.kind = Kind::restarting;
			 restarting.restart = Kind::reshape;
			 auto stopping = at("desk", NodePhase::stopping);
			 stopping.cause = restarting;
			 w.told(stopping);
			 return set(Applied{AppliedKind::reshape, false, moved, std::vector<ear::Route>{toDesk}});
		 }});
	w.receive(session, requests[11]);
	w.onMain([&] {
		auto configuring = at("desk", NodePhase::configuring);
		configuring.cause = reshape;
		w.told(configuring);
		w.told(at("desk", NodePhase::configured));
		w.told(at("desk", NodePhase::starting));
		w.told(at("desk", NodePhase::running));
	});

	// Retunes (docs/control-port.md#retunes): a dry run, then the edit of a value two nodes share, each node.updated
	// with retuned and the answer naming the other in alsoChanged; no node.state follows.
	const std::vector<ear::control::NodeKey> amp2Too{{"amp2", "gainDb"}};
	const auto retuned = [](Applied applied, std::vector<std::string> keys,
	                        std::vector<ear::control::NodeKey> also = {}) {
		applied.retuned = std::move(keys);
		applied.alsoChanged = std::move(also);
		return applied;
	};
	w.graph.script.push_back(
		{R"(setNode amp {"gainDb":-3.5} dryRun)", answer(retuned(Applied{AppliedKind::retune}, {"gainDb"}, amp2Too))});
	w.receive(session, requests[12]);
	w.graph.script.push_back({R"(setNode amp {"gainDb":-3.5})", [&]() -> CommandResult {
								  for (const char* name : {"amp", "amp2"})
									  w.gateway.nodeChanged({name, "gain", {{"gainDb", -3.5}}},
			                                                std::make_shared<Config>(gain2),
			                                                ear::NodeChange{.outcome = ear::NodeOutcome::retune,
			                                                                .keys = {},
			                                                                .oldPorts = gain2,
			                                                                .ports = gain2,
			                                                                .retuned = {{"gainDb", -6, -3.5}}});
								  return retuned(Applied{AppliedKind::retune}, {"gainDb"}, amp2Too);
							  }});
	w.receive(session, requests[13]);
	// A reshape in place with a trim retuned beside it: reconfiguring names channels alone.
	const ear::PortsMoved grown = ear::portsMoved(gain2, gain4);
	w.graph.script.push_back(
		{R"(setNode amp {"channels":4,"trimDb.3":-1.5})", [&]() -> CommandResult {
			 w.gateway.nodeChanged({"amp", "gain", {{"channels", 4}, {"gainDb", -3.5}, {"trimDb.3", -1.5}}},
		                           std::make_shared<Config>(gain4),
		                           ear::NodeChange{.outcome = ear::NodeOutcome::reshape,
		                                           .keys = {"channels"},
		                                           .oldPorts = gain2,
		                                           .ports = gain4,
		                                           .inPlace = true,
		                                           .retuned = {{"trimDb.3", 0, -1.5}}});
			 w.told(changing(at("amp", NodePhase::reconfiguring), {"channels"}));
			 return retuned(Applied{AppliedKind::reshape, true, grown, std::vector<ear::Route>{}}, {"trimDb.3"});
		 }});
	w.receive(session, requests[14]);
	w.onMain([&] { w.told(at("amp", NodePhase::running)); });
	// A disabled node's change of a live key: stored, retuned, played from its enable.
	w.graph.script.push_back({R"(setNode spare {"mute":true})", [&]() -> CommandResult {
								  w.gateway.nodeChanged({"spare", "gain", {{"mute", true}}, true},
		                                                std::make_shared<Config>(gain2),
		                                                ear::NodeChange{.outcome = ear::NodeOutcome::stored,
		                                                                .keys = {},
		                                                                .oldPorts = gain2,
		                                                                .ports = gain2,
		                                                                .retuned = {{"mute", false, true}}});
								  return retuned(Applied{AppliedKind::stored}, {"mute"});
							  }});
	w.receive(session, requests[15]);
	checkMessages(out, document["messages"]);
	CHECK(w.graph.script.empty());
}

TEST_CASE("node-text.json: where each node is written, and node.setText's and node.addText's success and refusals",
          "[session][protocol][node-text]") {
	const json document = fixture("node-text");
	const auto requests = requestsOf(document);
	REQUIRE(requests.size() == 13);
	const std::string t1 = "graph {\n    rate 48khz;\n    block_size 256;\n}\n"
						   "@snippet tap $n {                # one line, a node for each use\n"
						   "    node white $n;\n}\n"
						   "@use tap t1;\n"
						   "node white noise;\n"
						   "# the take\n"
						   "node file rec { path \"take1.wav\"; }\n"
						   "route noise:noise.mono rec:record.left;\n";
	const std::string t2 =
		ear::control::testing::replaced(t1, "# the take\nnode file rec { path \"take1.wav\"; }",
	                                    "# the take, now its own block\nnode file rec {\n    path \"take2.wav\";\n}");
	const auto fileAt = [](std::string version, std::string text, TextPlace recEnd) {
		GraphFile f = ear::control::testing::file(version, std::move(text), version);
		f.nodeTexts = {{"t1", {6, 5}, {6, 19}, true}, {"noise", {9, 1}, {9, 18}}, {"rec", {10, 1}, recEnd}};
		return f;
	};
	const ear::Ports white{{{ear::Direction::output, "noise", {"mono"}}}};
	const ear::Ports recPorts{{{ear::Direction::input, "record", {"left", "right"}}}};

	World w;
	w.graph.view =
		ear::GraphView{{{ear::SampleRate::fixed<48000>(), 256}, false, "SCHED_OTHER"}, {"file", "white"}, {}, {}};
	w.graph.view.nodes.push_back({{"noise", "white", json::object()}, white, health("noise", NodeState::running)});
	w.graph.view.nodes.push_back(
		{{"rec", "file", {{"path", "take1.wav"}}}, recPorts, health("rec", NodeState::running)});
	w.graph.view.nodes.push_back({{"t1", "white", json::object()}, white, health("t1", NodeState::running)});
	w.graph.view.routes.push_back({{{"noise", "noise.mono"}, {"rec", "record.left"}}, ear::RouteMatch::linked, ""});
	w.graph.file = fileAt("v1", t1, {11, 36});
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	const auto refused = [](CommandResult result) { return [result] { return result; }; };
	const auto invalid = [&](std::string code, std::string message, TextPlace at) {
		return refused(
			FileRefusal{InvalidText{{Diagnostic{Severity::error, std::move(code), std::move(message), at}}}});
	};

	w.receive(session, requests[0]); // graphFile.subscribe
	w.receive(session, requests[1]); // graph.subscribe
	w.graph.script.push_back({"setNodeText rec v1", [&]() -> CommandResult {
								  w.fileChanged(fileAt("v2", t2, {13, 2}), FileChangeCause::edit);
								  w.gateway.nodeUpdated({"rec", "file", {{"path", "take2.wav"}}},
		                                                std::make_shared<Config>(recPorts));
								  return Result{};
							  }});
	w.receive(session, requests[2]);
	w.graph.script.push_back({"setNodeText rec v1", refused(FileRefusal{FileChanged{}})});
	w.receive(session, requests[3]);
	w.graph.script.push_back(
		{"setNodeText rec v2", invalid("ear/bad-directive", "setting path is given twice", TextPlace{3, 5})});
	w.receive(session, requests[4]);
	w.graph.script.push_back(
		{"setNodeText noise v2",
	     invalid("ear/node-renamed",
	             "this text edits node noise: rename it in ear.conf, where its routes are renamed with it",
	             TextPlace{1, 12})});
	w.receive(session, requests[5]);
	w.graph.script.push_back({"setNodeText t1 v2", refused(FileRefusal{SharedDefinition{{6, 5}}})});
	w.receive(session, requests[6]);
	w.graph.script.push_back(
		{"setNodeText noise v2",
	     invalid("ear/not-one-node",
	             "the text must be one node statement: node <type> <name> { <setting> <value>; ... }",
	             TextPlace{1, 1})});
	w.receive(session, requests[7]);

	// node.addText: appended after the last statement, then the node is added.
	const std::string t3 = t2 + "# a second take\nnode file rec2 {\n    path \"take5.wav\";\n}\n";
	w.graph.script.push_back({"addNodeText v2", [&]() -> CommandResult {
								  GraphFile f = fileAt("v3", t3, {13, 2});
								  f.nodeTexts->push_back({"rec2", {15, 1}, {18, 2}});
								  w.fileChanged(f, FileChangeCause::edit);
								  w.nodeAdded({"rec2", "file", {{"path", "take5.wav"}}}, recPorts);
								  return Result{};
							  }});
	w.receive(session, requests[8]);
	w.graph.script.push_back({"addNodeText v2", refused(FileRefusal{FileChanged{}})});
	w.receive(session, requests[9]);
	w.graph.script.push_back({"addNodeText v3", invalid("E2001", "unexpected token: \"}\"", TextPlace{2, 18})});
	w.receive(session, requests[10]);
	w.graph.script.push_back(
		{"addNodeText v3", invalid("ear/not-one-node",
	                               "the text must be one node statement: node <type> <name> { <setting> <value>; ... }",
	                               TextPlace{1, 1})});
	w.receive(session, requests[11]);
	w.graph.script.push_back({"addNodeText v3", refused(Result(std::unexpected(ear::DuplicateNode{"noise"})))});
	w.receive(session, requests[12]);

	checkMessages(out, document["messages"]);
	CHECK(w.graph.script.empty());
	CHECK(w.graph.offLoop == 0);
}

TEST_CASE("graph.subscribe gets graph events only, graphFile.subscribe file changes only", "[session][graph-file]") {
	World w;
	RecordingOutbox graphOnly, fileOnly, both;
	ControlSession graphSession(*w.hub, graphOnly), fileSession(*w.hub, fileOnly), bothSession(*w.hub, both);
	w.receive(graphSession, R"({"jsonrpc":"2.0","id":1,"method":"graph.subscribe"})");
	w.receive(fileSession, R"({"jsonrpc":"2.0","id":1,"method":"graphFile.subscribe","params":{}})");
	w.receive(bothSession, R"([{"jsonrpc":"2.0","id":1,"method":"graphFile.subscribe"},
	                          {"jsonrpc":"2.0","id":2,"method":"graph.subscribe"}])");
	w.onMain([&] {
		w.fileChanged(ear::control::testing::file("a.2", "node white n;\n", "a.2"), FileChangeCause::edit);
		w.gateway.nodeRemoved("n");
	});
	const auto methods = [](const RecordingOutbox& out) {
		std::vector<std::string> seen;
		for (const json& message : parsed(out.all))
			seen.push_back(message.is_array() || message.contains("result") ? "snapshot"
			                                                                : message["method"].get<std::string>());
		return seen;
	};
	CHECK(methods(graphOnly) == std::vector<std::string>{"snapshot", "node.removed"});
	CHECK(methods(fileOnly) == std::vector<std::string>{"snapshot", "graphFile.changed"});
	CHECK(methods(both) == std::vector<std::string>{"snapshot", "graphFile.changed", "node.removed"});
	CHECK(w.graph.calls == std::vector<std::string>{"read", "readFile", "readFile", "read"});
}

TEST_CASE("A session gets no file change from before its graphFile snapshot and every one after",
          "[session][graph-file]") {
	World w;
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.main.post([&] { w.fileChanged(ear::control::testing::file("a.1", "", std::nullopt), FileChangeCause::disk); });
	w.onControl([&] { session.received(R"({"jsonrpc":"2.0","id":1,"method":"graphFile.subscribe"})", [] {}); });
	w.main.post([&] { w.fileChanged(ear::control::testing::file("a.2", "", std::nullopt), FileChangeCause::write); });
	w.pump();
	const std::vector<json> got = parsed(out.all);
	REQUIRE(got.size() == 2);
	CHECK(got[0].contains("result"));
	CHECK(got[1]["params"]["version"] == "a.2");
}

TEST_CASE("A session gets no event from before its snapshot and every one after, in order", "[session]") {
	World w;
	RecordingOutbox earlyOut;
	RecordingOutbox lateOut;
	ControlSession early(*w.hub, earlyOut);
	ControlSession late(*w.hub, lateOut);
	w.receive(early, R"({"jsonrpc":"2.0","id":1,"method":"graph.subscribe"})");

	// On the main loop: "before" happens, then late's snapshot is read, then "after" happens.
	w.main.post([&] { w.gateway.nodeRemoved("before"); });
	w.onControl([&] { late.received(R"({"jsonrpc":"2.0","id":1,"method":"graph.subscribe"})", [] {}); });
	w.main.post([&] { w.gateway.nodeRemoved("after"); });
	w.main.post([&] { w.gateway.nodeRemoved("later"); });
	w.pump();

	const auto names = [](const RecordingOutbox& out) {
		std::vector<std::string> seen;
		for (const json& message : parsed(out.all))
			seen.push_back(message.contains("result") ? "snapshot" : message["params"]["name"].get<std::string>());
		return seen;
	};
	CHECK(names(earlyOut) == std::vector<std::string>{"snapshot", "before", "after", "later"});
	CHECK(names(lateOut) == std::vector<std::string>{"snapshot", "after", "later"});
}

TEST_CASE("A batch's subscribe snapshot holds the batch's own changes", "[session]") {
	World w;
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.graph.script.push_back({"addNode x white {}", [&] {
								  w.nodeAdded({"x", "white", json::object()},
		                                      ear::Ports{{{ear::Direction::output, "noise", {"mono"}}}});
								  return Result{};
							  }});
	w.receive(session, R"([{"jsonrpc":"2.0","id":1,"method":"graph.subscribe"},
	                      {"jsonrpc":"2.0","id":2,"method":"node.add","params":{"name":"x","type":"white"}}])");
	CHECK(w.graph.calls == std::vector<std::string>{"addNode x white {}", "read"});
	REQUIRE(out.all.size() == 1); // the batch's responses; node.added x is in the snapshot
	const json batch = json::parse(out.all[0]);
	REQUIRE(batch.size() == 2);
	CHECK(batch[0]["id"] == 1);
	CHECK(batch[0]["result"].contains("nodes"));
	CHECK(batch[1] == json::parse(R"({"jsonrpc":"2.0","id":2,"result":{}})"));
	w.onMain([&] { w.state("x", NodeState::running); }); // later events reach it
	REQUIRE(out.all.size() == 2);
	CHECK(json::parse(out.all[1])["method"] == "node.state");
}

TEST_CASE("Responses keep request order, notifications get none, and done lets the next be read at once", "[session]") {
	World w;
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.graph.script.push_back({"removeNode a", {}});
	w.graph.script.push_back({"addNode b white {}", {}});
	std::size_t queuedAtDone = 0;
	int done = 0;
	w.onControl([&] {
		session.received(R"([
		  {"jsonrpc":"2.0","method":"sum","params":[1,2,4],"id":"1"},
		  {"jsonrpc":"2.0","method":"notify_hello","params":[7]},
		  {"jsonrpc":"2.0","method":"node.remove","params":{"name":"a"},"id":"r"},
		  {"foo":"boo"},
		  {"jsonrpc":"2.0","method":"foo.get","params":{"name":"myself"},"id":"5"},
		  {"jsonrpc":"2.0","method":"node.add","params":{"name":"b","type":"white"}},
		  {"jsonrpc":"2.0","method":"levels.subscribe","id":"l"},
		  {"jsonrpc":"2.0","method":"get_data","id":"9"}
		])",
		                 [&] {
							 ++done;
							 queuedAtDone = out.all.size();
						 });
	});
	CHECK(done == 1); // read ahead: the FIFO has room, though its commands are on the main loop
	CHECK(queuedAtDone == 0);
	w.pump();
	CHECK(done == 1);
	CHECK(w.graph.script.empty()); // the notification node.add ran
	REQUIRE(out.all.size() == 1);
	CHECK(json::parse(out.all[0]) == json::parse(R"([
	  {"jsonrpc":"2.0","id":"1","error":{"code":-32602,"message":"the document: must be an object","data":{"pointer":""}}},
	  {"jsonrpc":"2.0","id":"r","result":{}},
	  {"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"Invalid Request"}},
	  {"jsonrpc":"2.0","id":"5","error":{"code":-32601,"message":"Method not found"}},
	  {"jsonrpc":"2.0","id":"l","result":{"windowsPerSecond":30}},
	  {"jsonrpc":"2.0","id":"9","error":{"code":-32601,"message":"Method not found"}}
	])"));
}

TEST_CASE("A message of notifications only sends nothing and still calls done", "[session]") {
	World w;
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.graph.script.push_back({"removeNode a", {}});
	int done = 0;
	w.receive(session, R"({"jsonrpc":"2.0","method":"node.remove","params":{"name":"a"}})", &done);
	w.receive(session, R"([{"jsonrpc":"2.0","method":"graph.get"},{"jsonrpc":"2.0","method":"nope"}])", &done);
	w.receive(session, R"({"jsonrpc":"2.0","method":"update","params":[1,2,3,4,5]})", &done);
	CHECK(done == 3);
	CHECK(out.all.empty());
	CHECK(w.graph.script.empty());
}

TEST_CASE("Levels: one complete snapshot per levels-subscribed session per bell", "[session][levels]") {
	World w;
	RecordingOutbox a, b, quiet;
	ControlSession sa(*w.hub, a), sb(*w.hub, b), sq(*w.hub, quiet);
	w.receive(sa, R"({"jsonrpc":"2.0","id":1,"method":"levels.subscribe"})");
	w.receive(sb, R"({"jsonrpc":"2.0","id":1,"method":"levels.subscribe","params":{}})");
	w.receive(sq, R"({"jsonrpc":"2.0","id":1,"method":"levels.subscribe","params":{"rate":60}})");
	CHECK(json::parse(quiet.all.at(0))["error"]["message"] == "/rate: unknown key");
	const int sendsBefore = a.sends + b.sends;
	w.levels.latest = {{"n1", 1600, {{"out.a", {0.5F, 0.25F}}}}, {"n2", 1600, {{"in.a", {0.125F, 0.0625F}}}}};
	w.onControl([&] { w.hub->levelsPublished(); });
	CHECK(w.levels.reads == 1); // read and encoded once for every session
	REQUIRE(a.levels.size() == 1);
	REQUIRE(b.levels.size() == 1);
	CHECK(quiet.levels.empty());
	CHECK(a.sends + b.sends == sendsBefore); // levels never queue behind responses
	const json nodes = json::parse(a.levels[0])["params"]["nodes"];
	CHECK(nodes.size() == 2);
	CHECK(nodes["n1"]["out.a"] == json::array({0.5, 0.25}));
	CHECK(nodes["n2"]["in.a"] == json::array({0.125, 0.0625}));
	CHECK(a.levels[0] == b.levels[0]);

	w.levels.latest = {{"n2", 3200, {{"in.a", {0.0F, 0.0F}}}}};
	w.onControl([&] { w.hub->levelsPublished(); });
	REQUIRE(a.levels.size() == 2);
	CHECK(json::parse(a.levels[1])["params"]["nodes"].size() == 1); // n1 gone: absent
}

TEST_CASE("A session closed while its command is on the main loop drops the reply", "[session]") {
	World w;
	RecordingOutbox out;
	auto session = std::make_unique<ControlSession>(*w.hub, out);
	int done = 0;
	w.graph.script.push_back({"removeNode a", {}});
	w.onControl([&] {
		session->received(R"({"jsonrpc":"2.0","id":1,"method":"node.remove","params":{"name":"a"}})", [&] { ++done; });
		session.reset();
	});
	w.pump();
	CHECK(w.graph.script.empty()); // the command still ran
	CHECK(out.all.empty());
	CHECK(done == 1); // the transport's go-ahead came as it was read, before the close
}

TEST_CASE("companions.json: each node's list in the snapshot, node.added's [], each list told in order with the health "
          "and sent once, and nothing after node.removed",
          "[session][protocol][companions]") {
	using ear::CompanionKind;
	using ear::CompanionView;
	using ear::NodePhase;
	using ear::Wanted;
	using Kind = ear::NodeCause::Kind;
	using Lifecycle = std::expected<void, ear::CommandError>;
	const json document = fixture("companions");
	const auto requests = requestsOf(document);
	REQUIRE(requests.size() == 7);
	World w;
	const ear::Ports deskPorts{
		{{ear::Direction::input, "play", {"1", "2"}}, {ear::Direction::output, "capture", {"1", "2"}}}};
	const ear::Ports recPorts{{{ear::Direction::input, "record", {"left", "right"}}}};
	const json fppSettings = {{"address", "0.0.0.0"}, {"port", 5004}, {"format", "L24"}, {"channels", 2}};
	const auto sink = [](const std::string& node, bool ready, std::uint64_t dropped = 0) {
		return CompanionView{.name = node + ".writer",
		                     .kind = CompanionKind::sink,
		                     .bank = "writer",
		                     .ready = ready,
		                     .dropped = dropped};
	};
	const auto rtp = [](bool ready) {
		return CompanionView{.name = "fpp.rtp", .kind = CompanionKind::rtpReceiver, .bank = "from_rtp", .ready = ready};
	};
	const auto list = [&](const std::string& node, std::vector<CompanionView> companions) {
		w.gateway.companionsChanged(node, companions);
	};
	const CompanionView pipe{
		.name = "kitchen.pipe", .kind = CompanionKind::pipeReceiver, .bank = "from_airplay", .ready = true};
	w.graph.view = ear::GraphView{{{ear::SampleRate::fixed<48000>(), 256}, false, "SCHED_OTHER"},
	                              {"airplay", "card", "file", "rtp", "white"},
	                              {},
	                              {}};
	w.graph.view.nodes.push_back(
		{{"desk", "card", {{"card", "MOTU"}, {"playback", 2}, {"capture", 2}}},
	     deskPorts,
	     at("desk", NodePhase::running),
	     std::nullopt,
	     {},
	     {{.name = "desk.playback", .kind = CompanionKind::cardPlayback, .bank = "to_card", .ready = true},
	      {.name = "desk.capture", .kind = CompanionKind::cardCapture, .bank = "from_card", .ready = true}}});
	w.graph.view.nodes.push_back({{"fpp", "rtp", fppSettings},
	                              ear::Ports{{{ear::Direction::output, "stream", {"1", "2"}}}},
	                              at("fpp", NodePhase::running),
	                              std::nullopt,
	                              {},
	                              {rtp(true)}});
	w.graph.view.nodes.push_back({{"noise", "white", json::object()},
	                              ear::Ports{{{ear::Direction::output, "noise", {"mono"}}}},
	                              at("noise", NodePhase::running)});
	w.graph.view.nodes.push_back({{"rec", "file", {{"path", "x.wav"}}},
	                              recPorts,
	                              at("rec", NodePhase::running),
	                              std::nullopt,
	                              {},
	                              {sink("rec", true)}});
	w.graph.view.nodes.push_back({{"kitchen", "airplay", json::object()},
	                              ear::Ports{{{ear::Direction::output, "out", {"left", "right"}}}},
	                              at("kitchen", NodePhase::running),
	                              std::nullopt,
	                              {},
	                              {pipe}});
	w.onMain([&] { // added at boot and running before the client subscribes, their lists told as NodeHost told them
		for (const ear::NodeView& node : w.graph.view.nodes) w.nodeAdded(node.spec, node.ports);
		w.clockReadings = 0; // the boot's readings are no client's: the snapshot's since count from here
		for (const char* name : {"desk", "fpp", "noise", "rec", "kitchen"}) w.told(at(name, NodePhase::running));
		list("desk", w.graph.view.nodes[0].companions);
		list("fpp", {rtp(true)});
		list("rec", {sink("rec", true)});
		list("kitchen", {pipe});
	});
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.receive(session, requests[0]); // graph.subscribe

	// A file node's life: its list after configuring; ready before the health its readiness allows.
	w.graph.script.push_back({R"(addNode take file {"path":"take.wav"})", [&]() -> CommandResult {
								  w.nodeAdded({"take", "file", {{"path", "take.wav"}}}, recPorts);
								  w.told(at("take", NodePhase::added));
								  w.told(at("take", NodePhase::configuring));
								  list("take", {sink("take", false)});
								  return Lifecycle{};
							  }});
	w.receive(session, requests[1]);
	w.onMain([&] {
		list("take", {sink("take", true)});
		w.told(at("take", NodePhase::configured));
		w.told(at("take", NodePhase::starting));
		w.told(at("take", NodePhase::running));
		list("take", {sink("take", true)}); // CounterWatch's beat, nothing moved since: the same list, not sent
	});

	// A counter moving, told by CounterWatch; then NodeHost tells the same list (a ready it re-checked): sent once.
	w.onMain([&] {
		list("rec", {sink("rec", true, 4096)});
		list("rec", {sink("rec", true, 4096)});
	});

	// A stop and a start: NodeHost tells no list, a stop keeping the configuration.
	w.graph.script.push_back({"stopNode rec", [&]() -> CommandResult {
								  w.told(because(at("rec", NodePhase::stopping, Wanted::stopped), Kind::stop));
								  return Applied{AppliedKind::stop};
							  }});
	w.receive(session, requests[2]);
	w.onMain([&] { w.told(at("rec", NodePhase::stopped, Wanted::stopped)); });
	w.graph.script.push_back({"startNode rec", [&]() -> CommandResult {
								  w.told(at("rec", NodePhase::starting));
								  return Applied{AppliedKind::start};
							  }});
	w.receive(session, requests[3]);
	w.onMain([&] { w.told(at("rec", NodePhase::running)); });

	// A restart: the empty list after the node.state that began the teardown; the next configuration's from zero.
	w.graph.script.push_back({"restartNode rec", [&]() -> CommandResult {
								  w.told(because(at("rec", NodePhase::stopping), Kind::restarting, Kind::action));
								  list("rec", {});
								  return Applied{AppliedKind::restart};
							  }});
	w.receive(session, requests[4]);
	w.onMain([&] {
		w.told(because(at("rec", NodePhase::configuring), Kind::action));
		list("rec", {sink("rec", false)});
	});
	w.onMain([&] {
		list("rec", {sink("rec", true)});
		w.told(at("rec", NodePhase::configured));
		w.told(at("rec", NodePhase::starting));
		w.told(at("rec", NodePhase::running));
	});

	// An RTP receiver replaced make-before-break: the old one retiring before its replacement, then gone.
	w.onMain([&] {
		CompanionView retiring = rtp(true);
		retiring.retiring = true;
		list("fpp", {retiring, rtp(false)});
		list("fpp", {retiring, rtp(true)});
		list("fpp", {rtp(true)});
	});

	// A failure past the receiver's deadline: failed, then the empty list.
	w.graph.script.push_back({"restartNode fpp", [&]() -> CommandResult {
								  w.told(because(at("fpp", NodePhase::stopping), Kind::restarting, Kind::action));
								  list("fpp", {});
								  return Applied{AppliedKind::restart};
							  }});
	w.receive(session, requests[5]);
	w.onMain([&] {
		w.told(because(at("fpp", NodePhase::configuring), Kind::action));
		list("fpp", {rtp(false)});
	});
	w.onMain([&] {
		w.told(failedWith(at("fpp", NodePhase::failed),
		                  {Code::engineRefused, "the RTP receiver never ran (UDP port 5004 held?)"}));
		list("fpp", {});
	});

	// A removal: the client dropped the node at node.removed, so no list naming it is sent after, whatever it says (a
	// list told late for a node closing, or its teardown's empty one).
	w.graph.script.push_back({"removeNode take", [&]() -> CommandResult {
								  w.gateway.nodeRemoved("take");
								  w.told(because(at("take", NodePhase::stopping), Kind::removing));
								  list("take", {sink("take", true, 512)});
								  list("take", {});
								  return Lifecycle{};
							  }});
	w.receive(session, requests[6]);

	checkMessages(out, document["messages"]);
	CHECK(w.graph.script.empty());
}

TEST_CASE("A node added again under a name starts from node.added's []: its first list is sent even when it equals "
          "the older node's last",
          "[session][companions]") {
	World w;
	w.graph.view = ear::GraphView{{{ear::SampleRate::fixed<48000>(), 256}, false, "SCHED_OTHER"}, {"file"}, {}, {}};
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.receive(session, R"({"jsonrpc":"2.0","id":1,"method":"graph.subscribe"})");
	const ear::Ports recPorts{{{ear::Direction::input, "record", {"left", "right"}}}};
	const std::vector<ear::CompanionView> ready{
		{.name = "x.writer", .kind = ear::CompanionKind::sink, .bank = "writer", .ready = true, .dropped = 0}};
	w.onMain([&] {
		w.nodeAdded({"x", "file", {{"path", "a.wav"}}}, recPorts);
		w.gateway.companionsChanged("x", ready);
		// Replaced by a node of another type of the same name, as a change of type is: the older one is superseded
		// (NodeHost tells it nothing more) and the newer one's list is new to the client.
		const ear::NodeChange type{ear::NodeOutcome::restart, {}};
		w.gateway.nodeReplacing("x", type);
		w.gateway.nodeReplaced({"x", "file", {{"path", "b.wav"}}}, std::make_shared<Config>(recPorts), type);
		w.gateway.companionsChanged("x", ready);
	});
	std::vector<std::string> methods;
	for (const json& message : parsed(out.all)) methods.push_back(message.value("method", "reply"));
	CHECK(methods == std::vector<std::string>{"reply", "node.added", "node.companionsChanged", "node.removed",
	                                          "node.added", "node.companionsChanged"});
}

TEST_CASE("types.get is answered by the hub in its place in a batch, never through the keeper, and every Graph carries "
          "its hash",
          "[session][types][protocol]") {
	World w;
	w.graph.view = baseView();
	const std::string hash(ear::control::testing::fixtureTypeSchemaHash);
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.receive(session, R"([{"jsonrpc":"2.0","id":1,"method":"types.get"},
	                       {"jsonrpc":"2.0","id":2,"method":"graph.get"},
	                       {"jsonrpc":"2.0","id":3,"method":"types.get","params":{"ifNoneMatch":"fnv1a64:0123456789abcdef"}},
	                       {"jsonrpc":"2.0","id":4,"method":"types.get","params":{"since":1}},
	                       {"jsonrpc":"2.0","method":"types.get"}])");
	REQUIRE(out.all.size() == 1);
	const json batch = json::parse(out.all[0]);
	REQUIRE(batch.size() == 4); // the notification is not answered
	CHECK(batch[0] ==
	      json{{"jsonrpc", "2.0"},
	           {"id", 1},
	           {"result", {{"protocol", 1}, {"hash", hash}, {"typeSchemas", json::array({{{"name", "white"}}})}}}});
	CHECK(batch[1]["result"]["typeSchemaHash"] == hash);
	CHECK(batch[2]["result"] == json{{"protocol", 1}, {"hash", hash}, {"notModified", true}});
	CHECK(batch[3]["error"]["code"] == -32602);
	CHECK(batch[3]["error"]["data"] == json{{"pointer", "/since"}});
	CHECK(w.graph.calls == std::vector<std::string>{"read"});

	w.receive(session, R"({"jsonrpc":"2.0","id":5,"method":"types.get","params":{}})");
	REQUIRE(out.all.size() == 2);
	CHECK(json::parse(out.all[1])["result"]["hash"] == hash);
	CHECK(w.graph.calls.size() == 1); // answered on the control thread alone
}

TEST_CASE("A session reads ahead: up to 16 messages wait in its FIFO and run one at a time, the 16th holding the "
          "transport's next read until one is answered",
          "[session]") {
	World w;
	RecordingOutbox out;
	std::optional<ControlSession> session;
	w.onControl([&] { session.emplace(*w.hub, out); });
	int done = 0;
	w.onControl([&] {
		for (int id = 1; id <= 16; ++id)
			session->received(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":"graph.get"})",
			                  [&done] { ++done; });
	});
	CHECK(done == 15); // the 16th fills the FIFO: the transport reads nothing more until one is answered
	CHECK(w.graph.calls.empty());
	w.main.runOne(); // the first message's read, and only it: the next waits for its answer
	CHECK(w.graph.calls.size() == 1);
	w.pump();
	CHECK(done == 16);
	REQUIRE(out.all.size() == 16);
	for (int id = 1; id <= 16; ++id) CHECK(json::parse(out.all[id - 1]).at("id") == id); // in order
	w.onControl([&] { session.reset(); });
}

TEST_CASE("A session closed with messages in its FIFO still runs them in order, its replies dropped", "[session]") {
	World w;
	RecordingOutbox out;
	std::optional<ControlSession> session;
	w.onControl([&] { session.emplace(*w.hub, out); });
	w.onControl([&] {
		session->received(R"({"jsonrpc":"2.0","id":1,"method":"graph.get"})", [] {});
		session->received(R"({"jsonrpc":"2.0","id":2,"method":"graph.get"})", [] {});
		session.reset();
	});
	w.pump();
	CHECK(w.graph.calls.size() == 2);
	CHECK(out.all.empty());
}

// ---- Gestures (docs/control-port.md#gestures): the session's read-ahead, the gateway's mailbox and the hub's
// addressing, over a real Gestures with fixed ids and a scripted keeper side ----

namespace {

struct SlotLive final : ear::LiveTarget {
	std::map<std::pair<std::string, std::size_t>, double> slots;
	double ceiling = 24.0;
	void setLive(const ear::NodeName& node, std::span<const ear::LiveWrite> writes) override {
		for (const auto& write : writes) slots[{node, write.member}] = std::bit_cast<double>(write.bits);
	}
	std::expected<void, ear::LiveRefusal> checkLive(const ear::NodeName&,
	                                                std::span<const ear::LiveWrite> writes) const override {
		for (const auto& write : writes)
			if (std::bit_cast<double>(write.bits) > ceiling)
				return std::unexpected(ear::LiveRefusal{"gainDb", "gainDb: must be a number of dB from -90 to 24"});
		return {};
	}
	std::optional<std::uint64_t> committedLive(const ear::NodeName&, std::size_t) const override {
		return std::bit_cast<std::uint64_t>(-6.0);
	}
};

struct NoTimers final : ear::Timers {
	struct Handle final : ear::Timer {};
	std::unique_ptr<ear::Timer> after(std::chrono::milliseconds, std::move_only_function<void()>) override {
		return std::make_unique<Handle>();
	}
	std::chrono::steady_clock::time_point now() const override { return std::chrono::steady_clock::time_point{}; }
};

/// The keeper's main-loop side, scripted: amp's gainDb (-6) is the one live ramped decimal; an end commits by telling
/// the gateway what a retune tells, then closes the gesture.
struct ScriptedGestures final : GestureRequests {
	MainLoopGateway& gateway;
	ear::Gestures& gestures;
	ScriptedGestures(MainLoopGateway& g, ear::Gestures& s) : gateway(g), gestures(s) {}
	GestureAnswer begin(ear::SessionToken session, const BeginGesture& begin) override {
		if (begin.node == "porch")
			return GestureRefused{"file-refused", "file-refused: the graph refused the newest text of ear.conf"};
		if (begin.node != "amp") return CommandResult{Result{std::unexpected(ear::UnknownNode{begin.node})}};
		if (begin.key == "trimDb.1")
			return GestureRefused{"reach-mismatch",
			                      "reach-mismatch amp: trimDb.1 shares its definition with rows a gesture cannot move "
			                      "together",
			                      {{"line", 5},
			                       {"column", 11},
			                       {"with", json::array({{{"name", "amp"}, {"key", "channels"}, {"why", "kind"}}})}}};
		if (begin.key != "gainDb")
			return GestureRefused{"not-live",
			                      "not-live amp: " + begin.key + " is not a live ramped decimal",
			                      {{"key", begin.key}, {"change", "inPlace"}}};
		if (const auto held = gestures.heldAt({"amp", "gainDb"}))
			return CommandResult{Result{std::unexpected(
				ear::ParameterHeld{"amp", "gainDb", held->gesture, static_cast<std::uint64_t>(held->silent.count())})}};
		const std::string id = gestures.open({session, {{{"amp", "gainDb"}, 0}}, -90.0, 24.0, 1, -6.0});
		return GestureBegun{id, -6.0, {{"amp", "gainDb"}}, -90.0, 24.0, 1};
	}
	void move(ear::SessionToken session, const MoveGesture& move) override {
		gestures.move(move.gesture, session, move.seq, move.value);
	}
	void end(ear::SessionToken session, const EndGesture& end,
	         std::move_only_function<void(GestureAnswer)> reply) override {
		auto ending = gestures.end(end.gesture, end.value, session);
		if (!ending) return reply(GestureRefused{"unknown-gesture", "unknown-gesture " + end.gesture});
		ear::NodeChange change{.outcome = ear::NodeOutcome::retune, .keys = {}};
		change.retuned.push_back({"gainDb", -6.0, ending->value});
		gateway.nodeChanged(ear::NodeSpec{"amp", "gain", {{"gainDb", ending->value}}}, nullptr, change);
		gestures.close(ending->gesture, ending->value);
		reply(CommandResult{GestureEnded{ending->value}});
	}
	GestureAnswer cancel(ear::SessionToken session, const CancelGesture& cancel) override {
		if (!gestures.cancel(cancel.gesture, session)) return GestureRefused{"unknown-gesture", "unknown-gesture"};
		return GestureCancelled{};
	}
	void sessionClosed(ear::SessionToken session) override { gestures.sessionClosed(session); }
};

/// Fixed ids, so a fixture can name them.
std::function<std::string()> countingIds() {
	return [n = 0]() mutable { return std::format("{:032x}", ++n); };
}

struct GestureWorld : World {
	SlotLive live;
	NoTimers timers;
	ear::Gestures gestures{live, timers, ear::gestureStaleAfter, countingIds()};
	ScriptedGestures scripted{gateway, gestures};
	GestureWorld() {
		gateway.answerGestures(scripted);
		gestures.subscribe(gateway);
		graph.view.nodes.push_back(
			{{"amp", "gain", {{"gainDb", -6}}},
		     ear::Ports{{{ear::Direction::input, "in", {"1"}}, {ear::Direction::output, "out", {"1"}}}},
		     at("amp", ear::NodePhase::running)});
	}
};

} // namespace

TEST_CASE("gestures.json: a begin answered ahead of the FIFO, ticks, an end in order, refusals, a cancel",
          "[session][protocol][gestures]") {
	const json document = fixture("gestures");
	GestureWorld w;
	RecordingOutbox out;
	std::optional<ControlSession> session;
	w.onControl([&] { session.emplace(*w.hub, out); });
	for (const std::string& request : requestsOf(document)) w.receive(*session, request);
	checkMessages(out, document.at("messages"));
	w.onControl([&] { session.reset(); });
}

TEST_CASE("A begin and its ticks go to every other subscriber, never back to the owner, an abort reaches the owner "
          "unsubscribed, and a tick-refused only the owner",
          "[session][gestures]") {
	GestureWorld w;
	RecordingOutbox ownerOut, otherOut;
	std::optional<ControlSession> owner, other;
	w.onControl([&] {
		owner.emplace(*w.hub, ownerOut);
		other.emplace(*w.hub, otherOut);
	});
	w.receive(*other, R"({"jsonrpc":"2.0","id":1,"method":"graph.subscribe"})");
	w.receive(*owner, R"({"jsonrpc":"2.0","id":1,"method":"gesture.begin","params":{"name":"amp","key":"gainDb"}})");
	const std::string id = json::parse(ownerOut.all.at(0)).at("result").at("gesture");
	w.receive(*owner,
	          R"({"jsonrpc":"2.0","method":"gesture.change","params":{"gesture":")" + id + R"(","seq":1,"value":-3}})");
	w.receive(*owner,
	          R"({"jsonrpc":"2.0","method":"gesture.change","params":{"gesture":")" + id + R"(","seq":2,"value":30}})");
	REQUIRE(ownerOut.all.size() == 2); // the reply, then the tick-refused; never its own begin or change
	CHECK(json::parse(ownerOut.all[1]).at("params").at("phase") == "tick-refused");
	REQUIRE(otherOut.all.size() == 3); // its snapshot, begin, change
	CHECK(json::parse(otherOut.all[1]).at("params").at("phase") == "begin");
	CHECK(json::parse(otherOut.all[2]).at("params").at("value") == -3);
	CHECK(w.live.slots.at({"amp", 0}) == -3.0);
	// The other session cancels it by its id: both get the abort, the owner unsubscribed.
	w.receive(*other, R"({"jsonrpc":"2.0","id":2,"method":"gesture.cancel","params":{"gesture":")" + id + R"("}})");
	CHECK(json::parse(ownerOut.all.back()).at("params").at("phase") == "aborted");
	CHECK(json::parse(otherOut.all.back()) == json::parse(R"({"jsonrpc":"2.0","id":2,"result":{}})"));
	w.onControl([&] {
		owner.reset();
		other.reset();
	});
}

TEST_CASE("Ticks wait in the gateway's mailbox, one main-loop task for many, and a tick read after its end is "
          "dropped",
          "[session][gestures]") {
	GestureWorld w;
	RecordingOutbox out;
	std::optional<ControlSession> session;
	w.onControl([&] { session.emplace(*w.hub, out); });
	w.receive(*session, R"({"jsonrpc":"2.0","id":1,"method":"gesture.begin","params":{"name":"amp","key":"gainDb"}})");
	const std::string id = json::parse(out.all.at(0)).at("result").at("gesture");
	const auto tick = [&](int seq, int value) {
		return R"({"jsonrpc":"2.0","method":"gesture.change","params":{"gesture":")" + id + R"(","seq":)" +
		       std::to_string(seq) + R"(,"value":)" + std::to_string(value) + "}}";
	};
	w.onControl([&] {
		for (int seq = 1; seq <= 100; ++seq) session->received(tick(seq, -seq / 10), [] {});
	});
	REQUIRE_FALSE(w.main.empty());
	w.main.runOne();
	CHECK(w.main.empty()); // a hundred ticks, one task
	w.pump();
	CHECK(w.live.slots.at({"amp", 0}) == -10.0);
	w.onControl([&] {
		session->received(R"({"jsonrpc":"2.0","id":2,"method":"gesture.end","params":{"gesture":")" + id + R"("}})",
		                  [] {});
		session->received(tick(200, -50), [] {}); // read after the end: dropped on the control thread
	});
	w.pump();
	CHECK(w.live.slots.at({"amp", 0}) == -6.0); // closed: the slot on the committed value
	CHECK(json::parse(out.all.back()).at("result").at("value") == -10);
	w.onControl([&] { session.reset(); });
}

namespace {

/// The sound-card lister, scripted: each list() waits until the test answers it, as a read off the control thread
/// does; its answer runs where the test says (on the control executor, as the glue posts it).
struct ScriptedCards final : SoundCardLister {
	std::deque<std::move_only_function<void(SoundCardList)>> pending;
	int reads = 0;
	void list(std::move_only_function<void(SoundCardList)> done) override {
		++reads;
		pending.push_back(std::move(done));
	}
};

/// The control thread's timers, held: they fire only when the test fires them.
struct HeldTimers final : ear::Timers {
	struct Entry {
		std::move_only_function<void()> due;
		bool live = true;
	};
	struct Handle final : ear::Timer {
		std::shared_ptr<Entry> entry;
		explicit Handle(std::shared_ptr<Entry> e) : entry(std::move(e)) {}
		~Handle() override { entry->live = false; }
	};
	std::vector<std::shared_ptr<Entry>> armed;
	std::vector<std::chrono::milliseconds> delays;
	std::unique_ptr<ear::Timer> after(std::chrono::milliseconds delay, std::move_only_function<void()> due) override {
		delays.push_back(delay);
		armed.push_back(std::make_shared<Entry>(Entry{std::move(due)}));
		return std::make_unique<Handle>(armed.back());
	}
	std::chrono::steady_clock::time_point now() const override { return {}; }
	/// Every timer still armed, as if its bound passed.
	void fire() {
		for (const auto& entry : std::vector(armed))
			if (entry->live && entry->due) std::exchange(entry->due, nullptr)();
	}
	std::size_t live() const {
		return static_cast<std::size_t>(std::ranges::count_if(armed, [](const auto& entry) { return entry->live; }));
	}
};

struct CardParts {
	ScriptedCards cards;
	HeldTimers timers;
};

struct CardWorld : CardParts, World {
	CardWorld() : World(SoundCardReads{&cards, &timers}) {}
	/// The oldest read answered with `list`, on the control executor.
	void answer(SoundCardList list) {
		REQUIRE_FALSE(cards.pending.empty());
		auto done = std::move(cards.pending.front());
		cards.pending.pop_front();
		control.post([done = std::move(done), list = std::move(list)]() mutable { done(std::move(list)); });
		pump();
	}
	void fire() {
		onControl([&] { timers.fire(); });
		pump();
	}
};

/// A result as the wire says it, back into the list it encodes (so the fixture also proves the encoder).
SoundCardList decodeCards(const json& result) {
	SoundCardList list{.alsa = result.at("alsa").get<bool>(), .cards = {}};
	const auto direction = [](const json& card, const char* key) -> std::optional<SoundCardDirection> {
		if (!card.contains(key)) return std::nullopt;
		const json& d = card.at(key);
		SoundCardDirection out{.open = d.at("open").get<bool>(), .channels = std::nullopt, .rates = {}};
		if (d.contains("channels")) out.channels = d.at("channels").get<std::uint32_t>();
		if (d.contains("rates")) out.rates = d.at("rates").get<std::vector<std::uint32_t>>();
		return out;
	};
	for (const json& card : result.at("cards"))
		list.cards.push_back({.index = card.at("index").get<std::uint32_t>(),
		                      .id = card.at("id").get<std::string>(),
		                      .driver = card.at("driver").get<std::string>(),
		                      .name = card.at("name").get<std::string>(),
		                      .longName = card.at("longName").get<std::string>(),
		                      .settable = card.value("settable", true),
		                      .reachable = card.at("reachable").get<bool>(),
		                      .playback = direction(card, "playback"),
		                      .capture = direction(card, "capture")});
	return list;
}

/// The answer the fixture expects for `id`, in a message or a batch's array.
json expectedFor(const json& messages, const json& id) {
	for (const json& message : messages) {
		if (message.is_array()) {
			for (const json& entry : message)
				if (entry.contains("id") && entry.at("id") == id) return entry;
		} else if (message.contains("id") && message.at("id") == id) {
			return message;
		}
	}
	FAIL("no answer for id " << id.dump());
	return {};
}

} // namespace

TEST_CASE("sound-cards.json: soundCards.get read afresh each time, in its place in a batch, its params refused, and "
          "refused sound-cards-timeout once its bound passed, the late list dropped",
          "[session][protocol][sound-cards]") {
	const json document = fixture("sound-cards");
	CardWorld w;
	w.graph.view = ear::GraphView{{{ear::SampleRate::fixed<48000>(), 256}, false, "SCHED_OTHER"}, {"card"}, {}, {}};
	w.graph.view.nodes.push_back({{"desk", "card", {{"card", "D24Ao"}, {"playback", 2}}},
	                              ear::Ports{{{ear::Direction::input, "play", ear::numbered(2)}}},
	                              health("desk", NodeState::running)});
	w.onMain([&] { w.state("desk", NodeState::running); });
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	for (const std::string& text : requestsOf(document)) {
		w.receive(session, text);
		const json request = json::parse(text);
		for (const json& one : request.is_array() ? request : json::array({request})) {
			if (one.at("method") != "soundCards.get" || !one.contains("id")) continue;
			const json expected = expectedFor(document.at("messages"), one.at("id"));
			if (expected.contains("result")) {
				w.answer(decodeCards(expected.at("result")));
			} else if (expected.at("error").at("data").value("code", "") == soundCardsTimeoutCode) {
				CHECK(w.timers.delays.back() == soundCardsBound);
				w.fire();
				w.answer({.alsa = true, .cards = {}}); // late: nobody waits for it, so nothing is sent
			}
		}
	}
	checkMessages(out, document.at("messages"));
	CHECK(w.cards.pending.empty());
	CHECK(w.timers.live() == 0);
	CHECK(w.graph.offLoop == 0);
}

TEST_CASE("Requests made while a read is in flight share it, and the next request after it starts a new read",
          "[session][sound-cards]") {
	CardWorld w;
	RecordingOutbox outA, outB;
	ControlSession a(*w.hub, outA), b(*w.hub, outB);
	w.receive(a, R"({"jsonrpc":"2.0","id":1,"method":"soundCards.get"})");
	w.receive(b, R"({"jsonrpc":"2.0","id":2,"method":"soundCards.get","params":{}})");
	CHECK(w.cards.reads == 1);
	CHECK(outA.all.empty());
	w.answer({.alsa = true, .cards = {{.index = 3, .id = "Mini", .driver = "USB-Audio", .name = "Mini"}}});
	REQUIRE(outA.all.size() == 1);
	REQUIRE(outB.all.size() == 1);
	CHECK(json::parse(outA.all[0]).at("result").at("cards").at(0).at("id") == "Mini");
	CHECK(json::parse(outB.all[0]).at("id") == 2);
	CHECK(w.timers.live() == 0); // each answered request's bound is gone with it

	w.receive(a, R"({"jsonrpc":"2.0","id":3,"method":"soundCards.get"})");
	CHECK(w.cards.reads == 2); // never cached
	w.answer({.alsa = false, .cards = {}});
	CHECK(json::parse(outA.all.at(1)).at("result") == json::parse(R"({"alsa": false, "cards": []})"));
}

TEST_CASE("A request taken while a slow read is in flight waits on it with its own bound, and a session's next message "
          "waits for its answer",
          "[session][sound-cards]") {
	CardWorld w;
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	RecordingOutbox otherOut;
	ControlSession other(*w.hub, otherOut);
	w.receive(session, R"({"jsonrpc":"2.0","id":1,"method":"soundCards.get"})");
	w.receive(session, R"({"jsonrpc":"2.0","id":2,"method":"graph.get"})"); // in the FIFO behind it
	CHECK(out.all.empty());
	w.fire(); // the first one's bound
	REQUIRE(out.all.size() == 2);
	CHECK(json::parse(out.all[0]).at("error").at("data").at("code") == "sound-cards-timeout");
	CHECK(json::parse(out.all[1]).at("id") == 2);

	// The read is still in flight: a request now joins it rather than piling another read behind a held one.
	w.receive(other, R"({"jsonrpc":"2.0","id":7,"method":"soundCards.get"})");
	CHECK(w.cards.reads == 1);
	w.answer({.alsa = true, .cards = {}}); // late for the first, in time for this one
	REQUIRE(otherOut.all.size() == 1);
	CHECK(json::parse(otherOut.all[0]).at("result").at("alsa") == true);
	CHECK(out.all.size() == 2);
}

TEST_CASE("A hub with no lister answers soundCards.get -32601, and a notification of it reads nothing",
          "[session][sound-cards]") {
	World plain;
	RecordingOutbox out;
	ControlSession session(*plain.hub, out);
	plain.receive(session, R"({"jsonrpc":"2.0","id":1,"method":"soundCards.get"})");
	REQUIRE(out.all.size() == 1);
	CHECK(json::parse(out.all[0]).at("error").at("code") == -32601);

	CardWorld w;
	RecordingOutbox cardsOut;
	ControlSession cards(*w.hub, cardsOut);
	int done = 0;
	w.receive(cards, R"({"jsonrpc":"2.0","method":"soundCards.get"})", &done);
	CHECK(done == 1);
	CHECK(w.cards.reads == 0);
	CHECK(cardsOut.all.empty());
}

TEST_CASE("A session closed while its soundCards.get waits drops the answer and still lets the hub go",
          "[session][sound-cards]") {
	CardWorld w;
	RecordingOutbox out;
	auto session = std::make_unique<ControlSession>(*w.hub, out);
	w.receive(*session, R"({"jsonrpc":"2.0","id":1,"method":"soundCards.get"})");
	w.onControl([&] { session.reset(); });
	w.answer({.alsa = true, .cards = {}});
	CHECK(out.all.empty());
	// A read still in flight when the hub goes: its late answer finds the hub gone.
	RecordingOutbox laterOut;
	ControlSession later(*w.hub, laterOut);
	w.receive(later, R"({"jsonrpc":"2.0","id":2,"method":"soundCards.get"})");
	auto late = std::move(w.cards.pending.front());
	w.cards.pending.clear();
	w.onControl([&] { w.hub.reset(); });
	w.onControl([&] { late({.alsa = true, .cards = {}}); });
	CHECK(laterOut.all.empty());
}

namespace {

/// Standard output, discarded: these tests read the wire.
struct NoOutput final : OutputLines {
	bool offer(std::string) override { return true; }
};

/// The feed's wake: the test tells the hub itself, on the control thread.
struct QuietWake final : FeedWake {
	int rings = 0;
	void ring() noexcept override { ++rings; }
};

/// The control thread's timers, held: now moved by hand, each timer fired by hand.
struct PacedTimers final : ear::Timers {
	struct Entry {
		std::chrono::milliseconds delay;
		std::move_only_function<void()> due;
		bool live = true;
	};
	struct Handle final : ear::Timer {
		std::shared_ptr<Entry> entry;
		explicit Handle(std::shared_ptr<Entry> e) : entry(std::move(e)) {}
		~Handle() override { entry->live = false; }
	};
	std::chrono::steady_clock::time_point at{std::chrono::hours(1)};
	std::vector<std::shared_ptr<Entry>> armed;
	std::unique_ptr<ear::Timer> after(std::chrono::milliseconds delay, std::move_only_function<void()> due) override {
		armed.push_back(std::make_shared<Entry>(Entry{delay, std::move(due)}));
		return std::make_unique<Handle>(armed.back());
	}
	std::chrono::steady_clock::time_point now() const override { return at; }
	std::size_t live() const {
		return static_cast<std::size_t>(std::ranges::count_if(armed, [](const auto& entry) { return entry->live; }));
	}
	void fire() {
		for (const auto& entry : std::vector(armed))
			if (entry->live && entry->due) std::exchange(entry->due, nullptr)();
	}
};

/// The real encoder feeding the real feed, its clocks fixed: each record's t 10 ms after the last, the pace clock moved
/// by hand.
struct Fed {
	NoOutput output;
	QuietWake wake;
	ControlFeed feed{wake, "3f9c0a71d2e4b856"};
	int readings = 0;
	std::chrono::steady_clock::time_point paced{};
	StatusLog log{output, [this] { return ear::control::testing::reading(100 + readings++); },
	              [this] { return paced; }};
	PacedTimers timers;
	Fed() {
		log.subscribeLines(feed);
		log.subscribeGraphDiagnostics(feed);
	}
	FeedReads reads() { return {&feed, &timers}; }
	void say(ear::LogLevel level, std::string source, std::string text, std::string topic = {},
	         std::optional<ear::NodeName> node = std::nullopt) {
		log.log({.level = level,
		         .source = std::move(source),
		         .text = std::move(text),
		         .topic = std::move(topic),
		         .node = std::move(node)});
	}
};

/// A drain's pace on: a drain the hub held back runs, then the hub hears the feed's wake, on the control thread.
void ring(World& w, Fed& fed) {
	fed.timers.at += logsPace;
	w.onControl([&] {
		fed.timers.fire();
		w.hub->fed();
	});
}

/// When the fixture writes its texts out (EAR_WRITE_FIXTURE names the file), to make it from what the session sends.
void writeOut(const RecordingOutbox& out) {
	const char* path = std::getenv("EAR_WRITE_FIXTURE");
	if (path == nullptr) return;
	std::ofstream file(path);
	file << json(parsed(out.all)).dump(2) << '\n';
}

} // namespace

TEST_CASE("logs.json: logs.subscribe answered with the ring, a minLevel, lines in batches, a flood's heldBack, and "
          "the lines a slow session missed counted",
          "[session][protocol][logs]") {
	const json document = fixture("logs");
	Fed fed;
	World w({}, fed.reads());
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	using ear::LogLevel;
	// Boot: below the default level, then what a card that cannot open and a program say.
	fed.say(LogLevel::debug, "pipewire", "loaded module-filter-chain", "mod.filter-chain");
	fed.say(LogLevel::info, "ear", "engine started");
	fed.say(LogLevel::error, "pipewire", "'hw:CARD=D24Ao,DEV=0': playback open failed: No such device", "spa.alsa");
	fed.say(LogLevel::warn, "shairport-sync", "warning: could not set realtime priority", "stderr", "kitchen");
	w.graph.view = baseView();
	const auto requests = requestsOf(document);
	REQUIRE(requests.size() == 4);
	for (const auto& request : requests) w.receive(session, request); // the graph; a level it does not know; info; warn
	// Lines at warn or above go out together; the info between them does not.
	fed.say(LogLevel::warn, "stderr", "W sendspin.client: time skew");
	fed.say(LogLevel::info, "ear", "graph file written");
	fed.say(LogLevel::error, "alsa-lib", "pcm_hw.c:1781:(_snd_pcm_hw_open) Invalid value for card", "pcm_hw.c");
	ring(w, fed);
	w.onControl([&] { out.writeLogs(); });
	// A node floods at info (not due at warn): its burst passes the pace, the rest is held back, and its next line a
	// second on says so.
	for (int i = 0; i < StatusLog::logBurst - 1 + 8; ++i)
		fed.say(LogLevel::info, "shairport-sync", "chatter", "stdout", "kitchen");
	ring(w, fed);
	fed.paced += std::chrono::seconds(1);
	fed.say(LogLevel::warn, "shairport-sync", "warning: lost sync", "stderr", "kitchen");
	ring(w, fed);
	// The session's logs unwritten (a slow client): 180 due lines, then 500 that are not, overtake its cursor.
	for (int i = 0; i < 180; ++i) {
		fed.paced += std::chrono::seconds(1);
		fed.say(LogLevel::warn, "stderr", "W sendspin.client: late chunk " + std::to_string(i));
	}
	for (int i = 0; i < 500; ++i) {
		fed.paced += std::chrono::seconds(1);
		fed.say(LogLevel::info, "stderr", "I sendspin.client: chunk " + std::to_string(i));
	}
	ring(w, fed);
	CHECK(out.logs.size() == 2); // the last still unwritten: nothing more is sent
	w.onControl([&] { out.writeLogs(); });
	ring(w, fed);
	writeOut(out);
	checkMessages(out, document["messages"]);
	CHECK(out.logs.size() == 3);
	CHECK(w.graph.calls == std::vector<std::string>{"read"}); // the logs answered without the main loop
}

TEST_CASE("graph-diagnostics.json: the Graph's diagnostics, then each change as graph.diagnostic",
          "[session][protocol][graph-diagnostics]") {
	const json document = fixture("graph-diagnostics");
	Fed fed;
	World w({}, fed.reads());
	w.graph.view = baseView();
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	const auto requests = requestsOf(document);
	REQUIRE(requests.size() == 2);
	fed.log.engineDiagnostic(
		{"ear.data-loop-wedged",
	     "node desk's barrier did not complete within 5000 ms: the data loop runs no invoke, so no "
	     "further engine change is applied; restart ear to recover",
	     {ear::DiagnosticField{"ms", 5000}}});
	w.receive(session, requests[0]); // graph.subscribe
	fed.log.mainLoopStalled(612, "pw_filter_destroy desk");
	ring(w, fed);
	fed.log.mainLoopResumed(1840);
	ring(w, fed);
	fed.log.graphLostCycles({.cutCycles = 9, .stalls = 1}, {.cutCycles = 9, .stalls = 1}, 48);
	ring(w, fed);
	fed.log.graphLostCycles({.cutCycles = 21, .stalls = 2}, {.cutCycles = 12, .stalls = 1}, 1000);
	ring(w, fed);
	// A removed node's configuration leaked at the close deadline, then closed late.
	fed.log.nodeAdded({"porch", "white", json::object()}, nullptr);
	fed.log.nodeRemoved("porch");
	fed.log.nodeDiagnostic(
		"porch", {.code = "ear.close-overdue",
	              .detail = "the configuration did not close within 2000 ms and is left running (1 loops open)"});
	ring(w, fed);
	const std::array late{ear::DiagnosticField{"ms", 2400}};
	fed.log.supersededDiagnostic("porch",
	                             {.code = "ear.close-late",
	                              .detail = "the configuration leaked at the close deadline closed 2400 ms after "
	                                        "its close began",
	                              .fields = {late.begin(), late.end()}});
	ring(w, fed);
	// A code no client knows yet, drawn by its msg.
	fed.feed.diagnosed({.kind = GraphDiagnosticNote::Kind::opens,
	                    .code = "ear.cosmic-flux",
	                    .t = "2026-11-09T10:00:09.000000Z",
	                    .msg = "ear.cosmic-flux: a code this client does not know",
	                    .detail = "a code this client does not know",
	                    .fields = {{"bits", "1"}}});
	ring(w, fed);
	w.receive(session, requests[1]); // graph.get: the kept list
	writeOut(out);
	checkMessages(out, document["messages"]);
}

TEST_CASE("A session's logs: one waits unwritten at a time, each takes at most 128 lines, the hub drains at most once "
          "per 33 ms, and a batch answers logs.subscribe in its place",
          "[session][logs]") {
	Fed fed;
	World w({}, fed.reads());
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.receive(
		session,
		R"([{"jsonrpc":"2.0","id":1,"method":"graph.get"},{"jsonrpc":"2.0","id":2,"method":"logs.subscribe","params":{"minLevel":"debug"}}])");
	REQUIRE(out.all.size() == 1);
	const json batch = json::parse(out.all[0]);
	REQUIRE(batch.size() == 2);
	CHECK(batch[0]["result"]["diagnostics"] == json::array());
	CHECK(batch[1]["result"] == json{{"epoch", "3f9c0a71d2e4b856"}, {"lines", json::array()}});

	for (int i = 0; i < 300; ++i) {
		fed.paced += std::chrono::seconds(1);
		fed.say(ear::LogLevel::debug, "stderr", std::to_string(i));
	}
	ring(w, fed);
	REQUIRE(out.logs.size() == 1);
	CHECK(json::parse(out.logs[0])["params"]["lines"].size() == logsLines);
	ring(w, fed);
	CHECK(out.logs.size() == 1); // its slot still holds one
	// Written within the pace: the next waits for the hub's next drain.
	w.onControl([&] { out.writeLogs(); });
	CHECK(out.logs.size() == 1);
	REQUIRE(fed.timers.live() == 1);
	CHECK(fed.timers.armed.back()->delay == logsPace);
	fed.timers.at += logsPace;
	w.onControl([&] { fed.timers.fire(); });
	REQUIRE(out.logs.size() == 2);
	const json second = json::parse(out.logs[1])["params"];
	CHECK(second["lines"][0]["seq"] == logsLines + 1);
	CHECK_FALSE(second.contains("missed"));
	// Written a pace later: at once.
	fed.timers.at += logsPace;
	w.onControl([&] { out.writeLogs(); });
	REQUIRE(out.logs.size() == 3);
	CHECK(json::parse(out.logs[2])["params"]["lines"].size() == 300 - 2 * logsLines);
}

TEST_CASE("logs.subscribe refuses an unknown member and a level it does not know, and is -32601 with no feed",
          "[session][logs]") {
	Fed fed;
	World w({}, fed.reads());
	RecordingOutbox out;
	ControlSession session(*w.hub, out);
	w.receive(session, R"({"jsonrpc":"2.0","id":1,"method":"logs.subscribe","params":{"since":3}})");
	w.receive(session, R"({"jsonrpc":"2.0","id":2,"method":"logs.subscribe","params":{"minLevel":2}})");
	REQUIRE(out.all.size() == 2);
	CHECK(json::parse(out.all[0])["error"]["code"] == invalidParams);
	CHECK(json::parse(out.all[1])["error"]["data"]["pointer"] == "/minLevel");

	World bare;
	RecordingOutbox bareOut;
	ControlSession plain(*bare.hub, bareOut);
	bare.receive(plain, R"({"jsonrpc":"2.0","id":1,"method":"logs.subscribe"})");
	REQUIRE(bareOut.all.size() == 1);
	CHECK(json::parse(bareOut.all[0])["error"]["code"] == methodNotFound);
}

TEST_CASE("A graph.subscribe snapshot carries the entries as they are, and only later changes follow it",
          "[session][graph-diagnostics]") {
	Fed fed;
	World w({}, fed.reads());
	w.graph.view = baseView();
	fed.log.mainLoopStalled(612, "");
	RecordingOutbox early;
	ControlSession first(*w.hub, early);
	w.receive(first, R"({"jsonrpc":"2.0","id":1,"method":"graph.subscribe"})");
	ring(w, fed); // the stall's ring, heard after the snapshot that already holds it
	REQUIRE(early.all.size() == 1);
	CHECK(json::parse(early.all[0])["result"]["diagnostics"][0]["active"] == true);
	fed.log.mainLoopResumed(700);
	ring(w, fed);
	REQUIRE(early.all.size() == 2);
	CHECK(json::parse(early.all[1])["params"]["active"] == false);
	// A session that never subscribed gets none; one that only read the graph neither.
	RecordingOutbox reader;
	ControlSession second(*w.hub, reader);
	w.receive(second, R"({"jsonrpc":"2.0","id":1,"method":"graph.get"})");
	fed.log.mainLoopStalled(900, "");
	ring(w, fed);
	CHECK(reader.all.size() == 1);
	CHECK(early.all.size() == 3);
}
