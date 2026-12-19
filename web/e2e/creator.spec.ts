import { execFileSync } from "node:child_process";
import { expect, test, type Page } from "@playwright/test";

function tone(file: string, sr: number, seconds: number, video = false) {
  execFileSync("ffmpeg", ["-loglevel", "error", "-y",
    ...(video ? ["-f", "lavfi", "-i", `testsrc2=size=160x90:rate=24:duration=${seconds}`] : []),
    "-f", "lavfi", "-i", `sine=frequency=770:sample_rate=${sr}:duration=${seconds}`,
    ...(video ? ["-c:v", "mpeg4", "-c:a", "aac"] : ["-c:a", "pcm_s24le"]), file]);
  return file;
}

async function chooseGlitch(page: Page) {
  await page.getByRole("switch", { name: /Glitch repair/ }).check({ timeout: 60_000 });
  await page.getByRole("switch", { name: /Declip/ }).uncheck();
}

async function fits(page: Page) {
  for (const width of [320, 390, 768, 1440]) {
    await page.setViewportSize({ width, height: 820 });
    await page.evaluate(() => document.fonts.ready);
    expect(await page.evaluate(() => document.documentElement.scrollWidth), "viewport " + width).toBeLessThanOrEqual(width);
  }
}

test("independent batch → save and apply a preset → summary, ZIP and separate loudness copy", async ({ page }, info) => {
  const files = [tone(info.outputPath("Interview_A.wav"), 44100, 1.2), tone(info.outputPath("Interview_B.wav"), 48000, 2.4)];
  await page.goto("/#/new");
  await page.getByTestId("file-input").setInputFiles(files);
  await page.getByRole("button", { name: "Independent files" }).click();
  await expect(page.getByText("2 independent files")).toBeVisible();
  await page.getByRole("button", { name: /Next/ }).click({ timeout: 60_000 });
  await chooseGlitch(page);
  await page.getByText("Repair presets", { exact: true }).click();
  await page.getByLabel("Preset name").fill("Interview");
  await page.getByRole("button", { name: "Save current choices" }).click();
  const preset = page.getByRole("link", { name: "JSON", exact: true });
  const doc = await (await page.request.get((await preset.getAttribute("href"))!)).json();
  expect(doc.modules).toEqual(["glitch"]);
  await page.reload();
  await page.getByText("Repair presets", { exact: true }).click();
  await page.getByLabel("Choose a preset").selectOption({ label: "Interview" });
  await page.getByRole("switch", { name: /Declip/ }).check();
  await page.getByRole("button", { name: "Apply", exact: true }).click();
  await expect(page.getByRole("switch", { name: /Declip/ })).not.toBeChecked();
  await fits(page);
  const top = page.locator(".topbar");
  await top.getByRole("button", { name: "Start batch" }).click();
  await expect(page.getByText("2 / 2 files completed")).toBeVisible({ timeout: 90_000 });
  const report = page.getByRole("link", { name: "Download summary and errors" });
  const summary = await (await page.request.get((await report.getAttribute("href"))!)).json();
  expect(summary.files.map((f: { state: string }) => f.state)).toEqual(["done", "done"]);
  await top.getByRole("button", { name: "Export completed files" }).click();
  const dialog = page.getByRole("dialog");
  await dialog.getByRole("button", { name: "Export completed files" }).click();
  await expect(dialog.getByRole("link", { name: /_afix\.wav$/ })).toHaveCount(2, { timeout: 60_000 });
  const zip = await dialog.getByRole("link", { name: "Download all (zip)" }).getAttribute("href");
  expect((await page.request.get(zip!)).status()).toBe(200);
  await page.keyboard.press("Escape");
  await page.locator(".track-card").first().getByRole("link", { name: "Open" }).click();
  await page.getByText("Loudness and delivery copy").click();
  await expect(page.getByRole("navigation", { name: "Tracks" })).toHaveCount(0);
  await page.getByRole("button", { name: "Measure before and after" }).click();
  await page.getByLabel("Target LUFS").fill("-18");
  await page.getByRole("button", { name: "Save WAV copy" }).click();
  const wav = page.locator(".delivery-link a");
  await expect(wav).toContainText("-18LUFS", { timeout: 30_000 });
  expect((await (await page.request.get((await wav.getAttribute("href"))!)).body()).subarray(0, 4).toString()).toBe("RIFF");
  await fits(page);
  const project = page.url();
  await page.goto("/#/settings");
  await page.getByLabel("Language").selectOption("zh-TW");
  await page.goto(project);
  await page.getByText("響度分析與發佈副本").click();
  await page.getByRole("button", { name: "分析修復前後" }).click();
  await expect(page.getByText("整體 LUFS")).toBeVisible();
  await fits(page);
});

test("video → bounded A/B trial → stale selection → full repair → remuxed MP4", async ({ page }, info) => {
  const file = tone(info.outputPath("Movie.mp4"), 48000, 3, true);
  await page.goto("/#/new");
  await page.getByTestId("file-input").setInputFiles(file);
  await page.getByRole("button", { name: /Next/ }).click({ timeout: 60_000 });
  await chooseGlitch(page);
  await page.getByText("Try a section", { exact: true }).click();
  await page.getByLabel("Start (s)", { exact: true }).fill("0.5");
  await page.getByLabel("End (s)", { exact: true }).fill("1.5");
  await page.getByRole("button", { name: "Run trial" }).click();
  const panel = page.locator(".creator-panel");
  const position = panel.getByRole("slider", { name: "Trial position" });
  await expect(position).toHaveAttribute("max", "1", { timeout: 60_000 });
  await panel.getByRole("button", { name: "Trial result" }).click();
  await expect.poll(async () => Number(await position.inputValue())).toBeGreaterThan(0.05);
  await panel.getByRole("button", { name: "Original" }).click();
  await expect(panel.getByRole("button", { name: "Original" })).toHaveAttribute("aria-pressed", "true");
  await panel.getByRole("button", { name: /A\/B/ }).click();
  await expect(panel.getByRole("button", { name: "Trial result" })).toHaveAttribute("aria-pressed", "true");
  await fits(page);
  await page.getByLabel("End (s)", { exact: true }).fill("2");
  await expect(position).toHaveCount(0);
  await expect(page.getByText(/Range or settings changed/)).toBeVisible();
  await page.locator(".topbar").getByRole("button", { name: "Start repair" }).click();
  await page.getByRole("button", { name: "Save repaired video" }).click({ timeout: 90_000 });
  const movie = page.locator(".delivery-link a");
  await expect(movie).toContainText("_afix.mp4", { timeout: 60_000 });
  const response = await page.request.get((await movie.getAttribute("href"))!);
  expect((await response.body()).subarray(4, 8).toString()).toBe("ftyp");
});
