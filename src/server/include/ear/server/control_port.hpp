#pragma once
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include "ear/control/control_feed.hpp"
#include "ear/control/gateway.hpp"
#include "ear/control/sound_cards.hpp"
#include "ear/control/type_schemas.hpp"
#include "ear/core/levels.hpp"
#include "ear/server/control_thread.hpp"
// No Boost type in this header: Beast and Asio stay private to ear_server.
namespace ear::server {
struct ControlPortSettings {
	std::string address;                   // --control-address, default "0.0.0.0"
	std::uint16_t port;                    // --control-port, default 7777; 0: any free port
	std::filesystem::path webRoot;         // --web-root, default <directory of ear>/web
	std::vector<std::string> allowedHosts; // --allowed-host (repeatable): DNS names Host may use
};
struct ControlPortError {
	std::string detail;
};
/// Realtime-safe bell: a non-blocking eventfd, rung at most once until the control thread
/// answers it. Made before the port blocks, which ring it.
class LevelBell final : public LevelWake {
public:
	LevelBell(); // throws std::system_error
	~LevelBell();
	void levelsPublished() noexcept override;
	int fd() const noexcept;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};
/// The feed's bell (docs/control-port.md#logs): a non-blocking eventfd any thread rings under the feed's lock, rung
/// at most once until the control thread reads it. Made before the feed, which rings it, and outlives it.
class FeedBell final : public control::FeedWake {
public:
	FeedBell(); // throws std::system_error
	~FeedBell();
	void ring() noexcept override;
	int fd() const noexcept;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};
/// The logs and the ear-wide diagnostics the port serves, and the bell their feed rings. None: logs.subscribe is
/// -32601 and every Graph's diagnostics are [] (some tests).
struct FeedLink {
	control::ControlFeed* feed = nullptr;
	FeedBell* bell = nullptr;
};
/// Port 7777 on the control thread. Every request: its Host's name must be an IP literal,
/// "localhost" or one of allowedHosts (case-insensitive), else 403 (DNS rebinding: a name the
/// operator did not give cannot reach the port). GET/HEAD files from webRoot ("/" is
/// index.html; ".." refused; 404; other methods 405). WebSocket JSON-RPC at /rpc: Origin absent
/// or its host[:port] equal to Host's, else 403 without upgrade. Max message 64 KiB.
class ControlPort final {
public:
	/// Binds and listens, then makes the hub and starts accepting on `thread`. All arguments
	/// outlive the port; `types` (types.get's, encoded at boot) is the hub's own. `cards` answers soundCards.get
	/// (docs/control-port.md#sound-cards), bounded on the control thread's own timers; none: the method is -32601.
	/// `feed` serves logs.subscribe and the Graph's diagnostics, its bell read on the control thread.
	static std::expected<std::unique_ptr<ControlPort>, ControlPortError>
	start(const ControlPortSettings& settings, ControlThread& thread, control::GraphGateway& graph, LevelReader& levels,
	      LevelBell& bell, control::TypeSchemas types = {}, control::SoundCardLister* cards = nullptr,
	      FeedLink feed = {});
	~ControlPort();                      // stop()
	std::uint16_t port() const noexcept; // the bound port
	/// Any thread but the control thread; idempotent. On the control thread: closes the listener
	/// and every connection (WebSocket close 1001), destroys the hub; waits for that.
	void stop();

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
	explicit ControlPort(std::unique_ptr<Impl> impl);
};
} // namespace ear::server
