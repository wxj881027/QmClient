#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_PREVIEW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_PREVIEW_H

#include <base/color.h>

#include <engine/graphics.h>

#include <game/client/ui_rect.h>

#include <cstdint>

namespace qm_keyboard3d
{
	// 阶段 0–1：离屏深度缓冲 + 3D 几何通道的最小预览组件。
	// 只负责创建/重建带深度的离屏目标与立方体网格，绘制后按圆角表面贴回 UI。
	class CKeyboard3DPreview
	{
	public:
		void Release(IGraphics *pGraphics);

		void Render(IGraphics *pGraphics, const CUIRect &Rect, const ColorRGBA &BackdropColor,
			float Radius, float CornerSmoothing, float CornerCurve, float CornerSeam,
			float Alpha, float FrameDt, int MotionLevel, bool InteractivePass);

		float Yaw() const { return m_Yaw; }
		float Pitch() const { return m_Pitch; }
		int CubeMeshId() const { return m_CubeMeshId; }
		IGraphics::CRenderTargetHandle Target() const { return m_Target; }

	private:
		bool EnsureResources(IGraphics *pGraphics, int TargetWidth, int TargetHeight);

		IGraphics::CRenderTargetHandle m_Target;
		int m_TargetWidth = 0;
		int m_TargetHeight = 0;
		int m_CubeMeshId = -1;
		uint32_t m_GraphicsResetVersion = 0;
		float m_Yaw = 0.55f;
		float m_Pitch = 0.38f;
	};
} // namespace qm_keyboard3d

#endif
