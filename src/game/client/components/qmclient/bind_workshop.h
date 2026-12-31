#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_WORKSHOP_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_WORKSHOP_H

#include <game/client/components/binds.h>
#include <game/client/ui_rect.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class IStorage;

// 指令工坊的纯逻辑层。这里不依赖 CUi、IGraphics 或 CMenus，
// 所有函数都能在 testrunner 里直接调用。
//
// 设计约束（来自 v3 落地图与 2026-11-04 方案）：
// - DDNet 控制台没有 sleep / if / 循环，分号命令同帧执行，所以图的边只表达
//   「同一帧内的顺序」与「状态翻转」，不表达时间先后。
// - 所有写入都先生成 SApplyPlan，UI 层展示 Diff 后才提交，并保留前值用于撤销。
// - 节点/边用整数 ID + 单头开源哈希映射做 O(1) 反查；视口查询走网格桶，
//   不随节点总数线性增长。
namespace qm_bind_workshop
{
	// 分类既做筛选维度也是卡片浏览顺序；ALL 只表示「不过滤」。
	// 这里每加一个分类，CategoryLabel 必须同步加一个显式分支：
	// 标签函数不留 default 兜底，新分类不会静默显示成 All。
	enum class ECategory
	{
		ALL = 0,
		MOVEMENT, // 位移：跳跃、三格水跳、延时跳
		DUMMY, // 分身管理：连接、重置、同步、卡键、自动换锤
		FLYING, // 飞行模式：DF/HDF/PF/3Fly/Shitfly/Hookfly/KOG
		WEAPON, // 武器：切枪、切锤、武器大师
		AIM, // 鼠标与瞄准：灵敏度、cl_mouse_max_distance 体系
		SERVER, // 服务器聊天指令（say /...），会被他人看见
		CAMERA, // 视野与画面表现
		UTILITY, // 杂项：改名、防自杀、AFK、忍者
		NUM,
	};
	enum class EMode
	{
		ONCE,
		HOLD,
		TOGGLE,
	};

	enum class ESource
	{
		BUILTIN,
		IMPORTED,
		USER,
	};

	struct SVariant
	{
		std::string m_Label;
		std::string m_Command;
		std::vector<std::string> m_vTags;
	};

	// ---- 参数模型 ----
	// 一张卡片上的可调项只有两类：触发键（键槽）与数值。数值参数由纯逻辑层
	// 夹紧、步进并替换进命令模板，UI 只负责画 -/值/+ 并把收集到的数字交回来。
	enum class EPresetParamKind
	{
		NONE = 0,
		KEY, // 触发键：键槽，决定 bind 写到哪个键
		NUMBER, // 数值：替换命令模板里的 {token} 或 %d
		NUM,
	};

	// 一张卡最多两个数值参数（灵敏度 + 鼠标距离），参数行按数量平分宽度。
	inline constexpr size_t MAX_PRESET_PARAMS = 2;

	// 一张卡最多几个键槽行：一组动作预设每个变体一行，超出的变体在卡片上截断。
	inline constexpr size_t MAX_PRESET_KEY_ROWS = 8;

	struct SPresetParam
	{
		const char *m_pToken = ""; // 模板占位符里的名字：{sens} / {dist}
		const char *m_pLabel = ""; // Localize 键，步进器标题
		int m_Default = 0;
		int m_Min = 0;
		int m_Max = 0;
		int m_Step = 1;
	};

	// 预设和键的关系：一张卡要么是「几个做法里挑一个」，要么是「一组动作各配一个键」。
	// 判断标准只看变体本身，不看变体数量与描述措辞：
	// - 每个变体都是能各自独立绑定的一条命令 / 一份 cfg（不同动作、不同 cfg、不同提示
	//   文案……玩家会希望它们同时存在），就是 ACTION_SET，一次应用全绑上；
	// - 各变体只是同一件事的不同实现（按住还是切换、同一个开关的开与关、不同键位映射、
	//   简版还是全套、两个视角），只能选一个，是 EXCLUSIVE。
	// 不确定时看反例：三格水跳的右跳 / 左跳 / 提示 / 喊话是四件不同的事，各要一个键；
	// 卡键的开 / 关互相 exec 同一个键，是同开关的两态，只能选一个。
	enum class EBindGrouping
	{
		EXCLUSIVE = 0, // 互斥方案：一次只写一条 bind
		ACTION_SET, // 一组动作：一个动作一个键，一次全部写上
	};

	struct SPreset
	{
		std::string m_Id;
		const char *m_pTitle = ""; // Localize 键，UI 层再翻译
		const char *m_pDescription = "";
		ECategory m_Category = ECategory::UTILITY;
		ESource m_Source = ESource::BUILTIN;
		CBindSlot m_RecommendedSlot = CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
		// 一组动作的每个变体各自的推荐键；为空表示全部沿用 m_RecommendedSlot。
		std::vector<CBindSlot> m_vVariantSlots;
		EBindGrouping m_Grouping = EBindGrouping::EXCLUSIVE;
		std::vector<SVariant> m_vVariants;
		// 数值参数：按顺序对应模板里的 {token}；模板里裸写的 %d 依次吃第 1、2 个。
		std::vector<SPresetParam> m_vParams;
		// 依赖 exec cfg 包：命令本身只是「exec 某文件」，缺文件时绑定是死键。
		// 标记后卡片走「安装并应用」流程：装好内置 cfg 才允许 MakePresetPlan 出计划。
		bool m_RequiresCfg = false;
	};

	// 内置预设：命令原文照抄 DDNet 控制台语法与玩家社区公开写法，
	// 标题与说明是自写的改写文案（站点中文说明有署名，不直接搬）。
	// P0 = 无 cfg 依赖，应用即写 bind；P1 = 需要 cfg 文件，标记 m_RequiresCfg。
	const std::vector<SPreset> &BuiltinPresets();
	const char *CategoryLabel(ECategory Category);
	const char *ModeLabel(EMode Mode);
	const char *SourceLabel(ESource Source);

	// 模式由命令串推断，不让用户手选：含 +toggle / + 前缀 = 按住，
	// 含裸 toggle = 一键切换，其余 = 执行一次。
	EMode InferMode(std::string_view Command);
	bool MatchesQuery(const SPreset &Preset, std::string_view Query, const char *(*pLocalize)(const char *) = nullptr);
	// 查询串非空时跨分类匹配（分类不参与过滤）；查询串为空时按分类过滤。
	// CountCategory 永远只数分类，与查询串无关。
	std::vector<size_t> FilterPresets(const std::vector<SPreset> &vPresets, ECategory Category, std::string_view Query, const char *(*pLocalize)(const char *) = nullptr);
	size_t CountCategory(const std::vector<SPreset> &vPresets, ECategory Category);

	// ---- 应用计划：提交前先看 Diff，撤销靠前值快照 ----
	// 一条 bind 写一个键；「一组动作」预设一次要写好几条，所以计划是列表。
	enum
	{
		APPLY_CONFLICT_NONE = 0,
		// 这个键上本来就绑着别的命令，写下去会把它顶掉（m_Previous 是原内容）。
		APPLY_CONFLICT_OVERWRITE = 1 << 0,
		// 同一份计划里前面的条目已经占了这个键：后写的那条不再进写入序列，
		// 只在 SApplyPlan::m_vSkipped 里留一条记录（先写的生效）。
		APPLY_CONFLICT_DUPLICATE_SLOT = 1 << 1,
	};

	struct SApplyEntry
	{
		CBindSlot m_Slot = CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
		std::string m_Command;
		std::string m_Previous;
		bool m_Overwrite = false;
		// 这一条自己的冲突：多条一起写时逐条查，不会只标第一条。
		int m_Conflicts = APPLY_CONFLICT_NONE;
		// 对应预设的哪个变体：UI 用它在提示里指回具体那一行。
		size_t m_Variant = 0;
	};

	// 同一个键被两个动作占用时，后出现的条目整条不产出（先写的那条生效），
	// 只在这里留一条记录，UI 用它说明「哪一条被跳过」。
	struct SSkippedApplyEntry
	{
		CBindSlot m_Slot = CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
		std::string m_Command;
		size_t m_Variant = 0;
	};

	struct SApplyPlan
	{
		std::vector<SApplyEntry> m_vEntries;
		// 因为重复槽位被丢掉的条目：它们不写，但要让用户看见。
		std::vector<SSkippedApplyEntry> m_vSkipped;
		bool Valid() const { return !m_vEntries.empty(); }
		// 有覆盖冲突，或有条目因为重复槽位被跳过。
		bool HasConflicts() const;
		// 冲突条目数 + 被跳过的条目数（不是冲突标记数）。
		size_t ConflictCount() const;
	};

	// 读某个键上当前的命令；没绑定时返回空串。
	using FBoundCommand = std::function<std::string(const CBindSlot &Slot)>;

	bool IsActionSet(const SPreset &Preset);
	// 一张卡要几个键槽：互斥方案恒为 1，一组动作等于变体数（无变体时也算 1）。
	size_t KeySlotCount(const SPreset &Preset);
	// 变体的默认键：先看 m_vVariantSlots，再看 m_RecommendedSlot。
	CBindSlot RecommendedSlotFor(const SPreset &Preset, size_t VariantIndex);

	// 按预设自己的分组标记生成完整计划：
	// - EXCLUSIVE：只写 VariantIndex 那一条，vSlots 只用到第 0 项；
	// - ACTION_SET：每个变体各写一条，键槽按下标与变体一一对应。
	// 键槽留空（KEY_UNKNOWN）的变体退回它的推荐键；仍然没有键的变体跳过。
	// 任一变体依赖的 cfg 没装好时整份计划为空：不能只写出半套绑定。
	// 冲突逐条记进条目的 m_Conflicts，有冲突也照旧返回完整计划。
	SApplyPlan MakePresetPlan(const SPreset &Preset, size_t VariantIndex, const std::vector<CBindSlot> &vSlots,
		const FBoundCommand &GetBoundCommand, const int *pParamValues = nullptr, size_t NumParamValues = 0,
		bool CfgInstalled = false);

	// ---- 应用撤销：批量还原仍保留本次应用值的键槽 ----
	// 记的是「每条写下去的新值 + 写之前的原值」：原值非空的键还原成原值，
	// 原来没绑的键撤销时解绑（写空串）。
	struct SRestoreEntry
	{
		CBindSlot m_Slot = CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
		std::string m_Command;
		std::string m_AppliedCommand;
		bool m_HadBind = false;
	};

	class CApplyUndo
	{
	public:
		// 只保留最近一次应用：再应用一次就整批换掉旧记录。
		void Record(const SApplyPlan &Plan);
		bool CanUndo() const { return !m_vEntries.empty(); }
		size_t Count() const { return m_vEntries.size(); }
		const std::vector<SRestoreEntry> &Entries() const { return m_vEntries; }
		// 这次应用是否写过这个键：卡片据此显示 Applied 徽标。
		bool Covers(const CBindSlot &Slot) const;
		void Clear() { m_vEntries.clear(); }

	private:
		std::vector<SRestoreEntry> m_vEntries;
	};

	// 空命令用于解绑该槽位。
	using FBinder = std::function<void(const CBindSlot &Slot, const char *pCommand)>;
	// 确认期间槽位有变化时，更新计划并返回 false，等待用户确认新差异。
	bool ApplyPresetPlan(SApplyPlan &Plan, CApplyUndo &Undo, const FBoundCommand &GetBoundCommand, const FBinder &Binder);
	// 跳过后续已改绑的槽位，返回实际请求还原的条数。
	size_t RestoreUndo(const CApplyUndo &Undo, const FBoundCommand &GetBoundCommand, const FBinder &Binder);

	// ---- 参数校验与命令生成（纯逻辑，UI 只调用） ----
	inline constexpr int PARAM_USE_DEFAULT = std::numeric_limits<int>::min();

	int ClampParamValue(const SPresetParam &Param, int Value);
	// Direction 为 +1 / -1；步进结果夹在 [m_Min, m_Max] 内，到边界后不再溢出。
	int StepParamValue(const SPresetParam &Param, int Value, int Direction, int Steps = 1);
	std::array<int, MAX_PRESET_PARAMS> ResolveParamValues(const SPreset &Preset, const int *pValues, size_t Count);
	// 先替换命名 token，再按顺序替换裸写的 %d，因此两种占位符写法都能用。
	std::string ResolveVariantCommand(const SPreset &Preset, size_t VariantIndex, const int *pValues = nullptr, size_t Count = 0);
	// 站点说明里的【方案N】按当前选中变体筛选（N 从 1 起），并去掉 Markdown 记法。
	std::string FormatPresetDescription(std::string_view Description, size_t VariantIndex);
	// 该变体的命令是否只是 exec 一个外部 cfg 文件（命令里出现 "exec "）。
	bool VariantRequiresCfg(const SVariant &Variant);

	// ---- 内置 cfg：落盘路径与 exec 命令 ----
	// 落盘位置 = SAVE 目录（%appdata%/DDNet 这类）下的 qm_bind/ 子目录。exec 走
	// 相对路径，因为 CConsole::ExecuteFileFromCommand 用 IStorage::TYPE_ALL 从
	// SAVE 目录开始找（engine/shared/console.cpp:822-833，storage.cpp:603-614）。
	inline constexpr const char *CFG_FOLDER = "qm_bind";
	// 控制台单行上限：引擎的 INPUT/命令行长度是 255（CFG_MAX_LINE_BYTES），
	// 超过这个长度的行会被截断成半条命令。内置 cfg 逐行按这个数字自检。
	inline constexpr size_t CFG_MAX_LINE_BYTES = 255;

	// 相对 SAVE 的路径：qm_bind/qm_bind_<preset>_<变体>.cfg
	std::string CfgFileName(const SPreset &Preset, size_t VariantIndex);
	// 写进 bind 的命令：exec <相对路径>，与 CfgFileName 逐字一致。
	std::string CfgExecCommand(const SPreset &Preset, size_t VariantIndex);
	bool HasBuiltinCfg(const SPreset &Preset, size_t VariantIndex);
	bool HasCompleteBuiltinCfgSet(IStorage &Storage, const SPreset &Preset);
	// 内置 cfg 正文（纯数据，不读网络）。无内置内容时返回空串。
	std::string BuildCfgContent(const SPreset &Preset, size_t VariantIndex);
	bool SaveCfgFile(IStorage &Storage, const char *pFileName, std::string_view Content, char *pFullPath = nullptr, unsigned FullPathSize = 0, bool ReplaceExisting = true) noexcept;
	// cfg 行约束：单行 <= 255 字节、单条命令里的 bind 嵌套 <= 5 层。
	// 返回第一条越界行号（1 起）；0 表示全部通过。
	size_t FindCfgViolation(std::string_view Content);

	// ---- 键位占用 ----
	// 两档标记都不带「错误」的意思，只是信息：
	//   MULTI_ACTION    —— 一条绑定里串了多个动作；
	//   SHARED_FUNCTION —— 同一个命令还挂在别的物理键上（同键换修饰键不算）。
	// 「同键另有修饰键组合」不算问题——按裸键时走的还是裸键绑定，组合键优先只影响
	// 按着修饰键的那一下，玩家不会因此按不出来，标成「被覆盖」是误报。
	enum
	{
		OCCUPANCY_NONE = 0,
		OCCUPANCY_MULTI_ACTION = 1 << 2, // 一条命令串里串了多个动作
		OCCUPANCY_SHARED_FUNCTION = 1 << 3, // 同一条命令也绑在别的物理键上
	};

	struct SOccupancyEntry
	{
		CBindSlot m_Slot = CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
		std::string m_KeyName;
		std::string m_Command;
		int m_Flags = OCCUPANCY_NONE;
	};

	// 用回调传入绑定读取，避免在纯逻辑层链接 CBinds 实现（testrunner 可以直接单测，
	// 也能用伪造数据覆盖冲突场景）。
	using FGetCommand = std::function<const char *(int Key, int Modifier)>;
	using FGetKeyName = std::function<void(int Key, int Modifier, char *pBuffer, size_t BufferSize)>;

	// 多键 Diff：每条用自己那行的键名（多键计划里写死一个键名的话，
	// 每一行都会是同一个键）。冲突文案不在这里拼，UI 用 ConflictCount 自己地化。
	std::string DescribePlanDiff(const SApplyPlan &Plan, const FGetKeyName &GetKeyName);

	std::vector<SOccupancyEntry> BuildOccupancy(const FGetCommand &GetCommand, const FGetKeyName &GetKeyName);

	// cfg 行约束里的 bind 嵌套上限：设置页与 cfg 文本编辑器共用同一口径。
	inline constexpr int MAX_NESTING_DEPTH = 5;

	// 工坊页的纵向骨架：工具条 / 正文 / 页脚。版式只在这里算一次，UI 层不再
	// 自己连锁 HSplit：HSplitBottom 的 pBottom 拿到的是「被切下来的那条带」，
	// 把剩余区域写进 pBottom 会把正文压成页脚上方的一条细带，卡片于是全部
	// 沉到面板底部、只露出顶边（2026-11 的实际回归）。
	inline constexpr float WORKSHOP_TOOLBAR_HEIGHT = 30.0f;
	inline constexpr float WORKSHOP_FOOTER_HEIGHT = 18.0f;
	inline constexpr float WORKSHOP_BODY_TOP_GAP = 12.0f;
	inline constexpr float WORKSHOP_BODY_BOTTOM_GAP = 8.0f;

	struct SWorkshopLayoutFrame
	{
		CUIRect m_Toolbar{};
		CUIRect m_Body{};
		CUIRect m_Footer{};
	};

	SWorkshopLayoutFrame ResolveWorkshopLayout(const CUIRect &MainView, float UiScale);

	// ---- 卡片版式：底栏两行 ----
	// 第一行 [模式徽标][变体][来源]，第二行 [键槽（吃满剩余宽度）][应用]。
	// 过去的单行版本把三段硬挤进同一行，键槽被压到几十像素，按钮叠在键槽上。
	// 行高与最小宽度都是常量，网格行高（WORKSHOP_CARD_HEIGHT）跟着它们走，
	// 同一行的三张卡片永远等高。
	inline constexpr float WORKSHOP_CARD_HEIGHT = 220.0f;
	inline constexpr float WORKSHOP_MODE_ROW_HEIGHT = 20.0f;
	// 动作行与模式行同高：键槽、应用按钮和上一行的徽标在同一条竖线节奏上。
	// 键槽曾经比模式行高出 8px，卡片底部看起来多出一条更粗的横带。
	inline constexpr float WORKSHOP_ACTION_ROW_HEIGHT = WORKSHOP_MODE_ROW_HEIGHT;
	inline constexpr float WORKSHOP_ROW_GAP = 4.0f;
	inline constexpr float WORKSHOP_ITEM_GAP = 8.0f;
	inline constexpr float WORKSHOP_KEY_SLOT_MIN_WIDTH = 96.0f;
	inline constexpr float WORKSHOP_APPLY_WIDTH = 62.0f;
	inline constexpr float WORKSHOP_APPLY_MIN_WIDTH = 44.0f;
	inline constexpr float WORKSHOP_STEPPER_WIDTH = 88.0f;
	inline constexpr float WORKSHOP_SOURCE_WIDTH = 80.0f;

	// 底栏固定段的纵向占位：参数行 + 模式行 + 键槽行 + 应用行。
	// 瀑布流算卡高和真正的底栏版式必须走同一份算法：两处各写一遍，改一处就一定会有
	// 一次漂移（先前的「量出来的高度」和「画出来的内容」各说各话就是这么来的）。
	struct SWorkshopFooterMetrics
	{
		float m_ActionHeight = 0.0f;
		float m_ModeHeight = 0.0f;
		float m_RowGap = 0.0f;
		float m_ParamHeight = 0.0f;
		// 一组动作的键槽行区总高；互斥方案（单行键槽）为 0，键槽与应用同一行。
		float m_KeyRowsHeight = 0.0f;
		size_t m_NumKeyRows = 0;
		bool m_SteppersStacked = false;
		// 包含行距的底栏总高。
		float Height() const;
	};

	SWorkshopFooterMetrics ResolveWorkshopFooterMetrics(float InnerWidth, size_t NumSteppers, size_t NumKeyRows, float UiScale);

	struct SWorkshopCardFooterRequest
	{
		float m_UiScale = 1.0f;
		float m_ModeBadgeWidth = 0.0f;
		float m_VariantWidth = 0.0f;
		// 应用按钮宽度由 UI 按文案量出来（Install and apply 比 Apply 宽）。
		float m_ApplyWidth = 0.0f;
		size_t m_NumSteppers = 0;
		bool m_ShowKeySlot = true;
		// 键槽行数：互斥方案 1 行（键槽与应用按钮同一行）；一组动作 = 变体数，
		// 每行是 [变体名][键槽]，应用按钮独占底下一行。
		size_t m_NumKeyRows = 1;
		// 变体名列宽：>0 时每行左侧留出这一列写变体名，键槽吃右边剩余宽度。
		float m_KeyLabelWidth = 0.0f;
	};

	struct SWorkshopCardFooter
	{
		// 上方的剩余区域：命令框 + TIP 行都画在这里。
		CUIRect m_CodeArea{};
		CUIRect m_ParamRow{};
		CUIRect m_ModeRow{};
		CUIRect m_ActionRow{};
		CUIRect m_ModeBadge{};
		CUIRect m_VariantButton{};
		CUIRect m_SourceLabel{};
		std::array<CUIRect, MAX_PRESET_PARAMS> m_aSteppers{};
		size_t m_NumSteppers = 0;
		// 键槽行：互斥方案只有第 0 行（与应用按钮同一行，m_KeySlot 就是它）；
		// 一组动作每行一个变体，第 i 行 = [m_aKeyLabels[i]][m_aKeySlots[i]]。
		std::array<CUIRect, MAX_PRESET_KEY_ROWS> m_aKeyLabels{};
		std::array<CUIRect, MAX_PRESET_KEY_ROWS> m_aKeySlots{};
		size_t m_NumKeyRows = 0;
		CUIRect m_KeySlot{};
		CUIRect m_ApplyButton{};
	};

	// 从卡片的内边距区域（已去掉 Padding）底部切出两行（有数值参数时再多一行
	// 步进器，行高与键槽一致）。所有子矩形互不重叠，键槽至少
	// WORKSHOP_KEY_SLOT_MIN_WIDTH*Scale（行宽不够时应用按钮先让到最小宽度）。
	SWorkshopCardFooter ResolveWorkshopCardFooter(const CUIRect &Inner, const SWorkshopCardFooterRequest &Request);

}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_WORKSHOP_H
