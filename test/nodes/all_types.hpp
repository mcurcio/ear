// Every node type, as the all-type tests get them: from the generated list. The harness keeps a store and a recording
// in memory.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "ear/all_node_types/all_node_types.hpp"
#include "ear/core/settings_table.hpp"

namespace ear::test {

inline std::vector<std::unique_ptr<const NodeType>> allTypes() { return nodes::allNodeTypes(); }

/// Settings `type` accepts, the one home of what the all-type tests need of a type: together they give every key it
/// declares. Throws, naming the type, when it has none here: Catch reports the test's failure.
inline const std::vector<NodeSettings>& validSettings(std::string_view type) {
	static const std::map<std::string, std::vector<NodeSettings>, std::less<>> valid{
		{"white", {NodeSettings::object()}},
		// A family's key is given by a member (docs/writing-a-node-type.md#indexed-families).
		{"gain", {{{"channels", 2}, {"gainDb", -6.0}, {"mute", false}, {"trimDb.1", 0.5}, {"invert.2", true}}}},
		{"mix", {{{"inputs", 3}, {"channels", 2}, {"levelDb.1", -6.0}, {"mute.2", true}, {"masterDb", -3.0}}}},
		{"select", {{{"inputs", 3}, {"channels", 2}, {"input", "in2"}, {"fadeMs", 20}}}},
		{"eq",
	     {{{"channels", 2},
	       {"bands", 2},
	       {"type.1", "lowShelf"},
	       {"freqHz.1", 120.0},
	       {"gainDb.1", 3.0},
	       {"q.2", 2.0}}}},
		{"crossover", {{{"channels", 2}, {"freqHz", 120.0}, {"slope", "lr8"}}}},
		{"delay", {{{"channels", 2}, {"ms.1", 5.0}, {"ms.2", 12.5}}}},
		{"limiter",
	     {{{"channels", 2}, {"ceilingDb", -3.0}, {"releaseMs", 50.0}, {"lookaheadMs", 2.5}, {"link", false}}}},
		{"compressor",
	     {{{"channels", 2},
	       {"thresholdDb", -30.0},
	       {"ratio", 3.0},
	       {"kneeDb", 4.0},
	       {"attackMs", 5.0},
	       {"releaseMs", 200.0},
	       {"makeupDb", 2.0},
	       {"link", false},
	       {"key", true}}}},
		{"gate",
	     {{{"channels", 2},
	       {"thresholdDb", -50.0},
	       {"hysteresisDb", 4.0},
	       {"rangeDb", -40.0},
	       {"attackMs", 2.0},
	       {"holdMs", 80.0},
	       {"releaseMs", 300.0},
	       {"link", false},
	       {"key", true}}}},
		{"tone", {{{"freqHz", 440.0}, {"levelDb", -12.0}, {"channels", 2}}}},
		{"airplay", {{{"name", "Kitchen"}, {"airplay2", true}, {"volumeRangeDb", 60}}}},
		{"file", {{{"path", "a.wav"}}}},
		// Two, differing in path, loop and crossfade, all changed in place; both folders hold no audio file
		// (mediaFiles), so the list is empty and the node runs on, writing silence.
		{"player",
	     {{{"path", "album"}, {"channels", 2}, {"loop", true}, {"crossfadeS", 2.5}},
	      {{"path", "other"}, {"channels", 2}, {"loop", false}, {"crossfadeS", 0.0}}}},
		{"card", {{{"card", "Pro24"}, {"playback", 2}, {"capture", 2}}}},
		// Two, differing in every key a change makes in place, so the all-type change in place has a pair.
		{"rtp",
	     {{{"address", "0.0.0.0"},
	       {"port", 5004},
	       {"format", "L24"},
	       {"channels", 2},
	       {"rate", 48000},
	       {"latencyMs", 100}},
	      {{"address", "239.69.0.1"},
	       {"port", 5006},
	       {"format", "L16"},
	       {"channels", 2},
	       {"rate", 44100},
	       {"latencyMs", 200}}}},
		// "port" only without "server", so it takes two objects to give every key.
		{"sendspin", {{{"port", 8928}, {"name", "Kitchen"}}, {{"server", "ws://a/b"}, {"name", "Kitchen"}}}}};
	const auto found = valid.find(type);
	if (found == valid.end()) {
		throw std::runtime_error("no valid settings for " + std::string(type) +
		                         ": add them to test/nodes/all_types.hpp");
	}
	return found->second;
}

/// The files each harness's media folder holds for `type` (docs/writing-a-node-type.md#the-media-folder), by path:
/// what its valid settings name must exist, as a missing path fails a node that reads it.
inline std::map<std::string, std::string> mediaFiles(std::string_view type) {
	if (type == "player") return {{"album/cover.jpg", "not audio"}, {"other/notes.txt", "not audio"}};
	return {};
}

/// The key `settings` give row `row` of `type` by: a plain row's own key; for an indexed family, the first of its members
/// they hold, else its first member, `<key>.1` (docs/writing-a-node-type.md#indexed-families).
inline std::string givenKey(const NodeType& type, std::string_view row, const NodeSettings& settings) {
	for (const SettingRow* declared : type.schema().settings) {
		if (declared->key != row || declared->maxMembers == 0) continue;
		for (std::uint32_t member = 1; member <= declared->maxMembers; ++member) {
			std::string key = std::string(row) + "." + std::to_string(member);
			if (settings.contains(key)) return key;
		}
		return std::string(row) + ".1";
	}
	return std::string(row);
}

} // namespace ear::test
