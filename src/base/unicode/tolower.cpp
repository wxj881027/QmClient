#include "tolower_data.h"

int str_utf8_tolower_codepoint(int code)
{
	// ASCII 的映射不依赖当前区域设置，解码错误值也原样保留。
	if(code < 0x80)
		return code >= 'A' && code <= 'Z' ? code + ('a' - 'A') : code;
	auto it = UPPER_TO_LOWER_CODEPOINT_MAP.find(code);
	return it == UPPER_TO_LOWER_CODEPOINT_MAP.end() ? code : it->second;
}
