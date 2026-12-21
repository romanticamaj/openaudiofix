import { cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { api, ApiError, type Preset } from "../../api";
import { ToastProvider } from "../ui/Toast";
import { Presets } from "./Presets";

const saved: Preset = { name: "Studio", id: "first", modules: ["glitch"], params: {},
  missing: [], compatible: true, engine: "0.5.0", schema_version: 1 };
const imported = { name: "studio", modules: ["sibilance"], params: { sibilance: { strength: 72 } }, schema_version: 1 };
const collision = new ApiError(409, "duplicate_preset", "Choose another name.");

async function open(secondName = "Studio (2)") {
  vi.spyOn(api, "listPresets").mockResolvedValue({ presets: [saved, { ...saved, id: "second", name: secondName }] });
  const drop = vi.spyOn(api, "deletePreset").mockResolvedValue({ ok: true });
  const applyPreset = vi.fn();
  const save = vi.spyOn(api, "savePreset").mockRejectedValueOnce(collision);
  render(<ToastProvider><Presets choice={{
    mods: [], chosen: ["glitch"], settings: {}, params: {}, on: {}, toggle: vi.fn(), setSetting: vi.fn(),
    reload: vi.fn(), applyPreset,
  }} /></ToastProvider>);
  fireEvent.click(screen.getByText("Repair presets"));
  await screen.findByText("Studio");
  fireEvent.change(screen.getByLabelText("Choose a preset"), { target: { value: saved.id } });
  return { save, drop, applyPreset };
}

function upload(doc = imported) {
  const file = Object.assign(new File([JSON.stringify(doc)], "voice.json"), { text: async () => JSON.stringify(doc) });
  fireEvent.change(screen.getByLabelText("Import JSON"), { target: { files: [file] } });
}

afterEach(() => { cleanup(); vi.restoreAllMocks(); });

test("renaming an imported preset keeps its file settings, the saved preset and the live choices separate", async () => {
  const { save, drop, applyPreset } = await open();
  const named = { ...imported, name: "外掛 B" };
  save.mockResolvedValueOnce({ ...saved, ...named, id: "copy" });
  upload();
  const input = await screen.findByLabelText("Imported preset name") as HTMLInputElement;
  expect(input.value).toBe("studio (3)");
  const confirm = screen.getByRole("button", { name: "Save a copy" }) as HTMLButtonElement;
  for (const invalid of ["  ", " Studio ", "STUDIO (2)"]) {
    fireEvent.change(input, { target: { value: invalid } });
    expect(confirm.disabled).toBe(true);
  }
  fireEvent.change(input, { target: { value: " 外掛 B " } });
  fireEvent.click(confirm);
  await screen.findByText("外掛 B");
  expect(save.mock.calls).toEqual([[imported], [named]]);
  expect((screen.getByLabelText("Choose a preset") as HTMLSelectElement).value).toBe("copy");
  expect(screen.getByText(saved.name)).toBeTruthy();
  expect(drop).not.toHaveBeenCalled();
  expect(applyPreset).not.toHaveBeenCalled();
});

test("cancelling an import conflict preserves the selection and any unsaved name", async () => {
  const { save, drop, applyPreset } = await open();
  fireEvent.change(screen.getByLabelText("Preset name"), { target: { value: "Draft" } });
  upload({ ...imported, name: "聲".repeat(100) });
  const input = await screen.findByLabelText("Imported preset name") as HTMLInputElement;
  expect(input.value).toBe("聲".repeat(96) + " (2)");
  fireEvent.click(screen.getByRole("button", { name: "Cancel" }));
  expect((screen.getByLabelText("Choose a preset") as HTMLSelectElement).value).toBe(saved.id);
  expect((screen.getByLabelText("Preset name") as HTMLInputElement).value).toBe("Draft");
  expect(save).toHaveBeenCalledTimes(1);
  expect(drop).not.toHaveBeenCalled();
  expect(applyPreset).not.toHaveBeenCalled();
});

test("another collision during retry keeps the imported JSON available for a second rename", async () => {
  const { save } = await open();
  save.mockRejectedValueOnce(collision).mockResolvedValueOnce({ ...saved, ...imported, name: "Next", id: "new" });
  upload();
  fireEvent.click(await screen.findByRole("button", { name: "Save a copy" }));
  await screen.findByText("A preset already uses that name. Choose another name.");
  const confirm = screen.getByRole("button", { name: "Save a copy" }) as HTMLButtonElement;
  expect(confirm.disabled).toBe(true);
  const input = screen.getByLabelText("Imported preset name");
  fireEvent.change(input, { target: { value: " STUDIO (3) " } });
  expect(confirm.disabled).toBe(true);
  fireEvent.change(input, { target: { value: "Next" } });
  expect(confirm.disabled).toBe(false);
  expect(screen.queryByText("A preset already uses that name. Choose another name.")).toBeNull();
  fireEvent.click(screen.getByRole("button", { name: "Save a copy" }));
  await waitFor(() => expect(screen.getByText("Next")).toBeTruthy());
  expect(save).toHaveBeenLastCalledWith({ ...imported, name: "Next" });
});

test("a duplicate typed name keeps the original save flow", async () => {
  const { save } = await open();
  fireEvent.change(screen.getByLabelText("Preset name"), { target: { value: saved.name } });
  fireEvent.click(screen.getByRole("button", { name: "Save current choices" }));
  await screen.findByText("A preset already uses that name. Choose another name.");
  expect(screen.queryByLabelText("Imported preset name")).toBeNull();
  expect(save).toHaveBeenCalledWith({ name: saved.name, schema_version: 1, modules: ["glitch"], params: {} });
});

test("the suggested copy skips common Unicode case-folded conflicts", async () => {
  await open("Straße (2)");
  upload({ ...imported, name: "STRASSE" });
  const input = await screen.findByLabelText("Imported preset name") as HTMLInputElement;
  expect(input.value).toBe("STRASSE (3)");
});

test("both forms count the same 100 Unicode code points as the server", async () => {
  const { save } = await open();
  const full = "🎙".repeat(100);
  function check(input: HTMLInputElement, label: string) {
    const button = screen.getByRole("button", { name: label }) as HTMLButtonElement;
    expect(input.maxLength < 0 || input.maxLength >= full.length).toBe(true);
    fireEvent.change(input, { target: { value: full + "x" } });
    expect(button.disabled).toBe(true);
    expect(input.getAttribute("aria-invalid")).toBe("true");
    expect(screen.getByText("Please use at most 100 characters.")).toBeTruthy();
    fireEvent.change(input, { target: { value: " " + full + " " } });
    expect(button.disabled).toBe(false);
    expect(screen.queryByText("Please use at most 100 characters.")).toBeNull();
  }
  check(screen.getByLabelText("Preset name") as HTMLInputElement, "Save current choices");
  upload({ ...imported, name: "🎤".repeat(100) });
  const input = await screen.findByLabelText("Imported preset name") as HTMLInputElement;
  expect(input.value).toBe("🎤".repeat(96) + " (2)");
  check(input, "Save a copy");
  const button = screen.getByRole("button", { name: "Save a copy" });
  save.mockResolvedValueOnce({ ...saved, ...imported, name: full, id: "new" });
  fireEvent.click(button);
  await screen.findByText(full);
  expect(save).toHaveBeenLastCalledWith({ ...imported, name: full });
});
