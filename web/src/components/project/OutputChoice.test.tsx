import { fireEvent, render, screen } from "@testing-library/react";
import type { Project } from "../../api";
import { OutputInfo } from "./OutputInfo";
import { OutputChoice, peaksOver } from "./OutputChoice";

const proj = (o: Partial<Project>, gain = 0, exact = true): Project => ({
  id: "p", name: "a.wav", created: 0, state: "done", sr: 48000, channels: 2, duration_s: 10, codec: null, lossy: false,
  has_video: false, streams: null, modules: ["glitch"], scan: null, error: null, size_bytes: 0, subtype: "PCM_24",
  result: { export_gain_db: gain, byte_exact_possible: exact } as any, ...o,
});
test("peaks over full scale are the one real choice, described by what each keeps", () => {
  const onFloat = vi.fn();
  const p = proj({ modules: ["declip"] }, -2.5, false);
  expect(peaksOver(p)).toBe(true);
  expect(peaksOver(proj({}, 0))).toBe(false);
  expect(peaksOver(proj({ state: "processing" }, -2.5))).toBe(false);
  render(<OutputChoice project={p} float onFloat={onFloat} />);
  expect((screen.getByRole("radio", { name: /Keep the level and waveform/ }) as HTMLInputElement).checked).toBe(true);
  fireEvent.click(screen.getByRole("radio", { name: /Keep 24-bit/ }));
  expect(onFloat).toHaveBeenCalledWith(false);
  expect(screen.getByText(/lowered by 2.5 dB/)).toBeTruthy();
});

test("raw peaks above 1 are visible even when no global gain is applied or it rounds to zero", () => {
  const p = proj({ subtype: "PCM_32" });
  p.result!.final_peak = 1.00001;
  expect(peaksOver(p)).toBe(true);
  render(<OutputChoice project={p} float onFloat={vi.fn()} />);
  expect(screen.getByText(/can clip/)).toBeTruthy();
  expect(document.body.textContent).not.toMatch(/null test|matches your original|lowered by 0.0/);
  p.result!.final_peak = 1;
  expect(peaksOver(p)).toBe(false);
});

test.each(["hum", "denoise"])("a %s pass never promises that only local regions changed", (id) => {
  const project = proj({ modules: ["glitch", id] });
  render(<OutputInfo project={project} float={false} result={{ subtype: "PCM_24", byte_exact: true, gain_db: 0 }} />);
  expect(screen.getByText(/full recording/)).toBeTruthy();
  expect(screen.queryByText(/Original bytes preserved/)).toBeNull();
});
