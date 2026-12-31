#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_DISTANCE_TRANSFORM_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_DISTANCE_TRANSFORM_H

#include <algorithm>
#include <vector>

namespace qm_distance_transform
{
	// 1D 平方欧氏距离变换：Out[i] = min_q (In[q] + (i - q)^2 * StepSq)
	inline void Transform1D(const float *pIn, float *pOut, int Length, float StepSq, int *pV, float *pZ)
	{
		constexpr float INF = 1e20f;
		int k = -1;
		for(int q = 0; q < Length; ++q)
		{
			if(pIn[q] >= INF * 0.5f)
				continue;
			if(k < 0)
			{
				k = 0;
				pV[0] = q;
				pZ[0] = -INF;
				pZ[1] = INF;
				continue;
			}
			while(true)
			{
				const int r = pV[k];
				const float s = ((pIn[q] - pIn[r]) / StepSq + static_cast<float>(q * q - r * r)) / static_cast<float>(2 * (q - r));
				if(s <= pZ[k])
				{
					--k;
					if(k < 0)
					{
						k = 0;
						pV[0] = q;
						pZ[0] = -INF;
						pZ[1] = INF;
						break;
					}
				}
				else
				{
					++k;
					pV[k] = q;
					pZ[k] = s;
					pZ[k + 1] = INF;
					break;
				}
			}
		}
		if(k < 0)
		{
			for(int i = 0; i < Length; ++i)
				pOut[i] = INF;
			return;
		}
		int Cur = 0;
		for(int i = 0; i < Length; ++i)
		{
			while(pZ[Cur + 1] < static_cast<float>(i))
				++Cur;
			const float Diff = static_cast<float>(i - pV[Cur]);
			pOut[i] = Diff * Diff * StepSq + pIn[pV[Cur]];
		}
	}
	// 共用行列两次精确变换，保留各向异性的像素间距。上下已知为空的行仅参加列变换。
	template<typename TFinish>
	void Transform2D(std::vector<float> &vGrid, int Width, int Height, float StepXSq, float StepYSq, int EmptyRows, TFinish Finish)
	{
		const int Length = std::max(Width, Height);
		std::vector<float> vScratch(Length * 3 + 1);
		std::vector<int> vSites(Length);
		float *pInput = vScratch.data();
		float *pOutput = pInput + Length;
		float *pBounds = pOutput + Length;
		for(int y = EmptyRows; y < Height - EmptyRows; ++y)
		{
			float *pRow = vGrid.data() + y * Width;
			Transform1D(pRow, pOutput, Width, StepXSq, vSites.data(), pBounds);
			std::copy_n(pOutput, Width, pRow);
		}
		for(int x = 0; x < Width; ++x)
		{
			for(int y = 0; y < Height; ++y)
				pInput[y] = vGrid[y * Width + x];
			Transform1D(pInput, pOutput, Height, StepYSq, vSites.data(), pBounds);
			for(int y = 0; y < Height; ++y)
				vGrid[y * Width + x] = Finish(pOutput[y]);
		}
	}
}

#endif
