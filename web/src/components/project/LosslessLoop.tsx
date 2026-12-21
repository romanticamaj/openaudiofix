import { useCallback, useEffect, useRef, useState } from "react";
import { fmtBytes, fmtTime } from "../../format";
import { useT } from "../../i18n";
import { useToast } from "../ui/Toast";

const SOURCES = ["original", "final", "d_chain"] as const;
type Src = typeof SOURCES[number];
type Session = {
  ctx: AudioContext; gains: Record<Src, GainNode>; nodes: AudioBufferSourceNode[];
  bytes: number; ms: number; from: number; to: number;
};

export const clipUrl = (pid: string, src: string, from: number, to: number, rev = 0) =>
  `/api/projects/${pid}/clip.wav?src=${src}&t0=${from}&t1=${to}&v=${rev}`;

function context(sr: number): AudioContext {
  const Ctx: typeof AudioContext = window.AudioContext ?? (window as any).webkitAudioContext;
  // At the file's own rate nothing is resampled. Some devices refuse unusual rates.
  try { return new Ctx({ sampleRate: sr }); } catch { return new Ctx(); }
}

/**
 * Close listening on the looped section. Original, result and their difference are fetched as
 * uncompressed audio at one shared gain and run in step, so switching never moves the playhead.
 */
export function LosslessLoop({ projectId, rev, sr, loop, playing, pause }: {
  projectId: string; rev?: number; sr: number; loop: { from: number; to: number } | null;
  playing: boolean; pause(): void;
}) {
  const { t } = useT();
  const toast = useToast();
  const [session, setSession] = useState<Session | null>(null);
  const [busy, setBusy] = useState(false);
  const [heard, setHeard] = useState<Src>("final");
  const live = useRef<Session | null>(null);
  const stop = useCallback(() => {
    const s = live.current;
    live.current = null;
    setSession(null);
    if (!s) return;
    for (const node of s.nodes) { try { node.stop(); } catch { /* not started */ } }
    void s.ctx.close();
  }, []);
  useEffect(() => stop, [stop]);
  // One thing plays at a time, and a session belongs to the section it was made for.
  const moved = !!session && (!loop || loop.from !== session.from || loop.to !== session.to);
  useEffect(() => { if (session && (playing || moved)) stop(); }, [session, playing, moved, stop]);

  async function start() {
    if (!loop) return;
    const { from, to } = loop;
    if (playing) pause();
    setBusy(true);
    const began = performance.now();
    const ctx = context(sr);
    try {
      const data = await Promise.all(SOURCES.map(async (src) => {
        const r = await fetch(clipUrl(projectId, src, from, to, rev));
        if (!r.ok) throw new Error(t("listen.losslessFailed"));
        return r.arrayBuffer();
      }));
      const bytes = data.reduce((n, d) => n + d.byteLength, 0);
      const buffers = await Promise.all(data.map((d) => ctx.decodeAudioData(d)));
      await ctx.resume();
      const at = ctx.currentTime + 0.05;
      const gains = {} as Record<Src, GainNode>;
      const nodes = SOURCES.map((src, i) => {
        const node = ctx.createBufferSource();
        node.buffer = buffers[i];
        node.loop = true;
        gains[src] = ctx.createGain();
        gains[src].gain.value = src === heard ? 1 : 0;
        node.connect(gains[src]).connect(ctx.destination);
        node.start(at);
        return node;
      });
      const made = { ctx, gains, nodes, bytes, ms: performance.now() - began, from, to };
      live.current = made;
      setSession(made);
    } catch (e) {
      void ctx.close();
      toast.error(e);
    } finally { setBusy(false); }
  }

  function choose(src: Src) {
    setHeard(src);
    const s = live.current;
    if (!s) return;
    const now = s.ctx.currentTime;
    for (const key of SOURCES) {
      const g = s.gains[key].gain;
      g.cancelScheduledValues(now);
      g.setValueAtTime(g.value, now);
      g.linearRampToValueAtTime(key === src ? 1 : 0, now + 0.008); // short enough to stay on the same syllable
    }
  }

  if (!loop && !session) return null;
  if (!session) return (
    <div className="lossless" data-transport-keys="">
      <button type="button" disabled={busy || !loop} onClick={start}>{t(busy ? "listen.losslessLoading" : "listen.lossless")}</button>
      <span className="muted">{t("listen.losslessHint")}</span>
    </div>
  );
  return (
    <div className="lossless" data-transport-keys="">
      <div className="ws-seg" role="group" aria-label={t("listen.lossless")}>
        {SOURCES.map((src) => <button type="button" key={src} aria-pressed={heard === src} onClick={() => choose(src)}>
          {t("listen.clip." + src)}</button>)}
      </div>
      <button type="button" onClick={stop}>{t("listen.losslessStop")}</button>
      <a href={clipUrl(projectId, heard, session.from, session.to, rev)}
         download={`${heard}_${session.from.toFixed(2)}-${session.to.toFixed(2)}.wav`}>{t("listen.losslessSave")}</a>
      <span className="muted" role="status">{t("listen.losslessReady", {
        from: fmtTime(session.from), to: fmtTime(session.to), s: (session.ms / 1000).toFixed(1), size: fmtBytes(session.bytes) })}</span>
    </div>
  );
}
