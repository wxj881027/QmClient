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
  <a href="#版权与-fork">版权与 Fork</a> ·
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
