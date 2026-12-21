import { useCallback, useContext, useEffect, useRef, useState } from "react";
import { api, ApiError, notifyProjectsChanged, type FixRow, type GroupDetail, type Project } from "../api";
import { ErrorBox } from "../components/ErrorBox";
import { ProgressView } from "../components/ProgressView";
import { StreamPicker } from "../components/StreamPicker";
import { TrackSwitcher, useSharedPlayhead } from "../components/group/TrackSwitcher";
import { ExportDialog } from "../components/project/ExportDialog";
import { PendingBar, Review, VersionHistory } from "../components/project/Review";
import { usePending } from "../components/project/usePending";
import { FixList } from "../components/project/FixList";
import { peaksOver } from "../components/project/OutputChoice";
import { Inspector } from "../components/project/Inspector";
import { RenameInline } from "../components/project/RenameInline";
import { ExamplePositions } from "../components/projects/Example";
import { DoneSummary } from "../components/project/DoneSummary";
import { DetectionSummary, FailedCard, ScanCard } from "../components/project/StatePanels";
import { useModuleChoice } from "../components/project/useModuleChoice";
import { useResultsTransport } from "../components/project/useResultsTransport";
import { DeliveryPanel } from "../components/project/DeliveryPanel";
import { TrialPanel } from "../components/project/TrialPanel";
import { Workspace } from "../components/project/Workspace";
import { ShellContext } from "../components/shell/ShellContext";
import { Topbar } from "../components/shell/Topbar";
import { Badge } from "../components/ui/Badge";
import { Menu } from "../components/ui/Menu";
import { Popover } from "../components/ui/Popover";
import { useToast } from "../components/ui/Toast";
import { fmtBytes } from "../format";
import { useT } from "../i18n";
import { go, href } from "../router";
import type { View } from "../timelineMath";

const POLL = new Set(["scanning", "processing"]);
const is404 = (e: unknown) => e instanceof ApiError && e.status === 404;

// Keyed by id so moving to another project (sidebar) starts from a clean slate.
export function ProjectPage({ id }: { id: string }) {
  return <ProjectPageInner key={id} id={id} />;
}

function ProjectPageInner({ id }: { id: string }) {
  const { t } = useT();
  const [p, setP] = useState<Project | null>(null);
  const [err, setErr] = useState<ApiError | null>(null);
  const [notFound, setNotFound] = useState(false);
  const [rechoose, setRechoose] = useState(false);
  const [floatPick, setFloat] = useState<boolean | null>(null); // the person's choice, when there is one
  const inflight = useRef(false);

  const load = useCallback(async () => {
    if (inflight.current) return; // never overlap polls
    inflight.current = true;
    try { setP(await api.project(id)); setErr(null); } catch (e) {
      if (is404(e)) setNotFound(true); else setErr(e as ApiError);
    } finally { inflight.current = false; }
  }, [id]);
  useEffect(() => { load(); }, [load]);
  const polling = !!p && POLL.has(p.state) && !notFound;
  useEffect(() => {
    if (!polling) return;
    const h = setInterval(load, 1000); // keeps going after a failed poll; the next success clears the error
    return () => clearInterval(h);
  }, [polling, load]);

  const back = <a href={href({ name: "home" })}>{t("nav.projects")}</a>;
  if (notFound) {
    return (
      <>
        <Topbar crumbs={[back]} />
        <div className="notfound card">
          <p>{t("project.notFound")}</p>
          <a href={href({ name: "home" })}>← {t("common.back")}</a>
        </div>
      </>
    );
  }
  if (!p) {
    return (
      <>
        <Topbar crumbs={[back]} />
        {err ? <ErrorBox error={err} /> : <p className="muted">{t("common.loading")}</p>}
      </>
    );
  }
  // Float is only ever needed for peaks over full scale; there it keeps the level and waveform, so it is the default.
  const float = peaksOver(p) ? floatPick ?? true : false;
  return (
    <ProjectView p={p} setP={setP} err={err} load={load} rechoose={rechoose} setRechoose={setRechoose}
               float={float} setFloat={setFloat} back={back} />
  );
}

function useMedia(query: string) {
  const [narrow, setNarrow] = useState(false);
  useEffect(() => {
    const media = window.matchMedia?.(query);
    if (!media) return;
    const resize = () => setNarrow(media.matches);
    resize();
    media.addEventListener("change", resize);
    return () => media.removeEventListener("change", resize);
  }, [query]);
  return narrow;
}

function ProjectView({ p, setP, err, load, rechoose, setRechoose, float, setFloat, back }: {
  p: Project; setP: (p: Project) => void; err: ApiError | null; load: () => Promise<void>;
  rechoose: boolean; setRechoose: (v: boolean) => void; float: boolean; setFloat: (v: boolean) => void;
  back: JSX.Element;
}) {
  const { t } = useT();
  const toast = useToast();
  const narrow = useMedia("(max-width: 759.98px)");
  const stacked = useMedia("(max-width: 939.98px)");
  const { openNav } = useContext(ShellContext);
  const choosing = p.state === "ready" || rechoose;
  const choice = useModuleChoice(p, choosing);
  const [busy, setBusy] = useState(false);
  const [confirmRun, setConfirmRun] = useState(false);
  const [details, setDetails] = useState(false);
  const [renaming, setRenaming] = useState(false);
  const [menuConfirm, setMenuConfirm] = useState<"clean" | "delete" | null>(null);
  const startRef = useRef<HTMLButtonElement>(null);
  const exportRef = useRef<HTMLButtonElement>(null);
  const [exportOpen, setExportOpen] = useState(false);
  const [group, setGroup] = useState<GroupDetail | null>(null);
  const gid = p.group_id ?? null;
  useEffect(() => {
    if (!gid) return;
    let live = true;
    api.group(gid).then((g) => { if (live) setGroup(g); }, () => { if (live) setGroup(null); });
    return () => { live = false; };
  }, [gid, p.state]);

  /** Run one action: errors go to a toast; success refreshes the sidebar and this page. */
  async function act(fn: () => Promise<Project | unknown>, after?: () => void) {
    setBusy(true);
    try {
      const r = await fn();
      if (r && typeof r === "object" && "state" in r) setP(r as Project);
      notifyProjectsChanged();
      after?.();
      await load();
    } catch (e) {
      toast.error(e);
    } finally {
      setBusy(false);
    }
  }
  const run = () => act(() => api.run(p.id, choice.chosen, choice.params), () => { setConfirmRun(false); setRechoose(false); });
  const cancel = () => act(() => api.cancel(p.id));
  const retry = () => act(() => api.retry(p.id));
  const clean = () => act(() => api.clean(p.id));
  const chooseStream = (index: number) => act(() => api.chooseStream(p.id, index));
  async function remove() {
    try { await api.remove(p.id); notifyProjectsChanged(); go({ name: "home" }); } catch (e) { toast.error(e); }
  }
  async function rename(name: string) {
    try {
      setP(await api.rename(p.id, name));
      notifyProjectsChanged();
      await load();
    } catch (e) {
      toast.error(e);
      throw e; // RenameInline puts the old name back
    }
  }

  let actions: JSX.Element | null = null;
  if (choosing) {
    actions = (
      <>
        {rechoose ? <button type="button" onClick={() => { setRechoose(false); setConfirmRun(false); }}>{t("common.cancel")}</button> : null}
        <span className="pop-anchor">
          <button ref={startRef} type="button" className="primary" disabled={busy || choice.chosen.length === 0}
                  onClick={() => (rechoose ? setConfirmRun(true) : run())}>
            {t("choose.start")}
          </button>
          <Popover open={confirmRun} onClose={() => setConfirmRun(false)} anchorRef={startRef}>
            <p className="pop-text">{t("project.reprocessConfirm")}</p>
            <div className="dialog-actions">
              <button type="button" onClick={() => setConfirmRun(false)}>{t("common.cancel")}</button>
              <button type="button" className="primary" disabled={busy} onClick={run}>{t("project.confirmStart")}</button>
            </div>
          </Popover>
        </span>
      </>
    );
  } else if (POLL.has(p.state)) {
    actions = <button type="button" disabled={busy} onClick={cancel}>{t("common.cancel")}</button>;
  } else if (p.state === "done") {
    const cleaned = !!p.result?.cleaned;
    actions = (
      <>
        <button type="button" className="inspector-toggle" aria-expanded={details} aria-controls="project-inspector"
                onClick={() => setDetails((v) => !v)}>{t("inspector.toggle")}</button>
        {!narrow && <button type="button" onClick={() => setRechoose(true)}>{t("project.reprocess")}</button>}
        <span className="pop-anchor">
          <button ref={exportRef} type="button" className="primary" aria-expanded={exportOpen} onClick={() => setExportOpen((o) => !o)}>
            {t("export.go")}
          </button>
          <ExportDialog project={p} float={float} onFloat={setFloat} open={exportOpen} onClose={() => setExportOpen(false)} anchorRef={exportRef} onProject={setP} />
        </span>
        <Menu
          label={t("projects.actions")}
          onOpenChange={(open) => { if (!open) setMenuConfirm(null); }}
          items={[
            ...(narrow ? [
              { label: t("project.reprocess"), onSelect: () => setRechoose(true) },
              { label: t("nav.open"), onSelect: openNav },
            ] : []),
            { label: t("project.rename"), onSelect: () => setRenaming(true) },
            {
              label: menuConfirm === "clean" ? t("project.cleanConfirm") + (p.cleanable_bytes == null ? "" : " · " + fmtBytes(p.cleanable_bytes)) : t("project.clean"),
              disabled: cleaned || busy,
              keepOpen: menuConfirm !== "clean",
              onSelect: () => { if (menuConfirm === "clean") void clean(); else setMenuConfirm("clean"); },
            },
            {
              label: menuConfirm === "delete" ? t("project.deleteConfirm") : t("project.delete"),
              danger: true,
              keepOpen: menuConfirm !== "delete",
              onSelect: () => { if (menuConfirm === "delete") void remove(); else setMenuConfirm("delete"); },
            },
          ]}
        />
      </>
    );
  } else if (p.state === "failed" || p.state === "cancelled") {
    actions = <button type="button" className="primary" disabled={busy} onClick={retry}>{t("project.tryAgain")}</button>;
  }

  const done = p.state === "done" && !choosing;
  // After starting a repair from the sticky header, the progress and later the
  // player must be visible even if the user had scrolled down to the last module.
  useEffect(() => {
    if (stacked) document.documentElement.scrollTop = 0;
  }, [stacked, choosing, p.state]);
  let centre: JSX.Element | null = null;
  if (p.state === "needs_stream") centre = <StreamPicker project={p} onChoose={chooseStream} busy={busy} />;
  else if (p.state === "scanning") centre = <ScanCard project={p} />;
  else if (choosing) centre = <><DetectionSummary project={p} modules={choice.mods} compact={stacked} /><TrialPanel project={p} choice={choice} /></>;
  else if (p.state === "processing") centre = <ProgressView project={p} />;
  else if (!done) centre = <FailedCard project={p} />;

  // Stable keys preserve trial state while moving the panels at the breakpoint.
  const inspector = <Inspector key="info" project={p} choice={choice} editable={choosing} compact={stacked && !done}
                               float={float} onFloat={setFloat} />;
  const panel = done ? (
    <DoneArea key={p.result?.rev ?? "done"} project={p} err={err} update={setP} shared={group?.kind === "multitrack"} />
  ) : (
    <div key="status" className="project-centre">
      <ErrorBox error={err} />
      {centre}
      {!choosing && <VersionHistory project={p} update={setP} />}
    </div>
  );

  return (
    <>
      <Topbar
        crumbs={[back, ...(gid && group ? [<a key="group" href={href({ name: "group", id: gid })}>{group.name}</a>] : []),
                 <RenameInline key="name" name={p.name} onSave={rename} editing={renaming} onEditingChange={setRenaming} />]}
        backLink={narrow && done ? (gid && group
          ? { url: href({ name: "group", id: gid }), label: group.name }
          : { url: href({ name: "home" }), label: t("common.back") }) : undefined}
        badge={<Badge state={p.state} />}
        actions={actions}
      />
      {group && group.kind !== "batch" && group.tracks.length > 1 ? <TrackSwitcher group={group} current={p.id} /> : null}
      <div className={done ? "project-grid with-list" + (details ? " details-open" : "") : "project-grid"}>
        {done || stacked ? [panel, inspector] : [inspector, panel]}
      </div>
    </>
  );
}

/**
 * The centre and right columns of a done project. Between 760 and 1099px a tab bar switches them;
 * outside that range the tab bar is hidden (wide) or both panels stack under it (narrow).
 */
function DoneArea({ project, err, update, shared }: { shared: boolean; project: Project; update: (p: Project) => void; err: ApiError | null }) {
  const { t } = useT();
  const [selected, setSelected] = useState<number | null>(null); // index into rt.points
  const rt = useResultsTransport(project, setSelected);
  const duration = project.duration_s ?? 0;
  const [view, setView] = useState<View>({ t0: 0, t1: duration });
  useEffect(() => { setView({ t0: 0, t1: duration }); }, [duration]);
  const [tab, setTab] = useState<"wave" | "fixes">("wave");
  const { tp, points } = rt;
  const selectedRow = selected == null ? null : points[selected] ?? null;
  const pending = usePending(project.id, rt.fixes);
  useSharedPlayhead(shared ? project.group_id : null, tp);
  const onPick = useCallback((seconds: number, row: FixRow) => {
    tp.seekToFix(seconds);
    const i = points.indexOf(row);
    setSelected(i < 0 ? null : i);
  }, [tp, points]);

  const tabBtn = (id: "wave" | "fixes", label: string) => (
    <button type="button" role="tab" id={`tab-${id}`} aria-controls={`panel-${id}`} aria-selected={tab === id} onClick={() => setTab(id)}>
      {label}
    </button>
  );
  return (
    <>
      <div className="narrow-tabs" role="tablist">
        {tabBtn("wave", t("tabs.wave"))}
        {tabBtn("fixes", t("tabs.fixes"))}
      </div>
      <div id="panel-wave" role="tabpanel" aria-labelledby="tab-wave" className={tab === "wave" ? "project-centre" : "project-centre is-hidden"}>
        <ErrorBox error={err} />
        <DoneSummary project={project} />
        <Workspace project={project} rt={rt} view={view} onView={setView} />
        <ExamplePositions project={project} seek={(at) => {
          setSelected(null);
          tp.setLoop(null);
          tp.seek(Math.max(0, at-.2));
          setView({ t0: Math.max(0, at-.25), t1: Math.min(duration, at+.25) });
        }} />
        <DeliveryPanel project={project} />
        <VersionHistory project={project} update={update} transport={tp} />
      </div>
      <div id="panel-fixes" role="tabpanel" aria-labelledby="tab-fixes" className={tab === "fixes" ? "fix-col" : "fix-col is-hidden"}>
        <FixList fixes={rt.fixes} selected={selectedRow} onPick={onPick}
                 order={rt.order} onOrder={(order) => { rt.setOrder(order); setSelected(null); }}
                 pendingKeys={pending.keys} batch={<PendingBar project={project} update={update} pending={pending} />}
                 review={selectedRow && <Review project={project} row={selectedRow} update={update} rt={rt} pending={pending} clear={() => setSelected(null)} />}
                 onFilter={(kind) => { rt.setFilter(kind); setSelected(null); }}
                 sameSegment={(f) => selected != null && !!points[selected] && tp.segmentAt(f.seconds) === tp.segmentAt(points[selected].seconds)}
                 sr={project.sr ?? 48000} duration={duration} />
      </div>
    </>
  );
}
