#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ISLAND_MESSAGES_MESSAGE_STATE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ISLAND_MESSAGES_MESSAGE_STATE_H

#include <base/mem.h>
#include <base/str.h>

#include <game/client_id_set.h>

#include <cstdint>
#include <string_view>

namespace QmIslandMessages
{
	enum class EKind
	{
		NONE,
		SAVED,
		SAVE_FAILED,
		MAP_SAVES,
		RESTORABLE,
		RESTORING,
		DISMISSED,
		RESTORED,
		RESTORE_FAILED,
		HIGHLIGHT_SAVED,
		HIGHLIGHT_FAILED,
		LAST,
		QQ,
	};

	struct SOptions
	{
		bool m_Saves = false;
		bool m_Highlights = false;
		bool m_Last = false;
		bool m_Qq = false;
		bool m_Streamer = false;

		bool Enabled(EKind Kind) const
		{
			switch(Kind)
			{
			case EKind::NONE: return false;
			case EKind::LAST: return m_Last;
			case EKind::QQ: return m_Qq;
			case EKind::HIGHLIGHT_SAVED:
			case EKind::HIGHLIGHT_FAILED: return m_Highlights;
			default: return m_Saves;
			}
		}
	};

	struct SMessage
	{
		EKind m_Kind = EKind::NONE;
		int64_t m_Start = 0;
		int64_t m_VisibleSince = 0;
		int m_Number = 0;
		// 只用于 QQ 预览与存档码。主播模式下不保留原文，关闭主播模式也不能重新显示。
		char m_aDetail[512] = {};
	};

	// 永远只有当前一条。显示时间以事件起点为准，菜单、掉帧和静止的游戏 tick 都不延长它。
	class CSlot
	{
		SMessage m_Current;
		bool m_WasLast = false;

	public:
		static constexpr int DURATION_SECONDS = 7;

		// 提示过期后仍需观察开关关闭，才能在重新启用时再次触发。
		const SMessage *IdleMessage() const
		{
			return m_Current.m_Kind == EKind::NONE && !m_WasLast ? &m_Current : nullptr;
		}

		bool Post(const SOptions &Options, EKind Kind, int64_t Now, int Number = 0, const char *pDetail = "")
		{
			if(!Options.Enabled(Kind))
				return false;
			const int64_t VisibleSince = m_Current.m_Kind == EKind::NONE ? Now : m_Current.m_VisibleSince;
			m_Current = {Kind, Now, VisibleSince, Number};
			if(!Options.m_Streamer && (Kind == EKind::QQ || Kind == EKind::SAVED))
				str_copy(m_Current.m_aDetail, pDetail);
			return true;
		}

		bool ObserveLast(const SOptions &Options, bool Last, int64_t Now)
		{
			Last = Last && Options.m_Last;
			const bool Posted = Last && !m_WasLast && Post(Options, EKind::LAST, Now);
			m_WasLast = Last;
			return Posted;
		}

		const SMessage &Current(const SOptions &Options, int64_t Now, int64_t Frequency)
		{
			if(!Options.m_Last)
				m_WasLast = false;
			if(m_Current.m_Kind != EKind::NONE)
			{
				if(!Options.Enabled(m_Current.m_Kind) || Frequency <= 0 || Now < m_Current.m_Start ||
					(Now - m_Current.m_Start) / Frequency >= DURATION_SECONDS)
					m_Current = {};
				else if(Options.m_Streamer && m_Current.m_aDetail[0])
					mem_zero(m_Current.m_aDetail, sizeof(m_Current.m_aDetail));
			}
			return m_Current;
		}
	};

	template<typename TInTeam, typename TIsFrozen>
	bool IsLastPlayer(int Local, const CClientIdSet &Players, TInTeam &&InTeam, TIsFrozen &&IsFrozen)
	{
		if(!Players.contains(Local) || !InTeam(Local) || IsFrozen(Local))
			return false;
		bool HasTeammate = false;
		for(int i : Players)
		{
			if(i == Local || !InTeam(i))
				continue;
			if(!IsFrozen(i))
				return false;
			HasTeammate = true;
		}
		return HasTeammate;
	}

	inline bool IsQqApp(std::wstring_view Id)
	{
		return Id.size() == 2 && (Id[0] == L'Q' || Id[0] == L'q') && (Id[1] == L'Q' || Id[1] == L'q');
	}

	// QQ 可能只提供正文、只提供标题，或者只允许显示应用名。不要重复添加发送者或编造正文。
	struct SQqPreview
	{
		char m_aText[512] = {};

		void Set(const char *pTitle, const char *pBody)
		{
			char aName[128];
			char aBody[384];
			str_copy(aName, pTitle);
			str_copy(aBody, pBody);
			char *apLines[] = {aName, aBody};
			for(char *pLine : apLines)
			{
				str_sanitize_cc(pLine);
				str_clean_whitespaces(pLine);
			}
			const bool HasName = aName[0] && str_comp_nocase(aName, "QQ") != 0;
			if(HasName && aBody[0] && str_comp(aName, aBody) != 0)
				str_format(m_aText, sizeof(m_aText), "%s: %s", aName, aBody);
			else
				str_copy(m_aText, HasName && !aBody[0] ? aName : aBody);
		}
	};

	// Windows 通知列表顺序不固定。以启用时刻为界，只接受之后最新的一条，重复枚举不续时。
	struct SToastCursor
	{
		int64_t m_Created = 0;
		uint32_t m_Id = 0;

		bool Consider(int64_t Created, uint32_t Id)
		{
			if(Created < m_Created || (Created == m_Created && Id <= m_Id))
				return false;
			m_Created = Created;
			m_Id = Id;
			return true;
		}

		void Start(int64_t Now)
		{
			m_Created = Now;
			m_Id = UINT32_MAX;
		}
	};
}

#endif
