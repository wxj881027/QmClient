#include "trails.h"

#include <base/math.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <generated/client_data.h>

#include <game/client/components/qmclient/tee_trail_render.h>
#include <game/client/gameclient.h>

#include <algorithm>

void CTrails::OnReset()
{
	m_Histories.Select({});
	m_pPixelNoiseCache.reset();
	m_Clock.Reset();
	std::vector<IGraphics::TSolidQuad>().swap(m_vSplitGlow);
	m_Frame = material::CSolidMesh{};
	std::vector<CTrailPart>().swap(m_vTrail);
	m_LastDummy = m_LastStyle = m_LastLength = -1;
}

void CTrails::OnNewSnapshot()
{
	// 以已创建的历史为准，开关在两帧间切换时仍要处理本次死亡。
	if(m_Histories.Tracked().Empty())
		return;
	const auto Deaths = GameClient()->SnapDeaths();
	const auto &Characters = GameClient()->Scene().Characters();
	for(int Id : m_Histories.Tracked())
		if(!Characters.Contains(Id) || Deaths[Id])
			m_Histories.Reset(Id);
}

void CTrails::UpdateHistories(int Style, double Time, bool DummyChanged)
{
	const auto &Scene = GameClient()->Scene();
	const auto Ghosts = GameClient()->PlayerGhostSettings();
	const int TickGap = std::max(1, Client()->GameTick(g_Config.m_ClDummy) - Client()->PrevGameTick(g_Config.m_ClDummy));
	const float ServerIntra = std::clamp(Client()->IntraGameTick(g_Config.m_ClDummy), 0.0f, 1.0f);
	const bool UnpredictedInFreeze = g_Config.m_QmUnpredOthersInFreeze && Client()->m_IsLocalFrozen;
	const int SourceFlags = (g_Config.m_QmRemoveAnti << 1) | (int(UnpredictedInFreeze) << 2) |
				(int(Ghosts.m_Swap) << 3) | (int(GameClient()->m_QmGores.IsFastInputActive()) << 4);
	for(int ClientId : m_Histories.Tracked())
	{
		auto &State = m_Histories.State(ClientId);
		const auto &Data = GameClient()->m_aClients[ClientId];
		const auto &Frame = Scene.Character(ClientId);
		const auto &Snapshot = GameClient()->m_Snap.m_aCharacters[ClientId];
		const float Intra = Frame.m_IsPredicted ? std::clamp(Scene.MotionIntra(ClientId), 0.0f, 1.0f) : ServerIntra;
		const float Speed = length(Scene.RenderVelocity(ClientId, Intra));
		const float MovementBudget = Frame.m_Cur.m_Weapon == WEAPON_NINJA ? std::max(Speed, float(g_pData->m_Weapons.m_Ninja.m_Velocity)) : Speed;
		// 与 UpdateRenderedCharacters 的 ghost 分支对齐，显隐变化也会切换位置来源。
		const bool SwappedGhostPosition = Frame.m_IsPredicted && !Frame.m_IsPredictedLocal && !UnpredictedInFreeze &&
						  Ghosts.m_ShowOthers && Ghosts.m_Swap && !(Data.m_FreezeEnd > 0 && g_Config.m_QmHideFrozenGhosts);
		// 松钩与冻结时连续跨过常规端点，时间偏移归零不代表玩家瞬移或切换了位置来源。
		const int Source = SourceFlags | int(Frame.m_IsPredicted) | (int(SwappedGhostPosition) << 5) | (int(g_Config.m_QmQpi != 0) << 6);
		const bool SourceChanged = m_aPositionSources[ClientId] != Source;
		m_aPositionSources[ClientId] = Source;
		// 拦截传送端点的插值窗口，否则远端 Tee 会在几帧内沿传送直线留下假轨迹。
		const float RenderJump = Scene.RenderTravel(ClientId);
		const auto [ServerJump, ServerSpeed] = Scene.ServerMotion(ClientId, Snapshot);
		const float ServerMovementBudget = Snapshot.m_Cur.m_Weapon == WEAPON_NINJA ? std::max(ServerSpeed, float(g_pData->m_Weapons.m_Ninja.m_Velocity)) : ServerSpeed;
		if(RenderJump > 48.0f + MovementBudget * (Frame.m_IsPredicted ? 1 : TickGap) * 2.5f || ServerJump > 48.0f + ServerMovementBudget * TickGap * 2.5f)
		{
			State.Reset();
			continue;
		}
		// 此组件位于 players 之前；只采样场景发布的最终位置一次，预测 ghost 不进入此入口。
		// Ninja 冲刺等移动的核心速度可能为零；通过已检查的端点位移补足视觉速度。
		const float VisualSpeed = std::max(Speed, RenderJump / (Frame.m_IsPredicted ? 1.0f : float(TickGap)));
		using EUpdateMode = qm_tee_trail::EUpdateMode;
		const auto UpdateMode = DummyChanged ? EUpdateMode::KEEP_HISTORY : SourceChanged ? EUpdateMode::RESET :
												   EUpdateMode::NORMAL;
		State.Update(Scene.Position(ClientId), Time, VisualSpeed, qm_tee_trail::Lifetime(Style, m_LastLength, VisualSpeed), UpdateMode);
	}
}

void CTrails::RenderTeeTrails()
{
	if(GameClient()->IsRenderingDummyMiniMap())
		return;
	if(!g_Config.m_QmTeeTrail)
	{
		if(m_LastStyle >= 0)
			OnReset();
		return;
	}
	const auto &Characters = GameClient()->Scene().Characters();
	const bool ShowOthers = g_Config.m_QmTeeTrailOthers && GameClient()->m_Camera.ZoomAllowed();
	if(!ShowOthers)
		m_Local.SelectLocal(Characters, GameClient()->m_aLocalIds[0], GameClient()->m_aLocalIds[1]);
	if(!m_Histories.Select(ShowOthers ? Characters : m_Local))
		return;

	const int Style = qm_tee_trail::ResolveStyle(g_Config.m_QmTeeTrailStyle);
	if(m_LastStyle != Style || m_LastLength != g_Config.m_QmTeeTrailLength)
	{
		for(int Id : m_Histories.Tracked())
			m_Histories.Reset(Id);
		m_Clock.Reset();
		m_LastDummy = -1;
		std::fill(std::begin(m_aPositionSources), std::end(m_aPositionSources), -1);
		if(Style != qm_tee_trail::STYLE_PIXEL)
			m_pPixelNoiseCache.reset();
	}
	const bool DummyChanged = m_LastDummy >= 0 && m_LastDummy != g_Config.m_ClDummy;
	m_LastDummy = g_Config.m_ClDummy;
	m_LastStyle = Style;
	m_LastLength = g_Config.m_QmTeeTrailLength;

	float X0, Y0, X1, Y1;
	Graphics()->GetScreen(&X0, &Y0, &X1, &Y1);
	const float PixelSize = std::max(0.025f, (X1 - X0) / std::max(1, Graphics()->ScreenWidth()));
	const float Margin = g_Config.m_QmTeeTrailWidth * 3.f + 360.f;
	const vec2 Min(X0 - Margin, Y0 - Margin);
	const vec2 Max(X1 + Margin, Y1 + Margin);
	// 两条连接的快照时钟有偏差；切换帧只计入真实帧间隔，Demo 仍跟随游戏时间。
	const double GameTime = double(Client()->PrevGameTick(g_Config.m_ClDummy)) + Client()->IntraGameTickSincePrev(g_Config.m_ClDummy);
	const double Time = m_Clock.Update(GameTime, double(Client()->RenderFrameTime()) * Client()->GameTickSpeed(), DummyChanged);
	const vec2 ClipMin(std::min(X0, X1) - PixelSize, std::min(Y0, Y1) - PixelSize);
	const vec2 ClipMax(std::max(X0, X1) + PixelSize, std::max(Y0, Y1) + PixelSize);
	qm_tee_trail::STrailPalette BasePalette;
	BasePalette.m_Length = m_LastLength;
	using EMode = qm_tee_trail::STrailPalette::EMode;
	switch(g_Config.m_QmTeeTrailColorMode)
	{
	case COLORMODE_RAINBOW: BasePalette.m_Mode = EMode::RAINBOW; break;
	case COLORMODE_SPEED: BasePalette.m_Mode = EMode::SPEED; break;
	case COLORMODE_RANDOM: BasePalette.m_Mode = EMode::RANDOM; break;
	case COLORMODE_TEE: break; // 按玩家取本帧皮肤颜色。
	default: BasePalette.m_Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmTeeTrailColor)); break;
	}
	const auto Prepare = [&](material::CSolidMesh &Mesh) {
		// 先推进所有历史。屏外裁剪、透明度和后续网格分配失败都不能漏掉其他角色的采样。
		UpdateHistories(Style, Time, DummyChanged);
		const qm_tee_trail::SVisibleMesh Target{Mesh, ClipMin, ClipMax};
		for(int ClientId : m_Histories.Tracked())
		{
			float Alpha = g_Config.m_QmTeeTrailAlpha / 100.0f;
			if(GameClient()->IsOtherTeam(ClientId))
				Alpha *= g_Config.m_ClShowOthersAlpha / 100.0f;
			if(Alpha <= 0)
				continue;
			auto Palette = BasePalette;
			Palette.m_ClientId = ClientId;
			if(g_Config.m_QmTeeTrailColorMode == COLORMODE_TEE)
			{
				const auto &Info = GameClient()->m_aClients[ClientId].m_RenderInfo;
				Palette.m_Color = Info.m_CustomColoredSkin ? Info.m_ColorBody : Info.m_BloodColor;
			}
			Palette.m_Color.a = Alpha;
			if(!m_Histories.State(ClientId).ExportVisible(m_vTrail, Min, Max, Palette))
				continue;

			if(Style == qm_tee_trail::STYLE_PIXEL && !m_pPixelNoiseCache)
				m_pPixelNoiseCache = std::make_unique<qm_tee_trail::CPixelNoiseCache>();
			qm_tee_trail::BuildVisibleEffect(m_vTrail, Style, g_Config.m_QmTeeTrailStyleColors != 0, Time, g_Config.m_QmTeeTrailWidth, ClientId * 131 + 17,
				Target, m_vSplitGlow, PixelSize, g_Config.m_QmTeeTrailTaper != 0, g_Config.m_QmTeeTrailFade != 0, m_pPixelNoiseCache.get());
		}
	};
	qm_tee_trail::RenderFrame(m_Frame, Prepare, [&](const auto &Mesh) { Mesh.Draw(*Graphics()); });
}

void CTrails::OnRender()
{
	if(GameClient()->ReplaySessionStatus().ViewMode() ||
		(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK) ||
		!GameClient()->m_Snap.m_pGameInfoObj)
	{
		if(m_LastStyle >= 0)
			OnReset();
		return;
	}

	RenderTeeTrails();
}
