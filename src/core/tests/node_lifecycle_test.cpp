// The node lifecycle's two pure machines and the aggregate, by table (docs/architecture.md#the-node-lifecycle): every
// event in every block state and every configuration state, the derivation of phase, state, wanted and cause, every
// operation in every phase, and the corner cases found reviewing them.
#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/node_lifecycle.hpp"

using namespace ear;

namespace {

template <class... F> struct Overloaded : F... {
	using F::operator()...;
};
template <class... F> Overloaded(F...) -> Overloaded<F...>;

// ---- The block machine ----

BlockMachine reachBlock(BlockState state) {
	BlockMachine block;
	switch (state) {
	case BlockState::absent:
		break;
	case BlockState::waiting:
		block.on(BlockEvent::addedBehindOlder);
		break;
	case BlockState::made:
		block.on(BlockEvent::added);
		break;
	case BlockState::ready:
		block.on(BlockEvent::added);
		block.on(BlockEvent::ready);
		break;
	case BlockState::lost:
		block.on(BlockEvent::added);
		block.on(BlockEvent::lost, "no driver");
		break;
	case BlockState::gone:
		block.on(BlockEvent::added);
		block.on(BlockEvent::removed);
		break;
	}
	REQUIRE(block.state() == state);
	return block;
}

struct BlockCell {
	BlockState next;
	std::vector<BlockAction> actions;
};

// ---- The configuration machine ----

/// Where a configuration can be, with the facts that change what an event does.
enum class At {
	none,
	readying,
	prepared,
	arming,
	armingStopAsked,
	driving,
	drivingUnfaded,
	fading,
	silencing,
	tearing,
	preparedRested,      // prepared after a stop rested it
	changingFromDriving, // a change in place from driving, before its commit point
	changingFromPrepared,
	committing
};

std::string_view atName(At at) {
	switch (at) {
	case At::none:
		return "none";
	case At::readying:
		return "readying";
	case At::prepared:
		return "prepared";
	case At::arming:
		return "arming";
	case At::armingStopAsked:
		return "arming, stop asked";
	case At::driving:
		return "driving";
	case At::drivingUnfaded:
		return "driving, no output faded";
	case At::fading:
		return "fading";
	case At::silencing:
		return "silencing";
	case At::tearing:
		return "tearing";
	case At::preparedRested:
		return "prepared, rested";
	case At::changingFromDriving:
		return "changing from driving";
	case At::changingFromPrepared:
		return "changing from prepared";
	case At::committing:
		return "committing";
	}
	return "?";
}

ConfigurationMachine reachConfig(At at) {
	if (at == At::preparedRested || at == At::changingFromPrepared) {
		ConfigurationMachine m = reachConfig(At::fading);
		m.on({ConfigEvent::faded, m.barrier()});
		m.on({ConfigEvent::silencedForStop, m.barrier()});
		if (at == At::changingFromPrepared) m.on({ConfigEvent::changeAsked});
		return m;
	}
	if (at == At::changingFromDriving || at == At::committing) {
		ConfigurationMachine m = reachConfig(At::driving);
		m.on({ConfigEvent::changeAsked});
		if (at == At::committing) m.on({ConfigEvent::changeReady});
		return m;
	}
	ConfigurationMachine m;
	if (at == At::none) return m;
	m.on({ConfigEvent::configure, 0, at != At::drivingUnfaded});
	if (at == At::readying) return m;
	m.on({ConfigEvent::resourcesReady});
	if (at == At::prepared) return m;
	m.on({ConfigEvent::drive});
	if (at == At::arming) return m;
	if (at == At::armingStopAsked) {
		m.on({ConfigEvent::stopAsked});
		return m;
	}
	m.on({ConfigEvent::driven, m.barrier()});
	if (at == At::driving || at == At::drivingUnfaded) return m;
	m.on({ConfigEvent::stopAsked});
	if (at == At::fading) return m;
	m.on({ConfigEvent::faded, m.barrier()});
	if (at == At::silencing) return m;
	m.on({ConfigEvent::silenced, m.barrier()});
	return m;
}

ConfigState stateAt(At at) {
	switch (at) {
	case At::none:
		return ConfigState::none;
	case At::readying:
		return ConfigState::readying;
	case At::prepared:
		return ConfigState::prepared;
	case At::arming:
	case At::armingStopAsked:
		return ConfigState::arming;
	case At::driving:
	case At::drivingUnfaded:
		return ConfigState::driving;
	case At::fading:
		return ConfigState::fading;
	case At::silencing:
		return ConfigState::silencing;
	case At::tearing:
		return ConfigState::tearing;
	case At::preparedRested:
		return ConfigState::prepared;
	case At::changingFromDriving:
	case At::changingFromPrepared:
		return ConfigState::changing;
	case At::committing:
		return ConfigState::committing;
	}
	return ConfigState::none;
}

using K = ConfigAction::Kind;

/// A cell: the next state (none: unchanged) and the actions' kinds; drive, fade and silence carry the next number.
struct ConfigCell {
	std::optional<ConfigState> next;
	std::vector<K> actions;
};
const ConfigCell same{std::nullopt, {}};

bool posted(K kind) { return kind == K::drive || kind == K::fade || kind == K::silence; }

// ---- The aggregate ----

/// A node and everything it told and asked, with the completions NodeHost would feed it.
struct Probe {
	NodeAggregate node;
	std::vector<Health> told;
	std::vector<K> asked;
	std::vector<BlockAction> blockAsked;
	std::vector<std::string> dropped;  // every fault's detail the aggregate said it dropped
	std::vector<RecoveryTimer> timers; // recovery's timers, in order
	bool gone = false;
	std::uint64_t version = 1;

	void take(const Actions& actions) {
		for (const NodeAction& action : actions)
			std::visit(Overloaded{[&](BlockAction a) { blockAsked.push_back(a); },
			                      [&](const ConfigAction& a) { asked.push_back(a.kind); },
			                      [&](const Tell& t) { told.push_back(t.health); }, [&](Gone) { gone = true; },
			                      [&](const Dropped& d) { dropped.push_back(d.detail); },
			                      [&](const RecoveryTimer& t) { timers.push_back(t); }},
			           action);
	}
	std::optional<LifecycleReply> take(Operated operated) {
		take(operated.actions);
		return operated.reply;
	}
	void clear() {
		told.clear();
		asked.clear();
		blockAsked.clear();
	}
	bool did(K kind) const {
		for (K k : asked)
			if (k == kind) return true;
		return false;
	}
	bool didBlock(BlockAction kind) const {
		for (BlockAction a : blockAsked)
			if (a == kind) return true;
		return false;
	}
	std::vector<NodePhase> phases() const {
		std::vector<NodePhase> out;
		for (const Health& h : told) out.push_back(h.phase);
		return out;
	}
	Health health() const { return node.health(); }
	NodePhase phase() const { return node.health().phase; }
	/// One completion NodeHost would get next, if any: true when one was fed.
	bool step() {
		const auto n = node.configuration().barrier();
		switch (node.configuration().state()) {
		case ConfigState::readying:
			take(node.resourcesReady());
			return true;
		case ConfigState::arming:
			take(node.driven(n));
			return true;
		case ConfigState::fading:
			take(node.faded(n));
			return true;
		case ConfigState::silencing:
			take(node.silenced(n));
			return true;
		case ConfigState::tearing:
			take(node.closed());
			return true;
		case ConfigState::changing:
			take(node.changeReady());
			return true;
		case ConfigState::committing:
			take(node.committed(n));
			return true;
		default:
			return false;
		}
	}
	void settle() {
		for (int i = 0; i < 64 && step(); ++i) {
		}
		REQUIRE_FALSE(step());
	}
	void add(AddFacts facts = {}) {
		facts.queued.version = version;
		take(node.add(facts));
	}
	void change(std::vector<std::string> keys = {"path"}, ChangeKind kind = ChangeKind::restart) {
		take(node.change({++version, true}, std::move(keys), kind));
	}
	void changeInPlace(std::vector<std::string> keys = {"gain"}) { change(std::move(keys), ChangeKind::inPlace); }
};

std::vector<std::string_view> names(const std::vector<NodePhase>& phases) {
	std::vector<std::string_view> out;
	for (NodePhase p : phases) out.push_back(phaseName(p));
	return out;
}

/// Where the operations' rows start.
enum class Spot {
	added,
	configuring,
	startingBlock, // prepared, the block not ready
	startingDrive, // a drive in flight
	running,
	stoppingStop,
	stoppingRestart,
	stoppingDisable,
	stoppingRemove,
	stopped,
	disabled,
	failed,
	failedLost,
	reconfiguringBeforeCommit, // a change in place from running, before its commit point
	reconfiguringCommitting,   // the same, its commit's invoke in flight
	reconfiguringFromStopped,  // a change in place from stopped, before its commit point
};

std::string_view spotName(Spot spot) {
	switch (spot) {
	case Spot::added:
		return "added";
	case Spot::configuring:
		return "configuring";
	case Spot::startingBlock:
		return "starting, block not ready";
	case Spot::startingDrive:
		return "starting, drive in flight";
	case Spot::running:
		return "running";
	case Spot::stoppingStop:
		return "stopping (stop)";
	case Spot::stoppingRestart:
		return "stopping (restarting)";
	case Spot::stoppingDisable:
		return "stopping (disabling)";
	case Spot::stoppingRemove:
		return "stopping (removing)";
	case Spot::stopped:
		return "stopped";
	case Spot::disabled:
		return "disabled";
	case Spot::failed:
		return "failed, block kept";
	case Spot::failedLost:
		return "failed, block lost";
	case Spot::reconfiguringBeforeCommit:
		return "reconfiguring, before the commit point";
	case Spot::reconfiguringCommitting:
		return "reconfiguring, committing";
	case Spot::reconfiguringFromStopped:
		return "reconfiguring from stopped";
	}
	return "?";
}

Probe running() {
	Probe p;
	p.add();
	p.take(p.node.blockReady());
	p.settle();
	REQUIRE(p.phase() == NodePhase::running);
	return p;
}

Probe reach(Spot spot) {
	Probe p;
	switch (spot) {
	case Spot::added:
		p.add({.olderBlock = true});
		break;
	case Spot::configuring:
		p.add();
		p.take(p.node.blockReady());
		break;
	case Spot::startingBlock:
		p.add();
		p.take(p.node.resourcesReady());
		break;
	case Spot::startingDrive:
		p.add();
		p.take(p.node.blockReady());
		p.take(p.node.resourcesReady());
		REQUIRE(p.node.configuration().state() == ConfigState::arming);
		break;
	case Spot::running:
		p = running();
		break;
	case Spot::stoppingStop:
		p = running();
		p.take(p.node.stop());
		break;
	case Spot::stoppingRestart:
		p = running();
		p.take(p.node.restart());
		break;
	case Spot::stoppingDisable:
		p = running();
		p.take(p.node.disable());
		break;
	case Spot::stoppingRemove:
		p = running();
		p.take(p.node.remove());
		break;
	case Spot::stopped:
		p = running();
		p.take(p.node.stop());
		p.settle();
		break;
	case Spot::disabled:
		p.add({.disabled = true});
		break;
	case Spot::failed:
		p = running();
		p.take(p.node.fault(Fact::nodeLost, "it died"));
		p.settle();
		break;
	case Spot::failedLost:
		p = running();
		p.take(p.node.blockLost("no driver"));
		p.settle();
		break;
	case Spot::reconfiguringBeforeCommit:
		p = running();
		p.changeInPlace();
		REQUIRE(p.node.configuration().state() == ConfigState::changing);
		break;
	case Spot::reconfiguringCommitting:
		p = running();
		p.changeInPlace();
		p.take(p.node.changeReady());
		REQUIRE(p.node.configuration().state() == ConfigState::committing);
		break;
	case Spot::reconfiguringFromStopped:
		p = reach(Spot::stopped);
		p.changeInPlace();
		REQUIRE(p.node.configuration().state() == ConfigState::changing);
		break;
	}
	p.clear();
	return p;
}

enum class Op { change, changeInPlace, stop, start, restart, disable, enable, remove, blockLost, fault };

std::string_view opName(Op op) {
	switch (op) {
	case Op::change:
		return "restart-only change";
	case Op::changeInPlace:
		return "change in place";
	case Op::stop:
		return "stop";
	case Op::start:
		return "start";
	case Op::restart:
		return "restart";
	case Op::disable:
		return "disable";
	case Op::enable:
		return "enable";
	case Op::remove:
		return "removal";
	case Op::blockLost:
		return "block lost";
	case Op::fault:
		return "fault";
	}
	return "?";
}

std::optional<LifecycleReply> apply(Probe& p, Op op) {
	switch (op) {
	case Op::change:
		p.change();
		return std::nullopt;
	case Op::changeInPlace:
		p.changeInPlace();
		return std::nullopt;
	case Op::stop:
		return p.take(p.node.stop());
	case Op::start:
		return p.take(p.node.start());
	case Op::restart:
		return p.take(p.node.restart());
	case Op::disable:
		p.take(p.node.disable());
		return std::nullopt;
	case Op::enable:
		p.take(p.node.enable());
		return std::nullopt;
	case Op::remove:
		p.take(p.node.remove());
		return std::nullopt;
	case Op::blockLost:
		p.take(p.node.blockLost("unplugged"));
		return std::nullopt;
	case Op::fault:
		p.take(p.node.fault(Fact::nodeLost, "it died"));
		return std::nullopt;
	}
	return std::nullopt;
}

LifecycleReply ok(LifecycleApplied applied) { return applied; }
LifecycleReply no(LifecycleRefusal::Code code, LifecycleRefusal::Reason reason = LifecycleRefusal::Reason::none) {
	return std::unexpected(LifecycleRefusal{code, reason});
}

std::string replyName(const std::optional<LifecycleReply>& reply) {
	if (!reply) return "none";
	if (*reply) return std::string(appliedName(**reply));
	return "refused " + std::to_string(static_cast<int>(reply->error().code)) + "/" +
	       std::to_string(static_cast<int>(reply->error().reason));
}

} // namespace

TEST_CASE("Every event in every block state moves the block machine as its table says", "[lifecycle][machines]") {
	using enum BlockState;
	using A = BlockAction;
	const std::vector<BlockEvent> events{BlockEvent::addedWedged,    BlockEvent::added, BlockEvent::addedBehindOlder,
	                                     BlockEvent::olderDestroyed, BlockEvent::ready, BlockEvent::lost,
	                                     BlockEvent::removed};
	// Columns as events above; an event a state does not take leaves it with no action.
	const std::vector<std::pair<BlockState, std::vector<BlockCell>>> table{
		{absent,
	     {{lost, {}}, {made, {A::make}}, {waiting, {}}, {absent, {}}, {absent, {}}, {absent, {}}, {absent, {}}}},
		{waiting,
	     {{waiting, {}}, {waiting, {}}, {waiting, {}}, {made, {A::make}}, {waiting, {}}, {waiting, {}}, {gone, {}}}},
		{made, {{made, {}}, {made, {}}, {made, {}}, {made, {}}, {ready, {}}, {lost, {}}, {gone, {A::destroy}}}},
		{ready, {{ready, {}}, {ready, {}}, {ready, {}}, {ready, {}}, {ready, {}}, {lost, {}}, {gone, {A::destroy}}}},
		{lost, {{lost, {}}, {lost, {}}, {lost, {}}, {lost, {}}, {lost, {}}, {lost, {}}, {gone, {A::destroy}}}},
		{gone, {{gone, {}}, {gone, {}}, {gone, {}}, {gone, {}}, {gone, {}}, {gone, {}}, {gone, {}}}},
	};
	REQUIRE(table.size() == 6);
	for (const auto& [from, cells] : table) {
		REQUIRE(cells.size() == events.size());
		for (std::size_t i = 0; i < events.size(); ++i) {
			INFO("block " << blockStateName(from) << ", event " << blockEventName(events[i]));
			BlockMachine block = reachBlock(from);
			const std::string detailBefore = block.lossDetail();
			const auto actions = block.on(events[i], "card gone");
			CHECK(blockStateName(block.state()) == blockStateName(cells[i].next));
			CHECK(actions == cells[i].actions);
			// A loss keeps its detail: the wedge's own, or the event's; nothing else changes it.
			if (from == absent && events[i] == BlockEvent::addedWedged) CHECK(block.lossDetail() == wedgedDetail);
			else if (cells[i].next == lost && from != lost) CHECK(block.lossDetail() == "card gone");
			else CHECK(block.lossDetail() == detailBefore);
		}
	}
}

TEST_CASE("Every event in every configuration state moves the configuration machine as its table says",
          "[lifecycle][machines]") {
	using enum ConfigState;
	const std::vector<ConfigEvent> events{
		ConfigEvent::configure,     ConfigEvent::resourcesReady, ConfigEvent::stopAsked,       ConfigEvent::startAsked,
		ConfigEvent::teardownAsked, ConfigEvent::rest,           ConfigEvent::drive,           ConfigEvent::driven,
		ConfigEvent::faded,         ConfigEvent::fadeBound,      ConfigEvent::silencedForStop, ConfigEvent::silenced,
		ConfigEvent::barrierBound,  ConfigEvent::closed,         ConfigEvent::closeBound,      ConfigEvent::blockLost,
		ConfigEvent::startThrew,    ConfigEvent::changeAsked,    ConfigEvent::changeAgain,     ConfigEvent::changeReady,
		ConfigEvent::committed};
	// Columns as events above.
	const ConfigCell toTearing{tearing, {K::teardown}};
	const ConfigCell toTearingReleased{tearing, {K::release, K::teardown}};
	const ConfigCell lostToSilence{silencing, {K::silence}};
	// A drive's invoke not run in 5 s is the same fact about the loop as a silence's.
	const ConfigCell leakedOverdue{none, {K::barrierOverdue, K::markWedged, K::leak}};
	const std::vector<std::pair<At, std::vector<ConfigCell>>> table{
		{At::none,
	     {{readying, {K::configure}},
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same}},
		{At::readying, {same,      {prepared, {K::prepare}},
	                    same,      same,
	                    toTearing, same,
	                    same,      same,
	                    same,      same,
	                    same,      same,
	                    same,      same,
	                    same,      toTearing,
	                    same,      same,
	                    same,      same,
	                    same}},
		{At::prepared,
	     {same,
	      same,
	      same,
	      same,
	      toTearingReleased,
	      same,
	      {arming, {K::drive}},
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      toTearingReleased,
	      same,
	      same,
	      same,
	      same,
	      same}},
		{At::arming, {same, same, same, same, same,          same, same, {driving, {K::start}},
	                  same, same, same, same, leakedOverdue, same, same, lostToSilence,
	                  same, same, same, same, same}},
		{At::armingStopAsked, {same, same, same, same, same,          same, same, {fading, {K::fade}},
	                           same, same, same, same, leakedOverdue, same, same, lostToSilence,
	                           same, same, same, same, same}},
		{At::driving,
	     {same,
	      same,
	      {fading, {K::stop, K::fade}},
	      same,
	      {fading, {K::stop, K::fade}},
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      lostToSilence,
	      same,
	      {changing, {K::reconfigure}},
	      same,
	      same,
	      same}},
		{At::drivingUnfaded,
	     {same,
	      same,
	      {silencing, {K::stop, K::silence}},
	      same,
	      {silencing, {K::stop, K::silence}},
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      lostToSilence,
	      same,
	      {changing, {K::reconfigure}},
	      same,
	      same,
	      same}},
		{At::fading,
	     {same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      {silencing, {K::silence}},
	      {silencing, {K::fadeUnacknowledged, K::silence}},
	      same,
	      same,
	      same,
	      same,
	      same,
	      lostToSilence,
	      same,
	      same,
	      same,
	      same,
	      same}},
		{At::silencing,
	     {same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      {prepared, {K::release, K::prepare}},
	      toTearingReleased,
	      {none, {K::barrierOverdue, K::markWedged, K::leak}},
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same}},
		{At::tearing,
	     {same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      {none, {K::free}},
	      {none, {K::closeOverdue, K::leak}},
	      same,
	      same,
	      same,
	      same,
	      same,
	      same}},
		{At::preparedRested,
	     {same, same, same, same, toTearingReleased, same, {arming, {K::drive}},         same, same, same, same,
	      same, same, same, same, toTearingReleased, same, {changing, {K::reconfigure}}, same, same, same}},
		{At::changingFromDriving,
	     {same,
	      same,
	      {fading, {K::dropChange, K::stop, K::fade}},
	      same,
	      {fading, {K::dropChange, K::stop, K::fade}},
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      {silencing, {K::dropChange, K::silence}},
	      same,
	      same,
	      {changing, {K::dropChange, K::reconfigure}},
	      {committing, {K::commit}},
	      same}},
		{At::changingFromPrepared,
	     {same,
	      same,
	      same, // nothing driven to stop: the change goes on
	      same,
	      {tearing, {K::dropChange, K::release, K::teardown}},
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      same,
	      {tearing, {K::dropChange, K::release, K::teardown}},
	      same,
	      same,
	      {changing, {K::dropChange, K::reconfigure}},
	      {prepared, {K::commit}},
	      same}},
		{At::committing, {same, same,          same, same, same,          same, same, same, same, same,         same,
	                      same, leakedOverdue, same, same, lostToSilence, same, same, same, same, {driving, {}}}},
	};
	REQUIRE(table.size() == 14);
	for (const auto& [from, cells] : table) {
		REQUIRE(cells.size() == events.size());
		for (std::size_t i = 0; i < events.size(); ++i) {
			INFO("configuration " << atName(from) << ", event " << configEventName(events[i]));
			ConfigurationMachine m = reachConfig(from);
			const auto before = m.barrier();
			const auto actions = m.on({events[i], before});
			const ConfigState next = cells[i].next.value_or(stateAt(from));
			CHECK(configStateName(m.state()) == configStateName(next));
			std::vector<K> kinds;
			for (const ConfigAction& a : actions) {
				kinds.push_back(a.kind);
				// Every request posted raises the barrier number, and carries it; a commit is posted only when driving.
				if (posted(a.kind) || (a.kind == K::commit && m.state() == committing)) CHECK(a.barrier == before + 1);
				else CHECK(a.barrier == 0);
			}
			CHECK(kinds == cells[i].actions);
		}
	}
}

TEST_CASE("A completion with an older barrier number changes nothing", "[lifecycle][machines]") {
	for (At at : {At::arming, At::fading, At::silencing, At::committing}) {
		INFO(atName(at));
		ConfigurationMachine m = reachConfig(at);
		const ConfigState state = m.state();
		const auto stale = m.barrier() - 1;
		for (ConfigEvent e : {ConfigEvent::driven, ConfigEvent::faded, ConfigEvent::silencedForStop,
		                      ConfigEvent::silenced, ConfigEvent::committed}) {
			CHECK(m.on({e, stale}).empty());
			CHECK(m.state() == state);
		}
	}
}

TEST_CASE("A change in place: the configuration's facts, and the paths through it", "[lifecycle][machines]") {
	SECTION("a change keeps started, driven and rested, and its commit returns to driving") {
		ConfigurationMachine m = reachConfig(At::driving);
		CHECK(m.on({ConfigEvent::changeAsked}) == std::vector<ConfigAction>{{K::reconfigure}});
		CHECK(m.changing());
		CHECK(m.changeFrom() == ConfigState::driving);
		CHECK(m.started());
		CHECK(m.driven());
		CHECK(m.rested());
		const auto commit = m.on({ConfigEvent::changeReady});
		REQUIRE(commit.size() == 1);
		CHECK(commit[0] == ConfigAction{K::commit, m.barrier()});
		CHECK(m.state() == ConfigState::committing);
		CHECK(m.changing());
		CHECK(m.on({ConfigEvent::committed, m.barrier()}).empty());
		CHECK(m.state() == ConfigState::driving);
		CHECK_FALSE(m.changing());
		CHECK(m.changeFrom() == ConfigState::none);
		CHECK(m.started());
		CHECK(m.driven());
	}
	SECTION("a change from stopped commits with no invoke") {
		ConfigurationMachine m = reachConfig(At::preparedRested);
		const auto barrier = m.barrier();
		CHECK(m.on({ConfigEvent::changeAsked}) == std::vector<ConfigAction>{{K::reconfigure}});
		CHECK(m.changeFrom() == ConfigState::prepared);
		CHECK(m.on({ConfigEvent::changeReady}) == std::vector<ConfigAction>{{K::commit, 0}});
		CHECK(m.state() == ConfigState::prepared);
		CHECK(m.barrier() == barrier);
		CHECK_FALSE(m.changing());
		CHECK_FALSE(m.driven());
		CHECK(m.rested());
	}
	SECTION("a change before the configuration first rested is not taken") {
		ConfigurationMachine m = reachConfig(At::prepared);
		CHECK(m.on({ConfigEvent::changeAsked}).empty());
		CHECK(m.state() == ConfigState::prepared);
	}
	SECTION("a stale committed barrier changes nothing") {
		ConfigurationMachine m = reachConfig(At::committing);
		CHECK(m.on({ConfigEvent::committed, m.barrier() - 1}).empty());
		CHECK(m.state() == ConfigState::committing);
		CHECK(m.on({ConfigEvent::committed, m.barrier()}).empty());
		CHECK(m.state() == ConfigState::driving);
	}
	SECTION("a committing invoke overdue marks the data loop wedged and leaks the configuration") {
		ConfigurationMachine m = reachConfig(At::committing);
		CHECK(m.on({ConfigEvent::barrierBound}) ==
		      std::vector<ConfigAction>{{K::barrierOverdue}, {K::markWedged}, {K::leak}});
		CHECK(m.state() == ConfigState::none);
		CHECK_FALSE(m.started());
		CHECK_FALSE(m.driven());
	}
	SECTION("a fallback from driving fades, silences, stops and tears down") {
		ConfigurationMachine m = reachConfig(At::changingFromDriving);
		std::vector<K> kinds;
		const auto take = [&](const std::vector<ConfigAction>& actions) {
			for (const ConfigAction& a : actions) kinds.push_back(a.kind);
		};
		take(m.on({ConfigEvent::teardownAsked}));
		take(m.on({ConfigEvent::faded, m.barrier()}));
		take(m.on({ConfigEvent::silenced, m.barrier()}));
		take(m.on({ConfigEvent::closed}));
		CHECK(kinds == std::vector<K>{K::dropChange, K::stop, K::fade, K::silence, K::release, K::teardown, K::free});
		CHECK(m.state() == ConfigState::none);
	}
	SECTION("a fallback from prepared tears down with no barrier") {
		ConfigurationMachine m = reachConfig(At::changingFromPrepared);
		const auto barrier = m.barrier();
		CHECK(m.on({ConfigEvent::teardownAsked}) ==
		      std::vector<ConfigAction>{{K::dropChange}, {K::release}, {K::teardown}});
		CHECK(m.barrier() == barrier);
		CHECK(m.state() == ConfigState::tearing);
	}
	SECTION("a stop before the commit point ends the change and stops; the configuration rests prepared") {
		ConfigurationMachine m = reachConfig(At::changingFromDriving);
		const auto actions = m.on({ConfigEvent::stopAsked});
		CHECK(actions == std::vector<ConfigAction>{{K::dropChange}, {K::stop}, {K::fade, m.barrier()}});
		m.on({ConfigEvent::faded, m.barrier()});
		m.on({ConfigEvent::silencedForStop, m.barrier()});
		CHECK(m.state() == ConfigState::prepared);
		CHECK(m.rested());
		CHECK(m.changeFrom() == ConfigState::none);
	}
	SECTION("a block lost while committing silences with no stop()") {
		ConfigurationMachine m = reachConfig(At::committing);
		const auto actions = m.on({ConfigEvent::blockLost});
		REQUIRE(actions.size() == 1);
		CHECK(actions[0] == ConfigAction{K::silence, m.barrier()});
		CHECK_FALSE(m.started());
		CHECK(m.changeFrom() == ConfigState::none);
	}
}

TEST_CASE("The configuration's facts: started, driven, rested and stopAsked", "[lifecycle][machines]") {
	SECTION("a drive sets driven when posted, started and rested once driven, and a silence clears driven") {
		ConfigurationMachine m = reachConfig(At::prepared);
		CHECK_FALSE(m.driven());
		m.on({ConfigEvent::drive});
		CHECK(m.driven());
		CHECK_FALSE(m.started());
		CHECK_FALSE(m.rested());
		m.on({ConfigEvent::driven, m.barrier()});
		CHECK(m.started());
		CHECK(m.rested());
		m.on({ConfigEvent::stopAsked});
		CHECK_FALSE(m.started()); // stop() was called
		m.on({ConfigEvent::faded, m.barrier()});
		m.on({ConfigEvent::silencedForStop, m.barrier()});
		CHECK_FALSE(m.driven());
		CHECK(m.rested());
	}
	SECTION("a rest sets rested once and moves nothing") {
		ConfigurationMachine m = reachConfig(At::prepared);
		CHECK(m.on({ConfigEvent::rest}).empty());
		CHECK(m.rested());
		CHECK(m.state() == ConfigState::prepared);
	}
	SECTION("a start() that threw never set started, so no stop() pairs with it, and the node has not rested") {
		ConfigurationMachine m = reachConfig(At::driving);
		m.on({ConfigEvent::startThrew});
		CHECK_FALSE(m.started());
		CHECK_FALSE(m.rested());
		const auto actions = m.on({ConfigEvent::teardownAsked});
		REQUIRE(actions.size() == 1);
		CHECK(actions[0].kind == K::fade);
	}
	SECTION("a start in arming clears a stop asked, so the drive's completion starts the code") {
		ConfigurationMachine m = reachConfig(At::armingStopAsked);
		CHECK(m.stopAsked());
		m.on({ConfigEvent::startAsked});
		CHECK_FALSE(m.stopAsked());
		const auto actions = m.on({ConfigEvent::driven, m.barrier()});
		REQUIRE(actions.size() == 1);
		CHECK(actions[0].kind == K::start);
	}
	SECTION("a block lost while driving clears started without stop()") {
		ConfigurationMachine m = reachConfig(At::driving);
		m.on({ConfigEvent::blockLost});
		CHECK_FALSE(m.started());
		CHECK(m.state() == ConfigState::silencing);
	}
	SECTION("configure starts every fact afresh") {
		ConfigurationMachine m = reachConfig(At::tearing);
		m.on({ConfigEvent::closed});
		m.on({ConfigEvent::configure, 0, false});
		CHECK_FALSE(m.started());
		CHECK_FALSE(m.driven());
		CHECK_FALSE(m.rested());
		CHECK_FALSE(m.stopAsked());
		CHECK_FALSE(m.fades());
	}
}

TEST_CASE("The failure code is chosen by the fact: engine-refused always for the engine, start-failed or lost by "
          "rested for the node",
          "[lifecycle][machines]") {
	using enum FailureCode;
	const std::vector<std::tuple<Fact, FailureCode, FailureCode>> table{
		{Fact::engine, engineRefused, engineRefused},
		{Fact::configureFailed, startFailed, startFailed},
		{Fact::consumerNeverBegan, startFailed, startFailed},
		{Fact::nodeLost, startFailed, lost},
		{Fact::hookThrew, startFailed, lost},
		{Fact::adapterFaulted, lost, lost}, // ear's own adapter's bug: lost at any phase
	};
	for (const auto& [fact, before, after] : table) {
		INFO("fact " << static_cast<int>(fact));
		CHECK(failureCodeFor(fact, false) == before);
		CHECK(failureCodeFor(fact, true) == after);
	}
	SECTION("through the aggregate") {
		Probe p;
		p.add();
		p.take(p.node.fault(Fact::configureFailed, "bad path"));
		CHECK(p.health().reason == Failure{startFailed, "bad path"});
		Probe r = running();
		r.take(r.node.fault(Fact::hookThrew, "process() threw"));
		CHECK(r.health().reason == Failure{lost, "process() threw"});
		Probe e = running();
		e.take(e.node.fault(Fact::engine, "card gone"));
		CHECK(e.health().reason == Failure{engineRefused, "card gone"});
		Probe b = running();
		b.take(b.node.blockLost("internal error in FilterPortBlock::onStateChanged: boom", lost));
		CHECK(b.health().reason == Failure{lost, "internal error in FilterPortBlock::onStateChanged: boom"});
		CHECK(b.health().blockLost);
	}
}

TEST_CASE("The phase, state, wanted and cause derived for every combination of the machines and facts",
          "[lifecycle][machines]") {
	using P = NodePhase;
	using CK = NodeCause::Kind;
	const Failure failure{FailureCode::startFailed, "bad"};
	const NodeCause action{CK::action, std::nullopt, {}};
	const NodeCause enabling{CK::enabling, std::nullopt, {}};
	const NodeCause settings{CK::settings, std::nullopt, {"port"}};
	struct Row {
		std::string what;
		DeriveFacts facts;
		P phase;
		std::optional<NodeCause> cause;
	};
	const auto restarting = [](const NodeCause& why) { return NodeCause{CK::restarting, why.kind, why.keys}; };
	// The derivation's rows in order, each with facts a later row would also match, so first match wins.
	const std::vector<Row> rows{
		{"removing beats a failure",
	     {.config = ConfigState::fading, .intent = Intent::remove, .failure = failure},
	     P::stopping,
	     NodeCause{CK::removing, std::nullopt, {}}},
		{"a failure, its teardown invisible",
	     {.config = ConfigState::tearing, .intent = Intent::fail, .failure = failure},
	     P::failed,
	     std::nullopt},
		{"a block lost, not disabled", {.block = BlockState::lost, .blockLossDetail = "gone"}, P::failed, std::nullopt},
		{"a block lost while disabled", {.block = BlockState::lost, .disabled = true}, P::disabled, std::nullopt},
		{"disabled with no configuration", {.disabled = true, .stopHeld = false}, P::disabled, std::nullopt},
		{"disabled while its teardown runs",
	     {.config = ConfigState::tearing, .disabled = true, .intent = Intent::disable},
	     P::stopping,
	     NodeCause{CK::disabling, std::nullopt, {}}},
		{"a stop's fade",
	     {.config = ConfigState::fading, .intent = Intent::stop},
	     P::stopping,
	     NodeCause{CK::stop, std::nullopt, {}}},
		{"a restart's silence",
	     {.config = ConfigState::silencing, .intent = Intent::restart, .why = action},
	     P::stopping,
	     restarting(action)},
		{"a restart's teardown ended, configure follows",
	     {.config = ConfigState::none, .intent = Intent::restart, .why = settings},
	     P::stopping,
	     restarting(settings)},
		{"a restart while a drive is in flight",
	     {.config = ConfigState::arming, .stopAsked = true, .intent = Intent::restart, .why = action},
	     P::stopping,
	     restarting(action)},
		{"a stop while a drive is in flight",
	     {.config = ConfigState::arming, .stopAsked = true, .stopHeld = true, .intent = Intent::stop},
	     P::stopping,
	     NodeCause{CK::stop, std::nullopt, {}}},
		{"waiting for an older node", {.block = BlockState::waiting}, P::added, std::nullopt},
		{"configuring from empty", {.config = ConfigState::readying}, P::configuring, std::nullopt},
		{"configuring after an enable", {.config = ConfigState::readying, .why = enabling}, P::configuring, enabling},
		{"prepared and held stopped", {.config = ConfigState::prepared, .stopHeld = true}, P::stopped, std::nullopt},
		{"prepared, not yet told", {.config = ConfigState::prepared}, P::configured, std::nullopt},
		{"prepared, told", {.config = ConfigState::prepared, .configuredTold = true}, P::starting, std::nullopt},
		{"prepared after resting", {.config = ConfigState::prepared, .rested = true}, P::starting, std::nullopt},
		{"arming", {.block = BlockState::ready, .config = ConfigState::arming}, P::starting, std::nullopt},
		{"driving", {.block = BlockState::ready, .config = ConfigState::driving}, P::running, std::nullopt},
		{"a change in place before its commit point",
	     {.block = BlockState::ready, .config = ConfigState::changing, .rested = true},
	     P::reconfiguring,
	     std::nullopt},
		{"a change in place from stopped",
	     {.block = BlockState::ready, .config = ConfigState::changing, .rested = true, .stopHeld = true},
	     P::reconfiguring,
	     std::nullopt},
		{"a commit's invoke in flight, a restart waiting for it",
	     {.block = BlockState::ready, .config = ConfigState::committing, .rested = true, .intent = Intent::restart},
	     P::reconfiguring,
	     std::nullopt},
		{"a commit's invoke in flight, a removal waiting for it",
	     {.block = BlockState::ready, .config = ConfigState::committing, .intent = Intent::remove},
	     P::stopping,
	     NodeCause{CK::removing, std::nullopt, {}}},
		{"a fallback's fade",
	     {.config = ConfigState::fading,
	      .intent = Intent::restart,
	      .why = NodeCause{CK::fellBack, std::nullopt, {"port"}, NodeCause::FellBack::deadline, "10 s passed"}},
	     P::stopping,
	     NodeCause{CK::restarting, CK::fellBack, {"port"}, NodeCause::FellBack::deadline, "10 s passed"}},
	};
	for (const Row& row : rows) {
		INFO(row.what);
		const Health h = derive(row.facts);
		CHECK(phaseName(h.phase) == phaseName(row.phase));
		CHECK(h.cause == row.cause);
	}
	CHECK(derive({.block = BlockState::lost, .blockLossDetail = "gone"}).reason ==
	      Failure{FailureCode::engineRefused, "gone"});
	CHECK(removed({.block = BlockState::gone, .intent = Intent::remove}));
	const Health changing =
		derive({.config = ConfigState::committing, .changeKeys = {"gain"}, .nextKeys = {"level", "size"}});
	CHECK(changing.keys == std::vector<std::string>{"gain"});
	CHECK(changing.next == std::vector<std::string>{"level", "size"});
	const Health running = derive({.config = ConfigState::driving, .changeKeys = {"gain"}, .nextKeys = {"level"}});
	CHECK(running.keys.empty());
	CHECK(running.next.empty());
	CHECK_FALSE(removed({.block = BlockState::gone, .config = ConfigState::tearing, .intent = Intent::remove}));

	SECTION("every combination keeps the members consistent") {
		const std::vector<BlockState> blocks{BlockState::waiting, BlockState::made, BlockState::ready, BlockState::lost,
		                                     BlockState::gone};
		const std::vector<ConfigState> configs{ConfigState::none,      ConfigState::readying, ConfigState::prepared,
		                                       ConfigState::arming,    ConfigState::driving,  ConfigState::fading,
		                                       ConfigState::silencing, ConfigState::tearing,  ConfigState::changing,
		                                       ConfigState::committing};
		const std::vector<Intent> intents{Intent::none, Intent::stop,    Intent::restart,
		                                  Intent::fail, Intent::disable, Intent::remove};
		std::size_t combinations = 0;
		for (BlockState block : blocks)
			for (ConfigState config : configs)
				for (Intent intent : intents)
					for (int bits = 0; bits < 32; ++bits) {
						DeriveFacts f{.block = block, .blockLossDetail = "gone", .config = config};
						f.intent = intent;
						f.disabled = bits & 1;
						f.stopHeld = bits & 2;
						if (bits & 4) f.failure = failure;
						f.configuredTold = bits & 8;
						f.rested = bits & 16;
						f.stopAsked = config == ConfigState::arming && (bits & 8);
						const Health h = derive(f);
						++combinations;
						INFO("block " << blockStateName(block) << ", configuration " << configStateName(config)
						              << ", intent " << intentName(intent) << ", bits " << bits);
						CHECK(h.state == stateOf(h.phase));
						CHECK(h.wanted == (f.disabled   ? Wanted::disabled
						                   : f.stopHeld ? Wanted::stopped
						                                : Wanted::running));
						CHECK(h.blockLost == (block == BlockState::lost));
						CHECK(h.reason.has_value() == (h.phase == NodePhase::failed));
						// fail is never in flight without a failure or a lost block, both of which derive failed.
						if (h.phase == NodePhase::stopping && intent != Intent::none && intent != Intent::fail)
							CHECK(h.cause.has_value());
						if (h.cause) CHECK((h.phase == NodePhase::stopping || h.phase == NodePhase::configuring));
						if (intent == Intent::remove) CHECK(h.phase == NodePhase::stopping);
						if (h.phase == NodePhase::running) CHECK(config == ConfigState::driving);
						if (h.phase == NodePhase::reconfiguring)
							CHECK((config == ConfigState::changing || config == ConfigState::committing));
						if (h.phase != NodePhase::reconfiguring) CHECK((h.keys.empty() && h.next.empty()));
					}
		CHECK(combinations == 5 * 10 * 6 * 32);
	}
}

TEST_CASE("Phases, states, causes and failure codes have their names", "[lifecycle][machines]") {
	using P = NodePhase;
	const std::vector<std::tuple<P, std::string_view, std::string_view>> phases{
		{P::added, "added", "starting"},
		{P::configuring, "configuring", "starting"},
		{P::configured, "configured", "starting"},
		{P::starting, "starting", "starting"},
		{P::running, "running", "running"},
		{P::stopping, "stopping", "stopping"},
		{P::stopped, "stopped", "stopped"},
		{P::disabled, "disabled", "disabled"},
		{P::failed, "failed", "failed"},
		{P::reconfiguring, "reconfiguring", "reconfiguring"},
		{P::recovering, "recovering", "recovering"},
	};
	for (const auto& [phase, name, state] : phases) {
		CHECK(phaseName(phase) == name);
		CHECK(stateName(stateOf(phase)) == state);
	}
	using CK = NodeCause::Kind;
	CHECK(causeName(CK::stop) == "stop");
	CHECK(causeName(CK::removing) == "removing");
	CHECK(causeName(CK::disabling) == "disabling");
	CHECK(causeName(CK::restarting) == "restarting");
	CHECK(causeName(CK::settings) == "settings");
	CHECK(causeName(CK::action) == "action");
	CHECK(causeName(CK::retry) == "retry");
	CHECK(causeName(CK::enabling) == "enabling");
	CHECK(causeName(CK::fellBack) == "fell-back");
	CHECK(causeName(CK::reshape) == "reshape");
	CHECK(causeName(CK::recovery) == "recovery");
	using FB = NodeCause::FellBack;
	CHECK(fellBackName(FB::restartAsked) == "restart-asked");
	CHECK(fellBackName(FB::deadline) == "deadline");
	CHECK(fellBackName(FB::resourceRefused) == "resource-refused");
	CHECK(fellBackName(FB::resourceLost) == "resource-lost");
	CHECK(fellBackName(FB::failed) == "failed");
	CHECK(fellBackName(FB::restartRequested) == "restart-requested");
	CHECK(failureCodeName(FailureCode::startFailed) == "start-failed");
	CHECK(failureCodeName(FailureCode::engineRefused) == "engine-refused");
	CHECK(failureCodeName(FailureCode::lost) == "lost");
	CHECK(wantedName(Wanted::running) == "running");
	CHECK(wantedName(Wanted::stopped) == "stopped");
	CHECK(wantedName(Wanted::disabled) == "disabled");
	CHECK(appliedName(LifecycleApplied::retry) == "retry");
	CHECK(appliedName(LifecycleApplied::unchanged) == "unchanged");
}

TEST_CASE("Every operation in every phase answers and moves as NodeOperations promises", "[lifecycle][machines]") {
	using P = NodePhase;
	using CK = NodeCause::Kind;
	using A = LifecycleApplied;
	using C = LifecycleRefusal::Code;
	using R = LifecycleRefusal::Reason;
	struct Row {
		Spot spot;
		Op op;
		std::optional<LifecycleReply> reply;
		P phase;                  // at once
		std::optional<CK> cause;  // at once
		std::optional<P> settled; // once every completion arrived; none: removed
	};
	const std::optional<LifecycleReply> none;
	const std::optional<P> removedAfter;
	// One row per phase and operation. A block lost while waiting for an older node cannot arrive (no block exists):
	// the added row's block-lost cell checks that it changes nothing. "configured" lasts no input (row 10 is told and
	// derived again at once), so configuring's row stands for both.
	const std::vector<Row> rows{
		{Spot::added, Op::change, none, P::added, {}, P::added},
		{Spot::added, Op::changeInPlace, none, P::added, {}, P::added},
		{Spot::added, Op::stop, ok(A::stop), P::added, {}, P::added},
		{Spot::added, Op::start, ok(A::unchanged), P::added, {}, P::added},
		{Spot::added, Op::restart, no(C::notRestartable, R::notStarted), P::added, {}, P::added},
		{Spot::added, Op::disable, none, P::disabled, {}, P::disabled},
		{Spot::added, Op::enable, none, P::added, {}, P::added},
		{Spot::added, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::added, Op::blockLost, none, P::added, {}, P::added},
		{Spot::added, Op::fault, none, P::added, {}, P::added},

		{Spot::configuring, Op::change, none, P::stopping, CK::restarting, P::running},
		{Spot::configuring, Op::changeInPlace, none, P::stopping, CK::restarting, P::running},
		{Spot::configuring, Op::stop, ok(A::stop), P::configuring, {}, P::stopped},
		{Spot::configuring, Op::start, ok(A::unchanged), P::configuring, {}, P::running},
		{Spot::configuring, Op::restart, ok(A::restart), P::stopping, CK::restarting, P::running},
		{Spot::configuring, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::configuring, Op::enable, none, P::configuring, {}, P::running},
		{Spot::configuring, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::configuring, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::configuring, Op::fault, none, P::failed, {}, P::failed},

		{Spot::startingBlock, Op::change, none, P::stopping, CK::restarting, P::starting},
		{Spot::startingBlock, Op::changeInPlace, none, P::stopping, CK::restarting, P::starting},
		{Spot::startingBlock, Op::stop, ok(A::stop), P::stopped, {}, P::stopped},
		{Spot::startingBlock, Op::start, ok(A::unchanged), P::starting, {}, P::starting},
		{Spot::startingBlock, Op::restart, ok(A::restart), P::stopping, CK::restarting, P::starting},
		{Spot::startingBlock, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::startingBlock, Op::enable, none, P::starting, {}, P::starting},
		{Spot::startingBlock, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::startingBlock, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::startingBlock, Op::fault, none, P::failed, {}, P::failed},

		{Spot::startingDrive, Op::change, none, P::stopping, CK::restarting, P::running},
		{Spot::startingDrive, Op::changeInPlace, none, P::stopping, CK::restarting, P::running},
		{Spot::startingDrive, Op::stop, ok(A::stop), P::stopping, CK::stop, P::stopped},
		{Spot::startingDrive, Op::start, ok(A::unchanged), P::starting, {}, P::running},
		{Spot::startingDrive, Op::restart, ok(A::restart), P::stopping, CK::restarting, P::running},
		{Spot::startingDrive, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::startingDrive, Op::enable, none, P::starting, {}, P::running},
		{Spot::startingDrive, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::startingDrive, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::startingDrive, Op::fault, none, P::failed, {}, P::failed},

		{Spot::running, Op::change, none, P::stopping, CK::restarting, P::running},
		{Spot::running, Op::changeInPlace, none, P::reconfiguring, {}, P::running},
		{Spot::running, Op::stop, ok(A::stop), P::stopping, CK::stop, P::stopped},
		{Spot::running, Op::start, ok(A::unchanged), P::running, {}, P::running},
		{Spot::running, Op::restart, ok(A::restart), P::stopping, CK::restarting, P::running},
		{Spot::running, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::running, Op::enable, none, P::running, {}, P::running},
		{Spot::running, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::running, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::running, Op::fault, none, P::failed, {}, P::failed},

		{Spot::stoppingStop, Op::change, none, P::stopping, CK::stop, P::stopped},
		{Spot::stoppingStop, Op::changeInPlace, none, P::stopping, CK::stop, P::stopped},
		{Spot::stoppingStop, Op::stop, ok(A::unchanged), P::stopping, CK::stop, P::stopped},
		{Spot::stoppingStop, Op::start, ok(A::start), P::stopping, CK::stop, P::running},
		{Spot::stoppingStop, Op::restart, ok(A::restart), P::stopping, CK::restarting, P::stopped},
		{Spot::stoppingStop, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::stoppingStop, Op::enable, none, P::stopping, CK::stop, P::stopped},
		{Spot::stoppingStop, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::stoppingStop, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::stoppingStop, Op::fault, none, P::stopping, CK::stop, P::failed},

		{Spot::stoppingRestart, Op::change, none, P::stopping, CK::restarting, P::running},
		{Spot::stoppingRestart, Op::changeInPlace, none, P::stopping, CK::restarting, P::running},
		{Spot::stoppingRestart, Op::stop, ok(A::stop), P::stopping, CK::restarting, P::stopped},
		{Spot::stoppingRestart, Op::start, ok(A::unchanged), P::stopping, CK::restarting, P::running},
		{Spot::stoppingRestart, Op::restart, ok(A::unchanged), P::stopping, CK::restarting, P::running},
		{Spot::stoppingRestart, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::stoppingRestart, Op::enable, none, P::stopping, CK::restarting, P::running},
		{Spot::stoppingRestart, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRestart, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::stoppingRestart, Op::fault, none, P::stopping, CK::restarting, P::running},

		{Spot::stoppingDisable, Op::change, none, P::stopping, CK::disabling, P::disabled},
		{Spot::stoppingDisable, Op::changeInPlace, none, P::stopping, CK::disabling, P::disabled},
		{Spot::stoppingDisable, Op::stop, no(C::nodeDisabled), P::stopping, CK::disabling, P::disabled},
		{Spot::stoppingDisable, Op::start, no(C::nodeDisabled), P::stopping, CK::disabling, P::disabled},
		{Spot::stoppingDisable, Op::restart, no(C::nodeDisabled), P::stopping, CK::disabling, P::disabled},
		{Spot::stoppingDisable, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::stoppingDisable, Op::enable, none, P::stopping, CK::restarting, P::running},
		{Spot::stoppingDisable, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::stoppingDisable, Op::blockLost, none, P::stopping, CK::disabling, P::disabled},
		{Spot::stoppingDisable, Op::fault, none, P::stopping, CK::disabling, P::disabled},

		{Spot::stoppingRemove, Op::change, none, P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRemove, Op::changeInPlace, none, P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRemove, Op::stop, no(C::unknownNode), P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRemove, Op::start, no(C::unknownNode), P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRemove, Op::restart, no(C::unknownNode), P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRemove, Op::disable, none, P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRemove, Op::enable, none, P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRemove, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRemove, Op::blockLost, none, P::stopping, CK::removing, removedAfter},
		{Spot::stoppingRemove, Op::fault, none, P::stopping, CK::removing, removedAfter},

		{Spot::stopped, Op::change, none, P::stopping, CK::restarting, P::stopped},
		{Spot::stopped, Op::changeInPlace, none, P::reconfiguring, {}, P::stopped},
		{Spot::stopped, Op::stop, ok(A::unchanged), P::stopped, {}, P::stopped},
		{Spot::stopped, Op::start, ok(A::start), P::starting, {}, P::running},
		{Spot::stopped, Op::restart, ok(A::restart), P::stopping, CK::restarting, P::stopped},
		{Spot::stopped, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::stopped, Op::enable, none, P::stopped, {}, P::stopped},
		{Spot::stopped, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::stopped, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::stopped, Op::fault, none, P::failed, {}, P::failed},

		{Spot::disabled, Op::change, none, P::disabled, {}, P::disabled},
		{Spot::disabled, Op::changeInPlace, none, P::disabled, {}, P::disabled},
		{Spot::disabled, Op::stop, no(C::nodeDisabled), P::disabled, {}, P::disabled},
		{Spot::disabled, Op::start, no(C::nodeDisabled), P::disabled, {}, P::disabled},
		{Spot::disabled, Op::restart, no(C::nodeDisabled), P::disabled, {}, P::disabled},
		{Spot::disabled, Op::disable, none, P::disabled, {}, P::disabled},
		{Spot::disabled, Op::enable, none, P::configuring, CK::enabling, P::starting},
		{Spot::disabled, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::disabled, Op::blockLost, none, P::disabled, {}, P::disabled},
		{Spot::disabled, Op::fault, none, P::disabled, {}, P::disabled},

		{Spot::failed, Op::change, none, P::configuring, CK::settings, P::running},
		{Spot::failed, Op::changeInPlace, none, P::configuring, CK::settings, P::running},
		{Spot::failed, Op::stop, ok(A::stop), P::failed, {}, P::failed},
		{Spot::failed, Op::start, ok(A::retry), P::configuring, CK::retry, P::running},
		{Spot::failed, Op::restart, ok(A::retry), P::configuring, CK::retry, P::running},
		{Spot::failed, Op::disable, none, P::disabled, {}, P::disabled},
		{Spot::failed, Op::enable, none, P::failed, {}, P::failed},
		{Spot::failed, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::failed, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::failed, Op::fault, none, P::failed, {}, P::failed},

		{Spot::failedLost, Op::change, none, P::failed, {}, P::failed},
		{Spot::failedLost, Op::changeInPlace, none, P::failed, {}, P::failed},
		{Spot::failedLost, Op::stop, ok(A::stop), P::failed, {}, P::failed},
		{Spot::failedLost, Op::start, no(C::notRestartable, R::blockLost), P::failed, {}, P::failed},
		{Spot::failedLost, Op::restart, no(C::notRestartable, R::blockLost), P::failed, {}, P::failed},
		{Spot::failedLost, Op::disable, none, P::disabled, {}, P::disabled},
		{Spot::failedLost, Op::enable, none, P::failed, {}, P::failed},
		{Spot::failedLost, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::failedLost, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::failedLost, Op::fault, none, P::failed, {}, P::failed},

		{Spot::reconfiguringBeforeCommit, Op::change, none, P::stopping, CK::restarting, P::running},
		{Spot::reconfiguringBeforeCommit, Op::changeInPlace, none, P::reconfiguring, {}, P::running},
		{Spot::reconfiguringBeforeCommit, Op::stop, ok(A::stop), P::stopping, CK::stop, P::stopped},
		{Spot::reconfiguringBeforeCommit, Op::start, ok(A::unchanged), P::reconfiguring, {}, P::running},
		{Spot::reconfiguringBeforeCommit, Op::restart, ok(A::restart), P::stopping, CK::restarting, P::running},
		{Spot::reconfiguringBeforeCommit, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::reconfiguringBeforeCommit, Op::enable, none, P::reconfiguring, {}, P::running},
		{Spot::reconfiguringBeforeCommit, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::reconfiguringBeforeCommit, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::reconfiguringBeforeCommit, Op::fault, none, P::failed, {}, P::failed},

		// After the commit point everything waits for the commit's invoke, then applies.
		{Spot::reconfiguringCommitting, Op::change, none, P::reconfiguring, {}, P::running},
		{Spot::reconfiguringCommitting, Op::changeInPlace, none, P::reconfiguring, {}, P::running},
		{Spot::reconfiguringCommitting, Op::stop, ok(A::stop), P::reconfiguring, {}, P::stopped},
		{Spot::reconfiguringCommitting, Op::start, ok(A::unchanged), P::reconfiguring, {}, P::running},
		{Spot::reconfiguringCommitting, Op::restart, ok(A::restart), P::reconfiguring, {}, P::running},
		{Spot::reconfiguringCommitting, Op::disable, none, P::reconfiguring, {}, P::disabled},
		{Spot::reconfiguringCommitting, Op::enable, none, P::reconfiguring, {}, P::running},
		{Spot::reconfiguringCommitting, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::reconfiguringCommitting, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::reconfiguringCommitting, Op::fault, none, P::failed, {}, P::failed},

		{Spot::reconfiguringFromStopped, Op::change, none, P::stopping, CK::restarting, P::stopped},
		{Spot::reconfiguringFromStopped, Op::changeInPlace, none, P::reconfiguring, {}, P::stopped},
		{Spot::reconfiguringFromStopped, Op::stop, ok(A::unchanged), P::reconfiguring, {}, P::stopped},
		{Spot::reconfiguringFromStopped, Op::start, ok(A::start), P::reconfiguring, {}, P::running},
		{Spot::reconfiguringFromStopped, Op::restart, ok(A::restart), P::stopping, CK::restarting, P::stopped},
		{Spot::reconfiguringFromStopped, Op::disable, none, P::stopping, CK::disabling, P::disabled},
		{Spot::reconfiguringFromStopped, Op::enable, none, P::reconfiguring, {}, P::stopped},
		{Spot::reconfiguringFromStopped, Op::remove, none, P::stopping, CK::removing, removedAfter},
		{Spot::reconfiguringFromStopped, Op::blockLost, none, P::failed, {}, P::failed},
		{Spot::reconfiguringFromStopped, Op::fault, none, P::failed, {}, P::failed},
	};
	CHECK(rows.size() == 16 * 10);
	for (const Row& row : rows) {
		INFO(spotName(row.spot) << ", " << opName(row.op));
		Probe p = reach(row.spot);
		const auto reply = apply(p, row.op);
		CHECK(replyName(reply) == replyName(row.reply));
		const bool removedAtOnce = p.node.removed();
		if (!removedAtOnce) {
			const Health h = p.health();
			CHECK(phaseName(h.phase) == phaseName(row.phase));
			const std::optional<CK> cause = h.cause ? std::optional{h.cause->kind} : std::nullopt;
			CHECK(cause == row.cause);
		} else {
			CHECK(p.gone);
		}
		p.settle();
		if (row.settled) {
			REQUIRE_FALSE(p.node.removed());
			CHECK(phaseName(p.phase()) == phaseName(*row.settled));
		} else {
			CHECK(p.node.removed());
			CHECK(p.gone);
		}
	}
}

TEST_CASE("4.4's hooks and barriers: stop() only after a start() that returned, a fade only for a driving code",
          "[lifecycle][machines]") {
	SECTION("running: a stop calls stop() and fades") {
		Probe p = reach(Spot::running);
		p.take(p.node.stop());
		CHECK(p.did(K::stop));
		CHECK(p.did(K::fade));
	}
	SECTION("running: a block lost calls no stop() and fades nothing") {
		Probe p = reach(Spot::running);
		p.take(p.node.blockLost("gone"));
		CHECK_FALSE(p.did(K::stop));
		CHECK_FALSE(p.did(K::fade));
		CHECK(p.did(K::silence));
	}
	SECTION("a stop in starting, with the drive in flight, ends stopped with no start() or stop()") {
		Probe p = reach(Spot::startingDrive);
		p.take(p.node.stop());
		p.settle();
		CHECK(p.phase() == NodePhase::stopped);
		CHECK_FALSE(p.did(K::start));
		CHECK_FALSE(p.did(K::stop));
		CHECK(p.did(K::fade));
	}
	SECTION("a fault in starting calls no stop()") {
		Probe p = reach(Spot::startingDrive);
		p.take(p.node.fault(Fact::engine, "card gone"));
		p.settle();
		CHECK_FALSE(p.did(K::stop));
		CHECK_FALSE(p.did(K::start));
	}
	SECTION("stopped: a disable, a restart or a removal posts no barrier") {
		for (Op op : {Op::disable, Op::restart, Op::change, Op::remove}) {
			INFO(opName(op));
			Probe p = reach(Spot::stopped);
			apply(p, op);
			p.settle();
			CHECK_FALSE(p.did(K::stop));
			CHECK_FALSE(p.did(K::fade));
			CHECK_FALSE(p.did(K::silence));
		}
	}
	SECTION("stopped: a removal destroys the block at once") {
		Probe p = reach(Spot::stopped);
		p.take(p.node.remove());
		CHECK(p.didBlock(BlockAction::destroy));
		CHECK(p.node.block().state() == BlockState::gone);
	}
	SECTION("running: a removal destroys the block only once silenced") {
		Probe p = reach(Spot::running);
		p.take(p.node.remove());
		CHECK_FALSE(p.didBlock(BlockAction::destroy));
		p.step(); // faded
		CHECK_FALSE(p.didBlock(BlockAction::destroy));
		p.step(); // silenced
		CHECK(p.didBlock(BlockAction::destroy));
		CHECK_FALSE(p.gone);
		p.step(); // closed
		CHECK(p.gone);
	}
	SECTION("stopped: a fault is lost, with no stop() (it ran at the stop)") {
		Probe p = reach(Spot::stopped);
		p.take(p.node.fault(Fact::nodeLost, "the library died"));
		CHECK(p.health().reason == Failure{FailureCode::lost, "the library died"});
		CHECK_FALSE(p.did(K::stop));
	}
}

TEST_CASE("A normal start tells added, configuring, configured, starting, running", "[lifecycle][machines]") {
	Probe p;
	p.add();
	CHECK(p.didBlock(BlockAction::make));
	CHECK(p.did(K::configure));
	p.take(p.node.blockReady());
	p.settle();
	CHECK(names(p.phases()) ==
	      std::vector<std::string_view>{"added", "configuring", "configured", "starting", "running"});
	CHECK(p.asked == std::vector<K>{K::configure, K::prepare, K::drive, K::start});
}

TEST_CASE("Every configure enters readying, so configuring is derived even with nothing pending",
          "[lifecycle][machines]") {
	Probe p;
	p.add();
	CHECK(p.node.configuration().state() == ConfigState::readying);
	CHECK(p.phase() == NodePhase::configuring);
	SECTION("and after a restart, with its cause") {
		Probe r = reach(Spot::stopped);
		r.take(r.node.restart());
		r.settle();
		// A restart of a stopped node: stopping (restarting), configuring (action), stopped; configured is skipped.
		CHECK(names(r.phases()) == std::vector<std::string_view>{"stopping", "configuring", "stopped"});
		REQUIRE(r.told.size() == 3);
		CHECK(r.told[0].cause == NodeCause{NodeCause::Kind::restarting, NodeCause::Kind::action, {}});
		CHECK(r.told[1].cause == NodeCause{NodeCause::Kind::action, std::nullopt, {}});
	}
}

TEST_CASE("A stop and a start tell stopping, stopped, starting, running, with no configured", "[lifecycle][machines]") {
	Probe p = reach(Spot::running);
	p.take(p.node.stop());
	p.settle();
	p.take(p.node.start());
	p.settle();
	CHECK(names(p.phases()) == std::vector<std::string_view>{"stopping", "stopped", "starting", "running"});
	CHECK(p.told[0].wanted == Wanted::stopped);
	CHECK(p.told[2].wanted == Wanted::running);
	// Every silence for a stop releases and prepares the code afresh.
	CHECK(p.asked == std::vector<K>{K::stop, K::fade, K::silence, K::release, K::prepare, K::drive, K::start});
}

TEST_CASE("A node added disabled tells only disabled, and one waiting for an older node configures once it is gone",
          "[lifecycle][machines]") {
	Probe d;
	d.add({.disabled = true});
	CHECK(names(d.phases()) == std::vector<std::string_view>{"disabled"});
	CHECK(d.didBlock(BlockAction::make));
	CHECK_FALSE(d.did(K::configure));

	Probe w;
	w.add({.olderBlock = true});
	CHECK(names(w.phases()) == std::vector<std::string_view>{"added"});
	CHECK(w.node.waitingForOlder());
	CHECK(w.blockAsked.empty());
	w.take(w.node.olderDestroyed());
	CHECK(w.didBlock(BlockAction::make));
	CHECK(w.phase() == NodePhase::configuring);
}

TEST_CASE("The newest intent wins: remove over disable over fail over restart over stop, only while one is in "
          "flight",
          "[lifecycle][machines]") {
	Probe p = reach(Spot::running);
	p.take(p.node.stop());
	CHECK(p.node.intent() == Intent::stop);
	p.take(p.node.restart());
	CHECK(p.node.intent() == Intent::restart);
	p.take(p.node.disable());
	CHECK(p.node.intent() == Intent::disable);
	p.take(p.node.fault(Fact::nodeLost, "late")); // lower than disable, and dropped in a teardown anyway
	CHECK(p.node.intent() == Intent::disable);
	CHECK(p.dropped == std::vector<std::string>{"late"});
	p.take(p.node.blockLost("gone")); // fail is lower than disable
	CHECK(p.node.intent() == Intent::disable);
	p.take(p.node.remove());
	CHECK(p.node.intent() == Intent::remove);
	p.settle();
	CHECK(p.gone);

	SECTION("a lower intent does not replace a higher one") {
		Probe q = reach(Spot::running);
		q.take(q.node.restart());
		q.take(q.node.stop()); // sets the stop, but the restart stays the intent
		CHECK(q.node.intent() == Intent::restart);
		CHECK(q.health().cause->kind == NodeCause::Kind::restarting);
		q.settle();
		CHECK(q.phase() == NodePhase::stopped);
		CHECK(q.node.intent() == Intent::none);
	}
	// A restart asked while the drive is in flight has begun its teardown, so a fault is dropped, as in fading: it
	// never turns the restart into a failure.
	SECTION("a fault during a restart's drive in flight is dropped, and the restart goes on") {
		Probe q = reach(Spot::startingDrive);
		q.change();
		CHECK(q.node.intent() == Intent::restart);
		q.take(q.node.fault(Fact::engine, "card gone"));
		CHECK(q.node.intent() == Intent::restart);
		CHECK(q.phase() == NodePhase::stopping);
		q.settle();
		CHECK(q.phase() == NodePhase::running);
	}
	SECTION("a fault during a stop's drive in flight is held, and fails the node once it rests") {
		Probe q = reach(Spot::startingDrive);
		q.take(q.node.stop());
		q.take(q.node.fault(Fact::engine, "card gone"));
		CHECK(q.node.heldFault() == Failure{FailureCode::engineRefused, "card gone"});
		q.settle();
		CHECK(q.phase() == NodePhase::failed);
	}
}

TEST_CASE("A stop after a completed restart is a plain stop", "[lifecycle][machines]") {
	Probe p = reach(Spot::running);
	p.take(p.node.restart());
	p.settle();
	CHECK(p.phase() == NodePhase::running);
	CHECK(p.node.intent() == Intent::none);
	p.clear();
	CHECK(p.take(p.node.stop()) == ok(LifecycleApplied::stop));
	CHECK(p.health().cause == NodeCause{NodeCause::Kind::stop, std::nullopt, {}});
	CHECK(p.node.configuration().state() == ConfigState::fading);
	p.settle();
	CHECK(p.phase() == NodePhase::stopped);
	CHECK_FALSE(p.did(K::teardown)); // a stop keeps the configuration
}

TEST_CASE("A change restarts a settled configuration and waits for an unsettled one", "[lifecycle][machines]") {
	SECTION("settled: running restarts at once with the changed keys") {
		Probe p = reach(Spot::running);
		p.change({"port", "rate"});
		CHECK(p.health().cause == NodeCause{NodeCause::Kind::restarting, NodeCause::Kind::settings, {"port", "rate"}});
		p.settle();
		CHECK(p.told.back().phase == NodePhase::running);
		CHECK(names(p.phases()) ==
		      std::vector<std::string_view>{"stopping", "configuring", "configured", "starting", "running"});
		CHECK(p.told[1].cause == NodeCause{NodeCause::Kind::settings, std::nullopt, {"port", "rate"}});
	}
	SECTION("unsettled: a restart's teardown takes the newest at its configure") {
		Probe p = reach(Spot::stoppingRestart);
		p.change({"a"});
		p.change({"b"});
		CHECK(p.node.intent() == Intent::restart);
		p.settle();
		CHECK(p.phase() == NodePhase::running);
		CHECK_FALSE(p.node.changePending());
	}
	SECTION("unsettled: a change during a stop's teardown, then a start, restarts first and drives the new settings") {
		Probe p = reach(Spot::stoppingStop);
		p.change({"path"});
		p.take(p.node.start());
		p.step(); // faded
		p.step(); // silenced: rests, then the pending change restarts before any drive
		CHECK(p.node.intent() == Intent::restart);
		CHECK(p.node.configuration().state() == ConfigState::tearing);
		p.settle();
		CHECK(p.phase() == NodePhase::running);
		CHECK_FALSE(p.node.changePending());
		// One drive only: the new configuration's, after the stop's silence.
		std::size_t drives = 0;
		for (K k : p.asked) drives += k == K::drive;
		CHECK(drives == 1);
	}
	SECTION("a disabled node stores it") {
		Probe p = reach(Spot::disabled);
		p.change();
		CHECK(p.told.empty());
		CHECK(p.asked.empty());
	}
}

TEST_CASE("A failed node configures again only when a retry is asked", "[lifecycle][machines]") {
	Probe p = reach(Spot::failed);
	CHECK(p.node.configuration().state() == ConfigState::none);
	// Nothing but a retry configures it: not another block event, not a completion.
	p.take(p.node.blockReady());
	p.take(p.node.resourcesReady());
	p.take(p.node.closed());
	CHECK(p.phase() == NodePhase::failed);
	CHECK(p.asked.empty());

	SECTION("a retry during a failed node's teardown shows failed until its configure runs") {
		Probe q = reach(Spot::running);
		q.take(q.node.fault(Fact::nodeLost, "died"));
		CHECK(q.node.configuration().state() == ConfigState::fading);
		CHECK(q.take(q.node.start()) == ok(LifecycleApplied::retry));
		CHECK(q.node.retryAsked());
		CHECK(q.phase() == NodePhase::failed);
		q.step(); // faded
		q.step(); // silenced
		CHECK(q.phase() == NodePhase::failed);
		q.step(); // closed: the old configuration is gone, the retry configures (T15)
		CHECK(q.phase() == NodePhase::configuring);
		CHECK(q.health().cause == NodeCause{NodeCause::Kind::retry, std::nullopt, {}});
		CHECK_FALSE(q.node.failure().has_value());
		q.settle();
		CHECK(q.phase() == NodePhase::running);
	}
	SECTION("a stop on a failed node changes only wanted, and the retry then rests stopped") {
		Probe q = reach(Spot::failed);
		CHECK(q.take(q.node.stop()) == ok(LifecycleApplied::stop));
		REQUIRE(q.told.size() == 1);
		CHECK(q.told[0].phase == NodePhase::failed);
		CHECK(q.told[0].wanted == Wanted::stopped);
		CHECK(q.take(q.node.restart()) == ok(LifecycleApplied::retry));
		q.settle();
		CHECK(q.phase() == NodePhase::stopped);
	}
	SECTION("a start retries and clears the stop") {
		Probe q = reach(Spot::failed);
		q.take(q.node.stop());
		CHECK(q.take(q.node.start()) == ok(LifecycleApplied::retry));
		CHECK_FALSE(q.node.stopHeld());
		q.settle();
		CHECK(q.phase() == NodePhase::running);
	}
}

TEST_CASE("A fault during a stop's fade is held and fails the node once it rests, and is dropped during a teardown",
          "[lifecycle][machines]") {
	SECTION("held during a stop") {
		Probe p = reach(Spot::stoppingStop);
		p.take(p.node.fault(Fact::engine, "card unplugged"));
		CHECK(p.node.heldFault() == Failure{FailureCode::engineRefused, "card unplugged"});
		CHECK(p.phase() == NodePhase::stopping);
		p.step();                                       // faded
		p.take(p.node.fault(Fact::nodeLost, "second")); // the first held stays; the second is said dropped
		CHECK(p.dropped == std::vector<std::string>{"second"});
		p.step(); // silenced: rests, then T14
		CHECK(p.phase() == NodePhase::failed);
		CHECK(p.health().reason == Failure{FailureCode::engineRefused, "card unplugged"});
		p.settle();
		CHECK(p.phase() == NodePhase::failed);
		CHECK_FALSE(p.told.empty());
		for (const Health& h : p.told) CHECK(h.phase != NodePhase::stopped); // never rests stopped with no card
	}
	SECTION("dropped during a teardown") {
		for (Spot spot : {Spot::stoppingRestart, Spot::stoppingDisable, Spot::stoppingRemove}) {
			INFO(spotName(spot));
			Probe p = reach(spot);
			p.take(p.node.fault(Fact::engine, "card unplugged"));
			CHECK_FALSE(p.node.heldFault().has_value());
			CHECK_FALSE(p.node.failure().has_value());
			CHECK(p.dropped == std::vector<std::string>{"card unplugged"}); // said, so NodeHost can record it
		}
	}
	SECTION("a restart over a held fault drops it at the configure") {
		Probe p = reach(Spot::stoppingStop);
		p.take(p.node.fault(Fact::engine, "card unplugged"));
		p.take(p.node.restart());
		p.settle();
		CHECK(p.phase() == NodePhase::stopped);
		CHECK_FALSE(p.node.heldFault().has_value());
	}
}

TEST_CASE("A fault neither applied nor held is said dropped, on every path, and one applied or held is not",
          "[lifecycle][machines]") {
	for (Spot spot : {Spot::added, Spot::disabled, Spot::failed, Spot::stoppingRestart, Spot::stoppingDisable,
	                  Spot::stoppingRemove}) {
		INFO(spotName(spot));
		Probe p = reach(spot);
		p.take(p.node.fault(Fact::hookThrew, "consume threw: disk full"));
		CHECK(p.dropped == std::vector<std::string>{"consume threw: disk full"});
	}
	for (Spot spot : {Spot::configuring, Spot::running, Spot::stoppingStop}) {
		INFO(spotName(spot));
		Probe p = reach(spot);
		p.take(p.node.fault(Fact::hookThrew, "consume threw: disk full"));
		CHECK(p.dropped.empty());
	}
}

TEST_CASE("A block lost with no failure derives failed, and disabled with blockLost on a disabled node",
          "[lifecycle][machines]") {
	SECTION("not disabled") {
		Probe p = reach(Spot::running);
		p.take(p.node.blockLost("no driver"));
		p.settle();
		const Health h = p.health();
		CHECK(h.phase == NodePhase::failed);
		CHECK(h.reason == Failure{FailureCode::engineRefused, "no driver"});
		CHECK(h.blockLost);
		CHECK_FALSE(p.node.failure().has_value());
	}
	SECTION("disabled") {
		Probe p = reach(Spot::disabled);
		p.take(p.node.blockLost("no driver"));
		CHECK(p.health().phase == NodePhase::disabled);
		CHECK(p.health().blockLost);
		p.take(p.node.enable()); // back to failed, nothing configured
		CHECK(p.health().phase == NodePhase::failed);
		CHECK(p.health().reason == Failure{FailureCode::engineRefused, "no driver"});
		CHECK_FALSE(p.did(K::configure));
	}
	SECTION("the block's loss replaces a failure's reason, for good") {
		Probe p = reach(Spot::failed);
		p.take(p.node.blockLost("no driver"));
		CHECK(p.health().reason == Failure{FailureCode::engineRefused, "no driver"});
		p.take(p.node.blockReady());
		CHECK(p.health().blockLost);
	}
	SECTION("a block lost during a restart configures nothing again") {
		Probe p = reach(Spot::stoppingRestart);
		p.take(p.node.blockLost("no driver"));
		p.settle();
		CHECK(p.phase() == NodePhase::failed);
		std::size_t configures = 0;
		for (K k : p.asked) configures += k == K::configure;
		CHECK(configures == 0);
	}
}

TEST_CASE("A start() that threw is start-failed and pairs with no stop()", "[lifecycle][machines]") {
	Probe p;
	p.add();
	p.take(p.node.blockReady());
	p.take(p.node.resourcesReady());
	p.take(p.node.driven(p.node.configuration().barrier()));
	REQUIRE(p.phase() == NodePhase::running);
	p.clear();
	p.take(p.node.startThrew("start() threw: boom"));
	CHECK(p.health().reason == Failure{FailureCode::startFailed, "start() threw: boom"});
	CHECK_FALSE(p.did(K::stop));
	CHECK(p.did(K::fade));
}

TEST_CASE("The data loop wedged: a node added after it fails without a block, and a leaked stop fails the node",
          "[lifecycle][machines]") {
	SECTION("added after the wedge") {
		Probe p;
		p.add({.wedged = true});
		CHECK(p.blockAsked.empty());
		CHECK(p.asked.empty());
		CHECK(p.health().reason == Failure{FailureCode::engineRefused, std::string(wedgedDetail)});
	}
	SECTION("a silence overdue leaks the configuration and fails the node") {
		Probe p = reach(Spot::stoppingStop);
		p.step(); // faded
		p.take(p.node.barrierBound());
		CHECK(p.did(K::barrierOverdue));
		CHECK(p.did(K::markWedged));
		CHECK(p.did(K::leak));
		CHECK(p.phase() == NodePhase::failed);
		CHECK(p.health().reason == Failure{FailureCode::engineRefused, std::string(wedgedDetail)});
		CHECK(p.take(p.node.start()) == ok(LifecycleApplied::retry));
		CHECK(p.phase() == NodePhase::failed); // never configured again on a wedged loop
	}
	SECTION("a disable's silence overdue still ends disabled") {
		Probe p = reach(Spot::stoppingDisable);
		p.step();
		p.take(p.node.barrierBound());
		CHECK(p.phase() == NodePhase::disabled);
	}
	SECTION("another node's wedge stops a restart from configuring") {
		Probe p = reach(Spot::stoppingRestart);
		p.take(p.node.dataLoopWedged());
		p.settle();
		CHECK(p.phase() == NodePhase::failed);
		CHECK(p.health().reason == Failure{FailureCode::engineRefused, std::string(wedgedDetail)});
	}
}

TEST_CASE("A fade unacknowledged within its bound is silenced unfaded", "[lifecycle][machines]") {
	Probe p = reach(Spot::stoppingStop);
	p.take(p.node.fadeBound());
	CHECK(p.asked == std::vector<K>{K::fadeUnacknowledged, K::silence});
	p.settle();
	CHECK(p.phase() == NodePhase::stopped);
}

TEST_CASE("A close overdue is leaked, and a restart configures afresh after it", "[lifecycle][machines]") {
	Probe p = reach(Spot::stoppingRestart);
	p.step();
	p.step();
	REQUIRE(p.node.configuration().state() == ConfigState::tearing);
	p.take(p.node.closeBound());
	CHECK(p.did(K::closeOverdue));
	CHECK(p.did(K::leak));
	CHECK(p.phase() == NodePhase::configuring);
}

TEST_CASE("An enable during a disable's teardown configures afresh once the old configuration is gone",
          "[lifecycle][machines]") {
	Probe p = reach(Spot::stoppingDisable);
	p.take(p.node.enable());
	CHECK(p.node.intent() == Intent::restart);
	CHECK(p.health().cause == NodeCause{NodeCause::Kind::restarting, NodeCause::Kind::enabling, {}});
	p.settle();
	CHECK(names(p.phases()) ==
	      std::vector<std::string_view>{"stopping", "configuring", "configured", "starting", "running"});
	CHECK(p.told[1].cause == NodeCause{NodeCause::Kind::enabling, std::nullopt, {}});
}

TEST_CASE("Inputs after a node is removed change nothing", "[lifecycle][machines]") {
	Probe p = reach(Spot::disabled);
	p.take(p.node.remove());
	REQUIRE(p.gone);
	CHECK(p.node.enable().empty());
	CHECK(p.node.blockLost("x").empty());
	CHECK(p.node.change({9, true}, {}).empty());
	CHECK_FALSE(p.node.start().reply.has_value());
	CHECK(p.node.start().reply.error().code == LifecycleRefusal::Code::unknownNode);
}

// ---- Changes in place (docs/architecture.md#changes-in-place) ----

namespace {

/// The told health whose phase is the one named, the last of them.
std::optional<Health> toldLast(const Probe& p, NodePhase phase) {
	std::optional<Health> found;
	for (const Health& h : p.told)
		if (h.phase == phase) found = h;
	return found;
}

/// Every action asked that tears down or makes a configuration: none in a change in place.
bool restarted(const Probe& p) { return p.did(K::configure) || p.did(K::teardown) || p.did(K::fade); }

} // namespace

TEST_CASE("A change in place from running ends running with the new version and no restart", "[lifecycle][machines]") {
	Probe p = reach(Spot::running);
	p.changeInPlace({"gain"});
	CHECK(p.asked == std::vector<K>{K::reconfigure});
	CHECK(p.phases() == std::vector<NodePhase>{NodePhase::reconfiguring});
	CHECK(p.health().state == NodeState::reconfiguring);
	CHECK(p.health().keys == std::vector<std::string>{"gain"});
	CHECK_FALSE(p.health().cause.has_value());
	CHECK(p.node.changing());
	CHECK(p.node.changeVersion() == p.version);
	p.take(p.node.changeReady());
	CHECK(p.asked == std::vector<K>{K::reconfigure, K::commit});
	CHECK(p.phase() == NodePhase::reconfiguring); // the commit's invoke is in flight
	p.settle();
	CHECK(p.phases() == std::vector<NodePhase>{NodePhase::reconfiguring, NodePhase::running});
	CHECK_FALSE(restarted(p));
	CHECK_FALSE(p.did(K::stop));
	CHECK_FALSE(p.node.changing());
	CHECK_FALSE(p.node.changePending());
	CHECK(p.health().keys.empty());
	// Nothing left to apply: a later input does not restart it.
	p.clear();
	p.take(p.node.blockReady());
	CHECK(p.asked.empty());
}

TEST_CASE("A change in place from stopped ends stopped, needs no invoke, and does not restart on the next converge",
          "[lifecycle][machines]") {
	Probe p = reach(Spot::stopped);
	const auto barrier = p.node.configuration().barrier();
	p.changeInPlace({"gain"});
	CHECK(p.phase() == NodePhase::reconfiguring);
	p.take(p.node.changeReady());
	CHECK(p.asked == std::vector<K>{K::reconfigure, K::commit});
	CHECK(p.node.configuration().barrier() == barrier);
	CHECK(p.phases() == std::vector<NodePhase>{NodePhase::reconfiguring, NodePhase::stopped});
	CHECK_FALSE(p.node.changePending());
	// The start drives the configuration as it is now, with no configure.
	p.clear();
	p.take(p.node.start());
	p.settle();
	CHECK(p.phase() == NodePhase::running);
	CHECK_FALSE(p.did(K::configure));
	CHECK(p.did(K::drive));
}

TEST_CASE("A node that has not rested takes a change in place as a restart, and a failed node as a retry",
          "[lifecycle][machines]") {
	using CK = NodeCause::Kind;
	SECTION("configuring") {
		Probe p = reach(Spot::configuring);
		p.changeInPlace({"gain"});
		CHECK(p.phase() == NodePhase::stopping);
		REQUIRE(p.health().cause);
		CHECK(p.health().cause->restart == CK::settings);
		CHECK(p.health().cause->keys == std::vector<std::string>{"gain"});
		CHECK_FALSE(p.did(K::reconfigure));
	}
	SECTION("starting, its first drive in flight") {
		Probe p = reach(Spot::startingDrive);
		p.changeInPlace({"gain"});
		p.settle();
		CHECK_FALSE(p.did(K::reconfigure));
		CHECK(p.did(K::configure));
		CHECK(p.phase() == NodePhase::running);
	}
	SECTION("failed") {
		Probe p = reach(Spot::failed);
		p.changeInPlace({"gain"});
		CHECK(p.phase() == NodePhase::configuring);
		CHECK(p.health().cause == NodeCause{CK::settings, std::nullopt, {"gain"}});
		p.settle();
		CHECK_FALSE(p.did(K::reconfigure));
		CHECK(p.phase() == NodePhase::running);
	}
	SECTION("a loop judged wedged, where nothing could be committed") {
		Probe p = reach(Spot::running);
		p.take(p.node.dataLoopWedged());
		p.changeInPlace({"gain"});
		CHECK_FALSE(p.did(K::reconfigure));
		CHECK(p.phase() == NodePhase::stopping);
	}
}

TEST_CASE("A change in place waits for a drive or a stop in flight, then applies in place", "[lifecycle][machines]") {
	SECTION("a start's drive in flight, after the node rested") {
		Probe p = reach(Spot::stopped);
		p.take(p.node.start());
		REQUIRE(p.node.configuration().state() == ConfigState::arming);
		p.changeInPlace({"gain"});
		CHECK_FALSE(p.did(K::reconfigure));
		CHECK(p.phase() == NodePhase::starting);
		p.take(p.node.driven(p.node.configuration().barrier()));
		CHECK(p.did(K::reconfigure));
		p.settle();
		CHECK(p.phase() == NodePhase::running);
		CHECK_FALSE(restarted(p));
	}
	SECTION("a start() that threw in the batch that began the change is start-failed and pairs with no stop()") {
		Probe p = reach(Spot::stopped);
		p.take(p.node.start());
		p.changeInPlace({"gain"});
		p.take(p.node.driven(p.node.configuration().barrier()));
		REQUIRE(p.did(K::start));
		REQUIRE(p.node.configuration().state() == ConfigState::changing);
		p.clear();
		p.take(p.node.startThrew("start() threw: boom"));
		CHECK(p.health().reason == Failure{FailureCode::startFailed, "start() threw: boom"});
		CHECK(p.did(K::dropChange));
		CHECK_FALSE(p.did(K::stop));
		CHECK(p.did(K::fade));
		p.settle();
		CHECK(p.phase() == NodePhase::failed);
	}
	SECTION("a stop's fade: the change applies once it rested, while stopped") {
		Probe p = reach(Spot::stoppingStop);
		p.changeInPlace({"gain"});
		CHECK_FALSE(p.did(K::reconfigure));
		p.settle();
		CHECK(p.did(K::reconfigure));
		CHECK(p.did(K::commit));
		CHECK_FALSE(p.did(K::configure));
		CHECK(p.phase() == NodePhase::stopped);
		CHECK_FALSE(p.node.changePending());
	}
	SECTION("a stop's fade, then a restart-only change too: the node restarts") {
		Probe p = reach(Spot::stoppingStop);
		p.changeInPlace({"gain"});
		p.change({"size"});
		p.settle();
		CHECK_FALSE(p.did(K::reconfigure));
		CHECK(p.did(K::configure));
		CHECK(p.phase() == NodePhase::stopped);
	}
}

TEST_CASE("Supersession: a newer change before the commit point calls the change version again with the newest keys",
          "[lifecycle][machines]") {
	using CK = NodeCause::Kind;
	SECTION("in place") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		p.changeInPlace({"level"});
		CHECK(p.asked == std::vector<K>{K::dropChange, K::reconfigure});
		CHECK(p.node.changeVersion() == p.version);
		CHECK(p.health().keys == std::vector<std::string>{"gain", "level"});
		REQUIRE(p.told.size() == 1); // a new reconfiguring, with the new keys
		CHECK(p.told[0].keys == std::vector<std::string>{"gain", "level"});
		p.settle();
		CHECK(p.phase() == NodePhase::running);
		CHECK_FALSE(p.node.changePending());
		CHECK_FALSE(restarted(p));
	}
	SECTION("a newer restart-only change restarts with cause settings, naming every key not yet applied") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		p.change({"size"});
		CHECK(p.asked == std::vector<K>{K::dropChange, K::stop, K::fade});
		CHECK(p.health().cause == NodeCause{CK::restarting, CK::settings, {"gain", "size"}});
		p.settle();
		CHECK(p.did(K::configure));
		CHECK(p.phase() == NodePhase::running);
		CHECK_FALSE(p.node.changePending());
	}
	SECTION("from stopped") {
		Probe p = reach(Spot::reconfiguringFromStopped);
		p.changeInPlace({"level"});
		CHECK(p.asked == std::vector<K>{K::dropChange, K::reconfigure});
		p.settle();
		CHECK(p.phase() == NodePhase::stopped);
	}
}

TEST_CASE("A newer change after the commit point waits for it, then applies (next)", "[lifecycle][machines]") {
	using CK = NodeCause::Kind;
	SECTION("in place: a fresh change once committed") {
		Probe p = reach(Spot::reconfiguringCommitting);
		p.changeInPlace({"level"});
		CHECK(p.asked.empty());
		CHECK(p.health().keys == std::vector<std::string>{"gain"});
		CHECK(p.health().next == std::vector<std::string>{"level"});
		REQUIRE(p.told.size() == 1);
		CHECK(p.told[0].next == std::vector<std::string>{"level"});
		p.take(p.node.committed(p.node.configuration().barrier()));
		CHECK(p.asked == std::vector<K>{K::reconfigure});
		CHECK(p.node.changeVersion() == p.version);
		CHECK(p.health().keys == std::vector<std::string>{"level"});
		CHECK(p.health().next.empty());
		p.settle();
		CHECK(p.phase() == NodePhase::running);
		CHECK_FALSE(restarted(p));
	}
	SECTION("restart-only: a restart once committed, cause settings") {
		Probe p = reach(Spot::reconfiguringCommitting);
		p.change({"size"});
		CHECK(p.asked.empty());
		CHECK(p.health().next == std::vector<std::string>{"size"});
		p.take(p.node.committed(p.node.configuration().barrier()));
		CHECK(p.asked == std::vector<K>{K::stop, K::fade});
		CHECK(p.health().cause == NodeCause{CK::restarting, CK::settings, {"size"}});
		p.settle();
		CHECK(p.phase() == NodePhase::running);
	}
	SECTION("an in-place change and then a restart-only one: the restart wins") {
		Probe p = reach(Spot::reconfiguringCommitting);
		p.changeInPlace({"level"});
		p.change({"size"});
		CHECK(p.health().next == std::vector<std::string>{"level", "size"});
		p.take(p.node.committed(p.node.configuration().barrier()));
		CHECK_FALSE(p.did(K::reconfigure));
		CHECK(p.health().cause == NodeCause{CK::restarting, CK::settings, {"level", "size"}});
	}
}

TEST_CASE("Stop, disable and remove during a change end it before the commit point and wait for it after",
          "[lifecycle][machines]") {
	using CK = NodeCause::Kind;
	SECTION("a stop before the commit point ends the change and stops, then the change applies while stopped") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		p.take(p.node.stop());
		CHECK(p.asked == std::vector<K>{K::dropChange, K::stop, K::fade});
		CHECK(p.health().cause == NodeCause{CK::stop, std::nullopt, {}});
		p.settle();
		CHECK(p.phase() == NodePhase::stopped);
		CHECK(toldLast(p, NodePhase::reconfiguring)->keys == std::vector<std::string>{"gain"});
		CHECK_FALSE(p.did(K::configure));
		CHECK_FALSE(p.node.changePending());
	}
	SECTION("a stop after the commit point waits for it") {
		Probe p = reach(Spot::reconfiguringCommitting);
		p.take(p.node.stop());
		CHECK(p.asked.empty());
		CHECK(p.phase() == NodePhase::reconfiguring);
		p.take(p.node.committed(p.node.configuration().barrier()));
		CHECK(p.asked == std::vector<K>{K::stop, K::fade});
		p.settle();
		CHECK(p.phase() == NodePhase::stopped);
		CHECK_FALSE(p.node.changePending());
	}
	SECTION("a disable before the commit point ends the change and disables") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		p.take(p.node.disable());
		CHECK(p.asked == std::vector<K>{K::dropChange, K::stop, K::fade});
		p.settle();
		CHECK(p.phase() == NodePhase::disabled);
	}
	SECTION("a disable after the commit point waits for it") {
		Probe p = reach(Spot::reconfiguringCommitting);
		p.take(p.node.disable());
		CHECK(p.asked.empty());
		p.take(p.node.committed(p.node.configuration().barrier()));
		CHECK(p.asked == std::vector<K>{K::stop, K::fade});
		p.settle();
		CHECK(p.phase() == NodePhase::disabled);
	}
	SECTION("a removal before the commit point ends the change and removes") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		p.take(p.node.remove());
		CHECK(p.asked == std::vector<K>{K::dropChange, K::stop, K::fade});
		p.settle();
		CHECK(p.node.removed());
	}
	SECTION("a removal after the commit point waits for it, and its block is destroyed only once silenced") {
		Probe p = reach(Spot::reconfiguringCommitting);
		p.take(p.node.remove());
		CHECK(p.asked.empty());
		CHECK_FALSE(p.didBlock(BlockAction::destroy));
		p.take(p.node.committed(p.node.configuration().barrier()));
		CHECK(p.asked == std::vector<K>{K::stop, K::fade});
		p.settle();
		CHECK(p.didBlock(BlockAction::destroy));
		CHECK(p.node.removed());
	}
	SECTION("a removal of a change from stopped destroys the block at once") {
		Probe p = reach(Spot::reconfiguringFromStopped);
		p.take(p.node.remove());
		CHECK(p.asked == std::vector<K>{K::dropChange, K::release, K::teardown});
		CHECK(p.didBlock(BlockAction::destroy));
	}
}

TEST_CASE("A restart during a change falls back at once, or once the commit's invoke completed (restart-requested)",
          "[lifecycle][machines]") {
	using CK = NodeCause::Kind;
	using FB = NodeCause::FellBack;
	const NodeCause requested{CK::restarting, CK::fellBack, {"gain"}, FB::restartRequested, {}};
	SECTION("before the commit point") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		CHECK(replyName(p.take(p.node.restart())) == "restart");
		CHECK(p.asked == std::vector<K>{K::dropChange, K::stop, K::fade});
		CHECK(p.health().cause == requested);
		p.settle();
		CHECK(toldLast(p, NodePhase::configuring)->cause ==
		      NodeCause{CK::fellBack, std::nullopt, {"gain"}, FB::restartRequested, {}});
		CHECK(p.phase() == NodePhase::running);
		CHECK_FALSE(p.node.changePending());
	}
	SECTION("after the commit point") {
		Probe p = reach(Spot::reconfiguringCommitting);
		CHECK(replyName(p.take(p.node.restart())) == "restart");
		CHECK(p.asked.empty());
		CHECK(replyName(p.take(p.node.restart())) == "unchanged");
		p.take(p.node.committed(p.node.configuration().barrier()));
		CHECK(p.asked == std::vector<K>{K::stop, K::fade});
		CHECK(p.health().cause == requested);
		p.settle();
		CHECK(p.phase() == NodePhase::running);
	}
	SECTION("from stopped: torn down with no barrier, and configured again stopped") {
		Probe p = reach(Spot::reconfiguringFromStopped);
		p.take(p.node.restart());
		CHECK(p.asked == std::vector<K>{K::dropChange, K::release, K::teardown});
		p.settle();
		CHECK(p.phase() == NodePhase::stopped);
	}
}

TEST_CASE("A fallback for each reason restarts with the newest settings and cause fell-back", "[lifecycle][machines]") {
	using CK = NodeCause::Kind;
	using FB = NodeCause::FellBack;
	for (FB reason :
	     {FB::restartAsked, FB::deadline, FB::resourceRefused, FB::resourceLost, FB::failed, FB::restartRequested}) {
		INFO(fellBackName(reason));
		for (Spot spot : {Spot::reconfiguringBeforeCommit, Spot::reconfiguringFromStopped}) {
			INFO(spotName(spot));
			Probe p = reach(spot);
			p.changeInPlace({"level"}); // superseded: the fallback names both keys
			p.clear();
			p.take(p.node.fellBack(reason, "the detail"));
			CHECK(p.asked.front() == K::dropChange);
			CHECK(p.health().cause == NodeCause{CK::restarting, CK::fellBack, {"gain", "level"}, reason, "the detail"});
			p.settle();
			CHECK(p.did(K::configure));
			CHECK(toldLast(p, NodePhase::configuring)->cause ==
			      NodeCause{CK::fellBack, std::nullopt, {"gain", "level"}, reason, "the detail"});
			CHECK_FALSE(p.node.changePending()); // configured with the newest settings, never the old ones
			CHECK(phaseName(p.phase()) ==
			      phaseName(spot == Spot::reconfiguringFromStopped ? NodePhase::stopped : NodePhase::running));
		}
	}
	SECTION("only a change before its commit point falls back") {
		for (Spot spot : {Spot::running, Spot::stopped, Spot::reconfiguringCommitting}) {
			INFO(spotName(spot));
			Probe p = reach(spot);
			CHECK(p.node.fellBack(FB::deadline, "late").empty());
		}
	}
}

TEST_CASE("A fault during a change fails the node, and the commit's invoke overdue marks the loop wedged",
          "[lifecycle][machines]") {
	SECTION("before the commit point: lost, the change dropped") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		p.take(p.node.fault(Fact::nodeLost, "it died"));
		CHECK(p.asked == std::vector<K>{K::dropChange, K::stop, K::fade});
		CHECK(p.health().reason == Failure{FailureCode::lost, "it died"});
		p.settle();
		CHECK(p.phase() == NodePhase::failed);
	}
	SECTION("after the commit point: failed at once, torn down once the invoke completed") {
		Probe p = reach(Spot::reconfiguringCommitting);
		p.take(p.node.fault(Fact::engine, "receiver gone"));
		CHECK(p.asked.empty());
		CHECK(p.phase() == NodePhase::failed);
		p.take(p.node.committed(p.node.configuration().barrier()));
		CHECK(p.asked == std::vector<K>{K::stop, K::fade});
		p.settle();
		CHECK(p.health().reason == Failure{FailureCode::engineRefused, "receiver gone"});
	}
	SECTION("the commit's invoke overdue") {
		Probe p = reach(Spot::reconfiguringCommitting);
		p.take(p.node.barrierBound());
		CHECK(p.asked == std::vector<K>{K::barrierOverdue, K::markWedged, K::leak});
		CHECK(p.health().reason == Failure{FailureCode::engineRefused, std::string(wedgedDetail)});
		CHECK(p.node.configuration().state() == ConfigState::none);
	}
	SECTION("the block lost while committing: silenced with no stop(), failed for good") {
		Probe p = reach(Spot::reconfiguringCommitting);
		p.take(p.node.blockLost("unplugged"));
		CHECK(p.asked == std::vector<K>{K::silence});
		p.settle();
		CHECK(p.phase() == NodePhase::failed);
		CHECK(p.health().blockLost);
	}
}

TEST_CASE(
	"After a change's continuation was posted a newer change waits for the change's end, then is made, and a stop "
	"or a fallback still ends it",
	"[lifecycle][machines]") {
	SECTION("a newer change in place waits, as next") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		p.take(p.node.continued());
		CHECK(p.node.continuing());
		p.clear();
		p.changeInPlace({"level"});
		CHECK(p.asked.empty()); // not superseded
		CHECK(p.health().keys == std::vector<std::string>{"gain"});
		CHECK(p.health().next == std::vector<std::string>{"level"});
		p.take(p.node.changeReady());
		p.settle();
		CHECK(p.did(K::reconfigure)); // the newer change, made once the first committed
		CHECK_FALSE(restarted(p));
	}
	SECTION("a newer restart-only change waits, then restarts") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		p.take(p.node.continued());
		p.clear();
		p.change({"size"});
		CHECK(p.asked.empty());
		p.take(p.node.changeReady());
		p.settle();
		CHECK(restarted(p));
	}
	SECTION("the fallback still ends it") {
		Probe p = reach(Spot::reconfiguringBeforeCommit);
		p.take(p.node.continued());
		p.clear();
		p.take(p.node.fellBack(NodeCause::FellBack::failed, "the change was dropped"));
		CHECK(p.did(K::dropChange));
		CHECK_FALSE(p.node.continuing());
	}
}

TEST_CASE("A change of ports restarts with the cause reshape, its keys and the ports added and removed, and a later "
          "change that keeps the configuration's ports is settings again",
          "[lifecycle][machines]") {
	Probe p = reach(Spot::running);
	const PortsMoved moved{{"play.3"}, {"play.2"}};
	p.take(p.node.change({++p.version, true}, {"playback"}, ChangeKind::restart, moved));
	NodeCause reshape{NodeCause::Kind::reshape, std::nullopt, {"playback"}};
	reshape.ports = moved;
	NodeCause restarting = reshape;
	restarting.kind = NodeCause::Kind::restarting;
	restarting.restart = NodeCause::Kind::reshape;
	CHECK(p.health().cause == restarting);
	while (p.phase() != NodePhase::configuring && p.step()) {
	}
	REQUIRE(p.phase() == NodePhase::configuring);
	CHECK(p.health().cause == reshape);
	p.settle();
	CHECK(p.phase() == NodePhase::running);
	p.change({"card"});
	CHECK(p.health().cause == NodeCause{NodeCause::Kind::restarting, NodeCause::Kind::settings, {"card"}});
	CHECK(causeName(NodeCause::Kind::reshape) == "reshape");
}

// ---- Recovery (docs/architecture.md#failures) ----

namespace {

using namespace std::chrono_literals;
using RT = RecoveryTimer;

/// A running node whose type recovers by `policy`.
Probe runningWith(RecoveryPolicy policy = {}) {
	Probe p;
	p.add({.recovery = policy});
	p.take(p.node.blockReady());
	p.settle();
	REQUIRE(p.phase() == NodePhase::running);
	p.clear();
	return p;
}

/// The node fails after it rested (it was running) and its configuration closes.
void failRunning(Probe& p, std::string detail = "it died") {
	REQUIRE(p.phase() == NodePhase::running);
	p.take(p.node.fault(Fact::nodeLost, std::move(detail)));
	p.settle();
}

/// The newest wait the aggregate asked for.
RT lastWait(const Probe& p) {
	for (auto it = p.timers.rbegin(); it != p.timers.rend(); ++it)
		if (it->kind == RT::Kind::wait) return *it;
	FAIL("no wait asked");
	return {};
}

/// The wait in flight ends; the node configures again and settles.
void waitEnds(Probe& p) {
	p.take(p.node.recoveryWaitEnded(lastWait(p).generation));
	p.settle();
}

} // namespace

TEST_CASE("A failed node whose type recovers tells failed while its configuration closes, then recovering with its "
          "wait, then configures again with the cause recovery",
          "[lifecycle][machines][recovery]") {
	Probe p = runningWith();
	p.take(p.node.fault(Fact::nodeLost, "it died"));
	CHECK(p.phase() == NodePhase::failed); // its configuration is still closing
	CHECK(p.timers.empty());
	p.settle();
	CHECK(names(p.phases()) == std::vector<std::string_view>{"failed", "recovering"});
	REQUIRE(p.timers == std::vector<RT>{{RT::Kind::wait, 1, 1s}});
	const Health h = p.health();
	CHECK(h.state == NodeState::recovering);
	CHECK(h.reason == Failure{FailureCode::lost, "it died"});
	CHECK(h.attempt == 1);
	CHECK(h.retryIn == 1s);
	CHECK(h.lastFailure == Failure{FailureCode::lost, "it died"});
	CHECK(p.node.configuration().state() == ConfigState::none);
	CHECK(p.asked.empty() == false); // the teardown's own actions

	p.clear();
	p.take(p.node.recoveryWaitEnded(1));
	CHECK(p.phase() == NodePhase::configuring);
	NodeCause cause{NodeCause::Kind::recovery, std::nullopt, {}};
	cause.attempt = 1;
	CHECK(p.health().cause == cause);
	CHECK(p.health().attempt == 0); // only while recovering
	CHECK_FALSE(p.health().retryIn.has_value());
	p.settle();
	CHECK(p.phase() == NodePhase::running);
	CHECK_FALSE(p.node.failure().has_value());
	CHECK(p.health().lastFailure == Failure{FailureCode::lost, "it died"}); // kept once it runs again
	// Running began after an attempt: a minute unbroken resets the count.
	CHECK(p.timers.back() == RT{RT::Kind::healthy, p.timers.back().generation, 60s});
}

TEST_CASE("After failures that came once the node had rested the wait is 1 s, doubling to 60 s",
          "[lifecycle][machines][recovery]") {
	Probe p = runningWith();
	std::vector<std::chrono::milliseconds> waits;
	for (int i = 0; i < 9; ++i) {
		failRunning(p);
		REQUIRE(p.phase() == NodePhase::recovering);
		waits.push_back(p.health().retryIn.value());
		CHECK(p.health().attempt == static_cast<std::uint32_t>(i + 1));
		waitEnds(p);
		REQUIRE(p.phase() == NodePhase::running);
	}
	CHECK(waits == std::vector<std::chrono::milliseconds>{1s, 2s, 4s, 8s, 16s, 32s, 60s, 60s, 60s});
	CHECK(recoveryWait(1000, true) == 60s);
	CHECK(recoveryWait(std::numeric_limits<std::uint32_t>::max(), true) == 60s);
}

TEST_CASE("After a failure before the node rested the wait is 60 s from the first attempt",
          "[lifecycle][machines][recovery]") {
	SECTION("never rested: configure failed") {
		Probe p;
		p.add({.recovery = RecoveryPolicy{}});
		p.take(p.node.blockReady());
		REQUIRE(p.node.configuration().state() == ConfigState::readying);
		p.take(p.node.fault(Fact::configureFailed, "no such device"));
		p.settle();
		REQUIRE(p.phase() == NodePhase::recovering);
		CHECK(p.health().retryIn == 60s);
		CHECK(p.health().reason == Failure{FailureCode::startFailed, "no such device"});
		for (std::uint32_t attempt = 2; attempt <= 3; ++attempt) {
			p.take(p.node.recoveryWaitEnded(lastWait(p).generation));
			REQUIRE(p.node.configuration().state() == ConfigState::readying);
			p.take(p.node.fault(Fact::configureFailed, "no such device"));
			p.settle();
			REQUIRE(p.phase() == NodePhase::recovering);
			CHECK(p.health().attempt == attempt);
			CHECK(p.health().retryIn == 60s);
		}
	}
	SECTION("ran, then its attempt failed before it rested again") {
		Probe p = runningWith();
		failRunning(p);
		CHECK(p.health().retryIn == 1s);
		p.take(p.node.recoveryWaitEnded(lastWait(p).generation));
		REQUIRE(p.node.configuration().state() == ConfigState::readying);
		p.take(p.node.fault(Fact::configureFailed, "card gone"));
		p.settle();
		CHECK(p.health().attempt == 2);
		CHECK(p.health().retryIn == 60s);
	}
}

TEST_CASE("A failure while reconfiguring, or held during a stop, came after the node rested",
          "[lifecycle][machines][recovery]") {
	SECTION("reconfiguring") {
		Probe p = runningWith();
		p.changeInPlace();
		REQUIRE(p.phase() == NodePhase::reconfiguring);
		p.take(p.node.fault(Fact::nodeLost, "lost mid-change"));
		p.settle();
		REQUIRE(p.phase() == NodePhase::recovering);
		CHECK(p.health().retryIn == 1s);
	}
	SECTION("held during a stop's fade") {
		Probe p = runningWith();
		p.take(p.node.stop());
		REQUIRE(p.node.configuration().state() == ConfigState::fading);
		p.take(p.node.fault(Fact::nodeLost, "lost while stopping"));
		p.settle();
		REQUIRE(p.phase() == NodePhase::recovering);
		CHECK(p.health().retryIn == 1s);
		CHECK(p.health().wanted == Wanted::stopped);
	}
	SECTION("held during a stop asked before the first drive: it never rested, so the longest wait") {
		Probe p;
		p.add({.recovery = RecoveryPolicy{}});
		p.take(p.node.blockReady());
		p.take(p.node.resourcesReady());
		REQUIRE(p.node.configuration().state() == ConfigState::arming);
		p.take(p.node.stop());
		p.take(p.node.fault(Fact::engine, "card gone"));
		REQUIRE(p.node.heldFault() == Failure{FailureCode::engineRefused, "card gone"});
		p.settle();
		REQUIRE(p.phase() == NodePhase::recovering);
		CHECK(p.health().reason == Failure{FailureCode::engineRefused, "card gone"});
		CHECK(p.health().retryIn == 60s);
		CHECK(p.health().wanted == Wanted::stopped);
	}
}

TEST_CASE("A minute running unbroken resets the count and the wait, and a stale minute resets nothing",
          "[lifecycle][machines][recovery]") {
	Probe p = runningWith();
	failRunning(p);
	waitEnds(p);
	failRunning(p);
	REQUIRE(p.health().attempt == 2);
	waitEnds(p);
	REQUIRE(p.phase() == NodePhase::running);
	const RT healthy = p.timers.back();
	REQUIRE(healthy.kind == RT::Kind::healthy);

	SECTION("the minute passes while it runs") {
		CHECK(p.node.recoveryHealthy(healthy.generation).empty());
		CHECK(p.node.attempt() == 0);
		failRunning(p);
		CHECK(p.health().attempt == 1);
		CHECK(p.health().retryIn == 1s);
	}
	SECTION("it stopped and started again: the first running's minute is stale") {
		p.take(p.node.stop());
		p.settle();
		p.take(p.node.start());
		p.settle();
		REQUIRE(p.phase() == NodePhase::running);
		p.take(p.node.recoveryHealthy(healthy.generation));
		CHECK(p.node.attempt() == 2);
		failRunning(p);
		CHECK(p.health().attempt == 3);
		CHECK(p.health().retryIn == 4s);
	}
	SECTION("it is stopped when the minute ends") {
		p.take(p.node.stop());
		p.settle();
		p.take(p.node.recoveryHealthy(healthy.generation));
		CHECK(p.node.attempt() == 2);
	}
}

TEST_CASE("A start, a restart or a change skips the wait, keeping the count, and the stale wait then changes nothing",
          "[lifecycle][machines][recovery]") {
	Probe p = runningWith();
	failRunning(p);
	REQUIRE(p.phase() == NodePhase::recovering);
	const RT wait = lastWait(p);
	p.clear();
	p.timers.clear();
	NodeCause expected{NodeCause::Kind::retry, std::nullopt, {}};
	SECTION("start") { CHECK(p.take(p.node.start()) == std::optional<LifecycleReply>{LifecycleApplied::retry}); }
	SECTION("restart") { CHECK(p.take(p.node.restart()) == std::optional<LifecycleReply>{LifecycleApplied::retry}); }
	SECTION("a change of a key that is not live") {
		p.change({"path"});
		expected = NodeCause{NodeCause::Kind::settings, std::nullopt, {"path"}};
	}
	CHECK(p.timers == std::vector<RT>{{RT::Kind::cancel, wait.generation}});
	CHECK(p.phase() == NodePhase::configuring);
	CHECK(p.health().cause == expected);
	CHECK(p.node.recoveryWaitEnded(wait.generation).empty());
	p.settle();
	REQUIRE(p.phase() == NodePhase::running);
	failRunning(p);
	CHECK(p.health().attempt == 2); // the count was kept
	CHECK(p.health().retryIn == 2s);
}

TEST_CASE("A disable or a removal cancels the wait, and a disabled node never recovers",
          "[lifecycle][machines][recovery]") {
	Probe p = runningWith();
	failRunning(p);
	const RT wait = lastWait(p);
	p.clear();
	p.timers.clear();
	SECTION("disable, then enable configures afresh") {
		p.take(p.node.disable());
		CHECK(p.timers == std::vector<RT>{{RT::Kind::cancel, wait.generation}});
		CHECK(p.phase() == NodePhase::disabled);
		CHECK(p.node.recoveryWaitEnded(wait.generation).empty());
		CHECK(p.phase() == NodePhase::disabled);
		p.take(p.node.enable());
		CHECK(p.health().cause == NodeCause{NodeCause::Kind::enabling, std::nullopt, {}});
	}
	SECTION("remove") {
		p.take(p.node.remove());
		CHECK(p.timers == std::vector<RT>{{RT::Kind::cancel, wait.generation}});
		CHECK(p.gone);
		CHECK(p.node.recoveryWaitEnded(wait.generation).empty());
	}
}

TEST_CASE("A lost block, a wedged data loop or a type's policy keep a failed node failed",
          "[lifecycle][machines][recovery]") {
	SECTION("the block lost while recovering cancels the wait, for good") {
		Probe p = runningWith();
		failRunning(p);
		const RT wait = lastWait(p);
		p.timers.clear();
		p.take(p.node.blockLost("no driver"));
		p.settle();
		CHECK(p.timers == std::vector<RT>{{RT::Kind::cancel, wait.generation}});
		CHECK(p.phase() == NodePhase::failed);
		CHECK(p.health().lastFailure == Failure{FailureCode::engineRefused, "no driver"});
		CHECK(p.node.recoveryWaitEnded(wait.generation).empty());
		CHECK(p.phase() == NodePhase::failed);
	}
	SECTION("the block lost while running never recovers") {
		Probe p = runningWith();
		p.take(p.node.blockLost("no driver"));
		p.settle();
		CHECK(p.phase() == NodePhase::failed);
		CHECK(p.timers.empty());
	}
	SECTION("the data loop wedged while recovering") {
		Probe p = runningWith();
		failRunning(p);
		const RT wait = lastWait(p);
		p.timers.clear();
		p.take(p.node.dataLoopWedged());
		CHECK(p.timers == std::vector<RT>{{RT::Kind::cancel, wait.generation}});
		CHECK(p.phase() == NodePhase::failed);
	}
	SECTION("none: failed until asked") {
		Probe p = runningWith(RecoveryPolicy{RecoveryPolicy::Kind::none});
		failRunning(p);
		CHECK(p.phase() == NodePhase::failed);
		CHECK(p.timers.empty());
		CHECK(p.take(p.node.start()) == std::optional<LifecycleReply>{LifecycleApplied::retry});
	}
	SECTION("a cap of two attempts in a row, then failed until asked") {
		Probe p = runningWith(RecoveryPolicy{RecoveryPolicy::Kind::attempts, 2});
		failRunning(p);
		waitEnds(p);
		failRunning(p);
		REQUIRE(p.health().attempt == 2);
		waitEnds(p);
		failRunning(p);
		CHECK(p.phase() == NodePhase::failed);
		CHECK(p.node.attempt() == 2);
		// An operator's retry is made, and a failure after it keeps the node failed: the count is kept.
		p.take(p.node.restart());
		p.settle();
		failRunning(p);
		CHECK(p.phase() == NodePhase::failed);
	}
}

TEST_CASE("A stop held while recovering makes the attempt rest stopped", "[lifecycle][machines][recovery]") {
	Probe p = runningWith();
	failRunning(p);
	CHECK(p.take(p.node.stop()) == std::optional<LifecycleReply>{LifecycleApplied::stop});
	CHECK(p.phase() == NodePhase::recovering);
	CHECK(p.health().wanted == Wanted::stopped);
	waitEnds(p);
	CHECK(p.phase() == NodePhase::stopped);
	CHECK(p.node.stopHeld());
}

TEST_CASE("A start that cancels a stop in flight applies the fault held for that stop, which never lingers",
          "[lifecycle][machines][recovery]") {
	Probe p = runningWith();
	p.take(p.node.stop());
	p.settle();
	REQUIRE(p.phase() == NodePhase::stopped);
	p.take(p.node.start());
	REQUIRE(p.node.configuration().state() == ConfigState::arming);
	p.take(p.node.stop());
	p.take(p.node.fault(Fact::engine, "card gone"));
	REQUIRE(p.node.heldFault() == Failure{FailureCode::engineRefused, "card gone"});
	p.take(p.node.start());
	CHECK_FALSE(p.node.heldFault().has_value());
	p.settle();
	CHECK(p.phase() == NodePhase::recovering);
	CHECK(p.health().reason == Failure{FailureCode::engineRefused, "card gone"});
	CHECK(p.health().retryIn == 1s); // the node had rested: it ran, then rested stopped
	waitEnds(p);
	REQUIRE(p.phase() == NodePhase::running);
	// A later, ordinary stop rests stopped: nothing of that fault is left to fail it.
	p.take(p.node.stop());
	p.settle();
	CHECK(p.phase() == NodePhase::stopped);
}

TEST_CASE("A start() that throws waits by whether the node had rested before that start",
          "[lifecycle][machines][recovery]") {
	SECTION("it rested stopped, then its start() threw: the first wait") {
		Probe p = runningWith();
		p.take(p.node.stop());
		p.settle();
		REQUIRE(p.phase() == NodePhase::stopped);
		p.take(p.node.start());
		p.settle();
		REQUIRE(p.phase() == NodePhase::running);
		p.take(p.node.startThrew("start() threw: boom"));
		p.settle();
		REQUIRE(p.phase() == NodePhase::recovering);
		CHECK(p.health().reason == Failure{FailureCode::startFailed, "start() threw: boom"});
		CHECK(p.health().retryIn == 1s);
	}
	SECTION("its first start() threw: it never rested, so the longest wait") {
		Probe p;
		p.add({.recovery = RecoveryPolicy{}});
		p.take(p.node.blockReady());
		p.take(p.node.resourcesReady());
		p.take(p.node.driven(p.node.configuration().barrier()));
		REQUIRE(p.phase() == NodePhase::running);
		p.take(p.node.startThrew("start() threw: boom"));
		p.settle();
		REQUIRE(p.phase() == NodePhase::recovering);
		CHECK(p.health().retryIn == 60s);
	}
}

TEST_CASE("A disable and an enable keep the count, and an enable whose configuration fails is retried",
          "[lifecycle][machines][recovery]") {
	SECTION("the count is kept") {
		Probe p = runningWith();
		failRunning(p);
		REQUIRE(p.health().attempt == 1);
		p.take(p.node.disable());
		p.settle();
		p.take(p.node.enable());
		p.settle();
		REQUIRE(p.phase() == NodePhase::running);
		failRunning(p);
		CHECK(p.health().attempt == 2);
		CHECK(p.health().retryIn == 2s);
	}
	SECTION("the enable's configuration fails") {
		Probe p = runningWith();
		p.take(p.node.disable());
		p.settle();
		REQUIRE(p.phase() == NodePhase::disabled);
		p.take(p.node.enable());
		REQUIRE(p.node.configuration().state() == ConfigState::readying);
		p.take(p.node.fault(Fact::hookThrew, "configure threw: no file"));
		p.settle();
		REQUIRE(p.phase() == NodePhase::recovering);
		CHECK(p.health().attempt == 1);
		waitEnds(p);
		CHECK(p.phase() == NodePhase::running);
	}
}

TEST_CASE("A change in place begins the healthy minute again, as a new run", "[lifecycle][machines][recovery]") {
	Probe p = runningWith();
	failRunning(p);
	waitEnds(p);
	REQUIRE(p.phase() == NodePhase::running);
	const RT first = p.timers.back();
	REQUIRE(first.kind == RT::Kind::healthy);
	p.timers.clear();
	p.changeInPlace();
	p.settle();
	REQUIRE(p.phase() == NodePhase::running);
	REQUIRE_FALSE(p.timers.empty());
	const RT second = p.timers.back();
	CHECK(second.kind == RT::Kind::healthy);
	CHECK(second.generation != first.generation);
	CHECK(p.node.recoveryHealthy(first.generation).empty()); // the first run's minute is stale
	CHECK(p.node.attempt() == 1);
	p.take(p.node.recoveryHealthy(second.generation));
	CHECK(p.node.attempt() == 0);
}

TEST_CASE("A configuration leaked at the close deadline lets its failed node recover",
          "[lifecycle][machines][recovery]") {
	Probe p = runningWith();
	p.take(p.node.fault(Fact::nodeLost, "it died"));
	for (int i = 0; i < 8 && p.node.configuration().state() != ConfigState::tearing; ++i) p.step();
	REQUIRE(p.node.configuration().state() == ConfigState::tearing);
	p.take(p.node.closeBound());
	CHECK(p.did(K::leak));
	CHECK(p.phase() == NodePhase::recovering);
	waitEnds(p);
	CHECK(p.phase() == NodePhase::running);
}

TEST_CASE("A failed node says it waits for a start only when no attempt of its own will come",
          "[lifecycle][machines][recovery]") {
	SECTION("its type recovers: the failed it tells while its configuration closes is not a wait for a start") {
		Probe p = runningWith();
		p.take(p.node.fault(Fact::nodeLost, "it died"));
		REQUIRE(p.phase() == NodePhase::failed);
		CHECK_FALSE(p.health().waitsForStart);
		p.settle();
		REQUIRE(p.phase() == NodePhase::recovering);
		CHECK_FALSE(p.health().waitsForStart);
	}
	SECTION("its type never recovers") {
		Probe p = runningWith(RecoveryPolicy{RecoveryPolicy::Kind::none});
		p.take(p.node.fault(Fact::nodeLost, "it died"));
		p.settle();
		REQUIRE(p.phase() == NodePhase::failed);
		CHECK(p.health().waitsForStart);
	}
	SECTION("its cap is spent") {
		Probe p = runningWith(RecoveryPolicy{RecoveryPolicy::Kind::attempts, 1});
		failRunning(p);
		REQUIRE(p.phase() == NodePhase::recovering);
		p.take(p.node.recoveryWaitEnded(lastWait(p).generation));
		REQUIRE(p.node.configuration().state() == ConfigState::readying);
		p.take(p.node.fault(Fact::configureFailed, "still gone"));
		p.settle();
		REQUIRE(p.phase() == NodePhase::failed);
		CHECK(p.health().waitsForStart);
		// Asked, it tries again: no longer waiting.
		p.take(p.node.start());
		CHECK_FALSE(p.health().waitsForStart);
	}
	SECTION("its block is lost: no start retries it, which blockLost says, so it waits for nothing") {
		Probe p = runningWith();
		p.take(p.node.blockLost("gone"));
		p.settle();
		REQUIRE(p.phase() == NodePhase::failed);
		CHECK(p.health().blockLost);
		CHECK_FALSE(p.health().waitsForStart);
	}
}
