/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_PREDICTION_ENTITIES_PICKUP_H
#define GAME_CLIENT_PREDICTION_ENTITIES_PICKUP_H

#include <game/client/prediction/entity.h>

class CPickupData;

class CPickup : public CEntity
{
	friend class CGameWorld;
	CPickup &operator=(const CPickup &) = default;

public:
	static constexpr int ENTITY_TYPE = CGameWorld::ENTTYPE_PICKUP;
	CPickup(const CPickup &) = default;

	static const int ms_CollisionExtraSize = 6;

	void Tick() override;

	CPickup(CGameWorld *pGameWorld, int Id, const CPickupData *pPickup);
	void Read(const CPickupData &Data);
	bool FillInfo(CNetObj_Pickup *pPickup);
	bool Match(const CPickupData &Data) const;
	bool InDDNetTile() const { return m_IsCoreActive; }

	int Type() const { return m_Type; }
	int Subtype() const { return m_Subtype; }
	int Flags() const { return m_Flags; }

private:
	int m_Type;
	int m_Subtype;
	int m_Flags;

	// DDRace

	struct STickContext;
	static void TickBatch(CGameWorld &World, CEntity *pFirst);
	void TickWithContext(STickContext &Context);
	void Move();
	vec2 m_Core;
	bool m_IsCoreActive;
};

#endif
