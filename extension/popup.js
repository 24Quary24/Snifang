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

async function send(button, item) {
  button.disabled = true;
  const r = await browser.runtime.sendMessage({ cmd: "send", tabId: tab.id, item });
  button.textContent = r.ok ? "Sent" : button.textContent;
  button.disabled = r.ok;
  $("status").textContent = r.ok ? "" : "Could not reach the app: " + r.error;
}

// Page data is only ever shown as text, never as HTML.
function row(item) {
  const li = document.createElement("li");
  const text = document.createElement("div");
  const name = document.createElement("div");
  const detail = document.createElement("div");
  const button = document.createElement("button");
  name.className = "name";
  name.textContent = item.kind === "stream" ? tab.title || nameOf(item.url) : nameOf(item.url);
  name.title = item.url;
  detail.className = "detail";
  detail.textContent = item.kind === "stream" ? "Video stream" : item.kind + " · " + size(item.size);
  button.textContent = "Download";
  button.addEventListener("click", () => send(button, { ...item, name: item.kind === "stream" ? tab.title : "" }));
  text.append(name, detail);
  li.append(text, button);
  return li;
}

async function show() {
  const items = await browser.runtime.sendMessage({ cmd: "list", tabId: tab.id });
  const order = { stream: 0, video: 1, audio: 2, file: 3 };
  items.sort((a, b) => order[a.kind] - order[b.kind] || b.size - a.size);
  $("items").replaceChildren(...items.map(row));
  if (!items.length) $("status").textContent = "Nothing found yet. Press play on the page, then look again.";
}

const { takeover = true } = await browser.storage.local.get("takeover");
$("takeover").checked = takeover;
$("takeover").addEventListener("change", (e) => browser.storage.local.set({ takeover: e.target.checked }));
$("page").disabled = !/^https?:/i.test(tab.url || "");
$("page").addEventListener("click", () => send($("page"), { url: tab.url, media: true, name: "", headers: ["User-Agent: " + navigator.userAgent, "Referer: " + tab.url] }));
await show();

$("options").addEventListener("click", () => browser.runtime.openOptionsPage());
