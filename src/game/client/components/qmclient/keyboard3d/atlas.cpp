#include "atlas.h"

#include <base/str.h>

#include <engine/keys.h>

#include <ft2build.h>
#include FT_FREETYPE_H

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

		// 紧凑 5x7 像素位图回退表（无外部 TTF 字体数据时的零依赖兜底路径）。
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
			{1, {0x04, 0x0E, 0x1F, 0x04, 0x04, 0x04, 0x04}},
			{2, {0x04, 0x04, 0x04, 0x04, 0x1F, 0x0E, 0x04}},
			{3, {0x04, 0x08, 0x10, 0x1F, 0x10, 0x08, 0x04}},
			{4, {0x04, 0x02, 0x01, 0x1F, 0x01, 0x02, 0x04}},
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

		enum class EArrowDir
		{
			NONE = 0,
			UP,
			DOWN,
			LEFT,
			RIGHT,
		};

		struct SResolvedLegend
		{
			std::string m_Primary;
			std::string m_Secondary;
			EArrowDir m_ArrowDir = EArrowDir::NONE;
			EArrowDir m_SecondaryArrowDir = EArrowDir::NONE;
			bool m_IsSpaceBar = false;
		};

		void BlendPixel(std::vector<uint8_t> &vRgba, int AtlasW, int X, int Y, const ColorRGBA &Color, float Alpha)
		{
			if(X < 0 || Y < 0 || X >= AtlasW || Alpha <= 0.001f)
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

		void DrawInsetBorder(std::vector<uint8_t> &vRgba, int AtlasW, int CellX, int CellY, float CellW, float CellH, float Aspect, const ColorRGBA &Color, float Opacity)
		{
			const float InsetY = CellH * 0.085f;
			const float InsetX = std::max(2.0f, InsetY / std::max(0.65f, Aspect));
			const float ThickY = std::max(2.5f, CellH * 0.042f);
			const float ThickX = std::max(2.0f, ThickY / std::max(0.65f, Aspect));
			const float InnerW = std::max(1.0f, CellW - InsetX * 2.0f);
			const float InnerH = std::max(1.0f, CellH - InsetY * 2.0f);

			FillRoundedBar(vRgba, AtlasW, CellX, CellY, InsetX, InsetY, InnerW, ThickY, Color, Opacity);
			FillRoundedBar(vRgba, AtlasW, CellX, CellY, InsetX, CellH - InsetY - ThickY, InnerW, ThickY, Color, Opacity);
			FillRoundedBar(vRgba, AtlasW, CellX, CellY, InsetX, InsetY + ThickY, ThickX, std::max(0.0f, InnerH - ThickY * 2.0f), Color, Opacity);
			FillRoundedBar(vRgba, AtlasW, CellX, CellY, CellW - InsetX - ThickX, InsetY + ThickY, ThickX, std::max(0.0f, InnerH - ThickY * 2.0f), Color, Opacity);
		}

		float DistToSegment(vec2 P, vec2 A, vec2 B)
		{
			const vec2 Pa = P - A;
			const vec2 Ba = B - A;
			const float Denom = dot(Ba, Ba);
			const float H = Denom > 1e-6f ? std::clamp(dot(Pa, Ba) / Denom, 0.0f, 1.0f) : 0.0f;
			return length(Pa - Ba * H);
		}

		// 抗锯齿矢量箭头（用于方向键与小键盘副字符，与宽高比解耦，不变形）。
		void DrawVectorArrow(std::vector<uint8_t> &vRgba, int AtlasW, int CellX, int CellY, int CellW, int CellH, float Cx, float Cy, float SizePx, float Aspect, EArrowDir Dir, const ColorRGBA &Color, float Opacity)
		{
			if(Dir == EArrowDir::NONE)
				return;
			const float Half = SizePx * 0.42f;
			const float Head = SizePx * 0.28f;
			const float StrokeR = std::max(1.25f, SizePx * 0.085f);

			const auto RotatePt = [&](vec2 P) -> vec2 {
				vec2 R = P;
				if(Dir == EArrowDir::RIGHT)
					R = vec2(-P.y, P.x);
				else if(Dir == EArrowDir::DOWN)
					R = vec2(-P.x, -P.y);
				else if(Dir == EArrowDir::LEFT)
					R = vec2(P.y, -P.x);
				return vec2(Cx + R.x / std::max(0.65f, Aspect), Cy + R.y);
			};

			const vec2 S0 = RotatePt(vec2(0.0f, Half));
			const vec2 Tip = RotatePt(vec2(0.0f, -Half));
			const vec2 WingL = RotatePt(vec2(-Head, -Half + Head));
			const vec2 WingR = RotatePt(vec2(Head, -Half + Head));

			const int BoundR = static_cast<int>(std::ceil(SizePx * 0.7f + StrokeR + 2.0f));
			const int XMin = std::max(0, static_cast<int>(std::floor(Cx)) - BoundR);
			const int XMax = std::min(CellW - 1, static_cast<int>(std::ceil(Cx)) + BoundR);
			const int YMin = std::max(0, static_cast<int>(std::floor(Cy)) - BoundR);
			const int YMax = std::min(CellH - 1, static_cast<int>(std::ceil(Cy)) + BoundR);

			for(int Y = YMin; Y <= YMax; ++Y)
			{
				for(int X = XMin; X <= XMax; ++X)
				{
					// 在非均匀宽高比下把像素差值拉回各向同性距离空间
					const vec2 P(static_cast<float>(X) + 0.5f, static_cast<float>(Y) + 0.5f);
					const vec2 IsoP(Cx + (P.x - Cx) * std::max(0.65f, Aspect), P.y);
					const vec2 IsoS0(Cx + (S0.x - Cx) * std::max(0.65f, Aspect), S0.y);
					const vec2 IsoTip(Cx + (Tip.x - Cx) * std::max(0.65f, Aspect), Tip.y);
					const vec2 IsoWL(Cx + (WingL.x - Cx) * std::max(0.65f, Aspect), WingL.y);
					const vec2 IsoWR(Cx + (WingR.x - Cx) * std::max(0.65f, Aspect), WingR.y);

					const float D = std::min({
						DistToSegment(IsoP, IsoS0, IsoTip),
						DistToSegment(IsoP, IsoWL, IsoTip),
						DistToSegment(IsoP, IsoWR, IsoTip),
					});
					const float Cov = std::clamp(StrokeR + 0.75f - D, 0.0f, 1.0f);
					if(Cov > 0.01f)
						BlendPixel(vRgba, AtlasW, CellX + X, CellY + Y, Color, Cov * Opacity);
				}
			}
		}

		// 回退位图字体渲染（无 TTF 时保持干净可用）。
		void DrawBitmapLegend(std::vector<uint8_t> &vRgba, int AtlasW, int CellX, int CellY, float OriginX, float OriginY, float ScaleX, float ScaleY, const std::string &Text, const ColorRGBA &Color, float Opacity)
		{
			if(Text.empty())
				return;
			const float StepX = 6.2f * ScaleX;
			for(size_t ChIdx = 0; ChIdx < Text.size(); ++ChIdx)
			{
				const char Ch = Text[ChIdx];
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
							const float SubX = 1.0f - std::abs((Gx - (static_cast<float>(Col) + 0.5f)) * 0.5f);
							const float SubY = 1.0f - std::abs((Gy - (static_cast<float>(Row) + 0.5f)) * 0.5f);
							const float Cov = std::clamp(SubX * SubY, 0.72f, 1.0f);
							BlendPixel(vRgba, AtlasW, X, Y, Color, Cov * Opacity);
						}
					}
				}
			}
		}

		class CKeycapFontRasterizer
		{
		public:
			CKeycapFontRasterizer(
				const uint8_t *pFontData,
				size_t FontDataSize,
				const uint8_t *pFallbackFontData,
				size_t FallbackFontDataSize,
				int MainFaceIndex = 0,
				int FallbackFaceIndex = -1)
			{
				if(pFontData == nullptr || FontDataSize == 0)
					return;
				if(FT_Init_FreeType(&m_Library) != 0)
				{
					m_Library = nullptr;
					return;
				}
				if(FT_New_Memory_Face(m_Library, pFontData, static_cast<FT_Long>(FontDataSize), std::max(0, MainFaceIndex), &m_Face) != 0)
				{
					m_Face = nullptr;
					FT_Done_FreeType(m_Library);
					m_Library = nullptr;
					return;
				}
				FT_Select_Charmap(m_Face, FT_ENCODING_UNICODE);

				if(pFallbackFontData != nullptr && FallbackFontDataSize > 0)
				{
					if(FallbackFaceIndex >= 0)
					{
						if(FT_New_Memory_Face(m_Library, pFallbackFontData, static_cast<FT_Long>(FallbackFontDataSize), FallbackFaceIndex, &m_FallbackFace) != 0)
							m_FallbackFace = nullptr;
					}
					else
					{
						FT_Face ProbeFace = nullptr;
						if(FT_New_Memory_Face(m_Library, pFallbackFontData, static_cast<FT_Long>(FallbackFontDataSize), 0, &ProbeFace) == 0)
						{
							const FT_Long NumFaces = std::max<FT_Long>(1, ProbeFace->num_faces);
							FT_Long BestIdx = 0;
							for(FT_Long i = 0; i < NumFaces; ++i)
							{
								FT_Face Candidate = (i == 0) ? ProbeFace : nullptr;
								if(i > 0 && FT_New_Memory_Face(m_Library, pFallbackFontData, static_cast<FT_Long>(FallbackFontDataSize), i, &Candidate) != 0)
									continue;
								const char *pFamily = Candidate->family_name != nullptr ? Candidate->family_name : "";
								const char *pStyle = Candidate->style_name != nullptr ? Candidate->style_name : "";
								const bool IsSc = str_find_nocase(pFamily, " SC") != nullptr || str_comp_nocase(pStyle, "SC") == 0;
								if(i > 0)
									FT_Done_Face(Candidate);
								if(IsSc)
								{
									BestIdx = i;
									break;
								}
							}
							if(BestIdx == 0)
							{
								m_FallbackFace = ProbeFace;
							}
							else
							{
								FT_Done_Face(ProbeFace);
								if(FT_New_Memory_Face(m_Library, pFallbackFontData, static_cast<FT_Long>(FallbackFontDataSize), BestIdx, &m_FallbackFace) != 0)
									m_FallbackFace = nullptr;
							}
						}
					}
					if(m_FallbackFace != nullptr)
						FT_Select_Charmap(m_FallbackFace, FT_ENCODING_UNICODE);
				}
			}

			~CKeycapFontRasterizer()
			{
				if(m_FallbackFace != nullptr)
					FT_Done_Face(m_FallbackFace);
				if(m_Face != nullptr)
					FT_Done_Face(m_Face);
				if(m_Library != nullptr)
					FT_Done_FreeType(m_Library);
			}

			bool IsReady() const { return m_Library != nullptr && m_Face != nullptr; }

			float MeasureWidth(const std::string &Text, float PixelH, float Aspect) const
			{
				if(!IsReady() || Text.empty())
					return 0.0f;
				const FT_UInt PxH = static_cast<FT_UInt>(std::max(6.0f, std::round(PixelH)));
				if(!PrepareFace(m_Face, PxH, Aspect))
					return 0.0f;
				if(m_FallbackFace != nullptr)
					PrepareFace(m_FallbackFace, PxH, Aspect);

				float TotalW = 0.0f;
				const char *pCursor = Text.c_str();
				while(*pCursor != '\0')
				{
					const int Cp = str_utf8_decode(&pCursor);
					if(Cp == 0)
						break;
					if(Cp < 0)
						continue;
					FT_Face Face = ResolveFace(static_cast<FT_ULong>(Cp));
					if(FT_Load_Char(Face, static_cast<FT_ULong>(Cp), FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0)
						TotalW += static_cast<float>(Face->glyph->advance.x) / 64.0f;
				}
				return TotalW;
			}

			void DrawString(
				std::vector<uint8_t> &vRgba,
				int AtlasW,
				int CellX,
				int CellY,
				int CellW,
				int CellH,
				float OriginX,
				float OriginY,
				float PixelH,
				float Aspect,
				const std::string &Text,
				const ColorRGBA &Color,
				float Opacity,
				bool AlignRight = false) const
			{
				if(!IsReady() || Text.empty())
					return;
				const FT_UInt PxH = static_cast<FT_UInt>(std::max(6.0f, std::round(PixelH)));
				if(!PrepareFace(m_Face, PxH, Aspect))
					return;
				if(m_FallbackFace != nullptr)
					PrepareFace(m_FallbackFace, PxH, Aspect);

				const float TotalW = MeasureWidth(Text, PixelH, Aspect);
				float PenX = AlignRight ? (OriginX - TotalW) : OriginX;
				const float Ascender = static_cast<float>(m_Face->size->metrics.ascender) / 64.0f;
				const float BaselineY = OriginY + Ascender * 0.86f;

				const char *pCursor = Text.c_str();
				while(*pCursor != '\0')
				{
					const int Cp = str_utf8_decode(&pCursor);
					if(Cp == 0)
						break;
					if(Cp < 0)
						continue;
					FT_Face Face = ResolveFace(static_cast<FT_ULong>(Cp));
					if(FT_Load_Char(Face, static_cast<FT_ULong>(Cp), FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0)
						continue;
					const FT_GlyphSlot Slot = Face->glyph;
					const FT_Bitmap &Bmp = Slot->bitmap;
					const int DrawX0 = static_cast<int>(std::round(PenX)) + Slot->bitmap_left;
					const int DrawY0 = static_cast<int>(std::round(BaselineY)) - Slot->bitmap_top;

					for(unsigned int Row = 0; Row < Bmp.rows; ++Row)
					{
						const int Py = DrawY0 + static_cast<int>(Row);
						if(Py < 0 || Py >= CellH)
							continue;
						for(unsigned int Col = 0; Col < Bmp.width; ++Col)
						{
							const int Px = DrawX0 + static_cast<int>(Col);
							if(Px < 0 || Px >= CellW)
								continue;
							const uint8_t CovByte = Bmp.buffer[Row * static_cast<unsigned int>(std::abs(Bmp.pitch)) + Col];
							if(CovByte == 0)
								continue;
							const float Cov = (static_cast<float>(CovByte) / 255.0f) * Opacity;
							BlendPixel(vRgba, AtlasW, CellX + Px, CellY + Py, Color, Cov);
						}
					}
					PenX += static_cast<float>(Slot->advance.x) / 64.0f;
				}
			}

		private:
			bool PrepareFace(FT_Face Face, FT_UInt PxH, float Aspect) const
			{
				if(Face == nullptr)
					return false;
				if(FT_Set_Pixel_Sizes(Face, 0, PxH) != 0)
					return false;
				// 用矢量仿射变换做非均匀宽键水平压缩，避免整数字号 PxW >= 4 下限把空格键字符压糊。
				const double ScaleX = 1.0 / std::max(0.75, static_cast<double>(Aspect));
				FT_Matrix Mat{};
				Mat.xx = static_cast<FT_Fixed>(std::round(ScaleX * 65536.0));
				Mat.xy = 0;
				Mat.yx = 0;
				Mat.yy = 65536;
				FT_Set_Transform(Face, &Mat, nullptr);
				return true;
			}

			static bool IsCjkCodepoint(FT_ULong Cp)
			{
				return (Cp >= 0x2E80 && Cp <= 0x9FFF) ||
				       (Cp >= 0xF900 && Cp <= 0xFAFF) ||
				       (Cp >= 0x3000 && Cp <= 0x30FF) ||
				       (Cp >= 0xFF00 && Cp <= 0xFFEF) ||
				       (Cp >= 0xAC00 && Cp <= 0xD7AF);
			}

			FT_Face ResolveFace(FT_ULong Codepoint) const
			{
				if(IsCjkCodepoint(Codepoint) && m_FallbackFace != nullptr && FT_Get_Char_Index(m_FallbackFace, Codepoint) != 0)
					return m_FallbackFace;
				if(FT_Get_Char_Index(m_Face, Codepoint) != 0)
					return m_Face;
				if(m_FallbackFace != nullptr && FT_Get_Char_Index(m_FallbackFace, Codepoint) != 0)
					return m_FallbackFace;
				return m_Face;
			}

			FT_Library m_Library = nullptr;
			FT_Face m_Face = nullptr;
			FT_Face m_FallbackFace = nullptr;
		};

		std::string ResolveCfgName(const SKeyPlacement &Placement)
		{
			const int K = Placement.m_DdnetKey;
			if(K == KEY_UNKNOWN)
				return "fn";
			if(K == KEY_ESCAPE)
				return "escape";
			if(K == KEY_SPACE)
				return "space";
			if(K == KEY_RETURN)
				return "return";
			if(K == KEY_BACKSPACE)
				return "backspace";
			if(K == KEY_TAB)
				return "tab";
			if(K == KEY_CAPSLOCK)
				return "capslock";
			if(K == KEY_LSHIFT)
				return "lshift";
			if(K == KEY_RSHIFT)
				return "rshift";
			if(K == KEY_LCTRL)
				return "lctrl";
			if(K == KEY_RCTRL)
				return "rctrl";
			if(K == KEY_LALT)
				return "lalt";
			if(K == KEY_RALT)
				return "ralt";
			if(K == KEY_LGUI)
				return "lgui";
			if(K == KEY_UP)
				return "up";
			if(K == KEY_DOWN)
				return "down";
			if(K == KEY_LEFT)
				return "left";
			if(K == KEY_RIGHT)
				return "right";
			if(K == KEY_GRAVE)
				return "grave";
			if(K >= KEY_KP_1 && K <= KEY_KP_9)
			{
				char aBuf[8];
				str_format(aBuf, sizeof(aBuf), "kp_%d", K - KEY_KP_1 + 1);
				return aBuf;
			}
			if(K == KEY_KP_0)
				return "kp_0";
			if(K >= KEY_MOUSE_1 && K <= KEY_MOUSE_9)
			{
				char aBuf[12];
				str_format(aBuf, sizeof(aBuf), "mouse%d", K - KEY_MOUSE_1 + 1);
				return aBuf;
			}
			if(K == KEY_MOUSE_WHEEL_UP)
				return "mousewheelup";
			if(K == KEY_MOUSE_WHEEL_DOWN)
				return "mousewheeldown";
			std::string Lower = Placement.m_Def.m_Label;
			for(char &C : Lower)
			{
				if(C >= 'A' && C <= 'Z')
					C = static_cast<char>(C - 'A' + 'a');
			}
			return Lower;
		}

		EArrowDir ParseArrowUtf8(const std::string &Text)
		{
			if(Text == "\xE2\x86\x91")
				return EArrowDir::UP;
			if(Text == "\xE2\x86\x93")
				return EArrowDir::DOWN;
			if(Text == "\xE2\x86\x90")
				return EArrowDir::LEFT;
			if(Text == "\xE2\x86\x92")
				return EArrowDir::RIGHT;
			return EArrowDir::NONE;
		}

		SResolvedLegend ResolveLegend(const SKeyPlacement &Placement, ELegendMode Mode, EKeyboardModelId ModelId)
		{
			SResolvedLegend Out;
			const std::string &Code = Placement.m_Def.m_Code;
			const float W = Placement.m_Def.m_W;
			const float H = Placement.m_Def.m_H;
			const bool IsNarrow = W <= 1.25f;

			if(Mode == ELegendMode::DDNET_CFG)
			{
				Out.m_Primary = ResolveCfgName(Placement);
				return Out;
			}

			if(Placement.m_IsMouseButton)
			{
				if(Code == "WheelUp")
					Out.m_Primary = "WU ↑";
				else if(Code == "WheelDown")
					Out.m_Primary = "WD ↓";
				else
					Out.m_Primary = Placement.m_Def.m_Label;
				return Out;
			}

			if(Code == "Space")
			{
				Out.m_IsSpaceBar = (Mode == ELegendMode::STANDARD);
				Out.m_Primary = "Space";
				return Out;
			}

			Out.m_ArrowDir = ParseArrowUtf8(Placement.m_Def.m_Label);
			if(Out.m_ArrowDir != EArrowDir::NONE)
				return Out;

			if(Code == "Escape")
				Out.m_Primary = "Esc";
			else if(Code == "Backspace")
				Out.m_Primary = (W < 1.85f) ? "Bksp" : "Backspace";
			else if(Code == "Tab")
				Out.m_Primary = "Tab";
			else if(Code == "CapsLock")
				Out.m_Primary = (W < 1.85f) ? "Caps" : "Caps Lock";
			else if(Code == "Enter" || Code == "NumpadEnter")
				Out.m_Primary = (Code == "NumpadEnter" && H < 2.0f) ? "Ent" : ((IsNarrow && H < 2.0f) ? "Ent" : "Enter");
			else if(Code == "ShiftLeft" || Code == "ShiftRight")
				Out.m_Primary = "Shift";
			else if(Code == "ControlLeft" || Code == "ControlRight")
				Out.m_Primary = "Ctrl";
			else if(Code == "MetaLeft")
				Out.m_Primary = "Win";
			else if(Code == "AltLeft" || Code == "AltRight")
				Out.m_Primary = "Alt";
			else if(Code == "Fn")
				Out.m_Primary = "Fn";
			else if(Code == "Delete")
				Out.m_Primary = "Del";
			else if(Code == "Insert")
				Out.m_Primary = "Ins";
			else if(Code == "Home")
				Out.m_Primary = "Home";
			else if(Code == "End")
				Out.m_Primary = "End";
			else if(Code == "PageUp")
				Out.m_Primary = "PgUp";
			else if(Code == "PageDown")
				Out.m_Primary = "PgDn";
			else if(Code == "PrintScreen")
				Out.m_Primary = "PrtSc";
			else if(Code == "ScrollLock")
				Out.m_Primary = "ScrLk";
			else if(Code == "Pause")
				Out.m_Primary = "Pause";
			else if(Code == "NumLock")
				Out.m_Primary = "Num";
			else
				Out.m_Primary = Placement.m_Def.m_Label;

			if(Mode == ELegendMode::STANDARD)
			{
				const bool HideSubOnKeypad = ModelId == EKeyboardModelId::KEYPAD_LEFT && Code.rfind("Digit", 0) == 0;
				if(!HideSubOnKeypad && !Placement.m_Def.m_SubLabel.empty())
				{
					Out.m_SecondaryArrowDir = ParseArrowUtf8(Placement.m_Def.m_SubLabel);
					if(Out.m_SecondaryArrowDir == EArrowDir::NONE)
						Out.m_Secondary = Placement.m_Def.m_SubLabel;
				}
			}
			return Out;
		}

		std::string FormatBindHint(const char *pHint, float KeyW)
		{
			if(pHint == nullptr || pHint[0] == '\0')
				return {};
			const char *pStart = pHint[0] == '+' ? (pHint + 1) : pHint;
			const float MaxCols = KeyW >= 4.0f ? 32.0f : (KeyW >= 1.5f ? 17.0f : 11.5f);

			std::string Clean;
			float UsedCols = 0.0f;
			const char *pCur = pStart;
			bool Truncated = false;
			while(*pCur != '\0')
			{
				const char *pPrev = pCur;
				const int Cp = str_utf8_decode(&pCur);
				if(Cp == 0 || Cp < 0)
					break;
				const float CharCols = Cp >= 0x1100 ? 1.85f : 1.0f;
				if(!Clean.empty() && UsedCols + CharCols > MaxCols)
				{
					// 检查余下是否只剩空白；有实质文本时追加省略尾标，避免像 say /lo 这样生硬断字
					const char *pTail = pPrev;
					while(*pTail == ' ')
						++pTail;
					Truncated = (*pTail != '\0');
					break;
				}
				Clean.append(pPrev, static_cast<size_t>(pCur - pPrev));
				UsedCols += CharCols;
			}
			while(!Clean.empty() && Clean.back() == ' ')
				Clean.pop_back();
			if(Truncated && !Clean.empty())
				Clean += (KeyW >= 1.5f ? "..." : "..");
			return Clean;
		}
	} // namespace

	std::string ResolveKeyDisplayLegend(const SKeyPlacement &Placement, ELegendMode Mode, EKeyboardModelId ModelId)
	{
		if(Placement.m_IsMouseButton && Mode != ELegendMode::DDNET_CFG)
		{
			switch(Placement.m_DdnetKey)
			{
			case KEY_MOUSE_1: return "Mouse 1";
			case KEY_MOUSE_2: return "Mouse 2";
			case KEY_MOUSE_3: return "Mouse 3";
			case KEY_MOUSE_4: return "Mouse 4";
			case KEY_MOUSE_5: return "Mouse 5";
			case KEY_MOUSE_WHEEL_UP: return "Wheel Up";
			case KEY_MOUSE_WHEEL_DOWN: return "Wheel Down";
			default: break;
			}
		}
		const SResolvedLegend Legend = ResolveLegend(Placement, Mode, ModelId);
		if(!Legend.m_Primary.empty())
			return Legend.m_Primary;
		if(Legend.m_IsSpaceBar)
			return "SPACE";
		switch(Legend.m_ArrowDir)
		{
		case EArrowDir::UP: return "UP";
		case EArrowDir::DOWN: return "DOWN";
		case EArrowDir::LEFT: return "LEFT";
		case EArrowDir::RIGHT: return "RIGHT";
		default: break;
		}
		return Placement.m_Def.m_Label;
	}

	void BuildKeycapLegendAtlas(
		const SKeyboardGeometry &Geometry,
		ELegendMode LegendMode,
		const std::function<SKeyBindVisualInfo(const SKeyPlacement &)> &QueryBindInfo,
		SKeycapAtlasData &OutAtlas,
		int CellSize,
		const uint8_t *pFontData,
		size_t FontDataSize,
		const uint8_t *pFallbackFontData,
		size_t FallbackFontDataSize,
		const SOledDisplayInfo *pOledInfo,
		int MainFaceIndex,
		int FallbackFaceIndex)
	{
		const int ClampedCell = std::clamp(CellSize, 32, 512);
		OutAtlas.m_CellWidth = ClampedCell;
		OutAtlas.m_CellHeight = ClampedCell;
		OutAtlas.m_Width = ATLAS_COLS * ClampedCell;
		OutAtlas.m_Height = ATLAS_ROWS * ClampedCell;
		OutAtlas.m_vRgba.assign(static_cast<size_t>(OutAtlas.m_Width) * static_cast<size_t>(OutAtlas.m_Height) * 4, 255);

		const SFinishPalette &Palette = FinishPaletteSpec(Geometry.m_FinishId);
		const ColorRGBA BoundBarColor = ColorFromHexRgb(Palette.m_BoundBarHex);
		const ColorRGBA SelectedRimColor = ColorFromHexRgb(0xf59e0b);

		CKeycapFontRasterizer Font(pFontData, FontDataSize, pFallbackFontData, FallbackFontDataSize, MainFaceIndex, FallbackFaceIndex);
		const bool UseTrueType = Font.IsReady();

		for(const SKeyPlacement &Placement : Geometry.m_vKeys)
		{
			// 鼠标键位不画图集：公模鼠标是实体零件，顶面不放 M1/M2 或 bind 文本。
			// 图集只服务键盘键帽，鼠标那几个键位仅用于拾取与检视列表。
			if(Placement.m_IsMouseButton)
				continue;

			const int CellX = std::clamp(static_cast<int>(std::floor(Placement.m_UvU0 * static_cast<float>(OutAtlas.m_Width))), 0, OutAtlas.m_Width - 1);
			const int CellY = std::clamp(static_cast<int>(std::floor(Placement.m_UvV0 * static_cast<float>(OutAtlas.m_Height))), 0, OutAtlas.m_Height - 1);
			const int CellX1 = std::clamp(static_cast<int>(std::ceil(Placement.m_UvU1 * static_cast<float>(OutAtlas.m_Width))), CellX + 1, OutAtlas.m_Width);
			const int CellY1 = std::clamp(static_cast<int>(std::ceil(Placement.m_UvV1 * static_cast<float>(OutAtlas.m_Height))), CellY + 1, OutAtlas.m_Height);
			const int CellW = CellX1 - CellX;
			const int CellH = CellY1 - CellY;

			ColorRGBA CapColor, LegendColor;
			ResolveKeycapPaletteColors(Placement.m_Def, Palette, Placement.m_NormX, CapColor, LegendColor);
			const SKeyBindVisualInfo VisualInfo = QueryBindInfo ? QueryBindInfo(Placement) : SKeyBindVisualInfo{};

			// 双色注塑键帽指腹微凹晕影 + 顶边柔光唇边（复刻 Keyboards-main 的 paintDynamicKeycapTexture）
			for(int Y = 0; Y < CellH; ++Y)
			{
				const float Fy = (static_cast<float>(Y) + 0.5f) / static_cast<float>(CellH);
				const float TopLipBoost = Fy < 0.14f ? (1.0f - Fy / 0.14f) * 0.08f : (Fy > 0.88f ? -((Fy - 0.88f) / 0.12f) * 0.11f : 0.0f);
				for(int X = 0; X < CellW; ++X)
				{
					const float Fx = (static_cast<float>(X) + 0.5f) / static_cast<float>(CellW);
					const float Nx = Fx * 2.0f - 1.0f;
					const float Dist = std::hypot(Nx, (Fy - 0.54f) * 2.0f);
					const float DishShade = 0.87f + std::clamp(Dist * 0.21f, 0.0f, 0.21f);
					const float Shade = DishShade + TopLipBoost + (VisualInfo.m_Selected ? 0.05f : 0.0f);
					const size_t Off = (static_cast<size_t>(CellY + Y) * static_cast<size_t>(OutAtlas.m_Width) + static_cast<size_t>(CellX + X)) * 4;
					OutAtlas.m_vRgba[Off + 0] = static_cast<uint8_t>(std::clamp(CapColor.r * Shade * 255.0f, 0.0f, 255.0f));
					OutAtlas.m_vRgba[Off + 1] = static_cast<uint8_t>(std::clamp(CapColor.g * Shade * 255.0f, 0.0f, 255.0f));
					OutAtlas.m_vRgba[Off + 2] = static_cast<uint8_t>(std::clamp(CapColor.b * Shade * 255.0f, 0.0f, 255.0f));
					OutAtlas.m_vRgba[Off + 3] = 255;
				}
			}

			const float PhysAspect = std::max(0.65f, Placement.m_TopWidth / std::max(0.16f, Placement.m_TopDepth));
			const float CellWF = static_cast<float>(CellW);
			const float CellHF = static_cast<float>(CellH);
			const float TexelAspect = CellWF / std::max(1.0f, CellHF);
			// 行打包后 PhysAspect / TexelAspect 接近 1:1，确保空格/Shift/Enter 等宽键像素各向同性不拉伸模糊
			const float Aspect = std::max(0.65f, PhysAspect / TexelAspect);
			const float PadY = CellHF * 0.14f;
			const float PadX = std::max(CellHF * 0.14f / Aspect, 3.0f);
			const float BarThickness = std::max(2.5f, CellHF * 0.036f);

			const int MultiCount = VisualInfo.m_CommandCount > 1 ? VisualInfo.m_CommandCount : (VisualInfo.m_MultiCommand ? 2 : 1);
			const bool HasMultiBadge = VisualInfo.m_Bound && MultiCount > 1;
			std::string MultiBadgeText;
			float MultiReserveW = 0.0f;
			if(HasMultiBadge)
			{
				MultiBadgeText = "+" + std::to_string(MultiCount);
				MultiReserveW = UseTrueType ? (Font.MeasureWidth(MultiBadgeText, CellHF * 0.125f, Aspect) + CellHF * 0.10f) : (CellHF * 0.24f / Aspect);
			}

			// 选中态琥珀描边框或已绑定底部状态灯条
			if(VisualInfo.m_Selected)
			{
				DrawInsetBorder(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellWF, CellHF, Aspect, SelectedRimColor, 0.96f);
			}
			else if(VisualInfo.m_Bound)
			{
				FillRoundedBar(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, PadX, CellHF - CellHF * 0.120f, std::max(4.0f, CellWF - PadX * 2.0f), BarThickness, BoundBarColor, 0.95f);
			}
			if(HasMultiBadge && LegendMode != ELegendMode::COMPACT)
			{
				if(UseTrueType)
				{
					Font.DrawString(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellW, CellH, CellWF - PadX, CellHF - CellHF * 0.275f, CellHF * 0.118f, Aspect, MultiBadgeText, BoundBarColor, 0.94f, true);
				}
				else
				{
					const float BadgeScaleY = 1.25f * (CellHF / 80.0f);
					const float BadgeScaleX = BadgeScaleY / Aspect;
					const float BadgeW = static_cast<float>(MultiBadgeText.size()) * 6.2f * BadgeScaleX;
					DrawBitmapLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellWF - PadX - BadgeW, CellHF - CellHF * 0.26f, BadgeScaleX, BadgeScaleY, MultiBadgeText, BoundBarColor, 0.94f);
				}
			}

			const SResolvedLegend Legend = ResolveLegend(Placement, LegendMode, Geometry.m_ModelId);
			const float MaxTextW = std::max(12.0f, CellWF - PadX * 2.0f - ((!Legend.m_Secondary.empty() || Legend.m_SecondaryArrowDir != EArrowDir::NONE) ? (CellHF * 0.24f / Aspect) : 0.0f));

			if(LegendMode == ELegendMode::COMPACT)
			{
				if(Legend.m_ArrowDir != EArrowDir::NONE)
				{
					DrawVectorArrow(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellW, CellH, CellWF * 0.5f, CellHF * 0.48f, CellHF * 0.28f, Aspect, Legend.m_ArrowDir, LegendColor, 0.78f);
				}
				else if(UseTrueType)
				{
					float PxH = CellHF * 0.23f;
					const float W = Font.MeasureWidth(Legend.m_Primary, PxH, Aspect);
					if(W > MaxTextW && W > 1.0f)
						PxH *= MaxTextW / W;
					Font.DrawString(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellW, CellH, PadX, PadY, PxH, Aspect, Legend.m_Primary, LegendColor, 0.78f);
				}
				else
				{
					const float ScaleY = 1.65f * (CellHF / 80.0f);
					DrawBitmapLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, PadX, PadY, ScaleY / Aspect, ScaleY, Legend.m_Primary, LegendColor, 0.78f);
				}
			}
			else if(Legend.m_IsSpaceBar)
			{
				const float BarW = std::min(CellWF * 0.45f, CellHF * 1.45f);
				FillRoundedBar(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, (CellWF - BarW) * 0.5f, CellHF * 0.36f, BarW, BarThickness, VisualInfo.m_Bound ? BoundBarColor : LegendColor, VisualInfo.m_Bound ? 0.94f : 0.32f);
			}
			else if(Legend.m_ArrowDir != EArrowDir::NONE)
			{
				DrawVectorArrow(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellW, CellH, CellWF * 0.5f, CellHF * 0.46f, CellHF * 0.35f, Aspect, Legend.m_ArrowDir, LegendColor, 0.96f);
			}
			else if(UseTrueType)
			{
				const size_t Len = Legend.m_Primary.size();
				const bool IsCfg = LegendMode == ELegendMode::DDNET_CFG;
				float Ratio = IsCfg ? (Len >= 8 ? 0.14f : (Len >= 5 ? 0.17f : 0.22f)) : (Len >= 6 ? 0.185f : (Len >= 3 ? 0.22f : (Len == 2 ? 0.275f : 0.32f)));
				float PxH = CellHF * Ratio;
				const float Measured = Font.MeasureWidth(Legend.m_Primary, PxH, Aspect);
				if(Measured > MaxTextW && Measured > 1.0f)
					PxH = std::max(8.0f, PxH * (MaxTextW / Measured));
				Font.DrawString(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellW, CellH, PadX, PadY, PxH, Aspect, Legend.m_Primary, LegendColor, 0.96f);
			}
			else
			{
				const float BaseScale = CellHF / 80.0f;
				float MainScaleY = Legend.m_Primary.size() <= 1 ? (3.45f * BaseScale) : (Legend.m_Primary.size() <= 3 ? (2.45f * BaseScale) : (1.95f * BaseScale));
				float MainScaleX = MainScaleY / Aspect;
				const float TextW = static_cast<float>(Legend.m_Primary.size()) * 6.2f * MainScaleX;
				if(TextW > MaxTextW && TextW > 1.0f)
				{
					const float Shrink = MaxTextW / TextW;
					MainScaleX *= Shrink;
					MainScaleY *= Shrink;
				}
				DrawBitmapLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, PadX, PadY, MainScaleX, MainScaleY, Legend.m_Primary, LegendColor, 0.96f);
			}

			// 副字符 / Shift 符号 / 小键盘功能标注
			if(Legend.m_SecondaryArrowDir != EArrowDir::NONE)
			{
				DrawVectorArrow(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellW, CellH, CellWF - PadX - (CellHF * 0.08f / Aspect), PadY + CellHF * 0.09f, CellHF * 0.18f, Aspect, Legend.m_SecondaryArrowDir, LegendColor, 0.58f);
			}
			else if(!Legend.m_Secondary.empty())
			{
				if(UseTrueType)
				{
					Font.DrawString(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellW, CellH, CellWF - PadX, PadY + CellHF * 0.01f, CellHF * 0.135f, Aspect, Legend.m_Secondary, LegendColor, 0.58f, true);
				}
				else
				{
					const float SubScaleY = 1.65f * (CellHF / 80.0f);
					const float SubScaleX = SubScaleY / Aspect;
					const float SubW = static_cast<float>(Legend.m_Secondary.size()) * 6.2f * SubScaleX;
					DrawBitmapLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellWF - PadX - SubW, PadY, SubScaleX, SubScaleY, Legend.m_Secondary, LegendColor, 0.58f);
				}
			}

			// F / J 盲文定位凸条（居中留白，避免与键帽底缘 bind 命令文本重叠）
			if(Placement.m_Def.m_HomingBar)
			{
				const float BarW = CellHF * 0.26f / Aspect;
				const float BarH = std::max(2.0f, CellHF * 0.036f);
				FillRoundedBar(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, (CellWF - BarW) * 0.5f, CellHF * 0.56f, BarW, BarH, LegendColor, 0.65f);
			}

			// 已绑定命令微缩标签（底部左侧，自动为多命令徽标留白）
			if(VisualInfo.m_Bound && VisualInfo.m_aBindHint[0] != '\0' && LegendMode != ELegendMode::COMPACT)
			{
				const std::string Hint = FormatBindHint(VisualInfo.m_aBindHint, Placement.m_Def.m_W);
				if(!Hint.empty())
				{
					const float HintMaxW = std::max(10.0f, CellWF - PadX * 2.0f - MultiReserveW);
					if(UseTrueType)
					{
						float HintPxH = CellHF * 0.165f;
						const float W = Font.MeasureWidth(Hint, HintPxH, Aspect);
						if(W > HintMaxW && W > 1.0f)
							HintPxH = std::max(10.0f, HintPxH * (HintMaxW / W));
						Font.DrawString(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, CellW, CellH, PadX, CellHF - CellHF * 0.245f, HintPxH, Aspect, Hint, BoundBarColor, 0.96f);
					}
					else
					{
						const float HintScaleY = 1.35f * (CellHF / 80.0f);
						float HintScaleX = HintScaleY / Aspect;
						const float W = static_cast<float>(Hint.size()) * 6.2f * HintScaleX;
						if(W > HintMaxW && W > 1.0f)
							HintScaleX *= HintMaxW / W;
						DrawBitmapLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, CellX, CellY, PadX, CellHF - CellHF * 0.26f, HintScaleX, HintScaleY, Hint, BoundBarColor, 0.96f);
					}
				}
			}
		}

		// Pro75 顶部 OLED 实时动态像素显示区
		if(Geometry.m_HasOledDisplay && Geometry.m_OledUvU1 > Geometry.m_OledUvU0 && Geometry.m_OledUvV1 > Geometry.m_OledUvV0)
		{
			const int Ox0 = std::clamp(static_cast<int>(std::floor(Geometry.m_OledUvU0 * static_cast<float>(OutAtlas.m_Width))), 0, OutAtlas.m_Width - 1);
			const int Oy0 = std::clamp(static_cast<int>(std::floor(Geometry.m_OledUvV0 * static_cast<float>(OutAtlas.m_Height))), 0, OutAtlas.m_Height - 1);
			const int Ox1 = std::clamp(static_cast<int>(std::ceil(Geometry.m_OledUvU1 * static_cast<float>(OutAtlas.m_Width))), Ox0 + 1, OutAtlas.m_Width);
			const int Oy1 = std::clamp(static_cast<int>(std::ceil(Geometry.m_OledUvV1 * static_cast<float>(OutAtlas.m_Height))), Oy0 + 1, OutAtlas.m_Height);
			const int Ow = Ox1 - Ox0;
			const int Oh = Oy1 - Oy0;
			for(int Y = 0; Y < Oh; ++Y)
			{
				for(int X = 0; X < Ow; ++X)
				{
					const size_t Off = (static_cast<size_t>(Oy0 + Y) * static_cast<size_t>(OutAtlas.m_Width) + static_cast<size_t>(Ox0 + X)) * 4;
					OutAtlas.m_vRgba[Off + 0] = 10;
					OutAtlas.m_vRgba[Off + 1] = 14;
					OutAtlas.m_vRgba[Off + 2] = 22;
					OutAtlas.m_vRgba[Off + 3] = 255;
				}
			}
			const float OwF = static_cast<float>(Ow);
			const float OhF = static_cast<float>(Oh);
			FillRoundedBar(OutAtlas.m_vRgba, OutAtlas.m_Width, Ox0, Oy0, 0.0f, 0.0f, OwF, std::max(2.0f, OhF * 0.06f), BoundBarColor, 0.65f);
			FillRoundedBar(OutAtlas.m_vRgba, OutAtlas.m_Width, Ox0, Oy0, OhF * 0.14f, OhF * 0.50f, OwF - OhF * 0.28f, std::max(2.0f, OhF * 0.03f), BoundBarColor, 0.45f);
			const ColorRGBA OledInkColor = ColorFromHexRgb(0xf2f7ff);
			const std::string TopLine = (pOledInfo != nullptr && !pOledInfo->m_SelectedKeyLabel.empty()) ? ("KEY: " + pOledInfo->m_SelectedKeyLabel) : "QMSTUDIO";
			const int BoundCnt = pOledInfo != nullptr ? pOledInfo->m_BoundKeyCount : 0;
			const std::string BotLine = std::to_string(BoundCnt) + " BINDS";
			if(UseTrueType)
			{
				Font.DrawString(OutAtlas.m_vRgba, OutAtlas.m_Width, Ox0, Oy0, Ow, Oh, OhF * 0.16f, OhF * 0.14f, OhF * 0.24f, 1.0f, TopLine, OledInkColor, 0.96f);
				Font.DrawString(OutAtlas.m_vRgba, OutAtlas.m_Width, Ox0, Oy0, Ow, Oh, OhF * 0.16f, OhF * 0.60f, OhF * 0.20f, 1.0f, BotLine, BoundBarColor, 0.96f);
			}
			else
			{
				const float S = 1.6f * (OhF / 80.0f);
				DrawBitmapLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, Ox0, Oy0, OhF * 0.16f, OhF * 0.14f, S, S, TopLine, OledInkColor, 0.96f);
				DrawBitmapLegend(OutAtlas.m_vRgba, OutAtlas.m_Width, Ox0, Oy0, OhF * 0.16f, OhF * 0.60f, S, S, BotLine, BoundBarColor, 0.96f);
			}
		}
	}
} // namespace qm_keyboard3d
