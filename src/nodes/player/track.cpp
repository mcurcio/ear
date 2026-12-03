#include "track.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/log.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

namespace ear::nodes::player {
namespace {

constexpr int kAvioBufferBytes = 64 * 1024;
constexpr std::uint32_t kMostChannels = 64;

std::string avWords(int code) {
	char text[AV_ERROR_MAX_STRING_SIZE] = {};
	av_strerror(code, text, sizeof text);
	return text;
}

// The descriptor behind FFmpeg's custom I/O: the framework opened it beneath the media folder, so FFmpeg never sees a
// path and opens nothing itself.
int readFd(void* opaque, std::uint8_t* buffer, int size) {
	const int fd = *static_cast<int*>(opaque);
	for (;;) {
		const ssize_t got = ::read(fd, buffer, static_cast<std::size_t>(size));
		if (got > 0) return static_cast<int>(got);
		if (got == 0) return AVERROR_EOF;
		if (errno != EINTR) return AVERROR(errno);
	}
}

std::int64_t seekFd(void* opaque, std::int64_t offset, int whence) {
	const int fd = *static_cast<int*>(opaque);
	if (whence == AVSEEK_SIZE) {
		struct stat st{};
		return ::fstat(fd, &st) == 0 ? static_cast<std::int64_t>(st.st_size) : AVERROR(errno);
	}
	const off_t at = ::lseek(fd, static_cast<off_t>(offset), whence & ~AVSEEK_FORCE);
	return at < 0 ? AVERROR(errno) : static_cast<std::int64_t>(at);
}

struct FormatCloser {
	void operator()(AVFormatContext* format) const noexcept { avformat_close_input(&format); }
};
struct IoCloser {
	void operator()(AVIOContext* io) const noexcept {
		if (io != nullptr) av_freep(static_cast<void*>(&io->buffer));
		avio_context_free(&io);
	}
};
struct CodecCloser {
	void operator()(AVCodecContext* codec) const noexcept { avcodec_free_context(&codec); }
};
struct SwrCloser {
	void operator()(SwrContext* swr) const noexcept { swr_free(&swr); }
};
struct PacketCloser {
	void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); }
};
struct FrameCloser {
	void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); }
};

class FfmpegTrack final : public Track {
public:
	explicit FfmpegTrack(int fd) : fd_(fd) {}
	~FfmpegTrack() override {
		// The format context reads through the I/O context, so it goes first; the descriptor last.
		format_.reset();
		io_.reset();
		if (fd_ >= 0) ::close(fd_);
	}
	FfmpegTrack(const FfmpegTrack&) = delete;
	FfmpegTrack& operator=(const FfmpegTrack&) = delete;

	std::expected<void, std::string> open(std::uint32_t outRate) {
		outRate_ = outRate;
		auto* buffer = static_cast<std::uint8_t*>(av_malloc(kAvioBufferBytes));
		if (buffer == nullptr) return std::unexpected(std::string("out of memory"));
		io_.reset(avio_alloc_context(buffer, kAvioBufferBytes, 0, &fd_, &readFd, nullptr, &seekFd));
		if (!io_) {
			av_free(buffer);
			return std::unexpected(std::string("out of memory"));
		}
		AVFormatContext* format = avformat_alloc_context();
		if (format == nullptr) return std::unexpected(std::string("out of memory"));
		format->pb = io_.get();
		format->flags |= AVFMT_FLAG_CUSTOM_IO;
		if (const int rc = avformat_open_input(&format, nullptr, nullptr, nullptr); rc < 0)
			return std::unexpected(avWords(rc)); // avformat_open_input freed it
		format_.reset(format);
		if (const int rc = avformat_find_stream_info(format, nullptr); rc < 0) return std::unexpected(avWords(rc));
		const AVCodec* decoder = nullptr;
		stream_ = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
		if (stream_ < 0 || decoder == nullptr) return std::unexpected(std::string("no audio stream"));
		const AVStream* stream = format->streams[stream_];
		for (unsigned i = 0; i < format->nb_streams; ++i)
			if (static_cast<int>(i) != stream_) format->streams[i]->discard = AVDISCARD_ALL;
		codec_.reset(avcodec_alloc_context3(decoder));
		if (!codec_) return std::unexpected(std::string("out of memory"));
		if (const int rc = avcodec_parameters_to_context(codec_.get(), stream->codecpar); rc < 0)
			return std::unexpected(avWords(rc));
		codec_->pkt_timebase = stream->time_base;
		if (const int rc = avcodec_open2(codec_.get(), decoder, nullptr); rc < 0) return std::unexpected(avWords(rc));
		const int channels = codec_->ch_layout.nb_channels;
		if (channels < 1 || static_cast<std::uint32_t>(channels) > kMostChannels)
			return std::unexpected(std::to_string(channels) + " channels (at most 64)");
		if (codec_->sample_rate <= 0) return std::unexpected(std::string("no sample rate"));
		channels_ = static_cast<std::uint32_t>(channels);
		sourceRate_ = static_cast<std::uint32_t>(codec_->sample_rate);
		timeBase_ = stream->time_base;
		packet_.reset(av_packet_alloc());
		frame_.reset(av_frame_alloc());
		if (!packet_ || !frame_) return std::unexpected(std::string("out of memory"));
		return resetResampler();
	}

	std::uint32_t sourceChannels() const noexcept override { return channels_; }
	std::uint32_t sourceRate() const noexcept override { return sourceRate_; }
	const std::string& error() const noexcept override { return error_; }

	std::uint32_t read(std::span<float> out, std::uint32_t frames) override {
		std::uint32_t given = 0;
		while (given < frames) {
			if (pendingFrames() == 0 && !refill()) break;
			const std::uint32_t take = std::min(frames - given, pendingFrames());
			std::copy_n(pending_.begin() + static_cast<std::ptrdiff_t>(pendingAt_ * kStereo), take * kStereo,
			            out.begin() + static_cast<std::ptrdiff_t>(given * kStereo));
			pendingAt_ += take;
			given += take;
		}
		return given;
	}

	std::expected<void, std::string> seek(double seconds) override {
		seconds = std::max(0.0, seconds);
		const auto target = static_cast<std::int64_t>(std::llround(seconds * AV_TIME_BASE));
		if (const int rc = av_seek_frame(format_.get(), -1, target, AVSEEK_FLAG_BACKWARD); rc < 0)
			return std::unexpected(avWords(rc));
		avcodec_flush_buffers(codec_.get());
		pending_.clear();
		pendingAt_ = 0;
		decoderDone_ = false;
		flushed_ = false;
		ended_ = false;
		// Frames before the target are decoded and dropped, so the seek lands on the frame wherever the demuxer's
		// backward seek put the packet (a keyframe, for compressed audio, before the target).
		dropUntil_ = av_rescale_q(target, AV_TIME_BASE_Q, timeBase_);
		return resetResampler();
	}

private:
	std::uint32_t pendingFrames() const noexcept {
		return static_cast<std::uint32_t>(pending_.size() / kStereo) - pendingAt_;
	}

	std::expected<void, std::string> resetResampler() {
		SwrContext* swr = nullptr;
		// Resampled and made stereo in one pass (docs/node-types.md#player): libswresample's matrix downmixes by the
		// layout's speakers. A layout the decoder does not name (no order, or a count it disagrees with) is taken
		// as FFmpeg's default for its channel count.
		AVChannelLayout layout = AV_CHANNEL_LAYOUT_STEREO;
		AVChannelLayout in{};
		av_channel_layout_copy(&in, &codec_->ch_layout);
		if (in.order == AV_CHANNEL_ORDER_UNSPEC || in.nb_channels != static_cast<int>(channels_)) {
			av_channel_layout_uninit(&in);
			av_channel_layout_default(&in, static_cast<int>(channels_));
		}
		const int rc = swr_alloc_set_opts2(&swr, &layout, AV_SAMPLE_FMT_FLT, static_cast<int>(outRate_), &in,
		                                   codec_->sample_fmt, codec_->sample_rate, 0, nullptr);
		av_channel_layout_uninit(&in);
		av_channel_layout_uninit(&layout);
		if (rc < 0) return std::unexpected(avWords(rc));
		swr_.reset(swr);
		// A mono track plays at its level on both sides (libswresample's own mono matrix lowers it by 3 dB, as a centre
		// speaker's share). Every other matrix is scaled so no output sums past full scale (a 5.1 downmix would).
		if (channels_ == 1) {
			constexpr std::array<double, 2> bothSides{1.0, 1.0}; // out x in: left and right each take the one channel
			if (const int set = swr_set_matrix(swr, bothSides.data(), 1); set < 0) return std::unexpected(avWords(set));
		}
		av_opt_set_double(swr, "rematrix_maxval", 1.0, 0);
		// A good sinc: 32 taps and a cut-off just under the narrower band, libswresample's documented quality knobs.
		av_opt_set_int(swr, "filter_size", 32, 0);
		av_opt_set_double(swr, "cutoff", 0.97, 0);
		if (const int init = swr_init(swr); init < 0) return std::unexpected(avWords(init));
		return {};
	}

	// Decodes and resamples until something is pending or the file ended; false at the end.
	bool refill() {
		pending_.clear();
		pendingAt_ = 0;
		while (!ended_) {
			if (!decoderDone_) {
				const int rc = avcodec_receive_frame(codec_.get(), frame_.get());
				if (rc == 0) {
					convert(frame_.get());
					av_frame_unref(frame_.get());
					if (!pending_.empty()) return true;
					continue;
				}
				if (rc == AVERROR_EOF) {
					decoderDone_ = true;
					continue;
				}
				if (rc != AVERROR(EAGAIN)) {
					fail(rc);
					continue;
				}
				if (!feed()) continue;
				continue;
			}
			// The decoder is drained: what the resampler still holds is the file's last frames.
			if (!flushed_) {
				flushed_ = true;
				convert(nullptr);
				if (!pending_.empty()) return true;
			}
			ended_ = true;
		}
		return false;
	}

	// One packet into the decoder, or the end of the file; false when nothing was sent and the loop should look again.
	bool feed() {
		for (;;) {
			const int rc = av_read_frame(format_.get(), packet_.get());
			if (rc == AVERROR_EOF) {
				avcodec_send_packet(codec_.get(), nullptr);
				return true;
			}
			if (rc < 0) {
				fail(rc);
				avcodec_send_packet(codec_.get(), nullptr);
				return true;
			}
			if (packet_->stream_index != stream_) {
				av_packet_unref(packet_.get());
				continue;
			}
			const int sent = avcodec_send_packet(codec_.get(), packet_.get());
			av_packet_unref(packet_.get());
			// A packet the decoder refuses as damaged is skipped, as players do; only the reader's errors end a track.
			if (sent < 0 && sent != AVERROR(EAGAIN) && sent != AVERROR_INVALIDDATA) {
				fail(sent);
				avcodec_send_packet(codec_.get(), nullptr);
			}
			return true;
		}
	}

	void fail(int code) {
		if (error_.empty()) error_ = avWords(code);
		decoderDone_ = true;
	}

	void convert(AVFrame* frame) {
		const std::uint8_t** in = nullptr;
		int inFrames = 0;
		if (frame != nullptr) {
			inFrames = frame->nb_samples;
			in = const_cast<const std::uint8_t**>(frame->extended_data);
			if (dropUntil_ != std::numeric_limits<std::int64_t>::min()) {
				const std::int64_t pts = frame->best_effort_timestamp;
				if (pts != AV_NOPTS_VALUE) {
					const std::int64_t end =
						pts + av_rescale_q(inFrames, AVRational{1, codec_->sample_rate}, timeBase_);
					if (end <= dropUntil_) return; // wholly before the target
					const std::int64_t skip = av_rescale_q(std::max<std::int64_t>(0, dropUntil_ - pts), timeBase_,
					                                       AVRational{1, codec_->sample_rate});
					dropUntil_ = std::numeric_limits<std::int64_t>::min();
					if (skip > 0) {
						dropFront(frame, static_cast<int>(std::min<std::int64_t>(skip, inFrames)));
						in = const_cast<const std::uint8_t**>(dropped_.data());
						inFrames -= static_cast<int>(std::min<std::int64_t>(skip, inFrames));
					}
				} else {
					dropUntil_ = std::numeric_limits<std::int64_t>::min();
				}
			}
		}
		const int room = swr_get_out_samples(swr_.get(), inFrames);
		if (room <= 0) return;
		pending_.resize(static_cast<std::size_t>(room) * kStereo);
		auto* out = reinterpret_cast<std::uint8_t*>(pending_.data());
		const int made = swr_convert(swr_.get(), &out, room, in, inFrames);
		if (made < 0) {
			fail(made);
			pending_.clear();
			return;
		}
		pending_.resize(static_cast<std::size_t>(made) * kStereo);
	}

	// The data pointers of `frame` moved on by `skip` samples, planar or packed, into dropped_.
	void dropFront(const AVFrame* frame, int skip) {
		const auto format = static_cast<AVSampleFormat>(frame->format);
		const int bytes = av_get_bytes_per_sample(format);
		const bool planar = av_sample_fmt_is_planar(format) != 0;
		const int planes = planar ? static_cast<int>(channels_) : 1;
		const int step = planar ? bytes * skip : bytes * skip * static_cast<int>(channels_);
		dropped_.assign(static_cast<std::size_t>(planes), nullptr);
		for (int p = 0; p < planes; ++p) dropped_[static_cast<std::size_t>(p)] = frame->extended_data[p] + step;
	}

	int fd_;
	std::unique_ptr<AVIOContext, IoCloser> io_;
	std::unique_ptr<AVFormatContext, FormatCloser> format_;
	std::unique_ptr<AVCodecContext, CodecCloser> codec_;
	std::unique_ptr<SwrContext, SwrCloser> swr_;
	std::unique_ptr<AVPacket, PacketCloser> packet_;
	std::unique_ptr<AVFrame, FrameCloser> frame_;
	int stream_ = -1;
	AVRational timeBase_{1, 1};
	std::uint32_t outRate_ = 0;
	std::uint32_t channels_ = 0;
	std::uint32_t sourceRate_ = 0;
	std::vector<float> pending_;
	std::uint32_t pendingAt_ = 0;
	std::vector<std::uint8_t*> dropped_;
	std::int64_t dropUntil_ = std::numeric_limits<std::int64_t>::min();
	bool decoderDone_ = false;
	bool flushed_ = false;
	bool ended_ = false;
	std::string error_;
};

} // namespace

std::expected<std::unique_ptr<Track>, std::string> Track::open(int fd, SampleRate outRate) {
	// FFmpeg's own log would bypass the node handle; every failure it matters for comes back as a returned error
	// instead, which the node reports (docs/node-types.md#player). Its level is the process's: no other part of ear
	// uses FFmpeg in-process.
	static std::once_flag quiet;
	std::call_once(quiet, [] { av_log_set_level(AV_LOG_QUIET); });
	auto track = std::make_unique<FfmpegTrack>(fd);
	if (auto opened = track->open(outRate.hz()); !opened) return std::unexpected(std::move(opened.error()));
	return track;
}

} // namespace ear::nodes::player
