#include "video_export.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/shared/protocol.h>
#include <engine/storage.h>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace
{

	int64_t VideoFileSize(const char *pPath)
	{
		IOHANDLE File = io_open(pPath, IOFLAG_READ);
		if(!File)
			return -1;
		const int64_t Size = io_length(File);
		return io_close(File) == 0 ? Size : -1;
	}
}

CVideoExportOutput::CVideoExportOutput(const char *pTarget, const char *pSuffix) :
	m_Target(pTarget), m_Temporary(m_Target + pSuffix) {}

CVideoExportOutput::~CVideoExportOutput()
{
	if(!m_OwnsTemporary)
		return;
	try
	{
		fs_remove(m_Temporary.c_str());
	}
	catch(...)
	{
		// Windows 清理路径也会分配内存。清理失败时保留临时文件。
	}
}

std::unique_ptr<CVideoExportOutput> CVideoExportOutput::PrepareRecording(IStorage &Storage, const char *pName)
{
	static constexpr char s_aSuffix[] = ".recording";
	char aTarget[IO_MAX_PATH_LENGTH];
	Storage.GetCompletePath(IStorage::TYPE_SAVE_OR_ABSOLUTE, pName, aTarget, sizeof(aTarget));
	// Storage 会截断超过缓冲区的路径。任何写入之前都须为完整后缀和 NUL 留出空间。
	if(aTarget[0] == '\0' || str_length(aTarget) + sizeof(s_aSuffix) > sizeof(aTarget))
		return nullptr;

	auto pOutput = std::make_unique<CVideoExportOutput>(aTarget, s_aSuffix);
	const std::string TemporaryName = std::string(pName) + s_aSuffix;
	IOHANDLE File = Storage.OpenFile(TemporaryName.c_str(), IOFLAG_WRITE, IStorage::TYPE_SAVE_OR_ABSOLUTE);
	if(!File)
		return nullptr;
	pOutput->Opened();
	if(io_close(File) != 0)
		return nullptr;
	return pOutput;
}

bool CVideoExportOutput::Commit(bool Replace) noexcept
{
	try
	{
		// 禁用 Windows 的先删除目标再重试兜底，替换失败必须保留旧文件。
		if(!m_OwnsTemporary || (Replace ?
						       fs_rename(m_Temporary.c_str(), m_Target.c_str(), false) :
						       fs_move_file_no_replace(m_Temporary.c_str(), m_Target.c_str())) != 0)
			return false;
	}
	catch(...)
	{
		return false;
	}
	m_OwnsTemporary = false;
	return true;
}

std::string VideoExportConfigParams(const CConfig &Config, const SVideoDisplaySnapshot &Display)
{
	char aParams[1024];
	// 像素格式与 ProRes profile 都改变产物编码参数，必须计入指纹：否则换采样格式
	// 续渲时会跳过已完成段，把两种色度采样的段拼进同一个成片。
	str_format(aParams, sizeof(aParams), "%s|%d|%d|%s|%dx%d|%d|pixfmt:%d|prores:%d|display-v2:%d,%d,%d,%d,%d,%d,%d",
		Config.m_QmVideoEncoder, Config.m_QmVideoQuality, Config.m_QmVideoGop,
		Config.m_QmVideoContainer, Config.m_QmVideoWidth, Config.m_QmVideoHeight,
		Config.m_QmVideoPixelFormat, Config.m_QmVideoProresProfile,
		Config.m_ClVideoSndEnable, Display.m_Hud, Display.m_Chat,
		Display.m_Direction, Display.m_StrongWeak, Display.m_StrongWeakScope,
		Display.m_StrongWeakSize, Display.m_RenderDemoOnly);
	return aParams;
}

// 段切分：按 SERVER_TICK_SPEED 把 [FirstTick, LastTick) 切成固定时长片段。
std::vector<CVideoExportTask::CSegment> CVideoExportTask::PlanSegments(int FirstTick, int LastTick, int SegmentSeconds)
{
	std::vector<CSegment> vSegments;
	if(LastTick <= FirstTick)
		return vSegments;

	const int64_t TicksPerSegment = SegmentSeconds <= 0 ? 0 : (int64_t)SegmentSeconds * SERVER_TICK_SPEED;
	if(TicksPerSegment <= 0 || (int64_t)LastTick - FirstTick <= TicksPerSegment)
	{
		CSegment All;
		All.m_StartTick = FirstTick;
		All.m_EndTick = LastTick;
		vSegments.push_back(All);
		return vSegments;
	}

	for(int64_t Start = FirstTick; Start < LastTick; Start += TicksPerSegment)
	{
		CSegment Segment;
		Segment.m_StartTick = (int)Start;
		Segment.m_EndTick = (int)std::min(Start + TicksPerSegment, (int64_t)LastTick);
		vSegments.push_back(Segment);
	}
	return vSegments;
}

bool CVideoExportTask::HasRange(float StartSeconds, float EndSeconds)
{
	return StartSeconds >= 0.0f || EndSeconds >= 0.0f || !std::isfinite(StartSeconds) || !std::isfinite(EndSeconds);
}

bool CVideoExportTask::ResolveRange(int &FirstTick, int &LastTick, float StartSeconds, float EndSeconds)
{
	if(LastTick <= FirstTick || !std::isfinite(StartSeconds) || !std::isfinite(EndSeconds))
		return false;
	const int64_t DemoTicks = (int64_t)LastTick - FirstTick;
	// 先按宽整数跨度钳位，再沿用秒到 tick 的浮点精度，避免整型转换溢出。
	const auto Offset = [DemoTicks](float Seconds, int64_t Default) {
		if(Seconds < 0.0f)
			return Default;
		if((double)Seconds >= (double)DemoTicks / (double)SERVER_TICK_SPEED)
			return DemoTicks;
		return (int64_t)std::min((double)(Seconds * (float)SERVER_TICK_SPEED), (double)DemoTicks);
	};
	const int64_t StartOffset = Offset(StartSeconds, 0);
	const int64_t EndOffset = Offset(EndSeconds, DemoTicks);
	if(EndOffset <= StartOffset)
		return false;
	LastTick = (int)((int64_t)FirstTick + EndOffset);
	FirstTick = (int)((int64_t)FirstTick + StartOffset);
	return true;
}

CVideoExportTask::CVideoExportTask(const char *pName, const char *pDemoPath, int FirstTick, int LastTick, int SegmentSeconds,
	int Fps, int Width, int Height, int Crf, int Preset, int WarmupTicks) :
	m_FirstTick(FirstTick),
	m_LastTick(LastTick),
	m_WarmupTicks(WarmupTicks),
	m_Fps(Fps),
	m_Width(Width),
	m_Height(Height),
	m_Crf(Crf),
	m_Preset(Preset),
	m_SegmentSeconds(SegmentSeconds)
{
	str_copy(m_aName, pName);
	str_copy(m_aDemoPath, pDemoPath);
	m_vSegments = PlanSegments(FirstTick, LastTick, SegmentSeconds);
	m_aFingerprint[0] = '\0';
}

bool CVideoExportTask::ConfigureClips(const SClipVideoExport &Request)
{
	const auto &vClips = Request.m_vClips;
	const bool Separate = Request.m_Mode == EVideoExportMode::SEPARATE_FILES;
	if(Request.m_vTargets.size() != (Separate ? vClips.size() : 1) || (Separate && vClips.empty()))
		return false;
	for(const auto &Target : Request.m_vTargets)
		if(!str_valid_filename(Target.m_Name.c_str()) || Target.m_Path.empty() || fs_is_relative_path(Target.m_Path.c_str()))
			return false;

	std::vector<CSegment> vSegments;
	std::vector<SOutput> vOutputs;
	if(vClips.empty())
		vSegments = PlanSegments(m_FirstTick, m_LastTick, m_SegmentSeconds);
	for(size_t i = 0; i < vClips.size(); ++i)
	{
		const auto &Clip = vClips[i];
		if(Clip.m_StartTick < m_FirstTick || Clip.m_EndTick > m_LastTick || Clip.m_StartTick >= Clip.m_EndTick)
			return false;

		const int FirstSegment = static_cast<int>(vSegments.size());
		const auto vParts = PlanSegments(Clip.m_StartTick, Clip.m_EndTick, m_SegmentSeconds);
		vSegments.insert(vSegments.end(), vParts.begin(), vParts.end());
		if(Separate)
			vOutputs.push_back({Request.m_vTargets[i], FirstSegment, static_cast<int>(vSegments.size())});
	}
	if(vSegments.empty())
		return false;
	if(!Separate)
		vOutputs.push_back({Request.m_vTargets.front(), 0, static_cast<int>(vSegments.size())});

	m_vSegments = std::move(vSegments);
	m_vOutputs = std::move(vOutputs);
	m_ViewIdentity = Request.m_ViewIdentity;
	return true;
}

std::string CVideoExportTask::WorkName() const
{
	return ExplicitOutputs() ? std::string(".qm-clip-export/") + m_aFingerprint : m_aName;
}

std::string CVideoExportTask::WorkPath(const std::string &LogicalPath) const
{
	if(!ExplicitOutputs())
		return LogicalPath;
	const std::string Prefix = "videos/" + WorkName();
	if(!LogicalPath.starts_with(Prefix) || LogicalPath.find_first_of("/\\:", Prefix.size()) != std::string::npos ||
		(LogicalPath != Prefix + ".progress" && !LogicalPath.starts_with(Prefix + "_p")))
		return {};
	const std::string &Target = m_vOutputs.front().m_Target.m_Path;
	const auto Separator = Target.find_last_of("/\\");
	if(Separator == std::string::npos)
		return {};
	const std::string Path = Target.substr(0, Separator + 1) + LogicalPath.substr(sizeof("videos/") - 1);
	return Path.size() < IO_MAX_PATH_LENGTH ? Path : std::string{};
}

int CVideoExportTask::ProgressPercent(int Tick) const
{
	int64_t Total = 0;
	int64_t Completed = 0;
	for(size_t i = 0; i < m_vSegments.size(); ++i)
	{
		const auto &Segment = m_vSegments[i];
		const int64_t Length = static_cast<int64_t>(Segment.m_EndTick) - Segment.m_StartTick;
		Total += Length;
		if(Segment.m_Done)
			Completed += Length;
		else if(static_cast<int>(i) == m_CurrentSegment && m_State == EState::RECORDING)
			Completed += std::clamp(static_cast<int64_t>(Tick) - Segment.m_StartTick, int64_t{0}, Length);
	}
	return Total > 0 ? static_cast<int>(Completed * 100 / Total) : 0;
}

void CVideoExportTask::ComputeFingerprint(uint64_t DemoFileSize, int64_t DemoMtime, const char *pExtraParams)
{
	char aInput[2048];
	str_format(aInput, sizeof(aInput), "%" PRIu64 "|%" PRIi64 "|%s|%d|%dx%d|%d|%d|%d|%d|%d|%d|%s",
		DemoFileSize, DemoMtime, m_aDemoPath, m_Fps, m_Width, m_Height, m_Crf, m_Preset, m_SegmentSeconds,
		m_FirstTick, m_LastTick, m_WarmupTicks, pExtraParams != nullptr ? pExtraParams : "");
	std::string Input = aInput;
	if(ExplicitOutputs())
	{
		if(!m_ViewIdentity.empty())
			Input += "|view:" + m_ViewIdentity;
		for(const auto &Segment : m_vSegments)
			Input += "|" + std::to_string(Segment.m_StartTick) + ":" + std::to_string(Segment.m_EndTick);
		for(const auto &Output : m_vOutputs)
			Input += "|" + std::to_string(Output.m_EndSegment) + ":" + std::to_string(Output.m_Target.m_Name.size()) + ":" + Output.m_Target.m_Name;
	}
	const MD5_DIGEST Digest = md5(Input.data(), Input.size());
	md5_str(Digest, m_aFingerprint, sizeof(m_aFingerprint));
}

bool CVideoExportTask::AllDone() const
{
	for(const CSegment &Segment : m_vSegments)
	{
		if(!Segment.m_Done)
			return false;
	}
	return !m_vSegments.empty();
}

int CVideoExportTask::NextPendingSegment() const
{
	for(size_t i = 0; i < m_vSegments.size(); ++i)
	{
		if(!m_vSegments[i].m_Done)
			return (int)i;
	}
	return -1;
}

void CVideoExportTask::SegmentFilename(int SegmentIndex, char *pBuffer, size_t BufferSize) const
{
	str_format(pBuffer, BufferSize, "%s_p%03d", WorkName().c_str(), SegmentIndex + 1);
}

void CVideoExportTask::FinalOutputName(char *pBuffer, size_t BufferSize) const
{
	str_copy(pBuffer, m_aName, BufferSize);
}

// 进度文件：videos/<name>.progress，一行一个 key=value 的纯文本键值对。
bool CVideoExportTask::LoadProgress(const char *pProgressPath, const SVideoExportIo *pIo)
try
{
	// 失败不能留下上一次加载的完成标记。
	for(CSegment &Segment : m_vSegments)
	{
		Segment.m_Done = false;
		Segment.m_FileSize = -1;
	}
	std::unique_ptr<void, decltype(&io_close)> pFile(io_open(pProgressPath, IOFLAG_READ), io_close);
	if(!pFile)
		return false;

	const auto pReadText = pIo ? pIo->m_pReadText : io_read_all_str;
	const std::unique_ptr<char, decltype(&std::free)> pContents(pReadText(pFile.get()), std::free);
	pFile.reset();
	if(!pContents)
		return false;

	bool VersionOk = false;
	bool FingerprintOk = false;
	bool SegmentCountOk = false;
	std::vector<bool> vDone(m_vSegments.size(), false);
	std::vector<int64_t> vSizes(m_vSegments.size(), -1);
	// 逐行扫描（\n 或 \r\n 分隔），每行格式 key=value
	char *pLine = pContents.get();
	while(pLine && *pLine)
	{
		char *pEnd = strchr(pLine, '\n');
		if(pEnd)
			*pEnd = '\0';
		if(size_t Len = strlen(pLine); Len > 0 && pLine[Len - 1] == '\r')
			pLine[Len - 1] = '\0';

		const char *pEq = str_find(pLine, "=");
		if(pEq)
		{
			char aKey[64];
			str_truncate(aKey, sizeof(aKey), pLine, pEq - pLine);
			const char *pValue = pEq + 1;
			if(str_comp(aKey, "qmexport_version") == 0)
			{
				VersionOk = str_toint(pValue) == 1;
			}
			else if(str_comp(aKey, "fingerprint") == 0)
			{
				FingerprintOk = str_length(m_aFingerprint) > 0 && str_comp(pValue, m_aFingerprint) == 0;
			}
			else if(str_comp(aKey, "segment_count") == 0)
			{
				if(str_toint(pValue) != (int)m_vSegments.size())
					return false; // 段数不一致（参数变更），整单重置
				SegmentCountOk = true;
			}
			else if(str_startswith(aKey, "segment_") && str_endswith(aKey, "_done"))
			{
				const int Index = str_toint(aKey + str_length("segment_"));
				if(Index >= 0 && Index < (int)vDone.size())
					vDone[Index] = str_toint(pValue) != 0;
			}
			else if(str_startswith(aKey, "segment_") && str_endswith(aKey, "_size"))
			{
				const int Index = str_toint(aKey + str_length("segment_"));
				const int64_t Size = str_toint64_base(pValue);
				if(Index < 0 || Index >= (int)vSizes.size() || Size <= 0)
					return false;
				vSizes[Index] = Size;
			}
		}

		pLine = pEnd ? pEnd + 1 : nullptr;
	}

	if(!VersionOk || !FingerprintOk || !SegmentCountOk)
		return false;

	for(size_t i = 0; i < m_vSegments.size(); ++i)
	{
		m_vSegments[i].m_Done = vDone[i];
		m_vSegments[i].m_FileSize = vDone[i] ? vSizes[i] : -1;
	}
	return true;
}
catch(const std::bad_alloc &)
{
	// 资源不足时沿原续渲失败处理，所有段保持待渲染。
	return false;
}

bool CVideoExportTask::CompleteSegmentFile(int SegmentIndex, const char *pPath)
{
	CSegment &Segment = m_vSegments[SegmentIndex];
	Segment.m_Done = false;
	Segment.m_FileSize = -1;
	if(!VerifySegmentFile(pPath))
		return false;
	const int64_t Size = VideoFileSize(pPath);
	if(Size <= 0)
		return false;
	Segment.m_FileSize = Size;
	Segment.m_Done = true;
	return true;
}

// 续渲恢复：进度文件里的"已完成"只是记录，段文件可能已被删除或损坏。
// 回调按段逻辑路径（"videos/<name>_pNNN"，无扩展名）返回用于 libavformat 打开的
// 绝对路径（调用方负责拼容器扩展名并锚定为绝对路径），空值表示无法定位（视为缺失）。
// 重置为待渲染后，续渲会重录该段并覆盖进度；不校验的话同名续渲永远跳过缺失段，拼接必失败。
void CVideoExportTask::RestoreMissingDoneSegments(const std::function<const char *(const char *)> &pResolvePath)
{
	int Restored = 0;
	for(size_t i = 0; i < m_vSegments.size(); ++i)
	{
		if(!m_vSegments[i].m_Done)
			continue;
		char aSegmentName[IO_MAX_PATH_LENGTH];
		SegmentFilename(i, aSegmentName, sizeof(aSegmentName));
		char aLogical[IO_MAX_PATH_LENGTH];
		str_format(aLogical, sizeof(aLogical), "videos/%s", aSegmentName);
		const char *pWholePath = pResolvePath ? pResolvePath(aLogical) : nullptr;
		const int64_t Size = pWholePath && pWholePath[0] ? VideoFileSize(pWholePath) : -1;
		if(Size <= 0 || (m_vSegments[i].m_FileSize >= 0 && Size != m_vSegments[i].m_FileSize) || !VerifySegmentFile(pWholePath))
		{
			m_vSegments[i].m_Done = false;
			m_vSegments[i].m_FileSize = -1;
			++Restored;
		}
		else
			m_vSegments[i].m_FileSize = Size; // 旧进度在下次保存时补齐文件大小
	}
	if(Restored > 0)
		log_info("video_export", "%d previously finished segment(s) missing or unreadable; re-rendering them on resume.", Restored);
}

bool CVideoExportTask::SaveProgress(const char *pProgressPath, const SVideoExportIo *pIo) const
{
	const SVideoExportIo DefaultIo;
	const SVideoExportIo &Io = pIo ? *pIo : DefaultIo;
	CVideoExportOutput Output(pProgressPath, ".tmp");
	IOHANDLE File = io_open(Output.TemporaryPath(), IOFLAG_WRITE);
	if(!File)
	{
		log_error("video_export", "Could not write progress file '%s'", pProgressPath);
		return false;
	}
	Output.Opened();
	bool Written = true;
	const auto WriteLine = [&](const char *pLine) {
		const unsigned Length = str_length(pLine);
		if(Written && Io.m_pWrite(File, pLine, Length) != Length)
			Written = false;
	};

	char aLine[256];
	str_copy(aLine, "qmexport_version=1\n");
	WriteLine(aLine);
	str_format(aLine, sizeof(aLine), "fingerprint=%s\n", m_aFingerprint);
	WriteLine(aLine);
	str_format(aLine, sizeof(aLine), "segment_count=%d\n", (int)m_vSegments.size());
	WriteLine(aLine);
	for(size_t i = 0; i < m_vSegments.size(); ++i)
	{
		str_format(aLine, sizeof(aLine), "segment_%d_done=%d\n", (int)i, m_vSegments[i].m_Done ? 1 : 0);
		WriteLine(aLine);
		if(m_vSegments[i].m_Done && m_vSegments[i].m_FileSize > 0)
		{
			str_format(aLine, sizeof(aLine), "segment_%d_size=%" PRIi64 "\n", (int)i, m_vSegments[i].m_FileSize);
			WriteLine(aLine);
		}
	}
	const bool Synced = Written && Io.m_pSync(File) == 0 && io_error(File) == 0;
	const bool Closed = Io.m_pClose(File) == 0;
	if(!Synced || !Closed)
	{
		log_error("video_export", "Could not finish progress file '%s'; previous progress kept", pProgressPath);
		return false;
	}
	return Output.Commit();
}

CVideoExportTask::EAction CVideoExportTask::UpdatePlayback(int CurrentTick)
{
	if(m_State == EState::IDLE || m_CurrentSegment < 0 || m_CurrentSegment >= (int)m_vSegments.size())
		return ACT_NONE;

	const CSegment &Segment = m_vSegments[m_CurrentSegment];
	if(m_State == EState::WARMING_UP)
	{
		if(CurrentTick >= Segment.m_StartTick)
			return ACT_START_RECORD;
	}
	else if(m_State == EState::RECORDING)
	{
		if(CurrentTick >= Segment.m_EndTick)
			return ACT_STOP_RECORD;
	}
	return ACT_NONE;
}

void CVideoExportTask::OnRecordingStopped()
{
	// 推进到下一个待渲染段；CClient 依据状态决定 seek 预热或收尾拼接。
	m_CurrentSegment = NextPendingSegment();
	if(m_CurrentSegment >= 0)
		m_State = EState::WARMING_UP;
	else
		m_State = EState::IDLE;
}

// 轻量格式检查。文件大小记录负责检测完成后的截断，不把能打开容器等同于内容完整。
bool CVideoExportTask::VerifySegmentFile(const char *pPath)
{
	AVFormatContext *pContext = nullptr;
	const int OpenResult = avformat_open_input(&pContext, pPath, nullptr, nullptr);
	if(OpenResult < 0)
		return false;
	bool HasVideo = false;
	for(size_t i = 0; i < pContext->nb_streams; ++i)
	{
		if(pContext->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
			HasVideo = true;
	}
	avformat_close_input(&pContext);
	return HasVideo;
}

// —— 流复制拼接：把参数一致的片段按顺序拷贝封装为单个输出文件。——
// 阶段一：以首个片段为基准建立输出流并写入表头；阶段二：逐段拷贝包并平移时间戳。
// 时间轴：CFR 网格步长已知时按「包序 × 步长」重建 dts（matroska 段首缺 dts 不丢包），
// pts 保留真实值；步长未知时回退「段首 dts 归零 + 全局累计偏移」。流参数不一致时失败（调用方保留独立片段）。
bool ConcatVideoFiles(const std::vector<std::string> &vInputs, const char *pOutput, const char *pFormatName, const SVideoExportIo *pIo, bool Replace)
{
	if(vInputs.empty())
		return false;

	// 写入先落到 <output>.part，成功写完 trailer 后再替换目标文件：
	// 直接 avio_open 目标会把上一次的有效成片截断，任何中途失败都会留下不可播放的残文件。
	CVideoExportOutput Output(pOutput, ".part");
	const auto CloseVideo = pIo && pIo->m_pCloseVideo ? pIo->m_pCloseVideo : avio_closep;

	AVFormatContext *pOutContext = nullptr;
	const int AllocResult = avformat_alloc_output_context2(&pOutContext, nullptr, pFormatName, Output.TemporaryPath());
	if(AllocResult < 0 || !pOutContext)
	{
		char aError[AV_ERROR_MAX_STRING_SIZE];
		av_strerror(AllocResult, aError, sizeof(aError));
		log_error("video_export", "Could not allocate concat output context: %s", aError);
		return false;
	}

	// 阶段一：用首个片段建立输出流结构
	AVStream *pOutVideo = nullptr;
	AVStream *pOutAudio = nullptr;
	{
		AVFormatContext *pFirstContext = nullptr;
		const int OpenResult = avformat_open_input(&pFirstContext, vInputs[0].c_str(), nullptr, nullptr);
		if(OpenResult < 0)
		{
			char aError[AV_ERROR_MAX_STRING_SIZE];
			av_strerror(OpenResult, aError, sizeof(aError));
			log_error("video_export", "Could not open first segment '%s': %s", vInputs[0].c_str(), aError);
			avformat_free_context(pOutContext);
			return false;
		}
		// 与 ffmpeg CLI 流复制一致：补齐流信息（旧段无 DefaultDuration 时由解码推断帧率；
		// matroska demuxer 的 dts 生成策略也依赖它）
		if(avformat_find_stream_info(pFirstContext, nullptr) < 0)
			log_warn("video_export", "Could not probe stream info of '%s'; concatenating with header metadata only", vInputs[0].c_str());

		for(size_t i = 0; i < pFirstContext->nb_streams; ++i)
		{
			const AVStream *pInStream = pFirstContext->streams[i];
			if(pInStream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !pOutVideo)
			{
				pOutVideo = avformat_new_stream(pOutContext, nullptr);
				if(!pOutVideo || avcodec_parameters_copy(pOutVideo->codecpar, pInStream->codecpar) < 0)
				{
					avformat_close_input(&pFirstContext);
					avformat_free_context(pOutContext);
					return false;
				}
				// codec_tag 必须从段继承：清零会让 mov muxer 按族默认重选标签，
				// ProRes 4444 (ap4h) 被标成 HQ (apch)，剪辑软件按标签识别档位会认错。
				// 段与成片出自同一 muxer，标签必然有效；mov 族会校验 tag 与 codec_id
				// 的对应关系，matroska 族本就忽略 codec_tag。
				pOutVideo->codecpar->codec_tag = pInStream->codecpar->codec_tag;
				pOutVideo->time_base = pInStream->time_base;
				// 帧率元数据必须显式带走：matroska muxer 的 DefaultDuration 与 ffprobe 的
				// r_frame_rate 都看这里。缺省时输出会按包时长反推——144 FPS 段在 1ms 时基下
				// 实测被读成 288/1、avg 500/3，剪辑软件据此判断帧率会出错。
				pOutVideo->avg_frame_rate = pInStream->avg_frame_rate;
				pOutVideo->r_frame_rate = pInStream->r_frame_rate;
			}
			else if(pInStream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && !pOutAudio)
			{
				pOutAudio = avformat_new_stream(pOutContext, nullptr);
				if(!pOutAudio || avcodec_parameters_copy(pOutAudio->codecpar, pInStream->codecpar) < 0)
				{
					avformat_close_input(&pFirstContext);
					avformat_free_context(pOutContext);
					return false;
				}
				pOutAudio->codecpar->codec_tag = pInStream->codecpar->codec_tag;
				pOutAudio->time_base = pInStream->time_base;
			}
		}
		avformat_close_input(&pFirstContext);

		if(!pOutVideo && !pOutAudio)
		{
			log_error("video_export", "First segment '%s' contains no streams", vInputs[0].c_str());
			avformat_free_context(pOutContext);
			return false;
		}
	}

	// 打开输出文件并写表头（全部流已就绪）
	if(!(pOutContext->oformat->flags & AVFMT_NOFILE))
	{
		const int OpenFileResult = avio_open(&pOutContext->pb, Output.TemporaryPath(), AVIO_FLAG_WRITE);
		if(OpenFileResult < 0)
		{
			char aError[AV_ERROR_MAX_STRING_SIZE];
			av_strerror(OpenFileResult, aError, sizeof(aError));
			log_error("video_export", "Could not open concat output '%s': %s", pOutput, aError);
			avformat_free_context(pOutContext);
			return false;
		}
		Output.Opened();
	}
	const int HeaderResult = avformat_write_header(pOutContext, nullptr);
	if(HeaderResult < 0)
	{
		char aError[AV_ERROR_MAX_STRING_SIZE];
		av_strerror(HeaderResult, aError, sizeof(aError));
		log_error("video_export", "Could not write concat header: %s", aError);
		if(!(pOutContext->oformat->flags & AVFMT_NOFILE))
			avio_closep(&pOutContext->pb);
		avformat_free_context(pOutContext);
		return false;
	}

	// 阶段二：逐段拷贝
	AVPacket *pPacket = av_packet_alloc();
	if(!pPacket)
	{
		if(!(pOutContext->oformat->flags & AVFMT_NOFILE))
			avio_closep(&pOutContext->pb);
		avformat_free_context(pOutContext);
		return false;
	}

	int64_t VideoOffset = 0;
	int64_t AudioOffset = 0;
	bool AnyFailure = false;
	for(const std::string &Input : vInputs)
	{
		AVFormatContext *pInContext = nullptr;
		const int OpenResult = avformat_open_input(&pInContext, Input.c_str(), nullptr, nullptr);
		if(OpenResult < 0)
		{
			char aError[AV_ERROR_MAX_STRING_SIZE];
			av_strerror(OpenResult, aError, sizeof(aError));
			log_error("video_export", "Could not open segment '%s': %s", Input.c_str(), aError);
			AnyFailure = true;
			break;
		}
		if(avformat_find_stream_info(pInContext, nullptr) < 0)
			log_warn("video_export", "Could not probe stream info of '%s'; concatenating with header metadata only", Input.c_str());

		AVStream *pInVideo = nullptr;
		AVStream *pInAudio = nullptr;
		for(size_t i = 0; i < pInContext->nb_streams; ++i)
		{
			if(pInContext->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !pInVideo)
				pInVideo = pInContext->streams[i];
			else if(pInContext->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && !pInAudio)
				pInAudio = pInContext->streams[i];
		}

		// 流参数一致性校验（不一致时保留独立片段由调用方处理）
		const bool VideoMismatch = (pInVideo == nullptr) != (pOutVideo == nullptr) ||
					   (pInVideo && (pInVideo->codecpar->codec_id != pOutVideo->codecpar->codec_id ||
								pInVideo->codecpar->width != pOutVideo->codecpar->width ||
								pInVideo->codecpar->height != pOutVideo->codecpar->height));
		const bool AudioMismatch = (pInAudio == nullptr) != (pOutAudio == nullptr) ||
					   (pInAudio && (pInAudio->codecpar->codec_id != pOutAudio->codecpar->codec_id ||
								pInAudio->codecpar->sample_rate != pOutAudio->codecpar->sample_rate));
		if(VideoMismatch || AudioMismatch)
		{
			log_error("video_export", "Segment '%s' stream parameters do not match the first segment", Input.c_str());
			avformat_close_input(&pInContext);
			AnyFailure = true;
			break;
		}

		// 段间偏移步长（CFR 网格）：视频取帧率倒数的“有理数”形式（mkv 流时基 1ms 粗于帧间隔，
		// 必须逐包 av_rescale_q 精确重标定，整数步长会累积 1% 段长漂移）；音频按包序号 × frame_size。
		// 步长未知时回退「段内以段首 dts 为原点归零 + 全局累计偏移」的平移逻辑。
		AVRational VideoFrameStep = {0, 0}; // 帧间隔（秒），num>0 = 网格可用
		int AudioSamplesPerPacket = 0;
		int AudioSampleRate = 0;
		// 只认 avg_frame_rate（新段由 DefaultDuration 权威提供）。find_stream_info 对无
		// DefaultDuration 的旧段会用解码猜出 r_frame_rate（实测 60fps 被猜成 62.5），
		// 用它做步长会累积段长漂移——此类段走 pts 锚定回退路径。
		if(pOutVideo && pInVideo && pInVideo->avg_frame_rate.num > 0)
			VideoFrameStep = av_inv_q(pInVideo->avg_frame_rate);
		if(pOutAudio && pInAudio)
		{
			AudioSamplesPerPacket = pInAudio->codecpar->frame_size;
			AudioSampleRate = pInAudio->codecpar->sample_rate;
		}

		// 网格重建的背景：matroska 段不存 dts，demuxer 对段首 B 帧序列常给出 dts=NOPTS，
		// 「dts 平移」逻辑会静默丢包。网格路径忽略输入 dts，按包序重建严格单调 dts，
		// pts 保留真实值（B 帧显示顺序不破坏）并以段首 pts 为原点平移。
		const bool VideoGrid = pOutVideo && pInVideo && VideoFrameStep.num > 0;
		const bool AudioGrid = pOutAudio && pInAudio && AudioSamplesPerPacket > 0 && AudioSampleRate > 0;
		// 每段音频包预算：段视频时长换算为样本后向上取整到整包，保证音频覆盖到段末
		// （向下取整会在每个段边界留下约 19ms 静音空洞）。段间起点由视频基准对齐，
		// 因此多出的不足一个包只会在段边界产生极短内容重叠，不会让时间轴漂移。
		// 分段独立编码时每段音频都带 AAC priming 与包对齐余数（实测约 24ms/段），
		// 不限制会让音频时间轴逐段超前视频，长 demo 可累积到数秒不同步。
		// 段时长不可知（无 duration 的容器）时保持 -1，退回原有行为。
		int64_t AudioPacketBudget = -1;
		if(AudioGrid && pInVideo && pInVideo->duration > 0)
		{
			const int64_t SegmentSamples = av_rescale_q(pInVideo->duration, pInVideo->time_base, AVRational{1, AudioSampleRate});
			AudioPacketBudget = (SegmentSamples + AudioSamplesPerPacket - 1) / AudioSamplesPerPacket;
		}
		else if(AudioGrid && VideoGrid)
		{
			// matroska 不写流时长（duration 为 NOPTS），预算改由视频包数 × 帧步长推算。
			// 单开一个输入上下文只做计数，避免打断主读循环的 demux 状态；读不到时保持 -1，
			// 退回原有行为而不是猜一个会截掉真实内容的预算。
			AVFormatContext *pCountContext = nullptr;
			if(avformat_open_input(&pCountContext, Input.c_str(), nullptr, nullptr) >= 0)
			{
				AVPacket *pCountPacket = av_packet_alloc();
				int64_t VideoPackets = 0;
				if(pCountPacket)
				{
					while(av_read_frame(pCountContext, pCountPacket) >= 0)
					{
						if(pCountPacket->stream_index == pInVideo->index)
							++VideoPackets;
						av_packet_unref(pCountPacket);
					}
					av_packet_free(&pCountPacket);
				}
				avformat_close_input(&pCountContext);
				if(VideoPackets > 0)
				{
					const int64_t SegmentSamples = av_rescale_q(VideoPackets, VideoFrameStep, AVRational{1, AudioSampleRate});
					AudioPacketBudget = (SegmentSamples + AudioSamplesPerPacket - 1) / AudioSamplesPerPacket;
				}
			}
		}
		int64_t VideoIndex = 0;
		int64_t AudioIndex = 0;
		int64_t BaseVideoDts = AV_NOPTS_VALUE; // 回退路径用
		int64_t BaseAudioDts = AV_NOPTS_VALUE;
		int64_t FirstVideoPts = AV_NOPTS_VALUE;
		int64_t FirstAudioPts = AV_NOPTS_VALUE;
		int64_t LastVideoDts = AV_NOPTS_VALUE;
		int64_t LastAudioDts = AV_NOPTS_VALUE;
		int ReadResult = 0;
		while(!AnyFailure && (ReadResult = av_read_frame(pInContext, pPacket)) >= 0)
		{
			AVStream *pInStream = pInContext->streams[pPacket->stream_index];
			AVStream *pOutStream = nullptr;
			bool IsVideo = false;
			bool Grid = false;
			int64_t *pOffset = nullptr;
			int64_t *pBaseDts = nullptr;
			int64_t *pFirstPts = nullptr;
			int64_t *pLastDts = nullptr;
			int64_t *pIndex = nullptr;
			if(pInVideo && pInStream->index == pInVideo->index && pOutVideo)
			{
				pOutStream = pOutVideo;
				IsVideo = true;
				Grid = VideoGrid;
				pOffset = &VideoOffset;
				pBaseDts = &BaseVideoDts;
				pFirstPts = &FirstVideoPts;
				pLastDts = &LastVideoDts;
				pIndex = &VideoIndex;
			}
			else if(pInAudio && pInStream->index == pInAudio->index && pOutAudio)
			{
				pOutStream = pOutAudio;
				Grid = AudioGrid;
				pOffset = &AudioOffset;
				pBaseDts = &BaseAudioDts;
				pFirstPts = &FirstAudioPts;
				pLastDts = &LastAudioDts;
				pIndex = &AudioIndex;
			}
			else
			{
				av_packet_unref(pPacket);
				continue;
			}

			// 音频超出段视频时长的部分直接丢弃：这些是 AAC priming 与包对齐余数，
			// 保留会让该段音频比视频长，段间偏移按实际样本累加后逐段超前。
			if(!IsVideo && AudioPacketBudget >= 0 && AudioIndex >= AudioPacketBudget)
			{
				av_packet_unref(pPacket);
				continue;
			}

			if(IsVideo && Grid && *pIndex == 0)
				log_info("video_export", "Concat first video packet of '%s': raw pts=%lld dts=%lld flags=%d; step=%d/%d out_tb=%d/%d",
					Input.c_str(), (long long)pPacket->pts, (long long)pPacket->dts, pPacket->flags,
					VideoFrameStep.num, VideoFrameStep.den, pOutStream->time_base.num, pOutStream->time_base.den);

			// 单位转换到输出流时基，再按路径处理时间戳。
			// dts 一律不合成：NOPTS 保持 NOPTS，muxer 按输出流 video_delay（find_stream_info
			// 经参数拷贝带入）用重排序窗口从 pts 推导（与 ffmpeg CLI 流复制同机制）；
			// 自行按包序合成 dts 会与 B 帧真实 pts 冲突（pts < dts → muxer EINVAL）。
			av_packet_rescale_ts(pPacket, pInStream->time_base, pOutStream->time_base);
			if(Grid && !IsVideo)
			{
				// 音频按包序放到固定网格：每段第 i 包对齐到段起点 + i×frame_size。
				// 不能沿用输入 pts 平移——AAC priming 让段首 pts 为 0.021s 且末包可能越过段尾，
				// 段间偏移按视频基准推进后会出现 dts 回退（实测 "1984 >= 1983" 导致整次拼接 EINVAL）。
				// 包序网格与偏移推进（AudioIndex×frame_size）使用同一基准，天然单调。
				pPacket->pts = *pOffset + av_rescale_q(*pIndex * AudioSamplesPerPacket, AVRational{1, AudioSampleRate}, pOutStream->time_base);
				pPacket->dts = pPacket->pts;
				(*pIndex)++;
			}
			else if(Grid)
			{
				if(*pFirstPts == AV_NOPTS_VALUE && pPacket->pts != AV_NOPTS_VALUE)
					*pFirstPts = pPacket->pts;
				const int64_t PtsShift = *pOffset - (*pFirstPts != AV_NOPTS_VALUE ? *pFirstPts : 0);
				if(pPacket->pts == AV_NOPTS_VALUE && pPacket->dts == AV_NOPTS_VALUE)
				{
					// pts/dts 双缺（段首偶发的无时间戳小包）：放到当前网格槽位，
					// 保持后续包时间轴连续（保留包内容，不丢帧）
					int64_t GridSlot;
					if(IsVideo)
						GridSlot = *pOffset + av_rescale_q(*pIndex, VideoFrameStep, pOutStream->time_base);
					else
						GridSlot = *pOffset + av_rescale_q(*pIndex * AudioSamplesPerPacket,
									      AVRational{1, AudioSampleRate}, pOutStream->time_base);
					pPacket->pts = GridSlot;
					pPacket->dts = GridSlot;
				}
				else
				{
					if(pPacket->pts != AV_NOPTS_VALUE)
						pPacket->pts += PtsShift;
					if(pPacket->dts != AV_NOPTS_VALUE)
						pPacket->dts += PtsShift; // 与 pts 同步平移，保持既有 pts/dts 关系
				}
				(*pIndex)++;
			}
			else
			{
				// 回退路径（步长未知，如旧版 mkv 段）：锚定 pts——matroska 段可能整流无 dts。
				// dts 必须原样透传（NOPTS 允许，与 ffmpeg CLI 流复制一致）：按 pts 重建 dts 会产生
				// 解码序倒退（B 帧 pts 非单调），FFmpeg 9 interleaved mux 对 dts 倒退硬性 EINVAL。
				if(*pBaseDts == AV_NOPTS_VALUE)
					*pBaseDts = pPacket->pts != AV_NOPTS_VALUE ? pPacket->pts : pPacket->dts;
				if(*pBaseDts == AV_NOPTS_VALUE)
				{
					// pts/dts 全缺：无法定位时间轴，丢弃（正常导出段不会出现）
					av_packet_unref(pPacket);
					continue;
				}
				const int64_t Shift = *pOffset - *pBaseDts;
				if(pPacket->pts != AV_NOPTS_VALUE)
				{
					pPacket->pts += Shift;
					// 段末以最大 pts 定义（dts 可能全缺且 B 帧解码序 pts 非单调）
					if(*pLastDts == AV_NOPTS_VALUE || pPacket->pts > *pLastDts)
						*pLastDts = pPacket->pts;
				}
				if(pPacket->dts != AV_NOPTS_VALUE)
					pPacket->dts += Shift; // 有 dts 的包同步平移保持自洽
			}

			pPacket->stream_index = pOutStream->index;
			pPacket->pos = -1;

			const int WriteResult = av_interleaved_write_frame(pOutContext, pPacket);
			if(WriteResult < 0)
			{
				char aError[AV_ERROR_MAX_STRING_SIZE];
				av_strerror(WriteResult, aError, sizeof(aError));
				log_error("video_export", "Could not write concat packet from '%s': %s (stream %d, pts=%lld dts=%lld, video pkts so far %d)",
					Input.c_str(), aError, (int)pPacket->stream_index,
					(long long)pPacket->pts, (long long)pPacket->dts,
					(int)VideoIndex);
				AnyFailure = true;
			}
		}

		if(!AnyFailure)
		{
			log_info("video_export", "Concat '%s': video=%d pkts (grid %d), audio=%d pkts (grid %d)",
				Input.c_str(), (int)VideoIndex, VideoGrid ? 1 : 0, (int)AudioIndex, AudioGrid ? 1 : 0);
			// 段间偏移推进：网格路径 = 精确有理重标定的段内容时长（包数 × 步长）；
			// 回退路径 = 本段末包全局 dts + 1（LastDts 已含段内偏移；步长未知时的旧保底行为）。
			if(pOutVideo)
			{
				if(VideoGrid && VideoIndex > 0)
					VideoOffset += av_rescale_q(VideoIndex, VideoFrameStep, pOutVideo->time_base);
				else if(LastVideoDts != AV_NOPTS_VALUE)
					VideoOffset = LastVideoDts + 1;
			}
			if(pOutAudio)
			{
				if(pOutVideo && VideoGrid)
				{
					// 音频时间轴跟随视频基准：段内音频已被预算裁剪到不超过段视频时长，
					// 这里再对齐下一段起点，避免逐段累积 AAC priming 造成的偏移。
					AudioOffset = av_rescale_q(VideoOffset, pOutVideo->time_base, pOutAudio->time_base);
				}
				else if(AudioGrid && AudioIndex > 0)
					AudioOffset += av_rescale_q(AudioIndex * AudioSamplesPerPacket,
						AVRational{1, AudioSampleRate}, pOutAudio->time_base);
				else if(LastAudioDts != AV_NOPTS_VALUE)
					AudioOffset = LastAudioDts + 1;
			}
		}
		avformat_close_input(&pInContext);
		if(AnyFailure)
			break;

		// 读循环异常终止（非正常 EOF）：段文件损坏，宁失败不产出静默截断的输出
		if(ReadResult != AVERROR_EOF)
		{
			char aError[AV_ERROR_MAX_STRING_SIZE];
			av_strerror(ReadResult, aError, sizeof(aError));
			log_error("video_export", "Error reading segment '%s' (output discarded): %s", Input.c_str(), aError);
			AnyFailure = true;
			break;
		}
	}

	av_packet_free(&pPacket);
	if(AnyFailure)
	{
		if(!(pOutContext->oformat->flags & AVFMT_NOFILE))
			avio_closep(&pOutContext->pb);
		avformat_free_context(pOutContext);
		return false;
	}

	const int TrailerResult = av_write_trailer(pOutContext);
	if(TrailerResult < 0)
	{
		char aError[AV_ERROR_MAX_STRING_SIZE];
		av_strerror(TrailerResult, aError, sizeof(aError));
		log_error("video_export", "Could not write concat trailer: %s", aError);
		if(!(pOutContext->oformat->flags & AVFMT_NOFILE))
			avio_closep(&pOutContext->pb);
		avformat_free_context(pOutContext);
		return false;
	}

	const int CloseResult = !(pOutContext->oformat->flags & AVFMT_NOFILE) ? CloseVideo(&pOutContext->pb) : 0;
	avformat_free_context(pOutContext);
	if(CloseResult < 0)
	{
		char aError[AV_ERROR_MAX_STRING_SIZE];
		av_strerror(CloseResult, aError, sizeof(aError));
		log_error("video_export", "Could not close concat output (previous output kept): %s", aError);
		return false;
	}

	// 关掉输出后才替换目标文件，保证目标要么是完整的旧成片、要么是完整的新成片。
	if(!Output.Commit(Replace))
	{
		log_error("video_export", "Could not replace concat output '%s'", pOutput);
		return false;
	}
	log_info("video_export", "Concatenated %d segment(s) into '%s'", (int)vInputs.size(), pOutput);
	return true;
}
