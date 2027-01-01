<p align="center"><img src="assets/icon.png" width="128" alt="Snifang icon"></p>
<h1 align="center">Snifang</h1>
<p align="center">A fast, modern download manager for Windows that also finds the video and audio pages try to hide, and downloads torrents.<br>Written in <a href="https://github.com/anomalyco/blood">Blood</a>, with extensions for Firefox and Chromium browsers.</p>

<p align="center">
  <a href="https://www.firefox.com"><img src="https://img.shields.io/badge/Firefox-FF7139?style=flat-square&logo=firefoxbrowser&logoColor=white" alt="Works with Firefox"></a>
  <a href="#install"><img src="https://img.shields.io/badge/Chrome,_Edge_%26_Brave-4285F4?style=flat-square&logo=googlechrome&logoColor=white" alt="Works with Chrome, Edge and Brave"></a>
  <a href="#install"><img src="https://img.shields.io/badge/Windows_10_%26_11-64--bit-0078D4?style=flat-square" alt="64-bit Windows 10 and 11"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-7C3AED?style=flat-square" alt="MIT license"></a>
</p>

<p align="center">
  <a href="https://ko-fi.com/24quary24"><img src="https://img.shields.io/badge/Support_on_Ko--fi-FF5E5B?style=for-the-badge&logo=kofi&logoColor=white" alt="Support Snifang on Ko-fi"></a>
  <a href="https://buymeacoffee.com/quary"><img src="https://img.shields.io/badge/Buy_me_a_coffee-FFDD00?style=for-the-badge&logo=buymeacoffee&logoColor=black" alt="Buy me a coffee"></a>
</p>

<p align="center"><img src="assets/downloads.png" width="760" alt="The Snifang window with five downloads"></p>

> **Early version.** It passes its tests, but it is new and Blood itself is still pre-alpha. Expect rough edges.

**[Features](#features) · [Install](#install) · [Use](#use) · [Settings](#settings) · [Problems](#problems) · [Limits](#limits) · [Privacy](#privacy) · [Build](#build)**

## Features

### Downloading
- **Up to 64 connections per file.** 16 is the default and suits most sites; some refuse more. Each part is written straight to its final place, so there is no slow joining step at the end.
- **Keeps going.** Pause a download and go on with it days later. It survives dropped connections, busy servers, crashes and power cuts, and resumes where it stopped. If the app itself crashes, it starts again in the tray. If the file changed on the server, it starts again instead of mixing two versions.
- **Stays out of the way.** Downloading, video joining and unpacking all run at low priority.

### Videos and hidden media
- **A button on every player**, including YouTube. It lists the qualities, with codec, bitrate and size when the site gives them. Drag it where you like, and each site remembers its place. Two sliders set its size and how round it is. It hides in fullscreen.
- **Brings what videos need.** Snifang installs [yt-dlp](https://github.com/yt-dlp/yt-dlp), [ffmpeg](https://ffmpeg.org) and [Deno](https://deno.com) by itself, verifies their checksums and keeps its copies up to date. Video sites change often, so it looks for a new yt-dlp every six hours.
- **Finds disguised media.** The extension reads the first bytes of what a page loads, so a video playlist named `.txt` or `.png` is still recognised. It also cleans videos that have pictures glued between their pieces.

<p align="center"><img src="assets/player.png" width="400" alt="The button on a video with its list of qualities"></p>

### Torrents
- **Magnet links and `.torrent` files**, in the same list as everything else. Paste them, open them, or let Snifang handle them in every browser with one button under **Settings > Torrents**. Nothing else to install.
- **Pick the files** before it starts, or later with **Files** in the small window.
- **See who is there.** The list and the small window show how many seeders and leechers you are connected to, and **Details** how many there are altogether.
- **You decide what you give back.** Torrents upload while they download. By default that stops when the download is finished. Snifang can also go on until you have given back as much as you got, twice that, or for as long as you like.
- **Goes through your proxy**, and can be tied to one network adapter, such as the one of your VPN. If that is gone, torrents wait instead of using another.

<p align="center"><img src="assets/torrent.png" width="420" alt="Choosing the files of a torrent"></p>

### With your browser
- **Takes over downloads** from Firefox, Zen, Chrome, Edge, Brave and others based on them, using the same cookies and headers, so file hosts you are signed in to work. It first checks that it can get the file. If it can't, the browser carries on with the download.
- **Connects by itself.** The app shows a green **Browser connected** when the extension is there.

### The app
- **A small window for each download** with progress, speed and time left. It has the full link with a **Copy** button. **Details** shows where the file is saved, when it started, how long it took, every connection and which parts have arrived. The ⓘ button in the list opens the same. It comes to the front without taking the keyboard, and the main window stays out of the way.
- **Sleep or shut down when done.** Press **When done** in the small window or the sidebar. You get a minute to cancel, and a new download stops the countdown.
- **Lives in the tray.** When you close the window, Snifang asks whether to keep running next to the clock. It can also start with Windows, so no download is missed.
- **Removing asks first.** Take a download off the list only, or move its file to the Recycle Bin too. Snifang can remember your choice.
- **Speed test.** Measures your connection with 8 connections at once, the way downloads use it, and says how long a 10 GB file would take.
- **Updates itself.** It looks for a new version every hour and installs it with one click. The file's checksum is verified first.

<p align="center"><img src="assets/progress.png" width="420" alt="The download window with every connection"></p>

## Install

You need:
- 64-bit Windows 10 (version 1803, build 17134 or later) or Windows 11. Older 64-bit processors are fine
- one of these browsers:
  - [Firefox](https://www.firefox.com) 140 or newer, or one based on it. Tested with Firefox 161 and [Zen](https://zen-browser.app)
  - Chrome, Edge, Brave or another Chromium browser, version 120 or newer. Opera and Vivaldi should work too, but are not tested

For videos, Snifang downloads yt-dlp, ffmpeg and Deno at the first start, about 100 MB together. They take up about 330 MB. If you already have ffmpeg, Deno or Node.js on your `PATH`, it uses yours instead of downloading its own.

**The app**

Get it from the [latest release](https://github.com/24Quary24/Snifang/releases/latest), either way:
- **Installer:** run `snifang-setup.exe`. It needs no administrator, adds Snifang to the Start menu and can be uninstalled in Windows' settings.
- **Portable:** put `snifang.exe` and `snifang.xpi` in a folder where they can stay, and start `snifang.exe`. You can add it to the Start menu in the first setup, or later under **Settings > General**.

> **The app is not signed, so Windows may warn you.** A certificate for signing Windows programs costs money every year, and Snifang is free and makes none. Without one, Windows says "Windows protected your PC" and shows an unknown publisher. To start it anyway, click **More info** and then **Run anyway**. If Smart App Control is on in Windows 11, it may block the app without that choice.
>
> You don't have to take my word for it: all the code is here, and you can [build the app yourself](#build). To check that your download is the file from the release, compare the result of `Get-FileHash snifang-setup.exe` in PowerShell with the SHA-256 shown next to it on the release page.

Both keep themselves up to date. A short setup lets you pick a color and a folder.

**The extension for Firefox browsers**

It is signed by Mozilla, so it installs in Firefox and browsers based on it.
1. Open `about:addons`, click the gear, choose **Install Add-on From File** and pick `snifang.xpi`. The setup in the app has a button that shows the file.
2. Confirm. The app shows a green **Browser connected** by itself.

Snifang is also on its way to [Mozilla's add-on catalog](https://addons.mozilla.org/en-US/firefox/addon/snifang/). It is waiting for approval, so that page may not be available yet. Until then, use the file above.

**The extension for Chrome, Edge, Brave and other Chromium browsers**

The app brings it along.
1. In the app, click **Add to your browser** (or **Browser connected**) and then **Show the extension folder**.
2. Open `chrome://extensions` and turn on **Developer mode**.
3. Drag the `chrome-extension` folder onto that page and leave the folder where it is.

When the app updates, it updates that folder and the browser loads the new version by itself.

If you move the app later, start it once from its new place.

## Use

| To download | Do this |
|---|---|
| A file | Click it in your browser as usual |
| A video | Click the button on the player and pick a quality |
| Anything else that plays | Click the Snifang icon in the toolbar to see what was found |
| A link, player or page | Right-click it and send it to Snifang |
| A torrent | Paste the magnet link at the top of the app, or click it after pressing **Set up** under **Settings > Torrents** |
| A copied link | Paste it at the top of the app. Use **Video page** for a page with a video |

## Settings

| | |
|---|---|
| **General** | Start with Windows; ask, go to the tray or quit when the window closes; small windows and the popup; shortcuts in the Start menu and on the desktop |
| **Look** | Main color, the Ko-fi button |
| **Files** | Folder, sorting by type, unpacking archives, what removing a download does |
| **Downloads** | Connections, simultaneous downloads, speed limit, tries |
| **Videos** | Quality; install or update yt-dlp, ffmpeg and Deno, automatically or with a button |
| **Torrents** | Magnet links, choosing files, how long to share, upload limit, number of people, port, ways to find people, encryption, network adapter |
| **Network** | Proxy: Windows' own, none, HTTP or SOCKS5, with a password. Names and passwords for sites that ask for them |
| **Updates** | Hourly check, automatic installation |

The extension has its own settings for the sites it leaves alone, the button on videos with its size and shape, and, in Firefox, the file endings it takes over.

<p align="center"><img src="assets/settings.png" width="760" alt="The settings screen"></p>

## Problems

- **"Windows protected your PC":** the app is [not signed](#install). Click **More info** and then **Run anyway**.
- **`VCRUNTIME140.dll` is missing:** use the installer, which brings it, or install Microsoft's [Visual C++ runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe).
- **"Extension … is ready":** the one in your browser is older than the app. Browsers usually update it by themselves within about a day, and Snifang shows a notification when that happened. To do it now in Firefox, install the `snifang.xpi` that is next to the app. In Chromium browsers, press the reload arrow on Snifang at `chrome://extensions`.
- **"Browser not connected":** the browser is closed, or the extension is turned off.
- **No button on a video:** reload the page. Tabs that were open before the extension was installed don't have it.
- **A video site stopped working:** open **Settings > Videos** and press **Update now** next to yt-dlp. Sites change often.

- **Windows asks about `snifang-torrent.exe`:** that is the part of Snifang that downloads torrents. Allowing it lets others connect to you, which can be faster. Torrents work without it too.
- **A torrent finds nobody:** it may have no one left who shares it. Under **Settings > Torrents**, check that **Find people without a tracker** is on. An HTTP proxy can't carry that part; SOCKS5 can.

## Limits

- DRM-protected video, such as Netflix or Spotify, can't be downloaded.
- Hosts that allow one connection or limit speed are downloaded within those limits.
- Chromium browsers show extensions less than Firefox does. Snifang sees what a page's own code loads there, but not what is loaded as a picture or by a background script of the page. A video or music file you open directly plays in the browser; use the button on it to download it.
- Links that work only once stay with the browser, because it has already used them.
- Only download what you are allowed to.

## Privacy

Snifang has no tracking and no server of its own.
- The extension hands links, page addresses, cookies and request headers to the app, because downloads need them. In Chromium browsers it looks at the start of what a page loads, to recognise media, and keeps none of it. Firefox lists this as "authentication information", "browsing activity" and "website content" when you install it. Nothing goes to the makers of Snifang.
- The browser talks to the app directly, without opening a network port.
- Cookies and passwords are encrypted on disk with your Windows account. Cookies are deleted when a download finishes.
- The update check asks GitHub for the newest version and sends nothing about you beyond a normal web request. You can turn it off, and the same goes for yt-dlp, ffmpeg and Deno, which also come from GitHub. The browser also checks GitHub for new versions of the extension.
- **Torrents are not private.** Everyone in a torrent can see the others' IP addresses, and with "Find people without a tracker" on, your computer also answers questions from strangers' torrent programs. Snifang says so before your first torrent, and connects to nobody until you have one.
- The speed test downloads test data from Cloudflare, and only when you start it.

## Build

Needs [Blood 0.0.29](https://github.com/anomalyco/blood/releases/tag/v0.0.29), LLVM 19 or newer, the Windows SDK and Python. In Git Bash:

```
export BLOOD_CPU=x86-64
python scripts/torrent.py
blood build dm.main -o build/snifang.exe
python scripts/pack.py
```

The first line makes the app run on older processors too. The second builds the part that downloads torrents. It needs Visual Studio 2022 with C++, CMake and Ninja, and takes about 15 minutes the first time, because it builds libtorrent, Boost and OpenSSL. `pack.py` refuses a build without either.

This puts `snifang.exe`, `snifang.xpi` and `updates.json` in `dist`. [Inno Setup 6](https://jrsoftware.org/isinfo.php) then makes `dist/snifang-setup.exe` from them; the first lines of `scripts/setup.iss` show the command. An extension you packed yourself is not signed, so normal Firefox only loads it from `about:debugging` until it closes.

**Tests**

```
blood test
node --test tests/classify.test.mjs
python -I tests/e2e.py build/snifang.exe
python -I tests/zen.py build/snifang.exe dist/snifang.xpi
python -I tests/chromium.py build/snifang.exe
python tests/torrent.py build/snifang.exe
```

`torrent.py` brings its own torrents and people to share them, all on this computer. `tests/links_test.c` checks the setup of magnet links in a registry key of its own.

The `zen.py` test runs a hidden copy of Zen with a temporary profile. Add `--firefox` and pass `extension` instead of the `.xpi` to use Firefox, or add `--youtube` to try a real YouTube video. `chromium.py` does the same with Chrome, or with the browser whose `.exe` you name. With `--store` it tests the edition for the Chrome Web Store.

**Releasing a version**

1. Put the new number in `src/update.blood` (`VERSION`) and `package.blood`. If the extension changed, raise `ADDON` there and the number in both `manifest.json` files too, and have Mozilla sign it.
2. Build and pack. If Mozilla signed the extension, pack again with that file: `python scripts/pack.py build/snifang.exe signed.xpi`.
3. For the Chrome Web Store, upload `dist/catalog/snifang-chrome-store.zip`. It can't download from YouTube, because the store forbids that. The store gives it an ID of its own, which has to be added to `CHROMIUM_IDS` in `src/bridge.blood` before the app listens to it.
4. Create a GitHub release tagged `v` plus the number, such as `v0.6.0`, and attach all four files from `dist`. Apps and extensions find it by themselves.

**Where things are**

| Folder | What is in it |
|---|---|
| `src` | The app, in Blood |
| `src/native` | Small C parts for Windows features Blood does not cover |
| `src/torrent` | The program that downloads torrents, in C++ |
| `extension` | The Firefox extension, and the parts both share |
| `extension-chromium` | What is different for Chromium browsers |
| `scripts` | Packing, the installer and drawing the icon |
| `tests` | Tests that run the real app and browser |

## Support

Snifang is free and has no ads. If you like it, you can support it on [Ko-fi](https://ko-fi.com/24quary24) or [Buy Me a Coffee](https://buymeacoffee.com/quary). The Ko-fi button in the app can be turned off under **Settings > Look**.

## License

[MIT](LICENSE). You can use, change and share Snifang freely, as long as the license text stays with it.

Torrents are downloaded by [libtorrent](https://libtorrent.org) (BSD), built with [Boost](https://www.boost.org) (Boost license) and [OpenSSL](https://www.openssl.org) (Apache 2.0). Their license texts are in `%LOCALAPPDATA%\Snifang\tools` once the first torrent has started.

## Made by

[24Quary24](https://github.com/24Quary24), with [Claude](https://claude.com/claude-code).
