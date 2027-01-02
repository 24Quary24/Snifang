import test from "node:test";
import assert from "node:assert/strict";
import { addressOf, choicesOf, DEFAULT_ENDINGS, classify, decide, isAddon, isDownload, isPart, isPhoto, itemKey, listed, pageKind, shouldPeek, sizeOf, sniff, wholePicture } from "../extension/classify.js";

const bytes = (...parts) => Uint8Array.from(parts.flatMap((p) => typeof p === "string" ? [...p].map((c) => c.charCodeAt(0)) : p));
const ts = () => { const b = new Uint8Array(600); b[0] = b[188] = b[376] = b[564] = 0x47; return [...b]; };
const PNG = [0x89, ..."PNG\r\n\x1a\n"].map((c) => typeof c === "string" ? c.charCodeAt(0) : c);
const type = (t, more = {}) => ({ "content-type": t, ...more });

test("playlists are found whatever they are called", () => {
  const body = bytes("\xef\xbb\xbf\n#EXTM3U\n#EXT-X-VERSION:3");
  for (const [url, t] of [["https://a.test/x.txt", "text/plain"], ["https://a.test/x.png", "image/png"], ["https://a.test/x", "application/json"]]) {
    assert.equal(decide(classify(url, type(t)), sniff(body), 90), "stream");
  }
  assert.equal(sniff(bytes('<?xml version="1.0"?>\n<!-- x -->\n<MPD xmlns="a">')), "stream");
  assert.equal(sniff(bytes("<?xml version='1.0'?><svg>")), null);
});

test("stream pieces are not offered, even behind a picture header", () => {
  assert.equal(sniff(bytes(ts())), "piece");
  assert.equal(sniff(bytes(PNG, new Array(60).fill(1), ts())), "piece");
  assert.equal(sniff(bytes([0, 0, 0, 24], "styp")), "piece");
  assert.equal(decide("video", "piece", 5e6), null);
});

test("media is recognised by contents", () => {
  assert.equal(sniff(bytes([0, 0, 0, 24], "ftypisom")), "video");
  assert.equal(sniff(bytes([0, 0, 0, 24], "ftypM4A ")), "audio");
  assert.equal(sniff(bytes([0x1a, 0x45, 0xdf, 0xa3])), "video");
  assert.equal(sniff(bytes("ID3\x04")), "audio");
  assert.equal(decide(null, "video", 9e6), "video");
});

test("real pictures and small sounds are ignored", () => {
  assert.equal(sniff(bytes(PNG, new Array(900).fill(7))), "other");
  assert.equal(sniff(bytes([0, 0, 0, 24], "ftypavif")), "other");
  assert.equal(decide("audio", "audio", 900), null);
  assert.equal(decide(null, null, 9e6), null);
});

test("only useful responses are read", () => {
  assert.ok(shouldPeek("xmlhttprequest", type("text/plain"), ""));
  assert.ok(shouldPeek("image", type("image/png"), ""));
  assert.ok(shouldPeek("media", type("video/mp4"), "bytes=0-"));
  assert.ok(!shouldPeek("media", type("video/mp4"), "bytes=500-"));
  assert.ok(!shouldPeek("script", type("text/javascript"), ""));
  assert.ok(!shouldPeek("xmlhttprequest", type("text/html"), ""));
});

test("browser downloads are recognised", () => {
  const is = (url, h) => isDownload(url, h, DEFAULT_ENDINGS);
  assert.ok(is("https://a.test/get?id=1", type("application/octet-stream")));
  assert.ok(is("https://a.test/x", type("text/plain", { "content-disposition": "attachment; filename=notes.txt" })));
  assert.ok(is("https://a.test/x", type("video/mp4", { "content-disposition": "inline; filename*=UTF-8''a%20b.mkv" })));
  assert.ok(is("https://a.test/a.part1.rar", type("text/plain")));
  assert.ok(!is("https://a.test/a.zip", type("text/html")), "a landing page named like a file");
  assert.ok(!is("https://a.test/a.pdf", type("application/pdf")));
  assert.ok(!is("https://a.test/", type("text/html; charset=utf-8")));
  assert.ok(!is("https://a.test/", {}));
});

test("endings, sizes and duplicates", () => {
  for (const e of ["zip", "R00", "r15", "7z"]) assert.ok(listed(e, DEFAULT_ENDINGS), e);
  for (const e of ["", "r0", "html", "r001", "php"]) assert.equal(listed(e, DEFAULT_ENDINGS), e === "r0", e);
  assert.equal(sizeOf({ "content-range": "bytes 0-99/12345", "content-length": "100" }), 12345);
  assert.equal(sizeOf({ "content-length": "100", "content-encoding": "gzip" }), 0);
  assert.equal(itemKey("https://a.test/v?id=1&range=0-9"), itemKey("https://a.test/v?id=1&range=10-19"));
  assert.notEqual(itemKey("https://a.test/v?id=1"), itemKey("https://a.test/v?id=2"));
});

test("only pages that hold a video are offered", () => {
  assert.equal(pageKind("https://www.youtube.com/watch?v=abc"), "known");
  assert.equal(pageKind("https://m.youtube.com/shorts/abc"), "known");
  assert.equal(pageKind("https://www.youtube.com/"), null);
  assert.equal(pageKind("https://notyoutube.com/watch?v=abc"), "maybe");
  assert.equal(pageKind("about:blank"), null);
});

test("qualities are listed once each, best first", () => {
  const list = choicesOf([
    { height: 90, width: 160, vcodec: "none" }, { vcodec: "none", tbr: 128 }, { height: 48, width: 27, vcodec: "avc1" },
    { height: 1080, width: 1920, vcodec: "avc1.64", tbr: 4000 }, { height: 1080, width: 1920, vcodec: "av01.0", tbr: 2000, filesize: 50 * 2 ** 20 },
    { height: 1280, width: 720, vcodec: "vp9", tbr: 800 },
  ], 100);
  assert.deepEqual(list, [
    { value: "1080", label: "1080p Full HD", detail: "AV1 · 2000 kbps · 50 MB" },
    { value: "720", label: "720p HD", detail: "VP9 · 800 kbps · 10 MB" },
  ]);
  for (const nothing of [null, [], [{ vcodec: "avc1" }], "x"]) assert.equal(choicesOf(nothing, 0).length, 5);
});

test("posts are known by their address, feeds are not taken for a video", () => {
  const same = {
    "https://www.instagram.com/reel/Chunk8-jurw/?igsh=x": "https://www.instagram.com/p/Chunk8-jurw/",
    "https://www.instagram.com/some.one/p/BQ0eAlwhDrw/?img_index=2": "https://www.instagram.com/p/BQ0eAlwhDrw/",
    "https://www.instagram.com/p/BQ0eAlwhDrw/c/180886/": "https://www.instagram.com/p/BQ0eAlwhDrw/",
    "https://www.instagram.com/stories/some.one/123/": "https://www.instagram.com/stories/some.one/123/",
    "https://www.facebook.com/watch/?v=12&ref=x": "https://www.facebook.com/watch/?v=12",
    "https://twitter.com/a/status/12/photo/1": "https://x.com/a/status/12",
    "https://platform.twitter.com/embed/Tweet.html?id=12": "https://x.com/i/status/12",
    "https://www.tiktok.com/embed/v2/7106594312292453675": "https://www.tiktok.com/@_/video/7106594312292453675",
    "https://old.reddit.com/r/a/comments/1abc/some_title/": "https://www.reddit.com/r/a/comments/1abc/",
  };
  for (const [url, post] of Object.entries(same)) {
    assert.equal(snifangPosts.postIn(url), post);
    assert.equal(pageKind(url), "known", url);
  }
  for (const url of ["https://www.instagram.com/", "https://www.instagram.com/reels/", "https://www.instagram.com/reels/audio/12345678/", "https://www.instagram.com/some.one/",
    "https://www.facebook.com/", "https://www.facebook.com/watch/", "https://x.com/home", "https://www.tiktok.com/foryou", "https://www.reddit.com/r/a/"]) assert.equal(pageKind(url), "feed", url);
  assert.equal(pageKind("https://notinstagram.com/p/BQ0eAlwhDrw/"), "maybe");
  assert.equal(pageKind("https://vimeo.com/12"), "known");
});

test("a page can only name posts of its own site", () => {
  const feed = "https://www.instagram.com/";
  assert.equal(addressOf("https://www.instagram.com/p/BQ0eAlwhDrw/?img_index=2&x=1", feed), "https://www.instagram.com/p/BQ0eAlwhDrw/?img_index=2");
  for (const n of ["0", "-1", "1.5", "99", "a"]) assert.equal(addressOf("https://www.instagram.com/p/BQ0eAlwhDrw/?img_index=" + n, feed), "https://www.instagram.com/p/BQ0eAlwhDrw/");
  for (const bad of ["", "javascript:1", "https://x.com/a/status/1", "https://www.instagram.com/accounts/"]) assert.equal(addressOf(bad, feed), feed);
  assert.equal(addressOf("https://www.instagram.com/p/BQ0eAlwhDrw/", "https://a.test/"), "https://a.test/");
});

test("parts asked for by address are left out", () => {
  assert.ok(isPart("https://scontent.cdninstagram.com/o1/v/x.mp4?efg=1&bytestart=0&byteend=900"));
  assert.ok(!isPart("https://scontent.cdninstagram.com/o1/v/x.mp4?efg=1"));
});

test("add-ons stay in the browser", () => {
  const is = (url, h) => isDownload(url, h, [...DEFAULT_ENDINGS, "XPI"]);
  assert.ok(!is("https://a.test/a.xpi", type("application/x-xpinstall", { "content-disposition": "attachment; filename=a.xpi" })));
  assert.ok(!is("https://a.test/a.xpi?x=1", type("application/octet-stream")));
  assert.ok(!is("https://a.test/get", type("application/octet-stream", { "content-disposition": 'attachment; filename="a.xpi"' })));
  assert.ok(is("https://a.test/xpi.zip", type("application/zip")));
  assert.ok(isAddon("https://a.test/get", {}, "C:\\got\\a.XPI") && !isAddon("https://a.test/get", {}));
});

test("pictures on X are taken whole", () => {
  assert.ok(isPhoto("https://x.com/a/status/12/photo/1") && isPhoto("https://twitter.com/a/status/12/photo/2"));
  for (const no of ["https://x.com/a/status/12", "https://x.com/a/status/12/video/1", "https://a.test/a/status/12/photo/1", "about:blank"]) assert.ok(!isPhoto(no), no);
  assert.equal(wholePicture("https://pbs.twimg.com/media/Ab_1?format=jpg&name=small"), "https://pbs.twimg.com/media/Ab_1?format=jpg&name=orig");
  assert.equal(wholePicture("https://pbs.twimg.com/media/Ab_1.png:large"), "https://pbs.twimg.com/media/Ab_1.png?name=orig");
  for (const same of ["https://pbs.twimg.com/media/Ab_1?format=webp&name=small", "https://pbs.twimg.com/profile_images/1/a_400x400.jpg", "https://a.test/media/a.jpg", "", undefined]) assert.equal(wholePicture(same), same);
});
