// The player node type end to end (docs/node-types.md#player): the real out/ear plays a 44.1 kHz stereo FLAC from its
// media folder (--media-dir) into a file node at the graph's 48 kHz, so the WAV proves the type is registered, the
// folder reaches it, and the track is decoded and resampled in the node: 1 kHz on the left and 500 Hz on the right,
// still at their frequencies and level, and a track-started event on standard output.
#include <sndfile.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ear_system.hpp"

namespace {

using namespace ear::test;

constexpr int kFileRate = 44100;
constexpr double kSeconds = 4.0;

/// A stereo FLAC at 44.1 kHz: a 1 kHz sine on the left and a 500 Hz one on the right, both at 0.5.
void writeTones(const std::filesystem::path& path) {
	SF_INFO info{};
	info.samplerate = kFileRate;
	info.channels = 2;
	info.format = SF_FORMAT_FLAC | SF_FORMAT_PCM_24;
	SNDFILE* file = sf_open(path.c_str(), SFM_WRITE, &info);
	REQUIRE(file != nullptr);
	const auto frames = static_cast<std::size_t>(kSeconds * kFileRate);
	std::vector<float> samples(frames * 2);
	for (std::size_t f = 0; f < frames; ++f) {
		const double t = static_cast<double>(f) / kFileRate;
		samples[f * 2] = static_cast<float>(0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * t));
		samples[f * 2 + 1] = static_cast<float>(0.5 * std::sin(2.0 * std::numbers::pi * 500.0 * t));
	}
	REQUIRE(sf_writef_float(file, samples.data(), static_cast<sf_count_t>(frames)) == static_cast<sf_count_t>(frames));
	sf_close(file);
}

/// The frequency on `channel` of the interleaved stereo `samples` between frames `from` and `to`, at 48 kHz, from its
/// rising zero crossings.
double frequency(std::span<const float> samples, std::size_t channel, std::size_t from, std::size_t to) {
	double first = -1.0;
	double last = -1.0;
	int crossings = 0;
	for (std::size_t f = from + 1; f < to; ++f) {
		const float before = samples[(f - 1) * 2 + channel];
		const float now = samples[f * 2 + channel];
		if (before < 0.0F && now >= 0.0F) {
			const double at = static_cast<double>(f - 1) + before / (before - now);
			if (first < 0.0) first = at;
			else ++crossings;
			last = at;
		}
	}
	return crossings * 48000.0 / (last - first);
}

} // namespace

TEST_CASE("A player plays a 44.1 kHz FLAC from the media folder at the graph's 48 kHz, at its frequencies and level",
          "[system][player]") {
	TempDirectory directory;
	std::filesystem::create_directories(directory.media());
	writeTones(directory.media() / "tones.flac");
	writeGraphFile(directory, graphFileText("node player music { path \"tones.flac\"; }\n"
	                                        "node file rec { path \"rec.wav\"; }\n"
	                                        "route music:out.left rec:record.left;\n"
	                                        "route music:out.right rec:record.right;\n"));
	Ear ear(directory, {linkedLine("music:out.right", "rec:record.right")});
	ChildProcess& process = ear.process();
	const auto wav = directory.recordings() / "rec.wav";
	// Two seconds of sound on the left is the event the checks need.
	std::optional<std::size_t> sound;
	REQUIRE(waitForWav(
		wav,
		[&](std::span<const float> fresh, std::size_t channels) {
			for (std::size_t at = 0; at < fresh.size(); at += channels) {
				if (sound) ++*sound;
				else if (fresh[at] != 0.0F) sound = 1;
			}
			return sound.value_or(0) >= 2 * 48000;
		},
		4 * deadline));
	REQUIRE(ear.stop() == 0);
	INFO("ear printed:\n" << process.output());
	CHECK(std::ranges::any_of(process.records(), [](const json& r) {
		return r.value("kind", "") == "event" && r.value("node", "") == "music" &&
		       r.value("code", "") == "track-started";
	}));

	REQUIRE(headerFinished(wav));
	const Wav finished = readWav(wav);
	REQUIRE(finished.info.channels == 2);
	REQUIRE(finished.info.samplerate == 48000);
	const std::span<const float> samples(finished.samples);
	const auto frames = samples.size() / 2;
	std::size_t first = 0;
	while (first < frames && samples[first * 2] == 0.0F) ++first;
	// A second from a quarter second in: clear of the fade-in and the resampler's start, and before the stop's fade.
	const std::size_t from = first + 12000;
	const std::size_t to = from + 48000;
	REQUIRE(to <= frames);
	CHECK(frequency(samples, 0, from, to) == Approx(1000.0).epsilon(0.001));
	CHECK(frequency(samples, 1, from, to) == Approx(500.0).epsilon(0.001));
	float peak = 0.0F;
	for (std::size_t i = from * 2; i < to * 2; ++i) peak = std::max(peak, std::abs(samples[i]));
	CHECK(peak == Approx(0.5).epsilon(0.02));
}
