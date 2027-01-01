// Lets the files shared with the Firefox extension run in Chromium browsers.
globalThis.browser ??= chrome;
if (globalThis.Element && chrome.dom && !("openOrClosedShadowRoot" in Element.prototype)) {
  Object.defineProperty(Element.prototype, "openOrClosedShadowRoot", { configurable: true, get() { return chrome.dom.openOrClosedShadowRoot(this); } });
}
