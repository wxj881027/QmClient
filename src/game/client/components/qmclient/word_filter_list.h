#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WORD_FILTER_LIST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WORD_FILTER_LIST_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

class IStorage;

namespace QmWordFilterList
{

	constexpr size_t INLINE_CAPACITY = 65536;
	constexpr size_t MAX_FILE_BYTES = 2 * 1024 * 1024;
	constexpr size_t MAX_FILE_WORDS = 100000;

	// 与 qm_block_words_mode 共用取值。
	enum class EWordFilterMode
	{
		REGEX = 0,
		LITERAL,
		BOTH,
	};

	// 文件按行读取，兼容纯文本和 "词语", 格式；解析失败不发布残缺词表。
	bool ParseFile(std::string_view Content, std::vector<std::string> &vWords, std::string &Error) noexcept;
	void ParseInline(const char *pList, std::vector<std::string> &vWords);
	// 返回可直接追加的完整片段（含必要的分隔符）。无新词或容量不足时返回空串。
	std::string ChatAppendChunk(int ClientId, const char *pText, const char *pList, size_t Capacity, const std::vector<std::string> &vFileWords, EWordFilterMode Mode) noexcept;
	bool AppendInlineChunk(char *pList, size_t Capacity, const char *pChunk);
	bool AppendInlineHexChunk(char *pList, size_t Capacity, const char *pChunk) noexcept;
	// 使用现有 cfg 命令格式分段保存，避免超过控制台单行解析容量。
	bool SerializeInline(const char *pList, std::vector<std::string> &vLines) noexcept;

	class CFileList
	{
		std::string m_AttemptedPath;
		std::vector<std::string> m_vWords;
		std::string m_Error;
		uint64_t m_Revision = 1;
		uint64_t m_PublishedStreamerRevision = 0;

	public:
		void Refresh(IStorage *pStorage, const char *pPath, bool Force = false) noexcept;
		bool UpdateFromText(std::string_view Content) noexcept;
		// 只有派生过滤器发布成功才确认本词表修订，失败由后续帧重试。
		bool PublishStreamerWords(bool Force = false) noexcept;
		const std::vector<std::string> &Words() const { return m_vWords; }
		const std::string &Error() const { return m_Error; }
		uint64_t Revision() const { return m_Revision; }
	};

}

#endif
