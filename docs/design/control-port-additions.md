# Control-port additions: AirPlay status, sound cards, logs

Status: designed, and approved by the owner (2026-11-29, W2) with every decision in section 6; not built. Read against
`origin/master` at 5efe467f07 (the 5.1.0 release). Three things reach only standard output today, and the owner chose
(2026-11-29) to put them on the control port:

1. **Logs and ear-wide warnings**: every `log` record (a program's lines such as shairport-sync's, a library's such as
   sendspin-cpp's on captured standard error, PipeWire's and alsa-lib's, a type's own) and the diagnostics that no
   held node carries ([output-records.md](../output-records.md#diagnostic)'s second table, and a gone node's leak).
2. **AirPlay's notes** (`playing`, `idle`, `listed`, `renamed`, `advertise-failed`:
   [node-types.md](../node-types.md#airplay), `src/nodes/airplay/notes.hpp`) as status fields and events in the
   `airplay` type's schema, as `sendspin`'s are ([node-types.md](../node-types.md#status-and-events)).
3. **A list of the sound cards ear can see**, so a client can offer the `card` node's `card` setting as a pick.

Each is its own feature, its own commit and its own pull request; each changes the wire in one commit with its
description and fixtures ([control-port.md](../control-port.md#changing-the-wire)). None moves `protocol`: all are
additive ([control-port.md](../control-port.md#protocol-and-features)). They are built in this order (decided):
AirPlay first (no new wire, only a type schema), then sound cards, then logs and the ear-wide diagnostics.

[U] = unverified, with the check that settles it. **Qn** = one of the owner's decisions (section 6), cited where the
design rests on it.

## 1. The owner's words that bind it

| # | The owner's words or decision | Date | What it means here |
|---|---|---|---|
| W1 | Logs, ear-wide warnings, AirPlay's status and a sound-card list go on the control port (the brief's wording, not a quote) | 2026-11-29 | This page |
| W2 | Approved this design, taking the recommended option of every question put to the owner (Q1 to Q14) | 2026-11-29 | Section 6 records each as decided |
| R9 | "Nodes should not have direct access to stdout or stderr. The core framework should expose the necessary primitives for events, diagnostics, and logging. …" | 2026-11-07 | Built; the wire's log stream is the framework's, never a node's own (section 2.4) |
| — | "the control port shouldn't run in the PipeWire context, because it will not be real time" | | Nothing here runs on the data loop; the logs and ear-wide diagnostics cross to the control thread without the main loop (section 2.4) |
| M5 | Patchbay draws what the editor needs; ear waits for the release that has it | 2026-11-29 | The log view and the condition list are requests to patchbay (section 5) |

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

## 3. AirPlay's status and events

### 3.1 The schema

No new feature and no new wire: the `airplay` type declares status fields and events (feature `status`, built), so
its schema in `types.get` gains them, `typeSchemaHash` changes, and a client draws them from the schema with no type's
name written in it ([editor.md](../editor.md#status-events-and-diagnostics)). Every field's writer is the report
loop (`writer::loop(reports)`), which already reads shairport-sync's feed; `Reports` holds a `Report<spec>` beside its
`NodeHandle` (Q8, Q9):

| Field | Kind | Display | Means |
|---|---|---|---|
| `session` | choice `idle`, `playing`; `idle` at first | `box` | `playing` from a sender's `pbeg` to its `pend` (shairport-sync's sessions, never the node's state). A stopped node is still listed and may say `playing` while nothing of it is heard ([node-types.md](../node-types.md#airplay)'s stop) |
| `rtspPort` | number, 0 to 65535 | panel | The port senders connect to, from the first listing shairport-sync reports; 0 until then |
| `raopInstance` | text, at most 63 bytes | panel | Its `_raop._tcp` instance (`<device id>@<name>`, or what probing renamed it to) once announced; `""` while probing, after an advertise failure, or before shairport-sync reported it |
| `airplayInstance` | text, at most 63 bytes | panel | AirPlay 2 only: its `_airplay._tcp` instance (the speaker name, or its rename) once announced; `""` otherwise |

| Event | Severity | Sentence |
|---|---|---|
| `renamed` | `info` | `listed {service} as {published}, as another responder holds {asked}`: `service` a choice of `raop` and `airplay`, `asked` and `published` texts of at most 63 bytes. Raised just before the instance field is written |
| `advertise-failed` | `warn` | `not advertised over mDNS, so senders cannot find it; one given its address can still play: {detail}`, the advertiser's or the listing's words |

```json
{"jsonrpc":"2.0","method":"node.statusChanged","params":{"name":"den","fields":{"rtspPort":36017,"raopInstance":"0A3F5C11E2D4@Den"}}}
{"jsonrpc":"2.0","method":"node.eventRaised","params":{"name":"den","code":"renamed","severity":"info","t":"2026-11-29T10:01:52.004211Z","args":{"service":"airplay","asked":"Den","published":"Den (2)"},"msg":"listed airplay as Den (2), as another responder holds Den"}}
{"jsonrpc":"2.0","method":"node.statusChanged","params":{"name":"den","fields":{"airplayInstance":"Den (2)"}}}
{"jsonrpc":"2.0","method":"node.statusChanged","params":{"name":"den","fields":{"session":"playing"}}}
```

- **Notes go.** `airplay` writes no `note` records once built (`notes.hpp` is deleted); standard output says each
  change as `status` and `event` records, paced per field ([output-records.md](../output-records.md#status)). Only
  `file` still writes notes; the `note` kind's removal stays reserved
  ([control-plane.md](control-plane.md#reserved-not-designed)). The record schema's `v` stays 1: a kind's writers
  change, not its shape.
- **Belongs to the configuration**, as every status: a restart, a failure, a disable or a removal resets it (the
  listing is withdrawn then anyway); a stop and a start keep it, shairport-sync and its listing running.
- **Flapping.** `session` toggles with each sender's play and pause; its `flapsAbove` stays the default (10 in 10 s),
  so a sender skipping tracks fast shows `ear.status-flapping` [U: whether a skip is a `pend` and `pbeg` pair or a
  flush, on a real sender; if a pair, raise it to 20].
- **Client without the change**: an older editor holding the old hash fetches the new schemas once
  (`types.get` with `ifNoneMatch`), as for any type change. `protocol` stays 1.

### 3.2 Where it lives

`src/nodes/airplay/` only: `airplay_spec.hpp` gains the `StatusTable` and `EventTable`; `reports.cpp`'s eight
`handle_.say` calls become `report.set` and `report.raise`; `configure` copies `node_.report()` into the report loop's
state. No other package changes; `ear_core`'s `Report`, the per-configuration queue and the tick are built
([architecture.md](../architecture.md#status-and-events)).

### 3.3 Tests

- **`ear_node_airplay_tests`** (`reports_test.cpp`, through `TypeHarness`'s captured reports): a listing's
  announcement writes `rtspPort` then the instance field; a clash raises `renamed` before the field holds the
  published name; an advertise failure raises `advertise-failed` and leaves the field `""`; `pbeg` and `pend` move
  `session`; a second listing of the asked instance (a TXT update) writes nothing; nothing is said as a note.
- **Fixtures**: `types.json`'s `airplay` schema and the new hash; the system tests already hold the real ear to it.
- **`ear_system_tests`** (`airplay_test.cpp`): `listedBy` waits for `node.statusChanged` naming `raopInstance` (and
  `airplayInstance` with `airplay2`) instead of the `says listed` line; the two nodes of one speaker name see one
  `renamed` event; the scripted sender's play moves `session` to `playing` and its end back to `idle`, and the `file`
  node's recording is judged as today.

## 4. The sound-card list

### 4.1 Feature, method and schema hint

Feature **`sound-cards`** adds the method `soundCards.get` and a text row's hint `valuesFrom` (Q10).

| Method | Params | Result | Refusals (`data.code`) |
|---|---|---|---|
| `soundCards.get` | none | `{"alsa", "cards"}` | `sound-cards-timeout` (the read did not answer within 2 s) |

```json
{"jsonrpc":"2.0","id":7,"method":"soundCards.get"}
{"jsonrpc":"2.0","id":7,"result":{"alsa":true,"cards":[
  {"index":0,"id":"PCH","driver":"HDA-Intel","name":"HDA Intel PCH","longName":"HDA Intel PCH at 0xf7f10000 irq 32",
   "reachable":true,"playback":{"open":false},"capture":{"open":false}},
  {"index":1,"id":"D24Ao","driver":"USB-Audio","name":"MOTU 24Ao","longName":"MOTU 24Ao at usb-0000:00:14.0-7, high speed",
   "reachable":false,"playback":{"open":false,"channels":24,"rates":[44100,48000,88200,96000,176400,192000]},
   "capture":{"open":false,"channels":24,"rates":[44100,48000,88200,96000,176400,192000]}}]}}
```

| Member | Always | What |
|---|---|---|
| `alsa` | yes | `/proc/asound` exists: the kernel has ALSA loaded. `false` with `cards: []` on a host with no sound module (a Talos node before `snd_usb_audio` loads) |
| `index` | yes | The ALSA card index. Shown only: never a setting, since it moves between boots |
| `id` | yes | The card id, what the `card` setting takes (`/proc/asound/cards`'s name in brackets) |
| `driver`, `name`, `longName` | yes | `/proc/asound/cards`' driver, short name and second line, made safe as a status text is |
| `settable` | when `false` | The id is one `CardId` refuses [U: whether the kernel ever makes one: its ids are letters and digits, `_` and `-` as far as is known] |
| `reachable` | yes | ear's own `/dev/snd` holds the card's `controlC<n>` and each listed direction's `pcmC<n>D0p` or `pcmC<n>D0c`. `false` in a pod whose card came on after the container started: the kernel lists it but ear cannot open it until the pod restarts ([the `ear-on-talos` skill](../../.claude/skills/ear-on-talos/SKILL.md), section on `/dev/snd`) |
| `playback`, `capture` | when the card has PCM device 0 in that direction | ear opens device 0 only (`hw:CARD=<id>,DEV=0`, [node-types.md](../node-types.md#card)). `open`: a substream of it is open, by any process (`pcm0p/sub*/status` not `closed`). `channels` and `rates` when the kernel says them without opening the device (Q12): a USB card's `stream0`, the largest channel count and every rate across its altsets [U: on the MOTU 24Ao, whose `stream0` the skill has not recorded] |

**The schema hint.** The `card` type's `card` row gains `"valuesFrom": "soundCards"` (feature `sound-cards`; an open
set: a client ignores a value it does not know). It says a client may offer the ids `soundCards.get` lists as that
text's picks. It is a hint, as a text row's `values` and `pattern` are
([control-port.md](../control-port.md#type-schemas)), never a rule: a card not plugged in yet is still a good value,
so the pick takes free text too, and ear judges every value as now. *Why not `values`:* the schemas are compiled in,
encoded once at boot and fetched once per hash; a list read from the kernel at run time would change the hash with
every plug, and `values` on a text row means every value the row takes, which a card list is not. In `ear_core` it is
the text hint's `.valuesFrom = setting::ValuesFrom::soundCards`, as `setting::DefaultFrom` is for defaults
([writing-a-node-type.md](../writing-a-node-type.md#the-type-schema)).

**In use by which node** is the client's to say, from the Graph it holds (Q13): a node uses card `x` when its type's
schema has a row with `valuesFrom: "soundCards"` whose key its `settings` give as `x`. No type's name is written in
the client, and the fact keeps its one home, the graph. `open` adds what the graph cannot say: the device is open,
by ear's running card node or by another program.

**When it is read** (Q11): on each `soundCards.get`, afresh; nothing at boot, no cache, no notification. A client
asks when its card pick opens and on its own Refresh. *Why:* ear moves by events, not polling
([architecture.md](../architecture.md#threads)); the kernel offers no event for a card a container can see (udev's
netlink events do not reach a container's network namespace [U], and a container's `/dev/snd` is fixed at its start);
and a card that appears in a pod cannot be opened before the pod restarts anyway, which `reachable` says.

**A client without the feature** never calls `soundCards.get` and ignores `valuesFrom` (an unknown member ear sends):
it shows a plain text field, as today. `protocol` stays 1.

### 4.2 Where it lives

- **D5. `ear_pipewire` reads the list** (Q14): `soundCardsSeen(const SoundCardRoots&)` beside `AlsaSoundCards`
  (`sound_cards.hpp`), which is the one home of `hw:CARD=<id>,DEV=0` and so of which device ear opens. It reads
  `/proc/asound/cards`, each card's `pcm0p`, `pcm0c`, their substreams' `status` and `stream0`, and stats `/dev/snd`;
  `SoundCardRoots` (the two folders, `/proc/asound` and `/dev/snd` by default) is the test seam. It returns plain
  types of `ear_pipewire`'s own; no PipeWire call, no alsa-lib (which ear only reaches by name), and nothing from the
  main loop.
- **D6. It is read on the I/O thread** (`ear_runtime`'s `IoThread`, ear's one thread for blocking work), never on the
  main loop (a wedged USB card's driver may hold its procfs files [U]) and never on the control thread (which serves
  every client). `ear_control` declares the interface it consumes, `SoundCardLister::list(done)`, with its own
  `SoundCardEntry`; `main.cpp`'s glue implements it by posting `soundCardsSeen` to the I/O thread and posting the
  answer back to the control executor, mapping `ear_pipewire`'s entries to `ear_control`'s (the composition root's
  job: [architecture.md](../architecture.md#packages)). `ControlHub` answers `soundCards.get` on the control thread
  with it, never through the keeper (as `types.get`); it times the answer on the control thread and refuses
  `sound-cards-timeout` after 2 s, dropping a late answer.
- No package gains a dependency: `ear_control` declares, `ear_pipewire` reads, `ear_runtime` runs it, `main.cpp`
  joins them.

### 4.3 Bounds

At most the kernel's card slots (32 by default); one read is a handful of procfs files per card and a few `stat`s,
well under a millisecond on a quiet host. One read at a time: a `soundCards.get` while one is in flight waits for that
read's answer (every waiting request gets it). The result is at most a few KiB.

### 4.4 Tests

- **`ear_pipewire_tests`**: `soundCardsSeen` over fixture trees under `src/pipewire/tests/asound/`: two cards (one
  HDA, one USB with a `stream0` of two altsets), a card with playback only, an open substream, a `/dev/snd` missing a
  card's nodes (`reachable: false`), no `/proc/asound` (`alsa: false`), a malformed line skipped.
- **`ear_control_tests`**: `soundCards.get` answered from a fake lister, a slow one refused `sound-cards-timeout` and
  its late answer dropped, two requests sharing one read; `type_schemas_test` encoding `valuesFrom`.
- **Fixtures**: `test/protocol/sound-cards.json` (a result with each shape above, `alsa: false`, the timeout
  refusal); `types.json`'s `card` row with `valuesFrom`; `unknown-values.json` an unknown `valuesFrom`. The editor's
  vitest builds the card pick from the fixture and the Graph, the in-use names derived through `valuesFrom`.
- **`ear_system_tests`**: `soundCards.get` against the real ear answers what the test reads from `/proc/asound` and
  `/dev/snd` itself: `alsa` as the folder's existence, the same ids in the same order. CI's runners have no sound
  module, so it proves `alsa: false` there and the full shape wherever a card exists; the fixture trees prove the
  parsing. That is not a skip: the case runs and judges what the host has.

## 5. The editor

Drawn with patchbay, whose model wins (2026-11-26, [editor.md](../editor.md#what-patchbay-draws)). AirPlay needs no
editor change: its fields land in the node panel's `KeyValue` and `session` on the box's line ("playing"), its events
in the node's activity and, for `advertise-failed`, a toast. The `card` row's field becomes patchbay's `Select` of
`soundCards.get`'s cards (`D24Ao — MOTU 24Ao`, marked "open", "not reachable: restart ear's container to open it",
or "used by desk" from the Graph), with a Refresh and free text for a card not listed (patchbay's `Select` takes no
free text in 0.14.0 [U]: a combobox is a request to patchbay if so). The ear-wide diagnostics show as a patchbay
`Banner` above the canvas while a condition is active (an error's tone for a wedged data loop, saying ear must
restart; a warning's for a stalled main loop or a leaked configuration) and as a list in the inspector when nothing is
selected; logs, ear-wide diagnostics and node events together fill a log view in the drawer, filtered by level, node
and source, newest last, following the tail. patchbay 0.14.0 has `Banner`, `Select`, `KeyValue`, `Badge` and
`StatusWords`, but no log view and no condition list: an `EventLog` (a virtualised list of timestamped lines with a
level's tone, follow-tail and filters) and a `ConditionList` (active and settled conditions with counts) are requests
to patchbay's maintainer, as the type meters were (M5), and the editor's log view waits for that release; the card
pick and the banner do not.

## 6. Decisions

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

**Q8. Is an AirPlay listing status or an event?** Decided: status: `rtspPort`, `raopInstance`, `airplayInstance`, with
`renamed` and `advertise-failed` as events, `sendspin`'s model. Rejected: (b) an event `listed {service, instance,
port}` only; (c) both a `listed` event and the fields. *Why:* a listing has a value right now, which is the rule for a
field ([writing-a-node-type.md](../writing-a-node-type.md#status-and-events)); standard output's `status` records keep
its history; `sendspin`'s `instance` is a field and its `renamed` an event, so the two types read alike.

**Q9. How does AirPlay say a sender is playing?** Decided: a choice field `session` of `idle` and `playing`, on the box.
Rejected: (b) a flag `playing`; (c) events `session-began` and `session-ended` only. *Why:* it is a value now, shown on
the box beside the health; a choice can gain `paused` later (shairport-sync's flush) without a second field, where a
flag cannot.

**Q10. A method, or a member of the Graph?** Decided: `soundCards.get`, a method, with the `valuesFrom` hint on the row.
Rejected: (b) a `soundCards` member of every Graph; (c) the ids in the `card` row's `values`. *Why:* the Graph is a
main-loop snapshot and the list is the kernel's, read off the main loop; (b) would read procfs on every `graph.get` and
in every snapshot; (c) breaks the fetch-once-per-hash rule and says the list is every value the row takes, which it is
not.

**Q11. Hotplug?** Decided: none: read afresh on each request, the editor asking when its pick opens and on Refresh.
Rejected: (b) a `soundCards.changed` notification from a poll of `/proc/asound/cards` while a client subscribes; (c)
udev's netlink events, or PipeWire's ALSA udev monitor, in `ear_pipewire`. *Why:* ear does not poll; (c) gets no events
in a container [U]; and in a pod a new card cannot be opened before the pod restarts, which `reachable: false` already
tells. Hotplug stays with automatic card retry in the unbuilt list.

**Q12. Channels and rates?** Decided: only where the kernel says them without opening the device (a USB card's
`stream0`), absent otherwise. Rejected: (b) none in the first version; (c) open each PCM and ask its hardware
parameters. *Why:* it is free and it is the card that needs it (the MOTU's channel count and the rate that must match
the graph frequency); (c) opens a device another program, or ear's own card node, may hold, from a thread that can wedge
on it.

**Q13. Who says which node uses a card?** Decided: the client, from the Graph and the schema's `valuesFrom`. Rejected:
(b) ear, joining the list with the desired graph on the main loop (`nodes` per card); (c) nobody. *Why:* the graph is
that fact's one home and every client already holds it; (b) would send the list through the keeper's order, behind
edits, for a fact the client has; `open` covers what the graph cannot say.

**Q14. Which package reads the list?** Decided: `ear_pipewire`, beside the card adapters and the one home of `DEV=0`.
Rejected: (b) `ear_runtime`, beside the kernel probe of claimed ports; (c) a new package, `ear_alsa`. *Why:* what it
must know (which device ear opens, what a card id is to ALSA) is `ear_pipewire`'s; (b) would make a second home of
`DEV=0`; (c) is a package for one function until card hotplug or opening cards off the main loop
([cards-and-clock.md](cards-and-clock.md)) gives it more.

## 7. What it changes in the built system

| Built piece | Change |
|---|---|
| `docs/control-port.md` | Features `logs`, `graph-diagnostics`, `sound-cards`; `logs.subscribe`, `soundCards.get`; `logs`, `graph.diagnostic`; the Graph's `diagnostics`; the row member `valuesFrom`; the code `sound-cards-timeout`; the logs slot in the per-client limits; the fixtures table |
| `docs/output-records.md` | `log` and the node-less diagnostics: "standard output only" becomes "also on the control port"; `note`: `airplay` writes none |
| `docs/architecture.md` | `ear_control`'s row (the feed), the control thread's row (drains the feed), the second crossing beside the gateway |
| `docs/node-types.md` | `airplay`'s notes table becomes its status and events; `card`'s `card` row offered from the list |
| `docs/writing-a-node-type.md` | A text row's `valuesFrom` hint; the node handle's `say` row no longer names `airplay` |
| `docs/editor.md`, `docs/testing.md` | The card pick, the banner, the log view once patchbay has it; the new tests |
| `ear_control` | `ControlFeed`, `LogLineListener`, `GraphDiagnosticListener`, `FeedWake`, `SoundCardLister`; StatusLog tells; ControlHub's two methods, the logs slot, the Graph's `diagnostics`; encoders |
| `ear_server` | `FeedBell`; the transport's `sendLogs` slot |
| `ear_pipewire` | `soundCardsSeen` |
| `ear_core` | `setting::ValuesFrom`; the text hint's member |
| `src/nodes/airplay`, `src/nodes/card` | Status and events instead of notes; the `card` row's hint |
| `src/main.cpp` | Wiring the feed, the bell and the lister |
| `web/src/protocol.ts` and the editor | The types and stores; the drawing, as section 5 |
| `test/protocol/` | `logs.json`, `graph-diagnostics.json`, `sound-cards.json`; `types.json`, `unknown-values.json` |
| `.claude/skills/control-port`, `ear-on-talos` | The new methods; the card id found by `soundCards.get` (with `reachable`) beside `talosctl read /proc/asound/cards` |
| `docs/design/control-plane.md` | `log.subscribe` leaves "reserved" when this is built |

## 8. Risks

- [U] Whether a wedged USB card's driver can block a read of its procfs files (`stream0`, a substream's `status`). If
  it can, the I/O thread stalls with it, and every store write behind it; checked on the MOTU with the
  `ear-on-talos` skill's freeze, before the card list ships to the pod. If so, the list skips `stream0` for a card
  whose node is failed, or gets a thread of its own.
- [U] Whether StatusLog's lock, now also held across the feed's copy, lengthens the watchdog's or the capture thread's
  writes measurably; the feed copies at most 4 KiB a line under its own mutex.
- The logs feature makes the editor a second reader of ear's logs; nothing about `kubectl logs` changes.
