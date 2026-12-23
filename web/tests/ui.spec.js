const { test, expect } = require("@playwright/test");
const AxeBuilder = require("@axe-core/playwright").default;
test.beforeEach(async ({ page }, testInfo) => {
  page.on("pageerror", (error) => {
    throw error;
  });
  page.on("response", (response) => {
    if (response.status() === 409) throw Error("Overlapping requests: " + response.url());
  });
  await page.route(/^https:/, (route) => route.abort());
  if (!testInfo.title.startsWith("daily"))
    await page.addInitScript(() => localStorage.setItem("obs.automatic", "off"));
});
test("four requests, offline actions and responsive layouts", async ({ page }) => {
  const requests = [];
  page.on("request", (r) => requests.push(r.url()));
  await page.goto("/ui/");
  await expect(page.getByText("Upload all tracks", { exact: false })).toBeVisible();
  expect(requests).toHaveLength(4);
  for (const width of [320, 375, 768, 1024, 1440]) {
    await page.setViewportSize({ width, height: 820 });
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(
      width,
    );
  }
  const audit = await new AxeBuilder({ page }).analyze();
  expect(
    audit.violations.filter((v) => ["serious", "critical"].includes(v.impact)).map((v) => v.id),
  ).toEqual([]);
  await page.getByText("Select all").click();
  const saved = page.waitForEvent("download");
  await page.getByText("Download").click();
  expect((await saved).suggestedFilename()).toMatch(/\.tar$/);
});
test("ride analysis uses recorded echoes", async ({ page }) => {
  await page.goto("/ui/");
  await page.getByText("Analyze").first().click();
  const frame = page.frameLocator("iframe");
  await expect(frame.locator("#workspace")).toBeVisible();
  await expect(frame.locator("header")).toBeHidden();
  await expect(frame.locator("#nav button:visible")).toHaveCount(3);
  await frame.locator('[data-view="measure"]').click();
  await expect(frame.locator('[data-panel="localmap"]')).toBeVisible();
  expect(await page.frames()[1].evaluate(() => window.OBSAnalyzer.data.events.length)).toBe(1);
});
test("settings, diagnostics and GPS", async ({ page }) => {
  await page.goto("/ui/#bike");
  await page.getByLabel("Left (cm)").fill("37");
  await page.getByText("Save", { exact: true }).click();
  await expect(page.locator("#notice")).toHaveText("Saved");
  await expect(page.getByLabel("Left (cm)")).toHaveValue("37");
  await expect(page.getByLabel("Right (cm)")).toHaveValue("30");
  for (const key of [
    "portal",
    "wifi",
    "privacy",
    "bluetooth",
    "display",
    "backup",
    "security",
    "sd",
    "gps",
    "about",
    "update",
    "device",
  ]) {
    await page.goto("/ui/#" + key);
    await expect(page.locator("#view > *").first()).toBeVisible();
    await expect(page.locator("#notice")).not.toHaveClass("error");
  }
  const report = await page.locator("textarea").inputValue();
  expect(report).toContain("M8");
  expect(report).not.toMatch(/192\.0|48\.75|Demo/);
  await page.locator("#language").click();
  await expect(page.locator("h1")).toHaveText("Gerätedetails");
});
test("daily check and unified update", async ({ page }) => {
  await page.route("**/api/v1/status", (r) =>
    r.fulfill({ json: { name: "Test", firmware: "v0.24.99" } }),
  );
  await page.route("https://api.github.com/**", (route) => {
    const project = route.request().url().includes("SensorFlash")
      ? "OpenBikeSensorFlash"
      : "OpenBikeSensorFirmware";
    const name = project.endsWith("Flash") ? "flash.bin" : "firmware.bin";
    return route.fulfill({
      json: [
        {
          tag_name: "v1.0.0",
          assets: [
            {
              name,
              browser_download_url:
                "https://github.com/openbikesensor/" +
                project +
                "/releases/download/v1.0.0/" +
                name,
            },
          ],
        },
      ],
    });
  });
  await page.goto("/ui/");
  await expect(page.locator("#badge")).toBeVisible();
  await page.locator("#badge").click();
  await expect(page.locator("select").first()).toBeVisible();
  page.on("dialog", (d) => d.accept());
  await page.getByRole("button", { name: "Install", exact: true }).first().click({ timeout: 5000 });
  await expect(page.getByText("Installed version verified v1.0.0")).toBeVisible({ timeout: 10000 });
});
test("portal check and sequential file actions", async ({ page }) => {
  await page.goto("/ui/#portal");
  await page.getByText("Check connection").click();
  await expect(page.locator("#notice")).toContainText("API key not tested");
  await page.locator("nav a[href='#tracks']").click();
  const first = page.locator(".file input").first();
  await first.check();
  await page.getByRole("button", { name: "Upload", exact: true }).click();
  await expect(page.getByText("Open portal")).toBeVisible();
  await page.getByText("Uploaded", { exact: true }).click();
  await page.locator(".file input").first().check();
  await expect(page.getByText("Upload again")).toBeVisible();
  page.on("dialog", (d) => d.accept());
  await page.getByText("Restore to root").click();
  await expect(page.getByText("Done")).toBeVisible();
});
test("GPS capture and offline decode", async ({ page }) => {
  await page.goto("/ui/#gps");
  page.on("dialog", (d) => d.accept());
  await page.getByText("GPS serial capture").click();
  await page.getByText("Record up to 60 seconds").click();
  await expect(page.getByText(/Dropped bytes/)).toBeVisible();
  await page.getByText("Stop", { exact: true }).click();
  await page.getByText("Analyze").click();
  await expect(page.frameLocator("iframe").locator("#stats")).toBeVisible();
});
test("missing SD and receiver, validation and offline updates", async ({ page }) => {
  await page.route("**/api/v1/tracks?*", (r) =>
    r.fulfill({ status: 503, json: { error: "storage" } }),
  );
  await page.route("**/api/v1/gps", (r) =>
    r.fulfill({ json: { Alive: false, Fix: false, Satellites: 0 } }),
  );
  await page.goto("/ui/");
  await expect(page.locator("#notice")).toHaveClass("error");
  await page.goto("/ui/#gps");
  await expect(page.getByText("No receiver response")).toBeVisible();
  await page.goto("/ui/#update");
  await expect(page.getByText(/Release list unavailable/).first()).toBeVisible();
  await page.goto("/ui/#bike");
  await page.getByLabel("Left (cm)").fill("-1");
  await page.getByRole("button", { name: "Save", exact: true }).click();
  await expect(page.locator("input:invalid")).toHaveCount(1);
});
test("German settings and file views fit a narrow phone", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 710 });
  await page.goto("/ui/#settings");
  await page.locator("#language").click();
  for (const key of [
    "settings",
    "wifi",
    "bike",
    "privacy",
    "portal",
    "display",
    "security",
    "backup",
    "tracks",
    "device",
    "gps",
    "update",
  ]) {
    await page.goto("/ui/#" + key);
    await expect(page.locator("#view > *").first()).toBeVisible();
    expect(
      await page.evaluate(() => document.documentElement.scrollWidth),
      key,
    ).toBeLessThanOrEqual(320);
  }
});
test("upload all processes each pending track once", async ({ page }) => {
  const seen = [];
  await page.route("**/api/v1/tracks/upload", (route) => {
    seen.push(new URLSearchParams(route.request().postData()).get("path"));
    return route.fulfill({ json: { moved: true } });
  });
  await page.goto("/ui/");
  await page.getByText(/Upload all tracks/).click();
  await expect(page.getByText("Done", { exact: false })).toHaveCount(3);
  expect(new Set(seen).size).toBe(3);
});

test("a new privacy zone can start with the map or the OBS position", async ({ page }) => {
  let tiles = 0;
  await page.route(/^https:\/\/tile\.openstreetmap\.org/, (route) => {
    tiles++;
    return route.abort();
  });
  page.on("dialog", (d) => d.accept());
  await page.goto("/ui/#privacy");
  const form = page.locator("form").last();
  await expect(form.getByLabel("Latitude")).toHaveValue("");
  expect(tiles).toBe(0);
  await form.getByText("Choose on map").click();
  await form.locator("canvas").click();
  await expect(form.getByLabel("Latitude")).not.toHaveValue("");
  await form.getByText("Use OBS position").click();
  await expect(form.getByLabel("Latitude")).toHaveValue("48.75");
});
