// From web/ after npm ci and npx playwright install chromium, in separate terminals:
//   python3 dev/server.py --scenario guide --port 8184 --strict --display-frames ../.pio/display-frames
//   node dev/guide.cjs [existing output directory]
// The default replaces the English guide screenshots. All external requests are blocked.
const { chromium, expect } = require("@playwright/test");
const path = require("node:path");
const out = process.argv[2] || path.resolve(__dirname, "../../docs/software/firmware/classic");
const origin = "https://127.0.0.1:8184";

async function capture(browser) {
  const page = await browser.newPage({
    locale: "en-GB",
    timezoneId: "Europe/Berlin",
    viewport: { width: 375, height: 812 },
    isMobile: true,
    hasTouch: true,
    colorScheme: "light",
    reducedMotion: "reduce",
    ignoreHTTPSErrors: true,
  });
  page.setDefaultTimeout(12000);
  await page.route("**/*", (route) =>
    new URL(route.request().url()).origin === origin ? route.continue() : route.abort(),
  );
  await page.addInitScript(() => localStorage.setItem("obs.lastCheck", String(Date.now())));
  const errors = [];
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("response", (r) => {
    if (!r.ok() && r.url().startsWith(origin)) errors.push(r.status() + " " + r.url());
  });
  async function shot(key) {
    await expect(page.locator("#view")).not.toBeEmpty();
    await expect(page.locator("#notice")).toBeEmpty();
    await expect.poll(() => page.evaluate(() => document.documentElement.scrollWidth)).toBe(375);
    await page.screenshot({ path: path.join(out, key + ".png"), animations: "disabled" });
    console.log(key);
  }
  await page.goto(origin + "/");
  await expect(page.locator(".file").first()).toContainText("km");
  await expect(page.locator(".folder-count").nth(1)).toHaveText("1");
  await expect(page.locator(".file").last()).toContainText("Header only");
  await shot("tracks");
  await page.locator("#power").click();
  await shot("power");
  await page.getByRole("dialog").getByText("Cancel").click();
  await page.getByText("Analyze", { exact: true }).first().click();
  const frame = page.frameLocator("iframe");
  await expect(frame.locator("#workspace")).toBeVisible();
  await expect(page.getByText("Exit expanded view")).toBeVisible();
  await shot("analysis");
  await frame.locator('[data-view="events"]').click();
  const events = frame.locator('[data-panel="events"] tbody tr');
  await expect(events).toHaveCount(4);
  await shot("events");
  await events.first().click();
  await expect(frame.locator(".event-bar")).toContainText("82 cm");
  await shot("event");
  await page.getByText("Exit expanded view").click();
  for (const key of [
    "settings",
    "wifi",
    "portal",
    "bike",
    "display",
    "bluetooth",
    "privacy",
    "maps",
    "security",
    "backup",
    "update",
    "more",
    "device",
    "selftest",
    "gps",
    "serial",
    "sd",
    "about",
  ]) {
    await page.goto(origin + "/#" + key);
    await expect(page.locator("#view")).not.toBeEmpty();
    if (key === "privacy") {
      await page.getByText("Use OBS position").first().click();
      await expect(page.locator("input[name=lat]").first()).toHaveValue("48.76298");
      page.once("dialog", (d) => d.accept());
    }
    if (key === "security")
      await expect(page.locator(".fingerprint")).toContainText("0123456789abcdef");
    if (key === "bike") await expect(page.locator(".grip strong").first()).toHaveText("82 cm");
    if (key === "gps") await expect(page.locator("#view")).toContainText("48.76298");
    if (key === "selftest") {
      await expect(page.locator("#view")).toContainText("SSD1306");
      await expect(page.locator("#view")).toContainText("Received");
    }
    if (key === "sd") await expect(page.locator(".file")).toHaveCount(2);
    if (key === "update") {
      await expect(page.locator("#view")).toContainText("Release list unavailable");
      await page.getByText("Install from file").first().click();
    }
    if (key === "display") {
      await page.setViewportSize({ width: 375, height: 1310 });
      await expect(page.locator("canvas.display-frame")).toBeVisible();
    }
    await shot(key);
    if (key === "display") {
      // Fit the whole key above the fixed navigation bar.
      await page.setViewportSize({ width: 544, height: 1850 });
      const legend = page.locator(".display-legend");
      await legend.locator("summary").click();
      await expect(legend.locator("canvas").first()).toBeVisible();
      await legend.screenshot({ path: path.join(out, "display-icons.png") });
      await page.setViewportSize({ width: 375, height: 812 });
    }
  }
  expect(errors).toEqual([]);
}
(async () => {
  const browser = await chromium.launch();
  try {
    await capture(browser);
  } finally {
    await browser.close();
  }
})().catch((error) => {
  console.error(error.message);
  process.exitCode = 1;
});
