import { useState } from "react";
import { api, ApiError, type Preset } from "../../api";
import { useT } from "../../i18n";
import { useToast } from "../ui/Toast";
import type { ModuleChoice } from "./useModuleChoice";

type PendingImport = { doc: object; original: string; name: string; rejected?: string };

const maxNameLength = 100;
// Python counts code points. HTML maxLength counts UTF-16 code units and splits this limit for emoji.
const tooLong = (name: string) => Array.from(name.trim()).length > maxNameLength;

function suggestCopy(original: string, items: Preset[]) {
  // A hint only. The server's Unicode casefold remains authoritative on save.
  const key = (value: string) => value.toUpperCase().toLowerCase();
  const used = new Set(items.map((p) => key(p.name)));
  const base = Array.from(original);
  for (let i = 2; ; ++i) {
    const suffix = " (" + i + ")";
    const name = base.slice(0, maxNameLength - suffix.length).join("") + suffix;
    if (!used.has(key(name))) return name;
  }
}

export function Presets({ choice }: { choice: ModuleChoice }) {
  const { t } = useT();
  const toast = useToast();
  const [items, setItems] = useState<Preset[]>([]);
  const [selected, setSelected] = useState("");
  const [name, setName] = useState("");
  const [busy, setBusy] = useState(false);
  const [confirm, setConfirm] = useState(false);
  const [pending, setPending] = useState<PendingImport | null>(null);
  const copyName = pending?.name.trim() ?? "";
  const copyKey = copyName.toLowerCase();
  const duplicate = copyKey === pending?.original.toLowerCase() || copyKey === pending?.rejected
    || items.some((p) => p.name.toLowerCase() === copyKey);
  const copyError = tooLong(copyName) ? t("presets.tooLong") : duplicate ? t("error.duplicate_preset") : "";
  const nameTooLong = tooLong(name);
  const current = items.find((it) => it.id === selected);
  const blocked = current && (!current.compatible || current.modules.some((id) =>
    !choice.mods.some((m) => m.id === id && m.state === "installed")));
  async function run(fn: () => Promise<void>) {
    setBusy(true);
    try { await fn(); } catch (e) { toast.error(e); } finally { setBusy(false); }
  }
  const load = () => run(async () => setItems((await api.listPresets()).presets));
  const save = (file?: File) => run(async () => {
    if (file && file.size > 65536) throw new Error(t("presets.invalid"));
    let doc: unknown = { name, modules: choice.chosen, params: choice.params, schema_version: 1 };
    if (file) {
      try { doc = JSON.parse(await file.text()); } catch { throw new Error(t("presets.invalid")); }
    }
    // A renamed import must use the file's settings, even if the current track changes.
    if (pending) doc = { ...pending.doc, name: copyName };
    try {
      const p = await api.savePreset(doc);
      setItems((xs) => [...xs, p]);
      setSelected(p.id); setConfirm(false); setPending(null);
      if (!file && !pending) setName("");
    } catch (e) {
      if (!(e instanceof ApiError) || e.code !== "duplicate_preset") throw e;
      if (pending) {
        setPending({ ...pending, rejected: copyKey });
        return;
      }
      if (!file || !doc || typeof doc !== "object" || !("name" in doc) || typeof doc.name !== "string") throw e;
      const original = doc.name.trim();
      setConfirm(false);
      setPending({ doc, original, name: suggestCopy(original, items) });
    }
  });
  function remove(p: Preset) {
    if (!confirm) { setConfirm(true); return; }
    void run(async () => {
      await api.deletePreset(p.id);
      setItems((xs) => xs.filter((x) => x.id !== p.id));
      setSelected(""); setConfirm(false);
    });
  }
  return (
    <details className="presets" onToggle={(e) => { if (e.currentTarget.open && !busy && !pending) void load(); }}>
      <summary>{t("presets.title")}</summary>
      {pending ? <div className="creator-fields">
        <div role="status" style={{ overflowWrap: "anywhere" }}>
          {t("presets.importConflict", { name: pending.original })}
        </div>
        <label>{t("presets.copyName")}
          <input type="text" className="rename-input" autoFocus value={pending.name} aria-invalid={!!copyError} disabled={busy}
                 onChange={(e) => setPending({ ...pending, name: e.target.value })} />
        </label>
        {copyError && <div role="alert">{copyError}</div>}
        <div className="review-buttons">
          <button type="button" disabled={busy || !copyName || !!copyError} onClick={() => save()}>{t("presets.copy")}</button>
          <button type="button" disabled={busy} onClick={() => setPending(null)}>{t("common.cancel")}</button>
        </div>
      </div> : <div className="creator-fields">
        <select aria-label={t("presets.choose")} value={selected} disabled={busy}
                onChange={(e) => { setSelected(e.target.value); setConfirm(false); }}>
          <option value="">{t("presets.choose")}</option>
          {items.map((it) => <option key={it.id} value={it.id}>{it.name}</option>)}
        </select>
        {current && <>
          <div className="muted">{current.modules.map((id) => t("module." + id)).join(" → ")}</div>
          {current.missing.length > 0 && <div className="warn">{t("presets.missing", { names: current.missing.join(", ") })}</div>}
          {blocked && <div role="alert">{t("presets.blocked")} <a href="#/modules">{t("nav.modules")}</a></div>}
          <div className="review-buttons">
            <button type="button" disabled={blocked || busy} onClick={() => {
              choice.applyPreset(current.modules, current.params);
              toast.info(t("presets.applied", { name: current.name }));
            }}>{t("presets.apply")}</button>
            <a href={`/api/presets/${current.id}/file`} download>{t("presets.download")}</a>
            <button type="button" disabled={busy} onClick={() => remove(current)}>
              {t(confirm ? "presets.confirm" : "presets.delete")}
            </button>
          </div>
        </>}
        <input type="text" className="rename-input" value={name} aria-invalid={nameTooLong} aria-label={t("presets.name")}
               placeholder={t("presets.name")} onChange={(e) => setName(e.target.value)} />
        {nameTooLong && <div role="alert">{t("presets.tooLong")}</div>}
        <button type="button" disabled={busy || nameTooLong || !name.trim() || !choice.chosen.length} onClick={() => save()}>{t("presets.save")}</button>
        <label>{t("presets.import")}
          <input type="file" accept=".json,application/json" disabled={busy} onChange={(e) => {
            const file = e.target.files?.[0]; if (file) void save(file); e.target.value = "";
          }} />
        </label>
      </div>}
    </details>
  );
}
