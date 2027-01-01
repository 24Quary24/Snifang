// Shared by the extension's own pages: the app's color, and whether the app answers.

const APP = "https://github.com/24Quary24/Snifang/releases/latest";

/** Text that can be read on a color like #7c3aed. */
export function ink(color) {
  const n = parseInt(color.slice(1), 16);
  return ((n >> 16) * 299 + ((n >> 8) & 255) * 587 + (n & 255) * 114) / 1000 > 150 ? "#111113" : "#ffffff";
}

export async function dress(status) {
  const paint = (s) => {
    document.documentElement.style.setProperty("--a", s.accent);
    document.documentElement.style.setProperty("--ink", ink(s.accent));
    if (s.connected) status.textContent = "✓ Connected to the app";
    else {
      const get = Object.assign(document.createElement("a"), { href: APP, target: "_blank", textContent: "Get it here" });
      status.replaceChildren("The Snifang app for Windows was not found. ", get, ", or start it once.");
    }
    status.classList.toggle("on", s.connected);
  };
  const start = { accent: "#7c3aed", connected: false };
  paint(await browser.storage.local.get(start));
  browser.storage.onChanged.addListener(async () => paint(await browser.storage.local.get(start)));
  browser.runtime.sendMessage({ cmd: "hello" }).catch(() => {});
}
