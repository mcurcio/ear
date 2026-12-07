# The control port

ear serves one TCP port (7777 by default): the graph editor's files over HTTP at `/`, and
JSON-RPC 2.0 over WebSocket at `/rpc`. Through `/rpc` a client reads and edits the graph and its
file, streams every change, per-port audio levels, the diagnostics counters and each node's hidden helpers, and stops, starts,
restarts, disables and enables nodes. This page is the wire's one reference, **protocol 1**. Its examples are the fixtures
in `test/protocol/*.json`, which ear's C++ tests and the editor's tests both check: when this page
and a fixture disagree, the fixture is right.

The port runs on its own thread, never on PipeWire's; it holds no graph state, and every graph
request goes to the graph file keeper and from there to the main loop
([architecture.md](architecture.md#how-a-change-moves)).

## Talking to it

- **From a script:** `node scripts/rpc-call.mjs ws://127.0.0.1:7777/rpc graph.get` (Node 24's own
  WebSocket, no packages; the third argument is the params as JSON). It prints the result, or the
  error on standard error with exit 1. With `--until '<node> <state>'` it subscribes first and,
  after the reply, waits for that node's `node.state` with that state (`--timeout <s>`, 60 by
  default; 10 without `--until`):

  ```bash
  node scripts/rpc-call.mjs ws://127.0.0.1:7777/rpc --until 'porch running' node.start '{"name":"porch"}'
  ```

  Exit codes: 0 done; 1 an error reply, a `failed` node or a lost socket; 2 the state did not come
  in time; 3 bad arguments; 4 no answer in time (without `--until`).

  With `--follow` it sends the method (`graph.subscribe` when none is given), prints its result,
  then every notification after it as one JSON line `{"method", "params"}`, in the order the
  session sent them, until interrupted (exit 0) or `--timeout` passes (exit 0); a socket that
  closes first is exit 1:

  ```bash
  node scripts/rpc-call.mjs ws://127.0.0.1:7777/rpc --follow | jq -c 'select(.method == "node.statusChanged")'
  ```
- **From a browser:** `http://<host>:7777/`.
- **Startup:** wait for the `control listening on <address>:<port>` record on standard output,
  never for a time. `--control-port 0` takes any free port, which that record names.

## Who may connect

There is no login: anyone who reaches the port can edit the graph. Two checks keep other web
sites' pages out:

- **Host.** Every request's Host name must be an IP literal (IPv4, or IPv6 in brackets),
  `localhost`, or a name given with `--allowed-host` (case-insensitive); otherwise 403, and `/rpc`
  is not upgraded. A missing Host is refused. *Why:* DNS rebinding; a name the operator did not
  give cannot reach the port. Reaching ear as `http://ear.example:7777/` needs `--allowed-host ear.example`.
- **Origin.** A WebSocket upgrade carrying an Origin is accepted only when the Origin's
  `host[:port]` equals the Host header; one with no Origin (scripts, tests) is accepted.

**Files.** GET and HEAD under the web root (`--web-root`); `/` and a trailing `/` name
`index.html`, a `..` segment never leaves the root, a missing file is 404 and another method 405.

**Sizes.** A WebSocket message or HTTP body is at most 64 KiB.

## The envelope

JSON-RPC 2.0 (the specification's shapes), **named params only**.

| Error | When | `data` |
|---|---|---|
| -32700 `Parse error` | The text is not JSON | |
| -32600 `Invalid Request` | Not a request (an empty batch is one invalid request) | |
| -32601 `Method not found` | An unknown method | |
| -32602 | Malformed params: positional params, a missing member, a member of the wrong kind, **an unknown member** | `{"pointer"}`: the JSON pointer the message names (`"/from/port: missing"`) |
| -32000 | A refused request; the message is a short description (`unknown-port rec:FX`) | `{"code", ...}`: the refusal's code ([error codes](#error-codes)) |

A request without an `id` is run but not answered. Members ear *sends* may grow at any time (a
client ignores members it does not know); members a client sends may not (an unknown one is
-32602), so a client sends a member only once the feature that added it is present.

**Batches.** A batch is one message, sent to the keeper whole. Its requests run in order, **each as
its own step** (an edit is judged and committed, or refused, before the next is taken), and the
whole batch runs before any later message or disk change. Consecutive reads are answered in one
main-loop turn; the reply comes in the turn of the batch's last step, after every event the batch
caused. A batch is not atomic: a refused edit does not undo the ones before it. A batch's
`graph.subscribe` and `graphFile.subscribe` take their snapshots after its other requests, so the
snapshots include every edit the batch made.

## Protocol and features

`graph.get` says `"protocol": 1` and `"features": ["lifecycle", "counters", "companions", "node-text", "reshape", "node.set", "dryRun", "types", "status", "actions", "live", "gestures", "meters", "sound-cards", "logs", "graph-diagnostics", "recovery", "naming"]`. An absent `protocol` is 0 (the
wire before the lifecycle). The number moves only on a breaking change: removing or renaming a
method, notification, member or code, changing a member's type, or changing an order guarantee.
Additive growth is a new **feature** name.

- Gate every method and request member on its feature, never on a -32601 probe. `lifecycle` adds
  the health members `phase`, `since`, `wanted`, `cause`, `waitingFor` and `blockLost`; `disabled`
  on a node; `node.start`, `node.stop`, `node.restart`, `node.disable`, `node.enable`, `node.add`'s
  `disabled`; the codes `node-disabled` and `not-restartable`; and `node.gone`. `counters` adds
  `counters` on the Graph and on each node of a snapshot and `node.added`, and `counters.changed`
  ([below](#counters)). `companions` adds `companions` on each node of a snapshot and `node.added`, and
  `node.companionsChanged` ([below](#companions)). `node-text` adds `nodeTexts` on the GraphFile,
  `node.setText`, `node.addText`, and the diagnostic codes `ear/not-one-node` and `ear/node-renamed`
  ([below](#a-nodes-own-text)). `reshape` adds `applied: "reshape"`, `node.updated`'s `ports`,
  `inputs`, `outputs` and `inPlace`, the cause kind `reshape`, `node.update`'s `dropRoutes` and the code
  `ports-in-use` ([below](#changes-of-ports)). `node.set` adds `node.set`, and `dryRun` its `dryRun`
  ([below](#nodeset-and-dry-runs)). `types` adds `types.get`, the Graph's `typeSchemaHash`
  ([below](#type-schemas)), and `key` and `detail` on `invalid-settings` ([below](#error-codes)).
  `status` adds `status` and `diagnostics` on each node of a snapshot and `node.added`,
  `node.statusChanged`, `node.eventRaised` and `node.diagnostic` ([below](#status),
  [below](#node-diagnostics)), and each type schema's `status` and `events`. `actions` adds
  `node.invoke`, each type schema's `actions` and the codes `unknown-action`, `invalid-args`,
  `not-running`, `restarted`, `action-failed` and `action-timeout` ([below](#actions)). `live` adds
  a row's `change: "live"` with its `live` member, `applied: "retune"`, `node.updated`'s and
  `node.set`'s `retuned` and `node.set`'s `alsoChanged` ([below](#retunes)). `gestures` adds
  `gesture.begin`, `gesture.change`, `gesture.end`, `gesture.cancel`, `gesture.changed`, `gestures` on
  each node of a snapshot and `node.added`, the code `parameter-held` on edits, and the codes only
  gesture requests get ([below](#gestures)). `meters` adds each type schema's `meters` ([below](#type-schemas)) and
  the `levels` notification's `meters` ([below](#levels)). `sound-cards` adds `soundCards.get`, the code
  `sound-cards-timeout` and a text row's `valuesFrom` ([below](#sound-cards)). `logs` adds `logs.subscribe` and the
  `logs` notification ([below](#logs)). `graph-diagnostics` adds the Graph's `diagnostics` and `graph.diagnostic`
  ([below](#graph-diagnostics)). `recovery` adds the health members `attempt`, `retryInMs`, `waitsForStart` and `lastFailure`, the cause
  kind `recovery` with its `attempt` ([below](#node-health)), each type schema's `recovery`
  ([below](#type-schemas)), and the node diagnostics `ear.recovery-attempt`, `ear.readiness-missed` and
  `ear.health-flapping` ([below](#node-diagnostics)). The phase and state `recovering` come without it: a client that
  does not know them draws them as any value it does not know. `naming` adds `title` and `labels` on each node of a
  snapshot, `node.added` and `node.updated`, `node.add`'s `title` and `labels`, and `node.setTitle` and
  `node.setLabel` ([below](#titles-and-labels)).
- **Every enum is open.** `state`, `phase`, `cause.kind`, `waitingFor`'s `kind`, a route's `status`,
  `reason.code`, `applied`, `severity`, a log line's `level` and `source`, a companion's `kind`, a setting row's `kind`, `change`, `defaultFrom` and `valuesFrom`, a
  meter's `kind`, and
  every code may gain values, and the counters' names are an open set. Draw a value you do not know
  neutrally (a state as `starting`'s style, a code as its text, a counter by its name and number),
  and ignore a notification you do not know; never fail on either (`test/protocol/unknown-values.json`). An
  ear-wide diagnostic's `severity` you do not know is drawn as `warning`.
- **A client that sees a higher `protocol`** shows a banner and keeps working with what it
  understands.
- **Protocol 0 clients** keep working: they see `state` as before plus values they do not know
  (`stopped`, `disabled`), every -32602 now carries `data.pointer`, a node added disabled is followed
  by one `node.state` `disabled` repeating its `node.added`, and `node.gone` follows `node.stopped`.

## The Graph

`graph.get` and `graph.subscribe` answer with the Graph (`test/protocol/snapshot.json`):

```json
{"protocol": 1, "features": ["lifecycle", "counters", "companions", "node-text", "reshape", "node.set", "dryRun", "types", "status"],
 "graphFrequency": 48000, "blockSize": 256, "realtime": true, "scheduling": "SCHED_FIFO 88",
 "types": ["card", "file", "white"], "typeSchemaHash": "fnv1a64:0123456789abcdef",
 "counters": {"cycles": 18750, "cutCycles": 39, "stalls": 1, "lostMs": 208},
 "nodes": [
   {"name": "noise", "type": "white", "settings": {}, "inputs": [], "outputs": ["noise.mono"],
    "state": "running", "phase": "running", "since": "2026-11-09T10:00:00.000000Z", "wanted": "running",
    "blockLost": false, "counters": {"missedCycles": 0, "overruns": 0, "repositions": 0, "driverChanges": 0},
    "companions": []},
   {"name": "quiet", "type": "white", "settings": {}, "inputs": [], "outputs": ["noise.mono"],
    "state": "disabled", "phase": "disabled", "wanted": "disabled", "blockLost": false, "disabled": true},
   {"name": "tape", "type": "file", "settings": {"path": "nope/t.wav"},
    "inputs": ["record.left", "record.right"], "outputs": [],
    "state": "failed", "phase": "failed", "wanted": "running", "blockLost": false,
    "reason": {"code": "start-failed", "detail": "cannot open nope/t.wav: No such file or directory"}}],
 "routes": [
   {"from": {"node": "noise", "port": "noise.mono"}, "to": {"node": "rec", "port": "record.left"}, "status": "linked"},
   {"from": {"node": "noise", "port": "noise.mono"}, "to": {"node": "tape", "port": "record.left"},
    "status": "refused", "detail": "the engine removed the link before it was active"}]}
```

| Member | What |
|---|---|
| `graphFrequency`, `blockSize` | The engine's, fixed at boot |
| `realtime`, `scheduling` | Whether the audio thread is realtime, and its policy (`SCHED_FIFO 88`, `SCHED_OTHER`) |
| `types` | The node types ear knows |
| `typeSchemaHash` | The hash of their schemas (feature `types`), opaque; `types.get` answers the schemas ([below](#type-schemas)) |
| `nodes[]` | Each node: `name`, `type`, `settings` (as in `ear.conf`), `inputs` and `outputs` (public ports only; inside banks are never routed: only a companion names one), its [health](#node-health), `disabled: true` when `ear.conf` disables it, its `counters` ([below](#counters)), its `companions` ([below](#companions)), its `status` ([below](#status)) and its `diagnostics` ([below](#node-diagnostics)), and its `title` and `labels` when it has any ([below](#titles-and-labels)) |
| `counters` | The graph's counters ([below](#counters)) |
| `diagnostics` | ear's own diagnostics that no held node carries, each with its code's `severity` (feature `graph-diagnostics`, [below](#graph-diagnostics)); `[]` when there are none |
| `routes[]` | Each route: `from` and `to` (`{node, port}`), `status` (`pending`: an end is not live yet; `linked`; `refused`), `detail` when refused |

One main-loop turn makes the whole snapshot, so its parts agree, the counters, companion lists, status and
diagnostics among them. The example abbreviates: every node carries `counters`, `companions`, `status` and
`diagnostics`.

### Node health

Every node in a snapshot and in `node.added`, and every `node.state`, carries the health members.
The meaning of each phase and state is [architecture.md](architecture.md#the-node-lifecycle)'s.

| Member | Always | What |
|---|---|---|
| `state` | yes | The colour: `starting`, `running`, `stopping`, `stopped`, `disabled`, `failed`, `reconfiguring`, `recovering` |
| `phase` | yes | The exact state: `added`, `configuring`, `configured`, `starting`, `running`, `stopping`, `stopped`, `disabled`, `failed`, `reconfiguring`, `recovering`. Explain by it; colour by `state`. `recovering` is a failed node waiting to try again by itself ([architecture.md](architecture.md#recovery)) |
| `since` | when known | When this phase began, UTC to the microsecond, stamped as the gateway hears it (a snapshot's is the one its phase had when the graph was read) |
| `wanted` | yes | `running`, `stopped` (a stop held in memory) or `disabled` (in `ear.conf`) |
| `blockLost` | yes | The node's block is gone for good; it cannot restart until removed and added, or ear restarts |
| `cause` | `stopping`; `configuring` after a restart, retry or enable | `{"kind"}`: `stop`, `disabling`, `removing`, `restarting` (with `restart: {"kind"}`, the restart's own kind: `settings` with its `keys`, `reshape` with its `keys` and the ports it `added` and `removed`, `action` for `node.restart`, or `fell-back` with its `keys`, `reason` and `detail`), and for `configuring`: `settings` (with `keys`), `reshape` (with `keys`, `added`, `removed`), `action`, `retry`, `enabling`, `fell-back` (with `keys`, `reason`, `detail`), `recovery` (feature `recovery`: the wait of a recovering node ended, with its `attempt`, from 1). `reshape` is a change of settings that changes the node's ports, against the ports of the configuration it ends ([architecture.md](architecture.md#reshapes)). `fell-back` is a change in place that could not finish ([architecture.md](architecture.md#changes-in-place)); its `reason` is `restart-asked`, `deadline`, `resource-refused`, `resource-lost`, `failed` or `restart-requested`, its `detail` the words |
| `keys` | `reconfiguring` | The keys the change in place applies (a supersession adds its own) |
| `next` | `reconfiguring`, when any | The keys changed since the change's commit point, which the node takes once it ends |
| `waitingFor` | once the phase has lasted 2 s | What the node still waits for: a list of `{"kind", "name"?}`, kind `older-node` (a removed or renamed node of its name still closing), `block` (the engine), `companion` (an engine companion, by engine name: `fpp.rtp`), `consumer` (a sink's consumer), `loop` (one of the node's loops not yet running, by its name: `sendspin`), `store` (one of the node's stores not yet opened, by its file's name: `sendspin-kitchen.key`), `recording` (one of the node's recordings not yet opened, by its path: `take1.wav`), `claim` (one of the node's claims not yet granted, by its key: `udp:5004`, while its holder closes), `program` (the node's program not yet started, by the program's name: its executable's last component), `data-loop` (a recovering node's attempt, held until the engine's data loop answers again: [architecture.md](architecture.md#recovery)). Changed at most once a second |
| `reason` | `failed`, `recovering` | `{"code", "detail"}`, code `engine-refused`, `start-failed` or `lost`: the failure the node is in |
| `attempt` | `recovering` | Feature `recovery`: the attempt its wait leads to, from 1, counted since the node last ran a minute unbroken |
| `retryInMs` | `recovering` | Feature `recovery`: what is left of the wait when ear's main loop hands the message to the control port (a `node.state`, or a snapshot read mid-wait), never below 0, so a client whose queue held it back sees a value older by that delay; a client counts down from when the message arrives, not from `since` (ear's clock, which a client cannot compare with its own). `node.start` or `node.restart` skips it |
| `waitsForStart` | `failed`, when true | Feature `recovery`: the node will not try again by itself (its type never does, as `card` and `file`; or its cap of attempts is spent), so it waits for `node.start`, `node.restart` or a change. Absent for a lost block, which no start retries (`blockLost` says so), and on a wedged data loop, where a start fails again at once ([architecture.md](architecture.md#bounds-the-wedged-data-loop-and-the-watchdog)) |
| `lastFailure` | once the node has failed | Feature `recovery`: `{"code", "detail", "t"}`, the newest failure and when ear heard it (UTC to the microsecond), kept in every phase after it, once the node runs again too. The same `t` in every message that carries the failure |

A `node.state` is sent whenever any member changes, never coalesced, and replaces every health
member: a member absent from it is absent now. A normal start is `node.added` (phase `added`) and
three or four `node.state`s within milliseconds.

## Methods

| Method | Params | Result | Refusals (`data.code`) |
|---|---|---|---|
| `graph.get` | none | Graph | none |
| `graph.subscribe` | none | Graph; then every graph notification on this connection | none |
| `levels.subscribe` | none | `{"windowsPerSecond": 30}`; then `levels` notifications | none |
| `types.get` | `{"ifNoneMatch"?}` (feature `types`) | `{"protocol", "hash", "typeSchemas"}`, or `{"protocol", "hash", "notModified": true}` when `ifNoneMatch` is the hash ([below](#type-schemas)) | none |
| `soundCards.get` | none (feature `sound-cards`) | `{"alsa", "cards"}`: the sound cards the kernel lists, read afresh ([below](#sound-cards)) | `sound-cards-timeout` |
| `logs.subscribe` | `{"minLevel"?}` (feature `logs`): `debug`, `info` (the default), `warn` or `error` | `{"epoch", "lines"}`: the ring's lines at `minLevel` or above; then `logs` notifications ([below](#logs)) | none (an unknown level or member is -32602 with its pointer) |
| `node.add` | `{"name", "type", "settings"?, "disabled"?, "title"?, "labels"?}` (`title` and `labels`, feature `naming`) | `{}` | `invalid-name`, `unknown-node-type`, `invalid-settings`, `duplicate-node`, `file-invalid`, `invalid-text`, `stopping` |
| `node.update` | `{"name", "settings", "dropRoutes"?}`: the node's whole new settings; `dropRoutes` (feature `reshape`) removes the routes its new ports strand ([below](#changes-of-ports)) | `{}` | `unknown-node`, `invalid-settings`, `shared-definition`, `file-invalid`, `invalid-text`, `ports-in-use`, `stopping` |
| `node.set` | `{"name", "settings", "dryRun"?, "dropRoutes"?}` (feature `node.set`; `dryRun`, feature `dryRun`): `settings` merged into the node's ([below](#nodeset-and-dry-runs)) | `{"applied"}`, `retuned` and `alsoChanged` (feature `live`: [below](#retunes)), and when its ports change `inPlace` (a reshape's), `ports` and `routesDropped` (a dry run: `routes`) | `unknown-node`, `invalid-settings`, `shared-definition`, `file-invalid`, `invalid-text`, `ports-in-use`, the graph's codes, `stopping` |
| `node.remove` | `{"name"}` | `{}` | `unknown-node`, `shared-definition`, `file-invalid`, `invalid-text`, `stopping` |
| `route.add` | `{"from": {"node", "port"}, "to": {"node", "port"}}` | `{}` | `unknown-node`, `unknown-port`, `wrong-direction`, `file-invalid`, `invalid-text`, `stopping` |
| `route.remove` | `{"from", "to"}` | `{}` | `unknown-route`, `shared-definition`, `file-invalid`, `invalid-text`, `stopping` |
| `node.start` | `{"name"}` | `{"applied"}`: `start` (the stop cleared), `retry` (a failed or recovering node configured afresh, its wait skipped) or `unchanged` | `unknown-node`, `node-disabled`, `not-restartable` (`block-lost`), `stopping` |
| `node.stop` | `{"name"}` | `{"applied"}`: `stop` or `unchanged` (already stopped) | `unknown-node`, `node-disabled`, `stopping` |
| `node.restart` | `{"name"}` | `{"applied"}`: `restart`, `retry` (a failed or recovering node, its wait skipped) or `unchanged` (a restart already under way) | `unknown-node`, `node-disabled`, `not-restartable` (`block-lost`; or `not-started` for a node still `added`), `stopping` |
| `node.disable` | `{"name"}` | `{"applied"}`: `disable` or `unchanged` (already disabled; nothing written) | `unknown-node`, `shared-definition`, `file-invalid`, `stopping` |
| `node.enable` | `{"name"}` | `{"applied"}`: `enable` or `unchanged` | `unknown-node`, `shared-definition`, `file-invalid`, `stopping` |
| `node.invoke` | `{"name", "action", "args"?}` (feature `actions`): one of the node's type actions, `args` an object ([below](#actions)) | `{}`: a trigger once handed to the code, a call once its handler did it | `unknown-node`, `unknown-action`, `invalid-args`, `not-running`, `restarted`, `action-failed`, `action-timeout`, `stopping` |
| `node.setTitle` | `{"name", "title"}` (feature `naming`): `title` a string, or `null` to clear it ([below](#titles-and-labels)) | `{}` once the graph has it | `unknown-node`, `shared-definition`, `file-invalid`, `invalid-text`, `stopping` |
| `node.setLabel` | `{"name", "port", "label"}` (feature `naming`): `port` a port id, `label` a string or `null` | `{}` once the graph has it | `unknown-node`, `unknown-port`, `shared-definition`, `file-invalid`, `invalid-text`, `stopping` |
| `gesture.begin`, `gesture.change`, `gesture.end`, `gesture.cancel` | feature `gestures`: [below](#gestures) | | |
| `graphFile.get` | none | GraphFile | none |
| `graphFile.subscribe` | none | GraphFile; then every `graphFile.changed` | none |
| `graphFile.set` | `{"text", "version"}` | `{}` once the graph runs the text | `file-changed`, `invalid-text`, any code the graph refuses the text with, `stopping` |
| `node.setText` | `{"name", "text", "version"}`: the node's whole statement in knobly | `{}` once the graph runs it | `file-changed`, `file-invalid`, `unknown-node`, `shared-definition`, `invalid-text`, any code the graph refuses it with, `stopping` |
| `node.addText` | `{"text", "version"}`: a new node's whole statement in knobly | `{}` once the graph runs it | `file-changed`, `file-invalid`, `invalid-text`, any code the graph refuses it with (`duplicate-node`, `unknown-node-type`, `invalid-settings`), `stopping` |

**Edits** (`node.add`, `node.update`, `node.set`, `node.remove`, `route.*`, `node.disable`, `node.enable`,
`node.setTitle`, `node.setLabel`, `node.setText`, `node.addText`, `graphFile.set`) are edits of `ear.conf` made at the source, judged before they are kept, and written
behind ([graph-file.md](graph-file.md#edits-at-the-source)). A node whose ports change (a card's
channel count) stays the same node: `node.updated` says its new ports ([below](#changes-of-ports)). An update with the same settings changes nothing. `disabled`, `title` and `label` are not
settings: one of those keys inside `settings` is `invalid-settings`.

**`node.start`, `node.stop` and `node.restart` edit nothing.** They ride with the other requests
in the keeper's order, reach the node framework on the main loop and are answered in the turn that
applies them, after the `node.state` they cause there. They make no file version and send no
`graphFile.changed` or `node.updated`; they work while `ear.conf` has errors; a stop is forgotten
when ear restarts. Each writes an `action` record on standard output before the node records it
causes ([output-records.md](output-records.md#action)). On a failed or recovering node, `node.stop`
changes only `wanted` (one `node.state`, the phase still `failed` or `recovering`; a recovering node's
attempt then rests `stopped`); `node.start` or `node.restart` retries it at once.

**`node.disable` and `node.enable`** edit the node's own `disabled` line, written behind like any
edit. Their effect shows as `node.updated` (`applied` and `disabled`) and the health it causes. No
`action` record: the `graph-file` record says it.

## Notifications

| Notification | Params | When |
|---|---|---|
| `node.added` | the node as in the Graph, with its health (`phase` `added`, or `disabled` for a node added disabled), its `counters` (zero) and `"companions": []` | A node was added |
| `node.updated` | `{"name", "settings", "applied", "disabled"?, "title"?, "labels"?, "retuned"}` (`title` and `labels`, feature `naming`: whole, as `settings` is, absent when none) (`retuned`, feature `live`: the live keys the change moved, `[]` for none: [below](#retunes)), and when its ports changed (feature `reshape`) `"ports": {"added", "removed"}` with its new `inputs` and `outputs`, and on a reshape `inPlace` ([below](#changes-of-ports)); `applied`: `restart`, `reconfigure` (every changed key's row that is not live is marked in place: [architecture.md](architecture.md#restarts-and-changes-of-settings)), `retune` (only live keys changed), `reshape` (its ports changed), `disable`, `enable`, `stored` (a change to a node that stays disabled) or `unchanged` (only its title or labels changed). It is the plan's outcome, never rewritten by what the node then does: a node that cannot take it in place restarts, which `node.state` shows | A node's settings, `disabled`, title or labels changed |
| `node.removed` | `{"name"}` | A node was removed (after `route.removed` for its routes). The client drops the node now |
| `node.state` | `{"name"}` and every health member | Any health member changed |
| `node.stopped` | `{"name", "droppedFrames"}` | Deprecated (removed at protocol 2): everything the node made is gone |
| `node.gone` | `{"name", "droppedFrames"}` | The same, under its protocol 1 name; follows `node.stopped`. `droppedFrames` sums what its sinks dropped |
| `route.added`, `route.removed` | `{"from", "to"}` | A route was added or removed |
| `route.status` | `{"from", "to", "status", "detail"?}` | A route became `pending`, `linked` or `refused` |
| `graphFile.changed` | GraphFile, `"cause"`, `"droppedEdits"?` | `ear.conf`'s state changed |
| `levels` | `{"nodes": {"<node>": {"<port>": [peak, rms]}}}` | 30 times a second, to `levels.subscribe` clients |
| `counters.changed` | `{"graph": {...}, "nodes": {"<node>": {...}}}` | A counter was lost; at most once a second ([below](#counters)) |
| `node.companionsChanged` | `{"name", "companions"}`: the node's whole list | Its list changed: an entry added or removed, a `ready`, or a counter (at most once a second) ([below](#companions)) |
| `node.statusChanged` | `{"name", "fields", "reset"?}` | Status fields changed (at most one per node per 33 ms tick), or with `reset` a configuration closed ([below](#status)) |
| `node.eventRaised` | `{"name", "code", "severity", "t", "args", "msg"}` | The node raised an event ([below](#status)) |
| `node.diagnostic` | `{"name", "code", "subject", "active", "count", "t", "msg", the code's fields, "detail"}` | The framework told one of the node's diagnostics ([below](#node-diagnostics)) |
| `logs` | `{"lines", "missed"?}` (feature `logs`) | New lines at or above the session's `minLevel`; at most one waiting per session ([below](#logs)) |
| `graph.diagnostic` | one entry of the Graph's `diagnostics` (feature `graph-diagnostics`) | ear told an ear-wide diagnostic; to `graph.subscribe` sessions ([below](#graph-diagnostics)) |
| `gesture.changed` | `{"gesture", "phase", ...}` (feature `gestures`) | A gesture began, moved, ended or was aborted, or its tick was refused ([below](#gesturechanged)) |

A client ignores an event naming a node it does not know. After `node.removed` the removed node's
`node.state` (`stopping`, cause `removing`), `node.stopped` and `node.gone` name a node the client
no longer holds and are ignored by it. When the same commit adds a node of that name back, ear
sends none of the old node's health.

### Order

- **A change before the statuses it causes.** `graphFile.changed` first, then the node and route
  events the change causes, then the reply to the request that made it, all in one main-loop turn.
- **One change's events** come in one order: routes removed, nodes removed, nodes updated, nodes
  added, routes added.
- Adding a node: `node.added`, then its `node.state`s. Removing: `route.removed` for each route,
  `node.removed`, `node.state` `stopping` (cause `removing`), the reply; later `node.stopped` and
  `node.gone`.
- A restart: `node.state` `stopping` (cause `restarting`), the reply, then `configuring`,
  `configured`, `starting`, `running` as they happen. With companions, a node's lists ride the same
  stream: [below](#companions). A stop: `stopping`, the reply, `stopped`. A
  start: `starting`, the reply, `running`. A disable: `graphFile.changed`, `node.updated`,
  `node.state` `stopping` (cause `disabling`), the reply, then `disabled`. An enable:
  `graphFile.changed`, `node.updated`, `node.state` `configuring` (cause `enabling`), the reply, then
  as a start. A change in place: `graphFile.changed`, `node.updated` (`applied: "reconfigure"`),
  `node.state` `reconfiguring` (with `keys`), the reply, then `running` (or `stopped`) once it ends,
  or a fallback's `stopping` (cause `restarting`, its own kind `fell-back`) and a restart's
  sequence. A change of ports: `graphFile.changed`, the dropped routes' `route.removed`, `node.updated`
  (`applied: "reshape"` with `ports`), then the restart's or the change in place's sequence
  ([below](#changes-of-ports)).
- **A refused edit announces nothing**: only its reply carries the refusal. A hand edit gives
  `graphFile.changed` with cause `disk` and the events it causes, and no reply; a hand edit the graph
  refuses is announced with `refusal` set.
- **Status before the event it precedes.** Within a node, a `node.statusChanged` with the fields
  written so far comes before a `node.eventRaised` the same writer raised after them, so
  `connection` `connected` reaches a client before `paired`; and a configuration's last values
  come before the `node.state` its loss causes. A reset follows the closing configuration's last
  values; on a restart it comes between `stopping` and `configuring`. A stop, a start and a change
  in place send none.
- **Gestures** ([below](#gestures)): a `gesture.begin`'s reply may overtake the replies of requests
  queued before it on the same socket, which JSON-RPC allows (a begin reads only main-loop state);
  its `gesture.changed` `begin` comes before its reply, in one turn. An end's `graphFile.changed`,
  `node.updated` (`retune`), `gesture.changed` `end`, then its reply. An abort by a related change:
  `gesture.changed` `aborted` before that change's `graphFile.changed` and events.
- **List, then watch.** A subscriber gets every change after its snapshot and none from before it.
  `test/protocol/lifecycle.json` is a node's whole life in order.

## The graph file over the port

```ts
type GraphFile = {
  version: string;              // opaque; changes whenever the text changes
  text: string;                 // ear.conf's text; "" when it is missing or cannot be read
  diagnostics: Diagnostic[];    // any error means the file does not apply
  running?: string;             // the version the graph runs; absent: none yet
  refusal?: Refusal;            // the desired graph refused `version`
  pendingRestart: ("graphFrequency" | "blockSize")[];  // the graph block's rate or block_size differs from the engine's
  writeFailed?: string;         // the disk refused the last write
  nodeTexts?: NodeText[];       // feature node-text: where each node is written; absent while there are errors
};
type NodeText = {
  name: string;
  start: { line: number; column: number };  // its first owned character (a comment line above it is its own)
  end: { line: number; column: number };    // one past its last
  shared?: true;                // written in a snippet: shown, never replaced by node.setText
};
type GraphFileChanged = GraphFile & {
  cause: "edit"                 // an edit through the control port, from any client
       | "disk"                 // ear.conf changed on disk and ear reloaded it (also the boot offer)
       | "write";               // writeFailed was set or cleared
  droppedEdits?: number;        // disk only: accepted edits not yet written, now gone
};
type Diagnostic = {
  severity: "error" | "warning";
  code: string;                 // knobly's ("E2001") or ear's ("ear/include-unsupported")
  message: string;
  line: number;                 // from 1
  column: number;               // from 1, in UTF-16 code units
};
type Refusal = { code: string; message: string; line?: number; column?: number };
```

An absent optional member is left out, never `null`. ear's diagnostic codes are in
[graph-file.md](graph-file.md#diagnostics) (`test/protocol/graph-file.json`).

- **`graphFile.set {"text", "version"}`** replaces the whole text. `version` must be the current
  one (HTTP's `If-Match` pattern), else `file-changed`. A text with errors is `invalid-text` with
  `data.diagnostics`; a text the graph refuses gets the graph's code. The reply comes once the graph
  runs the text; the same text again is `{}` and changes nothing. It creates a missing file.
- **Handling `file-changed`:** another client, or a hand edit, changed the file since your
  version. Never resend your text with the new version blindly (that overwrites their change): take
  the new text, apply your change to it, and send that. The editor keeps the person's draft and
  offers a reload.
- **While the file has errors** every `node.*` and `route.*` edit (and `node.disable`/`node.enable`)
  is `file-invalid`; only `graphFile.set` or a hand edit fixes it. The lifecycle verbs still work.
- **Whole texts:** each change sends the whole text, comments included, to every
  `graphFile.subscribe` client; there is no diff. Never put a secret in `ear.conf`.
- **Write-behind:** the reply comes when the graph runs the edit; `ear.conf` is written after, when
  the keeper has nothing waiting. `graph-file written <version>` on standard output says when it
  landed; a failed write sets `writeFailed` (cause `write`) and is retried after the next accepted
  change. Unwritten edits are lost if ear crashes, or dropped (and counted in `droppedEdits`) when
  a hand edit lands first.

## A node's own text

**A person edits knobly; JSON is the machine API.** `node.add` and `node.update` take settings
as JSON, for scripts; the editor's node panel shows and edits the node's statement as it is in
`ear.conf`, units, `@use` lines, `$variables` and comments included, and its add form takes a new
node's statement, through the feature `node-text` (`test/protocol/node-text.json`):

- **`nodeTexts`** on the GraphFile says where each node's statement is in `text`, in the file's
  node order, from its first owned token to one past its last: knobly's statement, with the comment
  lines right above it and a comment after it on its line. It is present whenever the file reads
  without errors and absent otherwise. A client cuts the node's text from the `text` it holds, so
  the text is never sent twice. A node whose statement is written in a `@snippet` (spliced in by
  top-level `@use` lines, however many) is `shared`: its entry points into the snippet, and
  several names may share one range.
- **`node.setText {"name", "text", "version"}`** replaces the node's own statement (its byte range)
  with `text`, the whitespace around it dropped; every other byte of the file is kept. Its lines
  are written with the file's own line ending (the one ending the statement's first line, else the
  file's first line's), so a CRLF file stays CRLF whatever ending the text came with. The
  candidate is read whole by the file's reader ([graph-file.md](graph-file.md#a-nodes-own-text)),
  so the file's `@set` and `@snippet` lines apply in it and are never changed by it. It may change
  anything in the statement: settings and their spelling, `@use` lines, `$variable` uses,
  comments, `disabled true;`, the type (the graph replaces the node). Where the text went, the
  candidate must hold exactly one top-level `node` statement of the same name, and the statement
  the text starts must end where the text ends: otherwise `invalid-text` with `ear/not-one-node`
  (a statement that runs on past the text, a `{` left open, is told so at the text's end before
  anything else, so it never takes what follows it in the file, whatever a type's settings would
  accept), or `ear/node-renamed` at the name. *Why no rename:*
  routes name the node, so renaming its statement alone would leave them naming a node that is
  gone; a rename is made in the pane, where its routes are renamed in the same text. Removing a
  node is `node.remove`.
- **Checks, in order:** `stopping`; `file-changed` when `version` is not the current one (the
  text was cut from that version: strict, as for `graphFile.set`, whatever changed);
  `file-invalid` while the file has errors; `unknown-node`; `shared-definition` with the shared
  statement's place in `ear.conf`; then the text's own: `invalid-text`, whose `data.diagnostics`
  are **placed in the text sent** (its first line is 1, columns in UTF-16 units, whitespace dropped
  before it counted). A diagnostic the text caused elsewhere (in the body of a snippet it `@use`s)
  is placed at the text's start, or at its end when it is after it, and its message starts with
  its place in `ear.conf` as it stands (`ear.conf 7:5: setting card is given twice`). A candidate
  that reads is judged by the graph like any edit, so the graph's codes come back as they would
  for `graphFile.set`. The node's own text again is `{}` and changes nothing.
- **Accepted,** it is an edit like the others: `graphFile.changed` (cause `edit`, with the new
  `nodeTexts`), the node events it causes, then `{}`; written behind.
- **`node.addText {"text", "version"}`** appends a new node's statement as `node.add` appends:
  after the last top-level statement, through knobly's written layer, so the file's comments and
  layout are kept and nothing else changes. The text, whitespace around it dropped, is written in
  the file's own line ending. knobly parses it alone first, so it can never run into the rest of
  the file (a `{` left open is knobly's error in the text); then the whole candidate is read by
  the file's reader, so `@set` and `@snippet` apply. It must be exactly one `node` statement
  (`ear/not-one-node`); a name already taken, an unknown type or refused settings are the graph's
  codes. Checks: `stopping`, `file-changed` (strict: the text was written against that version's
  `@set` and `@snippet` lines), `file-invalid`, then the text's. Diagnostics are placed in the
  text sent, as `node.setText`'s are. Accepted: `graphFile.changed` (cause `edit`), `node.added`
  and its health, then `{}`. *Why it is part of `node-text`:* the feature came with the same
  release, so no ear announces it without `node.addText`.
- **The editor keeps a draft** across changes elsewhere in the file: while the node's own text in
  each new GraphFile is the one its draft started from, the draft moves onto that version
  ([editor.md](editor.md#the-node-panels-text)).

## Titles and labels

With the feature `naming` (`test/protocol/naming.json`), a node carries what a person reads for it
and its ports, kept in `ear.conf` as its `title` and `label` lines
([graph-file.md](graph-file.md#titles-and-labels)):

```json
{"name": "FamilyRoom", "type": "mix", "title": "Family Room", "labels": {"in1.1": "TV left", "in1.2": "TV right"}, ...}
```

- **Display only.** `title` and `labels` (by port id) are any strings, absent when the node has
  none (never `null` or `{}`). Ids stay what everything names: routes, requests and handles name
  the node by `name` and a port by its id. A label may name a port the node does not have now; a
  client shows it nowhere.
- **`node.setTitle {"name", "title"}`** sets the node's title, `null` clearing it;
  **`node.setLabel {"name", "port", "label"}`** sets one port's label, on a port the node has now
  (`unknown-port` otherwise; clearing a label kept for a port gone is allowed). Each is an edit at
  the source like any other, answered `{}` once the graph has it, after `graphFile.changed` (cause
  `edit`) and `node.updated`. The same value again is `{}` and changes nothing. The one text
  refused is one `ear.conf` cannot hold (a control character other than newline, tab and carriage
  return): `invalid-text` with `ear/unwritable-edit`.
- **A change of only these** restarts and retunes nothing: `node.updated` says it with `applied`
  `unchanged` (`stored` on a disabled node), its `title` and `labels` whole, and no `node.state`
  follows. The same holds for a hand edit of a `title` or `label` line.
- `node.add` takes `title` and `labels`, so a node as `graph.get` shows it can be added back.

## Error codes

Every refusal is -32000 with `data.code`. Its message is the code and what it names.

| `data.code` | When | `data` also has |
|---|---|---|
| `invalid-name` | A node name that is not 1 to 64 of `[A-Za-z0-9_-]` | |
| `unknown-node-type` | `node.add` with a type ear does not know | |
| `invalid-settings` | Settings the node's type refuses; the message carries the type's text (`invalid-settings tape: path: missing`) | `detail`: the refusal in its own words (`missing`); `key` (feature `types`): the key it names (`path`), absent for a rule naming none (`playback or capture: at least one must be above 0`) or settings that are not an object. A client places it under that key's field and never parses the message |
| `duplicate-node` | `node.add` with a name already taken | |
| `unknown-node` | A name no node has (also a route naming one) | |
| `unknown-port` | A route naming a port the node does not have | |
| `wrong-direction` | A route not from an output to an input | |
| `unknown-route` | `route.remove` of a route that does not exist | |
| `stopping` | ear is stopping: every edit and lifecycle verb, even one already queued | |
| `file-changed` | `graphFile.set`, `node.setText` or `node.addText` with a stale `version` | |
| `invalid-text` | `graphFile.set`, or an edit whose candidate text has errors (`node.setText`'s placed in its text) | `diagnostics` |
| `file-invalid` | An edit while `ear.conf` has errors | |
| `shared-definition` | The line the edit must change or remove also makes other nodes or routes; `node.setText` on a node written in a snippet | `line`, `column` |
| `node-disabled` | `node.start`, `node.stop` or `node.restart` on a node `ear.conf` disables | |
| `not-restartable` | `node.start` or `node.restart` on a node whose block is lost; `node.restart` on a node still `added` | `reason`: `block-lost` or `not-started` |
| `ports-in-use` | `node.update` or `node.set` whose new ports drop a port a wanted route names, without `dropRoutes` (feature `reshape`); the message names the node, the ports and how many routes (`ports-in-use desk: play.2 (1 route)`) | `ports`: the dropped ports routes name; `routes`: every such route, `{from, to}` |
| `unknown-action` | `node.invoke`: the node's type has no action of that name (feature `actions`) | `action` |
| `invalid-args` | `node.invoke`: the arguments fail the action's table, as `invalid-settings` fails a node's (`invalid-args amp add: amount: missing`); a trigger takes none | `detail`: the refusal in its own words; `key`: the argument it names, absent for none |
| `not-running` | `node.invoke`: the node cannot take it now; a trigger needs its code driving (`running` or `reconfiguring`), a call a configuration that is configured and not tearing down, so a `stopped` node takes calls | `phase`: the node's phase |
| `restarted` | `node.invoke`: the node's configuration was torn down (a restart, a failure, a removal) before the call ran | |
| `action-failed` | `node.invoke`: the handler refused; the message is its text | `detail`: the same text |
| `action-timeout` | `node.invoke`: the handler did not answer within 10 s; its late answer is dropped | |
| `parameter-held` | An edit (`node.set`, `node.update`, `node.setText`, any other) or a `gesture.begin` would change a key an open gesture holds (feature `gestures`) | `gesture`, `key`, `silentMs`: since the holder's last message about it |
| `not-live` | `gesture.begin` on a key that is not a live ramped decimal | `key`; `change` (`live` for a stepped row: send `node.set`), absent for a key the type lacks |
| `reach-mismatch` | `gesture.begin`: the reach holds a row that is not a live ramped decimal, of another unit, or ranges that do not meet | `line`, `column` (the definition), `with`: each such pair `{name, key, why}`, `why` `kind`, `unit` or `range` |
| `file-refused` | `gesture.begin` while the graph refused the newest text of `ear.conf` | |
| `unknown-gesture` | `gesture.end` or `gesture.cancel` with no open gesture by that id, or a `gesture.end` whose gesture was aborted before its end committed | |
| `not-in-batch` | Any `gesture.*` in a batch: a batch runs whole as keeper steps, and a begin and a tick are not | |
| `notification-only` | `gesture.change` sent with an id: -32600, not -32000 | |
| `sound-cards-timeout` | `soundCards.get`: the list was not read within 2 s; its late list is dropped (feature `sound-cards`) | |

Examples are in `test/protocol/errors.json`:

```json
{"jsonrpc": "2.0", "id": 4, "error": {"code": -32000, "message": "invalid-settings tape: path: missing", "data": {"code": "invalid-settings", "key": "path", "detail": "missing"}}}
{"jsonrpc": "2.0", "id": 8, "error": {"code": -32000, "message": "unknown-port rec:FX", "data": {"code": "unknown-port"}}}
{"jsonrpc": "2.0", "id": 15, "error": {"code": -32000, "message": "not-restartable desk: block-lost", "data": {"code": "not-restartable", "reason": "block-lost"}}}
{"jsonrpc": "2.0", "id": 18, "error": {"code": -32602, "message": "/colour: unknown key", "data": {"pointer": "/colour"}}}
```

## Changes of ports

A change of settings that changes a node's ports with its type kept (a card's `playback`, an
`rtp` node's `channels`) is a **reshape** (feature `reshape`): the node stays, its block is reshaped
and the links of the ports it keeps never go ([architecture.md](architecture.md#reshapes)).

- **`node.updated`** says `applied: "reshape"`, `inPlace` (`true` when every changed key changes in
  place and the node takes it so: `node.state` `reconfiguring`; else a restart, `stopping` with cause
  `restarting`, its own kind `reshape`), `ports: {"added", "removed"}` (whole port names) and the
  node's new `inputs` and `outputs`. A client redraws the node's ports in place: a surviving port
  keeps its wires, a new one comes unwired. A change of ports on a disabled node (`stored`,
  `disable`, `enable`) carries `ports`, `inputs` and `outputs` too, without `inPlace`.
- **Routes to a port that goes.** `node.update` or `node.set` whose new ports drop a port a wanted route names is
  refused `ports-in-use`, with `data.ports` (the dropped ports routes name) and `data.routes` (every
  such route), unless it carries `dropRoutes: true`: then those route lines are removed from
  `ear.conf` in the same edit, so the routes and the change are one commit and one write, and the
  dropped routes' `route.removed` come before `node.updated`. A route line that also makes other
  routes (a snippet `@use`d more than once) is refused `shared-definition`. The keeper judges this
  on its own thread from the node's ports before and after: only the named node's routes are
  checked; a shared `@set` that changes another node's ports with it still gets the graph's
  `unknown-port` for that node's routes, as `graphFile.set`, `node.setText` and a hand edit do.
- **Counters and companions.** The node keeps its counters; its companion list follows its
  configuration as for any restart or change in place ([above](#companions)).

```json
{"jsonrpc": "2.0", "method": "node.updated", "params": {"name": "desk", "settings": {"card": "MOTU", "playback": 4}, "applied": "reshape", "inPlace": false, "ports": {"added": ["play.3", "play.4"], "removed": []}, "inputs": ["play.1", "play.2", "play.3", "play.4"], "outputs": []}}
{"jsonrpc": "2.0", "id": 21, "error": {"code": -32000, "message": "ports-in-use desk: play.2 (1 route)", "data": {"code": "ports-in-use", "ports": ["play.2"], "routes": [{"from": {"node": "kitchen", "port": "from.left"}, "to": {"node": "desk", "port": "play.2"}}]}}}
```

## node.set and dry runs

With the feature `node.set` (`test/protocol/node-set.json`), `node.set {"name", "settings"}` sets
the keys it names and leaves the others: `settings` is a JSON merge patch (RFC 7396) of the node's
settings, `null` removing a key, which then reads its default. It is `node.update` with the node's
settings merged, made at the source like every edit, and refused as one: removing a required key is
`invalid-settings` with the type's text (`invalid-settings rec: path: missing`), a `disabled` key is
`invalid-settings`, settings that are not an object too.

- **It answers with what it applied**: `{"applied"}`, the plan's outcome for the node at the commit
  (`retune`, `reconfigure`, `restart`, `reshape`, `stored`, `unchanged`), with `retuned` and
  `alsoChanged` ([below](#retunes)), never rewritten by what the node then
  does: a node not yet rested takes any change as a restart, and a type may take a change in place
  as one; `node.state` (`stopping` with cause `restarting`) says what happened. When the node's
  ports change it also carries `inPlace` (on a reshape), `ports` (`{"added", "removed"}`) and
  `routesDropped`, the routes `dropRoutes` removed (`[]` for none). The same settings again are
  `{"applied": "unchanged"}` and change nothing.
- **The reply comes at the commit**, after the events it caused, never when the node runs again: a
  client that must wait for audio waits for the node's next `node.state` (`rpc-call.mjs --until`).
- **`dryRun: true`** (feature `dryRun`) makes the candidate and has the graph plan it as for the
  real edit, and answers the same `applied`, changing nothing: no file version, no
  `graphFile.changed`, no node or route event, no write, no record. Every refusal the real edit would
  get, it gets, but one: routes a change of ports would strand are not `ports-in-use` but named in
  the answer's `routes`, the routes the real edit would need `dropRoutes` for. A dry run is advice:
  the real edit is judged afresh, and another client's edit may land between.
- **`dropRoutes: true`**: as for `node.update` ([above](#changes-of-ports)).

```json
{"jsonrpc": "2.0", "id": 10, "method": "node.set", "params": {"name": "desk", "settings": {"playback": 1}, "dryRun": true}}
{"jsonrpc": "2.0", "id": 10, "result": {"applied": "reshape", "inPlace": false, "ports": {"added": [], "removed": ["play.2"]}, "routes": [{"from": {"node": "noise", "port": "noise.mono"}, "to": {"node": "desk", "port": "play.2"}}], "retuned": [], "alsoChanged": []}}
```

### Retunes

With the feature `live`, a row marked live ([writing-a-node-type.md](writing-a-node-type.md#live-rows))
says `change: "live"` in its schema, and a change of it is a **retune**
([architecture.md](architecture.md#retunes)): its value moves in the node's audio at once (ramped
or stepped, as the row's `live` says), with no hook called, no restart and no `node.state`.

- **The outcome is the other keys'.** A change of live keys alone is `applied: "retune"`; a change
  of live keys beside others is the outcome the others ask (`reconfigure`, `reshape`, `restart`),
  its live keys retuned beside it. A disabled node's change stays `stored`, its live keys retuned
  (they play from its enable). A failed node's change of live keys alone is a `retune` and leaves
  it `failed`: only a change of a key that is not live retries it.
- **`retuned`**: on every `node.updated` and every `node.set` answer, dry runs included, the live
  keys the change moved, a family's members by their full key (`trimDb.2`), in key order; `[]` for
  none, as `routesDropped` is. A live key never appears in a health's `keys` or `next`, or in a
  restart cause's `keys`: those name what the lifecycle acted on, so no `node.state` follows a
  retune.
- **`alsoChanged`**: on every `node.set` answer, the other nodes' keys the same edit changed, each
  `{"name", "key"}` in name then key order, `[]` for none. An edit is made at the value's
  definition ([graph-file.md](graph-file.md#edits-at-the-source)), so a `node.set` of a value
  defined by an `@set` changes every node that uses it; a client clicking a live switch says so
  from this list.
- Standard output has a `param` record per retuned node and key ([output-records.md](output-records.md#param)).

```json
{"jsonrpc": "2.0", "id": 11, "method": "node.set", "params": {"name": "amp", "settings": {"gainDb": -12}, "dryRun": true}}
{"jsonrpc": "2.0", "id": 11, "result": {"applied": "retune", "retuned": ["gainDb"], "alsoChanged": []}}
{"jsonrpc": "2.0", "method": "node.updated", "params": {"name": "amp", "settings": {"gainDb": -12}, "applied": "retune", "retuned": ["gainDb"]}}
```

## Type schemas

With the feature `types` (`test/protocol/types.json`), `types.get` answers what every node type
ear knows declares, as its settings table says it ([writing-a-node-type.md](writing-a-node-type.md#the-type-schema)):
everything a client needs to draw a node's settings as a form and say beside each field what a
change does, with no type's name written in the client. The schemas are made from the types at
compile time and encoded once at boot; `types.get` is answered on the control thread from that
encoding, never through the graph's keeper, so it waits on no edit.

- **Fetch once per hash.** The Graph carries `typeSchemaHash`, one hash for the whole set (types
  are compiled in and change only with ear): FNV-1a 64 over the exact bytes of the `typeSchemas`
  encoding, written `fnv1a64:<16 hex>`, opaque to a client. A client that holds a set sends its hash
  as `ifNoneMatch` and gets `{"protocol", "hash", "notModified": true}` when it is the current one.
  `ifNoneMatch` is the only member; any other is -32602.
- **A type**: `name`, `settings` (its rows, in the order its table checks them), `inputs` and
  `outputs` (its routable banks' names in declaration order: inside banks are never on the wire) and
  `reconfigureMs` (how long a change in place may take before it falls back to a restart,
  [architecture.md](architecture.md#changes-in-place)), and with the feature `recovery` its `recovery`: what its failed
  nodes do by themselves ([architecture.md](architecture.md#recovery)), `{"kind"}` with `kind` `backoff` (try again
  after a wait, every type's unless it says otherwise), `none` (failed until asked: `card`'s) or `attempts` (with
  `attempts`, the most tries in a row before it stays failed). `kind` is open: a client that does not know one says
  nothing of what the node does by itself. No type lists `disabled`: it is the framework's key, never a row.
- **A row**: `key`, `kind`, `required` and `change` always; the rest as they apply.
- **A status field** (feature `status`): `name`, `kind` (`flag`, `wholeNumber`, `decimal`, `choice`,
  `text`), `initial` (`null` when it starts unknown), `display` (`panel`, `box` or `callout`: a
  banner while not at its initial value), `flapsAbove` (`{"transitions", "windowMs"}`), and as they
  apply `min`, `max` and `unit` (a number's or a decimal's), `decimals`, `values` (a choice's),
  `maxBytes` (a text's) and `help`. Its writer is not on the wire.
- **An event** (feature `status`): `code`, `severity`, `sentence` (with `{arg}` places) and `args`,
  each `name` and `kind`, and as they apply `min`, `max`, `decimals`, `values` and `maxBytes`.
- **A meter** (feature `meters`, [writing-a-node-type.md](writing-a-node-type.md#meters)): each type schema's
  `meters`, in declaration order, `[]` for a type with none; each `{"name", "kind", "help"}` and a `reduction`'s `max`
  in dB. `kind` is `reduction` (a gain reduction in dB, from 0 to `max`) or `light` (on or off), and open: a client
  draws a kind it does not know as its name and its value in text. Its readings come in the `levels` notification
  ([below](#levels)), never as status.

| Member | What |
|---|---|
| `kind` | What the control port takes for the key: `text` (a JSON string), `wholeNumber` (a JSON integer; a rate is one, in Hz, with `unit` `Hz`, whatever `ear.conf` writes), `decimal` (a JSON number, an integer taken), `flag` (JSON `true` or `false`), `choice` (a JSON string, one of `values`, as a choice status field's is). Open: a client draws a kind it does not know as a JSON value. A kind needs no feature: a client reads it from the schema it asked for |
| `change` | What a change to the key alone asks of the node, from its row's [change mark](writing-a-node-type.md#change-marks): `live` (feature `live`: a [retune](#retunes)), `inPlace` (taken [in place](architecture.md#changes-in-place)) or `restart`. Open |
| `live` | A `live` row's transition: `{"transition": "ramp", "ms": 20}` (the code's view ramps over `ms`) or `{"transition": "step"}` (the next block takes the new value). Open |
| `restartReason` | A `restart` row's reason, one line: what cannot change while the node runs (`shairport-sync reads it only at start`, `card has no change in place yet`). Every built-in type's restart row has one |
| `shapes` | `true` when a change to the key may change the node's ports ([below](#changes-of-ports)) |
| `default` | What an absent key reads, of the row's kind: a whole number, a decimal, a flag, or a choice's name |
| `defaultFrom` | Where an absent key's value comes from instead: `graphFrequency` or `nodeName`. Open |
| `min`, `max`, `unit` | A whole number's or a decimal's range, and its unit when it has one (`channels`, `milliseconds`, `Hz`, `dB`) |
| `decimals`, `taper`, `minIsSilence` | A decimal's hints for a control ([writing-a-node-type.md](writing-a-node-type.md#decimal-rows)), always but `minIsSilence`: the places it shows; how its travel maps to the value, `linear`, `log` or `db` (open); `true` when `min` is silence, shown as -inf |
| `mustBe` | A text's rule in its own words, as its refusal says it |
| `values` | A choice's names, in declaration order: a closed set, the only strings it takes ([writing-a-node-type.md](writing-a-node-type.md#choice-rows)), drawn as a select. On a text row, a hint, as below |
| `values`, `pattern`, `maxLength` | A text's hints for a control: every value it takes (a select), an ECMAScript pattern every good value matches, its most bytes. Hints only: ear judges every value |
| `valuesFrom` | A text's picks read at run time (feature `sound-cards`): `soundCards`, the ids `soundCards.get` lists ([below](#sound-cards)). Open: a client ignores a value it does not know and draws the row as text |
| `onlyWithout` | The key it is refused beside |
| `help` | One line a control shows beside the field |
| `indexed` | `{"by", "from", "max"}`: the row is an [indexed family](writing-a-node-type.md#indexed-families). Its members' keys are `<key>.<n>`, `n` in decimal from `from` (1) to `max` (its count row's maximum) with no sign and no leading zero; the one rule by which a client maps any key ear sends (a node's `settings`, an `invalid-settings` `data.key`) to the family's field. The row's other members are each member's; the count row `by` names how many are active, and a member above it is kept, inactive. Needs no feature, as a kind does |

```json
{"jsonrpc": "2.0", "id": 3, "method": "types.get", "params": {"ifNoneMatch": "fnv1a64:0123456789abcdef"}}
{"jsonrpc": "2.0", "id": 3, "result": {"protocol": 1, "hash": "fnv1a64:9c2e41f07a3b5d18", "typeSchemas": [
  {"name": "rtp", "inputs": [], "outputs": ["stream"], "reconfigureMs": 10000, "recovery": {"kind": "backoff"}, "settings": [
    {"key": "format", "kind": "text", "required": true, "change": "inPlace", "mustBe": "\"L16\" or \"L24\"", "values": ["L16", "L24"]},
    {"key": "channels", "kind": "wholeNumber", "required": true, "change": "restart", "restartReason": "a companion on a resized bank cannot be replaced in place yet", "min": 1, "max": 64, "shapes": true},
    {"key": "rate", "kind": "wholeNumber", "required": false, "change": "inPlace", "min": 8000, "max": 192000, "unit": "Hz", "defaultFrom": "graphFrequency"}]}]}}
```

The hints come from the schema alone: a client says "live" for `live`, "applies in place" for `inPlace`, "restarts
the node" for `restart` with its `restartReason` and "changes the ports" for `shapes`, and asks ear what an edit of several
keys will do with a dry run ([below](#nodeset-and-dry-runs)). `types.json` holds every built-in
type's schema and its hash, and the system tests hold the real ear to it, so a change to a type's
rows changes that fixture in the same commit.

## Actions

With the feature `actions` (`test/protocol/actions.json`), `node.invoke` runs one of a node's type
actions: a request that changes no setting and that nothing redoes after a restart
([writing-a-node-type.md](writing-a-node-type.md#actions)). Each type schema carries `actions`, in
declaration order, `[]` for a type with none; `gain`'s `reset-clip` is the one built-in action.

- **An action**: `name` (kebab-case, never a lifecycle verb's), `by` (`type`; open), `target`
  (`code` for a trigger, `loop` for a call; open), `help`, and `args`: its arguments as setting
  rows ([above](#type-schemas)), with no `change`, `restartReason` or `shapes`; `[]` for a trigger, which takes
  none.
- **A trigger** is answered `{}` once handed to the node's code (its counter moved); the code sees
  it in its next block, and several invokes before a block are one. It is `not-running` unless
  the code drives.
- **A call** is answered with its handler's outcome: `{}`, `action-failed` with its text,
  `restarted` when the configuration was torn down before it ran, `stopping` when ear's stop tore
  it down, or `action-timeout` after 10 s, its late answer dropped.
- **It rides the keeper's order** with every other request, needs no file (it works while
  `ear.conf` has errors), makes no version and sends no `graphFile.changed`. The keeper never waits
  for a handler: its step ends when the action is handed on. The reply to the request (or to the
  batch that holds it) is held on the main loop until every action in it answered, then sent
  behind every event before it. A slow handler holds that client's later requests (one message in
  flight per connection: [below](#per-client-limits-and-stopping)), never another client's or the
  keeper's.
- Each answered `node.invoke` writes an `action` record on standard output, its `result` `ok` or
  the refusal's code ([output-records.md](output-records.md#action)).

```json
{"jsonrpc":"2.0","id":13,"method":"node.invoke","params":{"name":"amp","action":"reset-clip"}}
{"jsonrpc":"2.0","id":13,"result":{}}
{"jsonrpc":"2.0","id":14,"method":"node.invoke","params":{"name":"amp","action":"add","args":{"amount":12}}}
{"jsonrpc":"2.0","id":14,"error":{"code":-32000,"message":"invalid-args amp add: amount: must be a whole number, 1-10","data":{"code":"invalid-args","key":"amount","detail":"must be a whole number, 1-10"}}}
```

## Levels

`levels.subscribe` answers `{"windowsPerSecond": 30}` and then sends `levels` snapshots
(`test/protocol/levels.json`): for every port block that has a window, each public port's sample
peak and RMS, linear, to 4 decimals. Each snapshot is complete: a node missing from it has no level
(gone, or not yet measured). A route carries one mono channel, so **a route's level is its source
port's level**; an input port's level is what arrives there, the sum when several routes mix into
it. Windows are 1/30 s of graph time, on the same clock positions for every block. Levels never
queue: a subscriber always gets the newest snapshot, replacing one not yet written.

With the feature `meters`, each snapshot also carries `meters`: by node, then by meter name, the readings of the type
meters its schema declares ([above](#type-schemas)), in the same window as that node's ports' levels. A `reduction`
reads the window's largest gain reduction in dB, to 1 decimal, from 0 to its `max`; a `light` reads `true` when it was
on in any block of the window, else `false`. A meter with no reading is absent, and so is a node with none: a node
whose window ended with no code running (stopped, or stopping within the window), one that is gone, and a type with no
meters. `meters` is `{}` when no node has a reading. A snapshot is complete, so a meter missing from it reads "no
reading", never its last value; a reading the client's schema does not declare is ignored.

```json
{"jsonrpc":"2.0","method":"levels","params":{"nodes":{"bus":{"in.1":[0.9991,0.5779],"out.1":[0.8913,0.4102]}},"meters":{"bus":{"reduction":4.2},"door":{"reduction":90,"open":false}}}}
```

## Counters

With the feature `counters`, ear reports its diagnostics counters: running totals of what its cycles
state, the graph's and each node's, which never step back and are never reset
([engine.md](engine.md#counters) says what each counts and where, and
[when they are reported](engine.md#reporting-the-counters)). Each is a JSON number.

| Object | Counters |
|---|---|
| The Graph's `counters` | `cycles` (cycles the internal clock started since ear started), `cutCycles` (of them, those the driver cut short: a dropout on every output), `stalls` (times the graph fell behind and lost cycles, one each however many it cut), `lostMs` (the time the cut cycles lost) |
| A node's `counters` | `missedCycles` (cycles its block missed that the driver did not cut), `overruns` (cycles its own work took longer than), `repositions`, `driverChanges`; from its add, across its restarts |

- **On subscribe**, the snapshot carries the graph's counters and each node's, read in the turn
  that makes it. `node.added` carries the node's, zero. A change of its ports keeps the node and its
  counters ([below](#changes-of-ports)). So a client holds every node's counters from the moment it
  holds the node.
- **`counters.changed`** (`test/protocol/counters-changed.json`) carries the graph's counters
  whole and, under `nodes`, the whole counters of each node whose counters changed since the last
  one. It is sent at most once a second, and only when a counter was lost (`cutCycles`, `stalls` or
  a node's): `cycles` moves every cycle and is never a change alone. It is a sample, not a record
  of each change: a client replaces the counters it names. It rides the graph's one ordered
  stream, so a node it names was added before it, and it may repeat what a snapshot already said.
- **A gone node.** A client drops a node, and its counters, at `node.removed`. A `counters.changed`
  may still name it while it closes; like every event naming a node the client does not hold,
  that is ignored. Its last counts reach standard output only
  ([output-records.md](output-records.md#diagnostic)).
- **The names are an open set:** a counter a client does not know is shown by its name and number.
- A client that wants "since I looked" keeps what it last saw and subtracts; there is no reset.

## Companions

With the feature `companions`, each node lists its **companions**: the hidden helpers that carry its
audio to and from non-realtime code, a sound card's playback and capture, an RTP receiver, a
pipe receiver, a sink, a source ([engine.md](engine.md#companions-in-a-nodes-list) says what each is and when
it is ready). A companion is never a node: never in `nodes`, never routed (its name has a `.`,
which no node's has), never metered. `test/protocol/companions.json` shows a list's whole life.

```json
{"jsonrpc": "2.0", "method": "node.companionsChanged", "params": {"name": "desk", "companions": [
  {"name": "desk.playback", "kind": "card-playback", "bank": "to_card", "ready": true},
  {"name": "desk.capture", "kind": "card-capture", "bank": "from_card", "ready": false}]}}
{"jsonrpc": "2.0", "method": "node.companionsChanged", "params": {"name": "rec", "companions": [
  {"name": "rec.writer", "kind": "sink", "bank": "writer", "ready": true, "dropped": 4096}]}}
```

| Member | What |
|---|---|
| `name` | `<node>.playback`, `<node>.capture`, `<node>.rtp`, `<node>.pipe` (the engine node's name, as `waitingFor` names it); a sink's or source's `<node>.<bank>` |
| `kind` | `card-playback`, `card-capture`, `rtp-receiver`, `pipe-receiver`, `sink`, `source`; an open set |
| `bank` | The node's inside bank it joins |
| `ready` | A card or an RTP or pipe receiver once linked and running, a sink once its consumer began, a source always; a companion a change in place is replacing, until its replacement is |
| `retiring` | `true` on a companion a change in place replaces make-before-break (an engine companion, a sink or a source), until the commit point destroys it or moves its bank to its replacement ([writing-a-node-type.md](writing-a-node-type.md#make-before-break), [#sinks-and-sources-in-a-change](writing-a-node-type.md#sinks-and-sources-in-a-change)): listed just before its replacement, which shares its name for a moment; absent otherwise |
| `dropped` | A sink only: frames its ring had no room for since this configuration made it |
| `shortfall` | A source only: frames played as zeros while its writer was not idle, since this configuration made it |

- **Where.** Every node of a snapshot carries `companions`, its list in the order its type asked
  for them, read with the rest; `[]` for a node with none (`white`, `sendspin`), not yet
  configured, failed or disabled. `node.added` always carries `[]`: a node is added before it is
  configured.
- **`node.companionsChanged`** carries the node's whole list and replaces the one the client holds.
  It is sent when an entry is added or removed or its `ready` changes, at once and in order with
  the node's health: after the `configuring` that asked for the list; before the `node.state` a
  companion's readiness allows (a client never sees a node `running` with a companion it believes
  not ready); and the empty list after the `node.state` that began a teardown (a restart's,
  failure's, disable's), so a failure is never held back for it. A stop keeps the configuration,
  so its list: a stop and a start send none. It is also sent when a `dropped` or `shortfall`
  moved, at most once a second per node and at most 1.1 s behind. The same list is never sent
  twice for a node. A change in place that replaces a companion sends the list as the replacement
  is asked for (a make-before-break's old entry `retiring`, the new one not ready), as it becomes
  ready, and as the commit point drops the retiring entry, all before the `node.state` `running`
  that ends the change.
- **Counters per configuration.** `dropped` and `shortfall` count from the configuration that made
  the companion: a restart's next list starts from zero. They are never in `counters` or
  `counters.changed`, whose counters run from the node's add and never step back
  ([above](#counters)); `node.gone`'s `droppedFrames` is the node's sum over its whole life.
  Standard output says each drop too, as `ear.sink-dropped` and `ear.source-shortfall`
  ([output-records.md](output-records.md#diagnostic)).
- **A name the client does not hold** is ignored, like every event naming a node it does not
  know. Nothing is sent for a removed node's companions after its `node.removed`, whatever its
  list says; a node of that name added again starts from its `node.added`'s `[]`. A newer node replacing an older one of
  its name speaks for the name: the older one's list is never sent.
- **Open set.** A kind the client does not know is drawn by its own text; a member it does not
  know is ignored. A node held without `companions` (from an ear without the feature) has none
  to show.

## Status

With the feature `status` (`test/protocol/status.json`), each node carries its **status**: every
field its type declares ([type schemas](#type-schemas)), each at its value now, `null` while
unknown (a choice starts unknown), else a flag, a number or a text (a choice's value is its text).
`{}` for a type with none. `node.added` carries every field at its initial value, so a client need
not fetch the schema to show a new node. A node's status belongs to its configuration
([architecture.md](architecture.md#status-and-events)).

- **`node.statusChanged`** `{"name", "fields"}`: the fields changed since the node's last, each at
  its value now; a client merges them into the node's status. At most one per node per tick (30 a
  second), carrying the latest values. With `"reset": true` it carries every field at its initial
  value and replaces the node's status: the configuration closed (a restart, a failure, a removal,
  a disable).
- **`node.eventRaised`** `{"name", "code", "severity", "t", "args", "msg"}`: something the node says
  happened, `severity` `info`, `warn` or `error` (open), `t` when it was written (UTC, microseconds; raised from the node's code, when its cycle began),
  `args` by name and `msg` the type's sentence with each place filled. It changes nothing in the
  graph. Paced per node: 32 at once, then one a second; those held back are counted in the node's
  `ear.events-dropped` diagnostic.

```json
{"jsonrpc":"2.0","method":"node.statusChanged","params":{"name":"kitchen","fields":{"connection":"connected","pairingCode":"123-456"}}}
{"jsonrpc":"2.0","method":"node.eventRaised","params":{"name":"kitchen","code":"pairing-failed","severity":"warn","t":"2026-11-08T10:01:52.004211Z","args":{"reason":"pairing-code-mismatch"},"msg":"pairing failed: pairing-code-mismatch"}}
```

A status change or an event naming a node the client does not hold is ignored; a superseded node's
(an older node of a name still closing) is never sent.

## Node diagnostics

With the feature `status` (`test/protocol/diagnostics.json`), each node carries its `diagnostics`:
what the framework observes about its machinery ([output-records.md](output-records.md#diagnostic)),
kept per **code and subject** (the field, loop, claim, hook or companion it is about; `""` for a code
without one) for the node's life, a restart included. Each entry has `code`, `subject`, `active`,
`count`, `t` (when it was last said), `msg`, its code's fields (`ms`, `transitions`, `windowMs`,
`companion`, `frames`, ...) and `detail`, the sentence alone, so a client never parses `msg`.

- A **condition** (`ear.claim-wait`, `ear.status-flapping`, `ear.health-flapping`) is sent `active: true` when it begins
  and `active: false`, same code and subject, when it ends; `count` is how many times it became
  active.
- An **observation** (every other code) is always `active: false` and only joins the list; `count`
  is how many times the node saw it.
- **`node.diagnostic`** carries one entry with `name`: a client replaces its entry of the same code
  and subject, or appends it. `count` is as sent.

```json
{"jsonrpc":"2.0","method":"node.diagnostic","params":{"name":"kitchen","code":"ear.status-flapping","subject":"connection","active":true,"count":2,"t":"2026-11-08T10:02:11.120400Z","msg":"node kitchen ear.status-flapping: connection flapping: 14 changes in 10s","transitions":14,"windowMs":10000,"detail":"connection flapping: 14 changes in 10s"}}
```

The codes are open: a client draws one it does not know by its `msg`, badges it while `active`, and
needs no per-code knowledge. Which go on the wire: every node diagnostic NodeHost keeps, CounterWatch's
`ear.sink-dropped` and `ear.source-shortfall` among them. `ear.node-missed-cycles` stays on standard
output (the node's `counters` say it), and so does a node's `ear.internal-error` (the node's `lost`
reason says it). A superseded node's diagnostics never reach the wire as its own; its records still reach standard
output, and its leaked configuration is an ear-wide entry ([below](#graph-diagnostics)), as are the diagnostics that
name no node.

## Gestures

Feature `gestures`: a hand dragging a live ramped decimal (a fader, a knob) moves the audio at
every tick and writes `ear.conf` once, at its end ([architecture.md](architecture.md#gestures) is
how the main loop keeps them). A script never needs one: `node.set` moves a live row, and a
gesture is for hands.

| Method | Params | Result | Refusals (`data.code`) |
|---|---|---|---|
| `gesture.begin` | `{"name", "key"}` | `{"gesture", "value", "reach", "min", "max", "decimals"}` | `unknown-node`, `not-live`, `reach-mismatch`, `parameter-held`, `file-invalid`, `file-refused`, `stopping`, `not-in-batch` |
| `gesture.change` | `{"gesture", "seq", "value"}`: a notification only | none | sent with an id: -32600 with `data.code` `notification-only`; in a batch `not-in-batch`; a refused value is `tick-refused` (below) |
| `gesture.end` | `{"gesture", "value"?}`: no `value` ends at the last accepted | `{"value"}`, what was committed | `unknown-gesture`, `stopping`, `not-in-batch`; `invalid-settings`, `file-invalid` or the graph's codes, after which the gesture is aborted (`refused`) |
| `gesture.cancel` | `{"gesture"}` | `{}` when sent with an id | `unknown-gesture`, `not-in-batch` |

```json
{"jsonrpc":"2.0","id":9,"method":"gesture.begin","params":{"name":"amp2","key":"trimDb.1"}}
{"jsonrpc":"2.0","id":9,"result":{"gesture":"5d0c…","value":0,"reach":[{"name":"amp2","key":"trimDb.1"},{"name":"amp2","key":"trimDb.2"}],"min":-24,"max":24,"decimals":1}}
{"jsonrpc":"2.0","method":"gesture.change","params":{"gesture":"5d0c…","seq":1,"value":1.5}}
{"jsonrpc":"2.0","id":10,"method":"gesture.end","params":{"gesture":"5d0c…","value":1.5}}
{"jsonrpc":"2.0","id":10,"result":{"value":1.5}}
```

- **The reach.** A gesture moves every pair whose value is defined where the asked pair's is
  ([graph-file.md](graph-file.md#reaches)): `amp2`'s `trimDb.1 $trim; trimDb.2 $trim;` move
  together. Every reached row must be a live ramped decimal of one unit whose ranges meet; `min`
  and `max` are their intersection and `decimals` the fewest. A key the type declares and the file
  does not give reaches only its node, at the row's default. A node with no configuration (stopped,
  failed, disabled) can be held: its live values move and seed its next configuration. So can a
  family's member above its count (`trimDb.3` at `channels 2`): its value plays from the first
  sample of the channel a later reshape makes active.
- **The id** is 32 hex digits, 128 random bits, never reused. Holding it is the credential: any
  session may end or cancel a gesture by its id, so an editor that reconnected after a network drop
  ends its old session's gesture with the id it kept. Ticks are the owner's alone.
- **Ticks.** `seq` counts from 1 per gesture; a tick not above the last taken is dropped. Each
  reached node judges the value: its row's range, then its type's check with the node's live
  values, every other open gesture's hand value among them, in place, so two gestures on rows one
  check binds never play a pair it refuses. A refused value is told to the owner as `tick-refused`
  (at most once a second) and the last accepted value plays on. An accepted one moves every reached
  node's slots at once.
- **The end** commits the value (the one given, else the last accepted) rounded to `decimals`,
  half away from zero, at its definition, every reached node in one commit (a `retune`). An end
  equal to the committed value writes nothing and plans nothing. Any refusal of an end aborts the
  gesture (`refused`): its slots go back to the committed value, and the client begins again.
- **Silence.** While a hand holds a control still, repeat the last tick at least every 10 s. A
  gesture whose owner sent nothing about it for 30 s (a frozen tab, a peer that vanished, a proxy
  that dropped the connection) is ended by ear as released (`end` with `reason` `stale`),
  committing its last accepted value; so is each gesture of a session that closed
  (`session-closed`), once the requests it queued before closing have run. A key held by a silent
  owner is refused `parameter-held` with the holder's silence in `data.silentMs`.
- **Stopping.** From `SIGTERM` begins and ends get `stopping`; open gestures are dropped, never
  committed, and the clients are closed with 1001.

### gesture.changed

```json
{"jsonrpc":"2.0","method":"gesture.changed","params":{"gesture":"g4","phase":"begin","value":-6,"reach":[{"name":"amp","key":"gainDb"}]}}
{"jsonrpc":"2.0","method":"gesture.changed","params":{"gesture":"g4","phase":"change","value":-4.25}}
{"jsonrpc":"2.0","method":"gesture.changed","params":{"gesture":"g4","phase":"end","value":-3.5,"reason":"session-closed"}}
{"jsonrpc":"2.0","method":"gesture.changed","params":{"gesture":"g4","phase":"aborted","reason":"cancelled","value":-6}}
{"jsonrpc":"2.0","method":"gesture.changed","params":{"gesture":"g4","phase":"tick-refused","code":"invalid-settings","key":"gainDb","detail":"must be a number of dB from -90 to 24"}}
```

- One notification per gesture, never per reached key; `begin` carries the reach, and a `change`
  at most every 33 ms, the newest.
- **Who gets each.** The owner never gets its own `begin` or `change`; every other `graph.subscribe`
  session does. `end` and `aborted` go to every `graph.subscribe` session and to the owner whatever
  its subscriptions (a script that never subscribed still learns its gesture was aborted or
  released), and to a session that ended or cancelled it by its id. `tick-refused` goes to the owner
  alone.
- `end`'s `reason`, when ear ended it for its owner: `session-closed`, `stale`. `aborted`'s `reason`:
  `hand-edit`, `file-saved`, `edited`, `cancelled`, `refused`, `crossed` (its hand no longer passes
  its node's check beside the other values: [below](#gestures-and-the-graph-file)), `node-removed`,
  `key-removed`, with
  `value` (what the slots returned to) but after `hand-edit`, `file-saved` and `edited`, whose
  `node.updated` gives it. Both enums are open.
- **The graph's `gestures`.** Each node of a snapshot, and of `node.added` (always `[]`), carries
  `gestures`: the open gestures moving its keys, `{"gesture", "key", "value"}` with the hand's value.
  Fold them: `begin` adds one per reached key, `change` sets their `value`, `end` and `aborted` remove
  them, `tick-refused` changes nothing.

### Gestures and the graph file

| Lands during a gesture | What happens |
|---|---|
| A hand edit or `graphFile.set` related to it ([graph-file.md](graph-file.md#reaches)) | aborted (`hand-edit` or `file-saved`) before the change's `graphFile.changed`; the change committed; then each reached slot set to its node's new value, so the audio ramps once |
| Another edit that changes its reach without changing a held value (`node.set` giving another node `trimDb.1 $trim`, `node.addText` of a node using `$trim`) | aborted (`edited`), before the change's events |
| `node.set`, `node.update`, `node.setText` (any edit) changing a held key's value | refused `parameter-held` |
| An edit of other keys of a reached node | applied, whatever its outcome: a change in place keeps the slots; a restart seeds the new configuration from the live values |
| A change retuning other keys of a reached node to values its type's check refuses beside the hand, or another gesture's abort or cancel leaving the hand crossing the committed values (`lowHz` held above a `highHz` that goes back) | applied; aborted (`crossed`) and set back first, so the pair never plays |
| A committed change that makes a reached member inactive (a reshape lowering `channels`) | applied; aborted (`key-removed`) |
| `node.remove`, a rename or a replacement of a reached node | applied; aborted (`node-removed`) |
| `node.disable`, `node.enable`, or the reached node failing, restarting, stopping, starting | nothing: ticks move the live values, which seed its next configuration |
| A change not related to it (route edits always) | nothing |
| A hand edit with errors, or one the graph refuses | every open gesture aborted (`hand-edit`): no end could commit onto it |
| A dry run | never judged |
| Any of these aborting a gesture whose `gesture.end` was read but not yet committed | the abort wins: the end commits nothing and is answered `unknown-gesture` |

A `gesture.begin` while the newest text ear knows has errors is `file-invalid`, and while the graph
refused it `file-refused`.

## Sound cards

With the feature `sound-cards` (`test/protocol/sound-cards.json`), `soundCards.get` answers the sound cards the kernel
lists, so a client can offer the `card` node's `card` setting as a pick ([node-types.md](node-types.md#card)). It is
read afresh on each request, from `/proc/asound` and `/dev/snd`, never by opening a device; nothing is read at boot,
nothing is cached, and no notification says a card came or went: a client asks when its pick opens and on its own
Refresh. *Why no hotplug:* ear moves by events, not polling ([architecture.md](architecture.md#threads)), the kernel
offers a container no event for a card it can see, and a card that appears in a pod cannot be opened before the pod
restarts anyway, which `reachable` says.

```json
{"jsonrpc":"2.0","id":7,"method":"soundCards.get"}
{"jsonrpc":"2.0","id":7,"result":{"alsa":true,"cards":[
  {"index":0,"id":"PCH","driver":"HDA-Intel","name":"HDA Intel PCH","longName":"HDA Intel PCH at 0xf7f10000 irq 32",
   "reachable":true,"playback":{"open":false},"capture":{"open":false}},
  {"index":1,"id":"D24Ao","driver":"USB-Audio","name":"MOTU 24Ao","longName":"MOTU 24Ao at usb-0000:00:14.0-7, high speed",
   "reachable":false,"playback":{"open":false,"channels":24,"rates":[44100,48000,88200,96000]},
   "capture":{"open":false,"channels":24,"rates":[44100,48000,88200,96000]}}]}}
```

| Member | Always | What |
|---|---|---|
| `alsa` | yes | `/proc/asound` exists: the kernel has ALSA loaded. `false` with `cards: []` on a host with no sound module (a Talos node before `snd_usb_audio` loads, CI's runners) |
| `cards` | yes | In the order `/proc/asound/cards` lists them |
| `index` | yes | The ALSA card index. Shown only, never a setting: it moves between boots |
| `id` | yes | The card id, what the `card` setting takes (`/proc/asound/cards`' name in brackets) |
| `driver`, `name`, `longName` | yes | `/proc/asound/cards`' driver, short name and second line, made safe as a status text is (`""` for a missing second line) |
| `settable` | when `false` | The id is one the `card` setting refuses. The kernel makes only letters and digits (with `_`, `-` and a `_<n>` suffix for a clash), but a driver's `id` module option is copied as given |
| `reachable` | yes | ear's own `/dev/snd` holds the card's `controlC<n>` and each listed direction's `pcmC<n>D0p` or `pcmC<n>D0c`. `false` in a pod whose card came on after the container started: the kernel lists it, but ear cannot open it until the pod restarts ([the `ear-on-talos` skill](../.claude/skills/ear-on-talos/SKILL.md)) |
| `playback`, `capture` | when the card has PCM device 0 in that direction (`pcm0p`, `pcm0c`) | ear opens device 0 only (`hw:CARD=<id>,DEV=0`). `open`: a substream of it is open, by any process, ear's own card node among them (its `sub*/status` is not `closed`; one that cannot be read counts as closed). `channels` (the most across its altsets) and `rates` (every listed rate across them, ascending) only where the kernel says them without opening the device: a USB card's `stream0`. A continuous range (`Rates: 8000 - 192000 (continuous)`) adds no rate. The MOTU 24Ao's own rates have not been read off a `stream0` yet: the example's are an example |

**The schema hint.** The `card` type's `card` row says `"valuesFrom": "soundCards"`: a client may offer the ids
`soundCards.get` lists as that text's picks. It is a hint, as a text row's `values` and `pattern` are
([above](#type-schemas)), never a rule: a card not plugged in yet is still a good value, so a pick takes free text too,
and ear judges every value as before. *Why not `values`:* the schemas are compiled in, encoded once at boot and fetched
once per hash; a list read from the kernel would change the hash with every plug, and `values` on a text row means
every value the row takes, which a card list is not.

**In use by which node** is the client's to say, from the Graph it holds: a node uses card `x` when its type's schema
has a row with `valuesFrom: "soundCards"` whose key its `settings` give as `x`. No type's name is written in the client,
and the fact keeps its one home, the graph. `open` says what the graph cannot: the device is open, by ear's running card
node or by another program.

**Its bound.** The list is read off the control thread and the main loop, on a thread of its own
([architecture.md](architecture.md#threads)), because a read of a USB card's `stream0` or of a substream's `status`
waits on the card driver's locks: the `stream0` read takes the card's `chip->mutex` and the `status` read the PCM's
`open_mutex`, which a card's open, close and `hw_params` hold across USB control transfers (each up to 5 s on a device
that stops answering; read in Linux 6.12's `sound/usb/proc.c`, `sound/usb/endpoint.c` and `sound/core/pcm.c`, not
measured on the MOTU). `/proc/asound/cards` and the `stat`s take no such lock. So the control thread times each request:
one not answered within **2 s** is refused `sound-cards-timeout`, and a list that comes later is dropped. One read runs
at a time: a request taken while one is in flight waits for it with its own 2 s, never starting a second read behind a
held one, and the next request after it answers starts a new read. Every other request is answered meanwhile; a
message holding a `soundCards.get` (a batch, or one behind it in the connection's FIFO) waits for its answer, as one
waits for any reply. The answer is at most a few KiB.

**Batches.** `soundCards.get` is answered on the control thread, never through the keeper (as `types.get`); in a batch
it answers in its place with the rest, once its list (or its refusal) and the batch's other results are in. It takes no
params: `{}` or none; any member is -32602.

**A client without the feature** never calls `soundCards.get` and ignores `valuesFrom` (an unknown member ear sends):
it shows a plain text field, as before. `protocol` stays 1.

## Logs

With the feature `logs` (`test/protocol/logs.json`), `logs.subscribe {"minLevel"?}` answers with the lines ear keeps
and then sends `logs` notifications of each line after them: every `log` record standard output writes
([output-records.md](output-records.md#log)), a program's lines (shairport-sync's), a library's on captured standard
error (sendspin-cpp's), PipeWire's and alsa-lib's, and a type's own. Exactly the records standard output writes, after
its pace, so the wire and `kubectl logs` agree line for line, a flooding library is held back on both, and `heldBack`
says so. It is a stream a session opts into, as levels are, so a script that follows the graph
(`rpc-call.mjs --follow`) gets no flood. `minLevel` is the session's, given at `logs.subscribe`. **A second
`logs.subscribe` replaces the first**: it answers afresh with the whole ring at its new `minLevel` (lines the session
already holds come again, by the same `seq`), and every later `logs` follows at that level; the session still has one
cursor and one slot.

```json
{"jsonrpc":"2.0","id":3,"method":"logs.subscribe","params":{"minLevel":"warn"}}
{"jsonrpc":"2.0","id":3,"result":{"epoch":"3f9c0a71d2e4b856","lines":[
  {"seq":3,"t":"2026-11-09T10:00:01.020000Z","level":"error","source":"pipewire","topic":"spa.alsa","text":"'hw:CARD=D24Ao,DEV=0': playback open failed: No such device"},
  {"seq":4,"t":"2026-11-09T10:00:01.030000Z","level":"warn","source":"shairport-sync","topic":"stderr","node":"kitchen","text":"warning: could not set realtime priority"}]}}
{"jsonrpc":"2.0","method":"logs","params":{"lines":[
  {"seq":39,"t":"2026-11-09T10:00:01.380000Z","level":"warn","source":"shairport-sync","topic":"stderr","node":"kitchen","text":"warning: lost sync","heldBack":8}]}}
{"jsonrpc":"2.0","method":"logs","params":{"lines":[],"missed":180}}
```

**A line** is the `log` record, member for member, without the envelope (`v`, standard output's `seq`, `kind`),
`msg` and `unattributed`, and with the wire's own `seq`:

| Member | Always | What |
|---|---|---|
| `seq` | yes | Counts from 1 per run of ear (per `epoch`), one per line kept, so a client tells a line it already holds |
| `t` | yes | When the line was written, UTC to the microsecond (the record's `t`) |
| `level` | yes | `debug`, `info`, `warn`, `error`; open: a client draws a level it does not know as `info` |
| `source` | yes | `stdout`, `stderr`, `pipewire`, `alsa-lib`, `ear`, a type's name, a program's name; an open set |
| `topic` | when set | A library's sub-source (`spa.alsa`), a log code, a program's `stdout` or `stderr` |
| `node` | when attributed | The node it is attributed to; absent: unattributed (the record's `unattributed: true`) |
| `text` | yes | The text, at most 4096 bytes (a program's line 1024, the engine's ring 1024, as standard output's), never interpreted: it may hold a library's escape codes (`\u001b[1m`), which a client shows as text |
| `cut` | when cut | The text was longer than its bound |
| `heldBack` | after a flood | Lines of this node or source the pace held back just before this one ([output-records.md](output-records.md#log)) |

`epoch` is 16 hex digits, random per run of ear: a client that reconnects to the same run drops the lines it holds by
`seq`, and one that sees a new epoch knows ear restarted. `missed` counts lines this session was due (at its `minLevel`
or above) and never got, because they left the ring before it could take them; it is absent when 0, and never in the
answer, which is the ring as it is.

**The ring.** ear keeps the last **500 lines and at most 256 KiB** of their encoded text, one ring for every session,
the oldest leaving first: enough for a boot's lines and a few minutes of a quiet graph, so an editor opened after a
failure sees why (`kubectl logs` keeps the whole history). It holds every line from ear's first record, before the
port opens. Each session reads it through a cursor of its own:

| What | Bound | Policy |
|---|---|---|
| A session's `logs` | at most one waiting, in a slot of its own beside its queue | while one waits unwritten, new lines wait in the ring behind the session's cursor; once it is written, the next takes up to **128 lines and 64 KiB** from the cursor |
| How often | the control thread drains the ring on the feed's bell, at most once per **33 ms** | so at most 30 `logs` a second per session |
| A slow session | never closed for logs | a line that leaves the ring before the session's cursor reached it is counted in the next `logs`' `missed`; the 256-message bound ([below](#per-client-limits-and-stopping)) never counts a `logs` |
| `minLevel` | per session | lines below it are never sent to that session and never counted as missed |

The pace lets through about one line a second per node and source after its bursts, and a session takes up to 3,840
lines a second, so `missed` stays 0 on any graph ear runs today; a slow client loses lines, never its connection. *Why a
ring and a cursor, not a queue per session:* one copy of each line for every session, the newcomer's history and a slow
reader's backlog are the same thing, and a log flood can never close a client: logs are the least important thing on
the port, and closing an editor over them would lose its graph view too.

**Order.** Lines are not ordered with the graph's events: they cross to the control thread beside the gateway, not
through it ([architecture.md](architecture.md#the-feed-beside-the-gateway)), as they never were ordered with notes and
states ([writing-a-node-type.md](writing-a-node-type.md#the-node-handle)). *List, then watch* holds: the answer's
`lines` is the ring at its answer, and every later line follows it. `logs.subscribe` is answered on the control thread,
never through the keeper; in a batch it answers in its place with the rest.

**Security.** Logs carry what peers and libraries say (server names, URLs, a sender's device name). Port 7777 has no
login and already hands out `ear.conf` whole, so a line holds nothing a client cannot already reach, but anyone on the
network reads ear's logs as `kubectl logs` does; the maintainer accepted that with the design (2026-11-29). The port's login
is its own unbuilt work ([architecture.md](architecture.md#not-built-yet)).

**A client without the feature** never calls `logs.subscribe` and gets no `logs`. `protocol` stays 1.

## Graph diagnostics

With the feature `graph-diagnostics` (`test/protocol/graph-diagnostics.json`), the Graph carries `diagnostics`: ear's
own diagnostics that no held node carries, kept per code and subject for the run, each entry as a node diagnostic's
([above](#node-diagnostics)) with no `name` and with a `severity`: `{"code", "subject", "severity", "active", "count",
"t", "msg", the code's fields, "detail", "node"?}`. `graph.diagnostic` carries one entry: a client replaces its entry of
the same code and subject, or appends it. `[]` when there are none.

`severity` is `error` or `warning`, set by ear per code (the table's Severity), so a client tones an entry (a banner, a
list's mark) by it and names no code: `error` is a condition only a restart of ear recovers (or one that ends the
process), `warning` everything else.
It is open: a client draws a severity it does not know as `warning` (`test/protocol/unknown-values.json`).

| Code | Severity | Kind | Subject | Fields | From standard output's |
|---|---|---|---|---|---|
| `ear.main-loop-stalled` | `warning` | condition: `active: true` at the stall, `false` once the heartbeat came back | `""` | `ms` (the stall's age at the look, then the gap), `in`? | `ear.main-loop-stalled`, ended by `ear.main-loop-resumed` (the entry's `msg` then the resume's record's) |
| `ear.data-loop-wedged` | `error`: only a restart of ear recovers it | condition that never ends: `active: true` until ear restarts | `""` | `ms` | `ear.data-loop-wedged` |
| `ear.graph-lost-cycles` | `warning` | observation; `count` the records | `""` | `cycles`, `stalls`, `ms`, `totalCycles` (the last record's) | `ear.graph-lost-cycles` |
| `ear.internal-error` | `error` when fatal, else `warning` | observation; with `fatal`, the process ends after it and a client may never get it | the callback | `callback`, `fatal`? | `ear.internal-error` without a node |
| `ear.close-overdue` | `warning` | condition: `active: true` while a configuration of a node the wire no longer holds (removed, or superseded by a newer node of its name) is leaked, `false` once each closed late | the node's name | `node` (the name it had), `ms` at its end | `ear.close-overdue`, ended by `ear.close-late`, of a gone or superseded node; a held node's leak becomes one when its name is removed |

```json
{"jsonrpc":"2.0","method":"graph.diagnostic","params":{"code":"ear.main-loop-stalled","subject":"","severity":"warning","active":true,"count":1,"t":"2026-11-09T10:00:01.010000Z","msg":"ear.main-loop-stalled: no main-loop heartbeat for 612 ms, in pw_filter_destroy desk","ms":612,"in":"pw_filter_destroy desk","detail":"no main-loop heartbeat for 612 ms, in pw_filter_destroy desk"}}
{"jsonrpc":"2.0","method":"graph.diagnostic","params":{"code":"ear.main-loop-stalled","subject":"","severity":"warning","active":false,"count":1,"t":"2026-11-09T10:00:01.020000Z","msg":"ear.main-loop-resumed: the main-loop heartbeat came back after a gap of 1840 ms","ms":1840,"detail":"the main-loop heartbeat came back after a gap of 1840 ms"}}
{"jsonrpc":"2.0","method":"graph.diagnostic","params":{"code":"ear.close-overdue","subject":"porch","severity":"warning","active":true,"count":1,"t":"2026-11-09T10:00:01.050000Z","msg":"node porch ear.close-overdue: the configuration did not close within 2000 ms and is left running (1 loops open)","detail":"the configuration did not close within 2000 ms and is left running (1 loops open)","node":"porch"}}
```

- **Paired codes are one condition.** Standard output keeps its two records each, unchanged; on the wire a stall ends
  by its resume and a gone node's leak by its late close, so a client badges and banners by `active` with no per-code
  knowledge, the node diagnostics' rule. *Why not as `logs` lines:* they are state (a stall is on now, a wedge is for
  good) that belongs in the Graph and every `graph.subscribe`, and a line has no `active`, so no banner could clear
  itself; hence two features, not one.
- **A gone node's leak** outlives its node, holds its claims (a port, a card) and keeps ear's stop from ending
  normally, which is what an operator needs to see; it is ear-wide under the node's name, never under a newer node of
  the name, which did nothing. A held node's `ear.close-overdue` and `ear.close-late` stay its own. `ear.node-missed-cycles`
  stays on standard output only: the node's `counters` say it.
- **Rates.** One `graph.diagnostic` per entry told, riding the session's ordinary queue as `node.diagnostic` does; the
  tellers already pace them (lost cycles at most one a second, a stall once, a wedge once), and the kept list has one
  entry per code and subject for the run, a gone node's leak one per name, so it is bounded by the names ear held.
- **Order.** Like the logs, the entries cross beside the gateway, so a `graph.diagnostic` may come before or after the
  node events of the same moment. *List, then watch* holds: a snapshot's `diagnostics` is the kept list as the control
  thread sends the snapshot, and every later change follows it. Every Graph carries them, `graph.get`'s too, read as
  the control thread sends it: a client that got a `graph.diagnostic` and then asks `graph.get` sees that entry (or a
  newer one of its code and subject), since the feed held it before the notification was queued and the reply is
  made later on the same thread.
- **The codes are open**: a code a client does not know is drawn by its `msg`, badged while `active`, in its
  `severity`'s tone; a severity it does not know is a warning (`test/protocol/unknown-values.json`). **A client without the feature** ignores `diagnostics` (an unknown member) and
  `graph.diagnostic` (an unknown notification), as every client already must; a protocol 0 client the same.

## Per-client limits and stopping

- **Read ahead, run in order.** A connection reads each message as it arrives into its FIFO,
  whose messages run one at a time in order, each answered before the next runs, so replies keep
  request order. The FIFO holds 16 (the running one among them); at 16 the socket is not read until
  one is answered. A connection closed with messages in its FIFO still runs them in order, their
  replies dropped. Three messages skip the FIFO, taken the moment they are read: a
  `gesture.change`, a `gesture.cancel` sent as a notification and a `gesture.begin`
  ([above](#gestures)); a `gesture.end` or `gesture.cancel` read marks its gesture ending at once, so
  no later tick of it is taken, then waits its turn with the session's edits.
- At most 256 responses and notifications wait per client; one more closes the connection with
  WebSocket code 1008. A `levels` snapshot and a `logs` never count: each waits in a slot of its own, written between
  queued messages, the two slots taking turns ([above](#levels), [above](#logs)). Reconnect and subscribe again (the editor does, after 1 s doubling to 30 s).
  Whole graph file texts in the queue fill it sooner. Status counts like any notification, at most
  one `node.statusChanged` per node per tick and 30 ticks a second; the socket's buffers take a
  slow client's backlog before the queue does, which delays the bound but does not remove it: ten
  nodes at that rate closed no client reading a sixth as fast over 10 s, and one that falls behind
  for longer is still closed with 1008 once those buffers are full
  ([testing.md](testing.md#the-client-queue-under-status)).
- No connection has a timer: a connection stays until its peer or ear ends it. The control thread's timers are
  `soundCards.get`'s bound ([above](#sound-cards)), which ends a wait for a read, and the logs' 33 ms pace
  ([above](#logs)); neither ends a connection.
- **Stopping** (SIGINT or SIGTERM): every edit and lifecycle verb, including one already queued,
  gets `stopping`, while `graph.get` and `graphFile.get` still answer and node events (`stopping`,
  then gone) still arrive, and a `logs` session still takes what the ring holds. Once every node has stopped, ear closes
  every client with 1001 and waits for each close handshake; lines written after (the engine's teardown) reach standard
  output only.

## Traps

- **Keep reading while ear stops.** ear's close waits for the client's close reply; a socket closed
  with the client's data unread sends a TCP reset instead (`Connection reset by peer`), and a client
  that never answers the close holds ear's exit until it goes.
- **Parallel tests and port 7777.** Every test that starts `out/ear` passes `--control-port 0` and
  reads the bound port from the `control` record.
- **The editor's development proxy** (`npm run dev`) sends Host `localhost:7777`, which the Host
  rule accepts.
- **Never wait for a quiet period** after an edit: wait for its reply, a `node.state`, or the
  `graph-file written <version>` record.

## Changing the wire

The wire has two implementations, ear's (`src/control/`: the commands, events and their encoders)
and the editor's types (`web/src/protocol.ts`), and one description, this page with its fixtures.
A change to the wire changes all of them in the same commit, never one side alone: this page and
the fixture that shows it first, then both sides, which their tests hold to the fixtures. A
breaking change moves `protocol`; anything else is a new feature name
([above](#protocol-and-features)).

## Fixtures

| File | Covers |
|---|---|
| `snapshot.json` | A Graph with every health shape |
| `edits.json` | Adds, updates, removals and their statuses |
| `lifecycle.json` | A node's whole life: start, stop, restart, disable, enable, failure and retry, removal, refusals, `waitingFor`, changes in place, a change of ports (`applied: "reshape"`, cause `reshape`), and recovery (`recovering` with `attempt`, `retryInMs` and `lastFailure`, the cause `recovery`, a second failure, and `node.start` skipping the wait, the failure kept once the node runs) |
| `graph-file.json` | `graphFile.*`, edits at the source, hand edits, refusals; also its `requests` and final `file` |
| `node-set.json` | `node.set`: a merge answered `reconfigure`, `unchanged` again, `null` removing a key, a required key removed refused, a dry run of each outcome (`reconfigure`, `unchanged`, `restart`, `stored` with its ports, `reshape` naming its routes) changing nothing, a reshape refused `ports-in-use`, then with `dropRoutes` (`routesDropped`); retunes of `gain` nodes: a dry run and the edit of a `gainDb` two nodes share by one `@set` (each `node.updated` `retune` with `retuned`, no `node.state`, the answer naming the other in `alsoChanged`), a reshape in place with a trim retuned beside it (`reconfiguring` naming `channels` alone), a disabled node's `mute` stored with `retuned` |
| `node-text.json` | `nodeTexts` (a comment owned, a snippet's node shared); `node.setText`: success, `file-changed`, `invalid-text` placed in the text, `ear/node-renamed`, `shared-definition`, `ear/not-one-node`; `node.addText`: success, `file-changed`, knobly's error placed in the text, `ear/not-one-node`, `duplicate-node`; the system tests send its requests to the real ear and expect its replies |
| `naming.json` | Titles and labels: a snapshot with a title and a label (absent where none); `node.setTitle` putting a title first in its block, `node.setLabel` appending one, clearing one with the comment it owns, clearing a title with the block it leaves empty, a disabled node's title `stored`, the same title again changing nothing; `unknown-port`, `unknown-node`, a control character `invalid-text`, `title` among `node.set`'s settings `invalid-settings`; `node.add` with a title and labels; also its `requests` and final `file` |
| `errors.json` | Every refusal code and envelope error, `invalid-settings` with its `key` and `detail` |
| `rows.json` | Schemas of test types, not the real ear's: the row vocabulary no built-in type has yet (decimal rows of each taper, typed defaults, indexed families, choices, live rows) and a meter of each kind, as `src/control/tests/type_schemas_test.cpp` encodes its test specs and the editor's form tests draw them. Not a wire fixture: `{"description", "typeSchemas"}` |
| `types.json` | `types.get` with no hash, a stale hash and the current one, and with an unknown member; every built-in type's schema (each row's `change`, `restartReason`, `shapes`, `defaultFrom` and hints, the `card` row's `valuesFrom` among them) and its hash; the system tests send its requests to the real ear and expect its replies |
| `sound-cards.json` | `soundCards.get`: a list of four cards (an HDA card with playback open, a USB card with `channels` and `rates`, unreachable and used by the graph's card node, a USB card with playback only, an id `CardId` refuses with `settable: false`), a second read afresh on a host with no ALSA, one in its place in a batch, params refused -32602, and `sound-cards-timeout` with its late list dropped |
| `logs.json` | `logs.subscribe`: a `minLevel` it does not know refused -32602, the ring answered at `info` (the debug line before it not sent), again at `warn` replacing it, a batch of lines, a node's flood held back with its next line's `heldBack`, and `missed` 180 after 500 lines below the level overtook a slow session's cursor; the session tests make it with the real encoder and feed |
| `graph-diagnostics.json` | The Graph's `diagnostics` (a wedged data loop in the snapshot), a main-loop stall opened and ended by its resume, lost cycles twice, a removed node's leaked configuration opened and closed late, a code a client does not know, and `graph.get` with the kept list |
| `levels.json` | `levels.subscribe` and `levels`: `meters` `{}` with no reading, then the test type `rows`'s node `probe` with a reading of each meter kind in one window and none in the next, once it stopped |
| `counters-changed.json` | The counters in a snapshot, `counters.changed`, one naming a node not held, and a change of ports keeping the node and its counters |
| `companions.json` | The companion lists in a snapshot (every engine and ring kind but a source), a file node's list from `node.added` to running, a counter moving, a stop and a start (no list), a restart, an RTP receiver replaced make-before-break (the old one `retiring`), a failure past a readiness deadline, a removal (no list after `node.removed`) |
| `status.json` | A snapshot's status (a choice at `null`), merges, an event after the fields before it, a stop and a start keeping the status, a restart's reset between `stopping` and `configuring` and the new configuration's first fields, events and changes naming a node not held |
| `actions.json` | `node.invoke`: a trigger and a call answered `{}`, a trigger on a stopped node `not-running` with its phase, a batch whose reply holds its action's, then every refusal an action can get |
| `diagnostics.json` | A snapshot's diagnostics, two fields flapping at once and one settling while the other stays, `count` as sent, an observation code, a code a client does not know, one naming a node not held |
| `gestures.json` | Gestures from the owner's side ([above](#gestures)): a begin answered with its reach and range and no `begin` back to its owner; ticks (one stale, one sent with an id refused `notification-only`); a second begin on the held key `parameter-held` with `silentMs`; a begin on a key that is not live `not-live` with `change`; a tick refused `tick-refused` to the owner; an end in order (`node.updated` `retune`, `gesture.changed` `end`, the reply with the rounded value); an end of an ended gesture `unknown-gesture`; a begin in a batch `not-in-batch`; a cancel with an id (`aborted`, `{}`) and one sent as a notification (`aborted` alone); every node's `gestures` folded |
| `unknown-values.json` | Values, members and notifications a client does not know, taken or ignored; a meter reading no schema declares; an ear-wide code and severity and a log line's level a client does not know |
| `output-records.json` | Standard output's records ([output-records.md](output-records.md)) |

Each wire fixture is `{"description", "requests"?, "messages", "graph", "file"?}`: the server's
texts in order and the graph a client holds after applying them.
