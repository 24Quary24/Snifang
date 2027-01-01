import { dress } from "./look.js";
const $ = (id) => document.getElementById(id);
// Tests open this page in a tab and name the tab to inspect.
const asked = Number(new URLSearchParams(location.search).get("tab"));
const tab = asked ? await browser.tabs.get(asked) : (await browser.tabs.query({ active: true, currentWindow: true }))[0];

function size(n) {
  if (!n) return "unknown size";
  const units = ["B", "KB", "MB", "GB"];
  let i = 0;
  while (n >= 1024 && i < 3) { n /= 1024; i++; }
  return n.toFixed(i ? 1 : 0) + " " + units[i];
}

function nameOf(url) {
  const last = new URL(url).pathname.split("/").pop();
  try { return decodeURIComponent(last) || new URL(url).hostname; } catch { return last; }
}

/** An address short enough to tell posts of a feed apart. */
function plainly(url) {
  const u = new URL(url);
  return (u.hostname.replace(/^www\./, "") + u.pathname).replace(/\/$/, "");
}

async function send(button, message) {
  button.disabled = true;
  const r = await browser.runtime.sendMessage({ ...message, tabId: tab.id });
  button.textContent = r.ok ? "Sent" : button.textContent;
  button.disabled = r.ok;
  $("status").textContent = r.ok ? "" : "Could not send it: " + r.error;
}

// Page data is only ever shown as text, never as HTML.
function row(item) {
  const li = document.createElement("li");
  const text = document.createElement("div");
  const name = document.createElement("div");
  const detail = document.createElement("div");
  const button = document.createElement("button");
  name.className = "name";
  name.textContent = item.kind === "stream" || item.kind === "page" ? tab.title || nameOf(item.url) : nameOf(item.url);
  name.title = item.url;
  detail.className = "detail";
  detail.textContent = item.kind === "page" ? (item.url === tab.url ? "Video on this page" : "Video from " + plainly(item.url)) : item.kind === "stream" ? "Video stream" : item.kind + " · " + size(item.size);
  button.textContent = "Download";
  const quality = document.createElement("select");
  quality.setAttribute("aria-label", "Quality");
  for (const [value, label] of [["", "Best"], ["2160", "4K"], ["1440", "1440p"], ["1080", "1080p"], ["720", "720p"], ["480", "480p"], ["audio", "Audio"]]) quality.append(new Option(label, value));
  button.addEventListener("click", () => send(button, item.kind === "page" ? { cmd: "page", url: item.url, quality: quality.value } : { cmd: "send", item: { ...item, quality: item.kind === "stream" ? quality.value : "", name: item.kind === "stream" ? tab.title : "" } }));
  text.append(name, detail);
  li.append(text);
  if (item.kind === "stream" || item.kind === "page") li.append(quality);
  li.append(button);
  return li;
}

async function show() {
  const items = await browser.runtime.sendMessage({ cmd: "list", tabId: tab.id });
  const order = { page: 0, stream: 1, video: 2, audio: 3 };
  items.sort((a, b) => order[a.kind] - order[b.kind] || b.size - a.size);
  $("items").replaceChildren(...items.map(row));
  if (!items.length) $("status").textContent = "Nothing found yet. Press play on the page, then look again.";
}

const { takeover = true } = await browser.storage.local.get("takeover");
$("takeover").checked = takeover;
$("takeover").addEventListener("change", (e) => browser.storage.local.set({ takeover: e.target.checked }));
$("page").disabled = !/^https?:/i.test(tab.url || "");
$("page").addEventListener("click", () => send($("page"), { cmd: "page" }));
await show();

$("options").addEventListener("click", () => browser.runtime.openOptionsPage());
dress(document.getElementById("link"));
