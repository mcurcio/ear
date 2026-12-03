// The media folder on disk (docs/writing-a-node-type.md#the-media-folder): core's MediaFolder over the folder
// --media-dir names, read-only. Its calls run on the caller's thread (a type's dedicated loop): nothing is posted.
#pragma once
#include <expected>
#include <memory>
#include <string>
#include "ear/core/media.hpp"
namespace ear::folder {
class ConfinedFolder;
}
namespace ear::runtime {

/// Every media path resolved beneath one folder through ConfinedFolder (RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS).
class ConfinedMedia final : public MediaFolder {
public:
	explicit ConfinedMedia(std::shared_ptr<const folder::ConfinedFolder> folder) noexcept;
	std::expected<MediaListing, std::string> list(const std::string& path) override;
	std::expected<int, std::string> open(const std::string& path) override;

private:
	std::shared_ptr<const folder::ConfinedFolder> folder_;
};

} // namespace ear::runtime
