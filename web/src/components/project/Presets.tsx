import { useState } from "react";
import { api, type Preset } from "../../api";
import { useT } from "../../i18n";
import { useToast } from "../ui/Toast";
import type { ModuleChoice } from "./useModuleChoice";

export function Presets({ choice }: { choice: ModuleChoice }) {
  const { t } = useT();
  const toast = useToast();
  const [items, setItems] = useState<Preset[]>([]);
  const [selected, setSelected] = useState("");
  const [name, setName] = useState("");
  const [busy, setBusy] = useState(false);
  const [confirm, setConfirm] = useState(false);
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
    const p = await api.savePreset(doc);
    setItems((xs) => [...xs, p]);
    setSelected(p.id); setConfirm(false); setName("");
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
    <details className="presets" onToggle={(e) => { if (e.currentTarget.open) void load(); }}>
      <summary>{t("presets.title")}</summary>
      <div className="creator-fields">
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
        <input type="text" className="rename-input" value={name} maxLength={100} aria-label={t("presets.name")}
               placeholder={t("presets.name")} onChange={(e) => setName(e.target.value)} />
        <button type="button" disabled={busy || !name.trim() || !choice.chosen.length} onClick={() => save()}>{t("presets.save")}</button>
        <label>{t("presets.import")}
          <input type="file" accept=".json,application/json" disabled={busy} onChange={(e) => {
            const file = e.target.files?.[0]; if (file) void save(file); e.target.value = "";
          }} />
        </label>
      </div>
    </details>
  );
}
