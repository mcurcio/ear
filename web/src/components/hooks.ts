// React's view of the editor session: the graph, the graph file, the connection (its status, and the view the top
// bar's pill draws, docs/editor.md#the-top-bar) and one port's level, each read from its store with
// useSyncExternalStore, so a levels message re-renders only the meters and wires of the ports that changed; a node's
// companion badges and the counters' marks at the browser's time; the requests in flight (docs/editor.md#requests-in-flight) and the toast queue
// (docs/editor.md#toasts), with a timer for their expiries.
import type { ActivityEntry } from "../activity";
import { createContext, useCallback, useContext, useEffect, useState, useSyncExternalStore } from "react";
import { companionBadges, type CompanionBadge } from "../companions";
import {
  dropoutBadge,
  graphCounterRows,
  nodeCounterMark,
  nodeCounterRows,
  type CounterMark,
  type CounterRow,
  type DropoutBadge,
} from "../counters";
import type { ConnectionView, Editor } from "../editor";
import type { GraphState } from "../graph";
import { nextRedrawMs } from "../health";
import type { LogView } from "../logs";
import type { GraphFileState } from "../graphFile";
import type { NoticesView } from "../notices";
import type { RequestsView } from "../requests";
import type { Graph, GraphNode, Level, TypeSchema } from "../protocol";
import type { ConnectionStatus } from "../rpc";
import type { TypeSchemaSet } from "../types";

export const EditorContext = createContext<Editor | null>(null);

export function useEditor(): Editor {
  const editor = useContext(EditorContext);
  if (editor === null) throw new Error("useEditor outside EditorContext");
  return editor;
}

export function useGraph(): GraphState {
  const { graph } = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => graph.subscribe(listener), [graph]),
    () => graph.get(),
  );
}

/** The node types' schemas held (types.ts): re-renders when a new set arrives. */
export function useTypeSchemas(): TypeSchemaSet | null {
  const { types } = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => types.subscribe(listener), [types]),
    () => types.get(),
  );
}

export function useGraphFile(): GraphFileState | null {
  const { file } = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => file.subscribe(listener), [file]),
    () => file.get(),
  );
}

export function useConnection(): ConnectionStatus {
  const editor = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => editor.subscribeConnection(listener), [editor]),
    () => editor.connection(),
  );
}

/** The connection as the top bar's pill draws it: its status, and while closed when the next socket opens. */
export function useConnectionView(): ConnectionView {
  const editor = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => editor.subscribeConnection(listener), [editor]),
    () => editor.connectionView(),
  );
}

export function useLevel(node: string, port: string): Level {
  const { levels } = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => levels.subscribe(node, port, listener), [levels, node, port]),
    () => levels.get(node, port),
  );
}

/**
 * The browser's monotonic time now, drawn again at `nextChange(now)`: when a shown mark's minute ends, a count of the
 * last minute falls or the pill's seconds drop. A new graph (a new node object) draws again anyway.
 */
export function useRecentNow(nextChange: (now: number) => number | undefined): number {
  const [, redraw] = useState(0);
  const now = performance.now();
  const leaves = nextChange(now);
  useEffect(() => {
    if (leaves === undefined) return undefined;
    const timer = setTimeout(() => redraw((n) => n + 1), Math.max(0, leaves - performance.now()));
    return () => clearTimeout(timer);
  }, [leaves]);
  return now;
}

/** The node's events and diagnostics since this page connected (activity.ts), newest last. */
export function useActivity(node: string): readonly ActivityEntry[] {
  const { activity } = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => activity.subscribe(listener), [activity]),
    () => activity.of(node),
  );
}

/** ear's log of this run (logs.ts): re-renders when an entry arrives. */
export function useLog(): LogView {
  const { logs } = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => logs.subscribe(listener), [logs]),
    () => logs.get(),
  );
}

/**
 * How long this view has shown the node in its phase, on the browser's clock from when the phase (or a new since, a
 * phase entered again) arrived; the view is drawn again when its line next changes on its own (health.ts's
 * nextRedrawMs: a starting phase's hidden line once due, a recovering node's countdown each whole second), one timer
 * at a time.
 */
export function usePhaseSeen(node: GraphNode): number {
  const { phase, since } = node;
  const [seen, setSeen] = useState(() => ({ phase, since, at: Date.now() }));
  const [drawn, redraw] = useState(0);
  const current = seen.phase === phase && seen.since === since ? seen : { phase, since, at: Date.now() };
  // A recovering node's countdown is useRetryLeft's, from the store's one stamp: only the starting line is timed here.
  const due = node.phase === "recovering" ? undefined : nextRedrawMs(node, Date.now() - current.at);
  useEffect(() => {
    if (current !== seen) setSeen(current);
    if (due === undefined) return undefined;
    const timer = setTimeout(() => redraw((n) => n + 1), due);
    return () => clearTimeout(timer);
  }, [current, seen, due, drawn]);
  return Date.now() - current.at;
}

/**
 * What is left of a recovering node's wait, from the graph store's one stamp (GraphStore.retryLeftMs), so its box and
 * its panel count the same; the view redraws at each whole second until it is due.
 */
export function useRetryLeft(node: GraphNode): number | undefined {
  const { graph } = useEditor();
  const [drawn, redraw] = useState(0);
  const left = node.phase === "recovering" ? graph.retryLeftMs(node.name) : undefined;
  const due = left !== undefined && left > 0 ? left % 1000 || 1000 : undefined;
  useEffect(() => {
    if (due === undefined) return undefined;
    const timer = setTimeout(() => redraw((n) => n + 1), due);
    return () => clearTimeout(timer);
  }, [due, drawn]);
  return left;
}

/** The node's type's schema, when the editor holds the set the Graph names (types.ts); undefined otherwise. */
export function useNodeSchema(node: GraphNode): TypeSchema | undefined {
  const { types } = useEditor();
  useTypeSchemas();
  return types.schemaOf(useGraph(), node.type);
}

/** The node's companion badges (companions.ts) at the browser's time. */
export function useCompanionBadges(node: GraphNode): CompanionBadge[] {
  const { moves } = useEditor();
  const now = useRecentNow((t) => moves.nextExpiry(node, t));
  return companionBadges(node, moves, now);
}

/** The node's counters (counters.ts) at the browser's time: its box's mark and its panel's rows. */
export function useNodeCounters(node: GraphNode): { mark: CounterMark; rows: CounterRow[] } {
  const { counterMoves } = useEditor();
  const now = useRecentNow((t) => counterMoves.nextNodeChange(node, t));
  return { mark: nodeCounterMark(node, counterMoves, now), rows: nodeCounterRows(node, counterMoves, now) };
}

/** The graph's counters (counters.ts) at the browser's time: the dropouts badge and the panel's rows. */
export function useGraphCounters(graph: Graph): { badge: DropoutBadge | undefined; rows: CounterRow[] } {
  const { counterMoves } = useEditor();
  const now = useRecentNow((t) => counterMoves.nextGraphChange(t));
  return { badge: dropoutBadge(graph, counterMoves, now), rows: graphCounterRows(graph, counterMoves, now) };
}

/** The requests this editor sent and ear has not answered (requests.ts). */
export function useRequests(): RequestsView {
  const { requests } = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => requests.subscribe(listener), [requests]),
    () => requests.get(),
  );
}

/** The toast queue (notices.ts). */
export function useNotices(): NoticesView {
  const { notices } = useEditor();
  return useSyncExternalStore(
    useCallback((listener) => notices.subscribe(listener), [notices]),
    () => notices.get(),
  );
}

/** Runs `run` at `at` on the browser's monotonic clock while `at` is defined; a new `at` or `run` sets it again. */
export function useExpiry(at: number | undefined, run: () => void): void {
  useEffect(() => {
    if (at === undefined) return undefined;
    // A millisecond past `at`, so a timer that fires on the dot never finds the store not yet expired, which would
    // leave `at` unchanged and no timer set again.
    const timer = setTimeout(run, Math.max(0, Math.ceil(at - performance.now()) + 1));
    return () => clearTimeout(timer);
  }, [at, run]);
}
