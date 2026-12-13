<h1 align="center">QmClient · 栖梦客户端</h1>

<p align="center">基于 DDNet 和 TaterClient 的定制客户端</p>

<p align="center">
  <a href="https://github.com/wxj881027/QmClient/releases/latest"><img src=".github/readme/stable-zh.svg" height="44" alt="下载正式版"></a>
  <a href="https://github.com/wxj881027/QmClient/releases"><img src=".github/readme/releases-zh.svg" height="44" alt="预览版与更新记录"></a>
  <a href="https://qm.qq.com/cgi-bin/qm/qr?k=ntqdhb9_nB5GeWBo8IVMZoypYmbMwCQ1&amp;jump_from=webapi&amp;authKey=e4HiooMF/hxk8UZhTv8qDu7/8bZ9e3xc7rZYaLlyeifWglGT9KDchsQ7zjpinDr7"><img src=".github/readme/qq.svg" height="44" alt="加入 QQ 群 1076765929"></a>
</p>

<p align="center">
  <a href="#下载与启动">安装</a> &nbsp;·&nbsp;
  <a href="#地图工坊">地图工坊</a> &nbsp;·&nbsp;
  <a href="#社区与反馈">反馈</a> &nbsp;·&nbsp;
  <a href="#从源码构建">构建</a> &nbsp;·&nbsp;
  <a href="README_en.md" lang="en">English</a>
</p>

## 下载与启动

日常跑图推荐[正式版](https://github.com/wxj881027/QmClient/releases/latest)。想试新功能，在[发布列表](https://github.com/wxj881027/QmClient/releases)中找标有 **Pre-release** 的预览版。展开 **Assets** 选择安装包。

<details>
<summary><strong>Windows</strong> · x64、ARM64 和免安装压缩包</summary>

- 压缩包 `.zip` 或 `.7z` 需要完整解压，再运行 `DDNet.exe`。
- 如果该版本提供安装包，x64 选 `QmClient-Setup.exe`，ARM64 选 `QmClient-Setup-arm64.exe`。

</details>

<details>
<summary><strong>macOS、Linux 和 Android</strong> · 文件选择</summary>

- **macOS** 打开 `.dmg`，将应用拖到「应用程序」文件夹。
- **Linux** 选择与 Ubuntu 版本匹配的 `.tar.xz`，解压后运行 `DDNet`。
- **Android** 下载通用包 `QmClient-android.apk`，用于移动端观战。

</details>

## 跑图时的 HUD

在 **设置 → 搜索** 输入关键词，直接在卡片上调整。

- **机关门还剩几秒？** 搜 `开关倒计时`，让它跟随 Tee、显示在灵动岛，或两处同时显示。
- **这张图跑了多远？** 搜 `地图进度条`，按 Gores 检查点查看进度，位置可以自己选。
- **这次快了多少？** 搜 `结算卡`，过线后在灵动岛查看用时，对比已有的个人最佳成绩。

<details>
<summary><strong>更多设置</strong> · 钩子辅助线、队友冻结提醒和歌词</summary>

| 搜索词 | 在卡片里调整 |
| --- | --- |
| `钩子辅助线` | 给可钩、不可钩和命中 Tee 三种结果分别配色，调整线宽后看预览。 |
| `灵动岛` | 开启「只剩我没冻住时提醒我」，自定义提醒内容。 |
| `歌词` | 启用歌词并选择音乐来源，在灵动岛看当前一句，或让歌词浮在地图上。 |

</details>

<sub>以上功能以 <code>master</code> 分支为准。找不到结算卡或冻结提醒时，先在「灵动岛」里关闭「使用原始样式」。</sub>

## 地图工坊

在地图工坊设好图形尺寸，点击画布就能反复盖印。想复用一段地形，框选后按 <kbd>Enter</kbd> 复制到画笔，再到新位置放下。

<details>
<summary><strong>分享截图</strong> · 加上地图名、时间或自己的 Logo</summary>

从截图列表打开「水印编辑器」，调整水印后选择「另存 PNG 副本」，原图会保留。

</details>

## 社区与反馈

[加入 QQ 群](https://qm.qq.com/cgi-bin/qm/qr?k=ntqdhb9_nB5GeWBo8IVMZoypYmbMwCQ1&jump_from=webapi&authKey=e4HiooMF/hxk8UZhTv8qDu7/8bZ9e3xc7rZYaLlyeifWglGT9KDchsQ7zjpinDr7) · `1076765929`　找队友，聊跑图。

[查看已有讨论](https://github.com/wxj881027/QmClient/issues) &nbsp; / &nbsp; [报告 Bug](https://github.com/wxj881027/QmClient/issues/new?template=01-bug-report.yml) &nbsp; / &nbsp; [提出建议](https://github.com/wxj881027/QmClient/issues/new?template=02-feature-request.yml)

## 版权与 Fork

欢迎 Fork QmClient、阅读源码、交流实现思路。你可以在本地编译、修改和测试客户端供个人使用，也可以通过 Pull Request 把改动提交给我们。**这些操作无需事先申请，也没有人数限制。**

> **我们坚决反对并公开批评 Fork QmClient 后加入作弊功能的做法。** 即使改了名字、免费分享，或只在小范围内使用，我们的立场也一样。

<details>
<summary><strong>反作弊与社区规则</strong></summary>

在 DDNet 里，一支队伍可能要花几个小时才能跑完一张图。靠作弊取得成绩，对认真练习、互相配合的玩家不公平。借用 QmClient 的名字推广作弊版本，还会让人误以为项目的开发者和画师支持这种做法。

禁止以 QmClient 的名义发布或宣传作弊客户端、插件或脚本。我们不为这类版本提供支持，官方社区也禁止发布、推广和交易作弊内容。

</details>

<details>
<summary><strong>代码与美术资源</strong></summary>

- **原创代码**的著作权归各自作者所有。欢迎在其他项目中独立实现类似功能。如果要把 QmClient 原创代码复制或移植到其他项目、对外分发包含这些代码的衍生客户端，或将这些代码用于商业用途，请先取得相应权利人的书面许可。
- **原创美术**的版权归各自画师所有。未经画师许可，请勿从 `data/qmclient` 提取、修改或单独分发原创美术资源，也不得将其用于其他项目、商业用途或 AI 训练。
- **上游代码和第三方资源**沿用各自的许可证。以上说明不改变已有授权。详见 [license.txt](license.txt)。

</details>

<details>
<summary><strong>发布衍生客户端前</strong></summary>

仅为学习、个人使用或提交 PR 而 Fork 仓库，我们不要求改名或清理资源。要把修改版作为独立客户端对外发布，请先取得所需授权，并遵守以下要求。

1. **说明来源和改动。** 保留适用许可证要求的版权与许可声明，标明基于 QmClient 修改，并说明由谁维护。
2. **使用自己的项目身份。** 更换名称、图标和版本标识，移除或替换未经授权的原创美术。客户端、发布页和宣传材料都应明确这是第三方版本，不能冒充官方或暗示团队背书。
3. **使用独立服务。** 移除连接 QmClient 官方服务的代码与配置，包括更新检查、公告、数据上报和长连接。需要这些功能时请自行部署服务。不得沿用官方凭据或通过代理接入官方服务。

第三方版本由发布者负责维护。发现冒用官方身份、盗用美术或借项目名义传播作弊内容的情况，欢迎通过 [GitHub Issues](https://github.com/wxj881027/QmClient/issues) 反馈。

</details>

## 从源码构建

<details>
<summary><strong>准备环境与拉取源码</strong></summary>

先安装 Git、CMake、Ninja、Rust（含 Cargo）和 Python 3。在构建所用的 Python 环境中安装 `fonttools` 和 `Pillow`。

```sh
git clone --recurse-submodules https://github.com/wxj881027/QmClient.git
cd QmClient
```

已有仓库可在根目录运行 `git submodule update --init --recursive`，补齐 `ddnet-libs` 和 `vendor/minhook`。

</details>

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

[查看所有代码贡献者](https://github.com/wxj881027/QmClient/graphs/contributors)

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
