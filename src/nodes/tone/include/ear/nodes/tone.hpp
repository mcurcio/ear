#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "tone": outputs out.1..out.N, the same sine on each; settings {freqHz?, levelDb?, channels?}, `freqHz` and `levelDb`
/// live, `channels` a reshape in place; status `clamped` (docs/node-types.md#tone).
std::unique_ptr<const NodeType> makeToneNodeType();
} // namespace ear::nodes
