#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "mix": inputs in1.1..in1.C to in8.1..in8.C (banks beyond `inputs` have none), outputs out.1..out.C; settings
/// {inputs?, channels?, levelDb.N?, mute.N?, masterDb?}, every one live but the counts, each a reshape in place
/// (docs/node-types.md#mix).
std::unique_ptr<const NodeType> makeMixNodeType();
} // namespace ear::nodes
