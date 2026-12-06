#ifndef GAME_CLIENT_QMUI_QMSEARCHHEADER_H
#define GAME_CLIENT_QMUI_QMSEARCHHEADER_H

#include "UiTokens.h"

#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cstdint>

class CUi;
class IGraphics;
class ITextRender;
struct IUiContext;

namespace qm_search_header
{

	inline constexpr const char *SPLASHES[] = {
		"今天打算恰多少分呢?",
		"栖梦客户端,努力打造最适合中国Tee质的客户端",
		"你的意思是你玩了这么久技术也学不好bind也学不会只会swap和恰吗",
		"如果你觉得好用,把QmClient也捎给你的朋友吧!",
		"BiliBili关注贝塔塔塔塔塔喵,关注贝塔塔塔塔塔谢谢喵",
		"I'm gonna pack my things and leave you behind This feeling's old, and I know that I've made up my mind I hope you feel what I felt when you shattered my soul 'Cause you were cruel, and I'm a fool, so please, let me go",
		"三万分大佬手动跑图,能量微小;一百分萌新自动上分,能量巨大",
		"今天也要对新手温柔一点.....你玩蛇图?!.....还泡在PVP区域?!.......滚出去!",
		"I Like This 👉 QmClient 👈",
		"栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️栖梦❤️",
		"Why not try BestClient😊",
		"你说得对,但是\"说白了做个自瞄又怎么样收你们钱了么?散发铜臭味的客户端天天在串什么?不输个账号密码都进不去的客户端在叫什么?ddnet开发者都没赚到钱给他赚上了\"",
		"Why not try TClient? Actually...QmClient is based on TClient XD",
		"■■■■■■■■■■■■■■[数据删除]■■■■■■■■■■■■■■",
		"为啥要恰分，跑到大半死了想恰分可以理解，图都没跑甚至自己根本跑不过的，恰了有啥意义，分高了水平也就那样,别人一查分以为大佬，一起玩一看菜鸡，别人一看图过了时间很快，一起玩发现啥都不会，现在分高的没啥含金量了，碰到太多恰上去的",
		"这qm不用睡觉吗?怎么老是在我骂他的时候就在线",
		"你知道的，栖梦是我的兄弟，我们曾并肩作战击败过许多对手。在QmClientV2.97.33的至暗时刻，我也是栖梦的忠实用户，我从来没有说过优化的嘲讽以及群内开串的举动。QmClient简直强得不可思议，我认为我们能够产生很棒的化学反应。有时候作出决定很简单，经过许多个日夜的思考，我决定把天赋带给栖梦。我已经迫不及待使用QmClient了。至于NMClient、BestClient和TaterClient ，我祝他们一切顺利",
		"(请输入文本)",
		"(你倒是输啊)",
		"写不完的 Feature，修不完的 Bug，睡不够的觉",
		"QmClient：从入门到放弃，再从放弃到真香",
		"没有什么是重启客户端解决不了的，如果有，那就重装（划掉）",
		"虽然但是，我们的拖尾是真的帅吧？",
		"你好，我是秦始皇，其实我并没有死，现在在 DDNet 里打钱，V我50带你恰分",
		"我测你们码（指正在测试你的客户端代码）",
		"前面忘了，中间忘了，总之 QmClient 启动！",
		"这里本来应该有一句很帅的标语，但栖梦写到一半困了",
		"我承认阁下的实力确实很强，但如果你用的是 QmClient，阁下又该如何应对？",
		"你说的对，但是 QmClient 是由栖梦自主研发的一款全新开源 DDNet 客户端。游戏发生在一个被称作「Teeworlds」的幻想世界……",
		"₵Ⱨ₳₮! ₵Ⱨ₳₮! 刚才那下绝对是服务器丢包！DÜD！我明明按了空格的！",
		"犹豫就会败北，果断就会白给",
	};
	inline constexpr int NUM_SPLASHES = sizeof(SPLASHES) / sizeof(SPLASHES[0]);

	inline constexpr const char *SEARCH_PLACEHOLDERS[] = {
		"截图保存在哪里",
		"灵动岛歌词",
		"碰撞箱",
		"武器弹道辅助线",
		"八角定位",
		"计分板怎么呼出鼠标",
		"快速练习",
		"怎么更换客户端字体",
		"聊天翻译",
		"怎么给皮肤调色",
		"钩子倒计时",
		"绑定轮盘",
		"鼠标灵敏度",
		"旁观模式按键",
		"怎么防止误按自杀键",
		"录制回放",
		"聊天记录在哪里",
		"聊天气泡",
		"语音没有声音怎么办",
		"客户端ID",
		"跨服跟随好友",
		"音频包编辑器",
		"材质编辑器",
		"怎么隐藏雪花特效",
		"单人分身",
		"禅模式",
		"Gores自动切锤",
		"Gores落水榜",
		"Axiom自动登录",
		"计分板游玩时长",
		"分身小窗",
		"分身距离连线",
		"按键显示",
		"角色拖尾",
		"果冻变形",
		"皮肤描边",
		"队伍光晕",
		"皮肤轮换",
		"地图预览",
		"地图标签",
		"怎么把回放导出成视频",
		"高清合影截图",
		"进队怎么自动锁队",
		"关键词自动回复",
		"机关门倒计时",
		"漏踩CP怎么提示",
		"全屏打字看不到输入法",
		"F1怎么搜日志",
	};
	inline constexpr int NUM_SEARCH_PLACEHOLDERS = sizeof(SEARCH_PLACEHOLDERS) / sizeof(SEARCH_PLACEHOLDERS[0]);

	template<typename FAdd>
	void ForEachGlyphPrewarmText(FAdd &&Add, int SplashPixelSize, int PlaceholderPixelSize, uint8_t Priority)
	{
		if(SplashPixelSize > 0)
			for(const char *pText : SPLASHES)
				Add(pText, SplashPixelSize, Priority);
		if(PlaceholderPixelSize > 0)
			for(const char *pText : SEARCH_PLACEHOLDERS)
				Add(pText, PlaceholderPixelSize, Priority);
	}

	struct SLogo
	{
		int m_Left;
		int m_Top;
		int m_Right;
		int m_Bottom;
		float Aspect() const { return (float)(m_Right - m_Left) / (m_Bottom - m_Top); }
	};

	// 三张原图均为 2048×800；固定有效区域与渲染侧的资源列表一一对应。
	inline constexpr SLogo s_aLogos[] = {
		{204, 161, 1709, 658},
		{204, 84, 1709, 718},
		{392, 227, 1677, 658},
	};
	inline constexpr int NUM_LOGOS = sizeof(s_aLogos) / sizeof(s_aLogos[0]);

	inline int CountUtf8Codepoints(const char *pText)
	{
		if(pText == nullptr)
			return 0;
		int Count = 0;
		for(const unsigned char *p = reinterpret_cast<const unsigned char *>(pText); *p != '\0'; ++p)
		{
			if((*p & 0xC0u) != 0x80u)
				++Count;
		}
		return Count;
	}

	inline int GreatestCommonDivisor(int A, int B)
	{
		A = std::max(0, A);
		B = std::max(0, B);
		while(B != 0)
		{
			const int Temp = A % B;
			A = B;
			B = Temp;
		}
		return A;
	}

	class CSession
	{
		uint64_t m_DisplayCycle = 0;
		int m_Index = -1;
		int m_LogoIndex = 0;
		int m_PlaceholderIndex = -1;
		std::array<int, ui_token::search_bar::MAX_SUGGESTION_CHIPS> m_aSuggestionIndices = {-1, -1, -1, -1};
		int m_SuggestionCount = 0;
		int m_SuggestionSeed = 0;
		bool m_Entered = false;

		static int PickDifferentIndex(int Choice, int ChoiceCount, int PreviousIndex)
		{
			const int Index = std::clamp(Choice, 0, ChoiceCount - 1);
			return PreviousIndex >= 0 && Index >= PreviousIndex ? Index + 1 : Index;
		}

		void PopulateSuggestions()
		{
			std::array<int, NUM_SEARCH_PLACEHOLDERS> aCandidates{};
			int CandidateCount = 0;
			for(int Index = 0; Index < NUM_SEARCH_PLACEHOLDERS; ++Index)
			{
				if(Index == m_PlaceholderIndex)
					continue;
				if(CountUtf8Codepoints(SEARCH_PLACEHOLDERS[Index]) <= ui_token::search_bar::SUGGESTION_MAX_CODEPOINTS)
					aCandidates[CandidateCount++] = Index;
			}
			m_aSuggestionIndices.fill(-1);
			m_SuggestionCount = 0;
			if(CandidateCount <= 0)
				return;
			const int TargetCount = std::min(CandidateCount, ui_token::search_bar::MAX_SUGGESTION_CHIPS);
			const int PreviousFirst = m_SuggestionSeed > 0 ? m_SuggestionSeed - 1 : -1;
			const int RawSeed = std::max(0, m_PlaceholderIndex * 7 + std::max(0, m_Index) * 3 + m_LogoIndex * 5 + static_cast<int>(m_DisplayCycle % 97u));
			int Start = RawSeed % CandidateCount;
			if(CandidateCount > 1 && PreviousFirst >= 0 && aCandidates[Start] == PreviousFirst)
				Start = (Start + 1) % CandidateCount;
			int Step = 5;
			while(Step < CandidateCount && GreatestCommonDivisor(Step, CandidateCount) != 1)
				++Step;
			if(GreatestCommonDivisor(Step, CandidateCount) != 1)
				Step = 1;
			for(int i = 0; i < TargetCount; ++i)
			{
				const int Slot = (Start + i * Step) % CandidateCount;
				m_aSuggestionIndices[i] = aCandidates[Slot];
			}
			m_SuggestionCount = TargetCount;
			m_SuggestionSeed = m_aSuggestionIndices[0] + 1;
		}

	public:
		bool NeedsEntry(uint64_t DisplayCycle) const { return !m_Entered || m_DisplayCycle != DisplayCycle; }
		int ChoiceCount() const { return m_Index < 0 ? NUM_SPLASHES : NUM_SPLASHES - 1; }
		int PlaceholderChoiceCount() const { return m_PlaceholderIndex < 0 ? NUM_SEARCH_PLACEHOLDERS : NUM_SEARCH_PLACEHOLDERS - 1; }
		void Enter(uint64_t DisplayCycle, int Choice, int LogoChoice, int PlaceholderChoice = 0)
		{
			if(!NeedsEntry(DisplayCycle))
				return;
			// 略过上次的标语和搜索词，其余候选仍可等概率选中。
			m_Index = PickDifferentIndex(Choice, ChoiceCount(), m_Index);
			m_LogoIndex = std::clamp(LogoChoice, 0, NUM_LOGOS - 1);
			m_PlaceholderIndex = PickDifferentIndex(PlaceholderChoice, PlaceholderChoiceCount(), m_PlaceholderIndex);
			m_DisplayCycle = DisplayCycle;
			m_Entered = true;
			PopulateSuggestions();
		}
		void Leave() { m_Entered = false; }
		const char *Text() const { return SPLASHES[std::max(0, m_Index)]; }
		int LogoIndex() const { return m_LogoIndex; }
		const char *Placeholder() const { return SEARCH_PLACEHOLDERS[std::max(0, m_PlaceholderIndex)]; }
		int SuggestionCount() const { return m_SuggestionCount; }
		const char *Suggestion(int Index) const
		{
			if(Index < 0 || Index >= m_SuggestionCount)
				return nullptr;
			return SEARCH_PLACEHOLDERS[m_aSuggestionIndices[Index]];
		}
		const char *PlaceholderForSubmit(const char *pQuery, bool EnterSubmitted, bool SearchClicked) const
		{
			return (EnterSubmitted || SearchClicked) && (pQuery == nullptr || pQuery[0] == '\0') ? Placeholder() : nullptr;
		}
		const char *PlaceholderForAccept(const char *pQuery, bool AcceptPressed) const
		{
			return PlaceholderForSubmit(pQuery, AcceptPressed, false);
		}
	};

	struct SLayout
	{
		CUIRect m_Logo{};
		CUIRect m_Subtitle{};
		float m_InputOffsetY = 0.0f;
		int m_LogoIndex = 0;
	};

	inline float SubtitleWidth(const CUIRect &Viewport)
	{
		return std::max(0.0f, Viewport.w * 0.7f);
	}

	inline SLayout Layout(const CUIRect &Viewport, float InputHeight, float UiScale, bool HasQuery, int LogoIndex, float TextHeight = 0.0f)
	{
		SLayout Result;
		Result.m_LogoIndex = std::clamp(LogoIndex, 0, NUM_LOGOS - 1);
		if(HasQuery)
			return Result;
		const float Available = std::max(0.0f, Viewport.h - InputHeight);
		Result.m_InputOffsetY = Available * 0.5f;
		const float Gap = 12.0f * UiScale;
		const float SingleLineHeight = 22.0f * UiScale;
		const float SubtitleHeight = std::max(SingleLineHeight, TextHeight);
		const float LogoBudget = std::max(0.0f, Available - SubtitleHeight - 2.0f * Gap);
		// 极矮视口优先保留输入框。
		if(LogoBudget < 20.0f * UiScale || Viewport.w <= 0.0f)
			return Result;
		// 按单行文案确定常规图高，换行时让输入框为新增的行腾出空间。
		const float LogoCenterY = Viewport.h * 0.25f;
		const float CenteredLogoBudget = 2.0f * std::min(LogoCenterY, Result.m_InputOffsetY - LogoCenterY - SingleLineHeight - 2.0f * Gap);
		const bool UseAnchors = CenteredLogoBudget >= 20.0f * UiScale;
		const float LogoHeightBudget = UseAnchors ? std::min(LogoBudget, CenteredLogoBudget) : LogoBudget;
		const float LogoAspect = s_aLogos[Result.m_LogoIndex].Aspect();
		const float LogoWidth = std::min({340.0f * UiScale, Viewport.w * 0.8f, LogoHeightBudget * LogoAspect});
		const float LogoHeight = LogoWidth / LogoAspect;
		const float HeaderHeight = LogoHeight + SubtitleHeight + 2.0f * Gap;
		// 输入框到达底边后，标题组向上让位。
		const float FreeHeight = std::max(0.0f, Available - HeaderHeight);
		const float Top = UseAnchors ? std::min(LogoCenterY - LogoHeight * 0.5f, FreeHeight) : FreeHeight * 0.5f;
		Result.m_Logo = {Viewport.x + (Viewport.w - LogoWidth) * 0.5f, Viewport.y + Top, LogoWidth, LogoHeight};
		const float TextWidth = SubtitleWidth(Viewport);
		Result.m_Subtitle = {Viewport.x + (Viewport.w - TextWidth) * 0.5f, Result.m_Logo.y + LogoHeight + Gap, TextWidth, SubtitleHeight};
		Result.m_InputOffsetY = std::max(Result.m_InputOffsetY, Top + HeaderHeight);
		return Result;
	}

	inline SLayout Layout(const CUIRect &Viewport, float InputHeight, float UiScale, int LogoIndex, float TextHeight = 0.0f)
	{
		return Layout(Viewport, InputHeight, UiScale, false, LogoIndex, TextHeight);
	}

	struct SGlobalSearchLayout
	{
		CUIRect m_ResultsViewport{};
		CUIRect m_Field{};
		bool m_Docked = false;
	};

	inline float GlobalSearchFieldWidth(const CUIRect &Viewport, float UiScale, bool Docked)
	{
		const float Scale = std::max(UiScale, 0.1f);
		const float Ratio = Docked ? ui_token::global_search::DOCKED_WIDTH_RATIO : ui_token::global_search::HERO_WIDTH_RATIO;
		const float MinWidth = (Docked ? ui_token::global_search::DOCKED_MIN_WIDTH : ui_token::global_search::HERO_MIN_WIDTH) * Scale;
		const float MaxWidth = (Docked ? ui_token::global_search::DOCKED_MAX_WIDTH : ui_token::global_search::HERO_MAX_WIDTH) * Scale;
		const float Available = std::max(0.0f, Viewport.w);
		return std::min(std::max(Available * Ratio, std::min(MinWidth, Available)), std::min(MaxWidth, Available));
	}

	inline float GlobalSearchFieldHeight(const float BodySize, float UiScale, bool Docked)
	{
		const float Scale = std::max(UiScale, 0.1f);
		const float Ratio = Docked ? ui_token::global_search::DOCKED_HEIGHT_RATIO : ui_token::global_search::HERO_HEIGHT_RATIO;
		const float MinHeight = (Docked ? ui_token::global_search::DOCKED_MIN_HEIGHT : ui_token::global_search::HERO_MIN_HEIGHT) * Scale;
		const float MaxHeight = (Docked ? ui_token::global_search::DOCKED_MAX_HEIGHT : ui_token::global_search::HERO_MAX_HEIGHT) * Scale;
		return std::clamp(std::max(BodySize, 1.0f) * Ratio, MinHeight, MaxHeight);
	}

	// 空态由 Layout() 给出输入条顶部；结果态固定贴底，并从输入条顶部向上裁结果区。
	inline SGlobalSearchLayout ResolveGlobalSearchLayout(const CUIRect &Viewport, float BodySize, float UiScale, bool Docked, float EmptyFieldTop = 0.0f)
	{
		SGlobalSearchLayout Result;
		Result.m_Docked = Docked;
		const float Width = GlobalSearchFieldWidth(Viewport, UiScale, Docked);
		const float Height = GlobalSearchFieldHeight(BodySize, UiScale, Docked);
		const float BottomMargin = ui_token::global_search::DOCKED_BOTTOM_MARGIN * UiScale;
		const float MaxTop = std::max(0.0f, Viewport.h - Height);
		const float Top = Docked ? Viewport.y + std::max(0.0f, Viewport.h - BottomMargin - Height) : Viewport.y + std::clamp(EmptyFieldTop, 0.0f, MaxTop);
		Result.m_Field = {Viewport.x + (Viewport.w - Width) * 0.5f, Top, Width, Height};
		if(Docked)
		{
			const float ResultsBottom = std::max(Viewport.y, Result.m_Field.y - ui_token::global_search::RESULTS_GAP * UiScale);
			Result.m_ResultsViewport = {Viewport.x, Viewport.y, Viewport.w, std::max(0.0f, ResultsBottom - Viewport.y)};
		}
		return Result;
	}

	struct SSearchHintLayout
	{
		CUIRect m_Suggestion{};
		CUIRect m_Key{};
		CUIRect m_Action{};
	};

	// 推荐词后接键帽和动作提示；推荐词过长时键帽停在右侧，推荐词按剩余宽度省略。
	inline SSearchHintLayout ResolveSearchHintLayout(const CUIRect &Content, float SuggestionWidth, float KeyWidth, float ActionWidth, float KeyHeight, float UiScale)
	{
		SSearchHintLayout Result;
		if(Content.w <= 0.0f || Content.h <= 0.0f)
			return Result;
		const float Gap = ui_token::global_search::HINT_GAP * UiScale;
		const float KeyWidthClamped = std::min(std::max(0.0f, KeyWidth), Content.w);
		const float ActionWidthClamped = std::min(std::max(0.0f, ActionWidth), Content.w);
		const float Reserved = KeyWidthClamped + Gap + ActionWidthClamped;
		const float MaxKeyX = std::max(Content.x, Content.x + Content.w - Reserved);
		const float KeyX = std::clamp(Content.x + std::max(0.0f, SuggestionWidth) + Gap, Content.x, MaxKeyX);
		const float KeyHeightClamped = std::min(std::max(0.0f, KeyHeight), Content.h);
		Result.m_Suggestion = {Content.x, Content.y, std::max(0.0f, KeyX - Gap - Content.x), Content.h};
		Result.m_Key = {KeyX, Content.y + (Content.h - KeyHeightClamped) * 0.5f, KeyWidthClamped, KeyHeightClamped};
		const float ActionX = Result.m_Key.x + Result.m_Key.w + Gap;
		Result.m_Action = {ActionX, Content.y, std::max(0.0f, Content.x + Content.w - ActionX), Content.h};
		return Result;
	}

	struct SSearchBarLayout
	{
		CUIRect m_BarRect{};
		CUIRect m_SuggestionsArea{};
		CUIRect m_SummaryRect{};
		CUIRect m_DividerRect{};
		float m_BarRadius = 0.0f;
		float m_DeckTopDelta = 0.0f;
	};

	// 无卡片悬浮搜索栏的几何求解：空态居中按黄金比例收束并视空间放出快捷词行，
	// 有查询时归顶并铺满卡组宽度，下方顺排统计摘要行与渐隐分隔线。
	inline SSearchBarLayout ResolveSearchBarLayout(const CUIRect &Viewport, float UiScale, bool HasQuery, float InputOffsetY, bool ShowSummary, float CardGap = ui_token::settings::CARD_GAP)
	{
		SSearchBarLayout Result;
		const float Scale = std::max(UiScale, 0.1f);
		const float ViewportWidth = std::max(0.0f, Viewport.w);
		const float ViewportHeight = std::max(0.0f, Viewport.h);
		const float TargetBarHeight = (HasQuery ? ui_token::search_bar::COMPACT_HEIGHT : ui_token::search_bar::HERO_HEIGHT) * Scale;
		const float BarHeight = std::min(ViewportHeight, TargetBarHeight);
		float BarWidth = ViewportWidth;
		float BarX = Viewport.x;
		if(!HasQuery)
		{
			const float MinCenter = ui_token::search_bar::HERO_MIN_CENTER_WIDTH * Scale;
			const float MaxHero = ui_token::search_bar::HERO_MAX_WIDTH * Scale;
			const float PreferredWidth = ViewportWidth <= MinCenter ?
							     ViewportWidth :
							     std::clamp(ViewportWidth * ui_token::search_bar::HERO_WIDTH_RATIO, MinCenter, MaxHero);
			BarWidth = std::min(ViewportWidth, PreferredWidth);
			BarX = Viewport.x + (ViewportWidth - BarWidth) * 0.5f;
		}
		const float BarOffsetY = std::clamp(InputOffsetY, 0.0f, std::max(0.0f, ViewportHeight - BarHeight));
		Result.m_BarRect = {BarX, Viewport.y + BarOffsetY, BarWidth, BarHeight};
		Result.m_BarRadius = BarHeight * 0.5f;
		if(!HasQuery)
		{
			const float ChipsGap = ui_token::search_bar::BAR_TO_CHIPS_GAP * Scale;
			const float ChipHeight = ui_token::search_bar::CHIP_HEIGHT * Scale;
			const float ChipsTop = Result.m_BarRect.y + Result.m_BarRect.h + ChipsGap;
			if(BarWidth > 0.0f && ChipsTop + ChipHeight <= Viewport.y + ViewportHeight)
				Result.m_SuggestionsArea = {BarX, ChipsTop, BarWidth, ChipHeight};
			Result.m_DeckTopDelta = BarOffsetY + BarHeight + std::max(0.0f, CardGap);
			return Result;
		}
		float CursorY = BarOffsetY + BarHeight;
		if(ShowSummary)
		{
			CursorY += ui_token::search_bar::SUMMARY_GAP * Scale;
			const float SummaryHeight = ui_token::search_bar::SUMMARY_HEIGHT * Scale;
			Result.m_SummaryRect = {Viewport.x, Viewport.y + CursorY, ViewportWidth, SummaryHeight};
			CursorY += SummaryHeight + ui_token::search_bar::DIVIDER_GAP * Scale;
			const float DividerHeight = ui_token::search_bar::DIVIDER_HEIGHT * Scale;
			Result.m_DividerRect = {Viewport.x, Viewport.y + CursorY, ViewportWidth, DividerHeight};
			CursorY += DividerHeight + ui_token::search_bar::DIVIDER_GAP * Scale;
		}
		else
		{
			CursorY += std::max(0.0f, CardGap);
		}
		Result.m_DeckTopDelta = CursorY;
		return Result;
	}

	struct SSuggestionRowLayout
	{
		std::array<CUIRect, ui_token::search_bar::MAX_SUGGESTION_CHIPS> m_aChips{};
		int m_Count = 0;
	};

	// 单行居中快捷词胶囊布局：按实测字宽依次装入，超宽即停、不折行不挤破边界。
	inline SSuggestionRowLayout ResolveSuggestionRowLayout(const CUIRect &Area, const float *pTextWidths, int Count, float UiScale)
	{
		SSuggestionRowLayout Result;
		if(Area.w <= 0.0f || Area.h <= 0.0f || pTextWidths == nullptr || Count <= 0)
			return Result;
		const float Scale = std::max(UiScale, 0.1f);
		const float PadX = ui_token::search_bar::CHIP_PAD_X * Scale;
		const float Gap = ui_token::search_bar::CHIP_GAP * Scale;
		const float ChipHeight = std::min(Area.h, ui_token::search_bar::CHIP_HEIGHT * Scale);
		const float ChipY = Area.y + (Area.h - ChipHeight) * 0.5f;
		const int ClampedCount = std::min(Count, ui_token::search_bar::MAX_SUGGESTION_CHIPS);
		std::array<float, ui_token::search_bar::MAX_SUGGESTION_CHIPS> aWidths{};
		float TotalWidth = 0.0f;
		int Used = 0;
		for(int i = 0; i < ClampedCount; ++i)
		{
			const float Width = std::max(0.0f, pTextWidths[i]) + PadX * 2.0f;
			const float Step = (Used > 0 ? Gap : 0.0f) + Width;
			if(TotalWidth + Step > Area.w)
				break;
			aWidths[Used++] = Width;
			TotalWidth += Step;
		}
		if(Used <= 0)
			return Result;
		float CursorX = Area.x + (Area.w - TotalWidth) * 0.5f;
		for(int i = 0; i < Used; ++i)
		{
			Result.m_aChips[i] = {CursorX, ChipY, aWidths[i], ChipHeight};
			CursorX += aWidths[i] + Gap;
		}
		Result.m_Count = Used;
		return Result;
	}

	void Render(CUi *pUi, IGraphics *pGraphics, ITextRender *pTextRender, const SLayout &Layout, const char *pText, float UiScale, float OffsetY);
	void RenderBarShadow(const IUiContext &Ctx, const CUIRect &BarRect, float Radius, float UiScale);

}

#endif
