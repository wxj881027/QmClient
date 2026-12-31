#ifndef ENGINE_CLIENT_GLYPH_ATLAS_H
#define ENGINE_CLIENT_GLYPH_ATLAS_H

#include <base/system.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <memory>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

template<typename TAllocator = std::allocator<std::byte>>
class CGlyphAtlas
{
	struct SSectionKeyHash
	{
		size_t operator()(const std::tuple<size_t, size_t> &Key) const
		{
			// Width and height should never be above 2^16 so this hash should cause no collisions
			return (std::get<0>(Key) << 16) ^ std::get<1>(Key);
		}
	};

	struct SSectionKeyEquals
	{
		bool operator()(const std::tuple<size_t, size_t> &Lhs, const std::tuple<size_t, size_t> &Rhs) const
		{
			return std::get<0>(Lhs) == std::get<0>(Rhs) && std::get<1>(Lhs) == std::get<1>(Rhs);
		}
	};

	struct SSection
	{
		size_t m_X;
		size_t m_Y;
		size_t m_W;
		size_t m_H;

		SSection() = default;

		SSection(size_t X, size_t Y, size_t W, size_t H) :
			m_X(X), m_Y(Y), m_W(W), m_H(H)
		{
		}
	};

	/**
	 * Sections with a smaller width or height will not be created
	 * when cutting larger sections, to prevent collecting many
	 * small, mostly unusable sections.
	 */
	static constexpr size_t MIN_SECTION_DIMENSION = 6;

	/**
	 * Sections with larger width or height will be stored in m_vSections.
	 * Sections with width and height equal or smaller will be stored in m_SectionsMap.
	 * This achieves a good balance between the size of the vector storing all large
	 * sections and the map storing vectors of all sections with specific small sizes.
	 * Lowering this value will result in the size of m_vSections becoming the bottleneck.
	 * Increasing this value will result in the map becoming the bottleneck.
	 */
	static constexpr size_t MAX_SECTION_DIMENSION_MAPPED = 8 * MIN_SECTION_DIMENSION;

	using TSectionAllocator = typename std::allocator_traits<TAllocator>::template rebind_alloc<SSection>;
	using TSections = std::vector<SSection, TSectionAllocator>;
	using TSectionKey = std::tuple<size_t, size_t>;
	using TMapAllocator = typename std::allocator_traits<TAllocator>::template rebind_alloc<std::pair<const TSectionKey, TSections>>;

	size_t m_TextureDimension = 0;
	size_t m_FreeArea = 0;
	TSections m_vSections;
	std::unordered_map<TSectionKey, TSections, SSectionKeyHash, SSectionKeyEquals, TMapAllocator> m_SectionsMap;

	static size_t TextureArea(size_t Dimension)
	{
		dbg_assert(Dimension == 0 || Dimension <= std::numeric_limits<size_t>::max() / Dimension, "Glyph atlas area overflow");
		return Dimension * Dimension;
	}

	void UseSection(TSections &vSource, size_t SourceIndex, size_t Width, size_t Height, int &PosX, int &PosY)
	{
		const SSection Section = vSource[SourceIndex];
		std::array<SSection, 2> aCuts;
		size_t CutCount = 0;
		const auto AddCut = [&](size_t X, size_t Y, size_t W, size_t H) {
			aCuts[CutCount++] = SSection(X, Y, W, H);
		};
		// Create cut sections
		const size_t CutW = Section.m_W - Width;
		const size_t CutH = Section.m_H - Height;
		if(CutW == 0)
		{
			if(CutH >= MIN_SECTION_DIMENSION)
				AddCut(Section.m_X, Section.m_Y + Height, Section.m_W, CutH);
		}
		else if(CutH == 0)
		{
			if(CutW >= MIN_SECTION_DIMENSION)
				AddCut(Section.m_X + Width, Section.m_Y, CutW, Section.m_H);
		}
		else if(CutW > CutH)
		{
			if(CutW >= MIN_SECTION_DIMENSION)
				AddCut(Section.m_X + Width, Section.m_Y, CutW, Section.m_H);
			if(CutH >= MIN_SECTION_DIMENSION)
				AddCut(Section.m_X, Section.m_Y + Height, Width, CutH);
		}
		else
		{
			if(CutH >= MIN_SECTION_DIMENSION)
				AddCut(Section.m_X, Section.m_Y + Height, Section.m_W, CutH);
			if(CutW >= MIN_SECTION_DIMENSION)
				AddCut(Section.m_X + Width, Section.m_Y, CutW, Height);
		}

		// 分桶和扩容可能抛异常；先准备全部目标容量，旧空闲区此时仍完整。
		std::array<TSections *, 2> apDestinations{};
		for(size_t Index = 0; Index < CutCount; ++Index)
		{
			const SSection &Cut = aCuts[Index];
			auto &vDestination = Cut.m_W <= MAX_SECTION_DIMENSION_MAPPED && Cut.m_H <= MAX_SECTION_DIMENSION_MAPPED ? m_SectionsMap.try_emplace(std::make_tuple(Cut.m_W, Cut.m_H), m_vSections.get_allocator()).first->second : m_vSections;
			apDestinations[Index] = &vDestination;
			const size_t Needed = vDestination.size() - (&vDestination == &vSource ? 1 : 0) + 1 + (Index > 0 && apDestinations[0] == &vDestination ? 1 : 0);
			if(Needed > vDestination.capacity())
				vDestination.reserve(std::max(Needed, vDestination.capacity() * 2));
		}

		// 此后只有平凡对象的移动和预留容量内的写入，不再分配。
		vSource.erase(vSource.begin() + SourceIndex);
		// 只计入实际保留的分区，过窄而被丢弃的边条不能用于后续预热。
		m_FreeArea -= Section.m_W * Section.m_H;
		for(size_t Index = 0; Index < CutCount; ++Index)
		{
			apDestinations[Index]->push_back(aCuts[Index]);
			m_FreeArea += aCuts[Index].m_W * aCuts[Index].m_H;
		}
		PosX = static_cast<int>(Section.m_X);
		PosY = static_cast<int>(Section.m_Y);
	}

public:
	explicit CGlyphAtlas(const TAllocator &Allocator = TAllocator()) :
		m_vSections(TSectionAllocator(Allocator)),
		m_SectionsMap(0, SSectionKeyHash(), SSectionKeyEquals(), TMapAllocator(Allocator)) {}

	void Clear(size_t TextureDimension)
	{
		const size_t Area = TextureArea(TextureDimension);
		m_vSections.reserve(1);
		m_TextureDimension = TextureDimension;
		m_FreeArea = Area;
		m_vSections.clear();
		m_vSections.emplace_back(0, 0, m_TextureDimension, m_TextureDimension);
		m_SectionsMap.clear();
	}

	void IncreaseDimension(size_t NewTextureDimension)
	{
		dbg_assert(NewTextureDimension == m_TextureDimension * 2, "New atlas dimension must be twice the old one");
		const size_t AddedArea = TextureArea(NewTextureDimension) - TextureArea(m_TextureDimension);
		// 一次预留全部新分区，分配失败时保留原尺寸和空闲面积。
		const size_t Needed = m_vSections.size() + 3;
		if(Needed > m_vSections.capacity())
			m_vSections.reserve(std::max(Needed, m_vSections.capacity() * 2));
		// Create 3 square sections to cover the new area, add the sections
		// to the beginning of the vector so they are considered last.
		m_vSections.emplace_back(m_TextureDimension, m_TextureDimension, m_TextureDimension, m_TextureDimension);
		m_vSections.emplace_back(m_TextureDimension, 0, m_TextureDimension, m_TextureDimension);
		m_vSections.emplace_back(0, m_TextureDimension, m_TextureDimension, m_TextureDimension);
		std::rotate(m_vSections.rbegin(), m_vSections.rbegin() + 3, m_vSections.rend());
		m_TextureDimension = NewTextureDimension;
		m_FreeArea += AddedArea;
	}

	bool Add(size_t Width, size_t Height, int &PosX, int &PosY)
	{
		if(Width == 0 || Height == 0 || m_TextureDimension < Width || m_TextureDimension < Height)
			return false;

		// Find small section more efficiently by using maps
		if(Width <= MAX_SECTION_DIMENSION_MAPPED && Height <= MAX_SECTION_DIMENSION_MAPPED)
		{
			const auto UseSectionFromMap = [&](size_t CheckWidth, size_t CheckHeight) {
				// 查询不存在的尺寸不应创建空桶，只有实际切出空区时才插入。
				const auto It = m_SectionsMap.find(std::make_tuple(CheckWidth, CheckHeight));
				if(It == m_SectionsMap.end())
					return false;
				TSections &vSections = It->second;
				if(!vSections.empty())
				{
					UseSection(vSections, vSections.size() - 1, Width, Height, PosX, PosY);
					return true;
				}
				return false;
			};

			if(UseSectionFromMap(Width, Height))
				return true;

			for(size_t CheckWidth = Width + 1; CheckWidth <= MAX_SECTION_DIMENSION_MAPPED; ++CheckWidth)
			{
				if(UseSectionFromMap(CheckWidth, Height))
					return true;
			}

			for(size_t CheckHeight = Height + 1; CheckHeight <= MAX_SECTION_DIMENSION_MAPPED; ++CheckHeight)
			{
				if(UseSectionFromMap(Width, CheckHeight))
					return true;
			}

			// We don't iterate sections in the map with increasing width and height at the same time,
			// because it's slower and doesn't noticeable increase the atlas utilization.
		}

		if(m_vSections.empty())
			return false;

		// Check vector for larger section
		size_t SmallestLossValue = std::numeric_limits<size_t>::max();
		size_t SmallestLossIndex = m_vSections.size();
		size_t SectionIndex = m_vSections.size();
		do
		{
			--SectionIndex;
			const SSection &Section = m_vSections[SectionIndex];
			if(Section.m_W < Width || Section.m_H < Height)
				continue;

			const size_t LossW = Section.m_W - Width;
			const size_t LossH = Section.m_H - Height;

			size_t Loss;
			if(LossW == 0)
				Loss = LossH;
			else if(LossH == 0)
				Loss = LossW;
			else
				Loss = LossW * LossH;

			if(Loss < SmallestLossValue)
			{
				SmallestLossValue = Loss;
				SmallestLossIndex = SectionIndex;
				if(SmallestLossValue == 0)
					break;
			}
		} while(SectionIndex > 0);
		if(SmallestLossIndex == m_vSections.size())
			return false; // No usable section found in vector

		// Use the section with the smallest loss
		UseSection(m_vSections, SmallestLossIndex, Width, Height, PosX, PosY);
		return true;
	}

	// 后台逐字形检查可见文本的预留空间，避免每次遍历全部分区和分桶。
	size_t FreeArea() const { return m_FreeArea; }
};

#endif
