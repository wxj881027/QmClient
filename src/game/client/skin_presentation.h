#ifndef GAME_CLIENT_SKIN_PRESENTATION_H
#define GAME_CLIENT_SKIN_PRESENTATION_H

#include "render.h"

void BuildDefaultSkinDescriptor(CSkinDescriptor &Out, unsigned SkinDescriptorFlags);

// 先决定资源来源，再按需取一次默认皮肤。即便有贴图正在下载，队伍色与隐私设置也立即生效。
class CSkinPresentation
{
	enum class ESource
	{
		TARGET,
		PREVIOUS,
		DEFAULT_SKIN,
	};
	ESource m_Source;
	bool m_PreviousAlive;
	bool m_Hide;
	bool m_Block;
	bool m_DiscardTransition;
	unsigned m_Flags;

	CTeeRenderInfo ComposeResolved(const CTeeRenderInfo &Target, const CTeeRenderInfo &Previous, const CTeeRenderInfo *pDefault, bool DefaultReady, bool TeamPlay, int Team) const;

public:
	CSkinPresentation(const CSkinDescriptor &Target, bool Ready, const CTeeRenderInfo &Previous, bool PreviousAlive, bool Hide, bool Block);

	bool RetainsPrevious() const { return m_Source == ESource::PREVIOUS; }
	bool NeedsDefault() const { return m_Source == ESource::DEFAULT_SKIN || m_Hide; }
	bool DiscardTransition() const { return m_DiscardTransition; }
	void SelectDescriptor(CSkinDescriptor &Out, const CSkinDescriptor &Target, const CSkinDescriptor &Previous) const;
	template<typename F>
	CTeeRenderInfo Compose(const CTeeRenderInfo &Target, const CTeeRenderInfo &Previous, bool TeamPlay, int Team, F &&LoadDefault) const
	{
		if(!NeedsDefault())
			return ComposeResolved(Target, Previous, nullptr, false, TeamPlay, Team);
		CTeeRenderInfo Default;
		const bool Ready = LoadDefault(Default);
		return ComposeResolved(Target, Previous, &Default, Ready, TeamPlay, Team);
	}
};

struct SSkinTextureChanges
{
	bool m_Resource;
	bool m_Decoration;
	static SSkinTextureChanges Compare(const CTeeRenderInfo &Previous, const CTeeRenderInfo &Current);
};

#endif
