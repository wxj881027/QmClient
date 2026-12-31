#include <base/system.h>

#include <engine/shared/json.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

// 解析器有两趟，失败时可能仍持有未挂到树上的节点。所有页由文档直接管理，
// 解析失败与正常释放走同一条路径，释放成本只与页数有关。
struct alignas(std::max_align_t) CJsonDocument::SPage
{
	SPage *m_pNext;
};

CJsonDocument::~CJsonDocument()
{
	Release();
}

void CJsonDocument::Release() noexcept
{
	while(m_pPages)
	{
		SPage *pPage = m_pPages;
		m_pPages = pPage->m_pNext;
		std::free(pPage);
	}
	m_pNext = nullptr;
	m_Remaining = 0;
	m_PageSize = 1024;
}

void *CJsonDocument::Reserve(size_t Size) noexcept
{
	constexpr size_t Alignment = alignof(json_value);
	static_assert(Alignment >= alignof(json_object_entry) && Alignment >= alignof(json_value *));
	constexpr size_t MaxSize = std::numeric_limits<size_t>::max();
	if(Size > MaxSize - sizeof(SPage) - (Alignment - 1))
		return nullptr;
	const size_t Aligned = (std::max<size_t>(Size, 1) + Alignment - 1) & ~(Alignment - 1);
	if(Aligned > m_Remaining)
	{
		const size_t Capacity = std::max(m_PageSize, Aligned);
		const size_t Bytes = sizeof(SPage) + Capacity;
		auto *pPage = static_cast<SPage *>(m_pAllocate ? m_pAllocate(Bytes, m_pUser) : std::malloc(Bytes));
		if(!pPage)
			return nullptr;
		pPage->m_pNext = m_pPages;
		m_pPages = pPage;
		auto *pData = reinterpret_cast<std::byte *>(pPage + 1);
		// 大数组单独占页，不扔掉当前小页的剩余空间。
		if(Aligned > m_PageSize)
			return pData;
		m_PageSize = std::min<size_t>(m_PageSize * 2, 64 * 1024);
		m_pNext = pData;
		m_Remaining = Capacity;
	}
	void *pResult = m_pNext;
	m_pNext += Aligned;
	m_Remaining -= Aligned;
	return pResult;
}

void *CJsonDocument::Allocate(size_t Size, int Zero, void *pUser) noexcept
{
	auto &Document = *static_cast<CJsonDocument *>(pUser);
	void *pMemory = Document.Reserve(Size);
	if(!pMemory)
		Document.m_AllocationFailed = true;
	else if(Zero)
		std::memset(pMemory, 0, Size);
	return pMemory;
}

const json_value *CJsonDocument::Parse(const char *pJson, size_t Length, unsigned long MaxMemory, char *pError, EValidation Validation) &
{
	Release();
	m_AllocationFailed = false;
	json_settings Settings{};
	Settings.max_memory = MaxMemory;
	Settings.user_data = this;
	Settings.mem_alloc = Allocate;
	Settings.mem_free = [](void *, void *) {};
	const json_value *pRoot = Validation == EValidation::FULL ?
					  JsonParseEx(&Settings, pJson, Length, pError) :
					  (pJson ? json_parse_ex(&Settings, pJson, Length, pError) : nullptr);
	if(!pRoot)
		Release();
	return pRoot;
}

static bool JsonStringHasValidUtf8(const char *pString, size_t Length)
{
	const char *pEnd = pString + Length;
	// 解析器保留终止符，内嵌的 NUL 也可以作为一个字符解码。
	while(pString < pEnd)
	{
		if(str_utf8_decode(&pString) < 0)
			return false;
	}
	return pString == pEnd;
}

bool JsonValidateUtf8(const json_value *pRoot, const json_value *pIgnoredValue)
{
	if(pRoot == nullptr)
		return false;
	// 栈里只记录未读完的容器。宽数组不再为每个元素压入一个指针。
	struct SParent
	{
		const json_value *m_pValue;
		unsigned m_Index;
	};
	std::array<SParent, 16> aLocal;
	std::vector<SParent> vOverflow;
	size_t Depth = 0;
	const json_value *pValue = pRoot;
	for(;;)
	{
		if(pValue != pIgnoredValue)
		{
			if(pValue->type == json_string && !JsonStringHasValidUtf8(pValue->u.string.ptr, pValue->u.string.length))
				return false;
			if((pValue->type == json_array && pValue->u.array.length) ||
				(pValue->type == json_object && pValue->u.object.length))
			{
				if(Depth < aLocal.size())
					aLocal[Depth] = {pValue, 0};
				else
					vOverflow.push_back({pValue, 0});
				++Depth;
			}
		}
		if(!Depth)
			return true;
		auto &Frame = Depth > aLocal.size() ? vOverflow.back() : aLocal[Depth - 1];
		const json_value &Parent = *Frame.m_pValue;
		const unsigned Index = Frame.m_Index++;
		const bool Object = Parent.type == json_object;
		if(Object)
		{
			const auto &Entry = Parent.u.object.values[Index];
			if(!JsonStringHasValidUtf8(Entry.name, Entry.name_length))
				return false;
			pValue = Entry.value;
		}
		else
			pValue = Parent.u.array.values[Index];
		if(Frame.m_Index == (Object ? Parent.u.object.length : Parent.u.array.length))
		{
			if(Depth > aLocal.size())
				vOverflow.pop_back();
			--Depth;
		}
	}
}

json_value *JsonParse(const json_char *pJson, size_t Length)
{
	json_settings Settings{};
	return JsonParseEx(&Settings, pJson, Length, nullptr);
}

json_value *JsonParseEx(json_settings *pSettings, const json_char *pJson, size_t Length, char *pError)
{
	// 底层解析器会将输入中的 NUL 当成结束标记。
	if(!pJson || std::memchr(pJson, '\0', Length))
	{
		if(pError)
			str_copy(pError, !pJson ? "missing JSON input" : "unexpected NUL in JSON input", json_error_max);
		return nullptr;
	}

	json_settings Settings = *pSettings;
	const auto FreeValue = [&Settings](json_value *pValue) {
		if(Settings.mem_free)
			json_value_free_ex(&Settings, pValue);
		else
			json_value_free(pValue);
	};
	std::unique_ptr<json_value, decltype(FreeValue)> pValue(json_parse_ex(&Settings, pJson, Length, pError), FreeValue);
	if(pValue == nullptr)
	{
		return nullptr;
	}
	if(!JsonValidateUtf8(pValue.get()))
	{
		if(pError)
		{
			str_copy(pError, "invalid utf-8 in string literal", json_error_max);
		}
		return nullptr;
	}
	return pValue.release();
}

const struct _json_value *json_object_get(const json_value *pObject, const char *pIndex)
{
	if(pObject->type != json_object)
		return &json_value_none;

	const size_t IndexLength = std::strlen(pIndex);
	for(unsigned i = 0; i < pObject->u.object.length; ++i)
	{
		const auto &Entry = pObject->u.object.values[i];
		if(Entry.name_length == IndexLength && std::memcmp(Entry.name, pIndex, IndexLength) == 0)
			return Entry.value;
	}

	return &json_value_none;
}

const struct _json_value *json_array_get(const json_value *pArray, int Index)
{
	return &(*pArray)[Index];
}

int json_array_length(const json_value *pArray)
{
	return pArray->u.array.length;
}

const char *json_string_get(const json_value *pString)
{
	return pString->u.string.ptr;
}

int json_int_get(const json_value *pInteger)
{
	return pInteger->type == json_integer ? static_cast<int>(pInteger->u.integer) : 0;
}

int json_boolean_get(const json_value *pBoolean)
{
	return pBoolean->u.boolean != 0;
}

char EscapeJsonChar(char c)
{
	switch(c)
	{
	case '\"': return '\"';
	case '\\': return '\\';
	case '\b': return 'b';
	case '\n': return 'n';
	case '\r': return 'r';
	case '\t': return 't';
	// Don't escape '\f', who uses that. :)
	default: return 0;
	}
}

char *EscapeJson(char *pBuffer, int BufferSize, const char *pString)
{
	dbg_assert(str_utf8_check(pString), "invalid UTF-8 in string");
	dbg_assert(BufferSize > 0, "can't null-terminate the string");
	// Subtract the space for null termination early.
	BufferSize--;

	char *pResult = pBuffer;
	while(BufferSize && *pString)
	{
		char c = *pString;
		pString++;
		char Escaped = EscapeJsonChar(c);
		if(Escaped)
		{
			if(BufferSize < 2)
			{
				break;
			}
			*pBuffer++ = '\\';
			*pBuffer++ = Escaped;
			BufferSize -= 2;
		}
		// Assuming ASCII/UTF-8, "if control character".
		else if((unsigned char)c < 0x20)
		{
			// \uXXXX
			if(BufferSize < 6)
			{
				break;
			}
			// BufferSize 已扣除终止符空间，格式化时加回以保留完整的六字节转义。
			str_format(pBuffer, BufferSize + 1, "\\u%04x", c);
			pBuffer += 6;
			BufferSize -= 6;
		}
		else
		{
			*pBuffer++ = c;
			BufferSize--;
		}
	}
	*pBuffer = 0;
	if(!str_utf8_isstart(*pString))
		str_utf8_fix_truncation(pResult);
	return pResult;
}

const char *JsonBool(bool Bool)
{
	if(Bool)
	{
		return "true";
	}
	else
	{
		return "false";
	}
}
