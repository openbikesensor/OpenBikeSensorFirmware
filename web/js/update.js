function newer(tag, installed) {
  const parse = (v) => {
    const m = /^v?(\d+)\.(\d+)(?:\.(\d+))?(?:-(dev|alpha|beta|RC)[.-]?(\d*))?$/i.exec(v);
    if (!m) return null;
    const stage = ["dev", "alpha", "beta", "rc", "stable"].indexOf(m[4]?.toLowerCase() || "stable");
    return [+m[1], +m[2], +(m[3] || 0), stage, +(m[5] || 0)];
  };
  const a = parse(tag),
    b = parse(installed);
  if (!a || !b) return false;
  const diff = a.findIndex((v, i) => v !== b[i]);
  return diff >= 0 && a[diff] > b[diff];
}
function updateBadge() {
  const available = [];
  for (const part of ["firmware", "flash"]) {
    const installed = device[part];
    if (installed == null) continue;
    for (const type of ["stable", "beta"]) {
      const tag = prefs.get(part + "." + type);
      if (tag && (!installed || newer(tag, installed))) {
        available.push({ part, tag, type });
        break;
      }
    }
  }
  const badge = $("#badge");
  badge.hidden = !available.length;
  badge.textContent = !available.length
    ? ""
    : available.every((r) => r.type === "beta")
      ? "β"
      : available.length === 2
        ? "2"
        : "";
  badge.title = badge.ariaLabel =
    t("available") +
    " " +
    available
      .map(
        (r) =>
          t(r.part === "flash" ? "flashApp" : "firmware") +
          " " +
          r.tag +
          (r.type === "beta" ? " (beta)" : ""),
      )
      .join(", ");
}
let releaseFetch;
async function releases(flash = false) {
  const project = flash ? "OpenBikeSensorFlash" : "OpenBikeSensorFirmware";
  const result = await fetch(
    "https://api.github.com/repos/openbikesensor/" + project + "/releases?per_page=30",
    {
      credentials: "omit",
      referrerPolicy: "no-referrer",
      signal: AbortSignal.timeout(12000),
    },
  );
  if (!result.ok) throw Error("releasesFailed");
  const list = [];
  for (const r of await result.json()) {
    if (r.draft) continue;
    const find = (name) => r.assets.find((a) => a.name === name);
    let asset = find(flash ? "flash.bin" : "firmware.bin");
    if (!flash && device.hardware === "Pro") {
      // Older releases sometimes shipped a Classic image only.
      const pro = find("Zfirmware-obspro.bin") || find("firmware-obspro.bin");
      const unified = r.tag_name === "v0.24.1072" || newer(r.tag_name, "v0.24.1072");
      if (!unified || (pro && (!asset?.digest || asset.digest !== pro.digest))) asset = pro;
    }
    const base = "https://github.com/openbikesensor/" + project + "/releases/download/";
    if (asset && asset.browser_download_url === base + r.tag_name + "/" + asset.name)
      list.push({
        tag: r.tag_name,
        url: asset.browser_download_url,
        pre: r.prerelease,
      });
  }
  const part = flash ? "flash" : "firmware";
  for (const type of ["stable", "beta"]) {
    const release = list
      .filter((r) => Boolean(r.pre) === (type === "beta"))
      .reduce((latest, r) => (!latest || newer(r.tag, latest.tag) ? r : latest), null);
    prefs.set(part + "." + type, release?.tag || "");
  }
  updateBadge();
  return list;
}
function checkReleases() {
  if (!releaseFetch) {
    prefs.set("lastCheck", Date.now());
    releaseFetch = (async () => {
      const firmware = await releases().catch(() => null);
      const flash = await releases(true).catch(() => null);
      return { firmware, flash };
    })().finally(() => {
      releaseFetch = null;
    });
  }
  return releaseFetch;
}
function dailyCheck() {
  updateBadge();
  if (prefs.get("automatic") !== "off" && Date.now() - Number(prefs.get("lastCheck")) >= 86400000)
    checkReleases();
}
async function updates(signal) {
  const info = await api("update/status");
  if (signal.aborted) return;
  device.flash = info.flash;
  updateBadge();
  const pre = check("pre", $("#badge").textContent === "β"),
    auto = check("automatic", prefs.get("automatic") !== "off");
  auto.onchange = () => prefs.set("automatic", auto.firstChild.checked ? "on" : "off");
  const status = card(),
    forms = el("div", { className: "grid" });
  const unsafe = check("unsafe", false);
  let installing = false;
  function instructions() {
    if (device.variant === "OBS Pro v2.1") return t("spiInstall");
    if (
      device.variant &&
      (info.flash?.replace(/^v/, "") === "0.5.142" || newer(info.flash, "v0.5.142"))
    )
      return t("oledInstall");
    return t("interrupt");
  }
  async function verify(flash, tag, baseline, file) {
    // ESP-IDF app_elf_sha256 follows the image and segment headers plus 144 descriptor bytes.
    const build =
      file && file.size >= 208
        ? Array.from(new Uint8Array(await file.slice(176, 208).arrayBuffer()), (b) =>
            b.toString(16).padStart(2, "0"),
          ).join("")
        : null;
    status.replaceChildren(t("reconnect"));
    if (!flash) status.append(hint(instructions()));
    status.scrollIntoView({ block: "nearest" });
    for (const ms of [2000, 4000, 8000, 12000, 15000, 15000, 15000, 15000]) {
      await new Promise((resolve) => setTimeout(resolve, ms));
      if (signal.aborted) return;
      let next;
      try {
        next = await api("update/status");
      } catch (error) {
        // Older firmware identifies itself in the HTTP response but has no SPA or status API.
        if (flash || !tag || error.httpStatus !== 404 || error.server !== "OBS/" + tag) continue;
        next = { firmware: tag, legacy: true };
      }
      const version = flash ? next.flash : next.firmware;
      if (next.failed) {
        status.replaceChildren(next.result);
        return;
      }
      const installed = flash ? next.flashBuild : next.firmwareBuild;
      const matches = tag
        ? version?.replace(/^v/, "") === tag.replace(/^v/, "")
        : build && installed
          ? build === installed
          : version !== baseline;
      if (version && matches) {
        info[flash ? "flash" : "firmware"] = version;
        device[flash ? "flash" : "firmware"] = version;
        updateBadge();
        if (!flash) {
          $("#version").textContent = device.hardware + " · " + version;
        }
        if (next.legacy) forms.replaceChildren();
        status.replaceChildren(
          t("verified") + " " + version,
          next.legacy ? link("original", "/") : button("refresh", () => navigate(true)),
        );
        return;
      }
    }
    status.replaceChildren(
      t("unknown"),
      button("refresh", () => navigate(true)),
    );
  }
  function panel(flash) {
    const key = flash ? "flash" : "firmware",
      version = info[key],
      target = flash ? "/updateFlash" : "/updatesd";
    const list = stack(hint("loading")),
      installed = stack(
        title(flash ? "flashApp" : key),
        t("installed") + " " + (version || t("missing")),
      );
    if (!flash && device.hardware === "Pro") installed.append(hint("proFirmware"));
    if (!flash && !info.flash) return card(installed, hint("repair"));
    async function install(r) {
      if (installing || !confirm(t("interrupt") + " " + r.tag)) return;
      if (newer(version, r.tag) && !confirm(t("downgrade") + "?")) return;
      const ignore = unsafe.firstChild.checked;
      unsafe.firstChild.checked = false;
      if (ignore && !confirm(t("unsafeWarning"))) return;
      installing = true;
      forms.inert = true;
      try {
        status.replaceChildren(t("preparing"));
        await api("update/" + key, {
          downloadUrl: r.url,
          unsafe: ignore ? "1" : "0",
        });
        await verify(flash, r.tag, version);
      } finally {
        forms.inert = false;
        installing = false;
      }
    }
    function show(all) {
      const choices = all.filter((r) => pre.firstChild.checked || !r.pre);
      if (!choices.length) {
        list.replaceChildren(hint("unavailable"));
        return;
      }
      const select = el(
        "select",
        { ariaLabel: t(flash ? "flashApp" : key) },
        ...choices.map((r, i) => new Option(r.tag, i)),
      );
      const buttons = row();
      select.onchange = () => {
        const r = choices[select.value];
        buttons.replaceChildren(
          button(newer(version, r.tag) ? "downgrade" : "install", () => install(r), "primary"),
          external("download", r.url),
        );
      };
      select.onchange();
      list.replaceChildren(
        hint(newer(choices[0].tag, version) ? "available" : "choose"),
        select,
        buttons,
      );
    }
    const manual = fileUpload("binary", target, ".bin", (file) =>
      verify(flash, null, version, file),
    );
    const node = card(installed, list, details("manual", hint("manualHelp"), manual));
    return Object.assign(node, {
      show,
      failed: () => list.replaceChildren(hint("releasesFailed")),
    });
  }
  async function refresh() {
    const firmware = panel(false),
      flash = panel(true);
    forms.replaceChildren(firmware, flash);
    pre.onchange = () => {
      for (const panel of [firmware, flash]) if (panel.releases) panel.show(panel.releases);
    };
    const lists = await checkReleases();
    if (signal.aborted) return;
    for (const [part, list] of [
      [firmware, lists.firmware],
      [flash, lists.flash],
    ]) {
      if (!part.show) continue;
      if (list) {
        part.releases = list;
        part.show(list);
      } else part.failed();
    }
  }
  status.append(info.result || instructions());
  view.append(
    status,
    row(pre, button("refresh", refresh)),
    forms,
    details("advanced", unsafe, hint("unsafeWarning")),
    auto,
  );
  await refresh();
}
