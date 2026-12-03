#include "ear/runtime/media.hpp"

#include <utility>

#include <unistd.h>

#include "ear/folder/confined_folder.hpp"

namespace ear::runtime {

ConfinedMedia::ConfinedMedia(std::shared_ptr<const folder::ConfinedFolder> folder) noexcept
	: folder_(std::move(folder)) {}

std::expected<MediaListing, std::string> ConfinedMedia::list(const std::string& path) {
	if (auto refused = mediaPathRefused(path)) return std::unexpected(std::move(*refused));
	auto opened = folder_->openForReading(path);
	if (!opened) return std::unexpected(std::move(opened.error().detail));
	::close(opened->fd);
	if (!opened->directory) return MediaListing{.folder = false, .files = {path}};
	auto names = folder_->fileNamesIn(path);
	if (!names) return std::unexpected(std::move(names.error().detail));
	MediaListing listing{.folder = true, .files = {}};
	const std::string prefix = path.ends_with('/') ? path : path + "/";
	listing.files.reserve(names->size());
	for (const std::string& name : *names) listing.files.push_back(prefix + name);
	return listing;
}

std::expected<int, std::string> ConfinedMedia::open(const std::string& path) {
	if (auto refused = mediaPathRefused(path)) return std::unexpected(std::move(*refused));
	auto opened = folder_->openForReading(path);
	if (!opened) return std::unexpected(std::move(opened.error().detail));
	if (opened->directory) {
		::close(opened->fd);
		return std::unexpected(std::string("it is a folder"));
	}
	return opened->fd;
}

} // namespace ear::runtime
