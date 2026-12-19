import { execFileSync } from "node:child_process";
import { expect, test, type Page } from "@playwright/test";

const PYTHON = process.env.AFIX_PYTHON ?? (process.platform === "win32" ? ".venv/Scripts/python.exe" : ".venv/bin/python");

async function create(page: Page, files: string[]) {
  await page.goto("/#/new");
  await page.getByTestId("file-input").setInputFiles(files);
  await page.getByRole("button", { name: /Next/ }).click({ timeout: 60_000 });
}

async function fit(page: Page) {
  for (const width of [320, 390, 760, 990, 1200, 1440]) {
    await page.setViewportSize({ width, height: 850 });
    await page.evaluate(() => document.fonts.ready);
    expect(await page.evaluate(() => document.documentElement.scrollWidth), "width " + width).toBeLessThanOrEqual(width);
  }
}

test("microphones → estimate skew → audition, mute, solo and bleed → render and reload", async ({ page }, info) => {
  const files = [info.outputPath("Show_A.wav"), info.outputPath("Show_B.wav")];
  execFileSync(PYTHON, ["-c", `
import soundfile as sf, sys
from tests.test_sync import recording, sample
x = recording(16000, 7)
sf.write(sys.argv[1], x, 16000, subtype="PCM_24")
sf.write(sys.argv[2], .18*sample(x, 16000, 48000, -.120, 118), 48000, subtype="PCM_24")
`, ...files], { cwd: ".." });
  await create(page, files);
  const panel = page.locator(".mix-panel");
  await panel.locator("summary").first().click({ timeout: 60_000 });
  await panel.getByRole("button", { name: "Check sync" }).click();
  const guest = panel.getByRole("group", { name: "Show_B.wav" });
  const offset = guest.getByLabel("Offset (ms)");
  await expect(guest.getByText(/Correlation/)).toBeVisible({ timeout: 60_000 });
  await expect(offset).toHaveValue("0");
  await panel.getByRole("button", { name: "Apply estimates" }).click();
  expect(Number(await offset.inputValue())).toBeCloseTo(-120, 0);
  expect(Math.abs(Number(await guest.getByLabel("Drift (ppm)").inputValue()) - 118)).toBeLessThan(20);
  const play = panel.locator("audio");
  await panel.getByRole("button", { name: "Preview mix" }).click();
  await expect(guest.getByText(/Possible bleed/)).toBeVisible({ timeout: 25_000 });
  await expect(play).toBeVisible();
  await play.evaluate(async (a: HTMLAudioElement) => { a.currentTime = .5; await a.play(); });
  await expect.poll(() => play.evaluate((a: HTMLAudioElement) => a.currentTime)).toBeGreaterThan(.57);
  await expect(panel.locator(".mix-lane path")).toHaveCount(2);
  const before = await play.getAttribute("src");
  await guest.getByRole("button", { name: "Solo" }).click();
  await expect.poll(() => play.evaluate((a: HTMLAudioElement, old) =>
    a.src.startsWith("blob:") && a.src !== old && a.currentTime > .6 && !a.paused, before),
    { timeout: 20_000 }).toBe(true);
  await play.evaluate((a: HTMLAudioElement) => a.pause());
  await guest.getByRole("button", { name: "Solo" }).click();
  await guest.getByRole("button", { name: "Try 9 dB" }).click();
  await expect(guest.getByLabel("Reduce bleed (dB)")).toHaveValue("9");
  await guest.getByRole("button", { name: "Mute" }).click();
  await expect(guest.getByRole("button", { name: "Mute" })).toHaveAttribute("aria-pressed", "true");
  await guest.getByRole("button", { name: "Mute" }).click();
  await guest.getByLabel("Gain (dB)").fill("-3");
  const [saved] = await Promise.all([
    page.waitForResponse((r) => r.request().method() === "PUT" && r.url().endsWith("/mix/settings"),
      { timeout: 30_000 }),
    panel.getByRole("button", { name: "Save controls" }).click(),
  ]);
  expect(saved.status()).toBe(200);
  expect((await saved.json()).tracks[1]).toMatchObject({ gain_db: -3, mute: false, solo: false, bleed_db: 9 });
  await expect(page.getByText("Mix settings saved")).toBeVisible();
  await fit(page);
  await page.reload();
  await panel.locator("summary").first().click();
  await expect(guest.getByLabel("Gain (dB)")).toHaveValue("-3");
  await expect(guest.getByLabel("Reduce bleed (dB)")).toHaveValue("9");
  await panel.getByRole("button", { name: "Export mix and stems" }).click();
  const archive = panel.getByRole("link", { name: /Download mix and stems/ });
  await expect(archive).toBeVisible({ timeout: 90_000 });
  const zip = await page.request.get((await archive.getAttribute("href"))!);
  expect((await zip.body()).subarray(0, 2).toString()).toBe("PK");
  const manifest = panel.getByRole("link", { name: "manifest.json" });
  const report = await (await page.request.get((await manifest.getAttribute("href"))!)).json();
  expect(report.tracks[1]).toMatchObject({ gain_db: -3, mute: false, solo: false, bleed_db: 9 });
  expect(report.tracks[1].offset_s * 1000).toBeCloseTo(-120, 0);
  expect(Math.abs(report.tracks[1].drift_ppm - 118)).toBeLessThan(20);
  expect(report.tracks[1].leak_seconds).toBeGreaterThan(4);
  expect(report.rate).toBe(48000);
  await fit(page);
});

test("new voice modules are optional, preview a scan suggestion then verify the exported edits", async ({ page }, info) => {
  const file = info.outputPath("Spoken.wav");
  execFileSync(PYTHON, ["-c", `
import sys, numpy as np, soundfile as sf
from tests.test_voice_repairs import scene
sr = 48000
x = np.concatenate([scene(sr, event)[0] for event in ('mouth', 'plosive', 'sibilance')])
t = np.arange(len(x)) / sr
x[:,1] += .03*np.sin(2*np.pi*60*t) + .012*np.sin(2*np.pi*120*t)
sf.write(sys.argv[1], x, sr, subtype='PCM_24')
`, file], { cwd: ".." });
  await create(page, [file]);
  const controls = ["Mains hum", "Mouth clicks", "Plosives", "Sibilance"];
  const toggle = (name: string) => page.getByRole("switch", { name, exact: true });
  await expect(toggle("Mouth clicks")).toBeEnabled({ timeout: 60_000 });
  for (const name of controls) await expect(toggle(name)).not.toBeChecked();
  for (const name of ["Glitch repair", "Declip"]) await toggle(name).uncheck();
  await page.getByText("Try a section", { exact: true }).click();
  const marker = page.getByLabel("Choose a suspected spot and enable its module");
  await marker.selectOption("0");
  await expect(toggle("Mouth clicks")).toBeChecked();
  await page.getByRole("button", { name: "Run trial" }).click();
  await expect(page.getByRole("button", { name: "Trial result" })).toBeVisible({ timeout: 60_000 });
  for (const name of controls) await toggle(name).check();
  const hum = page.locator(".mod-card-wrap").filter({ has: toggle("Mains hum") });
  await hum.locator(".mod-settings-toggle").click();
  await hum.getByLabel("Strength (%)").fill("81");
  await expect(page.getByText(/Range or settings changed/)).toBeVisible();
  await fit(page);
  const complete = page.waitForResponse((r) => r.url().endsWith("/run") && r.request().method() === "POST");
  await page.locator(".topbar").getByRole("button", { name: "Start repair" }).click();
  expect((await (await complete).json()).modules).toEqual(["hum", "mouth", "plosive", "sibilance"]);
  await expect(page.locator(".ws-play")).toBeVisible({ timeout: 90_000 });
  const pid = page.url().split("/").at(-1);
  const details = await (await page.request.get("/api/projects/" + pid)).json();
  expect(details.params.hum.strength).toBe(81);
  const edits = await (await page.request.get("/api/projects/" + pid + "/fixes")).json();
  expect(new Set(edits.fixes.map((f: {module: string}) => f.module))).toEqual(new Set(["hum", "mouth", "plosive", "sibilance"]));
  expect(edits.fixes.find((f: {module: string}) => f.module === "mouth").editable).toBe(true);
  const response = await page.request.post("/api/projects/" + pid + "/export", { data: { float: false } });
  expect(response.ok()).toBe(true);
  const { files } = await response.json();
  const urls = Object.fromEntries(files.map((f: { kind: string; url: string }) => [f.kind, f.url]));
  const csv = await (await page.request.get(urls.csv)).text();
  for (const name of ["hum", "mouth", "plosive", "sibilance"]) expect(csv).toContain(name);
  const wav = await (await page.request.get(urls.repaired)).body();
  expect(wav.subarray(0, 4).toString()).toBe("RIFF");
  expect(wav.readUInt32LE(24)).toBe(48000);
  await fit(page);
});
