/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_SHARED_CONFIG_H
#define ENGINE_SHARED_CONFIG_H

#include <base/detect.h>
#include <base/math.h>

#include <engine/config.h>
#include <engine/console.h>
#include <engine/shared/memheap.h>

#include <algorithm>
#include <string>
#include <vector>

// include protocol for MAX_CLIENT used in config_variables
#include <engine/shared/protocol.h>

static constexpr const char *DEFAULT_SAVED_RCON_USER = "local-server";

#define AUTOEXEC_FILE "autoexec.cfg"
#define AUTOEXEC_CLIENT_FILE "autoexec_client.cfg"
#define AUTOEXEC_SERVER_FILE "autoexec_server.cfg"
#define MAX_CALLBACKS 64;

class CConfig
{
public:
#define MACRO_CONFIG_INT(Name, ScriptName, Def, Min, Max, Flags, Desc) \
	static constexpr int ms_##Name = Def; \
	int m_##Name;
#define MACRO_CONFIG_COL(Name, ScriptName, Def, Flags, Desc) \
	static constexpr unsigned ms_##Name = Def; \
	unsigned m_##Name;
#define MACRO_CONFIG_STR(Name, ScriptName, Len, Def, Flags, Desc) \
	static constexpr const char *ms_p##Name = Def; \
	char m_##Name[Len]; // Flawfinder: ignore
#define SET_CONFIG_DOMAIN(ConfigDomain) ;
#include "config_includes.h"
#undef MACRO_CONFIG_INT
#undef MACRO_CONFIG_COL
#undef MACRO_CONFIG_STR
#undef SET_CONFIG_DOMAIN

	static constexpr int ms_QmPerfDebugThresholdMs = 50;
	bool m_QmPerfEnabled;
	int m_QmPerfDebugThresholdMs;
};

// 校验和与 TeeHistorian 按字节清零 CConfig，启动默认值由配置实例显式初始化。
constexpr CConfig InitialConfigValues()
{
	CConfig Config{};
	Config.m_QmPerfDebugThresholdMs = CConfig::ms_QmPerfDebugThresholdMs;
	return Config;
}

extern CConfig g_Config;

// 上下限相同表示不限范围，否则上限为零表示仅限制下限。
namespace ConfigLimits
{
	class CIntLimits
	{
	public:
		int m_Min = 0;
		int m_Max = 0;
	};

#define MACRO_CONFIG_INT(Name, ScriptName, Def, Min, Max, Flags, Desc) \
	inline constexpr CIntLimits Name{Min, Max};
#define MACRO_CONFIG_COL(Name, ScriptName, Def, Flags, Desc)
#define MACRO_CONFIG_STR(Name, ScriptName, Len, Def, Flags, Desc)
#define SET_CONFIG_DOMAIN(ConfigDomain)
#include "config_includes.h"
#undef SET_CONFIG_DOMAIN
#undef MACRO_CONFIG_INT
#undef MACRO_CONFIG_COL
#undef MACRO_CONFIG_STR
}

static constexpr int QM_FAST_INPUT_GAMMA_UI_MAX = 600;
static constexpr int QM_FAST_INPUT_GAMMA_EFFECTIVE_MAX = 600;

constexpr int QmFastInputGammaClampUiAmount(int GammaUiAmount)
{
	if(GammaUiAmount <= 0)
		return 0;
	if(GammaUiAmount >= QM_FAST_INPUT_GAMMA_UI_MAX)
		return QM_FAST_INPUT_GAMMA_UI_MAX;
	return GammaUiAmount;
}

constexpr int QmFastInputGammaUiToEffectiveAmount(int GammaUiAmount)
{
	return QmFastInputGammaClampUiAmount(GammaUiAmount);
}

constexpr int QmFastInputGammaEffectiveToUiAmount(int EffectiveAmount)
{
	return QmFastInputGammaClampUiAmount(EffectiveAmount);
}

/**
 * The default values of all config variables in @link CConfig @endlink.
 */
namespace DefaultConfig
{
#define MACRO_CONFIG_INT(Name, ScriptName, Def, Min, Max, Flags, Desc) \
	/** Default value of the integer config variable 'ScriptName' (see CConfig::m_##Name). */ \
	static constexpr int Name = Def;
#define MACRO_CONFIG_COL(Name, ScriptName, Def, Flags, Desc) \
	/** Default value of the color config variable 'ScriptName' (see CConfig::m_##Name). */ \
	static constexpr unsigned Name = Def;
#define MACRO_CONFIG_STR(Name, ScriptName, Len, Def, Flags, Desc) \
	/** Default value of the string config variable 'ScriptName' (see CConfig::m_##Name). */ \
	static constexpr const char *const Name = Def;
#define SET_CONFIG_DOMAIN(ConfigDomain) ;
#include "config_includes.h"
#undef MACRO_CONFIG_INT
#undef MACRO_CONFIG_COL
#undef MACRO_CONFIG_STR
#undef SET_CONFIG_DOMAIN
}

struct SQmFastInputSettings
{
	bool m_Enabled = false;
	int m_FastAmountMs = 0;
	int m_BasePredictionMarginMs = 10;
};

constexpr float QmEffectiveFastInputOffsetTicks(const SQmFastInputSettings &Settings)
{
	if(!Settings.m_Enabled)
		return 0.0f;
	return Settings.m_FastAmountMs > 0 ? Settings.m_FastAmountMs / 20.0f : 0.0f;
}

constexpr int QmCeilPositiveFastInputTicks(float OffsetTicks)
{
	return OffsetTicks <= 0.0f ? 0 : (int)OffsetTicks + ((float)(int)OffsetTicks < OffsetTicks ? 1 : 0);
}

constexpr int QmFastInputPredictionTicks(float OffsetTicks)
{
	return QmCeilPositiveFastInputTicks(OffsetTicks);
}

constexpr void QmApplyFastInputOffset(float OffsetTicks, int &Tick, float &Intra)
{
	if(OffsetTicks <= 0.0f)
		return;

	const int WholeTicks = (int)OffsetTicks;
	const float OffsetIntra = OffsetTicks - (float)WholeTicks;
	const float CombinedIntra = Intra + OffsetIntra;
	const int CarryOverTicks = (int)CombinedIntra;

	Tick += WholeTicks + CarryOverTicks;
	Intra = CombinedIntra - (float)CarryOverTicks;
}

constexpr bool QmEffectiveFastInputOthers(bool FastInputEnabled, bool FastOthers)
{
	return FastInputEnabled && FastOthers;
}

constexpr int QmFastInputBasePredictionMarginMs(const SQmFastInputSettings &Settings)
{
	const int FastInputMargin = Settings.m_Enabled && Settings.m_FastAmountMs > 0 ? Settings.m_FastAmountMs : 0;
	return Settings.m_BasePredictionMarginMs > FastInputMargin ? Settings.m_BasePredictionMarginMs : FastInputMargin;
}

constexpr int QmComputeAutoPredictionMargin(int BaseMargin, float MeasuredPingMargin, float AverageLatencyMs, float LivePredictionMs, float JitterMs, bool ConnectionProblems)
{
	const float LiveConnectionMargin = std::max({MeasuredPingMargin, AverageLatencyMs, LivePredictionMs});
	const float ExcessLatencyMargin = std::max(0.0f, LiveConnectionMargin - BaseMargin) / 6.0f;
	const float JitterMargin = std::max(0.0f, JitterMs - 2.0f) * 0.75f;
	const float ConnectionMargin = BaseMargin + ExcessLatencyMargin + JitterMargin + (ConnectionProblems ? 10.0f : 0.0f);
	return std::clamp(round_to_int(ConnectionMargin), 1, 300);
}

// Note: The values of some of these flags cannot be changed because they are recorded to Teehistorian files.
enum
{
	CFGFLAG_SAVE = 1 << 0,
	CFGFLAG_CLIENT = 1 << 1,
	CFGFLAG_SERVER = 1 << 2,
	CFGFLAG_DEBUG_CLIENT =
#ifdef CONF_DEBUG
		CFGFLAG_CLIENT,
#else
		0,
#endif
	CFGFLAG_DEBUG_SERVER =
#ifdef CONF_DEBUG
		CFGFLAG_SERVER,
#else
		0,
#endif
	CFGFLAG_STORE = 1 << 3,
	// 1 << 4 has been removed. Do not reuse this flag.
	CFGFLAG_ECON = 1 << 5,
	CMDFLAG_TEST = 1 << 6,
	CFGFLAG_CHAT = 1 << 7,
	CFGFLAG_GAME = 1 << 8,
	CFGFLAG_NONTEEHISTORIC = 1 << 9,
	CFGFLAG_COLLIGHT = 1 << 10,
	CFGFLAG_COLLIGHT7 = 1 << 11,
	CFGFLAG_COLALPHA = 1 << 12,
	CFGFLAG_INSENSITIVE = 1 << 13,
	CMDFLAG_PRACTICE = 1 << 14,
};

struct SConfigVariable
{
	ConfigDomain m_ConfigDomain;
	enum EVariableType
	{
		VAR_INT,
		VAR_COLOR,
		VAR_STRING,
	};
	IConsole *m_pConsole;
	const char *m_pScriptName;
	EVariableType m_Type;
	int m_Flags;
	const char *m_pHelp;
	const char *m_pHelpLocalizeKey;
	// Note that this only applies to the console command and the SetValue function,
	// but the underlying config variable can still be modified programmatically.
	bool m_ReadOnly = false;
	// 只记录通过控制台/配置文件成功赋值，查询和内置默认值不算用户选择。
	bool m_HasExplicitValue = false;
	// 临时写盘覆盖：运行时值被程序临时改写时，Save() 改写出这里保存的用户真实值，
	// 避免把临时状态写进配置文件。目前只有整数变量读取这两个字段。
	bool m_HasSaveValueOverride = false;
	int m_SaveValueOverride = 0;
	// 接管来源标识（例如 "qm_zen_mode"），仅用于设置页提示，空表示未登记来源。
	const char *m_pSaveValueOverrideOwner = nullptr;

	void SetSaveValueOverride(bool Active, int Value, const char *pOwnerId = nullptr)
	{
		m_HasSaveValueOverride = Active;
		m_SaveValueOverride = Value;
		m_pSaveValueOverrideOwner = Active ? pOwnerId : nullptr;
	}

	SConfigVariable(IConsole *pConsole, const char *pScriptName, EVariableType Type, int Flags, const char *pHelp, const char *pHelpLocalizeKey) :
		m_pConsole(pConsole),
		m_pScriptName(pScriptName),
		m_Type(Type),
		m_Flags(Flags),
		m_pHelp(pHelp),
		m_pHelpLocalizeKey(pHelpLocalizeKey)
	{
	}

	virtual ~SConfigVariable() = default;

	virtual void Register() = 0;
	virtual bool IsDefault() const = 0;
	virtual size_t MaxSerializedSize() const = 0;
	virtual void Serialize(char *pOut, size_t Size) const = 0;
	/** 面向玩家展示的序列化形式（颜色输出为 $RRGGBB 而不是打包整数）。 */
	virtual void SerializeHumanReadable(char *pOut, size_t Size) const = 0;
	virtual void ResetToDefault() = 0;
	virtual void ResetToOld() = 0;

protected:
	void ExecuteLine(const char *pLine) const;
	bool CheckReadOnly() const;
};

struct SIntConfigVariable : public SConfigVariable
{
	int *m_pVariable;
	int m_Default;
	int m_Min;
	int m_Max;
	int m_OldValue;

	SIntConfigVariable(IConsole *pConsole, const char *pScriptName, EVariableType Type, int Flags, const char *pHelp, const char *pHelpLocalizeKey, int *pVariable, int Default, int Min, int Max) :
		SConfigVariable(pConsole, pScriptName, Type, Flags, pHelp, pHelpLocalizeKey),
		m_pVariable(pVariable),
		m_Default(Default),
		m_Min(Min),
		m_Max(Max),
		m_OldValue(Default)
	{
		*m_pVariable = m_Default;
	}

	~SIntConfigVariable() override = default;

	static void CommandCallback(IConsole::IResult *pResult, void *pUserData);
	void Register() override;
	bool IsDefault() const override;
	size_t MaxSerializedSize() const override;
	void Serialize(char *pOut, size_t Size, int Value) const;
	void Serialize(char *pOut, size_t Size) const override;
	void SerializeHumanReadable(char *pOut, size_t Size) const override;
	void SetValue(int Value);
	void ResetToDefault() override;
	void ResetToOld() override;
};

struct SColorConfigVariable : public SConfigVariable
{
	unsigned *m_pVariable;
	unsigned m_Default;
	float m_DarkestLighting;
	bool m_Alpha;
	EColorInputAlphaMode m_LastInputAlphaMode;
	unsigned m_OldValue;

	SColorConfigVariable(IConsole *pConsole, const char *pScriptName, EVariableType Type, int Flags, const char *pHelp, const char *pHelpLocalizeKey, unsigned *pVariable, unsigned Default) :
		SConfigVariable(pConsole, pScriptName, Type, Flags, pHelp, pHelpLocalizeKey),
		m_pVariable(pVariable),
		m_Default(Default),
		m_Alpha(Flags & CFGFLAG_COLALPHA),
		m_LastInputAlphaMode(EColorInputAlphaMode::PACKED),
		m_OldValue(Default)
	{
		*m_pVariable = m_Default;
		if(Flags & CFGFLAG_COLLIGHT)
		{
			m_DarkestLighting = ColorHSLA::DARKEST_LGT;
		}
		else if(Flags & CFGFLAG_COLLIGHT7)
		{
			m_DarkestLighting = ColorHSLA::DARKEST_LGT7;
		}
		else
		{
			m_DarkestLighting = 0.0f;
		}
	}

	~SColorConfigVariable() override = default;

	static void CommandCallback(IConsole::IResult *pResult, void *pUserData);
	void Register() override;
	bool IsDefault() const override;
	size_t MaxSerializedSize() const override;
	void Serialize(char *pOut, size_t Size, unsigned Value) const;
	void Serialize(char *pOut, size_t Size) const override;
	void SerializeHumanReadable(char *pOut, size_t Size) const override;
	void SetValue(unsigned Value);
	void ResetToDefault() override;
	void ResetToOld() override;
};

struct SStringConfigVariable : public SConfigVariable
{
	char *m_pStr;
	const char *m_pDefault;
	size_t m_MaxSize;
	char *m_pOldValue;

	SStringConfigVariable(IConsole *pConsole, const char *pScriptName, EVariableType Type, int Flags, const char *pHelp, const char *pHelpLocalizeKey, char *pStr, const char *pDefault, size_t MaxSize, char *pOldValue);
	~SStringConfigVariable() override = default;

	static void CommandCallback(IConsole::IResult *pResult, void *pUserData);
	void Register() override;
	bool IsDefault() const override;
	size_t MaxSerializedSize() const override;
	void Serialize(char *pOut, size_t Size, const char *pValue) const;
	void Serialize(char *pOut, size_t Size) const override;
	void SerializeHumanReadable(char *pOut, size_t Size) const override;
	void SetValue(const char *pValue);
	void ResetToDefault() override;
	void ResetToOld() override;
};

class CConfigManager : public IConfigManager
{
	IConsole *m_pConsole;
	class IStorage *m_pStorage;

	IOHANDLE m_aConfigFile[ConfigDomain::NUM];
	bool m_aFailed[ConfigDomain::NUM];

	struct SConfigFileState
	{
		bool m_Readable = false;
		bool m_Exists = false;
		std::string m_Content;
	};
	SConfigFileState m_aSaveState[ConfigDomain::NUM];
	std::string m_LastSaveError;
	void SetSaveError(const char *pStage, const char *pPath);
	bool ReadConfigFileState(const char *pPath, SConfigFileState &State) const;
	bool ReadConfigFileStateWithRetry(const char *pPath, SConfigFileState &State) const;
	bool CheckConfigFiles(bool RefreshBaseline = false);

	struct SCallback
	{
		SAVECALLBACKFUNC m_pfnFunc;
		void *m_pUserData;

		SCallback(SAVECALLBACKFUNC pfnFunc, void *pUserData) :
			m_pfnFunc(pfnFunc),
			m_pUserData(pUserData)
		{
		}
	};
	std::vector<SCallback> m_avCallbacks[ConfigDomain::NUM];

	std::vector<SConfigVariable *> m_vpAllVariables;
	std::vector<SConfigVariable *> m_vpGameVariables;
	std::vector<const char *> m_avpUnknownCommands[ConfigDomain::NUM];
	CHeap m_ConfigHeap;
	bool m_Initialized = false;
	bool m_SaveInProgress = false;
	bool m_UnknownCommandsIncomplete = false;

	static void Con_Reset(IConsole::IResult *pResult, void *pUserData);
	static void Con_Toggle(IConsole::IResult *pResult, void *pUserData);
	static void Con_ToggleStroke(IConsole::IResult *pResult, void *pUserData);
	static void Con_ToggleRestore(IConsole::IResult *pResult, void *pUserData);

public:
	explicit CConfigManager(CHeap::FAllocate Allocate = std::malloc);

	void Init() override;
	void Reset(const char *pScriptName) override;
	void ResetGameSettings() override;
	void SetReadOnly(const char *pScriptName, bool ReadOnly) override;
	void SetGameSettingsReadOnly(bool ReadOnly) override;
	void SetSaveValueOverride(const char *pScriptName, bool Active, int Value = 0, const char *pOwnerId = nullptr) override;
	const char *SaveValueOverrideOwner(const int *pValue) const override;
	int RealValue(const int *pValue) const override;
	bool Save(bool Force = false) override;
	const char *LastSaveError() const override;

	CConfig *Values() override { return &g_Config; }

	void RegisterCallback(SAVECALLBACKFUNC pfnFunc, void *pUserData, ConfigDomain ConfigDomain = ConfigDomain::QMCLIENT) override;

	void WriteLine(const char *pLine, ConfigDomain ConfigDomain = ConfigDomain::QMCLIENT) override;
	void MarkSaveFailed(ConfigDomain Domain = ConfigDomain::QMCLIENT) override { m_aFailed[Domain] = true; }

	void StoreUnknownCommand(const char *pCommand, ConfigDomain ConfigDomain = ConfigDomain::QMCLIENT) override;

	void PossibleConfigVariables(const char *pStr, int FlagMask, POSSIBLECFGFUNC pfnCallback, void *pUserData) override;
	const SConfigVariable *FindVariable(const char *pScriptName) const override;
	EColorInputAlphaMode ColorValueInputAlphaMode(const char *pScriptName) const override;
};

bool QmConfigMigrationPending(class IStorage *pStorage);
bool QmFinalizeConfigMigration(class IStorage *pStorage);
// v3：收集变量配置的候选读取路径（qmclient/settings.cfg 优先，否则按 v2 → v1 → v0 回退）。
void QmGetVariableConfigLoadPaths(class IStorage *pStorage, std::vector<const char *> &vOut);

#endif
