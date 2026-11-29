// A type's meters (docs/writing-a-node-type.md#meters; docs/architecture.md#the-realtime-channels): io.meter's fold and
// its clamp, the type harness's meter<m>() and its check that every meter is written every block, through the harness
// over a real NodeHost; and, on the configuration's realtime channels with the erased code itself, the fold handed
// over and cleared by takeMeters, carried on by a code swapped in, and cleared by a drive's snap.
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/core/realtime_channels.hpp"
#include "ear/testing/type_harness.hpp"

namespace meters_test {

using namespace ear;

inline constexpr auto out = bank::output<"out">;
inline constexpr auto reduction = meter::reduction<"reduction">(40.0).help("the most gain reduction of the window");
inline constexpr auto open = meter::light<"open">().help("whether it opened in the window");
inline constexpr TypeSpec spec{
	.settings = SettingsTable<>{"meterer"}, .banks = Banks<out>{}, .meters = MeterTable<reduction, open>{}};

/// What the next block writes: the test sets them between blocks.
inline double nextReduction = 0.0;
inline bool nextOpen = false;
inline bool writeOpen = true;

struct Code {
	void process(Io<spec> io, const GraphCycle&) noexcept {
		for (const auto member : io[out]) std::ranges::fill(member, 0.0F);
		io.meter<reduction>(nextReduction);
		if (writeOpen) io.meter<open>(nextOpen);
	}
};
struct Meterer {
	static Members<spec> ports(const CheckedOf<spec>&) { return {out(members("1"))}; }
	Configured configure(CreateOf<spec>& cx, const CheckedOf<spec>&) { return cx.applied(Code{}); }
};
using Harness = testing::TypeHarness<spec, Meterer>;

void running(Harness& h) {
	nextReduction = 0.0;
	nextOpen = false;
	writeOpen = true;
	REQUIRE_FALSE(h.parse(NodeSettings::object()));
	h.add();
	h.blockReady();
	REQUIRE(h.phase() == "running");
	static_cast<void>(h.meter<reduction>());
	static_cast<void>(h.meter<open>());
}

/// One block of `reductionDb` and `on`.
void block(Harness& h, double reductionDb, bool on = false) {
	nextReduction = reductionDb;
	nextOpen = on;
	h.process(256);
}

/// The erased code itself on channels of the spec's shape (no field, trigger or live member; two meters), bound to
/// one output as NodeHost binds it.
struct Bare {
	Bare() : channels({}, nullptr, 0, {}, 2) {}
	std::unique_ptr<AudioCode> code() {
		std::unique_ptr<AudioCode> made = eraseSpecCode(Code{});
		static_cast<spec_detail::BankBoundCode&>(*made).bind(ports, &channels, {});
		made->prepare(AudioFormat{SampleRate::fixed<48000>(), 256});
		return made;
	}
	void run(AudioCode& code, double reductionDb, bool on) {
		nextReduction = reductionDb;
		nextOpen = on;
		writeOpen = true;
		const std::array<std::span<float>, 1> outs{std::span<float>(buffer)};
		code.process({}, outs, 256, GraphCycle{});
	}
	std::array<MeterReading, 2> take(AudioCode& code) {
		std::array<MeterReading, 2> readings{};
		code.takeMeters(readings);
		return readings;
	}
	Ports ports{{{Direction::output, "out", {"1"}}}};
	RealtimeChannels channels;
	std::vector<float> buffer = std::vector<float>(256);
};

} // namespace meters_test

using namespace meters_test;

TEST_CASE("A reduction reads the largest of its window, a light on when it was on in any block", "[meters]") {
	Harness h;
	running(h);
	block(h, 3.0);
	block(h, 7.5, true);
	block(h, 2.0);
	CHECK(h.meter<reduction>() == 7.5);
	CHECK(h.meter<open>() == true);
	// Read since the last read: nothing folded yet, then only what came after.
	CHECK_FALSE(h.meter<reduction>());
	CHECK_FALSE(h.meter<open>());
	block(h, 1.0);
	block(h, 0.5);
	CHECK(h.meter<reduction>() == 1.0);
	CHECK(h.meter<open>() == false);
}

TEST_CASE("io.meter clamps a reduction outside its range before it folds, in either order with a finite one",
          "[meters]") {
	Harness h;
	running(h);
	const double nan = std::numeric_limits<double>::quiet_NaN();
	const double inf = std::numeric_limits<double>::infinity();
	for (const double broken : {nan, inf, -inf, 55.0}) {
		CAPTURE(broken);
		block(h, broken);
		CHECK(h.meter<reduction>() == 40.0);
		block(h, broken);
		block(h, 5.0);
		CHECK(h.meter<reduction>() == 40.0);
		block(h, 5.0);
		block(h, broken);
		CHECK(h.meter<reduction>() == 40.0);
	}
	block(h, -3.0);
	CHECK(h.meter<reduction>() == 0.0);
	block(h, -3.0);
	block(h, 2.0);
	CHECK(h.meter<reduction>() == 2.0);
	block(h, 2.0);
	block(h, -3.0);
	CHECK(h.meter<reduction>() == 2.0);
	CHECK(h.health().state == NodeState::running);
}

TEST_CASE("The harness fails a block that left a meter unwritten", "[meters]") {
	Harness h;
	running(h);
	writeOpen = false;
	CHECK_THROWS_WITH(h.process(256), Catch::Contains("left meter open unwritten"));
	writeOpen = true;
	CHECK_NOTHROW(h.process(256));
}

TEST_CASE("takeMeters hands over each fold and clears it with its written bit", "[meters][realtime]") {
	Bare bare;
	const auto code = bare.code();
	bare.run(*code, 6.0, true);
	auto taken = bare.take(*code);
	CHECK(taken[0].reading);
	CHECK(taken[0].value == 6.0F);
	CHECK(taken[1].reading);
	CHECK(taken[1].value == 1.0F);
	taken = bare.take(*code);
	CHECK_FALSE(taken[0].reading);
	CHECK_FALSE(taken[1].reading);
}

TEST_CASE("A code swapped in during a window carries the fold on", "[meters][realtime]") {
	Bare bare;
	const auto first = bare.code();
	bare.run(*first, 9.0, true);
	// A change in place swaps a new code in, bound to the same channels: no snap.
	const auto second = bare.code();
	bare.run(*second, 1.0, false);
	const auto taken = bare.take(*second);
	CHECK(taken[0].value == 9.0F);
	CHECK(taken[1].value == 1.0F);
}

TEST_CASE("A drive's snap clears a fold written before it, so the first window after a start reads only its blocks",
          "[meters][realtime]") {
	Bare bare;
	const auto code = bare.code();
	bare.channels.snapLive(); // the first drive
	bare.run(*code, 0.0, false);
	static_cast<void>(bare.take(*code));
	// Part of a window, then a stop: the open light and 9 dB were folded and never taken.
	bare.run(*code, 9.0, true);
	bare.channels.snapLive(); // the start's drive
	bare.run(*code, 2.0, false);
	const auto taken = bare.take(*code);
	CHECK(taken[0].value == 2.0F);
	CHECK(taken[1].reading);
	CHECK(taken[1].value == 0.0F);
}
