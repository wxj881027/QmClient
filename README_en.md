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

The direct links below point to the current latest preview, `v4.0-preview.193`. Previews are for testing and are not recommended as a daily client; see [Releases](https://github.com/wxj881027/QmClient/releases) for stable and older versions.

| Platform | Download | Requirements |
| --- | --- | --- |
| Windows | [Installer](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-Setup.exe) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-Setup.exe?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-Setup.exe) · [Portable](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-windows-portable.7z) · [ARM64 installer](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-Setup-arm64.exe) | Windows x64; ARM64 devices use the ARM64 installer |
| macOS | [DMG](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-macOS.dmg) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-macOS.dmg?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-macOS.dmg) | macOS |
| Linux | [tar.xz](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-ubuntu-24.04.tar.xz) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-ubuntu-24.04.tar.xz?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-ubuntu-24.04.tar.xz) | Ubuntu 24.04 x86_64 |
| Android | [Universal APK](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-android.apk) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-android.apk?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-android.apk) · [arm64-v8a](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-android-arm64-v8a.apk) · [armeabi-v7a](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-android-armeabi-v7a.apk) | Android; pick by device architecture or use the universal APK |
| iOS | [IPA (unsigned)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-iOS.ipa) [![Downloads](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-iOS.ipa?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-iOS.ipa) | Self-signing required; mobile is for spectating |
| HarmonyOS | [HAP (unsigned)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-harmonyos-unsigned.hap) | Self-signing required |

<!-- qm-downloads:end -->

## Original Code, Art Assets & Development Stance

**1. Development Stance: Respect Real Gameplay, Reject Shoddy Imitation**

Every original feature and interaction detail in QmClient is the result of real gameplay and repeated hands-on testing by our team. We firmly believe that **game developers must actually play the game they develop and test their own features**—that is the most basic standard of the craft.

We respect every developer who genuinely plays the game and puts care into their work. At the same time, we strongly oppose "wishful-thinking" development detached from actual gameplay, low-quality projects cobbled together by AI, and gimmick-over-substance, untested rip-offs. We do not accept seeing our team's carefully refined ideas and features degraded in this manner.

**2. Original Code & Design Copyright (All Rights Reserved)**

Except for upstream open-source code from DDNet and TaterClient, all original code in QmClient (including but not limited to custom UI frameworks, visual rendering shaders/effects, interaction modules, and client feature implementations) is **source-available only, with All Rights Reserved. No licence is granted for learning, reference, copying, or any other use.**

Without explicit written permission from the QmClient team, no individual or organisation may plagiarise, copy verbatim, port, integrate our original code into other projects, or use it for commercial purposes. These restrictions also apply to QmClient's **original interaction designs, UI/UX presentation, and overall feature solutions**—unauthorised copying through direct porting, secondary rewriting, or AI-assisted recreation and paraphrasing is strictly prohibited, especially for low-quality AI-cobbled projects.

**3. Art Assets Copyright**

All art assets located in `data/qmclient` (including but not limited to icons, logos, UI graphics, textures, and splash screens) are **copyrighted by their respective artists. They are NOT covered by the upstream open-source licence (such as zlib/libpng)** and are licensed exclusively for use in official QmClient releases.

Commercial use, modification, redistribution, extraction/reuse, or use in AI model training is strictly prohibited. All forks and derivative projects must completely delete or replace all art assets under this directory.

**4. Third-Party Quality Disclaimer**

Any crashes, bugs, degraded user experience, security vulnerabilities, or account risks caused by third-party clients that copy, modify, cobble together, or recreate QmClient features without authorisation have no affiliation with QmClient. The official team provides no support for such builds and does not endorse their quality.

## Notice Regarding Forks & Derivative Clients

To protect the reputation and original work of QmClient, and to prevent third-party modified builds from impersonating the project, copying original work without authorisation, or misleading users, we hereby issue the following requirements to all individuals and organisations who fork this repository, perform secondary development, repackage, or distribute derivative clients:

**1. Prior Approval Required for Forks & Derivative Projects Involving Over 20 People**

Whether measured by **the number of developers/contributors** or **the target user base and distribution scale**, any fork or secondary development involving **more than 20 people** must first contact the QmClient team via a **GitHub Issue** in this repository and obtain explicit consent before proceeding.

Even if permission is granted, unless separately authorised in writing by the team, all terms in this notice and the original code & art asset copyright statements above remain strictly binding.

**2. Removal of Communication with Official QmClient Remote Servers**

All forks and derivative projects must completely remove all code and configurations that communicate with official QmClient remote servers and APIs—including API requests, telemetry/reporting, update checks, announcement fetching, and persistent connections. Projects requiring such services must deploy and maintain their own independent infrastructure.

You may not reuse official server addresses, access credentials, or authentication tokens, nor bypass this requirement via proxy forwarding or spoofed client identities. Merely hiding UI entries, disabling features by default, or altering display text does not constitute removal.

**3. Independent Naming, Branding & Art Asset Removal**

Derivative clients must use their own project name, icon, version identifier, and publishing identity, and must completely remove or replace all art assets in `data/qmclient`. Without explicit authorisation, names and abbreviations such as "QM", "QmClient", "Q1menG Client", or "Qm 客户端", as well as this project's logo, icons, splash screens, and other brand assets, may not be used for naming, branding, or promotional endorsement.

Misleading labels such as "QmClient Enhanced", "QmClient Internal", "Official Fork", or "Author Authorised" are prohibited, as are prefixes, suffixes, or casing changes intended to lead users to believe a build is an official QmClient release.

**4. Cleanup of QM-Related Content in `Version.cpp`**

Aside from comments, `Version.cpp` must not retain any code or identifiers associated with QM / QmClient, including macro definitions, constants, strings, version metadata, client identity, or references to official services.

Derivative builds must provide their own genuine, independent version and identity metadata, and must not evade this requirement through code relocation, string concatenation, or any other obfuscation, nor identify themselves as an official QmClient build to users or servers.

**5. Zero Tolerance for Cheat Development**

QmClient firmly opposes any individual or organisation using this repository to develop, integrate, release, sell, or distribute clients, plugins, scripts, or other derivatives containing cheat functionality. Such projects receive no recognition, endorsement, or official support.

**Publishing, distributing, or promoting any build with cheat functionality under the QM / QmClient name is strictly forbidden.** Regardless of modification scope, pricing, or whether distribution is public, you may not leverage this project's name, brand assets, author identity, or official services to gain trust for cheat content.

Posting, promoting, trading, or distributing cheat content is strictly banned in official QmClient communities. Cheat features added by third parties do not represent the stance of QmClient or its maintainers.

**6. Immediate Compliance, Enforcement & Community Reporting**

All relevant developers must immediately inspect their existing repositories, build artefacts, release pages, and promotional materials. Anyone found to be engaging in unauthorised copying or AI-assisted rewriting of original code/designs, stealing art assets, impersonating the project, retaining official server communications, or distributing cheats must immediately cease such activities and complete full cleanup of code, assets, server communications, branding, and version identifiers.

For verified violations, the QmClient team may remove related content from community groups, ban offending parties from official communities, restrict access to official QmClient services, and **reserves the right to submit DMCA / platform takedown notices to GitHub and other relevant platforms, as well as pursue further legal action**.

We welcome players and community members to help keep the community healthy. If you discover unauthorised ports, AI-cobbled clones, stolen artist assets, or impersonating derivative clients, please report them to our team via a **GitHub Issue** in this repository.

This notice does not alter the existing licence of upstream code. When removing QmClient branding and original content, you must still preserve required copyright, licence, and attribution notices for upstream projects in accordance with their applicable licences; factual attribution of code origin must not be used to imply official endorsement or authorisation.

**Third-party modified builds must be published under their own identity and bear full responsibility for their modifications and actions. QmClient does not accept anyone attaching its name to cheat functionality, nor does it tolerate unauthorised copying or the degradation of its original work.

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

<a id="build"></a>

## Build

### Windows

Use the repository wrapper script so `cmake` always runs inside a properly configured MSVC developer environment, even from a standard PowerShell or `cmd.exe` session:

```bat
qmclient_scripts/cmake-windows.cmd -S . -B cmake-build-fast
qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target game-client -j 8
```

### macOS / Linux / Already-Initialised Developer Shell

```sh
cmake -S . -B cmake-build-fast
cmake --build cmake-build-fast --target game-client -j 8
```

<a id="test"></a>

## Test

### Windows

```bat
qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target run_cxx_tests
qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target run_rust_tests
qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target run_tests
```

### macOS / Linux / Already-Initialised Developer Shell

```sh
cmake --build cmake-build-fast --target run_cxx_tests
cmake --build cmake-build-fast --target run_rust_tests
cmake --build cmake-build-fast --target run_tests
```

<a id="thanks"></a>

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

This project is based on DDNet and TaterClient. **Only upstream code from DDNet and TaterClient remains under the zlib/libpng licence.**

**All original code in QmClient and all art assets in `data/qmclient` are excluded from the above open-source licence, with All Rights Reserved.** Modified versions must be clearly attributed, must not misrepresent the identity of the original authors, and must comply with the copyright and derivative client notices in this repository.
