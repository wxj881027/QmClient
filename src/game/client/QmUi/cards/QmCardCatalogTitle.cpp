// 头衔卡片独立于页面，贡献者页和全局搜索共用同一份控件与预览。
#include "QmCardCatalogInternal.h"

#include <base/math.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsPreview.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/animstate.h>
#include <game/client/components/chat.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/chat_gradient.h>
#include <game/client/components/qmclient/qm_title_badge.h>
#include <game/client/components/qmclient/sponsor_chat_render.h>
#include <game/client/components/skins.h>
#include <game/client/gameclient.h>
#include <game/client/render.h>
#include <game/client/skin.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

static SQmTitleBadgePlacement s_TitleFinishedPreview;
static STextContainerIndex s_SponsorChatPreviewContainer;
static SQmTitleBadgePlacement s_ChatTitlePreview;

static constexpr float QmSponsorChatPreviewFontSize(float PreviewHeight, float ChatFontSize)
{
	constexpr float MINIMUM_FONT_SIZE = 8.0f;
	// 最小聊天字号的两倍仍可能低于预览的字号下限。
	return std::clamp(PreviewHeight * 0.40f, MINIMUM_FONT_SIZE, std::max(MINIMUM_FONT_SIZE, ChatFontSize * 2.0f));
}

static_assert(QmSponsorChatPreviewFontSize(30.0f, 1.0f) == 8.0f);
static_assert(QmSponsorChatPreviewFontSize(30.0f, 5.0f) == 10.0f);

void CMenus::ClearQmTitlePreviewContainers() const
{
	s_TitleFinishedPreview.DeleteText(TextRender());
	TextRender()->DeleteTextContainer(s_SponsorChatPreviewContainer);
	s_ChatTitlePreview.DeleteText(TextRender());
}

static SQmTitleAppearance QmTitleDraftAppearance()
{
	const auto Style = static_cast<EQmTitleBadgeStyle>(g_Config.m_QmTitleBadgeStyle);
	const auto Mode = static_cast<EQmTitleTextColorMode>(g_Config.m_QmTitleTextColorMode);
	return {Style, QmTitleThemeRgb(Style, g_Config.m_QmTitleBadgeColor), g_Config.m_QmTitleOpacity,
		Mode == EQmTitleTextColorMode::CLASSIC ? g_Config.m_QmTitleTextStyle : 0,
		g_Config.m_QmTitleBackdropEnabled != 0, static_cast<EQmTitleBackdropShape>(g_Config.m_QmTitleBackdropShape),
		g_Config.m_QmTitleShowLogo != 0, Mode, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmTitleTextColor)).Pack(false),
		g_Config.m_QmTitleTextBrackets != 0, g_Config.m_QmTitleTextShimmer != 0};
}

static double QmTitlePreviewSweepTime(double Time)
{
	// 两个预览的天体仍跟随同步时钟，扫光在预览出现后约 0.6 秒开始。
	static double s_Last = -1.0;
	static double s_Start = 0.0;
	static double s_Elapsed = 0.0;
	if(s_Last < 0.0 || (Time >= s_Last && Time - s_Last > 0.5) || (Time < s_Last && s_Last - Time < 3599.5))
	{
		s_Start = Time;
		s_Elapsed = 0.0;
	}
	else if(Time < s_Last)
		s_Elapsed += 3600.0;
	s_Last = Time;
	return Time - s_Start + s_Elapsed;
}

static float RenderQmTitlePreview(IGraphics *pGraphics, ITextRender *pTextRender, const CQmTitleBadge &Badge, SQmTitleBadgePlacement &Placement,
	const CUIRect &Area, const char *pTitle, float Height, double Time, bool Center)
{
	Placement.m_Appearance = QmTitleDraftAppearance();
	const bool Backdrop = Placement.m_Appearance.m_BackdropEnabled;
	const bool Wave = g_Config.m_QmTitleTextWave != 0;
	const std::string Text = QmTitleDisplayText(pTitle, Placement.m_Appearance);
	const float FontSize = Backdrop ? QmTitleBadgeLabelFontSize(Height) : Height;
	const float Width = QmMeasureTitleText(*pTextRender, Text.c_str(), FontSize).w;
	const vec2 Desired = Backdrop ? QmTitleBadgeSize(Width, FontSize, Placement.m_Appearance.m_ShowLogo) : vec2(Width, Height);
	if(Desired.x <= 0.0f || Area.w <= 0.0f || Area.h <= 0.0f)
		return 0.0f;
	const float PaddedHeight = Desired.y + (Wave ? 2.0f * FontSize * QM_TITLE_TEXT_WAVE_AMPLITUDE : 0.0f);
	const vec2 Size = Desired * std::min({1.0f, Area.w / Desired.x, Area.h / PaddedHeight});
	Placement.m_Rect = {Center ? Area.x + (Area.w - Size.x) * 0.5f : Area.x, Area.y + (Area.h - Size.y) * 0.5f, Size.x, Size.y};
	if(QmTitleOpacity(Placement.m_Appearance, 1.0f) > 0.0f)
	{
		Placement.UpdateText(*pTextRender, Text.c_str(), Wave, Time);
		Badge.Render(pGraphics, pTextRender, Placement, 1.0f, {}, Time, QmTitlePreviewSweepTime(Time));
	}
	return Size.x;
}

static void RenderQmSponsorChatPreview(IGraphics *pGraphics, ITextRender *pTextRender, const CUIRect &Rect, float FontSize, EQmSponsorChatStyle Style, double TimeSeconds)
{
	if(Rect.w <= 1.0f || Rect.h <= 1.0f)
		return;
	static EQmSponsorChatStyle s_PreviousStyle = EQmSponsorChatStyle::NONE;
	static double s_StartTime = 0.0;
	static double s_LastTime = -1.0;
	if(Style != s_PreviousStyle || !s_SponsorChatPreviewContainer.Valid() || s_LastTime < 0.0 || TimeSeconds < s_LastTime || TimeSeconds - s_LastTime > 0.5)
		s_StartTime = TimeSeconds;
	s_PreviousStyle = Style;
	s_LastTime = TimeSeconds;
	const char *pText = Localize("See you at the next checkpoint.");
	const ColorRGBA Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMessageColor));
	const ColorRGBA PreviousColor = pTextRender->GetTextColor();
	pTextRender->TextColor(Style == EQmSponsorChatStyle::FLUID ? ui_token::color::NEUTRAL_WHITE.WithAlpha(Color.a) : Color);
	CTextCursor Cursor;
	Cursor.SetPosition(vec2(Rect.x, Rect.y + (Rect.h - FontSize) / 2.0f));
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineWidth = Rect.w;
	Cursor.m_MaxLines = 1;
	Cursor.m_Flags |= TEXTFLAG_ELLIPSIS_AT_END;
	Cursor.m_TrackLineRanges = Style == EQmSponsorChatStyle::PLATINUM;
	if(Style == EQmSponsorChatStyle::PLATINUM)
		QmSponsorChatAddPlatinumSplits(Cursor, pText, Color.a);
	const auto Gradient = QmChatGradientStyle(g_Config, EQmChatGradientRole::NORMAL, Color);
	const CQmChatGradientPaint Paint(pTextRender, Cursor, pText, Style == EQmSponsorChatStyle::NONE ? &Gradient : nullptr);
	if(s_SponsorChatPreviewContainer.Valid())
		pTextRender->RecreateTextContainerSoft(s_SponsorChatPreviewContainer, &Cursor, pText);
	else
		pTextRender->CreateOrAppendTextContainer(s_SponsorChatPreviewContainer, &Cursor, pText);
	pTextRender->TextColor(PreviousColor);
	const SQmSponsorChatSweep SweepState = QmSponsorChatSweepState(TimeSeconds - s_StartTime, pTextRender->GetTextContainerRenderedLineCount(s_SponsorChatPreviewContainer), true);
	QmRenderSponsorChatText(pGraphics, pTextRender, s_SponsorChatPreviewContainer, Style, 1.0f, 0.0f, 0.0f, FontSize, SweepState, TimeSeconds - s_StartTime);
}

// 「发言预览」要的是聊天框里那一条消息本身：消息底色 + 发言人名字 + 那句话，
// 不是把整框示例聊天复制一遍。
void qm_card_catalog::QmCardRenderHook::RenderQmSponsorChatMessagePreview(CMenus *pMenus, const CUIRect &Rect, const char *pTitle, int StyleValue, double TimeSeconds)
{
	if(Rect.w <= 1.0f || Rect.h <= 1.0f)
		return;
	const auto Style = static_cast<EQmSponsorChatStyle>(StyleValue);
	ITextRender *pTextRender = pMenus->TextRender();
	CChat *pChat = &pMenus->GameClient()->m_Chat;
	const float FontSize = QmSponsorChatPreviewFontSize(Rect.h, pChat->FontSize());
	const float PaddingX = pChat->MessagePaddingX() * 2.0f;
	const float TeeSize = pChat->MessageTeeSize() * 2.0f;

	// 一条消息的底色，圆角和聊天框同源：预览只画单行，取单行气泡的胶囊半径。
	const ColorRGBA Background = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClChatBackgroundColor, true));
	DrawRoundedSurface(pMenus->Ui(), Rect, Background, ColorRGBA(), ui_token::chat::BubbleRadius(true, Rect.h, Rect.h));

	const float CenterY = Rect.y + Rect.h / 2.0f;
	float X = Rect.x + PaddingX * 0.5f;

	// 本体是谁就用谁的皮肤、名字和 client id，和聊天框里看到的一致。
	const int LocalId = pMenus->GameClient()->m_Snap.m_LocalClientId;
	const bool HaveLocal = LocalId >= 0 && LocalId < MAX_CLIENTS;
	const char *pName = HaveLocal && pMenus->GameClient()->m_aClients[LocalId].m_aName[0] != '\0' ? pMenus->GameClient()->m_aClients[LocalId].m_aName : pMenus->Client()->PlayerName();

	if(TeeSize > 1.0f && !g_Config.m_ClChatOld)
	{
		CTeeRenderInfo Info;
		if(HaveLocal)
		{
			// 直接用本体在游戏里的那一份渲染信息：皮肤、颜色都是他自己设置的。
			Info = pMenus->GameClient()->m_aClients[LocalId].m_RenderInfo;
		}
		else
		{
			const CSkin *pSkin = pMenus->GameClient()->m_Skins.FindUnprefixed(g_Config.m_ClPlayerSkin);
			if(pSkin == nullptr)
				pSkin = pMenus->GameClient()->m_Skins.FindUnprefixed("default");
			if(pSkin != nullptr)
				Info.Apply(pSkin);
		}
		Info.m_Size = TeeSize;
		pMenus->RenderTools()->RenderTee(CAnimState::GetIdle(), &Info, EMOTE_NORMAL, vec2(1, 0.1f), vec2(X + TeeSize * 0.5f, CenterY));
		X += TeeSize + CChat::MESSAGE_TEE_PADDING_RIGHT * 2.0f;
	}

	// 名字前先放 client id（本体 ID），格式和聊天框一样；再画名字和冒号。
	CTextCursor NameCursor;
	NameCursor.SetPosition(vec2(X, CenterY - FontSize / 2.0f));
	NameCursor.m_FontSize = FontSize;
	pTextRender->TextColor(ui_token::color::TEXT_SECONDARY);
	if(g_Config.m_QmChatShowIds && HaveLocal)
	{
		char aClientId[16] = "";
		pMenus->GameClient()->FormatClientId(LocalId, aClientId, EClientIdFormat::NO_INDENT);
		pTextRender->TextEx(&NameCursor, aClientId, -1);
	}
	auto &Auth = pMenus->GameClient()->m_QmClient;
	const bool ShowLocalTitle = HaveLocal ? Auth.ShouldShowPlayerTitle(LocalId) && !pMenus->GameClient()->ShouldHideStreamerIdentity(LocalId) : g_Config.m_QmShowMainTitle != 0;
	if(g_Config.m_QmChatSponsorBadges && ShowLocalTitle)
	{
		const auto Policy = QmDeveloperTitlePolicy(g_Config.m_QmDeveloperTitle, Auth.HasDeveloperCredential());
		const char *pVisibleTitle = Policy.m_PreferDeveloperBadge ? "" : pTitle;
		if(QmUseDeveloperBadgeFallback(pVisibleTitle, Policy.m_ShowDeveloperBadge, Auth.DeveloperBadge().Available()))
		{
			const CUIRect BadgeRect = QmLayoutDeveloperBadge(NameCursor);
			Auth.DeveloperBadge().Render(pMenus->Graphics(), BadgeRect, 1.0f, TimeSeconds);
		}
		else if(pVisibleTitle[0])
		{
			const CUIRect Area{NameCursor.m_X, Rect.y, Rect.x + Rect.w - NameCursor.m_X, Rect.h};
			const float Width = RenderQmTitlePreview(pMenus->Graphics(), pTextRender, Auth.TitleBadge(), s_ChatTitlePreview,
				Area, pVisibleTitle, FontSize, TimeSeconds, false);
			NameCursor.m_X += Width + FontSize * 0.15f;
		}
	}
	pTextRender->TextEx(&NameCursor, pName, -1);
	pTextRender->TextEx(&NameCursor, ": ", -1);
	pTextRender->TextColor(pTextRender->DefaultTextColor());
	// 内容接在名字后面：游标推进到哪就从哪开始，不然会压在名字上。
	X = NameCursor.m_X;

	// 内容仍走赞助者发言样式渲染。
	CUIRect TextRect{X, Rect.y, std::max(1.0f, Rect.x + Rect.w - X), Rect.h};
	RenderQmSponsorChatPreview(pMenus->Graphics(), pTextRender, TextRect, FontSize, Style, TimeSeconds);
}
namespace
{
	struct SQmTitleProfileDraft
	{
		CLineInputBuffered<64> m_Code;
		CLineInputBuffered<QM_TITLE_TEXT_SIZE, QM_TITLE_MAX_CODEPOINTS> m_Title;
		CLineInputBuffered<64> m_Name;
		int m_Revision = -1;
	};

	SQmTitleProfileDraft &TitleProfileDraft(CQmClient &Auth, bool ReadOnly)
	{
		static SQmTitleProfileDraft s_Draft;
		if(!ReadOnly && s_Draft.m_Revision != Auth.TitleRevision())
		{
			s_Draft.m_Title.Set(Auth.TitleText());
			s_Draft.m_Name.Set(Auth.TitleBoundName());

			s_Draft.m_Revision = Auth.TitleRevision();
			if(Auth.TitleAuthenticated())
			{
				s_Draft.m_Code.Set("");
				g_Config.m_QmSponsorChatStyle = static_cast<int>(Auth.TitleProfileChatStyle());
				const auto &Appearance = Auth.TitleProfileAppearance();
				if(Appearance.m_TextStyle > 0)
					g_Config.m_QmTitleTextStyle = Appearance.m_TextStyle;
				g_Config.m_QmTitleBackdropEnabled = Appearance.m_BackdropEnabled;
				g_Config.m_QmTitleBackdropShape = static_cast<int>(Appearance.m_BackdropShape);
				g_Config.m_QmTitleShowLogo = Appearance.m_ShowLogo;
				g_Config.m_QmTitleTextColorMode = static_cast<int>(Appearance.m_TextColorMode);
				g_Config.m_QmTitleTextColor = color_cast<ColorHSLA>(ColorRGBA(Appearance.m_TextColor)).Pack(false);
				g_Config.m_QmTitleTextBrackets = Appearance.m_TextBrackets;
				g_Config.m_QmTitleTextShimmer = Appearance.m_TextShimmer;
				g_Config.m_QmTitleBadgeStyle = static_cast<int>(Appearance.m_Style);
				g_Config.m_QmTitleBadgeColor = color_cast<ColorHSLA>(ColorRGBA(Appearance.m_Color)).Pack(false);
				g_Config.m_QmTitleOpacity = Appearance.m_Opacity;
			}
		}
		return s_Draft;
	}
}

bool qm_card_catalog::QmCardRenderHook::BuildTitleCard(const SQmCardBuildContext &Ctx, const char *pStableId, SSettingsCardDefinition &Out)
{
	if(Ctx.m_pMenus == nullptr || pStableId == nullptr)
		return false;
	if(str_comp(pStableId, "deck:qmclient-contributors-title") != 0)
		return false;
	const qm_card_registry::SCardDefault *pDefault = qm_card_registry::FindByStableId(pStableId);
	if(pDefault == nullptr)
		return false;

	CMenus *pMenus = Ctx.m_pMenus;
	const SSettingsContentMetrics Metrics = Ctx.m_Metrics;
	const int Page = CMenus::SETTINGS_CONTRIBUTORS;
	const int Tab = -1;
	const float UiScale = Metrics.m_UiScale;
	const float BodySize = Metrics.m_BodySize;
	const float LineHeight = Metrics.m_LineHeight;
	const float LineSpacing = Metrics.m_LineSpacing;
	const float TipSize = Metrics.m_SmallSize;
	const float PreviewHeight = LineHeight * 3.0f + LineSpacing * 2.0f;
	const float ChatPreviewHeight = LineHeight * 2.0f;

	Out = {};
	Out.m_Spec = {pDefault->m_pStableId, Localize(pDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pDefault)};

	FSettingsCardRenderMeasured Render = [=](CUIRect &Content) {
		const bool ReadOnly = Ctx.m_ReadOnly || pMenus->Ui()->RenderOnly() || pMenus->m_MenuTextPlanCollecting;
		const bool PrewarmOnly = pMenus->Ui()->MeasurementOnly() || pMenus->m_MenuTextPlanCollecting || (Ctx.m_ReadOnly && !pMenus->Ui()->BackgroundRender());
		const CUiScopedMeasurement Measurement(pMenus->Ui(), PrewarmOnly);
		auto &Auth = pMenus->GameClient()->m_QmClient;
		auto &Draft = TitleProfileDraft(Auth, ReadOnly);
		const bool Authenticated = Auth.TitleAuthenticated();
		static ui_widget::SPasswordFieldState s_TitleCodeState;
		IUiContext TitleCtx = pMenus->SettingsUiContext("settings_sponsor_title", UiScale);
		if(pMenus->Ui()->DrawingSuppressed())
		{
			TitleCtx.m_pAnim = nullptr;
			TitleCtx.m_pTree = nullptr;
		}
		const bool InputBlocked = pMenus->Ui()->IsPopupOpen() || pMenus->GameClient()->m_GameConsole.IsActive();
		CSettingsContentLayoutFlow Flow(Content);
		if(Flow.Input() && !ReadOnly)
		{
			if(Authenticated)
			{
				pMenus->Ui()->ReleaseActiveTextInput(&Draft.m_Code);
				s_TitleCodeState.m_Visible = false;
			}
			else
			{
				pMenus->Ui()->ReleaseActiveTextInput(&Draft.m_Title);
				pMenus->Ui()->ReleaseActiveTextInput(&Draft.m_Name);
			}
		}
		const auto PreviewButton = [&](CButtonContainer &Button, EQmIcon Icon, const char *pGlyph, const CUIRect &Rect, bool Available, const char *pHint) {
			const bool Clicked = pMenus->Ui()->DoButton_QmIcon(&Button, Icon, pGlyph, 0, &Rect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Available && !InputBlocked) != 0;
			if(!Flow.Input() || ReadOnly)
				return false;
			pMenus->GameClient()->m_Tooltips.DoToolTip(&Button, &Rect, pHint);
			return Clicked;
		};
		const auto RowAction = [&](const char *pId, const auto &Action) {
			CUIRect Row;
			if(Flow.Control(pId, LineHeight, Row))
				Action(Row);
			Flow.Space(ui_token::settings::RowGap(LineSpacing));
		};
		const auto Hint = [pMenus, ReadOnly, TipSize](const void *pId, const CUIRect &Rect, const char *pText) {
			if(ReadOnly || pMenus->Ui()->RenderOnly() || pMenus->Ui()->IsPopupOpen())
				return;
			const float Width = std::min(360.0f, Rect.w);
			if(g_Config.m_QmTitleInstantHints)
				pMenus->GameClient()->m_Tooltips.DoSmallToolTip(pId, &Rect, pText, TipSize, Width);
			else
				pMenus->GameClient()->m_Tooltips.DoToolTipForRect(pId, &Rect, pText, Width);
		};
		Flow.Text("title-auth-status", Localize(Auth.TitleStatus()), 0.0f, TipSize, ui_token::settings::RowGap(LineSpacing), [pMenus](const char *pText, float Width, float FontSize) { return pMenus->TextRender()->TextBoundingBox(FontSize, pText, -1, Width).m_H + FontSize * 0.25f; }, [&](const CUIRect &Row, const char *pText) {
				{
					const ColorRGBA PreviousTextColor = pMenus->TextRender()->GetTextColor();
					pMenus->TextRender()->TextColor(ui_token::color::TEXT_TIP);

					pMenus->Ui()->DoLabel(&Row, pText, TipSize, TEXTALIGN_ML, {.m_MaxWidth = Row.w, .m_EnableWidthCheck = false});
					pMenus->TextRender()->TextColor(PreviousTextColor);
				}
			Hint(&Draft.m_Revision, Row, Localize("Permanent access; up to 4 online IP addresses")); }, LineHeight);

		const auto Redeem = [&](CUIRect Row) {
			static CButtonContainer s_RedeemButton;
			static ui_widget::SSettingsActionGroupState s_RedeemWidths;
			const char *apLabels[] = {Localize("Redeem")};
			const auto Actions = ui_widget::PrepareSettingsActionGroup(*pMenus->Ui(), s_RedeemWidths, Row, apLabels, 1, Metrics, ESettingsActionGroupWidth::CONTENT);
			const auto InputActions = ResolveSettingsInputActionsLayout(Row, 1, Metrics, Actions.m_aButtons[0].w);
			Row = InputActions.m_Input;
			const CUIRect Button = InputActions.m_Actions.m_aButtons[0];
			Draft.m_Code.SetEmptyText(Localize("Sponsor code"));
			ui_widget::SPasswordFieldOptions CodeOptions;
			CodeOptions.m_pPlaceholder = Draft.m_Code.GetEmptyText();
			CodeOptions.m_FontSize = BodySize;
			CodeOptions.m_Clearable = true;
			ui_widget::PasswordField(TitleCtx, &Draft.m_Code, Row, &s_TitleCodeState, CodeOptions);
			Hint(&Draft.m_Code, Row, Localize("Redeem your sponsor code to unlock a custom title, shown in chat and on your nameplate."));
			if(pMenus->DoSettingsButton_Menu(Page, Tab, Tab, &s_RedeemButton, "title-redeem", Localize("Redeem"), 0, &Button, Metrics) && Flow.Input() && !ReadOnly && !Auth.TitleBusy() && !InputBlocked)
				Auth.RedeemTitleCode(Draft.m_Code.GetString());
		};
		if(!ShowTitleProfileOrRedeem(Flow, Authenticated, LineHeight, Redeem))
			return;

		Draft.m_Title.SetEmptyText(Localize("Custom title"));
		Draft.m_Name.SetEmptyText(Localize("Bound nickname (leave empty for any name)"));
		RowAction("title-label", [&](CUIRect Row) {
			pMenus->Ui()->DoLabel(&Row, Localize("Custom title"), TipSize, TEXTALIGN_ML);
		});
		RowAction("title-input", [&](CUIRect Row) {
			ui_widget::InputField(TitleCtx, &Draft.m_Title, Row, Draft.m_Title.GetEmptyText(), BodySize, nullptr, true);
			char aCount[16];
			str_format(aCount, sizeof(aCount), "%d / %d", static_cast<int>(Draft.m_Title.GetNumChars()), QM_TITLE_MAX_CODEPOINTS);
			Hint(&Draft.m_Title, Row, aCount);
		});
		RowAction("title-bound-name", [&](CUIRect Row) {
			ui_widget::InputField(TitleCtx, &Draft.m_Name, Row, Draft.m_Name.GetEmptyText(), BodySize, nullptr, true);
			Hint(&Draft.m_Name, Row, Draft.m_Name.GetEmptyText());
		});
		RowAction("title-chat-style", [&](CUIRect Row) {
			CUIRect ChatStyleLabel, ChatStyleControl;
			SplitSettingsControlRow(Row, Metrics, &ChatStyleLabel, &ChatStyleControl, ESettingsControlWidth::LONG_CHOICE);
			pMenus->DoSettingsMenuLabel(Page, Tab, -1, "qm-sponsor-chat-style", &ChatStyleLabel, Localize("Chat message style"), BodySize, TEXTALIGN_ML);
			static CUi::SDropDownState s_ChatStyleState;
			static CScrollRegion s_ChatStyleScroll;
			static std::array<const char *, 3> s_apChatStyleNames;
			s_apChatStyleNames = {Localize("Normal"), Localize("Platinum highlight"), Localize("Fluid")};
			s_ChatStyleState.m_SelectionPopupContext.m_pScrollRegion = &s_ChatStyleScroll;
			CUi::SDropDownProperties ChatStyleProperties;
			ChatStyleProperties.m_Enabled = !Auth.TitleBusy() && !pMenus->GameClient()->m_GameConsole.IsActive();
			ChatStyleProperties.m_FontSize = BodySize;
			const int ChatStyle = pMenus->DoSettingsDropDown(&ChatStyleControl, g_Config.m_QmSponsorChatStyle, s_apChatStyleNames.data(), s_apChatStyleNames.size(), s_ChatStyleState, ChatStyleProperties, &g_Config.m_QmSponsorChatStyle, nullptr, &Row);
			if(!ReadOnly && ChatStyleProperties.m_Enabled)
				g_Config.m_QmSponsorChatStyle = ChatStyle;
			Hint(&g_Config.m_QmSponsorChatStyle, Row, Localize("Saved with your title and shared with other QmClient players."));
		});

		SLabelProperties SingleLineProps;
		SingleLineProps.m_DisallowNewline = true;
		SingleLineProps.m_StopAtEnd = true;
		SingleLineProps.m_MinimumFontSize = 6.0f;
		const auto Toggle = [&](int *pValue, const char *pTextId, const char *pLabel) {
			CUIRect ToggleRow;
			const bool HasRow = Flow.Control(pTextId, LineHeight, ToggleRow);
			Flow.Space(ui_token::settings::RowGap(LineSpacing));
			if(HasRow && pMenus->DoSettingsButton_CheckBox(Page, Tab, -1, pValue, pTextId, pLabel, *pValue, &ToggleRow, SingleLineProps) && Flow.Input() && !ReadOnly)
				*pValue ^= 1;
		};
		Toggle(&g_Config.m_QmShowNameplateTitle, "qm-title-show-nameplate", Localize("Show titles on nameplates"));
		Toggle(&g_Config.m_QmChatSponsorBadges, "qm-title-show-chat-badges", Localize("Show sponsor badges in chat"));

		if(Auth.HasDeveloperCredential())
		{
			RowAction("title-developer-mode", [&](CUIRect Row) {
				CUIRect Label, Control;
				SplitSettingsControlRow(Row, Metrics, &Label, &Control, ESettingsControlWidth::LONG_CHOICE);
				pMenus->Ui()->DoLabel(&Label, Localize("Developer title"), BodySize, TEXTALIGN_ML, SingleLineProps);
				static CButtonContainer s_aModeButtons[3];
				const char *apLabels[] = {Localize("Off"), Localize("When no custom title"), Localize("Prefer developer title")};
				const int Selected = pMenus->DoSegmentedChoice(s_aModeButtons, apLabels, std::size(apLabels), g_Config.m_QmDeveloperTitle,
					Control, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmDeveloperTitle);
				if(Flow.Input() && !ReadOnly && Selected >= 0)
					g_Config.m_QmDeveloperTitle = Selected;
			});
		}

		RowAction("title-local-visibility", [&](CUIRect Row) {
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Metrics, &Label, &Control, ESettingsControlWidth::LONG_CHOICE);
			pMenus->Ui()->DoLabel(&Label, Localize("Show my titles locally"), BodySize, TEXTALIGN_ML, SingleLineProps);
			static CButtonContainer s_aVisibilityButtons[4];
			const char *apLabels[] = {Localize("Hide all"), Localize("Main only"), Localize("Dummy only"), Localize("Both")};
			const int Current = (g_Config.m_QmShowMainTitle ? 1 : 0) | (g_Config.m_QmShowDummyTitle ? 2 : 0);
			const int Selected = pMenus->DoSegmentedChoice(s_aVisibilityButtons, apLabels, std::size(apLabels), Current, Control, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmShowMainTitle, &g_Config.m_QmShowDummyTitle);
			if(Flow.Input() && !ReadOnly && Selected >= 0 && Selected != Current)
			{
				g_Config.m_QmShowMainTitle = (Selected & 1) != 0;
				g_Config.m_QmShowDummyTitle = (Selected & 2) != 0;
			}
		});
		float SectionReveal = 0.0f;
		if(PersonalizationReveal(pMenus, Content, pDefault->m_pStableId, Metrics, &SectionReveal, ReadOnly))
		{
			const CSettingsContentRevealScope SectionRevealScope(pMenus->Ui(), Flow, SectionReveal);
			Toggle(&g_Config.m_QmTitleTextWave, "qm-title-text-wave", Localize("Show per-character title waves locally"));

			RowAction("title-local-chat-effects", [&](CUIRect Row) {
				if(pMenus->DoSettingsButton_CheckBox(Page, Tab, -1, &g_Config.m_QmSponsorChatEffects, "qm-sponsor-chat-effects", Localize("Show sponsor chat effects locally"), g_Config.m_QmSponsorChatEffects, &Row) && !ReadOnly)
					g_Config.m_QmSponsorChatEffects ^= 1;
				Hint(&g_Config.m_QmSponsorChatEffects, Row, Localize("Turning this off only changes your display."));
			});
			RowAction("title-nameplate-scale", [&](CUIRect Row) {
				pMenus->DoSettingsScrollbarOption(Page, Tab, "qm-nameplate-title-scale", &g_Config.m_QmNameplateTitleScale, &g_Config.m_QmNameplateTitleScale, &Row, Localize("Nameplate title size"), 50, 200, &CUi::ms_LinearScrollbarScale, 0, "%");
			});
			const auto Choice = [&](CUIRect Row, const char *pLabel, int Value, const auto &Names,
						    CUi::SDropDownState &State, CScrollRegion &Scroll, const void *pConfig) {
				CUIRect Label, Control;
				SplitSettingsControlRow(Row, Metrics, &Label, &Control, ESettingsControlWidth::LONG_CHOICE);
				pMenus->Ui()->DoLabel(&Label, pLabel, BodySize, TEXTALIGN_ML, SingleLineProps);
				State.m_SelectionPopupContext.m_pScrollRegion = &Scroll;
				CUi::SDropDownProperties Properties;
				Properties.m_FontSize = BodySize;
				Properties.m_Enabled = !Auth.TitleBusy() && !pMenus->GameClient()->m_GameConsole.IsActive();
				const int Selected = pMenus->DoSettingsDropDown(&Control, Value, Names.data(), Names.size(), State, Properties, pConfig, nullptr, &Row);
				return Flow.Input() && !ReadOnly && Selected >= 0 ? Selected : Value;
			};
			RowAction("title-badge-style", [&](CUIRect Row) {
				static CUi::SDropDownState s_State;
				static CScrollRegion s_Scroll;
				static std::array<const char *, 5> s_apNames;
				s_apNames = {Localize("Moon"), Localize("Sun"), Localize("Earth"), Localize("Morning star"), Localize("Black hole")};
				const int Old = g_Config.m_QmTitleBadgeStyle;
				const int Selected = Choice(Row, Localize("Celestial theme"), Old, s_apNames, s_State, s_Scroll, &g_Config.m_QmTitleBadgeStyle);
				if(Selected != Old)
				{
					g_Config.m_QmTitleBadgeColor = QmTitleThemeConfigAfterStyleChange(
						static_cast<EQmTitleBadgeStyle>(Old), static_cast<EQmTitleBadgeStyle>(Selected), g_Config.m_QmTitleBadgeColor);
					g_Config.m_QmTitleBadgeStyle = Selected;
				}
			});
			Toggle(&g_Config.m_QmTitleBackdropEnabled, "qm-title-backdrop-enabled", Localize("Show title backdrop"));
			if(const auto TitleBackdropRows = SettingsDependentRows::Reveal("title-backdrop", pMenus, Flow, g_Config.m_QmTitleBackdropEnabled))
			{
				RowAction("title-backdrop-shape", [&](CUIRect Row) {
					CUIRect Label, Control;
					SplitSettingsControlRow(Row, Metrics, &Label, &Control, ESettingsControlWidth::LONG_CHOICE);
					pMenus->Ui()->DoLabel(&Label, Localize("Title backdrop shape"), BodySize, TEXTALIGN_ML, SingleLineProps);
					static CButtonContainer s_aButtons[3];
					const char *apLabels[] = {Localize("Rounded pill"), Localize("Star aura"), Localize("Star horizon")};
					const int Selected = pMenus->DoSegmentedChoice(s_aButtons, apLabels, std::size(apLabels), g_Config.m_QmTitleBackdropShape,
						Control, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmTitleBackdropShape);
					if(Flow.Input() && !ReadOnly && Selected >= 0)
						g_Config.m_QmTitleBackdropShape = Selected;
				});
				Toggle(&g_Config.m_QmTitleShowLogo, "qm-title-show-logo", Localize("Show the QmClient logo on the title"));
			}
			// 括号行受「Show title backdrop」开关控制，必须紧跟其父开关组，不能落到卡底其它开关下面。
			if(const auto TitleBracketsRows = SettingsDependentRows::Reveal("title-brackets", pMenus, Flow, !g_Config.m_QmTitleBackdropEnabled))
				Toggle(&g_Config.m_QmTitleTextBrackets, "qm-title-text-brackets", Localize("Show brackets around plain titles"));
			const auto Picker = [&](CUIRect Row, CButtonContainer &Reset, const char *pLabel, unsigned &Color, ColorRGBA Default) {
				SSettingsContentMetrics ColorMetrics = Metrics;
				ColorMetrics.m_LineSpacing = 0.0f;
				pMenus->DoLine_ColorPicker(&Reset, ColorMetrics, &Row, pLabel, &Color, Default, false, nullptr, false, false);
			};
			RowAction("title-badge-color", [&](CUIRect Row) {
				static CButtonContainer s_Reset;
				Picker(Row, s_Reset, Localize("Title color"), g_Config.m_QmTitleBadgeColor,
					ColorRGBA(QmTitleBadgeDefaultColor(static_cast<EQmTitleBadgeStyle>(g_Config.m_QmTitleBadgeStyle))));
			});
			RowAction("title-badge-opacity", [&](CUIRect Row) {
				pMenus->DoSettingsScrollbarOption(Page, Tab, "qm-title-opacity", &g_Config.m_QmTitleOpacity, &g_Config.m_QmTitleOpacity, &Row, Localize("Title opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
			});
			RowAction("title-text-color-mode", [&](CUIRect Row) {
				static CUi::SDropDownState s_State;
				static CScrollRegion s_Scroll;
				static std::array<const char *, 4> s_apNames;
				s_apNames = {Localize("Theme gradient"), Localize("Theme solid"), Localize("Classic text"), Localize("Custom color")};
				g_Config.m_QmTitleTextColorMode = Choice(Row, Localize("Title text color mode"), g_Config.m_QmTitleTextColorMode,
					s_apNames, s_State, s_Scroll, &g_Config.m_QmTitleTextColorMode);
			});
			const auto Mode = static_cast<EQmTitleTextColorMode>(g_Config.m_QmTitleTextColorMode);
			CSettingsExclusiveReveal Fallback;
			auto &PaletteGroup = QmSettingsExclusiveGroup("title-text-palette", Fallback);
			PaletteGroup.Update(Mode == EQmTitleTextColorMode::CLASSIC ? 0 : Mode == EQmTitleTextColorMode::CUSTOM ? 1 :
																 -1,
				2, pMenus->GameClient()->UiRuntimeV2()->FrameDt(), g_Config.m_QmUiMotionLevel);
			if(const CSettingsExclusiveBranchScope Branch(pMenus->Ui(), Flow, PaletteGroup, 0); Branch.Visible())
			{
				RowAction("title-classic-text", [&](CUIRect Row) {
					static CUi::SDropDownState s_State;
					static CScrollRegion s_Scroll;
					static std::array<const char *, 5> s_apNames;
					s_apNames = {Localize("Text 1"), Localize("Text 2"), Localize("Text 3"), Localize("Text 4"), Localize("Text 5")};
					g_Config.m_QmTitleTextStyle = 1 + Choice(Row, Localize("Classic text palette"), g_Config.m_QmTitleTextStyle - 1,
										  s_apNames, s_State, s_Scroll, &g_Config.m_QmTitleTextStyle);
				});
			}
			if(const CSettingsExclusiveBranchScope Branch(pMenus->Ui(), Flow, PaletteGroup, 1); Branch.Visible())
			{
				RowAction("title-custom-text-color", [&](CUIRect Row) {
					static CButtonContainer s_Reset;
					Picker(Row, s_Reset, Localize("Custom title text color"), g_Config.m_QmTitleTextColor, ui_token::color::NEUTRAL_WHITE);
				});
			}
			Flow.SpaceExact(PaletteGroup.SlotPadding());
			Toggle(&g_Config.m_QmTitleTextShimmer, "qm-title-text-shimmer", Localize("Subtle title text shimmer"));
		}

		CUIRect Preview, PreviewLabel, TitlePreviewArea;
		const bool HasPreview = Flow.Control("title-finished-preview", PreviewHeight, Preview);
		if(HasPreview && Flow.Drawing() && !pMenus->Ui()->DrawingSuppressed())
		{
			Preview.HSplitTop(TipSize, &PreviewLabel, &TitlePreviewArea);
			{
				const ColorRGBA PreviousTextColor = pMenus->TextRender()->GetTextColor();
				pMenus->TextRender()->TextColor(ui_token::color::TEXT_TIP);

				pMenus->Ui()->DoLabel(&PreviewLabel, Localize("Title preview"), TipSize, TEXTALIGN_ML);
				pMenus->TextRender()->TextColor(PreviousTextColor);
			}
			TitlePreviewArea.HSplitTop(LineSpacing * 0.6f, nullptr, &TitlePreviewArea);
			ui_widget::RenderSettingsPreviewBox(pMenus->Ui(), TitlePreviewArea, TipSize * 0.45f, [&](CUi *, const CUIRect &ContentRect) {
				const int LocalId = pMenus->GameClient()->m_Snap.m_LocalClientId;
				const bool ShowNameplateTitle = g_Config.m_QmShowNameplateTitle &&
								(LocalId >= 0 ? Auth.ShouldShowPlayerTitle(LocalId) : g_Config.m_QmShowMainTitle != 0);
				const auto Policy = QmDeveloperTitlePolicy(g_Config.m_QmDeveloperTitle, Auth.HasDeveloperCredential());
				const char *pPreviewTitle = Policy.m_PreferDeveloperBadge ? "" : Draft.m_Title.GetString();
				if(ShowNameplateTitle && QmUseDeveloperBadgeFallback(pPreviewTitle, Policy.m_ShowDeveloperBadge, Auth.DeveloperBadge().Available()))
				{
					const float Height = QmNameplateTitleHeight(BodySize * 1.4f, g_Config.m_QmNameplateTitleScale);
					Auth.DeveloperBadge().Render(pMenus->Graphics(), QmDeveloperNameplateBadge(ContentRect.Center(), Height), 1.0f, Auth.TitleAnimationTime());
				}
				else if(ShowNameplateTitle && !Policy.m_PreferDeveloperBadge)
					RenderQmTitlePreview(pMenus->Graphics(), pMenus->TextRender(), Auth.TitleBadge(), s_TitleFinishedPreview, ContentRect,
						pPreviewTitle[0] ? pPreviewTitle : Localize("Sponsor title"),
						QmNameplateTitleHeight(BodySize * 1.4f, g_Config.m_QmNameplateTitleScale), Auth.TitleAnimationTime(), true);
			});
		}

		CUIRect ChatPreview, ChatPreviewLabel, ChatPreviewArea;
		const bool HasChatPreview = Flow.Control("title-chat-preview", ChatPreviewHeight, ChatPreview);
		Flow.Space(ui_token::settings::RowGap(LineSpacing));
		if(HasChatPreview)
		{
			// 标题行按按钮高度开，保存/刷新两个图标就摆在这一行的右端。
			ChatPreview.HSplitTop(Metrics.m_ButtonHeight, &ChatPreviewLabel, &ChatPreviewArea);
			CUIRect PreviewRefreshRect, PreviewSaveRect;
			ChatPreviewLabel.VSplitRight(Metrics.m_ButtonHeight, &ChatPreviewLabel, &PreviewRefreshRect);
			ChatPreviewLabel.VSplitRight(LineSpacing * 0.5f, &ChatPreviewLabel, nullptr);
			ChatPreviewLabel.VSplitRight(Metrics.m_ButtonHeight, &ChatPreviewLabel, &PreviewSaveRect);
			ChatPreviewLabel.VSplitRight(LineSpacing, &ChatPreviewLabel, nullptr);
			static CButtonContainer s_SaveButton, s_RefreshButton;
			const bool CanSave = !Auth.TitleBusy();
			if(PreviewButton(s_SaveButton, EQmIcon::CHECK, "\xEE\x86\x82", PreviewSaveRect, CanSave, Localize("Save")))
				Auth.SaveTitleProfile(Draft.m_Title.GetString(), Draft.m_Name.GetString(), Auth.TitleProfileStyle(), static_cast<EQmSponsorChatStyle>(g_Config.m_QmSponsorChatStyle), QmTitleDraftAppearance());
			if(PreviewButton(s_RefreshButton, EQmIcon::ARROW_ROTATE_RIGHT, "\xEE\x80\xB6", PreviewRefreshRect, Auth.CanRefreshTitleProfile(), Localize("Refresh")))
				Auth.RefreshTitleProfile();
		}
		if(HasChatPreview && Flow.Drawing() && !pMenus->Ui()->DrawingSuppressed())
		{
			{
				const ColorRGBA PreviousTextColor = pMenus->TextRender()->GetTextColor();
				pMenus->TextRender()->TextColor(ui_token::color::TEXT_TIP);

				pMenus->Ui()->DoLabel(&ChatPreviewLabel, Localize("Chat message preview"), TipSize, TEXTALIGN_ML);
				pMenus->TextRender()->TextColor(PreviousTextColor);
			}
			// 标题和预览块之间留一个行距，别贴在一起。
			ChatPreviewArea.HSplitTop(LineSpacing * 0.6f, nullptr, &ChatPreviewArea);
			pMenus->Ui()->ClipEnable(&ChatPreviewArea);
			qm_card_catalog::QmCardRenderHook::RenderQmSponsorChatMessagePreview(pMenus, ChatPreviewArea, Draft.m_Title.GetString(), g_Config.m_QmSponsorChatStyle, Auth.TitleAnimationTime());
			pMenus->Ui()->ClipDisable();
		}
	};
	Out.m_Render = [Render](CUIRect Content) { Render(Content); };
	Out.m_RenderMeasured = std::move(Render);
	UseDeclaredModuleContent(Ctx, Out);
	return true;
}
