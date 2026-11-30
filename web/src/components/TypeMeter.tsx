// A type meter's reading in its row of the node box (docs/editor.md#type-meters): patchbay's ReductionMeter for a
// reduction and its Lamp for a light, fed by the level store, which keeps each reading outside React state as it keeps
// the levels; a kind this editor does not know is its value in text. ear gives each the reading and a reset when the
// connection closes; the bar, its hold and the lamp are patchbay's.
import { Lamp, ReductionMeter, type MeterHandle } from "@mcurcio/patchbay/graph";
import { useCallback, useEffect, useMemo, useRef, useSyncExternalStore } from "react";
import { lightReading, meterDrawing, meterText, reductionReading } from "../meters";
import type { MeterSchema } from "../protocol";
import { useConnection, useEditor } from "./hooks";

/**
 * Which of the node's meters have no reading now, by name; the box redraws only when one of them comes or goes, never
 * on a reading.
 */
export function useMetersEmpty(node: string, names: readonly string[]): ReadonlySet<string> {
  const { levels } = useEditor();
  const key = names.join("\n");
  const subscribe = useCallback(
    (listener: () => void) => {
      const stops = key === "" ? [] : key.split("\n").map((name) => levels.subscribeMeter(node, name, listener));
      return () => stops.forEach((stop) => stop());
    },
    [levels, node, key],
  );
  const empty = useSyncExternalStore(subscribe, () =>
    key === ""
      ? ""
      : key
          .split("\n")
          .filter((name) => levels.meter(node, name) === null)
          .join("\n"),
  );
  return useMemo(() => new Set(empty === "" ? [] : empty.split("\n")), [empty]);
}

function MeterWords({ node, name }: { node: string; name: string }) {
  const { levels } = useEditor();
  const words = useSyncExternalStore(
    useCallback((listener) => levels.subscribeMeter(node, name, listener), [levels, node, name]),
    () => meterText(levels.meter(node, name)),
  );
  return <span className="type-meter-text">{words}</span>;
}

export function TypeMeter({ node, meter }: { node: string; meter: MeterSchema }) {
  const { levels } = useEditor();
  const status = useConnection();
  const handle = useRef<MeterHandle>(null);
  const subscribe = useCallback(
    (listener: () => void) => levels.subscribeMeter(node, meter.name, listener),
    [levels, node, meter.name],
  );
  const readReduction = useCallback(() => reductionReading(levels.meter(node, meter.name)), [levels, node, meter.name]);
  const readLight = useCallback(() => lightReading(levels.meter(node, meter.name)), [levels, node, meter.name]);

  // The Editor clears the readings before it tells the status listeners; the reset also forgets the hold.
  useEffect(() => {
    if (status === "closed") handle.current?.reset();
  }, [status]);

  switch (meterDrawing(meter.kind)) {
    case "reduction":
      return (
        <ReductionMeter
          ref={handle}
          subscribe={subscribe}
          read={readReduction}
          label={meter.name}
          {...(meter.max !== undefined ? { max: meter.max } : {})}
        />
      );
    case "light":
      return <Lamp ref={handle} subscribe={subscribe} read={readLight} label={meter.name} />;
    default:
      return <MeterWords node={node} name={meter.name} />;
  }
}
