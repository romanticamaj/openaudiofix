import { ORDER } from "../../moduleOrder";
import type { FixRow } from "../../api";

/** Above this many rows the fix list renders only a window of rows. Measured: a few thousand plain buttons stay smooth. */
export const VIRTUAL_THRESHOLD = 2000;
/** Fixed row height in px; the virtual window and the CSS both rely on it. */
export const ROW_H = 32;


export function filterFixes(fixes: FixRow[], kind: string | "all"): FixRow[] {
  return kind === "all" ? fixes : fixes.filter((f) => f.module === kind);
}

/** The modules present, declip → glitch → denoise → speech first, then anything unknown in first-seen order. */
export function fixKinds(fixes: FixRow[]): string[] {
  const seen = new Set(fixes.map((f) => f.module));
  return [...ORDER.filter((m) => seen.has(m)), ...[...seen].filter((m) => !ORDER.includes(m))];
}

/** Half-open row range [first, last) to render for a scroll position, with `overscan` rows either side. */
export function visibleRange(scrollTop: number, viewport: number, rowH: number, total: number, overscan = 8): [number, number] {
  const first = Math.floor(Math.max(0, scrollTop) / rowH);
  const last = Math.ceil((Math.max(0, scrollTop) + viewport) / rowH);
  return [Math.max(0, Math.min(total, first - overscan)), Math.min(total, last + overscan)];
}

export type ReviewOrder = "time" | "priority" | "flag" | "listened" | "kept";

/** One representative per defect first. Rank gaps by time, local edits by measured change energy.
 * Legacy results without measurements fall back to duration. Never infer detection confidence. */
export function reviewRows(rows: FixRow[], order: ReviewOrder) {
  if (order === "time") return rows;
  if (order !== "priority") return rows.filter((r) => order === "kept" ? r.kept : r.mark === order);
  const score = (f: FixRow) => f.module === "speech" || f.energy == null ? f.end - f.start : f.energy;
  const sorted = rows.filter((r) => r.editable !== false).sort((a, b) => {
    const types = Number(b.module === "speech") - Number(a.module === "speech");
    const measured = Number(b.energy != null) - Number(a.energy != null);
    return types || measured || score(b) - score(a) || a.start - b.start;
  });
  const first = new Set<string>();
  const examples: FixRow[] = [], other: FixRow[] = [];
  for (const r of sorted) {
    const type = r.module + "/" + r.kind;
    (first.has(type) ? other : examples).push(r);
    first.add(type);
  }
  return [...examples, ...other];
}
