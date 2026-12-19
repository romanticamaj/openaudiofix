import { render, screen, fireEvent, waitFor, within, act, cleanup } from "@testing-library/react";
import * as apiMod from "../api";
import { ToastProvider } from "../components/ui/Toast";
import { ProjectsPage } from "./ProjectsPage";
import { takeHandedFiles } from "../multiUpload";

vi.mock("../api", async (orig) => {
  const actual = await orig<typeof import("../api")>();
  return { ...actual, upload: vi.fn() };
});

const mk = (o: Record<string, unknown>) => ({
  sr: 48000, channels: 2, codec: "pcm_s16le", streams: null, modules: null, scan: null, error: null,
  size_bytes: 2048, created: 1760000000, duration_s: 65, ...o,
});
const listing = {
  projects: [
    mk({ id: "abc", name: "訪談.wav", state: "done", result: { counts: { glitch: 3, declip: 2 } } }),
    mk({ id: "run", name: "Song.mp3", state: "processing" }),
    mk({ id: "bad", name: "broken.wav", state: "failed" }),
    mk({ id: "can", name: "stopped.wav", state: "cancelled" }),
  ],
  total_bytes: 2048, free_bytes: 5e10,
};
const modules = { modules: [{ id: "denoise", name: "Denoise", device: "gpu", state: "installed", step: null, detail: { gpu: "RTX 4090", speed_x: 12 } }] };

const renderPage = () => render(<ToastProvider><ProjectsPage /></ToastProvider>);
const rows = () => screen.getAllByRole("row").slice(1);

beforeEach(() => {
  location.hash = "#/";
  vi.spyOn(apiMod.api, "projects").mockImplementation(async () => structuredClone(listing) as any);
  vi.spyOn(apiMod.api, "modules").mockImplementation(async () => modules as any);
  vi.spyOn(apiMod.api, "rename").mockResolvedValue({} as any);
  vi.spyOn(apiMod.api, "remove").mockResolvedValue({ ok: true });
  vi.mocked(apiMod.upload).mockReset();
  globalThis.fetch = vi.fn(async () => new Response("{}", { status: 404 })) as any;
});
afterEach(() => { cleanup(); vi.restoreAllMocks(); });

test("stat cards show the computed numbers", async () => {
  renderPage();
  await screen.findByText("訪談.wav");
  const stat = (label: string) => screen.getAllByText(label).map((e) => e.closest(".stat")).find(Boolean) as HTMLElement;
  expect(within(stat("Projects")).getByText("4")).toBeTruthy();
  expect(within(stat("Fixed spots")).getByText("5")).toBeTruthy();
  expect(within(stat("Processing")).getByText("1")).toBeTruthy();
  expect(await screen.findByText("GPU ready")).toBeTruthy();
});

test("the footer shows disk usage", async () => {
  renderPage();
  expect(await screen.findByText(/2.0 KB used by projects/)).toBeTruthy();
});

test("typing in search filters rows", async () => {
  renderPage();
  await screen.findByText("訪談.wav");
  fireEvent.change(screen.getByRole("searchbox", { name: "Search projects" }), { target: { value: "SONG" } });
  expect(rows()).toHaveLength(1);
  expect(screen.getByText("Song.mp3")).toBeTruthy();
});

test("the Failed chip shows failed and cancelled projects only", async () => {
  renderPage();
  await screen.findByText("訪談.wav");
  const chip = screen.getByRole("button", { name: /Failed/ });
  expect(chip.textContent).toContain("2");
  fireEvent.click(chip);
  expect(chip.getAttribute("aria-pressed")).toBe("true");
  expect(rows().map((r) => r.textContent)).toEqual([expect.stringContaining("broken.wav"), expect.stringContaining("stopped.wav")]);
});

function openMenu(name: string) {
  const row = screen.getByText(name).closest("tr")!;
  fireEvent.click(within(row).getByRole("button", { name: "Project actions" }));
}

test("Menu, Rename, Enter calls api.rename and reloads", async () => {
  renderPage();
  await screen.findByText("訪談.wav");
  openMenu("訪談.wav");
  fireEvent.click(screen.getByRole("menuitem", { name: "Rename" }));
  const input = screen.getByRole("textbox") as HTMLInputElement;
  expect(input.value).toBe("訪談.wav");
  fireEvent.change(input, { target: { value: "new" } });
  const calls = vi.mocked(apiMod.api.projects).mock.calls.length;
  fireEvent.keyDown(input, { key: "Enter" });
  await waitFor(() => expect(apiMod.api.rename).toHaveBeenCalledWith("abc", "new"));
  await waitFor(() => expect(vi.mocked(apiMod.api.projects).mock.calls.length).toBeGreaterThan(calls));
  expect(screen.queryByRole("dialog")).toBeNull();
});

test("Escape cancels the rename dialog", async () => {
  renderPage();
  await screen.findByText("訪談.wav");
  openMenu("訪談.wav");
  fireEvent.click(screen.getByRole("menuitem", { name: "Rename" }));
  fireEvent.keyDown(screen.getByRole("textbox"), { key: "Escape" });
  expect(screen.queryByRole("dialog")).toBeNull();
  expect(apiMod.api.rename).not.toHaveBeenCalled();
});

test("an api.rename rejection shows a toast", async () => {
  vi.mocked(apiMod.api.rename).mockRejectedValue(new apiMod.ApiError(500, "rename_failed", "rename blew up"));
  renderPage();
  await screen.findByText("訪談.wav");
  openMenu("訪談.wav");
  fireEvent.click(screen.getByRole("menuitem", { name: "Rename" }));
  fireEvent.change(screen.getByRole("textbox"), { target: { value: "new" } });
  fireEvent.keyDown(screen.getByRole("textbox"), { key: "Enter" });
  expect(await screen.findByText("rename blew up")).toBeTruthy();
});

test("Menu, Delete needs two clicks before api.remove", async () => {
  renderPage();
  await screen.findByText("訪談.wav");
  openMenu("訪談.wav");
  fireEvent.click(screen.getByRole("menuitem", { name: "Delete" }));
  expect(apiMod.api.remove).not.toHaveBeenCalled();
  fireEvent.click(screen.getByRole("menuitem", { name: "Delete for good?" }));
  await waitFor(() => expect(apiMod.api.remove).toHaveBeenCalledWith("abc"));
  expect(screen.queryByRole("menu")).toBeNull();
});

test("clicking a row navigates; opening its menu does not", async () => {
  renderPage();
  await screen.findByText("訪談.wav");
  openMenu("訪談.wav");
  expect(location.hash).toBe("#/");
  fireEvent.click(screen.getByText("Song.mp3"));
  expect(location.hash).toBe("#/p/run");
});

test("Enter on a focused row navigates", async () => {
  renderPage();
  await screen.findByText("訪談.wav");
  const row = screen.getByText("broken.wav").closest("tr")!;
  expect(row.tabIndex).toBe(0);
  fireEvent.keyDown(row, { key: "Enter" });
  expect(location.hash).toBe("#/p/bad");
});

test("the name cell carries the full name as title", async () => {
  renderPage();
  expect((await screen.findByText("訪談.wav")).closest("[title]")!.getAttribute("title")).toBe("訪談.wav");
});

test("an empty list shows the drop prompt", async () => {
  vi.mocked(apiMod.api.projects).mockResolvedValue({ projects: [], total_bytes: 0, free_bytes: 1 });
  renderPage();
  expect(await screen.findByText("No projects yet")).toBeTruthy();
  fireEvent.click(screen.getAllByRole("button", { name: "New project" }).at(-1)!);
  expect(location.hash).toBe("#/new");
});

describe("page-wide drop", () => {
  const drag = (type: string, types: string[], files: File[] = []) => {
    const e = new Event(type, { bubbles: true, cancelable: true }) as any;
    e.dataTransfer = { types, files };
    act(() => { window.dispatchEvent(e); });
    return e as Event;
  };

  test("a non-file drag shows no overlay", async () => {
    renderPage();
    await screen.findByText("訪談.wav");
    drag("dragenter", ["text/plain"]);
    expect(screen.queryByText("Drop to start a new project")).toBeNull();
  });

  test("dropping files hands them to the New project page", async () => {
    renderPage();
    await screen.findByText("訪談.wav");
    drag("dragenter", ["Files"]);
    expect(screen.getByText("Drop to start a new project")).toBeTruthy();
    const f = [new File(["x"], "Ep12_host.wav"), new File(["y"], "Ep12_guest.wav")];
    drag("drop", ["Files"], f);
    expect(location.hash).toBe("#/new");
    expect(takeHandedFiles()).toEqual(f);
    expect(apiMod.upload).not.toHaveBeenCalled();
  });

  test("a depth counter keeps the overlay up across child enter/leave", async () => {
    renderPage();
    await screen.findByText("訪談.wav");
    drag("dragenter", ["Files"]);
    drag("dragenter", ["Files"]);
    drag("dragleave", ["Files"]);
    expect(screen.getByText("Drop to start a new project")).toBeTruthy();
    drag("dragleave", ["Files"]);
    expect(screen.queryByText("Drop to start a new project")).toBeNull();
  });
});

test("poll failures do not stack error toasts", async () => {
  vi.useFakeTimers({ shouldAdvanceTime: true });
  try {
    renderPage();
    await screen.findByText("訪談.wav");
    const before = vi.mocked(apiMod.api.projects).mock.calls.length;
    vi.mocked(apiMod.api.projects).mockRejectedValue(new apiMod.ApiError(0, "net_down", "server down"));
    for (let i = 0; i < 3; i++) await act(async () => { await vi.advanceTimersByTimeAsync(3100); });
    expect(vi.mocked(apiMod.api.projects).mock.calls.length - before).toBeGreaterThanOrEqual(3);
    expect(document.querySelectorAll(".toast.error").length).toBeLessThanOrEqual(1);
  } finally { vi.useRealTimers(); }
});

test("a failed first load toasts once and does not show the empty state", async () => {
  vi.mocked(apiMod.api.projects).mockRejectedValue(new apiMod.ApiError(0, "net_down", "server down"));
  renderPage();
  expect(await screen.findByText("server down")).toBeTruthy();
  expect(document.querySelectorAll(".toast.error")).toHaveLength(1);
  expect(screen.queryByText("Drop an audio file here, or press Upload")).toBeNull();
});

test("a multitrack project is one row that opens its group and expands to its tracks", async () => {
  vi.mocked(apiMod.api.projects).mockImplementation(async () => ({
    ...structuredClone(listing),
    projects: [
      ...structuredClone(listing.projects),
      mk({ id: "t2", name: "guest.wav", state: "ready", group_id: "g1", track: 1 }),
      mk({ id: "t1", name: "host.wav", state: "done", group_id: "g1", track: 0, result: { counts: { glitch: 1 } } }),
    ],
    groups: [{ id: "g1", name: "Ep 12", created: 1760000001 }],
  }) as any);
  renderPage();
  const name = await screen.findByText("Ep 12");
  const row = name.closest("tr") as HTMLElement;
  expect(within(row).getByText("2 tracks")).toBeTruthy();
  expect(within(row).getByText("Ready")).toBeTruthy(); // one track still waits
  expect(screen.queryByText("host.wav")).toBeNull();
  fireEvent.click(within(row).getByRole("button", { name: "Show the tracks of Ep 12" }));
  const names = rows().map((r) => r.querySelector(".pname")?.textContent);
  const at = names.findIndex((n) => n?.includes("Ep 12"));
  expect(names.slice(at + 1, at + 3)).toEqual(["host.wav", "guest.wav"]); // in track order
  expect(location.hash).toBe("#/");
  fireEvent.click(name);
  expect(location.hash).toBe("#/g/g1");
});

test("a zero-match search shows a no-match row", async () => {
  renderPage();
  await screen.findByText("訪談.wav");
  fireEvent.change(screen.getByRole("searchbox", { name: "Search projects" }), { target: { value: "zzz" } });
  expect(screen.getByText("No matching projects")).toBeTruthy();
});

test("the modules a project used show as their icons with names, not plain dots", async () => {
  const withMods = structuredClone(listing);
  withMods.projects[0] = { ...withMods.projects[0], modules: ["glitch", "declip"] } as any;
  vi.mocked(apiMod.api.projects).mockImplementation(async () => structuredClone(withMods) as any);
  renderPage();
  await screen.findByText("訪談.wav");
  const cell = screen.getByText("訪談.wav").closest("tr")!.querySelector(".pmods")!;
  expect(cell.textContent).toContain("Glitch repair");
  expect(cell.querySelectorAll(".pmod")).toHaveLength(2);
  expect(cell.querySelectorAll(".mod-ic svg")).toHaveLength(2);
  expect(cell.querySelector(".dot")).toBeNull();
});

test("the first project can be a disposable ten-second example, with an error and retry path", async () => {
  vi.mocked(apiMod.api.projects).mockResolvedValue({ projects: [], total_bytes: 0, free_bytes: 5000 });
  const example = vi.spyOn(apiMod.api, "example")
    .mockRejectedValueOnce(new apiMod.ApiError(507, "example_full", "Need space"))
    .mockResolvedValueOnce({ id: "demo1" } as apiMod.Project);
  renderPage();
  const button = await screen.findByRole("button", { name: "Try a 10-second example" });
  fireEvent.click(button);
  expect(await screen.findByText("Need space")).toBeTruthy();
  expect(location.hash).toBe("#/");
  fireEvent.click(button);
  await waitFor(() => expect(location.hash).toBe("#/p/demo1"));
  expect(example).toHaveBeenCalledTimes(2);
  expect(apiMod.upload).not.toHaveBeenCalled();
});

test("an earlier background refresh cannot put a deleted project back in the table", async () => {
  vi.useFakeTimers({ shouldAdvanceTime: true });
  try {
    renderPage();
    await screen.findByText("訪談.wav");
    type List = Awaited<ReturnType<typeof apiMod.api.projects>>;
    let release!: (value: List) => void;
    const delayed = new Promise<List>((resolve) => { release = resolve; });
    vi.mocked(apiMod.api.projects).mockReturnValueOnce(delayed)
      .mockResolvedValueOnce({ ...listing, projects: listing.projects.slice(1), total_bytes: 0 } as unknown as List);
    await act(async () => { await vi.advanceTimersByTimeAsync(3050); });
    expect(apiMod.api.projects).toHaveBeenCalledTimes(2);
    openMenu("訪談.wav");
    fireEvent.click(screen.getByRole("menuitem", { name: "Delete" }));
    fireEvent.click(screen.getByRole("menuitem", { name: "Delete for good?" }));
    await waitFor(() => expect(screen.queryByText("訪談.wav")).toBeNull());
    await act(async () => { release(listing as unknown as List); });
    expect(screen.queryByText("訪談.wav")).toBeNull();
    expect(rows()).toHaveLength(3);
    expect(screen.queryByText(/2.0 KB used by projects/)).toBeNull();
  } finally { vi.useRealTimers(); }
});
