// dB and factor conversion (ear/dsp/level.hpp).
#include <cmath>
#include <limits>

#include "catch2/catch.hpp"
#include "ear/dsp/level.hpp"

using ear::dsp::dbToFactor;
using ear::dsp::dbToFactorOrSilence;
using ear::dsp::factorToDb;

TEST_CASE("0 dB is exactly unity, and -6, +6 and -20 dB are their factors", "[dsp][level]") {
	CHECK(dbToFactor(0.0F) == 1.0F);
	CHECK(dbToFactor(-6.0F) == Approx(0.501187).epsilon(1e-6));
	CHECK(dbToFactor(6.0F) == Approx(1.995262).epsilon(1e-6));
	CHECK(dbToFactor(-20.0F) == Approx(0.1).epsilon(1e-6));
	CHECK(dbToFactor(-90.0F) == Approx(3.162278e-5).epsilon(1e-5));
}

TEST_CASE("A level at or below a row's silence is exact zeros, and above it its factor", "[dsp][level]") {
	CHECK(dbToFactorOrSilence(-90.0F, -90.0F) == 0.0F);
	CHECK(dbToFactorOrSilence(-120.0F, -90.0F) == 0.0F);
	CHECK(dbToFactorOrSilence(-89.9F, -90.0F) == dbToFactor(-89.9F));
	CHECK(dbToFactorOrSilence(0.0F, -90.0F) == 1.0F);
}

TEST_CASE("A factor as dB inverts dbToFactor, takes the magnitude and is minus infinity at 0", "[dsp][level]") {
	for (const float db : {-90.0F, -40.0F, -6.0F, 0.0F, 3.0F, 24.0F})
		CHECK(factorToDb(dbToFactor(db)) == Approx(db).margin(1e-4));
	CHECK(factorToDb(-0.5F) == Approx(-6.0206).margin(1e-4));
	CHECK(factorToDb(1.0F) == 0.0F);
	CHECK(factorToDb(0.0F) == -std::numeric_limits<float>::infinity());
}
