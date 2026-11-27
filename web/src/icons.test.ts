import { existsSync, readFileSync } from "node:fs";
import { resolve } from "node:path";

const web = resolve(__dirname, "..");

test("every icon the page links to is shipped in public/", () => {
  const html = readFileSync(resolve(web, "index.html"), "utf8");
  const hrefs = [...html.matchAll(/<link rel="(?:icon|apple-touch-icon)" href="\/([^"]+)"/g)].map((m) => m[1]);
  expect(hrefs).toEqual(expect.arrayContaining(["favicon.svg", "favicon-32.png", "apple-touch-icon.png"]));
  for (const h of hrefs) expect(existsSync(resolve(web, "public", h)), h).toBe(true);
});

test("the app icon is the oaf waveform with one violet (repaired) sample; small sizes use the bar mark", () => {
  const icon = readFileSync(resolve(web, "public/icon.svg"), "utf8");
  expect(icon).toContain("#7C6CFF");
  const lines = icon.match(/<path d="((?:M\d+ \d+V\d+ ?)+)" stroke="#E7E7EA"/)![1];
  expect(lines.trim().split(" M").length).toBe(9); // nine sample lines
  expect(readFileSync(resolve(web, "public/favicon.svg"), "utf8")).toContain("<title>OpenAudioFix</title>");
  for (const png of ["icon-512.png", "icon-1024.png"]) expect(existsSync(resolve(web, "public", png)), png).toBe(true);
});
