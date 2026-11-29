// The editor's live controls (docs/editor.md#live-numbers-faders-and-knobs): patchbay's Fader (the form's) and Knob (the
// box's) for a live ramped decimal, each a gesture of ear's (gesture.ts) driven by the control's begin, change, end and
// cancel; and patchbay's NumberStepper for a live number, sent by node.set when its own gesture ends (Enter, a step, the
// focus leaving) at a new value. The rules are gesture.ts's, taper.ts's, live.ts's and form.ts's; this file only hands
// patchbay's controls their value and range and turns their callbacks into the gesture's inputs.
import { Fader as RangeFader, Knob as RangeKnob, NumberStepper } from "@mcurcio/patchbay/primitives";
import { useEffect, useMemo, useRef, useSyncExternalStore } from "react";
import { liveNumberPatch, type FieldView } from "../form";
import type { GestureControl, GestureView } from "../gesture";
import { heldByOther, liveDisabledReason, nodeNumber, shownNumber } from "../live";
import type { GraphNode, JsonObject, SettingSchema } from "../protocol";
import { rangeSpecOf, silenceWord } from "../taper";
import { useConnection, useEditor, useGraphFile } from "./hooks";

/** Why the live controls are disabled now (live.ts), or undefined. */
export function useLiveDisabled(): string | undefined {
  const connection = useConnection();
  const file = useGraphFile();
  return liveDisabledReason(connection, file?.file);
}

/** The window lost the focus or was hidden: every held control lets go (its gesture ends at the shown value). */
export function useReleaseOnBlur(): void {
  const { gestures } = useEditor();
  useEffect(() => {
    const blur = () => gestures.releaseAll();
    const hidden = () => {
      if (document.visibilityState === "hidden") gestures.releaseAll();
    };
    window.addEventListener("blur", blur);
    document.addEventListener("visibilitychange", hidden);
    return () => {
      window.removeEventListener("blur", blur);
      document.removeEventListener("visibilitychange", hidden);
    };
  }, [gestures]);
}

function defaultOf(row: SettingSchema): number {
  return typeof row.default === "number" ? row.default : (row.min ?? 0);
}

/** The session's gesture of a node's key and its state now, re-rendered as it changes. */
function useGesture(node: GraphNode, row: SettingSchema): { control: GestureControl; view: GestureView } {
  const { gestures } = useEditor();
  const control = useMemo(() => gestures.control(node.name, row.key, row), [gestures, node.name, row]);
  const view = useSyncExternalStore(
    (listener) => control.subscribe(listener),
    () => control.get(),
  );
  return { control, view };
}

/**
 * What patchbay's Fader and Knob take of a row and its gesture: the value shown (live.ts's shownNumber), the range and
 * taper (taper.ts), the reset to the row's default, disabled with its reason while idle, and the callbacks that drive
 * ear's gesture.
 */
function rangeProps(node: GraphNode, row: SettingSchema, control: GestureControl, view: GestureView, disabledReason?: string) {
  const held = view.state === "idle" ? heldByOther(node, row.key, view.id) : undefined;
  const reason = view.state !== "idle" ? undefined : (disabledReason ?? (held !== undefined ? "held by another editor" : undefined));
  return {
    ...rangeSpecOf(row),
    value: shownNumber(node, row, view),
    resetValue: defaultOf(row),
    disabled: reason !== undefined,
    ...(reason !== undefined ? { reason } : {}),
    labels: { silence: silenceWord },
    onBegin: () => control.press(),
    onChange: (value: number) => control.move(value),
    onEnd: () => control.release(),
    onCancel: () => control.escape(),
  };
}

/** The words under a control while its gesture says something: a lost connection's, or a refused tick's. */
function GestureWords({ view }: { view: GestureView }) {
  if (view.lost !== undefined)
    return (
      <p className="settings-hint live-lost" role="status">
        {view.lost}
      </p>
    );
  // No live role: the toast announces it.
  if (view.refused !== undefined) return <p className="settings-problem live-lost">{view.refused}</p>;
  return null;
}

/** What patchbay's Field sets on its control: a live control passes them on to its input. */
interface FieldControl {
  id?: string;
  "aria-describedby"?: string;
  "aria-invalid"?: boolean | "true" | "false" | "grammar" | "spelling";
}

/** The form's fader for a live ramped decimal (feature gestures), with a number stepper beside it for an exact value. */
export function Fader({
  node,
  field,
  disabledReason,
  onCommit,
  ...control
}: {
  node: GraphNode;
  field: FieldView;
  disabledReason: string | undefined;
  onCommit: (key: string, patch: JsonObject) => void;
} & FieldControl) {
  const row = field.row!;
  const gesture = useGesture(node, row);
  const range = rangeProps(node, row, gesture.control, gesture.view, disabledReason);
  return (
    <div className={`live-fader-row${gesture.view.pending ? " live-pending" : ""}`}>
      <RangeFader className="live-fader nokey" {...control} {...range} showValue={false} />
      <LiveNumber
        node={node}
        field={field}
        disabledReason={disabledReason}
        onCommit={onCommit}
        label={`${node.name} ${row.key}`}
        showing={range.value}
      />
      <GestureWords view={gesture.view} />
    </div>
  );
}

/** The box's knob for a live ramped decimal not in a family (feature gestures), in NodeBox's controls row. */
export function Knob({ node, row, disabledReason }: { node: GraphNode; row: SettingSchema; disabledReason: string | undefined }) {
  const gesture = useGesture(node, row);
  return (
    <RangeKnob
      className={gesture.view.pending ? "live-pending" : undefined}
      label={row.key}
      {...rangeProps(node, row, gesture.control, gesture.view, disabledReason)}
    />
  );
}

/**
 * A live number: patchbay's NumberStepper, its value ear's (or a held fader's beside it), sent by node.set when its own
 * gesture ends at another value (Enter, a step, the focus leaving with a step made); a typed draft that is no number is
 * the stepper's to refuse.
 */
export function LiveNumber({
  node,
  field,
  disabledReason,
  onCommit,
  label,
  showing,
  ...control
}: {
  node: GraphNode;
  field: FieldView;
  disabledReason: string | undefined;
  onCommit: (key: string, patch: JsonObject) => void;
  /** Its accessible name, when no Field names it (beside a fader, which the Field names). */
  label?: string;
  /** The value a held fader beside it shows, in place of ear's. */
  showing?: number;
} & FieldControl) {
  const { types, graph } = useEditor();
  // The value its gesture began at: only a gesture that ends elsewhere is sent.
  const start = useRef<number | undefined>(undefined);
  const row = field.row;
  if (row === undefined) return null;
  const disabled = disabledReason !== undefined || field.disabledBy !== undefined;
  const value = showing ?? nodeNumber(node, row);
  return (
    <NumberStepper
      className="live-number"
      {...control}
      {...(label !== undefined ? { label } : {})}
      value={value}
      {...(field.min !== undefined ? { min: field.min } : {})}
      {...(field.max !== undefined ? { max: field.max } : {})}
      {...(field.step !== undefined ? { step: field.step } : {})}
      {...(row.decimals !== undefined ? { decimals: row.decimals } : row.kind === "wholeNumber" ? { decimals: 0 } : {})}
      {...(field.unit !== undefined ? { unit: field.unit } : {})}
      disabled={disabled}
      onBegin={(at) => {
        start.current = at;
      }}
      onEnd={(at) => {
        const from = start.current;
        start.current = undefined;
        if (at === from) return;
        const schema = types.schemaOf(graph.get(), node.type);
        const made = schema !== undefined ? liveNumberPatch(schema, field.key, String(at)) : undefined;
        if (made !== undefined && "patch" in made) onCommit(field.key, made.patch);
      }}
    />
  );
}
