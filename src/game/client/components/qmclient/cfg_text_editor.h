#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_TEXT_EDITOR_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_TEXT_EDITOR_H

#include "console_syntax.h"

#include <cstddef>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// CFG 文本与文件树逻辑，不依赖 CUi / IGraphics / CMenus。
namespace qm_cfg_editor
{
	struct SRevision
	{
		std::string m_Text;
		size_t m_Cursor;
		size_t m_Start;
		size_t m_End;
	};

	class CEditHistory
	{
		std::deque<SRevision> m_Revisions;
		size_t m_Index = 0;

	public:
		void Record(std::string_view Text, size_t Cursor, size_t Start, size_t End);
		bool CanStep(bool Redo) const;
		const SRevision *Step(bool Redo);
	};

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
		COMMAND_SYNTAX,
	};

	struct SIssueEntry
	{
		size_t m_Line = 0;
		EIssue m_Issue = EIssue::LINE_TOO_LONG;
		std::optional<QmConsoleSyntax::SDiagnostic> m_Diagnostic;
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

	struct SLineAnalysis
	{
		QmConsoleSyntax::SAnalysis m_Syntax;
		std::vector<SIssueEntry> m_vIssues;
	};

	SLineAnalysis AnalyzeLine(std::string_view Text, size_t Line, const QmConsoleSyntax::SSources &Sources,
		std::optional<size_t> Cursor = std::nullopt);

	// 逻辑行数（与 SplitLines 同一口径：结尾换行之后还有一行空行），至少 1。
	size_t CountLines(std::string_view Text);

	// 光标位置换算成 1 起的行/列（列按 UTF-8 字符计），用于底部状态栏。
	void CaretLineColumn(std::string_view Text, size_t CursorOffset, size_t &rLine, size_t &rColumn);

	inline constexpr size_t MAX_DOCUMENT_BYTES = 64 * 1024;
	inline constexpr const char *DEFAULT_DOCUMENT =
		"# cfg 之间可以互相 exec：一个文件就是一段可嵌套的按键脚本。\n"
		"# 例子：bind h \"exec qm_bind/hammer.cfg\"\n";

	// 位置存 UTF-8 字节偏移，选区方向由固定端和活动端决定。
	struct SSelection
	{
		size_t m_Anchor;
		size_t m_Cursor;
		size_t Start() const { return m_Anchor < m_Cursor ? m_Anchor : m_Cursor; }
		size_t End() const { return m_Anchor < m_Cursor ? m_Cursor : m_Anchor; }
	};

	enum class EEscapeAction
	{
		KEEP_FOCUS,
		CLOSE_COMPLETION,
		CLOSE_TOOL,
		CLOSE_CONFLICT,
		CLEAR_SELECTION,
	};

	EEscapeAction EscapeAction(bool Composing, bool Completion, bool Tool, bool Conflict, SSelection Selection);

	enum class EMove
	{
		HOME,
		END,
		FIRST,
		LAST,
		UP,
		DOWN,
	};

	SSelection MoveCaret(std::string_view Text, SSelection Selection, EMove Move, bool Extend,
		std::optional<size_t> &PreferredColumn, size_t Rows = 1);
	SSelection SelectLines(std::string_view Text, SSelection Selection);
	SSelection SelectWord(std::string_view Text, size_t Cursor);

	enum class ELineEdit
	{
		INDENT,
		UNINDENT,
		DELETE_LINES,
		MOVE_UP,
		MOVE_DOWN,
		COPY_UP,
		COPY_DOWN,
		NEW_LINE,
	};

	struct SEdit
	{
		std::string m_Text;
		SSelection m_Selection;
		size_t m_Excess = 0;
	};

	SEdit Paste(std::string_view Text, SSelection Selection, std::string_view Clipboard);
	SEdit EditLines(std::string_view Text, SSelection Selection, ELineEdit Action);
	SEdit ReplaceMatches(std::string_view Text, SSelection Selection, std::string_view Needle, std::string_view Replacement, bool All);
	std::vector<size_t> FindMatches(std::string_view Text, std::string_view Needle);

	// 从当前绑定生成初始正文：有命令写 bind 行，没有则写 unbind 行。
	std::string BuildDocument(std::string_view KeyName, std::string_view Command);

	struct SCfgTextEdit
	{
		std::string m_Text;
		size_t m_Cursor;
	};

	// CFG 编辑器输入双引号时自动补右侧引号；光标已位于右侧引号前时只跨过它。
	// 光标前的反斜杠为奇数时视为转义输入，只写一个引号。选区交给普通替换语义。
	std::optional<SCfgTextEdit> ApplyQuotePair(std::string_view Text, size_t Cursor,
		size_t SelectionStart, size_t SelectionEnd, size_t Capacity);

	// cfg 落盘目录：与内置预设共用 SAVE 目录下的 qm_bind/，这样 exec 相对路径一致。
	inline constexpr const char *CFG_FOLDER = "qm_bind";

	// 文件名规范化：只留 ASCII 字母数字、下划线、连字符与点，折叠成单个连字符；
	// 补 .cfg 后缀；空串返回空（调用点据此拒绝保存）。
	std::string SanitizeCfgFileName(std::string_view Name);

	// 在指定的库内目录中生成规范化文件名。路径非法时返回空串。
	std::string BuildCfgPath(std::string_view Name, std::string_view Folder = CFG_FOLDER);

	// 路径是否落在本库的 cfg 目录里（拒绝绝对路径、..、反斜杠与其它目录）。
	bool IsOwnedCfgPath(std::string_view Path);

	struct SCfgTreeEntry
	{
		std::string m_Path;
		int m_Depth;
		bool m_IsDirectory;
	};

	// 按目录优先、名称排序列出树节点。路径相对于 SAVE，第一层深度为 1。
	std::vector<SCfgTreeEntry> ScanCfgTree(std::string_view CfgFolderPath);

	// 保留库内引用的完整路径，同时兼容原有的裸文件名引用。
	std::string ExecRefCfgPath(std::string_view RefPath);

	// 判断一条原始引用是否指向指定的库内 cfg。
	bool ExecRefPointsToPath(std::string_view RefPath, std::string_view OwnedPath);

	// 用完整路径生成控制台命令，目录或文件名包含空格等字符时加引号。
	std::string ExecCommandForPath(std::string_view Path);

	// 一行在屏幕上的真实步进（UI 单位）。
	// 必须与 text.cpp 的绘制推进完全同源：DrawY += AlignedFontSize + AlignedLineSpacing，
	// 其中两项都是 round_truncate(值 × PixelScale) / PixelScale。
	// 行号槽、当前行高亮、可视行映射全部用它；用 FontSize + LineSpacing 会逐行漂移。
	// PixelScale <= 0 时按 1 处理（无图形上下文时的兜底）。
	float RowStepFor(float FontSize, float LineSpacing, float PixelScale);

	// 单行字形框高度，不含行距；光标与行号视觉中心用它，行高亮仍占完整行步进。
	float LineHeightFor(float FontSize, float PixelScale);

	// 根据 TextRender 给出的实际字形可见边界，求单行字框在完整行步进中的起点。
	// VisualTop/VisualBottom 均相对于字框顶端；结果夹在字框完整可见的范围内。
	float RowContentInsetFor(float RowStep, float LineHeight, float VisualTop, float VisualBottom);

	// 第 RowIndex 行（按可视行计）的上沿 Y，给定首行起点与滚动偏移。
	// 抽成函数只是为了让「行号与当前行高亮必须同式」这条契约可被单测锁住。
	float RowTopFor(float FirstRowTopY, float ScrollOffsetY, int RowIndex, float RowStep);

	// 一份 cfg 会通过 exec 拉起别的 cfg，这就是「嵌套」：控制台按行顺序展开，
	// 同一文件被 exec 两次就会执行两次，exec 自己就是无限递归。
	struct SExecRef
	{
		// 从 1 起，便于状态栏与行号槽直接对应。
		size_t m_Line = 0;
		// 玩家写的原始目标（未做目录拼装），用于展示与打开。
		std::string m_Path;
		// bind 等嵌套命令只在玩家触发对应按键时执行，不参与立即自递归判断。
		bool m_Deferred = false;
	};

	// 收集正文里所有 exec 的目标，按出现顺序；注释行与引号外的 '#' 之后不计。
	std::vector<SExecRef> CollectExecRefs(std::string_view Text);

	// 正文是否直接或经 bind 引用指定 cfg。
	bool ReferencesCfgPath(std::string_view Text, std::string_view OwnedPath);

	// 是否 exec 了自身：同一份文件自引用一定无限递归，编辑器必须当错误提示。
	bool ExecsItself(std::string_view Text, std::string_view OwnPath);

	// 把每行的局部字节范围映射到整份文档，包括换行所占的字节。
	QmConsoleSyntax::SCompletion CompletionAt(std::string_view Text, size_t Cursor, const QmConsoleSyntax::SSources &Sources);
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_TEXT_EDITOR_H
