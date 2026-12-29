#ifndef GAME_CLIENT_ID_SET_H
#define GAME_CLIENT_ID_SET_H

#include <engine/shared/protocol.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

// 快照、物理登记与呈现共用 [0, MAX_CLIENTS) 内的编号。交集和差集只读写固定长度的位图。
// 迭代保持编号升序，每次递增读取最新位图，允许快练删去当前回链后继续。
class CClientIdSet
{
	static constexpr int WORD_BITS = 64;
	std::array<uint64_t, (MAX_CLIENTS + WORD_BITS - 1) / WORD_BITS> m_aWords{};

	int Next(int Id) const
	{
		if(Id >= MAX_CLIENTS)
			return MAX_CLIENTS;
		size_t Word = Id / WORD_BITS;
		uint64_t Bits = m_aWords[Word] & (~uint64_t{0} << (Id % WORD_BITS));
		while(!Bits)
		{
			if(++Word == m_aWords.size())
				return MAX_CLIENTS;
			Bits = m_aWords[Word];
		}
		return static_cast<int>(Word) * WORD_BITS + std::countr_zero(Bits);
	}

public:
	class CIterator
	{
		friend class CClientIdSet;
		const CClientIdSet *m_pSet;
		int m_Id;
		CIterator(const CClientIdSet *pSet, int Id) :
			m_pSet(pSet), m_Id(Id) {}

	public:
		int operator*() const { return m_Id; }
		bool operator==(const CIterator &) const = default;
		CIterator &operator++()
		{
			m_Id = m_pSet->Next(m_Id + 1);
			return *this;
		}
	};

	// 兼容直接填写 CWorldCore 插槽的服务器和独立物理世界。
	static constexpr CClientIdSet All()
	{
		CClientIdSet Ids;
		Ids.m_aWords.fill(~uint64_t{0});
		if constexpr(MAX_CLIENTS % WORD_BITS != 0)
			Ids.m_aWords.back() = (uint64_t{1} << (MAX_CLIENTS % WORD_BITS)) - 1;
		return Ids;
	}

	// 只读快照按编号顺序分发。需要边遍历边修改的挂接表使用下方的迭代器。
	template<typename F>
	void VisitSnapshot(const F &Visit) const
	{
		for(size_t Word = 0; Word < m_aWords.size(); ++Word)
		{
			const int Base = static_cast<int>(Word) * WORD_BITS;
			uint64_t Bits = m_aWords[Word];
			if(Bits == ~uint64_t{0})
			{
				for(int Id = Base; Id < Base + WORD_BITS; ++Id)
					Visit(Id);
			}
			else
			{
				for(; Bits; Bits &= Bits - 1)
					Visit(Base + std::countr_zero(Bits));
			}
		}
	}

	bool operator==(const CClientIdSet &) const = default;
	CClientIdSet &operator&=(const CClientIdSet &Other)
	{
		for(size_t i = 0; i < m_aWords.size(); ++i)
			m_aWords[i] &= Other.m_aWords[i];
		return *this;
	}

	CClientIdSet &operator|=(const CClientIdSet &Other)
	{
		for(size_t i = 0; i < m_aWords.size(); ++i)
			m_aWords[i] |= Other.m_aWords[i];
		return *this;
	}

	CClientIdSet Without(const CClientIdSet &Excluded) const
	{
		CClientIdSet Result;
		for(size_t i = 0; i < m_aWords.size(); ++i)
			Result.m_aWords[i] = m_aWords[i] & ~Excluded.m_aWords[i];
		return Result;
	}

	CIterator begin() const { return CIterator(this, Next(0)); }
	CIterator end() const { return CIterator(this, MAX_CLIENTS); }
	bool empty() const { return begin() == end(); }
	bool contains(int Id) const
	{
		return Id >= 0 && Id < MAX_CLIENTS && (m_aWords[Id / WORD_BITS] & (uint64_t{1} << (Id % WORD_BITS)));
	}
	size_t count(int Id) const { return contains(Id) ? 1u : 0u; }
	void clear() { m_aWords.fill(0); }
	void insert(int Id)
	{
		if(Id >= 0 && Id < MAX_CLIENTS)
			m_aWords[Id / WORD_BITS] |= uint64_t{1} << (Id % WORD_BITS);
	}
	void erase(int Id)
	{
		if(Id >= 0 && Id < MAX_CLIENTS)
			m_aWords[Id / WORD_BITS] &= ~(uint64_t{1} << (Id % WORD_BITS));
	}
	CIterator erase(CIterator It)
	{
		erase(*It);
		return ++It;
	}
};

#endif
