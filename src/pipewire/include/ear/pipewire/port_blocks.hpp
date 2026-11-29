#pragma once
#include <memory>
#include <span>
#include <vector>
#include "ear/core/levels.hpp"
#include "ear/core/node_host.hpp"
#include "ear/pipewire/engine.hpp"
namespace ear::pipewire {
/// One pw_filter per block, node.always-process=true, node.group = graphGroup, one DSP port per
/// name (public and inside). Meters the public ports every cycle; in the cycle whose clock
/// position crosses a window boundary (position / levelWindowFrames changes) it publishes into
/// the block's mailbox and rings `wake`. frames > maxBlock: outputs silenced, process() skipped.
/// First STREAMING -> ready(); ERROR -> lost(). Each cycle's GraphCycle is made here (both clocks
/// sampled once, docs/engine.md#graphcycle), and the node's counters counted after its work
/// (docs/engine.md#counters); the filter carries custom latency, told per bank pair by
/// carryLatency.
class FilterPortBlocks final : public PortBlockFactory, public LevelReader {
public:
	FilterPortBlocks(Engine& engine, LevelWake& wake); // both outlive it
	~FilterPortBlocks();
	std::unique_ptr<PortBlock> make(const NodeName& node, const Ports& ports, const AudioFormat& format,
	                                PortBlockEvents& events, std::span<const MeterDeclaration> meters) override;
	/// A block of no meters (the engine's own tests).
	std::unique_ptr<PortBlock> make(const NodeName& node, const Ports& ports, const AudioFormat& format,
	                                PortBlockEvents& events) {
		return make(node, ports, format, events, {});
	}
	std::vector<NodeLevels> latestLevels() override; // any thread
private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};
} // namespace ear::pipewire
