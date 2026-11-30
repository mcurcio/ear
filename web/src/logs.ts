// ear's log and its ear-wide diagnostics as the editor shows them (docs/editor.md#ears-log-and-diagnostics): the one
// place that turns logs.subscribe's answer and each logs notification (docs/control-port.md#logs), and the Graph's
// diagnostics with each graph.diagnostic (docs/control-port.md#graph-diagnostics), into what the Graph subject's
// ConditionList and EventLog and the canvas's banners draw. The log keeps the newest logsKept entries of this run of
// ear: a reconnect to the same run (the same epoch) keeps what it holds and takes only lines it lacks by seq; a new
// epoch, ear restarted, starts the log afresh.
import type { Graph, GraphDiagnostic, LogLine, LogsResult, Notifications, ServerMessage } from "./protocol";
import { diagnosticSentence } from "./activity";

/** How many entries the log keeps: ear's own ring holds 500 lines. */
export const logsKept = 500;

/** One entry of ear's log: a line, a told ear-wide diagnostic, or the lines this editor missed. */
export interface LogEntry {
  /** Unique in this store: the line's epoch and seq, or the entry's own count. */
  id: string;
  t: string;
  /** On patchbay's EventLog: error, warning or info, or a level it does not know by its own word. */
  severity: string;
  /** What it is about: the node a line is attributed to, else its source; a diagnostic's node or "ear". */
  subject: string;
  message: string;
}

/** A level on patchbay's EventLog: warn as warning, debug by its own word; one it does not know as info. */
export function logLineSeverity(level: string): string {
  if (level === "warn") return "warning";
  if (level === "error" || level === "info" || level === "debug") return level;
  return "info";
}

/** A line's sentence: its topic before its text, and what the pace held back or the bound cut, in words. */
export function logLineMessage(line: LogLine): string {
  let text = line.topic !== undefined ? `${line.topic}: ${line.text}` : line.text;
  if (line.cut === true) text += " (cut short)";
  if (line.heldBack !== undefined && line.heldBack > 0)
    text += ` (${line.heldBack} more held back before this)`;
  return text;
}

function entryOfLine(epoch: string, line: LogLine): LogEntry {
  return {
    id: `${epoch}:${line.seq}`,
    t: line.t,
    severity: logLineSeverity(line.level),
    subject: line.node ?? line.source,
    message: logLineMessage(line),
  };
}

/** The view a component draws: the same object until the log changes. */
export interface LogView {
  /** Oldest first. */
  entries: readonly LogEntry[];
  /** Lines ear dropped before this editor could take them, in this run. */
  missed: number;
}

/** A subject for an ear-wide diagnostic: the gone node it names, else ear. */
function subjectOfDiagnostic(diagnostic: GraphDiagnostic): string {
  return typeof diagnostic.node === "string" ? diagnostic.node : "ear";
}

/**
 * The log of this run of ear: logs.subscribe's lines, each logs notification's and each graph.diagnostic told, the
 * newest last, at most logsKept; a `missed` count is an entry too, so the person sees where lines are lacking.
 */
export class LogStore {
  private epoch: string | null = null;
  private lastSeq = 0;
  private counter = 0;
  private view: LogView = { entries: [], missed: 0 };
  private readonly listeners = new Set<() => void>();

  get(): LogView {
    return this.view;
  }

  subscribe(listener: () => void): () => void {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  }

  /** logs.subscribe answered: the same run keeps what it holds; a new run starts afresh. */
  subscribed(result: LogsResult): void {
    if (result.epoch !== this.epoch) {
      this.epoch = result.epoch;
      this.lastSeq = 0;
      this.view = { entries: [], missed: 0 };
    }
    this.take(result.lines, 0);
  }

  /** One server text: a logs notification's lines, or a graph.diagnostic as an entry. */
  apply(message: ServerMessage): void {
    if (!("method" in message)) return;
    if (message.method === "logs") {
      const { lines, missed } = message.params as Notifications["logs"];
      this.take(lines, missed ?? 0);
    } else if (message.method === "graph.diagnostic") {
      const diagnostic = message.params as Notifications["graph.diagnostic"];
      this.add(
        [
          {
            id: `diagnostic ${++this.counter}`,
            t: diagnostic.t,
            severity: diagnostic.active ? graphDiagnosticSeverity(diagnostic) : "info",
            subject: subjectOfDiagnostic(diagnostic),
            message: diagnostic.msg,
          },
        ],
        0,
      );
    }
  }

  private take(lines: readonly LogLine[], missed: number): void {
    if (this.epoch === null) return; // lines before an answer say which run they are of
    const epoch = this.epoch;
    const fresh = lines.filter((line) => line.seq > this.lastSeq);
    if (fresh.length > 0) this.lastSeq = fresh[fresh.length - 1]!.seq;
    const entries = fresh.map((line) => entryOfLine(epoch, line));
    if (missed > 0) {
      const t = lines[0]?.t ?? this.view.entries[this.view.entries.length - 1]?.t ?? new Date().toISOString();
      entries.unshift({
        id: `missed ${++this.counter}`,
        t,
        severity: "warning",
        subject: "ear",
        message: missed === 1 ? "1 line was dropped before this editor took it" : `${missed} lines were dropped before this editor took them`,
      });
    }
    this.add(entries, missed);
  }

  private add(entries: readonly LogEntry[], missed: number): void {
    if (entries.length === 0 && missed === 0) return;
    const all = [...this.view.entries, ...entries];
    this.view = {
      entries: all.length > logsKept ? all.slice(all.length - logsKept) : all,
      missed: this.view.missed + missed,
    };
    for (const listener of [...this.listeners]) listener();
  }
}

/** An ear-wide diagnostic's tone, as ear's `severity` says: an error, else a warning (one this editor does not know too). */
export function graphDiagnosticSeverity(diagnostic: GraphDiagnostic): "error" | "warning" {
  return diagnostic.severity === "error" ? "error" : "warning";
}

/** The Graph subject's conditions (patchbay's ConditionList): every ear-wide entry, active or settled. */
export function graphConditions(graph: Graph): Array<{
  id: string;
  active: boolean;
  count: number;
  last: string;
  message: string;
  code: string;
  subject?: string;
  severity: "error" | "warning";
}> {
  return (graph.diagnostics ?? []).map((diagnostic) => ({
    id: `${diagnostic.code}\n${diagnostic.subject}`,
    active: diagnostic.active,
    count: diagnostic.count,
    last: diagnostic.t,
    message: diagnosticSentence(diagnostic),
    code: diagnostic.code,
    ...(diagnostic.subject !== "" ? { subject: diagnostic.subject } : {}),
    severity: graphDiagnosticSeverity(diagnostic),
  }));
}

/** One banner above the canvas: an active ear-wide condition, in its tone, with its sentence. */
export interface GraphBanner {
  key: string;
  tone: "err" | "warn";
  text: string;
}

/** A banner per active ear-wide condition, in the Graph's order, in its severity's tone, saying its msg. */
export function graphBanners(graph: Graph | null): GraphBanner[] {
  return (graph?.diagnostics ?? [])
    .filter((diagnostic) => diagnostic.active)
    .map((diagnostic) => ({
      key: `${diagnostic.code}\n${diagnostic.subject}`,
      tone: graphDiagnosticSeverity(diagnostic) === "error" ? "err" : "warn",
      text: diagnostic.msg,
    }));
}
