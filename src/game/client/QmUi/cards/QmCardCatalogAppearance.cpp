/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/system.h>

#include <engine/client/backend/graphics_backend_contract.h>
#include <engine/external/tinyexpr.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/shared/protocol7.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <engine/updater.h>

#include <generated/protocol.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmTextureFade.h>
#include <game/client/QmUi/QmUiPerf.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsCardContentBridge.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsIconOptions.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowControl.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmCardCatalogInternal.h>
#include <game/client/QmUi/cards/QmCardCatalogTeeMetrics.h>
#include <game/client/animstate.h>
#include <game/client/components/chat.h>
#include <game/client/components/countryflags.h>
#include <game/client/components/menu_background.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/chat_gradient.h>
#include <game/client/components/qmclient/chat_message_filter.h>
#include <game/client/components/qmclient/chat_scrollbar.h>
#include <game/client/components/qmclient/friend_heart_icon.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/qm_chat_text_layout.h>
#include <game/client/components/qmclient/qm_hook_coll_geometry.h>
#include <game/client/components/qmclient/settings_resource_preview.h>
#include <game/client/components/qmclient/tee_color_code.h>
#include <game/client/components/qmclient/tee_hue_cycle.h>
#include <game/client/components/qmclient/tee_skin_apply.h>
#include <game/client/components/skins.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/skin.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using namespace FontIcons;
using namespace std::chrono_literals;

namespace
{
	void LogPerfStage(IClient *pClient, const char *pStage, double DurationMs, bool Force = false, const char *pExtra = nullptr)
	{
		QmPerfLogStage("perf/menu", pStage, DurationMs, Force, pClient, nullptr, nullptr, pExtra);
	}

	float LayoutAppearanceChatPreview(CGameClient &GameClient, const CUIRect &Content, float Margin, bool Draw)
	{
		using ERole = EQmChatGradientRole;
		const CChat &Chat = GameClient.m_Chat;
		CUi *pUi = GameClient.Ui();
		ITextRender *pTextRender = GameClient.TextRender();
		constexpr float PreviewScale = 2.0f;
		const bool Modern = g_Config.m_ClChatOld == 0;
		const bool ShowScrollbar = g_Config.m_QmChatShowScrollbar != 0;
		const bool OnRight = g_Config.m_QmChatScrollbarRight != 0;
		const float FontSize = Chat.FontSize() * PreviewScale;
		const float PaddingX = Modern ? Chat.MessagePaddingX() * PreviewScale : 0.0f;
		const float PaddingY = Modern ? Chat.MessagePaddingY() * PreviewScale : 0.0f;
		const float TeeSize = Modern ? Chat.MessageTeeSize() * PreviewScale : 0.0f;
		const float RowHeight = FontSize + PaddingY;
		const float ChatUnitsPerPixel = 300.0f / std::max(1, GameClient.Graphics()->ScreenHeight());
		const float LineSpacing = g_Config.m_QmChatLineSpacing * ChatUnitsPerPixel * PreviewScale;
		CUIRect Inner;
		Content.Margin(Margin, &Inner);
		Inner.w = std::max(0.0f, Inner.w);
		const float ScrollbarReserve = ShowScrollbar ? std::min(Inner.w, QmChatScrollbarWidth(Inner, PreviewScale) + 2.0f * QmChatScrollbarBaseMargin(OnRight, PreviewScale)) : 0.0f;
		const float MessagesX = Inner.x + (!ShowScrollbar || OnRight ? 0.0f : ScrollbarReserve);
		const float TextX = MessagesX + PaddingX / 2.0f;
		const float MessagesWidth = std::max(0.0f, std::min(g_Config.m_ClChatWidth * PreviewScale, Inner.w - ScrollbarReserve));
		const float LineWidth = std::max(1.0f, MessagesWidth - 1.5f * PaddingX);
		const float TeeAdvance = Modern ? std::min(TeeSize + CChat::MESSAGE_TEE_PADDING_RIGHT * PreviewScale, std::max(0.0f, LineWidth - FontSize)) : 0.0f;

		const QmChatMessageFilter::SSettings Filter{g_Config.m_QmChatRelatedOnly != 0, g_Config.m_ClShowChatFriends != 0, g_Config.m_ClShowChatTeamMembersOnly != 0};
		const auto ShowPlayerMessage = [&](bool Friend, bool OtherTeam, bool Mentioned = false) {
			QmChatMessageFilter::SMessage Message;
			Message.m_ClientId = 0;
			Message.m_Friend = Friend;
			Message.m_OtherTeam = OtherTeam;
			Message.m_Mentioned = Mentioned;
			return QmChatMessageFilter::ShouldShow(Filter, Message);
		};

		char aSystemText[256], aHighlightText[256];
		const char *pPlayerName = GameClient.Client()->PlayerName();
		str_format(aSystemText, sizeof(aSystemText), Localize("'%s' entered and joined the game"), pPlayerName);
		str_format(aHighlightText, sizeof(aHighlightText), Localize("Hey, how are you %s?"), pPlayerName);
		const bool HidePrefix = g_Config.m_QmChatHideSystemPrefix != 0;
		struct SChatPreviewLine
		{
			bool m_Visible;
			int m_ClientId;
			const char *m_pName;
			const char *m_pText;
			const char *m_pSkin;
			ERole m_Role;
			unsigned m_Color;
			const char *m_pCount = "";
		};
		const SChatPreviewLine aLines[] = {
			{g_Config.m_ClShowChatSystem != 0, -1, CChat::SystemMessageNamePrefix(HidePrefix), aSystemText, nullptr, ERole::SYSTEM, g_Config.m_ClMessageSystemColor},
			{ShowPlayerMessage(false, true, true), 7, Localize("Random Tee"), aHighlightText, "pinky", ERole::HIGHLIGHT, g_Config.m_ClMessageHighlightColor},
			{ShowPlayerMessage(false, false), 11, Localize("Your Teammate"), Localize("Let's speedrun this!"), "default", ERole::TEAM, g_Config.m_ClMessageTeamColor},
			{ShowPlayerMessage(true, true), 8, Localize("Friend"), Localize("Hello there"), "cammostripes", ERole::FRIEND, g_Config.m_ClMessageFriendColor},
			{ShowPlayerMessage(false, true), 9, Localize("Spammer"), Localize("Hey fools, I'm spamming here!"), "beast", ERole::NORMAL, g_Config.m_ClMessageColor, " [6]"},
			{g_Config.m_QmShowChatClient != 0, -1, CChat::ClientMessageNamePrefix(HidePrefix), Localize("Echo command executed"), nullptr, ERole::CLIENT, g_Config.m_ClMessageClientColor},
		};

		const int PreviousFlags = pTextRender->GetRenderFlags();
		const ColorRGBA PreviousColor = pTextRender->GetTextColor();
		// 测高使用相同字形尺寸和换行规则，排版不随容器的亚像素位置改变。
		pTextRender->SetRenderFlags(PreviousFlags | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
		struct SLineLayout
		{
			float m_Width;
			float m_Height;
			float m_TextTopPadding;
		};
		const auto LayoutText = [&](const SChatPreviewLine &Line, float TextY, bool Render) {
			CTextCursor Prefix;
			Prefix.SetPosition({TextX, TextY});
			Prefix.m_FontSize = FontSize;
			Prefix.m_LineWidth = LineWidth;
			Prefix.m_Flags = Render ? TEXTFLAG_RENDER : 0;
			Prefix.m_CalculateVisualBoundingBox = true;
			const bool Player = Line.m_ClientId >= 0;
			const bool Friend = Line.m_Role == ERole::FRIEND && g_Config.m_ClMessageFriend;
			const ERole Role = Line.m_Role == ERole::FRIEND && !Friend ? ERole::NORMAL : Line.m_Role;
			const auto MessageColor = color_cast<ColorRGBA>(ColorHSLA(Line.m_Role != Role ? g_Config.m_ClMessageColor : Line.m_Color));
			if(Player)
				Prefix.m_X += TeeAdvance;
			const auto EmitPrefix = [&](const char *pText, ColorRGBA Color) {
				if(pText[0] == '\0')
					return;
				if(Render)
					pTextRender->TextColor(Color);
				pTextRender->TextEx(&Prefix, pText);
			};
			if(Friend)
			{
				const EFontPreset PreviousPreset = pTextRender->GetFontPreset();
				pTextRender->SetFontPreset(EFontPreset::DEFAULT_FONT);
				EmitPrefix(QM_FRIEND_HEART_ICON_WITH_SPACE, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageFriendHeartColor)));
				pTextRender->SetFontPreset(PreviousPreset);
			}

			ColorRGBA NameColor = Player ? ColorRGBA(0.8f, 0.8f, 0.8f, 1.0f) : MessageColor;
			if(Role == ERole::TEAM)
				NameColor = g_Config.m_ClChatTeamColors ? GameClient.GetDDTeamColor(1, 0.75f) : CalculateNameColor(ColorHSLA(g_Config.m_ClMessageTeamColor));
			if(g_Config.m_QmChatShowIds && Player)
			{
				char aClientId[16];
				GameClient.FormatClientId(Line.m_ClientId, aClientId, EClientIdFormat::NO_INDENT);
				EmitPrefix(aClientId, NameColor);
			}
			EmitPrefix(Line.m_pName, NameColor);
			EmitPrefix(Line.m_pCount, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.3f));
			if(Player)
				EmitPrefix(": ", NameColor);

			CTextCursor Body = Prefix;
			Body.m_LongestLineWidth = 0.0f;
			if(Modern)
				QmChatApplyMessageIndent(Body);
			SQmColorGradient Gradient{};
			if(Render)
			{
				pTextRender->TextColor(MessageColor);
				Gradient = QmChatGradientStyle(g_Config, Role, MessageColor);
			}
			const CQmChatGradientPaint Paint(pTextRender, Body, Line.m_pText, Render ? &Gradient : nullptr);
			pTextRender->TextEx(&Body, Line.m_pText);

			const float Width = std::clamp(QmChatIndentedContentWidth(Prefix, Body) + 1.5f * PaddingX, 0.0f, MessagesWidth);
			const float TopPadding = Body.m_HasVisualBoundingBox ? std::max(0.0f, Body.m_StartY - Body.m_VisualTop) : 0.0f;
			const float Height = std::max(FontSize, QmChatTextBlockBottom(Body)) + PaddingY + TopPadding;
			return SLineLayout{Width, Height, TopPadding};
		};

		const CUiScopedGaussianBlur BlurScope(Draw ? pUi : nullptr);
		if(Draw)
		{
			Content.Draw(ui_token::color::PREVIEW_SURFACE, IGraphics::CORNER_ALL, ui_token::radius::BASE);
			pUi->ClipEnable(&Content);
		}
		const ColorRGBA Background = QmChatBubbleBackground(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClChatBackgroundColor, true)), !Modern);
		float Y = Inner.y;
		bool HasPreviousLine = false;
		for(const SChatPreviewLine &Line : aLines)
		{
			if(!Line.m_Visible)
				continue;
			if(HasPreviousLine)
				Y += LineSpacing;
			const SLineLayout Layout = LayoutText(Line, Y + PaddingY * 0.5f, false);
			if(Draw)
			{
				if(Modern)
				{
					const CUIRect Bubble{MessagesX, Y, Layout.m_Width, Layout.m_Height};
					const float Radius = ui_token::chat::BubbleRadius(ui_token::chat::BubbleIsSingleLine(Bubble.h, RowHeight), Bubble.h, RowHeight);
					if(g_Config.m_QmGaussianBlur && pUi->GaussianBlurScopeActive())
						pUi->RenderGaussianBlur(Bubble, pUi->GaussianBlurScopeAlpha(), IGraphics::CORNER_ALL, Radius);
					DrawRoundedSurface(pUi, Bubble, Background, ui_token::color::COLOR_TRANSPARENT, Radius);
					if(Line.m_pSkin != nullptr && TeeAdvance > 0.0f)
					{
						CTeeRenderInfo Info;
						Info.Apply(GameClient.m_Skins.FindUnprefixed(Line.m_pSkin));
						Info.m_Size = std::min(TeeSize, TeeAdvance);
						GameClient.RenderTools()->RenderIdleTeeAtCenter(&Info, vec2(TextX + Info.m_Size * 0.5f, Y + Layout.m_TextTopPadding + RowHeight * 0.5f), EMOTE_NORMAL, vec2(1.0f, 0.1f));
					}
				}
				LayoutText(Line, Y + PaddingY * 0.5f + Layout.m_TextTopPadding, true);
			}
			Y += Layout.m_Height;
			HasPreviousLine = true;
		}
		const float HistoryHeight = std::max(RowHeight, Y - Inner.y);
		if(Draw)
		{
			if(ShowScrollbar)
			{
				const float RailHeight = std::min(Inner.h, HistoryHeight);
				const auto Scrollbar = QmResolveChatScrollbarFrame(Inner, Inner.y, RailHeight, RailHeight * 2.0f, 1.0f, OnRight, PreviewScale);
				if(Scrollbar.m_Visible)
					QmDrawChatScrollbar(pUi, Scrollbar.m_Rail, Scrollbar.m_Thumb, false);
			}
			pUi->ClipDisable();
		}
		pTextRender->SetRenderFlags(PreviousFlags);
		pTextRender->TextColor(PreviousColor);
		return HistoryHeight + 2.0f * Margin;
	}
}

uint64_t CMenus::BuildAppearanceSettingsCards(const qm_card_catalog::SQmCardBuildContext &Ctx, std::vector<SSettingsCardDefinition> *pCards, int AppearanceTab)
{
	CUIRect Button{};
	const SSettingsContentMetrics AppearanceMetrics = Ctx.m_Metrics;
	const float AppearanceUiScale = AppearanceMetrics.m_UiScale;
	const float AppearanceBodySize = AppearanceMetrics.m_BodySize;

	const float LineSize = AppearanceMetrics.m_LineHeight;
	const float RowSpacing = AppearanceMetrics.m_LineSpacing;

	// 标题行也是普通行：行距由它自己声明，行后不再补 Space。
	// 与 §9.1 的 DoSettingsSectionHeading 同档：字号取 Metrics.m_HeadlineSize、行高取
	// Metrics.m_LineHeight、段前距取 SectionGap、颜色取 ui_token::settings::SECTION_HEADING_COLOR。
	// 这里保留局部 lambda 是为了外观卡继续走 SettingsTextElement + DoSettingsLabelStreamed
	// 的文本复用与搜索高亮。
	auto DoAppearanceHeading = [this, AppearanceTab](CUIRect &View, const char *pTextId, const char *pText, float FontSize, float LineHeight, float SpacingBefore) {
		CSettingsContentLayoutFlow Flow(View);
		CUIRect Heading;
		if(!Flow.Control(pTextId, LineHeight, Heading, SpacingBefore))
			return;
		CUIElement &HeadingElement = SettingsTextElement(SETTINGS_APPEARANCE, AppearanceTab, pTextId);
		const CUiScopedTextRenderState TextState(*TextRender());
		TextRender()->TextColor(ui_token::settings::SECTION_HEADING_COLOR);
		DoSettingsLabelStreamed(HeadingElement, &Heading, pText, FontSize, TEXTALIGN_ML);
	};
	const IUiContext AppearanceCardCtx = Ctx.m_UiContext;
	const auto DoAppearanceNumericField = [this, AppearanceCardCtx, AppearanceBodySize](int Tab, const char *pTextId, const void *pId, int *pOption, const CUIRect &Rect, const char *pLabel, int Min, int Max, const IScrollbarScale *pScale = &CUi::ms_LinearScrollbarScale, unsigned Flags = 0u, const char *pSuffix = "", const char *pMaxText = nullptr) {
		ui_widget::SNumericFieldOptions Options;
		Options.m_pLabel = pLabel;
		Options.m_pSuffix = pSuffix;
		Options.m_pScale = pScale;
		Options.m_Flags = Flags;
		Options.m_pMaxText = pMaxText;
		Options.m_FontSize = AppearanceBodySize;
		Options.m_LabelAlign = TEXTALIGN_ML;
		Options.m_CommitPolicy = (Flags & CUi::SCROLLBAR_OPTION_DELAYUPDATE) != 0 ? ui_widget::EInputCommitPolicy::ON_RELEASE_OR_SUBMIT : ui_widget::EInputCommitPolicy::LIVE;
		if(PrepareSettingsNumericFieldLabel(SETTINGS_APPEARANCE, Tab, -1, pTextId, Rect, pLabel, Flags, Options))
			return false;
		return ui_widget::NumericField(AppearanceCardCtx, GetSettingsNumericFieldState(pId), pId, pOption, Min, Max, Rect, Options);
	};
	const char *const aAppearanceIds[] = {
		"deck:appearance-hud-main", "deck:appearance-hud-ddrace", "deck:appearance-scoreboard", "deck:appearance-chat-settings", "deck:appearance-chat-messages", "deck:appearance-chat-preview", "deck:appearance-name-plate-settings", "deck:appearance-name-plate-preview", "deck:appearance-hook-collision-main", "deck:appearance-hook-collision-preview", "deck:appearance-info-messages", "deck:appearance-laser-enhanced", "deck:appearance-laser-colors", "deck:appearance-laser-preview", "deck:appearance-entity-render", "deck:appearance-entity-preview"};
	std::array<const qm_card_registry::SCardDefault *, std::size(aAppearanceIds)> aAppearanceDefaults{};
	for(size_t i = 0; i < std::size(aAppearanceIds); ++i)
	{
		aAppearanceDefaults[i] = qm_card_registry::FindByStableId(aAppearanceIds[i]);
		dbg_assert(aAppearanceDefaults[i] != nullptr, "appearance settings card must be registered");
		if(aAppearanceDefaults[i] == nullptr)
			return 0;
	}
	const auto CardSpec = [aAppearanceDefaults](size_t Index) { return SSettingsCardSpec{aAppearanceDefaults[Index]->m_pStableId, Localize(aAppearanceDefaults[Index]->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*aAppearanceDefaults[Index])}; };
	const bool RenderOnly = Ctx.m_ReadOnly;
	const auto ResolveNamePlatePreviewMeasureRevision = [this]() {
		const int aInputs[] = {
			g_Config.m_QmNameplateShowScope,
			g_Config.m_ClNamePlatesClan,
			g_Config.m_ClNamePlatesFriendMark,
			g_Config.m_ClNamePlatesIds,
			g_Config.m_ClNamePlatesIdsSeparateLine,
			g_Config.m_ClNamePlatesStrong,
			g_Config.m_Debug,
			g_Config.m_ClNamePlatesSize,
			g_Config.m_QmShowNameplateTitle,
			g_Config.m_QmNameplateTitleScale,
			g_Config.m_QmTitleTextWave,
			g_Config.m_ClNamePlatesClanSize,
			g_Config.m_ClNamePlatesIdsSize,
			g_Config.m_ClNamePlatesCoordsSize,
			g_Config.m_ClDirectionSize,
			g_Config.m_ClNamePlatesStrongSize,
			g_Config.m_QmNameplateCoords,
			g_Config.m_QmNameplateCoordsOwn,
			g_Config.m_QmNameplateCoordX,
			g_Config.m_QmNameplateCoordY,
			g_Config.m_ClShowDirection,
			g_Config.m_QmNameplateHookStrongWeakScope,
			g_Config.m_QmNameplateFreeMove,
			g_Config.m_QmNameplateFreeMoveX,
			g_Config.m_QmNameplateFreeMoveY,
			g_Config.m_ClDummy,
			g_Config.m_ClNamePlatesOffset,
			g_Config.m_QmNameplateNameOffsetX,
			g_Config.m_QmNameplateNameOffsetY,
			g_Config.m_QmNameplateClanOffsetX,
			g_Config.m_QmNameplateClanOffsetY,
			g_Config.m_QmNameplateHookOffsetX,
			g_Config.m_QmNameplateHookOffsetY,
			g_Config.m_QmNameplateCoordsOffsetX,
			g_Config.m_QmNameplateCoordsOffsetY,
			g_Config.m_QmNameplateKeysLeftOffsetX,
			g_Config.m_QmNameplateKeysLeftOffsetY,
			g_Config.m_QmNameplateKeysUpOffsetX,
			g_Config.m_QmNameplateKeysUpOffsetY,
			g_Config.m_QmNameplateKeysRightOffsetX,
			g_Config.m_QmNameplateKeysRightOffsetY,
			g_Config.m_QmNameplateOffsetsLinked,
			g_Config.m_QmNameplateDummyNameOffsetX,
			g_Config.m_QmNameplateDummyNameOffsetY,
			g_Config.m_QmNameplateDummyClanOffsetX,
			g_Config.m_QmNameplateDummyClanOffsetY,
			g_Config.m_QmNameplateDummyHookOffsetX,
			g_Config.m_QmNameplateDummyHookOffsetY,
			g_Config.m_QmNameplateDummyCoordsOffsetX,
			g_Config.m_QmNameplateDummyCoordsOffsetY,
			g_Config.m_QmNameplateDummyKeysLeftOffsetX,
			g_Config.m_QmNameplateDummyKeysLeftOffsetY,
			g_Config.m_QmNameplateDummyKeysUpOffsetX,
			g_Config.m_QmNameplateDummyKeysUpOffsetY,
			g_Config.m_QmNameplateDummyKeysRightOffsetX,
			g_Config.m_QmNameplateDummyKeysRightOffsetY,
			g_Config.m_QmNameplateDummyWaterHammerOffsetX,
			g_Config.m_QmNameplateDummyWaterHammerOffsetY,
			g_Config.m_QmNameplateDummyWaterHookOffsetX,
			g_Config.m_QmNameplateDummyWaterHookOffsetY,
			g_Config.m_QmNameplateWaterHammerOffsetX,
			g_Config.m_QmNameplateWaterHammerOffsetY,
			g_Config.m_QmNameplateWaterHookOffsetX,
			g_Config.m_QmNameplateWaterHookOffsetY,
			g_Config.m_ClNamePlatesTeamcolors,
			g_Config.m_QmNameplateTextEffects,
			g_Config.m_QmNameplateTextBorderRange,
			g_Config.m_QmNameplateTextGlowRange,
		};
		uint64_t Revision = 1469598103934665603ull;
		for(const int Input : aInputs)
			Revision = (Revision ^ static_cast<uint64_t>(static_cast<uint32_t>(Input))) * 1099511628211ull;
		Revision = (Revision ^ str_quickhash(g_Config.m_QmCustomFont)) * 1099511628211ull;
		Revision = (Revision ^ str_quickhash(g_Config.m_QmCustomFontCjk)) * 1099511628211ull;
		Revision = (Revision ^ str_quickhash(g_Config.m_QmCustomFontIcons)) * 1099511628211ull;
		Revision = (Revision ^ str_quickhash(Client()->PlayerName())) * 1099511628211ull;
		Revision = (Revision ^ str_quickhash(Client()->DummyName())) * 1099511628211ull;
		Revision = (Revision ^ str_quickhash(g_Config.m_PlayerClan)) * 1099511628211ull;
		Revision = (Revision ^ str_quickhash(g_Config.m_ClDummyClan)) * 1099511628211ull;
		return Revision;
	};
	const uint64_t NamePlatePreviewMeasureRevision = AppearanceTab == APPEARANCE_TAB_NAME_PLATE ? ResolveNamePlatePreviewMeasureRevision() : 0;
	const auto BuildDefinitions = [=, this](std::vector<SSettingsCardDefinition> &vCards) {
		vCards.reserve(std::size(aAppearanceIds));
		const auto DeclareDefinition = [&Ctx](SSettingsCardDefinition &Definition) {
			const auto Render = Definition.m_Render;
			Definition.m_RenderMeasured = [Render](CUIRect &Rect) { Render(Rect); };
			qm_card_catalog::UseDeclaredModuleContent(Ctx, Definition);
		};
		// 行距由行自己声明（声明阶段记到上一行末尾），行后不再补 Space：卡底不会多留一档。
		const auto DeclaredToggle = [this, RenderOnly](int Page, int Tab, const void *pId, const char *pTextId, const char *pText, int *pValue, CUIRect *pView, float Height, float Spacing, float FontSize) {
			CSettingsContentLayoutFlow Flow(*pView);
			SLabelProperties RowProps;
			RowProps.m_DisallowNewline = true;
			RowProps.m_StopAtEnd = true;
			RowProps.m_MinimumFontSize = 6.0f;
			return DoSettingsFlowToggleRow(Flow, Page, Tab, -1, pId, pTextId, pText, pValue, Height, RowProps, !RenderOnly, FontSize, nullptr, Spacing);
		};
		const auto RawToggle = [this, RenderOnly](CSettingsContentLayoutFlow &Flow, int Tab, const char *pRowId, const void *pId, const char *pTextId, const char *pText, int *pValue, float Height, int Subtab = -1) {
			CMenus::SSettingsFlowToggleSpec Spec;
			Spec.m_Checked = *pValue != 0;
			Spec.m_pFlipValue = pValue;
			Spec.m_pConfigValue = pValue;
			Spec.m_pOverrideValue = pValue;
			Spec.m_pRowId = pRowId;
			Spec.m_ProcessInput = !RenderOnly;
			return DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, Tab, Subtab, pId, pTextId, pText, Height, Spec);
		};
		const auto AddCard = [&vCards, &CardSpec, &DeclareDefinition](size_t Index, float ContentHeight, FSettingsCardRender Render) {
			const SSettingsCardSpec Spec = CardSpec(Index);
			SSettingsCardDefinition Definition;
			Definition.m_Spec = Spec;
			if(Index == 9 || Index == 13)
			{
				const std::string Id = std::string(Spec.m_pStableId) + ":preview";
				Definition.m_Render = [DrawPreview = std::move(Render), Id, ContentHeight](CUIRect Rect) {
					CSettingsContentLayoutFlow Flow(Rect);
					CUIRect Block;
					if(Flow.Control(Id.c_str(), ContentHeight, Block))
						DrawPreview(Block);
				};
			}
			else
				Definition.m_Render = std::move(Render);
			DeclareDefinition(Definition);
			vCards.push_back(std::move(Definition));
		};
		const auto AddMeasuredCard = [&vCards, &CardSpec, &Ctx](size_t Index, FSettingsCardMeasure Measure, FSettingsCardRender Render) {
			SSettingsCardDefinition Definition;
			Definition.m_Spec = CardSpec(Index);
			Definition.m_Render = std::move(Render);
			qm_settings_content::UseDeclaredBlockContent(Definition, Ctx.m_UiContext.m_pUi, qm_card_catalog::QmCardRenderHook::TextRenderer(Ctx.m_pMenus), std::move(Measure), Ctx.m_Metrics.m_LineSpacing);
			vCards.push_back(std::move(Definition));
		};

		if(AppearanceTab == APPEARANCE_TAB_HUD)
		{
			CPerfTimer HudShellTimer;
			LogPerfStage(Client(), "appearance_hud_text_cache", HudShellTimer.ElapsedMs(), false, "page=appearance tab=hud section=text_cache");
			LogPerfStage(Client(), "appearance_hud_tab_shell", HudShellTimer.ElapsedMs(), false, "page=appearance tab=hud");
			AddCard(0, 0.0f, [=, this](CUIRect ContentRect) mutable {
				CUIRect LeftView = ContentRect;
				CSettingsContentLayoutFlow Flow(LeftView);
				CPerfTimer HudCoreTimer;
				DeclaredToggle(SETTINGS_APPEARANCE, APPEARANCE_TAB_HUD, &g_Config.m_ClShowhud, "appearance-show-ingame-hud", Localize("Show ingame HUD"), &g_Config.m_ClShowhud, &LeftView, LineSize, RowSpacing, AppearanceBodySize);
				// 主 HUD 卡逐行声明：本地时间秒是“始终显示本地时间”的从属行，
				// 必须紧跟父行插入，不能再塞进 DDRace HUD 卡或整组之后。
				const auto ToggleRow = [&](const char *pTextId, const char *pText, int *pValue) {
					SLabelProperties RowProps;
					RowProps.m_DisallowNewline = true;
					RowProps.m_StopAtEnd = true;
					RowProps.m_MinimumFontSize = 6.0f;
					DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_HUD, -1, pValue, pTextId, pText, pValue, LineSize, RowProps, !RenderOnly, AppearanceBodySize);
				};
				ToggleRow("appearance-show-health-shields-ammo", Localize("Show health, shields and ammo"), &g_Config.m_ClShowhudHealthAmmo);
				ToggleRow("appearance-show-score", Localize("Show score"), &g_Config.m_ClShowhudScore);
				ToggleRow("appearance-show-local-time-always", Localize("Show local time always"), &g_Config.m_ClShowLocalTimeAlways);
				if(const auto SecondsScope = SettingsDependentRows::Reveal("local-time-seconds", this, Flow, g_Config.m_ClShowLocalTimeAlways != 0))
				{
					ToggleRow("appearance-show-local-time-seconds", Localize("Show seconds in local time"), &g_Config.m_QmShowLocalTimeSeconds);
				}
				ToggleRow("appearance-show-spectator-cursor", Localize("Show spectator cursor"), &g_Config.m_ClSpecCursor);
				ToggleRow("tclient-render-cursor-spec", Localize("Show the cursor while free spectating"), &g_Config.m_QmRenderCursorSpec);
				if(const auto CursorRows = SettingsDependentRows::Reveal("free-view-cursor", this, Flow, g_Config.m_QmRenderCursorSpec))
				{
					CUIRect Row;
					if(Flow.Control("tclient-freeview-cursor-opacity", LineSize, Row))
						DoAppearanceNumericField(APPEARANCE_TAB_HUD, "tclient-freeview-cursor-opacity", &g_Config.m_QmRenderCursorSpecAlpha, &g_Config.m_QmRenderCursorSpecAlpha, Row, Localize("Freeview cursor opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
				}
				ToggleRow("appearance-show-votes-after-voting", Localize("Show votes window after voting"), &g_Config.m_ClShowVotesAfterVoting);
				ToggleRow("tclient-mini-vote-hud", Localize("Show compact vote HUD"), &g_Config.m_QmMiniVoteHud);
				LogPerfStage(Client(), "appearance_hud_core_section", HudCoreTimer.ElapsedMs(), false, "page=appearance tab=hud section=core");
			});
			AddCard(1, 0.0f, [=, this](CUIRect ContentRect) mutable {
				CUIRect RightView = ContentRect;
				CSettingsContentLayoutFlow Flow(RightView);
				CPerfTimer HudDdraceTimer;
				const auto ToggleRow = [&](const void *pId, const char *pTextId, const char *pText, int *pValue) {
					SLabelProperties RowProps;
					RowProps.m_DisallowNewline = true;
					RowProps.m_StopAtEnd = true;
					RowProps.m_MinimumFontSize = 6.0f;
					DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_HUD, -1, pId, pTextId, pText, pValue, LineSize, RowProps, !RenderOnly, AppearanceBodySize);
				};
				ToggleRow(&g_Config.m_ClShowIds, "appearance-show-client-ids", Localize("Show client IDs"), &g_Config.m_ClShowIds);
				ToggleRow(&g_Config.m_ClShowhudDDRace, "appearance-show-ddrace-hud", Localize("Show DDRace HUD"), &g_Config.m_ClShowhudDDRace);
				// DDRace HUD 的子项：开关打开才出现，显隐走布局过渡。
				if(const auto SubRowsScope = SettingsDependentRows::Reveal("ddrace-sub", this, Flow, g_Config.m_ClShowhudDDRace != 0))
				{
					ToggleRow(&g_Config.m_ClHudRainbowColors, "appearance-hud-rainbow-colors", Localize("HUD rainbow colors"), &g_Config.m_ClHudRainbowColors);
					ToggleRow(&g_Config.m_ClShowhudJumpsIndicator, "appearance-show-jumps-indicator", Localize("Show jumps indicator"), &g_Config.m_ClShowhudJumpsIndicator);
				}
				ToggleRow(&g_Config.m_ClShowhudSpectatorCount, "appearance-show-spectator-count", Localize("Show number of spectators"), &g_Config.m_ClShowhudSpectatorCount);
				ToggleRow(&g_Config.m_ClShowhudDummyActions, "appearance-show-dummy-actions", Localize("Show dummy actions"), &g_Config.m_ClShowhudDummyActions);
				ToggleRow(&g_Config.m_ClShowhudPlayerPosition, "appearance-show-player-position", Localize("Show player position"), &g_Config.m_ClShowhudPlayerPosition);
				if(const auto DummyPositionScope = SettingsDependentRows::Reveal("dummy-position", this, Flow, g_Config.m_ClShowhudPlayerPosition != 0))
				{
					ToggleRow(&g_Config.m_QmShowhudDummyPosition, "appearance-show-dummy-position", Localize("Show dummy position in movement info HUD"), &g_Config.m_QmShowhudDummyPosition);
				}
				ToggleRow(&g_Config.m_ClShowhudPlayerSpeed, "appearance-show-player-speed", Localize("Show player speed"), &g_Config.m_ClShowhudPlayerSpeed);
				if(const auto DummySpeedScope = SettingsDependentRows::Reveal("dummy-speed", this, Flow, g_Config.m_ClShowhudPlayerSpeed != 0))
				{
					ToggleRow(&g_Config.m_QmShowhudDummySpeed, "appearance-show-dummy-speed", Localize("Show dummy velocity in movement info HUD"), &g_Config.m_QmShowhudDummySpeed);
				}
				ToggleRow(&g_Config.m_ClShowhudPlayerAngle, "appearance-show-player-target-angle", Localize("Show player target angle"), &g_Config.m_ClShowhudPlayerAngle);
				if(const auto DummyAngleScope = SettingsDependentRows::Reveal("dummy-angle", this, Flow, g_Config.m_ClShowhudPlayerAngle != 0))
				{
					ToggleRow(&g_Config.m_QmShowhudDummyAngle, "appearance-show-dummy-target-angle", Localize("Show dummy angle in movement info HUD"), &g_Config.m_QmShowhudDummyAngle);
				}
				LogPerfStage(Client(), "appearance_hud_ddrace_section", HudDdraceTimer.ElapsedMs(), false, "page=appearance tab=hud section=ddrace");
				DoSettingsSectionHeading(Ui(), Flow, "appearance-bind-status-heading", Localize("DDRace HUD Pro"), AppearanceMetrics);
				ToggleRow(&g_Config.m_ClShowhudKeyStatusReset, "appearance-show-key-stuck-status", Localize("Show key stuck status"), &g_Config.m_ClShowhudKeyStatusReset);
				ToggleRow(&g_Config.m_ClShowhudKeyStatusHammer, "appearance-show-hammer-status", Localize("Show hammer status"), &g_Config.m_ClShowhudKeyStatusHammer);
				ToggleRow(&g_Config.m_ClShowhudKeyStatusControl, "appearance-show-dummy-control-status", Localize("Show dummy control status"), &g_Config.m_ClShowhudKeyStatusControl);
				ToggleRow(&g_Config.m_ClShowhudKeyStatusSync, "appearance-show-dummy-copy-status", Localize("Show dummy copy status"), &g_Config.m_ClShowhudKeyStatusSync);
			});
			// 计分板颜色组独立成卡：原先塞在 HUD 卡的「个性调整」折叠区里，行 id 保持不变，
			// 设置搜索、文本缓存和既有测试都不需要改 key。
			AddCard(2, 0.0f, [=, this](CUIRect ContentRect) mutable {
				CUIRect ColorView = ContentRect;
				CSettingsContentLayoutFlow Flow(ColorView);
				static CButtonContainer s_AuthedColor, s_SameClanColor, s_FriendsListFriendColor, s_FriendsListClanColor;
				qm_settings_row::SettingsColorRow(this, Flow, &s_AuthedColor, "appearance-color-ClAuthedPlayerColor", AppearanceMetrics, Localize("Authed name color in scoreboard"), &g_Config.m_ClAuthedPlayerColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClAuthedPlayerColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_SameClanColor, "appearance-color-ClSameClanColor", AppearanceMetrics, Localize("Same clan color in scoreboard"), &g_Config.m_ClSameClanColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClSameClanColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_FriendsListFriendColor, "appearance-color-ClFriendsListFriendColor", AppearanceMetrics, Localize("Friend color in friends list"), &g_Config.m_ClFriendsListFriendColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClFriendsListFriendColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_FriendsListClanColor, "appearance-color-ClFriendsListClanColor", AppearanceMetrics, Localize("Clan color in friends list"), &g_Config.m_ClFriendsListClanColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClFriendsListClanColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
			});
			// 消息样式原本是独立子页签，现归入 HUD 页；卡内行与 stable id 保持不变。
			AddCard(10, 0.0f, [=, this](CUIRect ContentRect) mutable {
				CUIRect LeftView = ContentRect;
				CSettingsContentLayoutFlow Flow(LeftView);

				RawToggle(Flow, APPEARANCE_TAB_HUD, "appearance-show-kill-messages", &g_Config.m_ClShowKillMessages, "appearance-show-kill-messages", Localize("Show kill messages"), &g_Config.m_ClShowKillMessages, LineSize);
				RawToggle(Flow, APPEARANCE_TAB_HUD, "appearance-show-finish-messages", &g_Config.m_ClShowFinishMessages, "appearance-show-finish-messages", Localize("Show finish messages"), &g_Config.m_ClShowFinishMessages, LineSize);

				float SectionReveal = 0.0f;
				if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, LeftView, "deck:appearance-info-messages", AppearanceMetrics, &SectionReveal, RenderOnly))
					return;
				const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

				static CButtonContainer s_KillMessageNormalColorId, s_KillMessageHighlightColorId;
				qm_settings_row::SettingsColorRow(this, Flow, &s_KillMessageNormalColorId, "appearance-color-ClKillMessageNormalColor", AppearanceMetrics, Localize("Normal Color"), &g_Config.m_ClKillMessageNormalColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClKillMessageNormalColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_KillMessageHighlightColorId, "appearance-color-ClKillMessageHighlightColor", AppearanceMetrics, Localize("Highlight Color"), &g_Config.m_ClKillMessageHighlightColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClKillMessageHighlightColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
			});
		}
		else if(AppearanceTab == APPEARANCE_TAB_CHAT)
		{
			CChat *pChat = &GameClient()->m_Chat;
			static int s_AppearanceAlwaysShowChat = 0;
			// ***** Chat ***** //
			SSettingsCardDefinition ChatSettingsDefinition;
			ChatSettingsDefinition.m_Spec = CardSpec(3);
			ChatSettingsDefinition.m_Render = [=, this](CUIRect ContentRect) mutable {
				CUIRect LeftView = ContentRect;
				CSettingsContentLayoutFlow Flow(LeftView);

				// General chat settings
				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = g_Config.m_ClShowChat != 0;
					Spec.m_pConfigValue = &g_Config.m_ClShowChat;
					Spec.m_pOverrideValue = &g_Config.m_ClShowChat;
					Spec.m_pRowId = "appearance-show-chat";
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<int *>(pUser);
						*pValue = *pValue ? 0 : 1;
					};
					Spec.m_pUser = &g_Config.m_ClShowChat;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_CHAT, -1, &g_Config.m_ClShowChat, "appearance-show-chat", Localize("Show chat"), LineSize, Spec);
				}

				if(const auto AppearanceAlwaysShowChatRevealScope = SettingsDependentRows::Reveal("appearance-always-show-chat", this, Flow, g_Config.m_ClShowChat))
				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = g_Config.m_ClShowChat == 2;
					Spec.m_pConfigValue = &g_Config.m_ClShowChat;
					Spec.m_pOverrideValue = &g_Config.m_ClShowChat;
					Spec.m_pRowId = "appearance-always-show-chat";
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<int *>(pUser);
						*pValue = *pValue != 2 ? 2 : 1;
					};
					Spec.m_pUser = &g_Config.m_ClShowChat;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_CHAT, -1, &s_AppearanceAlwaysShowChat, "appearance-always-show-chat", Localize("Always show chat"), LineSize, Spec);
				}
				{
					CSettingsContentLayoutFlow GroupFlow(LeftView, AppearanceMetrics.m_LineSpacing);
					RawToggle(GroupFlow, APPEARANCE_TAB_CHAT, "appearance-chat-team-colors", &g_Config.m_ClChatTeamColors, "appearance-chat-team-colors", Localize("Show names in chat in team colors"), &g_Config.m_ClChatTeamColors, LineSize, APPEARANCE_TAB_CHAT);
					RawToggle(GroupFlow, APPEARANCE_TAB_CHAT, "appearance-chat-show-ids", &g_Config.m_QmChatShowIds, "appearance-chat-show-ids", Localize("Show client IDs in chat"), &g_Config.m_QmChatShowIds, LineSize, APPEARANCE_TAB_CHAT);
					RawToggle(GroupFlow, APPEARANCE_TAB_CHAT, "appearance-chat-friends-only", &g_Config.m_ClShowChatFriends, "appearance-chat-friends-only", Localize("Show only chat messages from friends"), &g_Config.m_ClShowChatFriends, LineSize, APPEARANCE_TAB_CHAT);
					RawToggle(GroupFlow, APPEARANCE_TAB_CHAT, "appearance-chat-team-members-only", &g_Config.m_ClShowChatTeamMembersOnly, "appearance-chat-team-members-only", Localize("Show only chat messages from team members"), &g_Config.m_ClShowChatTeamMembersOnly, LineSize, APPEARANCE_TAB_CHAT);
					RawToggle(GroupFlow, APPEARANCE_TAB_CHAT, "appearance-chat-related-only", &g_Config.m_QmChatRelatedOnly, "appearance-chat-related-only", Localize("Only show messages related to me"), &g_Config.m_QmChatRelatedOnly, LineSize, APPEARANCE_TAB_CHAT);
					RawToggle(GroupFlow, APPEARANCE_TAB_CHAT, "appearance-chat-save-draft", &g_Config.m_QmChatSaveDraft, "appearance-chat-save-draft", Localize("Save unsent chat draft"), &g_Config.m_QmChatSaveDraft, LineSize, APPEARANCE_TAB_CHAT);
					RawToggle(GroupFlow, APPEARANCE_TAB_CHAT, "appearance-chat-log-auto-save", &g_Config.m_QmChatLogAutoSave, "appearance-chat-log-auto-save", Localize("Auto save chat log"), &g_Config.m_QmChatLogAutoSave, LineSize, APPEARANCE_TAB_CHAT);
				}
				if(const auto AppearanceChatLogKeepDaysRevealScope = SettingsDependentRows::Reveal("appearance-chat-log-keep-days", this, Flow, g_Config.m_QmChatLogAutoSave))
				{
					if(Flow.Control("appearance-chat-log-keep-days", LineSize, Button))
					{
						DoAppearanceNumericField(APPEARANCE_TAB_CHAT, "appearance-chat-log-keep-days", &g_Config.m_QmChatLogKeepDays, &g_Config.m_QmChatLogKeepDays, Button, Localize("Chat log retention days"), 0, 3650, &CUi::ms_LinearScrollbarScale, 0, "", Localize("Days"));
					}
				}

				float SectionReveal = 0.0f;
				if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, LeftView, "deck:appearance-chat-settings", AppearanceMetrics, &SectionReveal, RenderOnly))
					return;
				const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

				if(DeclaredToggle(SETTINGS_APPEARANCE, APPEARANCE_TAB_CHAT, &g_Config.m_ClChatOld, "appearance-use-old-chat-style", Localize("Use old chat style"), &g_Config.m_ClChatOld, &LeftView, LineSize, RowSpacing, AppearanceBodySize))
					GameClient()->m_Chat.RebuildChat();

				// Profanity censor checkbox intentionally stays disabled here.

				if(Flow.Control("appearance-chat-font-size", LineSize, Button))
				{
					if(DoAppearanceNumericField(APPEARANCE_TAB_CHAT, "appearance-chat-font-size", &g_Config.m_ClChatFontSize, &g_Config.m_ClChatFontSize, Button, Localize("Chat font size"), 10, 100))
					{
						pChat->EnsureCoherentWidth();
						pChat->RebuildChat();
					}
				}

				if(DeclaredToggle(SETTINGS_APPEARANCE, APPEARANCE_TAB_CHAT, &g_Config.m_QmChatSplitView, "appearance-chat-split-view", Localize("Split server and player chat"), &g_Config.m_QmChatSplitView, &LeftView, LineSize, RowSpacing, AppearanceBodySize))
					pChat->RebuildChat();
				if(const auto SplitChatRows = SettingsDependentRows::Reveal("appearance-chat-split-view", this, Flow, g_Config.m_QmChatSplitView != 0))
				{
					if(Flow.Control("appearance-chat-split-server-font-size", LineSize, Button))
					{
						if(DoAppearanceNumericField(APPEARANCE_TAB_CHAT, "appearance-chat-split-server-font-size", &g_Config.m_QmChatSplitServerFontSize, &g_Config.m_QmChatSplitServerFontSize, Button, Localize("Server information font size"), 10, 100))
							pChat->RebuildChat();
					}
					if(Flow.Control("appearance-chat-split-player-font-size", LineSize, Button))
					{
						if(DoAppearanceNumericField(APPEARANCE_TAB_CHAT, "appearance-chat-split-player-font-size", &g_Config.m_QmChatSplitPlayerFontSize, &g_Config.m_QmChatSplitPlayerFontSize, Button, Localize("Player chat font size"), 10, 100))
							pChat->RebuildChat();
					}
					if(Flow.Control("appearance-chat-split-gap", LineSize, Button))
					{
						if(DoAppearanceNumericField(APPEARANCE_TAB_CHAT, "appearance-chat-split-gap", &g_Config.m_QmChatSplitGap, &g_Config.m_QmChatSplitGap, Button, Localize("Server/chat gap"), 0, 120, &CUi::ms_LinearScrollbarScale, 0, " px"))
							pChat->RebuildChat();
					}
				}

				if(Flow.Control("appearance-chat-width", LineSize, Button))
				{
					if(DoAppearanceNumericField(APPEARANCE_TAB_CHAT, "appearance-chat-width", &g_Config.m_ClChatWidth, &g_Config.m_ClChatWidth, Button, Localize("Chat width"), 140, 400))
					{
						pChat->EnsureCoherentFontSize();
						pChat->RebuildChat();
					}
				}

				if(Flow.Control("appearance-chat-line-spacing", LineSize, Button))
				{
					// 行间隔不改变每行内容高度，无需重建布局缓存。
					DoAppearanceNumericField(APPEARANCE_TAB_CHAT, "appearance-chat-line-spacing", &g_Config.m_QmChatLineSpacing, &g_Config.m_QmChatLineSpacing, Button, Localize("Chat line spacing"), 0, 32, &CUi::ms_LinearScrollbarScale, 0, " px");
				}

				static CButtonContainer s_BackgroundColor;
				qm_settings_row::SettingsColorRow(this, Flow, &s_BackgroundColor, "appearance-color-ClChatBackgroundColor", AppearanceMetrics, Localize("Chat background color"), &g_Config.m_ClChatBackgroundColor, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::ClChatBackgroundColor, true)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, true, true);

				RawToggle(Flow, APPEARANCE_TAB_CHAT, "appearance-chat-scrollbar", &g_Config.m_QmChatShowScrollbar, "appearance-chat-scrollbar", Localize("Show chat scrollbar"), &g_Config.m_QmChatShowScrollbar, LineSize);
				if(const auto ChatScrollbarRows = SettingsDependentRows::Reveal("appearance-chat-scrollbar-position", this, Flow, g_Config.m_QmChatShowScrollbar != 0))
				{
					// 两段选择占满整条控制列，并强制胶囊：窄宽也不退化成下拉框。
					qm_settings_row::SSettingsControlRowOptions ScrollbarPositionRowOptions;
					ScrollbarPositionRowOptions.m_Height = LineSize;
					ScrollbarPositionRowOptions.m_Page = SETTINGS_APPEARANCE;
					ScrollbarPositionRowOptions.m_Tab = APPEARANCE_TAB_CHAT;
					ScrollbarPositionRowOptions.m_Subtab = APPEARANCE_TAB_CHAT;
					ScrollbarPositionRowOptions.m_pLabel = Localize("Scrollbar position");
					ScrollbarPositionRowOptions.m_LabelFontSize = AppearanceBodySize;
					qm_settings_row::SettingsControlRow(this, Flow, "appearance-chat-scrollbar-position", AppearanceMetrics, ScrollbarPositionRowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
						static CButtonContainer s_aChatScrollbarPositionButtons[2];
						const char *apPositions[] = {Localize("Left side"), Localize("Right side")};
						const int CurrentPosition = g_Config.m_QmChatScrollbarRight != 0 ? 1 : 0;
						const int SelectedPosition = DoSegmentedChoice(s_aChatScrollbarPositionButtons, apPositions, 2, CurrentPosition, Declared.m_ControlRect, ui_token::radius::PILL, nullptr, AppearanceBodySize, &g_Config.m_QmChatScrollbarRight, nullptr, false);
						if(Flow.Input() && !RenderOnly && !Ui()->RenderOnly() && SelectedPosition >= 0 && SelectedPosition != CurrentPosition)
							g_Config.m_QmChatScrollbarRight = SelectedPosition;
					});
				}
			};
			DeclareDefinition(ChatSettingsDefinition);
			vCards.push_back(std::move(ChatSettingsDefinition));
			AddCard(4, 0.0f, [=, this](CUIRect ContentRect) mutable {
				char aBuf[128];
				CUIRect RightView = ContentRect;
				CSettingsContentLayoutFlow Flow(RightView);
				bool VisibilityChanged = DeclaredToggle(SETTINGS_APPEARANCE, APPEARANCE_TAB_CHAT, &g_Config.m_ClShowChatSystem, "appearance-chat-show-system", Localize("System message"), &g_Config.m_ClShowChatSystem, &RightView, LineSize, RowSpacing, AppearanceBodySize);
				VisibilityChanged |= DeclaredToggle(SETTINGS_APPEARANCE, APPEARANCE_TAB_CHAT, &g_Config.m_ClMessageFriend, "appearance-chat-show-friend", Localize("Friend message"), &g_Config.m_ClMessageFriend, &RightView, LineSize, RowSpacing, AppearanceBodySize);
				str_format(aBuf, sizeof(aBuf), "%s (echo)", Localize("Client message"));
				VisibilityChanged |= DeclaredToggle(SETTINGS_APPEARANCE, APPEARANCE_TAB_CHAT, &g_Config.m_QmShowChatClient, "appearance-chat-show-client", aBuf, &g_Config.m_QmShowChatClient, &RightView, LineSize, RowSpacing, AppearanceBodySize);
				if(VisibilityChanged)
				{
					pChat->RebuildChat();
				}
				if(DeclaredToggle(SETTINGS_APPEARANCE, APPEARANCE_TAB_CHAT, &g_Config.m_QmChatHideSystemPrefix, "appearance-chat-hide-system-prefix", Localize("Hide system message prefix"), &g_Config.m_QmChatHideSystemPrefix, &RightView, LineSize, RowSpacing, AppearanceBodySize))
				{
					pChat->RebuildChat();
				}

				float SectionReveal = 0.0f;
				if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, RightView, "deck:appearance-chat-messages", AppearanceMetrics, &SectionReveal, RenderOnly))
					return;
				const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);
				// 下面的消息颜色行来自已改成「行自己声明行距」的外部 helper；它们和上面这一行之间的间距
				// 由「个性调整」折叠行自己预留（取较大者），所以这里不再额外补。

				// ***** Messages ***** //
				// Message Colors and extra settings
				static CButtonContainer s_SystemMessageReset, s_SystemMessageAdd, s_SystemMessageRemove;
				static unsigned s_aSystemMessageColorValues[CMessageGradient::MAX_COLORS];
				DoMessageGradientLine(&RightView, APPEARANCE_TAB_CHAT, "appearance-chat-system-message", Localize("System message"), &g_Config.m_ClMessageSystemColor, g_Config.m_ClMessageSystemGradient, sizeof(g_Config.m_ClMessageSystemGradient), color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClMessageSystemColor)), &s_SystemMessageReset, &s_SystemMessageAdd, &s_SystemMessageRemove, s_aSystemMessageColorValues, EQmChatGradientRole::SYSTEM, LineSize, RowSpacing, AppearanceBodySize, AppearanceMetrics.m_ButtonHeight);
				static CButtonContainer s_HighlightedMessageReset, s_HighlightedMessageAdd, s_HighlightedMessageRemove;
				static unsigned s_aHighlightedMessageColorValues[CMessageGradient::MAX_COLORS];
				DoMessageGradientLine(&RightView, APPEARANCE_TAB_CHAT, "appearance-chat-highlighted-message", Localize("Highlighted message"), &g_Config.m_ClMessageHighlightColor, g_Config.m_ClMessageHighlightGradient, sizeof(g_Config.m_ClMessageHighlightGradient), color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClMessageHighlightColor)), &s_HighlightedMessageReset, &s_HighlightedMessageAdd, &s_HighlightedMessageRemove, s_aHighlightedMessageColorValues, EQmChatGradientRole::HIGHLIGHT, LineSize, RowSpacing, AppearanceBodySize, AppearanceMetrics.m_ButtonHeight);

				static CButtonContainer s_TeamMessageReset, s_TeamMessageAdd, s_TeamMessageRemove;
				static unsigned s_aTeamMessageColorValues[CMessageGradient::MAX_COLORS];
				DoMessageGradientLine(&RightView, APPEARANCE_TAB_CHAT, "appearance-chat-team-message", Localize("Team message"), &g_Config.m_ClMessageTeamColor, g_Config.m_ClMessageTeamGradient, sizeof(g_Config.m_ClMessageTeamGradient), color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClMessageTeamColor)), &s_TeamMessageReset, &s_TeamMessageAdd, &s_TeamMessageRemove, s_aTeamMessageColorValues, EQmChatGradientRole::TEAM, LineSize, RowSpacing, AppearanceBodySize, AppearanceMetrics.m_ButtonHeight);

				static CButtonContainer s_FriendMessageReset, s_FriendMessageAdd, s_FriendMessageRemove;
				static unsigned s_aFriendMessageColorValues[CMessageGradient::MAX_COLORS];
				DoMessageGradientLine(&RightView, APPEARANCE_TAB_CHAT, "appearance-chat-friend-message", Localize("Friend message"), &g_Config.m_ClMessageFriendColor, g_Config.m_ClMessageFriendGradient, sizeof(g_Config.m_ClMessageFriendGradient), color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClMessageFriendColor)), &s_FriendMessageReset, &s_FriendMessageAdd, &s_FriendMessageRemove, s_aFriendMessageColorValues, EQmChatGradientRole::FRIEND, LineSize, RowSpacing, AppearanceBodySize, AppearanceMetrics.m_ButtonHeight);
				static CButtonContainer s_FriendMessageHeartReset;
				if(const auto FriendHeartRows = SettingsDependentRows::Reveal("appearance-chat-friend-heart", this, Flow, g_Config.m_ClMessageFriend != 0))
				{
					// 好友爱心属于「好友消息」的颜色细节：紧跟在父行下面，走从属行缩进。
					qm_settings_row::SettingsColorRow(this, Flow, &s_FriendMessageHeartReset, "appearance-color-ClMessageFriendHeartColor", AppearanceMetrics, Localize("Friend heart"), &g_Config.m_ClMessageFriendHeartColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClMessageFriendHeartColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				}

				static CButtonContainer s_NormalMessageReset, s_NormalMessageAdd, s_NormalMessageRemove;
				static unsigned s_aNormalMessageColorValues[CMessageGradient::MAX_COLORS];
				DoMessageGradientLine(&RightView, APPEARANCE_TAB_CHAT, "appearance-chat-normal-message", Localize("Normal message"), &g_Config.m_ClMessageColor, g_Config.m_ClMessageGradient, sizeof(g_Config.m_ClMessageGradient), color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClMessageColor)), &s_NormalMessageReset, &s_NormalMessageAdd, &s_NormalMessageRemove, s_aNormalMessageColorValues, EQmChatGradientRole::NORMAL, LineSize, RowSpacing, AppearanceBodySize, AppearanceMetrics.m_ButtonHeight);

				str_format(aBuf, sizeof(aBuf), "%s (echo)", Localize("Client message"));
				static CButtonContainer s_ClientMessageReset, s_ClientMessageAdd, s_ClientMessageRemove;
				static unsigned s_aClientMessageColorValues[CMessageGradient::MAX_COLORS];
				// TClient
				DoMessageGradientLine(&RightView, APPEARANCE_TAB_CHAT, "appearance-chat-client-message", aBuf, &g_Config.m_ClMessageClientColor, g_Config.m_ClMessageClientGradient, sizeof(g_Config.m_ClMessageClientGradient), color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClMessageClientColor)), &s_ClientMessageReset, &s_ClientMessageAdd, &s_ClientMessageRemove, s_aClientMessageColorValues, EQmChatGradientRole::CLIENT, LineSize, RowSpacing, AppearanceBodySize, AppearanceMetrics.m_ButtonHeight);

				RenderQmChatGradientSettings(RightView, AppearanceMetrics);
			});
			AddMeasuredCard(5, [this, RowSpacing](float Width) { return LayoutAppearanceChatPreview(*GameClient(), CUIRect{0.0f, 0.0f, Width, 0.0f}, RowSpacing, false); }, [this, RowSpacing](CUIRect ContentRect) {
				if(!Ui()->DrawingSuppressed())
					LayoutAppearanceChatPreview(*GameClient(), ContentRect, RowSpacing, true); });
		}
		else if(AppearanceTab == APPEARANCE_TAB_NAME_PLATE)
		{
			qm_card_catalog::SQmCardBuildContext CardBuild;
			CardBuild.m_pMenus = this;
			CardBuild.m_ReadOnly = RenderOnly;
			CardBuild.m_Page = Ctx.m_Page;
			CardBuild.m_Metrics = AppearanceMetrics;
			CardBuild.m_UiContext = AppearanceCardCtx;
			qm_card_catalog::BuildCards(CardBuild, qm_card_catalog::NameplateCardStableIds(), vCards);
			const float NamePlatePreviewMinAreaHeight = std::clamp(190.0f * AppearanceUiScale, 160.0f, 210.0f);
			const float NamePlatePreviewControlsHeight = ResolveSettingsRowsHeight(4, LineSize, RowSpacing) + RowSpacing + AppearanceMetrics.m_ButtonHeight;
			const auto ResolveNamePlatePreviewCardHeight = [this, NamePlatePreviewMinAreaHeight, NamePlatePreviewControlsHeight, RowSpacing](float) {
				return std::max(NamePlatePreviewMinAreaHeight, GameClient()->m_NamePlates.MeasurePreviewAreaHeight()) + RowSpacing + NamePlatePreviewControlsHeight;
			};

			AddMeasuredCard(7, ResolveNamePlatePreviewCardHeight, [=, this](CUIRect ContentRect) mutable {
				CUIRect RightView = ContentRect;
				CUIRect PreviewArea, Controls;
				RightView.HSplitBottom(NamePlatePreviewControlsHeight, &PreviewArea, &Controls);
				PreviewArea.HSplitBottom(RowSpacing, &PreviewArea, nullptr);
				PreviewArea.Draw(ui_token::color::SURFACE_OVERLAY, IGraphics::CORNER_ALL, ui_token::radius::CARD);
				const auto NextPreviewControl = [&](CUIRect &Row) {
					ConsumeSettingsMeasuredRow(Controls, LineSize, &Row);
					if(Controls.h > 0.0f)
						Controls.HSplitTop(RowSpacing, nullptr, &Controls);
				};

				NextPreviewControl(Button);
				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = m_DummyNamePlatePreview;
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<bool *>(pUser);
						*pValue = !*pValue;
					};
					Spec.m_pUser = &m_DummyNamePlatePreview;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRect(Button, SETTINGS_APPEARANCE, APPEARANCE_TAB_NAME_PLATE, -1, &m_DummyNamePlatePreview, g_Config.m_ClDummy ? "appearance-preview-player-nameplate" : "appearance-preview-dummy-nameplate", g_Config.m_ClDummy ? Localize("Preview player nameplate") : Localize("Preview dummy nameplate"), Spec);
				}

				NextPreviewControl(Button);
				{
					struct SFreeMoveContext
					{
						int *m_pEnabled;
						int *m_pX;
						int *m_pY;
					} Context{&g_Config.m_QmNameplateFreeMove, &g_Config.m_QmNameplateFreeMoveX, &g_Config.m_QmNameplateFreeMoveY};
					const bool NameplateFreeMoveEnabled = g_Config.m_QmNameplateFreeMove != 0 || g_Config.m_QmNameplateFreeMoveX != 0 || g_Config.m_QmNameplateFreeMoveY != 0;
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = NameplateFreeMoveEnabled;
					Spec.m_pConfigValue = &g_Config.m_QmNameplateFreeMove;
					Spec.m_pOverrideValue = &g_Config.m_QmNameplateFreeMove;
					Spec.m_pfnToggle = [](void *pUser) {
						auto *p = static_cast<SFreeMoveContext *>(pUser);
						const bool Enabled = *p->m_pEnabled != 0 || *p->m_pX != 0 || *p->m_pY != 0;
						*p->m_pEnabled = Enabled ? 0 : 1;
						*p->m_pX = 0;
						*p->m_pY = 0;
					};
					Spec.m_pUser = &Context;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRect(Button, SETTINGS_APPEARANCE, APPEARANCE_TAB_NAME_PLATE, -1, &g_Config.m_QmNameplateFreeMove, "appearance-nameplate-free-move", Localize("Free move"), Spec);
				}

				NextPreviewControl(Button);
				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = g_Config.m_QmNameplateMultiSelect != 0;
					Spec.m_pConfigValue = &g_Config.m_QmNameplateMultiSelect;
					Spec.m_pOverrideValue = &g_Config.m_QmNameplateMultiSelect;
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<int *>(pUser);
						*pValue = *pValue ? 0 : 1;
					};
					Spec.m_pUser = &g_Config.m_QmNameplateMultiSelect;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRect(Button, SETTINGS_APPEARANCE, APPEARANCE_TAB_NAME_PLATE, -1, &g_Config.m_QmNameplateMultiSelect, "appearance-nameplate-multi-select", Localize("Multi-select move"), Spec);
				}

				NextPreviewControl(Button);
				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = g_Config.m_QmNameplateOffsetsLinked != 0;
					Spec.m_pConfigValue = &g_Config.m_QmNameplateOffsetsLinked;
					Spec.m_pOverrideValue = &g_Config.m_QmNameplateOffsetsLinked;
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<int *>(pUser);
						*pValue = *pValue ? 0 : 1;
					};
					Spec.m_pUser = &g_Config.m_QmNameplateOffsetsLinked;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRect(Button, SETTINGS_APPEARANCE, APPEARANCE_TAB_NAME_PLATE, -1, &g_Config.m_QmNameplateOffsetsLinked, "appearance-nameplate-offsets-linked", Localize("Share layout with dummy"), Spec);
				}

				Controls.HSplitTop(AppearanceMetrics.m_ButtonHeight, &Button, &Controls);
				if(Controls.h > 0.0f)
					Controls.HSplitTop(RowSpacing, nullptr, &Controls);
				static CButtonContainer s_NameplateResetLayoutButton;
				if(DoSettingsButton_Menu(SETTINGS_APPEARANCE, APPEARANCE_TAB_NAME_PLATE, APPEARANCE_TAB_NAME_PLATE, &s_NameplateResetLayoutButton, "appearance-nameplate-reset-layout", Localize("Reset layout"), 0, &Button))
				{
					g_Config.m_QmNameplateKeysLeftOffsetX = CConfig::ms_QmNameplateKeysLeftOffsetX;
					g_Config.m_QmNameplateKeysLeftOffsetY = CConfig::ms_QmNameplateKeysLeftOffsetY;
					g_Config.m_QmNameplateKeysUpOffsetX = CConfig::ms_QmNameplateKeysUpOffsetX;
					g_Config.m_QmNameplateKeysUpOffsetY = CConfig::ms_QmNameplateKeysUpOffsetY;
					g_Config.m_QmNameplateKeysRightOffsetX = CConfig::ms_QmNameplateKeysRightOffsetX;
					g_Config.m_QmNameplateKeysRightOffsetY = CConfig::ms_QmNameplateKeysRightOffsetY;
					g_Config.m_QmNameplateDummyNameOffsetX = CConfig::ms_QmNameplateDummyNameOffsetX;
					g_Config.m_QmNameplateDummyNameOffsetY = CConfig::ms_QmNameplateDummyNameOffsetY;
					g_Config.m_QmNameplateDummyTitleOffsetX = CConfig::ms_QmNameplateDummyTitleOffsetX;
					g_Config.m_QmNameplateDummyTitleOffsetY = CConfig::ms_QmNameplateDummyTitleOffsetY;
					g_Config.m_QmNameplateDummyClanOffsetX = CConfig::ms_QmNameplateDummyClanOffsetX;
					g_Config.m_QmNameplateDummyClanOffsetY = CConfig::ms_QmNameplateDummyClanOffsetY;
					g_Config.m_QmNameplateDummyHookOffsetX = CConfig::ms_QmNameplateDummyHookOffsetX;
					g_Config.m_QmNameplateDummyHookOffsetY = CConfig::ms_QmNameplateDummyHookOffsetY;
					g_Config.m_QmNameplateDummyCoordsOffsetX = CConfig::ms_QmNameplateDummyCoordsOffsetX;
					g_Config.m_QmNameplateDummyCoordsOffsetY = CConfig::ms_QmNameplateDummyCoordsOffsetY;
					g_Config.m_QmNameplateDummyKeysLeftOffsetX = CConfig::ms_QmNameplateDummyKeysLeftOffsetX;
					g_Config.m_QmNameplateDummyKeysLeftOffsetY = CConfig::ms_QmNameplateDummyKeysLeftOffsetY;
					g_Config.m_QmNameplateDummyKeysUpOffsetX = CConfig::ms_QmNameplateDummyKeysUpOffsetX;
					g_Config.m_QmNameplateDummyKeysUpOffsetY = CConfig::ms_QmNameplateDummyKeysUpOffsetY;
					g_Config.m_QmNameplateDummyKeysRightOffsetX = CConfig::ms_QmNameplateDummyKeysRightOffsetX;
					g_Config.m_QmNameplateDummyKeysRightOffsetY = CConfig::ms_QmNameplateDummyKeysRightOffsetY;
					g_Config.m_QmNameplateDummyWaterHammerOffsetX = CConfig::ms_QmNameplateDummyWaterHammerOffsetX;
					g_Config.m_QmNameplateDummyWaterHammerOffsetY = CConfig::ms_QmNameplateDummyWaterHammerOffsetY;
					g_Config.m_QmNameplateDummyWaterHookOffsetX = CConfig::ms_QmNameplateDummyWaterHookOffsetX;
					g_Config.m_QmNameplateDummyWaterHookOffsetY = CConfig::ms_QmNameplateDummyWaterHookOffsetY;
					g_Config.m_QmNameplateWaterHammerOffsetX = CConfig::ms_QmNameplateWaterHammerOffsetX;
					g_Config.m_QmNameplateWaterHammerOffsetY = CConfig::ms_QmNameplateWaterHammerOffsetY;
					g_Config.m_QmNameplateWaterHookOffsetX = CConfig::ms_QmNameplateWaterHookOffsetX;
					g_Config.m_QmNameplateWaterHookOffsetY = CConfig::ms_QmNameplateWaterHookOffsetY;
					g_Config.m_QmNameplateCoordsOffsetX = CConfig::ms_QmNameplateCoordsOffsetX;
					g_Config.m_QmNameplateCoordsOffsetY = CConfig::ms_QmNameplateCoordsOffsetY;
					g_Config.m_QmNameplateHookOffsetX = CConfig::ms_QmNameplateHookOffsetX;
					g_Config.m_QmNameplateHookOffsetY = CConfig::ms_QmNameplateHookOffsetY;
					g_Config.m_QmNameplateClanOffsetX = CConfig::ms_QmNameplateClanOffsetX;
					g_Config.m_QmNameplateClanOffsetY = CConfig::ms_QmNameplateClanOffsetY;
					g_Config.m_QmNameplateNameOffsetX = CConfig::ms_QmNameplateNameOffsetX;
					g_Config.m_QmNameplateNameOffsetY = CConfig::ms_QmNameplateNameOffsetY;
					g_Config.m_QmNameplateTitleOffsetX = CConfig::ms_QmNameplateTitleOffsetX;
					g_Config.m_QmNameplateTitleOffsetY = CConfig::ms_QmNameplateTitleOffsetY;
				}
				int Dummy = g_Config.m_ClDummy != (m_DummyNamePlatePreview ? 1 : 0);
				GameClient()->m_NamePlates.RenderNamePlatePreview(PreviewArea, Dummy); });
		}
		else if(AppearanceTab == APPEARANCE_TAB_ENTITY)
		{
			AddCard(14, 0.0f, [=, this](CUIRect ContentRect) mutable {
				qm_card_catalog::QmCardRenderHook::RenderQmVisualEntityRenderContent(this, ContentRect, LineSize, AppearanceBodySize, RowSpacing, Ctx.m_LabelWidth, RenderOnly);
			});
			AddCard(15, 0.0f, [=, this](CUIRect ContentRect) mutable {
				RenderQmVisualEntityPreviewContent(ContentRect, LineSize, AppearanceBodySize, RowSpacing, RenderOnly);
			});
		}
		else if(AppearanceTab == APPEARANCE_TAB_HOOK_COLLISION)
		{
			static int s_AppearanceAlwaysShowHookCollOwn = 0;
			static int s_AppearanceAlwaysShowHookCollOther = 0;
			const float HookCollisionRightMinCardHeight =
				(50.0f + 4.0f * RowSpacing) * 5.0f + LineSize;
			AddCard(8, 0.0f, [=, this](CUIRect ContentRect) mutable {
				CUIRect LeftView = ContentRect;
				CSettingsContentLayoutFlow Flow(LeftView);

				// General hookline settings
				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = g_Config.m_ClShowHookCollOwn != 0;
					Spec.m_pConfigValue = &g_Config.m_ClShowHookCollOwn;
					Spec.m_pOverrideValue = &g_Config.m_ClShowHookCollOwn;
					Spec.m_pRowId = "appearance-show-own-hook-collision";
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<int *>(pUser);
						*pValue = *pValue ? 0 : 1;
					};
					Spec.m_pUser = &g_Config.m_ClShowHookCollOwn;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_HOOK_COLLISION, -1, &g_Config.m_ClShowHookCollOwn, "appearance-show-own-hook-collision", Localize("Show own player's hook collision line"), LineSize, Spec);
				}

				if(const auto AppearanceHookCollOwnRevealScope = SettingsDependentRows::Reveal("appearance-hook-coll-own", this, Flow, g_Config.m_ClShowHookCollOwn))
				{
					{
						CMenus::SSettingsFlowToggleSpec Spec;
						Spec.m_Checked = g_Config.m_ClShowHookCollOwn == 2;
						Spec.m_pConfigValue = &g_Config.m_ClShowHookCollOwn;
						Spec.m_pOverrideValue = &g_Config.m_ClShowHookCollOwn;
						Spec.m_pRowId = "appearance-always-show-own-hook-collision";
						Spec.m_pfnToggle = [](void *pUser) {
							auto *pValue = static_cast<int *>(pUser);
							*pValue = *pValue != 2 ? 2 : 1;
						};
						Spec.m_pUser = &g_Config.m_ClShowHookCollOwn;
						Spec.m_ProcessInput = !RenderOnly;
						DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_HOOK_COLLISION, -1, &s_AppearanceAlwaysShowHookCollOwn, "appearance-always-show-own-hook-collision", Localize("Always show own player's hook collision line"), LineSize, Spec);
					}

					if(Flow.Control("appearance-hook-collision-own-width", LineSize, Button))
					{
						DoAppearanceNumericField(APPEARANCE_TAB_HOOK_COLLISION, "appearance-hook-collision-own-width", &g_Config.m_ClHookCollSize, &g_Config.m_ClHookCollSize, Button, Localize("Hook collision line width"), 0, 20, &CUi::ms_LinearScrollbarScale);
					}

					if(Flow.Control("appearance-hook-collision-own-opacity", LineSize, Button))
					{
						DoAppearanceNumericField(APPEARANCE_TAB_HOOK_COLLISION, "appearance-hook-collision-own-opacity", &g_Config.m_ClHookCollAlpha, &g_Config.m_ClHookCollAlpha, Button, Localize("Hook collision line opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
					}
				}

				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = g_Config.m_ClShowHookCollOther != 0;
					Spec.m_pConfigValue = &g_Config.m_ClShowHookCollOther;
					Spec.m_pOverrideValue = &g_Config.m_ClShowHookCollOther;
					Spec.m_pRowId = "appearance-show-other-hook-collision";
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<int *>(pUser);
						*pValue = *pValue >= 1 ? 0 : 1;
					};
					Spec.m_pUser = &g_Config.m_ClShowHookCollOther;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_HOOK_COLLISION, -1, &g_Config.m_ClShowHookCollOther, "appearance-show-other-hook-collision", Localize("Show other players' hook collision lines"), LineSize, Spec);
				}

				if(const auto AppearanceHookCollOtherRevealScope = SettingsDependentRows::Reveal("appearance-hook-coll-other", this, Flow, g_Config.m_ClShowHookCollOther))
				{
					{
						CMenus::SSettingsFlowToggleSpec Spec;
						Spec.m_Checked = g_Config.m_ClShowHookCollOther == 2;
						Spec.m_pConfigValue = &g_Config.m_ClShowHookCollOther;
						Spec.m_pOverrideValue = &g_Config.m_ClShowHookCollOther;
						Spec.m_pRowId = "appearance-always-show-other-hook-collision";
						Spec.m_pfnToggle = [](void *pUser) {
							auto *pValue = static_cast<int *>(pUser);
							*pValue = *pValue != 2 ? 2 : 1;
						};
						Spec.m_pUser = &g_Config.m_ClShowHookCollOther;
						Spec.m_ProcessInput = !RenderOnly;
						DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_HOOK_COLLISION, -1, &s_AppearanceAlwaysShowHookCollOther, "appearance-always-show-other-hook-collision", Localize("Always show other players' hook collision lines"), LineSize, Spec);
					}

					if(Flow.Control("appearance-hook-collision-other-width", LineSize, Button))
					{
						DoAppearanceNumericField(APPEARANCE_TAB_HOOK_COLLISION, "appearance-hook-collision-other-width", &g_Config.m_ClHookCollSizeOther, &g_Config.m_ClHookCollSizeOther, Button, Localize("Hook collision line width"), 0, 20, &CUi::ms_LinearScrollbarScale);
					}

					if(Flow.Control("appearance-hook-collision-other-opacity", LineSize, Button))
					{
						DoAppearanceNumericField(APPEARANCE_TAB_HOOK_COLLISION, "appearance-hook-collision-other-opacity", &g_Config.m_ClHookCollAlphaOther, &g_Config.m_ClHookCollAlphaOther, Button, Localize("Hook collision line opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
					}
				}
				// 旧版单段线：把分段提示线并回一条，恢复原版 DDNet 的观感。
				RawToggle(Flow, APPEARANCE_TAB_HOOK_COLLISION, "appearance-revert-hook-line", &g_Config.m_QmRevertHookLine, "appearance-revert-hook-line", Localize("Old single-segment hook collision line"), &g_Config.m_QmRevertHookLine, LineSize);

				static CButtonContainer s_HookCollNoCollResetId, s_HookCollHookableCollResetId, s_HookCollTeeCollResetId, s_HookCollTipColorResetId, s_HookCollPressedNoCollResetId, s_HookCollPressedHookableResetId, s_HookCollPressedTeeResetId, s_HookCollPressedTipResetId;
				static int s_HookCollToolTip;

				// 分区标题走 §9.1 全局入口（字号/段前距/颜色统一由 DoSettingsSectionHeading 定档）；
				// 与上方主 Flow 分开构造是为了让标题行后的 LeftView 游标与既有 tooltip 矩形口径不变。
				{
					CSettingsContentLayoutFlow HeadingFlow(LeftView);
					DoSettingsSectionHeading(Ui(), HeadingFlow, "appearance-hook-collision-colors-title", Localize("Colors of the hook collision line, in case of a possible collision with:"), AppearanceMetrics);
				}

				Ui()->RegisterPassiveHotItem(&s_HookCollToolTip, &LeftView);
				GameClient()->m_Tooltips.DoToolTip(&s_HookCollToolTip, &LeftView, Localize("Your movements are not taken into account when calculating the line colors"));
				qm_settings_row::SettingsColorRow(this, Flow, &s_HookCollNoCollResetId, "appearance-color-ClHookCollColorNoColl", AppearanceMetrics, Localize("Nothing hookable"), &g_Config.m_ClHookCollColorNoColl, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClHookCollColorNoColl)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_HookCollHookableCollResetId, "appearance-color-ClHookCollColorHookableColl", AppearanceMetrics, Localize("Something hookable"), &g_Config.m_ClHookCollColorHookableColl, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClHookCollColorHookableColl)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_HookCollTeeCollResetId, "appearance-color-ClHookCollColorTeeColl", AppearanceMetrics, Localize("A Tee"), &g_Config.m_ClHookCollColorTeeColl, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClHookCollColorTeeColl)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_HookCollTipColorResetId, "appearance-color-ClHookCollTipColor", AppearanceMetrics, Localize("Hook line tip"), &g_Config.m_ClHookCollTipColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClHookCollTipColor, true)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, true, true);
				{
					// 自定义按下后颜色开关：关闭时按下态沿用自动反色
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = g_Config.m_QmHookCollPressedCustom != 0;
					Spec.m_pConfigValue = &g_Config.m_QmHookCollPressedCustom;
					Spec.m_pOverrideValue = &g_Config.m_QmHookCollPressedCustom;
					Spec.m_pRowId = "appearance-hook-coll-pressed-custom";
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<int *>(pUser);
						*pValue = *pValue ? 0 : 1;
					};
					Spec.m_pUser = &g_Config.m_QmHookCollPressedCustom;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_HOOK_COLLISION, -1, &g_Config.m_QmHookCollPressedCustom, "appearance-hook-coll-pressed-custom", Localize("Custom pressed hook line colors"), LineSize, Spec);
				}
				// 按下后四行取色器仅在"自定义按下后颜色"开启时渲染；关闭时不占用布局，
				// 高度过渡由设置卡片外壳按测量变化自动承载。
				if(const auto PressedHookColorsRows = SettingsDependentRows::Reveal("pressed-hook-colors", this, Flow, g_Config.m_QmHookCollPressedCustom != 0))
				{
					// 按下后颜色（未瞄准可钩物体）：开关开启时始终生效，默认为原色的高亮变体
					qm_settings_row::SettingsCustomRow(Flow, "appearance-color-QmHookCollPressedNoColl", AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, [&](CUIRect ColorRow) {
						DoLine_ColorPicker(&s_HookCollPressedNoCollResetId, AppearanceMetrics, &ColorRow, Localize("Pressed: Nothing hookable"), &g_Config.m_QmHookCollPressedNoColl, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::QmHookCollPressedNoColl, true)), false, nullptr, true);
						static int s_HookCollPressedToolTip;
						Ui()->RegisterPassiveHotItem(&s_HookCollPressedToolTip, &ColorRow);
						GameClient()->m_Tooltips.DoToolTip(&s_HookCollPressedToolTip, &ColorRow, Localize("Pressed hook line color; always used when custom pressed colors are enabled"));
					});
					// 按下后颜色（可钩物体）
					qm_settings_row::SettingsCustomRow(Flow, "appearance-color-QmHookCollPressedHookable", AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, [&](CUIRect ColorRow) {
						DoLine_ColorPicker(&s_HookCollPressedHookableResetId, AppearanceMetrics, &ColorRow, Localize("Pressed: Something hookable"), &g_Config.m_QmHookCollPressedHookable, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::QmHookCollPressedHookable, true)), false, nullptr, true);
						static int s_HookCollPressedToolTip;
						Ui()->RegisterPassiveHotItem(&s_HookCollPressedToolTip, &ColorRow);
						GameClient()->m_Tooltips.DoToolTip(&s_HookCollPressedToolTip, &ColorRow, Localize("Pressed hook line color; always used when custom pressed colors are enabled"));
					});
					// 按下后颜色（其他玩家）
					qm_settings_row::SettingsCustomRow(Flow, "appearance-color-QmHookCollPressedTee", AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, [&](CUIRect ColorRow) {
						DoLine_ColorPicker(&s_HookCollPressedTeeResetId, AppearanceMetrics, &ColorRow, Localize("Pressed: A Tee"), &g_Config.m_QmHookCollPressedTee, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::QmHookCollPressedTee, true)), false, nullptr, true);
						static int s_HookCollPressedToolTip;
						Ui()->RegisterPassiveHotItem(&s_HookCollPressedToolTip, &ColorRow);
						GameClient()->m_Tooltips.DoToolTip(&s_HookCollPressedToolTip, &ColorRow, Localize("Pressed hook line color; always used when custom pressed colors are enabled"));
					});
					// 按下后颜色（辅助线提示）
					qm_settings_row::SettingsCustomRow(Flow, "appearance-color-QmHookCollPressedTip", AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, [&](CUIRect ColorRow) {
						DoLine_ColorPicker(&s_HookCollPressedTipResetId, AppearanceMetrics, &ColorRow, Localize("Pressed: Hook line tip"), &g_Config.m_QmHookCollPressedTip, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::QmHookCollPressedTip, true)), false, nullptr, true);
						static int s_HookCollPressedToolTip;
						Ui()->RegisterPassiveHotItem(&s_HookCollPressedToolTip, &ColorRow);
						GameClient()->m_Tooltips.DoToolTip(&s_HookCollPressedToolTip, &ColorRow, Localize("Pressed hook line color; always used when custom pressed colors are enabled"));
					});
				}
			});
			AddCard(9, HookCollisionRightMinCardHeight, [=, this](CUIRect ContentRect) mutable {
				CUIRect RightView = ContentRect;
				CUIRect aRows[5];
				for(CUIRect &Row : aRows)
				{
					RightView.HSplitTop(50.0f, &Row, &RightView);
					RightView.HSplitTop(4 * RowSpacing, nullptr, &RightView);
				}

				static bool s_HookCollPressed = false;
				RightView.HSplitTop(LineSize, &Button, &RightView);
				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = s_HookCollPressed;
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<bool *>(pUser);
						*pValue = !*pValue;
					};
					Spec.m_pUser = &s_HookCollPressed;
					Spec.m_ProcessInput = !RenderOnly;
					DoSettingsFlowToggleRect(Button, SETTINGS_APPEARANCE, APPEARANCE_TAB_HOOK_COLLISION, -1, &s_HookCollPressed, "appearance-preview-hook-collisions-pressed", Localize("Preview 'Hook collisions' being pressed"), Spec);
				}
				if(Ui()->DrawingSuppressed())
					return;

				// ***** Hook collisions preview ***** //
				// PressedColor/PressedTipColor：对应分类的"按下后"配置色（开关开启时始终生效），
				// 与 players.cpp 按下态渲染逻辑保持一致
				auto DoHookCollision = [this](const vec2 &Pos, const float &Length, const int &Size, const ColorRGBA &Color, const ColorRGBA &TipColor, const bool &Invert, unsigned PressedColor = 0, unsigned PressedTipColor = 0, int AlphaPercent = 100) {
					ColorRGBA ColorModified = Color;
					ColorRGBA TipColorModified = TipColor;
					if(Invert)
					{
						// 与 players.cpp 按下态渲染一致：开关开启时取对应分类"按下后"颜色（始终生效），开关关闭沿用自动反色
						if(g_Config.m_QmHookCollPressedCustom)
							ColorModified = color_cast<ColorRGBA>(ColorHSLA(PressedColor, true));
						else
							ColorModified = QmInvertHookCollColor(ColorModified);
						// 提示段：与 players.cpp 一致，原提示色可见时才套用按下态颜色
						if(g_Config.m_QmHookCollPressedCustom && TipColor.a > 0.0f)
						{
							TipColorModified = color_cast<ColorRGBA>(ColorHSLA(PressedTipColor, true));
						}
					}
					ColorModified = ColorModified.WithMultipliedAlpha((float)AlphaPercent / 100);
					TipColorModified = TipColorModified.WithMultipliedAlpha((float)AlphaPercent / 100);
					const bool DrawTip = TipColor.a > 0.0f && !g_Config.m_QmRevertHookLine;
					Graphics()->TextureClear();
					if(Size > 0)
					{
						Graphics()->QuadsBegin();
						Graphics()->SetColor(ColorModified);
						float LineWidth = 0.5f + (float)(Size - 1) * 0.25f;
						IGraphics::CQuadItem QuadItem(Pos.x, Pos.y - LineWidth, Length, LineWidth * 2.f);
						Graphics()->QuadsDrawTL(&QuadItem, 1);
						if(DrawTip)
						{
							Graphics()->SetColor(TipColorModified);
							IGraphics::CQuadItem TipQuadItem(Pos.x + Length, Pos.y - LineWidth, 15.f, LineWidth * 2.f);
							Graphics()->QuadsDrawTL(&TipQuadItem, 1);
						}
						Graphics()->QuadsEnd();
					}
					else
					{
						Graphics()->LinesBegin();
						Graphics()->SetColor(ColorModified);
						IGraphics::CLineItem LineItem(Pos.x, Pos.y, Pos.x + Length, Pos.y);
						Graphics()->LinesDraw(&LineItem, 1);
						if(DrawTip)
						{
							Graphics()->SetColor(TipColorModified);
							IGraphics::CLineItem TipLineItem(Pos.x + Length, Pos.y, Pos.x + Length + 15.f, Pos.y);
							Graphics()->LinesDraw(&TipLineItem, 1);
						}
						Graphics()->LinesEnd();
					}
				};

				CTeeRenderInfo OwnSkinInfo;
				OwnSkinInfo.Apply(GameClient()->m_Skins.FindUnprefixed(g_Config.m_ClPlayerSkin));
				OwnSkinInfo.ApplyColors(g_Config.m_ClPlayerUseCustomColor, g_Config.m_ClPlayerColorBody, g_Config.m_ClPlayerColorFeet);
				OwnSkinInfo.m_Size = 50.0f;

				CTeeRenderInfo DummySkinInfo;
				DummySkinInfo.Apply(GameClient()->m_Skins.FindUnprefixed(g_Config.m_ClDummySkin));
				DummySkinInfo.ApplyColors(g_Config.m_ClDummyUseCustomColor, g_Config.m_ClDummyColorBody, g_Config.m_ClDummyColorFeet);
				DummySkinInfo.m_Size = 50.0f;

				vec2 TeeRenderPos, DummyRenderPos;

				const float LineLength = 150.f;
				const float LeftMargin = 30.f;

				const int TileScale = 32.0f;

				// 预览 tile 取图：优先预览专用小图（避免菜单会话加载完整 entities），
				// 完整 entities 已在显存时沿用原路径；空白/缺失/解码中则跳过绘制。
				const auto DrawHookPreviewTile = [&](int TileIndex, const CUIRect &Rect) {
					IGraphics::CTextureHandle TileTexture;
					const auto Source = GameClient()->m_MapImages.GetHookPreviewTileSource(TileIndex, TileTexture);
					if(Source == CMapImages::EHookPreviewTileSource::SMALL_TEXTURE)
					{
						const float Fade = qm_motion::ResolveTextureAppearFade(TileTexture, Ui()->MeasurementOnly());
						if(Fade <= 0.001f)
							return;
						Graphics()->TextureClear();
						Graphics()->TextureSet(TileTexture);
						Graphics()->SetColor(1.0f, 1.0f, 1.0f, Fade);
						Graphics()->QuadsBegin();
						Graphics()->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
						IGraphics::CQuadItem QuadItem(Rect.x, Rect.y, TileScale, TileScale);
						Graphics()->QuadsDrawTL(&QuadItem, 1);
						Graphics()->QuadsEnd();
					}
					else if(Source == CMapImages::EHookPreviewTileSource::FULL_ENTITIES_LOADED)
					{
						const auto Entities = GameClient()->m_MapImages.GetEntities(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH);
						const float Fade = qm_motion::ResolveTextureAppearFade(Entities, Ui()->MeasurementOnly());
						if(Fade <= 0.001f)
							return;
						Graphics()->TextureClear();
						Graphics()->TextureSet(Entities);
						Graphics()->SetColor(1.0f, 1.0f, 1.0f, Fade);
						RenderMap()->RenderTile(Rect.x, Rect.y, TileIndex, TileScale, ui_token::color::NEUTRAL_WHITE.WithMultipliedAlpha(Fade));
					}
				};

				for(CUIRect &Preview : aRows)
				{
					Preview.Draw(ui_token::color::SURFACE_OVERLAY, IGraphics::CORNER_ALL, ui_token::radius::CARD);
					Preview.Margin(RowSpacing, &Preview);
				}

				// ***** Unhookable Tile Preview *****
				CUIRect PreviewNoColl = aRows[0];
				TeeRenderPos = vec2(PreviewNoColl.x + LeftMargin, PreviewNoColl.y + PreviewNoColl.h / 2.0f);
				if(g_Config.m_ClShowHookCollOwn != 0)
					DoHookCollision(TeeRenderPos, PreviewNoColl.w - LineLength, g_Config.m_ClHookCollSize, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorNoColl)), ui_token::color::COLOR_TRANSPARENT, s_HookCollPressed, g_Config.m_QmHookCollPressedNoColl, 0, g_Config.m_ClHookCollAlpha);
				RenderTools()->RenderTee(CAnimState::GetIdle(), &OwnSkinInfo, 0, vec2(1.0f, 0.0f), TeeRenderPos);

				CUIRect NoHookTileRect;
				PreviewNoColl.VSplitRight(LineLength, &PreviewNoColl, &NoHookTileRect);
				NoHookTileRect.VSplitLeft(50.0f, &NoHookTileRect, nullptr);
				NoHookTileRect.Margin(10.0f, &NoHookTileRect);

				DrawHookPreviewTile(TILE_NOHOOK, NoHookTileRect);

				// ***** Hookable Tile Preview *****
				CUIRect PreviewColl = aRows[1];
				TeeRenderPos = vec2(PreviewColl.x + LeftMargin, PreviewColl.y + PreviewColl.h / 2.0f);
				if(g_Config.m_ClShowHookCollOwn != 0)
					DoHookCollision(TeeRenderPos, PreviewColl.w - LineLength, g_Config.m_ClHookCollSize, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorHookableColl)), ui_token::color::COLOR_TRANSPARENT, s_HookCollPressed, g_Config.m_QmHookCollPressedHookable, 0, g_Config.m_ClHookCollAlpha);
				RenderTools()->RenderTee(CAnimState::GetIdle(), &OwnSkinInfo, 0, vec2(1.0f, 0.0f), TeeRenderPos);

				CUIRect HookTileRect;
				PreviewColl.VSplitRight(LineLength, &PreviewColl, &HookTileRect);
				HookTileRect.VSplitLeft(50.0f, &HookTileRect, nullptr);
				HookTileRect.Margin(10.0f, &HookTileRect);

				DrawHookPreviewTile(TILE_SOLID, HookTileRect);

				// ***** Hook Dummy Preview *****
				PreviewColl = aRows[2];
				TeeRenderPos = vec2(PreviewColl.x + LeftMargin, PreviewColl.y + PreviewColl.h / 2.0f);
				DummyRenderPos = vec2(PreviewColl.x + PreviewColl.w - LineLength - 5.f + LeftMargin, PreviewColl.y + PreviewColl.h / 2.0f);
				if(g_Config.m_ClShowHookCollOwn != 0)
					DoHookCollision(TeeRenderPos, PreviewColl.w - LineLength - 15.f, g_Config.m_ClHookCollSize, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorTeeColl)), ui_token::color::COLOR_TRANSPARENT, s_HookCollPressed, g_Config.m_QmHookCollPressedTee, 0, g_Config.m_ClHookCollAlpha);
				RenderTools()->RenderTee(CAnimState::GetIdle(), &DummySkinInfo, 0, vec2(1.0f, 0.0f), DummyRenderPos);
				RenderTools()->RenderTee(CAnimState::GetIdle(), &OwnSkinInfo, 0, vec2(1.0f, 0.0f), TeeRenderPos);

				// ***** Hook Dummy Reverse Preview *****
				PreviewColl = aRows[3];
				TeeRenderPos = vec2(PreviewColl.x + LeftMargin, PreviewColl.y + PreviewColl.h / 2.0f);
				DummyRenderPos = vec2(PreviewColl.x + PreviewColl.w - LineLength - 5.f + LeftMargin, PreviewColl.y + PreviewColl.h / 2.0f);
				if(g_Config.m_ClShowHookCollOther != 0)
					DoHookCollision(TeeRenderPos, PreviewColl.w - LineLength - 15.f, g_Config.m_ClHookCollSizeOther, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorTeeColl)), ui_token::color::COLOR_TRANSPARENT, s_HookCollPressed, g_Config.m_QmHookCollPressedTee, 0, g_Config.m_ClHookCollAlphaOther);
				RenderTools()->RenderTee(CAnimState::GetIdle(), &OwnSkinInfo, 0, vec2(1.0f, 0.0f), DummyRenderPos);
				RenderTools()->RenderTee(CAnimState::GetIdle(), &DummySkinInfo, 0, vec2(1.0f, 0.0f), TeeRenderPos);

				// ***** Hook tip preview *****
				PreviewColl = aRows[4];
				TeeRenderPos = vec2(PreviewColl.x + LeftMargin, PreviewColl.y + PreviewColl.h / 2.0f);
				if(g_Config.m_ClShowHookCollOwn != 0)
					DoHookCollision(TeeRenderPos, PreviewColl.w - LineLength - 15.f, g_Config.m_ClHookCollSize, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorNoColl)), color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollTipColor, true)), s_HookCollPressed, g_Config.m_QmHookCollPressedNoColl, g_Config.m_QmHookCollPressedTip, g_Config.m_ClHookCollAlpha);
				RenderTools()->RenderTee(CAnimState::GetIdle(), &OwnSkinInfo, 0, vec2(1.0f, 0.0f), TeeRenderPos);
			});
		}
		else if(AppearanceTab == APPEARANCE_TAB_LASER)
		{
			const float LaserPreviewHeight = std::clamp(56.0f * AppearanceUiScale, 40.0f, 56.0f);
			const float LaserPreviewMinCardHeight = (LaserPreviewHeight + 2.0f * RowSpacing) * 5.0f;
			AddCard(11, 0.0f, [=, this](CUIRect ContentRect) mutable {
				CUIRect EnhancedCardContent = ContentRect;
				CSettingsContentLayoutFlow Flow(EnhancedCardContent);

				DeclaredToggle(SETTINGS_APPEARANCE, APPEARANCE_TAB_LASER, &g_Config.m_QmLaserEnhanced, "appearance-laser-effect-enhancement", Localize("Laser effect enhancement"), &g_Config.m_QmLaserEnhanced, &EnhancedCardContent, LineSize, RowSpacing, AppearanceBodySize);
				float SectionReveal = 0.0f;
				if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, EnhancedCardContent, "deck:appearance-laser-enhanced", AppearanceMetrics, &SectionReveal, RenderOnly))
					return;
				const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);
				if(const auto StyleReveal = SettingsDependentRows::Reveal("appearance-laser-style-options", this, Flow, g_Config.m_QmLaserEnhanced != 0))
				{
					qm_settings_row::SettingsCustomRow(Flow, "appearance-laser-style", LineSize, qm_settings_row::AUTO_SPACING, [&](CUIRect Row) {
						CUIRect Label, Control;
						SplitSettingsControlRow(Row, AppearanceMetrics, &Label, &Control);
						CUIElement &LabelElement = SettingsTextElement(SETTINGS_APPEARANCE, APPEARANCE_TAB_LASER, "appearance-laser-style");
						SLabelProperties LabelProps;
						LabelProps.m_MaxWidth = Label.w;
						LabelProps.m_EllipsisAtEnd = true;
						DoSettingsLabelStreamed(LabelElement, &Label, Localize("Laser style"), AppearanceBodySize, TEXTALIGN_ML, LabelProps);

						static CUi::SDropDownState s_StyleDropdown;
						static CScrollRegion s_StyleScrollRegion;
						s_StyleDropdown.m_SelectionPopupContext.m_pScrollRegion = &s_StyleScrollRegion;
						const char *apStyles[] = {
							Localize("Optical glow"),
							Localize("Pulse Surge"),
							Localize("Plasma Arc"),
							Localize("Prism"),
						};
						const int Style = std::clamp(g_Config.m_QmLaserStyle, 0, (int)std::size(apStyles) - 1);
						const int Selected = DoSettingsDropDown(&Control, Style, apStyles, (int)std::size(apStyles), s_StyleDropdown, {}, &g_Config.m_QmLaserStyle, nullptr, &Row);
						if(Flow.Input() && !RenderOnly && !Ui()->RenderOnly() && g_Config.m_QmLaserEnhanced && Selected != Style)
							g_Config.m_QmLaserStyle = Selected;
					});
				}
				// 脉冲参数同样受「Laser effect enhancement」控制，紧跟父开关的另一个从属块，不能落到卡底其它行之后。
				if(const auto AppearanceLaserPulseRevealScope = SettingsDependentRows::Reveal("appearance-laser-pulse", this, Flow, g_Config.m_QmLaserEnhanced))
				{
					if(Flow.Control("appearance-laser-pulse-speed", LineSize, Button))
					{
						DoAppearanceNumericField(APPEARANCE_TAB_LASER, "appearance-laser-pulse-speed", &g_Config.m_QmLaserPulseSpeed, &g_Config.m_QmLaserPulseSpeed, Button, Localize("Pulse speed"), 10, 300);
					}
					if(Flow.Control("appearance-laser-pulse-amplitude", LineSize, Button))
					{
						DoAppearanceNumericField(APPEARANCE_TAB_LASER, "appearance-laser-pulse-amplitude", &g_Config.m_QmLaserPulseAmplitude, &g_Config.m_QmLaserPulseAmplitude, Button, Localize("Pulse amplitude"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
					}
				}
				if(Flow.Control("appearance-laser-glow-intensity", LineSize, Button))
				{
					DoAppearanceNumericField(APPEARANCE_TAB_LASER, "appearance-laser-glow-intensity", &g_Config.m_QmLaserGlowIntensity, &g_Config.m_QmLaserGlowIntensity, Button, Localize("Glow intensity"), 0, 80, &CUi::ms_LinearScrollbarScale, 0, "%");
				}
				if(Flow.Control("appearance-laser-size", LineSize, Button))
				{
					DoAppearanceNumericField(APPEARANCE_TAB_LASER, "appearance-laser-size", &g_Config.m_QmLaserSize, &g_Config.m_QmLaserSize, Button, Localize("Laser size"), 50, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
				}
				if(Flow.Control("appearance-laser-opacity", LineSize, Button))
				{
					DoAppearanceNumericField(APPEARANCE_TAB_LASER, "appearance-laser-opacity", &g_Config.m_QmLaserAlpha, &g_Config.m_QmLaserAlpha, Button, Localize("Opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
				}
				DeclaredToggle(SETTINGS_APPEARANCE, APPEARANCE_TAB_LASER, &g_Config.m_QmLaserRoundCaps, "appearance-laser-rounded-caps", Localize("Rounded caps"), &g_Config.m_QmLaserRoundCaps, &EnhancedCardContent, LineSize, RowSpacing, AppearanceBodySize);
			});
			AddCard(12, 0.0f, [=, this](CUIRect ContentRect) mutable {
				CUIRect ColorCardContent = ContentRect;
				CSettingsContentLayoutFlow Flow(ColorCardContent);
				// ***** Weapons ***** //
				DoAppearanceHeading(ColorCardContent, "appearance-weapons-title", Localize("Weapons"), AppearanceMetrics.m_HeadlineSize, AppearanceMetrics.m_LineHeight, 0.0f);

				// General weapon laser settings
				static CButtonContainer s_LaserRifleOutResetId, s_LaserRifleInResetId, s_LaserShotgunOutResetId, s_LaserShotgunInResetId;

				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserRifleOutResetId, "appearance-color-ClLaserRifleOutlineColor", AppearanceMetrics, Localize("Rifle Laser Outline Color"), &g_Config.m_ClLaserRifleOutlineColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserRifleOutlineColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserRifleInResetId, "appearance-color-ClLaserRifleInnerColor", AppearanceMetrics, Localize("Rifle Laser Inner Color"), &g_Config.m_ClLaserRifleInnerColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserRifleInnerColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserShotgunOutResetId, "appearance-color-ClLaserShotgunOutlineColor", AppearanceMetrics, Localize("Shotgun Laser Outline Color"), &g_Config.m_ClLaserShotgunOutlineColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserShotgunOutlineColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserShotgunInResetId, "appearance-color-ClLaserShotgunInnerColor", AppearanceMetrics, Localize("Shotgun Laser Inner Color"), &g_Config.m_ClLaserShotgunInnerColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserShotgunInnerColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);

				// ***** Entities ***** //
				Flow.Space(ui_token::settings::SectionGap(AppearanceMetrics.m_LineSpacing));
				// 上面已有分区行距，标题行不再自己声明，避免叠成两档。
				DoAppearanceHeading(ColorCardContent, "appearance-entities-title", Localize("Entities"), AppearanceMetrics.m_HeadlineSize, AppearanceMetrics.m_LineHeight, 0.0f);

				// General entity laser settings
				static CButtonContainer s_LaserDoorOutResetId, s_LaserDoorInResetId, s_LaserFreezeOutResetId, s_LaserFreezeInResetId, s_LaserDraggerOutResetId, s_LaserDraggerInResetId;

				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserDoorOutResetId, "appearance-color-ClLaserDoorOutlineColor", AppearanceMetrics, Localize("Door Laser Outline Color"), &g_Config.m_ClLaserDoorOutlineColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserDoorOutlineColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserDoorInResetId, "appearance-color-ClLaserDoorInnerColor", AppearanceMetrics, Localize("Door Laser Inner Color"), &g_Config.m_ClLaserDoorInnerColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserDoorInnerColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserFreezeOutResetId, "appearance-color-ClLaserFreezeOutlineColor", AppearanceMetrics, Localize("Freeze Laser Outline Color"), &g_Config.m_ClLaserFreezeOutlineColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserFreezeOutlineColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserFreezeInResetId, "appearance-color-ClLaserFreezeInnerColor", AppearanceMetrics, Localize("Freeze Laser Inner Color"), &g_Config.m_ClLaserFreezeInnerColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserFreezeInnerColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserDraggerOutResetId, "appearance-color-ClLaserDraggerOutlineColor", AppearanceMetrics, Localize("Dragger Outline Color"), &g_Config.m_ClLaserDraggerOutlineColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserDraggerOutlineColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
				qm_settings_row::SettingsColorRow(this, Flow, &s_LaserDraggerInResetId, "appearance-color-ClLaserDraggerInnerColor", AppearanceMetrics, Localize("Dragger Inner Color"), &g_Config.m_ClLaserDraggerInnerColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClLaserDraggerInnerColor)), AppearanceMetrics.m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);

				static CButtonContainer s_AllToRifleResetId, s_AllToDefaultResetId;

				// 卡尾动作区：配色列表之后、整卡级「全部设为…」按钮之前，比分区再重一档。
				// 间距由按钮行自己声明（A 型），不要再额外补一格 Space。
				if(Flow.Control("appearance-laser-set-all-to-rifle", AppearanceMetrics.m_ButtonHeight, Button, ui_token::settings::ActionGap(AppearanceMetrics.m_LineSpacing)))
				{
					if(DoSettingsButton_Menu(SETTINGS_APPEARANCE, APPEARANCE_TAB_LASER, APPEARANCE_TAB_LASER, &s_AllToRifleResetId, "appearance-laser-set-all-to-rifle", Localize("Set all to Rifle"), 0, &Button))
					{
						g_Config.m_ClLaserShotgunOutlineColor = g_Config.m_ClLaserRifleOutlineColor;
						g_Config.m_ClLaserShotgunInnerColor = g_Config.m_ClLaserRifleInnerColor;
						g_Config.m_ClLaserDoorOutlineColor = g_Config.m_ClLaserRifleOutlineColor;
						g_Config.m_ClLaserDoorInnerColor = g_Config.m_ClLaserRifleInnerColor;
						g_Config.m_ClLaserFreezeOutlineColor = g_Config.m_ClLaserRifleOutlineColor;
						g_Config.m_ClLaserFreezeInnerColor = g_Config.m_ClLaserRifleInnerColor;
						g_Config.m_ClLaserDraggerOutlineColor = g_Config.m_ClLaserRifleOutlineColor;
						g_Config.m_ClLaserDraggerInnerColor = g_Config.m_ClLaserRifleInnerColor;
					}
				}

				// 重置直接取各配置项的出厂值（CConfig::ms_*），不再手抄一份十进制颜色。
				// 两个操作按钮是相邻两行，取行间档（行自己声明，不再先 Space 再让行声明一份）。
				if(Flow.Control("appearance-laser-reset-defaults", AppearanceMetrics.m_ButtonHeight, Button))
				{
					if(DoSettingsButton_Menu(SETTINGS_APPEARANCE, APPEARANCE_TAB_LASER, APPEARANCE_TAB_LASER, &s_AllToDefaultResetId, "appearance-laser-reset-defaults", Localize("Reset to defaults"), 0, &Button))
					{
						g_Config.m_ClLaserRifleOutlineColor = CConfig::ms_ClLaserRifleOutlineColor;
						g_Config.m_ClLaserRifleInnerColor = CConfig::ms_ClLaserRifleInnerColor;
						g_Config.m_ClLaserShotgunOutlineColor = CConfig::ms_ClLaserShotgunOutlineColor;
						g_Config.m_ClLaserShotgunInnerColor = CConfig::ms_ClLaserShotgunInnerColor;
						g_Config.m_ClLaserDoorOutlineColor = CConfig::ms_ClLaserDoorOutlineColor;
						g_Config.m_ClLaserDoorInnerColor = CConfig::ms_ClLaserDoorInnerColor;
						g_Config.m_ClLaserFreezeOutlineColor = CConfig::ms_ClLaserFreezeOutlineColor;
						g_Config.m_ClLaserFreezeInnerColor = CConfig::ms_ClLaserFreezeInnerColor;
						g_Config.m_ClLaserDraggerOutlineColor = CConfig::ms_ClLaserDraggerOutlineColor;
						g_Config.m_ClLaserDraggerInnerColor = CConfig::ms_ClLaserDraggerInnerColor;
					}
				}
			});
			AddCard(13, LaserPreviewMinCardHeight, [=, this](CUIRect ContentRect) mutable {
				CUIRect PreviewCardContent = ContentRect;
				const ColorHSLA LaserRifleOutlineColor = ColorHSLA(g_Config.m_ClLaserRifleOutlineColor);
				const ColorHSLA LaserRifleInnerColor = ColorHSLA(g_Config.m_ClLaserRifleInnerColor);
				const ColorHSLA LaserShotgunOutlineColor = ColorHSLA(g_Config.m_ClLaserShotgunOutlineColor);
				const ColorHSLA LaserShotgunInnerColor = ColorHSLA(g_Config.m_ClLaserShotgunInnerColor);
				const ColorHSLA LaserDoorOutlineColor = ColorHSLA(g_Config.m_ClLaserDoorOutlineColor);
				const ColorHSLA LaserDoorInnerColor = ColorHSLA(g_Config.m_ClLaserDoorInnerColor);
				const ColorHSLA LaserFreezeOutlineColor = ColorHSLA(g_Config.m_ClLaserFreezeOutlineColor);
				const ColorHSLA LaserFreezeInnerColor = ColorHSLA(g_Config.m_ClLaserFreezeInnerColor);
				const ColorHSLA LaserDraggerOutlineColor = ColorHSLA(g_Config.m_ClLaserDraggerOutlineColor);
				const ColorHSLA LaserDraggerInnerColor = ColorHSLA(g_Config.m_ClLaserDraggerInnerColor);
				// ***** Laser Preview ***** //

				CUIRect LaserPreviewRect;
				PreviewCardContent.HSplitTop(LaserPreviewHeight, &LaserPreviewRect, &PreviewCardContent);
				PreviewCardContent.HSplitTop(2 * RowSpacing, nullptr, &PreviewCardContent);
				LaserPreviewRect.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.3f), IGraphics::CORNER_ALL, ui_token::radius::BASE);
				DoLaserPreview(&LaserPreviewRect, LaserRifleOutlineColor, LaserRifleInnerColor, LASERTYPE_RIFLE);

				PreviewCardContent.HSplitTop(LaserPreviewHeight, &LaserPreviewRect, &PreviewCardContent);
				PreviewCardContent.HSplitTop(2 * RowSpacing, nullptr, &PreviewCardContent);
				LaserPreviewRect.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.3f), IGraphics::CORNER_ALL, ui_token::radius::BASE);
				DoLaserPreview(&LaserPreviewRect, LaserShotgunOutlineColor, LaserShotgunInnerColor, LASERTYPE_SHOTGUN);

				PreviewCardContent.HSplitTop(LaserPreviewHeight, &LaserPreviewRect, &PreviewCardContent);
				PreviewCardContent.HSplitTop(2 * RowSpacing, nullptr, &PreviewCardContent);
				LaserPreviewRect.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.3f), IGraphics::CORNER_ALL, ui_token::radius::BASE);
				DoLaserPreview(&LaserPreviewRect, LaserDoorOutlineColor, LaserDoorInnerColor, LASERTYPE_DOOR);

				PreviewCardContent.HSplitTop(LaserPreviewHeight, &LaserPreviewRect, &PreviewCardContent);
				PreviewCardContent.HSplitTop(2 * RowSpacing, nullptr, &PreviewCardContent);
				LaserPreviewRect.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.3f), IGraphics::CORNER_ALL, ui_token::radius::BASE);
				DoLaserPreview(&LaserPreviewRect, LaserFreezeOutlineColor, LaserFreezeInnerColor, LASERTYPE_FREEZE);

				PreviewCardContent.HSplitTop(LaserPreviewHeight, &LaserPreviewRect, &PreviewCardContent);
				PreviewCardContent.HSplitTop(2 * RowSpacing, nullptr, &PreviewCardContent);
				LaserPreviewRect.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.3f), IGraphics::CORNER_ALL, ui_token::radius::BASE);
				DoLaserPreview(&LaserPreviewRect, LaserDraggerOutlineColor, LaserDraggerInnerColor, LASERTYPE_DRAGGER);
			});
		}
	};
	uint64_t AppearanceLayoutRevision = static_cast<uint64_t>(AppearanceTab & 0xff);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ NamePlatePreviewMeasureRevision;
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmNameplateEffectAutoLod != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(RenderOnly ? 1 : 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClShowhudDDRace != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmRenderCursorSpec != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClShowFreezeBars != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClShowChat != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatLogAutoSave != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClChatOld != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClShowChatSystem != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClShowChatFriends != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatRelatedOnly != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClShowChatTeamMembersOnly != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmShowChatClient != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatLineSpacing);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatSplitView != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(std::clamp(g_Config.m_QmChatSplitServerFontSize, 0, 255));
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(std::clamp(g_Config.m_QmChatSplitPlayerFontSize, 0, 255));
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatSplitGap);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatShowIds);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClMessageFriend);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatHideSystemPrefix);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatShowScrollbar);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatScrollbarRight);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClChatTeamColors);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmChatSponsorBadges);
	if(AppearanceTab == APPEARANCE_TAB_CHAT)
		AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(Graphics()->ScreenHeight());
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(std::clamp(g_Config.m_ClChatFontSize, 0, 255));
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(std::clamp(g_Config.m_ClChatWidth, 0, 1023));
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(str_quickhash(Client()->PlayerName()));
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ qm_card_catalog::NameplateMeasureContentRevision();
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClShowHookCollOwn != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_ClShowHookCollOther != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmRevertHookLine != 0);
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmHookCollPressedCustom != 0);
	// 增强开关改变激光样式与脉冲行的可见高度。
	AppearanceLayoutRevision = AppearanceLayoutRevision * 1099511628211ULL ^ static_cast<uint64_t>(g_Config.m_QmLaserEnhanced != 0);
	if(pCards != nullptr)
	{
		BuildDefinitions(*pCards);
	}
	return AppearanceLayoutRevision;
}
