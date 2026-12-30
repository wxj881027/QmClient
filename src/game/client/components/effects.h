/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_EFFECTS_H
#define GAME_CLIENT_COMPONENTS_EFFECTS_H

#include <base/vmath.h>

#include <game/client/component.h>

class CEffects : public CComponent
{
private:
	int64_t m_SkidSoundTimer = 0;

public:
	int Sizeof() const override { return sizeof(*this); }

	void OnReset() override { m_SkidSoundTimer = 0; }

	bool BulletTrail(vec2 Pos, float Alpha, float TimePassed);
	bool SmokeTrail(vec2 Pos, vec2 Vel, float Alpha, float TimePassed);
	void SkidTrail(vec2 Pos, vec2 Vel, int Direction, float Alpha, float Volume);
	void Explosion(vec2 Pos, float Alpha);
	void HammerHit(vec2 Pos, float Alpha, float Volume);
	void AirJump(vec2 Pos, float Alpha, float Volume, bool PlaySound = true);
	void DamageIndicator(vec2 Pos, vec2 Dir, float Alpha);
	int PlayerSpawn(vec2 Pos, float Alpha, float Volume, bool PlaySound = true);
	void PlayerDeath(vec2 Pos, int ClientId, float Alpha);
	void PowerupShine(vec2 Pos, vec2 Size, float Alpha, float Scale = 1.0f, bool Preview = false);
	void FreezingFlakes(vec2 Pos, vec2 Size, float Alpha, float Scale = 1.0f, bool Preview = false);
	void SparkleTrail(vec2 Pos, float Alpha);
	void Confetti(vec2 Pos, float Alpha);
};
#endif
