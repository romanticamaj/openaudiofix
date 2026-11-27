import { useEffect, useRef } from "react";
import { api, MODULES_CHANGED, notifyModulesChanged, urls, type ModuleInfo } from "../../api";
import { useT } from "../../i18n";
import { useToast } from "../ui/Toast";

export const GPU_ACTIVE = new Set(["checking", "downloading", "verifying"]);
const TERMINAL = new Set(["not_installed", "blocked", "ready_to_download", "installed", "failed"]);
const RETRY_BASE_MS = 500;
const RETRY_MAX_MS = 8000;
const MAX_RETRIES = 8;

/**
 * Follows the GPU install from any page (OAF-8). It publishes every state it sees with notifyModulesChanged, so
 * the sidebar card stays live, and tells the person when an install it watched ends. It hears its own events
 * too: the listener only opens a stream when none is open and no retry is pending, and never closes one.
 * No notices on the Modules page: its panel shows the outcome in place.
 */
export function GpuWatcher({ onChange }: { onChange?: (m: ModuleInfo) => void }) {
  const { t } = useT();
  const toast = useToast();
  const es = useRef<EventSource | null>(null);
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const retries = useRef(0);
  const last = useRef<ModuleInfo | null>(null);
  const alive = useRef(true);
  const cb = useRef({ t, toast, onChange });
  cb.current = { t, toast, onChange };

  useEffect(() => {
    if (typeof EventSource === "undefined") return;
    alive.current = true;

    const stop = () => {
      es.current?.close();
      es.current = null;
      if (timer.current) { clearTimeout(timer.current); timer.current = null; }
    };

    const take = (st: ModuleInfo) => {
      const prev = last.current;
      if (prev && (st.updated ?? 0) < (prev.updated ?? 0)) return; // older than what we have
      last.current = st;
      if (TERMINAL.has(st.state)) stop(); // before publishing: our own listener then sees no open stream
      const { t, toast, onChange } = cb.current;
      onChange?.(st);
      notifyModulesChanged(st);
      if (!prev || !GPU_ACTIVE.has(prev.state) || prev.state === st.state) return;
      if (location.hash.startsWith("#/modules")) return;
      const action = { href: "#/modules", label: t("gpu.notice.view") };
      if (st.state === "installed") toast.info(t("gpu.notice.ready", { gpu: st.detail?.gpu ?? "GPU" }), { action, ms: 8000 });
      else if (st.state === "failed" || st.state === "blocked") toast.error(t("gpu.notice.failed"), { action });
    };

    const open = () => {
      if (!alive.current || es.current || timer.current) return;
      const e = new EventSource(urls.installEvents);
      e.onmessage = (m) => { retries.current = 0; take(JSON.parse(m.data) as ModuleInfo); };
      e.onerror = () => {
        if (es.current === e) { e.close(); es.current = null; }
        if (!alive.current || TERMINAL.has(last.current?.state ?? "")) return;
        if (retries.current >= MAX_RETRIES) {
          // give up following; one last look so the card never stays on "installing"
          api.modules().then((r) => {
            const m = r.modules.find((x) => x.device === "gpu");
            if (m && alive.current) take(m);
          }).catch(() => {});
          return;
        }
        const delay = Math.min(RETRY_BASE_MS * 2 ** retries.current, RETRY_MAX_MS);
        retries.current += 1;
        timer.current = setTimeout(() => { timer.current = null; open(); }, delay);
      };
      es.current = e;
    };

    // the Modules page started something: follow it here too
    const onModule = (ev: Event) => {
      const m = (ev as CustomEvent<ModuleInfo>).detail;
      if (m && !TERMINAL.has(m.state)) { retries.current = 0; open(); }
    };

    open(); // the first event is the current state
    addEventListener(MODULES_CHANGED, onModule);
    return () => {
      alive.current = false;
      removeEventListener(MODULES_CHANGED, onModule);
      stop();
    };
  }, []);

  return null;
}
