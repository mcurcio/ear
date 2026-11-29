#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "delay": inputs in.1..in.N, outputs out.1..out.N; settings {channels?, ms.1..ms.N?}, each `ms.N` a change in place
/// that declares the new latency, `channels` a reshape in place (docs/node-types.md#delay).
std::unique_ptr<const NodeType> makeDelayNodeType();
} // namespace ear::nodes
