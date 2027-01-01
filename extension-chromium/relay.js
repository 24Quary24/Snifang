// Passes what peek.js saw on to the extension. Pages could send this too, so nothing in it is trusted.
document.addEventListener("snifang-peek", (e) => {
  if (typeof e.detail !== "string" || e.detail.length > 30000) return;
  try {
    const { url, start } = JSON.parse(e.detail);
    browser.runtime.sendMessage({ cmd: "peek", url: String(url), start: String(start) }).catch(() => {});
  } catch { /* not ours, or the extension was just updated */ }
});
