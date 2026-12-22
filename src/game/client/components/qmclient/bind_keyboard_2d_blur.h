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
	// 键盘和鼠标先在画布上合成景深。浮窗随后单独采样，避免文字和连线被模糊。
	class CKeyboard2DBlur
	{
		struct SRenderTargetScope
		{
			IGraphics &m_Graphics;
			const CScreenRect &m_Screen;

			~SRenderTargetScope()
			{
				m_Graphics.EndRenderTarget();
				m_Graphics.MapScreen(m_Screen);
			}
		};

		IGraphics::CRenderTargetHandle m_Supersampled;
		IGraphics::CRenderTargetHandle m_Sharp;
		IGraphics::CRenderTargetHandle m_Blurred;
		std::array<IGraphics::CRenderTargetHandle, IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS> m_aScratch{};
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
				// 最后申请高分辨率目标，资源不足时仍可沿用单倍清晰层与景深。
				if(m_Sharp.IsValid() && m_aScratch[0].IsValid() && m_Blurred.IsValid())
					m_Supersampled = Graphics.CreateRenderTarget(Width * 2, Height * 2);
			}
			return m_Sharp.IsValid() && m_aScratch[0].IsValid() && m_Blurred.IsValid();
		}

	public:
		void Release(IGraphics *pGraphics)
		{
			if(pGraphics && m_Version == pGraphics->GraphicsResourcesResetVersion())
			{
				for(auto *pTarget : {&m_Supersampled, &m_Sharp, &m_Blurred, m_aScratch.data()})
					if(pTarget->IsValid())
						pGraphics->DestroyRenderTarget(pTarget);
			}
			m_Supersampled.Invalidate();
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
			// 推拉过程中只变换键盘，不随倍率重建纹理。景深维持原来的像素预算，
			// 两倍宽高的清晰层用线性采样缩回，每个输出像素覆盖四个子像素。
			const float DisplayScale = std::min(Graphics.ScreenWidth() / Screen.Size().x, Graphics.ScreenHeight() / Screen.Size().y);
			const float Scale = std::min({DisplayScale, 1920.0f / Canvas.w, 1280.0f / Canvas.h});
			const int Width = static_cast<int>(std::round(Canvas.w * Scale));
			const int Height = static_cast<int>(std::round(Canvas.h * Scale));
			if(!Prepare(Graphics, Width, Height))
				return false;
			const auto RenderInto = [&](IGraphics::CRenderTargetHandle Target, auto &&Draw) {
				if(!Graphics.BeginRenderTarget(Target, ui_token::color::COLOR_TRANSPARENT))
					return false;
				SRenderTargetScope Restore{Graphics, Screen};
				Graphics.MapScreen(Canvas.x, Canvas.y, Canvas.x + Canvas.w, Canvas.y + Canvas.h);
				Draw();
				return true;
			};
			IGraphics::SRenderTargetDrawParams Draw;
			Draw.m_NativeTextureCoordinates = true;
			Draw.m_X = Canvas.x;
			Draw.m_Y = Canvas.y;
			Draw.m_W = Canvas.w;
			Draw.m_H = Canvas.h;
			const bool HighRes = m_Supersampled.IsValid() && RenderInto(m_Supersampled, DrawKeyboard);
			if(HighRes)
			{
				// 直接复制 RGBA，透明区域不能在缩小这一步重复混合。
				auto Copy = Draw;
				Copy.m_Opaque = true;
				if(!RenderInto(m_Sharp, [&] { Graphics.DrawRenderTarget(m_Supersampled, Copy); }))
					return false;
			}
			else if(!RenderInto(m_Sharp, DrawKeyboard))
				return false;

			IGraphics::SGaussianBlurParams Params;
			Params.m_Sigma = std::clamp(Sigma * Scale, 0.35f, 4.5f);
			Params.m_Radius = std::min(IGraphics::GAUSSIAN_BLUR_MAX_RADIUS, static_cast<int>(std::ceil(Params.m_Sigma * 3.0f)));
			if(!Graphics.GaussianBlurRenderTarget(m_Sharp, m_aScratch, m_Blurred, Params))
				return false;

			Graphics.DrawRenderTarget(m_Blurred, Draw);

			// 羽化从清晰区的外边界开始。靠近画布边缘时保留完整轮廓，由画布的裁剪区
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
			// 高分屏的焦点区域直接取高分辨率层，不再把模糊层的尺寸上限放大回屏幕。
			Graphics.DrawRenderTarget(HighRes && DisplayScale > Scale ? m_Supersampled : m_Sharp, Draw);
			return true;
		}
	};
}

#endif
