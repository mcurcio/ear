#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "compressor": inputs in.1..in.N (and key.1..key.N with `key`), outputs out.1..out.N; settings {channels?,
/// thresholdDb?, ratio?, kneeDb?, attackMs?, releaseMs?, makeupDb?, link?, key?}, all live but `channels` and `key`,
/// each a reshape in place; its meter `reduction` (docs/node-types.md#compressor).
std::unique_ptr<const NodeType> makeCompressorNodeType();
} // namespace ear::nodes
