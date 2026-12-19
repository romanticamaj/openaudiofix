import { useCallback, useEffect, useRef, useState } from "react";
import { api, MODULES_CHANGED, PROJECTS_CHANGED, type Group, type ModuleInfo, type Project } from "../../api";
import { useT } from "../../i18n";
import { href, type Route } from "../../router";
import { groupState, stateGroup, TONE } from "../../status";
import { GpuStatusCard } from "./GpuStatusCard";

const BUSY = new Set(["scanning", "processing"]);

export function Sidebar({ route, open, onClose }: { route: Route; open: boolean; onClose: () => void }) {
  const { t } = useT();
  const [projects, setProjects] = useState<Project[]>([]);
  const [groups, setGroups] = useState<Group[]>([]);
  const [modules, setModules] = useState<ModuleInfo[]>([]);

  // Polling and user actions can overlap. Apply completed responses in order,
  // even on disks where a full inventory takes longer than the poll interval.
  const inventory = useRef({ sent: 0, shown: 0 });
  const loadProjects = useCallback(() => {
    const request = ++inventory.current.sent;
    api.projects().then((r) => {
      if (request <= inventory.current.shown) return;
      inventory.current.shown = request;
      setProjects(r.projects);
      setGroups(r.groups ?? []);
    }).catch(() => {});
  }, []);
  const loadModules = useCallback(() => { api.modules().then((r) => setModules(r.modules)).catch(() => {}); }, []);

  useEffect(() => {
    loadProjects(); loadModules();
    const onHash = () => { loadProjects(); loadModules(); };
    // A live GPU state (from the Modules page SSE) replaces the GPU entry directly, with no network call.
    const onModule = (e: Event) => {
      const m = (e as CustomEvent<ModuleInfo>).detail;
      if (!m) return;
      setModules((prev) => {
        const i = prev.findIndex((x) => x.id === m.id || x.device === "gpu");
        const next = { ...(i >= 0 ? prev[i] : {}), ...m, device: "gpu" } as ModuleInfo;
        return i >= 0 ? prev.map((x, j) => (j === i ? next : x)) : [...prev, next];
      });
    };
    addEventListener("hashchange", onHash);
    addEventListener(PROJECTS_CHANGED, loadProjects);
    addEventListener(MODULES_CHANGED, onModule);
    return () => {
      removeEventListener("hashchange", onHash);
      removeEventListener(PROJECTS_CHANGED, loadProjects);
      removeEventListener(MODULES_CHANGED, onModule);
    };
  }, [loadProjects, loadModules]);

  const busy = projects.some((p) => BUSY.has(p.state));
  useEffect(() => {
    if (!busy) return;
    const id = setInterval(loadProjects, 3000);
    return () => clearInterval(id);
  }, [busy, loadProjects]);

  // a multitrack project is one entry (its tracks are not listed one by one), like on the Projects page
  const known = new Set(groups.map((g) => g.id));
  const entries = [
    ...projects.filter((p) => !p.group_id || !known.has(p.group_id)).map((p) => ({
      key: p.id, href: `#/p/${p.id}`, name: p.name, created: p.created, state: p.state, tracks: 0, batch: false,
    })),
    ...groups.map((g) => {
      const members = projects.filter((p) => p.group_id === g.id);
      return { key: g.id, href: `#/g/${g.id}`, name: g.name, created: g.created, state: groupState(members), tracks: members.length, batch: g.kind === "batch" };
    }),
  ];
  // Keep the open project in view when another tab imports a batch.
  const parent = route.name === "project" ? projects.find((p) => p.id === route.id)?.group_id : null;
  const active = parent && known.has(parent) ? "#/g/" + parent
    : route.name === "project" || route.name === "group" ? href(route) : null;
  const recent = entries.sort((a, b) =>
    Number(b.href === active) - Number(a.href === active) || b.created - a.created
  ).slice(0, 5);
  const gpu = modules.find((m) => m.device === "gpu");
  const cur = (on: boolean) => (on ? "page" : undefined);

  return (
    <aside className={`sidebar${open ? " open" : ""}`} aria-label={t("nav.label")}>
      <a className="brand" href="#/" onClick={onClose}>
        <img className="brand-mark" src="/favicon.svg" alt="" width="26" height="26" />
        <span>OpenAudioFix</span>
      </a>
      <nav className="nav">
        <a href={href({ name: "home" })} onClick={onClose} aria-current={cur(route.name === "home" || route.name === "project" || route.name === "group" || route.name === "new")}>
          <span>{t("nav.projects")}</span><span className="nav-count">{entries.length}</span>
        </a>
        <a href={href({ name: "modules" })} onClick={onClose} aria-current={cur(route.name === "modules")}>{t("nav.modules")}</a>
        <a href={href({ name: "settings" })} onClick={onClose} aria-current={cur(route.name === "settings")}>{t("nav.settings")}</a>
      </nav>
      {recent.length > 0 && (
        <div className="recent">
          <div className="recent-title">{t("nav.recent")}</div>
          {recent.map((e) => (
            <a key={e.key} href={e.href} className="recent-item" aria-current={active === e.href ? "location" : undefined} onClick={onClose}>
              <span className={`dot ${TONE[stateGroup(e.state)]}`} />
              <span className="recent-name">{e.name}</span>
              {e.tracks ? <span className="recent-tracks">{t(e.batch ? "batch.files" : "group.tracks", { n: e.tracks })}</span> : null}
            </a>
          ))}
        </div>
      )}
      <div className="sidebar-foot"><GpuStatusCard module={gpu} onClick={onClose} /></div>
    </aside>
  );
}
