// A track (track.hpp; docs/node-types.md#player) on real files: written here with libsndfile (WAV, FLAC, Ogg Vorbis,
// MP3) and with FFmpeg's own encoder (AAC in an MP4, which libsndfile cannot write), then decoded and resampled to the
// graph rate. A 1 kHz sine at 44.1 kHz must come out at 48 kHz still 1 kHz, of the right length, at its level; a ramp at
// the graph rate must come out sample for sample (no resampling), and a seek must land on the frame.
#include <fcntl.h>
#include <sndfile.h>
#include <unistd.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}

#include "catch2/catch.hpp"
#include "temp_folder.hpp"
#include "track.hpp"

namespace {

using ear::nodes::player::Track;
using ear::test::TempFolder;

constexpr std::uint32_t kGraphRate = 48000;

/// `seconds` of a sine at `hz` and `level` on every channel, interleaved, at `rate`.
std::vector<float> sine(std::uint32_t rate, std::uint32_t channels, double seconds, double hz = 1000.0,
                        double level = 0.5) {
	const auto frames = static_cast<std::size_t>(seconds * rate);
	std::vector<float> samples(frames * channels);
	for (std::size_t f = 0; f < frames; ++f)
		for (std::uint32_t c = 0; c < channels; ++c)
			samples[f * channels + c] =
				static_cast<float>(level * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(f) / rate));
	return samples;
}

void writeWithSndfile(const std::filesystem::path& path, int format, std::uint32_t rate, std::uint32_t channels,
                      const std::vector<float>& samples) {
	SF_INFO info{};
	info.samplerate = static_cast<int>(rate);
	info.channels = static_cast<int>(channels);
	info.format = format;
	SNDFILE* file = sf_open(path.c_str(), SFM_WRITE, &info);
	INFO("libsndfile: " << sf_strerror(nullptr));
	REQUIRE(file != nullptr);
	REQUIRE(sf_writef_float(file, samples.data(), static_cast<sf_count_t>(samples.size() / channels)) ==
	        static_cast<sf_count_t>(samples.size() / channels));
	sf_close(file);
}

/// An AAC stream in an MP4 (".m4a"), by FFmpeg's native encoder.
void writeAac(const std::filesystem::path& path, std::uint32_t rate, std::uint32_t channels,
              const std::vector<float>& samples) {
	AVFormatContext* format = nullptr;
	REQUIRE(avformat_alloc_output_context2(&format, nullptr, "mp4", path.c_str()) >= 0);
	const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
	REQUIRE(codec != nullptr);
	AVStream* stream = avformat_new_stream(format, nullptr);
	AVCodecContext* encoder = avcodec_alloc_context3(codec);
	encoder->sample_fmt = AV_SAMPLE_FMT_FLTP;
	encoder->sample_rate = static_cast<int>(rate);
	av_channel_layout_default(&encoder->ch_layout, static_cast<int>(channels));
	encoder->bit_rate = 192000;
	encoder->time_base = AVRational{1, static_cast<int>(rate)};
	if ((format->oformat->flags & AVFMT_GLOBALHEADER) != 0) encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	REQUIRE(avcodec_open2(encoder, codec, nullptr) >= 0);
	REQUIRE(avcodec_parameters_from_context(stream->codecpar, encoder) >= 0);
	stream->time_base = encoder->time_base;
	REQUIRE(avio_open(&format->pb, path.c_str(), AVIO_FLAG_WRITE) >= 0);
	REQUIRE(avformat_write_header(format, nullptr) >= 0);
	AVFrame* frame = av_frame_alloc();
	AVPacket* packet = av_packet_alloc();
	const std::size_t total = samples.size() / channels;
	const auto drain = [&] {
		while (avcodec_receive_packet(encoder, packet) == 0) {
			av_packet_rescale_ts(packet, encoder->time_base, stream->time_base);
			packet->stream_index = stream->index;
			REQUIRE(av_interleaved_write_frame(format, packet) >= 0);
		}
	};
	for (std::size_t at = 0; at < total; at += static_cast<std::size_t>(encoder->frame_size)) {
		const int n =
			static_cast<int>(std::min<std::size_t>(static_cast<std::size_t>(encoder->frame_size), total - at));
		frame->nb_samples = n;
		frame->format = encoder->sample_fmt;
		av_channel_layout_copy(&frame->ch_layout, &encoder->ch_layout);
		frame->pts = static_cast<std::int64_t>(at);
		REQUIRE(av_frame_get_buffer(frame, 0) >= 0);
		for (std::uint32_t c = 0; c < channels; ++c) {
			auto* plane = reinterpret_cast<float*>(frame->extended_data[c]);
			for (int i = 0; i < n; ++i) plane[i] = samples[(at + static_cast<std::size_t>(i)) * channels + c];
		}
		REQUIRE(avcodec_send_frame(encoder, frame) >= 0);
		av_frame_unref(frame);
		drain();
	}
	REQUIRE(avcodec_send_frame(encoder, nullptr) >= 0);
	drain();
	REQUIRE(av_write_trailer(format) >= 0);
	av_packet_free(&packet);
	av_frame_free(&frame);
	avcodec_free_context(&encoder);
	avio_closep(&format->pb);
	avformat_free_context(format);
}

std::unique_ptr<Track> openTrack(const std::filesystem::path& path) {
	const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
	REQUIRE(fd >= 0);
	auto track = Track::open(fd, ear::SampleRate::fixed<kGraphRate>());
	INFO("refused: " << (track ? std::string() : track.error()));
	REQUIRE(track);
	return std::move(*track);
}

std::vector<float> readAll(Track& track) {
	std::vector<float> all;
	std::vector<float> chunk(1000 * ear::nodes::player::kStereo);
	for (;;) {
		const std::uint32_t got = track.read(chunk, 1000);
		if (got == 0) break;
		all.insert(all.end(), chunk.begin(),
		           chunk.begin() + static_cast<std::ptrdiff_t>(got * ear::nodes::player::kStereo));
	}
	return all;
}

/// The sine's frequency on channel `channel` between frames `from` and `to`, from its rising zero crossings.
double frequency(const std::vector<float>& samples, std::uint32_t channels, std::uint32_t channel, std::size_t from,
                 std::size_t to) {
	double first = -1.0;
	double last = -1.0;
	int crossings = 0;
	for (std::size_t f = from + 1; f < to; ++f) {
		const float before = samples[(f - 1) * channels + channel];
		const float now = samples[f * channels + channel];
		if (before < 0.0f && now >= 0.0f) {
			const double at = static_cast<double>(f - 1) + before / (before - now);
			if (first < 0.0) first = at;
			else ++crossings;
			last = at;
		}
	}
	return crossings * static_cast<double>(kGraphRate) / (last - first);
}

double peak(const std::vector<float>& samples, std::size_t from, std::size_t to) {
	float most = 0.0f;
	for (std::size_t i = from; i < to; ++i) most = std::max(most, std::abs(samples[i]));
	return most;
}

} // namespace

TEST_CASE("a 44.1 kHz file of each format plays at 48 kHz: still 1 kHz, its length and its level", "[player][track]") {
	TempFolder dir{"player-track"};
	const auto source = sine(44100, 2, 2.0);
	struct Case {
		const char* name;
		int format;         // 0: AAC in MP4, by FFmpeg
		double lengthSlack; // a lossy codec's padding, in seconds
	};
	const Case cases[] = {{"a.wav", SF_FORMAT_WAV | SF_FORMAT_FLOAT, 0.002},
	                      {"a.flac", SF_FORMAT_FLAC | SF_FORMAT_PCM_24, 0.002},
	                      {"a.ogg", SF_FORMAT_OGG | SF_FORMAT_VORBIS, 0.05},
	                      {"a.mp3", SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III, 0.1},
	                      {"a.m4a", 0, 0.1}};
	for (const Case& c : cases) {
		DYNAMIC_SECTION(c.name) {
			const auto path = dir.path() / c.name;
			if (c.format == 0) writeAac(path, 44100, 2, source);
			else writeWithSndfile(path, c.format, 44100, 2, source);
			auto track = openTrack(path);
			CHECK(track->sourceChannels() == 2);
			CHECK(track->sourceRate() == 44100);
			const auto all = readAll(*track);
			CHECK(track->error().empty());
			const double seconds = static_cast<double>(all.size() / 2) / kGraphRate;
			CHECK(seconds == Approx(2.0).margin(c.lengthSlack));
			// The middle second, clear of a codec's priming and the resampler's edges.
			const std::size_t from = kGraphRate / 2;
			const std::size_t to = from + kGraphRate;
			CHECK(frequency(all, 2, 0, from, to) == Approx(1000.0).epsilon(0.001));
			CHECK(frequency(all, 2, 1, from, to) == Approx(1000.0).epsilon(0.001));
			CHECK(peak(all, from * 2, to * 2) == Approx(0.5).epsilon(0.03));
		}
	}
}

TEST_CASE("a file at the graph rate plays sample for sample, and a seek lands on the frame", "[player][track]") {
	TempFolder dir{"player-ramp"};
	std::vector<float> ramp(96000);
	for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<float>(i) / 200000.0f;
	const auto path = dir.path() / "ramp.wav";
	writeWithSndfile(path, SF_FORMAT_WAV | SF_FORMAT_FLOAT, kGraphRate, 1, ramp);
	auto track = openTrack(path);
	const auto all = readAll(*track);
	REQUIRE(all.size() == ramp.size() * 2);
	for (std::size_t i = 0; i < ramp.size(); i += 997) {
		CHECK(all[i * 2] == ramp[i]); // a mono track at its level on both sides
		CHECK(all[i * 2 + 1] == ramp[i]);
	}

	REQUIRE(track->seek(1.0));
	std::vector<float> after(20);
	REQUIRE(track->read(after, 10) == 10);
	for (std::size_t i = 0; i < 10; ++i) CHECK(after[i * 2] == ramp[48000 + i]);
	REQUIRE(track->seek(5.0)); // past the end: the end
	CHECK(track->read(after, 10) == 0);
}

TEST_CASE("a 5.1 file is downmixed to stereo by its speakers, never past full scale", "[player][track]") {
	TempFolder dir{"player-surround"};
	const auto path = dir.path() / "surround.wav";
	SECTION("front left alone is heard on the left only") {
		auto samples = sine(kGraphRate, 6, 1.0);
		for (std::size_t f = 0; f < samples.size() / 6; ++f)
			for (std::size_t c = 1; c < 6; ++c) samples[f * 6 + c] = 0.0f;
		writeWithSndfile(path, SF_FORMAT_WAV | SF_FORMAT_FLOAT, kGraphRate, 6, samples);
		auto track = openTrack(path);
		CHECK(track->sourceChannels() == 6);
		const auto all = readAll(*track);
		std::vector<float> left, right;
		for (std::size_t i = 0; i < all.size(); i += 2) {
			left.push_back(all[i]);
			right.push_back(all[i + 1]);
		}
		CHECK(peak(left, 0, left.size()) > 0.1);
		CHECK(peak(right, 0, right.size()) < 1.0e-4);
	}
	SECTION("every speaker at 0.9 together stays at or under 0.9") {
		writeWithSndfile(path, SF_FORMAT_WAV | SF_FORMAT_FLOAT, kGraphRate, 6, sine(kGraphRate, 6, 1.0, 1000.0, 0.9));
		auto track = openTrack(path);
		const auto all = readAll(*track);
		CHECK(peak(all, 0, all.size()) <= 0.9 + 1.0e-4);
		CHECK(peak(all, 0, all.size()) > 0.5);
	}
}

TEST_CASE("a file that is not audio is refused in FFmpeg's words", "[player][track]") {
	TempFolder dir{"player-junk"};
	const auto path = dir.path() / "junk.mp3";
	{
		std::FILE* file = std::fopen(path.c_str(), "wb");
		REQUIRE(file != nullptr);
		const std::string junk(4096, 'x');
		std::fwrite(junk.data(), 1, junk.size(), file);
		std::fclose(file);
	}
	const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
	REQUIRE(fd >= 0);
	auto track = Track::open(fd, ear::SampleRate::fixed<kGraphRate>());
	REQUIRE_FALSE(track);
	CHECK_FALSE(track.error().empty());
}
