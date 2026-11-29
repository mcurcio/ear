#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "limiter": inputs in.1..in.N, outputs out.1..out.N; settings {channels?, ceilingDb?, releaseMs?, lookaheadMs?,
/// link?}, the ceiling, release and link live, `lookaheadMs` a change in place that declares the new latency,
/// `channels` a reshape in place; its meter `reduction` (docs/node-types.md#limiter).
std::unique_ptr<const NodeType> makeLimiterNodeType();
} // namespace ear::nodes
