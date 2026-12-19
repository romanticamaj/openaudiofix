import { useCallback, useEffect, useRef, useState } from "react";
import { api, ApiError, notifyProjectsChanged, type GroupDetail, type Project, type ScanEntry } from "../api";
import { ErrorBox } from "../components/ErrorBox";
import { StreamPicker } from "../components/StreamPicker";
import { MixPanel } from "../components/group/MixPanel";
import { GroupExportDialog } from "../components/group/GroupExportDialog";
import { Presets } from "../components/project/Presets";
import { ModuleCards } from "../components/project/ModuleCards";
import { RenameInline } from "../components/project/RenameInline";
import { useModuleChoice } from "../components/project/useModuleChoice";
import { DropOverlay } from "../components/projects/DropOverlay";
import { Topbar } from "../components/shell/Topbar";
import { Badge } from "../components/ui/Badge";
import { Menu } from "../components/ui/Menu";
import { Popover } from "../components/ui/Popover";
import { useToast } from "../components/ui/Toast";
import { fmtTime } from "../format";
import { useT, type T } from "../i18n";
import { uploadAll } from "../multiUpload";
import { fmtDuration, overall, projectHealth } from "../progress";
import { go, href } from "../router";
import { chainKey, groupState, projectFixCount } from "../status";

const BUSY = new Set(["scanning", "processing"]);
const is404 = (e: unknown) => e instanceof ApiError && e.status === 404;

/**
 * The tracks as one project for the module column: a module counts as found when any track found it (its count is
 * the sum; for the noise floor, the noisiest track). The chain shown read-only is the first track's.
 */
export function mergedProject(tracks: Project[]): Project {
  const scan: Record<string, ScanEntry> = {};
  for (const p of tracks) {
    for (const [k, s] of Object.entries(p.scan ?? {})) {
      const cur = scan[k];
      if (!cur) { scan[k] = { ...s, summary: { ...s.summary } }; continue; }
      const floor = (x: ScanEntry) => Number(x.summary.noise_floor_dbfs ?? -Infinity);
      const skipped = (x: ScanEntry) => !!(x.summary.min_duration_s || x.summary.min_rate_hz);
      const useNext = (skipped(cur) && !skipped(s)) || (s.detected && !cur.detected && k !== "denoise")
        || floor(s) > floor(cur);
      scan[k] = {
        ...cur, detected: cur.detected || s.detected, count: cur.count + s.count,
        summary: useNext ? { ...s.summary } : cur.summary,
      };
    }
  }
  return { ...tracks[0], state: groupState(tracks), scan: Object.keys(scan).length ? scan : null };
}

/** The chain most tracks ran; tracks with another one are marked. */
function usualChain(tracks: Project[]): string | null {
  const counts = new Map<string, number>();
  for (const p of tracks) if (p.modules?.length) counts.set(chainKey(p), (counts.get(chainKey(p)) ?? 0) + 1);
  let best: string | null = null;
  for (const [k, n] of counts) if (best === null || n > (counts.get(best) ?? 0)) best = k;
  return best;
}

function findings(t: T, p: Project): string {
  if (p.state === "done") return t("group.fixed", { n: projectFixCount(p) });
  const found = Object.values(p.scan ?? {}).filter((s) => s.detected && s.module !== "denoise" && s.module !== "speech");
  if (!p.scan) return "";
  if (!found.length) return t("group.nothingFound");
  return found.map((s) => t("group.foundOne", { module: t(`module.${s.module}`), n: s.count })).join(" · ");
}

export function GroupPage({ id }: { id: string }) {
  return <GroupPageInner key={id} id={id} />;
}

function GroupPageInner({ id }: { id: string }) {
  const { t } = useT();
  const [g, setG] = useState<GroupDetail | null>(null);
  const [err, setErr] = useState<ApiError | null>(null);
  const [notFound, setNotFound] = useState(false);
  const inflight = useRef(false);

  const load = useCallback(async () => {
    if (inflight.current) return;
    inflight.current = true;
    try { setG(await api.group(id)); setErr(null); } catch (e) {
      if (is404(e)) setNotFound(true); else setErr(e as ApiError);
    } finally { inflight.current = false; }
  }, [id]);
  useEffect(() => { load(); }, [load]);
  const polling = !!g && g.tracks.some((p) => BUSY.has(p.state)) && !notFound;
  useEffect(() => {
    if (!polling) return;
    const h = setInterval(load, 1000);
    return () => clearInterval(h);
  }, [polling, load]);

  const back = <a href={href({ name: "home" })}>{t("nav.projects")}</a>;
  if (notFound) {
    return (
      <>
        <Topbar crumbs={[back]} />
        <div className="notfound card">
          <p>{t("group.notFound")}</p>
          <a href={href({ name: "home" })}>← {t("common.back")}</a>
        </div>
      </>
    );
  }
  if (!g) {
    return (
      <>
        <Topbar crumbs={[back]} />
        {err ? <ErrorBox error={err} /> : <p className="muted">{t("common.loading")}</p>}
      </>
    );
  }
  if (!g.tracks.length) {
    return (
      <>
        <Topbar crumbs={[back, g.name]} />
        <div className="notfound card"><p>{t("group.noTracks")}</p></div>
      </>
    );
  }
  return <GroupView g={g} setG={setG} err={err} load={load} back={back} />;
}

function GroupView({ g, setG, err, load, back }: {
  g: GroupDetail; setG: (g: GroupDetail) => void; err: ApiError | null; load: () => Promise<void>; back: JSX.Element;
}) {
  const { t } = useT();
  const toast = useToast();
  const state = groupState(g.tracks);
  const batch = g.kind === "batch";
  const doneCount = g.tracks.filter((p) => p.state === "done").length;
  const pending = batch && g.tracks.some((p) => p.state === "ready") && (state !== "ready" || doneCount > 0);
  const [rechoose, setRechoose] = useState(false);
  const choosing = state === "ready" || rechoose || pending;
  const merged = mergedProject(g.tracks);
  const choice = useModuleChoice(merged, choosing);
  const [busy, setBusy] = useState(false);
  const [confirmRun, setConfirmRun] = useState(false);
  const [menuConfirm, setMenuConfirm] = useState(false);
  const [exportOpen, setExportOpen] = useState(false);
  const [adding, setAdding] = useState<string | null>(null);
  const startRef = useRef<HTMLButtonElement>(null);
  const exportRef = useRef<HTMLButtonElement>(null);
  const fileInput = useRef<HTMLInputElement>(null);

  async function act(fn: () => Promise<GroupDetail | unknown>, after?: () => void) {
    setBusy(true);
    try {
      const r = await fn();
      if (r && typeof r === "object" && "tracks" in r) setG(r as GroupDetail);
      notifyProjectsChanged();
      after?.();
      await load();
    } catch (e) {
      toast.error(e);
    } finally {
      setBusy(false);
    }
  }
  const run = () => act(() => pending && !rechoose ? api.runPending(g.id, choice.chosen, choice.params) : api.runGroup(g.id, choice.chosen, choice.params), () => { setConfirmRun(false); setRechoose(false); });
  const cancel = () => act(() => api.cancelGroup(g.id));
  const retry = () => act(() => api.retryGroup(g.id));
  const chooseStream = (pid: string, index: number) => act(() => api.chooseStream(pid, index));
  async function rename(name: string) {
    try { setG(await api.renameGroup(g.id, name)); notifyProjectsChanged(); } catch (e) { toast.error(e); throw e; }
  }
  async function remove() {
    try { await api.removeGroup(g.id); notifyProjectsChanged(); go({ name: "home" }); } catch (e) { toast.error(e); }
  }
  async function addTracks(files: File[]) {
    if (!files.length || adding) return;
    try {
      const r = await uploadAll(files, g.name, (s) => setAdding(t("group.uploadingTrack", { name: s.name, n: s.index + 1, total: s.total })),
                                { group: g.id });
      for (const f of r.failed) toast.error(f.error);
      notifyProjectsChanged();
      await load();
    } finally { setAdding(null); }
  }

  // Starting a shared chain retains each track's earlier version.
  const replaces = doneCount > 0 && (!pending || rechoose);
  const usual = usualChain(g.tracks);
  let actions: JSX.Element | null = null;
  if (choosing) {
    actions = (
      <>
        {rechoose ? <button type="button" onClick={() => { setRechoose(false); setConfirmRun(false); }}>{t("common.cancel")}</button> : null}
        <span className="pop-anchor">
          <button ref={startRef} type="button" className="primary" disabled={busy || choice.chosen.length === 0}
                  onClick={() => (replaces ? setConfirmRun(true) : run())}>
            {t(pending && !rechoose ? "batch.pending" : batch ? "batch.start" : "group.startAll")}
          </button>
          <Popover open={confirmRun} onClose={() => setConfirmRun(false)} anchorRef={startRef}>
            <p className="pop-text">{t(batch ? "batch.again" : "group.reprocessConfirm")}</p>
            <div className="dialog-actions">
              <button type="button" onClick={() => setConfirmRun(false)}>{t("common.cancel")}</button>
              <button type="button" className="primary" disabled={busy} onClick={run}>{t("project.confirmStart")}</button>
            </div>
          </Popover>
        </span>
      </>
    );
  } else if (state === "processing" || state === "scanning") {
    actions = <button type="button" disabled={busy} onClick={cancel}>{t("group.cancelAll")}</button>;
  } else if (state === "failed" || state === "cancelled") {
    actions = (
      <>
        <button type="button" onClick={() => setRechoose(true)}>{t("project.reprocess")}</button>
        <button type="button" className="primary" disabled={busy} onClick={retry}>{t(batch ? "batch.retry" : "group.retry")}</button>
      </>
    );
  } else if (state === "done") {
    actions = (
      <>
        <button type="button" onClick={() => setRechoose(true)}>{t("project.reprocess")}</button>
        <span className="pop-anchor">
          <button ref={exportRef} type="button" className="primary" aria-expanded={exportOpen} onClick={() => setExportOpen((o) => !o)}>
            {t(batch ? "batch.export" : "group.exportAll")}
          </button>
          <GroupExportDialog group={g} open={exportOpen} onClose={() => setExportOpen(false)} anchorRef={exportRef} />
        </span>
      </>
    );
  }
  const menu = (
    <Menu
      label={t("projects.actions")}
      onOpenChange={(open) => { if (!open) setMenuConfirm(false); }}
      items={[
        { label: t(batch ? "batch.add" : "group.addTracks"), onSelect: () => fileInput.current?.click(), disabled: !!adding },
        {
          label: menuConfirm ? t(batch ? "batch.deleteConfirm" : "group.deleteConfirm", { n: g.tracks.length }) : t(batch ? "batch.delete" : "group.delete"),
          danger: true,
          keepOpen: !menuConfirm,
          onSelect: () => { if (menuConfirm) void remove(); else setMenuConfirm(true); },
        },
      ]}
    />
  );

  const spread = g.checks.length_spread_s;
  const totalDur = batch ? g.tracks.reduce((n, p) => n + (p.duration_s ?? 0), 0) : Math.max(...g.tracks.map((p) => p.duration_s ?? 0));
  return (
    <>
      <Topbar
        crumbs={[back, <RenameInline key="name" name={g.name} onSave={rename} />]}
        badge={<Badge state={state} />}
        actions={<>{actions}{menu}</>}
      />
      <input ref={fileInput} type="file" hidden multiple data-testid="group-file-input"
             accept="audio/*,video/*,.wav,.flac,.mp3,.m4a,.mp4,.mkv,.mov"
             onChange={(e) => { void addTracks(Array.from(e.target.files ?? [])); e.target.value = ""; }} />
      <DropOverlay onFiles={(f) => void addTracks(f)} label={t(batch ? "batch.add" : "group.dropToAdd")} />
      <div className="project-grid group-grid">
        <aside className="inspector">
          <section className="insp-sec">
            <h6>{t(batch ? "batch.title" : "group.title")}</h6>
            <dl className="kv">
              <div><dt>{t(batch ? "batch.count" : "group.trackCount")}</dt><dd>{g.tracks.length}</dd></div>
              <div><dt>{t("inspector.duration")}</dt><dd>{totalDur ? fmtTime(totalDur) : "–"}</dd></div>
              <div><dt>{t("inspector.sampleRate")}</dt>
                <dd>{g.checks.sample_rates.length ? g.checks.sample_rates.map((r) => `${+(r / 1000).toFixed(1)} kHz`).join(" / ") : "–"}</dd></div>
            </dl>
          </section>
          <section className="insp-sec">
            <h6>{t("inspector.modules")} <span>{t(batch ? "batch.settings" : "group.sameForAll")}</span></h6>
            {choosing && <Presets choice={choice} />}
            <ModuleCards project={merged} choice={choice} editable={choosing} group={g} />
          </section>
        </aside>
        <div className="project-centre">
          <ErrorBox error={err} />
          {batch && <div className="batch-summary">
            <strong>{t("batch.progress", { n: doneCount, total: g.tracks.length })}</strong>
            <a href={`/api/groups/${g.id}/summary.json`} download>{t("batch.report")}</a>
            {state !== "done" && doneCount > 0 && <>
              <button ref={exportRef} type="button" onClick={() => setExportOpen(true)}>{t("batch.export")}</button>
              <GroupExportDialog group={g} open={exportOpen} onClose={() => setExportOpen(false)} anchorRef={exportRef} />
            </>}
            {pending && g.tracks.some((p) => p.state === "failed" || p.state === "cancelled") &&
              <button type="button" disabled={busy} onClick={retry}>{t("batch.retry")}</button>}
          </div>}
          {!batch && spread > 0.05 ? <p className="group-note" role="note">{t("group.lengthsDiffer", { s: spread.toFixed(1) })}</p> : null}
          {!batch && g.checks.sample_rates.length > 1 ? <p className="group-note" role="note">{t("group.ratesDiffer")}</p> : null}
          <MixPanel group={g} />
          <ol className="track-list" aria-label={t(batch ? "batch.count" : "group.tracksLabel")}>
            {g.tracks.map((p) => (
              <TrackCard key={p.id} p={p} differs={!!usual && !!p.modules?.length && chainKey(p) !== usual}
                         busy={busy} onChooseStream={(i) => chooseStream(p.id, i)} />
            ))}
          </ol>
          {adding ? <p className="muted">{adding}</p> : (
            <button type="button" className="track-add" onClick={() => fileInput.current?.click()}>
              + {t(batch ? "batch.add" : "group.addTracks")}<span className="muted"> · {t(batch ? "batch.hint" : "group.addHint")}</span>
            </button>
          )}
        </div>
      </div>
    </>
  );
}

function TrackCard({ p, differs, busy, onChooseStream }: {
  p: Project; differs: boolean; busy: boolean; onChooseStream: (index: number) => void;
}) {
  const { t } = useT();
  const isBusy = BUSY.has(p.state);
  const o = isBusy ? overall(p) : null;
  const health = isBusy ? projectHealth(p) : "ok";
  const sub = [p.codec, p.sr ? `${+(p.sr / 1000).toFixed(1)} kHz` : null, p.channels ? `${p.channels} ch` : null,
               p.duration_s != null ? fmtTime(p.duration_s) : null].filter(Boolean).join(" · ");
  return (
    <li className="track-card card">
      <div className="track-head">
        <span className="track-num mono" aria-hidden="true">{(p.track ?? 0) + 1}</span>
        <div className="track-title">
          <a href={href({ name: "project", id: p.id })} className="track-name" title={p.name}>{p.name}</a>
          <span className="psub">{sub}</span>
        </div>
        {differs ? <span className="tag warn" title={t("group.differsHint")}>{t("group.differs")}</span> : null}
        <Badge state={p.state} />
        {p.state === "done" ? <a className="btn" href={href({ name: "project", id: p.id })}>{t("group.open")}</a> : null}
      </div>
      {o ? (
        <div className="track-progress">
          <div className="bar thin" role="progressbar" aria-label={p.name} aria-valuenow={Math.floor(o.pct)}>
            <i style={{ width: `${Math.max(2, o.pct)}%` }} />
          </div>
          <span className="muted mono">{Math.floor(o.pct)}%{o.remaining != null ? ` · ${fmtDuration(o.remaining)}` : ""}</span>
        </div>
      ) : null}
      {isBusy && health !== "ok" ? (
        <p className={`track-health ${health}`} role={health === "stalled" ? "alert" : "note"}>
          {health === "stalled" ? t("progress.stalledTitle") : t("progress.slowShort")}
        </p>
      ) : null}
      {p.state === "needs_stream" ? <StreamPicker project={p} onChoose={onChooseStream} busy={busy} /> : null}
      {p.state !== "done" && !!p.versions?.length &&
        <a href={href({ name: "project", id: p.id })}>{t("versions.previous")}</a>}
      {p.state === "failed" && p.error ? <p className="track-error">{p.error.message}</p> : null}
      {findings(t, p) ? <p className="track-find muted">{findings(t, p)}</p> : null}
    </li>
  );
}
