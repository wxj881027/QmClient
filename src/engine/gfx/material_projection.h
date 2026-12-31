#ifndef ENGINE_GFX_MATERIAL_PROJECTION_H
#define ENGINE_GFX_MATERIAL_PROJECTION_H

#include <base/vmath.h>

#include <algorithm>
#include <cmath>

namespace material
{
	// 一次绘制只编译一次透视与上缘收束参数，角部、实体和羽化边缘共用同一变换。
	class CProjection
	{
		vec2 m_Center;
		float m_Top, m_Height, m_Pinch, m_Distance;
		float m_SinX = 0.f, m_CosX = 1.f, m_SinY = 0.f, m_CosY = 1.f;
		bool m_Tilt;

	public:
		CProjection(vec2 Position, vec2 Size, float Pinch, float TiltX, float TiltY) :
			m_Center(Position + Size * 0.5f),
			m_Top(Position.y),
			m_Height(Size.y),
			m_Pinch(std::clamp(Pinch, 0.f, 0.85f)),
			m_Distance(std::max(Size.x, Size.y) * 2.5f),
			m_Tilt((TiltX != 0.f || TiltY != 0.f) && Size.x > 0.f && Size.y > 0.f)
		{
			if(m_Tilt)
			{
				TiltX = std::clamp(TiltX, -0.25f, 0.25f);
				TiltY = std::clamp(TiltY, -0.25f, 0.25f);
				m_SinX = std::sin(TiltX);
				m_CosX = std::cos(TiltX);
				m_SinY = std::sin(TiltY);
				m_CosY = std::cos(TiltY);
			}
		}

		vec2 Apply(vec2 Point) const
		{
			if(m_Pinch > 0.f && m_Height > 0.f)
			{
				const float FromBottom = std::clamp(1.f - (Point.y - m_Top) / m_Height, 0.f, 1.f);
				Point.x = mix(Point.x, m_Center.x, FromBottom * FromBottom * m_Pinch);
			}
			if(!m_Tilt)
				return Point;
			const vec2 Local = Point - m_Center;
			const float Z = Local.y * m_SinX;
			const vec2 Rotated(Local.x * m_CosY + Z * m_SinY, Local.y * m_CosX);
			const float Depth = -Local.x * m_SinY + Z * m_CosY;
			return m_Center + Rotated * (m_Distance / (m_Distance + Depth));
		}
	};
}

#endif
