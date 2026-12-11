#include "wallhack_detector.h"
#include "../plugin.h"
#include "../players.h"

#include <cmath>
#include <algorithm>

WallhackDetector::WallhackDetector() = default;

void WallhackDetector::SetConfig(float trackFovDeg, float minTrackDistance, int streakTicksForScore)
{
	m_trackFovDeg = trackFovDeg > 0.0f ? trackFovDeg : 2.5f;
	m_minTrackDistance = minTrackDistance > 0.0f ? minTrackDistance : 600.0f;
	m_streakTicksForScore = streakTicksForScore > 0 ? streakTicksForScore : 320; // ~5s @64
}

void WallhackDetector::ResetLock(PlayerProfile& player)
{
	player.wallAimStreak = 0;
	player.wallAimTargetSteam = 0;
	player.wallTrackScoreTicks = 0;
	player.wallOccludedTicks = 0;
	player.wallVisibleTicks = 0;
	player.wallLockTravel = 0.0f;
	player.wallLockLastEnemyPos = AcVec3();
	player.wallLockScored = false;
}

float WallhackDetector::Analyze(PlayerProfile& player, const std::vector<PlayerProfile*>& enemies)
{
	// Soft "WH track hold" scoring is DISABLED.
	// Pure FOV lock without world occlusion is not wallhack evidence (Aegis/CS2AC):
	// looking at a distant peeker / sound cue / teammate callout FP'd streak 900+ and
	// flooded confidence until the server crashed on watch transitions.
	//
	// This path only maintains lock *state* for combat confirmation (hurt/kill prefire).
	if (enemies.empty() || !IsPlayerAlive(player.slot))
	{
		ResetLock(player);
		return 0.0f;
	}

	float bestFov = 999.0f;
	uint64_t bestTarget = 0;
	float bestDist = 0.0f;
	const PlayerProfile* bestEnemy = nullptr;

	for (const PlayerProfile* enemy : enemies)
	{
		if (!enemy || enemy->steamId == 0 || !IsPlayerAlive(enemy->slot))
			continue;

		const float dist = VectorDistance(player.position, enemy->position);
		if (dist < m_minTrackDistance)
			continue;

		// Body FOV (feet/chest/head) — eye-only FOV false-triggers on feet peeks.
		const float fov = CalculateFOVToBody(player.viewAngles, player.position, enemy->position);
		if (fov < bestFov)
		{
			bestFov = fov;
			bestTarget = enemy->steamId;
			bestDist = dist;
			bestEnemy = enemy;
		}
	}

	if (!bestEnemy || bestTarget == 0 || bestFov > m_trackFovDeg)
	{
		ResetLock(player);
		return 0.0f;
	}

	if (player.wallAimTargetSteam != bestTarget)
	{
		player.wallAimTargetSteam = bestTarget;
		player.wallAimStreak = 1;
		player.wallTrackScoreTicks = 0;
		player.wallOccludedTicks = 0;
		player.wallVisibleTicks = 0;
		player.wallLockTravel = 0.0f;
		player.wallLockLastEnemyPos = bestEnemy->position;
		player.wallLockScored = false;
		return 0.0f;
	}

	player.wallAimStreak++;

	// Require the target to move across the world while locked (Aegis "traversal" gate).
	const float step = VectorDistance(player.wallLockLastEnemyPos, bestEnemy->position);
	if (step > 0.5f && step < 400.0f)
		player.wallLockTravel += step;
	player.wallLockLastEnemyPos = bestEnemy->position;

	// Without a reliable world-LOS trace in this binary, we do NOT add soft score here.
	// Combat modules (hurt/kill + thrusmoke/blind/pen) remain the WH evidence channel.
	(void)bestDist;
	return 0.0f;
}

bool WallhackDetector::HasStrongPrefireContext(const PlayerProfile& attacker, const PlayerProfile& victim, float dist) const
{
	if (attacker.wallAimTargetSteam != victim.steamId)
		return false;
	if (attacker.wallAimStreak < m_streakTicksForScore)
		return false;
	if (dist < m_minTrackDistance)
		return false;
	// Stationary corner-hold on a visible angle is not WH — need target travel while locked.
	if (attacker.wallLockTravel < 128.0f)
		return false;
	return true;
}

float WallhackDetector::OnCombatKill(PlayerProfile& attacker, PlayerProfile& victim, const CombatKillFlags& flags)
{
	float suspicionDelta = 0.0f;
	float dist = flags.distance;
	if (dist <= 0.0f)
		dist = VectorDistance(attacker.position, victim.position);

	if (flags.thrusmoke)
	{
		if (flags.headshot && dist >= 400.0f)
		{
			suspicionDelta += 10.0f;
			AC_Log("SMOKE HS dist=%.0f steam=%llu -> %llu +10",
				dist, (unsigned long long)attacker.steamId, (unsigned long long)victim.steamId);
		}
		else if (dist >= 650.0f)
		{
			suspicionDelta += 5.0f;
			AC_Log("SMOKE kill dist=%.0f steam=%llu -> %llu +5",
				dist, (unsigned long long)attacker.steamId, (unsigned long long)victim.steamId);
		}
	}

	if (flags.attackerblind && flags.headshot && dist >= 250.0f)
	{
		suspicionDelta += 16.0f;
		AC_Log("BLIND HS dist=%.0f steam=%llu -> %llu +16",
			dist, (unsigned long long)attacker.steamId, (unsigned long long)victim.steamId);
	}
	else if (flags.attackerblind && dist >= 400.0f)
	{
		suspicionDelta += 8.0f;
		AC_Log("BLIND kill dist=%.0f steam=%llu -> %llu +8",
			dist, (unsigned long long)attacker.steamId, (unsigned long long)victim.steamId);
	}

	if (flags.penetrated >= 2 && flags.headshot && dist >= 550.0f)
	{
		suspicionDelta += 16.0f;
		AC_Log("WALLBANG hs pen=%d dist=%.0f steam=%llu +16",
			flags.penetrated, dist, (unsigned long long)attacker.steamId);
	}
	else if (flags.penetrated >= 1 && flags.headshot && dist >= 700.0f)
	{
		suspicionDelta += 10.0f;
		AC_Log("WALLBANG hs pen=%d dist=%.0f steam=%llu +10",
			flags.penetrated, dist, (unsigned long long)attacker.steamId);
	}
	else if (flags.penetrated >= 2 && dist >= 800.0f)
	{
		suspicionDelta += 7.0f;
		AC_Log("WALLBANG body pen=%d dist=%.0f steam=%llu +7",
			flags.penetrated, dist, (unsigned long long)attacker.steamId);
	}

	if (HasStrongPrefireContext(attacker, victim, dist))
	{
		const float prefire = attacker.wallAimStreak >= (m_streakTicksForScore * 2) ? 14.0f : 9.0f;
		suspicionDelta += prefire;
		AC_Log("prefire-after-lock streak=%d travel=%.0f steam=%llu -> %llu +%.0f",
			attacker.wallAimStreak, attacker.wallLockTravel,
			(unsigned long long)attacker.steamId, (unsigned long long)victim.steamId, prefire);
		ResetLock(attacker);
	}

	return suspicionDelta;
}

float WallhackDetector::OnCombatHurt(PlayerProfile& attacker, PlayerProfile& victim, const CombatKillFlags& flags, bool headshot)
{
	float suspicionDelta = 0.0f;
	float dist = flags.distance;
	if (dist <= 0.0f)
		dist = VectorDistance(attacker.position, victim.position);

	if (HasStrongPrefireContext(attacker, victim, dist))
	{
		const float hitScore = headshot ? 8.0f : 5.0f;
		suspicionDelta += hitScore;
		AC_Log("WH prefire-hit streak=%d travel=%.0f hs=%d dist=%.0f steam=%llu -> %llu +%.0f",
			attacker.wallAimStreak, attacker.wallLockTravel, (int)headshot, dist,
			(unsigned long long)attacker.steamId, (unsigned long long)victim.steamId, hitScore);
		// Partial consume — don't let one spray stack forever.
		attacker.wallAimStreak = m_streakTicksForScore / 2;
		attacker.wallLockTravel *= 0.35f;
		attacker.wallLockScored = true;
	}

	if (flags.thrusmoke && headshot && dist >= 450.0f)
	{
		suspicionDelta += 6.0f;
		AC_Log("SMOKE HS hit dist=%.0f steam=%llu +6",
			dist, (unsigned long long)attacker.steamId);
	}

	if (flags.penetrated >= 2 && headshot && dist >= 600.0f)
	{
		suspicionDelta += 8.0f;
		AC_Log("WALLBANG HS hit pen=%d dist=%.0f steam=%llu +8",
			flags.penetrated, dist, (unsigned long long)attacker.steamId);
	}

	return suspicionDelta;
}
