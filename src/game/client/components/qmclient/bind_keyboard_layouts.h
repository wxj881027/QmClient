#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_LAYOUTS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_LAYOUTS_H

#include <vector>

namespace qm_bind_studio
{
	// 枚举顺序与 qm_bind_studio_2d_model 保存的配列编号一致。
	enum class EKeyboardModelId
	{
		PRO_75 = 0,
		NUMPAD_21,
		FULL_104,
		COMPACT_60,
		TKL_80,
		KEYPAD_LEFT,
		NUM_MODELS,
	};

	struct SKeyDef
	{
		const char *m_pLabel;
		int m_DdnetKey;
		float m_X;
		float m_Y;
		float m_W = 1.0f;
		float m_H = 1.0f;
	};

	struct SKeyboardModelSpec
	{
		const char *m_pShortLabel = "";
		std::vector<SKeyDef> m_vKeys;
	};

	SKeyboardModelSpec BuildKeyboardModelSpec(EKeyboardModelId Id);
}

#endif
