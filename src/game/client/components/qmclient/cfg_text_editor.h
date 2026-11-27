#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_TEXT_EDITOR_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_TEXT_EDITOR_H

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// CFG 文本编辑器的纯逻辑层：只做分行、分类、校验与写回行的收集，
// 不依赖 CUi / IGraphics / CMenus，便于单测直接覆盖边界。
namespace qm_cfg_editor
{
	// 与控制台单行上限同源（qm_bind_editor::MAX_CONFIG_LINE_BYTES）。
	inline constexpr size_t MAX_LINE_BYTES = 16384;

	enum class ELineKind
	{
		BLANK,
		COMMENT,
		BIND,
		UNBIND,
		OTHER,
		INVALID,
	};

	struct SLine
	{
		ELineKind m_Kind = ELineKind::BLANK;
		// bind / unbind 行的键名（含 Ctrl+ / Alt+ 这类前缀），其它行为空。
		std::string m_KeyName;
		// bind 行的命令正文（已还原转义与引号）；unbind 行为空。
		std::string m_Command;
		// 该行引号一直没闭合。
		bool m_UnterminatedQuote = false;
	};

	// 一条可以落到绑定表上的请求；m_Line 从 1 起，便于状态栏直接报行号。
	struct SBindRequest
	{
		size_t m_Line = 0;
		std::string m_KeyName;
		std::string m_Command;
	};

	enum class EIssue
	{
		LINE_TOO_LONG,
		UNTERMINATED_QUOTE,
		TOO_MANY_NESTING,
		MISSING_KEY,
		UNKNOWN_KEY,
	};

	struct SIssueEntry
	{
		size_t m_Line = 0;
		EIssue m_Issue = EIssue::LINE_TOO_LONG;
	};

	// 英文源串，UI 层再过 Localize；新增枚举值必须在这里补一条。
	const char *IssueMessage(EIssue Issue);

	// 按 '\n' 分行并分类；行内 '\r' 会被忽略，空白行与注释不影响分类。
	std::vector<SLine> SplitLines(std::string_view Text);

	// 只收 bind / unbind 行；解析失败的行跳过并写入 pIssues。
	std::vector<SBindRequest> CollectBindRequests(std::string_view Text, std::vector<SIssueEntry> *pIssues = nullptr);

	// 键名是否可识别；返回 false 记为未知键名。
	using FKeyLookup = std::function<bool(std::string_view KeyName)>;

	// 键名 → 绑定槽位。前缀只认 ctrl/alt/shift/gui，与 CBinds::GetBindSlot 同一口径；
	// FindKey 由调用方注入（UI 传 Input()->FindKeyByName，测试传假表）。
	struct SKeySlot
	{
		int m_Key = 0;
		int m_ModifierMask = 0;
		bool Valid() const { return m_Key > 0; }
	};

	using FFindKey = std::function<int(std::string_view KeyName)>;
	SKeySlot ParseKeySlot(std::string_view KeyName, const FFindKey &FindKey);

	// 逐行校验：单行字节上限、引号闭合、bind 嵌套深度、键名是否可识别。
	// Lookup 为空时跳过键名检查（纯文本校验）。
	std::vector<SIssueEntry> Validate(std::string_view Text, const FKeyLookup &Lookup = nullptr);

	// 逻辑行数（与 SplitLines 同一口径：结尾换行之后还有一行空行），至少 1。
	size_t CountLines(std::string_view Text);

	// 光标位置换算成 1 起的行/列（列按字节计），用于底部状态栏。
	void CaretLineColumn(std::string_view Text, size_t CursorOffset, size_t &rLine, size_t &rColumn);

	// 从当前绑定生成初始正文：有命令写 bind 行，没有则写 unbind 行。
	std::string BuildDocument(std::string_view KeyName, std::string_view Command);
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_TEXT_EDITOR_H
