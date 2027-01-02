// Decides what a response really is. Pure, so it can be tested with Node.
// Addresses and types can lie, so the first bytes have the last word.

import "./posts.js";
const { chosen, postIn, siteOf } = globalThis.snifangPosts;

export const DEFAULT_ENDINGS = ("3GP 7Z AAC ACE AIF AIFF APK APPX APPXBUNDLE ARJ ASF AVI BIN BZ2 CAB CBR CBZ DEB DMG EPUB EXE FLAC FLV GZ GZIP " +
  "IMG ISO JAR LZH LZMA M4A M4B M4V MKA MKV MOV MP3 MP4 MPA MPE MPEG MPG MSI MSIX MSU OGA OGG OGV OPUS PKG PLJ PPS PPT PPTX QT " +
  "R0* R1* RA RAR RM RMVB RPM SEA SIT SITX TAR TBZ2 TGZ TIF TIFF TORRENT TXZ VHD VHDX WAV WEBM WMA WMV XAPK XZ Z ZIP ZIPX ZST").split(" ");

const VIDEO = ["mp4", "webm", "mkv", "mov", "avi", "flv", "m4v", "wmv", "3gp", "mpg", "mpeg", "ogv", "asf", "rmvb"];
const AUDIO = ["mp3", "m4a", "aac", "ogg", "oga", "opus", "flac", "wav", "wma", "mka", "aif", "aiff"];
const STREAM_TYPES = ["application/vnd.apple.mpegurl", "application/x-mpegurl", "audio/mpegurl", "audio/x-mpegurl", "application/mpegurl", "application/dash+xml"];
const PIECES = ["ts", "m4s", "cmfv", "cmfa", "m2ts"];
const SMALLEST_MEDIA = 100 * 1024;

export function headerMap(list) {
  const out = {};
  for (const h of list || []) out[h.name.toLowerCase()] = h.value || "";
  return out;
}

export function extensionOf(url) {
  try {
    const last = new URL(url).pathname.split("/").pop();
    const dot = last.lastIndexOf(".");
    return dot < 0 ? "" : last.slice(dot + 1).toLowerCase();
  } catch {
    return "";
  }
}

// yt-dlp knows these sites, so their page beats anything seen on the network.
const KNOWN_SITES = ["youtube.com", "youtube-nocookie.com", "twitch.tv", "vimeo.com", "dailymotion.com", "bilibili.com", "soundcloud.com"];
const on = (host, sites) => sites.some((s) => host === s || host.endsWith("." + s));

/** What a playing video's page is good for: "known", "maybe", "feed" for a page of many posts, or null for previews that are no video page. */
export function pageKind(url) {
  let u;
  try { u = new URL(url); } catch { return null; }
  if (!/^https?:$/.test(u.protocol)) return null;
  if (isYouTube(url)) return /^\/(watch|shorts\/|live\/|embed\/)/.test(u.pathname) ? "known" : null;
  if (siteOf(url)) return postIn(url) ? "known" : "feed";
  return on(u.hostname, KNOWN_SITES) ? "known" : "maybe";
}

/** The address of the video a player shows: its post if the page found one on the same site, else the page. */
export function addressOf(post, page) {
  const at = siteOf(page);
  return (at && siteOf(post) === at && chosen(post)) || page;
}

/** Whether pages of this site hold many players, each with its own post. */
export const manyPosts = (url) => !!siteOf(url);

/** Instagram and Facebook ask for a file in parts by address. Each part alone is useless. */
export function isPart(url) {
  const q = new URL(url).searchParams;
  return q.has("bytestart") && q.has("byteend");
}

export const NO_POST = "open this post on its own page, then try again";

export function isYouTube(url) {
  return on(new URL(url).hostname, ["youtube.com", "youtube-nocookie.com"]);
}

const typeOf = (headers) => (headers["content-type"] || "").split(";")[0].trim().toLowerCase();

/** The full size, including when only a range was sent. 0 means unknown. */
export function sizeOf(headers) {
  const range = /\/(\d+)\s*$/.exec(headers["content-range"] || "");
  if (range) return Number(range[1]);
  // A compressed length is not the size of the file.
  return headers["content-encoding"] ? 0 : Number(headers["content-length"]) || 0;
}

/** What the address and headers claim: "stream", "video", "audio", "piece" or null. */
export function classify(url, headers) {
  if (!/^https?:/i.test(url)) return null;
  const type = typeOf(headers);
  const ext = extensionOf(url);
  if (STREAM_TYPES.includes(type) || ext === "m3u8" || ext === "mpd") return "stream";
  if (PIECES.includes(ext) || type === "video/mp2t" || type === "video/iso.segment") return "piece";
  for (const [kind, list] of [["video", VIDEO], ["audio", AUDIO]]) {
    if (type.startsWith(kind + "/") || (list.includes(ext) && !type.startsWith("text/html"))) {
      const size = sizeOf(headers);
      return size && size < SMALLEST_MEDIA ? null : kind;
    }
  }
  return null;
}

/** Whether the body is worth a look: anything a player script could load. */
export function shouldPeek(requestType, headers, requestRange) {
  if (!["xmlhttprequest", "media", "other", "object", "object_subrequest", "image", "sub_frame"].includes(requestType)) return false;
  // A later piece of a file does not start with its signature.
  if (requestRange && !/^bytes=0-/i.test(requestRange)) return false;
  const type = typeOf(headers);
  if (requestType === "sub_frame") return !/html/.test(type);
  return !/^(text\/(html|css)|font\/|application\/(wasm|font))/.test(type);
}

const ascii = (b, at, s) => b.length >= at + s.length && [...s].every((c, i) => b[at + i] === c.charCodeAt(0));

function textStart(b) {
  let s = "";
  for (let i = 0; i < Math.min(b.length, 2048); i++) s += String.fromCharCode(b[i]);
  return s.replace(/^(\xef\xbb\xbf|\s)+/, "");
}

const isTs = (b, at) => b[at] === 0x47 && b.length > at + 376 && b[at + 188] === 0x47 && b[at + 376] === 0x47;

/** What the first bytes say: "stream", "video", "audio", "piece", "other", or null for no opinion. */
export function sniff(b) {
  const text = textStart(b);
  if (text.startsWith("#EXTM3U")) return "stream";
  if (/^(<\?xml[^>]*>\s*)?(<!--[\s\S]*?-->\s*)*<MPD[\s>]/.test(text)) return "stream";
  if (isTs(b, 0)) return "piece";
  const png = ascii(b, 1, "PNG");
  if (png || ascii(b, 0, "GIF8") || (b[0] === 0xff && b[1] === 0xd8)) {
    // Some sites put a tiny picture in front of each video piece.
    for (let at = 8; at < Math.min(b.length - 376, 4096); at++) if (isTs(b, at)) return "piece";
    return "other";
  }
  if (ascii(b, 4, "styp") || ascii(b, 4, "moof") || ascii(b, 4, "sidx")) return "piece";
  if (ascii(b, 4, "ftyp")) return ascii(b, 8, "M4A") || ascii(b, 8, "M4B") ? "audio" : /^(avif|heic|heix|mif1)/.test(text.slice(8)) ? "other" : "video";
  if (b[0] === 0x1a && b[1] === 0x45 && b[2] === 0xdf && b[3] === 0xa3) return "video";
  if (ascii(b, 0, "FLV\x01") || (ascii(b, 0, "RIFF") && ascii(b, 8, "AVI "))) return "video";
  if (ascii(b, 0, "ID3") || ascii(b, 0, "fLaC") || ascii(b, 0, "OggS") || (ascii(b, 0, "RIFF") && ascii(b, 8, "WAVE"))) return "audio";
  return null;
}

/** Combines both opinions. Real contents win over names and types. */
export function decide(claim, found, size) {
  const kind = found || claim;
  if (kind === "stream") return kind;
  if (kind !== "video" && kind !== "audio") return null;
  return size && size < SMALLEST_MEDIA ? null : kind;
}

/** Whether `ext` is in a list such as ["zip", "r0*"]. */
export function listed(ext, endings) {
  ext = ext.toLowerCase();
  return !!ext && endings.some((e) => {
    e = e.toLowerCase();
    return e.endsWith("*") ? ext.length <= e.length && ext.startsWith(e.slice(0, -1)) : ext === e;
  });
}

/** The browser installs add-ons itself, and cannot once they are in a folder. */
export function isAddon(url, headers, name = "") {
  return typeOf(headers) === "application/x-xpinstall" || extensionOf(url) === "xpi" || /\.xpi$/i.test(name);
}

/** Whether an address shows a picture of a post on X. There is nothing to download but the picture. */
export function isPhoto(url) {
  return siteOf(url) === "x.com" && /\/status\/\d+\/photo\/\d+/.test(new URL(url).pathname);
}

/** X shows its pictures smaller than they are. This is the address of the whole one. */
export function wholePicture(url) {
  let u;
  try { u = new URL(url); } catch { return url; }
  if (u.hostname !== "pbs.twimg.com" || !u.pathname.startsWith("/media/")) return url;
  u.pathname = u.pathname.replace(/:\w+$/, "");
  if (/^(jpg|png)$/.test(u.searchParams.get("format") || extensionOf(u.href))) u.searchParams.set("name", "orig");
  return u.href;
}

const SHOWN_IN_BROWSER = /^(text\/|image\/|application\/(xhtml|json|javascript|xml|pdf)|multipart\/|video\/|audio\/)/;

/** Whether opening this address would have started a browser download. */
export function isDownload(url, headers, endings) {
  const type = typeOf(headers);
  const disposition = headers["content-disposition"] || "";
  const name = /filename\*?\s*=\s*(?:utf-8'[^']*')?"?([^";]+)/i.exec(disposition);
  const ext = name && name[1].includes(".") ? name[1].trim().split(".").pop() : extensionOf(url);
  if (isAddon(url, headers, name ? name[1].trim() : "")) return false;
  if (/^\s*attachment/i.test(disposition)) return true;
  if (/html/.test(type)) return false;
  if (listed(ext, endings)) return true;
  return !!type && !SHOWN_IN_BROWSER.test(type);
}

/** Players fetch one file in many ranges; those count as the same item. */
export function itemKey(url) {
  const x = new URL(url);
  for (const k of ["range", "bytestart", "byteend", "rn", "rbuf"]) x.searchParams.delete(k);
  return x.href;
}

const USUAL = [2160, 1440, 1080, 720, 480];
const CODECS = [[/^av01/, "AV1"], [/^vp0?9/, "VP9"], [/^(hev|hvc)/, "H.265"], [/^(vp0?8)/, "VP8"], [/^avc/, "H.264"]];
const NAMES = { 4320: "8K", 2160: "4K", 1440: "2K", 1080: "Full HD", 720: "HD" };

/** The qualities to offer: one line per resolution, described by the version yt-dlp would take. */
export function choicesOf(formats, duration) {
  const best = new Map();
  for (const f of Array.isArray(formats) ? formats : []) {
    if (!f || f.vcodec === "none" || !(f.height > 0)) continue;
    // Upright videos are named by their width, as sites and yt-dlp do.
    const res = f.width > 0 ? Math.min(f.width, f.height) : f.height;
    const codec = CODECS.findIndex(([test]) => test.test(f.vcodec || ""));
    const rank = [codec < 0 ? CODECS.length : codec, -(f.tbr || 0)];
    const old = best.get(res);
    if (!old || rank[0] < old.rank[0] || (rank[0] === old.rank[0] && rank[1] < old.rank[1])) best.set(res, { f, rank, codec });
  }
  // Some sites do not tell. yt-dlp then takes the closest one that exists.
  if (!best.size) return USUAL.map((h) => ({ value: String(h), label: h + "p " + (NAMES[h] || ""), detail: "or the closest" }));
  return [...best].sort((a, b) => b[0] - a[0]).filter(([res]) => res >= 100).map(([res, { f, codec }]) => {
    const bytes = f.filesize || f.filesize_approx || (f.tbr && duration ? (f.tbr * 1000 / 8) * duration : 0);
    const size = bytes >= 1e9 ? (bytes / 2 ** 30).toFixed(1) + " GB" : bytes ? Math.max(1, Math.round(bytes / 2 ** 20)) + " MB" : "";
    return { value: String(res), label: (res + "p " + (NAMES[res] || "")).trim(), detail: [codec < 0 ? "" : CODECS[codec][1], f.tbr ? Math.round(f.tbr) + " kbps" : "", size].filter(Boolean).join(" · ") };
  });
}
