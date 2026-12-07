// The graph file model: ear.conf loaded with knobly and read with ear's directives
// (docs/graph-file.md#edits-at-the-source; graph_file_model.hpp). knobly finds the language's
// problems; this file finds ear's (unknown and malformed directives, the graph block and its rates, @include),
// and turns knobly's places into the wire's through placeIn. Edits are made at the source on a
// fresh load of the text, through knobly's written layer, and the result is loaded again.
#include "graph_file_model.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#include <knobly/knobly.hpp>
#include <knobly/rendered.hpp>
#include <knobly/written.hpp>

#include "ear/core/decimal_text.hpp"
#include "ear/core/rate_text.hpp"
#include "place.hpp"

namespace ear::config {
namespace {

namespace vl = knobly;
namespace vw = knobly::written;
namespace vr = knobly::rendered;
using json = nlohmann::json;

constexpr std::string_view graphName = "graph";
constexpr std::string_view rateKey = "rate";
constexpr std::string_view blockSizeKey = "block_size";
/// The graph's settings as a written example, in every message that says what to write.
constexpr std::string_view graphExample = "graph { rate 48khz; block_size 256; }";
/// The top-level directives the graph block replaced (docs/graph-file.md#directives): refused, with what to write.
constexpr std::string_view oldFrequencyName = "graph_frequency";
constexpr std::string_view oldBlockSizeName = "block_size";
constexpr std::string_view nodeName = "node";
constexpr std::string_view routeName = "route";
constexpr std::string_view includeWord = "@include";
constexpr std::string_view includeMessage = "@include is not supported yet: write the whole graph in ear.conf";
// The framework's keys in a node's block (graph_spec.hpp's disabledKey, titleKey and labelKey): read beside the
// settings, never one of them.
constexpr std::string_view disabledShape = "disabled takes true or false: write disabled true;";
constexpr std::string_view disabledHint = "to disable a node, write disabled true; inside its braces";
/// A `disabled` key given inside a node's settings (docs/control-port.md#methods).
constexpr std::string_view disabledNotASetting =
	"disabled is not a setting: use node.disable and node.enable, or \"disabled\": true on node.add";
constexpr std::string_view titleShape = "title takes one text: write title \"Family Room\";";
constexpr std::string_view labelShape = "label takes a port and a text: write label in1.1 \"TV\";";
/// A `title` or `label` key given inside a node's settings (docs/control-port.md#titles-and-labels).
constexpr std::string_view titleNotASetting = "title is not a setting: use node.setTitle, or \"title\" on node.add";
constexpr std::string_view labelNotASetting = "label is not a setting: use node.setLabel, or \"labels\" on node.add";

/// A framework key given among a node's settings (graph_spec.hpp): refused, saying what to use; none otherwise.
std::optional<InvalidSettings> frameworkKeyIn(const NodeName& node, const NodeSettings& settings) {
	for (const auto& [key, words] : {std::pair{disabledKey, disabledNotASetting}, std::pair{titleKey, titleNotASetting},
	                                 std::pair{labelKey, labelNotASetting}})
		if (settings.contains(key)) return InvalidSettings{node, std::string(words), std::string(key)};
	return std::nullopt;
}

bool frameworkKey(std::string_view key) { return key == disabledKey || key == titleKey || key == labelKey; }

control::TextPlace placeOf(std::string_view text, const vl::place& place) {
	const auto start = place.span().start();
	return placeIn(text, static_cast<std::uint32_t>(start.line()), static_cast<std::uint32_t>(start.column()));
}

/// The wire's place of byte `offset` of `text`.
control::TextPlace placeAt(std::string_view text, std::size_t offset) {
	offset = std::min(offset, text.size());
	const auto before = text.substr(0, offset);
	const auto line0 = static_cast<std::uint32_t>(std::count(before.begin(), before.end(), '\n'));
	const auto lineStart = before.rfind('\n');
	const std::size_t column0 = lineStart == std::string_view::npos ? offset : offset - lineStart - 1;
	return placeIn(text, line0, static_cast<std::uint32_t>(column0));
}

/// A node's statement is its own when it is written at the top level and read once: node.setText may replace it
/// (docs/control-port.md#a-nodes-own-text). One in a snippet, however many use it, is shared.
bool ownStatement(const vw::statement& statement) { return !statement.parent() && statement.copies().size() == 1; }

/// Where `statement` (a wanted node's, named `name`) is written in `text`, owned comments included.
control::NodeText nodeTextOf(std::string_view text, const std::string& name, const vw::statement& statement) {
	const auto span = statement.place().span();
	return control::NodeText{name, placeAt(text, static_cast<std::size_t>(span.start().offset())),
	                         placeAt(text, static_cast<std::size_t>(span.end().offset())), !ownStatement(statement)};
}

control::Diagnostic plain(std::string_view text, const vl::located_diagnostic& diagnostic) {
	const auto code = diagnostic.code();
	std::string name = std::holds_alternative<vl::diagnostic_code>(code)
	                       ? vl::to_string(std::get<vl::diagnostic_code>(code))
	                       : std::string(std::get<vl::program_code>(code).view());
	return control::Diagnostic{diagnostic.severity() == vl::severity::warning ? control::Severity::warning
	                                                                          : control::Severity::error,
	                           std::move(name), diagnostic.message(), placeOf(text, diagnostic.place())};
}

/// knobly's E3008 for the @include word: ear has no include extension yet.
bool isUnsupportedInclude(std::string_view text, const vl::located_diagnostic& diagnostic) {
	const auto code = diagnostic.code();
	if (!std::holds_alternative<vl::diagnostic_code>(code) ||
	    std::get<vl::diagnostic_code>(code) != vl::diagnostic_code::unknown_extension)
		return false;
	const auto span = diagnostic.place().span();
	const auto start = static_cast<std::size_t>(span.start().offset());
	const auto end = static_cast<std::size_t>(span.end().offset());
	return start <= end && end <= text.size() && text.substr(start, end - start) == includeWord;
}

/// The byte range of one statement of ear.conf: a diagnostic starting inside it is placed on it.
struct ByteRange {
	std::int64_t start;
	std::int64_t end;
	bool holds(const vl::place& place) const {
		const auto at = place.span().start().offset();
		return at >= start && at < end;
	}
};

ByteRange rangeOf(const vr::directive& directive) {
	const auto span = directive.written().place().span();
	return ByteRange{span.start().offset(), span.end().offset()};
}

/// The kind `type` declares for `key`; nothing when it declares none or the type is unknown.
std::optional<SettingKind> declaredKind(const NodeType* type, std::string_view key) {
	if (type == nullptr) return std::nullopt;
	return type->kindOf(key);
}

/// `<node>:<port>`, split at its first ':', each part non-empty; nothing otherwise.
std::optional<PortRef> splitEnd(const std::string& text) {
	const auto colon = text.find(':');
	if (colon == std::string::npos || colon == 0 || colon + 1 == text.size()) return std::nullopt;
	return PortRef{text.substr(0, colon), text.substr(colon + 1)};
}

/// One of the graph block's two lines: whether it was seen and where it is written.
struct FormatLine {
	std::optional<ByteRange> range;
	bool seen = false;
};

/// A whole number from 1 to the engine's 32 bits as knobly's integer reader gives it, read quietly; nothing otherwise.
std::optional<std::uint32_t> quietWhole(const vr::directive& directive) {
	if (directive.values().size() != 1 || directive.block()) return std::nullopt;
	try {
		const auto number = directive.values().at(0).integer();
		if (number < 1 || number > std::numeric_limits<std::uint32_t>::max()) return std::nullopt;
		return static_cast<std::uint32_t>(number);
	} catch (const vl::diagnostic_error&) {
		return std::nullopt;
	}
}

/// Reads ear.conf's rendered tree with ear's directives, collecting ear's diagnostics.
class Reader {
public:
	Reader(std::string_view text, const NodeCatalogue& catalogue) : text_(text), catalogue_(catalogue) {}

	void readTop(const vr::rendered& tree) {
		std::vector<vr::directive> old; // graph_frequency and block_size at the top level
		for (const vr::directive& directive : tree.block()) {
			const std::string name = directive.name();
			if (name == graphName) readGraph(directive);
			else if (name == nodeName) readNode(directive);
			else if (name == routeName) readRoute(directive);
			else if (name == oldFrequencyName || name == oldBlockSizeName) old.push_back(directive);
			else
				report(directive.error(
					std::format("{} is not one of ear's directives: ear.conf takes graph, node and route", name),
					vl::program_code(unknownDirectiveCode)));
		}
		if (!old.empty()) {
			const std::string hint = movedHint(old);
			for (const vr::directive& directive : old)
				report(directive.error(std::format("{} is no longer a directive: {}", directive.name(), hint),
				                       vl::program_code(unknownDirectiveCode)));
		} else if (!graph_.seen) {
			// An old file's lines already say what to write; a file with neither gets this.
			report(tree.error(std::format("graph is missing: write {}", graphExample),
			                  vl::program_code(missingDirectiveCode)));
		}
	}

	/// The graph block's rate and block_size read, and none of knobly's diagnostics is placed on either. (ear's own
	/// never is once both read: each of them on a line leaves its value unset, and a repeated line's sits on the
	/// repeat, outside the first line's range.)
	std::optional<AudioFormat> format(const vl::sequence<vl::located_diagnostic>& knobly) const {
		if (!rate_ || !blockSize_) return std::nullopt;
		for (const auto& diagnostic : knobly)
			if (rateLine_.range->holds(diagnostic.place()) || blockSizeLine_.range->holds(diagnostic.place()))
				return std::nullopt;
		return AudioFormat{*rate_, *blockSize_};
	}

	/// ear's diagnostics, in text order.
	std::vector<control::Diagnostic> diagnostics() const {
		std::vector<control::Diagnostic> all;
		for (const auto& diagnostic : found_) all.push_back(plain(text_, diagnostic));
		std::stable_sort(all.begin(), all.end(), [](const control::Diagnostic& a, const control::Diagnostic& b) {
			return std::pair{a.place.line, a.place.column} < std::pair{b.place.line, b.place.column};
		});
		return all;
	}

	std::vector<NodeSpec> nodes;
	std::vector<Route> routes;
	Placements placements;
	std::vector<control::NodeText> nodeTexts; // parallel to nodes

private:
	void report(const vl::diagnostic_error& error) { found_.push_back(error.diagnostic()); }

	/// Runs one knobly reader; its diagnostic (a value of the wrong kind or spelling) is recorded.
	template <class Read> auto attempt(Read read) -> std::optional<decltype(read())> {
		try {
			return read();
		} catch (const vl::diagnostic_error& error) {
			report(error);
			return std::nullopt;
		}
	}

	bool oneValueNoBlock(const vr::directive& directive) {
		if (directive.values().size() == 1 && !directive.block()) return true;
		report(directive.error(std::format("{} takes one value and no block", directive.name()),
		                       vl::program_code(badDirectiveCode)));
		return false;
	}

	/// What an old file writes instead (docs/graph-file.md#directives): its own values where they read, else the
	/// example's.
	static std::string movedHint(const std::vector<vr::directive>& old) {
		std::string rate = "48khz";
		std::string blockSize = "256";
		bool rateFound = false;
		bool blockSizeFound = false;
		for (const vr::directive& directive : old) {
			const auto number = quietWhole(directive);
			if (!number) continue;
			if (directive.name() == oldFrequencyName && !rateFound) {
				rate = rateText(*SampleRate::of(*number));
				rateFound = true;
			} else if (directive.name() == oldBlockSizeName && !blockSizeFound) {
				blockSize = std::to_string(*number);
				blockSizeFound = true;
			}
		}
		return std::format("graph settings moved: write graph {{ rate {}; block_size {}; }}", rate, blockSize);
	}

	/// `graph { rate <rate>; block_size <frames>; }`: once, no value, a block holding exactly these two keys, each once.
	void readGraph(const vr::directive& directive) {
		if (graph_.seen) {
			report(directive.error("graph is given twice", vl::program_code(badDirectiveCode)));
			return;
		}
		graph_.seen = true;
		const auto block = directive.block();
		if (!directive.values().empty() || !block) {
			report(directive.error(std::format("graph takes no value and a block: {}", graphExample),
			                       vl::program_code(badDirectiveCode)));
			return;
		}
		for (const vr::directive& setting : *block) {
			const std::string key = setting.name();
			if (key == rateKey) readGraphRate(setting);
			else if (key == blockSizeKey) readBlockSize(setting);
			else
				report(setting.error(std::format("graph has no setting {}: it takes rate and block_size", key),
				                     vl::program_code(badDirectiveCode)));
		}
		if (!rateLine_.seen)
			report(directive.error("graph is missing rate: write rate 48khz; inside graph { }",
			                       vl::program_code(missingDirectiveCode)));
		if (!blockSizeLine_.seen)
			report(directive.error("graph is missing block_size: write block_size 256; inside graph { }",
			                       vl::program_code(missingDirectiveCode)));
	}

	/// The first sight of a graph key; false, reported, for a second.
	bool firstSight(const vr::directive& setting, FormatLine& line) {
		if (line.seen) {
			report(setting.error(std::format("graph's {} is given twice", setting.name()),
			                     vl::program_code(badDirectiveCode)));
			return false;
		}
		line.seen = true;
		line.range = rangeOf(setting);
		return true;
	}

	void readGraphRate(const vr::directive& setting) {
		if (!firstSight(setting, rateLine_)) return;
		const auto values = setting.values();
		if (values.size() == 2 && !setting.block()) { // `rate 48 khz;`: the unit written apart
			const std::string unit = values.at(1).text();
			if (readRate("1" + unit)) {
				report(setting.error("rate takes one value: write the unit with no space, such as 48khz",
				                     vl::program_code(badRateCode)));
				return;
			}
		}
		if (!oneValueNoBlock(setting)) return;
		const auto value = values.at(0);
		const auto word = attempt([&] { return value.word(); });
		if (!word) return;
		const auto rate = readRate(*word, graphRates);
		if (!rate) {
			report(value.error(std::format("rate: {}", rate.error()), vl::program_code(badRateCode)));
			return;
		}
		rate_ = *rate;
	}

	void readBlockSize(const vr::directive& setting) {
		if (!firstSight(setting, blockSizeLine_)) return;
		if (!oneValueNoBlock(setting)) return;
		const auto value = setting.values().at(0);
		const auto number = attempt([&] { return value.integer(); });
		if (!number) return;
		if (*number < 1 || *number > std::numeric_limits<std::uint32_t>::max()) {
			report(value.error(std::format("{} takes a whole number from 1 to {}", blockSizeKey,
			                               std::numeric_limits<std::uint32_t>::max()),
			                   vl::program_code(badDirectiveCode)));
			return;
		}
		blockSize_ = static_cast<std::uint32_t>(*number);
	}

	void readNode(const vr::directive& directive) {
		const auto values = directive.values();
		if (values.size() != 2) {
			// The spelling an earlier design wrote (`node card porch disabled { ... }`) gets a hint.
			bool disabledWord = false;
			for (const vw::expanded_value& value : values)
				disabledWord = disabledWord || (value.kind() == vl::value_kind::word && value.text() == disabledKey);
			std::string message = "node takes a type and a name: node <type> <name> [{ <setting> <value>; ... }]";
			if (disabledWord) message += std::format("; {}", disabledHint);
			report(directive.error(message, vl::program_code(badDirectiveCode)));
			return;
		}
		const auto type = attempt([&] { return values.at(0).string(); });
		const auto name = attempt([&] { return values.at(1).string(); });
		bool ok = type && name;
		NodeSettings settings = NodeSettings::object();
		bool disabledSeen = false;
		bool disabled = false;
		bool titleSeen = false;
		NodeDisplay display;
		if (const auto block = directive.block()) {
			const NodeType* nodeType = type ? catalogue_.find(*type) : nullptr;
			for (const vr::directive& setting : *block) {
				const std::string key = setting.name();
				if (key == disabledKey) { // the framework's, read before and apart from the type's settings
					if (!readDisabled(setting, disabledSeen, disabled)) ok = false;
					continue;
				}
				if (key == titleKey) { // the framework's too: display data no type sees
					if (!readTitle(setting, titleSeen, display)) ok = false;
					continue;
				}
				if (key == labelKey) {
					if (!readLabel(setting, display)) ok = false;
					continue;
				}
				if (settings.contains(key)) {
					report(setting.error(std::format("setting {} is given twice", key),
					                     vl::program_code(badDirectiveCode)));
					ok = false;
					continue;
				}
				if (!oneValueNoBlock(setting)) {
					ok = false;
					continue;
				}
				const auto value = setting.values().at(0);
				// Undeclared, or an unknown type: read as text, and the plan judges it.
				const SettingKind kind = declaredKind(nodeType, key).value_or(SettingKind::text);
				if (kind == SettingKind::wholeNumber) {
					if (const auto number = attempt([&] { return value.integer(); })) settings[key] = *number;
					else ok = false;
				} else if (kind == SettingKind::rate) { // any rate the grammar gives: the range is the row's
					if (const auto rate = readSettingRate(key, value)) settings[key] = rateSetting(*rate);
					else ok = false;
				} else if (kind == SettingKind::boolean) { // knobly's boolean, as disabled's
					if (const auto flag = attempt([&] { return value.boolean(); })) settings[key] = *flag;
					else ok = false;
				} else if (kind == SettingKind::decimal) { // any number word knobly reads: the range is the row's
					if (const auto number = attempt([&] { return value.number(); })) settings[key] = *number;
					else ok = false;
				} else { // text, and a choice's name: a word or a string; the row judges the name
					if (const auto text = attempt([&] { return value.string(); })) settings[key] = *text;
					else ok = false;
				}
			}
		}
		if (!ok) return;
		nodes.push_back(NodeSpec{*name, *type, std::move(settings), disabled, std::move(display)});
		placements.nodes.push_back(placeOf(text_, directive.written().place()));
		nodeTexts.push_back(nodeTextOf(text_, *name, directive.written()));
	}

	/// A rate setting's value written with its unit (docs/graph-file.md#rates); nothing, reported, otherwise.
	std::optional<SampleRate> readSettingRate(const std::string& key, const vw::expanded_value& value) {
		const auto word = attempt([&] { return value.word(); });
		if (!word) return std::nullopt;
		const auto rate = readRate(*word);
		if (!rate) {
			report(value.error(std::format("{}: {}", key, rate.error()), vl::program_code(badRateCode)));
			return std::nullopt;
		}
		return *rate;
	}

	/// One `disabled` line: one value, knobly's boolean (E4006 for another word, E4002 for another kind), no block, at
	/// most once in a block. False when the line is refused.
	bool readDisabled(const vr::directive& setting, bool& seen, bool& disabled) {
		if (seen) {
			report(setting.error(std::format("setting {} is given twice", disabledKey),
			                     vl::program_code(badDirectiveCode)));
			return false;
		}
		seen = true;
		if (setting.values().size() != 1 || setting.block()) {
			report(setting.error(std::string(disabledShape), vl::program_code(badDirectiveCode)));
			return false;
		}
		const auto value = attempt([&] { return setting.values().at(0).boolean(); });
		if (!value) return false;
		disabled = *value;
		return true;
	}

	/// One `title` line: one text (a word, a string or a variable holding one), no block, at most once in a block. Any
	/// text is a title (docs/graph-file.md#titles-and-labels). False when the line is refused.
	bool readTitle(const vr::directive& setting, bool& seen, NodeDisplay& display) {
		if (seen) {
			report(setting.error(std::format("{} is given twice", titleKey), vl::program_code(badDirectiveCode)));
			return false;
		}
		seen = true;
		if (setting.values().size() != 1 || setting.block()) {
			report(setting.error(std::string(titleShape), vl::program_code(badDirectiveCode)));
			return false;
		}
		const auto text = attempt([&] { return setting.values().at(0).string(); });
		if (!text) return false;
		display.title = *text;
		return true;
	}

	/// One `label <port> <text>` line: two values read as text, the port not empty, no block, at most once per port in a
	/// block. The port is not checked against the node's ports: a label on a port the node lacks now is kept. An empty
	/// port is refused, as the control port refuses one, so every label read is one `node.add` takes back
	/// (docs/graph-file.md#titles-and-labels). False when refused.
	bool readLabel(const vr::directive& setting, NodeDisplay& display) {
		if (setting.values().size() != 2 || setting.block()) {
			report(setting.error(std::string(labelShape), vl::program_code(badDirectiveCode)));
			return false;
		}
		const auto port = attempt([&] { return setting.values().at(0).string(); });
		const auto text = attempt([&] { return setting.values().at(1).string(); });
		if (!port || !text) return false;
		if (port->empty()) {
			report(setting.error(std::string(labelShape), vl::program_code(badDirectiveCode)));
			return false;
		}
		if (!display.labels.emplace(*port, *text).second) {
			report(setting.error(std::format("{} {} is given twice", labelKey, *port),
			                     vl::program_code(badDirectiveCode)));
			return false;
		}
		return true;
	}

	std::optional<PortRef> readEnd(const vw::expanded_value& value) {
		const auto text = attempt([&] { return value.string(); });
		if (!text) return std::nullopt;
		auto end = splitEnd(*text);
		if (!end)
			report(value.error(std::format("{} is not <node>:<port>", *text), vl::program_code(badDirectiveCode)));
		return end;
	}

	void readRoute(const vr::directive& directive) {
		const auto values = directive.values();
		if (values.size() != 2 || directive.block()) {
			report(directive.error("route takes two ports and no block: route <node>:<port> <node>:<port>;",
			                       vl::program_code(badDirectiveCode)));
			return;
		}
		const auto from = readEnd(values.at(0));
		const auto to = readEnd(values.at(1));
		if (!from || !to) return;
		routes.push_back(Route{*from, *to});
		placements.routes.push_back(placeOf(text_, directive.written().place()));
	}

	std::string_view text_;
	const NodeCatalogue& catalogue_;
	FormatLine graph_; // the block itself: only seen is used
	FormatLine rateLine_;
	FormatLine blockSizeLine_;
	std::optional<SampleRate> rate_;
	std::optional<std::uint32_t> blockSize_;
	std::vector<vl::located_diagnostic> found_;
};

/// knobly's processor with no extension registered, over a memory source holding only rootDocument.
vw::document_graph loadGraph(const std::string& text) {
	auto files = std::make_shared<vl::ordered_map<std::string, std::string>>();
	files->insert_or_assign(std::string(rootDocument), text);
	const vw::processor processor(vw::processor_options{.source = vl::memory_source(files)});
	return processor.load(rootDocument);
}

// ---- Edits at the source ----

/// A text knobly can write as a string: its grammar's STRING has escapes for newline, tab and
/// carriage return only, so any other control character (U+0000 to U+001F, U+007F) has no written
/// form, and knobly's quote() would give text its own reader refuses.
bool writable(std::string_view text) {
	return std::none_of(text.begin(), text.end(), [](char c) {
		const auto byte = static_cast<unsigned char>(c);
		return (byte < 0x20 && c != '\n' && c != '\t' && c != '\r') || byte == 0x7F;
	});
}

/// knobly's quote of a text, escapes included. Not named `quoted`: a std::string argument would find std::quoted by
/// argument-dependent lookup wherever <iomanip> comes in through another header (<chrono> brings it).
std::string knoblyQuoted(std::string_view text) {
	const vl::config_text quote = vl::quote(text);
	return std::string(quote.view());
}

/// Every character is in [A-Za-z0-9_-] or `more`.
bool bareWord(std::string_view word, std::string_view more = "") {
	return !word.empty() && std::all_of(word.begin(), word.end(), [more](char c) {
		return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
		       more.find(c) != std::string_view::npos;
	});
}

/// A name or type: bare when it is a bare word, otherwise quoted.
std::string wordText(std::string_view word) { return bareWord(word) ? std::string(word) : knoblyQuoted(word); }

/// A route's end: bare when its node is a bare word and its port one with a port's '.', otherwise quoted.
std::string endText(const PortRef& end) {
	const std::string joined = end.node + ":" + end.port;
	return bareWord(end.node) && bareWord(end.port, ".") ? joined : knoblyQuoted(joined);
}

/// A setting's key is written as a directive name: a word starting with a letter or one of _ . / * ?,
/// then letters, digits and _ . / * ? - @ # + : (knobly's language page).
bool writableKey(std::string_view key) {
	const auto letter = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
	const auto first = [&](char c) { return letter(c) || std::string_view("_./*?").find(c) != std::string_view::npos; };
	const auto rest = [&](char c) {
		return first(c) || (c >= '0' && c <= '9') || std::string_view("-@#+:").find(c) != std::string_view::npos;
	};
	return !key.empty() && first(key.front()) && std::all_of(key.begin() + 1, key.end(), rest);
}

/// A text setting's value as knobly text: quoted, or refused when knobly cannot write it.
std::expected<std::string, InvalidSettings> textValue(const NodeName& node, const std::string& key,
                                                      const std::string& text) {
	if (!writable(text))
		return std::unexpected(InvalidSettings{node, key + ": holds a control character ear.conf cannot hold", key});
	return knoblyQuoted(text);
}

/// One setting's value as knobly text: text is knobly's quote of the JSON string, a whole number the
/// bare integer, a rate its unit form (rateText: 44.1khz), a boolean the bare word true or false, a decimal its
/// shortest fixed text (decimalText: -3.5, -6), a choice its name, bare when it is a word that starts with a letter
/// (lowShelf) and otherwise quoted; an undeclared key takes a string (quoted) or an integer (bare).
std::expected<std::string, InvalidSettings> valueText(const NodeName& node, const NodeType* type,
                                                      const std::string& key, const json& value) {
	if (!writableKey(key)) return std::unexpected(InvalidSettings{node, key + ": cannot be written", key});
	if (const auto kind = declaredKind(type, key)) {
		if (*kind == SettingKind::text) {
			if (!value.is_string()) return std::unexpected(InvalidSettings{node, key + ": expected text", key});
			return textValue(node, key, value.get<std::string>());
		}
		if (*kind == SettingKind::rate) { // written with its unit; the row's range is the plan's to judge
			const auto rate = rateOfSetting(value);
			if (!rate)
				return std::unexpected(InvalidSettings{node, key + ": expected a whole number of Hz above 0", key});
			return rateText(*rate);
		}
		if (*kind == SettingKind::boolean) {
			if (!value.is_boolean())
				return std::unexpected(InvalidSettings{node, key + ": expected true or false", key});
			return std::string(value.get<bool>() ? "true" : "false");
		}
		if (*kind == SettingKind::choice) { // the name; whether it is one of the row's is the plan's to judge
			if (!value.is_string()) return std::unexpected(InvalidSettings{node, key + ": expected a name", key});
			const std::string& name = value.get_ref<const std::string&>();
			const bool letterFirst =
				!name.empty() && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= 'a' && name[0] <= 'z'));
			if (letterFirst && bareWord(name)) return name;
			return textValue(node, key, name);
		}
		if (*kind == SettingKind::decimal) { // the shortest fixed text; the row's range is the plan's to judge
			if (!value.is_number() || !std::isfinite(value.get<double>()))
				return std::unexpected(InvalidSettings{node, key + ": expected a number", key});
			return decimalText(value.get<double>());
		}
		if (!value.is_number_integer())
			return std::unexpected(InvalidSettings{node, key + ": expected a whole number", key});
		return value.dump();
	}
	if (value.is_string()) return textValue(node, key, value.get<std::string>());
	if (value.is_number_integer()) return value.dump();
	return std::unexpected(InvalidSettings{node, key + ": cannot be written", key});
}

/// `<key> <value>; ...` for every key of `settings`, in JSON order.
std::expected<std::string, InvalidSettings> settingsText(const NodeName& node, const NodeType* type,
                                                         const json& settings) {
	std::string all;
	for (const auto& [key, value] : settings.items()) {
		auto written = valueText(node, type, key, value);
		if (!written) return std::unexpected(written.error());
		if (!all.empty()) all += ' ';
		all += std::format("{} {};", key, *written);
	}
	return all;
}

/// A port as a `label` line names it: bare when it is a word with a port's '.', otherwise quoted.
std::string portText(const PortName& port) { return bareWord(port, ".") ? port : knoblyQuoted(port); }

/// A `title` line's values: the text quoted (as any text setting's is).
std::string titleValues(const std::string& text) { return knoblyQuoted(text); }

/// A `label` line's values: the port and the text quoted.
std::string labelValues(const PortName& port, const std::string& text) {
	return std::format("{} {}", portText(port), knoblyQuoted(text));
}

/// One framework line: `<key> <values>;`.
std::string frameworkLine(std::string_view key, const std::string& values) {
	return std::format("{} {};", key, values);
}

/// A fresh load of one text, rendered, with what the edits look up in it.
class Editing {
public:
	explicit Editing(const std::string& text) : text_(text), graph_(loadGraph(text)), tree_(vr::render(graph_)) {}

	std::optional<vr::directive> node(const NodeName& name) const {
		for (const vr::directive& directive : tree_.block().directives(nodeName))
			if (nameOf(directive) == name) return directive;
		return std::nullopt;
	}

	/// The node's own `disabled` line as rendered (from its block, a snippet it uses or a variable); none when absent.
	static std::optional<vr::directive> disabledOf(const vr::directive& node) { return lineOf(node, disabledKey); }

	/// The node's own line of a framework key as rendered: `title`, or with `port` the `label` line naming it; none
	/// when absent.
	static std::optional<vr::directive> lineOf(const vr::directive& node, std::string_view key,
	                                           const std::optional<PortName>& port = std::nullopt) {
		if (const auto block = node.block())
			for (const vr::directive& setting : *block) {
				if (setting.name() != key) continue;
				if (!port) return setting;
				const auto values = setting.values();
				if (values.size() != 2) continue;
				try {
					if (values.at(0).string() == *port) return setting;
				} catch (const vl::diagnostic_error&) {
				}
			}
		return std::nullopt;
	}

	/// Every route naming `node` at either end, in text order.
	std::vector<vr::directive> routesOf(const NodeName& node) const {
		std::vector<vr::directive> found;
		for (const vr::directive& directive : tree_.block().directives(routeName))
			if (const auto route = routeOf(directive); route && (route->from.node == node || route->to.node == node))
				found.push_back(directive);
		return found;
	}

	std::optional<vr::directive> route(const Route& wanted) const {
		for (const vr::directive& directive : tree_.block().directives(routeName))
			if (routeOf(directive) == wanted) return directive;
		return std::nullopt;
	}

	/// SharedDefinition when the statement makes more than one rendered directive.
	std::optional<control::FileRefusal> shared(const vw::statement& statement) const {
		if (statement.copies().size() <= 1) return std::nullopt;
		return control::SharedDefinition{placeOf(text_, statement.place())};
	}

	/// Appends statements after the last top-level statement.
	void append(const std::string& statements) const { appended(statements); }
	/// Appends statements after the last top-level statement and returns them (bad_text_error: they do not parse).
	vl::sequence<vw::statement> appended(const std::string& statements) const {
		return graph_.root().block().add_statements(vl::text(statements));
	}

	std::string text() const { return graph_.root().text(); }
	const std::string& original() const { return text_; }

private:
	static std::optional<std::string> nameOf(const vr::directive& node) {
		const auto values = node.values();
		if (values.size() != 2) return std::nullopt;
		try {
			return values.at(1).string();
		} catch (const vl::diagnostic_error&) {
			return std::nullopt;
		}
	}

	static std::optional<Route> routeOf(const vr::directive& directive) {
		const auto values = directive.values();
		if (values.size() != 2) return std::nullopt;
		const auto end = [](const vw::expanded_value& value) -> std::optional<PortRef> {
			try {
				return splitEnd(value.string());
			} catch (const vl::diagnostic_error&) {
				return std::nullopt;
			}
		};
		const auto from = end(values.at(0));
		const auto to = end(values.at(1));
		if (!from || !to) return std::nullopt;
		return Route{*from, *to};
	}

	std::string text_;
	vw::document_graph graph_;
	vr::rendered tree_;
};

/// Removes statements last first, so a removal never moves one still to come.
void removeAll(std::vector<vw::statement> statements) {
	std::sort(statements.begin(), statements.end(), [](const vw::statement& a, const vw::statement& b) {
		return a.place().span().start().offset() > b.place().span().start().offset();
	});
	for (const auto& statement : statements) statement.remove();
}

/// Rewrites a node written without a block with one holding `settings`: the block goes after its last
/// value, in place of the `;`, and everything else the statement owns (comments) is kept.
void addBlock(const vw::written_directive& node, const std::string& text, const std::string& settings) {
	const auto span = node.place().span();
	const auto start = static_cast<std::size_t>(span.start().offset());
	const auto end = static_cast<std::size_t>(span.end().offset());
	const auto values = node.values();
	std::size_t at = static_cast<std::size_t>(values.at(values.size() - 1).place().span().end().offset());
	while (at < end && text[at] != ';') { // whitespace and comments up to the statement's ;
		if (text[at] == '#') at = std::min(end, text.find('\n', at));
		else ++at;
	}
	if (at >= end) throw std::logic_error("graph file model: a node without a block has no ;");
	const std::string rewritten =
		text.substr(start, at - start) + " { " + settings + " }" + text.substr(at + 1, end - at - 1);
	node.replace_with_text(vl::text(rewritten));
}

/// Where a node's statement starts and ends in `text`, where its last value ends, and where its block's `{` is.
struct NodeText {
	std::size_t start;
	std::size_t end;
	std::size_t afterValues;
	std::size_t open;
};

NodeText nodeText(const vw::written_directive& node, const std::string& text) {
	const auto span = node.place().span();
	const auto start = static_cast<std::size_t>(span.start().offset());
	const auto end = static_cast<std::size_t>(span.end().offset());
	const auto values = node.values();
	const auto afterValues = static_cast<std::size_t>(values.at(values.size() - 1).place().span().end().offset());
	std::size_t open = afterValues;
	while (open < end && text[open] != '{') { // whitespace and comments up to the block's {
		if (text[open] == '#') open = std::min(end, text.find('\n', open));
		else ++open;
	}
	if (open >= end) throw std::logic_error("graph file model: a node with a block has no {");
	return NodeText{start, end, afterValues, open};
}

/// Puts `statement` first in a node's block (docs/graph-file.md#disabled-true, as pinned by
/// graph_file_disabled_test.cpp). When the block's first statement starts on a line after the `{`, knobly's
/// insert_statements writes it on a line of its own, indented as that statement. When it starts on the `{`'s line (a
/// one-line block, or an empty one), knobly would break the line after the new statement and leave the old first
/// statement unindented, so it is written on that line instead, before the first statement (or before the `}`), the
/// rest of the statement kept as it was.
void insertFirst(const vw::written_directive& node, const vw::written_block& block, const std::string& text,
                 const std::string& statement) {
	const NodeText at = nodeText(node, text);
	std::size_t first = at.open + 1;
	if (block.size() > 0) {
		first = static_cast<std::size_t>(block.at(0).place().span().start().offset());
		if (text.find('\n', at.open) < first) {
			block.insert_statements(0, vl::text(statement));
			return;
		}
	} else {
		while (first < at.end && text[first] != '}') ++first; // an empty block holds no comment: dropBlock's rule
		if (text.find('\n', at.open) < first) {
			block.insert_statements(0, vl::text(statement));
			return;
		}
	}
	const std::string rewritten = text.substr(at.start, first - at.start) + (text[first - 1] == '{' ? " " : "") +
	                              statement + " " + text.substr(first, at.end - first);
	node.replace_with_text(vl::text(rewritten));
}

/// addBlock's inverse: rewrites a node whose block holds nothing, not even a comment, as one
/// with no block, the `{ }` replaced by `;`; everything else the statement owns (comments) is kept. False, and nothing
/// changed, when the block holds anything.
bool dropBlock(const vw::written_directive& node, const std::string& text) {
	const NodeText at = nodeText(node, text);
	const std::size_t start = at.start;
	const std::size_t end = at.end;
	const std::size_t afterValues = at.afterValues;
	const std::size_t open = at.open;
	std::size_t close = open + 1;
	while (close < end && std::string_view(" \t\r\n").find(text[close]) != std::string_view::npos) ++close;
	if (close >= end || text[close] != '}') return false; // a comment, or a statement
	std::size_t cut = open;
	while (cut > afterValues && (text[cut - 1] == ' ' || text[cut - 1] == '\t')) --cut;
	const std::string rewritten = text.substr(start, cut - start) + ";" + text.substr(close + 1, end - close - 1);
	node.replace_with_text(vl::text(rewritten));
	return true;
}

GraphFileRead onlyError(std::string_view code, std::string message) {
	GraphFileRead read;
	read.diagnostics.push_back(
		control::Diagnostic{control::Severity::error, std::string(code), std::move(message), control::TextPlace{1, 1}});
	return read;
}

const GraphSpec& wantedOf(const GraphFileRead& read) {
	if (!read.wanted) throw std::logic_error("graph file model: an edit needs a file without errors");
	return *read.wanted;
}

const NodeSpec* heldNode(const GraphSpec& wanted, const NodeName& name) {
	const auto found =
		std::find_if(wanted.nodes.begin(), wanted.nodes.end(), [&](const NodeSpec& n) { return n.name == name; });
	return found == wanted.nodes.end() ? nullptr : &*found;
}

std::unexpected<EditRefusal> refuse(CommandError error) { return std::unexpected(EditRefusal{std::move(error)}); }
std::unexpected<EditRefusal> refuse(control::FileRefusal refusal) {
	return std::unexpected(EditRefusal{std::move(refusal)});
}

/// An edit knobly cannot write: invalid-text with one error unwritableEditCode at 1:1, saying why.
std::unexpected<EditRefusal> unwritable(std::string_view what) {
	return refuse(control::FileRefusal{control::InvalidText{{control::Diagnostic{
		control::Severity::error, std::string(unwritableEditCode),
		std::format("the edit cannot be written in {}: {}", rootDocument, what), control::TextPlace{1, 1}}}}});
}

/// A title or label knobly cannot write (a control character other than newline, tab and carriage return): its refusal.
/// No other text is refused: a title or label is any text (docs/graph-file.md#titles-and-labels).
std::optional<std::unexpected<EditRefusal>> unwritableDisplay(const NodeDisplay& display) {
	if (display.title && !writable(*display.title))
		return unwritable("the title holds a control character ear.conf cannot hold");
	for (const auto& [port, text] : display.labels)
		if (!writable(port) || !writable(text))
			return unwritable("a label holds a control character ear.conf cannot hold");
	return std::nullopt;
}

/// Runs one edit. Every text an edit writes is checked first, so knobly's written layer throwing is a
/// backstop: an invalid-text refusal, never an exception escaping to the keeper's thread (which would
/// end ear). knobly_error: the text is not what the place takes; misuse_error: quote() was given
/// text that is not UTF-8. ear's own logic_errors are bugs and are not caught.
template <class Edit> EditOutcome guarded(Edit edit) {
	try {
		return edit();
	} catch (const vl::knobly_error& error) {
		return unwritable(error.what());
	} catch (const vl::misuse_error& error) {
		return unwritable(error.what());
	}
}

} // namespace

bool GraphFileRead::hasErrors() const noexcept {
	return std::any_of(diagnostics.begin(), diagnostics.end(),
	                   [](const control::Diagnostic& d) { return d.severity == control::Severity::error; });
}

struct GraphFileModel::Impl {
	const NodeCatalogue* catalogue;
	std::string text;
	std::optional<vw::document_graph> graph; // absent when ear.conf is missing or unreadable
	GraphFileRead read;
	std::shared_ptr<const ReachIndex> reach; // made at the first reachIndex()
};

GraphFileModel::GraphFileModel(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
GraphFileModel::GraphFileModel(GraphFileModel&& other) noexcept = default;
GraphFileModel& GraphFileModel::operator=(GraphFileModel&& other) noexcept = default;
GraphFileModel::~GraphFileModel() = default;

GraphFileModel GraphFileModel::fresh(const DiskText& disk) const { return load(disk, *impl_->catalogue); }

const std::string& GraphFileModel::text() const noexcept { return impl_->text; }

const GraphFileRead& GraphFileModel::read() const noexcept { return impl_->read; }

GraphFileModel GraphFileModel::load(const DiskText& disk, const NodeCatalogue& catalogue) {
	auto impl = std::make_unique<Impl>();
	impl->catalogue = &catalogue;
	if (!disk) {
		impl->read = onlyError(unreadableFileCode, std::format("{} cannot be read: {}", rootDocument, disk.error()));
		return GraphFileModel(std::move(impl));
	}
	if (!disk->has_value()) {
		impl->read = onlyError(missingFileCode, std::format("{} is not there", rootDocument));
		return GraphFileModel(std::move(impl));
	}
	if ((*disk)->size() > maxDocumentBytes) { // an edit's or a set's candidate: the disk refuses a larger file
		impl->read = onlyError(tooLargeCode, std::format("{} would be larger than {} bytes, the most ear reads",
		                                                 rootDocument, maxDocumentBytes));
		return GraphFileModel(std::move(impl));
	}
	impl->text = **disk;

	impl->graph = loadGraph(impl->text);
	const vr::rendered tree = vr::render(*impl->graph);
	const auto knobly = tree.diagnostics();

	GraphFileRead& read = impl->read;
	for (const auto& diagnostic : knobly) {
		if (isUnsupportedInclude(impl->text, diagnostic))
			read.diagnostics.push_back(
				control::Diagnostic{control::Severity::error, std::string(includeUnsupportedCode),
			                        std::string(includeMessage), placeOf(impl->text, diagnostic.place())});
		else read.diagnostics.push_back(plain(impl->text, diagnostic));
	}
	Reader reader(impl->text, catalogue);
	reader.readTop(tree);
	for (auto& diagnostic : reader.diagnostics()) read.diagnostics.push_back(std::move(diagnostic));
	read.format = reader.format(knobly);
	if (!read.hasErrors() && read.format) {
		read.wanted =
			GraphSpec{read.format->rate, read.format->maxBlock, std::move(reader.nodes), std::move(reader.routes)};
		read.placements = std::move(reader.placements);
		read.nodeTexts = std::move(reader.nodeTexts);
	}
	return GraphFileModel(std::move(impl));
}

namespace {

/// The candidate: the edited text loaded again; nothing when it is the text the edit started from.
EditOutcome finish(std::string after, const std::string& original, const NodeCatalogue& catalogue) {
	if (after == original) return std::optional<GraphFileModel>{};
	return std::optional<GraphFileModel>(GraphFileModel::load(DiskText{std::move(after)}, catalogue));
}

EditOutcome finish(const Editing& editing, const NodeCatalogue& catalogue) {
	return finish(editing.text(), editing.original(), catalogue);
}

/// The candidate of `removed`, a text a line was removed from: the node's block goes too when the removal left it with
/// nothing in it, on a fresh load of that text (addBlock's inverse).
EditOutcome withoutEmptyBlock(const NodeName& name, const std::string& removed, const std::string& original,
                              const NodeCatalogue& catalogue) {
	const Editing after(removed);
	const auto node = after.node(name);
	if (!node) throw std::logic_error("graph file model: an edited node is not in its render");
	const vw::written_directive statement = node->written();
	if (const auto block = statement.block(); block && block->size() == 0) dropBlock(statement, removed);
	return finish(after.text(), original, catalogue);
}

} // namespace

namespace {

/// FNV-1a, 64 bits: the defining lines compared between two versions.
std::uint64_t fnv1a(std::string_view text) {
	std::uint64_t hash = 0xcbf29ce484222325ULL;
	for (const char c : text) {
		hash ^= static_cast<unsigned char>(c);
		hash *= 0x100000001b3ULL;
	}
	return hash;
}

/// The text from the first token at or after `start` that is not a comment, a space or a line break, to `end`: a
/// statement's own lines without the comments it owns above it (docs/graph-file.md#reaches).
std::string_view ownLines(std::string_view text, const vl::sequence<vl::syntax::token>& tokens, std::int64_t start,
                          std::int64_t end) {
	for (const vl::syntax::token& token : tokens) {
		const auto at = token.span().start().offset();
		if (at < start) continue;
		if (at >= end) break;
		const auto kind = token.kind();
		if (kind == vl::token_kind::COMMENT || kind == vl::token_kind::SPACE || kind == vl::token_kind::NEWLINE)
			continue;
		const auto from = static_cast<std::size_t>(at);
		const auto to = std::min(static_cast<std::size_t>(end), text.size());
		return from <= to ? text.substr(from, to - from) : std::string_view{};
	}
	return {};
}

/// A node's `node` line: its statement's own text up to its block's `{` or its `;`, without the whitespace before it, so
/// a block written onto a node that had none (a title, a label or `disabled true;`) leaves its line as it was.
std::string_view nodeLine(std::string_view own) {
	const auto stop = own.find_first_of("{;");
	std::string_view line = stop == std::string_view::npos ? own : own.substr(0, stop);
	while (!line.empty() && std::string_view(" \t\r\n").find(line.back()) != std::string_view::npos)
		line.remove_suffix(1);
	return line;
}

/// How many members of `row`'s family are active: its count row's value as `settings` hold it, else its default.
std::uint32_t countOf(const NodeType& type, const SettingRow& row, const NodeSettings& settings,
                      const std::vector<std::uint64_t>& live) {
	for (const SettingRow* count : type.schema().settings) {
		if (count->key != row.indexedBy) continue;
		if (setting::isLive(*count))
			if (const auto member = type.liveIndexOf(count->key); member && *member < live.size())
				return static_cast<std::uint32_t>(live[*member]);
		if (const auto given = settings.find(count->key);
		    given != settings.end() && given->is_number_integer() && given->get<std::int64_t>() >= 0)
			return static_cast<std::uint32_t>(given->get<std::int64_t>());
		if (count->byDefault)
			if (const auto* whole = std::get_if<std::uint32_t>(&*count->byDefault)) return *whole;
		return 0;
	}
	return 0;
}

} // namespace

std::shared_ptr<const ReachIndex> GraphFileModel::reachIndex() const {
	if (impl_->reach || !impl_->read.wanted || !impl_->graph) return impl_->reach;
	const std::string& text = impl_->text;
	const Editing editing(text);
	const auto tokens = impl_->graph->root().syntax().tokens();
	std::vector<ReachEntry> entries;
	for (const NodeSpec& node : impl_->read.wanted->nodes) {
		const NodeType* type = impl_->catalogue->find(node.type);
		if (type == nullptr) continue;
		auto parsed = type->parse(node.name, node.settings);
		if (!parsed) continue;
		const std::vector<std::uint64_t> live = (*parsed)->liveValues();
		const auto directive = editing.node(node.name);
		if (!directive) continue;
		// Where each key the file gives is defined.
		struct Given {
			std::int64_t offset;
			control::TextPlace place;
			std::uint64_t lines;
		};
		std::map<std::string, Given> given;
		if (const auto block = directive->block())
			for (const vr::directive& setting : *block) {
				if (setting.values().size() != 1) continue;
				const auto value = setting.values().at(0);
				const vw::written_value defining = value.definition().value_or(value.written());
				const auto statement = defining.statement().place().span();
				given.emplace(
					setting.name(),
					Given{defining.place().span().start().offset(), placeOf(text, defining.place()),
				          fnv1a(ownLines(text, tokens, statement.start().offset(), statement.end().offset()))});
			}
		const auto own = directive->written().place().span();
		const std::uint64_t line = fnv1a(nodeLine(ownLines(text, tokens, own.start().offset(), own.end().offset())));
		const control::TextPlace nodePlace = placeOf(text, directive->written().place());
		for (const SettingRow* row : type->schema().settings) {
			const std::uint32_t members = row->maxMembers > 0 ? row->maxMembers : 1;
			const std::uint32_t count = row->maxMembers > 0 ? countOf(*type, *row, node.settings, live) : 1;
			for (std::uint32_t n = 1; n <= members; ++n) {
				const std::string key = row->maxMembers > 0 ? std::format("{}.{}", row->key, n) : std::string(row->key);
				ReachEntry entry{.at = {node.name, key}, .type = node.type};
				entry.row.change = row->change;
				entry.row.ramped = setting::isLive(*row) && row->rampMs > 0;
				if (const auto* decimal = std::get_if<DecimalRule>(&row->rule)) {
					entry.row.decimal = true;
					entry.row.unit = decimal->unit;
					entry.row.low = decimal->low;
					entry.row.high = decimal->high;
					entry.row.decimals = decimal->hints.decimals;
				}
				entry.row.member = type->liveIndexOf(key);
				entry.row.active = n <= count;
				if (entry.row.member && *entry.row.member < live.size())
					entry.value = type->liveValueAsSetting(key, live[*entry.row.member]);
				else if (const auto at = node.settings.find(key); at != node.settings.end()) entry.value = *at;
				if (const auto found = given.find(key); found != given.end()) {
					entry.definition = found->second.offset;
					entry.place = found->second.place;
					entry.definingLines = found->second.lines;
				} else {
					entry.place = nodePlace;
					entry.definingLines = line;
				}
				entries.push_back(std::move(entry));
			}
		}
	}
	impl_->reach = std::make_shared<const ReachIndex>(std::move(entries));
	return impl_->reach;
}

EditOutcome GraphFileModel::updateNode(const NodeName& name, const NodeSettings& settings) const {
	return guarded([&]() -> EditOutcome {
		const NodeSpec* held = heldNode(wantedOf(impl_->read), name);
		if (held == nullptr) return refuse(UnknownNode{name});
		if (!settings.is_object()) return refuse(InvalidSettings{name, "settings: must be an object"});
		if (auto framework = frameworkKeyIn(name, settings)) return refuse(std::move(*framework));
		if (held->settings == settings) return std::optional<GraphFileModel>{};
		const NodeType* type = impl_->catalogue->find(held->type);
		std::map<std::string, std::string> written; // every key's value as knobly text, checked before any edit
		for (const auto& [key, value] : settings.items()) {
			auto text = valueText(name, type, key, value);
			if (!text) return refuse(text.error());
			written.emplace(key, std::move(*text));
		}

		const Editing editing(impl_->text);
		const auto node = editing.node(name);
		if (!node) throw std::logic_error("graph file model: a wanted node is not in its render");
		std::vector<std::pair<vw::written_value, std::string>> changes;
		std::vector<vw::statement> removals;
		std::set<std::string> present;
		if (const auto block = node->block())
			for (const vr::directive& setting : *block) {
				const std::string key = setting.name();
				if (frameworkKey(key)) continue; // never a setting: an update keeps its disabled, title and label lines
				present.insert(key);
				if (!settings.contains(key)) {
					if (auto shared = editing.shared(setting.written())) return refuse(std::move(*shared));
					removals.push_back(setting.written());
				} else if (settings.at(key) != held->settings.at(key)) {
					const auto value = setting.values().at(0);
					changes.emplace_back(value.definition().value_or(value.written()), written.at(key));
				}
			}
		std::vector<std::string> added; // `<key> <value>;`, in JSON order
		for (const auto& [key, text] : written)
			if (!present.contains(key)) added.push_back(std::format("{} {};", key, text));
		const vw::written_directive statement = node->written();
		if (!added.empty())
			if (auto shared = editing.shared(statement)) return refuse(std::move(*shared));

		const auto joined = [&](std::string_view between) {
			std::string all;
			for (const auto& one : added) all += (all.empty() ? "" : std::string(between)) + one;
			return all;
		};
		for (const auto& [value, text] : changes) value.set(vl::text(text));
		if (!added.empty()) {
			if (const auto block = statement.block()) block->add_statements(vl::text(joined("\n"))); // a line each
			else addBlock(statement, editing.original(), joined(" "));
		}
		removeAll(std::move(removals));
		return finish(editing, *impl_->catalogue);
	});
}

EditOutcome GraphFileModel::addNode(const NodeSpec& node) const {
	return guarded([&]() -> EditOutcome {
		const NodeSpec* held = heldNode(wantedOf(impl_->read), node.name);
		if (held != nullptr && *held == node) return std::optional<GraphFileModel>{};
		// No type or valid name holds a control character (InvalidName: 1-64 of [A-Za-z0-9_-]).
		if (!writable(node.type)) return refuse(UnknownNodeType{node.type});
		if (!writable(node.name)) return refuse(InvalidName{node.name});
		if (!node.settings.is_object()) return refuse(InvalidSettings{node.name, "settings: must be an object"});
		if (auto framework = frameworkKeyIn(node.name, node.settings)) return refuse(std::move(*framework));
		auto settings = settingsText(node.name, impl_->catalogue->find(node.type), node.settings);
		if (!settings) return refuse(settings.error());
		if (auto refusal = unwritableDisplay(node.display)) return *refusal;
		// The title and the state read before the settings, the labels after them.
		std::vector<std::string> lines;
		if (node.display.title) lines.push_back(frameworkLine(titleKey, titleValues(*node.display.title)));
		if (node.disabled) lines.push_back(frameworkLine(disabledKey, "true"));
		if (!settings->empty()) lines.push_back(*settings);
		for (const auto& [port, text] : node.display.labels)
			lines.push_back(frameworkLine(labelKey, labelValues(port, text)));
		std::string block;
		for (const std::string& line : lines) block += (block.empty() ? "" : " ") + line;
		const Editing editing(impl_->text);
		const std::string head = std::format("node {} {}", wordText(node.type), wordText(node.name));
		editing.append(block.empty() ? head + ";" : std::format("{} {{ {} }}", head, block));
		return finish(editing, *impl_->catalogue);
	});
}

EditOutcome GraphFileModel::removeNode(const NodeName& name) const {
	return guarded([&]() -> EditOutcome {
		if (heldNode(wantedOf(impl_->read), name) == nullptr) return refuse(UnknownNode{name});
		const Editing editing(impl_->text);
		const auto node = editing.node(name);
		if (!node) throw std::logic_error("graph file model: a wanted node is not in its render");
		std::vector<vw::statement> removals{node->written()};
		for (const vr::directive& route : editing.routesOf(name))
			if (std::find(removals.begin(), removals.end(), route.written()) == removals.end())
				removals.push_back(route.written());
		for (const auto& statement : removals)
			if (auto shared = editing.shared(statement)) return refuse(std::move(*shared));
		removeAll(std::move(removals));
		return finish(editing, *impl_->catalogue);
	});
}

EditOutcome GraphFileModel::disableNode(const NodeName& name) const {
	return guarded([&]() -> EditOutcome {
		const NodeSpec* held = heldNode(wantedOf(impl_->read), name);
		if (held == nullptr) return refuse(UnknownNode{name});
		if (held->disabled) return std::optional<GraphFileModel>{};
		const Editing editing(impl_->text);
		const auto node = editing.node(name);
		if (!node) throw std::logic_error("graph file model: a wanted node is not in its render");
		if (const auto own = Editing::disabledOf(*node)) {
			// Only this node's line: its value becomes true, wherever it came from; a variable it named is left.
			const vw::written_directive line = own->written();
			if (auto shared = editing.shared(line)) return refuse(std::move(*shared));
			line.set(vl::text("true"));
		} else {
			const vw::written_directive statement = node->written();
			if (auto shared = editing.shared(statement)) return refuse(std::move(*shared));
			if (const auto block = statement.block())
				insertFirst(statement, *block, editing.original(), "disabled true;");
			else addBlock(statement, editing.original(), "disabled true;");
		}
		return finish(editing, *impl_->catalogue);
	});
}

EditOutcome GraphFileModel::enableNode(const NodeName& name) const {
	return guarded([&]() -> EditOutcome {
		const NodeSpec* held = heldNode(wantedOf(impl_->read), name);
		if (held == nullptr) return refuse(UnknownNode{name});
		if (!held->disabled) return std::optional<GraphFileModel>{};
		std::string removed;
		{
			const Editing editing(impl_->text);
			const auto node = editing.node(name);
			if (!node) throw std::logic_error("graph file model: a wanted node is not in its render");
			const auto own = Editing::disabledOf(*node);
			if (!own) throw std::logic_error("graph file model: a disabled node has no disabled line in its render");
			if (auto shared = editing.shared(own->written())) return refuse(std::move(*shared));
			own->written().remove();
			removed = editing.text();
		}
		return withoutEmptyBlock(name, removed, impl_->text, *impl_->catalogue);
	});
}

EditOutcome GraphFileModel::setTitle(const NodeName& name, const std::optional<std::string>& title) const {
	return guarded([&]() -> EditOutcome {
		const NodeSpec* held = heldNode(wantedOf(impl_->read), name);
		if (held == nullptr) return refuse(UnknownNode{name});
		if (held->display.title == title) return std::optional<GraphFileModel>{};
		NodeDisplay wanted;
		wanted.title = title;
		if (auto refusal = unwritableDisplay(wanted)) return *refusal;
		return setDisplayLine(name, titleKey, std::nullopt,
		                      title ? std::optional<std::string>(titleValues(*title)) : std::nullopt, true);
	});
}

EditOutcome GraphFileModel::setLabel(const NodeName& name, const PortName& port,
                                     const std::optional<std::string>& label) const {
	return guarded([&]() -> EditOutcome {
		const NodeSpec* held = heldNode(wantedOf(impl_->read), name);
		if (held == nullptr) return refuse(UnknownNode{name});
		const auto kept = held->display.labels.find(port);
		if ((kept == held->display.labels.end() ? std::nullopt : std::optional<std::string>(kept->second)) == label)
			return std::optional<GraphFileModel>{};
		if (label) {
			// A new label names a port the node has now; one it kept for a port gone may still be cleared.
			const auto ports = portsOf(name);
			const auto has = [&](const std::vector<PortName>& names) { return std::ranges::contains(names, port); };
			if (!ports || (!has(ports->inputs()) && !has(ports->outputs()))) return refuse(UnknownPort{{name, port}});
			NodeDisplay wanted;
			wanted.labels.emplace(port, *label);
			if (auto refusal = unwritableDisplay(wanted)) return *refusal;
		}
		return setDisplayLine(name, labelKey, port,
		                      label ? std::optional<std::string>(labelValues(port, *label)) : std::nullopt, false);
	});
}

EditOutcome GraphFileModel::setDisplayLine(const NodeName& name, std::string_view key,
                                           const std::optional<PortName>& port,
                                           const std::optional<std::string>& values, bool first) const {
	std::string removed;
	{
		const Editing editing(impl_->text);
		const auto node = editing.node(name);
		if (!node) throw std::logic_error("graph file model: a wanted node is not in its render");
		if (const auto own = Editing::lineOf(*node, key, port)) {
			// Only this node's line: its values become the text's, wherever they came from; a variable it named is left.
			const vw::written_directive written = own->written();
			if (auto shared = editing.shared(written)) return refuse(std::move(*shared));
			if (values) {
				written.set(vl::text(*values));
				return finish(editing, *impl_->catalogue);
			}
			written.remove();
			removed = editing.text();
		} else {
			if (!values) throw std::logic_error("graph file model: a display line to clear is not in its render");
			const vw::written_directive statement = node->written();
			if (auto shared = editing.shared(statement)) return refuse(std::move(*shared));
			const std::string line = frameworkLine(key, *values);
			if (const auto block = statement.block()) {
				if (first) insertFirst(statement, *block, editing.original(), line);
				else block->add_statements(vl::text(line));
			} else addBlock(statement, editing.original(), line);
			return finish(editing, *impl_->catalogue);
		}
	}
	return withoutEmptyBlock(name, removed, impl_->text, *impl_->catalogue);
}

EditOutcome GraphFileModel::addRoute(const Route& route) const {
	return guarded([&]() -> EditOutcome {
		const GraphSpec& wanted = wantedOf(impl_->read);
		const auto& routes = wanted.routes;
		if (std::find(routes.begin(), routes.end(), route) != routes.end()) return std::optional<GraphFileModel>{};
		// A node in the graph has a valid name and no type declares a port with a control character, so
		// an end knobly cannot write names nothing in the graph: refused as the plan would refuse it.
		for (const PortRef& end : {route.from, route.to}) {
			if (writable(end.node) && writable(end.port)) continue;
			if (heldNode(wanted, end.node) == nullptr) return refuse(UnknownNode{end.node});
			return refuse(UnknownPort{end});
		}
		const Editing editing(impl_->text);
		editing.append(std::format("route {} {};", endText(route.from), endText(route.to)));
		return finish(editing, *impl_->catalogue);
	});
}

EditOutcome GraphFileModel::removeRoutes(const std::vector<Route>& routes) const {
	return guarded([&]() -> EditOutcome {
		const auto& wanted = wantedOf(impl_->read).routes;
		const Editing editing(impl_->text);
		std::vector<vw::statement> removals;
		for (const Route& route : routes) {
			if (std::find(wanted.begin(), wanted.end(), route) == wanted.end()) return refuse(UnknownRoute{route});
			const auto found = editing.route(route);
			if (!found) throw std::logic_error("graph file model: a wanted route is not in its render");
			if (std::find(removals.begin(), removals.end(), found->written()) == removals.end())
				removals.push_back(found->written());
		}
		for (const auto& statement : removals)
			if (auto shared = editing.shared(statement)) return refuse(std::move(*shared));
		removeAll(std::move(removals));
		return finish(editing, *impl_->catalogue);
	});
}

std::optional<Ports> GraphFileModel::portsOf(const NodeName& name) const {
	if (!impl_->read.wanted) return std::nullopt;
	const NodeSpec* held = heldNode(*impl_->read.wanted, name);
	if (held == nullptr) return std::nullopt;
	const NodeType* type = impl_->catalogue->find(held->type);
	if (type == nullptr) return std::nullopt;
	auto config = type->parse(held->name, held->settings);
	if (!config) return std::nullopt;
	return (*config)->ports().publicOnly();
}

EditOutcome GraphFileModel::removeRoute(const Route& route) const {
	return guarded([&]() -> EditOutcome {
		const auto& routes = wantedOf(impl_->read).routes;
		if (std::find(routes.begin(), routes.end(), route) == routes.end()) return refuse(UnknownRoute{route});
		const Editing editing(impl_->text);
		const auto found = editing.route(route);
		if (!found) throw std::logic_error("graph file model: a wanted route is not in its render");
		if (auto shared = editing.shared(found->written())) return refuse(std::move(*shared));
		found->written().remove();
		return finish(editing, *impl_->catalogue);
	});
}

namespace {

/// node.setText's text in its candidate (docs/control-port.md#a-nodes-own-text): where it went, and how a place in the
/// candidate maps into the text as the client sent it.
class BoxMap {
public:
	BoxMap(std::string_view sent, std::size_t lead, std::size_t length, const std::string& file, std::size_t from,
	       std::size_t to, const std::string& candidate)
		: start_(placeAt(candidate, from)), end_(placeAt(candidate, from + length)), fileEnd_(placeAt(file, to)) {
		const std::string_view dropped = sent.substr(0, lead);
		leadLines_ = static_cast<std::uint32_t>(std::count(dropped.begin(), dropped.end(), '\n'));
		const auto lastBreak = dropped.rfind('\n');
		leadColumn_ = static_cast<std::uint32_t>(lastBreak == std::string_view::npos ? lead : lead - lastBreak - 1);
	}

	/// A place inside the text, in the text as sent.
	control::TextPlace inText(control::TextPlace place) const {
		return control::TextPlace{place.line - start_.line + 1 + leadLines_,
		                          place.line == start_.line ? place.column - start_.column + 1 + leadColumn_
		                                                    : place.column};
	}
	control::TextPlace textStart() const { return inText(start_); }
	control::TextPlace textEnd() const { return inText(end_); }

	/// A candidate's diagnostic placed in the text; one outside it at the text's start or end, saying where it is in
	/// the file as it stands (after the text, lines move by what the text changed).
	control::Diagnostic map(control::Diagnostic diagnostic) const {
		const auto before = [](control::TextPlace a, control::TextPlace b) {
			return std::pair{a.line, a.column} < std::pair{b.line, b.column};
		};
		const auto elsewhere = [&](control::TextPlace inFile, control::TextPlace shown) {
			diagnostic.message =
				std::format("{} {}:{}: {}", rootDocument, inFile.line, inFile.column, diagnostic.message);
			diagnostic.place = shown;
		};
		const control::TextPlace at = diagnostic.place;
		if (before(at, start_)) elsewhere(at, textStart());
		else if (!before(at, end_))
			elsewhere(control::TextPlace{at.line - end_.line + fileEnd_.line,
			                             at.line == end_.line ? at.column - end_.column + fileEnd_.column : at.column},
			          inText(end_));
		else diagnostic.place = inText(at);
		return diagnostic;
	}

private:
	control::TextPlace start_;
	control::TextPlace end_;
	control::TextPlace fileEnd_;
	std::uint32_t leadLines_ = 0;
	std::uint32_t leadColumn_ = 0;
};

constexpr std::string_view textWhitespace = " \t\r\n";
constexpr std::string_view notOneNodeMessage =
	"the text must be one node statement: node <type> <name> { <setting> <value>; ... }";

constexpr std::string_view overrunMessage =
	"the text's statement runs on past its end into ear.conf: close every { with } so the text is one whole node "
	"statement";

std::unexpected<EditRefusal> invalidText(std::vector<control::Diagnostic> diagnostics) {
	return refuse(control::FileRefusal{control::InvalidText{std::move(diagnostics)}});
}

/// The file's own line ending (docs/control-port.md#a-nodes-own-text): the one ending the statement's first line, else
/// the file's first line's; "\n" for a file of one line.
std::string_view lineEndingOf(std::string_view file, std::size_t from) {
	auto end = file.find('\n', from);
	if (end == std::string_view::npos) end = file.find('\n');
	return end != std::string_view::npos && end > 0 && file[end - 1] == '\r' ? "\r\n" : "\n";
}

/// `text` with every line ending written as `ending`: a browser's textarea gives "\n" whatever the file holds.
std::string withLineEnding(std::string_view text, std::string_view ending) {
	std::string out;
	out.reserve(text.size());
	for (std::size_t at = 0; at < text.size(); ++at) {
		if (text[at] == '\r' && at + 1 < text.size() && text[at + 1] == '\n') continue; // its \n writes the ending
		if (text[at] == '\n') out += ending;
		else out += text[at];
	}
	return out;
}

} // namespace

EditOutcome GraphFileModel::setNodeText(const NodeName& name, const std::string& text) const {
	return guarded([&]() -> EditOutcome {
		if (heldNode(wantedOf(impl_->read), name) == nullptr) return refuse(UnknownNode{name});
		std::size_t from = 0;
		std::size_t to = 0;
		{
			const Editing editing(impl_->text);
			const auto node = editing.node(name);
			if (!node) throw std::logic_error("graph file model: a wanted node is not in its render");
			const vw::written_directive statement = node->written();
			if (!ownStatement(statement))
				return refuse(control::SharedDefinition{placeOf(impl_->text, statement.place())});
			const auto span = statement.place().span();
			from = static_cast<std::size_t>(span.start().offset());
			to = static_cast<std::size_t>(span.end().offset());
		}
		const std::size_t lead = std::min(text.size(), text.find_first_not_of(textWhitespace));
		const std::size_t last = text.find_last_not_of(textWhitespace);
		if (last == std::string::npos)
			return invalidText({control::Diagnostic{control::Severity::error, std::string(notOneNodeCode),
			                                        std::string(notOneNodeMessage), control::TextPlace{1, 1}}});
		// Written with the file's own line ending, so a CRLF file stays CRLF and an unchanged text changes nothing.
		const std::string trimmed =
			withLineEnding(std::string_view(text).substr(lead, last + 1 - lead), lineEndingOf(impl_->text, from));
		std::string after = impl_->text.substr(0, from) + trimmed + impl_->text.substr(to);
		if (after == impl_->text) return std::optional<GraphFileModel>{};
		GraphFileModel candidate = load(DiskText{after}, *impl_->catalogue);
		const BoxMap box(text, lead, trimmed.size(), impl_->text, from, to, after);
		// The statement the text starts must end where the text ends: one that runs on (a { left open) would take what
		// follows it in the file, whatever a node type's settings would accept of it.
		if (candidate.impl_->graph)
			for (const vw::statement& statement : candidate.impl_->graph->root().block()) {
				const auto span = statement.place().span();
				const auto at = static_cast<std::size_t>(span.start().offset());
				if (at < from || at >= from + trimmed.size()) continue;
				if (static_cast<std::size_t>(span.end().offset()) > from + trimmed.size())
					return invalidText({control::Diagnostic{control::Severity::error, std::string(notOneNodeCode),
					                                        std::string(overrunMessage), box.textEnd()}});
				break;
			}
		const GraphFileRead& read = candidate.read();
		if (read.hasErrors()) {
			std::vector<control::Diagnostic> mapped;
			for (const auto& diagnostic : read.diagnostics) mapped.push_back(box.map(diagnostic));
			return invalidText(std::move(mapped));
		}
		if (!candidate.impl_->graph) throw std::logic_error("graph file model: a candidate that reads has no graph");
		const vw::document_graph& graph = *candidate.impl_->graph;
		// Where the text went, the candidate holds exactly one top-level statement: a node of the same name.
		std::vector<vw::statement> inside;
		for (const vw::statement& statement : graph.root().block()) {
			const auto at = static_cast<std::size_t>(statement.place().span().start().offset());
			if (at >= from && at < from + trimmed.size()) inside.push_back(statement);
		}
		const auto written = inside.size() == 1 ? inside.front().as<vw::written_directive>() : std::nullopt;
		if (!written || written->name() != nodeName)
			return invalidText({control::Diagnostic{control::Severity::error, std::string(notOneNodeCode),
			                                        std::string(notOneNodeMessage), box.textStart()}});
		const vr::rendered tree = vr::render(graph);
		for (const vr::directive& directive : tree.block().directives(nodeName)) {
			if (!(directive.written() == *written)) continue;
			const std::string given = directive.values().at(1).string(); // it read, so it has a type and a name
			if (given == name) break;
			// Routes name the node: a rename of its statement alone would leave them naming a node that is gone.
			return invalidText({control::Diagnostic{
				control::Severity::error, std::string(nodeRenamedCode),
				std::format("this text edits node {}: rename it in {}, where its routes are renamed with it", name,
			                rootDocument),
				box.inText(placeOf(after, written->values().at(1).place()))}});
		}
		return std::optional<GraphFileModel>(std::move(candidate));
	});
}

EditOutcome GraphFileModel::addNodeText(const std::string& text) const {
	return guarded([&]() -> EditOutcome {
		wantedOf(impl_->read); // a file with errors takes no edit
		const std::size_t lead = std::min(text.size(), text.find_first_not_of(textWhitespace));
		const std::size_t last = text.find_last_not_of(textWhitespace);
		if (last == std::string::npos)
			return invalidText({control::Diagnostic{control::Severity::error, std::string(notOneNodeCode),
			                                        std::string(notOneNodeMessage), control::TextPlace{1, 1}}});
		// knobly's append writes the file's own line ending (a CRLF file stays CRLF), as it does for node.add.
		const std::string trimmed = text.substr(lead, last + 1 - lead);
		const Editing editing(impl_->text);
		std::vector<vw::statement> added;
		try {
			// knobly parses the text alone, so it can never run into the rest of the file.
			for (const vw::statement& statement : editing.appended(trimmed)) added.push_back(statement);
		} catch (const vl::bad_text_error& error) {
			const BoxMap alone(text, lead, trimmed.size(), trimmed, 0, 0, trimmed); // places in the text alone
			std::vector<control::Diagnostic> found;
			for (const vl::diagnostic& diagnostic : error.diagnostics()) {
				const auto start = diagnostic.span().start();
				found.push_back(control::Diagnostic{
					control::Severity::error, vl::to_string(diagnostic.code()), diagnostic.message(),
					alone.inText(placeIn(trimmed, static_cast<std::uint32_t>(start.line()),
				                         static_cast<std::uint32_t>(start.column())))});
			}
			return invalidText(std::move(found));
		}
		const std::string after = editing.text();
		const auto from =
			added.empty() ? after.size() : static_cast<std::size_t>(added.front().place().span().start().offset());
		const auto end =
			added.empty() ? after.size() : static_cast<std::size_t>(added.back().place().span().end().offset());
		// What follows the text in the candidate is the end of the file as it was.
		const std::size_t rest = after.size() - std::min(after.size(), end);
		const std::size_t to = impl_->text.size() - std::min(impl_->text.size(), rest);
		const BoxMap box(text, lead, end - from, impl_->text, from, to, after);
		const auto written = added.size() == 1 ? added.front().as<vw::written_directive>() : std::nullopt;
		if (!written || written->name() != nodeName)
			return invalidText({control::Diagnostic{control::Severity::error, std::string(notOneNodeCode),
			                                        std::string(notOneNodeMessage), box.textStart()}});
		GraphFileModel candidate = load(DiskText{after}, *impl_->catalogue);
		const GraphFileRead& read = candidate.read();
		if (read.hasErrors()) {
			std::vector<control::Diagnostic> mapped;
			for (const auto& diagnostic : read.diagnostics) mapped.push_back(box.map(diagnostic));
			return invalidText(std::move(mapped));
		}
		return std::optional<GraphFileModel>(std::move(candidate));
	});
}

} // namespace ear::config
