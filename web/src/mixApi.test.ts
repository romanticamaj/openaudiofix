import { type GroupDetail } from "./api";
import { applyAnalysis, controlsFor, mixApi, mixBounds, type Analysis } from "./mixApi";

function group(state: string): GroupDetail {
  return { tracks: [
    { id: "first", sr: 8000, samples: 8001, duration_s: 1, state: "done" },
    { id: "second", sr: 48000, samples: 120000, duration_s: 3, state },
    { id: "third", sr: 44100, samples: 22050, duration_s: .5, state: "done" },
  ] } as GroupDetail;
}

test("only an entirely repaired group defaults to processed sources", () => {
  expect(controlsFor(group("ready")).source).toBe("original");
  expect(controlsFor(group("done")).source).toBe("processed");
});

test("estimates reset the reference, keep manual drift for an isolated clap and ignore ambiguous mics", () => {
  const before = controlsFor(group("ready"));
  Object.assign(before.tracks[0], { offset_s: 2, drift_ppm: 14, invert: true });
  Object.assign(before.tracks[1], { drift_ppm: -42, mute: true, bleed_db: 6, gain_db: 3 });
  Object.assign(before.tracks[2], { offset_s: -.1, drift_ppm: 31, invert: true });
  const analysis: Analysis = { search_s: 30, tracks: [
    { id: "second", status: "matched", offset_s: -.03, drift_ppm: null, inverted: true, correlation: .83, anchors: [] },
    { id: "third", status: "unknown", offset_s: null, drift_ppm: null, inverted: false, correlation: null, anchors: [] },
    { id: "first", status: "reference", offset_s: 0, drift_ppm: 0, inverted: false, correlation: 1, anchors: [] },
  ] };
  const result = applyAnalysis(before, analysis);
  expect(result.tracks[0]).toMatchObject({ offset_s: 0, drift_ppm: 0, invert: false });
  expect(result.tracks[1]).toEqual({ ...before.tracks[1], offset_s: -.03, invert: true });
  expect(result.tracks[2]).toEqual(before.tracks[2]);
  expect(before.tracks[1].offset_s).toBe(0);
});

test("unequal source rates use actual frame counts, cover early audio and round the end up to a mix frame", () => {
  const g = group("done"), settings = controlsFor(g);
  settings.tracks[0].offset_s = -.000003;
  settings.tracks[1].drift_ppm = 3;
  const b = mixBounds(g, settings.tracks);
  expect(b.origin).toBe(-1/48000);
  expect(b.lanes[0].length).toBe(8001/8000);
  expect(b.duration).toBe(120002/48000);
});

afterEach(() => vi.unstubAllGlobals());
test("a preview submits the exact controls and exposes the metering metadata and WAV", async () => {
  const controller = new AbortController();
  const settings = controlsFor(group("ready"));
  const info = { rate: 48000, frames: 24000, origin_s: -.25, gain_db: -3, peak: .89, leak_seconds: [0, 0, .3] };
  const stub = vi.fn().mockResolvedValueOnce(new Response("RIFF", { headers: { "X-Mix-Info": JSON.stringify(info) } }))
    .mockResolvedValueOnce(new Response(JSON.stringify({ code: "mix_stale", message: "Reload" }), { status: 409 }));
  vi.stubGlobal("fetch", stub);
  const r = await mixApi.preview("g", settings, 2, .5, controller.signal);
  expect(stub.mock.calls[0][0]).toBe("/api/groups/g/mix/preview");
  expect(stub.mock.calls[0][1].signal).toBe(controller.signal);
  expect(JSON.parse(stub.mock.calls[0][1].body)).toEqual({ ...settings, start_s: 2, duration_s: .5 });
  expect(r.info).toEqual(info);
  expect(r.audio.size).toBe(4);
  await expect(mixApi.preview("g", settings, 0, 1, controller.signal)).rejects.toMatchObject({ code: "mix_stale" });
});
