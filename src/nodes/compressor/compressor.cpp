// The "compressor" node type: a feed-forward compressor that ducks from its key (docs/node-types.md#compressor,
// ear/nodes/compressor.hpp; written against its spec, compressor_spec.hpp, docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "compressor_spec.hpp"
#include "ear/nodes/compressor.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeCompressorNodeType() {
	return makeNodeType<compressor::spec, compressor::Compressor>();
}

} // namespace ear::nodes
