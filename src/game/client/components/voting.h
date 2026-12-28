/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_VOTING_H
#define GAME_CLIENT_COMPONENTS_VOTING_H

#include <base/str.h>

#include <engine/console.h>
#include <engine/map.h>
#include <engine/shared/memheap.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/vote_option_packet.h>
#include <game/client/ui_rect.h>
#include <game/voting.h>

#include <cstdint>

struct SQmVoteHudLayout;
struct SQmMiniVoteHudLayout;
enum class EVoteHudSurface;

// 投票展示文字由当前投票拥有。紧凑条与完整面板共用过滤结果，
// 手机横幅保留原来的原文路径，预览内容不读取服务器字段。
class CQmVoteHudLabels
{
public:
	enum class ESource
	{
		SERVER,
		PREVIEW,
		MOBILE,
	};

	char m_aDescription[VOTE_DESC_LENGTH]{};
	char m_aReason[VOTE_REASON_LENGTH]{};
	char m_aReasonLine[256]{};
	char m_aTime[256]{};
	char m_aaKeys[2][64]{};
	char m_aaActions[2][256]{};

	void ResetVote() { m_Valid = false; }

	bool ReadVote(const auto &Game, ESource Source, const char *pDescription, const char *pReason)
	{
		const bool Server = Source == ESource::SERVER;
		const uint64_t Visibility = Server ? Game.PlayerVisibilityRevision() : 0;
		const bool Cacheable = !Server || Game.Scene().HasRelations();
		if(Cacheable && m_Valid && Source == m_Source && Visibility == m_Visibility)
			return false;
		m_Valid = false;
		if(Server)
		{
			Game.FormatStreamerVoteText(pDescription, m_aDescription, sizeof(m_aDescription));
			Game.FormatStreamerVoteText(pReason, m_aReason, sizeof(m_aReason));
		}
		else
		{
			str_copy(m_aDescription, Source == ESource::PREVIEW ? "funvote" : pDescription);
			str_copy(m_aReason, Source == ESource::PREVIEW ? "No reason given" : pReason);
		}
		m_Visibility = Visibility;
		m_Source = Source;
		m_Valid = Cacheable;
		return true;
	}

	bool ReadKeys(const auto &Binds)
	{
		const uint64_t Revision = Binds.Revision();
		if(m_KeysValid && m_BindRevision == Revision)
			return false;
		Binds.GetKey("vote yes", m_aaKeys[0], sizeof(m_aaKeys[0]));
		Binds.GetKey("vote no", m_aaKeys[1], sizeof(m_aaKeys[1]));
		m_BindRevision = Revision;
		m_KeysValid = true;
		return true;
	}

private:
	friend class CVoting;
	ESource m_Source = ESource::SERVER;
	bool m_Valid = false;
	bool m_KeysValid = false;
	int m_Seconds = -1;
	uint64_t m_Visibility = 0;
	uint64_t m_BindRevision = 0;
	uint64_t m_Language = 0;
	uint64_t m_ButtonLanguage = 0;
};

class CVoting : public CComponent
{
	CHeap m_Heap;

	static void ConCallvote(IConsole::IResult *pResult, void *pUserData);
	static void ConVote(IConsole::IResult *pResult, void *pUserData);

	int64_t m_Opentime;
	int64_t m_Closetime;
	char m_aDescription[VOTE_DESC_LENGTH];
	char m_aReason[VOTE_REASON_LENGTH];
	int m_Voted;
	int m_Yes, m_No, m_Pass, m_Total;
	CQmVoteOptionBatch m_OptionBatch;

	uint64_t m_OptionsRevision = 0;
	int m_NumVoteOptions;
	CVoteOptionClient *m_pFirst;
	CVoteOptionClient *m_pLast;

	CVoteOptionClient *m_pRecycleFirst;
	CVoteOptionClient *m_pRecycleLast;

	char m_aPendingMap[MAX_MAP_LENGTH];
	char m_aPendingTypeKey[32];
	char m_aPendingTypeLabel[64];
	char m_aPendingMapReason[VOTE_REASON_LENGTH];
	bool m_PendingTypeVoteActive;
	bool m_PendingMapVoteReady;
	int m_aScoreboardVoteButtonIds[2]{};
	CQmVoteHudLabels m_HudLabels;

	int FindMapVoteOptionIndex(const char *pMapName) const;
	int FindTypeVoteOptionIndex(const char *pTypeKey, const char *pTypeLabel) const;
	bool MatchTypeVoteDescription(const char *pDescription) const;
	bool TryCallPendingMapVote();

	void RemoveOption(const char *pDescription);
	void ClearOptions();
	void Callvote(const char *pType, const char *pValue, const char *pReason);

	void RenderBars(CUIRect Bars, float Alpha = 1.0f) const;
	void RenderVoteHudPanel(const SQmVoteHudLayout &Layout, bool Interactive, float Alpha, bool PreviewVote, int Corners);
	void RenderMiniVoteHudPanel(const SQmMiniVoteHudLayout &Layout, float Alpha, bool PreviewVote, int Corners);
	void ResetScoreboardVoteInteraction();

public:
	CVoting();
	int Sizeof() const override { return sizeof(*this); }
	void OnReset() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnConsoleInit() override;
	void OnMessage(int MsgType, void *pRawMsg) override;

	void Render();
	void RenderScoreboard(const CUIRect &Scoreboard, bool Interactive, float Alpha);
	EVoteHudSurface GetVoteHudSurface() const;

	enum class EUnfinishedMapVoteAction
	{
		MAP_VOTE_SENT,
		TYPE_VOTE_SENT,
		NO_OPTION,
	};

	enum class EVoteResult
	{
		PASS,
		FAIL,
		ABORT,
	};

	EUnfinishedMapVoteAction StartUnfinishedMapVoteChain(const char *pMapName, const char *pTypeKey, const char *pTypeLabel, const char *pReason = "");
	void ClearUnfinishedMapVoteChain();
	const char *PendingMapVote() const { return m_aPendingMap; }
	void OnVoteResult(EVoteResult Result);

	void CallvoteSpectate(int ClientId, const char *pReason, bool ForceVote = false);
	void CallvoteKick(int ClientId, const char *pReason, bool ForceVote = false);
	void CallvoteOption(int OptionId, const char *pReason, bool ForceVote = false);
	void RemovevoteOption(int OptionId);
	void AddvoteOption(const char *pDescription, const char *pCommand);
	void AddOption(const char *pDescription);

	// 翻译层直接处理的投票状态也只接受当前连接的实时消息。
	static constexpr bool CanApplySixupVoteState(bool IsActiveConnection, bool IsDemoPlayback)
	{
		return IsActiveConnection && !IsDemoPlayback;
	}

	template<typename TConsume>
	static void ReadSixupOptionList(CUnpacker &Unpacker, int NumOptions, bool IsActiveConnection, bool IsDemoPlayback, TConsume &&Consume)
	{
		if(CanApplySixupVoteState(IsActiveConnection, IsDemoPlayback))
			ReadQmVoteOptions(Unpacker, NumOptions, Consume);
	}

	void Vote(int v); // -1 = no, 1 = yes

	int SecondsLeft() const;
	const CQmVoteHudLabels &HudLabels(CQmVoteHudLabels::ESource Source);
	bool IsVoting() const { return m_Closetime != 0; }
	// 手机端顶部投票条要自己画进度条，这里只暴露计数。
	int YesCount() const { return m_Yes; }
	int NoCount() const { return m_No; }
	int TotalCount() const { return m_Total; }
	int TakenChoice() const { return m_Voted; }
	const char *VoteDescription() const { return m_aDescription; }
	const char *VoteReason() const { return m_aReason; }
	// 自动投票和分类解析仍等待批次结束，手动投票页可显示已收到的选项。
	bool IsReceivingOptions() const { return m_OptionBatch.IsOpen(); }
	CQmVoteOptionBatch::EStatus OptionBatchStatus() const;
	int NumOptions() const { return m_NumVoteOptions; }
	uint64_t OptionsRevision() const { return m_OptionsRevision; }
	const CVoteOptionClient *FirstOption() const { return m_pFirst; }
};

#endif
