#pragma once
#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <sys/types.h>
namespace ear::folder {
struct FolderError {
	std::string detail; // a sentence naming the path and the reason
	friend bool operator==(const FolderError&, const FolderError&) = default;
};
struct Replaced {}; // it held `expected`; it now holds the new text
struct Changed {
	std::optional<std::string> current;
}; // it did not; it holds `current` (nullopt: nothing), as before the call
using ReplaceOutcome = std::variant<Replaced, Changed>;
/// One folder EAR reads and writes beneath, held open as a directory for EAR's life. Every path is
/// resolved by the kernel inside it (openat2 RESOLVE_BENEATH), so an absolute path or a '..' out is
/// refused. Renames use a descriptor of the parent directory opened that way and a bare name, so
/// they stay beneath too. Any thread; a const folder may be shared.
class ConfinedFolder {
public:
	/// Creates the directory `path` if it is missing (never its parents), then opens it.
	static std::expected<ConfinedFolder, FolderError> open(const std::filesystem::path& path);
	ConfinedFolder(ConfinedFolder&& other) noexcept;
	ConfinedFolder& operator=(ConfinedFolder&& other) noexcept;
	ConfinedFolder(const ConfinedFolder&) = delete;
	ConfinedFolder& operator=(const ConfinedFolder&) = delete;
	~ConfinedFolder();
	const std::filesystem::path& path() const noexcept;
	/// "/proc/self/fd/<fd>": a path that names the held directory itself, for calls that take a path
	/// (inotify_add_watch). Valid while the folder lives.
	std::string heldPath() const;
	/// RecordingsFolder::create's contract, unchanged: RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS (an
	/// inner symlink that stays beneath is followed); created 0644 or truncated; a descriptor the
	/// caller owns (O_CLOEXEC).
	std::expected<int, FolderError> create(const std::string& relative) const;
	/// The regular file's text, reached with no symlink anywhere on the path (RESOLVE_BENEATH |
	/// RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS); std::nullopt when nothing is there. A symlink, a
	/// directory, another kind, or more than maxBytes is a FolderError.
	std::expected<std::optional<std::string>, FolderError> read(const std::string& relative,
	                                                            std::size_t maxBytes) const;
	/// read(), with every mode bit outside `most` cleared first on the same descriptor: the file
	/// narrowed is the file read, whatever is renamed over the name meanwhile. A file larger than
	/// maxBytes is still narrowed.
	std::expected<std::optional<std::string>, FolderError> readNarrowed(const std::string& relative,
	                                                                    std::size_t maxBytes, mode_t most) const;
	/// Puts `text` at `relative` only if it held `expected` (nullopt: nothing there), resolved as
	/// read() resolves. A file it replaces keeps its mode; one it creates has exactly `createMode`,
	/// whatever the umask. Error: nothing changed, except as the error says.
	/// Guarded only where the filesystem takes renameat2's flags. Where it refuses them (NFS), the
	/// file is compared with `expected` and then the text is renamed over it, unguarded: a write or
	/// delete made between the compare and the rename is lost (docs/graph-file.md#file-safety).
	std::expected<ReplaceOutcome, FolderError> replaceIf(const std::string& relative,
	                                                     const std::optional<std::string>& expected,
	                                                     std::string_view text, std::size_t maxBytes,
	                                                     mode_t createMode = 0644) const;
	/// Clears every mode bit outside `most`; no write, no sync. Resolved as read() resolves: a
	/// symlink, a path out, a missing file or anything but a regular file is a FolderError.
	std::expected<void, FolderError> restrictMode(const std::string& relative, mode_t most) const;
	/// The names of the regular files directly in the folder, in no order; a symlink is not one.
	std::expected<std::vector<std::string>, FolderError> fileNames() const;
	/// What a path beneath names, opened for reading: the descriptor the caller owns (O_RDONLY | O_CLOEXEC) and whether
	/// it is a directory. Resolved as create() resolves (RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS: an inner symlink
	/// that stays beneath is followed); anything but a regular file or a directory is a FolderError. The detail is the
	/// reason alone, as create()'s.
	struct OpenedForReading {
		int fd;
		bool directory;
	};
	std::expected<OpenedForReading, FolderError> openForReading(const std::string& relative) const;
	/// fileNames() of the directory `relative` beneath, resolved as openForReading() resolves; the detail is the reason
	/// alone.
	std::expected<std::vector<std::string>, FolderError> fileNamesIn(const std::string& relative) const;

private:
	ConfinedFolder(int fd, std::filesystem::path path) noexcept;
	int fd_;
	std::filesystem::path path_;
};
/// Boot check: no two of `folders` are one directory, or one inside another. It is judged by device and
/// inode along each resolved path, so a symlinked alias is caught. A path that does not exist is
/// skipped. The error names both.
std::expected<void, FolderError> requireApart(std::span<const std::filesystem::path> folders);
} // namespace ear::folder
