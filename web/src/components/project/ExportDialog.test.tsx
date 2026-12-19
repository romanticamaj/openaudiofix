import { createRef } from "react";
import { act, fireEvent, render, screen, within } from "@testing-library/react";
import * as apiMod from "../../api";
import type { Project } from "../../api";
import { ExportDialog } from "./ExportDialog";

const proj = (o: Partial<Project> = {}): Project => ({
  id: "p1", name: "a.wav", created: 0, state: "done", sr: 48000, channels: 2, duration_s: 10, codec: null, lossy: false,
  has_video: false, streams: null, modules: ["speech"], scan: null, result: null, error: null, size_bytes: 0, ...o,
});
const settings = (export_dir: string | null) => ({
  export_dir, data_dir: "D:\\data", models_dir: "D:\\models", data_bytes: 0, models_bytes: 0, free_bytes: 0,
  sources: { data: "settings", models: "default" }, can_browse: true, can_open_folder: true, in_container: false,
  can_restart: true, saved: {}, move: { state: "idle" },
}) as any;

afterEach(() => vi.restoreAllMocks());

function show(p: Project, onProject = vi.fn()) {
  const anchor = createRef<HTMLElement>();
  render(<ExportDialog project={p} float={false} onFloat={() => {}} open onClose={() => {}} anchorRef={anchor} onProject={onProject} />);
  return onProject;
}

test("shows the default folder from Settings, or download-only when none is set", async () => {
  vi.spyOn(apiMod.api, "settings").mockResolvedValue(settings("E:\\Exports"));
  show(proj());
  expect(await screen.findByText("E:\\Exports")).toBeTruthy();
  expect(screen.getByText(/default folder from Settings/)).toBeTruthy();
});

test("a project's own folder wins and can be reset; exporting reports where the files were saved", async () => {
  vi.spyOn(apiMod.api, "settings").mockResolvedValue(settings(null));
  const setDir = vi.spyOn(apiMod.api, "setExportDir").mockResolvedValue(proj({ export_dir: null }));
  vi.spyOn(apiMod.api, "exportFiles").mockResolvedValue({
    files: [{ kind: "speech", name: "a_afix_speech.wav", url: "/x" }], gain_db: 0, subtype: "PCM_24", byte_exact: true,
    zip_url: "/z", can_open_folder: true, folder: "F:\\Own", target: "F:\\Own", target_from: "project",
    saved: ["F:\\Own\\a_afix_speech.wav"], save_error: null,
  });
  const onProject = show(proj({ export_dir: "F:\\Own" }));
  expect(await screen.findByText("F:\\Own")).toBeTruthy();
  expect(screen.getByText(/This project's folder/)).toBeTruthy();
  await act(async () => { fireEvent.click(screen.getByRole("button", { name: "Export" })); });
  expect(screen.getByText(/Original bytes preserved/)).toBeTruthy();
  expect(screen.getByText("Saved 1 file to F:\\Own")).toBeTruthy();
  await act(async () => { fireEvent.click(screen.getByRole("button", { name: "download only" })); });
  expect(setDir).toHaveBeenCalledWith("p1", null);
  expect(onProject).toHaveBeenCalled();
});

test("a format summary without a redundant choice when the track fits", async () => {
  vi.spyOn(apiMod.api, "settings").mockResolvedValue(settings("E:\\Exports"));
  show(proj({ result: { export_gain_db: 0, byte_exact_possible: true } as any }));
  await screen.findByText("E:\\Exports");
  const text = document.querySelector(".export-modal")!.textContent!;
  expect(text).toContain("24-bit");
  expect(text).toContain("48000 Hz");
  expect(text).not.toMatch(/waveform|null test|bit-identical|float/i);
  expect(screen.queryByRole("radio")).toBeNull();
});

test("Esc in the folder picker closes the picker and leaves the export window open", async () => {
  vi.spyOn(apiMod.api, "settings").mockResolvedValue(settings("E:\\\\Exports"));
  vi.spyOn(apiMod.api, "dirs").mockResolvedValue({ path: "E:\\\\", parent: null, roots: [], writable: true, dirs: [] });
  const onClose = vi.fn();
  const anchor = createRef<HTMLElement>();
  render(<ExportDialog project={proj()} float={false} onFloat={() => {}} open onClose={onClose} anchorRef={anchor} />);
  fireEvent.click(await screen.findByRole("button", { name: "Choose folder…" }));
  const picker = await screen.findByRole("dialog", { name: /exports go/ });
  fireEvent.keyDown(picker, { key: "Escape" });
  expect(screen.queryByRole("dialog", { name: /exports go/ })).toBeNull();
  expect(onClose).not.toHaveBeenCalled();
  fireEvent.keyDown(document, { key: "Escape" });
  expect(onClose).toHaveBeenCalled();
});

test("exports separate masters, difference, reversible tracks and reports even when a folder save fails", async () => {
  vi.spyOn(apiMod.api, "settings").mockResolvedValue(settings("F:\\Own"));
  const files = ["report", "speech", "removed", "labels", "diff", "csv"].map((kind) => ({ kind, name: "a_" + kind, url: "/" + kind }));
  vi.spyOn(apiMod.api, "exportFiles").mockResolvedValueOnce({
    files, gain_db: 0, subtype: "PCM_24", byte_exact: false, zip_url: "/z", can_open_folder: false,
    folder: null, target: "F:\\Own", target_from: "default", saved: ["F:\\Own\\a_speech"], save_error: "Folder full",
  }).mockRejectedValueOnce(new Error("Try later"));
  show(proj());
  await screen.findByText("F:\\Own");
  const run = () => act(async () => { fireEvent.click(screen.getByRole("button", { name: "Export" })); });
  await run();
  expect(screen.getByText("Folder full")).toBeTruthy();
  expect(screen.getByText("F:\\Own\\a_speech")).toBeTruthy();
  expect(screen.getByText("Downloads ready · Folder save incomplete")).toBeTruthy();
  const links = (name: string) => within(screen.getByRole("list", { name })).getAllByRole("link").map((el) => el.getAttribute("href"));
  expect(links("Main audio")).toEqual(["/speech"]);
  expect(links("Listening only")).toEqual(["/diff"]);
  expect(links("Recovery and editing")).toEqual(["/removed", "/labels"]);
  expect(links("Repair records")).toEqual(["/report", "/csv"]);
  await run();
  expect(screen.getByRole("link", { name: "Download all (zip)" }).getAttribute("href")).toBe("/z");
  expect(links("Main audio")).toEqual(["/speech"]);
});
