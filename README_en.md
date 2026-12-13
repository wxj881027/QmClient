<h1 align="center">
  <img src="data/qmclient/gui_logo.png" alt="QmClient" width="460"><br>
  QmClient
</h1>

<p align="center">
  A custom client built on DDNet and TaterClient.<br>
  Keep switch timers beside your Tee and see Gores progress and finish times in the Dynamic Island.
</p>

<p align="center">
  <strong><a href="https://github.com/wxj881027/QmClient/releases/latest">Download stable</a></strong> ·
  <a href="https://github.com/wxj881027/QmClient/releases">Previews and release notes</a> ·
  <a href="https://github.com/wxj881027/QmClient/issues/new/choose">Feedback</a> ·
  <a href="#build-from-source">Build from source</a> ·
  <a href="#copyright-and-forks">Copyright and forks</a> ·
  <a href="README.md" lang="zh-CN">简体中文</a>
</p>

## Download and launch

For everyday play, use the [stable release](https://github.com/wxj881027/QmClient/releases/latest). To try upcoming features, look for **Pre-release** on the [releases page](https://github.com/wxj881027/QmClient/releases).

Expand **Assets** on the release page and choose a file for your platform.

| Platform | What to download |
| --- | --- |
| Windows | Extract the entire `.zip` or `.7z` archive and run `DDNet.exe`. If the release includes installers, choose `QmClient-Setup.exe` for x64 or `QmClient-Setup-arm64.exe` for ARM64. |
| macOS | Open the `.dmg` and drag the app to Applications. |
| Linux | Extract the `.tar.xz` for your Ubuntu version and run `DDNet`. |
| Android | Download the universal `QmClient-android.apk` to spectate on mobile. |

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

This project is based on DDNet and TaterClient. **Only upstream code from DDNet and TaterClient remains under the zlib/libpng licence.**

**All original code in QmClient and all art assets in `data/qmclient` are excluded from the above open-source licence, with All Rights Reserved.** Modified versions must be clearly attributed, must not misrepresent the identity of the original authors, and must comply with the copyright and derivative client notices in this repository.

See [license.txt](license.txt) for the upstream terms. Read both notices below before forking or developing a derivative. If the development team, intended audience or distribution exceeds **20 people**, contact the team via a [GitHub issue](https://github.com/wxj881027/QmClient/issues/new/choose) and obtain explicit consent before proceeding.

<details>
<summary><strong>Original Code, Art Assets &amp; Development Stance</strong></summary>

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

</details>

<details>
<summary><strong>Notice Regarding Forks &amp; Derivative Clients</strong></summary>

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

**Third-party modified builds must be published under their own identity and bear full responsibility for their modifications and actions. QmClient does not accept anyone attaching its name to cheat functionality, nor does it tolerate unauthorised copying or the degradation of its original work.**

> Section 4 refers to `Version.cpp`. The current repository defines the client name and version in [src/game/version.h](src/game/version.h).

</details>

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

## Credits

Thank you to everyone who contributed code, tested builds, reported problems, suggested improvements or supported the project through donations.

[![QmClient contributors](https://contrib.rocks/image?repo=wxj881027/QmClient)](https://github.com/wxj881027/QmClient/graphs/contributors)

Special thanks to Magnus Auvinen (Teeworlds), Shereef Marzouk (DDRace), Dennis Felsing (DDNet) and all contributors to Teeworlds, DDRace, DDNet, TaterClient, RClient, Best Client and Cactus Client.

<details>
<summary><strong>Music and lyrics projects</strong></summary>

- [BetterLyrics](https://github.com/jayfunc/BetterLyrics) · [jayfunc](https://github.com/jayfunc)
- [Lyricify Lyrics Helper](https://github.com/WXRIW/Lyricify-Lyrics-Helper) · [XY Wang (WXRIW)](https://github.com/WXRIW)
- [163MusicLyrics](https://github.com/jitwxs/163MusicLyrics)
- [NeteaseCloudMusicApi](https://github.com/Binaryify/NeteaseCloudMusicApi)
- [qq-music-api](https://github.com/Rain120/qq-music-api)
- [QQMusicApi](https://github.com/jsososo/QQMusicApi)
- [LyricCapture](https://github.com/ElliottSilence/LyricCapture)
- [QRCD](https://github.com/xmcp/QRCD)
- [ntextcat](https://github.com/ivanakcheurov/ntextcat)
- [LyricParser](https://github.com/HyPlayer/LyricParser)

</details>
