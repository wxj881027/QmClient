/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "system.h"

#include "lock.h"
#include "log.h"
#include "sphore.h"
#include "thread.h"
#include "windows.h"
#include "windows_udp_receive.h"

#include <sys/types.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iterator> // std::size
#include <limits>
#include <memory>
#include <new>
#include <string_view>
#include <type_traits>

#if defined(CONF_WEBSOCKETS)
#include <engine/shared/websockets.h>
#endif

static constexpr unsigned char LOOPBACKADDR_IPV4[16] = {127, 0, 0, 1};
static constexpr unsigned char LOOPBACKADDR_IPV6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};

#if defined(CONF_FAMILY_UNIX)
#include <sys/time.h> // timeval
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>

/* unix net includes */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

#include <cerrno>

#if defined(CONF_PLATFORM_MACOS)
#if defined(__MAC_10_10) && __MAC_OS_X_VERSION_MIN_REQUIRED >= __MAC_10_10
#include <pthread/qos.h>
#endif

#endif

#elif defined(CONF_FAMILY_WINDOWS)
#include <winsock2.h>

#include <windows.h>

#include <io.h>
#include <objbase.h>
#include <process.h>
#include <qos2.h>
#include <shellapi.h>
#include <ws2tcpip.h>

#include <cerrno>
#include <cfenv>
#else
#error NOT IMPLEMENTED
#endif

#if defined(CONF_PLATFORM_SOLARIS)
#include <sys/filio.h>
#endif

static NETSTATS network_stats = {0};

#define VLEN 128
#define PACKETSIZE 1400
struct NETSOCKET_BUFFER
{
	// 仅显式启用的双栈客户端分批轮转。普通收包、服务端及 WebSocket 保留原有顺序。
	int m_FirstFamily;
	int m_FamilyRun;

	void Consumed(int Family, int Count = 1)
	{
		if(m_FamilyRun < 0)
			return;
		// 单族连续活跃时批末才检查另一边。Linux 已借入的整批先按原顺序排空。
		constexpr int FAMILY_BATCH = 16;
		if(m_FirstFamily != Family)
			m_FamilyRun = 0;
		m_FamilyRun += Count;
		m_FirstFamily = Family;
		if(m_FamilyRun >= FAMILY_BATCH)
		{
			m_FirstFamily ^= 1;
			m_FamilyRun = 0;
		}
	}

#if defined(CONF_PLATFORM_LINUX)
	int pos;
	int size;
	mmsghdr msgs[VLEN];
	iovec iovecs[VLEN];
	sockaddr_storage sockaddrs[VLEN];
	char bufs[VLEN][PACKETSIZE];

	bool Pending() const { return pos >= 0 && pos < VLEN && pos < size; }
	void Init();
	void Refill(int Fd);
	char *Simple() { return bufs[0]; }
#else
	// recvfrom 在部分平台上只返回写入缓冲区的长度。用一字节区分满长包与被截断的包。
	char buf[PACKETSIZE + 1];
	bool Pending() const { return false; }
	void Init() {}
	char *Simple() { return buf; }
#endif
};

struct NETSOCKET_INTERNAL
{
	int type;
	int ipv4sock;
	int ipv6sock;
	int web_ipv4sock;
	int web_ipv6sock;
	bool broken;

	NETSOCKET_BUFFER *pBuffer;
#if defined(CONF_FAMILY_WINDOWS)
	CWindowsUdpReceive<PACKETSIZE> *pReceivers = nullptr;
#endif
};
static const NETSOCKET_INTERNAL invalid_socket = {NETTYPE_INVALID, -1, -1, -1, -1, false, nullptr};

// UDP 接收批次与套接字只分配一次。首成员与分配起点同址，沿用统一的关闭路径；
// TCP 连接只需要通用部分，不为每个连接携带整组 UDP 缓冲。
struct SNetUdpSocket
{
	NETSOCKET_INTERNAL m_Socket;
	NETSOCKET_BUFFER m_Buffer;
};
static_assert(std::is_standard_layout_v<SNetUdpSocket> && std::is_trivially_destructible_v<SNetUdpSocket>);

struct NETQOS_INTERNAL
{
#if defined(CONF_FAMILY_WINDOWS)
	HANDLE m_Handle;
	QOS_FLOWID m_FlowId;
	SOCKET m_Socket;
#endif
};

#if defined(CONF_FAMILY_WINDOWS)
struct SQwaveApi
{
	HMODULE m_pModule = nullptr;
	decltype(&QOSCreateHandle) m_pCreateHandle = nullptr;
	decltype(&QOSCloseHandle) m_pCloseHandle = nullptr;
	decltype(&QOSAddSocketToFlow) m_pAddSocketToFlow = nullptr;
	decltype(&QOSRemoveSocketFromFlow) m_pRemoveSocketFromFlow = nullptr;

	bool Available() const
	{
		return m_pModule != nullptr && m_pCreateHandle != nullptr && m_pCloseHandle != nullptr && m_pAddSocketToFlow != nullptr && m_pRemoveSocketFromFlow != nullptr;
	}
};

static const SQwaveApi &qwave_api()
{
	static const SQwaveApi Api = []() {
		SQwaveApi Result;
		Result.m_pModule = LoadLibraryExW(L"qwave.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if(Result.m_pModule == nullptr)
			return Result;

		Result.m_pCreateHandle = reinterpret_cast<decltype(Result.m_pCreateHandle)>(GetProcAddress(Result.m_pModule, "QOSCreateHandle"));
		Result.m_pCloseHandle = reinterpret_cast<decltype(Result.m_pCloseHandle)>(GetProcAddress(Result.m_pModule, "QOSCloseHandle"));
		Result.m_pAddSocketToFlow = reinterpret_cast<decltype(Result.m_pAddSocketToFlow)>(GetProcAddress(Result.m_pModule, "QOSAddSocketToFlow"));
		Result.m_pRemoveSocketFromFlow = reinterpret_cast<decltype(Result.m_pRemoveSocketFromFlow)>(GetProcAddress(Result.m_pModule, "QOSRemoveSocketFromFlow"));
		if(!Result.Available())
		{
			FreeLibrary(Result.m_pModule);
			Result = {};
		}
		return Result;
	}();
	return Api;
}
#endif

/* -----  network ----- */

const NETADDR NETADDR_ZEROED = {NETTYPE_INVALID, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 0};

static void netaddr_to_sockaddr_in(const NETADDR *src, sockaddr_in *dest)
{
	dbg_assert((src->type & NETTYPE_IPV4) != 0, "Invalid address type '%d' for netaddr_to_sockaddr_in", src->type);
	mem_zero(dest, sizeof(*dest));
	dest->sin_family = AF_INET;
	dest->sin_port = htons(src->port);
	mem_copy(&dest->sin_addr.s_addr, src->ip, 4);
}

static void netaddr_to_sockaddr_in6(const NETADDR *src, sockaddr_in6 *dest)
{
	dbg_assert((src->type & NETTYPE_IPV6) != 0, "Invalid address type '%d' for netaddr_to_sockaddr_in6", src->type);
	mem_zero(dest, sizeof(*dest));
	dest->sin6_family = AF_INET6;
	dest->sin6_port = htons(src->port);
	mem_copy(&dest->sin6_addr.s6_addr, src->ip, 16);
}

static void sockaddr_to_netaddr(const sockaddr *src, socklen_t src_len, NETADDR *dst)
{
	*dst = NETADDR_ZEROED;
	if(src->sa_family == AF_INET && src_len >= (socklen_t)sizeof(sockaddr_in))
	{
		const sockaddr_in *src_in = (const sockaddr_in *)src;
		dst->type = NETTYPE_IPV4;
		dst->port = htons(src_in->sin_port);
		static_assert(sizeof(dst->ip) >= sizeof(src_in->sin_addr.s_addr));
		mem_copy(dst->ip, &src_in->sin_addr.s_addr, sizeof(src_in->sin_addr.s_addr));
	}
	else if(src->sa_family == AF_INET6 && src_len >= (socklen_t)sizeof(sockaddr_in6))
	{
		const sockaddr_in6 *src_in6 = (const sockaddr_in6 *)src;
		dst->type = NETTYPE_IPV6;
		dst->port = htons(src_in6->sin6_port);
		static_assert(sizeof(dst->ip) >= sizeof(src_in6->sin6_addr.s6_addr));
		mem_copy(dst->ip, &src_in6->sin6_addr.s6_addr, sizeof(src_in6->sin6_addr.s6_addr));
	}
	else
	{
		log_warn("net", "Cannot convert sockaddr of family %d", src->sa_family);
	}
}

int net_addr_comp(const NETADDR *a, const NETADDR *b)
{
	int diff = a->type - b->type;
	if(diff != 0)
	{
		return diff;
	}
	diff = mem_comp(a->ip, b->ip, sizeof(a->ip));
	if(diff != 0)
	{
		return diff;
	}
	return a->port - b->port;
}

bool NETADDR::operator==(const NETADDR &other) const
{
	return net_addr_comp(this, &other) == 0;
}

bool NETADDR::operator!=(const NETADDR &other) const
{
	return net_addr_comp(this, &other) != 0;
}

bool NETADDR::operator<(const NETADDR &other) const
{
	return net_addr_comp(this, &other) < 0;
}

size_t std::hash<NETADDR>::operator()(const NETADDR &Addr) const noexcept
{
	size_t seed = std::hash<unsigned int>{}(Addr.type);
	seed ^= std::hash<std::string_view>{}(std::string_view(reinterpret_cast<const char *>(Addr.ip), sizeof(Addr.ip))) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
	seed ^= std::hash<unsigned short>{}(Addr.port) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
	return seed;
}

int net_addr_comp_noport(const NETADDR *a, const NETADDR *b)
{
	int diff = a->type - b->type;
	if(diff != 0)
	{
		return diff;
	}
	return mem_comp(a->ip, b->ip, sizeof(a->ip));
}

void net_addr_str_v6(const unsigned short ip[8], int port, char *buffer, int buffer_size)
{
	int longest_seq_len = 0;
	int longest_seq_start = -1;
	int w = 0;
	int i;
	{
		int seq_len = 0;
		int seq_start = -1;
		// Determine longest sequence of zeros.
		for(i = 0; i < 8 + 1; i++)
		{
			if(seq_start != -1)
			{
				if(i == 8 || ip[i] != 0)
				{
					if(longest_seq_len < seq_len)
					{
						longest_seq_len = seq_len;
						longest_seq_start = seq_start;
					}
					seq_len = 0;
					seq_start = -1;
				}
				else
				{
					seq_len += 1;
				}
			}
			else
			{
				if(i != 8 && ip[i] == 0)
				{
					seq_start = i;
					seq_len = 1;
				}
			}
		}
	}
	if(longest_seq_len <= 1)
	{
		longest_seq_len = 0;
		longest_seq_start = -1;
	}
	w += str_copy(buffer + w, "[", buffer_size - w);
	for(i = 0; i < 8; i++)
	{
		if(longest_seq_start <= i && i < longest_seq_start + longest_seq_len)
		{
			if(i == longest_seq_start)
			{
				w += str_copy(buffer + w, "::", buffer_size - w);
			}
		}
		else
		{
			const char *colon = (i == 0 || i == longest_seq_start + longest_seq_len) ? "" : ":";
			w += str_format(buffer + w, buffer_size - w, "%s%x", colon, ip[i]);
		}
	}
	w += str_copy(buffer + w, "]", buffer_size - w);
	if(port >= 0)
	{
		str_format(buffer + w, buffer_size - w, ":%d", port);
	}
}

void net_addr_str(const NETADDR *addr, char *string, int max_length, bool add_port)
{
	if((addr->type & (NETTYPE_IPV4 | NETTYPE_WEBSOCKET_IPV4)) != 0)
	{
		if(add_port)
		{
			str_format(string, max_length, "%d.%d.%d.%d:%d", addr->ip[0], addr->ip[1], addr->ip[2], addr->ip[3], addr->port);
		}
		else
		{
			str_format(string, max_length, "%d.%d.%d.%d", addr->ip[0], addr->ip[1], addr->ip[2], addr->ip[3]);
		}
	}
	else if((addr->type & (NETTYPE_IPV6 | NETTYPE_WEBSOCKET_IPV6)) != 0)
	{
		unsigned short ip[8];
		for(int i = 0; i < 8; i++)
		{
			ip[i] = (addr->ip[i * 2] << 8) | (addr->ip[i * 2 + 1]);
		}
		int port = add_port ? addr->port : -1;
		net_addr_str_v6(ip, port, string, max_length);
	}
	else
	{
		dbg_assert_failed("unknown NETADDR type %d", addr->type);
	}
}

static int priv_net_extract(const char *hostname, char *host, int max_host, int *port)
{
	*port = 0;
	host[0] = 0;

	if(hostname[0] == '[')
	{
		// ipv6 mode
		int i;
		for(i = 1; i < max_host && hostname[i] && hostname[i] != ']'; i++)
			host[i - 1] = hostname[i];
		host[i - 1] = 0;
		if(hostname[i] != ']') // malformatted
			return -1;

		i++;
		if(hostname[i] == ':')
			*port = str_toint(hostname + i + 1);
	}
	else
	{
		// generic mode (ipv4, hostname etc)
		int i;
		for(i = 0; i < max_host - 1 && hostname[i] && hostname[i] != ':'; i++)
			host[i] = hostname[i];
		host[i] = 0;

		if(hostname[i] == ':')
			*port = str_toint(hostname + i + 1);
	}

	return 0;
}

static int net_host_lookup_fallback(const char *hostname, NETADDR *addr, int types, int port)
{
	if(str_comp_nocase(hostname, "localhost") == 0)
	{
		if(types == NETTYPE_IPV4)
		{
			addr->type = NETTYPE_IPV4;
			mem_copy(addr->ip, LOOPBACKADDR_IPV4, sizeof(LOOPBACKADDR_IPV4));
			addr->port = port;
			return 0;
		}
		else if(types == NETTYPE_IPV6)
		{
			addr->type = NETTYPE_IPV6;
			mem_copy(addr->ip, LOOPBACKADDR_IPV6, sizeof(LOOPBACKADDR_IPV6));
			addr->port = port;
			return 0;
		}
		else
		{
			// TODO: return both IPv4 and IPv6 address
			addr->type = NETTYPE_IPV4;
			mem_copy(addr->ip, LOOPBACKADDR_IPV4, sizeof(LOOPBACKADDR_IPV4));
			addr->port = port;
			return 0;
		}
	}
	return -1;
}

static int net_host_lookup_impl(const char *hostname, NETADDR *addr, int types)
{
	char host[256];
	int port = 0;
	if(priv_net_extract(hostname, host, sizeof(host), &port))
		return -1;

	log_trace("host_lookup", "host='%s' port='%d' types='%d'", host, port, types);

	struct addrinfo hints;
	mem_zero(&hints, sizeof(hints));

	if(types == NETTYPE_IPV4)
		hints.ai_family = AF_INET;
	else if(types == NETTYPE_IPV6)
		hints.ai_family = AF_INET6;
	else
		hints.ai_family = AF_UNSPEC;

	struct addrinfo *result = nullptr;
	int e = getaddrinfo(host, nullptr, &hints, &result);
	if(!result)
	{
		return net_host_lookup_fallback(host, addr, types, port);
	}

	if(e != 0)
	{
		freeaddrinfo(result);
		return net_host_lookup_fallback(host, addr, types, port);
	}

	sockaddr_to_netaddr(result->ai_addr, result->ai_addrlen, addr);
	addr->port = port;
	freeaddrinfo(result);
	return 0;
}

int net_host_lookup(const char *hostname, NETADDR *addr, int types)
{
	const char *ws_hostname = str_startswith(hostname, "ws://");
	if(ws_hostname)
	{
		if((types & (NETTYPE_WEBSOCKET_IPV4 | NETTYPE_WEBSOCKET_IPV6)) == 0)
		{
			return -1;
		}
		int result = net_host_lookup_impl(ws_hostname, addr, types & ~(NETTYPE_WEBSOCKET_IPV4 | NETTYPE_WEBSOCKET_IPV6));
		if(result == 0)
		{
			if(addr->type == NETTYPE_IPV4)
			{
				addr->type = NETTYPE_WEBSOCKET_IPV4;
			}
			else if(addr->type == NETTYPE_IPV6)
			{
				addr->type = NETTYPE_WEBSOCKET_IPV6;
			}
		}
		return result;
	}
	return net_host_lookup_impl(hostname, addr, types & ~(NETTYPE_WEBSOCKET_IPV4 | NETTYPE_WEBSOCKET_IPV6));
}

static int parse_int(int *out, const char **str)
{
	int i = 0;
	*out = 0;
	if(!str_isnum(**str))
		return -1;

	i = **str - '0';
	(*str)++;

	while(true)
	{
		if(!str_isnum(**str))
		{
			*out = i;
			return 0;
		}

		const int Digit = **str - '0';
		if(i > (std::numeric_limits<int>::max() - Digit) / 10)
			return -1;
		i = (i * 10) + Digit;
		(*str)++;
	}

	return 0;
}

static int parse_char(char c, const char **str)
{
	if(**str != c)
		return -1;
	(*str)++;
	return 0;
}

static int parse_uint8(unsigned char *out, const char **str)
{
	int i;
	if(parse_int(&i, str) != 0)
		return -1;
	if(i < 0 || i > 0xff)
		return -1;
	*out = i;
	return 0;
}

static int parse_uint16(unsigned short *out, const char **str)
{
	int i;
	if(parse_int(&i, str) != 0)
		return -1;
	if(i < 0 || i > 0xffff)
		return -1;
	*out = i;
	return 0;
}

int net_addr_from_url(NETADDR *addr, const char *string, char *host_buf, size_t host_buf_size)
{
	bool sixup = false;
	mem_zero(addr, sizeof(*addr));
	const char *str = str_startswith(string, "tw-0.6+udp://");
	const char *pTw7 = str == nullptr ? str_startswith(string, "tw-0.7+udp://") : nullptr;
	if(pTw7 != nullptr)
	{
		str = pTw7;
		addr->type |= NETTYPE_TW7;
		sixup = true;
	}
	if(!str)
		return 1;

	int length = str_length(str);
	int start = 0;
	int end = length;
	for(int i = 0; i < length; i++)
	{
		if(str[i] == '@')
		{
			if(start != 0)
			{
				// Two at signs.
				return true;
			}
			start = i + 1;
		}
		else if(str[i] == '/' || str[i] == '?' || str[i] == '#')
		{
			end = i;
			break;
		}
	}

	char host[128];
	str_truncate(host, sizeof(host), str + start, end - start);
	if(host_buf)
		str_copy(host_buf, host, host_buf_size);

	int failure = net_addr_from_str(addr, host);
	if(failure)
		return failure;

	if(sixup)
		addr->type |= NETTYPE_TW7;

	return failure;
}

bool net_addr_is_local(const NETADDR *addr)
{
	if((addr->type & (NETTYPE_IPV4 | NETTYPE_WEBSOCKET_IPV4)) != 0)
		return addr->ip[0] == 127 || addr->ip[0] == 10 ||
		       (addr->ip[0] == 192 && addr->ip[1] == 168) ||
		       (addr->ip[0] == 172 && addr->ip[1] >= 16 && addr->ip[1] <= 31);
	if((addr->type & (NETTYPE_IPV6 | NETTYPE_WEBSOCKET_IPV6)) != 0)
		return (addr->ip[0] == 0xfe && addr->ip[1] >= 0x80 && addr->ip[1] <= 0xbf) ||
		       (addr->ip[0] >= 0xfc && addr->ip[0] <= 0xfd) ||
		       mem_comp(addr->ip, LOOPBACKADDR_IPV6, sizeof(LOOPBACKADDR_IPV6)) == 0;
	dbg_assert_failed("unknown NETADDR type %d", addr->type);
}

int net_addr_from_str(NETADDR *addr, const char *string)
{
	const char *str = string;
	mem_zero(addr, sizeof(NETADDR));

	if(str[0] == '[')
	{
		/* ipv6 */
		sockaddr_in6 sa6{};
		char buf[128];
		int i;
		str++;
		for(i = 0; i < 127 && str[i] && str[i] != ']'; i++)
			buf[i] = str[i];
		buf[i] = 0;
		str += i;
#if defined(CONF_FAMILY_WINDOWS)
		{
			int size;
			sa6.sin6_family = AF_INET6;
			size = (int)sizeof(sa6);
			if(WSAStringToAddressA(buf, AF_INET6, nullptr, (sockaddr *)&sa6, &size) != 0)
				return -1;
		}
#else
		sa6.sin6_family = AF_INET6;

		if(inet_pton(AF_INET6, buf, &sa6.sin6_addr) != 1)
			return -1;
#endif
		sockaddr_to_netaddr((sockaddr *)&sa6, sizeof(sa6), addr);

		if(*str == ']')
		{
			str++;
			if(*str == ':')
			{
				str++;
				if(parse_uint16(&addr->port, &str))
					return -1;
			}
			else
			{
				addr->port = 0;
			}
		}
		else
			return -1;

		if(*str != '\0')
			return -1;
		return 0;
	}
	else
	{
		/* ipv4 */
		if(parse_uint8(&addr->ip[0], &str))
			return -1;
		if(parse_char('.', &str))
			return -1;
		if(parse_uint8(&addr->ip[1], &str))
			return -1;
		if(parse_char('.', &str))
			return -1;
		if(parse_uint8(&addr->ip[2], &str))
			return -1;
		if(parse_char('.', &str))
			return -1;
		if(parse_uint8(&addr->ip[3], &str))
			return -1;
		if(*str == ':')
		{
			str++;
			if(parse_uint16(&addr->port, &str))
				return -1;
		}
		if(*str != '\0')
			return -1;

		addr->type = NETTYPE_IPV4;
	}

	return 0;
}

static void priv_net_close_socket(int sock)
{
#if defined(CONF_FAMILY_WINDOWS)
	dbg_assert(closesocket(sock) == 0, "closesocket failure (%s)", net_error_message().c_str());
#else
	dbg_assert(close(sock) == 0, "close failure (%s)", net_error_message().c_str());
#endif
}

static void priv_net_close_all_sockets(NETSOCKET sock)
{
	if(sock->ipv4sock >= 0)
	{
		priv_net_close_socket(sock->ipv4sock);
		sock->ipv4sock = -1;
		sock->type &= ~NETTYPE_IPV4;
	}

#if defined(CONF_WEBSOCKETS)
	if(sock->web_ipv4sock >= 0)
	{
		websocket_destroy(sock->web_ipv4sock);
		sock->web_ipv4sock = -1;
		sock->type &= ~NETTYPE_WEBSOCKET_IPV4;
	}
#endif

	if(sock->ipv6sock >= 0)
	{
		priv_net_close_socket(sock->ipv6sock);
		sock->ipv6sock = -1;
		sock->type &= ~NETTYPE_IPV6;
	}

#if defined(CONF_WEBSOCKETS)
	if(sock->web_ipv6sock >= 0)
	{
		websocket_destroy(sock->web_ipv6sock);
		sock->web_ipv6sock = -1;
		sock->type &= ~NETTYPE_WEBSOCKET_IPV6;
	}
#endif

#if defined(CONF_FAMILY_WINDOWS)
	// 所有本机套接字都已关闭，随后才能回收预投递的内存。
	delete[] sock->pReceivers;
#endif
	free(sock);
}

bool net_socket_is_selectable(int socket)
{
#if defined(CONF_FAMILY_UNIX)
	return socket >= 0 && socket < FD_SETSIZE;
#else
	return socket >= 0;
#endif
}

static bool net_address_in_use()
{
#if defined(CONF_FAMILY_WINDOWS)
	return net_errno() == WSAEADDRINUSE;
#else
	return net_errno() == EADDRINUSE;
#endif
}

// `address_in_use` 只会被置为 true，因此同一个 NETSOCKET 的所有协议族可以共用。
static int priv_net_create_socket(int domain, int type, const NETADDR *bindaddr, bool *address_in_use)
{
	int socket_type = type;
#if defined(CONF_FAMILY_UNIX) && defined(SOCK_CLOEXEC) && !defined(CONF_PLATFORM_EMSCRIPTEN)
	socket_type |= SOCK_CLOEXEC;
#endif
	int sock = socket(domain, socket_type, 0);
	if(sock < 0)
	{
		log_error("net", "Failed to create socket with domain %d and type %d (%s)", domain, type, net_error_message().c_str());
		return -1;
	}

#if defined(CONF_FAMILY_UNIX)
#if !defined(SOCK_CLOEXEC) && !defined(CONF_PLATFORM_EMSCRIPTEN)
	// 看图或开本地服启动的子进程不应继续占用客户端的监听端口。
	const int descriptor_flags = fcntl(sock, F_GETFD);
	if(descriptor_flags == -1 || fcntl(sock, F_SETFD, descriptor_flags | FD_CLOEXEC) == -1)
	{
		const int error = errno;
		priv_net_close_socket(sock);
		log_error("net", "Setting close-on-exec failed for socket with domain %d and type %d (errno %d)", domain, type, error);
		errno = error;
		return -1;
	}
#endif
	if(!net_socket_is_selectable(sock))
	{
		priv_net_close_socket(sock);
		errno = EMFILE;
		return -1;
	}
	// On TCP sockets set SO_REUSEADDR to fix port rebind on restart
	if(type == SOCK_STREAM)
	{
		int reuse_addr = 1;
		if(setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse_addr, sizeof(reuse_addr)) != 0)
		{
			log_error("net", "Setting SO_REUSEADDR failed with domain %d and type %d (%s)", domain, type, net_error_message().c_str());
		}
	}
#elif defined(CONF_FAMILY_WINDOWS)
	{
		// Ensure exclusive use of address, otherwise it's possible on Windows to bind to the same address and port with another socket.
		// See https://learn.microsoft.com/en-us/windows/win32/winsock/using-so-reuseaddr-and-so-exclusiveaddruse (last update 06/14/2022)
		int exclusive_addr_use = 1;
		if(setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&exclusive_addr_use, sizeof(exclusive_addr_use)) != 0)
		{
			log_error("net", "Setting SO_EXCLUSIVEADDRUSE failed with domain %d and type %d (%s)", domain, type, net_error_message().c_str());
		}
	}
#endif

	// Set to IPv6-only if that's what we are creating, to ensure that dual-stack does not block the same IPv4 port.
#if defined(IPV6_V6ONLY)
	if(domain == AF_INET6)
	{
		int ipv6only = 1;
		if(setsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&ipv6only, sizeof(ipv6only)) != 0)
		{
			log_error("net", "Setting IPV6_V6ONLY failed with domain %d and type %d (%s)", domain, type, net_error_message().c_str());
		}
	}
#endif

	sockaddr_storage addr;
	socklen_t addr_len;
	if(bindaddr->type == NETTYPE_IPV4)
	{
		netaddr_to_sockaddr_in(bindaddr, (sockaddr_in *)&addr);
		addr_len = sizeof(sockaddr_in);
	}
	else if(bindaddr->type == NETTYPE_IPV6)
	{
		netaddr_to_sockaddr_in6(bindaddr, (sockaddr_in6 *)&addr);
		addr_len = sizeof(sockaddr_in6);
	}
	else
	{
		dbg_assert_failed("socket type invalid: %d", type);
	}

	if(bind(sock, (sockaddr *)&addr, addr_len) != 0)
	{
		if(net_address_in_use())
		{
			*address_in_use = true;
		}
		log_error("net", "Failed to bind socket with domain %d and type %d (%s)", domain, type, net_error_message().c_str());
		priv_net_close_socket(sock);
		return -1;
	}

	return sock;
}

int net_socket_type(NETSOCKET sock)
{
	return sock->type;
}

NETSOCKET net_udp_create(NETADDR bindaddr)
{
	return net_udp_create_with_allocator(bindaddr, malloc);
}

NETSOCKET net_udp_create_with_allocator(NETADDR bindaddr, void *(*pfnAllocate)(size_t))
{
	if(pfnAllocate == nullptr)
		return nullptr;
	auto *pStorage = static_cast<SNetUdpSocket *>(pfnAllocate(sizeof(SNetUdpSocket)));
	if(!pStorage)
		return nullptr;
	std::unique_ptr<NETSOCKET_INTERNAL, decltype(&priv_net_close_all_sockets)> sock(
		&pStorage->m_Socket, priv_net_close_all_sockets);
	*sock = invalid_socket;
	sock->pBuffer = &pStorage->m_Buffer;
	bool address_in_use = false;

	if(bindaddr.type & NETTYPE_IPV4)
	{
		NETADDR bindaddr_ipv4 = bindaddr;
		bindaddr_ipv4.type = NETTYPE_IPV4;
		const int socket = priv_net_create_socket(AF_INET, SOCK_DGRAM, &bindaddr_ipv4, &address_in_use);
		if(socket >= 0)
		{
			sock->type |= NETTYPE_IPV4;
			sock->ipv4sock = socket;

			// Set broadcast
			{
				int broadcast = 1;
				if(setsockopt(socket, SOL_SOCKET, SO_BROADCAST, (const char *)&broadcast, sizeof(broadcast)) != 0)
				{
					log_error("net", "Setting SO_BROADCAST on IPv4 failed (%s)", net_error_message().c_str());
				}
			}

			// Set DSCP/TOS
			{
				int iptos = 0xB8; // IPTOS_DSCP_EF, expedited forwarding
				if(setsockopt(socket, IPPROTO_IP, IP_TOS, (const char *)&iptos, sizeof(iptos)) != 0)
				{
					log_error("net", "Setting IP_TOS on IPv4 failed (%s)", net_error_message().c_str());
				}
			}
		}
	}

#if defined(CONF_WEBSOCKETS)
	if(bindaddr.type & NETTYPE_WEBSOCKET_IPV4)
	{
		NETADDR bindaddr_websocket_ipv4 = bindaddr;
		bindaddr_websocket_ipv4.type = NETTYPE_WEBSOCKET_IPV4;
		const int socket = websocket_create(&bindaddr_websocket_ipv4);
		if(socket >= 0)
		{
			sock->type |= NETTYPE_WEBSOCKET_IPV4;
			sock->web_ipv4sock = socket;
		}
	}
#endif

	if(bindaddr.type & NETTYPE_IPV6)
	{
		NETADDR bindaddr_ipv6 = bindaddr;
		bindaddr_ipv6.type = NETTYPE_IPV6;
		const int socket = priv_net_create_socket(AF_INET6, SOCK_DGRAM, &bindaddr_ipv6, &address_in_use);
		if(socket >= 0)
		{
			sock->type |= NETTYPE_IPV6;
			sock->ipv6sock = socket;

			// Set broadcast
			{
				int broadcast = 1;
				if(setsockopt(socket, SOL_SOCKET, SO_BROADCAST, (const char *)&broadcast, sizeof(broadcast)) != 0)
				{
					log_error("net", "Setting SO_BROADCAST on IPv6 failed (%s)", net_error_message().c_str());
				}
			}

			// Set DSCP/TOS. Windows does not support IPV6_TCLASS here, see
			// https://github.com/ddnet/ddnet/issues/7605.
#if !defined(CONF_FAMILY_WINDOWS)
			{
				int TrafficClass = 0xB8; // IPTOS_DSCP_EF, expedited forwarding
				if(setsockopt(socket, IPPROTO_IPV6, IPV6_TCLASS, (const char *)&TrafficClass, sizeof(TrafficClass)) != 0)
				{
					log_error("net", "Setting IPV6_TCLASS on IPv6 failed (%s)", net_error_message().c_str());
				}
			}
#endif
		}
	}

#if defined(CONF_WEBSOCKETS)
	if(bindaddr.type & NETTYPE_WEBSOCKET_IPV6)
	{
		NETADDR bindaddr_websocket_ipv6 = bindaddr;
		bindaddr_websocket_ipv6.type = NETTYPE_WEBSOCKET_IPV6;
		const int socket = websocket_create(&bindaddr_websocket_ipv6);
		if(socket >= 0)
		{
			sock->type |= NETTYPE_WEBSOCKET_IPV6;
			sock->web_ipv6sock = socket;
		}
	}
#endif

	if(sock->type == NETTYPE_INVALID || address_in_use || net_set_non_blocking(sock.get()) != 0)
		return nullptr;

	sock->pBuffer->m_FirstFamily = 0;
	sock->pBuffer->m_FamilyRun = -1;
	sock->pBuffer->Init();
	return sock.release();
}

NETQOS net_qos_add_socket(NETSOCKET sock, const NETADDR *addr, ENetQosStatus *pStatus)
{
	if(pStatus != nullptr)
		*pStatus = ENetQosStatus::FAILED;
#if defined(CONF_FAMILY_WINDOWS)
	if(sock == nullptr || addr == nullptr)
		return nullptr;

	SOCKET Socket;
	sockaddr_storage DestAddr;
	mem_zero(&DestAddr, sizeof(DestAddr));
	if((addr->type & NETTYPE_IPV4) != 0 && sock->ipv4sock >= 0)
	{
		Socket = (SOCKET)sock->ipv4sock;
		netaddr_to_sockaddr_in(addr, (sockaddr_in *)&DestAddr);
	}
	else if((addr->type & NETTYPE_IPV6) != 0 && sock->ipv6sock >= 0)
	{
		Socket = (SOCKET)sock->ipv6sock;
		netaddr_to_sockaddr_in6(addr, (sockaddr_in6 *)&DestAddr);
	}
	else
	{
		return nullptr;
	}

	const SQwaveApi &Api = qwave_api();
	if(!Api.Available())
	{
		if(pStatus != nullptr)
			*pStatus = ENetQosStatus::UNAVAILABLE;
		return nullptr;
	}

	QOS_VERSION Version{1, 0};
	HANDLE Handle;
	if(!Api.m_pCreateHandle(&Version, &Handle))
	{
		log_debug("net", "qWave handle unavailable (%s)", windows_format_system_message(GetLastError()).c_str());
		return nullptr;
	}

	QOS_FLOWID FlowId = 0;
	if(!Api.m_pAddSocketToFlow(Handle, Socket, (sockaddr *)&DestAddr, QOSTrafficTypeAudioVideo, QOS_NON_ADAPTIVE_FLOW, &FlowId))
	{
		log_debug("net", "qWave flow unavailable (%s)", windows_format_system_message(GetLastError()).c_str());
		Api.m_pCloseHandle(Handle);
		return nullptr;
	}

	NETQOS Qos = (NETQOS_INTERNAL *)malloc(sizeof(*Qos));
	if(Qos == nullptr)
	{
		Api.m_pRemoveSocketFromFlow(Handle, Socket, FlowId, 0);
		Api.m_pCloseHandle(Handle);
		return nullptr;
	}
	Qos->m_Handle = Handle;
	Qos->m_FlowId = FlowId;
	Qos->m_Socket = Socket;
	if(pStatus != nullptr)
		*pStatus = ENetQosStatus::ACTIVE;
	return Qos;
#else
	(void)sock;
	(void)addr;
	if(pStatus != nullptr)
		*pStatus = ENetQosStatus::UNAVAILABLE;
	return nullptr;
#endif
}

void net_qos_remove_socket(NETQOS qos)
{
	if(qos == nullptr)
		return;
#if defined(CONF_FAMILY_WINDOWS)
	const SQwaveApi &Api = qwave_api();
	if(Api.Available())
	{
		Api.m_pRemoveSocketFromFlow(qos->m_Handle, qos->m_Socket, qos->m_FlowId, 0);
		Api.m_pCloseHandle(qos->m_Handle);
	}
#endif
	free(qos);
}

#if defined(CONF_PLATFORM_IOS)
static void priv_net_udp_send_failed(NETSOCKET sock, const NETADDR *addr)
{
	// iOS 会在应用挂起时关闭 UDP socket，恢复后必须重建。
	if(sock->broken || net_errno() != EPIPE)
	{
		return;
	}

	sock->broken = true;
	char aAddr[NETADDR_MAXSTRSIZE];
	net_addr_str(addr, aAddr, sizeof(aAddr), true);
	log_error("net", "Socket was closed by the operating system, sending to %s failed (%s)", aAddr, net_error_message().c_str());
}
#endif

static bool priv_net_would_block(int Error)
{
#if defined(CONF_FAMILY_WINDOWS)
	return Error == WSAEWOULDBLOCK;
#elif EWOULDBLOCK != EAGAIN
	return Error == EWOULDBLOCK || Error == EAGAIN;
#else
	return Error == EWOULDBLOCK;
#endif
}

static bool priv_net_transient_send_error(int Error)
{
	// 仅接受系统明确拒绝本次提交的错误。网络不可达、地址异常和连接关闭都不重试。
#if defined(CONF_FAMILY_WINDOWS)
	return priv_net_would_block(Error) || Error == WSAENOBUFS;
#else
	return priv_net_would_block(Error) || Error == EINTR || Error == ENOBUFS;
#endif
}

int net_udp_send(NETSOCKET sock, const NETADDR *addr, const void *data, int size, bool *pTransientFailure)
{
	if(pTransientFailure)
		*pTransientFailure = false;
	int d = -1;
	bool AnySuccess = false;
	int SuccessfulResult = -1;

	if(addr->type & NETTYPE_IPV4)
	{
		if(sock->ipv4sock >= 0)
		{
			sockaddr_in sa;
			if(addr->type & NETTYPE_LINK_BROADCAST)
			{
				mem_zero(&sa, sizeof(sa));
				sa.sin_port = htons(addr->port);
				sa.sin_family = AF_INET;
				sa.sin_addr.s_addr = INADDR_BROADCAST;
			}
			else
			{
				netaddr_to_sockaddr_in(addr, &sa);
			}

			d = sendto(sock->ipv4sock, (const char *)data, size, 0, (sockaddr *)&sa, sizeof(sa));
			if(d < 0 && pTransientFailure && (addr->type & ~NETTYPE_TW7) == NETTYPE_IPV4)
				*pTransientFailure = priv_net_transient_send_error(net_errno());
#if defined(CONF_PLATFORM_IOS)
			if(d < 0)
			{
				priv_net_udp_send_failed(sock, addr);
			}
#endif
			AnySuccess |= d >= 0;
			if(d >= 0)
				SuccessfulResult = d;
		}
		else
		{
			log_error("net", "Cannot send IPv4 traffic to this socket");
		}
	}

#if defined(CONF_WEBSOCKETS)
	if(addr->type & NETTYPE_WEBSOCKET_IPV4)
	{
		if(sock->web_ipv4sock >= 0)
		{
			if(addr->type & NETTYPE_LINK_BROADCAST)
			{
				log_error("net", "Cannot send broadcasts to Websocket IPv4");
			}
			else
			{
				d = websocket_send(sock->web_ipv4sock, (const unsigned char *)data, size, addr);
				AnySuccess |= d >= 0;
				if(d >= 0)
					SuccessfulResult = d;
			}
		}
		else
		{
			log_error("net", "Cannot send Websocket IPv4 traffic to this socket");
		}
	}
#endif

	if(addr->type & NETTYPE_IPV6)
	{
		if(sock->ipv6sock >= 0)
		{
			sockaddr_in6 sa;
			if(addr->type & NETTYPE_LINK_BROADCAST)
			{
				mem_zero(&sa, sizeof(sa));
				sa.sin6_port = htons(addr->port);
				sa.sin6_family = AF_INET6;
				sa.sin6_addr.s6_addr[0] = 0xff; /* multicast */
				sa.sin6_addr.s6_addr[1] = 0x02; /* link local scope */
				sa.sin6_addr.s6_addr[15] = 1; /* all nodes */
			}
			else
			{
				netaddr_to_sockaddr_in6(addr, &sa);
			}

			d = sendto(sock->ipv6sock, (const char *)data, size, 0, (sockaddr *)&sa, sizeof(sa));
			if(d < 0 && pTransientFailure && (addr->type & ~NETTYPE_TW7) == NETTYPE_IPV6)
				*pTransientFailure = priv_net_transient_send_error(net_errno());
#if defined(CONF_PLATFORM_IOS)
			if(d < 0)
			{
				priv_net_udp_send_failed(sock, addr);
			}
#endif
			AnySuccess |= d >= 0;
			if(d >= 0)
				SuccessfulResult = d;
		}
		else
		{
			log_error("net", "Cannot send IPv6 traffic to this socket");
		}
	}

#if defined(CONF_WEBSOCKETS)
	if(addr->type & NETTYPE_WEBSOCKET_IPV6)
	{
		if(sock->web_ipv6sock >= 0)
		{
			if(addr->type & NETTYPE_LINK_BROADCAST)
			{
				log_error("net", "Cannot send broadcasts to Websocket IPv6");
			}
			else
			{
				d = websocket_send(sock->web_ipv6sock, (const unsigned char *)data, size, addr);
				AnySuccess |= d >= 0;
				if(d >= 0)
					SuccessfulResult = d;
			}
		}
		else
		{
			log_error("net", "Cannot send Websocket IPv6 traffic to this socket");
		}
	}
#endif

	if(AnySuccess)
	{
		network_stats.sent_bytes += size;
		network_stats.sent_packets++;
	}
	else
	{
		network_stats.send_errors++;
	}
	return AnySuccess ? SuccessfulResult : -1;
}

#if defined(CONF_PLATFORM_LINUX)
void NETSOCKET_BUFFER::Init()
{
	// 只初始化内核读取的描述符。地址和正文按返回的有效长度读取，无需提前填满全部数据页。
	pos = 0;
	size = 0;
	mem_zero(msgs, sizeof(msgs));
	for(int i = 0; i < VLEN; ++i)
	{
		iovecs[i].iov_base = bufs[i];
		iovecs[i].iov_len = PACKETSIZE;
		msgs[i].msg_hdr.msg_iov = &iovecs[i];
		msgs[i].msg_hdr.msg_iovlen = 1;
		msgs[i].msg_hdr.msg_name = &sockaddrs[i];
		msgs[i].msg_hdr.msg_namelen = sizeof(sockaddrs[i]);
	}
}

void NETSOCKET_BUFFER::Refill(int Fd)
{
	// recvmmsg 只写回已返回的槽位，额外恢复下一格以便处理上一批中途出错的情况。
	const int Count = std::clamp(size + 1, 1, VLEN);
	for(int i = 0; i < Count; ++i)
	{
		msgs[i].msg_hdr.msg_namelen = sizeof(sockaddrs[i]);
		msgs[i].msg_hdr.msg_flags = 0;
	}
	size = recvmmsg(Fd, msgs, VLEN, 0, nullptr);
	pos = 0;
}
#endif

bool net_udp_prime_receive(NETSOCKET sock)
{
	if(!sock || !sock->pBuffer || sock->web_ipv4sock >= 0 || sock->web_ipv6sock >= 0 || (sock->ipv4sock < 0 && sock->ipv6sock < 0))
		return false;
	if(sock->ipv4sock >= 0 && sock->ipv6sock >= 0 && sock->pBuffer->m_FamilyRun < 0)
		sock->pBuffer->m_FamilyRun = 0;
#if defined(CONF_FAMILY_WINDOWS)
	if(!sock->pReceivers)
	{
		sock->pReceivers = new(std::nothrow) CWindowsUdpReceive<PACKETSIZE>[2];
		if(!sock->pReceivers)
			return false;
	}
	if(sock->ipv4sock >= 0)
		sock->pReceivers[0].Start(sock->ipv4sock);
	if(sock->ipv6sock >= 0)
		sock->pReceivers[1].Start(sock->ipv6sock);
	return sock->pReceivers[0].Active() || sock->pReceivers[1].Active();
#else
	return false;
#endif
}

struct SNetUdpInputWait
{
	void *m_pTimer;
	bool m_NewInputOnly;
};

static ENetUdpWake priv_net_udp_wait(const NETSOCKET *pSockets, size_t Count, std::chrono::nanoseconds Timeout, [[maybe_unused]] const SNetUdpInputWait *pInput)
{
#if defined(CONF_FAMILY_WINDOWS)
	WSAEVENT aEvents[17];
	DWORD EventCount = 0;
	WSAPOLLFD aDescriptors[16];
	constexpr short Read = POLLRDNORM;
#else
	pollfd aDescriptors[16];
	constexpr short Read = POLLIN;
#endif
	size_t Used = 0;
	for(size_t i = 0; i < Count; ++i)
	{
		const auto *pSocket = pSockets[i];
		if(!pSocket)
			continue;
		// 已经从内核取回的批量数据跨越本轮收包预算时，内核队列可能已空。
		if(pSocket->pBuffer && pSocket->pBuffer->Pending())
			return ENetUdpWake::READABLE;
#if defined(CONF_WEBSOCKETS)
		// WebSocket 自带接收队列，不由原生 UDP 文件描述符反映。
		if(pSocket->web_ipv4sock >= 0 || pSocket->web_ipv6sock >= 0)
			return ENetUdpWake::READABLE;
#endif
		for(int Family = 0; Family < 2; ++Family)
		{
			const int Fd = Family == 0 ? pSocket->ipv4sock : pSocket->ipv6sock;
			if(Fd < 0)
				continue;
#if defined(CONF_FAMILY_WINDOWS)
			if(pSocket->pReceivers && pSocket->pReceivers[Family].Active())
			{
				if(pSocket->pReceivers[Family].Ready())
					return ENetUdpWake::READABLE;
				if(Timeout.count() > 0)
				{
					if(EventCount == std::size(aEvents) - 1)
						return ENetUdpWake::READABLE;
					aEvents[EventCount++] = pSocket->pReceivers[Family].Event();
				}
				continue;
			}
#endif
			if(Used == std::size(aDescriptors))
				return ENetUdpWake::READABLE;
			auto &Entry = aDescriptors[Used++];
			Entry.fd = Fd;
			Entry.events = Read;
			Entry.revents = 0;
		}
	}

#if defined(CONF_FAMILY_WINDOWS)
	// 窗口线程同时监听全部预投递的接收。混合或纯原生套接字保留原来的轮询路径。
	if(pInput && !Used && Timeout > std::chrono::nanoseconds::zero())
		return WindowsWaitForUdpInput(aEvents, EventCount, Timeout, pInput->m_pTimer, pInput->m_NewInputOnly, SetWaitableTimer, MsgWaitForMultipleObjectsEx);
#endif

	// 亚毫秒尾段交还主循环，避免向上取整让已采集的输入多等一帧。查询失败仍走收包路径。
	using namespace std::chrono;
	const int Milliseconds = static_cast<int>(std::clamp<int64_t>(duration_cast<milliseconds>(Timeout).count(), 0, std::numeric_limits<int>::max()));
#if defined(CONF_FAMILY_WINDOWS)
	if(EventCount && Milliseconds > 0)
	{
		if(!Used)
			return WSAWaitForMultipleEvents(EventCount, aEvents, FALSE, Milliseconds, FALSE) == WSA_WAIT_TIMEOUT ? ENetUdpWake::QUIET : ENetUdpWake::READABLE;
		// 只有部分地址族未能投递异步 I/O 时才需要混合等待。
		const auto Start = steady_clock::now();
		while(WSAPoll(aDescriptors, static_cast<ULONG>(Used), 0) == 0)
		{
			if(steady_clock::now() - Start >= milliseconds(Milliseconds))
				return ENetUdpWake::QUIET;
			if(WSAWaitForMultipleEvents(EventCount, aEvents, FALSE, 1, FALSE) != WSA_WAIT_TIMEOUT)
				return ENetUdpWake::READABLE;
		}
		return ENetUdpWake::READABLE;
	}
	const bool Empty = !Used || WSAPoll(aDescriptors, static_cast<ULONG>(Used), Milliseconds) == 0;
#else
	const bool Empty = !Used || poll(aDescriptors, static_cast<nfds_t>(Used), Milliseconds) == 0;
#endif
	return Empty ? ENetUdpWake::QUIET : ENetUdpWake::READABLE;
}

bool net_udp_queues_empty(const NETSOCKET *pSockets, size_t Count, std::chrono::nanoseconds Timeout)
{
	return priv_net_udp_wait(pSockets, Count, Timeout, nullptr) == ENetUdpWake::QUIET;
}

#if defined(CONF_FAMILY_WINDOWS)
ENetUdpWake net_udp_wait_input(const NETSOCKET *pSockets, size_t Count, std::chrono::nanoseconds Timeout, void *pTimer, bool NewInputOnly)
{
	if(Count == 1 && pSockets[0])
	{
		const auto *pReceivers = pSockets[0]->pReceivers;
		if(!pReceivers || (!pReceivers[0].Active() && !pReceivers[1].Active()))
			return net_socket_read_wait(pSockets[0], Timeout) ? ENetUdpWake::READABLE : ENetUdpWake::QUIET;
	}
	const SNetUdpInputWait Input{pTimer, NewInputOnly};
	return priv_net_udp_wait(pSockets, Count, Timeout, &Input);
}
#endif

ENetUdpRead net_udp_recv_one(NETSOCKET sock, NETADDR &Addr, unsigned char *&pData, int &Bytes)
{
	Bytes = 0;
	pData = nullptr;
	if(!sock || !sock->pBuffer)
		return ENetUdpRead::FAILED;
	auto &Buffer = *sock->pBuffer;
	const auto Publish = [&](unsigned char *pPacket, int Size) {
		pData = pPacket;
		Bytes = Size;
		network_stats.recv_bytes += Size;
		network_stats.recv_packets++;
		return ENetUdpRead::PACKET;
	};
	const auto Truncated = [] {
#if defined(CONF_FAMILY_WINDOWS)
		WSASetLastError(WSAEMSGSIZE);
#else
		errno = EMSGSIZE;
#endif
		return ENetUdpRead::TRUNCATED;
	};

	// 先排空上一批。优先地址族暂时无包时立即尝试另一边，不得抹掉已有错误。
	int Error = 0;
	for(int Attempt = 0; Attempt < 2 && !Buffer.Pending(); ++Attempt)
	{
		const int Family = Buffer.m_FirstFamily ^ Attempt;
		const int Fd = Family == 0 ? sock->ipv4sock : sock->ipv6sock;
		if(Fd < 0)
			continue;
#if defined(CONF_PLATFORM_LINUX)
		Buffer.Refill(Fd);
		if(Buffer.size > 0)
			Buffer.Consumed(Family, Buffer.size);
		if(Buffer.size >= 0)
			continue;
#else
		sockaddr_storage Address;
		const sockaddr *pAddress = reinterpret_cast<const sockaddr *>(&Address);
		socklen_t Length = sizeof(Address);
		unsigned char *pPacket = reinterpret_cast<unsigned char *>(Buffer.buf);
		int Size;
#if defined(CONF_FAMILY_WINDOWS)
		if(sock->pReceivers && sock->pReceivers[Family].Active())
		{
			auto &Receiver = sock->pReceivers[Family];
			if(!Receiver.Ready())
				continue;
			Size = Receiver.Receive(Fd, pAddress, Length, pPacket);
		}
		else
#endif
			Size = recvfrom(Fd, Buffer.buf, sizeof(Buffer.buf), 0, reinterpret_cast<sockaddr *>(&Address), &Length);
		if(Size >= 0)
			Buffer.Consumed(Family);
		if(Size > PACKETSIZE)
			return Truncated();
		if(Size > 0)
		{
			sockaddr_to_netaddr(pAddress, Length, &Addr);
			return Publish(pPacket, Size);
		}
		if(Size == 0)
			return ENetUdpRead::EMPTY_DATAGRAM;
#endif
		const int Reason = net_errno();
#if defined(CONF_FAMILY_WINDOWS)
		if(Reason == WSAEMSGSIZE)
#else
		if(Reason == EMSGSIZE)
#endif
		{
			Buffer.Consumed(Family);
			return Truncated();
		}
		if(!priv_net_would_block(Reason))
			Error = Reason;
	}
#if defined(CONF_PLATFORM_LINUX)
	if(Buffer.Pending())
	{
		const int Index = Buffer.pos++;
		const auto &Message = Buffer.msgs[Index];
		if((Message.msg_hdr.msg_flags & MSG_TRUNC) || Message.msg_len > PACKETSIZE)
			return Truncated();
		if(!Message.msg_len)
			return ENetUdpRead::EMPTY_DATAGRAM;
		sockaddr_to_netaddr(reinterpret_cast<const sockaddr *>(&Buffer.sockaddrs[Index]), Message.msg_hdr.msg_namelen, &Addr);
		return Publish(reinterpret_cast<unsigned char *>(Buffer.bufs[Index]), static_cast<int>(Message.msg_len));
	}
#endif
#if defined(CONF_WEBSOCKETS)
	bool WebError = false;
	for(const int Socket : {sock->web_ipv4sock, sock->web_ipv6sock})
	{
		if(Socket < 0)
			continue;
		auto *pPacket = reinterpret_cast<unsigned char *>(Buffer.Simple());
		const int Size = websocket_recv(Socket, pPacket, PACKETSIZE, &Addr);
		if(Size > 0)
			return Publish(pPacket, Size);
		WebError |= Size < 0;
	}
	if(WebError)
		return ENetUdpRead::FAILED;
#endif
	if(!Error)
		return ENetUdpRead::DRAINED;
#if defined(CONF_FAMILY_WINDOWS)
	WSASetLastError(Error);
#else
	errno = Error;
#endif
	return ENetUdpRead::FAILED;
}

int net_udp_recv(NETSOCKET sock, NETADDR *addr, unsigned char **data)
{
	// 服务端与工具仍使用原有接口。保持跳过空包的行为，同时限制单次扫描量。
	for(int Attempt = 0; Attempt < VLEN; ++Attempt)
	{
		int Bytes;
		switch(net_udp_recv_one(sock, *addr, *data, Bytes))
		{
		case ENetUdpRead::PACKET: return Bytes;
		case ENetUdpRead::EMPTY_DATAGRAM: break;
		case ENetUdpRead::DRAINED:
#if defined(CONF_WEBSOCKETS)
			if(sock->web_ipv4sock >= 0 || sock->web_ipv6sock >= 0)
				return 0;
#endif
#if defined(CONF_PLATFORM_LINUX)
			return 0;
#elif defined(CONF_FAMILY_WINDOWS)
			WSASetLastError(WSAEWOULDBLOCK);
			return -1;
#else
			errno = EWOULDBLOCK;
			return -1;
#endif
		case ENetUdpRead::TRUNCATED:
		case ENetUdpRead::FAILED: return -1;
		}
	}
	return 0;
}

bool net_udp_is_broken(NETSOCKET sock)
{
	return sock->broken;
}

void net_udp_close(NETSOCKET sock)
{
	priv_net_close_all_sockets(sock);
}

static NETSOCKET priv_net_tcp_storage(int Accepted = -1)
{
	NETSOCKET sock = static_cast<NETSOCKET_INTERNAL *>(malloc(sizeof(NETSOCKET_INTERNAL)));
	if(!sock)
	{
		if(Accepted >= 0)
			priv_net_close_socket(Accepted);
#if defined(CONF_FAMILY_WINDOWS)
		WSASetLastError(WSAENOBUFS);
#else
		errno = ENOMEM;
#endif
		return nullptr;
	}
	*sock = invalid_socket;
	return sock;
}

NETSOCKET net_tcp_create(NETADDR bindaddr)
{
	NETSOCKET sock = priv_net_tcp_storage();
	if(!sock)
		return nullptr;
	bool address_in_use = false;

	if(bindaddr.type & NETTYPE_IPV4)
	{
		NETADDR bindaddr_ipv4 = bindaddr;
		bindaddr_ipv4.type = NETTYPE_IPV4;
		const int socket4 = priv_net_create_socket(AF_INET, SOCK_STREAM, &bindaddr_ipv4, &address_in_use);
		if(socket4 >= 0)
		{
			sock->type |= NETTYPE_IPV4;
			sock->ipv4sock = socket4;
		}
	}

	if(bindaddr.type & NETTYPE_IPV6)
	{
		NETADDR bindaddr_ipv6 = bindaddr;
		bindaddr_ipv6.type = NETTYPE_IPV6;
		const int socket6 = priv_net_create_socket(AF_INET6, SOCK_STREAM, &bindaddr_ipv6, &address_in_use);
		if(socket6 >= 0)
		{
			sock->type |= NETTYPE_IPV6;
			sock->ipv6sock = socket6;
		}
	}

	if(sock->type == NETTYPE_INVALID || address_in_use)
	{
		priv_net_close_all_sockets(sock);
		sock = nullptr;
	}

	return sock;
}

static int net_set_blocking_impl(NETSOCKET sock, bool blocking)
{
#if defined(CONF_FAMILY_WINDOWS)
	unsigned long mode = blocking ? 0 : 1;
#else
	int mode = blocking ? 0 : 1;
#endif
	int result = 0;
	const char *mode_str = blocking ? "blocking" : "non-blocking";
	int sockets[] = {sock->ipv4sock, sock->ipv6sock};
	const char *socket_str[] = {"IPv4", "IPv6"};

	for(size_t i = 0; i < std::size(sockets); ++i)
	{
		if(sockets[i] >= 0)
		{
#if defined(CONF_FAMILY_WINDOWS)
			const bool success = ioctlsocket(sockets[i], FIONBIO, &mode) == NO_ERROR;
#else
			const bool success = ioctl(sockets[i], FIONBIO, &mode) != -1;
#endif
			if(!success)
			{
				log_error("net", "Setting %s mode for %s socket failed (%s)", socket_str[i], mode_str, net_error_message().c_str());
				result = -1;
			}
		}
	}

	return result;
}

int net_set_non_blocking(NETSOCKET sock)
{
	return net_set_blocking_impl(sock, false);
}

int net_set_blocking(NETSOCKET sock)
{
	return net_set_blocking_impl(sock, true);
}

int net_tcp_listen(NETSOCKET sock, int backlog)
{
	int err = -1;
	if(sock->ipv4sock >= 0)
	{
		err = listen(sock->ipv4sock, backlog);
	}
	if(sock->ipv6sock >= 0)
	{
		err = listen(sock->ipv6sock, backlog);
	}
	return err;
}

int net_tcp_accept(NETSOCKET sock, NETSOCKET *new_sock, NETADDR *a)
{
	*new_sock = nullptr;

	if(sock->ipv4sock >= 0)
	{
		sockaddr_storage addr;
		socklen_t sockaddr_len = sizeof(addr);

		int s = accept(sock->ipv4sock, (sockaddr *)&addr, &sockaddr_len);
		if(s != -1)
		{
#if defined(CONF_FAMILY_UNIX)
			if(!net_socket_is_selectable(s))
			{
				priv_net_close_socket(s);
				errno = EMFILE;
				return -1;
			}
#endif
			sockaddr_to_netaddr((sockaddr *)&addr, sockaddr_len, a);

			*new_sock = priv_net_tcp_storage(s);
			if(!*new_sock)
				return -1;
			(*new_sock)->type = NETTYPE_IPV4;
			(*new_sock)->ipv4sock = s;
			return s;
		}
	}

	if(sock->ipv6sock >= 0)
	{
		sockaddr_storage addr;
		socklen_t sockaddr_len = sizeof(addr);

		int s = accept(sock->ipv6sock, (sockaddr *)&addr, &sockaddr_len);
		if(s != -1)
		{
#if defined(CONF_FAMILY_UNIX)
			if(!net_socket_is_selectable(s))
			{
				priv_net_close_socket(s);
				errno = EMFILE;
				return -1;
			}
#endif
			*new_sock = priv_net_tcp_storage(s);
			if(!*new_sock)
				return -1;
			sockaddr_to_netaddr((sockaddr *)&addr, sockaddr_len, a);
			(*new_sock)->type = NETTYPE_IPV6;
			(*new_sock)->ipv6sock = s;
			return s;
		}
	}

	return -1;
}

int net_tcp_connect(NETSOCKET sock, const NETADDR *a)
{
	if(a->type & NETTYPE_IPV4)
	{
		if(sock->ipv4sock < 0)
			return -2;
		sockaddr_in addr;
		netaddr_to_sockaddr_in(a, &addr);
		return connect(sock->ipv4sock, (sockaddr *)&addr, sizeof(addr));
	}

	if(a->type & NETTYPE_IPV6)
	{
		if(sock->ipv6sock < 0)
			return -2;
		sockaddr_in6 addr;
		netaddr_to_sockaddr_in6(a, &addr);
		return connect(sock->ipv6sock, (sockaddr *)&addr, sizeof(addr));
	}

	return -1;
}

int net_tcp_connect_non_blocking(NETSOCKET sock, NETADDR bindaddr)
{
	net_set_non_blocking(sock);
	int res = net_tcp_connect(sock, &bindaddr);
	net_set_blocking(sock);
	return res;
}

int net_tcp_send(NETSOCKET sock, const void *data, int size)
{
	int bytes = -1;

	if(sock->ipv4sock >= 0)
	{
		bytes = send(sock->ipv4sock, (const char *)data, size, 0);
	}
	if(sock->ipv6sock >= 0)
	{
		bytes = send(sock->ipv6sock, (const char *)data, size, 0);
	}

	return bytes;
}

int net_tcp_recv(NETSOCKET sock, void *data, int maxsize)
{
	int bytes = -1;

	if(sock->ipv4sock >= 0)
	{
		bytes = recv(sock->ipv4sock, (char *)data, maxsize, 0);
	}
	if(sock->ipv6sock >= 0)
	{
		bytes = recv(sock->ipv6sock, (char *)data, maxsize, 0);
	}

	return bytes;
}

void net_tcp_close(NETSOCKET sock)
{
	priv_net_close_all_sockets(sock);
}

int net_errno()
{
#if defined(CONF_FAMILY_WINDOWS)
	return WSAGetLastError();
#else
	return errno;
#endif
}

std::string net_error_message()
try
{
	const int error = net_errno();
#if defined(CONF_FAMILY_WINDOWS)
	const std::string message = windows_format_system_message(error);
	return std::to_string(error) + " '" + message + "'";
#else
	return std::to_string(error) + " '" + strerror(error) + "'";
#endif
}
catch(const std::bad_alloc &)
{
	// 诊断文本分配失败时，调用方仍须完成套接字清理。
	return {};
}

int net_would_block()
{
	return priv_net_would_block(net_errno());
}

void net_init()
{
#if defined(CONF_FAMILY_WINDOWS)
	WSADATA wsa_data;
	// 预投递收包和 WSAPoll 使用 Winsock 2 的接口。
	dbg_assert(WSAStartup(MAKEWORD(2, 2), &wsa_data) == 0, "WSAStartup failure");
#endif
#if defined(CONF_WEBSOCKETS)
	websocket_init();
#endif
}

#if defined(CONF_FAMILY_UNIX)
UNIXSOCKET net_unix_create_unnamed()
{
	return socket(AF_UNIX, SOCK_DGRAM, 0);
}

int net_unix_send(UNIXSOCKET sock, UNIXSOCKETADDR *addr, void *data, int size)
{
	return sendto(sock, data, size, 0, (sockaddr *)addr, sizeof(*addr));
}

void net_unix_set_addr(UNIXSOCKETADDR *addr, const char *path)
{
	mem_zero(addr, sizeof(*addr));
	addr->sun_family = AF_UNIX;
	str_copy(addr->sun_path, path);
}

void net_unix_close(UNIXSOCKET sock)
{
	close(sock);
}
#endif

int net_socket_read_wait(NETSOCKET sock, std::chrono::nanoseconds nanoseconds)
{
	const int64_t microseconds = std::chrono::duration_cast<std::chrono::microseconds>(nanoseconds).count();
	dbg_assert(microseconds >= 0, "Negative wait duration %" PRId64 " not allowed", microseconds);
#if defined(CONF_FAMILY_WINDOWS)
	if(sock->pReceivers && (sock->pReceivers[0].Active() || sock->pReceivers[1].Active()))
		return !net_udp_queues_empty(&sock, 1, nanoseconds);
#endif
	// 上一轮可能在一批 recvmmsg 中途耗尽预算，此时 select 看不到剩余的数据。
	if(sock->pBuffer && sock->pBuffer->Pending())
		return 1;

	fd_set readfds;
	FD_ZERO(&readfds);

	int maxfd = -1;
	if(sock->ipv4sock >= 0)
	{
		FD_SET(sock->ipv4sock, &readfds);
		maxfd = sock->ipv4sock;
	}
	if(sock->ipv6sock >= 0)
	{
		FD_SET(sock->ipv6sock, &readfds);
		maxfd = std::max(maxfd, sock->ipv6sock);
	}
#if defined(CONF_WEBSOCKETS)
	if(sock->web_ipv4sock >= 0)
	{
		maxfd = std::max(maxfd, websocket_fd_set(sock->web_ipv4sock, &readfds));
	}
	if(sock->web_ipv6sock >= 0)
	{
		maxfd = std::max(maxfd, websocket_fd_set(sock->web_ipv6sock, &readfds));
	}
#endif
	if(maxfd < 0)
	{
		return 0;
	}

	struct timeval tv;
	tv.tv_sec = microseconds / 1000000;
	tv.tv_usec = microseconds % 1000000;
	// don't care about writefds and exceptfds
	select(maxfd + 1, &readfds, nullptr, nullptr, &tv);

	if(sock->ipv4sock >= 0 && FD_ISSET(sock->ipv4sock, &readfds))
	{
		return 1;
	}
	if(sock->ipv6sock >= 0 && FD_ISSET(sock->ipv6sock, &readfds))
	{
		return 1;
	}
#if defined(CONF_WEBSOCKETS)
	if(sock->web_ipv4sock >= 0 && websocket_fd_get(sock->web_ipv4sock, &readfds))
	{
		return 1;
	}
	if(sock->web_ipv6sock >= 0 && websocket_fd_get(sock->web_ipv6sock, &readfds))
	{
		return 1;
	}
#endif
	return 0;
}

void net_stats(NETSTATS *stats_inout)
{
	*stats_inout = network_stats;
}

int pid()
{
#if defined(CONF_FAMILY_WINDOWS)
	return _getpid();
#else
	return getpid();
#endif
}

#if !defined(CONF_PLATFORM_ANDROID)
PROCESS shell_execute(const char *file, EShellExecuteWindowState window_state, const char **arguments, const size_t num_arguments)
{
	dbg_assert((arguments == nullptr) == (num_arguments == 0), "Invalid number of arguments");
#if defined(CONF_FAMILY_WINDOWS)
	dbg_assert(str_endswith_nocase(file, ".bat") == nullptr && str_endswith_nocase(file, ".cmd") == nullptr, "Running batch files not allowed");
	dbg_assert(str_endswith(file, ".exe") != nullptr || num_arguments == 0, "Arguments only allowed with .exe files");

	const std::wstring wide_file = windows_utf8_to_wide(file);
	std::wstring wide_arguments = windows_args_to_wide(arguments, num_arguments);

	SHELLEXECUTEINFOW info;
	mem_zero(&info, sizeof(SHELLEXECUTEINFOW));
	info.cbSize = sizeof(SHELLEXECUTEINFOW);
	info.lpVerb = L"open";
	info.lpFile = wide_file.c_str();
	info.lpParameters = num_arguments > 0 ? wide_arguments.c_str() : nullptr;
	switch(window_state)
	{
	case EShellExecuteWindowState::FOREGROUND:
		info.nShow = SW_SHOW;
		break;
	case EShellExecuteWindowState::BACKGROUND:
		info.nShow = SW_SHOWMINNOACTIVE;
		break;
	default:
		dbg_assert_failed("Invalid window_state: %d", static_cast<int>(window_state));
	}
	info.fMask = SEE_MASK_NOCLOSEPROCESS;
	// Save and restore the FPU control word because ShellExecute might change it
	fenv_t floating_point_environment;
	int fegetenv_result = fegetenv(&floating_point_environment);
	ShellExecuteExW(&info);
	if(fegetenv_result == 0)
		fesetenv(&floating_point_environment);
	return info.hProcess;
#elif defined(CONF_FAMILY_UNIX)
	char **argv = (char **)malloc((num_arguments + 2) * sizeof(*argv));
	if(argv == nullptr)
		return INVALID_PROCESS;
	pid_t pid;
	argv[0] = (char *)file;
	for(size_t i = 0; i < num_arguments; ++i)
	{
		argv[i + 1] = (char *)arguments[i];
	}
	argv[num_arguments + 1] = NULL;
	pid = fork();
	if(pid == -1)
	{
		free(argv);
		return 0;
	}
	if(pid == 0)
	{
		execvp(file, argv);
		_exit(1);
	}
	free(argv);
	return pid;
#endif
}

#if defined(CONF_FAMILY_WINDOWS)
PROCESS shell_execute_owned(const char *file, const char **arguments, size_t num_arguments)
{
	dbg_assert((arguments == nullptr) == (num_arguments == 0), "Invalid number of arguments");
	// 不可继承的 Job 句柄只由父进程持有；崩溃、_Exit 和强杀也会关闭它。
	static HANDLE s_Job = []() -> HANDLE {
		HANDLE Job = CreateJobObjectW(nullptr, nullptr);
		if(Job == nullptr)
			return nullptr;
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
		Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		if(!SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)))
		{
			CloseHandle(Job);
			return nullptr;
		}
		return Job;
	}();
	if(s_Job == nullptr)
		return INVALID_PROCESS;
	const std::wstring WideFile = windows_utf8_to_wide(file);
	std::wstring CommandLine = L"\"" + WideFile + L"\" " + windows_args_to_wide(arguments, num_arguments);
	// 即使子线程挂起，创建与事后 Assign 之间父进程死亡仍会遗留子进程。
	// Job 必须作为 CreateProcess 的扩展属性，在内核创建时原子关联。
	SIZE_T AttributeBytes = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &AttributeBytes);
	if(AttributeBytes == 0)
		return INVALID_PROCESS;
	auto *pAttributes = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, AttributeBytes));
	if(pAttributes == nullptr)
		return INVALID_PROCESS;
	if(!InitializeProcThreadAttributeList(pAttributes, 1, 0, &AttributeBytes))
	{
		HeapFree(GetProcessHeap(), 0, pAttributes);
		return INVALID_PROCESS;
	}
	// SDK 将 JOB_LIST 的名称限制到 Win10 宏；保留其他代码的最低平台定义，
	// 用稳定属性编号动态探测。Win10 / Server 2016 以下或受限环境拒绝启动。
	constexpr DWORD_PTR JobListAttribute = ProcThreadAttributeValue(13, FALSE, TRUE, FALSE);
	if(!UpdateProcThreadAttribute(pAttributes, 0, JobListAttribute, &s_Job, sizeof(s_Job), nullptr, nullptr))
	{
		log_error("process", "atomic parent-owned process creation requires job-list support (Windows 10 / Server 2016 or newer), error %lu", GetLastError());
		DeleteProcThreadAttributeList(pAttributes);
		HeapFree(GetProcessHeap(), 0, pAttributes);
		return INVALID_PROCESS;
	}
	STARTUPINFOEXW StartupInfo{};
	StartupInfo.StartupInfo.cb = sizeof(StartupInfo);
	StartupInfo.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
	StartupInfo.StartupInfo.wShowWindow = SW_HIDE;
	StartupInfo.lpAttributeList = pAttributes;
	PROCESS_INFORMATION ProcessInfo{};
	const BOOL Created = CreateProcessW(WideFile.c_str(), CommandLine.data(), nullptr, nullptr, FALSE,
		CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &StartupInfo.StartupInfo, &ProcessInfo);
	DeleteProcThreadAttributeList(pAttributes);
	HeapFree(GetProcessHeap(), 0, pAttributes);
	if(!Created)
		return INVALID_PROCESS;
	CloseHandle(ProcessInfo.hThread);
	return ProcessInfo.hProcess;
}
#endif

int kill_process(PROCESS process)
{
#if defined(CONF_FAMILY_WINDOWS)
	BOOL success = TerminateProcess(process, 0);
	BOOL is_alive = is_process_alive(process);
	if(success || !is_alive)
	{
		CloseHandle(process);
		return true;
	}
	return false;
#elif defined(CONF_FAMILY_UNIX)
	if(!is_process_alive(process))
		return true;
	int status;
	kill(process, SIGTERM);
	return waitpid(process, &status, 0) != -1;
#endif
}

bool is_process_alive(PROCESS process)
{
	if(process == INVALID_PROCESS)
		return false;
#if defined(CONF_FAMILY_WINDOWS)
	DWORD exit_code;
	GetExitCodeProcess(process, &exit_code);
	return exit_code == STILL_ACTIVE;
#else
	return waitpid(process, nullptr, WNOHANG) == 0;
#endif
}

#endif // !defined(CONF_PLATFORM_ANDROID)
