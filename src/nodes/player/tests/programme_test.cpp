// The player's programme (programme.hpp; docs/node-types.md#player) over fake tracks, so every frame is known: each
// track's frame f on channel c is `id + f / 100000 + c / 10`, its id its place's tens (10, 20, ...). Covers the list
// (audio names, byte order), gapless joins, crossfades at the end of a track and on an action, the end of the list and
// `loop`, channel mapping, skipped tracks, the failure of a pass where nothing plays, and seek.
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "catch2/catch.hpp"
#include "programme.hpp"

namespace {

using ear::nodes::player::isAudioName;
using ear::nodes::player::Library;
using ear::nodes::player::Listener;
using ear::nodes::player::orderedTracks;
using ear::nodes::player::Programme;
using ear::nodes::player::ProgrammeShape;
using ear::nodes::player::Track;

constexpr std::uint32_t kRate = 48000;

float sample(int id, std::uint32_t frame, std::uint32_t channel) {
	return static_cast<float>(id) + static_cast<float>(frame) / 100000.0f + static_cast<float>(channel) / 10.0f;
}

struct TrackPlan {
	int id = 10;
	std::uint32_t frames = 1000;
	std::uint32_t channels = 2;
	std::string error; // ends early on a decode error after half its frames
};

class FakeTrack final : public Track {
public:
	explicit FakeTrack(TrackPlan plan) : plan_(std::move(plan)) {
		if (!plan_.error.empty()) plan_.frames /= 2;
	}
	std::uint32_t channels() const noexcept override { return plan_.channels; }
	std::uint32_t sourceRate() const noexcept override { return 44100; }
	std::uint32_t read(std::span<float> out, std::uint32_t frames) override {
		std::uint32_t given = 0;
		for (; given < frames && at_ < plan_.frames; ++given, ++at_)
			for (std::uint32_t c = 0; c < plan_.channels; ++c)
				out[given * plan_.channels + c] = sample(plan_.id, at_, c);
		if (at_ == plan_.frames && !plan_.error.empty()) error_ = plan_.error;
		return given;
	}
	std::expected<void, std::string> seek(double seconds) override {
		at_ = std::min(plan_.frames, static_cast<std::uint32_t>(std::llround(seconds * kRate)));
		return {};
	}
	const std::string& error() const noexcept override { return error_; }

private:
	TrackPlan plan_;
	std::uint32_t at_ = 0;
	std::string error_;
};

struct Fakes final : Library, Listener {
	std::expected<std::vector<std::string>, std::string> list() override {
		++lists;
		if (!listRefusal.empty()) return std::unexpected(listRefusal);
		return names;
	}
	std::expected<std::unique_ptr<Track>, std::string> open(const std::string& name) override {
		if (auto refusal = refusals.find(name); refusal != refusals.end()) return std::unexpected(refusal->second);
		return std::make_unique<FakeTrack>(plans.at(name));
	}
	void started(const std::string& name, std::size_t index, std::size_t count, std::uint32_t) override {
		heard.push_back("started " + name + " " + std::to_string(index + 1) + "/" + std::to_string(count));
	}
	void skipped(const std::string& name, const std::string& why) override {
		heard.push_back("skipped " + name + ": " + why);
	}
	void dropsChannels(const std::string& name, std::uint32_t channels, std::uint32_t outputs) override {
		heard.push_back("drops " + name + " " + std::to_string(channels) + ">" + std::to_string(outputs));
	}
	void ended(bool empty) override { heard.push_back(empty ? "ended empty" : "ended"); }

	void add(const std::string& name, TrackPlan plan) {
		names.push_back(name);
		plans.insert_or_assign(name, std::move(plan));
	}

	std::vector<std::string> names;
	std::map<std::string, TrackPlan> plans;
	std::map<std::string, std::string> refusals;
	std::string listRefusal;
	std::vector<std::string> heard;
	int lists = 0;
};

/// Everything the programme renders until it ends (or `most` frames), interleaved over `outputs`.
std::vector<float> renderAll(Programme& programme, std::uint32_t outputs, std::uint32_t most = 1'000'000,
                             std::uint32_t block = 256) {
	std::vector<float> all;
	std::vector<float> chunk(static_cast<std::size_t>(block) * outputs);
	while (all.size() / outputs < most) {
		auto made = programme.render(chunk, block);
		REQUIRE(made);
		if (*made == 0) break;
		all.insert(all.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(*made * outputs));
	}
	return all;
}

} // namespace

TEST_CASE("isAudioName and orderedTracks keep the audio files of a folder, in byte order", "[player][programme]") {
	CHECK(isAudioName("a.flac"));
	CHECK(isAudioName("Song.MP3"));
	CHECK(isAudioName("x.m4a"));
	CHECK(isAudioName("dir.v2/x.opus"));
	CHECK_FALSE(isAudioName("cover.jpg"));
	CHECK_FALSE(isAudioName("notes"));
	CHECK_FALSE(isAudioName(".flac"));
	CHECK_FALSE(isAudioName("dir.flac/readme"));
	CHECK(orderedTracks({"b/2.flac", "b/10.flac", "b/cover.jpg", "b/1.mp3"}) ==
	      std::vector<std::string>{"b/1.mp3", "b/10.flac", "b/2.flac"});
}

TEST_CASE("a list plays gapless, each track's first frame right after the last one's, and then ends",
          "[player][programme]") {
	Fakes fakes;
	fakes.add("a", {.id = 10, .frames = 700});
	fakes.add("b", {.id = 20, .frames = 300});
	Programme programme(fakes, fakes,
	                    ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 2, .crossfadeFrames = 0});
	programme.restart();
	const auto all = renderAll(programme, 2);
	REQUIRE(all.size() == 1000 * 2);
	for (std::uint32_t f = 0; f < 700; ++f) CHECK(all[f * 2 + 1] == Approx(sample(10, f, 1)));
	for (std::uint32_t f = 0; f < 300; ++f) CHECK(all[(700 + f) * 2] == Approx(sample(20, f, 0)));
	CHECK(fakes.heard == std::vector<std::string>{"started a 1/2", "started b 2/2", "ended"});
}

TEST_CASE("with a crossfade, the next track starts under the last frames of the one ending, on equal-power curves",
          "[player][programme]") {
	Fakes fakes;
	fakes.add("a", {.id = 10, .frames = 1000, .channels = 1});
	fakes.add("b", {.id = 20, .frames = 1000, .channels = 1});
	Programme programme(fakes, fakes,
	                    ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 1, .crossfadeFrames = 200});
	programme.restart();
	const auto all = renderAll(programme, 1);
	// 800 of a alone, 200 overlapped, the rest of b alone: 1800 frames.
	REQUIRE(all.size() == 1800);
	CHECK(all[799] == Approx(sample(10, 799, 0)));
	for (std::uint32_t i = 0; i < 200; ++i) {
		const double theta = (i + 0.5) / 200.0 * 3.14159265358979 / 2.0;
		const double expected = std::cos(theta) * sample(10, 800 + i, 0) + std::sin(theta) * sample(20, i, 0);
		CHECK(all[800 + i] == Approx(expected).epsilon(1e-5));
	}
	CHECK(all[1000] == Approx(sample(20, 200, 0)));
	CHECK(all[1799] == Approx(sample(20, 999, 0)));
}

TEST_CASE("next crossfades from where the track is, and without a crossfade is a cut", "[player][programme]") {
	Fakes fakes;
	fakes.add("a", {.id = 10, .frames = 5000, .channels = 1});
	fakes.add("b", {.id = 20, .frames = 5000, .channels = 1});
	SECTION("crossfaded") {
		Programme programme(
			fakes, fakes,
			ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 1, .crossfadeFrames = 100});
		programme.restart();
		std::vector<float> chunk(300);
		REQUIRE(*programme.render(chunk, 300) == 300);
		CHECK_FALSE(programme.next()); // laid over: no cut
		REQUIRE(*programme.render(chunk, 300) == 300);
		const double theta = 0.5 / 100.0 * 3.14159265358979 / 2.0;
		CHECK(chunk[0] == Approx(std::cos(theta) * sample(10, 300, 0) + std::sin(theta) * sample(20, 0, 0)));
		CHECK(chunk[100] == Approx(sample(20, 100, 0)));
		CHECK(programme.current() == "b");
	}
	SECTION("cut") {
		Programme programme(
			fakes, fakes, ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 1, .crossfadeFrames = 0});
		programme.restart();
		std::vector<float> chunk(300);
		REQUIRE(*programme.render(chunk, 300) == 300);
		CHECK(programme.next());
		REQUIRE(*programme.render(chunk, 300) == 300);
		CHECK(chunk[0] == Approx(sample(20, 0, 0)));
	}
}

TEST_CASE("previous goes back a track, and the first stays the first, from its start", "[player][programme]") {
	Fakes fakes;
	fakes.add("a", {.id = 10, .frames = 5000, .channels = 1});
	fakes.add("b", {.id = 20, .frames = 5000, .channels = 1});
	Programme programme(fakes, fakes,
	                    ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 1, .crossfadeFrames = 0});
	programme.restart();
	std::vector<float> chunk(100);
	programme.next();
	REQUIRE(*programme.render(chunk, 100) == 100);
	CHECK(programme.previous());
	REQUIRE(*programme.render(chunk, 100) == 100);
	CHECK(chunk[0] == Approx(sample(10, 0, 0)));
	CHECK(programme.previous());
	REQUIRE(*programme.render(chunk, 100) == 100);
	CHECK(chunk[0] == Approx(sample(10, 0, 0)));
	CHECK(programme.current() == "a");
}

TEST_CASE("loop starts the list again, reading it afresh, and next past the last track ends without it",
          "[player][programme]") {
	Fakes fakes;
	fakes.add("a", {.id = 10, .frames = 100, .channels = 1});
	Programme programme(fakes, fakes,
	                    ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 1, .crossfadeFrames = 0});
	programme.setLoop(true);
	programme.restart();
	fakes.add("b", {.id = 20, .frames = 100, .channels = 1}); // added to the folder while a plays
	const auto all = renderAll(programme, 1, 500, 50);
	REQUIRE(all.size() == 500);
	CHECK(all[99] == Approx(sample(10, 99, 0)));
	CHECK(all[100] == Approx(sample(10, 0, 0))); // the next pass's first track
	CHECK(all[200] == Approx(sample(20, 0, 0))); // and the file added, read with that pass
	CHECK(fakes.lists >= 2);

	programme.setLoop(false);
	while (programme.current() != "b") programme.next();
	CHECK(programme.next());
	std::vector<float> chunk(10);
	CHECK(*programme.render(chunk, 10) == 0);
	CHECK(fakes.heard.back() == "ended");
	CHECK_FALSE(programme.current());
}

TEST_CASE("a mono track plays on every output, and a track with more channels than outputs drops the rest, said once",
          "[player][programme]") {
	Fakes fakes;
	fakes.add("mono", {.id = 10, .frames = 10, .channels = 1});
	fakes.add("six", {.id = 20, .frames = 10, .channels = 6});
	Programme programme(fakes, fakes,
	                    ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 4, .crossfadeFrames = 0});
	programme.restart();
	const auto all = renderAll(programme, 4);
	REQUIRE(all.size() == 20 * 4);
	for (std::uint32_t c = 0; c < 4; ++c) CHECK(all[c] == Approx(sample(10, 0, 0)));
	for (std::uint32_t c = 0; c < 4; ++c) CHECK(all[10 * 4 + c] == Approx(sample(20, 0, c)));
	CHECK(fakes.heard == std::vector<std::string>{"started mono 1/2", "drops six 6>4", "started six 2/2", "ended"});
}

TEST_CASE("a stereo track on one output plays its first channel, and on four leaves the rest silent",
          "[player][programme]") {
	Fakes fakes;
	fakes.add("st", {.id = 10, .frames = 10, .channels = 2});
	Programme programme(fakes, fakes,
	                    ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 4, .crossfadeFrames = 0});
	programme.restart();
	const auto all = renderAll(programme, 4);
	CHECK(all[0] == Approx(sample(10, 0, 0)));
	CHECK(all[1] == Approx(sample(10, 0, 1)));
	CHECK(all[2] == 0.0f);
	CHECK(all[3] == 0.0f);
}

TEST_CASE("a track that will not open is skipped, one that fails mid-file plays what it decoded, and a pass where none "
          "opens fails the programme",
          "[player][programme]") {
	Fakes fakes;
	fakes.add("bad", {});
	fakes.add("broken", {.id = 20, .frames = 200, .channels = 1, .error = "Invalid data found"});
	fakes.add("good", {.id = 30, .frames = 50, .channels = 1});
	fakes.refusals["bad"] = "Invalid data found when processing input";
	Programme programme(fakes, fakes,
	                    ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 1, .crossfadeFrames = 0});
	programme.restart();
	const auto all = renderAll(programme, 1);
	REQUIRE(all.size() == 100 + 50);
	CHECK(all[0] == Approx(sample(20, 0, 0)));
	CHECK(all[100] == Approx(sample(30, 0, 0)));
	CHECK(fakes.heard == std::vector<std::string>{"skipped bad: Invalid data found when processing input",
	                                              "started broken 2/3", "skipped broken: Invalid data found",
	                                              "started good 3/3", "ended"});

	Fakes none;
	none.add("x", {});
	none.add("y", {});
	none.refusals = {{"x", "no"}, {"y", "no"}};
	Programme failing(none, none,
	                  ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 1, .crossfadeFrames = 0});
	failing.restart();
	std::vector<float> chunk(10);
	const auto made = failing.render(chunk, 10);
	REQUIRE_FALSE(made);
	CHECK(made.error() == "no track of the list could be played");
}

TEST_CASE("an empty list ends at once, said as empty, and a list it cannot read fails with the reason",
          "[player][programme]") {
	Fakes fakes;
	Programme programme(fakes, fakes,
	                    ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 2, .crossfadeFrames = 0});
	programme.restart();
	std::vector<float> chunk(20);
	CHECK(*programme.render(chunk, 10) == 0);
	CHECK(fakes.heard == std::vector<std::string>{"ended empty"});

	Fakes unreadable;
	unreadable.listRefusal = "cannot read albums: it leads outside the folder";
	Programme failing(unreadable, unreadable,
	                  ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 2, .crossfadeFrames = 0});
	failing.restart();
	const auto made = failing.render(chunk, 10);
	REQUIRE_FALSE(made);
	CHECK(made.error() == "cannot read albums: it leads outside the folder");
}

TEST_CASE("seek plays the current track from that time, and its position follows", "[player][programme]") {
	Fakes fakes;
	fakes.add("a", {.id = 10, .frames = 96000, .channels = 1});
	Programme programme(fakes, fakes,
	                    ProgrammeShape{.rate = ear::SampleRate::fixed<kRate>(), .outputs = 1, .crossfadeFrames = 0});
	programme.restart();
	std::vector<float> chunk(100);
	REQUIRE(programme.seek(1.0));
	CHECK(*programme.position() == Approx(1.0));
	REQUIRE(*programme.render(chunk, 100) == 100);
	CHECK(chunk[0] == Approx(sample(10, 48000, 0)));
	CHECK(*programme.position() == Approx(1.0 + 100.0 / kRate));
}
