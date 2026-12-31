#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_SCORE_FORMAT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_SCORE_FORMAT_H

#include <base/math.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/shared/protocol.h>
#include <engine/shared/protocol7.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/streamer_word_filter.h>

#include <array>
#include <cstdint>

namespace scoreboard_score
{
	enum class EKind
	{
		NONE,
		POINTS,
		LEGACY_TIME,
		DDNET_TIME,
		RACE7_TIME,
	};

	struct SValue
	{
		EKind m_Kind;
		// 时间统一用毫秒比较；传统时间保留取反后的符号以兼容旧服排序。
		int64_t m_Value;

		bool IsTime() const { return m_Kind != EKind::NONE && m_Kind != EKind::POINTS; }

		bool Precedes(const SValue &Other) const
		{
			if(IsTime() != Other.IsTime())
				return IsTime();
			if(IsTime())
				return m_Value < Other.m_Value;
			if(m_Kind != Other.m_Kind)
				return m_Kind == EKind::POINTS;
			return m_Value > Other.m_Value;
		}

		// HUD 使用紧凑时间；计分板单独绘制 DDNet 时间的小数部分。
		void Format(char *pBuffer, int BufferSize) const
		{
			if(BufferSize <= 0)
				return;
			if(m_Kind == EKind::NONE)
				pBuffer[0] = '\0';
			else if(m_Kind == EKind::POINTS)
				str_format(pBuffer, BufferSize, "%d", static_cast<int>(m_Value));
			else
				str_time(absolute(m_Value) / 10, m_Kind == EKind::RACE7_TIME ? TIME_MINS_CENTISECS : TIME_HOURS, pBuffer, BufferSize);
		}
	};

	// HUD 和计分板的截断长度不同。按原缓冲大小格式化，时间模式变化也会刷新。
	template<int Capacity>
	class CScoreText
	{
		SValue m_Value{};
		char m_aText[Capacity]{};

	public:
		const char *Get(SValue Value)
		{
			if(m_Value.m_Kind != Value.m_Kind || m_Value.m_Value != Value.m_Value)
			{
				m_Value = Value;
				Value.Format(m_aText, sizeof(m_aText));
			}
			return m_aText;
		}
	};

	class CDecimalText
	{
		int64_t m_Value = 0;
		char m_aText[24]{};

	public:
		const char *Get(int64_t Value)
		{
			if(!m_aText[0] || m_Value != Value)
			{
				m_Value = Value;
				str_format(m_aText, sizeof(m_aText), "%lld", static_cast<long long>(Value));
			}
			return m_aText;
		}
	};

	// 同公会且至少两名可见队员时，标题使用原始公会名。任意隐藏成员都会取消推断。
	class CTeamName
	{
		int m_First = -1;
		bool m_Multiple = false;
		bool m_Rejected = false;

	public:
		template<typename TGame>
		void Include(const TGame &Game, int Id)
		{
			if(m_Rejected)
				return;
			const char *pClan = Game.m_aClients[Id].m_aClan;
			if(Game.ShouldHideStreamerIdentity(Id) || !pClan[0])
				m_Rejected = true;
			else if(m_First < 0)
				m_First = Id;
			else if(str_comp(pClan, Game.m_aClients[m_First].m_aClan) != 0)
				m_Rejected = true;
			else
				m_Multiple = true;
		}

		template<typename TGame>
		const char *Name(const TGame &Game) const
		{
			return m_Multiple && !m_Rejected ? Game.m_aClients[m_First].m_aClan : nullptr;
		}
	};

	// 保存已格式化的短文本，不持有语言包的借用指针。度量和字形失效由文字引擎负责。
	template<size_t NumArgs, size_t Size = 64>
	class CLocalizedText
	{
		uint64_t m_Revision = 0;
		std::array<int, NumArgs> m_aArgs{};
		char m_aText[Size]{};

	public:
		template<typename TFormat>
		const auto &Get(uint64_t Revision, std::array<int, NumArgs> aArgs, TFormat Format)
		{
			if(!m_aText[0] || m_Revision != Revision || m_aArgs != aArgs)
			{
				Format(m_aText);
				m_Revision = Revision;
				m_aArgs = aArgs;
			}
			return m_aText;
		}
	};

	struct SLabelScope
	{
		uint64_t m_VisibilityRevision;
		uint64_t m_FilterRevision;
		bool m_Cacheable;

		template<typename TGame>
		static SLabelScope Current(const TGame &Game, bool FilterEnabled)
		{
			const uint64_t FilterRevision = FilterEnabled ? QmStreamerWordFilter::Revision() : 0;
			// 词表初始化失败时版本为 0，不能把这次未过滤的结果留到下一帧。
			return {Game.PlayerVisibilityRevision(), FilterRevision, Game.Scene().HasRelations() && (!FilterEnabled || FilterRevision != 0)};
		}
	};

	// 可见性修订同时包含玩家身份、好友、敌人和本地分身，独立于分数及快照时钟。
	template<bool WithClan>
	class CPlayerLabel
	{
		uint64_t m_VisibilityRevision = 0;
		uint64_t m_FilterRevision = 0;
		int m_ClientId = -1;
		bool m_ClanReady = false;

	public:
		bool m_Hidden = false;
		char m_aName[MAX_NAME_LENGTH]{};
		char m_aClan[MAX_CLAN_LENGTH]{};

		template<typename TGame>
		void Prepare(const TGame &Game, int ClientId, SLabelScope Scope, bool NeedClan = WithClan)
		{
			if(!Scope.m_Cacheable || ClientId != m_ClientId || Scope.m_VisibilityRevision != m_VisibilityRevision || Scope.m_FilterRevision != m_FilterRevision)
			{
				m_ClientId = Scope.m_Cacheable ? ClientId : -1;
				m_VisibilityRevision = Scope.m_VisibilityRevision;
				m_FilterRevision = Scope.m_FilterRevision;
				m_Hidden = Game.ShouldHideStreamerIdentity(ClientId);
				Game.FormatStreamerName(ClientId, m_aName, sizeof(m_aName));
				if constexpr(WithClan)
				{
					m_aClan[0] = '\0';
					m_ClanReady = m_Hidden;
				}
			}
			// 名牌的战队行可以在身份不变时临时出现，例如自由移动参考框和战队标记。
			if constexpr(WithClan)
			{
				if(NeedClan && !m_ClanReady)
				{
					Game.FormatStreamerClan(ClientId, m_aClan, sizeof(m_aClan));
					m_ClanReady = true;
				}
			}
		}
	};

	enum class EColumn
	{
		SCORE,
		TIME,
		TIME_AND_SCORE,
	};

	enum class ETitleSource
	{
		TEAM_SCORE,
		MAP_BEST,
		PLAYER_SCORE,
		NONE,
	};

	struct STitleScore
	{
		ETitleSource m_Source;
		int m_TeamScore;
	};

	inline STitleScore ResolveTitleScore(EColumn Column, bool TeamPlay, const CNetObj_GameData *pGameData, int Team)
	{
		if(TeamPlay && pGameData)
			return {ETitleSource::TEAM_SCORE, Team == TEAM_RED ? pGameData->m_TeamscoreRed : pGameData->m_TeamscoreBlue};
		if(Column != EColumn::SCORE)
			return {ETitleSource::MAP_BEST, 0};
		return {TeamPlay ? ETitleSource::NONE : ETitleSource::PLAYER_SCORE, 0};
	}

	struct SMode
	{
		bool m_Race7;
		bool m_TimeScore;
		bool m_Fng;

		bool AllowsRankSort() const { return !m_Fng; }

		bool UseFinishFields(bool ReceivedDDNetPlayer, bool AllFinishTimesSet) const
		{
			return m_Fng ? ReceivedDDNetPlayer : AllFinishTimesSet;
		}

		SValue Resolve(int Score, bool HasFinishTimes, int FinishSeconds, int FinishMillis) const
		{
			if(m_Race7)
				return Score == protocol7::FinishTime::NOT_FINISHED ? SValue{} : SValue{EKind::RACE7_TIME, Score};
			const bool HasFinishField = HasFinishTimes && FinishSeconds != FinishTime::UNSET;
			if(m_TimeScore && HasFinishField && FinishSeconds >= 0)
				return {EKind::DDNET_TIME, static_cast<int64_t>(FinishSeconds) * 1000 + FinishMillis};
			if(Score == FinishTime::NOT_FINISHED_TIMESCORE)
				return {};
			if(!m_TimeScore || (m_Fng && (HasFinishField || Score >= 0)))
				return {EKind::POINTS, Score};
			if(HasFinishField)
				return {};
			return {EKind::LEGACY_TIME, -static_cast<int64_t>(Score) * 1000};
		}

		EColumn Column(bool HasTime, bool HasPoints) const
		{
			if(m_Race7 || (m_TimeScore && !m_Fng))
				return EColumn::TIME;
			if(m_TimeScore && HasTime)
				return HasPoints ? EColumn::TIME_AND_SCORE : EColumn::TIME;
			return EColumn::SCORE;
		}
	};
}

#endif
