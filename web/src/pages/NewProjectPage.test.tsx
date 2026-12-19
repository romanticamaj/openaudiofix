import { act, cleanup, fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import * as apiMod from "../api";
import { ToastProvider } from "../components/ui/Toast";
import { handOffFiles } from "../multiUpload";
import { NewProjectPage } from "./NewProjectPage";

vi.mock("../api", async (orig) => {
  const actual = await orig<typeof import("../api")>();
  return { ...actual, upload: vi.fn() };
});

type Pending = { file: File; progress: (n: number) => void; resolve: (p: unknown) => void; reject: (e: unknown) => void };
let pending: Pending[];
const renderPage = () => render(<ToastProvider><NewProjectPage /></ToastProvider>);
const pick = (...names: string[]) => fireEvent.change(screen.getByTestId("file-input"),
  { target: { files: names.map((n) => new File(["x".repeat(2048)], n)) } });
const next = () => screen.getByRole("button", { name: /Next/ }) as HTMLButtonElement;
const rowOf = (name: string) => screen.getByText(name).closest("li") as HTMLElement;
const finish = async (i: number, id: string) => { await act(async () => { pending[i].resolve({ id, name: pending[i].file.name }); }); };

beforeEach(() => {
  location.hash = "#/new";
  pending = [];
  vi.mocked(apiMod.upload).mockReset().mockImplementation((file, progress) =>
    new Promise((resolve, reject) => { pending.push({ file, progress, resolve, reject }); }) as any);
  vi.spyOn(apiMod.api, "createGroup").mockResolvedValue({ id: "g9" } as any);
  vi.spyOn(apiMod.api, "remove").mockResolvedValue({ ok: true });
});
afterEach(() => { cleanup(); vi.restoreAllMocks(); });

test("empty: a drop zone that says several tracks are welcome, and Next is off", () => {
  renderPage();
  expect(screen.getByText("Drop audio or video files here")).toBeTruthy();
  expect(screen.getByText(/one file per microphone/)).toBeTruthy();
  expect(screen.getByText("Choose files")).toBeTruthy();
  expect(next().disabled).toBe(true);
});

test("two files: each shows its own progress then Uploaded, one at a time; Next makes one multitrack project", async () => {
  renderPage();
  pick("Ep12_host.wav", "Ep12_guest.wav");
  expect(await screen.findByText("2 tracks · one multitrack project")).toBeTruthy();
  expect((screen.getByRole("textbox", { name: "Project name" }) as HTMLInputElement).value).toBe("Ep12");
  await waitFor(() => expect(pending).toHaveLength(1)); // one at a time
  act(() => pending[0].progress(40));
  expect(screen.getByRole("progressbar", { name: "Uploading Ep12_host.wav" }).getAttribute("aria-valuenow")).toBe("40");
  expect(within(rowOf("Ep12_guest.wav")).getByText("Waiting")).toBeTruthy();
  expect(within(rowOf("Ep12_host.wav")).queryByRole("button", { name: /Remove/ })).toBeNull(); // can't stop a running upload
  expect(next().disabled).toBe(true);
  await finish(0, "p1");
  expect(within(rowOf("Ep12_host.wav")).getByText(/Uploaded/)).toBeTruthy();
  await waitFor(() => expect(pending).toHaveLength(2));
  expect(next().disabled).toBe(true);
  await finish(1, "p2");
  expect(screen.getByText("All files are uploaded")).toBeTruthy();
  fireEvent.change(screen.getByRole("textbox", { name: "Project name" }), { target: { value: "Ep 12 final" } });
  fireEvent.click(next());
  await waitFor(() => expect(apiMod.api.createGroup).toHaveBeenCalledWith("Ep 12 final", ["p1", "p2"]));
  await waitFor(() => expect(location.hash).toBe("#/g/g9"));
});

test("one file: Next opens that project, no multitrack project is made", async () => {
  renderPage();
  pick("talk.wav");
  expect(await screen.findByText("1 file · a project")).toBeTruthy();
  expect(screen.queryByRole("textbox", { name: "Project name" })).toBeNull();
  await waitFor(() => expect(pending).toHaveLength(1));
  await finish(0, "solo");
  fireEvent.click(next());
  expect(location.hash).toBe("#/p/solo");
  expect(apiMod.api.createGroup).not.toHaveBeenCalled();
});

test("a failed file says why, offers Retry, and does not block the others", async () => {
  renderPage();
  pick("a.wav", "b.wav");
  await waitFor(() => expect(pending).toHaveLength(1));
  await act(async () => { pending[0].reject(new apiMod.ApiError(507, "disk_full", "full")); });
  const row = rowOf("a.wav");
  expect(within(row).getByText(/disk|space/i)).toBeTruthy();
  await waitFor(() => expect(pending).toHaveLength(2));
  await finish(1, "pb");
  expect(next().disabled).toBe(false); // the uploaded one can go on alone
  fireEvent.click(within(row).getByRole("button", { name: "Retry" }));
  await waitFor(() => expect(pending).toHaveLength(3));
  expect(pending[2].file.name).toBe("a.wav");
  await finish(2, "pa");
  fireEvent.click(next());
  await waitFor(() => expect(apiMod.api.createGroup).toHaveBeenCalledWith(expect.any(String), ["pa", "pb"])); // track order is the order added, not upload order
});

test("every file failed: Next stays off and more files can still be added", async () => {
  renderPage();
  pick("a.wav");
  await waitFor(() => expect(pending).toHaveLength(1));
  await act(async () => { pending[0].reject(new apiMod.ApiError(413, "too_long", "long")); });
  expect(next().disabled).toBe(true);
  expect(screen.getByRole("button", { name: /Add more files/ })).toBeTruthy();
});

test("removing an uploaded file deletes its project", async () => {
  renderPage();
  pick("a.wav", "b.wav");
  await waitFor(() => expect(pending).toHaveLength(1));
  await finish(0, "pa");
  fireEvent.click(within(rowOf("a.wav")).getByRole("button", { name: "Remove a.wav" }));
  await waitFor(() => expect(apiMod.api.remove).toHaveBeenCalledWith("pa"));
  await waitFor(() => expect(screen.queryByText("a.wav")).toBeNull());
});

test("files dropped on the Projects page are already here, once", async () => {
  handOffFiles([new File(["x"], "x1.wav"), new File(["y"], "x2.wav")]);
  renderPage();
  expect(await screen.findByText("x1.wav")).toBeTruthy();
  expect(screen.getByText("x2.wav")).toBeTruthy();
  cleanup();
  renderPage();
  expect(screen.queryByText("x1.wav")).toBeNull();
});

test("multi-file import defaults to tracks and creates a batch only when chosen", async () => {
  renderPage();
  pick("One.wav", "Two.mp3");
  const mode = await screen.findByRole("button", { name: "Independent files" });
  expect(mode.getAttribute("aria-pressed")).toBe("false");
  fireEvent.click(mode);
  fireEvent.change(screen.getByLabelText("Batch name"), { target: { value: "Takes" } });
  await waitFor(() => expect(pending).toHaveLength(1));
  await finish(0, "a");
  await waitFor(() => expect(pending).toHaveLength(2));
  await finish(1, "b");
  fireEvent.click(next());
  await waitFor(() => expect(apiMod.api.createGroup).toHaveBeenCalledWith("Takes", ["a", "b"], "batch"));
});
