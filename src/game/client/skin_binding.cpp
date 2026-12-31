#include "skin_binding.h"

#include <base/str.h>

SSkinBinding SSkinFrame::Resolve(int ClientId, bool Active, bool HasServerParts, bool Bot, int Team) const
{
	SSkinBinding Result;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return Result;
	const bool Server = m_Online && !m_Demo && m_ServerControlled;
	const auto Protocol = ResolveServerSkinProtocol(m_Sixup, Server, HasServerParts);
	if(Protocol == EServerSkinProtocol::NONE || (Protocol == EServerSkinProtocol::SIX && !Active))
		return Result;
	Result.m_Protocol = Protocol;
	Result.m_LocalSlot = ResolveLocalSkinConfigIndex(m_Demo, ClientId, m_MainId, m_DummyId);
	Result.m_LocalConfig = Result.m_LocalSlot >= 0 && !Server;
	Result.m_XmasHat = Protocol == EServerSkinProtocol::SEVEN && m_Xmas;
	Result.m_BotDecoration = Protocol == EServerSkinProtocol::SEVEN && Bot;
	Result.m_TeamPlay = m_TeamPlay;
	Result.m_Team = m_TeamPlay ? Team : 0;
	return Result;
}

CSkinDescriptor SSkinBinding::Describe(const char *pSixName, const SSkinParts (&aParts)[NUM_DUMMIES]) const
{
	CSkinDescriptor Result;
	if(m_Protocol == EServerSkinProtocol::SIX)
	{
		Result.m_Flags = CSkinDescriptor::FLAG_SIX;
		str_copy(Result.m_aSkinName, pSixName);
		if(!CSkin::IsValidName(Result.m_aSkinName))
			str_copy(Result.m_aSkinName, "default");
	}
	else if(m_Protocol == EServerSkinProtocol::SEVEN)
	{
		Result.m_Flags = CSkinDescriptor::FLAG_SEVEN;
		for(int Slot = 0; Slot < NUM_DUMMIES; ++Slot)
		{
			auto &Parts = Result.m_aSixup[Slot];
			const auto &Source = aParts[PartSlot(Slot)];
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
				str_copy(Parts.m_aaSkinPartNames[Part], Source.m_aaSkinPartNames[Part]);
			Parts.m_XmasHat = m_XmasHat;
			Parts.m_BotDecoration = m_BotDecoration;
		}
	}
	return Result;
}

void CSkinTransition::Publish(const CTeeRenderInfo &Current, const CTeeRenderInfo &Next, const CSkinTransitionKey &Key,
	bool Ready, bool TeamPlay, int DurationMs, std::chrono::nanoseconds Now)
{
	if(DurationMs <= 0)
		m_Blend.Cancel();
	else if(m_HasKey)
	{
		// 贴图仍在路上时保留已提交的外观键，避免新配色和占位皮肤提前触发动画。
		if(!Ready || m_Key == Key)
			return;
		const bool SkinChanged = m_Key.m_SkinDescriptor != Key.m_SkinDescriptor;
		const bool ResourcesChanged = m_Key.m_SkinGeneration != Key.m_SkinGeneration;
		const bool ColorsChanged = !SkinChanged && !TeamPlay && !m_Key.HasSameColors(Key);
		const bool Active = m_Blend.Sample(Now, DurationMs).m_pPrevious != nullptr;
		const auto Action = ResolveSkinChangeTransitionAction(true, SkinChanged,
			SkinChanged || ColorsChanged || ResourcesChanged, ColorsChanged, Active);
		if(Action == ESkinChangeTransitionAction::START && Current.Valid() && Next.Valid())
			m_Blend.Start(Current, Now, Active);
		else if(Action != ESkinChangeTransitionAction::KEEP)
			m_Blend.Cancel();
	}
	m_Key = Key;
	m_HasKey = true;
}
