// The "delay" node type: every channel delayed by its own whole frames (docs/node-types.md#delay,
// ear/nodes/delay.hpp; written against its spec, delay_spec.hpp, docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "delay_spec.hpp"
#include "ear/nodes/delay.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeDelayNodeType() { return makeNodeType<delay::spec, delay::Delay>(); }

} // namespace ear::nodes
