import { filterFixes, fixKinds, visibleRange, ROW_H, VIRTUAL_THRESHOLD } from "./fixListMath";

const f = (module: string, seconds: number) => ({ module, kind: "x", channel: -1, start: seconds * 48000, end: seconds * 48000 + 48, seconds });

test("filterFixes keeps only the chosen module; all keeps everything", () => {
  const list = [f("declip", 1), f("glitch", 2), f("declip", 3)];
  expect(filterFixes(list, "declip").map((x) => x.seconds)).toEqual([1, 3]);
  expect(filterFixes(list, "all")).toBe(list);
  expect(filterFixes(list, "denoise")).toEqual([]);
});

test("fixKinds lists the modules present in the order declip, glitch, denoise", () => {
  expect(fixKinds([f("denoise", 0), f("declip", 1), f("glitch", 2), f("declip", 3)])).toEqual(["declip", "glitch", "denoise"]);
  expect(fixKinds([f("declip", 1)])).toEqual(["declip"]);
  expect(fixKinds([])).toEqual([]);
});

test("visibleRange covers the viewport plus overscan, clamped to the list", () => {
  expect(visibleRange(0, 640, 32, 5000)).toEqual([0, 28]);
  expect(visibleRange(32000, 640, 32, 5000)).toEqual([992, 1028]);
  expect(visibleRange(32 * 4995, 640, 32, 5000)).toEqual([4987, 5000]);
  expect(visibleRange(0, 640, 32, 3)).toEqual([0, 3]);
});

test("constants", () => {
  expect(VIRTUAL_THRESHOLD).toBe(2000);
  expect(ROW_H).toBe(32);
});

test("review order uses measured change, longest removal and different types before more examples", async () => {
  const { reviewRows } = await import("./fixListMath");
  const a = { start: 5, end: 15, channel: 0, kind: "seam", seconds: 1, module: "glitch", energy: 0.1 };
  const b = { ...a, energy: 10, mark: "flag" as const };
  const c = { ...a, kind: "clip", energy: 0.001, kept: true };
  const d = { ...a, module: "speech", end: 5000 };
  const e = { ...d, end: 800, mark: "listened" as const };
  const items = [a, b, c, e, d, { ...a, editable: false }];
  expect(reviewRows(items, "priority")).toEqual([d, b, c, e, a]);
  expect(reviewRows(items, "flag")).toEqual([b]);
  expect(reviewRows(items, "kept")).toEqual([c]);
  expect(reviewRows(items, "listened")).toEqual([e]);
  expect(reviewRows(items, "time")).toBe(items);
});
