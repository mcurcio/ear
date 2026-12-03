// The media path rule (ear/core/media.hpp; docs/writing-a-node-type.md#the-media-folder).
#include "ear/core/media.hpp"

namespace ear {

std::optional<std::string> mediaPathRefused(std::string_view path) {
	bool climbs = false;
	for (std::string_view rest = path; !rest.empty();) {
		const std::size_t slash = rest.find('/');
		climbs = climbs || rest.substr(0, slash) == "..";
		rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1);
	}
	if (path.empty() || path.starts_with('/') || climbs)
		return std::string(R"(must be relative to the media folder, without "..")");
	return std::nullopt;
}

} // namespace ear
