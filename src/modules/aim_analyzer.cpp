#include "aim_analyzer.h"
#include "../plugin.h"
#include <cmath>

AimAnalyzer::AimAnalyzer()
	: m_snapThreshold(55.0f), m_minReactionTimeMs(50.0f), m_maxFov(3.0f), m_minSmoothness(0.5f)
{
}

void AimAnalyzer::SetConfig(float snapThreshold, float minReactionTimeMs, float maxFov, float minSmoothness)
{
	m_snapThreshold = snapThreshold > 0.0f ? snapThreshold : 55.0f;
	m_minReactionTimeMs = minReactionTimeMs;
	m_maxFov = maxFov > 0.0f ? maxFov : 3.0f;
	m_minSmoothness = minSmoothness;
}

float AimAnalyzer::Analyze(PlayerProfile& player, float deltaTime, float curtime)
{
	(void)deltaTime;
	float suspicionDelta = 0.0f;

	// First valid sample after join/death/round is a baseline, not a snap.
	if (!player.samplesValid)
	{
		player.samplesValid = true;
		player.spinSnapStreak = 0;
		player.lastSpinYawSign = 0;
		return 0.0f;
	}

	const float pitch = player.viewAngles.pitch;
	const float roll = player.viewAngles.roll;
	if (!std::isfinite(pitch) || !std::isfinite(player.viewAngles.yaw) || !std::isfinite(roll) ||
		pitch < -89.5f || pitch > 89.5f || std::fabs(roll) > 2.0f)
	{
		player.untrustedAngleHits++;
		player.spinSnapStreak = 0;
		player.lastSpinYawSign = 0;
		if (player.untrustedAngleHits >= 3)
		{
			suspicionDelta += 11.0f;
			player.untrustedAngleHits = 0;
			AC_Log("untrusted angles pitch=%.1f roll=%.1f steam=%llu",
				pitch, roll, (unsigned long long)player.steamId);
		}
		return suspicionDelta;
	}
	player.untrustedAngleHits = 0;

	float dPitch = AngleDifference(player.viewAngles.pitch, player.lastViewAngles.pitch);
	float dYaw = AngleDifference(player.viewAngles.yaw, player.lastViewAngles.yaw);
	float snapAngle = std::sqrt(dPitch * dPitch + dYaw * dYaw);
	// angleDeltaHistory is owned by SampleAllPlayers — do not double-write here.

	// Per-tick snaps without a shot are mostly look-around / lag sampling.
	// Real spinbots keep yaw sign; A↔B oscillation (~same huge delta every tick) is FP.
	const float signedYaw = NormalizeAngle(player.viewAngles.yaw - player.lastViewAngles.yaw);
	const int yawSign = (signedYaw > 1.0f) ? 1 : ((signedYaw < -1.0f) ? -1 : 0);

	if (snapAngle < 120.0f)
	{
		if (snapAngle < 40.0f)
		{
			player.spinSnapStreak = 0;
			player.lastSpinYawSign = 0;
		}
		else if (player.spinSnapStreak > 0)
			player.spinSnapStreak = 0;
		return 0.0f;
	}

	if (yawSign != 0 && player.lastSpinYawSign != 0 && yawSign != player.lastSpinYawSign)
	{
		// Back-and-forth huge snaps → angle source flip / high-ping artifact.
		player.spinSnapStreak = 0;
		player.lastSpinYawSign = yawSign;
		return 0.0f;
	}

	if (yawSign != 0)
		player.lastSpinYawSign = yawSign;
	player.spinSnapStreak++;

	// Need sustained unidirectional spin, not a single flick / one bad sample.
	if (player.spinSnapStreak < 4)
		return 0.0f;

	suspicionDelta += 6.0f;
	if (curtime <= 0.0f || (curtime - player.lastSpinSnapLogAt) >= 2.0f)
	{
		player.lastSpinSnapLogAt = curtime;
		AC_Log("aim snap %.1f° (spin x%d) steam=%llu +6",
			snapAngle, player.spinSnapStreak, (unsigned long long)player.steamId);
	}

	return suspicionDelta;
}

float AimAnalyzer::OnPlayerShoot(PlayerProfile& shooter, PlayerProfile& victim, bool headshot, float distance)
{
	float suspicionDelta = 0.0f;
	float fov = CalculateFOV(shooter.viewAngles, shooter.position, victim.position);
	float snap = 0.0f;

	if (!shooter.recentShots.empty())
	{
		const ShotRecord& last = shooter.recentShots.back();
		float fovFire = CalculateFOV(last.angles, last.eyePos, victim.position);
		fov = fovFire; // prefer fire-time FOV
		snap = std::max(last.snapDeg, last.snapFromPrevShot);
	}

	// Low FOV kill = normal aim. Only silent (off-angle) or snap+kill are suspicious.
	if (headshot && distance >= 200.0f && fov >= 14.0f)
	{
		suspicionDelta += 14.0f;
		AC_Log("aim-kill SILENT fov=%.1f dist=%.0f steam=%llu +14",
			fov, distance, (unsigned long long)shooter.steamId);
	}
	else if (distance >= 250.0f && snap >= 55.0f && fov <= 5.0f)
	{
		suspicionDelta += headshot ? 12.0f : 8.0f;
		AC_Log("aim-kill RAGE snap=%.1f fov=%.2f hs=%d dist=%.0f steam=%llu +%.0f",
			snap, fov, (int)headshot, distance, (unsigned long long)shooter.steamId, suspicionDelta);
	}

	return suspicionDelta;
}
