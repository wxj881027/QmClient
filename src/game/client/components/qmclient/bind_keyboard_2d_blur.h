#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_BLUR_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_BLUR_H

#include "bind_keyboard_2d.h"

#include <engine/gfx/material_filter.h>

#include <algorithm>
#include <cmath>

namespace qm_bind_studio
{
	// 键盘和鼠标先在画布上合成景深。浮窗随后单独采样，避免文字和连线被模糊。
	class CKeyboard2DBlur
	{
		material::CFilterTarget m_Supersampled;
		material::CBlurFilter m_Filter;

	public:
		void Release(IGraphics *pGraphics)
		{
			m_Supersampled.Release(pGraphics);
			m_Filter.Release(pGraphics);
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
			if(!Graphics.IsRenderTargetGaussianBlurSupported() || Width <= 0 || Height <= 0)
				return false;
			const ivec2 Size(Width, Height);
			const CScreenRect Projection(Canvas.x, Canvas.y, Canvas.w, Canvas.h);
			if(m_Supersampled.Allocated() && m_Supersampled.Extent() != Size * 2)
				m_Supersampled.Release(&Graphics);
			IGraphics::SRenderTargetDrawParams Draw;
			Draw.m_NativeTextureCoordinates = true;
			Draw.m_X = Canvas.x;
			Draw.m_Y = Canvas.y;
			Draw.m_W = Canvas.w;
			Draw.m_H = Canvas.h;
			IGraphics::SGaussianBlurParams Params;
			Params.m_Sigma = std::clamp(Sigma * Scale, 0.35f, 4.5f);
			Params.m_Radius = std::min(IGraphics::GAUSSIAN_BLUR_MAX_RADIUS, static_cast<int>(std::ceil(Params.m_Sigma * 3.0f)));
			IGraphics::CRenderTargetHandle FocusImage;
			// 先备齐景深必需的附件，再申请可选的双倍分辨率层。失败时仍绘制单倍清晰层。
			const bool Ready = m_Filter.Execute(Graphics, Size, Size, material::CBlurFilter::ESource::PRESERVE, Params, [&](IGraphics::CRenderTargetHandle Sharp) {
				FocusImage = Sharp;
				const auto Large = m_Supersampled.Ensure(Graphics, Size * 2);
				if(!Large.IsValid() || !material::DrawToTarget(Graphics, Large, Screen, Projection, DrawKeyboard))
				{
					// 绘制中途重建设备时，单倍清晰层也已失效，不能向新设备提交旧编号。
					if(Large.IsValid() && !m_Supersampled.Get(Graphics).IsValid())
						return false;
					return material::DrawToTarget(Graphics, Sharp, Screen, Projection, DrawKeyboard);
				}
				if(DisplayScale > Scale)
					FocusImage = Large;
				// 直接复制 RGBA，透明区域不能在缩小这一步重复混合。
				auto Copy = Draw;
				Copy.m_Opaque = true;
				return material::DrawToTarget(Graphics, Sharp, Screen, Projection, [&] { Graphics.DrawRenderTarget(Large, Copy); });
			});
			if(!Ready)
				return false;
			Graphics.DrawRenderTarget(m_Filter.Output(Graphics), Draw);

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
			Graphics.DrawRenderTarget(FocusImage, Draw);
			return true;
		}
	};
}

#endif
