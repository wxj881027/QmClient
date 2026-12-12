#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_BLUR_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_BLUR_H

#include "bind_keyboard_2d.h"

#include <engine/graphics.h>

#include <game/client/QmUi/UiTokens.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace qm_bind_studio
{
	// 只对左栏做景深合成。直接渲染键盘到纹理，不截取帧缓冲或复用菜单的模糊源。
	class CKeyboard2DBlur
	{
		IGraphics::CRenderTargetHandle m_Sharp;
		IGraphics::CRenderTargetHandle m_Blurred;
		std::array<IGraphics::CRenderTargetHandle, IGraphics::DUAL_KAWASE_PYRAMID_LEVELS> m_aScratch{};
		int m_Width = 0;
		int m_Height = 0;
		uint32_t m_Version = 0;

		bool Prepare(IGraphics &Graphics, int Width, int Height)
		{
			if(!Graphics.IsRenderTargetGaussianBlurSupported() || Width <= 0 || Height <= 0)
				return false;
			const uint32_t Version = Graphics.GraphicsResourcesResetVersion();
			if(m_Width != Width || m_Height != Height || m_Version != Version)
			{
				Release(&Graphics);
				m_Version = Version;
				m_Width = Width;
				m_Height = Height;
				m_Sharp = Graphics.CreateRenderTarget(Width, Height);
				m_aScratch[0] = Graphics.CreateRenderTarget(Width, Height);
				m_Blurred = Graphics.CreateRenderTarget(Width, Height);
			}
			return m_Sharp.IsValid() && m_aScratch[0].IsValid() && m_Blurred.IsValid();
		}

	public:
		void Release(IGraphics *pGraphics)
		{
			if(pGraphics && m_Version == pGraphics->GraphicsResourcesResetVersion())
			{
				for(auto *pTarget : {&m_Sharp, &m_Blurred, &m_aScratch[0]})
					if(pTarget->IsValid())
						pGraphics->DestroyRenderTarget(pTarget);
			}
			m_Sharp.Invalidate();
			m_Blurred.Invalidate();
			m_aScratch[0].Invalidate();
			m_Width = m_Height = 0;
		}

		template<typename F>
		bool Render(IGraphics &Graphics, const CUIRect &Canvas, const SKeyboard2DFocus &Focus, float Sigma, F &&DrawKeyboard)
		{
			const auto Screen = Graphics.GetScreen();
			if(Screen.Size().x <= 0.0f || Screen.Size().y <= 0.0f || Canvas.w <= 0.0f || Canvas.h <= 0.0f)
				return false;
			// 限制高分屏上的中间纹理大小，焦距、模糊半径与画面使用同一比例。
			const float Scale = std::min({Graphics.ScreenWidth() / Screen.Size().x, Graphics.ScreenHeight() / Screen.Size().y, 1920.0f / Canvas.w, 1280.0f / Canvas.h});
			const int Width = static_cast<int>(std::round(Canvas.w * Scale));
			const int Height = static_cast<int>(std::round(Canvas.h * Scale));
			if(!Prepare(Graphics, Width, Height) || !Graphics.BeginRenderTarget(m_Sharp, ui_token::color::COLOR_TRANSPARENT))
				return false;
			{
				struct SRestore
				{
					IGraphics &m_Graphics;
					const CScreenRect &m_Screen;

					~SRestore()
					{
						m_Graphics.EndRenderTarget();
						m_Graphics.MapScreen(m_Screen);
					}
				} Restore{Graphics, Screen};
				Graphics.MapScreen(Canvas.x, Canvas.y, Canvas.x + Canvas.w, Canvas.y + Canvas.h);
				DrawKeyboard();
			}

			IGraphics::SGaussianBlurParams Params;
			Params.m_Sigma = std::clamp(Sigma * Scale, 0.35f, 4.5f);
			Params.m_Radius = std::min(IGraphics::GAUSSIAN_BLUR_MAX_RADIUS, static_cast<int>(std::ceil(Params.m_Sigma * 3.0f)));
			if(!Graphics.GaussianBlurRenderTarget(m_Sharp, m_aScratch, m_Blurred, Params))
				return false;

			IGraphics::SRenderTargetDrawParams Draw;
			Draw.m_NativeTextureCoordinates = true;
			Draw.m_X = Canvas.x;
			Draw.m_Y = Canvas.y;
			Draw.m_W = Canvas.w;
			Draw.m_H = Canvas.h;
			Graphics.DrawRenderTarget(m_Blurred, Draw);

			// 羽化从清晰区的外边界开始。靠近画布边缘时保留完整轮廓，由左栏的裁剪区
			// 切掉超出的部分，不能把取样范围压回画布，否则两张图的键帽会错位。
			const CUIRect Outer = Focus.Outer();
			Draw.m_X = Outer.x;
			Draw.m_Y = Outer.y;
			Draw.m_W = Outer.w;
			Draw.m_H = Outer.h;
			Draw.m_Corners = IGraphics::CORNER_ALL;
			Draw.m_Rounding = Focus.m_Feather;
			Draw.m_EdgeFeather = Focus.m_Feather;
			Draw.SetTextureCoordinates((Outer.x - Canvas.x) / Canvas.w, (Outer.y - Canvas.y) / Canvas.h,
				(Outer.x + Outer.w - Canvas.x) / Canvas.w, (Outer.y + Outer.h - Canvas.y) / Canvas.h);
			Graphics.DrawRenderTarget(m_Sharp, Draw);
			return true;
		}
	};
}

#endif
