// The one home of node and route JSON (docs/control-port.md, graph_json.hpp): the
// control port's commands (commands.cpp) decode with it. Every error names its JSON pointer.
#include "ear/control/graph_json.hpp"

#include <format>
#include <utility>

namespace ear::control {
namespace {

using nlohmann::json;

std::unexpected<JsonError> fail(const JsonPointer& at, std::string_view problem) {
	const std::string where = at.empty() ? std::string("the document") : at.to_string();
	return std::unexpected(JsonError{std::format("{}: {}", where, problem), at.to_string()});
}

std::expected<PortRef, JsonError> decodePortRef(const json& route, const JsonPointer& at, const std::string& key) {
	auto value = requireMember(route, at, key);
	if (!value) return std::unexpected(value.error());
	const JsonPointer here = at / key;
	if (auto checked = requireObject(**value, here, {"node", "port"}); !checked)
		return std::unexpected(checked.error());
	auto node = requireName(**value, here, "node");
	if (!node) return std::unexpected(node.error());
	auto port = requireName(**value, here, "port");
	if (!port) return std::unexpected(port.error());
	return PortRef{std::move(*node), std::move(*port)};
}

} // namespace

std::expected<void, JsonError> requireObject(const json& value, const JsonPointer& at,
                                             std::initializer_list<std::string_view> keys) {
	if (!value.is_object()) return fail(at, "must be an object");
	for (const auto& [key, member] : value.items()) {
		bool known = false;
		for (const std::string_view allowed : keys) known = known || key == allowed;
		if (!known) return fail(at / key, "unknown key");
	}
	return {};
}

std::expected<const json*, JsonError> requireMember(const json& object, const JsonPointer& at, const std::string& key) {
	const auto found = object.find(key);
	if (found == object.end()) return fail(at / key, "missing");
	return &*found;
}

std::expected<std::string, JsonError> requireName(const json& object, const JsonPointer& at, const std::string& key) {
	auto value = requireMember(object, at, key);
	if (!value) return std::unexpected(value.error());
	if (!(*value)->is_string() || (*value)->get_ref<const std::string&>().empty())
		return fail(at / key, "must be a non-empty string");
	return (*value)->get<std::string>();
}

std::expected<NodeSpec, JsonError> decodeNodeSpec(const json& value, const JsonPointer& at) {
	if (auto checked = requireObject(value, at, {"name", "type", "settings", "disabled", "title", "labels"}); !checked)
		return std::unexpected(checked.error());
	auto name = requireName(value, at, "name");
	if (!name) return std::unexpected(name.error());
	auto type = requireName(value, at, "type");
	if (!type) return std::unexpected(type.error());
	const auto settings = value.find("settings");
	bool disabled = false;
	if (const auto flag = value.find("disabled"); flag != value.end()) {
		if (!flag->is_boolean()) return fail(at / "disabled", "must be a boolean");
		disabled = flag->get<bool>();
	}
	auto display = decodeDisplay(value, at);
	if (!display) return std::unexpected(display.error());
	return NodeSpec{std::move(*name), std::move(*type), settings == value.end() ? json::object() : *settings, disabled,
	                std::move(*display)};
}

std::expected<NodeDisplay, JsonError> decodeDisplay(const json& value, const JsonPointer& at) {
	NodeDisplay display;
	if (const auto title = value.find("title"); title != value.end()) {
		if (!title->is_string()) return fail(at / "title", "must be a string");
		display.title = title->get<std::string>();
	}
	if (const auto labels = value.find("labels"); labels != value.end()) {
		if (!labels->is_object()) return fail(at / "labels", "must be an object");
		for (const auto& [port, label] : labels->items()) {
			if (port.empty()) return fail(at / "labels" / port, "must name a port");
			if (!label.is_string()) return fail(at / "labels" / port, "must be a string");
			display.labels.emplace(port, label.get<std::string>());
		}
	}
	return display;
}

void addDisplay(json& into, const NodeDisplay& display) {
	if (display.title) into["title"] = *display.title;
	if (!display.labels.empty()) {
		json labels = json::object();
		for (const auto& [port, label] : display.labels) labels[port] = label;
		into["labels"] = std::move(labels);
	}
}

std::expected<Route, JsonError> decodeRoute(const json& value, const JsonPointer& at) {
	if (auto checked = requireObject(value, at, {"from", "to"}); !checked) return std::unexpected(checked.error());
	auto from = decodePortRef(value, at, "from");
	if (!from) return std::unexpected(from.error());
	auto to = decodePortRef(value, at, "to");
	if (!to) return std::unexpected(to.error());
	return Route{std::move(*from), std::move(*to)};
}

json encodePortRef(const PortRef& port) { return {{"node", port.node}, {"port", port.port}}; }

json encodeRoute(const Route& route) { return {{"from", encodePortRef(route.from)}, {"to", encodePortRef(route.to)}}; }

json encodePortsMoved(const PortsMoved& ports) { return {{"added", ports.added}, {"removed", ports.removed}}; }

std::string utcMicros(std::chrono::system_clock::time_point at) {
	return std::format("{:%FT%T}Z", std::chrono::floor<std::chrono::microseconds>(at));
}

} // namespace ear::control
