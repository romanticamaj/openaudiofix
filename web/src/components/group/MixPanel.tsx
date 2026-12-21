import { useEffect, useRef, useState } from "react";
import type { GroupDetail } from "../../api";
import { fmtBytes, fmtTime } from "../../format";
import { useT } from "../../i18n";
import { applyAnalysis, controlsFor, mixApi, mixBounds, usable, type Channel, type Controls, type Estimate, type MixInfo,
         type PanelState, type Render, type Timing } from "../../mixApi";
import { useToast } from "../ui/Toast";
import { MixPreview } from "./MixPreview";

type FieldProps = { label: string; value: number; min: number; max: number; change(v: number): void };

function ControlInput({ label, value, min, max, change }: FieldProps) {
  // Keep partially typed decimals until blur. Display external timing changes
  // directly, without a second render after the controls have been applied.
  const [draft, setDraft] = useState<string | null>(null);
  const text = draft ?? String(value);
  const valid = (raw: string) => raw !== "" && Number.isFinite(+raw) && +raw >= min && +raw <= max;
  return <label>{label}
    <input type="number" step="any" min={min} max={max} value={text} aria-invalid={!valid(text)}
      onChange={(e) => {
        setDraft(e.target.value);
        if (valid(e.target.value)) change(Number(e.target.value));
      }} onBlur={() => setDraft(null)} />
  </label>;
}

function TimingResult({ item }: { item: Timing }) {
  const { t } = useT();
  if (item.status === "reference") return <span className="mix-ref">{t("mix.reference")}</span>;
  if (item.status === "unknown") return <span className="warn">{t("mix.unknown")}</span>;
  const first = item.anchors[0], last = item.anchors.at(-1);
  return <div className="mix-estimate">
    <b>{(item.offset_s! * 1000).toFixed(2)} ms · {item.drift_ppm == null ? t("mix.offsetOnly") : item.drift_ppm.toFixed(1) + " ppm"}</b>
    {item.inverted && <span className="warn">{t("mix.reversed")}</span>}
    <span className="muted">{t("mix.correlation", { value: item.correlation!.toFixed(2), count: item.anchors.length })}</span>
    {first && last && first !== last && <details><summary>{t("mix.anchors")}</summary>
      {[first, last].map((p) => <div key={p.time_s}>{t("mix.match", { at: fmtTime(p.time_s), ms: (1000*p.offset_s).toFixed(2) })}</div>)}
    </details>}
  </div>;
}

function Mic({ name, index, item, timing, leakage, patch, repaired, setSource }: {
  name: string; index: number; item: Channel; timing?: Timing; leakage: number; patch(v: Partial<Channel>): void;
  repaired: boolean; setSource(v: Channel["source"]): void;
}) {
  const { t } = useT();
  return <fieldset className="mix-mic" aria-label={name}>
    <legend><span className="mono">{String(index+1).padStart(2, "0")}</span> {name}</legend>
    {timing && <div className="mix-timing"><TimingResult item={timing} /></div>}
    <label className="mix-own">{t("mix.trackSource")} <select value={item.source ?? ""}
        onChange={(e) => setSource((e.target.value || undefined) as Channel["source"])}>
      <option value="">{t("mix.follow")}</option>
      <option value="original">{t("mix.original")}</option>
      <option value="processed" disabled={!repaired}>{t("mix.processed")}</option>
    </select></label>
    <div className="mix-fields">
      <ControlInput label={t("mix.offset")} value={Number((item.offset_s*1000).toFixed(4))}
        min={-300000} max={300000} change={(n) => patch({ offset_s: n/1000 })} />
      <ControlInput label={t("mix.drift")} value={item.drift_ppm} min={-2000} max={2000} change={(n) => patch({ drift_ppm: n })} />
      <ControlInput label={t("mix.gain")} value={item.gain_db} min={-60} max={12} change={(n) => patch({ gain_db: n })} />
      <ControlInput label={t("mix.bleed")} value={item.bleed_db} min={0} max={18} change={(n) => patch({ bleed_db: n })} />
    </div>
    <div className="review-buttons">
      {(["mute", "solo", "invert"] as const).map((key) =>
        <button key={key} type="button" aria-pressed={item[key]} onClick={() => patch({ [key]: !item[key] })}>{t("mix."+key)}</button>)}
    </div>
    {leakage > 0 && <div className="review-buttons">
      <span className="muted">{t("mix.heardLeak", { s: leakage.toFixed(2) })}</span>
      {!item.bleed_db && <button type="button" onClick={() => patch({ bleed_db: 9 })}>{t("mix.tryBleed")}</button>}
    </div>}
  </fieldset>;
}

const db = (v: number | null | undefined) => v == null ? "—" : v.toFixed(1);

/** Readings of the exported mix, plus optional copies at a chosen loudness. The mix itself never changes. */
function MixLoudness({ id, job, refresh }: { id: string; job: Render; refresh(): Promise<void> }) {
  const { t } = useT();
  const toast = useToast();
  const [busy, setBusy] = useState("");
  const [target, setTarget] = useState("-16");
  const [limit, setLimit] = useState("-1");
  const run = async (mode: "meter" | "level") => {
    setBusy(mode);
    try {
      if (mode === "meter") await mixApi.loudness(id, job.id);
      else await mixApi.level(id, job.id, Number(target), Number(limit));
      await refresh();
    } catch (e) { toast.error(e); } finally { setBusy(""); }
  };
  const m = job.loudness;
  if (!m) return <div className="review-buttons">
    <button type="button" disabled={!!busy} onClick={() => run("meter")}>
      {t(busy ? "delivery.measuring" : "mix.measure")}
    </button>
  </div>;
  const valid = target !== "" && limit !== "" && +target >= -36 && +target <= -9 && +limit >= -6 && +limit <= -0.1;
  const over = (m.true_peak_dbtp ?? -99) > -1;
  return <div className="mix-loudness">
    <p className={over ? "warn" : "muted"} role={over ? "alert" : undefined}>
      {t("mix.levels", { lufs: db(m.lufs), tp: db(m.true_peak_dbtp), peak: db(m.peak_dbfs) })}
      {over && " " + t("mix.overPeak")}
    </p>
    {m.lufs == null ? <p className="muted">{t("error.no_loudness")}</p> : <>
      <div className="trial-range">
        <label>{t("delivery.target")}<input type="number" min={-36} max={-9} step={0.1} value={target}
          disabled={!!busy} onChange={(e) => setTarget(e.target.value)} /></label>
        <label>{t("delivery.ceiling")}<input type="number" min={-6} max={-0.1} step={0.1} value={limit}
          disabled={!!busy} onChange={(e) => setLimit(e.target.value)} /></label>
        <button type="button" disabled={!!busy || !valid} onClick={() => run("level")}>
          {t(busy === "level" ? "export.working" : "mix.level")}
        </button>
      </div>
      {!valid && <p role="alert">{t("delivery.bounds")}</p>}
      <p className="muted">{t("mix.levelHint")}</p>
    </>}
    {job.copies?.map((c) => <div key={c.name} className="delivery-link">
      <a href={c.url} download>{c.name}</a> · {t("delivery.gain", { db: c.gain_db.toFixed(2) })} ·{" "}
      {t("mix.levels", { lufs: db(c.measurement.lufs), tp: db(c.measurement.true_peak_dbtp), peak: db(c.measurement.peak_dbfs) })}
      {c.limited && <p className="warn">{t(c.limited_by === "sample_peak" ? "mix.limitedSample" : "mix.limitedTrue",
        { target: c.target, lufs: db(c.measurement.lufs), ceiling: c.ceiling })}</p>}
    </div>)}
  </div>;
}

/** Sizes before a long export. Fails quietly: the server still checks the space when exporting. */
function ExportChoice({ id, controls, muted, stems, setStems, onShort }: {
  id: string; controls: Controls; muted: boolean; stems: boolean; setStems(v: boolean): void; onShort(v: boolean): void;
}) {
  const { t } = useT();
  const [size, setSize] = useState<Estimate | null>(null);
  // Only timing changes the length of the common timeline.
  const key = JSON.stringify([controls.source, controls.tracks.map((c) => [c.id, c.offset_s, c.drift_ppm])]);
  const latest = useRef(controls);
  latest.current = controls;
  useEffect(() => {
    if (muted) return;
    let live = true;
    const h = setTimeout(() => {
      mixApi.estimate(id, latest.current).then((v) => { if (live) setSize(v); }, () => { if (live) setSize(null); });
    }, 400);
    return () => { live = false; clearTimeout(h); };
  }, [id, key, muted]);
  const short = !!size && size.free_bytes < (stems ? size.full : size.mix_only).need_bytes;
  useEffect(() => { onShort(short); }, [short, onShort]);
  const row = (full: boolean) => {
    const v = size && (full ? size.full : size.mix_only);
    return <label>
      <input type="radio" name={"mix-files-" + id} checked={stems === full} onChange={() => setStems(full)} />{" "}
      {t(full ? "mix.withStems" : "mix.mixOnly")}
      {v && <span className="muted"> · {t("mix.sizes", { file: fmtBytes(v.download_bytes), need: fmtBytes(v.need_bytes) })}</span>}
    </label>;
  };
  return <fieldset className="mix-choice">
    <legend>{t("mix.files")}</legend>
    {row(true)}{row(false)}
    {size && <p className={short ? "warn" : "muted"} role={short ? "alert" : undefined}>
      {t(short ? "mix.noSpace" : "mix.free", { free: fmtBytes(size.free_bytes) })}
    </p>}
  </fieldset>;
}

function ExportedMix({ id, job, previous, controls, busy, act, restore, refresh }: {
  id: string; job: Render; previous: boolean; controls: Controls; busy: boolean;
  act(a: "cancel" | "remove"): void; restore(): void; refresh(): Promise<void>;
}) {
  const { t } = useT();
  const [confirm, setConfirm] = useState(false);
  if (job.state === "processing") return <div className="mix-status" role="status">
    {t("mix.exporting", { pct: Math.floor(job.pct) })}
    <progress value={job.pct} max={100} />
    <button type="button" disabled={busy} onClick={() => act("cancel")}>{t("mix.cancel")}</button>
  </div>;
  const changed = JSON.stringify(controls) !== JSON.stringify(job.settings);
  return <div className="mix-status">
    <strong>{t(previous ? "mix.previous" : "mix.current")}</strong>
    {job.stale ? <p role="alert" className="warn">{t("error.mix_stale")}</p> :
      job.state === "cancelled" ? <p>{t("mix.cancelled")}</p> :
      job.state === "failed" ? <p role="alert">{job.error?.message ?? t("mix.errors")}</p> : <>
        <p className="muted">{t("mix.ready", { duration: fmtTime(job.frames! / job.rate!), gain: job.gain_db!.toFixed(2) })}</p>
        {changed && <div className="review-buttons">
          <span className="warn">{t("mix.changed")}</span>
          <button type="button" onClick={restore}>{t("mix.restore")}</button>
        </div>}
        <div className="mix-files">
          {job.files.map((f) => <a key={f.name} href={f.url} download>{f.name === "mix.zip" ? t("mix.download") : f.name}</a>)}
          {job.markers?.url && <a href={job.markers.url} download>{t("mix.markers", { count: job.markers.count })}</a>}
        </div>
        {job.markers && <p className="muted">{t(job.markers.count ? "mix.markerHint" : "mix.noMarkers")}</p>}
        <MixLoudness id={id} job={job} refresh={refresh} />
      </>}
    <div className="review-buttons">
      <button type="button" disabled={busy} onClick={() => confirm ? act("remove") : setConfirm(true)}>
        {t(confirm ? "mix.confirm" : "mix.remove")}
      </button>
      {confirm && <button type="button" onClick={() => setConfirm(false)}>{t("common.cancel")}</button>}
    </div>
  </div>;
}

function Mixer({ g }: { g: GroupDetail }) {
  const { t } = useT();
  const toast = useToast();
  const [state, setState] = useState<PanelState | null>(null);
  const [controls, setControls] = useState(() => controlsFor(g));
  const [busy, setBusy] = useState("");
  const [fault, setFault] = useState(false);
  const [attempt, setAttempt] = useState(0);
  const [meter, setMeter] = useState<MixInfo | null>(null);
  const [stems, setStems] = useState(true);
  const [short, setShort] = useState(false);
  const allDone = g.tracks.every((p) => p.state === "done");
  const id = g.id;
  const initialized = useRef(false);
  const working = state?.render?.state === "processing";
  useEffect(() => {
    let live = true;
    setFault(false);
    mixApi.load(id).then((value) => {
      if (!live) return;
      const saved = value.settings;
      if (saved && !initialized.current) {
        setControls(usable(saved, g));
      }
      initialized.current = true;
      setState(value);
    }, (e) => { if (live) { setFault(true); toast.error(e); } });
    return () => { live = false; };
    // `g` changes identity on every poll; its repair states are covered by the panel key.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [id, toast, allDone, attempt]);
  useEffect(() => {
    if (!working || busy || fault) return;
    let live = true;
    const h = setTimeout(() => {
      mixApi.load(id).then((value) => { if (live) setState(value); },
        (e) => { if (live) { setFault(true); toast.error(e); } });
    }, 750);
    return () => { live = false; clearTimeout(h); };
  }, [state, working, id, busy, fault, toast]);

  const action = async (mode: string, job?: string) => {
    setBusy(mode);
    try {
      switch (mode) {
        case "sync": {
          const analysis = await mixApi.analyze(id);
          setState((s) => s && { ...s, analysis });
          break;
        }
        case "save":
          await mixApi.save(id, controls);
          toast.info(t("mix.saved"));
          break;
        default:
          if (mode === "cancel") await mixApi.cancel(id, job!);
          if (mode === "remove") await mixApi.remove(id, job!);
          if (mode === "export") await mixApi.render(id, controls, stems);
          setState(await mixApi.load(id));
      }
    } catch (e) { toast.error(e); } finally { setBusy(""); }
  };

  if (fault) return <button type="button" onClick={() => setAttempt((v) => v+1)}>{t("mix.retry")}</button>;
  if (!state) return <p className="muted">{t("common.loading")}</p>;
  const analysis = state.analysis;
  const muted = controls.tracks.every((p) => p.mute);
  const bounds = mixBounds(g, controls.tracks);
  return <div className="mix-body">
    <div className="mix-line">
      <strong>{t("mix.timing")}</strong>
      <label>{t("mix.source")} <select value={controls.source}
          onChange={(e) => setControls({ ...controls, source: e.target.value as Controls["source"] })}>
        <option value="original">{t("mix.original")}</option>
        <option value="processed" disabled={!controls.tracks.every((c, i) => c.source === "original" || g.tracks[i].state === "done")}>
          {t("mix.processed")}</option>
      </select></label>
    </div>
    <p className="muted">{t("mix.guide")}</p>
    <div className="review-buttons">
      <button type="button" disabled={!!busy} onClick={() => action("sync")}>{t(busy === "sync" ? "mix.analyzing" : "mix.analyze")}</button>
      {analysis && <button type="button" disabled={!!busy || !analysis.tracks.some((r) => r.status === "matched")}
        onClick={() => setControls(applyAnalysis(controls, analysis))}>{t("mix.apply")}</button>}
      <button type="button" onClick={() => setControls(controlsFor(g))}>{t("mix.reset")}</button>
    </div>
    <h4>{t("mix.mixers")}</h4>
    <p className="muted">{t("mix.timingHint")} {t("mix.bleedHint")}</p>
    <div className="mix-mics">
      {controls.tracks.map((item, i) => <Mic key={item.id} index={i} item={item} name={g.tracks[i].name}
        timing={analysis?.tracks[i]} leakage={meter?.leak_seconds[i] ?? 0} repaired={g.tracks[i].state === "done"}
        setSource={(own) => setControls((s) => ({ ...s, tracks: s.tracks.map((c, j) => {
          if (i !== j) return c;
          const { source: _, ...rest } = c;
          return own ? { ...rest, source: own } : rest;
        }) }))}
        patch={(values) => setControls((s) => ({ ...s, tracks: s.tracks.map((c, j) => i === j ? { ...c, ...values } : c) }))} />)}
    </div>
    {muted && <div role="alert" className="warn">{t("error.mix_muted")}</div>}
    <MixPreview id={id} controls={controls} bounds={bounds} onMeter={setMeter} muted={muted} />
    <ExportChoice id={id} controls={controls} muted={muted} stems={stems} setStems={setStems} onShort={setShort} />
    <div className="mix-line">
      <button type="button" disabled={muted || !!busy} onClick={() => action("save")}>{t("mix.save")}</button>
      <button type="button" className="primary" disabled={muted || !!busy || working || short}
              onClick={() => action("export")}>{t(stems ? "mix.deliver" : "mix.deliverMix")}</button>
    </div>
    <p className="muted">{t(stems ? "mix.deliverHint" : "mix.deliverMixHint")}</p>
    {[state.render, state.previous].map((job, i) => job && <ExportedMix key={job.id} id={id} job={job} previous={i === 1}
      controls={controls} busy={!!busy} act={(mode) => action(mode, job.id)} restore={() => setControls(job.settings)}
      refresh={async () => setState(await mixApi.load(id))} />)}
  </div>;
}

export function MixPanel({ group }: { group: GroupDetail }) {
  const { t } = useT();
  const [open, setOpen] = useState(false);
  if (group.kind === "batch" || group.tracks.length < 2 || !group.tracks.every((p) => p.samples && p.sr)) return null;
  const key = group.tracks.map((p) => p.id+"-"+(p.result?.rev ?? p.state)).join("/");
  return <details className="creator-panel mix-panel" onToggle={(e) => setOpen(e.currentTarget.open)}>
    <summary>{t("mix.title")} <span className="muted">{t("mix.subtitle")}</span></summary>
    {open && <Mixer key={key} g={group} />}
  </details>;
}
