// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "binds_deepfly_mode.h"

#include <engine/keys.h>

static bool IsCommandWithName(const char *pCommand, const char *pName)
{
	const char *pRest = str_startswith_nocase(pCommand, pName);
	return pRest != nullptr && (*pRest == '\0' || str_isspace(*pRest));
}

bool IsDeepflyFireCommand(const char *pCommand)
{
	return str_comp_nocase(pCommand, "+fire") == 0;
}

bool IsDeepflyDummyHammerToggleCommand(const char *pCommand)
{
	return str_comp_nocase(pCommand, "+toggle cl_dummy_hammer 1 0") == 0;
}

static bool IsDeepflyHookCommand(const char *pCommand)
{
	return str_comp_nocase(pCommand, "+hook") == 0;
}

bool IsIndirectDeepflyScriptCommand(const char *pCommand)
{
	// These commands only switch the actual fire bind indirectly, e.g.
	// `bind mouse4 "bind mouse1 \"+fire\""` or `bind t "exec cfg\\clean.cfg"`.
	// The HUD mode is refreshed again when those nested bind commands run, so
	// the wrapper script itself should not count as a deepfly custom bind.
	return IsCommandWithName(pCommand, "bind") ||
	       IsCommandWithName(pCommand, "unbind") ||
	       str_comp_nocase(pCommand, "unbindall") == 0 ||
	       IsCommandWithName(pCommand, "exec");
}

bool IsDeepflyAuxiliaryCommand(const char *pCommand)
{
	if(str_comp_nocase(pCommand, "+weapon1") == 0)
		return true;
	if(str_comp_nocase(pCommand, "dummy_reset") == 0)
		return true;
	if(IsCommandWithName(pCommand, "echo"))
		return true;
	if(str_comp_nocase(pCommand, "+showhookcoll") == 0)
		return true;
	// 表情类命令与深飞判定无关：发射键上常附加 emote/emote_cycle，
	// 不应让这些多命令里的无关部分把 DF/HDF bind 误判为 Custom。
	if(str_comp_nocase(pCommand, "+emote") == 0)
		return true;
	if(IsCommandWithName(pCommand, "emote"))
		return true;
	if(IsCommandWithName(pCommand, "emote_cycle"))
		return true;
	return false;
}

static bool ExtractExecFilename(const char *pCommand, std::string &OutFilename)
{
	const char *pRest = str_startswith_nocase(pCommand, "exec");
	if(pRest == nullptr || !str_isspace(*pRest))
		return false;
	while(str_isspace(*pRest))
		++pRest;
	if(*pRest == '\0')
		return false;

	OutFilename.clear();
	if(*pRest == '"')
	{
		++pRest;
		while(*pRest != '\0' && *pRest != '"')
		{
			if(*pRest == '\\' && (pRest[1] == '\\' || pRest[1] == '"'))
				++pRest;
			OutFilename.push_back(*pRest++);
		}
		if(*pRest != '"')
			return false;
		++pRest;
		while(str_isspace(*pRest))
			++pRest;
		return *pRest == '\0';
	}

	while(*pRest != '\0')
		OutFilename.push_back(*pRest++);
	return !OutFilename.empty();
}

template<typename F>
static void ForEachScriptLineCommand(const std::string &Content, F &&Fn)
{
	size_t Start = 0;
	while(Start <= Content.size())
	{
		size_t End = Content.find('\n', Start);
		if(End == std::string::npos)
			End = Content.size();
		size_t LineEnd = End;
		if(LineEnd > Start && Content[LineEnd - 1] == '\r')
			--LineEnd;
		const std::string Line(Content, Start, LineEnd - Start);
		ForEachTopLevelBindCommand(Line.c_str(), Fn);
		if(End >= Content.size())
			break;
		Start = End + 1;
	}
}

struct SDeepflyCommandFlags
{
	bool m_HasFire = false;
	bool m_HasHook = false;
	bool m_HasDummyHammerToggle = false;
	bool m_HasOtherCommand = false;
	bool m_HasIndirectScriptCommand = false;
};

static void AnalyzeDeepflyCommand(const char *pCommand, SDeepflyCommandFlags &Flags, FDeepflyExecResolver pResolveExec, void *pUserData, int Depth)
{
	if(IsIndirectDeepflyScriptCommand(pCommand))
	{
		// `exec fire.cfg` 这类只放输入命令的叶子脚本等价于把命令内联到当前 bind；
		// 含 bind/unbind/exec 的切换脚本仍是间接脚本，由脚本执行后的 bind 刷新模式。
		if(Depth < 4 && pResolveExec != nullptr)
		{
			std::string Filename;
			std::string Content;
			if(ExtractExecFilename(pCommand, Filename) && pResolveExec(pUserData, Filename.c_str(), Content))
			{
				bool HasScriptCommand = false;
				ForEachScriptLineCommand(Content, [&](const char *pLineCommand) {
					if(IsIndirectDeepflyScriptCommand(pLineCommand))
						HasScriptCommand = true;
				});
				if(!HasScriptCommand)
				{
					ForEachScriptLineCommand(Content, [&](const char *pLineCommand) {
						AnalyzeDeepflyCommand(pLineCommand, Flags, pResolveExec, pUserData, Depth + 1);
					});
					return;
				}
			}
		}
		Flags.m_HasIndirectScriptCommand = true;
		return;
	}

	if(IsDeepflyFireCommand(pCommand))
		Flags.m_HasFire = true;
	else if(IsDeepflyHookCommand(pCommand))
		Flags.m_HasHook = true;
	else if(IsDeepflyDummyHammerToggleCommand(pCommand))
		Flags.m_HasDummyHammerToggle = true;
	else if(!IsDeepflyAuxiliaryCommand(pCommand))
		Flags.m_HasOtherCommand = true;
}

int DetectDeepflyModeFromBindCommand(const char *pCommand, FDeepflyExecResolver pResolveExec, void *pUserData)
{
	if(!pCommand || pCommand[0] == '\0')
		return DEEPFLY_MODE_NONE;

	SDeepflyCommandFlags Flags;
	ForEachTopLevelBindCommand(pCommand, [&](const char *pNormalizedCommand) {
		AnalyzeDeepflyCommand(pNormalizedCommand, Flags, pResolveExec, pUserData, 0);
	});

	if(!Flags.m_HasFire && !Flags.m_HasDummyHammerToggle)
		return DEEPFLY_MODE_NONE;
	if(Flags.m_HasOtherCommand || Flags.m_HasIndirectScriptCommand)
		return DEEPFLY_MODE_CUSTOM;
	if(Flags.m_HasFire && Flags.m_HasDummyHammerToggle)
		return DEEPFLY_MODE_DF;
	if(Flags.m_HasDummyHammerToggle && Flags.m_HasHook)
		return DEEPFLY_MODE_PF;
	if(Flags.m_HasDummyHammerToggle)
		return DEEPFLY_MODE_HDF;
	return DEEPFLY_MODE_NORMAL;
}

static int DeepflyModePriority(int Mode)
{
	switch(Mode)
	{
	case DEEPFLY_MODE_CUSTOM: return 5;
	case DEEPFLY_MODE_DF: return 4;
	case DEEPFLY_MODE_PF: return 3;
	case DEEPFLY_MODE_HDF: return 2;
	case DEEPFLY_MODE_NORMAL: return 1;
	default: return 0;
	}
}

int DetectDeepflyModeFromBindings(const SDeepflyBinding *pBindings, size_t NumBindings, FDeepflyExecResolver pResolveExec, void *pUserData)
{
	if(pBindings == nullptr || NumBindings == 0)
		return DEEPFLY_MODE_NORMAL;

	const auto DetectForKeys = [&](bool PrimaryMouseFireKeysOnly) {
		int Result = DEEPFLY_MODE_NONE;
		for(size_t i = 0; i < NumBindings; ++i)
		{
			const int Key = pBindings[i].m_Key;
			if(PrimaryMouseFireKeysOnly && Key != KEY_MOUSE_1 && Key != KEY_MOUSE_2)
				continue;
			const int Mode = DetectDeepflyModeFromBindCommand(pBindings[i].m_pCommand, pResolveExec, pUserData);
			if(DeepflyModePriority(Mode) > DeepflyModePriority(Result))
				Result = Mode;
		}
		return Result;
	};

	// 正常/DF/HDF 模式由主开火键决定：其余键上额外的单键 DF、模式切换键不应覆盖当前模式。
	int Result = DetectForKeys(true);
	if(Result != DEEPFLY_MODE_NONE)
		return Result;
	Result = DetectForKeys(false);
	return Result != DEEPFLY_MODE_NONE ? Result : DEEPFLY_MODE_NORMAL;
}
