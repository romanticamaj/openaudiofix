import { useSyncExternalStore } from "react";
import type { Project } from "../../api";
import { fmtTime } from "../../format";
import { useT } from "../../i18n";
import type { View } from "../../timelineMath";
import { Timeline } from "../Timeline";
import { LosslessLoop } from "./LosslessLoop";
import { Minimap } from "./Minimap";
import type { ResultsTransport } from "./useResultsTransport";

/** The done-state centre column: toolbar, waveform, minimap, transport bar and notes. */
export function Workspace({ project, rt, view, onView }: {
  project: Project; rt: ResultsTransport; view: View; onView: (v: View) => void;
}) {
  const { t } = useT();
  const { tp, sources, diffs, finalId, diffId, setDiffId, stageId, setStageId, fixes } = rt;
  // Re-render on every transport change (time, source, play state); kept here so the fix list does not.
  useSyncExternalStore((f) => tp.subscribe(f), () => `${tp.cur}|${tp.playing}|${tp.issue}|${tp.t.toFixed(2)}|${tp.fixCount}|${tp.fixIndex()}|${tp.loop?.mode}|${tp.margin}|${tp.loop?.from}|${tp.loop?.to}`);

  const res = project.result;
  const sr = project.sr ?? 48000;
  const duration = project.duration_s ?? 0;
  const cur = tp.cur || finalId;
  const isDiff = cur.startsWith("d");
  const isStage = cur !== "original" && !isDiff;
  const curDiff = isDiff ? diffs.find((d) => d.id === cur) : undefined;
  const curStage = sources.find((s) => s.id === cur);
  // one row of step buttons, for the chosen button: the result after each step, or what each step removed
  const steps = sources.filter((s) => s.id !== "original");
  const stepDiffs = diffs.filter((d) => d.id !== "d_chain");
  const mod = (m?: string | null) => t(`module.${m ?? ""}`);
  const caption = cur === "original" ? t("listen.nowOriginal")
    : isDiff ? (curDiff?.id === "d_chain" || !curDiff?.module ? t("listen.nowRemoved") : t("listen.nowRemovedBy", { module: mod(curDiff.module) }))
    : cur === finalId || !curStage?.module ? t("listen.nowProcessed") : t("listen.nowAfter", { module: mod(curStage.module) });

  const seg = (label: string, key: string, pressed: boolean, onClick: () => void, disabled = false) => (
    <button type="button" aria-pressed={pressed} disabled={disabled} onClick={onClick}>
      {label} <span className="kbd" aria-hidden="true">{key}</span>
    </button>
  );

  return (
    <div className="workspace" data-testid="workspace-slot">
      <div className="ws-toolbar" data-transport-keys="">
        <div className="ws-seg" role="group">
          {seg(t("results.original"), "1", cur === "original", () => tp.select("original"))}
          {seg(t("workspace.repaired"), "2", isStage, () => tp.select(stageId))}
          {seg(t("results.diff"), "3", isDiff, () => tp.select(diffId), !diffs.length)}
        </div>
        <div className="ws-nav">
          <span title={t("results.groupNote")} data-testid="fix-counter" className="muted mono">{t("results.fixCounter", { k: tp.fixIndex(), n: tp.fixCount })}</span>
          <button type="button" onClick={rt.prev}><span aria-hidden="true">‹ </span>{t("workspace.prev")}</button>
          <button type="button" onClick={rt.next}>{t("workspace.next")}<span aria-hidden="true"> ›</span></button>
          <button type="button" onClick={() => onView({ t0: 0, t1: duration })}>{t("results.zoomFit")}</button>
        </div>
      </div>
      {(isStage && steps.length > 1) || (isDiff && stepDiffs.length > 0 && steps.length > 1) ? (
        <div className="ws-steps" role="group" aria-label={isDiff ? t("listen.stepsRemoved") : t("listen.stepsAfter")}>
          <span className="ws-steps-label muted">{isDiff ? t("listen.stepsRemoved") : t("listen.stepsAfter")}</span>
          {isDiff ? (<>
            <button type="button" className="chip" aria-pressed={cur === "d_chain"}
                    onClick={() => { setDiffId("d_chain"); tp.select("d_chain"); }}>{t("listen.allSteps")}</button>
            {stepDiffs.map((d) => (
              <button key={d.id} type="button" className="chip" aria-pressed={cur === d.id}
                      onClick={() => { setDiffId(d.id); tp.select(d.id); }}>{mod(d.module)}</button>
            ))}
          </>) : steps.map((s) => (
            <button key={s.id} type="button" className="chip" aria-pressed={cur === s.id}
                    onClick={() => { setStageId(s.id); tp.select(s.id); }}>{mod(s.module)}</button>
          ))}
        </div>
      ) : null}
      <p className="ws-caption" data-testid="listen-caption">
        {caption}{isDiff && curDiff?.gain_db ? ` ${t(curDiff.gain_db > 0 ? "listen.raised" : "listen.lowered", { db: Math.abs(curDiff.gain_db).toFixed(1) })}` : ""}
      </p>
      <Timeline projectId={project.id} src={cur} rev={res?.rev} duration={duration} sr={sr} fixes={fixes} transport={tp} view={view} onView={onView} />
      <Minimap projectId={project.id} src={cur} rev={res?.rev} duration={duration} view={view} onView={onView} onSeek={(t) => tp.seek(t)} />
      <div className="ws-transport" data-transport-keys="">
        <button type="button" className="ws-play" onClick={() => tp.toggle()} aria-label={tp.playing ? t("results.pause") : t("results.play")}>
          {tp.playing
            ? <svg width="12" height="12" viewBox="0 0 12 12" fill="currentColor" aria-hidden="true"><path d="M2.5 1.5h2.5v9H2.5zM7 1.5h2.5v9H7z" /></svg>
            : <svg width="12" height="12" viewBox="0 0 12 12" fill="currentColor" aria-hidden="true"><path d="M2.5 1.5v9l8-4.5z" /></svg>}
        </button>
        <span className="ws-tc mono">{fmtTime(tp.t)} / {fmtTime(duration)}</span>
        <span className="ws-sp" />
        <span className="muted ws-keys">{t("results.keys")}</span>
        {tp.issue && <span role={tp.issue === "waiting" ? "status" : "alert"} className="playback-issue">{t("listen." + tp.issue)}</span>}
      </div>
      <div className="listen-loop" data-transport-keys="">
        <div className="ws-seg" role="group" aria-label={t("listen.loop")}>
          {seg(t("listen.loop"), "L", tp.loop?.mode === "repeat", () => tp.setLoop(tp.loop?.mode === "repeat" ? null : "repeat"))}
          {seg(t("listen.ab"), "⇧ L", tp.loop?.mode === "ab", () => tp.setLoop(tp.loop?.mode === "ab" ? null : "ab"))}
        </div>
        <label>{t("listen.margin")} <select className="ws-select" value={tp.margin}
          onChange={(e) => tp.setMargin(Number(e.target.value))}>
          {[0.25, 0.5, 1, 2, 3, 5].map((v) => <option value={v} key={v}>{v} s</option>)}
        </select></label>
        {tp.loop && <span className="mono" data-testid="loop-range">{fmtTime(tp.loop.from)} – {fmtTime(tp.loop.to)}</span>}
      </div>
      <LosslessLoop projectId={project.id} rev={res?.rev} sr={sr} playing={tp.playing} pause={() => tp.toggle()}
        loop={tp.loop ? { from: tp.loop.from, to: tp.loop.to } : null} />
      {res && res.preview_gain_db < 0 ? <p className="muted ws-note">{t("results.levelNote", { db: Math.abs(res.preview_gain_db).toFixed(1) })}</p> : null}
      {res?.cleaned ? <p className="muted ws-note">{t("results.cleaned")}</p> : null}
    </div>
  );
}
