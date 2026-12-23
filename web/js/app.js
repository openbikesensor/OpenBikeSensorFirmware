let device = {},
  current = new AbortController(),
  dirty = false,
  lastHash = "";
const menus = { settings: sections, more: ["device", "sd", "gps", "bluetooth", "about"] };
const nav = document.querySelector("nav");
function rideAcross(signal) {
  $("header").after($("#cyclist").content.cloneNode(true));
  const lane = $("#ride"),
    bike = lane.querySelector(".rider"),
    pause = lane.querySelector(".pause");
  const wheels = lane.querySelectorAll(".wheel"),
    frame = lane.querySelector(".frame"),
    leg = lane.querySelector(".leg");
  let x = 0,
    direction = 1,
    angle = 0,
    previous = 0,
    animation;
  let paused = matchMedia("(prefers-reduced-motion: reduce)").matches;
  function turn() {
    direction *= -1;
    frame.style.transform = "scaleX(" + direction + ")";
  }
  function draw(now) {
    const limit = Math.max(0, lane.clientWidth - bike.offsetWidth);
    const step = previous && !paused ? Math.min(50, now - previous) * 0.095 : 0;
    previous = now;
    const next = Math.min(limit, Math.max(0, x + direction * step));
    angle += (next - x) / 22;
    x = next;
    bike.style.transform = "translateX(" + x + "px)";
    for (const wheel of wheels) wheel.style.transform = "rotate(" + angle + "rad)";
    const crank = (angle * direction) / 2;
    leg.setAttribute(
      "d",
      "M46 32 L" +
        (65 + 4 * Math.cos(crank)) +
        " 46 L" +
        (58 + 8 * Math.cos(crank)) +
        " " +
        (65 + 8 * Math.sin(crank)),
    );
    if (limit && (direction > 0 ? x >= limit : x <= 0)) turn();
    if (!paused) animation = requestAnimationFrame(draw);
  }
  function play() {
    cancelAnimationFrame(animation);
    pause.ariaLabel = pause.title = t(paused ? "resumeRide" : "pauseRide");
    pause.textContent = paused ? "▶" : "Ⅱ";
    previous = 0;
    draw(performance.now());
  }
  bike.ariaLabel = bike.title = t("turnBike");
  bike.onclick = turn;
  pause.onclick = () => {
    paused = !paused;
    play();
  };
  signal.addEventListener(
    "abort",
    () => {
      cancelAnimationFrame(animation);
      lane.remove();
    },
    { once: true },
  );
  play();
}
function about() {
  rideAcross(current.signal);
  view.append(
    card(
      title("project"),
      t("thanks"),
      hint("OpenBikeSensor " + device.firmware),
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
  if (key === "more") view.append(deviceActions());
}
function deviceActions() {
  return row(
    link("original", "/"),
    button("reboot", async () => {
      if (confirm(t("reboot") + "?")) {
        await api("reboot", {});
        notice(t("restartNeeded"));
      }
    }),
  );
}
function parentLink(page, arg, source) {
  const back = $(".parent-link");
  back.hidden = true;
  let key = sections.includes(page) ? "settings" : menus.more.includes(page) ? "more" : null;
  let dir = "/";
  if (page === "track" || (page === "sd" && arg && arg !== "%2F")) {
    const path = decodeURIComponent(arg || "/");
    key = page === "sd" || source === "sd" ? "sd" : "tracks";
    dir = path.slice(0, path.lastIndexOf("/")) || "/";
  }
  if (!key) return;
  back.href = "#" + key + (dir === "/" ? "" : "/" + encodeURIComponent(dir));
  back.ariaLabel = back.title = t(key) + (dir === "/" ? "" : " · " + dir);
  back.hidden = false;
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
  const [key, arg, source] = lastHash.slice(1).split("/");
  const page = key || "tracks";
  document.documentElement.lang = lang;
  $("#language").textContent = lang === "en" ? "DE" : "EN";
  nav.replaceChildren();
  for (const k of ["tracks", "update", "settings", "more", ...menus.more]) {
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
      const icon = el("span", { className: "nav-icon" }, svg);
      if (k === "update" || k === "tracks") {
        icon.append(
          el("span", {
            id: k === "update" ? "badge" : "track-count",
            className: "counter",
            hidden: true,
            role: "img",
          }),
        );
      }
      a.prepend(icon);
    }
    nav.append(a);
  }
  nav.append(el("div", { className: "desktop" }, deviceActions()));
  $("#version").textContent = device.firmware ? device.hardware + " · " + device.firmware : "";
  $("#name").textContent = device.name || "OpenBikeSensor";
  $("h1").textContent = t(page);
  document.title = t(page) + " · OpenBikeSensor";
  $("h1").focus();
  window.scrollTo(0, 0);
  view.replaceChildren();
  updateBadge();
  showTrackCount();
  notice(t("loading"));
  try {
    parentLink(page, arg, source);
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
