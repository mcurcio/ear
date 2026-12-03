// The media folder (docs/writing-a-node-type.md#the-media-folder): one folder beneath which node types read audio files,
// ear-wide and read-only, so it needs no claim (any number of nodes may read one file) and no readiness item (nothing is
// opened ahead of the node). What a type reads through (MediaFolder) and its path rule. ear_runtime's ConfinedMedia
// serves it over --media-dir; the harness's in memory. Pure: nothing but the standard library.
#pragma once
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace ear {

/// The media path rule, the one home of it: why `path` may not name something beneath the media folder (it is empty,
/// absolute, or has a ".." component), else nothing. A type whose setting is a media path checks it at parse with this,
/// so the edit is refused before any node starts; MediaFolder refuses such a path too.
std::optional<std::string> mediaPathRefused(std::string_view path);

/// What a media path names.
struct MediaListing {
	/// Whether it is a folder.
	bool folder = false;
	/// A file: the path itself. A folder: the regular files directly in it (no symlink, no subfolder), each as a path
	/// beneath the media folder ("<path>/<name>"), in no order.
	std::vector<std::string> files;
};

/// The media folder as a type reads it (cx.media()): ear's for its whole life, so a loop's state may keep the reference.
/// Every path is resolved by the kernel beneath the folder (openat2 RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS: an inner
/// symlink that stays beneath is followed, one that leads out is refused). Both calls read the disk and block: from a
/// dedicated loop, never a strand, the main loop or the realtime thread. A refusal is the reason alone ("it leads
/// outside the folder", the kernel's words); the type names the path.
class MediaFolder {
public:
	/// What `path` names: a file, or a folder and its files.
	virtual std::expected<MediaListing, std::string> list(const std::string& path) = 0;
	/// The regular file at `path`, opened for reading: a descriptor the caller owns and closes (O_CLOEXEC). A folder is
	/// refused, "it is a folder".
	virtual std::expected<int, std::string> open(const std::string& path) = 0;

protected:
	~MediaFolder() = default;
};

} // namespace ear
