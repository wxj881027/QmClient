#include "atlas.h"

#include <engine/keys.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace qm_keyboard3d
{
	namespace
	{
		struct SGlyphBitmap
		{
			char m_Ch;
			uint8_t m_aRows[7];
		};

		// 紧凑 5x7 像素位图（每行 5 bit：bit 4 为最左列，bit 0 为最右列），覆盖键帽全部 ASCII 字符。
		constexpr SGlyphBitmap s_aGlyphTable[] = {
			{'A', {0x04, 0x0A, 0x11, 0x11, 0x1F, 0x11, 0x11}},
			{'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
			{'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
			{'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
			{'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
			{'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
			{'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
			{'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
			{'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
			{'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
			{'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
			{'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
			{'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
			{'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
			{'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
			{'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
			{'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
			{'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
			{'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
			{'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
			{'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
			{'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
			{'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
			{'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
			{'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
			{'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
			{'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
			{'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
			{'2', {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},
			{'3', {0x1F, 0x02, 0x04, 0x06, 0x01, 0x11, 0x0E}},
			{'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
			{'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
			{'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
			{'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
			{'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
			{'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
			{'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},
			{'@', {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0E}},
			{'#', {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}},
			{'$', {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}},
			{'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
			{'^', {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00}},
			{'&', {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}},
			{'*', {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00}},
			{'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
			{')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
			{'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
			{'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
			{'=', {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
			{'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
			{'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}},
			{']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}},
			{'{', {0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02}},
			{'}', {0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08}},
			{'\\', {0x10, 0x08, 0x08, 0x04, 0x02, 0x02, 0x01}},
			{'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
			{';', {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x08}},
			{':', {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00}},
			{'\'', {0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}},
			{'"', {0x0A, 0x0A, 0x14, 0x00, 0x00, 0x00, 0x00}},
			{',', {0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08}},
			{'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
			{'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}},
			{'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
			{'/', {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},
			{'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
			{'`', {0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00}},
			{'~', {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00}},
			// 方向箭头专用控制占位符（内部索引 0x01..0x04）
			{1, {0x04, 0x0E, 0x1F, 0x04, 0x04, 0x04, 0x04}}, // Up
			{2, {0x04, 0x04, 0x04, 0x04, 0x1F, 0x0E, 0x04}}, // Down
			{3, {0x04, 0x08, 0x10, 0x1F, 0x10, 0x08, 0x04}}, // Left
			{4, {0x04, 0x02, 0x01, 0x1F, 0x01, 0x02, 0x04}}, // Right
		};

		const uint8_t *LookupGlyphRows(char Ch)
		{
			char Upper = Ch;
			if(Upper >= 'a' && Upper <= 'z')
				Upper = static_cast<char>(Upper - 'a' + 'A');
			for(const auto &G : s_aGlyphTable)
			{
				if(G.m_Ch == Upper)
					return G.m_aRows;
			}
			return nullptr;
		}

		std::string EncodeDisplayTokens(const std::string &Text)
		{
			std::string Out;
			Out.reserve(Text.size());
			for(size_t i = 0; i < Text.size();)
			{
				if(i + 2 < Text.size() && static_cast<uint8_t>(Text[i]) == 0xE2 && static_cast<uint8_t>(Text[i + 1]) == 0x86)
				{
					const uint8_t Last = static_cast<uint8_t>(Text[i + 2]);
					if(Last == 0x91)
						Out.push_back(1);
					else if(Last == 0x93)
						Out.push_back(2);
					else if(Last == 0x90)
						Out.push_back(3);
					else if(Last == 0x92)
						Out.push_back(4);
					else
						Out.push_back('?');
					i += 3;
				}
				else
				{
					Out.push_back(Text[i]);
					i += 1;
				}
			}
			return Out;
		}

		void BlendPixel(std::vector<uint8_t> &vRgba, int AtlasW, int X, int Y, const ColorRGBA &Color, float Alpha)
		{
			if(X < 0 || Y < 0 || X >= AtlasW || Alpha <= 0.0f)
				return;
			const size_t Offset = (static_cast<size_t>(Y) * static_cast<size_t>(AtlasW) + static_cast<size_t>(X)) * 4;
			if(Offset + 3 >= vRgba.size())
				return;
			const float A = std::clamp(Alpha, 0.0f, 1.0f);
			const float InvA = 1.0f - A;
			const float R = static_cast<float>(vRgba[Offset + 0]) * InvA + Color.r * 255.0f * A;
			const float G = static_cast<float>(vRgba[Offset + 1]) * InvA + Color.g * 255.0f * A;
			const float B = static_cast<float>(vRgba[Offset + 2]) * InvA + Color.b * 255.0f * A;
			vRgba[Offset + 0] = static_cast<uint8_t>(std::clamp(R, 0.0f, 255.0f));
			vRgba[Offset + 1] = static_cast<uint8_t>(std::clamp(G, 0.0f, 255.0f));
			vRgba[Offset + 2] = static_cast<uint8_t>(std::clamp(B, 0.0f, 255.0f));
			vRgba[Offset + 3] = 255;
		}

		void FillRoundedBar(std::vector<uint8_t> &vRgba, int AtlasW, int CellX, int CellY, float X0, float Y0, float W, float H, const ColorRGBA &Color, float Opacity)
		{
			const int IX0 = CellX + static_cast<int>(std::floor(X0));
			const int IY0 = CellY + static_cast<int>(std::floor(Y0));
			const int IX1 = CellX + static_cast<int>(std::ceil(X0 + W));
			const int IY1 = CellY + static_cast<int>(std::ceil(Y0 + H));
			for(int Y = IY0; Y <= IY1; ++Y)
			{
				for(int X = IX0; X <= IX1; ++X)
				{
					const float Fx = static_cast<float>(X - CellX) + 0.5f;
					const float Fy = static_cast<float>(Y - CellY) + 0.5f;
					if(Fx >= X0 && Fx <= X0 + W && Fy >= Y0 && Fy <= Y0 + H)
						BlendPixel(vRgba, AtlasW, X, Y, Color, Opacity);
				}
			}
		}

		// 光栅化 5x7 字体串（支持宽高比补偿，防止宽键上的字形被拉伸）。
		void DrawCrispLegend(std::vector<uint8_t> &vRgba, int AtlasW, int CellX, int CellY, float OriginX, float OriginY, float ScaleX, float ScaleY, const std::string &Tokens, const ColorRGBA &Color)
		{
			if(Tokens.empty())
				return;
			const float StepX = 6.2f * ScaleX;
			for(size_t ChIdx = 0; ChIdx < Tokens.size(); ++ChIdx)
			{
				const char Ch = Tokens[ChIdx];
				if(Ch == ' ')
					continue;
				const uint8_t *pRows = LookupGlyphRows(Ch);
				if(pRows == nullptr)
					continue;
				const float CharX = OriginX + static_cast<float>(ChIdx) * StepX;
				const int PxMin = CellX + static_cast<int>(std::floor(CharX - 0.8f));
				const int PxMax = CellX + static_cast<int>(std::ceil(CharX + 5.0f * ScaleX + 0.8f));
				const int PyMin = CellY + static_cast<int>(std::floor(OriginY - 0.8f));
				const int PyMax = CellY + static_cast<int>(std::ceil(OriginY + 7.0f * ScaleY + 0.8f));
				for(int Y = PyMin; Y <= PyMax; ++Y)
				{
					const float Gy = (static_cast<float>(Y - CellY) + 0.5f - OriginY) / std::max(0.1f, ScaleY);
					const int Row = static_cast<int>(std::floor(Gy));
					if(Row < 0 || Row >= 7)
						continue;
					for(int X = PxMin; X <= PxMax; ++X)
					{
						const float Gx = (static_cast<float>(X - CellX) + 0.5f - CharX) / std::max(0.1f, ScaleX);
						const int Col = static_cast<int>(std::floor(Gx));
						if(Col < 0 || Col >= 5)
							continue;
						if((pRows[Row] & (1 << (4 - Col))) != 0)
						{
							// 使用柔边抗锯齿覆盖权重，让双色注塑字体边缘锐利又不生硬。
							const float SubX = 1.0f - std::abs((Gx - (static_cast<float>(Col) + 0.5f)) * 0.55f);
							const float SubY = 1.0f - std::abs((Gy - (static_cast<float>(Row) + 0.5f)) * 0.55f);
							const float Cov = std::clamp(SubX * SubY, 0.72f, 1.0f);
							BlendPixel(vRgba, AtlasW, X, Y, Color, Cov);
						}
					}
				}
			}
		}

		std::string CompactCfgName(const SKeyPlacement &Placement)
		{
			if(Placement.m_DdnetKey == KEY_UNKNOWN)
				return "FN";
			if(Placement.m_DdnetKey == KEY_SPACE)
				return "SPACE";
			if(Placement.m_DdnetKey == KEY_RETURN)
				return "RET";
			if(Placement.m_DdnetKey == KEY_ESCAPE)
				return "ESC";
			if(Placement.m_DdnetKey >= KEY_KP_0 && Placement.m_DdnetKey <= KEY_KP_9)
			{
				char aBuf[8];
				str_format(aBuf, sizeof(aBuf), "KP%d", (Placement.m_DdnetKey - KEY_KP_0 + 1) % 10);
				if(Placement.m_DdnetKey == KEY_KP_0)
					str_copy(aBuf, "KP0");
				else
					str_format(aBuf, sizeof(aBuf), "KP%d", Placement.m_DdnetKey - KEY_KP_1 + 1);
				return aBuf;
			}
			return Placement.m_Def.m_Label;
		}
	} // namespace

	void BuildKeycapLegendAtlas(
		const SKeyboardGeometry &Geometry,
		ELegendMode LegendMode,
		const std::function<SKeyBindVisualInfo(const SKeyPlacement &)> &QueryBindInfo,
		SKeycapAtlasData &OutAtlas,
		int CellSize)
	{
		const int ClampedCell = std::clamp(CellSize, 32, 128);
		OutAtlas.m_CellWidth = ClampedCell;
		OutAtlas.m_CellHeight = ClampedCell;
		OutAtlas.m_Width = ATLAS_COLS * ClampedCell;
		OutAtlas.m_Height = ATLAS_ROWS * ClampedCell;
		OutAtlas.m_vRgba.assign(static_cast<size_t>(OutAtlas.m_Width) * static_cast<size_t>(OutAtlas.m_Height) * 4, 255);

		const SFinishPalette &Palette = FinishPaletteSpec(Geometry.m_FinishId);
		const ColorRGBA BoundBarColor = ColorFromHexRgb(Palette.m_BoundBarHex);

		for(const SKeyPlacement &Placement : Geometry.m_vKeys)
		{
			const int Col = Placement.m_KeyIndex % ATLAS_COLS;
			const int Row = Placement.m_KeyIndex / ATLAS_COLS;
			const int CellX = Col * ClampedCell;
			const int CellY = Row * ClampedCell;

			ColorRGBA CapColor, LegendColor;
			ResolveKeycapPaletteColors(Placement.m_Def, Palette, Placement.m_NormX, CapColor, LegendColor);

			const SKeyBindVisualInfo VisualInfo = QueryBindInfo ? QueryBindInfo(Placement) : SKeyBindVisualInfo{};

			// 整格铺底色并叠加轻微指腹微暗晕影（全格同色消除 UV 内缩边界色差）
			for(int Y = 0; Y < ClampedCell; ++Y)
			{
				const float Ny = (static_cast<float>(Y) + 0.5f) / static_cast<float>(ClampedCell) * 2.0f - 1.0f;
				for(int X = 0; X < ClampedCell; ++X)
				{
					const float Nx = (static_cast<float>(X) + 0.5f) / static_cast<float>(ClampedCell) * 2.0f - 1.0f;
					const float DistSq = Nx * Nx * 0.45f + Ny * Ny * 0.45f;
					const float Shade = 1.0f - std::clamp(DistSq * 0.08f, 0.0f, 0.09f) + (VisualInfo.m_Selected ? 0.06f : 0.0f);
					const size_t Off = (static_cast<size_t>(CellY + Y) * static_cast<size_t>(OutAtlas.m_Width) + static_cast<size_t>(CellX + X)) * 4;
					OutAtlas.m_vRgba[Off + 0] = static_cast<uint8_t>(std::clamp(CapColor.r * Shade * 255.0f, 0.0f, 255.0f));
					OutAtlas.m_vRgba[Off + 1] = static_cast<uint8_t>(std::clamp(CapColor.g * Shade * 255.0f, 0.0f, 255.0f));
					OutAtlas.m_vRgba[Off + 2] = static_cast<uint8_t>(std::clamp(CapColor.b * Shade * 255.0f, 0.0f, 255.0f));
					OutAtlas.m_vRgba[Off + 3] = 255;
				}
			}

			// 按键帽物理纵横比（TopWidth / TopDepth）补偿水平字符步进，杜绝宽键文字变胖。
			const float Aspect = std::max(0.75f, Placement.m_TopWidth / std::max(0.16f, Placement.m_TopDepth));
			const float CellF = static_cast<float>(ClampedCell);
			const float BaseScale = CellF / 80.0f;

			std::string MainStr = LegendMode == ELegendMode::DDNET_CFG ? CompactCfgName(Placement) : Placement.m_Def.m_Label;
			std::string SubStr = (LegendMode == ELegendMode::STANDARD) ? Placement.m_Def.m_SubLabel : "";

			const std::string MainTokens = EncodeDisplayTokens(MainStr);
			const std::string SubTokens = EncodeDisplayTokens(SubStr);

			if(LegendMode != ELegendMode::COMPACT)
			{
				if(!SubTokens.empty())
				{
					const float SubScaleY = 1.75f * BaseScale;
					const float SubScaleX = SubScaleY / Aspect;
					DrawCrispLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellF * 0.14f, CellF * 0.16f, SubScaleX, SubScaleY, SubTokens, LegendColor.WithMultipliedAlpha(0.86f));

					const float MainScaleY = 2.65f * BaseScale;
					const float MainScaleX = MainScaleY / Aspect;
					DrawCrispLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellF * 0.15f, CellF * 0.46f, MainScaleX, MainScaleY, MainTokens, LegendColor);
				}
				else
				{
					float MainScaleY = MainTokens.size() <= 1 ? (3.55f * BaseScale) : (MainTokens.size() <= 3 ? (2.55f * BaseScale) : (2.05f * BaseScale));
					float MainScaleX = MainScaleY / Aspect;
					const float TextW = static_cast<float>(MainTokens.size()) * 6.2f * MainScaleX;
					if(TextW > CellF * 0.78f)
					{
						const float Shrink = (CellF * 0.78f) / std::max(1.0f, TextW);
						MainScaleX *= Shrink;
						MainScaleY *= Shrink;
					}
					const float DrawW = static_cast<float>(MainTokens.size()) * 6.2f * MainScaleX - 1.2f * MainScaleX;
					const float DrawH = 7.0f * MainScaleY;
					const float Ox = MainTokens.size() <= 1 ? (CellF - DrawW) * 0.5f : CellF * 0.14f;
					const float Oy = MainTokens.size() <= 1 ? (CellF - DrawH) * 0.44f : CellF * 0.22f;
					DrawCrispLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, Ox, Oy, MainScaleX, MainScaleY, MainTokens, LegendColor);
				}
			}
			else
			{
				// 极简模式只画小字角标或定位点
				const float SmallScaleY = 1.65f * BaseScale;
				const float SmallScaleX = SmallScaleY / Aspect;
				DrawCrispLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellF * 0.14f, CellF * 0.18f, SmallScaleX, SmallScaleY, MainTokens, LegendColor.WithMultipliedAlpha(0.75f));
			}

			// F / J 触觉盲文定位凸条
			if(Placement.m_Def.m_HomingBar)
			{
				const float BarW = CellF * 0.28f;
				const float BarH = CellF * 0.045f;
				FillRoundedBar(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, (CellF - BarW) * 0.5f, CellF * 0.80f, BarW, BarH, LegendColor, 0.75f);
			}

			// 已绑定高亮指示条（底边能量条）与多指令圆点提示
			if(VisualInfo.m_Bound)
			{
				const float BarW = CellF * 0.56f;
				const float BarH = CellF * 0.085f;
				FillRoundedBar(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, (CellF - BarW) * 0.5f, CellF * 0.86f, BarW, BarH, BoundBarColor, 0.96f);
				if(VisualInfo.m_MultiCommand)
					FillRoundedBar(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellF * 0.78f, CellF * 0.14f, CellF * 0.10f, CellF * 0.10f, BoundBarColor, 0.96f);
			}
		}
	}
} // namespace qm_keyboard3d
