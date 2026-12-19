export const PREROLL = 1.0;
const MERGE = 0.25;

export interface MediaLike {
  currentTime: number;
  paused: boolean;
  readonly error?: { code: number } | null;
  load?(): void;
  play(): unknown;
  pause(): void;
  addEventListener(type: string, f: () => void): void;
}

export type LoopMode = "repeat" | "ab";
type Loop = { mode: LoopMode; index: number; from: number; to: number; anchor: number };

export class Transport {
  loop: Loop | null = null;
  issue: "waiting" | "blocked" | "failed" | null = null;
  private request?: { media: MediaLike; timer: ReturnType<typeof setTimeout> };
  margin = PREROLL;
  private ends: number[] = [];
  private order: number[] = [];
  private rank: number[] = [];
  private ranked = false;
  private final = "";
  dur = 0;
  private els = new Map<string, MediaLike>();
  private _cur = "";
  private fixes: number[] = [];
  private jump: { index: number; at: number } | null = null;
  private subs = new Set<() => void>();
  private raf = 0;

  constructor(private make: (url: string) => MediaLike) {}

  setSources(list: { id: string; url: string }[], initial: string) {
    this.clearRequest();
    for (const el of this.els.values()) el.pause();
    this.els.clear();
    this.loop = null;
    this.final = initial;
    for (const s of list) {
      const el = this.make(s.url);
      el.addEventListener("play", () => this.tick());
      // Output failures can arrive after play() resolved. An unused preloaded
      // source must never interrupt the one the user is actually hearing.
      el.addEventListener("error", () => {
        if (this.request?.media === el) this.fail("failed");
      });
      el.addEventListener("ended", () => {
        if (this.a === el) {
          if (this.loop && this.t > this.loop.from) this.cycle();
          else this.clearRequest();
        }
        this.emit();
      });
      el.addEventListener("timeupdate", () => {
        if (this.a === el && this.playing && this.loop && this.t >= this.loop.to) this.cycle();
      });
      for (const ev of ["pause", "loadedmetadata", "seeked"]) el.addEventListener(ev, () => this.emit());
      this.els.set(s.id, el);
    }
    this._cur = this.els.has(initial) ? initial : list[0]?.id ?? "";
    this.emit();
  }

  setFixes(seconds: number[], ends: number[] = [], ranked = false) {
    this.jump = null;
    this.ranked = ranked;
    if (this.loop) this.setLoop(null);
    const ts = seconds.map((t, i) => ({ t, end: ends[i] ?? t })).sort((a, b) => a.t - b.t);
    this.fixes = [];
    this.ends = [];
    for (const [i, { t, end }] of ts.entries()) {
      if (!i || t - ts[i - 1].t > MERGE) {
        this.fixes.push(t);
        this.ends.push(end);
      } else {
        this.ends[this.ends.length - 1] = Math.max(this.ends[this.ends.length - 1], end);
      }
    }
    this.order = ranked ? [...new Set(seconds.map((s) => this.segmentAt(s)))] : this.fixes.map((_, i) => i);
    this.rank = [];
    this.order.forEach((index, i) => { this.rank[index] = i; });
    this.emit();
  }

  private clearRequest() {
    if (this.request) clearTimeout(this.request.timer);
    this.request = undefined;
    this.issue = null;
  }

  private stop() {
    this.clearRequest();
    this.a?.pause();
  }

  private fail(reason: "failed" | "blocked") {
    this.stop();
    this.loop = null;
    this.issue = reason;
    this.emit();
  }

  private play() {
    const media = this.a;
    if (!media) return;
    this.clearRequest();
    // A media element with a decoding error keeps rejecting play() until
    // reloaded. Retry the same resource without throwing away the playhead.
    if (media.error && media.load) {
      const at = media.currentTime;
      media.load();
      if (at > 0) media.currentTime = at;
    }
    const timer = setTimeout(() => {
      this.issue = "waiting";
      this.emit();
    }, 10_000);
    const request = this.request = { media, timer };
    const failed = (e: unknown) => {
      // A deliberate pause or source switch may reject an older promise.
      if (this.request !== request) return;
      this.fail(typeof e === "object" && e && "name" in e && e.name === "NotAllowedError" ? "blocked" : "failed");
    };
    try {
      Promise.resolve(media.play()).then(() => {
        if (this.request !== request) return;
        clearTimeout(timer);
        this.issue = null;
        this.emit();
      }, failed);
    } catch (e) { failed(e); }
  }

  setMargin(value: number) {
    if (!(value >= 0.05 && value <= 60)) return;
    if (this.loop) this.setLoop(this.loop.mode, value);
    else { this.margin = value; this.emit(); }
  }

  private loopIndex() {
    if (this.loop) return this.loop.index;
    if (this.jump && Math.abs(this.t - this.jump.at) < 0.05) return this.jump.index;
    const i = this.order[this.fixIndex() - 1] ?? -1;
    return i >= 0 && this.t <= this.ends[i] + this.margin ? i : -1;
  }

  setLoop(mode: LoopMode | null, margin = this.margin, index = this.loopIndex()) {
    const anchor = this.fixes[index] ?? this.loop?.anchor ?? this.t;
    this.margin = margin;
    this.loop = null;
    if (mode && margin >= 0.05 && this.dur > 0 && this.a) {
      const from = Math.max(0, anchor - margin);
      const to = Math.min(this.dur, (this.ends[index] ?? anchor) + margin);
      if (to <= from) return;
      this.loop = { mode, index, from, to, anchor };
      this.cycle(true);
    } else this.stop();
    this.emit();
  }

  private cycle(first = false) {
    const loop = this.loop;
    if (!loop || !this.a) return;
    const target = loop.mode === "ab" && this.has("original")
      ? first || this.cur !== "original" ? "original" : this.final
      : this.cur;
    if (target !== this.cur && this.has(target)) {
      this.stop();
      this._cur = target;
    }
    this.a.currentTime = loop.from;
    if (this.a.paused) this.play();
    this.emit();
  }

  get cur() { return this._cur; }
  get fixCount() { return this.fixes.length; }
  /** The i-th jump point (sorted, merged), in seconds. */
  fixAt(i: number): number | undefined { return this.fixes[this.order[i]]; }
  private get a() { return this.els.get(this._cur); }
  get t() { return this.a?.currentTime ?? 0; }
  get playing() { return !!this.a && !this.a.paused; }
  has(id: string) { return this.els.has(id); }

  select(id: string) {
    if (!this.els.has(id) || id === this._cur) return;
    if (this.loop?.mode === "ab" && id !== this.final && id !== "original") this.loop.mode = "repeat";
    const playing = this.playing, t = this.t;
    this.stop();
    this._cur = id;
    this.a!.currentTime = t;
    if (playing) this.play();
    this.emit();
  }

  toggle() {
    if (!this.a) return;
    if (this.a.paused) this.play(); else this.stop();
    this.emit();
  }

  seek(t: number) {
    if (!this.a) return;
    this.jump = null;
    if (this.loop && (t < this.loop.from || t >= this.loop.to)) this.loop = null;
    this.a.currentTime = Math.max(0, Math.min(this.dur, t));
    this.emit();
  }

  /** Index of the segment containing a given fix, including merged neighbours. */
  segmentAt(seconds: number) {
    let lo = 0, hi = this.fixes.length;
    while (lo < hi) {
      const mid = (lo + hi) >>> 1;
      if (this.fixes[mid] <= seconds) lo = mid + 1;
      else hi = mid;
    }
    return lo - 1;
  }

  seekToFix(f: number) {
    const index = this.segmentAt(f);
    if (this.loop && index >= 0) return this.setLoop(this.loop.mode, this.margin, index);
    this.seek(f - PREROLL);
    if (index >= 0) this.jump = { index, at: this.t };
    this.emit();
  }

  next() {
    const f = this.fixAt(this.fixIndex());
    if (f != null) this.seekToFix(f);
  }

  prev() {
    const i = this.fixIndex() - 1;
    if (i < 0) return;
    const past = !this.loop && !this.ranked && this.t > Math.max(0, this.fixAt(i)! - PREROLL) + 0.3;
    const f = this.fixAt(past ? i : i - 1);
    if (f != null) this.seekToFix(f);
  }

  fixIndex() {
    if (this.loop) return (this.rank[this.loop.index] ?? -1) + 1;
    if (this.ranked) return this.jump ? this.rank[this.jump.index] + 1 : 0;
    // Several jumps near the start can land at t=0. Preserve the explicit selection.
    if (this.jump && Math.abs(this.t - this.jump.at) < 0.05) return this.jump.index + 1;
    if (this.t < 0.05) return (this.fixes[0] ?? Infinity) <= PREROLL ? 1 : 0;
    return this.segmentAt(this.t + PREROLL + 0.05) + 1;
  }

  subscribe(f: () => void) { this.subs.add(f); return () => { this.subs.delete(f); }; }
  private emit() { for (const f of this.subs) f(); }

  private tick() {
    cancelAnimationFrame(this.raf);
    const step = () => {
      if (this.playing && this.loop && this.t >= this.loop.to) return this.cycleAndResume();
      this.emit();
      if (this.playing) this.raf = requestAnimationFrame(step);
    };
    step();
  }

  private cycleAndResume() {
    this.cycle();
    if (this.playing) this.raf = requestAnimationFrame(() => this.tick());
  }

  destroy() {
    this.loop = null;
    cancelAnimationFrame(this.raf);
    this.clearRequest();
    for (const el of this.els.values()) el.pause();
    this.els.clear();
    this.subs.clear();
  }
}
