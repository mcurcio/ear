# The graph editor

ear's control port (7777) serves a graph editor at `/`: a browser page that draws the running
graph and edits it through the same JSON-RPC calls a script uses
([control-port.md](control-port.md)). Its source is `web/` (React, React Flow, Vite, TypeScript,
Vitest); it shares no code with the C++, only the wire format and the fixtures in `test/protocol/`.

## What it shows and does

The page is a top bar, the canvas with an inspector on its right, and a full-width `ear.conf` drawer
along the bottom ([below](#the-shell)).

- **Nodes** are patchbay's 240 px node boxes ([below](#the-node-box)): a stripe down the left edge and a pill (a
  dot and the word) in the state's colour, the node's title (its name when it has none) with its name and type
  under it ([below](#titles-and-labels)), the line that says why the node is silent or
  what it waits for ([below](#a-nodes-health)), and beside the pill a warning mark while the node lost cycles in the
  last minute ([below](#counters)). Then one row per port, the inputs' with their handles on the left and then the
  outputs' with theirs on the right, each its label and id and a live level meter ([below](#meters)), then a row per type meter (a
  gain reduction's bar, a gate's lamp: [below](#type-meters)), and in the footer a badge per companion
  ([below](#companions)).
- **Routes** are wires coloured by status (`linked`, `pending`, `refused`) and drawn by their
  from port's level: louder is thicker and brighter. A linked wire carrying signal shows a slow
  flow, a refused one says `refused` at its midpoint, and hovering a wire names its two ends
  ([below](#wires)).
- **Editing:** a drag from an output to an input adds a route (any other drag, and one that would
  ask for a route the graph already holds, is refused before it reaches ear, and each port in the inspector has a "Connect to" choice that does the same from the keyboard); while a wire is drawn, every handle it can be dropped on grows in the ok colour and the
  rest turn grey ([below](#the-node-box)); the delete key removes the selected wire or node; the inspector
  adds nodes from a statement in knobly (its Graph subject, [below](#adding-a-node)), edits the
  selected node's own text in knobly (its Node subject, [below](#the-node-panels-text)), both as
  JSON settings from an ear without `node-text`, and offers Start, Stop, Restart, Disable and
  Enable in the inspector when ear has the `lifecycle` feature. The top bar gives the graph's rate
  and block size ("48 kHz · 256 frames", from `graphFrequency` in hertz) and realtime, or a "not
  realtime" badge, and a dropouts badge while the host cut cycles in the last minute; the inspector
  holds the graph's counters and the selected node's ([below](#counters)). A request on its way shows while it is
  (a dashed ghost wire, a ghost box where a quick add will land, a spinner on its button, `Saving…` and `Adding…`), and a refusal becomes a toast at the
  canvas's bottom right, or lands where it was asked ([below](#feedback)).
- **Keyboard and palette:** Cmd+K (Ctrl+K off macOS) opens a command palette for going to a node, adding, the
  lifecycle calls, removing, `ear.conf`'s actions, the view and the theme; `?` lists the shortcuts
  ([below](#the-palette-and-the-keyboard)).
- **Adding on the canvas:** a double-click on empty canvas, or an output's wire dropped there, opens a type list at
  the pointer, and the new node lands where it was asked for; a right-click (a long-press on a touch screen) opens the
  whole palette there ([below](#adding-on-the-canvas)).
- **Kept in the browser:** node places, the inspector's width, the drawer's height and open state, the minimap and
  the theme survive a reload ([below](#what-the-browser-keeps)).
- **The ear.conf drawer** holds the pane: `ear.conf` in patchbay's code editor, highlighted, with line numbers and a
  mark on each line a diagnostic names ([below](#highlighting)), its diagnostics listed under it (a click
  puts the caret there) and Save (`graphFile.set`, based on the version
  the draft started from). Banners say
  when the graph refused the file, a write failed, editor edits were dropped by a hand edit, or a
  setting applies only at restart (the graph rate or block size, as `pendingRestart` names them).
- **The theme** is light, dark or the system's (the default), switched by the button in the top
  bar, which cycles system, light and dark ([below](#tokens-and-themes)).

## Its rules

- **ear is the one source of truth.** The editor draws only what ear announced: a node or wire
  appears on its notification, never on the request that asked for it, and an event naming a node
  or route it does not know changes nothing. It never parses knobly; ear judges every text. Its
  highlighting only colours the text ([below](#highlighting)). A request on its way is drawn as a request (a ghost
  wire, a spinner), never as what it asks for, and is gone on its reply ([below](#requests-in-flight)).
- **Every enum is open.** A value or member this editor does not know is drawn by its word,
  neutrally, or ignored, never a failure ([control-port.md](control-port.md#protocol-and-features)).
  A newer protocol than the editor knows shows a chip in the top bar ([below](#the-top-bar)).
- **A person edits knobly; JSON is the machine API.** What a person types about a node is its
  statement as `ear.conf` has it, in the add-node form, the node panel's box or the drawer's pane;
  JSON settings are for scripts (`node.add`, `node.update`), and the inspector shows them only to an ear
  without the `node-text` feature.
- **A draft is never overwritten.** A new `ear.conf` arriving while the drawer's pane has unsaved
  changes makes the pane stale ("ear.conf changed; reload") until the person reloads; ear refuses a Save
  over a file that changed meanwhile (`file-changed`). The node panel's box does the same for its
  node's text.
- **Node positions live in the browser.** Unplaced nodes are laid out with dagre (sources left,
  sinks right, following the routes). A place the person dragged a node to, and where a quick add
  put it, is kept in the browser's `localStorage` per ear and never sent to ear
  ([below](#what-the-browser-keeps)). Tidy lays every node out again, in the browser only.
- **Shortcuts never take a text field's keys.** Inside an input, textarea or select, or a live
  control, every single key is the text's or the control's ([below](#shortcuts)).
- **The counters are kept as sent.** With the `counters` feature the graph store keeps the
  graph's counters and each node's whole, from the snapshot and `node.added`, and replaces those a
  `counters.changed` names ([control-port.md](control-port.md#counters)); an unknown counter is
  kept with them. How they are drawn: [below](#counters).
- **Companion lists are kept as sent.** With the `companions` feature the graph store keeps
  each node's `companions` as sent, from the snapshot and `node.added`, and a
  `node.companionsChanged` replaces the named node's whole list
  ([control-port.md](control-port.md#companions)); an unknown kind or member is kept as sent.
  How they are drawn: [below](#companions).
- **Levels stay outside React state.** Each `levels` notification replaces a store with
  listeners per port, so at 30 messages a second only the meters and wires whose port changed
  re-render. A meter (patchbay's `Meter`) reads the store itself and paints through refs, and keeps
  its peak hold outside React, so neither is React state ([below](#meters)). A closed connection makes every
  meter read silent and forgets every hold until new levels arrive.
- **A lost socket reconnects** after a growing wait (1 s doubling to 30 s), failing the calls in
  flight (the requests in flight are forgotten with it; the toasts are kept), and the new socket subscribes again (graph, graph file, levels), so the editor starts
  over from a fresh snapshot.

## What patchbay draws

The editor draws with `@mcurcio/patchbay` (npm), a component library extracted from this editor: its tokens and
themes, primitives, composites, shell, graph layer and UI hooks. *Why:* the maintainer's principle (2026-11-26): "build
the correct model on patchbay primitives. Ear and rasl UIs are not precious to me. They should be reworked when
patchbay has a matching concept." Where the editor differed from patchbay in look or behaviour, it took patchbay's
model; nothing of ear's look was kept for its own sake.

| patchbay's (drawn from props) | ear's |
|---|---|
| Colours, radii, shadows, durations, faces and type sizes ([below](#tokens-and-themes)) | The words: `shell.ts`, `drawer.ts`, `pane.ts`, `notices.ts`'s refusal wording, `health.ts`'s, `meters.ts`'s tooltip |
| The shell's layout, sheets, splitters and bounds; buttons and button groups, pills, badges, facts, section titles, entity links, relative times, fields, switches, number steppers, faders and knobs, disclosures, tables, banners, status words, the event log and the condition list, the palette, the shortcut sheet, the toasts, the code editor and its diagnostics' list | The rules: `health.ts`, `companions.ts`, `counters.ts`, `marks.ts`, `selection.ts`, `requests.ts`, `wires.ts` (as the adapter onto Wire's props), `connect.ts`'s `connectRule`, `activity.ts`, `logs.ts`, `form.ts`, `soundCards.ts`, `actions.ts`, `live.ts`, `taper.ts`, `gesture.ts` |
| The node box with its callout, readings and controls rows, port rows, wires, ghost wires, connect hints and the connect status line, meters, reduction meters and lamps, the canvas tools, the empty canvas's hint, `useAddAt`, `useFollowFit` | The protocol, the session and its stores: `protocol.ts`, `rpc.ts`, `editor.ts`, `graph.ts`, `graphFile.ts`, `levels.ts`, `logs.ts`'s `LogStore`, `types.ts` |
| Kept values and the theme (`usePersistentState`, `useTheme`), key labels and matching (`useShortcuts`), palette ranking, the toast queue's mechanics, knobly highlighting | Storage keys and checks (`prefs.ts`), the command catalogue (`palette.ts`), the key bindings (`keys.ts`), first placement (`layout.ts`, dagre), the subject the inspector shows, Escape's order among ear's own surfaces |

- **ear's own `<ReactFlow>`.** There is no canvas wrapper: `Canvas.tsx` renders React Flow's `<ReactFlow>` and adds
  patchbay's pieces beside it ([The canvas](#the-canvas)), so every React Flow prop stays ear's (maintainer, 2026-11-25).
- **Words.** Every patchbay component takes the words it supplies itself (visible text and accessible names)
  through one `labels` prop, a partial object with English defaults (maintainer, 2026-11-26), with no app-wide provider.
  ear sets these: the palette's placeholder, the meters' tooltip (`labels.title`), AppShell's drawer words
  (`ear.conf`, "Show ear.conf", "Hide ear.conf", "Resize ear.conf"), the faders' and knobs' silent min (`-inf`,
  [below](#faders-and-knobs)), the names of the node panel's diagnostics and activity lists ("diagnostics",
  "activity"), and the Graph subject's diagnostics and log words ([below](#ears-log-and-diagnostics)); every other word
  is patchbay's default.
- **The pin.** `web/package.json` pins `@mcurcio/patchbay` exactly, and every bump is its own `build(deps)` change
  (a patch release of ear). Its links here name the release pinned.
- **What ear still draws itself,** each because patchbay has no matching concept: the JSON settings textareas for an
  ear without `node-text`, the settings form's and an action's argument form's layout from the type schema (each row
  patchbay's `Field` around its `Select`, `TextInput`, `Checkbox`, `Switch` or range control; the maintainer deferred a
  schema form of patchbay's), the card pick's row (patchbay's `Select` or `TextInput` beside its `Button`,
  [below](#the-card-pick)), a lifecycle or action refusal's line under its bar, the inspector's several-selected list,
  the companions' list in the node panel and the wordmark. `editor.css` gives these plain controls ear's base rules,
  which pass by every `pb-` element. *Why these went:* patchbay 0.15.0 drew what ear drew before it: the counters'
  tables (its `KeyValue` with an aside), the lifecycle bar's segmented row (its `ButtonGroup`), the route panel's
  `node:port` buttons (its `EntityLink`), the families' tables and strips (its `DataTable` and `Disclosure`), the node
  panel's diagnostics and activity lists (its `ConditionList` and `EventLog`), the minimap's state colours
  (`CanvasTools`' `nodeTone`), the headings (its `SectionTitle`), and the faders, knobs and steppers
  ([below](#live-numbers-faders-and-knobs)); the maintainer's principle takes patchbay's model where it has the concept.
- **Tests.** Component behaviour is tested in patchbay (jsdom and Storybook); ear keeps logic tests, plus the tests
  that hold `editor.css` and `index.html` to patchbay's exports ([Developing it](#developing-it)).

## The shell

The layout is patchbay's `AppShell`
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#appshell)): the top bar, the canvas,
the inspector at its right and the drawer along the bottom, the narrow and phone layouts, the splitters and the
sizes' bounds, filling the screen. `App.tsx` fills its slots with ear's: the top bar's slots from `TopBar.tsx`'s
`topBar`, `Canvas` (with patchbay's `CanvasTools`) as its child, `Inspector.tsx`'s `InspectorTitle` as the
inspector's title and `Inspector` as its content, and the
drawer's header and pane from `Drawer.tsx`'s `drawerSlots`, with the canvas's state in `useCanvas` and the drawer's in
`useDrawer`, so the top bar and the drawer's header read one status. AppShell keeps no data: the inspector's width,
the drawer's height and whether each is open are ear's, kept per ear ([What the browser keeps](#what-the-browser-keeps)).
*Why patchbay's:* the maintainer's principle is to take patchbay's model where it has the concept (2026-11-26).

### The top bar

AppShell's bar, 44 px across the top, holding what is about the whole graph and never about a selection, from left
to right in its four slots:

- the brand: the wordmark (dropped below 600 px);
- the status: the connection pill, `live` (ok), `connecting…` (warn) or `lost: retrying in 4 s` (err), a word beside its dot,
  the seconds counted down to the client's next socket, as `rpc.ts` tells the editor (`onRetry`), in a status
  region so a change is read out;
- the start, taking the free width and cut short at its end: the engine chip, a muted badge: the rate and block size, then `realtime` or the "not realtime" badge, filled in
  the error tone so it stands out, its tooltip the scheduling;
- the dropouts badge, in the warn tone ([Counters](#counters));
- a `protocol N` badge in the warn tone while ear speaks a newer protocol than this editor's, its tooltip saying
  some of it is not shown;
- the end: the palette button, its key (`⌘K` or `Ctrl+K`) as its text
  ([below](#the-palette)), the theme switch and the `ear.conf` toggle, patchbay's `PanelBottomGlyph` before its word and
  the drawer's status words as a badge in the first word's tone;
- below 760 px, an Inspector button ([below](#narrow-windows)).

`shell.ts` holds the words and their tones (`shell.test.ts`). The palette, `ear.conf` and Inspector buttons are
patchbay's `Button`, as tall as the theme switch beside them. The pill is patchbay's `Pill` and the chips its
`Badge` ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#state)), which colour the word
and the dot, or the text and the edge, in the tone. Every icon the editor draws is patchbay's: from its icon set
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/icons.md)), hidden from screen readers (the palette
button's search icon and the toggle's drawer icon), or its `WarnMark` ([below](#recent-marks)); ear draws no glyph of
its own. *Why:* the maintainer's principle, patchbay's model where it has the concept (2026-11-26).

### The canvas

It fills the rest, a quiet dot grid in the theme's colours. `components/Canvas.tsx` renders React Flow's own
`<ReactFlow>`, so every React Flow prop stays ear's to pass, and adds patchbay's canvas pieces beside it, each
handing its handlers to `<ReactFlow>` through `mergeFlowProps`
([patchbay's](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#canvastools)). *Why:* the maintainer chose no
canvas wrapper, patchbay's sugar beside the app's own `<ReactFlow>` (2026-11-25), and patchbay's model where it
has the concept (2026-11-26).

- **The tools.** patchbay's `CanvasTools`, bottom left in React Flow's `Panel`: zoom in, zoom out, fit the view, tidy
  the layout and the minimap, in patchbay's words and glyphs. The group is one Tab stop, the arrow keys, Home and End
  move between its tools, and the minimap tool is pressed while the minimap shows; 28 px tools, 40 px on touch. Zoom
  and the fit move over `--pb-motion-slow` (180 ms, at once under reduced motion). Fit, tidy and the minimap are also
  `F`, `L` and `M` ([below](#shortcuts)), which the tools' tooltips and `aria-keyshortcuts` carry, and the palette's
  `Fit view`, `Tidy layout` and `Show minimap`.
- **Tidy** lays every node out again with dagre, as on first placement, and they slide there over
  `--pb-motion-slow`; moves are the browser's, so nothing is sent (`layout.ts`'s `relayout`), and the new places are
  kept ([below](#what-the-browser-keeps)).
- **The minimap** is React Flow's `MiniMap` as `CanvasTools` draws it, off by default, framed by patchbay, its boxes
  filled in their state's tone (`CanvasTools`' `nodeTone`, `health.ts`'s `stateTone`, as the box's stripe); `editor.css` lifts it from patchbay's bottom right to the top right, as the toasts are at the
  bottom right ([below](#toasts)).
- **The view follows the graph** (patchbay's `useFollowFit` in `App.tsx`): it fits once the boxes are measured, and
  again whenever the nodes on the canvas (its key, their names) or the canvas's size change (a node added, the drawer
  opened), until the person moves the view by any input: a pan, a wheel or a pinch on the canvas (a press that moves
  nothing, as a click to deselect, keeps it following), a zoom tool, a drag or a wheel on the minimap (`CanvasTools`'
  `onViewMove`), or a jump to a node (a palette `Go to` or a toast's Show); all but the first reach the hook's `stop()`. Fit (the tool, `F`, the palette) fits and follows again. Every fit leaves a tenth of the canvas on three
  sides and 76 px at the bottom, so the tools, at their touch size, never cover a box. *Why:* a single fit at React
  Flow's first measurement fitted boxes not yet laid out and clipped the graph, and a view that follows the graph is
  what a person expects until they move it themselves; any view move the person asks for stops it, and only Fit
  follows again (maintainer, 2026-11-27).
- **Quick add.** A double-click on empty canvas opens quick add instead of zooming, as does an output's wire dropped
  there ([below](#adding-on-the-canvas)).
- **The connect status line.** patchbay's `ConnectStatus`
  ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#connectstatus)), bottom centre: while a
  wire is drawn it says why the port under the pointer refuses it, and after a drop the rule refused, why (or "Not
  connected" with no reason), until the next drag; its words come from the same `useConnectHints` as the hints and the drop check, in one
  polite status region. ear's rule (`connect.ts`'s `connectRule`) refuses a drop on the drag's own side, which is no
  candidate and so never spoken of, and a route the graph already holds, with the words "Already connected": over a
  port already routed to the drag's origin the line says "Already connected", and after a drop there "Already connected"
  again (patchbay 0.12.1 dropped its "Not connected: " prefix, maintainer, 2026-11-28). Everything else is ear's to refuse after the drop: a refusal of ear's own (`route.add` refused)
  is the ghost wire's and a toast's ([Feedback](#feedback)). *Why:* the maintainer's rule that no fact is only in a tooltip
  (2026-11-27): the status line is where a port's refusal is in words; and the maintainer chose the one refusal the editor
  can judge alone, a route that already exists, as the drag's (2026-11-28).
- **The empty canvas.** While ear's graph holds no node, patchbay's `EmptyCanvasHint`
  ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#emptycanvashint)) sits top centre: "This
  graph has no nodes yet.", then patchbay's words for the add gestures ("Double-click to add a node, or press A", or
  "Double-tap" on a touch screen). It takes no pointer, so a double-click on it still adds, and it is not a live
  region; it goes with the first node. Nothing shows before ear's first snapshot.

Toasts sit at its bottom right ([below](#toasts)), and a route request on its way is a ghost wire
([below](#requests-in-flight)).

### The inspector

AppShell's inspector, on the right, 320 px at first (`sizes.ts`), resized between 280 and 560 px by the splitter on
its left edge (dragged, or focused and moved by the arrow keys, Home and End; its keys, drag and 36 px touch hit area
are patchbay's). On a wide window it is always open. AppShell draws its one header row from the subject's title
(`InspectorTitle`: "Graph", the node's title with the line its box has under it, "Route", or the count,
`selection.ts`'s `subjectTitle`; [titles and labels](#titles-and-labels)),
as patchbay's `Panel`, which pads and scrolls the body, inside the shell's region named "Inspector"; the body is
`Inspector.tsx`'s `Inspector`. *Why:* one header row in the docked panel and the narrow sheet alike, the subject's
title beside the sheet's close button rather than a row of its own under it (maintainer, 2026-11-26). It shows one
subject, chosen by the selection (`selection.ts`, `selection.test.ts`):

- nothing selected: **Graph**: the engine facts in full (patchbay's `KeyValue`, a wrong or newer fact in the err
  or warn tone), the graph's counters, ear's diagnostics, the add-node form and ear's log
  ([below](#ears-log-and-diagnostics)), each its own area (`InspectorArea.tsx`: a region named by its title,
  patchbay's `SectionTitle`, set apart from the next by a rule and space). *Why:* the owner, on the add-node form
  running into the diagnostics and the log around it: the inspector's widgets want structured areas of their own;
- one node: **Node**: with the `naming` feature its **Title** field first ([titles and labels](#titles-and-labels)),
  its state pill as the box draws it, its line, the
  how long it has been in its phase (patchbay's `RelativeTime` of its `since`: "for 3 minutes", the time itself its
  tooltip), with feature `recovery` its newest failure once it is past it ("last failed: `start-failed` cannot open
  nope/u.wav, 3 minutes ago", from `lastFailure`; while failed or recovering, its line says it), the lifecycle bar (patchbay's `ButtonGroup`: the buttons joined in one row, one Tab stop with the arrow
  keys between them; a refusal shown under it as well as in a toast), its type's
  actions ([below](#actions)), its settings form ([below](#the-settings-form)) or, by the Form/Text
  choice, its knobly box (or JSON settings), its status, its ports with a "Connect to" choice each (and with `naming`
  a **Label** field each) ([below](#connecting-from-the-keyboard)), its counters, its companions, its diagnostics and activity
  ([below](#status-events-and-diagnostics)) and Delete;
- one route: **Route**: from and to as `node:port` (a title or label in their place, the ids after them:
  [titles and labels](#titles-and-labels)), each patchbay's `EntityLink` that selects that node, its status in
  words, its level meter (a `KeyValue` too) and Remove;
- several: a count ("3 nodes, 2 routes"), the nodes (a titled one by its title with its name after it) and the
  routes as `node:port`, and Delete for them all.

A name or route the graph does not hold is ignored, so the inspector shows only what ear announced.
Delete asks `node.remove` for each node and `route.remove` only for routes between kept nodes, as
the delete key does. The add-node form lives only in the Graph subject, so selecting something
drops a half-typed statement; a new template is written when it shows again. The live controls
(faders, switches, selects and live numbers) are in the Node subject's settings form
([below](#live-numbers-faders-and-knobs)). The Node subject's status list, diagnostics and activity follow its
settings ([status, events and diagnostics](#status-events-and-diagnostics)).

#### Connecting from the keyboard

The Node subject lists the node's ports under "Ports", its inputs then its outputs, each a patchbay `Select` named
"Connect input `<port>` to" or "Connect output `<port>` to" (`components/PortConnect.tsx`; a labelled port as
"`<label> (<port>)`"), after its Label field with the `naming` feature ([titles and labels](#titles-and-labels)). Its
choices are the ports a wire from that port could be dropped on, as `node:port` in the graph's order (a title or label
in their place with the ids after them, `names.ts`'s `portRefText`): `connect.ts`'s `portTargets`
asks patchbay's `connectTargets`
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#connecttargets)) with the canvas's own
rule, `connectRule`, so the list never offers what a drag would refuse: it is the rule's accepted list alone, and the
rule refuses the routes the graph already holds from or to that port, so the list and the drag cannot disagree
(`connect.test.ts`). Choosing one sends `route.add`, as a drop does: its
ghost wire shows on the canvas while the request is on its way, the route appears on `route.added`, a refusal is a
toast, and the choice goes back to "Connect to…". A port with nothing to join says "Nothing to connect to" and is
disabled. Moving a node from the keyboard is React Flow's own (Enter selects the focused node, the arrow keys move it),
and the place is kept as a drag's is. *Why:* the maintainer chose a "Connect to" choice per port in the inspector, listing
the ports the app's rule accepts, as the keyboard's way to connect, over the palette (2026-11-27).

### The drawer

AppShell's drawer, full width along the bottom, holding the pane whole. Its header (AppShell's, 44 px) stays when
the drawer is closed: `ear.conf`, then in words what the file needs, most urgent first: `refused`, `write failed`,
`stale: reload`, `unsaved`, `n errors` or `applies at restart` (`drawer.ts`, `drawer.test.ts`),
with Save beside them, which says `Saving…` while its request is on its way. The words are patchbay's
`StatusWords` ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#news-and-state)): each in its
tone (`applies at restart` in the neutral one), a dot between two, the row one polite live region, kept to one line
and cut short before Save. The pane's banners above the text (the file changed under the draft, with Reload; ear
refused the file; a write failed; editor edits were dropped, with a close button; a setting applies at restart) are
patchbay's `Banner`, as are the node box's stale banner and the add form's: a stripe and a soft surface in the tone,
its words read through the hidden live regions inside it, an error's at once (an alert) and the others' when the
reader is free (a status), so a banner shown with its words is read as well as one whose words change. The shell's chevron button at the header's end ("Show ear.conf" or "Hide ear.conf"), and the top bar's `ear.conf`
toggle, open and close it. It opens by
itself only when ear refuses the file or a write fails, each newly (the same refusal sent again
does not reopen it), or when a Save is refused; never on a hand edit. *Why a drawer:* the maintainer
chose a full-width bottom drawer over a third column, so lines need not scroll sideways and the
canvas keeps its width for a left-to-right graph. It is resized by the shell's splitter on its top edge, its height (320 px at first,
`sizes.ts`) the whole drawer's, header included, drawn between 120 px and 70 % of the window as the window is: a
height kept from a taller window comes back there. The text fills the body ([below](#highlighting)). Closing it hides the body but AppShell keeps it mounted, with the draft, the
caret and the scroll. The inspector and the drawer never move each other's content.

### Narrow windows

Below 760 px AppShell draws the inspector as patchbay's `Sheet` over the canvas's right edge (its inline end), with one
header row: the subject's title, which names the sheet, beside its close button ([The inspector](#the-inspector)), at
the width kept for the docked inspector (within 280 to 560 px and 48 px short of the canvas) and not resized. `App.tsx` holds whether it is open: it opens
when something is selected or from the top bar's Inspector button, and closes on its close button, Escape (before the
selection: [Shortcuts](#shortcuts)) or a click on the canvas; it is not
modal, so the canvas stays live, and closing it with the focus inside gives the focus back. Escape with the focus
inside the sheet is the sheet's own and closes it, even from a text field (patchbay's model). 760 rather than a
laptop-sized width keeps it docked on a foldable phone unfolded (about 890 px wide) and on a tablet in portrait, where
the canvas is still 480 px wide. The drawer keeps its place. Below 600 px (a phone in portrait) the sheet rises from
the bottom instead, the full width and at most 62 % of the workspace, scrolling inside, so the graph stays in sight
above it; and the top bar drops the wordmark and the engine chip (the Graph subject holds the same facts),
patchbay's theme switch shows only its icon (its label still names the choice) and the `ear.conf` toggle drops its glyph,
so its buttons fit beside the connection pill. AppShell picks docked, right or bottom from patchbay's
`useMediaBreakpoint` (wide, narrow below 760 px, phone below 600 px:
[its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#usemediabreakpoint)), which `App.tsx`
reads too for the Inspector button and the wordmark, and `editor.css` hides the engine chip and the toggle's glyph
and grows the targets by the same queries (patchbay's `mediaQueries`); `sizes.test.ts` holds `editor.css`'s queries
to them and `sizes.ts`'s first sizes to AppShell's bounds. Crossing 760 px moves the inspector between the region and
the sheet, which draws its content afresh: a half-typed add-node statement is dropped, as when the selection
changes.

### Phones and touch

The editor is built to work on a phone, in particular a foldable one whose two screens are about 466 × 678 px
folded (portrait: the bottom sheet above) and 890 × 626 px unfolded (landscape: the inspector docked). Folding or
unfolding is a resize, so the layout follows it and the view fits itself again unless the person moved it
([The canvas](#the-canvas)). For a finger (`(hover: none) and (pointer: coarse)` in `editor.css`):

- **No zoom on focus.** Every text field, the code boxes included, is 16 px, as iOS Safari zooms the page when a
  smaller field takes the focus. The code size is one patchbay token, `--pb-code-size` (16 px under a coarse pointer), shared by patchbay's code
  editor's textarea, its highlighted copy and its gutter, so their glyphs still line up ([Highlighting](#highlighting)).
- **Targets a finger finds.** The top bar's buttons are at least 36 px tall (patchbay's Button and ThemeSwitch under a coarse pointer), the canvas tools
  40 px, and the lifecycle bar's patchbay's 36 px. A port handle's hit area grows under a coarse pointer (patchbay's PortRow,
  [above](#the-node-box)), so a wire starts from a fingertip; React Flow's pan and pinch zoom work as they do.
- **No keyboard.** The palette button shows a search icon (patchbay's `SearchGlyph`) instead of its key. The palette, the inspector's buttons
  and the drawer's Save do everything a shortcut does.
- **The whole screen.** The page asks for `viewport-fit=cover`; AppShell fills `100dvh`, so Safari's toolbar never
  covers the drawer, and pads its top bar, sides and drawer by the safe-area insets, so a notch, the rounded corners
  and the home indicator never cover a control.

A box's knob and a form's fader claim only their own drag's axis (patchbay's `touchScroll`), so a swipe across a
fader scrolls the drawer, and a touch the browser takes back cancels the gesture ([faders and knobs](#faders-and-knobs)); the hand check on an iPad and an Android phone is owed
([testing.md](testing.md#what-ci-does-not-prove)). The steppers beside a live number are patchbay's, 36 px for a
finger.

Hover tooltips (a meter's dBFS, a badge's drop count) do not exist on a touch screen; the inspector shows the
selected node's or route's facts in words instead. Checked in Chromium's touch emulation at both sizes, not yet on
the device ([Developing it](#developing-it)).

The sizes, the drawer's open state and the minimap are kept per ear ([What the browser keeps](#what-the-browser-keeps)).

## Feedback

The editor still draws only what ear announced ([above](#its-rules)); what this adds is that a request is visible
while on its way, and its refusal lands where it was asked. Every request the editor makes goes through the
session's `ask` (`web/src/editor.ts`), which keeps it in flight and makes a toast of any refusal its caller does not
show in place.

### Requests in flight

`web/src/requests.ts` (`requests.test.ts`) keeps each request this editor sent and ear has not answered yet, with
what asked for it: a route's two ends, a node's name and the button, or the drawer or form. A reply clears it, and so
does a closed connection, at once.

- **The ghost wire.** While a route request is on its way, a ghost wire joins the two handles: patchbay's
  `GhostWire` ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#ghostwire),
  `components/GhostEdge.tsx`), a thin dashed `--pb-quiet` line, dimmed, with no status colour, no meter and no
  tooltip, which takes no pointer and cannot be selected, focused or deleted (Delete never sends `route.remove` for
  it). It is hidden once `route.added` draws the route, and goes on the reply. A refused one is GhostWire's
  `refused` tone, `--pb-err` at full opacity, for 1 s (`requests.ts`, timed on the monotonic clock) before it goes. *Why:* the maintainer chose a ghost while a route request is in flight, drawn as a request and
  never as a route.
- **The ghost node.** While a node add (`node.add` or `node.addText`) is on its way and quick add holds a place for
  it ([Adding on the canvas](#adding-on-the-canvas)), patchbay's `GhostNode`
  ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#ghostnode)) stands there: a dashed
  `--pb-quiet` outline, faint, titled by the name the place is held for (the template's name), else the name
  `node.add` asks for, else "New node", with "Adding…" under it (`requests.ts`'s `ghostNode`). It takes no pointer and
  cannot be selected, focused, deleted, dragged or connected, and is hidden from screen readers, as the busy Add button
  says the add is on its way. It goes on the reply, refused or not; a refusal's reason stays in the form or a toast.
  An add with no place (the `A` key, the palette's `Add`) draws none, as dagre places that node only once ear
  announces it. While it shows, the empty canvas's hint does not. *Why:* patchbay's model for an add on its way in the
  apply-at-once model (maintainer, 2026-11-27: "pending" is a request sent and not yet answered).
- **Buttons.** Every button that sends a request is patchbay's `Button` with `busy` while its own request is on its
  way: a spinner, `aria-busy`, and presses ignored, but it stays focusable, so the focus is never lost mid-request
  ([patchbay's](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#actions)). Save in the drawer and
  in the node box show `Saving…` beside the spinner, and Add in the form `Adding…` (their `busyLabel`, announced
  politely); a lifecycle button keeps its word under the spinner, so the joined row's widths hold. A button is
  disabled only while idle: a lifecycle button as `health.ts` says, Save and Add while there is nothing to send.
  Delete and Remove are `tone="danger"`. *Why:* the maintainer chose patchbay's model, focusable while busy
  (2026-11-26), over ear's old disabled button that dropped the focus. The spinner stops turning under reduced motion
  and keeps its open ring.

### Toasts

`web/src/notices.ts` (`notices.test.ts`) is the session's store over patchbay's toast queue, so a refusal made
outside React (the session's `ask`, a `node.state`) is a toast, and `components/Toasts.tsx` draws it with patchbay's
`Toaster`, inline in a React Flow panel at the canvas's bottom right so Show can move the view
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#news-and-state); the queue:
[`useToasts`](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#usetoasts)). *Why patchbay's:* the
owner chose patchbay's toast model (2026-11-26); ear keeps the words, the key and Show.

- **What a toast says.** A refusal says what was asked and why, with the code in monospace
  (`route noise:noise.mono → rec:FX refused: unknown-port rec:FX`). A call the closed connection left unanswered says
  `had no answer: not-connected`, one toast for all of them. JSON settings that do not parse say `not sent:
  invalid-json` with the parse's words, a code of the editor's own that ear never sends. A refusal is an `err` toast,
  an unanswered call or a fallback a `warn` one.
- **The queue's rules, patchbay's defaults.** A toast lasts 8 s on the monotonic clock, and none expires while the
  toasts are hovered or focused; at most four show, older ones folded into "and n more". ear keys a toast by its code
  and its subject, so the same code for the same subject within 5 s counts up ("×3") instead of stacking.
- **The Toaster's.** Its Dismiss button (patchbay's close glyph, named "Dismiss"), or Escape on a focused toast,
  closes one, and the focus moves to its neighbour. Each is
  read once from a live region beside the stack (a refusal at once, anything else when the reader is free), not again
  when it is drawn again.
- **One action.** patchbay's toast has one action button, which dismisses the toast once it ran.
- **Set again.** A gesture's notice that ear let go of a value the person held has a button that
  sets it again by `node.set` ("Set -3.5 dB again", [below](#gestures-in-the-editor)). It takes the action, as the
  notice is about the node whose control the person held, and also does what Show would (selects that node and pans
  to it), so the toast still takes the person to the node.
- **Show.** Any other toast for a node or route ear holds has Show, which selects it and pans to it, then dismisses
  the toast.
- **Kept.** A closed connection clears none, so a reconnect drops nothing the person has not seen.

A node gone whose sinks dropped frames over its whole life (`node.gone`'s `droppedFrames`,
[control-port.md](control-port.md#notifications)) raises one warning toast that names the count ("rec is gone:
dropped-frames 4096 frames dropped over its life", `notices.ts`'s `noticeOfGone`), as nothing else says it once the
node is gone; the deprecated `node.stopped` before it says the same and raises none, and a node that dropped nothing
raises none.

A node that enters `recovering` (feature `recovery`) raises an info toast about it, read when the reader is free
(`desk failed, retrying in 4 s (attempt 3): engine-refused card lost`), only as it enters that phase (`editor.ts`
passes the phase it had before the `node.state`), never for another `node.state` while it stays there. Its key is its
node, so a node that fails again within 5 s counts that toast up rather than raising another: at most one per node per
5 s.

A change in place that could not finish raises a warning toast of its own, about its node, from the `node.state` that
begins its fallback (`fpp could not apply port in place, so it restarted: fell-back deadline 10s passed`): the node
restarts with the new settings, which `ear.conf` holds, so the panel keeps the new value. A node's `warn` and `error`
events feed this queue too ([status, events and diagnostics](#status-events-and-diagnostics)).

### Where a refusal lands

`file-changed` and `invalid-text` stay in the drawer, the node box and the add form as built, with no toast. Every
refusal of the add-node form is placed in it, under the field it names or with its text
([adding a node](#adding-a-node)), with no toast. A
refused route shows on its ghost and in a toast. A lifecycle refusal shows under the inspector's lifecycle bar and in
a toast. Everything else is a toast. A refused Save still opens the drawer.

## The palette and the keyboard

### The palette

`web/src/palette.ts` (`palette.test.ts`) builds the palette's commands from the graph, the selection, the features
and the shell's state, so a command ear cannot take is never offered, and hands them to patchbay's `CommandPalette`
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#commands-and-keys)), which draws, ranks
and places them; `components/useCommands.ts` turns each into its request or its change of view. Cmd+K (Ctrl+K off
macOS) or the top bar's button opens it, centred near the top of the window. Its commands:

| Command | Does |
|---|---|
| `Go to <node>` | selects it and pans to it, as a toast's Show does |
| `Add <type>` | opens the inspector's add-node form with that type chosen and focused ([below](#adding-a-node)): its name on the form's side, the template's first line on the text's |
| `Start`, `Stop`, `Restart`, `Disable`, `Enable <node>` | the lifecycle call, only with the `lifecycle` feature and only as `health.ts` allows ([below](#a-nodes-health)), its why as the hint; a refusal is a toast and the inspector's spinner shows it on its way |
| `Remove <node>`, `Remove route <from> → <to>` | as the Delete key, for any route whatever its status |
| `Open ear.conf` or `Close ear.conf`, `Save ear.conf`, `Reload ear.conf` | the drawer's actions: Save only while the draft can be saved, Reload only while it is stale; none from an ear that sent no graph file |
| `Fit view`, `Tidy layout`, `Show minimap` or `Hide minimap` | as their tools ([above](#the-canvas)) |
| `Theme: system`, `Theme: light`, `Theme: dark` | the two choices that are not the current one |
| `Keyboard shortcuts` | the shortcut sheet ([below](#shortcuts)) |

With nothing typed, the selection's commands come first (each selected node's lifecycle calls and Remove, then each
selected route's Remove), then Go to, Add, `ear.conf`'s, the view's, and every other node's and route's, each under
its group's heading. An option shows its hint (a lifecycle command's why) as a quieter second line and, where it has
one, its key. A titled node is named by its title with its name after it, so typing either finds it
([titles and labels](#titles-and-labels)). Its one word of ear's own is the field's placeholder, "Type a command or a node's name" (for
quick add, "Add a node of type…"), given through the palette's `labels`; every other word is patchbay's default.

- **patchbay's palette.** Matching, ranking, the marked letters, the keys (the arrows, Page Up and Page Down, Home and
  End, Enter; Escape, Tab, a press outside or the focus leaving close it) and where it sits are `CommandPalette`'s:
  a query's letters in order in a label, word starts and runs scoring most, each group's matches best first and the
  groups by their best; the focus stays in its field and goes back where it was when it closes. *Why:* the maintainer chose
  patchbay's model for the palette (2026-11-26), Tab closing it as a combobox's list closes and each item having a
  hint line; its ranking and grouping replace ear's own, which listed at most 50 in one ranked list.
- **Nothing of its own.** Everything it does is a request ear judges, drawn when ear announces it
  ([above](#its-rules)), or a change of the browser's own view.

### Shortcuts

`web/src/keys.ts` (`keys.test.ts`) is the editor's table of bindings, in patchbay's key strings (`Mod+K`), and the
shortcut sheet's lines; patchbay's `useShortcuts` binds the table on the window and its `ShortcutSheet`, the dialog `?`
opens, lists the lines in three groups (Commands, View, Selection) with the keys drawn for the platform
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#useshortcuts)).

| Key | Does |
|---|---|
| `⌘K` (`Ctrl+K` off macOS) | opens or closes the palette |
| `⌘E` | shows or hides the `ear.conf` drawer |
| `⌘S` | saves the drawer's draft, only while it can be saved; the browser's Save page never opens |
| `F`, `L`, `M` | fit the view, tidy the layout, show or hide the minimap |
| `A` | the palette, with only its `Add` commands; the node is then laid out as any other |
| `?` | the shortcut sheet |
| Escape | closes the narrow inspector's sheet, else clears the selection; the palette and the shortcut sheet close on their own Escape |
| Delete, Backspace | React Flow's: removes the selection, asking ear ([above](#the-inspector)) |

Single keys and Escape act only when the focus is not in a text field (an input of a text kind, a textarea, a select,
contenteditable, or anything inside `.nokey`) and with no modifier but the Shift a character needs (`?`); a key must
match its modifiers exactly, so `⌘⇧K` is not `⌘K`. The three chords opt in to acting in a text field, since they type
nothing, so `⌘S` saves the drawer's draft while typing in it; it saves only that draft, even with the focus in the
node panel's box. While the palette is open only `⌘K` acts (closing it); while the shortcut sheet is open none do, as
its dialog holds the focus and Escape, its close button or a press on the scrim closes it. *Why that filter:* it is
patchbay's keyboard model (2026-11-26), and React Flow 12.12.0 skips input, select, textarea, contenteditable and
anything inside `.nokey` for Delete by the same rule (its `isInputDOMNode`, checked in the pinned package), so its
keys and the editor's coexist with the focus in the inspector's text. A fader's or knob's range input is
inside `.nokey` ([below](#faders-and-knobs)), so with one focused `F`, `L`, `M`, `A`, `?` and Escape are not
shortcuts and Delete and Backspace remove nothing; the input's own keys (arrows, Page Up and Down, Home, End, Enter,
Escape, Delete and Backspace's reset) are patchbay's, which marks each handled. A range input outside `.nokey` (none
today) is not a text field.

## Adding a node

The add-node form is its own area of the Graph subject ([above](#the-inspector)): the type list (patchbay's `Field`
and `Select`), then, by a Form/Text choice as the node panel has ([the settings form](#the-settings-form)), the new
node as a **form** made from its type's schema or as its **text** in knobly. `components/AddNodePanel.tsx` draws it;
the form's logic is `web/src/addNode.ts` and `form.ts` (`addNode.test.ts`, on `types.json`'s real schemas and
`errors.json`'s refusals), the text's `web/src/addText.ts` (`addText.test.ts` replays `node-text.json`'s refusals
through it). The form is offered once the editor holds the type's schema (feature `types`); without it only the text
is. Both sides stay drawn while the other shows, so switching drops neither draft. *Why a form first:* the owner, on
adding a `player` from its empty template and being refused `path: missing`: there was no way to know what the text
box wanted, and adding should be structured as the node panel's edit is.

- **A name per type.** The name starts as the type's word and the first number no node holds (`file1`, `white2`),
  and follows the chosen type, and the nodes as they change, until the person types one. The text's template is
  `node <type> <name> {\n}` with that name, and follows the same way while it is still the last template written:
  what the person typed is never written over.
- **The form** is the name (patchbay's `TextInput`) and one field per row of the type's schema, drawn as the settings
  form draws them ([below](#the-settings-form): a select, a text, a number, a checkbox, the card pick; families as
  lists, tables and strips), each row's unit, `required` and help beside it. Every field is a draft: a node not made
  yet has nothing live to send at once and nothing to restart, so there is no fader, no switch sent at once and no
  hint of how a change applies (`form.ts`'s `newNode`). A value outside the hints is its field's problem as it is
  typed. Choosing another type keeps the drafts its schema reads (`channels`) and drops the rest. Clear empties the
  form.
- **Add checks, then sends `node.add`.** Add first says under each required row left empty "required", and "1 setting
  needs a value" over the buttons, and sends nothing. Otherwise it sends `node.add` with the name, the type and the
  drafted values as the schema types them (an emptied optional field, or a flag left at its default, is left out, so
  ear reads its default). ear writes the node's statement into `ear.conf` as for any edit. Its refusal is placed, with
  no toast ([control-port.md](control-port.md#error-codes)): `invalid-settings` under the field its `data.key` names,
  in `data.detail`'s words; `invalid-name` and `duplicate-node` under the name, saying why ("another node has this
  name"); any other at the form's top with its code. A node added gives an empty form with a fresh name.
- **The text** (feature `node-text`; an ear without it gets the name and the settings as JSON instead) is the whole
  statement, `node <type> <name> { ... }`, in a code editor as the drawer's is, and Add sends `node.addText`
  ([control-port.md](control-port.md#a-nodes-own-text)): ear appends it where `node.add` would, reads it with the whole
  file (so `$ch` and `@use card_out MOTU;` work as by hand), and places its diagnostics in the form's text, listed
  under it as the pane's, a click putting the caret there. The list is drawn only once ear has placed a diagnostic:
  before ear has read the text, an empty list would say "No problems" of a text no one checked. Any other refusal
  (`invalid-settings`, `duplicate-node`) has no place in the text, so it is shown under it in ear's words ("refused:
  invalid-settings player1: path: missing") until the next edit, with no toast.
- **Add sends the newest version the editor holds.** `file-changed` then means ear.conf changed
  while the request was on its way; the text is kept and the form says to press Add again.

## Adding on the canvas

- **Quick add.** A double-click on empty canvas (in place of React Flow's zoom), or a wire from an output dropped on
  empty canvas where no handle took it, opens the palette's `Add` commands at the pointer, kept inside the window.
  Both are patchbay's `useAddAt`
  ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#useaddat)), which finds the place on the
  flow; `connect.ts`'s `quickAddKind` keeps ear's rule that a wire from an input opens nothing. Choosing a type opens the inspector's add-node form with its template, as `Add <type>` does; ear still
  judges the text, and the node still appears only on `node.added`.
- **Placement hints.** The pointer's place is kept for the name the add-node form starts from (each of its sides
  starts from the same one). When `node.added` brings that name, `Places` puts it there (`layout.ts`'s `quickPlace`: the
  box centred on a double-click with its header at the pointer, its left edge at a wire's drop) instead of asking
  dagre, even over a kept place. A node arriving under another name (the person renamed it) drops the hint, as does
  selecting something (which drops the form, [above](#the-inspector)), and that node is laid out as before. A
  typed draft is never overwritten by the template ([above](#adding-a-node)).
- **The palette at a point.** A right-click, or a long-press on a touch screen (500 ms without moving), on a node or
  on empty canvas opens the whole palette at that point instead of the browser's menu: patchbay's `useContextAt`
  ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#usecontextat)), which times the
  long-press, as iOS sends no contextmenu, and swallows the click its lift makes. On a node, that node is selected
  first, so its commands (its lifecycle calls, Remove) lead the list; on empty canvas the selection stays, and an
  `Add <type>` chosen there lands at the point, as quick add's does. A handle, a wire or a panel keeps the browser's
  menu. Its keyboard path is `⌘K`, whose commands act on the selection. *Why:* patchbay's model: there is no context
  menu of its own, the palette opens at the point ([U66](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/ux-rules.md#the-view-and-the-canvas)).
- **No route is asked.** A wire dropped on empty canvas places the node at the drop, and the person draws the wire.
  *Why:* the maintainer chose that a wire dropped there asks for no route: it would be a second request the person did
  not see, and a type's first input is not always the one they mean.

Tidy is `L` and the palette's `Tidy layout` ([The canvas](#the-canvas)).

## The node panel's text

`web/src/nodeText.ts` is the box's logic (`nodeText.test.ts` replays `test/protocol/node-text.json`
through it); `components/NodeTextBox.tsx` draws it. The node panel is the inspector's Node subject
([above](#the-inspector)). With the `node-text` feature
([control-port.md](control-port.md#a-nodes-own-text)) the inspector's Node subject holds its
statement as `ear.conf` has it, units, `@use` lines, `$variables` and the comments it owns included
(`# the take` above `node file rec { path "take1.wav"; }`), in a code editor as the drawer's is, with Save
and its diagnostics under it. *Why:* asked why the box was raw JSON when knobly is the canonical raw
language, the maintainer chose the node's own knobly statement, checked by ear's reader and replacing
only that statement. The rules:

- **Cut from the file the editor holds.** The text is the GraphFile's `text` between the node's
  `nodeTexts` places; nothing is fetched and the browser parses no knobly. It is highlighted as the
  pane is ([below](#highlighting)). Its `\r\n` become `\n`, as a textarea holds them, so an unchanged box on a
  CRLF file is not dirty; ear writes the file's own ending into what Save sends.
- **Save is `node.setText`** with the draft and the version it was cut from. ear answers once the
  graph runs it; the box then shows ear's text from the new GraphFile. `invalid-text`'s diagnostics
  are placed in the draft, listed under it like the pane's, and a click puts the caret there.
- **A draft lasts across changes elsewhere.** When a new GraphFile holds the node's text exactly as
  the draft started from (a route drawn, another node's edit, a hand edit elsewhere), the draft
  moves onto the new version untouched, so Save does not meet `file-changed` for a change that is
  not its node's. When the node's own text changed under a dirty draft, or ear answers
  `file-changed`, the box goes stale ("rec changed in ear.conf; reload") and keeps the draft until
  the person reloads.
- **Read-only when it cannot be replaced.** A node written in a snippet (`shared`) shows that
  statement read-only, on the code editor's read-only surface, its label saying "(read-only)", with where it is and that the pane
  edits it; while `ear.conf` has errors there are no `nodeTexts` and the box says to fix them in
  the pane. Neither offers Save. The text keeps its full contrast: it is never dimmed.

## The settings form

With the `types` and `node.set` features the inspector's Node subject draws the node's settings
as a form made from its type's schema (`types.get`, [control-port.md](control-port.md#type-schemas)):
`web/src/form.ts` is its logic (`form.test.ts`, against a fake client and the fixtures),
`components/SettingsForm.tsx` draws it, each row patchbay's `Field` (its label, its hint and its error) around
patchbay's `Select`, `TextInput` (in the code face) or `Checkbox`, and nothing in `web/` names a node type. A Form/Text
choice above it (patchbay's `RadioGroup`, inline, its legend "Settings as" for screen readers only) shows the node's
knobly box instead ([above](#the-node-panels-text); JSON for an ear
without `node-text`), for what the form cannot say. *Why:* the maintainer chose knobly as the person's raw
text over JSON, so the toggle's other side is the node's own statement.

- **Schemas once per hash.** `web/src/types.ts` (`types.test.ts`) holds the set the Graph's
  `typeSchemaHash` names, fetched with the held hash as `ifNoneMatch`, and kept per ear
  ([above](#what-the-browser-keeps)). Until it holds that set the panel shows the text box.
- **One field per row**, in the table's order: a select for a choice (kind `choice`: its names and
  nothing else, sent as the name; a name not among them says "must be one of "peak", "lowShelf" and
  "highShelf"" in ear's words) and for a text with `values` (an optional one of either starts with its
  absent choice), a text field (checked against `pattern` and `maxLength` as typed),
  a number field with the range for a whole number (a rate in Hz), a decimal field with its range and
  unit for a decimal (it takes any number in the range, an integer too, with as many places as typed,
  and says "must be a number of dB from -90 to 24" in ear's words otherwise; it is sent as a JSON
  number), a checkbox for a flag (an absent one drawn at its default; set against the default it is sent, and set back
  to what absence reads it is no edit), and a JSON field for a kind the editor does not know. An empty field's placeholder says what absent means: the
  default (`default 0 channels`), where it comes from (`the graph's frequency`, `the node's name`), or
  `absent`; a row's `help` and its unit are beside it, and a row that is `onlyWithout` a given key
  (a draft included) is disabled, saying so.
- **An indexed family** (`indexed`, [control-port.md](control-port.md#type-schemas)) is one field per
  member, `<key>.1` to its count row's value (a whole-number draft of the count row included; a draft still being
  typed, `4.`, keeps the node's value, and a cleared one reads the default), each
  drawn by the family's kind and range with the family's default as its placeholder. A member above
  the count that the node or a draft gives is drawn too, greyed, its hint first: "kept; not used
  while channels is 2". A key is mapped to its family's field only by the member grammar (`trimDb.01`
  is no member), for drafts, the patch and ear's refusal's `data.key` alike. A family drawing more
  than 8 members is a compact strip behind patchbay's `Disclosure` ("trimDb.1 to trimDb.16, 16 members"),
  closed until opened, so a 64-channel `gain` does not bury the fields after it (`form.ts`'s
  `groupsOf`).
- **Families that share a count row are one table**, patchbay's `DataTable` (`form.ts`'s `groupsOf`), found from the
  schema's `indexed.by` alone: `gain`'s `trimDb.N` and `invert.N` by `channels`, `mix`'s `levelDb.N`
  and `mute.N` by `inputs`, `eq`'s `type.N`, `freqHz.N`, `gainDb.N` and `q.N` by `bands`. It is drawn
  where the first of them is in the schema's order, a family listed later joining it there; a
  column per family in that order, its header the family's key, unit and hints (and its help and
  `onlyWithout`), said once for every member; a row per member number, its header the number. Each
  cell is the member's own field, drawn and sent as the list draws it (a select, a switch, a
  fader, a number), named by its key for screen readers (the table's caption, for them alone,
  says "trimDb and invert by channels"), with its draft's edge, its problem and "changed on ear"
  under it. A row above the count is muted (the table's `muted`), its header saying "kept; not used while bands is 2",
  and a family with no such member leaves its cell empty: only what the node or a draft gives is
  drawn above the count, as in a list. A table of more than 8 rows is a strip behind a disclosure
  ("trimDb and invert by channels, 1 to 16, 16 rows"). A family alone on its count row (`delay`'s
  `ms.N`) stays a list: a table of one column would be the list. The table scrolls sideways in its
  own box when the inspector is narrower than it, its member column stuck at the start (patchbay's). *Why:* four lists of eight that the eye must line
  up by number are no way to set a band; the schema already says each family's count row, so
  nothing names a type.
- **Hints from the schema alone**, beside each field: "live, ramped" for `change: live` with a ramp
  and "live" for one with a step, "applies in place" for `change: inPlace`,
  "restarts the node" for `restart`, followed by its `restartReason` ("restarts the node: card has no
  change in place yet"), "changes the ports" for `shapes`; a `change` it does not know says
  nothing. A drafted key that a node changing in place is applying (`keys`) or will take next (`next`)
  also says "applies after this change".
- **Live switches and selects commit at once** (feature `live`). A field whose row is live and is
  drawn as a switch or a select (`change: live`, a flag or a choice) keeps no draft: each change of it
  is its own `node.set` of that key, sent as it is made, with no dry run and no Apply, and ear
  [retunes](control-port.md#retunes) it with no restart. Its refusal is placed under it. When the
  answer's `alsoChanged` names other nodes (the value is a shared definition, such as an `@set`), the
  form says so: "also changed amp2, amp3"; a second click undoes it. *Why:* the maintainer took the
  recommendation that one click stays one click and the notice tells the truth. Live numbers and
  decimals keep no draft either ([below](#live-numbers-faders-and-knobs)): a live ramped decimal is a
  fader with the gestures feature, and every other live number a field sent on Enter or a step. A
  live change from the form leaves the other fields' drafts as they are.
- **Drafts.** A field keeps what the person typed until Apply is answered or Discard; typing the
  node's value back drops its draft. When ear's value changes under a draft (another editor, a hand
  edit), the field says "changed on ear" with "Take ear's value"; a change elsewhere leaves it
  alone. The fields without a draft follow ear.
- **Apply asks first** (feature `dryRun`). Apply (patchbay's primary `Button`, busy with "Checking…" or
  "Applying…" while its request is on its way) sends the drafted keys as one `node.set` merge
  patch (an emptied optional field removes its key) with `dryRun: true`. `retune`, `reconfigure`,
  `unchanged` and `stored` are then sent at once, since nothing stops; `restart`, `reshape`, an answer naming
  routes, or an outcome the editor does not know show what will happen first, on a warning `Banner` (which
  announces itself) ("Restarts desk: its audio stops for a moment.", "Restarts desk and removes 1 route:
  kitchen:from.left → desk:play.2", "Changes fpp's ports.") with Apply and Cancel as its actions. The confirmed send carries `dropRoutes: true` exactly
  when the dry run named routes, so the routes and the change are one save of `ear.conf` or neither; if
  it is refused `ports-in-use` anyway (another edit landed between), the question is asked again with
  the refusal's routes. Without `dryRun` Apply sends at once. *Why:* the maintainer, asked what happens to a
  change that removes wired ports: the editor lists the wires that would go before applying, and Apply
  removes them and changes the setting in one step, or neither.
- **Refusals in place.** A value outside the hints is refused before sending, under its field. ear's
  refusal is shown under the field its `data.key` names, in `data.detail`'s words, or at the form's
  top when it names none; it raises no toast (a lost answer still does).

## The card pick

With the `sound-cards` feature, a settings row whose schema says `valuesFrom: "soundCards"` (the `card` type's
`card`, [control-port.md](control-port.md#sound-cards)) is drawn as a pick of the sound cards ear can see instead of a
text field: `web/src/soundCards.ts` is its logic (`soundCards.test.ts`, on `sound-cards.json`'s lists and Graph and
`types.json`'s real card schema), `components/SoundCardPick.tsx` draws it inside the row's `Field`. Without the
feature, or for a `valuesFrom` the editor does not know, the row stays a text field.

- **Asked when it opens and on Refresh.** The list is `soundCards.get`'s, asked when the select takes focus or is
  pressed, and by its Refresh (patchbay's `Button`, busy "Reading…" while a read is out); never cached between, one
  read at a time. The last list stays drawn while the next is read. A line under it says "reading the sound cards…",
  "no sound cards: the kernel has no ALSA loaded", "no sound cards listed", or why the read failed ("ear could not
  read the sound cards within 2 s" for `sound-cards-timeout`); a failure raises no toast and is no request in flight.
- **Each option** is patchbay's `Select` option `<id> — <name>`, then its notes: "open" (device 0 open, by ear's own
  card node or another program), "used by desk" (from the Graph: every other node whose type's schema has a
  `valuesFrom: "soundCards"` row whose key its settings give as that id; no type is named), and for a card that cannot
  be picked the reason, the option disabled: "not reachable: restart ear's container to open it", or "an id the card
  setting cannot take" (`settable: false`). A card in use by another node is marked, never disabled: two nodes may name
  one card, and ear judges it.
- **Free text stays possible.** The node's value is kept as the first option when the list lacks it ("Later — not
  listed", or "not read yet" before the first read), and the last option is "Type a card id…", which swaps the select
  for patchbay's `TextInput` (its `maxLength` the row's), with "Pick from list" to swap back. *Why a swap:*
  patchbay 0.16.0's `Select` is a native select, which takes no typed value, and it has no combobox; a card not plugged
  in yet is still a good value, so the pick cannot be a closed set.
- **A choice is a draft**, as a typed value is ([above](#the-settings-form)): Apply sends it, and ear judges it.

## Live numbers, faders and knobs

A row whose schema says `change: live` ([control-port.md](control-port.md#retunes)) is moved
while the node plays, with no restart and no Apply: ear [retunes](architecture.md#retunes) it.
`web/src/form.ts` decides each field's control from the schema alone, `web/src/live.ts`
(`live.test.ts`) when the controls are disabled and whose value they show, `web/src/taper.ts`
(`taper.test.ts`) the fader's mapping, `web/src/gesture.ts` (`gesture.test.ts`) the drag, and
`components/LiveControls.tsx` hands them to patchbay's `Fader`, `Knob`, `NumberStepper` and `Switch`
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#range-controls)). Nothing here names a
node type. *Why patchbay's:* the maintainer's principle, patchbay's model where it has the concept (2026-11-26); patchbay
0.15.0 has the range controls, so ear's own track, dial and hidden input went.

| Row | Control | Commits |
|---|---|---|
| decimal or whole number, not live | a number field ([above](#the-settings-form)) | Apply |
| live ramped decimal, with feature `gestures` | patchbay's `Fader` mapped by its `taper`, with a `NumberStepper` beside it | a gesture ([below](#gestures-in-the-editor)); the stepper as below |
| live flag, live choice | patchbay's `Switch`, a `Select` | `node.set` at once, with the `alsoChanged` notice ([above](#the-settings-form)) |
| live whole number, live stepped decimal, and a live ramped decimal without `gestures` | patchbay's `NumberStepper`: a number field and its − and + steppers, at the row's places and unit | `node.set` when its gesture ends at another value: Enter, a stepper's press, or the focus leaving after an arrow key |
| family | one control per member, as its kind, in its family's column of a table when it shares its count row; above 8 members or rows a compact strip behind a disclosure ([above](#the-settings-form)) | as its kind |
| restart row | as before, its hint "restarts the node: <restartReason>" | Apply, which asks first |

*Why only ramped decimals drag:* a stepped row has no value between two to drag through, and a
switch or a select is one click, not a drag; a gesture moves only live ramped decimals
([control-port.md](control-port.md#gestures)).

- **The box's knobs.** With `gestures`, a node box draws patchbay's `Knob`, in NodeBox's controls row ([the node
  box](#the-node-box)), for each live ramped decimal outside a family when its type has one or two of them (`gain`:
  `gainDb`), the key above it and its value in words under it. A type with three or more draws none: its form has
  them.
- **Following ear.** A control shows its own gesture's value while the person holds it, else the
  hand of another editor holding it (the graph's per-node `gestures`), else the node's value, else
  the row's default. The stepper beside a held fader shows the hand's value at the row's places; a
  live number's typed text is the person's until Enter sends it, and is dropped when the field loses
  the focus (patchbay's `NumberStepper`).
- **Disabled.** Every live control is disabled while the connection is not open, while `ear.conf`
  has errors and while the graph refused it (no edit could commit then), saying which beside it; a
  fader or knob another editor holds is disabled, "held by another editor". A refused `node.set`
  of a live number is placed under its field, as a switch's is.

### Faders and knobs

patchbay's `Fader` and `Knob` draw them and take the pointer and the keys; ear gives each the row's range, taper,
places, unit and silent min (`taper.ts`'s `rangeSpecOf`), the value it shows, its default as the reset, and its
gesture's callbacks, which drive ear's gesture ([below](#gestures-in-the-editor)). The form's faders are horizontal
and follow the pointer: a press puts the value under it. A box's knob is dragged vertically, 200 px the whole travel
(Shift 2000 px). A double-click, Delete or Backspace sets the row's default as one gesture (begun, moved and ended; on
an end still on its way, after it). The arrow keys begin a gesture on the first press and step 1% of the travel
(Shift 0.1%, at least one of the row's places), Page Up and Down 10%, Home and End the ends; the gesture ends on
Enter or when the control loses the focus, and Escape cancels it. The keys, the pointer, the reset and their words
are patchbay's ([range gestures](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#range-gestures)).
Alt-click sets the default as Delete does. While a control has the focus the wheel steps it as the arrow keys do
(Shift finer) and joins their gesture, so a burst of wheel steps is one gesture, ended on Enter or when the focus
leaves; an unfocused control leaves the wheel to the page or the canvas.

| Taper | Value at travel `t` (0..1) |
|---|---|
| `linear` | `min + t × (max − min)` |
| `log` | `min × (max / min)^t`, only when `min` is above 0 |
| `db` | piecewise linear through (0, min), (0.10, -60), (0.25, -40), (0.45, -20), (0.60, -10), (0.75, 0), (1, max), only when `min` is -60 or below and `max` 0 or above, as ear allows ([writing-a-node-type.md](writing-a-node-type.md#decimal-rows)); a point at or below `min` is dropped (from -60 exactly the curve starts at (0, -60)), and on a range that ends at 0 dB the points are stretched over the whole travel, each at its travel ÷ 0.75, so 0 dB is at 1 (a threshold from -90 to 0 has -60 at 0.133 and -10 at 0.8) |

The mapping is patchbay's (`rangeValueAt`, its `DB_TAPER_POINTS`); `taper.ts` says only which taper a row is drawn
with, and `taper.test.ts` pins patchbay's mapping to this table. A row whose taper cannot be drawn as asked maps
linearly, and a `dB` unit does not imply the `db` taper (`trimDb`, from -24 to +24, is `linear`). The value is shown
at the row's `decimals` with its unit, and as `-inf dB` at a `minIsSilence` min (ear's word, the controls'
`labels.silence`). What a control sends is rounded to the row's places; ear rounds the end to the reach's
`decimals`.

- **Accessible.** Each is patchbay's control over a native `<input type="range">` that takes the focus and the keys
  and carries `aria-valuetext` ("-3.5 dB", "-inf dB"), so a touch screen reader (VoiceOver, TalkBack) adjusts it by
  a swipe; an assistive change is a gesture as the arrow keys' is.
- **On the canvas.** NodeBox's controls row carries React Flow's `nodrag`, `nopan` and `nokey`, so a drag on a knob
  moves the knob, never the box or the view, and its keys move no node; the form's faders carry `nokey`. Both claim
  only their drag's axis on touch (patchbay's `touchScroll`, its default): a horizontal fader leaves a vertical swipe
  to the drawer's scroll, and a knob (dragged vertically) leaves a sideways one.
- **Pointer capture.** A press captures the pointer; its release ends the gesture, and a
  `pointercancel` (the browser taking the touch over for its pan or a system gesture) cancels it
  (`gesture.cancel`), so ear sets the key back to its committed value. That a cancelled touch behaves so on iPad Safari and Android Chrome is checked by hand
  ([testing.md](testing.md#what-ci-does-not-prove)).

### Gestures in the editor

`gesture.ts` keeps one machine per node and key for the editor session (`editor.ts` holds them),
so a gesture's id outlives the box or form that began it, and the box's knob and the form's fader
of one key are one control. Its timers and animation frames come in from outside, so `gesture.test.ts`
moves them by hand. Each server text reaches the machines after the graph took it; `rpc.ts`'s
`notify()` sends a tick as a JSON-RPC notification, with no id.

| State | Input | Sends | Next |
|---|---|---|---|
| idle | the control's begin (a press, a first key, a reset) | `gesture.begin` | beginning (intent: hold) |
| beginning | 200 ms with no reply | — | beginning, shown pending (dimmed) |
| beginning | move | nothing (keeps the newest) | beginning |
| beginning | the control's end / cancel | nothing yet | beginning (intent: end / cancel) |
| beginning | reply, intent hold | the kept value as tick 1, if it moved | active |
| beginning | reply, intent end | `gesture.end`, with the shown value if it moved | ending |
| beginning | reply, intent cancel | `gesture.cancel` | idle |
| beginning | refusal | — | idle; snaps back; a toast names the code (`parameter-held` says how long the holder has been silent); `not-live` with `change` `live` sends the field's `node.set` of the moved value instead |
| beginning | connection lost | — | idle; an answer arriving after it is cancelled |
| active | the control's change | `gesture.change` (notification), at most one per animation frame, the newest | active |
| active | 10 s with no tick | the last tick again (the begin's value if it never moved) | active |
| active | the control's end (the pointer let go, `lostpointercapture`, Enter, the focus lost), window `blur`, `visibilitychange` to hidden | `gesture.end` with the shown value (none if it never moved) | ending |
| active | the control's cancel (Escape, `pointercancel`) | `gesture.cancel` | idle |
| active | `tick-refused` for its id | `gesture.end` with no value, so ear commits the value it kept | ending, showing ear's value, not the hand's; after the reply, while the control still holds it, aborted with the refusal's words under the control until the control's end, its moves sending nothing; one toast |
| ending | the control's begin (a press, a reset) | nothing yet: kept with its newest change | ending |
| ending | reply | — | idle; shows the committed value; a begin kept meanwhile begins now, held on while the control still holds it, else moved to its value and ended |
| ending | refusal | — | idle; ear aborted it (`refused`); the committed value; a toast with the refusal |
| any | `aborted` for its id | — | aborted until the control's end, then idle; a toast |
| any | `end` with a `reason` | — | idle; the committed value; a toast |
| any but ending | `end` with no `reason` (another session ended it by its id) | — | idle; the committed value; a toast (its own end's `end`, while ending, waits for the reply) |
| active, ending | connection lost | — | frozen, the id and shown value kept, "Connection lost while you held amp gainDb; ear keeps the last value it heard." under the control |
| frozen | reconnected | `gesture.end` with the kept id and shown value, from the new session | ending |

The notices are toasts about the node ([above](#toasts)), each a warning (polite) but a refusal:

| Why | Says |
|---|---|
| `hand-edit`, `file-saved` | "ear.conf was edited by hand (was saved from the text pane) and changed amp gainDb while you held it; it now says -10.0 dB.", with **Set -3.5 dB again** |
| `edited` | "Another editor changed what shares amp2 trimDb.1 while you held it.", with Set again |
| `key-removed` | "amp2's channels is now 2, so trimDb.3, which you held, is not used." |
| `node-removed` | "amp was removed while you held gainDb." |
| `crossed` | "Another change left it outside what amp allows beside its other values; it stays -6.0 dB." |
| `cancelled` (by another session, by the id) | "Another editor cancelled it; it stays -6.0 dB." |
| an end refused | "was not committed (invalid-settings): … ; it stays -6.0 dB." |
| a refused tick (`tick-refused`, its `code`) | "ear refused a value while you held it (must be a number of dB from -90 to 24) and kept the last value it took.", and under a form's fader "ear refused gainDb: …; it keeps the last value it took." |
| `stale` | "ear heard nothing about amp gainDb for 30 s and kept -3.5 dB." |
| `session-closed` | "Connection lost while you held amp gainDb; ear kept -3.5 dB." |
| ended by another session, by the id | "Another connection ended it; ear kept -3.5 dB." |
| the reconnect's end finding it gone (`unknown-gesture`) | "ear had already let go of it, keeping -3.5 dB." |

*Why a refused tick lets go:* ear plays on the last value it accepted and tells the owner at most once a second,
without saying which value that was ([control-port.md](control-port.md#gestures)), so a control that went on showing
the hand would show what ear does not play. Ending with no value has ear commit what it kept and the reply and its
`node.updated` say it, so the control shows ear's value; the person takes hold again with a new press (or, from the
keys, after Enter or the focus leaving). One gesture, one toast, however long the hand stays where ear refuses it.

*Why some notices wait:* ear tells `aborted` for a hand edit, a save or an edit before the change's
`node.updated` ([control-port.md](control-port.md#gestures-and-the-graph-file)), so the words that
need the new value wait for the node's `node.updated`, at most 1 s. **Set again** sends `node.set`
of the value the hand left and dismisses the toast; ear judges it like any edit.

## Highlighting

The pane, the node panel's box and the add-node form are patchbay's `CodeEditor` with `language="knobly"`
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#code)): a native textarea holding the
text, the caret, the selection and every edit, a highlighted copy of what it shows drawn behind it, line numbers in a
gutter beside it, and a mark on each line a diagnostic names. How it draws, highlights, marks, indents and reads its
diagnostics is patchbay's, at its defaults: ear passes it the text, the edit handler, its diagnostics and, for the
node box and the add form, `rows`, and sets none of its words. *Why display only:* the maintainer decided that ear's C++
reader stays the one judge of an edit and the source of every diagnostic, so the browser's knobly never accepts,
refuses or diagnoses a text. What ear keeps:

- **The diagnostics are ear's.** Each box hands `CodeEditor` the diagnostics ear placed in its text (the pane's
  `shownDiagnostics`, the box's and the form's `errors`), as they come off the wire: knobly's and ear's codes, a
  severity it may not know (drawn with patchbay's neutral mark). They are marked in the gutter and under the text and
  read with the textarea, and are also listed under the box by patchbay's `DiagnosticList`
  ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#code)): a count ("No problems", "2
  problems") in a polite status line that is there from the start, then a row per diagnostic in CodeEditor's own words
  ("Line 3, column 5: error unknown-type: …") after its severity's mark, each a button that puts the caret at its
  place, as a press on a gutter mark does. *Why patchbay's:* the maintainer's principle (2026-11-26); it replaced ear's own
  plain list (`3:5 unknown-type …`), so what a gutter mark's tooltip says is written out in the same words where
  touch and the keyboard reach it (maintainer, 2026-11-27: no fact only in a tooltip). An `error` span in the highlighting is a token that does
  not lex (a stray character, an unterminated string), never a diagnostic.
- **What is sent is the text as typed.** A textarea holds `\n` only, so a CRLF file is shown, and edited, with
  `\n`; the drafts' stale and dirty logic and what Save and Add send are as above, and an unedited draft is never
  changed. `sent.test.ts` checks that the pane's Save, the box's Save and Add send the caller's text unchanged, CRLF
  and non-ASCII text included.
- **The drawer's box fills its body**, which the drawer's splitter sizes, so its own resize corner is off
  (`editor.css`'s `.text-pane-code`); it is named "ear.conf" for screen readers. The node box and the add form size
  by `rows` (3 to 12, the text's lines and one more) and keep the corner. A read-only node box is drawn on the code
  editor's read-only surface, never dimmed.

**The package.** `knobly/highlight` from knobly's first release, v1.0.0 (MIT): a scanner generated
from knobly's grammar, with no parser runtime. patchbay's `CodeEditor` imports it the first time a box is drawn, so
the build puts it in a chunk of its own (2.56 KB, 1.15 KB gzipped) and a box shows plain text until it has loaded.
`web/package.json` names the release's npm tarball by URL,
`https://github.com/mcurcio/knobly/releases/download/v1.0.0/knobly-1.0.0.tgz`, and
`web/package-lock.json` records its SHA-512, so `npm ci` installs exactly that file, from npm's
cache offline. *Why a URL:* knobly is published only on its GitHub releases and on GitHub Packages,
and GitHub Packages asks for a token even to read a public package, which `npm ci` in CI and in the
dev image has none of. The tarball's `package.json` depends on the ANTLR runtime (`antlr4`
4.13.2, from npm), so `npm ci` installs it, but `knobly/highlight` never imports it and the bundle
holds none of it.

That URL and SHA-512 are copies of knobly's one pin, `cmake/knobly.json`, which ear's reader is
built from too: one version for both, checked and moved as
[AGENTS.md](../AGENTS.md#build-run-and-test) says. The highlighter tokenises by knobly's grammar,
so with one version on both sides it matches what ear's reader parses. patchbay takes knobly as an optional peer
(`^1.0.0` in 0.8.0); npm counts the tarball's 1.0.0 as meeting it (`npm ls knobly` shows one copy, deduped), and a
knobly bump through `scripts/knobly-pin.mjs` must stay inside that range.

## Tokens and themes

The editor draws with patchbay's tokens (`@mcurcio/patchbay`, pinned exactly in `web/package.json`):
every colour, radius, shadow, duration, face and type size in `editor.css` and the components is a
`--pb-*` custom property from its `tokens.css`, and ear defines none of its own. patchbay documents
the tokens, their light and dark values and the contrast rules on
[its tokens page](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/tokens.md#the-tokens); this
section says only how ear uses them.

**The order the styles load.** `main.tsx` loads React Flow's `style.css`, then
`@mcurcio/patchbay/tokens.css` and patchbay's optional `base.css` (the page's box sizing, body colours and type, and
the accent focus ring), then `editor.css`. patchbay's tokens point React Flow's own
variables (`--xy-*`) at them on `.react-flow`, after React Flow's defaults, so its canvas, dot grid
and minimap follow the theme without its `colorMode` prop (which would fight `data-theme`).
A patchbay component brings its own stylesheet (importing `@mcurcio/patchbay/primitives` loads
`primitives.css`), and `editor.css`'s rules for ear's own buttons pass by any element with a `pb-`
class (inside `:where()`, so they weigh no more), so patchbay's controls draw as patchbay draws them.

**What ear draws with which.**

- **Surfaces:** `--pb-surface` the canvas, `--pb-raised` boxes, panels and controls, `--pb-sunken` meter
  tracks, badges and read-only text; `--pb-line` and `--pb-line-strong` the borders and the dot grid.
- **Text:** `--pb-text`, `--pb-muted` (type labels, the health line, counter labels), `--pb-accent`
  (selection, focus, the reconfiguring pill) and `--pb-on-strong` (text on a filled badge: the "not realtime" badge).
- **States:** `--pb-ok` running, linked and ready; `--pb-warn` starting, stopping, an unknown
  state and the warning mark; `--pb-err` failed, refused and the diagnostics' errors; `--pb-quiet`
  stopped and a pending route; `--pb-off` disabled and a companion not ready. Asked-for silence is never `--pb-err`
  ([above](#a-nodes-health)).
- **Soft surfaces** under banners and the dropouts badge (`--pb-warn-soft`, `--pb-err-soft`), the
  meters' (`--pb-meter-low`, `--pb-meter-mid`, `--pb-meter-hot`, `--pb-meter-peak`), the shadows
  (`--pb-shadow`, `--pb-shadow-lifted`) and the code tokens (`--pb-code-*`, [above](#highlighting)).
- **Tones:** patchbay's `Pill`, `Badge` and `KeyValue` take a tone by name; the classes `tone-ok`, `tone-warn`,
  `tone-err` and `tone-muted` colour the drawer's status words from the state tokens.
- **Type:** `--pb-font-ui` and `--pb-text-md` (13 px) for the page, `--pb-text-sm` (12 px) for
  small text, `--pb-font-code` for code, names and numbers as sent, and `--pb-code-size` for the
  code boxes and the gutter ([Phones and touch](#phones-and-touch)). The other sizes stay
  literal, as patchbay has no token for them: 15 px (the wordmark, the
  palette's field, the shortcut sheet's title), 14 px (the inspector's title), 11 px (the node box's
  health line and port rows), 10 px (the type label, a companion's badge) and
  16 px (text fields under a coarse pointer).
- **Corners and motion:** 8 px on boxes, 6 px on controls and text boxes, pills fully round; 120 ms
  for hover and selection, 180 ms for what slides, `--pb-motion-pulse` (2 s, the configuring dot),
  and `--pb-motion-flow` (1 s, the wires' flow); patchbay's Spinner turns on `--pb-motion-spin` and stops itself. The
  first two are 0 under `prefers-reduced-motion: reduce`, which also stops the configuring pulse and hides the wires'
  flow (patchbay's Pill and Wire: an infinite animation at 0 s would churn rather than stop), and leaves the peak
  tick's fall, which is data, not decoration.

**ear's own variables.** None today: `editor.css` reads only patchbay's tokens. A variable of ear's own may hold no
value of its own design, only a token picked per state, and `theme.test.ts` lists each with where it is set. The last
one, `--state` (the minimap boxes' tone), went when `CanvasTools`' `nodeTone` took the tone itself.

**The theme.** It is `system` by default, following `prefers-color-scheme`. *Why:* the maintainer chose
that the editor follows the system until the person chooses. It is patchbay's: `App.tsx` holds the
choice with `useTheme` under ear's own key (`themeKey()` in `prefs.ts`, `ear-editor/1/theme`), which
writes `data-theme="light"` or `"dark"` on `<html>` (system removes it) and keeps the choice, and the
top bar draws patchbay's ThemeSwitch, with its words ([above](#the-top-bar)). The switch's cycle,
tooltip and label are patchbay's, documented with
[its hooks](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#usetheme). The palette has a
`Theme:` command for each other choice ([above](#the-palette)).

**No flash on the first paint.** `index.html` inlines patchbay's `themeScript(themeKey())` in its
`<head>`, before any stylesheet or module, so a kept light or dark choice is on `<html>` before the
page draws; `theme.test.ts` holds the inlined text equal to what patchbay generates for ear's key.
Without a kept choice, `index.html`'s `color-scheme` meta lets the first paint follow the system.
*Why:* the maintainer chose patchbay's script and its wording for the switch (2026-11-26).

**Tokens are a test.** `theme.test.ts` reads `editor.css`, every source in `web/src` but the tests,
and patchbay's `tokens.css`, and fails naming the file and the name when a `var()` names neither a
patchbay token nor one of ear's own variables (a missed rename would otherwise draw nothing,
silently), when `editor.css` declares any other variable, or when `editor.css` or a component holds
a colour of its own. Contrast is patchbay's to keep: its tokens test fails when a text, state, on-strong
or code token falls below 4.5:1 on a surface it is drawn on, in either theme, or when its two copies
of the dark set differ. Vitest blanks stylesheets by default, so `vite.config.ts` lets it read
`editor.css` and `tokens.css` as text.

Forced colours keep the system's colours, as [Highlighting](#highlighting) says.

## What the browser keeps

`web/src/prefs.ts` (`prefs.test.ts`) holds ear's keys and the check of every kept value, and keeps the node places;
patchbay keeps the rest under those keys: the inspector's width and the minimap (`App.tsx`) and the drawer
(`useDrawer.ts`) are its `usePersistentState`, the theme its `useTheme`
([its hooks](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#usepersistentstate)). All of it is
in `localStorage` as JSON, every read and write in `try` (so a private window, blocked storage or a full one keeps an
editor that remembers for the page's life), and every value is checked on read, a bad one ignored in favour of the
default; a value is written only when the person changes it. `main.tsx` makes one `Prefs` for the page.

- **Per ear**, keyed by the page's `location.host` (`ear-editor/1/<host>/…`): node places, the inspector's width
  (clamped to AppShell's bounds), the drawer's height (as set: AppShell draws it within the window as it is) and
  whether it is open, the minimap, and the type schemas (below).
- **Per browser** (`ear-editor/1/theme`): the theme, kept by patchbay's `useTheme` as JSON (as `prefs.ts` kept it
  before, so a choice made then still holds) and applied by `index.html`'s inline script before the first paint, so
  a kept dark choice never flashes light ([Tokens and themes](#tokens-and-themes)).
- **Places** are written when a drag ends (or a keyboard move), when new nodes are placed and on Tidy (which forgets
  the absent ones too), never on a state change. A name not in the graph keeps its place for 30 days from when it
  was last seen, timed on the wall clock (it outlives the page; every other editor clock is monotonic), so a node
  removed and added back finds it; at most 500 are kept, the most recently seen. They are never sent to ear
  ([above](#its-rules)). *Why:* the maintainer wanted node places kept across reloads in the browser, per ear, so a
  reload no longer scatters a hand-placed graph and places stay the browser's own.
- **Type schemas**, per ear (`types`): the last set `types.get` answered and its hash (`types.ts`,
  [above](#the-settings-form)), read and written by `prefs.ts` with patchbay's `readKept` and `writeKept`, so a reload draws the settings forms before ear answers. A kept set
  is drawn only while the Graph names its hash; a kept value that fails the check is ignored whole.

## The node box, wires and meters

### The node box

`components/EarNode.tsx` draws it with patchbay's `NodeBox`, one `PortRow` per port
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#nodebox)); ear gives it the words, the
tone and the handle ids, and the handles' rule is `web/src/connect.ts`'s `connectRule`. *Why patchbay's:* the maintainer's
principle is to take patchbay's model where it has the concept (2026-11-26), and its geometry is exported so layout
code sizes boxes by it (maintainer, 2026-11-26: NodeBox's geometry as exported constants, mirrored by tokens a brand
may not change).

- **The state is a stripe and a pill.** NodeBox's 4 px stripe down the box's left edge and a pill in its status slot
  (patchbay's `Pill`: a dot and the word, with a failure's code after it in monospace, `StatePill.tsx`) take the
  state's tone (`health.ts`'s `stateTone`): ok running, warn starting, stopping, recovering and an unknown state, err
  failed, quiet stopped, off disabled, and the accent reconfiguring. The word is always there, so the state is never colour
  alone. A failed box (`failed`) has an `--pb-err` border and its header on `--pb-err-soft`, its line in `--pb-err`. A
  disabled one (`disabled`) has a dashed border, a hatched stripe and muted words. `configuring` pulses the dot only,
  never the text, and not at all under reduced motion (the Pill's `pulse`).
- **The title, the name and the type.** The node's title is the box's title, cut with an ellipsis and whole in its
  tooltip, a third larger than NodeBox's 13 px header line and bold (`editor.css`'s `.ear-node .pb-node-title`, from
  `--pb-text-md`; both header lines still fit NodeBox's 46 px header); a node with no title has its name there. The subtitle under
  it, in `--pb-muted` and smaller, is the name and the type (`FamilyRoom · mix`) when titled, else the type's word as
  sent ([titles and labels](#titles-and-labels)). Nothing in `web/` names a node type, so there are no per-type icons
  or colours.
- **The line** under the header is `health.ts`'s ([below](#a-nodes-health)), then the type's box status fields
  after it ([below](#status-events-and-diagnostics)), and the box has none while there is nothing to say.
- **The ports are stacked:** the inputs' rows, their handles on the left edge, then the outputs', theirs on the right,
  each row the box's width with the port's label toward its handle, its id after it in PortRow's muted code face
  (or the id alone when it has no label: [titles and labels](#titles-and-labels)), and its meter ([below](#meters)) in PortRow's
  trailing slot. Side by side, a name and a meter (at least 48 px) do not fit in half the box. The type meters' rows
  come after the last output row ([below](#type-meters)).
- **Its size is patchbay's.** The box is NodeBox's default width, `NODE_WIDTH` (240 px); `layout.ts`'s `nodeSize` is
  patchbay's `nodeBoxSize` for its ports, its line (as `health.ts` would show it), its rows of readings (one per type
  meter, with feature `meters` and the type's schema held) and its footer (while it has a companion strip or an active
  diagnostic), and its callout and controls rows (while a callout shows, and with its knobs; with the type's schema
  held; the box fields on the line are not counted),
  which dagre places by, and quick add places by `NODE_HEADER`, `NODE_PAD` and `NODE_ROW`.
  `layout.test.ts` checks both against those exports. A line or strip that comes or goes later changes the box's
  height, not its place.
- **Handles** are PortRow's: a dot with a larger hit area, both patchbay's sizes (`HANDLE_SIZE`, `HANDLE_HIT`; the hit
  area larger again under a coarse pointer). Each handle's id is `connect.ts`'s `handleId` (`in:<port>`,
  `out:<port>`), passed through unchanged.
- **Hints while a wire is drawn** are patchbay's `useConnectHints`
  ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#useconnecthints)) over `connect.ts`'s
  `connectRule` over the graph's routes, handed to every PortRow by `<ConnectHints>` around the canvas: the handle the drag started at is
  `origin` (ringed in `--pb-accent`), every handle on the other side a drop on would make a route `ok` (grown, in
  `--pb-ok`) and every other there `no` (in `--pb-off`, its row muted); the handles on the drag's own side show
  nothing. From an output every input accepts but those it is already routed to, from an input every output but
  those already routed to it (the editor accepts a drag from either end); a held route's port is `no` with the reason
  "Already connected", which the status line says ([above](#the-canvas)). React Flow's own check on the drop is the same hook's, so a hint never promises what the drop refuses. The
  hints change at a drag's start and end only, so a pointer move redraws no box. *Why patchbay's:* the maintainer's
  principle (2026-11-26); before it, ear also marked the drag's own side `no`.
- **Selection** is NodeBox's 2 px `--pb-accent` outline outside the border.
- **Knobs.** With the `gestures` feature, patchbay's `Knob` for each live ramped decimal outside a family, when the
  type has one or two ([live numbers, faders and knobs](#live-numbers-faders-and-knobs)), in NodeBox's controls row,
  after the rows of readings and before the footer
  ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#nodebox)).
- **The callout row.** While a `callout` status field is not at its initial value (a pairing code), NodeBox's callout
  row under the line ([status, events and diagnostics](#status-events-and-diagnostics)).
- **A change of ports redraws the box in place.** `node.updated` with its new `inputs` and
  `outputs` ([control-port.md](control-port.md#changes-of-ports)) changes the node the editor holds,
  not a new one: the box keeps its place, NodeBox has React Flow measure its handles again, a surviving handle keeps
  its wires (the routes were never removed, so they never go `pending`), a new handle comes unwired, and the counters
  and marks go on.

### Titles and labels

With the `naming` feature a node may have a title and each of its ports a label, free text kept in `ear.conf`
([graph-file.md](graph-file.md#titles-and-labels)) and carried by the graph's nodes and `node.updated`
([control-port.md](control-port.md#titles-and-labels)). `web/src/names.ts` (`names.test.ts`) is the one home of the
words a person reads for them; the ids stay what requests, handle ids and routes name, and stay in sight beside a
title or label.

- **Where they show.** The node box's header line and the inspector's heading show the title, the name and type
  under it, smaller and muted ([the node box](#the-node-box)); a port row shows the label with its id after it in
  the muted code face. The inspector's Connect choices and a route's ends read the same
  words, and where nodes are listed (the palette, the several subject's list) a titled node is its title with its
  name after it (`Family Room (FamilyRoom)`), so a repeated title is told apart and typing either finds it
  ([the palette](#the-palette)). A title or label is a pure label: it may repeat, and ear sets no rules on it. One
  that is absent, empty or only spaces shows the id in its place. A label on a port the node lacks now shows nowhere.
- **Editing.** The Node subject's **Title** field (patchbay's `Field` and `TextInput`, its placeholder the node's
  name) and a **Label** field per port in its Ports list (placeholder the port's id, `components/NameInput.tsx`)
  show what ear holds (empty, the placeholder in sight, when it is only spaces). Enter, leaving the field or the
  field going away with the panel (another node chosen from the palette, say) sends `node.setTitle` or `node.setLabel` when the text differs from
  ear's: trimmed, and empty sends `null`, which clears it (`names.ts`'s `editedText`). Escape puts back ear's text.
  While the request is on its way the field says `Saving…` under it ([requests in flight](#requests-in-flight)); a
  refusal is a toast ([where a refusal lands](#where-a-refusal-lands)). The field shows ear's text again once
  `node.updated` brings it, unless the person is typing something else in it then. The node's text in the knobly box edits both as text too
  ([the node panel's text](#the-node-panels-text)). Without `naming` there are no fields.
- **Not yet.** Editing on the box itself is deferred. The larger title is ear's own rule on NodeBox's title, as
  patchbay has no title size of its own yet ([what patchbay draws](#what-patchbay-draws)).

### Wires

Each route is patchbay's `Wire` ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#wire)):
`components/LevelEdge.tsx` gives it what `web/src/wires.ts`'s `wireData` (`wires.test.ts`) makes of the route and its
from port's level. *Why patchbay's:* the maintainer's principle is to take patchbay's model where it has the concept
(2026-11-26).

- **Colour by status.** Its tone is one of Wire's: `ok` for linked (`--pb-ok`), `quiet` for pending (`--pb-quiet`) and
  `refused` (`--pb-err`); a status this editor does not know is drawn as pending. A pending route is one ear holds and
  has not linked yet, a live state, so it is a dashed `Wire` in the quiet tone; patchbay's word "pending" is for a
  request on its way, which is a ghost wire ([Requests in flight](#requests-in-flight)). *Why:* the maintainer kept
  patchbay's grey for pending routes rather than an ear colour of its own (2026-11-26), and kept "pending" for a
  request sent and not yet answered (2026-11-27), so patchbay 0.10.0 dropped Wire's own `pending` tone; patchbay 0.11.0 made `--pb-quiet` a slate grey, apart from the accent a selected wire is drawn in (maintainer, 2026-11-28). The Route
  subject's words for those three statuses take the same colours. Selected, the wire is `--pb-accent` whatever its
  status.
- **Size by level.** Its emphasis is the from port's rms on the meters' scale (`levels.ts`'s `meterFraction`, the
  -60 dBFS floor): 1.5 px to 3.5 px wide and from 45 % to full opacity. Every status but `linked` is dashed.
- **The flow.** A linked wire whose from port's rms is above the floor shows dots moving from the output to the
  input at a fixed speed (`--pb-motion-flow`). It means "signal", not how loud. There is none under reduced motion,
  and none on pending, refused or an unknown status.
- **The level without a rebuild.** A level message (about 30 a second) redraws each wire whose from port it moves,
  and only that: Wire keeps its path, its flow and its hit path, and takes the level as a CSS variable on its group,
  so a new level restyles the stroke and never rebuilds the path. Measured in headless Chromium on the `snapshot`
  fixture's graph at 30 level messages a second, against ear's own wire before it: no path's `d` changed either way,
  the style changes on the edges over 3 s fell from 635 to 270, the layouts over 5 s from 338 to 198, and script
  time from 93 ms to 81 ms.
- **The status in words.** A refused wire carries `refused` at its midpoint, and a status this editor does not know
  its own word, on Wire's label.
- **The tooltip**, on the wire's hit path, names the two ends (`noise:noise.mono → rec:record.right`) and, for a
  refused route, ear's detail.

### Meters

Each port's meter is patchbay's `Meter`
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#meter)), fed by the level store:
`components/Meter.tsx` gives it the port's level and a reset, and `web/src/meters.ts` (`meters.test.ts`) its
tooltip's words. *Why patchbay's:* the maintainer chose that patchbay's Meter owns the dB scale (2026-11-26); ear
takes its defaults, which `meters.test.ts` pins to what this section says.

- **The scale:** an rms bar and a peak tick, dBFS down to -60, the same floor as the wires' (`levels.ts`).
- **Three zones.** The bar uncovers three fixed zones on that scale: `--pb-meter-low` below -18 dBFS,
  `--pb-meter-mid` from -18 to -6, `--pb-meter-hot` above.
- **Peak hold.** The tick holds its highest peak for 1.5 s, then falls at 20 dB/s, never below the
  live peak, and is hidden at the floor.
- **Clip lamp.** A peak at or over 0 dBFS (linear 1) lights a square at the meter's right end for 2 s, and the
  tooltip says "clipped".
- **Its words.** The tooltip, ear's through the meter's `labels.title`, says the peak and the rms in dBFS ("peak -6.0
  dBFS, rms -12.0 dBFS", each number written by patchbay's `formatMeterDb`, one decimal, as Meter's own tooltip
  writes it), or "silent" with nothing above the floor, refreshed at most four times a second while hovered. The meter is an image named for its
  port (`<node>:<port> level` in the inspector's route panel, `<port> level` in a node box); the numbers are never announced.
- **Outside React.** The meter subscribes to the level store and paints the bar, the tick, the lamp and the tooltip
  through refs, animating on animation frames only while the tick is above the live peak or the lamp is lit. A
  closed connection resets it: the bar empty, the hold and the lamp forgotten.
- **Times** are taken on the browser's monotonic clock, as [Recent marks](#recent-marks) does.
- **Type meters' readings** (feature `meters`, [control-port.md](control-port.md#levels)) are kept by the level store
  beside the levels: `meter(node, name)` is a reduction's dB, a light's state, or `null` for no reading (a snapshot
  that lacks it), and `subscribeMeter` tells a listener only when that meter's reading changed. A closed connection
  clears them with the levels. How they are drawn: [below](#type-meters).

### Type meters

With feature `meters` and the type's schema held, a box draws a row of readings per meter its type declares
([control-port.md](control-port.md#type-schemas)), in the declaration order, after every port row: `EarNode.tsx` hands
NodeBox a `MeterRow` each (its `meters`), the meter's name toward the left (its `help` the name's tooltip) and its
reading in the row's trailing slot, where a port row's level meter is, so the two line up
([patchbay's](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#meterrow)). Below every port row, so no
reading sits beside an input whatever the counts (`compressor` with `key` on, `mix`). Nothing names a type: the
schema's `kind` says what draws it (`meters.ts`'s `meterDrawing`, `components/TypeMeter.tsx`).

- **A `reduction`** is patchbay's `ReductionMeter`: a bar hanging from its right end (0 dB) toward the left, over 0 to
  the meter's `max` on a linear dB scale (24 dB when the schema gives none), its largest held 1.5 s and then falling
  at 20 dB/s, as a level meter's peak; its tooltip patchbay's ("reduction 4.2 dB").
- **A `light`** is patchbay's `Lamp`, lit in `--pb-ok` while on and `--pb-quiet` while off, named by the meter's name
  and its state in words ("open: on"), patchbay's.
- **A kind this editor does not know** is its value as sent, in text.
- **No reading** (a snapshot that lacks it, a value of the other kind) draws the bar or lamp empty, patchbay's
  "no reading", and the row's name muted. The row redraws only when its reading comes or goes; the bar and the lamp
  read the store themselves and paint outside React, as the level meter does.
- **A closed connection** empties every reading and resets each bar's hold.
- **Its size** is patchbay's: `layout.ts`'s `nodeSize` gives `nodeBoxSize` the meter count, from the schema
  ([the node box](#the-node-box)). *Why patchbay's:* the maintainer chose that patchbay draws the bar, the lamp and the
  rows (2026-11-29), as its `Meter` owns the dB scale, so ear takes its model where it has the concept.

## A node's health

`web/src/health.ts` is the one place that turns a node's health members
([control-port.md](control-port.md#node-health)) into the box's pill word and tone (the stripe's and the minimap box's too), line and
enabled buttons; its tests cover every phase. The rules it follows:

- **Silence the operator asked for is never drawn as a fault.** `stopped` ("stopped until Start or
  a restart of ear") and `disabled` ("disabled in ear.conf") each have their own quiet style, apart
  from `failed`'s. So has `reconfiguring`, a change in place, which is not a warning: its line
  names the keys it applies and those next ("reconfiguring port; latencyMs next"), and Start is
  off while it lasts. Stop, Restart and Disable stay on, each saying what it does to the change:
  "ends the change and stops", "ends the change and restarts", "ends the change and disables".
- **A recovering node is not given up on** (feature `recovery`, [architecture.md](architecture.md#recovery)): `warn`,
  never `failed`'s `err`, its dot pulsing while it waits. Its line counts down to its attempt with the failure it is in
  ("retry in 4 s (attempt 3): card lost", then "retrying (attempt 3): card lost" once due). `retryInMs` is what was
  left when ear sent the message, so the graph store stamps the instant the wait ends, on the browser's monotonic
  clock (a step of its wall clock moves no wait), as that message arrives (`GraphStore.retryLeftMs`), and the box and
  the panel both count down from that one stamp: a page loaded or a panel opened mid-wait says what the box says. Only
  a message that tells the wait stamps it again (a snapshot, a `node.state` about the node, or one whose `retryInMs`,
  `attempt` or `since` differ); its counters, status, companions, settings, a diagnostic or a gesture keep the stamp,
  since they copy a `retryInMs` that is stale by then. Each view redraws at its next whole second (`useRetryLeft`).
  Start and Restart try now ("try now": a retry, the wait skipped), Stop makes its attempt rest stopped, and once asked
  the line says so ("retry in 4 s (attempt 3), then rests stopped: card lost") and Stop is off; Disable stays on; it
  has no configuration, so no type action. A failed node that will not try again by itself says so on its line
  ("cannot open hw:CARD=MOTU; waits for Start") only when ear says `waitsForStart` (its type never does, `card`'s or
  `file`'s, or its cap of attempts is spent), so no one waits for an attempt that will not come; nothing stands in
  for ear's word, since a node of such a type can also fail where Start does not help (a wedged loop).
- **The box always says why a node is silent:** what it waits for (from `waitingFor`: "waiting for
  fpp.rtp", "waiting for the previous desk to stop", "waiting for the engine"), why it is
  stopping or configuring (from `cause`: "restarting: settings changed (card)", "restarting: ports
  changed (playback)", "configuring: trying again", "configuring: recovery attempt 2", "restarting: could not
  apply port in place"),
  or a failure's detail.
- **Fast phases do not flicker:** a starting phase's line shows only once the editor has seen the
  phase for 250 ms, measured on the browser's clock, never against the server's `since`.
- **Wires stay drawn in every phase,** since the graph keeps them linked; a wire from a silent
  node reads zeros, which its meters show. One node's phase changes nothing on another's box.
- **Actions follow the phase:** nothing while `stopping`; Start and Restart are refused when the
  block is lost (`blockLost`: restart ear); Start, Stop and Restart are refused while disabled
  ("enable it first"); a failed node offers Start ("try again"), a recovering one Start and Restart ("try now"). A phase this editor does not know
  is drawn by its word and offers only what cannot harm.

## Companions

`web/src/companions.ts` is the one place that turns a node's companion list
([control-port.md](control-port.md#companions)) into the box's strip and the node panel's lines;
`companions.test.ts` covers its rules and replays the `companions` and `unknown-values` fixtures
through the reducer into the badges drawn. *Why badges:* asked what the editor shows of a node's
hidden helpers, the maintainer chose small badges in the node's box, one per helper, its kind and a dot
for ready, its drop count on hover; never boxes or handles of their own. The rules:

- **A badge per companion,** in list order, in the box's footer under the ports (NodeBox's `footer`), each
  patchbay's `Badge`: its kind as a short word (`card-playback` "card out", `card-capture` "card in", `rtp-receiver`
  "rtp", `sink`, `source`) and a dot, filled (●) in the ok tone when `ready`, hollow (○) in the off tone when not. A
  kind this editor does not know is drawn by its own text, in the same style. The footer is one row and cuts badges
  that do not fit. No list, or an empty one, draws no strip and no footer (`white`, `sendspin`, a node from an ear
  without the feature).
- **Totals in words.** The badge's tooltip and the node panel's "Companions" list give each one's
  name, word, bank, readiness and the total its counter carries since its configuration made it
  ("rec.writer (sink on writer): ready; 4096 frames dropped since it was made"; a source's
  shortfall "... frames played short since it was made"). An engine kind has no counter. A counter
  member the editor knows is shown whatever the kind; one it does not know is ignored. A companion
  a change in place replaces make-before-break gets its own badge, before its replacement's, and
  its words end ", retiring" ("fpp.rtp (rtp on from_rtp): ready, retiring").
- **A mark only while it moves.** A badge carries the warning mark only while its `dropped` or
  `shortfall` rose in the last minute, by the rule of [recent marks](#recent-marks), held per node
  and companion: a value that fell is a new configuration seen without its `[]`, and an entry seen
  again after its list dropped it is a first sighting. A mark while a total is above zero would
  stay on a recording that dropped once until its next restart, since the counters count per
  configuration. **This mark is a reading of the maintainer's rules, not an answer of theirs:** for the
  badges the maintainer asked for the drop count on hover and no mark; for the diagnostics counters the
  owner answered "panel plus recent" (the totals always in the panel, a mark on the canvas only
  while something happened in the last minute), and that rule is applied here to the companions'
  counters. The maintainer may overturn it (back to no mark), a change to `companionBadges`' `warning`
  and this section. `CompanionMoves` keeps what was held and when it rose.
- **Failed and disabled draw no strip** whatever list is held (their configuration was torn down,
  and ear's `[]` follows their `node.state`); a stopped node keeps its strip, as it keeps its
  companions.
- **In text, not colour alone.** The dot and the mark are hidden from screen readers beside
  visually hidden "ready", "not ready" and the mark's words ("dropped frames in the last minute",
  "played short in the last minute"); the strip is a list labelled "companions".
- **Not part of editing.** A badge is no handle and no node: clicking it selects its node and
  dragging it moves the box, as any part of the box does; nothing in it sends a request.

## Status, events and diagnostics

`web/src/activity.ts` is the one place that turns a node's status, events and diagnostics
([control-port.md](control-port.md#status), [#node-diagnostics](control-port.md#node-diagnostics))
into what the editor draws; `activity.test.ts` replays the `status` and `diagnostics` fixtures
through it. Nothing in it names a type or a code: where a field shows is its schema's `display`, and
a diagnostic is drawn by its own words.

- **The box** shows its `box` fields on NodeBox's one line, after the health line ([the node box](#the-node-box)),
  their values joined by ` · ` ("connected · 48000"; with a health line, "no input routed · connected · 48000",
  `activity.ts`'s `boxLine`), and while a `callout` field is not at its initial value (a pairing code) NodeBox's callout
  row under the line, only while the node is `running`, `reconfiguring` or `stopped` and never for a `null`; without
  the type's schema held, neither. The callout row says each such field's name and value ("pairingCode 123-456",
  several joined by ` · `, `activity.ts`'s `boxCallout`) in a polite live region, so a screen reader hears it come and
  change, with patchbay's copy button for the first text field's value (a code to type elsewhere; a flag or a number
  is not copied), which says "Copied" or selects the words where the clipboard refuses
  ([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/graph.md#nodebox)). The whole value is in the node
  panel's status too. *Why patchbay's:* a callout is a value the person must act on, and patchbay 0.16.0's callout row
  is that, a banner in the box (the maintainer's principle, 2026-11-26).
- **A badge per active diagnostic** in the box's footer, before the companions: patchbay's
  `Badge` in the warn tone with its `WarnMark`, its words from its code and subject ("flapping: connection"; an
  unknown code by its own name with the `ear.` dropped), its tooltip the diagnostic's sentence, how often, and for
  a status field's flapping its threshold ("11 changes in 10 s"; `ear.health-flapping`'s sentence already says how
  many failures in how long). An observation is never badged. The warning sign is hidden from screen readers; the list is
  labelled "diagnostics", so flapping is never shown by colour alone.
- **The node panel** lists every status field in words (a flag yes or no, `null` unknown, a number at its field's
  `decimals` with its `unit` after it, "48000 Hz", `activity.ts`'s `valueWords`; the box's fields and callouts the
  same) in the
  schema's order (patchbay's `KeyValue`, a field's `help` its key's tooltip), every diagnostic the node was told
  (patchbay's `ConditionList`, named "diagnostics": active ones first, then the settled, each with its code, its
  subject, how many times it began, when it last changed and its sentence, `activity.ts`'s `conditionsOf`), and the
  node's **activity** (patchbay's `EventLog`, named "activity"): its events and diagnostics since this page
  connected, newest first, at most 100, each with its time from now ("3 minutes ago", the time itself its tooltip),
  its severity's mark and word and its sentence, scrolling in a box of its own. Severities map onto patchbay's three
  (`activity.ts`'s `logSeverity`): an event's `error` and `info` as they are and `warn` as `warning`, a diagnostic
  that became active a `warning` and one that settled `info`; an unknown severity is drawn with patchbay's neutral
  mark.
- **Toasts.** A `warn` or `error` event is also a notice in the toast queue ([toasts](#toasts)),
  `<node> says: <code> <sentence>`, coalesced by node and code as every notice is, and at most one
  new notice per node per 5 s; the toast queue's own live region announces it.

## ear's log and diagnostics

`web/src/logs.ts` is the one place that turns ear's log (feature `logs`, [control-port.md](control-port.md#logs)) and
its ear-wide diagnostics (feature `graph-diagnostics`, [control-port.md](control-port.md#graph-diagnostics)) into what
the editor draws; `logs.test.ts` replays the `logs` and `graph-diagnostics` fixtures through it.

- **Subscribing.** Once a connection's first Graph names the feature `logs`, the session asks `logs.subscribe` once on
  that connection (`editor.ts`), at ear's default level (`info`). The log keeps the newest 500 entries of this run of
  ear: a reconnect to the same run (the same `epoch`) keeps what it holds and takes only the lines it lacks by `seq`;
  a new epoch (ear restarted) starts the log afresh.
- **Banners above the canvas.** While an ear-wide condition is active, a patchbay `Banner` above the canvas says its
  `msg` (`GraphBanners.tsx`) in the tone of its `severity`, as ear sets it per code: an `error`'s (a wedged data loop)
  in the error tone, every other's in the warning tone (a stalled main loop, a gone node's leaked configuration, and a
  severity the editor does not know). The editor names no code for it. Each goes when its condition settles; the
  banner's own live regions read it.
- **The Graph subject** (nothing selected, [the inspector](#the-inspector)) lists **ear's diagnostics** (patchbay's
  `ConditionList`, named "ear's diagnostics", "No diagnostics" while empty): every entry active or settled, each with its
  code, its subject, how many times it began, when it last changed and its sentence (`logs.ts`'s `graphConditions`; in
  its `severity`, one the editor does not know a warning). Under the add-node form, **the log** (patchbay's `EventLog`, named "ear's log",
  its count "12 lines" or "3 of 12 lines"), scrolling in a box of its own at most 24rem tall (`maxBlockSize`), so its
  count and filters stay in sight: the lines and each ear-wide diagnostic told, newest first, each with its time from
  now, its severity's mark and word, its subject (the node a line is attributed to, else its source; a diagnostic's
  gone node, else `ear`) and its sentence (a line's topic before its text, "(cut short)" for a cut one, "(n more held
  back before this)" after a flood). It filters by severity and by node or source (EventLog's own filters, named
  "Severity" and "Node or source"). A line's level maps onto patchbay's severities as an event's does: `warn` as
  `warning`, `error` and `info` as they are, `debug` by its own word with the neutral mark, and a level the editor does
  not know as `info`; a diagnostic that became active is in its `severity` (one the editor does not know a `warning`),
  one that settled `info`. Lines ear dropped
  before the editor took them (`missed`) are an entry of their own, "180 lines were dropped before this editor took
  them". Neither list is drawn without its feature.
- *Why the inspector, not the drawer:* the drawer is AppShell's one pane for `ear.conf`, and patchbay has no tabs to
  share it; the Graph subject is where the graph's own facts already are, and the `EventLog`'s own scroll box keeps it
  from pushing the add-node form away.

## Actions

With the feature `actions` and the node's type schema held, the Node subject draws one button per
type action after the lifecycle bar ([control-port.md](control-port.md#actions)), labelled by its
name in words (`reset-clip`: "Reset clip"), its tooltip the action's `help`. `web/src/actions.ts`
holds the rules, `actions.test.ts` tests them; `components/ActionBar.tsx` draws them.

- **Enabled by the phase**, as ear judges it: a trigger only while the code drives (`running`,
  `reconfiguring`), a call while the node has a configuration that is configured and not tearing
  down (`configured`, `starting`, `running`, `stopped`, `reconfiguring`); otherwise disabled, its
  tooltip saying why. ear stays the judge: `not-running` is still shown as a refusal.
- **A trigger** is sent at once. **A call with arguments** opens a small form under the bar, each
  argument drawn and checked as the settings form draws a field ([the settings form](#the-settings-form)): a
  problem disables the send, an empty optional argument is left out, and Cancel closes it.
- **Its buttons** are patchbay's small `Button`s, wrapping; an argument form's rows are patchbay's `Field`s as the
  settings form's are (a flag a `Checkbox` with its help and problem under it, as there), and its send and Cancel
  small Buttons too.
- **While in flight** its button is busy (patchbay's spinner over its words, presses ignored); its answer can take up
  to 10 s.
- **A refusal** shows under the bar as well as in a toast, as a lifecycle refusal does
  ([where a refusal lands](#where-a-refusal-lands)).

## Counters

`web/src/counters.ts` is the one place that turns the diagnostics counters
([control-port.md](control-port.md#counters)) into the inspector's totals, a node box's mark and the
graph's dropouts badge; `counters.test.ts` covers its rules and replays the `counters-changed` and
`unknown-values` fixtures through the reducer into what is drawn. *Why this way:* asked whether the
editor shows dropouts and a node's missed cycles unasked, the maintainer answered "panel plus recent":
the totals always in the inspector, and the canvas's marks and badge only while something
happened in the last minute. The rules:

- **The inspector always holds the totals.** In its Graph subject, under the engine facts, "Since
  ear started": `cycles`, "dropouts" (`cutCycles`), `stalls` and "time lost" (`lostMs`, in ms). In
  its Node subject, "Counters since it was added": "missed cycles", "overruns", "repositions",
  "driver changes".
  Each is patchbay's `KeyValue` under patchbay's `SectionTitle`. Every counter is shown, zeros included, each label's
  tooltip saying what it counts. A counter this editor does not know follows, in the order sent, by its own name (in
  code, the row's `keyFont`) and number,
  its tooltip "a counter this editor does not know". A row whose counter rose in the last minute
  carries the mark and how much in words ("3 more in the last minute") in its aside, a third column.
- **Only losses mark.** The loss counters are a node's four and the graph's `cutCycles` and
  `stalls`. `cycles` moves every cycle and `lostMs` follows `cutCycles`, so neither marks; an
  unknown counter may count anything (a total like `cycles`), so it is shown and never marked.
- **A node's mark sits after its state word** in the box's header, while one of its own loss
  counters rose in the last minute: what happened to that node beyond the graph's losses. It is
  apart from the companion strip in the box's footer, whose badges mark their own counters
  (a sink's drops), so a mark in the header is the node's and one in the strip a helper's. Its
  tooltip gives the last minute's and the totals in words ("In the last minute: overran 1 time.
  Since it was added: missed 33 cycles, overran 3 times."). The graph's cuts never mark a node:
  they are the host's, on every output at once.
- **The dropouts badge** sits in the top bar after the engine chip while `cutCycles` rose in
  the last minute, with the last minute's count ("5 dropouts"), which falls as each rise leaves its
  minute; its tooltip says the host held up the audio thread and gives the totals ("44 dropouts
  (234 ms) in 2 stalls since ear started").
- **A mark lasts across a change of ports.** A node's counters never step back while it
  lives, and a change of its ports keeps the node (`node.updated` with its new ports), so its counts
  and its mark go on. The values held for a node are kept when it is removed (until the connection
  closes), so a new node under the name, which comes with zeros, is a fall and its counts start
  fresh. Companions' entries are still forgotten when their list drops them, as their counters
  count per configuration.
- **In text, not colour alone.** Each mark's glyph is hidden from screen readers beside its words
  ("in the last minute: overran 1 time", "3 more in the last minute"); the badge's count is its
  text. Nothing shows without the feature: an ear without it sends no counters.

## Recent marks

`web/src/marks.ts` is the one rule both marks follow, companions' badges and the counters'
(`marks.test.ts`): each reads its counters from the graph, and `GraphMoves` keeps their last values
and rises. The mark is patchbay's `WarnMark`, its icon set's warning triangle in the warn tone
([its docs](https://github.com/mcurcio/patchbay/blob/v0.16.0/docs/components.md#state)): named by its words where it
stands alone (a box's counter mark, a companion badge), and hidden from screen readers where its words are already the
text beside it (the dropouts badge, the panel's companion list and the counters' asides).

- **A rise is a value above the one last held** for the same counter. The first value seen (a
  snapshot's, a new node's), a value that fell and a counter seen again after the graph dropped it
  are not; a reading may keep a dropped group's values instead (the node counters do,
  [above](#counters)), and then its return is judged against them. A closed connection forgets every value held, so the reconnect's snapshot is a first
  sighting: what was lost while the editor was away is in the totals, never marked as the last
  minute's.
- **The minute** is timed on the browser's monotonic clock (`performance.now()`, so a step of the
  wall clock never stretches or cuts it), from the message that brought the rise; a count of the
  last minute is the sum of the rises still in it. A box or the inspector redraws when a shown mark's
  minute ends or a count falls.
- **Noted before anything draws:** the moves are the graph store's first listeners, outside the
  reducer (which holds only what ear sent), so a box drawn for a new graph reads that graph's
  moves. *Why:* the canvas stays quiet when all is well and points at trouble while it happens; the
  totals are always in the tooltip and panel.

## Developing it

`scripts/dev.sh make web` builds it into `web/dist` (`--web-root web/dist` serves that build);
`make web-test` runs the typecheck, Vitest and the build. `npm run dev` (Vite, hot reload)
forwards `/rpc` to an ear on `localhost:7777`; `scripts/dev.sh`'s header shows how to publish its
port. Node.js comes from `web/.nvmrc` and the packages from `web/package-lock.json`.

The tests cover the reducer against every `test/protocol` fixture, the graph file's state and the
pane's logic (drafts, stale files, Save, refusals), the node panel's knobly box (`nodeText.ts`), the add-node
form (`addText.ts`), what the knobly boxes send (`sent.test.ts`), the reconnecting client with a fake socket,
the connection rules, levels and layout, `health.ts`, `companions.ts`, `counters.ts` and `marks.ts`, `wires.ts` (replaying the `snapshot` and `unknown-values` routes), `meters.ts` (a meter's words, and patchbay's scale pinned as stated here), the handles' rule (`connect.ts`'s `connectRule`, with a held route's refusal), the box's sizes against patchbay's exported geometry, its rows of readings included (`layout.test.ts`), what draws a type meter and its reading (`meters.ts`), and the tokens and the theme's first paint (`theme.test.ts`: every `var()` names a token, and `index.html` inlines patchbay's theme script), the shell's words (`shell.ts`: the pill's countdown, the engine and protocol chips, the facts), the first sizes against AppShell's bounds and `editor.css`'s queries against patchbay's (`sizes.ts`), the inspector's subject and Delete's requests (`selection.ts`), the drawer's words and when it opens (`drawer.ts`), the JSON settings form's parse (`settings.ts`), the wire's status words (`wires.ts`), tidy (`layout.ts`), the client's retry wait and the editor's connection view (`rpc.test.ts`, `editor.test.ts`), the requests in flight, the ghost wires and the ghost node (`requests.ts`), the inspector's "Connect to" choices (`connect.ts`'s `portTargets`), the toast store on patchbay's queue, a refusal's words and a node gone's drop count (`notices.ts`, replaying `errors.json`, `lifecycle.json` and `edits.json`), the session's `ask` on a fake socket (`editor.test.ts`), the palette's commands as patchbay's `CommandPalette` takes and ranks them, replaying the `lifecycle` and `unknown-values` fixtures (`palette.ts`), the key bindings as patchbay's `findShortcut` runs them (`keys.ts`), what the browser keeps, with throwing storage, bad values and the 30-day expiry (`prefs.ts`), placement hints and kept places (`layout.ts`), and which quick add a double-click or a dropped wire asks for (`connect.ts`'s `quickAddKind`). patchbay's modules import their own stylesheets, which Node cannot load, so `vite.config.ts` has Vitest inline the package (and blank its styles) for the tests that call its pure helpers. There is no browser test runner:
rendering is checked by eye. *Why:* a Playwright leg costs about 150 MB of browsers and a minute
or two a CI run, while the logic sits in the reducer, client and rules, which Vitest covers
against the same fixtures the server is tested with.

**The bundle.** The palette, the shortcuts, quick add and what the browser keeps grew the editor's script by 16.4 KB
(515.17 KB to 531.61 KB; 5.4 KB gzipped, 164.28 KB to 169.68 KB) and its styles by 2.0 KB (35.59 KB to 37.57 KB),
measured by the build before and after; the shell's design estimated under 15 KB (5 KB gzipped), so it is slightly
over. The whole shell, from tokens to this, grew the script from 486.58 KB to 531.61 KB (155.24 KB to 169.68 KB
gzipped) and the styles from 21.25 KB to 37.57 KB; the view's own fit, the segmented lifecycle bar and the theme
icon, the palette's and the narrow top bar's fixes, and then phones and touch, brought them to 533.15 KB (170.25 KB
gzipped) and 39.17 KB. No package was added for any of it. patchbay was the first: with the node box, wires,
meters and canvas tools on it, the build is 565.23 KB (181.55 KB gzipped) and 73.70 KB of styles, patchbay's own
stylesheets among them, and Vite warns that the script is over 500 KB. patchbay 0.8.0, whose stylesheets carry its
code editor and shell before the editor uses them, brought them to 565.36 KB (181.58 KB gzipped) and 78.17 KB. The
knobly boxes on its `CodeEditor` made them 569.24 KB (182.55 KB gzipped), with knobly's highlighter in its own
2.56 KB chunk, and 75.63 KB. The shell on its `AppShell`, with patchbay's `base.css`, made them 572.17 KB (183.34 KB
gzipped) and 77.12 KB. patchbay 0.9.0, with the inspector's one header row, made them 572.43 KB (183.43 KB gzipped)
and 77.94 KB. patchbay 0.10.0, whose stylesheets carry its new connecting, adding and diagnostics parts before the
editor uses them, made them 575.56 KB (184.36 KB gzipped) and 87.01 KB. Taking those parts (the diagnostics' list, the connect status
line, the empty canvas's hint, "Connect to", the ghost node and the palette at a point) made them 582.82 KB
(186.63 KB gzipped) and 86.74 KB. patchbay 0.11.0, with its slate `quiet` tone and empty-canvas slot, makes them 582.99 KB (186.70 KB gzipped) and 87.29 KB. patchbay 0.12.0, with its size tokens and the palette's keywords, makes them 583.53 KB (186.83 KB gzipped) and 88.52 KB. patchbay 0.13.0, whose own glyphs (the close, the theme switch's, the chevrons and the canvas tools') draw from its icon set on Lucide, makes them 588.60 KB (188.81 KB gzipped) and 88.59 KB; lucide-react comes in as patchbay's dependency, not ear's. Drawing the palette button's and the `ear.conf` toggle's icons from that set makes them 588.65 KB (188.80 KB gzipped) and 88.65 KB. patchbay 0.14.0, which draws every symbol from that set (the warning mark, the code boxes' severity marks), makes them 589.95 KB (189.21 KB gzipped) and 87.70 KB. The editor's later work (the type schemas' forms, gestures, status, actions and the card pick) brought them to 644.15 KB (205.75 KB gzipped) and 92.03 KB. patchbay 0.15.0, whose stylesheets carry its range controls, tables, logs and node box rows before the editor uses them, makes them 650.23 KB (207.74 KB gzipped) and 118.29 KB. Taking those parts (the type meters, the range controls, switches and steppers, the node box's callout and controls rows, the tables, the disclosures, the joined lifecycle bar, the event log and condition list, the entity links, relative times and section titles) made them 671.82 KB (213.42 KB gzipped) and 114.38 KB.

React Flow (`@xyflow/react`) was chosen over Rete.js (its own editor framework) and LiteGraph
(drawn on a canvas, which makes per-port meters custom work).
