#pragma once
#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>
#include "ear/core/sample_rate.hpp"
namespace ear {
using NodeName = std::string; // unique in the graph; also the engine node.name
using PortName = std::string; // a public port is declared in a bank of its node type: "record.left" (node_type.hpp)
using NodeSettings = nlohmann::json; // unchecked; only NodeType::parse reads it
enum class Direction { input, output };
struct PortRef {
	NodeName node;
	PortName port;
	friend auto operator<=>(const PortRef&, const PortRef&) = default;
};
/// One output port to one input port.
struct Route {
	PortRef from;
	PortRef to;
	friend auto operator<=>(const Route&, const Route&) = default;
};
/// The framework's keys in a node's block (docs/graph-file.md#disabled-true, docs/graph-file.md#titles-and-labels):
/// beside the settings, never in them. Their one home: the graph file's reader reads them, and no type may declare
/// them (settings_table.hpp's Row refuses each at compile time).
inline constexpr std::string_view disabledKey = "disabled";
inline constexpr std::string_view titleKey = "title";
inline constexpr std::string_view labelKey = "label";
/// What a person reads for a node and its ports (docs/graph-file.md#titles-and-labels): display data only, free text
/// with no rule (it may repeat, be empty or name a port the node lacks now). Nothing but the editor reads it: no type
/// sees it, and a change of it alone restarts or retunes nothing.
struct NodeDisplay {
	std::optional<std::string> title;       // `title <text>;`; none: the editor shows the node's name
	std::map<PortName, std::string> labels; // `label <port> <text>;`, by port id
	friend bool operator==(const NodeDisplay&, const NodeDisplay&) = default;
};
struct NodeSpec {
	NodeName name;
	std::string type;
	NodeSettings settings; // {} when absent
	/// The framework's reserved key, `disabled true;` in the node's block
	/// (docs/architecture.md#phases-states-and-what-is-wanted): beside the settings, never in them, so no type's parse,
	/// check or setting kinds sees it. False when absent.
	bool disabled = false;
	NodeDisplay display = {}; // `title` and `label` lines, beside the settings as `disabled` is
	friend bool operator==(const NodeSpec&, const NodeSpec&) = default;
};
struct GraphSpec {
	SampleRate graphFrequency; // read at boot
	std::uint32_t blockSize;   // samples per cycle, > 0, read at boot
	std::vector<NodeSpec> nodes;
	std::vector<Route> routes;
};
} // namespace ear
