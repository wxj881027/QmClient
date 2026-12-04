#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_TEXT_EDITOR_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_TEXT_EDITOR_H

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// CFG 文本与文件树逻辑，不依赖 CUi / IGraphics / CMenus。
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

	// 用完整路径生成控制台命令，目录或文件名包含空格等字符时加引号。
	std::string ExecCommandForPath(std::string_view Path);

	// 一行在屏幕上的真实步进（UI 单位）。
	// 必须与 text.cpp 的绘制推进完全同源：DrawY += AlignedFontSize + AlignedLineSpacing，
	// 其中两项都是 round_truncate(值 × PixelScale) / PixelScale。
	// 行号槽、当前行高亮、可视行映射全部用它；用 FontSize + LineSpacing 会逐行漂移。
	// PixelScale <= 0 时按 1 处理（无图形上下文时的兜底）。
	float RowStepFor(float FontSize, float LineSpacing, float PixelScale);

	// 第 RowIndex 行（按可视行计）的上沿 Y，给定首行起点与滚动偏移。
	// 抽成函数只是为了让「行号与当前行高亮必须同式」这条契约可被单测锁住。
	float RowTopFor(float FirstRowTopY, float ScrollOffsetY, int RowIndex, float RowStep);

	// 光标所在的「词」：字母数字、下划线、连字符、点、斜杠、加号、冒号都算词内字符，
	// 这样 bind Ctrl+、qm_bind/、cl_showhud 都能整段补全。rWordStart 是词首偏移。
	std::string WordAt(std::string_view Text, size_t Cursor, size_t &rWordStart);

	// 补全匹配：候选以当前词开头（不区分大小写）。词为空时不匹配（避免一次列出全部）。
	bool MatchesCompletion(std::string_view Candidate, std::string_view Prefix);

	// 把光标处的词替换成 Suggestion，返回新正文（供 CLineInput::Set 使用）。
	std::string ApplyCompletion(std::string_view Text, size_t WordStart, size_t Cursor, std::string_view Suggestion);

	// 一份 cfg 会通过 exec 拉起别的 cfg，这就是「嵌套」：控制台按行顺序展开，
	// 同一文件被 exec 两次就会执行两次，exec 自己就是无限递归。
	struct SExecRef
	{
		// 从 1 起，便于状态栏与行号槽直接对应。
		size_t m_Line = 0;
		// 玩家写的原始目标（未做目录拼装），用于展示与打开。
		std::string m_Path;
	};

	// 收集正文里所有 exec 的目标，按出现顺序；注释行与引号外的 '#' 之后不计。
	std::vector<SExecRef> CollectExecRefs(std::string_view Text);

	// 是否 exec 了自身：同一份文件自引用一定无限递归，编辑器必须当错误提示。
	bool ExecsItself(std::string_view Text, std::string_view OwnPath);

	// 语法着色区间。m_CharIndex / m_Length 与 STextColorSplit 同口径：按字形计，
	// 不是字节；这样多字节注释不会让后续行的着色整体错位。
	enum class ESyntaxKind
	{
		KEYWORD, // bind / unbind / exec / echo / say / toggle 等控制台动词
		KEY, // bind / unbind 的第二个词：键名（含 Ctrl+ 前缀）
		PATH, // exec 的目标，或任何以 .cfg 结尾的词
		STRING, // 引号包起来的整段
		COMMENT, // 行首 '#' 到行尾
	};

	struct SSyntaxSpan
	{
		size_t m_CharIndex = 0;
		size_t m_Length = 0;
		ESyntaxKind m_Kind = ESyntaxKind::KEYWORD;
	};

	// 按行扫描正文并给出着色区间；跨度不重叠、按出现顺序排列。
	std::vector<SSyntaxSpan> SyntaxSpans(std::string_view Text);
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_CFG_TEXT_EDITOR_H
