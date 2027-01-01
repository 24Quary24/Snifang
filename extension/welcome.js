import { dress, shape } from "./look.js";

const s = await browser.storage.local.get({ button: true, small: true });
const size = !s.button ? "off" : s.small ? "small" : "large";
for (const r of document.querySelectorAll("input[name=size]")) {
  r.checked = r.value === size;
  r.addEventListener("change", () => browser.storage.local.set({ button: r.value !== "off", small: r.value === "small" }));
}
document.getElementById("done").addEventListener("click", async () => browser.tabs.remove((await browser.tabs.getCurrent()).id));
shape(document.getElementById("shape"));
dress(document.getElementById("link"));
