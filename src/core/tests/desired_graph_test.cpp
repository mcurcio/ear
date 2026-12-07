// The desired graph's plan() and commit(), a whole wanted graph at a time, checked against a
// catalogue of test node types: the errors a plan returns, the events a commit sends and their
// order, and the catalogue's own boot-time check (docs/architecture.md#how-a-change-moves: adding, removing and
// updating, the name rule, observers first, close()). The old control calls' cases are kept as plans.
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/desired_graph.hpp"
#include "ear/core/lifecycle.hpp"

using namespace ear;
using json = nlohmann::json;

// Named, never unnamed: every table, row and spec a template is keyed on (settings_table.hpp, linkage).
namespace desired_graph_test {

/// What every type here answers at configure: these tests parse and plan, and never configure a node.
struct NeverStarted {
	template <class Create, class Checked> static Configured never(Create&, const Checked&) {
		return Configured::failed("not started in these tests");
	}
};

constexpr auto levelRow = setting::optional("level", setting::number(0, 100)).restarts("a test type restarts on it");
constexpr auto noise = bank::output<"noise">;
constexpr auto record = bank::input<"record">;
constexpr auto in = bank::input<"in">;
constexpr auto play = bank::input<"play">;
constexpr auto out = bank::output<"out">;

/// "source": output noise.mono. Settings {"bad": ...} are invalid for every type here: no table declares the key.
constexpr TypeSpec sourceSpec{.settings = SettingsTable<levelRow>{"source"}, .banks = Banks<noise>{}};
struct SourceType : NeverStarted {
	static Members<sourceSpec> ports(const CheckedOf<sourceSpec>&) { return {noise(members("mono"))}; }
	Configured configure(CreateOf<sourceSpec>& cx, const CheckedOf<sourceSpec>& s) { return never(cx, s); }
};

/// "sink": inputs record.left and record.right.
constexpr TypeSpec sinkSpec{.settings = SettingsTable<levelRow>{"sink"}, .banks = Banks<record>{}};
struct SinkType : NeverStarted {
	static Members<sinkSpec> ports(const CheckedOf<sinkSpec>&) { return {record(members("left", "right"))}; }
	Configured configure(CreateOf<sinkSpec>& cx, const CheckedOf<sinkSpec>& s) { return never(cx, s); }
};

/// A second type named "sink", whose input is in.a.
constexpr TypeSpec otherSinkSpec{.settings = SettingsTable<levelRow>{"sink"}, .banks = Banks<in>{}};
struct OtherSink : NeverStarted {
	static Members<otherSinkSpec> ports(const CheckedOf<otherSinkSpec>&) { return {in(members("a"))}; }
	Configured configure(CreateOf<otherSinkSpec>& cx, const CheckedOf<otherSinkSpec>& s) { return never(cx, s); }
};

/// Types whose names the catalogue refuses: "send-spin" and "Sink".
constexpr TypeSpec dashedSpec{.settings = SettingsTable<>{"send-spin"}, .banks = Banks<out>{}};
struct Dashed : NeverStarted {
	static Members<dashedSpec> ports(const CheckedOf<dashedSpec>&) { return {out(members(1))}; }
	Configured configure(CreateOf<dashedSpec>& cx, const CheckedOf<dashedSpec>& s) { return never(cx, s); }
};
constexpr TypeSpec upperSpec{.settings = SettingsTable<>{"Sink"}, .banks = Banks<out>{}};
struct Upper : NeverStarted {
	static Members<upperSpec> ports(const CheckedOf<upperSpec>&) { return {out(members(1))}; }
	Configured configure(CreateOf<upperSpec>& cx, const CheckedOf<upperSpec>& s) { return never(cx, s); }
};

/// Any text at all.
std::optional<std::string> anyText(std::string_view text) { return std::string(text); }

constexpr auto cardRow =
	setting::optional("card", setting::text<anyText>("text")).restarts("a test type restarts on it");
constexpr auto playbackRow =
	setting::defaulted("playback", setting::number(0, 64), 0).restarts("a test type restarts on it");
constexpr TypeSpec cardSpec{.settings = SettingsTable<cardRow, playbackRow>{"card"}, .banks = Banks<play>{}};

/// A sound-card-like type: {"card": <text>, "playback": <n>} declares inputs play.1..play.<n>,
/// so a new channel count changes its ports.
struct CardType : NeverStarted {
	static Members<cardSpec> ports(const CheckedOf<cardSpec>& settings) {
		return {play(members(settings.get<playbackRow>()))};
	}
	Configured configure(CreateOf<cardSpec>& cx, const CheckedOf<cardSpec>& s) { return never(cx, s); }
};

/// Text that throws when it reads "boom", as a type's parse with a bug.
std::optional<std::string> throwingText(std::string_view text) {
	if (text == "boom") throw std::runtime_error("parse blew up");
	return std::string(text);
}

constexpr auto modeRow =
	setting::optional("mode", setting::text<throwingText>("text")).restarts("a test type restarts on it");
constexpr TypeSpec faultySpec{.settings = SettingsTable<modeRow>{"faulty"}, .banks = Banks<out>{}};

/// A type with bugs: its row's parse throws for "boom", and its ports for {"mode": "make"}.
struct Faulty : NeverStarted {
	static Members<faultySpec> ports(const CheckedOf<faultySpec>& settings) {
		if (const auto mode = settings.get<modeRow>(); mode && *mode == "make")
			throw std::logic_error("no ports for it");
		return {out(members(1))};
	}
	Configured configure(CreateOf<faultySpec>& cx, const CheckedOf<faultySpec>& s) { return never(cx, s); }
};

constexpr auto portRow = setting::required("port", setting::number(1, 65535)).inPlace();
constexpr auto gainRow = setting::optional("gain", setting::number(0, 100)).inPlace();
constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, 8), 1).restarts("a test type restarts on it");
constexpr auto levelFamily = setting::indexed("level", channelsRow, setting::number(0, 100), 50).inPlace();
constexpr auto holdFamily =
	setting::indexed("hold", channelsRow, setting::boolean(), false).restarts("a test type restarts on it");
constexpr auto trimRow = setting::defaulted("trim", setting::decimal(-24.0, 24.0, "dB"), 0.0).live(setting::ramp(20));
constexpr auto mixFamily = setting::indexed("mix", channelsRow, setting::boolean(), false).live(setting::step);
constexpr TypeSpec movableSpec{
	.settings = SettingsTable<portRow, gainRow, channelsRow, levelFamily, holdFamily, trimRow, mixFamily>{"movable"},
	.banks = Banks<out>{}};
/// "movable": port, gain and each level.<n> change in place; channels makes its ports (outputs
/// out.1..out.<channels>); each hold.<n> restarts it; trim and each mix.<n> are live.
struct Movable : NeverStarted {
	static Members<movableSpec> ports(const CheckedOf<movableSpec>& settings) {
		return {out(members(settings.get<channelsRow>()))};
	}
	Configured configure(CreateOf<movableSpec>& cx, const CheckedOf<movableSpec>& s) { return never(cx, s); }
};

std::vector<std::unique_ptr<const NodeType>> testTypes() {
	std::vector<std::unique_ptr<const NodeType>> types;
	types.push_back(makeNodeType<movableSpec, Movable>());
	types.push_back(makeNodeType<cardSpec, CardType>());
	types.push_back(makeNodeType<sourceSpec, SourceType>());
	types.push_back(makeNodeType<sinkSpec, SinkType>());
	return types;
}

using Log = std::vector<std::string>;

std::string text(const Route& route) {
	return route.from.node + ":" + route.from.port + " -> " + route.to.node + ":" + route.to.port;
}

/// Records every event, and writes each one to `log` as "<tag> <event> <what>".
struct Recorder final : DesiredNodeListener, DesiredRouteListener {
	Log& log;
	std::string tag;
	std::vector<std::pair<NodeName, std::shared_ptr<const NodeConfig>>> nodes;
	std::vector<std::pair<NodeSpec, std::shared_ptr<const NodeConfig>>> updates;
	std::vector<Route> routes;
	Recorder(Log& l, std::string t) : log(l), tag(std::move(t)) {}
	void nodeAdded(const NodeSpec& node, std::shared_ptr<const NodeConfig> config) override {
		log.push_back(tag + " nodeAdded " + node.name);
		nodes.emplace_back(node.name, std::move(config));
	}
	void nodeUpdated(const NodeSpec& node, std::shared_ptr<const NodeConfig> config) override {
		log.push_back(tag + " nodeUpdated " + node.name);
		updates.emplace_back(node, std::move(config));
	}
	void nodeRemoved(const NodeName& node) override { log.push_back(tag + " nodeRemoved " + node); }
	void routeAdded(const Route& route) override {
		log.push_back(tag + " routeAdded " + text(route));
		routes.push_back(route);
	}
	void routeRemoved(const Route& route) override { log.push_back(tag + " routeRemoved " + text(route)); }
};

struct Fixture {
	NodeCatalogue catalogue{testTypes()};
	DesiredGraph graph{catalogue};
	Log log;
	Recorder recorder{log, "sub"};
	Fixture() {
		graph.subscribe(static_cast<DesiredNodeListener&>(recorder));
		graph.subscribe(static_cast<DesiredRouteListener&>(recorder));
	}
};

const Route noiseToFl{{"noise", "noise.mono"}, {"rec", "record.left"}};
const Route noiseToFr{{"noise", "noise.mono"}, {"rec", "record.right"}};
const Route hissToFl{{"hiss", "noise.mono"}, {"rec", "record.left"}};

const NodeSpec noiseSpec{"noise", "source", json::object()};
const NodeSpec recSpec{"rec", "sink", json::object()};
NodeSpec deskSpec(int playback) { return {"desk", "card", {{"card", "MOTU"}, {"playback", playback}}}; }
const Route noiseToDesk1{{"noise", "noise.mono"}, {"desk", "play.1"}};

/// Plans `nodes` and `routes` and commits the plan, which must be accepted.
void apply(DesiredGraph& graph, const std::vector<NodeSpec>& nodes, const std::vector<Route>& routes) {
	auto plan = graph.plan(nodes, routes);
	REQUIRE(plan.has_value());
	REQUIRE(graph.commit(std::move(*plan)).has_value());
}

template <class Error> const Error& planErrorOf(const std::expected<Plan, CommandError>& result) {
	REQUIRE_FALSE(result.has_value());
	REQUIRE(std::holds_alternative<Error>(result.error()));
	return std::get<Error>(result.error());
}

} // namespace desired_graph_test
using namespace desired_graph_test;

TEST_CASE("A wanted node of a known type is added once and told once", "[desired_graph]") {
	Fixture f;
	apply(f.graph, {noiseSpec}, {});
	REQUIRE(f.recorder.nodes.size() == 1);
	CHECK(f.recorder.nodes[0].first == "noise");
	CHECK(f.recorder.nodes[0].second->ports().outputs() == std::vector<PortName>{"noise.mono"});

	SECTION("the same spec again is an empty plan") {
		auto plan = f.graph.plan(std::vector<NodeSpec>{noiseSpec}, std::vector<Route>{});
		REQUIRE(plan.has_value());
		CHECK(plan->empty());
		CHECK(f.recorder.nodes.size() == 1);
	}
	SECTION("a node that is no type's, or with invalid settings, is refused and changes nothing") {
		CHECK(planErrorOf<UnknownNodeType>(f.graph.plan(std::vector<NodeSpec>{{"noise", "pink", {}}}, {})).type ==
		      "pink");
		const auto result = f.graph.plan(std::vector<NodeSpec>{{"noise", "source", {{"bad", true}}}}, {});
		const auto& invalid = planErrorOf<InvalidSettings>(result);
		CHECK(invalid.node == "noise");
		CHECK(invalid.detail == "unknown key bad");
		CHECK(f.recorder.nodes.size() == 1);
		CHECK(f.graph.nodes().at(0).spec == noiseSpec);
	}
}

TEST_CASE("A type that throws at parse refuses the edit as invalid settings, and the graph runs on as it was",
          "[desired_graph][type-throw]") {
	std::vector<std::unique_ptr<const NodeType>> types = testTypes();
	types.push_back(makeNodeType<faultySpec, Faulty>());
	NodeCatalogue catalogue{std::move(types)};
	DesiredGraph graph{catalogue};
	apply(graph, {noiseSpec}, {});
	for (const auto& [mode, detail] : std::vector<std::pair<std::string, std::string>>{
			 {"boom", "faulty threw: parse blew up"}, {"make", "faulty threw: no ports for it"}}) {
		INFO(mode);
		const auto result = graph.plan(std::vector<NodeSpec>{noiseSpec, {"bad", "faulty", {{"mode", mode}}}}, {});
		const auto& invalid = planErrorOf<InvalidSettings>(result);
		CHECK(invalid.node == "bad");
		CHECK(invalid.detail == detail);
		REQUIRE(graph.nodes().size() == 1);
		CHECK(graph.nodes().at(0).spec == noiseSpec);
	}
	apply(graph, {noiseSpec, {"good", "faulty", {{"mode", "quiet"}}}}, {}); // the type is refused only where it threw
	CHECK(graph.nodes().size() == 2);
}

TEST_CASE("A wanted route is checked at both ends: node, port and direction", "[desired_graph]") {
	Fixture f;
	const std::vector<NodeSpec> both{noiseSpec, recSpec};
	const auto refused = [&](const Route& route) { return f.graph.plan(both, std::vector<Route>{route}); };

	CHECK(planErrorOf<UnknownNode>(refused({{"hiss", "noise.mono"}, {"rec", "record.left"}})).node == "hiss");
	CHECK(planErrorOf<UnknownNode>(refused({{"noise", "noise.mono"}, {"tape", "record.left"}})).node == "tape");
	CHECK(planErrorOf<UnknownPort>(refused({{"noise", "noise.mono"}, {"rec", "FX"}})).port == PortRef{"rec", "FX"});
	CHECK(planErrorOf<UnknownPort>(refused({{"noise", "L"}, {"rec", "record.left"}})).port == PortRef{"noise", "L"});

	const Route backwards{{"rec", "record.left"}, {"noise", "noise.mono"}};
	CHECK(planErrorOf<WrongDirection>(refused(backwards)).route == backwards);
	const Route inputToInput{{"rec", "record.left"}, {"rec", "record.right"}};
	CHECK(planErrorOf<WrongDirection>(refused(inputToInput)).route == inputToInput);
	const Route outputToOutput{{"noise", "noise.mono"}, {"noise", "noise.mono"}};
	CHECK(planErrorOf<WrongDirection>(refused(outputToOutput)).route == outputToOutput);

	CHECK(f.log.empty());
}

TEST_CASE("The catalogue finds types by name and refuses two types with one name", "[catalogue]") {
	const NodeCatalogue catalogue{testTypes()};
	REQUIRE(catalogue.find("sink") != nullptr);
	CHECK(catalogue.find("sink")->name() == "sink");
	CHECK(catalogue.find("pink") == nullptr);

	auto types = testTypes();
	types.push_back(makeNodeType<otherSinkSpec, OtherSink>());
	CHECK_THROWS_AS(NodeCatalogue{std::move(types)}, std::invalid_argument);
}

TEST_CASE("The catalogue refuses a type whose name is not 1 or more of [a-z0-9]", "[catalogue]") {
	// "send-spin" with node "x" and "send" with node "spin-x" would name one store file, send-spin-x.<suffix>.
	const auto refused = [](std::unique_ptr<const NodeType> made) {
		auto types = testTypes();
		const std::string name(made->name());
		types.push_back(std::move(made));
		CHECK_THROWS_WITH(NodeCatalogue{std::move(types)},
		                  "node catalogue: a node type's name is 1 or more of [a-z0-9], not \"" + name + "\"");
	};
	refused(makeNodeType<dashedSpec, Dashed>());
	refused(makeNodeType<upperSpec, Upper>());
}

TEST_CASE("Command errors have one code each and describe what they name", "[command_error]") {
	const Route route{{"rec", "record.left"}, {"noise", "noise.mono"}};
	const std::vector<std::pair<CommandError, std::string>> cases{
		{UnknownNodeType{"pink"}, "unknown-node-type pink"},
		{InvalidSettings{"rec", "path: missing"}, "invalid-settings rec: path: missing"},
		{DuplicateNode{"rec"}, "duplicate-node rec"},
		{UnknownNode{"tape"}, "unknown-node tape"},
		{UnknownPort{{"rec", "FX"}}, "unknown-port rec:FX"},
		{WrongDirection{route}, "wrong-direction rec:record.left -> noise:noise.mono"},
		{InvalidName{"a.b"}, "invalid-name a.b"},
		{UnknownRoute{{{"noise", "noise.mono"}, {"rec", "record.right"}}},
	     "unknown-route noise:noise.mono -> rec:record.right"},
		{Stopping{}, "stopping"},
	};
	for (const auto& [error, text] : cases) {
		CHECK(describe(error) == text);
		const std::string code(errorCode(error));
		CHECK((text == code || text.starts_with(code + " ")));
	}
}

TEST_CASE("A route no longer wanted is removed alone, and it can be wanted again", "[desired_graph]") {
	Fixture f;
	apply(f.graph, {noiseSpec, recSpec}, {noiseToFl, noiseToFr});
	f.log.clear();

	apply(f.graph, {noiseSpec, recSpec}, {noiseToFr});
	CHECK(f.log == Log{"sub routeRemoved noise:noise.mono -> rec:record.left"});
	CHECK(f.graph.routes() == std::vector<Route>{noiseToFr});

	apply(f.graph, {noiseSpec, recSpec}, {noiseToFl, noiseToFr});
	CHECK(f.log.back() == "sub routeAdded noise:noise.mono -> rec:record.left");
}

TEST_CASE("A node no longer wanted goes after each of its routes, and the name can come back", "[desired_graph]") {
	Fixture f;
	const NodeSpec hissSpec{"hiss", "source", json::object()};
	apply(f.graph, {noiseSpec, hissSpec, recSpec}, {noiseToFl, noiseToFr, hissToFl});
	f.log.clear();

	apply(f.graph, {hissSpec, recSpec}, {hissToFl});
	CHECK(f.log == Log{"sub routeRemoved noise:noise.mono -> rec:record.left",
	                   "sub routeRemoved noise:noise.mono -> rec:record.right", "sub nodeRemoved noise"});
	CHECK(f.graph.routes() == std::vector<Route>{hissToFl});
	REQUIRE(f.graph.nodes().size() == 2);
	CHECK(f.graph.nodes()[0].spec.name == "hiss");
	CHECK(f.graph.nodes()[1].spec.name == "rec");

	apply(f.graph, {{"noise", "source", {{"level", 2}}}, hissSpec, recSpec}, {noiseToFl, hissToFl});
	CHECK(f.log == Log{"sub routeRemoved noise:noise.mono -> rec:record.left",
	                   "sub routeRemoved noise:noise.mono -> rec:record.right", "sub nodeRemoved noise",
	                   "sub nodeAdded noise", "sub routeAdded noise:noise.mono -> rec:record.left"});

	SECTION("a node with no routes is removed alone") {
		apply(f.graph, {{"noise", "source", {{"level", 2}}}, hissSpec, recSpec, {"lone", "source", json::object()}},
		      {noiseToFl, hissToFl});
		f.log.clear();
		apply(f.graph, {{"noise", "source", {{"level", 2}}}, hissSpec, recSpec}, {noiseToFl, hissToFl});
		CHECK(f.log == Log{"sub nodeRemoved lone"});
	}
}

TEST_CASE("New settings with the same ports update the node, which records the new spec", "[desired_graph]") {
	Fixture f;
	apply(f.graph, {{"rec", "sink", {{"level", 1}}}}, {});
	f.log.clear();

	SECTION("invalid settings change nothing") {
		CHECK(planErrorOf<InvalidSettings>(f.graph.plan(std::vector<NodeSpec>{{"rec", "sink", {{"bad", true}}}}, {}))
		          .node == "rec");
		CHECK(f.log.empty());
		CHECK(f.graph.nodes().at(0).spec.settings == NodeSettings{{"level", 1}});
	}
	SECTION("new settings with the same ports") {
		apply(f.graph, {{"rec", "sink", {{"level", 2}}}}, {});
		CHECK(f.log == Log{"sub nodeUpdated rec"});
		REQUIRE(f.recorder.updates.size() == 1);
		CHECK(f.recorder.updates[0].first == NodeSpec{"rec", "sink", {{"level", 2}}});
		CHECK(f.recorder.updates[0].second != f.recorder.nodes.at(0).second); // a new config
		CHECK(f.recorder.updates[0].second->ports().inputs() == std::vector<PortName>{"record.left", "record.right"});
		CHECK(f.graph.nodes().at(0).spec.settings == NodeSettings{{"level", 2}});
		// The recorded spec is the new one: wanting it again is an empty plan.
		auto again = f.graph.plan(std::vector<NodeSpec>{{"rec", "sink", {{"level", 2}}}}, {});
		REQUIRE(again.has_value());
		CHECK(again->empty());
	}
	SECTION("a new title, labels or disabled alone keeps the node's config: the type never parses them") {
		NodeSpec titled{"rec", "sink", {{"level", 1}}};
		titled.display.title = "The take";
		titled.display.labels["record.left"] = "Left in";
		apply(f.graph, {titled}, {});
		REQUIRE(f.recorder.updates.size() == 1);
		CHECK(f.recorder.updates[0].first == titled);
		titled.disabled = true;
		apply(f.graph, {titled}, {});
		REQUIRE(f.recorder.updates.size() == 2);
		CHECK(f.recorder.updates[0].second == f.recorder.nodes.at(0).second); // the same config
		CHECK(f.recorder.updates[1].second == f.recorder.nodes.at(0).second);
	}
}

TEST_CASE("A node name is 1-64 characters of letters, digits, '_' and '-'", "[desired_graph]") {
	Fixture f;
	for (const std::string& name : {std::string(), std::string(65, 'a'), std::string("a.b"), std::string("a b"),
	                                std::string("a:b"), std::string("rec/1")}) {
		INFO(name);
		CHECK(planErrorOf<InvalidName>(f.graph.plan(std::vector<NodeSpec>{{name, "source", {}}}, {})).node == name);
	}
	CHECK(f.log.empty());
	apply(f.graph, {{"noise-1_A", "source", json::object()}, {std::string(64, 'z'), "source", json::object()}}, {});
	CHECK(f.log.size() == 2);
}

TEST_CASE("Observers hear every change before any subscriber, whatever the registration order", "[desired_graph]") {
	Fixture f; // its recorder subscribed first
	Recorder observer{f.log, "obs"};
	f.graph.observe(static_cast<DesiredNodeListener&>(observer));
	f.graph.observe(static_cast<DesiredRouteListener&>(observer));

	apply(f.graph, {noiseSpec, recSpec}, {});
	apply(f.graph, {noiseSpec, {"rec", "sink", {{"level", 2}}}}, {noiseToFl});
	apply(f.graph, {noiseSpec}, {});

	CHECK(f.log == Log{
					   "obs nodeAdded noise",
					   "sub nodeAdded noise",
					   "obs nodeAdded rec",
					   "sub nodeAdded rec",
					   "obs nodeUpdated rec",
					   "sub nodeUpdated rec",
					   "obs routeAdded noise:noise.mono -> rec:record.left",
					   "sub routeAdded noise:noise.mono -> rec:record.left",
					   "obs routeRemoved noise:noise.mono -> rec:record.left",
					   "sub routeRemoved noise:noise.mono -> rec:record.left",
					   "obs nodeRemoved rec",
					   "sub nodeRemoved rec",
				   });
}

TEST_CASE("After close() plan and commit return stopping, and reads still answer", "[desired_graph]") {
	Fixture f;
	apply(f.graph, {noiseSpec, recSpec}, {noiseToFl});
	auto plan = f.graph.plan(std::vector<NodeSpec>{noiseSpec}, std::vector<Route>{});
	REQUIRE(plan.has_value());
	f.log.clear();

	(void)f.graph.close();
	(void)f.graph.close(); // again: another proof, nothing changes

	CHECK(std::holds_alternative<Stopping>(
		f.graph.plan(std::vector<NodeSpec>{noiseSpec, recSpec}, std::vector<Route>{noiseToFl})
			.error())); // even the same graph
	const auto committed = f.graph.commit(std::move(*plan));
	REQUIRE_FALSE(committed.has_value());
	CHECK(std::holds_alternative<Stopping>(committed.error()));
	CHECK(f.log.empty());

	const auto nodes = f.graph.nodes();
	REQUIRE(nodes.size() == 2);
	CHECK(nodes[0].spec == noiseSpec);
	CHECK(nodes[0].ports.outputs() == std::vector<PortName>{"noise.mono"});
	CHECK(nodes[1].spec == recSpec);
	CHECK(f.graph.routes() == std::vector<Route>{noiseToFl});
}

TEST_CASE("plan from empty to a full graph commits every change in the fixed order", "[desired_graph][plan]") {
	Fixture f;
	Recorder observer{f.log, "obs"};
	f.graph.observe(static_cast<DesiredNodeListener&>(observer));
	f.graph.observe(static_cast<DesiredRouteListener&>(observer));
	const std::vector<NodeSpec> nodes{recSpec, noiseSpec, deskSpec(2)};
	const std::vector<Route> routes{noiseToDesk1, noiseToFl};

	auto plan = f.graph.plan(nodes, routes);
	REQUIRE(plan.has_value());
	CHECK_FALSE(plan->empty());
	CHECK(f.log.empty()); // plan changes nothing
	CHECK(f.graph.nodes().empty());
	REQUIRE(f.graph.commit(std::move(*plan)).has_value());

	CHECK(f.log == Log{"obs nodeAdded desk", "sub nodeAdded desk", "obs nodeAdded noise", "sub nodeAdded noise",
	                   "obs nodeAdded rec", "sub nodeAdded rec", "obs routeAdded noise:noise.mono -> desk:play.1",
	                   "sub routeAdded noise:noise.mono -> desk:play.1",
	                   "obs routeAdded noise:noise.mono -> rec:record.left",
	                   "sub routeAdded noise:noise.mono -> rec:record.left"});
	CHECK(f.graph.nodes().size() == 3);
	CHECK(f.graph.routes() == std::vector<Route>{noiseToDesk1, noiseToFl});
}

TEST_CASE("plan of what the graph holds is empty, and its commit tells nobody", "[desired_graph][plan]") {
	Fixture f;
	apply(f.graph, {noiseSpec, recSpec}, {noiseToFl});
	f.log.clear();

	SECTION("the same spec") {
		auto plan = f.graph.plan(std::vector<NodeSpec>{recSpec, noiseSpec}, std::vector<Route>{noiseToFl});
		REQUIRE(plan.has_value());
		CHECK(plan->empty());
		REQUIRE(f.graph.commit(std::move(*plan)).has_value());
		CHECK(f.log.empty());
	}
	SECTION("identical routes are one route") {
		auto plan = f.graph.plan(std::vector<NodeSpec>{noiseSpec, recSpec}, std::vector<Route>{noiseToFl, noiseToFl});
		REQUIRE(plan.has_value());
		CHECK(plan->empty());
	}
}

TEST_CASE("plan with new settings and the same ports updates the node and keeps its routes", "[desired_graph][plan]") {
	Fixture f;
	apply(f.graph, {noiseSpec, deskSpec(2)}, {noiseToDesk1});
	f.log.clear();

	NodeSpec usb = deskSpec(2);
	usb.settings["card"] = "USB2";
	apply(f.graph, {noiseSpec, usb}, {noiseToDesk1});
	CHECK(f.log == Log{"sub nodeUpdated desk"});
	REQUIRE(f.recorder.updates.size() == 1);
	CHECK(f.recorder.updates[0].first == usb);
	CHECK(f.graph.routes() == std::vector<Route>{noiseToDesk1});
}

TEST_CASE(
	"plan with other ports and the same type reshapes the node and keeps its routes, and another type replaces it",
	"[desired_graph][plan][reshape]") {
	Fixture f;
	apply(f.graph, {noiseSpec, recSpec, deskSpec(2)}, {noiseToDesk1, noiseToFl});
	f.log.clear();

	apply(f.graph, {noiseSpec, recSpec, deskSpec(4)}, {noiseToDesk1, noiseToFl});
	CHECK(f.log == Log{"sub nodeUpdated desk"}); // told by nodeChanged, a reshape, whose default is nodeUpdated
	REQUIRE(f.recorder.updates.size() == 1);
	CHECK(f.recorder.updates[0].second->ports().inputs().size() == 4);

	SECTION("another type under the same name is a replacement") {
		f.log.clear();
		apply(f.graph, {noiseSpec, recSpec, {"desk", "sink", json::object()}}, {noiseToFl});
		CHECK(f.log ==
		      Log{"sub routeRemoved noise:noise.mono -> desk:play.1", "sub nodeRemoved desk", "sub nodeAdded desk"});
	}
}

TEST_CASE("plan removes what is no longer wanted, routes before nodes", "[desired_graph][plan]") {
	Fixture f;
	apply(f.graph, {noiseSpec, recSpec}, {noiseToFl, noiseToFr});
	f.log.clear();

	apply(f.graph, {recSpec, {"hiss", "source", json::object()}}, {hissToFl});
	CHECK(f.log == Log{"sub routeRemoved noise:noise.mono -> rec:record.left",
	                   "sub routeRemoved noise:noise.mono -> rec:record.right", "sub nodeRemoved noise",
	                   "sub nodeAdded hiss", "sub routeAdded hiss:noise.mono -> rec:record.left"});
}

TEST_CASE("plan refuses a wanted graph the catalogue or the ports refuse, and changes nothing",
          "[desired_graph][plan]") {
	Fixture f;
	apply(f.graph, {noiseSpec, deskSpec(4)}, {{{"noise", "noise.mono"}, {"desk", "play.4"}}});
	f.log.clear();

	SECTION("a wanted route to a port that is gone") {
		const Route toFour{{"noise", "noise.mono"}, {"desk", "play.4"}};
		const auto plan = f.graph.plan(std::vector<NodeSpec>{noiseSpec, deskSpec(2)}, std::vector<Route>{toFour});
		CHECK(planErrorOf<UnknownPort>(plan).port == toFour.to);
		CHECK(errorCode(plan.error()) == "unknown-port");
	}
	SECTION("two wanted nodes share a name") {
		const auto plan = f.graph.plan(std::vector<NodeSpec>{noiseSpec, noiseSpec}, std::vector<Route>{});
		CHECK(planErrorOf<DuplicateNode>(plan).node == "noise");
		CHECK(errorCode(plan.error()) == "duplicate-node");
	}
	SECTION("the first error found, nodes before routes") {
		const auto plan =
			f.graph.plan(std::vector<NodeSpec>{noiseSpec, {"x.y", "source", json::object()}, {"z", "nope", {}}},
		                 std::vector<Route>{{{"gone", "noise.mono"}, {"noise", "noise.mono"}}});
		CHECK(planErrorOf<InvalidName>(plan).node == "x.y");
	}
	SECTION("each node and route error") {
		CHECK(planErrorOf<UnknownNodeType>(f.graph.plan(std::vector<NodeSpec>{{"z", "nope", {}}}, {})).type == "nope");
		CHECK(
			planErrorOf<InvalidSettings>(f.graph.plan(std::vector<NodeSpec>{{"z", "source", {{"bad", 1}}}}, {})).node ==
			"z");
		CHECK(planErrorOf<UnknownNode>(f.graph.plan(std::vector<NodeSpec>{recSpec}, std::vector<Route>{noiseToFl}))
		          .node == "noise");
		CHECK(planErrorOf<WrongDirection>(
				  f.graph.plan(std::vector<NodeSpec>{noiseSpec, recSpec},
		                       std::vector<Route>{{{"rec", "record.left"}, {"noise", "noise.mono"}}}))
		          .route.from.node == "rec");
	}
	CHECK(f.log.empty());
	CHECK(f.graph.nodes().size() == 2);
	CHECK(f.graph.nodes()[0].ports.inputs().size() == 4);
}

TEST_CASE("commit of a stale plan or of another graph's plan is a wiring bug", "[desired_graph][plan]") {
	Fixture f;
	auto plan = f.graph.plan(std::vector<NodeSpec>{noiseSpec}, std::vector<Route>{});
	REQUIRE(plan.has_value());

	SECTION("the graph changed since the plan was made") {
		apply(f.graph, {recSpec}, {});
		f.log.clear();
		CHECK_THROWS_AS(f.graph.commit(std::move(*plan)), std::logic_error);
		CHECK(f.log.empty());
	}
	SECTION("a plan made on another graph") {
		DesiredGraph other{f.catalogue};
		CHECK_THROWS_AS(other.commit(std::move(*plan)), std::logic_error);
		CHECK(other.nodes().empty());
	}
	SECTION("a plan committed already") {
		auto again = f.graph.plan(std::vector<NodeSpec>{noiseSpec}, std::vector<Route>{});
		REQUIRE(again.has_value());
		REQUIRE(f.graph.commit(std::move(*plan)).has_value());
		CHECK_THROWS_AS(f.graph.commit(std::move(*again)), std::logic_error);
	}
}

namespace desired_graph_test {

/// Records nodeChanged with its outcome and keys, and every other node event, in one log.
struct ChangeRecorder final : DesiredNodeListener, DesiredRouteListener {
	Log log;
	void nodeAdded(const NodeSpec& node, std::shared_ptr<const NodeConfig>) override {
		log.push_back("nodeAdded " + node.name + (node.disabled ? " disabled" : ""));
	}
	void nodeUpdated(const NodeSpec& node, std::shared_ptr<const NodeConfig>) override {
		log.push_back("nodeUpdated " + node.name);
	}
	void nodeChanged(const NodeSpec& node, std::shared_ptr<const NodeConfig>, const NodeChange& change) override {
		static constexpr const char* names[] = {"restart",     "disable", "enable",    "stored",
		                                        "reconfigure", "reshape", "unchanged", "retune"};
		std::string keys;
		for (const auto& key : change.keys) keys += " " + key;
		for (const auto& retune : change.retuned)
			keys += " ~" + retune.key + " " + retune.from.dump() + "->" + retune.to.dump();
		std::string ports;
		if (change.portsChanged())
			ports = " ports " + std::to_string(change.oldPorts.inputs().size() + change.oldPorts.outputs().size()) +
			        "->" + std::to_string(change.ports.inputs().size() + change.ports.outputs().size()) +
			        (change.inPlace ? " in place" : "");
		log.push_back("nodeChanged " + node.name + " " + names[static_cast<int>(change.outcome)] +
		              (node.disabled ? " disabled" : "") + keys + ports);
	}
	void nodeRemoved(const NodeName& node) override { log.push_back("nodeRemoved " + node); }
	void routeAdded(const Route& route) override { log.push_back("routeAdded " + text(route)); }
	void routeRemoved(const Route& route) override { log.push_back("routeRemoved " + text(route)); }
};

NodeSpec disabledSpec(NodeSpec spec, bool disabled = true) {
	spec.disabled = disabled;
	return spec;
}

using Outcomes = std::vector<std::pair<NodeName, NodeOutcome>>;

} // namespace desired_graph_test

TEST_CASE("A changed disabled is a disable, an enable or stored, told by nodeChanged in the commit's order",
          "[desired_graph]") {
	NodeCatalogue catalogue{testTypes()};
	DesiredGraph graph{catalogue};
	ChangeRecorder recorder;
	graph.subscribe(static_cast<DesiredNodeListener&>(recorder));
	graph.subscribe(static_cast<DesiredRouteListener&>(recorder));
	apply(graph, {noiseSpec, recSpec, deskSpec(2)}, {noiseToFl});
	recorder.log.clear();

	SECTION("false to true: disable, with no key changed; routes kept") {
		auto plan = graph.plan(std::vector<NodeSpec>{noiseSpec, disabledSpec(recSpec), deskSpec(2)},
		                       std::vector<Route>{noiseToFl});
		REQUIRE(plan.has_value());
		CHECK(plan->outcomes() == Outcomes{{"rec", NodeOutcome::disable}});
		REQUIRE(graph.commit(std::move(*plan)).has_value());
		CHECK(recorder.log == Log{"nodeChanged rec disable disabled"});
		CHECK(graph.nodes()[2].spec.disabled);
		CHECK(graph.routes() == std::vector<Route>{noiseToFl});
	}
	SECTION("true to false: enable; true to true with other settings: stored; false to false: restart, with its keys") {
		apply(graph, {disabledSpec(noiseSpec), recSpec, disabledSpec(deskSpec(2))}, {noiseToFl});
		recorder.log.clear();
		NodeSpec desk = disabledSpec(deskSpec(2));
		desk.settings["card"] = "USB2";
		const NodeSpec rec{"rec", "sink", {{"level", 3}}};
		auto plan = graph.plan(std::vector<NodeSpec>{noiseSpec, rec, desk}, std::vector<Route>{noiseToFl});
		REQUIRE(plan.has_value());
		CHECK(plan->outcomes() ==
		      Outcomes{{"desk", NodeOutcome::stored}, {"noise", NodeOutcome::enable}, {"rec", NodeOutcome::restart}});
		REQUIRE(graph.commit(std::move(*plan)).has_value());
		CHECK(recorder.log == Log{"nodeChanged desk stored disabled card", "nodeChanged noise enable",
		                          "nodeChanged rec restart level"});
	}
	SECTION("a disabled node equal to the held one is no change") {
		apply(graph, {noiseSpec, disabledSpec(recSpec), deskSpec(2)}, {noiseToFl});
		recorder.log.clear();
		auto plan = graph.plan(std::vector<NodeSpec>{noiseSpec, disabledSpec(recSpec), deskSpec(2)},
		                       std::vector<Route>{noiseToFl});
		REQUIRE(plan.has_value());
		CHECK(plan->empty());
		CHECK(plan->outcomes().empty());
	}
	SECTION("nodeChanged comes where nodeUpdated came: after removals, before additions and routes") {
		const NodeSpec hiss{"hiss", "source", json::object()};
		auto plan =
			graph.plan(std::vector<NodeSpec>{hiss, disabledSpec(recSpec), deskSpec(2)}, std::vector<Route>{hissToFl});
		REQUIRE(plan.has_value());
		REQUIRE(graph.commit(std::move(*plan)).has_value());
		CHECK(recorder.log == Log{"routeRemoved noise:noise.mono -> rec:record.left", "nodeRemoved noise",
		                          "nodeChanged rec disable disabled", "nodeAdded hiss",
		                          "routeAdded hiss:noise.mono -> rec:record.left"});
	}
}

TEST_CASE("A change of a node's title or labels alone is unchanged (stored when disabled), with no key",
          "[desired_graph]") {
	NodeCatalogue catalogue{testTypes()};
	DesiredGraph graph{catalogue};
	ChangeRecorder recorder;
	graph.subscribe(static_cast<DesiredNodeListener&>(recorder));
	graph.subscribe(static_cast<DesiredRouteListener&>(recorder));
	apply(graph, {noiseSpec, recSpec, disabledSpec(deskSpec(2))}, {noiseToFl});
	recorder.log.clear();

	NodeSpec rec = recSpec;
	rec.display.title = "The take";
	rec.display.labels["record.left"] = "Left in";
	NodeSpec desk = disabledSpec(deskSpec(2));
	desk.display.labels["play.9"] = "a port the node lacks now"; // kept, never judged
	auto plan = graph.plan(std::vector<NodeSpec>{noiseSpec, rec, desk}, std::vector<Route>{noiseToFl});
	REQUIRE(plan.has_value());
	CHECK(plan->outcomes() == Outcomes{{"desk", NodeOutcome::stored}, {"rec", NodeOutcome::unchanged}});
	REQUIRE(graph.commit(std::move(*plan)).has_value());
	CHECK(recorder.log == Log{"nodeChanged desk stored disabled", "nodeChanged rec unchanged"});
	const auto nodes = graph.nodes();
	const auto held = std::ranges::find(nodes, NodeName("rec"), [](const WantedNode& n) { return n.spec.name; });
	REQUIRE(held != nodes.end());
	CHECK(held->spec.display == rec.display);
	CHECK(graph.routes() == std::vector<Route>{noiseToFl});

	SECTION("the same display again is no change") {
		auto again = graph.plan(std::vector<NodeSpec>{noiseSpec, rec, desk}, std::vector<Route>{noiseToFl});
		REQUIRE(again.has_value());
		CHECK(again->empty());
	}
}

TEST_CASE("A change of ports keeps its disabled change's outcome: stored on a node staying disabled, reshape on one "
          "enabled, each told by nodeChanged with the ports before and after",
          "[desired_graph][reshape]") {
	NodeCatalogue catalogue{testTypes()};
	DesiredGraph graph{catalogue};
	ChangeRecorder recorder;
	graph.subscribe(static_cast<DesiredNodeListener&>(recorder));
	graph.subscribe(static_cast<DesiredRouteListener&>(recorder));

	const auto replaceOutcome = [&](bool was, bool now) {
		apply(graph, {disabledSpec(deskSpec(2), was)}, {});
		recorder.log.clear();
		auto plan = graph.plan(std::vector<NodeSpec>{disabledSpec(deskSpec(4), now)}, std::vector<Route>{});
		REQUIRE(plan.has_value());
		const auto outcomes = plan->outcomes();
		REQUIRE(graph.commit(std::move(*plan)).has_value());
		REQUIRE(recorder.log.size() == 1);
		CHECK(recorder.log[0].starts_with("nodeChanged desk"));
		CHECK(recorder.log[0].ends_with(" playback ports 2->4"));
		REQUIRE(outcomes.size() == 1);
		return outcomes[0].second;
	};
	CHECK(replaceOutcome(true, true) == NodeOutcome::stored);    // disabled before and after: its block reshaped alone
	CHECK(replaceOutcome(false, false) == NodeOutcome::reshape); // enabled before and after: a reshape
	CHECK(replaceOutcome(false, true) == NodeOutcome::disable);  // the change disables it
	CHECK(replaceOutcome(true, false) == NodeOutcome::enable);   // the change enables it
}

TEST_CASE("nodeChanged's default tells nodeUpdated, so a listener that tells no outcome apart sees an update",
          "[desired_graph]") {
	Fixture f;
	apply(f.graph, {noiseSpec}, {});
	f.log.clear();
	apply(f.graph, {disabledSpec(noiseSpec)}, {});
	CHECK(f.log == Log{"sub nodeUpdated noise"});
	REQUIRE(f.recorder.updates.size() == 1);
	CHECK(f.recorder.updates[0].first.disabled);
}

TEST_CASE("A replace (another type under the name) is told through nodeReplacing and nodeReplaced", "[desired_graph]") {
	struct ReplaceRecorder final : DesiredNodeListener {
		Log log;
		void nodeAdded(const NodeSpec& node, std::shared_ptr<const NodeConfig>) override {
			log.push_back("nodeAdded " + node.name);
		}
		void nodeUpdated(const NodeSpec& node, std::shared_ptr<const NodeConfig>) override {
			log.push_back("nodeUpdated " + node.name);
		}
		void nodeRemoved(const NodeName& node) override { log.push_back("nodeRemoved " + node); }
		void nodeReplacing(const NodeName& node, const NodeChange& change) override {
			log.push_back("nodeReplacing " + node + text(change));
		}
		void nodeReplaced(const NodeSpec& node, std::shared_ptr<const NodeConfig>, const NodeChange& change) override {
			log.push_back("nodeReplaced " + node.name + text(change));
		}
		static std::string text(const NodeChange& change) {
			std::string line;
			for (const auto& key : change.keys) line += " " + key;
			return line;
		}
	};
	NodeCatalogue catalogue{testTypes()};
	DesiredGraph graph{catalogue};
	ReplaceRecorder recorder;
	graph.subscribe(recorder);
	apply(graph, {deskSpec(2)}, {});
	recorder.log.clear();
	apply(graph, {deskSpec(4)}, {});
	CHECK(recorder.log == Log{"nodeUpdated desk"}); // a reshape is no replace
	recorder.log.clear();
	apply(graph, {NodeSpec{"desk", "source", json::object()}}, {});
	CHECK(recorder.log == Log{"nodeReplacing desk card playback", "nodeReplaced desk card playback"});
}

TEST_CASE("A change whose every key is marked inPlace is a reconfigure, and one restart-only key makes it a restart",
          "[desired_graph][inPlace]") {
	NodeCatalogue catalogue{testTypes()};
	DesiredGraph graph{catalogue};
	ChangeRecorder recorder;
	graph.subscribe(static_cast<DesiredNodeListener&>(recorder));
	graph.subscribe(static_cast<DesiredRouteListener&>(recorder));
	const auto movable = [](json settings, bool disabled = false) {
		return NodeSpec{"fpp", "movable", std::move(settings), disabled};
	};
	apply(graph, {movable({{"port", 5004}})}, {});
	recorder.log.clear();
	const auto planned = [&](const NodeSpec& spec) {
		auto plan = graph.plan(std::vector<NodeSpec>{spec}, std::vector<Route>{});
		REQUIRE(plan.has_value());
		const Outcomes outcomes = plan->outcomes();
		REQUIRE(graph.commit(std::move(*plan)).has_value());
		return outcomes;
	};

	SECTION("every changed key in place gives reconfigure, with its keys") {
		CHECK(planned(movable({{"port", 5006}, {"gain", 3}})) == Outcomes{{"fpp", NodeOutcome::reconfigure}});
		CHECK(recorder.log == Log{"nodeChanged fpp reconfigure gain port"});
	}
	SECTION("one restart-only key gives restart") {
		CHECK(planned(movable({{"port", 5006}, {"channels", 1}})) == Outcomes{{"fpp", NodeOutcome::restart}});
	}
	SECTION("a disabled node stays stored, and an enable or disable is still its own") {
		CHECK(planned(movable({{"port", 5004}}, true)) == Outcomes{{"fpp", NodeOutcome::disable}});
		CHECK(planned(movable({{"port", 5006}}, true)) == Outcomes{{"fpp", NodeOutcome::stored}});
		CHECK(planned(movable({{"port", 5008}})) == Outcomes{{"fpp", NodeOutcome::enable}});
	}
	SECTION("a change of ports is a reshape, in place only when every changed key is") {
		CHECK(planned(movable({{"port", 5006}, {"channels", 2}})) == Outcomes{{"fpp", NodeOutcome::reshape}});
		REQUIRE(recorder.log.size() == 1);
		CHECK(recorder.log[0] == "nodeChanged fpp reshape channels port ports 1->2");
		const NodeType& type = *catalogue.find("movable");
		const Ports one = type.parse("fpp", {{"port", 5004}}).value()->ports();
		const Ports two = type.parse("fpp", {{"port", 5004}, {"channels", 2}}).value()->ports();
		CHECK(changeOf(type, {"gain"}, false, false, one, two).inPlace);
		CHECK_FALSE(changeOf(type, {"channels"}, false, false, one, two).inPlace);
		CHECK_FALSE(changeOf(type, {}, false, false, one, two).inPlace);
		CHECK(changeOf(type, {"gain"}, true, true, one, two).outcome == NodeOutcome::stored);
	}
	SECTION("a family member's change is planned by its family's mark") {
		CHECK(planned(movable({{"port", 5004}, {"level.1", 10}})) == Outcomes{{"fpp", NodeOutcome::reconfigure}});
		CHECK(recorder.log == Log{"nodeChanged fpp reconfigure level.1"});
		// A member above the count is kept and planned alike: inactive is only the code's view.
		CHECK(planned(movable({{"port", 5004}, {"level.1", 10}, {"level.8", 20}})) ==
		      Outcomes{{"fpp", NodeOutcome::reconfigure}});
		CHECK(planned(movable({{"port", 5004}, {"level.1", 10}, {"level.8", 20}, {"hold.2", true}})) ==
		      Outcomes{{"fpp", NodeOutcome::restart}});
		const NodeType& type = *catalogue.find("movable");
		CHECK(type.changeOf("level.8") == setting::Change::inPlace);
		CHECK(type.changeOf("hold.1") == setting::Change::restart);
		CHECK(type.changeOf("level.9") == setting::Change::restart); // above the maximum: no member
		CHECK(type.kindOf("hold.3") == SettingKind::boolean);
		CHECK_FALSE(type.kindOf("level.01").has_value());
	}
	SECTION("live keys are retuned beside the outcome the others decide, and alone they are a retune") {
		CHECK(planned(movable({{"port", 5004}, {"trim", -3.5}})) == Outcomes{{"fpp", NodeOutcome::retune}});
		CHECK(recorder.log == Log{"nodeChanged fpp retune ~trim 0.0->-3.5"});
		recorder.log.clear();
		CHECK(planned(movable({{"port", 5006}, {"trim", -3.5}, {"mix.1", true}})) ==
		      Outcomes{{"fpp", NodeOutcome::reconfigure}});
		CHECK(recorder.log == Log{"nodeChanged fpp reconfigure port ~mix.1 false->true"});
		recorder.log.clear();
		// A mixed change of ports: the reshape its other keys ask (a restart: channels restarts), the live key beside it.
		CHECK(planned(movable({{"port", 5006}, {"channels", 2}, {"trim", 1}, {"mix.1", true}})) ==
		      Outcomes{{"fpp", NodeOutcome::reshape}});
		CHECK(recorder.log == Log{"nodeChanged fpp reshape channels ~trim -3.5->1.0 ports 1->2"});
		recorder.log.clear();
		CHECK(planned(movable({{"port", 5006}, {"channels", 2}, {"trim", 1}, {"mix.1", true}, {"hold.1", true}})) ==
		      Outcomes{{"fpp", NodeOutcome::restart}});
		recorder.log.clear();
		// A disabled node stays stored, its live keys retuned: they seed the configuration its enable makes.
		CHECK(planned(movable({{"port", 5006}, {"channels", 2}, {"trim", 1}, {"mix.1", true}, {"hold.1", true}},
		                      true)) == Outcomes{{"fpp", NodeOutcome::disable}});
		recorder.log.clear();
		CHECK(planned(movable({{"port", 5006}, {"channels", 2}, {"trim", 2}, {"mix.1", true}, {"hold.1", true}},
		                      true)) == Outcomes{{"fpp", NodeOutcome::stored}});
		CHECK(recorder.log == Log{"nodeChanged fpp stored disabled ~trim 1.0->2.0"});
		const NodeType& type = *catalogue.find("movable");
		const Ports one = type.parse("fpp", {{"port", 5004}}).value()->ports();
		const NodeChange mixed = changeOf(type, {"gain", "mix.2", "trim"}, false, false, one, one);
		CHECK(mixed.outcome == NodeOutcome::reconfigure);
		CHECK(mixed.keys == std::vector<std::string>{"gain"});
		REQUIRE(mixed.retuned.size() == 2);
		CHECK(mixed.retuned[0].key == "mix.2");
		CHECK(mixed.retuned[1].key == "trim");
		CHECK(changeOf(type, {"trim"}, false, false, one, one).keys.empty());
		CHECK(type.liveValueAsSetting("mix.2", 1) == json(true));
		CHECK(type.liveValueAsSetting("gain", 1).is_null());
	}
	SECTION("outcomeFor is the plan's rule: no key is unchanged, an unknown key is restart-only") {
		const NodeType& type = *catalogue.find("movable");
		CHECK(outcomeFor(type, std::vector<std::string>{"gain"}, false, false) == NodeOutcome::reconfigure);
		CHECK(outcomeFor(type, std::vector<std::string>{}, false, false) == NodeOutcome::unchanged);
		CHECK(outcomeFor(type, std::vector<std::string>{"gain", "volume"}, false, false) == NodeOutcome::restart);
		CHECK(outcomeFor(type, std::vector<std::string>{"gain"}, true, true) == NodeOutcome::stored);
		CHECK(outcomeFor(type, std::vector<std::string>{"trim", "mix.3"}, false, false) == NodeOutcome::retune);
		CHECK(outcomeFor(type, std::vector<std::string>{"trim"}, true, true) == NodeOutcome::stored);
		CHECK(outcomeFor(type, std::vector<std::string>{"trim", "hold.1"}, false, false) == NodeOutcome::restart);
	}
}
