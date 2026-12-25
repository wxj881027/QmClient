#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_LYRICS_MUSIC_WORLD_LYRICS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_LYRICS_MUSIC_WORLD_LYRICS_H

#include "music_world_lyrics_state.h"

#include <engine/textrender.h>

class CUIRect;

namespace QmMusicLyrics
{
	struct SWorldLyricBounds
	{
		vec2 m_Center = vec2(0.0f, 0.0f);
		vec2 m_Size = vec2(0.0f, 0.0f);
		uint64_t m_Serial = 0;
	};

	struct SWorldLyricPlayer
	{
		vec2 m_Center = vec2(0.0f, 0.0f);
		float m_Radius = 0.0f;
	};

	class CWorldLyricStack
	{
		struct SOffset
		{
			uint64_t m_Serial = 0;
			float m_Y = 0.0f;
			float m_Velocity = 0.0f;
			float m_AvoidSide = 0.0f;
		};

		std::array<SOffset, CWorldLyricsState::SLOT_COUNT> m_aOffsets;
		double m_Now = -1.0;

	public:
		using TBounds = std::array<SWorldLyricBounds, CWorldLyricsState::SLOT_COUNT>;

		// 输入按新到旧排列。用真实换行后的尺寸计算避让，旧句只向上让位。
		void Update(TBounds &aBounds, double Now, SWorldLyricPlayer Player = {})
		{
			static constexpr auto s_Spring = SUiSpringConfig::FromResponse(world_lyrics::STACK_RESPONSE, world_lyrics::SPRING_DAMPING);
			const float Dt = m_Now < 0.0 ? 0.0f : static_cast<float>(std::max(0.0, Now - m_Now));
			m_Now = Now;
			for(size_t Age = 0; Age < aBounds.size(); ++Age)
			{
				auto &Bounds = aBounds[Age];
				if(Bounds.m_Serial == 0)
					continue;
				auto &Offset = m_aOffsets[Bounds.m_Serial % m_aOffsets.size()];
				if(Offset.m_Serial != Bounds.m_Serial)
					Offset = {Bounds.m_Serial};
				// 先按整句边界（包括译文和题头）避开人物，再让旧句向上错开。
				// 只改变绘制位置，同一次相遇保持在同一侧，避免浮动时反复换边。
				const vec2 Delta = Bounds.m_Center - Player.m_Center;
				const vec2 Half = Bounds.m_Size * 0.5f;
				const float Dx = std::max(0.0f, std::abs(Delta.x) - Half.x);
				const float Limit = Dx < Player.m_Radius ? Half.y + std::sqrt(Player.m_Radius * Player.m_Radius - Dx * Dx) : 0.0f;
				if(std::abs(Delta.y) < Limit)
				{
					if(Offset.m_AvoidSide == 0.0f)
						Offset.m_AvoidSide = Delta.y > 0.0f ? 1.0f : -1.0f;
					Bounds.m_Center.y = Player.m_Center.y + Offset.m_AvoidSide * Limit;
				}
				else
					Offset.m_AvoidSide = 0.0f;

				float Target = 0.0f;
				for(size_t Newer = Age; Newer > 0; --Newer)
				{
					const auto &Other = aBounds[Newer - 1];
					if(Other.m_Serial == 0 || std::abs(Bounds.m_Center.x - Other.m_Center.x) >= (Bounds.m_Size.x + Other.m_Size.x) * 0.5f)
						continue;
					const float Clearance = (Bounds.m_Size.y + Other.m_Size.y) * 0.5f + world_lyrics::STACK_GAP;
					const float DeltaY = Bounds.m_Center.y + Target - Other.m_Center.y;
					// 已经开始避让的旧句保持在上方，直到横向错开或新句退场。
					if(std::abs(DeltaY) < Clearance || (Offset.m_Y < 0.0f && DeltaY <= 0.0f))
						Target = std::min(Target, -DeltaY + Target - Clearance);
				}
				QmSpringAdvance(Offset.m_Y, Offset.m_Velocity, Target, s_Spring, Dt);
				Bounds.m_Center.y += Offset.m_Y;
				// 旧句向上让位时也不能穿过人物。
				if(Offset.m_Y < 0.0f && std::abs(Bounds.m_Center.y - Player.m_Center.y) < Limit)
					Bounds.m_Center.y = Player.m_Center.y - Limit;
			}
		}
	};

	class CWorldLyricParticles
	{
	public:
		struct SParticle
		{
			vec2 m_Origin;
			vec2 m_Velocity;
			double m_BornAt = -1.0;
		};

	private:
		std::array<SParticle, world_lyrics::PARTICLE_COUNT> m_aParticles{};
		double m_LastEmission = -world_lyrics::PARTICLE_INTERVAL;
		size_t m_Next = 0;

	public:
		const auto &Particles() const { return m_aParticles; }

		void Emit(vec2 Position, double Now)
		{
			if(Now - m_LastEmission < world_lyrics::PARTICLE_INTERVAL)
				return;
			m_LastEmission = Now;
			const float Side = m_Next % 2 == 0 ? 1.0f : -1.0f;
			const float Spread = static_cast<float>(m_Next % 5) / 5.0f;
			m_aParticles[m_Next] = {Position, vec2(Side * world_lyrics::PARTICLE_SPEED * Spread, -world_lyrics::PARTICLE_SPEED * (1.0f + Spread)), Now};
			m_Next = (m_Next + 1) % m_aParticles.size();
		}
	};

	struct SWorldLyricRenderPass
	{
		EWorldLyricLayer m_Selected = EWorldLyricLayer::FOREGROUND;
		EWorldLyricLayer m_Layer = EWorldLyricLayer::FOREGROUND;
		bool m_Available = true;
		const CUIRect *m_pPreview = nullptr;
		float m_Opacity = 1.0f;
		float m_Scale = 1.0f;
		SWorldLyricPlayer m_Player{};
	};

	class CWorldLyricsRenderer
	{
		struct SCachedRow
		{
			STextContainerIndex m_Container;
			std::string m_Text;
			vec2 m_Size = vec2(0.0f, 0.0f);
			float m_FontSize = 0.0f;
			float m_LineWidth = 0.0f;
			uint64_t m_AtlasRevision = 0;
			STextContainerLayout m_Layout;
			bool m_Initialized = false;
			// 创建失败（纯空白或无可绘制字形）时保留输入指纹，避免逐帧重试。
			bool m_CreationFailed = false;
		};
		std::array<std::array<SCachedRow, 2>, CWorldLyricsState::SLOT_COUNT> m_aaRows;
		std::array<SCachedRow, 2> m_aHeading;
		CWorldLyricStack m_Stack;
		CWorldLyricParticles m_Particles;
		uint64_t m_Epoch = 0;
		uint64_t m_EmissionLine = 0;
		float m_BakeZoom = 0.0f;
		float m_LastScale = 1.0f;
		float m_EmissionCharacter = 0.0f;
		vec2 m_HeadingPosition = vec2(0.0f, 0.0f);
		bool m_HasHeadingPosition = false;

		static void ClearRow(ITextRender &TextRender, SCachedRow &Row);
		static void PrepareRow(ITextRender &TextRender, SCachedRow &Row, std::string_view Text, float FontSize, bool TrackGlyphs, bool SingleLine = false, float LineWidth = world_lyrics::LINE_WIDTH);

	public:
		bool HasRows() const;
		void Reset(ITextRender &TextRender);
		void Render(ITextRender &TextRender, IGraphics &Graphics, const CWorldLyricsState &State, vec2 Camera, float Zoom, bool Zooming, double Now,
			EWorldLyricStyle Style, bool Effects, const SWorldLyricRenderPass &Pass);
	};
}

#endif
