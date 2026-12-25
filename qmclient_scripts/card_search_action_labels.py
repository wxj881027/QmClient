"""搜索索引中无法从卡片源码自动识别的动作按钮文案例外。

按钮 API 的文案由 check_card_search_index.py 从卡片源码自动提取；
这里只保留仍出现在客户端源码里、但无法从卡片按钮调用参数直接推导的精确文案
（tooltip、数组/三元/变量传参），以及按钮 API 会绘制但并非“动作入口”的标签清单。

维护时：
- 能从按钮调用源码自动提取的文案不要加到这里，checker --strict 会因重复失败；
- 只增删仍存在于客户端源码中、且无法自动推导的精确文案，不要按动词前缀批量匹配。
"""

EXPLICIT_ACTION_BUTTON_LABELS = frozenset({
	"Add function",
	"Add to queue",
	"Apply Changes",
	"Apply a random skin from the queue",
	"Apply a writable preset and edit first",
	"Cancel translation test",
	"Clear Changes",
	"Clear current queue",
	"Clear recent skins",
	"Click to copy the map name",
	"Copy all",
	"Copy name",
	"Copy skin",
	"Copy skin from dummy",
	"Copy skin from player",
	"Create a random skin",
	"Delete this preset",
	"Detect Steam again",
	"Download",
	"Next",
	"Open the directory to add custom skins",
	"Open the directory to add custom themes",
	"Play/Pause",
	"Previous",
	"Random Colors",
	"Reload",
	"Remove from favorites",
	"Remove from queue",
	"Reset IME appearance",
	"Reset pie menu appearance",
	"Retry",
	"Save changes back to this preset",
	"Shuffle skin queue",
	"Stop following",
	"Swap",
	"Test translation",
})

# 按钮 API 也确实会绘制这些文案，但它们不是“动作入口”：它们是分类行、目录入口、
# 选项标签或页签。checker 检测到这些精确文案时不按动作文案处理。
NON_ACTION_BUTTON_LABELS = frozenset({
	"Configuration packages",
	"Demos directory",
	"Dummy",
	"Infinity symbol",
	"Player",
	"Rainbow ring",
	"Videos directory",
})
