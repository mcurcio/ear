// The diagnostics counters (docs/editor.md#counters): a node box's mark beside its state word, the graph's dropouts
// badge beside "not realtime", and the panel's lists of every total (patchbay's KeyValue, the last minute's rise in a
// row's aside), an unknown counter by its name in code and its number. What
// each shows is counters.ts's; every mark has its words, never colour alone.
import type { CounterMark, CounterRow, DropoutBadge } from "../counters";
import { Badge, KeyValue, SectionTitle, WarnMark } from "@mcurcio/patchbay/primitives";

/** The mark alone, where its words are the text beside it. */
function Glyph() {
  return (
    <span aria-hidden="true">
      <WarnMark label="" />
    </span>
  );
}

/** The box's mark: nothing unless a loss counter of the node rose in the last minute. */
export function NodeCounterMark({ mark }: { mark: CounterMark }) {
  if (!mark.warning) return null;
  return (
    <span className="counter-mark" title={mark.title}>
      <WarnMark label={mark.warningText} />
    </span>
  );
}

/** The graph's badge: nothing unless the driver cut a cycle in the last minute. */
export function DropoutsBadge({ badge }: { badge: DropoutBadge | undefined }) {
  if (badge === undefined) return null;
  return (
    <Badge tone="warn" title={badge.title}>
      <Glyph />
      {badge.text}
    </Badge>
  );
}

/**
 * A panel's totals under its heading, patchbay's KeyValue: a row per counter, an unknown one's name in code, and a
 * row whose counter rose in the last minute carrying the mark and how much in its aside; nothing without counters (an
 * ear without the feature).
 */
export function CounterTable({ heading, rows }: { heading: string; rows: CounterRow[] }) {
  if (rows.length === 0) return null;
  return (
    <section className="counter-table">
      <SectionTitle level={3}>{heading}</SectionTitle>
      <KeyValue
        label={heading}
        rows={rows.map((row) => ({
          key: row.label,
          value: row.text,
          title: row.title,
          ...(row.known ? {} : { keyFont: "code" }),
          ...(row.warning
            ? {
                aside: (
                  <>
                    <Glyph /> <span className="counter-recent">{row.warningText}</span>
                  </>
                ),
              }
            : {}),
        }))}
      />
    </section>
  );
}
