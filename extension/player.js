// Notices players, including ones whose video cannot be caught on the network, and puts a button on them.
(() => {
  const SHOWN_MS = 3000;
  const MAIN = "var(--a)";
  const OVER = "color-mix(in srgb, var(--a) 90%, white)";
  const DARK = "color-mix(in srgb, var(--a) 78%, black)";
  const DARK_OVER = "color-mix(in srgb, var(--a) 88%, black)";
  const PANEL = "#1b1b1e";
  const LEVELS = { highres: 4320, hd2880: 2880, hd2160: 2160, hd1440: 1440, hd1080: 1080, hd720: 720, large: 480, medium: 360, small: 240 };
  const USUAL = [2160, 1440, 1080, 720, 480];
  let video = null;
  let choices = false; // whether this video comes in several qualities
  let hideAt = 0;
  let following = false;
  let closed = false;
  let open = false;
  let settings = { button: true, small: false, accent: "#7c3aed" };

  function make(tag, style, ...children) {
    const e = document.createElement(tag);
    Object.assign(e.style, style);
    e.append(...children);
    return e;
  }

  function icon(path, size) {
    const ns = "http://www.w3.org/2000/svg";
    const svg = document.createElementNS(ns, "svg");
    const p = document.createElementNS(ns, "path");
    for (const [k, v] of Object.entries({ viewBox: "0 0 24 24", width: size, height: size, fill: "none", stroke: "currentColor", "stroke-width": 2.2, "stroke-linecap": "round", "stroke-linejoin": "round" })) svg.setAttribute(k, v);
    p.setAttribute("d", path);
    svg.style.display = "block";
    svg.append(p);
    return svg;
  }

  function button(label, style, back, over, press, ...children) {
    const b = make("button", { all: "unset", boxSizing: "border-box", cursor: "pointer", display: "flex", alignItems: "center", gap: "10px", color: "var(--ink)", font: "600 15px system-ui, sans-serif", background: back, ...style }, ...children);
    if (label) { b.setAttribute("aria-label", label); b.title = label; }
    b.addEventListener("mouseenter", () => { b.style.background = over; });
    b.addEventListener("mouseleave", () => { b.style.background = back; });
    b.addEventListener("focus", () => { b.style.outline = b.matches(":focus-visible") ? "2px solid #fff" : ""; b.style.outlineOffset = "-3px"; });
    b.addEventListener("blur", () => { b.style.outline = ""; });
    b.addEventListener("click", (e) => { e.stopPropagation(); if (e.isTrusted) press(); });
    return b;
  }

  const DOWN = "M12 4v11M7 10.5l5 5 5-5M5 20h14";
  /** The app's color, and text that can be read on it. */
  function dress() {
    const n = parseInt(settings.accent.slice(1), 16);
    const light = ((n >> 16) * 299 + ((n >> 8) & 255) * 587 + (n & 255) * 114) / 1000 > 150;
    host.style.setProperty("--a", settings.accent);
    host.style.setProperty("--ink", light ? "#111113" : "#ffffff");
  }

  const text = make("span", { whiteSpace: "nowrap" }, "Download video");
  const box = { display: "flex", borderRadius: "3px", overflow: "hidden", boxShadow: "0 4px 18px rgba(0,0,0,.5)" };
  const side = { width: "42px", height: "48px", justifyContent: "center" };
  const more = button("Choose quality", side, MAIN, OVER, () => toggle(), icon("M6 9l6 6 6-6", 18));
  const large = make("div", box,
    button("", { height: "48px", padding: "0 10px 0 16px" }, MAIN, OVER, () => grab(""), icon(DOWN, 22), text),
    more,
    button("Make this button small", side, DARK, DARK_OVER, () => resize(true), icon("M6 12h12", 18)),
    button("Hide on this page", side, DARK, DARK_OVER, () => { closed = true; host.remove(); }, icon("M7 7l10 10M17 7L7 17", 18)));
  const small = make("div", box, button("Download with Snifang", { width: "48px", height: "48px", justifyContent: "center" }, MAIN, OVER, () => toggle(), icon(DOWN, 24)));
  const menu = make("div", { display: "none", flexDirection: "column", minWidth: "210px", maxHeight: "330px", overflowY: "auto", padding: "6px", borderRadius: "3px", background: PANEL, boxShadow: "0 6px 24px rgba(0,0,0,.6)" });
  const host = make("div", { all: "initial", position: "fixed", zIndex: "2147483647", display: "none" });
  const root = host.attachShadow({ mode: "closed" }); // pages cannot reach in and press it
  root.append(make("div", { display: "flex", flexDirection: "column", alignItems: "flex-end", gap: "8px" }, large, small, menu));

  /** The qualities this video has, if the site tells, or the usual ones. */
  function heights() {
    if (!/(^|\.)youtube(-nocookie)?\.com$/.test(location.hostname)) return USUAL;
    try {
      const names = document.getElementById("movie_player").wrappedJSObject.getAvailableQualityLevels();
      const found = Array.from(names, (n) => LEVELS[String(n)]).filter(Boolean);
      return found.length ? found : USUAL;
    } catch {
      return USUAL;
    }
  }

  function fillMenu() {
    const entry = (label, press, dim) => button("", { padding: "10px 12px", borderRadius: "2px", font: "500 14px system-ui, sans-serif", color: dim ? "#a0a0a8" : "#fff" }, PANEL, "#333339", press, label);
    const list = [entry(choices ? "Best quality" : "Download", () => grab(""))];
    if (choices) {
      for (const h of heights()) list.push(entry(h + "p" + (h === 2160 ? "  4K" : h === 1080 ? "  Full HD" : ""), () => grab(String(h))));
      list.push(entry("Audio only", () => grab("audio")));
    }
    if (settings.small) {
      list.push(make("div", { height: "1px", background: "#333339", margin: "6px 4px" }));
      list.push(entry("Make this button large", () => resize(false), true), entry("Hide on this page", () => { closed = true; host.remove(); }, true));
    }
    menu.replaceChildren(...list);
  }

  function toggle(want = !open) {
    open = want;
    if (open) fillMenu();
    menu.style.display = open ? "flex" : "none";
    show();
  }

  function resize(tiny) {
    settings.small = tiny;
    browser.storage.local.set({ small: tiny });
    toggle(false);
  }

  function place() {
    const r = video.getBoundingClientRect();
    if (!video.isConnected || r.width < 200 || r.height < 110 || r.bottom < 60 || r.top > innerHeight - 40) {
      host.style.display = "none";
      return;
    }
    const tiny = settings.small && !text.dataset.busy;
    large.style.display = tiny ? "none" : "flex";
    small.style.display = tiny ? "flex" : "none";
    more.style.display = choices ? "flex" : "none";
    host.style.display = "block";
    host.style.top = Math.max(r.top, 0) + 14 + "px";
    menu.style.maxHeight = Math.max(110, innerHeight - Math.max(r.top, 0) - 90) + "px";
    host.style.right = Math.max(document.documentElement.clientWidth - r.right, 0) + 14 + "px";
  }

  /** Sites move and resize their player at any time, so stay on it while visible. */
  function follow() {
    following = (open || Date.now() < hideAt) && host.isConnected;
    if (!following) { host.style.display = "none"; return; }
    place();
    requestAnimationFrame(follow);
  }

  function show() {
    if (closed || !settings.button || !video) return;
    if (!host.isConnected) document.documentElement.append(host);
    hideAt = Date.now() + SHOWN_MS;
    if (!following) follow();
  }

  function say(words) {
    text.textContent = words;
    text.dataset.busy = words === "Download video" ? "" : "1";
    show();
  }

  async function grab(quality) {
    toggle(false);
    say("Sending…");
    const r = await browser.runtime.sendMessage({ cmd: "grab", source: video.currentSrc || "", quality }).catch((x) => ({ ok: false, error: x.message }));
    say(r.ok ? "Sent to Snifang" : "Failed: " + r.error);
    setTimeout(() => say("Download video"), r.ok ? 2000 : 5000);
  }

  function playing(e) {
    const m = e.target;
    if (!(m instanceof HTMLMediaElement) || m.duration < 3) return;
    browser.runtime.sendMessage({ cmd: "playing", source: m.currentSrc || "" }).then((known) => {
      if (!known || !(m instanceof HTMLVideoElement)) return;
      video = m;
      choices = known.choices;
      show();
    }).catch(() => {});
  }

  // Media events do not bubble, but they can be seen on the way down.
  document.addEventListener("playing", playing, true);
  document.addEventListener("mousemove", (e) => {
    if (!video || closed) return;
    const r = video.getBoundingClientRect();
    if (e.clientX >= r.left && e.clientX <= r.right && e.clientY >= r.top && e.clientY <= r.bottom) show();
  }, { capture: true, passive: true });
  document.addEventListener("pointerdown", (e) => { if (open && e.target !== host) toggle(false); }, { capture: true, passive: true });
  document.addEventListener("keydown", (e) => { if (open && e.key === "Escape") toggle(false); }, true);
  browser.storage.local.get(settings).then((s) => { settings = s; dress(); });
  browser.storage.onChanged.addListener((c) => { for (const k in c) if (k in settings) settings[k] = c[k].newValue; dress(); });
  // Players that were already running when this script arrived.
  for (const m of document.querySelectorAll("video, audio")) if (!m.paused) playing({ target: m });
})();
