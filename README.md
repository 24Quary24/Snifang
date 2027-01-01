<p align="center"><img src="assets/icon.png" width="128" alt="Snifang icon"></p>
<h1 align="center">Snifang</h1>
<p align="center">A fast download manager for Windows that finds the video and audio pages try to hide.<br>Written in <a href="https://github.com/anomalyco/blood">Blood</a>, with an extension for Zen.</p>

<p align="center"><img src="assets/downloads.png" width="720" alt="The Snifang window with four downloads"></p>

> **Early version.** It passes its tests, but it is new and Blood itself is still pre-alpha. Expect rough edges.

## What it does

- **Downloads in parts.** Up to 32 connections per file. Each part is written straight to its final place, so there is no joining step at the end.
- **Keeps going.** It survives dropped connections, busy servers and crashes, and resumes where it stopped. If the file changed on the server, it starts again instead of mixing two versions.
- **Finds hidden media.** The extension reads the first bytes of what a page loads, so a playlist named `.txt` or `.png` is still recognised. It can also clean videos that have pictures glued between their pieces.
- **Downloads videos in the quality you pick.** An icon appears on players, including YouTube. It lists the qualities with codec, bitrate and size. Drag it where you like, and each site remembers its place. It hides in fullscreen.
- **Shows what is going on.** Each download gets a small window with progress, speed and time left. **Details** shows every connection and which parts of the file have arrived.
- **Takes over downloads from Zen.** It sends the same cookies and headers Zen uses, so file hosts you are logged in to work. Before taking over, it checks that it can get the file. If it can't, Zen carries on with the download.
- **Stays out of the way.** It runs at low priority, including video joining and unpacking.

Settings include the main color, the save folder, sorting by type, automatic unpacking, connections, simultaneous downloads, a speed limit, video quality, HTTP and SOCKS5 proxies, and site logins.

<p align="center"><img src="assets/progress.png" width="480" alt="The download window with every connection"></p>

<p align="center"><img src="assets/settings.png" width="720" alt="The settings screen"></p>

## Install

You need 64-bit Windows 11, [Zen](https://zen-browser.app), and [yt-dlp](https://github.com/yt-dlp/yt-dlp) and [ffmpeg](https://ffmpeg.org) on your `PATH` for videos. If Windows says `VCRUNTIME140.dll` is missing, install Microsoft's [Visual C++ runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe).

1. [Build](#build) Snifang. This creates `dist\snifang.exe` and `dist\snifang.xpi`.
2. Put `snifang.exe` where you want to keep it, and start it. A short setup lets you pick a color and folder. If you move the file later, start it once from the new place.
3. The extension is not signed by Mozilla yet, so Zen has to be told to accept it. Open `about:config` and set `xpinstall.signatures.required` to `false`. This lets Zen install any unsigned extension, so only install ones you trust.
4. Open `about:addons`, click the gear, choose **Install Add-on From File** and pick `snifang.xpi`. The app shows a green **Browser connected** by itself.

## Use

- Click a download in Zen and it appears in Snifang.
- On a video, click the icon on the player and pick a quality.
- For anything else that plays, click the Snifang icon to see what was found.
- Right-click a link, a player or a page to send it to Snifang.
- The extension's settings hold the list of file endings and the sites it should leave alone.

## Limits

- DRM-protected video, such as Netflix or Spotify, can't be downloaded.
- Hosts that allow one connection or limit speed are downloaded within those limits.
- Links that work only once stay with Zen, because Zen has already used them.

## Privacy

Snifang has no tracking and no server of its own. Zen talks to it directly, without opening a network port. Cookies and passwords are encrypted on disk with your Windows account, and cookies are deleted when a download finishes. Unless you choose a proxy yourself, nothing goes through one except what Windows is set to use.

## Build

Needs [Blood 0.0.29](https://github.com/anomalyco/blood/releases/tag/v0.0.29), LLVM, the Windows SDK and Python.

```
blood build dm.main -o build/snifang.exe
python scripts/pack.py
```

Tests:

```
blood test
node --test tests/classify.test.mjs
python -I tests/e2e.py build/snifang.exe
python -I tests/zen.py build/snifang.exe dist/snifang.xpi
```

The last one runs a hidden copy of Zen with a temporary profile. `python scripts/icon.py` redraws the icon and needs Pillow.

## Made by

[24Quary24](https://github.com/24Quary24), with [Claude](https://claude.com/claude-code).
