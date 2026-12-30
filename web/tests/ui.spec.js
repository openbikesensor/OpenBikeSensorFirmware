const { test, expect } = require("@playwright/test");
const AxeBuilder = require("@axe-core/playwright").default;
async function checkAccessibility(page) {
  const audit = await new AxeBuilder({ page }).analyze();
  expect(
    audit.violations.filter((v) => ["serious", "critical"].includes(v.impact)).map((v) => v.id),
  ).toEqual([]);
}
test.beforeEach(async ({ page }, testInfo) => {
  page.on("pageerror", (error) => {
    throw error;
  });
  page.on("response", (response) => {
    if (response.status() === 429) throw Error("Overlapping requests: " + response.url());
  });
  await page.route(/^https:/, (route) =>
    new URL(route.request().url()).origin === "https://127.0.0.1:8183"
      ? route.continue()
      : route.abort(),
  );
  if (!testInfo.title.startsWith("daily"))
    await page.addInitScript(() => localStorage.setItem("obs.automatic", "off"));
});
test("four requests, offline actions and responsive layouts", async ({ page }) => {
  const requests = [];
  page.on("request", (r) => requests.push(r.url()));
  await page.goto("./");
  await expect(page.getByText("Upload all tracks", { exact: false })).toBeVisible();
  expect(requests).toHaveLength(4);
  for (const width of [320, 375, 768, 1024, 1440]) {
    await page.setViewportSize({ width, height: 820 });
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(
      width,
    );
  }
  await checkAccessibility(page);
  const select = page.getByRole("button", { name: "Select all", exact: true });
  await page.locator(".file input").first().check();
  await select.click();
  await expect(page.locator(".file input:not(:checked)")).toHaveCount(0);
  await page.getByRole("button", { name: "Deselect all" }).click();
  await expect(page.locator(".file input:checked")).toHaveCount(0);
  await select.click();
  const saved = page.waitForEvent("download");
  await page.getByText("Download").click();
  expect((await saved).suggestedFilename()).toMatch(/\.tar$/);
});
test("ride analysis uses recorded echoes", async ({ page }) => {
  await page.goto("./");
  await page.getByText("Analyze").first().click();
  const frame = page.frameLocator("iframe");
  await expect(frame.locator("#workspace")).toBeVisible();
  await checkAccessibility(page);
  await page.getByText("Expand analyzer").click();
  await expect(frame.locator("#selection")).toBeHidden();
  await frame.getByText("Timeline and playback").click();
  await expect(frame.locator("#selection")).toBeVisible();
  await page.getByText("Exit expanded view").click();
  await expect(frame.locator("header")).toBeHidden();
  await expect(frame.locator("#nav button:visible")).toHaveCount(3);
  await frame.locator('[data-view="measure"]').click();
  await expect(frame.locator('[data-panel="localmap"]')).toBeVisible();
  expect(await page.frames()[1].evaluate(() => window.OBSAnalyzer.data.events.length)).toBe(1);
});
test("settings, diagnostics and GPS", async ({ page }) => {
  await page.goto("./#bike");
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
    await page.goto("./#" + key);
    await expect(page.locator("#view > *").first()).toBeVisible();
    await expect(page.locator("#notice")).not.toHaveClass("error");
  }
  const report = await page.locator("textarea").inputValue();
  expect(report).toContain("M8");
  expect(report).not.toMatch(/192\.0|48\.75|Demo/);
  await page.locator("#language").click();
  await expect(page.locator("h1")).toHaveText("Gerätedetails");
});
async function mockReleases(page) {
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
}

test("legacy firmware needs an exact OBS version header and links to the original UI", async ({
  page,
}) => {
  await mockReleases(page);
  await page.goto("./#update");
  const install = page.getByRole("button", { name: "Install", exact: true }).first();
  await expect(install).toBeVisible();
  let reads = 0;
  await page.route("**/api/v1/update/firmware", (r) =>
    r.fulfill({ status: 202, json: { ok: true } }),
  );
  await page.route("**/api/v1/update/status", (r) =>
    r.fulfill({
      status: 404,
      headers: { Server: ++reads === 1 ? "OBS/v1.0.01" : "OBS/v1.0.0" },
      body: "Not Found",
    }),
  );
  page.on("dialog", (d) => d.accept());
  await install.click();
  await expect(page.getByText("Installed version verified v1.0.0")).toBeVisible({ timeout: 10000 });
  expect(reads).toBe(2);
  await expect(
    page.locator("#view").getByRole("link", { name: "Original interface" }),
  ).toHaveAttribute("href", "/");
  await expect(install).toHaveCount(0);
});

test("daily check and unified update", async ({ page }) => {
  await page.route("**/api/v1/status", (r) =>
    r.fulfill({ json: { name: "Test", firmware: "v0.24.99" } }),
  );
  await mockReleases(page);
  await page.goto("./");
  await expect(page.locator("#badge")).toBeVisible();
  await page.locator("#badge").click();
  await expect(page.locator("select").first()).toBeVisible();
  page.on("dialog", (d) => d.accept());
  await page.getByRole("button", { name: "Install", exact: true }).first().click({ timeout: 5000 });
  await expect(page.getByText("Installed version verified v1.0.0")).toBeVisible({ timeout: 10000 });
  // The result text can change language. A failed transfer must win even if versions match.
  await page.route("**/api/v1/update/flash", (route) => {
    expect(route.request().method()).toBe("POST");
    return route.fulfill({ status: 202, json: { ok: true } });
  });
  await page.route("**/api/v1/update/status", (route) =>
    route.fulfill({
      json: { flash: "v1.0.0", failed: true, result: "Download abgebrochen" },
    }),
  );
  await page.getByRole("button", { name: "Install", exact: true }).last().click();
  await expect(page.getByText("Download abgebrochen")).toBeVisible({
    timeout: 10000,
  });
});
test("portal check and sequential file actions", async ({ page }) => {
  await page.goto("./#portal");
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
  await page.setViewportSize({ width: 375, height: 720 });
  await page.goto("./#gps");
  page.on("dialog", (d) => d.accept());
  await page.locator("#view").getByText("GPS serial", { exact: true }).click();
  await page.getByText("Record data").click();
  await expect(page.getByText(/Dropped bytes/)).toBeVisible();
  await page.getByText("Stop", { exact: true }).click();
  await page.getByRole("button", { name: "Analyze", exact: true }).click();
  await expect(page.frameLocator("iframe").locator("#stats")).toBeVisible();
  await expect(page.getByText("Expand analyzer")).toBeVisible();
});
test("missing SD and receiver, validation and offline updates", async ({ page }) => {
  await page.route("**/api/v1/tracks?*", (r) =>
    r.fulfill({ status: 503, json: { error: "storage" } }),
  );
  await page.route("**/api/v1/gps?log=0", (r) =>
    r.fulfill({ json: { Alive: false, Fix: false, Satellites: 0 } }),
  );
  await page.goto("./");
  await expect(page.locator("#notice")).toHaveClass("error");
  await page.goto("./#gps");
  await expect(page.getByText("No receiver response")).toBeVisible();
  await page.goto("./#update");
  await expect(page.getByText(/Release list unavailable/).first()).toBeVisible();
  await page.goto("./#bike");
  await page.getByLabel("Left (cm)").fill("-1");
  await page.getByRole("button", { name: "Save", exact: true }).click();
  await expect(page.locator("input:invalid")).toHaveCount(1);
});
test("German settings and file views fit a narrow phone", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 710 });
  await page.goto("./#settings");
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
    "serial",
    "selftest",
    "update",
  ]) {
    await page.goto("./#" + key);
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
  await page.goto("./");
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
  await page.goto("./#privacy");
  const form = page
    .locator("form")
    .filter({ has: page.locator('[name="lat"]') })
    .first();
  await expect(form.getByLabel("Latitude")).toHaveValue("");
  expect(tiles).toBe(0);
  await form.getByText("Choose on map").click();
  await form.locator("canvas").click();
  await expect(form.getByLabel("Latitude")).not.toHaveValue("");
  await form.getByText("Use OBS position").click();
  await expect(form.getByLabel("Latitude")).toHaveValue("48.76298");
});

test("directory cache, optional estimates and refresh", async ({ page }) => {
  let listings = 0;
  page.on("request", (r) => {
    if (r.url().includes("/api/v1/tracks?path=%2Fuploaded")) listings++;
  });
  await page.goto("./#tracks/%2Fuploaded");
  const label = page.locator(".file small").first();
  await expect(label).toBeVisible();
  await expect(page.getByLabel("Estimate track lengths")).toBeChecked();
  await expect(label).toContainText("9 m");
  await page.locator("nav a[href='#settings']").click();
  await page.goto("./#tracks/%2Fuploaded");
  await expect(label).toContainText("9 m");
  expect(listings).toBe(1);
  await page.getByRole("button", { name: "Refresh" }).click();
  await expect.poll(() => listings).toBe(2);
});
test("scan selection, settings parent and live readings", async ({ page }) => {
  await page.goto("./#wifi");
  const ssid = page.locator("input[name=ssid]").first();
  await expectRequiredDot(ssid, true);
  await expectRequiredDot(page.locator("input[name=password]").first(), false);
  await page.getByRole("button", { name: "Scan for networks" }).click();
  const names = page.getByRole("combobox");
  await expect(names).toBeVisible();
  await names.selectOption("Workshop");
  await expectRequiredDot(ssid, false);
  const form = page.locator("form").first();
  await expect(form.locator("[name=ssid]")).toHaveValue("Workshop");
  await expect(form.locator("[name=trusted]")).not.toBeChecked();
  page.once("dialog", (d) => d.accept());
  await page.locator(".parent-link").click();
  await page.locator("#view a[href='#bike']").click();
  await expect(page.locator(".grip strong").first()).toHaveText("82 cm");
  await expect(page.locator(".grip strong").last()).toHaveText("101 cm");
  await expect(page.locator(".page-title .parent-link")).toHaveAttribute("href", "#settings");
  await page.goto("./#device");
  await expect(page.locator("dd").getByText("91,000")).toBeVisible();
});
test("GPS logs and revocable map consent", async ({ page }) => {
  let count = 0;
  page.on("dialog", async (d) => {
    count++;
    await d.accept();
  });
  await page.goto("./#gps");
  await page.getByText("Recent GPS messages").click();
  await expect(page.locator(".gps-log li").first()).toHaveText("Demo log");
  await page.getByText("Show position on map").click();
  await page.getByText("Center on latest fix").click();
  expect(count).toBe(1);
  await page.goto("./#privacy");
  await page.getByText("Choose on map").first().click();
  expect(count).toBe(1);
  await page.goto("./#maps");
  await page.getByText("Forget map permission").click();
  await page.goto("./#privacy");
  await page.getByText("Choose on map").last().click();
  expect(count).toBe(2);
});
test("portal HTTP errors include the status", async ({ page }) => {
  await page.route("**/api/v1/portal/check", (r) =>
    r.fulfill({ status: 502, json: { error: "portalHttp", status: 404 } }),
  );
  await page.goto("./#portal");
  await page.getByText("Check connection").click();
  await expect(page.locator("#notice")).toContainText("HTTP 404");
});
test("badge distinguishes both releases and beta only", async ({ page }) => {
  await page.addInitScript(() => {
    localStorage.setItem("obs.firmware.stable", "v10.0.0");
    localStorage.setItem("obs.flash.stable", "v10.0.0");
  });
  await page.goto("./");
  await expect(page.locator("nav a[href='#update'] #badge")).toHaveText("2");
  await page.evaluate(() => {
    localStorage.removeItem("obs.firmware.stable");
    localStorage.removeItem("obs.flash.stable");
    localStorage.setItem("obs.flash.beta", "v11.0-RC1");
  });
  await page.locator("nav a[href='#settings']").click();
  await expect(page.locator("#badge")).toHaveText("β");
});

test("offline update cycle verifies each component after reconnecting", async ({ page }) => {
  const versions = { flash: "v0.1.0", firmware: "v0.2.0" };
  const writes = [];
  let unavailable = false;
  await page.route("**/api/v1/update/status", (route) => {
    if (unavailable) {
      unavailable = false;
      return route.abort();
    }
    return route.fulfill({ json: versions });
  });
  for (const [part, path] of [
    ["flash", "/updateFlash"],
    ["firmware", "/updatesd"],
  ]) {
    await page.route("**" + path, (route) => {
      const request = route.request();
      expect(request.method()).toBe("POST");
      expect(request.headers()["content-type"]).toContain("multipart/form-data");
      expect(request.postDataBuffer().toString()).toContain(part + ".bin");
      writes.push(part);
      versions[part] = part === "flash" ? "v0.3.0" : "v0.4.0";
      unavailable = true;
      return route.fulfill({ status: 200, body: "OK" });
    });
  }
  page.on("dialog", (d) => d.accept());
  await page.goto("./#update");
  for (const [part, index, version] of [
    ["flash", 1, "v0.3.0"],
    ["firmware", 0, "v0.4.0"],
  ]) {
    const manual = page.locator("details").filter({ hasText: "Install from file" }).nth(index);
    await manual.locator("summary").click();
    await manual.locator("input").setInputFiles({
      name: part + ".bin",
      mimeType: "application/octet-stream",
      buffer: Buffer.from("UI test fixture"),
    });
    await manual.getByRole("button", { name: "Install", exact: true }).click();
    await expect(page.getByText("Installed version verified " + version)).toBeVisible({
      timeout: 10000,
    });
  }
  expect(writes).toEqual(["flash", "firmware"]);
});

test("track count follows actions and parent navigation preserves the folder", async ({ page }) => {
  await page.goto("./");
  const counter = page.locator("nav a[href='#tracks'] #track-count");
  await expect(counter).toHaveText("3");
  page.on("dialog", (d) => d.accept());
  await page.locator(".file input").first().check();
  await page.getByRole("button", { name: "Move to trash" }).click();
  await expect(counter).toHaveText("2");
  await page.getByText("Trash", { exact: true }).click();
  await page.getByText("Analyze").first().click();
  await expect(page.locator(".parent-link")).toHaveAttribute("href", "#tracks/%2Ftrash");
  await page.locator(".parent-link").click();
  await page.locator(".file input").first().check();
  await page.getByRole("button", { name: "Restore to root" }).click();
  await expect(counter).toHaveText("3");
});
test("automatic tiles require permission and can be forgotten", async ({ page }) => {
  let tiles = 0;
  await page.route(/^https:\/\/tile\.openstreetmap\.org/, (route) => {
    tiles++;
    return route.abort();
  });
  await page.route("**/sd?*", (r) =>
    r.fulfill({ path: "dev/fixtures/ride.csv", contentType: "text/csv" }),
  );
  const track = "./#track/%2Fride.obsdata.csv";
  await page.goto(track);
  const frame = page.frameLocator("iframe");
  await expect(frame.locator("#workspace")).toBeVisible();
  expect(tiles).toBe(0);
  await page.goto("./#maps");
  const automatic = page.getByLabel("Load map tiles automatically in track analysis");
  page.once("dialog", (d) => d.dismiss());
  await automatic.click();
  await expect(automatic).not.toBeChecked();
  page.once("dialog", (d) => d.accept());
  await automatic.check();
  await page.goto(track);
  await expect.poll(() => tiles).toBeGreaterThan(0);
  await page.goto("./#maps");
  await page.getByText("Forget map permission").click();
  await expect(automatic).not.toBeChecked();
  await page.goto(track);
  await expect(frame.locator("#workspace")).toBeVisible();
  expect(await page.frames()[1].evaluate(() => window.OBSAnalyzer.state.tiles)).toBe(false);
});
test("About bike respects reduced motion and can turn around", async ({ page }) => {
  await page.emulateMedia({ reducedMotion: "reduce" });
  await page.goto("./#about");
  await expect(page.getByRole("button", { name: "Resume ride" })).toBeVisible();
  await expect(page.locator(".wheel image")).toHaveCount(2);
  await page.locator(".rider").click();
  await expect(page.locator(".frame")).toHaveCSS("transform", "matrix(-1, 0, 0, 1, 0, 0)");
  await page.locator("nav a[href='#tracks']").click();
  await expect(page.locator("#ride")).toHaveCount(0);
});

test("two digit and overflow badges stay on one line and folders get counts", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 680 });
  let total = 66;
  const listed = [];
  await page.route("**/api/v1/tracks/counts?*", (r) =>
    r.fulfill({ json: { "/uploaded": 3, "/trash": 3 } }),
  );
  await page.route("**/api/v1/tracks?*", (route) => {
    const params = new URL(route.request().url()).searchParams;
    listed.push(params.get("path"));
    const size = params.get("path") === "/" ? total : 3;
    const offset = Number(params.get("offset"));
    const files = Array.from({ length: Math.min(64, size - offset) }, (_, i) => ({
      name: i + offset + ".obsdata.csv",
      size: 500000,
    }));
    return route.fulfill({ json: { files, more: offset + 64 < size } });
  });
  await page.goto("./");
  const counter = page.locator("#track-count");
  await expect(counter).toHaveText("66");
  await expect(counter).toHaveCSS("height", "17px");
  await expect(page.locator(".folder-count")).toHaveText(["66", "3", "3"]);
  expect(listed).toEqual(["/", "/"]);
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(320);
  total = 101;
  await page.getByText("Refresh", { exact: true }).click();
  await expect(counter).toHaveText(":)");
  await expect(counter).toHaveAccessibleName(/101/);
});
test("analyzed distance survives a return to the overview with estimates off", async ({ page }) => {
  await page.addInitScript(() => localStorage.setItem("obs.lengths", "no"));
  const body = Buffer.concat([
    Buffer.from([239, 187, 191]),
    require("node:fs").readFileSync("dev/fixtures/ride.csv"),
  ]);
  await page.route("**/api/v1/tracks?*", (r) =>
    r.fulfill({
      json: {
        files: [{ name: "ride.obsdata.csv", size: body.length }],
        more: false,
      },
    }),
  );
  let downloads = 0;
  await page.route("**/sd?*", (r) => {
    downloads++;
    return r.fulfill({ body, contentType: "text/csv" });
  });
  await page.goto("./");
  await page.getByText("Analyze").first().click();
  await expect(page.frameLocator("iframe").locator("#workspace")).toBeVisible();
  await page.locator(".parent-link").click();
  await expect(page.locator(".file small")).toContainText("9 m");
  expect(downloads).toBe(1);
});
test("custom tiles and remembered road consent are independent", async ({ page }) => {
  let tiles = 0,
    roads = 0;
  await page.route("https://custom.example/**", (r) => {
    tiles++;
    return r.abort();
  });
  await page.route("https://overpass-api.de/**", (r) => {
    roads++;
    return r.fulfill({ json: { elements: [] } });
  });
  await page.route("**/sd?*", (r) =>
    r.fulfill({ path: "dev/fixtures/ride.csv", contentType: "text/csv" }),
  );
  await page.goto("./#maps");
  await page.getByRole("combobox", { name: "Tile provider" }).selectOption("custom");
  await page.getByLabel("Tile base URL").fill("https://custom.example/xyz");
  await page.getByLabel("Provider attribution").fill("Example Maps");
  await page.getByText("Save", { exact: true }).click();
  page.once("dialog", (d) => d.accept());
  await page.getByLabel("Skip confirmation", { exact: false }).check();
  await page.goto("./#track/%2Fride.obsdata.csv");
  const frame = page.frameLocator("iframe");
  await expect(frame.locator("#workspace")).toBeVisible();
  expect(tiles + roads).toBe(0);
  await frame.getByText("Fetch roads", { exact: true }).click();
  await expect.poll(() => roads).toBeGreaterThan(0);
  expect(tiles).toBe(0);
  page.once("dialog", (d) => d.accept());
  await frame.getByText("Map tiles", { exact: true }).click();
  await expect.poll(() => tiles).toBeGreaterThan(0);
  await expect(frame.getByText("Example Maps", { exact: true })).toBeVisible();
});
test("OpenCycleMap requires consent and keeps the key in this tab", async ({ page }) => {
  const token = "a".repeat(32);
  const tiles = [],
    leaks = [];
  page.on("request", (r) => {
    if (
      (r.url() + (r.postData() || "")).includes(token) &&
      new URL(r.url()).hostname !== "api.thunderforest.com"
    )
      leaks.push(r.url());
  });
  await page.route("https://api.thunderforest.com/**", (r) => {
    tiles.push(r.request().url());
    return r.abort();
  });
  await page.goto("./#maps");
  const provider = page.getByRole("combobox", { name: "Tile provider" });
  await provider.selectOption("cycle");
  await page.getByLabel("Thunderforest API key").fill(token);
  await page.getByText("Save", { exact: true }).click();
  expect(await page.evaluate(() => JSON.stringify(localStorage))).not.toContain(token);
  await page.goto("./#gps");
  page.once("dialog", (d) => d.accept());
  expect(tiles).toHaveLength(0);
  await page.getByText("Show position on map").click();
  await expect.poll(() => tiles.length).toBeGreaterThan(0);
  expect(tiles[0]).toContain(".png?apikey=" + token);
  await expect(page.getByRole("link", { name: /Thunderforest/ })).toBeVisible();
  await page.goto("./#maps");
  await provider.selectOption("osm");
  await page.getByText("Save", { exact: true }).click();
  expect(await page.evaluate(() => sessionStorage.getItem("obs.cycleKey"))).toBeNull();
  expect(leaks).toEqual([]);
});
test("desktop actions replace More and mobile retains it", async ({ page }) => {
  await page.goto("./#gps");
  const more = page.locator('nav a[href="#more"]');
  await expect(more).toBeHidden();
  await expect(page.locator("nav").getByText("Restart OpenBikeSensor")).toHaveCount(0);
  await expect(page.locator('nav a[href="#bluetooth"]')).toBeVisible();
  await page.setViewportSize({ width: 375, height: 720 });
  await more.click();
  await expect(page.locator("#view").getByText("Self-test")).toBeVisible();
  await page.goto("./#backup");
  await expect(page.getByText("Restart OpenBikeSensor")).toBeVisible();
});
test("first page is readable while bulk actions wait", async ({ page }) => {
  let resume;
  const hold = new Promise((resolve) => (resume = resolve));
  await page.route("**/api/v1/tracks?*", async (r) => {
    const first = new URL(r.request().url()).searchParams.get("offset") === "0";
    if (!first) await hold;
    return r.fulfill({
      json: {
        files: [{ name: (first ? "early" : "late") + ".obsdata.csv", size: 500000 }],
        more: first,
      },
    });
  });
  await page.goto("./");
  await expect(page.locator(".file")).toHaveCount(1);
  await expect(page.getByText("Select all")).toHaveCount(0);
  resume();
  await expect(page.locator(".file")).toHaveCount(2);
  await expect(page.getByText("Select all")).toBeVisible();
});
test("live GPS frames cross batches and stop cleanly", async ({ page }) => {
  let offset = 0;
  await page.route("**/api/v1/gps/capture", (r) => {
    const chunk = Buffer.from(offset ? "LL,,,,,,V\r\n" : "$GPG");
    const header = Buffer.alloc(8);
    header.writeUInt32LE(offset);
    offset += chunk.length;
    return r.fulfill({ body: Buffer.concat([header, chunk]) });
  });
  page.on("dialog", (d) => d.accept());
  await page.goto("./#gps");
  await page.locator("#view").getByText("GPS serial", { exact: true }).click();
  await page.getByLabel("Recording duration").selectOption("120");
  const start = page.waitForRequest("**/api/v1/gps/capture/start");
  await page.getByText("Live analyzer").click();
  expect((await start).postData()).toBe("seconds=120");
  const poll = page.waitForRequest("**/api/v1/gps/statistics");
  await page.getByText("Request statistics").click();
  expect((await poll).method()).toBe("POST");
  await expect(page.frameLocator("iframe").locator("header")).toBeHidden();
  await expect(page.frameLocator("iframe").locator("#log")).toContainText("GLL");
  await checkAccessibility(page);
  await page.getByText("Stop", { exact: true }).click();
  await expect(page.getByText("Download", { exact: true })).toBeVisible();
});
test("restore errors and partial resets have distinct outcomes", async ({ page }) => {
  await page.route("**/api/v1/settings/restore", (r) =>
    r.fulfill({ status: 400, json: { error: "invalidBackup" } }),
  );
  await page.route("**/api/v1/settings/reset", (r) =>
    r.fulfill({ status: 202, json: { sdcard: "failed", flashCert: "queued" } }),
  );
  page.on("dialog", (d) => d.accept());
  await page.goto("./#backup");
  await page.locator("input[type=file]").setInputFiles({
    name: "broken.json",
    mimeType: "application/json",
    buffer: Buffer.from("{"),
  });
  await page.locator("button").filter({ hasText: "Restore configuration from JSON" }).click();
  await expect(page.locator("#notice")).toContainText("Invalid configuration backup");
  await page.locator("[name=sdcard]").check();
  await page.locator("[name=flashCert]").check();
  await page.getByRole("button", { name: "Reset selected items" }).click();
  await expect(page.locator("#notice")).toContainText(/Failed.*Queued/);
});
test("invalid images explain the correct download and clear progress", async ({ page }) => {
  page.on("dialog", (d) => d.accept());
  await page.goto("./#update");
  for (const [part, url, error, file] of [
    [0, "/updatesd", "badFirmware", "firmware.bin"],
    [1, "/updateFlash", "badFlash", "flash.bin"],
  ]) {
    await page.route("**" + url, (r) => {
      expect(r.request().headers().accept).toBe("application/json");
      return r.fulfill({ status: 400, json: { error } });
    });
    const manual = page.locator("details").filter({ hasText: "Install from file" }).nth(part);
    await manual.locator("summary").click();
    await manual.locator("input").setInputFiles({
      name: "broken.bin",
      mimeType: "application/octet-stream",
      buffer: Buffer.alloc(64),
    });
    await manual.getByRole("button", { name: "Install", exact: true }).click();
    await expect(page.locator("#notice")).toContainText(file);
    await expect(manual.locator("progress")).toBeHidden();
  }
});
test("every menu entry has an icon without changing mobile navigation", async ({ page }) => {
  for (const width of [320, 1024]) {
    await page.setViewportSize({ width, height: 800 });
    for (const section of ["settings", "more"]) {
      await page.goto("./#" + section);
      const tiles = page.locator("#view .tile");
      await expect(tiles).toHaveCount(section === "more" ? 7 : 9);
      const entries = page.locator(
        "nav a, nav button, #view .tile, #view .row a, #view .row button",
      );
      expect(
        await entries.evaluateAll((nodes) =>
          nodes.every((node) =>
            node.querySelector('svg[aria-hidden="true"] path')?.getAttribute("d")?.startsWith("M"),
          ),
        ),
      ).toBe(true);
      await expect(page.locator("nav > a:visible")).toHaveCount(width === 320 ? 4 : 10);
      expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(
        width,
      );
    }
  }
});
test("portal jobs retry only result reads while the device reconnects", async ({ page }) => {
  let writes = 0,
    reads = 0;
  await page.route("**/api/v1/portal/check", (r) => {
    writes++;
    return r.fulfill({ status: 202, json: { job: "abc" } });
  });
  await page.route("**/api/v1/portal/result?job=abc", (r) => {
    if (++reads === 1) return r.abort();
    return r.fulfill({ json: { version: "1.2.3" } });
  });
  await page.goto("./#portal");
  await page.getByText("Check connection").click();
  await expect(page.locator("#notice")).toContainText("1.2.3", {
    timeout: 10000,
  });
  expect(writes).toBe(1);
  expect(reads).toBe(2);
});

test("denied portal uploads stop the batch and explain how to fix access", async ({ page }) => {
  let writes = 0;
  await page.route("**/api/v1/tracks/upload", (route) => {
    writes++;
    return route.fulfill({ status: 503, json: { error: "HTTP 401" } });
  });
  await page.goto("./");
  await page.getByText(/Upload all tracks/).click();
  await expect(page.getByText(/Upload stopped.*API key.*401/)).toBeVisible();
  await expect(page.getByText(/Upload all tracks/)).toBeEnabled();
  expect(writes).toBe(1);
});

test("incomplete SD pages cannot be cached or uploaded", async ({ page }) => {
  let reads = 0;
  await page.route("**/api/v1/tracks?*", (route) => {
    reads++;
    const files = [{ name: "test.obsdata.csv", dir: false, size: 800 }];
    if (reads === 1) return route.fulfill({ json: { files, more: true } });
    if (reads === 2) return route.fulfill({ json: { files, more: false, error: "storage" } });
    return route.fulfill({ json: { files, more: false } });
  });
  await page.goto("./");
  await expect(page.locator("#notice")).toContainText("Storage unavailable");
  await expect(page.getByText(/Upload all tracks/)).toHaveCount(0);
  await expect(page.locator(".file")).toHaveCount(0);
  await page.getByRole("button", { name: "Try again" }).click();
  await expect(page.getByText(/Upload all tracks/)).toBeVisible();
  expect(reads).toBe(3);
});

test("Pro release picker distinguishes unified, split and Classic-only firmware", async ({
  page,
}) => {
  await page.route("**/api/v1/status", (r) =>
    r.fulfill({
      json: { hardware: "Pro", firmware: "v0.24-dev", flash: "v0.4.135" },
    }),
  );
  await page.route("**/api/v1/update/status", (r) =>
    r.fulfill({ json: { firmware: "v0.24-dev", flash: "v0.4.135" } }),
  );
  const root = "https://github.com/openbikesensor/OpenBikeSensorFirmware/releases/download/";
  const release = (tag_name, names) => ({
    tag_name,
    assets: names.map((name) => ({
      name,
      browser_download_url: root + tag_name + "/" + name,
    })),
  });
  await page.route("https://api.github.com/**", (r) =>
    r.fulfill({
      json: [
        release("v0.24.1072", ["firmware.bin"]),
        release("v0.23.1014", ["firmware.bin", "Zfirmware-obspro.bin"]),
        release("v0.22.960", ["firmware.bin"]),
        release("v0.21.922", ["firmware-obspro.bin", "firmware.bin"]),
      ],
    }),
  );
  await page.goto("./#update");
  const select = page.getByRole("combobox", { name: "Firmware", exact: true });
  await expect(select.locator("option")).toHaveText(["v0.24.1072", "v0.23.1014", "v0.21.922"]);
  await select.selectOption({ label: "v0.23.1014" });
  await expect(page.getByRole("link", { name: "Download", exact: true })).toHaveAttribute(
    "href",
    root + "v0.23.1014/Zfirmware-obspro.bin",
  );
  await expect(page.getByText(/Currently installed v0.24-dev/)).toBeVisible();
});
test("self-test observes button release and new GPS data without writing", async ({ page }) => {
  let samples = 0;
  await page.route("**/api/v1/selftest", (r) => {
    expect(r.request().method()).toBe("GET");
    samples++;
    return r.fulfill({
      json: {
        buttonChanged: samples,
        buttonDown: false,
        messages: samples,
        sd: true,
        fix: false,
        "Left raw": 99,
        "Right raw": 100,
      },
    });
  });
  await page.goto("./#selftest");
  await expect(page.getByText("Release detected")).toBeVisible();
  await expect(page.getByText("Received", { exact: true })).toBeVisible();
  await page.getByLabel("Left sensor responds on the left").check();
  await expect(page.getByLabel("Left sensor responds on the left")).toBeChecked();
});
test("display preview decodes vertical bytes and polls only while open", async ({ page }) => {
  let frames = 0;
  const image = Buffer.alloc(1024);
  image[0] = 0x80;
  image[128 + 1] = 0x01;
  image[1023] = 0x80;
  await page.route("**/api/v1/selftest/frame", (route) => {
    expect(route.request().method()).toBe("GET");
    frames++;
    return route.fulfill({ contentType: "application/octet-stream", body: image });
  });
  await page.goto("./#selftest");
  await expect(page.getByText("SSD1306 · I²C")).toBeVisible();
  expect(frames).toBe(0);
  const toggle = page.getByText("Live display preview", { exact: true });
  await toggle.click();
  const canvas = page.locator("canvas");
  await expect(canvas).toBeVisible();
  expect(
    await canvas.evaluate((el) => {
      const ctx = el.getContext("2d");
      return [[0, 0], [0, 7], [0, 8], [1, 8], [127, 63]].map(
        ([x, y]) => ctx.getImageData(x, y, 1, 1).data[0],
      );
    }),
  ).toEqual([0, 64, 0, 64, 64]);
  await page.waitForResponse("**/api/v1/selftest/frame");
  await toggle.click();
  const stopped = frames;
  await page.waitForResponse("**/api/v1/selftest");
  await expect(canvas).toBeHidden();
  expect(frames).toBe(stopped);
});

test("display self-test separates recovered errors and resends only on request", async ({ page }) => {
  let writes = 0;
  await page.route("**/api/v1/selftest", (r) =>
    r.fulfill({
      json: {
        displayAck: false, displayPending: false, displayFailures: 3, displayRecoveries: 1,
        displayLastError: 263, displayErrorAgeMs: 1200, displayFullUs: 35720,
        displayFullAgeMs: 800, displayMaxUs: 36200,
      },
    }),
  );
  await page.route("**/api/v1/selftest/display", (r) => {
    expect(r.request().method()).toBe("POST");
    return ++writes === 1
      ? r.fulfill({ json: { transferUs: 36789 } })
      : r.fulfill({ status: 503, json: { error: "displayUnavailable" } });
  });
  await page.goto("./#selftest");
  await expect(page.getByText("35,720")).toBeVisible();
  await expect(page.getByText("263")).toBeVisible();
  await expect(page.getByText(/Check display wiring/)).toHaveCount(0);
  expect(writes).toBe(0);
  const resend = page.getByRole("button", { name: "Resend current image" });
  await resend.click();
  await expect(page.getByText("36,789")).toBeVisible();
  await resend.click();
  await expect(page.locator("#notice")).toContainText("Could not resend");
  await expect(page.getByText("36,789")).toHaveCount(0);
  expect(writes).toBe(2);
});

test("display icon key is offline, collapsible and fits a narrow phone", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 720 });
  const calls = [];
  page.on("request", (r) => calls.push(r.url()));
  for (const [lang, heading, privacy] of [
    ["en", "Display icons", "Inside a privacy zone"],
    ["de", "Displaysymbole", "In einer Privatzone"],
  ]) {
    await page.goto("./#display");
    await page.evaluate((v) => localStorage.setItem("obs.language", v), lang);
    await page.reload();
    await expect(page.locator("canvas.display-frame")).toBeVisible();
    const key = page.locator(".display-legend");
    await expect(key.locator("canvas")).toHaveCount(0);
    const before = calls.length;
    const toggle = key.getByText(heading, { exact: true });
    await toggle.click();
    await expect(key.getByText(privacy, { exact: false })).toBeVisible();
    const bars = key.locator("canvas").nth(1);
    // The top of the fourth GPS bar is on the right, with XBM bits read LSB first.
    const pixel = await bars.evaluate((c) => {
      const ctx = c.getContext("2d");
      return [2, 49, 50, 51].map((x) => ctx.getImageData(x, 2, 1, 1).data[3]);
    });
    expect(pixel).toEqual([0, 255, 255, 0]);
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(320);
    await toggle.click();
    await expect(bars).toBeHidden();
    expect(calls).toHaveLength(before);
  }
});

test("display settings preview uses unsaved flags and ignores incomplete frames", async ({ page }) => {
  const requests = [];
  let saved;
  await page.route("**/api/v1/settings", (r) => r.fulfill({ json: { display: 528 } }));
  await page.route("**/api/v1/display/preview?*", (r) => {
    expect(r.request().method()).toBe("GET");
    requests.push(new URL(r.request().url()).searchParams.get("bits"));
    return r.fulfill({
      contentType: "application/octet-stream",
      body: Buffer.alloc(requests.length === 1 ? 1023 : 1024),
    });
  });
  await page.route("**/api/v1/settings/display", (r) => {
    saved = new URLSearchParams(r.request().postData()).get("bits");
    return r.fulfill({ json: { ok: true } });
  });
  await page.goto("./#display");
  await expect(page.getByText("Transfer incomplete")).toBeVisible();
  expect(requests).toEqual(["528"]);
  await page.getByLabel("Rotate 180°").check();
  await page.getByLabel("Invert colors").check();
  const canvas = page.locator("canvas");
  await expect(canvas).toBeVisible();
  expect(await canvas.evaluate((el) => [...el.getContext("2d").getImageData(0, 0, 1, 1).data]))
    .toEqual([64, 190, 255, 255]);
  await expect(canvas).toHaveCSS("transform", /matrix\(-1,/);
  expect(requests.at(-1)).toBe("720");
  expect(saved).toBeUndefined();
  await page.getByRole("button", { name: "Save", exact: true }).click();
  await expect(page.locator("#notice")).toHaveText("Saved");
  expect(saved).toBe("720");
});

test("display preserves Nerd fields across mode changes and saves OLED controls", async ({ page }) => {
  let saved;
  const bits = 528 | (6 << 10) | (5 << 13) | (4 << 16);
  await page.route("**/api/v1/settings", (r) => r.fulfill({ json: { display: bits } }));
  await page.route("**/api/v1/display/preview?*", (r) => r.fulfill({ body: Buffer.alloc(1024) }));
  await page.route("**/api/v1/settings/display", (r) => {
    saved = Number(new URLSearchParams(r.request().postData()).get("bits"));
    return r.fulfill({ json: { ok: true } });
  });
  await page.goto("./#display");
  const mode = page.getByLabel("Ride mode");
  const left = page.locator("select[name=slotLeft]");
  await expect(left).toHaveValue("6");
  await expect(page.locator("select[name=slotMiddle]")).toHaveValue("5");
  await expect(page.locator("select[name=slotRight]")).toHaveValue("4");
  await mode.selectOption("12");
  await expect(left).toBeHidden();
  await mode.selectOption("528");
  await expect(left).toHaveValue("6");
  await left.selectOption("7");
  await page.locator("input[name=pixelShift]").check();
  await page.getByRole("button", { name: "Save", exact: true }).click();
  await expect(page.locator("#notice")).toHaveText("Saved");
  expect(saved).toBe(bits | (1 << 10) | (1 << 21));
});

test("display saves GPS fields independently of the OLED and status flags", async ({ page }) => {
  const initial = 528 | (1 << 22) | (1 << 23) | (1 << 13) | (1 << 19);
  let saved;
  await page.route("**/api/v1/settings", (r) => r.fulfill({ json: { display: initial } }));
  await page.route("**/api/v1/display/preview?*", (r) => r.fulfill({ body: Buffer.alloc(1024) }));
  await page.route("**/api/v1/settings/display", (r) => {
    saved = Number(new URLSearchParams(r.request().postData()).get("bits"));
    return r.fulfill({ json: { ok: true } });
  });
  await page.goto("./#display");
  await expect(page.locator("select[name=slotLeft]")).toHaveValue("8");
  await expect(page.locator("select[name=slotMiddle]")).toHaveValue("9");
  await expect(page.locator("input[name=autoContrast]")).toBeChecked();
  const hide = page.locator("input[name=hideStatus]");
  await expect(hide).not.toBeChecked();
  await page.getByLabel("Ride mode").selectOption("16");
  await expect(hide).toBeHidden();
  await page.getByLabel("Ride mode").selectOption("12");
  await hide.check();
  await page.getByLabel("Ride mode").selectOption("528");
  await page.locator("select[name=slotRight]").selectOption("8");
  await page.getByRole("button", { name: "Save", exact: true }).click();
  await expect(page.locator("#notice")).toHaveText("Saved");
  expect(saved).toBe(initial | (1 << 24) | (1 << 25));
});

test("stationary display is a temporary preview, independent of the ride mode", async ({ page }) => {
  const requests = [];
  await page.route("**/api/v1/settings", (r) => r.fulfill({ json: { display: 528 } }));
  await page.route("**/api/v1/display/preview?*", (r) => {
    requests.push(new URL(r.request().url()).search);
    return r.fulfill({ body: Buffer.alloc(1024) });
  });
  await page.goto("./#display");
  await expect(page.locator("canvas")).toBeVisible();
  await page.getByRole("button", { name: "Preview stationary display" }).click();
  await expect(page.getByRole("button", { name: "Preview ride display" })).toBeEnabled();
  await expect(page.locator("select[name=layout]")).toHaveValue("528");
  await page.getByRole("button", { name: "Preview ride display" }).click();
  await expect.poll(() => requests).toEqual(["?bits=528", "?bits=528&stand=1", "?bits=528"]);
});

test("German display preview discards an outdated frame on a narrow phone", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 720 });
  await page.addInitScript(() => localStorage.setItem("obs.language", "de"));
  await page.route("**/api/v1/settings", (r) => r.fulfill({ json: { display: 0 } }));
  const first = Promise.withResolvers();
  const second = Promise.withResolvers();
  const image = { contentType: "application/octet-stream", body: Buffer.alloc(1024) };
  await page.route("**/api/v1/display/preview?bits=12", first.resolve);
  await page.route("**/api/v1/display/preview?bits=16", second.resolve);
  await page.goto("./#display");
  const initial = await first.promise;
  await page.locator("select[name=layout]").selectOption("16");
  await initial.fulfill(image);
  const latest = await second.promise;
  await expect(page.locator("canvas")).toHaveCount(0);
  await latest.fulfill(image);
  await expect(page.locator("canvas")).toBeVisible();
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(320);
});

test("SD self-test shows fallback and writes only on request", async ({ page }) => {
  let writes = 0;
  await page.route("**/api/v1/selftest", (r) =>
    r.fulfill({ json: { sd: true, sdMHz: 10, messages: 1 } }),
  );
  await page.route("**/api/v1/selftest/sd", (r) => {
    expect(r.request().method()).toBe("POST");
    return ++writes === 1
      ? r.fulfill({ json: { bytes: 10240, writeUs: 125000 } })
      : r.fulfill({ status: 503, json: { error: "sdTestFailed" } });
  });
  await page.goto("./#selftest");
  await expect(page.getByText("10 MHz")).toBeVisible();
  await expect(page.getByText(/lower clock speed/)).toBeVisible();
  expect(writes).toBe(0);
  const run = page.getByRole("button", { name: "Test write speed" });
  await run.click();
  const result = page.locator("#view [role=status]");
  await expect(result).toContainText("Readback verified");
  await expect(result).toContainText("125");
  await expect(result).toContainText("80");
  await page.waitForResponse("**/api/v1/selftest");
  await expect(result).toContainText("Readback verified");
  expect(writes).toBe(1);
  await run.click();
  await expect(page.locator("#notice")).toContainText("SD test failed");
  await expect(result).toBeEmpty();
  await expect(run).toBeEnabled();
});

test("SD self-test is disabled without a readable card", async ({ page }) => {
  await page.route("**/api/v1/selftest", (r) => r.fulfill({ json: { sd: false, sdMHz: 0 } }));
  await page.goto("./#selftest");
  await expect(page.getByText("SD root readable")).toBeVisible();
  await expect(page.getByRole("button", { name: "Test write speed" })).toBeDisabled();
  await expect(page.getByText(/lower clock speed/)).toHaveCount(0);
});

test("narrow German navigation and reset checkboxes stay aligned", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 670 });
  await page.addInitScript(() => localStorage.setItem("obs.language", "de"));
  await page.goto("./#backup");
  await expect(page.locator("nav a[href='#settings'] .mobile")).toHaveText("Setup");
  await expect(page.locator("nav a[href='#settings'] .mobile")).toBeVisible();
  await expect(page.locator("input[name=sdcard]")).toBeVisible();
  expect(
    await page
      .locator("label:has(input[type=checkbox])")
      .evaluateAll((nodes) => nodes.every((n) => getComputedStyle(n).flexWrap === "nowrap")),
  ).toBe(true);
});

test("SD folder rows are compact and GPS files explain their purpose", async ({ page }) => {
  await page.route("**/api/v1/files?*", (r) =>
    r.fulfill({
      json: {
        files: [
          { name: "uploaded", dir: true, size: 0 },
          { name: "current_14d.alp", dir: false, size: 108000 },
          { name: "aid_ini.ubx", dir: false, size: 52 },
        ],
        more: false,
      },
    }),
  );
  await page.goto("./#sd");
  const folder = page.locator(".folder");
  await expect(folder).toBeVisible();
  expect((await folder.boundingBox()).height).toBeLessThan(54);
  await expect(page.getByText(/NEO-6 assistance/)).toBeVisible();
  await expect(page.getByText(/last position and time/)).toBeVisible();
});

test("only complete OBS headers without data are selected, never moved automatically", async ({
  page,
}) => {
  const header =
    "OBSDataFormat=2&MaximumMeasurementsPerLine=1&TrackId=test\n" +
    "Date;Time;Millis;Comment;Latitude;Longitude;Altitude;Course;Speed;HDOP;Satellites;BatteryLevel;Left;Right;Confirmed;Marked;Invalid;InsidePrivacyArea;Factor;Measurements;Tms1;Lus1;Rus1\n";
  const samples = {
    blank: "",
    valid: header,
    windows: header.replaceAll("\n", "\r\n"),
    missingColumn: header.replace("Altitude;", ""),
    partial: header.slice(0, -4),
    nofix: header + "01.01.2026;12:00:00;500;no fix;NaN;NaN\n",
    malformed: "not a track\n",
    single: header + ";",
    hidden: header + "\n",
    large: header + "a".repeat(4096),
  };
  const writes = [],
    reads = [];
  await page.addInitScript(() => localStorage.setItem("obs.lengths", "no"));
  await page.route("**/api/v1/tracks?*", (r) =>
    r.fulfill({
      json: {
        files: Object.entries(samples).map(([name, s]) => ({
          name: name + ".obsdata.csv",
          size: s.length,
          dir: false,
        })),
        more: false,
      },
    }),
  );
  await page.route("**/sd?*", (r) => {
    const name = new URL(r.request().url()).searchParams.get("path").slice(1).split(".")[0];
    reads.push(name);
    return r.fulfill({ body: samples[name] });
  });
  page.on("request", (r) => {
    if (r.method() === "POST") writes.push(r.url());
  });
  await page.goto("./");
  await page.getByText("Select empty tracks").click();
  await expect(page.locator(".file input:checked")).toHaveCount(2);
  for (const name of ["valid", "windows"]) {
    await expect(
      page
        .locator(".file")
        .filter({ hasText: name + ".obsdata.csv" })
        .locator("input"),
    ).toBeChecked();
  }
  expect(writes).toEqual([]);
  expect(reads).not.toContain("large");
  expect(reads).not.toContain("blank");
  await expect(page.getByText("Select empty tracks")).toBeDisabled();
});

test("track transfer and analyzer startup report progress and finish cleanly", async ({ page }) => {
  await page.setViewportSize({ width: 375, height: 720 });
  let resumeFile, resumeTool;
  const file = new Promise((resolve) => (resumeFile = resolve));
  const tool = new Promise((resolve) => (resumeTool = resolve));
  await page.route("**/sd?*", async (r) => {
    await file;
    await r.continue();
  });
  await page.route("**/ui/track.*.html", async (r) => {
    await tool;
    await r.continue();
  });
  await page.goto("./");
  await page.getByText("Analyze").first().click();
  await expect(page.getByRole("progressbar", { name: /Reading track/ })).toBeVisible();
  resumeFile();
  await expect(page.getByRole("progressbar", { name: /Loading analyzer/ })).toBeVisible();
  await expect(page.locator(".expanded")).toHaveCount(0);
  resumeTool();
  await expect(page.frameLocator("iframe").locator("#workspace")).toBeVisible();
  await expect(page.locator("#view progress")).toHaveCount(0);
  await expect(page.locator(".expanded iframe")).toBeInViewport();
  await page.getByText("Exit expanded view").click();
  await page.getByText("File actions").click();
  await expect(page.getByRole("link", { name: "Download" })).toBeVisible();
  await page.getByText("Expand analyzer").click();
  await page.goBack();
  await expect(page.locator(".file").first()).toBeVisible();
  await expect(page.locator(".expanded")).toHaveCount(0);
});

test("open GPS capture stops when hidden and does not restart", async ({ page }) => {
  page.on("dialog", (d) => d.accept());
  let starts = 0;
  await page.route("**/api/v1/gps/capture/start", (r) => {
    starts++;
    expect(r.request().postData()).toBe("seconds=visible");
    return r.fulfill({ json: { ok: true } });
  });
  await page.goto("./#serial");
  await expect(page.getByLabel("Recording duration")).toHaveValue("visible");
  await page.getByText("Record data").click();
  await expect(page.getByText(/Dropped bytes/)).toBeVisible();
  const stopped = page.waitForRequest("**/api/v1/gps/capture/stop");
  await page.evaluate(() => {
    Object.defineProperty(document, "hidden", {
      value: true,
      configurable: true,
    });
    document.dispatchEvent(new Event("visibilitychange"));
  });
  await stopped;
  await page.evaluate(() => {
    delete document.hidden;
    document.dispatchEvent(new Event("visibilitychange"));
  });
  await expect(page.getByText("Download", { exact: true })).toBeVisible();
  await expect(page.locator("#view")).not.toContainText("null");
  expect(starts).toBe(1);
});

test("one Wi-Fi or privacy editor at a time protects unsaved input", async ({ page }) => {
  for (const [key, name, value] of [
    ["wifi", "ssid", "New network"],
    ["privacy", "radius", "666"],
  ]) {
    await page.goto("./#" + key);
    const input = page.locator("form [name=" + name + "]").first();
    await input.fill(value);
    const others = page.locator("form:not(.editing)");
    await expect(others.first()).toHaveAttribute("inert", "");
    await expect(input).toHaveValue(value);
    await page.locator("form.editing").getByRole("button", { name: "Cancel" }).click();
    await expect(page.locator("form[inert]")).toHaveCount(0);
    await expect(input).not.toHaveValue(value);
    const existing = page.locator("form").last();
    const control = key === "wifi" ? "trusted" : "radius";
    if (key === "wifi") await existing.locator("[name=trusted]").check();
    else await existing.locator("[name=radius]").fill("501");
    await expect(page.locator("form").first()).toHaveAttribute("inert", "");
    const endpoint = "**/api/v1/settings/" + (key === "wifi" ? "wifi" : "zone");
    await page.route(endpoint, (r) => r.fulfill({ json: { ok: true } }));
    const sent = page.waitForRequest(endpoint);
    await existing.getByRole("button", { name: "Save", exact: true }).click();
    const fields = new URLSearchParams((await sent).postData());
    expect(fields.get("index")).toBe("0");
    expect(fields.get(control)).toBe(key === "wifi" ? "on" : "501");
    await expect(page.locator("#notice")).toHaveText("Saved");
    await expect(page.locator("form[inert]")).toHaveCount(0);
  }
});
test("display diagnostics distinguish Classic startup failure from Pro SPI", async ({ page }) => {
  await page.route("**/api/v1/selftest", (r) =>
    r.fulfill({
      json: {
        panel: "SSD1306 · I²C",
        displayAck: false,
        i2cError: 0,
        i2cTimeout: 50,
        i2cClock: 400,
      },
    }),
  );
  await page.goto("./#selftest");
  await expect(page.getByText("I²C clock (kHz)")).toBeVisible();
  await expect(page.getByText("400", { exact: true })).toBeVisible();
  await expect(page.getByText(/Check display wiring/)).toBeVisible();
  await page.route("**/api/v1/selftest", (r) => r.fulfill({ json: { panel: "ST7567 · SPI" } }));
  await page.reload();
  await expect(page.getByText("ST7567 · SPI")).toBeVisible();
  await expect(page.getByText(/I²C|Check display wiring/)).toHaveCount(0);
});
test("expanded device data loads once and stays outside the support report", async ({ page }) => {
  let reads = 0;
  page.on("request", (r) => {
    if (r.url().endsWith("/device?details=1")) reads++;
  });
  await page.goto("./#device");
  const open = page.getByText("Technical details", { exact: true });
  await expect(open).toBeVisible();
  expect(reads).toBe(0);
  await open.click();
  for (const value of ["Workshop", "A1B2C3D4E5F6", "config.json", "EC 256 bits", "Valid", "DEVELOP"])
    await expect(page.getByText(value, { exact: true })).toBeVisible();
  await expect(page.getByText("Minimum before HTTPS startup (B)", { exact: true })).toBeVisible();
  await expect(page.getByText("43,344", { exact: true })).toBeVisible();
  await expect(page.getByRole("link", { name: "Download certificate" })).toHaveAttribute("href", "/cert");
  await open.click();
  await open.click();
  expect(reads).toBe(1);
  expect(await page.locator("textarea").inputValue()).not.toMatch(/Workshop|A1B2C3D4E5F6|config.json|0123456789abcdef/);
});
test("a wireless button can be paired and removed", async ({ page }) => {
  const settings = {
    bluetooth: false,
    wiredButton: true,
    wirelessButton: null,
    pairing: "notFound",
  };
  const posts = [];
  await page.route("**/api/v1/settings", (r) => r.fulfill({ json: settings }));
  await page.route("**/api/v1/button/*", (r) => {
    posts.push(r.request().url().split("/").pop() + "?" + (r.request().postData() ?? ""));
    if (r.request().url().endsWith("remove")) settings.wirelessButton = null;
    return r.fulfill({ status: 202, json: { ok: true } });
  });
  const dialogs = [];
  page.on("dialog", (d) => {
    dialogs.push(d.message());
    return d.accept();
  });
  await page.goto("./#bluetooth/settings");
  await expect(page.locator("#view [role=status]")).toHaveText(/No button found/);
  await page.locator("#view select").selectOption("remote");
  await page.getByRole("button", { name: "Pair button" }).click();
  await expect(page.locator("#view")).toHaveText(/reconnect to Wi-Fi/);

  settings.pairing = "paired";
  settings.wirelessButton = { name: "<b>Shutter</b>", kind: "shutter" };
  await page.reload();
  await expect(page.locator("#view")).toContainText("<b>Shutter</b> · Camera shutter button");
  await expect(page.getByRole("button", { name: "Pair button" })).toHaveCount(0);
  settings.wirelessButton = { name: "", kind: "remote" }; // the name is optional
  await page.reload();
  await expect(page.getByText("OBS Remote", { exact: true })).toBeVisible();
  await page.getByRole("button", { name: "Remove" }).click();
  await expect(page.getByRole("button", { name: "Pair button" })).toBeVisible();
  expect(posts).toEqual(["pair?kind=remote", "remove?"]);
  expect(dialogs.at(-1)).toBe("Remove?");

  // Without a wired button, removing the paired button locks the OBS into configuration mode.
  settings.wirelessButton = { name: "OBS Remote A1B2", kind: "remote" };
  settings.wiredButton = false;
  await page.reload();
  await page.getByRole("button", { name: "Remove" }).click();
  expect(dialogs.at(-1)).toMatch(/start in configuration mode/);
  expect(posts).toHaveLength(3);
});
test("the wired button is a setting of the Bluetooth form", async ({ page }) => {
  const settings = { bluetooth: true, wiredButton: true, wirelessButton: null, pairing: "" };
  const posts = [];
  await page.route("**/api/v1/settings", (r) => r.fulfill({ json: settings }));
  await page.route("**/api/v1/settings/bluetooth", (r) => {
    posts.push(r.request().postData());
    settings.wiredButton = /wiredButton=on/.test(r.request().postData());
    return r.fulfill({ json: { ok: true } });
  });
  await page.goto("./#bluetooth/settings");
  const wired = page.getByLabel("Wired button connected");
  await expect(wired).toBeChecked(); // the default, like before the wireless buttons
  await wired.uncheck();
  await page.getByRole("button", { name: "Save" }).click();
  await expect(page.getByText("Saved")).toBeVisible();
  await expect(wired).not.toBeChecked();
  await wired.check();
  await page.getByRole("button", { name: "Save" }).click();
  await expect(wired).toBeChecked();
  // The checkboxes of one form travel together: unchecked ones are missing.
  expect(posts).toEqual(["bluetooth=on", "bluetooth=on&wiredButton=on"]);
});
test("Bluetooth has one navigation parent per entry point", async ({ page }) => {
  for (const key of ["settings", "more"]) {
    await page.goto("./#" + key);
    await page.locator('#view a[href^="#bluetooth"]').click();
    await expect(page.locator(".parent-link")).toHaveAttribute("href", "#" + key);
    await expect(page.locator("nav [aria-current]")).toHaveCount(1);
  }
});

test("mobile event map keeps the selected order, measured echoes and list position", async ({
  page,
}) => {
  const csv = require("node:fs")
    .readFileSync("dev/fixtures/ride.csv", "utf8")
    .replace("159;100;0;", "159;100;1;");
  await page.route("**/sd?*", (r) => r.fulfill({ body: csv, contentType: "text/csv" }));
  await page.setViewportSize({ width: 320, height: 660 });
  await page.goto("./#track/%2Ftest.obsdata.csv");
  const frame = page.frameLocator("iframe");
  await frame.locator('[data-view="events"]').click();
  const events = frame.locator('[data-panel="events"]');
  await expect(events).toContainText("Left handlebar clearance");
  await expect(events.locator("th").nth(2)).toHaveText("Calculated cm");
  await events.locator("summary").click();
  await events.getByLabel("Sort events").selectOption("distance");
  await events.locator("summary").click();
  await events.locator("tbody tr").first().click();
  const panel = frame.locator('[data-panel="localmap"]');
  await expect(panel.locator(".event-bar")).toContainText("82 cm");
  await expect(panel).toContainText("Sensor distance");
  await expect(panel).toContainText("L 114 cm");
  await expect(panel).toContainText("Handlebar clearance: L 82 / R 100 cm");
  await expect(panel).toContainText("Echoes within ±2 s");
  await expect(panel.locator("canvas")).toBeInViewport();
  await expect(panel.getByRole("button", { name: "Previous event" })).toBeDisabled();
  await panel.getByRole("button", { name: "Next event" }).click();
  await expect(panel.locator(".event-bar")).toContainText("159 cm");
  await expect(panel.getByRole("button", { name: "Next event" })).toBeDisabled();
  await panel.getByRole("button", { name: "Event list" }).click();
  await expect(events.locator("tr[aria-current]")).toContainText("159");
});
test("only Pro v2.1 uses SPI for the flash progress hint", async ({ page }) => {
  let variant = "OBS Pro v2.1";
  await page.route("**/api/v1/status", (r) =>
    r.fulfill({ json: { hardware: "Pro", variant, firmware: "v0.24.1072" } }),
  );
  await page.route("**/api/v1/update/status", (r) =>
    r.fulfill({ json: { firmware: "v0.24.1072", flash: "v0.5.142" } }),
  );
  await page.goto("./#update");
  await expect(page.getByText(/SPI display may stay blank/)).toBeVisible();
  variant = "OBS Pro v2.2/v2.3";
  await page.reload();
  await expect(page.getByText(/OLED shows/)).toBeVisible();
  await expect(page.getByText(/SPI display/)).toHaveCount(0);
});
test("technical details recover after a failed read without reloading the page", async ({
  page,
}) => {
  let attempts = 0;
  await page.route("**/api/v1/device?details=1", (r) =>
    ++attempts === 1
      ? r.fulfill({ status: 400, json: { error: "invalid" } })
      : r.fulfill({ json: { hardware: { Chip: "ESP32" } } }),
  );
  await page.goto("./#device");
  await page.getByText("Technical details", { exact: true }).click();
  await page.getByRole("button", { name: "Try again", exact: true }).click();
  await expect(page.getByText("ESP32", { exact: true })).toBeVisible();
  expect(attempts).toBe(2);
});

test("track conflicts keep both files and cancelling deletion sends no request", async ({
  page,
}) => {
  const name = "2026-01-01T12.00.00-demo.obsdata.csv";
  const writes = [];
  page.on("request", (request) => {
    if (request.url().endsWith("/files/action"))
      writes.push(request.postDataJSON());
  });
  page.on("dialog", (dialog) =>
    dialog.message().includes("Delete permanently")
      ? dialog.dismiss()
      : dialog.accept(),
  );
  await page.goto("./");
  const file = page.locator(".file").filter({ has: page.locator(`a[href$="${name}"]`) });
  const conflict = page.getByText("A file with this name already exists", {
    exact: false,
  });
  for (const action of ["Move to trash", "Restore to root"]) {
    if (action === "Restore to root")
      await page.getByText("Trash", { exact: true }).click();
    await file.locator("input").check();
    await page.getByRole("button", { name: action }).click();
    await expect(conflict).toBeVisible();
    await expect(file.locator("input")).not.toBeChecked();
    await expect(page.locator(".folder-count")).toHaveText(["3", "1", "1"]);
  }
  await file.locator("input").check();
  await page.getByRole("button", { name: "Delete permanently" }).click();
  await expect(file.locator("input")).toBeChecked();
  expect(writes).toEqual([
    { path: "/" + name, action: "trash" },
    { path: "/trash/" + name, action: "restore" },
  ]);
});

test("root and preview deep links load the same UI with private details on demand", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 640 });
  await page.addInitScript(() => localStorage.setItem("obs.language", "de"));
  await page.route("**/sd?path=%2Fride.obsdata.csv", (route) =>
    route.fulfill({ path: "dev/fixtures/ride.csv", contentType: "text/csv" }),
  );
  for (const entry of ["/", "/ui/"]) {
    await page.goto(entry + "#device");
    await page.getByText("Technische Details", { exact: true }).click();
    await expect(page.getByText("Gültig", { exact: true })).toBeVisible();
    await expect(page.getByText("SPIFFS-Dateien", { exact: true })).toBeVisible();
    await expect(page.getByText("Firmware-Build", { exact: true })).toBeVisible();
    await expect(page.getByText("Minimum nach erstem TLS-Aufbau (B)", { exact: true })).toBeVisible();
    await expect(page.getByText("115.128", { exact: true })).toBeVisible();
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(320);
    await page.goto(entry + "#more");
    await expect(page.locator('#view a[href="/legacy/"]')).toBeVisible();
    await expect(page.locator('#view a[href="/"]')).toHaveCount(0);
    await page.goto(entry + "#track/%2Fride.obsdata.csv");
    await expect(page.getByText("Vergrößerte Ansicht schließen")).toBeVisible();
    await expect(page.frameLocator("iframe").locator("#workspace")).toBeVisible();
  }
});

async function expectRequiredDot(input, visible) {
  const label = input.locator("../span");
  await expect(label).toBeVisible();
  await expect
    .poll(() =>
      label.evaluate((node) => getComputedStyle(node, "::after").display === "inline-block"),
    )
    .toBe(visible);
}
test("security matches the display and marks only empty required inputs", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 700 });
  await page.goto("./#security");
  const code = page.locator(".fingerprint");
  await expect(code).toBeVisible();
  expect(await code.innerText()).toBe(Array(4).fill("0123456789abcdef").join("\n"));
  const lines = await code.evaluate(
    (node) => node.offsetHeight / parseFloat(getComputedStyle(node).lineHeight),
  );
  expect(lines).toBe(4);
  const pin = page.locator("input[name=pin]");
  await expectRequiredDot(pin, true);
  await pin.fill("1");
  await expectRequiredDot(pin, false);
  await pin.clear();
  await expectRequiredDot(pin, true);
});
test("saved portal token only becomes mandatory on a destination change", async ({ page }) => {
  await page.goto("./#portal");
  const token = page.locator("input[name=token]");
  const url = page.locator("input[name=url]");
  await expectRequiredDot(token, false);
  await url.fill((await url.inputValue()) + "/");
  await expectRequiredDot(token, false);
  await url.fill("https://another.example.org");
  await expectRequiredDot(token, true);
  await page.locator("input[name=clear]").check();
  await expectRequiredDot(token, false);
});

test("live self-test clears its read error on recovery", async ({ page }) => {
  await page.route(
    "**/api/v1/selftest",
    (r) => r.fulfill({ status: 503, json: { error: "timeout" } }),
    {
      times: 1,
    },
  );
  await page.goto("./#selftest");
  await expect(page.locator("#notice")).toHaveText("Request timed out");
  await expect(page.locator("#view")).toContainText("SSD1306");
  await expect(page.locator("#notice")).toBeEmpty();
});

test("GPS recovery preserves a newer statistics notice", async ({ page }) => {
  await page.route(
    "**/api/v1/gps?*",
    (r) => r.fulfill({ status: 503, json: { error: "timeout" } }),
    {
      times: 1,
    },
  );
  await page.goto("./#gps");
  await expect(page.locator("#notice")).toHaveText("Request timed out");
  await page.getByText("Request statistics").click();
  await expect(page.locator("#view")).toContainText("48.76298");
  await expect(page.locator("#notice")).toContainText("Statistics requested");
});

test("track estimates show progress and continue after a failed read", async ({ page }) => {
  let release;
  const gate = new Promise((resolve) => (release = resolve));
  await page.route(
    "**/sd?*",
    async (route) => {
      await gate;
      await route.fulfill({ status: 503, json: { error: "storage" } });
    },
    { times: 1 },
  );
  await page.goto("./");
  const sizes = page.locator(".file small");
  const toggle = page.getByLabel("Estimate track lengths");
  await expect(sizes.first()).toContainText("Length pending");
  await toggle.uncheck();
  await expect(sizes.first()).not.toContainText("Length pending");
  await toggle.check();
  try {
    await expect(sizes.first()).toContainText("Estimating…");
    await expect(sizes.nth(1)).toContainText("Length pending");
  } finally {
    release();
  }
  await expect(sizes.first()).not.toContainText("Estimating…");
  await expect(sizes.nth(1)).toContainText("9 m");
});

test("German event list separates stored and calculated clearance at phone width", async ({
  page,
}) => {
  await page.setViewportSize({ width: 320, height: 660 });
  await page.addInitScript(() => {
    localStorage.setItem("obs.language", "de");
    localStorage.setItem("obsAnalyzerPrefs", JSON.stringify({ lang: "de" }));
  });
  const body = require("node:fs")
    .readFileSync("dev/fixtures/ride.csv", "utf8")
    .replace(";82;100;1;", ";80;100;1;");
  await page.route("**/sd?*", (r) => r.fulfill({ body, contentType: "text/csv" }));
  await page.goto("./#track/%2Ftest.obsdata.csv");
  const frame = page.frameLocator("iframe");
  await frame.locator('[data-view="events"]').click();
  const events = frame.locator('[data-panel="events"]');
  await expect(events.locator("th").nth(2)).toHaveText("Berechnet cm");
  await expect(events.locator("td").nth(1)).toHaveText("80");
  await expect(events.locator("td").nth(2)).toHaveText("82");
  expect(await events.locator(".tablewrap").evaluate((n) => n.scrollWidth <= n.clientWidth)).toBe(
    true,
  );
  await events.locator("tbody tr").first().click();
  const panel = frame.locator('[data-panel="localmap"]');
  await expect(panel).toContainText("Sensorabstand");
  await expect(panel).toContainText("Abstand ab Lenker: L 82 / R 100 cm");
});
test("power options confirm one request and limit shutdown to Pro v2.1", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 568 });
  const posts = [];
  page.on("request", (r) => {
    if (r.url().endsWith("/api/v1/power")) posts.push(r.postData());
  });
  const power = page.getByRole("button", { name: "Power options" });
  const dialog = page.getByRole("dialog");
  await page.goto("./#backup");
  await page.getByText("Restart OpenBikeSensor", { exact: true }).click();
  await expect(dialog).toBeVisible();
  await expect(dialog.getByText("Power off")).toHaveCount(0);
  await dialog.getByText("Cancel").click();
  await power.click();
  await checkAccessibility(page);
  page.once("dialog", (d) => d.dismiss());
  await dialog.getByText("Restart in road mode").click();
  await expect(dialog).toBeVisible();
  expect(posts).toEqual([]);
  page.once("dialog", (d) => d.accept());
  await dialog.getByText("Restart in server mode").click();
  await expect(page.getByRole("button", { name: "Refresh" })).toBeVisible();
  for (const variant of ["OBS Pro v2.2/v2.3", "OBS Pro v2.1"]) {
    const canSleep = variant === "OBS Pro v2.1";
    await page.route("**/api/v1/status", (r) =>
      r.fulfill({ json: { variant, hardware: "Pro", firmware: "v0.24-dev", name: "Test" } }),
    );
    if (canSleep)
      await page.route("**/api/v1/power", (r) => r.fulfill({ status: 202, json: { ok: true } }));
    await page.reload();
    await power.click();
    await expect(dialog.getByText("Power off")).toHaveCount(canSleep ? 1 : 0);
    page.once("dialog", (d) => d.accept());
    await dialog.getByText(canSleep ? "Power off" : "Restart in road mode").click();
    await expect(power).toBeDisabled();
  }
  expect(posts).toEqual(["mode=server", "mode=road", "mode=off"]);
});
test("German power dialog supports Escape and protects unsaved settings", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 568 });
  await page.goto("./#bike");
  await page.getByLabel("Left (cm)").waitFor();
  await page.locator("#language").click();
  const power = page.getByRole("button", { name: "Ein/Aus" });
  await power.click();
  const dialog = page.getByRole("dialog");
  await expect(dialog.getByText("Im Fahrmodus neu starten")).toBeVisible();
  expect(await dialog.evaluate((d) => d.scrollWidth <= d.clientWidth)).toBe(true);
  await page.keyboard.press("Escape");
  await expect(dialog).toHaveCount(0);
  await page.locator('input[name="left"]').fill("45");
  await power.click();
  await expect(dialog).toHaveCount(0);
  await expect(page.locator("#notice")).toHaveText("Bitte zuerst speichern.");
  await expect(page.locator('input[name="left"]')).toHaveValue("45");
});
test("GPS receive buffer overflows update live and appear in the diagnostic report", async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 640 });
  await page.goto("./#gps");
  const count = page.locator("dt", { hasText: "Receive buffer overflows" }).locator("xpath=following-sibling::dd[1]");
  await expect(count).toHaveText("0");
  await page.route("**/api/v1/gps?log=0", (r) =>
    r.fulfill({ json: { Alive: true, "Receive buffer overflows": 1234 } }),
  );
  await expect(count).toHaveText("1,234");
  await page.locator("#language").click();
  const german = page.locator("dt", { hasText: "Empfangspuffer-Überläufe" }).locator("xpath=following-sibling::dd[1]");
  await expect(german).toHaveText("1.234");
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(320);
  await page.evaluate(() => (location.hash = "device"));
  await expect(page.locator("#view textarea")).toHaveValue(/Receive buffer overflows: 1234/);
  await expect(german).toHaveText("1.234");
});
