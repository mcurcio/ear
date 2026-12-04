// A node's health in words, style and enabled buttons: the one place that turns the wire's health members into what
// the editor draws, and the home of what each phase shows (its rules: docs/editor.md#a-nodes-health). Silence the operator asked for (stopped,
// disabled) is drawn quiet, never as a fault; a value this editor does not know is drawn by its
// word, neutrally (docs/control-port.md#protocol-and-features).
import type { CauseKind, GraphNode, NodeCause, WaitingFor } from "./protocol";

export interface ActionAvailability {
  enabled: boolean;
  /** Why it is disabled, or what it does (a tooltip). */
  why?: string;
}

export interface HealthView {
  /** The state word, or the phase's word for an unknown state. */
  word: string;
  /** The line under the word: why the node is silent, what it waits for, why it stopped. */
  line: string;
  actions: {
    start: ActionAvailability;
    stop: ActionAvailability;
    restart: ActionAvailability;
    disable: ActionAvailability;
    enable: ActionAvailability;
  };
}

/** A starting phase's line shows only once the phase has lasted this long (fast phases do not flicker). */
export const startingLineDelayMs = 250;

const knownStates = new Set([
  "starting",
  "running",
  "stopping",
  "stopped",
  "disabled",
  "failed",
  "reconfiguring",
  "recovering",
]);

/** The state pill's tone (patchbay's Pill); its box's stripe and its minimap box take the same tone. */
export type StateTone = "ok" | "warn" | "err" | "quiet" | "off" | "accent";

const stateTones: Record<string, StateTone> = {
  running: "ok",
  starting: "warn",
  stopping: "warn",
  failed: "err",
  stopped: "quiet",
  disabled: "off",
  reconfiguring: "accent",
  // Failed but not given up on: trying again by itself (docs/editor.md#a-nodes-health), never failed's red.
  recovering: "warn",
};

/**
 * The pill's tone: running ok; starting and stopping warn; failed err; stopped quiet and disabled off (the silence
 * asked for, never a fault); reconfiguring the accent (a change in place, not a warning); recovering warn (a failure
 * ear is trying again by itself, not one given up on); a state this editor does not know warn, as its style class is.
 */
export function stateTone(node: GraphNode): StateTone {
  return (knownStates.has(node.state) ? stateTones[node.state] : undefined) ?? "warn";
}

/** The pill's dot pulses while the node configures or waits to try again (the word never does). */
export function statePulses(node: GraphNode): boolean {
  return node.phase === "configuring" || node.phase === "recovering";
}

/**
 * What is left of a recovering node's wait: `retryLeftMs` when the graph store stamped it (GraphStore.retryLeftMs, one
 * stamp for every view), else its retryInMs counted from when this view saw the phase.
 */
function leftOf(node: GraphNode, seenMs: number, retryLeftMs?: number): number | undefined {
  if (retryLeftMs !== undefined) return retryLeftMs;
  return node.retryInMs === undefined ? undefined : node.retryInMs - seenMs;
}

/** A recovering node's wait in words: "retry in 4 s (attempt 3)", or "retrying (attempt 3)" once it is due. */
function retryWords(node: GraphNode, seenMs: number, retryLeftMs?: number): string {
  const attempt = node.attempt !== undefined ? ` (attempt ${node.attempt})` : "";
  const left = leftOf(node, seenMs, retryLeftMs);
  return left !== undefined && left > 0 ? `retry in ${Math.ceil(left / 1000)} s${attempt}` : `retrying${attempt}`;
}

/**
 * When the node's line next changes on its own, in ms from now, for one timer per box: a starting phase's hidden line
 * once it is due, a recovering node's countdown at its next whole second; undefined when nothing changes until ear
 * says so.
 */
export function nextRedrawMs(node: GraphNode, seenMs: number, retryLeftMs?: number): number | undefined {
  if (node.phase === "configuring" || node.phase === "configured" || node.phase === "starting")
    return seenMs < startingLineDelayMs ? startingLineDelayMs - seenMs : undefined;
  if (node.phase === "recovering") {
    const left = leftOf(node, seenMs, retryLeftMs);
    if (left === undefined || !(left > 0)) return undefined;
    return left % 1000 || 1000;
  }
  return undefined;
}

const on: ActionAvailability = { enabled: true };
const off = (why: string): ActionAvailability => ({ enabled: false, why });

const disableWhy = "release the device and keep it off across restarts; adds disabled true; to its block in ear.conf";
const enableWhy = "removes disabled true; from its block in ear.conf";

/** A restart's own kind in words (docs/output-records.md#node sentences). */
function restartWords(kind: CauseKind, keys: string[] | undefined): string {
  switch (kind) {
    case "settings":
      return keys !== undefined && keys.length > 0 ? `settings changed (${keys.join(", ")})` : "settings changed";
    case "action":
      return "restart invoked";
    case "enabling":
      return "enabled";
    case "fell-back":
      return `could not apply ${keys !== undefined ? keys.join(", ") : "its settings"} in place`;
    case "reshape":
      return keys !== undefined && keys.length > 0 ? `ports changed (${keys.join(", ")})` : "ports changed";
    default:
      return kind;
  }
}

/** A cause in words: stopping's ("disabling", "restarting: restart invoked") or configuring's. */
function causeWords(cause: NodeCause): string {
  switch (cause.kind) {
    case "stop":
      return "stopping";
    case "removing":
      return "removing";
    case "disabling":
      return "disabling";
    case "restarting":
      return cause.restart !== undefined
        ? `restarting: ${restartWords(cause.restart.kind, cause.restart.keys)}`
        : "restarting";
    case "settings":
      return `configuring: ${restartWords("settings", cause.keys)}`;
    case "action":
      return "configuring: restart invoked";
    case "retry":
      return "configuring: trying again";
    case "recovery":
      return cause.attempt !== undefined ? `configuring: recovery attempt ${cause.attempt}` : "configuring: recovery";
    case "enabling":
      return "configuring: enabled";
    case "fell-back":
      return `configuring: ${restartWords("fell-back", cause.keys)}`;
    case "reshape":
      return `configuring: ${restartWords("reshape", cause.keys)}`;
    default:
      return cause.kind;
  }
}

/** What a node waits for, in words ("waiting for fpp.rtp", "waiting for the previous tape to stop"). */
function waitingWords(waits: WaitingFor[]): string {
  const each = waits.map((wait) => {
    switch (wait.kind) {
      case "older-node":
        return `the previous ${wait.name ?? "node"} to stop`;
      case "block":
        return "the engine";
      case "companion":
        return wait.name ?? "a companion";
      case "consumer":
        return "its consumer";
      case "loop":
        return `its loop ${wait.name ?? ""}`.trimEnd();
      case "store":
        return `its store ${wait.name ?? ""}`.trimEnd();
      case "recording":
        return `its recording ${wait.name ?? ""}`.trimEnd();
      case "claim":
        return `its claim ${wait.name ?? ""}`.trimEnd();
      case "program":
        return `its program ${wait.name ?? ""}`.trimEnd();
      case "data-loop":
        return "the data loop";
      default:
        return wait.name !== undefined ? `${wait.kind} ${wait.name}` : wait.kind;
    }
  });
  return `waiting for ${each.join(", ")}`;
}

/**
 * `seenMs`: how long the editor has seen the node in this phase, measured on the browser's own clock from when the
 * phase arrived (never against the server's `since`, which another clock wrote); a starting phase's line is hidden
 * for its first 250 ms, and a recovering node's countdown runs from it. Infinity (the default) shows a starting line at
 * once. `retryLeftMs`: what is left of a recovering node's wait, from the graph store's one stamp.
 */
export function describeHealth(node: GraphNode, seenMs: number = Infinity, retryLeftMs?: number): HealthView {
  const known = knownStates.has(node.state);
  const word = known ? node.state : node.phase;
  const waits = node.waitingFor ?? [];
  const lost = node.blockLost;
  const disabledWhy = "disabled in ear.conf: enable it first";
  const lostWhy = "the engine's block is lost: restart ear";
  const willRest = node.wanted === "stopped";
  // Stop or Start by the node's stop, while it is not yet configured or configuring.
  const stopOrStart = {
    start: willRest ? on : off("it will start by itself"),
    stop: willRest ? off("it will rest stopped") : on,
  };
  const disable = { enabled: true, why: disableWhy };
  const enable = off("it is enabled");

  switch (node.phase) {
    case "added": {
      const line = waits.length > 0 ? waitingWords(waits) : willRest ? "will rest stopped" : "";
      return {
        word,
        line,
        actions: { ...stopOrStart, restart: off("starts by itself"), disable, enable },
      };
    }
    case "configuring":
    case "configured":
    case "starting": {
      let line: string;
      if (waits.length > 0) line = waitingWords(waits);
      else if (seenMs < startingLineDelayMs) line = "";
      else if (node.phase === "configuring")
        line = node.cause !== undefined ? causeWords(node.cause) : "configuring";
      else line = "waiting for the engine";
      return { word, line, actions: { ...stopOrStart, restart: on, disable, enable } };
    }
    case "running":
      return {
        word,
        line: "",
        actions: { start: off("it runs"), stop: on, restart: on, disable, enable },
      };
    case "reconfiguring": {
      // Applying new settings in place: not a warning, and the node keeps its configuration throughout.
      const keys = (node.keys ?? []).join(", ");
      const next = node.next !== undefined && node.next.length > 0 ? `; ${node.next.join(", ")} next` : "";
      return {
        word,
        line: `reconfiguring ${keys}${next}`.trimEnd(),
        // Each ends the change at once, as a newer change would (docs/editor.md#a-nodes-health).
        actions: {
          start: off("it is changing its settings"),
          stop: { enabled: true, why: "ends the change and stops" },
          restart: { enabled: true, why: "ends the change and restarts" },
          disable: { enabled: true, why: "ends the change and disables" },
          enable,
        },
      };
    }
    case "stopping": {
      const all = off("it is stopping");
      return {
        word,
        line: node.cause !== undefined ? causeWords(node.cause) : "stopping",
        actions: { start: all, stop: all, restart: all, disable: all, enable: all },
      };
    }
    case "stopped":
      return {
        word,
        line: "stopped until Start or a restart of ear",
        actions: {
          start: lost ? off(lostWhy) : on,
          stop: off("it is stopped"),
          restart: lost ? off(lostWhy) : on,
          disable,
          enable,
        },
      };
    case "disabled":
      return {
        word,
        line: "disabled in ear.conf",
        actions: {
          start: off(disabledWhy),
          stop: off(disabledWhy),
          restart: off(disabledWhy),
          disable: off("it is disabled"),
          enable: { enabled: true, why: enableWhy },
        },
      };
    case "failed": {
      const detail = node.reason?.detail ?? "failed";
      return {
        word,
        // It will not try again by itself (a type that never does, card's; or one whose cap is spent): ear says so
        // (waitsForStart), and so does the line, so no one waits for an attempt that will not come. Nothing else
        // stands in for ear's word: a type that recovers can still fail for good (a wedged loop).
        line: node.waitsForStart === true && !lost ? `${detail}; waits for Start` : detail,
        actions: {
          start: lost ? off(lostWhy) : { enabled: true, why: "try again" },
          stop: on,
          restart: lost ? off(lostWhy) : on,
          disable,
          enable,
        },
      };
    }
    case "recovering": {
      // Waiting to try again by itself: Start tries now (a retry, the wait skipped), as Restart does; Stop makes the
      // attempt rest stopped (it still configures, then rests), and once asked the line says so; it has no
      // configuration, so no type action (actions.ts).
      // An attempt held until the data loop answers says so (waitingFor data-loop).
      const detail = node.reason?.detail;
      const rests = willRest ? ", then rests stopped" : "";
      const held = waits.length > 0 ? `, ${waitingWords(waits)}` : "";
      return {
        word,
        line: `${retryWords(node, seenMs, retryLeftMs)}${held}${rests}${detail !== undefined ? `: ${detail}` : ""}`,
        actions: {
          start: { enabled: true, why: "try now" },
          stop: willRest ? off("its attempt will rest stopped") : { enabled: true, why: "its attempt rests stopped" },
          restart: { enabled: true, why: "try now" },
          disable,
          enable,
        },
      };
    }
    default:
      // A phase this editor does not know: its word, neutral, and only what cannot harm.
      return {
        word,
        line: node.cause !== undefined ? causeWords(node.cause) : "",
        actions: { start: on, stop: on, restart: lost ? off(lostWhy) : on, disable, enable },
      };
  }
}
