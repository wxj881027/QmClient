#ifndef GAME_CLIENT_QMUI_QMISLANDVOTEPANEL_H
#define GAME_CLIENT_QMUI_QMISLANDVOTEPANEL_H

class IGraphics;
class ITextRender;
class CUIRect;

namespace qm_island_vote
{
	struct SVoteRenderInput
	{
		const char *m_pDescription = "";
		const char *m_pReason = "";
		const char *m_pYesKey = "";
		const char *m_pNoKey = "";
		int m_Yes = 0;
		int m_No = 0;
		int m_Total = 0;
		int m_SecondsLeft = 0;
		int m_TakenChoice = 0;
		bool m_ShowTopDivider = true;
		float m_CompactProgress = 0.0f;
		float m_AnimatedYes = 0.0f;
		float m_AnimatedNo = 0.0f;
		float m_Alpha = 1.0f;
		float m_Scale = 0.7f;
	};

	void Render(IGraphics &Graphics, ITextRender &TextRender, const CUIRect &SectionRect, const SVoteRenderInput &Input);
}

#endif
