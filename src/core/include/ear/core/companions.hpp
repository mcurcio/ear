// Companions (docs/architecture.md#companions): what a type asks for on an inside bank (the engine companions' shapes;
// the ring companions' shapes are sink.hpp's and source.hpp's), the closed list of kinds and their readiness deadlines,
// a companion as the wire sees it, and the engine companions' adapter interface.
//
// Who uses what: NodeHost and ear_pipewire's adapters the shapes and the engine companions' interfaces
// (docs/engine.md#engine-companions; a type's side, docs/writing-a-node-type.md#engine-companions); NodeHost's
// deadlines the kinds' readiness bounds (docs/engine.md#readiness-deadlines); NodeHost's latency plan the module-run
// converters' latency rule; and NodeHost, CounterWatch and the control port a node's companion list (CompanionView,
// NodeCompanionsListener: docs/engine.md#companions-in-a-nodes-list, docs/control-port.md#companions).
// Pure: nothing but the standard library and ear_core.
#pragma once
#include <chrono>
#include <concepts>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include "ear/core/claims.hpp"
#include "ear/core/graph_spec.hpp"
#include "ear/core/latency.hpp"
#include "ear/core/node_type.hpp"
#include "ear/core/rtp_receiver.hpp"
#include "ear/core/sound_card.hpp"
#include "ear/core/status_declarations.hpp"
namespace ear {

// ---- What a type asks for (CreateOf::attach) ----

/// A sound card on an inside bank: playback on an inside output bank, capture on an inside input bank (the direction is
/// the bank's, checked at compile time), one channel per port of the bank, opened at the graph frequency.
struct SoundCardShape {
	CardId card;
};

/// An RTP receiver on an inside input bank, one channel per port of the bank (1-64). Every member is checked by the
/// type's parse; the framework passes none of them on unparsed.
struct RtpReceiverShape {
	RtpAddress address;
	std::uint16_t port; // UDP port, 1-65535
	RtpEncoding encoding;
	SampleRate rate; // the sender's own rate (8000-192000 Hz from the rtp type), not the graph's: resampled to the
					 // graph frequency when it differs
	std::uint32_t latencyMs; // the receive buffer, 1-1000; declared upstream of the bank by the framework
};

/// The samples a pipe receiver reads from its FIFO: signed, interleaved, little-endian, one closed choice per program
/// mode, never PipeWire's "auto" (docs/engine.md#pipe-receivers).
enum class PipeFormat { s16le, s32le };

/// A pipe receiver on an inside input bank, one channel per port of the bank: PipeWire's pipe module in source mode
/// reading a FIFO the framework names (CompanionTarget::fifo; CreateOf::attach returns it as a program's part) and a program writes. Every member is a
/// closed value of the type's own; the framework passes none of them on unparsed.
struct PipeReceiverShape {
	PipeFormat format;
	SampleRate rate; // the writer's own rate, not the graph's: resampled to the graph frequency when it differs
};

/// An engine companion's shape, as NodeHost keeps it until the block is ready.
using EngineCompanionShape = std::variant<SoundCardShape, RtpReceiverShape, PipeReceiverShape>;

// ---- Module-run converters (docs/engine.md#module-run-converters) ----

/// What a module-run converter's module buffers beyond its bank, at the graph rate: the one latency rule for every
/// module-run converter (its module owns the stream, its buffer and its resampler, and its ports report 0), which
/// NodeHost's latency plan enters as `beyond` the bank (docs/engine.md#latency-per-bank-pair). A module-run shape is
/// one this has an overload for; RtpReceiverShape's is its latencyMs, in whole frames through `graph`.
Delay moduleRunDelay(const RtpReceiverShape& shape, FrameClock graph) noexcept;
/// What PipeWire 1.4.2's pipe module buffers before it plays: a fixed target of this many frames at the writer's rate
/// (module-pipe-tunnel.c, `target_buffer = 8192 * frame_size`), which no argument changes. Its one home.
inline constexpr std::uint32_t pipeReceiverBufferFrames = 8'192;
/// A pipe receiver's: pipeReceiverBufferFrames at `shape.rate`, in whole graph frames through `graph`, least and most
/// alike.
Delay moduleRunDelay(const PipeReceiverShape& shape, FrameClock graph) noexcept;
/// A shape whose engine companion is a module-run converter: it says what its module buffers. A card is not one: it
/// reports its own latency through its links.
template <class Shape>
concept ModuleRunShape = requires(const Shape& shape, FrameClock graph) {
	{ moduleRunDelay(shape, graph) } -> std::same_as<Delay>;
};
static_assert(ModuleRunShape<RtpReceiverShape> && ModuleRunShape<PipeReceiverShape> && !ModuleRunShape<SoundCardShape>);

// ---- Claims (docs/writing-a-node-type.md#claims) ----

/// What an engine companion holds ear-wide while it lives, by its shape: a rule beside moduleRunDelay, so NodeHost names
/// no shape's field to claim it. Each is judged with the configuration's other claims, before anything is opened. An
/// RTP receiver holds its UDP port, whatever its address: two on one port are refused even for two multicast groups,
/// until a multicast test exists (docs/node-types.md#rtp). A receiver on a group carries it, so the port is probed as
/// the receiver binds it (PortProbe::udp).
std::vector<Claim> claimsOf(const RtpReceiverShape& shape);
/// None: whether a card's device needs one waits on a check on the hardware (docs/writing-a-node-type.md#claims).
std::vector<Claim> claimsOf(const SoundCardShape& shape);
/// None: its FIFO's path is unique to its configuration (runtimePath, program.hpp), so no other holder can name it.
std::vector<Claim> claimsOf(const PipeReceiverShape& shape);

// ---- The kinds ----

/// The closed list (docs/architecture.md#companions: a kind changes what the framework promises). Engine kinds are
/// PipeWire nodes joined to the block by links; ring kinds are played or tapped by the block itself, in its own cycle.
enum class CompanionKind { cardPlayback, cardCapture, rtpReceiver, pipeReceiver, sink, source };
/// "card-playback" | "card-capture" | "rtp-receiver" | "pipe-receiver" | "sink" | "source": the wire's `kind`, the one
/// home of these.
std::string_view companionKindName(CompanionKind kind) noexcept;
/// Whether the kind is an engine node of its own (cards, the RTP receiver, the pipe receiver) rather than a ring the
/// block serves.
constexpr bool isEngineKind(CompanionKind kind) noexcept {
	return kind == CompanionKind::cardPlayback || kind == CompanionKind::cardCapture ||
	       kind == CompanionKind::rtpReceiver || kind == CompanionKind::pipeReceiver;
}

/// How long a companion may take to become ready, from its request, so a node never waits for good on something that
/// will never be ready (docs/engine.md#readiness-deadlines): a card's PCM running and linked, an RTP receiver's node
/// running and linked, a sink's consumer begun. Past it the companion is lost with its kind's reason and the node
/// fails. A source is ready when made and has none.
inline constexpr std::chrono::milliseconds cardReadinessBound{10'000};
inline constexpr std::chrono::milliseconds rtpReceiverReadinessBound{5'000};
/// A pipe receiver's node running and linked: its module makes the FIFO and reads it at load, so only an engine that
/// refuses the module misses it.
inline constexpr std::chrono::milliseconds pipeReceiverReadinessBound{5'000};
inline constexpr std::chrono::milliseconds sinkReadinessBound{5'000};
/// The bound for `kind`; std::nullopt for a source.
std::optional<std::chrono::milliseconds> readinessBound(CompanionKind kind) noexcept;

/// The least time between two lists CounterWatch re-tells for a node whose companions' counters moved, and between two
/// ear.sink-dropped or ear.source-shortfall records of one companion (docs/engine.md#reporting-the-counters).
inline constexpr std::chrono::milliseconds companionCounterPace{1'000};
inline constexpr std::chrono::milliseconds companionDropDiagnosticPace{10'000};

// ---- A companion as the wire and the editor see it ----

/// One entry of a node's companion list (docs/engine.md#companions-in-a-nodes-list; on the wire, the feature
/// `companions`: docs/control-port.md#companions).
struct CompanionView {
	/// An engine kind's engine node ("<node>.playback", "<node>.capture", "<node>.rtp", "<node>.pipe"); a ring kind's
	/// "<node>.<bank>".
	NodeName name;
	CompanionKind kind;
	std::string bank; // the inside bank it joins: inside banks appear nowhere else on the wire
	bool ready = false;
	/// A companion a change in place replaces make-before-break, until the commit point destroys it: listed before its
	/// replacement, which shares its name for a moment (docs/control-port.md#companions).
	bool retiring = false;
	std::optional<std::uint64_t> dropped{};   // a sink: frames its ring had no room for, this configuration
	std::optional<std::uint64_t> shortfall{}; // a source: frames played as zeros while its writer was not idle
	friend bool operator==(const CompanionView&, const CompanionView&) = default;
};

/// Told a node's whole list whenever it changes (docs/engine.md#companions-in-a-nodes-list): by NodeHost when an entry
/// is added or removed or its `ready` changed, and by CounterWatch when a counter moved (at most once per
/// companionCounterPace). Main thread. A list that shows a companion ready is told before the health change its
/// readiness allowed; a teardown tells an empty list after the health that began it. Only for the node a client holds
/// (never a superseded node). `companions` lives only for the call.
class NodeCompanionsListener {
public:
	virtual void companionsChanged(const NodeName& node, std::span<const CompanionView> companions) = 0;

protected:
	~NodeCompanionsListener() = default;
};

// ---- Engine companions (ear_pipewire implements the adapters) ----

/// An engine companion: a PipeWire node a configuration asked for (a sound card or an RTP receiver), plus the links
/// joining its channels to the block's inside ports. Destroying it (main thread) removes both, in any state, and tells
/// nothing.
class EngineCompanion {
public:
	virtual ~EngineCompanion() = default;
};

/// One engine companion's lifecycle, the same for every engine kind (main thread).
class EngineCompanionEvents {
public:
	/// It runs (a card's PCM runs; a receiver's socket is bound) and every channel is linked to its block port; at most
	/// once.
	virtual void ready() = 0;
	/// At most once, before or after ready, never inside make(). Its engine node and links are already destroyed when it
	/// is told, so it no longer clocks or holds any part of the graph. Destroying the EngineCompanion inside lost() is
	/// allowed (not inside ready()): the adapter touches nothing of it after telling (NodeHost tears a failed
	/// configuration down in the same call).
	virtual void lost(std::string detail) = 0;
	/// As lost, when what ended it was ear's own bug in one of its callbacks (docs/architecture.md#faults-by-owner): the
	/// node fails lost with `detail` (internalErrorDetail's) rather than engine-refused. At most once, instead of lost.
	virtual void faulted(std::string detail) { lost(std::move(detail)); }
	/// A fact its kind tells about itself, now `value`: told whenever it changes, and once with its first value. The
	/// framework copies it into the node's writer::companion field that names this companion's bank and the fact, if
	/// there is one (docs/writing-a-node-type.md#status-fields). Only an RTP receiver tells one (receiving); the default
	/// hears nothing.
	virtual void told(CompanionFact fact, bool value) {
		static_cast<void>(fact);
		static_cast<void>(value);
	}

protected:
	~EngineCompanionEvents() = default;
};

/// Where an engine companion goes, worked out by the framework from the bank: its one engine name, the block it joins
/// (its name, and its engine node's global id, PortBlock::blockId, which its links name:
/// docs/architecture.md#phases-states-and-what-is-wanted), the bank's direction, and the block's ports it joins,
/// channel i to blockPorts[i], and the inside bank's name, which NodeHost keeps for the companion it asked for (an
/// adapter in the engine reads its ports; the type harness's fake reads the name, so it never works a bank out again).
struct CompanionTarget {
	NodeName engineNode;              // "<node>.playback" | "<node>.capture" | "<node>.rtp" | "<node>.pipe"
	NodeName blockNode;               // the node's name, its block's
	Direction bank;                   // the inside bank's: output (the companion reads the block), input (it feeds it)
	std::vector<PortName> blockPorts; // the bank's ports
	AudioFormat format;
	std::uint32_t blockId = 0xFFFFFFFFU; // PortBlock::blockId; no id: the join cannot link and the companion is lost
	std::string insideBank{};            // the inside bank's name: one engine companion per bank
	/// A pipe receiver's FIFO: runtimePath(<runtime folder>, node, configuration, "<bank>.fifo"), which does not exist
	/// yet (its module makes it, and removes it when destroyed). Empty for every other kind.
	std::string fifo{};
};

/// One engine kind's adapter. Each strips nothing it did not set: it never sets node.force-quantum, node.force-rate,
/// node.lock-quantum or node.lock-rate, and a test seam that would is refused, so no node can change every block's
/// cycle (docs/engine.md#the-quantum-guard).
///  - SoundCardShape: one ALSA adapter for shape.card with blockPorts.size() channels at format.rate, playback when
///    target.bank is output, capture when input. It joins the graph's clock only through its links to the block, made
///    once its PCM runs.
///  - RtpReceiverShape: one libpipewire-module-rtp-source node receiving the stream the shape names, with
///    blockPorts.size() channels. It follows the graph's clock and never drives it; its channels are linked once it
///    runs (its socket is bound). Packets that stop or never come change nothing: it stays ready and its channels are
///    silent.
template <class Shape> class EngineCompanionAdapter {
public:
	/// Main thread; only once port block `target.blockNode` is ready (its ports exist, and target.blockId is its id).
	/// NodeHost calls it inside its per-turn flush (docs/architecture.md#isolation): a ready() told inside it is heard
	/// once it returned.
	virtual std::unique_ptr<EngineCompanion> make(const CompanionTarget& target, const Shape& shape,
	                                              EngineCompanionEvents& events) = 0;

protected:
	~EngineCompanionAdapter() = default;
};
using SoundCardCompanions = EngineCompanionAdapter<SoundCardShape>;
using RtpReceiverCompanions = EngineCompanionAdapter<RtpReceiverShape>;
/// PipeReceiverShape: one libpipewire-module-pipe-tunnel node in source mode reading the FIFO at CompanionTarget::fifo
/// (which it makes, and removes when it is destroyed), with blockPorts.size() channels of `shape.format` at
/// `shape.rate`. It follows the graph's clock and never drives it, and never pauses; a writer that stops or never comes
/// changes nothing: it stays ready and its channels are silent (docs/engine.md#pipe-receivers).
using PipeReceiverCompanions = EngineCompanionAdapter<PipeReceiverShape>;

} // namespace ear
