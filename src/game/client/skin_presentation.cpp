#include "skin_presentation.h"

#include <base/str.h>

#include <generated/protocol.h>

#include <algorithm>
#include <utility>

void BuildDefaultSkinDescriptor(CSkinDescriptor &Out, unsigned SkinDescriptorFlags)
{
	Out.Reset();
	Out.m_Flags = SkinDescriptorFlags;
	if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SIX)
		str_copy(Out.m_aSkinName, "default");
	if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SEVEN)
	{
		for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		{
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
			{
				const char *pPartName = (Part == protocol7::SKINPART_MARKING || Part == protocol7::SKINPART_DECORATION) ? "" : "standard";
				str_copy(Out.m_aSixup[Dummy].m_aaSkinPartNames[Part], pPartName);
			}
			Out.m_aSixup[Dummy].m_BotDecoration = false;
			Out.m_aSixup[Dummy].m_XmasHat = false;
		}
	}
}

namespace
{
	void CopySkinColorsOnly(CTeeRenderInfo &Target, const CTeeRenderInfo &Source)
	{
		Target.m_CustomColoredSkin = Source.m_CustomColoredSkin;
		Target.m_ColorBody = Source.m_ColorBody;
		Target.m_ColorFeet = Source.m_ColorFeet;
		for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		{
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
			{
				Target.m_aSixup[Dummy].m_aUseCustomColors[Part] = Source.m_aSixup[Dummy].m_aUseCustomColors[Part];
				Target.m_aSixup[Dummy].m_aColors[Part] = Source.m_aSixup[Dummy].m_aColors[Part];
			}
		}
	}

	bool HasDrawableSevenSkin(const CTeeRenderInfo &Info)
	{
		return std::any_of(std::begin(Info.m_aSixup), std::end(Info.m_aSixup), [](const CTeeRenderInfo::CSixup &Sixup) {
			return CTeeRenderInfo::IsDrawableTexture(Sixup.PartTexture(protocol7::SKINPART_BODY));
		});
	}

	void ApplyTeamColors(CTeeRenderInfo &NewRenderInfo, int Team)
	{
		NewRenderInfo.m_CustomColoredSkin = true;
		for(auto &Sixup : NewRenderInfo.m_aSixup)
		{
			std::fill(std::begin(Sixup.m_aUseCustomColors), std::end(Sixup.m_aUseCustomColors), true);
		}

		if(Team >= TEAM_RED && Team <= TEAM_BLUE)
		{
			const int aTeamColors[2] = {65461, 10223541};
			NewRenderInfo.m_ColorBody = color_cast<ColorRGBA>(ColorHSLA(aTeamColors[Team]));
			NewRenderInfo.m_ColorFeet = color_cast<ColorRGBA>(ColorHSLA(aTeamColors[Team]));

			// 0.7
			for(auto &Sixup : NewRenderInfo.m_aSixup)
			{
				const ColorRGBA aTeamColorsSixup[2] = {
					ColorRGBA(0.753f, 0.318f, 0.318f, 1.0f),
					ColorRGBA(0.318f, 0.471f, 0.753f, 1.0f)};
				const ColorRGBA aMarkingColorsSixup[2] = {
					ColorRGBA(0.824f, 0.345f, 0.345f, 1.0f),
					ColorRGBA(0.345f, 0.514f, 0.824f, 1.0f)};
				float MarkingAlpha = Sixup.m_aColors[protocol7::SKINPART_MARKING].a;
				for(auto &Color : Sixup.m_aColors)
				{
					Color = aTeamColorsSixup[Team];
				}
				if(MarkingAlpha > 0.1f)
				{
					Sixup.m_aColors[protocol7::SKINPART_MARKING] = aMarkingColorsSixup[Team];
				}
			}
		}
		else
		{
			NewRenderInfo.m_ColorBody = color_cast<ColorRGBA>(ColorHSLA(12829350));
			NewRenderInfo.m_ColorFeet = color_cast<ColorRGBA>(ColorHSLA(12829350));
			for(auto &Sixup : NewRenderInfo.m_aSixup)
			{
				for(auto &Color : Sixup.m_aColors)
				{
					Color = color_cast<ColorRGBA>(ColorHSLA(12829350));
				}
			}
		}
	}
}

CSkinPresentation::CSkinPresentation(const CSkinDescriptor &Target, bool Ready, const CTeeRenderInfo &Previous, bool PreviousAlive, bool Hide, bool Block) :
	m_PreviousAlive(!Ready && PreviousAlive && Previous.Valid()),
	m_Hide(Hide),
	m_Block(Block),
	m_Flags(Target.m_Flags)
{
	const bool HidesSeven = !(m_Flags & CSkinDescriptor::FLAG_SEVEN) && HasDrawableSevenSkin(Previous);
	m_DiscardTransition = Hide || HidesSeven;
	if(Ready)
		m_Source = ESource::TARGET;
	else if(m_PreviousAlive && !HidesSeven)
		m_Source = ESource::PREVIOUS;
	else
		m_Source = ESource::DEFAULT_SKIN;
}

void CSkinPresentation::SelectDescriptor(CSkinDescriptor &Out, const CSkinDescriptor &Target, const CSkinDescriptor &Previous) const
{
	if(m_Source == ESource::DEFAULT_SKIN)
		BuildDefaultSkinDescriptor(Out, m_Flags);
	else
		Out = RetainsPrevious() ? Previous : Target;
}

CTeeRenderInfo CSkinPresentation::ComposeResolved(const CTeeRenderInfo &Target, const CTeeRenderInfo &Previous, const CTeeRenderInfo *pDefault, bool DefaultReady, bool TeamPlay, int Team) const
{
	// 缺少新贴图时只沿用旧纹理，配色仍取最新值。默认资源也不可用时才允许跨协议的紧急回退。
	CTeeRenderInfo Result = RetainsPrevious() ? Previous : Target;
	if(RetainsPrevious())
		CopySkinColorsOnly(Result, Target);
	else if(m_Source == ESource::DEFAULT_SKIN)
	{
		if(DefaultReady)
			Result = *pDefault;
		else if(m_PreviousAlive)
		{
			Result = Previous;
			CopySkinColorsOnly(Result, *pDefault);
		}
		else
			Result.Reset();
		Result.m_Size = Target.m_Size;
	}
	if(TeamPlay)
		ApplyTeamColors(Result, Team);

	if(m_Hide)
	{
		const float Size = Result.m_Size;
		if(DefaultReady)
		{
			if(TeamPlay)
			{
				CTeeRenderInfo Redacted = *pDefault;
				CopySkinColorsOnly(Redacted, Result);
				Result = std::move(Redacted);
			}
			else
				Result = *pDefault;
		}
		else if(m_Block || !Result.Valid())
		{
			// 屏蔽玩家时，即便默认资源缺失也不泄露原始外观。
			Result.Reset();
			if(TeamPlay)
				ApplyTeamColors(Result, Team);
		}
		else if(!TeamPlay)
			CopySkinColorsOnly(Result, *pDefault);
		Result.m_Size = Size;
	}
	return Result;
}

SSkinTextureChanges SSkinTextureChanges::Compare(const CTeeRenderInfo &Previous, const CTeeRenderInfo &Current)
{
	const auto SameTexture = [](const IGraphics::CTextureHandle &Left, const IGraphics::CTextureHandle &Right) {
		return Left.Id() == Right.Id() && Left.Generation() == Right.Generation();
	};
	const auto SameSkinTextures = [&SameTexture](const CSkin::CSkinTextures &Left, const CSkin::CSkinTextures &Right) {
		return SameTexture(Left.m_Body, Right.m_Body) && SameTexture(Left.m_BodyOutline, Right.m_BodyOutline) &&
		       SameTexture(Left.m_Feet, Right.m_Feet) && SameTexture(Left.m_FeetOutline, Right.m_FeetOutline) &&
		       SameTexture(Left.m_Hands, Right.m_Hands) && SameTexture(Left.m_HandsOutline, Right.m_HandsOutline) &&
		       std::equal(std::begin(Left.m_aEyes), std::end(Left.m_aEyes), std::begin(Right.m_aEyes), [&SameTexture](const auto &A, const auto &B) { return SameTexture(A, B); });
	};
	bool ResourceChanged = !SameSkinTextures(Previous.m_OriginalRenderSkin, Current.m_OriginalRenderSkin) ||
			       !SameSkinTextures(Previous.m_ColorableRenderSkin, Current.m_ColorableRenderSkin);
	bool DecorationChanged = false;
	for(int Dummy = 0; Dummy < NUM_DUMMIES && !ResourceChanged; ++Dummy)
	{
		// 装饰贴图参与失效检查，沿用原有的换肤动画判定。
		DecorationChanged |= !SameTexture(Previous.m_aSixup[Dummy].m_HatTexture, Current.m_aSixup[Dummy].m_HatTexture) ||
				     !SameTexture(Previous.m_aSixup[Dummy].m_BotTexture, Current.m_aSixup[Dummy].m_BotTexture);
		for(int Part = 0; Part < protocol7::NUM_SKINPARTS && !ResourceChanged; ++Part)
		{
			ResourceChanged = !SameTexture(Previous.m_aSixup[Dummy].m_aOriginalTextures[Part], Current.m_aSixup[Dummy].m_aOriginalTextures[Part]) ||
					  !SameTexture(Previous.m_aSixup[Dummy].m_aColorableTextures[Part], Current.m_aSixup[Dummy].m_aColorableTextures[Part]);
		}
	}
	return {ResourceChanged, DecorationChanged};
}
