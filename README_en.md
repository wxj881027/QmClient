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
