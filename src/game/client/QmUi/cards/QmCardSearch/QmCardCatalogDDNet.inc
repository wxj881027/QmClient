// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_ddnet_background[] = {
		{Localizable("Entities background color"), nullptr, "实体层背景颜色"},
		{Localizable("Map"), nullptr, "地图"},
		{Localizable("Regular background color"), nullptr, "原图层背景颜色"},
		{Localizable("Show tiles layers from BG map"), nullptr, "显示实体层背景地图的图块层"},
		{Localizable("Use current map as background"), nullptr, "使用当前地图作为实体层背景地图"},
		{nullptr, "cl_background_color", nullptr},
		{nullptr, "cl_background_entities", nullptr},
		{nullptr, "cl_background_entities_color", nullptr},
		{nullptr, "cl_background_show_tiles_layers", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("deck:ddnet-background", deck_ddnet_background);
}

// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_ddnet_demo[] = {
		{Localizable("Default length"), nullptr, "默认时长"},
		{Localizable("ESC replay minutes"), nullptr, "ESC 保存回放分钟数"},
		{Localizable("Enable ghost"), nullptr, "启用影子"},
		{Localizable("Show ghost direction"), nullptr, "显示影子朝向"},
		{Localizable("Enable replays"), nullptr, "启用短时回放"},
		{Localizable("Only save improvements"), nullptr, "只保存更佳记录"},
		{Localizable("Opacity"), nullptr, "不透明度"},
		{Localizable("Save ghost"), nullptr, "保存影子"},
		{Localizable("Save the best demo of each race"), nullptr, "保存每场游戏最佳记录的回放"},
		{Localizable("Show ghost"), nullptr, "显示幽灵"},
		{Localizable("Show a ghost of your best time after crossing the start line"), nullptr, "越过起跑线后显示最佳成绩的影子 Tee"},
		{nullptr, "cl_auto_race_record", nullptr},
		{nullptr, "cl_esc_replay_length_minutes", nullptr},
		{nullptr, "cl_race_ghost", nullptr},
		{nullptr, "qm_rank_ghost_show_direction", nullptr},
		{nullptr, "cl_race_ghost_alpha", nullptr},
		{nullptr, "cl_race_ghost_save_best", nullptr},
		{nullptr, "cl_race_save_ghost", nullptr},
		{nullptr, "cl_race_show_ghost", nullptr},
		{nullptr, "cl_replay_length", nullptr},
		{nullptr, "cl_replays", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("deck:ddnet-demo", deck_ddnet_demo);
}

// 声明式搜索索引：自渲染外观与分层不透明度已拆成两张卡片。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_appearance_entity_render[] = {
		{Localizable("Entity render style"), nullptr, "实体渲染样式"},
		{Localizable("Follow entity skin"), nullptr, "跟随实体皮肤"},
		{Localizable("Procedural fill"), nullptr, "程序化填充"},
		{"A - Solid", nullptr, "现行纯色"},
		{"B - Enamel", nullptr, "Enamel 重绘"},
		{Localizable("Entity motion"), nullptr, "实体动效"},
		{Localizable("Off"), nullptr, "关闭"},
		{Localizable("Standard"), nullptr, "标准"},
		{Localizable("Enhanced"), nullptr, "强化"},
		{Localizable("Rounded outer corners"), nullptr, "圆角"},
		{Localizable("Custom outline colors"), nullptr, "自定义边框颜色"},
		{Localizable("Use one outline color"), "qm_entity_unified_outline_color", "统一边框颜色"},
		{Localizable("Common outline color"), "qm_entity_outline_color", "公共边框颜色"},
		{Localizable("Entity layer preview"), nullptr, "实体层预览 墙体 冻结 水 解冻 死亡 传送"},
		{Localizable("Background color"), "qm_entity_preview_background_color", "预览背景颜色"},
		{Localizable("Width"), "qm_entity_surface_outline_width", "边框粗细 描边宽度"},
		{Localizable("Wall fill opacity"), nullptr, "墙体填充不透明度"},
		{Localizable("Hookable wall fill color"), nullptr, "可钩墙体填充颜色"},
		{Localizable("Unhookable wall fill color"), nullptr, "不可钩墙体填充颜色"},
		{Localizable("Show text entities"), nullptr, "显示文本实体"},
		{Localizable("Size"), nullptr, "大小"},
		{nullptr, "qm_entity_render_style", nullptr},
		{nullptr, "qm_entity_motion_level", nullptr},
		{nullptr, "qm_entity_custom_outline_colors", nullptr},
		{Localizable("Pulse"), "qm_entity_effect_wall_solid", "可钩墙体边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_wall_nohook", "不可钩墙体边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_death", "自杀区域边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_freeze", "冻结区域边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_deep_freeze", "深冻区域边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_unfreeze", "解冻区域边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_deep_unfreeze", "深解冻区域边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_start", "起点边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_finish", "终点边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_tele_in", "传送入口边框光晕 呼吸脉冲"},
		{Localizable("Pulse"), "qm_entity_effect_tele_out", "传送出口边框光晕 呼吸脉冲"},
		{nullptr, "qm_entity_tele_color", nullptr},
		{Localizable("Teleporter entrance"), nullptr, "传送入口"},
		{Localizable("Teleporter exit"), "qm_entity_tele_exit_color", "传送出口"},
		{nullptr, "qm_entity_freeze_color", nullptr},
		{nullptr, "qm_entity_rounded_corners", nullptr},
		{nullptr, "qm_entity_wall_alpha", nullptr},
		{nullptr, "qm_entity_wall_color_solid", nullptr},
		{nullptr, "qm_entity_wall_color_nohook", nullptr},
		{nullptr, "cl_text_entities", nullptr},
		{nullptr, "cl_text_entities_size", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("deck:appearance-entity-render", deck_appearance_entity_render);
}

namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_appearance_entity_preview[] = {
		{Localizable("Entity layer preview"), nullptr, "实体层预览 墙体 冻结 水 解冻 死亡 传送"},
		{Localizable("Background color"), "qm_entity_preview_background_color", "预览背景颜色"},
		{nullptr, "qm_entity_preview_background_color", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("deck:appearance-entity-preview", deck_appearance_entity_preview);
}

namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_qm_entity_overlay[] = {
		{Localizable("Overlay entities"), "cl_overlay_entities", "显示实体层 实体层不透明度 叠层不透明度"},
		{Localizable("CP opacity"), nullptr, "CP 点不透明度"},
		{Localizable("Death opacity"), nullptr, "死亡不透明度"},
		{Localizable("Deep freeze opacity"), nullptr, "深度冻结不透明度"},
		{Localizable("Deep unfreeze opacity"), nullptr, "深度解冻不透明度"},
		{Localizable("Freeze opacity"), nullptr, "冻结不透明度"},
		{Localizable("Freeze tile color"), nullptr, "冻结颜色"},
		{Localizable("Switch opacity"), nullptr, "开关不透明度"},
		{Localizable("Teleport opacity"), nullptr, "传送不透明度"},
		{Localizable("Unfreeze opacity"), nullptr, "解冻不透明度"},
		{nullptr, "qm_entity_overlay_death_alpha", nullptr},
		{nullptr, "qm_entity_overlay_deep_freeze_alpha", nullptr},
		{nullptr, "qm_entity_overlay_deep_unfreeze_alpha", nullptr},
		{nullptr, "qm_entity_overlay_freeze_color", nullptr},
		{nullptr, "qm_entity_overlay_freeze_alpha", nullptr},
		{nullptr, "qm_entity_overlay_switch_alpha", nullptr},
		{nullptr, "qm_entity_overlay_tele_alpha", nullptr},
		{nullptr, "qm_entity_overlay_tele_checkpoint_alpha", nullptr},
		{nullptr, "qm_entity_overlay_unfreeze_alpha", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("qm:entity_overlay", qm_entity_overlay);
}

// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_ddnet_gameplay[] = {
		{Localizable("Other players' shadow opacity"), nullptr, "其他玩家的影子不透明度"},
		{Localizable("Opacity of other teams' tees and name plates"), nullptr, "其他队伍 Tee 与名牌的不透明度"},
		{Localizable("Default zoom"), nullptr, "默认缩放"},
		{Localizable("Quads are used for background decoration"), nullptr, "显示用作背景装饰的贴图"},
		{Localizable("Show background quads"), nullptr, "显示背景贴图"},
		{Localizable("Show others"), nullptr, "显示其他玩家"},
		{Localizable("Show others (own team only)"), nullptr, "仅显示同队伍"},
		{nullptr, "cl_default_zoom", nullptr},
		{nullptr, "cl_show_others", nullptr},
		{nullptr, "cl_show_others_alpha", nullptr},
		{nullptr, "cl_showquads", nullptr},
		{nullptr, "cl_smooth_zoom_time", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("deck:ddnet-gameplay", deck_ddnet_gameplay);
}

// 声明式搜索索引：DDNet 页「网络补偿」子页签的客户端预测卡。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_ddnet_prediction[] = {
		{Localizable("AntiPing (latency compensation)"), nullptr, "延迟补偿（AntiPing）"},
		{Localizable("AntiPing: predict grenade path"), nullptr, "延迟补偿：预测榴弹枪路径"},
		{Localizable("AntiPing: predict other players"), nullptr, "延迟补偿：预测其他玩家"},
		{Localizable("AntiPing: predict weapons"), nullptr, "延迟补偿：预测武器"},
		{Localizable("Predict events (experimental)"), nullptr, "预测事件（实验性）"},
		{Localizable("Sounds and particles"), nullptr, "声音与粒子效果"},
		{Localizable("Prediction margin"), "cl_prediction_margin", "预测余量 预测边距 prediction margin 旧名"},
		{Localizable("Smooth prediction margin"), nullptr, "平滑预测余量"},
		{Localizable("Predict other tees and projectiles locally to show movement sooner. Their positions may shift when server updates arrive."), nullptr, "尝试预测其他实体来降低高延迟带来的卡顿感"},
		{Localizable("Upstream redundancy (experimental)"), nullptr, "上行冗余发送（实验性）"},
		{Localizable("Maximum packet copies"), nullptr, "最大包份数"},
		{Localizable("Experimental: without KCP and with PingEx support, use main connection probe reply statistics to add copies to subsequent outgoing UDP packets. Upload traffic may triple; download loss and late duplicates can still cause problems."), nullptr, "按主连接探测回复统计为后续 UDP 包添加副本，上传流量可能翻三倍"},
		{Localizable("Prioritize game traffic (QoS, Windows only)"), nullptr, "优先游戏流量（QoS，仅 Windows）"},
		{Localizable("Best-effort DSCP marking of the game connection; may be ignored by routers"), nullptr, "尽力而为的 DSCP 标记；路由器可能不识别"},
		{nullptr, "cl_antiping", nullptr},
		{nullptr, "cl_antiping_grenade", nullptr},
		{nullptr, "cl_antiping_players", nullptr},
		{nullptr, "cl_antiping_weapons", nullptr},
		{nullptr, "cl_predict_events", nullptr},
		{nullptr, "qm_net_qos", nullptr},
		{nullptr, "qm_prediction_margin_smooth", nullptr},
		{nullptr, "qm_upstream_redundancy", nullptr},
		{nullptr, "qm_upstream_redundancy_max_copies", nullptr},
		{Localizable("Base prediction margin"), nullptr, "基础预测量"},
	};
	QM_CARD_SEARCH_REGISTER("deck:ddnet-prediction", deck_ddnet_prediction);
}

// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_ddnet_miscellaneous[] = {
		{Localizable("Chat command (e.g. showall 1)"), nullptr, "聊天指令（例如：showall 1）"},
		{Localizable("Run on join"), "cl_run_on_join", "进入时执行"},
		{Localizable("Delay"), "qm_execute_on_join_delay", "延迟"},
		{Localizable("Execute before connecting"), "qm_execute_on_connect", "连接前执行"},
		{Localizable("Execute on connect"), "qm_execute_on_join", "连接时执行"},
		{Localizable("New random timeout code"), nullptr, "生成随机超时码"},
		{Localizable("Unregister protocol and file extensions"), nullptr, "取消注册协议与文件扩展名"},
	};
	QM_CARD_SEARCH_REGISTER("deck:ddnet-miscellaneous", deck_ddnet_miscellaneous);
}
