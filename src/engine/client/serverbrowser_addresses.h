#ifndef ENGINE_CLIENT_SERVERBROWSER_ADDRESSES_H
#define ENGINE_CLIENT_SERVERBROWSER_ADDRESSES_H

#include <base/system.h>

#include <cstring>
#include <string>

inline constexpr char SERVER_BROWSER_TW7_PREFIX[] = "tw-0.7+udp://";

// 在线人数分布只按首个 IP 和端口匹配，不包含协议前缀。批量更新时复用字符串容量。
inline void ServerBrowserFirstEndpoint(const char *pAddresses, std::string &Endpoint)
{
	const char *pWithoutPrefix = str_startswith(pAddresses, SERVER_BROWSER_TW7_PREFIX);
	const char *pFirst = pWithoutPrefix ? pWithoutPrefix : pAddresses;
	Endpoint.assign(pFirst, std::strcspn(pFirst, ","));
}

// HTTP 原始条目和界面副本使用同一连接字符串，保留地址顺序及 0.7 协议。
inline void ServerBrowserFormatAddresses(char *pBuffer, int BufferSize, const NETADDR *pAddrs, int NumAddrs)
{
	if(BufferSize <= 0)
		return;
	pBuffer[0] = '\0';
	int Length = 0;
	for(int Index = 0; Index < NumAddrs; ++Index)
	{
		char aAddress[NETADDR_MAXSTRSIZE];
		net_addr_str(&pAddrs[Index], aAddress, sizeof(aAddress), true);
		const int PrefixLength = pAddrs[Index].type & NETTYPE_TW7 ? sizeof(SERVER_BROWSER_TW7_PREFIX) - 1 : 0;
		const int AddressLength = str_length(aAddress);
		const int SeparatorLength = Length > 0 ? 1 : 0;
		// 容量不足时保留完整候选，不能把截断的 IP 或端口交给连接入口。
		if(AddressLength + PrefixLength + SeparatorLength >= BufferSize - Length)
			break;
		if(SeparatorLength)
			pBuffer[Length++] = ',';
		if(PrefixLength)
		{
			mem_copy(pBuffer + Length, SERVER_BROWSER_TW7_PREFIX, PrefixLength);
			Length += PrefixLength;
		}
		mem_copy(pBuffer + Length, aAddress, AddressLength + 1);
		Length += AddressLength;
	}
}

#endif
