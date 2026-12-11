#pragma once
#include "math_utils.h"
#include <vector>

struct CombatKillFlags {
	bool headshot = false;
	bool thrusmoke = false;
	bool attackerblind = false;
	bool noscope = false;
	int penetrated = 0;
	float distance = 0.0f;
};

class WallhackDetector {
public:
	WallhackDetector();

	void SetConfig(float trackFovDeg, float minTrackDistance, int streakTicksForScore);

	// Per-tick: maintain FOV-lock *state* only (no soft score). Soft hold scores
	// without world occlusion were false positives (Aegis/CS2AC require LOS block).
	float Analyze(PlayerProfile& player, const std::vector<PlayerProfile*>& enemies);

	// On kill: smoke / wallbang / blind / prefire-after-lock.
	float OnCombatKill(PlayerProfile& attacker, PlayerProfile& victim, const CombatKillFlags& flags);

	// On hurt: prefire / smoke / wallbang hits.
	float OnCombatHurt(PlayerProfile& attacker, PlayerProfile& victim, const CombatKillFlags& flags, bool headshot);

private:
	void ResetLock(PlayerProfile& player);
	bool HasStrongPrefireContext(const PlayerProfile& attacker, const PlayerProfile& victim, float dist) const;

	float m_trackFovDeg = 2.5f;
	float m_minTrackDistance = 600.0f;
	int m_streakTicksForScore = 320; // ~5s @64 tick
};
