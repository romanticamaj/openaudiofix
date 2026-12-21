import { act, fireEvent, render, screen, within } from "@testing-library/react";
import { useState } from "react";
import type { Project } from "../../api";
import type { View } from "../../timelineMath";
import { FixList } from "./FixList";
import { useResultsTransport } from "./useResultsTransport";
import { Workspace } from "./Workspace";

class FakeAudio {
  currentTime = 0; paused = true; preload = ""; src = "";
  play() { this.paused = false; return Promise.resolve(); }
  pause() { this.paused = true; }
  addEventListener() {}
}

const FIXES = [
  { module: "glitch", kind: "seam", channel: -1, start: 48000 * 5, end: 48000 * 5 + 100, seconds: 5 },
  { module: "declip", kind: "clip+", channel: 0, start: 48000 * 9, end: 48000 * 9 + 6, seconds: 9 },
];

const project = {
  id: "p1", name: "a.wav", state: "done", sr: 48000, channels: 1, duration_s: 20, modules: ["glitch", "declip"],
  result: {
    preview_gain_db: -3.2, export_gain_db: -3.2, byte_exact_possible: false, counts: { glitch: 1, declip: 1 }, notes: {},
    sources: [{ id: "original" }, { id: "s0", module: "glitch" }, { id: "s1", module: "declip" }],
    diffs: [{ id: "d_chain", gain_db: 20 }, { id: "d0", module: "glitch", gain_db: 25 }, { id: "d1", module: "declip", gain_db: 22 }],
  },
} as unknown as Project;
const cleanedProject = { ...project, result: { ...project.result!, cleaned: true } } as Project;

let fixes: unknown[] = FIXES;
let made: FakeAudio[] = [];

beforeEach(() => {
  made = [];
  fixes = FIXES;
  (globalThis as any).Audio = class extends FakeAudio { constructor() { super(); made.push(this); } };
  globalThis.fetch = vi.fn(async (url: string) => {
    if (url.endsWith("/fixes")) return new Response(JSON.stringify({ fixes }));
    return new Response(JSON.stringify({ peaks: [] }));
  }) as any;
});

const audio = (end: string) => made.filter((a) => a.src.endsWith(end)).at(-1)!;

function Harness({ project: p }: { project: Project }) {
  const [selected, setSelected] = useState<number | null>(null);
  const rt = useResultsTransport(p, setSelected);
  const [view, setView] = useState<View>({ t0: 0, t1: p.duration_s ?? 0 });
  return (
    <>
      <button type="button">Top bar action</button>
      <Workspace project={p} rt={rt} view={view} onView={setView} />
      <FixList fixes={rt.fixes} selected={selected != null ? rt.points[selected] ?? null : null} sr={p.sr ?? 48000}
               duration={p.duration_s ?? 0} onPick={(s, row) => { rt.tp.seekToFix(s); setSelected(rt.points.indexOf(row)); }} />
    </>
  );
}

const seg = (name: string) => screen.getByRole("button", { name }) as HTMLButtonElement;

test("three plain buttons, keys 1/2/3, a caption that says what is playing, and the level notes", async () => {
  render(<Harness project={project} />);
  await screen.findByText("Segment 0 / 2");
  const caption = () => screen.getByTestId("listen-caption").textContent;
  expect(seg("Processed").getAttribute("aria-pressed")).toBe("true");
  expect(seg("Processed").querySelector(".kbd")?.textContent).toBe("2");
  expect(caption()).toBe("Playing the processed result.");
  fireEvent.keyDown(document, { key: "1" });
  expect(seg("Original").getAttribute("aria-pressed")).toBe("true");
  expect(caption()).toBe("Playing the original.");
  expect(screen.queryByRole("group", { name: /Up to|Difference by step/ })).toBeNull(); // no step row on Original
  fireEvent.keyDown(document, { key: "3" });
  expect(seg("Difference").getAttribute("aria-pressed")).toBe("true");
  expect(caption()).toBe("Original minus processed audio. Preview gain +20.0 dB. Watch your volume.");
  fireEvent.keyDown(document, { key: "2" });
  expect(seg("Processed").getAttribute("aria-pressed")).toBe("true");
  expect(screen.getByText(/plays 3.2 dB quieter/)).toBeTruthy();
});

test("the step row: the result after a step, or what one step removed; each button remembers its step", async () => {
  render(<Harness project={project} />);
  await screen.findByText("Segment 0 / 2");
  const caption = () => screen.getByTestId("listen-caption").textContent;
  const upTo = within(screen.getByRole("group", { name: "Up to" }));
  expect(upTo.getAllByRole("button").map((b) => b.textContent)).toEqual(["Glitch repair", "Declip"]); // no duplicate "All steps"
  expect(upTo.getByRole("button", { name: "Declip" }).getAttribute("aria-pressed")).toBe("true");
  await act(async () => { fireEvent.click(upTo.getByRole("button", { name: "Glitch repair" })); });
  expect(seg("Processed").getAttribute("aria-pressed")).toBe("true"); // still the Processed button
  expect(caption()).toBe("Playing the audio after Glitch repair, before the later steps.");
  expect(audio("/s0.webm").currentTime).toBe(0);
  await act(async () => { fireEvent.keyDown(document, { key: "3" }); });
  const removed = within(screen.getByRole("group", { name: "Difference by step" }));
  expect(removed.getAllByRole("button").map((b) => b.textContent)).toEqual(["All steps", "Glitch repair", "Declip"]);
  await act(async () => { fireEvent.click(removed.getByRole("button", { name: "Declip" })); });
  expect(caption()).toBe("Input minus output of Declip. Preview gain +22.0 dB. Watch your volume.");
  await act(async () => { fireEvent.keyDown(document, { key: "2" }); }); // back to the step chosen for Processed
  expect(caption()).toBe("Playing the audio after Glitch repair, before the later steps.");
  await act(async () => { fireEvent.keyDown(document, { key: "3" }); }); // and to the step chosen for Difference
  expect(caption()).toMatch(/output of Declip/);
});

test("keys 3 and 2 switch the playing audio element and keep the position; space toggles from workspace buttons", async () => {
  render(<Harness project={project} />);
  await screen.findByText("Segment 0 / 2");
  const fin = audio("/s1.webm"), diff = audio("/d_chain.webm");
  fireEvent.keyDown(document, { key: " " });
  expect(fin.paused).toBe(false);
  expect(screen.getByRole("button", { name: "Pause" })).toBeTruthy();
  fin.currentTime = 7;
  fireEvent.keyDown(document, { key: "3" });
  expect(fin.paused).toBe(true);
  expect(diff.paused).toBe(false);
  expect(diff.currentTime).toBe(7);
  fireEvent.keyDown(document, { key: "2" });
  expect(diff.paused).toBe(true);
  expect(fin.paused).toBe(false);
  expect(fireEvent.keyDown(seg("Original"), { key: " " })).toBe(false); // a workspace button: Space plays/pauses
  expect(fireEvent.keyUp(seg("Original"), { key: " " })).toBe(false); // ...and its own keyup activation is suppressed
  expect(fin.paused).toBe(true);
  expect(seg("Processed").getAttribute("aria-pressed")).toBe("true");
  fireEvent.keyDown(document.body, { key: " " });
  expect(fin.paused).toBe(false);
  fireEvent.keyDown(screen.getByRole("button", { name: "Pause" }), { key: " " }); // the transport bar's own button
  expect(fin.paused).toBe(true);
  expect(screen.getByRole("button", { name: "Play" })).toBeTruthy();
});

test("Space after clicking a fix row toggles playback", async () => {
  render(<Harness project={project} />);
  await screen.findByText("Segment 0 / 2");
  const row = screen.getAllByRole("button").find((b) => b.classList.contains("fx-row"))!;
  row.focus();
  fireEvent.click(row);
  expect(row.getAttribute("aria-current")).toBe("true");
  const fin = audio("/s1.webm");
  expect(fireEvent.keyDown(row, { key: " " })).toBe(false);
  expect(fin.paused).toBe(false);
  expect(fireEvent.keyDown(row, { key: " " })).toBe(false);
  expect(fin.paused).toBe(true);
});

test("Space on a button outside the workspace keeps its native behaviour", async () => {
  render(<Harness project={project} />);
  await screen.findByText("Segment 0 / 2");
  const outside = screen.getByRole("button", { name: "Top bar action" });
  outside.focus();
  expect(fireEvent.keyDown(outside, { key: " " })).toBe(true);
  expect(fireEvent.keyUp(outside, { key: " " })).toBe(true);
  expect(audio("/s1.webm").paused).toBe(true);
  expect(screen.getByRole("button", { name: "Play" })).toBeTruthy();
});

test("arrow keys and the Previous/Next buttons step through fixes and move the selection", async () => {
  render(<Harness project={project} />);
  await screen.findByText("Segment 0 / 2");
  const counter = screen.getByTestId("fix-counter");
  const selectedRow = () => document.querySelector('.fx-row[aria-current="true"]')?.textContent ?? "";
  fireEvent.keyDown(document, { key: "ArrowRight" });
  expect(counter.textContent).toBe("Segment 1 / 2");
  expect(selectedRow()).toMatch(/0:05\.0/);
  fireEvent.keyDown(document, { key: "ArrowRight" });
  expect(counter.textContent).toBe("Segment 2 / 2");
  expect(selectedRow()).toMatch(/0:09\.0/);
  fireEvent.keyDown(document, { key: "ArrowLeft" });
  expect(counter.textContent).toBe("Segment 1 / 2");
  expect(selectedRow()).toMatch(/0:05\.0/);
  fireEvent.click(screen.getByRole("button", { name: "Next" }));
  expect(counter.textContent).toBe("Segment 2 / 2");
  expect(selectedRow()).toMatch(/0:09\.0/);
  fireEvent.click(screen.getByRole("button", { name: "Previous" }));
  expect(counter.textContent).toBe("Segment 1 / 2");
  expect(screen.getByText(/0:04\.0 \/ 0:20\.0/)).toBeTruthy();
});

test("a whole-file denoise fix is not counted and shows as one row; clicking a fix jumps 1 s before", async () => {
  fixes = [
    { module: "denoise", kind: "denoise", channel: -1, start: 0, end: 48000 * 20, seconds: 0 },
    { module: "glitch", kind: "seam", channel: -1, start: 48000 * 5, end: 48000 * 5 + 100, seconds: 5 },
  ];
  const withDenoise = {
    ...project, modules: ["glitch", "denoise"],
    result: { ...project.result!, sources: [{ id: "original" }, { id: "s0", module: "glitch" }, { id: "s1", module: "denoise" }] },
  } as Project;
  render(<Harness project={withDenoise} />);
  await screen.findByText("Segment 0 / 1");
  expect(screen.getAllByText(/Whole file/).length).toBe(1);
  fireEvent.click(screen.getByRole("button", { name: /0:05\.0/ }));
  expect(screen.getByText(/0:04\.0 \/ 0:20\.0/)).toBeTruthy();
  expect(document.querySelector('.fx-row[aria-current="true"]')?.textContent).toMatch(/0:05\.0/);
});

test("a step that removed nothing has no button; none left, no row", async () => {
  const { unmount } = render(<Harness project={{ ...project, result: { ...project.result!,
    diffs: [{ id: "d_chain", gain_db: 20 }, { id: "d0", module: "glitch", gain_db: null }, { id: "d1", module: "declip", gain_db: 22 }] } } as Project} />);
  await screen.findByText("Segment 0 / 2");
  await act(async () => { fireEvent.keyDown(document, { key: "3" }); });
  expect(within(screen.getByRole("group", { name: "Difference by step" })).getAllByRole("button").map((b) => b.textContent)).toEqual(["All steps", "Declip"]);
  unmount();
  render(<Harness project={{ ...project, result: { ...project.result!, diffs: [{ id: "d_chain", gain_db: 20 }] } } as Project} />);
  await screen.findByText("Segment 0 / 2");
  await act(async () => { fireEvent.keyDown(document, { key: "3" }); });
  expect(screen.queryByRole("group", { name: "Difference by step" })).toBeNull();
});

test("after cleanup only original, final and the chain difference remain", async () => {
  render(<Harness project={cleanedProject} />);
  await screen.findByText("Segment 0 / 2");
  expect(screen.queryByRole("group", { name: "Up to" })).toBeNull();
  expect(seg("Processed")).toBeTruthy();
  await act(async () => { fireEvent.keyDown(document, { key: "3" }); });
  expect(screen.queryByRole("group", { name: "Difference by step" })).toBeNull();
  expect(screen.getByText(/Intermediate files were removed/)).toBeTruthy();
});

test("cleanup flipping the project keeps the page live: arrow keys still update the counter", async () => {
  const view = render(<Harness project={project} />);
  await screen.findByText("Segment 0 / 2");
  view.rerender(<Harness project={cleanedProject} />);
  await screen.findByText(/Intermediate files were removed/);
  await screen.findByText("Segment 0 / 2");
  fireEvent.keyDown(document, { key: "ArrowRight" });
  expect(screen.getByTestId("fix-counter").textContent).toBe("Segment 1 / 2");
});

test("keys are ignored inside text fields and contenteditable", async () => {
  render(<><Harness project={project} /><input aria-label="t" /><div contentEditable data-testid="ce" /></>);
  await screen.findByText("Segment 0 / 2");
  fireEvent.keyDown(screen.getByLabelText("t"), { key: "1" });
  fireEvent.keyDown(screen.getByTestId("ce"), { key: "1" });
  fireEvent.keyDown(screen.getByTestId("ce"), { key: " " });
  expect(seg("Processed").getAttribute("aria-pressed")).toBe("true");
  expect(audio("/s1.webm").paused).toBe(true);
});

test("Zoom to fit resets the view", async () => {
  const onView = vi.fn();
  function Z() {
    const rt = useResultsTransport(project);
    return <Workspace project={project} rt={rt} view={{ t0: 3, t1: 5 }} onView={onView} />;
  }
  render(<Z />);
  await screen.findByText("Segment 0 / 2");
  fireEvent.click(screen.getByRole("button", { name: "Show all" }));
  expect(onView).toHaveBeenCalledWith({ t0: 0, t1: 20 });
});

test("difference captions report negative gain as attenuation and omit zero", async () => {
  render(<Harness project={{ ...project, result: { ...project.result!, diffs: [
    { id: "d_chain", gain_db: -2.35 }, { id: "d0", module: "glitch", gain_db: 0 },
  ] } }} />);
  await screen.findByText("Segment 0 / 2");
  await act(async () => { fireEvent.keyDown(document, { key: "3" }); });
  expect(screen.getByTestId("listen-caption").textContent).toContain("−2.4 dB");
  await act(async () => { fireEvent.click(within(screen.getByRole("group", { name: "Difference by step" })).getByText("Glitch repair")); });
  expect(screen.getByTestId("listen-caption").textContent).not.toContain("dB");
});

test("short comparisons buffer before a switch while long projects only request metadata", async () => {
  const { unmount } = render(<Harness project={project} />);
  await screen.findByText("Segment 0 / 2");
  expect(audio("/d_chain.webm").preload).toBe("auto");
  unmount();
  render(<Harness project={{ ...project, duration_s: 3600 }} />);
  await screen.findByText("Segment 0 / 2");
  expect(audio("/d_chain.webm").preload).toBe("metadata");
});

test("lossless compare loads three equal-gain clips for the loop and switches them without restarting", async () => {
  const sources: any[] = [], gains: any[] = [], contexts: any[] = [];
  (globalThis as any).AudioContext = class {
    currentTime = 2; destination = {}; options: unknown; close = vi.fn(async () => {});
    constructor(options: unknown) { this.options = options; contexts.push(this); }
    decodeAudioData = async (d: ArrayBuffer) => ({ bytes: d.byteLength });
    resume = async () => {};
    createBufferSource() {
      const node = { buffer: null, loop: false, connect: (x: unknown) => x, start: vi.fn(), stop: vi.fn() };
      sources.push(node);
      return node;
    }
    createGain() {
      const gain = { value: 1, cancelScheduledValues: vi.fn(), setValueAtTime: vi.fn(),
        linearRampToValueAtTime(v: number) { this.value = v; } };
      const node = { gain, connect: (x: unknown) => x };
      gains.push(node);
      return node;
    }
  };
  const asked: string[] = [];
  const plain = globalThis.fetch;
  globalThis.fetch = vi.fn(async (url: string) => {
    if (!url.includes("/clip.wav")) return plain(url);
    asked.push(url);
    return new Response(new ArrayBuffer(2000));
  }) as any;
  render(<Harness project={project} />);
  await screen.findByText("Segment 0 / 2");
  expect(screen.queryByText("Compare this section losslessly")).toBeNull();
  fireEvent.click(screen.getByRole("button", { name: /^Loop section/ }));
  const range = screen.getByTestId("loop-range").textContent!;
  fireEvent.click(await screen.findByRole("button", { name: "Compare this section losslessly" }));
  const status = await screen.findByText(/held in memory, nothing written to disk/);
  expect(status.textContent).toContain(range);
  expect(status.textContent).toContain("5.9 KB");
  expect(asked.map((u) => new URL(u, "http://x").searchParams.get("src"))).toEqual(["original", "final", "d_chain"]);
  const windows = asked.map((u) => u.replace(/src=\w+/, ""));
  expect(new Set(windows).size).toBe(1);
  expect(contexts[0].options).toEqual({ sampleRate: 48000 });
  // All three start at the same context time and loop; only the chosen one is audible.
  expect(sources).toHaveLength(3);
  expect(sources.every((n) => n.loop && n.start.mock.calls[0][0] === 2.05)).toBe(true);
  expect(gains.map((g) => g.gain.value)).toEqual([0, 1, 0]);
  fireEvent.click(within(screen.getByRole("group", { name: "Compare this section losslessly" })).getByRole("button", { name: "Difference" }));
  expect(gains.map((g) => g.gain.value)).toEqual([0, 0, 1]);
  expect(sources.every((n) => n.start.mock.calls.length === 1 && !n.stop.mock.calls.length)).toBe(true);
  expect(screen.getByRole("link", { name: "Download this section (WAV)" }).getAttribute("href")).toContain("src=d_chain");
  // Leaving the loop ends the session and releases the audio.
  fireEvent.click(screen.getByRole("button", { name: /^Loop section/ }));
  expect(screen.queryByText(/held in memory/)).toBeNull();
  expect(sources.every((n) => n.stop.mock.calls.length === 1)).toBe(true);
  expect(contexts[0].close).toHaveBeenCalledTimes(1);
  delete (globalThis as any).AudioContext;
});
