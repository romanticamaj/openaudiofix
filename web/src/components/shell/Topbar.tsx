import { Fragment, useContext, type ReactNode } from "react";
import { useT } from "../../i18n";
import { ShellContext } from "./ShellContext";
import { GPU_ACTIVE } from "./GpuWatcher";

export function Topbar({ crumbs, badge, actions }: { crumbs: ReactNode[]; badge?: ReactNode; actions?: ReactNode }) {
  const { t } = useT();
  const { openNav, gpu } = useContext(ShellContext);
  const installing = !!gpu && GPU_ACTIVE.has(gpu.state);
  return (
    <header className="topbar">
      <button type="button" className="hamburger" aria-label={installing ? t("nav.openInstalling") : t("nav.open")} onClick={openNav}>
        ☰{installing && <span className="hamburger-dot" data-testid="nav-installing" aria-hidden="true" />}
      </button>
      <nav className="crumbs">
        {crumbs.map((c, i) => {
          const last = i === crumbs.length - 1;
          return (
            <Fragment key={i}>
              {i > 0 && <span className="crumb-sep" aria-hidden="true">/</span>}
              {!last && typeof c === "string" ? <a href="#/">{c}</a> : <span className={last ? "crumb-last" : undefined}>{c}</span>}
            </Fragment>
          );
        })}
      </nav>
      {badge}
      <div className="topbar-actions">{actions}</div>
    </header>
  );
}
