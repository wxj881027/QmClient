// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_general_client[] = {
		{Localizable("Skip the main menu"), nullptr, "启动时跳过主菜单页面 跳过主菜单"},
		{Localizable("Themes directory"), nullptr, "主题目录"},
		{nullptr, "cl_menu_map", nullptr},
		{nullptr, "cl_skip_start_menu", nullptr},
		{Localizable("Checking Steam..."), nullptr, "正在检测 Steam…"},
		{Localizable("e.g. D:\\Steam\\steam.exe"), "qm_steam_client_path", "Steam 路径示例 输入框提示 steam.exe 路径 启动参数"},
		{Localizable("Launch Steam automatically when starting externally"), "qm_steam_auto_launch", "从外部启动时自动启动 Steam"},
		{Localizable("Manual Steam path is invalid; using automatic detection"), nullptr, "手动填写的 Steam 路径无效，已使用自动检测"},
		{Localizable("Steam client path (leave empty to detect automatically)"), "qm_steam_client_path", "Steam 客户端路径（留空自动检测）"},
		{Localizable("Steam is installed"), nullptr, "Steam 已安装"},
		{Localizable("Steam is installed but not running"), nullptr, "Steam 已安装，尚未启动"},
		{Localizable("Steam is running"), nullptr, "Steam 已运行"},
		{Localizable("Steam not found"), nullptr, "未找到 Steam"},
	};
	QM_CARD_SEARCH_REGISTER("deck:general-client", deck_general_client);

	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_qm_feature_modules[] = {
		{Localizable("Performance preset"), nullptr, "性能预设 性能模式 xingneng yushe"},
		{Localizable("Full experience"), nullptr, "完整体验 恢复原组合"},
		{Localizable("Balanced"), nullptr, "均衡模式"},
		{Localizable("Lightweight"), nullptr, "轻量模式"},
		{Localizable("Competitive"), nullptr, "竞技模式 jingji moshi"},
		{Localizable("Custom"), nullptr, "自定义"},
		{Localizable("Enable 3D background particles"), "qm_3d_particles", "3D 背景粒子"},
		{Localizable("Enable voice"), "qm_voice_enable", "语音聊天"},
		{Localizable("Enable system media control"), "qm_smtc_enable", "系统媒体控制 SMTC MPRIS"},
		{Localizable("Enable lyrics"), "qm_lyrics_enable", "歌词"},
		{Localizable("Enable tee trails"), "qm_tee_trail", "启用 Tee 拖尾 角色拖尾 移动拖尾"},
		{Localizable("Enable Dynamic Island"), "qm_hud_island_enabled", "启用灵动岛 灵动岛 旧版 HUD 原始样式"},
		{Localizable("Enable backdrop blur"), "qm_gaussian_blur", "启用背景模糊 高斯模糊 背板模糊"},
		{Localizable("Enable focus glow"), "qm_ui_focus_glow", "启用聚焦光晕 输入框焦点光晕"},
		{Localizable("Team tee glow"), "qm_team_tee_glow", "队伍 Tee 外发光 队伍角色光晕"},
	};
	QM_CARD_SEARCH_REGISTER("qm:feature_modules", qm_feature_modules);
}

// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_general_update[] = {
		{Localizable("Update channel"), "qm_update_preview_channel", "更新通道 正式版 预览"},
		{Localizable("Check for updates automatically"), "qm_update_auto_check", "自动检查更新"},
		{Localizable("Install downloaded updates when quitting"), "qm_update_install_on_exit", "退出时自动更新客户端 退出安装更新"},
		{Localizable("Check for updates"), nullptr, "检查更新"},
	};
	QM_CARD_SEARCH_REGISTER("deck:general-update", deck_general_update);
}

// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_general_game[] = {
		{Localizable("Dynamic Camera"), nullptr, "动态视野"},
		{Localizable("Smooth Dynamic Camera"), nullptr, "平滑动态视野"},
		{Localizable("Switch weapon on pickup"), nullptr, "拾取武器时自动装备"},
		{Localizable("Switch weapon when out of ammo"), nullptr, "子弹打空时自动切换武器"},
		{nullptr, "cl_autoswitch_weapons", nullptr},
		{nullptr, "cl_autoswitch_weapons_out_of_ammo", nullptr},
		{Localizable("Respawn default weapon (when owned)"), "qm_spawn_weapon", "出生默认武器 重生默认武器"},
		{nullptr, "cl_dyncam", nullptr},
		{nullptr, "cl_dyncam_smoothness", nullptr},
		{nullptr, "cl_dyncam_stabilizing", nullptr},
		{nullptr, "cl_mouse_followfactor", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("deck:general-game", deck_general_game);
}

// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_general_language[] = {
		{Localizable("Follow system language"), "qm_language_follow_system", "跟随系统语言 系统语言 默认语言"},
		{Localizable("Language"), nullptr, "语言"},
		{nullptr, "cl_languagefile", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("deck:general-language", deck_general_language);
}

// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_general_recording[] = {
#if defined(CONF_FAMILY_WINDOWS)
		{Localizable("Automatically copy manual screenshots to clipboard"), "qm_screenshot_clipboard", "手动截图 自动复制 剪贴板 剪切板 F10 clipboard screenshot"},
#endif
		{Localizable("Automatically add a watermark to screenshots"), nullptr, "截图自动水印 时间戳 地图名 自定义文本"},
		{Localizable("Custom watermark text"), nullptr, "截图水印文本"},
		{Localizable("Show timestamp on screenshots"), nullptr, "截图时间戳"},
		{Localizable("Show map name on screenshots"), nullptr, "截图地图名"},
		{Localizable("Watermark position"), nullptr, "截图水印位置"},
		{Localizable("Bottom left"), nullptr, "左下"},
		{Localizable("Bottom right"), nullptr, "右下"},
		{Localizable("Top left"), nullptr, "左上"},
		{Localizable("Top right"), nullptr, "右上"},
		{nullptr, "qm_screenshot_watermark", nullptr},
		{nullptr, "qm_screenshot_watermark_timestamp", nullptr},
		{nullptr, "qm_screenshot_watermark_map", nullptr},
		{nullptr, "qm_screenshot_watermark_position", nullptr},
		{nullptr, "qm_screenshot_watermark_text", nullptr},
		{Localizable("Automatically create statboard csv"), nullptr, "自动将计分板导出为 CSV 文件"},
		{Localizable("Automatically record demos"), nullptr, "自动录制回放"},
		{Localizable("Start recording only on connect"), "cl_auto_demo_on_connect", "整次连接录为一个回放"},
		{Localizable("Save the best demo of each race"), "cl_auto_race_record", "自动录制竞速最佳成绩回放"},
		{Localizable("Automatically take game over screenshot"), nullptr, "自动对游戏结束画面截图"},
		{Localizable("Automatically take statboard screenshot"), nullptr, "自动对计分板截图"},
		{Localizable("Max CSVs"), nullptr, "最大 CSV 数"},
		{Localizable("Max automatic screenshots"), nullptr, "最大自动截图数"},
		{Localizable("Max statboard screenshots"), nullptr, "最大计分板截图数"},
		{Localizable("Max demos"), nullptr, "最大回放数"},
		{Localizable("Demo directory"), "qm_demo_directory", "回放保存目录 路径 demos"},
		{Localizable("Video directory"), "qm_video_directory", "视频导出目录 路径 videos"},
		{Localizable("Screenshot directory"), "qm_screenshot_directory", "截图保存目录 路径 screenshots"},
		{Localizable("Ghosts directory"), "qm_ghost_directory", "影子目录 影子保存目录 路径 ghosts"},
		{nullptr, "cl_auto_csv", nullptr},
		{nullptr, "cl_auto_csv_max", nullptr},
		{nullptr, "cl_auto_demo_max", nullptr},
		{nullptr, "cl_auto_demo_record", nullptr},
		{nullptr, "cl_auto_screenshot", nullptr},
		{nullptr, "cl_auto_screenshot_max", nullptr},
		{nullptr, "cl_auto_statboard_screenshot", nullptr},
		{nullptr, "cl_auto_statboard_screenshot_max", nullptr},
		{nullptr, "qm_ghost_directory", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("deck:general-recording", deck_general_recording);
}

// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_tclient_info_files[] = {
		{Localizable("Configuration packages"), nullptr, "配置包 打包 qmconfig"},
		{Localizable("Export configuration package"), nullptr, "导出配置包"},
		{Localizable("Import configuration package"), nullptr, "导入 配置 恢复 bind cfg"},
		{Localizable("Bind Menus"), nullptr, "绑定菜单"},
		{Localizable("Settings file"), nullptr, "设置文件"},
		{Localizable("Saves file"), nullptr, "存档密码文件"},
		{Localizable("Config directory"), nullptr, "配置目录（cfg）"},
		{Localizable("Personal identities"), nullptr, "个人身份 配置文件"},
		{Localizable("War List"), nullptr, "敌对列表"},
		{Localizable("Settings, binds, profiles, chat binds and the war list are included. Select additional cfg files below."), nullptr, "包含设置、绑定、配置档、聊天绑定与敌对列表；可在下方额外选择 cfg 文件。"},
		{Localizable("Copy a .qmconfig file into the package folder, then refresh."), nullptr, "把 .qmconfig 复制到配置包目录后刷新。"},
		{Localizable("Remove"), nullptr, "移除"},
		{Localizable("Complete restore replaces the listed files. A backup is saved before importing. The client will restart."), nullptr, "完整恢复会替换列出的文件；导入前自动备份，客户端将重启。"},
		{Localizable("Replace settings, binds and the listed cfg files, then restart? The current configuration will be backed up first."), nullptr, "替换设置、绑定和列出的 cfg 文件并重启？当前配置会先备份。"},
		{Localizable("Select a configuration package to preview its contents."), nullptr, "选择一个配置包以预览内容。"},
	};
	QM_CARD_SEARCH_REGISTER("deck:tclient-info-files", deck_tclient_info_files);
}
