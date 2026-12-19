import { defineConfig } from "@playwright/test";
import base from "./playwright.config";

// The GPU suite is explicit. Never download or remove packages from the browser test.
export default defineConfig(base, { testDir: "e2e-gpu", timeout: 420_000, workers: 1 });
