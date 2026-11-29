#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "select": inputs in1.1..in1.C to in8.1..in8.C (banks beyond `inputs` have none), outputs out.1..out.C; settings
/// {inputs?, channels?, input?, fadeMs?}, `input` and `fadeMs` live, the counts each a reshape in place; status
/// `playing` (docs/node-types.md#select).
std::unique_ptr<const NodeType> makeSelectNodeType();
} // namespace ear::nodes
