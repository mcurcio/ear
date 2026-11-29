// The "gate" node type: a noise gate that opens from its key (docs/node-types.md#gate, ear/nodes/gate.hpp; written
// against its spec, gate_spec.hpp, docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "ear/nodes/gate.hpp"
#include "gate_spec.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeGateNodeType() { return makeNodeType<gate::spec, gate::Gate>(); }

} // namespace ear::nodes
