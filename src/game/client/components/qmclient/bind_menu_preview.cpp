#include "bind_menu_preview.h"

#include "wheel_presets.h"

#include <base/color.h>
#include <base/str.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/animstate.h>
#include <game/client/components/skins.h>
#include <game/client/components/tooltips.h>
#include <game/client/gameclient.h>
#include <game/client/render.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <string>

namespace qm_bind_menu_preview
{
	namespace
	{
		float Scaled(float Value, float UiScale)
		{
			return Value * std::max(0.75f, UiScale);
		}

		ColorRGBA SecondaryTextColor(const SUiTheme &Theme)
		{
			return Theme.m_TextBody.WithMultipliedAlpha(ui_token::color::TEXT_SECONDARY.a);
		}

		SUiTheme OptionTextTheme(const SUiTheme &Theme, bool Expanded)
		{
			SUiTheme Result = Theme;
			Result.m_TextTitle = Theme.m_TextTitle.WithMultipliedAlpha(Expanded ? 1.0f : 0.78f);
			Result.m_TextBody = Theme.m_TextBody.WithMultipliedAlpha(Expanded ? 1.0f : 0.86f);
			return Result;
		}

		CUIRect ScaleAbout(const CUIRect &Rect, const vec2 &Anchor, float Scale)
		{
			return CUIRect{Anchor.x + (Rect.x - Anchor.x) * Scale, Anchor.y + (Rect.y - Anchor.y) * Scale,
				Rect.w * Scale, Rect.h * Scale};
		}

		bool Label(CUi *pUi, const CUIRect &Rect, const char *pText, float FontSize, int Align, const ColorRGBA &Color, bool Ellipsis = true)
		{
			if(pText == nullptr || pText[0] == '\0' || Rect.w <= 0.0f || Rect.h <= 0.0f)
				return false;
			SLabelProperties Props;
			Props.m_MaxWidth = Rect.w;
			Props.m_EllipsisAtEnd = Ellipsis;
			CUIRect DrawRect = Rect;
			pUi->TextRender()->TextColor(Color);
			return pUi->DoLabel(&DrawRect, pText, FontSize, Align, Props).m_Truncated;
		}

		std::optional<std::string> Value(const qm_wheel_presets::SIdentity &Identity, int Field)
		{
			return Identity.m_aValues[Field];
		}

		int IntValue(const qm_wheel_presets::SIdentity &Identity, int Field, int Default)
		{
			const auto Text = Value(Identity, Field);
			return Text ? str_toint(Text->c_str()) : Default;
		}

		bool HasIdentity(const qm_wheel_presets::SIdentity &Identity)
		{
			return std::any_of(Identity.m_aValues.begin(), Identity.m_aValues.end(), [](const auto &Entry) { return Entry.has_value(); });
		}

		const char *IdentityRowTitle(const qm_wheel_presets::SIdentity &Identity, const std::vector<CProfile> &vProfiles, const SOption &Option)
		{
			if(Identity.FixedName()[0] != '\0')
				return Identity.FixedName();
			const char *pFallback = Localize("Identity");
			if(Option.m_pName[0] != '\0' && str_comp(Option.m_pName, pFallback) != 0 &&
				str_comp(Option.m_pName, "Identity") != 0 && str_comp(Option.m_pName, "身份") != 0)
				return Option.m_pName;
			const auto Match = qm_wheel_presets::MatchProfile(Identity, vProfiles);
			return Match && vProfiles[*Match].m_Label[0] != '\0' ? vProfiles[*Match].m_Label : pFallback;
		}

		void RenderIdentity(CUi *pUi, CGameClient *pGameClient, const CUIRect &Rect, const SOption &Option, const qm_wheel_presets::SPreset &Preset,
			const SUiTheme &Theme, float UiScale, float Alpha)
		{
			const bool Main = HasIdentity(Preset.m_aTees[0]);
			const bool Dummy = HasIdentity(Preset.m_aTees[1]);
			const SIdentityLayout Layout = BuildIdentityLayout(Rect, Main, Dummy, UiScale);
			const auto RenderTeeAvatar = [&](int Tee, const CUIRect &Target) {
				const auto &Identity = Preset.m_aTees[Tee];
				const std::string SkinName = Value(Identity, qm_wheel_presets::SKIN).value_or("default");
				auto &Skins = pGameClient->m_Skins;
				const CSkin *pSkin = Skins.PlayerSkinUsesPrefix(SkinName.c_str()) ?
							 Skins.FindOrNullptr(SkinName.c_str()) :
							 Skins.FindOrNullptrUnprefixed(SkinName.c_str());
				if(pSkin == nullptr || !CTeeRenderInfo::IsDrawableTexture(pSkin->m_OriginalSkin.m_Body))
					pSkin = Skins.Find("default");
				CTeeRenderInfo Info;
				Info.Apply(pSkin);
				const bool CustomColors = IntValue(Identity, qm_wheel_presets::CUSTOM_COLORS, 0) != 0;
				Info.ApplyColors(CustomColors,
					IntValue(Identity, qm_wheel_presets::BODY_COLOR, 0),
					IntValue(Identity, qm_wheel_presets::FEET_COLOR, 0));
				Info.m_Size = std::max(Scaled(ui_token::font::BODY, UiScale),
					std::min(Target.w, Target.h) * ui_token::bind_menu::IDENTITY_AVATAR_HEIGHT_RATIO);
				const int Emote = IntValue(Identity, qm_wheel_presets::EYES, 0);
				const vec2 Position = Target.Center() + vec2(0.0f, Info.m_Size * 0.08f);
				pGameClient->RenderTools()->RenderTee(CAnimState::GetIdle(), &Info, Emote, vec2(1.0f, 0.0f), Position, Alpha);
			};
			const auto NameFor = [&](int Tee) {
				return IdentityRowTitle(Preset.m_aTees[Tee], pGameClient->m_SkinProfiles.m_Profiles, Option);
			};

			if(Layout.m_Compact)
			{
				std::string Names;
				std::string Clans;
				std::string LastClan;
				for(int Tee = 0; Tee < 2; ++Tee)
				{
					if(!HasIdentity(Preset.m_aTees[Tee]))
						continue;
					if(!Names.empty())
						Names += " / ";
					Names += NameFor(Tee);
					const std::string Clan = Value(Preset.m_aTees[Tee], qm_wheel_presets::CLAN).value_or("");
					// 本体与分身同战队时只显示一次，避免窄卡片里重复同一段文字。
					if(Clan.empty() || Clan == LastClan)
						continue;
					if(!Clans.empty())
						Clans += " / ";
					Clans += Clan;
					LastClan = Clan;
				}
				int AvatarRow = 0;
				for(int Tee = 0; Tee < 2; ++Tee)
				{
					if(HasIdentity(Preset.m_aTees[Tee]))
						RenderTeeAvatar(Tee, Layout.m_aRows[AvatarRow++].m_Avatar);
				}
				const float NameSize = std::min(Scaled(ui_token::font::BODY, UiScale),
					std::max(Scaled(ui_token::font::CAPTION, UiScale), Layout.m_CompactNames.h * 0.86f));
				const float ClanSize = std::min(Scaled(ui_token::font::SMALL, UiScale),
					std::max(Scaled(ui_token::font::CAPTION, UiScale), Layout.m_CompactClans.h * 0.86f));
				Label(pUi, Layout.m_CompactNames, Names.c_str(), NameSize, TEXTALIGN_MC,
					Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
				Label(pUi, Layout.m_CompactClans, Clans.c_str(), ClanSize, TEXTALIGN_MC,
					SecondaryTextColor(Theme).WithMultipliedAlpha(Alpha));
				return;
			}

			int RowIndex = 0;
			for(int Tee = 0; Tee < 2; ++Tee)
			{
				const auto &Identity = Preset.m_aTees[Tee];
				if(!HasIdentity(Identity))
					continue;
				if(RowIndex >= Layout.m_TeeCount)
					break;
				const auto &Row = Layout.m_aRows[RowIndex++];
				RenderTeeAvatar(Tee, Row.m_Avatar);
				const std::string Clan = Value(Identity, qm_wheel_presets::CLAN).value_or("");
				Label(pUi, Row.m_Name, NameFor(Tee), Scaled(ui_token::font::BODY, UiScale), TEXTALIGN_ML,
					Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
				Label(pUi, Row.m_Clan, Clan.c_str(), Scaled(ui_token::font::SMALL, UiScale), TEXTALIGN_ML,
					SecondaryTextColor(Theme).WithMultipliedAlpha(Alpha));
			}
		}

		bool RenderChat(CUi *pUi, const CUIRect &Rect, const SOption &Option, const qm_wheel_presets::SPreset &Preset,
			const SUiTheme &Theme, float UiScale, float Alpha)
		{
			if(Preset.m_Chat.empty())
				return false;
			const char *pTitle = Option.m_pName[0] != '\0' ? Option.m_pName : Localize("Chat");
			CUIRect TitleRect = Rect;
			TitleRect.h = std::min(Rect.h, Scaled(ui_token::font::BODY * 1.35f, UiScale));
			Label(pUi, TitleRect, pTitle, Scaled(ui_token::font::BODY, UiScale), TEXTALIGN_ML,
				Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
			CUIRect TextRect = Rect;
			TextRect.y = TitleRect.y + TitleRect.h;
			TextRect.h = std::max(0.0f, Rect.y + Rect.h - TextRect.y);
			if(TextRect.h <= 0.0f)
				return true;
			// 语录正文只占一行，超出部分交给悬浮提示显示全文。
			const float ChatSize = Scaled(ui_token::font::SMALL, UiScale);
			const bool Truncated = Label(pUi, TextRect, Preset.m_Chat.c_str(), ChatSize, TEXTALIGN_ML,
				SecondaryTextColor(Theme).WithMultipliedAlpha(Alpha));
			// 文字引擎的 m_Truncated 在个别长行/缩放组合下不会置位；正文本身
			// 横向超过可视宽度或包含硬换行时同样必须提供全文气泡。
			const bool HasHiddenText = Preset.m_Chat.find('\n') != std::string::npos ||
						   pUi->TextRender()->TextWidth(ChatSize, Preset.m_Chat.c_str()) > TextRect.w + 1.0f;
			return Truncated || HasHiddenText;
		}

		void RenderAssets(CUi *pUi, const CUIRect &Rect, const SOption &Option,
			const qm_wheel_presets::SPreset &Preset, const SUiTheme &Theme, float UiScale, float Alpha)
		{
			CUIRect NameRect = Rect;
			NameRect.h = std::min(Rect.h, Scaled(ui_token::font::BODY * 1.35f, UiScale));
			Label(pUi, NameRect, Option.m_pName[0] ? Option.m_pName : Localize("Assets"),
				Scaled(ui_token::font::BODY, UiScale), TEXTALIGN_ML, Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
			const float SummarySize = Scaled(ui_token::font::SMALL, UiScale);
			const float LineHeight = SummarySize * ui_token::bind_menu::ASSET_SUMMARY_LINE_SPACING_RATIO;
			CUIRect Summary{Rect.x, NameRect.y + NameRect.h, Rect.w, std::max(0.0f, Rect.y + Rect.h - NameRect.y - NameRect.h)};
			const int Capacity = std::clamp((int)std::floor(Summary.h / std::max(1.0f, LineHeight)), 0,
				ui_token::bind_menu::ASSET_SUMMARY_MAX_LINES);
			if(Capacity <= 0)
				return;
			// 先列玩家改过的分类，再用默认项补满剩余行；卡片高度不同也能把
			// 空白区利用起来，完整明细仍由悬浮提示承担。
			std::array<int, qm_wheel_presets::NUM_ASSETS> aOrder{};
			int Count = 0;
			for(int Pass = 0; Pass < 2; ++Pass)
			{
				for(int Index = 0; Index < qm_wheel_presets::NUM_ASSETS; ++Index)
				{
					const bool IsDefault = Preset.m_aAssets[Index].empty();
					if((Pass == 0 && IsDefault) || (Pass == 1 && !IsDefault))
						continue;
					aOrder[Count++] = Index;
				}
			}
			for(int LineIndex = 0; LineIndex < std::min(Capacity, Count); ++LineIndex)
			{
				const int Index = aOrder[LineIndex];
				CUIRect Line;
				Summary.HSplitTop(LineHeight, &Line, &Summary);
				std::string Text = Localize(qm_wheel_presets::AssetCategoryName(Index));
				Text += ": ";
				Text += Preset.m_aAssets[Index].empty() ? Localize("Default") : Preset.m_aAssets[Index];
				Label(pUi, Line, Text.c_str(), SummarySize, TEXTALIGN_ML,
					SecondaryTextColor(Theme).WithMultipliedAlpha(Alpha));
			}
		}

		bool RenderCustom(CUi *pUi, const CUIRect &Rect, const SOption &Option, const SUiTheme &Theme, float UiScale, float Alpha)
		{
			CUIRect NameRect, CommandRect;
			Rect.HSplitMid(&NameRect, &CommandRect);
			NameRect.y += NameRect.h * 0.08f;
			NameRect.h *= 0.52f;
			CommandRect.y = NameRect.y + Scaled(ui_token::font::BODY * 1.35f, UiScale);
			CommandRect.h = std::max(0.0f, Rect.y + Rect.h - CommandRect.y);
			const bool NameTruncated = Label(pUi, NameRect, Option.m_pName[0] ? Option.m_pName : Localize("Untitled"),
				Scaled(ui_token::font::BODY, UiScale), TEXTALIGN_ML, Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
			const bool CommandTruncated = Label(pUi, CommandRect, Option.m_pCommand, Scaled(ui_token::font::SMALL, UiScale), TEXTALIGN_ML,
				SecondaryTextColor(Theme).WithMultipliedAlpha(Alpha));
			return NameTruncated || CommandTruncated;
		}

		const qm_wheel_presets::SPreset *ResolvePreset(const SOption &Option)
		{
			if(Option.m_pPreset != nullptr)
				return Option.m_pPreset;
			static thread_local std::optional<qm_wheel_presets::SPreset> s_Parsed;
			s_Parsed = qm_wheel_presets::ParseCommand(Option.m_pCommand);
			return s_Parsed ? &*s_Parsed : nullptr;
		}

		std::string CompactIdentitySummary(const qm_wheel_presets::SPreset &Preset, const std::vector<CProfile> &vProfiles, const SOption &Option)
		{
			std::string Summary;
			for(int Tee = 0; Tee < 2; ++Tee)
			{
				const auto &Identity = Preset.m_aTees[Tee];
				if(!HasIdentity(Identity))
					continue;
				const std::string Clan = Value(Identity, qm_wheel_presets::CLAN).value_or("");
				if(!Summary.empty())
					Summary += "  /  ";
				Summary += IdentityRowTitle(Identity, vProfiles, Option);
				if(!Clan.empty())
				{
					Summary += " · ";
					Summary += Clan;
				}
			}
			return Summary;
		}

		bool RenderOptionContent(CUi *pUi, CGameClient *pGameClient, const CUIRect &Rect, qm_bind_menu::EMenu Menu, const SOption &Option,
			const SUiTheme &Theme, float UiScale, float Alpha, bool CompactRow = false)
		{
			if(Menu == qm_bind_menu::EMenu::CUSTOM || Menu == qm_bind_menu::EMenu::PRACTICE)
			{
				if(CompactRow)
				{
					std::string Text = Option.m_pName[0] != '\0' ? Option.m_pName : Localize("Untitled");
					if(Option.m_pCommand[0] != '\0')
					{
						Text += "  ·  ";
						Text += Option.m_pCommand;
					}
					return Label(pUi, Rect, Text.c_str(), Scaled(ui_token::font::BODY, UiScale), TEXTALIGN_ML,
						Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
				}
				return RenderCustom(pUi, Rect, Option, Theme, UiScale, Alpha);
			}
			const auto *pPreset = ResolvePreset(Option);
			if(pPreset == nullptr)
			{
				if(CompactRow)
				{
					std::string Text = Option.m_pName[0] != '\0' ? Option.m_pName : Localize("Untitled");
					Text += "  ·  ";
					Text += Localize("Legacy bind script");
					return Label(pUi, Rect, Text.c_str(), Scaled(ui_token::font::BODY, UiScale), TEXTALIGN_ML,
						Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
				}
				CUIRect NameRect = Rect;
				NameRect.h = Scaled(ui_token::font::BODY * 1.4f, UiScale);
				const bool NameTruncated = Label(pUi, NameRect, Option.m_pName[0] ? Option.m_pName : Localize("Untitled"), Scaled(ui_token::font::BODY, UiScale),
					TEXTALIGN_ML, Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
				CUIRect HintRect = {Rect.x, NameRect.y + NameRect.h, Rect.w, std::max(0.0f, Rect.y + Rect.h - NameRect.y - NameRect.h)};
				const bool HintTruncated = Label(pUi, HintRect, Localize("Legacy bind script"), Scaled(ui_token::font::SMALL, UiScale), TEXTALIGN_ML,
					SecondaryTextColor(Theme).WithMultipliedAlpha(Alpha));
				return NameTruncated || HintTruncated;
			}
			if(Menu == qm_bind_menu::EMenu::IDENTITY)
			{
				if(CompactRow)
				{
					const auto &vProfiles = pGameClient->m_SkinProfiles.m_Profiles;
					const std::string Summary = CompactIdentitySummary(*pPreset, vProfiles, Option);
					const char *pFallback = Option.m_pName[0] != '\0' ? Option.m_pName : Localize("Identity");
					return Label(pUi, Rect, Summary.empty() ? pFallback : Summary.c_str(),
						Scaled(ui_token::font::BODY, UiScale), TEXTALIGN_ML, Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
				}
				RenderIdentity(pUi, pGameClient, Rect, Option, *pPreset, Theme, UiScale, Alpha);
			}
			else if(Menu == qm_bind_menu::EMenu::CHAT)
			{
				return RenderChat(pUi, Rect, Option, *pPreset, Theme, UiScale, Alpha);
			}
			else if(Menu == qm_bind_menu::EMenu::ASSETS)
			{
				if(CompactRow)
				{
					return Label(pUi, Rect, Option.m_pName[0] != '\0' ? Option.m_pName : Localize("Assets"),
						Scaled(ui_token::font::BODY, UiScale), TEXTALIGN_ML, Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
				}
				RenderAssets(pUi, Rect, Option, *pPreset, Theme, UiScale, Alpha);
				// 资源卡片只展示名称，具体分类值必须通过悬浮详情补全。
				return true;
			}
			return false;
		}

	} // namespace

	void RenderOption(CUi *pUi, CGameClient *pGameClient, const CUIRect &Rect, qm_bind_menu::EMenu Menu,
		const SOption &Option, float UiScale, float Alpha, bool Hovered)
	{
		const SUiTheme Theme = OptionTextTheme(ResolveConfiguredSecondaryPanelTheme(), Hovered);
		CUIRect Content = Rect;
		Content.Margin(Scaled(ui_token::spacing::SM, UiScale), &Content);
		RenderOptionContent(pUi, pGameClient, Content, Menu, Option, Theme, UiScale, Alpha, true);
		pUi->TextRender()->TextColor(Theme.m_TextBody);
	}

	void Render(CUi *pUi, CGameClient *pGameClient, const SLayout &Layout, qm_bind_menu::EMenu Menu,
		const SOption *pOptions, int OptionCount, int Hovered, int Scroll, float UiScale, float Alpha,
		const char *pTitle, float ScaleReveal)
	{
		pUi->MapScreen();
		pUi->Graphics()->BlendNormal();
		Alpha = std::clamp(Alpha, 0.0f, 1.0f);
		const float RevealScale = RevealScaleFor(Layout.m_Layout, ScaleReveal >= 0.0f ? ScaleReveal : Alpha);
		const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
		const ColorRGBA Surface = ResolveConfiguredInterfaceSurface(Alpha, ui_token::panel::SURFACE_COLOR_SCALE);
		const char *pResolvedTitle = pTitle != nullptr && pTitle[0] != '\0' ? pTitle : Localize(qm_bind_menu::LocalizedName(Menu));

		if(Layout.m_Layout == qm_bind_menu::ELayout::WHEEL)
		{
			const float BackgroundRadius = Layout.m_WheelBackgroundOuterRadius * RevealScale;
			if(Surface.a > 0.0f && Surface.a < 1.0f)
			{
				const CUIRect Background{Layout.m_Center.x - BackgroundRadius, Layout.m_Center.y - BackgroundRadius, BackgroundRadius * 2.0f, BackgroundRadius * 2.0f};
				Background.DrawRectBackdrop(IGraphics::CORNER_ALL, BackgroundRadius);
			}
			pUi->Graphics()->TextureClear();
			pUi->Graphics()->QuadsBegin();
			pUi->Graphics()->SetColor(Surface);
			pUi->Graphics()->DrawCircle(Layout.m_Center.x, Layout.m_Center.y, BackgroundRadius, 64);
			pUi->Graphics()->QuadsEnd();
			const float HubWidth = std::min(Layout.m_WheelRadius * ui_token::bind_menu::WHEEL_HUB_WIDTH_RADIUS_RATIO,
				Scaled(ui_token::bind_menu::WHEEL_HUB_MIN_WIDTH * 2.0f, UiScale));
			const float HubHeight = Scaled(ui_token::font::HEADLINE * 1.8f, UiScale);
			CUIRect Hub{Layout.m_Center.x - HubWidth * 0.5f, Layout.m_Center.y - HubHeight * 0.5f, HubWidth, HubHeight};
			Hub = ScaleAbout(Hub, Layout.m_Center, RevealScale);
			Label(pUi, Hub, pResolvedTitle, Scaled(ui_token::font::HEADLINE, UiScale), TEXTALIGN_MC,
				Theme.m_TextTitle.WithMultipliedAlpha(Alpha));

			for(int Index = 0; Index < OptionCount; ++Index)
			{
				const CUIRect Card = ScaleAbout(WheelItemRect(Layout, Index, OptionCount), Layout.m_Center, RevealScale);
				const bool Active = Index == Hovered;
				CUIRect Content = Card;
				const float CardScale = Layout.m_WheelDoubleRing && (Index % 2) != 0 ?
								ui_token::bind_menu::WHEEL_INNER_CARD_SCALE :
								1.0f;
				Content.Margin(Scaled(ui_token::spacing::SM, UiScale) * RevealScale * CardScale, &Content);
				if(Active)
					DrawRoundedSurface(pUi, Card, pUi->QmControlTheme().m_Selected.WithMultipliedAlpha(Alpha),
						ui_token::color::COLOR_TRANSPARENT, ui_token::radius::CARD);
				const bool NeedsTooltip = RenderOptionContent(pUi, pGameClient, Content, Menu, pOptions[Index], OptionTextTheme(Theme, Active), UiScale, Alpha);
				if(Active && NeedsTooltip)
					pGameClient->m_Tooltips.DoToolTipForRectForced(pOptions[Index].m_pCommand, &Card,
						BuildHoverText(Menu, pOptions[Index], pOptions[Index].m_pPreset).c_str());
			}
			if(OptionCount == 0)
			{
				CUIRect Empty = Hub;
				Empty.y = Hub.y + Hub.h + Scaled(ui_token::spacing::SM, UiScale);
				Empty.h = Scaled(ui_token::font::BODY * 1.5f, UiScale);
				Label(pUi, Empty, Localize("No entries yet"), Scaled(ui_token::font::SMALL, UiScale), TEXTALIGN_MC,
					SecondaryTextColor(Theme).WithMultipliedAlpha(Alpha));
			}
			pUi->TextRender()->TextColor(Theme.m_TextBody);
			return;
		}

		const vec2 PanelAnchor = Layout.m_Panel.Center();
		const CUIRect Panel = ScaleAbout(Layout.m_Panel, PanelAnchor, RevealScale);
		const CUIRect Title = ScaleAbout(Layout.m_Title, PanelAnchor, RevealScale);
		const CUIRect Rows = ScaleAbout(Layout.m_Rows, PanelAnchor, RevealScale);
		Panel.Draw(Surface, IGraphics::CORNER_ALL, ui_token::radius::CARD);
		Label(pUi, Title, pResolvedTitle, Scaled(ui_token::font::HEADLINE, UiScale), TEXTALIGN_ML,
			Theme.m_TextTitle.WithMultipliedAlpha(Alpha));
		if(OptionCount == 0)
		{
			Label(pUi, Rows, Localize("No entries yet"), Scaled(ui_token::font::BODY, UiScale), TEXTALIGN_MC,
				SecondaryTextColor(Theme).WithMultipliedAlpha(Alpha));
			pUi->TextRender()->TextColor(Theme.m_TextBody);
			return;
		}

		const int First = std::clamp(Scroll, 0, std::max(0, OptionCount - 1));
		const int Last = std::min(OptionCount, First + Layout.m_VisibleRows);
		for(int Index = First; Index < Last; ++Index)
		{
			const int Visible = Index - First;
			CUIRect Row{Rows.x, Rows.y + Visible * (Layout.m_RowHeight + Layout.m_RowSpacing) * RevealScale,
				Rows.w, Layout.m_RowHeight * RevealScale};
			const bool Active = Index == Hovered;
			CUIRect Content = Row;
			Content.Margin(Scaled(ui_token::spacing::SM, UiScale) * RevealScale, &Content);
			if(Active)
				DrawRoundedSurface(pUi, Row, pUi->QmControlTheme().m_Selected.WithMultipliedAlpha(Alpha),
					ui_token::color::COLOR_TRANSPARENT, ui_token::radius::BASE);
			const bool NeedsTooltip = RenderOptionContent(pUi, pGameClient, Content, Menu, pOptions[Index], OptionTextTheme(Theme, Active), UiScale, Alpha);
			if(Active && NeedsTooltip)
				pGameClient->m_Tooltips.DoToolTipForRectForced(pOptions[Index].m_pCommand, &Row,
					BuildHoverText(Menu, pOptions[Index], pOptions[Index].m_pPreset).c_str());
		}
		pUi->TextRender()->TextColor(Theme.m_TextBody);
	}

	std::string BuildHoverText(qm_bind_menu::EMenu Menu, const SOption &Option, const qm_wheel_presets::SPreset *pPreset)
	{
		if(!qm_bind_menu::HasHoverDetails(Menu))
			return {};
		std::string Text;
		const auto Add = [&](const std::string &Line) {
			if(Line.empty())
				return;
			if(!Text.empty())
				Text += '\n';
			Text += Line;
		};
		const char *pTitle = Option.m_pName[0] != '\0' ? Option.m_pName : Localize("Untitled");
		if(Menu == qm_bind_menu::EMenu::CUSTOM || pPreset == nullptr || Option.m_LegacyScript)
		{
			Add(pTitle);
			if(Option.m_pCommand[0] != '\0')
				Add(Option.m_pCommand);
			if(Option.m_LegacyScript)
				Add(Localize("Legacy bind script"));
			return Text;
		}

		if(Menu == qm_bind_menu::EMenu::CHAT)
		{
			if(pPreset->m_TeamChat)
				Add(Localize("Team chat"));
			Add(pPreset->m_Chat);
		}
		else if(Menu == qm_bind_menu::EMenu::ASSETS)
		{
			for(int Index = 0; Index < qm_wheel_presets::NUM_ASSETS; ++Index)
			{
				const std::string &ValueText = pPreset->m_aAssets[Index];
				Add(std::string(Localize(qm_wheel_presets::AssetCategoryName(Index))) + ": " +
					(ValueText.empty() ? std::string(Localize("Default")) : ValueText));
			}
		}
		return Text;
	}
} // namespace qm_bind_menu_preview
