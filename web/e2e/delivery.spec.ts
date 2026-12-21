import { execFileSync } from "node:child_process";
import { expect, test, type Page } from "@playwright/test";

const PYTHON = process.env.AFIX_PYTHON ?? (process.platform === "win32" ? ".venv/Scripts/python.exe" : ".venv/bin/python");

async function fit(page: Page) {
  for (const width of [320, 390, 760, 1440]) {
    await page.setViewportSize({ width, height: 850 });
    await page.evaluate(() => document.fonts.ready);
    expect(await page.evaluate(() => document.documentElement.scrollWidth), "width " + width).toBeLessThanOrEqual(width);
  }
}

test("mix only with one original microphone → loudness and delivery copy → queued decisions → lossless loop", async ({ page }, info) => {
  const files = [info.outputPath("Host.wav"), info.outputPath("Guest.wav")];
  execFileSync(PYTHON, ["-c", `
import sys, numpy as np, soundfile as sf
from tests.test_voice_repairs import scene
take = np.concatenate([scene(48000, 'mouth')[0]] * 3)
for path in sys.argv[1:]:
    sf.write(path, take, 48000, subtype='PCM_24')
`, ...files], { cwd: ".." });
  await page.goto("/#/new");
  await page.getByTestId("file-input").setInputFiles(files);
  await page.getByRole("button", { name: /Next/ }).click({ timeout: 60_000 });
  const mouth = page.getByRole("switch", { name: "Mouth clicks", exact: true });
  await expect(mouth).toBeEnabled({ timeout: 60_000 });
  await mouth.check();
  await page.getByRole("button", { name: "Start all", exact: true }).click();
  await expect(page.getByRole("button", { name: "Export all", exact: true })).toBeVisible({ timeout: 90_000 });
  const group = page.url();

  // The host stays original, the guest uses its repair, and only the mix is written.
  const panel = page.locator(".mix-panel");
  await panel.locator("summary").first().click();
  await panel.getByRole("group", { name: "Host.wav" }).getByLabel("This microphone uses").selectOption("original");
  await expect(panel.getByText(/needs .+ while exporting/)).toHaveCount(2);
  await expect(panel.getByText(/ free$/)).toBeVisible();
  await panel.getByLabel(/Mix only/).check();
  await panel.getByRole("button", { name: "Export mix only" }).click();
  const mix = panel.getByRole("link", { name: "mix.wav" });
  await expect(mix).toBeVisible({ timeout: 90_000 });
  await expect(panel.getByRole("link", { name: /Download mix and stems/ })).toHaveCount(0);
  await expect(panel.getByText(/Integrated -\d+\.\d LUFS · true peak -?\d+\.\d dBTP · sample peak -\d+\.\d dBFS/)).toBeVisible();
  const before = await (await page.request.get((await mix.getAttribute("href"))!)).body();

  await panel.getByLabel("Target LUFS").fill("-20");
  await panel.getByRole("button", { name: "Save a delivery copy" }).click();
  const copy = panel.getByRole("link", { name: "mix_-20LUFS_-1dBTP.wav" });
  await expect(copy).toBeVisible({ timeout: 60_000 });
  const levelled = await page.request.get((await copy.getAttribute("href"))!);
  expect(levelled.status()).toBe(200);
  expect((await levelled.body()).length).toBe(before.length);
  expect((await (await page.request.get((await mix.getAttribute("href"))!)).body()).equals(before)).toBe(true);
  // Markers cover the repaired microphone only.
  const marks = await page.request.get((await panel.getByRole("link", { name: /Repair markers \(CSV,/ }).getAttribute("href"))!);
  const lines = (await marks.text()).trim().split(/\r?\n/).slice(1);
  expect(lines.length).toBeGreaterThan(1);
  expect(lines.every((line) => line.split(",")[6] === "Guest.wav")).toBe(true);
  await fit(page);

  // Two decisions, one run.
  await page.locator(".track-card").nth(1).getByRole("link", { name: "Open" }).click();
  const rows = page.locator(".fx-row");
  await expect(rows.first()).toBeVisible({ timeout: 30_000 });
  for (const i of [0, 1]) {
    await rows.nth(i).click();
    await page.getByRole("button", { name: "Queue: keep original" }).click();
  }
  await expect(page.getByText("2 decisions not applied yet")).toBeVisible();
  const sent = page.waitForResponse((r) => r.request().method() === "PATCH" && r.url().endsWith("/review/batch"));
  await page.getByRole("button", { name: "Apply all 2" }).click();
  expect((await sent).status()).toBe(200);
  await expect(page.getByLabel("Kept original")).toHaveCount(2, { timeout: 90_000 });
  await expect(page.getByText(/not applied yet/)).toHaveCount(0);
  await expect(page.getByText("Previous versions (1)")).toBeVisible();

  // The earlier mix used the previous repair of this microphone.
  await page.goto(group);
  await page.locator(".mix-panel summary").first().click();
  await expect(page.locator(".mix-panel").getByText(/The tracks or their repairs have changed/)).toBeVisible();

  // Uncompressed comparison of a looped section.
  await page.locator(".track-card").nth(1).getByRole("link", { name: "Open" }).click();
  await expect(rows.first()).toBeVisible({ timeout: 30_000 });
  await rows.nth(2).click();
  await page.getByRole("button", { name: /^Loop section/ }).click();
  const clips: string[] = [];
  page.on("response", (r) => { if (r.url().includes("/clip.wav") && r.status() === 200) clips.push(new URL(r.url()).searchParams.get("src")!); });
  await page.getByRole("button", { name: "Compare this section losslessly" }).click();
  await expect(page.getByText(/held in memory, nothing written to disk/)).toBeVisible({ timeout: 30_000 });
  expect(clips.sort()).toEqual(["d_chain", "final", "original"]);
  const choice = page.getByRole("group", { name: "Compare this section losslessly" });
  await choice.getByRole("button", { name: "Difference" }).click();
  await expect(choice.getByRole("button", { name: "Difference" })).toHaveAttribute("aria-pressed", "true");
  const [download] = await Promise.all([page.waitForEvent("download"), page.getByRole("link", { name: "Download this section (WAV)" }).click()]);
  expect(download.suggestedFilename()).toMatch(/^d_chain_.+\.wav$/);
  await page.getByRole("button", { name: "End lossless compare" }).click();
  await expect(page.getByText(/held in memory/)).toHaveCount(0);
  await fit(page);
});
