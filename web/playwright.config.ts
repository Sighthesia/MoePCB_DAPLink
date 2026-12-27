import { defineConfig } from "@playwright/test";
export default defineConfig({
  testDir: "tests",
  workers: 1,
  use: {
    baseURL: "http://127.0.0.1:4177/moepcb/",
    launchOptions: {
      args: ["--enable-unsafe-swiftshader"],
      executablePath: process.env.CHROMIUM,
    },
  },
  webServer: { command: "node tests/server.mjs", port: 4177 },
});
