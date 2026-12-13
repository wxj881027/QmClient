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

以下直链对应当前最新预览版 `v4.0-preview.193`。预览版用于测试，不建议作为主力客户端；正式版与历史版本见 [Releases](https://github.com/wxj881027/QmClient/releases)。

| 平台 | 获取 | 系统要求 |
| --- | --- | --- |
| Windows | [安装包](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-Setup.exe) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-Setup.exe?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-Setup.exe) · [便携版](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-windows-portable.7z) · [ARM64 安装包](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-Setup-arm64.exe) | Windows x64；ARM64 设备使用 ARM64 安装包 |
| macOS | [DMG](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-macOS.dmg) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-macOS.dmg?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-macOS.dmg) | macOS |
| Linux | [tar.xz](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-ubuntu-24.04.tar.xz) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-ubuntu-24.04.tar.xz?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-ubuntu-24.04.tar.xz) | Ubuntu 24.04 x86_64 |
| Android | [通用 APK](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-android.apk) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-android.apk?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-android.apk) · [arm64-v8a](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-android-arm64-v8a.apk) · [armeabi-v7a](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-android-armeabi-v7a.apk) | Android，按设备架构选择，或直接使用通用 APK |
| iOS | [IPA（未签名）](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-iOS.ipa) [![下载量](https://img.shields.io/github/downloads/wxj881027/QmClient/QmClient-iOS.ipa?style=flat-square)](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-iOS.ipa) | 需自行签名安装；移动端定位为观战 |
| HarmonyOS | [HAP（未签名）](https://github.com/wxj881027/QmClient/releases/download/v4.0-preview.193/QmClient-harmonyos-unsigned.hap) | 需自行签名安装 |

<!-- qm-downloads:end -->

## 原创代码、美术资源与创作立场声明

**一、创作立场：尊重真实体验，拒绝粗制滥造**

QmClient 的每一项原创功能与交互细节，均源于团队成员的真实游玩与反复测试打磨。我们始终认为，**游戏开发者应当亲自游玩自己的游戏、亲手测试自己的功能**，这是最基本的底线。

我们尊重每一位真正热爱游戏、踏实打磨体验的开发者，坚决反对脱离实际游玩的“许愿式开发”、由 AI 拼凑合成的低质量项目，以及噱头大于实际、缺乏基本测试的粗制滥造搬运。我们不接受团队用心打磨的想法与功能被以这种方式糟践。

**二、原创代码与设计版权（保留所有权利）**

除 DDNet 与 TaterClient 上游开源代码外，QmClient 的所有原创代码（包括但不限于自研 UI 框架、视觉渲染特效、交互模块、客户端功能实现等）**仅作源码公开，保留所有权利，不包含任何形式的学习参考、复制或使用授权**。

未经 QmClient 团队明确书面许可，任何个人或组织不得抄袭、照搬、复制、移植、整合本项目的原创代码至其他项目，亦不得将其用于任何商业用途。上述限制同样适用于本项目的**原创交互设计、UI/UX 呈现及整体功能方案**——严禁未经授权，通过直接搬运、二次改写或借助 AI 复刻、洗稿等方式照搬 QmClient 的原创设计与功能，尤其反对将其用于由 AI 拼凑合成的低质量项目。

**三、美术资源版权声明**

`data/qmclient` 目录下的所有美术资源（包括但不限于图标、Logo、界面素材、贴图、启动画面等），**版权均归对应画师所有，不适用项目上游的开源许可证（如 zlib/libpng）**，仅授权 QmClient 官方版本使用。

严禁任何个人或组织对上述美术资源进行商业使用、二次修改、二次分发、提取复用或用于 AI 模型训练。任何 Fork 或衍生项目均须彻底删除或替换该目录下的全部美术资源。

**四、第三方质量免责**

任何未经授权擅自搬运、魔改、拼凑或复刻 QmClient 功能所产生的第三方客户端，其引发的崩溃、BUG、体验劣化、安全隐患或账号风险均与 QmClient 项目无关。官方对此类第三方产物不提供任何技术支持，亦不为其质量背书。

## Fork 与衍生客户端声明

为维护 QmClient 项目声誉与原创权益，防止第三方修改版本冒用项目身份、未经授权搬运原创内容或误导用户，现向所有 Fork 本仓库、进行二次开发、重新打包或分发衍生客户端的个人及组织，郑重声明以下要求：

**一、超过 20 人规模的 Fork 与二次开发须提前获准**

无论是**参与开发的人数**，还是**面向的用户及分发规模**，只要涉及**超过 20 人**，在进行 Fork 或二次开发前，必须先通过本仓库的 **GitHub Issue** 与 QmClient 团队取得联系，并在获得明确同意后方可开展。

即使获得二次开发许可，除团队另行书面授权外，仍须严格遵守本声明及上述原创代码、美术资源版权条款。

**二、必须移除与 QmClient 官方远程服务器的通信**

所有 Fork 及二次开发项目，必须移除与 QmClient 官方远程服务器及相关接口通信的代码和配置，包括接口请求、数据上报、更新检查、公告获取、长连接等相关内容。需要使用相应功能的，应自行部署并维护独立服务。

不得擅自沿用官方服务地址、接入凭据或认证信息，不得通过代理转发、伪造客户端身份等方式继续接入。仅隐藏入口、默认关闭功能或修改界面显示，不视为完成移除。

**三、衍生项目必须使用独立名称与标识，并清理美术资源**

衍生客户端必须使用自己的项目名称、图标、版本标识及发布身份，并彻底移除或替换 `data/qmclient` 目录下的所有美术资源。未经明确授权，不得将“QM”“QmClient”“Qm 客户端”等名称、简称，以及本项目的 Logo、图标、启动画面和其他品牌资源，用作衍生客户端的名称、标识或宣传背书。

不得以“QmClient 增强版”“QmClient 内部版”“官方分支”“作者授权”等表述进行误导性宣传，也不得通过增加前后缀、变更大小写等方式，使用户误认为其属于 QmClient 官方版本。

**四、必须清理 `Version.cpp` 中的 QM 相关内容**

除注释外，`Version.cpp` 内不得保留任何与 QM／QmClient 有关的代码或标识，包括相关宏定义、常量、字符串、版本信息、客户端身份及官方服务关联内容。

衍生版本必须填写自身真实、独立的版本与身份信息，不得通过转移代码、字符串拼接或其他方式规避清理要求，更不得继续向用户或服务器标识为 QmClient 官方客户端。

**五、严正反对将本仓库用于任何作弊开发**

QmClient 坚决反对任何个人或组织利用本仓库开发、集成、发布、销售或传播包含作弊功能的客户端、插件、脚本及其他衍生内容，对此不予认可、背书或官方支持。

**严禁在添加作弊功能后，仍以 QM／QmClient 的名称发布、传播或宣传。** 无论修改规模大小、是否收费、是否公开发布，均不得借用本项目的名称、品牌资源、作者身份或官方服务为作弊内容获取信任。

QmClient 官方社区严禁发布、推广、交易或传播任何作弊内容。第三方加入的作弊功能及相关行为，不代表 QmClient 项目及维护者的立场。

**六、立即自查整改、侵权追责与社区监督**

请所有相关开发者立即检查已有仓库、构建产物、发布页面和宣传内容。存在未经许可擅自抄袭或 AI 洗稿复刻原创代码与设计、盗用美术资源、冒用名称、保留官方服务器通信、伪装官方版本或传播作弊内容等情况的，应立即停止相关行为，并完成代码与资源清理、通信移除、独立命名及版本标识替换。

对经核实存在上述侵权或违规行为的个人或项目，QmClient 团队将视情况采取清理群内内容、移出官方社区、限制其接入 QmClient 官方服务等措施，并**保留向 GitHub 及相关平台发起 DMCA 下架投诉及进一步追究法律责任的权利**。

欢迎广大玩家与社区成员共同监督。如发现未经授权的搬运、AI 洗稿拼凑、盗用画师美术资源或冒用身份的衍生客户端，欢迎通过本仓库的 **GitHub Issue** 向团队反馈。

本公告不变更上游代码的既有许可证。清理品牌标识与原创内容时，仍须按照适用许可证保留上游项目的必要版权、许可及来源声明；客观说明代码来源，不得被用于暗示官方授权或认可。

**第三方修改版本必须以自己的身份发布，并对自己的修改和行为负责。QmClient 不接受任何人将作弊功能冠以本项目之名，亦不接受任何未经授权的抄袭与糟践。**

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

<a id="build"></a>

## 构建

### Windows

使用仓库自带的包装脚本，即使在普通的 PowerShell 或 `cmd.exe` 会话中，也能确保 `cmake` 在正确配置的 MSVC 开发环境中运行：

```bat
qmclient_scripts/cmake-windows.cmd -S . -B cmake-build-fast
qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target game-client -j 8
```

### macOS / Linux / 已初始化的开发环境

```sh
cmake -S . -B cmake-build-fast
cmake --build cmake-build-fast --target game-client -j 8
```

<a id="test"></a>

## 测试

### Windows

```bat
qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target run_cxx_tests
qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target run_rust_tests
qmclient_scripts/cmake-windows.cmd --build cmake-build-fast --target run_tests
```

### macOS / Linux / 已初始化的开发环境

```sh
cmake --build cmake-build-fast --target run_cxx_tests
cmake --build cmake-build-fast --target run_rust_tests
cmake --build cmake-build-fast --target run_tests
```

<a id="thanks"></a>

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

本项目基于 DDNet 和 TaterClient 构建，**仅 DDNet 与 TaterClient 的上游代码沿用 zlib/libpng 许可证**。

**QmClient 的原创代码以及 `data/qmclient` 目录下的所有美术资源均不适用上述开源许可证，保留所有权利。** 任何修改版本均须明确标注来源，不得歪曲原作者身份，且不得违反本仓库的版权与衍生客户端声明。
