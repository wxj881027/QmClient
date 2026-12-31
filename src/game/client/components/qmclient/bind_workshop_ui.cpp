#include <base/system.h>

#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmAnimCurves.h>
#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmListCard.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiContainers.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/binds.h>
#include <game/client/components/key_binder.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_studio_layout.h>
#include <game/client/components/qmclient/bind_workshop.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// 约束 brief（refactoring-ui Workflow B）：
//
// 内容分级 —— 每屏只有一件事最重：
//   工坊：预设标题 → 说明 → 命令 → 「应用」（唯一主操作），模式/来源/变体全部退到次级。
//   CFG：文本编辑器（唯一主操作），校验、补全与 exec 嵌套关系在正文周围。
//   官方：键盘编辑器（唯一主操作），冲突信息在 Bind 一览卡与键面上。
// 间距标尺（ui_token::spacing，全部再乘 UiScale）：XS 4 / SM 8 / MD 12 / LG 16 / XL 24。
//   卡片内边距 14；卡片内组间距 SM；组内行距 XS；区块之间 MD。
//   网格间距 CARD_GAP 16；页面级区块间距 12。
// 字号（ui_token::font）：标题 HEADLINE 14 / 正文 BODY 12 / 辅助 SMALL 10 / 注脚 TIP 9。
//   一屏最多三级字号，不再出现 9.5、10.4 这类手写档位。
// 颜色：全部来自 ui_token::color，只保留 正文 / 次级 / 三级 三种文字色；
//   语义色仅用于模式徽标、校验状态与冲突标记。
namespace
{
	using namespace qm_bind_workshop;

	// CMenus 的 Ui()/TextRender() 是 protected 的组件 getter，匿名命名空间里的
	// 绘制 helper 拿不到；每个渲染入口开头把当帧指针写进来即可，UI 为单线程。
	CUi *g_pUi = nullptr;
	ITextRender *g_pTextRender = nullptr;

	constexpr int MAX_PRESETS = 64;
	constexpr int MAX_WRAPPED_LINES = 64;
	// 卡片网格：3 列定宽，行高固定，纵向滚动代替分页。行高来自纯逻辑层的
	// WORKSHOP_CARD_HEIGHT：底栏两行（模式行 + 动作行，两者同高）加参数行一共占掉
	// 的纵向空间已经算在这个常量里，测试锁住的就是同一个数字。
	constexpr int WORKSHOP_COLUMNS = 3;
	// 分类胶囊的高度：与工具条里的搜索框同高。
	constexpr float WORKSHOP_CHIP_HEIGHT = 26.0f;

	// 骨架高度来自纯逻辑层（可被单测锁住），但间距档位必须仍由 token 决定：
	// 两处写法一旦漂移就编译失败，而不是悄悄变成两套标尺。
	static_assert(ui_token::spacing::MD == qm_bind_workshop::WORKSHOP_BODY_TOP_GAP, "workshop body top gap must follow the spacing token");
	static_assert(ui_token::spacing::SM == qm_bind_workshop::WORKSHOP_BODY_BOTTOM_GAP, "workshop body bottom gap must follow the spacing token");

	// 一张卡按内容量出来的尺寸：瀑布流按它装箱，绘制时按同一组数字切上下两段，
	// 所以「量出来的高度」和「画出来的内容」不会各说各话。
	struct SWorkshopCardMetrics
	{
		float m_Height = 0.0f;
		float m_DescHeight = 0.0f;
		float m_TipHeight = 0.0f;
		float m_CodeHeight = 0.0f;
		int m_DescLines = 1;
		int m_CodeLines = 0;
	};

	// 一张卡画几行键槽：一组动作每个变体一行，互斥方案恒 1 行（就是现在那一格）。
	size_t PresetKeyRows(const SPreset &Preset)
	{
		const size_t Rows = IsActionSet(Preset) && !Preset.m_vVariants.empty() ? Preset.m_vVariants.size() : 1;
		return std::min(Rows, MAX_PRESET_KEY_ROWS);
	}

	// 第 Row 行键槽对应哪个变体：一组动作是行号本身，互斥方案只有选中的那一版。
	size_t VariantForRow(const SPreset &Preset, size_t SelectedVariant, size_t Row)
	{
		if(!IsActionSet(Preset) || Preset.m_vVariants.empty())
			return SelectedVariant;
		return std::min(Row, Preset.m_vVariants.size() - 1);
	}

	struct SWorkshopState
	{
		ECategory m_Category = ECategory::ALL;
		CLineInputBuffered<128> m_Filter;
		std::array<size_t, MAX_PRESETS> m_aVariant{};
		// 键槽按「卡片 × 变体」存：一组动作每个变体一个键，互斥方案只用第 0 行。
		// 用 vector 而不是 std::array：CBindSlot 没有默认构造函数，数组装不满。
		std::array<std::vector<CBindSlot>, MAX_PRESETS> m_aaSKeySlots;
		std::array<CButtonContainer, MAX_PRESETS> m_aApplyButtons{};
		// 卡片外框也走按钮表面管线，需要一个稳定的 UI ID（地址参与动画节点键）。
		std::array<unsigned char, MAX_PRESETS> m_aCardSurfaceIds{};
		// 键槽的读键/清除按钮：每个 (卡片, 变体) 一份，控件地址就是它的 ID。
		std::array<CButtonContainer, MAX_PRESETS * MAX_PRESET_KEY_ROWS> m_aKeyReaderButtons{};
		std::array<CButtonContainer, MAX_PRESETS * MAX_PRESET_KEY_ROWS> m_aKeyClearButtons{};
		// 数值参数的步进器按钮：每张卡最多 MAX_PRESET_PARAMS 个。
		std::array<CButtonContainer, MAX_PRESETS * MAX_PRESET_PARAMS> m_aParamMinusButtons{};
		std::array<CButtonContainer, MAX_PRESETS * MAX_PRESET_PARAMS> m_aParamPlusButtons{};
		// 当前参数值：进入页面时按预设默认值初始化，步进后写回。
		std::array<std::array<int, MAX_PRESET_PARAMS>, MAX_PRESETS> m_aaParamValues{};
		// cfg 安装状态：每个预设每一位置 1 表示该变体的内置 cfg 已经落盘。
		std::array<uint32_t, MAX_PRESETS> m_aCfgInstalled{};
		std::array<std::string, MAX_PRESETS> m_aCfgError{};
		bool m_CfgProbed = false;
		CButtonContainer m_UndoButton;
		CButtonContainer m_ConfirmButton;
		CButtonContainer m_CancelButton;
		CButtonContainer m_ConfirmCloseButton;
		// 应用确认走公共二级面板弹层：上下文随弹层生命周期常驻，每帧刷新。
		SPopupMenuId m_ConfirmPopup;
		IUiContext m_ConfirmCtx;
		CBinds *m_pConfirmBinds = nullptr;
		IClient *m_pConfirmClient = nullptr;
		float m_ConfirmScale = 1.0f;
		// 滚动状态与设置页列表同一套实现（CScrollRegion）：地址参与 UI 元素 ID，
		// 必须跟着页面状态常驻，不能每帧新建。
		CScrollRegion m_ScrollRegion;
		// 卡片高度缓存：列宽、缩放、变体、参数或 cfg 状态变了才重新测量。
		std::array<SWorkshopCardMetrics, MAX_PRESETS> m_aCardMetrics{};
		uint64_t m_CardMetricsKey = ~0ULL;
		uint64_t m_ScrollSignature = ~0ULL;
		size_t m_PendingPreset = MAX_PRESETS;
		SApplyPlan m_PendingPlan;
		// 撤销是整批的：一次应用写几条 bind，撤销就整批还原（见纯逻辑层 CApplyUndo）。
		CApplyUndo m_Undo;
		bool m_ConfirmOpen = false;
		std::string m_Status;
		double m_StatusTime = 0.0;
		bool m_Initialized = false;
	};

	SWorkshopState &WorkshopState()
	{
		static SWorkshopState s_State;
		if(!s_State.m_Initialized)
		{
			const std::vector<SPreset> &vPresets = BuiltinPresets();
			for(size_t Index = 0; Index < vPresets.size() && Index < MAX_PRESETS; ++Index)
			{
				// 键槽初值取预设自己的推荐键：一组动作每个变体一个，互斥方案只有第 0 行。
				const size_t KeyRows = PresetKeyRows(vPresets[Index]);
				s_State.m_aaSKeySlots[Index].assign(KeyRows, CBindSlot(KEY_UNKNOWN, KeyModifier::NONE));
				for(size_t Row = 0; Row < KeyRows; ++Row)
					s_State.m_aaSKeySlots[Index][Row] = RecommendedSlotFor(vPresets[Index], Row);
				const size_t NumParams = std::min(vPresets[Index].m_vParams.size(), MAX_PRESET_PARAMS);
				for(size_t Param = 0; Param < NumParams; ++Param)
					s_State.m_aaParamValues[Index][Param] = vPresets[Index].m_vParams[Param].m_Default;
			}
			s_State.m_Initialized = true;
		}
		return s_State;
	}

	const char *LocalizeWrapper(const char *pText)
	{
		return Localize(pText);
	}

	CUiV2AnimationRuntime *AnimationRuntime(const IUiContext &Ctx)
	{
		// 设置页内容趟会把 Ctx.m_pAnim 置空，必须回退到全局运行时。
		return Ctx.m_pAnim != nullptr ? Ctx.m_pAnim : Ctx.m_pUi->QmAnimationRuntime();
	}

	float ResolveAlpha(const IUiContext &Ctx, uint64_t ScopeHash, uint64_t Id)
	{
		CUiV2AnimationRuntime *pAnim = AnimationRuntime(Ctx);
		if(pAnim == nullptr || (Ctx.m_pUi != nullptr && Ctx.m_pUi->AnimationsBlocked()))
			return 1.0f;
		return ResolveUiAnimValue(*pAnim, BuildUiAnimNodeKey(ScopeHash, Id), EUiAnimProperty::ALPHA, 1.0f, ui_curve::DECELERATE.m_DurationSec, EEasing::EASE_OUT_QUART);
	}

	void DrawPanel(const CUIRect &Rect, const ColorRGBA &Fill, float Radius, const ColorRGBA &Border = ui_token::color::CONTAINER_BORDER)
	{
		const ColorRGBA EffectiveBorder = ResolveUiStaticBorder(Border);
		DrawRoundedSurface(g_pUi, Rect, Fill, EffectiveBorder, Radius, EffectiveBorder.a > 0.0f ? g_pUi->PixelSize() * 2.0f : 0.0f);
	}

	void DrawLabel(const CUIRect &Rect, const char *pText, float Size, int Align, const ColorRGBA &Color, float Alpha = 1.0f)
	{
		if(g_pUi == nullptr || g_pTextRender == nullptr || pText == nullptr || pText[0] == '\0' || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		ColorRGBA Tint = Color;
		Tint.a *= std::clamp(Alpha, 0.0f, 1.0f);
		g_pTextRender->TextColor(Tint);
		g_pUi->DoLabel(&Rect, pText, Size, Align);
		g_pTextRender->TextColor(g_pTextRender->DefaultTextColor());
	}

	// 近似宽度：CJK 记 1em、ASCII 记 0.55em。只用于胶囊定宽与换行，
	// 不参与精确排版，避免每帧对每个字符都调 TextWidth。
	float ApproxTextWidth(std::string_view Text, float Size)
	{
		float Width = 0.0f;
		size_t Index = 0;
		while(Index < Text.size())
		{
			const unsigned char Byte = static_cast<unsigned char>(Text[Index]);
			if(Byte < 0x80)
			{
				Width += (Byte == ' ' ? 0.32f : 0.56f) * Size;
				++Index;
			}
			else if((Byte >> 5) == 0x06)
			{
				Width += 1.0f * Size;
				Index += 2;
			}
			else if((Byte >> 4) == 0x0E)
			{
				Width += 1.0f * Size;
				Index += 3;
			}
			else
			{
				Width += 1.0f * Size;
				Index += 4;
			}
		}
		return Width;
	}

	struct SWrappedText
	{
		// 行数不再固定：备注节点要按节点高度铺满，卡片说明要按实际行数占位。
		std::vector<std::string> m_vLines;
		int m_LineCount = 0;
	};

	// 按码位贪心折行：CJK 没有空格，按字符断行才符合中文排版。
	// Ellipsis 为真时，最后一行放不下就截断补省略号（列表/卡片说明用「看得见被截断」）；
	// 为假时按调用方给的 MaxLines 一直铺到用完为止，不补省略号（备注正文用）。
	SWrappedText WrapText(std::string_view Text, float MaxWidth, float Size, int MaxLines, bool Ellipsis = true)
	{
		SWrappedText Out;
		if(Text.empty() || MaxWidth <= 0.0f || MaxLines <= 0)
			return Out;
		// 上界只防御病态输入（空串折行、1px 宽矩形），正常调用不会碰到。
		MaxLines = std::clamp(MaxLines, 1, MAX_WRAPPED_LINES);
		Out.m_vLines.reserve(static_cast<size_t>(std::min(MaxLines, 16)));
		std::string Line;
		float LineWidth = 0.0f;
		size_t Index = 0;
		while(Index < Text.size())
		{
			if(Text[Index] == '\r')
			{
				++Index;
				continue;
			}
			if(Text[Index] == '\n')
			{
				++Index;
				if(Line.empty())
					continue;
				if(Out.m_LineCount + 1 >= MaxLines)
				{
					if(Ellipsis && Index < Text.size())
					{
						const float EllipsisWidth = ApproxTextWidth("...", Size);
						while(!Line.empty() && ApproxTextWidth(Line, Size) + EllipsisWidth > MaxWidth)
							Line.resize(Line.size() - 1);
						Line += "...";
					}
					Out.m_vLines.push_back(Line);
					Out.m_LineCount++;
					return Out;
				}
				Out.m_vLines.push_back(Line);
				Out.m_LineCount++;
				Line.clear();
				LineWidth = 0.0f;
				continue;
			}
			const unsigned char Byte = static_cast<unsigned char>(Text[Index]);
			size_t Length = 1;
			if(Byte >= 0xF0)
				Length = 4;
			else if(Byte >= 0xE0)
				Length = 3;
			else if(Byte >= 0xC0)
				Length = 2;
			Length = std::min(Length, Text.size() - Index);
			const std::string_view Glyph = Text.substr(Index, Length);
			const float GlyphWidth = ApproxTextWidth(Glyph, Size);
			if(LineWidth + GlyphWidth > MaxWidth && !Line.empty())
			{
				if(Out.m_LineCount + 1 >= MaxLines)
				{
					if(!Ellipsis)
					{
						// 行数已用完：把当前行放进去就停，由调用方裁剪，不补省略号。
						Out.m_vLines.push_back(Line);
						Out.m_LineCount++;
						return Out;
					}
					// 最后一行也放不下：截断并加省略号。
					const float EllipsisWidth = ApproxTextWidth("...", Size);
					while(!Line.empty() && ApproxTextWidth(Line, Size) + EllipsisWidth > MaxWidth)
						Line.resize(Line.size() - 1);
					Out.m_vLines.push_back(Line + "...");
					Out.m_LineCount++;
					return Out;
				}
				Out.m_vLines.push_back(Line);
				Out.m_LineCount++;
				Line.clear();
				LineWidth = 0.0f;
				if(Glyph == " ")
				{
					++Index;
					continue;
				}
			}
			Line.append(Glyph);
			LineWidth += GlyphWidth;
			Index += Length;
		}
		if(!Line.empty() && Out.m_LineCount < MaxLines)
		{
			Out.m_vLines.push_back(Line);
			Out.m_LineCount++;
		}
		return Out;
	}

	void DrawWrapped(const CUIRect &Rect, const SWrappedText &Text, float Size, float LineHeight, int Align, const ColorRGBA &Color, float Alpha)
	{
		float Y = Rect.y;
		for(int Line = 0; Line < Text.m_LineCount && Line < (int)Text.m_vLines.size(); ++Line)
		{
			CUIRect Row = {Rect.x, Y, Rect.w, LineHeight};
			DrawLabel(Row, Text.m_vLines[Line].c_str(), Size, Align, Color, Alpha);
			Y += LineHeight;
		}
	}

	// 语义色 + 文字双通道：颜色只做加强，标签本身已经说明状态（Law 12）。
	void DrawStatusPill(const CUIRect &Rect, const char *pText, float Size, const ColorRGBA &Color, float Alpha = 1.0f)
	{
		DrawPanel(Rect, ColorRGBA(Color.r, Color.g, Color.b, 0.16f * Alpha), std::min(Rect.h * 0.5f, ui_token::radius::PILL), ColorRGBA(Color.r, Color.g, Color.b, 0.30f * Alpha));
		DrawLabel(Rect, pText, Size, TEXTALIGN_MC, Color, Alpha);
	}

	// 分类、模式、节点类型与预设文案由数据层映射后在运行时 Localize()，
	// 提取器只扫描 Localize("字面量")，这里集中登记一次以保证语言文件收录。
	[[maybe_unused]] static void BindWorkshopStaticLocalizableKeys()
	{
		const char *const apKeys[] = {
			Localize("(no command)"),
			Localize("45 Degree Angle"),
			Localize("Action - Command"),
			Localize("Action - Echo"),
			Localize("All"),
			Localize("Announce and join team 101 with one press."),
			Localize("Apply bind"),
			Localize("Apply to key"),
			Localize("Auto hammer while firing; press again to cancel."),
			Localize("Bind applied"),
			Localize("Bind applied - undo available"),
			Localize("Bind command line too long"),
			Localize("Blueprint"),
			Localize("Built-in"),
			Localize("Camera"),
			Localize("Clamp mouse max distance for a precise 45 degree angle, restore on release."),
			Localize("Command Workshop"),
			Localize("Copied bind command"),
			Localize("Cycle in flow"),
			Localize("Double Hammer Fire"),
			Localize("Dummy"),
			Localize("Dummy Hammer (HDF)"),
			Localize("Edges"),
			Localize("Empty command"),
			Localize("Event - Press"),
			Localize("Execute once"),
			Localize("Export cfg"),
			Localize("Fire and dummy hammer alternate while the key is held."),
			Localize("Flow library"),
			Localize("Flow loaded"),
			Localize("Hold"),
			Localize("Hold to Zoom"),
			Localize("Hold to zoom out, release to restore."),
			Localize("Imported"),
			Localize("Join Team"),
			Localize("Key"),
			Localize("Key occupancy"),
			Localize("Line length"),
			Localize("Lock mouse distance at the moment of the jump."),
			Localize("Low Sensitivity Aim"),
			Localize("Missing press event"),
			Localize("Movement"),
			Localize("Multi"),
			Localize("New flow"),
			Localize("No delay: same-frame only"),
			Localize("No executable action"),
			Localize("No selection"),
			Localize("Node"),
			Localize("Nodes"),
			Localize("Note"),
			Localize("Only one press event is allowed"),
			Localize("Passed"),
			Localize("Precision Jump"),
			Localize("Quick Hammer"),
			Localize("Restored previous bind"),
			Localize("Scroll to browse"),
			Localize("Selected node"),
			Localize("Send the ready message to the team channel."),
			Localize("Show hook collision line and drop mouse sensitivity to 66 while held."),
			Localize("Single"),
			Localize("State - Toggle"),
			Localize("State - Toggle restore"),
			Localize("Status"),
			Localize("Switch Dummy"),
			Localize("Switch to hammer without changing the camera."),
			Localize("Team"),
			Localize("Team Ready"),
			Localize("Toggle"),
			Localize("Toggle between tee and dummy."),
			Localize("Too many nested binds"),
			Localize("Undo"),
			Localize("Unknown error"),
			Localize("Unreachable node"),
			Localize("Untitled flow"),
			Localize("User"),
			Localize("Utility"),
			Localize("Validate"),
			Localize("Validation"),
			Localize("Validation passed"),
			Localize("Variants"),
			Localize("Weapon"),
			Localize("Wheel to zoom - drag empty space to pan"),
			Localize("occupied")};
		(void)apKeys;
		// 预设变体名、分类名与来源标签：bind_workshop.cpp 的数据层（Add 的变体标签、
		// CategoryLabel/ModeLabel/SourceLabel）只给普通字符串，运行时才交给 Localize()，
		// 提取器只扫 Localize("字面量")，所以在这登记一次保证语言文件收录译文。
		const char *const apPresetLabelKeys[] = {
			Localize("Body view"),
			Localize("Classic"),
			Localize("Connect"),
			Localize("Cursor"),
			Localize("Deep fly"),
			Localize("Default zoom toggle"),
			Localize("Defaults"),
			Localize("Dummy hammer"),
			Localize("Dummy only"),
			Localize("F5 disable"),
			Localize("F6 enable"),
			Localize("F7 super kill"),
			Localize("Flying"),
			Localize("Full site set"),
			Localize("Hide AFK"),
			Localize("Hide all"),
			Localize("Hide ninja"),
			Localize("Hint"),
			Localize("Invincible"),
			Localize("Last teleport"),
			Localize("Left"),
			Localize("Lock"),
			Localize("Main only"),
			Localize("Main view"),
			Localize("Ninja"),
			Localize("No stuck"),
			Localize("Plain"),
			Localize("Practice"),
			Localize("Rescue"),
			Localize("Reset both"),
			Localize("Reset control"),
			Localize("Reset variant"),
			Localize("Right"),
			Localize("Sensitivity only"),
			Localize("Spec"),
			Localize("Sticky"),
			Localize("Switch hammer"),
			Localize("Sync"),
			Localize("Team 0"),
			Localize("Team 101"),
			Localize("Teleport"),
			Localize("Unsolo"),
			Localize("Wheel down"),
			Localize("Wheel up"),
			Localize("With main fire"),
			Localize("Zoom 11"),
		};
		(void)apPresetLabelKeys;
	}

	// 安装内置 cfg：把一个预设的全部 cfg 变体一起写到 SAVE 目录（%appdata%/DDNet
	// 这类）下的 qm_bind/ 子目录。开/关两份文件互相 exec，只装一半会把状态机
	// 指向不存在的文件，所以这里按预设整体安装。文件名稳定，已存在直接覆盖，
	// 覆盖即升级到当前版本的正文。写盘失败把可读原因交回去，卡片上直接显示，
	// 不静默变成一个按了没反应的按键。
	bool InstallPresetCfgs(IStorage *pStorage, const SPreset &Preset, std::string &rError)
	{
		if(pStorage == nullptr)
		{
			rError = Localize("Cannot install cfg: storage is not ready");
			return false;
		}
		if(!pStorage->FolderExists(CFG_FOLDER, IStorage::TYPE_SAVE) &&
			!pStorage->CreateFolder(CFG_FOLDER, IStorage::TYPE_SAVE) &&
			!pStorage->FolderExists(CFG_FOLDER, IStorage::TYPE_SAVE))
		{
			rError = Localize("Cannot create the qm_bind folder in the config directory");
			return false;
		}
		size_t NumWritten = 0;
		for(size_t Variant = 0; Variant < Preset.m_vVariants.size(); ++Variant)
		{
			if(!HasBuiltinCfg(Preset, Variant))
				continue;
			const std::string Content = BuildCfgContent(Preset, Variant);
			const std::string FileName = CfgFileName(Preset, Variant);
			if(Content.empty() || FileName.empty())
			{
				rError = Localize("Built-in cfg is empty - nothing was installed");
				return false;
			}
			if(!SaveCfgFile(*pStorage, FileName.c_str(), Content))
			{
				char aBuffer[IO_MAX_PATH_LENGTH + 64];
				str_format(aBuffer, sizeof(aBuffer), "%s %s", Localize("Cannot write cfg file"), FileName.c_str());
				rError = aBuffer;
				return false;
			}
			++NumWritten;
		}
		if(NumWritten == 0)
		{
			rError = Localize("This preset has no built-in cfg");
			return false;
		}
		return true;
	}

	enum class EStepperPress
	{
		NONE,
		MINUS,
		PLUS,
	};

	// 数值步进器骨架：左边标签、右边一组「[-] 值 [+]」，整组贴右，行高与其它行一致。
	// 这里只画、只报「按了哪边」；夹紧与步进留在纯逻辑层（参数走 StepParamValue，
	// 几何字段走 StepNodeGeometry），两条路径共用同一套外观。
	EStepperPress DoValueStepper(const IUiContext &Ctx, const CUIRect &Rect, CButtonContainer *pMinusButton,
		CButtonContainer *pPlusButton, const char *pLabel, const char *pValue, float FontSize, bool Disabled)
	{
		if(Rect.w <= 0.0f || Rect.h <= 0.0f)
			return EStepperPress::NONE;
		DrawPanel(Rect, ui_token::color::SURFACE_HIGHLIGHT, ui_token::radius::TIGHT);
		// 一行三段：左边标签吃剩余宽度，右边是「[−][数值][+]」一整组，贴右不居中。
		// 组宽固定（两个方形按钮 + 数字位），所以减/加按钮永远在同一列，
		// 不会因为标签长短而左右跳。
		const float Button = std::max(18.0f, Rect.h);
		const float ValueWidth = std::max(Button * 1.5f, ApproxTextWidth("-0000", FontSize) + ui_token::spacing::SM);
		const float GroupWidth = std::min(Rect.w, Button * 2.0f + ValueWidth);
		CUIRect Label, Group, Minus, Value, Plus;
		CUIRect Row = Rect;
		Row.VSplitRight(GroupWidth, &Label, &Group);
		const float LabelGap = std::min(ui_token::spacing::SM, Label.w * 0.5f);
		Label.VSplitRight(LabelGap, &Label, nullptr);
		Group.VSplitLeft(Button, &Minus, &Group);
		Group.VSplitRight(Button, &Value, &Plus);
		// 标签框自动换行会把按钮组挤歪，这里只画一行并裁到标签格内，绝不压到按钮上。
		if(g_pUi != nullptr)
			g_pUi->ClipEnable(&Label);
		DrawLabel(Label, pLabel, FontSize, TEXTALIGN_ML, ui_token::color::TEXT_TIP);
		if(g_pUi != nullptr)
			g_pUi->ClipDisable();
		const bool MinusPressed = ui_widget::SecondaryButton(Ctx, pMinusButton, "-", Minus, Disabled);
		const bool PlusPressed = ui_widget::SecondaryButton(Ctx, pPlusButton, "+", Plus, Disabled);
		DrawLabel(Value, pValue, FontSize, TEXTALIGN_MC, ui_token::color::TEXT_PRIMARY);
		if(Disabled)
			return EStepperPress::NONE;
		if(MinusPressed)
			return EStepperPress::MINUS;
		if(PlusPressed)
			return EStepperPress::PLUS;
		return EStepperPress::NONE;
	}

	// 预设参数步进器：外观复用上面的骨架，夹紧/步进取 StepParamValue。
	bool DoParamStepper(const IUiContext &Ctx, const CUIRect &Rect, CButtonContainer *pMinusButton,
		CButtonContainer *pPlusButton, const SPresetParam &Param, const char *pLabel, int *pValue,
		float FontSize, bool Disabled)
	{
		if(pValue == nullptr)
			return false;
		char aValue[32];
		str_format(aValue, sizeof(aValue), "%d", *pValue);
		const EStepperPress Press = DoValueStepper(Ctx, Rect, pMinusButton, pPlusButton, pLabel, aValue, FontSize, Disabled);
		if(Press == EStepperPress::MINUS)
			*pValue = StepParamValue(Param, *pValue, -1);
		if(Press == EStepperPress::PLUS)
			*pValue = StepParamValue(Param, *pValue, 1);
		return Press != EStepperPress::NONE;
	}

	void SetStatus(std::string &rStatus, double &rTime, IClient *pClient, const char *pMessage)
	{
		rStatus = pMessage != nullptr ? pMessage : "";
		rTime = pClient->LocalTime();
	}

	CUi::EPopupMenuFunctionResult DrawConfirmDialog(void *pContext, CUIRect View, bool Active)
	{
		auto &State = *static_cast<SWorkshopState *>(pContext);
		IUiContext Ctx = State.m_ConfirmCtx;
		if(Ctx.m_pUi == nullptr || Ctx.m_pTextRender == nullptr || State.m_pConfirmBinds == nullptr)
			return CUi::POPUP_CLOSE_CURRENT;
		const float Scale = State.m_ConfirmScale;
		const float SmallSize = ui_token::font::SMALL * Scale;
		const float SmallLine = SmallSize * 1.45f;
		const float TipSize = ui_token::font::TIP * Scale;
		const CUIRect Screen = *Ctx.m_pUi->Screen();
		const SSettingsContentMetrics DialogMetrics = ResolveSettingsContentMetrics(Screen.w);
		const ui_widget::SSecondaryPanelMetrics PanelMetrics = ui_widget::ResolveSecondaryPanelMetrics(Screen.w, ESettingsSecondaryPanelKind::LIBRARY, Scale);
		static ui_widget::SSecondaryPanelLabel s_Title;
		ui_widget::CSecondaryPanel Panel(Ctx, View, Active, PanelMetrics, {});
		if(Panel.Header(s_Title, State.m_ConfirmCloseButton, Localize("Apply bind")))
			return CUi::POPUP_CLOSE_CURRENT;

		CUIRect Content = Panel.ContentRect();
		CUIRect BodyText, ButtonRow, Confirm, Cancel;
		Content.HSplitBottom(DialogMetrics.m_ButtonHeight, &BodyText, &ButtonRow);
		BodyText.HSplitBottom(DialogMetrics.m_LineSpacing, &BodyText, nullptr);

		// 逐条列「键 → 命令」：一组动作会写好几条，只报第一条等于没报。
		// 这一行会顶掉原来的绑定，就在行尾标「会覆盖」；不提「冲突」——两个键各绑各的
		// 本来就合法，唯一要提醒的是「你现在写的会盖掉旧的那条」，Diff 里也已经是 旧 -> 新。
		const std::vector<SPreset> &vPresets = BuiltinPresets();
		const SPreset *pPendingPreset = State.m_PendingPreset < vPresets.size() ? &vPresets[State.m_PendingPreset] : nullptr;
		float LineY = BodyText.y;
		for(const SApplyEntry &Entry : State.m_PendingPlan.m_vEntries)
		{
			if(LineY + SmallLine > BodyText.y + BodyText.h + 0.5f)
				break;
			char aKeyName[64] = {};
			State.m_pConfirmBinds->GetKeyBindName(Entry.m_Slot.m_Key, Entry.m_Slot.m_ModifierMask, aKeyName, sizeof(aKeyName));
			const std::string DisplayKeyName = qm_bind_editor::FormatStandardBindKeyName(Entry.m_Slot.m_Key, Entry.m_Slot.m_ModifierMask, aKeyName);
			std::string Line;
			if(pPendingPreset != nullptr && IsActionSet(*pPendingPreset) && Entry.m_Variant < pPendingPreset->m_vVariants.size())
			{
				Line += Localize(pPendingPreset->m_vVariants[Entry.m_Variant].m_Label.c_str());
				Line += "  ";
			}
			Line += DisplayKeyName;
			Line += Entry.m_Overwrite ? ": " : ": + ";
			if(Entry.m_Overwrite)
				Line += Entry.m_Previous + " -> ";
			Line += Entry.m_Command;
			const bool Overwrites = Entry.m_Conflicts != APPLY_CONFLICT_NONE;
			if(Overwrites)
			{
				Line += "  · ";
				Line += Localize("Overwrites");
			}
			const SWrappedText LineText = WrapText(Line, BodyText.w, SmallSize, 1);
			DrawWrapped(CUIRect{BodyText.x, LineY, BodyText.w, SmallLine}, LineText, SmallSize, SmallLine, TEXTALIGN_ML,
				Overwrites ? ui_token::color::WARNING : ui_token::color::TEXT_SECONDARY, 1.0f);
			LineY += SmallLine;
		}
		if(State.m_PendingPlan.HasConflicts() && LineY + SmallLine <= BodyText.y + BodyText.h + 0.5f)
		{
			char aOverwrites[96];
			str_format(aOverwrites, sizeof(aOverwrites), "%zu %s", State.m_PendingPlan.ConflictCount(), Localize("overwrites"));
			DrawLabel(CUIRect{BodyText.x, LineY, BodyText.w, SmallLine}, aOverwrites, TipSize, TEXTALIGN_ML, ui_token::color::WARNING);
		}

		ButtonRow.VSplitRight(104.0f * Scale, &ButtonRow, &Confirm);
		ButtonRow.VSplitRight(ui_token::spacing::SM * Scale, &ButtonRow, nullptr);
		Cancel = ButtonRow;
		if(ui_widget::SecondaryButton(Ctx, &State.m_CancelButton, Localize("Cancel"), Cancel, !Active))
			return CUi::POPUP_CLOSE_CURRENT;
		if(ui_widget::PrimaryButton(Ctx, &State.m_ConfirmButton, Localize("Apply"), Confirm, !Active))
		{
			CBinds &Binds = *State.m_pConfirmBinds;
			if(ApplyPresetPlan(State.m_PendingPlan, State.m_Undo, [&Binds](const CBindSlot &Slot) { return std::string(Binds.Get(Slot)); }, [&Binds](const CBindSlot &Slot, const char *pCommand) { Binds.Bind(Slot.m_Key, pCommand, false, Slot.m_ModifierMask); }))
			{
				SetStatus(State.m_Status, State.m_StatusTime, State.m_pConfirmClient, Localize("Bind applied - undo available"));
				return CUi::POPUP_CLOSE_CURRENT;
			}
		}
		return CUi::POPUP_KEEP_OPEN;
	}
}

// ---------------------------------------------------------------------------
// 指令工坊
// ---------------------------------------------------------------------------
void CMenus::RenderSettingsBindWorkshop(CUIRect MainView, const bool PrewarmOnly)
{
	g_pUi = Ui();
	g_pTextRender = TextRender();
	const bool ReadOnly = PrewarmOnly || Ui()->RenderOnly();
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(MainView.w);
	const float Scale = Metrics.m_UiScale;
	IUiContext Ctx = SettingsUiContext("settings_bind_workshop", Scale);
	const uint64_t Scope = MakeUiScopeHash("settings_bind_workshop");

	// 全部尺寸只从两个标尺取：ui_token::spacing（间距）与 ui_token::font（字号）。
	const float CardGap = ui_token::spacing::LG * Scale;
	const float Pad = ui_token::settings::CARD_PADDING * Scale;
	const float HeadlineSize = ui_token::font::HEADLINE * Scale;
	const float BodySize = ui_token::font::BODY * Scale;
	const float SmallSize = ui_token::font::SMALL * Scale;
	const float TipSize = ui_token::font::TIP * Scale;
	const float SmallLine = SmallSize * 1.45f;

	SWorkshopState &State = WorkshopState();
	const std::vector<SPreset> &vPresets = BuiltinPresets();
	const bool Enabled = !ReadOnly && !State.m_ConfirmOpen && !Ui()->IsPopupOpen() && !GameClient()->m_KeyBinder.IsActive() && !GameClient()->m_GameConsole.IsActive();

	// 首次进入时探测一遍 cfg 是否已经装过：装过的卡片直接显示 Apply，没装过的
	// 显示 Install and apply。只探测一次，之后由安装动作自己置位，不对每帧做 I/O。
	if(!State.m_CfgProbed)
	{
		State.m_CfgProbed = true;
		IStorage *pStorage = Storage();
		for(size_t Index = 0; pStorage != nullptr && Index < vPresets.size() && Index < MAX_PRESETS; ++Index)
		{
			if(!HasCompleteBuiltinCfgSet(*pStorage, vPresets[Index]))
				continue;
			for(size_t Variant = 0; Variant < vPresets[Index].m_vVariants.size(); ++Variant)
			{
				if(HasBuiltinCfg(vPresets[Index], Variant))
					State.m_aCfgInstalled[Index] |= (1U << Variant);
			}
		}
	}

	// 版式：工具条 / 网格 / 页脚各占固定高度，网格吃掉剩余空间并自己滚动。
	const SWorkshopLayoutFrame Layout = ResolveWorkshopLayout(MainView, Scale);
	const CUIRect &Toolbar = Layout.m_Toolbar;
	const CUIRect &BodyArea = Layout.m_Body;
	const CUIRect &FooterRect = Layout.m_Footer;

	// ---- 工具条：分类胶囊（左） + 搜索（右，定宽） ----
	// 分类胶囊统一走设置页的多选一胶囊组件（与顶部「控制 / 指令工坊 / CFG」
	// 同一套轨道、滑块与文字色），槽位在工具条内均分，不再自绘轨道和横向滚动。
	CUIRect Search, Chips;
	Toolbar.VSplitRight(220.0f * Scale, &Chips, &Search);
	Chips.VSplitRight(ui_token::spacing::SM * Scale, &Chips, nullptr);
	if(State.m_Undo.CanUndo())
	{
		CUIRect Undo;
		Chips.VSplitRight(78.0f * Scale, &Chips, &Undo);
		Chips.VSplitRight(ui_token::spacing::SM * Scale, &Chips, nullptr);
		if(ui_widget::SecondaryButton(Ctx, &State.m_UndoButton, Localize("Undo"), Undo, !Enabled))
		{
			CBinds &Binds = GameClient()->m_Binds;
			const size_t Restored = RestoreUndo(State.m_Undo, [&Binds](const CBindSlot &Slot) { return std::string(Binds.Get(Slot)); }, [&Binds](const CBindSlot &Slot, const char *pCommand) { Binds.Bind(Slot.m_Key, pCommand, false, Slot.m_ModifierMask); });
			State.m_Undo.Clear();
			SetStatus(State.m_Status, State.m_StatusTime, Client(), Restored > 0 ? Localize("Restored previous bind") : Localize("Nothing to undo"));
		}
	}

	{
		CUIRect Strip = Chips;
		Strip.y += (Strip.h - WORKSHOP_CHIP_HEIGHT * Scale) * 0.5f;
		Strip.h = WORKSHOP_CHIP_HEIGHT * Scale;

		// 数据：只有 0 条的分类会被跳过，ALL 永远在（它就是「不过滤」这个动作）。
		constexpr size_t MAX_CHIPS = static_cast<size_t>(ECategory::NUM);
		std::array<ECategory, MAX_CHIPS> aChipValues{};
		std::array<std::string, MAX_CHIPS> aChipLabels{};
		std::array<const char *, MAX_CHIPS> apChipTexts{};
		int NumChips = 0;
		for(int Category = 0; Category < static_cast<int>(ECategory::NUM); ++Category)
		{
			const ECategory Value = static_cast<ECategory>(Category);
			const size_t Count = CountCategory(vPresets, Value);
			if(Value != ECategory::ALL && Count == 0)
				continue;
			char aLabel[96];
			str_format(aLabel, sizeof(aLabel), "%s %zu", Localize(CategoryLabel(Value)), Count);
			aChipLabels[NumChips] = aLabel;
			aChipValues[NumChips] = Value;
			++NumChips;
		}
		for(int Index = 0; Index < NumChips; ++Index)
			apChipTexts[Index] = aChipLabels[Index].c_str();

		// 按钮容器以地址作 UI ID，必须是静态的。
		static CButtonContainer s_aCategoryButtons[MAX_CHIPS];
		int AllSlot = 0;
		int CurrentSlot = 0;
		for(int Index = 0; Index < NumChips; ++Index)
		{
			if(aChipValues[Index] == ECategory::ALL)
				AllSlot = Index;
			if(aChipValues[Index] == State.m_Category)
				CurrentSlot = Index;
		}
		// 搜索跨分类：有查询串时分类不参与过滤，滑块临时停在 ALL 上。
		const bool Searching = State.m_Filter.GetString()[0] != '\0';
		const int HighlightSlot = Searching ? AllSlot : CurrentSlot;
		const int PickedSlot = GameClient()->m_Menus.DoSegmentedChoice(s_aCategoryButtons, apChipTexts.data(), NumChips, HighlightSlot, Strip, ui_token::radius::BASE, nullptr, SmallSize);
		// 点分类就是明确要按分类看：顺带清掉查询串，否则搜索仍然跨分类、点了像没反应。
		if(Enabled && PickedSlot >= 0 && PickedSlot < NumChips && (Searching || PickedSlot != CurrentSlot))
		{
			State.m_Category = aChipValues[PickedSlot];
			if(Searching)
				State.m_Filter.Set("");
		}
	}

	// 搜索框与工具条同高，并且**每一趟渲染都画同一个组件**：只把「是否接收输入」
	// 交给 m_ProcessInput。以前只读/预览趟换成自绘面板，同一个 CLineInput 在同帧里
	// 会从「已渲染」变回「没渲染」，渲染校验会把它当离屏输入收掉，点一下焦点就没了。
	CUIRect SearchField = {Search.x, Search.y + (Search.h - WORKSHOP_CHIP_HEIGHT * Scale) * 0.5f, Search.w, WORKSHOP_CHIP_HEIGHT * Scale};
	{
		// 输入框单独一个 IUiContext：焦点环与清除按钮的动画节点不与页面其它控件混在一条轨道上。
		IUiContext SearchCtx = SettingsUiContext("settings_bind_workshop_search", Scale);
		ui_widget::SInputFieldOptions SearchOptions;
		SearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
		SearchOptions.m_Clearable = true;
		SearchOptions.m_SearchHotkeyEnabled = Enabled;
		SearchOptions.m_ProcessInput = Enabled;
		SearchOptions.m_pPlaceholder = Localize("Search presets");
		SearchOptions.m_FontSize = SmallSize;
		const ui_widget::SInputFieldResult SearchResult = ui_widget::InputField(SearchCtx, &State.m_Filter, SearchField, SearchOptions);
		if(SearchResult.m_Changed || SearchResult.m_Cleared)
			State.m_ScrollRegion.Reset();
		// Esc 只退出输入态：正在打字时 Esc 不该顺手把整个设置页关掉；
		// 回车确认同样交还焦点。两者都要在这里消费掉，否则会被页面层的全局热键接走
		//（Esc 关菜单、回车去按某个顺带获得焦点的按钮）。
		if(Enabled && State.m_Filter.IsActive())
		{
			const bool EnterPressed = Ui()->HotkeyPressed(CUi::HOTKEY_ENTER);
			const bool EscPressed = Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
			if(EscPressed || EnterPressed)
			{
				if(EnterPressed)
					Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
				State.m_Filter.Deactivate();
				Ui()->SetActiveItem(nullptr);
			}
		}
	}

	// ---- 过滤结果 + 滚动位置 ----
	const std::vector<size_t> vFiltered = FilterPresets(vPresets, State.m_Category, State.m_Filter.GetString(), &LocalizeWrapper);
	uint64_t Signature = 1469598103934665603ULL;
	for(const char *p = State.m_Filter.GetString(); p != nullptr && *p != '\0'; ++p)
		Signature = (Signature ^ static_cast<unsigned char>(*p)) * 1099511628211ULL;
	Signature ^= static_cast<uint64_t>(State.m_Category) * 1099511628211ULL;
	if(Signature != State.m_ScrollSignature)
	{
		// 换分类或改查询串就回到顶部：沿用旧偏移会落在空白处。
		State.m_ScrollRegion.Reset();
		State.m_ScrollSignature = Signature;
	}

	// ---- 滚动：与设置页列表同一套（SETTINGS_OUTER 策略 → CScrollRegion） ----
	// 同一份滚轮档位（qm_ui_scroll_step × QmPanelWheelStepMultiplier）、同一档平滑
	// 时长（qm_ui_smooth_scroll_time）、同一个强调色滑块、同一套滚轮归属抢占（一帧
	// 只会被一个滚动区消费）。以前这里走 ui_widget::ScrollContainer：它直接读原始
	// 滚轮键，预热趟与渲染趟各加一次冲量、动画也各推进一次，一格滚轮因此跑出双倍
	// 距离，滑块和内容还各按各的节奏走 —— 用户说的「反过来」「错位」「灰白滑块」
	// 都出在这套与设置页不同的第二套滚动状态里。
	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy({EQmScrollProfile::SETTINGS_OUTER}, Scale, 0.0f);
	const CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	// 测量趟只量不滚：暖机与正式渲染共用一份状态，等于每帧把动画走两遍。
	const bool ScrollActive = !Ui()->MeasurementOnly();
	CUIRect BodyContent = BodyArea;
	if(ScrollActive)
	{
		State.m_ScrollRegion.Begin(&BodyContent, &ScrollParams);
	}

	// 列数按可用宽度推：卡片再窄也要放得下「模式徽标 + 分段方案 + 应用按钮」，
	// 上限保持 3 列，窗口收窄先掉到 2 列、再掉到 1 列。
	constexpr float MIN_CARD_WIDTH = 232.0f;
	const int NumColumns = std::clamp(static_cast<int>((BodyContent.w + CardGap) / (MIN_CARD_WIDTH * Scale + CardGap)), 1, WORKSHOP_COLUMNS);
	const float CardWidth = std::max(1.0f, (BodyContent.w - static_cast<float>(NumColumns - 1) * CardGap) / static_cast<float>(NumColumns));

	// 卡片高度按内容量：说明行数、cfg 提示行、命令框行数、参数行数每张都不一样。
	// 高度写死会让短卡片下面空一大块、长卡片把命令框挤没，也没法错落堆叠。
	// 卡片上「真正会写进去的那条命令」：cfg 变体是 exec 的相对路径，参数变体是替换后的
	// 模板。测量与绘制都走它，用户看到的和确认框里列的永远是同一条。
	const auto CardCommand = [&State](const SPreset &Preset, size_t PresetIndex, size_t VariantIndex) {
		if(VariantRequiresCfg(Preset.m_vVariants[VariantIndex]))
			return CfgExecCommand(Preset, VariantIndex);
		const size_t NumParams = std::min(Preset.m_vParams.size(), MAX_PRESET_PARAMS);
		return ResolveVariantCommand(Preset, VariantIndex, State.m_aaParamValues[PresetIndex].data(), NumParams);
	};
	const auto CardDescription = [](const SPreset &Preset, size_t VariantIndex) {
		const std::string Filtered = FormatPresetDescription(Preset.m_pDescription, VariantIndex);
		return std::string(Localize(Filtered.c_str()));
	};

	const auto MeasureCard = [&](const SPreset &Preset, size_t PresetIndex) -> SWorkshopCardMetrics {
		SWorkshopCardMetrics CardMetrics;
		const float InnerWidth = std::max(1.0f, CardWidth - Pad * 2.0f);
		if(Preset.m_vVariants.empty())
		{
			CardMetrics.m_Height = WORKSHOP_CARD_HEIGHT * Scale;
			return CardMetrics;
		}
		const size_t VariantIndex = std::min(State.m_aVariant[PresetIndex], Preset.m_vVariants.size() - 1);
		const SWrappedText Desc = WrapText(CardDescription(Preset, VariantIndex), InnerWidth, SmallSize, MAX_WRAPPED_LINES);
		CardMetrics.m_DescLines = std::max(1, Desc.m_LineCount);
		CardMetrics.m_DescHeight = static_cast<float>(CardMetrics.m_DescLines) * SmallLine;
		const size_t KeyRows = PresetKeyRows(Preset);
		bool NeedsCfg = false;
		for(size_t Row = 0; Row < KeyRows; ++Row)
			NeedsCfg = NeedsCfg || VariantRequiresCfg(Preset.m_vVariants[VariantForRow(Preset, VariantIndex, Row)]);
		CardMetrics.m_TipHeight = NeedsCfg ? TipSize * 1.5f + ui_token::spacing::XS * Scale : 0.0f;
		const size_t NumParams = std::min(Preset.m_vParams.size(), MAX_PRESET_PARAMS);
		// 命令框：一组动作每个变体各占一行（会写出几条就列几条），互斥方案只显示选中的那版。
		// 行数与绘制处用同一份 WrapText，量出多高就占多高。
		const float CodeWidth = std::max(1.0f, InnerWidth - ui_token::spacing::SM * 2.0f * Scale);
		int CodeLines = 0;
		if(KeyRows > 1)
		{
			for(size_t Row = 0; Row < KeyRows; ++Row)
				CodeLines += std::max(1, WrapText(CardCommand(Preset, PresetIndex, VariantForRow(Preset, VariantIndex, Row)), CodeWidth, SmallSize, 1).m_LineCount);
		}
		else
			CodeLines = WrapText(CardCommand(Preset, PresetIndex, VariantIndex), CodeWidth, SmallSize, NeedsCfg ? 1 : 2).m_LineCount;
		CardMetrics.m_CodeLines = CodeLines;
		CardMetrics.m_CodeHeight = CodeLines > 0 ? static_cast<float>(CodeLines) * SmallLine + ui_token::spacing::SM * 2.0f * Scale : 0.0f;
		// 底栏纵向只问版式层：参数行、模式行、键槽行、应用行由同一份度量算出来，
		// 测量和真正画出来的底栏就不会各说各话。
		const SWorkshopFooterMetrics FooterMetrics = ResolveWorkshopFooterMetrics(InnerWidth, NumParams, KeyRows, Scale);
		const float TopHeight = HeadlineSize + ui_token::spacing::XS * 2.0f * Scale + CardMetrics.m_DescHeight + ui_token::spacing::SM * Scale;
		const float BottomHeight = CardMetrics.m_TipHeight + CardMetrics.m_CodeHeight + ui_token::spacing::SM * Scale + FooterMetrics.Height();
		CardMetrics.m_Height = std::max(WORKSHOP_CARD_HEIGHT * 0.5f * Scale, TopHeight + BottomHeight + Pad * 2.0f);
		return CardMetrics;
	};

	// 量一次缓存一次：只有列宽、缩放、变体、参数或 cfg 安装状态变了才重新量。
	uint64_t CardMetricsKey = 1469598103934665603ULL;
	const auto MixMetricsKey = [&CardMetricsKey](uint64_t Value) {
		CardMetricsKey = (CardMetricsKey ^ Value) * 1099511628211ULL;
	};
	MixMetricsKey(static_cast<uint64_t>(CardWidth * 8.0f));
	MixMetricsKey(static_cast<uint64_t>(Scale * 1024.0f));
	for(size_t KeyIndex = 0; KeyIndex < vPresets.size() && KeyIndex < MAX_PRESETS; ++KeyIndex)
	{
		MixMetricsKey(State.m_aVariant[KeyIndex]);
		MixMetricsKey(State.m_aCfgInstalled[KeyIndex]);
		for(size_t Param = 0; Param < MAX_PRESET_PARAMS; ++Param)
			MixMetricsKey(static_cast<uint64_t>(State.m_aaParamValues[KeyIndex][Param] + 4096));
	}
	if(CardMetricsKey != State.m_CardMetricsKey)
	{
		State.m_CardMetricsKey = CardMetricsKey;
		for(size_t PresetIndex = 0; PresetIndex < vPresets.size() && PresetIndex < MAX_PRESETS; ++PresetIndex)
			State.m_aCardMetrics[PresetIndex] = MeasureCard(vPresets[PresetIndex], PresetIndex);
	}

	if(vFiltered.empty())
	{
		DrawLabel(BodyArea, Localize("No matching presets"), BodySize, TEXTALIGN_MC, ui_token::color::TEXT_SECONDARY);
	}
	else
	{
		// 瀑布流：每张卡放进当前最矮的那一列，从该列底部接着往下堆。卡片高度参差，
		// 所以按列推进 + 逐卡判可见，不再按行 break/continue。
		std::array<float, WORKSHOP_COLUMNS> aColumnBottom{};
		for(size_t Index = 0; Index < vFiltered.size(); ++Index)
		{
			const size_t PresetIndex = vFiltered[Index];
			const SPreset &Preset = vPresets[PresetIndex];
			// 没有变体的预设整张卡都不画：先跳过再登记滚动区，瀑布流里不会留一块空位。
			if(Preset.m_vVariants.empty())
				continue;
			const SWorkshopCardMetrics &CardMetrics = State.m_aCardMetrics[PresetIndex];
			size_t Column = 0;
			for(int Candidate = 1; Candidate < NumColumns; ++Candidate)
			{
				if(aColumnBottom[Candidate] < aColumnBottom[Column] - 0.5f)
					Column = static_cast<size_t>(Candidate);
			}
			CUIRect Card = {BodyContent.x + static_cast<float>(Column) * (CardWidth + CardGap), BodyContent.y + aColumnBottom[Column], CardWidth, CardMetrics.m_Height};
			aColumnBottom[Column] += CardMetrics.m_Height + CardGap;
			// 登记即裁剪：AddRect 同时累积滚动区内容高度并回答「这张卡在不在视口里」，
			// 不可见的卡片不进绘制，也不吃点击。
			if(ScrollActive && !State.m_ScrollRegion.AddRect(Card))
				continue;
			const size_t Variant = std::min(State.m_aVariant[PresetIndex], Preset.m_vVariants.size() - 1);
			const SVariant &SelectedVariant = Preset.m_vVariants[Variant];

			const uint64_t CardKey = (static_cast<uint64_t>(State.m_Category) << 40) ^ (PresetIndex + 1ULL);
			const float Alpha = ResolveAlpha(Ctx, Scope, CardKey);
			// 「已应用」按整批撤销记录判断：一组动作写过几个键都算，不是只看第一个。
			const size_t KeyRows = PresetKeyRows(Preset);
			const std::vector<CBindSlot> &vKeySlots = State.m_aaSKeySlots[PresetIndex];
			bool Applied = false;
			for(size_t Row = 0; Row < KeyRows && Row < vKeySlots.size(); ++Row)
				Applied = Applied || State.m_Undo.Covers(vKeySlots[Row]);

			// 卡片外框走列表卡片组件（qm_list_card）：同一套内边距、卡片圆角与
			// 悬浮/选中白边，与资源贴图网格、皮肤列表的卡片同一个视觉件。
			// 内容排版仍在本文件：组件只切出内容区，标题/说明/底栏的高度由这里算。
			qm_list_card::SMetrics CardFrame;
			CardFrame.m_UiScale = Scale;
			const qm_list_card::SLayout CardLayout = qm_list_card::ResolveLayout(Card, CardFrame.Scaled(), {});
			{
				// 卡片整体淡入淡出也跟着表面走，否则会先亮出一整块再淡出文字。
				CUiScopedControlAlphaScale CardFade(Ctx.m_pUi, std::clamp(Alpha, 0.0f, 1.0f));
				qm_list_card::DrawShell(Ctx, &State.m_aCardSurfaceIds[PresetIndex], CardLayout, Applied, true, &Card);
			}

			CUIRect Inner = CardLayout.m_Content;
			CUIRect Title, Description;
			Inner.HSplitTop(HeadlineSize + ui_token::spacing::XS * Scale, &Title, &Inner);
			Inner.HSplitTop(ui_token::spacing::XS * Scale, nullptr, &Inner);
			// 说明先按实际行数测量再切高度：以前固定占两行，一行说明下面会空出
			// 一整行，和命令框之间就是一大块空白。行数算出来后间距只留 SM 一档。
			const SWrappedText Desc = WrapText(CardDescription(Preset, Variant), Inner.w, SmallSize, MAX_WRAPPED_LINES);
			const int DescLines = std::max(1, Desc.m_LineCount);
			Inner.HSplitTop(static_cast<float>(DescLines) * SmallLine, &Description, &Inner);
			Inner.HSplitTop(ui_token::spacing::SM * Scale, nullptr, &Inner);

			// 会写出去的每个变体是否依赖 cfg、那些 cfg 是否都已落盘，决定主按钮的文案与动作：
			// 一组动作是整套，缺一份就不能只应用一半。
			bool NeedsCfg = false;
			bool Installed = true;
			for(size_t Row = 0; Row < KeyRows; ++Row)
			{
				const size_t RowVariant = VariantForRow(Preset, Variant, Row);
				const bool RowNeedsCfg = VariantRequiresCfg(Preset.m_vVariants[RowVariant]);
				NeedsCfg = NeedsCfg || RowNeedsCfg;
				if(RowNeedsCfg && (State.m_aCfgInstalled[PresetIndex] & (1U << RowVariant)) == 0)
					Installed = false;
			}
			const size_t NumParams = std::min(Preset.m_vParams.size(), MAX_PRESET_PARAMS);
			int *pParamValues = State.m_aaParamValues[PresetIndex].data();

			// 一组动作没有「选哪版」这回事：每个变体都会写出去，所以徽标改说「多动作 N」，
			// 变体胶囊不出现，底下改成每个变体一行键槽。
			const bool Grouped = KeyRows > 1;
			const EMode Mode = InferMode(SelectedVariant.m_Command);
			char aGroupedMode[64] = {};
			const char *pMode = nullptr;
			ColorRGBA ModeColor;
			if(Grouped)
			{
				str_format(aGroupedMode, sizeof(aGroupedMode), "%s %zu", Localize("Multi"), KeyRows);
				pMode = aGroupedMode;
				ModeColor = ui_token::color::ACCENT_PRIMARY;
			}
			else
			{
				pMode = Localize(ModeLabel(Mode));
				ModeColor = Mode == EMode::HOLD ? ui_token::color::WARNING : Mode == EMode::TOGGLE ? ui_token::color::SUCCESS :
														     ui_token::color::ACCENT_PRIMARY;
			}
			const float ModeWidth = ApproxTextWidth(pMode, TipSize) + ui_token::spacing::MD * 2.0f * Scale;
			// 每行左侧的变体名列宽按最长的那一个量，布局层还会再按行宽夹一次。
			float KeyLabelWidth = 0.0f;
			if(Grouped)
			{
				for(size_t Row = 0; Row < KeyRows; ++Row)
					KeyLabelWidth = std::max(KeyLabelWidth, ApproxTextWidth(Localize(Preset.m_vVariants[VariantForRow(Preset, Variant, Row)].m_Label.c_str()), TipSize) + ui_token::spacing::SM * Scale);
			}
			char aVariant[96] = {};
			float VariantWidth = 0.0f;
			if(!Grouped && Preset.m_vVariants.size() > 1)
			{
				str_format(aVariant, sizeof(aVariant), "%s %zu/%zu", Localize("Variants"), Variant + 1, Preset.m_vVariants.size());
				VariantWidth = ApproxTextWidth(aVariant, TipSize) + ui_token::spacing::MD * 2.0f * Scale;
				// 段宽先按「最长的方案名 × 段数」要一次：只写序号的分段控件，
				// 点之前看不出是哪一版。版式层还会按行内可用宽度再夹一次，真放不下才退回序号。
				float WidestLabel = 0.0f;
				for(const SVariant &CandidateVariant : Preset.m_vVariants)
					WidestLabel = std::max(WidestLabel, ApproxTextWidth(Localize(CandidateVariant.m_Label.c_str()), TipSize) + 12.0f * Scale);
				VariantWidth = std::max(VariantWidth, WidestLabel * (float)Preset.m_vVariants.size());
			}
			const char *pApplyText = (NeedsCfg && !Installed) ? Localize("Install and apply") : Localize("Apply");
			// 按钮里的字由组件按 ui_token::font::BODY 画，宽度就按同一个字号量：以前用
			// SmallSize 量，按钮比自己的标签还窄，字只能被压扁或加省略号。
			const float ApplyWidth = ApproxTextWidth(pApplyText, ui_token::font::BODY) + ui_token::spacing::MD * 2.0f * Scale;

			// 底栏（模式行 + 可选步进器 + 键槽行 + 应用行）由版式层切，UI 只往里填内容。
			// 一组动作把「一行一个键槽」扩成「每个变体一行」，卡片高度由测量函数跟着算。
			SWorkshopCardFooterRequest FootRequest;
			FootRequest.m_UiScale = Scale;
			FootRequest.m_ModeBadgeWidth = ModeWidth;
			FootRequest.m_VariantWidth = VariantWidth;
			FootRequest.m_ApplyWidth = ApplyWidth;
			FootRequest.m_NumSteppers = NumParams;
			FootRequest.m_NumKeyRows = KeyRows;
			FootRequest.m_KeyLabelWidth = KeyLabelWidth;
			const SWorkshopCardFooter Footer = ResolveWorkshopCardFooter(Inner, FootRequest);

			DrawLabel(Title, Localize(Preset.m_pTitle), HeadlineSize, TEXTALIGN_ML, ui_token::color::TEXT_PRIMARY, Alpha);
			DrawWrapped(Description, Desc, SmallSize, SmallLine, TEXTALIGN_ML, ui_token::color::TEXT_SECONDARY, Alpha);

			// 命令框：把这一组动作真正会写进 cfg 的命令按行列出来。
			CUIRect CodeArea = Footer.m_CodeArea;
			if(NeedsCfg)
			{
				CUIRect TipRect;
				CodeArea.HSplitTop(TipSize * 1.5f, &TipRect, &CodeArea);
				CodeArea.HSplitTop(ui_token::spacing::XS * Scale, nullptr, &CodeArea);
				const std::string &Error = State.m_aCfgError[PresetIndex];
				if(!Error.empty())
					DrawLabel(TipRect, Error.c_str(), TipSize, TEXTALIGN_ML, ui_token::color::WARNING, Alpha);
				else
					DrawLabel(TipRect, Installed ? Localize("Installed - the cfg file is in your config folder") : Localize("Needs cfg file - install writes it into your config folder"),
						TipSize, TEXTALIGN_ML, Installed ? ui_token::color::SUCCESS : ui_token::color::WARNING, Alpha);
			}
			if(CodeArea.h > 0.0f)
			{
				// 圆角与卡片外层同档（radius::CARD）：代码框是卡片里的一个面，不是贴片。
				DrawPanel(CodeArea, ui_token::color::PREVIEW_BACKDROP.WithAlpha(0.28f * Alpha), ui_token::radius::CARD * Scale, ui_token::color::SURFACE_HIGHLIGHT);
				CUIRect CodeText = CodeArea;
				CodeText.VMargin(ui_token::spacing::SM * Scale, &CodeText);
				CodeText.HMargin(ui_token::spacing::SM * Scale, &CodeText);
				const ColorRGBA CodeColor = ui_token::color::ADAPTIVE_ON_DARK;
				if(Grouped)
				{
					float LineY = CodeText.y;
					for(size_t Row = 0; Row < KeyRows && LineY + SmallLine <= CodeText.y + CodeText.h + 0.5f; ++Row)
					{
						const SWrappedText Line = WrapText(CardCommand(Preset, PresetIndex, VariantForRow(Preset, Variant, Row)), CodeText.w, SmallSize, 1);
						DrawWrapped(CUIRect{CodeText.x, LineY, CodeText.w, SmallLine}, Line, SmallSize, SmallLine, TEXTALIGN_ML, CodeColor, Alpha);
						LineY += SmallLine;
					}
				}
				else
				{
					const SWrappedText Code = WrapText(CardCommand(Preset, PresetIndex, Variant), CodeText.w, SmallSize, NeedsCfg ? 1 : 2);
					DrawWrapped(CodeText, Code, SmallSize, SmallLine, TEXTALIGN_ML, CodeColor, Alpha);
				}
			}

			// 第一行：[模式徽标][变体][来源]。三者都比标题低一档，不抢视线；
			// 一组动作没有「选哪版」这回事，所以这一行只有徽标和来源。
			DrawStatusPill(Footer.m_ModeBadge, pMode, TipSize, ModeColor, Alpha);
			DrawLabel(Footer.m_SourceLabel, Localize(SourceLabel(Preset.m_Source)), TipSize, TEXTALIGN_MR, ui_token::color::TEXT_TIP, Alpha);
			if(VariantWidth > 0.0f && Footer.m_VariantButton.w > 0.0f)
			{
				// 方案是「同一张卡片的第几张」，用胶囊页签组件的轨道 + 滑块 + 命中表达：
				// 段数 = 方案数，按哪段就切到哪版。组件只负责盒子与选中态，文字仍在这里画 ——
				// 段里优先写方案名，放不下才退回序号，否则用户点之前不知道每段是什么。
				CUIRect Slider = Footer.m_VariantButton;
				constexpr size_t MAX_VARIANT_SEGMENTS = 8;
				const size_t VariantCount = std::clamp<size_t>(Preset.m_vVariants.size(), 1, MAX_VARIANT_SEGMENTS);
				const float SegmentWidth = Slider.w / (float)VariantCount;
				std::array<CUIRect, MAX_VARIANT_SEGMENTS> aSegmentRects{};
				for(size_t Segment = 0; Segment < VariantCount; ++Segment)
					aSegmentRects[Segment] = CUIRect{Slider.x + SegmentWidth * (float)Segment, Slider.y, SegmentWidth, Slider.h};

				// 卡片可能整体淡出（筛选/禁用/读模式），组件配色跟着 Alpha 走，
				// 否则会在淡出的卡片上亮一块。
				ui_widget::SCapsuleTabBarStyle Style = GameClient()->m_Menus.SettingsCapsuleTabBarStyle();
				Style.m_CapsuleColor = Style.m_CapsuleColor.WithAlpha(Style.m_CapsuleColor.a * Alpha);
				Style.m_IndicatorColor = Style.m_IndicatorColor.WithAlpha(Style.m_IndicatorColor.a * Alpha);
				Style.m_ActiveLabelColor = Style.m_ActiveLabelColor.WithAlpha(Style.m_ActiveLabelColor.a * Alpha);
				Style.m_InactiveLabelColor = Style.m_InactiveLabelColor.WithAlpha(Style.m_InactiveLabelColor.a * Alpha);
				const int ActiveSegment = (int)std::min<size_t>(Variant, VariantCount - 1);
				// 每张卡片一个独立动画组：共用组号会让滑块从上一张卡片的方向滑过来。
				const uint64_t CapsuleGroup = BuildUiAnimNodeKey(MakeUiScopeHash("settings_bind_workshop_variant_capsule"), (uint64_t)PresetIndex);
				ui_widget::CapsuleTabBarChrome(Ctx, CapsuleGroup, aSegmentRects.data(), (int)VariantCount, ActiveSegment, Style);
				const ui_widget::SCapsuleTabBarIndicator Indicator = ui_widget::CapsuleTabBarIndicatorFor(CapsuleGroup);

				for(size_t Segment = 0; Segment < VariantCount; ++Segment)
				{
					// 段里只写方案名。退回序号后每段都只剩「1/2/3」，点之前完全看不出是哪一版
					// （三格水跳的分段就这么出现过「1」）。名字为空就不写字，放不下就降一档
					// 字号，绝不换成看不懂的数字。
					const std::string &VariantLabel = Segment < Preset.m_vVariants.size() ? Preset.m_vVariants[Segment].m_Label : std::string();
					if(VariantLabel.empty())
						continue;
					const char *pSegmentLabel = Localize(VariantLabel.c_str());
					const float SegmentPadding = 10.0f * Scale;
					float SegmentFont = TipSize;
					const float LabelWidth = ApproxTextWidth(pSegmentLabel, SegmentFont);
					if(LabelWidth + SegmentPadding > SegmentWidth)
					{
						const float Available = std::max(1.0f, SegmentWidth - SegmentPadding);
						SegmentFont = std::max(TipSize * 0.7f, TipSize * std::min(1.0f, Available / std::max(1.0f, LabelWidth)));
					}
					if(ApproxTextWidth(pSegmentLabel, SegmentFont) + 4.0f * Scale > SegmentWidth)
						continue;
					DrawLabel(aSegmentRects[Segment], pSegmentLabel, SegmentFont, TEXTALIGN_MC,
						ui_widget::CapsuleTabBarLabelColor(Ctx, Indicator, &aSegmentRects[Segment], aSegmentRects[Segment], Segment == (size_t)ActiveSegment, Style.m_ActiveLabelColor, Style.m_InactiveLabelColor));
				}

				// 命中由组件判定（含 RenderOnly、裁剪与弹窗遮挡），不再自己按鼠标位置换算。
				if(Enabled)
				{
					const int PressedSegment = ui_widget::CapsuleTabBarPressedIndex(Ctx, aSegmentRects.data(), (int)VariantCount);
					if(PressedSegment >= 0)
						State.m_aVariant[PresetIndex] = (size_t)std::clamp(PressedSegment, 0, (int)VariantCount - 1);
				}
			}

			// 参数行：紧凑步进器，与键槽同高。夹紧与步进全在纯逻辑层。
			for(size_t Param = 0; Param < Footer.m_NumSteppers; ++Param)
			{
				(void)DoParamStepper(Ctx, Footer.m_aSteppers[Param],
					&State.m_aParamMinusButtons[PresetIndex * MAX_PRESET_PARAMS + Param],
					&State.m_aParamPlusButtons[PresetIndex * MAX_PRESET_PARAMS + Param], Preset.m_vParams[Param],
					Localize(Preset.m_vParams[Param].m_pLabel), &pParamValues[Param], TipSize, !Enabled);
			}

			// 第二行：[键槽（吃满剩余宽度）][应用]。未安装时点按钮先装 cfg，装完
			// 同一次点击继续走进确认框，用户不用再点第二次。安装失败把可读原因
			// 留在卡片 TIP 行与状态栏上，不静默。
			for(size_t Row = 0; Row < Footer.m_NumKeyRows && Row < KeyRows; ++Row)
			{
				const CUIRect &SlotRect = Footer.m_aKeySlots[Row];
				if(SlotRect.w <= 0.0f)
					continue;
				if(Grouped)
					DrawLabel(Footer.m_aKeyLabels[Row], Localize(Preset.m_vVariants[VariantForRow(Preset, Variant, Row)].m_Label.c_str()), TipSize, TEXTALIGN_ML, ui_token::color::TEXT_SECONDARY, Alpha);
				// 读键/清除按钮按 (卡片, 行) 各一份：同一张卡的两行共用一个 ID 会互相抢焦点。
				if(Row >= vKeySlots.size())
					continue;
				const size_t ButtonIndex = PresetIndex * MAX_PRESET_KEY_ROWS + Row;
				CBindSlot &RowSlot = State.m_aaSKeySlots[PresetIndex][Row];
				const CKeyBinder::CKeyReaderResult KeyResult = GameClient()->m_KeyBinder.DoKeyReader(
					&State.m_aKeyReaderButtons[ButtonIndex], &State.m_aKeyClearButtons[ButtonIndex],
					&SlotRect, RowSlot, false, SmallSize);
				if(!ReadOnly && !State.m_ConfirmOpen && KeyResult.m_Bind != RowSlot)
					RowSlot = KeyResult.m_Bind;
			}

			// 按钮高度至少容得下一行 BODY 字加上下内边距：窗口缩放后行高会小于字号，
			// 字塞进更矮的框里就显大。底边保持不动，只往上长，不动上面的键槽行。
			CUIRect ApplyButton = Footer.m_ApplyButton;
			// 只在行距以内往上长：再多就会压到上面那一行键槽。
			const float ApplyMinHeight = std::min(ui_token::font::BODY * Scale + ui_token::spacing::XS * 2.0f * Scale, ApplyButton.h + WORKSHOP_ROW_GAP * Scale);
			if(ApplyButton.h < ApplyMinHeight)
			{
				ApplyButton.y += ApplyButton.h - ApplyMinHeight;
				ApplyButton.h = ApplyMinHeight;
			}
			if(ui_widget::PrimaryButton(Ctx, &State.m_aApplyButtons[PresetIndex], pApplyText, ApplyButton, !Enabled || State.m_ConfirmOpen))
			{
				bool CanPlan = true;
				if(NeedsCfg && !Installed)
				{
					std::string Error;
					if(InstallPresetCfgs(Storage(), Preset, Error))
					{
						// 一个预设的 cfg 是一整套（开/关互相 exec），装好就全置位。
						for(size_t CfgVariant = 0; CfgVariant < Preset.m_vVariants.size(); ++CfgVariant)
						{
							if(HasBuiltinCfg(Preset, CfgVariant))
								State.m_aCfgInstalled[PresetIndex] |= (1U << CfgVariant);
						}
						State.m_aCfgError[PresetIndex].clear();
						SetStatus(State.m_Status, State.m_StatusTime, Client(), Localize("cfg installed"));
					}
					else
					{
						State.m_aCfgError[PresetIndex] = Error;
						SetStatus(State.m_Status, State.m_StatusTime, Client(), Error.c_str());
						CanPlan = false;
					}
				}
				if(CanPlan)
				{
					// 一组动作一次规划全部条目：每条自己的键槽与命令，冲突逐条记在计划里；
					// 互斥方案只算选中的那一版，与以前的单条行为一致。
					bool NowInstalled = true;
					for(size_t Row = 0; Row < KeyRows; ++Row)
					{
						const size_t RowVariant = VariantForRow(Preset, Variant, Row);
						if(VariantRequiresCfg(Preset.m_vVariants[RowVariant]) && (State.m_aCfgInstalled[PresetIndex] & (1U << RowVariant)) == 0)
							NowInstalled = false;
					}
					const std::vector<CBindSlot> vSlots(vKeySlots.begin(), vKeySlots.begin() + std::min(KeyRows, vKeySlots.size()));
					const FBoundCommand GetBoundCommand = [this](const CBindSlot &Slot) {
						return Slot.m_Key == KEY_UNKNOWN ? std::string() : std::string(GameClient()->m_Binds.Get(Slot));
					};
					const SApplyPlan Plan = MakePresetPlan(Preset, Variant, vSlots, GetBoundCommand, pParamValues, NumParams, NowInstalled);
					if(!Plan.Valid())
					{
						// 空计划没有 Diff 可确认：直接报错，既不开确认框，也不碰撤销栈。
						SetStatus(State.m_Status, State.m_StatusTime, Client(), Localize("No executable action"));
					}
					else
					{
						State.m_PendingPlan = Plan;
						State.m_PendingPreset = PresetIndex;
						State.m_ConfirmOpen = true;
					}
				}
			}
		}
	}
	if(ScrollActive)
		State.m_ScrollRegion.End();
	// 页脚常驻一行：左侧瞬时状态，右侧结果计数与滚轮提示。

	{
		char aCount[128];
		str_format(aCount, sizeof(aCount), "%zu  %s", vFiltered.size(), Localize("Scroll to browse"));
		DrawLabel(FooterRect, aCount, TipSize, TEXTALIGN_MR, ui_token::color::TEXT_TIP);
	}
	if(!State.m_Status.empty() && Client()->LocalTime() - State.m_StatusTime < 3.0)
		DrawLabel(FooterRect, State.m_Status.c_str(), TipSize, TEXTALIGN_ML, ui_token::color::SUCCESS);

	// ---- 应用确认：走公共二级面板弹层（遮罩、模糊、底层输入与滚动阻断、焦点归还统一由弹层栈处理） ----
	if(State.m_ConfirmOpen && !ReadOnly)
	{
		const CUIRect Screen = *Ui()->Screen();
		const SSettingsContentMetrics DialogMetrics = ResolveSettingsContentMetrics(Screen.w);
		const ui_widget::SSecondaryPanelMetrics PanelMetrics = ui_widget::ResolveSecondaryPanelMetrics(Screen.w, ESettingsSecondaryPanelKind::LIBRARY, Scale);
		const float DialogWidth = std::min(MainView.w * 0.62f, 520.0f * Scale);
		// 高度跟着条目数走：一组动作可能一次写 4 条，固定 196 只会把后几条裁掉。
		const size_t DiffLines = std::max<size_t>(1, State.m_PendingPlan.m_vEntries.size());
		const float BodyHeight = static_cast<float>(DiffLines) * SmallLine + (State.m_PendingPlan.HasConflicts() ? TipSize * 1.45f : 0.0f);
		const float DialogHeight = std::max(0.0f, std::min(Screen.h - ui_token::spacing::MD * 2.0f * Scale,
								  CUi::PopupMenuContentInset() + 2.0f * PanelMetrics.m_Margin + PanelMetrics.m_TitleHeight + 2.0f * PanelMetrics.m_Spacing + PanelMetrics.m_DividerHeight +
									  BodyHeight + ui_token::spacing::MD * Scale + DialogMetrics.m_ButtonHeight));
		State.m_ConfirmCtx = Ctx;
		State.m_pConfirmBinds = &GameClient()->m_Binds;
		State.m_pConfirmClient = Client();
		State.m_ConfirmScale = Scale;
		SPopupMenuProperties Props = ui_widget::SecondaryPanelProperties();
		Props.m_RequireSourceRefresh = true;
		Props.m_SourceFrame = Ui()->PopupSourceFrame();
		Props.m_OnClosed = [] { WorkshopState().m_ConfirmOpen = false; };
		Ui()->DoPopupMenu(&State.m_ConfirmPopup, Screen.x + (Screen.w - DialogWidth) * 0.5f, Screen.y + (Screen.h - DialogHeight) * 0.5f,
			DialogWidth, DialogHeight, &State, DrawConfirmDialog, Props);
		Ui()->RefreshPopupMenuSource(&State.m_ConfirmPopup, true, Ui()->PopupSourceFrame());
		// 弹层创建失败（内存不足等）不能把页面永久锁在「确认中」。
		if(!Ui()->IsPopupOpen(&State.m_ConfirmPopup))
			State.m_ConfirmOpen = false;
	}
}
