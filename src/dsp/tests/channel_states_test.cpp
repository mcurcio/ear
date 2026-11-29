// ChannelStates (ear/dsp/channel_states.hpp): its rules called directly, then through a small test type in the type
// harness, whose code plays on each channel a counter its block keeps, one more every frame. So a block carried on
// sample for sample plays the frames counted since the last start, a block reset to rest starts again from 0, and a
// block made new by a reshape starts from 0 too: what each channel plays says which block it reads.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/testing/type_harness.hpp"

// Named, never unnamed: every table, row and spec a template is keyed on (settings_table.hpp, linkage).
namespace channel_states_test {
using namespace ear;
using dsp::ChannelStates;

/// Each block made, (id, channel from 0), and each destroyed, by id, in order.
std::vector<std::pair<int, std::size_t>> made;
std::vector<int> destroyed;

/// A channel's counter. A moved-from block has id 0 and counts no destruction.
struct Counter {
	int id;
	float next = 0.0F;
	explicit Counter(std::size_t channel) : id(static_cast<int>(made.size()) + 1) { made.emplace_back(id, channel); }
	Counter(Counter&& other) noexcept : id(std::exchange(other.id, 0)), next(other.next) {}
	Counter(const Counter&) = delete;
	Counter& operator=(const Counter&) = delete;
	Counter& operator=(Counter&&) = delete;
	~Counter() {
		if (id != 0) destroyed.push_back(id);
	}
	void reset() noexcept { next = 0.0F; }
};

void clear() {
	made.clear();
	destroyed.clear();
}

bool isDestroyed(int id) { return std::ranges::find(destroyed, id) != destroyed.end(); }

constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, 8, "channels"), 4u).shapesPorts().inPlace();
constexpr auto tagRow = setting::defaulted("tag", setting::number(0, 100), 0u).inPlace();
constexpr auto out = bank::output<"out">;
constexpr TypeSpec spec{.settings = SettingsTable<channelsRow, tagRow>{"counter"}, .banks = Banks<out>{}};

bool holdOut = false; // the change version holds out, so its commit point waits for the test

struct CounterCode {
	ChannelStates<Counter>::View view;
	void prepare(const AudioFormat&) { view.prepare(); }
	void process(Io<spec> io, const GraphCycle&) noexcept {
		const auto outs = io[out];
		for (std::size_t c = 0; c < outs.size(); ++c) {
			Counter& counter = view[c];
			for (float& sample : outs[c]) {
				sample = counter.next;
				counter.next += 1.0F;
			}
		}
	}
	void release() noexcept { view.release(); }
};

struct Counting {
	using Checked = CheckedOf<spec>;
	static Members<spec> ports(const Checked& s) { return {out(members(s.get<channelsRow>()))}; }
	ChannelStates<Counter> states;
	static Counter make(std::size_t channel) { return Counter(channel); }
	Configured configure(CreateOf<spec>& cx, const Checked& s) {
		return cx.applied(CounterCode{states.create(s.get<channelsRow>(), make)});
	}
	Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
		if (holdOut) cx.hold(out);
		return cx.applied(CounterCode{states.change(old.get<channelsRow>(), now.get<channelsRow>(), make)});
	}
};

using Harness = testing::TypeHarness<spec, Counting>;

std::unique_ptr<Harness> running(testing::HarnessOptions options = {}) {
	clear();
	holdOut = false;
	auto h = std::make_unique<Harness>(std::move(options));
	REQUIRE_FALSE(h->parse(NodeSettings::object()));
	h->add();
	h->blockReady();
	if (h->phase() != "running") h->node().completeBarrier();
	REQUIRE(h->phase() == "running");
	return h;
}

/// Every channel of the last cycle of `frames` frames plays `first`, `first + 1`, ...: each channel's block has counted
/// `first` frames since the last start.
bool counts(const Harness& h, std::size_t channels, float first, std::uint32_t frames = 256) {
	for (std::size_t c = 0; c < channels; ++c) {
		const std::span<const float> samples = h.output(out, c).first(frames);
		for (std::uint32_t i = 0; i < frames; ++i)
			if (samples[i] != first + static_cast<float>(i)) return false;
	}
	return true;
}

bool told(Harness& h, NodePhase phase) {
	return std::ranges::any_of(h.node().healths(), [&](const NodeHealth& one) { return one.phase == phase; });
}

} // namespace channel_states_test
using namespace channel_states_test;

TEST_CASE("A change's set keeps the current blocks of the channels that stay and makes the added ones; its pending set "
          "becomes current once the next change's old count says it committed",
          "[dsp][channel_states]") {
	clear();
	ChannelStates<Counter> states;
	std::optional<ChannelStates<Counter>::View> running = states.create(2, Counting::make);
	(*running)[0].next = 5.0F;
	CHECK(made == std::vector<std::pair<int, std::size_t>>{{1, 0}, {2, 1}});

	// 2 -> 3 commits: the new code views blocks 1 and 2 and a new 3; the old code goes.
	ChannelStates<Counter>::View three = states.change(2, 3, Counting::make);
	CHECK(three.size() == 3);
	CHECK(three[0].next == 5.0F);
	CHECK(&three[1] == &(*running)[1]);
	CHECK(made.back() == std::pair<int, std::size_t>{3, 2});
	running.reset();
	CHECK(destroyed.empty());
	CHECK(states.size() == 2); // not told of the commit yet

	// 3 -> 1: its old count is the pending set's, so that set is current, and this change builds from it.
	std::optional<ChannelStates<Counter>::View> one = states.change(3, 1, Counting::make);
	CHECK(states.size() == 3);
	CHECK(made.size() == 3);
	// It ends uncommitted (its code destroyed unrun): the next change's old count is 3, not 1, and builds from the
	// current set, its blocks 2 and 3 intact.
	one.reset();
	CHECK(destroyed.empty());
	ChannelStates<Counter>::View four = states.change(3, 4, Counting::make);
	CHECK(&four[2] == &three[2]);
	CHECK(made.back() == std::pair<int, std::size_t>{4, 3});
	// A newer change supersedes that one (its old count is still 3): built from the current set, channels 4 and 5 are
	// new blocks, and they go with its code.
	{
		ChannelStates<Counter>::View five = states.change(3, 5, Counting::make);
		CHECK(&five[2] == &three[2]);
		CHECK(made == std::vector<std::pair<int, std::size_t>>{{1, 0}, {2, 1}, {3, 2}, {4, 3}, {5, 3}, {6, 4}});
	}
	CHECK(destroyed == std::vector<int>{5, 6});
	CHECK_FALSE(isDestroyed(4)); // the superseded change's code still views it
}

TEST_CASE("A prepare with no other code prepared resets every block it views, one with another prepared leaves them",
          "[dsp][channel_states]") {
	clear();
	ChannelStates<Counter> states;
	ChannelStates<Counter>::View first = states.create(2, Counting::make);
	first.prepare(); // a start
	first[0].next = 7.0F;
	first[1].next = 9.0F;
	ChannelStates<Counter>::View second = states.change(2, 2, Counting::make);
	second.prepare(); // a change while the first plays
	CHECK(second[0].next == 7.0F);
	CHECK(second[1].next == 9.0F);
	first.release();  // the swap's old code
	second.release(); // a stop's silence
	second.prepare(); // the start after it
	CHECK(second[0].next == 0.0F);
	CHECK(second[1].next == 0.0F);
	// A second prepare without a release counts once: one release brings the count back to none.
	second[0].next = 3.0F;
	second.prepare();
	second.release();
	ChannelStates<Counter>::View third = states.change(2, 2, Counting::make);
	third.prepare();
	CHECK(third[0].next == 0.0F);
	// A view destroyed prepared lowers the count.
	{
		ChannelStates<Counter>::View held = std::move(third);
		held[0].next = 4.0F;
	}
	ChannelStates<Counter>::View fourth = states.change(2, 2, Counting::make);
	fourth.prepare();
	CHECK(fourth[0].next == 0.0F);
}

TEST_CASE("A reshape 4 to 2 superseded before its commit keeps the running code's blocks 3 and 4 alive, and the next "
          "change builds from the running set",
          "[dsp][channel_states][reshape]") {
	auto owned = running(testing::HarnessOptions{.autoComplete = false});
	auto& h = *owned;
	std::uint32_t frames = 0;
	for (int i = 0; i < 4; ++i, frames += 256) h.process(); // past the start's fade-in
	CHECK(counts(h, 4, static_cast<float>(frames - 256)));
	CHECK(made.size() == 4);

	// 4 -> 2, held: its commit point waits. Then 4 -> 6 supersedes it, from the applied 4: built from the running set,
	// so only channels 5 and 6 are new blocks; then 4 -> 3 supersedes that, and 5 and 6 go with its code.
	holdOut = true;
	REQUIRE(h.change({{"channels", 2}}) == NodeOutcome::reshape);
	REQUIRE(h.phase() == "reconfiguring");
	REQUIRE(h.change({{"channels", 6}}) == NodeOutcome::reshape);
	CHECK(made == std::vector<std::pair<int, std::size_t>>{{1, 0}, {2, 1}, {3, 2}, {4, 3}, {5, 4}, {6, 5}});
	CHECK(destroyed.empty());
	REQUIRE(h.change({{"channels", 3}}) == NodeOutcome::reshape);
	CHECK(made.size() == 6); // channel 3 is block 3 again
	CHECK(destroyed == std::vector<int>{5, 6});

	// The running 4-channel code still counts on blocks 1 to 4 under the hold (inside its 5 ms ramp, so no cycle ends
	// it at zero), none freed.
	for (int i = 0; i < 3; ++i, frames += 64) h.process(64);
	CHECK(h.swaps() == 0);
	CHECK(destroyed == std::vector<int>{5, 6});
	h.acknowledgeHolds();
	h.node().completeBarrier(); // the commit's swap: the code for 3 channels on blocks 1, 2 and 3
	REQUIRE(h.phase() == "running");
	CHECK(h.swaps() == 1);
	for (int i = 0; i < 4; ++i, frames += 256) h.process(); // past the hold's fade back in
	// Every channel plays the frames counted since the start: block 3 carried on sample for sample, never reset or new.
	CHECK(counts(h, 3, static_cast<float>(frames - 256)));
	CHECK(h->unwritten() == 0);
	// Block 4 is the current set's until the next change version learns the commit.
	CHECK_FALSE(isDestroyed(4));

	// A change in place while playing: its old count is the committed set's, so block 4 goes now; the new code's
	// prepare finds the old one prepared and carries the counters on.
	holdOut = false;
	REQUIRE(h.change({{"channels", 3}, {"tag", 1}}) == NodeOutcome::reconfigure);
	CHECK(destroyed == std::vector<int>{5, 6, 4});
	h.process();
	frames += 256;
	h.node().completeBarrier();
	CHECK(h.swaps() == 2);
	h.process();
	CHECK(counts(h, 3, static_cast<float>(frames)));
	CHECK_FALSE(told(h, NodePhase::stopping)); // never restarted
	CHECK(made.size() == 6);
}

TEST_CASE("A stop and a start reset the state to rest, a change while playing does not, and nor does a change while "
          "stopped once started",
          "[dsp][channel_states]") {
	auto owned = running();
	auto& h = *owned;
	std::uint32_t frames = 0;
	for (int i = 0; i < 4; ++i, frames += 256) h.process();
	REQUIRE(counts(h, 4, static_cast<float>(frames - 256)));

	// A change while playing: the new code carries on from the last sample the old one wrote.
	REQUIRE(h.change({{"tag", 1}}) == NodeOutcome::reconfigure);
	CHECK(h.swaps() == 1);
	h.process();
	CHECK(counts(h, 4, static_cast<float>(frames)));

	// A stop and a start: the start's prepare finds no code prepared and resets every block to rest.
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");
	for (int i = 0; i < 4; ++i) h.process();
	CHECK(counts(h, 4, 3.0F * 256.0F)); // counted from 0 at the start, nothing left from before the stop

	// A change while stopped makes a code that is not prepared; the start prepares it, from rest.
	REQUIRE(h.stop().has_value());
	REQUIRE(h.change({{"tag", 2}}) == NodeOutcome::reconfigure);
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	for (int i = 0; i < 4; ++i) h.process();
	CHECK(counts(h, 4, 3.0F * 256.0F));
	CHECK(made.size() == 4); // the same blocks throughout
	CHECK(destroyed.empty());
}
