<h1 align="center">
  <img src="data/qmclient/gui_logo.png" alt="QmClient" width="460"><br>
  QmClient · 栖梦客户端
</h1>

<p align="center">
  基于 DDNet 和 TaterClient 的定制客户端。<br>
  让机关门倒计时跟着 Tee 走，在灵动岛看 Gores 进度和通关成绩。
</p>

<p align="center">
  <strong><a href="https://github.com/wxj881027/QmClient/releases/latest">下载正式版</a></strong> ·
  <a href="https://github.com/wxj881027/QmClient/releases">预览版与更新记录</a> ·
  <a href="https://github.com/wxj881027/QmClient/issues/new/choose">反馈问题</a> ·
  <a href="#从源码构建">从源码构建</a> ·
  <a href="#版权与衍生版本">版权与 Fork</a> ·
  <a href="README_en.md" lang="en">English</a>
</p>

## 下载与启动

日常跑图推荐用[正式版](https://github.com/wxj881027/QmClient/releases/latest)。想试新功能，可以在[发布列表](https://github.com/wxj881027/QmClient/releases)里找标有 **Pre-release** 的预览版。

在发布页展开 **Assets**，按系统选择文件。

| 系统 | 下载与启动 |
| --- | --- |
| Windows | 下载 `.zip` 或 `.7z` 后，完整解压并运行 `DDNet.exe`。如果该版本提供安装包，x64 选 `QmClient-Setup.exe`，ARM64 选 `QmClient-Setup-arm64.exe`。 |
| macOS | 打开 `.dmg`，将应用拖到「应用程序」文件夹。 |
| Linux | 选择与 Ubuntu 版本匹配的 `.tar.xz`，解压后运行 `DDNet`。 |
| Android | 下载通用包 `QmClient-android.apk`，用于移动端观战。 |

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

## 版权与衍生版本

本项目基于 DDNet 和 TaterClient 构建，**仅 DDNet 与 TaterClient 的上游代码沿用 zlib/libpng 许可证**。

**QmClient 的原创代码以及 `data/qmclient` 目录下的所有美术资源均不适用上述开源许可证，保留所有权利。** 任何修改版本均须明确标注来源，不得歪曲原作者身份，且不得违反本仓库的版权与衍生客户端声明。

上游许可见 [license.txt](license.txt)。计划 Fork 或二次开发时，请先阅读下方两份声明。参与开发人数或面向的用户及分发规模超过 **20 人**，须事先通过 [GitHub Issue](https://github.com/wxj881027/QmClient/issues/new/choose) 联系团队并获得明确同意。

<details>
<summary><strong>原创代码、美术资源与创作立场声明</strong></summary>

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

</details>

<details>
<summary><strong>Fork 与衍生客户端声明</strong></summary>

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

> 声明第四条提到的文件名是 `Version.cpp`。当前仓库在 [src/game/version.h](src/game/version.h) 中定义客户端名称和版本号。

</details>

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

## 致谢

感谢每一位提交代码、实机测试、反馈问题、提出建议和捐赠支持的朋友。

[![QmClient 贡献者](https://contrib.rocks/image?repo=wxj881027/QmClient)](https://github.com/wxj881027/QmClient/graphs/contributors)

感谢 Magnus Auvinen（Teeworlds）、Shereef Marzouk（DDRace）、Dennis Felsing（DDNet），以及 DDNet、Teeworlds、DDRace、TaterClient、RClient、Best Client 和 Cactus Client 的所有贡献者。

<details>
<summary><strong>音乐与歌词项目</strong></summary>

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
