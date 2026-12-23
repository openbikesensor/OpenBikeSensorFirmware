let device = {},
  current = new AbortController(),
  dirty = false,
  lastHash = "";
const menus = { settings: sections, more: ["device", "sd", "gps", "bluetooth", "about"] };
const nav = document.querySelector("nav");
function about() {
  view.append(
    card(
      title("project"),
      t("thanks"),
      "OpenBikeSensor " + device.firmware,
      row(
        external("Website", "https://www.openbikesensor.org/"),
        external("docs", "https://www.openbikesensor.org/docs/"),
        external("forum", "https://forum.openbikesensor.org/"),
        external("GitHub", "https://github.com/openbikesensor/OpenBikeSensorFirmware/issues"),
      ),
    ),
    card(
      title("licenses"),
      "© OpenBikeSensor Contributors",
      external(
        "LGPL-3.0-or-later",
        "https://github.com/openbikesensor/OpenBikeSensorFirmware/blob/main/LICENSE",
      ),
      external("Logo · Lukas Betzler", "https://github.com/turbo-distortion/OpenBikeSensor-Logo"),
      hint("favicon"),
      external("CC BY-SA 4.0", "https://creativecommons.org/licenses/by-sa/4.0/"),
    ),
  );
}
function menu(key) {
  view.append(el("div", { className: "grid" }, ...menus[key].map((k) => link(k, "#" + k, "tile"))));
  if (key === "more")
    view.append(
      row(
        link("original", "/"),
        button("reboot", async () => {
          if (confirm(t("reboot") + "?")) {
            await api("reboot", {});
            notice(t("restartNeeded"));
          }
        }),
      ),
    );
}
async function navigate(force = false) {
  if (dirty && !force && !confirm(t("discard"))) {
    history.replaceState(null, "", lastHash || "#tracks");
    return;
  }
  dirty = false;
  lastHash = location.hash;
  current.abort();
  current = new AbortController();
  const signal = current.signal;
  const [key, arg] = lastHash.slice(1).split("/");
  const page = key || "tracks";
  document.documentElement.lang = lang;
  $("#language").textContent = lang === "en" ? "DE" : "EN";
  nav.replaceChildren();
  for (const k of ["tracks", "update", "settings", "more", "device", "sd", "gps", "about"]) {
    const a = link(k, "#" + k, menus.more.includes(k) ? "desktop" : "");
    if (
      k === page ||
      (k === "tracks" && page === "track") ||
      (k === "settings" && sections.includes(page))
    )
      a.setAttribute("aria-current", "page");
    const paths = {
      tracks:
        "M6 17 Q22 17 12 12 T18 7 M6 20a3 3 0 1 0 0-6a3 3 0 1 0 0 6 M18 10a3 3 0 1 0 0-6a3 3 0 1 0 0 6",
      update: "M12 3v13m-5-5 5 5 5-5M4 16v5h16v-5",
      settings:
        "M3 7h3m4 0h11M3 17h11m4 0h3M8 5a2 2 0 1 0 0 4a2 2 0 1 0 0-4M16 15a2 2 0 1 0 0 4a2 2 0 1 0 0-4",
      more: "M4 12h1m6 0h1m6 0h1",
    };
    if (paths[k]) {
      const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
      svg.setAttribute("viewBox", "0 0 24 24");
      svg.setAttribute("aria-hidden", "true");
      const path = document.createElementNS(svg.namespaceURI, "path");
      path.setAttribute("d", paths[k]);
      svg.append(path);
      a.prepend(svg);
    }
    nav.append(a);
  }
  $("#version").textContent = device.firmware ? device.hardware + " · " + device.firmware : "";
  $("#name").textContent = device.name || "OpenBikeSensor";
  $("h1").textContent = t(page);
  document.title = t(page) + " · OpenBikeSensor";
  $("h1").focus();
  window.scrollTo(0, 0);
  view.replaceChildren();
  notice(t("loading"));
  try {
    if (!device.firmware || force) {
      const data = await api("status");
      if (signal.aborted) return;
      device = data;
      $("#version").textContent = device.hardware + " · " + device.firmware;
      $("#name").textContent = device.name;
    }
    notice();
    if (Object.hasOwn(menus, page)) menu(page);
    else if (sections.includes(page)) await settings(page, signal);
    else if (page === "tracks" || page === "sd")
      await fileBrowser(page === "tracks", decodeURIComponent(arg || "/"), signal);
    else if (page === "track") await track(decodeURIComponent(arg), signal);
    else if (page === "gps") await gpsView(signal);
    else if (page === "device") await diagnostics(signal);
    else if (page === "about") about();
    else if (page === "update") await updates(signal);
    else location.hash = "tracks";
  } catch (e) {
    if (!signal.aborted) {
      report(e);
      view.append(button("retry", () => navigate(true)));
    }
  }
  if (!signal.aborted && device.firmware) dailyCheck();
}
$("#language").onclick = () => {
  if (dirty && !confirm(t("discard"))) return;
  lang = lang === "de" ? "en" : "de";
  prefs.set("language", lang);
  dirty = false;
  navigate();
};
window.onhashchange = () => navigate();
window.onbeforeunload = (e) => {
  if (dirty) {
    e.preventDefault();
    e.returnValue = true;
  }
};
navigate();
