#ifndef GAME_CLIENT_QMUI_SETTINGSTOGGLELOGIC_H
#define GAME_CLIENT_QMUI_SETTINGSTOGGLELOGIC_H

// 设置页统一开关行的纯状态决策：不依赖 CUi/CMenus，便于单元测试覆盖禁用、
// 临时接管、只读/非输入趟门控、工具提示与写回回调。
namespace qm_settings_toggle
{
	enum class ETooltipMode
	{
		NONE,
		DELAYED,
		IMMEDIATE,
	};

	struct SInteraction
	{
		bool m_Disabled = false;
		bool m_InputPass = false;
		bool m_AllowInput = false;
		bool m_OverrideBlocked = false;
	};

	inline SInteraction ResolveInteraction(bool ProcessInput, bool Disabled, bool RenderOnly, bool HasOverrideTooltip)
	{
		SInteraction Result;
		Result.m_Disabled = Disabled || HasOverrideTooltip;
		Result.m_InputPass = ProcessInput && !RenderOnly;
		Result.m_AllowInput = ProcessInput && !Disabled && !RenderOnly && !HasOverrideTooltip;
		Result.m_OverrideBlocked = HasOverrideTooltip;
		return Result;
	}

	inline ETooltipMode ResolveTooltipMode(bool InputPass, bool HasOverrideTooltip, bool HasTooltip, bool ImmediateTooltip)
	{
		if(!InputPass || HasOverrideTooltip || !HasTooltip)
			return ETooltipMode::NONE;
		return ImmediateTooltip ? ETooltipMode::IMMEDIATE : ETooltipMode::DELAYED;
	}

	using FToggleCallback = void (*)(void *pUser);

	inline bool ApplyChange(bool Changed, bool AllowInput, int *pFlipValue, FToggleCallback pfnToggle, void *pUser)
	{
		if(!Changed || !AllowInput)
			return false;
		if(pFlipValue != nullptr)
			*pFlipValue ^= 1;
		if(pfnToggle != nullptr)
			pfnToggle(pUser);
		return true;
	}
} // namespace qm_settings_toggle

#endif
