// The recent mark (docs/editor.md#recent-marks): patchbay's WarningGlyph, always in the warn tone whatever the badge
// or text around it. With its words it is an image named by them, where it stands alone; without, it is hidden from
// screen readers, where its words are already the text beside it.
import { WarningGlyph } from "@mcurcio/patchbay/icons";

export function WarningMark({ words }: { words?: string }) {
  return <WarningGlyph className="warning-mark" aria-label={words} />;
}
