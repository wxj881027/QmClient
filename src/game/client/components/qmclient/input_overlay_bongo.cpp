#include "input_overlay.h"

#include <engine/shared/config.h>
#include <engine/storage.h>

#include <generated/client_data7.h>
#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <game/client/animstate.h>
#include <game/client/gameclient.h>
#include <game/client/render.h>
#include <game/client/ui.h>

namespace
{
	using namespace QmInputOverlay::Bongo;

	// 桌面和鼠标在同一张四倍分辨率的图集里。绘制全程使用原画坐标。
	constexpr vec2 ATLAS_SIZE(640, 336);
	constexpr vec2 DESK_ORIGIN(-28, 144);
	constexpr ColorRGBA KEY_PRESSED(0.224f, 0.91f, 0.941f, 1.0f);

	struct SCanvas
	{
		IGraphics &m_Graphics;
		vec2 m_Origin;
		float m_Scale;
		float m_Opacity;

		vec2 Project(vec2 Point) const { return m_Origin + (Point - TOP_LEFT) * m_Scale; }

		void Sprite(vec2 Source, vec2 Extent, vec2 Position) const
		{
			const vec2 UV = Source / ATLAS_SIZE;
			const vec2 End = (Source + Extent) / ATLAS_SIZE;
			m_Graphics.QuadsSetSubset(UV.x, UV.y, End.x, End.y);
			const vec2 TopLeft = Project(Position);
			const IGraphics::CQuadItem Quad(TopLeft.x, TopLeft.y, Extent.x * m_Scale, Extent.y * m_Scale);
			m_Graphics.QuadsDrawTL(&Quad, 1);
		}

		void DrawDesk(IGraphics::CTextureHandle Texture, const CBongoAnimation &Anim) const
		{
			m_Graphics.TextureSet(Texture);
			m_Graphics.QuadsBegin();
			m_Graphics.SetColor(ui_token::color::NEUTRAL_WHITE.WithAlpha(m_Opacity));
			Sprite(vec2(0, 0), vec2(640, 232), DESK_ORIGIN);

			// 重新采样键面并乘色，保留字形和透视，不会盖掉按下的键名。
			m_Graphics.SetColor(KEY_PRESSED.WithAlpha(m_Opacity));
			for(size_t i = 0; i < std::size(s_aKeycaps); ++i)
			{
				if(!Anim.KeyVisible(i))
					continue;
				const SKeycap &Cap = s_aKeycaps[i];
				const vec2 Center = Cap.Center();
				std::array<vec2, 4> aUV;
				std::array<vec2, 4> aScreen;
				for(size_t j = 0; j < aUV.size(); ++j)
				{
					const vec2 Corner = Center + (Cap.m_aCorners[j] - Center) * vec2(0.91f, 0.84f);
					aUV[j] = (Corner - DESK_ORIGIN) / ATLAS_SIZE;
					aScreen[j] = Project(Corner);
				}
				m_Graphics.QuadsSetSubsetFree(aUV[0].x, aUV[0].y, aUV[1].x, aUV[1].y, aUV[2].x, aUV[2].y, aUV[3].x, aUV[3].y);
				const IGraphics::CFreeformItem Quad(aScreen[0], aScreen[1], aScreen[2], aScreen[3]);
				m_Graphics.QuadsDrawFreeform(&Quad, 1);
			}

			m_Graphics.SetColor(ui_token::color::NEUTRAL_WHITE.WithAlpha(m_Opacity));
			const int Mask = (Anim.ButtonVisible(0) ? 1 : 0) | (Anim.ButtonVisible(1) ? 2 : 0);
			Sprite(vec2(96 * Mask, 240), vec2(96, 96), Anim.Mouse() - vec2(48, 48));
			for(size_t i = 2; i < std::size(s_aMouseButtons); ++i)
			{
				if(Anim.ButtonVisible(i) || (i == 2 && Anim.WheelVisible()))
					Sprite(vec2(422, 278), vec2(20, 20), Anim.Mouse() + s_aMouseButtons[i].m_Offset - vec2(10, 10));
			}
			m_Graphics.QuadsEnd();
		}

		void DrawHand(const CTeeRenderInfo &Info, vec2 Position, float Diameter, float Angle, bool Mirror, bool Pressed) const
		{
			const auto &Sixup = Info.m_aSixup[g_Config.m_ClDummy];
			const auto &Skin = Info.m_CustomColoredSkin ? Info.m_ColorableRenderSkin : Info.m_OriginalRenderSkin;
			const auto Hands7 = Sixup.PartTexture(protocol7::SKINPART_HANDS);
			const bool UseSixup = CTeeRenderInfo::IsLiveDrawableTexture(&m_Graphics, Hands7);
			const ColorRGBA Color = UseSixup ? Sixup.m_aColors[protocol7::SKINPART_HANDS] : Info.m_ColorBody;
			const auto &Hand = Info.m_SkinMetrics.m_Hand;
			if(!UseSixup && (Hand.m_Diameter <= 0 || !CTeeRenderInfo::IsLiveDrawableTexture(&m_Graphics, Skin.m_Hands)))
			{
				// 允许皮肤不提供手部图案，仍然保留落键反馈。
				const vec2 Center = Project(Position);
				m_Graphics.TextureClear();
				m_Graphics.QuadsBegin();
				m_Graphics.SetColor(ui_token::color::NEUTRAL_BLACK.WithAlpha(m_Opacity));
				m_Graphics.DrawCircle(Center.x, Center.y, Diameter * m_Scale * 0.5f, 32);
				m_Graphics.SetColor(Color.WithAlpha(m_Opacity));
				m_Graphics.DrawCircle(Center.x, Center.y, Diameter * m_Scale * 0.42f, 32);
				m_Graphics.QuadsEnd();
				return;
			}
			const float Fraction = UseSixup ? 0.65f : Hand.m_Diameter;
			const float Size = std::min(180.0f, Diameter / Fraction) * m_Scale;
			const bool Squash = Pressed && g_Config.m_QmUiMotionLevel == 2;
			const vec2 Extent = Squash ? vec2(Size * 1.1f, Size * 0.9f) : vec2(Size, Size);
			vec2 Offset = UseSixup ? vec2(0, 0) : Hand.m_CenterOffset * Extent;
			if(Mirror)
				Offset.x = -Offset.x;
			const vec2 Center = Project(Position) - rotate(Offset, Angle * 180.0f / pi);
			for(bool Outline : {true, false})
			{
				const auto Texture = UseSixup ? Hands7 : (Outline ? Skin.m_HandsOutline : Skin.m_Hands);
				if(!CTeeRenderInfo::IsLiveDrawableTexture(&m_Graphics, Texture))
					continue;

				m_Graphics.TextureSet(Texture);
				m_Graphics.QuadsBegin();
				m_Graphics.SetColor(Color.WithAlpha(m_Opacity));
				m_Graphics.QuadsSetRotation(Angle);
				if(UseSixup)
					m_Graphics.SelectSprite7(Outline ? client_data7::SPRITE_TEE_HAND_OUTLINE : client_data7::SPRITE_TEE_HAND, Mirror ? IGraphics::SPRITE_FLAG_FLIP_X : 0);
				else if(Mirror)
					m_Graphics.QuadsSetSubset(1, 0, 0, 1);
				IGraphics::CQuadItem Quad(Center.x, Center.y, Extent.x, Extent.y);
				m_Graphics.QuadsDraw(&Quad, 1);
				m_Graphics.QuadsEnd();
			}
			m_Graphics.QuadsSetRotation(0.0f);
		}

		void DrawBody(CRenderTools &Tools, CTeeRenderInfo &Info, const CBongoAnimation &Anim, int Emote) const
		{
			const auto &Body = Info.m_SkinMetrics.m_Body;
			const bool Sixup = CTeeRenderInfo::IsLiveDrawableTexture(&m_Graphics, Info.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY));
			// 以皮肤有效区域对齐桌沿，带耳朵的皮肤保留顶部空间。
			const float Width = Sixup ? 0.66f : std::max(0.1f, Body.WidthNormalized());
			const float Height = Sixup ? 0.66f : std::max(0.1f, Body.HeightNormalized());
			const float Top = Sixup ? 0.17f : Body.OffsetYNormalized();
			const float Diameter = std::min({398.0f, 328.0f / Width, 256.0f / Height});
			const float BaseSize = Diameter / (!Sixup && g_Config.m_ClFatSkins ? 1.3f : 1.0f);
			const CAnimState *pIdle = CAnimState::GetIdle();
			const float CenterY = std::max(136.0f, 10.0f + (0.5f - Top) * Diameter) - pIdle->GetBody()->m_Y * BaseSize / 64.0f;
			const bool Full = g_Config.m_QmUiMotionLevel == 2;
			const bool Typing = Anim.m_KeyboardIndex >= 0;
			const bool Clicking = Anim.m_ButtonIndex >= 0;
			const float Lean = Full ? (Anim.KeyboardHand().x - HAND_REST.x) * 0.06f + Anim.Gaze().x * 5.0f - (Clicking ? 9.0f : 0.0f) : 0.0f;
			const float Bob = Full ? Anim.Bob() + (Typing ? 5.0f : 0.0f) : 0.0f;
			Info.m_Size = BaseSize * m_Scale;
			Info.m_TeeRenderFlags = (Info.m_TeeRenderFlags & ~TEE_PREVIEW_LAYER_ALL) | TEE_PREVIEW_LAYER_BODY_OUTLINE | TEE_PREVIEW_LAYER_BODY | TEE_PREVIEW_LAYER_EYES;
			// 右眼由左眼镜像绘制，套用桌沿的旋转会让两眼反向倾斜。头部只跟随手部平移。
			Tools.RenderTee(pIdle, &Info, Emote, FaceDirection(Anim.Gaze()), Project(vec2(315 + Lean, CenterY + Bob)), m_Opacity);
		}
	};
}

bool CInputOverlay::RenderBongo()
{
	using namespace QmInputOverlay::Bongo;
	// 只在启用后建立图集。缺图时沿用原按键显示，避免每帧重新读取。
	if(m_BongoTexture && CTeeRenderInfo::IsDrawableTexture(m_BongoTexture->Handle()) && !Graphics()->IsTextureHandleAllocated(m_BongoTexture->Handle()))
		m_BongoTexture.reset();
	if(!m_BongoTexture)
	{
		const auto Texture = Graphics()->LoadTexture("input overlay-Bongo/desk.png", IStorage::TYPE_ALL);
		m_BongoTexture.emplace().Take(*Graphics(), Texture);
	}
	if(!CTeeRenderInfo::IsLiveDrawableTexture(Graphics(), m_BongoTexture->Handle()))
	{
		m_Bongo.reset();
		return false;
	}

	if(!m_Bongo)
		m_Bongo.emplace();
	UpdateBongoInput();
	const auto &Anim = *m_Bongo;

	// 每帧借用当前角色已解析的皮肤，切身、换肤、着色都随客户端更新。
	int Id = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		Id = GameClient()->m_Snap.m_LocalClientId;
		if(Id < 0 && GameClient()->m_Snap.m_SpecInfo.m_Active)
			Id = GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;
	}
	CTeeRenderInfo Info;
	int Emote = EMOTE_NORMAL;
	if(Id >= 0 && Id < MAX_CLIENTS && GameClient()->m_aClients[Id].m_Active)
	{
		const auto &Player = GameClient()->m_aClients[Id];
		Info = Player.m_RenderInfo;
		// 跟随当前角色的表情和本地眨眼。死亡或观战时不沿用上一帧的表情。
		if(GameClient()->m_Snap.m_aCharacters[Id].m_Active || GameClient()->m_FastPractice.ResolvePracticeCharacter(Id) != nullptr)
			Emote = GameClient()->m_Emoticon.ShouldRenderLocalBlink(Id) ? EMOTE_BLINK : Player.m_RenderCur.m_Emote;
	}
	else
		Info.Apply(GameClient()->m_Skins.Find("default"));

	const CUIRect Screen = *Ui()->Screen();
	Graphics()->MapScreen(Screen.x, Screen.y, Screen.x + Screen.w, Screen.y + Screen.h);
	const CUIRect Rect = Layout(Screen, g_Config.m_QmInputOverlayPosX, g_Config.m_QmInputOverlayPosY, g_Config.m_QmInputOverlayBongoScale);
	auto &Editor = GameClient()->m_HudEditor;
	const auto Scope = Editor.BeginTransform(EHudEditorElement::BongoTee, Rect);
	const SCanvas Canvas{*Graphics(), Rect.TopLeft(), Rect.w / DESIGN_SIZE.x, g_Config.m_QmInputOverlayOpacity / 100.0f};
	Canvas.DrawBody(*RenderTools(), Info, Anim, Emote);
	Canvas.DrawDesk(m_BongoTexture->Handle(), Anim);
	const bool Typing = Anim.m_KeyboardIndex >= 0;
	Canvas.DrawHand(Info, Anim.KeyboardHand(), Typing ? 36.0f : 64.0f, 0.2f, false, Typing);
	Canvas.DrawHand(Info, Anim.MouseHand(), 56.0f, -0.25f + Anim.Gaze().x * 0.12f, true, Anim.m_ButtonIndex >= 0);
	Graphics()->TextureClear();
	Graphics()->SetColor(ui_token::color::NEUTRAL_WHITE);

	if(g_Config.m_QmInputOverlayKeyCounts && Client()->State() == IClient::STATE_ONLINE)
	{
		// 只在有计数的键上显示数字，给未使用的键帽留出字形。
		auto Count = [&](int Key, vec2 Point, float Width) {
			if(m_KeyCounts.Count(Key) == 0)
				return;
			const vec2 TopLeft = Canvas.Project(Point - vec2(Width * 0.5f, 20));
			RenderKeyCount(Key, {TopLeft.x, TopLeft.y, Width * Canvas.m_Scale, 28 * Canvas.m_Scale}, Canvas.m_Opacity);
		};
		for(const auto &Cap : s_aKeycaps)
			Count(Cap.m_Key, Cap.Center(), Cap.m_aCorners[1].x - Cap.m_aCorners[0].x);
		for(const auto &Button : s_aMouseButtons)
			Count(Button.m_Key, Anim.Mouse() + Button.m_Offset, 20);
	}
	Editor.UpdateVisibleRect(EHudEditorElement::BongoTee, Rect);
	Editor.EndTransform(Scope);
	return true;
}
