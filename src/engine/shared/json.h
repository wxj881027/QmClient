#ifndef ENGINE_SHARED_JSON_H
#define ENGINE_SHARED_JSON_H

#include <engine/external/json-parser/json.h>

#include <cstddef>

// 只读文档独占整棵树，子节点视图在下一次 Parse 或文档销毁前有效。
// 不向 json_value_free 移交节点。需要延长子树寿命时用共享文档的别名指针。
class CJsonDocument
{
public:
	// 按字段验证用于已有逐字段校验及可选字段容错的格式，普通文档使用整树校验。
	enum class EValidation
	{
		FULL,
		BY_FIELD,
	};

	// 外部页分配器必须返回可由 std::free 释放的存储。
	using TAllocate = void *(*)(size_t Size, void *pUser) noexcept;
	explicit CJsonDocument(TAllocate pAllocate = nullptr, void *pUser = nullptr) :
		m_pAllocate(pAllocate), m_pUser(pUser) {}
	~CJsonDocument();
	CJsonDocument(const CJsonDocument &) = delete;
	CJsonDocument &operator=(const CJsonDocument &) = delete;

	[[nodiscard]] const json_value *Parse(const char *pJson, size_t Length, unsigned long MaxMemory,
		char *pError = nullptr, EValidation Validation = EValidation::FULL) &;
	bool AllocationFailed() const { return m_AllocationFailed; }

private:
	struct SPage;
	SPage *m_pPages = nullptr;
	std::byte *m_pNext = nullptr;
	size_t m_Remaining = 0;
	size_t m_PageSize = 1024;
	TAllocate m_pAllocate;
	void *m_pUser;
	bool m_AllocationFailed = false;

	void Release() noexcept;
	void *Reserve(size_t Size) noexcept;
	static void *Allocate(size_t Size, int Zero, void *pUser) noexcept;
};

// 默认校验整棵树；调用方可显式排除一个可选值子树，父对象中的成员名仍会校验。
bool JsonValidateUtf8(const json_value *pRoot, const json_value *pIgnoredValue = nullptr);

json_value *JsonParse(const json_char *pJson, size_t Length);
json_value *JsonParseEx(json_settings *pSettings, const json_char *pJson, size_t Length, char *pError);

const struct _json_value *json_object_get(const json_value *pObject, const char *pIndex);
const struct _json_value *json_array_get(const json_value *pArray, int Index);
int json_array_length(const json_value *pArray);
const char *json_string_get(const json_value *pString);
int json_int_get(const json_value *pInteger);
int json_boolean_get(const json_value *pBoolean);

char EscapeJsonChar(char c);

char *EscapeJson(char *pBuffer, int BufferSize, const char *pString);
const char *JsonBool(bool Bool);

#endif // ENGINE_SHARED_JSON_H
