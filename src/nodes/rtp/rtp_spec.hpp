// The "rtp" node type's spec and class (docs/node-types.md#rtp; docs/writing-a-node-type.md#the-class): private to the
// type, shared by rtp.cpp and its tests, which run it through ear::testing::TypeHarness<spec, Rtp> by the same bank
// handles. In the type's own named namespace, never an unnamed one (type_spec.hpp says why). The framework joins the
// receiver's channels to the inside bank "from_rtp" and passes them straight through to the outputs "stream.1"..: the
// type writes no audio code. Every setting is checked by the table, so nothing reaches PipeWire unparsed: the address
// is an RtpAddress, the format a closed enum, every number ranged.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "ear/core/lifecycle.hpp"

namespace ear::nodes::rtp {

/// The receive buffer when the settings name none: about 100 ms. The one home of this
/// default; the framework always passes the value on.
inline constexpr std::uint32_t defaultLatencyMs = 100;

/// The one home of the formats' names.
inline std::optional<RtpEncoding> encodingOf(std::string_view format) {
	if (format == "L16") return RtpEncoding::l16;
	if (format == "L24") return RtpEncoding::l24;
	return std::nullopt;
}

inline constexpr auto addressRow =
	setting::required("address",
                      setting::text<RtpAddress::parse>(
						  R"("0.0.0.0" or an IPv4 multicast group (224.0.0.0-239.255.255.255), as a dotted quad)",
						  {.pattern = R"(^[0-9]{1,3}(\.[0-9]{1,3}){3}$)", .maxLength = 15}))
		.inPlace();
// Every key but channels changes in place (docs/node-types.md#rtp): channels makes the ports.
inline constexpr auto portRow = setting::required("port", setting::number(1, 65535)).inPlace();
/// The formats' names as a control offers them: encodingOf's, in its order.
inline constexpr std::array<std::string_view, 2> formatNames{"L16", "L24"};
inline constexpr auto formatRow =
	setting::required("format", setting::text<encodingOf>(R"("L16" or "L24")", {.values = formatNames})).inPlace();
inline constexpr auto channelsRow = setting::required("channels", setting::number(1, 64))
                                        .shapesPorts()
                                        .restarts("a companion on a resized bank cannot be replaced in place yet");
// Absent: the graph's frequency (receiverFor below).
inline constexpr auto rateRow =
	setting::optional("rate", setting::rate(SampleRate::fixed<8'000>(), SampleRate::fixed<192'000>()))
		.defaultFrom(setting::DefaultFrom::graphFrequency)
		.inPlace();
inline constexpr auto latencyRow =
	setting::defaulted("latencyMs", setting::number(1, 1000, "milliseconds"), defaultLatencyMs).inPlace();
inline constexpr auto stream = bank::output<"stream">;
inline constexpr auto fromRtp = bank::insideInput<"from_rtp">;
/// Whether packets arrive: the receiver's own word (docs/node-types.md#rtp), copied by the framework. Status, never
/// health: a node with no sender is running and silent.
inline constexpr auto receiving = status::flag<"receiving">(writer::companion(fromRtp, CompanionFact::receiving))
                                      .display(Display::box)
                                      .help("packets arrive from a sender");
inline constexpr TypeSpec spec{
	.settings = SettingsTable<addressRow, portRow, formatRow, channelsRow, rateRow, latencyRow>{"rtp"},
	.banks = Banks<stream, fromRtp>{},
	.status = StatusTable<receiving>{}};
using Checked = CheckedOf<spec>;

struct Rtp {
	static Members<spec> ports(const Checked& s) {
		return {stream(members(s.get<channelsRow>())), fromRtp(members(s.get<channelsRow>()))};
	}

	/// The receiver the settings ask for. The receive buffer's latency reaches `stream` through the pass-through: the
	/// framework puts the receiver's latencyMs beyond from_rtp (docs/writing-a-node-type.md#engine-companions). The
	/// sender's rate is its own (the row reads a rate), the graph's when the file gives none.
	static RtpReceiverShape receiverFor(const Checked& s, AudioFormat format) {
		const std::optional<SampleRate> sender = s.get<rateRow>();
		return RtpReceiverShape{.address = s.get<addressRow>(),
		                        .port = static_cast<std::uint16_t>(s.get<portRow>()),
		                        .encoding = s.get<formatRow>(),
		                        .rate = sender.value_or(format.rate),
		                        .latencyMs = s.get<latencyRow>()};
	}

	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		cx.attach(fromRtp, receiverFor(s, cx.format()));
		return cx.applied(passThrough(bankPair(fromRtp, stream)));
	}

	/// A change of anything but channels: the receiver replaced, `stream` held silent until the new one runs
	/// (docs/node-types.md#rtp). The pass-through stays; the new receiver's latencyMs is carried from the commit point.
	Changed configure(ChangeOf<spec>& cx, const Checked&, const Checked& now) {
		cx.hold(stream);
		cx.attach(fromRtp, receiverFor(now, cx.format()));
		return cx.applied();
	}
};

} // namespace ear::nodes::rtp
