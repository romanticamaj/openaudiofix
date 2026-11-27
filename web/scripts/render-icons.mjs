// Renders the PNG app icons from public/icon.svg and public/favicon.svg. Run from web/ after changing an icon:
//   node scripts/render-icons.mjs
import { chromium } from "@playwright/test";
import { readFileSync } from "node:fs";

const OUT = [
  ["public/icon.svg", "public/icon-512.png", 512],
  ["public/icon.svg", "public/icon-1024.png", 1024],
  ["public/icon.svg", "public/apple-touch-icon.png", 180],
  ["public/favicon.svg", "public/favicon-32.png", 32],
];
const b = await chromium.launch();
const p = await b.newPage();
for (const [src, out, size] of OUT) {
  await p.setViewportSize({ width: size, height: size });
  const data = readFileSync(src).toString("base64");
  await p.setContent(`<style>html,body{margin:0;background:transparent}</style><img src="data:image/svg+xml;base64,${data}" width="${size}" height="${size}">`);
  await p.waitForTimeout(100);
  await p.screenshot({ path: out, omitBackground: true });
}
await b.close();
