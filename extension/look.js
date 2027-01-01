// Shared by the extension's own pages: the app's color, and whether the app answers.

const APP = "https://github.com/24Quary24/Snifang/releases/latest";

/** Text that can be read on a color like #7c3aed. */
export function ink(color) {
  const n = parseInt(color.slice(1), 16);
  return ((n >> 16) * 299 + ((n >> 8) & 255) * 587 + (n & 255) * 114) / 1000 > 150 ? "#111113" : "#ffffff";
}

/** Two sliders for the small button on videos: how large, and from round to square. */
export async function shape(box) {
  const s = await browser.storage.local.get({ size: 32, round: 8 });
  const show = () => {
    document.documentElement.style.setProperty("--s", s.size + "px");
    document.documentElement.style.setProperty("--r", (s.size * s.round) / 100 + "px");
  };
  const slider = (id, name, from, to, min, max, value, read) => {
    const input = Object.assign(document.createElement("input"), { type: "range", id, min, max, value });
    input.setAttribute("aria-label", name);
    input.addEventListener("input", () => { Object.assign(s, read(Number(input.value))); show(); });
    input.addEventListener("change", () => browser.storage.local.set(s));
    const row = document.createElement("div");
    row.append(...[from, to].map((t) => Object.assign(document.createElement("span"), { textContent: t })));
    row.firstChild.after(input);
    return row;
  };
  // Squares are on the right, so that slider runs against the stored number.
  box.replaceChildren(slider("size", "Icon size", "Small", "Large", 20, 64, s.size, (size) => ({ size })), slider("round", "Icon shape", "Round", "Square", 0, 50, 50 - s.round, (v) => ({ round: 50 - v })));
  show();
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
