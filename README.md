<p align="center">
  <img src="data/qmclient/gui_logo.png" alt="QmClient 标志" width="720" />
</p>

<h1 align="center">QmClient · 栖梦客户端</h1>

<p align="center">
  <strong>基于 DDNet / TaterClient 构建的定制客户端项目</strong>
</p>

<p align="center">
  <a href="https://qmclient.icu/"><img src="https://img.shields.io/badge/Website-qmclient.icu-brightgreen?style=flat-square" alt="官网" /></a>
  <a href="https://github.com/wxj881027/QmClient/releases"><img src="https://img.shields.io/github/v/release/wxj881027/QmClient?include_prereleases&amp;style=flat-square" alt="最新发布" /></a>
  <a href="https://github.com/wxj881027/QmClient/releases"><img src="https://img.shields.io/github/downloads/wxj881027/QmClient/total?style=flat-square" alt="下载量" /></a>
  <a href="https://github.com/wxj881027/QmClient/actions/workflows/build.yml"><img src="https://github.com/wxj881027/QmClient/actions/workflows/build.yml/badge.svg" alt="构建状态" /></a>
</p>

<p align="center">
  <a href="https://qmclient.icu/">官方网站</a> · <a href="#downloads">下载</a> · <a href="#features">功能特性</a> · <a href="#build">构建指南</a>
</p>

<p align="center">
  简体中文 | <a href="README_en.md">English</a>
</p>

<p align="center">
  <img src=".github/assets/header-divider.svg" width="900" alt="" />
</p>

<details>
<summary>目录（点击展开）</summary>

- [功能特性](#features)
- [下载](#downloads)
- [构建](#build)
- [测试](#test)
- [贡献者](#contributors)
- [特别感谢](#thanks)
- [许可证](#license)

</details>

## 项目概述

QmClient 客户端是基于 DDNet 和 TaterClient 构建的定制版本。
项目旨在提供更现代的 UI 体验、更丰富的视觉效果配置选项，同时保持与核心游戏玩法的兼容性。
<a id="features"></a>

## 功能特性

| 特性 | 说明 |
| --- | --- |
| **现代 UI 与自绘动效** | 自研 QmUi 组件体系构建于 DDNet 原生 UI 之上：统一的卡片、页签、弹窗等组件，全局动画 Token 驱动的界面过渡与 HUD 动效，以及灵动岛式悬浮通知。 |
| **玩法视觉与特效定制** | 面向 DDNet 与 Gores 玩法：图块碰撞体积（实心、冻结、死亡等）、钩子碰撞与武器弹道可视化，多款可切换的 Tee 拖尾样式，以及丰富的精细化配置选项。 |
| **增强输入与日常交互** | 基于 SDL3 文本输入定位系统 IME 候选窗，改善游戏内中文输入体验；键位绑定工作台支持键盘布局可视化编辑与预览。 |
| **游戏内音乐与歌词支持** | 接入网易云音乐等播放器与 LX Music 等歌词来源，游玩时同步展示歌曲信息与逐行、逐字歌词，并支持封面显示与世界频道歌词。 |
| **核心生态完整兼容** | 基于 DDNet / TaterClient 构建，与 DDNet 服务器、地图和核心玩法保持兼容。 |
<a id="downloads"></a>

## 下载

<!-- qm-downloads:begin -->

以下直链对应当前最新预览版 `v4.0-preview.200`。预览版用于测试，不建议作为主力客户端；正式版与历史版本见 [Releases](https://github.com/wxj881027/QmClient/releases)。

| 平台 | 获取 | 系统要求 |
| --- | --- | --- |
| Windows | [安装包](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-Setup.exe) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-Setup.exe?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-Setup.exe) · [便携版](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-windows-portable.7z) · [ARM64 安装包](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-Setup-arm64.exe) | Windows x64；ARM64 设备使用 ARM64 安装包 |
| macOS | [DMG](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-macOS.dmg) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-macOS.dmg?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-macOS.dmg) | macOS |
| Linux | [tar.xz](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-ubuntu-24.04.tar.xz) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-ubuntu-24.04.tar.xz?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-ubuntu-24.04.tar.xz) | Ubuntu 24.04 x86_64 |
| Android | [通用 APK](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-android.apk) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-android.apk?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-android.apk) · [arm64-v8a](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-android-arm64-v8a.apk) · [armeabi-v7a](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-android-armeabi-v7a.apk) | Android，按设备架构选择，或直接使用通用 APK |
| iOS | [IPA（未签名）](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-iOS.ipa) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-iOS.ipa?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-iOS.ipa) | 需自行签名安装；移动端为完整客户端 |
| HarmonyOS | [HAP（未签名）](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.200/QmClient-harmonyos-unsigned.hap) | 需自行签名安装 |

<!-- qm-downloads:end -->

下载后按平台启动：Windows 解压后运行 `DDNet.exe`（安装包按上表选择 x64 / ARM64）；macOS 打开 `.dmg` 并将应用拖入「应用程序」；Linux 解压后运行 `DDNet`；Android 安装通用 APK 后即可作为完整客户端使用，观战端由 `qm_mobile_spectator_mode` 运行期开关启用。

## 跑图前先调好 HUD

以下示例对应 `master` 分支，部分功能可能尚未进入正式版。

在 **设置 → 搜索** 里输入 `开关倒计时`，直接在结果卡片上勾选 **启用开关倒计时**。选 **跟随 Tee**，机关门的剩余时间就会显示在角色旁边。也可以选 **显示在灵动岛内**，两个位置能同时开启。

| 想做什么 | 搜索 | 调整方式 |
| --- | --- | --- |
| 看清钩子会钩到哪里 | `钩子辅助线` | 给可钩、不可钩和命中 Tee 三种结果分别配色，调整线宽后看预览。 |
| 跑 Gores 时看进度 | `地图进度条` | 按地图检查点显示进度。可以独立摆放，也可以放进玩家统计 HUD 或灵动岛。 |
| 组队时接收冻结提醒 | `灵动岛` | 开启 **只剩我没冻住时提醒我**，还能自己写提示语。 |
| 过线后对比个人最佳 | `结算卡` | 开启 **显示结算卡**，在灵动岛查看本次用时。有历史成绩时，还能看到与个人最佳的差距。 |
| 边玩边看歌词 | `歌词` | 启用歌词，选好音乐来源。可以在灵动岛看当前一句，也可以让歌词浮在地图上。 |

如果找不到提醒或结算卡选项，先在「灵动岛」卡片里关闭 **使用原始样式**。

## 截图和制图

- **截图** · 在截图列表打开水印编辑器，加上地图名、时间或自己的 Logo。选择 **另存 PNG 副本** 即可保留原图。
- **地图工坊** · 框选一段地形，按 <kbd>Enter</kbd> 复制到画笔，就能在别处复用。也可以设好图形尺寸，连续点击盖印。

## 反馈问题

先在 [Issues](https://github.com/wxj881027/QmClient/issues) 搜一下是否有人遇到过同样的问题。

- [报告 Bug](https://github.com/wxj881027/QmClient/issues/new?template=01-bug-report.yml) 时，请写明系统、客户端版本、复现步骤、预期和实际结果。如果只在特定地图或服务器出现，请附上名称。
- [提出建议](https://github.com/wxj881027/QmClient/issues/new?template=02-feature-request.yml) 时，说说你当时在做什么、哪一步不方便，以及希望怎么操作。

## 版权与 Fork

欢迎 Fork QmClient、阅读源码、交流实现思路。你可以在本地编译、修改和测试客户端供个人使用，也可以通过 Pull Request 把改动提交给我们。**这些操作无需事先申请，也没有人数限制。**

### 反对作弊

**我们坚决反对并公开批评 Fork QmClient 后加入作弊功能的做法。** 即使改了名字、免费分享，或只在小范围内使用，我们的立场也一样。

在 DDNet 里，一支队伍可能要花几个小时才能跑完一张图。靠作弊取得成绩，对认真练习、互相配合的玩家不公平。借用 QmClient 的名字推广作弊版本，还会让人误以为项目的开发者和画师支持这种做法。

禁止以 QmClient 的名义发布或宣传作弊客户端、插件或脚本。我们不为这类版本提供支持，官方社区也禁止发布、推广和交易作弊内容。

### 代码与美术资源

- **原创代码**的著作权归各自作者所有。欢迎在其他项目中独立实现类似功能。如果要把 QmClient 原创代码复制或移植到其他项目、对外分发包含这些代码的衍生客户端，或将这些代码用于商业用途，请先取得相应权利人的书面许可。
- **原创美术**的版权归各自画师所有。未经画师许可，请勿从 `data/qmclient` 提取、修改或单独分发原创美术资源，也不得将其用于其他项目、商业用途或 AI 训练。
- **上游代码和第三方资源**沿用各自的许可证。以上说明不改变已有授权。详见 [license.txt](license.txt)。

### 发布衍生客户端前

仅为学习、个人使用或提交 PR 而 Fork 仓库，我们不要求改名或清理资源。要把修改版作为独立客户端对外发布，请先取得所需授权，并遵守以下要求。

1. **说明来源和改动。** 保留适用许可证要求的版权与许可声明，标明基于 QmClient 修改，并说明由谁维护。
2. **使用自己的项目身份。** 更换名称、图标和版本标识，移除或替换未经授权的原创美术。客户端、发布页和宣传材料都应明确这是第三方版本，不能冒充官方或暗示团队背书。
3. **使用独立服务。** 移除连接 QmClient 官方服务的代码与配置，包括更新检查、公告、数据上报和长连接。需要这些功能时请自行部署服务。不得沿用官方凭据或通过代理接入官方服务。

第三方版本由发布者负责维护。发现冒用官方身份、盗用美术或借项目名义传播作弊内容的情况，欢迎通过 [GitHub Issues](https://github.com/wxj881027/QmClient/issues) 反馈。

<a id="contributors"></a>

## 贡献者

感谢每一位为 QmClient 提交代码、反馈问题、参与测试和提出改进建议的贡献者。

<p>
  <a href="https://github.com/wxj881027"><img src="https://github.com/wxj881027.png?size=80" width="80" alt="wxj881027" /></a>
  <a href="https://github.com/wuqie-xuanzhao"><img src="https://github.com/wuqie-xuanzhao.png?size=80" width="80" alt="wuqie-xuanzhao" /></a>
  <a href="https://github.com/ZerolAcqua"><img src="https://github.com/ZerolAcqua.png?size=80" width="80" alt="ZerolAcqua" /></a>
  <a href="https://github.com/NemuNeko"><img src="https://github.com/NemuNeko.png?size=80" width="80" alt="NemuNeko" /></a>
</p>

wxj881027 · wuqie-xuanzhao · ZerolAcqua · NemuNeko

名单按 QmClient 专属路径（`src/game/client/components/qmclient/`、`src/game/client/QmUi/`、`src/qm/`、`data/qmclient/` 等）的提交记录归并生成，同一贡献者的多个姓名与邮箱已合并；DDNet、TaterClient 等上游贡献者的致谢见下方「致谢」一节。
## 从源码构建

先安装 Git、CMake、Ninja、Rust（含 Cargo）和 Python 3。在构建所用的 Python 环境中安装 `fonttools` 和 `Pillow`。

```sh
git clone --recurse-submodules https://github.com/wxj881027/QmClient.git
cd QmClient
```

已有仓库可在根目录运行 `git submodule update --init --recursive`，补齐 `ddnet-libs` 和 `vendor/minhook`。

<details>
<summary><strong>Windows x64 · PowerShell</strong></summary>

安装 Visual Studio 2022 或 Build Tools 的「使用 C++ 的桌面开发」工作负载。仓库脚本会为当前命令加载 MSVC 环境。

```powershell
.\qmclient_scripts\cmake-windows.cmd -G Ninja -S . -B cmake-build-fast -DCMAKE_BUILD_TYPE=Release -DIPO=OFF -DDOWNLOAD_GTEST=ON
.\qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target game-client -j 8
```

构建完成后运行 `cmake-build-fast/DDNet.exe`。

</details>

<details>
<summary><strong>Linux · Ubuntu</strong></summary>

安装 C/C++ 编译器、[Ubuntu 依赖清单](.github/actions/linux-deps/action.yml)中的软件包和 `libdbus-1-dev`。

```sh
cmake -G Ninja -S . -B cmake-build-fast -DCMAKE_BUILD_TYPE=Release -DIPO=OFF -DDOWNLOAD_GTEST=ON
cmake --build cmake-build-fast --target game-client -j 8
```

</details>

<details>
<summary><strong>macOS · Metal</strong></summary>

安装 Xcode 和 [构建工作流](.github/workflows/build.yml)中 `Install macOS dependencies` 步骤列出的 Homebrew 依赖。

```sh
cmake -G Ninja -S . -B cmake-build-fast -DCMAKE_BUILD_TYPE=Release -DIPO=OFF -DDOWNLOAD_GTEST=ON \
  -DPREFER_BUNDLED_LIBS=OFF -DVULKAN=OFF -DMETAL=ON -DCMAKE_OSX_SYSROOT="$(xcrun --sdk macosx --show-sdk-path)"
cmake --build cmake-build-fast --target game-client -j 8
```

</details>

<details>
<summary><strong>运行 C++ 和 Rust 测试</strong></summary>

按上文配置后，用 `run_tests` 运行两组测试。只跑一组时，换成 `run_cxx_tests` 或 `run_rust_tests`。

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

感谢每一位提交代码、实机测试、反馈问题、提出建议和捐赠支持的朋友。

## 特别感谢

- DDNet、Teeworlds、DDRace、TaterClient、RClient、Best Client 与 Cactus Client 的所有贡献者
- 参与实机测试、提供真实反馈与启发灵感的朋友们
- 持续为开源社区贡献力量的每一位开发者
- 所有支持与捐赠本项目的朋友 – *感谢你们*

## 致谢

### 游戏与客户端上游

- Teeworlds — Magnus Auvinen
- DDRace — Shereef Marzouk
- DDNet — Dennis Felsing 及全体贡献者
- TaterClient — 社区修改版本
- Best Client — 社区修改版本
- Axiom — 社区修改版本（移动图块与水预测等）
- XyrionClient — 社区修改版本（四边形碰撞实现参考）

### 音乐与歌词生态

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
- [AMLL (Apple Music-like Lyrics)](https://github.com/amll-dev/applemusic-like-lyrics) — [amll-ttml-db](https://github.com/amll-dev/amll-ttml-db) 社区逐字歌词库（CC0）与 YRC 解析参考
- [LRCLIB](https://lrclib.net) — 开放歌词 API（Spotify 歌词兜底）
- [LX Music](https://github.com/lyswhut/lx-music-desktop) — [lyswhut](https://github.com/lyswhut)（开放 API 集成）
- [DangoMusic](https://github.com/Sorihiko/DangoMusic) — [Sorihiko](https://github.com/Sorihiko)（世界歌词视觉参考）

### 第三方库与参考实现

- [ChaiScript](https://github.com/ChaiScript/ChaiScript) — Jonathan Turner / Jason Turner（BSD 许可证，经 TaterClient 引入的脚本引擎）
- [Ketch](https://github.com/linroid/Ketch) — [linroid](https://github.com/linroid)（更新器分段下载机制参考，未复制其代码）
- [Citizen Lab: Chat Censorship](https://github.com/citizenlab/chat-censorship) — 主播模式词过滤的主题参考资料

<a id="license"></a>

## 许可证

上游代码和第三方资源沿用各自的许可证，QmClient 原创代码与美术资源的授权范围见 [license.txt](license.txt) 与上方「版权与 Fork」一节。
