import { act, cleanup, render, screen } from "@testing-library/react";
import { api, MODULES_CHANGED, notifyModulesChanged, type ModuleInfo } from "../../api";
import { ToastProvider } from "../ui/Toast";
import { GpuWatcher } from "./GpuWatcher";
import { GpuStatusCard } from "./GpuStatusCard";

class FakeES {
  static all: FakeES[] = [];
  closed = false;
  onmessage: ((m: { data: string }) => void) | null = null;
  onerror: (() => void) | null = null;
  constructor(public url: string) { FakeES.all.push(this); }
  close() { this.closed = true; }
  emit(state: string, updated: number, detail: Record<string, unknown> = {}, step: string | null = null) {
    act(() => this.onmessage?.({ data: JSON.stringify({ id: "denoise", device: "gpu", state, step, detail, updated }) }));
  }
  fail() { act(() => this.onerror?.()); }
}
const open = () => FakeES.all.filter((e) => !e.closed);
const mount = () => render(<ToastProvider><GpuWatcher /></ToastProvider>);

beforeEach(() => {
  vi.useFakeTimers();
  FakeES.all = [];
  (globalThis as any).EventSource = FakeES;
  location.hash = "#/";
});
afterEach(() => { cleanup(); vi.useRealTimers(); vi.restoreAllMocks(); delete (globalThis as any).EventSource; });

test("an install watched to the end tells the person, with a link to the module, from any page", () => {
  mount();
  const es = FakeES.all[0];
  es.emit("downloading", 10, { pct: 30 }, "download");
  es.emit("verifying", 11, {}, "verify");
  expect(screen.queryByRole("status")).toBeNull();
  es.emit("installed", 12, { gpu: "RTX 4070" }, "done");
  expect(es.closed).toBe(true);
  const note = screen.getByRole("status");
  expect(note.textContent).toContain("Background repair is ready · RTX 4070");
  expect(screen.getByRole("link", { name: "View" }).getAttribute("href")).toBe("#/modules");
});

test("an install that was already done when the page opened says nothing", () => {
  mount();
  FakeES.all[0].emit("installed", 5, { gpu: "RTX 4070" });
  expect(screen.queryByRole("status")).toBeNull();
});

test("a failed install is an error notice that stays", () => {
  mount();
  const es = FakeES.all[0];
  es.emit("downloading", 10, { pct: 30 }, "download");
  es.emit("failed", 11, { code: "install_failed" }, "download");
  expect(screen.getByRole("alert").textContent).toContain("Background repair couldn't be installed");
  act(() => { vi.advanceTimersByTime(60_000); });
  expect(screen.getByRole("alert")).toBeTruthy();
});

test("no notices on the Modules page: its panel shows the outcome", () => {
  location.hash = "#/modules";
  mount();
  const es = FakeES.all[0];
  es.emit("verifying", 10);
  es.emit("installed", 11, { gpu: "RTX 4070" });
  expect(screen.queryByRole("status")).toBeNull();
});

test("its own progress events do not reopen the stream (one stream for many ticks)", () => {
  mount();
  const es = FakeES.all[0];
  for (let i = 0; i < 10; i++) es.emit("downloading", 10 + i, { pct: i * 5 }, "download");
  expect(FakeES.all).toHaveLength(1);
  expect(es.closed).toBe(false);
});

test("an action started on the Modules page is followed here once the first stream has ended", () => {
  mount();
  FakeES.all[0].emit("ready_to_download", 5);
  expect(open()).toHaveLength(0);
  act(() => { notifyModulesChanged({ id: "denoise", name: "D", device: "gpu", state: "downloading", step: "download", detail: { pct: 1 }, updated: 6 } as ModuleInfo); });
  expect(open()).toHaveLength(1);
});

test("a server restart mid-install: reconnects and reports the interruption", () => {
  mount();
  FakeES.all[0].emit("downloading", 10, { pct: 30 }, "download");
  FakeES.all[0].fail();
  act(() => { vi.advanceTimersByTime(600); });
  expect(FakeES.all).toHaveLength(2);
  FakeES.all[1].emit("failed", 20, { code: "interrupted" }, "download");
  expect(screen.getByRole("alert").textContent).toContain("couldn't be installed");
});

test("after too many failed reconnects it looks once more instead of freezing on installing", async () => {
  const seen: ModuleInfo[] = [];
  addEventListener(MODULES_CHANGED, (e) => seen.push((e as CustomEvent<ModuleInfo>).detail));
  vi.spyOn(api, "modules").mockResolvedValue({ modules: [{ id: "denoise", name: "D", device: "gpu", state: "installed", step: null, detail: {}, updated: 30 }] });
  mount();
  FakeES.all[0].emit("downloading", 10, { pct: 30 }, "download");
  for (let i = 0; i < 9; i++) {
    FakeES.all[FakeES.all.length - 1].fail();
    act(() => { vi.advanceTimersByTime(10_000); });
  }
  await act(async () => { await Promise.resolve(); await Promise.resolve(); });
  expect(api.modules).toHaveBeenCalledTimes(1);
  expect(seen.at(-1)?.state).toBe("installed");
});

test("the sidebar card shows a bar while installing: the download share, else indeterminate", () => {
  const m = (state: string, detail: Record<string, unknown>) => ({ id: "denoise", name: "D", device: "gpu", state, step: null, detail } as ModuleInfo);
  const { rerender } = render(<GpuStatusCard module={m("downloading", { pct: 42 })} />);
  expect(screen.getByRole("progressbar").getAttribute("aria-valuenow")).toBe("42");
  rerender(<GpuStatusCard module={m("verifying", {})} />);
  expect(screen.getByRole("progressbar").getAttribute("aria-valuenow")).toBeNull();
  rerender(<GpuStatusCard module={m("installed", { gpu: "X" })} />);
  expect(screen.queryByRole("progressbar")).toBeNull();
});
