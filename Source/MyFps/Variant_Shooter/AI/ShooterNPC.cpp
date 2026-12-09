// Copyright Epic Games, Inc. All Rights Reserved.


#include "Variant_Shooter/AI/ShooterNPC.h"
#include "ShooterWeapon.h"
#include "ShooterAIController.h"
#include "PostOfficePerception.h"
#include "MyFps.h"
#include "Components/SkeletalMeshComponent.h"
#include "Camera/CameraComponent.h"
#include "Kismet/KismetMathLibrary.h"
#include "Engine/World.h"
#include "ShooterGameMode.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "TimerManager.h"
#include "Net/UnrealNetwork.h"
#include "ShooterCharacter.h"

AShooterNPC::AShooterNPC()
{
	bReplicates = true;
	SetReplicateMovement(true);
}

void AShooterNPC::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AShooterNPC, CurrentHP);
	DOREPLIFETIME(AShooterNPC, bIsDead);
	DOREPLIFETIME(AShooterNPC, Weapon);
}

void AShooterNPC::OnRep_Weapon()
{
	if (IsValid(Weapon)) { Weapon->RefreshPresentation(); }
}

void AShooterNPC::BeginPlay()
{
	Super::BeginPlay();
	if (!HasAuthority() || GetNetMode() == NM_Client)
	{
		OnRep_Weapon();
		OnRep_Dead();
		return;
	}
	if (GetNetMode() != NM_Standalone)
	{
		SetReplicates(true);
		SetReplicateMovement(true);
	}
	if (GetNetMode() == NM_DedicatedServer)
	{
		GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		GetFirstPersonMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	}

	// spawn the weapon
	FActorSpawnParameters SpawnParams;
	SpawnParams.Owner = this;
	SpawnParams.Instigator = this;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	Weapon = GetWorld()->SpawnActor<AShooterWeapon>(WeaponClass, GetActorTransform(), SpawnParams);
	if (!IsValid(Weapon))
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: failed to spawn NPC weapon %s."), *GetName(), *GetNameSafe(WeaponClass.Get()));
	}
}

void AShooterNPC::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	StopShooting();
	if (HasAuthority() && IsValid(Weapon)) { Weapon->Destroy(); }
	Super::EndPlay(EndPlayReason);

	// clear the death timer
	if (UWorld* World = GetWorld()) { World->GetTimerManager().ClearTimer(DeathTimer); }
}

float AShooterNPC::TakeDamage(float Damage, const struct FDamageEvent& DamageEvent, AController* EventInstigator,
                              AActor* DamageCauser)
{
	// ignore if already dead
	if (!HasAuthority() || GetNetMode() == NM_Client || bIsDead || !FMath::IsFinite(Damage) || Damage <= 0.0f)
	{
		return 0.0f;
	}

	// Reduce HP
	CurrentHP = FMath::Max(0.0f, CurrentHP - Damage);

	// Have we depleted HP?
	if (CurrentHP <= 0.0f)
	{
		Die();
	}

	return Damage;
}

void AShooterNPC::AttachWeaponMeshes(AShooterWeapon* WeaponToAttach)
{
	const FAttachmentTransformRules AttachmentRule(EAttachmentRule::SnapToTarget, false);

	// attach the weapon actor
	WeaponToAttach->AttachToActor(this, AttachmentRule);

	// attach the weapon meshes
	WeaponToAttach->GetFirstPersonMesh()->AttachToComponent(GetFirstPersonMesh(), AttachmentRule,
	                                                        FirstPersonWeaponSocket);
	WeaponToAttach->GetThirdPersonMesh()->AttachToComponent(GetMesh(), AttachmentRule, ThirdPersonWeaponSocket);
}

void AShooterNPC::PlayFiringMontage(UAnimMontage* Montage)
{
	// unused
}

void AShooterNPC::AddWeaponRecoil(float Recoil)
{
	// unused
}

void AShooterNPC::UpdateWeaponHUD(int32 CurrentAmmo, int32 MagazineSize)
{
	// unused
}

FVector AShooterNPC::GetWeaponTargetLocation()
{
	if (ActorHasTag(PostOfficePerception::GuardTag) && !CanShootCurrentTarget())
	{
		// Never consult a lost target's live transform, even before the StateTree has exited shooting.
		StopShooting();
	}
	// start aiming from the camera location
	const FVector AimSource = GetFirstPersonCameraComponent()->GetComponentLocation();

	FVector AimDir, AimTarget = FVector::ZeroVector;

	// do we have an aim target?
	if (AActor* AimActor = CurrentAimTarget.Get())
	{
		// target the actor location
		AimTarget = AimActor->GetActorLocation();

		// apply a vertical offset to target head/feet
		AimTarget.Z += FMath::RandRange(MinAimOffsetZ, MaxAimOffsetZ);

		// get the aim direction and apply randomness in a cone
		AimDir = (AimTarget - AimSource).GetSafeNormal();
		AimDir = UKismetMathLibrary::RandomUnitVectorInConeInDegrees(AimDir, AimVarianceHalfAngle);
	}
	else
	{
		// no aim target, so just use the camera facing
		AimDir = UKismetMathLibrary::RandomUnitVectorInConeInDegrees(
			GetFirstPersonCameraComponent()->GetForwardVector(), AimVarianceHalfAngle);
	}

	// calculate the unobstructed aim target location
	AimTarget = AimSource + (AimDir * AimRange);

	// run a visibility trace to see if there's obstructions
	FHitResult OutHit;

	FCollisionQueryParams QueryParams;
	QueryParams.AddIgnoredActor(this);

	GetWorld()->LineTraceSingleByChannel(OutHit, AimSource, AimTarget, ECC_Visibility, QueryParams);

	// return either the impact point or the trace end
	return OutHit.bBlockingHit ? OutHit.ImpactPoint : OutHit.TraceEnd;
}

void AShooterNPC::AddWeaponClass(const TSubclassOf<AShooterWeapon>& InWeaponClass)
{
	// unused
}

void AShooterNPC::OnWeaponActivated(AShooterWeapon* InWeapon)
{
	// unused
}

void AShooterNPC::OnWeaponDeactivated(AShooterWeapon* InWeapon)
{
	// unused
}

void AShooterNPC::OnSemiWeaponRefire()
{
	// are we still shooting?
	if (HasAuthority() && bIsShooting && IsValid(Weapon) && !bIsDead)
	{
		// fire the weapon
		Weapon->StartFiring();
	}
}

void AShooterNPC::Die()
{
	// ignore if already dead
	if (!HasAuthority() || bIsDead)
	{
		return;
	}

	// raise the dead flag
	bIsDead = true;
	StopShooting();
	if (IsValid(Weapon)) { Weapon->DeactivateWeapon(); }

	// grant the death tag to the character
	Tags.Add(DeathTag);

	// call the delegate
	OnPawnDeath.Broadcast();

	// increment the team score
	if (AShooterGameMode* GM = Cast<AShooterGameMode>(GetWorld()->GetAuthGameMode()))
	{
		GM->IncrementTeamScore(TeamByte);
	}

	OnRep_Dead();
	ForceNetUpdate();

	// schedule actor destruction (only the server owns corpse lifetime).
	GetWorld()->GetTimerManager().SetTimer(DeathTimer, this, &AShooterNPC::DeferredDestruction,
		FMath::Max(DeferredDestructionTime, 0.01f), false);
}

void AShooterNPC::OnRep_Dead()
{
	if (!bIsDead || bDeathPresented) { return; }
	bDeathPresented = true;
	Tags.AddUnique(DeathTag);
	// disable capsule collision
	GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	// stop movement
	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->StopActiveMovement();
	GetCharacterMovement()->DisableMovement();

	// enable ragdoll physics on the third person mesh
	GetMesh()->SetCollisionProfileName(RagdollCollisionProfile);
	GetMesh()->SetSimulatePhysics(true);
	GetMesh()->SetPhysicsBlendWeight(1.0f);

}

void AShooterNPC::DeferredDestruction()
{
	Destroy();
}

void AShooterNPC::StartShooting(AActor* ActorToShoot)
{
	if (!HasAuthority() || GetNetMode() == NM_Client || bIsDead || !IsValid(ActorToShoot)) { return; }
	if (ActorHasTag(PostOfficePerception::GuardTag))
	{
		const AShooterAIController* ShooterController = Cast<AShooterAIController>(GetController());
		if (!HasAuthority() || bIsDead || !IsValid(ActorToShoot) || !ShooterController
			|| ShooterController->GetCurrentTarget() != ActorToShoot
			|| !ShooterController->IsActorCurrentlySeen(ActorToShoot))
		{
			StopShooting();
			return;
		}
	}
	if (!IsValid(Weapon))
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: cannot start shooting without an equipped weapon."), *GetName());
		StopShooting();
		return;
	}
	// save the aim target
	CurrentAimTarget = ActorToShoot;

	// raise the flag
	bIsShooting = true;

	// signal the weapon
	Weapon->StartFiring();
}

void AShooterNPC::StopShooting()
{
	// lower the flag
	bIsShooting = false;

	if (ActorHasTag(PostOfficePerception::GuardTag))
	{
		CurrentAimTarget.Reset();
	}
	// signal the weapon
	if (IsValid(Weapon))
	{
		Weapon->StopFiring();
	}
}

bool AShooterNPC::CanShootCurrentTarget() const
{
	if (!HasAuthority() || GetNetMode() == NM_Client || bIsDead) { return false; }
	if (const AShooterCharacter* Target = Cast<AShooterCharacter>(CurrentAimTarget.Get()); Target && Target->IsDead())
	{
		return false;
	}
	if (!ActorHasTag(PostOfficePerception::GuardTag)) { return true; }
	const AShooterAIController* ShooterController = Cast<AShooterAIController>(GetController());
	AActor* AimActor = CurrentAimTarget.Get();
	return HasAuthority() && !bIsDead && bIsShooting && IsValid(AimActor)
		&& ShooterController && ShooterController->GetCurrentTarget() == AimActor;
}
