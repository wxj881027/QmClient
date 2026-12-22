<p align="center">
  <img src="data/qmclient/gui_logo.png" alt="Q1menG Client Logo" width="720" />
</p>

<h1 align="center">Q1menG Client</h1>

<p align="center">
  <strong>A project to rebuild a customised client based on DDNet / TaterClient</strong>
</p>

<p align="center">
  <a href="https://qmclient.icu/"><img src="https://img.shields.io/badge/Website-qmclient.icu-brightgreen?style=flat-square" alt="Website" /></a>
  <a href="https://github.com/wxj881027/QmClient/releases"><img src="https://img.shields.io/github/v/release/wxj881027/QmClient?include_prereleases&amp;style=flat-square" alt="Latest release" /></a>
  <a href="https://github.com/wxj881027/QmClient/releases"><img src="https://img.shields.io/github/downloads/wxj881027/QmClient/total?style=flat-square" alt="Downloads" /></a>
  <a href="https://github.com/wxj881027/QmClient/actions/workflows/build.yml"><img src="https://github.com/wxj881027/QmClient/actions/workflows/build.yml/badge.svg" alt="Build status" /></a>
</p>

<p align="center">
  <a href="https://qmclient.icu/">Website</a> · <a href="#downloads">Download</a> · <a href="#features">Features</a> · <a href="#build">Build Guide</a>
</p>

<p align="center">
  <a href="README.md">简体中文</a> | English
</p>

<p align="center">
  <img src=".github/assets/header-divider.svg" width="900" alt="" />
</p>

<details>
<summary>Table of Contents (click to expand)</summary>

- [Features](#features)
- [Download](#downloads)
- [Build](#build)
- [Test](#test)
- [Contributors](#contributors)
- [Special Thanks](#thanks)
- [License](#license)

</details>

## Project Overview

Q1menG Client (QmClient) is a customised client built upon DDNet and TaterClient.
The aim is to provide a more modern UI experience, a wider range of configurable visual effects, and more user-friendly day-to-day features, whilst maintaining compatibility with the core gameplay.
<a id="features"></a>

## Features

| Feature | Description |
| --- | --- |
| **Modern UI & Custom Animations** | A self-developed QmUi component system built on DDNet's native UI: unified cards, tabs, popups and other components, interface transitions and HUD motion driven by global animation tokens, and Dynamic Island-style floating notifications. |
| **Gameplay Visuals & Custom Effects** | For DDNet and Gores gameplay: visualisation of tile collision volumes (solid, freeze, death, etc.), hook collisions and weapon trajectories, multiple switchable Tee trail styles, and extensive fine-grained configuration options. |
| **Enhanced Input & Everyday Interaction** | SDL3 text-input positioning of the system IME candidate window improves in-game Chinese input; the bind workshop offers visual keyboard layout editing and preview. |
| **In-Game Music & Lyrics** | Integrates players such as NetEase Cloud Music and lyrics sources such as LX Music, showing track information and line-by-line / word-by-word lyrics in-game, with cover art and world-chat lyrics. |
| **Core Ecosystem Compatibility** | Built on DDNet / TaterClient and compatible with DDNet servers, maps and core gameplay. |
<a id="downloads"></a>

## Download

<!-- qm-downloads:begin -->

The direct links below point to the current latest preview, `v4.0-preview.206`. Previews are for testing and are not recommended as a daily client; see [Releases](https://github.com/wxj881027/QmClient/releases) for stable and older versions.

| Platform | Download | Requirements |
| --- | --- | --- |
| Windows | [Installer](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-Setup.exe) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-Setup.exe?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-Setup.exe) · [Portable](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-windows-portable.7z) · [ARM64 installer](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-Setup-arm64.exe) | Windows x64; ARM64 devices use the ARM64 installer |
| macOS | [DMG](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-macOS.dmg) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-macOS.dmg?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-macOS.dmg) | macOS |
| Linux | [tar.xz](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-ubuntu-24.04.tar.xz) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-ubuntu-24.04.tar.xz?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-ubuntu-24.04.tar.xz) | Ubuntu 24.04 x86_64 |
| Android | [Universal APK](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-android.apk) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-android.apk?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-android.apk) · [arm64-v8a](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-android-arm64-v8a.apk) · [armeabi-v7a](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-android-armeabi-v7a.apk) | Android; pick by device architecture or use the universal APK |
| iOS | [IPA (unsigned)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-iOS.ipa) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-iOS.ipa?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-iOS.ipa) | Self-signing required; mobile is for spectating |
| HarmonyOS | [HAP (unsigned)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.206/QmClient-harmonyos-unsigned.hap) | Self-signing required |

<!-- qm-downloads:end -->

After downloading, launch per platform: extract and run `DDNet.exe` on Windows (choose the x64 / ARM64 installer above if provided); open the `.dmg` and drag the app to Applications on macOS; extract and run `DDNet` on Linux; install the universal APK on Android to use it as a full client (spectator mode is enabled by the runtime `qm_mobile_spectator_mode` switch).

## Set up your HUD

These examples follow the `master` branch. Some features may not be in the stable release yet.

Open **Settings → Search** and type `switch countdown`. Tick **Enable switch countdown** on the result card. Choose **Follow Tee** to see the remaining time beside your Tee, **Show in Dynamic Island** to keep it at the top of the screen, or both.

| Goal | Search for | What to change |
| --- | --- | --- |
| See where your hook will land | `Hook collision line` | Set different colours for hookable tiles, unhookable tiles and Tees. Preview the colours and line width. |
| Track progress on Gores maps | `Map progress bar` | Show progress based on map checkpoints. Place the bar on its own, in the player stats HUD or in the Dynamic Island. |
| Get a warning when all your teammates are frozen | `Dynamic Island` | Enable **Notify me when I'm the last unfrozen player** and customise the message. |
| Compare a finish with your personal best | `Show finish summary` | Turn on the summary to see your time in the Dynamic Island. If you have a previous best, you can see the difference. |
| Follow a song while playing | `Lyrics` | Enable lyrics and select your music source. Show the current line in the Dynamic Island or display floating lyrics on the map. |

If you can't find the freeze warning or finish summary, turn off **Use original style** on the Dynamic Island card.

## Screenshots and map editing

- **Screenshots** · Open the watermark editor from the screenshot list. Add the map name, a timestamp or your logo, then save a PNG copy to keep the original intact.
- **Map studio** · Select a section of terrain and press <kbd>Enter</kbd> to copy it to your brush. You can also set a shape's size once and click to stamp copies across the map.

## Feedback

Search [existing issues](https://github.com/wxj881027/QmClient/issues) first.

- [Report a bug](https://github.com/wxj881027/QmClient/issues/new?template=01-bug-report.yml) with your platform, client version, steps to reproduce, expected result and actual result. Include the map or server name if it only happens there.
- [Suggest a feature](https://github.com/wxj881027/QmClient/issues/new?template=02-feature-request.yml) by describing what you were doing, where you got stuck and how you'd like it to work.

## Copyright and forks

You're welcome to fork QmClient, study the source and discuss how it works. You can build, modify and test the client locally for personal use and submit changes to us through pull requests. **These activities require no prior approval and have no team size limit.**

### Our stance against cheating

**We strongly oppose and publicly condemn the practice of forking QmClient to add cheats.** That applies even if the fork has a different name, is shared for free or is used only within a small group.

A team can spend hours on a single DDNet finish. Cheating to get a time is unfair to players who practise and work together. Promoting a cheat client under the QmClient name can also mislead players into thinking the project's developers and artists support it.

Do not publish or promote cheat clients, plugins or scripts under the QmClient name. We provide no support for such builds. Our official communities prohibit sharing, promoting or trading cheats.

### Code and artwork

- **Original code** belongs to its respective authors. You're welcome to implement similar features independently in other projects. Obtain written permission from the relevant rights holders before copying or porting original QmClient code into another project, distributing a derivative client containing that code or using the code commercially.
- **Original artwork** belongs to its respective artists. Without their permission, do not extract, modify or separately distribute original artwork from `data/qmclient`, use it in other projects or use it for commercial purposes or AI training.
- **Upstream code and third-party resources** retain their own licences. These terms do not change existing permissions. See [license.txt](license.txt).

### Before releasing a derivative client

We don't require you to rename the project or remove assets from a fork used solely for learning, personal use or contributions to QmClient. Before distributing a client as a separate project, obtain the necessary permissions and follow these steps.

1. **Credit the source and identify your changes.** Keep the copyright and licence notices required by the applicable licences. State that the client is a modified version of QmClient and identify its maintainer.
2. **Use your own project identity.** Replace the name, icons and version identifiers. Remove or replace original artwork you lack permission to use. Clearly identify the build as unofficial in the client, on the release page and in promotional material. Do not imply official endorsement.
3. **Run independent services.** Remove code and configuration that connect to official QmClient services, including update checks, announcements, data reporting and persistent connections. Host your own services if you need those features. Do not reuse official credentials or connect to official services through a proxy.

Publishers are responsible for maintaining their own builds. Please report impersonation, misuse of artwork or distribution of cheats under the QmClient name through [GitHub Issues](https://github.com/wxj881027/QmClient/issues).

<a id="contributors"></a>

## Contributors

We would like to thank everyone who has contributed code, reported issues, tested builds, and shared suggestions for QmClient.

<p>
  <a href="https://github.com/wxj881027"><img src="https://github.com/wxj881027.png?size=80" width="80" alt="wxj881027" /></a>
  <a href="https://github.com/wuqie-xuanzhao"><img src="https://github.com/wuqie-xuanzhao.png?size=80" width="80" alt="wuqie-xuanzhao" /></a>
  <a href="https://github.com/ZerolAcqua"><img src="https://github.com/ZerolAcqua.png?size=80" width="80" alt="ZerolAcqua" /></a>
  <a href="https://github.com/NemuNeko"><img src="https://github.com/NemuNeko.png?size=80" width="80" alt="NemuNeko" /></a>
</p>

wxj881027 · wuqie-xuanzhao · ZerolAcqua · NemuNeko

This list is derived from commits touching QmClient-specific paths (`src/game/client/components/qmclient/`, `src/game/client/QmUi/`, `src/qm/`, `data/qmclient/`, etc.), with multiple names/emails of the same contributor merged; upstream contributors from DDNet, TaterClient, etc. are credited in the Credits section below.
## Build from source

Install Git, CMake, Ninja, Rust with Cargo and Python 3. Install `fonttools` and `Pillow` in the Python environment used for the build.

```sh
git clone --recurse-submodules https://github.com/wxj881027/QmClient.git
cd QmClient
```

For an existing checkout, run `git submodule update --init --recursive` from the repository root to fetch `ddnet-libs` and `vendor/minhook`.

<details>
<summary><strong>Windows x64 · PowerShell</strong></summary>

Install the **Desktop development with C++** workload in Visual Studio 2022 or Build Tools. The wrapper loads the MSVC environment for each command.

```powershell
.\qmclient_scripts\cmake-windows.cmd -G Ninja -S . -B cmake-build-fast -DCMAKE_BUILD_TYPE=Release -DIPO=OFF -DDOWNLOAD_GTEST=ON
.\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target game-client -j 8
```

Run `cmake-build-fast/DDNet.exe` after the build finishes.

</details>

<details>
<summary><strong>Linux · Ubuntu</strong></summary>

Install a C/C++ compiler, the packages in the [Ubuntu dependency list](.github/actions/linux-deps/action.yml) and `libdbus-1-dev`.

```sh
cmake -G Ninja -S . -B cmake-build-fast -DCMAKE_BUILD_TYPE=Release -DIPO=OFF -DDOWNLOAD_GTEST=ON
cmake --build cmake-build-fast --target game-client -j 8
```

</details>

<details>
<summary><strong>macOS · Metal</strong></summary>

Install Xcode and the Homebrew packages listed under `Install macOS dependencies` in the [build workflow](.github/workflows/build.yml).

```sh
cmake -G Ninja -S . -B cmake-build-fast -DCMAKE_BUILD_TYPE=Release -DIPO=OFF -DDOWNLOAD_GTEST=ON \
  -DPREFER_BUNDLED_LIBS=OFF -DVULKAN=OFF -DMETAL=ON -DCMAKE_OSX_SYSROOT="$(xcrun --sdk macosx --show-sdk-path)"
cmake --build cmake-build-fast --target game-client -j 8
```

</details>

<details>
<summary><strong>Run the C++ and Rust tests</strong></summary>

With the configuration above, `run_tests` runs both suites. To run just one, substitute `run_cxx_tests` or `run_rust_tests`.

**Windows**

```powershell
.\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target run_tests -j 8
```

**Linux / macOS**

```sh
cmake --build cmake-build-fast --target run_tests -j 8
```

</details>
<a id="thanks"></a>

Special thanks to Magnus Auvinen (Teeworlds), Shereef Marzouk (DDRace), Dennis Felsing (DDNet) and all contributors to Teeworlds, DDRace, DDNet, TaterClient, RClient, Best Client and Cactus Client.

## Special Thanks

- All contributors to DDNet, Teeworlds, DDRace, TaterClient, RClient, Best Client, and CactusClient
- Friends who participated in hands-on testing, provided feedback, and sparked new ideas
- Everyone who continues to contribute to the open-source community
- All donors and supporters – thank you

## Credits

### Game & Client Upstream
- Teeworlds — Magnus Auvinen
- DDRace — Shereef Marzouk
- DDNet — Dennis Felsing and contributors
- TaterClient — Community modifications
- Best Client — Community modifications
- Axiom — Community fork (moving tiles/water prediction, etc.)
- XyrionClient — Community fork (quad collision implementation reference)

### Music & Lyrics Ecosystem
- [BetterLyrics](https://github.com/jayfunc/BetterLyrics) — [jayfunc](https://github.com/jayfunc)
- [Lyricify Lyrics Helper](https://github.com/WXRIW/Lyricify-Lyrics-Helper) — [XY Wang (WXRIW)](https://github.com/WXRIW)
- [163MusicLyrics](https://github.com/jitwxs/163MusicLyrics)
- [NeteaseCloudMusicApi](https://github.com/Binaryify/NeteaseCloudMusicApi)
- [qq-music-api](https://github.com/Rain120/qq-music-api)
- [QQMusicApi](https://github.com/jsososo/QQMusicApi)
- [LyricCapture](https://github.com/ElliottSilence/LyricCapture)
- [QRCD](https://github.com/xmcp/QRCD)
- [ntextcat](https://github.com/ivanakcheurov/ntextcat)
- [LyricParser](https://github.com/HyPlayer/LyricParser)
- [AMLL (Apple Music-like Lyrics)](https://github.com/amll-dev/applemusic-like-lyrics) — [amll-ttml-db](https://github.com/amll-dev/amll-ttml-db) community word-by-word lyrics database (CC0) and YRC parsing reference
- [LRCLIB](https://lrclib.net) — Open lyrics API (Spotify lyrics fallback)
- [LX Music](https://github.com/lyswhut/lx-music-desktop) — [lyswhut](https://github.com/lyswhut) (open API integration)
- [DangoMusic](https://github.com/Sorihiko/DangoMusic) — [Sorihiko](https://github.com/Sorihiko) (world-lyrics visual reference)

### Third-Party Libraries & Reference Implementations

- [ChaiScript](https://github.com/ChaiScript/ChaiScript) — Jonathan Turner / Jason Turner (BSD licence, scripting engine via TaterClient)
- [Ketch](https://github.com/linroid/Ketch) — [linroid](https://github.com/linroid) (segmented-download mechanism reference for the updater; no code copied)
- [Citizen Lab: Chat Censorship](https://github.com/citizenlab/chat-censorship) — Topic reference for streamer-mode word filtering

<a id="license"></a>

## License

Upstream code and third-party resources retain their own licences. See [license.txt](license.txt) and the Copyright and forks section above for the terms covering QmClient's original code and artwork.
