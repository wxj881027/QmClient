#ifndef ENGINE_CLIENT_TEXTURE_SLOT_POOL_H
#define ENGINE_CLIENT_TEXTURE_SLOT_POOL_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace TextureSlotGeneration
{
	// 0 未签发；耗尽后停留在范围外，不回绕到任何旧纹理身份。
	inline std::optional<uint32_t> Take(uint64_t &Next)
	{
		if(Next == 0 || Next > std::numeric_limits<uint32_t>::max())
			return std::nullopt;
		return static_cast<uint32_t>(Next++);
	}
}

// 记录上传到普通二维纹理的非零 alpha 区域。只读最外圈，找到边界就停止。
// 全空对任意缩放和采样级别成立，非空边界只用于能保证放大采样的场景。
struct STextureCoverage
{
	static constexpr size_t MAX_DIMENSION = 1024;
	uint16_t m_Width = 0, m_Height = 0;
	uint16_t m_Left = 0, m_Top = 0, m_Right = 0, m_Bottom = 0;
	bool m_Empty = false;

	static STextureCoverage Inspect(std::span<const uint8_t> Pixels, size_t Width, size_t Height, size_t Stride, bool AllowBounds)
	{
		if(!Width || !Height || Width > MAX_DIMENSION || Height > MAX_DIMENSION ||
			(Stride != 1 && Stride != 2 && Stride != 4) || Pixels.size() != Width * Height * Stride)
			return {};
		// 原生遮罩 R/RA 和普通 RGBA 的透明度均位于每个像素的最后一个字节。
		const auto *pAlpha = Pixels.data() + Stride - 1;
		const auto BlankRow = [&](size_t Y) {
			const auto *pRow = pAlpha + Y * Width * Stride;
			for(size_t X = 0; X < Width; ++X)
				if(pRow[X * Stride])
					return false;
			return true;
		};
		size_t Top = 0;
		while(Top < Height && BlankRow(Top))
			++Top;
		STextureCoverage Result;
		if(Top == Height)
		{
			Result.m_Empty = true;
			return Result;
		}
		if(!AllowBounds)
			return {};
		size_t Bottom = Height;
		while(Bottom > Top + 1 && BlankRow(Bottom - 1))
			--Bottom;
		const auto BlankColumn = [&](size_t X) {
			for(size_t Y = Top; Y < Bottom; ++Y)
				if(pAlpha[(Y * Width + X) * Stride])
					return false;
			return true;
		};
		size_t Left = 0;
		while(Left < Width && BlankColumn(Left))
			++Left;
		size_t Right = Width;
		while(Right > Left + 1 && BlankColumn(Right - 1))
			--Right;
		// 每侧留下两个完整源纹素，覆盖双线性邻域和坐标舍入带。
		const auto Inset = [](size_t Border) { return static_cast<uint16_t>(Border > 2 ? Border - 2 : 0); };
		Result.m_Left = Inset(Left);
		Result.m_Right = Inset(Width - Right);
		Result.m_Top = Inset(Top);
		Result.m_Bottom = Inset(Height - Bottom);
		if(Result.m_Left || Result.m_Right || Result.m_Top || Result.m_Bottom)
		{
			Result.m_Width = static_cast<uint16_t>(Width);
			Result.m_Height = static_cast<uint16_t>(Height);
		}
		return Result;
	}
};

struct STextureSlot
{
	STextureCoverage m_Coverage{};
	int m_NextFree = 0;
	uint32_t m_Generation = 0;
};

// 同一槽位的空闲链和代数一起扩容，分配失败不能发布一半状态。
template<typename TAllocator = std::allocator<STextureSlot>>
class CTextureSlotPool
{
	std::vector<STextureSlot, TAllocator> m_vSlots;
	size_t m_FirstFree = 0;
	uint64_t m_NextGeneration = 1;
	uint64_t m_InvalidationRevision = 1;

	size_t MaxSize() const { return std::min<size_t>(std::numeric_limits<int>::max(), m_vSlots.max_size()); }

	bool Resize(size_t Size)
	{
		if(Size > MaxSize())
			return false;
		try
		{
			m_vSlots.resize(Size);
			return true;
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		catch(const std::length_error &)
		{
			return false;
		}
	}

public:
	explicit CTextureSlotPool(const TAllocator &Allocator = TAllocator()) :
		m_vSlots(Allocator) {}

	int Allocate()
	{
		// 未发布/失败申请的代数也不回收，Reset 不重置发号状态。
		const auto Generation = TextureSlotGeneration::Take(m_NextGeneration);
		if(!Generation)
			return -1;

		if(m_FirstFree == m_vSlots.size())
		{
			const size_t OldSize = m_vSlots.size();
			if(OldSize >= MaxSize() || !Resize(std::min(OldSize == 0 ? size_t{16} : OldSize * 2, MaxSize())))
				return -1;
			for(size_t Index = OldSize; Index < m_vSlots.size(); ++Index)
				m_vSlots[Index].m_NextFree = static_cast<int>(Index + 1);
		}
		const int Id = static_cast<int>(m_FirstFree);
		m_FirstFree = m_vSlots[Id].m_NextFree;
		m_vSlots[Id].m_NextFree = -1;
		m_vSlots[Id].m_Generation = *Generation;
		m_vSlots[Id].m_Coverage = {};
		return Id;
	}

	// Id 必须来自成功的 Allocate；完整代数在本池生命周期内不重用。
	uint32_t Generation(int Id) const { return m_vSlots[Id].m_Generation; }

	// 写端只接受正在签发或已经验证过的槽位。读端也允许未绑定纹理和已归还的旧槽位。
	void SetCoverage(int Id, const STextureCoverage &Coverage) { m_vSlots[Id].m_Coverage = Coverage; }
	const STextureCoverage &Coverage(int Id) const
	{
		static constexpr STextureCoverage Unknown{};
		if(Id < 0 || static_cast<size_t>(Id) >= m_vSlots.size() || m_vSlots[Id].m_NextFree != -1)
			return Unknown;
		return m_vSlots[Id].m_Coverage;
	}

	// 只有归还槽位或重建设备会使已分配的句柄失效，扩容不影响旧句柄。
	uint64_t InvalidationRevision() const { return m_InvalidationRevision; }

	bool IsAllocated(int Id, uint32_t ExpectedGeneration) const
	{
		return Id >= 0 && static_cast<size_t>(Id) < m_vSlots.size() &&
		       m_vSlots[Id].m_NextFree == -1 && Generation(Id) == ExpectedGeneration;
	}

	void Release(int Id, uint32_t ExpectedGeneration)
	{
		if(!IsAllocated(Id, ExpectedGeneration))
			return;
		m_vSlots[Id].m_NextFree = static_cast<int>(m_FirstFree);
		m_FirstFree = Id;
		++m_InvalidationRevision;
	}

	// 调用前旧设备已销毁；即使新容量分配失败，也必须使全部旧句柄失效。
	bool Reset(size_t InitialSize)
	{
		++m_InvalidationRevision;
		const bool Resized = Resize(InitialSize);
		for(size_t Index = 0; Index < m_vSlots.size(); ++Index)
		{
			m_vSlots[Index].m_NextFree = static_cast<int>(Index + 1);
		}
		m_FirstFree = 0;
		return Resized;
	}

	// 命令接管前保留槽位所有权；申请部分失败或退出时自动归还。
	template<size_t Count>
	class CReservation
	{
		CTextureSlotPool *m_pPool;
		std::array<int, Count> m_aIds;
		std::array<uint32_t, Count> m_aGenerations{};
		bool m_Valid = false;

	public:
		explicit CReservation(CTextureSlotPool &Pool) :
			m_pPool(&Pool)
		{
			static_assert(Count > 0);
			m_aIds.fill(-1);
			for(size_t Index = 0; Index < Count; ++Index)
			{
				m_aIds[Index] = Pool.Allocate();
				if(m_aIds[Index] < 0)
					return;
				m_aGenerations[Index] = Pool.Generation(m_aIds[Index]);
			}
			m_Valid = true;
		}
		CReservation(const CReservation &) = delete;
		CReservation &operator=(const CReservation &) = delete;
		~CReservation()
		{
			if(m_pPool != nullptr)
				for(size_t Index = 0; Index < Count; ++Index)
					m_pPool->Release(m_aIds[Index], m_aGenerations[Index]);
		}
		bool IsValid() const { return m_Valid; }
		int Id(size_t Index = 0) const { return m_aIds[Index]; }
		uint32_t Generation(size_t Index = 0) const { return m_aGenerations[Index]; }
		void Commit() { m_pPool = nullptr; }
	};

	template<size_t Count>
	CReservation<Count> Reserve()
	{
		return CReservation<Count>(*this);
	}
};

#endif
