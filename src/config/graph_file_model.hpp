// The graph file model (docs/graph-file.md#edits-at-the-source): one knobly graph of ear.conf,
// its read with ear's directives, and the five graph edits made at the source. A keeper-thread
// object; no knobly type is in this header, and ear_config's headers are its own (no other package
// includes them).
#pragma once
#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include "ear/control/graph_file_state.hpp"
#include "ear/core/graph_spec.hpp"
#include "ear/core/node_catalogue.hpp"
#include "ear/core/node_type.hpp"
#include "reach_index.hpp"
namespace ear::config {
inline constexpr std::string_view rootDocument = "ear.conf";
/// The most of ear.conf ear reads (the disk refuses a larger file) and so the most it keeps: a text
/// over it, a candidate's included, does not load (tooLargeCode).
inline constexpr std::size_t maxDocumentBytes = 1 << 20;
// ear's own diagnostic codes (knobly program codes must hold a '/'): their one home
inline constexpr std::string_view missingFileCode = "ear/missing-file";
inline constexpr std::string_view unreadableFileCode = "ear/unreadable-file";
inline constexpr std::string_view includeUnsupportedCode = "ear/include-unsupported";
inline constexpr std::string_view unknownDirectiveCode = "ear/unknown-directive";
inline constexpr std::string_view badDirectiveCode = "ear/bad-directive";
inline constexpr std::string_view missingDirectiveCode = "ear/missing-directive";
inline constexpr std::string_view badRateCode = "ear/bad-rate";
inline constexpr std::string_view tooLargeCode = "ear/too-large";
inline constexpr std::string_view unwritableEditCode = "ear/unwritable-edit";
inline constexpr std::string_view notOneNodeCode = "ear/not-one-node";  // node.setText: not one node statement
inline constexpr std::string_view nodeRenamedCode = "ear/node-renamed"; // node.setText: another name
/// ear.conf as read from disk: its text; std::nullopt when it is not there; or why it cannot be read.
using DiskText = std::expected<std::optional<std::string>, std::string>;
/// Where each wanted item is written: parallel to GraphSpec::nodes and GraphSpec::routes.
struct Placements {
	std::vector<control::TextPlace> nodes;
	std::vector<control::TextPlace> routes;
};
/// Why an edit cannot be made in the file. The CommandError is UnknownNode, UnknownRoute or InvalidSettings only;
/// the FileRefusal is SharedDefinition only.
using EditRefusal = std::variant<CommandError, control::FileRefusal>;
class GraphFileModel;
/// A candidate: a fresh load of this model's text with the edit applied and read again; std::nullopt
/// when the edit changes nothing (the same settings, an identical node, an existing route).
using EditOutcome = std::expected<std::optional<GraphFileModel>, EditRefusal>;
struct GraphFileRead {
	std::vector<control::Diagnostic> diagnostics; // knobly's in its order, then ear's in text order
	std::optional<AudioFormat> format;            // graph's rate and block_size read, no diagnostic placed on them
	std::optional<GraphSpec> wanted;              // only when no diagnostic is an error
	Placements placements;                        // empty when wanted is absent
	/// Where each wanted node's statement is written, parallel to wanted's nodes; only when wanted is present.
	std::optional<std::vector<control::NodeText>> nodeTexts;
	bool hasErrors() const noexcept;
};
/// One knobly graph of ear.conf and its read. Used on one thread at a time (knobly handles are not
/// thread-safe); it may be moved to a thread before that thread starts.
class GraphFileModel {
public:
	/// Pure (no I/O): knobly's processor with no extension registered, over knobly's memory source
	/// holding only rootDocument. Missing: text "", exactly one error missingFileCode at 1:1
	/// ("ear.conf is not there"). Unreadable: text "", exactly one error unreadableFileCode at 1:1
	/// ("ear.conf cannot be read: <detail>"). Over maxDocumentBytes: text "", exactly one error
	/// tooLargeCode at 1:1. `catalogue` outlives the model.
	static GraphFileModel load(const DiskText& disk, const NodeCatalogue& catalogue);
	GraphFileModel(GraphFileModel&& other) noexcept;
	GraphFileModel& operator=(GraphFileModel&& other) noexcept;
	~GraphFileModel();
	/// load(disk) against this model's catalogue (the keeper's disk loads and graphFile.set's text). Pure.
	GraphFileModel fresh(const DiskText& disk) const;
	const std::string& text() const noexcept;   // "" when missing or unreadable
	const GraphFileRead& read() const noexcept; // worked out at load
	// The graph edits, made at the source (docs/graph-file.md#edits-at-the-source).
	// Const: the model they are called on never changes. Precondition: read().wanted is present (the
	// keeper refuses file-invalid first); otherwise std::logic_error. A text knobly cannot write (a
	// control character other than newline, tab and carriage return) is refused before any edit, with
	// the code the desired graph would give it; anything else knobly's written layer throws is
	// InvalidText with one error unwritableEditCode at 1:1, never an exception.
	/// Each changed value's definition is set (every node using it changes too); an added key is
	/// appended in the node's own block (one is written when it has none); a removed key's statement
	/// is removed. SharedDefinition when an added or removed key's statement makes more than one
	/// rendered directive. The node's `disabled`, `title` and `label` lines are never touched; one of those keys in
	/// `settings` is InvalidSettings before any edit.
	EditOutcome updateNode(const NodeName& node, const NodeSettings& settings) const;
	/// Appends `node <type> <name>;` or `node <type> <name> { <key> <value>; ... }` (keys in JSON order): first its
	/// `title` line, then `disabled true;` when the node is disabled, the settings, and its `label` lines in port order.
	/// A `disabled`, `title` or `label` key in its settings is InvalidSettings; a title or label knobly cannot write,
	/// InvalidText as setTitle's.
	EditOutcome addNode(const NodeSpec& node) const;
	/// node.disable (docs/architecture.md#phases-states-and-what-is-wanted): edits only the node's own `disabled` line,
	/// setting its value to true (a variable it named is left as it is); with no such line, puts `disabled true;` first
	/// in its block, making `{ disabled true; }` for a node with none. SharedDefinition when the line edited (or, with
	/// none, the node's own statement) makes more than one rendered directive. Nothing when already disabled.
	EditOutcome disableNode(const NodeName& node) const;
	/// node.enable: removes the node's own `disabled` line, and a block it leaves with nothing in it, not even a
	/// comment (`node white noise { disabled true; }` comes back as `node white noise;`). SharedDefinition when that
	/// line makes more than one rendered directive. Nothing when the node is not disabled.
	EditOutcome enableNode(const NodeName& node) const;
	/// node.setTitle (docs/graph-file.md#titles-and-labels): sets the node's own `title` line's value to `title`, quoted
	/// (a variable it named is left as it is); with no such line, puts `title <text>;` first in its block (making one
	/// for a node with none). std::nullopt removes the line, and a block it leaves with nothing in it. Any text is a
	/// title but one knobly cannot write (a control character other than newline, tab and carriage return), which is
	/// InvalidText with one error unwritableEditCode. UnknownNode; SharedDefinition as for disableNode. Nothing when the
	/// node's title is already `title`.
	EditOutcome setTitle(const NodeName& node, const std::optional<std::string>& title) const;
	/// node.setLabel: as setTitle, for the node's own `label <port>` line, a new one appended last in its block.
	/// UnknownPort when setting a label on a port the node does not have now (clearing a label kept for a port gone is
	/// allowed).
	EditOutcome setLabel(const NodeName& node, const PortName& port, const std::optional<std::string>& label) const;
	/// Removes its statement and every route statement naming it; SharedDefinition when any of them
	/// makes more than one rendered directive, and then nothing is removed.
	EditOutcome removeNode(const NodeName& node) const;
	/// Appends `route <a>:<p> <b>:<q>;`.
	EditOutcome addRoute(const Route& route) const;
	/// Removes its statement; SharedDefinition when it makes more than one rendered directive.
	EditOutcome removeRoute(const Route& route) const;
	/// Removes the statement of each of `routes` (every one wanted) in one edit, as node.update's `dropRoutes` does
	/// (docs/control-port.md#changes-of-ports); SharedDefinition when any of them makes more than one rendered
	/// directive, and then nothing is removed.
	EditOutcome removeRoutes(const std::vector<Route>& routes) const;
	/// The public ports the wanted node of this name has, as its type's parse makes them (pure: the keeper's thread
	/// may ask); std::nullopt when there is no such node or its settings do not parse.
	std::optional<Ports> portsOf(const NodeName& node) const;
	/// The reach index of this version (docs/graph-file.md#reaches), made once and kept: none while the text has
	/// errors.
	std::shared_ptr<const ReachIndex> reachIndex() const;
	/// node.setText (docs/control-port.md#a-nodes-own-text): `text`, with the whitespace around it dropped, replaces the
	/// node's own statement (its byte range, owned comments included), and every other byte of the file is kept.
	/// UnknownNode; SharedDefinition at the statement when it is not the node's own (it sits in a snippet or makes
	/// several directives). The candidate is read whole, so the file's @set and @snippet lines apply; when it has
	/// errors, or where the text went it holds anything but one top-level `node` statement (notOneNodeCode) of the same
	/// name (nodeRenamedCode), InvalidText whose diagnostics are placed in `text` (a diagnostic elsewhere in the file
	/// is placed at the text's start, or its end when after it, its message prefixed with its place in this model's
	/// text). Nothing when the text is the statement's own.
	EditOutcome setNodeText(const NodeName& node, const std::string& text) const;
	/// node.addText (docs/control-port.md#a-nodes-own-text): `text`, with the whitespace around it dropped, appended after
	/// the last top-level statement as addNode appends (knobly writes it in the file's own line ending). knobly parses it
	/// alone first (its syntax errors are InvalidText placed in `text`), so it can never run into the file; then the
	/// candidate is read whole, so @set and @snippet apply, and its errors are InvalidText placed in `text`. It must be
	/// exactly one `node` statement (notOneNodeCode). A taken name, an unknown type or refused settings are the
	/// graph's to judge.
	EditOutcome addNodeText(const std::string& text) const;

private:
	/// setTitle's and setLabel's edit, the text checked: `values` (knobly text) become the values of the node's own `key`
	/// line (with `port`, the one naming it), or a `<key> <values>;` line put in its block (first, or last); none
	/// removes that line.
	EditOutcome setDisplayLine(const NodeName& node, std::string_view key, const std::optional<PortName>& port,
	                           const std::optional<std::string>& values, bool first) const;
	struct Impl;
	std::unique_ptr<Impl> impl_;
	explicit GraphFileModel(std::unique_ptr<Impl> impl) noexcept;
};
} // namespace ear::config
