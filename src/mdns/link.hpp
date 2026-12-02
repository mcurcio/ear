// The link an Advertiser announces on (docs/node-types.md#mdns): the interface the kernel routes the mDNS group
// through, or the one ear's --mdns-interface names, each read when an advertiser opens. Private to ear_mdns:
// advertiser.cpp opens its socket on one, and ear_mdns_tests test linkNamed with no socket.
#pragma once
#include <expected>
#include <string>
#include <string_view>

#include <ifaddrs.h>
#include <netinet/in.h>
namespace ear::mdns {

/// Where a socket announces and what it hears: `address` (the A record's), the `netmask` of its subnet (onLink's), and
/// `index`, the interface's; 0 when the kernel's route chose it, and then a datagram is heard whichever interface it
/// arrived on, as before an interface could be named.
struct Link {
	in_addr address{};
	in_addr netmask{};
	unsigned index = 0;
};

/// The link named `name`, whose interface index is `index` (0: no interface has that name), from `interfaces`
/// (getifaddrs's list): its first IPv4 address and that address's netmask. Error, in words: "no interface is named
/// <name>", "<name> has no IPv4 address".
std::expected<Link, std::string> linkNamed(std::string_view name, unsigned index, const ifaddrs* interfaces);

/// The link of the interface named `name`, read from the kernel now: linkNamed over getifaddrs and if_nametoindex.
std::expected<Link, std::string> readLinkNamed(const std::string& name);

/// The link the kernel routes 224.0.0.251 through, read from the kernel now: the address it would send to the group
/// from, and that address's netmask (a host's own /32 when no interface says), index 0.
std::expected<Link, std::string> readRoutedLink();

/// The link an advertiser opened now takes: the interface announceOn named, read now, else the routed one.
std::expected<Link, std::string> readLink();

} // namespace ear::mdns
