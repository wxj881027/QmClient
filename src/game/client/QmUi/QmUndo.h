#ifndef GAME_CLIENT_QMUI_QMUNDO_H
#define GAME_CLIENT_QMUI_QMUNDO_H

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <utility>

// 页面级撤销：只记录当前菜单/设置页的非文本破坏性操作（列表删除等）。
// 文本输入自己的历史在 CLineInput 内，二者通过输入事件的消费顺序分流：
// 聚焦输入框先消费 Ctrl+Z/Y，没有历史时再交给页面级撤销。
namespace qm_ui_undo
{
	inline constexpr size_t MAX_ACTIONS = 16;

	struct SAction
	{
		std::string m_Label;
		std::function<bool()> m_Undo;
		std::function<bool()> m_Redo;
	};

	inline uint64_t &PageKey()
	{
		static uint64_t s_PageKey = 0;
		return s_PageKey;
	}

	inline std::deque<SAction> &UndoStack()
	{
		static std::deque<SAction> s_Undo;
		return s_Undo;
	}

	inline std::deque<SAction> &RedoStack()
	{
		static std::deque<SAction> s_Redo;
		return s_Redo;
	}

	inline uint64_t HashPageContext(const std::array<int, 9> &Context)
	{
		uint64_t Hash = 1469598103934665603ull;
		for(const int Value : Context)
		{
			Hash ^= static_cast<uint32_t>(Value);
			Hash *= 1099511628211ull;
		}
		return Hash;
	}

	inline void Clear()
	{
		UndoStack().clear();
		RedoStack().clear();
	}

	inline void ClearRedo()
	{
		RedoStack().clear();
	}

	inline void SetPageKey(uint64_t Key)
	{
		if(PageKey() == Key)
			return;
		PageKey() = Key;
		// 页面切换后旧 lambda 可能捕获已销毁的控件，直接丢弃比“跨页撤销”安全。
		Clear();
	}

	inline void Push(const char *pLabel, std::function<bool()> Undo, std::function<bool()> Redo = {})
	{
		SAction Action;
		Action.m_Label = pLabel != nullptr ? pLabel : "";
		Action.m_Undo = std::move(Undo);
		Action.m_Redo = std::move(Redo);
		UndoStack().push_back(std::move(Action));
		while(UndoStack().size() > MAX_ACTIONS)
			UndoStack().pop_front();
		RedoStack().clear();
	}

	inline bool CanUndo() { return !UndoStack().empty(); }
	inline bool CanRedo() { return !RedoStack().empty(); }

	inline bool Undo(std::string *pLabel = nullptr)
	{
		if(UndoStack().empty() || !UndoStack().back().m_Undo)
			return false;
		if(!UndoStack().back().m_Undo())
			return false;
		SAction Action = std::move(UndoStack().back());
		UndoStack().pop_back();
		if(pLabel != nullptr)
			*pLabel = Action.m_Label;
		if(Action.m_Redo)
			RedoStack().push_back(std::move(Action));
		return true;
	}

	inline bool Redo(std::string *pLabel = nullptr)
	{
		if(RedoStack().empty())
			return false;
		if(!RedoStack().back().m_Redo())
			return false;
		SAction Action = std::move(RedoStack().back());
		RedoStack().pop_back();
		if(pLabel != nullptr)
			*pLabel = Action.m_Label;
		UndoStack().push_back(std::move(Action));
		return true;
	}
} // namespace qm_ui_undo

#endif
