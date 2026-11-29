// The "eq" node type: a parametric equaliser of 1 to 8 bands in series, the same on every channel
// (docs/node-types.md#eq, ear/nodes/eq.hpp; written against its spec, eq_spec.hpp,
// docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "ear/nodes/eq.hpp"
#include "eq_spec.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeEqNodeType() { return makeNodeType<eq::spec, eq::Eq>(); }

} // namespace ear::nodes
