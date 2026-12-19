import { PREROLL, Transport, type MediaLike } from "./transport";

class FakeMedia implements MediaLike {
  currentTime = 0; paused = true; listeners: Record<string, (() => void)[]> = {};
  constructor(public url: string) {}
  play() { this.paused = false; (this.listeners.play ?? []).forEach((f) => f()); }
  pause() { this.paused = true; (this.listeners.pause ?? []).forEach((f) => f()); }
  addEventListener(t: string, f: () => void) { (this.listeners[t] ??= []).push(f); }
}

function make() {
  const tp = new Transport((u) => new FakeMedia(u));
  tp.dur = 100;
  tp.setSources([{ id: "original", url: "o" }, { id: "s0", url: "a" }, { id: "d_chain", url: "d" }], "s0");
  tp.setFixes([10, 10.1, 30, 50]);
  return tp;
}

test("switching keeps position and play state", () => {
  const tp = make();
  tp.seek(12.5); tp.toggle();
  tp.select("original");
  expect(tp.cur).toBe("original");
  expect(tp.t).toBe(12.5);
  expect(tp.playing).toBe(true);
  tp.destroy();
});

test("only one source plays at a time", () => {
  const tp = make();
  tp.toggle();
  tp.select("d_chain");
  expect(tp.playing).toBe(true);
  tp.select("s0");
  tp.toggle();
  expect(tp.playing).toBe(false);
  tp.destroy();
});

test("fixes within 0.25 s merge; next/prev jump with preroll", () => {
  const tp = make();
  expect(tp.fixCount).toBe(3);
  tp.next();
  expect(tp.t).toBeCloseTo(10 - PREROLL);
  tp.next();
  expect(tp.t).toBeCloseTo(30 - PREROLL);
  tp.prev();
  expect(tp.t).toBeCloseTo(10 - PREROLL);
  expect(tp.fixIndex()).toBe(1);
  tp.destroy();
});

test("seek clamps to the duration", () => {
  const tp = make();
  tp.seek(-5); expect(tp.t).toBe(0);
  tp.seek(500); expect(tp.t).toBe(100);
  tp.destroy();
});

test("first-second jumps have an explicit cursor even when their preroll is zero", () => {
  const tp = make();
  tp.setFixes([0.05, 0.1, 0.45, 0.94, 3]);
  expect(tp.fixCount).toBe(4);
  expect(tp.fixIndex()).toBe(1);
  tp.next(); expect(tp.fixIndex()).toBe(2);
  tp.next(); expect(tp.fixIndex()).toBe(3);
  tp.prev(); expect(tp.fixIndex()).toBe(2);
  tp.seek(2); expect(tp.fixIndex()).toBe(4);
  tp.destroy();
});


test("repeat uses all fixes in a segment, handles early, late and short clips, and follows jumps", () => {
  const m = new FakeMedia("s");
  const tp = new Transport(() => m);
  tp.dur = 3;
  tp.setSources([{ id: "s", url: "s" }], "s");
  tp.setFixes([0.05, 0.1, 2.9], [0.06, 0.4, 2.95]);
  tp.setLoop("repeat", 0.5);
  expect(tp.loop).toMatchObject({ from: 0, to: 0.9 });
  expect(tp.playing).toBe(true);
  m.currentTime = 1.1;
  m.listeners.timeupdate.forEach((fn) => fn());
  expect(tp.t).toBe(0);
  tp.next();
  expect(tp.loop).toMatchObject({ from: 2.4, to: 3 });
  tp.prev(); expect(tp.t).toBe(0);
  tp.seek(2); expect(tp.loop).toBeNull();
  tp.setFixes([]);
  tp.setLoop("repeat", 0.5);
  expect(tp.loop).toMatchObject({ from: 1.5, to: 2.5 });
  tp.setLoop(null);
  expect(tp.playing).toBe(false);
  tp.destroy();
});

test("auto compare alternates only original and final, even on ended and after paused switching", () => {
  const media = new Map<string, FakeMedia>();
  const tp = new Transport((url) => { const el = new FakeMedia(url); media.set(url, el); return el; });
  tp.dur = 1;
  tp.setSources(["original", "s0", "s1", "d_chain"].map((id) => ({ id, url: id })), "s1");
  tp.setFixes([0.1]);
  tp.setLoop("ab", 1);
  expect(tp.cur).toBe("original");
  for (const id of ["s1", "original", "s1"]) {
    const el = media.get(tp.cur)!;
    el.currentTime = 1; el.pause();
    el.listeners.ended.forEach((fn) => fn());
    expect(tp.cur).toBe(id);
    expect(tp.t).toBe(0);
    expect([...media.values()].filter((m) => !m.paused)).toEqual([media.get(id)]);
  }
  tp.toggle();
  tp.select("d_chain");
  expect(tp.playing).toBe(false);
  expect(tp.loop?.mode).toBe("repeat");
  tp.destroy();
  expect([...media.values()].every((m) => m.paused)).toBe(true);
});

test("ranked navigation merges time neighbours but jumps to the most important segment first", () => {
  const t = make();
  t.setFixes([30, 10.1, 50, 10], [], true);
  expect(t.fixCount).toBe(3);
  expect(t.fixIndex()).toBe(0);
  t.next(); expect(t.t).toBe(29);
  t.setLoop("repeat"); t.next(); expect(t.t).toBe(9);
  t.next(); expect(t.t).toBe(49);
  t.prev(); expect(t.fixIndex()).toBe(2);
  t.destroy();
});

test("loop here after an explicit seek into a long clean gap stays near the playhead", () => {
  const t = make();
  t.seek(24); t.setMargin(2); t.setLoop("repeat");
  expect(t.loop).toMatchObject({ from: 22, to: 26 });
  t.setMargin(3); expect(t.loop).toMatchObject({ from: 21, to: 27 });
  t.destroy();
});

test("a real output error ends the loop, ignores preloading sources and can retry at the same position", async () => {
  class Device extends FakeMedia {
    error: { code: number } | null = null;
    load = vi.fn(() => { this.error = null; this.currentTime = 0; });
    fail() { this.error = { code: 3 }; this.listeners.error?.forEach((f) => f()); }
  }
  const a = new Device("a"), b = new Device("b");
  const tp = new Transport((url) => url === "a" ? a : b);
  tp.dur = 10;
  tp.setSources([{ id: "original", url: "a" }, { id: "final", url: "b" }], "final");
  tp.seek(4); tp.setLoop("repeat");
  a.fail();
  expect(tp.issue).toBeNull();
  expect(tp.playing).toBe(true);
  b.currentTime = 3.7;
  b.fail();
  expect(tp.playing).toBe(false);
  expect(tp.issue).toBe("failed");
  expect(tp.loop).toBeNull();
  tp.toggle();
  expect(b.load).toHaveBeenCalledTimes(1);
  expect(tp.t).toBe(3.7);
  expect(tp.issue).toBeNull();
  expect(tp.playing).toBe(true);
  tp.destroy();
});

test("blocked autoplay is actionable and a late rejection cannot stop a different source", async () => {
  const a = new FakeMedia("a"), b = new FakeMedia("b");
  let reject!: (error: Error) => void;
  a.play = () => { a.paused = false; return new Promise<void>((_, fail) => { reject = fail; }); };
  b.play = () => Promise.reject(new DOMException("gesture required", "NotAllowedError"));
  const tp = new Transport((url) => url === "a" ? a : b);
  tp.setSources([{ id: "a", url: "a" }, { id: "b", url: "b" }], "b");
  tp.toggle(); await Promise.resolve();
  expect(tp.issue).toBe("blocked");
  tp.select("a"); tp.toggle();
  expect(tp.issue).toBeNull();
  b.play = () => { b.paused = false; };
  tp.select("b");
  reject(new Error("old failure")); await Promise.resolve();
  expect(tp.issue).toBeNull();
  expect(tp.playing).toBe(true);
  tp.destroy();
});

test("an unresolved play request shows a delay, then clears on start, pause or teardown", async () => {
  vi.useFakeTimers();
  const a = new FakeMedia("a");
  let start!: () => void;
  a.play = () => { a.paused = false; return new Promise<void>((done) => { start = done; }); };
  const tp = new Transport(() => a);
  try {
    tp.setSources([{ id: "a", url: "a" }], "a");
    tp.toggle();
    vi.advanceTimersByTime(12000);
    expect(tp.issue).toBe("waiting");
    start(); await Promise.resolve();
    expect(tp.issue).toBeNull();
    tp.toggle(); tp.toggle(); tp.toggle();
    vi.advanceTimersByTime(12000);
    expect(tp.issue).toBeNull();
    tp.toggle();
    tp.destroy();
    expect(vi.getTimerCount()).toBe(0);
  } finally { tp.destroy(); vi.useRealTimers(); }
});
