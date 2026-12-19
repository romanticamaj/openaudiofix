import { execFileSync } from "node:child_process";
import { expect, test } from "@playwright/test";

const PYTHON = process.env.AFIX_PYTHON ?? (process.platform === "win32" ? ".venv/Scripts/python.exe" : ".venv/bin/python");

test("multitrack: New project → two files → Next → one group → start all → switch tracks → export all", async ({ page }, info) => {
  const files = ["Ep9_host.wav", "Ep9_guest.wav"].map((n) => info.outputPath(n));
  for (const f of files) {
    execFileSync(PYTHON, ["-c", `from tests.regression.public_cases import write_case; write_case('glitch', r'''${f}''')`],
      { cwd: "..", env: { ...process.env, PYTHONUTF8: "1" } });
  }

  await page.goto("/");
  await page.locator(".topbar").getByRole("button", { name: "New project" }).click();
  await expect(page).toHaveURL(/#\/new$/);
  await page.getByTestId("file-input").setInputFiles(files);
  await expect(page.getByText("2 tracks · one multitrack project")).toBeVisible();
  await expect(page.getByText(/Uploaded/)).toHaveCount(2, { timeout: 60_000 });
  await page.getByRole("button", { name: /Next/ }).click();
  await expect(page).toHaveURL(/#\/g\/[0-9a-f]{12}$/, { timeout: 60_000 });
  const topbar = page.locator(".topbar");
  await expect(topbar.locator(".rename-name")).toHaveText("Ep9");
  const cards = page.locator(".track-card");
  await expect(cards).toHaveCount(2);
  await expect(cards.locator(".track-name")).toHaveText(["Ep9_host.wav", "Ep9_guest.wav"]);

  const start = topbar.getByRole("button", { name: "Start all" });
  await expect(start).toBeEnabled({ timeout: 90_000 });
  const declip = page.getByRole("switch", { name: /Declip/ });
  if (await declip.isChecked()) await declip.uncheck();
  await start.click();
  const exportAll = topbar.getByRole("button", { name: "Export all" });
  await expect(exportAll).toBeVisible({ timeout: 180_000 });

  // a track page knows its group and its sibling
  await cards.nth(1).getByRole("link", { name: "Open" }).click();
  const tracks = page.getByRole("navigation", { name: "Tracks" });
  await expect(tracks.getByRole("link", { name: /Ep9_guest/ })).toHaveAttribute("aria-current", "page");
  await tracks.getByRole("link", { name: /Ep9_host/ }).click();
  await expect(tracks.getByRole("link", { name: /Ep9_host/ })).toHaveAttribute("aria-current", "page");
  await page.locator(".crumbs").getByRole("link", { name: "Ep9" }).click();

  await exportAll.click();
  const dialog = page.getByRole("dialog", { name: "Export all tracks" });
  await dialog.getByRole("button", { name: "Export all" }).click();
  const links = dialog.getByRole("link", { name: /_afix\.wav$/ });
  await expect(links).toHaveCount(2, { timeout: 60_000 });
  const sizes: number[] = [];
  for (const href of await links.evaluateAll((as) => as.map((a) => a.getAttribute("href")!))) {
    const r = await page.request.get(href);
    expect(r.status()).toBe(200);
    sizes.push((await r.body()).length);
  }
  expect(sizes[0]).toBe(sizes[1]); // same source length, same format: the same file size
  const zip = await page.request.get((await dialog.getByRole("link", { name: "Download all (zip)" }).getAttribute("href"))!);
  expect(zip.status()).toBe(200);
  await page.keyboard.press("Escape");

  const listing = page.waitForResponse((r) => r.request().method() === "GET" && r.url().endsWith("/api/projects"), { timeout: 30_000 });
  await page.goto("/");
  const refreshed = await listing;
  expect(refreshed.status()).toBe(200);
  expect((await refreshed.json()).groups.some((g: { name: string }) => g.name === "Ep9")).toBe(true);
  const row = page.locator("tr.group-row", { hasText: "Ep9" });
  await expect(row).toContainText("2 tracks");
  await row.getByRole("button", { name: "Project actions" }).click();
  await page.getByRole("menuitem", { name: "Delete" }).click();
  const deleted = page.waitForResponse((r) => r.request().method() === "DELETE" && r.url().includes("/api/groups/"), { timeout: 60_000 });
  await page.getByRole("menuitem", { name: "Delete for good?" }).click();
  expect((await deleted).status()).toBe(200);
  await expect(row).toHaveCount(0);
});
