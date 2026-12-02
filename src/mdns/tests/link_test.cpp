// The link an advertiser announces on (docs/node-types.md#mdns): which interface a name picks, from a list as getifaddrs
// gives it, and what a name that cannot be used is refused with, at boot (announceOn) as when a node opens.
#include <string>

#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "catch2/catch.hpp"
#include "ear/mdns/advertiser.hpp"
#include "link.hpp"

using ear::mdns::announceOn;
using ear::mdns::Link;
using ear::mdns::linkNamed;

namespace {

sockaddr_in ipv4(const char* text) {
	sockaddr_in address{};
	address.sin_family = AF_INET;
	REQUIRE(inet_pton(AF_INET, text, &address.sin_addr) == 1);
	return address;
}

std::string text(in_addr address) {
	char buffer[INET_ADDRSTRLEN] = {};
	REQUIRE(inet_ntop(AF_INET, &address, buffer, sizeof buffer) != nullptr);
	return buffer;
}

} // namespace

TEST_CASE("A named interface's link is its first IPv4 address and that address's netmask", "[mdns][link]") {
	sockaddr_in6 v6{};
	v6.sin6_family = AF_INET6;
	sockaddr packet{};
	packet.sa_family = AF_PACKET;
	sockaddr_in otherAddress = ipv4("192.168.1.10");
	sockaddr_in otherMask = ipv4("255.255.255.0");
	sockaddr_in firstAddress = ipv4("10.10.0.7");
	sockaddr_in firstMask = ipv4("255.255.0.0");
	sockaddr_in secondAddress = ipv4("10.20.0.7");
	sockaddr_in secondMask = ipv4("255.255.255.0");
	// getifaddrs's order: a link-layer entry, the IPv6 address before the IPv4 ones, another interface between.
	char eth0[] = "eth0";
	char net1[] = "net1";
	ifaddrs second{.ifa_next = nullptr,
	               .ifa_name = net1,
	               .ifa_flags = 0,
	               .ifa_addr = reinterpret_cast<sockaddr*>(&secondAddress),
	               .ifa_netmask = reinterpret_cast<sockaddr*>(&secondMask),
	               .ifa_ifu = {},
	               .ifa_data = nullptr};
	ifaddrs first{.ifa_next = &second,
	              .ifa_name = net1,
	              .ifa_flags = 0,
	              .ifa_addr = reinterpret_cast<sockaddr*>(&firstAddress),
	              .ifa_netmask = reinterpret_cast<sockaddr*>(&firstMask),
	              .ifa_ifu = {},
	              .ifa_data = nullptr};
	ifaddrs other{.ifa_next = &first,
	              .ifa_name = eth0,
	              .ifa_flags = 0,
	              .ifa_addr = reinterpret_cast<sockaddr*>(&otherAddress),
	              .ifa_netmask = reinterpret_cast<sockaddr*>(&otherMask),
	              .ifa_ifu = {},
	              .ifa_data = nullptr};
	ifaddrs sixth{.ifa_next = &other,
	              .ifa_name = net1,
	              .ifa_flags = 0,
	              .ifa_addr = reinterpret_cast<sockaddr*>(&v6),
	              .ifa_netmask = nullptr,
	              .ifa_ifu = {},
	              .ifa_data = nullptr};
	ifaddrs link{.ifa_next = &sixth,
	             .ifa_name = net1,
	             .ifa_flags = 0,
	             .ifa_addr = &packet,
	             .ifa_netmask = nullptr,
	             .ifa_ifu = {},
	             .ifa_data = nullptr};

	const auto named = linkNamed("net1", 4, &link);
	REQUIRE(named);
	CHECK(text(named->address) == "10.10.0.7");
	CHECK(text(named->netmask) == "255.255.0.0");
	CHECK(named->index == 4);

	SECTION("an interface with no IPv4 address is refused, naming it") {
		second.ifa_next = nullptr;
		other.ifa_next = nullptr; // net1 keeps only its link-layer entry and its IPv6 address
		const auto none = linkNamed("net1", 4, &link);
		REQUIRE_FALSE(none);
		CHECK(none.error() == "net1 has no IPv4 address");
	}
	SECTION("a name no interface has is refused, naming it") {
		const auto none = linkNamed("net9", 0, &link);
		REQUIRE_FALSE(none);
		CHECK(none.error() == "no interface is named net9");
	}
}

TEST_CASE("announceOn takes an interface the kernel has, and refuses one it has not got, naming it, changing nothing",
          "[mdns][link]") {
	// Routed until a name is given, and again after the test, whatever it ends with.
	struct Routed {
		Routed() { REQUIRE(announceOn(std::nullopt)); }
		~Routed() { (void)announceOn(std::nullopt); }
	} routed;
	const auto before = ear::mdns::readLink();
	const auto byRoute = ear::mdns::readRoutedLink();
	REQUIRE(before);
	REQUIRE(byRoute);
	CHECK(before->index == 0);
	CHECK(before->address.s_addr == byRoute->address.s_addr);

	// lo is on every Linux host, with 127.0.0.1/8.
	REQUIRE(announceOn("lo"));
	const auto onLo = ear::mdns::readLink();
	REQUIRE(onLo);
	CHECK(text(onLo->address) == "127.0.0.1");
	CHECK(text(onLo->netmask) == "255.0.0.0");
	CHECK(onLo->index == ::if_nametoindex("lo"));

	REQUIRE(::if_nametoindex("ear-none0") == 0);
	const auto refused = announceOn("ear-none0");
	REQUIRE_FALSE(refused);
	CHECK(refused.error() == "no interface is named ear-none0");
	const auto after = ear::mdns::readLink();
	REQUIRE(after);
	CHECK(after->index == onLo->index);
	CHECK(after->address.s_addr == onLo->address.s_addr);
}
