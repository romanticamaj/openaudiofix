// web/src/status.ts
import type { ModuleInfo, Project } from "./api";

export type Group = "done" | "busy" | "waiting" | "failed";

export function stateGroup(state: string): Group {
  switch (state) {
    case "done": return "done";
    case "scanning": case "processing": return "busy";
    case "needs_stream": case "ready": return "waiting";
    default: return "failed";
  }
}

export const TONE: Record<Group, "ok" | "run" | "wait" | "fail"> = { done: "ok", busy: "run", waiting: "wait", failed: "fail" };

export type GpuSummary = { tone: "ok" | "run" | "wait" | "idle" | "fail"; key: string; vars: Record<string, string | number> };

export function gpuSummary(m: ModuleInfo | undefined): GpuSummary {
  if (!m) return { tone: "idle", key: "gpu.card.none", vars: {} };
  const d = m.detail ?? {};
  switch (m.state) {
    case "installed": return { tone: "ok", key: "gpu.card.ready", vars: { gpu: d.gpu ?? "", speed: d.speed_x ?? "" } };
    case "checking": case "verifying": return { tone: "run", key: "gpu.card.installing", vars: { pct: "" } };
    case "downloading": return { tone: "run", key: "gpu.card.installing", vars: { pct: `${Math.round(d.pct ?? 0)}%` } };
    case "ready_to_download": return { tone: "wait", key: "gpu.card.confirm", vars: {} };
    case "blocked": case "failed": return { tone: "fail", key: "gpu.card.unavailable", vars: {} };
    default: return { tone: "idle", key: "gpu.card.none", vars: {} };
  }
}

/**
 * One state for a multitrack group, in the order the person has to act on: a track waiting for a choice, then
 * failures, then work in progress, then tracks ready to start; done only when every track is done.
 */
export function groupState(tracks: Pick<Project, "state">[]): string {
  const has = (s: string) => tracks.some((t) => t.state === s);
  for (const s of ["needs_stream", "failed", "cancelled", "processing", "scanning", "ready"]) if (has(s)) return s;
  return tracks.length ? "done" : "ready";
}

/** A track's chain and settings, comparable across tracks. */
export function chainKey(p: Pick<Project, "modules" | "params">): string {
  return JSON.stringify([p.modules ?? [], p.params ?? {}]);
}

export function projectFixCount(p: Project): number {
  return Object.values(p.result?.counts ?? {}).reduce((a, b) => a + b, 0);
}
