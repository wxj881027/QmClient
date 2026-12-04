namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_qm_fast_practice[] = {
		{Localizable("Show main-world ghost"), "qm_fast_practice_show_main_world", "主世界影子 真实位置 服务器位置 另一个我 视觉干扰"},
		{Localizable("Main-world ghost opacity"), "qm_fast_practice_main_world_alpha", "影子透明度 不透明度 淡化 淡化程度"},
		{Localizable("Show practice timer"), "qm_fast_practice_timer", "计时 用时 秒表 计时器 HUD"},
	};
	QM_CARD_SEARCH_REGISTER("qm:fast_practice", qm_fast_practice);

	// 绑定行与搜索共用控制页的预定义动作，新增练习命令时自动同步。
	constexpr auto s_aQmSearch_deck_controls_fast_practice = [] {
		std::array<qm_card_registry::SCardSettingSearch, s_aFastPracticeBindActions.size() + 1> aEntries{};
		size_t Index = 0;
		for(const auto &Action : s_aFastPracticeBindActions)
			aEntries[Index++] = {Action.m_pLabel, nullptr, Action.m_pCommand};
		aEntries[Index] = {nullptr, nullptr, "影子开关键 一键隐藏 按键切换"};
		return aEntries;
	}();
	QM_CARD_SEARCH_REGISTER("deck:controls-fast-practice", deck_controls_fast_practice);
}
