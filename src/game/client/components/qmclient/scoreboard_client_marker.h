#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_CLIENT_MARKER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_CLIENT_MARKER_H

#include <engine/shared/client_brand.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace scoreboard_client_marker
{
	// 拟向 DDNet CCID 标准申请。网络只写颜色组合，完整编号不参与编码。
	inline constexpr uint32_t CUSTOM_CLIENT_ID_QMCLIENT = 16777223;
	inline constexpr uint8_t CCID_COLOR_BODY_QMCLIENT = 6;
	inline constexpr uint8_t CCID_COLOR_FEET_QMCLIENT = 0;

	constexpr uint32_t VisibleColor(uint32_t Color)
	{
		return Color & 0x00ffffffu;
	}

	constexpr uint32_t EncodeColor(uint32_t Color, uint8_t ClientId)
	{
		return VisibleColor(Color) | (uint32_t(ClientId) << 24);
	}

	constexpr uint8_t ColorId(uint32_t Color)
	{
		return static_cast<uint8_t>(Color >> 24);
	}

	template<typename TMessage>
	constexpr void ApplyColors06(TMessage &Msg, uint32_t Body, uint32_t Feet, bool Announce)
	{
		Msg.m_ColorBody = static_cast<int>(EncodeColor(Body, Announce ? CCID_COLOR_BODY_QMCLIENT : 0));
		Msg.m_ColorFeet = static_cast<int>(EncodeColor(Feet, Announce ? CCID_COLOR_FEET_QMCLIENT : 0));
	}

	// 每条连接单独合并切换。普通换装和终点改名也会携带最新设置并占用冷却。
	class CAnnouncement
	{
		using TTime = std::chrono::nanoseconds;
		bool m_Sent = false;
		bool m_Wanted = false;
		bool m_CheckOnce = false;
		TTime m_Earliest{};
		TTime m_Settled{};

	public:
		void Sent(bool Announce, bool Start, TTime Now)
		{
			m_CheckOnce = !Start && (m_CheckOnce || m_Sent != Announce);
			m_Wanted = m_Sent = Announce;
			// 老服务器可能不下发 ChangeInfoCooldown，按默认五秒另留传输余量。
			m_Earliest = Now + std::chrono::milliseconds(5250);
		}

		bool TakeUpdate(bool Announce, bool Blocked, bool EchoMatches, TTime Now)
		{
			if(m_Wanted != Announce)
			{
				m_Wanted = Announce;
				m_Settled = Now + std::chrono::milliseconds(250);
			}
			if(m_Sent == Announce && !m_CheckOnce)
				return false;
			if(Blocked || Now < m_Earliest || Now < m_Settled)
				return false;
			if(m_Sent == Announce)
			{
				m_CheckOnce = false;
				if(EchoMatches)
					return false;
			}
			Sent(Announce, false, Now);
			return true;
		}
	};

	// 仅供计分板显示。公开标记可由玩家自行设置，不能当作身份认证。
	enum class EMarker : uint8_t
	{
		NONE,
		QM,
		ARG,
		BESTCLIENT,
		KAIZO,
		CHILLERBOT_UX,
		RUSHIE,
		TEEWORLDS_GAMER,
		COUNT,
	};

	inline const char *Label(EMarker Marker)
	{
		switch(Marker)
		{
		case EMarker::QM: return ClientBrandPrefix(EClientBrand::QM);
		case EMarker::ARG: return ClientBrandPrefix(EClientBrand::ARG);
		case EMarker::BESTCLIENT: return "BC";
		case EMarker::KAIZO: return "KZ";
		case EMarker::CHILLERBOT_UX: return "CUX";
		case EMarker::RUSHIE: return "RC";
		case EMarker::TEEWORLDS_GAMER: return "TWG";
		case EMarker::NONE:
		case EMarker::COUNT: break;
		}
		return "";
	}

	// 优先沿用服务端、在线同步和本机提供的品牌，公开标记只补充空位。
	constexpr EMarker Resolve(EClientBrand Brand, EMarker Marker, bool BestClient = false, bool PublicSignal = false)
	{
		switch(Brand)
		{
		case EClientBrand::QM: return EMarker::QM;
		case EClientBrand::ARG: return EMarker::ARG;
		case EClientBrand::NONE:
			if(BestClient)
				return !PublicSignal && Marker == EMarker::NONE ? EMarker::BESTCLIENT : EMarker::NONE;
			return Marker;
		}
		return EMarker::NONE;
	}

	// CCID 约定见 https://github.com/M0REKZ/ddnet-custom-clients/blob/632c1cd73451a4b9f2c45a1a8bcfcdde09cc357e/custom_clients_ids.h
	// 0.6 使用身体和脚部颜色各自的最高字节。低 24 位和是否启用自定义颜色均不参与识别。
	constexpr bool HasPublicSignal06(int Body, int Feet, int Country)
	{
		return ColorId(Body) || ColorId(Feet) || Country == 0x01000000 || Country == 0x01000001 || Country == 0x02000000;
	}

	constexpr EMarker Detect06(int ColorBody, int ColorFeet, int Country)
	{
		if(ColorId(ColorFeet) != 0)
			return EMarker::NONE;

		// 旧国旗标记中仅显示 KZ 和 CUX。其他已知旧标记与身体颜色冲突时也留空。
		EMarker Legacy = EMarker::NONE;
		if(Country == 0x01000000)
			Legacy = EMarker::KAIZO;
		else if(Country == 0x02000000)
			Legacy = EMarker::CHILLERBOT_UX;
		else if(Country == 0x01000001)
			return EMarker::NONE;

		EMarker Marker;
		switch(ColorId(ColorBody))
		{
		case 0: return Legacy;
		case 1: Marker = EMarker::KAIZO; break;
		case 3: Marker = EMarker::CHILLERBOT_UX; break;
		case 4: Marker = EMarker::RUSHIE; break;
		default: return EMarker::NONE;
		}
		return Legacy == EMarker::NONE || Legacy == Marker ? Marker : EMarker::NONE;
	}

	// 0.7 在部件名开头声明标记。按固定缓冲区长度读取，多个部件相互矛盾时留空。
	template<size_t NumParts, size_t PartSize>
	constexpr EMarker Detect07(const char (&aaParts)[NumParts][PartSize], bool *pDeclared = nullptr)
	{
		EMarker Marker = EMarker::NONE;
		if(pDeclared)
			*pDeclared = false;
		for(const auto &aPart : aaParts)
		{
			const std::string_view Part(aPart, PartSize);
			EMarker Found;
			if(Part.starts_with("kaizo!"))
				Found = EMarker::KAIZO;
			else if(Part.starts_with("gamer!"))
				Found = EMarker::TEEWORLDS_GAMER;
			else if(Part.starts_with("zilly!") || Part.starts_with("fclient!"))
				Found = EMarker::NONE;
			else
				continue;
			if(pDeclared)
				*pDeclared = true;
			if(Found == EMarker::NONE || (Marker != EMarker::NONE && Marker != Found))
				return EMarker::NONE;
			Marker = Found;
		}
		return Marker;
	}
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_CLIENT_MARKER_H
