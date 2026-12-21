// Optional offline page smoke test with the web project's installed Playwright.
const { createRequire } = require("node:module");
const { pathToFileURL } = require("node:url");
const path = require("node:path");
const fs = require("node:fs");
const fromWeb = createRequire(path.resolve(__dirname, "../../web/package.json"));
const { chromium, expect } = fromWeb("@playwright/test");

async function main() {
  const folder = path.resolve(process.argv[2] || "build/audition");
  const url = pathToFileURL(path.join(folder, "OpenAudioFix-Voice.html")).href;
  const browser = await chromium.launch({ headless: true });
  try {
    for (const [width, height] of [[1440, 970], [390, 844]]) {
      const page = await browser.newPage({ viewport: { width, height }, acceptDownloads: true });
      const errors = [];
      page.on("pageerror", err => errors.push(err.message));
      await page.route(/^https?:/, route => {
        errors.push(route.request().url());
        return route.abort();
      });
      await page.goto(url);
      expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(width);
      const play = page.locator("#play");
      const tabs = page.locator(".tabs button");
      const seek = page.locator(".scrub");
      const position = async () => Number(await seek.inputValue());
      await play.click();
      await expect(play).toHaveAttribute("aria-label", "暫停");
      await expect.poll(position).toBeGreaterThan(.12);
      const before = await position();
      await tabs.nth(1).click();
      expect(await position()).toBeGreaterThanOrEqual(before);
      await page.keyboard.press("3");
      await expect(tabs.nth(2)).toHaveAttribute("aria-pressed", "true");
      await page.locator(".events button").nth(3).click();
      await expect(page.locator("#loop")).toHaveAttribute("aria-pressed", "true");
      // Observe an actual wrap into the selected cue instead of assuming a wall-clock tick.
      await page.waitForFunction(() => Number(document.querySelector(".scrub").value) >= 6.15);
      await page.waitForFunction(() => {
        const t = Number(document.querySelector(".scrub").value);
        return t >= 5.3 && t < 5.8;
      });
      await page.screenshot({ path: path.join(folder, "audition-" + width + ".png"), fullPage: true });
      await play.click();
      const paused = await position();
      await expect(play).toHaveAttribute("aria-label", "播放");
      await page.waitForTimeout(150);
      expect(await position()).toBe(paused);
      await seek.fill("7.32");
      expect(await position()).toBe(7.32);
      await expect(page.locator("#loop")).toHaveAttribute("aria-pressed", "false");
      await tabs.nth(3).click();
      await expect(tabs.nth(3)).toHaveAttribute("aria-pressed", "true");
      await page.locator("summary").first().click();
      expect(await page.locator("img").evaluate(el => el.naturalWidth)).toBeGreaterThan(500);
      await page.locator("summary").last().click();
      for (const name of ["input", "processed", "difference", "reference"]) {
        const next = page.waitForEvent("download");
        await page.locator('a[download="OpenAudioFix-' + name + '.wav"]').click();
        const file = await next;
        const original = fs.readFileSync(path.join(folder, name + ".wav"));
        expect(fs.readFileSync(await file.path()).equals(original)).toBe(true);
      }
      expect(errors).toEqual([]);
      console.log(width, "PASS offline playback, same-position switching, loop, seek and four WAV downloads");
      await page.close();
    }
  } finally {
    await browser.close();
  }
}
main().catch(err => { console.error(err); process.exitCode = 1; });
