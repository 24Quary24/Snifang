import { dress, shape } from "./look.js";
import { DEFAULT_ENDINGS } from "./classify.js";

const $ = (id) => document.getElementById(id);
const words = (s) => [...new Set(s.split(/[\s,;]+/).filter(Boolean))];
const s = await browser.storage.local.get({ takeover: true, button: true, small: true, endings: DEFAULT_ENDINGS, skip: [] });

$("takeover").checked = s.takeover;
$("button").checked = s.button;
$("small").checked = s.small;
dress($("link"));
shape($("shape"));
$("endings").value = s.endings.join(" ");
$("skip").value = s.skip.join("\n");
$("reset").addEventListener("click", () => { $("endings").value = DEFAULT_ENDINGS.join(" "); });
$("save").addEventListener("click", async () => {
  const endings = words($("endings").value).map((e) => e.replace(/^\./, "").toUpperCase()).filter((e) => /^[A-Z0-9]+\*?$/.test(e));
  const skip = words($("skip").value).map((h) => h.toLowerCase().replace(/^https?:\/\//, "").replace(/\/.*$/, ""));
  await browser.storage.local.set({ takeover: $("takeover").checked, button: $("button").checked, small: $("small").checked, endings, skip });
  $("endings").value = endings.join(" ");
  $("skip").value = skip.join("\n");
  $("status").textContent = "Saved";
});
