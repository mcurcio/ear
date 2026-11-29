// The "tone" node type: the same sine on every output channel (docs/node-types.md#tone, ear/nodes/tone.hpp; written
// against its spec, tone_spec.hpp, docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "ear/nodes/tone.hpp"
#include "tone_spec.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeToneNodeType() { return makeNodeType<tone::spec, tone::Tone>(); }

} // namespace ear::nodes
