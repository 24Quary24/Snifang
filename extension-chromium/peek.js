// Chromium does not show extensions what a page loads, so this looks at the start of each response
// as the page receives it. Nothing is changed, and only what could be media is passed on.
(() => {
  const MOST = 4096;
  const BORING = /^\s*(text\/(html|css|javascript|event-stream)|font\/|application\/(wasm|font|javascript))/i;
  const MEDIA = /^(\xef\xbb\xbf|\s)*(#EXTM3U|<MPD[\s>]|<(\?xml|!--)[^]*<MPD[\s>])|^[^]{4}(ftyp|styp|moof|sidx)|^(\x1aE\xdf\xa3|FLV\x01|ID3|fLaC|OggS|RIFF)|^G[^]{187}G/;

  function text(bytes) {
    let s = "";
    for (let i = 0; i < Math.min(bytes.length, MOST); i++) s += String.fromCharCode(bytes[i]);
    return s;
  }

  function tell(url, start) {
    if (/^https?:/i.test(url) && MEDIA.test(start)) document.dispatchEvent(new CustomEvent("snifang-peek", { detail: JSON.stringify({ url, start }) }));
  }

  async function read(copy) {
    const reader = copy.body.getReader();
    const parts = [];
    let size = 0;
    while (size < MOST) {
      const { done, value } = await reader.read();
      if (done) break;
      parts.push(value);
      size += value.length;
    }
    reader.cancel().catch(() => {});
    return parts.map(text).join("").slice(0, MOST);
  }

  window.fetch = new Proxy(window.fetch, {
    apply(target, self, args) {
      const answer = Reflect.apply(target, self, args);
      // Runs before the page's own code, which may use the body up.
      answer.then((r) => {
        if (!r.ok || !r.body || r.bodyUsed || BORING.test(r.headers.get("content-type") || "")) return;
        return read(r.clone()).then((start) => tell(r.url, start));
      }).catch(() => {});
      return answer;
    },
  });

  const watched = new WeakSet();
  function loaded() {
    try {
      if (this.status < 200 || this.status > 299 || BORING.test(this.getResponseHeader("content-type") || "")) return;
      const url = this.responseURL;
      if (this.responseType === "" || this.responseType === "text") tell(url, this.responseText.slice(0, MOST));
      else if (this.responseType === "arraybuffer" && this.response) tell(url, text(new Uint8Array(this.response, 0, Math.min(MOST, this.response.byteLength))));
      else if (this.responseType === "blob" && this.response) this.response.slice(0, MOST).arrayBuffer().then((b) => tell(url, text(new Uint8Array(b)))).catch(() => {});
    } catch { /* the page must never notice */ }
  }
  XMLHttpRequest.prototype.open = new Proxy(XMLHttpRequest.prototype.open, {
    apply(target, self, args) {
      if (self instanceof XMLHttpRequest && !watched.has(self)) {
        watched.add(self);
        self.addEventListener("load", loaded);
      }
      return Reflect.apply(target, self, args);
    },
  });
})();
