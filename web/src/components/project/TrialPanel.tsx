import { useEffect, useMemo, useState, useSyncExternalStore } from "react";
import { api, type Project, type Trial, type ModuleParams } from "../../api";
import { fmtTime } from "../../format";
import { useT } from "../../i18n";
import { Transport } from "../../transport";
import { useToast } from "../ui/Toast";
import type { ModuleChoice } from "./useModuleChoice";

const signature = (ids: string[], params: ModuleParams) =>
  JSON.stringify(ids.map((id) => [id, Object.entries(params[id] ?? {}).sort(([a], [b]) => a.localeCompare(b))]));

function TrialPlayer({ pid, trial }: { pid: string; trial: Trial }) {
  const { t } = useT();
  const tp = useMemo(() => new Transport((url) => new Audio(url)), []);
  useSyncExternalStore((f) => tp.subscribe(f), () => [tp.t.toFixed(2), tp.playing, tp.cur, tp.loop?.mode, tp.issue].join("|"));
  useEffect(() => {
    tp.dur = trial.samples / trial.sr;
    tp.setSources(["original", "final"].map((id) => ({ id, url: `/api/projects/${pid}/trial/${trial.id}/${id}` })), "final");
    return () => tp.destroy();
  }, [pid, trial, tp]);
  const play = (id: string) => {
    if (tp.loop) tp.setLoop(null);
    tp.select(id);
    if (!tp.playing) tp.toggle();
  };
  return <>
    <div className="review-buttons">
      <button type="button" aria-pressed={tp.cur === "original"} onClick={() => play("original")}>{t("results.original")}</button>
      <button type="button" aria-pressed={tp.cur === "final"} onClick={() => play("final")}>{t("trial.processed")}</button>
      <button type="button" aria-pressed={!!tp.loop} onClick={() => {
        tp.seek(0); tp.setLoop(tp.loop ? null : "ab", tp.dur);
      }}>{t("listen.ab")}</button>
      <button type="button" onClick={() => tp.toggle()}>{t(tp.playing ? "results.pause" : "results.play")}</button>
      <span className="mono">{fmtTime(trial.start + tp.t)} / {fmtTime(trial.end)}</span>
    </div>
    {tp.issue && <p role={tp.issue === "waiting" ? "status" : "alert"} className="playback-issue">{t("listen." + tp.issue)}</p>}
    <input aria-label={t("trial.position")} type="range" min="0" step="0.01" max={trial.samples / trial.sr}
      value={tp.t} onChange={(e) => tp.seek(Number(e.target.value))} />
  </>;
}

export function TrialPanel({ project: p, choice }: { project: Project; choice: ModuleChoice }) {
  const { t } = useT();
  const toast = useToast();
  const duration = p.samples && p.sr ? p.samples / p.sr : p.duration_s ?? 0;
  const [opened, setOpened] = useState(p.trial_preview?.state === "processing");
  const [start, setStart] = useState(String(p.trial_preview?.start ?? 0));
  const [end, setEnd] = useState(String(p.trial_preview?.end ?? Math.min(duration, 15)));
  const [trial, setTrial] = useState<Trial | null>(p.trial_preview ?? null);
  const [sending, setSending] = useState(false);
  const a = Number(start), b = Number(end);
  const valid = start !== "" && end !== "" && a >= 0 && b > a && b <= duration + 0.0005 && b-a <= 30;
  const active = trial?.state === "processing";
  const spots = choice.mods.flatMap((m) => {
    const list = p.scan?.[m.id]?.summary.examples;
    if (!m.opt_in || m.state !== "installed" || !Array.isArray(list)) return [];
    return list.map((e: { start: number; end: number; channel: number }) => ({ ...e, id: m.id }));
  }).sort((x, y) => x.start - y.start);
  function chooseSpot(index: string) {
    const item = spots[Number(index)];
    if (!index || !item) return;
    setStart(String(Math.max(0, Math.floor((item.start-1)*1000)/1000)));
    setEnd(String(Math.min(duration, Math.ceil((item.end+1)*1000)/1000)));
    if (!choice.on[item.id]) choice.toggle(item.id);
  }
  const current = trial && valid && Math.abs(trial.start-a) < 1/trial.sr && Math.abs(trial.end-b) < 1/trial.sr
    && signature(trial.modules, trial.params) === signature(choice.chosen, choice.params);
  useEffect(() => {
    if (!trial || !active || sending) return;
    let live = true;
    const timeout = setTimeout(() => {
      api.trialStatus(p.id, trial.id).then((r) => { if (live) setTrial(r); },
        (e) => { if (live) { toast.error(e); setTrial(null); } });
    }, 750);
    return () => { live = false; clearTimeout(timeout); };
  }, [active, sending, trial, p.id, toast]);
  async function send() {
    setSending(true);
    try {
      const result = active ? await api.cancelTrial(p.id, trial!.id) : await api.trial(p.id, a, b, choice.chosen, choice.params);
      setTrial(result);
    } catch (e) { toast.error(e); } finally { setSending(false); }
  }
  return (
    <details className="creator-panel" open={opened} onToggle={(e) => setOpened(e.currentTarget.open)}>
      <summary>{t("trial.title")}</summary>
      <div className="creator-fields">
        <p className="muted">{t("trial.note")}</p>
        {spots.length > 0 && <>
          <label>{t("trial.spots")}
            <select value="" onChange={(e) => chooseSpot(e.target.value)} disabled={active || sending}>
              <option value="">{t("trial.spotHint")}</option>
              {spots.map((s, i) => <option key={i} value={String(i)}>{t("trial.spotOption", {
                module: t("module." + s.id), time: fmtTime(s.start), channel: s.channel + 1,
              })}</option>)}
            </select>
          </label>
          <small className="muted">{t("trial.spotNote")}</small>
        </>}
        <div className="trial-range">
          <label>{t("trial.start")}<input type="number" value={start} min={0} max={duration} step="any" onChange={(e) => setStart(e.target.value)} /></label>
          <label>{t("trial.end")}<input type="number" value={end} min={0} max={duration} step="any" onChange={(e) => setEnd(e.target.value)} /></label>
          <button type="button" onClick={send} disabled={sending || (!active && (!valid || !choice.chosen.length))}>
            {t(active ? "trial.cancel" : "trial.run")}
          </button>
        </div>
        {!valid && <div role="alert">{t("trial.invalid")}</div>}
        <div role="status">
          {active && t("trial.running")}
          {trial?.state === "failed" && (trial.error?.message || t("trial.failed"))}
          {trial?.state === "done" && !current && t("trial.stale")}
        </div>
        {opened && trial?.state === "done" && current && <TrialPlayer key={trial.id} pid={p.id} trial={trial} />}
      </div>
    </details>
  );
}
