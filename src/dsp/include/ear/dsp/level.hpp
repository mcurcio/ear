// dB and factor conversion, for every type that turns a row in dB into a gain or a gain into a reading
// (docs/architecture.md#packages). Realtime-safe: no allocation, no lock, noexcept.
#pragma once
#include <cmath>
#include <limits>

namespace ear::dsp {

/// 10^(dB / 20), as 2^(dB × log2(10) / 20): 0 dB is exactly 1.
inline float dbToFactor(float db) noexcept { return std::exp2(db * 0.16609640474F); }

/// dbToFactor, but exact zeros at or below `silenceDb`: a row whose minimum is silence (`minIsSilence`,
/// docs/writing-a-node-type.md#decimal-rows) plays nothing there, never 10^(minimum / 20).
inline float dbToFactorOrSilence(float db, float silenceDb) noexcept { return db <= silenceDb ? 0.0F : dbToFactor(db); }

/// 20 × log10(|factor|): a gain as dB, minus infinity for 0.
inline float factorToDb(float factor) noexcept {
	const float magnitude = std::abs(factor);
	if (magnitude == 0.0F) return -std::numeric_limits<float>::infinity();
	return 20.0F * std::log10(magnitude);
}

} // namespace ear::dsp
