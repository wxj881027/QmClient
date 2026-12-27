/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_PARTICLES_H
#define GAME_CLIENT_COMPONENTS_PARTICLES_H
#include <base/color.h>
#include <base/vmath.h>

#include <engine/graphics.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/collision_position.h>

#include <array>
#include <cmath>
#include <cstddef>

// particles
struct CParticle
{
	static bool CanCollideAt(vec2 Pos)
	{
		return QmCollision::CanRoundPosition(Pos);
	}

	bool CanMove(vec2 Displacement) const
	{
		const vec2 NextPos = m_Pos + Displacement;
		if(!std::isfinite(m_Pos.x) || !std::isfinite(m_Pos.y) ||
			!std::isfinite(Displacement.x) || !std::isfinite(Displacement.y) ||
			!std::isfinite(NextPos.x) || !std::isfinite(NextPos.y))
			return false;
		return !m_Collides || (CanCollideAt(m_Pos) && CanCollideAt(NextPos));
	}

	ColorRGBA RenderColor(float LifeFraction) const
	{
		ColorRGBA Color = m_Color;
		if(m_UseAlphaFading)
			Color.a = mix(m_StartAlpha, m_EndAlpha, LifeFraction);
		return Color;
	}

	void SetDefault()
	{
		m_Pos = vec2(0, 0);
		m_Vel = vec2(0, 0);
		m_LifeSpan = 0;
		m_StartSize = 32;
		m_EndSize = 32;
		m_UseAlphaFading = false;
		m_StartAlpha = 1;
		m_EndAlpha = 1;
		m_Rot = 0;
		m_Rotspeed = 0;
		m_Gravity = 0;
		m_Friction = 0;
		m_FlowAffected = 1.0f;
		m_Color = ColorRGBA(1, 1, 1, 1);
		m_Collides = true;
	}

	vec2 m_Pos;
	vec2 m_Vel;

	int m_Spr;

	float m_FlowAffected;

	float m_LifeSpan;

	float m_StartSize;
	float m_EndSize;

	bool m_UseAlphaFading;
	float m_StartAlpha;
	float m_EndAlpha;

	float m_Rot;
	float m_Rotspeed;

	float m_Gravity;
	float m_Friction;

	ColorRGBA m_Color;

	bool m_Collides;

	// set by the particle system
	float m_Life;
	int m_PrevPart;
	int m_NextPart;
};

// 只合并相邻、贴图和最终顶点颜色相同的粒子。提交回调同步消费实例。
class CParticleRenderBatch
{
public:
	using TInstances = IGraphics::SRenderSpriteInfo[gs_GraphicsMaxParticlesRenderCount];

private:
	TInstances &m_aInstances;
	size_t m_Count = 0;
	int m_Sprite = -1;
	ColorRGBA m_Color;

public:
	explicit CParticleRenderBatch(TInstances &aInstances) :
		m_aInstances(aInstances) {}

	bool Empty() const { return m_Count == 0; }

	template<typename TSubmit>
	void Flush(const TSubmit &Submit)
	{
		if(Empty())
			return;
		Submit(m_Sprite, m_Color, m_aInstances, static_cast<int>(m_Count));
		m_Count = 0;
	}

	template<typename TSubmit>
	void Add(int Sprite, ColorRGBA Color, const IGraphics::SRenderSpriteInfo &Instance, const TSubmit &Submit)
	{
		if(!Empty() && (m_Count == gs_GraphicsMaxParticlesRenderCount || Sprite != m_Sprite ||
				       (Color != m_Color && IGraphics::NormalizeColor(Color) != IGraphics::NormalizeColor(m_Color))))
			Flush(Submit);
		if(Empty())
		{
			m_Sprite = Sprite;
			m_Color = Color;
		}
		m_aInstances[m_Count++] = Instance;
	}
};

// 即时模式下，同贴图的无旋转粒子可以逐顶点着色。换贴图前由调用方提交。
class CParticleQuadBatch
{
	IGraphics &m_Graphics;
	std::array<IGraphics::TQuadVertices, 48> m_aQuads;
	size_t m_Count = 0;
	ColorRGBA m_LastColor;

public:
	explicit CParticleQuadBatch(IGraphics &Graphics) :
		m_Graphics(Graphics) {}

	void Flush()
	{
		if(!m_Count)
			return;
		// QuadsDrawVertices 不改变绘制状态，保留末颗粒子的颜色和角度。
		m_Graphics.QuadsSetRotation(0.0f);
		m_Graphics.SetColor(m_LastColor);
		m_Graphics.QuadsDrawVertices({m_aQuads.data(), m_Count});
		m_Count = 0;
	}

	void Add(vec2 Pos, float Size, float Rotation, ColorRGBA Color)
	{
		if(Rotation != 0.0f)
		{
			Flush();
			m_Graphics.QuadsSetRotation(Rotation);
			m_Graphics.SetColor(Color);
			IGraphics::CQuadItem Quad(Pos.x, Pos.y, Size, Size);
			m_Graphics.QuadsDraw(&Quad, 1);
			return;
		}

		// 与 QuadsDraw 一样，先求左上角，再加宽高，保持浮点取整顺序。
		const float X = Pos.x - Size / 2;
		const float Y = Pos.y - Size / 2;
		const auto VertexColor = IGraphics::NormalizeColor(Color);
		auto &Quad = m_aQuads[m_Count++];
		Quad[0] = {{X, Y}, {0, 0}, VertexColor};
		Quad[1] = {{X + Size, Y}, {1, 0}, VertexColor};
		Quad[2] = {{X + Size, Y + Size}, {1, 1}, VertexColor};
		Quad[3] = {{X, Y + Size}, {0, 1}, VertexColor};
		m_LastColor = Color;
		if(m_Count == m_aQuads.size())
			Flush();
	}
};

class CParticles : public CComponent
{
	friend class CGameClient;

public:
	enum
	{
		GROUP_PROJECTILE_TRAIL = 0,
		GROUP_TRAIL_EXTRA,
		GROUP_EXPLOSIONS,
		GROUP_EXTRA,
		GROUP_GENERAL,
		// 设置页冻结预览专用；只由 RenderPreview 在 UI 坐标系里绘制。
		GROUP_PREVIEW_EXTRA,
		GROUP_PREVIEW_GENERAL,
		NUM_GROUPS
	};

	CParticles();
	int Sizeof() const override { return sizeof(*this); }

	bool Add(int Group, CParticle *pPart, float TimePassed = 0.f);

	void OnReset() override;
	void OnRender() override;
	void OnInit() override;
	void RenderGroup(int Group);
	void UpdatePreview(bool Frozen, bool Katana);
	void RenderPreview();

private:
	int m_ParticleQuadContainerIndex;
	int m_ExtraParticleQuadContainerIndex;
	CParticleRenderBatch::TInstances m_aRenderInstances;

	enum
	{
		MAX_PARTICLES = 1024 * 8,
	};

	CParticle m_aParticles[MAX_PARTICLES];
	int m_FirstFree;
	int m_aFirstPart[NUM_GROUPS];

	float m_FrictionFraction = 0.0f;
	float m_PreviewFrictionFraction = 0.0f;
	int64_t m_LastRenderTime = 0;
	int64_t m_LastPreviewTime = 0;

	void Update(float TimePassed, int FirstGroup, int EndGroup, float &FrictionFraction);
	void Remove(int Group, int Id);

	template<int TGROUP>
	class CRenderGroup : public CComponent
	{
	public:
		CParticles *m_pParts;
		int Sizeof() const override { return sizeof(*this); }
		void OnRender() override { m_pParts->RenderGroup(TGROUP); }
	};

	// behind players
	CRenderGroup<GROUP_PROJECTILE_TRAIL> m_RenderTrail;
	CRenderGroup<GROUP_TRAIL_EXTRA> m_RenderTrailExtra;
	// in front of players
	CRenderGroup<GROUP_EXPLOSIONS> m_RenderExplosions;
	CRenderGroup<GROUP_EXTRA> m_RenderExtra;
	CRenderGroup<GROUP_GENERAL> m_RenderGeneral;
};
#endif
