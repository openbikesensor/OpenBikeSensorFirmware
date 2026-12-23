const { defineConfig } = require("@playwright/test");
const baseURL = "https://127.0.0.1:8183" + (process.env.OBS_UI_ROOT === "1" ? "/" : "/ui/");
module.exports = defineConfig({
  testDir: "tests",
  workers: 1,
  reporter: "line",
  webServer: {
    command: "python3 dev/server.py --port 8183 --strict --delay 10",
    ignoreHTTPSErrors: true,
    url: baseURL,
  },
  use: { ignoreHTTPSErrors: true, baseURL },
  projects: ["chromium", "firefox", "webkit"].map((browserName) => ({
    name: browserName,
    use: { browserName },
  })),
});
