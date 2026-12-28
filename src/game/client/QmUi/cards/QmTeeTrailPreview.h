#ifndef GAME_CLIENT_QMUI_CARDS_QMTEETRAILPREVIEW_H
#define GAME_CLIENT_QMUI_CARDS_QMTEETRAILPREVIEW_H

#include <base/color.h>
#include <base/math.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/animstate.h>
#include <game/client/components/qmclient/tee_hue_cycle.h>
#include <game/client/components/qmclient/tee_trail_render.h>
#include <game/client/components/qmclient/tee_trail_styles.h>
#include <game/client/components/skins.h>
#include <game/client/components/tclient/qm_tee_trail.h>
#include <game/client/components/tclient/rainbow.h>
#include <game/client/components/tclient/trails.h>
#include <game/client/gameclient.h>
#include <game/client/render.h>
#include <game/client/ui.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <vector>

namespace qm_card_catalog
{
	namespace tee_trail_preview_detail
	{
		// 预览按真实游戏单位运行，路径是匀速贴地水平往返跑：
		// 不再在两端减速停顿，双脚按实际位移连续播放，拖尾长度也不会忽长忽短。
		constexpr float PREVIEW_TEE_SIZE = 64.0f;
		constexpr float PREVIEW_TEE_HALF = PREVIEW_TEE_SIZE * 0.5f;
		constexpr float PREVIEW_EDGE_MARGIN = 18.0f;
		constexpr float PREVIEW_MAX_SPEED = 10.0f; // 世界单位 / tick，与局内全速奔跑一致
		constexpr float PREVIEW_ACCEL = 2.0f; // 对应 ground_control_accel 100 / 50
		constexpr int PREVIEW_SEED = 17; // 对应本地 ClientId = 0：0 * 131 + 17

		struct SPreviewMotion
		{
			float m_PosX = 0.0f;
			float m_VelX = 0.0f;
			int m_Dir = 1;
			double m_LastTick = -1.0;
		};

		struct SPreviewState
		{
			qm_tee_trail::CTrailState m_TrailState;
			std::vector<CTrailPart> m_vTrail;
			std::vector<qm_tee_trail::SQuad> m_vQuads;
			material::CSolidMesh m_Mesh;
			qm_tee_trail::CPixelNoiseCache m_PixelNoiseCache;
			SPreviewMotion m_Motion;
			int m_LastStyle = -1;
			int m_LastLength = -1;
			float m_LastTrackHalf = -1.0f;
		};

		struct SLoopSample
		{
			vec2 m_Pos;
			vec2 m_Dir;
			float m_Speed;
			float m_VelX;
		};

		// 局内地面加减速：贴地水平往返，到端点提前按制动距离反向输入，
		// 速度经 2 单位/tick² 的加速度降到 0 再反向加速，拖尾长度随实时速度变化。
		inline SLoopSample AdvanceGroundRun(SPreviewMotion &Motion, const float TrackHalf, const double TickTime)
		{
			const float Half = std::max(1.0f, TrackHalf);
			const double Delta = TickTime - Motion.m_LastTick;
			if(Motion.m_LastTick < 0.0 || !std::isfinite(TickTime) || Delta < 0.0 || Delta > 12.5)
			{
				Motion.m_PosX = 0.0f;
				Motion.m_VelX = 0.0f;
				Motion.m_Dir = 1;
				Motion.m_LastTick = TickTime;
			}
			else
			{
				double Remaining = Delta;
				while(Remaining > 1e-6)
				{
					const float Dt = static_cast<float>(std::min(Remaining, 0.5));
					const float StopDistance = Motion.m_VelX * Motion.m_VelX / (2.0f * PREVIEW_ACCEL);
					if(Motion.m_Dir > 0 && Motion.m_VelX > 0.0f && Motion.m_PosX + StopDistance >= Half - 1.0f)
						Motion.m_Dir = -1;
					else if(Motion.m_Dir < 0 && Motion.m_VelX < 0.0f && Motion.m_PosX - StopDistance <= -Half + 1.0f)
						Motion.m_Dir = 1;
					const float Accel = Motion.m_Dir > 0 ? PREVIEW_ACCEL : -PREVIEW_ACCEL;
					const float NextVel = std::clamp(Motion.m_VelX + Accel * Dt, -PREVIEW_MAX_SPEED, PREVIEW_MAX_SPEED);
					Motion.m_PosX = std::clamp(Motion.m_PosX + 0.5f * (Motion.m_VelX + NextVel) * Dt, -Half, Half);
					Motion.m_VelX = NextVel;
					Remaining -= Dt;
				}
				Motion.m_LastTick = TickTime;
			}
			return {vec2(Motion.m_PosX, 0.0f), vec2(static_cast<float>(Motion.m_Dir), 0.0f), std::abs(Motion.m_VelX), Motion.m_VelX};
		}

		// 与 trails.cpp 的配色分支保持一致；本地 ClientId 固定为 0。
		inline ColorRGBA ResolveTrailColor(const CTrailPart &Part, const CTeeRenderInfo &TeeInfo)
		{
			switch(g_Config.m_QmTeeTrailColorMode)
			{
			case CTrails::COLORMODE_TEE:
				return TeeInfo.m_CustomColoredSkin ? TeeInfo.m_ColorBody : TeeInfo.m_BloodColor;
			case CTrails::COLORMODE_RAINBOW:
				return color_cast<ColorRGBA>(ColorHSLA(float(std::fmod(Part.m_Time / (std::max(5, g_Config.m_QmTeeTrailLength) * 2.0), 1.0)), 1.0f, 0.5f));
			case CTrails::COLORMODE_SPEED:
				return color_cast<ColorRGBA>(ColorHSLA(0.66f * (1.0f - std::clamp(Part.m_Speed / 30.0f, 0.0f, 1.0f)), 1.0f, 0.55f));
			case CTrails::COLORMODE_RANDOM:
			{
				const unsigned Seed = unsigned(Part.m_Tick) * 0x119de1f3u;
				return color_cast<ColorRGBA>(ColorHSLA((Seed & 0xffff) / 65535.0f, 1.0f, 0.55f));
			}
			default:
				return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmTeeTrailColor));
			}
		}
	} // namespace tee_trail_preview_detail

	inline void RenderTeeTrailPreview(CGameClient *pGameClient, CUi *pUi, const CUIRect &Rect, const SSettingsContentMetrics &Metrics)
	{
		if(pGameClient == nullptr || pUi == nullptr || pUi->DrawingSuppressed())
			return;
		if(!(Rect.w > 0.0f) || !(Rect.h > 0.0f) || !std::isfinite(Rect.x) || !std::isfinite(Rect.y) ||
			!std::isfinite(Rect.w) || !std::isfinite(Rect.h))
			return;
		IGraphics *pGraphics = pGameClient->Graphics();
		CRenderTools *pRenderTools = pGameClient->RenderTools();
		if(pGraphics == nullptr || pRenderTools == nullptr)
			return;

		const float UiScale = std::isfinite(Metrics.m_UiScale) ? std::clamp(Metrics.m_UiScale, 0.75f, 1.5f) : 1.0f;
		const float Padding = std::min(6.0f * UiScale, std::min(Rect.w, Rect.h) * 0.08f);
		const float AvailW = Rect.w - 2.0f * Padding;
		const float AvailH = Rect.h - 2.0f * Padding;
		if(!(AvailW > 0.0f) || !(AvailH > 0.0f))
			return;

		const float VerticalHalf = tee_trail_preview_detail::PREVIEW_TEE_HALF + tee_trail_preview_detail::PREVIEW_EDGE_MARGIN;
		const float ViewScale = std::clamp(AvailH / (2.0f * VerticalHalf + 40.0f), 0.35f, 1.25f);
		const float TrackHalf = std::max(64.0f, AvailW * 0.5f / ViewScale - VerticalHalf);
		if(!(ViewScale > 0.0f) || !std::isfinite(ViewScale))
			return;

		const int64_t NowNanoseconds = time_get_nanoseconds().count();
		const double NowSeconds = double(NowNanoseconds) / 1000000000.0;
		if(!std::isfinite(NowSeconds))
			return;
		const double TickTime = NowSeconds * double(SERVER_TICK_SPEED);
		// 预览无条件是设置演示：即使游戏内总开关尚未打开，也按当前样式/宽度/透明度实时渲染，
		// 让玩家在开关前就能看到真实效果；样式或长度变化时重置历史。
		static tee_trail_preview_detail::SPreviewState s_PreviewState;
		if(s_PreviewState.m_LastTrackHalf != TrackHalf)
		{
			s_PreviewState.m_Motion = {};
			s_PreviewState.m_TrailState.Reset();
			s_PreviewState.m_LastTrackHalf = TrackHalf;
			s_PreviewState.m_LastStyle = -1;
			s_PreviewState.m_LastLength = -1;
		}
		const tee_trail_preview_detail::SLoopSample Sample = tee_trail_preview_detail::AdvanceGroundRun(s_PreviewState.m_Motion, TrackHalf, TickTime);
		const vec2 RectCenter(Rect.x + Rect.w * 0.5f, Rect.y + Rect.h * 0.5f);
		const int Style = qm_tee_trail::ResolveStyle(g_Config.m_QmTeeTrailStyle);
		const int Length = g_Config.m_QmTeeTrailLength;
		if(s_PreviewState.m_LastStyle != Style || s_PreviewState.m_LastLength != Length)
		{
			s_PreviewState.m_TrailState.Reset();
			s_PreviewState.m_LastStyle = Style;
			s_PreviewState.m_LastLength = Length;
		}

		// 当前本地 Tee 外观：皮肤、自定义颜色、彩虹与色相循环按局内规则叠加。
		CTeeRenderInfo TeeInfo;
		bool HasTeeInfo = false;
		try
		{
			if(const CSkin *pSkin = pGameClient->m_Skins.FindUnprefixed(g_Config.m_ClPlayerSkin))
			{
				TeeInfo.Apply(pSkin);
				HasTeeInfo = true;
			}
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
		TeeInfo.m_Size = tee_trail_preview_detail::PREVIEW_TEE_SIZE * ViewScale;
		if(HasTeeInfo)
		{
			TeeInfo.ApplyColors(g_Config.m_ClPlayerUseCustomColor != 0, g_Config.m_ClPlayerColorBody, g_Config.m_ClPlayerColorFeet);
			const bool RainbowTee = g_Config.m_QmRainbowEnabled && g_Config.m_QmRainbowTees != 0;
			if(RainbowTee)
			{
				const ColorRGBA RainbowColor = pGameClient->m_Rainbow.m_RainbowColor;
				TeeInfo.m_CustomColoredSkin = true;
				TeeInfo.m_ColorBody = RainbowColor;
				TeeInfo.m_ColorFeet = RainbowColor;
				TeeInfo.m_BloodColor = RainbowColor;
			}
			SQmTeeHueCycleConfig HueConfig;
			HueConfig.m_Enabled = g_Config.m_QmCycleTeeHue != 0;
			HueConfig.m_PlayerUsesCustomColors = g_Config.m_ClPlayerUseCustomColor != 0;
			HueConfig.m_TClientRainbowTees = RainbowTee;
			HueConfig.m_SpeedDegreesPerSecond = g_Config.m_QmCycleTeeHueSpeed;
			HueConfig.m_TimeSeconds = NowSeconds;
			HueConfig.m_SixupIndex = 0;
			QmApplyTeeHueCycle(TeeInfo, HueConfig);
		}

		const float Alpha = std::clamp(g_Config.m_QmTeeTrailAlpha / 100.0f, 0.0f, 1.0f);
		const float PixelSize = std::clamp(1.0f / ViewScale, 0.025f, 8.0f);
		try
		{
			// RenderFrame 在准备阶段分配失败时丢弃整帧拖尾，下面的 Tee 仍继续绘制。
			qm_tee_trail::RenderFrame(s_PreviewState.m_Mesh, [&](material::CSolidMesh &Mesh) {
					auto &vFrame = s_PreviewState.m_vQuads;
					s_PreviewState.m_TrailState.Update(Sample.m_Pos, TickTime, Sample.m_Speed,
						qm_tee_trail::Lifetime(Style, Length, Sample.m_Speed), qm_tee_trail::EUpdateMode::NORMAL);
					s_PreviewState.m_TrailState.Export(s_PreviewState.m_vTrail);
					if(s_PreviewState.m_vTrail.size() < 2 || Alpha <= 0.0f)
						return;
					for(CTrailPart &Part : s_PreviewState.m_vTrail)
					{
						ColorRGBA Color = tee_trail_preview_detail::ResolveTrailColor(Part, TeeInfo);
						Color.a = Alpha;
						Part.m_Col = Color;
					}
					qm_tee_trail::BuildEffect(s_PreviewState.m_vTrail, Style, g_Config.m_QmTeeTrailStyleColors != 0, TickTime,
						static_cast<float>(g_Config.m_QmTeeTrailWidth), tee_trail_preview_detail::PREVIEW_SEED, vFrame, PixelSize,
						g_Config.m_QmTeeTrailTaper != 0, g_Config.m_QmTeeTrailFade != 0, &s_PreviewState.m_PixelNoiseCache);
					// 世界坐标统一缩放平移到预览框内，保持 Tee/拖尾/速度比例一致。
					for(qm_tee_trail::SQuad &Quad : vFrame)
						for(vec2 &Pos : Quad.m_aPos)
							Pos = RectCenter + Pos * ViewScale;
					vec2 Min, Max;
					pGraphics->GetScreen(&Min.x, &Min.y, &Max.x, &Max.y);
					qm_tee_trail::AppendVisible(Mesh, vFrame, Min, Max); }, [&](const material::CSolidMesh &Mesh) {
					if(Mesh.Size() != 0)
						Mesh.Draw(*pGraphics); });
		}
		catch(const std::bad_alloc &)
		{
			s_PreviewState.m_Mesh.clear();
		}
		catch(const std::length_error &)
		{
			s_PreviewState.m_Mesh.clear();
		}

		// Tee 始终画在拖尾之上，遮挡拖尾头部，和局内绘制顺序一致。
		if(HasTeeInfo)
		{
			const vec2 TeePos = RectCenter + Sample.m_Pos * ViewScale;
			struct SLocalTeeRenderGuard
			{
				CRenderTools *m_pRenderTools;
				bool m_Previous;
				SLocalTeeRenderGuard(CRenderTools *pRenderTools, bool Previous) :
					m_pRenderTools(pRenderTools), m_Previous(Previous) {}
				~SLocalTeeRenderGuard() { m_pRenderTools->m_LocalTeeRender = m_Previous; }
			};
			const SLocalTeeRenderGuard Guard(pRenderTools, pRenderTools->m_LocalTeeRender);
			pRenderTools->m_LocalTeeRender = true;
			try
			{
				// 用真实的奔跑/行走/待机动画状态驱动双脚；反向制动时保持基础姿态，
				// 与局内 WantOtherDir 的急停表现一致。
				CAnimState TeeState;
				TeeState.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.0f);
				const auto Phase = [](const float Position, const float Period) {
					float Value = std::fmod(Position, Period) / Period;
					if(Value < 0.0f)
						Value += 1.0f;
					return Value;
				};
				if(std::abs(Sample.m_VelX) < 0.5f)
				{
					TeeState.Add(&g_pData->m_aAnimations[ANIM_IDLE], 0.0f, 1.0f);
				}
				else if(Sample.m_VelX * Sample.m_Dir.x > 0.0f)
				{
					const bool Right = Sample.m_Dir.x > 0.0f;
					if(std::abs(Sample.m_VelX) >= 5.0f)
						TeeState.Add(Right ? &g_pData->m_aAnimations[ANIM_RUN_RIGHT] : &g_pData->m_aAnimations[ANIM_RUN_LEFT], Phase(Sample.m_Pos.x, 200.0f), 1.0f);
					else
						TeeState.Add(&g_pData->m_aAnimations[ANIM_WALK], Phase(Sample.m_Pos.x, 100.0f), 1.0f);
				}
				pGraphics->BlendNormal();
				pRenderTools->RenderTee(&TeeState, &TeeInfo, EMOTE_NORMAL, Sample.m_Dir, TeePos, 1.0f);
			}
			catch(const std::bad_alloc &)
			{
			}
			catch(const std::length_error &)
			{
			}
		}
	}
} // namespace qm_card_catalog

#endif
