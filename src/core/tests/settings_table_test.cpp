// The settings table's walk with rows of its own: each step alone, its order, what a checked settings object reads, and
// how NodeType answers from its table. What each node type's table says is test/nodes/settings_refusals_test.cpp's; what
// must not compile is compile_fail/settings_table_bad.cpp's.
#include "ear/core/settings_table.hpp"

#include <array>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/lifecycle.hpp"

// Named, never unnamed: every table, row and spec a template is keyed on (settings_table.hpp, linkage).
namespace settings_table_test {

using ear::MadeConfig;
using ear::NodeName;
using ear::NodeSettings;
using ear::SettingsTable;
using enum ear::SettingKind;
namespace setting = ear::setting;

int meaningCalls = 0;

std::optional<std::string> isGood(std::string_view value) {
	++meaningCalls;
	if (value != "good") return std::nullopt;
	return std::string(value);
}

constexpr auto goodText = setting::text<isGood>("good, please");
constexpr auto aRow = setting::required("a", goodText);
constexpr auto bRow = setting::required("b", goodText);
constexpr auto cRow = setting::required("c", goodText);
constexpr auto dRow = setting::optional("d", goodText);
constexpr auto aOptional = setting::optional("a", goodText);
constexpr auto bOptional = setting::optional("b", goodText);
constexpr auto cOptional = setting::optional("c", goodText);
constexpr auto plainRow = setting::optional("plain", setting::number(1, 10)).restarts("a test type restarts on it");
constexpr auto measuredRow =
	setting::defaulted("measured", setting::number(2, 20, "Hz"), 5).restarts("a test type restarts on it");
constexpr auto nameRow = setting::optional("name", goodText).restarts("a test type restarts on it");
constexpr auto bNumber = setting::required("b", setting::number(0, 9));
constexpr auto mRow = setting::optional("m", goodText);
constexpr auto nRow = setting::optional("n", setting::number(0, 9)).onlyWithout(mRow);
constexpr auto zRow = setting::optional("z", goodText);

constexpr SettingsTable<> none{"nothing"};
constexpr SettingsTable<aRow> one{"t"};
constexpr SettingsTable<aRow, bRow> two{"t"};
constexpr SettingsTable<aRow, bRow, cRow, dRow> three{"t"};
constexpr SettingsTable<aOptional, bOptional, cOptional> optional{"t"};
constexpr SettingsTable<plainRow, measuredRow, nameRow> numbers{"t"};
constexpr SettingsTable<aRow, bNumber, cRow> required{"t"};
constexpr SettingsTable<mRow, nRow, zRow> across{"t"};
constexpr auto senderRow =
	setting::optional("sender", setting::rate(ear::SampleRate::fixed<8'000>(), ear::SampleRate::fixed<192'000>()));
constexpr SettingsTable<senderRow> rates{"t"};
static_assert(rates.kinds()[0].key == "sender" && rates.kinds()[0].kind == rate);
constexpr auto loudRow = setting::required("loud", setting::boolean());
constexpr auto quietRow = setting::optional("quiet", setting::boolean());
constexpr SettingsTable<loudRow, quietRow> booleans{"t"};
static_assert(booleans.kinds()[0].key == "loud" && booleans.kinds()[0].kind == boolean);
static_assert(booleans.kinds()[1].kind == boolean);
constexpr auto levelRow = setting::defaulted(
	"levelDb", setting::decimal(-90.0, 24.0, "dB", {.decimals = 1, .taper = setting::Taper::db, .minIsSilence = true}),
	-6.0);
constexpr auto ratioRow = setting::required("ratio", setting::decimal(1, 20));
constexpr auto spreadRow = setting::optional("spread", setting::decimal(0.0, 1.0));
constexpr auto onRow = setting::defaulted("on", setting::boolean(), true);
constexpr SettingsTable<levelRow, ratioRow, spreadRow, onRow> decimals{"t"};
static_assert(decimals.kinds()[0].key == "levelDb" && decimals.kinds()[0].kind == decimal);
static_assert(decimals.kinds()[3].kind == boolean);
static_assert(decimals.kindOf("ratio") == decimal && !decimals.kindOf("absent"));
// A default is of its rule's kind, and an int literal still makes a whole number's.
static_assert(levelRow.row().byDefault == ear::SettingValue(-6.0));
static_assert(onRow.row().byDefault == ear::SettingValue(true));
static_assert(measuredRow.row().byDefault == ear::SettingValue(5u));
static_assert(std::get<ear::DecimalRule>(levelRow.row().rule).hints.taper == setting::Taper::db);
static_assert(std::get<ear::DecimalRule>(ratioRow.row().rule).hints.decimals == 2); // the hints' own defaults

// The table is a constant, and so is what it declares.
static_assert(numbers.kinds().size() == 3);
static_assert(numbers.kinds()[0].key == "plain" && numbers.kinds()[0].kind == wholeNumber);
static_assert(numbers.kinds()[2].key == "name" && numbers.kinds()[2].kind == text);
static_assert(none.kinds().empty());

template <class Table> std::string refusal(const Table& table, const NodeSettings& settings) {
	const auto checked = table.check(settings);
	REQUIRE_FALSE(checked.has_value());
	return checked.error();
}

/// JSON text, so a big number is what a parser makes of it.
NodeSettings parsed(std::string_view json) { return NodeSettings::parse(json); }

} // namespace settings_table_test
using namespace settings_table_test;

TEST_CASE("A table with no rows takes null and an empty object, and nothing else", "[settings-table]") {
	const NodeSettings null;
	const NodeSettings empty = NodeSettings::object();
	CHECK(none.check(null).has_value());
	CHECK(none.check(empty).has_value());
	CHECK(refusal(none, 3) == "settings: must be an object");
	CHECK(refusal(none, NodeSettings::array()) == "settings: must be an object");
	CHECK(refusal(none, {{"k", 1}}) == "unknown key k (nothing takes no settings)");
}

TEST_CASE("The object's text names the required keys, or every key when none is required", "[settings-table]") {
	CHECK(refusal(one, nullptr) == R"(settings: must be an object with "a")");
	CHECK(refusal(two, 3) == R"(settings: must be an object with "a" and "b")");
	CHECK(refusal(three, "x") == R"(settings: must be an object with "a", "b" and "c")");
	CHECK(refusal(optional, NodeSettings::array()) == R"(settings: must be an object with optional "a", "b" and "c")");
}

TEST_CASE("Undeclared keys are told first, in the object's own order", "[settings-table]") {
	CHECK(refusal(one, {{"zeta", 1}, {"alpha", 2}}) == "unknown key alpha");
	CHECK(refusal(one, {{"a", 5}, {"zeta", 1}}) == "unknown key zeta");
}

TEST_CASE("Rows are checked in the order declared, and null is given, not missing", "[settings-table]") {
	CHECK(refusal(required, NodeSettings::object()) == "a: missing");
	CHECK(refusal(required, {{"a", "good"}}) == "b: missing");
	CHECK(refusal(required, {{"a", "good"}, {"b", 1}}) == "c: missing");
	CHECK(refusal(required, {{"a", 1}, {"b", 99}}) == "a: must be good, please");
	CHECK(refusal(required, {{"a", "bad"}, {"b", 99}}) == "a: must be good, please");
	CHECK(refusal(required, {{"a", "good"}, {"b", 99}}) == "b: must be a whole number, 0-9");
	CHECK(refusal(required, {{"a", nullptr}}) == "a: must be good, please");
	CHECK(refusal(required, {{"a", "good"}, {"b", nullptr}}) == "b: must be a whole number, 0-9");
	const NodeSettings good = {{"a", "good"}, {"b", 9}, {"c", "good"}};
	CHECK(required.check(good).has_value());
}

TEST_CASE("A whole number is a JSON integer within the row's range", "[settings-table]") {
	const std::string range = "plain: must be a whole number, 1-10";
	for (const std::string_view good : {"1", "10"}) {
		INFO(good);
		const NodeSettings settings = {{"plain", parsed(good)}};
		CHECK(numbers.check(settings).has_value());
	}
	for (const std::string_view bad :
	     {"0", "11", "-1", "1.0", "5.5", "true", "null", R"("5")", "[]", "{}", "4294967297", "9223372036854775807",
	      "9223372036854775808", "18446744073709551615", "18446744073709551616", "-9223372036854775808"}) {
		INFO(bad);
		CHECK(refusal(numbers, {{"plain", parsed(bad)}}) == range);
	}
	CHECK(refusal(numbers, {{"measured", 21}}) == "measured: must be a whole number of Hz, 2-20");
	// Signed as a program makes it, unsigned as the parser does: the same answer.
	const NodeSettings programmed = {{"plain", 5}};
	const NodeSettings byParser = parsed(R"({"plain":5})");
	CHECK(numbers.check(programmed).has_value());
	CHECK(numbers.check(byParser).has_value());
}

TEST_CASE("Meaning is asked of a string only, and its refusal carries mustBe", "[settings-table]") {
	meaningCalls = 0;
	CHECK(refusal(one, {{"a", 5}}) == "a: must be good, please");
	CHECK(refusal(one, {{"a", nullptr}}) == "a: must be good, please");
	CHECK(meaningCalls == 0);
	CHECK(refusal(one, {{"a", "bad"}}) == "a: must be good, please");
	CHECK(meaningCalls == 1);
	const NodeSettings good = {{"a", "good"}};
	CHECK(one.check(good).has_value());
	CHECK(meaningCalls == 2);
}

TEST_CASE("The across rule runs only when its key is given, before its kind, and its text is whole",
          "[settings-table]") {
	const NodeSettings absent = {{"m", "good"}, {"z", "good"}};
	CHECK(across.check(absent).has_value());
	const NodeSettings alone = {{"n", 5}, {"z", "good"}};
	CHECK(across.check(alone).has_value());
	CHECK(refusal(across, {{"m", "good"}, {"n", "not a number"}, {"z", 5}}) == R"(n: only without "m")");
	CHECK(refusal(across, {{"m", "good"}, {"n", nullptr}}) == R"(n: only without "m")");
	// The row above is checked first, and its absence leaves the row's own kind to be looked at.
	CHECK(refusal(across, {{"m", 5}, {"n", 1}}) == "m: must be good, please");
	CHECK(refusal(across, {{"n", "not a number"}}) == "n: must be a whole number, 0-9");
}

TEST_CASE("Checked settings read a given value, a default, or nothing", "[settings-table]") {
	const NodeSettings settings = {{"plain", 7}, {"name", "good"}};
	const auto checked = numbers.check(settings);
	REQUIRE(checked.has_value());
	CHECK(checked->get<plainRow>() == 7U);
	CHECK(checked->get<measuredRow>() == 5U);
	CHECK(checked->get<nameRow>() == "good");

	const NodeSettings empty = NodeSettings::object();
	const auto bare = numbers.check(empty);
	REQUIRE(bare.has_value());
	CHECK_FALSE(bare->get<plainRow>().has_value());
	CHECK(bare->get<measuredRow>() == 5U);
	CHECK_FALSE(bare->get<nameRow>().has_value());

	const NodeSettings overridden = {{"measured", 20}};
	CHECK(numbers.check(overridden)->get<measuredRow>() == 20U);
}

using NumbersChecked = decltype(numbers)::Checked;
template <const auto& Row>
concept readable = requires(const NumbersChecked& checked) { checked.template get<Row>(); };

TEST_CASE("Reading a key the table lacks, or as the other kind, is a type's bug", "[settings-table]") {
	// A key the table lacks does not compile, and neither does the other kind (compile_fail's read-number-as-text): each
	// row reads as its own type and no other.
	static_assert(readable<plainRow> && readable<measuredRow> && readable<nameRow>);
	static_assert(!readable<aRow> && !readable<zRow>);
	const NodeSettings settings = {{"plain", 7}, {"name", "good"}};
	const auto checked = numbers.check(settings);
	REQUIRE(checked.has_value());
	static_assert(std::same_as<decltype(checked->get<plainRow>()), std::optional<std::uint32_t>>);
	static_assert(std::same_as<decltype(checked->get<measuredRow>()), std::uint32_t>);
	static_assert(std::same_as<decltype(checked->get<nameRow>()), std::optional<std::string>>);
	CHECK(checked->get<plainRow>() == 7U);
}

TEST_CASE("A rate is a JSON whole number of Hz within the row's range, read as a SampleRate", "[settings-table]") {
	const NodeSettings settings = {{"sender", 44'100}};
	const auto checked = rates.check(settings);
	REQUIRE(checked.has_value());
	static_assert(std::same_as<decltype(checked->get<senderRow>()), std::optional<ear::SampleRate>>);
	CHECK(checked->get<senderRow>() == ear::SampleRate::fixed<44'100>());
	CHECK(rates.check(NodeSettings{{"sender", 8'000}}).has_value());
	CHECK(rates.check(NodeSettings{{"sender", 192'000}}).has_value());
	const std::string range = "sender: must be a rate from 8khz to 192khz (on the control port, a whole number of Hz)";
	for (const std::string_view bad : {"7999", "192001", "0", "-48000", "48000.0", "48000.5", R"("48khz")",
	                                   R"("48000")", "true", "null", "[]", "4294967296", "18446744073709551616"}) {
		INFO(bad);
		CHECK(refusal(rates, {{"sender", parsed(bad)}}) == range);
	}
}

TEST_CASE("A boolean is JSON true or false, read as bool", "[settings-table]") {
	const auto yes = booleans.check(NodeSettings{{"loud", true}});
	REQUIRE(yes.has_value());
	static_assert(std::same_as<decltype(yes->get<loudRow>()), bool>);
	static_assert(std::same_as<decltype(yes->get<quietRow>()), std::optional<bool>>);
	CHECK(yes->get<loudRow>());
	CHECK_FALSE(yes->get<quietRow>().has_value());
	const auto no = booleans.check(NodeSettings{{"loud", false}, {"quiet", false}});
	REQUIRE(no.has_value());
	CHECK_FALSE(no->get<loudRow>());
	CHECK(no->get<quietRow>() == std::optional<bool>(false));
	for (const std::string_view bad : {R"("true")", "1", "0", "null", "[]", "{}"}) {
		INFO(bad);
		CHECK(refusal(booleans, {{"loud", parsed(bad)}}) == "loud: must be true or false");
	}
	CHECK(refusal(booleans, NodeSettings::object()) == "loud: missing");
}

TEST_CASE("A decimal is a finite JSON number within the row's range, an integer taken, read as double",
          "[settings-table][decimal]") {
	const auto checked = decimals.check(NodeSettings{{"ratio", 4}});
	REQUIRE(checked.has_value());
	static_assert(std::same_as<decltype(checked->get<levelRow>()), double>);
	static_assert(std::same_as<decltype(checked->get<spreadRow>()), std::optional<double>>);
	static_assert(std::same_as<decltype(checked->get<onRow>()), bool>);
	CHECK(checked->get<levelRow>() == -6.0); // its default
	CHECK(checked->get<ratioRow>() == 4.0);  // an integer, taken
	CHECK_FALSE(checked->get<spreadRow>().has_value());
	CHECK(checked->get<onRow>()); // a boolean's default
	const auto given = decimals.check(parsed(R"({"levelDb": -3.5, "ratio": 1e1, "spread": 0.25, "on": false})"));
	REQUIRE(given.has_value());
	CHECK(given->get<levelRow>() == -3.5);
	CHECK(given->get<ratioRow>() == 10.0);
	CHECK(given->get<spreadRow>() == std::optional<double>(0.25));
	CHECK_FALSE(given->get<onRow>());
	for (const std::string_view good : {"-90", "24", "-90.0", "0", "-0.0", "23.99"}) {
		INFO(good);
		CHECK(decimals.check(NodeSettings{{"ratio", 1}, {"levelDb", parsed(good)}}).has_value());
	}
	for (const std::string_view bad : {"-90.001", "24.5", R"("-3.5")", "true", "null", "[]", "{}"}) {
		INFO(bad);
		CHECK(refusal(decimals, {{"ratio", 1}, {"levelDb", parsed(bad)}}) ==
		      "levelDb: must be a number of dB from -90 to 24");
	}
	CHECK(refusal(decimals, {{"ratio", 0.5}}) == "ratio: must be a number from 1 to 20");
	CHECK(refusal(decimals, {{"ratio", 1}, {"spread", 1.5}}) == "spread: must be a number from 0 to 1");
	// Built in C++, not parsed: JSON text cannot spell either.
	CHECK(refusal(decimals, {{"ratio", std::numeric_limits<double>::quiet_NaN()}}) ==
	      "ratio: must be a number from 1 to 20");
	CHECK(refusal(decimals, {{"ratio", std::numeric_limits<double>::infinity()}}) ==
	      "ratio: must be a number from 1 to 20");
	CHECK(refusal(decimals, NodeSettings::object()) == "ratio: missing");
}

TEST_CASE("kinds() is every key once, in row order", "[settings-table]") {
	std::vector<std::string_view> keys;
	for (const auto& [key, kind] : three.kinds()) keys.push_back(key);
	CHECK(keys == std::vector<std::string_view>{"a", "b", "c", "d"});
	CHECK(three.kinds().data() == three.kinds().data());
	CHECK(required.kinds()[1].kind == wholeNumber);
}

TEST_CASE("A text's meaning is asked once and its value read without asking again", "[settings-table]") {
	const NodeSettings settings = {{"a", "good"}};
	meaningCalls = 0;
	const auto checked = one.check(settings);
	REQUIRE(checked.has_value());
	CHECK(meaningCalls == 1);
	CHECK(checked->get<aRow>() == "good");
	CHECK(checked->get<aRow>() == "good");
	CHECK(meaningCalls == 1);
}

// Named, never unnamed: every table, row and spec a template is keyed on (settings_table.hpp, linkage).
namespace settings_table_test {

struct Doubled {
	int value;
};
std::optional<Doubled> doubled(std::string_view text) {
	if (text != "21") return std::nullopt;
	return Doubled{42};
}
constexpr auto doubledRow = setting::required("x", setting::text<doubled>("21"));
constexpr auto maybeDoubledRow = setting::optional("y", setting::text<doubled>("21"));
constexpr SettingsTable<doubledRow, maybeDoubledRow> doubledTable{"t"};

} // namespace settings_table_test
using namespace settings_table_test;

TEST_CASE("A row reads as its type", "[settings-table]") {
	const NodeSettings settings = {{"x", "21"}};
	const auto checked = doubledTable.check(settings);
	REQUIRE(checked.has_value());
	static_assert(std::same_as<decltype(checked->get<doubledRow>()), Doubled>); // a copy: nothing to dangle
	static_assert(std::same_as<decltype(checked->get<maybeDoubledRow>()), std::optional<Doubled>>);
	CHECK(checked->get<doubledRow>().value == 42);
	CHECK_FALSE(checked->get<maybeDoubledRow>().has_value());
	CHECK(refusal(doubledTable, {{"x", "22"}}) == "x: must be 21");
}

TEST_CASE("A read from temporary checked settings outlives them", "[settings-table]") {
	static_assert(std::same_as<decltype(one.check(NodeSettings{})->get<aRow>()), std::string>);
	const std::string& kept = one.check(NodeSettings{{"a", "good"}})->get<aRow>();
	CHECK(kept == "good");
}

TEST_CASE("Checked settings own their values, past the table and the settings", "[settings-table]") {
	const auto checked = SettingsTable<aRow, measuredRow>{"t"}.check(NodeSettings{{"a", "good"}, {"measured", 7}});
	REQUIRE(checked.has_value());
	CHECK(checked->get<aRow>() == "good");
	CHECK(checked->get<measuredRow>() == 7U);
}

// Named, never unnamed: every table, row and spec a template is keyed on (settings_table.hpp, linkage).
namespace settings_table_test {

constexpr auto out = ear::bank::output<"out">;
constexpr ear::TypeSpec countingSpec{.settings = numbers, .banks = ear::Banks<out>{}};

/// How often Counting's check ran, and whether it refuses.
inline int checked = 0;
inline bool refuse = false;

/// A type of the table numbers whose check, the type's own rule after the table's walk, counts every call and refuses
/// when told to.
struct Counting {
	static ear::Members<countingSpec> ports(const ear::CheckedOf<countingSpec>&) { return {out(ear::members(1))}; }
	static std::expected<void, std::string> check(const ear::CheckedOf<countingSpec>& settings) {
		++checked;
		if (refuse) return std::unexpected("check says no to " + std::to_string(*settings.get<plainRow>()));
		return {};
	}
	ear::Configured configure(ear::CreateOf<countingSpec>&, const ear::CheckedOf<countingSpec>&) {
		return ear::Configured::failed("not started in these tests");
	}
};

} // namespace settings_table_test
using namespace settings_table_test;

TEST_CASE("A type's name, kinds and parse come from its table", "[settings-table]") {
	const auto type = ear::makeNodeType<countingSpec, Counting>();
	const ear::NodeType& asType = *type;
	CHECK(asType.name() == "t");
	CHECK(asType.settingKinds().data() == countingSpec.settings.kinds().data());
	CHECK(asType.settingKinds().size() == numbers.kinds().size());
	const auto refused = asType.parse("node", {{"unknown", 1}});
	REQUIRE_FALSE(refused.has_value());
	CHECK(refused.error().node == "node");
	CHECK(refused.error().detail == "unknown key unknown");
	CHECK(asType.parse("node", NodeSettings::object()).has_value());
}

TEST_CASE("A refusal never reaches the type's check, and a refusal from its check carries the node",
          "[settings-table]") {
	checked = 0;
	refuse = false;
	const auto type = ear::makeNodeType<countingSpec, Counting>();
	CHECK_FALSE(type->parse("node", {{"plain", 99}}).has_value());
	CHECK(checked == 0);

	CHECK(type->parse("node", {{"plain", 3}}).has_value());
	CHECK(checked == 1);

	refuse = true;
	const auto refused = type->parse("other", {{"plain", 3}});
	refuse = false;
	REQUIRE_FALSE(refused.has_value());
	CHECK(checked == 2);
	CHECK(refused.error().node == "other");
	CHECK(refused.error().detail == "check says no to 3");
}

namespace settings_table_test_inplace {
constexpr auto fixedRow = ear::setting::required("fixed", setting::number(1, 9));
constexpr auto movingRow = ear::setting::optional("moving", setting::number(1, 9)).inPlace();
constexpr auto limitedRow = ear::setting::optional("limited", setting::number(1, 9)).onlyWithout(movingRow).inPlace();
constexpr auto stuckRow =
	ear::setting::optional("stuck", setting::number(1, 9)).restarts("the device reads it at open");
constexpr ear::SettingsTable<fixedRow, movingRow, limitedRow> inPlaceTable{"inplace"};
constexpr ear::SettingsTable<movingRow, stuckRow> markedTable{"marked"};
constexpr ear::SettingsTable<fixedRow, movingRow> halfMarkedTable{"half"};
constexpr ear::SettingsTable<> emptyTable{"empty"};
} // namespace settings_table_test_inplace

TEST_CASE("A row has one change mark: inPlace, or restarts with its reason", "[settings_table][inPlace]") {
	using namespace settings_table_test_inplace;
	STATIC_REQUIRE_FALSE(fixedRow.marked());
	STATIC_REQUIRE(fixedRow.row().change == setting::Change::restart);
	STATIC_REQUIRE(fixedRow.row().restartReason.empty());
	STATIC_REQUIRE(movingRow.marked());
	STATIC_REQUIRE(movingRow.row().change == setting::Change::inPlace);
	STATIC_REQUIRE(movingRow.row().restartReason.empty());
	STATIC_REQUIRE(limitedRow.row().change == setting::Change::inPlace);
	STATIC_REQUIRE(limitedRow.row().onlyWithout == "moving"); // the marks keep each other
	STATIC_REQUIRE(stuckRow.marked());
	STATIC_REQUIRE(stuckRow.row().change == setting::Change::restart);
	STATIC_REQUIRE(stuckRow.row().restartReason == "the device reads it at open");
	STATIC_REQUIRE(inPlaceTable.changeOf("fixed") == setting::Change::restart);
	STATIC_REQUIRE(inPlaceTable.changeOf("moving") == setting::Change::inPlace);
	STATIC_REQUIRE(inPlaceTable.changeOf("unknown") == setting::Change::restart);
	STATIC_REQUIRE(markedTable.changeOf("stuck") == setting::Change::restart);
	// What TypeSpec requires of its settings and action::call refuses in its arguments.
	STATIC_REQUIRE(decltype(markedTable)::everyRowMarked);
	STATIC_REQUIRE(decltype(markedTable)::anyRowMarked);
	STATIC_REQUIRE_FALSE(decltype(halfMarkedTable)::everyRowMarked);
	STATIC_REQUIRE(decltype(halfMarkedTable)::anyRowMarked);
	STATIC_REQUIRE(decltype(emptyTable)::everyRowMarked);
	STATIC_REQUIRE_FALSE(decltype(emptyTable)::anyRowMarked);
}

namespace settings_table_test_schema {
inline constexpr std::array<std::string_view, 2> sizes{"small", "large"};
std::optional<std::string> isSize(std::string_view text) {
	if (text != "small" && text != "large") return std::nullopt;
	return std::string(text);
}
constexpr auto countRow = setting::defaulted("count", setting::number(1, 8, "channels"), 2)
                              .shapesPorts()
                              .restarts("a test type restarts on it");
constexpr auto sizeRow =
	setting::optional("size", setting::text<isSize>(R"("small" or "large")", {.values = sizes, .maxLength = 5}))
		.inPlace();
constexpr auto labelRow = setting::optional("label", setting::text<isSize>("a label", {.pattern = "^[a-z]+$"}))
                              .defaultFrom(setting::DefaultFrom::nodeName)
                              .inPlace()
                              .shapesPorts();
constexpr auto in = ear::bank::input<"in">;
constexpr auto inside = ear::bank::insideOutput<"inside">;
constexpr ear::TypeSpec schemaSpec{
	.settings = ear::SettingsTable<countRow, sizeRow, labelRow>{"schemed"},
	.banks = ear::Banks<in, inside>{},
	.lifecycle = {.reconfigureDeadline = std::chrono::seconds(3), .recovery = ear::recovery::attempts(4)}};
struct Schemed {
	static ear::Members<schemaSpec> ports(const ear::CheckedOf<schemaSpec>& s) {
		return {in(ear::members(s.get<countRow>())), inside(ear::members(1))};
	}
	ear::Configured configure(ear::CreateOf<schemaSpec>&, const ear::CheckedOf<schemaSpec>&) {
		return ear::Configured::failed("not started in these tests");
	}
	ear::Changed configure(ear::ChangeOf<schemaSpec>&, const ear::CheckedOf<schemaSpec>&,
	                       const ear::CheckedOf<schemaSpec>&) {
		return ear::Changed::restart("not changed in these tests");
	}
};
} // namespace settings_table_test_schema

TEST_CASE("The marks for the type schema keep each other and the row's own", "[settings-table][schema]") {
	using namespace settings_table_test_schema;
	STATIC_REQUIRE(countRow.row().shapesPorts);
	STATIC_REQUIRE(countRow.row().byDefault == ear::SettingValue(2u));
	STATIC_REQUIRE_FALSE(countRow.row().defaultFrom.has_value());
	STATIC_REQUIRE_FALSE(sizeRow.row().shapesPorts);
	STATIC_REQUIRE(labelRow.row().defaultFrom == setting::DefaultFrom::nodeName);
	STATIC_REQUIRE(labelRow.row().change == setting::Change::inPlace);
	STATIC_REQUIRE(countRow.row().restartReason == "a test type restarts on it");
	STATIC_REQUIRE(labelRow.row().shapesPorts);
	constexpr const auto& hints = std::get<ear::TextRule>(sizeRow.row().rule).hints;
	STATIC_REQUIRE(hints.values.size() == 2);
	STATIC_REQUIRE(hints.values[1] == "large");
	STATIC_REQUIRE(hints.maxLength == 5);
	STATIC_REQUIRE(hints.pattern.empty());
	STATIC_REQUIRE(std::get<ear::TextRule>(labelRow.row().rule).hints.pattern == "^[a-z]+$");
	STATIC_REQUIRE(std::get<ear::TextRule>(nameRow.row().rule).hints.values.empty()); // no hints: none given
	STATIC_REQUIRE_FALSE(hints.valuesFrom.has_value());
}

TEST_CASE("A type's schema is its table's rows, its spec's banks and its deadline", "[settings-table][schema]") {
	using namespace settings_table_test_schema;
	const auto type = ear::makeNodeType<schemaSpec, Schemed>();
	const ear::TypeSchema schema = type->schema();
	CHECK(schema.name == "schemed");
	REQUIRE(schema.settings.size() == 3);
	CHECK(schema.settings[0] == &countRow.row());
	CHECK(schema.settings[2]->key == "label");
	REQUIRE(schema.banks.size() == 2);
	CHECK(schema.banks[0].name == "in");
	CHECK(schema.banks[0].direction == ear::Direction::input);
	CHECK(schema.banks[0].reach == ear::PortBank::Reach::routable);
	CHECK(schema.banks[1].name == "inside");
	CHECK(schema.banks[1].reach == ear::PortBank::Reach::inside);
	CHECK(schema.reconfigureDeadline == std::chrono::seconds(3));
	CHECK(schema.recovery == ear::recovery::attempts(4));
	CHECK(type->recovery() == ear::recovery::attempts(4));
	CHECK(type->schema().settings.data() == schema.settings.data()); // the same every call
}

TEST_CASE("A refusal of the walk names its key, and one of the type's check names none", "[settings-table][schema]") {
	checked = 0;
	refuse = false;
	const auto type = ear::makeNodeType<countingSpec, Counting>();
	const auto keyOf = [&](const NodeSettings& settings) {
		const auto parsed = type->parse("node", settings);
		REQUIRE_FALSE(parsed.has_value());
		return std::pair{parsed.error().key, std::string(ear::refusalWords(parsed.error()))};
	};
	CHECK(keyOf({{"plain", 99}}) == std::pair<std::string, std::string>{"plain", "must be a whole number, 1-10"});
	CHECK(keyOf({{"measured", "x"}}) ==
	      std::pair<std::string, std::string>{"measured", "must be a whole number of Hz, 2-20"});
	CHECK(keyOf({{"unknown", 1}}) == std::pair<std::string, std::string>{"unknown", "unknown key unknown"});
	CHECK(keyOf(NodeSettings::array()).first.empty());
	refuse = true;
	const auto byCheck = keyOf({{"plain", 3}});
	refuse = false;
	CHECK(byCheck == std::pair<std::string, std::string>{"", "check says no to 3"});
}

namespace settings_table_test_families {
using namespace settings_table_test;
using ear::NodeSettings;
constexpr auto bandsRow = setting::defaulted("bands", setting::number(0, 16), 2).inPlace();
constexpr auto trimFamily =
	setting::indexed("trimDb", bandsRow, setting::decimal(-24.0, 24.0, "dB", {.decimals = 1}), 0.0).inPlace();
constexpr auto onFamily =
	setting::indexed("on", bandsRow, setting::boolean(), true).restarts("a test type restarts on it");
constexpr auto stepFamily =
	setting::indexed("step", bandsRow, setting::number(1, 9), 1).inPlace().help("one step per band");
constexpr auto zetaRow = setting::optional("zeta", setting::number(0, 9)).inPlace();
constexpr SettingsTable<bandsRow, trimFamily, onFamily, stepFamily, zetaRow> families{"families"};
using Checked = decltype(families)::Checked;

// A member's one spelling: <family>.<n>, n in decimal from 1, no sign and no leading zero.
static_assert(ear::setting::memberNumber("trimDb.1", "trimDb") == 1u);
static_assert(ear::setting::memberNumber("trimDb.12", "trimDb") == 12u);
static_assert(!ear::setting::memberNumber("trimDb.0", "trimDb"));
static_assert(!ear::setting::memberNumber("trimDb.01", "trimDb"));
static_assert(!ear::setting::memberNumber("trimDb.+1", "trimDb"));
static_assert(!ear::setting::memberNumber("trimDb.1.5", "trimDb"));
static_assert(!ear::setting::memberNumber("trimDb.", "trimDb"));
static_assert(!ear::setting::memberNumber("trimDb", "trimDb"));
static_assert(!ear::setting::memberNumber("trimDbx.1", "trimDb"));
static_assert(ear::setting::memberNumber("trimDb.99999999999", "trimDb") == std::numeric_limits<std::uint32_t>::max());
// The row knows its count row and its maximum; the lookups go by the grammar.
static_assert(trimFamily.row().indexedBy == "bands" && trimFamily.row().maxMembers == 16);
static_assert(trimFamily.row().byDefault == ear::SettingValue(0.0) && !trimFamily.row().required);
static_assert(bandsRow.row().maxMembers == 0 && bandsRow.row().indexedBy.empty());
static_assert(families.rowOf("trimDb.12")->row == &trimFamily.row() && families.rowOf("trimDb.12")->member == 12);
static_assert(families.rowOf("zeta")->row == &zetaRow.row() && families.rowOf("zeta")->member == 0);
static_assert(!families.rowOf("trimDb") && !families.rowOf("trimDb.17") && !families.rowOf("trimDb.01"));
static_assert(families.kindOf("trimDb.16") == decimal && families.kindOf("on.1") == boolean);
static_assert(families.kindOf("step.3") == wholeNumber && !families.kindOf("on.17"));
static_assert(families.changeOf("trimDb.2") == setting::Change::inPlace);
static_assert(families.changeOf("on.2") == setting::Change::restart);
static_assert(families.kinds()[1].key == "trimDb" && families.kinds()[1].kind == decimal); // by its family's key
static_assert(decltype(families)::anyRowIndexed && !decltype(numbers)::anyRowIndexed);
static_assert(decltype(families)::everyRowMarked);

std::string told(const NodeSettings& settings) { return refusal(families, settings); }
Checked read(const NodeSettings& settings) {
	auto checked = families.check(settings);
	REQUIRE(checked.has_value());
	return std::move(*checked);
}
} // namespace settings_table_test_families

TEST_CASE("A family's members read their values, or the family's default when absent", "[settings-table][indexed]") {
	using namespace settings_table_test_families;
	const Checked none = read(NodeSettings::object());
	CHECK(none.count<trimFamily>() == 2);
	CHECK(none.get<trimFamily>(0) == 0.0);
	CHECK(none.get<onFamily>(15));
	CHECK(none.get<stepFamily>(3) == 1);
	const Checked some = read({{"bands", 3}, {"trimDb.1", -3.5}, {"trimDb.3", 6}, {"on.2", false}, {"step.16", 9}});
	CHECK(some.count<trimFamily>() == 3);
	CHECK(some.count<onFamily>() == 3);
	CHECK(some.get<trimFamily>(0) == -3.5);
	CHECK(some.get<trimFamily>(1) == 0.0);
	CHECK(some.get<trimFamily>(2) == 6.0);
	CHECK_FALSE(some.get<onFamily>(1));
	CHECK(some.get<onFamily>(0));
	CHECK(some.get<stepFamily>(15) == 9);
	CHECK_THROWS_AS(some.get<trimFamily>(16), std::out_of_range); // member 17: above the maximum, a type bug
}

TEST_CASE("Members above the count are taken and kept, inactive, and members above the maximum are refused",
          "[settings-table][indexed]") {
	using namespace settings_table_test_families;
	const Checked kept = read({{"bands", 1}, {"trimDb.5", -6}, {"trimDb.16", 24}});
	CHECK(kept.count<trimFamily>() == 1);
	CHECK(kept.get<trimFamily>(4) == -6.0);
	CHECK(kept.get<trimFamily>(15) == 24.0);
	CHECK(read({{"bands", 0}, {"on.1", false}}).count<onFamily>() == 0);
	CHECK(told({{"trimDb.17", 0}}) == "trimDb.17: no such member (bands is at most 16)");
	CHECK(told({{"on.99999999999", true}}) == "on.99999999999: no such member (bands is at most 16)");
	const auto refused = families.checkArgs({{"step.17", 1}});
	REQUIRE_FALSE(refused.has_value());
	CHECK(refused.error().key == "step.17");
}

TEST_CASE("Every other spelling of a member is an unknown key, and unknown keys beside a family are unknown",
          "[settings-table][indexed]") {
	using namespace settings_table_test_families;
	for (const char* key : {"trimDb.0", "trimDb.01", "trimDb.+1", "trimDb.1.5", "trimDb.", "trimDb", "trimDb.-1",
	                        "trimDb.1x", "trimDb-1", "TrimDb.1"}) {
		INFO(key);
		CHECK(told({{key, 0}}) == std::string("unknown key ") + key);
	}
	CHECK(told({{"trimDb.1", 0}, {"other", 1}}) == "unknown key other");
	const auto refused = families.checkArgs({{"trimDb.2", 0}, {"trimDb.02", 0}});
	REQUIRE_FALSE(refused.has_value());
	CHECK(refused.error().key == "trimDb.02");
}

TEST_CASE("A family walks in its place, member by member in number order, each refusal naming the member",
          "[settings-table][indexed]") {
	using namespace settings_table_test_families;
	// The object's own order is "trimDb.10" before "trimDb.2"; the walk's is by number.
	CHECK(told({{"trimDb.10", "x"}, {"trimDb.2", 99}}) == "trimDb.2: must be a number of dB from -24 to 24");
	CHECK(told({{"trimDb.10", "x"}}) == "trimDb.10: must be a number of dB from -24 to 24");
	// Rows in table order: the count row, then each family, then the plain row after them.
	CHECK(told({{"bands", 17}, {"trimDb.1", "x"}}) == "bands: must be a whole number, 0-16");
	CHECK(told({{"zeta", 99}, {"on.4", 1}}) == "on.4: must be true or false");
	CHECK(told({{"zeta", 99}, {"step.4", 0}}) == "step.4: must be a whole number, 1-9");
	CHECK(told({{"zeta", 99}, {"step.4", 2}}) == "zeta: must be a whole number, 0-9");
	const auto refused = families.checkArgs({{"on.3", "yes"}});
	REQUIRE_FALSE(refused.has_value());
	CHECK(refused.error().key == "on.3");
	CHECK(refused.error().text == "on.3: must be true or false");
}

// Choice rows (docs/writing-a-node-type.md#choice-rows): a closed set of names, each read as its enumerator.
namespace settings_table_test_choices {
using namespace settings_table_test;
enum class Shape { peak, lowShelf, highShelf };
// Enumerators need not be in order, nor start at 0: a name's index is its place in the list, its value its own.
enum class Mode : std::uint8_t { twoPass = 7, fast = 2 };
constexpr auto shapeRow =
	setting::defaulted(
		"shape",
		setting::choice<Shape>({{"peak", Shape::peak}, {"lowShelf", Shape::lowShelf}, {"highShelf", Shape::highShelf}}),
		Shape::lowShelf)
		.inPlace();
constexpr auto modeRow =
	setting::optional("mode", setting::choice<Mode>({{"two pass", Mode::twoPass}, {"fast", Mode::fast}})).inPlace();
constexpr auto pickRow = setting::required("pick", setting::choice<Shape>({{"peak", Shape::peak}})).inPlace();
constexpr auto bandsRow = setting::defaulted("bands", setting::number(0, 4), 2).inPlace();
constexpr auto typeFamily =
	setting::indexed(
		"type", bandsRow,
		setting::choice<Shape>({{"peak", Shape::peak}, {"lowShelf", Shape::lowShelf}, {"highShelf", Shape::highShelf}}),
		Shape::peak)
		.inPlace();
constexpr SettingsTable<shapeRow, modeRow, pickRow, bandsRow, typeFamily> choices{"t"};
using Checked = decltype(choices)::Checked;

static_assert(choices.kinds()[0].kind == choice && choices.kindOf("mode") == choice);
static_assert(choices.kindOf("type.4") == choice && !choices.kindOf("type.5"));
static_assert(shapeRow.row().byDefault == ear::SettingValue(ear::ChoiceIndex{1})); // by its place: lowShelf
static_assert(typeFamily.row().byDefault == ear::SettingValue(ear::ChoiceIndex{0}));
static_assert(std::get<ear::ChoiceRule>(modeRow.row().rule).count == 2);
static_assert(std::get<ear::ChoiceRule>(modeRow.row().rule).taken()[0] == "two pass");
static_assert(std::get<ear::ChoiceRule>(modeRow.row().rule).values[0] == 7);

Checked read(const NodeSettings& settings) {
	auto checked = choices.check(settings);
	REQUIRE(checked.has_value());
	return std::move(*checked);
}
} // namespace settings_table_test_choices

TEST_CASE("A choice is one of its names, read as its enumerator", "[settings-table][choice]") {
	using namespace settings_table_test_choices;
	const Checked none = read({{"pick", "peak"}});
	static_assert(std::same_as<decltype(none.get<shapeRow>()), Shape>);
	static_assert(std::same_as<decltype(none.get<modeRow>()), std::optional<Mode>>);
	static_assert(std::same_as<decltype(none.get<typeFamily>(0)), Shape>);
	CHECK(none.get<shapeRow>() == Shape::lowShelf); // its default
	CHECK_FALSE(none.get<modeRow>().has_value());
	CHECK(none.get<pickRow>() == Shape::peak);
	CHECK(none.get<typeFamily>(3) == Shape::peak); // a member's default
	const Checked given = read({{"shape", "highShelf"},
	                            {"mode", "two pass"},
	                            {"pick", "peak"},
	                            {"type.2", "lowShelf"},
	                            {"type.4", "highShelf"}});
	CHECK(given.get<shapeRow>() == Shape::highShelf);
	CHECK(given.get<modeRow>() == Mode::twoPass);
	CHECK(given.get<typeFamily>(0) == Shape::peak);
	CHECK(given.get<typeFamily>(1) == Shape::lowShelf);
	CHECK(given.get<typeFamily>(3) == Shape::highShelf);
	CHECK(read({{"pick", "peak"}, {"mode", "fast"}}).get<modeRow>() == Mode::fast);
}

TEST_CASE("A choice refuses anything but one of its names, and names them", "[settings-table][choice]") {
	using namespace settings_table_test_choices;
	// Exactly as declared: no case folding, no trimming, never its index or its enumerator's value.
	for (const std::string_view bad :
	     {R"("Peak")", R"(" peak")", R"("")", "0", "1", "true", "null", "[]", R"(["peak"])"}) {
		INFO(bad);
		CHECK(refusal(choices, {{"pick", "peak"}, {"shape", parsed(bad)}}) ==
		      R"(shape: must be one of "peak", "lowShelf" and "highShelf")");
	}
	CHECK(refusal(choices, {{"pick", "peak"}, {"mode", 7}}) == R"(mode: must be one of "two pass" and "fast")");
	CHECK(refusal(choices, {{"pick", "lowShelf"}}) == R"(pick: must be one of "peak")");
	CHECK(refusal(choices, NodeSettings::object()) == "pick: missing");
	const auto refused = choices.checkArgs({{"pick", "peak"}, {"type.3", "notch"}});
	REQUIRE_FALSE(refused.has_value());
	CHECK(refused.error().key == "type.3");
	CHECK(refused.error().text == R"(type.3: must be one of "peak", "lowShelf" and "highShelf")");
}
