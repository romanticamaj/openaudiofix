import { createContext, type ReactNode, useCallback, useContext, useMemo, useRef, useState } from "react";
import { ApiError } from "../../api";
import { useT } from "../../i18n";

export type ToastAction = { href: string; label: string };
export type ToastOpts = { action?: ToastAction; ms?: number };
type ToastItem = { id: number; kind: "info" | "error"; text: string; action?: ToastAction };
type Api = { error(e: unknown, opts?: ToastOpts): void; info(msg: string, opts?: ToastOpts): void };

const ToastContext = createContext<Api>({ error: () => {}, info: () => {} });
export const useToast = () => useContext(ToastContext);

export function ToastProvider({ children }: { children: ReactNode }) {
  const { t } = useT();
  const [items, setItems] = useState<ToastItem[]>([]);
  const seq = useRef(0);
  const shown = useRef<ToastItem[]>([]);
  shown.current = items;

  const dismiss = useCallback((id: number) => setItems((l) => l.filter((x) => x.id !== id)), []);
  const push = useCallback((kind: ToastItem["kind"], text: string, opts?: ToastOpts) => {
    if (shown.current.some((x) => x.kind === kind && x.text === text)) return; // already on screen
    const id = ++seq.current;
    const item = { id, kind, text, action: opts?.action };
    shown.current = [...shown.current, item];
    setItems((l) => [...l, item]);
    if (kind === "info") setTimeout(() => dismiss(id), opts?.ms ?? 5000);
  }, [dismiss]);

  const api = useMemo<Api>(() => ({
    info: (msg, opts) => push("info", msg, opts),
    error: (e, opts) => {
      let text: string;
      if (e instanceof ApiError) {
        const k = "error." + e.code;
        text = t(k) !== k ? t(k) : e.message;
      } else if (e instanceof Error) text = e.message;
      else text = String(e);
      push("error", text, opts);
    },
  }), [push, t]);

  return (
    <ToastContext.Provider value={api}>
      {children}
      <div className="toasts">
        {items.map((x) => (
          <div key={x.id} className={"toast " + x.kind} role={x.kind === "error" ? "alert" : "status"}>
            <span>{x.text}</span>
            {x.action && <a className="toast-action" href={x.action.href} onClick={() => dismiss(x.id)}>{x.action.label}</a>}
            {x.kind === "error" && (
              <button type="button" className="toast-close" aria-label={t("common.close")} onClick={() => dismiss(x.id)}>✕</button>
            )}
          </div>
        ))}
      </div>
    </ToastContext.Provider>
  );
}
