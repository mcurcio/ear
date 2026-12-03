// The "player" node type through TypeHarness (a real NodeHost over fakes), by the banks its spec declares
// (player_spec.hpp): its media folder is the harness's in-memory one, its decoder loop runs at runLoops() on the test's
// thread, and its source is the harness's ring, played into `from_file` and passed to `out` by each process()
// (docs/node-types.md#player). That a path never leads out of the media folder is the folder's (ear_folder's and
// ear_runtime's tests); decoding is track_test.cpp's, the programme programme_test.cpp's.
#include <sndfile.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/nodes/player.hpp"
#include "decoder.hpp"
#include "ear/testing/type_harness.hpp"
#include "player_spec.hpp"
#include "temp_folder.hpp"

namespace {

namespace player = ear::nodes::player;
using Harness = ear::testing::TypeHarness<player::spec, player::Player>;
using ear::test::TempFolder;

constexpr std::uint32_t kRate = 48000;
constexpr std::uint32_t kBlock = 256;
/// The source fades audio in over its first 5 ms (docs/writing-a-node-type.md#sources): frames from here on are exact.
constexpr std::uint32_t kAfterFade = 2 * kBlock;

const ear::NodeType& playerType() {
	static const auto type = ear::nodes::makePlayerNodeType();
	return *type;
}

/// A mono 32-bit float WAV at 48 kHz whose frame i is `base + i / 1e6`, as bytes.
std::string rampWav(std::uint32_t frames, float base) {
	const TempFolder dir{"player-wav"};
	const auto path = dir.path() / "ramp.wav";
	SF_INFO info{};
	info.samplerate = static_cast<int>(kRate);
	info.channels = 1;
	info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
	SNDFILE* file = sf_open(path.c_str(), SFM_WRITE, &info);
	REQUIRE(file != nullptr);
	std::vector<float> samples(frames);
	for (std::uint32_t i = 0; i < frames; ++i) samples[i] = base + static_cast<float>(i) / 1.0e6f;
	REQUIRE(sf_writef_float(file, samples.data(), frames) == frames);
	sf_close(file);
	std::ifstream read(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(read), std::istreambuf_iterator<char>()};
}

std::unique_ptr<Harness> parsed(const ear::NodeSettings& settings, Harness::Options options = {}) {
	options.node = "music";
	auto harness = std::make_unique<Harness>(std::move(options));
	const auto refused = harness->parse(settings);
	INFO((refused ? *refused : std::string()));
	REQUIRE_FALSE(refused);
	return harness;
}

/// Blocks played until frame `frames`, the decoder's loop run before each and the fake clock moved on by a block's
/// time (so the pump's retry timer fires, as a tick freeing room would wake its write on a real host): out.1's samples,
/// in order.
std::vector<float> play(Harness& harness, std::uint32_t frames) {
	std::vector<float> heard;
	while (heard.size() < frames) {
		harness.node().advance(std::chrono::milliseconds{kBlock * 1000 / kRate});
		harness.runLoops();
		harness.process(kBlock);
		const auto block = harness.output(player::out, 0);
		heard.insert(heard.end(), block.begin(), block.begin() + kBlock);
	}
	return heard;
}

bool raised(const Harness& harness, const std::string& code) {
	for (const auto& event : harness.events())
		if (event.code == code) return true;
	return false;
}

std::string text(const ear::StatusValue& value) {
	const auto* held = std::get_if<std::string>(&value);
	return held != nullptr ? *held : std::string();
}

} // namespace

TEST_CASE("Player declares out.1 to out.N, two by default, and its source's inside bank from_file", "[player]") {
	CHECK(playerType().name() == "player");
	auto two = parsed({{"path", "a.flac"}});
	CHECK(two->node().ports().outputs() == std::vector<ear::PortName>{"out.1", "out.2"});
	CHECK(two->node().ports().insideInputs() == std::vector<ear::PortName>{"from_file.1", "from_file.2"});
	auto four = parsed({{"path", "a.flac"}, {"channels", 4}});
	CHECK(four->node().ports().outputs().size() == 4);
}

TEST_CASE("Player refuses a path out of the media folder, and channels and crossfadeS out of range, as invalid "
          "settings",
          "[player]") {
	for (const std::string& path : {std::string("/srv/a.flac"), std::string("../a.flac"), std::string("x/../../a")}) {
		INFO(path);
		const auto config = playerType().parse("music", {{"path", path}});
		REQUIRE_FALSE(config);
		CHECK(config.error().detail == R"(path: must be relative to the media folder, without "..")");
	}
	CHECK_FALSE(playerType().parse("music", {{"path", ""}}));
	CHECK_FALSE(playerType().parse("music", {{"path", "a.flac"}, {"channels", 9}}));
	CHECK_FALSE(playerType().parse("music", {{"path", "a.flac"}, {"crossfadeS", 10.5}}));
	CHECK(playerType().parse("music", {{"path", "albums/a"}, {"loop", true}, {"crossfadeS", 2.5}}));
}

TEST_CASE("Player plays a file from the media folder through its source, sample for sample after the fade-in, and "
          "says so",
          "[player]") {
	auto harness = parsed({{"path", "ramp.wav"}, {"channels", 2}});
	harness->presetMedia("ramp.wav", rampWav(kRate, 0.25f));
	harness->add();
	harness->blockReady();
	REQUIRE(harness->phase() == "running");
	const auto heard = play(*harness, 8 * kBlock);
	for (std::uint32_t i = kAfterFade; i < heard.size(); ++i) {
		INFO("frame " << i);
		REQUIRE(heard[i] == 0.25f + static_cast<float>(i) / 1.0e6f);
	}
	// A mono track on both outputs.
	const auto right = harness->output(player::out, 1);
	CHECK(right[0] == heard[heard.size() - kBlock]);
	harness->drain();
	CHECK(text(harness->status<player::fields::track>()) == "ramp.wav");
	CHECK(text(harness->status<player::fields::state>()) == "playing");
	CHECK(raised(*harness, "track-started"));
}

TEST_CASE("Player plays a folder's audio files in name order, skipping others, and the list ends", "[player]") {
	auto harness = parsed({{"path", "album"}, {"channels", 1}});
	harness->presetMedia("album/02.wav", rampWav(kBlock * 4, 0.5f));
	harness->presetMedia("album/01.wav", rampWav(kBlock * 4, 0.25f));
	harness->presetMedia("album/cover.jpg", "not audio");
	harness->presetMedia("album/disc2/03.wav", rampWav(kBlock, 0.75f)); // a subfolder is not listed
	harness->add();
	harness->blockReady();
	const auto heard = play(*harness, 12 * kBlock);
	CHECK(heard[kAfterFade] == 0.25f + static_cast<float>(kAfterFade) / 1.0e6f);
	CHECK(heard[4 * kBlock] == 0.5f);          // gapless: 02's first frame right after 01's last
	CHECK(heard[8 * kBlock + kBlock] == 0.0f); // then the end, faded out
	harness->drain();
	CHECK(std::get<std::int64_t>(harness->status<player::fields::count>()) == 2);
	CHECK(text(harness->status<player::fields::state>()) == "ended");
	CHECK(raised(*harness, "list-ended"));
}

TEST_CASE("Player's next action moves to the next track, and a host with no media folder fails it", "[player]") {
	SECTION("next") {
		auto harness = parsed({{"path", "album"}, {"channels", 1}});
		harness->presetMedia("album/a.wav", rampWav(kRate, 0.25f));
		harness->presetMedia("album/b.wav", rampWav(kRate, 0.5f));
		harness->add();
		harness->blockReady();
		play(*harness, 4 * kBlock);
		CHECK(harness->invoke<player::actions::next>().reply().has_value());
		const auto heard = play(*harness, 8 * kBlock);
		CHECK(heard.back() == Approx(0.5f).margin(0.01f));
		harness->drain();
		CHECK(text(harness->status<player::fields::track>()) == "album/b.wav");
	}
	SECTION("no media folder") {
		auto harness = parsed({{"path", "a.wav"}}, {.noMediaFolder = true});
		harness->add();
		harness->blockReady();
		CHECK(harness->phase() == "failed");
	}
}
