// The logs and the ear-wide diagnostics on their way to the control thread (docs/control-port.md#logs,
// docs/control-port.md#graph-diagnostics, docs/architecture.md#the-feed-beside-the-gateway): StatusLog tells the feed every log record and
// every ear-wide diagnostic, from whatever thread wrote it, and the feed keeps the newest lines in one ring for every
// session and the ear-wide entries for the run, then rings its wake. It crosses beside the gateway, not through it:
// these records start off the main loop, and the watchdog's are written precisely while the main loop cannot run.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "ear/control/rpc.hpp"
#include "ear/control/status_log.hpp"
#include "ear/core/log.hpp"
namespace ear::control {
/// How the feed wakes the control thread: one non-blocking ring, from any thread, under the feed's lock (an eventfd in
/// ear_server). Rung at most once until read.
class FeedWake {
public:
	virtual void ring() noexcept = 0;

protected:
	~FeedWake() = default;
};
/// The level a client writes in logs.subscribe's minLevel: debug, info, warn or error; none for another word.
std::optional<LogLevel> logLevelNamed(std::string_view name) noexcept;
class ControlFeed final : public LogLineListener, public GraphDiagnosticListener {
public:
	/// The ring: the newest lines, at most this many and this much text; the oldest leaves first.
	static constexpr std::size_t ringLines = 500;
	static constexpr std::size_t ringBytes = 256 * 1024;
	/// `epoch`: 16 hex digits, the run's; empty: a random one.
	explicit ControlFeed(FeedWake& wake, std::string epoch = {});
	ControlFeed(const ControlFeed&) = delete;
	ControlFeed& operator=(const ControlFeed&) = delete;
	~ControlFeed();

	/// Any thread (StatusLog's lock held): the line encoded once, kept in the ring with the wire's next seq.
	void logged(const LogLine& line) override;
	/// Any thread (StatusLog's lock held): the entry of its code and subject replaced, a condition opened or ended.
	void diagnosed(const GraphDiagnosticNote& note) override;

	/// A line as the wire carries it, encoded once (docs/control-port.md#logs).
	struct Line {
		std::uint64_t seq;
		LogLevel level;
		std::shared_ptr<const std::string> encoded;
		/// The lines kept before this one at each level or above (by LogLevel), so a cursor the ring overtook knows how
		/// many due lines it missed.
		std::array<std::uint64_t, 4> dueBefore;
	};
	/// Where a session's reading stands: the next seq it takes, and how many lines at its level or above were kept
	/// before that seq.
	struct Cursor {
		std::uint64_t seq = 1;
		std::uint64_t dueBefore = 0;
	};
	/// What one read took: the lines at `minLevel` or above, and how many due lines left the ring before the cursor
	/// reached them.
	struct Taken {
		std::vector<std::shared_ptr<const std::string>> lines;
		std::uint64_t missed = 0;
		Cursor next;
	};
	/// Any thread. The run's epoch.
	const std::string& epoch() const noexcept { return epoch_; }
	/// The whole ring at `minLevel` or above, and the cursor after its newest line.
	Taken all(LogLevel minLevel) const;
	/// From `from`, up to `maxLines` lines and `maxBytes` of encoded text (one line at least).
	Taken take(const Cursor& from, LogLevel minLevel, std::size_t maxLines, std::size_t maxBytes) const;

	/// One ear-wide entry, encoded once: its JSON as the Graph's diagnostics carry it, its graph.diagnostic, and the
	/// feed's version when it last changed.
	struct Entry {
		std::uint64_t version;
		std::string code;
		std::string subject;
		std::shared_ptr<const std::string> json;         // the entry alone
		std::shared_ptr<const std::string> notification; // graph.diagnostic
	};
	/// The kept entries, in the order each was first told, and the version they make up.
	struct Entries {
		std::vector<Entry> entries;
		std::uint64_t version = 0;
	};
	Entries diagnostics() const;

private:
	struct Kept;
	FeedWake& wake_;
	const std::string epoch_;
	mutable std::mutex mutex_;
	std::deque<Line> ring_;                   // under mutex_
	std::size_t bytes_ = 0;                   // under mutex_: the ring's encoded text
	std::uint64_t nextSeq_ = 1;               // under mutex_
	std::array<std::uint64_t, 4> dueTotal_{}; // under mutex_: lines kept at each level or above
	std::vector<std::unique_ptr<Kept>> kept_; // under mutex_
	std::uint64_t version_ = 0;               // under mutex_
};
/// One logs notification: {"lines", "missed"?} (missed only when above 0).
std::string encodeLogs(const std::vector<std::shared_ptr<const std::string>>& lines, std::uint64_t missed);
/// logs.subscribe's result: {"epoch", "lines"}.
std::string encodeLogsResult(const RpcId& id, const std::string& epoch,
                             const std::vector<std::shared_ptr<const std::string>>& lines);
} // namespace ear::control
