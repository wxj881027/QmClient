#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_CLIENT_MARKER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_CLIENT_MARKER_H

#include <engine/shared/client_brand.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace scoreboard_client_marker
{
	// 仅供计分板显示。公开标记可由玩家自行设置，不能当作身份认证。
	enum class EMarker : uint8_t
	{
		NONE,
		QM,
		ARG,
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
	constexpr EMarker Resolve(EClientBrand Brand, EMarker Marker)
	{
		switch(Brand)
		{
		case EClientBrand::QM: return EMarker::QM;
		case EClientBrand::ARG: return EMarker::ARG;
		case EClientBrand::NONE: return Marker;
		}
		return EMarker::NONE;
	}

	// CCID 约定见 https://github.com/M0REKZ/ddnet-custom-clients/blob/632c1cd73451a4b9f2c45a1a8bcfcdde09cc357e/custom_clients_ids.h
	// 0.6 使用身体和脚部颜色各自的最高字节。低 24 位和是否启用自定义颜色均不参与识别。
	constexpr EMarker Detect06(int ColorBody, int ColorFeet, int Country)
	{
		if((static_cast<uint32_t>(ColorFeet) >> 24) != 0)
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
		switch(static_cast<uint32_t>(ColorBody) >> 24)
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
	constexpr EMarker Detect07(const char (&aaParts)[NumParts][PartSize])
	{
		EMarker Marker = EMarker::NONE;
		for(const auto &aPart : aaParts)
		{
			const std::string_view Part(aPart, PartSize);
			EMarker Found;
			if(Part.starts_with("kaizo!"))
				Found = EMarker::KAIZO;
			else if(Part.starts_with("gamer!"))
				Found = EMarker::TEEWORLDS_GAMER;
			else if(Part.starts_with("zilly!") || Part.starts_with("fclient!"))
				return EMarker::NONE;
			else
				continue;
			if(Marker != EMarker::NONE && Marker != Found)
				return EMarker::NONE;
			Marker = Found;
		}
		return Marker;
	}
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_CLIENT_MARKER_H
