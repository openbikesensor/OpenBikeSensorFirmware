function newer(tag, installed) {
  const parse = (v) => {
    const m = /^v?(\d+)\.(\d+)(?:\.(\d+))?(?:-(dev|RC)(\d*)?)?$/i.exec(v);
    return m && [+m[1], +m[2], m[4] ? 0 : 1, +(m[3] || m[5] || 0)];
  };
  const a = parse(tag),
    b = parse(installed);
  if (!a || !b) return false;
  const diff = a.findIndex((v, i) => v !== b[i]);
  return diff >= 0 && a[diff] > b[diff];
}
function updateBadge() {
  const tag = prefs.get("stable");
  $("#badge").hidden = !tag || !newer(tag, device.firmware);
  $("#badge").ariaLabel = t("available") + " " + tag;
  $("#badge").title = $("#badge").ariaLabel;
}
let releaseFetch;
async function releases(flash = false) {
  const project = flash ? "OpenBikeSensorFlash" : "OpenBikeSensorFirmware";
  const result = await fetch(
    "https://api.github.com/repos/openbikesensor/" + project + "/releases?per_page=30",
    { credentials: "omit", referrerPolicy: "no-referrer", signal: AbortSignal.timeout(12000) },
  );
  if (!result.ok) throw Error("releasesFailed");
  const list = [];
  for (const r of await result.json()) {
    const asset = r.assets.find((a) => a.name === (flash ? "flash.bin" : "firmware.bin"));
    if (
      !r.draft &&
      asset?.browser_download_url.startsWith(
        "https://github.com/openbikesensor/" + project + "/releases/download/",
      )
    )
      list.push({ tag: r.tag_name, url: asset.browser_download_url, pre: r.prerelease });
  }
  if (!flash) {
    const stable = list.find((r) => !r.pre);
    if (stable) prefs.set("stable", stable.tag);
    updateBadge();
  }
  return list;
}
function firmwareReleases() {
  if (!releaseFetch) {
    prefs.set("lastCheck", Date.now());
    releaseFetch = releases().finally(() => {
      releaseFetch = null;
    });
  }
  return releaseFetch;
}
function dailyCheck() {
  updateBadge();
  if (prefs.get("automatic") !== "off" && Date.now() - Number(prefs.get("lastCheck")) >= 86400000)
    firmwareReleases().catch(() => {});
}
async function updates(signal) {
  const info = await api("update/status");
  if (signal.aborted) return;
  const pre = check("pre", false),
    auto = check("automatic", prefs.get("automatic") !== "off");
  auto.onchange = () => prefs.set("automatic", auto.firstChild.checked ? "on" : "off");
  const status = card(),
    forms = el("div", { className: "grid" });
  const unsafe = check("unsafe", false);
  let installing = false;
  async function verify(flash, tag, baseline) {
    status.replaceChildren(t("reconnect"));
    status.scrollIntoView({ block: "nearest" });
    for (const ms of [2000, 4000, 8000, 12000, 15000]) {
      await new Promise((resolve) => setTimeout(resolve, ms));
      if (signal.aborted) return;
      let next;
      try {
        next = await api("update/status");
      } catch {
        continue;
      }
      const version = flash ? next.flash : next.firmware;
      if (next.result?.startsWith("Update failed")) {
        status.replaceChildren(next.result);
        return;
      }
      if (
        version &&
        (tag ? version.replace(/^v/, "") === tag.replace(/^v/, "") : version !== baseline)
      ) {
        info[flash ? "flash" : "firmware"] = version;
        if (!flash) {
          device.firmware = version;
          $("#version").textContent = device.hardware + " · " + version;
          updateBadge();
        }
        status.replaceChildren(
          t("verified") + " " + version,
          button("refresh", () => navigate(true)),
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
        await request(flash ? "/updateFlashUrl" : "/updateSdUrl", {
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
    const manual = fileUpload("binary", target, ".bin", () => verify(flash, null, version));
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
    for (const [part, get] of [
      [firmware, firmwareReleases],
      [flash, () => releases(true)],
    ]) {
      if (!part.show || signal.aborted) continue;
      try {
        const list = await get();
        part.show(list);
        part.releases = list;
      } catch {
        part.failed();
      }
    }
  }
  status.append(info.result || t("interrupt"));
  view.append(
    status,
    row(auto, pre, button("refresh", refresh)),
    forms,
    details("advanced", unsafe, hint("unsafeWarning")),
  );
  await refresh();
}
