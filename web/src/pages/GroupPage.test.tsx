import { render, screen, fireEvent, waitFor, within, cleanup } from "@testing-library/react";
import { controlsFor, mixApi, type PanelState } from "../mixApi";
import * as apiMod from "../api";
import { ApiError, type GroupDetail, type Project } from "../api";
import { ToastProvider } from "../components/ui/Toast";
import { GroupPage, mergedProject } from "./GroupPage";

const clean = { module: "glitch", detected: false, count: 0, summary: {} };
const mk = (o: Partial<Project> = {}): Project => ({
  id: "t1", name: "host.wav", created: 1760000000, state: "ready", sr: 48000, channels: 1, duration_s: 600,
  codec: "pcm_s24le", lossy: false, has_video: false, streams: null, modules: null, result: null, error: null,
  size_bytes: 2048, jobs: [], group_id: "g1", track: 0, samples: 28800000,
  scan: { glitch: clean, declip: { module: "declip", detected: false, count: 0, summary: {} } }, ...o,
} as Project);
const two = () => [
  mk(),
  mk({ id: "t2", name: "guest.wav", track: 1,
       scan: { glitch: { module: "glitch", detected: true, count: 4, summary: {} }, declip: { module: "declip", detected: false, count: 0, summary: {} } } }),
];
const grp = (tracks: Project[], checks = { length_spread_s: 0, sample_rates: [48000] }): GroupDetail =>
  ({ id: "g1", name: "Ep 12", created: 1760000000, tracks, checks });
const modules = { modules: [
  { id: "glitch", name: "Glitch", device: "cpu", state: "installed", step: null, detail: {} },
  { id: "declip", name: "Declip", device: "cpu", state: "installed", step: null, detail: {} },
] };

let current: GroupDetail;
const renderPage = () => render(<ToastProvider><GroupPage id="g1" /></ToastProvider>);
const bar = () => within(screen.getByRole("banner"));
const sw = (name: RegExp) => screen.getByRole("switch", { name }) as HTMLInputElement;
const done = (o: Partial<Project> = {}) => ({
  state: "done", modules: ["glitch"], params: {},
  result: { preview_gain_db: 0, export_gain_db: 0, counts: { glitch: 2 }, notes: {}, byte_exact_possible: true, sources: [], diffs: [] },
  ...o,
}) as Partial<Project>;

beforeEach(() => {
  location.hash = "#/g/g1";
  current = grp(two());
  globalThis.fetch = vi.fn(async () => new Response("{}", { status: 404 })) as any;
  vi.spyOn(apiMod.api, "group").mockImplementation(async () => structuredClone(current));
  vi.spyOn(apiMod.api, "modules").mockImplementation(async () => structuredClone(modules) as any);
  vi.spyOn(apiMod.api, "runGroup").mockImplementation(async () => {
    current = grp(current.tracks.map((p) => ({ ...p, state: "processing", modules: ["glitch"] })));
    return current;
  });
  vi.spyOn(apiMod.api, "cancelGroup").mockImplementation(async () => current);
  vi.spyOn(apiMod.api, "retryGroup").mockImplementation(async () => current);
  vi.spyOn(apiMod.api, "chooseStream").mockImplementation(async () => current.tracks[0]);
  vi.spyOn(apiMod.api, "settings").mockResolvedValue({ export_dir: "D:/out" } as any);
});
afterEach(() => { cleanup(); vi.restoreAllMocks(); });

test("ready: one choice for all tracks, on when any track found it, Start all runs the group", async () => {
  renderPage();
  expect(await screen.findByText("host.wav")).toBeTruthy();
  await waitFor(() => expect(sw(/Glitch repair/).checked).toBe(true)); // only the guest track found glitches
  expect(sw(/Declip/).checked).toBe(false);
  expect(screen.getByText("Detected on 1 of 2 tracks")).toBeTruthy();
  const cards = screen.getAllByRole("listitem").filter((li) => li.classList.contains("track-card"));
  expect(cards.map((c) => c.querySelector(".track-name")?.textContent)).toEqual(["host.wav", "guest.wav"]);
  expect(within(cards[0]).getByText("No problems found")).toBeTruthy();
  expect(within(cards[1]).getByText(/Glitch repair: 4/)).toBeTruthy();
  fireEvent.click(bar().getByRole("button", { name: "Start all" }));
  await waitFor(() => expect(apiMod.api.runGroup).toHaveBeenCalledWith("g1", ["glitch"], {}));
  expect(await bar().findByRole("button", { name: "Cancel all" })).toBeTruthy();
});

test("batch findings count files with a scan, independently from event counts", async () => {
  current = { ...grp(two()), kind: "batch" };
  renderPage();
  expect(await screen.findByText("Detected in 1 of 2 files")).toBeTruthy();
  expect(screen.queryByText(/Detected on .* tracks/)).toBeNull();
});

test("lengths and sample rates that differ are mentioned, calmly", async () => {
  current = grp(two(), { length_spread_s: 2.4, sample_rates: [44100, 48000] });
  renderPage();
  expect(await screen.findByText(/up to 2.4 s apart/)).toBeTruthy();
  expect(screen.getByText(/different sample rates/)).toBeTruthy();
});

test("a track waiting for its audio stream is chosen inside its card", async () => {
  const [a, b] = two();
  current = grp([{ ...a, state: "needs_stream", sr: null, streams: [{ index: 0, codec: "aac", sr: 48000, channels: 2 }, { index: 1, codec: "aac", sr: 48000, channels: 1 }] }, b]);
  renderPage();
  await screen.findByText("host.wav");
  expect(bar().getByText("Choose a track")).toBeTruthy(); // the group's badge: the person has to act
  expect(bar().queryByRole("button", { name: "Start all" })).toBeNull();
  const card = screen.getByText("host.wav").closest("li") as HTMLElement;
  fireEvent.click(within(card).getAllByRole("radio")[1]);
  fireEvent.click(within(card).getByRole("button", { name: "Use this track" }));
  await waitFor(() => expect(apiMod.api.chooseStream).toHaveBeenCalledWith("t1", 1));
});

test("done: a track with its own settings is marked, and starting again asks first", async () => {
  const [a, b] = two();
  current = grp([{ ...a, ...done() }, { ...b, ...done({ modules: ["glitch", "declip"] }) }, { ...b, id: "t3", name: "co.wav", track: 2, ...done() }]);
  renderPage();
  const card = (await screen.findByText("guest.wav")).closest("li") as HTMLElement;
  expect(within(card).getByText("Own settings")).toBeTruthy();
  expect(within(screen.getByText("host.wav").closest("li") as HTMLElement).queryByText("Own settings")).toBeNull();
  fireEvent.click(bar().getByRole("button", { name: "Reprocess" }));
  fireEvent.click(await bar().findByRole("button", { name: "Start all" }));
  expect(await screen.findByText(/Every track will be processed again/)).toBeTruthy();
  expect(apiMod.api.runGroup).not.toHaveBeenCalled();
  fireEvent.click(screen.getByRole("button", { name: "Start" }));
  await waitFor(() => expect(apiMod.api.runGroup).toHaveBeenCalled());
});

test("failed tracks: Retry failed tracks", async () => {
  const [a, b] = two();
  current = grp([{ ...a, state: "failed", error: { code: "internal_error", message: "boom" } }, { ...b, ...done() }]);
  renderPage();
  expect(await screen.findByText("boom")).toBeTruthy();
  fireEvent.click(bar().getByRole("button", { name: "Retry failed tracks" }));
  await waitFor(() => expect(apiMod.api.retryGroup).toHaveBeenCalledWith("g1"));
});

test("busy: Cancel all", async () => {
  current = grp(two().map((p) => ({ ...p, state: "processing", modules: ["glitch"] })));
  renderPage();
  await screen.findByText("host.wav");
  fireEvent.click(bar().getByRole("button", { name: "Cancel all" }));
  await waitFor(() => expect(apiMod.api.cancelGroup).toHaveBeenCalledWith("g1"));
});

test("export all: one call for the group; files per track, each track's own level change, one zip", async () => {
  const [a, b] = two();
  current = grp([{ ...a, ...done() }, { ...b, ...done() }]);
  vi.spyOn(apiMod.api, "exportGroup").mockResolvedValue({
    tracks: [
      { id: "t1", track: 0, name: "host.wav", files: [{ kind: "repaired", name: "host_afix.wav", url: "/u1" }], gain_db: -1.2, subtype: "PCM_24", byte_exact: false },
      { id: "t2", track: 1, name: "guest.wav", files: [{ kind: "repaired", name: "guest_afix.wav", url: "/u2" }], gain_db: 0, subtype: "PCM_24", byte_exact: false },
    ],
    float: false, zip_url: "/zip", can_open_folder: false, folder: "D:/out/Ep 12", target: "D:/out/Ep 12",
    saved: ["a", "b"], save_error: null,
  });
  renderPage();
  await screen.findByText("host.wav");
  fireEvent.click(bar().getByRole("button", { name: "Export all" }));
  const dlg = within(await screen.findByRole("dialog", { name: "Export all tracks" }));
  expect(await dlg.findByText("D:/out › Ep 12")).toBeTruthy();
  fireEvent.click(dlg.getByRole("button", { name: "Export all" }));
  await waitFor(() => expect(apiMod.api.exportGroup).toHaveBeenCalledWith("g1", false, false));
  expect(await dlg.findByText("host_afix.wav")).toBeTruthy();
  expect(dlg.getByText("guest_afix.wav")).toBeTruthy();
  expect(dlg.getAllByRole("list", { name: "Main audio" })).toHaveLength(2);
  expect(dlg.getAllByText(/lowered 1.2 dB/)).toHaveLength(1); // only the track that needed it
  expect(dlg.getByText("guest_afix.wav").closest(".exm-track")!.textContent).not.toMatch(/lowered/);
  expect(dlg.getByRole("link", { name: "Download all (zip)" }).getAttribute("href")).toBe("/zip");
});

test("a deleted group says so", async () => {
  vi.mocked(apiMod.api.group).mockRejectedValue(new ApiError(404, "group_not_found", ""));
  renderPage();
  expect(await screen.findByText("This multitrack project doesn't exist any more.")).toBeTruthy();
});

test("mergedProject: any track's finding counts, counts add up, the noisiest floor speaks for the set", () => {
  const n = (db: number) => ({ module: "denoise", detected: true, count: 0, summary: { noise_floor_dbfs: db } });
  const m = mergedProject([
    mk({ scan: { glitch: clean, denoise: n(-60) } }),
    mk({ scan: { glitch: { ...clean, detected: true, count: 2 }, denoise: n(-48) } }),
    mk({ scan: { glitch: { ...clean, detected: true, count: 1 }, denoise: n(-55) } }),
  ]);
  expect(m.scan!.glitch).toMatchObject({ detected: true, count: 3 });
  expect(m.scan!.denoise.summary.noise_floor_dbfs).toBe(-48);
});

test("independent batches start pending files without replacing completed versions", async () => {
  const [a, b] = two();
  current = { ...grp([{ ...a, ...done() }, b], { length_spread_s: 11, sample_rates: [44100, 48000] }), kind: "batch" };
  const pending = vi.spyOn(apiMod.api, "runPending").mockResolvedValue(current);
  renderPage();
  expect(await screen.findByText("1 / 2 files completed")).toBeTruthy();
  expect(screen.queryByText("Sync and mix")).toBeNull();
  expect(screen.queryByText(/different sample rates/)).toBeNull();
  await waitFor(() => expect(sw(/Glitch repair/).checked).toBe(true));
  expect(screen.getByRole("link", { name: "Download summary and errors" }).getAttribute("href")).toBe("/api/groups/g1/summary.json");
  expect(screen.getByRole("button", { name: "Export completed files" })).toBeTruthy();
  fireEvent.click(bar().getByRole("button", { name: "Start pending files" }));
  await waitFor(() => expect(pending).toHaveBeenCalledWith("g1", ["glitch"], {}));
  expect(apiMod.api.runGroup).not.toHaveBeenCalled();
});

test("retry and partial export are both offered for a batch with one failure", async () => {
  const [a, b] = two();
  current = { ...grp([{ ...a, ...done() }, { ...b, state: "failed", modules: ["glitch"] }]), kind: "batch" };
  renderPage();
  expect(await screen.findByRole("button", { name: "Export completed files" })).toBeTruthy();
  fireEvent.click(screen.getByRole("button", { name: "Retry failed or cancelled files" }));
  await waitFor(() => expect(apiMod.api.retryGroup).toHaveBeenCalledWith("g1"));
});

const mixerState = (): PanelState => ({ settings: null, render: null, previous: null, analysis: null });
async function mixer(state = mixerState()) {
  const load = vi.spyOn(mixApi, "load").mockResolvedValue(state);
  vi.spyOn(mixApi, "waveforms").mockResolvedValue({ tracks: [] });
  renderPage();
  const summary = await screen.findByText("Sync and mix");
  expect(load).not.toHaveBeenCalled();
  fireEvent.click(summary);
  return within(await screen.findByRole("group", { name: "guest.wav" }));
}

test("an ambiguous recording keeps manually set timing and cannot apply a false result", async () => {
  vi.spyOn(mixApi, "analyze").mockResolvedValue({ search_s: 30, tracks: [
    { id: "t1", status: "reference", offset_s: 0, drift_ppm: 0, correlation: 1, anchors: [], inverted: false },
    { id: "t2", status: "unknown", offset_s: null, drift_ppm: null, correlation: null, anchors: [], inverted: false },
  ] });
  const save = vi.spyOn(mixApi, "save").mockResolvedValue(controlsFor(current));
  const guest = await mixer();
  fireEvent.change(guest.getByLabelText("Offset (ms)"), { target: { value: "-41.25" } });
  fireEvent.click(screen.getByText("Check sync"));
  expect(await guest.findByText(/No distinct shared sound/)).toBeTruthy();
  expect(screen.getByText("Apply estimates").hasAttribute("disabled")).toBe(true);
  fireEvent.click(screen.getByText("Save controls"));
  await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
  expect(save.mock.calls[0][1].tracks[1].offset_s).toBe(-.04125);
});

test("a saved mix that has lost its processed input reopens with the original and all-muted controls block playback and export", async () => {
  const settings = controlsFor(current);
  settings.source = "processed";
  settings.tracks[1].gain_db = -5;
  const guest = await mixer({ ...mixerState(), settings });
  expect((screen.getByLabelText("Use audio from") as HTMLSelectElement).value).toBe("original");
  expect((guest.getByLabelText("Gain (dB)") as HTMLInputElement).value).toBe("-5");
  for (const button of screen.getAllByText("Mute")) fireEvent.click(button);
  expect(screen.getByText(/Unmute a microphone/)).toBeTruthy();
  for (const text of ["Save controls", "Preview mix", "Export mix and stems"]) {
    expect(screen.getByText(text).hasAttribute("disabled")).toBe(true);
  }
  fireEvent.click(guest.getByText("Mute"));
  expect(screen.getByText("Preview mix").hasAttribute("disabled")).toBe(false);
});

test("a running mix can be cancelled independently and stale previous files are hidden", async () => {
  const job = { id: "running", state: "processing", settings: controlsFor(current), created: 0, pct: 12, stale: false, files: [] };
  const cancel = vi.spyOn(mixApi, "cancel").mockResolvedValue({ ...job, state: "cancelled" });
  await mixer({ ...mixerState(), render: job, previous: {
    ...job, id: "earlier", state: "done", stale: true, files: [{ name: "mix.wav", url: "/wrong" }],
  } });
  expect(screen.queryByText("mix.wav")).toBeNull();
  expect(screen.getByText(/The tracks or their repairs have changed/)).toBeTruthy();
  expect(screen.getByText("Export mix and stems").hasAttribute("disabled")).toBe(true);
  vi.mocked(mixApi.load).mockResolvedValue({ ...mixerState(), render: { ...job, state: "cancelled" } });
  fireEvent.click(screen.getByText("Cancel mix"));
  expect(await screen.findByText("Mix cancelled")).toBeTruthy();
  expect(cancel).toHaveBeenCalledWith("g1", "running");
  expect(apiMod.api.cancelGroup).not.toHaveBeenCalled();
});

test("marker links follow each completed mix, with an explicit empty state", async () => {
  current = grp(two().map((p) => ({ ...p, ...done() })));
  const job = { id: "latest", state: "done", settings: controlsFor(current), created: 0, pct: 100,
    stale: false, files: [], frames: 48000, rate: 48000, gain_db: 0 };
  const url = "/api/groups/g1/mix/older/markers.csv";
  await mixer({ ...mixerState(), render: { ...job, markers: { count: 0, url: null } },
    previous: { ...job, id: "older", markers: { count: 7, url } } });
  expect(await screen.findByText("No repair markers in this mix.")).toBeTruthy();
  const download = screen.getByRole("link", { name: "Repair markers (CSV, 7)" });
  expect(download.getAttribute("href")).toBe(url);
  expect(download.hasAttribute("download")).toBe(true);
});

test("stale and original mixes do not offer repair markers", async () => {
  const job = { id: "latest", state: "done", settings: controlsFor(current), created: 0, pct: 100,
    stale: false, files: [], frames: 48000, rate: 48000, gain_db: 0 };
  await mixer({ ...mixerState(), render: job, previous: {
    ...job, id: "earlier", stale: true, markers: { count: 3, url: "/wrong" },
  } });
  expect(screen.getByText(/The tracks or their repairs have changed/)).toBeTruthy();
  expect(screen.queryByText(/repair markers/i)).toBeNull();
});

test("one track too short for hum cannot hide a detection on another", () => {
  const short = mk({ scan: { hum: { module: "hum", detected: false, count: 0, summary: { min_duration_s: 1.5 } } } });
  const full = mk({ scan: { hum: { module: "hum", detected: true, count: 1, summary: { mains_hz: 60 } } } });
  for (const pair of [[short, full], [full, short]]) {
    const entry = mergedProject(pair).scan!.hum;
    expect(entry.detected).toBe(true);
    expect(entry.summary.min_duration_s).toBeUndefined();
    expect(entry.summary.mains_hz).toBe(60);
  }
});

test("manual offset edits retain the draft, then use the applied timing through save", async () => {
  const save = vi.spyOn(mixApi, "save").mockResolvedValue(controlsFor(current));
  const guest = await mixer({ ...mixerState(), analysis: { search_s: 30, tracks: [
    { id: "t1", status: "reference", offset_s: 0, drift_ppm: 0, correlation: 1, anchors: [], inverted: false },
    { id: "t2", status: "matched", offset_s: -.12, drift_ppm: 118, correlation: .95, inverted: false,
      anchors: [{ time_s: 2, offset_s: -.12, correlation: .95 }, { time_s: 6, offset_s: -.1195, correlation: .93 }] },
  ] } });
  const offset = guest.getByLabelText("Offset (ms)") as HTMLInputElement;
  fireEvent.focus(offset);
  fireEvent.change(offset, { target: { value: "-41.250068" } });
  expect(offset.value).toBe("-41.250068");
  fireEvent.blur(offset);
  expect(offset.value).toBe("-41.2501");
  fireEvent.focus(offset);
  fireEvent.change(offset, { target: { value: "500000" } });
  expect(offset.getAttribute("aria-invalid")).toBe("true");
  fireEvent.blur(offset);
  expect(offset.value).toBe("-41.2501");
  fireEvent.click(screen.getByText("Apply estimates"));
  expect(offset.value).toBe("-120");
  expect((guest.getByLabelText("Drift (ppm)") as HTMLInputElement).value).toBe("118");
  fireEvent.click(screen.getByText("Save controls"));
  await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
  expect(save.mock.calls[0][1].tracks[1]).toMatchObject({ offset_s: -.12, drift_ppm: 118 });
});

const gb = 1e9;
const sizes = (free: number) => ({ frames: 48000, duration_s: 1, free_bytes: free,
  full: { need_bytes: 22 * gb, download_bytes: 7.6 * gb }, mix_only: { need_bytes: 4.6 * gb, download_bytes: 2.1 * gb } });

test("export shows both sizes, blocks an option that does not fit and can export the mix alone", async () => {
  const estimate = vi.spyOn(mixApi, "estimate").mockResolvedValue(sizes(10 * gb));
  const job = { id: "m1", state: "processing", settings: controlsFor(current), created: 0, pct: 0, stale: false, files: [] };
  const render = vi.spyOn(mixApi, "render").mockResolvedValue(job);
  await mixer();
  expect(await screen.findByText(/about 7.6 GB, needs 22.0 GB while exporting/)).toBeTruthy();
  expect(screen.getByText(/about 2.1 GB, needs 4.6 GB while exporting/)).toBeTruthy();
  expect(estimate).toHaveBeenCalledTimes(1);
  expect(screen.getByRole("alert").textContent).toMatch(/Only 10.0 GB free/);
  expect(screen.getByText("Export mix and stems").hasAttribute("disabled")).toBe(true);
  fireEvent.click(screen.getByLabelText(/Mix only/));
  const button = await screen.findByText("Export mix only");
  await waitFor(() => expect(button.hasAttribute("disabled")).toBe(false));
  expect(screen.queryByRole("alert")).toBeNull();
  expect(screen.getByText(/No aligned stems or ZIP are written/)).toBeTruthy();
  fireEvent.click(button);
  await waitFor(() => expect(render).toHaveBeenCalledWith("g1", controlsFor(current), false));
});

test("an unavailable size estimate leaves the ordinary export usable", async () => {
  vi.spyOn(mixApi, "estimate").mockRejectedValue(new Error("offline"));
  const render = vi.spyOn(mixApi, "render").mockResolvedValue(
    { id: "m1", state: "processing", settings: controlsFor(current), created: 0, pct: 0, stale: false, files: [] });
  await mixer();
  await waitFor(() => expect(mixApi.estimate).toHaveBeenCalled());
  fireEvent.click(screen.getByText("Export mix and stems"));
  await waitFor(() => expect(render).toHaveBeenCalledWith("g1", controlsFor(current), true));
});

test("a finished mix shows loudness, warns about true peak and lists a limited delivery copy", async () => {
  vi.spyOn(mixApi, "estimate").mockResolvedValue(sizes(100 * gb));
  const base = { id: "m1", state: "done", settings: controlsFor(current), created: 0, pct: 100, stale: false,
    files: [{ name: "mix.wav", url: "/mix.wav" }], frames: 48000, rate: 48000, gain_db: 0, stems: false };
  const loud = { lufs: -14.26, true_peak_dbtp: 2.01, peak_dbfs: -1, silent_ratio: 0 };
  const copy = { name: "mix_-9LUFS_-1dBTP.wav", url: "/copy.wav", gain_db: -3.06, limited: true, limited_by: "true_peak" as const,
    measurement: { lufs: -17.32, true_peak_dbtp: -1.05, peak_dbfs: -4.06, silent_ratio: 0 }, target: -9, ceiling: -1 };
  const load = await mixerWith({ ...mixerState(), render: { ...base, loudness: null } });
  const meter = vi.spyOn(mixApi, "loudness").mockResolvedValue(loud);
  const level = vi.spyOn(mixApi, "level").mockResolvedValue(copy);
  load.mockResolvedValue({ ...mixerState(), render: { ...base, loudness: loud, copies: [] } });
  fireEvent.click(await screen.findByText("Measure this mix"));
  const warning = await screen.findByText(/Integrated -14.3 LUFS · true peak 2.0 dBTP · sample peak -1.0 dBFS/);
  expect(warning.getAttribute("role")).toBe("alert");
  expect(warning.textContent).toMatch(/may distort after AAC or MP3/);
  expect(meter).toHaveBeenCalledWith("g1", "m1");
  fireEvent.change(screen.getByLabelText("Target LUFS"), { target: { value: "-8" } });
  expect(screen.getByText("Save a delivery copy").hasAttribute("disabled")).toBe(true);
  fireEvent.change(screen.getByLabelText("Target LUFS"), { target: { value: "-9" } });
  load.mockResolvedValue({ ...mixerState(), render: { ...base, loudness: loud, copies: [copy] } });
  fireEvent.click(screen.getByText("Save a delivery copy"));
  const link = await screen.findByRole("link", { name: copy.name });
  expect(link.getAttribute("href")).toBe("/copy.wav");
  expect(level).toHaveBeenCalledWith("g1", "m1", -9, -1);
  expect(screen.getByText(/true-peak ceiling limited the gain. Target -9 LUFS, reached -17.3 LUFS/)).toBeTruthy();
});

async function mixerWith(state: PanelState) {
  const load = vi.spyOn(mixApi, "load").mockResolvedValue(state);
  vi.spyOn(mixApi, "waveforms").mockResolvedValue({ tracks: [] });
  renderPage();
  fireEvent.click(await screen.findByText("Sync and mix"));
  await screen.findByRole("group", { name: "guest.wav" });
  return load;
}

test("one microphone can use its repair while the mix stays on the originals", async () => {
  const [a, b] = two();
  current = grp([a, { ...b, ...done() }]);
  vi.spyOn(mixApi, "estimate").mockResolvedValue(sizes(100 * gb));
  const save = vi.spyOn(mixApi, "save").mockImplementation(async (_id, body) => body);
  const settings = controlsFor(current);
  settings.tracks[0].source = "processed"; // saved earlier, before this track's repair was replaced
  const load = vi.spyOn(mixApi, "load").mockResolvedValue({ ...mixerState(), settings });
  const waves = vi.spyOn(mixApi, "waveforms").mockResolvedValue({ tracks: [] });
  renderPage();
  fireEvent.click(await screen.findByText("Sync and mix"));
  const host = within(await screen.findByRole("group", { name: "host.wav" }));
  const guest = within(screen.getByRole("group", { name: "guest.wav" }));
  expect(load).toHaveBeenCalled();
  const own = (mic: typeof host) => mic.getByLabelText("This microphone uses") as HTMLSelectElement;
  expect(own(host).value).toBe("");
  expect((own(host).querySelector('option[value="processed"]') as HTMLOptionElement).disabled).toBe(true);
  expect((screen.getByLabelText("Use audio from").querySelector('option[value="processed"]') as HTMLOptionElement).disabled).toBe(true);
  fireEvent.change(own(guest), { target: { value: "processed" } });
  await waitFor(() => expect(waves).toHaveBeenLastCalledWith("g1", "original", "original,processed"));
  fireEvent.click(screen.getByText("Save controls"));
  await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
  const sent = save.mock.calls[0][1];
  expect(sent.source).toBe("original");
  expect("source" in sent.tracks[0]).toBe(false);
  expect(sent.tracks[1].source).toBe("processed");
  fireEvent.change(own(guest), { target: { value: "" } });
  fireEvent.click(screen.getByText("Save controls"));
  await waitFor(() => expect(save).toHaveBeenCalledTimes(2));
  expect("source" in save.mock.calls[1][1].tracks[1]).toBe(false);
});
