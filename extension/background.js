import { DEFAULT_ENDINGS, classify, decide, headerMap, isDownload, itemKey, shouldPeek, sizeOf, sniff } from "./classify.js";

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
const settings = { takeover: true, endings: DEFAULT_ENDINGS, skip: [] };

browser.storage.local.get(settings).then((s) => Object.assign(settings, s));
browser.storage.onChanged.addListener((c) => { for (const k in c) if (k in settings) settings[k] = c[k].newValue ?? settings[k]; });
browser.browserAction.setBadgeBackgroundColor({ color: "#c81e32" });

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
    url: item.url, headers: item.headers || [], media: !!item.media || item.kind === "stream", name: item.name || "",
  });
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
  const stored = await browser.cookies.getAll({ url: d.url, storeId: d.cookieStoreId, firstPartyDomain: null, partitionKey: {} }).catch(() => []);
  const headers = ["User-Agent: " + navigator.userAgent];
  if (stored.length) headers.push("Cookie: " + stored.map((c) => c.name + "=" + c.value).join("; "));
  if (d.referrer) headers.push("Referer: " + d.referrer);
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

browser.runtime.onMessage.addListener((m, sender) => {
  if (sender.id !== browser.runtime.id || !sender.url.startsWith(browser.runtime.getURL(""))) return;
  if (m.cmd === "list") return Promise.resolve([...(tabs.get(m.tabId) || new Map()).values()].map(({ headers, ...rest }) => rest));
  if (m.cmd === "send") {
    const known = [...(tabs.get(m.tabId) || new Map()).values()].find((i) => i.url === m.item.url);
    return send({ ...m.item, headers: known ? known.headers : m.item.headers }).then(() => ({ ok: true }), (e) => ({ ok: false, error: e.message }));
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
  const stored = await browser.cookies.getAll({ url, storeId: tab.cookieStoreId, firstPartyDomain: null, partitionKey: {} }).catch(() => []);
  const headers = ["User-Agent: " + navigator.userAgent, "Referer: " + tab.url];
  if (stored.length) headers.push("Cookie: " + stored.map((c) => c.name + "=" + c.value).join("; "));
  send({ url, headers, media: !usable }).catch((e) => {
    browser.browserAction.setBadgeText({ text: "!" });
    browser.browserAction.setTitle({ title: "Snifang: " + e.message });
  });
});
