// The media folder on real files (ear/runtime/media.hpp; docs/writing-a-node-type.md#the-media-folder): a file lists as
// itself, a folder as its regular files beneath the media folder, an open reads the file, and nothing leaves the folder.
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

#include "catch2/catch.hpp"
#include "ear/folder/confined_folder.hpp"
#include "ear/runtime/media.hpp"
#include "temp_folder.hpp"

namespace {

using ear::runtime::ConfinedMedia;
using ear::test::TempFolder;

void write(const std::filesystem::path& path, const std::string& text) { std::ofstream(path) << text; }

ConfinedMedia mediaAt(const std::filesystem::path& path) {
	auto folder = ear::folder::ConfinedFolder::open(path);
	REQUIRE(folder);
	return ConfinedMedia(std::make_shared<const ear::folder::ConfinedFolder>(std::move(*folder)));
}

} // namespace

TEST_CASE("ConfinedMedia lists a file as itself and a folder as its files, and opens a file for reading",
          "[runtime][media]") {
	TempFolder dir{"media"};
	const auto root = dir.path() / "media";
	ConfinedMedia media = mediaAt(root);
	std::filesystem::create_directories(root / "album" / "extras");
	write(root / "album" / "01.flac", "one");
	write(root / "album" / "02.flac", "two");
	write(root / "single.mp3", "single");

	auto single = media.list("single.mp3");
	REQUIRE(single);
	CHECK_FALSE(single->folder);
	CHECK(single->files == std::vector<std::string>{"single.mp3"});

	auto album = media.list("album");
	REQUIRE(album);
	CHECK(album->folder);
	std::ranges::sort(album->files);
	CHECK(album->files == std::vector<std::string>{"album/01.flac", "album/02.flac"});

	auto fd = media.open("album/02.flac");
	REQUIRE(fd);
	char text[8] = {};
	CHECK(::read(*fd, text, sizeof text) == 3);
	CHECK(std::string(text) == "two");
	::close(*fd);

	CHECK(media.open("album").error() == "it is a folder");
}

TEST_CASE("ConfinedMedia refuses a path out of the folder, by its rule and by the kernel", "[runtime][media]") {
	TempFolder dir{"media-out"};
	const auto root = dir.path() / "media";
	ConfinedMedia media = mediaAt(root);
	write(dir.path() / "secret.flac", "secret");
	std::filesystem::create_symlink(dir.path() / "secret.flac", root / "out.flac");

	CHECK(media.list("../secret.flac").error() == R"(must be relative to the media folder, without "..")");
	CHECK(media.open("/etc/passwd").error() == R"(must be relative to the media folder, without "..")");
	CHECK(media.open("out.flac").error() == "it leads outside the folder");
	CHECK(media.list("out.flac").error() == "it leads outside the folder");
}
