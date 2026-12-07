---
name: control-port
description: How to talk to EAR's control port (7777, HTTP for the graph editor plus JSON-RPC 2.0 over WebSocket at /rpc), its flags, the Host and Origin rules, protocol 1 and its features (naming with node.setTitle and node.setLabel, lifecycle, counters, companions and node.companionsChanged, status with node.statusChanged, node.eventRaised and node.diagnostic, actions with node.invoke, logs with logs.subscribe, the Graph's ear-wide diagnostics with graph.diagnostic, and recovery with a recovering node's attempt, retryInMs and lastFailure and a failed node's waitsForStart), the lifecycle requests (node.start, node.stop, node.restart, node.disable, node.enable), node health and node.gone, the graphFile.* calls that read and replace ear.conf, rpc-call.mjs --until and --follow, write-behind and hand edits, how it runs on its own thread and reaches the graph through the graph file keeper and the gateway, per-client queues, levels, stopping, and the traps found while building it. Use when calling ear from a script, test or browser, when a request gets 403, file-changed, file-invalid or shared-definition, a socket closes with 1008 or a reset, levels never arrive, an edit is lost or not written, stop hangs, or when changing src/server/, src/control/ (rpc, commands, events, gateway, session), src/config/ or web/src/rpc.ts.
---

# EAR's control port

`ear` serves one TCP port (7777 by default): the graph editor's files over HTTP and JSON-RPC 2.0
over WebSocket at `/rpc`. The wire format (every method, notification, error code and the
Graph object) has one home: `docs/control-port.md` (protocol 1), with the fixtures in
`test/protocol/*.json` that the server's and the editor's tests both check. This skill is how
to use it and what bites.

## Flags

| Flag | Default | What |
|---|---|---|
| `--control-address` | `0.0.0.0` | the address to listen on |
| `--control-port` | `7777` | `0` takes any free port (tests); `ear` prints the bound one |
| `--web-root` | `<directory of ear>/web` | the editor's built files (the run image has `/opt/ear/web`; a local build serves `web/dist` with `--web-root web/dist` after `make web`) |
| `--allowed-host` | none | a DNS name the Host header may carry (repeatable) |

Once listening, `ear` prints `control listening on <address>:<port>`; wait for that line, never
for a time. A port it cannot bind exits 1 (`cannot listen on 0.0.0.0:7777: Address already in
use`).

## Talking to it

- **From a script:** `node scripts/rpc-call.mjs ws://127.0.0.1:7777/rpc graph.get` (Node 24's own
  WebSocket, no packages; the third argument is the params as JSON). It prints the result, or
  the error on standard error with exit 1. `--until '<node> <state>'` subscribes first and,
  after the reply, waits for the node's `node.state` with that state (`--timeout <s>`, 60 by
  default; 10 without `--until`): `node scripts/rpc-call.mjs $U --until 'porch running'
  node.start '{"name":"porch"}'`. Exit codes: 0 done, 1 an error reply, a `failed` node or a
  lost socket, 2 the state did not come in time, 3 bad arguments, 4 no answer in time (without
  `--until`). `--follow` (no `--until`) sends `graph.subscribe` (or the method given), prints
  its result and then every notification as one line `{"method","params"}` until interrupted or
  `--timeout`: `node scripts/rpc-call.mjs $U --follow | jq -c 'select(.method ==
  "node.eventRaised")'` watches a node's events, `node.statusChanged` its status. Inside the
  image: `scripts/dev.sh node scripts/rpc-call.mjs ...`.
- **From a browser:** `http://<host>:7777/`. In development, `EAR_DEV_PUBLISH=5173:5173
  scripts/dev.sh bash -c 'cd web && npm run dev -- --host 0.0.0.0'` serves the editor with hot
  reload and forwards `/rpc` to an `ear` on `localhost:7777` (run `ear` in the same container,
  or publish 7777 with `EAR_DEV_PUBLISH`).
- **From a C++ test:** `test/support/ws_client.hpp` (Boost.Beast): one HTTP request, or a
  WebSocket client whose every call waits for its own completion (its deadline only fails the
  test).
- Params are named only (positional params are -32602). `graph.subscribe` answers with the whole
  graph, then sends every change as a notification: list, then watch. `levels.subscribe` answers
  `{"windowsPerSecond": 30}` and then sends `levels` snapshots. A refused edit is -32000 with
  `data.code` (`unknown-port`, `stopping`, ...).

## The frame and the lifecycle (protocol 1)

- **The frame.** `graph.get` says `"protocol": 1` and its `features` list (the list, and what each adds: `docs/control-port.md#protocol-and-features`); an absent
  `protocol` is 0. Gate every method and request member on its feature, never on a -32601
  probe. Every enum is open: draw a value you do not know neutrally, never fail on it.
- **Health.** Each node of a snapshot, `node.added` and every `node.state` carries `state` (the
  colour: `starting`, `running`, `stopping`, `stopped`, `disabled`, `failed`), `phase` (the exact
  state, `added` ... `failed`), `since` (when the phase began, stamped by the gateway; a
  snapshot's is the one its phase had when the graph was read), `wanted` (`running`, `stopped`,
  `disabled`) and `blockLost`, plus `cause`, `waitingFor` and `reason` when there; a snapshot
  and `node.added` also `disabled: true`. A `node.state` is sent whenever any member changes and
  replaces them all (an absent one is absent now). After a removal: `node.stopped`
  (deprecated) then `node.gone`, both for a node the client already dropped at `node.removed`.
- **`node.start`, `node.stop`, `node.restart`** (`{"name"}`) edit nothing: they ride with the
  reads in the keeper's step, in request order with edits, reach `NodeHost` on the main loop
  and answer `{"applied": "start" | "stop" | "restart" | "retry" | "unchanged"}` after the
  `node.state` they cause in that turn. They work while `ear.conf` has errors, are forgotten at
  a restart of ear, and each writes an `action` record on standard output before the node
  records it causes (`node porch stop invoked`). Refusals: `node-disabled` (enable it first),
  `not-restartable` (`data.reason` `block-lost`, or `not-started` for a restart of a node still
  `added`), `unknown-node`, `stopping`.
- **`node.invoke {"name", "action", "args"?}`** (feature `actions`, `docs/control-port.md#actions`) runs one of the
  node's type actions: a trigger into its code (`{}` at once; `not-running` with `data.phase` unless it runs) or a call
  into a loop's state (`{}` when its handler did it, `action-failed` with its text, `restarted`, `action-timeout` after
  10 s). It rides the keeper's order like a verb, but the keeper never waits for a handler: the reply (a batch's too)
  is held on the main loop until the action answered, so a slow handler holds only that client's later requests. Each
  answer writes an `action` record. `gain`'s `reset-clip` trigger is the one built-in action; `types.get` lists each type's `actions`.
- **`node.disable`, `node.enable`** are edits of the node's own `disabled` line (`node white
  noise { disabled true; }`), written behind like any edit: `node.updated` with `applied`
  (`disable`, `enable`; `stored` for a change to a disabled node) and `disabled: true` when
  disabled, then the health. No `action` record: the `graph-file` record says it.
  `node.add` takes `"disabled": true`.
- **`node.setTitle {"name", "title"}`, `node.setLabel {"name", "port", "label"}`** (feature `naming`) edit the node's
  own `title` and `label <port>` lines; `null` clears. Any string is a title or label (they may repeat or be empty;
  only a control character ear.conf cannot hold is `invalid-text`); a label goes only on a port the node has now
  (`unknown-port`). Answered `{}` after `node.updated` with `applied` `unchanged` (`stored` when disabled) and the
  whole `title` and `labels`; no restart, no `node.state`. Nodes carry `title` and `labels` only when set; routes
  and requests keep naming the ids (`docs/control-port.md#titles-and-labels`).
- **`node.set`** (feature `node.set`) merges the settings it names into the node's (`null` removes a key) and answers
  `{"applied"}` at the commit; `dryRun: true` (feature `dryRun`) answers the same and changes nothing. A change of a
  node's ports (feature `reshape`) is `node.updated` with `ports`, `inputs` and `outputs`, never a replace; one that
  strands a route is `ports-in-use` unless the edit carries `dropRoutes: true`
  (`docs/control-port.md#nodeset-and-dry-runs`, `#changes-of-ports`).
- Every -32602 carries `data.pointer`, the JSON pointer its message names.
- **Type schemas** (feature `types`, `docs/control-port.md#type-schemas`): `types.get {"ifNoneMatch"?}` answers every
  type's schema (rows with `kind`, `required`, `change`, `shapes`, `default`/`defaultFrom`, ranges and text hints;
  `inputs`, `outputs`, `reconfigureMs`) and its `hash`, or `notModified` for the hash given. It is answered by the hub
  on the control thread from the encoding `main.cpp` makes at boot (`control::encodeTypeSchemas`), never through the
  keeper; the session stamps that hash on every Graph as `typeSchemaHash`. `invalid-settings` carries `data.detail`
  and, when the settings walk refused one key, `data.key`. `test/protocol/types.json` is the real ear's answer: a
  change to any type's rows regenerates it (the system test `types.get answers types.json's replies` says what
  differs).
- **Sound cards** (feature `sound-cards`, `docs/control-port.md#sound-cards`): `soundCards.get` (no params) answers
  `{alsa, cards}` read afresh from `/proc/asound` and `/dev/snd` on the `ear-cards` thread, never cached and never
  through the keeper; a read not answered in 2 s is `sound-cards-timeout` (a held USB driver lock), and requests
  made meanwhile share the read in flight. `node scripts/rpc-call.mjs ws://127.0.0.1:7777/rpc soundCards.get` lists
  the ids a `card` node takes. The system tests point it at a fake tree with the hidden `--sound-card-root <dir>`.
- **Logs** (feature `logs`, `docs/control-port.md#logs`): `logs.subscribe {"minLevel"?}` answers `{epoch, lines}`, the
  last 500 lines (256 KiB) of standard output's `log` records at that level or above, then `logs` notifications;
  `node scripts/rpc-call.mjs ws://127.0.0.1:7777/rpc --follow logs.subscribe '{"minLevel":"warn"}'` tails ear's
  warnings from a script. A slow client is never closed for logs: what left the ring before it read it is counted in
  `missed`. A new `epoch` means ear restarted. A second `logs.subscribe` replaces the first: it answers afresh with
  the whole ring at its new `minLevel`, and later `logs` follow at that level.
- **Ear-wide diagnostics** (feature `graph-diagnostics`, `docs/control-port.md#graph-diagnostics`): every Graph's
  `diagnostics` holds ear's own (`ear.main-loop-stalled` as one condition with its resume, `ear.data-loop-wedged`,
  `ear.graph-lost-cycles`, a node-less `ear.internal-error`, a gone node's leaked `ear.close-overdue`), each with the
  `severity` ear sets per code (`error` for the wedge alone, `warning` for the rest: a client tones by it and names no
  code), and each change comes to `graph.subscribe` sessions as `graph.diagnostic`.
- **Counters** (feature `counters`): the Graph carries the graph's `counters` (`cycles`, `cutCycles`,
  `stalls`, `lostMs`) and each node of a snapshot and `node.added` its own (`missedCycles`,
  `overruns`, `repositions`, `driverChanges`); `counters.changed` to `graph.subscribe` clients, at
  most once a second and only when one was lost, replaces those it names. CounterWatch
  (`src/core/counter_watch.cpp`) reads them at the main loop's 100 ms heartbeat; standard output
  says the same as `ear.graph-lost-cycles` and `ear.node-missed-cycles`
  (`docs/engine.md#reporting-the-counters`). To see a stall end to end: `kill -STOP` ear for half a
  second, then `kill -CONT`: one `ear.graph-lost-cycles` record carries every cycle it cut, if the host cut any (a GitHub
  runner runs the catch-up whole, and a stop while the data thread waits holds no cycle).
- **Companions** (feature `companions`, `docs/control-port.md#companions`): each node of a snapshot
  carries `companions`, its hidden helpers (`rec.writer` kind `sink` with `dropped`, `fpp.rtp`
  `rtp-receiver`, `desk.playback`/`desk.capture`, a source with `shortfall`), each with its inside
  `bank` and `ready`; `node.added` always `[]`. `node.companionsChanged {name, companions}` replaces
  the whole list: at once for an entry or a `ready` (after `configuring`, before the health a
  readiness allows, `[]` after the `node.state` that began a teardown; none for a stop or start),
  at most once a second for a counter. Two tellers feed it (NodeHost for structure and readiness,
  CounterWatch at the heartbeat for counters), and the gateway (`companionsChanged` in
  `src/control/gateway.cpp`) drops a list for a name no client holds (removed, not added again) and
  one equal to the last it sent for the node; `node.added` sets that to `[]`. A companion's counters run per configuration, so they
  never ride `counters`/`counters.changed`. The order rules are NodeHost's: the gateway only posts list and health in
  the order it hears them on the main loop, so it needs no ordering code of its own (the proofs are the session replay
  of `test/protocol/companions.json` and `test/system/control_port_test.cpp`). A companion is never a node: a route
  naming one (`rec.writer`) names no node (no node's name has a `.`) and is refused, and levels never carry one. A counter
  reaching the wire is not proved end to end (no system test can make a file node's sink drop: `docs/testing.md`).
  The editor (`web/src/companions.ts`, `docs/editor.md#companions`) marks a rise only against what it held, and
  forgets everything held when its connection closes. To see a list:
  `node scripts/rpc-call.mjs ws://127.0.0.1:7777/rpc graph.get` and read each node's `companions`.

## The graph file over the port

Every edit is an edit of `ear.conf` (knobly), the one source of the wanted graph
(`docs/graph-file.md`; the wire is `docs/control-port.md`):

- `graphFile.get` and `graphFile.subscribe` answer with the GraphFile: `version` (opaque),
  `text`, `diagnostics`, `running` (the version the graph runs), `refusal`, `pendingRestart` and
  `writeFailed`. A subscriber then gets every `graphFile.changed` (GraphFile plus `cause`:
  `edit`, `disk` or `write`, and `droppedEdits` with `disk`).
- `graphFile.set {"text", "version"}` replaces the whole text. `version` must be the current one
  (HTTP's `If-Match` pattern), else `file-changed`: get the file again and redo the change on its
  text. A text with errors is `invalid-text` with `data.diagnostics`; a text the graph refuses
  gets the graph's code. Its `{}` comes once the graph runs the text. Sending the same text is
  `{}` and changes nothing.
- `node.*` and `route.*` keep their params but edit at the source: a value from `@set` or a
  snippet changes where it is defined, so every node using it changes. An edit that must change
  or remove a line that also makes other nodes or routes is `shared-definition` with
  `data.line` and `data.column`; send a `graphFile.set` instead. While the file has errors every
  `node.*` and `route.*` edit is `file-invalid`; only `graphFile.set` (or a hand edit) fixes it.
  A port change (a card's channel count) replaces the node: its routes and the node are removed
  and added again; there is no `ports-changed`.
- **A person edits knobly; JSON is the machine API.** With the feature `node-text` the GraphFile
  carries `nodeTexts` (`{name, start, end, shared?}`: where each node's statement is in `text`,
  owned comments included; absent while the file has errors), and `node.setText {"name", "text",
  "version"}` replaces that node's own statement with `text`, every other byte of the file kept,
  written with the file's own line ending; the statement must end where `text` ends (a `{` left
  open is `ear/not-one-node` at its end, never read into what follows).
  The candidate is read whole by the file's reader, so `@set` and `@snippet` apply; `invalid-text`
  places its diagnostics in `text` (`ear/not-one-node`, `ear/node-renamed`: a rename is made in the
  pane, with its routes). Checks: `stopping`, `file-changed` (strict, as `graphFile.set`),
  `file-invalid`, `unknown-node`, `shared-definition` (a node whose statement is a snippet's), then
  the text's. `node.addText {"text", "version"}` appends a new node's statement as `node.add`
  appends (knobly parses it alone first, then the file reads it in context; `ear/not-one-node`, the
  graph's `duplicate-node`). `node.add` and `node.update` stay for scripts
  (`docs/control-port.md#a-nodes-own-text`).
- Order: `graphFile.changed` first, then the node and route events it causes, then the reply. A
  refused edit announces nothing; only its reply carries the code.
- **Handling `file-changed`:** another client, or a hand edit, changed the file since your
  `version`. Never resend the same text with the new version blindly (that overwrites their
  change); take the new text, apply your change to it, and send that. The editor's pane keeps
  the person's draft and says the file changed, with a reload (VS Code's "file changed on
  disk").
- **Whole texts:** each change sends the whole text, comments included, to every
  `graphFile.subscribe` client; there is no diff. A comment is seen by everyone who can reach
  the port, so never put a secret in `ear.conf`. A client's 256-message queue now holds whole
  texts, so a slow subscriber is closed with 1008 sooner. A message is at most 64 KiB, so a
  text over about 64 KiB cannot be sent with `graphFile.set` (ear reads up to 1 MiB from disk).
- **Write-behind:** the reply comes when the graph runs the edit; `ear.conf` is written after,
  when the keeper's thread has nothing waiting, so quick edits share one write (no timer) and an
  edit can wait a few milliseconds behind a write. `graph-file written <version>` on standard
  output says when it landed; a failed write sets `writeFailed` (cause `write`) and is retried
  after the next accepted change. Unwritten edits are lost if ear crashes.

## Who may connect

No login yet: anyone who reaches the port can edit the graph. Two checks keep browsers on other
sites out (`src/server/request_rules.hpp`, `hostAllowed` and `originAllowed`):

- **Host.** Every request's Host name must be an IP literal (IPv4, or IPv6 in brackets),
  `localhost`, or a name given with `--allowed-host` (case-insensitive); else 403, and `/rpc`
  is not upgraded. A missing Host is refused. This stops DNS rebinding: a name the operator did
  not give cannot reach the port. So reaching EAR as `http://ear.example:7777/` needs
  `--allowed-host ear.example`.
- **Origin.** A WebSocket upgrade with an Origin is accepted only when the Origin's host[:port]
  equals the Host header; no Origin (scripts, tests) is accepted. Another site's page gets 403.
- Files: GET and HEAD under the web root (`/` and a trailing `/` are `index.html`), a `..`
  segment never leaves it, 404 for a missing file, 405 for other methods. A WebSocket message or
  HTTP body is at most 64 KiB.

## How it runs

The maintainer (2026-10-30): "The control port shouldn't run in the PipeWire context, because it
will not be real time". So:

- `ControlThread` (`src/server/control_thread.cpp`) is one `io_context` on one thread; all of
  the port's sockets, sessions, JSON-RPC and queues run there, never on PipeWire's threads.
- The port holds no graph state. Its only handle on the graph is `GraphGateway`;
  `MainLoopGateway` (`src/control/gateway.cpp`) sends each message's commands whole to the graph
  file keeper (`GraphRequests`, `src/config/`), which runs on its own thread, and posts the
  replies, file changes and events back from the main loop to the control thread in one ordered
  stream. So a change's notification always comes before the statuses it causes, and a
  subscriber gets no event from before its snapshot.
- Read ahead, run in order: each message is read as it arrives into the session's FIFO
  (`ControlSession`, 16 with the running one; at 16 the socket is not read until one is answered),
  and its messages run one at a time, each answered before the next runs; a closed session still
  runs what it queued, replies dropped. A batch runs in order, each request as its own step through the keeper (an edit is
  judged and committed before the next is taken); consecutive reads are answered in one
  main-loop turn, and the reply comes in the turn of the batch's last step. A batch is not
  atomic: a refused edit does not undo the ones before it. Put subscribes last so their
  snapshots include the batch's edits.
- At most 256 responses and notifications wait per client. One more closes it with WebSocket
  code 1008; the client reconnects and subscribes again (the editor does, after 1 s doubling to
  30 s). The editor's `rpc.ts` sends a gesture's ticks with `notify()`, no id; its `gesture.ts`
  keeps each held gesture's id across the reconnect and ends it from the new socket
  (`docs/editor.md#gestures-in-the-editor`).
- Levels never queue. The realtime thread rings the level bell (an eventfd) once per window;
  the control thread reads `latestLevels()`, encodes once and gives each levels subscriber the
  newest snapshot, replacing one not yet written (each is complete, so nothing is lost).
- The logs and the ear-wide diagnostics cross beside the gateway (`docs/architecture.md#the-feed-beside-the-gateway`):
  `StatusLog` tells `ControlFeed` (`src/control/control_feed.cpp`) each record from whatever thread wrote it, the feed
  keeps the ring and the entries and rings `FeedBell` (an eventfd), and the control thread drains it: each logs
  session's `logs` from its cursor into a slot of its own (one waiting at a time, at most one drain per 33 ms), each
  changed entry as `graph.diagnostic`. So they arrive while the main loop is stalled, and are not ordered with the
  graph's events.
- Sockets set `TCP_NODELAY`: messages are small and wanted now, and Nagle's wait behind a
  delayed acknowledgement cost tens of milliseconds a message on loopback.
- No connection timers: a connection stays until its peer or `stop()` ends it (the maintainer: "It's all event
  driven"); the control thread's timers are `soundCards.get`'s 2 s bound and the logs' 33 ms pace.

## Stopping

On SIGINT or SIGTERM, `ear` closes the graph to edits first and tells the keeper to stop: from
then on every edit, including one already queued, gets -32000 `stopping`, while `graph.get` and
`graphFile.get` still answer and node events (`stopping`, `stopped`) still arrive. When every
node has stopped (files finished), `ControlPort::stop` closes every client with 1001 and returns
only once every close handshake has ended; then the control thread stops and the engine quits.
Last, the keeper's thread writes the last accepted version if it was not written; a failure is
printed (`graph-file write-failed <detail>`) and reaches no client. Then `ear: stopped` (an `exit`
record, status 0) says the stop is done; a script waiting on ear's exit judges the stop by it
(`docs/architecture.md#stop-sigint-or-sigterm`).

## Traps

- **A socket closed with the client's data unread sends a TCP reset.** The client then sees
  `Connection reset by peer` instead of the 1001 close. Beast's `async_close` writes the close
  frame, reads until the client's close reply (discarding what it sent meanwhile), and only then
  closes; `stop()` waits for every one of those handlers. Cost: a client that never answers the
  close holds `stop()` and `ear`'s exit until it goes (Beast's usual remedy, a close timeout, is
  the maintainer's call).
- **A client must keep reading while `ear` stops,** or its close reply never comes (above). The
  tests' clients read until closed (`Ear::stop(rpc)` in `test/system/control_port_test.cpp`).
- **Parallel tests and port 7777.** Every test that starts `out/ear` passes `--control-port 0`
  (and reads the bound port from the `control listening on` line); two on 7777 collide under
  `ctest --parallel`.
- **The level bell and a port with no levels subscriber.** The bell is rung at most once per
  window from the realtime side alone (`port_blocks.cpp`, `rungFor`). An earlier flag cleared by
  the reader went silent for good when the control thread answered a ring without reading levels
  (nobody subscribed), so the flag is gone (`docs/engine.md#levels`).
- **The editor's dev proxy** sends Host `localhost:7777` (`changeOrigin` in
  `web/vite.config.ts`), which the Host rule accepts.
- **Including the server headers:** no Boost type is in a public header of `ear_server`; Beast
  and Asio are PRIVATE to it.
- **Hand edits drop unwritten edits.** Whenever `ear.conf` on disk differs from what ear last
  read or wrote, ear reloads it, and editor edits accepted but not yet written are dropped
  (`graphFile.changed` cause `disk` with `droppedEdits`, and `graph-file dropped <n> edits`).
  If the graph then refuses the hand text, it keeps playing what it ran, including the dropped
  edit, and `running` names a version no file holds.
- **Editors that save in place (truncate, then write)** change the file before they finish. If
  ear reads it or writes in that moment, it sees an empty or partial file, counts that as a hand
  edit (dropping unwritten edits early) and may show errors until the editor's close event
  reloads the whole text. Editors that write a new file and rename it over `ear.conf` are seen
  once, whole.
- **In-place and mmap writers fire no event ear watches until they close.** ear watches
  close-after-write, renames, creates and deletes in the folder, not each write: a program that
  writes through `mmap`, or writes in place and keeps the file open, is not seen until it closes
  the file, and meanwhile ear's own write of unwritten edits can collide with it.
- **A raced reader can see ear's text for an instant.** A write swaps ear's text in
  (`renameat2(RENAME_EXCHANGE)`) and then compares what it replaced; if a hand save landed in
  between, it swaps the hand text back. A reader in that window sees ear's text. On a filesystem
  that refuses the swap (NFS) ear compares first and then renames: no early text, but a hand edit
  or delete landing in between is lost (`docs/graph-file.md#file-safety`).
- **`ear.conf` is never followed through a symlink** (`ear/unreadable-file`), and nothing is
  written while it is unreadable. `@include` is refused (`ear/include-unsupported`).
- **The watch event for ear's own write announces nothing**: the disk check compares content,
  so a test waits for `graph-file written <version>`, never for a quiet period.

## Tests

- `ear_server_tests` (`src/server/tests/control_port_test.cpp`): real sockets on
  `127.0.0.1:0`, a thread-backed fake main loop and a fake gateway: files, Host and Origin,
  round trips, two clients, the 1008 bound, a client that resets mid-write, stop with 1001.
- `ear_control_tests`: the envelope, commands, events, gateway and sessions, all pure, against
  `test/protocol` (`graph-file.json` for the graph file, `node-text.json` for `node.setText`, `naming.json` for titles
  and labels).
- `ear_config_tests`: the keeper stepped by hand on one thread over a real folder, both
  hand-edit collisions included; its thread with inotify.
- `ear_system_tests` (`test/system/control_port_test.cpp`, `graph_file_test.cpp`): the real
  `out/ear`, end to end, edits written back and hand edits winning; `node-text.json`'s requests
  are sent to the real ear and its replies must be the fixture's.
- `scripts/image-smoke.sh`: the run image serves `/`, answers `types.get` for the hash `graph.get` names, and answers `graph.get` and
  `graphFile.get`.
- `web/` vitest: the editor's client and reducer against the same fixtures.
