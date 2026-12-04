// One editor session: the client, the graph, the graph file, the levels and the counter moves (companions' and the
// diagnostics counters'), wired together outside React (docs/editor.md). Every server text goes to the graph's and the
// graph file's reducers, and each new graph to both moves before anything draws it; each levels notification replaces the level store; a closed
// connection makes every meter read silent until the new connection's levels arrive. The connection is kept as a view
// with the time of the next socket, for the top bar's pill (docs/editor.md#the-top-bar). The session also keeps the
// requests in flight (requests.ts, docs/editor.md#requests-in-flight) and the toast queue (notices.ts,
// docs/editor.md#toasts): ask() records a request until its reply, and makes a toast of any refusal its caller does
// not show in place. A closed connection clears the requests but no toast, so a reconnect drops nothing unseen.
import { CompanionMoves } from "./companions";
import { CounterMoves } from "./counters";
import { GraphStore } from "./graph";
import { GraphFileStore } from "./graphFile";
import { LevelStore } from "./levels";
import { LogStore } from "./logs";
import { Activity } from "./activity";
import { memberNumber } from "./form";
import { GestureControls, type GestureTimers } from "./gesture";
import { noticeOfGone, noticeOfRefusal, noticeOfState, Notices } from "./notices";
import { logsFeature, type Methods, type Notifications, type SoundCards } from "./protocol";
import { askedOf, Requests, type Asked, type AskedMethod } from "./requests";
import { RpcClient, RpcError, type ConnectionStatus, type ParamsOf, type RpcClientOptions } from "./rpc";
import { TypeStore, type TypeSchemaKeeper } from "./types";

/** The connection as the top bar's pill draws it. */
export interface ConnectionView {
  status: ConnectionStatus;
  /** On the browser's monotonic clock: when the next socket opens, while closed and a retry is scheduled. */
  retryAt?: number;
}

/** The browser's timers and animation frames (setTimeout where there is no requestAnimationFrame). */
const browserTimers: GestureTimers = {
  after: (ms, run) => {
    const timer = setTimeout(run, ms);
    return () => clearTimeout(timer);
  },
  frame: (run) => {
    if (typeof requestAnimationFrame !== "function") {
      const timer = setTimeout(run, 16);
      return () => clearTimeout(timer);
    }
    const frame = requestAnimationFrame(run);
    return () => cancelAnimationFrame(frame);
  },
};

export interface AskOptions {
  /** The refusals the caller shows in place (notices.ts's placedRefusal); every other becomes a toast. */
  placed?: (error: unknown) => boolean;
}

export class Editor {
  readonly graph = new GraphStore();
  readonly file = new GraphFileStore();
  readonly levels = new LevelStore();
  readonly moves = new CompanionMoves();
  readonly counterMoves = new CounterMoves();
  /** The node types' schemas (types.ts), fetched once per hash the Graph names. */
  readonly types: TypeStore;
  readonly client: RpcClient;
  readonly requests: Requests;
  readonly notices: Notices;
  /** Each node's events and diagnostics since this page connected (activity.ts). */
  readonly activity: Activity;
  /** ear's log and its ear-wide diagnostics told, of this run of ear (logs.ts). */
  readonly logs = new LogStore();
  /** logs.subscribe was sent on this connection (feature logs): once per connection, after its first Graph. */
  private logsAsked = false;
  /** Every fader's and knob's gesture (gesture.ts), kept across a reconnect so an open one ends by its id. */
  readonly gestures: GestureControls;
  private view: ConnectionView = { status: "connecting" };
  private readonly statusListeners = new Set<() => void>();
  private readonly now: () => number;

  constructor(
    options: Omit<RpcClientOptions, "onMessage" | "onStatus" | "onRetry"> & {
      now?: () => number;
      /** Where the type schemas are kept across reloads (prefs.ts); none: the page's life. */
      typeKeeper?: TypeSchemaKeeper;
      /** The gestures' timers and animation frames; none: the browser's. */
      gestureTimers?: GestureTimers;
    },
  ) {
    const { now, typeKeeper, gestureTimers, ...clientOptions } = options;
    this.now = now ?? (() => performance.now());
    this.types = new TypeStore(typeKeeper ?? null);
    this.requests = new Requests(this.now);
    this.notices = new Notices(this.now);
    this.activity = new Activity(this.now);
    // The graph's first listeners, so a box drawn for a new graph reads that graph's moves.
    this.moves.attach(this.graph);
    this.counterMoves.attach(this.graph);
    this.gestures = new GestureControls(
      {
        begin: (name, key) => this.client.call("gesture.begin", { name, key }),
        change: (gesture, seq, value) => this.client.notify("gesture.change", { gesture, seq, value }),
        end: (gesture, value) => this.client.call("gesture.end", value === undefined ? { gesture } : { gesture, value }),
        cancel: (gesture) => this.client.call("gesture.cancel", { gesture }),
      },
      gestureTimers ?? browserTimers,
      {
        graph: () => this.graph.get(),
        countRowOf: (name, key) => {
          const graph = this.graph.get();
          const node = graph?.nodes.find((one) => one.name === name);
          const schema = node !== undefined && graph !== null ? this.types.schemaOf(graph, node.type) : undefined;
          const family = schema?.settings.find(
            (row) => row.indexed !== undefined && memberNumber(key, row.key) !== undefined,
          );
          if (family?.indexed === undefined) return undefined;
          const by = family.indexed.by;
          const count = schema?.settings.find((row) => row.key === by)?.default;
          return { by, default: typeof count === "number" ? count : 0 };
        },
      },
      (notice) => this.notices.add(notice),
      (name, key, value) => this.send("node.set", { name, settings: { [key]: value } }),
    );
    this.client = new RpcClient({
      ...clientOptions,
      onMessage: (message) => {
        // A node's phase before this node.state: a toast for entering a phase is raised once (notices.ts).
        const before =
          "method" in message && message.method === "node.state"
            ? this.graph.get()?.nodes.find((node) => node.name === (message.params as { name: string }).name)?.phase
            : undefined;
        this.graph.apply(message);
        this.file.apply(message);
        this.gestures.apply(message);
        // A Graph naming schemas this editor does not hold: fetch them (types.ts), once per hash.
        const graph = this.graph.get();
        if (graph !== null && this.types.wanted(graph) !== undefined) {
          void this.types.sync(graph, (params) => this.client.call("types.get", params));
        }
        this.logs.apply(message);
        // Feature logs: subscribed once the connection's first Graph says ear has them (docs/editor.md#ears-log-and-diagnostics).
        if (!this.logsAsked && "result" in message && graph !== null && (graph.features ?? []).includes(logsFeature)) {
          this.logsAsked = true;
          this.client
            .call("logs.subscribe", {})
            .then((result) => this.logs.subscribed(result))
            .catch(() => {});
        }
        if ("method" in message && message.method === "levels") {
          const levels = message.params as Notifications["levels"];
          this.levels.replace(levels.nodes, levels.meters);
        }
        // A warn or error event is a toast too (docs/editor.md#status-events-and-diagnostics).
        const raised = this.activity.apply(message);
        if (raised !== undefined) this.notices.add(raised);
        if ("method" in message && message.method === "node.state") {
          const notice = noticeOfState(message.params as Notifications["node.state"], before);
          if (notice !== undefined) this.notices.add(notice);
        }
        // node.stopped (deprecated) says the same just before; only node.gone's is told, so it is one toast.
        if ("method" in message && message.method === "node.gone") {
          const notice = noticeOfGone(message.params as Notifications["node.gone"]);
          if (notice !== undefined) this.notices.add(notice);
        }
      },
      onStatus: (status) => {
        if (status === "closed") {
          this.levels.clear();
          this.logsAsked = false;
          // The next snapshot is a first sighting: what moved while away did not move "in the last minute".
          this.moves.forget();
          this.counterMoves.forget();
          // The calls in flight had no answer; the client rejects each, and they are forgotten here at once.
          this.requests.clear();
        }
        // A closed connection freezes each open gesture; the next open ends it by its id (docs/editor.md#gestures-in-the-editor).
        this.gestures.connection(status);
        this.view = { status };
        this.notify();
      },
      onRetry: (ms) => {
        this.view = { status: "closed", retryAt: this.now() + ms };
        this.notify();
      },
    });
  }

  /**
   * Sends `method`, kept as in flight until its reply, refusal or the connection's close; a failure the caller does
   * not show in place (options.placed) becomes a toast. The promise settles as the call does.
   */
  async ask<M extends AskedMethod>(
    method: M,
    params: Methods[M]["params"],
    options?: AskOptions,
  ): Promise<Methods[M]["result"]> {
    const asked = askedOf(method, params);
    const token = this.requests.begin(asked);
    try {
      const result = await this.client.call(method, ...([params] as ParamsOf<M>));
      this.requests.end(token, "answered");
      return result;
    } catch (error) {
      this.requests.end(token, error instanceof RpcError ? "refused" : "lost");
      if (options?.placed?.(error) !== true) this.report(asked, error);
      throw error;
    }
  }

  /**
   * Feature sound-cards: the cards the kernel lists, read afresh (docs/editor.md#the-card-pick). Not a request in
   * flight nor a toast: the card pick shows its own reading and failure.
   */
  soundCards(): Promise<SoundCards> {
    return this.client.call("soundCards.get");
  }

  /** ask(), where nothing waits on the answer: a refusal is a toast and nothing more. */
  send<M extends AskedMethod>(method: M, params: Methods[M]["params"]): void {
    this.ask(method, params).catch(() => {});
  }

  /** A failure before or outside a call (settings that do not parse), as a toast. */
  report(asked: Asked, error: unknown): void {
    this.notices.add(noticeOfRefusal(asked, error));
  }

  connection(): ConnectionStatus {
    return this.view.status;
  }

  /** The same object until the connection changes, as useSyncExternalStore needs. */
  connectionView(): ConnectionView {
    return this.view;
  }

  subscribeConnection(listener: () => void): () => void {
    this.statusListeners.add(listener);
    return () => this.statusListeners.delete(listener);
  }

  private notify(): void {
    for (const listener of [...this.statusListeners]) listener();
  }
}
