#include "mouse_mesh.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

// MouseCAD（tmp/mousecad/src/model/mouseGeometryMath.ts）网格生成层的 1:1 移植。
// 每个 build* 函数对应 TS 里的同名函数：同样的采样密度、同样的倒角、同样的
// Coons 补片与包边，只把 JS 的数组换成了 C++ 的向量。
namespace qm_mouse_mesh
{
	using namespace qm_mouse_shape;

	namespace
	{
		struct SLodRes
		{
			int m_LengthSteps;
			int m_WidthSteps;
			int m_ButtonLenSteps;
			int m_ButtonWidthSteps;
			int m_WheelRadialSteps;
			int m_SkateSegments;
		};

		SLodRes LodConfig(const ELod Lod)
		{
			switch(Lod)
			{
			case ELod::LOW: return {40, 30, 18, 14, 48, 24};
			case ELod::HIGH: return {96, 64, 36, 26, 96, 48};
			case ELod::MEDIUM:
			default: return {68, 48, 28, 20, 72, 36};
			}
		}

		float Length(const vec3 &V)
		{
			return std::sqrt(V.x * V.x + V.y * V.y + V.z * V.z);
		}

		vec3 Norm(const vec3 &V)
		{
			const float L = Length(V);
			return L > 1e-9f ? vec3(V.x / L, V.y / L, V.z / L) : vec3(0.0f, 1.0f, 0.0f);
		}

		float Hypot2(const float A, const float B)
		{
			return std::sqrt(A * A + B * B);
		}

		float Hypot3(const float A, const float B, const float C)
		{
			return std::sqrt(A * A + B * B + C * C);
		}

		// 中心差分求顶面法线（槽底两侧也不翻面）
		vec3 SurfaceNormalAt(const SParams &P, const float T, const float U, const bool Grooves, const bool Wheel)
		{
			constexpr float Eps = 1.0f / 256.0f;
			const vec3 T0 = EvalSurface(P, std::max(0.0f, T - Eps), U, Grooves, Wheel);
			const vec3 T1 = EvalSurface(P, std::min(1.0f, T + Eps), U, Grooves, Wheel);
			const vec3 U0 = EvalSurface(P, T, std::max(-1.0f, U - Eps), Grooves, Wheel);
			const vec3 U1 = EvalSurface(P, T, std::min(1.0f, U + Eps), Grooves, Wheel);
			const vec3 A(U1.x - U0.x, U1.y - U0.y, U1.z - U0.z);
			const vec3 B(T1.x - T0.x, T1.y - T0.y, T1.z - T0.z);
			vec3 N(A.y * B.z - A.z * B.y, A.z * B.x - A.x * B.z, A.x * B.y - A.y * B.x);
			const float L = Length(N);
			if(L <= 1e-9f)
				return vec3(0.0f, 1.0f, 0.0f);
			N = vec3(N.x / L, N.y / L, N.z / L);
			return N.y < 0.0f ? vec3(-N.x, -N.y, -N.z) : N;
		}

		// 等距（弧长比例）UV：1 UV 单位 = 135mm，侧壁与顶面同密度，没有接缝拉伸。
		void UnifiedShellUv(const SParams &P, const float UParam, const float TParam,
			const float Px, const float Py, const float Pz, float &OutU, float &OutV)
		{
			const float SpineH = EvalSpineHeight(P, TParam);
			const float AbsX = std::abs(Px);
			const float Dy = std::max(0.0f, SpineH - Py);
			const float HalfArc = 0.55f * Hypot2(AbsX, Dy) + 0.45f * (AbsX + Dy);
			const float SignedArc = UParam < 0.0f ? -HalfArc : HalfArc;
			constexpr float UvSpanMm = 135.0f;
			OutU = Clamp(0.5f + SignedArc / UvSpanMm, 0.01f, 0.99f);
			OutV = Clamp(0.5f + Pz / UvSpanMm, 0.01f, 0.99f);
		}

		// 分割「下裙 / 包边」与「左右键上盖」的分型腰线：与 mouse_shape 的同名函数一致，
		// 这里只是包装一下参数顺序。
		float BeltY(const SParams &P, const float T, const float U)
		{
			return ButtonBeltY(P, T, U);
		}

		// 二分：顶面高度在纵向 T 处跨过分型腰线（+Clearance）的外侧 |U|
		float OuterUAtBelt(const SParams &P, const bool Right, const float T, const float Clearance)
		{
			return SolveOuterUAtBelt(P, Right, T, Clearance);
		}

		// 二分：纵向 T 处顶面高度等于腰线（+Clearance）的 |U|，用于贴壁采样
		float BeltUAtT(const SParams &P, const bool Right, const float T, const float Clearance)
		{
			const float Sign = Right ? 1.0f : -1.0f;
			const float InnerMin = InnerButtonEdgeU(T) + 0.01f;
			float Lo = InnerMin;
			float Hi = 0.985f;
			for(int i = 0; i < 12; ++i)
			{
				const float Mid = 0.5f * (Lo + Hi);
				const vec3 Pt = EvalSurface(P, T, Sign * Mid, false, false);
				if(Pt.y > BeltY(P, T, Sign * Mid) + Clearance)
					Lo = Mid;
				else
					Hi = Mid;
			}
			return Clamp(Lo, InnerMin, 0.975f);
		}

		// 二分：后缘分型线在 |U| 处的纵向位置（= SplitSeamCurveT）
		// 二分：后端外角 |U|（在 seam 处顶面正好等于腰线 +Clearance）
		float OuterUAtSeam(const SParams &P, const bool Right, const float Clearance)
		{
			const float Sign = Right ? 1.0f : -1.0f;
			float Lo = 0.25f;
			float Hi = 0.985f;
			for(int i = 0; i < 14; ++i)
			{
				const float Mid = 0.5f * (Lo + Hi);
				const float U = Sign * Mid;
				const float SeamT = SplitSeamCurveT(P, U);
				const vec3 Pt = EvalSurface(P, SeamT, U, false, false);
				if(Pt.y > BeltY(P, SeamT, U) + Clearance)
					Lo = Mid;
				else
					Hi = Mid;
			}
			return Clamp(Lo, 0.35f, 0.975f);
		}

		struct SBeltSample
		{
			float m_X = 0.0f, m_Y = 0.0f, m_Z = 0.0f;
			float m_T = 0.0f, m_U = 0.0f;
			float m_Nx = 0.0f, m_Nz = -1.0f;
		};

		// 沿一侧（左/右）的分型腰线等弧长采样：前尖 -> 后外角。
		std::vector<SBeltSample> SampleSideBelt(const SParams &P, const bool Right, const float Clearance, const int SampleCount)
		{
			const float Sign = Right ? 1.0f : -1.0f;
			const float FrontLipT = SolveFrontLipT(P, Clearance);
			const float OuterAtSeam = OuterUAtSeam(P, Right, Clearance);
			const float RearSeamT = SplitSeamCurveT(P, Sign * OuterAtSeam);

			constexpr int DenseN = 180;
			struct SDense
			{
				float m_X, m_Y, m_Z, m_T, m_U, m_S;
			};
			std::vector<SDense> vRaw;
			vRaw.reserve(DenseN + 1);
			float AccumS = 0.0f;

			for(int i = 0; i <= DenseN; ++i)
			{
				const float F = static_cast<float>(i) / static_cast<float>(DenseN);
				const float T = Lerp(FrontLipT, RearSeamT, std::pow(F, 2.35f));
				float AbsU;
				if(i == 0)
					AbsU = 0.0f;
				else if(i == DenseN)
					AbsU = OuterAtSeam;
				else
				{
					float Lo = 0.0f;
					float Hi = 0.985f;
					for(int It = 0; It < 14; ++It)
					{
						const float Mid = 0.5f * (Lo + Hi);
						const float UTry = Sign * Mid;
						const vec3 Pt = EvalSurface(P, T, UTry, false, false);
						if(Pt.y > BeltY(P, T, UTry) + Clearance)
							Lo = Mid;
						else
							Hi = Mid;
					}
					AbsU = Lo;
				}
				const float U = Sign * AbsU;
				const vec3 Pt = EvalSurface(P, T, U, false, false);
				if(i > 0)
				{
					const SDense &Prev = vRaw[static_cast<size_t>(i - 1)];
					AccumS += Hypot3(Pt.x - Prev.m_X, Pt.y - Prev.m_Y, Pt.z - Prev.m_Z);
				}
				vRaw.push_back({Pt.x, Pt.y, Pt.z, T, U, AccumS});
			}

			const float TotalLen = std::max(1e-4f, AccumS);
			std::vector<SBeltSample> vOut;
			vOut.reserve(static_cast<size_t>(SampleCount) + 1);
			size_t Cursor = 0;
			for(int K = 0; K <= SampleCount; ++K)
			{
				const float TargetS = K == 0 ? 0.0f : (K == SampleCount ? TotalLen : (static_cast<float>(K) / static_cast<float>(SampleCount)) * TotalLen);
				while(Cursor < static_cast<size_t>(DenseN) - 1 && vRaw[Cursor + 1].m_S < TargetS)
					++Cursor;
				const SDense &P0 = vRaw[Cursor];
				const SDense &P1 = vRaw[std::min<size_t>(DenseN, Cursor + 1)];
				const float Alpha = Clamp((TargetS - P0.m_S) / std::max(1e-6f, P1.m_S - P0.m_S), 0.0f, 1.0f);
				SBeltSample S;
				S.m_X = Lerp(P0.m_X, P1.m_X, Alpha);
				S.m_Y = Lerp(P0.m_Y, P1.m_Y, Alpha);
				S.m_Z = Lerp(P0.m_Z, P1.m_Z, Alpha);
				S.m_T = Lerp(P0.m_T, P1.m_T, Alpha);
				S.m_U = Lerp(P0.m_U, P1.m_U, Alpha);
				vOut.push_back(S);
			}
			return vOut;
		}

		// 整圈分型腰线采样：左后角 -> 前尖 -> 右后角，等弧长且前中略加密。
		std::vector<SBeltSample> SampleBeltline(const SParams &P, const float Clearance, const int SampleCount)
		{
			constexpr int HalfDense = 140;
			const std::vector<SBeltSample> vLeft = SampleSideBelt(P, false, Clearance, HalfDense);
			const std::vector<SBeltSample> vRight = SampleSideBelt(P, true, Clearance, HalfDense);

			struct SDense
			{
				float m_X, m_Y, m_Z, m_T, m_U, m_S;
			};
			std::vector<SDense> vCombined;
			vCombined.reserve(vLeft.size() * 2);
			std::vector<SBeltSample> vOrdered;
			vOrdered.reserve(vLeft.size() * 2 - 1);
			for(size_t i = vLeft.size(); i-- > 0;)
				vOrdered.push_back(vLeft[i]);
			for(size_t i = 1; i < vRight.size(); ++i)
				vOrdered.push_back(vRight[i]);

			float AccumS = 0.0f;
			for(size_t i = 0; i < vOrdered.size(); ++i)
			{
				const SBeltSample &Smp = vOrdered[i];
				if(i > 0)
				{
					const SBeltSample &Prev = vOrdered[i - 1];
					AccumS += Hypot3(Smp.m_X - Prev.m_X, Smp.m_Y - Prev.m_Y, Smp.m_Z - Prev.m_Z);
				}
				vCombined.push_back({Smp.m_X, Smp.m_Y, Smp.m_Z, Smp.m_T, Smp.m_U, AccumS});
			}

			const float TotalLen = std::max(1e-4f, AccumS);
			std::vector<SBeltSample> vResampled;
			vResampled.reserve(static_cast<size_t>(SampleCount) + 1);
			size_t Cursor = 0;
			for(int K = 0; K <= SampleCount; ++K)
			{
				const float Frac = static_cast<float>(K) / static_cast<float>(SampleCount);
				const float Centered = Frac - 0.5f;
				const float TargetFrac = Clamp(0.5f + Centered * (0.82f + 0.72f * std::abs(Centered)), 0.0f, 1.0f);
				const float TargetS = K == 0 ? 0.0f : (K == SampleCount ? TotalLen : TargetFrac * TotalLen);
				while(Cursor < vCombined.size() - 2 && vCombined[Cursor + 1].m_S < TargetS)
					++Cursor;
				const SDense &P0 = vCombined[Cursor];
				const SDense &P1 = vCombined[std::min(vCombined.size() - 1, Cursor + 1)];
				const float Alpha = Clamp((TargetS - P0.m_S) / std::max(1e-6f, P1.m_S - P0.m_S), 0.0f, 1.0f);
				SBeltSample S;
				S.m_X = Lerp(P0.m_X, P1.m_X, Alpha);
				S.m_Y = Lerp(P0.m_Y, P1.m_Y, Alpha);
				S.m_Z = Lerp(P0.m_Z, P1.m_Z, Alpha);
				S.m_T = Lerp(P0.m_T, P1.m_T, Alpha);
				S.m_U = Lerp(P0.m_U, P1.m_U, Alpha);
				vResampled.push_back(S);
			}

			// 水平外法线：切线 (tx, tz) 的右侧法线 (+tz, -tx)
			for(int K = 0; K <= SampleCount; ++K)
			{
				const SBeltSample &Prev = vResampled[static_cast<size_t>(std::max(0, K - 1))];
				const SBeltSample &Next = vResampled[static_cast<size_t>(std::min(SampleCount, K + 1))];
				const float Tx = Next.m_X - Prev.m_X;
				const float Tz = Next.m_Z - Prev.m_Z;
				const float Len = std::max(1e-6f, Hypot2(Tx, Tz));
				vResampled[static_cast<size_t>(K)].m_Nx = Tz / Len;
				vResampled[static_cast<size_t>(K)].m_Nz = -Tx / Len;
			}
			return vResampled;
		}

		// 前唇在 USB-C 高度处的外轮廓 Z（与下裙包边严丝合缝）
		float FrontChinOuterZ(const SParams &P, const float PortY)
		{
			const float FrontLipT = SolveFrontLipT(P, -0.32f);
			const vec3 TopCenter = EvalSurface(P, FrontLipT, 0.0f, false, false);
			const float ZCenter = (P.m_ButtonSplitT - 0.5f) * P.m_Length;
			const float BaseZ = ZCenter + (TopCenter.z - ZCenter) * 0.978f;
			const float S = Clamp((PortY - BASE_LIP_Y_MM) / std::max(0.5f, TopCenter.y - BASE_LIP_Y_MM), 0.0f, 1.0f);
			const float Bulge = 0.52f * std::sin(S * PI);
			return Lerp(BaseZ, TopCenter.z, S) - Bulge;
		}

		// 索引式三角网格构建器（与 TS 的 MeshBuilder 一致）
		struct SMeshBuilder
		{
			std::vector<float> m_vPos;
			std::vector<float> m_vUv;
			std::vector<uint32_t> m_vIdx;

			int AddVertex(const float X, const float Y, const float Z, const float U, const float V)
			{
				const int Id = static_cast<int>(m_vPos.size() / 3);
				m_vPos.push_back(X);
				m_vPos.push_back(Y);
				m_vPos.push_back(Z);
				m_vUv.push_back(U);
				m_vUv.push_back(V);
				return Id;
			}

			void AddTriangle(const int A, const int B, const int C)
			{
				m_vIdx.push_back(static_cast<uint32_t>(A));
				m_vIdx.push_back(static_cast<uint32_t>(B));
				m_vIdx.push_back(static_cast<uint32_t>(C));
			}

			void AddQuad(const int A, const int B, const int C, const int D)
			{
				AddTriangle(A, B, C);
				AddTriangle(A, C, D);
			}

			struct SGridVertex
			{
				float m_X, m_Y, m_Z, m_U, m_V;
			};

			std::vector<std::vector<int>> AddGrid(const int Rows, const int Cols,
				const std::function<SGridVertex(int, int)> &Eval, const bool FlipWinding = false)
			{
				std::vector<std::vector<int>> vGrid;
				vGrid.reserve(static_cast<size_t>(Rows) + 1);
				for(int R = 0; R <= Rows; ++R)
				{
					std::vector<int> vRow;
					vRow.reserve(static_cast<size_t>(Cols) + 1);
					for(int C = 0; C <= Cols; ++C)
					{
						const SGridVertex Vert = Eval(R, C);
						vRow.push_back(AddVertex(Vert.m_X, Vert.m_Y, Vert.m_Z, Vert.m_U, Vert.m_V));
					}
					vGrid.push_back(std::move(vRow));
				}
				for(int R = 0; R < Rows; ++R)
				{
					for(int C = 0; C < Cols; ++C)
					{
						const int A = vGrid[static_cast<size_t>(R)][static_cast<size_t>(C)];
						const int B = vGrid[static_cast<size_t>(R)][static_cast<size_t>(C + 1)];
						const int D = vGrid[static_cast<size_t>(R + 1)][static_cast<size_t>(C)];
						const int E = vGrid[static_cast<size_t>(R + 1)][static_cast<size_t>(C + 1)];
						if(!FlipWinding)
							AddQuad(A, D, E, B);
						else
							AddQuad(A, B, E, D);
					}
				}
				return vGrid;
			}

			// 挤出式倒角实体块：上下平面 + 三段倒角侧壁
			void AddBeveledPad(const std::vector<vec2> &Contour, const float YBottom, const float YTop,
				const float BevelInset = 0.45f, const bool HasUvBounds = false,
				const float MinX = 0.0f, const float MaxX = 1.0f, const float MinZ = 0.0f, const float MaxZ = 1.0f)
			{
				const size_t N = Contour.size();
				if(N < 3)
					return;

				float Cx = 0.0f, Cz = 0.0f;
				for(const vec2 &Pt : Contour)
				{
					Cx += Pt.x;
					Cz += Pt.y;
				}
				Cx /= static_cast<float>(N);
				Cz /= static_cast<float>(N);

				float Area2 = 0.0f;
				for(size_t i = 0; i < N; ++i)
				{
					const vec2 &P0 = Contour[i];
					const vec2 &P1 = Contour[(i + 1) % N];
					Area2 += P0.x * P1.y - P1.x * P0.y;
				}
				std::vector<vec2> vPts = Contour;
				if(Area2 > 0.0f)
					std::reverse(vPts.begin(), vPts.end());

				const auto MapUv = [&](const float X, const float Z, float &OutU, float &OutV) {
					if(HasUvBounds)
					{
						OutU = Clamp((X - MinX) / std::max(1e-4f, MaxX - MinX), 0.0f, 1.0f);
						OutV = Clamp((Z - MinZ) / std::max(1e-4f, MaxZ - MinZ), 0.0f, 1.0f);
					}
					else
					{
						OutU = 0.5f + X * 0.01f;
						OutV = 0.5f + Z * 0.01f;
					}
				};
				const auto InsetContour = [&](const float Inset) {
					std::vector<vec2> vOut;
					vOut.reserve(N);
					for(const vec2 &Pt : vPts)
					{
						const float Dx = Pt.x - Cx;
						const float Dz = Pt.y - Cz;
						const float Dist = std::max(1e-6f, Hypot2(Dx, Dz));
						const float Factor = std::max(0.15f, (Dist - Inset) / Dist);
						vOut.push_back(vec2(Cx + Dx * Factor, Cz + Dz * Factor));
					}
					return vOut;
				};

				const std::vector<vec2> vTop = InsetContour(BevelInset);
				const std::vector<vec2> vBot = InsetContour(BevelInset * 0.45f);
				const float BevelH = std::min((YTop - YBottom) * 0.28f, BevelInset * 0.7f);
				const float YMidTop = YTop - BevelH;
				const float YMidBot = YBottom + BevelH * 0.6f;

				float Cu = 0.0f, Cv = 0.0f;
				MapUv(Cx, Cz, Cu, Cv);
				const int TopCenter = AddVertex(Cx, YTop, Cz, Cu, Cv);
				std::vector<int> vTopRing;
				vTopRing.reserve(N);
				for(size_t i = 0; i < N; ++i)
				{
					float U = 0.0f, V = 0.0f;
					MapUv(vTop[i].x, vTop[i].y, U, V);
					vTopRing.push_back(AddVertex(vTop[i].x, YTop, vTop[i].y, U, V));
				}
				for(size_t i = 0; i < N; ++i)
					AddTriangle(TopCenter, vTopRing[i], vTopRing[(i + 1) % N]);

				const int BotCenter = AddVertex(Cx, YBottom, Cz, Cu, Cv);
				std::vector<int> vBotRing;
				vBotRing.reserve(N);
				for(size_t i = 0; i < N; ++i)
				{
					float U = 0.0f, V = 0.0f;
					MapUv(vBot[i].x, vBot[i].y, U, V);
					vBotRing.push_back(AddVertex(vBot[i].x, YBottom, vBot[i].y, U, V));
				}
				for(size_t i = 0; i < N; ++i)
					AddTriangle(BotCenter, vBotRing[(i + 1) % N], vBotRing[i]);

				std::vector<int> vR0, vR1, vR2, vR3;
				vR0.reserve(N);
				vR1.reserve(N);
				vR2.reserve(N);
				vR3.reserve(N);
				for(size_t i = 0; i < N; ++i)
				{
					const float UEdge = static_cast<float>(i) / static_cast<float>(N);
					vR0.push_back(AddVertex(vTop[i].x, YTop, vTop[i].y, UEdge, 1.0f));
					vR1.push_back(AddVertex(vPts[i].x, YMidTop, vPts[i].y, UEdge, 0.7f));
					vR2.push_back(AddVertex(vPts[i].x, YMidBot, vPts[i].y, UEdge, 0.3f));
					vR3.push_back(AddVertex(vBot[i].x, YBottom, vBot[i].y, UEdge, 0.0f));
				}
				for(size_t i = 0; i < N; ++i)
				{
					const size_t Next = (i + 1) % N;
					AddQuad(vR0[i], vR1[i], vR1[Next], vR0[Next]);
					AddQuad(vR1[i], vR2[i], vR2[Next], vR1[Next]);
					AddQuad(vR2[i], vR3[i], vR3[Next], vR2[Next]);
				}
			}

			// 面积加权平滑法线（与 computeSmoothNormals 一致）
			SRawMesh Build(const char *pPartId, const ERole Role) const
			{
				SRawMesh Out;
				Out.m_PartId = pPartId;
				Out.m_Role = Role;
				Out.m_vPositions = m_vPos;
				Out.m_vUvs = m_vUv;
				Out.m_vIndices = m_vIdx;
				Out.m_vNormals.assign(m_vPos.size(), 0.0f);
				for(size_t i = 0; i + 2 < m_vIdx.size(); i += 3)
				{
					const size_t I0 = static_cast<size_t>(m_vIdx[i]) * 3;
					const size_t I1 = static_cast<size_t>(m_vIdx[i + 1]) * 3;
					const size_t I2 = static_cast<size_t>(m_vIdx[i + 2]) * 3;
					const float Abx = m_vPos[I1 + 0] - m_vPos[I0 + 0];
					const float Aby = m_vPos[I1 + 1] - m_vPos[I0 + 1];
					const float Abz = m_vPos[I1 + 2] - m_vPos[I0 + 2];
					const float Acx = m_vPos[I2 + 0] - m_vPos[I0 + 0];
					const float Acy = m_vPos[I2 + 1] - m_vPos[I0 + 1];
					const float Acz = m_vPos[I2 + 2] - m_vPos[I0 + 2];
					const float Nx = Aby * Acz - Abz * Acy;
					const float Ny = Abz * Acx - Abx * Acz;
					const float Nz = Abx * Acy - Aby * Acx;
					for(const size_t Idx : {I0, I1, I2})
					{
						Out.m_vNormals[Idx + 0] += Nx;
						Out.m_vNormals[Idx + 1] += Ny;
						Out.m_vNormals[Idx + 2] += Nz;
					}
				}
				for(size_t i = 0; i + 2 < Out.m_vNormals.size(); i += 3)
				{
					const float Nx = Out.m_vNormals[i + 0];
					const float Ny = Out.m_vNormals[i + 1];
					const float Nz = Out.m_vNormals[i + 2];
					const float L = Hypot3(Nx, Ny, Nz);
					if(L > 1e-8f)
					{
						Out.m_vNormals[i + 0] = Nx / L;
						Out.m_vNormals[i + 1] = Ny / L;
						Out.m_vNormals[i + 2] = Nz / L;
					}
					else
					{
						Out.m_vNormals[i + 0] = 0.0f;
						Out.m_vNormals[i + 1] = 1.0f;
						Out.m_vNormals[i + 2] = 0.0f;
					}
				}
				return Out;
			}
		};

		// ---- 分型缝密封条 ----
		// MouseCAD 在浏览器里靠内凹的微动支架挡住分型缝，缝里看不到壳体。本库的
		// 下裙顶沿（腰线 -0.32mm）与按键底面外沿（腰线 +0.14mm）之间既有一道
		// 0.46mm 的竖向开口、又有约 1.6mm 的横向台阶：低角度看过去会透过缝看到
		// 下裙内侧的亮色回折唇，读成一个「切口」。
		//
		// 这里按同一套等弧长采样取两条 beltline（下裙顶沿 / 按键底面外沿），
		// 逐段拉成一条斜向暗色胶条，把台阶与开口一起封住。它只在缝里可见，
		// 外轮廓与按键、壳体的任何一条边都不改动。
		SRawMesh BuildSeamGasket(const SParams &P)
		{
			SMeshBuilder Builder;
			constexpr int Steps = 136;
			constexpr float ShellClearance = -0.32f;
			constexpr float ButtonClearance = 0.14f;
			const std::vector<SBeltSample> vInner = SampleBeltline(P, ShellClearance, Steps);
			const std::vector<SBeltSample> vOuter = SampleBeltline(P, ButtonClearance, Steps);

			for(int K = 0; K < Steps; ++K)
			{
				const SBeltSample &A = vInner[static_cast<size_t>(K)];
				const SBeltSample &B = vInner[static_cast<size_t>(K + 1)];
				const SBeltSample &OA = vOuter[static_cast<size_t>(K)];
				const SBeltSample &OB = vOuter[static_cast<size_t>(K + 1)];

				// 按键底面外沿必须真的高于下裙顶沿，否则这一段没有缝可封
				// （前唇整段、鼻端收口处就是这种情况）。
				if(OA.m_Y <= A.m_Y + 1e-3f && OB.m_Y <= B.m_Y + 1e-3f)
					continue;

				const vec3 A0(A.m_X, A.m_Y, A.m_Z);
				const vec3 A1(B.m_X, B.m_Y, B.m_Z);
				const vec3 B0(OA.m_X, std::max(A.m_Y, OA.m_Y), OA.m_Z);
				const vec3 B1(OB.m_X, std::max(B.m_Y, OB.m_Y), OB.m_Z);

				// 朝向缝外（沿 beltline 的水平外法线），保证从缝里看过去是正面
				const vec3 RefN(A.m_Nx, 0.0f, A.m_Nz);
				const vec3 FaceN = cross(A1 - A0, B1 - A0);
				const float UvStep = static_cast<float>(K) / static_cast<float>(Steps);
				const float UvStepNext = static_cast<float>(K + 1) / static_cast<float>(Steps);
				if(dot(FaceN, RefN) >= 0.0f)
				{
					const int I0 = Builder.AddVertex(A0.x, A0.y, A0.z, UvStep, 0.0f);
					const int I1 = Builder.AddVertex(A1.x, A1.y, A1.z, UvStepNext, 0.0f);
					const int I2 = Builder.AddVertex(B1.x, B1.y, B1.z, UvStepNext, 1.0f);
					const int I3 = Builder.AddVertex(B0.x, B0.y, B0.z, UvStep, 1.0f);
					Builder.AddQuad(I0, I1, I2, I3);
				}
				else
				{
					const int I0 = Builder.AddVertex(A0.x, A0.y, A0.z, UvStep, 0.0f);
					const int I1 = Builder.AddVertex(B0.x, B0.y, B0.z, UvStep, 1.0f);
					const int I2 = Builder.AddVertex(B1.x, B1.y, B1.z, UvStepNext, 1.0f);
					const int I3 = Builder.AddVertex(A1.x, A1.y, A1.z, UvStepNext, 0.0f);
					Builder.AddQuad(I0, I1, I2, I3);
				}
			}

			return Builder.Build("seam_gasket", ERole::ACCENT_TRIM);
		}

		// ---- 左右主键：与顶面 100% 齐平的悬浮厚板 + 滚轮圆角切口 ----
		void AddFlushTriggerButtonShell(SMeshBuilder &Builder, const SParams &P, const bool Right,
			const int TSteps, const int USteps, const float Thickness)
		{
			const float Sign = Right ? 1.0f : -1.0f;
			constexpr float BtnClearance = 0.36f;
			constexpr int BeltSteps = 120;
			const std::vector<SBeltSample> vBelt = SampleSideBelt(P, Right, BtnClearance, BeltSteps);

			constexpr float CornerFrac = 0.42f;
			const auto SampleBeltAt = [&](const float Frac, float &OutT, float &OutAbsU) {
				const float IdxF = Clamp(Frac, 0.0f, 1.0f) * static_cast<float>(BeltSteps);
				const int I0 = static_cast<int>(std::floor(IdxF));
				const int I1 = std::min(BeltSteps, I0 + 1);
				const float A = IdxF - static_cast<float>(I0);
				OutT = Lerp(vBelt[static_cast<size_t>(I0)].m_T, vBelt[static_cast<size_t>(I1)].m_T, A);
				OutAbsU = std::max(BUTTON_CENTER_GAP_U,
					Lerp(std::abs(vBelt[static_cast<size_t>(I0)].m_U), std::abs(vBelt[static_cast<size_t>(I1)].m_U), A));
			};

			float FrontInnerT = vBelt[0].m_T;
			const float FrontInnerU = BUTTON_CENTER_GAP_U;
			float FrontOuterT = 0.0f, FrontOuterU = 0.0f;
			SampleBeltAt(CornerFrac, FrontOuterT, FrontOuterU);
			const float RearOuterT = vBelt[static_cast<size_t>(BeltSteps)].m_T - 0.007f;
			const float RearOuterU = std::abs(vBelt[static_cast<size_t>(BeltSteps)].m_U);
			const float RearInnerT = SplitSeamCurveT(P, Sign * BUTTON_CENTER_GAP_U) - 0.007f;
			const float RearInnerU = BUTTON_CENTER_GAP_U;

			const auto EvalFrontEdge = [&](const float S, float &OutT, float &OutAbsU) {
				float T = 0.0f, U = 0.0f;
				SampleBeltAt((1.0f - S) * CornerFrac, T, U);
				OutT = T;
				OutAbsU = std::max(BUTTON_CENTER_GAP_U, U);
			};
			const auto EvalRearEdge = [&](const float S, float &OutT, float &OutAbsU) {
				const float AbsU = Lerp(RearOuterU, RearInnerU, S);
				OutT = SplitSeamCurveT(P, Sign * AbsU) - 0.007f;
				OutAbsU = AbsU;
			};
			const auto EvalOuterEdge = [&](const float Vf, float &OutT, float &OutAbsU) {
				float T = 0.0f, U = 0.0f;
				SampleBeltAt(Lerp(CornerFrac, 1.0f, Vf), T, U);
				OutT = std::min(T, SplitSeamCurveT(P, Sign * U) - 0.007f);
				OutAbsU = U;
			};
			const auto EvalInnerEdge = [&](const float Vf, float &OutT, float &OutAbsU) {
				OutT = Lerp(FrontInnerT, RearInnerT, Vf);
				OutAbsU = InnerButtonEdgeU(OutT);
			};

			struct SBtnPt
			{
				float m_X, m_Y, m_Z, m_U, m_V;
			};
			const auto EvalButtonPt = [&](const int R, const int C, const int Layer) -> SBtnPt {
				const float Vf = static_cast<float>(R) / static_cast<float>(TSteps);
				const float Uf = static_cast<float>(C) / static_cast<float>(USteps);
				const float S = Right ? 1.0f - Uf : Uf;

				float BfT = 0.0f, BfU = 0.0f, BrT = 0.0f, BrU = 0.0f, BoT = 0.0f, BoU = 0.0f, BiT = 0.0f, BiU = 0.0f;
				EvalFrontEdge(S, BfT, BfU);
				EvalRearEdge(S, BrT, BrU);
				EvalOuterEdge(Vf, BoT, BoU);
				EvalInnerEdge(Vf, BiT, BiU);

				const float CT = (1.0f - Vf) * (1.0f - S) * FrontOuterT + (1.0f - Vf) * S * FrontInnerT +
						 Vf * (1.0f - S) * RearOuterT + Vf * S * RearInnerT;
				const float CU = (1.0f - Vf) * (1.0f - S) * FrontOuterU + (1.0f - Vf) * S * FrontInnerU +
						 Vf * (1.0f - S) * RearOuterU + Vf * S * RearInnerU;

				const float TVal = Clamp((1.0f - Vf) * BfT + Vf * BrT + (1.0f - S) * BoT + S * BiT - CT, 0.002f, 0.95f);
				const float ExactAbsU = Clamp((1.0f - Vf) * BfU + Vf * BrU + (1.0f - S) * BoU + S * BiU - CU,
					BUTTON_CENTER_GAP_U, 0.985f);
				const float ExactU = Sign * ExactAbsU;

				const vec3 Pt = EvalSurface(P, TVal, ExactU, true, false);

				// 四周 0.12mm 微观倒角，只为高光勾边
				const float EdgeV = std::min(Vf, 1.0f - Vf);
				const float EdgeU = std::min(Uf, 1.0f - Uf);
				const float EdgeDist = std::min(std::min(EdgeV * 18.0f, EdgeU * 14.0f), 1.0f);
				const float MicroBevel = 0.12f * std::pow(1.0f - SmoothStep(0.0f, 1.0f, EdgeDist), 2.2f);

				float TexU = 0.0f, TexV = 0.0f;
				UnifiedShellUv(P, ExactU, TVal, Pt.x, Pt.y, Pt.z, TexU, TexV);
				const float BeltFloor = BeltY(P, TVal, ExactU) + 0.14f;

				if(Layer == 0)
					return {Pt.x, std::max(BeltFloor + 0.14f, Pt.y - MicroBevel), Pt.z, TexU, TexV};

				const bool NearFrontOrOuter = Vf < 0.14f || S < 0.12f;
				const float TuckX = NearFrontOrOuter ? 0.986f : 1.0f;
				const float TuckZ = Vf < 0.14f ? 0.36f * (1.0f - Vf / 0.14f) : 0.0f;
				if(Layer == 1)
					return {Pt.x * (0.5f + 0.5f * TuckX), std::max(BeltFloor + 0.06f, Pt.y - MicroBevel - Thickness * 0.22f),
						Pt.z + TuckZ * 0.45f, TexU, TexV};
				return {Pt.x * TuckX, std::max(BeltFloor, Pt.y - Thickness), Pt.z + TuckZ, TexU, TexV};
			};

			auto ToGrid = [&](const int R, const int C, const int Layer) {
				const SBtnPt Pt = EvalButtonPt(R, C, Layer);
				return SMeshBuilder::SGridVertex{Pt.m_X, Pt.m_Y, Pt.m_Z, Pt.m_U, Pt.m_V};
			};
			Builder.AddGrid(TSteps, USteps, [&](const int R, const int C) { return ToGrid(R, C, 0); }, false);
			Builder.AddGrid(TSteps, USteps, [&](const int R, const int C) { return ToGrid(R, C, 2); }, true);

			const auto AddEdgeStrip = [&](const int Count, const bool AlongRows, const int Fixed, const bool Reverse) {
				std::vector<int> vTop, vMid, vBot;
				vTop.reserve(static_cast<size_t>(Count) + 1);
				vMid.reserve(static_cast<size_t>(Count) + 1);
				vBot.reserve(static_cast<size_t>(Count) + 1);
				for(int i = 0; i <= Count; ++i)
				{
					const int R = AlongRows ? i : Fixed;
					const int C = AlongRows ? Fixed : i;
					const SBtnPt A = EvalButtonPt(R, C, 0);
					const SBtnPt B = EvalButtonPt(R, C, 1);
					const SBtnPt D = EvalButtonPt(R, C, 2);
					vTop.push_back(Builder.AddVertex(A.m_X, A.m_Y, A.m_Z, A.m_U, A.m_V));
					vMid.push_back(Builder.AddVertex(B.m_X, B.m_Y, B.m_Z, B.m_U, B.m_V));
					vBot.push_back(Builder.AddVertex(D.m_X, D.m_Y, D.m_Z, D.m_U, D.m_V));
				}
				for(int i = 0; i < Count; ++i)
				{
					if(!Reverse)
					{
						Builder.AddQuad(vTop[i], vTop[i + 1], vMid[i + 1], vMid[i]);
						Builder.AddQuad(vMid[i], vMid[i + 1], vBot[i + 1], vBot[i]);
					}
					else
					{
						Builder.AddQuad(vTop[i + 1], vTop[i], vMid[i], vMid[i + 1]);
						Builder.AddQuad(vMid[i + 1], vMid[i], vBot[i], vBot[i + 1]);
					}
				}
			};
			AddEdgeStrip(USteps, true, 0, false);
			AddEdgeStrip(USteps, true, TSteps, true);
			AddEdgeStrip(TSteps, false, 0, true);
			AddEdgeStrip(TSteps, false, USteps, false);
		}

		SRawMesh BuildMainButton(const SParams &P, const SLodRes &Lod, const bool Right)
		{
			SMeshBuilder Builder;
			AddFlushTriggerButtonShell(Builder, P, Right, Lod.m_ButtonLenSteps + 14, Lod.m_ButtonWidthSteps + 2, 1.45f);
			return Builder.Build(Right ? "button_right" : "button_left", ERole::BUTTON);
		}

		// ---- 机身主壳：Patch A（下裙包边 + 前唇 + 侧裙）+ Patch B（掌根穹顶）----
		SRawMesh BuildMainShell(const SParams &P, const SLodRes &Lod)
		{
			SMeshBuilder Builder;
			const int PerimSteps = Lod.m_LengthSteps >= 96 ? 168 : (Lod.m_LengthSteps >= 68 ? 136 : 96);
			constexpr int WallRows = 22;
			constexpr int FilletRows = 4;
			constexpr int ChinRows = FilletRows + WallRows;

			constexpr float BeltClearance = -0.32f;
			const std::vector<SBeltSample> vBeltline = SampleBeltline(P, BeltClearance, PerimSteps);
			const float OuterULeft = OuterUAtSeam(P, false, BeltClearance);
			const float OuterURight = OuterUAtSeam(P, true, BeltClearance);

			const float SeamTLeft = SplitSeamCurveT(P, -OuterULeft);
			const float SeamTRight = SplitSeamCurveT(P, OuterURight);
			const vec3 BaseLeftPt = EvalSurface(P, SeamTLeft, -1.0f, false, false);
			const vec3 BaseRightPt = EvalSurface(P, SeamTRight, 1.0f, false, false);
			const SBeltSample TopLeftPt = vBeltline[0];
			const SBeltSample TopRightPt = vBeltline[static_cast<size_t>(PerimSteps)];
			const float LeftBaseRatio = std::abs(BaseLeftPt.x) / std::max(1e-4f, std::abs(TopLeftPt.m_X));
			const float RightBaseRatio = std::abs(BaseRightPt.x) / std::max(1e-4f, std::abs(TopRightPt.m_X));
			const float ZCenter = (P.m_ButtonSplitT - 0.5f) * P.m_Length;

			const auto EvalSeamFlankAtY = [&](const bool Right, const float TargetY) -> vec3 {
				const float Sign = Right ? 1.0f : -1.0f;
				const float OuterU = Right ? OuterURight : OuterULeft;
				float Lo = OuterU;
				float Hi = 1.0f;
				for(int i = 0; i < 12; ++i)
				{
					const float Mid = 0.5f * (Lo + Hi);
					const float U = Sign * Mid;
					const vec3 Pt = EvalSurface(P, SplitSeamCurveT(P, U), U, false, false);
					if(Pt.y > TargetY)
						Lo = Mid;
					else
						Hi = Mid;
				}
				const float FinalU = Sign * (0.5f * (Lo + Hi));
				return EvalSurface(P, SplitSeamCurveT(P, FinalU), FinalU, false, false);
			};

			std::vector<float> vLeftArch;
			std::vector<float> vRightArch;
			vLeftArch.reserve(WallRows + 1);
			vRightArch.reserve(WallRows + 1);
			for(int w = 0; w <= WallRows; ++w)
			{
				const float S = static_cast<float>(w) / static_cast<float>(WallRows);
				const float YL = Lerp(BASE_LIP_Y_MM, TopLeftPt.m_Y, S);
				const vec3 PL = EvalSeamFlankAtY(false, YL);
				const float LinXL = Lerp(BaseLeftPt.x, TopLeftPt.m_X, S);
				vLeftArch.push_back(-(PL.x - LinXL));

				const float YR = Lerp(BASE_LIP_Y_MM, TopRightPt.m_Y, S);
				const vec3 PR = EvalSeamFlankAtY(true, YR);
				const float LinXR = Lerp(BaseRightPt.x, TopRightPt.m_X, S);
				vRightArch.push_back(PR.x - LinXR);
			}

			const float PortY = BASE_LIP_Y_MM + 2.35f;

			const auto EvalChinWallVertex = [&](const int R, const int K) -> SMeshBuilder::SGridVertex {
				const SBeltSample &B = vBeltline[static_cast<size_t>(K)];
				const float KFrac = static_cast<float>(K) / static_cast<float>(PerimSteps);
				const float XRatio = Lerp(LeftBaseRatio, RightBaseRatio, KFrac);
				const float Frontness = std::sin(KFrac * PI);
				const float ZTuck = 1.0f - 0.022f * Frontness;

				const float BaseX = B.m_X * XRatio;
				const float BaseZ = ZCenter + (B.m_Z - ZCenter) * ZTuck;
				const float RimX = BaseX * 0.94f;
				const float RimZ = ZCenter + (BaseZ - ZCenter) * 0.986f;

				float X, Y, Z;
				if(R < FilletRows)
				{
					const float Ff = static_cast<float>(R) / static_cast<float>(FilletRows);
					const float Angle = Ff * (PI * 0.5f);
					const float Horiz = std::sin(Angle);
					const float Vert = 1.0f - std::cos(Angle);
					X = Lerp(RimX, BaseX, Horiz);
					Y = Lerp(SKATE_HEIGHT_MM + 0.04f, BASE_LIP_Y_MM, Vert);
					Z = Lerp(RimZ, BaseZ, Horiz);
				}
				else
				{
					const int w = R - FilletRows;
					const float S = static_cast<float>(w) / static_cast<float>(WallRows);
					Y = Lerp(BASE_LIP_Y_MM, B.m_Y, S);
					if(K == 0)
					{
						const vec3 PL = EvalSeamFlankAtY(false, Y);
						X = PL.x;
						Z = PL.z;
					}
					else if(K == PerimSteps)
					{
						const vec3 PR = EvalSeamFlankAtY(true, Y);
						X = PR.x;
						Z = PR.z;
					}
					else
					{
						const float SideBulge = Lerp(vLeftArch[static_cast<size_t>(w)], vRightArch[static_cast<size_t>(w)], KFrac);
						const float FrontBulge = 0.52f * std::sin(S * PI);
						const float OutwardBulge = Lerp(SideBulge, FrontBulge, SmoothStep(0.0f, 0.45f, Frontness));
						X = Lerp(BaseX, B.m_X, S) + B.m_Nx * OutwardBulge;
						Z = Lerp(BaseZ, B.m_Z, S) + B.m_Nz * OutwardBulge;

						// 前脸中央的 USB-C 漏斗凹槽
						if(Z < ZCenter - P.m_Length * 0.25f && std::abs(X) < 7.6f)
						{
							constexpr float Rx = 6.35f;
							constexpr float Ry = 2.65f;
							const float NxP = std::abs(X) / Rx;
							const float NyP = std::abs(Y - PortY) / Ry;
							const float Dist = std::pow(std::pow(NxP, 3.2f) + std::pow(NyP, 3.2f), 1.0f / 3.2f);
							if(Dist < 1.0f)
								Z += 2.25f * (1.0f - SmoothStep(0.66f, 1.0f, Dist));
						}
					}
				}

				const float TApprox = Clamp(0.5f + Z / P.m_Length, 0.0f, 1.0f);
				float TexU = 0.0f, TexV = 0.0f;
				UnifiedShellUv(P, B.m_U, TApprox, X, Y, Z, TexU, TexV);
				return {X, Y, Z, TexU, TexV};
			};

			Builder.AddGrid(ChinRows, PerimSteps, EvalChinWallVertex, false);

			// 分型腰线内侧的回折唇边（把缝做成有深度的槽，而不是一条线）
			{
				std::vector<int> vOuter, vInner;
				vOuter.reserve(static_cast<size_t>(PerimSteps) + 1);
				vInner.reserve(static_cast<size_t>(PerimSteps) + 1);
				for(int K = 0; K <= PerimSteps; ++K)
				{
					const SBeltSample &B = vBeltline[static_cast<size_t>(K)];
					float OU = 0.0f, OV = 0.0f;
					UnifiedShellUv(P, B.m_U, B.m_T, B.m_X, B.m_Y, B.m_Z, OU, OV);
					vOuter.push_back(Builder.AddVertex(B.m_X, B.m_Y, B.m_Z, OU, OV));

					constexpr float Inset = 1.65f;
					const float Ix = B.m_X - B.m_Nx * Inset;
					const float Iy = std::max(BASE_LIP_Y_MM, B.m_Y - 0.14f);
					const float Iz = B.m_Z - B.m_Nz * Inset;
					float IU = 0.0f, IV = 0.0f;
					UnifiedShellUv(P, B.m_U, B.m_T, Ix, Iy, Iz, IU, IV);
					vInner.push_back(Builder.AddVertex(Ix, Iy, Iz, IU, IV));
				}
				for(int K = 0; K < PerimSteps; ++K)
					Builder.AddQuad(vOuter[static_cast<size_t>(K)], vInner[static_cast<size_t>(K)],
						vInner[static_cast<size_t>(K + 1)], vOuter[static_cast<size_t>(K + 1)]);
			}

			// Patch B：掌根穹顶（从分型线到 t = 1），侧翼与 Patch A 严丝合缝
			const int WSteps = std::max(76, Lod.m_WidthSteps + 28);
			const int RearRows = std::max(30, static_cast<int>(std::lround(static_cast<float>(Lod.m_LengthSteps) * 0.68f)));
			std::vector<float> vUSamples(static_cast<size_t>(WSteps) + 1);
			std::vector<float> vSeamTs(static_cast<size_t>(WSteps) + 1);
			std::vector<bool> vAboveBelt(static_cast<size_t>(WSteps) + 1);
			for(int c = 0; c <= WSteps; ++c)
			{
				const float U = Lerp(-1.0f, 1.0f, static_cast<float>(c) / static_cast<float>(WSteps));
				vUSamples[static_cast<size_t>(c)] = U;
				vSeamTs[static_cast<size_t>(c)] = SplitSeamCurveT(P, U);
				vAboveBelt[static_cast<size_t>(c)] = U > -OuterULeft + 0.002f && U < OuterURight - 0.002f;
			}

			const auto EvalRearDome = [&](const int R, const int C) -> SMeshBuilder::SGridVertex {
				const float RF = static_cast<float>(R) / static_cast<float>(RearRows);
				const float TFrac = 0.5f - 0.5f * std::cos(RF * PI);
				const float U = vUSamples[static_cast<size_t>(C)];
				const float T = Lerp(vSeamTs[static_cast<size_t>(C)], 1.0f, TFrac);
				const vec3 Pt = EvalSurface(P, T, U, false, false);
				const float RearBevel = vAboveBelt[static_cast<size_t>(C)] && R == 0 ? 0.14f :
												       (vAboveBelt[static_cast<size_t>(C)] && R == 1 ? 0.04f : 0.0f);
				const float Y = std::max(BASE_LIP_Y_MM, Pt.y - RearBevel);
				float TexU = 0.0f, TexV = 0.0f;
				UnifiedShellUv(P, U, T, Pt.x, Y, Pt.z, TexU, TexV);
				return {Pt.x, Y, Pt.z, TexU, TexV};
			};
			Builder.AddGrid(RearRows, WSteps, EvalRearDome, false);

			// 后缘分型线向下的回折唇
			{
				std::vector<int> vOuter, vInner;
				vOuter.reserve(static_cast<size_t>(WSteps) + 1);
				vInner.reserve(static_cast<size_t>(WSteps) + 1);
				for(int c = 0; c <= WSteps; ++c)
				{
					const float U = vUSamples[static_cast<size_t>(c)];
					const float T = vSeamTs[static_cast<size_t>(c)];
					const vec3 Pt = EvalSurface(P, T, U, false, false);
					const float Exposed = vAboveBelt[static_cast<size_t>(c)] ? 1.0f : 0.0f;
					const float Oy = std::max(BASE_LIP_Y_MM, Pt.y - 0.14f * Exposed);
					float OU = 0.0f, OV = 0.0f;
					UnifiedShellUv(P, U, T, Pt.x, Oy, Pt.z, OU, OV);
					vOuter.push_back(Builder.AddVertex(Pt.x, Oy, Pt.z, OU, OV));

					const float Iy = std::max(BASE_LIP_Y_MM, Pt.y - 1.55f * Exposed);
					float IU = 0.0f, IV = 0.0f;
					UnifiedShellUv(P, U, T, Pt.x, Iy, Pt.z, IU, IV);
					vInner.push_back(Builder.AddVertex(Pt.x, Iy, Pt.z, IU, IV));
				}
				for(int c = 0; c < WSteps; ++c)
				{
					if(vAboveBelt[static_cast<size_t>(c)] || vAboveBelt[static_cast<size_t>(c + 1)])
						Builder.AddQuad(vOuter[static_cast<size_t>(c + 1)], vOuter[static_cast<size_t>(c)],
							vInner[static_cast<size_t>(c)], vInner[static_cast<size_t>(c + 1)]);
				}
			}

			// 四行四分之一圆底圆角：左后翼、右后翼、尾端
			const auto EvalRearFilletPt = [&](const float U, const float T, const int FRow) -> SMeshBuilder::SGridVertex {
				const vec3 Pt = EvalSurface(P, T, U, false, false);
				const float Ff = static_cast<float>(FRow) / static_cast<float>(FilletRows);
				const float Angle = Ff * (PI * 0.5f);
				const float Horiz = std::sin(Angle);
				const float Vert = 1.0f - std::cos(Angle);
				const float RimX = Pt.x * 0.94f;
				const float RimZ = ZCenter + (Pt.z - ZCenter) * 0.986f;
				const float X = Lerp(RimX, Pt.x, Horiz);
				const float Y = Lerp(SKATE_HEIGHT_MM + 0.04f, Pt.y, Vert);
				const float Z = Lerp(RimZ, Pt.z, Horiz);
				float TexU = 0.0f, TexV = 0.0f;
				UnifiedShellUv(P, U, T, X, Y, Z, TexU, TexV);
				return {X, Y, Z, TexU, TexV};
			};

			Builder.AddGrid(FilletRows, RearRows, [&](const int F, const int R) {
				const float TFrac = 0.5f - 0.5f * std::cos((static_cast<float>(R) / static_cast<float>(RearRows)) * PI);
				return EvalRearFilletPt(-1.0f, Lerp(vSeamTs[0], 1.0f, TFrac), F); }, true);
			Builder.AddGrid(FilletRows, RearRows, [&](const int F, const int R) {
				const float TFrac = 0.5f - 0.5f * std::cos((static_cast<float>(R) / static_cast<float>(RearRows)) * PI);
				return EvalRearFilletPt(1.0f, Lerp(vSeamTs[static_cast<size_t>(WSteps)], 1.0f, TFrac), F); }, false);
			Builder.AddGrid(FilletRows, WSteps, [&](const int F, const int C) { return EvalRearFilletPt(vUSamples[static_cast<size_t>(C)], 1.0f, F); }, true);

			return Builder.Build("shell_body", ERole::SHELL);
		}

		// ---- 滚轮槽内衬（含 USB-C 内腔）----
		SRawMesh BuildWheelWellLiner(const SParams &P)
		{
			SMeshBuilder Builder;
			const float TStart = SolveFrontLipT(P, 0.55f);
			const float TEnd = P.m_ButtonSplitT + 0.008f;
			constexpr int TSteps = 22;
			constexpr int USteps = 18;

			Builder.AddGrid(TSteps, USteps, [&](const int R, const int C) {
				const float Vf = static_cast<float>(R) / static_cast<float>(TSteps);
				const float Uf = static_cast<float>(C) / static_cast<float>(USteps);
				const float T = Lerp(TStart, TEnd, Vf);
				const float MaxLeft = BeltUAtT(P, false, T, 0.55f) * 0.94f;
				const float MaxRight = BeltUAtT(P, true, T, 0.55f) * 0.94f;
				const float U = Lerp(-MaxLeft, MaxRight, Uf);
				const float AbsU = std::abs(U);
				const vec3 Pt = EvalSurface(P, T, U, false, false);
				const float InWheelT = SmoothStep(WHEEL_SLOT_T_START - 0.01f, WHEEL_SLOT_T_START + 0.012f, T) *
					(1.0f - SmoothStep(WHEEL_SLOT_T_END - 0.012f, WHEEL_SLOT_T_END + 0.01f, T));
				const float InWheelU = 1.0f - SmoothStep(WHEEL_SLOT_HALF_U - 0.01f, WHEEL_SLOT_HALF_U + 0.025f, AbsU);
				const float Drop = 1.65f + 6.4f * InWheelT * InWheelU;
				return SMeshBuilder::SGridVertex{Pt.x * 0.955f, std::max(BASE_LIP_Y_MM + 0.8f, Pt.y - Drop), Pt.z + 1.35f * (1.0f - Vf), Uf, Vf}; }, false);

			// 沿分型线内侧 1.45mm 的暗色遮光板
			{
				const std::vector<SBeltSample> vBaffle = SampleBeltline(P, 0.0f, 72);
				std::vector<int> vBot, vTop;
				vBot.reserve(vBaffle.size());
				vTop.reserve(vBaffle.size());
				for(size_t i = 0; i < vBaffle.size(); ++i)
				{
					const SBeltSample &B = vBaffle[i];
					constexpr float Inset = 1.45f;
					const float Bx = B.m_X - B.m_Nx * Inset;
					const float Bz = B.m_Z - B.m_Nz * Inset;
					const float UFrac = static_cast<float>(i) / static_cast<float>(vBaffle.size() - 1);
					vBot.push_back(Builder.AddVertex(Bx, std::max(BASE_LIP_Y_MM + 0.5f, B.m_Y - 1.35f), Bz, UFrac, 0.0f));
					vTop.push_back(Builder.AddVertex(Bx, B.m_Y + 1.15f, Bz, UFrac, 1.0f));
				}
				for(size_t i = 0; i + 1 < vBaffle.size(); ++i)
					Builder.AddQuad(vBot[i], vTop[i], vTop[i + 1], vBot[i + 1]);
			}

			// USB-C 内腔底板
			{
				const float PortY2 = BASE_LIP_Y_MM + 2.35f;
				const float ChinOuterZ = FrontChinOuterZ(P, PortY2);
				const float CavityFloorZ = ChinOuterZ + 2.02f;
				constexpr int Segs = 28;
				constexpr float InnerRx = 3.82f;
				constexpr float InnerRy = 1.02f;
				const int CenterIdx = Builder.AddVertex(0.0f, PortY2, CavityFloorZ, 0.5f, 0.5f);
				std::vector<int> vRing;
				vRing.reserve(Segs);
				for(int i = 0; i < Segs; ++i)
				{
					const float A = (static_cast<float>(i) / static_cast<float>(Segs)) * (PI * 2.0f);
					const float Ca = std::cos(A);
					const float Sa = std::sin(A);
					const float Sx = (Ca < 0.0f ? -1.0f : 1.0f) * std::pow(std::abs(Ca), 0.72f);
					const float Sy = (Sa < 0.0f ? -1.0f : 1.0f) * std::pow(std::abs(Sa), 0.72f);
					vRing.push_back(Builder.AddVertex(Sx * InnerRx, PortY2 + Sy * InnerRy, CavityFloorZ, 0.5f, 0.5f));
				}
				for(int i = 0; i < Segs; ++i)
					Builder.AddTriangle(CenterIdx, vRing[static_cast<size_t>((i + 1) % Segs)], vRing[static_cast<size_t>(i)]);
			}

			return Builder.Build("wheel_well_liner", ERole::ACCENT_TRIM);
		}

		// ---- 滚轮：细纹橡胶胎 + 阳极内轮毂 ----
		void BuildScrollWheel(const SParams &P, const SLodRes &Lod, SRawMesh &OutTire, SRawMesh &OutCore)
		{
			const float WheelT = (WHEEL_SLOT_T_START + WHEEL_SLOT_T_END) * 0.5f;
			const vec3 Deck = EvalSurface(P, WheelT, 0.0f, false, false);
			constexpr float Radius = 10.7f;
			constexpr float TireWidth = 7.35f;
			constexpr float HubWidth = 7.52f;
			const float CenterZ = Deck.z;
			const float CenterY = Deck.y + 3.25f - Radius;
			const int Segs = Lod.m_WheelRadialSteps;
			constexpr int TreadCount = 32;

			struct SProfilePt
			{
				float m_X, m_RScale, m_Cleat;
			};
			const SProfilePt aProfile[] = {
				{-TireWidth * 0.5f, 0.88f, 0.0f},
				{-TireWidth * 0.43f, 0.965f, 0.25f},
				{-TireWidth * 0.30f, 0.995f, 1.0f},
				{-TireWidth * 0.12f, 1.005f, 1.0f},
				{0.0f, 1.01f, 1.0f},
				{TireWidth * 0.12f, 1.005f, 1.0f},
				{TireWidth * 0.30f, 0.995f, 1.0f},
				{TireWidth * 0.43f, 0.965f, 0.25f},
				{TireWidth * 0.5f, 0.88f, 0.0f},
			};
			constexpr int ProfileCount = static_cast<int>(sizeof(aProfile) / sizeof(aProfile[0]));

			SMeshBuilder Tire;
			Tire.AddGrid(Segs, ProfileCount - 1, [&](const int R, const int C) {
				const float Theta = (static_cast<float>(R) / static_cast<float>(Segs)) * (PI * 2.0f);
				const SProfilePt &Prof = aProfile[C];
				const float ChevronShift = std::abs(Prof.m_X) * 0.16f;
				const float Wave = Clamp(std::cos(Theta * TreadCount + ChevronShift) * 1.9f, -1.0f, 1.0f);
				const float Notch = Prof.m_Cleat * 0.22f * Wave;
				const float Rad = Radius * Prof.m_RScale + Notch;
				return SMeshBuilder::SGridVertex{Prof.m_X, CenterY + std::sin(Theta) * Rad, CenterZ + std::cos(Theta) * Rad,
					static_cast<float>(R) / static_cast<float>(Segs), static_cast<float>(C) / static_cast<float>(ProfileCount - 1)}; }, true);

			// 内孔
			{
				const float InnerR = Radius * 0.72f;
				Tire.AddGrid(Segs, 1, [&](const int R, const int C) {
					const float Theta = (static_cast<float>(R) / static_cast<float>(Segs)) * (PI * 2.0f);
					const float X = C == 0 ? -TireWidth * 0.5f : TireWidth * 0.5f;
					return SMeshBuilder::SGridVertex{X, CenterY + std::sin(Theta) * InnerR, CenterZ + std::cos(Theta) * InnerR,
						static_cast<float>(R) / static_cast<float>(Segs), static_cast<float>(C)}; }, false);
			}

			SMeshBuilder Core;
			struct SHubPt
			{
				float m_X, m_R;
			};
			const SHubPt aHub[] = {
				{-HubWidth * 0.5f, Radius * 0.78f},
				{-HubWidth * 0.45f, Radius * 0.85f},
				{HubWidth * 0.45f, Radius * 0.85f},
				{HubWidth * 0.5f, Radius * 0.78f},
			};
			constexpr int HubCount = static_cast<int>(sizeof(aHub) / sizeof(aHub[0]));
			Core.AddGrid(Segs, HubCount - 1, [&](const int R, const int C) {
				const float Theta = (static_cast<float>(R) / static_cast<float>(Segs)) * (PI * 2.0f);
				return SMeshBuilder::SGridVertex{aHub[C].m_X, CenterY + std::sin(Theta) * aHub[C].m_R,
					CenterZ + std::cos(Theta) * aHub[C].m_R,
					static_cast<float>(R) / static_cast<float>(Segs), static_cast<float>(C) / static_cast<float>(HubCount - 1)}; }, true);

			const float HubCapR = Radius * 0.78f;
			for(const int Side : {-1, 1})
			{
				const float XFace = static_cast<float>(Side) * HubWidth * 0.5f;
				const float XInner = static_cast<float>(Side) * (HubWidth * 0.42f);
				const int CenterIdx = Core.AddVertex(XInner, CenterY, CenterZ, 0.5f, 0.5f);
				std::vector<int> vMid, vOuter;
				vMid.reserve(Segs);
				vOuter.reserve(Segs);
				for(int i = 0; i < Segs; ++i)
				{
					const float Theta = (static_cast<float>(i) / static_cast<float>(Segs)) * (PI * 2.0f);
					const float CosT = std::cos(Theta);
					const float SinT = std::sin(Theta);
					vMid.push_back(Core.AddVertex(XInner, CenterY + SinT * (HubCapR * 0.65f), CenterZ + CosT * (HubCapR * 0.65f),
						0.5f + 0.32f * CosT, 0.5f + 0.32f * SinT));
					vOuter.push_back(Core.AddVertex(XFace, CenterY + SinT * HubCapR, CenterZ + CosT * HubCapR,
						0.5f + 0.48f * CosT, 0.5f + 0.48f * SinT));
				}
				for(int i = 0; i < Segs; ++i)
				{
					const int Next = (i + 1) % Segs;
					if(Side > 0)
					{
						Core.AddTriangle(CenterIdx, vMid[static_cast<size_t>(Next)], vMid[static_cast<size_t>(i)]);
						Core.AddQuad(vMid[static_cast<size_t>(i)], vMid[static_cast<size_t>(Next)],
							vOuter[static_cast<size_t>(Next)], vOuter[static_cast<size_t>(i)]);
					}
					else
					{
						Core.AddTriangle(CenterIdx, vMid[static_cast<size_t>(i)], vMid[static_cast<size_t>(Next)]);
						Core.AddQuad(vMid[static_cast<size_t>(Next)], vMid[static_cast<size_t>(i)],
							vOuter[static_cast<size_t>(i)], vOuter[static_cast<size_t>(Next)]);
					}
				}
			}

			OutTire = Tire.Build("scroll_wheel_tire", ERole::WHEEL_TIRE);
			OutCore = Core.Build("scroll_wheel_core", ERole::WHEEL_CORE);
		}

		// ---- 左侧拇指键（M4 / M5）：贴左腰线的圆角矩形平板 ----
		SRawMesh BuildSideButton(const SParams &P, const float TCenter, const float BtnLenMm,
			const float BtnHeightMm, const char *pPartId)
		{
			SMeshBuilder Builder;
			const float HalfLenT = (BtnLenMm * 0.5f) / P.m_Length;
			constexpr float UCenter = -0.845f;
			const float HalfH = BtnHeightMm * 0.5f;
			constexpr int TSteps = 18;
			constexpr int USteps = 12;
			constexpr float Protrude = 1.55f;

			const auto EvalBtn = [&](const int R, const int C, const bool IsBack) -> SMeshBuilder::SGridVertex {
				const float Vf = static_cast<float>(R) / static_cast<float>(TSteps);
				const float Uf = static_cast<float>(C) / static_cast<float>(USteps);
				const float LocalT = TCenter + (Vf - 0.5f) * 2.0f * HalfLenT;
				const vec3 BasePt = EvalSurface(P, LocalT, UCenter, false, false);

				const float ZNorm = (Vf - 0.5f) * 2.0f;
				const float VNorm = (Uf - 0.5f) * 2.0f;
				const float EndRound = std::pow(std::max(0.06f, 1.0f - std::pow(std::abs(ZNorm), 6.0f)), 0.35f);
				const float LocalYOffset = VNorm * HalfH * EndRound;

				const float EdgeFactor = std::min(std::sin(Vf * PI), std::sin(Uf * PI));
				const float Plateau = SmoothStep(0.0f, 0.28f, EdgeFactor);
				const float OutOffset = IsBack ? 1.15f : -Protrude * (0.18f + 0.82f * Plateau);
				const float SlopeInward = LocalYOffset * 0.16f;

				return {BasePt.x + OutOffset + SlopeInward, BasePt.y + 1.05f + LocalYOffset, BasePt.z, Vf, Uf};
			};

			const std::vector<std::vector<int>> vOuterGrid = Builder.AddGrid(TSteps, USteps, [&](const int R, const int C) { return EvalBtn(R, C, false); }, false);
			const std::vector<std::vector<int>> vInnerGrid = Builder.AddGrid(TSteps, USteps, [&](const int R, const int C) { return EvalBtn(R, C, true); }, true);

			for(int C = 0; C < USteps; ++C)
			{
				Builder.AddQuad(vOuterGrid[0][static_cast<size_t>(C)], vOuterGrid[0][static_cast<size_t>(C + 1)],
					vInnerGrid[0][static_cast<size_t>(C + 1)], vInnerGrid[0][static_cast<size_t>(C)]);
				Builder.AddQuad(vOuterGrid[static_cast<size_t>(TSteps)][static_cast<size_t>(C + 1)],
					vOuterGrid[static_cast<size_t>(TSteps)][static_cast<size_t>(C)],
					vInnerGrid[static_cast<size_t>(TSteps)][static_cast<size_t>(C)],
					vInnerGrid[static_cast<size_t>(TSteps)][static_cast<size_t>(C + 1)]);
			}
			for(int R = 0; R < TSteps; ++R)
			{
				Builder.AddQuad(vOuterGrid[static_cast<size_t>(R + 1)][0], vOuterGrid[static_cast<size_t>(R)][0],
					vInnerGrid[static_cast<size_t>(R)][0], vInnerGrid[static_cast<size_t>(R + 1)][0]);
				Builder.AddQuad(vOuterGrid[static_cast<size_t>(R)][static_cast<size_t>(USteps)],
					vOuterGrid[static_cast<size_t>(R + 1)][static_cast<size_t>(USteps)],
					vInnerGrid[static_cast<size_t>(R + 1)][static_cast<size_t>(USteps)],
					vInnerGrid[static_cast<size_t>(R)][static_cast<size_t>(USteps)]);
			}

			return Builder.Build(pPartId, ERole::SIDE_BUTTON);
		}

		// ---- 底壳（含 2.4G 收纳舱盖）----
		SRawMesh BuildBaseChassis(const SParams &P, const SLodRes &Lod)
		{
			SMeshBuilder Builder;
			const int Steps = Lod.m_LengthSteps;
			std::vector<vec2> vContour;
			vContour.reserve(static_cast<size_t>(Steps) * 2);

			for(int i = 0; i <= Steps; ++i)
			{
				const float T = 0.5f - 0.5f * std::cos((static_cast<float>(i) / static_cast<float>(Steps)) * PI);
				const vec3 Pt = EvalSurface(P, T, -1.0f, false, false);
				const float ZScale = Lerp(0.922f, 0.968f, SmoothStep(0.0f, 0.25f, T));
				vContour.push_back(vec2(Pt.x * 0.93f, Pt.z * ZScale));
			}
			for(int i = Steps - 1; i >= 1; --i)
			{
				const float T = 0.5f - 0.5f * std::cos((static_cast<float>(i) / static_cast<float>(Steps)) * PI);
				const vec3 Pt = EvalSurface(P, T, 1.0f, false, false);
				const float ZScale = Lerp(0.922f, 0.968f, SmoothStep(0.0f, 0.25f, T));
				vContour.push_back(vec2(Pt.x * 0.93f, Pt.z * ZScale));
			}

			const float MinX = -P.m_Width * 0.52f;
			const float MaxX = P.m_Width * 0.52f;
			const float MinZ = -P.m_Length * 0.52f;
			const float MaxZ = P.m_Length * 0.52f;
			Builder.AddBeveledPad(vContour, SKATE_HEIGHT_MM, BASE_LIP_Y_MM - 0.55f, 0.9f, true, MinX, MaxX, MinZ, MaxZ);

			// 内凹的 2.4G 磁吸收纳舱盖
			{
				const float BayZ0 = (0.58f - 0.5f) * P.m_Length;
				const float BayZ1 = (0.77f - 0.5f) * P.m_Length;
				const float BayHalfW = std::min(12.8f, P.m_Width * 0.205f);
				constexpr float BayR = 2.4f;
				std::vector<vec2> vBay;
				struct SCorner
				{
					float m_Cx, m_Cz, m_A0, m_A1;
				};
				const SCorner aCorners[] = {
					{BayHalfW - BayR, BayZ1 - BayR, 0.0f, PI * 0.5f},
					{-BayHalfW + BayR, BayZ1 - BayR, PI * 0.5f, PI},
					{-BayHalfW + BayR, BayZ0 + BayR, PI, PI * 1.5f},
					{BayHalfW - BayR, BayZ0 + BayR, PI * 1.5f, PI * 2.0f},
				};
				for(const SCorner &C : aCorners)
				{
					for(int k = 0; k <= 5; ++k)
					{
						const float A = Lerp(C.m_A0, C.m_A1, static_cast<float>(k) / 5.0f);
						vBay.push_back(vec2(C.m_Cx + std::cos(A) * BayR, C.m_Cz + std::sin(A) * BayR));
					}
				}
				Builder.AddBeveledPad(vBay, SKATE_HEIGHT_MM - 0.06f, SKATE_HEIGHT_MM + 0.3f, 0.35f, true, MinX, MaxX, MinZ, MaxZ);
			}

			return Builder.Build("base_chassis", ERole::BASE);
		}

		// ---- 光学传感器镜片 ----
		SRawMesh BuildSensorLens(const SParams &P, const SLodRes &Lod)
		{
			SMeshBuilder Builder;
			const float SensorZ = (0.48f - 0.5f) * P.m_Length;
			const int Segs = Lod.m_SkateSegments;
			std::vector<vec2> vLens;
			vLens.reserve(Segs);
			for(int i = 0; i < Segs; ++i)
			{
				const float A = (static_cast<float>(i) / static_cast<float>(Segs)) * (PI * 2.0f);
				vLens.push_back(vec2(std::cos(A) * 3.8f, SensorZ + std::sin(A) * 5.8f));
			}
			Builder.AddBeveledPad(vLens, SKATE_HEIGHT_MM - 0.04f, SKATE_HEIGHT_MM + 0.5f, 0.45f);
			return Builder.Build("sensor_lens", ERole::SENSOR_LENS);
		}

		// ---- 底部 DIY 圆键与电源拨动开关 ----
		void BuildBottomControls(const SParams &P, SRawMesh &OutDiy, SRawMesh &OutPower)
		{
			const float CtrlZ = (0.335f - 0.5f) * P.m_Length;
			constexpr int Segs = 20;

			SMeshBuilder Diy;
			{
				std::vector<vec2> vPts;
				constexpr float DiyX = -7.0f;
				constexpr float DiyR = 2.65f;
				for(int i = 0; i < Segs; ++i)
				{
					const float A = (static_cast<float>(i) / static_cast<float>(Segs)) * (PI * 2.0f);
					vPts.push_back(vec2(DiyX + std::cos(A) * DiyR, CtrlZ + std::sin(A) * DiyR));
				}
				Diy.AddBeveledPad(vPts, SKATE_HEIGHT_MM - 0.14f, SKATE_HEIGHT_MM + 0.35f, 0.45f);
			}

			SMeshBuilder Power;
			{
				std::vector<vec2> vPts;
				constexpr float PwrX = 0.8f;
				constexpr float PwrRx = 2.6f;
				constexpr float PwrRz = 3.4f;
				for(int i = 0; i < Segs; ++i)
				{
					const float A = (static_cast<float>(i) / static_cast<float>(Segs)) * (PI * 2.0f);
					vPts.push_back(vec2(PwrX + std::cos(A) * PwrRx, CtrlZ + std::sin(A) * PwrRz));
				}
				Power.AddBeveledPad(vPts, SKATE_HEIGHT_MM - 0.16f, SKATE_HEIGHT_MM + 0.35f, 0.45f);
			}

			OutDiy = Diy.Build("bottom_diy_btn", ERole::BOTTOM_ACCENT);
			OutPower = Power.Build("power_switch", ERole::WHEEL_TIRE);
		}

		// ---- 特氟龙脚贴：前/后月牙 + 传感器环形镂空 ----
		SRawMesh BuildPtfeSkates(const SParams &P, const SLodRes &Lod)
		{
			SMeshBuilder Builder;
			const int Segs = std::max(24, Lod.m_SkateSegments);

			const auto AddCrescentSkate = [&](const float TOuter, const float TInner, const float WidthScale, const float InnerArcBow) {
				std::vector<vec2> vPts;
				constexpr int ArcSteps = 22;
				for(int i = 0; i <= ArcSteps; ++i)
				{
					const float S = static_cast<float>(i) / static_cast<float>(ArcSteps);
					const float Angle = (S - 0.5f) * PI;
					const float SinA = std::sin(Angle);
					const float CosA = std::cos(Angle);
					const float T = Lerp(TInner, TOuter, std::pow(std::max(0.0f, CosA), 0.72f));
					const vec3 Pt = EvalSurface(P, T, SinA < 0.0f ? -1.0f : 1.0f, false, false);
					vPts.push_back(vec2((SinA < 0.0f ? -1.0f : 1.0f) * std::abs(Pt.x) * WidthScale * std::abs(SinA), Pt.z));
				}
				for(int i = ArcSteps - 1; i >= 1; --i)
				{
					const float S = static_cast<float>(i) / static_cast<float>(ArcSteps);
					const float XFrac = (S - 0.5f) * 2.0f;
					const float Bow = (1.0f - XFrac * XFrac) * InnerArcBow;
					const float T = TInner + Bow;
					const SHalfWidths Hw = EvalHalfWidths(P, T);
					const float MaxX = (XFrac < 0.0f ? Hw.m_Left : Hw.m_Right) * WidthScale * 0.88f;
					vPts.push_back(vec2(XFrac * MaxX, (T - 0.5f) * P.m_Length));
				}
				Builder.AddBeveledPad(vPts, 0.0f, SKATE_HEIGHT_MM + 0.08f, 0.65f);
			};

			AddCrescentSkate(0.045f, 0.195f, 0.80f, -0.028f);
			AddCrescentSkate(0.955f, 0.795f, 0.82f, 0.032f);

			// 环形镂空（露出中间的传感器镜片）
			{
				const float SensorZ = (0.48f - 0.5f) * P.m_Length;
				constexpr float OuterRx = 7.4f;
				constexpr float OuterRz = 10.6f;
				constexpr float InnerRx = 4.2f;
				constexpr float InnerRz = 6.8f;
				constexpr float YBot = 0.0f;
				const float YTop = SKATE_HEIGHT_MM + 0.06f;

				std::vector<int> vBotOuter, vBotInner, vTopOuter, vTopInner;
				for(int i = 0; i < Segs; ++i)
				{
					const float A = (static_cast<float>(i) / static_cast<float>(Segs)) * (PI * 2.0f);
					const float Ca = std::cos(A);
					const float Sa = std::sin(A);
					const float Sx = (Ca < 0.0f ? -1.0f : 1.0f) * std::pow(std::abs(Ca), 0.84f);
					const float Sz = (Sa < 0.0f ? -1.0f : 1.0f) * std::pow(std::abs(Sa), 0.84f);
					const float Ox = Sx * OuterRx;
					const float Oz = SensorZ + Sz * OuterRz;
					const float Ix = Sx * InnerRx;
					const float Iz = SensorZ + Sz * InnerRz;
					const float U = static_cast<float>(i) / static_cast<float>(Segs);
					vBotOuter.push_back(Builder.AddVertex(Ox, YBot, Oz, U, 0.0f));
					vBotInner.push_back(Builder.AddVertex(Ix, YBot, Iz, U, 1.0f));
					vTopOuter.push_back(Builder.AddVertex(Ox * 0.98f, YTop, SensorZ + Sz * OuterRz * 0.98f, U, 0.0f));
					vTopInner.push_back(Builder.AddVertex(Ix * 1.02f, YTop, SensorZ + Sz * InnerRz * 1.02f, U, 1.0f));
				}
				for(int i = 0; i < Segs; ++i)
				{
					const int Next = (i + 1) % Segs;
					Builder.AddQuad(vBotOuter[static_cast<size_t>(i)], vBotOuter[static_cast<size_t>(Next)],
						vBotInner[static_cast<size_t>(Next)], vBotInner[static_cast<size_t>(i)]);
					Builder.AddQuad(vTopOuter[static_cast<size_t>(i)], vTopInner[static_cast<size_t>(i)],
						vTopInner[static_cast<size_t>(Next)], vTopOuter[static_cast<size_t>(Next)]);
					Builder.AddQuad(vTopOuter[static_cast<size_t>(i)], vTopOuter[static_cast<size_t>(Next)],
						vBotOuter[static_cast<size_t>(Next)], vBotOuter[static_cast<size_t>(i)]);
					Builder.AddQuad(vTopInner[static_cast<size_t>(i)], vBotInner[static_cast<size_t>(i)],
						vBotInner[static_cast<size_t>(Next)], vTopInner[static_cast<size_t>(Next)]);
				}
			}

			return Builder.Build("ptfe_skates", ERole::SKATE);
		}

		// ---- 前置 Type-C：金属外套 + 中央触点舌片 ----
		SRawMesh BuildUsbCPort(const SParams &P)
		{
			SMeshBuilder Builder;
			const float PortY = BASE_LIP_Y_MM + 2.35f;
			const float ChinOuterZ = FrontChinOuterZ(P, PortY);
			const float ZFront = ChinOuterZ + 1.12f;
			const float ZBack = ChinOuterZ + 3.45f;
			constexpr int Segs = 32;
			constexpr float OuterRx = 4.25f;
			constexpr float OuterRy = 1.38f;
			constexpr float InnerRx = 3.74f;
			constexpr float InnerRy = 0.94f;

			std::vector<int> vFrontOuter, vFrontInner, vBackOuter, vBackInner;
			for(int i = 0; i < Segs; ++i)
			{
				const float A = (static_cast<float>(i) / static_cast<float>(Segs)) * (PI * 2.0f);
				const float Ca = std::cos(A);
				const float Sa = std::sin(A);
				const float Sx = (Ca < 0.0f ? -1.0f : 1.0f) * std::pow(std::abs(Ca), 0.72f);
				const float Sy = (Sa < 0.0f ? -1.0f : 1.0f) * std::pow(std::abs(Sa), 0.72f);
				const float U = static_cast<float>(i) / static_cast<float>(Segs);
				vFrontOuter.push_back(Builder.AddVertex(Sx * OuterRx, PortY + Sy * OuterRy, ZFront, U, 0.0f));
				vFrontInner.push_back(Builder.AddVertex(Sx * InnerRx, PortY + Sy * InnerRy, ZFront + 0.08f, U, 0.5f));
				vBackOuter.push_back(Builder.AddVertex(Sx * OuterRx, PortY + Sy * OuterRy, ZBack, U, 1.0f));
				vBackInner.push_back(Builder.AddVertex(Sx * InnerRx, PortY + Sy * InnerRy, ZBack, U, 1.0f));
			}
			for(int i = 0; i < Segs; ++i)
			{
				const int Next = (i + 1) % Segs;
				Builder.AddQuad(vFrontOuter[static_cast<size_t>(i)], vFrontOuter[static_cast<size_t>(Next)],
					vFrontInner[static_cast<size_t>(Next)], vFrontInner[static_cast<size_t>(i)]);
				Builder.AddQuad(vFrontOuter[static_cast<size_t>(i)], vBackOuter[static_cast<size_t>(i)],
					vBackOuter[static_cast<size_t>(Next)], vFrontOuter[static_cast<size_t>(Next)]);
				Builder.AddQuad(vFrontInner[static_cast<size_t>(i)], vFrontInner[static_cast<size_t>(Next)],
					vBackInner[static_cast<size_t>(Next)], vBackInner[static_cast<size_t>(i)]);
			}

			// 中央触点舌片
			{
				constexpr float Tx = 2.7f;
				constexpr float Ty = 0.22f;
				const float TzF = ZFront + 0.28f;
				const float TzB = ZBack;
				const int T0 = Builder.AddVertex(-Tx, PortY - Ty, TzF, 0.0f, 0.0f);
				const int T1 = Builder.AddVertex(Tx, PortY - Ty, TzF, 1.0f, 0.0f);
				const int T2 = Builder.AddVertex(Tx, PortY + Ty, TzF, 1.0f, 1.0f);
				const int T3 = Builder.AddVertex(-Tx, PortY + Ty, TzF, 0.0f, 1.0f);
				const int B0 = Builder.AddVertex(-Tx, PortY - Ty, TzB, 0.0f, 0.0f);
				const int B1 = Builder.AddVertex(Tx, PortY - Ty, TzB, 1.0f, 0.0f);
				const int B2 = Builder.AddVertex(Tx, PortY + Ty, TzB, 1.0f, 1.0f);
				const int B3 = Builder.AddVertex(-Tx, PortY + Ty, TzB, 0.0f, 1.0f);
				Builder.AddQuad(T0, T3, T2, T1);
				Builder.AddQuad(T3, B3, B2, T2);
				Builder.AddQuad(T0, T1, B1, B0);
				Builder.AddQuad(T0, B0, B3, T3);
				Builder.AddQuad(T1, T2, B2, B1);
			}

			return Builder.Build("usbc_port", ERole::PORT_METAL);
		}
	} // namespace

	SModel Generate(const SParams &Params, const ELod Lod)
	{
		const SLodRes Res = LodConfig(Lod);
		SModel Model;

		Model.m_vParts.push_back(BuildMainShell(Params, Res));
		Model.m_vParts.push_back(BuildSeamGasket(Params));
		Model.m_vParts.push_back(BuildMainButton(Params, Res, false));
		Model.m_vParts.push_back(BuildMainButton(Params, Res, true));
		Model.m_vParts.push_back(BuildWheelWellLiner(Params));

		SRawMesh Tire, Core;
		BuildScrollWheel(Params, Res, Tire, Core);
		Model.m_vParts.push_back(std::move(Tire));
		Model.m_vParts.push_back(std::move(Core));

		Model.m_vParts.push_back(BuildSideButton(Params, 0.425f, 15.6f, 5.3f, "side_btn_forward"));
		Model.m_vParts.push_back(BuildSideButton(Params, 0.575f, 15.6f, 5.3f, "side_btn_back"));

		Model.m_vParts.push_back(BuildBaseChassis(Params, Res));
		Model.m_vParts.push_back(BuildSensorLens(Params, Res));

		SRawMesh Diy, Power;
		BuildBottomControls(Params, Diy, Power);
		Model.m_vParts.push_back(std::move(Diy));
		Model.m_vParts.push_back(std::move(Power));

		Model.m_vParts.push_back(BuildPtfeSkates(Params, Res));
		Model.m_vParts.push_back(BuildUsbCPort(Params));

		float MinX = 1e30f, MaxX = -1e30f, MinY = 1e30f, MaxY = -1e30f, MinZ = 1e30f, MaxZ = -1e30f;
		for(const SRawMesh &Part : Model.m_vParts)
		{
			for(size_t i = 0; i + 2 < Part.m_vPositions.size(); i += 3)
			{
				MinX = std::min(MinX, Part.m_vPositions[i + 0]);
				MaxX = std::max(MaxX, Part.m_vPositions[i + 0]);
				MinY = std::min(MinY, Part.m_vPositions[i + 1]);
				MaxY = std::max(MaxY, Part.m_vPositions[i + 1]);
				MinZ = std::min(MinZ, Part.m_vPositions[i + 2]);
				MaxZ = std::max(MaxZ, Part.m_vPositions[i + 2]);
			}
		}
		if(MinX > MaxX)
		{
			MinX = MaxX = MinY = MaxY = MinZ = MaxZ = 0.0f;
		}
		Model.m_MinX = MinX;
		Model.m_MaxX = MaxX;
		Model.m_MinY = MinY;
		Model.m_MaxY = MaxY;
		Model.m_MinZ = MinZ;
		Model.m_MaxZ = MaxZ;
		return Model;
	}

	const SRawMesh *FindPart(const SModel &Model, const char *pPartId)
	{
		for(const SRawMesh &Part : Model.m_vParts)
		{
			if(Part.m_PartId == pPartId)
				return &Part;
		}
		return nullptr;
	}
} // namespace qm_mouse_mesh
