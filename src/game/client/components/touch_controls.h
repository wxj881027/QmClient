#ifndef GAME_CLIENT_COMPONENTS_TOUCH_CONTROLS_H
#define GAME_CLIENT_COMPONENTS_TOUCH_CONTROLS_H

#include <base/color.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/input.h>
#include <engine/shared/jsonwriter.h>
#include <engine/storage.h>

#include <game/client/component.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct SLabelProperties;
typedef struct _json_value json_value;

namespace qm_touch_controls
{
	inline constexpr char CONFIGURATION_FILENAME[] = "touch_controls.json";

	template<typename TStorage, typename TWrite>
	bool SaveConfiguration(TStorage &Storage, TWrite &&Write) noexcept
	{
		char aTemporary[128];
		const auto Now = std::chrono::steady_clock::now().time_since_epoch().count();
		str_format(aTemporary, sizeof(aTemporary), "%s.%d.%lld.tmp", CONFIGURATION_FILENAME, pid(), static_cast<long long>(Now));
		bool OwnsTemporary = false;
		try
		{
			std::unique_ptr<void, decltype(&io_close)> pFile(Storage.OpenFile(aTemporary, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE), io_close);
			if(!pFile)
				return false;

			OwnsTemporary = true;
			CJsonFileWriter Writer(pFile.get());
			pFile.release();
			Write(Writer);
			// 写入、同步和关闭全部成功后才替换，禁止删除目标后重试。
			if(Writer.Finish() && Storage.RenameFile(aTemporary, CONFIGURATION_FILENAME, IStorage::TYPE_SAVE, false))
				return true;
		}
		catch(...)
		{
			// 写入或发布失败后只清理这次创建的临时文件。
		}
		if(OwnsTemporary)
		{
			try
			{
				Storage.RemoveFile(aTemporary, IStorage::TYPE_SAVE);
			}
			catch(...)
			{
			}
		}
		return false;
	}

	inline bool SamePress(const IInput::CTouchFingerState &Left, const IInput::CTouchFingerState &Right)
	{
		// 手指 ID 可以在松开后复用，按下时间用于区分新旧手势。
		return Left.m_Finger == Right.m_Finger && Left.m_PressTime == Right.m_PressTime;
	}

	inline bool UpdateLongPressExclusions(std::vector<IInput::CTouchFingerState> &vExcluded, std::span<const IInput::CTouchFingerState> vCurrent)
	{
		std::erase_if(vExcluded, [&](const auto &Excluded) {
			return std::none_of(vCurrent.begin(), vCurrent.end(), [&](const auto &Current) { return SamePress(Excluded, Current); });
		});
		const auto IsExcluded = [&](const auto &Finger) {
			return std::any_of(vExcluded.begin(), vExcluded.end(), [&](const auto &Excluded) { return SamePress(Excluded, Finger); });
		};
		for(size_t i = 1; i < vCurrent.size(); ++i)
		{
			if(!IsExcluded(vCurrent[i]))
				vExcluded.push_back(vCurrent[i]);
		}
		return !vCurrent.empty() && !IsExcluded(vCurrent.front());
	}
}

class CTouchControls : public CComponent
{
public:
	static constexpr const int BUTTON_SIZE_SCALE = 1000000;
	static constexpr const int BUTTON_SIZE_MINIMUM = 50000;
	static constexpr const int BUTTON_SIZE_MAXIMUM = 500000;
	enum class EDirectTouchIngameMode
	{
		DISABLED,
		ACTION,
		AIM,
		AIM_RELATIVE,
		FIRE,
		HOOK,
		NUM_STATES
	};
	enum class EDirectTouchSpectateMode
	{
		DISABLED,
		AIM,
		NUM_STATES
	};

	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnReset() override;
	void OnWindowResize() override;
	bool OnTouchState(std::vector<IInput::CTouchFingerState> &vTouchFingerStates) override;
	void OnRender() override;

	bool LoadConfigurationFromFile(int StorageType);
	bool LoadConfigurationFromClipboard();
	bool SaveConfigurationToFile();
	void SaveConfigurationToClipboard();

	EDirectTouchIngameMode DirectTouchIngame() const { return m_DirectTouchIngame; }
	void SetDirectTouchIngame(EDirectTouchIngameMode DirectTouchIngame)
	{
		m_DirectTouchIngame = DirectTouchIngame;
		m_EditingChanges = true;
	}
	EDirectTouchSpectateMode DirectTouchSpectate() const { return m_DirectTouchSpectate; }
	void SetDirectTouchSpectate(EDirectTouchSpectateMode DirectTouchSpectate)
	{
		m_DirectTouchSpectate = DirectTouchSpectate;
		m_EditingChanges = true;
	}
	bool IsEditingActive() const { return m_EditingActive; }
	void SetEditingActive(bool EditingActive) { m_EditingActive = EditingActive; }
	bool HasEditingChanges() const { return m_EditingChanges; }
	void SetEditingChanges(bool EditingChanges) { m_EditingChanges = EditingChanges; }

	class CUnitRect
	{
	public:
		int m_X;
		int m_Y;
		int m_W;
		int m_H;
		float Distance(const CUnitRect &Other) const;
		bool IsOverlap(const CUnitRect &Other) const
		{
			return (m_X < Other.m_X + Other.m_W) && (m_X + m_W > Other.m_X) && (m_Y < Other.m_Y + Other.m_H) && (m_Y + m_H > Other.m_Y);
		}
		bool operator==(const CUnitRect &Other) const
		{
			return m_X == Other.m_X && m_Y == Other.m_Y && m_W == Other.m_W && m_H == Other.m_H;
		}
	};

	enum class EButtonVisibility
	{
		INGAME,
		ZOOM_ALLOWED,
		VOTE_ACTIVE,
		DUMMY_ALLOWED,
		DUMMY_CONNECTED,
		RCON_AUTHED,
		DEMO_PLAYER,
		EXTRA_MENU_1,
		EXTRA_MENU_2,
		EXTRA_MENU_3,
		EXTRA_MENU_4,
		EXTRA_MENU_5,
		NUM_VISIBILITIES
	};
	static const constexpr int MAX_EXTRA_MENU_NUMBER = (int)EButtonVisibility::EXTRA_MENU_5 - (int)EButtonVisibility::EXTRA_MENU_1 + 1;

	enum class EButtonShape
	{
		RECT,
		CIRCLE,
		NUM_SHAPES
	};

	// 一轮可见性判断期间没有按键回调。处理输入和实际绘制分别取值，按下切换菜单可立即生效。
	class CVisibilityPass
	{
		std::array<std::optional<bool>, (int)EButtonVisibility::NUM_VISIBILITIES> m_aVisibility{};

	public:
		bool Get(EButtonVisibility Type, const std::function<bool()> &Read)
		{
			auto &Value = m_aVisibility[(int)Type];
			if(!Value.has_value())
				Value = Read();
			return *Value;
		}
	};

	// 任一按钮变动都可能改变相邻矩形的圆角。按按钮保存上次实际布局，不保存触摸命中结果。
	class CGameLayout
	{
		size_t m_Count = 0;
		vec2 m_ScreenSize = vec2(0.0f, 0.0f);
		bool m_Changed = false;

	public:
		struct SButton
		{
			CUnitRect m_Rect{};
			EButtonShape m_Shape = EButtonShape::NUM_SHAPES;
			bool m_Visible = false;
		};

		void Begin(size_t Count, vec2 ScreenSize)
		{
			m_Changed = m_Count != Count || m_ScreenSize != ScreenSize;
			m_Count = Count;
			m_ScreenSize = ScreenSize;
		}

		void Observe(SButton &Previous, const CUnitRect &Rect, EButtonShape Shape, bool Visible)
		{
			if(Previous.m_Rect == Rect && Previous.m_Shape == Shape && Previous.m_Visible == Visible)
				return;
			Previous = {Rect, Shape, Visible};
			m_Changed = true;
		}

		bool Changed() const { return m_Changed; }
	};

	class CButtonLabel
	{
	public:
		enum class EType
		{
			/**
			 * Label is used as is.
			 */
			PLAIN,
			/**
			 * Label is localized. Only usable for default button labels for which there must be
			 * corresponding `Localizable`-calls in code and string in the translation files.
			 */
			LOCALIZED,
			/**
			 * Icon font is used for the label.
			 */
			ICON,
			/**
			 * Number of label types.
			 */
			NUM_TYPES
		};

		EType m_Type;
		const char *m_pLabel;
	};

	// 游戏内按钮、编辑列表和样例共用标签绘制，图标与编号分别选择字体。
	void RenderButtonLabel(const CButtonLabel &Label, const CUIRect &Rect, float FontSize, int Align, const SLabelProperties &Props) const;

private:
	static constexpr const char *const DIRECT_TOUCH_INGAME_MODE_NAMES[(int)EDirectTouchIngameMode::NUM_STATES] = {"disabled", "action", "aim", "aim-relative", "fire", "hook"};
	static constexpr const char *const DIRECT_TOUCH_SPECTATE_MODE_NAMES[(int)EDirectTouchSpectateMode::NUM_STATES] = {"disabled", "aim"};
	static constexpr const char *const SHAPE_NAMES[(int)EButtonShape::NUM_SHAPES] = {"rect", "circle"};

	class CButtonVisibility
	{
	public:
		EButtonVisibility m_Type;
		bool m_Parity;

		CButtonVisibility(EButtonVisibility Type, bool Parity) :
			m_Type(Type), m_Parity(Parity) {}
	};

	class CButtonVisibilityData
	{
	public:
		const char *m_pId;
		std::function<bool()> m_Function;
	};

	CButtonVisibilityData m_aVisibilityFunctions[(int)EButtonVisibility::NUM_VISIBILITIES];

	enum
	{
		ACTION_AIM,
		ACTION_FIRE,
		ACTION_HOOK,
		NUM_ACTIONS
	};

	static constexpr const char *const LABEL_TYPE_NAMES[(int)CButtonLabel::EType::NUM_TYPES] = {"plain", "localized", "icon"};

public:
	class CTouchButtonBehavior;

	class CTouchButton
	{
	public:
		CTouchButton(CTouchControls *pTouchControls);
		CTouchButton(CTouchButton &&Other) noexcept;
		CTouchButton(const CTouchButton &Other) = delete;

		CTouchButton &operator=(const CTouchButton &Other) = delete;
		CTouchButton &operator=(CTouchButton &&Other) noexcept;

		CTouchControls *m_pTouchControls;

		CUnitRect m_UnitRect; // {0,0,BUTTON_SIZE_MINIMUM,BUTTON_SIZE_MINIMUM} = default
		CUIRect m_ScreenRect;

		EButtonShape m_Shape; // Rect = default
		int m_BackgroundCorners = 0; // only used with EButtonShape::RECT
		CGameLayout::SButton m_PreviousGameLayout;

		std::vector<CButtonVisibility> m_vVisibilities;
		std::unique_ptr<CTouchButtonBehavior> m_pBehavior; // nullptr = default. In button editor the default is bind behavior with nothing.

		bool m_VisibilityCached;
		std::chrono::nanoseconds m_VisibilityStartTime;

		void UpdatePointers();
		void UpdateScreenFromUnitRect();
		void UpdateBackgroundCorners();

		vec2 ClampTouchPosition(vec2 TouchPosition) const;
		bool IsInside(vec2 TouchPosition) const;
		void UpdateVisibilityGame(CVisibilityPass &Pass);
		void UpdateVisibilityEditor();
		bool IsVisible() const;
		// Force using Selected for button colors, Rect for rendering rects.
		void Render(std::optional<bool> Selected = std::nullopt, std::optional<CUnitRect> Rect = std::nullopt) const;
		void WriteToConfiguration(CJsonWriter *pWriter) const;
	};

	class CTouchButtonBehavior
	{
	public:
		CTouchButton *m_pTouchButton = nullptr;
		CTouchControls *m_pTouchControls = nullptr;

		bool m_Active = false; // variables below must only be used when active
		IInput::CTouchFinger m_Finger{};
		vec2 m_ActivePosition{};
		vec2 m_AccumulatedDelta{};
		std::chrono::nanoseconds m_ActivationStartTime{};

		virtual ~CTouchButtonBehavior() = default;
		virtual void Init(CTouchButton *pTouchButton)
		{
			m_pTouchButton = pTouchButton;
			m_pTouchControls = pTouchButton->m_pTouchControls;
		}

		void Reset() { SetInactive(false); }
		void SetActive(const IInput::CTouchFingerState &FingerState);
		void SetInactive(bool ByFinger)
		{
			if(m_Active)
			{
				m_Active = false;
				OnDeactivate(ByFinger);
			}
		}
		bool IsActive() const { return m_Active; }
		bool IsActive(const IInput::CTouchFinger &Finger) const;

		virtual CButtonLabel GetLabel() const = 0;
		virtual void OnActivate() {}
		virtual void OnDeactivate(bool ByFinger) {}
		virtual void OnUpdate() {}
		virtual void WriteToConfiguration(CJsonWriter *pWriter) = 0;
		virtual const char *GetBehaviorType() const = 0;
	};

	/**
	 * Abstract class for predefined behaviors.
	 *
	 * Subclasses must implemented the concrete behavior and provide the label.
	 */
	class CPredefinedTouchButtonBehavior : public CTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_TYPE = "predefined";

		CPredefinedTouchButtonBehavior(const char *pId) :
			m_pId(pId) {}

		/**
		 * Implements the serialization for predefined behaviors. Subclasses
		 * may override this, but they should call the parent function first.
		 */
		void WriteToConfiguration(CJsonWriter *pWriter) override;
		const char *GetBehaviorType() const override { return BEHAVIOR_TYPE; }
		const char *GetPredefinedType() { return m_pId; }

	private:
		const char *m_pId;
	};

	class CIngameMenuTouchButtonBehavior : public CPredefinedTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "ingame-menu";

		CIngameMenuTouchButtonBehavior() :
			CPredefinedTouchButtonBehavior(BEHAVIOR_ID) {}

		CButtonLabel GetLabel() const override;
		void OnDeactivate(bool ByFinger) override;
	};

	class CExtraMenuTouchButtonBehavior : public CPredefinedTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "extra-menu";

		CExtraMenuTouchButtonBehavior(int Number);

		CButtonLabel GetLabel() const override;
		void OnDeactivate(bool ByFinger) override;
		int GetNumber() const { return m_Number; }
		void WriteToConfiguration(CJsonWriter *pWriter) override;

	private:
		int m_Number;
		char m_aLabel[16];
	};

	class CEmoticonTouchButtonBehavior : public CPredefinedTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "emoticon";

		CEmoticonTouchButtonBehavior() :
			CPredefinedTouchButtonBehavior(BEHAVIOR_ID) {}

		CButtonLabel GetLabel() const override;
		void OnDeactivate(bool ByFinger) override;
	};

	class CSpectateTouchButtonBehavior : public CPredefinedTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "spectate";

		CSpectateTouchButtonBehavior() :
			CPredefinedTouchButtonBehavior(BEHAVIOR_ID) {}

		CButtonLabel GetLabel() const override;
		void OnDeactivate(bool ByFinger) override;
	};

	class CSwapActionTouchButtonBehavior : public CPredefinedTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "swap-action";

		CSwapActionTouchButtonBehavior() :
			CPredefinedTouchButtonBehavior(BEHAVIOR_ID) {}

		CButtonLabel GetLabel() const override;
		void OnActivate() override;
		void OnDeactivate(bool ByFinger) override;

	private:
		int m_ActiveAction = NUM_ACTIONS;
	};

	class CUseActionTouchButtonBehavior : public CPredefinedTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "use-action";

		CUseActionTouchButtonBehavior() :
			CPredefinedTouchButtonBehavior(BEHAVIOR_ID) {}

		CButtonLabel GetLabel() const override;
		void OnActivate() override;
		void OnDeactivate(bool ByFinger) override;

	private:
		int m_ActiveAction = NUM_ACTIONS;
	};

	class CJoystickTouchButtonBehavior : public CPredefinedTouchButtonBehavior
	{
	public:
		CJoystickTouchButtonBehavior(const char *pId) :
			CPredefinedTouchButtonBehavior(pId) {}

		CButtonLabel GetLabel() const override;
		void OnActivate() override;
		void OnDeactivate(bool ByFinger) override;
		void OnUpdate() override;
		int ActiveAction() const { return m_ActiveAction; }
		virtual int SelectedAction() const = 0;
		virtual bool IsRelative() const { return false; }

	private:
		int m_ActiveAction = NUM_ACTIONS;
	};

	class CJoystickActionTouchButtonBehavior : public CJoystickTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "joystick-action";

		CJoystickActionTouchButtonBehavior() :
			CJoystickTouchButtonBehavior(BEHAVIOR_ID) {}

		int SelectedAction() const override;
	};

	class CJoystickAimTouchButtonBehavior : public CJoystickTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "joystick-aim";

		CJoystickAimTouchButtonBehavior() :
			CJoystickTouchButtonBehavior(BEHAVIOR_ID) {}

		int SelectedAction() const override;
	};

	class CJoystickAimRelativeTouchButtonBehavior : public CJoystickTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "joystick-aim-relative";

		CJoystickAimRelativeTouchButtonBehavior() :
			CJoystickTouchButtonBehavior(BEHAVIOR_ID) {}

		int SelectedAction() const override;
		bool IsRelative() const override { return true; }
	};

	class CJoystickFireTouchButtonBehavior : public CJoystickTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "joystick-fire";

		CJoystickFireTouchButtonBehavior() :
			CJoystickTouchButtonBehavior(BEHAVIOR_ID) {}

		int SelectedAction() const override;
	};

	class CJoystickHookTouchButtonBehavior : public CJoystickTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_ID = "joystick-hook";

		CJoystickHookTouchButtonBehavior() :
			CJoystickTouchButtonBehavior(BEHAVIOR_ID) {}

		int SelectedAction() const override;
	};

	/**
	 * Generic behavior implementation that executes a console command like a bind.
	 */
	class CBindTouchButtonBehavior : public CTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_TYPE = "bind";

		CBindTouchButtonBehavior(const char *pLabel, CButtonLabel::EType LabelType, const char *pCommand) :
			m_Label(pLabel),
			m_LabelType(LabelType),
			m_Command(pCommand) {}

		CButtonLabel GetLabel() const override;
		const char *GetCommand() const { return m_Command.c_str(); }
		void OnActivate() override;
		void OnDeactivate(bool ByFinger) override;
		void OnUpdate() override;
		void WriteToConfiguration(CJsonWriter *pWriter) override;
		const char *GetBehaviorType() const override { return BEHAVIOR_TYPE; }

	private:
		std::string m_Label;
		CButtonLabel::EType m_LabelType;
		std::string m_Command;

		bool m_Repeating = false;
		std::chrono::nanoseconds m_LastUpdateTime;
		std::chrono::nanoseconds m_AccumulatedRepeatingTime;
	};

	/**
	 * Generic behavior implementation that switches between executing one of two or more console commands.
	 */
	class CBindToggleTouchButtonBehavior : public CTouchButtonBehavior
	{
	public:
		static constexpr const char *const BEHAVIOR_TYPE = "bind-toggle";

		class CCommand
		{
		public:
			std::string m_Label;
			CButtonLabel::EType m_LabelType;
			std::string m_Command;

			CCommand(const char *pLabel, CButtonLabel::EType LabelType, const char *pCommand) :
				m_Label(pLabel),
				m_LabelType(LabelType),
				m_Command(pCommand) {}
			CCommand() :
				m_LabelType(CButtonLabel::EType::PLAIN) {}
		};

		CBindToggleTouchButtonBehavior(std::vector<CCommand> &&vCommands) :
			m_vCommands(std::move(vCommands)) {}

		CButtonLabel GetLabel() const override;
		std::vector<CCommand> GetCommand() const { return m_vCommands; }
		size_t GetActiveCommandIndex() const { return m_ActiveCommandIndex; }
		void OnActivate() override;
		void WriteToConfiguration(CJsonWriter *pWriter) override;
		const char *GetBehaviorType() const override { return BEHAVIOR_TYPE; }

	private:
		std::vector<CCommand> m_vCommands;
		size_t m_ActiveCommandIndex = 0;
	};

private:
	/**
	 * Mode of direct touch input while ingame.
	 *
	 * Saved to the touch controls configuration.
	 */
	EDirectTouchIngameMode m_DirectTouchIngame = EDirectTouchIngameMode::ACTION;

	/**
	 * Mode of direct touch input while spectating.
	 *
	 * Saved to the touch controls configuration.
	 */
	EDirectTouchSpectateMode m_DirectTouchSpectate = EDirectTouchSpectateMode::AIM;

	/**
	 * Background color of inactive touch buttons.
	 *
	 * Saved to the touch controls configuration.
	 */
	ColorRGBA m_BackgroundColorInactive = ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f);

	/**
	 * Background color of active touch buttons.
	 *
	 * Saved to the touch controls configuration.
	 */
	ColorRGBA m_BackgroundColorActive = ColorRGBA(0.2f, 0.2f, 0.2f, 0.25f);

	/**
	 * All touch buttons.
	 *
	 * Saved to the touch controls configuration.
	 */
	std::vector<CTouchButton> m_vTouchButtons;
	CGameLayout m_GameLayout;

	/**
	 * The activation states of the different extra menus which are toggle by the extra menu button behavior.
	 */
	bool m_aExtraMenuActive[(int)EButtonVisibility::EXTRA_MENU_5 - (int)EButtonVisibility::EXTRA_MENU_1 + 1] = {false};

	/**
	 * The currently selected action which is used for direct touch and is changed and used by some button behaviors.
	 */
	int m_ActionSelected = ACTION_FIRE;

	/**
	 * Counts how many joysticks are pressed.
	 */
	int m_JoystickPressCount = 0;

	/**
	 * The action that was last activated with direct touch input, which will determine the finger that will
	 * be used to update the mouse position from direct touch input.
	 */
	int m_DirectTouchLastAction = ACTION_FIRE;
	bool m_GameTouchInputActive = false;

	class CActionState
	{
	public:
		bool m_Active = false;
		IInput::CTouchFinger m_Finger;
	};

	/**
	 * The states of the different actions for direct touch input.
	 */
	CActionState m_aDirectTouchActionStates[NUM_ACTIONS];

	/**
	 * These fingers were activating buttons that became invisible and were therefore deactivated. The fingers
	 * are stored until they are released so they do not activate direct touch input or touch buttons anymore.
	 */
	std::vector<IInput::CTouchFinger> m_vStaleFingers;

	/**
	 * 聊天按钮最近一次打开聊天的时间。同一根手指按住打开聊天时不能立刻又被
	 * “聊天按钮关闭聊天”的例外逻辑关掉，只有之后的新按下才算关闭手势。
	 */
	std::chrono::nanoseconds m_ChatToggleActivationTime{};

	/**
	 * Whether editing mode is currently active.
	 */
	bool m_EditingActive = false;

	/**
	 * Whether there are changes to the current configuration in editing mode.
	 */
	bool m_EditingChanges = false;

	void InitVisibilityFunctions();
	int NextActiveAction(int Action) const;
	int NextDirectTouchAction() const;
	void UpdateButtonsGame(std::vector<IInput::CTouchFingerState> &vRemainingTouchFingerStates);
	// 聊天激活时触摸层整体停用，但原聊天按钮要能再按一次关闭聊天（等价 Esc）。
	bool IsChatToggleButton(const CTouchButton &Button) const;
	void CloseChatFromTouch(std::vector<IInput::CTouchFingerState> &vTouchFingerStates);
	void RenderChatCloseButtons();
	void ResetButtons();
	void RenderButtonsGame(vec2 ScreenSize);
	vec2 CalculateScreenSize() const;

	bool ParseConfiguration(const void *pFileData, size_t FileLength);
	std::optional<EDirectTouchIngameMode> ParseDirectTouchIngameMode(const json_value *pModeValue);
	std::optional<EDirectTouchSpectateMode> ParseDirectTouchSpectateMode(const json_value *pModeValue);
	std::optional<ColorRGBA> ParseColor(const json_value *pColorValue, const char *pAttributeName, std::optional<ColorRGBA> DefaultColor) const;
	std::optional<CTouchButton> ParseButton(const json_value *pButtonObject);
	std::unique_ptr<CTouchButtonBehavior> ParseBehavior(const json_value *pBehaviorObject);
	std::unique_ptr<CPredefinedTouchButtonBehavior> ParsePredefinedBehavior(const json_value *pBehaviorObject);
	std::unique_ptr<CExtraMenuTouchButtonBehavior> ParseExtraMenuBehavior(const json_value *pBehaviorObject);
	std::unique_ptr<CBindTouchButtonBehavior> ParseBindBehavior(const json_value *pBehaviorObject);
	std::unique_ptr<CBindToggleTouchButtonBehavior> ParseBindToggleBehavior(const json_value *pBehaviorObject);
	void WriteConfiguration(CJsonWriter *pWriter);

	std::vector<ivec2> m_vTargets;
	std::vector<CUnitRect> m_vLastUpdateRects;
	std::vector<CUnitRect> m_vXSortedRects;
	std::vector<CUnitRect> m_vYSortedRects;
	int m_LastWidth = -10;
	int m_LastHeight = -10;
	void BuildPositionXY(std::vector<CUnitRect> vVisibleButtonRects, CUnitRect MyRect);
	std::optional<CUnitRect> FindPositionXY(std::vector<CUnitRect> &vVisibleButtonRects, CUnitRect MyRect);
	CUnitRect FindSizeWH(std::vector<CUnitRect> vVisibleButtonRects, CUnitRect MyRect);

	// This is how editor render buttons.
	void RenderButtonsEditor();
	// This is how editor deal with touch inputs.
	void UpdateButtonsEditor(const std::vector<IInput::CTouchFingerState> &vTouchFingerStates);
	void ShowNoSpacePopup();
	void UpdateSampleButton(const CTouchButton &SrcButton);

	// For process fingerstates in button editor.
	bool m_PreventSaving = false;
	std::optional<IInput::CTouchFingerState> m_ActiveFingerState;
	std::optional<IInput::CTouchFingerState> m_ZoomFingerState;
	std::optional<IInput::CTouchFingerState> m_LongPressFingerState;
	vec2 m_ZoomStartPos = vec2(0.0f, 0.0f);
	vec2 m_AccumulatedDelta = vec2(0.0f, 0.0f);
	std::vector<IInput::CTouchFingerState> m_vLongPressExclusions;
	std::array<bool, (size_t)EButtonVisibility::NUM_VISIBILITIES> m_aVirtualVisibilities;

	// Partially copied so it looks the same as m_pSelectedButton. Follows along the fingers while sliding.
	std::unique_ptr<CTouchButton> m_pSampleButton = nullptr;
	// For rendering. Calculated from m_pSampleButton's m_UnitRect, will not overlapping with any rect.
	std::optional<CUnitRect> m_ShownRect;
	bool m_SamplePlacementBlocked = false;
	CTouchButton *m_pSelectedButton = nullptr;

	bool m_UnsavedChanges = false;
	bool m_PreviewAllButtons = false;

public:
	CTouchButton *NewButton();
	void DeleteSelectedButton();
	bool IsRectOverlapping(CUnitRect MyRect, EButtonShape Shape) const;
	std::optional<CUnitRect> UpdatePosition(CUnitRect MyRect, EButtonShape Shape, bool Ignore = false); // If Ignore == true, then the function will also try to avoid m_pSelectedButton.
	void ResetButtonPointers();
	void ResetVirtualVisibilities();
	CUIRect CalculateScreenFromUnitRect(CUnitRect Unit, EButtonShape Shape = EButtonShape::RECT) const;
	CUnitRect CalculateHitbox(const CUnitRect &Rect, EButtonShape Shape) const;

	// Getters and setters.
	bool HasUnsavedChanges() const { return m_UnsavedChanges; }
	void SetUnsavedChanges(bool UnsavedChanges) { m_UnsavedChanges = UnsavedChanges; }
	std::array<bool, (size_t)EButtonVisibility::NUM_VISIBILITIES> VirtualVisibilities() const { return m_aVirtualVisibilities; }
	void ReverseVirtualVisibilities(int Number) { m_aVirtualVisibilities[Number] = !m_aVirtualVisibilities[Number]; }
	std::optional<CUnitRect> ShownRect() const { return m_ShownRect; }
	void SetShownRect(std::optional<CUnitRect> Rect)
	{
		m_ShownRect = Rect;
		m_SamplePlacementBlocked = false;
	}
	CTouchButton *SelectedButton() const { return m_pSelectedButton; }
	void SetSelectedButton(CTouchButton *TargetButton) { m_pSelectedButton = TargetButton; }
	void RemakeSampleButton();
	CTouchButton *SampleButton() const { return m_pSampleButton.get(); }
	bool IsButtonEditing() const { return m_pSelectedButton != nullptr || m_pSampleButton != nullptr; }
	ColorRGBA DefaultBackgroundColorInactive() const { return ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f); }
	ColorRGBA DefaultBackgroundColorActive() const { return ColorRGBA(0.2f, 0.2f, 0.2f, 0.25f); }
	ColorRGBA BackgroundColorInactive() const { return m_BackgroundColorInactive; }
	ColorRGBA BackgroundColorActive() const { return m_BackgroundColorActive; }
	void SetBackgroundColorInactive(ColorRGBA Color) { m_BackgroundColorInactive = Color; }
	void SetBackgroundColorActive(ColorRGBA Color) { m_BackgroundColorActive = Color; }
	std::vector<CTouchButton *> GetButtonsEditor();
	bool PreviewAllButtons() const { return m_PreviewAllButtons; }
	void SetPreviewAllButtons(bool Preview) { m_PreviewAllButtons = Preview; }

	// Set the EPopupType and call
	enum class EPopupType
	{
		// Unsaved settings when changing selected button.
		BUTTON_CHANGED,
		// FindPositionXY can't find an empty space for the selected button(Currently it's overlapping).
		NO_SPACE,
		// Selected button is not visible.
		BUTTON_INVISIBLE,
		NUM_POPUPS
	};

	// These things must be set before opening the menu for calling the popup.
	// After setting these, use GameClient()->m_Menus.SetActive(true), then the popup could be called automatically if EPopupType is not NUM_POPUPS.
	class CPopupParam
	{
	public:
		EPopupType m_PopupType = EPopupType::NUM_POPUPS;
		CTouchButton *m_pOldSelectedButton = nullptr;
		CTouchButton *m_pNewSelectedButton = nullptr;
		bool m_KeepMenuOpen = false;
	};

	CPopupParam RequiredPopup();

	// The issues won't be resolved until the Button Editor is rendered. If you want to solve issues right now don't use this.
	// This is usually for update cached settings in button editor.
	enum class EIssueType
	{
		CACHE_SETTINGS, // Update Cached settings from m_pTargetButton.
		SAVE_SETTINGS, // Save Cached settings to m_pTargetButton.
		CACHE_POSITION, // Update position from m_pTargetButton.
		NUM_ISSUES
	};

	class CIssueParam
	{
	public:
		bool m_Resolved = true;
		CTouchButton *m_pTargetButton = nullptr;
	};

	bool AnyIssueNotResolved() const;
	std::array<CTouchControls::CIssueParam, (unsigned)CTouchControls::EIssueType::NUM_ISSUES> Issues();

private:
	CPopupParam m_PopupParam;
	std::array<CIssueParam, (int)EIssueType::NUM_ISSUES> m_aIssueParam;
};

#endif
