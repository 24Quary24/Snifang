// Sites that show many people's videos on one page. There the address of the page says nothing about
// a video, so this finds the address of the post it belongs to. Used by the page and the background.
(() => {
  const WATCHED = /^\/(reel\/\d+|watch\/?$|watch\/live|share\/[vr]\/|permalink\.php|story\.php|plugins\/video\.php|groups\/[^/]+\/(permalink|posts)\/\d+|[^/]+\/(videos|posts)\/.)/;
  const id = (pattern, make) => (u) => { const m = pattern.exec(u.pathname); return m && make(...m.slice(1)); };

  /** The code of an Instagram post as the page itself keeps it. Reels have no link, and the page's address may still name the one before. */
  function kept(video) {
    try {
      if (video.wrappedJSObject) return walk(video.wrappedJSObject);
    } catch { return null; }
    // Chromium: peek.js, which runs as part of the page, answers at once.
    let code = null;
    const hear = (e) => { if (typeof e.detail === "string" && /^[\w-]{5,40}$/.test(e.detail)) code = e.detail; };
    video.addEventListener("snifang-code", hear);
    video.dispatchEvent(new CustomEvent("snifang-ask", { bubbles: true }));
    video.removeEventListener("snifang-code", hear);
    return code;
  }

  function walk(video) { // the same as in peek.js
    // The player is a piece of its own, so the post is found further up. Past a second video it may be another one's.
    for (let e = video; e && e.querySelectorAll("video").length < 2; e = e.parentElement) {
      const key = Object.keys(e).find((k) => k.startsWith("__reactFiber$"));
      for (let f = key && e[key], n = 0; f && n < 200; f = f.return, n++) {
        for (const p of Object.values(f.memoizedProps || {})) if (p && typeof p === "object" && typeof p.code === "string" && /^[\w-]{5,40}$/.test(p.code)) return p.code;
      }
    }
    return null;
  }

  // For each site: how to read a post's address, and what an element around a video may tell.
  const SITES = {
    "instagram.com": {
      post: (u) => id(/^\/stories\/([^/]+)\/(\d+)/, (who, n) => `https://www.instagram.com/stories/${who}/${n}/`)(u)
        || id(/^\/(?:[^/]+\/)?(?:p|tv|reels?)\/(?!audio(?:\/|$))([\w-]{5,})/, (code) => `https://www.instagram.com/p/${code}/`)(u),
      inside(video) { const code = kept(video); return code && `https://www.instagram.com/p/${code}/`; },
    },
    "facebook.com": {
      post(u) {
        if (!WATCHED.test(u.pathname) || (/^\/watch/.test(u.pathname) && !u.searchParams.get("v"))) return null;
        const keep = new URL("https://www.facebook.com" + u.pathname);
        for (const k of ["v", "story_fbid", "id", "href"]) if (u.searchParams.get(k)) keep.searchParams.set(k, u.searchParams.get(k));
        return keep.href;
      },
      tells: (e) => /^\d+$/.test(e.dataset.videoId || "") && "https://www.facebook.com/watch/?v=" + e.dataset.videoId,
    },
    "tiktok.com": {
      post: (u) => id(/^\/(@[^/]*)\/video\/(\d+)/, (who, n) => `https://www.tiktok.com/${who.length > 1 ? who : "@_"}/video/${n}`)(u)
        || id(/^\/(?:embed|player)\/(?:v\d\/)?(\d+)/, (n) => `https://www.tiktok.com/@_/video/${n}`)(u)
        || id(/^\/(@[^/]+)\/live/, (who) => `https://www.tiktok.com/${who}/live`)(u),
      tells(e) { const m = /^xgwrapper-\d+-(\d{10,})$/.exec(e.id); return m && `https://www.tiktok.com/@_/video/${m[1]}`; },
    },
    "x.com": {
      post: (u) => id(/^\/([^/]+)\/status\/(\d+)/, (who, n) => `https://x.com/${who}/status/${n}`)(u)
        || id(/^\/i\/(broadcasts|spaces)\/(\w+)/, (kind, n) => `https://x.com/i/${kind}/${n}`)(u)
        || (/^\/embed\/Tweet/.test(u.pathname) && /^\d+$/.test(u.searchParams.get("id") || "") ? "https://x.com/i/status/" + u.searchParams.get("id") : null),
    },
    "reddit.com": {
      post: id(/^(\/(?:r|user)\/[^/]+\/comments\/\w+)/, (path) => "https://www.reddit.com" + path + "/"),
      tells: (e) => e.localName === "shreddit-post" && postIn(new URL(e.getAttribute("permalink") || "/", "https://www.reddit.com").href),
    },
  };
  const ALIAS = { "twitter.com": "x.com", "redditmedia.com": "reddit.com" };
  const BOX = "article, [role=article], [aria-posinset]";

  function parse(url) {
    try { const u = new URL(url); return /^https?:$/.test(u.protocol) ? u : null; } catch { return null; }
  }

  /** The site's name if it is one of these, or null. */
  function siteOf(url) {
    const u = parse(url);
    if (!u) return null;
    const host = u.hostname.split(".").slice(-2).join(".");
    const name = ALIAS[host] || host;
    return Object.hasOwn(SITES, name) ? name : null;
  }

  /** The plain address of the post an address leads to, or null. */
  function postIn(url) {
    const site = siteOf(url);
    return (site && SITES[site].post(parse(url))) || null;
  }

  /** The same, for an address made by find(): it may also say which video of the post is meant. */
  function chosen(url) {
    const post = postIn(url);
    const n = post && siteOf(post) === "instagram.com" ? Number(parse(url).searchParams.get("img_index")) : 0;
    return n >= 1 && n <= 50 && Number.isInteger(n) ? `${post}?img_index=${n}` : post;
  }

  const above = (e) => e.parentElement || (e.getRootNode() instanceof ShadowRoot ? e.getRootNode().host : null);

  /** The one post that the links in a box lead to. With several, the one with the date is the post itself. */
  function linked(box) {
    const all = new Set();
    let dated = null;
    for (const a of box.querySelectorAll("a[href]")) {
      const post = postIn(a.href);
      if (!post) continue;
      all.add(post);
      if (!dated && a.querySelector("time")) dated = post;
    }
    return { count: all.size, post: all.size === 1 ? [...all][0] : dated };
  }

  /** Which slide of a post a video is, counted from 1. Instagram shifts each one by its place. */
  function slide(video) {
    const li = video.closest("li");
    const wide = li ? li.getBoundingClientRect().width : 0;
    const moved = /translateX\((-?[\d.]+)px\)/.exec(li?.style.transform || "");
    return moved && wide > 100 && li.parentElement.children.length > 1 ? Math.round(Math.abs(Number(moved[1])) / wide) + 1 : 0;
  }

  function around(video, page) {
    const { tells, inside } = SITES[siteOf(page)];
    const address = postIn(page);
    const known = inside && !/\/stories\//.test(address) ? inside(video) : null;
    const own = known || address;
    for (let e = video; e; e = above(e)) {
      const told = (tells && tells(e)) || (e.localName === "a" && postIn(e.href));
      if (told) return told;
      if (e.matches(BOX)) return linked(e).post || own;
    }
    if (own) return own;
    for (let e = above(video); e; e = above(e)) {
      // Past another post's video, a link may belong to that one.
      if (!video.closest("li") && e.querySelectorAll("video").length > 1) return null;
      const { count, post } = linked(e);
      if (count) return post;
    }
    return null;
  }

  /** The address of the post a video belongs to, or null if the page does not tell. */
  function find(video, page) {
    const site = siteOf(page);
    const post = site && around(video, page);
    const n = post && site === "instagram.com" ? slide(video) : 0;
    return n ? `${post}?img_index=${n}` : post || null;
  }

  globalThis.snifangPosts = { siteOf, postIn, chosen, find };
})();
