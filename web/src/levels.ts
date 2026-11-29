// Live audio levels, kept outside React state (docs/editor.md). Each `levels`
// notification is a complete snapshot, so it replaces the store: a node missing from
// it has no level and reads silent. Listeners are per port, so at 30 messages a second only the
// meters and wires whose port changed re-render, never the whole canvas. The wires' scale is here, the same -60 dBFS
// floor as patchbay's Meter (docs/editor.md#meters). The type meters' readings (feature meters) ride in the same
// snapshot and are kept beside the levels, their listeners per node and meter: a meter missing from a snapshot reads
// no reading (null), never its last value.
import type { Level, MeterReadings, Notifications, PortRef } from "./protocol";

export type LevelSnapshot = Notifications["levels"]["nodes"];
export type MeterSnapshot = { [node: string]: MeterReadings };
/** A meter's reading: a reduction's dB, a light's state, or null for no reading. */
export type MeterValue = number | boolean | null;

/** The quietest level a meter shows; anything quieter (and silence) reads as this. */
export const floorDb = -60;

/** A linear level (1.0 = full scale) in dBFS, never below floorDb. */
export function toDbfs(linear: number): number {
  if (!(linear > 0)) return floorDb;
  return Math.max(floorDb, 20 * Math.log10(linear));
}

/** How far along a meter a dBFS value sits, 0 at floorDb and 1 at 0 dBFS. */
export function fractionOfDb(db: number): number {
  return Math.min(1, Math.max(0, (db - floorDb) / -floorDb));
}

/** How full a meter is, 0 at floorDb and 1 at full scale (0 dBFS). */
export function meterFraction(linear: number): number {
  return fractionOfDb(toDbfs(linear));
}

const silent: Level = [0, 0];

/** A route carries one channel: a wire's level is its from port's. */
export function wirePort(route: { from: PortRef }): PortRef {
  return route.from;
}

export function wireLevel(store: LevelStore, route: { from: PortRef }): Level {
  const port = wirePort(route);
  return store.get(port.node, port.port);
}

export class LevelStore {
  private snapshot: LevelSnapshot = {};
  private meters: MeterSnapshot = {};
  private readonly listeners = new Map<string, Map<string, Set<() => void>>>();
  private readonly meterListeners = new Map<string, Map<string, Set<() => void>>>();

  /** The meter's reading in the latest snapshot; null when it has none (no reading). */
  meter(node: string, name: string): MeterValue {
    return this.meters[node]?.[name] ?? null;
  }

  /** The port's latest level; [0, 0] when the latest snapshot has none for it. */
  get(node: string, port: string): Level {
    return this.snapshot[node]?.[port] ?? silent;
  }

  /**
   * Replaces every level and meter reading with this snapshot (meters absent: an ear without the feature, so none) and
   * tells the listeners of each port and each meter that changed.
   */
  replace(next: LevelSnapshot, meters: MeterSnapshot = {}): void {
    const previous = this.snapshot;
    const previousMeters = this.meters;
    this.snapshot = next;
    this.meters = meters;
    const told: Array<() => void> = [];
    for (const [node, ports] of this.listeners) {
      for (const [port, listeners] of ports) {
        const before = previous[node]?.[port] ?? silent;
        const after = next[node]?.[port] ?? silent;
        if (before[0] !== after[0] || before[1] !== after[1]) told.push(...listeners);
      }
    }
    for (const [node, names] of this.meterListeners) {
      for (const [name, listeners] of names) {
        if ((previousMeters[node]?.[name] ?? null) !== (meters[node]?.[name] ?? null)) told.push(...listeners);
      }
    }
    for (const listener of told) listener();
  }

  /** Everything reads silent and every meter no reading (the connection is gone, so nothing is measured). */
  clear(): void {
    this.replace({}, {});
  }

  /** Calls `listener` whenever this meter's reading changes (no reading included); returns the unsubscribe. */
  subscribeMeter(node: string, name: string, listener: () => void): () => void {
    return subscribeIn(this.meterListeners, node, name, listener);
  }

  /** Calls `listener` whenever this port's level changes; returns the unsubscribe. */
  subscribe(node: string, port: string, listener: () => void): () => void {
    return subscribeIn(this.listeners, node, port, listener);
  }
}

/** Adds `listener` under node and key in `listeners`; the unsubscribe removes it and any map it left empty. */
function subscribeIn(
  listeners: Map<string, Map<string, Set<() => void>>>,
  node: string,
  key: string,
  listener: () => void,
): () => void {
  let keys = listeners.get(node);
  if (keys === undefined) listeners.set(node, (keys = new Map()));
  let set = keys.get(key);
  if (set === undefined) keys.set(key, (set = new Set()));
  set.add(listener);
  return () => {
    set.delete(listener);
    if (set.size === 0 && keys.get(key) === set) keys.delete(key);
    if (keys.size === 0 && listeners.get(node) === keys) listeners.delete(node);
  };
}
