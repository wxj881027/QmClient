// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_tclient_bind_wheel_editor[] = {
		{Localizable("Identity"), nullptr, "身份 皮肤 名称 战队"},
		{Localizable("Chat"), nullptr, "语录 聊天"},
		{Localizable("Assets"), nullptr, "资源 贴图 实体 背景 资源包"},
		{Localizable("Custom"), nullptr, "自定义 命令 bind cfg"},
		{Localizable("Wheel name"), nullptr, "轮盘名称 改名"},
		{Localizable("Wheel style"), nullptr, "轮盘样式 菜单类型"},
		{Localizable("Layout"), nullptr, "布局"},
		{Localizable("Wheel"), nullptr, "轮盘"},
		{Localizable("Panel"), nullptr, "面板 HUD"},
		{Localizable("Trigger key"), nullptr, "触发键 绑定键"},
		{Localizable("Title"), nullptr, "标题 名称"},
		{Localizable("Phrase"), nullptr, "语录 文本"},
		{Localizable("Chat phrase"), nullptr, "聊天内容 语录内容"},
		{Localizable("Name"), nullptr, "名称"},
		{Localizable("Command"), nullptr, "命令"},
		{Localizable("New wheel"), nullptr, "新建轮盘"},
		{Localizable("Delete wheel"), nullptr, "删除轮盘"},
		{Localizable("Migrate legacy"), nullptr, "迁移旧版"},
		{Localizable("Add entry"), nullptr, "添加项目 添加条目 添加命令"},
		{Localizable("Delete selected"), nullptr, "删除选中项"},
		{Localizable("Save"), nullptr, "保存"},
		{Localizable("Cancel"), nullptr, "取消"},
		{Localizable("Team chat"), nullptr, "队伍聊天"},
		{Localizable("No entries yet"), nullptr, "暂无条目"},
		{nullptr, "qm_bindwheel_layout", nullptr},
		{nullptr, "qm_reset_bindwheel_mouse", nullptr},
	};
	QM_CARD_SEARCH_REGISTER("deck:tclient-bind-wheel-editor", deck_tclient_bind_wheel_editor);
}

namespace
{
	constexpr size_t QM_PRACTICE_SEARCH_COUNT = [] {
		size_t Count = 14;
		for(const auto &Entry : qm_practice_menu::s_aOptions)
			Count += 2 + (Entry.m_pActiveName != nullptr ? 1 : 0);
		return Count;
	}();

	constexpr auto s_aQmSearch_deck_tclient_bind_wheel_practice = [] {
		std::array<qm_card_registry::SCardSettingSearch, QM_PRACTICE_SEARCH_COUNT> aEntries{};
		size_t Index = 0;
		aEntries[Index++] = {Localizable("Practice HUD"), nullptr, "练习 快速练习 练习模式 HUD 菜单"};
		aEntries[Index++] = {Localizable("Trigger key"), nullptr, "触发键 绑定键 练习菜单"};
		aEntries[Index++] = {Localizable("Preview"), nullptr, "预览"};
		aEntries[Index++] = {Localizable("Practice"), nullptr, "练习模式"};
		aEntries[Index++] = {Localizable("Fast practice"), nullptr, "快速练习"};
		aEntries[Index++] = {Localizable("Included in practice menu"), nullptr, "练习菜单包含"};
		aEntries[Index++] = {Localizable("Excluded from practice menu"), nullptr, "练习菜单排除"};
		aEntries[Index++] = {Localizable("Drag options here to show them"), nullptr, "把选项拖到这里以显示"};
		aEntries[Index++] = {Localizable("Drag options here to hide them"), nullptr, "把选项拖到这里以隐藏"};
		aEntries[Index++] = {Localizable("Drag to the other list to hide this option"), nullptr, "拖到另一个列表即可隐藏该选项"};
		aEntries[Index++] = {Localizable("Drag to the other list to include this option"), nullptr, "拖到另一个列表即可包含该选项"};
		aEntries[Index++] = {"qm_practice_menu_hidden", "qm_practice_menu_hidden", "练习菜单 隐藏项 位掩码"};
		aEntries[Index++] = {"Practice menu", qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::PRACTICE), "+bindmenu practice 练习菜单 触发键"};
		aEntries[Index++] = {"Practice", qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::PRACTICE), "+bindmenu practice 练习菜单 绑定"};
		for(const auto &Entry : qm_practice_menu::s_aOptions)
		{
			aEntries[Index++] = {qm_practice_menu::PoolName(Entry), Entry.m_pCommand, nullptr};
			aEntries[Index++] = {Entry.m_pName, Entry.m_pCommand, nullptr};
			if(Entry.m_pActiveName != nullptr)
				aEntries[Index++] = {Entry.m_pActiveName, Entry.m_pActiveCommand, nullptr};
		}
		return aEntries;
	}();
	QM_CARD_SEARCH_REGISTER("deck:tclient-bind-wheel-practice", deck_tclient_bind_wheel_practice);
}
