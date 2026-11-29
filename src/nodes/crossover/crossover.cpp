// The "crossover" node type: a Linkwitz-Riley split of every channel into low and high (docs/node-types.md#crossover,
// ear/nodes/crossover.hpp; written against its spec, crossover_spec.hpp, docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "crossover_spec.hpp"
#include "ear/nodes/crossover.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeCrossoverNodeType() {
	return makeNodeType<crossover::spec, crossover::Crossover>();
}

} // namespace ear::nodes
