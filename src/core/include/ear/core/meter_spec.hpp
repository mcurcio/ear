// What a node type declares about its meters (docs/writing-a-node-type.md#meters): each a compile-time constant in the
// type's named namespace, made by meter::reduction or meter::light and listed in its TypeSpec's `.meters`
// (MeterTable). Io<spec>::meter (type_spec.hpp) writes them on the realtime thread.
//
// Pure: nothing but the standard library and ear_core.
#pragma once
#include <array>
#include <cstddef>
#include <string_view>
#include <type_traits>
#include "ear/core/meter_declarations.hpp"
#include "ear/core/settings_table.hpp" // linkage::named
#include "ear/core/status_spec.hpp"    // spec_detail::Name, validFieldName, uniqueViews, referenceIndex
namespace ear {
namespace meter {
/// One meter, made only by meter::reduction and meter::light.
template <MeterKind K> class Meter {
public:
	static constexpr MeterKind kind = K;
	/// What the code writes per block: a reduction in dB, or whether the light was on.
	using Value = std::conditional_t<K == MeterKind::reduction, double, bool>;
	constexpr const MeterDeclaration& declaration() const noexcept { return declared_; }
	consteval Meter help(std::string_view line) const {
		if (line.empty()) throw "a meter's help is a line, never empty";
		Meter marked = *this;
		marked.declared_.help = line;
		return marked;
	}

private:
	explicit consteval Meter(MeterDeclaration declared) : declared_(declared) {}
	MeterDeclaration declared_;
	template <spec_detail::Name N> friend consteval Meter<MeterKind::reduction> reduction(double maxDb);
	template <spec_detail::Name N> friend consteval Meter<MeterKind::light> light();
};
template <class T> inline constexpr bool isMeter = false;
template <MeterKind K> inline constexpr bool isMeter<Meter<K>> = true;

/// A gain reduction in dB, from 0 to `maxDb` (1 to 120): the window reads the largest the code wrote.
template <spec_detail::Name N> consteval Meter<MeterKind::reduction> reduction(double maxDb) {
	static_assert(spec_detail::validFieldName(N.view()), "a meter's name is camelCase");
	if (!(maxDb >= 1.0 && maxDb <= 120.0)) throw "a reduction meter's max is 1 to 120 dB";
	return Meter<MeterKind::reduction>(
		MeterDeclaration{.name = N.view(), .kind = MeterKind::reduction, .help = {}, .max = maxDb});
}
/// A light: the window reads on when it was on in any block.
template <spec_detail::Name N> consteval Meter<MeterKind::light> light() {
	static_assert(spec_detail::validFieldName(N.view()), "a meter's name is camelCase");
	return Meter<MeterKind::light>(
		MeterDeclaration{.name = N.view(), .kind = MeterKind::light, .help = {}, .max = 0.0});
}
} // namespace meter

/// The most meters a type declares.
inline constexpr std::size_t metersMost = 8;

/// A spec's meters (TypeSpec's `.meters`), in declaration order: at most 8, unique names, each with its help and in a
/// named namespace.
template <const auto&... Meters>
	requires(meter::isMeter<std::remove_cvref_t<decltype(Meters)>> && ...)
struct MeterTable {
	static_assert((linkage::named<Meters> && ...),
	              "a type's meters are declared in a named namespace, never an unnamed one");
	static constexpr std::size_t count = sizeof...(Meters);
	static_assert(count <= metersMost, "a type has at most 8 meters");
	static_assert(spec_detail::uniqueViews(std::array<std::string_view, count>{Meters.declaration().name...}),
	              "a type's meters have unique names");
	static_assert((!Meters.declaration().help.empty() && ...), "every meter has its help line");
	template <const auto& Meter> static constexpr bool has =
		((static_cast<const void*>(&Meter) == static_cast<const void*>(&Meters)) || ...);
	template <const auto& Meter> static constexpr std::size_t indexOf = spec_detail::referenceIndex<Meter, Meters...>();
	static constexpr std::array<MeterDeclaration, count> declared{Meters.declaration()...};
};
template <class T> inline constexpr bool isMeterTable = false;
template <const auto&... Meters> inline constexpr bool isMeterTable<MeterTable<Meters...>> = true;
} // namespace ear
