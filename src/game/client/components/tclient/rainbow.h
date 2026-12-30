#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_RAINBOW_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_RAINBOW_H

#include <base/color.h>

#include <game/client/component.h>
#include <game/client/render.h>
#include <game/client_id_set.h>

#include <optional>

struct SRainbowTeeScope
{
	bool m_Enabled = false;
	bool m_Others = false;

	bool AppliesTo(bool Local) const { return m_Enabled && (Local || m_Others); }
};

class CRainbowTeeOverride
{
	struct SColors
	{
		ColorRGBA m_Body;
		ColorRGBA m_Feet;
		ColorRGBA m_Blood;
		bool m_CustomColoredSkin;
	};
	std::optional<SColors> m_Original;

public:
	void Update(CTeeRenderInfo &Info, const SRainbowTeeScope &Scope, bool Local, const ColorRGBA &Color)
	{
		if(!Scope.AppliesTo(Local))
		{
			Restore(Info);
			return;
		}

		// 连续变色时只记录首次覆盖前的配色，保留队伍色和皮肤原有的染色状态。
		if(!m_Original)
			m_Original = SColors{Info.m_ColorBody, Info.m_ColorFeet, Info.m_BloodColor, Info.m_CustomColoredSkin};
		Info.m_ColorBody = Color;
		Info.m_ColorFeet = Color;
		Info.m_BloodColor = Color;
		Info.m_CustomColoredSkin = true;
	}

	void Restore(CTeeRenderInfo &Info)
	{
		if(!m_Original)
			return;
		Info.m_ColorBody = m_Original->m_Body;
		Info.m_ColorFeet = m_Original->m_Feet;
		Info.m_BloodColor = m_Original->m_Blood;
		Info.m_CustomColoredSkin = m_Original->m_CustomColoredSkin;
		m_Original.reset();
	}
};

class CRainbow : public CComponent
{
	CClientIdSet m_Affected;
	void UpdateColor();

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnRender() override;

	enum COLORMODES
	{
		COLORMODE_RAINBOW = 1,
		COLORMODE_PULSE,
		COLORMODE_DARKNESS,
		COLORMODE_RANDOM
	};

	ColorRGBA m_RainbowColor = ColorRGBA(1, 1, 1, 1);
	SRainbowTeeScope m_TeeScope;

	float m_Time = 0.0f;
};

#endif
