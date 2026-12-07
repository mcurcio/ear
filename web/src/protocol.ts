// The control port's wire format on the editor's side: JSON-RPC 2.0 over WebSocket at /rpc, named params only
// (docs/control-port.md, the wire's one description). The one home of the wire types on the UI side; the server side is
// ear_control (src/control). Both are tested against the fixtures in test/protocol, and a change to the wire changes
// that page, the fixtures and both sides together (docs/control-port.md#changing-the-wire).
//
// Every enum ear sends is open from protocol 1 (docs/control-port.md#protocol-and-features): a known union plus
// (string & {}), so a value this editor does not know types and is drawn neutrally, never a failure.

export type JsonValue = null | boolean | number | string | JsonValue[] | { [key: string]: JsonValue };
export type JsonObject = { [key: string]: JsonValue };

// ----- The graph -----

/** The phase's colour (docs/control-port.md#node-health). */
export type NodeState =
  | "starting"
  | "running"
  | "stopping"
  | "stopped"
  | "disabled"
  | "failed"
  | "reconfiguring"
  | "recovering"
  | (string & {});
/** The exact state; a client explains by it and never colours by it. */
export type NodePhase =
  | "added"
  | "configuring"
  | "configured"
  | "starting"
  | "running"
  | "stopping"
  | "stopped"
  | "disabled"
  | "failed"
  | "reconfiguring"
  | "recovering"
  | (string & {});
/** What the graph wants of the node: disabled from ear.conf, stopped while its stop is held, else running. */
export type Wanted = "running" | "stopped" | "disabled" | (string & {});
/** Why a node is stopping, or configuring after a restart, a retry or an enable. */
export type CauseKind =
  | "stop"
  | "removing"
  | "disabling"
  | "restarting"
  | "settings"
  | "action"
  | "retry"
  | "enabling"
  | "fell-back"
  | "reshape"
  | "recovery"
  | (string & {});
/** Why a change in place fell back to a restart (cause.kind fell-back). */
export type FellBackReason =
  | "restart-asked"
  | "deadline"
  | "resource-refused"
  | "resource-lost"
  | "failed"
  | "restart-requested"
  | (string & {});
export type RouteStatusName = "pending" | "linked" | "refused" | (string & {});
export type FailureCode = "engine-refused" | "start-failed" | "lost" | (string & {});
/** What a lifecycle request applied, or (node.updated) what a change asked of the node. */
export type Applied =
  | "start"
  | "stop"
  | "restart"
  | "retry"
  | "disable"
  | "enable"
  | "stored"
  | "unchanged"
  | "reconfigure"
  | "reshape"
  | "retune"
  | (string & {});

export interface FailureReason {
  code: FailureCode;
  detail: string;
}

/** A node's newest failure (feature recovery): its reason, and when ear heard it, UTC to the microsecond. */
export interface LastFailure extends FailureReason {
  t?: string;
}

/** What a type's failed nodes do by themselves (feature recovery): try again with a backoff, never, or at most
 * `attempts` times in a row. */
export interface RecoveryPolicy {
  kind: "backoff" | "none" | "attempts" | (string & {});
  /** attempts only. */
  attempts?: number;
}

export interface NodeCause {
  kind: CauseKind;
  /** settings, reshape and fell-back: the changed keys. */
  keys?: string[];
  /** reshape: the public ports the change adds and removes. */
  added?: string[];
  removed?: string[];
  /** fell-back: why, and in words. */
  reason?: FellBackReason;
  detail?: string;
  /** recovery (feature recovery): which attempt, from 1. */
  attempt?: number;
  /** restarting: the restart's own kind (and its members). */
  restart?: {
    kind: CauseKind;
    keys?: string[];
    added?: string[];
    removed?: string[];
    reason?: FellBackReason;
    detail?: string;
  };
}

/** What a node still waits for, once its phase has lasted 2 s. */
export interface WaitingFor {
  kind:
    | "older-node"
    | "block"
    | "companion"
    | "consumer"
    | "loop"
    | "store"
    | "recording"
    | "claim"
    | "program"
    | "data-loop"
    | (string & {});
  /**
   * older-node, companion, loop, store, recording (its path), claim (its key: "udp:5004") and program (its name);
   * block and data-loop (a recovering node's attempt held until the engine's data loop answers) have none.
   */
  name?: string;
}

/** A node's health (docs/control-port.md#node-health): node.state replaces every member, so an absent one is absent now. */
export interface NodeHealth {
  state: NodeState;
  phase: NodePhase;
  /** When this phase began, UTC to the microsecond. */
  since?: string;
  wanted: Wanted;
  /** The engine's block is lost: neither Start nor restart can bring the node back. */
  blockLost: boolean;
  cause?: NodeCause;
  waitingFor?: WaitingFor[];
  /** Present only while failed or recovering. */
  reason?: FailureReason;
  /**
   * recovering only (feature recovery): the attempt the wait leads to, from 1, and what was left of the wait when ear
   * sent this message (count down from when it arrived).
   */
  attempt?: number;
  retryInMs?: number;
  /** failed only (feature recovery): true when it will not try again by itself and waits to be started. */
  waitsForStart?: boolean;
  /** Feature recovery: the newest failure, in every phase after it (once the node runs again too). */
  lastFailure?: LastFailure;
  /** reconfiguring only: the keys the change in flight applies. */
  keys?: string[];
  /** reconfiguring only: the keys changed since its commit point, which the node takes once it ends. */
  next?: string[];
}

/** One key of one node: an entry of node.set's alsoChanged. */
export interface NodeKey {
  name: string;
  key: string;
}

/**
 * node.set's answer: what the plan applied, and when the node's ports change, whether a reshape is in place, the ports
 * added and removed, and the routes it removed (routesDropped) or, for a dry run, would remove (routes). Feature live:
 * always the live keys it moved (retuned, [] for none) and the other nodes' keys the same edit changed through a shared
 * definition (alsoChanged, [] for none).
 */
export interface SetResult {
  applied: Applied;
  inPlace?: boolean;
  ports?: PortsMoved;
  routesDropped?: RouteEnds[];
  routes?: RouteEnds[];
  retuned?: string[];
  alsoChanged?: NodeKey[];
}

/** A change of a node's ports (feature reshape): whole port names. */
export interface PortsMoved {
  added: string[];
  removed: string[];
}

export interface PortRef {
  node: string;
  port: string;
}

/** One output port to one input port. */
export interface RouteEnds {
  from: PortRef;
  to: PortRef;
}

/** A node spec as the client sends it (node.add's params). Settings default to {}. */
export interface NodeSpec {
  name: string;
  type: string;
  settings?: JsonObject;
}

/**
 * A node's title and its ports' labels (feature naming, docs/control-port.md#titles-and-labels): free text a person
 * reads, kept in ear.conf; ids (the node's name, its ports') stay what routes and requests name. Each absent when none.
 */
export interface NodeNaming {
  title?: string;
  /** By port id; a label may name a port the node lacks now (kept, shown nowhere). */
  labels?: { [port: string]: string };
}

/**
 * The diagnostics counters (feature counters, docs/control-port.md#counters): running totals that never step back, a
 * JSON number each. The names are an open set: one this editor does not know is kept, and shown by its name and number.
 */
export interface Counters {
  [counter: string]: number;
}

/** The graph's: what the host did to every output at once. */
export interface GraphCounters extends Counters {
  /** Cycles the internal clock started since ear started. */
  cycles: number;
  /** Of them, those the driver cut short: a dropout on every output. */
  cutCycles: number;
  /** Times the graph fell behind and lost cycles, one each however many cycles it cut. */
  stalls: number;
  /** The time those cut cycles lost. */
  lostMs: number;
}

/** A node's, from its add: what happened to that node beyond the graph's own losses. */
export interface NodeCounters extends Counters {
  /** Cycles its block missed that the driver did not cut (it was not scheduled). */
  missedCycles: number;
  /** Cycles in which its own work took longer than the cycle. */
  overruns: number;
  repositions: number;
  driverChanges: number;
}

/** A companion's kind (feature companions): an open set, so one this editor does not know is drawn by its own text. */
export type CompanionKind =
  | "card-playback"
  | "card-capture"
  | "rtp-receiver"
  | "pipe-receiver"
  | "sink"
  | "source"
  | (string & {});

/**
 * One of a node's hidden helpers (feature companions, docs/control-port.md#companions): never a node, never routed,
 * never metered. Members ear adds later are kept as sent.
 */
export interface Companion {
  /** `<node>.playback`, `<node>.capture`, `<node>.rtp`; a sink's or source's `<node>.<bank>`. */
  name: string;
  kind: CompanionKind;
  /** The inside bank it joins: inside banks appear nowhere else on the wire. */
  bank: string;
  ready: boolean;
  /**
   * A companion a change in place replaces make-before-break, until the commit point destroys it: listed just before
   * its replacement, which shares its name for a moment. Absent otherwise.
   */
  retiring?: true;
  /** A sink: frames its ring had no room for, this configuration. */
  dropped?: number;
  /** A source: frames played as zeros while its writer was not idle, this configuration. */
  shortfall?: number;
}

/** A status field's value (feature status): null while unknown, a flag, a number, or a text (a choice's value is its text). */
export type StatusValue = null | boolean | number | string;
/** How an event reads to an operator; not a graph file diagnostic's Severity. */
export type EventSeverity = "info" | "warn" | "error" | (string & {});
/**
 * One of a node's diagnostics (feature status, docs/control-port.md#node-diagnostics), kept per code and subject: a
 * condition is active until it ends; an observation is never active. Its code's fields ride beside the rest. A code
 * this editor does not know is drawn by its msg.
 */
export interface NodeDiagnostic {
  code: string;
  /** What it is about: a field, a loop, a claim, a hook or a companion; "" when its code has none. */
  subject: string;
  active: boolean;
  /** A condition's times it became active, an observation's times seen. */
  count: number;
  t: string;
  msg: string;
  detail?: string;
  [field: string]: JsonValue | undefined;
}

/** An ear-wide diagnostic's severity, set by ear per code (open: a severity this editor does not know is a warning). */
export type GraphDiagnosticSeverity = "error" | "warning" | (string & {});

/**
 * One of ear's own diagnostics that no held node carries (feature graph-diagnostics,
 * docs/control-port.md#graph-diagnostics): a node diagnostic's members with no `name` and with its code's `severity`,
 * kept per code and subject for the run; `node` names a gone or superseded node whose leaked configuration it is about.
 */
export interface GraphDiagnostic extends NodeDiagnostic {
  severity: GraphDiagnosticSeverity;
  node?: string;
}

/** A log line's level (open: a level this editor does not know is drawn as info). */
export type LogLevel = "debug" | "info" | "warn" | "error" | (string & {});

/** One log line, as standard output's log record writes it (feature logs, docs/control-port.md#logs). */
export interface LogLine {
  /** Counts from 1 per run of ear (per epoch), one per line kept. */
  seq: number;
  t: string;
  level: LogLevel;
  /** stdout, stderr, pipewire, alsa-lib, ear, a type's name, a program's name: an open set. */
  source: string;
  /** A library's sub-source, a log code, a program's stdout or stderr. */
  topic?: string;
  /** The node it is attributed to; absent: unattributed. */
  node?: string;
  /** Never interpreted: shown as text, escape codes and all. */
  text: string;
  cut?: true;
  /** Lines of this node or source the pace held back just before this one. */
  heldBack?: number;
}

/** logs.subscribe's result: the ring at its answer, and the run it is of. */
export interface LogsResult {
  /** 16 hex digits, random per run of ear: a new one means ear restarted. */
  epoch: string;
  lines: LogLine[];
}

/**
 * A node as snapshots and node.added carry it: its spec, its public ports, its health, its counters and companions, and
 * its title and labels (feature naming).
 */
export interface GraphNode extends NodeHealth, NodeNaming {
  name: string;
  type: string;
  settings: JsonObject;
  inputs: string[];
  outputs: string[];
  /** ear.conf disables it (`disabled true;` in its braces). */
  disabled?: true;
  /** Feature counters: its counters (zero in node.added; a change of ports keeps them). */
  counters?: NodeCounters;
  /** Feature companions: its companion list, in request order ([] in node.added, and for a node with none). */
  companions?: Companion[];
  /** Feature status: every status field of its type at its value now (initial values in node.added). */
  status?: { [field: string]: StatusValue };
  /** Feature status: every diagnostic the node was told, one per code and subject ([] in node.added). */
  diagnostics?: NodeDiagnostic[];
  /** Feature gestures: the open gestures moving its keys, with the hand's value ([] in node.added). */
  gestures?: NodeGesture[];
}

/** One open gesture moving a node's key (feature gestures, docs/control-port.md#gestures). */
export interface NodeGesture {
  gesture: string;
  key: string;
  value: number;
}

/** One node's key, a gesture's reach's pair. */
export interface NodeKeyRef {
  name: string;
  key: string;
}

/** gesture.changed's phase (open). */
export type GesturePhase = "begin" | "change" | "end" | "aborted" | "tick-refused" | (string & {});

export interface GraphRoute extends RouteEnds {
  status: RouteStatusName;
  /** Present only when refused. */
  detail?: string;
}

/** graph.get's and graph.subscribe's result. Nodes in name order, routes in route order. */
export interface Graph {
  /** The wire's protocol (absent: 0, the wire before the lifecycle). */
  protocol?: number;
  /** What this ear speaks beyond protocol 0's: a client gates each method and request member on its feature. */
  features?: string[];
  graphFrequency: number;
  blockSize: number;
  realtime: boolean;
  scheduling: string;
  types: string[];
  nodes: GraphNode[];
  routes: GraphRoute[];
  /** Feature counters: the graph's counters, read with the rest. */
  counters?: GraphCounters;
  /** Feature types: the hash of the node types' schemas (types.get's), opaque; fetch them once per hash. */
  typeSchemaHash?: string;
  /** Feature graph-diagnostics: ear's own diagnostics that no held node carries, one per code and subject. */
  diagnostics?: GraphDiagnostic[];
}

// ----- The node types' schemas (feature types, docs/control-port.md#type-schemas) -----

/**
 * A setting's value kind, as the control port takes it: a rate is a whole number of Hz there; a decimal any JSON number;
 * a choice one of its row's `values`, a string.
 */
export type SettingValueKind = "text" | "wholeNumber" | "decimal" | "flag" | "choice" | (string & {});
/** How a decimal's control maps its travel to the value: evenly, on the logarithm, or as a level in dB. */
export type DecimalTaper = "linear" | "log" | "db" | (string & {});
/** What a change to the row asks of the node: from its row's marks. */
export type SettingChange = "live" | "inPlace" | "restart" | (string & {});
/** A live row's transition (feature live): a ramp over ms, or a step to the next block. */
export interface LiveTransition {
  transition: "ramp" | "step" | (string & {});
  ms?: number;
}
/** Where an optional row's value comes from when absent. */
export type DefaultFrom = "graphFrequency" | "nodeName" | (string & {});
/** Where a text row's picks come from at run time (feature sound-cards): soundCards.get's ids. */
export type ValuesFrom = "soundCards" | (string & {});

/** One setting row of a type, as types.get says it; members that do not apply are absent. */
export interface SettingSchema {
  key: string;
  kind: SettingValueKind;
  required: boolean;
  change: SettingChange;
  /** restart: why a change to it restarts the node, one line (docs/control-port.md#type-schemas). */
  restartReason?: string;
  /** live (feature live): how the code takes a new value. */
  live?: LiveTransition;
  /** A change to it may change the node's ports. */
  shapes?: true;
  /** What an absent key reads, of the row's kind: a whole number, a decimal, a flag, or a choice's name. */
  default?: JsonValue;
  defaultFrom?: DefaultFrom;
  /** wholeNumber and decimal: its range, and its unit when it has one. */
  min?: number;
  max?: number;
  unit?: string;
  /** decimal: the places a control shows, its taper, and whether `min` is silence (shown as -inf). */
  decimals?: number;
  taper?: DecimalTaper;
  minIsSilence?: true;
  /**
   * text: what it must be, in the row's own words, and the hints for its control (ear stays the judge). `values` is a
   * text row's hints, or a choice's closed set of names in declaration order: the only values it takes.
   */
  mustBe?: string;
  values?: string[];
  pattern?: string;
  maxLength?: number;
  /**
   * Feature sound-cards: a text row whose picks a client may read at run time (soundCards: soundCards.get's ids). A
   * hint, never the set of every value it takes: a pick keeps free text beside it (docs/control-port.md#sound-cards).
   */
  valuesFrom?: ValuesFrom;
  /** Refused when the key named is given too. */
  onlyWithout?: string;
  help?: string;
  /**
   * An indexed family (docs/control-port.md#type-schemas): its members' keys are `<key>.<n>`, n in decimal from `from`
   * (1) to `max`, no sign and no leading zero; members above the count row's (`by`) value are kept, inactive.
   */
  indexed?: { by: string; from: number; max: number };
}

/** One status field of a type (feature status). */
export interface StatusFieldSchema {
  name: string;
  kind: "flag" | "wholeNumber" | "decimal" | "choice" | "text" | (string & {});
  /** null: it starts unknown. */
  initial: StatusValue;
  /** panel: only in the node's panel; box: on its box too; callout: a banner while not at its initial value. */
  display: "panel" | "box" | "callout" | (string & {});
  flapsAbove: { transitions: number; windowMs: number };
  min?: number;
  max?: number;
  decimals?: number;
  unit?: string;
  values?: string[];
  maxBytes?: number;
  help?: string;
}

/** One event of a type (feature status): its sentence names each argument once as {name}. */
export interface EventSchema {
  code: string;
  severity: EventSeverity;
  sentence: string;
  args: Array<{ name: string; kind: string; min?: number; max?: number; decimals?: number; values?: string[]; maxBytes?: number }>;
}

/** An action's argument: a setting row without what only a setting has (change, restartReason, shapes). */
export type ActionArgSchema = Omit<SettingSchema, "change" | "restartReason" | "live" | "shapes" | "indexed">;

/**
 * One type action (feature actions, docs/control-port.md#actions): a trigger (target code, no args) or a call (target
 * loop, its args setting rows).
 */
export interface ActionSchema {
  name: string;
  by: "type" | (string & {});
  target: "code" | "loop" | (string & {});
  help: string;
  args: ActionArgSchema[];
}

/**
 * One type meter (feature meters, docs/control-port.md#type-schemas): a value the node's code computes every block,
 * read in the levels notification's window. kind is open: one a client does not know is drawn as its name and its
 * value in text. A reduction reads 0 to max dB.
 */
export interface MeterSchema {
  name: string;
  kind: "reduction" | "light" | (string & {});
  help: string;
  max?: number;
}

/** One node type, as types.get says it. */
export interface TypeSchema {
  name: string;
  settings: SettingSchema[];
  /** The public banks' names, in declaration order. */
  inputs: string[];
  outputs: string[];
  /** How long a change in place may take before it falls back to a restart. */
  reconfigureMs: number;
  /** Feature status: its status fields and events, in declaration order. */
  status?: StatusFieldSchema[];
  events?: EventSchema[];
  /** Feature actions: its actions, in declaration order. */
  actions?: ActionSchema[];
  /** Feature meters: its meters, in declaration order. */
  meters?: MeterSchema[];
  /** Feature recovery: what its failed nodes do by themselves. */
  recovery?: RecoveryPolicy;
}

/** types.get's result: the schemas, or notModified when ifNoneMatch named the hash. */
export type TypesResult =
  | { protocol: number; hash: string; typeSchemas: TypeSchema[]; notModified?: undefined }
  | { protocol: number; hash: string; notModified: true; typeSchemas?: undefined };

// ----- The graph file (docs/control-port.md#the-graph-file-over-the-port) -----

export type Severity = "error" | "warning";

/** A problem in ear.conf's text. line from 1; column from 1 in UTF-16 code units. */
export interface Diagnostic {
  severity: Severity;
  /** knobly's ("E2001") or ear's ("ear/include-unsupported"). */
  code: string;
  message: string;
  line: number;
  column: number;
}

/** The desired graph refused the file's version, at the line that made the refused item if known. */
export interface Refusal {
  code: CommandErrorCode;
  message: string;
  line?: number;
  column?: number;
}

export type FormatKey = "graphFrequency" | "blockSize";

/** A place in ear.conf's text: line from 1; column from 1 in UTF-16 code units. */
export interface TextPlace {
  line: number;
  column: number;
}

/**
 * Where one node's statement is written in the GraphFile's text (feature node-text): from start to one past its last
 * character, the comments it owns included. shared: the statement sits in a snippet (one text, maybe several nodes),
 * so node.setText refuses it (shared-definition) and the editor only shows it.
 */
export interface NodeText {
  name: string;
  start: TextPlace;
  end: TextPlace;
  shared?: true;
}

/** graphFile.get's and graphFile.subscribe's result, and graphFile.changed's params. */
export interface GraphFile {
  /** Opaque; changes whenever the text changes. */
  version: string;
  /** ear.conf; "" when missing or unreadable. */
  text: string;
  /** Any error means the file does not apply. */
  diagnostics: Diagnostic[];
  /** The version the graph runs; absent: none yet. */
  running?: string;
  /** The desired graph refused `version`. */
  refusal?: Refusal;
  /** The file's settings that differ from the engine's and apply at the next start. */
  pendingRestart: FormatKey[];
  /** The disk refused the last write. */
  writeFailed?: string;
  /** Feature node-text: where each node's statement is in `text`; absent when the file has errors. */
  nodeTexts?: NodeText[];
}

/** edit: an editor or pane edit; disk: ear.conf changed on disk; write: writeFailed set or cleared. */
export type FileChangeCause = "edit" | "disk" | "write";

// ----- The sound cards (feature sound-cards) -----

/** One direction of a card's device 0: open by any process; channels and rates only where the kernel says them. */
export interface SoundCardDirection {
  open: boolean;
  channels?: number;
  rates?: number[];
}

/** One card the kernel lists (docs/control-port.md#sound-cards). */
export interface SoundCard {
  /** Shown only: it moves between boots. */
  index: number;
  /** What the card setting takes. */
  id: string;
  driver: string;
  name: string;
  longName: string;
  /** Present only when false: an id ear's card setting refuses. */
  settable?: false;
  /** ear's own /dev/snd holds the card's device nodes; false: ear cannot open it until its container restarts. */
  reachable: boolean;
  playback?: SoundCardDirection;
  capture?: SoundCardDirection;
}

/** soundCards.get's result: alsa false (no ALSA in the kernel) with no cards. */
export interface SoundCards {
  alsa: boolean;
  cards: SoundCard[];
}

// ----- Methods (client to server) -----

/** Each method's params and result. `undefined` params: the request carries none. */
export interface Methods {
  "graph.get": { params: undefined; result: Graph };
  "graph.subscribe": { params: undefined; result: Graph };
  "levels.subscribe": { params: undefined; result: { windowsPerSecond: number } };
  /** Feature types: every node type's schema, or notModified when ifNoneMatch is the hash. */
  "types.get": { params: { ifNoneMatch?: string }; result: TypesResult };
  /** Feature sound-cards: the cards the kernel lists, read afresh; refused sound-cards-timeout after 2 s. */
  "soundCards.get": { params: undefined; result: SoundCards };
  /** Feature logs: the ring's lines at minLevel or above (info by default), then logs notifications. */
  "logs.subscribe": { params: { minLevel?: LogLevel }; result: LogsResult };
  /** disabled (feature lifecycle): written as `disabled true;` in the node's braces. */
  "node.add": { params: NodeSpec & NodeNaming & { disabled?: boolean }; result: Record<string, never> };
  /** dropRoutes (feature reshape): the routes its new ports strand are removed in the same edit. */
  "node.update": {
    params: { name: string; settings: JsonObject; dropRoutes?: boolean };
    result: Record<string, never>;
  };
  "node.remove": { params: { name: string }; result: Record<string, never> };
  "route.add": { params: RouteEnds; result: Record<string, never> };
  "route.remove": { params: RouteEnds; result: Record<string, never> };
  "graphFile.get": { params: undefined; result: GraphFile };
  /** The file, then every graphFile.changed. */
  "graphFile.subscribe": { params: undefined; result: GraphFile };
  /** ear.conf's whole new text and the version it was based on; {} once the graph runs it. */
  "graphFile.set": { params: { text: string; version: string }; result: Record<string, never> };
  /**
   * Feature node-text: the node's whole statement in knobly, replacing its own in ear.conf (every other byte kept),
   * against the version its text was cut from; {} once the graph runs it. invalid-text's diagnostics are placed in
   * `text`.
   */
  "node.setText": { params: { name: string; text: string; version: string }; result: Record<string, never> };
  /**
   * Feature node-text: a whole `node` statement in knobly, appended as node.add appends, against the version it was
   * written for; {} once the graph runs it. invalid-text's diagnostics are placed in `text`.
   */
  "node.addText": { params: { text: string; version: string }; result: Record<string, never> };
  /**
   * Feature node.set: a JSON merge patch of the node's settings (null removes a key), answered at the commit with what
   * the plan applied. dryRun (feature dryRun): the same answer, nothing changed; dropRoutes (feature reshape): the routes
   * its new ports strand are removed in the same edit.
   */
  "node.set": {
    params: { name: string; settings: JsonObject; dryRun?: boolean; dropRoutes?: boolean };
    result: SetResult;
  };
  /**
   * Feature naming: the node's title, any string; null clears it. {} once the graph has it; a change of only a title
   * or label is node.updated's applied unchanged (stored when disabled).
   */
  "node.setTitle": { params: { name: string; title: string | null }; result: Record<string, never> };
  /** Feature naming: one port's label, by its id (a port the node has now); null clears it. */
  "node.setLabel": { params: { name: string; port: string; label: string | null }; result: Record<string, never> };
  /** The lifecycle (feature lifecycle). Start, stop and restart edit nothing; disable and enable edit ear.conf. */
  "node.start": { params: { name: string }; result: { applied: Applied } };
  "node.stop": { params: { name: string }; result: { applied: Applied } };
  "node.restart": { params: { name: string }; result: { applied: Applied } };
  "node.disable": { params: { name: string }; result: { applied: Applied } };
  "node.enable": { params: { name: string }; result: { applied: Applied } };
  /** Feature actions: one of the node's type actions, args an object; {} once done (docs/control-port.md#actions). */
  "node.invoke": { params: { name: string; action: string; args?: JsonObject }; result: Record<string, never> };
  /** Feature gestures (docs/control-port.md#gestures): a drag of a live ramped decimal, answered ahead of queued requests. */
  "gesture.begin": {
    params: { name: string; key: string };
    result: { gesture: string; value: number; reach: NodeKeyRef[]; min: number; max: number; decimals: number };
  };
  /** A notification only: sent with an id it is refused notification-only. */
  "gesture.change": { params: { gesture: string; seq: number; value: number }; result: never };
  /** No value: the last accepted. The value committed. */
  "gesture.end": { params: { gesture: string; value?: number }; result: { value: number } };
  "gesture.cancel": { params: { gesture: string }; result: Record<string, never> };
}
export type MethodName = keyof Methods;

// ----- Notifications (server to client) -----

/** [peak, rms], linear (1.0 = full scale), 4 decimals. */
export type Level = [peak: number, rms: number];
/** One node's meter readings of a window, by meter name (feature meters): a number for a reduction, a boolean for a light. */
export type MeterReadings = { [meter: string]: number | boolean };

export interface Notifications {
  /** Public ports only; its health from its spec (added, or disabled). */
  "node.added": GraphNode;
  /**
   * applied: what the change asks of the node; disabled only when true. Feature reshape: when its ports changed, the
   * ports added and removed and its new inputs and outputs, and on a reshape whether it is taken in place. Feature
   * naming: its title and labels whole, as its settings are (absent: none now).
   */
  "node.updated": NodeNaming & {
    name: string;
    settings: JsonObject;
    applied?: Applied;
    disabled?: true;
    /** Feature live: the live keys the change moved, family members by their full key ([] for none). */
    retuned?: string[];
    inPlace?: boolean;
    ports?: PortsMoved;
    inputs?: string[];
    outputs?: string[];
  };
  /** After route.removed for each of its routes. */
  "node.removed": { name: string };
  /** Every health member: one absent is absent now. */
  "node.state": { name: string } & NodeHealth;
  /** Deprecated (protocol 1 sends it, then node.gone): everything the node made is gone. */
  "node.stopped": { name: string; droppedFrames: number };
  /** Everything the node made is gone (feature lifecycle). */
  "node.gone": { name: string; droppedFrames: number };
  "route.added": RouteEnds;
  "route.removed": RouteEnds;
  "route.status": RouteEnds & { status: RouteStatusName; detail?: string };
  /**
   * A complete snapshot: every port block's latest window; a node missing has no level. Feature meters: each node's
   * meter readings of that window (a reduction's dB, a light's state); a meter missing has no reading.
   */
  levels: { nodes: { [node: string]: { [port: string]: Level } }; meters?: { [node: string]: MeterReadings } };
  /** Before the node and route events it causes. droppedEdits (disk only): accepted edits not yet written, now gone. */
  "graphFile.changed": GraphFile & { cause: FileChangeCause; droppedEdits?: number };
  /**
   * Feature counters, at most once a second and only when a loss moved: the graph's counters whole, and the whole
   * counters of each node whose counters changed. Replaces the counters it names; a node not held is ignored.
   */
  "counters.changed": { graph: GraphCounters; nodes: { [node: string]: NodeCounters } };
  /**
   * Feature companions: the node's whole companion list, whenever an entry is added or removed, its readiness changes
   * or (at most once a second) a counter moved. Replaces the list; a node not held is ignored.
   */
  "node.companionsChanged": { name: string; companions: Companion[] };
  /**
   * Feature status: the fields changed since the node's last (merged into its status), at most 30 a second per node;
   * with reset, every field at its initial value (replacing its status) after its configuration closed.
   */
  "node.statusChanged": { name: string; fields: { [field: string]: StatusValue }; reset?: true };
  /** Feature status: an event the node raised; nothing in the graph changes. */
  "node.eventRaised": {
    name: string;
    code: string;
    severity: EventSeverity;
    t: string;
    args: { [arg: string]: StatusValue };
    msg: string;
  };
  /** Feature status: one diagnostic, replacing the node's entry of the same code and subject, or joining its list. */
  "node.diagnostic": { name: string } & NodeDiagnostic;
  /** Feature graph-diagnostics: one ear-wide entry, replacing the Graph's of the same code and subject, or joining it. */
  "graph.diagnostic": GraphDiagnostic;
  /**
   * Feature logs: new lines at or above the session's minLevel, in seq order; missed: lines it was due that left ear's
   * ring before it could take them.
   */
  logs: { lines: LogLine[]; missed?: number };
  /**
   * Feature gestures: one gesture's phase. begin carries the reach; end's reason (session-closed, stale) when ear ended
   * it for its owner; aborted's reason, and value but after hand-edit, file-saved and edited; tick-refused only to the
   * owner, with the refusal (docs/control-port.md#gesturechanged).
   */
  "gesture.changed": {
    gesture: string;
    phase: GesturePhase;
    value?: number;
    reach?: NodeKeyRef[];
    reason?: string;
    code?: string;
    key?: string;
    detail?: string;
  };
}
export type NotificationName = keyof Notifications;

// ----- Errors -----

/** data.code of a refused command (-32000): ear_core's errorCode strings. */
export type CommandErrorCode =
  | "invalid-name"
  | "unknown-node-type"
  | "invalid-settings"
  | "duplicate-node"
  | "unknown-node"
  | "unknown-port"
  | "wrong-direction"
  | "unknown-route"
  | "stopping"
  /** Feature gestures: an edit or a begin would change a key an open gesture holds (data.gesture, key, silentMs). */
  | "parameter-held";

/** data.code of a refused graph file edit (-32000). */
export type FileErrorCode =
  /** graphFile.set: version is stale. */
  | "file-changed"
  /** graphFile.set: the text has errors (data.diagnostics). */
  | "invalid-text"
  /** a node.* or route.* edit while the file has errors. */
  | "file-invalid"
  /** the line also makes other nodes or routes (data.line, data.column). */
  | "shared-definition";

/** data.code of the control plane's own refusals (-32000; docs/control-port.md#error-codes). */
export type ControlErrorCode =
  /** node.start, node.stop or node.restart on a node ear.conf disables. */
  | "node-disabled"
  /** node.start or node.restart: the block is lost; node.restart: not started yet (data.reason). */
  | "not-restartable"
  /** node.update without dropRoutes: its new ports drop ports routes name (data.ports, data.routes). */
  | "ports-in-use"
  /** node.invoke (feature actions): no such action of the node's type (data.action). */
  | "unknown-action"
  /** node.invoke: the arguments fail the action's table (data.key, data.detail). */
  | "invalid-args"
  /** node.invoke: the node cannot take it now (data.phase). */
  | "not-running"
  /** node.invoke: the configuration was torn down before the call ran. */
  | "restarted"
  /** node.invoke: the handler refused; the message is its text (data.detail). */
  | "action-failed"
  /** node.invoke: no answer within 10 s. */
  | "action-timeout"
  /** gesture.begin (feature gestures): the key is not a live ramped decimal (data.key, data.change). */
  | "not-live"
  /** gesture.begin: the reach holds rows a gesture cannot move together (data.line, column, with). */
  | "reach-mismatch"
  /** gesture.begin: the graph refused the newest text of ear.conf. */
  | "file-refused"
  /** gesture.end, gesture.cancel: no open gesture by that id. */
  | "unknown-gesture"
  /** any gesture.* in a batch. */
  | "not-in-batch"
  /** gesture.change sent with an id (-32600). */
  | "notification-only"
  /** soundCards.get (feature sound-cards): the cards were not read within 2 s; a late list is dropped. */
  | "sound-cards-timeout"
  | (string & {});

export const rpcErrorCodes = {
  parseError: -32700,
  invalidRequest: -32600,
  methodNotFound: -32601,
  invalidParams: -32602,
  commandRefused: -32000,
} as const;
export type RpcErrorCode = (typeof rpcErrorCodes)[keyof typeof rpcErrorCodes];

export interface RpcErrorObject {
  code: RpcErrorCode;
  message: string;
  /** commandRefused: its code and what it names; invalidParams: the JSON pointer of the param at fault. */
  data?: {
    code?: CommandErrorCode | FileErrorCode | ControlErrorCode;
    diagnostics?: Diagnostic[];
    line?: number;
    column?: number;
    /** not-restartable: "block-lost" or "not-started". */
    reason?: string;
    /** ports-in-use: the dropped ports routes name, and every such route. */
    ports?: string[];
    routes?: RouteEnds[];
    /** invalidParams. */
    pointer?: string;
    /**
     * invalid-settings and invalid-args: the key the refusal names (absent for a rule naming none), and the refusal in
     * its own words; action-failed: the handler's text.
     */
    key?: string;
    detail?: string;
    /** unknown-action: the action asked for. */
    action?: string;
    /** not-running: the node's phase. */
    phase?: string;
    /** parameter-held (feature gestures): the holding gesture and how long its owner has been silent. */
    gesture?: string;
    silentMs?: number;
    /** not-live: the key's change mark, absent for a key its type lacks. */
    change?: SettingChange;
  };
}

// ----- The envelope -----

export type RpcId = number | string | null;

export interface RpcRequest<M extends MethodName = MethodName> {
  jsonrpc: "2.0";
  id: number | string;
  method: M;
  params?: Methods[M]["params"];
}

export interface RpcResult {
  jsonrpc: "2.0";
  id: RpcId;
  result: JsonValue;
}

export interface RpcErrorResponse {
  jsonrpc: "2.0";
  id: RpcId;
  error: RpcErrorObject;
}

export interface RpcNotification<N extends NotificationName = NotificationName> {
  jsonrpc: "2.0";
  method: N;
  params: Notifications[N];
}

/** One message the server sends. */
export type ServerMessage = RpcResult | RpcErrorResponse | RpcNotification;

/** One text the server sends: a message, or a batch's responses in one array. */
export type ServerText = ServerMessage | ServerMessage[];

// ----- Every name, checked against the types at compile time -----

const methodSet: { [M in MethodName]: true } = {
  "graph.get": true,
  "graph.subscribe": true,
  "levels.subscribe": true,
  "types.get": true,
  "soundCards.get": true,
  "logs.subscribe": true,
  "node.add": true,
  "node.update": true,
  "node.remove": true,
  "route.add": true,
  "route.remove": true,
  "graphFile.get": true,
  "graphFile.subscribe": true,
  "graphFile.set": true,
  "node.start": true,
  "node.stop": true,
  "node.restart": true,
  "node.disable": true,
  "node.enable": true,
  "node.set": true,
  "node.setText": true,
  "node.addText": true,
  "node.setTitle": true,
  "node.setLabel": true,
  "node.invoke": true,
  "gesture.begin": true,
  "gesture.change": true,
  "gesture.end": true,
  "gesture.cancel": true,
};
export const methodNames = Object.keys(methodSet) as MethodName[];

const notificationSet: { [N in NotificationName]: true } = {
  "node.added": true,
  "node.updated": true,
  "node.removed": true,
  "node.state": true,
  "node.stopped": true,
  "node.gone": true,
  "route.added": true,
  "route.removed": true,
  "route.status": true,
  levels: true,
  "graphFile.changed": true,
  "counters.changed": true,
  "node.companionsChanged": true,
  "node.statusChanged": true,
  "node.eventRaised": true,
  "node.diagnostic": true,
  "graph.diagnostic": true,
  logs: true,
  "gesture.changed": true,
};
export const notificationNames = Object.keys(notificationSet) as NotificationName[];

const commandErrorCodeSet: { [C in CommandErrorCode]: true } = {
  "invalid-name": true,
  "unknown-node-type": true,
  "invalid-settings": true,
  "duplicate-node": true,
  "unknown-node": true,
  "unknown-port": true,
  "wrong-direction": true,
  "unknown-route": true,
  stopping: true,
  "parameter-held": true,
};
export const commandErrorCodes = Object.keys(commandErrorCodeSet) as CommandErrorCode[];

const fileErrorCodeSet: { [C in FileErrorCode]: true } = {
  "file-changed": true,
  "invalid-text": true,
  "file-invalid": true,
  "shared-definition": true,
};
export const fileErrorCodes = Object.keys(fileErrorCodeSet) as FileErrorCode[];

const controlErrorCodeSet: {
  [C in
    | "node-disabled"
    | "not-restartable"
    | "ports-in-use"
    | "unknown-action"
    | "invalid-args"
    | "not-running"
    | "restarted"
    | "action-failed"
    | "action-timeout"
    | "not-live"
    | "reach-mismatch"
    | "file-refused"
    | "unknown-gesture"
    | "not-in-batch"
    | "notification-only"
    | "sound-cards-timeout"]: true;
} = {
  "node-disabled": true,
  "not-restartable": true,
  "ports-in-use": true,
  "unknown-action": true,
  "invalid-args": true,
  "not-running": true,
  restarted: true,
  "action-failed": true,
  "action-timeout": true,
  "not-live": true,
  "reach-mismatch": true,
  "file-refused": true,
  "unknown-gesture": true,
  "not-in-batch": true,
  "notification-only": true,
  "sound-cards-timeout": true,
};
export const controlErrorCodes = Object.keys(controlErrorCodeSet) as ControlErrorCode[];

/** The features this editor uses when ear says it has them (docs/control-port.md#protocol-and-features). */
export const lifecycleFeature = "lifecycle";
export const countersFeature = "counters";
export const companionsFeature = "companions";
export const nodeTextFeature = "node-text";
export const reshapeFeature = "reshape";
export const nodeSetFeature = "node.set";
export const dryRunFeature = "dryRun";
export const typesFeature = "types";
export const actionsFeature = "actions";
export const liveFeature = "live";
export const gesturesFeature = "gestures";
export const metersFeature = "meters";
export const soundCardsFeature = "sound-cards";
export const logsFeature = "logs";
export const graphDiagnosticsFeature = "graph-diagnostics";
export const namingFeature = "naming";

// ----- The conformance fixtures (test/protocol/*.json) -----

/**
 * One fixture: the client texts sent (verbatim, so an unparseable one can be shown), the server
 * texts received in order (as JSON), the graph a client holds after applying them, and the graph
 * file it holds (where the fixture subscribes to it).
 */
export interface ProtocolFixture {
  description: string;
  requests: string[];
  messages: ServerText[];
  graph: Graph;
  file?: GraphFile;
}
