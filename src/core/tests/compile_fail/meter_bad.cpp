// What must not compile about a type's meters (ear/core/meter_spec.hpp, Io::meter in ear/core/type_spec.hpp;
// docs/writing-a-node-type.md#meters). src/core/CMakeLists.txt registers one CTest test per case, each with the reason
// it must be refused. With no case defined this is the control, and it must compile: what the cases break is only
// what they name.
#include <algorithm>
#include <memory>

#define EAR_NODE_TYPE_NAME "probe" // as ear_node_type() gives a type's library: the table is named for its folder
#include "ear/core/lifecycle.hpp"

namespace meter_bad {

using namespace ear;

constexpr SettingsTable<> table{"probe"};
constexpr auto in = bank::input<"in">;
constexpr auto out = bank::output<"out">;
constexpr auto reduction = meter::reduction<"reduction">(40.0).help("the most gain reduction");
constexpr auto open = meter::light<"open">().help("whether it opened");
#ifdef EAR_CASE_meter_max_out_of_range
// A reduction's max is 1 to 120 dB.
constexpr auto deep = meter::reduction<"deep">(150.0).help("too deep");
#endif
#ifdef EAR_CASE_meter_name_not_camel
constexpr auto badName = meter::light<"Open-Now">().help("a name a client cannot key by");
#endif
#ifdef EAR_CASE_meter_without_help
constexpr auto bare = meter::light<"bare">();
constexpr MeterTable<reduction, bare> unhelped{};
#endif
#ifdef EAR_CASE_meters_one_name
constexpr auto again = meter::light<"open">().help("the same name again");
constexpr MeterTable<open, again> twice{};
#endif
#ifdef EAR_CASE_meters_over_eight
constexpr auto m1 = meter::light<"m1">().help("one");
constexpr auto m2 = meter::light<"m2">().help("two");
constexpr auto m3 = meter::light<"m3">().help("three");
constexpr auto m4 = meter::light<"m4">().help("four");
constexpr auto m5 = meter::light<"m5">().help("five");
constexpr auto m6 = meter::light<"m6">().help("six");
constexpr auto m7 = meter::light<"m7">().help("seven");
constexpr auto m8 = meter::light<"m8">().help("eight");
constexpr auto m9 = meter::light<"m9">().help("nine");
constexpr MeterTable<m1, m2, m3, m4, m5, m6, m7, m8, m9> nine{};
#endif
constexpr TypeSpec spec{.settings = table, .banks = Banks<in, out>{}, .meters = MeterTable<reduction, open>{}};

// Another spec's own meter, of the same name.
constexpr SettingsTable<> otherTable{"other"};
constexpr auto otherOpen = meter::light<"open">().help("whether it opened");
constexpr TypeSpec otherSpec{.settings = otherTable, .banks = Banks<out>{}, .meters = MeterTable<otherOpen>{}};

struct Code {
	void process(Io<spec> io, const GraphCycle&) noexcept {
		for (const auto member : io[out]) std::ranges::fill(member, 0.0F);
		io.meter<reduction>(3.5);
		io.meter<open>(true);
#ifdef EAR_CASE_meter_not_in_spec
		io.meter<otherOpen>(true);
#endif
#ifdef EAR_CASE_light_given_number
		// A light is on or off.
		io.meter<open>(1);
#endif
#ifdef EAR_CASE_reduction_given_bool
		io.meter<reduction>(true);
#endif
	}
};

struct Probe {
	static Members<spec> ports(const CheckedOf<spec>&) { return {in(members(1)), out(members(1))}; }
	Configured configure(CreateOf<spec>& cx, const CheckedOf<spec>&) {
#ifdef EAR_CASE_pass_through_with_meters
		// A pass-through never calls io.meter: its meters would read "no reading" forever.
		return cx.applied(passThrough(bankPair(in, out)));
#else
		return cx.applied(Code{});
#endif
	}
};

std::unique_ptr<const NodeType> probe() { return makeNodeType<spec, Probe>(); }

} // namespace meter_bad
