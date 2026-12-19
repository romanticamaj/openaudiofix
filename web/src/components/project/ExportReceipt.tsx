import type { ExportResult } from "../../api";
import { useT } from "../../i18n";

function CheckIcon() {
  return (
    <svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" strokeWidth="2.4" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">
      <path d="m5 12.5 4.5 4.5L19 7.5" />
    </svg>
  );
}

type Receipt = Pick<ExportResult, "saved" | "target" | "folder" | "save_error">;

export function ExportReceipt({ result }: { result: Receipt }) {
  const { t } = useT();
  const { saved = [], target, folder, save_error: error } = result;
  return (
    <>
      <div className="exm-done">
        <span className="exm-done-ic" aria-hidden="true">{error ? "!" : <CheckIcon />}</span>
        <div className="exm-done-text">
          <strong>{t(error ? "export.partial" : saved.length ? "export.done" : "export.ready")}</strong>
          {saved.length ? (
            <details className="export-folder" open={!!error}>
              <summary>{t(saved.length === 1 ? "export.savedOne" : "export.savedTo", { n: saved.length, folder: target ?? "" })}</summary>
              <ul>{saved.map((file) => <li key={file}>{file}</li>)}</ul>
            </details>
          ) : folder && !target ? <span className="muted export-folder">{t("export.savedIn", { folder })}</span> : null}
        </div>
      </div>
      {error && <p className="export-folder err" role="alert">{error}</p>}
    </>
  );
}

export function ExportFiles({ files }: { files: ExportResult["files"] }) {
  const { t } = useT();
  const categories: Record<string, string> = {
    repaired: "main", speech: "main", diff: "listen", removed: "edit", labels: "edit",
  };
  return (<>
    {["main", "listen", "edit", "records"].map((group) => {
      const items = files.filter((f) => (categories[f.kind] ?? "records") === group);
      if (!items.length) return null;
      const title = t(`export.group.${group}`);
      return (
        <div className="exm-group" key={group}>
          <h4>{title}</h4>
          <ul className="exm-files" aria-label={title}>
            {items.map((f) => (
              <li key={f.url}>
                <span className="exm-kind muted">{t(`export.${f.kind}`)}</span>
                <a href={f.url} download={f.name}>{f.name}</a>
              </li>
            ))}
          </ul>
        </div>
      );
    })}
  </>);
}
