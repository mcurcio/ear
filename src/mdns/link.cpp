#include "link.hpp"

#include "ear/mdns/advertiser.hpp"

#include <cerrno>
#include <mutex>
#include <optional>
#include <system_error>
#include <utility>

#include <arpa/inet.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>

namespace ear::mdns {
namespace {

constexpr std::uint16_t mdnsPort = 5353;
constexpr const char* mdnsGroup = "224.0.0.251";

std::string lastError() { return std::system_category().message(errno); }

/// The interface announceOn named, if any: set at boot, before any node opens an advertiser, and read by each open on
/// whichever loop keeps it.
struct Named {
	std::mutex lock;
	std::optional<std::string> name;
};
Named& named() {
	static Named one;
	return one;
}

/// The netmask of the interface holding `address`; a host's own /32 when none says.
in_addr netmaskOf(in_addr address) noexcept {
	in_addr mask{};
	mask.s_addr = INADDR_NONE;
	ifaddrs* interfaces = nullptr;
	if (::getifaddrs(&interfaces) != 0) return mask;
	for (const ifaddrs* each = interfaces; each != nullptr; each = each->ifa_next) {
		if (each->ifa_addr == nullptr || each->ifa_netmask == nullptr || each->ifa_addr->sa_family != AF_INET) continue;
		if (reinterpret_cast<const sockaddr_in*>(each->ifa_addr)->sin_addr.s_addr != address.s_addr) continue;
		mask = reinterpret_cast<const sockaddr_in*>(each->ifa_netmask)->sin_addr;
		break;
	}
	::freeifaddrs(interfaces);
	return mask;
}

} // namespace

std::expected<Link, std::string> linkNamed(std::string_view name, unsigned index, const ifaddrs* interfaces) {
	if (index == 0) return std::unexpected("no interface is named " + std::string(name));
	for (const ifaddrs* each = interfaces; each != nullptr; each = each->ifa_next) {
		if (each->ifa_name == nullptr || name != each->ifa_name) continue;
		if (each->ifa_addr == nullptr || each->ifa_addr->sa_family != AF_INET) continue;
		Link link{
			.address = reinterpret_cast<const sockaddr_in*>(each->ifa_addr)->sin_addr, .netmask = {}, .index = index};
		link.netmask.s_addr = INADDR_NONE;
		if (each->ifa_netmask != nullptr)
			link.netmask = reinterpret_cast<const sockaddr_in*>(each->ifa_netmask)->sin_addr;
		return link;
	}
	return std::unexpected(std::string(name) + " has no IPv4 address");
}

std::expected<Link, std::string> readLinkNamed(const std::string& name) {
	ifaddrs* interfaces = nullptr;
	if (::getifaddrs(&interfaces) != 0) return std::unexpected("cannot list the interfaces: " + lastError());
	auto link = linkNamed(name, ::if_nametoindex(name.c_str()), interfaces);
	::freeifaddrs(interfaces);
	return link;
}

/// The address the kernel would send to the mDNS group from: a connected datagram socket sends nothing.
std::expected<Link, std::string> readRoutedLink() {
	const int probe = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (probe < 0) return std::unexpected("cannot open a socket: " + lastError());
	sockaddr_in group{};
	group.sin_family = AF_INET;
	group.sin_port = htons(mdnsPort);
	::inet_pton(AF_INET, mdnsGroup, &group.sin_addr);
	sockaddr_in local{};
	socklen_t length = sizeof local;
	const bool found = ::connect(probe, reinterpret_cast<const sockaddr*>(&group), sizeof group) == 0 &&
	                   ::getsockname(probe, reinterpret_cast<sockaddr*>(&local), &length) == 0;
	const std::string why = found ? "" : lastError();
	::close(probe);
	if (!found) return std::unexpected(std::string("no route to ") + mdnsGroup + ": " + why);
	return Link{.address = local.sin_addr, .netmask = netmaskOf(local.sin_addr), .index = 0};
}

std::expected<Link, std::string> readLink() {
	std::optional<std::string> name;
	{
		Named& chosen = named();
		const std::scoped_lock held(chosen.lock);
		name = chosen.name;
	}
	return name ? readLinkNamed(*name) : readRoutedLink();
}

std::expected<void, std::string> announceOn(std::optional<std::string> interfaceName) {
	if (interfaceName) {
		if (auto link = readLinkNamed(*interfaceName); !link) return std::unexpected(std::move(link.error()));
	}
	Named& chosen = named();
	const std::scoped_lock held(chosen.lock);
	chosen.name = std::move(interfaceName);
	return {};
}

} // namespace ear::mdns
