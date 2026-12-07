// The graph notifications and levels (docs/control-port.md): each
// encoder gives exactly the fixtures' texts.
#include <cstdio>
#include <deque>
#include <fstream>
#include <string>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/control/events.hpp"
#include "graph_file_fixture.hpp"

using namespace ear::control;
using nlohmann::json;

namespace {

json fixture(const std::string& name) {
	std::ifstream file(std::string(EAR_PROTOCOL_DIR) + "/" + name + ".json");
	REQUIRE(file);
	return json::parse(file);
}

json encoded(const GraphEvent& event) { return json::parse(encodeEvent(event)); }

} // namespace

TEST_CASE("Every graph notification encodes as edits.json has it", "[events][protocol]") {
	using ear::NodeState;
	using ear::control::testing::health;
	using ear::control::testing::reading;
	using Kind = ear::NodeCause::Kind;
	const json m = fixture("edits")["messages"];
	const ear::Route n2ToRecFr{{"n2", "noise.mono"}, {"rec", "record.right"}};
	const ear::Route n2ToTapeFl{{"n2", "noise.mono"}, {"tape", "record.left"}};
	const ear::FailureReason cannotOpen{ear::FailureReason::Code::startFailed,
	                                    "cannot open nope/t.wav: No such file or directory"};
	CHECK(encoded(NodeAdded{{"n2", "white", json::object()},
	                        ear::Ports{{{ear::Direction::output, "noise", {"mono"}}}},
	                        ear::NodeHealth{"n2"},
	                        reading(0)}) == m[1]);
	CHECK(encoded(NodeChanged{health("n2", NodeState::starting), reading(1)}) == m[2]);
	CHECK(encoded(NodeChanged{health("n2", NodeState::running), reading(2)}) == m[4]);
	CHECK(encoded(RouteAdded{n2ToRecFr}) == m[5]);
	CHECK(encoded(RouteChanged{{n2ToRecFr, ear::RouteMatch::pending, ""}}) == m[6]);
	CHECK(encoded(RouteChanged{{n2ToRecFr, ear::RouteMatch::linked, ""}}) == m[8]);
	CHECK(encoded(NodeAdded{{"tape", "file", {{"path", "nope/t.wav"}}},
	                        ear::Ports{{{ear::Direction::input, "record", {"left", "right"}}}},
	                        ear::NodeHealth{"tape"},
	                        reading(3)}) == m[9]);
	CHECK(encoded(NodeChanged{health("tape", NodeState::failed, cannotOpen), reading(5)}) == m[11]);
	CHECK(encoded(RouteChanged{
			  {n2ToTapeFl, ear::RouteMatch::refused, "the engine removed the link before it was active"}}) == m[16]);
	CHECK(encoded(NodeUpdated{"rec", {{"path", "y.wav"}}, false, ear::NodeOutcome::restart}) == m[17]);
	auto restarting = health("rec", NodeState::stopping);
	restarting.cause = ear::NodeCause{Kind::restarting, Kind::settings, {"path"}};
	CHECK(encoded(NodeChanged{restarting, reading(6)}) == m[18]);
	auto configuring = health("rec", NodeState::starting);
	configuring.cause = ear::NodeCause{Kind::settings, std::nullopt, {"path"}};
	CHECK(encoded(NodeChanged{configuring, reading(7)}) == m[19]);
	CHECK(encoded(RouteRemoved{n2ToRecFr}) == m[22]);
	CHECK(encoded(NodeRemoved{"noise"}) == m[25]);
	auto removing = health("noise", NodeState::stopping);
	removing.cause = ear::NodeCause{Kind::removing, std::nullopt, {}};
	CHECK(encoded(NodeChanged{removing, reading(9)}) == m[26]);
	CHECK(encoded(NodeStopped{"noise", 0}) == m[28]);
	CHECK(encoded(NodeGone{"noise", 0}) == m[29]);
}

TEST_CASE("counters.changed and a change of ports' node.updated encode as counters-changed.json has them",
          "[events][protocol][counters]") {
	const json m = fixture("counters-changed")["messages"];
	const std::vector<ear::NamedCounts> rec{{"rec", {.missedCycles = 33, .overruns = 3}}};
	CHECK(encoded(CountersChanged{{.cycles = 37500, .cutCycles = 41, .stalls = 2}, 218, rec}) == m[1]);
	const std::vector<ear::NamedCounts> two{{"desk", {.missedCycles = 12}}, {"ghost", {.missedCycles = 5}}};
	CHECK(encoded(CountersChanged{{.cycles = 56250, .cutCycles = 44, .stalls = 2}, 234, two}) == m[2]);
	const ear::Ports pair{{{ear::Direction::input, "play", ear::numbered(2)}}};
	const ear::Ports four{{{ear::Direction::input, "play", ear::numbered(4)}}};
	CHECK(encoded(NodeUpdated{"desk",
	                          {{"card", "MOTU"}, {"playback", 4}},
	                          false,
	                          ear::NodeOutcome::reshape,
	                          NodeReshaped{false, ear::portsMoved(pair, four), four}}) == m[3]);
	CHECK(encoded(CountersChanged{{.cycles = 75000, .cutCycles = 44, .stalls = 2}, 234, {}})["params"]["nodes"] ==
	      json::object()); // no node moved: the graph's alone
}

TEST_CASE("A node's title and labels are carried whole by node.added and node.updated, and absent when none",
          "[events][naming]") {
	ear::NodeSpec room{"FamilyRoom", "white", json::object()};
	room.display = {"Family Room", {{"noise.mono", "Hiss"}}};
	const json added = encoded(NodeAdded{room, ear::Ports{}, ear::healthFromSpec(room), {}})["params"];
	CHECK(added["title"] == "Family Room");
	CHECK(added["labels"] == json{{"noise.mono", "Hiss"}});
	NodeUpdated updated{"FamilyRoom", json::object(), false, ear::NodeOutcome::unchanged};
	updated.display = room.display;
	CHECK(encoded(updated)["params"] ==
	      json::parse(R"({"name":"FamilyRoom","settings":{},"applied":"unchanged","retuned":[],"title":"Family Room",
	                      "labels":{"noise.mono":"Hiss"}})"));
	updated.display = {};
	CHECK(encoded(updated)["params"] ==
	      json::parse(R"({"name":"FamilyRoom","settings":{},"applied":"unchanged","retuned":[]})"));
	ear::NodeSpec plain{"n", "white", json::object()};
	const json bare = encoded(NodeAdded{plain, ear::Ports{}, ear::healthFromSpec(plain), {}})["params"];
	CHECK_FALSE(bare.contains("title"));
	CHECK_FALSE(bare.contains("labels"));
}

TEST_CASE("node.updated says disabled only when true, and each outcome by its name", "[events][lifecycle]") {
	const json disabled = encoded(NodeUpdated{"porch", json::object(), true, ear::NodeOutcome::disable});
	CHECK(disabled["params"] ==
	      json::parse(R"({"name":"porch","settings":{},"applied":"disable","disabled":true,"retuned":[]})"));
	CHECK(encoded(NodeUpdated{"porch", json::object(), false, ear::NodeOutcome::enable})["params"] ==
	      json::parse(R"({"name":"porch","settings":{},"applied":"enable","retuned":[]})"));
	CHECK(outcomeName(ear::NodeOutcome::restart) == "restart");
	CHECK(outcomeName(ear::NodeOutcome::stored) == "stored");
	CHECK(outcomeName(ear::NodeOutcome::reshape) == "reshape");
	CHECK(outcomeName(ear::NodeOutcome::retune) == "retune");
	NodeUpdated retuned{"amp", {{"gainDb", -12}}, false, ear::NodeOutcome::retune};
	retuned.retuned = {"gainDb"};
	CHECK(encoded(retuned)["params"] ==
	      json::parse(R"({"name":"amp","settings":{"gainDb":-12},"applied":"retune","retuned":["gainDb"]})"));
}

TEST_CASE("Every lifecycle.json notification is one of these encoders' and every reply one of encodeCommandResult's",
          "[events][protocol][lifecycle]") {
	// The session replay (session_test.cpp) makes the fixture through the gateway; here each method it holds is one
	// ear sends, with the members docs/control-port.md#node-health gives it.
	const json document = fixture("lifecycle");
	for (const json& text : document["messages"]) {
		for (const json& message : text.is_array() ? text : json::array({text})) {
			if (!message.contains("method")) continue;
			const std::string method = message["method"];
			INFO(message.dump());
			CHECK((method == "node.added" || method == "node.state" || method == "node.updated" ||
			       method == "node.removed" || method == "node.stopped" || method == "node.gone"));
			if (method == "node.state" || method == "node.added")
				for (const char* member : {"state", "phase", "since", "wanted", "blockLost"})
					CHECK(message["params"].contains(member));
		}
	}
}

TEST_CASE("A levels notification holds every node given, linear to 4 decimals", "[events][levels][protocol]") {
	const json m = fixture("levels")["messages"];
	const std::vector<ear::NodeLevels> both{
		{"noise", 1600, {{"noise.mono", {0.99981F, 0.57712F}}}},
		{"rec", 1600, {{"record.left", {0.99978F, 0.57709F}}, {"record.right", {0.0F, 0.0F}}}},
	};
	CHECK(json::parse(encodeLevels(both)) == m[2]);
	const std::vector<ear::NodeLevels> recOnly{
		{"rec", 3200, {{"record.left", {0.9991F, 0.5779F}}, {"record.right", {0.0F, 0.0F}}}}};
	CHECK(json::parse(encodeLevels(recOnly)) == m[3]);
	CHECK(json::parse(encodeLevels({})) ==
	      json::parse(R"({"jsonrpc": "2.0", "method": "levels", "params": {"nodes": {}, "meters": {}}})"));
}

TEST_CASE("A levels notification carries each node's meter readings of the window, one decimal, a light true or false",
          "[events][levels][protocol][meters]") {
	using ear::MeterKind;
	const json m = fixture("levels")["messages"];
	const ear::NodeLevels rec{"rec", 4800, {{"record.left", {0.9991F, 0.5779F}}, {"record.right", {0.0F, 0.0F}}}};
	const std::vector<ear::NodeLevels> reading{
		{"probe",
	     4800,
	     {{"out.mono", {0.5F, 0.35362F}}},
	     {{"reduction", MeterKind::reduction, 4.2381F}, {"open", MeterKind::light, 1.0F}}},
		rec};
	CHECK(json::parse(encodeLevels(reading)) == m[4]);
	// Stopped: its ports' levels, silent, and no reading of either meter.
	const std::vector<ear::NodeLevels> stopped{{"probe", 6400, {{"out.mono", {0.0F, 0.0F}}}}, rec};
	CHECK(json::parse(encodeLevels(stopped)) == m[5]);
	// A light off is false; a node whose meters all have no reading is absent from meters.
	const json off = json::parse(encodeLevels(std::vector<ear::NodeLevels>{
		{"door", 1600, {}, {{"reduction", MeterKind::reduction, 90.0F}, {"open", MeterKind::light, 0.0F}}}}));
	CHECK(off["params"]["meters"] == json::parse(R"({"door": {"reduction": 90, "open": false}})"));
}

TEST_CASE("node.companionsChanged and node.added's companions encode as companions.json has them",
          "[events][protocol][companions]") {
	using ear::CompanionKind;
	const json m = fixture("companions")["messages"];
	const auto sink = [](const std::string& node, bool ready, std::uint64_t dropped) {
		return ear::CompanionView{.name = node + ".writer",
		                          .kind = CompanionKind::sink,
		                          .bank = "writer",
		                          .ready = ready,
		                          .dropped = dropped};
	};
	CHECK(encoded(NodeAdded{{"take", "file", {{"path", "take.wav"}}},
	                        ear::Ports{{{ear::Direction::input, "record", {"left", "right"}}}},
	                        ear::NodeHealth{"take"},
	                        ear::control::testing::reading(5)}) == m[1]); // after the snapshot's five nodes
	CHECK(encoded(NodeCompanionsChanged{"take", {sink("take", false, 0)}}) == m[3]);
	CHECK(encoded(NodeCompanionsChanged{"rec", {sink("rec", true, 4096)}}) == m[9]);
	CHECK(encoded(NodeCompanionsChanged{"rec", {}}) == m[17]);
	CHECK(encoded(NodeCompanionsChanged{
			  "fpp", {{.name = "fpp.rtp", .kind = CompanionKind::rtpReceiver, .bank = "from_rtp", .ready = false}}}) ==
	      m[32]);
	CHECK(encoded(NodeCompanionsChanged{
			  "fpp",
			  {{.name = "fpp.rtp",
	            .kind = CompanionKind::rtpReceiver,
	            .bank = "from_rtp",
	            .ready = true,
	            .retiring = true},
	           {.name = "fpp.rtp", .kind = CompanionKind::rtpReceiver, .bank = "from_rtp", .ready = false}}}) == m[25]);
}

TEST_CASE("node.statusChanged, node.eventRaised and node.diagnostic encode as status.json and diagnostics.json have "
          "them",
          "[events][protocol][status]") {
	std::deque<std::string> names; // the views a FieldValue, an event and a diagnostic keep
	const auto view = [&](const std::string& text) -> std::string_view { return names.emplace_back(text); };
	const auto valueOf = [](const json& value) -> ear::StatusValue {
		if (value.is_null()) return std::monostate{};
		if (value.is_boolean()) return value.get<bool>();
		if (value.is_number_integer()) return value.get<std::int64_t>();
		if (value.is_number()) return value.get<double>();
		return value.get<std::string>();
	};
	const auto fieldsOf = [&](const json& object) {
		std::vector<ear::FieldValue> fields;
		for (const auto& [key, value] : object.items()) fields.push_back({view(key), valueOf(value)});
		return fields;
	};
	/// "2026-11-08T10:01:52.004211Z" as a time point.
	const auto timeOf = [](const std::string& text) {
		int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, micros = 0;
		REQUIRE(std::sscanf(text.c_str(), "%d-%d-%dT%d:%d:%d.%dZ", &year, &month, &day, &hour, &minute, &second,
		                    &micros) == 7);
		using namespace std::chrono;
		return time_point_cast<system_clock::duration>(sys_days{std::chrono::year{year} / month / day} + hours{hour} +
		                                               minutes{minute} + seconds{second} + microseconds{micros});
	};
	std::size_t checked = 0;
	for (const std::string name : {"status", "diagnostics"}) {
		const json document = fixture(name);
		for (const json& message : document["messages"]) {
			if (!message.contains("method")) continue;
			const json& params = message["params"];
			const std::string method = message["method"];
			if (method == "node.statusChanged") {
				ear::control::NodeStatusChanged event{params["name"], fieldsOf(params["fields"]),
				                                      params.value("reset", false)};
				CHECK(encoded(event) == message);
				++checked;
			} else if (method == "node.eventRaised") {
				ear::RaisedEvent raised{.code = view(params["code"]),
				                        .severity = params["severity"] == "warn"    ? ear::EventSeverity::warn
				                                    : params["severity"] == "error" ? ear::EventSeverity::error
				                                                                    : ear::EventSeverity::info,
				                        .args = fieldsOf(params["args"]),
				                        .msg = params["msg"]};
				CHECK(encoded(ear::control::NodeEventRaised{params["name"], raised, timeOf(params["t"])}) == message);
				++checked;
			} else if (method == "node.diagnostic") {
				ear::NodeDiagnostic diagnostic{.code = view(params["code"]),
				                               .subject = params["subject"],
				                               .condition = true,
				                               .active = params["active"],
				                               .count = params["count"],
				                               .detail = params["detail"]};
				for (const auto& [key, value] : params.items())
					if (value.is_number_integer() && key != "count")
						diagnostic.fields.push_back({view(key), value.get<std::int64_t>()});
				CHECK(encoded(ear::control::NodeDiagnosed{params["name"], diagnostic, timeOf(params["t"])}) == message);
				++checked;
			}
		}
	}
	CHECK(checked == 15);
}
