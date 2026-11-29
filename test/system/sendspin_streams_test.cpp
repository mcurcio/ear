// The sendspin node's audio both ways, and what a stream does: a ramp to the file, noise to the server, a depth the server cannot change, the lead after a clear.
// (Shared helpers: sendspin_system.hpp.)

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>

#include "sendspin_system.hpp"

namespace {

using namespace ear::test;

/// How far a chunk's stamp may stand from the last one's plus that one's length, or that and whole blocks, and still be
/// the frames' own time: the stamps are dated by the graph's cycles (docs/node-types.md#clock), so between cycles the
/// host left alone they step by the frames exactly, but for the microseconds each is rounded to and the internal clock's
/// loop moves. It only reads a step's shape; a step of whole blocks is excused by ear's records of the cycles it lost.
constexpr std::int64_t stampSlackUs = 200;
/// The least a chunk takes from its capture to the server when nothing holds it up: its own length (a piece is at most
/// 100 ms), the library's send and the socket. Judged on the quickest chunk of the stream, which only a stamp on another
/// clock or carrying an offset can keep above it; a loaded host only slows the others.
constexpr std::int64_t quickestArrivalBoundUs = 250000;

/// How much earlier than its measured capture a skip's window opens: the server's clock read onto the test's wall clock
/// by the quickest chunk's arrival (SourceStamps::wallOffsetUs), which a slower read of every chunk could only have put
/// later by the time the test took to read it, and a beat of slack.
constexpr auto captureSlack = std::chrono::milliseconds(100);

/// A block's time in nanoseconds, kept exact: k blocks are k times this, rounded once.
constexpr std::int64_t blockNs = std::int64_t{blockSize} * 1000000000 / graphFrequency;

/// The source's chunks as they arrive, judged against their stamps: each step from the last stamp is the last chunk's
/// length (a clean step), or more by whole blocks when cycles were skipped (counted, and in all no more than the cycles
/// ear's records say it lost, nor the time that passed on the server's clock: the frames skip nothing, the stamps move
/// on by the graph's lost time, which is whole cycles: spike S6 in spikes_test.cpp), each within the slack, and never
/// anything else.
struct SourceStamps {
	std::size_t chunks = 0;
	std::size_t cleanFrames = 0;     // frames whose chunk followed the last with a clean step
	std::size_t skips = 0;           // steps longer by whole blocks: the host skipped cycles while capturing
	std::int64_t skippedUs = 0;      // what those steps added: the graph's lost time
	std::uint64_t skippedBlocks = 0; // and in blocks, each skip paid by a record of ear's (unpaidSkips)
	/// Each skip as seen: its blocks, the stamp of the chunk before it and its excess (server clock, us), when this
	/// chunk arrived (wall clock), and where it was seen.
	struct Skip {
		std::uint64_t blocks;
		std::int64_t beforeStampUs;
		std::int64_t excessUs;
		RecordTime arrived;
		std::string what;
	};
	std::vector<Skip> skipped;
	/// The least of (when the test read a chunk, on the wall clock) - (when it arrived, on the server's clock), us: the
	/// server's clock onto the wall clock, late by at most the quickest read.
	std::optional<std::int64_t> wallOffsetUs;
	std::optional<RecordTime> lastArrived;
	std::size_t offSteps = 0; // any other step: not the frames' time
	std::int64_t worstCleanUs = 0;
	std::int64_t quickestLagUs = INT64_MAX;
	std::int64_t leastLagUs = INT64_MAX; // arrival - stamp: below 0 the stamp is in the server's future
	std::optional<std::int64_t> firstArrivalUs;
	std::int64_t lastArrivalUs = 0;
	std::optional<std::int64_t> lastStampUs;
	std::size_t lastFrames = 0;

	/// `arrived`: when the test read the chunk's event; `lagUs` its arrival on the server's clock less its stamp.
	void take(std::size_t frames, std::int64_t stampUs, std::int64_t lagUs, RecordTime arrived) {
		++chunks;
		leastLagUs = std::min(leastLagUs, lagUs);
		quickestLagUs = std::min(quickestLagUs, lagUs);
		if (!firstArrivalUs) firstArrivalUs = stampUs + lagUs;
		lastArrivalUs = stampUs + lagUs;
		const std::int64_t offsetUs = arrived.time_since_epoch().count() - (stampUs + lagUs);
		wallOffsetUs = std::min(wallOffsetUs.value_or(offsetUs), offsetUs);
		if (lastStampUs) {
			const std::int64_t lengthUs = static_cast<std::int64_t>(lastFrames) * 1000000 / graphFrequency;
			const std::int64_t excessUs = stampUs - *lastStampUs - lengthUs;
			// The whole blocks nearest the excess, and how far it lies from them.
			const std::int64_t blocks = (excessUs * 1000 + blockNs / 2) / blockNs;
			const std::int64_t offUs = excessUs - blocks * blockNs / 1000;
			if (excessUs > 0 && blocks >= 1 && std::abs(offUs) <= stampSlackUs) {
				++skips;
				skippedUs += excessUs;
				skippedBlocks += static_cast<std::uint64_t>(blocks);
				skipped.push_back(
					Skip{static_cast<std::uint64_t>(blocks), *lastStampUs, excessUs, arrived,
				         "a stamp step of " + std::to_string(blocks) + " blocks at chunk " + std::to_string(chunks)});
			} else if (excessUs > stampSlackUs || excessUs < -stampSlackUs) {
				++offSteps;
			} else {
				cleanFrames += frames;
				worstCleanUs = std::max(worstCleanUs, std::abs(excessUs));
			}
		}
		lastStampUs = stampUs;
		lastFrames = frames;
		lastArrived = arrived;
	}

	/// Each skip with when its cycles were lost (docs/testing.md#the-counters-own-word): while its chunk or the one
	/// before was captured, so from the capture of the chunk before (its stamp, earlier still by the skip's own excess
	/// when the loss fell inside it and moved its stamp on), read onto the wall clock by the measured arrivals, less
	/// captureSlack, to when this chunk arrived.
	std::vector<SeenSkip> seen() const {
		std::vector<SeenSkip> out;
		for (const Skip& skip : skipped) {
			const RecordTime captured{
				std::chrono::microseconds(skip.beforeStampUs - skip.excessUs + wallOffsetUs.value_or(0))};
			out.push_back({skip.blocks, captured - captureSlack, skip.arrived, skip.what});
		}
		return out;
	}
};

inline std::ostream& operator<<(std::ostream& out, const SourceStamps& stamps) {
	return out << stamps.chunks << " chunks, clean frames " << stamps.cleanFrames << ", skips " << stamps.skips
	           << " adding " << stamps.skippedUs << " us (" << stamps.skippedBlocks << " blocks), steps off "
	           << stamps.offSteps << ", worst clean step " << stamps.worstCleanUs
	           << " us off its length, quickest arrival " << stamps.quickestLagUs << " us";
}

} // namespace

TEST_CASE("Paired, routed noise reaches the server on the routed channel, with exact zeros on the other",
          "[system][sendspin]") {
	SendspinTestServer server;
	TempDirectory directory;
	writeGraphFile(directory, graphFileText("node white noise;\n"
	                                        "node sendspin ma { server \"" +
	                                            server.url() +
	                                            "\"; }\n"
	                                            "route noise:noise.mono ma:to.left;\n",
	                                        graphFrequency, blockSize));
	auto ear = runEar(directory);
	const bool ready =
		ear.waitForLine("route noise:noise.mono -> ma:to.left linked", deadline) && connectedUnpaired(ear);
	INFO("ear printed:\n" << ear.output());
	INFO("the server printed:\n" << server.events());
	REQUIRE(ready);
	pairOnce(ear, server);

	server.send("source-start");
	const auto sending = waitForStatus(ear, "sending", true, 0, playDeadline);
	REQUIRE(sending);
	CHECK(sending->value("msg", "") == "node ma sending false -> true");
	CHECK(lastStatus(ear, "sendingRate") == json(graphFrequency));
	const auto started = server.waitForEvent("source-started ", deadline);
	REQUIRE(started);
	CHECK(*started == "source-started 48000 2 24");
	// Chunk by chunk until a second of frames has come on clean steps and one chunk came as quickly as nothing holding
	// it up allows: a host that skips cycles or holds chunks up only makes the source stream longer
	// (docs/testing.md#making-the-rare-event). The deadline only fails the test.
	SourceStamps stamps;
	const auto until = std::chrono::steady_clock::now() + rampDeadline;
	while (stamps.cleanFrames < graphFrequency || stamps.quickestLagUs > quickestArrivalBoundUs) {
		const auto left =
			std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
		const auto chunk = left.count() > 0 ? server.waitForEvent("source-chunk ", left) : std::nullopt;
		INFO(stamps);
		REQUIRE(chunk);
		std::istringstream fields(chunk->substr(std::string("source-chunk ").size()));
		std::size_t frames = 0;
		std::int64_t stampUs = 0;
		std::int64_t lagUs = 0;
		fields >> frames >> stampUs >> lagUs;
		stamps.take(frames, stampUs, lagUs, wallNow());
	}
	server.send("source-stop");
	REQUIRE(waitForStatus(ear, "sending", false));
	// The two fields change in one call but a status tick can fall between them, so the rate may come a record later.
	CHECK(waitForStatus(ear, "sendingRate", 0));
	const auto ended = server.waitForEvent("source-ended ", deadline);
	REQUIRE(ended);

	std::istringstream fields(ended->substr(std::string("source-ended ").size()));
	std::size_t frames = 0;
	double rms = 0.0;
	std::size_t rightNonZero = 0;
	fields >> frames >> rms >> rightNonZero;
	CHECK(frames >= graphFrequency);
	// Uniform noise in [-1, 1), within 6 standard deviations for the frames measured
	// (docs/testing.md#statistics-from-the-count).
	INFO("left RMS " << rms << " over " << frames << " frames, sigma " << noiseRmsSigma(frames));
	CHECK(noiseRmsWithin(rms, frames, 6.0));
	CHECK(rightNonZero == 0);
	INFO(stamps);
	// No stamp steps off its frames, and on the server's own clock no chunk arrived before its capture: a stamp
	// on another clock, or carrying an offset, shows in one of these or keeps every chunk slower than the bound above.
	CHECK(stamps.offSteps == 0);
	CHECK(stamps.leastLagUs >= 0);
	// The graph cannot lose more time than passed: the skips' steps together fit between the first chunk's arrival and
	// the last's, on the server's clock.
	CHECK(stamps.skippedUs <= stamps.lastArrivalUs - stamps.firstArrivalUs.value_or(stamps.lastArrivalUs));

	ear.signal(SIGTERM);
	CHECK(waitForStop(ear) == 0);
	CHECK(ear.hasLine("node ma removed dropped=0"));
	// Every skip is paid by a record of ear's of the cycles lost while its chunk was captured, its records complete once
	// it stopped (docs/testing.md#the-counters-own-word).
	const auto unpaid = unpaidSkips(ear, stamps.seen());
	INFO(lostCycles(ear) << "; unpaid: " << json(unpaid).dump());
	CHECK(unpaid.empty());
}

TEST_CASE("A server lost mid-stream leaves the node running, and restarted with its state it "
          "resumes paired with no action",
          "[system][sendspin]") {
	const std::uint16_t port = freeTcpPort();
	const std::string url = "ws://127.0.0.1:" + std::to_string(port) + "/sendspin";
	TempDirectory directory;
	const auto state = directory.path() / "server-state";
	std::filesystem::create_directories(state);
	writeGraphFile(directory, graphFileText("node sendspin ma { port " + std::to_string(port) +
	                                            "; }\n"
	                                            "node file rec { path \"rec.wav\"; }\n"
	                                            "node white noise;\n"
	                                            "node file other { path \"other.wav\"; }\n"
	                                            "route ma:from.left rec:record.left;\n"
	                                            "route ma:from.right rec:record.right;\n"
	                                            "route noise:noise.mono other:record.left;\n",
	                                        graphFrequency, blockSize));
	auto ear = runEar(directory);
	waitForInstance(ear, "ma", port);
	const std::uint16_t control = controlPort(ear);
	const auto heard = [&](const char* node, const char* meteredPort) {
		WsClient levels(control);
		levels.send(R"({"jsonrpc":"2.0","id":1,"method":"levels.subscribe"})");
		const auto until = std::chrono::steady_clock::now() + playDeadline;
		while (std::chrono::steady_clock::now() < until) {
			const json message = json::parse(levels.read());
			if (message.value("method", "") == "levels" && message["params"]["nodes"].contains(node) &&
			    message["params"]["nodes"][node][meteredPort][0].get<double>() > 0.0) {
				return true;
			}
		}
		return false;
	};
	{
		SendspinTestServer server({"--dial", url, "--state", state.string()});
		REQUIRE_SEEN(ear, connectedUnpaired(ear));
		pairOnce(ear, server);
		server.send("play 30");
		REQUIRE_SEEN(ear, heard("ma", "from.right")); // the ramp's high half: mid-stream, past its first 1.4 s
	}
	REQUIRE_SEEN(ear, waitForDisconnected(ear, 0, playDeadline));
	// No server: its name and pairing gone with it, listening again, and the stream it played ended.
	CHECK(lastStatus(ear, "connection") == json("listening"));
	CHECK(lastStatus(ear, "serverName") == json(""));
	CHECK(lastStatus(ear, "paired") == json(false));
	CHECK(lastStatus(ear, "stream") == json("none"));
	CHECK_FALSE(ear.lineStartingWith("node ma failed"));
	CHECK_FALSE(ear.lineStartingWith("node ma stopping"));
	CHECK(heard("other", "record.left"));

	const std::size_t connectsBefore = countStatus(ear, "connection", "connected");
	SendspinTestServer server({"--dial", url, "--state", state.string()});
	REQUIRE(waitForStatus(ear, "connection", "connected", connectsBefore, playDeadline));
	CHECK(waitForConnected(ear, true, connectsBefore)); // paired as it connected
	CHECK(countPairingCodes(ear) == 1);
	// The new stream's ramp, in what is written from here on.
	const std::size_t mark = wavFramesSoFar(directory.recordings() / "rec.wav");
	server.send(playLong);
	REQUIRE_SEEN(ear, waitForRamp(
						  directory.recordings() / "rec.wav",
						  [](const RampSoFar& ramp) { return ramp.lastRunFrames >= rampFramesAtLeast; }, mark));
	REQUIRE_SEEN(ear, endStream(ear, server));

	ear.signal(SIGTERM);
	REQUIRE_SEEN(ear, waitForStop(ear) == 0);
	const RampCheck ramp = checkRamp(readWav(directory.recordings() / "rec.wav"), lostSyncUs(ear));
	INFO(ramp);
	CHECK(ramp.lastRunFrames >= rampFramesAtLeast);
	CHECK(ramp.badFrames == 0);
}

TEST_CASE("A server cannot change the depth of a running stream: asked for 16 bits it refuses, and "
          "the WAV holds the ramp",
          "[system][sendspin]") {
	SendspinTestServer server;
	TempDirectory directory;
	writeGraphFile(directory, dialToRec(server.url()));
	auto ear = runEar(directory);
	const bool ready = waitForLines(ear, runningAndLinked) && connectedUnpaired(ear);
	INFO("ear printed:\n" << ear.output());
	REQUIRE(ready);
	pairOnce(ear, server);

	server.send(playLong);
	REQUIRE(server.waitForEvent("play-start ", playDeadline));
	server.send("prefer-16");
	const auto answer = server.waitForEvent("prefer-16 ", deadline);
	REQUIRE(answer);
	CHECK(*answer == "prefer-16 false");
	// Two and a half seconds of the ramp in one run, exact, after the ask: the depth stayed. What it is judged on is
	// the frames, every one exact or a blend; the steps between runs are the library's own re-alignment, which under
	// load it can make while aligning and so logs nothing ear can read (a drop of 4666 frames after 7229 of silence,
	// once, under the clock tests' load): until its log reaches ear (docs/design/slice-3c-remainder.md), a step is no
	// evidence here.
	REQUIRE_SEEN(ear, waitForRamp(directory.recordings() / "rec.wav",
	                              [](const RampSoFar& ramp) { return ramp.lastRunFrames >= graphFrequency * 5 / 2; }));
	REQUIRE_SEEN(ear, endStream(ear, server));
	ear.signal(SIGTERM);
	REQUIRE(waitForStop(ear) == 0);
	CHECK(countStreams(ear) == 1);
	CHECK(streamedFlac24(ear));
	const RampCheck ramp = checkRamp(readWav(directory.recordings() / "rec.wav"), lostSyncUs(ear));
	INFO(ramp);
	CHECK(ramp.lastRunFrames >= graphFrequency * 5 / 2);
	CHECK(ramp.badFrames == 0);
}

TEST_CASE("A large block raises the lead the player reports to what still plays after a clear", "[system][sendspin]") {
	SendspinTestServer server;
	TempDirectory directory;
	writeGraphFile(directory,
	               graphFileText("node sendspin ma { server \"" + server.url() + "\"; }\n", graphFrequency, 4096));
	auto ear = runEar(directory);
	REQUIRE_SEEN(ear, connectedUnpaired(ear));
	pairOnce(ear, server);
	server.send("lead");
	const auto lead = server.waitForEvent("lead ", playDeadline);
	INFO("the server printed:\n" << server.events());
	REQUIRE(lead);
	CHECK(*lead == "lead 256"); // the source's 8192 frames and a block of 4096, at 48 kHz
	ear.signal(SIGTERM);
	CHECK(waitForStop(ear) == 0);
}
