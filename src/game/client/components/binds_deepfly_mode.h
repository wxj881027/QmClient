// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_BINDS_DEEPFLY_MODE_H
#define GAME_CLIENT_COMPONENTS_BINDS_DEEPFLY_MODE_H

#include "qmclient/bind_editor.h"

#include <base/system.h>

#include <algorithm>
#include <cstddef>
#include <string>

// NOLINTNEXTLINE(misc-use-internal-linkage)
enum EDeepflyMode
{
	DEEPFLY_MODE_NONE = -1,
	DEEPFLY_MODE_NORMAL = 0,
	DEEPFLY_MODE_DF = 1,
	DEEPFLY_MODE_HDF = 2,
	DEEPFLY_MODE_CUSTOM = 3,
	DEEPFLY_MODE_PF = 4,
};

static void NormalizeBindCommand(const char *pCommand, char *pNormalized, size_t NormalizedSize, const char *pEnd = nullptr)
{
	if(NormalizedSize == 0)
		return;

	size_t OutLen = 0;
	bool PendingSpace = false;
	for(; pCommand != pEnd && *pCommand != '\0' && OutLen + 1 < NormalizedSize; ++pCommand)
	{
		if(str_isspace(*pCommand))
		{
			PendingSpace = OutLen > 0;
			continue;
		}

		if(PendingSpace)
		{
			if(OutLen + 2 >= NormalizedSize)
				break;
			pNormalized[OutLen++] = ' ';
			PendingSpace = false;
		}
		pNormalized[OutLen++] = *pCommand;
	}

	pNormalized[OutLen] = '\0';
}

template<typename F>
static void ForEachTopLevelBindCommand(const char *pCommand, F &&Fn)
{
	if(!pCommand)
		return;

	if(const char *pWithoutPrefix = str_startswith(pCommand, "mc;"))
		pCommand = pWithoutPrefix;

	const char *pStart = pCommand;
	bool InQuotes = false;
	const auto FlushCommand = [&](const char *pEnd) {
		char aNormalized[qm_bind_editor::MAX_CONFIG_LINE_BYTES + 1];
		const size_t Length = std::min(static_cast<size_t>(pEnd - pStart), sizeof(aNormalized) - 1);
		NormalizeBindCommand(pStart, aNormalized, sizeof(aNormalized), pStart + Length);
		if(aNormalized[0] != '\0')
			Fn(aNormalized);
	};

	for(;; ++pCommand)
	{
		const char c = *pCommand;
		if(c == '\0' || (!InQuotes && (c == ';' || c == '#')))
		{
			FlushCommand(pCommand);
			if(c != ';')
				break;
			pStart = pCommand + 1;
		}
		else if(c == '\\' && (pCommand[1] == '\\' || pCommand[1] == '"'))
		{
			++pCommand;
		}
		else if(c == '"')
		{
			InQuotes = !InQuotes;
		}
	}
}

inline bool BindContainsCommand(const char *pBind, const char *pCommand)
{
	if(!pBind || !pCommand || pCommand[0] == '\0')
		return false;

	bool Found = false;
	ForEachTopLevelBindCommand(pBind, [&](const char *pNormalizedCommand) {
		if(!Found && str_comp_nocase(pNormalizedCommand, pCommand) == 0)
			Found = true;
	});
	return Found;
}

bool IsDeepflyFireCommand(const char *pCommand);
bool IsDeepflyDummyHammerToggleCommand(const char *pCommand);
bool IsIndirectDeepflyScriptCommand(const char *pCommand);
bool IsDeepflyAuxiliaryCommand(const char *pCommand);

// 读取 `exec` 目标脚本内容；成功返回 true 并写入完整文件文本。
// 传入 nullptr 时不再解析 exec，脚本命令按间接命令处理（旧行为）。
using FDeepflyExecResolver = bool (*)(void *pUserData, const char *pFilename, std::string &OutContent);

struct SDeepflyBinding
{
	int m_Key;
	const char *m_pCommand;
};

int DetectDeepflyModeFromBindCommand(const char *pCommand, FDeepflyExecResolver pResolveExec = nullptr, void *pUserData = nullptr);
// 主开火键（鼠标左右键）优先决定当前飞行模式；这些键上没有深飞绑定时才回退扫描全部键位。
int DetectDeepflyModeFromBindings(const SDeepflyBinding *pBindings, size_t NumBindings, FDeepflyExecResolver pResolveExec = nullptr, void *pUserData = nullptr);

#endif
