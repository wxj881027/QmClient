// Bind 工坊的预设数据：预设过滤、占用徽标、卡片几何与 cfg 落盘约束。
#include <base/system.h>

#include <engine/keys.h>

#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_workshop.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <string>

using namespace qm_bind_workshop;

// 按 id 找一条内置预设：库是按分类排的，测试关心的是特定卡片而不是下标。
static const SPreset *FindPreset(const std::vector<SPreset> &vPresets, std::string_view Id)
{
	for(const SPreset &Preset : vPresets)
	{
		if(Preset.m_Id == Id)
			return &Preset;
	}
	return nullptr;
}
TEST(QmBindWorkshop, InfersModeFromCommandInsteadOfAskingTheUser)
{
	EXPECT_EQ(InferMode("say_team /ready"), EMode::ONCE);
	EXPECT_EQ(InferMode("toggle cl_dummy 0 1"), EMode::TOGGLE);
	EXPECT_EQ(InferMode("+toggle inp_mousesens 1 66"), EMode::HOLD);
	EXPECT_EQ(InferMode("+jump"), EMode::HOLD);
}

TEST(QmBindWorkshop, BuiltinPresetsAreWellFormed)
{
	const std::vector<SPreset> &vPresets = BuiltinPresets();
	ASSERT_FALSE(vPresets.empty());
	std::set<std::string> Ids;
	for(const SPreset &Preset : vPresets)
	{
		EXPECT_FALSE(Preset.m_Id.empty());
		EXPECT_TRUE(Ids.insert(Preset.m_Id).second) << "duplicate preset id: " << Preset.m_Id;
		EXPECT_FALSE(Preset.m_vVariants.empty());
		for(const SVariant &Variant : Preset.m_vVariants)
			EXPECT_FALSE(Variant.m_Command.empty());
	}
	EXPECT_EQ(CountCategory(vPresets, ECategory::ALL), vPresets.size());
	EXPECT_GT(CountCategory(vPresets, ECategory::MOVEMENT), 0u);
}

TEST(QmBindWorkshop, FiltersByCategoryAndLocalizedQuery)
{
	const std::vector<SPreset> &vPresets = BuiltinPresets();
	const auto LocalizeStub = [](const char *pText) { return pText; };
	EXPECT_EQ(FilterPresets(vPresets, ECategory::ALL, "", LocalizeStub).size(), vPresets.size());
	EXPECT_EQ(FilterPresets(vPresets, ECategory::SERVER, "", LocalizeStub).size(), CountCategory(vPresets, ECategory::SERVER));
	const std::vector<size_t> vHits = FilterPresets(vPresets, ECategory::ALL, "HDF", LocalizeStub);
	EXPECT_FALSE(vHits.empty());
	for(const size_t Index : vHits)
		EXPECT_TRUE(MatchesQuery(vPresets[Index], "HDF", LocalizeStub));
	EXPECT_TRUE(FilterPresets(vPresets, ECategory::ALL, "definitely-not-a-bind", LocalizeStub).empty());
}

TEST(QmBindWorkshop, SearchReachesPresetsOutsideTheSelectedCategory)
{
	const std::vector<SPreset> &vPresets = BuiltinPresets();
	const auto LocalizeStub = [](const char *pText) { return pText; };
	size_t Foreign = 0;
	for(size_t Index = 0; Index < vPresets.size(); ++Index)
	{
		if(vPresets[Index].m_Category != vPresets.front().m_Category)
		{
			Foreign = Index;
			break;
		}
	}
	ASSERT_GT(Foreign, 0u) << "presets must span more than one category";
	// 拿一条不属于首个分类的预设自己的标题当查询串。
	const std::string Query = vPresets[Foreign].m_pTitle;
	const ECategory Narrowing = vPresets.front().m_Category;
	const std::vector<size_t> vHits = FilterPresets(vPresets, Narrowing, Query, LocalizeStub);
	EXPECT_NE(std::find(vHits.begin(), vHits.end(), Foreign), vHits.end())
		<< "a text search must reach presets that sit in another category";
	EXPECT_EQ(vHits, FilterPresets(vPresets, ECategory::ALL, Query, LocalizeStub));
	// 空查询串时分类照旧生效：搜索放开跨分类不等于把分类开关废掉。
	EXPECT_EQ(FilterPresets(vPresets, Narrowing, "", LocalizeStub).size(), CountCategory(vPresets, Narrowing));
}

TEST(QmBindWorkshop, LayoutKeepsGridBodyBetweenToolbarAndFooter)
{
	// 工坊骨架是所有工坊屏幕共用的生产输入。正文必须是工具条与页脚之间的
	// 那块大区域：一旦把剩余区域交给 HSplitBottom 的 pBottom，正文就会退化成
	// 页脚上方的一条细带，卡片全部沉到面板底部只露出顶边。
	const float Scale = 2.0f;
	const CUIRect MainView{0.0f, 100.0f, 1200.0f, 700.0f};
	const SWorkshopLayoutFrame Frame = ResolveWorkshopLayout(MainView, Scale);

	EXPECT_NEAR(Frame.m_Toolbar.x, MainView.x, 0.01f);
	EXPECT_NEAR(Frame.m_Toolbar.y, MainView.y, 0.01f);
	EXPECT_NEAR(Frame.m_Toolbar.w, MainView.w, 0.01f);
	EXPECT_NEAR(Frame.m_Toolbar.h, WORKSHOP_TOOLBAR_HEIGHT * Scale, 0.01f);

	const float BodyTop = MainView.y + (WORKSHOP_TOOLBAR_HEIGHT + WORKSHOP_BODY_TOP_GAP) * Scale;
	EXPECT_NEAR(Frame.m_Body.y, BodyTop, 0.01f);
	const float BodyHeight = MainView.h - (WORKSHOP_TOOLBAR_HEIGHT + WORKSHOP_BODY_TOP_GAP + WORKSHOP_FOOTER_HEIGHT + WORKSHOP_BODY_BOTTOM_GAP) * Scale;
	EXPECT_NEAR(Frame.m_Body.h, BodyHeight, 0.01f);
	EXPECT_GT(Frame.m_Body.h, MainView.h * 0.5f);

	EXPECT_NEAR(Frame.m_Footer.y, Frame.m_Body.y + Frame.m_Body.h + WORKSHOP_BODY_BOTTOM_GAP * Scale, 0.01f);
	EXPECT_NEAR(Frame.m_Footer.h, WORKSHOP_FOOTER_HEIGHT * Scale, 0.01f);
	EXPECT_NEAR(Frame.m_Footer.y + Frame.m_Footer.h, MainView.y + MainView.h, 0.01f);

	// 窗口高度变小同样成立：细带回归不依赖具体分辨率。
	const CUIRect SmallView{0.0f, 0.0f, 800.0f, 420.0f};
	const SWorkshopLayoutFrame SmallFrame = ResolveWorkshopLayout(SmallView, 1.0f);
	EXPECT_GT(SmallFrame.m_Body.h, SmallView.h * 0.5f);
	EXPECT_GE(SmallFrame.m_Body.y, SmallFrame.m_Toolbar.y + SmallFrame.m_Toolbar.h);
}

TEST(QmBindWorkshop, EveryCategoryHasPresetsAndFiltersAgreeWithCounts)
{
	const std::vector<SPreset> &vPresets = BuiltinPresets();
	ASSERT_FALSE(vPresets.empty());
	size_t Total = 0;
	for(int Category = 0; Category < static_cast<int>(ECategory::NUM); ++Category)
	{
		const ECategory Value = static_cast<ECategory>(Category);
		if(Value == ECategory::ALL)
			continue;
		// 空分类在下拉里不会出现，等于一个永远点不到的枚举值。
		const size_t Count = CountCategory(vPresets, Value);
		EXPECT_GT(Count, 0u) << "category without presets: " << CategoryLabel(Value);
		const std::vector<size_t> vFiltered = FilterPresets(vPresets, Value, "");
		EXPECT_EQ(vFiltered.size(), Count) << "count and filter must agree for " << CategoryLabel(Value);
		for(const size_t Index : vFiltered)
			EXPECT_EQ(vPresets[Index].m_Category, Value);
		Total += Count;
	}
	// 每条预设都必须落在某个具体分类里：漏写一个分类值就会在这里少一条。
	EXPECT_EQ(Total, vPresets.size());
	for(const SPreset &Preset : vPresets)
	{
		for(const SVariant &Variant : Preset.m_vVariants)
		{
			// bind 体只能是一行：换行会把后半截丢在控制台外面。
			EXPECT_EQ(Variant.m_Command.find('\n'), std::string::npos) << Preset.m_Id;
			EXPECT_FALSE(Variant.m_Command.empty()) << Preset.m_Id;
			EXPECT_NE(Variant.m_Command.front(), ' ') << Preset.m_Id;
			EXPECT_NE(Variant.m_Command.back(), ' ') << Preset.m_Id;
		}
	}
}

TEST(QmBindWorkshop, CategoryLabelCoversEveryCategoryWithoutFallingBackToAll)
{
	std::set<std::string> Labels;
	for(int Category = 0; Category < static_cast<int>(ECategory::NUM); ++Category)
	{
		const ECategory Value = static_cast<ECategory>(Category);
		const char *pLabel = CategoryLabel(Value);
		ASSERT_NE(pLabel, nullptr);
		const std::string Label(pLabel);
		EXPECT_FALSE(Label.empty());
		EXPECT_TRUE(Labels.insert(Label).second) << "two categories share a label: " << Label;
		if(Value == ECategory::ALL)
			EXPECT_EQ(Label, "All");
		else
			// default → All 的旧兜底会把新增分类静默显示成 All；
			// 每个枚举值都必须有自己的标签。
			EXPECT_NE(Label, "All") << "category " << Category << " fell back to All";
	}
}

TEST(QmBindWorkshop, CfgFlagMatchesCommandsAndGatesOnlyExecVariants)
{
	const std::vector<SPreset> &vPresets = BuiltinPresets();
	size_t NumNeedsCfg = 0;
	size_t NumGated = 0;
	for(const SPreset &Preset : vPresets)
	{
		bool AnyExec = false;
		for(const SVariant &Variant : Preset.m_vVariants)
			AnyExec = AnyExec || VariantRequiresCfg(Variant);
		// 命令只是 exec 一个 cfg 包：没有随包分发的文件时写下去就是死键，
		// 所以标记必须和命令文本一致，两个方向都不许漂。
		EXPECT_EQ(Preset.m_RequiresCfg, AnyExec) << "cfg flag must match the command: " << Preset.m_Id;
		// 一组动作是整套门控：任一变体缺 cfg 就整份不出计划，不能只写半套绑定。
		const bool GroupGated = IsActionSet(Preset) && Preset.m_RequiresCfg;
		const FBoundCommand UnboundHere = [](const CBindSlot &) { return std::string(); };
		for(size_t Variant = 0; Variant < Preset.m_vVariants.size(); ++Variant)
		{
			const std::vector<CBindSlot> vSlots = {CBindSlot(KEY_H, KeyModifier::NONE)};
			const SApplyPlan Uninstalled = MakePresetPlan(Preset, Variant, vSlots, UnboundHere, nullptr, 0, false);
			const SApplyPlan Installed = MakePresetPlan(Preset, Variant, vSlots, UnboundHere, nullptr, 0, true);
			if(VariantRequiresCfg(Preset.m_vVariants[Variant]))
			{
				// exec 变体：没装 cfg 时不能出计划（按钮是 Install and apply），
				// 装好之后才放行（按钮变 Apply）。
				++NumGated;
				EXPECT_FALSE(Uninstalled.Valid()) << "a cfg variant must not be applied before its file exists: " << Preset.m_Id;
				EXPECT_TRUE(Installed.Valid()) << Preset.m_Id;
			}
			else if(GroupGated)
			{
				// 同一组动作里的纯 bind 变体跟着整套一起门控（三格水跳的左右同跳）。
				EXPECT_FALSE(Uninstalled.Valid()) << Preset.m_Id;
			}
			else
			{
				EXPECT_TRUE(Uninstalled.Valid()) << Preset.m_Id;
			}
		}
		if(Preset.m_RequiresCfg)
			++NumNeedsCfg;
	}
	// research §5.2 的 P1 清单是 12 条依赖 cfg 的预设：少一条就说明数据被删了。
	EXPECT_GE(NumNeedsCfg, 12u);
	EXPECT_GE(NumGated, 12u);
}
TEST(QmBindWorkshop, SiteDescriptionFiltersVariantLinesAndMarkdown)
{
	const std::string Description = "共同说明\n【方案 1】第一版\n- 【方案2】**第二版**\n- 公共尾巴";
	EXPECT_EQ(FormatPresetDescription(Description, 0), "共同说明\n第一版\n- 公共尾巴");
	EXPECT_EQ(FormatPresetDescription(Description, 1), "共同说明\n- 第二版\n- 公共尾巴");
	EXPECT_EQ(FormatPresetDescription("没有标记的说明", 2), "没有标记的说明");
}

TEST(QmBindWorkshop, SiteDescriptionsAreMappedForAllSyncedPresets)
{
	const std::vector<SPreset> &vPresets = BuiltinPresets();
	const SPreset *pJoin = FindPreset(vPresets, "join_team");
	ASSERT_NE(pJoin, nullptr);
	EXPECT_NE(std::string(pJoin->m_pDescription).find("加入队伍"), std::string::npos);
	const SPreset *pSolo = FindPreset(vPresets, "solo_mode");
	ASSERT_NE(pSolo, nullptr);
	EXPECT_EQ(pSolo->m_vVariants.size(), 2u);
	const SPreset *pSpec = FindPreset(vPresets, "dummy_spec");
	ASSERT_NE(pSpec, nullptr);
	EXPECT_FALSE(pSpec->m_vVariants.empty());
}

TEST(QmBindWorkshop, PrecisionJumpRestoresMouseDistanceInsteadOfOverwriting)
{
	const std::vector<SPreset> &vPresets = BuiltinPresets();
	const SPreset *pJump = FindPreset(vPresets, "precision_jump");
	ASSERT_NE(pJump, nullptr);
	ASSERT_FALSE(pJump->m_vVariants.empty());
	const std::string &Jump = pJump->m_vVariants.front().m_Command;
	// 起跳时把 cl_mouse_max_distance 拉到 2，松开时必须还回用户自己设的值。
	// 写死恢复值（旧的 260）会和 angle_45 争同一个配置项：两卡交叉按下后
	// 鼠标距离会停在 260/350，直到重启客户端。
	EXPECT_NE(Jump.find("+toggle_restore cl_mouse_max_distance 2"), std::string::npos) << Jump;
	EXPECT_EQ(Jump.find("+toggle cl_mouse_max_distance"), std::string::npos) << "a fixed restore value would overwrite the user's own setting: " << Jump;
	const SPreset *pAngle = FindPreset(vPresets, "angle_45");
	ASSERT_NE(pAngle, nullptr);
	ASSERT_FALSE(pAngle->m_vVariants.empty());
	const std::string &Angle = pAngle->m_vVariants.front().m_Command;
	EXPECT_NE(Angle.find("+toggle cl_mouse_max_distance 2 "), std::string::npos) << Angle;
	EXPECT_NE(Angle.find("+toggle_restore inp_mousesens 1"), std::string::npos) << Angle;
	// 350 现在是参数默认值：模板留占位符，替换完仍然是站点值，用户可以改。
	ASSERT_EQ(pAngle->m_vParams.size(), 1u);
	EXPECT_EQ(pAngle->m_vParams.front().m_Default, 350);
	EXPECT_EQ(Angle.find("350"), std::string::npos) << "the restore distance must come from a parameter: " << Angle;
	EXPECT_NE(ResolveVariantCommand(*pAngle, 0).find("+toggle cl_mouse_max_distance 2 350"), std::string::npos);
}

// ---- 卡片两行底栏的纯几何 ----------------
TEST(QmBindWorkshop, CardFooterKeepsTwoRowsAndNeverOverlapsTheKeySlot)
{
	SWorkshopCardFooterRequest Request;
	Request.m_UiScale = 1.0f;
	Request.m_ModeBadgeWidth = 90.0f;
	Request.m_VariantWidth = 100.0f;
	Request.m_ApplyWidth = 62.0f;
	Request.m_NumSteppers = 1;
	const CUIRect Inner{20.0f, 100.0f, 272.0f, 160.0f};
	const SWorkshopCardFooter Footer = ResolveWorkshopCardFooter(Inner, Request);

	// 两行必须上下分开：第一行模式/变体/来源，第二行键槽/应用。
	EXPECT_LE(Footer.m_ModeRow.y + Footer.m_ModeRow.h, Footer.m_ActionRow.y);
	EXPECT_NEAR(Footer.m_ActionRow.h, WORKSHOP_ACTION_ROW_HEIGHT, 0.01f);
	EXPECT_NEAR(Footer.m_ModeRow.h, WORKSHOP_MODE_ROW_HEIGHT, 0.01f);
	// 参数行与键槽同高，并且在模式行之上。
	ASSERT_EQ(Footer.m_NumSteppers, 1u);
	EXPECT_NEAR(Footer.m_aSteppers[0].h, Footer.m_ActionRow.h, 0.01f);
	EXPECT_LE(Footer.m_ParamRow.y + Footer.m_ParamRow.h, Footer.m_ModeRow.y);
	// 键槽吃满剩余宽度、不小于最小宽度，且与按钮隔着间距：DoKeyReader 的矩形
	// 不会盖在应用按钮上（旧版单行底栏正是把这两者压在一起）。
	EXPECT_GE(Footer.m_KeySlot.w, WORKSHOP_KEY_SLOT_MIN_WIDTH);
	EXPECT_NEAR(Footer.m_KeySlot.x, Inner.x, 0.01f);
	EXPECT_LE(Footer.m_KeySlot.x + Footer.m_KeySlot.w, Footer.m_ApplyButton.x);
	EXPECT_GE(Footer.m_ApplyButton.x - (Footer.m_KeySlot.x + Footer.m_KeySlot.w), WORKSHOP_ITEM_GAP - 0.01f);
	EXPECT_NEAR(Footer.m_ApplyButton.x + Footer.m_ApplyButton.w, Inner.x + Inner.w, 0.01f);
	// 第一行三段互不重叠，来源贴右。
	EXPECT_LE(Footer.m_ModeBadge.x + Footer.m_ModeBadge.w, Footer.m_VariantButton.x);
	EXPECT_LE(Footer.m_VariantButton.x + Footer.m_VariantButton.w, Footer.m_SourceLabel.x);
	EXPECT_NEAR(Footer.m_SourceLabel.x + Footer.m_SourceLabel.w, Inner.x + Inner.w, 0.01f);
	// 命令框还剩得下高度，并且在参数行之上。
	EXPECT_GT(Footer.m_CodeArea.h, 0.0f);
	EXPECT_LE(Footer.m_CodeArea.y + Footer.m_CodeArea.h, Footer.m_ParamRow.y + 0.01f);

	// 极窄卡片：全部矩形仍然不重叠，键槽退让而不是被压成负数。
	SWorkshopCardFooterRequest Narrow = Request;
	Narrow.m_NumSteppers = 0;
	Narrow.m_ModeBadgeWidth = 400.0f;
	const CUIRect NarrowInner{0.0f, 0.0f, 120.0f, 140.0f};
	const SWorkshopCardFooter NarrowFooter = ResolveWorkshopCardFooter(NarrowInner, Narrow);
	EXPECT_GT(NarrowFooter.m_KeySlot.w, 0.0f);
	EXPECT_LE(NarrowFooter.m_KeySlot.x + NarrowFooter.m_KeySlot.w, NarrowFooter.m_ApplyButton.x);
	EXPECT_LE(NarrowFooter.m_ModeBadge.x + NarrowFooter.m_ModeBadge.w, NarrowFooter.m_SourceLabel.x);
	EXPECT_NEAR(NarrowFooter.m_ApplyButton.x + NarrowFooter.m_ApplyButton.w, NarrowInner.x + NarrowInner.w, 0.01f);
	EXPECT_EQ(NarrowFooter.m_NumSteppers, 0u);

	// 卡片高度必须容得下两行（含间距）与一行命令框：常量就是网格行高。
	EXPECT_GT(WORKSHOP_CARD_HEIGHT, 2.0f * (WORKSHOP_MODE_ROW_HEIGHT + WORKSHOP_ACTION_ROW_HEIGHT + WORKSHOP_ROW_GAP + WORKSHOP_ITEM_GAP));
	// 动作行与模式行同高：键槽右侧的清空按钮是正方形（DoKeyReader 用 pRect->h 切右栏），
	// 20 是「图标 + 内边距」还能看清并点中的下限；再高会让卡片底部多出一条更粗的横带。
	EXPECT_NEAR(WORKSHOP_ACTION_ROW_HEIGHT, WORKSHOP_MODE_ROW_HEIGHT, 0.01f);
	EXPECT_GE(WORKSHOP_ACTION_ROW_HEIGHT, 20.0f) << "the key reader's square clear button needs a clickable row";
}
