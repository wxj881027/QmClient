; 完整离线安装器；载荷只能来自普通客户端构建目录。
#ifndef SourceDir
  #error SourceDir must point to the normal client setup payload directory
#endif
#ifndef AppVersion
  #error AppVersion must contain the QmClient version
#endif
#ifndef OutputDir
  #error OutputDir must contain the output directory
#endif

#ifndef SetupAppId
  #define SetupAppId "{{2FA2A2F9-6225-480D-9B99-250032246A78}"
#endif
#ifndef SetupAppIdGuid
  #define SetupAppIdGuid "2FA2A2F9-6225-480D-9B99-250032246A78"
#endif
#ifndef SetupGroupName
  #define SetupGroupName "QmClient"
#endif

; 目标架构。x64 包用 x64compatible，ARM64 包必须用 arm64：
; 否则用户把 ARM64 包装到 x64 机器上也能"安装成功"，启动即失败。
#ifndef SetupArch
  #define SetupArch "x64compatible"
#endif

#if Pos("-preview.", AppVersion) > 0
  #define ProductName "QmClient Nightly"
#else
  #define ProductName "QmClient"
#endif

[Setup]
AppId={#SetupAppId}
AppName={#ProductName}
AppVersion={#AppVersion}
AppPublisher=QmClient
AppPublisherURL=https://github.com/wxj881027/QmClient
AppSupportURL=https://github.com/wxj881027/QmClient/issues
AppUpdatesURL=https://github.com/wxj881027/QmClient/releases
AppCopyright=Copyright (C) DDNet Team; QmClient fork modifications
; 系统设置的应用列表只显示名称；版本由 DisplayVersion 承担，不再重复“版本 X.Y”。
UninstallDisplayName={#ProductName}
DefaultDirName={localappdata}\Programs\QmClient
DefaultGroupName={#SetupGroupName}
; 自动更新走正常向导（updater 不再传 /SILENT）：跳过欢迎页，
; 目录页只在首次手动安装时出现，更新时已带 /DIR= 直接跳过。
DisableWelcomePage=yes
DisableDirPage=auto
PrivilegesRequired=lowest
ArchitecturesAllowed={#SetupArch}
ArchitecturesInstallIn64BitMode={#SetupArch}
MinVersion=10.0
LicenseFile={#SourceDir}\license.txt
OutputDir={#OutputDir}
OutputBaseFilename=QmClient-Setup
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
SetupIconFile=assets\setup-icon.ico
WizardImageFile=assets\wizard-side.png
WizardSmallImageFile=assets\wizard-small.png
UninstallDisplayIcon={app}\DDNet.exe
CloseApplications=yes
RestartApplications=no
DisableProgramGroupPage=yes
UsePreviousAppDir=yes
UsePreviousTasks=yes
UninstallLogMode=append

[Languages]
; 跟随系统语言：中文用项目自己的完整翻译，其它语言回落到英文并叠加
; QmClient-en.isl 里的项目专用文案（标题、任务页说明）。
Name: "zh_cn"; MessagesFile: "QmClient-zh_CN.isl"
; 繁体中文系统直接复用简体文案：构建脚本会把简体翻译复制一份、只把 LanguageID 改成
; $0404，这样 zh-TW 的自动检测能命中，不会因为匹配不到语言而掉到英文。
; 手工直接调用 iscc 时这个文件不存在，用 FileExists 跳过。
#ifndef ZhTwMessages
  #define ZhTwMessages "QmClient-zh_TW.isl"
#endif
#if FileExists(ZhTwMessages)
Name: "zh_tw"; MessagesFile: "{#ZhTwMessages}"
#endif
Name: "en"; MessagesFile: "compiler:Default.isl,QmClient-en.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked
#if SetupArch == "x64compatible"
Name: "mediahooks"; Description: "{cm:QmSetupInstallMediaHooks}"
#endif
Name: "tools"; Description: "{cm:QmSetupInstallTools}"; Flags: unchecked

[InstallDelete]
; 3.3 及更早版本随包的是 FFmpeg 7 与 SDL2；升级后运行时会换成 FFmpeg 9 与 SDL3，
; 旧 DLL 不删会和新运行时并排留在安装目录。只列已知旧文件名，不按通配符清目录。
Type: files; Name: "{app}\SDL2.dll"
Type: files; Name: "{app}\avcodec-61.dll"
Type: files; Name: "{app}\avformat-61.dll"
Type: files; Name: "{app}\avutil-59.dll"
Type: files; Name: "{app}\swresample-5.dll"
Type: files; Name: "{app}\swscale-8.dll"
Type: files; Name: "{app}\dbgcore.dll"
Type: files; Name: "{app}\dbghelp.dll"
Type: files; Name: "{app}\symsrv.dll"
#if SetupArch == "x64compatible"
Type: files; Name: "{app}\qm-nmt-helper.exe"; Tasks: not mediahooks
Type: files; Name: "{app}\qm-nmt-hook64.dll"; Tasks: not mediahooks
Type: files; Name: "{app}\qm-nmt-bootstrap.dll"; Tasks: not mediahooks
Type: files; Name: "{app}\qm-soda-helper.exe"; Tasks: not mediahooks
Type: files; Name: "{app}\qm-music-helper.exe"; Tasks: not mediahooks
#endif
Type: files; Name: "{app}\config_retrieve.exe"; Tasks: not tools
Type: files; Name: "{app}\config_store.exe"; Tasks: not tools
Type: files; Name: "{app}\demo_extract_chat.exe"; Tasks: not tools
Type: files; Name: "{app}\dilate.exe"; Tasks: not tools
Type: files; Name: "{app}\map_convert_07.exe"; Tasks: not tools
Type: files; Name: "{app}\map_diff.exe"; Tasks: not tools
Type: files; Name: "{app}\map_extract.exe"; Tasks: not tools
Type: files; Name: "{app}\map_find_env.exe"; Tasks: not tools
Type: files; Name: "{app}\map_generator.exe"; Tasks: not tools
Type: files; Name: "{app}\map_optimize.exe"; Tasks: not tools
Type: files; Name: "{app}\map_replace_area.exe"; Tasks: not tools
Type: files; Name: "{app}\map_replace_image.exe"; Tasks: not tools
Type: files; Name: "{app}\map_resave.exe"; Tasks: not tools
Type: files; Name: "{app}\map_test.exe"; Tasks: not tools
Type: files; Name: "{app}\stun.exe"; Tasks: not tools
Type: files; Name: "{app}\twping.exe"; Tasks: not tools
Type: files; Name: "{app}\unicode_confusables.exe"; Tasks: not tools
Type: files; Name: "{app}\uuid.exe"; Tasks: not tools
; 迁移商店索引和无损 WebP 后，仅删除已知旧随包资源。
Type: files; Name: "{app}\data\qmclient\font_catalog.json"
Type: files; Name: "{app}\data\qmclient\chat_emojis\agree.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\angry.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\awkward.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\cute.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\dead.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\hehe.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\insult.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\kneel.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\love.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\no.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\oppose.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\question.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\shocked.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\smell.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\support.png"
Type: files; Name: "{app}\data\qmclient\chat_emojis\surrender.png"
Type: files; Name: "{app}\data\qmclient\friendlinks\ddnet.png"
Type: files; Name: "{app}\data\qmclient\friendlinks\ddrace.png"
Type: files; Name: "{app}\data\qmclient\friendlinks\ddstats.png"
Type: files; Name: "{app}\data\qmclient\friendlinks\qmclient.png"
Type: files; Name: "{app}\data\qmclient\friendlinks\shengyan.png"
Type: files; Name: "{app}\data\qmclient\friendlinks\teedata.png"
; 精确清理已废弃的随包资源，保留玩家自行添加的文件。
Type: files; Name: "{app}\data\audio\qm_festive_haoyunlai.mp3"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_regular_msdf.json"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_regular_msdf.png"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_bold_msdf.json"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_bold_msdf.png"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_light_msdf.json"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_light_msdf.png"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_fill_msdf.json"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_fill_msdf.png"
Type: files; Name: "{app}\data\shader\textured_msdf.frag"
Type: files; Name: "{app}\data\shader\textured_msdf.vert"
Type: files; Name: "{app}\data\shader\vulkan\textured_msdf.frag"
Type: files; Name: "{app}\data\shader\vulkan\textured_msdf.vert"
Type: files; Name: "{app}\data\shader\vulkan\textured_msdf.frag.spv"
Type: files; Name: "{app}\data\shader\vulkan\textured_msdf.vert.spv"
; 只清理已知旧发布文件，不递归删除安装目录或用户资源。
Type: files; Name: "{app}\data\fonts\Phosphor\Phosphor-Duotone.ttf"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_duotone_msdf.json"
Type: files; Name: "{app}\data\qmclient\icons\qm_icons_duotone_msdf.png"
Type: files; Name: "{app}\data\fonts\NotoSansBalinese-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansBamum-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansBatak-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansEgyptianHieroglyphs-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansJavanese-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansOriya-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansSC-VF.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansTaiLe-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansThai-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansVai-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSansYi-Regular.ttf"
Type: files; Name: "{app}\data\fonts\NotoSerifTibetan-Regular.ttf"
Type: files; Name: "{app}\data\fonts\方正屏显雅宋.TTF"
Type: files; Name: "{app}\data\fonts\霞鹜新晰黑.ttf"
Type: files; Name: "{app}\data\fonts\霞鹜新致宋.ttf"
Type: files; Name: "{app}\data\fonts\Maple Mono Normal\MapleMonoNormal-CN-Bold.ttf"
Type: files; Name: "{app}\data\fonts\Maple Mono Normal\MapleMonoNormal-CN-Light.ttf"
Type: files; Name: "{app}\data\fonts\Maple Mono Normal\MapleMonoNormal-CN-Regular.ttf"
Type: files; Name: "{app}\data\fonts\Maple Mono Normal\LICENSE.txt"
Type: files; Name: "{app}\data\fonts\Maple Mono Normal\config.json"
Type: files; Name: "{app}\data\fonts\Ping Fang SC\PingFangSC-Light.ttf"
Type: files; Name: "{app}\data\fonts\Ping Fang SC\PingFangSC-Medium.ttf"
Type: files; Name: "{app}\data\fonts\Ping Fang SC\PingFangSC-Regular.ttf"
Type: files; Name: "{app}\data\fonts\Ping Fang SC\index.css"
Type: files; Name: "{app}\data\fonts\霞鹜文楷\LXGWWenKai-Light.ttf"
Type: files; Name: "{app}\data\fonts\霞鹜文楷\LXGWWenKai-Medium.ttf"
Type: files; Name: "{app}\data\fonts\霞鹜文楷\LXGWWenKai-Regular.ttf"
Type: files; Name: "{app}\data\fonts\霞鹜文楷\OFL.txt"
Type: files; Name: "{app}\data\qmclient\fonts\方正屏显雅宋.TTF"
Type: files; Name: "{app}\data\qmclient\fonts\霞鹜新晰黑.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\霞鹜新致宋.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\Maple Mono Normal\MapleMonoNormal-CN-Bold.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\Maple Mono Normal\MapleMonoNormal-CN-Light.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\Maple Mono Normal\MapleMonoNormal-CN-Regular.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\Maple Mono Normal\LICENSE.txt"
Type: files; Name: "{app}\data\qmclient\fonts\Maple Mono Normal\config.json"
Type: files; Name: "{app}\data\qmclient\fonts\Ping Fang SC\PingFangSC-Light.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\Ping Fang SC\PingFangSC-Medium.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\Ping Fang SC\PingFangSC-Regular.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\Ping Fang SC\index.css"
Type: files; Name: "{app}\data\qmclient\fonts\霞鹜文楷\LXGWWenKai-Light.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\霞鹜文楷\LXGWWenKai-Medium.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\霞鹜文楷\LXGWWenKai-Regular.ttf"
Type: files; Name: "{app}\data\qmclient\fonts\霞鹜文楷\OFL.txt"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "\storage.cfg,\QmClient-Uninstaller.exe,\qm-nmt-helper.exe,\qm-nmt-hook64.dll,\qm-nmt-bootstrap.dll,\qm-soda-helper.exe,\qm-music-helper.exe,\config_retrieve.exe,\config_store.exe,\demo_extract_chat.exe,\dilate.exe,\map_convert_07.exe,\map_diff.exe,\map_extract.exe,\map_find_env.exe,\map_generator.exe,\map_optimize.exe,\map_replace_area.exe,\map_replace_image.exe,\map_resave.exe,\map_test.exe,\stun.exe,\twping.exe,\unicode_confusables.exe,\uuid.exe"; Flags: ignoreversion recursesubdirs createallsubdirs
; ARM64 的客户端构建不生成这组 x64 音乐组件。
#if SetupArch == "x64compatible"
Source: "{#SourceDir}\qm-nmt-helper.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: mediahooks
Source: "{#SourceDir}\qm-nmt-hook64.dll"; DestDir: "{app}"; Flags: ignoreversion; Tasks: mediahooks
Source: "{#SourceDir}\qm-nmt-bootstrap.dll"; DestDir: "{app}"; Flags: ignoreversion; Tasks: mediahooks
Source: "{#SourceDir}\qm-soda-helper.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: mediahooks
Source: "{#SourceDir}\qm-music-helper.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: mediahooks
#endif
Source: "{#SourceDir}\config_retrieve.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\config_store.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\demo_extract_chat.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\dilate.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_convert_07.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_diff.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_extract.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_find_env.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_generator.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_optimize.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_replace_area.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_replace_image.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_resave.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\map_test.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\stun.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\twping.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\unicode_confusables.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
Source: "{#SourceDir}\uuid.exe"; DestDir: "{app}"; Flags: ignoreversion; Tasks: tools
; 卸载器在卸载过程中运行，必须由它自己清理；Inno 只删除其余载荷。
Source: "{#SourceDir}\QmClient-Uninstaller.exe"; DestDir: "{app}"; Flags: ignoreversion uninsneveruninstall
; 存储路径由玩家管理，覆盖安装和卸载都保留已有配置。
Source: "{#SourceDir}\storage.cfg"; DestDir: "{app}"; Flags: onlyifdoesntexist uninsneveruninstall

[Registry]
; 系统「应用和功能」必须调用自绘卸载器；Inno 生成的 unins000.exe 只作为无界面的卸载引擎。
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Uninstall\{#SetupAppId}_is1"; ValueType: string; ValueName: "UninstallString"; ValueData: """{app}\QmClient-Uninstaller.exe"""; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Uninstall\{#SetupAppId}_is1"; ValueType: string; ValueName: "QuietUninstallString"; ValueData: """{app}\QmClient-Uninstaller.exe"" /SILENT"; Flags: uninsdeletekey

[INI]
Filename: "{app}\QmClient-Setup.ini"; Section: "Setup"; Key: "Version"; String: "{#AppVersion}"; Flags: uninsdeleteentry uninsdeletesectionifempty

[UninstallDelete]
Type: files; Name: "{app}\QmClient-Setup.ini"

[Icons]
Name: "{group}\QmClient"; Filename: "{app}\DDNet.exe"; IconFilename: "{app}\QmClient-Uninstaller.exe"; WorkingDir: "{app}"
Name: "{group}\DDNet"; Filename: "{app}\DDNet.exe"; WorkingDir: "{app}"
Name: "{group}\DDNet Server"; Filename: "{app}\DDNet-Server.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\QmClient"; Filename: "{app}\DDNet.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
; 自动更新时隐藏这一项：更新器装完会自己把客户端拉起来。
Filename: "{app}\DDNet.exe"; Description: "{cm:LaunchProgram,QmClient}"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent; Check: not QmAutoUpdate

#include "native_bridge.iss"
