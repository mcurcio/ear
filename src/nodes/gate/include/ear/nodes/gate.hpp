#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "gate": inputs in.1..in.N (and key.1..key.N with `key`), outputs out.1..out.N; settings {channels?, thresholdDb?,
/// hysteresisDb?, rangeDb?, attackMs?, holdMs?, releaseMs?, link?, key?}, all live but `channels` and `key`, each a
/// reshape in place; its meters `reduction` and `open` (docs/node-types.md#gate).
std::unique_ptr<const NodeType> makeGateNodeType();
} // namespace ear::nodes
