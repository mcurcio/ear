#pragma once
#include <chrono>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include "ear/core/desired_graph.hpp"
#include "ear/core/node_host.hpp"
#include "ear/core/reconciler.hpp"
namespace ear {
/// Engine facts fixed at boot.
struct EngineView {
	AudioFormat format;     // rate = graphFrequency, maxBlock = blockSize
	bool realtime;          // the data thread got realtime priority
	std::string scheduling; // e.g. "SCHED_FIFO 88", "SCHED_OTHER"
};
/// A wanted node as a snapshot shows it (docs/control-port.md#node-health): its spec (`disabled`
/// among it), its public ports, its health, when its phase began, which the gateway fills in and the read
/// leaves empty, its counters (docs/engine.md#counters; zero before NodeHost knows it), its companion list
/// (docs/engine.md#companions-in-a-nodes-list; empty before it is configured), its status view (every field of its
/// type, at its initial value before NodeHost knows it) and its node diagnostics (docs/control-port.md#node-diagnostics),
/// each with when it was said, which the gateway fills in.
/// An open gesture moving one of a node's keys (docs/control-port.md#gestures): its id, the key, the hand's value.
struct NodeGesture {
	std::string gesture;
	std::string key;
	double value;
	friend bool operator==(const NodeGesture&, const NodeGesture&) = default;
};
struct NodeView {
	NodeSpec spec;
	Ports ports; // public only (inside lists empty)
	NodeHealth health;
	std::optional<std::chrono::system_clock::time_point> since{};
	NodeCounts counts{};
	std::vector<CompanionView> companions{};
	std::vector<FieldValue> status{};
	std::vector<NodeDiagnostic> diagnostics{};
	std::vector<std::chrono::system_clock::time_point> diagnosticsAt{}; // one per diagnostic, stamped by the gateway
	std::vector<NodeGesture> gestures{};                                // stamped by the gateway
	/// When the health's lastFailure was heard, on the wall clock: stamped by the gateway.
	std::optional<std::chrono::system_clock::time_point> lastFailureAt{};
	/// recovering: what was left of its wait when the gateway stamped the view.
	std::optional<std::chrono::milliseconds> retryLeft{};
};
/// Every field of these declarations at its initial value: a node's status before NodeHost knows it.
std::vector<FieldValue> initialStatus(std::span<const StatusDeclaration* const> fields);
/// A wanted node's health before NodeHost told any: added and wanted running, or disabled from the spec.
NodeHealth healthFromSpec(const NodeSpec& spec);
struct GraphView {
	EngineView engine;
	std::vector<std::string> types;  // sorted
	std::vector<NodeView> nodes;     // wanted nodes, name order
	std::vector<RouteStatus> routes; // wanted routes, Route order
	GraphCounts counts{};            // the graph's counters (docs/engine.md#counters), read with the rest
	/// The node types' schemas' hash (docs/control-port.md#type-schemas): fixed at boot, stamped by the control port on
	/// every Graph it sends; the read leaves it empty.
	std::string typeSchemaHash{};
};
class GraphReader {
public:
	virtual GraphView read() const = 0; // main thread
protected:
	~GraphReader() = default;
};
/// The join of the desired graph, the node framework and the reconciler. A wanted node's health
/// is NodeHost's last entry of its name, or healthFromSpec when NodeHost has none yet; its counters NodeHost's for the
/// name, or zero; its companions NodeHost::companionsOf's; the graph's counters `graphCounts`' (zero without one), all read in the one call.
class GraphStatus final : public GraphReader {
public:
	GraphStatus(EngineView engine, const NodeCatalogue& catalogue, const DesiredGraph& desired, const NodeHost& nodes,
	            const Reconciler& routes, const GraphCounterSource* graphCounts = nullptr); // all outlive it
	GraphView read() const override;

private:
	EngineView engine_;
	const NodeCatalogue& catalogue_;
	const DesiredGraph& desired_;
	const NodeHost& nodes_;
	const Reconciler& routes_;
	const GraphCounterSource* graphCounts_;
};
} // namespace ear
