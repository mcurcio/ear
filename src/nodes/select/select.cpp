// The "select" node type: a source selector of up to 8 inputs into one output bank, crossfading at equal power to the
// input chosen (docs/node-types.md#select, ear/nodes/select.hpp; written against its spec, select_spec.hpp,
// docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "ear/nodes/select.hpp"
#include "select_spec.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeSelectNodeType() { return makeNodeType<select::spec, select::Select>(); }

} // namespace ear::nodes
