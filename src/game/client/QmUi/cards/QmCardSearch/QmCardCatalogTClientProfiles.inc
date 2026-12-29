// 声明式搜索索引：文案随所属卡片声明，静态初始化时自动注册。
namespace
{
	constexpr qm_card_registry::SCardSettingSearch s_aQmSearch_deck_tclient_profiles[] = {
		{Localizable("Identity composer"), nullptr, "身份组合 原子 组合"},
		{Localizable("Capture current as identity"), nullptr, "捕获当前身份 新建身份"},
		{Localizable("Identity name"), nullptr, "身份名称 备注"},
		{Localizable("Not applied"), nullptr, "不应用 不修改"},
		{Localizable("Choose clan"), nullptr, "选择战队 清空战队"},
		{Localizable("Choose skin"), nullptr, "选择皮肤 自定义颜色"},
		{Localizable("Choose country flag"), nullptr, "选择国旗"},
		{Localizable("Use custom colors"), nullptr, "自定义颜色"},
		{Localizable("Profiles file"), nullptr, "配置文件"},
		{Localizable("Identity"), nullptr, "身份 ID 名字 昵称"},
		{Localizable("Chat"), nullptr, "语录 快捷用语"},
	};
	QM_CARD_SEARCH_REGISTER("deck:tclient-profiles", deck_tclient_profiles);
}
