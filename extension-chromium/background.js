// The Chromium counterpart of the Firefox extension's background.js. Chromium stops this script
// when nothing happens, so what it knows about the tabs is also kept in the session storage,
// which lives in memory only.
import { ink } from "./shared-look.js";
import { YOUTUBE } from "./edition.js";
import { addressOf, choicesOf, classify, decide, headerMap, isPart, isPhoto, isYouTube, itemKey, manyPosts, NO_POST, pageKind, shouldPeek, sizeOf, sniff, wholePicture } from "./classify.js";

const HOST = "app.snifang.bridge";
const WEB = { urls: ["http://*/*", "https://*/*"] };
const MAX_ITEMS = 80;
const MAX_REMEMBERED = 300;
const PEEK_WAIT_MS = 1500;
const ERROR_MS = 20000;
const KEEP = ["cookie", "referer", "origin", "user-agent", "authorization", "accept-language"];

const requests = new Map(); // requestId -> { headers, range, method }
const loaded = new Map(); // tab + address -> what is known about a response, for peeks that come later
const sent = new Map(); // address -> the last request for it, for downloads
const tabs = new Map(); // tabId -> Map(key -> item)
const lists = new Map(); // address -> { time, work }, because asking for qualities takes a few seconds
const { version } = chrome.runtime.getManifest();
const settings = { takeover: true, skip: [] };

const ready = Promise.all([
  chrome.storage.local.get(settings).then((s) => Object.assign(settings, s)),
  chrome.storage.session.get({ tabs: [] }).then((s) => { for (const [id, items] of s.tabs) if (!tabs.has(id)) tabs.set(id, new Map(items)); }),
]).catch(() => {});
chrome.storage.onChanged.addListener((c, area) => { if (area === "local") for (const k in c) if (k in settings) settings[k] = c[k].newValue ?? settings[k]; });

let saving = 0;
function save() {
  clearTimeout(saving);
  saving = setTimeout(() => chrome.storage.session.set({ tabs: [...tabs].map(([id, items]) => [id, [...items]]) }).catch(() => {}), 200);
}

function remember(map, key, value, most = MAX_REMEMBERED) {
  map.delete(key);
  map.set(key, value);
  if (map.size > most) map.delete(map.keys().next().value);
}

const plain = (url) => url.split("#")[0];

/** Whether the address is on one of these sites. */
function within(url, sites) {
  try {
    const host = new URL(url).hostname;
    return sites.some((s) => host === s || host.endsWith("." + s));
  } catch {
    return false;
  }
}
const ofYouTube = (url) => within(url, ["youtube.com", "youtube-nocookie.com", "youtu.be", "googlevideo.com"]);
const barred = (...urls) => !YOUTUBE && urls.some((u) => u && ofYouTube(u));
const skipped = (...urls) => urls.some((u) => u && within(u, settings.skip));

// --- The app

/** The app answers with its color, and with the version of the extension it carries. */
async function heard(reply) {
  const now = { connected: !!reply };
  if (reply && /^#[0-9a-f]{6}$/.test(reply.accent)) {
    now.accent = reply.accent;
    chrome.action.setBadgeBackgroundColor({ color: now.accent });
    chrome.action.setBadgeTextColor({ color: ink(now.accent) });
  }
  await chrome.storage.local.set(now);
  return now.connected;
}

async function hello() {
  const reply = await chrome.runtime.sendNativeMessage(HOST, { hello: true, version }).catch(() => null);
  const connected = await heard(reply);
  // The app keeps the folder of an unpacked extension up to date. Starting again loads the new files.
  // Each version is tried once, in case the browser uses another folder. The store updates by itself.
  const { tried } = await chrome.storage.local.get("tried");
  if (reply && reply.addon && reply.addon !== version && tried !== reply.addon && !("update_url" in chrome.runtime.getManifest())) {
    await chrome.storage.local.set({ tried: reply.addon });
    chrome.runtime.reload();
  }
  return connected;
}

/** Chromium allows no shorter wait than half a minute. The app counts five minutes of silence as gone. */
async function greet() {
  await chrome.alarms.create("hello", { periodInMinutes: (await hello()) ? 2 : 0.5 });
}
chrome.alarms.onAlarm.addListener((a) => { if (a.name === "hello") greet(); });
chrome.action.setBadgeBackgroundColor({ color: "#7c3aed" });
greet();

async function send(item) {
  if (barred(item.url)) throw new Error("this edition does not download from YouTube");
  const reply = await chrome.runtime.sendNativeMessage(HOST, {
    version, url: item.url, headers: item.headers || [], media: !!item.media || item.kind === "stream", name: item.name || "", ...(item.quality ? { quality: item.quality } : {}),
  });
  await heard(reply);
  if (!reply || !reply.ok) throw new Error((reply && reply.error) || "the app did not accept the download");
}

// --- What pages load

function add(tabId, item) {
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
  chrome.action.setBadgeText({ tabId, text: n ? String(n) : "" }).catch(() => {});
  save();
}

chrome.webRequest.onSendHeaders.addListener((d) => {
  const headers = [];
  let range = "";
  for (const h of d.requestHeaders || []) {
    const name = h.name.toLowerCase();
    if (name === "range") range = h.value || "";
    if (KEEP.includes(name) && h.value) headers.push(h.name + ": " + h.value);
  }
  const request = { headers, range, method: d.method };
  requests.set(d.requestId, request);
  remember(sent, plain(d.url), request);
}, WEB, ["requestHeaders", "extraHeaders"]);

chrome.webRequest.onHeadersReceived.addListener((d) => {
  const request = requests.get(d.requestId) || { headers: [], range: "" };
  if (d.tabId < 0 || d.statusCode < 200 || d.statusCode > 299 || d.method !== "GET" || ofYouTube(d.url) || isPart(d.url)) return;
  const headers = headerMap(d.responseHeaders);
  // Only a player asks for "media", so that is what it is, whatever its type says.
  const claim = classify(d.url, headers) || (d.type === "media" ? "video" : null);
  const known = { claim, size: sizeOf(headers), headers: request.headers, peeked: false };
  const found = () => {
    const kind = decide(claim, null, known.size);
    if (kind) ready.then(() => add(d.tabId, { url: d.url, kind, size: known.size, headers: known.headers }));
  };
  if (claim === "stream" || d.type !== "xmlhttprequest") return found();
  if (!shouldPeek(d.type, headers, request.range)) return;
  remember(loaded, d.tabId + " " + plain(d.url), known);
  // Pieces of a stream often call themselves videos. Their first bytes tell, so wait for those.
  if (claim === "video" || claim === "audio") setTimeout(() => { if (!known.peeked) found(); }, PEEK_WAIT_MS);
}, WEB, ["responseHeaders", "extraHeaders"]);

for (const event of [chrome.webRequest.onCompleted, chrome.webRequest.onErrorOccurred]) event.addListener((d) => { requests.delete(d.requestId); }, WEB);

/** The first bytes of a response. Counts only if the browser really loaded that address in the tab. */
async function peeked(m, tabId) {
  const key = tabId + " " + plain(m.url);
  if (!loaded.has(key)) await new Promise((r) => setTimeout(r, 300));
  const known = loaded.get(key);
  if (!known) return;
  known.peeked = true;
  const kind = decide(known.claim, sniff(Uint8Array.from(m.start, (c) => c.charCodeAt(0))), known.size);
  if (kind) add(tabId, { url: m.url, kind, size: known.size, headers: known.headers });
}

// A new page in the tab starts a new list. A video opened by itself is its own page.
chrome.webNavigation.onCommitted.addListener(async (d) => {
  if (d.frameId !== 0) return;
  await ready;
  const items = [...(tabs.get(d.tabId) || [])].filter(([, i]) => plain(i.url) === plain(d.url));
  if (items.length) tabs.set(d.tabId, new Map(items)); else tabs.delete(d.tabId);
  badge(d.tabId);
});
chrome.tabs.onRemoved.addListener(async (id) => { await ready; tabs.delete(id); save(); });

// --- Downloads

/** Hands a download to the app. Returns false if the browser should go on with it. */
async function takeOver(d) {
  await ready;
  const url = d.finalUrl || d.url;
  const request = sent.get(plain(url));
  if (!settings.takeover || d.incognito || d.byExtensionId || !/^https?:/i.test(url) || (request && request.method !== "GET")) return false;
  if (skipped(url, d.url, d.referrer) || barred(url, d.url, d.referrer)) return false;
  try {
    // Links with a `download` attribute show fewer headers, so what is missing is filled in.
    const headers = request ? [...request.headers] : [];
    const has = (line) => headers.some((h) => nameOf(h) === nameOf(line));
    for (const line of await headersFor(url, d.referrer)) if (!has(line)) headers.push(line);
    await send({ url, headers });
  } catch {
    return false; // the app is not connected or cannot have this file
  }
  await chrome.downloads.cancel(d.id).catch(() => {});
  await chrome.downloads.erase({ id: d.id }).catch(() => {});
  return true;
}

// The browser already has the response here and waits with the name, so links that work once survive.
chrome.downloads.onDeterminingFilename.addListener((d, suggest) => {
  takeOver(d).catch(() => false).then((taken) => { if (!taken) suggest(); });
  return true;
});

const nameOf = (line) => line.split(":")[0].toLowerCase();

/** Headers for a request the browser has not made itself. */
async function headersFor(url, referrer) {
  const headers = ["User-Agent: " + navigator.userAgent];
  if (/^https?:/i.test(referrer || "")) headers.push("Referer: " + referrer);
  // YouTube works better signed out, and this keeps your account out of it.
  if (isYouTube(url)) return headers;
  const stored = await chrome.cookies.getAll({ url }).catch(() => []);
  if (stored.length) headers.push("Cookie: " + stored.map((c) => c.name + "=" + c.value).join("; "));
  return headers;
}

async function sendPage(url, tab, quality) {
  if (barred(url, tab.url)) throw new Error("this edition does not download from YouTube");
  return send({ url, quality, media: true, headers: await headersFor(url, tab.url) });
}

// --- The button on players

/** The page a player belongs to. In the main frame the tab knows about moves without a reload. */
const pageOf = (sender) => (sender.frameId === 0 ? sender.tab.url : sender.url);
/** The address of the video in a player. In a feed the page names the post. */
const videoOf = (m, sender) => addressOf(String(m.post || ""), pageOf(sender));
const itemsOf = (tabId) => [...(tabs.get(tabId) || new Map()).values()];

/** A player started. Answers whether its quality can be chosen, or null if there is nothing to download. */
function playerStarted(m, sender) {
  const source = String(m.source);
  const url = videoOf(m, sender);
  const kind = barred(url) ? null : pageKind(url);
  if (!kind) return null;
  const tabId = sender.tab.id;
  const choices = kind === "known" || (kind === "maybe" && !/^https?:/i.test(source));
  if (choices) {
    if (!tabs.has(tabId)) tabs.set(tabId, new Map());
    // One entry per frame, so the next video replaces the last one. In a feed only one that plays does.
    const key = "page:" + sender.frameId;
    if (m.playing || !manyPosts(url) || !tabs.get(tabId).has(key)) tabs.get(tabId).set(key, { url, kind: "page", size: 0, headers: [] });
    badge(tabId);
  }
  return { choices, known: kind === "known" && !manyPosts(url) };
}

/** Takes the best thing known about the video of a player. */
async function grab(m, sender) {
  const source = String(m.source);
  const quality = String(m.quality || "");
  const url = videoOf(m, sender);
  const kind = pageKind(url);
  if (kind !== "known") {
    const items = itemsOf(sender.tab.id);
    const direct = /^https?:/i.test(source);
    const found = direct ? items.find((i) => i.url === source) : kind === "feed" ? null : items.filter((i) => i.kind === "stream").pop();
    if (found) return send({ ...found, quality, name: found.kind === "stream" ? sender.tab.title : "" });
    if (direct) return send({ url: source, headers: await headersFor(source, url) });
  }
  if (kind === "feed") throw new Error(NO_POST);
  return sendPage(url, sender.tab, quality);
}

/** What "the video on this page" means: in a feed, the one that played last. */
function pageAddress(tab) {
  const played = itemsOf(tab.id).find((i) => i.kind === "page");
  // While swiping through reels the address of the page can be that of an earlier one.
  if (played && /^https:\/\/(www\.)?instagram\.com\/reels?\//.test(tab.url)) return played.url;
  if (pageKind(tab.url) !== "feed") return tab.url;
  if (!played) throw new Error(NO_POST);
  return played.url;
}

/** What YouTube's own player knows, so its list shows at once. */
async function ownFormats(sender) {
  if (!YOUTUBE || !isYouTube(sender.url)) return null;
  const [got] = await chrome.scripting.executeScript({
    target: { tabId: sender.tab.id, frameIds: [sender.frameId] }, world: "MAIN",
    func: () => {
      try {
        const r = document.getElementById("movie_player").getPlayerResponse();
        if (!location.href.includes(r.videoDetails.videoId)) return null;
        return r.streamingData.adaptiveFormats.map((f) => ({ height: f.height, width: f.width, tbr: f.bitrate / 1000, filesize: Number(f.contentLength) || 0, vcodec: /^video/.test(f.mimeType) ? (/codecs="([^"]*)/.exec(f.mimeType) || [])[1] : "none" }));
      } catch {
        return null;
      }
    },
  }).catch(() => []);
  return got && Array.isArray(got.result) && got.result.length ? got.result : null;
}

/** The qualities of the video in a player. The app asks yt-dlp when the page does not say. */
async function formats(m, sender) {
  const own = await ownFormats(sender);
  if (own) return choicesOf(own, m.duration);
  const page = videoOf(m, sender);
  if (barred(page)) return [];
  const stream = pageKind(page) === "known" ? null : itemsOf(sender.tab.id).filter((i) => i.kind === "stream").pop();
  const url = stream ? stream.url : page;
  let known = lists.get(url);
  if (!known || Date.now() - known.time > 600000) {
    const headers = stream ? stream.headers : await headersFor(page, sender.tab.url);
    known = { time: Date.now(), work: chrome.runtime.sendNativeMessage(HOST, { formats: true, version, url, headers }).then((r) => r.formats, () => null) };
    remember(lists, url, known, 50);
  }
  const list = await known.work;
  if (!list) lists.delete(url);
  return choicesOf(list, m.duration);
}

// --- Messages and menus

/** The frame a message is about. For a player in a frame, the page around it draws the button and asks. */
async function speaker(m, sender) {
  if (!Number.isInteger(m.frame) || sender.frameId !== 0) return sender;
  const frame = await chrome.webNavigation.getFrame({ tabId: sender.tab.id, frameId: m.frame });
  if (!frame || !/^https?:/i.test(frame.url)) throw new Error("the player is gone");
  return { ...sender, frameId: m.frame, url: frame.url };
}

/** Asks the outermost page to draw the button of a player in a frame. */
const lift = (m, sender) => (sender.frameId === 0 ? Promise.resolve(false) : chrome.tabs.sendMessage(sender.tab.id, { lift: { ...m, frame: sender.frameId } }, { frameId: 0 }).catch(() => false));

const answer = (work) => work.then(() => ({ ok: true }), (e) => ({ ok: false, error: e.message }));

async function respond(m, sender) {
  await ready;
  if (sender.tab && /^https?:/i.test(sender.url)) {
    if (m.cmd === "peek") return peeked(m, sender.tab.id);
    if (m.cmd === "playing") return playerStarted(m, sender);
    if (m.cmd === "lift") return lift(m, sender);
    if (m.cmd === "formats") return formats(m, await speaker(m, sender));
    if (m.cmd === "grab") return answer(speaker(m, sender).then((s) => grab(m, s)));
    return;
  }
  if (!(sender.url || "").startsWith(chrome.runtime.getURL(""))) return;
  if (m.cmd === "hello") return hello();
  if (m.cmd === "list") return itemsOf(m.tabId).map(({ headers, ...rest }) => rest);
  if (m.cmd === "page") return answer(chrome.tabs.get(m.tabId).then((tab) => sendPage(m.url || pageAddress(tab), tab, m.quality)));
  if (m.cmd === "send") {
    const known = itemsOf(m.tabId).find((i) => i.url === m.item.url);
    return answer(send({ ...m.item, headers: known ? known.headers : m.item.headers }));
  }
}

chrome.runtime.onMessage.addListener((m, sender, reply) => {
  if (sender.id !== chrome.runtime.id) return;
  respond(m, sender).then((r) => reply(r ?? null), () => reply(null));
  return true;
});

chrome.runtime.onInstalled.addListener((d) => {
  chrome.contextMenus.removeAll(() => {
    chrome.contextMenus.create({ id: "link", title: "Download link with Snifang", contexts: ["link"] });
    chrome.contextMenus.create({ id: "media", title: "Download media with Snifang", contexts: ["video", "audio", "image"] });
    chrome.contextMenus.create({ id: "page", title: "Download video on this page with Snifang", contexts: ["page"] });
  });
  if (d.reason === "install") chrome.tabs.create({ url: "welcome.html" });
});
/** The picture a right click on a post of X was meant for, or "". */
async function photoUnder(info, tab) {
  if (info.menuItemId === "media" || !isPhoto(info.menuItemId === "link" ? info.linkUrl : tab.url)) return "";
  if (info.mediaType === "image") return info.srcUrl || "";
  return (await chrome.tabs.sendMessage(tab.id, { under: true }, { frameId: info.frameId || 0 }).catch(() => "")) || "";
}

chrome.contextMenus.onClicked.addListener(async (info, tab) => {
  const photo = await photoUnder(info, tab);
  const direct = photo ? wholePicture(photo) : info.menuItemId === "link" ? info.linkUrl : info.menuItemId === "media" ? wholePicture(info.srcUrl) : "";
  // A blob: player has no address of its own, so yt-dlp looks at the page.
  const usable = /^https?:/i.test(direct || "");
  const work = async () => {
    await ready;
    if (/^magnet:/i.test(direct)) return send({ url: direct });
    if (!usable || pageKind(direct) === "known") return sendPage(usable ? direct : pageAddress(tab), tab);
    return send({ url: direct, headers: await headersFor(direct, tab.url) });
  };
  work().catch((e) => {
    if (!tab || !(tab.id >= 0)) return;
    chrome.action.setBadgeText({ tabId: tab.id, text: "!" });
    chrome.action.setTitle({ tabId: tab.id, title: "Snifang: " + e.message });
    setTimeout(() => {
      badge(tab.id);
      Promise.resolve(chrome.action.setTitle({ tabId: tab.id, title: "Snifang" })).catch(() => {}); // the tab may be closed
    }, ERROR_MS);
  });
});
