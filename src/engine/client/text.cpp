/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "deferred_target_readback.h"
#include "font_size_cache.h"
#include "glyph_atlas.h"
#include "glyph_atlas_growth.h"
#include "glyph_lookup_cache.h"
#include "glyph_outline.h"
#include "glyph_render_retry.h"
#include "graphics_buffer_pair.h"
#include "graphics_vertex_budget.h"
#include "qm_font_category.h"
#include "qm_font_collection.h"
#include "qm_font_face_registry.h"
#include "qm_font_file_probe.h"
#include "qm_font_name_match.h"
#include "qm_font_names.h"
#include "qm_font_resource_policy.h"
#include "qm_font_restore.h"
#include "qm_font_scan_job.h"
#include "qm_glyph_geometry.h"
#include "qm_glyph_mesh.h"
#include "qm_glyph_rasterizer.h"
#include "qm_recent_glyphs.h"
#include "qm_system_fonts.h"
#include "qm_video_memory.h"
#include "text_container_pool.h"
#include "text_geometry.h"
#include "text_gradient.h"
#include "text_layout_string.h"
#include "text_sweep.h"
#include "text_utf8_cursor.h"
#include "text_word_cursor.h"

#include <base/hash.h>
#include <base/lock.h>
#include <base/log.h>
#include <base/math.h>
#include <base/system.h>
#include <base/windows.h>

#include <engine/console.h>
#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/components/qmclient/perf_logging.h>

// ft2 texture
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <bitset>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

// 屏幕尚未初始化或尺寸异常时，跳过会触发整数溢出的像素对齐。
static float SafePixelAlign(float Value, float Scale, float Origin)
{
	if(!std::isfinite(Value) || !std::isfinite(Scale) || !std::isfinite(Origin) || Scale <= 0.0f)
		return Value;
	const double PixelValue = (static_cast<double>(Value) - Origin) * Scale;
	const double MinSafe = static_cast<double>(std::numeric_limits<int>::min()) + 1.0;
	const double MaxSafe = static_cast<double>(std::numeric_limits<int>::max()) - 1.0;
	if(!std::isfinite(PixelValue) || PixelValue < MinSafe || PixelValue > MaxSafe)
		return Value;
	return static_cast<float>(Origin + std::round(PixelValue) / Scale);
}

// TClient
static void ReplaceHyphensWithSpaces(char *pStr)
{
	if(pStr == nullptr)
		return;
	while(*pStr)
	{
		if(*pStr == '-')
			*pStr = ' ';
		pStr++;
	}
}

enum
{
	FONT_NAME_SIZE = 128,
};

// 当前正在构建的容器文本。只用于性能诊断，不参与排版逻辑。
static thread_local const char *g_pQmCurrentRasterText = nullptr;

struct SGlyph
{
	using EState = EQmGlyphState;
	EState m_State = EState::UNINITIALIZED;

	int m_FontSize;
	bool m_Nameplate = false;
	bool m_HasQueuedMetrics = false;
	FT_Face m_Face;
	int m_Chr;
	FT_UInt m_GlyphIndex;

	// these values are scaled to the font size
	// width * font_size == real_size
	float m_Width;
	float m_Height;
	float m_CharWidth;
	float m_CharHeight;
	float m_OffsetX;
	float m_OffsetY;
	float m_AdvanceX;
	// 名牌排版使用未 hinting 的度量，不把位图取整和描边留白计入布局。
	float m_LayoutWidth;
	float m_LayoutBearingX;

	float m_aUVs[4];

	bool HasMetricsOnly() const
	{
		return m_State == EState::MEASURED || (m_State == EState::QUEUED && m_HasQueuedMetrics);
	}
};

// 尚未光栅化的测量结果只依赖实际用到的冷字形。unordered_map 扩容不移动元素，
// 只有图集清空会销毁字形，所以查验指针之前必须先核对图集代次。
struct SGlyphMetricDependencies
{
	// 普通标签不分配。多语言说明可能有几十个尚未光栅化的不同字形，
	// 超过内联空间时按需扩展；容量或分配不足则放弃缓存本次测量。
	static constexpr size_t MAX_GLYPHS = 128;
	std::array<const SGlyph *, 16> m_apGlyphs{};
	std::unique_ptr<const SGlyph *[]> m_ppExtended;
	size_t m_Count = 0;

	void Observe(const SGlyph *pGlyph) noexcept
	{
		if(m_Count > MAX_GLYPHS)
			return;
		auto **ppGlyphs = m_ppExtended ? m_ppExtended.get() : m_apGlyphs.data();
		for(size_t i = 0; i < m_Count; ++i)
			if(ppGlyphs[i] == pGlyph)
				return;
		if(m_Count == m_apGlyphs.size())
		{
			m_ppExtended.reset(new(std::nothrow) const SGlyph *[MAX_GLYPHS]);
			if(!m_ppExtended)
			{
				m_Count = MAX_GLYPHS + 1;
				return;
			}
			std::copy(m_apGlyphs.begin(), m_apGlyphs.end(), m_ppExtended.get());
			ppGlyphs = m_ppExtended.get();
		}
		if(m_Count < MAX_GLYPHS)
			ppGlyphs[m_Count] = pGlyph;
		++m_Count;
	}

	bool Current() const
	{
		if(m_Count > MAX_GLYPHS)
			return false;
		const auto *ppGlyphs = m_ppExtended ? m_ppExtended.get() : m_apGlyphs.data();
		for(size_t i = 0; i < m_Count; ++i)
			if(!ppGlyphs[i]->HasMetricsOnly())
				return false;
		return true;
	}

	void Merge(const SGlyphMetricDependencies &Other)
	{
		if(Other.m_Count > MAX_GLYPHS)
		{
			m_Count = MAX_GLYPHS + 1;
			return;
		}
		const auto *ppGlyphs = Other.m_ppExtended ? Other.m_ppExtended.get() : Other.m_apGlyphs.data();
		for(size_t i = 0; i < Other.m_Count; ++i)
			Observe(ppGlyphs[i]);
	}
};

struct SGlyphKeyHash
{
	size_t operator()(const std::tuple<FT_Face, int, int, bool> &Key) const
	{
		size_t Hash = 17;
		Hash = Hash * 31 + std::hash<FT_Face>()(std::get<0>(Key));
		Hash = Hash * 31 + std::hash<int>()(std::get<1>(Key));
		Hash = Hash * 31 + std::hash<int>()(std::get<2>(Key));
		Hash = Hash * 31 + std::hash<bool>()(std::get<3>(Key));
		return Hash;
	}
};

struct SGlyphKeyEquals
{
	bool operator()(const std::tuple<FT_Face, int, int, bool> &Lhs, const std::tuple<FT_Face, int, int, bool> &Rhs) const
	{
		return std::get<0>(Lhs) == std::get<0>(Rhs) && std::get<1>(Lhs) == std::get<1>(Rhs) && std::get<2>(Lhs) == std::get<2>(Rhs) && std::get<3>(Lhs) == std::get<3>(Rhs);
	}
};

// 后台字形任务只负责 FreeType 光栅化和描边扩张；图集分配、CPU 图集写入和
// GPU 脏区记录全部回主线程。可见文本永远不会等待这个队列。
enum class EQmGlyphPrewarmResult
{
	READY,
	QUEUED,
	UNSUPPORTED,
	RETRY,
	REJECTED,
};

struct SQmGlyphWorkerResult
{
	std::tuple<FT_Face, int, int, bool> m_Key;
	uint64_t m_Generation = 0;
	EQmGlyphRenderResult m_Status = EQmGlyphRenderResult::RETRY;
	SQmGlyphBitmap m_Bitmap;
	SQmGlyphMesh m_Geometry;
	bool m_HasGeometry = false;
	bool m_WasGpuGeometry = false;
	double m_RasterizeMs = 0.0;
};

using FontDataMap = std::unordered_map<FT_Face, std::pair<const FT_Byte *, FT_Long>>;

struct SQmGlyphWorkerState
{
	std::mutex m_Mutex;
	std::condition_variable m_Idle;
	std::vector<SQmGlyphWorkerResult> m_vResults;
	std::atomic<int> m_ActiveJobs{0};
	std::atomic<uint64_t> m_Generation{1};
	std::atomic<bool> m_HasResults{false};
	// 丢失任意结果都要撤销对应代际，否则字形可能永久停留在 QUEUED。
	std::atomic<bool> m_ResultOverflow{false};

	bool Current(uint64_t Generation) const { return m_Generation.load(std::memory_order_relaxed) == Generation; }
	int ActiveJobs() const { return m_ActiveJobs.load(std::memory_order_acquire); }
	void JobStarted() { m_ActiveJobs.fetch_add(1, std::memory_order_relaxed); }

	void JobFinished()
	{
		if(m_ActiveJobs.fetch_sub(1, std::memory_order_acq_rel) == 1)
		{
			const std::lock_guard<std::mutex> Lock(m_Mutex);
			m_Idle.notify_all();
		}
	}

	void WaitIdle()
	{
		std::unique_lock<std::mutex> Lock(m_Mutex);
		m_Idle.wait(Lock, [this] { return ActiveJobs() == 0; });
	}

	void PushResults(std::span<SQmGlyphWorkerResult> Results) noexcept
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		if(!Current(Results.front().m_Generation))
			return;
		try
		{
			m_vResults.insert(m_vResults.end(), std::make_move_iterator(Results.begin()), std::make_move_iterator(Results.end()));
			m_HasResults.store(true, std::memory_order_release);
		}
		catch(...)
		{
			m_ResultOverflow.store(true, std::memory_order_release);
		}
	}

	bool ConsumeResultOverflow() noexcept
	{
		return m_ResultOverflow.load(std::memory_order_acquire) && m_ResultOverflow.exchange(false, std::memory_order_acq_rel);
	}

	void Reset(uint64_t Generation)
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		m_Generation.store(Generation, std::memory_order_relaxed);
		m_vResults.clear();
		m_HasResults.store(false, std::memory_order_relaxed);
		m_ResultOverflow.store(false, std::memory_order_relaxed);
	}

	// 主线程保留未消费的尾部。交换两个可复用缓冲区，锁内不再搬移或回填积压结果。
	bool TakeResults(std::vector<SQmGlyphWorkerResult> &vOutput)
	{
		if(!m_HasResults.load(std::memory_order_acquire))
			return false;
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		m_vResults.swap(vOutput);
		m_HasResults.store(false, std::memory_order_relaxed);
		return !vOutput.empty();
	}
};

class CQmGlyphRasterJob final : public IJob
{
	std::shared_ptr<SQmGlyphWorkerState> m_pState;
	std::vector<SQmGlyphWorkerTask> m_vTasks;

public:
	CQmGlyphRasterJob(std::shared_ptr<SQmGlyphWorkerState> pState, std::span<SQmGlyphWorkerTask> Tasks) :
		IJob(EPriority::BACKGROUND), m_pState(std::move(pState))
	{
		m_vTasks.reserve(Tasks.size());
		for(auto &Task : Tasks)
			m_vTasks.push_back(std::move(Task));
		m_pState->JobStarted();
	}

	~CQmGlyphRasterJob() override
	{
		m_pState->JobFinished();
	}

	std::span<const SQmGlyphWorkerTask> Tasks() const { return m_vTasks; }

private:
	void Run() override
	{
		const uint64_t Generation = m_vTasks.front().m_Generation;
		if(!m_pState->Current(Generation))
			return;
		// 小批量发布，首批完成即可供帧末消费，不必等待整份任务。
		std::array<SQmGlyphWorkerResult, 8> aResults;
		size_t Buffered = 0;
		const auto Publish = [&](SQmGlyphWorkerResult &&Result) {
			aResults[Buffered++] = std::move(Result);
			if(Buffered == aResults.size())
			{
				m_pState->PushResults(aResults);
				Buffered = 0;
			}
		};
		size_t Index = 0;
		try
		{
			CQmGlyphRasterizer Rasterizer;
			for(; Index < m_vTasks.size() && m_pState->Current(Generation); ++Index)
			{
				const SQmGlyphWorkerTask &Task = m_vTasks[Index];
				SQmGlyphWorkerResult Result;
				Result.m_Key = Task.m_Key;
				Result.m_Generation = Generation;
				Result.m_WasGpuGeometry = Task.m_GpuGeometry;
				const auto Start = time_get_nanoseconds();
				if(Task.m_GpuGeometry)
				{
					SQmGlyphGeometry Geometry;
					Result.m_Status = Rasterizer.RasterizeGeometry(Task, Geometry);
					if(Result.m_Status == EQmGlyphRenderResult::SUCCESS && !Result.m_Geometry.Compile(Geometry))
						Result.m_Status = EQmGlyphRenderResult::UNSUPPORTED;
					Result.m_HasGeometry = Result.m_Status == EQmGlyphRenderResult::SUCCESS;
				}
				else
					Result.m_Status = Rasterizer.Rasterize(Task, Result.m_Bitmap);
				Result.m_RasterizeMs = std::chrono::duration<double, std::milli>(time_get_nanoseconds() - Start).count();
				Publish(std::move(Result));
			}
		}
		catch(...)
		{
			// 分配失败也要为未处理的 key 发布 RETRY。
			for(; Index < m_vTasks.size() && m_pState->Current(Generation); ++Index)
			{
				SQmGlyphWorkerResult Result;
				Result.m_Key = m_vTasks[Index].m_Key;
				Result.m_Generation = Generation;
				Publish(std::move(Result));
			}
		}
		if(Buffered != 0)
			m_pState->PushResults(std::span(aResults).first(Buffered));
	}
};

class CGlyphMap
{
public:
	enum
	{
		FONT_TEXTURE_FILL = 0, // the main text body
		FONT_TEXTURE_OUTLINE, // the text outline
		NUM_FONT_TEXTURES,
	};

private:
	FT_Library m_FTLibrary = nullptr;
	/**
	 * The initial dimension of the atlas textures.
	 *
	 * QmClient: 提高到 4096 (16 MB per texture; NUM_FONT_TEXTURES=2 → 33 MB total，
	 * 单通道 alpha 纹理)。
	 * 历史：1024 → 2048 消除了设置页首帧扩容（中文常用字集 ~3500 字）。
	 * 4096 是低显存/核显回退值，容纳约 16000 字形。实测完整设置页 + 语言
	 * 列表仍会把它挤满，运行时 IncreaseGlyphMapSize 会复制 128 MiB 并全量
	 * 重传，日志中单帧达到 73.7 ms。独显预算 >= 2048 MiB 时改为从 8192
	 * 起步（显存约 128 MiB + CPU 镜像 128 MiB），把扩容成本移到首帧前；
	 * 低显存仍保持 4096，避免常驻显存翻四倍。
	 */
	static constexpr int INITIAL_ATLAS_DIMENSION = 4096;

	/**
	 * The maximum dimension of the atlas textures.
	 * Results in 256 MB of memory being used per texture.
	 */
	static constexpr int MAXIMUM_ATLAS_DIMENSION = QM_MAX_GLYPH_ATLAS_DIMENSION;

	/**
	 * The minimum supported font size.
	 */
	static constexpr int MIN_FONT_SIZE = 6;

	/**
	 * The maximum supported font size.
	 *
	 * 字形按「物理像素」光栅化（ActualSize = FontSize × 屏幕缩放），4K 窗口 4 倍
	 * 超采样时名字牌需要 ~300px 的字形；旧上限 128 会把更大的请求截断，
	 * 再用放大的字形贴图去画——这正是成片里 ID 马赛克的来源。
	 */
	static constexpr int MAX_FONT_SIZE = 512;

	/**
	 * White square to indicate missing glyph.
	 */
	static constexpr int REPLACEMENT_CHARACTER = 0x25a1;

	IGraphics *m_pGraphics;
	IEngine *m_pEngine;
	IGraphics *Graphics() { return m_pGraphics; }

	// Atlas textures and data
	IGraphics::CTextureHandle m_aTextures[NUM_FONT_TEXTURES];
	// Width and height are the same, all font textures have the same dimensions
	size_t m_TextureDimension = INITIAL_ATLAS_DIMENSION;
	// Keep the full texture data, because OpenGL doesn't provide texture copying
	std::unique_ptr<uint8_t[]> m_apTextureData[NUM_FONT_TEXTURES];
	CGlyphAtlas<> m_TextureAtlas;
	CQmGlyphRasterScratch m_GlyphRasterScratch;
	CQmGlyphRenderRetry m_GlyphRenderRetry;
	std::unordered_map<std::tuple<FT_Face, int, int, bool>, SGlyph, SGlyphKeyHash, SGlyphKeyEquals> m_Glyphs;
	// QmClient: 近期字形命中的直接索引。字形表在热路径上被按 (face, chr, size) 反复查询，
	// 这里用固定容量、零分配的缓存挡掉大部分哈希查找；冲突只导致回落到原查找路径。
	CQmGlyphLookupCache<SGlyph> m_GlyphLookupCache;
	// 字号、名牌轮廓及排队状态不会改变正文的字符映射。预览和图标预设使用
	// 不同的回退顺序，直接绕过这张表，切换预览时仍保留正文的命中。
	struct SResolvedCharacter
	{
		int m_Character = 0;
		FT_UInt m_Index = 0;
		FT_Face m_Face = nullptr;
	};
	std::array<SResolvedCharacter, 1024> m_aDefaultCharacters{};
	// 排版探测和实际绘制常连续请求同一对字形。字形表只在 Clear 时整体失效，
	// unordered_map 扩容保留元素地址，地址比较同时区分字体、字号和名牌配置。
	struct SKerningPair
	{
		const SGlyph *m_pLeft = nullptr;
		const SGlyph *m_pRight = nullptr;
		vec2 m_Offset{};
	};
	std::array<SKerningPair, 512> m_aKerningPairs{};
	// QmClient: 记录最近一次成功的 FT_Set_Pixel_Sizes(Face, Size)，避免同一 face
	// 在同一字号上每帧重复设置；绕过该入口的调用必须显式失效。
	mutable CQmFontSizeCache m_FacePixelSizeCache;

	// QmClient: 最近缓存未命中（需要光栅化）的字形 (Chr, FontSize)，供菜单在关闭时的
	// 空闲帧分帧预热，避免下次打开菜单时一次性光栅化上百个字形造成掉帧；集合会持久化，
	// 使重启客户端后的第一次打开也能命中缓存。
	QmRecentGlyphs::CCollection m_RecentGlyphs;
	bool m_QmTraceFirstCjkGlyph = true;

	// Font faces
	FT_Face m_DefaultFace = nullptr;
	FT_Face m_IconFace = nullptr;
	FT_Face m_IconRegularFace = nullptr;
	FT_Face m_IconBoldFace = nullptr;
	FT_Face m_IconLightFace = nullptr;
	FT_Face m_IconFillFace = nullptr;
	FT_Face m_VariantFace = nullptr;
	FT_Face m_SelectedFace = nullptr;
	FT_Face m_PreviewFace = nullptr;
	int m_CustomFontWeight = 400;
	// 中文/中日韩分类面的独立可变字重；分类面未设置或与默认面重合时不用此值。
	int m_QmCjkCustomFontWeight = 400;
	// 每个字体面的可变字重轴缓存：fvar 表解析开销大，且字重坐标未变化时
	// 不应重复写入，更不能反复清空整个字形图集（下拉框预览每帧多次切换字体面）。
	// collection 在 CGlyphMap 销毁后释放，借用的 face 可安全地按指针作键。
	struct SQmFaceWeightState
	{
		bool m_Initialized = false;
		bool m_HasWeightAxis = false;
		int m_WeightAxisIndex = -1;
		FT_Fixed m_WeightMin = 0;
		FT_Fixed m_WeightMax = 0;
		std::vector<FT_Fixed> m_vAppliedCoords;
	};
	std::unordered_map<FT_Face, SQmFaceWeightState> m_FaceWeightStates;
	std::vector<FT_Face> m_vFallbackFaces;
	// 分类字体面：中文/图标符号可由用户单独指定，字形解析时按字符分类优先尝试。
	// nullptr 表示该分类未设置，直接走原有回退链。
	FT_Face m_QmCjkFace = nullptr;
	FT_Face m_QmIconsFace = nullptr;
	// QmClient: 字体商店预览 face（未安装字体的临时加载面）。face 会话内不释放，
	// 指针作键安全；仅用于商店卡片渲染，不得进入字体族选择列表。
	CQmFontFaceRegistry m_Faces;
	CQmFontFaceLookupCache m_QmFaceLookupCache;
	CQmFontFaceLookupCache m_QmFamilyLookupCache;
	std::shared_ptr<uint64_t> m_pGlyphAtlasRevision = std::make_shared<uint64_t>(1);
	uint64_t m_UnsettledMeasurements = 0;
	SGlyphMetricDependencies *m_pMeasuredGlyphs = nullptr;
	std::bitset<MAX_FONT_SIZE + 1> m_QmNameplateGlyphSizes;
	size_t m_QmNameplateGlyphCount = 0;
	int m_QmNameplateFrameGlyphNew = 0;
	double m_QmNameplateFrameRasterizeMs = 0.0;
	int m_QmPerfGlyphNew = 0;
	int m_QmPerfGlyphUploads = 0;
	double m_QmPerfGlyphRasterizeMs = 0.0;
	std::unordered_map<int, int> m_QmPerfSyncRasterSizes;
	std::unordered_map<int, std::string> m_QmPerfSyncRasterSamples;
	double m_QmPerfGlyphUploadMs = 0.0;
	// 填充和描边占据相同的图集区域，共享脏区表。每个区域按纹理独立确认。
	static constexpr unsigned ALL_FONT_TEXTURES = (1u << NUM_FONT_TEXTURES) - 1;
	struct SQmPendingGlyphUpload
	{
		int m_Left, m_Top, m_Right, m_Bottom;
		unsigned m_Textures;
		uint32_t m_Pixels;

		uint64_t Area() const { return static_cast<uint64_t>(m_Right - m_Left) * (m_Bottom - m_Top); }
	};
	static_assert(static_cast<uint64_t>(MAXIMUM_ATLAS_DIMENSION) * MAXIMUM_ATLAS_DIMENSION <= std::numeric_limits<uint32_t>::max());
	std::vector<SQmPendingGlyphUpload> m_vQmPendingGlyphUploads;
	unsigned m_FullGlyphUploads = 0;
	bool m_QmGlyphUploadFailed = false;
	int m_QmPerfGlyphUploadBatches = 0;
	double m_QmPerfGlyphUploadBatchMs = 0.0;
	// 图集扩容是整表重建 + 全量上传，必须能从日志里直接区分它和普通冷字形。
	int m_QmAtlasGrowths = 0;
	// 冷字形热力图：只在缺字路径记录，键为 (FontSize << 32) | Chr，容量有上限。
	std::unordered_map<uint64_t, uint32_t> m_QmGlyphMissHeat;
	// 全量字形使用热力图：记录实际进入文本容器的字符和光栅化字号，
	// 与 miss 热力图分开，避免把“测量宽度”或“预热请求”混进可见覆盖统计。
	std::unordered_map<uint64_t, uint32_t> m_QmGlyphUseHeat;
	uint64_t m_QmGlyphUseTotal = 0;
	// 后台光栅化队列。pending key 只由主线程维护；worker 结果带 generation，
	// 图集清理或字体状态换代后旧结果直接丢弃。
	static constexpr size_t QM_MAX_PENDING_GLYPH_TASKS = QM_GLYPH_WORKER_PENDING_CAPACITY;
	static constexpr size_t QM_GLYPH_JOB_BATCH = 32;
	// 后台预热不能挤占文件/网络任务，也不能让 job pool 排满后拖慢主线程发布。
	// 每帧最多提交 2 批，同时最多 4 个批次在 worker 中运行。
	static constexpr int QM_MAX_GLYPH_SUBMIT_BATCHES_PER_FRAME = 2;
	static constexpr int QM_MAX_ACTIVE_GLYPH_JOBS = 4;
	bool m_QmGlyphPrewarmBurst = false;
	std::shared_ptr<SQmGlyphWorkerState> m_pQmGlyphWorkerState = std::make_shared<SQmGlyphWorkerState>();
	std::unordered_map<std::tuple<FT_Face, int, int, bool>, uint64_t, SGlyphKeyHash, SGlyphKeyEquals> m_QmPendingGlyphTasks;
	std::vector<SQmGlyphWorkerTask> m_vQmPendingGlyphTasks;
	size_t m_QmPendingGlyphHead = 0;
	std::vector<SQmGlyphWorkerResult> m_vQmReadyGlyphs;
	size_t m_QmReadyGlyphHead = 0;
	uint64_t m_QmGlyphGeneration = 1;
	int m_QmPerfGlyphWorkerQueued = 0;
	int m_QmPerfGlyphWorkerCompleted = 0;
	int m_QmPerfGlyphWorkerJobs = 0;
	int m_QmPerfGlyphWorkerOverflows = 0;
	double m_QmPerfGlyphWorkerRasterizeMs = 0.0;
	double m_QmPerfGlyphWorkerApplyMs = 0.0;
	// 工作线程生成局部三角网格。主线程排版后直接提交，读回和图集写入只保存度量。
	struct SQmGpuPreparedGlyph
	{
		std::tuple<FT_Face, int, int, bool> m_Key;
		uint64_t m_Generation = 0;
		SQmGlyphMesh m_Geometry;
	};
	struct SQmGpuPlacement
	{
		std::tuple<FT_Face, int, int, bool> m_Key;
		uint64_t m_Generation = 0;
		int m_X = 0;
		int m_Y = 0;
		SQmGlyphMetrics m_Geometry;
	};
	class CGlyphMaskJob final : public IJob
	{
	public:
		COwnedImage m_Pixels;
		CQmGpuGlyphMasks m_Masks;
		bool m_Ready = false;
		CGlyphMaskJob() : IJob(EPriority::BACKGROUND) { Abortable(true); }

	private:
		void Run() override
		{
			const auto &Image = m_Pixels.Image();
			if(Image.m_Format == CImageInfo::FORMAT_RGBA && Image.m_Width <= CQmGpuGlyphMasks::DIM * CQmGpuGlyphMasks::SCALE &&
				Image.m_Height <= CQmGpuGlyphMasks::DIM * CQmGpuGlyphMasks::SCALE)
			{
				m_Ready = m_Masks.Prepare(Image.m_pData, static_cast<int>(Image.m_Width), static_cast<int>(Image.m_Height),
					[this] { return State() == STATE_ABORTED; });
			}
			m_Pixels.Image().Free();
		}
	};

	struct SQmGpuBatch
	{
		IGraphics::CRenderTargetHandle m_Target;
		uint64_t m_WriteRevision = 0;
		CDeferredTargetReadback m_Readback;
		std::vector<SQmGpuPlacement> m_vPlacements;
		CImageInfo m_Image;
		bool Active() const { return m_Readback.Pending() || m_Image.m_pData != nullptr; }
	};
	// 一批等待 GPU 交付，另一批准备或写入图集。只有图集线程能查询字体与代次。
	struct SQmGlyphUpload
	{
		std::shared_ptr<CGlyphMaskJob> m_pJob;
		std::vector<SQmGpuPlacement> m_vPlacements;
		size_t m_ApplyIndex = 0;

		void Reset()
		{
			if(m_pJob && !m_pJob->Finished())
				m_pJob->Abort();
			m_pJob.reset();
			m_vPlacements.clear();
			m_ApplyIndex = 0;
		}
	};
	SQmGlyphUpload m_QmGlyphUpload;
	static constexpr int QM_GPU_TARGET_DIM = CQmGpuGlyphMasks::DIM;
	static constexpr int QM_GPU_SUPERSAMPLE = CQmGpuGlyphMasks::SCALE;
	static constexpr size_t QM_GPU_MAX_BATCH_GLYPHS = CQmGpuGlyphMasks::MAX_CELLS;
	static constexpr size_t QM_GPU_MAX_BATCH_TRIANGLES = SQmGlyphMesh::MAX_TRIANGLES;
	static constexpr size_t QM_GPU_MAX_PREPARED_GLYPHS = QM_GLYPH_WORKER_PENDING_CAPACITY;
	using TReadyGlyphs = CQmGlyphReadyQueue<SQmGpuPreparedGlyph>;
	TReadyGlyphs m_QmGpuPreparedGlyphs;
	SQmGpuBatch m_QmGpuBatch;
	bool m_QmGpuRasterUnsupportedLogged = false;
	int m_QmPerfGpuBatches = 0;
	int m_QmPerfGpuGlyphs = 0;
	int m_QmPerfGpuReadbacks = 0;
	int m_QmPerfGpuFallbacks = 0;
	struct SQmGlyphBenchmark
	{
		static constexpr int FIRST = 0x4E00;
		static constexpr int COUNT = 256;
		static constexpr int SIZE = 22;
		std::array<FT_Face, COUNT> m_aFaces{};
		std::chrono::nanoseconds m_Start{};
		uint64_t m_Generation = 0;
		int m_Mode = 0;
		int m_GpuGlyphs = 0;
		int m_GpuFallbacks = 0;
		int m_WorkerJobs = 0;

		bool Contains(const SGlyph &Glyph) const
		{
			return !Glyph.m_Nameplate && Glyph.m_FontSize == SIZE && Glyph.m_Chr >= FIRST && Glyph.m_Chr < FIRST + COUNT &&
			       Glyph.m_Face == m_aFaces[Glyph.m_Chr - FIRST];
		}
	};
	std::optional<SQmGlyphBenchmark> m_QmGlyphBenchmark;
	double m_QmPerfGpuPrepareMs = 0.0;
	double m_QmPerfGpuApplyMs = 0.0;

	FT_Face GetFaceByName(const char *pFamilyName)
	{
		return m_QmFaceLookupCache.Resolve(pFamilyName, [this](const char *pName) { return FindFaceByName(pName); });
	}

	FT_Face FindFaceByName(const char *pFamilyName)
	{
		return QmResolveFontFaceName(pFamilyName, m_Faces.Faces(), m_Faces.Names());
	}

	FT_Face GetFaceByFamily(const char *pFamily)
	{
		return m_QmFamilyLookupCache.Resolve(pFamily, [this](const char *pName) { return QmResolveFontFamilyName(pName, m_Faces.Faces(), m_Faces.Names()); });
	}

	bool IncreaseGlyphMapSize()
	{
		if(m_TextureDimension == 0 || m_TextureDimension >= MAXIMUM_ATLAS_DIMENSION)
			return false;

		const size_t NewTextureDimension = m_TextureDimension * 2;
		uint8_t *apOldData[NUM_FONT_TEXTURES];
		for(size_t Index = 0; Index < NUM_FONT_TEXTURES; ++Index)
			apOldData[Index] = m_apTextureData[Index].get();
		auto apNewData = PrepareGlyphAtlasGrowth(apOldData, m_TextureDimension, NewTextureDimension);
		if(apNewData[FONT_TEXTURE_FILL] == nullptr)
		{
			log_error("textrender", "Failed to allocate larger glyph atlas. Keeping the existing atlas.");
			return false;
		}

		// 分区和上传缓冲也先准备完整，失败时不能留下新旧尺寸混用的图集。
		CGlyphAtlas<> NewAtlas;
		try
		{
			NewAtlas = m_TextureAtlas;
			NewAtlas.IncreaseDimension(NewTextureDimension);
		}
		catch(const std::bad_alloc &)
		{
			log_error("textrender", "Failed to grow glyph atlas sections. Keeping the existing atlas.");
			return false;
		}
		IGraphics::CTextureHandle aNewTextures[NUM_FONT_TEXTURES];
		// 恢复期间只扩容 CPU 图集，完整 GPU 上传仍由统一恢复入口限频重试。
		if(TexturesReady())
		{
			const size_t NewTextureSize = NewTextureDimension * NewTextureDimension;
			std::unique_ptr<uint8_t, decltype(&free)> pFillUpload(static_cast<uint8_t *>(malloc(NewTextureSize)), free);
			std::unique_ptr<uint8_t, decltype(&free)> pOutlineUpload(static_cast<uint8_t *>(malloc(NewTextureSize)), free);
			if(pFillUpload == nullptr || pOutlineUpload == nullptr)
			{
				log_error("textrender", "Failed to allocate larger text texture upload buffers. Keeping the existing atlas.");
				return false;
			}
			mem_copy(pFillUpload.get(), apNewData[FONT_TEXTURE_FILL].get(), NewTextureSize);
			mem_copy(pOutlineUpload.get(), apNewData[FONT_TEXTURE_OUTLINE].get(), NewTextureSize);
			if(!Graphics()->LoadTextTextures(NewTextureDimension, NewTextureDimension, aNewTextures[FONT_TEXTURE_FILL], aNewTextures[FONT_TEXTURE_OUTLINE], pFillUpload.release(), pOutlineUpload.release()))
				return false;

			UnloadTextures();
		}
		for(size_t Index = 0; Index < NUM_FONT_TEXTURES; ++Index)
		{
			m_apTextureData[Index] = std::move(apNewData[Index]);
			m_aTextures[Index] = aNewTextures[Index];
		}
		m_TextureAtlas = std::move(NewAtlas);
		m_TextureDimension = NewTextureDimension;
		++m_QmAtlasGrowths;
		log_debug("textrender", "Increased atlas dimension to %" PRIzu " (%" PRIzu " MB used for textures)", NewTextureDimension, (NewTextureDimension / 1024) * (NewTextureDimension / 1024) * NUM_FONT_TEXTURES);
		// 扩容成功后已有纹理完成全量上传，或仍在等待全量恢复；旧脏区均不再需要。
		DiscardPendingGlyphUploads();
		return true;
	}

	bool UploadTextures()
	{
		const size_t NewTextureSize = m_TextureDimension * m_TextureDimension;
		std::unique_ptr<uint8_t, decltype(&free)> pFill(static_cast<uint8_t *>(malloc(NewTextureSize)), free);
		std::unique_ptr<uint8_t, decltype(&free)> pOutline(static_cast<uint8_t *>(malloc(NewTextureSize)), free);
		if(pFill == nullptr || pOutline == nullptr)
		{
			log_error("textrender", "Failed to allocate text texture upload buffers.");
			return false;
		}
		mem_copy(pFill.get(), m_apTextureData[FONT_TEXTURE_FILL].get(), NewTextureSize);
		mem_copy(pOutline.get(), m_apTextureData[FONT_TEXTURE_OUTLINE].get(), NewTextureSize);
		if(!Graphics()->LoadTextTextures(m_TextureDimension, m_TextureDimension, m_aTextures[FONT_TEXTURE_FILL], m_aTextures[FONT_TEXTURE_OUTLINE], pFill.release(), pOutline.release()))
		{
			log_error("textrender", "Failed to create text textures.");
			return false;
		}
		return true;
	}

	void UnloadTextures()
	{
		Graphics()->UnloadTextTextures(m_aTextures[FONT_TEXTURE_FILL], m_aTextures[FONT_TEXTURE_OUTLINE]);
	}

	void ResetFontLookup()
	{
		m_GlyphLookupCache.Reset();
		m_aDefaultCharacters.fill({});
	}

	FT_UInt GetCharGlyph(int Chr, FT_Face *pFace, bool AllowReplacementCharacter)
	{
		if(Chr <= 0 || AllowReplacementCharacter || m_SelectedFace || m_PreviewFace)
			return ResolveCharGlyph(Chr, pFace, AllowReplacementCharacter);
		const auto Hash = static_cast<uint32_t>(Chr) * 0x9e3779b9u;
		auto &Entry = m_aDefaultCharacters[(Hash ^ (Hash >> 16)) % m_aDefaultCharacters.size()];
		if(Entry.m_Character != Chr)
		{
			FT_Face Face = nullptr;
			const FT_UInt Index = ResolveCharGlyph(Chr, &Face, false);
			Entry = {Chr, Index, Face};
		}
		*pFace = Entry.m_Face;
		return Entry.m_Index;
	}

	FT_UInt ResolveCharGlyph(int Chr, FT_Face *pFace, bool AllowReplacementCharacter)
	{
		// QmClient: 分类字体只在正文字体预设下生效。图标字体渲染（ICON_FONT 预设）
		// 时 m_SelectedFace 指向图标面，其私用区映射必须保持原样，不能被分类面截胡。
		FT_Face aCategoryFaces[2] = {nullptr, nullptr};
		if(m_SelectedFace == nullptr && m_PreviewFace == nullptr)
		{
			if(QmIsCjkCodepoint(Chr))
			{
				aCategoryFaces[0] = m_QmCjkFace;
			}
			else if(QmIsIconSymbolCodepoint(Chr))
			{
				aCategoryFaces[0] = m_QmIconsFace;
				// 图标符号的兜底语义：未指定图标字体时该分类字形优先取中文字体；
				// 指定了则按图标字体自身渲染，缺字继续走默认回退链。
				if(m_QmIconsFace == nullptr)
					aCategoryFaces[1] = m_QmCjkFace;
			}
		}
		for(FT_Face CategoryFace : aCategoryFaces)
		{
			if(CategoryFace && CategoryFace->charmap)
			{
				if(FT_UInt GlyphIndex = FT_Get_Char_Index(CategoryFace, (FT_ULong)Chr))
				{
					*pFace = CategoryFace;
					return GlyphIndex;
				}
			}
		}

		for(FT_Face Face : {m_SelectedFace, m_PreviewFace, m_DefaultFace, m_VariantFace})
		{
			if(Face && Face->charmap)
			{
				FT_UInt GlyphIndex = FT_Get_Char_Index(Face, (FT_ULong)Chr);
				if(GlyphIndex)
				{
					*pFace = Face;
					return GlyphIndex;
				}
			}
		}

		for(const auto &FallbackFace : m_vFallbackFaces)
		{
			if(FallbackFace->charmap)
			{
				FT_UInt GlyphIndex = FT_Get_Char_Index(FallbackFace, (FT_ULong)Chr);
				if(GlyphIndex)
				{
					*pFace = FallbackFace;
					return GlyphIndex;
				}
			}
		}

		if(!m_DefaultFace || !m_DefaultFace->charmap || !AllowReplacementCharacter)
		{
			*pFace = nullptr;
			return 0;
		}

		FT_UInt GlyphIndex = FT_Get_Char_Index(m_DefaultFace, (FT_ULong)REPLACEMENT_CHARACTER);
		*pFace = m_DefaultFace;

		if(GlyphIndex == 0)
		{
			log_debug("textrender", "Default font has no glyph for either %d or replacement char %d.", Chr, REPLACEMENT_CHARACTER);
		}

		return GlyphIndex;
	}

	bool EnsureFacePixelSize(FT_Face Face, int FontSize, FT_Error *pError = nullptr) const
	{
		// 同一 face 连续用同一字号时跳过重复的 FT_Set_Pixel_Sizes；
		// 任何绕过此入口直接设置字号的路径都必须先 InvalidateFacePixelSizeCache()。
		FT_Error Error = Face == nullptr ? FT_Err_Invalid_Face_Handle : FT_Err_Ok;
		const bool Success = m_FacePixelSizeCache.Ensure(Face, FontSize, [&]() {
			Error = FT_Set_Pixel_Sizes(Face, 0, FontSize);
			return Error;
		});
		if(pError != nullptr)
			*pError = Error;
		return Success;
	}

	void UploadGlyph(int X, int Y, int Width, int Height, const uint8_t *pFill, const uint8_t *pOutline)
	{
		const auto UploadStart = QmPerfEnabled() ? time_get_nanoseconds() : 0ns;
		for(int Row = 0; Row < Height; ++Row)
		{
			const size_t Offset = (Y + Row) * m_TextureDimension + X;
			const size_t Source = static_cast<size_t>(Row) * Width;
			mem_copy(&m_apTextureData[FONT_TEXTURE_FILL][Offset], pFill + Source, Width);
			mem_copy(&m_apTextureData[FONT_TEXTURE_OUTLINE][Offset], pOutline + Source, Width);
		}
		// 全量恢复会读取最新 CPU 像素，只为其余纹理登记增量区域。
		const unsigned Textures = ALL_FONT_TEXTURES & ~m_FullGlyphUploads;
		if(TexturesReady() && Textures)
		{
			try
			{
				m_vQmPendingGlyphUploads.push_back({X, Y, X + Width, Y + Height, Textures, static_cast<uint32_t>(Width) * Height});
			}
			catch(const std::bad_alloc &)
			{
				m_FullGlyphUploads = ALL_FONT_TEXTURES;
				m_vQmPendingGlyphUploads.clear();
			}
		}
		if(!QmPerfEnabled())
			return;
		m_QmPerfGlyphUploads += NUM_FONT_TEXTURES;
		m_QmPerfGlyphUploadMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - UploadStart).count();
	}

	void MergeGlyphRegions()
	{
		auto &vRegions = m_vQmPendingGlyphUploads;
		if(vRegions.size() < 2)
			return;
		std::sort(vRegions.begin(), vRegions.end(), [](const auto &A, const auto &B) {
			return std::tie(A.m_Textures, A.m_Top, A.m_Left) < std::tie(B.m_Textures, B.m_Top, B.m_Left);
		});
		size_t Output = 0;
		for(size_t i = 1; i < vRegions.size(); ++i)
		{
			const auto Next = vRegions[i];
			auto &Band = vRegions[Output];
			if(Band.m_Textures == Next.m_Textures && Next.m_Top < Band.m_Bottom)
			{
				const SQmPendingGlyphUpload Combined{std::min(Band.m_Left, Next.m_Left), Band.m_Top,
					std::max(Band.m_Right, Next.m_Right), std::max(Band.m_Bottom, Next.m_Bottom), Band.m_Textures, Band.m_Pixels + Next.m_Pixels};
				// 同一行的字形可能相隔数千像素。将合并后的空隙面积限制在
				// 原始字形面积内，重试时不把之前的空隙重复计入预算。
				if(Combined.Area() <= 2ull * Combined.m_Pixels)
				{
					Band = Combined;
					continue;
				}
			}
			vRegions[++Output] = Next;
		}
		vRegions.resize(Output + 1);
	}

	bool UploadGlyphRegions(size_t TextureIndex, std::span<const CTextTextureUpload::SRegion> Regions)
	{
		auto Upload = CTextTextureUpload::Pack(m_apTextureData[TextureIndex].get(), m_TextureDimension, Regions);
		if(!Upload)
		{
			log_error("textrender", "Failed to pack %" PRIzu " glyph regions.", Regions.size());
			return false;
		}
		try
		{
			return Graphics()->UpdateTextTexture(m_aTextures[TextureIndex], std::move(Upload));
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to queue glyph update: %s", Error.what());
			return false;
		}
	}

	bool UploadPendingTexture(size_t TextureIndex)
	{
		const unsigned Bit = 1u << TextureIndex;
		using SRegion = CTextTextureUpload::SRegion;
		if(m_FullGlyphUploads & Bit)
		{
			const int Dimension = static_cast<int>(m_TextureDimension);
			const SRegion Full{0, 0, Dimension, Dimension};
			if(!UploadGlyphRegions(TextureIndex, {&Full, 1}))
				return false;
			m_FullGlyphUploads &= ~Bit;
			return true;
		}

		SRegion aRegions[CTextTextureUpload::MAX_REGIONS];
		SQmPendingGlyphUpload *apPending[CTextTextureUpload::MAX_REGIONS];
		size_t Count = 0;
		auto Flush = [&]() {
			if(Count && !UploadGlyphRegions(TextureIndex, {aRegions, Count}))
				return false;
			for(size_t i = 0; i < Count; ++i)
				apPending[i]->m_Textures &= ~Bit;
			Count = 0;
			return true;
		};
		for(auto &Region : m_vQmPendingGlyphUploads)
		{
			if(!(Region.m_Textures & Bit))
				continue;
			const SRegion Next{Region.m_Left, Region.m_Top, Region.m_Right - Region.m_Left, Region.m_Bottom - Region.m_Top};
			// 重试或行带合并可能造成重叠。保留原顺序，在写入同一像素前结束本批。
			if(Count == std::size(aRegions) || std::any_of(aRegions, aRegions + Count, [&](const SRegion &Prior) { return Prior.Intersects(Next); }))
			{
				if(!Flush())
					return false;
			}
			aRegions[Count] = Next;
			apPending[Count++] = &Region;
		}
		return Flush();
	}

public:
	// 合并重叠的行带；只移除前端已接收的区域，失败内容留到帧末重试。
	// 同帧后续标签直接停绘，避免每个标签重复分配失败的上传缓冲。
	bool FlushPendingGlyphUploads(bool Retry = false)
	{
		if(!TexturesReady() || (m_QmGlyphUploadFailed && !Retry))
			return false;
		if(m_FullGlyphUploads == 0 && m_vQmPendingGlyphUploads.empty())
			return true;
		m_QmGlyphUploadFailed = false;
		const auto FlushStart = QmPerfEnabled() ? time_get_nanoseconds() : 0ns;
		MergeGlyphRegions();
		for(size_t TextureIndex = 0; TextureIndex < NUM_FONT_TEXTURES; ++TextureIndex)
		{
			if(!UploadPendingTexture(TextureIndex))
				m_QmGlyphUploadFailed = true;
		}
		if(m_QmGlyphUploadFailed)
			std::erase_if(m_vQmPendingGlyphUploads, [](const auto &Region) { return Region.m_Textures == 0; });
		else
			m_vQmPendingGlyphUploads.clear();
		if(QmPerfEnabled())
		{
			++m_QmPerfGlyphUploadBatches;
			m_QmPerfGlyphUploadBatchMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - FlushStart).count();
		}
		return !m_QmGlyphUploadFailed;
	}

	// 全量重建或设备撤销后，由当前 CPU 图集重新建立同步状态。
	void DiscardPendingGlyphUploads()
	{
		m_vQmPendingGlyphUploads.clear();
		m_FullGlyphUploads = 0;
		m_QmGlyphUploadFailed = false;
	}

private:
	bool FitGlyph(size_t Width, size_t Height, int &PosX, int &PosY)
	{
		return m_TextureAtlas.Add(Width, Height, PosX, PosY);
	}

	EQmGlyphRenderResult CommitRasterizedGlyph(SGlyph &Glyph, int Width, int Height, int CharWidth, int CharHeight,
		float OffsetX, float OffsetY, float AdvanceX, float LayoutWidth, float LayoutBearingX,
		const uint8_t *pFill, const uint8_t *pOutline, bool AllowGrow = true)
	{
		if(!AllowGrow && Width > 0 && Height > 0)
		{
			// 后台预热最多占用图集的 3/4；剩余空间留给接下来必须同步构建的
			// 可见文本，避免最近字形把 4096 图集填满后触发 8192 整表扩容。
			const size_t GlyphArea = static_cast<size_t>(Width) * static_cast<size_t>(Height);
			const size_t ReserveArea = (m_TextureDimension * m_TextureDimension) / 4;
			if(m_TextureAtlas.FreeArea() < ReserveArea + GlyphArea)
				return EQmGlyphRenderResult::RETRY;
		}
		int X = 0;
		int Y = 0;
		if(Width > 0 && Height > 0)
		{
			while(!FitGlyph(Width, Height, X, Y))
			{
				// 后台预热只能填当前图集的空闲区；满了就留给可见文本的同步
				// 路径扩容。否则历史字形会把图集从 4096 推到 8192，反而增加
				// 显存和整表上传成本，且后台预热无权改变可见文本的启动行为。
				if(!AllowGrow)
					return EQmGlyphRenderResult::RETRY;
				if(m_TextureDimension >= MAXIMUM_ATLAS_DIMENSION)
					return EQmGlyphRenderResult::UNSUPPORTED;
				if(!IncreaseGlyphMapSize())
				{
					log_debug("textrender", "Cannot fit glyph into atlas or grow it. Chr=%d GlyphIndex=%u", Glyph.m_Chr, Glyph.m_GlyphIndex);
					return EQmGlyphRenderResult::RETRY;
				}
			}
			UploadGlyph(X, Y, Width, Height, pFill, pOutline);
		}

		Glyph.m_Height = Height;
		Glyph.m_Width = Width;
		Glyph.m_HasQueuedMetrics = false;
		Glyph.m_CharHeight = CharHeight;
		Glyph.m_CharWidth = CharWidth;
		Glyph.m_OffsetX = OffsetX;
		Glyph.m_OffsetY = OffsetY;
		Glyph.m_AdvanceX = AdvanceX;
		Glyph.m_LayoutWidth = LayoutWidth;
		Glyph.m_LayoutBearingX = LayoutBearingX;
		Glyph.m_aUVs[0] = X;
		Glyph.m_aUVs[1] = Y;
		Glyph.m_aUVs[2] = Glyph.m_aUVs[0] + Width;
		Glyph.m_aUVs[3] = Glyph.m_aUVs[1] + Height;
		if(QmPerfEnabled())
			++m_QmPerfGlyphNew;
		if(Glyph.m_Nameplate)
		{
			m_QmNameplateGlyphSizes.set(Glyph.m_FontSize);
			++m_QmNameplateGlyphCount;
			++m_QmNameplateFrameGlyphNew;
		}
		return EQmGlyphRenderResult::SUCCESS;
	}

	void RecordQmSyncRaster(const SGlyph &Glyph)
	{
		++m_QmPerfSyncRasterSizes[Glyph.m_FontSize];
		std::string &Samples = m_QmPerfSyncRasterSamples[Glyph.m_FontSize];
		if(Samples.size() >= 24 || Glyph.m_Chr <= 0)
			return;
		if(g_pQmCurrentRasterText != nullptr && g_pQmCurrentRasterText[0] != '\0')
		{
			// 记录正在构建的容器文本，直接指出同步光栅化的来源；按 UTF-8
			// 边界截断，避免输出半个字符。
			char aText[24];
			str_utf8_truncate(aText, sizeof(aText), g_pQmCurrentRasterText, 18);
			if(aText[0] != '\0')
			{
				Samples = aText;
				return;
			}
		}
		char aBuf[8];
		const int Len = str_utf8_encode(aBuf, Glyph.m_Chr);
		if(Len > 0 && Samples.size() + (size_t)Len <= 24)
			Samples.append(aBuf, Len);
	}

	EQmGlyphRenderResult RenderGlyph(SGlyph &Glyph)
	{
		const auto RasterizeStart = QmPerfEnabled() ? time_get_nanoseconds() : std::chrono::nanoseconds(0);
		FT_Error Error;
		if(!EnsureFacePixelSize(Glyph.m_Face, Glyph.m_FontSize, &Error))
			return Error == FT_Err_Out_Of_Memory ? EQmGlyphRenderResult::RETRY : EQmGlyphRenderResult::UNSUPPORTED;

		Error = FT_Load_Glyph(Glyph.m_Face, Glyph.m_GlyphIndex, FT_LOAD_RENDER | FT_LOAD_NO_BITMAP | (Glyph.m_Nameplate ? FT_LOAD_NO_HINTING : 0));
		if(Error)
		{
			log_debug("textrender", "Error loading glyph. Chr=%d GlyphIndex=%u", Glyph.m_Chr, Glyph.m_GlyphIndex);
			return Error == FT_Err_Out_Of_Memory ? EQmGlyphRenderResult::RETRY : EQmGlyphRenderResult::UNSUPPORTED;
		}

		// 中文首次实际光栅化时记录真实字体面和轴坐标，供启动回归与字体回退诊断使用。
		if(g_Config.m_QmGraphicsTrace >= 1 && m_QmTraceFirstCjkGlyph && QmIsCjkCodepoint(Glyph.m_Chr))
		{
			m_QmTraceFirstCjkGlyph = false;
			const SQmFaceWeightState &WeightState = QmEnsureFaceWeightState(Glyph.m_Face);
			int Weight = -1;
			if(WeightState.m_HasWeightAxis)
			{
				std::vector<FT_Fixed> vCoords(WeightState.m_vAppliedCoords.size());
				if(FT_Get_Var_Design_Coordinates(Glyph.m_Face, static_cast<FT_UInt>(vCoords.size()), vCoords.data()) == 0)
					Weight = static_cast<int>(vCoords[WeightState.m_WeightAxisIndex] / 65536);
			}
			dbg_msg("textrender/font", "event=first_cjk_glyph family='%s' style='%s' weight=%d chr=%d",
				Glyph.m_Face->family_name != nullptr ? Glyph.m_Face->family_name : "",
				Glyph.m_Face->style_name != nullptr ? Glyph.m_Face->style_name : "", Weight, Glyph.m_Chr);
		}

		const FT_Bitmap *pBitmap = &Glyph.m_Face->glyph->bitmap;
		if(pBitmap->pixel_mode != FT_PIXEL_MODE_GRAY)
		{
			log_debug("textrender", "Error loading glyph, unsupported pixel mode. Chr=%d GlyphIndex=%u PixelMode=%d", Glyph.m_Chr, Glyph.m_GlyphIndex, pBitmap->pixel_mode);
			return EQmGlyphRenderResult::UNSUPPORTED;
		}

		const unsigned RealWidth = pBitmap->width;
		const unsigned RealHeight = pBitmap->rows;

		// adjust spacing
		float OutlineRadius = 0.0f;
		int OutlineThickness = 0;
		int x = 0;
		int y = 0;
		if(RealWidth > 0)
		{
			OutlineRadius = Glyph.m_Nameplate ? QmNameplateGlyphOutlineRadius(Glyph.m_FontSize) : float(QmAdjustOutlineThicknessToFontSize(1, Glyph.m_FontSize));
			OutlineThickness = static_cast<int>(std::ceil(OutlineRadius));
			x += (OutlineThickness + 1);
			y += (OutlineThickness + 1);
		}

		if(static_cast<int64_t>(RealWidth) > MAXIMUM_ATLAS_DIMENSION - x * 2 || static_cast<int64_t>(RealHeight) > MAXIMUM_ATLAS_DIMENSION - y * 2)
			return EQmGlyphRenderResult::UNSUPPORTED;
		const unsigned Width = RealWidth + x * 2;
		const unsigned Height = RealHeight + y * 2;

		if(Width > 0 && Height > 0)
		{
			// prepare glyph data
			const size_t GlyphDataSize = static_cast<size_t>(Width) * Height;
			const CQmGlyphRasterScratch::CLease Raster(m_GlyphRasterScratch, GlyphDataSize);
			if(!Raster)
			{
				log_debug("textrender", "Failed to allocate glyph data. Chr=%d GlyphIndex=%u", Glyph.m_Chr, Glyph.m_GlyphIndex);
				return EQmGlyphRenderResult::RETRY;
			}
			mem_zero(Raster.Fill(), GlyphDataSize);
			for(unsigned py = 0; py < pBitmap->rows; ++py)
			{
				mem_copy(Raster.Fill() + (py + y) * Width + x, &pBitmap->buffer[py * pBitmap->width], pBitmap->width);
			}
			if(Glyph.m_Nameplate)
				QmGrowGlyphOutlineContinuous(Raster.Fill(), Raster.Outline(), Width, Height, OutlineRadius);
			else
				QmGrowGlyphOutline(Raster.Fill(), Raster.Outline(), Width, Height, OutlineThickness);

			const int OffsetX = Glyph.m_Nameplate ? Glyph.m_Face->glyph->bitmap_left - x : (Glyph.m_Face->glyph->metrics.horiBearingX >> 6);
			const int OffsetY = Glyph.m_Nameplate ? Glyph.m_Face->glyph->bitmap_top - static_cast<int>(RealHeight) - y : -((Glyph.m_Face->glyph->metrics.height >> 6) - (Glyph.m_Face->glyph->metrics.horiBearingY >> 6));
			const float AdvanceX = Glyph.m_Nameplate ? Glyph.m_Face->glyph->advance.x / 64.0f : float(Glyph.m_Face->glyph->advance.x >> 6);
			const float LayoutWidth = Glyph.m_Face->glyph->metrics.width / 64.0f;
			const float LayoutBearingX = Glyph.m_Face->glyph->metrics.horiBearingX / 64.0f;
			const EQmGlyphRenderResult Result = CommitRasterizedGlyph(Glyph, Width, Height, RealWidth, RealHeight,
				OffsetX, OffsetY, AdvanceX, LayoutWidth, LayoutBearingX, Raster.Fill(), Raster.Outline());
			if(Result == EQmGlyphRenderResult::SUCCESS && QmPerfEnabled())
			{
				m_QmPerfGlyphRasterizeMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - RasterizeStart).count();
				RecordQmSyncRaster(Glyph);
				if(Glyph.m_Nameplate)
					m_QmNameplateFrameRasterizeMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - RasterizeStart).count();
			}
			return Result;
		}
		const int OffsetX = Glyph.m_Nameplate ? Glyph.m_Face->glyph->bitmap_left : (Glyph.m_Face->glyph->metrics.horiBearingX >> 6);
		const int OffsetY = Glyph.m_Nameplate ? Glyph.m_Face->glyph->bitmap_top : -((Glyph.m_Face->glyph->metrics.height >> 6) - (Glyph.m_Face->glyph->metrics.horiBearingY >> 6));
		const float AdvanceX = Glyph.m_Nameplate ? Glyph.m_Face->glyph->advance.x / 64.0f : float(Glyph.m_Face->glyph->advance.x >> 6);
		const float LayoutWidth = Glyph.m_Face->glyph->metrics.width / 64.0f;
		const float LayoutBearingX = Glyph.m_Face->glyph->metrics.horiBearingX / 64.0f;
		const EQmGlyphRenderResult Result = CommitRasterizedGlyph(Glyph, 0, 0, 0, 0,
			OffsetX, OffsetY, AdvanceX, LayoutWidth, LayoutBearingX, nullptr, nullptr);
		if(Result == EQmGlyphRenderResult::SUCCESS && QmPerfEnabled())
		{
			m_QmPerfGlyphRasterizeMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - RasterizeStart).count();
			RecordQmSyncRaster(Glyph);
		}
		return Result;
	}

	// 测量只依赖 FreeType 的 metrics/advance，不需要位图、描边扩张或图集写入。
	// 过去 TextWidth 也会走 GetGlyph -> RenderGlyph，冷页面的文本规划因此被
	// 字形光栅化污染，一个 20ms 的收集单元里可能夹着几十个首次字形。
	EQmGlyphRenderResult LoadGlyphMetrics(SGlyph &Glyph)
	{
		if(Glyph.m_Nameplate)
			return EQmGlyphRenderResult::UNSUPPORTED;
		// 度量已存在时直接复用。尤其是预建/后台刚渲染好的字形：测量若把
		// RENDERED 降级成 MEASURED，紧接的绘制会再光栅化一次并泄漏旧图集块。
		if(Glyph.HasMetricsOnly() || !QmMeasurementNeedsGlyphMetrics(Glyph.m_State))
			return Glyph.m_State == EQmGlyphState::ERROR ? EQmGlyphRenderResult::UNSUPPORTED : EQmGlyphRenderResult::SUCCESS;
		const EQmGlyphState StateBefore = Glyph.m_State;

		FT_Error Error;
		if(!EnsureFacePixelSize(Glyph.m_Face, Glyph.m_FontSize, &Error))
			return Error == FT_Err_Out_Of_Memory ? EQmGlyphRenderResult::RETRY : EQmGlyphRenderResult::UNSUPPORTED;

		// flags 必须与 RenderGlyph 的非名字牌路径一致，否则测量出的 advance
		// 与实际绘制路径不同，文本会在测量和出图之间跳位。
		Error = FT_Load_Glyph(Glyph.m_Face, Glyph.m_GlyphIndex, FT_LOAD_NO_BITMAP);
		if(Error)
			return Error == FT_Err_Out_Of_Memory ? EQmGlyphRenderResult::RETRY : EQmGlyphRenderResult::UNSUPPORTED;

		const FT_Glyph_Metrics &Metrics = Glyph.m_Face->glyph->metrics;
		const int RealWidth = static_cast<int>((Metrics.width + 63) >> 6);
		const int RealHeight = static_cast<int>((Metrics.height + 63) >> 6);
		int X = 0;
		int Y = 0;
		if(RealWidth > 0)
		{
			const int OutlineThickness = static_cast<int>(std::ceil(float(QmAdjustOutlineThicknessToFontSize(1, Glyph.m_FontSize))));
			X = OutlineThickness + 1;
			Y = X;
		}
		// 布局宽度必须和 RenderGlyph 使用的描边留白一致。只用 glyph metrics
		// 会让 TextWidth 比真实绘制少掉最后一字的 2*(描边+1) 像素，输入框
		// 光标和测量专用布局会因此错位。
		Glyph.m_Width = RealWidth > 0 ? RealWidth + X * 2 : 0;
		Glyph.m_Height = RealWidth > 0 ? RealHeight + Y * 2 : 0;
		Glyph.m_CharWidth = RealWidth;
		Glyph.m_CharHeight = RealHeight;
		Glyph.m_OffsetX = Metrics.horiBearingX >> 6;
		Glyph.m_OffsetY = -((Metrics.height >> 6) - (Metrics.horiBearingY >> 6));
		Glyph.m_AdvanceX = float(Glyph.m_Face->glyph->advance.x >> 6);
		Glyph.m_LayoutWidth = Metrics.width / 64.0f;
		Glyph.m_LayoutBearingX = Metrics.horiBearingX / 64.0f;
		Glyph.m_State = QmGlyphStateAfterMeasurement(StateBefore);
		Glyph.m_HasQueuedMetrics = Glyph.m_State == SGlyph::EState::QUEUED;
		return EQmGlyphRenderResult::SUCCESS;
	}

public:
	CGlyphMap(IGraphics *pGraphics, FT_Library FtLibrary, IEngine *pEngine)
	{
		m_FTLibrary = FtLibrary;
		m_pGraphics = pGraphics;
		m_pEngine = pEngine;
		// 4096 在真实使用中仍可能被完整 UI 字形集合挤满，运行时扩容会复制
		// 128 MiB 并全量重传，实测单帧 73.7 ms。独显预算足够时直接以
		// 8192 启动，把成本移到首帧前；核显/低显存仍保持 4096。
		const int VramBudgetMb = QmQueryDedicatedVideoMemoryBudgetMb();
		m_TextureDimension = QmChooseInitialGlyphAtlasDimension(VramBudgetMb);
		for(auto &pTextureData : m_apTextureData)
		{
			pTextureData = std::make_unique<uint8_t[]>(m_TextureDimension * m_TextureDimension);
		}

		m_TextureAtlas.Clear(m_TextureDimension);
		if(!UploadTextures())
			throw std::runtime_error("Failed to create initial glyph atlas textures");
		dbg_msg("textrender/qm", "event=glyph_atlas_initial dimension=%" PRIzu " vram_budget_mb=%d", m_TextureDimension, VramBudgetMb);
	}

	~CGlyphMap()
	{
		// 后台任务借用字体文件和本对象状态；关闭前先取消并等 worker 退出，
		// 再释放纹理与字体 collection。
		m_pQmGlyphWorkerState->Reset(0);
		m_pQmGlyphWorkerState->WaitIdle();
		DiscardQmGpuWork();
		if(m_pGraphics != nullptr && m_QmGpuBatch.m_Target.IsValid())
			m_pGraphics->DestroyRenderTarget(&m_QmGpuBatch.m_Target);
		UnloadTextures();
	}
	// TClient
	const std::vector<FT_Face> *GetFaces() const { return &m_Faces.Faces(); }
	const char *FamilyName(FT_Face Face) const { return m_Faces.Names().at(Face).m_Family.c_str(); }
	const char *StyleName(FT_Face Face) const { return m_Faces.Names().at(Face).m_Style.c_str(); }
	FT_Face QmDiagnosticFace(const char *pName) { return GetFaceByName(pName); }
	bool ResolveFontSelection(const char *pName, std::string &Family, std::string &Style)
	{
		FT_Face Face = GetFaceByName(pName);
		return QmFontSelectionNames(Face != nullptr ? &m_Faces.Names().at(Face) : nullptr, Family, Style);
	}

	bool FamilyDefaultConfig(const char *pFamily, std::string &Config)
	{
		return QmFontFamilySelectionConfig(GetFaceByFamily(pFamily), m_Faces.Names(), [this](const char *pName) { return GetFaceByName(pName); }, Config);
	}

	bool TexturesReady() const
	{
		return m_aTextures[FONT_TEXTURE_FILL].IsValid() && m_aTextures[FONT_TEXTURE_OUTLINE].IsValid();
	}

	// CPU 字形与布局仍在；旧设备已经销毁，不能再按旧编号发送删除命令。
	void OnGraphicsResourcesReset()
	{
		for(auto &Texture : m_aTextures)
			Texture.Invalidate();
		m_QmGpuBatch.m_Target.Invalidate();
		// GPU 结果依赖被销毁的 render target/readback。推进代际并释放 pending，
		// 否则在途任务永远处于 QUEUED，之后既不能重排也不会进入同步兜底。
		ResetQmGlyphTasks(true);
		DiscardPendingGlyphUploads();
	}

	bool RestoreTextures()
	{
		if(TexturesReady())
			return true;
		if(!UploadTextures())
			return false;
		// 全量复制包含恢复等待期间生成的字形，不能再补交此前的脏区。
		DiscardPendingGlyphUploads();
		return true;
	}

	FT_Face DefaultFace() const
	{
		return m_DefaultFace;
	}

	FT_Face QmCjkFace() const
	{
		return m_QmCjkFace;
	}

	FT_Face VariantFace() const
	{
		return m_VariantFace;
	}

	const std::vector<FT_Face> &FallbackFaces() const
	{
		return m_vFallbackFaces;
	}

	// 供绕过 EnsureFacePixelSize 直接调用 FT_Set_Pixel_Sizes 的调用方使用。
	void InvalidateFacePixelSizeCache()
	{
		m_FacePixelSizeCache.Reset();
	}

	FT_Face IconFace() const
	{
		return m_IconFace;
	}

	void AddFontCollection(const std::vector<FT_Face> &vFaces, bool Preview)
	{
		m_Faces.AddCollection(vFaces, Preview);
		m_QmFaceLookupCache.Reset();
		m_QmFamilyLookupCache.Reset();
	}

	bool SetDefaultFaceByName(const char *pFamilyName)
	{
		// 默认字体变化会改变 GetCharGlyph 的解析结果，近期索引必须失效。
		ResetFontLookup();
		m_DefaultFace = GetFaceByName(pFamilyName);
		if(!m_DefaultFace)
		{
			if(!m_Faces.Faces().empty())
			{
				m_DefaultFace = m_Faces.Faces().front();
			}
			log_error("textrender", "The default font face '%s' could not be found", pFamilyName);
			return false;
		}
		return true;
	}

	// 用户配置可能保留了旧机器上的系统字体名；自定义字体不可用时只返回失败，
	// 由调用方保留当前默认面，避免把正常的配置迁移显示成错误。
	bool TrySetDefaultFaceByName(const char *pFamilyName)
	{
		FT_Face Face = GetFaceByName(pFamilyName);
		if(!Face)
			return false;
		if(m_DefaultFace != Face)
		{
			ResetFontLookup();
			m_DefaultFace = Face;
			// 字重数值未变化时 SetCustomFontWeight 会直接返回；切换字体面后仍需
			// 把当前字重轴重新写入新字体，并重建受影响的字形图集。
			if(!ApplyCustomFontWeight())
				++*m_pGlyphAtlasRevision;
			return true;
		}
		m_DefaultFace = Face;
		return true;
	}

	// QmClient: 查询名字能否解析为已加载 face（含商店预览面），供弹层按条目
	// 安全切换预览字体时使用。
	bool QmHasFace(const char *pFace)
	{
		return pFace != nullptr && pFace[0] != '\0' && GetFaceByName(pFace) != nullptr;
	}

	bool QmHasFamily(const char *pFamily)
	{
		return GetFaceByFamily(pFamily) != nullptr;
	}

	// QmClient: 查询名字（族名或族名+样式）对应的 face 是否覆盖常用汉字。
	// 只含 CJK 标点或假名/谚文的字体不能作为中文字体候选；Mongolian Baiti
	// 仅映射顿号，旧逻辑会把它误收进中文字体并画成方框。
	bool QmFaceHasHan(const char *pFace)
	{
		FT_Face pFtFace = pFace != nullptr && pFace[0] != '\0' ? GetFaceByName(pFace) : nullptr;
		if(pFtFace == nullptr || pFtFace->charmap == nullptr)
			return false;
		return QmHasCommonHanGlyphs([pFtFace](int Codepoint) {
			return FT_Get_Char_Index(pFtFace, static_cast<FT_ULong>(Codepoint)) != 0;
		});
	}

	// 预览标记随 collection 一起登记，不会暴露尚未标记的面。
	bool QmIsPreviewFace(FT_Face Face) const
	{
		return m_Faces.IsPreview(Face);
	}

	// 图标角色只绑定随包文件直接创建的 face，不允许用户同名字体改变 UI 码位契约。
	void SetBundledIconFaces(FT_Face Regular, FT_Face Bold, FT_Face Light, FT_Face Fill)
	{
		m_IconRegularFace = Regular;
		m_IconBoldFace = Bold != nullptr ? Bold : Regular;
		m_IconLightFace = Light != nullptr ? Light : Regular;
		m_IconFillFace = Fill != nullptr ? Fill : Regular;
		m_IconFace = Regular;
		m_GlyphLookupCache.Reset();
	}

	// 校验真实 face 的码位覆盖，不能用族名或文件存在代替可用性。
	static int CountMissingIconGlyphs(FT_Face Face, const char *const *apIcons, size_t NumIcons)
	{
		if(Face == nullptr)
			return static_cast<int>(NumIcons);
		int Missing = 0;
		for(size_t IconIndex = 0; IconIndex < NumIcons; ++IconIndex)
		{
			const char *pIcon = apIcons[IconIndex];
			const int Codepoint = str_utf8_decode(&pIcon);
			if(Codepoint <= 0 || FT_Get_Char_Index(Face, Codepoint) == 0)
				++Missing;
		}
		return Missing;
	}

	bool AddFallbackFaceByName(const char *pFamilyName)
	{
		FT_Face Face = GetFaceByName(pFamilyName);
		if(!Face)
		{
			log_error("textrender", "The fallback font face '%s' could not be found", pFamilyName);
			return false;
		}
		if(std::find(m_vFallbackFaces.begin(), m_vFallbackFaces.end(), Face) != m_vFallbackFaces.end())
		{
			log_warn("textrender", "The fallback font face '%s' was specified multiple times", pFamilyName);
			return true;
		}
		// 回退链变化同样会改变 GetCharGlyph 的解析结果，近期索引必须失效。
		ResetFontLookup();
		m_vFallbackFaces.push_back(Face);
		return true;
	}

	bool SetVariantFaceByName(const char *pFamilyName)
	{
		FT_Face Face = GetFaceByName(pFamilyName);
		if(m_VariantFace != Face)
		{
			m_VariantFace = Face;
			// 字体角色变化也要重算字重；图集已因轴坐标变化清理时不重复清理。
			if(!ApplyCustomFontWeight())
				Clear("variant_face");
			if(!Face && pFamilyName != nullptr)
			{
				log_error("textrender", "The variant font face '%s' could not be found", pFamilyName);
				return false;
			}
		}
		return true;
	}

	// QmClient: 分类字体面（中文/图标符号）。空名字表示清除该分类设置、跟随主链；
	// 名字非空但找不到对应 face 时返回 false，由调用方记录日志。
	bool SetCjkFaceByName(const char *pFamilyName)
	{
		FT_Face Face = GetFaceByName(pFamilyName);
		if(!Face && pFamilyName != nullptr && pFamilyName[0] != '\0')
			return false;
		if(m_QmCjkFace != Face)
		{
			// 分类变化会改变 GetCharGlyph 的解析结果，近期索引必须失效。
			ResetFontLookup();
			m_QmCjkFace = Face;
			// 同一个数值可能对应新的字体角色，不能只依赖字重数值变化触发更新。
			if(!ApplyCustomFontWeight())
				++*m_pGlyphAtlasRevision;
		}
		return true;
	}

	bool SetIconsFaceByName(const char *pFamilyName)
	{
		FT_Face Face = GetFaceByName(pFamilyName);
		if(!Face && pFamilyName != nullptr && pFamilyName[0] != '\0')
			return false;
		if(m_QmIconsFace != Face)
		{
			ResetFontLookup();
			m_QmIconsFace = Face;
			++*m_pGlyphAtlasRevision;
		}
		return true;
	}

	FT_Face PreviewFace() const { return m_PreviewFace; }

	void SetFontPreviewFace(const char *pFamilyName)
	{
		// 独立选择面，保留全局默认/CJK 角色和轴坐标；预览结束回到原链。
		FT_Face Face = GetFaceByName(pFamilyName);
		if(m_PreviewFace == Face)
			return;
		// 预览面参与 GetCharGlyph 的回退顺序，切换后旧的近期命中不能继续复用。
		m_GlyphLookupCache.Reset();
		m_PreviewFace = Face;
	}

	void SetFontPreset(EFontPreset FontPreset)
	{
		switch(FontPreset)
		{
		case EFontPreset::DEFAULT_FONT:
			m_SelectedFace = nullptr;
			break;
		case EFontPreset::ICON_FONT:
			m_SelectedFace = m_IconFace;
			break;
		case EFontPreset::ICON_FONT_BOLD:
			m_SelectedFace = m_IconBoldFace;
			break;
		case EFontPreset::ICON_FONT_FILL:
			// 实心字面缺失时退回当前字重面，保持与 SetIconFontWeight 一致的兜底。
			m_SelectedFace = m_IconFillFace != nullptr ? m_IconFillFace : m_IconFace;
			break;
		}
	}

	void SetIconFontWeight(const int Weight)
	{
		// 旧配置及非法字重统一归一化，非法值按 Bold 处理。
		const int NormalizedWeight = Weight >= 0 && Weight <= 4 ? Weight : 1;
		FT_Face Face = m_IconRegularFace;
		switch(NormalizedWeight)
		{
		case 1: Face = m_IconBoldFace; break;
		case 2:
		case 4: Face = m_IconLightFace; break;
		case 3: Face = m_IconFillFace; break;
		default: break;
		}
		if(Face == nullptr)
			Face = m_IconRegularFace;
		if(m_IconFace != Face)
		{
			m_IconFace = Face;
			m_GlyphLookupCache.Reset();
		}
	}

	// 拿到（并按需初始化）某个 face 的可变字重轴缓存：fvar 解析开销大，每 face 只做一次。
	SQmFaceWeightState &QmEnsureFaceWeightState(FT_Face Face)
	{
		SQmFaceWeightState &State = m_FaceWeightStates[Face];
		if(!State.m_Initialized)
		{
			State.m_Initialized = true;
			FT_MM_Var *pMaster = nullptr;
			if(FT_Get_MM_Var(Face, &pMaster) == 0 && pMaster != nullptr)
			{
				State.m_vAppliedCoords.resize(pMaster->num_axis);
				for(FT_UInt AxisIndex = 0; AxisIndex < pMaster->num_axis; ++AxisIndex)
				{
					const FT_Var_Axis &Axis = pMaster->axis[AxisIndex];
					State.m_vAppliedCoords[AxisIndex] = Axis.def;
					if(Axis.tag == FT_MAKE_TAG('w', 'g', 'h', 't'))
					{
						State.m_HasWeightAxis = true;
						State.m_WeightAxisIndex = static_cast<int>(AxisIndex);
						State.m_WeightMin = Axis.minimum;
						State.m_WeightMax = Axis.maximum;
					}
				}
				FT_Done_MM_Var(m_FTLibrary, pMaster);
			}
		}
		return State;
	}

	bool ApplyCustomFontWeight()
	{
		bool WeightCoordsChanged = false;
		for(FT_Face Face : m_Faces.Faces())
		{
			SQmFaceWeightState &State = QmEnsureFaceWeightState(Face);
			if(!State.m_HasWeightAxis)
				continue;
			// 分类字重：中文/中日韩面使用独立字重；与默认面重合（同一族同一 face）
			// 时以拉丁字重为准——同一物理 face 无法承载两套可变坐标。
			// 已配置独立中文面时，语言对应的中文回退面也使用中文字重。
			const bool IsCjkFace = Face != m_DefaultFace &&
					       (Face == m_QmCjkFace || (m_QmCjkFace != nullptr && Face == m_VariantFace));
			const int TargetWeight = IsCjkFace ? m_QmCjkCustomFontWeight : m_CustomFontWeight;
			// 字重设置可能已变化：基于缓存的轴范围重算期望坐标，只在真正变化时写入。
			const FT_Fixed Requested = static_cast<FT_Fixed>(TargetWeight * 65536);
			const FT_Fixed Clamped = std::clamp(Requested, State.m_WeightMin, State.m_WeightMax);
			if(State.m_vAppliedCoords[State.m_WeightAxisIndex] == Clamped)
				continue;
			State.m_vAppliedCoords[State.m_WeightAxisIndex] = Clamped;
			FT_Set_Var_Design_Coordinates(Face, static_cast<FT_UInt>(State.m_vAppliedCoords.size()), State.m_vAppliedCoords.data());
			WeightCoordsChanged = true;
		}
		// 只有字重坐标真正变化时才重建字形图集；单纯切换字体面不应清空图集，
		// 否则同一帧内已排版的文本会采样到被清空的纹理而全部消失。
		if(WeightCoordsChanged)
			Clear("font_weight");
		return WeightCoordsChanged;
	}

	void SetCustomFontWeight(const int Weight)
	{
		// 只防垃圾值：真实生效范围由 ApplyCustomFontWeight 按各 face 的 wght 轴
		// 范围钳制（可变字体轴上限可达 1000，不能在此写死 900）。
		const int ClampedWeight = std::clamp(Weight, 1, 5000);
		if(m_CustomFontWeight == ClampedWeight)
			return;
		m_CustomFontWeight = ClampedWeight;
		ApplyCustomFontWeight();
	}

	void SetCustomFontWeightCjk(const int Weight)
	{
		const int ClampedWeight = std::clamp(Weight, 1, 5000);
		if(m_QmCjkCustomFontWeight == ClampedWeight)
			return;
		m_QmCjkCustomFontWeight = ClampedWeight;
		ApplyCustomFontWeight();
	}

	// 可变字重轴范围（整数字重 100~900 语义）；非可变字体返回 false。
	bool CustomFontWeightRange(const char *pFace, int &Min, int &Max)
	{
		FT_Face Resolved = GetFaceByName(pFace);
		if(Resolved == nullptr)
			return false;
		const SQmFaceWeightState &State = QmEnsureFaceWeightState(Resolved);
		if(!State.m_HasWeightAxis)
			return false;
		Min = static_cast<int>((State.m_WeightMin + 32768) / 65536);
		Max = static_cast<int>((State.m_WeightMax + 32768) / 65536);
		return true;
	}

	bool CustomFontHasVariableWeight(const char *pFace) const
	{
		// 复用按 face 缓存的轴状态，避免每次调用都做 FT_Get_MM_Var。
		if(pFace == nullptr)
			return false;
		int Min = 0, Max = 0;
		return const_cast<CGlyphMap *>(this)->CustomFontWeightRange(pFace, Min, Max);
	}

	bool IsIconFaceSelected() const
	{
		return m_SelectedFace == m_IconFace || m_SelectedFace == m_IconBoldFace;
	}

	uint64_t GlyphAtlasRevision() const { return *m_pGlyphAtlasRevision; }
	uint64_t UnsettledMeasurements() const { return m_UnsettledMeasurements; }
	void IncludeMeasuredGlyphs(const SGlyphMetricDependencies &Dependencies)
	{
		if(m_pMeasuredGlyphs)
			m_pMeasuredGlyphs->Merge(Dependencies);
	}

	// 省略号探测会嵌套调用 TextWidth；内层的冷字形也会影响外层是否截断。
	class CMeasureScope
	{
		CGlyphMap &m_Map;
		SGlyphMetricDependencies *m_pOuter;

	public:
		CMeasureScope(CGlyphMap &Map, SGlyphMetricDependencies &Dependencies) :
			m_Map(Map), m_pOuter(std::exchange(Map.m_pMeasuredGlyphs, &Dependencies)) {}
		~CMeasureScope()
		{
			const auto *pMeasured = std::exchange(m_Map.m_pMeasuredGlyphs, m_pOuter);
			m_Map.IncludeMeasuredGlyphs(*pMeasured);
		}
	};
	std::shared_ptr<const uint64_t> GlyphAtlasRevisionSource() const { return m_pGlyphAtlasRevision; }

	void Clear(const char *pReason = "unknown")
	{
		// 清空图集会作废所有已预热字形；记录原因和规模，避免启动预建被
		// 静默浪费（此前只能从首帧同步光栅化反推）。
		char aClearPayload[192];
		str_format(aClearPayload, sizeof(aClearPayload), "event=glyph_atlas_clear reason=%s glyphs=%zu generation=%" PRIu64,
			pReason, m_Glyphs.size(), m_QmGlyphGeneration);
		dbg_msg("textrender/qm", "%s", aClearPayload);
		QmPerfLogPayload("perf/text", aClearPayload);
		m_GlyphRenderRetry.Reset();
		// 已有容器的 UV 随图集清空失效，即使其索引和文字内容仍然有效。
		++*m_pGlyphAtlasRevision;
		DiscardPendingGlyphUploads();
		for(const auto &pTextureData : m_apTextureData)
			mem_zero(pTextureData.get(), m_TextureDimension * m_TextureDimension * sizeof(uint8_t));
		m_FullGlyphUploads = TexturesReady() ? ALL_FONT_TEXTURES : 0;

		m_TextureAtlas.Clear(m_TextureDimension);
		m_QmTraceFirstCjkGlyph = true;
		ResetQmGlyphTasks(false);
		m_aKerningPairs = {};
		m_Glyphs.clear();
		// 字体/语言/图集代际变化后旧热力图不再代表当前字形集合。
		m_QmGlyphMissHeat.clear();
		m_QmGlyphUseHeat.clear();
		m_QmGlyphUseTotal = 0;
		m_QmNameplateGlyphSizes.reset();
		m_QmNameplateGlyphCount = 0;
		m_QmNameplateFrameGlyphNew = 0;
		m_QmNameplateFrameRasterizeMs = 0.0;
		ResetFontLookup();
		InvalidateFacePixelSizeCache();
		// 清空失败同样需要重试，避免新字形采样到旧图集像素。
		FlushPendingGlyphUploads();
	}

	// QmClient: 记录/消费“最近缺失字形”。预热集合与缓存无关，字体图集重建（语言切换）
	// 后正好需要重新预热，因此这里不清空集合。
	void QmRecordRecentGlyphMiss(int Chr, int FontSize)
	{
		m_RecentGlyphs.Record(Chr, FontSize);
		if(!QmPerfEnabled() || Chr <= 0)
			return;
		const uint64_t Key = (static_cast<uint64_t>(static_cast<uint32_t>(FontSize)) << 32) | static_cast<uint32_t>(Chr);
		const auto It = m_QmGlyphMissHeat.find(Key);
		if(It != m_QmGlyphMissHeat.end())
			++It->second;
		else if(m_QmGlyphMissHeat.size() < 4096)
			m_QmGlyphMissHeat.emplace(Key, 1);
	}
	void QmRecordGlyphUse(int Chr, int FontSize)
	{
		if(!QmPerfEnabled() || Chr <= 0)
			return;
		FontSize = std::clamp(FontSize, MIN_FONT_SIZE, MAX_FONT_SIZE);
		++m_QmGlyphUseTotal;
		const uint64_t Key = (static_cast<uint64_t>(static_cast<uint32_t>(FontSize)) << 32) | static_cast<uint32_t>(Chr);
		const auto It = m_QmGlyphUseHeat.find(Key);
		if(It != m_QmGlyphUseHeat.end())
			++It->second;
		else if(m_QmGlyphUseHeat.size() < 8192)
			m_QmGlyphUseHeat.emplace(Key, 1);
	}
	uint64_t QmGlyphUseTotal() const { return m_QmGlyphUseTotal; }
	size_t QmGlyphUseDistinct() const { return m_QmGlyphUseHeat.size(); }
	size_t QmAtlasDimension() const { return m_TextureDimension; }
	int QmAtlasGrowthCount() const { return m_QmAtlasGrowths; }
	// 输出 "字号:码点:次数" 的 top-N 冷字形，供日志比较预热覆盖和字号分布。
	void FormatQmGlyphMissHeat(char *pBuffer, size_t BufferSize, int MaxEntries) const
	{
		if(pBuffer == nullptr || BufferSize == 0)
			return;
		pBuffer[0] = '\0';
		if(MaxEntries <= 0 || m_QmGlyphMissHeat.empty())
			return;
		std::vector<std::pair<uint64_t, uint32_t>> vTop(m_QmGlyphMissHeat.begin(), m_QmGlyphMissHeat.end());
		const size_t Count = std::min(vTop.size(), static_cast<size_t>(MaxEntries));
		std::partial_sort(vTop.begin(), vTop.begin() + Count, vTop.end(), [](const auto &A, const auto &B) { return A.second > B.second; });
		size_t Offset = 0;
		for(size_t i = 0; i < Count; ++i)
		{
			const int FontSize = static_cast<int>(vTop[i].first >> 32);
			const int Chr = static_cast<int>(vTop[i].first & 0xFFFFFFFFu);
			const int Written = str_format(&pBuffer[Offset], BufferSize - Offset, "%s%d:%d:%u", i == 0 ? "" : ";", FontSize, Chr, vTop[i].second);
			if(Written <= 0 || static_cast<size_t>(Written) >= BufferSize - Offset)
				break;
			Offset += static_cast<size_t>(Written);
		}
	}
	// 输出 "字号:码点:次数" 的 top-N 实际使用字形。
	void FormatQmGlyphUseHeat(char *pBuffer, size_t BufferSize, int MaxEntries) const
	{
		if(pBuffer == nullptr || BufferSize == 0)
			return;
		pBuffer[0] = '\0';
		if(MaxEntries <= 0 || m_QmGlyphUseHeat.empty())
			return;
		std::vector<std::pair<uint64_t, uint32_t>> vTop(m_QmGlyphUseHeat.begin(), m_QmGlyphUseHeat.end());
		const size_t Count = std::min(vTop.size(), static_cast<size_t>(MaxEntries));
		std::partial_sort(vTop.begin(), vTop.begin() + Count, vTop.end(), [](const auto &A, const auto &B) { return A.second > B.second; });
		size_t Offset = 0;
		for(size_t i = 0; i < Count; ++i)
		{
			const int FontSize = static_cast<int>(vTop[i].first >> 32);
			const int Chr = static_cast<int>(vTop[i].first & 0xFFFFFFFFu);
			const int Written = str_format(&pBuffer[Offset], BufferSize - Offset, "%s%d:%d:%u", i == 0 ? "" : ";", FontSize, Chr, vTop[i].second);
			if(Written <= 0 || static_cast<size_t>(Written) >= BufferSize - Offset)
				break;
			Offset += static_cast<size_t>(Written);
		}
	}
	size_t QmRecentGlyphMissCount() const { return m_RecentGlyphs.Items().size(); }
	bool QmRecentGlyphPrewarmComplete() const { return m_RecentGlyphs.Remaining() == 0; }
	size_t QmRecentGlyphPrewarmRemaining() const { return m_RecentGlyphs.Remaining(); }
	bool QmLoadRecentGlyphs(IStorage *pStorage, const char *pPath) { return QmRecentGlyphs::LoadFile(pStorage, pPath, m_RecentGlyphs); }
	bool QmSaveRecentGlyphs(IStorage *pStorage, const char *pPath) const { return QmRecentGlyphs::SaveFile(pStorage, pPath, m_RecentGlyphs); }

	bool QmGpuRasterUsable()
	{
		if(g_Config.m_QmTextRasterMode != 2 || m_pGraphics == nullptr)
			return false;
		// 覆盖度已经用 2x SSAA 离屏绘制，不依赖 MSAA。把单采样目标设备也纳入，
		// 避免把支持 render target 的核显/老驱动误判为不支持 GPU 字形路径。
		if(m_pGraphics->IsRenderTargetSupported())
			return true;
		if(!m_QmGpuRasterUnsupportedLogged)
		{
			m_QmGpuRasterUnsupportedLogged = true;
			dbg_msg("textrender/qm", "event=gpu_glyph_raster_unsupported render_targets=%d max_samples=%d reason='%s'",
				m_pGraphics->IsRenderTargetSupported() ? 1 : 0, m_pGraphics->MaxMultisampleRenderTargetSamples(),
				m_pGraphics->RenderTargetSupportReason());
		}
		return false;
	}

	bool QmGlyphWorkerEnabled() const { return m_pEngine != nullptr && g_Config.m_QmTextRasterMode != 0; }
	void QmSetGlyphPrewarmBurst(bool Burst) { m_QmGlyphPrewarmBurst = Burst; }
	size_t QmGlyphWorkerPendingCount() const { return m_QmPendingGlyphTasks.size(); }
	size_t QmGpuPreparedCount() const { return m_QmGpuPreparedGlyphs.size(); }
	int QmGpuBatchActiveCount() const { return (m_QmGpuBatch.Active() ? 1 : 0) + (m_QmGlyphUpload.m_pJob ? 1 : 0); }
	bool QmGlyphBenchmarkActive() const { return m_QmGlyphBenchmark.has_value(); }

	void StartQmGlyphBenchmark(const FontDataMap &FontData, const IClient *pClient)
	{
		if(m_QmGlyphBenchmark || !TexturesReady() || !m_QmPendingGlyphTasks.empty() ||
			(g_Config.m_QmTextRasterMode == 2 && !QmGpuRasterUsable()))
		{
			QmPerfLogPayloadForce("perf/text", "event=glyph_benchmark_error reason=pipeline_busy_or_unavailable", pClient);
			return;
		}
		SQmGlyphBenchmark Benchmark;
		Benchmark.m_Generation = m_QmGlyphGeneration;
		Benchmark.m_Mode = g_Config.m_QmTextRasterMode;
		for(int Offset = 0; Offset < Benchmark.COUNT; ++Offset)
		{
			const int Chr = Benchmark.FIRST + Offset;
			FT_Face &Face = Benchmark.m_aFaces[Offset];
			if(GetCharGlyph(Chr, &Face, false) == 0 || (Offset > 0 && Face != Benchmark.m_aFaces.front()) ||
				m_Glyphs.find(std::make_tuple(Face, Chr, Benchmark.SIZE, false)) != m_Glyphs.end())
			{
				QmPerfLogPayloadForce("perf/text", "event=glyph_benchmark_error reason=expected_cold_keys_in_one_font", pClient);
				return;
			}
		}
		char aPayload[320];
		str_format(aPayload, sizeof(aPayload), "event=glyph_benchmark_begin mode=%d count=%d px=%d first=%d family='%s' style='%s'",
			Benchmark.m_Mode, Benchmark.COUNT, Benchmark.SIZE, Benchmark.FIRST,
			Benchmark.m_aFaces.front()->family_name ? Benchmark.m_aFaces.front()->family_name : "",
			Benchmark.m_aFaces.front()->style_name ? Benchmark.m_aFaces.front()->style_name : "");
		QmPerfLogPayloadForce("perf/text", aPayload, pClient);
		Benchmark.m_Start = time_get_nanoseconds();
		m_QmGlyphBenchmark = Benchmark;
		for(int Offset = 0; Offset < Benchmark.COUNT; ++Offset)
		{
			const int Chr = Benchmark.FIRST + Offset;
			bool Accepted;
			if(Benchmark.m_Mode == 0)
			{
				const SGlyph *pGlyph = GetGlyph(Chr, Benchmark.SIZE);
				Accepted = pGlyph && pGlyph->m_Chr == Chr && pGlyph->m_Face == Benchmark.m_aFaces[Offset];
			}
			else
				Accepted = QmPrewarmGlyphTask(Chr, Benchmark.SIZE, FontData) == EQmGlyphPrewarmResult::QUEUED;
			if(!Accepted)
			{
				m_QmGlyphBenchmark.reset();
				QmPerfLogPayloadForce("perf/text", "event=glyph_benchmark_error reason=request_failed", pClient);
				return;
			}
		}
		if(Benchmark.m_Mode == 0)
			FinishQmGlyphBenchmark(FlushPendingGlyphUploads(true), pClient);
	}

	void FinishQmGlyphBenchmark(bool UploadsAccepted, const IClient *pClient)
	{
		if(!m_QmGlyphBenchmark)
			return;
		const SQmGlyphBenchmark &Benchmark = *m_QmGlyphBenchmark;
		const auto Now = time_get_nanoseconds();
		if(Benchmark.m_Generation != m_QmGlyphGeneration || Benchmark.m_Mode != g_Config.m_QmTextRasterMode ||
			Now - Benchmark.m_Start >= std::chrono::seconds(10))
		{
			m_QmGlyphBenchmark.reset();
			QmPerfLogPayloadForce("perf/text", "event=glyph_benchmark_error reason=invalidated_or_timed_out", pClient);
			return;
		}
		if(!UploadsAccepted)
			return;
		for(int Offset = 0; Offset < Benchmark.COUNT; ++Offset)
		{
			const auto Found = m_Glyphs.find(std::make_tuple(Benchmark.m_aFaces[Offset], Benchmark.FIRST + Offset, Benchmark.SIZE, false));
			if(Found == m_Glyphs.end() || Found->second.m_State != SGlyph::EState::RENDERED)
				return;
		}
		char aPayload[240];
		str_format(aPayload, sizeof(aPayload), "event=glyph_benchmark_done mode=%d ready=%d wall_ms=%.3f worker_jobs=%d gpu_glyphs=%d gpu_fallbacks=%d",
			Benchmark.m_Mode, Benchmark.COUNT, std::chrono::duration<double, std::milli>(time_get_nanoseconds() - Benchmark.m_Start).count(),
			Benchmark.m_WorkerJobs, Benchmark.m_GpuGlyphs, Benchmark.m_GpuFallbacks);
		m_QmGlyphBenchmark.reset();
		QmPerfLogPayloadForce("perf/text", aPayload, pClient);
	}

	EQmGlyphPrewarmResult QmPrewarmGlyphTask(int Chr, int FontSize,
		const std::unordered_map<FT_Face, std::pair<const FT_Byte *, FT_Long>> &FontData)
	{
		if(!QmGlyphWorkerEnabled() || Chr <= 0)
			return EQmGlyphPrewarmResult::REJECTED;
		FontSize = std::clamp(FontSize, MIN_FONT_SIZE, MAX_FONT_SIZE);
		FT_Face Face = nullptr;
		const FT_UInt GlyphIndex = GetCharGlyph(Chr, &Face, false);
		if(GlyphIndex == 0 || Face == nullptr)
			return EQmGlyphPrewarmResult::UNSUPPORTED;

		const auto Key = std::make_tuple(Face, Chr, FontSize, false);
		const auto Existing = m_Glyphs.find(Key);
		if(Existing != m_Glyphs.end())
		{
			switch(Existing->second.m_State)
			{
			case SGlyph::EState::RENDERED:
				return EQmGlyphPrewarmResult::READY;
			case SGlyph::EState::ERROR:
				return EQmGlyphPrewarmResult::UNSUPPORTED;
			case SGlyph::EState::QUEUED:
				// pending 集合缺失说明任务已失败或结果被丢弃；允许重新排队一次。
				if(m_QmPendingGlyphTasks.find(Key) != m_QmPendingGlyphTasks.end())
					return EQmGlyphPrewarmResult::QUEUED;
				Existing->second.m_State = SGlyph::EState::RETRY;
				return EQmGlyphPrewarmResult::RETRY;
			case SGlyph::EState::RETRY:
				return EQmGlyphPrewarmResult::RETRY;
			case SGlyph::EState::UNINITIALIZED:
			default:
				break;
			}
		}
		// 任务可能仍在后台运行，同一代次的同一字形只能登记一次。
		if(m_QmPendingGlyphTasks.find(Key) != m_QmPendingGlyphTasks.end())
			return EQmGlyphPrewarmResult::QUEUED;
		if(m_QmPendingGlyphTasks.size() >= QM_MAX_PENDING_GLYPH_TASKS)
			return EQmGlyphPrewarmResult::REJECTED;
		const auto Source = FontData.find(Face);
		if(Source == FontData.end() || Source->second.first == nullptr || Source->second.second <= 0)
			return EQmGlyphPrewarmResult::REJECTED;

		try
		{
			SGlyph &Glyph = Existing != m_Glyphs.end() ? Existing->second : m_Glyphs[Key];
			Glyph.m_HasQueuedMetrics = Glyph.HasMetricsOnly();
			Glyph.m_State = SGlyph::EState::QUEUED;
			Glyph.m_FontSize = FontSize;
			Glyph.m_Nameplate = false;
			Glyph.m_Face = Face;
			Glyph.m_Chr = Chr;
			Glyph.m_GlyphIndex = GlyphIndex;

			SQmGlyphWorkerTask Task;
			Task.m_Key = Key;
			Task.m_GlyphIndex = GlyphIndex;
			Task.m_pFontData = Source->second.first;
			Task.m_FontDataSize = Source->second.second;
			Task.m_FaceIndex = Face->face_index;
			Task.m_FontSize = FontSize;
			Task.m_Generation = m_QmGlyphGeneration;
			Task.m_GpuGeometry = QmGpuRasterUsable();
			const SQmFaceWeightState &WeightState = QmEnsureFaceWeightState(Face);
			Task.m_vVarCoords = WeightState.m_vAppliedCoords;

			const auto PendingInsert = m_QmPendingGlyphTasks.emplace(Key, m_QmGlyphGeneration);
			if(!PendingInsert.second)
				return EQmGlyphPrewarmResult::QUEUED;
			try
			{
				m_vQmPendingGlyphTasks.push_back(std::move(Task));
			}
			catch(...)
			{
				if(const auto Pending = m_QmPendingGlyphTasks.find(Key); Pending != m_QmPendingGlyphTasks.end() && Pending->second == m_QmGlyphGeneration)
					m_QmPendingGlyphTasks.erase(Pending);
				throw;
			}
			++m_QmPerfGlyphWorkerQueued;
			return EQmGlyphPrewarmResult::QUEUED;
		}
		catch(const std::bad_alloc &)
		{
			if(const auto It = m_Glyphs.find(Key); It != m_Glyphs.end() && It->second.m_State == SGlyph::EState::QUEUED)
				It->second.m_State = SGlyph::EState::RETRY;
			return EQmGlyphPrewarmResult::REJECTED;
		}
	}

	// 只为不可见文本安排后台预热。返回 true 表示全部字形已可同步构建容器；
	// 返回 false 时调用方必须保留旧内容或稍后重试，禁止拿缺失字形的容器充数。
	bool QmQueueTextGlyphsForPrewarm(const char *pText, int FontSize, int MaxGlyphs,
		const std::unordered_map<FT_Face, std::pair<const FT_Byte *, FT_Long>> &FontData,
		int *pNewlyQueued = nullptr, bool *pAllScheduled = nullptr)
	{
		if(pNewlyQueued != nullptr)
			*pNewlyQueued = 0;
		if(pAllScheduled != nullptr)
			*pAllScheduled = false;
		if(!QmGlyphWorkerEnabled() || pText == nullptr)
		{
			if(pAllScheduled != nullptr)
				*pAllScheduled = true;
			return true;
		}
		const size_t PendingBefore = m_QmPendingGlyphTasks.size();
		FontSize = std::clamp(FontSize, MIN_FONT_SIZE, MAX_FONT_SIZE);
		int Queued = 0;
		bool NotReady = false;
		bool Rejected = false;
		bool RetryPending = false;
		const char *pCursor = pText;
		while(*pCursor != '\0')
		{
			const int Chr = str_utf8_decode(&pCursor);
			if(Chr <= 0)
				break;
			// 控制字符不产生字形；换行和缩进由布局处理。
			if(Chr < 0x20)
				continue;
			const EQmGlyphPrewarmResult Result = QmPrewarmGlyphTask(Chr, FontSize, FontData);
			if(Result == EQmGlyphPrewarmResult::READY || Result == EQmGlyphPrewarmResult::UNSUPPORTED)
				continue;
			NotReady = true;
			if(Result == EQmGlyphPrewarmResult::REJECTED)
			{
				Rejected = true;
				break;
			}
			if(Result == EQmGlyphPrewarmResult::RETRY)
				RetryPending = true;
			if(++Queued >= MaxGlyphs)
				break;
		}
		const size_t PendingAfter = m_QmPendingGlyphTasks.size();
		if(pNewlyQueued != nullptr)
			*pNewlyQueued = PendingAfter > PendingBefore ? static_cast<int>(PendingAfter - PendingBefore) : 0;
		if(pAllScheduled != nullptr)
			*pAllScheduled = !Rejected && !RetryPending && *pCursor == '\0';
		return !NotReady;
	}

	// 图标等单字形预热：只排后台任务，不在这里同步光栅化。
	// 只有队列满（REJECTED）值得让调用方保留游标；RETRY/UNSUPPORTED 必须
	// 推进，否则单个失败字形会永久卡住后续图标字号。
	EQmGlyphQueueResult QmQueueGlyphForPrewarm(int Chr, int FontSize, const FontDataMap &FontData)
	{
		if(!QmGlyphWorkerEnabled() || Chr <= 0)
			return EQmGlyphQueueResult::REJECTED;
		switch(QmPrewarmGlyphTask(Chr, std::clamp(FontSize, MIN_FONT_SIZE, MAX_FONT_SIZE), FontData))
		{
		case EQmGlyphPrewarmResult::READY:
		case EQmGlyphPrewarmResult::QUEUED:
			return EQmGlyphQueueResult::QUEUED_OR_READY;
		case EQmGlyphPrewarmResult::UNSUPPORTED:
			return EQmGlyphQueueResult::UNSUPPORTED;
		case EQmGlyphPrewarmResult::RETRY:
			return EQmGlyphQueueResult::RETRY;
		case EQmGlyphPrewarmResult::REJECTED:
			return EQmGlyphQueueResult::REJECTED;
		}
		return EQmGlyphQueueResult::REJECTED;
	}

	// 把主线程收集的任务切成有界批次提交给引擎 job pool。批次限制避免加载阶段
	// 一次制造上千个 shared_ptr/job 对象，也避免挤占文件与网络任务。
	void SubmitQmGlyphTasks()
	{
		if(m_vQmPendingGlyphTasks.empty())
			return;
		static constexpr int MAX_BURST_JOBS = 8;
		static const int BurstLimit = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 1, QM_MAX_ACTIVE_GLYPH_JOBS, MAX_BURST_JOBS);
		const int ActiveLimit = m_QmGlyphPrewarmBurst ? BurstLimit : QM_MAX_ACTIVE_GLYPH_JOBS;
		const int Available = std::min(m_QmGlyphPrewarmBurst ? MAX_BURST_JOBS : QM_MAX_GLYPH_SUBMIT_BATCHES_PER_FRAME,
			ActiveLimit - m_pQmGlyphWorkerState->ActiveJobs());
		if(Available <= 0)
			return;

		const size_t JobBatch = m_QmGlyphPrewarmBurst ? 64 : QM_GLYPH_JOB_BATCH;
		std::array<std::shared_ptr<CQmGlyphRasterJob>, MAX_BURST_JOBS> apPrepared;
		std::array<std::shared_ptr<IJob>, MAX_BURST_JOBS> apJobs;
		size_t Count = 0;
		while(m_QmPendingGlyphHead < m_vQmPendingGlyphTasks.size() && Count < static_cast<size_t>(Available))
		{
			const size_t BatchCount = std::min(JobBatch, m_vQmPendingGlyphTasks.size() - m_QmPendingGlyphHead);
			try
			{
				apPrepared[Count] = std::make_shared<CQmGlyphRasterJob>(m_pQmGlyphWorkerState,
					std::span(m_vQmPendingGlyphTasks).subspan(m_QmPendingGlyphHead, BatchCount));
			}
			catch(const std::bad_alloc &)
			{
				// job 在移动前先分配全部存储，失败时仍从同一位置重试。
				break;
			}
			apJobs[Count] = apPrepared[Count];
			++Count;
			m_QmPendingGlyphHead += BatchCount;
		}
		if(Count == 0)
			return;
		// 消费掉至少一半才整理一次，避免每批都搬移队尾数百个任务。
		if(m_QmPendingGlyphHead == m_vQmPendingGlyphTasks.size())
		{
			m_vQmPendingGlyphTasks.clear();
			m_QmPendingGlyphHead = 0;
		}
		else if(m_QmPendingGlyphHead >= m_vQmPendingGlyphTasks.size() - m_QmPendingGlyphHead)
		{
			m_vQmPendingGlyphTasks.erase(m_vQmPendingGlyphTasks.begin(), m_vQmPendingGlyphTasks.begin() + m_QmPendingGlyphHead);
			m_QmPendingGlyphHead = 0;
		}

		const size_t Accepted = m_pEngine == nullptr ? 0 : m_pEngine->TryAddJobs(std::span(apJobs).first(Count));
		m_QmPerfGlyphWorkerJobs += static_cast<int>(Accepted);
		if(m_QmGlyphBenchmark)
			m_QmGlyphBenchmark->m_WorkerJobs += static_cast<int>(Accepted);
		for(size_t Index = Accepted; Index < Count; ++Index)
		{
			for(const auto &Task : apPrepared[Index]->Tasks())
			{
				const auto Pending = m_QmPendingGlyphTasks.find(Task.m_Key);
				if(Pending == m_QmPendingGlyphTasks.end() || Pending->second != Task.m_Generation)
					continue;
				m_QmPendingGlyphTasks.erase(Pending);
				const auto It = m_Glyphs.find(Task.m_Key);
				if(It != m_Glyphs.end() && It->second.m_State == SGlyph::EState::QUEUED)
					It->second.m_State = SGlyph::EState::RETRY;
			}
		}
	}

	void ApplyQmGlyphWorkerResult(SQmGlyphWorkerResult &Result, const FontDataMap *pFontData)
	{
		const auto Pending = m_QmPendingGlyphTasks.find(Result.m_Key);
		if(Result.m_Generation != m_QmGlyphGeneration)
		{
			if(Pending != m_QmPendingGlyphTasks.end() && Pending->second == Result.m_Generation)
				m_QmPendingGlyphTasks.erase(Pending);
			return;
		}
		const auto It = m_Glyphs.find(Result.m_Key);
		if(It == m_Glyphs.end() ||
			(It->second.m_State != SGlyph::EState::QUEUED && It->second.m_State != SGlyph::EState::MEASURED))
		{
			if(Pending != m_QmPendingGlyphTasks.end() && Pending->second == Result.m_Generation)
				m_QmPendingGlyphTasks.erase(Pending);
			return;
		}
		SGlyph &Glyph = It->second;
		if(Result.m_Status == EQmGlyphRenderResult::UNSUPPORTED)
		{
			if(Result.m_WasGpuGeometry)
			{
				// GPU 几何失败不是字形本身不可用；必须改排 CPU worker，
				// 否则预热被标 ERROR，可见页再次同步光栅化。
				QueueQmGpuCpuFallback(Result.m_Key, Result.m_Generation, pFontData);
				return;
			}
			if(Pending != m_QmPendingGlyphTasks.end() && Pending->second == Result.m_Generation)
				m_QmPendingGlyphTasks.erase(Pending);
			Glyph.m_State = SGlyph::EState::ERROR;
			return;
		}
		if(Result.m_Status == EQmGlyphRenderResult::RETRY)
		{
			if(Result.m_WasGpuGeometry)
			{
				QueueQmGpuCpuFallback(Result.m_Key, Result.m_Generation, pFontData);
				return;
			}
			if(Pending != m_QmPendingGlyphTasks.end() && Pending->second == Result.m_Generation)
				m_QmPendingGlyphTasks.erase(Pending);
			Glyph.m_State = SGlyph::EState::RETRY;
			return;
		}
		if(Result.m_HasGeometry)
		{
			// 轮廓几何已就绪，但填充覆盖度还要等 GPU 读回；pending 继续占位，
			// 防止同一字形在 GPU 批次完成前被重复排队。
			if(Pending == m_QmPendingGlyphTasks.end() || Pending->second != Result.m_Generation)
			{
				Glyph.m_State = SGlyph::EState::RETRY;
				return;
			}
			try
			{
				const int Height = Result.m_Geometry.m_Height;
				m_QmGpuPreparedGlyphs.Push(Height, {Result.m_Key, Result.m_Generation, std::move(Result.m_Geometry)});
			}
			catch(const std::bad_alloc &)
			{
				if(Pending != m_QmPendingGlyphTasks.end() && Pending->second == Result.m_Generation)
					m_QmPendingGlyphTasks.erase(Pending);
				Glyph.m_State = SGlyph::EState::RETRY;
			}
			return;
		}
		if(Pending != m_QmPendingGlyphTasks.end() && Pending->second == Result.m_Generation)
			m_QmPendingGlyphTasks.erase(Pending);
		try
		{
			const EQmGlyphRenderResult CommitResult = CommitRasterizedGlyph(Glyph,
				Result.m_Bitmap.m_Width, Result.m_Bitmap.m_Height, Result.m_Bitmap.m_CharWidth, Result.m_Bitmap.m_CharHeight,
				Result.m_Bitmap.m_OffsetX, Result.m_Bitmap.m_OffsetY, Result.m_Bitmap.m_AdvanceX,
				Result.m_Bitmap.m_LayoutWidth, Result.m_Bitmap.m_LayoutBearingX,
				Result.m_Bitmap.m_vFill.data(), Result.m_Bitmap.m_vOutline.data(), false);
			Glyph.m_State = CommitResult == EQmGlyphRenderResult::SUCCESS     ? SGlyph::EState::RENDERED :
					CommitResult == EQmGlyphRenderResult::UNSUPPORTED ? SGlyph::EState::ERROR :
											    SGlyph::EState::RETRY;
			if(Glyph.m_State == SGlyph::EState::RENDERED)
			{
				++m_QmPerfGlyphWorkerCompleted;
				m_QmPerfGlyphWorkerRasterizeMs += Result.m_RasterizeMs;
			}
		}
		catch(const std::bad_alloc &)
		{
			Glyph.m_State = SGlyph::EState::RETRY;
		}
	}

	void QueueQmGpuCpuFallback(const std::tuple<FT_Face, int, int, bool> &Key, uint64_t Generation, const FontDataMap *pFontData)
	{
		const auto Pending = m_QmPendingGlyphTasks.find(Key);
		if(Pending == m_QmPendingGlyphTasks.end() || Pending->second != Generation || Generation != m_QmGlyphGeneration)
			return;
		const auto GlyphIt = m_Glyphs.find(Key);
		if(GlyphIt == m_Glyphs.end() ||
			(GlyphIt->second.m_State != SGlyph::EState::QUEUED && GlyphIt->second.m_State != SGlyph::EState::MEASURED))
			return;
		SGlyph &Glyph = GlyphIt->second;
		if(m_QmGlyphBenchmark && m_QmGlyphBenchmark->Contains(Glyph))
			++m_QmGlyphBenchmark->m_GpuFallbacks;
		if(g_Config.m_QmTextRasterMode == 0)
		{
			m_QmPendingGlyphTasks.erase(Pending);
			Glyph.m_State = SGlyph::EState::RETRY;
			++m_QmPerfGpuFallbacks;
			return;
		}
		FT_Face Face = std::get<0>(Key);
		if(pFontData == nullptr)
		{
			m_QmPendingGlyphTasks.erase(Pending);
			Glyph.m_State = SGlyph::EState::RETRY;
			++m_QmPerfGpuFallbacks;
			return;
		}
		const auto Source = pFontData->find(Face);
		if(Source == pFontData->end() || Source->second.first == nullptr || Source->second.second <= 0)
		{
			m_QmPendingGlyphTasks.erase(Pending);
			Glyph.m_State = SGlyph::EState::RETRY;
			++m_QmPerfGpuFallbacks;
			return;
		}
		try
		{
			SQmGlyphWorkerTask Task;
			Task.m_Key = Key;
			Task.m_GlyphIndex = Glyph.m_GlyphIndex;
			Task.m_pFontData = Source->second.first;
			Task.m_FontDataSize = Source->second.second;
			Task.m_FaceIndex = Face->face_index;
			Task.m_FontSize = Glyph.m_FontSize;
			Task.m_Generation = Generation;
			Task.m_GpuGeometry = false;
			const SQmFaceWeightState &WeightState = QmEnsureFaceWeightState(Face);
			Task.m_vVarCoords = WeightState.m_vAppliedCoords;
			Glyph.m_HasQueuedMetrics = Glyph.HasMetricsOnly();
			Glyph.m_State = SGlyph::EState::QUEUED;
			m_vQmPendingGlyphTasks.push_back(std::move(Task));
			++m_QmPerfGpuFallbacks;
		}
		catch(const std::bad_alloc &)
		{
			m_QmPendingGlyphTasks.erase(Pending);
			Glyph.m_State = SGlyph::EState::RETRY;
			++m_QmPerfGpuFallbacks;
		}
	}

	void FallbackQmGpuPreparedGlyphs(const FontDataMap *pFontData)
	{
		m_QmGpuPreparedGlyphs.Consume([&](const SQmGpuPreparedGlyph &Prepared) {
			QueueQmGpuCpuFallback(Prepared.m_Key, Prepared.m_Generation, pFontData);
			return TReadyGlyphs::EAction::TAKE;
		});
	}

	void FallbackQmGpuPlacements(const FontDataMap *pFontData)
	{
		for(const auto &Placement : m_QmGpuBatch.m_vPlacements)
			QueueQmGpuCpuFallback(Placement.m_Key, Placement.m_Generation, pFontData);
		m_QmGpuBatch.m_vPlacements.clear();
		m_QmGpuBatch.m_Image.Free();
		m_QmGpuBatch.m_Readback.Cancel(m_pGraphics);
	}

	void FallbackQmGlyphUpload(const FontDataMap *pFontData)
	{
		for(size_t i = m_QmGlyphUpload.m_ApplyIndex; i < m_QmGlyphUpload.m_vPlacements.size(); ++i)
		{
			const auto &Placement = m_QmGlyphUpload.m_vPlacements[i];
			QueueQmGpuCpuFallback(Placement.m_Key, Placement.m_Generation, pFontData);
		}
		m_QmGlyphUpload.Reset();
	}

	void DiscardQmGpuWork()
	{
		m_QmGpuPreparedGlyphs.clear();
		m_QmGlyphUpload.Reset();
		m_QmGpuBatch.m_Readback.Cancel(m_pGraphics);
		m_QmGpuBatch.m_vPlacements.clear();
		m_QmGpuBatch.m_Image.Free();
	}

	bool StartQmGlyphUpload()
	{
		if(!m_pEngine)
			return false;
		try
		{
			auto pJob = std::make_shared<CGlyphMaskJob>();
			for(const auto &Placement : m_QmGpuBatch.m_vPlacements)
			{
				const auto &Geometry = Placement.m_Geometry;
				if(!pJob->m_Masks.Add(Placement.m_X, Placement.m_Y, Geometry.m_Width, Geometry.m_Height,
					   std::get<2>(Placement.m_Key), Geometry.m_FillRule))
					return false;
			}
			pJob->m_Pixels.Image() = std::move(m_QmGpuBatch.m_Image);
			if(!m_pEngine->TryAddJob(pJob))
				return false;
			m_QmGlyphUpload.m_pJob = std::move(pJob);
			m_QmGlyphUpload.m_vPlacements.swap(m_QmGpuBatch.m_vPlacements);
			return true;
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
	}

	void ApplyQmGlyphUpload(const FontDataMap *pFontData)
	{
		auto &Upload = m_QmGlyphUpload;
		const auto &pJob = Upload.m_pJob;
		if(!pJob || !pJob->Finished())
			return;
		if(pJob->State() != IJob::STATE_DONE || !pJob->m_Ready)
		{
			FallbackQmGlyphUpload(pFontData);
			return;
		}
		// 主线程保留图集写入预算。可见文字已抢先生成时跳过该项，不覆盖较新的字形。
		const auto Deadline = time_get_nanoseconds() + std::chrono::microseconds(500);
		const size_t StartIndex = Upload.m_ApplyIndex;
		while(Upload.m_ApplyIndex < Upload.m_vPlacements.size())
		{
			if(Upload.m_ApplyIndex != StartIndex && time_get_nanoseconds() >= Deadline)
				break;
			const size_t Index = Upload.m_ApplyIndex++;
			const auto &Placement = Upload.m_vPlacements[Index];
			const auto GlyphIt = m_Glyphs.find(Placement.m_Key);
			if(GlyphIt == m_Glyphs.end() || Placement.m_Generation != m_QmGlyphGeneration ||
				(GlyphIt->second.m_State != SGlyph::EState::QUEUED && GlyphIt->second.m_State != SGlyph::EState::MEASURED))
			{
				if(const auto Pending = m_QmPendingGlyphTasks.find(Placement.m_Key);
					Pending != m_QmPendingGlyphTasks.end() && Pending->second == Placement.m_Generation)
					m_QmPendingGlyphTasks.erase(Pending);
				continue;
			}
			SGlyph &Glyph = GlyphIt->second;
			const auto &Geometry = Placement.m_Geometry;
			const EQmGlyphRenderResult Result = CommitRasterizedGlyph(Glyph,
				Geometry.m_Width, Geometry.m_Height, Geometry.m_CharWidth, Geometry.m_CharHeight,
				Geometry.m_OffsetX, Geometry.m_OffsetY, Geometry.m_AdvanceX,
				Geometry.m_LayoutWidth, Geometry.m_LayoutBearingX, pJob->m_Masks.Fill(Index), pJob->m_Masks.Outline(Index), false);
			Glyph.m_State = Result == EQmGlyphRenderResult::SUCCESS     ? SGlyph::EState::RENDERED :
					Result == EQmGlyphRenderResult::UNSUPPORTED ? SGlyph::EState::ERROR :
										      SGlyph::EState::RETRY;
			if(const auto Pending = m_QmPendingGlyphTasks.find(Placement.m_Key);
				Pending != m_QmPendingGlyphTasks.end() && Pending->second == Placement.m_Generation)
				m_QmPendingGlyphTasks.erase(Pending);
			if(Glyph.m_State == SGlyph::EState::RENDERED)
			{
				++m_QmPerfGpuGlyphs;
				if(m_QmGlyphBenchmark && m_QmGlyphBenchmark->Contains(Glyph))
					++m_QmGlyphBenchmark->m_GpuGlyphs;
			}
		}
		if(Upload.m_ApplyIndex >= Upload.m_vPlacements.size())
			Upload.Reset();
	}

	void PollQmGpuBatch(const FontDataMap *pFontData)
	{
		if((!m_QmGpuBatch.Active() && !m_QmGlyphUpload.m_pJob) || !m_pGraphics || !QmGpuRasterUsable())
			return;
		const auto PollStart = QmPerfEnabled() ? time_get_nanoseconds() : std::chrono::nanoseconds(0);
		ApplyQmGlyphUpload(pFontData);
		if(m_QmGpuBatch.m_Readback.Pending())
		{
			using EProgress = CDeferredTargetReadback::EProgress;
			const auto Progress = m_QmGpuBatch.m_Readback.Advance(*m_pGraphics, m_QmGpuBatch.m_Target, m_QmGpuBatch.m_WriteRevision, m_QmGpuBatch.m_Image);
			if(Progress == EProgress::READY)
				++m_QmPerfGpuReadbacks;
			else if(Progress != EProgress::PENDING)
			{
				// 三角形已随命令交给后端。丢写后按原字形重建，不能把旧画布的像素写进新字形。
				FallbackQmGpuPlacements(pFontData);
			}
		}
		if(!m_QmGlyphUpload.m_pJob && m_QmGpuBatch.m_Image.m_pData && !StartQmGlyphUpload())
			FallbackQmGpuPlacements(pFontData);
		if(QmPerfEnabled())
			m_QmPerfGpuApplyMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - PollStart).count();
	}

	void SubmitQmGpuBatch(const FontDataMap *pFontData)
	{
		if(!QmGpuRasterUsable() || m_pGraphics == nullptr)
		{
			// 运行时从 mode 2 切回 0/1 或设备能力消失时，把在途 GPU 工作
			// 排回 CPU worker 或退回同步路径，不能让 pending 永久停在 QUEUED。
			if(m_QmGlyphUpload.m_pJob)
				FallbackQmGlyphUpload(pFontData);
			if(m_QmGpuBatch.Active())
				FallbackQmGpuPlacements(pFontData);
			if(!m_QmGpuPreparedGlyphs.empty())
				FallbackQmGpuPreparedGlyphs(pFontData);
			return;
		}
		if(m_QmGpuBatch.Active() || m_QmGpuPreparedGlyphs.empty())
			return;
		if(m_QmGpuPreparedGlyphs.size() > QM_GPU_MAX_PREPARED_GLYPHS)
		{
			FallbackQmGpuPreparedGlyphs(pFontData);
			return;
		}

		// 从取走网格到提交读回共用一个写入代次。暂停期间保留已准备的网格。
		m_QmGpuBatch.m_WriteRevision = m_pGraphics->RenderTargetWriteRevision();
		if(!m_QmGpuBatch.m_WriteRevision)
			return;

		const int TargetSize = QM_GPU_TARGET_DIM * QM_GPU_SUPERSAMPLE;
		if(!m_QmGpuBatch.m_Target.IsValid())
		{
			// 2x SSAA 已在目标分辨率上完成覆盖度采样，再叠加 MSAA 只会增加
			// resolve 成本。单采样目标覆盖所有 render target 设备。
			constexpr int Samples = 1;
			m_QmGpuBatch.m_Target = m_pGraphics->CreateRenderTarget(TargetSize, TargetSize, Samples);
			if(!m_QmGpuBatch.m_Target.IsValid())
			{
				if(!m_QmGpuRasterUnsupportedLogged)
				{
					m_QmGpuRasterUnsupportedLogged = true;
					dbg_msg("textrender/qm", "event=gpu_glyph_raster_target_failed size=%d samples=%d reason='%s'",
						TargetSize, Samples, m_pGraphics->RenderTargetSupportReason());
				}
				FallbackQmGpuPreparedGlyphs(pFontData);
				return;
			}
		}

		const auto PrepareStart = QmPerfEnabled() ? time_get_nanoseconds() : std::chrono::nanoseconds(0);
		constexpr int Gutter = 2;
		constexpr int MaxDimension = (QM_GPU_TARGET_DIM * QM_GPU_SUPERSAMPLE - 2 * Gutter) / QM_GPU_SUPERSAMPLE;
		int CursorX = Gutter;
		int CursorY = Gutter;
		ivec2 Extent(0, 0);
		int RowHeight = 0;
		size_t BatchTriangles = 0;
		std::array<std::vector<IGraphics::TSolidTriangle>, QM_GPU_MAX_BATCH_GLYPHS> aMeshes;
		std::array<IGraphics::SSolidTriangleList, QM_GPU_MAX_BATCH_GLYPHS> aLists;
		auto &vPlacements = m_QmGpuBatch.m_vPlacements;
		const auto PackDeadline = time_get_nanoseconds() + std::chrono::microseconds(500);
		try
		{
			vPlacements.reserve(std::min(QM_GPU_MAX_BATCH_GLYPHS, m_QmGpuPreparedGlyphs.size()));
			size_t Visited = 0;
			m_QmGpuPreparedGlyphs.Consume([&](SQmGpuPreparedGlyph &Prepared) {
				using EAction = TReadyGlyphs::EAction;
				if(vPlacements.size() == QM_GPU_MAX_BATCH_GLYPHS || BatchTriangles == QM_GPU_MAX_BATCH_TRIANGLES ||
					(Visited++ != 0 && time_get_nanoseconds() >= PackDeadline))
					return EAction::STOP;

				// 急用字形可能已在本帧同步生成，不再占用画布或覆盖新一代任务。
				const auto Pending = m_QmPendingGlyphTasks.find(Prepared.m_Key);
				if(Pending == m_QmPendingGlyphTasks.end() || Pending->second != Prepared.m_Generation)
					return EAction::TAKE;
				const auto It = m_Glyphs.find(Prepared.m_Key);
				if(It == m_Glyphs.end() || Prepared.m_Generation != m_QmGlyphGeneration ||
					(It->second.m_State != SGlyph::EState::QUEUED && It->second.m_State != SGlyph::EState::MEASURED))
				{
					m_QmPendingGlyphTasks.erase(Pending);
					return EAction::TAKE;
				}
				auto &Mesh = Prepared.m_Geometry;
				if(Mesh.m_Width <= 0 || Mesh.m_Height <= 0)
				{
					const auto Result = CommitRasterizedGlyph(It->second, 0, 0, 0, 0, Mesh.m_OffsetX, Mesh.m_OffsetY,
						Mesh.m_AdvanceX, Mesh.m_LayoutWidth, Mesh.m_LayoutBearingX, nullptr, nullptr, false);
					It->second.m_State = Result == EQmGlyphRenderResult::SUCCESS ? SGlyph::EState::RENDERED : SGlyph::EState::RETRY;
					m_QmPendingGlyphTasks.erase(Pending);
					return EAction::TAKE;
				}
				if(Mesh.m_Width > MaxDimension || Mesh.m_Height > MaxDimension)
				{
					QueueQmGpuCpuFallback(Prepared.m_Key, Prepared.m_Generation, pFontData);
					return EAction::TAKE;
				}
				if(BatchTriangles + Mesh.m_vTriangles.size() > QM_GPU_MAX_BATCH_TRIANGLES ||
					(!vPlacements.empty() && Mesh.m_FillRule != vPlacements.front().m_Geometry.m_FillRule))
					return EAction::SKIP;

				const int Width = Mesh.m_Width * QM_GPU_SUPERSAMPLE;
				const int Height = Mesh.m_Height * QM_GPU_SUPERSAMPLE;
				const bool Wrap = CursorX + Width + Gutter > TargetSize;
				const int X = Wrap ? Gutter : CursorX;
				const int Y = Wrap ? CursorY + RowHeight + Gutter : CursorY;
				if(Y + Height + Gutter > TargetSize)
					return EAction::SKIP;
				const size_t Index = vPlacements.size();
				vPlacements.push_back({Prepared.m_Key, Prepared.m_Generation, X, Y, static_cast<const SQmGlyphMetrics &>(Mesh)});
				BatchTriangles += Mesh.m_vTriangles.size();
				aMeshes[Index] = std::move(Mesh.m_vTriangles);
				aLists[Index] = {aMeshes[Index], vec2(X, Y)};
				Extent.x = std::max(Extent.x, X + Width);
				Extent.y = std::max(Extent.y, Y + Height);
				CursorX = X + Width + Gutter;
				CursorY = Y;
				RowHeight = Wrap ? Height : std::max(RowHeight, Height);
				return EAction::TAKE;
			});
		}
		catch(const std::bad_alloc &)
		{
			FallbackQmGpuPlacements(pFontData);
			FallbackQmGpuPreparedGlyphs(pFontData);
			return;
		}
		if(vPlacements.empty())
			return;

		const bool NonZeroFill = vPlacements.front().m_Geometry.m_FillRule == EQmGlyphFillRule::NON_ZERO;
		const ColorRGBA ClearColor = NonZeroFill ? ColorRGBA(0.0f, 0.0f, 0.0f, 1.0f) : ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		if(!m_pGraphics->BeginRenderTarget(m_QmGpuBatch.m_Target, ClearColor))
		{
			FallbackQmGpuPlacements(pFontData);
			return;
		}
		m_pGraphics->TextureClear();
		m_pGraphics->MapScreen(0.0f, 0.0f, static_cast<float>(TargetSize), static_cast<float>(TargetSize));
		if(NonZeroFill)
			m_pGraphics->BlendAdditive();
		else
			m_pGraphics->BlendNone();
		m_pGraphics->TrianglesBegin();
		bool DrawFailed = false;
		try
		{
			m_pGraphics->TrianglesDrawSolid({aLists.data(), vPlacements.size()});
		}
		catch(const std::bad_alloc &)
		{
			DrawFailed = true;
		}
		m_pGraphics->TrianglesEnd();
		m_pGraphics->BlendNormal();
		m_pGraphics->EndRenderTarget();
		if(DrawFailed)
		{
			FallbackQmGpuPlacements(pFontData);
			return;
		}
		if(!m_QmGpuBatch.m_Readback.Begin(*m_pGraphics, m_QmGpuBatch.m_Target, Extent))
		{
			FallbackQmGpuPlacements(pFontData);
			return;
		}
		++m_QmPerfGpuBatches;
		if(QmPerfEnabled())
			m_QmPerfGpuPrepareMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - PrepareStart).count();
	}

	void ResetQmGlyphTasks(bool KeepGlyphs)
	{
		m_pQmGlyphWorkerState->Reset(++m_QmGlyphGeneration);
		if(KeepGlyphs)
		{
			for(const auto &[Key, Generation] : m_QmPendingGlyphTasks)
			{
				(void)Generation;
				const auto It = m_Glyphs.find(Key);
				if(It != m_Glyphs.end() &&
					(It->second.m_State == SGlyph::EState::QUEUED || It->second.m_State == SGlyph::EState::MEASURED))
					It->second.m_State = SGlyph::EState::RETRY;
			}
		}
		m_QmPendingGlyphTasks.clear();
		m_vQmPendingGlyphTasks.clear();
		m_QmPendingGlyphHead = 0;
		m_vQmReadyGlyphs.clear();
		m_QmReadyGlyphHead = 0;
		DiscardQmGpuWork();
	}

	void PollQmGlyphWorkerResults(const FontDataMap *pFontData)
	{
		if(m_pQmGlyphWorkerState->ConsumeResultOverflow())
		{
			// 结果容器分配失败时撤销整代 pending，已提交的可见字形和图集保持有效。
			ResetQmGlyphTasks(true);
			++m_QmPerfGlyphWorkerOverflows;
			return;
		}

		if(m_vQmReadyGlyphs.empty() && !m_pQmGlyphWorkerState->TakeResults(m_vQmReadyGlyphs))
			return;
		const auto Start = time_get_nanoseconds();
		const auto Deadline = Start + std::chrono::microseconds(500);
		for(size_t Applied = 0; Applied < 128 && time_get_nanoseconds() < Deadline; ++Applied)
		{
			// 单独持有当前项，在发布后立即释放位图，避免将像素留到下一次缓冲区交换。
			auto Result = std::move(m_vQmReadyGlyphs[m_QmReadyGlyphHead++]);
			ApplyQmGlyphWorkerResult(Result, pFontData);
			if(m_QmReadyGlyphHead == m_vQmReadyGlyphs.size())
			{
				m_vQmReadyGlyphs.clear();
				m_QmReadyGlyphHead = 0;
				if(Applied + 1 == 128 || !m_pQmGlyphWorkerState->TakeResults(m_vQmReadyGlyphs))
					break;
			}
		}
		if(QmPerfEnabled())
			m_QmPerfGlyphWorkerApplyMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - Start).count();
	}

	void ConsumeQmGlyphWorkerStats(int &Queued, int &Completed, int &Jobs, int &Overflows, double &RasterizeMs, double &ApplyMs)
	{
		Queued = m_QmPerfGlyphWorkerQueued;
		Completed = m_QmPerfGlyphWorkerCompleted;
		Jobs = m_QmPerfGlyphWorkerJobs;
		Overflows = m_QmPerfGlyphWorkerOverflows;
		RasterizeMs = m_QmPerfGlyphWorkerRasterizeMs;
		ApplyMs = m_QmPerfGlyphWorkerApplyMs;
		m_QmPerfGlyphWorkerQueued = 0;
		m_QmPerfGlyphWorkerCompleted = 0;
		m_QmPerfGlyphWorkerJobs = 0;
		m_QmPerfGlyphWorkerOverflows = 0;
		m_QmPerfGlyphWorkerRasterizeMs = 0.0;
		m_QmPerfGlyphWorkerApplyMs = 0.0;
	}

	void ConsumeQmGpuStats(int &Batches, int &Glyphs, int &Readbacks, int &Fallbacks, size_t &Prepared, double &PrepareMs, double &ApplyMs)
	{
		Batches = m_QmPerfGpuBatches;
		Glyphs = m_QmPerfGpuGlyphs;
		Readbacks = m_QmPerfGpuReadbacks;
		Fallbacks = m_QmPerfGpuFallbacks;
		Prepared = m_QmGpuPreparedGlyphs.size();
		PrepareMs = m_QmPerfGpuPrepareMs;
		ApplyMs = m_QmPerfGpuApplyMs;
		m_QmPerfGpuBatches = 0;
		m_QmPerfGpuGlyphs = 0;
		m_QmPerfGpuReadbacks = 0;
		m_QmPerfGpuFallbacks = 0;
		m_QmPerfGpuPrepareMs = 0.0;
		m_QmPerfGpuApplyMs = 0.0;
	}

	int QmGlyphWorkerActiveCount() const { return m_pQmGlyphWorkerState->ActiveJobs(); }

	int QmPrewarmRecentGlyphMisses(int MaxCount, const std::unordered_map<FT_Face, std::pair<const FT_Byte *, FT_Long>> &FontData)
	{
		if(MaxCount <= 0)
			return 0;
		if(QmGlyphWorkerEnabled())
		{
			// 队列满时不能继续推进“最近字形”游标：否则被 REJECTED 的条目
			// 会永久跳过，下一次仍会重新同步光栅化。只在剩余容量内消费。
			const size_t Pending = m_QmPendingGlyphTasks.size();
			if(Pending >= QM_MAX_PENDING_GLYPH_TASKS)
				return 0;
			const int Available = static_cast<int>(std::min<size_t>(MaxCount, QM_MAX_PENDING_GLYPH_TASKS - Pending));
			if(Available <= 0)
				return 0;
			return m_RecentGlyphs.Prewarm(Available, [this, &FontData](int Chr, int Size) {
				const EQmGlyphPrewarmResult Result = QmPrewarmGlyphTask(Chr, Size, FontData);
				// READY/QUEUED 是已推进的成功路径；字体确实不支持时才允许
				// 跳过，瞬时 RETRY 或队列拒绝必须保留游标，下一轮再试。
				switch(Result)
				{
				case EQmGlyphPrewarmResult::READY:
				case EQmGlyphPrewarmResult::QUEUED:
					return QmRecentGlyphs::EPrewarmResult::READY;
				case EQmGlyphPrewarmResult::UNSUPPORTED:
					return QmRecentGlyphs::EPrewarmResult::SKIP;
				case EQmGlyphPrewarmResult::RETRY:
				case EQmGlyphPrewarmResult::REJECTED:
					return QmRecentGlyphs::EPrewarmResult::RETRY;
				}
				return QmRecentGlyphs::EPrewarmResult::RETRY;
			});
		}
		return m_RecentGlyphs.Prewarm(MaxCount, [this](int Chr, int Size) {
			return GetGlyph(Chr, Size) != nullptr ? QmRecentGlyphs::EPrewarmResult::READY : QmRecentGlyphs::EPrewarmResult::SKIP;
		});
	}

	void RetryFailedGlyphs()
	{
		if(m_GlyphRenderRetry.BeginRetry(time_get_nanoseconds()))
		{
			// 替代字符的度量可能不同。通知旧容器和布局缓存重建，但保留有效图集。
			ResetFontLookup();
			++*m_pGlyphAtlasRevision;
		}
	}

	const SGlyph *GetGlyph(int Chr, int FontSize, bool Nameplate = false, bool Render = true)
	{
		FontSize = std::clamp(FontSize, MIN_FONT_SIZE, Nameplate ? QM_NAMEPLATE_MAX_GLYPH_SIZE : MAX_FONT_SIZE);
		const FT_Face LookupFace = m_SelectedFace != nullptr ? m_SelectedFace : m_PreviewFace;
		if(const SGlyph *pCached = m_GlyphLookupCache.Find(LookupFace, Chr, FontSize, Nameplate))
		{
			// 预热可能改变已测量字形的状态。绘制时只复用已有位图的字形。
			if(pCached->m_State == SGlyph::EState::RENDERED)
			{
				if(pCached->m_Chr != Chr)
					++m_UnsettledMeasurements;
				return pCached;
			}
			if(!Render && pCached->HasMetricsOnly())
			{
				if(m_pMeasuredGlyphs)
					m_pMeasuredGlyphs->Observe(pCached);
				return pCached;
			}
		}
		const auto RememberGlyph = [&](const SGlyph *pGlyph) {
			m_GlyphLookupCache.Store(LookupFace, Chr, FontSize, pGlyph, Nameplate);
			if(!Render && pGlyph && pGlyph->HasMetricsOnly() && m_pMeasuredGlyphs)
				m_pMeasuredGlyphs->Observe(pGlyph);
			return pGlyph;
		};
		const auto Replacement = [&]() -> const SGlyph * {
			++m_UnsettledMeasurements;
			return Chr == REPLACEMENT_CHARACTER ? nullptr : GetGlyph(REPLACEMENT_CHARACTER, FontSize, Nameplate, Render);
		};

		try
		{
			FT_Face Face;
			const FT_UInt GlyphIndex = GetCharGlyph(Chr, &Face, false);
			if(GlyphIndex == 0)
				return Render ? RememberGlyph(Replacement()) : Replacement();

			const auto Key = std::make_tuple(Face, Chr, FontSize, Nameplate);
			const auto Existing = Render && m_GlyphRenderRetry.Blocked() ? m_Glyphs.find(Key) : m_Glyphs.try_emplace(Key).first;
			if(Existing == m_Glyphs.end())
				return Replacement();
			SGlyph &Glyph = Existing->second;
			if(Glyph.m_State == SGlyph::EState::RENDERED)
				return RememberGlyph(&Glyph);
			Glyph.m_FontSize = FontSize;
			Glyph.m_Nameplate = Nameplate;
			Glyph.m_Face = Face;
			Glyph.m_Chr = Chr;
			Glyph.m_GlyphIndex = GlyphIndex;
			if(!Render && !Nameplate)
			{
				if(Glyph.m_State == SGlyph::EState::ERROR)
					return Replacement();
				if(Glyph.HasMetricsOnly())
					return RememberGlyph(&Glyph);
				const EQmGlyphRenderResult Result = LoadGlyphMetrics(Glyph);
				if(Result == EQmGlyphRenderResult::SUCCESS)
					return RememberGlyph(&Glyph);
				if(Result == EQmGlyphRenderResult::UNSUPPORTED)
					Glyph.m_State = SGlyph::EState::ERROR;
				return Replacement();
			}
			const SGlyph *pGlyph = m_GlyphRenderRetry.Resolve(Glyph, time_get_nanoseconds(), [&]() {
				if(!Nameplate)
					QmRecordRecentGlyphMiss(Chr, FontSize);
				return RenderGlyph(Glyph); }, Replacement);
			// 暂时失败的替代字符不能进入原字符的快速成功缓存。
			return Glyph.m_State == SGlyph::EState::RETRY ? pGlyph : RememberGlyph(pGlyph);
		}
		catch(const std::bad_alloc &)
		{
			// 字形表或最近缺字记录也可能分配失败；帧末统一恢复重试。
			m_GlyphRenderRetry.Failed(time_get_nanoseconds());
			return Replacement();
		}
	}

	vec2 Kerning(const SGlyph *pLeft, const SGlyph *pRight)
	{
		if(pLeft != nullptr && pRight != nullptr && pLeft->m_Face == pRight->m_Face && pLeft->m_FontSize == pRight->m_FontSize)
		{
			const size_t Hash = (static_cast<size_t>(pLeft->m_Chr) * 31 + pRight->m_Chr) * 31 + pLeft->m_FontSize;
			auto &Entry = m_aKerningPairs[Hash % m_aKerningPairs.size()];
			if(Entry.m_pLeft == pLeft && Entry.m_pRight == pRight)
				return Entry.m_Offset;
			if(!EnsureFacePixelSize(pLeft->m_Face, pLeft->m_FontSize))
			{
				++m_UnsettledMeasurements;
				return vec2(0.0f, 0.0f);
			}
			FT_Vector Kerning = {0, 0};
			const FT_Error Error = FT_Get_Kerning(pLeft->m_Face, pLeft->m_Chr, pRight->m_Chr, FT_KERNING_DEFAULT, &Kerning);
			const vec2 Offset(Kerning.x >> 6, Kerning.y >> 6);
			if(!Error)
				Entry = {pLeft, pRight, Offset};
			else
				++m_UnsettledMeasurements;
			return Offset;
		}
		return vec2(0.0f, 0.0f);
	}

	bool RasterizeGlyphSdf(int Codepoint, int FontSize, unsigned char *pPixels, int CellSize, ivec2 &BitmapSize)
	{
#if FREETYPE_MAJOR > 2 || (FREETYPE_MAJOR == 2 && FREETYPE_MINOR >= 11)
		FT_Face pFace = nullptr;
		const FT_UInt Glyph = GetCharGlyph(Codepoint, &pFace, false);
		if(!pPixels || CellSize <= 0 || Glyph == 0 || !EnsureFacePixelSize(pFace, FontSize) ||
			FT_Load_Glyph(pFace, Glyph, FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING) ||
			FT_Render_Glyph(pFace->glyph, FT_RENDER_MODE_SDF))
			return false;
		const FT_Bitmap &Bitmap = pFace->glyph->bitmap;
		const size_t Pitch = Bitmap.pitch < 0 ? static_cast<size_t>(-static_cast<int64_t>(Bitmap.pitch)) : Bitmap.pitch;
		if(Bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || !Bitmap.buffer || Bitmap.width == 0 || Bitmap.rows == 0 ||
			Bitmap.width >= static_cast<unsigned>(CellSize) || Bitmap.rows >= static_cast<unsigned>(CellSize) || Pitch < Bitmap.width)
			return false;
		for(unsigned Row = 0; Row < Bitmap.rows; ++Row)
		{
			const size_t SourceRow = Bitmap.pitch < 0 ? Bitmap.rows - 1 - Row : Row;
			mem_copy(pPixels + static_cast<size_t>(Row) * CellSize, Bitmap.buffer + SourceRow * Pitch, Bitmap.width);
		}
		BitmapSize = ivec2(Bitmap.width, Bitmap.rows);
		return true;
#else
		return false;
#endif
	}

	void UploadEntityLayerText(const CImageInfo &TextImage, int TexSubWidth, int TexSubHeight, const char *pText, int Length, float x, float y, int FontSize)
	{
		if(FontSize < 1 || pText == nullptr || Length <= 0 || TextImage.m_pData == nullptr ||
			TexSubWidth <= 0 || TexSubHeight <= 0 || TextImage.m_Width == 0 || TextImage.m_Height == 0 ||
			TextImage.m_Width > std::numeric_limits<int>::max() || TextImage.m_Height > std::numeric_limits<int>::max() ||
			TextImage.m_Format < CImageInfo::FORMAT_RGB || TextImage.m_Format > CImageInfo::FORMAT_RA ||
			!std::isfinite(x) || !std::isfinite(y) || x < 0.0f || y < 0.0f ||
			static_cast<double>(x) >= TextImage.m_Width || static_cast<double>(y) >= TextImage.m_Height)
			return;
		size_t DataSize = 0;
		if(!TextImage.DataSize(DataSize))
			return;

		const size_t PixelSize = TextImage.PixelSize();
		const int StartX = static_cast<int>(x), StartY = static_cast<int>(y);
		const size_t RegionWidth = std::min(TexSubWidth, static_cast<int>(TextImage.m_Width) - StartX);
		const size_t RegionHeight = std::min(TexSubHeight, static_cast<int>(TextImage.m_Height) - StartY);
		CQmTextUtf8Cursor Cursor(pText, Length);
		size_t WidthLastChars = 0;

		while(true)
		{
			const int NextCharacter = Cursor.Next();
			if(NextCharacter == 0)
				break;

			if(NextCharacter > 0)
			{
				FT_Face Face;
				FT_UInt GlyphIndex = GetCharGlyph(NextCharacter, &Face, true);
				if(GlyphIndex == 0)
					continue;

				if(!EnsureFacePixelSize(Face, FontSize))
					continue;
				if(FT_Load_Char(Face, NextCharacter, FT_LOAD_RENDER | FT_LOAD_NO_BITMAP))
				{
					log_debug("textrender", "Error loading glyph. Chr=%d GlyphIndex=%u", NextCharacter, GlyphIndex);
					continue;
				}

				const FT_Bitmap *pBitmap = &Face->glyph->bitmap;
				if(pBitmap->pixel_mode != FT_PIXEL_MODE_GRAY)
				{
					log_debug("textrender", "Error loading glyph, unsupported pixel mode. Chr=%d GlyphIndex=%u PixelMode=%d", NextCharacter, GlyphIndex, pBitmap->pixel_mode);
					continue;
				}
				// 行跨度可能含填充或为负，不能用可见宽度代替。
				const size_t Pitch = pBitmap->pitch < 0 ? static_cast<size_t>(-static_cast<int64_t>(pBitmap->pitch)) : static_cast<size_t>(pBitmap->pitch);
				if(pBitmap->width > 0 && pBitmap->rows > 0 &&
					(pBitmap->buffer == nullptr || Pitch == 0 || pBitmap->width > Pitch ||
						pBitmap->rows > std::numeric_limits<size_t>::max() / Pitch))
					continue;

				for(unsigned OffY = 0; OffY < pBitmap->rows; ++OffY)
				{
					const size_t Row = pBitmap->pitch < 0 ? pBitmap->rows - 1 - OffY : OffY;
					for(unsigned OffX = 0; OffX < pBitmap->width; ++OffX)
					{
						// 保留有效子区域的边缘钳制，同时限制在真实图像内。
						const size_t ImgOffX = StartX + std::min(WidthLastChars + std::min<size_t>(OffX, RegionWidth), RegionWidth - 1);
						const size_t ImgOffY = StartY + std::min<size_t>(OffY, RegionHeight - 1);
						const size_t ImageOffset = (ImgOffY * TextImage.m_Width + ImgOffX) * PixelSize;
						for(size_t i = 0; i < PixelSize - 1; ++i)
						{
							TextImage.m_pData[ImageOffset + i] = 255;
						}
						TextImage.m_pData[ImageOffset + PixelSize - 1] = pBitmap->buffer[Row * Pitch + OffX];
					}
				}

				const size_t Advance = pBitmap->width >= RegionWidth ? RegionWidth : pBitmap->width + 1;
				WidthLastChars = std::min(WidthLastChars + Advance, RegionWidth);
			}
		}
	}

	size_t TextureDimension() const
	{
		return m_TextureDimension;
	}

	IGraphics::CTextureHandle Texture(size_t TextureIndex) const
	{
		return m_aTextures[TextureIndex];
	}

	// 仅诊断开启且新增名字字形时记录；其他模块的容器创建由文本统计统一汇总。
	void QmLogNameplateGlyphCacheFrame(int ContainerCreates, const IClient *pClient)
	{
		const int NewGlyphs = m_QmNameplateFrameGlyphNew;
		const double NameplateRasterizeMs = m_QmNameplateFrameRasterizeMs;
		m_QmNameplateFrameGlyphNew = 0;
		m_QmNameplateFrameRasterizeMs = 0.0;
		if(!QmPerfEnabled() || NewGlyphs == 0 || m_QmNameplateGlyphCount == 0)
			return;
		char aSizes[2048] = "";
		for(int Size = MIN_FONT_SIZE; Size <= MAX_FONT_SIZE; ++Size)
			if(m_QmNameplateGlyphSizes.test(Size))
			{
				char aSize[8];
				str_format(aSize, sizeof(aSize), "%s%d", aSizes[0] ? "," : "", Size);
				str_append(aSizes, aSize);
			}
		char aPayload[3072];
		str_format(aPayload, sizeof(aPayload),
			"event=nameplate_cache_frame nameplate_glyph_new=%d nameplate_glyph_total=%zu nameplate_glyph_rasterize_ms=%.3f nameplate_size_count=%zu nameplate_sizes=%s all_container_creates=%d",
			NewGlyphs, m_QmNameplateGlyphCount, NameplateRasterizeMs, m_QmNameplateGlyphSizes.count(), aSizes,
			ContainerCreates);
		QmPerfLogPayload("perf/text", aPayload, pClient);
	}

	void ConsumeQmPerfGlyphStats(int &GlyphNew, int &GlyphUploads, double &GlyphRasterizeMs, double &GlyphUploadMs, int &GlyphUploadBatches, double &GlyphUploadBatchMs)
	{
		GlyphNew = m_QmPerfGlyphNew;
		GlyphUploads = m_QmPerfGlyphUploads;
		GlyphRasterizeMs = m_QmPerfGlyphRasterizeMs;
		GlyphUploadMs = m_QmPerfGlyphUploadMs;
		GlyphUploadBatches = m_QmPerfGlyphUploadBatches;
		GlyphUploadBatchMs = m_QmPerfGlyphUploadBatchMs;
		m_QmPerfGlyphNew = 0;
		m_QmPerfGlyphUploads = 0;
		m_QmPerfGlyphRasterizeMs = 0.0;
		m_QmPerfGlyphUploadMs = 0.0;
		m_QmPerfGlyphUploadBatches = 0;
		m_QmPerfGlyphUploadBatchMs = 0.0;
	}

	// 主线程同步光栅化的字号分布，用来区分“预热字号不对”和“预热结果被丢弃”。
	void TakeQmPerfSyncRasterSizes(char *pOut, size_t OutSize)
	{
		if(pOut == nullptr || OutSize == 0)
			return;
		pOut[0] = '\0';
		std::vector<std::pair<int, int>> vSizes(m_QmPerfSyncRasterSizes.begin(), m_QmPerfSyncRasterSizes.end());
		std::sort(vSizes.begin(), vSizes.end(), [](const auto &Left, const auto &Right) { return Left.second > Right.second; });
		for(size_t i = 0; i < vSizes.size() && i < 6; ++i)
		{
			char aEntry[32];
			const auto Sample = m_QmPerfSyncRasterSamples.find(vSizes[i].first);
			str_format(aEntry, sizeof(aEntry), "%s%d:%d=%s", i == 0 ? "" : ",", vSizes[i].first, vSizes[i].second,
				Sample != m_QmPerfSyncRasterSamples.end() ? Sample->second.c_str() : "");
			str_append(pOut, aEntry, (int)OutSize);
		}
		m_QmPerfSyncRasterSizes.clear();
		m_QmPerfSyncRasterSamples.clear();
	}
};

struct STextContainerGlyph
{
	int m_Character;
	int m_Line;
};

static GL_SColor TextVertexColor(const ColorRGBA &Color)
{
	return {static_cast<unsigned char>(Color.r * 255.f), static_cast<unsigned char>(Color.g * 255.f),
		static_cast<unsigned char>(Color.b * 255.f), static_cast<unsigned char>(Color.a * 255.f)};
}

// 短单行头衔逐字提供渐变和可选平移。只为主动请求的容器保留未变换的两个对角，
// 纹理坐标由原网格持有。每次从原坐标加偏移，往返动画不会累积浮点误差。
struct SAnimatedTextLayout
{
	static constexpr size_t MAX_GLYPHS = 16;
	struct SGlyphRect
	{
		vec2 m_First;
		vec2 m_Opposite;
		int m_Byte;
		int m_Length;
	};
	struct SKey
	{
		STextContainerLayout m_Layout;
		uint64_t m_AtlasRevision;
		vec2 m_Origin;
		int m_ActualSize;
		float m_FontSize;

		bool operator==(const SKey &) const = default;
	};

	SKey m_Key;
	std::array<char, MAX_GLYPHS * 4> m_aText;
	std::array<SGlyphRect, MAX_GLYPHS> m_aGlyphs;
	size_t m_Length = 0;
	size_t m_Count = 0;
	uint64_t m_UnsettledBefore = 0;
	STextDrawCursorResult m_Output{};

	static bool Eligible(const CTextCursor &Cursor, std::string_view Text)
	{
		return !Text.empty() && Text.size() <= MAX_GLYPHS * 4 && Text.find('\n') == std::string_view::npos &&
		       Cursor.m_Flags == TEXTFLAG_RENDER && Cursor.m_LineWidth < 0.f && Cursor.m_LineSpacing == 0.f &&
		       Cursor.m_X == 0.f && Cursor.m_Y == 0.f && Cursor.m_StartX == 0.f && Cursor.m_StartY == 0.f &&
		       Cursor.m_LineCount == 1 && !Cursor.m_GlyphCount && !Cursor.m_CharCount && !Cursor.m_Truncated &&
		       Cursor.m_CalculateVisualBoundingBox && !Cursor.m_HasVisualBoundingBox &&
		       Cursor.m_LongestLineWidth == 0.f && Cursor.m_MaxCharacterHeight == 0.f &&
		       !Cursor.m_TrackLineRanges && !Cursor.m_TrackGlyphPositions && !Cursor.m_pfnColorSampler &&
		       Cursor.m_CursorMode == TEXT_CURSOR_CURSOR_MODE_NONE && Cursor.m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_NONE &&
		       Cursor.m_CursorCharacter == -1 && !Cursor.m_HasCursorRenderedPosition && Cursor.m_CursorRenderedPosition == vec2(-1.f, -1.f) &&
		       !Cursor.m_vColorSplits.empty() && Cursor.m_vColorSplits.size() <= MAX_GLYPHS &&
		       (Cursor.m_vCharOffsets.empty() || Cursor.m_vCharOffsets.size() == Cursor.m_vColorSplits.size());
	}

	void Begin(const SKey &Key, std::string_view Text, const CTextCursor &Cursor, uint64_t Unsettled)
	{
		m_Key = Key;
		m_UnsettledBefore = Unsettled;
		m_Count = 0;
		m_Length = 0;
		mem_copy(m_aText.data(), Text.data(), Text.size());
		// 排版过程中游标会推进并改写色段，先记下原有 UTF-8 字节区间。
		for(size_t i = 0; i < Cursor.m_vColorSplits.size(); ++i)
		{
			m_aGlyphs[i].m_Byte = Cursor.m_vColorSplits[i].m_CharIndex;
			m_aGlyphs[i].m_Length = Cursor.m_vColorSplits[i].m_Length;
		}
	}

	bool Record(const STextCharQuad &Quad, int Byte, int Length, size_t SplitCount)
	{
		if(m_Count >= SplitCount)
			return false;
		auto &Glyph = m_aGlyphs[m_Count++];
		if(Glyph.m_Byte != Byte || Glyph.m_Length != Length)
			return false;
		Glyph.m_First = {Quad.m_aVertices[0].m_X, Quad.m_aVertices[0].m_Y};
		Glyph.m_Opposite = {Quad.m_aVertices[2].m_X, Quad.m_aVertices[2].m_Y};
		return true;
	}

	bool Apply(const SKey &Key, std::string_view Text, CTextCursor &Cursor, CTextGeometry &Mesh) const
	{
		if(m_Length != Text.size() || m_Key != Key || m_Count != Cursor.m_vColorSplits.size() ||
			m_Count != Mesh.m_vCharacterQuads.size() || std::string_view(m_aText.data(), m_Length) != Text)
			return false;
		const bool Move = !Cursor.m_vCharOffsets.empty();
		// 先验证整行，断段、透明字、缩放等情况仍交回原排版路径。
		for(size_t i = 0; i < m_Count; ++i)
		{
			const auto &Split = Cursor.m_vColorSplits[i];
			if(Split.m_CharIndex != m_aGlyphs[i].m_Byte || Split.m_Length != m_aGlyphs[i].m_Length || Split.m_Color.a == 0.f ||
				(Move && (Cursor.m_vCharOffsets[i].m_CharIndex != Split.m_CharIndex || Cursor.m_vCharOffsets[i].m_Scale != 1.f)))
				return false;
		}
		bool Changed = false;
		for(size_t i = 0; i < m_Count; ++i)
		{
			const auto &Split = Cursor.m_vColorSplits[i];
			const auto Left = TextVertexColor(Split.m_Color);
			const auto Right = TextVertexColor(Split.m_ColorEnd);
			const auto &Glyph = m_aGlyphs[i];
			const vec2 Offset = Move ? vec2(Cursor.m_vCharOffsets[i].m_XOffset, Cursor.m_vCharOffsets[i].m_YOffset) : vec2(0.f, 0.f);
			const vec2 First = Glyph.m_First + Offset;
			const vec2 Opposite = Glyph.m_Opposite + Offset;
			auto &aVertices = Mesh.m_vCharacterQuads[i].m_aVertices;
			if(aVertices[0].m_X == First.x && aVertices[0].m_Y == First.y &&
				aVertices[2].m_X == Opposite.x && aVertices[2].m_Y == Opposite.y &&
				aVertices[0].m_Color == Left && aVertices[1].m_Color == Right)
				continue;
			aVertices[0].m_X = aVertices[3].m_X = First.x;
			aVertices[0].m_Y = aVertices[1].m_Y = First.y;
			aVertices[1].m_X = aVertices[2].m_X = Opposite.x;
			aVertices[2].m_Y = aVertices[3].m_Y = Opposite.y;
			aVertices[0].m_Color = aVertices[3].m_Color = Left;
			aVertices[1].m_Color = aVertices[2].m_Color = Right;
			Changed = true;
		}
		if(Changed)
			Mesh.BeginAppend(true);
		m_Output.Apply(Cursor);
		return true;
	}
};

struct STextContainer
{
	STextContainer()
	{
		Reset();
	}

	CTextGeometry m_StringInfo;
	std::unique_ptr<SAnimatedTextLayout> m_pAnimatedLayout;
	CTextSweepLayout m_SweepLayout;
	std::vector<STextContainerGlyph> m_vGlyphPositions;
	int m_TrackedCharacters = 0;

	// keep these values to calculate offsets
	float m_AlignedStartX;
	float m_AlignedStartY;
	float m_X;
	float m_Y;

	int m_Flags;
	int m_LineCount;
	int m_GlyphCount;
	int m_CharCount;
	int m_MaxLines;
	float m_LineWidth;

	unsigned m_RenderFlags;

	bool m_HasCursor;
	bool m_ForceCursorRendering;
	bool m_HasSelection;
	bool m_HasSpatialGradient;

	bool m_SingleTimeUse;
	bool m_StreamFirstDraw;

	STextBoundingBox m_BoundingBox;

	// prefix of the container's text stored for debugging purposes
	char m_aDebugText[32];

	std::shared_ptr<STextContainerUsages> m_pContainerUseCount;
	// -2 表示未登记待删除，-1 表示链表终点；槽位归还前先解除链接。
	int m_NextPendingDeletion;

	void Reset()
	{
		m_StringInfo.m_QuadBufferObjectIndex = m_StringInfo.m_QuadBufferContainerIndex = m_StringInfo.m_SelectionQuadContainerIndex = -1;
		m_StringInfo.Clear();
		m_pAnimatedLayout.reset();
		m_SweepLayout.Clear();
		m_vGlyphPositions.clear();
		m_TrackedCharacters = 0;

		m_AlignedStartX = m_AlignedStartY = m_X = m_Y = 0.0f;
		m_Flags = m_LineCount = m_CharCount = m_GlyphCount = 0;
		m_MaxLines = -1;
		m_LineWidth = -1.0f;

		m_RenderFlags = 0;

		m_HasCursor = false;
		m_ForceCursorRendering = false;
		m_HasSelection = false;
		m_HasSpatialGradient = false;

		m_SingleTimeUse = false;
		m_StreamFirstDraw = false;

		m_BoundingBox = {0.0f, 0.0f, 0.0f, 0.0f};

		m_aDebugText[0] = '\0';

		m_pContainerUseCount.reset();
		m_NextPendingDeletion = -2;
	}
};

STextBoundingBox CTextCursor::BoundingBox() const
{
	return {m_StartX, m_StartY, m_LongestLineWidth, Height(), m_MaxCharacterHeight, m_LineCount};
}

struct SFontLanguageVariant
{
	char m_aLanguageFile[IO_MAX_PATH_LENGTH];
	char m_aFamilyName[FONT_NAME_SIZE];
};

class CTextRender : public IEngineTextRender
{
	IConsole *m_pConsole;
	IGraphics *m_pGraphics;
	IStorage *m_pStorage;
	IConsole *Console() { return m_pConsole; }
	IGraphics *Graphics() { return m_pGraphics; }
	IStorage *Storage() { return m_pStorage; }

	CGlyphMap *m_pGlyphMap;
	std::vector<std::unique_ptr<CQmFontCollection>> m_vpFontCollections;

	std::vector<SFontLanguageVariant> m_vVariants;

	unsigned m_RenderFlags;

	ColorRGBA m_Color;
	ColorRGBA m_UnmodifiedColor;
	ColorRGBA m_OutlineColor;
	ColorRGBA m_SelectionColor;
	EFontPreset m_FontPreset = EFontPreset::DEFAULT_FONT;

	ColorRGBA ResolveFontPresetColor(ColorRGBA Color) const
	{
		// Font selection must not overwrite semantic colors. Qm UI controls that
		// opt into the White/Black preference pass that color explicitly.
		return Color;
	}

	FT_Library m_FTLibrary;

	CTextContainerPool<STextContainer> m_TextContainers;
	std::optional<STextContainerIndex> m_TemporaryIndex;
	int m_FirstPendingTextContainer = -1;

	struct SDrawEntry
	{
		STextContainerIndex m_Container;
		std::string m_Text;
		CTextCursor m_Input;
		STextDrawCursorResult m_Output{};
		STextContainerLayout m_Layout;
		vec2 m_PixelOrigin{};
		ColorRGBA m_Fill{};
	};
	struct SDrawSlot
	{
		std::unique_ptr<SDrawEntry> m_pEntry;
		uint32_t m_LastFrame = 0;
		uint16_t m_Tag = 0;
		bool m_Reused = false;
		bool m_Building = false;
	};
	// 同一列表中重复的名字、分数和规则行距很容易争抢同一位置。先扫每个槽的短标签，
	// 只有命中候选时才读取游标、文本和容器。总量仍限定在 512 个绘制容器内。
	struct SDrawBucket
	{
		static constexpr unsigned SLOTS = 8;
		SDrawSlot m_aSlots[SLOTS];

		SDrawSlot *Find(uint16_t Tag, std::string_view Text, const CTextCursor &Input, const STextContainerLayout &Layout, vec2 Origin, ColorRGBA Fill)
		{
			for(auto &Slot : m_aSlots)
			{
				if(Slot.m_Tag != Tag)
					continue;
				const auto &pEntry = Slot.m_pEntry;
				if(!Slot.m_Building && pEntry && pEntry->m_Container.Valid() && pEntry->m_Layout == Layout &&
					pEntry->m_PixelOrigin == Origin && pEntry->m_Fill == Fill && pEntry->m_Text == Text && pEntry->m_Input == Input)
					return &Slot;
			}
			return nullptr;
		}
	};
	std::array<SDrawBucket, 64> m_aDrawCache{};
	uint32_t m_DrawCacheFrame = 0;

	SDrawSlot *ChooseDrawSlot(SDrawBucket &First, SDrawBucket &Second) const
	{
		SDrawSlot *pFree = nullptr;
		SDrawSlot *pOldest = nullptr;
		SDrawSlot *pNew = nullptr;
		unsigned MostFree = 0;
		for(auto *pBucket : {&First, &Second})
		{
			unsigned Free = 0;
			SDrawSlot *pAvailable = nullptr;
			for(auto &Slot : pBucket->m_aSlots)
			{
				if(Slot.m_Building)
					continue;
				if(!Slot.m_pEntry || !Slot.m_pEntry->m_Container.Valid())
				{
					++Free;
					if(!pAvailable)
						pAvailable = &Slot;
					continue;
				}
				if(!pOldest || m_DrawCacheFrame - Slot.m_LastFrame > m_DrawCacheFrame - pOldest->m_LastFrame)
					pOldest = &Slot;
				if(!Slot.m_Reused && (!pNew || m_DrawCacheFrame - Slot.m_LastFrame < m_DrawCacheFrame - pNew->m_LastFrame))
					pNew = &Slot;
			}
			if(Free > MostFree)
			{
				MostFree = Free;
				pFree = pAvailable;
			}
		}
		// 列表超过容量时，新出现且未复用的项先互相竞争，保住上一帧刚画过的稳定行。
		if(pFree || !pOldest)
			return pFree;
		return pNew && m_DrawCacheFrame - pOldest->m_LastFrame <= 1 ? pNew : pOldest;
	}

	// TextWidth、TextBoundingBox 和从头开始的非交互 TextEx 共享排版结果。
	// 仅保留游标会写回的量和图集内的冷字形依赖，不缓存调用方的指针、颜色数组或选区。
	struct SMeasureKey
	{
		STextContainerLayout m_Layout;
		vec2 m_Origin;
		vec2 m_Start;
		uint64_t m_AtlasRevision;
		float m_FontSize;
		float m_LineWidth;
		float m_LineSpacing;
		int m_MaxLines;
		int m_Flags;
		bool m_Visual;

		bool operator==(const SMeasureKey &) const = default;
	};

	struct SMeasuredText
	{
		static constexpr size_t MAX_BYTES = 1024;
		SMeasureKey m_Key{};
		std::array<char, 192> m_aText;
		std::unique_ptr<char[]> m_pLongText;
		size_t m_Length = 0;
		STextLayoutCursorResult m_Layout{};
		SGlyphMetricDependencies m_Dependencies;

		void Clear()
		{
			m_Length = 0;
			m_pLongText.reset();
			m_Dependencies = {};
		}

		bool Matches(const SMeasureKey &Key, std::string_view Text) const
		{
			return m_Length == Text.size() && m_Key == Key &&
			       std::string_view(m_pLongText ? m_pLongText.get() : m_aText.data(), m_Length) == Text;
		}

		bool Store(const SMeasureKey &Key, std::string_view Text, const CTextCursor &Cursor, SGlyphMetricDependencies &&Dependencies)
		{
			// 不按最大正文长度扩大每个桶。分配失败保留原条目，并把刚算出的结果正常交还调用方。
			if(Text.size() > m_aText.size())
			{
				if(!m_pLongText)
					m_pLongText.reset(new(std::nothrow) char[MAX_BYTES]);
				if(!m_pLongText)
					return false;
			}
			else
				m_pLongText.reset();
			m_Length = Text.size();
			mem_copy(m_pLongText ? m_pLongText.get() : m_aText.data(), Text.data(), m_Length);
			m_Key = Key;
			m_Layout.Store(Cursor);
			m_Dependencies = std::move(Dependencies);
			return true;
		}

		void Apply(CTextCursor &Cursor) const
		{
			m_Layout.Apply(Cursor);
			Cursor.m_vSelectionQuads.clear();
			Cursor.m_SelectionStart = Cursor.m_SelectionEnd = -1;
		}
	};

	struct SMeasureBucket
	{
		std::array<SMeasuredText, 2> m_aEntries{};
		unsigned m_Next = 0;
	};
	std::array<SMeasureBucket, 256> m_aMeasuredText{};
	uint64_t m_LastPrunedAtlas = 0;

	void PruneOldAtlasEntries()
	{
		const uint64_t Current = GlyphAtlasRevision();
		if(m_LastPrunedAtlas == Current)
			return;
		m_LastPrunedAtlas = Current;
		// 字重和字体角色切换不一定重建设备。及时归还旧图集对应的容器，
		// 保留同一帧已生成的新字形。GPU 删除失败时仍走原来的帧末重试。
		for(auto &Bucket : m_aDrawCache)
			for(auto &Slot : Bucket.m_aSlots)
				if(auto &pEntry = Slot.m_pEntry; !Slot.m_Building && pEntry && !pEntry->m_Container.Valid())
				{
					ReleaseTemporaryTextContainer(pEntry->m_Container);
					pEntry.reset();
				}
		for(auto &pRun : m_apGlyphRuns)
			if(pRun && pRun->m_Key.m_AtlasRevision != Current)
				pRun.reset();
		for(auto &Bucket : m_aMeasuredText)
			for(auto &Entry : Bucket.m_aEntries)
				if(Entry.m_Key.m_AtlasRevision != Current)
					Entry.Clear();
	}

	void ClearDrawCache()
	{
		m_TemporaryIndex.reset();
		for(auto &pRun : m_apGlyphRuns)
			pRun.reset();
		for(auto &Bucket : m_aMeasuredText)
			for(auto &Entry : Bucket.m_aEntries)
				Entry.Clear();
		for(auto &Bucket : m_aDrawCache)
			for(auto &Slot : Bucket.m_aSlots)
				if(auto &pEntry = Slot.m_pEntry; !Slot.m_Building && pEntry)
				{
					ReleaseTemporaryTextContainer(pEntry->m_Container);
					pEntry.reset();
				}
	}

	SBufferContainerInfo m_DefaultTextContainerInfo;
	std::vector<STextCharQuad> m_vTextEffectQuads;
	std::array<STextCharQuad, 256> m_aTextUploadScratch;
	std::chrono::nanoseconds m_NextGraphicsRestoreAttempt{0};
	int m_TextEffectBufferObject = -1;
	int m_TextEffectBufferContainer = -1;

	void ClearTextEffectBuffers()
	{
		DeleteGraphicsBufferPair(Graphics(), m_TextEffectBufferContainer, m_TextEffectBufferObject);
		std::vector<STextCharQuad>().swap(m_vTextEffectQuads);
	}

	// 缓冲文字直接提交到后端，不经过普通顶点批次。只在编辑器测量当前 HUD 时读取可见字形。
	void IncludeHudText(std::span<const STextCharQuad> Quads)
	{
		SGraphicsHudCapture::SBounds Bounds;
		for(const auto &Quad : Quads)
			for(const auto &Vertex : Quad.m_aVertices)
				if(Vertex.m_Color.a)
					Bounds.Add(vec2(Vertex.m_X, Vertex.m_Y));
		if(Bounds.m_Valid)
			Graphics()->IncludeHudBounds(Bounds.m_Min, Bounds.m_Max);
	}

	struct STextEffectView
	{
		CScreenRect m_Screen;
		CScreenRect m_Local;
		CTextViewport m_Viewport;
	};

	// 同一特效的所有批次使用同一次像素舍入。HUD 捕获可能另有投影，
	// 无文字缓冲后端还会在绘制时写入立即模式状态，保留原行为。
	STextEffectView TextEffectView(const STextContainer &Container, float X, float Y)
	{
		const auto Screen = Graphics()->GetScreen();
		const auto Offset = AlignTextContainerOffset(Container, vec2(X, Y), Screen.m_TopLeft, Screen.Width(), Screen.Height());
		const CScreenRect Local(Screen.m_TopLeft - Offset, Screen.m_BottomRight - Offset);
		return {Screen, Local, Graphics()->IsTextBufferingEnabled() && !Graphics()->HudCapture() ? CTextViewport(Local) : CTextViewport()};
	}

	auto TextEffectSubmit(const STextEffectView &View, ColorRGBA Tint, bool OutlineTexture)
	{
		return [this, &View, Tint, OutlineTexture, Ready = std::optional<bool>()](std::span<STextCharQuad> Quads, STextGridView Grid = {}) mutable {
			// 空光带和全透明填充不触发上传，上传失败时丢弃此次效果的所有批次。
			if(!Ready.has_value())
				Ready = m_pGlyphMap->FlushPendingGlyphUploads();
			if(*Ready)
				DrawTextEffectQuads(Quads, View, Tint, OutlineTexture, Grid);
		};
	}

	auto BeginTextEffect(const STextEffectView &View, ColorRGBA Tint)
	{
		auto Batch = CTextEffectBatch(m_vTextEffectQuads, TextEffectSubmit(View, Tint, false));
		constexpr size_t MaxUploadBytes = GRAPHICS_VERTEX_CAPACITY * std::max(sizeof(GL_SVertexTex3DStream), sizeof(GL_SVertexTex3D));
		static_assert(decltype(Batch)::MAX_QUADS * sizeof(STextCharQuad) <= MaxUploadBytes);
		return Batch;
	}

	void DrawTextEffectQuads(std::span<STextCharQuad> Quads, const STextEffectView &View, const ColorRGBA &Tint, bool OutlineTexture, STextGridView Grid)
	{
		const CScreenMappingScope ScreenMapping(*Graphics(), View.m_Screen);
		Graphics()->MapScreen(View.m_Local);
		if(!Grid.m_Words.empty())
		{
			Graphics()->TextureClear();
			Graphics()->RenderTextGrid(Grid, m_pGlyphMap->TextureDimension(),
				m_pGlyphMap->Texture(OutlineTexture ? CGlyphMap::FONT_TEXTURE_OUTLINE : CGlyphMap::FONT_TEXTURE_FILL),
				m_pGlyphMap->Texture(CGlyphMap::FONT_TEXTURE_OUTLINE), Tint);
			return;
		}
		if(Graphics()->IsTextBufferingEnabled())
		{
			if(Graphics()->MeasuringHud() && Tint.a > 0.0f)
				IncludeHudText(Quads);
			if(Graphics()->SupportsTextStream())
			{
				Graphics()->TextureClear();
				if(Graphics()->RenderTextStream(Quads, m_pGlyphMap->TextureDimension(),
					   m_pGlyphMap->Texture(OutlineTexture ? CGlyphMap::FONT_TEXTURE_OUTLINE : CGlyphMap::FONT_TEXTURE_FILL),
					   m_pGlyphMap->Texture(CGlyphMap::FONT_TEXTURE_OUTLINE), Tint, ColorRGBA(0.f, 0.f, 0.f, 0.f)))
					return;
			}
			const int Flags = IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT;
			if(m_TextEffectBufferObject == -1)
				m_TextEffectBufferObject = Graphics()->CreateBufferObject(Quads.size_bytes(), Quads.data(), Flags);
			else
				Graphics()->RecreateBufferObject(m_TextEffectBufferObject, Quads.size_bytes(), Quads.data(), Flags);
			if(m_TextEffectBufferContainer == -1)
			{
				m_DefaultTextContainerInfo.m_VertBufferBindingIndex = m_TextEffectBufferObject;
				m_TextEffectBufferContainer = Graphics()->CreateBufferContainer(&m_DefaultTextContainerInfo);
			}
			Graphics()->IndicesNumRequiredNotify(static_cast<unsigned int>(Quads.size()) * 6);
			Graphics()->TextureClear();
			Graphics()->RenderText(m_TextEffectBufferContainer, static_cast<int>(Quads.size()), m_pGlyphMap->TextureDimension(),
				m_pGlyphMap->Texture(OutlineTexture ? CGlyphMap::FONT_TEXTURE_OUTLINE : CGlyphMap::FONT_TEXTURE_FILL), m_pGlyphMap->Texture(CGlyphMap::FONT_TEXTURE_OUTLINE),
				Tint, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f));
		}
		else
		{
			const float UVScale = 1.0f / m_pGlyphMap->TextureDimension();
			Graphics()->FlushVertices();
			Graphics()->TextureSet(m_pGlyphMap->Texture(OutlineTexture ? CGlyphMap::FONT_TEXTURE_OUTLINE : CGlyphMap::FONT_TEXTURE_FILL));
			Graphics()->QuadsBegin();
			for(const auto &Quad : Quads)
			{
				const auto &aVertices = Quad.m_aVertices;
				// Freeform 接口的后两个角与文字网格顺序相反。
				const int aCorners[] = {0, 1, 3, 2};
				IGraphics::CColorVertex aColors[4];
				for(int i = 0; i < 4; ++i)
				{
					const auto &Color = aVertices[aCorners[i]].m_Color;
					aColors[i] = {i, ColorRGBA(Color.r / 255.0f * Tint.r, Color.g / 255.0f * Tint.g, Color.b / 255.0f * Tint.b, Color.a / 255.0f * Tint.a)};
				}
				Graphics()->SetColorVertex(aColors, std::size(aColors));
				Graphics()->QuadsSetSubsetFree(aVertices[0].m_U * UVScale, aVertices[0].m_V * UVScale, aVertices[1].m_U * UVScale, aVertices[1].m_V * UVScale,
					aVertices[3].m_U * UVScale, aVertices[3].m_V * UVScale, aVertices[2].m_U * UVScale, aVertices[2].m_V * UVScale);
				const IGraphics::CFreeformItem Item(aVertices[0].m_X, aVertices[0].m_Y, aVertices[1].m_X, aVertices[1].m_Y,
					aVertices[3].m_X, aVertices[3].m_Y, aVertices[2].m_X, aVertices[2].m_Y);
				Graphics()->QuadsDrawFreeform(&Item, 1);
			}
			Graphics()->QuadsEnd();
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		}
	}

	// MapScreen只写现有坐标；正常返回和异常展开都恢复，不在析构中提交GPU命令。
	class CScreenMappingScope
	{
		IGraphics &m_Graphics;
		CScreenRect m_Screen;

	public:
		CScreenMappingScope(IGraphics &Graphics, const CScreenRect &Screen) :
			m_Graphics(Graphics), m_Screen(Screen) {}
		~CScreenMappingScope() { m_Graphics.MapScreen(m_Screen); }
		CScreenMappingScope(const CScreenMappingScope &) = delete;
		CScreenMappingScope &operator=(const CScreenMappingScope &) = delete;
	};

	static vec2 TextPixelScale(vec2 Size, vec2 Pixels)
	{
		const auto Scale = [](float Extent, float Resolution) {
			if(Extent < 1.0f || !std::isfinite(Extent))
				return 1.0f;
			return (Resolution > 0.0f && std::isfinite(Resolution) ? Resolution : 1.0f) / Extent;
		};
		return {Scale(Size.x, Pixels.x), Scale(Size.y, Pixels.y)};
	}

	static bool RequiresOffsetAlignment(const STextContainer &Container)
	{
		return (Container.m_RenderFlags & (TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | TEXT_RENDER_FLAG_QM_SUBPIXEL_OFFSET)) == 0;
	}

	static vec2 PixelAlignedOffset(const STextContainer &TextContainer, vec2 Offset, vec2 Origin, vec2 FakeToScreen)
	{
		return vec2(
			SafePixelAlign(TextContainer.m_X + Offset.x, FakeToScreen.x, Origin.x) - TextContainer.m_AlignedStartX,
			SafePixelAlign(TextContainer.m_Y + Offset.y, FakeToScreen.y, Origin.y) - TextContainer.m_AlignedStartY);
	}

	vec2 AlignTextContainerOffset(const STextContainer &TextContainer, vec2 Offset, vec2 Origin, float ScreenWidth, float ScreenHeight)
	{
		if(!RequiresOffsetAlignment(TextContainer))
			return Offset;
		return PixelAlignedOffset(TextContainer, Offset, Origin, TextPixelScale({ScreenWidth, ScreenHeight}, Graphics()->ScreenSize()));
	}

	std::chrono::nanoseconds m_CursorRenderTime;
	int m_QmPerfTextContainerNew = 0;
	int m_QmPerfTextContainerUploads = 0;
	double m_QmPerfTextContainerCreateMs = 0.0;
	double m_QmPerfTextContainerUploadMs = 0.0;
	// #647 基线：文本整形/断行在容器构建里的占比。顶层布局与断行里的
	// 词宽探测是完整布局的一部分，单独统计其耗时。
	int m_QmPerfLayoutCalls = 0;
	int m_QmPerfLayoutWordMeasureCalls = 0;
	double m_QmPerfLayoutMs = 0.0;
	double m_QmPerfLayoutWordMeasureMs = 0.0;
	int m_QmPerfLayoutGlyphs = 0;
	int m_QmPerfLayoutQuads = 0;
	int m_QmPerfLayoutMeasureCalls = 0;
	double m_QmPerfLayoutMeasureMs = 0.0;
	SQmTextRuntimeBudgetSnapshot m_QmLastTextRuntimeBudgetSnapshot;
	bool m_QmGlyphWorkerStateLogged = false;
	// 诊断窗口：逐帧预算日志只在异常帧输出，其余按 5 秒汇总，避免日志本身
	// 在 700 fps 下变成主要 I/O 开销。
	int64_t m_QmTextWindowStartNs = 0;
	int m_QmTextWindowFrames = 0;
	int m_QmTextWindowGlyphNew = 0;
	int m_QmTextWindowGlyphUploads = 0;
	int m_QmTextWindowWorkerQueued = 0;
	int m_QmTextWindowWorkerCompleted = 0;
	int m_QmTextWindowWorkerJobs = 0;
	int m_QmTextWindowWorkerOverflows = 0;
	int m_QmTextWindowGpuBatches = 0;
	int m_QmTextWindowGpuGlyphs = 0;
	int m_QmTextWindowGpuReadbacks = 0;
	int m_QmTextWindowGpuFallbacks = 0;
	int m_QmTextWindowTextContainerUploads = 0;
	int m_QmTextWindowLayoutCalls = 0;
	int m_QmTextWindowLayoutWordCalls = 0;
	int m_QmTextWindowLayoutGlyphs = 0;
	int m_QmTextWindowLayoutQuads = 0;
	double m_QmTextWindowLayoutMs = 0.0;
	double m_QmTextWindowLayoutWordMs = 0.0;
	int m_QmTextWindowLayoutMeasureCalls = 0;
	double m_QmTextWindowLayoutMeasureMs = 0.0;
	double m_QmTextWindowRasterizeMs = 0.0;
	double m_QmTextWindowWorkerRasterizeMs = 0.0;
	double m_QmTextWindowWorkerApplyMs = 0.0;
	double m_QmTextWindowGpuPrepareMs = 0.0;
	double m_QmTextWindowGpuApplyMs = 0.0;
	int m_QmTextWindowMaxGlyphNew = 0;
	int64_t m_QmTextLastBudgetLogNs = 0;

	// QmClient: 单帧文本统计（QmTextFrameEnd 时消费并按阈值打日志）。
	int m_QmFrameContainerCreates = 0;
	int m_QmPeakFrameContainerCreates = 0;
	double m_QmPeakFrameRasterizeMs = 0.0;
	int m_QmPeakFrameGlyphNew = 0;
	struct SQmEndedFrameGlyphStats
	{
		int m_New = 0;
		int m_Uploads = 0;
		int m_UploadBatches = 0;
		double m_RasterizeMs = 0.0;
		double m_UploadMs = 0.0;
		double m_UploadBatchMs = 0.0;
		int m_MaxNew = 0;
	};
	SQmEndedFrameGlyphStats m_QmEndedFrameGlyphStats;

	// TClient
	std::vector<std::string> m_CustomFontFaces;
	std::vector<std::string> m_CustomFontStyles;
	// 字体商店预览缓存：已通过 QmEnsurePreviewFace 加载过的文件路径（face 池内
	// 的预览面与 face 同生命周期，会话内不卸载，避免字形图集残留悬空 face 指针）。
	std::vector<std::string> m_vQmPreviewLoadedPaths;
	// QmClient: 已加载的字体文件路径（目录扫描/商店重扫时跳过），覆盖随包与用户两个来源。
	std::vector<std::string> m_vLoadedCustomFontPaths;
	std::unordered_set<std::string> m_QmLoadedFontSources;
	std::unordered_set<std::string> m_QmLoadedFontContents;
	std::unordered_map<std::string, std::vector<FT_Face>> m_QmFontContentFaces;
	std::unordered_set<FT_Face> m_QmSystemFontFaces;
	bool m_QmSystemFontsScanned = false;
	bool m_QmShowSystemFonts = false;
	std::shared_ptr<CQmFontScanJob> m_pQmSystemFontScan;
	CQmFontRestore m_QmFontRestore;
	std::unordered_map<FT_Face, std::pair<const FT_Byte *, FT_Long>> m_QmFontFaceData;
	// 随包图标资源与用户字体扫描隔离，face 与字节数据都保持整个文本渲染器生命周期。
	FT_Face m_apQmBundledIconFaces[4]{};
	bool m_QmBundledIconFontsLoaded = false;

	void ResetQmTextRuntimeBudgetCounters(bool ConsumeGlyphStats)
	{
		if(ConsumeGlyphStats && m_pGlyphMap != nullptr)
		{
			int GlyphNew = 0;
			int GlyphUploads = 0;
			double GlyphRasterizeMs = 0.0;
			double GlyphUploadMs = 0.0;
			int GlyphUploadBatches = 0;
			double GlyphUploadBatchMs = 0.0;
			m_pGlyphMap->ConsumeQmPerfGlyphStats(GlyphNew, GlyphUploads, GlyphRasterizeMs, GlyphUploadMs, GlyphUploadBatches, GlyphUploadBatchMs);
		}
		m_QmPerfTextContainerNew = 0;
		m_QmPerfTextContainerUploads = 0;
		m_QmPerfTextContainerCreateMs = 0.0;
		m_QmPerfTextContainerUploadMs = 0.0;
		m_QmPerfLayoutCalls = 0;
		m_QmPerfLayoutWordMeasureCalls = 0;
		m_QmPerfLayoutMs = 0.0;
		m_QmPerfLayoutWordMeasureMs = 0.0;
		m_QmPerfLayoutGlyphs = 0;
		m_QmPerfLayoutQuads = 0;
		m_QmPerfLayoutMeasureCalls = 0;
		m_QmPerfLayoutMeasureMs = 0.0;
	}

	void ResetQmTextWindow(int64_t StartNs)
	{
		m_QmTextWindowStartNs = StartNs;
		m_QmTextWindowFrames = 0;
		m_QmTextWindowGlyphNew = 0;
		m_QmTextWindowGlyphUploads = 0;
		m_QmTextWindowWorkerQueued = 0;
		m_QmTextWindowWorkerCompleted = 0;
		m_QmTextWindowWorkerJobs = 0;
		m_QmTextWindowWorkerOverflows = 0;
		m_QmTextWindowGpuBatches = 0;
		m_QmTextWindowGpuGlyphs = 0;
		m_QmTextWindowGpuReadbacks = 0;
		m_QmTextWindowGpuFallbacks = 0;
		m_QmTextWindowTextContainerUploads = 0;
		m_QmTextWindowLayoutCalls = 0;
		m_QmTextWindowLayoutWordCalls = 0;
		m_QmTextWindowLayoutGlyphs = 0;
		m_QmTextWindowLayoutQuads = 0;
		m_QmTextWindowLayoutMs = 0.0;
		m_QmTextWindowLayoutWordMs = 0.0;
		m_QmTextWindowLayoutMeasureCalls = 0;
		m_QmTextWindowLayoutMeasureMs = 0.0;
		m_QmTextWindowRasterizeMs = 0.0;
		m_QmTextWindowWorkerRasterizeMs = 0.0;
		m_QmTextWindowWorkerApplyMs = 0.0;
		m_QmTextWindowGpuPrepareMs = 0.0;
		m_QmTextWindowGpuApplyMs = 0.0;
		m_QmTextWindowMaxGlyphNew = 0;
	}

	bool ShouldLogTextRuntimeBudget(int GlyphNew, double GlyphRasterizeMs, double WorkerApplyMs) const
	{
		// 只有真正可能造成低帧的帧才逐帧输出；普通冷字形/容器上传进 5 秒汇总。
		// 之前“glyph_uploads>0 就打印”在 700 fps 下每秒产生约 170 KB 日志，
		// 既淹没判读又把诊断本身变成 I/O 热点。
		return GlyphRasterizeMs >= std::max(4.0, QmPerfThresholdMs()) ||
		       m_QmPerfTextContainerCreateMs >= std::max(2.0, QmPerfThresholdMs()) ||
		       WorkerApplyMs >= std::max(2.0, QmPerfThresholdMs()) ||
		       GlyphNew >= 96;
	}

	void UpdateQmTextRuntimeBudgetSnapshot(int GlyphNew, int GlyphUploads, double GlyphRasterizeMs, double GlyphUploadMs)
	{
		m_QmLastTextRuntimeBudgetSnapshot.m_GlyphNew = GlyphNew;
		m_QmLastTextRuntimeBudgetSnapshot.m_GlyphUploads = GlyphUploads;
		m_QmLastTextRuntimeBudgetSnapshot.m_GlyphRasterizeMs = GlyphRasterizeMs;
		m_QmLastTextRuntimeBudgetSnapshot.m_GlyphUploadMs = GlyphUploadMs;
		m_QmLastTextRuntimeBudgetSnapshot.m_TextContainerNew = m_QmPerfTextContainerNew;
		m_QmLastTextRuntimeBudgetSnapshot.m_TextContainerUploads = m_QmPerfTextContainerUploads;
		m_QmLastTextRuntimeBudgetSnapshot.m_TextContainerCreateMs = m_QmPerfTextContainerCreateMs;
		m_QmLastTextRuntimeBudgetSnapshot.m_TextContainerUploadMs = m_QmPerfTextContainerUploadMs;
		++m_QmLastTextRuntimeBudgetSnapshot.m_Frame;
	}

	void FlushQmTextRuntimeBudgetLog() override
	{
		if(m_pGlyphMap == nullptr)
		{
			ResetQmTextRuntimeBudgetCounters(false);
			return;
		}
		int GlyphNew = 0;
		int GlyphUploads = 0;
		double GlyphRasterizeMs = 0.0;
		double GlyphUploadMs = 0.0;
		int GlyphUploadBatches = 0;
		double GlyphUploadBatchMs = 0.0;
		m_pGlyphMap->ConsumeQmPerfGlyphStats(GlyphNew, GlyphUploads, GlyphRasterizeMs, GlyphUploadMs, GlyphUploadBatches, GlyphUploadBatchMs);
		const auto Ended = std::exchange(m_QmEndedFrameGlyphStats, {});
		m_QmTextWindowMaxGlyphNew = std::max({m_QmTextWindowMaxGlyphNew, GlyphNew, Ended.m_MaxNew});
		GlyphNew += Ended.m_New;
		GlyphUploads += Ended.m_Uploads;
		GlyphRasterizeMs += Ended.m_RasterizeMs;
		GlyphUploadMs += Ended.m_UploadMs;
		GlyphUploadBatches += Ended.m_UploadBatches;
		GlyphUploadBatchMs += Ended.m_UploadBatchMs;
		int WorkerQueued = 0;
		int WorkerCompleted = 0;
		int WorkerJobs = 0;
		int WorkerOverflows = 0;
		double WorkerRasterizeMs = 0.0;
		double WorkerApplyMs = 0.0;
		m_pGlyphMap->ConsumeQmGlyphWorkerStats(WorkerQueued, WorkerCompleted, WorkerJobs, WorkerOverflows, WorkerRasterizeMs, WorkerApplyMs);
		int GpuBatches = 0;
		int GpuGlyphs = 0;
		int GpuReadbacks = 0;
		int GpuFallbacks = 0;
		size_t GpuPrepared = 0;
		double GpuPrepareMs = 0.0;
		double GpuApplyMs = 0.0;
		m_pGlyphMap->ConsumeQmGpuStats(GpuBatches, GpuGlyphs, GpuReadbacks, GpuFallbacks, GpuPrepared, GpuPrepareMs, GpuApplyMs);
		UpdateQmTextRuntimeBudgetSnapshot(GlyphNew, GlyphUploads, GlyphRasterizeMs, GlyphUploadMs);
		const int64_t NowNs = time_get_nanoseconds().count();
		if(m_QmTextWindowStartNs == 0)
			m_QmTextWindowStartNs = NowNs;
		++m_QmTextWindowFrames;
		m_QmTextWindowGlyphNew += GlyphNew;
		m_QmTextWindowGlyphUploads += GlyphUploads;
		m_QmTextWindowWorkerQueued += WorkerQueued;
		m_QmTextWindowWorkerCompleted += WorkerCompleted;
		m_QmTextWindowWorkerJobs += WorkerJobs;
		m_QmTextWindowWorkerOverflows += WorkerOverflows;
		m_QmTextWindowGpuBatches += GpuBatches;
		m_QmTextWindowGpuGlyphs += GpuGlyphs;
		m_QmTextWindowGpuReadbacks += GpuReadbacks;
		m_QmTextWindowGpuFallbacks += GpuFallbacks;
		m_QmTextWindowTextContainerUploads += m_QmPerfTextContainerUploads;
		m_QmTextWindowLayoutCalls += m_QmPerfLayoutCalls;
		m_QmTextWindowLayoutWordCalls += m_QmPerfLayoutWordMeasureCalls;
		m_QmTextWindowLayoutGlyphs += m_QmPerfLayoutGlyphs;
		m_QmTextWindowLayoutQuads += m_QmPerfLayoutQuads;
		m_QmTextWindowLayoutMs += m_QmPerfLayoutMs;
		m_QmTextWindowLayoutWordMs += m_QmPerfLayoutWordMeasureMs;
		m_QmTextWindowLayoutMeasureCalls += m_QmPerfLayoutMeasureCalls;
		m_QmTextWindowLayoutMeasureMs += m_QmPerfLayoutMeasureMs;
		m_QmTextWindowRasterizeMs += GlyphRasterizeMs;
		m_QmTextWindowWorkerRasterizeMs += WorkerRasterizeMs;
		m_QmTextWindowWorkerApplyMs += WorkerApplyMs;
		m_QmTextWindowGpuPrepareMs += GpuPrepareMs;
		m_QmTextWindowGpuApplyMs += GpuApplyMs;
		if(!QmPerfEnabled())
		{
			ResetQmTextWindow(0);
			ResetQmTextRuntimeBudgetCounters(false);
			return;
		}
		IKernel *pKernel = Kernel();
		const IClient *pClient = pKernel != nullptr ? pKernel->RequestInterface<IClient>() : nullptr;
		const float FrameMs = pClient != nullptr ? pClient->RenderFrameTime() * 1000.0f : -1.0f;
		const float MainThreadMs = pClient != nullptr ? pClient->MainThreadFrameTime() * 1000.0f : -1.0f;
		const bool Detailed = ShouldLogTextRuntimeBudget(GlyphNew, GlyphRasterizeMs, WorkerApplyMs);
		if(Detailed && (m_QmTextLastBudgetLogNs == 0 || NowNs - m_QmTextLastBudgetLogNs >= 250 * 1000 * 1000LL))
		{
			char aPayload[1792];
			str_format(aPayload, sizeof(aPayload),
				"event=text_runtime_budget glyph_new=%d glyph_uploads=%d glyph_upload_batches=%d glyph_rasterize_ms=%.3f glyph_upload_ms=%.3f glyph_upload_batch_ms=%.3f glyph_worker_queued=%d glyph_worker_completed=%d glyph_worker_jobs=%d glyph_worker_overflows=%d glyph_worker_rasterize_ms=%.3f glyph_worker_apply_ms=%.3f glyph_worker_pending=%zu glyph_worker_active=%d gpu_batches=%d gpu_glyphs=%d gpu_readbacks=%d gpu_fallbacks=%d gpu_prepared=%zu gpu_prepare_ms=%.3f gpu_apply_ms=%.3f atlas_dim=%zu atlas_growths=%d text_container_new=%d text_container_uploads=%d text_container_create_ms=%.3f text_container_upload_ms=%.3f layout_calls=%d layout_ms=%.3f layout_glyphs=%d layout_quads=%d layout_measure_calls=%d layout_measure_ms=%.3f word_measure_calls=%d word_measure_ms=%.3f main_thread_ms=%.3f frame_ms=%.3f",
				GlyphNew, GlyphUploads, GlyphUploadBatches, GlyphRasterizeMs, GlyphUploadMs, GlyphUploadBatchMs,
				WorkerQueued, WorkerCompleted, WorkerJobs, WorkerOverflows, WorkerRasterizeMs, WorkerApplyMs,
				m_pGlyphMap->QmGlyphWorkerPendingCount(), m_pGlyphMap->QmGlyphWorkerActiveCount(),
				GpuBatches, GpuGlyphs, GpuReadbacks, GpuFallbacks, GpuPrepared, GpuPrepareMs, GpuApplyMs,
				m_pGlyphMap->QmAtlasDimension(), m_pGlyphMap->QmAtlasGrowthCount(),
				m_QmPerfTextContainerNew, m_QmPerfTextContainerUploads, m_QmPerfTextContainerCreateMs, m_QmPerfTextContainerUploadMs,
				m_QmPerfLayoutCalls, m_QmPerfLayoutMs, m_QmPerfLayoutGlyphs, m_QmPerfLayoutQuads,
				m_QmPerfLayoutMeasureCalls, m_QmPerfLayoutMeasureMs, m_QmPerfLayoutWordMeasureCalls, m_QmPerfLayoutWordMeasureMs,
				MainThreadMs, FrameMs);
			QmPerfLogPayload("perf/text", aPayload, pClient);
			m_QmTextLastBudgetLogNs = NowNs;
		}
		const int64_t WindowNs = NowNs - m_QmTextWindowStartNs;
		if(WindowNs >= 5 * 1000 * 1000 * 1000LL)
		{
			const double WindowMs = (double)WindowNs / 1000000.0;
			const double WindowFps = WindowMs > 0.0 ? (double)m_QmTextWindowFrames * 1000.0 / WindowMs : 0.0;
			char aPayload[1792];
			str_format(aPayload, sizeof(aPayload),
				"event=text_runtime_summary window_ms=%.1f frames=%d fps=%.1f glyph_new=%d glyph_uploads=%d glyph_rasterize_ms=%.3f max_glyph_new=%d glyph_worker_queued=%d glyph_worker_completed=%d glyph_worker_jobs=%d glyph_worker_overflows=%d glyph_worker_rasterize_ms=%.3f glyph_worker_apply_ms=%.3f glyph_worker_pending=%zu glyph_worker_active=%d gpu_batches=%d gpu_glyphs=%d gpu_readbacks=%d gpu_fallbacks=%d gpu_prepared=%zu gpu_prepare_ms=%.3f gpu_apply_ms=%.3f atlas_dim=%zu atlas_growths=%d text_container_uploads=%d layout_calls=%d layout_ms=%.3f layout_glyphs=%d layout_quads=%d layout_measure_calls=%d layout_measure_ms=%.3f word_measure_calls=%d word_measure_ms=%.3f main_thread_ms=%.3f frame_ms=%.3f",
				WindowMs, m_QmTextWindowFrames, WindowFps, m_QmTextWindowGlyphNew, m_QmTextWindowGlyphUploads,
				m_QmTextWindowRasterizeMs, m_QmTextWindowMaxGlyphNew, m_QmTextWindowWorkerQueued, m_QmTextWindowWorkerCompleted,
				m_QmTextWindowWorkerJobs, m_QmTextWindowWorkerOverflows, m_QmTextWindowWorkerRasterizeMs, m_QmTextWindowWorkerApplyMs,
				m_pGlyphMap->QmGlyphWorkerPendingCount(), m_pGlyphMap->QmGlyphWorkerActiveCount(),
				m_QmTextWindowGpuBatches, m_QmTextWindowGpuGlyphs, m_QmTextWindowGpuReadbacks, m_QmTextWindowGpuFallbacks,
				m_pGlyphMap->QmGpuPreparedCount(), m_QmTextWindowGpuPrepareMs, m_QmTextWindowGpuApplyMs,
				m_pGlyphMap->QmAtlasDimension(), m_pGlyphMap->QmAtlasGrowthCount(),
				m_QmTextWindowTextContainerUploads,
				m_QmTextWindowLayoutCalls, m_QmTextWindowLayoutMs, m_QmTextWindowLayoutGlyphs, m_QmTextWindowLayoutQuads,
				m_QmTextWindowLayoutMeasureCalls, m_QmTextWindowLayoutMeasureMs, m_QmTextWindowLayoutWordCalls, m_QmTextWindowLayoutWordMs,
				MainThreadMs, FrameMs);
			// 5 秒汇总和分钟级热力图是低帧诊断的主证据，不能被每秒明细限流丢掉。
			QmPerfLogPayloadForce("perf/text", aPayload, pClient);
			ResetQmTextWindow(NowNs);
		}
		// 冷字形热力图只在有新增字形时按分钟采样，避免把逐帧日志撑爆。
		static int64_t s_QmLastGlyphHeatLog = 0;
		const int64_t NowTicks = time_get();
		if(GlyphNew > 0 && (s_QmLastGlyphHeatLog == 0 || NowTicks - s_QmLastGlyphHeatLog >= time_freq() * 60))
		{
			s_QmLastGlyphHeatLog = NowTicks;
			char aHeat[768];
			m_pGlyphMap->FormatQmGlyphMissHeat(aHeat, sizeof(aHeat), 16);
			char aHeatPayload[1024];
			str_format(aHeatPayload, sizeof(aHeatPayload), "event=text_glyph_heatmap atlas_dim=%zu atlas_growths=%d top_misses=%s",
				m_pGlyphMap->QmAtlasDimension(), m_pGlyphMap->QmAtlasGrowthCount(), aHeat);
			QmPerfLogPayloadForce("perf/text", aHeatPayload);
		}
		// 全量使用热力图独立采样：即使本轮没有新字形，也要能看到当前可见
		// 文本实际用了哪些字号和字符，供预热计划与未来 8192 图集决策使用。
		static int64_t s_QmLastGlyphUseHeatLog = 0;
		if(m_pGlyphMap->QmGlyphUseTotal() > 0 &&
			(s_QmLastGlyphUseHeatLog == 0 || NowTicks - s_QmLastGlyphUseHeatLog >= time_freq() * 60))
		{
			s_QmLastGlyphUseHeatLog = NowTicks;
			char aHeat[1024];
			m_pGlyphMap->FormatQmGlyphUseHeat(aHeat, sizeof(aHeat), 24);
			char aHeatPayload[1280];
			str_format(aHeatPayload, sizeof(aHeatPayload),
				"event=text_glyph_use_heatmap atlas_dim=%zu atlas_growths=%d total=%" PRIu64 " distinct=%zu top_used=%s",
				m_pGlyphMap->QmAtlasDimension(), m_pGlyphMap->QmAtlasGrowthCount(),
				m_pGlyphMap->QmGlyphUseTotal(), m_pGlyphMap->QmGlyphUseDistinct(), aHeat);
			QmPerfLogPayloadForce("perf/text", aHeatPayload);
		}
		ResetQmTextRuntimeBudgetCounters(false);
	}

	SQmTextRuntimeBudgetSnapshot QmTextRuntimeBudgetSnapshot() const override
	{
		return m_QmLastTextRuntimeBudgetSnapshot;
	}

	// QmClient: 每渲染帧末尾由主循环调用。消费本帧的字形统计，容器创建数
	// 由 CreateTextContainer 递增。单帧超过阈值时打 text_frame_stats 日志，
	// 用于定位"进服后前几下卡顿"这类单帧文本渲染尖峰。
	void QmTextFrameEnd() override
	{
		++m_DrawCacheFrame;
		if(m_pGlyphMap == nullptr)
			return;
		if(!m_QmGlyphWorkerStateLogged)
		{
			m_QmGlyphWorkerStateLogged = true;
			IKernel *pKernel = Kernel();
			const int EngineReady = pKernel != nullptr && pKernel->RequestInterface<IEngine>() != nullptr ? 1 : 0;
			const int Pending = m_pGlyphMap->QmGlyphWorkerPendingCount();
			const int Active = m_pGlyphMap->QmGlyphWorkerActiveCount();
			dbg_msg("textrender/qm", "event=glyph_worker_state enabled=%d engine=%d mode=%d pending=%d active=%d gpu_prepared=%zu gpu_batch_active=%d",
				m_pGlyphMap->QmGlyphWorkerEnabled() ? 1 : 0, EngineReady, g_Config.m_QmTextRasterMode, Pending, Active,
				m_pGlyphMap->QmGpuPreparedCount(), m_pGlyphMap->QmGpuBatchActiveCount());
		}
		PruneOldAtlasEntries();
		RetryPendingTextContainerDeletions();

		// 失败时至多每秒重试一次，避免每个标签或高帧率循环反复复制整张图集。
		if(!m_pGlyphMap->TexturesReady() && time_get_nanoseconds() >= m_NextGraphicsRestoreAttempt)
			RestoreGraphicsResources();
		UpdateSystemFontScan();
		m_pGlyphMap->RetryFailedGlyphs();
		// 后台字形任务在帧末统一提交与发布；单帧发布有 0.5ms 上限，结果留到下一帧。
		m_pGlyphMap->SubmitQmGlyphTasks();
		m_pGlyphMap->PollQmGlyphWorkerResults(&m_QmFontFaceData);
		// GPU 路线只消费不可见预热：worker 产出轮廓几何，主线程装箱提交，
		// 读回结果异步落到图集；当前可见页从不等待这条链。
		m_pGlyphMap->PollQmGpuBatch(&m_QmFontFaceData);
		m_pGlyphMap->SubmitQmGpuBatch(&m_QmFontFaceData);

		// QmClient: 帧末兜底提交——本帧只构建未渲染时（如菜单预构建）脏区
		// 失败区域每帧末重试一次；先提交再消费统计，包含合批提交成本。
		const bool UploadsAccepted = m_pGlyphMap->FlushPendingGlyphUploads(true);
		if(m_pGlyphMap->QmGlyphBenchmarkActive())
			m_pGlyphMap->FinishQmGlyphBenchmark(UploadsAccepted, Kernel()->RequestInterface<IClient>());

		int FrameGlyphNew = 0;
		int FrameGlyphUploads = 0;
		double FrameRasterizeMs = 0.0;
		double FrameUploadMs = 0.0;
		int FrameUploadBatches = 0;
		double FrameUploadBatchMs = 0.0;
		m_pGlyphMap->ConsumeQmPerfGlyphStats(FrameGlyphNew, FrameGlyphUploads, FrameRasterizeMs, FrameUploadMs, FrameUploadBatches, FrameUploadBatchMs);
		m_QmEndedFrameGlyphStats.m_New += FrameGlyphNew;
		m_QmEndedFrameGlyphStats.m_Uploads += FrameGlyphUploads;
		m_QmEndedFrameGlyphStats.m_RasterizeMs += FrameRasterizeMs;
		m_QmEndedFrameGlyphStats.m_UploadMs += FrameUploadMs;
		m_QmEndedFrameGlyphStats.m_UploadBatches += FrameUploadBatches;
		m_QmEndedFrameGlyphStats.m_UploadBatchMs += FrameUploadBatchMs;
		m_QmEndedFrameGlyphStats.m_MaxNew = std::max(m_QmEndedFrameGlyphStats.m_MaxNew, FrameGlyphNew);
		IKernel *pKernel = Kernel();
		m_pGlyphMap->QmLogNameplateGlyphCacheFrame(m_QmFrameContainerCreates, QmPerfEnabled() && pKernel != nullptr ? pKernel->RequestInterface<IClient>() : nullptr);
		constexpr int ContainerCreatesThreshold = 256;
		constexpr double RasterizeThresholdMs = 4.0;
		constexpr int GlyphNewThreshold = 96;

		if(FrameRasterizeMs > m_QmPeakFrameRasterizeMs)
			m_QmPeakFrameRasterizeMs = FrameRasterizeMs;
		if(m_QmFrameContainerCreates > m_QmPeakFrameContainerCreates)
			m_QmPeakFrameContainerCreates = m_QmFrameContainerCreates;
		if(FrameGlyphNew > m_QmPeakFrameGlyphNew)
			m_QmPeakFrameGlyphNew = FrameGlyphNew;

		char aSyncSizes[448];
		m_pGlyphMap->TakeQmPerfSyncRasterSizes(aSyncSizes, sizeof(aSyncSizes));
		if(QmPerfEnabled() && (m_QmFrameContainerCreates >= ContainerCreatesThreshold ||
					      FrameRasterizeMs >= RasterizeThresholdMs || FrameGlyphNew >= GlyphNewThreshold))
		{
			IClient *pClient = pKernel != nullptr ? pKernel->RequestInterface<IClient>() : nullptr;
			const unsigned long long FrameId = pClient != nullptr ? (unsigned long long)pClient->PerfFrame() : 0;
			const int ClientState = pClient != nullptr ? (int)pClient->State() : -1;
			float ScreenX0 = 0, ScreenY0 = 0, ScreenX1 = 0, ScreenY1 = 0;
			Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
			char aPayload[896];
			str_format(aPayload, sizeof(aPayload),
				"event=text_frame_stats frame=%llu state=%d container_creates=%d glyph_new=%d glyph_uploads=%d glyph_upload_batches=%d glyph_rasterize_ms=%.3f glyph_upload_batch_ms=%.3f peak_creates=%d peak_rasterize_ms=%.3f peak_glyph_new=%d sync_sizes=%s screen=%.0fx%.0f graphics=%dx%d",
				FrameId, ClientState,
				m_QmFrameContainerCreates, FrameGlyphNew, FrameGlyphUploads, FrameUploadBatches, FrameRasterizeMs, FrameUploadBatchMs,
				m_QmPeakFrameContainerCreates, m_QmPeakFrameRasterizeMs, m_QmPeakFrameGlyphNew, aSyncSizes,
				ScreenX1 - ScreenX0, ScreenY1 - ScreenY0, Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
			QmPerfLogPayload("perf/text", aPayload);
		}

		m_QmFrameContainerCreates = 0;
	}

	// QmClient: 预热单个字形。命中缓存时零成本；未命中则光栅化并写入图集。
	// 供菜单在构建文本容器前分帧调用（字形光栅化幂等可中断，文本容器构建不可）。
	void QmPrewarmGlyph(int Chr, int FontSize) override
	{
		if(m_pGlyphMap == nullptr || Chr <= 0)
			return;
		m_pGlyphMap->GetGlyph(Chr, FontSize);
	}

	EQmGlyphQueueResult QmQueueGlyphForPrewarm(int Chr, int FontSize) override
	{
		if(m_pGlyphMap == nullptr || Chr <= 0)
			return EQmGlyphQueueResult::REJECTED;
		return m_pGlyphMap->QmQueueGlyphForPrewarm(Chr, FontSize, m_QmFontFaceData);
	}

	// QmClient: 空闲帧预热“最近缺失字形”，返回本次实际预热数量。
	int QmPrewarmRecentGlyphs(int MaxCount) override
	{
		if(m_pGlyphMap == nullptr || MaxCount <= 0)
			return 0;
		return m_pGlyphMap->QmPrewarmRecentGlyphMisses(MaxCount, m_QmFontFaceData);
	}

	bool QmRecentGlyphPrewarmComplete() const override
	{
		return m_pGlyphMap == nullptr || m_pGlyphMap->QmRecentGlyphPrewarmComplete();
	}

	size_t QmRecentGlyphPrewarmRemaining() const override
	{
		return m_pGlyphMap == nullptr ? 0 : m_pGlyphMap->QmRecentGlyphPrewarmRemaining();
	}

	size_t QmGlyphAtlasDimension() const override
	{
		return m_pGlyphMap == nullptr ? 0 : m_pGlyphMap->QmAtlasDimension();
	}

	int QmGlyphAtlasGrowthCount() const override
	{
		return m_pGlyphMap == nullptr ? 0 : m_pGlyphMap->QmAtlasGrowthCount();
	}

	bool QmGlyphWorkerEnabled() const override
	{
		return m_pGlyphMap != nullptr && m_pGlyphMap->QmGlyphWorkerEnabled();
	}

	void QmSetGlyphPrewarmBurst(bool Burst) override
	{
		if(m_pGlyphMap != nullptr)
			m_pGlyphMap->QmSetGlyphPrewarmBurst(Burst);
	}

	bool QmQueueTextGlyphsForPrewarm(const char *pText, int FontSize, int MaxGlyphs, int *pNewlyQueued = nullptr, bool *pAllScheduled = nullptr) override
	{
		if(m_pGlyphMap == nullptr)
		{
			if(pNewlyQueued != nullptr)
				*pNewlyQueued = 0;
			if(pAllScheduled != nullptr)
				*pAllScheduled = true;
			return true;
		}
		return m_pGlyphMap->QmQueueTextGlyphsForPrewarm(pText, FontSize, MaxGlyphs, m_QmFontFaceData, pNewlyQueued, pAllScheduled);
	}

	int QmGlyphWorkerPendingCount() const override
	{
		return m_pGlyphMap == nullptr ? 0 : static_cast<int>(m_pGlyphMap->QmGlyphWorkerPendingCount());
	}

	int QmGlyphWorkerActiveCount() const override
	{
		return m_pGlyphMap == nullptr ? 0 : m_pGlyphMap->QmGlyphWorkerActiveCount();
	}

	int QmRecentGlyphMissCount() const override
	{
		return m_pGlyphMap == nullptr ? 0 : (int)m_pGlyphMap->QmRecentGlyphMissCount();
	}

	// QmClient: 跨会话持久化缺失字形集合（文本格式，每行 "Chr Size"）。
	void QmLoadRecentGlyphs(IStorage *pStorage, const char *pPath) override
	{
		if(m_pGlyphMap != nullptr)
			m_pGlyphMap->QmLoadRecentGlyphs(pStorage, pPath);
	}

	void QmSaveRecentGlyphs(IStorage *pStorage, const char *pPath) override
	{
		if(m_pGlyphMap != nullptr && !m_pGlyphMap->QmSaveRecentGlyphs(pStorage, pPath))
		{
			try
			{
				log_warn("text", "Could not save recent glyph cache");
			}
			catch(...)
			{
			}
		}
	}

	void DetachPendingTextContainer(int Index) noexcept
	{
		STextContainer &Container = m_TextContainers.Get(Index);
		if(Container.m_NextPendingDeletion == -2)
			return;
		// 临时句柄不会交给外部 owner，待清理槽位只从链首领取。
		dbg_assert(m_FirstPendingTextContainer == Index, "Pending text container was released out of order.");
		m_FirstPendingTextContainer = Container.m_NextPendingDeletion;
		Container.m_NextPendingDeletion = -2;
	}

	void FreeTextContainerSlot(int Index)
	{
		// 副本句柄也随释放失效，不能因槽位复用重新指向另一段文字。
		STextContainer &Container = m_TextContainers.Get(Index);
		Container.m_pContainerUseCount->Invalidate();
		DetachPendingTextContainer(Index);
		// 持久容器保存长段文字或高细分渐变时，避免每个空闲槽位永久保留峰值。
		// 连续绘制的临时文字继续复用容量，软重建也不会经过此分支。
		if(!Container.m_SingleTimeUse && Container.m_StringInfo.m_vCharacterQuads.capacity() > 4096)
		{
			std::vector<STextCharQuad>().swap(Container.m_StringInfo.m_vCharacterQuads);
			std::vector<STextContainerGlyph>().swap(Container.m_vGlyphPositions);
			Container.m_SweepLayout = {};
		}
		Container.Reset();
		m_TextContainers.Release(Index);
	}

	void FreeTextContainer(STextContainerIndex &Index)
	{
		FreeTextContainerSlot(Index.m_Index);
		Index.Reset();
	}

	void DeleteTextContainerResources(STextContainer &Container)
	{
		if(Graphics()->IsTextBufferingEnabled())
			DeleteGraphicsBufferPair(Graphics(), Container.m_StringInfo.m_QuadBufferContainerIndex, Container.m_StringInfo.m_QuadBufferObjectIndex);
		Graphics()->DeleteQuadContainer(Container.m_StringInfo.m_SelectionQuadContainerIndex);
	}

	void QueueTextContainerDeletion(const STextContainerIndex &Index) noexcept
	{
		if(!m_TextContainers.IsAllocated(Index.m_Index) || !Index.m_UseCount)
			return;
		STextContainer &Container = m_TextContainers.Get(Index.m_Index);
		if(Container.m_pContainerUseCount.get() != Index.m_UseCount.get() || Container.m_NextPendingDeletion != -2)
			return;
		// 直接借用现有槽位串联，不在异常展开时申请内存或执行 GPU 删除。
		Container.m_NextPendingDeletion = m_FirstPendingTextContainer;
		m_FirstPendingTextContainer = Index.m_Index;
	}

	void RetryPendingTextContainerDeletions()
	{
		while(m_FirstPendingTextContainer != -1)
		{
			const int Index = m_FirstPendingTextContainer;
			try
			{
				DeleteTextContainerResources(m_TextContainers.Get(Index));
			}
			catch(const std::bad_alloc &)
			{
				return;
			}
			catch(const std::length_error &)
			{
				return;
			}
			FreeTextContainerSlot(Index);
		}
	}

	STextContainer &GetTextContainer(const STextContainerIndex &Index)
	{
		// 图集失效的容器仍需通过原槽位归还 CPU/GPU 资源。
		dbg_assert(m_TextContainers.IsAllocated(Index.m_Index), "Text container index was invalid.");
		STextContainer &TextContainer = m_TextContainers.Get(Index.m_Index);
		if(TextContainer.m_pContainerUseCount.get() != Index.m_UseCount.get())
		{
			TextContainer.m_pContainerUseCount = Index.m_UseCount;
		}
		return TextContainer;
	}

	// 设备重建或引擎关闭时清理 CPU 容器；GPU 生命周期由对应的重建或关闭流程处理。
	void InvalidateTextContainers()
	{
		m_FirstPendingTextContainer = -1;
		for(size_t Index = 0; Index < m_TextContainers.Size(); ++Index)
		{
			auto *pTextCont = &m_TextContainers.Get(Index);
			if(pTextCont->m_pContainerUseCount != nullptr)
				pTextCont->m_pContainerUseCount->Invalidate();
		}
		m_TextContainers.Clear();
	}

	struct SFontLoadOptions
	{
		const char *m_pSourceKey = nullptr;
		const char *m_pContentHash = nullptr;
		const char *m_pCustomPath = nullptr;
		const char *m_pPreviewPath = nullptr;
		bool m_System = false;
		bool m_LogLoadedFaces = true;
	};

	// 每个来源共用字节接管和登记事务，失败时只撤回本次 collection。
	bool LoadFontCollection(const char *pFontName, CQmFontCollection::TData pData, unsigned Size, const SFontLoadOptions &Options, std::vector<FT_Face> *pvLoadedFaces = nullptr)
	{
		std::unique_ptr<CQmFontCollection> pCollection;
		const CQmFontCollection *pPrepared = nullptr;
		const size_t OldCustomPaths = m_vLoadedCustomFontPaths.size();
		const size_t OldPreviewPaths = m_vQmPreviewLoadedPaths.size();
		bool SourceInserted = false, ContentInserted = false, ContentFacesInserted = false, Stored = false;
		auto SourceEntry = m_QmLoadedFontSources.end();
		auto ContentEntry = m_QmLoadedFontContents.end();
		auto ContentFacesEntry = m_QmFontContentFaces.end();
		try
		{
			pCollection = CQmFontCollection::Load(m_FTLibrary, pFontName, std::move(pData), Size);
			if(pCollection == nullptr)
				return false;
			pPrepared = pCollection.get();
			const auto &vFaces = pPrepared->Faces();
			if(pvLoadedFaces != nullptr)
			{
				if(vFaces.size() > pvLoadedFaces->max_size() - pvLoadedFaces->size())
					throw std::length_error("font output list is full");
				pvLoadedFaces->reserve(pvLoadedFaces->size() + vFaces.size());
			}
			if(Options.m_pSourceKey != nullptr)
			{
				const auto Result = m_QmLoadedFontSources.insert(Options.m_pSourceKey);
				SourceEntry = Result.first;
				SourceInserted = Result.second;
			}
			if(Options.m_pContentHash != nullptr)
			{
				const auto ContentResult = m_QmLoadedFontContents.insert(Options.m_pContentHash);
				ContentEntry = ContentResult.first;
				ContentInserted = ContentResult.second;
				const auto FacesResult = m_QmFontContentFaces.emplace(Options.m_pContentHash, vFaces);
				ContentFacesEntry = FacesResult.first;
				ContentFacesInserted = FacesResult.second;
			}
			for(FT_Face Face : vFaces)
			{
				m_QmFontFaceData.emplace(Face, std::make_pair(pPrepared->Data(), pPrepared->Size()));
				if(Options.m_System)
					m_QmSystemFontFaces.insert(Face);
			}
			if(Options.m_pCustomPath != nullptr)
				m_vLoadedCustomFontPaths.emplace_back(Options.m_pCustomPath);
			if(Options.m_pPreviewPath != nullptr)
				m_vQmPreviewLoadedPaths.emplace_back(Options.m_pPreviewPath);
			m_vpFontCollections.push_back(std::move(pCollection));
			Stored = true;
			// 名称与预览标记登记自身支持回滚；此后只追加已预留空间的指针。
			m_pGlyphMap->AddFontCollection(vFaces, Options.m_pPreviewPath != nullptr);
			if(pvLoadedFaces != nullptr)
				pvLoadedFaces->insert(pvLoadedFaces->end(), vFaces.begin(), vFaces.end());
		}
		catch(const std::exception &Error)
		{
			if(pPrepared != nullptr)
				for(FT_Face Face : pPrepared->Faces())
				{
					m_QmFontFaceData.erase(Face);
					m_QmSystemFontFaces.erase(Face);
				}
			if(SourceInserted)
				m_QmLoadedFontSources.erase(SourceEntry);
			if(ContentInserted)
				m_QmLoadedFontContents.erase(ContentEntry);
			if(ContentFacesInserted)
				m_QmFontContentFaces.erase(ContentFacesEntry);
			m_vLoadedCustomFontPaths.resize(OldCustomPaths);
			m_vQmPreviewLoadedPaths.resize(OldPreviewPaths);
			if(Stored)
				m_vpFontCollections.pop_back();
			log_error("textrender", "Failed to register font file '%s': %s", pFontName, Error.what());
			return false;
		}
		if(Options.m_LogLoadedFaces)
			log_debug("textrender", "Loaded %zu font face(s) from '%s'", pPrepared->Faces().size(), pFontName);
		return true;
	}

	void SetRenderFlags(unsigned Flags) override
	{
		m_RenderFlags = Flags;
	}

	uint64_t GlyphAtlasRevision() const override
	{
		return m_pGlyphMap != nullptr ? m_pGlyphMap->GlyphAtlasRevision() : 0;
	}

	bool RasterizeGlyphSdf(int Codepoint, int FontSize, unsigned char *pPixels, int CellSize, ivec2 &BitmapSize) override
	{
		return m_pGlyphMap && m_pGlyphMap->RasterizeGlyphSdf(Codepoint, FontSize, pPixels, CellSize, BitmapSize);
	}

	unsigned GetRenderFlags() const override
	{
		return m_RenderFlags;
	}

public:
	CTextRender()
	{
		m_pConsole = nullptr;
		m_pGraphics = nullptr;
		m_pStorage = nullptr;
		m_pGlyphMap = nullptr;

		m_Color = DefaultTextColor();
		m_UnmodifiedColor = m_Color;
		m_OutlineColor = DefaultTextOutlineColor();
		m_SelectionColor = DefaultTextSelectionColor();

		m_FTLibrary = nullptr;

		m_RenderFlags = 0;
		m_CursorRenderTime = time_get_nanoseconds();
	}

	bool Init() override
	{
		if(m_pGlyphMap != nullptr)
			return true;
		try
		{
			m_pConsole = Kernel()->RequestInterface<IConsole>();
			m_pGraphics = Kernel()->RequestInterface<IGraphics>();
			m_pStorage = Kernel()->RequestInterface<IStorage>();
			FT_Library Library = nullptr;
			const FT_Error Error = FT_Init_FreeType(&Library);
			if(Error != 0)
			{
				log_error("textrender", "Failed to initialize FreeType: %d", Error);
				Shutdown();
				return false;
			}
			m_FTLibrary = Library;
			m_pGlyphMap = new CGlyphMap(m_pGraphics, m_FTLibrary, Kernel()->RequestInterface<IEngine>());
			Console()->Register("qm_font_diagnostics", "s[family/style] i[codepoint]", CFGFLAG_CLIENT, ConQmFontDiagnostics, this, "Rescan fonts and query resolved Unicode face and glyph when qm_graphics_trace is enabled");
			Console()->Register("qm_glyph_benchmark", "", CFGFLAG_CLIENT, ConQmGlyphBenchmark, this, "Measure a fixed cold glyph batch with performance diagnostics enabled");

			// print freetype version
			{
				int LMajor, LMinor, LPatch;
				FT_Library_Version(m_FTLibrary, &LMajor, &LMinor, &LPatch);
				log_info("textrender", "Freetype version %d.%d.%d (compiled = %d.%d.%d)", LMajor, LMinor, LPatch, FREETYPE_MAJOR, FREETYPE_MINOR, FREETYPE_PATCH);
			}

			m_DefaultTextContainerInfo.m_Stride = sizeof(STextCharQuadVertex);
			m_DefaultTextContainerInfo.m_VertBufferBindingIndex = -1;

			m_DefaultTextContainerInfo.m_vAttributes.emplace_back();
			SBufferContainerInfo::SAttribute *pAttr = &m_DefaultTextContainerInfo.m_vAttributes.back();
			pAttr->m_DataTypeCount = 2;
			pAttr->m_FuncType = 0;
			pAttr->m_Normalized = false;
			pAttr->m_pOffset = nullptr;
			pAttr->m_Type = GRAPHICS_TYPE_FLOAT;

			m_DefaultTextContainerInfo.m_vAttributes.emplace_back();
			pAttr = &m_DefaultTextContainerInfo.m_vAttributes.back();
			pAttr->m_DataTypeCount = 2;
			pAttr->m_FuncType = 0;
			pAttr->m_Normalized = false;
			pAttr->m_pOffset = (void *)(sizeof(float) * 2);
			pAttr->m_Type = GRAPHICS_TYPE_FLOAT;

			m_DefaultTextContainerInfo.m_vAttributes.emplace_back();
			pAttr = &m_DefaultTextContainerInfo.m_vAttributes.back();
			pAttr->m_DataTypeCount = 4;
			pAttr->m_FuncType = 0;
			pAttr->m_Normalized = true;
			pAttr->m_pOffset = (void *)(sizeof(float) * 2 + sizeof(float) * 2);
			pAttr->m_Type = GRAPHICS_TYPE_UNSIGNED_BYTE;
			return true;
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to initialize text rendering: %s", Error.what());
			// 图形接口尚可用，在客户端早退和内核逆序关闭前释放已建立的资源。
			Shutdown();
			return false;
		}
	}

	void Shutdown() override
	{
		// 主循环已 ShutdownJobs，未接收的文件字节在此释放。
		m_pQmSystemFontScan.reset();
		m_QmFontRestore.Reset();
		ClearDrawCache();
		RetryPendingTextContainerDeletions();
		ClearTextEffectBuffers();
		InvalidateTextContainers();

		delete m_pGlyphMap;
		m_pGlyphMap = nullptr;

		m_QmFontFaceData.clear();
		m_QmFontContentFaces.clear();
		m_QmSystemFontFaces.clear();
		m_vpFontCollections.clear();
		if(m_FTLibrary != nullptr)
			FT_Done_FreeType(m_FTLibrary);
		m_FTLibrary = nullptr;

		m_DefaultTextContainerInfo.m_vAttributes.clear();

		m_pConsole = nullptr;
		m_pGraphics = nullptr;
		m_pStorage = nullptr;
	}

	// TClient
	static int LaziestFileCallback(const char *pFilename, int IsDir, int StorageType, void *pUser)
	{
		std::vector<std::string> *pVector = static_cast<std::vector<std::string> *>(pUser);
		if(IsDir)
			return 0;
		pVector->emplace_back(pFilename);
		return 0;
	}
	// TClient：递归收集字体文件，保留目录名以支持 fonts/fonts_store 下的字体包。
	struct SQmScannedFontFile
	{
		std::string m_Path;
		int m_StorageType;
	};
	struct SRecursiveFontScan
	{
		CTextRender *m_pThis;
		std::string m_Directory;
		std::vector<SQmScannedFontFile> *m_pFiles;
	};
	static int RecursiveFontFileCallback(const char *pFilename, int IsDir, int StorageType, void *pUser)
	{
		auto *pScan = static_cast<SRecursiveFontScan *>(pUser);
		if(pFilename == nullptr || pFilename[0] == '.' || pScan == nullptr)
			return 0;
		char aRelativePath[IO_MAX_PATH_LENGTH];
		if(pScan->m_Directory.size() + 1 + std::strlen(pFilename) >= sizeof(aRelativePath))
			return 0;
		str_format(aRelativePath, sizeof(aRelativePath), "%s/%s", pScan->m_Directory.c_str(), pFilename);
		if(IsDir)
		{
			// 未发布过的旧商店目录不做兼容读取；未知常规字体子目录仍正常递归。
			if(str_comp_nocase(aRelativePath, "fonts/downloaded_fonts") == 0)
				return 0;
			pScan->m_pThis->ScanCustomFontDirectory(StorageType, aRelativePath, *pScan->m_pFiles);
			return 0;
		}
		if(QmIsFontFile(pFilename))
			pScan->m_pFiles->push_back({aRelativePath, StorageType});
		return 0;
	}
	void ScanCustomFontDirectory(int StorageType, const char *pDirectory, std::vector<SQmScannedFontFile> &vFiles)
	{
		SRecursiveFontScan Scan{this, pDirectory, &vFiles};
		// 完整路径超出上限时停止当前目录，避免截断后递归回到同一目录。
		if(Storage()->ListDirectoryChecked(StorageType, pDirectory, RecursiveFontFileCallback, &Scan) == EFsListDirectoryResult::IO_FAILURE)
			log_warn("textrender", "Failed to scan custom font directory '%s' in storage %d", pDirectory, StorageType);
	}

	// TClient
	void UpdateCustomFontList()
	{
		try
		{
			std::vector<std::string> vAllFaces;
			for(const auto &CurrentFace : *m_pGlyphMap->GetFaces())
			{
				// 商店预览 face（未安装字体的临时加载面）不是已安装字体，
				// 不得进入字体族选择列表；用户真正安装后其文件会从字体目录
				// 加载出独立 face，正常出现在列表中。
				if(m_pGlyphMap->QmIsPreviewFace(CurrentFace))
					continue;
				// 符号字体没有 Unicode 字符表，字体名会被自己的符号面画成方框。
				if(!QmFontFaceHasUnicodeCharmap(CurrentFace))
					continue;
				if(!g_Config.m_QmShowSystemFonts && m_QmSystemFontFaces.count(CurrentFace))
					continue;
				// 字体族直接展示解码后的 family；Book 等样式由样式选择管理。
				char aFamily[256];
				str_copy(aFamily, m_pGlyphMap->FamilyName(CurrentFace));
				ReplaceHyphensWithSpaces(aFamily);
				std::string DisplayName = aFamily;
				if(DisplayName.empty())
					continue;
				vAllFaces.emplace_back(DisplayName);
			}

			std::vector<std::string> vCustomFontFaces;
			for(const auto &Face : vAllFaces)
			{
				// 图标字体不作为正文字体候选。
				if(str_find_nocase(Face.c_str(), "Phosphor") != nullptr)
					continue;
				if(std::find_if(vCustomFontFaces.begin(), vCustomFontFaces.end(), [&Face](const std::string &Existing) { return str_comp_nocase(Existing.c_str(), Face.c_str()) == 0; }) == vCustomFontFaces.end())
					vCustomFontFaces.push_back(Face);
			}
			m_CustomFontFaces.swap(vCustomFontFaces);
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to update font families: %s", Error.what());
		}
	}

	void UpdateCustomFontStyles(const char *pFamily)
	{
		try
		{
			if(pFamily == nullptr || pFamily[0] == '\0')
			{
				m_CustomFontStyles.clear();
				return;
			}
			std::vector<std::string> vCustomFontStyles;
			char aTargetFamily[FONT_NAME_SIZE];
			str_copy(aTargetFamily, pFamily);
			ReplaceHyphensWithSpaces(aTargetFamily);
			for(const auto &CurrentFace : *m_pGlyphMap->GetFaces())
			{
				if(!QmFontFaceHasUnicodeCharmap(CurrentFace))
					continue;
				if(!g_Config.m_QmShowSystemFonts && m_QmSystemFontFaces.count(CurrentFace))
					continue;
				char aNormalizedFamily[FONT_NAME_SIZE];
				str_copy(aNormalizedFamily, m_pGlyphMap->FamilyName(CurrentFace));
				ReplaceHyphensWithSpaces(aNormalizedFamily);
				if(!QmFontNamesEqual(aNormalizedFamily, aTargetFamily))
					continue;
				char aName[FONT_NAME_SIZE];
				str_format(aName, sizeof(aName), "%s %s", m_pGlyphMap->FamilyName(CurrentFace), m_pGlyphMap->StyleName(CurrentFace) != nullptr ? m_pGlyphMap->StyleName(CurrentFace) : "Regular");
				ReplaceHyphensWithSpaces(aName);
				if(std::find_if(vCustomFontStyles.begin(), vCustomFontStyles.end(), [&aName](const std::string &Existing) { return str_comp_nocase(Existing.c_str(), aName) == 0; }) == vCustomFontStyles.end())
					vCustomFontStyles.emplace_back(aName);
			}
			std::sort(vCustomFontStyles.begin(), vCustomFontStyles.end());
			m_CustomFontStyles.swap(vCustomFontStyles);
		}
		catch(const std::exception &Error)
		{
			// 不把旧字体族的样式提供给当前选择。
			m_CustomFontStyles.clear();
			log_error("textrender", "Failed to update font styles: %s", Error.what());
		}
	}
	// TClient
	// 启动与字体重载共用配置入口；已加载字体立即应用，缺失系统字体稍后恢复。
	void ApplyConfiguredFonts()
	{
		SetFontLanguageVariant(g_Config.m_ClLanguagefile);
		SetCustomFace(g_Config.m_QmCustomFont);
		SetCustomFaceCjk(g_Config.m_QmCustomFontCjk);
		SetCustomFaceIcons(g_Config.m_QmCustomFontIcons);
		SetCustomFontWeight(g_Config.m_QmCustomFontWeight);
		SetCustomFontWeightCjk(g_Config.m_QmCustomFontWeightCjk);
	}

	// 正文与字体商店仍扫描可搜索目录；内置 Phosphor 单独从 DATADIR 加载，
	// 不读取用户目录中 fonts/Phosphor 下的历史副本。
	void LoadCustomFonts()
	{
		try
		{
			m_QmShowSystemFonts = g_Config.m_QmShowSystemFonts != 0;
			std::vector<SQmScannedFontFile> vFontFiles;
			for(const char *pDirectory : {"fonts"})
			{
				// TYPE_ALL 的目录合并会先按文件名去重，坏用户文件会令同名随包文件根本不进入扫描。
				// 按实际存储来源分别枚举，读取与递归继续保持该来源。
				for(int StorageType = IStorage::TYPE_SAVE; StorageType < Storage()->NumPaths(); ++StorageType)
					ScanCustomFontDirectory(StorageType, pDirectory, vFontFiles);
			}
			std::sort(vFontFiles.begin(), vFontFiles.end(), [](const SQmScannedFontFile &Left, const SQmScannedFontFile &Right) {
				return Left.m_Path != Right.m_Path ? Left.m_Path < Right.m_Path : Left.m_StorageType < Right.m_StorageType;
			});
			for(const SQmScannedFontFile &File : vFontFiles)
			{
				const std::string &FilePath = File.m_Path;
				const std::string SourceKey = std::to_string(File.m_StorageType) + ":" + FilePath;
				if(m_QmLoadedFontSources.find(SourceKey) != m_QmLoadedFontSources.end())
					continue;
				if(str_startswith_nocase(FilePath.c_str(), "fonts/Phosphor/") != nullptr)
				{
					log_info("textrender", "Ignoring user copy of bundled icon font '%s'", FilePath.c_str());
					continue;
				}
				// 按真实存储来源去重，用户同名文件不能遮住另一来源中的有效字体。
				void *pFontData;
				unsigned FontDataSize;
				if(Storage()->ReadFile(FilePath.c_str(), File.m_StorageType, &pFontData, &FontDataSize))
				{
					CQmFontCollection::TData pData(pFontData, &free);
					char aContentHash[SHA256_MAXSTRSIZE];
					sha256_str(sha256(pFontData, FontDataSize), aContentHash, sizeof(aContentHash));
					if(m_QmLoadedFontContents.find(aContentHash) != m_QmLoadedFontContents.end())
					{
						const auto Content = m_QmFontContentFaces.find(aContentHash);
						m_vLoadedCustomFontPaths.push_back(FilePath);
						try
						{
							m_QmLoadedFontSources.insert(SourceKey);
						}
						catch(...)
						{
							m_vLoadedCustomFontPaths.pop_back();
							throw;
						}
						// 来源登记成功后，再把已加载的系统字体变为始终可见的普通字体。
						if(Content != m_QmFontContentFaces.end())
							for(FT_Face Face : Content->second)
								m_QmSystemFontFaces.erase(Face);
						continue;
					}
					SFontLoadOptions Options;
					Options.m_pSourceKey = SourceKey.c_str();
					Options.m_pContentHash = aContentHash;
					Options.m_pCustomPath = FilePath.c_str();
					LoadFontCollection(FilePath.c_str(), std::move(pData), FontDataSize, Options);
				}
				else
				{
					log_error("textrender", "Failed to open/read font file '%s'", FilePath.c_str());
				}
			}
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to load custom fonts: %s", Error.what());
		}
		// 缺失的系统字体交给后台按名称查找，启动先使用随包回退链。
		RequestSystemFontRestore();
		UpdateCustomFontList();
		RequestSystemFontScan();
	}

	CQmFontRestore::TSelection FontRestoreSelection() const
	{
		return {g_Config.m_QmCustomFont, g_Config.m_QmCustomFontCjk, g_Config.m_QmCustomFontIcons};
	}

	// 恢复已选字体和列出候选必须使用同一来源。指定的测试字体不可读时，不能改查本机字体。
	static std::vector<std::string> SystemFontFiles(const CQmFontScanJob::FCancelled &Cancelled, const std::vector<std::string> *pNames = nullptr)
	{
#if defined(CONF_QMCLIENT_TEST_STORAGE)
		const auto TestFont = windows_getenv_utf8(L"QMCLIENT_TEST_SYSTEM_FONT_FILE");
		if(!TestFont || (!TestFont->empty() && (!windows_is_absolute_path(*TestFont) || !QmIsFontFile(TestFont->c_str()) || !fs_is_file(TestFont->c_str()))))
		{
			log_error("test/font", "Invalid QMCLIENT_TEST_SYSTEM_FONT_FILE");
			return {};
		}
		if(!TestFont->empty())
		{
			if(!pNames)
				return {*TestFont};
			const char *pDelay = std::getenv("QMCLIENT_TEST_FONT_LOOKUP_DELAY_MS");
			const int DelayMs = pDelay != nullptr ? std::clamp(str_toint(pDelay), 0, 20000) : 0;
			log_info("test/font", "lookup_begin delay_ms=%d", DelayMs);
			const auto Deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(DelayMs);
			while(!Cancelled() && std::chrono::steady_clock::now() < Deadline)
				std::this_thread::sleep_until(std::min(Deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(10)));
			auto vFiles = QmFindSelectedFontFiles({*TestFont}, *pNames, Cancelled);
			log_info("test/font", "lookup_complete matches=%zu", vFiles.size());
			return vFiles;
		}
#endif
		auto vPaths = QmSystemFontPaths(Cancelled);
		if(pNames)
			return QmFindSelectedFontFiles(vPaths, *pNames, Cancelled);
		return vPaths;
	}

	void RequestSystemFontRestore()
	{
		try
		{
			const auto FindFiles = [](const std::vector<std::string> &vNames, const CQmFontScanJob::FCancelled &Cancelled) {
				return SystemFontFiles(Cancelled, &vNames);
			};
			auto pJob = m_QmFontRestore.Request(FontRestoreSelection(), [this](const char *pName) { return m_pGlyphMap->QmHasFace(pName); }, FindFiles, CQmFontScanJob::ReadAbsolute);
			if(pJob != nullptr)
				Kernel()->RequestInterface<IEngine>()->AddJob(pJob);
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to request saved font lookup: %s", Error.what());
		}
	}

	void RequestSystemFontScan()
	{
		try
		{
			if(!m_QmShowSystemFonts)
			{
				if(m_pQmSystemFontScan)
				{
					m_pQmSystemFontScan->Abort();
					m_pQmSystemFontScan.reset();
				}
				return;
			}
			if(!m_QmSystemFontsScanned && !m_pQmSystemFontScan && !m_QmFontRestore.Active())
			{
				// 已恢复的文件不用为候选列表再次读取和计算摘要。
				m_pQmSystemFontScan = std::make_shared<CQmFontScanJob>([LoadedSources = m_QmLoadedFontSources](const auto &Cancelled) {
					std::vector<std::string> vPaths;
					for(const std::string &Path : SystemFontFiles(Cancelled))
						if(!LoadedSources.count("system:" + Path))
							vPaths.push_back(Path);
					return vPaths;
				},
					CQmFontScanJob::ReadAbsolute);
				Kernel()->RequestInterface<IEngine>()->AddJob(m_pQmSystemFontScan);
			}
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to request system font scan: %s", Error.what());
		}
	}
	// 仅主动诊断读取字体，不切换配置、不改变 face 大小或现有 glyph slot。
	static void ConQmGlyphBenchmark(IConsole::IResult *pResult, void *pUser)
	{
		auto *pThis = static_cast<CTextRender *>(pUser);
		if(QmPerfEnabled() && g_Config.m_QmGraphicsTrace >= 1 && pThis->m_pGlyphMap != nullptr)
			pThis->m_pGlyphMap->StartQmGlyphBenchmark(pThis->m_QmFontFaceData, pThis->Kernel()->RequestInterface<IClient>());
	}

	static void ConQmFontDiagnostics(IConsole::IResult *pResult, void *pUser)
	{
		auto *pThis = static_cast<CTextRender *>(pUser);
		if(g_Config.m_QmGraphicsTrace < 1 || pThis->m_pGlyphMap == nullptr)
			return;
		pThis->LoadCustomFonts();
		for(const std::string &Family : pThis->m_CustomFontFaces)
			log_info("textrender/font", "event=font_family family='%s'", Family.c_str());
		const char *pRequested = pResult->GetString(0);
		std::string SelectionFamily, SelectionStyle;
		const bool SelectionResolved = pThis->QmResolveCustomFont(pRequested, SelectionFamily, SelectionStyle);
		log_info("textrender/font", "event=font_selection request='%s' resolved=%d family='%s' style='%s'", pRequested, SelectionResolved ? 1 : 0, SelectionFamily.c_str(), SelectionStyle.c_str());
		std::string FamilyConfig;
		const bool FamilyResolved = pThis->QmFontFamilyDefaultConfig(pRequested, FamilyConfig);
		int FamilyWeightMin = 0, FamilyWeightMax = 0;
		const bool FamilyVariable = FamilyResolved && pThis->CustomFontWeightRange(FamilyConfig.c_str(), FamilyWeightMin, FamilyWeightMax);
		const bool FamilyHan = FamilyResolved && pThis->QmFaceHasHan(FamilyConfig.c_str());
		log_info("textrender/font", "event=font_family_selection request='%s' resolved=%d config='%s' han=%d variable=%d min=%d max=%d", pRequested, FamilyResolved ? 1 : 0, FamilyConfig.c_str(), FamilyHan ? 1 : 0, FamilyVariable ? 1 : 0, FamilyWeightMin, FamilyWeightMax);
		for(const std::string &Style : *pThis->GetCustomFontStyles(pRequested))
			log_info("textrender/font", "event=font_family_style request='%s' face='%s'", pRequested, Style.c_str());
		pThis->UpdateCustomFontStyles(SelectionResolved ? SelectionFamily.c_str() : pRequested);
		for(const std::string &Style : pThis->m_CustomFontStyles)
			log_info("textrender/font", "event=font_style request='%s' face='%s'", pRequested, Style.c_str());
		FT_Face Face = pThis->m_pGlyphMap->QmDiagnosticFace(pRequested);
		const int Codepoint = pResult->GetInteger(1);
		if(Face == nullptr || Codepoint < 0 || Codepoint > 0x10FFFF)
		{
			log_info("textrender/font", "event=font_diagnostics request='%s' resolved=0 codepoint=%d families=%zu faces=%zu", pRequested, Codepoint, pThis->m_CustomFontFaces.size(), pThis->m_pGlyphMap->GetFaces()->size());
			return;
		}
		const FT_UInt GlyphIndex = FT_Get_Char_Index(Face, static_cast<FT_ULong>(Codepoint));
		FT_Face Probe = nullptr;
		const auto Source = pThis->m_QmFontFaceData.find(Face);
		FT_Error LoadError = Source == pThis->m_QmFontFaceData.end() ? 1 : FT_New_Memory_Face(pThis->m_FTLibrary, Source->second.first, Source->second.second, Face->face_index, &Probe);
		FT_Pos Advance = 0;
		if(LoadError == 0)
		{
			// 独立 face 查询设计单位，避免改变选中 face 的 glyph slot 和大小缓存。
			LoadError = FT_Load_Glyph(Probe, GlyphIndex, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING);
			if(LoadError == 0)
				Advance = Probe->glyph->advance.x;
			FT_Done_Face(Probe);
		}
		log_info("textrender/font", "event=font_diagnostics request='%s' resolved=1 family='%s' style='%s' codepoint=%d glyph=%u load_error=%d advance=%ld families=%zu faces=%zu", pRequested, pThis->m_pGlyphMap->FamilyName(Face), pThis->m_pGlyphMap->StyleName(Face), Codepoint, GlyphIndex, LoadError, static_cast<long>(Advance), pThis->m_CustomFontFaces.size(), pThis->m_pGlyphMap->GetFaces()->size());
	}

	// TClient
	std::vector<std::string> *GetCustomFaces() override
	{
		if(m_QmShowSystemFonts != (g_Config.m_QmShowSystemFonts != 0))
		{
			m_QmShowSystemFonts = g_Config.m_QmShowSystemFonts != 0;
			UpdateCustomFontList();
			RequestSystemFontScan();
		}
		return &m_CustomFontFaces;
	}

	void PublishSystemFont(CQmFontScanJob::SFile &File)
	{
		try
		{
			const auto Start = time_get_nanoseconds();
			const std::string SourceKey = "system:" + File.m_Path;
			if(!m_QmLoadedFontSources.count(SourceKey))
			{
				if(m_QmLoadedFontContents.count(File.m_Hash))
					m_QmLoadedFontSources.insert(SourceKey);
				else
				{
					SFontLoadOptions Options;
					Options.m_pSourceKey = SourceKey.c_str();
					Options.m_pContentHash = File.m_Hash.c_str();
					Options.m_System = true;
					Options.m_LogLoadedFaces = false;
					if(LoadFontCollection(File.m_Path.c_str(), std::move(File.m_pData), File.m_Size, Options))
					{
						UpdateCustomFontList();
					}
				}
			}
			if(QmPerfEnabled())
				log_info("perf/font", "event=system_font_publish duration_ms=%.3f", std::chrono::duration<double, std::milli>(time_get_nanoseconds() - Start).count());
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to publish system font '%s': %s", File.m_Path.c_str(), Error.what());
		}
	}

	void UpdateSystemFontScan()
	{
		// 配置可由控制台或配置载入改变，不依赖字体卡片处于视口内。
		if(m_QmShowSystemFonts != (g_Config.m_QmShowSystemFonts != 0))
			GetCustomFaces();
		RequestSystemFontRestore();
		if(m_QmFontRestore.Active())
		{
			CQmFontScanJob::SFile File;
			const bool Published = m_QmFontRestore.TakeNext(File);
			if(Published)
				PublishSystemFont(File);
			// 同族样式全部接收后再解析选择，保持 Regular/Book 的既有优先级。
			const auto Apply = [this](size_t Role, const char *pName) {
				if(Role == 0)
				{
					SetCustomFace(pName);
					SetCustomFontWeight(g_Config.m_QmCustomFontWeight);
				}
				else if(Role == 1)
				{
					SetCustomFaceCjk(pName);
					SetCustomFontWeightCjk(g_Config.m_QmCustomFontWeightCjk);
				}
				else
					SetCustomFaceIcons(pName);
				if(g_Config.m_QmGraphicsTrace)
					log_info("textrender/font", "event=system_font_restored role=%zu name='%s'", Role, pName);
			};
			m_QmFontRestore.Finish(FontRestoreSelection(), [this](const char *pName) { return m_pGlyphMap->QmHasFace(pName); }, Apply);
			// 恢复与列表共享每帧一个 collection 的接收预算。
			if(Published || m_QmFontRestore.Active())
				return;
		}
		RequestSystemFontScan();
		if(!m_pQmSystemFontScan || !g_Config.m_QmShowSystemFonts)
			return;
		CQmFontScanJob::SFile File;
		// 关闭候选扫描不取消上面的选择恢复；已发布的 face 保持有效。
		if(m_pQmSystemFontScan->TakeNext(File))
			PublishSystemFont(File);
		if(m_pQmSystemFontScan->Exhausted())
		{
			m_QmSystemFontsScanned = true;
			m_pQmSystemFontScan.reset();
			if(QmPerfEnabled())
				log_info("perf/font", "event=system_font_scan_complete families=%zu", m_CustomFontFaces.size());
		}
	}

	std::vector<std::string> *GetCustomFontStyles(const char *pFamily) override
	{
		UpdateCustomFontStyles(pFamily);
		return &m_CustomFontStyles;
	}
	bool QmResolveCustomFont(const char *pName, std::string &Family, std::string &Style) override
	{
		return m_pGlyphMap->ResolveFontSelection(pName, Family, Style);
	}
	bool QmFontFamilyDefaultConfig(const char *pFamily, std::string &Config) override
	{
		return m_pGlyphMap->FamilyDefaultConfig(pFamily, Config);
	}

	// TClient
	void SetCustomFace(const char *pFace) override
	{
		if(!m_pGlyphMap->TrySetDefaultFaceByName(pFace))
			log_info("textrender", "Configured custom font face '%s' is not bundled; using the default bundled face", pFace != nullptr ? pFace : "");
	}

	void SetFontPreviewFace(const char *pFace) override
	{
		m_pGlyphMap->SetFontPreviewFace(pFace);
	}

	// QmClient: 分类字体（中文/图标符号）。找不到配置的面时保持回退链并记录日志。
	void SetCustomFaceCjk(const char *pFace) override
	{
		if(!m_pGlyphMap->SetCjkFaceByName(pFace))
			log_info("textrender", "Configured Chinese font face '%s' is not available; following the default chain", pFace != nullptr ? pFace : "");
	}

	void SetCustomFaceIcons(const char *pFace) override
	{
		if(!m_pGlyphMap->SetIconsFaceByName(pFace))
			log_info("textrender", "Configured icon/symbol font face '%s' is not available; following the default chain", pFace != nullptr ? pFace : "");
	}

	// QmClient: 字体商店下载完成后重扫用户字体目录，并按当前配置重新解析各字体面。
	void ReloadCustomFonts() override
	{
		LoadCustomFonts();
		ApplyConfiguredFonts();
	}

	void SetCustomFontWeight(const int Weight) override
	{
		m_pGlyphMap->SetCustomFontWeight(Weight);
	}

	void SetCustomFontWeightCjk(const int Weight) override
	{
		m_pGlyphMap->SetCustomFontWeightCjk(Weight);
	}

	bool CustomFontWeightRange(const char *pFace, int &Min, int &Max) override
	{
		return m_pGlyphMap->CustomFontWeightRange(pFace, Min, Max);
	}

	bool QmHasCustomFace(const char *pFace) override
	{
		return m_pGlyphMap->QmHasFace(pFace);
	}

	bool QmFaceHasHan(const char *pFace) override
	{
		return m_pGlyphMap->QmFaceHasHan(pFace);
	}

	// QmClient: 商店预览面。字体文件尚未安装时从预览缓存目录临时加载进 face 池
	// （不刷新字体族列表，不会出现在字体下拉框）；已加载直接返回 true。
	bool QmEnsurePreviewFace(const char *pFamily, const char *pFilePath) override
	{
		try
		{
			if(pFamily == nullptr || pFamily[0] == '\0' || pFilePath == nullptr || pFilePath[0] == '\0')
				return false;
			if(m_pGlyphMap->QmHasFamily(pFamily))
				return true;
			const std::string Path(pFilePath);
			if(std::find_if(m_vQmPreviewLoadedPaths.begin(), m_vQmPreviewLoadedPaths.end(), [&Path](const std::string &Loaded) { return str_comp_nocase(Loaded.c_str(), Path.c_str()) == 0; }) != m_vQmPreviewLoadedPaths.end())
				return m_pGlyphMap->QmHasFamily(pFamily);
			void *pFontData = nullptr;
			unsigned FontDataSize = 0;
			if(!Storage()->ReadFile(pFilePath, IStorage::TYPE_ALL, &pFontData, &FontDataSize))
				return false;
			SFontLoadOptions Options;
			Options.m_pPreviewPath = Path.c_str();
			Options.m_LogLoadedFaces = false;
			if(LoadFontCollection(pFilePath, CQmFontCollection::TData(pFontData, &free), FontDataSize, Options))
			{
				// 新 face 可能是可变字体：把当前分类字重立即应用上去（坐标未变化时不会动图集）。
				m_pGlyphMap->SetCustomFontWeight(g_Config.m_QmCustomFontWeight);
				m_pGlyphMap->SetCustomFontWeightCjk(g_Config.m_QmCustomFontWeightCjk);
				return m_pGlyphMap->QmHasFamily(pFamily);
			}
			return false;
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to load preview font: %s", Error.what());
			return false;
		}
	}

	bool CustomFontHasVariableWeight(const char *pFace) const override
	{
		return m_pGlyphMap->CustomFontHasVariableWeight(pFace);
	}

	bool QmCopyActiveFontBytes(
		std::vector<uint8_t> &OutMainBytes, int &OutMainFaceIndex,
		std::vector<uint8_t> &OutCjkBytes, int &OutCjkFaceIndex) const override
	{
		OutMainBytes.clear();
		OutMainFaceIndex = 0;
		OutCjkBytes.clear();
		OutCjkFaceIndex = 0;
		if(m_pGlyphMap == nullptr)
			return false;

		const auto CopyFaceBytes = [this](FT_Face Face, std::vector<uint8_t> &OutBytes, int &OutFaceIndex) -> bool {
			if(Face == nullptr)
				return false;
			const auto It = m_QmFontFaceData.find(Face);
			if(It == m_QmFontFaceData.end() || It->second.first == nullptr || It->second.second <= 0)
				return false;
			const auto *pBegin = reinterpret_cast<const uint8_t *>(It->second.first);
			OutBytes.assign(pBegin, pBegin + static_cast<size_t>(It->second.second));
			OutFaceIndex = static_cast<int>(std::max<FT_Long>(0, Face->face_index));
			return true;
		};

		const auto HasHanGlyph = [](FT_Face Face) -> bool {
			return Face != nullptr && Face->charmap != nullptr &&
			       (FT_Get_Char_Index(Face, 0x4E2D) != 0 || FT_Get_Char_Index(Face, 0x6587) != 0);
		};

		FT_Face MainFace = m_pGlyphMap->DefaultFace();
		CopyFaceBytes(MainFace, OutMainBytes, OutMainFaceIndex);

		FT_Face CjkFace = m_pGlyphMap->QmCjkFace();
		if(CjkFace == nullptr)
		{
			if(HasHanGlyph(MainFace))
				CjkFace = MainFace;
			else if(HasHanGlyph(m_pGlyphMap->VariantFace()))
				CjkFace = m_pGlyphMap->VariantFace();
			else
			{
				for(FT_Face Fallback : m_pGlyphMap->FallbackFaces())
				{
					if(HasHanGlyph(Fallback))
					{
						CjkFace = Fallback;
						break;
					}
				}
			}
		}
		if(CjkFace != nullptr)
			CopyFaceBytes(CjkFace, OutCjkBytes, OutCjkFaceIndex);

		return !OutMainBytes.empty() || !OutCjkBytes.empty();
	}

	bool LoadBundledIconFonts()
	{
		if(!m_QmBundledIconFontsLoaded)
		{
			m_QmBundledIconFontsLoaded = true;
			static const char *const apStyles[] = {"Regular", "Bold", "Light", "Fill"};
			for(size_t Style = 0; Style < std::size(apStyles); ++Style)
			{
				char aRelativePath[IO_MAX_PATH_LENGTH];
				char aBundledPath[IO_MAX_PATH_LENGTH];
				str_format(aRelativePath, sizeof(aRelativePath), "fonts/Phosphor/Phosphor-%s.ttf", apStyles[Style]);
				void *pFontData = nullptr;
				unsigned FontDataSize = 0;
				if(!Storage()->GetDataPath(aRelativePath, aBundledPath, sizeof(aBundledPath)) ||
					!Storage()->ReadFile(aBundledPath, IStorage::TYPE_ABSOLUTE, &pFontData, &FontDataSize))
				{
					log_error("textrender", "Bundled Phosphor font unavailable: style=%s resource=%s", apStyles[Style], aRelativePath);
					continue;
				}
				std::vector<FT_Face> vLoadedFaces;
				if(!LoadFontCollection(aBundledPath, CQmFontCollection::TData(pFontData, &free), FontDataSize, SFontLoadOptions{}, &vLoadedFaces))
				{
					continue;
				}
				for(FT_Face Face : vLoadedFaces)
				{
					const int Missing = CGlyphMap::CountMissingIconGlyphs(Face, FontIcons::FONT_ICON_ALL, std::size(FontIcons::FONT_ICON_ALL));
					log_info("textrender", "Bundled Phosphor font: style=%s source='%s' missing_glyphs=%d", apStyles[Style], aBundledPath, Missing);
					if(Missing == 0 && m_apQmBundledIconFaces[Style] == nullptr)
						m_apQmBundledIconFaces[Style] = Face;
				}
			}
		}
		// 个别样式损坏时使用覆盖完整的随包样式；绝不退到用户同族面。
		FT_Face Regular = m_apQmBundledIconFaces[0];
		if(Regular == nullptr)
		{
			for(FT_Face Face : m_apQmBundledIconFaces)
			{
				if(Face != nullptr)
				{
					Regular = Face;
					log_warn("textrender", "Bundled Phosphor Regular unavailable; using another complete bundled style");
					break;
				}
			}
		}
		m_pGlyphMap->SetBundledIconFaces(Regular, m_apQmBundledIconFaces[1], m_apQmBundledIconFaces[2], m_apQmBundledIconFaces[3]);
		m_pGlyphMap->SetIconFontWeight(g_Config.m_QmUiIconWeight);
		return Regular != nullptr;
	}

	bool LoadFonts() override
	{
		try
		{
			// 重新注册默认面和回退链时，原先命中的字形可能不再是首选面。
			ClearDrawCache();
			const bool IconFontsLoaded = LoadBundledIconFonts();
			// 索引属于随包资源；用户的旧索引不能覆盖当前正文字体与图标契约。
			const char *pFilename = "fonts/index.json";
			char aIndexPath[IO_MAX_PATH_LENGTH];
			void *pFileData;
			unsigned JsonFileSize;
			if(!Storage()->GetDataPath(pFilename, aIndexPath, sizeof(aIndexPath)) || !Storage()->ReadFile(aIndexPath, IStorage::TYPE_ABSOLUTE, &pFileData, &JsonFileSize))
			{
				log_error("textrender", "Failed to open/read font index file '%s'", pFilename);
				return false;
			}

			CQmFontCollection::TData pIndexData(pFileData, &free);
			// 索引与解析结果在角色绑定或容器分配失败时也自动释放。
			json_settings JsonSettings{};
			char aError[256];
			const std::unique_ptr<json_value, decltype(&json_value_free)> pJsonData(JsonParseEx(&JsonSettings, static_cast<const json_char *>(pIndexData.get()), JsonFileSize, aError), &json_value_free);
			pIndexData.reset();
			if(pJsonData == nullptr)
			{
				log_error("textrender", "Failed to parse font index file '%s': %s", pFilename, aError);
				return false;
			}
			if(pJsonData->type != json_object)
			{
				log_error("textrender", "Font index malformed: root must be an object in file '%s'", pFilename);
				return false;
			}

			bool Success = IconFontsLoaded;

			// QmClient: 目录扫描统一建 face 池（随包与用户 fonts 目录），
			// 再按 index.json 绑定角色；'font files' 键废弃，仅为旧索引保留加载兼容。
			LoadCustomFonts();

			// extract font file definitions（旧索引兼容：目录扫描已加载的同名文件跳过）
			const json_value &FontFiles = (*pJsonData)["font files"];
			if(FontFiles.type == json_array)
			{
				for(unsigned FontFileIndex = 0; FontFileIndex < FontFiles.u.array.length; ++FontFileIndex)
				{
					if(FontFiles[FontFileIndex].type != json_string)
					{
						log_error("textrender", "Font index malformed: 'font files' must be an array of strings (error at index %d)", FontFileIndex);
						Success = false;
						continue;
					}

					char aFontName[IO_MAX_PATH_LENGTH];
					str_format(aFontName, sizeof(aFontName), "fonts/%s", FontFiles[FontFileIndex].u.string.ptr);
					const bool AlreadyLoaded = std::find_if(m_vLoadedCustomFontPaths.begin(), m_vLoadedCustomFontPaths.end(), [&aFontName](const std::string &Loaded) {
						return str_comp_nocase(Loaded.c_str(), aFontName) == 0;
					}) != m_vLoadedCustomFontPaths.end();
					if(AlreadyLoaded || str_startswith_nocase(aFontName, "fonts/Phosphor/") != nullptr)
						continue;
					void *pFontData;
					unsigned FontDataSize;
					if(Storage()->ReadFile(aFontName, IStorage::TYPE_ALL, &pFontData, &FontDataSize))
					{
						SFontLoadOptions Options;
						Options.m_pCustomPath = aFontName;
						LoadFontCollection(aFontName, CQmFontCollection::TData(pFontData, &free), FontDataSize, Options);
					}
					else
					{
						log_error("textrender", "Failed to open/read font file '%s'", aFontName);
						Success = false;
					}
				}
			}
			else if(FontFiles.type != json_none)
			{
				log_error("textrender", "Font index malformed: 'font files' must be an array");
				Success = false;
			}

			// extract default family name
			const json_value &DefaultFace = (*pJsonData)["default"];
			if(DefaultFace.type == json_string)
			{
				if(!m_pGlyphMap->SetDefaultFaceByName(DefaultFace.u.string.ptr))
				{
					Success = false;
				}
			}
			else
			{
				log_error("textrender", "Font index malformed: 'default' must be a string");
				Success = false;
			}
			// TClient
			m_pGlyphMap->AddFallbackFaceByName("DejaVu Sans");

			// extract language variant family names
			const json_value &Variants = (*pJsonData)["language variants"];
			if(Variants.type == json_object)
			{
				m_vVariants.reserve(Variants.u.object.length);
				for(size_t i = 0; i < Variants.u.object.length; ++i)
				{
					const json_value *pFamilyName = Variants.u.object.values[i].value;
					if(pFamilyName->type != json_string)
					{
						log_error("textrender", "Font index malformed: 'language variants' entries must have string values (error on entry '%s')", Variants.u.object.values[i].name);
						Success = false;
						continue;
					}

					SFontLanguageVariant Variant;
					str_format(Variant.m_aLanguageFile, sizeof(Variant.m_aLanguageFile), "languages/%s.txt", Variants.u.object.values[i].name);
					str_copy(Variant.m_aFamilyName, pFamilyName->u.string.ptr);
					m_vVariants.emplace_back(Variant);
				}
			}
			else
			{
				log_error("textrender", "Font index malformed: 'language variants' must be an array");
				Success = false;
			}

			// extract fallback family names
			const json_value &FallbackFaces = (*pJsonData)["fallbacks"];
			if(FallbackFaces.type == json_array)
			{
				for(unsigned i = 0; i < FallbackFaces.u.array.length; ++i)
				{
					if(FallbackFaces[i].type != json_string)
					{
						log_error("textrender", "Font index malformed: 'fallbacks' must be an array of strings (error at index %d)", i);
						Success = false;
						continue;
					}
					if(!m_pGlyphMap->AddFallbackFaceByName(FallbackFaces[i].u.string.ptr))
					{
						Success = false;
					}
				}
			}
			else
			{
				log_error("textrender", "Font index malformed: 'fallbacks' must be an array");
				Success = false;
			}

			// 图标角色已由随包 Phosphor 的实际 face 绑定，索引和正文配置不参与。
			ApplyConfiguredFonts();

			return Success;
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to load font configuration: %s", Error.what());
			return false;
		}
	}

	void SetFontPreset(EFontPreset FontPreset) override
	{
		m_pGlyphMap->SetFontPreset(FontPreset);
		m_FontPreset = FontPreset;
		m_Color = ResolveFontPresetColor(m_UnmodifiedColor);
	}

	EFontPreset GetFontPreset() const override
	{
		return m_FontPreset;
	}

	void SetIconFontWeight(int Weight) override
	{
		const auto *pPrevious = m_pGlyphMap->IconFace();
		m_pGlyphMap->SetIconFontWeight(Weight);
		if(pPrevious != m_pGlyphMap->IconFace())
			ClearDrawCache();
		// 实心图标缺少独立字面时也跟随当前图标字重。
		if(m_FontPreset == EFontPreset::ICON_FONT || m_FontPreset == EFontPreset::ICON_FONT_FILL)
			m_pGlyphMap->SetFontPreset(m_FontPreset);
	}

	void SetFontLanguageVariant(const char *pLanguageFile) override
	{
		// 真正换面时 SetVariantFaceByName 会更新图集代次，重复设置不必逐项释放。
		for(const auto &Variant : m_vVariants)
		{
			if(str_comp(pLanguageFile, Variant.m_aLanguageFile) == 0)
			{
				m_pGlyphMap->SetVariantFaceByName(Variant.m_aFamilyName);
				return;
			}
		}
		m_pGlyphMap->SetVariantFaceByName(nullptr);
	}

	bool Text(float x, float y, float FontSize, const char *pText, float LineWidth = -1.0f) override
	{
		CTextCursor Cursor;
		Cursor.SetPosition(vec2(x, y));
		Cursor.m_FontSize = FontSize;
		Cursor.m_LineWidth = LineWidth;
		return TextEx(&Cursor, pText, -1);
	}

	float TextWidth(float FontSize, const char *pText, int StrLength = -1, float LineWidth = -1.0f, int Flags = 0, const STextSizeProperties &TextSizeProps = {}) override
	{
		CTextCursor Cursor;
		Cursor.m_FontSize = FontSize;
		Cursor.m_Flags = Flags;
		Cursor.m_LineWidth = LineWidth;
		Cursor.m_CalculateVisualBoundingBox = TextSizeProps.m_pVisualTop || TextSizeProps.m_pVisualBottom;
		TextEx(&Cursor, pText, StrLength);
		if(TextSizeProps.m_pHeight)
			*TextSizeProps.m_pHeight = Cursor.Height();
		if(TextSizeProps.m_pAlignedFontSize)
			*TextSizeProps.m_pAlignedFontSize = Cursor.m_AlignedFontSize;
		if(TextSizeProps.m_pMaxCharacterHeightInLine)
			*TextSizeProps.m_pMaxCharacterHeightInLine = Cursor.m_MaxCharacterHeight;
		if(TextSizeProps.m_pVisualTop)
			*TextSizeProps.m_pVisualTop = Cursor.m_HasVisualBoundingBox ? Cursor.m_VisualTop - Cursor.m_StartY : 0.f;
		if(TextSizeProps.m_pVisualBottom)
			*TextSizeProps.m_pVisualBottom = Cursor.m_HasVisualBoundingBox ? Cursor.m_VisualBottom - Cursor.m_StartY : Cursor.Height();
		if(TextSizeProps.m_pLineCount)
			*TextSizeProps.m_pLineCount = Cursor.m_LineCount;
		return Cursor.m_LongestLineWidth;
	}

	STextBoundingBox TextBoundingBox(float FontSize, const char *pText, int StrLength = -1, float LineWidth = -1.0f, float LineSpacing = 0.0f, int Flags = 0) override
	{
		CTextCursor Cursor;
		Cursor.m_FontSize = FontSize;
		Cursor.m_Flags = Flags;
		Cursor.m_LineWidth = LineWidth;
		Cursor.m_LineSpacing = LineSpacing;
		TextEx(&Cursor, pText, StrLength);
		return Cursor.BoundingBox();
	}

	void TextColor(float r, float g, float b, float a) override
	{
		m_UnmodifiedColor = ColorRGBA(r, g, b, a);
		m_Color = ResolveFontPresetColor(m_UnmodifiedColor);
	}

	void TextColor(ColorRGBA Color) override
	{
		m_UnmodifiedColor = Color;
		m_Color = ResolveFontPresetColor(m_UnmodifiedColor);
	}

	void TextOutlineColor(float r, float g, float b, float a) override
	{
		m_OutlineColor.r = r;
		m_OutlineColor.g = g;
		m_OutlineColor.b = b;
		m_OutlineColor.a = a;
	}

	void TextOutlineColor(ColorRGBA Color) override
	{
		m_OutlineColor = Color;
	}

	void TextSelectionColor(float r, float g, float b, float a) override
	{
		m_SelectionColor.r = r;
		m_SelectionColor.g = g;
		m_SelectionColor.b = b;
		m_SelectionColor.a = a;
	}

	void TextSelectionColor(ColorRGBA Color) override
	{
		m_SelectionColor = Color;
	}

	ColorRGBA GetTextColor() const override
	{
		return m_Color;
	}

	ColorRGBA GetTextOutlineColor() const override
	{
		return m_OutlineColor;
	}

	ColorRGBA GetTextSelectionColor() const override
	{
		return m_SelectionColor;
	}

	STextContainerLayout TextLayout(vec2 Scale) const
	{
		return {Scale, m_RenderFlags & ~TEXT_RENDER_FLAG_ONE_TIME_USE, m_FontPreset,
			reinterpret_cast<uintptr_t>(m_pGlyphMap->PreviewFace()),
			reinterpret_cast<uintptr_t>(m_pGlyphMap->IconFace())};
	}

	STextContainerLayout GetTextContainerLayout() const override
	{
		return TextLayout(m_pGraphics->ScreenPixelScale());
	}

	enum class ELayoutMode
	{
		MEASURE,
		CREATE,
		APPEND,
		REPLACE,
	};

	struct SLayoutViewport
	{
		vec2 m_Origin;
		vec2 m_PixelScale;
		float m_CursorInnerWidth;
	};

	SLayoutViewport LayoutViewport() const
	{
		const auto Screen = m_pGraphics->GetScreen();
		const vec2 Size = Screen.Size();
		const vec2 Pixels = m_pGraphics->ScreenSize();
		return {Screen.m_TopLeft, TextPixelScale(Size, Pixels), Pixels.x > 0.0f ? (Size.x / Pixels.x) * 2 : 0.0f};
	}

	unsigned LayoutRenderFlags(float LineWidth) const
	{
		if(LineWidth <= 0.0f)
			return m_RenderFlags | TEXT_RENDER_FLAG_NO_FIRST_CHARACTER_X_BEARING | TEXT_RENDER_FLAG_NO_LAST_CHARACTER_ADVANCE;
		return m_RenderFlags;
	}

	static float AlignedFontSize(unsigned Flags, float FontSize, int ActualSize, float PixelScale)
	{
		// 浮点字号和名牌的光栅化尺寸仍取整数，显示尺寸保留原值。
		return (Flags & (TEXT_RENDER_FLAG_QM_NAMEPLATE | TEXT_RENDER_FLAG_QM_FLOAT_FONT_SIZE)) != 0 ? FontSize : ActualSize / PixelScale;
	}

	struct SGlyphPlacement
	{
		float m_Scale;
		float m_Advance;
		float m_Kerning;
		float m_BearingX;
		float m_BearingY;
		float m_Width;
		float m_Height;
		float m_PenStep;
		bool m_ApplyBearingX;
	};

	// 词宽、截断和最终顶点必须使用相同的字距、首尾留白规则和浮点加法顺序。
	SGlyphPlacement PlaceGlyph(const SGlyph &Glyph, const SGlyph *pPrevious, unsigned Flags, float Size, bool First, bool LastInk) const
	{
		const bool Nameplate = (Flags & TEXT_RENDER_FLAG_QM_NAMEPLATE) != 0;
		const float Scale = 1.0f / Glyph.m_FontSize;
		const bool ApplyBearingX = (Flags & TEXT_RENDER_FLAG_NO_X_BEARING) == 0 && (!First || (Flags & TEXT_RENDER_FLAG_NO_FIRST_CHARACTER_X_BEARING) == 0);
		const float LayoutBearingX = Nameplate ? Glyph.m_LayoutBearingX : Glyph.m_OffsetX;
		const float Advance = ((Flags & TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH) != 0 ? Glyph.m_Width : Glyph.m_AdvanceX + (ApplyBearingX ? 0.f : -LayoutBearingX)) * Scale * Size;
		const float Kerning = (Flags & TEXT_RENDER_FLAG_KERNING) != 0 ? m_pGlyphMap->Kerning(pPrevious, &Glyph).x * Scale * Size : 0.f;
		const float BearingX = (Nameplate ? Glyph.m_OffsetX - (ApplyBearingX ? 0.f : LayoutBearingX) : (ApplyBearingX ? Glyph.m_OffsetX : 0.f)) * Scale * Size;
		float Width = Glyph.m_Width * Scale * Size;
		float BearingY = (Flags & TEXT_RENDER_FLAG_NO_Y_BEARING) != 0 ? 0.f : Glyph.m_OffsetY * Scale * Size;
		float Height = Glyph.m_Height * Scale * Size;
		if((Flags & TEXT_RENDER_FLAG_NO_OVERSIZE) != 0 && Glyph.m_CharHeight * Scale * Size + BearingY > Size)
		{
			BearingY = 0.f;
			const float ScaleChar = (Height + BearingY) / Size;
			Height = Size;
			Width /= ScaleChar;
		}
		float PenStep = Advance + Kerning;
		if(LastInk && (Flags & TEXT_RENDER_FLAG_NO_LAST_CHARACTER_ADVANCE) != 0)
			PenStep = Nameplate ? (Glyph.m_LayoutWidth + (ApplyBearingX ? LayoutBearingX : 0.f)) * Scale * Size + Kerning : BearingX + Kerning + Width;
		return {Scale, Advance, Kerning, BearingX, BearingY, Width, Height, PenStep, ApplyBearingX};
	}

	// 单行的字距、边距和步进与位置、颜色、截断宽度无关。只保留原文已解析的连续前缀，
	// 每趟仍按原顺序加坐标、判定截断和省略号。放宽列宽时从前缀末尾接着解析。
	struct SGlyphRun
	{
		struct SKey
		{
			uint64_t m_AtlasRevision;
			FT_Face m_PreviewFace;
			EFontPreset m_Preset;
			unsigned m_Flags;
			int m_ActualSize;
			float m_AlignedSize;

			bool operator==(const SKey &) const = default;
		};
		struct SCell
		{
			const SGlyph *m_pGlyph;
			SGlyphPlacement m_Placement;
			int m_Character;
			int m_End;
		};
		static constexpr size_t MAX_GLYPHS = 48;
		SKey m_Key;
		std::array<SCell, MAX_GLYPHS> m_aCells;
		std::array<char, MAX_GLYPHS * 4> m_aText;
		size_t m_Length = 0;
		size_t m_Count = 0;
	};
	std::array<std::unique_ptr<SGlyphRun>, 256> m_apGlyphRuns{};

	// 使用期间独占这一项，嵌套测量或异常退出都不会读到部分更新的内容。
	struct SGlyphRunAccess
	{
		std::unique_ptr<SGlyphRun> *m_ppSlot = nullptr;
		std::unique_ptr<SGlyphRun> m_pRun;
		size_t m_Read = 0;
		size_t m_Recorded = 0;
		bool m_CanExtend = false;
		uint64_t m_Before = 0;

		void Begin(CTextRender &Render, const CTextCursor &Cursor, std::string_view Text, unsigned Flags, int ActualSize, bool IsRendered)
		{
			if(Text.empty() || Text.size() > SGlyphRun::MAX_GLYPHS * 4 ||
				Cursor.m_GlyphCount || Cursor.m_CharCount || Cursor.m_pfnColorSampler ||
				Cursor.m_CursorMode != TEXT_CURSOR_CURSOR_MODE_NONE || Cursor.m_CalculateSelectionMode != TEXT_CURSOR_SELECTION_MODE_NONE ||
				Text.find('\n') != std::string_view::npos)
				return;
			const SGlyphRun::SKey Key{Render.GlyphAtlasRevision(), Render.m_pGlyphMap->PreviewFace(), Render.m_FontPreset,
				Flags & ~(TEXT_RENDER_FLAG_ONE_TIME_USE | TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | TEXT_RENDER_FLAG_QM_SUBPIXEL_OFFSET),
				ActualSize, Cursor.m_AlignedFontSize};
			const size_t Hash = std::hash<std::string_view>{}(Text) + static_cast<size_t>(ActualSize) * 31 +
					    (Key.m_Flags ^ (Key.m_Flags >> 8)) + static_cast<size_t>(Key.m_Preset) * 131;
			auto &pSlot = Render.m_apGlyphRuns[Hash % Render.m_apGlyphRuns.size()];
			const bool Hit = pSlot && pSlot->m_Length == Text.size() && pSlot->m_Key == Key &&
					 std::string_view(pSlot->m_aText.data(), Text.size()) == Text;
			if(!Hit && !IsRendered)
				return;

			m_ppSlot = &pSlot;
			m_pRun = std::move(pSlot);
			if(!m_pRun)
				m_pRun.reset(new(std::nothrow) SGlyphRun);
			if(!m_pRun)
				return;
			if(!Hit)
			{
				m_pRun->m_Length = m_pRun->m_Count = 0;
				m_pRun->m_Key = Key;
			}
			m_Recorded = m_pRun->m_Count;
			m_CanExtend = IsRendered;
			m_Before = Render.m_pGlyphMap->UnsettledMeasurements();
		}

		const SGlyphRun::SCell *Next()
		{
			// 只读进入本趟之前就已发布的部分，当前趟新增的项不能再消费一次。
			return m_pRun && m_Read < m_pRun->m_Count ? &m_pRun->m_aCells[m_Read++] : nullptr;
		}

		void Record(const SGlyph *pGlyph, const SGlyphPlacement &Placement, int Character, int End)
		{
			if(!m_CanExtend || m_Recorded == SGlyphRun::MAX_GLYPHS)
				return;
			if(pGlyph->m_State != SGlyph::EState::RENDERED || pGlyph->m_Chr != Character)
			{
				m_CanExtend = false;
				return;
			}
			m_pRun->m_aCells[m_Recorded++] = {pGlyph, Placement, Character, End};
		}

		void Finish(const CTextRender &Render, std::string_view Text)
		{
			if(!m_pRun || *m_ppSlot || m_pRun->m_Key.m_AtlasRevision != Render.GlyphAtlasRevision())
				return;
			if(m_Recorded > m_pRun->m_Count && m_Before == Render.m_pGlyphMap->UnsettledMeasurements())
			{
				if(!m_pRun->m_Length)
				{
					mem_copy(m_pRun->m_aText.data(), Text.data(), Text.size());
					m_pRun->m_Length = Text.size();
				}
				m_pRun->m_Count = m_Recorded;
			}
			*m_ppSlot = std::move(m_pRun);
		}
	};

	// 折行只读取最终横坐标、可用字形数和已读取的 UTF-8 字节数。整词探测禁用换行，
	// 超宽时按原始行宽再走一次截断探测，保留第一个越界字符的字节数供调用方回退。
	void MeasureWord(CTextCursor &Cursor, CTextWordBuffer<SGlyph> &Word, const char *pText, int Length, const SLayoutViewport &View, int ActualSize, bool ReuseGlyphs)
	{
		const bool MeasurePerf = QmPerfEnabled();
		const auto Start = MeasurePerf ? time_get_nanoseconds() : 0ns;
		const unsigned Flags = LayoutRenderFlags(Cursor.m_LineWidth);
		const float Size = AlignedFontSize(Flags, Cursor.m_FontSize, ActualSize, View.m_PixelScale.y);
		const bool Nameplate = (Flags & TEXT_RENDER_FLAG_QM_NAMEPLATE) != 0;
		if((Flags & TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT) == 0)
			Cursor.m_X = SafePixelAlign(Cursor.m_X, View.m_PixelScale.x, View.m_Origin.x);
		const SGlyph *pPrevious = nullptr;
		const char *pCurrent = pText;
		const char *pEnd = pText + Length;
		for(size_t Index = 0; pCurrent < pEnd; ++Index)
		{
			const auto Token = Word.Next(Index, pCurrent, pEnd);
			Cursor.m_CharCount += Token.m_Bytes;
			const int Character = Token.m_Character == '\n' ? ' ' : Token.m_Character;
			const SGlyph *pGlyph = Token.m_pGlyph ? Token.m_pGlyph : m_pGlyphMap->GetGlyph(Character, ActualSize, Nameplate, false);
			if(!pGlyph)
				continue;
			// 冷字形仍需登记测量依赖和执行光栅化；替代字符不能绕过缺字重试。
			if(ReuseGlyphs && !Token.m_pGlyph && pGlyph->m_State == SGlyph::EState::RENDERED && pGlyph->m_Chr == Character)
				Word.RememberGlyph(Index, pGlyph);
			const auto Placement = PlaceGlyph(*pGlyph, pPrevious, Flags, Size, Cursor.m_GlyphCount == 0, pCurrent == pEnd && Character != ' ');
			if(Cursor.m_LineWidth > 0.0f && (Cursor.m_X + Placement.m_Kerning) + Placement.m_Advance - Cursor.m_StartX > Cursor.m_LineWidth)
				break;
			Cursor.m_X += Placement.m_PenStep;
			++Cursor.m_GlyphCount;
			pPrevious = pGlyph;
		}
		if(MeasurePerf)
		{
			++m_QmPerfLayoutWordMeasureCalls;
			m_QmPerfLayoutWordMeasureMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - Start).count();
		}
	}

	static std::string_view LayoutText(const char *pText, int Length)
	{
		if(!pText)
			return "";
		return {pText, static_cast<size_t>(QmTextLayoutByteLength(pText, Length))};
	}

	static bool CanCacheMeasurement(const CTextCursor &Cursor, std::string_view Text)
	{
		return !Text.empty() && Text.size() <= SMeasuredText::MAX_BYTES &&
		       Cursor.m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_NONE && Cursor.m_CursorMode == TEXT_CURSOR_CURSOR_MODE_NONE &&
		       Cursor.m_LineCount == 1 && Cursor.m_GlyphCount == 0 && Cursor.m_CharCount == 0 &&
		       Cursor.m_X == Cursor.m_StartX && Cursor.m_Y == Cursor.m_StartY &&
		       !Cursor.m_HasVisualBoundingBox && !Cursor.m_Truncated && Cursor.m_LongestLineWidth == 0.f && Cursor.m_MaxCharacterHeight == 0.f &&
		       Cursor.m_vColorSplits.empty() && Cursor.m_vCharOffsets.empty() && !Cursor.m_pfnColorSampler;
	}

	// 桶索引要区分同一标签的多个字号、测量模式和位置。命中仍逐字段比较完整键。
	static size_t LayoutHash(std::string_view Text, const CTextCursor &Cursor, unsigned Flags, EFontPreset Preset)
	{
		const auto Bits = [](float F) { return F == 0.f ? 0u : std::bit_cast<uint32_t>(F); };
		uint32_t Value = Bits(Cursor.m_FontSize) ^ std::rotl(Bits(Cursor.m_LineWidth), 5);
		Value ^= std::rotl(Bits(Cursor.m_LineSpacing), 7);
		Value ^= std::rotl(Bits(Cursor.m_X), 11) ^ std::rotl(Bits(Cursor.m_Y), 19);
		Value ^= Flags ^ (static_cast<unsigned>(Preset) << 16) ^ (static_cast<unsigned>(Cursor.m_Flags) << 20);
		Value ^= static_cast<uint32_t>(Cursor.m_MaxLines) * 31u + static_cast<uint32_t>(Cursor.m_CalculateVisualBoundingBox);
		Value ^= Value >> 16;
		Value *= 0x9e3779b9u;
		return std::hash<std::string_view>{}(Text) ^ std::rotr(Value, 24);
	}

	void MeasureText(CTextCursor &Cursor, std::string_view Text)
	{
		const SLayoutViewport View = LayoutViewport();
		SMeasureBucket *pBucket = nullptr;
		SMeasureKey Key{};
		uint64_t Before = 0;
		if(CanCacheMeasurement(Cursor, Text))
		{
			const unsigned Flags = m_RenderFlags & ~TEXT_RENDER_FLAG_ONE_TIME_USE;
			const vec2 Origin = (Flags & TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT) != 0 ? vec2{} : View.m_Origin;
			Key = {TextLayout(View.m_PixelScale), Origin,
				{Cursor.m_StartX, Cursor.m_StartY}, GlyphAtlasRevision(),
				Cursor.m_FontSize, Cursor.m_LineWidth, Cursor.m_LineSpacing, Cursor.m_MaxLines, Cursor.m_Flags, Cursor.m_CalculateVisualBoundingBox};
			const size_t Hash = LayoutHash(Text, Cursor, Flags, m_FontPreset);
			pBucket = &m_aMeasuredText[Hash % m_aMeasuredText.size()];
			for(const unsigned Index : {pBucket->m_Next ^ 1u, pBucket->m_Next})
			{
				const auto &Entry = pBucket->m_aEntries[Index];
				if(Entry.Matches(Key, Text))
				{
					if(!Entry.m_Dependencies.Current())
					{
						pBucket->m_Next = Index;
						break;
					}
					pBucket->m_Next = Index ^ 1u;
					m_pGlyphMap->IncludeMeasuredGlyphs(Entry.m_Dependencies);
					Entry.Apply(Cursor);
					return;
				}
			}
			Before = m_pGlyphMap->UnsettledMeasurements();
		}

		SGlyphMetricDependencies Dependencies;
		std::optional<CGlyphMap::CMeasureScope> Scope;
		if(pBucket)
			Scope.emplace(*m_pGlyphMap, Dependencies);
		STextContainer LayoutContainer;
		const bool MeasurePerf = QmPerfEnabled();
		const auto MeasureStart = MeasurePerf ? time_get_nanoseconds() : 0ns;
		AppendTextContainerImpl(LayoutContainer, &Cursor, Text, View, ELayoutMode::MEASURE);
		if(MeasurePerf)
		{
			++m_QmPerfLayoutMeasureCalls;
			m_QmPerfLayoutMeasureMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - MeasureStart).count();
		}

		// 先向外层传播省略号探测依赖，再把可选的扩展存储移动给缓存。
		Scope.reset();
		// 冷字形度量在光栅化后可能变化。替代字形、瞬时失败和图集换代都要保留重试机会。
		if(pBucket && m_pGlyphMap->UnsettledMeasurements() == Before && Key.m_AtlasRevision == GlyphAtlasRevision() && Dependencies.Current())
		{
			auto &Entry = pBucket->m_aEntries[pBucket->m_Next];
			if(Entry.Store(Key, Text, Cursor, std::move(Dependencies)))
				pBucket->m_Next ^= 1u;
		}
	}

	float MeasureUnconstrainedWidth(float FontSize, std::string_view Text)
	{
		// 省略号探测已经持有精确字节区间，复用测量入口而不再次从头扫描 NUL。
		CTextCursor Cursor;
		Cursor.m_Flags = 0;
		Cursor.m_FontSize = FontSize;
		MeasureText(Cursor, Text);
		return Cursor.m_LongestLineWidth;
	}

	const STextContainerIndex *CachedDrawContainer(CTextCursor *pCursor, const char *pText, int Length = -1) override
	{
		// 采样器可能每帧换色，必须每次运行。让调用方直接提交临时文字，
		// 避免把不会命中的细分网格、编辑选区及大段正文留在常驻缓存里。
		if(!m_CacheTextDraws || (pCursor->m_Flags & TEXTFLAG_RENDER) == 0 || pCursor->m_pfnColorSampler ||
			pCursor->m_vSelectionQuads.size() > 256 || pCursor->m_vColorSplits.size() > 256 || pCursor->m_vCharOffsets.size() > 256)
			return nullptr;

		const std::string_view Text = LayoutText(pText, Length);
		if(Text.size() > 1024)
			return nullptr;
		const auto View = LayoutViewport();
		const auto Layout = TextLayout(View.m_PixelScale);
		const unsigned Flags = Layout.m_RenderFlags;
		// 此缓存直接绘制绝对坐标；即使投影尺度相同，原点变化也可能改变像素相位。
		const vec2 Origin = (Flags & TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT) != 0 ? vec2{} : View.m_Origin;
		uint64_t Hash = LayoutHash(Text, *pCursor, Flags, m_FontPreset);
		Hash ^= Hash >> 32;
		Hash *= 0x9e3779b97f4a7c15ULL;
		Hash ^= Hash >> 32;
		const uint16_t Tag = static_cast<uint16_t>(Hash >> 16);
		static_assert(std::has_single_bit(std::tuple_size_v<decltype(m_aDrawCache)>));
		const size_t First = Hash % m_aDrawCache.size();
		const size_t Second = First ^ (1u | ((Hash >> 6) % m_aDrawCache.size()));
		for(const size_t Bucket : {First, Second})
		{
			if(auto *pSlot = m_aDrawCache[Bucket].Find(Tag, Text, *pCursor, Layout, Origin, m_Color))
			{
				pSlot->m_pEntry->m_Output.Apply(*pCursor);
				pSlot->m_LastFrame = m_DrawCacheFrame;
				pSlot->m_Reused = true;
				return &pSlot->m_pEntry->m_Container;
			}
		}

		auto *pSlot = ChooseDrawSlot(m_aDrawCache[First], m_aDrawCache[Second]);
		if(!pSlot)
			return nullptr;
		auto &pEntry = pSlot->m_pEntry;
		if(!pEntry)
			pEntry = std::make_unique<SDrawEntry>();
		pSlot->m_Building = true;
		const unsigned PreviousFlags = m_RenderFlags;
		try
		{
			DeleteTextContainer(pEntry->m_Container);
			pEntry->m_Text = Text;
			pEntry->m_Layout = Layout;
			pEntry->m_Fill = m_Color;
			pEntry->m_PixelOrigin = Origin;
			pEntry->m_Input = *pCursor;
			m_RenderFlags = Flags;
			CreateTextContainerImpl(pEntry->m_Container, pCursor, Text, View, &pEntry->m_Output);
			m_RenderFlags = PreviousFlags;
		}
		catch(...)
		{
			m_RenderFlags = PreviousFlags;
			ReleaseTemporaryTextContainer(pEntry->m_Container);
			pSlot->m_Building = false;
			throw;
		}
		pSlot->m_Building = false;
		pSlot->m_LastFrame = m_DrawCacheFrame;
		pSlot->m_Reused = false;
		pSlot->m_Tag = Tag;
		return &pEntry->m_Container;
	}

	bool TextEx(CTextCursor *pCursor, const char *pText, int Length = -1) override
	{
		if((pCursor->m_Flags & TEXTFLAG_RENDER) == 0)
		{
			MeasureText(*pCursor, LayoutText(pText, Length));
			return true;
		}

		if(const auto *pCached = CachedDrawContainer(pCursor, pText, Length))
		{
			if(!pCached->Valid())
				return false;
			RenderTextContainer(*pCached, DefaultTextColor(), m_OutlineColor);
			return true;
		}

		// 临时文字不对外借出索引。只复用已完整释放的句柄控制块，嵌套调用
		// 领取独立句柄，异常分支继续由待删除链表接管。
		STextContainerIndex TextCont = m_TemporaryIndex ? std::move(*m_TemporaryIndex) : STextContainerIndex{};
		m_TemporaryIndex.reset();
		try
		{
			{
				// 只恢复标量标志，不在析构中调用可能再次失败的 GPU 清理。
				struct SRestoreFlags
				{
					unsigned &m_Target;
					unsigned m_Previous;
					~SRestoreFlags() { m_Target = m_Previous; }
				};
				const SRestoreFlags Restore{m_RenderFlags, m_RenderFlags};
				m_RenderFlags |= TEXT_RENDER_FLAG_ONE_TIME_USE;
				CreateTextContainer(TextCont, pCursor, pText, Length);
			}
			const bool Prepared = TextCont.Valid();
			if(Prepared && (pCursor->m_Flags & TEXTFLAG_RENDER) != 0)
				RenderTextContainer(TextCont, DefaultTextColor(), m_OutlineColor);
			DeleteTextContainer(TextCont);
			m_TemporaryIndex.emplace(std::move(TextCont));
			return Prepared;
		}
		catch(...)
		{
			QueueTextContainerDeletion(TextCont);
			throw;
		}
	}

	bool CreateTextContainer(STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) override
	{
		return CreateTextContainerImpl(TextContainerIndex, pCursor, LayoutText(pText, Length), LayoutViewport(), nullptr);
	}

	bool CreateTextContainerImpl(STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, std::string_view Text, const SLayoutViewport &View, STextDrawCursorResult *pCacheOutput)
	{
		dbg_assert(!TextContainerIndex.Valid(), "Text container index was not cleared.");
		// 调用方只检查 Valid() 时，也要归还图集失效留下的旧槽位。
		DeleteTextContainer(TextContainerIndex);

		const bool PerfEnabled = QmPerfEnabled();
		const auto CreateStart = PerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds(0);
		if(PerfEnabled)
			++m_QmPerfTextContainerNew;
		++m_QmFrameContainerCreates;

		// 先领取槽位，再建立共享状态。两者都成功后才把索引交给调用方。
		TextContainerIndex.Reset();
		const int Slot = m_TextContainers.Allocate();
		if(Slot < 0)
			return false;
		try
		{
			TextContainerIndex.BindGlyphAtlas(m_pGlyphMap->GlyphAtlasRevisionSource());
		}
		catch(const std::bad_alloc &)
		{
			m_TextContainers.Release(Slot);
			return false;
		}
		TextContainerIndex.m_Index = Slot;
		STextContainer &TextContainer = GetTextContainer(TextContainerIndex);
		const auto LayoutStart = PerfEnabled ? time_get_nanoseconds() : 0ns;
		AppendTextContainerImpl(TextContainer, pCursor, Text, View, ELayoutMode::CREATE, pCacheOutput);
		if(PerfEnabled)
		{
			++m_QmPerfLayoutCalls;
			m_QmPerfLayoutMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - LayoutStart).count();
			m_QmPerfLayoutGlyphs += pCursor->m_GlyphCount;
			m_QmPerfLayoutQuads += (int)TextContainer.m_StringInfo.m_vCharacterQuads.size();
		}

		const bool IsRendered = (pCursor->m_Flags & TEXTFLAG_RENDER) != 0;

		if(TextContainer.m_StringInfo.m_vCharacterQuads.empty() && TextContainer.m_StringInfo.m_SelectionQuadContainerIndex == -1 && IsRendered)
		{
			if(PerfEnabled)
				m_QmPerfTextContainerCreateMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - CreateStart).count();
			FreeTextContainer(TextContainerIndex);
			return false;
		}
		else
		{
			if(PerfEnabled)
				m_QmPerfTextContainerCreateMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - CreateStart).count();
			if(Graphics()->IsTextBufferingEnabled() && IsRendered && !TextContainer.m_StringInfo.m_vCharacterQuads.empty())
			{
				// 可见时才建立缓冲。滚动列表中只出现一帧的标签优先走帧内数据流，
				// 多次追加在首次绘制时只上传最终结果，显式上传仍然立即生效。
				TextContainer.m_StreamFirstDraw = pCacheOutput != nullptr && Graphics()->SupportsTextStream();
			}

			TextContainer.m_LineCount = pCursor->m_LineCount;
			TextContainer.m_GlyphCount = pCursor->m_GlyphCount;
			TextContainer.m_CharCount = pCursor->m_CharCount;
			TextContainer.m_MaxLines = pCursor->m_MaxLines;
			TextContainer.m_LineWidth = pCursor->m_LineWidth;
			return true;
		}
	}

	void AppendTextContainer(STextContainerIndex TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) override
	{
		if(!TextContainerIndex.Valid())
			return;
		AppendTextContainerImpl(GetTextContainer(TextContainerIndex), pCursor, LayoutText(pText, Length), LayoutViewport(), ELayoutMode::APPEND);
	}

	void AppendTextContainerImpl(STextContainer &TextContainer, CTextCursor *pCursor, std::string_view Text, const SLayoutViewport &View, ELayoutMode Mode, STextDrawCursorResult *pCacheOutput = nullptr)
	{
		const char *pText = Text.data();
		const int Length = static_cast<int>(Text.size());
		// 同步光栅化诊断需要知道当前正在排版哪段文本；作用域结束后恢复，
		// 嵌套构建（如测量里再建容器）也不会串味。
		struct SScopedRasterText
		{
			const char *&m_pSlot;
			const char *m_pPrevious;
			SScopedRasterText(const char *&pSlot, const char *pValue) :
				m_pSlot(pSlot), m_pPrevious(pSlot) { m_pSlot = pValue; }
			~SScopedRasterText() { m_pSlot = m_pPrevious; }
		};
		const SScopedRasterText RasterTextScope(g_pQmCurrentRasterText, pText);
		const float ScreenX0 = View.m_Origin.x;
		const float ScreenY0 = View.m_Origin.y;
		const vec2 FakeToScreen = View.m_PixelScale;
		const float CursorX = SafePixelAlign(pCursor->m_X, FakeToScreen.x, ScreenX0);
		const float CursorY = SafePixelAlign(pCursor->m_Y, FakeToScreen.y, ScreenY0);
		const bool Existing = Mode == ELayoutMode::APPEND || Mode == ELayoutMode::REPLACE;
		if(!Existing)
		{
			TextContainer.m_SingleTimeUse = (m_RenderFlags & TEXT_RENDER_FLAG_ONE_TIME_USE) != 0;
			TextContainer.m_AlignedStartX = CursorX;
			TextContainer.m_AlignedStartY = CursorY;
			TextContainer.m_X = pCursor->m_X;
			TextContainer.m_Y = pCursor->m_Y;
			TextContainer.m_Flags = pCursor->m_Flags;
			TextContainer.m_RenderFlags = LayoutRenderFlags(pCursor->m_LineWidth);
		}
		if(Mode != ELayoutMode::MEASURE)
		{
			const int DebugLength = str_length(TextContainer.m_aDebugText);
			str_truncate(TextContainer.m_aDebugText + DebugLength, sizeof(TextContainer.m_aDebugText) - DebugLength, pText, Length);
		}
		// 正字号至少占一个物理像素；低分辨率的小字号不能退化为零行高。
		const int ActualSize = std::max(1, round_truncate(pCursor->m_FontSize * FakeToScreen.y));
		const bool Nameplate = (TextContainer.m_RenderFlags & TEXT_RENDER_FLAG_QM_NAMEPLATE) != 0;
		pCursor->m_AlignedFontSize = AlignedFontSize(TextContainer.m_RenderFlags, pCursor->m_FontSize, ActualSize, FakeToScreen.y);
		pCursor->m_AlignedLineSpacing = round_truncate(pCursor->m_LineSpacing * FakeToScreen.y) / FakeToScreen.y;

		const char *pCurrent = pText;
		const char *pEnd = pCurrent + Length;
		const char *pPrevBatchEnd = nullptr;
		const SGlyph *pEllipsisGlyph = nullptr;
		// Only text that does not fit as a whole is ellipsized. Both the ellipsis glyph and
		// the width of the whole text are only determined once the line width is nearly
		// exhausted, so text that stays well within it is never measured a second time.
		bool EllipsisGlyphResolved = false;
		bool EllipsisFitResolved = false;

		const unsigned RenderFlags = TextContainer.m_RenderFlags;

		float DrawX = 0.0f, DrawY = 0.0f;
		if((RenderFlags & TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT) != 0)
		{
			DrawX = pCursor->m_X;
			DrawY = pCursor->m_Y;
		}
		else
		{
			DrawX = CursorX;
			DrawY = CursorY;
		}

		int LineCount = pCursor->m_LineCount;

		const bool IsRendered = (pCursor->m_Flags & TEXTFLAG_RENDER) != 0;

		std::unique_ptr<SAnimatedTextLayout> pAnimated;
		if(pCursor->m_ReuseAnimatedLayout && Mode != ELayoutMode::APPEND &&
			(RenderFlags & TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD) == 0 && SAnimatedTextLayout::Eligible(*pCursor, Text))
		{
			// 光栅字号、最终对齐起点和世界字号决定本次顶点。平移镜头时仍按实际起点比较。
			const SAnimatedTextLayout::SKey Key{TextLayout({}), GlyphAtlasRevision(), {DrawX, DrawY}, ActualSize, pCursor->m_AlignedFontSize};
			if(Mode == ELayoutMode::REPLACE && TextContainer.m_pAnimatedLayout &&
				TextContainer.m_pAnimatedLayout->Apply(Key, Text, *pCursor, TextContainer.m_StringInfo))
			{
				TextContainer.m_BoundingBox = pCursor->BoundingBox();
				return;
			}
			pAnimated = std::move(TextContainer.m_pAnimatedLayout);
			if(!pAnimated)
				pAnimated.reset(new(std::nothrow) SAnimatedTextLayout);
			if(pAnimated)
				pAnimated->Begin(Key, Text, *pCursor, m_pGlyphMap->UnsettledMeasurements());
		}
		else if(Existing)
			TextContainer.m_pAnimatedLayout.reset();
		if(Mode == ELayoutMode::REPLACE)
			TextContainer.m_StringInfo.Clear();
		if(Existing && IsRendered && !Text.empty())
			TextContainer.m_StringInfo.BeginAppend((RenderFlags & TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD) == 0);

		const float CursorInnerWidth = View.m_CursorInnerWidth;
		const float CursorOuterWidth = CursorInnerWidth * 2;
		const float CursorOuterInnerDiff = (CursorOuterWidth - CursorInnerWidth) / 2;

		std::vector<IGraphics::CQuadItem> vSelectionQuads;
		pCursor->m_vSelectionQuads.clear();
		int SelectionQuadLine = -1;
		bool SelectionStarted = false;
		bool SelectionUsedPress = false;
		bool SelectionUsedRelease = false;
		int SelectionStartChar = -1;
		int SelectionEndChar = -1;
		int ByteOffset = pCursor->m_CharCount;
		const auto TextOffset = [&]() { return pCursor->m_UseByteOffsets ? ByteOffset : pCursor->m_GlyphCount; };

		const auto &&CheckChar = [&](vec2 CursorPos, float CharX, float CharWidth, float CharY) -> bool {
			float AlignedCharTop = CharY - pCursor->m_AlignedFontSize;
			float AlignedCharBottom = CharY + pCursor->m_AlignedLineSpacing;
			if((RenderFlags & TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT) == 0)
			{
				AlignedCharTop = SafePixelAlign(AlignedCharTop, FakeToScreen.y, ScreenY0);
				AlignedCharBottom = SafePixelAlign(AlignedCharBottom, FakeToScreen.y, ScreenY0);
			}
			return (CharX + CharWidth / 2.0f > CursorPos.x &&
				       CursorPos.y >= AlignedCharTop &&
				       CursorPos.y < AlignedCharBottom) ||
			       (CursorPos.x >= pCursor->m_X &&
				       CursorPos.y < AlignedCharTop);
		};
		const auto &&CheckInsideChar = [&](bool CheckOuter, vec2 CursorPos, float LastCharX, float LastCharWidth, float CharX, float CharWidth, float CharY) -> bool {
			return (LastCharX - LastCharWidth / 2 <= CursorPos.x &&
				       CharX + CharWidth / 2 > CursorPos.x &&
				       CursorPos.y >= CharY - pCursor->m_AlignedFontSize &&
				       CursorPos.y < CharY + pCursor->m_AlignedLineSpacing) ||
			       (CheckOuter &&
				       CursorPos.y <= CharY - pCursor->m_AlignedFontSize);
		};
		const auto &&CheckSelectionStart = [&](bool CheckOuter, vec2 CursorPos, int &SelectionChar, bool &SelectionUsedCase, float LastCharX, float LastCharWidth, float CharX, float CharWidth, float CharY) {
			if(!SelectionStarted && !SelectionUsedCase &&
				CheckInsideChar(CheckOuter, CursorPos, LastCharX, LastCharWidth, CharX, CharWidth, CharY))
			{
				SelectionChar = TextOffset();
				SelectionStarted = !SelectionStarted;
				SelectionUsedCase = true;
			}
		};
		const auto &&CheckOutsideChar = [&](bool CheckOuter, vec2 CursorPos, float CharX, float CharWidth, float CharY) -> bool {
			return CheckChar(CursorPos, CharX, CharWidth, CharY) ||
			       (CheckOuter &&
				       CursorPos.y >= CharY + pCursor->m_AlignedLineSpacing);
		};
		const auto &&CheckSelectionEnd = [&](bool CheckOuter, vec2 CursorPos, int &SelectionChar, bool &SelectionUsedCase, float CharX, float CharWidth, float CharY) {
			if(SelectionStarted && !SelectionUsedCase &&
				CheckOutsideChar(CheckOuter, CursorPos, CharX, CharWidth, CharY))
			{
				SelectionChar = TextOffset();
				SelectionStarted = !SelectionStarted;
				SelectionUsedCase = true;
			}
		};
		const auto &&CheckLineEnd = [&](vec2 CursorPos, float LineEndX, float LineY) -> bool {
			return CursorPos.x >= LineEndX &&
			       CursorPos.y >= LineY - pCursor->m_AlignedFontSize &&
			       CursorPos.y < LineY + pCursor->m_AlignedLineSpacing;
		};
		const auto &&CheckSelectionStartAtLineEnd = [&](vec2 CursorPos, int &SelectionChar, bool &SelectionUsedCase, float LineEndX, float CharY) {
			if(!SelectionStarted && !SelectionUsedCase &&
				CheckLineEnd(CursorPos, LineEndX, CharY))
			{
				SelectionChar = TextOffset();
				SelectionStarted = !SelectionStarted;
				SelectionUsedCase = true;
			}
		};

		float LastSelX = DrawX;
		float LastSelWidth = 0;
		float LastCharX = DrawX;
		float LastCharWidth = 0;

		IGraphics::CQuadItem aCursorQuads[2];
		bool HasCursor = false;

		const auto &&SetCursorQuad = [&](float CursorPosX, float CursorPosY) {
			HasCursor = true;
			aCursorQuads[0] = IGraphics::CQuadItem(CursorPosX - CursorOuterInnerDiff, CursorPosY, CursorOuterWidth, pCursor->m_AlignedFontSize);
			aCursorQuads[1] = IGraphics::CQuadItem(CursorPosX, CursorPosY + CursorOuterInnerDiff, CursorInnerWidth, pCursor->m_AlignedFontSize - CursorOuterInnerDiff * 2);
			pCursor->m_CursorRenderedPosition = vec2(CursorPosX, CursorPosY);
			pCursor->m_HasCursorRenderedPosition = true;
		};
		const auto &&CheckCursorAtCharacter = [&](float CursorPosX, float CursorPosY) {
			if(pCursor->m_CursorMode != TEXT_CURSOR_CURSOR_MODE_NONE && TextOffset() == pCursor->m_CursorCharacter)
				SetCursorQuad(CursorPosX, CursorPosY);
		};
		const auto &&CheckSelectionSetAtCharacter = [&]() {
			if(pCursor->m_CalculateSelectionMode != TEXT_CURSOR_SELECTION_MODE_SET)
				return;
			if(TextOffset() == pCursor->m_SelectionStart)
			{
				SelectionStarted = !SelectionStarted;
				SelectionStartChar = TextOffset();
				SelectionUsedPress = true;
			}
			if(TextOffset() == pCursor->m_SelectionEnd)
			{
				SelectionStarted = !SelectionStarted;
				SelectionEndChar = TextOffset();
				SelectionUsedRelease = true;
			}
		};
		int LineStartOffset = TextOffset();
		const auto &&CheckCalculatedLineEnd = [&]() {
			const float LineEndY = DrawY + pCursor->m_AlignedFontSize;
			if(pCursor->m_CursorMode == TEXT_CURSOR_CURSOR_MODE_CALCULATE && pCursor->m_CursorCharacter == -1 &&
				CheckLineEnd(pCursor->m_ReleaseMouse, LastCharX + LastCharWidth / 2.0f, LineEndY))
			{
				pCursor->m_CursorCharacter = TextOffset();
			}
			// 点在空行上，或点在行首左侧（这一行没有任何字形能命中）：落到该行行首，
			// 否则点击会完全不生效，光标停在上一处，输入就插到了别的地方。
			if(pCursor->m_CursorMode == TEXT_CURSOR_CURSOR_MODE_CALCULATE && pCursor->m_CursorCharacter == -1 &&
				CheckLineEnd(pCursor->m_ReleaseMouse, std::numeric_limits<float>::lowest(), LineEndY))
			{
				pCursor->m_CursorCharacter = LineStartOffset;
			}
			if(pCursor->m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_CALCULATE)
			{
				const float LineEndX = LastCharX + LastCharWidth / 2.0f;
				CheckSelectionStartAtLineEnd(pCursor->m_PressMouse, SelectionStartChar, SelectionUsedPress, LineEndX, LineEndY);
				CheckSelectionStartAtLineEnd(pCursor->m_ReleaseMouse, SelectionEndChar, SelectionUsedRelease, LineEndX, LineEndY);
				if(SelectionStarted && !SelectionUsedRelease && CheckLineEnd(pCursor->m_ReleaseMouse, LineEndX, LineEndY))
				{
					SelectionEndChar = TextOffset();
					SelectionStarted = !SelectionStarted;
					SelectionUsedRelease = true;
				}
				if(SelectionStarted && !SelectionUsedPress && CheckLineEnd(pCursor->m_PressMouse, LineEndX, LineEndY))
				{
					SelectionStartChar = TextOffset();
					SelectionStarted = !SelectionStarted;
					SelectionUsedPress = true;
				}
			}
		};

		// Returns true if line was started
		const auto &&StartNewLine = [&]() {
			if(pCursor->m_MaxLines > 0 && LineCount >= pCursor->m_MaxLines)
				return false;

			DrawX = pCursor->m_StartX;
			DrawY += pCursor->m_AlignedFontSize + pCursor->m_AlignedLineSpacing;
			if((RenderFlags & TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT) == 0)
			{
				DrawX = SafePixelAlign(DrawX, FakeToScreen.x, ScreenX0);
				DrawY = SafePixelAlign(DrawY, FakeToScreen.y, ScreenY0);
			}
			LastSelX = DrawX;
			LastSelWidth = 0;
			LastCharX = DrawX;
			LastCharWidth = 0;
			++LineCount;
			ByteOffset = pCursor->m_CharCount;
			LineStartOffset = TextOffset();
			return true;
		};

		if(pCursor->m_CalculateSelectionMode != TEXT_CURSOR_SELECTION_MODE_NONE || pCursor->m_CursorMode != TEXT_CURSOR_CURSOR_MODE_NONE)
		{
			// if in calculate mode, also calculate the cursor
			if(pCursor->m_CursorMode == TEXT_CURSOR_CURSOR_MODE_CALCULATE)
				pCursor->m_CursorCharacter = -1;
		}

		const SGlyph *pLastGlyph = nullptr;
		bool GotNewLineLast = false;

		int ColorOption = 0;
		// QmClient：逐字符顶点偏移的游标，按字符顺序消费 m_vCharOffsets。
		int OffsetOption = 0;

		const bool Wrap = pCursor->m_LineWidth > 0.0f && !(pCursor->m_Flags & (TEXTFLAG_STOP_AT_END | TEXTFLAG_ELLIPSIS_AT_END));
		const bool Interactive = pCursor->m_CursorMode != TEXT_CURSOR_CURSOR_MODE_NONE ||
					 pCursor->m_CalculateSelectionMode != TEXT_CURSOR_SELECTION_MODE_NONE;
		// 不创建顶点且不需要选区的度量只推进游标。有色段时保留旧入口推进色段的副作用。
		const bool MetricsOnly = !IsRendered && !Interactive && pCursor->m_vColorSplits.empty() && !pCursor->m_CalculateVisualBoundingBox;
		const auto AdvanceGlyph = [&](const SGlyphPlacement &Placement) {
			pCursor->m_MaxCharacterHeight = std::max(pCursor->m_MaxCharacterHeight, Placement.m_Height + Placement.m_BearingY);
			DrawX += Placement.m_PenStep;
			++pCursor->m_GlyphCount;
			pCursor->m_LongestLineWidth = std::max(pCursor->m_LongestLineWidth, DrawX - pCursor->m_StartX);
		};
		SGlyphRunAccess Run;
		if(!Wrap && !Existing)
			Run.Begin(*this, *pCursor, Text, RenderFlags, ActualSize, IsRendered);
		// 追加时容器与当前字体标志可能不同，采样回调也可能重入文字系统。
		const bool ReuseWordGlyphs = !Existing && !pCursor->m_pfnColorSampler;
		CTextWordBuffer<SGlyph> Word;
		std::optional<CTextCursor> WordCursor;
		if(Wrap)
			WordCursor.emplace(QmTextWordMeasureCursor(*pCursor, DrawX, DrawY));
		while(pCurrent < pEnd)
		{
			bool NewLine = false;
			const char *pBatchEnd = pEnd;
			if(Wrap)
			{
				int Wlen = Word.Begin(pCurrent, pEnd);
				auto &Probe = *WordCursor;
				Probe.m_X = DrawX;
				Probe.m_GlyphCount = pCursor->m_GlyphCount;
				Probe.m_CharCount = pCursor->m_CharCount;
				Probe.m_LineWidth = -1.0f;
				MeasureWord(Probe, Word, pCurrent, Wlen, View, ActualSize, ReuseWordGlyphs);

				if(Probe.m_X - DrawX > pCursor->m_LineWidth)
				{
					// word can't be fitted in one line, cut it
					Probe.m_X = DrawX;
					Probe.m_GlyphCount = 0;
					Probe.m_CharCount = 0;
					Probe.m_LineWidth = pCursor->m_LineWidth;
					MeasureWord(Probe, Word, pCurrent, Wlen, View, ActualSize, ReuseWordGlyphs);
					Wlen = str_utf8_rewind(pCurrent, Probe.m_CharCount); // rewind once to skip the last character that did not fit
					NewLine = true;

					if(Probe.m_GlyphCount <= 3 && !GotNewLineLast) // if we can't place 3 chars of the word on this line, take the next
						Wlen = 0;
				}
				else if(Probe.m_X - pCursor->m_StartX > pCursor->m_LineWidth && !GotNewLineLast)
				{
					NewLine = true;
					Wlen = 0;
				}

				pBatchEnd = pCurrent + Wlen;
			}

			size_t WordIndex = 0;
			bool EllipsisPending = false;

			while(pCurrent < pBatchEnd || EllipsisPending)
			{
				const int PrevCharCount = pCursor->m_CharCount;
				ByteOffset = PrevCharCount;
				const bool IsEllipsis = std::exchange(EllipsisPending, false);
				// 省略号替换当前字，不占原文的下一格。
				const auto *pSaved = IsEllipsis ? nullptr : Run.Next();
				const SGlyph *pMeasured = nullptr;
				int Character;
				if(pSaved)
				{
					Character = pSaved->m_Character;
					pCurrent = pText + pSaved->m_End;
					pCursor->m_CharCount = pSaved->m_End;
				}
				else if(IsEllipsis)
				{
					Character = 0x2026;
					pCurrent = pEnd;
				}
				else if(Wrap)
				{
					const auto Token = Word.Next(WordIndex++, pCurrent, pEnd);
					Character = Token.m_Character;
					pCursor->m_CharCount += Token.m_Bytes;
					pMeasured = Token.m_pGlyph;
				}
				else
				{
					const char *pBegin = pCurrent;
					Character = QmTextLayoutDecodeCharacter(pCurrent, pEnd);
					pCursor->m_CharCount += pCurrent - pBegin;
				}

				const int TrackedCharacter = pCursor->m_TrackGlyphPositions && IsRendered ? TextContainer.m_TrackedCharacters++ : 0;
				if(Character == '\n')
				{
					if((pCursor->m_Flags & TEXTFLAG_DISALLOW_NEWLINE) == 0)
					{
						CheckCalculatedLineEnd();
						CheckSelectionSetAtCharacter();
						CheckCursorAtCharacter(LastSelX + LastSelWidth, DrawY);
						if(StartNewLine())
						{
							pLastGlyph = nullptr;
							continue;
						}
						else
						{
							pCurrent = pEnd;
							pCursor->m_Truncated = true;
							break;
						}
					}
					else
					{
						Character = ' ';
					}
				}

				// 只有真正出图的趟次才允许写入图集。TextWidth/布局测量走
				// MEASURED，避免切页规划把几十个冷字形同步光栅化。
				const bool RenderGlyphData = (pCursor->m_Flags & TEXTFLAG_RENDER) != 0;
				const SGlyph *pGlyph = pSaved ? pSaved->m_pGlyph : IsEllipsis ? pEllipsisGlyph :
												pMeasured;
				if(!pGlyph)
					pGlyph = m_pGlyphMap->GetGlyph(Character, ActualSize, Nameplate, RenderGlyphData);
				if(!pGlyph)
				{
					pAnimated.reset();
					Run.m_CanExtend = false;
					pCursor->m_LongestLineWidth = std::max(pCursor->m_LongestLineWidth, DrawX - pCursor->m_StartX);
				}
				else
				{
					if(Mode != ELayoutMode::MEASURE && RenderGlyphData)
						m_pGlyphMap->QmRecordGlyphUse(Character, ActualSize);
					// LayoutText 已截到首个 NUL，只有整个段落的末字采用末尾墨迹宽度。
					const auto Placement = pSaved ? pSaved->m_Placement : PlaceGlyph(*pGlyph, pLastGlyph, RenderFlags, pCursor->m_AlignedFontSize, pCursor->m_GlyphCount == 0, pCurrent == pEnd && Character != ' ');
					if(!pSaved && !IsEllipsis)
						Run.Record(pGlyph, Placement, Character, pCursor->m_CharCount);
					const float Scale = Placement.m_Scale;
					const float Advance = Placement.m_Advance;
					const float CharKerning = Placement.m_Kerning;
					const bool ApplyBearingX = Placement.m_ApplyBearingX;

					if((pCursor->m_Flags & TEXTFLAG_ELLIPSIS_AT_END) != 0 && pCursor->m_LineWidth > 0.0f && pCurrent < pBatchEnd)
					{
						if(!EllipsisGlyphResolved)
						{
							EllipsisGlyphResolved = true;
							pEllipsisGlyph = m_pGlyphMap->GetGlyph(0x2026, ActualSize, Nameplate, RenderGlyphData); // …
							if(pEllipsisGlyph == nullptr)
							{
								// no ellipsis char in font, just stop at end instead
								pCursor->m_Flags &= ~TEXTFLAG_ELLIPSIS_AT_END;
								pCursor->m_Flags |= TEXTFLAG_STOP_AT_END;
							}
						}
						if(pEllipsisGlyph != nullptr)
						{
							// 预留的是当前字之后的末字。世界文字按墨迹度量排版，排除纹理留白。
							const bool EllipsisBearing = Nameplate ? (RenderFlags & TEXT_RENDER_FLAG_NO_X_BEARING) == 0 : ApplyBearingX;
							const float EllipsisBearingX = Nameplate ? pEllipsisGlyph->m_LayoutBearingX : pEllipsisGlyph->m_OffsetX;
							float EllipsisWidth = pEllipsisGlyph->m_AdvanceX - (EllipsisBearing ? 0.0f : EllipsisBearingX);
							if(Nameplate && (RenderFlags & TEXT_RENDER_FLAG_NO_LAST_CHARACTER_ADVANCE) != 0)
								EllipsisWidth = pEllipsisGlyph->m_LayoutWidth + (EllipsisBearing ? EllipsisBearingX : 0.0f);
							else if((RenderFlags & TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH) != 0)
								EllipsisWidth = pEllipsisGlyph->m_Width;
							const float AdvanceEllipsis = EllipsisWidth * Scale * pCursor->m_AlignedFontSize;
							float CharKerningEllipsis = 0.0f;
							if((RenderFlags & TEXT_RENDER_FLAG_KERNING) != 0)
							{
								CharKerningEllipsis = m_pGlyphMap->Kerning(pGlyph, pEllipsisGlyph).x * Scale * pCursor->m_AlignedFontSize;
							}
							if(DrawX + CharKerning + Advance + CharKerningEllipsis + AdvanceEllipsis - pCursor->m_StartX > pCursor->m_LineWidth)
							{
								if(!EllipsisFitResolved)
								{
									EllipsisFitResolved = true;
									if(pCursor->m_LineWidth >= MeasureUnconstrainedWidth(pCursor->m_FontSize, Text))
										pEllipsisGlyph = nullptr;
								}
								if(pEllipsisGlyph != nullptr)
								{
									// 省略号只参与排版，被替换的字形及其后缀不计入原文字节。
									pCursor->m_CharCount = PrevCharCount;
									EllipsisPending = true;
									pCursor->m_Truncated = true;
									continue;
								}
							}
						}
					}

					if(pCursor->m_LineWidth > 0.0f &&
						(pCursor->m_Flags & TEXTFLAG_STOP_AT_END) != 0 &&
						(DrawX + CharKerning) + Advance - pCursor->m_StartX > pCursor->m_LineWidth)
					{
						// we hit the end of the line, no more to render or count
						pCurrent = pEnd;
						pCursor->m_Truncated = true;
						break;
					}

					pLastGlyph = pGlyph;
					if(MetricsOnly)
					{
						AdvanceGlyph(Placement);
						continue;
					}
					const float BearingX = Placement.m_BearingX;
					const float BearingY = Placement.m_BearingY;
					const float CharWidth = Placement.m_Width;
					const float CharHeight = Placement.m_Height;

					const float TmpY = (DrawY + pCursor->m_AlignedFontSize);
					const float CharX = (DrawX + CharKerning) + BearingX;
					const float CharY = TmpY - BearingY;
					if(pCursor->m_CalculateVisualBoundingBox && pGlyph->m_CharHeight > 0.0f)
					{
						const float FillLeftOffset = ((pGlyph->m_Width - pGlyph->m_CharWidth) * 0.5f) * Scale * pCursor->m_AlignedFontSize;
						const float CharLeft = CharX + FillLeftOffset;
						const float CharRight = CharLeft + pGlyph->m_CharWidth * Scale * pCursor->m_AlignedFontSize;
						const float FillTopOffset = ((pGlyph->m_Height - pGlyph->m_CharHeight) * 0.5f) * Scale * pCursor->m_AlignedFontSize;
						const float FillHeight = pGlyph->m_CharHeight * Scale * pCursor->m_AlignedFontSize;
						const float CharTop = CharY - CharHeight + FillTopOffset;
						const float CharBottom = CharTop + FillHeight;
						if(!pCursor->m_HasVisualBoundingBox)
						{
							pCursor->m_HasVisualBoundingBox = true;
							pCursor->m_VisualLeft = CharLeft;
							pCursor->m_VisualRight = CharRight;
							pCursor->m_VisualTop = CharTop;
							pCursor->m_VisualBottom = CharBottom;
						}
						else
						{
							pCursor->m_VisualLeft = std::min(pCursor->m_VisualLeft, CharLeft);
							pCursor->m_VisualRight = std::max(pCursor->m_VisualRight, CharRight);
							pCursor->m_VisualTop = std::min(pCursor->m_VisualTop, CharTop);
							pCursor->m_VisualBottom = std::max(pCursor->m_VisualBottom, CharBottom);
						}
					}

					// Check if we have any color split
					ColorRGBA Color = m_Color;
					// QmClient：字符内横向渐变的右边缘色，未启用渐变时与 Color 相同。
					ColorRGBA ColorEnd = m_Color;
					if(ColorOption < (int)pCursor->m_vColorSplits.size())
					{
						STextColorSplit &Split = pCursor->m_vColorSplits.at(ColorOption);
						if(PrevCharCount >= Split.m_CharIndex && (Split.m_Length == -1 || PrevCharCount < Split.m_CharIndex + Split.m_Length))
						{
							Color = Split.m_Color;
							ColorEnd = Split.m_ColorEnd;
						}
						if(Split.m_Length != -1 && PrevCharCount >= (Split.m_CharIndex + Split.m_Length - 1))
						{
							ColorOption++;
							if(ColorOption < (int)pCursor->m_vColorSplits.size())
							{ // Handle splits that are
								Split = pCursor->m_vColorSplits.at(ColorOption);
								if(PrevCharCount >= Split.m_CharIndex)
								{
									Color = Split.m_Color;
									ColorEnd = Split.m_ColorEnd;
								}
							}
						}
					}

					// QmClient：逐字符顶点变换。即使该字符不渲染也要消费游标，避免与字符错位。
					const STextCharOffset *pCharOffset = nullptr;
					// 跳过序号已经落后的条目：调用方可能为换行等不产生顶点的字符也建了条目，
					// 若不跳过，游标会永久卡住，之后所有字符的偏移恒为 0。
					while(OffsetOption < (int)pCursor->m_vCharOffsets.size() && pCursor->m_vCharOffsets.at(OffsetOption).m_CharIndex < PrevCharCount)
						++OffsetOption;
					if(OffsetOption < (int)pCursor->m_vCharOffsets.size() && pCursor->m_vCharOffsets.at(OffsetOption).m_CharIndex == PrevCharCount)
					{
						pCharOffset = &pCursor->m_vCharOffsets.at(OffsetOption);
						++OffsetOption;
					}

					// don't add text that isn't drawn, the color overwrite is used for that
					if(Color.a != 0.f && IsRendered)
					{
						STextCharQuad &TextCharQuad = TextContainer.m_StringInfo.AppendGlyph(CharWidth, CharHeight);
						if(pCursor->m_TrackLineRanges || pCursor->m_TrackGlyphPositions)
							TextContainer.m_SweepLayout.AddQuad(LineCount, TextContainer.m_StringInfo.m_vCharacterQuads.size() - 1);
						if(pCursor->m_TrackGlyphPositions)
							TextContainer.m_vGlyphPositions.push_back({TrackedCharacter, TextContainer.m_SweepLayout.LineCount() - 1});

						TextCharQuad.m_aVertices[0].m_X = CharX;
						TextCharQuad.m_aVertices[0].m_Y = CharY;
						TextCharQuad.m_aVertices[0].m_U = pGlyph->m_aUVs[0];
						TextCharQuad.m_aVertices[0].m_V = pGlyph->m_aUVs[3];
						TextCharQuad.m_aVertices[0].m_Color = TextVertexColor(Color);

						TextCharQuad.m_aVertices[1].m_X = CharX + CharWidth;
						TextCharQuad.m_aVertices[1].m_Y = CharY;
						TextCharQuad.m_aVertices[1].m_U = pGlyph->m_aUVs[2];
						TextCharQuad.m_aVertices[1].m_V = pGlyph->m_aUVs[3];
						TextCharQuad.m_aVertices[1].m_Color = TextVertexColor(ColorEnd);

						TextCharQuad.m_aVertices[2].m_X = CharX + CharWidth;
						TextCharQuad.m_aVertices[2].m_Y = CharY - CharHeight;
						TextCharQuad.m_aVertices[2].m_U = pGlyph->m_aUVs[2];
						TextCharQuad.m_aVertices[2].m_V = pGlyph->m_aUVs[1];
						TextCharQuad.m_aVertices[2].m_Color = TextCharQuad.m_aVertices[1].m_Color;

						TextCharQuad.m_aVertices[3].m_X = CharX;
						TextCharQuad.m_aVertices[3].m_Y = CharY - CharHeight;
						TextCharQuad.m_aVertices[3].m_U = pGlyph->m_aUVs[0];
						TextCharQuad.m_aVertices[3].m_V = pGlyph->m_aUVs[1];
						TextCharQuad.m_aVertices[3].m_Color = TextCharQuad.m_aVertices[0].m_Color;

						if(pAnimated && (pGlyph->m_State != SGlyph::EState::RENDERED || pGlyph->m_Chr != Character ||
									!pAnimated->Record(TextCharQuad, PrevCharCount, pCursor->m_CharCount - PrevCharCount, pCursor->m_vColorSplits.size())))
							pAnimated.reset();

						if(pCharOffset != nullptr)
						{
							// 围绕字形中心缩放；排版、选区和光标继续使用原字形尺寸。
							const vec2 Center(CharX + CharWidth * 0.5f, CharY - CharHeight * 0.5f);
							for(auto &Vertex : TextCharQuad.m_aVertices)
							{
								const vec2 Position = pCharOffset->TransformVertex(vec2(Vertex.m_X, Vertex.m_Y), Center);
								Vertex.m_X = Position.x;
								Vertex.m_Y = Position.y;
							}
						}

						if(pCursor->m_pfnColorSampler != nullptr)
						{
							TextContainer.m_HasSpatialGradient = true;
							bool First = true;
							AppendTextGradientQuads(TextCharQuad, pCursor->m_pfnColorSampler, pCursor->m_pColorSamplerContext,
								pCursor->m_ColorSamplerColumns, pCursor->m_ColorSamplerRows, GL_SColor(255, 255, 255, 255), 0.0f, false, [&]() -> STextCharQuad & {
									if(!First)
									{
										TextContainer.m_StringInfo.m_vCharacterQuads.emplace_back();
										if(pCursor->m_TrackLineRanges || pCursor->m_TrackGlyphPositions)
											TextContainer.m_SweepLayout.AddQuad(LineCount, TextContainer.m_StringInfo.m_vCharacterQuads.size() - 1);
										if(pCursor->m_TrackGlyphPositions)
											TextContainer.m_vGlyphPositions.push_back({TrackedCharacter, TextContainer.m_SweepLayout.LineCount() - 1});
									}
									First = false;
									return TextContainer.m_StringInfo.m_vCharacterQuads.back();
								});
						}
					}

					if(!Interactive)
					{
						AdvanceGlyph(Placement);
						continue;
					}

					// 推进量从排版原点算起。CharX 已包含左侧留白，从它再推进会让
					// 全角左括号后的光标越过右括号。字形伸出字符格时仍包住可见笔画。
					const float OutLineRealDiff = (pGlyph->m_Width - pGlyph->m_CharWidth) * Scale * pCursor->m_AlignedFontSize;
					const float AdvanceEnd = DrawX + CharKerning + Advance;
					const float InkEnd = CharX + CharWidth - OutLineRealDiff / 2;
					const float SelX = LastSelX + LastSelWidth;
					const float SelWidth = std::max(AdvanceEnd, InkEnd) - SelX;

					if(pCursor->m_CursorMode == TEXT_CURSOR_CURSOR_MODE_CALCULATE)
					{
						if(pCursor->m_CursorCharacter == -1 && CheckInsideChar(TextOffset() == 0, pCursor->m_ReleaseMouse, TextOffset() == 0 ? std::numeric_limits<float>::lowest() : LastCharX, LastCharWidth, CharX, CharWidth, TmpY))
						{
							pCursor->m_CursorCharacter = TextOffset();
						}
					}

					if(pCursor->m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_CALCULATE)
					{
						if(TextOffset() == 0)
						{
							CheckSelectionStart(true, pCursor->m_PressMouse, SelectionStartChar, SelectionUsedPress, std::numeric_limits<float>::lowest(), 0, CharX, CharWidth, TmpY);
							CheckSelectionStart(true, pCursor->m_ReleaseMouse, SelectionEndChar, SelectionUsedRelease, std::numeric_limits<float>::lowest(), 0, CharX, CharWidth, TmpY);
						}

						// if selection didn't start and the mouse pos is at least on 50% of the right side of the character start
						CheckSelectionStart(false, pCursor->m_PressMouse, SelectionStartChar, SelectionUsedPress, LastCharX, LastCharWidth, CharX, CharWidth, TmpY);
						CheckSelectionStart(false, pCursor->m_ReleaseMouse, SelectionEndChar, SelectionUsedRelease, LastCharX, LastCharWidth, CharX, CharWidth, TmpY);
						CheckSelectionEnd(false, pCursor->m_ReleaseMouse, SelectionEndChar, SelectionUsedRelease, CharX, CharWidth, TmpY);
						CheckSelectionEnd(false, pCursor->m_PressMouse, SelectionStartChar, SelectionUsedPress, CharX, CharWidth, TmpY);
					}
					if(pCursor->m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_SET)
					{
						CheckSelectionSetAtCharacter();
					}

					if(pCursor->m_CursorMode != TEXT_CURSOR_CURSOR_MODE_NONE)
					{
						CheckCursorAtCharacter(SelX, DrawY);
					}

					AdvanceGlyph(Placement);

					if(SelectionStarted)
					{
						if(!vSelectionQuads.empty() && SelectionQuadLine == LineCount)
						{
							vSelectionQuads.back().m_Width += SelWidth;
						}
						else
						{
							const float SelectionHeight = pCursor->m_AlignedFontSize + pCursor->m_AlignedLineSpacing;
							const float SelectionY = DrawY + (1.0f - pCursor->m_SelectionHeightFactor) * SelectionHeight;
							const float ScaledSelectionHeight = pCursor->m_SelectionHeightFactor * SelectionHeight;
							vSelectionQuads.emplace_back(SelX, SelectionY, SelWidth, ScaledSelectionHeight);
							SelectionQuadLine = LineCount;
						}
					}

					LastSelX = SelX;
					LastSelWidth = SelWidth;
					LastCharX = CharX;
					LastCharWidth = CharWidth;
				}
			}

			if(NewLine)
			{
				ByteOffset = pCursor->m_CharCount;
				if(pPrevBatchEnd == pBatchEnd)
					break;
				pPrevBatchEnd = pBatchEnd;
				// 软折行（自动换行）也要有一次行尾判定：否则点在折行右侧的空白上命中不了任何字形，
				// 光标会停在点击前的旧位置。硬换行在 '\n' 分支里已经调用过。
				CheckCalculatedLineEnd();
				if(!StartNewLine())
					break;
				GotNewLineLast = true;
			}
			else
				GotNewLineLast = false;
		}

		Run.Finish(*this, Text);

		ByteOffset = pCursor->m_CharCount;
		if(pCursor->m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_CALCULATE)
		{
			pCursor->m_SelectionStart = -1;
			pCursor->m_SelectionEnd = -1;

			if(SelectionStarted)
			{
				CheckSelectionEnd(true, pCursor->m_ReleaseMouse, SelectionEndChar, SelectionUsedRelease, std::numeric_limits<float>::max(), 0, DrawY + pCursor->m_AlignedFontSize);
				CheckSelectionEnd(true, pCursor->m_PressMouse, SelectionStartChar, SelectionUsedPress, std::numeric_limits<float>::max(), 0, DrawY + pCursor->m_AlignedFontSize);
			}
		}
		else if(pCursor->m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_SET)
		{
			CheckSelectionSetAtCharacter();
		}

		if(pCursor->m_CursorMode != TEXT_CURSOR_CURSOR_MODE_NONE)
		{
			if(pCursor->m_CursorMode == TEXT_CURSOR_CURSOR_MODE_CALCULATE && pCursor->m_CursorCharacter == -1 && CheckOutsideChar(true, pCursor->m_ReleaseMouse, std::numeric_limits<float>::max(), 0, DrawY + pCursor->m_AlignedFontSize))
			{
				pCursor->m_CursorCharacter = TextOffset();
			}
			// 最后一行没有结尾换行：点在它的行首左侧时同样落到行首（下方空白仍按上面的全文末尾处理）。
			if(pCursor->m_CursorMode == TEXT_CURSOR_CURSOR_MODE_CALCULATE && pCursor->m_CursorCharacter == -1 &&
				CheckLineEnd(pCursor->m_ReleaseMouse, std::numeric_limits<float>::lowest(), DrawY + pCursor->m_AlignedFontSize))
			{
				pCursor->m_CursorCharacter = LineStartOffset;
			}

			CheckCursorAtCharacter(LastSelX + LastSelWidth, DrawY);
		}

		const bool HasSelection = !vSelectionQuads.empty() && SelectionUsedPress && SelectionUsedRelease;
		const bool HasRenderedCursor = HasCursor && pCursor->m_RenderCursor;
		const bool HasRenderedSelection = HasSelection && pCursor->m_RenderSelection;
		if((HasRenderedSelection || HasRenderedCursor) && IsRendered)
		{
			Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
			if(TextContainer.m_StringInfo.m_SelectionQuadContainerIndex == -1)
				TextContainer.m_StringInfo.m_SelectionQuadContainerIndex = Graphics()->CreateQuadContainer(false);
			else
				Graphics()->QuadContainerReset(TextContainer.m_StringInfo.m_SelectionQuadContainerIndex);
			if(HasRenderedCursor)
				Graphics()->QuadContainerAddQuads(TextContainer.m_StringInfo.m_SelectionQuadContainerIndex, aCursorQuads, std::size(aCursorQuads));
			if(HasRenderedSelection)
				Graphics()->QuadContainerAddQuads(TextContainer.m_StringInfo.m_SelectionQuadContainerIndex, vSelectionQuads.data(), vSelectionQuads.size());
			Graphics()->QuadContainerUpload(TextContainer.m_StringInfo.m_SelectionQuadContainerIndex);

			TextContainer.m_HasCursor = HasRenderedCursor;
			TextContainer.m_HasSelection = HasRenderedSelection;
			TextContainer.m_ForceCursorRendering = pCursor->m_ForceCursorRendering;
		}
		else if(IsRendered && (pCursor->m_CalculateSelectionMode != TEXT_CURSOR_SELECTION_MODE_NONE || pCursor->m_CursorMode != TEXT_CURSOR_CURSOR_MODE_NONE))
		{
			ClearTextOverlays(TextContainer);
		}

		if(HasSelection)
		{
			pCursor->m_SelectionStart = SelectionStartChar;
			pCursor->m_SelectionEnd = SelectionEndChar;
			if(!pCursor->m_RenderSelection)
				pCursor->m_vSelectionQuads = std::move(vSelectionQuads);
		}
		else
		{
			pCursor->m_SelectionStart = -1;
			pCursor->m_SelectionEnd = -1;
		}

		// even if no text is drawn the cursor position will be adjusted
		pCursor->m_X = DrawX;
		pCursor->m_Y = DrawY;
		pCursor->m_LineCount = LineCount;

		TextContainer.m_BoundingBox = pCursor->BoundingBox();
		// 替代字形和暂时失败的字距不能固化到后续动画帧。
		if(pAnimated && pAnimated->m_Key.m_AtlasRevision == GlyphAtlasRevision() && pAnimated->m_UnsettledBefore == m_pGlyphMap->UnsettledMeasurements() &&
			pAnimated->m_Count == pCursor->m_vColorSplits.size() && pCursor->m_GlyphCount == static_cast<int>(pAnimated->m_Count))
		{
			pAnimated->m_Output.Store(*pCursor, ColorOption);
			pAnimated->m_Length = Text.size();
			TextContainer.m_pAnimatedLayout = std::move(pAnimated);
		}
		if(pCacheOutput)
			pCacheOutput->Store(*pCursor, ColorOption);
	}

	bool CreateOrAppendTextContainer(STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) override
	{
		if(TextContainerIndex.Valid())
		{
			AppendTextContainer(TextContainerIndex, pCursor, pText, Length);
			return true;
		}
		else
		{
			return CreateTextContainer(TextContainerIndex, pCursor, pText, Length);
		}
	}

	// just deletes and creates text container
	void RecreateTextContainer(STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) override
	{
		DeleteTextContainer(TextContainerIndex);
		CreateTextContainer(TextContainerIndex, pCursor, pText, Length);
	}

	void ClearTextOverlays(STextContainer &Container)
	{
		if(Container.m_StringInfo.m_SelectionQuadContainerIndex != -1)
			Graphics()->DeleteQuadContainer(Container.m_StringInfo.m_SelectionQuadContainerIndex);
		Container.m_HasCursor = Container.m_HasSelection = Container.m_ForceCursorRendering = false;
	}

	void RecreateTextContainerSoft(STextContainerIndex &TextContainerIndex, CTextCursor *pCursor, const char *pText, int Length = -1) override
	{
		if(!TextContainerIndex.Valid())
		{
			RecreateTextContainer(TextContainerIndex, pCursor, pText, Length);
			return;
		}
		STextContainer &TextContainer = GetTextContainer(TextContainerIndex);
		// 替换正文时旧选区不能跟到新内容上。仍需选区的情况由排版完成后原地更新。
		if((pCursor->m_Flags & TEXTFLAG_RENDER) == 0 ||
			(pCursor->m_CalculateSelectionMode == TEXT_CURSOR_SELECTION_MODE_NONE && pCursor->m_CursorMode == TEXT_CURSOR_CURSOR_MODE_NONE))
			ClearTextOverlays(TextContainer);
		TextContainer.m_aDebugText[0] = 0;
		TextContainer.m_SweepLayout.Clear();
		TextContainer.m_vGlyphPositions.clear();
		TextContainer.m_TrackedCharacters = 0;
		TextContainer.m_HasSpatialGradient = false;
		AppendTextContainerImpl(TextContainer, pCursor, LayoutText(pText, Length), LayoutViewport(), ELayoutMode::REPLACE);
	}

	void DeleteTextContainer(STextContainerIndex &TextContainerIndex) override
	{
		if(TextContainerIndex.m_Index < 0)
			return;
		if(!TextContainerIndex.m_UseCount || !TextContainerIndex.m_UseCount->m_Alive)
		{
			TextContainerIndex.Reset();
			return;
		}

		STextContainer &TextContainer = GetTextContainer(TextContainerIndex);
		DeleteTextContainerResources(TextContainer);
		FreeTextContainer(TextContainerIndex);
	}

	void ReleaseTemporaryTextContainer(STextContainerIndex &TextContainerIndex) noexcept override
	{
		QueueTextContainerDeletion(TextContainerIndex);
		TextContainerIndex.Reset();
	}

	bool UploadTextContainer(STextContainerIndex TextContainerIndex) override
	{
		if(!TextContainerIndex.Valid())
			return false;
		STextContainer &TextContainer = GetTextContainer(TextContainerIndex);
		if(!Graphics()->IsTextBufferingEnabled() || TextContainer.m_StringInfo.m_vCharacterQuads.empty())
			return true;
		// 掠光离开文字或量化后的颜色未变时，继续使用已上传的同一网格。
		if(TextContainer.m_pAnimatedLayout && !TextContainer.m_StringInfo.NeedsUpload())
			return true;
		// 重建设备期间先保留当前布局。图集恢复后首次绘制才分配几何。
		if(!m_pGlyphMap->TexturesReady())
			return true;
		const bool PerfEnabled = QmPerfEnabled();
		const auto UploadStart = PerfEnabled ? time_get_nanoseconds() : 0ns;
		if(!TextContainer.m_StringInfo.Upload(*Graphics(), m_DefaultTextContainerInfo, m_aTextUploadScratch, TextContainer.m_SingleTimeUse))
			return false;
		if(PerfEnabled)
		{
			++m_QmPerfTextContainerUploads;
			m_QmPerfTextContainerUploadMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - UploadStart).count();
		}
		return true;
	}

	void RenderTextContainer(STextContainerIndex TextContainerIndex, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor) override
	{
		if(!TextContainerIndex.Valid() || !m_pGlyphMap->TexturesReady())
			return;
		auto &TextContainer = GetTextContainer(TextContainerIndex);
		const bool Buffered = Graphics()->IsTextBufferingEnabled();
		if(Buffered && !Graphics()->HudCapture() && TextContainer.m_StringInfo.Outside(Graphics()->GetScreen()))
		{
			Graphics()->TextureClear();
			return;
		}
		DrawTextContainer(TextContainerIndex, TextContainer, TextColor, TextOutlineColor, Buffered);
	}

	void DrawTextContainer(const STextContainerIndex &TextContainerIndex, STextContainer &TextContainer, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor, bool Buffered)
	{
		// 确认可见后合并提交积累的字形，不让离屏文字触发图集同步。
		if(!m_pGlyphMap->FlushPendingGlyphUploads())
			return;
		if(!TextContainer.m_StringInfo.m_vCharacterQuads.empty())
		{
			if(Buffered)
			{
				auto &Info = TextContainer.m_StringInfo;
				if(Graphics()->MeasuringHud() && (TextColor.a > 0.0f || TextOutlineColor.a > 0.0f))
					IncludeHudText(Info.m_vCharacterQuads);
				Graphics()->TextureClear();
				const auto Fill = m_pGlyphMap->Texture(CGlyphMap::FONT_TEXTURE_FILL);
				const auto Outline = m_pGlyphMap->Texture(CGlyphMap::FONT_TEXTURE_OUTLINE);
				const int Dimension = m_pGlyphMap->TextureDimension();
				const bool TryStream = TextContainer.m_SingleTimeUse || std::exchange(TextContainer.m_StreamFirstDraw, false);
				Info.RenderBuffered(*Graphics(), TryStream, Dimension, Fill, Outline, TextColor, TextOutlineColor, [&] {
					UploadTextContainer(TextContainerIndex);
				});
			}
			else if(TextContainer.m_HasSpatialGradient)
			{
				// 无文字缓冲后端也保留每个顶点的颜色，避免中心和纵向渐变退化为色块。
				const float UVScale = 1.0f / m_pGlyphMap->TextureDimension();
				const auto DrawPass = [&](size_t TextureIndex, const ColorRGBA &Tint) {
					if(Tint.a <= 0.0f)
						return;
					Graphics()->TextureSet(m_pGlyphMap->Texture(TextureIndex));
					Graphics()->QuadsBegin();
					for(const auto &Quad : TextContainer.m_StringInfo.m_vCharacterQuads)
					{
						const auto &aVertices = Quad.m_aVertices;
						const int aCorners[] = {0, 1, 3, 2};
						IGraphics::CColorVertex aColors[4];
						for(int i = 0; i < 4; ++i)
						{
							const auto &Color = aVertices[aCorners[i]].m_Color;
							aColors[i] = {i, ColorRGBA(Color.r / 255.0f * Tint.r, Color.g / 255.0f * Tint.g, Color.b / 255.0f * Tint.b, Color.a / 255.0f * Tint.a)};
						}
						Graphics()->SetColorVertex(aColors, std::size(aColors));
						Graphics()->QuadsSetSubsetFree(aVertices[0].m_U * UVScale, aVertices[0].m_V * UVScale, aVertices[1].m_U * UVScale, aVertices[1].m_V * UVScale,
							aVertices[3].m_U * UVScale, aVertices[3].m_V * UVScale, aVertices[2].m_U * UVScale, aVertices[2].m_V * UVScale);
						const IGraphics::CFreeformItem Item(vec2(aVertices[0].m_X, aVertices[0].m_Y), vec2(aVertices[1].m_X, aVertices[1].m_Y),
							vec2(aVertices[3].m_X, aVertices[3].m_Y), vec2(aVertices[2].m_X, aVertices[2].m_Y));
						Graphics()->QuadsDrawFreeform(&Item, 1);
					}
					Graphics()->QuadsEnd();
				};
				Graphics()->FlushVertices();
				DrawPass(CGlyphMap::FONT_TEXTURE_OUTLINE, TextOutlineColor);
				DrawPass(CGlyphMap::FONT_TEXTURE_FILL, TextColor);
				Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
			}
			else
			{
				const float UVScale = 1.0f / m_pGlyphMap->TextureDimension();
				const bool RetainVertices = GraphicsCanRetainTextQuads(TextContainer.m_StringInfo.m_vCharacterQuads.size());
				const auto DrawPass = [&](size_t TextureIndex, const ColorRGBA &Tint, bool KeepVertices, bool Fill) {
					Graphics()->TextureSet(m_pGlyphMap->Texture(TextureIndex));
					Graphics()->QuadsBegin();
					for(const STextCharQuad &Quad : TextContainer.m_StringInfo.m_vCharacterQuads)
					{
						const auto &Vertex = Quad.m_aVertices[0];
						if(Fill)
						{
							// 重画填充时保留旧重着色路径的字节截断，避免边界颜色跳变。
							Graphics()->SetColor(static_cast<unsigned char>(Vertex.m_Color.r * Tint.r) / 255.0f,
								static_cast<unsigned char>(Vertex.m_Color.g * Tint.g) / 255.0f,
								static_cast<unsigned char>(Vertex.m_Color.b * Tint.b) / 255.0f,
								static_cast<unsigned char>(Vertex.m_Color.a * Tint.a) / 255.0f);
						}
						else
							Graphics()->SetColor(Vertex.m_Color.r / 255.0f * Tint.r, Vertex.m_Color.g / 255.0f * Tint.g, Vertex.m_Color.b / 255.0f * Tint.b, Vertex.m_Color.a / 255.0f * Tint.a);
						Graphics()->QuadsSetSubset(Vertex.m_U * UVScale, Vertex.m_V * UVScale, Quad.m_aVertices[2].m_U * UVScale, Quad.m_aVertices[2].m_V * UVScale);
						IGraphics::CQuadItem Item(Vertex.m_X, Vertex.m_Y, Quad.m_aVertices[1].m_X - Vertex.m_X, Quad.m_aVertices[2].m_Y - Vertex.m_Y);
						Graphics()->QuadsDrawTL(&Item, 1);
					}
					if(KeepVertices)
						Graphics()->QuadsEndKeepVertices();
					else
						Graphics()->QuadsEnd();
				};
				Graphics()->FlushVertices();
				DrawPass(CGlyphMap::FONT_TEXTURE_OUTLINE, TextOutlineColor, RetainVertices && TextColor.a != 0, false);
				if(TextColor.a != 0)
				{
					if(RetainVertices)
					{
						Graphics()->TextureSet(m_pGlyphMap->Texture(CGlyphMap::FONT_TEXTURE_FILL));
						size_t TextCharQuadIndex = 0;
						for(const STextCharQuad &Quad : TextContainer.m_StringInfo.m_vCharacterQuads)
						{
							const auto &Color = Quad.m_aVertices[0].m_Color;
							Graphics()->ChangeColorOfQuadVertices(TextCharQuadIndex++,
								static_cast<unsigned char>(Color.r * TextColor.r), static_cast<unsigned char>(Color.g * TextColor.g),
								static_cast<unsigned char>(Color.b * TextColor.b), static_cast<unsigned char>(Color.a * TextColor.a));
						}
						Graphics()->QuadsDrawCurrentVertices(false);
					}
					else
						DrawPass(CGlyphMap::FONT_TEXTURE_FILL, TextColor, false, true);
				}

				// reset
				Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
			}
		}

		if(TextContainer.m_StringInfo.m_SelectionQuadContainerIndex != -1)
		{
			if(TextContainer.m_HasSelection)
			{
				Graphics()->TextureClear();
				Graphics()->SetColor(m_SelectionColor);
				Graphics()->RenderQuadContainerEx(TextContainer.m_StringInfo.m_SelectionQuadContainerIndex, TextContainer.m_HasCursor ? 2 : 0, -1, 0, 0);
				Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
			}

			if(TextContainer.m_HasCursor)
			{
				const auto CurTime = time_get_nanoseconds();
				const bool RenderCursor = TextContainer.m_ForceCursorRendering || (CurTime - m_CursorRenderTime) > 500ms;
				Graphics()->TextureClear();
				if(RenderCursor)
				{
					Graphics()->SetColor(TextOutlineColor);
					Graphics()->RenderQuadContainerEx(TextContainer.m_StringInfo.m_SelectionQuadContainerIndex, 0, 1, 0, 0);
					Graphics()->SetColor(TextColor);
					Graphics()->RenderQuadContainerEx(TextContainer.m_StringInfo.m_SelectionQuadContainerIndex, 1, 1, 0, 0);
				}
				if(TextContainer.m_ForceCursorRendering)
					m_CursorRenderTime = CurTime - 501ms;
				else if((CurTime - m_CursorRenderTime) > 1s)
					m_CursorRenderTime = time_get_nanoseconds();
				Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
			}
		}
	}

	void RenderTextLayers(STextContainerIndex Index, std::span<const IGraphics::STextOutlineLayer> Layers, const IGraphics::STextBody &Body) override
	{
		IGraphics::STextOutlineLayer aScratch[IGraphics::MAX_TEXT_OUTLINES];
		DrawTextLayers(Index, Layers, Body, aScratch);
	}

	void RenderTextLayersInPlace(STextContainerIndex Index, std::span<IGraphics::STextOutlineLayer> Layers, const IGraphics::STextBody &Body) override
	{
		DrawTextLayers(Index, Layers, Body, Layers);
	}

	void DrawTextLayers(const STextContainerIndex &Index, std::span<const IGraphics::STextOutlineLayer> Layers, const IGraphics::STextBody &Body, std::span<IGraphics::STextOutlineLayer> Scratch)
	{
		if(!Index.Valid())
			return;
		auto &Container = GetTextContainer(Index);
		auto &Info = Container.m_StringInfo;
		// 选区、光标、HUD 测量需要每层独立的副作用，仍由逐层入口处理。
		if(Layers.size() < 2 || Layers.size() > IGraphics::MAX_TEXT_OUTLINES || Info.m_SelectionQuadContainerIndex != -1 ||
			Graphics()->HudCapture() || Info.m_vCharacterQuads.empty() || !m_pGlyphMap->TexturesReady() || !Graphics()->IsTextBufferingEnabled())
		{
			ITextRender::RenderTextLayers(Index, Layers, Body);
			return;
		}

		const auto Screen = Graphics()->GetScreen();
		auto AlignedBody = Body;
		auto Draw = Layers;
		Scratch = Scratch.first(Layers.size());
		const auto PrepareScratch = [&] {
			if(Draw.data() != Scratch.data())
				std::copy(Draw.begin(), Draw.end(), Scratch.begin());
			Draw = Scratch;
		};
		if(RequiresOffsetAlignment(Container))
		{
			PrepareScratch();
			const vec2 Scale = TextPixelScale(Screen.Size(), Graphics()->ScreenSize());
			for(auto &Layer : Scratch)
				Layer.m_Offset = PixelAlignedOffset(Container, Layer.m_Offset, Screen.m_TopLeft, Scale);
			AlignedBody.m_Offset = PixelAlignedOffset(Container, Body.m_Offset, Screen.m_TopLeft, Scale);
		}

		// 每次从当前投影生成的偏移只对齐一次。设备拒绝批次时仍逐层检查上传和可见性。
		const auto Replay = [&] {
			const ColorRGBA Transparent(0.f, 0.f, 0.f, 0.f);
			for(const auto &Layer : Draw)
			{
				if(!Index.Valid())
					return;
				DrawAlignedTextContainer(Index, Container, Screen, Layer.m_Offset, Transparent, Layer.m_Color);
			}
			if(Index.Valid())
				DrawAlignedTextContainer(Index, Container, Screen, AlignedBody.m_Offset, Body.m_TextColor, Body.m_OutlineColor);
		};
		if(!Graphics()->SupportsTextOutlines())
		{
			Replay();
			return;
		}

		// 正文可见的亚像素名牌直接使用原数组。仅边缘可见时按顺序原地保留伸入画面的图层。
		const auto Offset = AlignedBody.m_Offset;
		if(Info.Outside(CScreenRect(Screen.m_TopLeft - Offset, Screen.m_BottomRight - Offset)))
		{
			PrepareScratch();
			Draw = Info.KeepVisible(Screen, Scratch);
			AlignedBody.m_TextColor.a = AlignedBody.m_OutlineColor.a = 0.f;
		}

		if(Draw.empty())
			Graphics()->TextureClear();
		else if(Draw.size() == 1)
		{
			// 仅边缘一层伸入画面时直接复用已对齐的投影，避免重放全部离屏层。
			const auto &Layer = Draw.front();
			const CScreenMappingScope ScreenMapping(*Graphics(), Screen);
			Graphics()->MapScreen(CScreenRect(Screen.m_TopLeft - Layer.m_Offset, Screen.m_BottomRight - Layer.m_Offset));
			DrawTextContainer(Index, Container, ColorRGBA(0.f, 0.f, 0.f, 0.f), Layer.m_Color, true);
		}
		else
		{
			if(!m_pGlyphMap->FlushPendingGlyphUploads() || (Info.NeedsUpload() && (!UploadTextContainer(Index) || Info.NeedsUpload())))
			{
				Replay();
				return;
			}
			Graphics()->TextureClear();
			if(!Graphics()->RenderTextLayers(Info.m_QuadBufferContainerIndex, Info.ResidentQuads(), m_pGlyphMap->TextureDimension(),
				   m_pGlyphMap->Texture(CGlyphMap::FONT_TEXTURE_FILL), m_pGlyphMap->Texture(CGlyphMap::FONT_TEXTURE_OUTLINE), Draw, AlignedBody))
			{
				Replay();
				return;
			}
			Container.m_StreamFirstDraw = false;
		}
		// 即使只有辉光可见，外部查询仍得到正文的位置。
		Container.m_BoundingBox.m_X = Offset.x;
		Container.m_BoundingBox.m_Y = Offset.y;
	}

	void RenderTextContainer(STextContainerIndex TextContainerIndex, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor, float X, float Y) override
	{
		if(!TextContainerIndex.Valid())
			return;
		STextContainer &TextContainer = GetTextContainer(TextContainerIndex);

		const auto Screen = Graphics()->GetScreen();
		const auto Offset = AlignTextContainerOffset(TextContainer, vec2(X, Y), Screen.m_TopLeft, Screen.Width(), Screen.Height());
		DrawAlignedTextContainer(TextContainerIndex, TextContainer, Screen, Offset, TextColor, TextOutlineColor);
	}

	void DrawAlignedTextContainer(const STextContainerIndex &TextContainerIndex, STextContainer &TextContainer, const CScreenRect &Screen, vec2 Offset, const ColorRGBA &TextColor, const ColorRGBA &TextOutlineColor)
	{
		TextContainer.m_BoundingBox.m_X = Offset.x;
		TextContainer.m_BoundingBox.m_Y = Offset.y;

		const CScreenRect Local(Screen.m_TopLeft - Offset, Screen.m_BottomRight - Offset);
		if(!m_pGlyphMap->TexturesReady())
			return;
		const bool Buffered = Graphics()->IsTextBufferingEnabled();
		if(Buffered && !Graphics()->HudCapture() && TextContainer.m_StringInfo.Outside(Local))
		{
			Graphics()->TextureClear();
			return;
		}
		const CScreenMappingScope ScreenMapping(*Graphics(), Screen);
		Graphics()->MapScreen(Local);
		DrawTextContainer(TextContainerIndex, TextContainer, TextColor, TextOutlineColor, Buffered);
	}

	static size_t FindTextContainerCharacter(const STextContainer &Container, float Progress, vec2 &Position)
	{
		const auto &vGlyphs = Container.m_vGlyphPositions;
		const auto It = std::lower_bound(vGlyphs.begin(), vGlyphs.end(), std::floor(Progress),
			[](const STextContainerGlyph &Glyph, float Character) { return Glyph.m_Character < Character; });
		const size_t Index = It == vGlyphs.end() ? vGlyphs.size() - 1 : It - vGlyphs.begin();
		const auto &aVertices = Container.m_StringInfo.m_vCharacterQuads[Index].m_aVertices;
		const float Fraction = std::clamp(Progress - vGlyphs[Index].m_Character, 0.0f, 1.0f);
		Position = vec2(mix(aVertices[0].m_X, aVertices[1].m_X, Fraction),
			(aVertices[0].m_Y + aVertices[2].m_Y) * 0.5f);
		return Index;
	}

	bool GetTextContainerCharacterPosition(STextContainerIndex Index, float CharacterProgress, vec2 &Position) override
	{
		if(!Index.Valid() || !std::isfinite(CharacterProgress))
			return false;
		const auto &Container = GetTextContainer(Index);
		if(Container.m_vGlyphPositions.empty())
			return false;
		FindTextContainerCharacter(Container, CharacterProgress, Position);
		Position -= vec2(Container.m_AlignedStartX, Container.m_AlignedStartY);
		return true;
	}

	void RenderTextContainerSweep(STextContainerIndex TextContainerIndex, const STextSweepParams &Params, float X, float Y) override
	{
		if(!TextContainerIndex.Valid() || !m_pGlyphMap->TexturesReady() || Params.m_Color.a <= 0.0f ||
			!std::isfinite(Params.m_Progress) || Params.m_Progress < 0.0f || Params.m_Progress > 1.0f ||
			!std::isfinite(Params.m_HalfWidth) || Params.m_HalfWidth <= 0.0f || !std::isfinite(Params.m_Slant))
			return;
		STextContainer &TextContainer = GetTextContainer(TextContainerIndex);
		const auto &vSourceQuads = TextContainer.m_StringInfo.m_vCharacterQuads;
		vec2 Frontier;
		const bool TrackFrontier = Params.m_CharacterProgress >= 0.0f && std::isfinite(Params.m_CharacterProgress) && !TextContainer.m_vGlyphPositions.empty();
		const int Line = TrackFrontier ? TextContainer.m_vGlyphPositions[FindTextContainerCharacter(TextContainer, Params.m_CharacterProgress, Frontier)].m_Line : Params.m_Line;
		STextSweepBand Band{0.0f, Params.m_HalfWidth, Params.m_Slant};
		if(TrackFrontier)
			Band.m_Center = Band.Project(Frontier) - Band.m_HalfWidth * 0.5f;
		const auto Range = TextContainer.m_SweepLayout.Visible(Line, Band, TrackFrontier ? std::nullopt : std::optional<float>(Params.m_Progress),
			[&](size_t QuadIndex, STextSweepBounds &Bounds) {
				for(const auto &Vertex : vSourceQuads[QuadIndex].m_aVertices)
					Bounds.Include(Band.Project(vec2(Vertex.m_X, Vertex.m_Y)));
			});
		if(Range.m_Begin == Range.m_End)
			return;
		// 一次只绘制当前行；工作网格复用容量，只上传光带命中的字形片段。
		const auto View = TextEffectView(TextContainer, X, Y);
		auto Batch = BeginTextEffect(View, Params.m_Color);
		const bool IndexedQuads = Graphics()->IsTextBufferingEnabled();
		for(size_t QuadIndex = Range.m_Begin; QuadIndex < Range.m_End; ++QuadIndex)
		{
			if(TrackFrontier && TextContainer.m_vGlyphPositions[QuadIndex].m_Character >= Params.m_CharacterProgress)
				break;
			const auto &Quad = vSourceQuads[QuadIndex];
			if(View.m_Viewport.OutsideQuad(Quad))
				continue;
			std::array<STextSweepVertex, 4> aVertices;
			for(size_t i = 0; i < aVertices.size(); ++i)
			{
				const auto &Vertex = Quad.m_aVertices[i];
				aVertices[i] = {vec2(Vertex.m_X, Vertex.m_Y), vec2(Vertex.m_U, Vertex.m_V), Vertex.m_Color.a / 255.0f};
			}
			TextSweepClipQuad(aVertices, Band, [&](const auto &aClipped) {
				auto &Output = Batch.Append();
				for(size_t i = 0; i < aClipped.size(); ++i)
				{
					auto &Vertex = Output.m_aVertices[i];
					Vertex.m_X = aClipped[i].m_Position.x;
					Vertex.m_Y = aClipped[i].m_Position.y;
					Vertex.m_U = aClipped[i].m_TexCoord.x;
					Vertex.m_V = aClipped[i].m_TexCoord.y;
					Vertex.m_Color.a = static_cast<unsigned char>(std::clamp(aClipped[i].m_Alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
				} }, IndexedQuads);
		}
		Batch.Flush();
	}

	void RenderTextContainerFill(STextContainerIndex Index, CTextCursor::FColorSampler pfnSample, const void *pContext, int Columns, int Rows, const ColorRGBA &Tint, float X, float Y, const STextGlyphFill *pGlyphFill) override
	{
		if(!Index.Valid() || !m_pGlyphMap->TexturesReady() || pfnSample == nullptr || Tint.a <= 0.0f)
			return;
		const STextContainer &TextContainer = GetTextContainer(Index);
		struct SLocalSampler
		{
			CTextCursor::FColorSampler m_pfnSample;
			const void *m_pContext;
			vec2 m_Origin;
			vec2 m_GlyphScale = vec2(1.0f, 1.0f);
			float m_Character = 0.0f;
		};
		SLocalSampler Sampler{pfnSample, pContext, vec2(TextContainer.m_AlignedStartX, TextContainer.m_AlignedStartY)};
		const auto Sample = [](vec2 Position, const void *pLocalContext) {
			const auto &Local = *static_cast<const SLocalSampler *>(pLocalContext);
			return Local.m_pfnSample((Position - Local.m_Origin) * Local.m_GlyphScale + vec2(Local.m_Character, 0.0f), Local.m_pContext);
		};
		// 只重建填充网格，原容器的布局、字形 UV 与描边保持不变。
		const auto &vQuads = TextContainer.m_StringInfo.m_vCharacterQuads;
		if(pGlyphFill && TextContainer.m_vGlyphPositions.size() != vQuads.size())
			return;
		const bool Outline = pGlyphFill && pGlyphFill->m_UseOutlineTexture;
		const auto View = TextEffectView(TextContainer, X, Y);
		auto Submit = TextEffectSubmit(View, Tint, Outline);
		auto Grid = CTextGridBatch(Columns, Rows, Graphics()->TextGridVectors(), [&](STextGridView GridView) { Submit({}, GridView); });
		const size_t CellsPerGlyph = std::clamp(Columns, 1, 8) * std::clamp(Rows, 1, 8);
		const size_t ExpectedQuads = pGlyphFill && !Grid.Supported() ? std::min(vQuads.size(), CTextEffectBatch<decltype(Submit)>::MAX_QUADS) * CellsPerGlyph : 0;
		auto Batch = CTextEffectBatch(m_vTextEffectQuads, Submit, ExpectedQuads);
		for(size_t QuadIndex = 0; QuadIndex < vQuads.size(); ++QuadIndex)
		{
			const auto &Glyph = vQuads[QuadIndex];
			float Lift = 0.0f;
			if(pGlyphFill)
			{
				const int Character = TextContainer.m_vGlyphPositions[QuadIndex].m_Character;
				Sampler.m_Origin = vec2(Glyph.m_aVertices[3].m_X, Glyph.m_aVertices[3].m_Y);
				Sampler.m_GlyphScale = vec2(1.0f / std::max(0.001f, Glyph.m_aVertices[1].m_X - Sampler.m_Origin.x),
					1.0f / std::max(0.001f, Glyph.m_aVertices[1].m_Y - Sampler.m_Origin.y));
				Sampler.m_Character = static_cast<float>(Character);
				if(pGlyphFill->m_pfnLift)
					Lift = pGlyphFill->m_pfnLift(Character, pContext);
			}
			if(View.m_Viewport.SkipGrid(Glyph, Lift))
				continue;
			if(Grid.Supported())
				Grid.Append(Glyph, Sample, &Sampler, Glyph.m_aVertices[0].m_Color, Lift, pGlyphFill != nullptr);
			else
				AppendTextGradientQuads(Glyph, Sample, &Sampler, Columns, Rows, Glyph.m_aVertices[0].m_Color, Lift, pGlyphFill != nullptr,
					[&]() -> STextCharQuad & { return Batch.Append(); });
		}
		Grid.Flush();
		Batch.Flush();
	}

	int GetTextContainerRenderedLineCount(STextContainerIndex TextContainerIndex) override
	{
		return TextContainerIndex.Valid() ? GetTextContainer(TextContainerIndex).m_SweepLayout.LineCount() : 0;
	}

	STextBoundingBox GetBoundingBoxTextContainer(STextContainerIndex TextContainerIndex) override
	{
		if(!TextContainerIndex.Valid())
			return {0.0f, 0.0f, 0.0f, 0.0f};
		const STextContainer &TextContainer = GetTextContainer(TextContainerIndex);
		return TextContainer.m_BoundingBox;
	}

	void UploadEntityLayerText(const CImageInfo &TextImage, int TexSubWidth, int TexSubHeight, const char *pText, int Length, float x, float y, int FontSize) override
	{
		m_pGlyphMap->UploadEntityLayerText(TextImage, TexSubWidth, TexSubHeight, pText, Length, x, y, FontSize);
	}

	int AdjustFontSize(const char *pText, int TextLength, int MaxSize, int MaxWidth) const override
	{
		if(MaxWidth <= 0)
			return 0;
		const int WidthOfText = CalculateTextWidth(pText, TextLength, 0, 100);
		if(WidthOfText <= 0)
			return 0;

		const double FontSize = 100.0 / (static_cast<double>(WidthOfText) / MaxWidth);
		const int Limit = MaxSize > 0 ? MaxSize : std::numeric_limits<int>::max();
		return static_cast<int>(std::min(FontSize, static_cast<double>(Limit)));
	}

	float GetGlyphOffsetX(int FontSize, char TextCharacter) const override
	{
		if(m_pGlyphMap->DefaultFace() == nullptr || FontSize <= 0)
			return -1.0f;

		// char 只能承载单字节字符，不能把它的地址当作多字节 UTF-8 字符串。
		const unsigned char NextCharacter = static_cast<unsigned char>(TextCharacter);
		if(NextCharacter >= 0x80)
			return -1.0f;
		if(NextCharacter == 0)
			return 0.0f;
		const FT_Error SizeError = FT_Set_Pixel_Sizes(m_pGlyphMap->DefaultFace(), 0, FontSize);
		m_pGlyphMap->InvalidateFacePixelSizeCache();
		if(SizeError != 0)
			return -1.0f;

#if FREETYPE_MAJOR >= 2 && FREETYPE_MINOR >= 7 && (FREETYPE_MINOR > 7 || FREETYPE_PATCH >= 1)
		const FT_Int32 FTFlags = FT_LOAD_BITMAP_METRICS_ONLY | FT_LOAD_NO_BITMAP;
#else
		const FT_Int32 FTFlags = FT_LOAD_RENDER | FT_LOAD_NO_BITMAP;
#endif
		if(FT_Load_Char(m_pGlyphMap->DefaultFace(), NextCharacter, FTFlags))
		{
			log_debug("textrender", "Error loading glyph. Chr=%d", NextCharacter);
			return -1.0f;
		}

		return (float)(m_pGlyphMap->DefaultFace()->glyph->metrics.horiBearingX >> 6);
	}

	int CalculateTextWidth(const char *pText, int TextLength, int FontWidth, int FontHeight) const override
	{
		if(m_pGlyphMap->DefaultFace() == nullptr || pText == nullptr || TextLength <= 0 || FontWidth < 0 || FontHeight <= 0)
			return 0;

		CQmTextUtf8Cursor Cursor(pText, TextLength);
		int WidthOfText = 0;
		const FT_Error SizeError = FT_Set_Pixel_Sizes(m_pGlyphMap->DefaultFace(), FontWidth, FontHeight);
		m_pGlyphMap->InvalidateFacePixelSizeCache();
		if(SizeError != 0)
			return 0;
		while(true)
		{
			const int NextCharacter = Cursor.Next();
			if(NextCharacter == 0)
				break;
			if(NextCharacter > 0)
			{
#if FREETYPE_MAJOR >= 2 && FREETYPE_MINOR >= 7 && (FREETYPE_MINOR > 7 || FREETYPE_PATCH >= 1)
				const FT_Int32 FTFlags = FT_LOAD_BITMAP_METRICS_ONLY | FT_LOAD_NO_BITMAP;
#else
				const FT_Int32 FTFlags = FT_LOAD_RENDER | FT_LOAD_NO_BITMAP;
#endif
				if(FT_Load_Char(m_pGlyphMap->DefaultFace(), NextCharacter, FTFlags))
				{
					log_debug("textrender", "Error loading glyph. Chr=%d", NextCharacter);
					continue;
				}

				const FT_Pos GlyphWidth = std::max<FT_Pos>(m_pGlyphMap->DefaultFace()->glyph->metrics.width >> 6, 0);
				if(GlyphWidth >= std::numeric_limits<int>::max() - WidthOfText)
					return std::numeric_limits<int>::max();
				WidthOfText += static_cast<int>(GlyphWidth) + 1;
			}
		}

		return WidthOfText;
	}

	void OnPreWindowResize() override
	{
		ClearDrawCache();
		RetryPendingTextContainerDeletions();
		ClearTextEffectBuffers();
		for(size_t Index = 0; Index < m_TextContainers.Size(); ++Index)
		{
			auto *pTextContainer = &m_TextContainers.Get(Index);
			if(pTextContainer->m_NextPendingDeletion == -2 && pTextContainer->m_pContainerUseCount != nullptr && pTextContainer->m_pContainerUseCount.use_count() <= 1)
			{
				log_error("textrender", "Found non empty text container with index %d with %" PRIzu " quads '%s'", pTextContainer->m_StringInfo.m_QuadBufferContainerIndex, pTextContainer->m_StringInfo.m_vCharacterQuads.size(), pTextContainer->m_aDebugText);
				dbg_assert_failed("Text container was forgotten by the implementation (the index was overwritten).");
			}
		}
	}

	bool OnGraphicsResourcesReset() override
	{
		// 旧 GPU 缓冲和选区都已销毁，所有副本句柄须失效，由原 owner 重新排版。
		InvalidateTextContainers();
		ClearDrawCache();
		m_DefaultTextContainerInfo.m_VertBufferBindingIndex = -1;
		m_TextEffectBufferObject = m_TextEffectBufferContainer = -1;
		std::vector<STextCharQuad>().swap(m_vTextEffectQuads);
		if(m_pGlyphMap == nullptr)
			return false;
		m_pGlyphMap->OnGraphicsResourcesReset();
		return RestoreGraphicsResources();
	}

	bool RestoreGraphicsResources() override
	{
		if(m_pGlyphMap == nullptr)
			return false;
		if(m_pGlyphMap->TexturesReady())
			return true;
		m_NextGraphicsRestoreAttempt = time_get_nanoseconds() + 1s;
		try
		{
			return m_pGlyphMap->RestoreTextures();
		}
		catch(const std::exception &Error)
		{
			log_error("textrender", "Failed to restore text textures: %s", Error.what());
			return false;
		}
	}

	void OnWindowResize() override
	{
		bool HasNonEmptyTextContainer = false;
		for(size_t Index = 0; Index < m_TextContainers.Size(); ++Index)
		{
			auto *pTextContainer = &m_TextContainers.Get(Index);
			if(pTextContainer->m_NextPendingDeletion != -2)
				continue;
			if(pTextContainer->m_StringInfo.m_QuadBufferContainerIndex != -1)
			{
				log_error("textrender", "Found non empty text container with index %d with %" PRIzu " quads '%s'", pTextContainer->m_StringInfo.m_QuadBufferContainerIndex, pTextContainer->m_StringInfo.m_vCharacterQuads.size(), pTextContainer->m_aDebugText);
				log_error("textrender", "The text container index was in use by %d ", (int)pTextContainer->m_pContainerUseCount.use_count());
				HasNonEmptyTextContainer = true;
			}
		}

		if(!HasNonEmptyTextContainer)
			return;

		// QmClient: 上面只记录，不在这里断言。真正被遗忘的容器（use_count 归 1，说明
		// 已经没有任何所有者会归还它）就地回收，避免它的 quad 继续挂在渲染器上：
		// 遗留 quad 会被重绘成幽灵文本，而且每次窗口尺寸或 UI 缩放变化都会再次触发
		// text.cpp 的“container was forgotten”断言。回收只针对已无所有者的槽位，
		// 不会影响仍有所有者的容器。
		for(size_t Index = 0; Index < m_TextContainers.Size(); ++Index)
		{
			auto *pTextContainer = &m_TextContainers.Get(Index);
			if(pTextContainer->m_NextPendingDeletion != -2 || pTextContainer->m_pContainerUseCount == nullptr || pTextContainer->m_pContainerUseCount.use_count() > 1)
				continue;

			// 用槽位下标构造索引，保证归还的是同一个文本容器。
			STextContainerIndex OrphanIndex;
			OrphanIndex.m_Index = static_cast<int>(Index);
			OrphanIndex.m_UseCount = pTextContainer->m_pContainerUseCount;
			STextContainer &Orphan = GetTextContainer(OrphanIndex);
			DeleteTextContainerResources(Orphan);
			log_error("textrender", "Reclaimed forgotten text container '%s'", pTextContainer->m_aDebugText);
			FreeTextContainer(OrphanIndex);
		}
	}
};

IEngineTextRender *CreateEngineTextRender() { return new CTextRender; }
