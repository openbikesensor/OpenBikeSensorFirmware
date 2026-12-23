// Explicitly invoked by tools/obs_ui_update.py only. Do not run during routine smoke tests.
const { chromium, expect } = require("@playwright/test");
const { X509Certificate, createHash } = require("node:crypto");
const { readFileSync } = require("node:fs");

async function run({ origin, pem, auth, images }) {
  const key = new X509Certificate(pem).publicKey.export({ type: "spki", format: "der" });
  const pin = createHash("sha256").update(key).digest("base64");
  const browser = await chromium.launch({ args: ["--ignore-certificate-errors-spki-list=" + pin] });
  try {
    const page = await browser.newPage({ locale: "en" });
    await page.route("**/*", (route) => {
      const request = route.request();
      if (new URL(request.url()).origin !== origin) return route.abort();
      return route.continue({ headers: { ...request.headers(), authorization: auth } });
    });
    await page.addInitScript(() => localStorage.setItem("obs.automatic", "off"));
    const initial = page.waitForResponse(origin + "/api/v1/update/status");
    await page.goto(origin + "/ui/#update");
    const hasBuild = Boolean((await (await initial).json()).firmwareBuild);
    if (!hasBuild && images.length > 1)
      throw Error("Install firmware with build verification first");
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
