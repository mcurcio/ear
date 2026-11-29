// The "mix" node type: a console of up to 8 inputs into one output bank, each input with its own level and mute, and a
// master level, every adjustment live but the counts (docs/node-types.md#mix, ear/nodes/mix.hpp; written against its
// spec, mix_spec.hpp, docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "ear/nodes/mix.hpp"
#include "mix_spec.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeMixNodeType() { return makeNodeType<mix::spec, mix::Mix>(); }

} // namespace ear::nodes
