#pragma once
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include "ear/control/control_feed.hpp"
#include "ear/control/gateway.hpp"
#include "ear/control/sound_cards.hpp"
#include "ear/control/type_schemas.hpp"
#include "ear/core/levels.hpp"
// The protocol per connection (control thread only; docs/control-port.md).
namespace ear::control {
using Message = std::shared_ptr<const std::string>; // encoded once, shared by every client
/// The most messages a session holds read and not yet answered, the running one among them
/// (docs/control-port.md#per-client-limits-and-stopping).
inline constexpr std::size_t sessionFifoBound = 16;
/// Implemented by the transport.
class Outbox {
public:
	/// A response or a graph notification, in order. The transport closes a connection whose
	/// queue is full.
	virtual void send(Message message) = 0;
	/// A complete levels snapshot. Replaces one not yet written (it holds every block, so
	/// nothing is lost).
	virtual void sendLevels(Message message) = 0;
	/// One logs notification, in a slot of its own that holds one and never counts toward the queue's bound
	/// (docs/control-port.md#per-client-limits-and-stopping): the hub sends the next only once `written` ran (on the
	/// control thread, once the transport wrote this one; never, once the connection closes).
	virtual void sendLogs(Message message, std::move_only_function<void()> written) {
		static_cast<void>(message);
		static_cast<void>(written);
	}

protected:
	~Outbox() = default;
};
/// What the hub reads the logs and the ear-wide diagnostics from (docs/control-port.md#logs): the feed, and the control
/// thread's timers its pace runs on. No feed: logs.subscribe is -32601 and the Graph's diagnostics are [].
struct FeedReads {
	ControlFeed* feed = nullptr;
	Timers* timers = nullptr;
};
/// A logs notification takes at most this many lines and this much encoded text from a session's cursor, and the hub
/// drains the feed at most once per logsPace (docs/control-port.md#logs).
inline constexpr std::size_t logsLines = 128;
inline constexpr std::size_t logsBytes = 64 * 1024;
inline constexpr std::chrono::milliseconds logsPace{33};
class ControlHub;
class ControlSession {
public:
	ControlSession(ControlHub& hub, Outbox& out); // attaches
	~ControlSession();                            // detaches; later replies for it are dropped
	/// One text message, read as it arrived. It joins the session's FIFO, whose messages run one at a time in order,
	/// each one's commands in one gateway run(); `done` runs once the FIFO has room for another (at once, or once one
	/// is answered while it holds sessionFifoBound): the transport reads the next message only then. A session
	/// destroyed with messages in its FIFO still runs them in order, their replies dropped.
	void received(std::string text, std::move_only_function<void()> done);

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};
/// Sessions, subscriptions, the event stream and levels. Control thread only, construction
/// included. graph.subscribe: the session gets graph events after its snapshot, never before;
/// graphFile.subscribe: graphFile.changed after its snapshot, never before. A batch's subscribe
/// snapshots run after its other commands, in request order. logs.subscribe, levels.subscribe and types.get are answered here,
/// without the main loop; every Graph a session sends carries `types`' hash as typeSchemaHash. soundCards.get is
/// answered here too, from `cards`' lister (docs/control-port.md#sound-cards): one read at a time, every request made
/// while it is in flight answered by it, each refused sound-cards-timeout soundCardsBound after it was taken; a
/// message holding one is answered once its list (or its refusal) and its other commands' results are all in. Every
/// Graph it sends carries the feed's ear-wide entries as `diagnostics`, as they are when it is sent; a graph-subscribed
/// session gets each later change after it (docs/control-port.md#graph-diagnostics).
class ControlHub final : public EventSink {
public:
	ControlHub(GraphGateway& graph, LevelReader& levels, TypeSchemas types = {}, SoundCardReads cards = {},
	           FeedReads feed = {}); // calls graph.watch(*this)
	~ControlHub();
	void graphChanged(GraphEvent event) override; // encoded once, to graph-subscribed sessions
	/// Encoded once (encodeGraphFileChanged), to graphFile-subscribed sessions.
	void graphFileChanged(GraphFileChanged change) override;
	/// Encoded once (encodeGestureChanged), addressed by phase (docs/control-port.md#gesturechanged).
	void gestureChanged(GestureNote note) override;
	void levelsPublished(); // latestLevels(), encode once, sendLevels
	/// The feed's wake rang: each ear-wide entry changed since a graph-subscribed session's last as graph.diagnostic,
	/// at once; and each logs session whose slot is free one logs from its cursor, at most once per logsPace.
	void fed();

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};
} // namespace ear::control
