// What shairport-sync reports through its feed, and the loop that acts on it (docs/node-types.md#airplay): the feed's
// items parsed, its listings announced through ear_mdns, both written as the type's status and events
// (docs/node-types.md#airplays-status-and-events). Private to the type and its tests.
#pragma once
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "airplay_spec.hpp"
#include "ear/core/loop.hpp"
#include "ear/core/report.hpp"
#include "ear/mdns/advertiser.hpp"

namespace ear::nodes::airplay {

/// One item of shairport-sync's metadata feed: its type and code (four characters each, as big-endian numbers) and its
/// data, base64-decoded.
struct Report {
	std::uint32_t type;
	std::uint32_t code;
	std::string data;
	friend bool operator==(const Report&, const Report&) = default;
};

/// The items the node reads ('ssnc', shairport-sync's own): its listing ('svrg', from the "metadata" mDNS backend), and
/// a session's start and end ('pbeg', 'pend').
inline constexpr std::uint32_t ssnc = 0x73736e63, svrg = 0x73767267, pbeg = 0x70626567, pend = 0x70656e64;
/// The longest item kept, from its "<item>" to its "</item>": a longer one (cover art) is dropped.
inline constexpr std::size_t maxItemBytes = 65'536;

/// shairport-sync's metadata feed, read incrementally: each item is
/// `<item><type>%x</type><code>%x</code><length>%u</length>`, then optionally
/// `\n<data encoding="base64">\n<base64></data>`, then `</item>\n`. Chunks may split it anywhere. An item past
/// maxItemBytes, or one that does not parse, is dropped up to the next "<item>" and counted; anything else between
/// items but whitespace is skipped the same way.
class ReportParser {
public:
	/// Every item `bytes` completes, in order.
	std::vector<Report> feed(std::string_view bytes);
	/// How many items, or runs of garbage, were dropped so far.
	std::uint64_t dropped() const noexcept { return dropped_; }

private:
	std::string pending_;   // what was fed and not yet parsed: from an "<item>", or the start of one
	bool skipping_ = false; // dropping up to the next "<item>"
	std::uint64_t dropped_ = 0;
};

/// The two services shairport-sync lists: AirPlay 1's and 2's _raop._tcp, and AirPlay 2's _airplay._tcp.
inline constexpr std::string_view raopService = "_raop._tcp", airplayService = "_airplay._tcp";

/// The listing an 'svrg' item describes (its lines `service=`, `name=`, `port=`, then a `txt=` per record), on host
/// label `host`. Error, in words: a missing line, a port that is not 1 to 65535, what listingRefused refuses, or a
/// service that is neither raopService nor airplayService (each has its own status field).
std::expected<mdns::Listing, std::string> listingOf(std::string_view svrgData, std::string_view host);

/// The report loop's state: the feed's items in order, on the node's strand. It keeps one listing per service (AirPlay
/// 2 lists _raop._tcp and _airplay._tcp): the first listing of a service opens that service's own advertiser, turned
/// whenever its descriptor is readable, writing rtspPort and the service's instance field once it announced (raising
/// renamed first when a clash renamed it); a later listing of the service's instance shairport-sync asked for (never
/// the published name) updates its TXT records, one of another instance replaces it, the field "" until it is
/// announced. A failure to advertise raises advertise-failed. Sessions are the session field, never the node's state.
class Reports {
public:
	Reports(ear::Report<spec> report, Loop& loop, std::string host);
	/// Every watch, then every advertiser, whose destructor is its listing's goodbye: at teardown step 4, once
	/// shairport-sync was reaped.
	~Reports();
	void onFeed(std::string_view bytes);
	Reports(const Reports&) = delete;
	Reports& operator=(const Reports&) = delete;

private:
	/// One service's listing.
	struct Listed {
		mdns::Listing asked; // the listing shairport-sync asked for, before any rename
		std::unique_ptr<mdns::Advertiser> advertiser;
		std::unique_ptr<Timer> watch; // readable: the advertiser has work (a datagram, or a step of probing due)
	};
	void onListing(std::string_view data);
	void onTurn(const std::string& service);
	/// `service`'s instance field (raopInstance or airplayInstance) now `instance`.
	void instanceIs(std::string_view service, std::string_view instance) const;
	ear::Report<spec> report_;
	Loop& loop_;
	std::string host_;
	ReportParser parser_;
	std::map<std::string, Listed, std::less<>> listed_; // by service
};

} // namespace ear::nodes::airplay
