#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "eq": inputs in.1..in.N, outputs out.1..out.N; settings {channels?, bands?, type.1..8?, freqHz.1..8?, gainDb.1..8?,
/// q.1..8?}, every one live but `channels`, a reshape in place; status `clamped` (docs/node-types.md#eq).
std::unique_ptr<const NodeType> makeEqNodeType();
} // namespace ear::nodes
