import { useCallback, useEffect, useMemo, useState } from "react";
import type { FixRow } from "../../api";

export type Pending = {
  /** Decisions that differ from the active version, ready to send as one batch. */
  changes: { key: string; action: "keep" | "apply" }[];
  keys: Set<string>;
  toggle(row: FixRow): void;
  clear(): void;
};

const slot = (pid: string) => "oaf.pending." + pid;

function read(pid: string): Record<string, boolean> {
  try {
    const value = JSON.parse(sessionStorage.getItem(slot(pid)) ?? "{}");
    return value && typeof value === "object" && !Array.isArray(value) ? value : {};
  } catch { return {}; }
}

/**
 * Keep/re-apply choices waiting for one shared run. They stay in this tab until the active version
 * shows them, so a failed run followed by a restore still has the same list ready.
 */
export function usePending(pid: string, fixes: FixRow[]): Pending {
  const [wanted, setWanted] = useState(() => read(pid));
  useEffect(() => { setWanted(read(pid)); }, [pid]);
  const save = useCallback((next: Record<string, boolean>) => {
    setWanted(next);
    try {
      if (Object.keys(next).length) sessionStorage.setItem(slot(pid), JSON.stringify(next));
      else sessionStorage.removeItem(slot(pid));
    } catch { /* private mode: the list still works until reload */ }
  }, [pid]);
  const open = useMemo(() => fixes.filter((f) => f.key && f.editable && f.key in wanted && !!f.kept !== wanted[f.key]),
    [fixes, wanted]);
  // Drop entries the loaded version already reflects, or whose repair no longer exists.
  useEffect(() => {
    if (!fixes.length || open.length === Object.keys(wanted).length) return;
    save(Object.fromEntries(open.map((f) => [f.key!, wanted[f.key!]])));
  }, [fixes, open, wanted, save]);
  const changes = useMemo(() => open.map((f) => ({ key: f.key!, action: wanted[f.key!] ? "keep" as const : "apply" as const })),
    [open, wanted]);
  const keys = useMemo(() => new Set(open.map((f) => f.key!)), [open]);
  const toggle = useCallback((row: FixRow) => {
    if (!row.key || !row.editable) return;
    const next = { ...wanted };
    if (row.key in next) delete next[row.key];
    else next[row.key] = !row.kept;
    save(next);
  }, [wanted, save]);
  const clear = useCallback(() => save({}), [save]);
  return { changes, keys, toggle, clear };
}
