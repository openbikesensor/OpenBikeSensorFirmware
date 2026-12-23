// Explicitly invoked by tools/obs_ui_update.py only. Do not run during routine smoke tests.
const { chromium, expect } = require("@playwright/test");
const { X509Certificate, createHash } = require("node:crypto");
const { readFileSync } = require("node:fs");

async function githubCycle(page, origin, tag, recovery) {
  await page.getByLabel("Include pre-releases").check();
  await page.getByRole("combobox", { name: "Firmware", exact: true }).selectOption({ label: tag });
  page.once("dialog", (dialog) => dialog.accept());
  const ack = page.waitForResponse(origin + "/api/v1/update/firmware");
  await page.getByRole("button", { name: "Install", exact: true }).first().click();
  expect((await ack).status()).toBe(202);
  console.log("GitHub download queued", tag);
  await expect(page.getByText("Installed version verified " + tag)).toBeVisible({
    timeout: 210000,
  });
  console.log("Verified", tag, "restoring local firmware");

  // Unified releases before /ui/ support the original file installer.
  await page.goto(origin + "/updatesd");
  await page.locator("#upload-form input[type=file]").setInputFiles(recovery.path);
  const upload = page.waitForResponse(origin + "/updatesd", { timeout: 250000 });
  await page.locator("#upload-form input[type=submit]").click();
  expect((await upload).status()).toBe(200);
  console.log("Recovery upload accepted");
  await expect
    .poll(
      async () => {
        try {
          const r = await page.goto(origin + "/api/v1/update/status", { timeout: 10000 });
          if (r?.ok()) return (await r.json()).firmwareBuild;
        } catch {
          // HTTPS is offline during installation. Only repeat the status read.
        }
        return null;
      },
      { timeout: 150000, intervals: [5000, 10000] },
    )
    .toBe(recovery.build);
  console.log("Restored local build", recovery.build.slice(0, 12));
}

async function run({ origin, pem, auth, images, github }) {
  const key = new X509Certificate(pem).publicKey.export({ type: "spki", format: "der" });
  const pin = createHash("sha256").update(key).digest("base64");
  const browser = await chromium.launch({ args: ["--ignore-certificate-errors-spki-list=" + pin] });
  try {
    const page = await browser.newPage({ locale: "en" });
    await page.route("**/*", (route) => {
      const request = route.request();
      const url = new URL(request.url());
      if (
        github &&
        url.origin === "https://api.github.com" &&
        request.method() === "GET" &&
        !request.headers().authorization &&
        /^\/repos\/openbikesensor\/OpenBikeSensor(Firmware|Flash)\/releases$/.test(url.pathname)
      )
        return route.continue();
      if (url.origin !== origin) return route.abort();
      if (github && request.method() === "POST" && url.pathname !== "/updatesd") {
        const fields = new URLSearchParams(request.postData());
        const expected =
          "https://github.com/openbikesensor/OpenBikeSensorFirmware/releases/download/" +
          github +
          "/firmware.bin";
        if (
          url.pathname !== "/api/v1/update/firmware" ||
          fields.get("downloadUrl") !== expected ||
          fields.get("unsafe") !== "0"
        )
          return route.abort();
      }
      return route.continue({ headers: { ...request.headers(), authorization: auth } });
    });
    await page.addInitScript(() => localStorage.setItem("obs.automatic", "off"));
    const initial = page.waitForResponse(origin + "/api/v1/update/status");
    await page.goto(origin + "/ui/#update");
    const hasBuild = Boolean((await (await initial).json()).firmwareBuild);
    if (!hasBuild && images.length > 1)
      throw Error("Install firmware with build verification first");
    if (github) {
      await githubCycle(page, origin, github, images[0]);
      return;
    }
    for (const { part, path, build } of images) {
      const flash = part === "flash";
      const manual = page
        .locator("details")
        .filter({ hasText: "Install from file" })
        .nth(flash ? 1 : 0);
      await manual.locator("summary").click();
      await manual.locator("input").setInputFiles(path);
      page.once("dialog", (dialog) => dialog.accept());
      console.log("Uploading", part);
      const response = page.waitForResponse(origin + (flash ? "/updateFlash" : "/updatesd"), {
        timeout: 250000,
      });
      await manual.getByRole("button", { name: "Install", exact: true }).click();
      const upload = await response;
      if (!upload.ok()) throw Error("Upload HTTP " + upload.status());
      console.log("Upload accepted, awaiting build verification");
      const status = await page.waitForResponse(
        (r) => r.url() === origin + "/api/v1/update/status" && r.ok(),
        { timeout: 130000 },
      );
      const data = await status.json();
      expect(data.failed).toBe(false);
      expect(data[part + "Build"]).toBe(build);
      if (hasBuild)
        await expect(page.getByText("Installed version verified " + data[part])).toBeVisible();
      console.log(part, data[part], "verified", build.slice(0, 12));
    }
  } finally {
    await browser.close();
  }
}
run(JSON.parse(readFileSync(0, "utf8"))).catch((error) => {
  console.error(error.message);
  process.exitCode = 1;
});
