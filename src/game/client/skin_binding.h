#ifndef GAME_CLIENT_SKIN_BINDING_H
#define GAME_CLIENT_SKIN_BINDING_H

#include "components/qmclient/modes.h"
#include "render.h"
#include "skin_transition.h"

// 一个角色在两条连接上收到的 0.7 部件可以不同。
struct SSkinParts
{
	char m_aaSkinPartNames[protocol7::NUM_SKINPARTS][protocol7::MAX_SKIN_LENGTH]{};
	int m_aUseCustomColors[protocol7::NUM_SKINPARTS]{};
	int m_aSkinPartColors[protocol7::NUM_SKINPARTS]{};

	void Reset() { *this = {}; }
};

struct SSkinBinding
{
	EServerSkinProtocol m_Protocol = EServerSkinProtocol::NONE;
	int m_LocalSlot = -1;
	bool m_LocalConfig = false;
	bool m_XmasHat = false;
	bool m_BotDecoration = false;
	bool m_TeamPlay = false;
	int m_Team = 0;

	bool operator==(const SSkinBinding &) const = default;
	int PartSlot(int Slot) const { return m_LocalSlot >= 0 ? m_LocalSlot : Slot; }
	CSkinDescriptor Describe(const char *pSixName, const SSkinParts (&aParts)[NUM_DUMMIES]) const;
};

// 协议、社区策略和节日只需在同一份快照中读取一次。
struct SSkinFrame
{
	int m_MainId;
	int m_DummyId;
	bool m_Online;
	bool m_Demo;
	bool m_Sixup;
	bool m_ServerControlled;
	bool m_TeamPlay;
	bool m_Xmas;
	std::chrono::nanoseconds m_Now{};

	SSkinBinding Resolve(int ClientId, bool Active, bool HasServerParts, bool Bot, int Team) const;
};

// 资源加载、玩家资料、0.7 部件及隐私更新都能单独失效。等待贴图期间不缓存回退结果。
class CSkinBindingState
{
	SSkinBinding m_Binding;
	bool m_Ready = false;

public:
	const SSkinBinding &Bound() const { return m_Binding; }
	void Invalidate() { m_Ready = false; }
	void Bind(const SSkinBinding &Binding)
	{
		m_Binding = Binding;
		Invalidate();
	}
	void Applied(bool Ready, bool Hidden) { m_Ready = Ready && !Hidden; }
	bool Reusable(const SSkinBinding &Binding, bool Hidden) const
	{
		return m_Ready && !Hidden && m_Binding == Binding;
	}
};

struct CSkinTransitionKey
{
	CSkinDescriptor m_SkinDescriptor;
	uint64_t m_SkinGeneration = 0;
	int m_UseCustomColor = 0;
	int m_ColorBody = 0;
	int m_ColorFeet = 0;
	int m_aaSixupUseCustomColors[NUM_DUMMIES][protocol7::NUM_SKINPARTS] = {};
	int m_aaSixupSkinPartColors[NUM_DUMMIES][protocol7::NUM_SKINPARTS] = {};

	bool HasSameColors(const CSkinTransitionKey &Other) const
	{
		if((m_SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SIX) &&
			(m_UseCustomColor != Other.m_UseCustomColor ||
				(m_UseCustomColor && (m_ColorBody != Other.m_ColorBody || m_ColorFeet != Other.m_ColorFeet))))
			return false;
		if(m_SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SEVEN)
		{
			for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
			{
				for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
				{
					const int UseCustomColor = m_aaSixupUseCustomColors[Dummy][Part];
					if(UseCustomColor != Other.m_aaSixupUseCustomColors[Dummy][Part] ||
						(UseCustomColor && m_aaSixupSkinPartColors[Dummy][Part] != Other.m_aaSixupSkinPartColors[Dummy][Part]))
						return false;
				}
			}
		}
		return true;
	}

	bool operator==(const CSkinTransitionKey &Other) const
	{
		return m_SkinDescriptor == Other.m_SkinDescriptor && m_SkinGeneration == Other.m_SkinGeneration && HasSameColors(Other);
	}
};

class CSkinTransition
{
	CSkinTransitionKey m_Key;
	bool m_HasKey = false;
	CSkinBlend m_Blend;

public:
	const CSkinTransitionKey &Key() const { return m_Key; }
	const CSkinBlend &Blend() const { return m_Blend; }
	void Cancel() { m_Blend.Cancel(); }
	void Expire(std::chrono::nanoseconds Now, int MaxDurationMs) { m_Blend.Expire(Now, MaxDurationMs); }
	void Publish(const CTeeRenderInfo &Current, const CTeeRenderInfo &Next, const CSkinTransitionKey &Key,
		bool Ready, bool TeamPlay, int DurationMs, std::chrono::nanoseconds Now);
};

#endif
