#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_LOCAL_STATE_FILE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_LOCAL_STATE_FILE_H

#include <cstdint>
#include <memory>
#include <string>

class IStorage;

struct SQmLocalStateTee
{
	bool m_Alive = false;
	bool m_Frozen = false;
	bool m_DeepFrozen = false;
	int m_FreezeEnd = 0;
	bool m_Spec = false;

	bool operator==(const SQmLocalStateTee &Other) const
	{
		return m_Alive == Other.m_Alive &&
		       m_Frozen == Other.m_Frozen &&
		       m_DeepFrozen == Other.m_DeepFrozen &&
		       m_FreezeEnd == Other.m_FreezeEnd &&
		       m_Spec == Other.m_Spec;
	}
};

struct SQmLocalStateSnapshot
{
	bool m_Online = false;
	bool m_DummyConnected = false;
	int m_Active = 0;
	SQmLocalStateTee m_Main;
	SQmLocalStateTee m_Dummy;

	bool operator==(const SQmLocalStateSnapshot &Other) const
	{
		return m_Online == Other.m_Online &&
		       m_DummyConnected == Other.m_DummyConnected &&
		       m_Active == Other.m_Active &&
		       m_Main == Other.m_Main &&
		       m_Dummy == Other.m_Dummy;
	}
};

namespace qm_local_state_file
{
	inline constexpr int SCHEMA_VERSION = 1;

	// 空串、非法路径或越出配置目录的相对路径返回空串。
	std::string ResolveConfiguredPath(IStorage *pStorage, const char *pConfiguredPath);
	// 写入前由写线程调用，时间戳取实际写入时刻。
	std::string Serialize(const SQmLocalStateSnapshot &State, int64_t UnixMillis);
	// 同目录临时文件写完并关闭后再替换目标；失败保留原文件并清理临时文件。
	bool WriteAtomic(const char *pFullPath, const std::string &Content);
} // namespace qm_local_state_file

// 主线程只做状态比较、路径解析和短临界区拷贝；序列化与磁盘 I/O 都在写线程完成。
// 外部读取不需要与客户端共享锁：原子替换保证读到完整 JSON，目标文件被占用时写线程重试。
class CQmLocalStateFileWriter
{
public:
	CQmLocalStateFileWriter();
	~CQmLocalStateFileWriter();

	CQmLocalStateFileWriter(const CQmLocalStateFileWriter &) = delete;
	CQmLocalStateFileWriter &operator=(const CQmLocalStateFileWriter &) = delete;

	bool HasOutputPath() const { return m_HasOutputPath; }

	// 仅主线程调用。状态未变化且未到心跳间隔时不加锁、不唤醒写线程。
	void Update(IStorage *pStorage, const char *pConfiguredPath, const SQmLocalStateSnapshot &State, int64_t NowTicks, int64_t HeartbeatTicks, bool Force = false);
	// 写完已提交的最终状态后停止并回收写线程；可重复调用。
	void FlushAndStop();

private:
	struct SImpl;
	std::unique_ptr<SImpl> m_pImpl;
	bool m_HasOutputPath = false;
};

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_QM_LOCAL_STATE_FILE_H
