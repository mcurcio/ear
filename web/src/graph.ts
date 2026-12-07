// The editor's graph: what the server has announced, and nothing else (docs/editor.md). One reducer turns each server
// text into the next graph; a snapshot (the result of graph.get or graph.subscribe) replaces everything, and an event
// naming a node or route the client does not know changes nothing. The UI never draws a node or a wire the server has
// not announced: the server is the one source of truth. node.state replaces every health member (one absent is absent
// now, docs/control-port.md#notifications); members and values this editor does not know are taken as they come or
// ignored, never a failure. The counters (docs/control-port.md#counters) are kept as sent, whole, an unknown counter
// among them, and counters.changed replaces those it names. A node's companion list (docs/control-port.md#companions) is
// kept as sent, and node.companionsChanged replaces it whole. A change of a node's ports (node.updated with its inputs and
// outputs) keeps the node and its routes. A node's title and labels (feature naming) are kept as sent, and node.updated
// replaces both whole. A node's status (docs/control-port.md#status) is merged by
// node.statusChanged, replaced whole by one with reset; its diagnostics are kept one per code and subject, each
// node.diagnostic replacing the entry it names or joining the list; node.eventRaised changes nothing here (activity.ts).
import type {
  Graph,
  GraphNode,
  GraphRoute,
  NodeHealth,
  Notifications,
  PortRef,
  RouteEnds,
  ServerMessage,
} from "./protocol";

/** The health members a node.state carries (docs/control-port.md#node-health), the ones it replaces. */
const healthKeys = [
  "state",
  "phase",
  "since",
  "wanted",
  "blockLost",
  "cause",
  "waitingFor",
  "reason",
  "keys",
  "next",
  "attempt",
  "retryInMs",
  "waitsForStart",
  "lastFailure",
] as const;

/** The health members `from` has, and only those: a member ear adds later is not this editor's to keep. */
function healthOf(from: Partial<NodeHealth>): NodeHealth {
  const health: Partial<Record<(typeof healthKeys)[number], unknown>> = {};
  for (const key of healthKeys) if (from[key] !== undefined) health[key] = from[key];
  return health as unknown as NodeHealth;
}

/** What a node.added from a protocol 0 ear, which sends no health, is taken to say. */
const protocol0Health: NodeHealth = { state: "starting", phase: "added", wanted: "running", blockLost: false };

/**
 * A node as this editor keeps it, from a snapshot's node or node.added: its spec members and the health members it
 * knows (a protocol 0 ear sends no health: such a node is starting), so a member it does not know never goes stale.
 */
function nodeOf(from: GraphNode): GraphNode {
  const { name, type, settings, inputs, outputs, disabled, title, labels, counters, companions, status, diagnostics, gestures } =
    from;
  return {
    name,
    type,
    settings,
    inputs,
    outputs,
    ...healthOf({ ...protocol0Health, ...from }),
    ...(disabled === true ? { disabled } : {}),
    ...(title !== undefined ? { title } : {}),
    ...(labels !== undefined ? { labels } : {}),
    ...(counters !== undefined ? { counters } : {}),
    ...(companions !== undefined ? { companions } : {}),
    ...(status !== undefined ? { status } : {}),
    ...(diagnostics !== undefined ? { diagnostics } : {}),
    ...(gestures !== undefined ? { gestures } : {}),
  };
}

/** A node without its health members. */
function withoutHealth(node: GraphNode): Omit<GraphNode, keyof NodeHealth> {
  const {
    state: _s,
    phase: _p,
    since: _t,
    wanted: _w,
    blockLost: _b,
    cause: _c,
    waitingFor: _f,
    reason: _r,
    keys: _k,
    next: _n,
    attempt: _a,
    retryInMs: _i,
    waitsForStart: _ws,
    lastFailure: _l,
    ...spec
  } = node;
  return spec;
}

/** No graph yet: nothing has been received since the page loaded. */
export type GraphState = Graph | null;

/** True when a result is a graph (graph.get's and graph.subscribe's); other results are not. */
function isGraph(value: unknown): value is Graph {
  return (
    typeof value === "object" &&
    value !== null &&
    Array.isArray((value as Graph).nodes) &&
    Array.isArray((value as Graph).routes)
  );
}

function samePort(a: PortRef, b: PortRef): boolean {
  return a.node === b.node && a.port === b.port;
}

/** The engine's rate, given on the wire in hertz (graphFrequency), as people read it: 48 kHz, 44.1 kHz. */
export function rateLabel(hertz: number): string {
  return `${hertz / 1000} kHz`;
}

export function sameRoute(a: RouteEnds, b: RouteEnds): boolean {
  return samePort(a.from, b.from) && samePort(a.to, b.to);
}

function compare(a: string, b: string): number {
  return a < b ? -1 : a > b ? 1 : 0;
}

/** Route order (the server's): by from node, from port, to node, to port. */
function compareRoutes(a: RouteEnds, b: RouteEnds): number {
  return (
    compare(a.from.node, b.from.node) ||
    compare(a.from.port, b.from.port) ||
    compare(a.to.node, b.to.node) ||
    compare(a.to.port, b.to.port)
  );
}

function hasNode(graph: Graph, name: string): boolean {
  return graph.nodes.some((node) => node.name === name);
}

function updateNode(graph: Graph, name: string, change: (node: GraphNode) => GraphNode): Graph {
  if (!hasNode(graph, name)) return graph;
  return { ...graph, nodes: graph.nodes.map((node) => (node.name === name ? change(node) : node)) };
}

type Event<N extends keyof Notifications> = Notifications[N];

const handlers: { [N in keyof Notifications]: (graph: Graph, params: Event<N>) => Graph } = {
  "node.added": (graph, added) => {
    if (hasNode(graph, added.name)) return graph;
    const nodes = [...graph.nodes, nodeOf(added)].sort((a, b) => compare(a.name, b.name));
    return { ...graph, nodes };
  },
  // A change of ports (feature reshape) brings the node's new inputs and outputs: the same node, redrawn in place. Its
  // title and labels (feature naming) are whole, as its settings are: one absent is none now.
  "node.updated": (graph, { name, settings, disabled, title, labels, inputs, outputs }) =>
    updateNode(graph, name, ({ disabled: _old, title: _title, labels: _labels, ...node }) => {
      const ports = {
        ...(inputs !== undefined ? { inputs } : {}),
        ...(outputs !== undefined ? { outputs } : {}),
      };
      const named = {
        ...(title !== undefined ? { title } : {}),
        ...(labels !== undefined ? { labels } : {}),
      };
      return disabled === true
        ? { ...node, settings, ...named, ...ports, disabled }
        : { ...node, settings, ...named, ...ports };
    }),
  "node.removed": (graph, { name }) =>
    hasNode(graph, name) ? { ...graph, nodes: graph.nodes.filter((node) => node.name !== name) } : graph,
  "node.state": (graph, params) =>
    updateNode(graph, params.name, (node) => {
      const spec = withoutHealth(node);
      return { ...spec, ...healthOf(params) } as GraphNode;
    }),
  // The node is already gone from the graph (node.removed came first); nothing to draw.
  "node.stopped": (graph) => graph,
  "node.gone": (graph) => graph,
  "route.added": (graph, { from, to }) => {
    const route: GraphRoute = { from, to, status: "pending" };
    if (!hasNode(graph, from.node) || !hasNode(graph, to.node)) return graph;
    if (graph.routes.some((known) => sameRoute(known, route))) return graph;
    return { ...graph, routes: [...graph.routes, route].sort(compareRoutes) };
  },
  "route.removed": (graph, ends) =>
    graph.routes.some((known) => sameRoute(known, ends))
      ? { ...graph, routes: graph.routes.filter((known) => !sameRoute(known, ends)) }
      : graph,
  "route.status": (graph, { from, to, status, detail }) => {
    if (!graph.routes.some((known) => sameRoute(known, { from, to }))) return graph;
    const routes = graph.routes.map((known): GraphRoute => {
      if (!sameRoute(known, { from, to })) return known;
      return detail !== undefined ? { from: known.from, to: known.to, status, detail } : { from: known.from, to: known.to, status };
    });
    return { ...graph, routes };
  },
  // Levels live in their own store (levels.ts) and never change the graph.
  levels: (graph) => graph,
  // The file lives in its own store (graphFile.ts); the graph events it causes follow it.
  "graphFile.changed": (graph) => graph,
  // A sample: the graph's counters whole, and those of each node named that this client holds.
  "counters.changed": (graph, { graph: counters, nodes }) => ({
    ...graph,
    counters,
    nodes: graph.nodes.map((node) => {
      const named = nodes[node.name];
      return named === undefined ? node : { ...node, counters: named };
    }),
  }),
  // The whole list, replacing the one held; a node not held is ignored.
  "node.companionsChanged": (graph, { name, companions }) => updateNode(graph, name, (node) => ({ ...node, companions })),
  // Merged, or with reset the whole status; a node not held is ignored.
  "node.statusChanged": (graph, { name, fields, reset }) =>
    updateNode(graph, name, (node) => ({ ...node, status: reset === true ? fields : { ...node.status, ...fields } })),
  // Feature gestures: begin adds one per reached key, change sets their value, end and aborted remove them.
  "gesture.changed": (graph, { gesture, phase, value, reach }) => {
    if (phase === "begin" && reach !== undefined && value !== undefined) {
      return reach.reduce(
        (held, { name, key }) =>
          updateNode(held, name, (node) => ({ ...node, gestures: [...(node.gestures ?? []), { gesture, key, value }] })),
        graph,
      );
    }
    if (phase !== "change" && phase !== "end" && phase !== "aborted") return graph;
    if (!graph.nodes.some((node) => node.gestures?.some((held) => held.gesture === gesture))) return graph;
    return {
      ...graph,
      nodes: graph.nodes.map((node) => {
        if (!node.gestures?.some((held) => held.gesture === gesture)) return node;
        const gestures =
          phase === "change"
            ? node.gestures.map((held) => (held.gesture === gesture && value !== undefined ? { ...held, value } : held))
            : node.gestures.filter((held) => held.gesture !== gesture);
        return { ...node, gestures };
      }),
    };
  },
  // An event lives in the node's activity (activity.ts), never in the graph.
  "node.eventRaised": (graph) => graph,
  // Feature graph-diagnostics: the Graph's entry of the same code and subject replaced in place, or a new one at the end.
  "graph.diagnostic": (graph, diagnostic) => {
    const kept = graph.diagnostics ?? [];
    const at = kept.findIndex((one) => one.code === diagnostic.code && one.subject === diagnostic.subject);
    return { ...graph, diagnostics: at < 0 ? [...kept, diagnostic] : kept.map((one, i) => (i === at ? diagnostic : one)) };
  },
  // Log lines live in their own store (logs.ts) and never change the graph.
  logs: (graph) => graph,
  // The entry of the same code and subject replaced in place, or a new one at the end.
  "node.diagnostic": (graph, { name, ...diagnostic }) =>
    updateNode(graph, name, (node) => {
      const kept = node.diagnostics ?? [];
      const at = kept.findIndex((one) => one.code === diagnostic.code && one.subject === diagnostic.subject);
      const diagnostics = at < 0 ? [...kept, diagnostic] : kept.map((one, i) => (i === at ? diagnostic : one));
      return { ...node, diagnostics };
    }),
};

/** The graph after one server text. Responses other than a graph, and errors, change nothing. */
export function reduce(state: GraphState, message: ServerMessage): GraphState {
  if ("result" in message) {
    const result: unknown = message.result;
    return isGraph(result) ? { ...result, nodes: result.nodes.map(nodeOf) } : state;
  }
  if ("error" in message) return state;
  if (state === null) return state;
  const handler = handlers[message.method] as ((graph: Graph, params: unknown) => Graph) | undefined;
  return handler === undefined ? state : handler(state, message.params);
}

/** The browser's monotonic clock, in ms: what the graph store's wait stamps count on. */
export function monotonicNow(): number {
  return performance.now();
}

/**
 * The current graph and who is watching it, outside React (App reads it with
 * useSyncExternalStore). Each server text goes through reduce(); listeners hear a new graph
 * only when one was made.
 */
export class GraphStore {
  private state: GraphState = null;
  private readonly listeners = new Set<() => void>();
  /**
   * When each recovering node's wait ends, on the browser's monotonic clock (a step of the wall clock moves no wait): its retryInMs is what was left when ear sent the
   * message that brought it, so it is stamped once, as that message arrives, and every view counts down from the one
   * stamp (docs/editor.md#a-nodes-health).
   */
  private readonly retryDue = new Map<string, number>();

  get(): GraphState {
    return this.state;
  }

  apply(message: ServerMessage, now: number = monotonicNow()): void {
    const before = this.state;
    const next = reduce(before, message);
    if (next === before) return;
    this.state = next;
    const previous = new Map((before?.nodes ?? []).map((node) => [node.name, node]));
    // Only a message that says what is left of a wait carries a new retryInMs: a snapshot (a result, or the Graph a
    // reconnect brings) or a node.state about the node. Any other message that touches a waiting node (its counters,
    // status, companions, settings, a diagnostic, a gesture) copies the old retryInMs, which is stale by now.
    const tellsWait = (name: string): boolean =>
      !("method" in message) ||
      (message.method === "node.state" && (message.params as { name?: string } | undefined)?.name === name);
    const kept = new Set<string>();
    for (const node of next?.nodes ?? []) {
      if (node.retryInMs === undefined) continue;
      kept.add(node.name);
      const old = previous.get(node.name);
      const waitChanged =
        old === undefined ||
        old.retryInMs !== node.retryInMs ||
        old.attempt !== node.attempt ||
        old.since !== node.since;
      if (!this.retryDue.has(node.name) || (old !== node && (tellsWait(node.name) || waitChanged)))
        this.retryDue.set(node.name, now + node.retryInMs);
    }
    for (const name of [...this.retryDue.keys()]) if (!kept.has(name)) this.retryDue.delete(name);
    for (const listener of [...this.listeners]) listener();
  }

  /** What is left of a recovering node's wait at `now`, never below zero; undefined when it does not wait. */
  retryLeftMs(name: string, now: number = monotonicNow()): number | undefined {
    const due = this.retryDue.get(name);
    return due === undefined ? undefined : Math.max(0, due - now);
  }

  subscribe(listener: () => void): () => void {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  }
}
