// What a type's meters are, as the framework reads them (docs/writing-a-node-type.md#meters): the declarations
// meter_spec.hpp's makers fill in, which NodeType's schema, the port block and the control port read, and one window's
// reading of a meter. Only the standard library, so node_type.hpp and levels.hpp can name them.
#pragma once
#include <string_view>
namespace ear {
/// A meter's kind (docs/writing-a-node-type.md#meters): a gain reduction in dB from 0 to its max, the window's largest;
/// or a light, on when it was on in any block of the window.
enum class MeterKind { reduction, light };
std::string_view meterKindName(MeterKind kind) noexcept; // "reduction" | "light"
/// One meter of a type, as its spec's MeterTable declares it. Views static storage (the spec's).
struct MeterDeclaration {
	std::string_view name;
	MeterKind kind = MeterKind::reduction;
	std::string_view help;
	double max = 0.0; // a reduction's full scale in dB, 1 to 120; 0 for a light
};
/// One meter over one window: whether a code wrote it in the window, and the fold of what it wrote, from 0 to the
/// meter's max (a light 0 or 1).
struct MeterReading {
	float value = 0.0F;
	bool reading = false;
};
} // namespace ear
