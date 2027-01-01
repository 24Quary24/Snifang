import { ink } from "./look.js";
import { choicesOf, DEFAULT_ENDINGS, classify, decide, headerMap, isDownload, isYouTube, itemKey, pageKind, shouldPeek, sizeOf, sniff } from "./classify.js";

const HOST = "app.snifang.bridge";
const WEB = { urls: ["http://*/*", "https://*/*"] };
const MAX_ITEMS = 80;
const PEEK = 4096;
// What the app needs to be recognised as you. Kept in memory only.
const KEEP = ["cookie", "referer", "origin", "user-agent", "authorization", "accept-language"];

const requests = new Map(); // requestId -> { headers, range }
const tabs = new Map(); // tabId -> Map(key -> item)
const recent = new Map(); // address -> time, so one click is not taken twice
const declined = new Map(); // address -> time, so the browser is then left alone
const HELLO_MS = 120000;
const { version } = browser.runtime.getManifest();
let checkedFor = "";
const settings = { takeover: true, endings: DEFAULT_ENDINGS, skip: [] };

browser.storage.local.get(settings).then((s) => Object.assign(settings, s));
browser.storage.onChanged.addListener((c) => { for (const k in c) if (k in settings) settings[k] = c[k].newValue ?? settings[k]; });

/** The app answers with its color, so the button on videos matches it. */
function heard(reply) {
  const connected = !!reply;
  const now = { connected };
  if (reply && /^#[0-9a-f]{6}$/.test(reply.accent)) {
    now.accent = reply.accent;
    browser.browserAction.setBadgeBackgroundColor({ color: now.accent });
    browser.browserAction.setBadgeTextColor({ color: ink(now.accent) });
  }
  // The app knows a newer version than this one, so look for the matching extension right away.
  if (reply && reply.version && reply.version !== version && reply.version !== checkedFor) {
    checkedFor = reply.version;
    browser.runtime.requestUpdateCheck?.().catch(() => {});
  }
  browser.storage.local.set(now);
  return connected;
}

/** Tells the app that the browser is here. Keeps trying, so nothing ever has to be connected by hand. */
const hello = () => browser.runtime.sendNativeMessage(HOST, { hello: true, version }).then(heard, () => heard(null));
async function greet() {
  setTimeout(greet, (await hello()) ? HELLO_MS : 10000);
}
browser.browserAction.setBadgeBackgroundColor({ color: "#7c3aed" });
greet();
browser.runtime.onUpdateAvailable.addListener(() => browser.runtime.reload());
browser.runtime.onInstalled.addListener((d) => { if (d.reason === "install") browser.tabs.create({ url: "welcome.html" }); });

function add(tabId, item) {
  if (tabId < 0) return;
  if (!tabs.has(tabId)) tabs.set(tabId, new Map());
  const items = tabs.get(tabId);
  const key = itemKey(item.url);
  const old = items.get(key);
  if (old && old.kind === "stream" && item.kind !== "stream") return;
  items.delete(key);
  items.set(key, { ...item, size: item.size || (old ? old.size : 0) });
  if (items.size > MAX_ITEMS) items.delete(items.keys().next().value);
  badge(tabId);
}

function badge(tabId) {
  const n = tabs.has(tabId) ? tabs.get(tabId).size : 0;
  browser.browserAction.setBadgeText({ tabId, text: n ? String(n) : "" }).catch(() => {});
}

async function send(item) {
  const reply = await browser.runtime.sendNativeMessage(HOST, {
    version, url: item.url, headers: item.headers || [], media: !!item.media || item.kind === "stream", name: item.name || "", ...(item.quality ? { quality: item.quality } : {}),
  });
  heard(reply);
  if (!reply || !reply.ok) throw new Error((reply && reply.error) || "the app did not accept the download");
}

function skipped(...urls) {
  return urls.some((u) => {
    try {
      const host = new URL(u).hostname;
      return settings.skip.some((s) => host === s || host.endsWith("." + s));
    } catch {
      return false;
    }
  });
}

browser.webRequest.onSendHeaders.addListener((d) => {
  const headers = [];
  let range = "";
  for (const h of d.requestHeaders || []) {
    const name = h.name.toLowerCase();
    if (name === "range") range = h.value || "";
    if (KEEP.includes(name) && h.value) headers.push(h.name + ": " + h.value);
  }
  requests.set(d.requestId, { headers, range });
}, WEB, ["requestHeaders"]);

/** Reads the first bytes as they pass, without changing them. */
function peek(d, done) {
  let filter;
  try {
    filter = browser.webRequest.filterResponseData(d.requestId);
  } catch {
    done(null);
    return;
  }
  let seen = new Uint8Array(0);
  let finished = false;
  const finish = () => {
    if (finished) return;
    finished = true;
    done(seen.length ? sniff(seen) : null);
  };
  filter.ondata = (e) => {
    filter.write(e.data);
    const part = new Uint8Array(e.data).subarray(0, PEEK - seen.length);
    const joined = new Uint8Array(seen.length + part.length);
    joined.set(seen);
    joined.set(part, seen.length);
    seen = joined;
    if (seen.length >= PEEK) {
      filter.disconnect(); // the rest flows at full speed
      finish();
    }
  };
  filter.onstop = () => { filter.close(); finish(); };
  filter.onerror = finish;
}

async function takeOver(d, request, headers) {
  const last = recent.get(d.url);
  if (last && Date.now() - last < 3000) return { cancel: true };
  try {
    await send({ url: d.url, headers: request.headers });
  } catch {
    declined.set(d.url, Date.now());
    return {}; // the app is not connected or cannot have this file, so the browser downloads it
  }
  recent.set(d.url, Date.now());
  if (recent.size > 100) recent.delete(recent.keys().next().value);
  // A tab opened only for this download would stay empty.
  const tab = await browser.tabs.get(d.tabId).catch(() => null);
  if (d.type === "main_frame" && tab && (tab.url === "about:blank" || tab.url === "") && tab.openerTabId) browser.tabs.remove(d.tabId).catch(() => {});
  return { cancel: true };
}

browser.webRequest.onHeadersReceived.addListener((d) => {
  const request = requests.get(d.requestId) || { headers: [], range: "" };
  if (d.statusCode < 200 || d.statusCode > 299 || d.method !== "GET") return {};
  const headers = headerMap(d.responseHeaders);
  const page = d.type === "main_frame" || d.type === "sub_frame";
  if (page && isDownload(d.url, headers, settings.endings)) {
    if (settings.takeover && !d.incognito && !skipped(d.url, d.originUrl || d.url)) return takeOver(d, request, headers);
    return {};
  }
  const claim = classify(d.url, headers);
  const size = sizeOf(headers);
  const found = (bytes) => {
    const kind = decide(claim, bytes, size);
    if (kind) add(d.tabId, { url: d.url, kind, size, headers: request.headers });
  };
  // Sure already, so leave the response alone.
  if (claim === "stream" || d.tabId < 0 || !shouldPeek(d.type, headers, request.range)) found(null);
  else peek(d, found);
  return {};
}, WEB, ["blocking", "responseHeaders"]);

for (const event of [browser.webRequest.onCompleted, browser.webRequest.onErrorOccurred]) {
  event.addListener((d) => { requests.delete(d.requestId); }, WEB);
}

// A new page in the tab starts a new list. Moves inside one page keep it.
browser.webNavigation.onCommitted.addListener((d) => {
  if (d.frameId === 0) { tabs.delete(d.tabId); badge(d.tabId); }
});
browser.tabs.onRemoved.addListener((id) => tabs.delete(id));

// Links with a `download` attribute skip the page request, so they are caught here.
browser.downloads.onCreated.addListener(async (d) => {
  if (!settings.takeover || d.incognito || d.byExtensionId || !/^https?:/i.test(d.url) || skipped(d.url, d.referrer || d.url)) return;
  if (Date.now() - (declined.get(d.url) || 0) < 60000) return;
  const headers = await headersFor(d.url, d.referrer, d.cookieStoreId);
  // Zen keeps downloading meanwhile. Pausing would make it ask again, which breaks links that work once.
  try {
    await send({ url: d.url, headers });
  } catch {
    return;
  }
  await browser.downloads.cancel(d.id).catch(() => {});
  await browser.downloads.removeFile(d.id).catch(() => {}); // only there if it had already finished
  await browser.downloads.erase({ id: d.id });
});

/** Headers for a request the browser has not made itself. */
async function headersFor(url, referrer, storeId) {
  const headers = ["User-Agent: " + navigator.userAgent];
  if (referrer) headers.push("Referer: " + referrer);
  // YouTube works better signed out, and this keeps your account out of it.
  if (isYouTube(url)) return headers;
  const stored = await browser.cookies.getAll({ url, storeId, firstPartyDomain: null, partitionKey: {} }).catch(() => []);
  if (stored.length) headers.push("Cookie: " + stored.map((c) => c.name + "=" + c.value).join("; "));
  return headers;
}

async function sendPage(url, tab, quality) {
  return send({ url, quality, media: true, headers: await headersFor(url, tab.url, tab.cookieStoreId) });
}

/** The page a player belongs to. In the main frame the tab knows about moves without a reload. */
const pageOf = (sender) => (sender.frameId === 0 ? sender.tab.url : sender.url);

/** A player started. Answers whether its quality can be chosen, or null if there is nothing to download. */
function playerStarted(source, sender) {
  const url = pageOf(sender);
  const kind = pageKind(url);
  if (!kind) return null;
  const tabId = sender.tab.id;
  const choices = kind === "known" || !/^https?:/i.test(source);
  if (choices) {
    if (!tabs.has(tabId)) tabs.set(tabId, new Map());
    // One entry per frame, so the next video replaces the last one.
    tabs.get(tabId).set("page:" + sender.frameId, { url, kind: "page", size: 0, headers: [] });
    badge(tabId);
  }
  return { choices, known: kind === "known" };
}

/** The button on a player. Takes the best thing known about that video. */
async function grab(source, sender, quality) {
  const url = pageOf(sender);
  const items = [...(tabs.get(sender.tab.id) || new Map()).values()];
  if (pageKind(url) !== "known") {
    const direct = /^https?:/i.test(source);
    const found = direct ? items.find((i) => i.url === source) : items.filter((i) => i.kind === "stream").pop();
    if (found) return send({ ...found, quality, name: found.kind === "stream" ? sender.tab.title : "" });
    if (direct) return send({ url: source, headers: await headersFor(source, url, sender.tab.cookieStoreId) });
  }
  return sendPage(url, sender.tab, quality);
}

const lists = new Map(); // address -> { time, work }, because asking takes a few seconds

/** The qualities of the video in a player. The app asks yt-dlp when the page does not say. */
async function formats(m, sender) {
  if (Array.isArray(m.own)) return choicesOf(m.own, m.duration);
  const page = pageOf(sender);
  const stream = pageKind(page) === "known" ? null : [...(tabs.get(sender.tab.id) || new Map()).values()].filter((i) => i.kind === "stream").pop();
  const url = stream ? stream.url : page;
  let known = lists.get(url);
  if (!known || Date.now() - known.time > 600000) {
    const headers = stream ? stream.headers : await headersFor(page, sender.tab.url, sender.tab.cookieStoreId);
    known = { time: Date.now(), work: browser.runtime.sendNativeMessage(HOST, { formats: true, version, url, headers }).then((r) => r.formats, () => null) };
    lists.set(url, known);
    if (lists.size > 50) lists.delete(lists.keys().next().value);
  }
  const list = await known.work;
  if (!list) lists.delete(url);
  return choicesOf(list, m.duration);
}

const answer = (work) => work.then(() => ({ ok: true }), (e) => ({ ok: false, error: e.message }));

browser.runtime.onMessage.addListener((m, sender) => {
  if (sender.id === browser.runtime.id && sender.tab && /^https?:/i.test(sender.url)) {
    if (m.cmd === "playing") return Promise.resolve(playerStarted(String(m.source), sender));
    if (m.cmd === "formats") return formats(m, sender);
    if (m.cmd === "grab") return answer(grab(String(m.source), sender, String(m.quality || "")));
    return;
  }
  if (sender.id !== browser.runtime.id || !sender.url.startsWith(browser.runtime.getURL(""))) return;
  if (m.cmd === "hello") return hello();
  if (m.cmd === "list") return Promise.resolve([...(tabs.get(m.tabId) || new Map()).values()].map(({ headers, ...rest }) => rest));
  if (m.cmd === "page") return answer(browser.tabs.get(m.tabId).then((tab) => sendPage(m.url || tab.url, tab, m.quality)));
  if (m.cmd === "send") {
    const known = [...(tabs.get(m.tabId) || new Map()).values()].find((i) => i.url === m.item.url);
    return answer(send({ ...m.item, headers: known ? known.headers : m.item.headers }));
  }
});

browser.menus.create({ id: "link", title: "Download link with Snifang", contexts: ["link"] });
browser.menus.create({ id: "media", title: "Download media with Snifang", contexts: ["video", "audio", "image"] });
browser.menus.create({ id: "page", title: "Download video on this page with Snifang", contexts: ["page"] });
browser.menus.onClicked.addListener(async (info, tab) => {
  const direct = info.menuItemId === "link" ? info.linkUrl : info.menuItemId === "media" ? info.srcUrl : "";
  // A blob: player has no address of its own, so yt-dlp looks at the page.
  const usable = /^https?:/i.test(direct || "");
  const url = usable ? direct : tab.url;
  const headers = await headersFor(url, tab.url, tab.cookieStoreId);
  send({ url, headers, media: !usable }).catch((e) => {
    browser.browserAction.setBadgeText({ text: "!" });
    browser.browserAction.setTitle({ title: "Snifang: " + e.message });
  });
});
