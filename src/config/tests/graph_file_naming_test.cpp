// The framework's display keys `title` and `label` in ear.conf (docs/graph-file.md#titles-and-labels): read beside a
// node's settings and never in them, any text a title or label, every refusal with its code and place, and
// node.setTitle and node.setLabel editing only the node's own line, comments and layout kept. Pure: text in, read and
// candidates out, against the test types.
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "catch2/catch.hpp"
#include "graph_file_model.hpp"
#include "reach_index.hpp"
#include "test_types.hpp"

using namespace ear;
using namespace ear::config;
using json = nlohmann::json;

namespace {

const std::string formatLines = "graph {\n    rate 48khz;\n    block_size 256;\n}\n";

struct Fixture {
	NodeCatalogue catalogue{test::testTypes()};
	GraphFileModel load(const std::string& text) const { return GraphFileModel::load(DiskText{text}, catalogue); }
};

using Placed = std::tuple<std::string, std::uint32_t, std::uint32_t>; // code, line, column

std::vector<Placed> placed(const GraphFileRead& read) {
	std::vector<Placed> all;
	for (const auto& d : read.diagnostics) all.emplace_back(d.code, d.place.line, d.place.column);
	return all;
}

std::vector<std::string> messages(const GraphFileRead& read) {
	std::vector<std::string> all;
	for (const auto& d : read.diagnostics) all.push_back(d.message);
	return all;
}

const NodeSpec& nodeOf(const GraphFileModel& model, const NodeName& name) {
	REQUIRE(model.read().wanted.has_value());
	for (const auto& node : model.read().wanted->nodes)
		if (node.name == name) return node;
	FAIL("no node " << name);
	throw std::logic_error("unreachable");
}

GraphFileModel candidate(EditOutcome outcome) {
	REQUIRE(outcome.has_value());
	REQUIRE(outcome->has_value());
	return std::move(**outcome);
}

/// The text an edit gives, after checking it reads back with no diagnostic.
std::string edited(EditOutcome outcome) {
	const GraphFileModel model = candidate(std::move(outcome));
	CHECK(model.read().diagnostics.empty());
	return model.text();
}

bool unchanged(const EditOutcome& outcome) { return outcome.has_value() && !outcome->has_value(); }

std::string commandCode(const EditOutcome& outcome) {
	REQUIRE_FALSE(outcome.has_value());
	const auto* error = std::get_if<CommandError>(&outcome.error());
	REQUIRE(error != nullptr);
	return describe(*error);
}

std::string fileCode(const EditOutcome& outcome) {
	REQUIRE_FALSE(outcome.has_value());
	const auto* refusal = std::get_if<control::FileRefusal>(&outcome.error());
	REQUIRE(refusal != nullptr);
	return std::string(control::fileRefusalCode(*refusal));
}

std::vector<std::string> invalidTextCodes(const EditOutcome& outcome) {
	REQUIRE_FALSE(outcome.has_value());
	const auto* refusal = std::get_if<control::FileRefusal>(&outcome.error());
	REQUIRE(refusal != nullptr);
	const auto* invalid = std::get_if<control::InvalidText>(refusal);
	REQUIRE(invalid != nullptr);
	std::vector<std::string> codes;
	for (const auto& d : invalid->diagnostics) codes.push_back(d.code);
	return codes;
}

std::string invalidSettingsDetail(const EditOutcome& outcome) {
	REQUIRE_FALSE(outcome.has_value());
	const auto* error = std::get_if<CommandError>(&outcome.error());
	REQUIRE(error != nullptr);
	const auto* invalid = std::get_if<InvalidSettings>(error);
	REQUIRE(invalid != nullptr);
	return invalid->detail;
}

NodeDisplay display(std::optional<std::string> title, std::map<PortName, std::string> labels = {}) {
	return NodeDisplay{std::move(title), std::move(labels)};
}

} // namespace

TEST_CASE("title and label are read beside the settings, as a word, a string or a variable, any text at all",
          "[graph_file_naming]") {
	const Fixture f;
	const auto model = f.load(formatLines + "@set $left \"TV left\";\n"
	                                        "node card FamilyRoom {\n"
	                                        "    title \"Family Room\";   # the node's title\n"
	                                        "    card USB2;\n"
	                                        "    playback 3;\n"
	                                        "    label play.1 $left;\n"
	                                        "    label play.2 Right;\n"
	                                        "    label play.9 \"a port it lacks: kept\";\n"
	                                        "}\n"
	                                        "node white a { title \"Same\"; }\n"
	                                        "node white b { title \"Same\"; }\n" // titles may repeat
	                                        "node white c { title \"\"; }\n"     // and be empty
	                                        "node white d { title \"two\\nlines\\t!\"; }\n");
	INFO(json(messages(model.read())).dump());
	REQUIRE(model.read().diagnostics.empty());
	const NodeSpec& room = nodeOf(model, "FamilyRoom");
	CHECK(room.settings == json{{"card", "USB2"}, {"playback", 3}}); // never among the settings
	CHECK(room.display ==
	      display("Family Room", {{"play.1", "TV left"}, {"play.2", "Right"}, {"play.9", "a port it lacks: kept"}}));
	CHECK(nodeOf(model, "a").display == display("Same"));
	CHECK(nodeOf(model, "b").display == display("Same"));
	CHECK(nodeOf(model, "c").display == display(""));
	CHECK(nodeOf(model, "d").display == display("two\nlines\t!"));
	CHECK(nodeOf(f.load(formatLines + "node white e;\n"), "e").display == NodeDisplay{});
}

TEST_CASE("A malformed or repeated title or label is ear/bad-directive at its line, saying what to write",
          "[graph_file_naming]") {
	const Fixture f;
	const auto read = [&](const std::string& block) {
		return f.load(formatLines + "node white n {\n" + block + "}\n");
	};
	const std::string bad(badDirectiveCode);

	auto model = read("    title;\n");
	CHECK(placed(model.read()) == std::vector<Placed>{{bad, 6, 5}});
	CHECK(messages(model.read()) == std::vector<std::string>{"title takes one text: write title \"Family Room\";"});
	CHECK(placed(read("    title Family Room;\n").read()) == std::vector<Placed>{{bad, 6, 5}});
	CHECK(placed(read("    title \"a\" { }\n").read()) == std::vector<Placed>{{bad, 6, 5}});
	model = read("    title a;\n    title b;\n");
	CHECK(placed(model.read()) == std::vector<Placed>{{bad, 7, 5}});
	CHECK(messages(model.read()) == std::vector<std::string>{"title is given twice"});

	model = read("    label noise.mono;\n");
	CHECK(placed(model.read()) == std::vector<Placed>{{bad, 6, 5}});
	CHECK(messages(model.read()) ==
	      std::vector<std::string>{"label takes a port and a text: write label in1.1 \"TV\";"});
	CHECK(placed(read("    label noise.mono a b;\n").read()) == std::vector<Placed>{{bad, 6, 5}});
	model = read("    label noise.mono a;\n    label noise.mono b;\n");
	CHECK(placed(model.read()) == std::vector<Placed>{{bad, 7, 5}});
	CHECK(messages(model.read()) == std::vector<std::string>{"label noise.mono is given twice"});
	CHECK_FALSE(model.read().wanted.has_value());

	// An empty port is no port: node.add and node.setLabel refuse one, so the file does too.
	model = read("    label \"\" x;\n");
	CHECK(placed(model.read()) == std::vector<Placed>{{bad, 6, 5}});
	CHECK(messages(model.read()) ==
	      std::vector<std::string>{"label takes a port and a text: write label in1.1 \"TV\";"});
	CHECK_FALSE(model.read().wanted.has_value());
}

TEST_CASE("node.setTitle sets the node's own line, puts one first in its block, and clears it with an empty block",
          "[graph_file_naming]") {
	const Fixture f;
	const auto set = [&](const std::string& nodes, const NodeName& name, std::optional<std::string> title) {
		return edited(f.load(formatLines + nodes).setTitle(name, title));
	};

	SECTION("a multi-line block keeps its comments and layout") {
		CHECK(set("node card porch {   # the porch\n    card USB2;\n    playback 2; # stereo\n}\n", "porch",
		          "The porch") == formatLines + "node card porch {   # the porch\n    title \"The porch\";\n    card "
		                                        "USB2;\n    playback 2; # stereo\n}\n");
	}
	SECTION("a one-line block, a block-less node and a disabled node") {
		CHECK(set("node card porch { card USB2; playback 2; } # outside\n", "porch", "P") ==
		      formatLines + "node card porch { title \"P\"; card USB2; playback 2; } # outside\n");
		CHECK(set("node white noise; # the hiss\n", "noise", "Hiss") ==
		      formatLines + "node white noise { title \"Hiss\"; } # the hiss\n");
		CHECK(set("node white noise { disabled true; }\n", "noise", "Hiss") ==
		      formatLines + "node white noise { title \"Hiss\"; disabled true; }\n");
	}
	SECTION("an existing line is set in place; one naming a variable leaves the variable") {
		CHECK(set("node white noise {\n    title Old;  # keep me\n}\n", "noise", "New \"one\"") ==
		      formatLines + "node white noise {\n    title \"New \\\"one\\\"\";  # keep me\n}\n");
		CHECK(set("@set $t Old;\nnode white noise { title $t; }\nnode white more { title $t; }\n", "noise", "New") ==
		      formatLines + "@set $t Old;\nnode white noise { title \"New\"; }\nnode white more { title $t; }\n");
	}
	SECTION("cleared: the line goes, and a block left empty with it") {
		CHECK(set("node white noise { title Hiss; }\n", "noise", std::nullopt) == formatLines + "node white noise;\n");
		CHECK(set("node card porch {\n    title P;\n    card USB2;\n}\n", "porch", std::nullopt) ==
		      formatLines + "node card porch {\n    card USB2;\n}\n");
	}
	SECTION("the same title, or clearing none, changes nothing") {
		CHECK(unchanged(f.load(formatLines + "node white noise { title Hiss; }\n").setTitle("noise", "Hiss")));
		CHECK(unchanged(f.load(formatLines + "node white noise;\n").setTitle("noise", std::nullopt)));
	}
	SECTION("any text is a title: empty, repeated, on two lines") {
		const auto model = f.load(formatLines + "node white a { title Same; }\nnode white b;\n");
		CHECK(nodeOf(candidate(model.setTitle("b", "Same")), "b").display.title == "Same");
		CHECK(nodeOf(candidate(model.setTitle("b", "")), "b").display.title == "");
		CHECK(nodeOf(candidate(model.setTitle("b", "two\nlines")), "b").display.title == "two\nlines");
	}
}

TEST_CASE("node.setTitle's and node.setLabel's refusals", "[graph_file_naming]") {
	const Fixture f;
	const auto model =
		f.load(formatLines + "@snippet tap $n {\n    node white $n { title Shared; }\n}\n@use tap t1;\n"
	                         "@use tap t2;\nnode card porch { card USB2; playback 2; label play.9 Gone; }\n");
	REQUIRE(model.read().wanted.has_value());
	CHECK(commandCode(model.setTitle("nobody", "x")) == "unknown-node nobody");
	CHECK(commandCode(model.setLabel("nobody", "play.1", "x")) == "unknown-node nobody");
	CHECK(fileCode(model.setTitle("t1", "Mine")) == "shared-definition");
	CHECK(commandCode(model.setLabel("porch", "play.3", "x")) == "unknown-port porch:play.3");
	CHECK(commandCode(model.setLabel("porch", "play.9", "x")) == "unknown-port porch:play.9"); // gone now
	// A label kept for a port gone may still be cleared.
	CHECK(edited(model.setLabel("porch", "play.9", std::nullopt))
	          .ends_with("node card porch { card USB2; playback 2; }\n"));
	// The one text no title or label may hold: a control character ear.conf has no written form for.
	const std::string nul("a\0b", 3);
	CHECK(invalidTextCodes(model.setTitle("porch", nul)) == std::vector<std::string>{std::string(unwritableEditCode)});
	CHECK(invalidTextCodes(model.setLabel("porch", "play.1", "\x01")) ==
	      std::vector<std::string>{std::string(unwritableEditCode)});
}

TEST_CASE("node.setLabel sets the line naming its port, appends one last, and clears it", "[graph_file_naming]") {
	const Fixture f;
	const std::string porch = "node card porch {\n    card USB2;   # the card\n    playback 2;\n}\n";

	const std::string labelled = edited(f.load(formatLines + porch).setLabel("porch", "play.2", "Right"));
	CHECK(labelled == formatLines + "node card porch {\n    card USB2;   # the card\n    playback 2;\n    label play.2 "
	                                "\"Right\";\n}\n");
	const std::string both = edited(f.load(labelled).setLabel("porch", "play.1", "Left"));
	CHECK(nodeOf(f.load(both), "porch").display == display(std::nullopt, {{"play.1", "Left"}, {"play.2", "Right"}}));
	const std::string renamed = edited(f.load(both).setLabel("porch", "play.2", "Rear right"));
	CHECK(renamed == formatLines + "node card porch {\n    card USB2;   # the card\n    playback 2;\n    label play.2 "
	                               "\"Rear right\";\n    label play.1 \"Left\";\n}\n");
	CHECK(edited(f.load(renamed).setLabel("porch", "play.2", std::nullopt)) ==
	      formatLines +
	          "node card porch {\n    card USB2;   # the card\n    playback 2;\n    label play.1 \"Left\";\n}\n");
	CHECK(unchanged(f.load(renamed).setLabel("porch", "play.1", "Left")));
	CHECK(edited(f.load(formatLines + "node white noise;\n").setLabel("noise", "noise.mono", "Hiss")) ==
	      formatLines + "node white noise { label noise.mono \"Hiss\"; }\n");
	CHECK(edited(f.load(formatLines + "node white noise { label noise.mono Hiss; }\n")
	                 .setLabel("noise", "noise.mono", std::nullopt)) == formatLines + "node white noise;\n");
}

TEST_CASE("node.update and node.disable keep the title and label lines, node.add writes them, and neither key is a "
          "setting",
          "[graph_file_naming]") {
	const Fixture f;
	const std::string porch = "node card porch {\n    title \"The porch\";\n    card USB2;\n    playback 2;\n    label "
							  "play.1 Left;\n}\n";
	const auto model = f.load(formatLines + porch);

	const auto updated = candidate(model.updateNode("porch", {{"card", "MOTU"}, {"playback", 2}}));
	CHECK(updated.text() == formatLines +
	                            "node card porch {\n    title \"The porch\";\n    card \"MOTU\";\n    playback "
	                            "2;\n    label play.1 Left;\n}\n");
	CHECK(nodeOf(updated, "porch").display == display("The porch", {{"play.1", "Left"}}));
	const auto disabled = candidate(model.disableNode("porch"));
	CHECK(nodeOf(disabled, "porch").display == display("The porch", {{"play.1", "Left"}}));
	const auto enabled = candidate(disabled.enableNode("porch"));
	CHECK(enabled.text() == model.text());

	CHECK(invalidSettingsDetail(model.updateNode("porch", {{"card", "USB2"}, {"title", "x"}})) ==
	      "title is not a setting: use node.setTitle, or \"title\" on node.add");
	CHECK(invalidSettingsDetail(model.updateNode("porch", {{"card", "USB2"}, {"label", "x"}})) ==
	      "label is not a setting: use node.setLabel, or \"labels\" on node.add");
	CHECK(invalidSettingsDetail(model.addNode({"n", "white", {{"title", "x"}}})) ==
	      "title is not a setting: use node.setTitle, or \"title\" on node.add");

	NodeSpec added{"desk",
	               "card",
	               {{"card", "USB2"}, {"playback", 2}},
	               true,
	               display("Desk \"A\"", {{"play.2", "Right"}, {"play 1", "odd port"}})};
	const auto withDesk = candidate(model.addNode(added));
	CHECK(withDesk.text() == formatLines + porch +
	                             "node card desk { title \"Desk \\\"A\\\"\"; disabled true; card \"USB2\"; playback 2; "
	                             "label \"play 1\" \"odd port\"; label play.2 \"Right\"; }\n");
	CHECK(nodeOf(withDesk, "desk") == added);
	CHECK(unchanged(withDesk.addNode(added)));
	NodeSpec control = added;
	control.display.title = std::string("a\x02");
	CHECK(fileCode(model.addNode(control)) == "invalid-text");
}

TEST_CASE("A title or label edit relates to no setting's reach", "[graph_file_naming]") {
	const Fixture f;
	const auto model = f.load(formatLines + "node fader f { gainDb -6; }\n");
	const auto titled = candidate(model.setTitle("f", "Fader"));
	REQUIRE(model.reachIndex() != nullptr);
	REQUIRE(titled.reachIndex() != nullptr);
	CHECK(relationOf(*model.reachIndex(), *titled.reachIndex(), {{"f", "gainDb"}, {"f", "mute"}}) == Relation::none);
	const auto strip = f.load(formatLines + "node strip s { gainDb -6; }\n");
	const auto labelled = candidate(strip.setLabel("s", "in.1", "Left"));
	REQUIRE(strip.reachIndex() != nullptr);
	REQUIRE(labelled.reachIndex() != nullptr);
	CHECK(relationOf(*strip.reachIndex(), *labelled.reachIndex(), {{"s", "gainDb"}, {"s", "freqHz"}}) ==
	      Relation::none);
	const auto cleared = candidate(labelled.setLabel("s", "in.1", std::nullopt));
	REQUIRE(cleared.reachIndex() != nullptr);
	CHECK(relationOf(*labelled.reachIndex(), *cleared.reachIndex(), {{"s", "gainDb"}}) == Relation::none);
}
