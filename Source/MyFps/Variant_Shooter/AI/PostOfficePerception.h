#pragma once

#include "CoreMinimal.h"

/** Native opt-in contract; template NPCs and projectile-impact noise keep their existing behavior. */
namespace PostOfficePerception
{
	inline const FName GuardTag(TEXT("PostOfficeGuard"));
	inline const FName PlayerTag(TEXT("Player"));
	inline const FName GunfireTag(TEXT("PlayerGunfire"));
	inline const FName FootstepTag(TEXT("PlayerFootstep"));
	inline constexpr float SightHalfAngleDegrees = 85.0f;
	inline constexpr float GunfireRange = 2500.0f;
}
