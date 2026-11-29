// The "limiter" node type: a brickwall ceiling with lookahead (docs/node-types.md#limiter, ear/nodes/limiter.hpp;
// written against its spec, limiter_spec.hpp, docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "ear/nodes/limiter.hpp"
#include "limiter_spec.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeLimiterNodeType() { return makeNodeType<limiter::spec, limiter::Limiter>(); }

} // namespace ear::nodes
