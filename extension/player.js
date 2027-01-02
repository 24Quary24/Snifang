// Puts a download button on every video player of a page, whether it plays yet or not.
(() => {
  const MAIN = "var(--a)";
  const OVER = "color-mix(in srgb, var(--a) 85%, white)";
  const DARK = "color-mix(in srgb, var(--a) 78%, black)";
  const DARK_OVER = "color-mix(in srgb, var(--a) 92%, black)";
  const PANEL = "#1b1b1e";
  const LINE = "1px solid #333339";
  const DOWN = "M9.8 3.4h4.4v6.4h4.2L12 16.2 5.6 9.8h4.2zM4.8 20.6h14.4";
  const CROSS = "M7 7l10 10M17 7L7 17";
  const DRAG_PX = 5;
  const site = location.hostname;
  const settings = { button: true, small: true, size: 32, round: 8, accent: "#7c3aed", spots: {} };
  const LARGE_PX = 40;
  const widgets = new Map(); // video -> widget
  const asked = new WeakMap(); // video -> the source that was last checked
  const posts = globalThis.snifangPosts;
  const feed = !!posts.siteOf(location.href); // a site with many posts on a page
  const inner = window !== top; // in a frame, which nothing can be dragged out of
  let lifted = null; // the video here whose button the page around this frame draws
  const postOf = (video) => (feed ? posts.find(video, location.href) : null) || "";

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
    if (path === DOWN) svg.setAttribute("fill", "currentColor"); // the one solid picture
    p.setAttribute("d", path);
    svg.style.cssText = "display:block;flex:none;pointer-events:none";
    svg.append(p);
    return svg;
  }

  function button(label, style, back, over, press, ...children) {
    const b = make("button", { all: "unset", boxSizing: "border-box", cursor: "pointer", display: "flex", alignItems: "center", gap: "10px", color: "var(--ink)", font: "600 15px system-ui, sans-serif", background: back, transition: "background .12s", ...style }, ...children);
    if (label) { b.setAttribute("aria-label", label); b.title = label; }
    b.addEventListener("mouseenter", () => { b.style.background = over; });
    b.addEventListener("mouseleave", () => { b.style.background = back; });
    b.addEventListener("focus", () => { b.style.outline = b.matches(":focus-visible") ? "2px solid #fff" : ""; b.style.outlineOffset = "-3px"; });
    b.addEventListener("blur", () => { b.style.outline = ""; });
    b.addEventListener("click", (e) => { e.stopPropagation(); if (e.isTrusted) press(); });
    return b;
  }

  function length(s) {
    if (!Number.isFinite(s) || s <= 0) return "";
    const n = Math.round(s);
    const two = (x) => String(x).padStart(2, "0");
    return n >= 3600 ? `${Math.floor(n / 3600)}:${two(Math.floor(n / 60) % 60)}:${two(n % 60)}` : `${Math.floor(n / 60)}:${two(n % 60)}`;
  }

  /** What YouTube's own player knows, so its list shows at once. */
  function ownFormats() {
    if (!/(^|\.)youtube(-nocookie)?\.com$/.test(site)) return null;
    try {
      const r = JSON.parse(window.wrappedJSObject.JSON.stringify(document.getElementById("movie_player").wrappedJSObject.getPlayerResponse()));
      if (!location.href.includes(r.videoDetails.videoId)) return null;
      const list = r.streamingData.adaptiveFormats.map((f) => ({ height: f.height, width: f.width, tbr: f.bitrate / 1000, filesize: Number(f.contentLength) || 0, vcodec: /^video/.test(f.mimeType) ? /codecs="([^"]*)/.exec(f.mimeType)?.[1] : "none" }));
      return list.length ? list : null;
    } catch {
      return null;
    }
  }

  /** The button for a player. With `info` the player is in a frame: `video` is that frame, and `info` tells of the video in it. */
  function widget(video, choices, info) {
    const born = Date.now();
    const about = () => (info ? { source: info.source, post: info.post, frame: info.frame } : { source: video.currentSrc || "", post: postOf(video) });
    const seconds = () => (info ? info.duration : video.duration) || 0;
    let open = false;
    let drag = null;
    let dragged = false;
    let busy = false;
    let request = 0;
    const text = make("span", { whiteSpace: "nowrap", pointerEvents: "none" }, "Download video");
    const box = { display: "flex", width: "max-content", borderRadius: "3px", overflow: "hidden", boxShadow: "0 3px 14px rgba(0,0,0,.5)", touchAction: "none" };
    const side = { width: "38px", height: "40px", justifyContent: "center" };
    const large = make("div", box,
      button("", { height: "40px", padding: "0 10px 0 14px", font: "600 14px system-ui, sans-serif" }, MAIN, OVER, () => grab([""]), icon(DOWN, 21), text),
      button("Choose quality", side, MAIN, OVER, () => toggle(), icon("M6 9l6 6 6-6", 18)),
      button("Make this button small", side, DARK, DARK_OVER, () => resize(true), icon("M6 12h12", 18)),
      button("Hide on this page", side, DARK, DARK_OVER, () => hide(), icon(CROSS, 18)));
    const shut = button("Hide until the page is loaded again", { display: "none", position: "absolute", top: "-7px", right: "-7px", width: "16px", height: "16px", borderRadius: "50%", justifyContent: "center", color: "#fff", boxShadow: "0 1px 4px rgba(0,0,0,.6)" }, "#3a3a43", "#66666f", () => hide(), icon(CROSS, 12));
    const small = make("div", { ...box, position: "relative", overflow: "visible", borderRadius: "var(--r)" }, button("Download this video. Drag to move.", { width: "var(--s)", height: "var(--s)", borderRadius: "var(--r)", justifyContent: "center" }, MAIN, OVER, () => toggle(), icon(DOWN, "60%")), shut);
    small.addEventListener("mouseenter", () => { if (!drag) shut.style.display = "flex"; });
    small.addEventListener("mouseleave", () => { shut.style.display = "none"; });
    // While the button is held this lies over the page, or frames would swallow the mouse.
    const shield = make("div", { display: "none", position: "fixed", inset: "0", zIndex: "-1" });
    const menu = make("div", { display: "none", flexDirection: "column", boxSizing: "border-box", width: "330px", overflowY: "auto", padding: "6px", borderRadius: "3px", background: PANEL, boxShadow: "0 6px 24px rgba(0,0,0,.6)", color: "#fff", font: "500 13.5px system-ui, sans-serif", scrollbarWidth: "thin", scrollbarColor: "#55555f transparent" });
    const stack = make("div", { display: "flex", flexDirection: "column", gap: "8px" }, large, small, menu);
    const host = make("div", { all: "initial", position: "fixed", zIndex: "2147483647", display: "none" });
    host.attachShadow({ mode: "closed" }).append(shield, stack); // pages cannot reach in and press it

    const row = (label, detail, press) => button("", { height: "36px", flex: "none", padding: "0 10px", borderRadius: "2px", color: "#fff", font: "inherit", justifyContent: "space-between" }, PANEL, "#3a3a43", press, make("span", { whiteSpace: "nowrap" }, label), make("span", { color: "#a0a0a8", fontSize: "12px", whiteSpace: "nowrap" }, detail));
    const note = (words) => make("div", { height: "36px", flex: "none", display: "flex", alignItems: "center", padding: "0 10px", color: "#a0a0a8" }, words);

    async function fillMenu() {
      const mine = ++request;
      const name = make("div", { flex: "1", minWidth: "0", overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap", fontWeight: "600" }, document.title || site);
      const tool = (label, path, press) => button(label, { width: "30px", height: "30px", flex: "none", justifyContent: "center", borderRadius: "2px", color: "#c8c8d0" }, PANEL, "#3a3a43", press, icon(path, 16));
      const time = make("span", { color: "#a0a0a8", fontSize: "12px" }, length(seconds()));
      const moved = settings.spots[site] ? [tool("Back to the corner", "M9 7H4V2M4 7a9 9 0 1 1-1 6", () => move(null))] : [];
      const head = make("div", { display: "flex", alignItems: "center", gap: "6px", height: "44px", flex: "none", padding: "0 4px 0 10px", borderBottom: LINE, marginBottom: "6px", boxSizing: "border-box" }, name, time, ...moved,
        tool(settings.small ? "Make this button large" : "Make this button small", settings.small ? "M14 5h5v5M10 19H5v-5M19 5l-6 6M5 19l6-6" : "M6 12h12", () => resize(!settings.small)), tool("Hide on this page", CROSS, hide));
      if (!choices) {
        const kind = (/\.(\w{2,4})$/.exec(new URL(about().source, location.href).pathname)?.[1] || "video").toUpperCase();
        menu.replaceChildren(head, row("Download", [kind, (info || video).videoHeight ? (info || video).videoHeight + "p" : ""].filter(Boolean).join(" · "), () => grab([""])));
        return;
      }
      const wait = note("Looking for qualities…");
      menu.replaceChildren(head, row("Best quality", "video and sound", () => grab([""])), row("Audio only", "", () => grab(["audio"])), wait);
      const list = await browser.runtime.sendMessage({ cmd: "formats", ...about(), own: info ? info.own : ownFormats(), duration: seconds() }).catch(() => []);
      if (mine !== request) return;
      // New lines only ever come below the ones already there, so nothing moves under the mouse.
      wait.replaceWith(...list.map((f) => row(f.label, f.detail, () => grab([f.value]))));
      if (list.length > 1) menu.append(make("div", { borderTop: LINE, margin: "6px 0", flex: "none" }), row("Download all", list.length + " files", () => grab(list.map((f) => f.value))));
      place();
    }

    function toggle(want = !open) {
      open = want;
      if (open) fillMenu(); else request++;
      menu.style.display = open ? "flex" : "none";
      place();
    }

    function resize(tiny) {
      toggle(false);
      settings.small = tiny;
      browser.storage.local.set({ small: tiny });
      place();
    }

    function hide() {
      toggle(false);
      hidden = location.href;
      placeAll();
    }

    /** Remembers the place for this site, measured from the player's top right corner. */
    async function move(spot) {
      toggle(false);
      const { spots = {} } = await browser.storage.local.get("spots"); // other tabs may have added sites
      if (spot) spots[site] = spot; else delete spots[site];
      settings.spots = spots;
      browser.storage.local.set({ spots });
      placeAll();
    }

    /** Slides beside the one on show, and posts behind an open one, are on the page but not to be seen. */
    let frames = [];
    let behind = false;
    let looked = 0;
    function tuckedAway() {
      if (!feed || drag) return false;
      const r = video.getBoundingClientRect();
      if (Date.now() - looked > 300) {
        looked = Date.now();
        frames = [];
        for (let e = video.parentElement; e && e !== document.body; e = e.parentElement) {
          const s = getComputedStyle(e);
          if (s.overflowX !== "visible" || s.overflowY !== "visible") frames.push(e);
          if (s.position === "fixed") break;
        }
        const dialog = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2)?.closest("[role=dialog]");
        behind = !!dialog && !dialog.contains(video);
      }
      let { left, right, top, bottom } = r;
      for (const e of frames) {
        const f = e.getBoundingClientRect();
        left = Math.max(left, f.left); right = Math.min(right, f.right);
        top = Math.max(top, f.top); bottom = Math.min(bottom, f.bottom);
      }
      // Of videos so tall that one fills the window, like reels, only the one on show counts.
      if (r.height > innerHeight * 0.6 && Math.min(bottom, innerHeight) - Math.max(top, 0) < Math.min(r.height, innerHeight) * 0.5) return true;
      return behind || Math.max(0, right - left) * Math.max(0, bottom - top) < r.width * r.height * 0.3;
    }

    function place() {
      if (!host.isConnected) document.documentElement.append(host);
      const r = video.getBoundingClientRect();
      const full = document.fullscreenElement || (innerHeight >= screen.height && r.height >= innerHeight - 2);
      // In a frame the page around gets a moment to take over, so the button does not jump.
      const mine = lifted !== video && (!inner || Date.now() - born > 700) && (!info || video.checkVisibility({ visibilityProperty: true, opacityProperty: true }));
      const shown = mine && settings.button && !full && hidden !== location.href && onlyOne(video) && !tuckedAway() && fits(r) && r.bottom > 60 && r.top < innerHeight - 40 && r.right > 60 && r.left < innerWidth - 40;
      host.style.display = shown ? "block" : "none";
      if (!shown) return;
      const tiny = settings.small && !busy;
      large.style.display = tiny ? "none" : "flex";
      small.style.display = tiny ? "flex" : "none";
      const bar = tiny ? small : large;
      const high = tiny ? iconSize() : LARGE_PX;
      const wide = document.documentElement.clientWidth;
      const spot = drag?.spot || settings.spots[site] || { x: 12, y: 12 };
      const edge = tiny ? 8 : 4; // the cross on the small one sticks out
      const right = Math.min(Math.max(wide - r.right + spot.x, edge), wide - bar.offsetWidth - edge);
      const top = Math.min(Math.max(r.top + spot.y, edge), innerHeight - high - edge);
      // The menu opens to wherever there is room.
      const up = top > innerHeight - 300 && top > innerHeight / 2;
      const toRight = wide - right < 340;
      stack.style.flexDirection = up ? "column-reverse" : "column";
      stack.style.alignItems = toRight ? "flex-start" : "flex-end";
      menu.style.maxHeight = Math.max(110, (up ? top : innerHeight - top - high) - 16) + "px";
      host.style.top = up ? "auto" : top + "px";
      host.style.bottom = up ? innerHeight - top - high + "px" : "auto";
      host.style.right = toRight ? "auto" : right + "px";
      host.style.left = toRight ? wide - right - bar.offsetWidth + "px" : "auto";
    }

    function say(words) {
      text.textContent = words;
      busy = words !== "Download video";
      place();
    }

    async function grab(qualities) {
      const which = about(); // before the page moves on
      toggle(false);
      say("Sending…");
      let error = "";
      for (const quality of qualities) {
        const r = await browser.runtime.sendMessage({ cmd: "grab", ...which, quality }).catch((x) => ({ ok: false, error: x.message }));
        if (!r.ok) { error = r.error; break; }
      }
      say(error ? "Failed: " + error : "Sent to Snifang");
      setTimeout(() => say("Download video"), error ? 5000 : 2000);
    }

    for (const bar of [large, small]) {
      bar.addEventListener("pointerdown", (e) => {
        dragged = false;
        if (e.button !== 0 || !e.isTrusted) return;
        const r = video.getBoundingClientRect();
        const b = bar.getBoundingClientRect();
        drag = { x: e.clientX, y: e.clientY, from: { x: r.right - b.right, y: b.top - r.top }, spot: null };
        shield.style.display = "block";
        for (const [type, act] of moves) addEventListener(type, act, true);
      });
      const pull = (e) => {
        if (!drag) return;
        const dx = e.clientX - drag.x;
        const dy = e.clientY - drag.y;
        if (!drag.spot && Math.hypot(dx, dy) < DRAG_PX) return;
        if (!drag.spot) { bar.setPointerCapture(e.pointerId); shut.style.display = "none"; if (open) toggle(false); }
        e.stopImmediatePropagation(); // the page must not swipe along
        drag.spot = { x: Math.round(drag.from.x - dx), y: Math.round(drag.from.y + dy) };
        place();
      };
      const drop = () => {
        const spot = drag?.spot;
        drag = null;
        shield.style.display = "none";
        for (const [type, act] of moves) removeEventListener(type, act, true);
        if (spot) { dragged = true; settings.spots[site] = spot; move(spot); }
      };
      // Listening on the whole window, because a quick pull leaves the small button at once.
      const moves = [["pointermove", pull], ["pointerup", drop], ["pointercancel", drop]];
      // Letting go after a drag must not count as a click.
      bar.addEventListener("click", (e) => { if (dragged) { dragged = false; e.stopPropagation(); e.preventDefault(); } }, true);
    }

    // Sites close or swipe a post when something outside it is pressed, and take the keyboard back.
    for (const type of ["pointerdown", "mousedown", "pointerup", "mouseup", "touchstart", "touchend"]) host.addEventListener(type, (e) => { e.stopPropagation(); if (type === "mousedown") e.preventDefault(); });

    return {
      host, place, info,
      close: () => { if (open) toggle(false); },
      get choices() { return choices; },
      set choices(v) { choices = v; },
      dress() {
        const n = parseInt(settings.accent.slice(1), 16);
        const light = ((n >> 16) * 299 + ((n >> 8) & 255) * 587 + (n & 255) * 114) / 1000 > 150;
        host.style.setProperty("--s", iconSize() + "px");
        host.style.setProperty("--r", iconSize() * Math.min(Math.max(Number(settings.round) || 0, 0), 50) / 100 + "px");
        host.style.setProperty("--a", settings.accent);
        host.style.setProperty("--ink", light ? "#111113" : "#ffffff");
      },
    };
  }

  const iconSize = () => Math.min(Math.max(Number(settings.size) || 32, 20), 64);
  let hidden = ""; // the address of the page where the user hid the button
  let known = false; // on video sites the page is one video, so only its biggest player counts
  const area = (v) => { const r = v.getBoundingClientRect(); return r.width * r.height; };
  const fits = (r) => r.width >= 200 && r.height >= 110;
  const onlyOne = (v) => !known || ![...widgets.keys()].some((o) => o !== v && o.isConnected && area(o) > area(v));

  function placeAll() { for (const w of widgets.values()) w.place(); }

  // Sites move and resize players at any time. Follow closely while something happens, loosely otherwise.
  let busyUntil = 0;
  let following = false;
  function follow() {
    placeAll();
    following = Date.now() < busyUntil;
    if (following) requestAnimationFrame(follow);
  }
  function stir() {
    if (!widgets.size) return;
    busyUntil = Date.now() + 1000;
    if (!following) { following = true; requestAnimationFrame(follow); }
  }

  async function check(m, started) {
    const source = m.currentSrc || "";
    const has = source || m.readyState > 0 || m.querySelector("source[src]");
    const key = location.href + " " + source;
    if (started) asked.delete(m);
    // Very short clips are decoration. A player that has not loaded yet has no length.
    if (!has || m.duration < 3 || asked.get(m) === key || (m instanceof HTMLVideoElement && !fits(m.getBoundingClientRect()))) return;
    if (!(m instanceof HTMLVideoElement) && m.paused) return;
    asked.set(m, key);
    const answer = await browser.runtime.sendMessage({ cmd: "playing", source, post: postOf(m), playing: !m.paused }).catch(() => undefined);
    if (answer === undefined) { asked.delete(m); return; } // nobody heard it, so ask again
    if (!(m instanceof HTMLVideoElement)) return;
    const w = widgets.get(m);
    if (!answer) {
      if (w) { w.host.remove(); widgets.delete(m); }
      return;
    }
    known = answer.known;
    if (w) w.choices = answer.choices;
    else {
      const made = widget(m, answer.choices);
      made.dress();
      widgets.set(m, made);
    }
    stir();
    lift();
  }

  // A player in a frame: the frame says every second that it is there, each page around it passes that
  // on, and the outermost one draws the button. What the video is goes through the extension, because
  // pages can read and send such messages too. They only tell which frame it is.
  const token = inner ? [...crypto.getRandomValues(new Uint8Array(16))].map((n) => n.toString(16).padStart(2, "0")).join("") : "";
  const embeds = new Map(); // token -> { frame, seen, info }
  const fills = (r) => fits(r) && r.width * r.height >= innerWidth * innerHeight * 0.5;
  const QUIET_MS = 5000;
  let told = "";
  let tries = 0;

  async function lift() {
    if (!inner) return;
    const v = [...widgets.keys()].filter((o) => o.isConnected).sort((a, b) => area(b) - area(a))[0];
    if (!v || !fills(v.getBoundingClientRect())) { lifted = null; told = ""; return; }
    parent.postMessage({ snifang: token }, "*");
    const info = { source: v.currentSrc || "", post: postOf(v), duration: Number.isFinite(v.duration) ? v.duration : 0, videoHeight: v.videoHeight, choices: widgets.get(v).choices };
    const now = JSON.stringify(info);
    if (now !== told) { told = now; tries = 0; } else if (lifted === v || tries > 4) return;
    tries++;
    const taken = await browser.runtime.sendMessage({ cmd: "lift", token, ...info, own: ownFormats() }).catch(() => false);
    lifted = taken ? v : null;
    placeAll();
  }

  function embed(key) {
    if (!embeds.has(key)) embeds.set(key, { frame: null, seen: 0, info: null });
    if (embeds.size > 50) embeds.delete(embeds.keys().next().value);
    return embeds.get(key);
  }

  function showEmbed({ frame, seen, info }) {
    if (!info || !frame?.isConnected || Date.now() - seen > QUIET_MS) return false;
    const old = widgets.get(frame);
    if (old?.info === info) old.choices = info.choices;
    else {
      old?.host.remove();
      const made = widget(frame, info.choices, info);
      made.dress();
      widgets.set(frame, made);
      stir();
    }
    return true;
  }

  addEventListener("message", (e) => {
    const key = e.data?.snifang;
    if (typeof key !== "string" || key.length !== 32 || !e.source) return;
    const from = (f) => f?.isConnected && f.contentWindow === e.source;
    const known = embeds.get(key)?.frame;
    const frame = from(known) ? known : all("iframe", document, false).find(from) || all("iframe", document, true).find(from);
    if (!frame) return;
    if (inner) {
      if (fills(frame.getBoundingClientRect())) parent.postMessage({ snifang: key }, "*");
      return;
    }
    const k = embed(key);
    k.frame = frame;
    k.seen = Date.now();
    showEmbed(k);
  });

  // X lays a link over each picture, so the browser only sees the link when it is clicked.
  let under = "";
  document.addEventListener("contextmenu", (e) => {
    const there = (i) => { const r = i.getBoundingClientRect(); return r.width >= 100 && e.clientX >= r.left && e.clientX < r.right && e.clientY >= r.top && e.clientY < r.bottom; };
    under = (posts.siteOf(location.href) === "x.com" && [...document.images].findLast(there)?.currentSrc) || "";
  }, true);

  browser.runtime.onMessage.addListener((m, sender, reply) => {
    if (m?.under) { reply(under); return; }
    if (inner || !m?.lift) return;
    const k = embed(m.lift.token);
    k.info = Object.assign(k.info || {}, m.lift);
    let left = 5; // the word from the frame itself may come a little later
    const tell = () => { if (showEmbed(k)) reply(true); else if (left--) setTimeout(tell, 100); else reply(false); };
    tell();
    return true;
  });

  function forget() {
    for (const k of embeds.values()) {
      if (k.info && Date.now() - k.seen > QUIET_MS && widgets.get(k.frame)?.info === k.info) { widgets.get(k.frame).host.remove(); widgets.delete(k.frame); }
    }
    for (const [key, k] of embeds) if (k.frame && !k.frame.isConnected) embeds.delete(key);
  }
  // Nobody says anything in a tab that is not on show.
  document.addEventListener("visibilitychange", () => { for (const k of embeds.values()) if (k.seen) k.seen = Date.now(); });

  /** All elements of a kind, including ones inside a page's own building blocks. */
  function all(kind, root, deep) {
    const found = [...root.querySelectorAll(kind)];
    if (deep) {
      for (const e of root.querySelectorAll("*")) {
        const inner = e.localName.includes("-") && e.openOrClosedShadowRoot;
        if (inner) found.push(...all(kind, inner, true));
      }
    }
    return found;
  }

  let turn = 0;
  function scan() {
    if (document.hidden || !settings.button) return;
    for (const m of all("video, audio", document, turn++ % 3 === 0)) check(m);
    for (const [v, w] of widgets) if (!v.isConnected) { w.host.remove(); widgets.delete(v); }
    forget();
    lift();
    if (!following) placeAll();
  }

  document.addEventListener("playing", (e) => { if (e.target instanceof HTMLMediaElement) check(e.target, true); stir(); }, true);
  document.addEventListener("fullscreenchange", () => { for (const w of widgets.values()) w.close(); placeAll(); stir(); });
  for (const type of ["mousemove", "wheel"]) document.addEventListener(type, stir, { capture: true, passive: true });
  addEventListener("scroll", stir, { capture: true, passive: true });
  addEventListener("resize", stir, { passive: true });
  document.addEventListener("pointerdown", (e) => { for (const w of widgets.values()) if (e.target !== w.host) w.close(); }, { capture: true, passive: true });
  document.addEventListener("keydown", (e) => { if (e.key === "Escape") for (const w of widgets.values()) w.close(); }, true);
  browser.storage.onChanged.addListener((c) => {
    for (const k in c) if (k in settings && c[k].newValue !== undefined) settings[k] = c[k].newValue;
    for (const w of widgets.values()) w.dress();
    placeAll();
  });
  browser.storage.local.get(settings).then((s) => {
    Object.assign(settings, s);
    scan();
    setInterval(scan, 1000);
  });
})();
