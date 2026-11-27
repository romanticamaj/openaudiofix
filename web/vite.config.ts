/// <reference types="vitest" />
import { defineConfig } from "vite";
import react from "@vitejs/plugin-react";

const API = process.env.AFIX_API ?? "http://127.0.0.1:8765";

export default defineConfig({
  plugins: [react()],
  server: {
    port: 5174,
    proxy: {
      "/api": {
        target: API,
        changeOrigin: true, // Host = the API itself
        // The proxy sends the API's own Host; a request from this dev page carries Origin :5174, which the API's
        // cross-site guard (LocalOnlyMiddleware) would refuse. Only this page's own origin is rewritten: any other
        // site is still passed through as is and refused.
        configure: (proxy) => {
          proxy.on("proxyReq", (req) => {
            const o = req.getHeader("origin");
            if (typeof o === "string" && /^http:\/\/(127\.0\.0\.1|localhost):5174$/.test(o)) req.setHeader("origin", API);
          });
        },
      },
    },
  },
  test: { environment: "jsdom", globals: true, setupFiles: ["src/test/setup.ts"], include: ["src/**/*.test.ts", "src/**/*.test.tsx"] },
});
