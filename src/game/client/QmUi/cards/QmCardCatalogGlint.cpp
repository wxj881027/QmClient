#include <engine/shared/config.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/cursor_rotation.h>
#include <game/client/gameclient.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>

namespace
{
	float ReferenceWorldSize(qm_glint::ETarget Target)
	{
		using namespace qm_glint;
		if(Target <= NINJA)
			return (float)g_pData->m_Weapons.m_aId[Target].m_VisualSize;
		switch(Target)
		{
		case SLASH: return 160.0f;
		case PARTICLES: return length(vec2(24.0f, 24.0f));
		case EXTRAS: return length(vec2(20.0f, 20.0f));
		case CURSOR: return length(vec2(24.0f, 24.0f));
		case CROSSHAIR: return 64.0f * 0.36f;
		case HOOK: return length(vec2(24.0f, 16.0f));
		default: return 1.0f;
		}
	}

	void PreviewGlint(CGameClient &Client, qm_glint::ETarget Target, const CUIRect &Rect, float Alpha, float Time)
	{
		using namespace qm_glint;
		IGraphics &Graphics = *Client.Graphics();
		const SStyle Settings = Style(g_Config, Target);
		int Variant = 0;
		IGraphics::CTextureHandle Texture;
		const CDataSprite *pSprite = nullptr;
		switch(Target)
		{
		case HOOK:
		{
			const float Scale = std::min(Rect.w / 184.0f, Rect.h / 82.0f);
			const vec2 Center = Rect.Center();
			const float Phase = std::sin(Time * 3);
			const float Angle = -0.15f + Phase * 0.18f;
			const float Travel = ReferenceTrailDistance(length(vec2(24, 16) * Scale), length(vec2(24, 16)), Settings.m_Exposure);
			const float Rotation = std::cos(Time * 3) * 3.0f * 0.18f * Settings.m_Exposure * 0.001f;
			for(int i = 5; i >= 0; --i)
			{
				const vec2 Offset = direction(Angle) * ((2.5f - i) * 24 * Scale);
				const auto Part = i ? Client.m_GameSkin.m_SpriteHookChain : Client.m_GameSkin.m_SpriteHookHead;
				const SPose Pose{Center + Offset + vec2(0, Phase * Scale * 9), vec2(24, 16) * Scale, Angle, Alpha};
				const STrail Trail = STrail{vec2(0, std::cos(Time * 3) * Travel), Rotation}.AtOffset(Offset);
				Client.m_Glint.Blur(Graphics, Target, i ? 1 : 0, Part, Pose, Trail, ui_token::color::NEUTRAL_WHITE);
				Client.m_Glint.Draw(Graphics, Target, i ? 1 : 0, Pose, Time, true);
				Graphics.TextureSet(Part);
				Graphics.QuadsBegin();
				Graphics.SetColor(ui_token::color::NEUTRAL_WHITE.WithAlpha(Alpha));
				Graphics.QuadsSetRotation(Angle);
				IGraphics::CQuadItem Quad(Pose.m_Center.x, Pose.m_Center.y, Pose.m_Size.x, Pose.m_Size.y);
				Graphics.QuadsDraw(&Quad, 1);
				Graphics.QuadsEnd();
			}
			Graphics.QuadsSetRotation(0);
			Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
			return;
		}
		case SLASH:
			Variant = (int)(Time * 4) % 3;
			Texture = Client.m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[Variant];
			pSprite = g_pData->m_Weapons.m_aId[WEAPON_NINJA].m_aSpriteMuzzles[Variant];
			break;
		case PARTICLES:
			Variant = SPRITE_PART_SPLAT01 - SPRITE_PART_SLICE;
			Texture = Client.m_ParticlesSkin.m_aSpriteParticles[Variant];
			break;
		case EXTRAS:
			Texture = Client.m_ExtrasSkin.m_SpriteParticleSnowflake;
			break;
		case CURSOR:
			Texture = g_pData->m_aImages[IMAGE_CURSOR].m_Id;
			break;
		case CROSSHAIR:
			Variant = WEAPON_GUN;
			Texture = Client.m_GameSkin.m_aSpriteWeaponCursors[Variant];
			pSprite = g_pData->m_Weapons.m_aId[Variant].m_pSpriteCursor;
			break;
		default:
			Texture = Client.m_GameSkin.m_aSpriteWeapons[Target];
			pSprite = g_pData->m_Weapons.m_aId[Target].m_pSpriteBody;
			break;
		}
		if(!Texture.IsValid() || Texture.IsNullTexture())
			return;
		const bool Pointer = Target == CURSOR || Target == CROSSHAIR;
		vec2 Scale(1, 1);
		if(pSprite)
			Graphics.GetSpriteScale(pSprite, Scale.x, Scale.y);
		const float Size = std::min(Rect.w, Rect.h) * (Target <= SLASH ? 0.92f : 0.46f);
		SPose Pose{Rect.Center(), Scale * Size, Target <= NINJA ? -0.24f : 0.0f, Alpha};
		bool Hollow = false;
		if(Settings.Blur())
			Pose.m_Center.x += std::sin(Time * 3) * Rect.w * 0.23f;
		if(Pointer)
		{
			if(Target == CROSSHAIR)
				Pose.m_Angle = QmCursorRotationRadians(g_Config.m_QmCursorRotation, Time);
			Client.m_Glint.Pointer(Graphics, Target, Variant, Texture, Pose, Time, true);
		}
		else
		{
			const float Travel = ReferenceTrailDistance(length(Pose.m_Size), ReferenceWorldSize(Target), Settings.m_Exposure);
			const STrail Trail{vec2(std::cos(Time * 3) * Travel, 0), 0};
			Hollow = Client.m_Glint.DrawPreview(Graphics, Target, Variant, Texture, Pose, Time, ui_token::color::NEUTRAL_WHITE, Trail);
		}
		if(!Hollow)
		{
			Graphics.TextureSet(Texture);
			Graphics.QuadsBegin();
			Graphics.QuadsSetRotation(Pose.m_Angle);
			Graphics.SetColor(ui_token::color::NEUTRAL_WHITE.WithAlpha(Alpha));
			IGraphics::CQuadItem Quad(Pose.m_Center.x, Pose.m_Center.y, Pose.m_Size.x, Pose.m_Size.y);
			Graphics.QuadsDraw(&Quad, 1);
			Graphics.QuadsSetRotation(0);
			Graphics.QuadsEnd();
		}
		Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
	}
}

void CMenus::RenderSettingsGlint(CUIRect &Content, const SSettingsContentMetrics &Metrics, bool ReadOnly)
{
	using namespace qm_glint;
	CSettingsContentLayoutFlow Flow(Content);
	const float Height = Metrics.m_LineHeight;
	const float Gap = ui_token::settings::RowGap(Metrics.m_LineSpacing);
	const bool CanCommit = Flow.Input() && !ReadOnly && !Ui()->RenderOnly();
	const bool Prewarm = Ui()->MeasurementOnly() || m_MenuTextPlanCollecting || (ReadOnly && !Ui()->BackgroundRender());
	CUIRect Row, Label, Control;

	struct SChoice
	{
		CUi::SDropDownState m_State;
		CScrollRegion m_Scroll;
	};
	static SChoice s_aChoices[6];
	static int s_Target = HAMMER;
	static CButtonContainer s_aaColorIds[NUM_TARGETS][2];
	auto Choice = [&](int Slot, const char *pId, const char *pName, int &Value, const auto &Names) {
		if(!Flow.Control(pId, Height, Row, Gap))
			return;
		auto &ChoiceState = s_aChoices[Slot];
		ChoiceState.m_State.m_SelectionPopupContext.m_pScrollRegion = &ChoiceState.m_Scroll;
		SplitSettingsControlRow(Row, Metrics, &Label, &Control);
		Ui()->DoLabel(&Label, pName, Metrics.m_BodySize, TEXTALIGN_ML);
		const int Selected = DoSettingsDropDown(&Control, Value, Names, std::size(Names), ChoiceState.m_State, {}, Slot == 0 || Slot == 5 ? nullptr : &Value, nullptr, &Row);
		if(CanCommit && Selected >= 0 && Selected < (int)std::size(Names))
			Value = Selected;
	};
	auto Toggle = [&](const char *pId, const char *pName, int &Value) {
		if(!Flow.Control(pId, Height, Row, Gap))
			return;
		SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = Value != 0;
		Spec.m_pFlipValue = &Value;
		Spec.m_pConfigValue = &Value;
		Spec.m_pOverrideValue = &Value;
		Spec.m_ProcessInput = CanCommit;
		DoSettingsFlowToggleRect(Row, SETTINGS_TEE, -1, -1, &Value, pId, pName, Spec);
	};
	auto Slider = [&](const char *pId, const char *pName, int &Value, int Min, int Max, const char *pUnit = "%") {
		if(!Flow.Control(pId, Height, Row, Gap))
			return;
		SplitSettingsControlRow(Row, Metrics, &Label, &Control);
		Ui()->DoLabel(&Label, pName, Metrics.m_BodySize, TEXTALIGN_ML);
		RenderQmSettingsSliderWithValueInput(&Value, Control, &Value, Min, Max, pUnit, Prewarm);
	};

	const char *apTargets[] = {Localize("Hammer"), Localize("Gun"), Localize("Shotgun"), Localize("Grenade"), Localize("Laser"), Localize("Ninja"),
		Localize("Ninja slash"), Localize("Particles"), Localize("Extras"), Localize("GUI cursor"), Localize("Crosshair"), Localize("Hook")};
	static_assert(std::size(apTargets) == NUM_TARGETS);
	Choice(0, "glint-target", Localize("Target"), s_Target, apTargets);
	const auto Target = (ETarget)s_Target;
	const SStyle Settings = Style(g_Config, Target);
	if(Flow.Control("glint-preview", 5 * Height, Row, Gap) && Flow.Drawing() && !Ui()->DrawingSuppressed() && !Prewarm)
	{
		const float Alpha = Ui()->ControlAlphaScale();
		DrawRoundedSurface(Ui(), Row, ui_token::color::PREVIEW_BACKDROP.WithMultipliedAlpha(Alpha),
			ui_token::color::BORDER_SUBTLE.WithMultipliedAlpha(Alpha), ui_token::radius::MENU, 1.0f);
		Ui()->ClipEnable(&Row);
		PreviewGlint(*GameClient(), Target, Row, Alpha, Client()->GlobalTime());
		Ui()->ClipDisable();
	}

	if(Target <= SLASH || Target == HOOK)
	{
		static CButtonContainer s_aScopeButtons[NUM_SCOPES];
		if(Flow.Control("glint-scope", Height, Row, Gap))
		{
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			Ui()->DoLabel(&Label, Localize("Application scope"), Metrics.m_BodySize, TEXTALIGN_ML);
			const char *apScopes[] = {Localize("Main tee"), Localize("Dummy"), Localize("Others"), Localize("All")};
			const int Scope = std::clamp(g_Config.m_QmGlintScope, 0, (int)NUM_SCOPES - 1);
			const int Next = DoSegmentedChoice(s_aScopeButtons, apScopes, std::size(apScopes), Scope, Control, ui_token::radius::PILL, nullptr, Metrics.m_BodySize, &g_Config.m_QmGlintScope);
			if(CanCommit && Next != Scope)
				g_Config.m_QmGlintScope = Next;
		}
	}

	Toggle("glint-enabled", Localize("Outline and glow"), Settings.m_Enabled);
	Toggle("glint-blur", Localize("Motion blur"), Settings.m_Blur);
	if(Settings.m_pAdaptive)
		Toggle("glint-adaptive", Localize("Adaptive highlight"), *Settings.m_pAdaptive);

	const char *apPresets[] = {Localize("Custom"), Localize("Classic"), Localize("Soft"), Localize("Rainbow"), Localize("Texture palette")};
	const int Current = CurrentPreset(Settings);
	int Preset = Current;
	Choice(5, "glint-preset", Localize("Render preset"), Preset, apPresets);
	if(CanCommit && Preset != Current && Preset != CUSTOM)
		ApplyPreset(Settings, (EPreset)Preset);
	Slider("glint-strength", Localize("Effect strength"), Settings.m_Strength, 0, 100);

	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "deck:tee-glint", Metrics, &SectionReveal, Prewarm || Ui()->RenderOnly()))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

	if(Settings.Adaptive())
		Slider("glint-radius", Localize("Highlight radius"), *Settings.m_pRadius, 2, 64, "px");
	if(Settings.Blur())
		Slider("glint-exposure", Localize("Blur exposure"), Settings.m_Exposure, 1, 60, "ms");

	static CButtonContainer s_aTabs[3];
	static int s_Tab = 0;
	if(Flow.Control("glint-section", Height, Row, Gap))
	{
		const char *apTabs[] = {Localize("Color"), Localize("Outline"), Localize("Flow")};
		const int Next = DoSegmentedChoice(s_aTabs, apTabs, std::size(apTabs), s_Tab, Row, ui_token::radius::PILL, nullptr, Metrics.m_BodySize);
		if(CanCommit)
			s_Tab = Next;
	}
	if(s_Tab == 0)
	{
		const char *apModes[] = {Localize("Single color"), Localize("Two-color gradient"), Localize("Rainbow"), Localize("Texture palette")};
		Choice(1, "glint-mode", Localize("Color mode"), Settings.m_Mode, apModes);
		if(Settings.m_Mode <= 1 && Flow.Control("glint-primary", Height, Row, Gap))
			DoLine_ColorPicker(&s_aaColorIds[Target][0], Metrics, &Row, Localize("Primary color"), &Settings.m_Primary, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmGlintHammerPrimary)), false, nullptr, false, false);
		if(Settings.m_Mode == 1 && Flow.Control("glint-secondary", Height, Row, Gap))
			DoLine_ColorPicker(&s_aaColorIds[Target][1], Metrics, &Row, Localize("Secondary color"), &Settings.m_Secondary, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmGlintHammerSecondary)), false, nullptr, false, false);
		Slider("glint-alpha", Localize("Opacity"), Settings.m_Opacity, 0, 100);
	}
	else if(s_Tab == 1)
	{
		if(Settings.m_pHollow)
			Toggle("glint-hollow", Localize("Outline only"), *Settings.m_pHollow);
		const char *apShapes[] = {Localize("Round"), Localize("Square"), Localize("Beveled")};
		Choice(2, "glint-shape", Localize("Outline shape"), Settings.m_Shape, apShapes);
		Slider("glint-width", Localize("Outline width"), Settings.m_Width, 3, 100, "‰");
		Slider("glint-softness", Localize("Softness"), Settings.m_Softness, 0, 100);
		Slider("glint-bloom", Localize("Glow radius"), Settings.m_Bloom, 0, 35);
		Slider("glint-intensity", Localize("Glow intensity"), Settings.m_Intensity, 0, 200);
		const char *apQuality[] = {Localize("Low"), Localize("Medium"), Localize("High")};
		Choice(3, "glint-quality", Localize("Render quality"), Settings.m_Quality, apQuality);
	}
	else
	{
		const char *apFlows[] = {Localize("Static"), Localize("Linear"), Localize("Orbit")};
		Choice(4, "glint-flow", Localize("Flow"), Settings.m_Flow, apFlows);
		Slider("glint-speed", Localize("Animation speed"), Settings.m_Speed, -300, 300, "%/s");
		Slider("glint-angle", Localize("Direction"), Settings.m_Angle, 0, 360, "°");
	}
}
