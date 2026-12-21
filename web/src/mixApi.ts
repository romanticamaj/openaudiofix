import { ApiError, req, type ApiErr, type GroupDetail } from "./api";

export type Channel = {
  id: string; offset_s: number; drift_ppm: number;
  gain_db: number; mute: boolean; solo: boolean; invert: boolean; bleed_db: number;
};
export type Controls = { source: "original" | "processed"; tracks: Channel[] };
export type Timing = {
  id: string; status: "reference" | "matched" | "unknown";
  offset_s: number | null; drift_ppm: number | null;
  inverted: boolean; correlation: number | null;
  anchors: { time_s: number; offset_s: number; correlation: number }[];
};
export type Analysis = { search_s: number; tracks: Timing[] };
export type MixInfo = {
  frames: number; rate: number; origin_s: number; peak: number; gain_db: number; leak_seconds: number[];
};
export type Render = Partial<MixInfo> & {
  id: string; state: string; settings: Controls; pct: number; error?: ApiErr | null;
  stale: boolean; files: { name: string; url: string }[]; created: number;
  markers?: { count: number; url: string | null };
};
export type PanelState = { settings: Controls | null; analysis: Analysis | null; render: Render | null; previous: Render | null };

export function controlsFor(g: GroupDetail): Controls {
  return {
    source: g.tracks.every((t) => t.state === "done") ? "processed" : "original",
    tracks: g.tracks.map((t) => ({ id: t.id, offset_s: 0, drift_ppm: 0, gain_db: 0, mute: false,
      solo: false, invert: false, bleed_db: 0 })),
  };
}

/** Apply only measured quantities. A lone clap cannot set the clock rate. */
export function applyAnalysis(settings: Controls, analysis: Analysis): Controls {
  const tracks = settings.tracks.map((track) => {
    const match = analysis.tracks.find((item) => item.id === track.id);
    if (!match || match.status === "unknown" || match.offset_s == null) return track;
    return { ...track, offset_s: match.offset_s, drift_ppm: match.drift_ppm ?? track.drift_ppm, invert: match.inverted };
  });
  return { ...settings, tracks };
}

export function mixBounds(g: GroupDetail, tracks: Channel[]) {
  const firstFrame = Math.floor(Math.min(0, ...tracks.map((t) => t.offset_s)) * 48000 + 1e-8);
  const origin = firstFrame / 48000;
  const lanes = tracks.map((t, i) => {
    const p = g.tracks[i];
    const seconds = p.samples && p.sr ? p.samples/p.sr : p.duration_s ?? 0;
    return { start: t.offset_s-origin, length: seconds*(1+t.drift_ppm/1e6) };
  });
  const endFrame = Math.ceil(Math.max(...lanes.map((l, i) => tracks[i].offset_s + l.length)) * 48000 - 1e-8);
  const duration = Math.max(1, endFrame - firstFrame) / 48000;
  return { origin, duration, lanes };
}

const root = (id: string) => "/api/groups/" + id + "/mix";
export const mixApi = {
  waveforms: (id: string, source: Controls["source"]) =>
    req<{ tracks: { id: string; peaks: number[] }[] }>("GET", root(id) + "/waveforms?source=" + source),
  load: (id: string) => req<PanelState>("GET", root(id)),
  analyze: (id: string) => req<Analysis>("POST", "/api/groups/" + id + "/sync"),
  save: (id: string, body: Controls) => req<Controls>("PUT", root(id) + "/settings", body),
  render: (id: string, body: Controls) => req<Render>("POST", root(id), body),
  cancel: (id: string, job: string) => req<Render>("POST", root(id) + "/" + job + "/cancel"),
  remove: (id: string, job: string) => req<{ ok: boolean }>("DELETE", root(id) + "/" + job),
  preview: async (id: string, controls: Controls, start: number, duration: number, signal: AbortSignal) => {
    const r = await fetch(root(id) + "/preview", {
      method: "POST", signal, headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ ...controls, start_s: start, duration_s: duration }),
    });
    if (!r.ok) {
      const data = await r.json().catch(() => ({}));
      throw new ApiError(r.status, data.code ?? "internal_error", data.message ?? r.statusText);
    }
    return { info: JSON.parse(r.headers.get("X-Mix-Info")!) as MixInfo, audio: await r.blob() };
  },
};
