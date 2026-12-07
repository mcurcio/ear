// ear.conf end to end (docs/graph-file.md): the
// real out/ear boots from a graph file folder; every request goes through the graph file keeper;
// editor edits are made at the source and written back, and a hand edit wins; a file with errors, or
// one the graph refuses, runs nothing and ear stays up; the folder's limits hold. Every wait is
// for an event (a line ear prints, a message, ear's exit); a deadline only fails a test.
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "ear_system.hpp"

namespace {

using namespace ear::test;

/// The record's example (docs/graph-file.md#edits-at-the-source) at `rate`: noise -> rec:record.left,
/// and two cards ear cannot open, desk (with a route) and porch.
std::string recordExample(std::uint32_t rate = 48000) {
	return "graph {\n    rate " + std::to_string(rate) + R"(hz;
    block_size 256;
}
@set $ch 2;                      # comments survive every edit
@snippet card_out $id {          # written once, used by both cards
    card $id;
    playback $ch;
}
node white noise;
node file rec { path "take1.wav"; }
node card desk { @use card_out MOTU; }
node card porch { @use card_out USB2; }
route noise:noise.mono rec:record.left;
route noise:noise.mono desk:play.1;
)";
}

const std::string commentLine = "@set $ch 2;                      # comments survive every edit";

std::string replaced(std::string text, const std::string& from, const std::string& to) {
	const auto at = text.find(from);
	REQUIRE(at != std::string::npos);
	return text.replace(at, from.size(), to);
}

bool isFileChange(const json& message) { return message.value("method", "") == "graphFile.changed"; }

bool isNodeEvent(const json& message) { return message.value("method", "").starts_with("node."); }

/// The first graphFile.changed at or after `from`, read as it arrives.
json nextFileChange(Rpc& rpc, std::size_t from) { return rpc.waitFor(isFileChange, from); }

/// The diagnostic codes of a GraphFile's JSON.
std::vector<std::string> codesOf(const json& file) {
	std::vector<std::string> codes;
	for (const auto& d : file["diagnostics"]) codes.push_back(d["code"].get<std::string>());
	return codes;
}

/// Nothing ear sent or printed holds `text`.
void checkNowhere(const std::string& text, const Rpc& rpc, const ChildProcess& process,
                  const std::vector<json>& replies) {
	CHECK(json(rpc.notifications).dump().find(text) == std::string::npos);
	CHECK(json(replies).dump().find(text) == std::string::npos);
	CHECK(process.raw().find(text) == std::string::npos);
}

/// Ready once the keeper's first offer is told (its status line), whatever it says.
const Ear::Ready firstOffer{"graph-file disk ", true};

} // namespace

TEST_CASE("T1: ear boots from the record's example, and the cards fail and keep their routes", "[system][graph-file]") {
	TempDirectory directory;
	writeGraphFile(directory,
	               recordExample(44100)); // not the flags' default, so the file's rate shows
	Ear ear(directory, {linkedLine("noise:noise.mono", "rec:record.left")});
	auto& process = ear.process();
	INFO("ear printed:\n" << process.output());
	CHECK(process.waitForLineStartingWith("node desk failed engine-refused: ", deadline));
	CHECK(process.waitForLineStartingWith("node porch failed engine-refused: ", deadline));

	Rpc rpc(ear.port());
	const json graph = rpc.call("graph.get")["result"];
	INFO(graph.dump());
	CHECK(graph["graphFrequency"] == 44100);
	CHECK(graph["blockSize"] == 256);
	REQUIRE(graph["nodes"].size() == 4);
	CHECK(graph["nodes"][0]["name"] == "desk");
	CHECK(graph["nodes"][0]["settings"] == json{{"card", "MOTU"}, {"playback", 2}});
	CHECK(graph["nodes"][0]["state"] == "failed");
	CHECK(graph["nodes"][2]["name"] == "porch");
	CHECK(graph["nodes"][2]["state"] == "failed");
	REQUIRE(graph["routes"].size() == 2);
	CHECK(graph["routes"][0]["to"] == json{{"node", "desk"}, {"port", "play.1"}});
	CHECK(graph["routes"][1]["to"] == json{{"node", "rec"}, {"port", "record.left"}});
	CHECK(graph["routes"][1]["status"] == "linked");

	// The recording window: until the WAV holds the second of noise the check below needs half of.
	CHECK(waitForNoiseSecond(directory.recordings() / "take1.wav", 0, 44100));
	CHECK(ear.stop(rpc) == 0);
	CHECK(process.hasLine("node rec removed dropped=0"));
	checkNoiseOnOneChannel(directory.recordings() / "take1.wav", 0, 44100);

	// A card that cannot open makes alsa-lib and PipeWire say so: through ear's handler and pw_log, both are records
	// (docs/output-records.md), and nothing ear printed is anything but a record.
	CHECK(process.plainLines().empty());
	const auto logged = [&](const std::string& source) {
		for (const json& record : process.records())
			if (record["kind"] == "log" && record["source"] == source && record.value("unattributed", false))
				return true;
		return false;
	};
	CHECK(logged("alsa-lib"));
	CHECK(logged("pipewire"));
}

TEST_CASE("T2: an editor edit is announced, applied, answered and written back, and a hand edit wins",
          "[system][graph-file]") {
	TempDirectory directory;
	writeGraphFile(directory, recordExample());
	Ear ear(directory, {linkedLine("noise:noise.mono", "rec:record.left")});
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	REQUIRE(rpc.call("graph.subscribe").contains("result"));
	REQUIRE(rpc.call("graphFile.subscribe").contains("result"));

	std::size_t from = rpc.notifications.size();
	const json reply = rpc.call("node.update", {{"name", "rec"}, {"settings", {{"path", "take2.wav"}}}});
	INFO("notifications: " << json(rpc.notifications).dump());
	CHECK(reply["result"] == json::object());
	const std::size_t changed = rpc.indexOf("graphFile.changed", {{"cause", "edit"}}, from);
	const std::size_t updated =
		rpc.indexOf("node.updated", {{"name", "rec"}, {"settings", {{"path", "take2.wav"}}}}, from);
	REQUIRE(changed < rpc.notifications.size()); // both before the reply
	REQUIRE(updated < rpc.notifications.size());
	CHECK(changed < updated);
	const std::string version = rpc.notifications[changed]["params"]["version"].get<std::string>();

	CHECK(ear.process().waitForLine("graph-file written " + version, deadline));
	const std::string written = readText(directory.graphFile());
	CHECK(written.find("path \"take2.wav\";") != std::string::npos);
	CHECK(written.find(commentLine) != std::string::npos);
	CHECK(written == rpc.notifications[changed]["params"]["text"]);

	// A hand edit, saved by rename: the next file change is the disk's, then the graph follows it.
	from = rpc.notifications.size();
	const std::string hand = replaced(written, "take2.wav", "take3.wav");
	writeGraphFile(directory, hand);
	const json disk = nextFileChange(rpc, from);
	CHECK(disk["params"]["cause"] == "disk");
	CHECK(disk["params"]["text"] == hand);
	CHECK(rpc.indexOf("graphFile.changed", json::object(), from) ==
	      rpc.indexOf("graphFile.changed", {{"cause", "disk"}}, from));
	rpc.waitFor(
		[](const json& m) {
			return Rpc::matches(m, "node.updated", {{"name", "rec"}, {"settings", {{"path", "take3.wav"}}}});
		},
		from);
	CHECK(ear.stop(rpc) == 0);
	CHECK(readText(directory.graphFile()) == hand);
}

TEST_CASE("node-text.json against the real ear: where each node is written, node.setText's and node.addText's "
          "replies, and only their statements written",
          "[system][graph-file][node-text]") {
	std::ifstream fixtureFile(std::string(EAR_PROTOCOL_DIR) + "/node-text.json");
	REQUIRE(fixtureFile);
	const json document = json::parse(fixtureFile);
	const json& messages = document["messages"];
	const json& boot = messages[0]["result"];
	/// The fixture's reply to `id`, and the graphFile.changed it has before that reply (null when none).
	const auto expectedFor = [&](const json& id) {
		json changed;
		for (const json& message : messages) {
			if (message.value("method", "") == "graphFile.changed") changed = message["params"];
			if (message.contains("id") && message["id"] == id) return std::pair{message, changed};
			if (message.contains("id")) changed = nullptr;
		}
		FAIL("node-text.json has no reply to " << id);
		return std::pair{json(), json()};
	};

	TempDirectory directory;
	writeGraphFile(directory, boot["text"].get<std::string>());
	Ear ear(directory, {linkedLine("noise:noise.mono", "rec:record.left")});
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	const json file = rpc.call("graphFile.subscribe")["result"];
	CHECK(file["text"] == boot["text"]);
	CHECK(file["nodeTexts"] == boot["nodeTexts"]); // the real reader's places are the fixture's
	REQUIRE(rpc.call("graph.subscribe").contains("result"));
	// The fixture's versions (v1, v2, ...) are this ear's, in the order they appear.
	std::map<std::string, std::string> versions{{"v1", file["version"].get<std::string>()}};
	std::string last = versions["v1"];

	const auto requests = document["requests"];
	for (std::size_t i = 2; i < requests.size(); ++i) {
		const json request = json::parse(requests[i].get<std::string>());
		json params = request["params"];
		params["version"] = versions.at(params["version"].get<std::string>());
		const std::size_t from = rpc.notifications.size();
		const json reply = rpc.call(request["method"].get<std::string>(), params);
		const auto [expected, expectedChange] = expectedFor(request["id"]);
		INFO("request " << request.dump() << "\nreply " << reply.dump());
		if (expected.contains("error")) {
			CHECK(reply["error"] == expected["error"]);
			continue;
		}
		CHECK(reply["result"] == expected["result"]);
		REQUIRE(expectedChange.is_object());
		const std::size_t changed = rpc.indexOf("graphFile.changed", {{"cause", "edit"}}, from);
		REQUIRE(changed < rpc.notifications.size()); // before the reply
		const json& got = rpc.notifications[changed]["params"];
		CHECK(got["text"] == expectedChange["text"]);
		CHECK(got["nodeTexts"] == expectedChange["nodeTexts"]);
		last = got["version"].get<std::string>();
		versions[expectedChange["version"].get<std::string>()] = last;
	}
	CHECK(versions.size() == 3); // the setText and the addText each made one
	CHECK(rpc.indexOf("node.updated", {{"name", "rec"}, {"settings", {{"path", "take2.wav"}}}}) <
	      rpc.notifications.size());
	CHECK(rpc.indexOf("node.added", {{"name", "rec2"}, {"settings", {{"path", "take5.wav"}}}}) <
	      rpc.notifications.size());
	CHECK(ear.process().waitForLine("graph-file written " + last, deadline));
	CHECK(readText(directory.graphFile()) == document["file"]["text"]); // every other byte as it was
	CHECK(ear.stop(rpc) == 0);
}

TEST_CASE("naming.json against the real ear: titles and labels read, set and cleared at the source, each edit's "
          "node.updated or node.added carrying them whole, and only their lines written",
          "[system][graph-file][naming]") {
	std::ifstream fixtureFile(std::string(EAR_PROTOCOL_DIR) + "/naming.json");
	REQUIRE(fixtureFile);
	const json document = json::parse(fixtureFile);
	const json& messages = document["messages"];
	const json& boot = messages[0]["result"];
	/// The fixture's reply to `id`, and its graphFile.changed, node.updated and node.added before that reply.
	const auto expectedFor = [&](const json& id) {
		json told = json::array();
		for (const json& message : messages) {
			const std::string method = message.value("method", "");
			if (method == "graphFile.changed" || method == "node.updated" || method == "node.added")
				told.push_back(message);
			if (message.contains("id") && message["id"] == id) return std::pair{message, told};
			if (message.contains("id")) told = json::array();
		}
		FAIL("naming.json has no reply to " << id);
		return std::pair{json(), json()};
	};

	TempDirectory directory;
	writeGraphFile(directory, boot["text"].get<std::string>());
	Ear ear(directory, {linkedLine("noise:noise.mono", "rec:record.left")});
	INFO("ear printed:\n" << ear.process().output());
	// Both enabled nodes running before the subscribe, so any node.state of theirs from here on is an edit's.
	REQUIRE(ear.process().waitForLine("node noise running", deadline));
	REQUIRE(ear.process().waitForLine("node rec running", deadline));
	Rpc rpc(ear.port());
	const json file = rpc.call("graphFile.subscribe")["result"];
	CHECK(file["text"] == boot["text"]);
	const json graph = rpc.call("graph.subscribe")["result"];
	const std::size_t edits = rpc.notifications.size();
	const json& bootGraph = messages[1]["result"];
	REQUIRE(graph["nodes"].size() == bootGraph["nodes"].size());
	for (std::size_t i = 0; i < graph["nodes"].size(); ++i) { // the real reader's titles and labels are the fixture's
		CHECK(graph["nodes"][i].value("title", json()) == bootGraph["nodes"][i].value("title", json()));
		CHECK(graph["nodes"][i].value("labels", json()) == bootGraph["nodes"][i].value("labels", json()));
	}
	std::string last = file["version"].get<std::string>();

	const auto requests = document["requests"];
	for (std::size_t i = 2; i < requests.size(); ++i) {
		const json request = json::parse(requests[i].get<std::string>());
		const std::size_t from = rpc.notifications.size();
		const json reply = rpc.call(request["method"].get<std::string>(), request["params"]);
		const auto [expected, told] = expectedFor(request["id"]);
		INFO("request " << request.dump() << "\nreply " << reply.dump());
		if (expected.contains("error")) {
			CHECK(reply["error"] == expected["error"]);
			continue;
		}
		CHECK(reply["result"] == expected["result"]);
		for (const json& one : told) { // each told before the reply, with the members a client keeps
			const std::string method = one["method"].get<std::string>();
			const std::size_t at = rpc.indexOf(method, {{"name", one["params"].value("name", "")}}, from);
			if (method == "graphFile.changed") {
				const std::size_t changed = rpc.indexOf(method, {{"cause", "edit"}}, from);
				REQUIRE(changed < rpc.notifications.size());
				const json& got = rpc.notifications[changed]["params"];
				CHECK(got["text"] == one["params"]["text"]);
				CHECK(got["nodeTexts"] == one["params"]["nodeTexts"]);
				last = got["version"].get<std::string>();
				continue;
			}
			REQUIRE(at < rpc.notifications.size());
			const json& got = rpc.notifications[at]["params"];
			for (const char* member : {"title", "labels", "settings", "applied", "disabled"})
				CHECK(got.value(member, json()) == one["params"].value(member, json()));
		}
		if (told.empty()) CHECK(rpc.indexOf("graphFile.changed", json::object(), from) == rpc.notifications.size());
	}
	// A title or label restarts and retunes nothing (docs/control-port.md#titles-and-labels): the last request's added
	// node running, after every title and label edit was answered, and no node.state of another node since the boot.
	rpc.waitFor([](const json& m) { return Rpc::matches(m, "node.state", {{"name", "hiss"}, {"state", "running"}}); },
	            edits);
	INFO("notifications: " << json(rpc.notifications).dump());
	for (std::size_t i = edits; i < rpc.notifications.size(); ++i) {
		const json& one = rpc.notifications[i];
		if (one.value("method", "") == "node.state") CHECK(one["params"]["name"] == "hiss");
	}
	CHECK(ear.process().waitForLine("graph-file written " + last, deadline));
	CHECK(readText(directory.graphFile()) == document["file"]["text"]); // every other byte as it was
	CHECK(ear.stop(rpc) == 0);
}

TEST_CASE("T3: a hand typo stops edits until a fixing graphFile.set, and the graph keeps running",
          "[system][graph-file]") {
	TempDirectory directory;
	writeGraphFile(directory, recordExample());
	Ear ear(directory, {linkedLine("noise:noise.mono", "rec:record.left")});
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	REQUIRE(rpc.call("graph.subscribe").contains("result"));
	REQUIRE(rpc.call("graphFile.subscribe").contains("result"));

	std::size_t from = rpc.notifications.size();
	writeGraphFile(directory, replaced(recordExample(), R"(path "take1.wav"; })", R"(path "take1.wav" })"));
	const json typo = nextFileChange(rpc, from);
	INFO("notifications: " << json(rpc.notifications).dump());
	CHECK(typo["params"]["cause"] == "disk");
	REQUIRE_FALSE(typo["params"]["diagnostics"].empty());
	CHECK(typo["params"]["diagnostics"][0]["severity"] == "error");
	CHECK(ear.process().waitForLineStartingWith("graph-file error ", deadline));

	const json refused = rpc.call("node.update", {{"name", "rec"}, {"settings", {{"path", "take2.wav"}}}});
	CHECK(refused["error"]["data"]["code"] == "file-invalid");
	for (std::size_t i = from; i < rpc.notifications.size(); ++i) CHECK_FALSE(isNodeEvent(rpc.notifications[i]));

	from = rpc.notifications.size();
	const json fixed = rpc.call("graphFile.set", {{"text", replaced(recordExample(), "take1.wav", "take2.wav")},
	                                              {"version", typo["params"]["version"]}});
	CHECK(fixed["result"] == json::object());
	CHECK(rpc.indexOf("node.updated", {{"name", "rec"}, {"settings", {{"path", "take2.wav"}}}}, from) <
	      rpc.notifications.size());
	CHECK(ear.stop(rpc) == 0);
}

TEST_CASE("T4: ear.conf as a symlink out is unreadable, and nothing is written through it", "[system][graph-file]") {
	TempDirectory directory;
	const std::string secret = "node white secret_outside_text;\n";
	const auto outside = directory.path() / "outside.conf";
	std::ofstream(outside) << secret;
	std::filesystem::create_directories(directory.config());
	std::filesystem::create_symlink("../outside.conf", directory.graphFile());
	Ear ear(directory, firstOffer);
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	std::vector<json> replies;

	replies.push_back(rpc.call("graphFile.subscribe"));
	const json file = replies.back()["result"];
	CHECK(file["text"] == "");
	CHECK(codesOf(file) == std::vector<std::string>{"ear/unreadable-file"});

	const std::size_t from = rpc.notifications.size();
	replies.push_back(
		rpc.call("graphFile.set", {{"text", graphFileText("node white n;\n")}, {"version", file["version"]}}));
	INFO("replies: " << json(replies).dump() << "\nnotifications: " << json(rpc.notifications).dump());
	CHECK(replies.back()["result"] == json::object());
	const json edit = nextFileChange(rpc, from);
	CHECK(edit["params"].contains("writeFailed"));
	replies.push_back(rpc.call("graphFile.get"));
	CHECK(replies.back()["result"].contains("writeFailed"));

	CHECK(ear.stop(rpc) == 0);
	CHECK(readText(outside) == secret);
	CHECK(std::filesystem::is_symlink(directory.graphFile()));
	checkNowhere("secret_outside_text", rpc, ear.process(), replies);
}

TEST_CASE("T4: an @include of a file outside is refused without reading it", "[system][graph-file]") {
	TempDirectory directory;
	std::ofstream(directory.path() / "outside.conf") << "node white secret_outside_text;\n";
	writeGraphFile(directory, noiseToRec("record.left", "@include \"../outside.conf\";\n"));
	Ear ear(directory, firstOffer);
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	std::vector<json> replies{rpc.call("graphFile.get"), rpc.call("graph.get")};
	CHECK(codesOf(replies[0]["result"]) == std::vector<std::string>{"ear/include-unsupported"});
	CHECK(replies[1]["result"]["nodes"].empty());
	CHECK(ear.stop(rpc) == 0);
	checkNowhere("secret_outside_text", rpc, ear.process(), replies);
}

TEST_CASE("T5: a boot with a typo runs nothing, shows the diagnostic and stops cleanly", "[system][graph-file]") {
	TempDirectory directory;
	writeGraphFile(directory, replaced(noiseToRec(), "node white noise;", "node white noise"));
	Ear ear(directory, {"graph-file error ", true});
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	CHECK(rpc.call("graph.get")["result"]["nodes"].empty());
	const json file = rpc.call("graphFile.get")["result"];
	INFO(file.dump());
	REQUIRE_FALSE(file["diagnostics"].empty());
	CHECK(file["diagnostics"][0]["severity"] == "error");
	CHECK_FALSE(file.contains("running"));
	CHECK(ear.stop(rpc) == 0);
}

TEST_CASE("T6: a boot with a route to an undeclared port runs nothing and shows where", "[system][graph-file]") {
	TempDirectory directory;
	writeGraphFile(directory, noiseToRec("FX")); // line 7: route noise:noise.mono rec:FX;
	Ear ear(directory, {"graph-file refused unknown-port at 7:1"});
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	CHECK(rpc.call("graph.get")["result"]["nodes"].empty());
	const json file = rpc.call("graphFile.get")["result"];
	INFO(file.dump());
	CHECK(file["refusal"] ==
	      json{{"code", "unknown-port"}, {"message", "unknown-port rec:FX"}, {"line", 7}, {"column", 1}});
	CHECK_FALSE(file.contains("running"));
	CHECK(ear.stop(rpc) == 0);
	CHECK_FALSE(std::filesystem::exists(directory.recordings() / "rec.wav"));
}

TEST_CASE("A dotted port goes through the whole path: file, graph, engine, levels, status lines "
          "and the wire",
          "[system][graph-file]") {
	TempDirectory directory;
	const std::string text = noiseToRec();
	writeGraphFile(directory, text);
	Ear ear(directory, {linkedLine("noise:noise.mono", "rec:record.left")});
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());

	const json graph = rpc.call("graph.get")["result"];
	INFO(graph.dump());
	CHECK(graph["nodes"][0]["outputs"] == json{"noise.mono"});
	CHECK(graph["nodes"][1]["inputs"] == json{"record.left", "record.right"});
	CHECK(graph["routes"][0]["from"] == json{{"node", "noise"}, {"port", "noise.mono"}});
	CHECK(graph["routes"][0]["to"] == json{{"node", "rec"}, {"port", "record.left"}});

	// An edit through the wire is linked in the engine and written to the file bare.
	const json added = rpc.call("route.add", {{"from", {{"node", "noise"}, {"port", "noise.mono"}}},
	                                          {"to", {{"node", "rec"}, {"port", "record.right"}}}});
	CHECK(added["result"] == json::object());
	CHECK(ear.process().waitForLine(linkedLine("noise:noise.mono", "rec:record.right"), deadline));
	CHECK(ear.process().waitForLineStartingWith("graph-file written ", deadline));
	CHECK(readText(directory.graphFile()) == text + "route noise:noise.mono rec:record.right;\n");

	CHECK(rpc.call("levels.subscribe").contains("result"));
	const json levels = rpc.waitFor([](const json& m) {
		return m.value("method", "") == "levels" && m["params"]["nodes"].contains("rec") &&
		       m["params"]["nodes"]["rec"].contains("record.right") &&
		       m["params"]["nodes"]["rec"]["record.right"][0] > 0;
	});
	INFO(levels.dump());
	CHECK(levels["params"]["nodes"]["noise"].contains("noise.mono"));
	CHECK(ear.stop(rpc) == 0);
}

TEST_CASE("An old port name is the ordinary unknown-port refusal, and nothing runs", "[system][graph-file]") {
	// Each type's old names on a graph that is otherwise right, so only the name can refuse it.
	const auto [nodes, route, refused] = GENERATE(table<std::string, std::string, std::string>({
		{"", "route noise:MONO rec:record.left;", "noise:MONO"},
		{"", "route noise:noise.mono rec:FL;", "rec:FL"},
		{"", "route noise:noise.mono rec:FR;", "rec:FR"},
		{"node card desk { card Test; playback 1; }", "route noise:noise.mono desk:playback_1;", "desk:playback_1"},
		{"node card desk { card Test; capture 1; }", "route desk:capture_1 rec:record.left;", "desk:capture_1"},
		{"node rtp fpp { address \"0.0.0.0\"; port 5004; format L24; channels 1; }",
	     "route fpp:channel_1 rec:record.left;", "fpp:channel_1"},
		{"node sendspin kitchen;", "route kitchen:from_server_FL rec:record.left;", "kitchen:from_server_FL"},
		{"node sendspin kitchen;", "route noise:noise.mono kitchen:to_server_FR;", "kitchen:to_server_FR"},
		// The agreed name's parts the other way round, and a bank with no member, are no names either.
		{"", "route noise:mono.noise rec:record.left;", "noise:mono.noise"},
		{"", "route noise:noise rec:record.left;", "noise:noise"},
	}));
	TempDirectory directory;
	writeGraphFile(directory, graphFileText("node white noise;\nnode file rec { path \"rec.wav\"; }\n" + nodes + "\n" +
	                                        route + "\n"));
	Ear ear(directory, {"graph-file refused unknown-port at 8:1"});
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	CHECK(rpc.call("graph.get")["result"]["nodes"].empty());
	CHECK(rpc.call("graphFile.get")["result"]["refusal"]["message"] == "unknown-port " + refused);
	CHECK(ear.stop(rpc) == 0);
}

TEST_CASE("T7: without ear.conf the flags set the engine, and graphFile.set makes the file", "[system][graph-file]") {
	TempDirectory directory;
	Ear ear(directory, {"graph-file error 1:1 ear/missing-file", true}, {"--rate", "44.1khz"});
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	const json graph = rpc.call("graph.get")["result"];
	CHECK(graph["graphFrequency"] == 44100);
	CHECK(graph["blockSize"] == 256);
	REQUIRE(rpc.call("graphFile.subscribe").contains("result"));
	const json file = rpc.call("graphFile.get")["result"];
	CHECK(file["text"] == "");
	CHECK(codesOf(file) == std::vector<std::string>{"ear/missing-file"});

	const std::size_t from = rpc.notifications.size();
	const std::string text = noiseToRec();
	const json set = rpc.call("graphFile.set", {{"text", text}, {"version", file["version"]}});
	INFO("notifications: " << json(rpc.notifications).dump());
	CHECK(set["result"] == json::object());
	const json edit = nextFileChange(rpc, from);
	CHECK(edit["params"]["pendingRestart"] == json::array({"graphFrequency"}));
	CHECK(ear.process().waitForLine("graph-file written " + edit["params"]["version"].get<std::string>(), deadline));
	CHECK(ear.process().waitForLine(linkedLine("noise:noise.mono", "rec:record.left"), deadline));
	CHECK(readText(directory.graphFile()) == text);
	CHECK(ear.stop(rpc) == 0);
}

TEST_CASE("T7: ear.conf without block_size runs nothing and the engine takes the flags'", "[system][graph-file]") {
	TempDirectory directory;
	writeGraphFile(directory, "graph { rate 44.1khz; }\nnode white noise;\n");
	Ear ear(directory, firstOffer);
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	const json graph = rpc.call("graph.get")["result"];
	CHECK(graph["graphFrequency"] == 48000);
	CHECK(graph["blockSize"] == 256);
	CHECK(graph["nodes"].empty());
	CHECK(codesOf(rpc.call("graphFile.get")["result"]) == std::vector<std::string>{"ear/missing-directive"});
	CHECK(ear.stop(rpc) == 0);
}

TEST_CASE("T8: a graph file folder that is or is inside the recordings folder exits 1, naming both",
          "[system][graph-file]") {
	TempDirectory directory;
	std::filesystem::create_directories(directory.recordings()); // so the inner folder can be made
	for (const auto& config : {directory.recordings(), directory.recordings() / "config"}) {
		INFO(config);
		ChildProcess ear(EAR_BINARY, {"--config-dir", config.string(), "--recordings-dir",
		                              directory.recordings().string(), "--control-port", "0"});
		const auto exitStatus = ear.waitForExit(deadline);
		INFO("ear printed:\n" << ear.output());
		CHECK(exitStatus == 1);
		CHECK(ear.output().find(config.string()) != std::string::npos);
		CHECK(ear.output().find(directory.recordings().string() + " ") != std::string::npos);
		CHECK(ear.output().find("overlap") != std::string::npos);
	}
}

TEST_CASE("T8: a graph file or recordings folder that is or is inside the web root exits 1, naming both",
          "[system][graph-file]") {
	TempDirectory directory;
	const auto web = directory.path() / "web";
	std::filesystem::create_directories(web); // a web root that is not there is not compared
	struct Case {
		std::filesystem::path config;
		std::filesystem::path recordings;
		std::filesystem::path inside;
	};
	for (const auto& [config, recordings, inside] :
	     {Case{web / "config", directory.recordings(), web / "config"}, Case{directory.config(), web, web}}) {
		INFO(inside);
		ChildProcess ear(EAR_BINARY, {"--config-dir", config.string(), "--recordings-dir", recordings.string(),
		                              "--web-root", web.string(), "--control-port", "0"});
		const auto exitStatus = ear.waitForExit(deadline);
		INFO("ear printed:\n" << ear.output());
		CHECK(exitStatus == 1);
		CHECK(ear.output().find(inside.string() + " ") != std::string::npos);
		CHECK(ear.output().find(" " + web.string() + " overlap") != std::string::npos);
	}
}

TEST_CASE("A runtime folder whose path holds a character outside [A-Za-z0-9_./-] exits 1 saying which may",
          "[system][graph-file]") {
	TempDirectory directory;
	const auto runtime = directory.path() / "run time";
	std::filesystem::create_directories(runtime);
	ChildProcess ear(EAR_BINARY, earArguments(directory, {"--runtime-dir", runtime.string()}));
	const auto exitStatus = ear.waitForExit(deadline);
	INFO("ear printed:\n" << ear.output());
	CHECK(exitStatus == 1);
	CHECK(ear.output().find("runtime folder " + runtime.string() +
	                        ": its path may hold only letters, digits and _ . "
	                        "/ -") != std::string::npos);
	CHECK(std::filesystem::is_empty(runtime));
}

TEST_CASE("ear makes its runtime folder afresh inside the one given, mode 0700, and removes it at stop, leaving what "
          "the given folder held",
          "[system][graph-file]") {
	TempDirectory directory;
	writeGraphFile(directory, noiseToRec());
	const auto given = directory.path() / "runtime";
	std::filesystem::create_directories(given);
	// A file of the same name a crashed run's node would have left: never one of this run's.
	const auto stale = given / "kitchen.1.config";
	std::ofstream(stale) << "left by a crashed run";
	std::filesystem::permissions(given, std::filesystem::perms::all); // open to every user, as /tmp is
	Ear ear(directory, firstOffer, {"--runtime-dir", given.string()});
	INFO("ear printed:\n" << ear.process().output());
	std::vector<std::filesystem::path> made;
	for (const auto& entry : std::filesystem::directory_iterator(given))
		if (entry.path() != stale) made.push_back(entry.path());
	REQUIRE(made.size() == 1);
	CHECK(made[0].filename().string().starts_with("ear-"));
	CHECK(std::filesystem::is_directory(made[0]));
	CHECK(std::filesystem::status(made[0]).permissions() == std::filesystem::perms::owner_all);
	CHECK(ear.stop() == 0);
	CHECK_FALSE(std::filesystem::exists(made[0]));
	CHECK(std::filesystem::exists(stale));
}

TEST_CASE("A --rate ear.conf would refuse, or a --block-size that is not a whole number above 0, exits 1 saying why",
          "[system][graph-file]") {
	TempDirectory directory;
	for (const auto& [flag, value, said] : {
			 std::tuple{"--rate", "48000", "ear: --rate: 48000 has no unit: write 48000hz or 48khz"},
			 std::tuple{"--rate", "0khz", "ear: --rate: 0khz is outside 8khz to 768khz"},
			 std::tuple{"--rate", "1mhz",
	                    "ear: --rate: 1mhz is not a rate: write a number, then hz or khz, such as "
	                    "48khz, 44.1khz or 48000hz"},
			 std::tuple{"--rate", "44.1003khz", "ear: --rate: 44.1003khz is not a whole number of hertz"},
			 std::tuple{"--rate", "769khz", "ear: --rate: 769khz is outside 8khz to 768khz"},
			 std::tuple{"--block-size", "0", "ear: --block-size must be a whole number above 0"},
			 std::tuple{"--block-size", "4294967296", "ear: --block-size must be a whole number above 0"},
		 }) {
		INFO(flag << ' ' << value);
		ChildProcess ear(EAR_BINARY, earArguments(directory, {flag, value}));
		const auto exitStatus = ear.waitForExit(deadline);
		INFO("ear printed:\n" << ear.output());
		CHECK(exitStatus == 1);
		CHECK(ear.output().find(said) != std::string::npos);
	}
}

TEST_CASE("An --mdns-interface no interface has exits 1 naming it", "[system][graph-file]") {
	TempDirectory directory;
	ChildProcess ear(EAR_BINARY, earArguments(directory, {"--mdns-interface", "ear-none0"}));
	const auto exitStatus = ear.waitForExit(deadline);
	INFO("ear printed:\n" << ear.output());
	CHECK(exitStatus == 1);
	CHECK(ear.output().find("ear: --mdns-interface: no interface is named ear-none0") != std::string::npos);
}

TEST_CASE("The old --graph-frequency flag is gone: it exits 1 saying to write --rate", "[system][graph-file]") {
	TempDirectory directory;
	ChildProcess ear(EAR_BINARY, earArguments(directory, {"--graph-frequency", "48000"}));
	const auto exitStatus = ear.waitForExit(deadline);
	INFO("ear printed:\n" << ear.output());
	CHECK(exitStatus == 1);
	CHECK(ear.output().find("ear: --graph-frequency is gone: write --rate with a unit, such as --rate 48khz") !=
	      std::string::npos);
}

TEST_CASE("An old ear.conf runs nothing, the engine takes the flags', and both old lines say what to write",
          "[system][graph-file]") {
	TempDirectory directory;
	writeGraphFile(directory, "graph_frequency 44100;\nblock_size 512;\nnode white noise;\n");
	Ear ear(directory, {"graph-file error ", true});
	INFO("ear printed:\n" << ear.process().output());
	const std::string hint = "graph settings moved: write graph { rate 44.1khz; block_size 512; }";
	CHECK(ear.process().waitForLine(
		"graph-file error 1:1 ear/unknown-directive: graph_frequency is no longer a directive: " + hint, deadline));
	CHECK(ear.process().waitForLine(
		"graph-file error 2:1 ear/unknown-directive: block_size is no longer a directive: " + hint, deadline));
	Rpc rpc(ear.port());
	const json graph = rpc.call("graph.get")["result"];
	CHECK(graph["graphFrequency"] == 48000);
	CHECK(graph["blockSize"] == 256);
	CHECK(graph["nodes"].empty());
	CHECK(codesOf(rpc.call("graphFile.get")["result"]) ==
	      std::vector<std::string>{"ear/unknown-directive", "ear/unknown-directive"});
	CHECK(ear.stop(rpc) == 0);
}

TEST_CASE("Edits holding a control character ear.conf cannot hold are refused, and ear stays up",
          "[system][graph-file]") {
	TempDirectory directory;
	writeGraphFile(directory, noiseToRec());
	Ear ear(directory, {linkedLine("noise:noise.mono", "rec:record.left")});
	INFO("ear printed:\n" << ear.process().output());
	Rpc rpc(ear.port());
	const std::string nul("x\0y",
	                      3); // "\u0000" on the wire; each of these once ended ear (exit 134)
	const auto code = [](const json& reply) { return reply["error"]["data"]["code"]; };
	CHECK(code(rpc.call("node.update", {{"name", "rec"}, {"settings", {{"path", nul}}}})) == "invalid-settings");
	CHECK(code(rpc.call("node.add", {{"name", "rec2"},
	                                 {"type", "file"},
	                                 {"settings",
	                                  {{"path", "a\x01"
	                                            "b"}}}})) == "invalid-settings");
	CHECK(code(rpc.call("route.add", {{"from", {{"node", "noise"}, {"port", "MO" + nul}}},
	                                  {"to", {{"node", "rec"}, {"port", "record.right"}}}})) == "unknown-port");
	CHECK(rpc.call("graph.get")["result"]["nodes"].size() == 2);
	CHECK(readText(directory.graphFile()) == noiseToRec());
	CHECK(ear.stop(rpc) == 0);
}
