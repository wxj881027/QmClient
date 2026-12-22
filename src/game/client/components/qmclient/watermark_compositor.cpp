#include "watermark_compositor.h"

#include <algorithm>
#include <cmath>

namespace
{
	constexpr float PI = 3.14159265358979323846f;

	// 预乘后插值，透明 Logo 边缘不会混入底色黑边。
	// 合成双方都保证为 RGBA，直接按字节采样，避免每个像素四次 PixelColor 的格式分支和浮点除法。
	ColorRGBA SampleRgba(const uint8_t *pData, int Width, int Height, float X, float Y)
	{
		const int Left = (int)std::floor(X), Top = (int)std::floor(Y);
		const float Fx = X - Left, Fy = Y - Top;
		const float WeightX[2] = {1.0f - Fx, Fx};
		const float WeightY[2] = {1.0f - Fy, Fy};
		ColorRGBA Result(0, 0, 0, 0);
		for(int Dy = 0; Dy < 2; ++Dy)
			for(int Dx = 0; Dx < 2; ++Dx)
			{
				if(Left + Dx < 0 || Top + Dy < 0 || Left + Dx >= Width || Top + Dy >= Height)
					continue;
				const uint8_t *pPixel = pData + ((size_t)(Top + Dy) * Width + (Left + Dx)) * 4;
				const float Alpha = pPixel[3] / 255.0f;
				const float Weight = WeightX[Dx] * WeightY[Dy] * Alpha;
				Result.r += (pPixel[0] / 255.0f) * Weight;
				Result.g += (pPixel[1] / 255.0f) * Weight;
				Result.b += (pPixel[2] / 255.0f) * Weight;
				Result.a += Weight;
			}
		return Result;
	}
}

SQmWatermarkGeometry QmWatermarkGeometry(int Width, int Height, int StampWidth, int StampHeight, const SQmWatermarkLayer &Layer)
{
	const float Angle = std::clamp(Layer.m_Angle, -180, 180) * PI / 180.0f;
	SQmWatermarkGeometry G{};
	G.m_Cos = std::cos(Angle);
	G.m_Sin = std::sin(Angle);
	if(Layer.m_NativeStampSize)
	{
		G.m_Width = (float)std::max(1, StampWidth);
		G.m_Height = (float)std::max(1, StampHeight);
	}
	else
	{
		G.m_Width = Width * std::clamp(Layer.m_Size, 3, 70) / 100.0f;
		G.m_Height = G.m_Width * StampHeight / std::max(1, StampWidth);
	}
	const float Padding = std::clamp(Layer.m_Padding, 0, 100) / 100.0f * std::min(G.m_Width, G.m_Height);
	G.m_BoundsWidth = std::abs(G.m_Cos) * G.m_Width + std::abs(G.m_Sin) * G.m_Height + 2.0f * Padding;
	G.m_BoundsHeight = std::abs(G.m_Sin) * G.m_Width + std::abs(G.m_Cos) * G.m_Height + 2.0f * Padding;
	const float Fit = std::min({1.0f, Width / std::max(1.0f, G.m_BoundsWidth), Height / std::max(1.0f, G.m_BoundsHeight)});
	G.m_Width *= Fit;
	G.m_Height *= Fit;
	G.m_BoundsWidth *= Fit;
	G.m_BoundsHeight *= Fit;
	return G;
}

SQmWatermarkBounds QmWatermarkBounds(int Width, int Height, int LayerWidth, int LayerHeight, const SQmWatermarkLayer &Layer)
{
	const auto G = QmWatermarkGeometry(Width, Height, LayerWidth, LayerHeight, Layer);
	// 不再强制 2% 图像边距：位置 0/1000 时选框可以真正贴住图像边缘，
	// 需要留白时由图层自身的 Padding 控制。
	float X = std::max(0.0f, Width - G.m_BoundsWidth) * std::clamp(Layer.m_X, 0, 1000) / 1000.0f;
	float Y = std::max(0.0f, Height - G.m_BoundsHeight) * std::clamp(Layer.m_Y, 0, 1000) / 1000.0f;
	// 原生像素文字印章在未旋转时贴到整像素；否则即使 1:1 尺寸，
	// 非整数位置也会让整段文字被双线性插值抹糊。
	if(Layer.m_NativeStampSize && Layer.m_Angle == 0)
	{
		X = std::round(X);
		Y = std::round(Y);
	}
	return {X, Y, G.m_BoundsWidth, G.m_BoundsHeight};
}

bool QmCompositeWatermark(CImageInfo &Image, const CImageInfo &Stamp, const SQmWatermarkLayer &Layer)
{
	if(!Image.m_pData || !Stamp.m_pData || Image.m_Format != CImageInfo::FORMAT_RGBA || Stamp.m_Format != CImageInfo::FORMAT_RGBA ||
		Image.m_Width == 0 || Image.m_Height == 0 || Stamp.m_Width == 0 || Stamp.m_Height == 0)
		return false;
	const auto G = QmWatermarkGeometry(Image.m_Width, Image.m_Height, Stamp.m_Width, Stamp.m_Height, Layer);
	const auto B = QmWatermarkBounds(Image.m_Width, Image.m_Height, Stamp.m_Width, Stamp.m_Height, Layer);
	const float Opacity = std::clamp(Layer.m_Opacity, 0, 100) / 100.0f;
	const int ImageWidth = (int)Image.m_Width;
	const int ImageHeight = (int)Image.m_Height;
	const int StampWidth = (int)Stamp.m_Width;
	const int StampHeight = (int)Stamp.m_Height;
	const uint8_t *pStampData = Stamp.m_pData;
	uint8_t *pImageData = Image.m_pData;
	const auto Draw = [&](float CenterX, float CenterY) {
		const int Left = std::max(0, (int)std::floor(CenterX - G.m_BoundsWidth / 2 - 1));
		const int Top = std::max(0, (int)std::floor(CenterY - G.m_BoundsHeight / 2 - 1));
		const int Right = std::min(ImageWidth, (int)std::ceil(CenterX + G.m_BoundsWidth / 2 + 1));
		const int Bottom = std::min(ImageHeight, (int)std::ceil(CenterY + G.m_BoundsHeight / 2 + 1));
		for(int Y = Top; Y < Bottom; ++Y)
		{
			uint8_t *pRow = pImageData + (size_t)Y * ImageWidth * 4;
			for(int X = Left; X < Right; ++X)
			{
				const float Dx = X + 0.5f - CenterX, Dy = Y + 0.5f - CenterY;
				const float U = (Dx * G.m_Cos + Dy * G.m_Sin) / G.m_Width + 0.5f;
				const float V = (-Dx * G.m_Sin + Dy * G.m_Cos) / G.m_Height + 0.5f;
				if(U < 0 || V < 0 || U > 1 || V > 1)
					continue;
				const auto Source = SampleRgba(pStampData, StampWidth, StampHeight, U * StampWidth - 0.5f, V * StampHeight - 0.5f);
				const float A = Source.a * Opacity;
				if(A <= 0.0f)
					continue;
				uint8_t *pPixel = pRow + (size_t)X * 4;
				const float BaseR = pPixel[0] / 255.0f;
				const float BaseG = pPixel[1] / 255.0f;
				const float BaseB = pPixel[2] / 255.0f;
				const float BaseA = pPixel[3] / 255.0f;
				const float OutA = A + BaseA * (1 - A);
				if(OutA > 0)
				{
					pPixel[0] = (uint8_t)round_to_int((Source.r * Opacity + BaseR * BaseA * (1 - A)) / OutA * 255.0f);
					pPixel[1] = (uint8_t)round_to_int((Source.g * Opacity + BaseG * BaseA * (1 - A)) / OutA * 255.0f);
					pPixel[2] = (uint8_t)round_to_int((Source.b * Opacity + BaseB * BaseA * (1 - A)) / OutA * 255.0f);
					pPixel[3] = (uint8_t)round_to_int(OutA * 255.0f);
				}
			}
		}
	};
	if(Layer.m_Tile)
	{
		const float StepX = std::max(G.m_BoundsWidth * 1.5f, Image.m_Width * 0.08f);
		const float StepY = std::max(G.m_BoundsHeight * 1.5f, Image.m_Height * 0.08f);
		const float OffsetX = std::fmod(B.m_X + B.m_Width / 2, StepX);
		const float OffsetY = std::fmod(B.m_Y + B.m_Height / 2, StepY);
		for(float Y = OffsetY - StepY; Y < Image.m_Height + StepY; Y += StepY)
			for(float X = OffsetX - StepX; X < Image.m_Width + StepX; X += StepX)
				Draw(X, Y);
	}
	else
		Draw(B.m_X + B.m_Width / 2, B.m_Y + B.m_Height / 2);
	return true;
}
