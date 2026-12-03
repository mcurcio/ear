// The confined folder (docs/graph-file.md) on real directories: opened at boot (made if
// missing, never its parents), create() as the recordings folder had it, read() and replaceIf()
// refusing every symlink, replaceIf() where the kernel refuses renameat2's flags (as NFS does),
// the held path, and the boot check that folders stay apart.
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <future>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "catch2/catch.hpp"
#include "ear/folder/confined_folder.hpp"
#include "temp_folder.hpp"
#include "without_file_privileges.hpp"

namespace {

using ear::folder::Changed;
using ear::folder::ConfinedFolder;
using ear::folder::Replaced;
using ear::test::TempFolder;

constexpr std::size_t maxBytes = 1024;

ConfinedFolder openFolder(const std::filesystem::path& path) {
	auto folder = ConfinedFolder::open(path);
	REQUIRE(folder.has_value());
	return std::move(*folder);
}

std::string contents(const std::filesystem::path& path) {
	std::ifstream file(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void write(const std::filesystem::path& path, const std::string& text) {
	std::ofstream(path, std::ios::binary) << text;
}

/// What read() found, which must not be an error.
std::optional<std::string> readText(const ConfinedFolder& folder, const std::string& relative) {
	auto read = folder.read(relative, maxBytes);
	INFO(relative << ": " << (read ? std::string("read") : read.error().detail));
	REQUIRE(read.has_value());
	return std::move(*read);
}

std::filesystem::perms permissionsOf(const std::filesystem::path& path) {
	return std::filesystem::status(path).permissions() & std::filesystem::perms::mask;
}

/// Every name in `directory`, so a test can see that no staging file is left.
std::vector<std::string> names(const std::filesystem::path& directory) {
	std::vector<std::string> found;
	for (const auto& entry : std::filesystem::directory_iterator(directory)) {
		found.push_back(entry.path().filename().string());
	}
	std::ranges::sort(found);
	return found;
}

#if defined(__x86_64__)
constexpr std::uint32_t thisArch = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
constexpr std::uint32_t thisArch = AUDIT_ARCH_AARCH64;
#else
#error "the NFS stand-in's seccomp filter names x86_64 and aarch64 only"
#endif

/// How the stand-in answers the calls replaceIf makes once the flagged rename is refused.
struct WithoutRenameFlags {
	int plainRenameError = 0;         // nonzero: a rename with no flags fails with this errno
	int linkError = 0;                // nonzero: linkat fails with this errno
	std::function<void()> beforeLink; // set: each linkat waits while this runs on the test's thread, then goes on
};

#ifdef SYS_renameat
constexpr std::uint32_t plainRenameCall = SYS_renameat;
#else
constexpr std::uint32_t plainRenameCall = 0xffffffff; // aarch64 has none: glibc's renameat is renameat2 with no flags
#endif

/// Runs `work` on a thread of its own whose renameat2 refuses every flag with EINVAL, as the Linux
/// NFS client does; a rename with no flags, linkat and every other call go through, unless `how`
/// fails or holds them. A seccomp filter binds only the thread that installs it, so the test's own
/// thread is untouched, and the code under test carries no hook. A held linkat is a user
/// notification the test's thread answers (SECCOMP_USER_NOTIF_FLAG_CONTINUE, Linux 5.5) once
/// `beforeLink` has run, so what it does lands between replaceIf's compare and its link.
template <class Work> auto onFilesystemWithoutRenameFlags(Work work, const WithoutRenameFlags& how = {}) {
	// The low 32 bits of the flags argument (little-endian on both architectures).
	constexpr auto flagsArgument = static_cast<std::uint32_t>(offsetof(seccomp_data, args) + 4 * sizeof(std::uint64_t));
	const auto failWith = [](int error) {
		return error == 0 ? SECCOMP_RET_ALLOW
		                  : SECCOMP_RET_ERRNO | (static_cast<std::uint32_t>(error) & SECCOMP_RET_DATA);
	};
	const std::uint32_t plainRename = failWith(how.plainRenameError);
	const std::uint32_t link =
		how.linkError != 0 ? failWith(how.linkError) : (how.beforeLink ? SECCOMP_RET_USER_NOTIF : SECCOMP_RET_ALLOW);
	std::array<sock_filter, 13> filter{{
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, thisArch, 1, 0),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, plainRenameCall, 4, 0), // to the plain rename's answer
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_linkat, 4, 0),      // to the link's answer
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_renameat2, 0, 4),   // else allowed
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, flagsArgument),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 3), // no flags: a plain rename, else refused
		BPF_STMT(BPF_RET | BPF_K, plainRename),
		BPF_STMT(BPF_RET | BPF_K, link),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EINVAL),
	}};
	const sock_fprog program{static_cast<unsigned short>(filter.size()), filter.data()};
	const bool holdsLinks = link == SECCOMP_RET_USER_NOTIF;
	std::optional<decltype(work())> result;
	std::string refused; // why the filter could not be installed, does not bite, or a held call was not answered
	std::promise<int> listening; // the held calls' descriptor, or -1
	auto listener = listening.get_future();
	const int done = ::eventfd(0, EFD_CLOEXEC);
	REQUIRE(done >= 0);
	std::thread worker([&] {
		const auto finish = [&] {
			const std::uint64_t one = 1;
			if (::write(done, &one, sizeof one) != sizeof one) refused = "cannot signal the work done";
		};
		const unsigned int flags = holdsLinks ? SECCOMP_FILTER_FLAG_NEW_LISTENER : 0;
		long installed = -1;
		if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
		    (installed = ::syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, flags, &program)) < 0) {
			refused = std::string("cannot install the filter: ") + std::strerror(errno);
			listening.set_value(-1);
			finish();
			return;
		}
		listening.set_value(holdsLinks ? static_cast<int>(installed) : -1);
		// The stand-in itself: a flagged rename of names that do not exist is refused for its flag.
		if (::syscall(SYS_renameat2, AT_FDCWD, "", AT_FDCWD, "", RENAME_NOREPLACE) == 0 || errno != EINVAL) {
			refused = "the filter let a flagged renameat2 through";
		} else {
			result.emplace(work());
		}
		finish();
	});
	// Each held linkat: run beforeLink, then let the call go on. Closing the descriptor ends any call
	// still held (it fails ENOSYS), so the join below never waits on an unanswered one.
	if (const int fd = listener.get(); fd >= 0) {
		for (;;) {
			std::array<pollfd, 2> ready{{{fd, POLLIN, 0}, {done, POLLIN, 0}}};
			if (::poll(ready.data(), ready.size(), -1) < 0) {
				if (errno == EINTR) continue;
				refused = std::string("cannot wait for a held call: ") + std::strerror(errno);
				break;
			}
			if ((ready[1].revents & POLLIN) != 0) break;
			if ((ready[0].revents & POLLIN) == 0) continue;
			seccomp_notif request{};
			if (::ioctl(fd, SECCOMP_IOCTL_NOTIF_RECV, &request) != 0) {
				refused = std::string("cannot receive a held call: ") + std::strerror(errno);
				break;
			}
			how.beforeLink();
			seccomp_notif_resp response{};
			response.id = request.id;
			response.flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;
			if (::ioctl(fd, SECCOMP_IOCTL_NOTIF_SEND, &response) != 0) {
				refused = std::string("cannot let a held call go on: ") + std::strerror(errno);
				break;
			}
		}
		::close(fd);
	}
	worker.join();
	::close(done);
	INFO(refused);
	REQUIRE(refused.empty());
	REQUIRE(result.has_value());
	return std::move(*result);
}

} // namespace

// --- open() and create(), the recordings folder's contract, unchanged ---

TEST_CASE("A folder is made if missing and opened if it is there", "[folder]") {
	TempFolder dir{"open"};
	const auto path = dir.path() / "recordings";

	const auto made = ConfinedFolder::open(path);
	REQUIRE(made.has_value());
	CHECK(std::filesystem::is_directory(path));
	CHECK(made->path() == path);

	const auto again = ConfinedFolder::open(path);
	CHECK(again.has_value());
}

TEST_CASE("A folder is never made with its parents, and a file is not a folder", "[folder]") {
	TempFolder dir{"parents"};
	const auto deep = dir.path() / "missing" / "recordings";
	const auto missingParent = ConfinedFolder::open(deep);
	REQUIRE_FALSE(missingParent.has_value());
	CHECK(missingParent.error().detail == "folder " + deep.string() + ": cannot create: No such file or directory");
	CHECK_FALSE(std::filesystem::exists(dir.path() / "missing"));

	const auto file = dir.path() / "plain";
	write(file, "x");
	const auto notFolder = ConfinedFolder::open(file);
	REQUIRE_FALSE(notFolder.has_value());
	CHECK(notFolder.error().detail.find(file.string()) != std::string::npos);
}

TEST_CASE("create() makes or truncates a file beneath, following an inner symlink, never one out", "[folder]") {
	TempFolder dir{"create"};
	const auto folder = openFolder(dir.path() / "folder");
	write(dir.path() / "outside.wav", "keep");
	write(dir.path() / "folder" / "old.wav", "old text");
	std::filesystem::create_directory(dir.path() / "folder" / "takes");
	std::filesystem::create_directory_symlink("takes", dir.path() / "folder" / "inner");
	std::filesystem::create_symlink(dir.path() / "outside.wav", dir.path() / "folder" / "out.wav");

	for (const std::string& relative : std::vector<std::string>{"new.wav", "old.wav", "inner/take.wav"}) {
		INFO(relative);
		const auto fd = folder.create(relative);
		REQUIRE(fd.has_value());
		CHECK(::write(*fd, "x", 1) == 1);
		::close(*fd);
	}
	CHECK(contents(dir.path() / "folder" / "new.wav") == "x");
	CHECK(contents(dir.path() / "folder" / "old.wav") == "x");
	CHECK(contents(dir.path() / "folder" / "takes" / "take.wav") == "x");

	for (const std::string& relative :
	     std::vector<std::string>{"out.wav", "../outside.wav", (dir.path() / "outside.wav").string()}) {
		INFO(relative);
		const auto fd = folder.create(relative);
		REQUIRE_FALSE(fd.has_value());
		CHECK(fd.error().detail == "it leads outside the folder");
	}
	CHECK(contents(dir.path() / "outside.wav") == "keep");
}

// --- read() ---

TEST_CASE("read() gives the text, or nothing when the file is missing", "[folder]") {
	TempFolder dir{"read"};
	const auto folder = openFolder(dir.path() / "folder");
	write(dir.path() / "folder" / "ear.conf", "node white noise;\n");
	std::filesystem::create_directory(dir.path() / "folder" / "sub");
	write(dir.path() / "folder" / "sub" / "x.conf", "x");

	CHECK(readText(folder, "ear.conf") == std::optional<std::string>("node white noise;\n"));
	CHECK(readText(folder, "sub/x.conf") == std::optional<std::string>("x"));
	CHECK(readText(folder, "missing.conf") == std::optional<std::string>());
}

TEST_CASE("read() refuses a symlink, a directory, a file too large and any path that leads out", "[folder]") {
	TempFolder dir{"readrefuse"};
	const auto folder = openFolder(dir.path() / "folder");
	write(dir.path() / "outside.conf", "outside");
	write(dir.path() / "folder" / "real.conf", "real");
	std::filesystem::create_symlink("real.conf", dir.path() / "folder" / "link.conf");
	std::filesystem::create_directory(dir.path() / "folder" / "sub");
	write(dir.path() / "folder" / "sub" / "x.conf", "x");
	std::filesystem::create_directory_symlink("sub", dir.path() / "folder" / "alias");
	write(dir.path() / "folder" / "big.conf", std::string(maxBytes + 1, 'x'));
	write(dir.path() / "folder" / "exact.conf", std::string(maxBytes, 'x'));

	CHECK(readText(folder, "exact.conf") == std::optional<std::string>(std::string(maxBytes, 'x')));
	for (const std::string& relative :
	     std::vector<std::string>{"link.conf", "sub", "big.conf", "../outside.conf",
	                              (dir.path() / "outside.conf").string(), "alias/x.conf"}) {
		INFO(relative);
		const auto read = folder.read(relative, maxBytes);
		REQUIRE_FALSE(read.has_value());
		CHECK(read.error().detail.starts_with(relative + ": "));
	}
	CHECK(folder.read("link.conf", maxBytes).error().detail == "link.conf: a symlink is on its path");
	CHECK(folder.read("sub", maxBytes).error().detail == "sub: not a regular file");
	CHECK(folder.read("big.conf", maxBytes).error().detail == "big.conf: larger than 1024 bytes");
	CHECK(folder.read("../outside.conf", maxBytes).error().detail == "../outside.conf: it leads outside the folder");
}

TEST_CASE("read() refuses a FIFO without waiting for a writer", "[folder]") {
	TempFolder dir{"fifo"};
	const auto folder = openFolder(dir.path() / "folder");
	REQUIRE(::mkfifo((dir.path() / "folder" / "pipe.conf").c_str(), 0644) == 0);
	const auto read = folder.read("pipe.conf", maxBytes);
	REQUIRE_FALSE(read.has_value());
	CHECK(read.error().detail == "pipe.conf: not a regular file");
}

// --- replaceIf() ---

TEST_CASE("replaceIf() puts the text in place when the file holds what was expected, keeping its mode", "[folder]") {
	TempFolder dir{"replace"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";
	write(file, "old");
	std::filesystem::permissions(file, std::filesystem::perms(0640));

	const auto outcome = folder.replaceIf("ear.conf", std::string("old"), "new", maxBytes);

	REQUIRE(outcome.has_value());
	CHECK(std::holds_alternative<Replaced>(*outcome));
	CHECK(contents(file) == "new");
	CHECK(permissionsOf(file) == std::filesystem::perms(0640));
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});

	// A staging file left behind (a crash mid-write) keeps its own mode when truncated; the target's
	// is still the one that lands.
	const auto leftover = dir.path() / "folder" / ".ear.conf.ear-staging";
	write(leftover, "stale");
	std::filesystem::permissions(leftover, std::filesystem::perms(0600));
	const auto again = folder.replaceIf("ear.conf", std::string("new"), "newer", maxBytes);
	REQUIRE(again.has_value());
	CHECK(std::holds_alternative<Replaced>(*again));
	CHECK(contents(file) == "newer");
	CHECK(permissionsOf(file) == std::filesystem::perms(0640));
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
}

TEST_CASE("replaceIf() leaves a file that holds other text, and says what it holds", "[folder]") {
	TempFolder dir{"changed"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";
	write(file, "hand edit");

	const auto outcome = folder.replaceIf("ear.conf", std::string("base"), "ear's text", maxBytes);

	REQUIRE(outcome.has_value());
	REQUIRE(std::holds_alternative<Changed>(*outcome));
	CHECK(std::get<Changed>(*outcome).current == std::optional<std::string>("hand edit"));
	CHECK(contents(file) == "hand edit");
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
}

TEST_CASE("replaceIf() on a missing file creates it 0644 only when nothing was expected", "[folder]") {
	TempFolder dir{"missing"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";

	const auto expectedText = folder.replaceIf("ear.conf", std::string("base"), "new", maxBytes);
	REQUIRE(expectedText.has_value());
	REQUIRE(std::holds_alternative<Changed>(*expectedText));
	CHECK(std::get<Changed>(*expectedText).current == std::nullopt);
	CHECK_FALSE(std::filesystem::exists(file));
	CHECK(names(dir.path() / "folder").empty());

	const auto expectedNothing = folder.replaceIf("ear.conf", std::nullopt, "new", maxBytes);
	REQUIRE(expectedNothing.has_value());
	CHECK(std::holds_alternative<Replaced>(*expectedNothing));
	CHECK(contents(file) == "new");
	CHECK(permissionsOf(file) == std::filesystem::perms(0644));
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
}

TEST_CASE("replaceIf() leaves a file that appeared when nothing was expected", "[folder]") {
	TempFolder dir{"appeared"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";
	write(file, "hand made");

	const auto outcome = folder.replaceIf("ear.conf", std::nullopt, "ear's text", maxBytes);

	REQUIRE(outcome.has_value());
	REQUIRE(std::holds_alternative<Changed>(*outcome));
	CHECK(std::get<Changed>(*outcome).current == std::optional<std::string>("hand made"));
	CHECK(contents(file) == "hand made");
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
}

TEST_CASE("replaceIf() refuses a symlink target and leaves the symlink", "[folder]") {
	TempFolder dir{"symlink"};
	const auto folder = openFolder(dir.path() / "folder");
	write(dir.path() / "folder" / "real.conf", "real");
	const auto link = dir.path() / "folder" / "ear.conf";
	std::filesystem::create_symlink("real.conf", link);

	const auto outcome = folder.replaceIf("ear.conf", std::string("real"), "new", maxBytes);

	REQUIRE_FALSE(outcome.has_value());
	CHECK(outcome.error().detail == "ear.conf: not a regular file");
	CHECK(std::filesystem::is_symlink(link));
	CHECK(std::filesystem::read_symlink(link) == "real.conf");
	CHECK(contents(dir.path() / "folder" / "real.conf") == "real");
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf", "real.conf"});
}

TEST_CASE("replaceIf() refuses a path that leads out or through a symlinked directory", "[folder]") {
	TempFolder dir{"replaceout"};
	const auto folder = openFolder(dir.path() / "folder");
	write(dir.path() / "outside.conf", "outside");
	std::filesystem::create_directory_symlink(dir.path(), dir.path() / "folder" / "up");

	for (const std::string& relative :
	     std::vector<std::string>{"../outside.conf", (dir.path() / "outside.conf").string(), "up/outside.conf"}) {
		INFO(relative);
		const auto outcome = folder.replaceIf(relative, std::string("outside"), "new", maxBytes);
		CHECK_FALSE(outcome.has_value());
	}
	CHECK(contents(dir.path() / "outside.conf") == "outside");
	CHECK(names(dir.path()) == std::vector<std::string>{"folder", "outside.conf"});
}

TEST_CASE("replaceIf() in a folder it cannot write is an error and the file is unchanged", "[folder]") {
	const ear::test::WithoutFilePrivileges asAnOrdinaryUser; // first, so the folder is gone before they come back
	TempFolder dir{"readonly"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";
	write(file, "old");
	std::filesystem::permissions(dir.path() / "folder", std::filesystem::perms(0555));

	const auto outcome = folder.replaceIf("ear.conf", std::string("old"), "new", maxBytes);

	REQUIRE_FALSE(outcome.has_value());
	CHECK(outcome.error().detail == "ear.conf: cannot stage the new text: Permission denied");
	CHECK(contents(file) == "old");
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
}

TEST_CASE("replaceIf() creates a file with the mode asked for under any umask, and keeps an "
          "existing file's",
          "[folder]") {
	TempFolder dir{"createmode"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "secret.key";

	for (const mode_t mask : {mode_t{0}, mode_t{022}, mode_t{077}, mode_t{0277}}) {
		INFO("umask " << mask);
		const mode_t before = ::umask(mask);
		std::filesystem::remove(file);
		const auto outcome = folder.replaceIf("secret.key", std::nullopt, "text", maxBytes, 0600);
		::umask(before);
		REQUIRE(outcome.has_value());
		CHECK(std::holds_alternative<Replaced>(*outcome));
		CHECK(permissionsOf(file) == std::filesystem::perms(0600));
	}

	std::filesystem::permissions(file, std::filesystem::perms(0640));
	const auto again = folder.replaceIf("secret.key", std::string("text"), "more", maxBytes, 0600);
	REQUIRE(again.has_value());
	CHECK(std::holds_alternative<Replaced>(*again));
	CHECK(contents(file) == "more");
	CHECK(permissionsOf(file) == std::filesystem::perms(0640));
}

// --- replaceIf() where the kernel refuses renameat2's flags (NFS) ---

TEST_CASE("replaceIf() without renameat2's flags replaces a file that holds what was expected, keeping its mode",
          "[folder]") {
	TempFolder dir{"noflagsreplace"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";
	write(file, "old");
	std::filesystem::permissions(file, std::filesystem::perms(0640));

	const auto outcome = onFilesystemWithoutRenameFlags(
		[&] { return folder.replaceIf("ear.conf", std::string("old"), "new", maxBytes); });

	INFO((outcome ? std::string("replaced") : outcome.error().detail));
	REQUIRE(outcome.has_value());
	CHECK(std::holds_alternative<Replaced>(*outcome));
	CHECK(contents(file) == "new");
	CHECK(permissionsOf(file) == std::filesystem::perms(0640));
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
}

TEST_CASE("replaceIf() without renameat2's flags creates a missing file only when nothing was expected", "[folder]") {
	TempFolder dir{"noflagscreate"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";

	const auto expectedText = onFilesystemWithoutRenameFlags(
		[&] { return folder.replaceIf("ear.conf", std::string("base"), "new", maxBytes); });
	INFO((expectedText ? std::string("answered") : expectedText.error().detail));
	REQUIRE(expectedText.has_value());
	REQUIRE(std::holds_alternative<Changed>(*expectedText));
	CHECK(std::get<Changed>(*expectedText).current == std::nullopt);
	CHECK(names(dir.path() / "folder").empty());

	const auto expectedNothing =
		onFilesystemWithoutRenameFlags([&] { return folder.replaceIf("ear.conf", std::nullopt, "new", maxBytes); });
	INFO((expectedNothing ? std::string("answered") : expectedNothing.error().detail));
	REQUIRE(expectedNothing.has_value());
	CHECK(std::holds_alternative<Replaced>(*expectedNothing));
	CHECK(contents(file) == "new");
	CHECK(permissionsOf(file) == std::filesystem::perms(0644));
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
}

TEST_CASE("replaceIf() without renameat2's flags leaves a file that holds other text, and says what it holds",
          "[folder]") {
	TempFolder dir{"noflagschanged"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";
	write(file, "hand edit");

	const auto changed = onFilesystemWithoutRenameFlags(
		[&] { return folder.replaceIf("ear.conf", std::string("base"), "ear's text", maxBytes); });
	INFO((changed ? std::string("answered") : changed.error().detail));
	REQUIRE(changed.has_value());
	REQUIRE(std::holds_alternative<Changed>(*changed));
	CHECK(std::get<Changed>(*changed).current == std::optional<std::string>("hand edit"));
	CHECK(contents(file) == "hand edit");
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});

	// A file there when nothing was expected is left too.
	const auto appeared = onFilesystemWithoutRenameFlags(
		[&] { return folder.replaceIf("ear.conf", std::nullopt, "ear's text", maxBytes); });
	INFO((appeared ? std::string("answered") : appeared.error().detail));
	REQUIRE(appeared.has_value());
	REQUIRE(std::holds_alternative<Changed>(*appeared));
	CHECK(std::get<Changed>(*appeared).current == std::optional<std::string>("hand edit"));
	CHECK(contents(file) == "hand edit");
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
}

TEST_CASE("replaceIf() without renameat2's flags meets a file that appears before its link as it is, once",
          "[folder]") {
	TempFolder dir{"noflagsappeared"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";
	int links = 0;
	WithoutRenameFlags how;
	how.beforeLink = [&] {
		// A hand save lands after replaceIf found nothing there, before its link: the link must
		// refuse the name, and the retry must answer with the hand's text.
		if (links++ == 0) write(file, "hand edit");
	};

	const auto outcome = onFilesystemWithoutRenameFlags(
		[&] { return folder.replaceIf("ear.conf", std::nullopt, "ear's text", maxBytes); }, how);

	INFO((outcome ? std::string("answered") : outcome.error().detail));
	REQUIRE(outcome.has_value());
	REQUIRE(std::holds_alternative<Changed>(*outcome));
	CHECK(std::get<Changed>(*outcome).current == std::optional<std::string>("hand edit"));
	CHECK(links == 1);
	CHECK(contents(file) == "hand edit");
	CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
}

TEST_CASE("replaceIf() without renameat2's flags leaves no staging file when the rename or the link fails",
          "[folder]") {
	TempFolder dir{"noflagsfails"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "ear.conf";

	SECTION("the rename over a file that held what was expected") {
		write(file, "old");
		WithoutRenameFlags how;
		how.plainRenameError = EIO;
		const auto outcome = onFilesystemWithoutRenameFlags(
			[&] { return folder.replaceIf("ear.conf", std::string("old"), "new", maxBytes); }, how);
		REQUIRE_FALSE(outcome.has_value());
		CHECK(outcome.error().detail.find(std::strerror(EIO)) != std::string::npos);
		CHECK(contents(file) == "old");
		CHECK(names(dir.path() / "folder") == std::vector<std::string>{"ear.conf"});
	}
	SECTION("the link where nothing was") {
		WithoutRenameFlags how;
		how.linkError = EIO;
		const auto outcome = onFilesystemWithoutRenameFlags(
			[&] { return folder.replaceIf("ear.conf", std::nullopt, "new", maxBytes); }, how);
		REQUIRE_FALSE(outcome.has_value());
		CHECK(outcome.error().detail.find(std::strerror(EIO)) != std::string::npos);
		CHECK(names(dir.path() / "folder").empty());
	}
}

// --- restrictMode() ---

TEST_CASE("restrictMode() clears the bits outside what it is given and adds none", "[folder]") {
	TempFolder dir{"restrict"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "secret.key";
	write(file, "text");

	std::filesystem::permissions(file, std::filesystem::perms(0660));
	REQUIRE(folder.restrictMode("secret.key", 0600).has_value());
	CHECK(permissionsOf(file) == std::filesystem::perms(0600));

	std::filesystem::permissions(file, std::filesystem::perms(0400));
	REQUIRE(folder.restrictMode("secret.key", 0600).has_value());
	CHECK(permissionsOf(file) == std::filesystem::perms(0400));
	CHECK(contents(file) == "text");
}

TEST_CASE("readNarrowed() narrows the file it reads, on one descriptor, even one too large to read", "[folder]") {
	TempFolder dir{"narrowed"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto file = dir.path() / "folder" / "secret.key";
	write(file, "text");
	std::filesystem::permissions(file, std::filesystem::perms(0666));
	const auto narrowed = folder.readNarrowed("secret.key", 64, 0600);
	REQUIRE(narrowed);
	CHECK(*narrowed == std::optional<std::string>("text"));
	CHECK(permissionsOf(file) == std::filesystem::perms(0600));
	std::filesystem::permissions(file, std::filesystem::perms(0666));
	CHECK_FALSE(folder.readNarrowed("secret.key", 2, 0600)); // too large: refused, but narrowed
	CHECK(permissionsOf(file) == std::filesystem::perms(0600));
	const auto missing = folder.readNarrowed("missing.key", 64, 0600);
	REQUIRE(missing);
	CHECK_FALSE(missing->has_value());
	std::filesystem::create_symlink(file, dir.path() / "folder" / "link.key");
	CHECK_FALSE(folder.readNarrowed("link.key", 64, 0600));
}

TEST_CASE("restrictMode() refuses a symlink, a path out, a directory, a FIFO and a missing file", "[folder]") {
	TempFolder dir{"restrictrefuses"};
	const auto folder = openFolder(dir.path() / "folder");
	const auto outside = dir.path() / "outside.key";
	write(outside, "text");
	std::filesystem::permissions(outside, std::filesystem::perms(0644));
	std::filesystem::create_symlink(outside, dir.path() / "folder" / "link.key");
	std::filesystem::create_directory(dir.path() / "folder" / "a-directory");
	REQUIRE(::mkfifo((dir.path() / "folder" / "a-fifo").c_str(), 0644) == 0);

	const auto detail = [&](const std::string& relative) {
		const auto restricted = folder.restrictMode(relative, 0600);
		REQUIRE_FALSE(restricted.has_value());
		return restricted.error().detail;
	};
	CHECK(detail("link.key") == "link.key: a symlink is on its path");
	CHECK(detail("../outside.key") == "../outside.key: it leads outside the folder");
	CHECK(detail("a-directory") == "a-directory: not a regular file");
	CHECK(detail("a-fifo") == "a-fifo: not a regular file");
	CHECK(detail("missing.key") == "missing.key: No such file or directory");
	CHECK(permissionsOf(outside) == std::filesystem::perms(0644));
}

// --- heldPath() ---

TEST_CASE("heldPath() names the held folder, and an inotify watch through it sees a rename into it", "[folder]") {
	TempFolder dir{"held"};
	const auto folder = openFolder(dir.path() / "folder");
	// The folder is renamed after opening: the held path still names the directory itself.
	std::filesystem::rename(dir.path() / "folder", dir.path() / "moved");

	struct stat held{};
	struct stat real{};
	REQUIRE(::stat(folder.heldPath().c_str(), &held) == 0);
	REQUIRE(::stat((dir.path() / "moved").c_str(), &real) == 0);
	CHECK(held.st_dev == real.st_dev);
	CHECK(held.st_ino == real.st_ino);

	const int watch = ::inotify_init1(IN_CLOEXEC);
	REQUIRE(watch >= 0);
	REQUIRE(::inotify_add_watch(watch, folder.heldPath().c_str(), IN_MOVED_TO) >= 0);
	write(dir.path() / "ear.conf.new", "text");
	std::filesystem::rename(dir.path() / "ear.conf.new", dir.path() / "moved" / "ear.conf");

	// The rename has happened, so its event is already queued; the deadline only fails the test.
	pollfd ready{watch, POLLIN, 0};
	REQUIRE(::poll(&ready, 1, 5000) == 1);
	alignas(inotify_event) char buffer[4096];
	const ssize_t got = ::read(watch, buffer, sizeof buffer);
	REQUIRE(got >= static_cast<ssize_t>(sizeof(inotify_event)));
	const auto* event = reinterpret_cast<const inotify_event*>(buffer);
	CHECK((event->mask & IN_MOVED_TO) != 0);
	CHECK(std::string(event->name) == "ear.conf");
	::close(watch);
}

// --- requireApart() ---

TEST_CASE("requireApart() refuses one folder twice, nesting either way and a symlinked alias", "[folder]") {
	TempFolder dir{"apart"};
	const auto a = dir.path() / "a";
	const auto inner = a / "inner";
	const auto alias = dir.path() / "alias";
	std::filesystem::create_directories(inner);
	std::filesystem::create_directory_symlink(a, alias);

	const std::vector<std::vector<std::filesystem::path>> overlapping = {
		{a, a}, {a, inner}, {inner, a}, {a, alias}, {alias / "inner", a}, {dir.path() / "web", a, alias}};
	std::filesystem::create_directory(dir.path() / "web");
	for (const auto& folders : overlapping) {
		INFO(folders.front().string() << " ... " << folders.back().string());
		const auto checked = ear::folder::requireApart(folders);
		REQUIRE_FALSE(checked.has_value());
		const auto& first = folders.size() == 3 ? folders[1] : folders[0];
		const auto& second = folders.back();
		CHECK(checked.error().detail.find(first.string()) != std::string::npos);
		CHECK(checked.error().detail.find(second.string()) != std::string::npos);
	}
}

TEST_CASE("requireApart() passes folders apart and skips a path that does not exist", "[folder]") {
	TempFolder dir{"apartok"};
	std::filesystem::create_directories(dir.path() / "config");
	std::filesystem::create_directories(dir.path() / "recordings");
	std::filesystem::create_directories(dir.path() / "web");
	const std::vector<std::filesystem::path> apart = {dir.path() / "config", dir.path() / "recordings",
	                                                  dir.path() / "web", dir.path() / "missing"};
	CHECK(ear::folder::requireApart(apart).has_value());
	const std::vector<std::filesystem::path> withMissingInside = {dir.path() / "config",
	                                                              dir.path() / "config" / "missing"};
	CHECK(ear::folder::requireApart(withMissingInside).has_value());
	// Siblings whose names share a prefix are apart.
	std::filesystem::create_directories(dir.path() / "config2");
	const std::vector<std::filesystem::path> prefixed = {dir.path() / "config", dir.path() / "config2"};
	CHECK(ear::folder::requireApart(prefixed).has_value());
}

TEST_CASE("fileNames() lists the regular files directly in the folder, no symlink or directory "
          "among them",
          "[folder]") {
	TempFolder dir{"names"};
	const auto path = dir.path() / "f";
	auto folder = ConfinedFolder::open(path);
	REQUIRE(folder.has_value());
	write(path / "a.txt", "a");
	write(path / ".hidden", "b");
	std::filesystem::create_directory(path / "sub");
	write(path / "sub" / "deep.txt", "c");
	std::filesystem::create_symlink(path / "a.txt", path / "link");
	auto names = folder->fileNames();
	REQUIRE(names.has_value());
	std::ranges::sort(*names);
	CHECK(*names == std::vector<std::string>{".hidden", "a.txt"});
}

TEST_CASE("openForReading() opens a file or a folder beneath for reading, following a relative inner symlink and "
          "refusing an absolute one, one out, a missing path and a FIFO",
          "[folder]") {
	TempFolder dir{"reading"};
	const auto path = dir.path() / "media";
	auto folder = ConfinedFolder::open(path);
	REQUIRE(folder.has_value());
	write(path / "a.flac", "flac bytes");
	std::filesystem::create_directory(path / "album");
	write(dir.path() / "outside.flac", "secret");
	std::filesystem::create_symlink("a.flac", path / "inner");
	std::filesystem::create_symlink(path / "a.flac", path / "absolute"); // RESOLVE_BENEATH refuses every absolute link
	std::filesystem::create_symlink(dir.path() / "outside.flac", path / "out");
	REQUIRE(::mkfifo((path / "fifo").c_str(), 0600) == 0);

	auto file = folder->openForReading("a.flac");
	REQUIRE(file.has_value());
	CHECK_FALSE(file->directory);
	char text[16] = {};
	CHECK(::read(file->fd, text, sizeof text) == 10); // blocking reads: O_NONBLOCK was cleared
	CHECK(std::string(text) == "flac bytes");
	CHECK((::fcntl(file->fd, F_GETFD) & FD_CLOEXEC) != 0);
	::close(file->fd);

	auto album = folder->openForReading("album");
	REQUIRE(album.has_value());
	CHECK(album->directory);
	::close(album->fd);

	auto inner = folder->openForReading("inner");
	REQUIRE(inner.has_value());
	::close(inner->fd);

	CHECK(folder->openForReading("absolute").error().detail == "it leads outside the folder");
	CHECK(folder->openForReading("out").error().detail == "it leads outside the folder");
	CHECK(folder->openForReading("../outside.flac").error().detail == "it leads outside the folder");
	CHECK(folder->openForReading("missing.flac").error().detail == std::strerror(ENOENT));
	CHECK(folder->openForReading("fifo").error().detail == "not a regular file or a folder");
}

TEST_CASE("fileNamesIn() lists the regular files directly in a folder beneath, and refuses one out", "[folder]") {
	TempFolder dir{"names-in"};
	const auto path = dir.path() / "media";
	auto folder = ConfinedFolder::open(path);
	REQUIRE(folder.has_value());
	std::filesystem::create_directories(path / "album" / "disc2");
	write(path / "album" / "01.flac", "a");
	write(path / "album" / "02.mp3", "b");
	std::filesystem::create_symlink(path / "album" / "01.flac", path / "album" / "link.flac");
	std::filesystem::create_directory(dir.path() / "elsewhere");
	std::filesystem::create_symlink(dir.path() / "elsewhere", path / "away");

	auto names = folder->fileNamesIn("album");
	REQUIRE(names.has_value());
	std::ranges::sort(*names);
	CHECK(*names == std::vector<std::string>{"01.flac", "02.mp3"});
	CHECK(folder->fileNamesIn("away").error().detail == "it leads outside the folder");
	CHECK(folder->fileNamesIn("album/01.flac").error().detail == std::strerror(ENOTDIR));
}
