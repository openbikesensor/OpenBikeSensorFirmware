// SPDX-License-Identifier: LGPL-3.0-or-later
const $ = (selector) => document.querySelector(selector);
const view = $("#view");
const prefs = {
  get(key) {
    try {
      return localStorage.getItem("obs." + key);
    } catch {
      return null;
    }
  },
  set(key, value) {
    try {
      localStorage.setItem("obs." + key, value);
    } catch {
      /* private mode */
    }
  },
};
let lang =
  prefs.get("language") === "de" || (!prefs.get("language") && navigator.language.startsWith("de"))
    ? "de"
    : "en";
const t = (key) => locales[lang][key] ?? locales.en[key] ?? key;
function el(tag, props = {}, ...items) {
  const node = document.createElement(tag);
  Object.assign(node, props);
  node.append(...items.filter((i) => i != null));
  return node;
}
const stack = (...items) => el("div", { className: "stack" }, ...items);
const columns = (...items) => el("div", { className: "columns" }, ...items);
const row = (...items) => el("div", { className: "row" }, ...items);
const card = (...items) => el("section", {}, ...items);
const title = (key) => el("h2", {}, t(key));
const hint = (key) => el("small", {}, t(key));
const link = (key, href, className = "button") => el("a", { href, className }, t(key));
function external(key, url) {
  if (!/^https:\/\//i.test(url)) return null;
  return Object.assign(link(key, url), { target: "_blank", rel: "noopener noreferrer" });
}
let noticeSource;
function notice(text = "", error = false, source = null) {
  noticeSource = source;
  const n = $("#notice");
  n.textContent = text;
  n.className = error ? "error" : "";
  if (error) n.scrollIntoView({ block: "nearest" });
}
function report(e, source = null) {
  if (e.name !== "AbortError") notice(t(e.message) || t("network"), true, source);
}
function button(key, handler, className = "") {
  return el(
    "button",
    {
      type: "button",
      className,
      async onclick() {
        this.disabled = true;
        try {
          await handler(this);
        } catch (e) {
          report(e);
        } finally {
          this.disabled = false;
        }
      },
    },
    t(key),
  );
}
function field(key, value = "", type = "text", props = {}) {
  const input = el("input", { name: key, type, ...props });
  if (type === "checkbox") input.checked = !!value;
  else {
    input.value = value ?? "";
    // Let :placeholder-shown track empty fields, including programmatic changes.
    if (type !== "file" && !input.placeholder) input.placeholder = " ";
  }
  return el(
    "label",
    {},
    type === "checkbox" ? input : el("span", {}, t(key)),
    type === "checkbox" ? t(key) : input,
  );
}
const check = (key, value) => field(key, value, "checkbox");
function details(key, ...items) {
  return el("details", {}, el("summary", {}, t(key)), stack(...items));
}
function facts(obj) {
  const dl = el("dl");
  const number = new Intl.NumberFormat(lang, { maximumFractionDigits: 6 });
  for (const [k, v] of Object.entries(obj))
    dl.append(
      el("dt", {}, t(k)),
      el(
        "dd",
        {},
        typeof v === "boolean"
          ? t(v ? "yes" : "no")
          : typeof v === "number"
            ? number.format(v)
            : String(v ?? "—"),
      ),
    );
  return dl;
}
// Both preview endpoints send columns of eight vertical pixels, low bit on top.
function drawDisplayFrame(canvas, bytes, inverted) {
  if (bytes.length !== 1024) throw new Error("incomplete");
  const context = canvas.getContext("2d");
  const image = context.createImageData(128, 64);
  const color = device.variant === "OBS Pro v2.1" ? [255, 255, 255] : [64, 190, 255];
  for (let y = 0; y < 64; y++) {
    for (let x = 0; x < 128; x++) {
      const on = bytes[(y >> 3) * 128 + x] & (1 << (y & 7));
      const offset = (y * 128 + x) * 4;
      if (Boolean(on) !== inverted) image.data.set(color, offset);
      image.data[offset + 3] = 255;
    }
  }
  context.putImageData(image, 0, 0);
}
function displayFrame(label, signal) {
  const canvas = el("canvas", {
    width: 128,
    height: 64,
    className: "display-frame",
    role: "img",
    ariaLabel: t(label),
  });
  const node = stack(hint("loading"));
  let revision = 0;
  async function load(path, bits = 0) {
    if (signal.aborted) return;
    const id = ++revision;
    try {
      const blob = await request("/api/v1/" + path, null, "blob", signal);
      const bytes = new Uint8Array(await blob.arrayBuffer());
      if (signal.aborted || id !== revision) return;
      drawDisplayFrame(canvas, bytes, Boolean(bits & 64));
      canvas.style.transform = bits & 128 ? "rotate(180deg)" : "";
      if (!canvas.isConnected) node.replaceChildren(canvas);
    } catch (e) {
      if (!signal.aborted && id === revision) node.replaceChildren(hint(e.message));
    }
  }
  return { node, load, invalidate: () => revision++ };
}
function download(blob, name) {
  const url = URL.createObjectURL(blob);
  const a = el("a", { href: url, download: name });
  a.click();
  setTimeout(() => URL.revokeObjectURL(url), 60000);
}
