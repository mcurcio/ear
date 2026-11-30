# Control-port additions: AirPlay status, sound cards, logs

Status: designed, and approved by the owner (2026-11-29, W2) with every decision in section 4; the first two of its
three additions are built. Read against `origin/master` at 5efe467f07 (the 5.1.0 release). Three things reached only standard
output, and the owner chose (2026-11-29) to put them on the control port:

1. **Logs and ear-wide warnings**: every `log` record (a program's lines such as shairport-sync's, a library's such as
   sendspin-cpp's on captured standard error, PipeWire's and alsa-lib's, a type's own) and the diagnostics that no
   held node carries ([output-records.md](../output-records.md#diagnostic)'s second table, and a gone node's leak).
2. **AirPlay's notes** as status fields and events in the `airplay` type's schema, as `sendspin`'s are: built, and in
   the library docs ([node-types.md](../node-types.md#airplays-status-and-events)).
3. **A list of the sound cards ear can see**, so a client can offer the `card` node's `card` setting as a pick: built,
   and in the library docs ([control-port.md](../control-port.md#sound-cards), [editor.md](../editor.md#the-card-pick)).

Each is its own feature, its own commit and its own pull request; each changes the wire in one commit with its
description and fixtures ([control-port.md](../control-port.md#changing-the-wire)). None moves `protocol`: all are
additive ([control-port.md](../control-port.md#protocol-and-features)). They are built in this order (decided):
AirPlay first (built), then sound cards (built), then logs and the ear-wide diagnostics.

[U] = unverified, with the check that settles it. **Qn** = one of the owner's decisions (section 4), cited where the
design rests on it.

## 1. The owner's words that bind it

| # | The owner's words or decision | Date | What it means here |
|---|---|---|---|
| W1 | Logs, ear-wide warnings, AirPlay's status and a sound-card list go on the control port (the brief's wording, not a quote) | 2026-11-29 | This page |
| W2 | Approved this design, taking the recommended option of every question put to the owner (Q1 to Q14) | 2026-11-29 | Section 4 records each as decided |
| R9 | "Nodes should not have direct access to stdout or stderr. The core framework should expose the necessary primitives for events, diagnostics, and logging. …" | 2026-11-07 | Built; the wire's log stream is the framework's, never a node's own (section 2.4) |
| — | "the control port shouldn't run in the PipeWire context, because it will not be real time" | | Nothing here runs on the data loop; the logs and ear-wide diagnostics cross to the control thread without the main loop (section 2.4) |
| M5 | Patchbay draws what the editor needs; ear waits for the release that has it | 2026-11-29 | The log view and the condition list are requests to patchbay (section 3) |

## 2. Logs and ear-wide diagnostics

### 2.1 Features and their wire

Two features, so a client can take either alone (Q5); logs are a stream a session opts into (Q1), which never closes a slow client (Q4):

- **`logs`**: the method `logs.subscribe` and the notification `logs`.
- **`graph-diagnostics`**: the Graph's `diagnostics` and the notification `graph.diagnostic`.

| Method | Params | Result | Refusals |
|---|---|---|---|
| `logs.subscribe` | `{"minLevel"?}` (feature `logs`): `debug`, `info` (the default), `warn` or `error` | `{"epoch", "lines", "missed"?}`; then `logs` notifications | none (an unknown level is -32602 with its pointer) |

| Notification | Params | When |
|---|---|---|
| `logs` | `{"lines", "missed"?}` | New lines at or above the session's `minLevel`; at most one waiting per session ([2.3](#23-bounds-and-rates)) |
| `graph.diagnostic` | one entry, as a node diagnostic's but with no `name`: `{"code", "subject", "active", "count", "t", "msg", the code's fields, "detail", "node"?}` | ear-wide diagnostic told, to `graph.subscribe` sessions |

**A line** is the `log` record standard output writes, field for field
([output-records.md](../output-records.md#log)), without the envelope (`v`, standard output's `seq`, `kind`) and
`msg`, and with the wire's own `seq`:

| Member | Always | What |
|---|---|---|
| `seq` | yes | Counts from 1 per run of ear (per `epoch`), one per line kept, so a client tells a line it already holds |
| `t` | yes | When the line was written, UTC to the microsecond (the record's `t`) |
| `level` | yes | `debug`, `info`, `warn`, `error`; open: a client draws a level it does not know as `info` |
| `source` | yes | `stdout`, `stderr`, `pipewire`, `alsa-lib`, `ear`, a type's name, a program's name; an open set |
| `topic` | when set | A library's sub-source (`spa.alsa`), a log code, a program's `stdout`/`stderr` |
| `node` | when attributed | The node it is attributed to; absent: unattributed (the record's `unattributed: true`) |
| `text` | yes | The text, at most 4096 bytes, never interpreted: it may hold a library's escape codes (`\u001b[1m`), which a client shows as text |
| `cut` | when cut | The text was longer than its bound |
| `heldBack` | after a flood | Lines of this node or source the pace held back just before this one ([output-records.md](../output-records.md#log)) |

`epoch` is 16 hex digits, random per run of ear: a client that reconnects to the same run drops the lines it holds by
`seq`, and one that sees a new epoch knows ear restarted. `missed` counts lines this session was due and never got,
because they left the ring before it could take them ([2.3](#23-bounds-and-rates)).

```json
{"jsonrpc":"2.0","id":4,"method":"logs.subscribe","params":{"minLevel":"info"}}
{"jsonrpc":"2.0","id":4,"result":{"epoch":"3f9c0a71d2e4b856","lines":[
  {"seq":41,"t":"2026-11-29T10:00:01.204411Z","level":"error","source":"pipewire","topic":"spa.alsa","text":"'hw:CARD=D24Ao,DEV=0': playback open failed: No such device"},
  {"seq":42,"t":"2026-11-29T10:00:02.000120Z","level":"warn","source":"shairport-sync","topic":"stderr","node":"kitchen","text":"warning: could not set realtime priority"}]}}
{"jsonrpc":"2.0","method":"logs","params":{"lines":[
  {"seq":43,"t":"2026-11-29T10:00:05.511002Z","level":"warn","source":"stderr","text":"W sendspin.client: time skew","heldBack":9}]}}
{"jsonrpc":"2.0","method":"logs","params":{"lines":[],"missed":180}}
```

**ear-wide diagnostics** (Q6, Q7). The Graph gains `diagnostics` (feature `graph-diagnostics`): ear's own
diagnostics that no held node carries, kept per code and subject for the run, as a node's are
([control-port.md](../control-port.md#node-diagnostics)), and `graph.diagnostic` replaces the entry of the same code
and subject or appends it. `[]` when there are none.

| Code | Kind on the wire | Subject | Fields | From standard output's |
|---|---|---|---|---|
| `ear.main-loop-stalled` | condition: `active: true` at the stall, `false` once the heartbeat came back (Q6) | `""` | `ms` (the stall's age at the look, then the gap), `in`? | `ear.main-loop-stalled`, ended by `ear.main-loop-resumed` |
| `ear.data-loop-wedged` | condition that never ends: `active: true` until ear restarts (Q6) | `""` | `ms` | `ear.data-loop-wedged` |
| `ear.graph-lost-cycles` | observation; `count` the records | `""` | `cycles`, `stalls`, `ms`, `totalCycles` (the last record's) | `ear.graph-lost-cycles` |
| `ear.internal-error` | observation; with `fatal`, the process ends after it and the client may never get it | the callback | `callback`, `fatal`? | `ear.internal-error` without a node |
| `ear.close-overdue` | condition: `active: true` while a configuration of a node the wire no longer holds (removed, or superseded by a newer node of its name) is leaked, `false` once it closed late (Q6, Q7) | the node's name | `node` (the name it had), `ms` at its end | `ear.close-overdue`, ended by `ear.close-late` of a gone or superseded node |

A held node's `ear.close-overdue` and `ear.close-late` stay its own, as built; the table's last row is only what
the wire drops today (`hearsSuperseded` is false for the gateway). `ear.node-missed-cycles` stays on standard output
only, as built: the node's `counters` say it.

```json
{"jsonrpc":"2.0","method":"graph.diagnostic","params":{"code":"ear.main-loop-stalled","subject":"","active":true,"count":3,"t":"2026-11-29T10:02:11.120400Z","msg":"ear.main-loop-stalled: no main-loop heartbeat for 612 ms, in pw_filter_destroy desk","ms":612,"in":"pw_filter_destroy desk","detail":"no main-loop heartbeat for 612 ms, in pw_filter_destroy desk"}}
{"jsonrpc":"2.0","method":"graph.diagnostic","params":{"code":"ear.main-loop-stalled","subject":"","active":false,"count":3,"t":"2026-11-29T10:02:12.950112Z","msg":"ear.main-loop-resumed: the main-loop heartbeat came back after a gap of 1840 ms","ms":1840,"detail":"the main-loop heartbeat came back after a gap of 1840 ms"}}
{"jsonrpc":"2.0","method":"graph.diagnostic","params":{"code":"ear.close-overdue","subject":"porch","node":"porch","active":true,"count":1,"t":"2026-11-29T10:05:00.004000Z","msg":"node porch ear.close-overdue: 1 loop still up","detail":"1 loop still up"}}
```

### 2.2 Order, and a client without the features

- **Not ordered with the graph's events.** Logs were never ordered with notes and states
  ([writing-a-node-type.md](../writing-a-node-type.md#the-node-handle)), and the watchdog's records are written
  precisely while the main loop cannot run; so both cross to the control thread beside the gateway, not through it
  (D3). A `graph.diagnostic` may come before or after the node events of the same moment. *List, then watch* holds:
  a `graph.subscribe` snapshot's `diagnostics` is the kept list as the control thread sends the snapshot, and every
  later change follows it; `logs.subscribe`'s `lines` is the ring at its answer, and every later line follows it.
- **Batches.** `logs.subscribe` is answered on the control thread, as `levels.subscribe` is; in a batch it answers in
  the batch's order with the rest.
- **A client without `logs`** never calls `logs.subscribe` and gets no `logs`. **A client without
  `graph-diagnostics`** ignores the Graph's `diagnostics` (an unknown member) and `graph.diagnostic` (an unknown
  notification), as every client already must (`test/protocol/unknown-values.json`); a protocol 0 client the same.
  The codes are open: a code a client does not know is drawn by its `msg`, badged while `active`.
- `protocol` stays 1.

### 2.3 Bounds and rates

| What | Bound | Policy |
|---|---|---|
| Which lines | exactly the `log` records standard output writes, after its pace (Q3) | the pace stays one: per node, or per source when unattributed, 32 at once, then one a second, a flood's next line carrying `heldBack` |
| A line's text | 4096 bytes (a program's line 1024, the engine's ring 1024), as standard output's | cut and marked `cut` before either sees it |
| The ring | the last **500 lines and at most 256 KiB** of text (Q2), one ring for every session | the oldest line leaves first; it is what a new subscriber's `lines` holds, and what every session's cursor reads from |
| A session's `logs` | at most one waiting in its queue, as `levels` | while one waits unwritten, new lines wait in the ring behind the session's cursor; once it is written, the next takes up to 128 lines and 64 KiB from the cursor |
| How often | at most 30 `logs` a second per session, the control thread draining the ring on a bell, at most once per 33 ms | |
| A slow session | never closed for logs | a line that leaves the ring before the session's cursor reached it is counted in the next `logs`' `missed`; the 256-message bound ([control-port.md](../control-port.md#per-client-limits-and-stopping)) never counts more than one `logs` |
| `minLevel` | per session, given once at `logs.subscribe` | lines below it are never sent to that session and never counted as missed |
| `graph.diagnostic` | one per told entry; the tellers already pace them (lost cycles at most one a second, a stall once, a wedge once) | rides the session's ordinary queue, as `node.diagnostic` |
| The kept list | one entry per code and subject for the run; a gone node's leak per name | at most one entry per gone node name, so bounded by the names ear held |

Throughput with every bound full: the pace lets through about (nodes + sources) lines a second after their bursts; at
128 lines a message and 30 messages a second a session takes 3,840 lines a second, so `missed` stays 0 on any graph
ear runs today. *Why a ring and a cursor, not a queue per session:* one copy of each line for every session, the
newcomer's history and a slow reader's backlog are the same thing, and a log flood can never close a client.

**Security.** Logs carry what peers and libraries say (server names, URLs, a sender's device name). Port 7777 has no
login and already hands out `ear.conf` whole; a log line holds nothing a client cannot already reach, but anyone on
the network now reads ear's logs as `kubectl logs` does. Accepted with the design (W2): the port's login is its
own unbuilt work ([architecture.md](../architecture.md#not-built-yet)).

### 2.4 Where it lives

```
 any thread: capture thread, NodeHost (a handle's log), the engine log's drain, the watchdog, the boundary, CounterWatch
        |                                   (each already calls StatusLog)
        v
 StatusLog (ear_control): pace, encode, offer to standard output  --tells-->  ControlFeed (ear_control)
                                                                               ring of lines + kept ear-wide list,
                                                                               under its own short mutex; rings FeedWake
                                                                                     |
                                                       FeedBell (ear_server, an eventfd as LevelBell) wakes
                                                                                     v
                                              control thread: ControlHub drains: logs per session, graph.diagnostic
```

- **D1. StatusLog is where the two streams already meet, so it tells them.** Every `log` entry and every node-less
  diagnostic reaches `StatusLog` today, from whatever thread wrote it (`src/main.cpp`'s capture callback, the engine
  log's drain, `NodeHost::subscribeLog`, the watchdog's lambdas, `RecordThenEnd`, `CounterWatch`,
  `subscribeEngineDiagnostics`). It gains two listener interfaces, declared in `ear_control` beside it:
  `LogLineListener::logged(const LogLine&)` (the entry as paced, with its `heldBack`, its `t` and its cut text) and
  `GraphDiagnosticListener::diagnosed(const GraphDiagnosticNote&)` (code, fields, detail and `msg` as the record
  writes them, and which wire entry it opens or ends). It tells them under its lock, after it encodes the record and
  whether or not standard output's queue took it (the wire is not that queue). *Why here:* one pace for both, so the
  wire's lines are standard output's line for line, and one home for each diagnostic's sentence (status_log.cpp's),
  never a second copy of the words. The alternative, a pace of its own in front of both sinks, moves the same code
  out of StatusLog for no gain.
- **D2. `ControlFeed` (`ear_control`)** implements both listeners. It holds the ring (500 lines, 256 KiB), the
  wire's `seq` and `epoch`, and the kept list of ear-wide entries (folding a stall's end into its condition), under
  one mutex that nothing holds while it calls out. It never blocks: its call into `FeedWake::ring()` writes an eventfd.
  Lock order: StatusLog's lock, then the feed's; the feed never calls StatusLog.
- **D3. It crosses beside the gateway, not through it.** `MainLoopGateway` is the one crossing between the main loop
  and the control thread ([architecture.md](../architecture.md#packages)); this stream does not start on the main
  loop (the capture thread, the watchdog, a node's loop) and must reach clients while the main loop is stalled, which
  is when `ear.main-loop-stalled` matters. So it is a second, any-thread crossing into the control thread, as levels
  are (a lock-free window and `LevelBell`): `FeedWake` is declared in `ear_control` (its consumer is the feed), and
  `ear_server` implements it as `FeedBell`, an eventfd the control thread watches. The architecture page's sentence
  "the one crossing" becomes "the one crossing for the graph's ordered stream".
- **D4. `ControlHub` (`ear_control`, control thread)** answers `logs.subscribe` from the feed (filtered by
  `minLevel`), keeps each logs session's cursor, and on the bell drains: for each logs session whose `logs` slot is
  free, one `logs` from its cursor; for `graph.subscribe` sessions, one `graph.diagnostic` per changed entry. It
  splices the kept list into every Graph it sends as `diagnostics`, as it already splices `typeSchemaHash`.
  `Outbox` gains `sendLogs(Message)`, a slot like `sendLevels` that holds one (`ear_server`'s transport writes it
  between queued messages).
- **Packages.** No new package and no new dependency: `ear_control` gains the feed and two listener interfaces,
  `ear_server` the bell, `main.cpp` the wiring (`log.subscribeLines(feed)`, `log.subscribeGraphDiagnostics(feed)`,
  the bell into the port). `ear_core`, `ear_output` and `ear_pipewire` change nothing. Nothing touches the data loop:
  the engine log's ring already drains on the capture thread.
- **Stopping.** The feed lives until after `port->stop()`; lines written after the port closed (the engine's
  teardown) reach standard output only. At a stop a session still drains what the ring holds until it is closed with
  1001.

### 2.5 Tests

- **`ear_control_tests`**: `status_log_test` holds every told line to its record field for field, a flood's
  `heldBack` on the same line in both, a line told when standard output's queue was full; the stall and resume pair
  folded into one entry, a wedge that never ends, a gone node's overdue and late, an observation's `count`;
  `ControlFeed`'s ring evicting by lines and by bytes, `seq` without gaps, `missed` exact for a cursor the ring
  overtook; `ControlHub` answering `logs.subscribe` with the ring, filtering by `minLevel`, holding one `logs` per
  session and taking up to 128 lines and 64 KiB, and splicing `diagnostics` into `graph.get` and `graph.subscribe`
  with only later changes after the snapshot; the encoders against the fixtures.
- **`ear_server_tests`**: "A slow client under a log flood", the shape of
  [testing.md](../testing.md#the-client-queue-under-status)'s test: a fake feed tells 1,000 lines a second for 10 s;
  a client with a 4 KiB window reading one message every 20 ms is never closed, every line it got is in `seq` order,
  and its lines plus its `missed` sum to the lines told at or above its `minLevel`.
- **Fixtures**: `test/protocol/logs.json` (a subscribe answered with the ring, a `minLevel` of `warn`, a batch of
  lines, a flood's `heldBack`, a `missed` after the ring overtook a cursor, an unknown level kept), and
  `test/protocol/graph-diagnostics.json` (a snapshot with a wedge, a stall opened and ended, lost cycles twice, a gone
  node's leak opened and ended, an unknown code drawn by its `msg`); `unknown-values.json` gains an unknown level and
  an unknown ear-wide code. The editor's vitest replays both.
- **`ear_system_tests`**: a `card` node on a card the host lacks writes PipeWire's `spa.alsa` error; the same text
  arrives as a `logs` line to a client that subscribed first and in the `lines` of one that subscribes after; the
  counters test's stall (the whole of ear held with SIGSTOP, `counters_test.cpp`) reaches `graph.diagnostic`
  `ear.graph-lost-cycles` whose `totalCycles` equals the Graph's `cutCycles`, and a later `graph.get` carries it.
  The watchdog's pair is proven in `ear_control_tests` with a fake watchdog: a real main-loop stall of the running
  binary, without stopping the watchdog thread too, has no inducer yet [U: a test seam that blocks the main loop on
  purpose, as [a fault on purpose](../testing.md#a-fault-on-purpose) throws on purpose].

## 3. The editor

Drawn with patchbay, whose model wins (2026-11-26, [editor.md](../editor.md#what-patchbay-draws)). The ear-wide diagnostics show as a patchbay
`Banner` above the canvas while a condition is active (an error's tone for a wedged data loop, saying ear must
restart; a warning's for a stalled main loop or a leaked configuration) and as a list in the inspector when nothing is
selected; logs, ear-wide diagnostics and node events together fill a log view in the drawer, filtered by level, node
and source, newest last, following the tail. patchbay 0.14.0 has `Banner`, `Select`, `KeyValue`, `Badge` and
`StatusWords`, but no log view and no condition list: an `EventLog` (a virtualised list of timestamped lines with a
level's tone, follow-tail and filters) and a `ConditionList` (active and settled conditions with counts) are requests
to patchbay's maintainer, as the type meters were (M5), and the editor's log view waits for that release; the banner
does not.

## 4. Decisions

The owner's (2026-11-29, W2): each question with the option taken, why, and the options rejected.

**Q1. Are logs opt-in per session?** Decided: `logs.subscribe {minLevel?}`, a stream of its own as levels are. Rejected:
(b) logs ride `graph.subscribe`; (c) `graph.subscribe` takes `{"logs": "warn"}`. *Why:* scripts that follow the graph
(`rpc-call.mjs --follow`) and tests do not get a flood; logs need their own slot so a flood never closes a client, which
only a stream of its own can have; and the editor already opens levels the same way.

**Q2. How many recent lines does ear keep for a new subscriber?** Decided: 500 lines, 256 KiB. Rejected: (a) 200 lines,
64 KiB; (c) 2,000 lines, 1 MiB. *Why:* enough for a boot's lines and a few minutes of a quiet graph, so an editor
opened after a failure sees why; 256 KiB is noise beside the engine; `kubectl logs` keeps the whole history anyway.

**Q3. Which lines go on the wire?** Decided: exactly what standard output writes, after its pace. Rejected: (b) every
line before the pace, with the wire's own bound; (c) only lines attributed to a node. *Why:* one pace, one truth: the
wire and `kubectl logs` agree line for line, a flooding library is held back on both, and `heldBack` says so; (c) would
drop PipeWire's and the libraries' lines, which say why a card or a sendspin node failed.

**Q4. A slow client and a full ring?** Decided: the client misses lines, counted in `missed`, never closed. Rejected:
(b) logs queue like any notification and a slow client is closed with 1008; (c) ear holds lines per session up to a
bound, then drops the session's oldest. *Why:* logs are the least important thing on the port; closing an editor over
them would lose its graph view, and (c) costs a copy per session for what one ring and a cursor give.

**Q5. One feature or two for logs and the ear-wide diagnostics?** Decided: two, `logs` and `graph-diagnostics`.
Rejected: (b) one, `logs`, carrying both; (c) the diagnostics as `logs` lines at `warn`. *Why:* the diagnostics are
state (a stall is on now, a wedge is for good) that belongs in the Graph snapshot and every `graph.subscribe`, while
logs are a stream a client opts into; (c) loses `active`, so no banner could clear itself.

**Q6. Do standard output's paired codes become one condition on the wire?** Decided: yes: `ear.main-loop-stalled` ends
by its resume, `ear.close-overdue` of a gone node by its late close, `ear.data-loop-wedged` stays active. Rejected: (b)
no: every code an observation as standard output writes it, the client pairing them; (c) new wire-only codes
(`ear.main-loop`, `ear.leaked`). *Why:* a client badges and banners by `active` with no per-code knowledge, which is the
node diagnostics' rule; standard output keeps its two records each, unchanged.

**Q7. Do a gone node's leaked configurations reach the wire?** Decided: yes, as ear-wide entries naming the node,
subject its name. Rejected: (b) no, as built (the wire never hears a node it does not hold); (c) under the newer node of
the name, as its diagnostics. *Why:* a leak outlives its node, holds its claims (a port, a card) and keeps ear's stop
from ending normally, which is exactly what an operator needs to see; (c) would blame a node that did nothing.

Q8 (an AirPlay listing as status fields, its rename and advertise failure as events) and Q9 (a choice field
`session` on the box) are built: [node-types.md](../node-types.md#airplays-status-and-events) keeps them and why.

Q10 to Q14 (the sound-card list: a method with a `valuesFrom` hint, no hotplug, channels and rates only from a USB
card's `stream0`, the client saying which node uses a card, `ear_pipewire` reading it) are built:
[control-port.md](../control-port.md#sound-cards) keeps them and why.

## 5. What it changes in the built system

| Built piece | Change |
|---|---|
| `docs/control-port.md` | Features `logs`, `graph-diagnostics`; `logs.subscribe`; `logs`, `graph.diagnostic`; the Graph's `diagnostics`; the logs slot in the per-client limits; the fixtures table |
| `docs/output-records.md` | `log` and the node-less diagnostics: "standard output only" becomes "also on the control port" |
| `docs/architecture.md` | `ear_control`'s row (the feed), the control thread's row (drains the feed), the second crossing beside the gateway |
| `docs/editor.md`, `docs/testing.md` | The banner, the log view once patchbay has it; the new tests |
| `ear_control` | `ControlFeed`, `LogLineListener`, `GraphDiagnosticListener`, `FeedWake`; StatusLog tells; ControlHub's `logs.subscribe`, the logs slot, the Graph's `diagnostics`; encoders |
| `ear_server` | `FeedBell`; the transport's `sendLogs` slot |
| `src/main.cpp` | Wiring the feed and the bell |
| `web/src/protocol.ts` and the editor | The types and stores; the drawing, as section 3 |
| `test/protocol/` | `logs.json`, `graph-diagnostics.json`; `unknown-values.json` |
| `.claude/skills/control-port` | The new methods |
| `docs/design/control-plane.md` | `log.subscribe` leaves "reserved" when this is built |

## 6. Risks

- [U] Whether StatusLog's lock, now also held across the feed's copy, lengthens the watchdog's or the capture thread's
  writes measurably; the feed copies at most 4 KiB a line under its own mutex.
- The logs feature makes the editor a second reader of ear's logs; nothing about `kubectl logs` changes.
