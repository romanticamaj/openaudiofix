import { expect, test } from "@playwright/test";
import { resolve } from "node:path";

test("native GPU discovery, self-test, real speech, audition and WAV download", async ({ page }) => {
  await page.addInitScript(() => {
    const Real = window.Audio;
    const w = window as unknown as { __audio: HTMLAudioElement[]; Audio: unknown };
    w.__audio = [];
    w.Audio = function (src?: string) { const a = new Real(src); w.__audio.push(a); return a; };
  });
  const settings = await (await page.request.get("/api/settings")).json();
  expect(settings.export_dir).toBeNull();
  await page.goto("/#/modules");
  const panel = page.locator(".gpu-panel");
  const retest = panel.getByRole("button", { name: "Test again" });
  await expect(panel).toContainText(/Ready · NVIDIA/i, { timeout: 120_000 });
  const verify = page.waitForResponse((r) => r.url().endsWith("/denoise/verify") && r.request().method() === "POST");
  await retest.click();
  expect((await verify).ok()).toBe(true);
  await expect(panel).toContainText(/Running the GPU self-test/, { timeout: 20_000 });
  await expect(panel).toContainText(/Ready · NVIDIA/i, { timeout: 120_000 });
  await page.goto("/#/new");
  await page.getByTestId("file-input").setInputFiles(resolve("../docs/demo/before.mp3"));
  await page.getByRole("button", { name: /Next/ }).click({ timeout: 60_000 });
  const gpu = page.getByRole("switch", { name: "Background repair", exact: true });
  await expect(gpu).toBeEnabled({ timeout: 60_000 });
  for (const name of ["Glitch repair", "Declip"]) await page.getByRole("switch", { name, exact: true }).uncheck();
  await gpu.check();
  const topbar = page.locator(".topbar");
  await topbar.getByRole("button", { name: "Start repair" }).click();
  const play = page.locator(".ws-play");
  await expect(play).toBeVisible({ timeout: 120_000 });
  const pid = page.url().split("/").at(-1);
  const project = await (await page.request.get("/api/projects/" + pid)).json();
  expect(project.modules).toEqual(["denoise"]);
  expect(project.state).toBe("done");
  expect(project.result.models.denoise).toMatch(/MossFormer/i);
  expect(project.jobs).toContainEqual(expect.objectContaining({ device: "gpu", module: "denoise", state: "done" }));
  await page.keyboard.press("2");
  await play.click();
  await expect.poll(() => page.evaluate(() =>
    (window as unknown as { __audio: HTMLAudioElement[] }).__audio.some((a) =>
      a.src.includes("/s0.webm") && !a.paused && a.currentTime > .25)),
  { timeout: 15_000 }).toBe(true);
  await play.click();
  await topbar.getByRole("button", { name: "Export", exact: true }).click();
  const dialog = page.getByRole("dialog", { name: "Export" });
  await dialog.getByRole("button", { name: "Export", exact: true }).click();
  const link = dialog.getByRole("link", { name: /_afix\.wav$/ });
  await expect(link).toBeVisible({ timeout: 30_000 });
  const wav = await (await page.request.get((await link.getAttribute("href"))!)).body();
  expect(wav.subarray(0, 4).toString()).toBe("RIFF");
  expect(wav.readUInt32LE(24)).toBe(48000);
  expect(wav.readUInt16LE(22)).toBe(1);
  expect(wav.readUInt16LE(34)).toBe(24);
  expect(wav.byteLength).toBeGreaterThanOrEqual(480000 * 3 + 44);
});
