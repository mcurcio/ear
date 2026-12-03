#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "player": outputs "out.1".."out.N" ({"channels": 1-8, default 2}); settings {"path": a file or a folder relative to
/// the media folder (non-empty, not absolute, no ".." component, else invalid), "loop": bool, "crossfadeS": 0-10}.
/// Plays the file, or the folder's audio files in name order, decoded by FFmpeg and resampled to the graph rate, through
/// a source on its inside input bank "from_file"; gapless, or crossfaded by "crossfadeS". Actions: next, previous,
/// pause, resume, seek {"seconds"}. Its file is opened beneath the media folder only (docs/node-types.md#player).
std::unique_ptr<const NodeType> makePlayerNodeType();
} // namespace ear::nodes
