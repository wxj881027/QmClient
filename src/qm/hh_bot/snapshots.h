#ifndef QM_HH_BOT_SNAPSHOTS_H
#define QM_HH_BOT_SNAPSHOTS_H

#include "trainer.h"

#include <engine/shared/snapshot.h>

#include <bitset>

class CUnpacker;

namespace hh_bot
{
class CSnapshots
{
public:
	enum class EResult
	{
		IGNORE,
		RESYNC,
		READY,
	};

	CSnapshots();
	void Reset();
	EResult Receive(int Msg, CUnpacker &Packet);
	int Tick() const { return m_Storage.m_pLast ? m_Storage.m_pLast->m_Tick : -1; }
	void ReadFrame(CCollision &Collision, const CTeamsCore &Teams, SFrame &Frame);

private:
	CNetObjHandler m_Handler;
	CSnapshotDelta m_Delta;
	CSnapshotStorage m_Storage;
	CSnapshotBuffer m_Snapshot;
	CSnapshotDeltaBuffer m_Unpacked;
	unsigned char m_aPacked[CSnapshot::MAX_PARTS * MAX_SNAPSHOT_PACKSIZE];
	std::bitset<CSnapshot::MAX_PARTS> m_Parts;
	int m_IncomingTick = -1;
	int m_BaseTick = -1;
	int m_NumParts = 0;
	int m_Size = 0;
	unsigned m_Crc = 0;
};
}

#endif
