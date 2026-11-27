import { render, screen } from "@testing-library/react";
import { ProgressView } from "./ProgressView";
import type { Project } from "../api";

test("shows each step and the failure inline; retry lives in the top bar", () => {
  const project = {
    id: "p1", state: "failed", modules: ["glitch", "declip"], sr: 48000, channels: 1, duration_s: 10, codec: "pcm_s24le",
    error: { code: "out_of_memory", message: "x", hint: "Close other programs or process a shorter file.", detail: "Traceback…" },
    jobs: [
      { id: 1, kind: "scan", module: null, seq: 0, state: "done", pct: null, message: null, error: null, attempts: 1 },
      { id: 2, kind: "repair", module: "glitch", seq: 0, state: "done", pct: null, message: null, error: null, attempts: 1 },
      { id: 3, kind: "repair", module: "declip", seq: 1, state: "failed", pct: 40, message: null,
        error: { code: "out_of_memory", message: "x" }, attempts: 1 },
    ],
  } as unknown as Project;
  render(<ProgressView project={project} />);
  expect(screen.getByText("Glitch repair")).toBeTruthy();
  expect(screen.getByText("The server ran out of memory.")).toBeTruthy();
  expect(screen.getByText(/Close other programs/)).toBeTruthy();
  expect(screen.queryByRole("button", { name: "Retry from this step" })).toBeNull();
  expect(screen.getByRole("button", { name: "Copy error report" })).toBeTruthy();
  expect(screen.getByText("Traceback…")).toBeTruthy();
});

test("running step shows percent and no cancel button (the top bar has it)", () => {
  const project = {
    id: "p1", state: "processing", modules: ["declip"],
    jobs: [{ id: 3, kind: "repair", module: "declip", seq: 0, state: "running", pct: 40, message: null, error: null, attempts: 1 }],
  } as unknown as Project;
  render(<ProgressView project={project} />);
  expect(screen.getByText(/Working 40%/)).toBeTruthy();
  expect(screen.queryByRole("button")).toBeNull();
});


test("a step with no work for minutes says it may be stuck and offers the report; the estimate shows", () => {
  const project = {
    id: "p1", state: "processing", modules: ["declip", "denoise"], duration_s: 3794.8, channels: 1, now: 2400,
    gpu_speed: { speed_x: 21.8, load_s: 4 },
    jobs: [
      { id: 1, kind: "repair", module: "declip", seq: 0, state: "done", pct: 100, message: null, error: null, attempts: 1, started: 900, finished: 1000 },
      { id: 2, kind: "repair", module: "denoise", seq: 1, state: "running", pct: 0, message: "channel 1/1", error: null, attempts: 1,
        started: 1000, moved: 1100, heartbeat: 2395, cpu_s: 14 },
    ],
  } as unknown as Project;
  render(<ProgressView project={project} />);
  expect(screen.getByRole("alert").textContent).toContain("It may be stuck");
  expect(screen.getByText(/last activity 21:40 ago/)).toBeTruthy();
  expect(screen.getByText(/usually about 4:27/)).toBeTruthy(); // (3794.8 / 21.8 + 4) × 1.5
  expect(screen.getByRole("button", { name: "Copy error report" })).toBeTruthy();
});
