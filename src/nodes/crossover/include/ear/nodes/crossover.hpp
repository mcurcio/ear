#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "crossover": inputs in.1..in.N, outputs low.1..low.N and high.1..high.N; settings {channels?, freqHz?, slope?},
/// `freqHz` and `slope` live, `channels` a reshape in place; status `clamped` (docs/node-types.md#crossover).
std::unique_ptr<const NodeType> makeCrossoverNodeType();
} // namespace ear::nodes
