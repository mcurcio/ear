# Standard output: records

Every line ear writes on standard output is one JSON object, a **record**, from one encoder
(`src/control/status_log.cpp`). The schema's home is the fixture
`test/protocol/output-records.json`, which holds a record of every kind; ear's tests check the
encoder against it field for field and in order. Bad flags and `--help` come before any record, as
plain text; every later reason to exit 1 is an `exit` record, and so is the end of a clean stop.

```json
{"v":1,"seq":15,"t":"2026-11-07T19:32:03.096982Z","kind":"route","from":"noise:noise.mono","to":"rec:record.left","status":"linked","msg":"route noise:noise.mono -> rec:record.left linked"}
```

*Why records:* tools read the fields, and people read `msg`. `jq -r .msg` prints the plain lines
ear printed before it had records.

## The envelope

| Field | What |
|---|---|
| `v` | The schema's version, 1. Additive changes keep it; a breaking one bumps it |
| `seq` | Counts from 1. A gap is a record a full queue dropped: the next record carries `"dropped": <n>` and its `msg` ends `(<n> records dropped before this)` |
| `t` | UTC, to the microsecond |
| `kind` | The record's kind |
| (the kind's fields) | In a fixed order |
| `msg` | A short sentence (for `graph-file`, several lines joined by `\n`) |

Text from peers and libraries is a JSON string, escaped, never interpreted; a byte that is not
UTF-8 becomes U+FFFD.

## Kinds

| Kind | Fields | `msg` |
|---|---|---|
| `engine` | `realtime`, `scheduling` | `engine: realtime SCHED_FIFO <n>` or `engine: not realtime (SCHED_OTHER)` |
| `control` | `address`, `port` | `control listening on <address>:<port>` |
| `node` | `node`, `state`, `phase`, and by case below | below |
| `note` | `node`, `text` | `node <name> says <text>` |
| `status` | `node`, `field`, `from`, `to`, `heldBack`?; or `node`, `reset` | below |
| `event` | `node`, `code`, `severity`, `args` | `node <name> <the event's sentence>` |
| `route` | `from`, `to`, `status`, `detail`? | `route <node>:<port> -> <node>:<port> pending\|linked\|refused[: <detail>]` |
| `graph-file` | `cause`, `version`, `running`, `diagnostics`, `refused`?, `droppedEdits`, `pendingRestart`, `writeFailed`? | below |
| `graph-file-written` | `version` | `graph-file written <version>` |
| `graph-file-write-failed` | `detail` | `graph-file write-failed <detail>` |
| `log` | `node` or `unattributed: true`, `level`, `source`, `topic`?, `text`, `cut`?, `heldBack`? | `[node <name> ]<source>[ <topic>] <level>: <text>` |
| `diagnostic` | `node`?, `code`, `subject`?, `active`, `count` (with a node), the code's fields, `detail` | below |
| `action` | `node`, `action`, `result`, `detail`? | below |
| `param` | `node`, `key`, `from`, `to`, `cause`; a gesture's `gesture` and `reason` | `node <name> <key> <from> -> <to>`; an abort's `node <name> <key> gesture <id> aborted (<reason>): back to <to>` |
| `exit` | `status`, `reason` | `ear: <reason>` (`ear: stopped` at a clean stop) |

The order at boot: `engine` (how the audio thread is scheduled), then `control`, then the first
`graph-file` (cause `disk`, once the main loop runs) and the records it causes; then a record for
every change; at a stop, every node's `removed` (each after the `ear.node-missed-cycles` its going
wrote, if it missed or overran since its last), the graph's `ear.graph-lost-cycles` still held
back, then `exit` with status 0.

### `node`

A `node` record is written when a node's **state** (its colour) changes, or a failed node's reason
does; it carries the `phase` beside the state.

| `msg` | When | Extra fields |
|---|---|---|
| `node <name> starting` | Added (phase `added`) | |
| `node <name> starting: <cause>` | Configuring again after a restart, a retry or an enable | `cause` |
| `node <name> running`, `stopped`, `disabled` | Reached that state | |
| `node <name> reconfiguring: <keys>[; <next> next]` | A change in place began, or a newer change superseded it with other keys ([architecture.md](architecture.md#changes-in-place)) | `keys`, `next` (when a key changed after its commit point) |
| `node <name> running after reconfiguring for <n> ms`, likewise `stopped` | A change in place ended, `<n>` from its first `reconfiguring` | `afterMs` |
| `node <name> stopping[: <cause>]` | Stopping; the cause is `stop`, `disabling`, `removing` or `restarting (<why>)` | `cause` |
| `node <name> failed <code>: <detail>` | Failed; code `engine-refused`, `start-failed` or `lost` | `failure: {code, detail}` |
| `node <name> recovering in <wait> (attempt <n>): <detail>` | Failed, its configuration gone, waiting `<wait>` (`4s`) to try again by itself ([architecture.md](architecture.md#recovery)) | `retryInMs`, `attempt`, `failure: {code, detail}` |
| `node <name> still <phase> after <s>s: waiting for <what>` | A phase that has lasted 2 s, when what it waits for first appears, then at most once per 10 s while that changes | `waitingFor` |
| `node <name> removed dropped=<frames>` | Gone: everything it made is destroyed (state `stopping`, phase `removed`) | `droppedFrames` |

`<why>` and the configuring cause read `settings changed: <keys>`, `ports changed: <keys>` (a
change of settings that changes the node's ports: cause `reshape`, its `keys`, `added` and `removed`,
[architecture.md](architecture.md#reshapes)), `restart invoked` (for
`node.restart`), `retry`, `enabling`, `recovery attempt <n>` (a recovering node's wait ended: cause `recovery`,
its `attempt`), or `could not apply <keys> in place: <detail>` (a change in
place that fell back to a restart; `<detail>` the change version's reason, the refusal, the loss,
or `deadline <n>s passed`). `<what>` names `the previous <name>` (an older node of its
name), `the engine` (its block), an engine companion's engine name (`fpp.rtp`), `its consumer`,
`its loop <name>` (one of the node's loops not yet running), `its store <file>`, `its recording <path>`, `its claim
<key>`, or `its program <name>` (its program not yet started).
`configuring`, `configured` and `starting` after the first add write nothing of their own (they
share the colour `starting`). The `cause` field is `{"kind"}`, with `restart: {"kind", "keys"?, "added"?, "removed"?,
"reason"?, "detail"?}` for a restart, as on the wire ([control-port.md](control-port.md#node-health)).

```json
{"v":1,"seq":66,"t":"...","kind":"node","node":"rec","state":"stopping","phase":"stopping","cause":{"kind":"restarting","restart":{"kind":"settings","keys":["path"]}},"msg":"node rec stopping: restarting (settings changed: path)"}
{"v":1,"seq":74,"t":"...","kind":"node","node":"fpp","state":"starting","phase":"configuring","waitingFor":[{"kind":"companion","name":"fpp.rtp"}],"msg":"node fpp still configuring after 2s: waiting for fpp.rtp"}
```

A node superseded by a newer node of its name (a removal and an add in one change) keeps its own
records apart from the newer one's.

### `note`

A note from a node's insides (`node rec says write-short rec.wav: <reason>`), never a state: the
`file` node's texts, listed on its type's page ([node-types.md](node-types.md#file)). Notes reach
only standard output, not the control port or the editor. A type that reports status and events
writes none (the `sendspin` and `airplay` nodes: [node-types.md](node-types.md#status-and-events),
[node-types.md](node-types.md#airplays-status-and-events)).

### `status`

A node's status field changed ([architecture.md](architecture.md#status-and-events)): `from` is
the value the field's last record wrote (its initial value before any), `to` the view's; each is
`null` when unknown, else a flag, a number or a text (a choice's value is its text).

```
node <name> <field> <from> -> <to>
node <name> <field> now <to> (<k> changes held back)
node <name> status reset
```

In `msg` a text is quoted when it is empty or holds a space (`node kitchen pairingCode "" ->
123-456`), and unknown is `unknown`. Records are paced per node and field
([architecture.md](architecture.md#rates-and-bounds)): 32 at once, then one a second; once the pace
holds a change back, a **trailing** record with `heldBack`, the count, writes the view's value at
most 1 s after the last held change, so the last record of each field always matches the view.
When a configuration closes, fails to start or is leaked, one record with `reset: true` (and no
`field`) says every field is back at its initial value, after that configuration's last records.

### `event`

Something a node says happened ([writing-a-node-type.md](writing-a-node-type.md#events)): its
`code`, `severity` (`info`, `warn`, `error`) and `args` by name, and `msg` its sentence with each
place filled. Paced per node: 32 at once, then one a second, those held back counted in
`ear.events-dropped`. Its `t`, as every record's, is when it was written; the wire's
`node.eventRaised` carries when the event was, which for one raised from the node's code is its
cycle's start ([control-port.md](control-port.md#status)).

### `graph-file`

One record per change to the graph file, before the node and route records it causes, carrying every
diagnostic of that version, warnings included. `cause` is `disk` for the boot file and for hand
edits, `edit` for an edit through the control port, `write` when a write failed or recovered;
`running` is the version the graph runs, or `null`. Its `msg` is these lines, the first always, then
each that applies (only errors among the diagnostics):

```
graph-file <edit|disk|write> <version> running=<version|none>
graph-file error <line>:<column> <code>: <message>
graph-file refused <code>[ at <line>:<column>]
graph-file dropped <n> edits
graph-file pending-restart <graphFrequency|blockSize>...
graph-file write-failed <detail>
```

`graph-file-written` follows each write of `ear.conf`. `graph-file-write-failed` is the last
write's failure as ear exits, which reaches nowhere else.

### `log`

Free text from a source: `stdout` and `stderr` (captured, below), `pipewire` (with its `topic`),
`alsa-lib`, `ear` (a type's hook or consumer that threw during a teardown), a type's name (the boot sweep's report
of a store's file it could not narrow, such as a `sendspin` key file, and each line its code writes from `process`
by a log code, with the code as `topic`: [writing-a-node-type.md](writing-a-node-type.md#log-codes)), or a node's
program's name: each line its
[program](writing-a-node-type.md#programs) writes, with `topic` `stdout` (level `info`) or `stderr` (`warn`) and
`node` set, cut at 1024 bytes. `level` is `debug`, `info`, `warn` or `error`; captured `stderr`
is `warn`, `stdout` `info`. A line longer than its bound (4096 bytes) is cut and marked `cut`.

**Pacing.** Log records are paced per node, or per source when unattributed: 32 at once, then one a
second. The next record that passes after a flood carries `heldBack` and its `msg` ends `(<n> more
held back before this: over 32 at once)`. *Why:* a flooding library cannot push states, routes,
status (a pairing code) or notes out of the output queue.

Every `log` record, after its pace and whether or not the output queue took it, is also a line on the control port
(feature `logs`, [control-port.md](control-port.md#logs)), member for member.

### `diagnostic`

The framework's own observations. With a node, each is kept on the node per **code and subject**
(the hook, the loop, the claim's key or the companion it is about; none for a code without one) for
the node's life, a restart included, and the record carries `subject` (when there is one), `active`
and `count` after `code`:

- A **condition** code (`ear.claim-wait`, `ear.status-flapping`, `ear.health-flapping`) is written `active: true` when it begins and again
  `active: false`, with the same code and subject, when it ends; `count` is how many times it
  became active.
- Every other code is an **observation**: always `active: false`, `count` how many times the node
  saw it.


| Code | Fields | When |
|---|---|---|
| `ear.close-overdue` | | A configuration's teardown did not finish within 10 s; it is leaked, never freed. `detail` counts what still had to close (sinks; loops still up, asked to close yet or not, never one that could not start; programs). A close that completed is never judged: the deadline counts only while a sink, a loop or the program has still to report |
| `ear.close-late` | `ms` | A configuration leaked at the close deadline finally closed: everything it held reported, `ms` after its teardown began (`detail`: `the configuration leaked at the close deadline closed <ms> ms after its close began`, with `; its claims are released` when it still held a claim). It is then freed, no longer keeps ear's stop from ending normally, and each node its claims refused is started again ([architecture.md](architecture.md#teardown-by-dependency)) |
| `ear.claim-wait` | | A condition, its subject the claim's key (`udp:5004`): one of the node's claims waits for its holder, a configuration that is closing (`detail`: `<key> held by node <n>, which is closing`). It ends (`active: false`, `detail`: `<key> no longer waits for its holder`) when the claim is judged otherwise (granted, or refused) or its configuration's teardown begins. A wait ends in a grant, or the node fails: after 15 s, or refused by the holder once it is leaked (`... which did not close; it starts when that closes`, the late close then starting the node; or, leaked on a wedged data loop, `... which the wedged data loop keeps; it starts once ear restarts`) ([writing-a-node-type.md](writing-a-node-type.md#claims)) |
| `ear.fade-unacknowledged` | `ms` | A planned silence's fade was not acknowledged within 100 ms; the silence was taken unfaded. Or a change in place's hold was not, and the change went on |
| `ear.reconfigure-fell-back` | `elapsedMs` | A change in place could not finish and restarts with the newest settings, just before its `stopping` record (`detail`: `could not apply <keys> in place (<reason>): <detail>`, the reason as on the wire's `fell-back` cause); `elapsedMs` since its change version was called ([architecture.md](architecture.md#changes-in-place)) |
| `ear.retiring-lost` | | An engine companion a change in place replaces (its subject) was lost while it retired (`detail`: `<companion>, which a change in place replaces, was lost: <detail>`); never a failure of the node |
| `ear.reconfigure-superseded` | | A newer change superseded a change in place before its commit point (`detail`: `a newer change superseded the change of <keys> before its commit point`) |
| `ear.barrier-overdue` | `ms` | A drive or silence posted to the data loop did not complete within 5 s; the configuration and block are leaked |
| `ear.hook-slow` | `ms` | A hook (`configure`, `start` or `stop`, its subject and named in `detail`) ran past 20 ms on the main loop; once per node and hook |
| `ear.loop-slow` | `ms` | One of the node's strand loops (its subject) ran one handler past 100 ms (`detail`: `loop <name> ran one handler for <ms> ms`); once per loop and configuration ([writing-a-node-type.md](writing-a-node-type.md#loops)) |
| `ear.status-flapping` | `transitions`, `windowMs` | A condition, its subject a status field: the field changed more than its `flapsAbove` times (`transitions`) within `windowMs`; active when it crosses, said again at most once a window while it stays above, inactive once a whole window passed with it at or below ([architecture.md](architecture.md#rates-and-bounds)) |
| `ear.recovery-attempt` | `attempt`, `waitMs` | A failed node waits to try again by itself (`detail`: `recovery attempt <n> in <wait>`; [architecture.md](architecture.md#recovery)) |
| `ear.readiness-missed` | `ms` | A readiness item was not ready within its deadline, `ms`; said just before the failure it causes (`detail`: that failure's). Its subject is the item's name: an engine companion's engine name (`desk.playback`), a claim's key (`udp:5004`, `tcp:any`), a store's file, a recording's path, the program's name; or, for an item with none, its kind (`consumer`) ([engine.md](engine.md#readiness-deadlines)) |
| `ear.health-flapping` | `transitions`, `windowMs` | A condition: the node failed after running more than 3 times (`transitions`) within 10 min (`windowMs`), which catches a node that fails just after its backoff resets; inactive once a whole window passed with it at or below that. The threshold and window are first choices, to be tuned on the hardware |
| `ear.events-dropped` | `heldBack` | The node's events held back by its event pace since the last such record; at most once a second |
| `ear.records-dropped` | `count`; subject `realtime` also `status`, `events`, `logs` | Subject `status`: status records held back by a field's pace (a trailing record follows); subject `queue`: records a configuration's full queue had no room for; subject `realtime`: records its code wrote that the realtime ring had no room for, by kind ([architecture.md](architecture.md#the-realtime-channels)). At most once a second per subject |
| `ear.loop-source-left` | `sources` | A loop's state (the loop its subject) left timers or watches armed when its configuration closed, a type's bug: its loop cancelled them (`detail`: `<k> sources were still armed on loop <name> when the node's configuration closed`) |
| `ear.internal-error` | `callback` | Written by its own path, so neither kept nor carrying `subject`, `active` or `count`: ear's own bug in one of the node's adapters, caught: `callback` names the callback or adapter call that threw (`FilterPortBlock::onStateChanged`, `SinkAdapter::make`), `detail` reads `<callback> threw[ during <where>]: <what>`. The node's `failed lost` record follows, unless the node is already being stopped, restarted or removed (the fault is then dropped with the rest of its teardown); the rest of the graph runs on. Said once per callback owner (a block, a companion's lifecycle, body or link), however often its callbacks throw |
| `ear.node-missed-cycles` | `missed`, `overruns`, `totalMissed`, `totalOverruns` | Likewise neither kept nor carrying the three, since the node's `counters` already say it: the node's block missed cycles the driver did not cut (it was not scheduled), or its own work overran a cycle: `missed` and `overruns` since its last such record, the totals since it was added ([engine.md](engine.md#counters)). Once its misses held still for a beat, at most once per 10 s per node, and at once as the node goes ([engine.md](engine.md#reporting-the-counters)) |
| `ear.sink-dropped` | `companion`, `frames`, `totalFrames` | A sink's ring had no room for frames its block tapped (`companion`, and the subject, name the sink, `<node>.<bank>`): `frames` since its last such record, `totalFrames` since its configuration made it. Once the count held still for a beat, at most once per 10 s per sink, and at once as its configuration ends. A sink that drops without a pause (a full disk) is not said at once: its first record comes about 10 s after it began dropping, then one about every 10 s, each with what it dropped since. A configuration's records sum to its drops ([engine.md](engine.md#reporting-the-counters)). The `removed` record's `dropped=` is the node's sum over its configurations |
| `ear.source-shortfall` | `companion`, `frames`, `totalFrames` | A source played zeros (or an underrun's decay) while its writer was not idle ([writing-a-node-type.md](writing-a-node-type.md#sources)): paced as `ear.sink-dropped` |

`msg`: `node <name> <code>: <detail>`. Without a node (`msg`: `<code>: <detail>`):

| Code | Fields | When |
|---|---|---|
| `ear.data-loop-wedged` | `ms` | Once: the data loop is judged wedged. No further engine change is made, and ear's stop leaves through `_Exit` |
| `ear.main-loop-stalled` | `ms`, `in`? | The watchdog found the main loop's heartbeat older than 500 ms (`ms` is its age at the look); `in` is the PipeWire call or hook running, when known. Once per stall |
| `ear.main-loop-resumed` | `ms` | The heartbeat came back; `ms` is the gap between the beats either side |
| `ear.graph-lost-cycles` | `cycles`, `stalls`, `ms`, `totalCycles` | The host held up the audio thread and the driver cut cycles short, a dropout on every output: `cycles` cut since the last such record, in `stalls` stalls of the host, losing `ms`; `totalCycles` cut since ear started ([engine.md](engine.md#counters)). Once the cuts held still for a beat, so a stall's whole catch-up is one record however many cycles it cut; at most one a second, at least one every 10 s while cuts never stop, and the last held back at a stop ([engine.md](engine.md#reporting-the-counters)). Its sums over a run are the graph's counters |
| `ear.internal-error` | `callback`, `fatal`? | ear's own bug with no owner but ear's core (NodeHost, a route link's listeners, the main loop's posted work, a sink's thread), caught by the callback boundary: `fatal: true`, and the process ends right after it, with the line below on standard error. Without `fatal`: a route's link whose own callback threw, which fails only that route, and ear runs on |

These name no node or happen while the main loop is stuck, so they reach the control port beside its graph events,
not through them: each, and a gone or superseded node's `ear.close-overdue` and `ear.close-late`, is an entry of the
Graph's `diagnostics` (feature `graph-diagnostics`, [control-port.md](control-port.md#graph-diagnostics)), where
`ear.main-loop-resumed` ends `ear.main-loop-stalled`'s condition. `ear.graph-lost-cycles`' numbers are also there as
the graph's counters ([control-port.md](control-port.md#counters)), and `ear.node-missed-cycles`' as the node's
(it stays on standard output only). What they mean for the graph is in
[architecture.md](architecture.md#bounds-the-wedged-data-loop-and-the-watchdog). Who owns an
`ear.internal-error`, and so whether ear runs on, is
[architecture.md](architecture.md#faults-by-owner)'s; a node it fails shows on the control port
only as that node's failure (`lost`, `internal error in <callback>: <what>`).

### `action`

An operator's `node.start`, `node.stop` or `node.restart`, answered, written before the `node`
records it causes. `result` is `ok`, or the refusal's code (`node-disabled`, `not-restartable` with
`detail` its reason, `unknown-node`, `stopping`).

A `node.invoke` of a type action ([control-port.md](control-port.md#actions)), written when it is
answered: `action` is the type action's name, `result` `ok` or the refusal's code (`unknown-node`,
`unknown-action`, `invalid-args`, `not-running`, `restarted`, `action-failed`, `action-timeout`,
`stopping`), and `detail` what the refusal says: `invalid-args`' words, `action-failed`'s text, and
`not-running`'s phase.

```
node <name> <action> invoked
node <name> <action> refused: <code>[ (<detail>)]
```

`node.disable` and `node.enable` write no `action` record: they are edits, and their `graph-file`
record says so.

### `param`

A live key a committed change moved ([architecture.md](architecture.md#retunes)): one record per
node and retuned key, a change of live keys alone and a mixed change's live keys alike, written
after the change's `graph-file` record and before the `node` records the change's other keys cause.
`cause` is that `graph-file` record's: `edit` for an edit through the control port (`graphFile.set`
included), `disk` for `ear.conf` changed on disk. `from` and `to` are the key's value as the
settings held it before and hold it now (its default when not given), as the control port writes
it: a decimal as `ear.conf` writes it (`-6`, `-3.5`), a flag `true` or `false`, a whole number, a
choice's name. A node a shared definition moved has its own record. A retune causes no `node`
record.

A gesture's end ([control-port.md](control-port.md#gestures)) commits as `cause` `gesture` with
its `gesture` id, and a release ear ended for its owner also with its `reason` (`session-closed`,
`stale`). A gesture's abort writes one record per reached key, `cause` `aborted` with `gesture` and
`reason`: `from` is the value the hand left in the slots and `to` the value they went back to,
absent after a related change of the file (`hand-edit`, `file-saved`, `edited`), whose own records
say it. A tick writes nothing.

```
node amp gainDb -6 -> -3.5
node amp gainDb gesture 0f3a… aborted (cancelled): back to -6
```

### `exit`

Why ear exits 1 after the flags were read: a folder it cannot make or open, folders that overlap,
an engine that does not start, a folder watch it cannot arm, a control port it cannot bind.

At a stop (SIGINT or SIGTERM), `exit` with status 0 and reason `stopped` (`ear: stopped`) says ear
has done all it does: every node removed, the control port closed, `ear.conf`'s last write made (or
its `graph-file-write-failed` written). It is ear's last record; a library's log line from the
teardown after it (PipeWire's, as the engine is destroyed) may still follow. What comes between it
and the process's end is not ear's work
([architecture.md](architecture.md#stop-sigint-or-sigterm)), so whoever stops ear judges the stop by
this record, and the end of the process only for its status.

## How output is written

- **One writer.** Once the flags are read, before any thread starts, ear keeps the real standard
  output for its output thread alone. Every record goes there through a bounded queue (4096 records
  and 4 MiB; a record larger than the byte bound still goes when nothing else waits). A full queue
  refuses the record and the next one counts it. *Why:* the main loop never waits on a slow reader
  (a container runtime, `kubectl logs`).
- **Capture.** Descriptors 1 and 2 are replaced with pipes, read by the capture thread a line at a
  time into `log` records marked `unattributed` (source `stdout` or `stderr`). The `sendspin` node's
  protocol library and IXWebSocket write there, since the library has no log hook to name the node.
- **PipeWire and alsa-lib** log through ear's own `pw_log` (source `pipewire`, with its topic) and
  alsa-lib's error handler (source `alsa-lib`), both safe on the data loop: messages go into a ring
  (256 slots, texts cut at 1024 bytes, a full ring counted) drained on the capture thread. Their level is
  `PIPEWIRE_DEBUG`'s ([below](#pipewires-log-level)), warn without it.
- **Nodes never touch standard output.** A CTest test refuses any file under `src/nodes/` that names
  standard output or error or writes to descriptor 1 or 2; the capture is what makes the rule true
  for libraries.
- **A crash keeps its last words.** On `std::terminate`, SIGABRT, SIGSEGV, SIGBUS, SIGFPE or SIGILL,
  ear writes what is queued and what the pipes hold to the real descriptors and puts them back
  before the process dies, so abort's, terminate's and assert's messages reach `kubectl logs` as
  plain text. An exception caught at the engine's callback boundary first has what is queued and
  what the pipes hold written out, then one plain line written whole straight to the real standard
  error, just before terminate's own message: `ear: internal error in <callback>[, during <where>]:
  <detail>`, naming the callback that threw and what the main loop was in
  ([architecture.md](architecture.md#the-callback-boundary)). It is no record; the
  `ear.internal-error` record written just before it, among what is queued, says the same.
- **At stop**, every record still queued is written before ear exits.

### PipeWire's log level

ear reads PipeWire's own variable, `PIPEWIRE_DEBUG`, once at boot (`main.cpp`, into
`EngineLog::install`), in PipeWire's form: a level and `<topic glob>:<level>` patterns, comma-separated, each level
a digit 0 to 5 or one of `X F E W N I D T` (`PIPEWIRE_DEBUG="2,spa.alsa:4"`: warn, and debug for the ALSA plugin).
Unset or empty, the level is warn and there are no patterns. A topic takes the level of the first pattern it matches,
any other the bare level, so `log` records carry `debug` and `info` entries only when it asks for them.

*Why ear handles it:* `pw_init` reads `PIPEWIRE_DEBUG` only when it makes its own log, and ear's is already set, so
`install` does both halves itself: `pw_log_set_level_string` sets the level and PipeWire's own topics (`pw.*`) and warns
of an invalid token (a `log` record from `pipewire`), and ear's `topic_init` gives each plugin's topic (`spa.*`) its
pattern's level as the plugin is made. A plugin made before a change keeps its level until it is made again. Records
at debug are paced like any others ([above](#log)), so a flood is held back, not lost unseen.
