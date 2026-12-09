// Copyright Epic Games, Inc. All Rights Reserved.


#include "ShooterWeapon.h"
#include "Kismet/KismetMathLibrary.h"
#include "Engine/World.h"
#include "ShooterProjectile.h"
#include "ShooterWeaponHolder.h"
#include "Components/SceneComponent.h"
#include "TimerManager.h"
#include "Animation/AnimInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SphereComponent.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "MyFps.h"
#include "MyFpsCharacter.h"
#include "ArmedFpsCharacter.h"
#include "ShooterNPC.h"
#include "PostOfficePerception.h"
#include "Perception/AISense_Hearing.h"
#include "ShooterCharacter.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/GameStateBase.h"

AShooterWeapon::AShooterWeapon()
{
	bReplicates = true;
	bNetUseOwnerRelevancy = true;
	PrimaryActorTick.bCanEverTick = true;

	// create the root
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));

	// create the first person mesh
	FirstPersonMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("First Person Mesh"));
	FirstPersonMesh->SetupAttachment(RootComponent);

	FirstPersonMesh->SetCollisionProfileName(FName("NoCollision"));
	FirstPersonMesh->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::FirstPerson);
	FirstPersonMesh->bOnlyOwnerSee = true;

	// create the third person mesh
	ThirdPersonMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Third Person Mesh"));
	ThirdPersonMesh->SetupAttachment(RootComponent);

	ThirdPersonMesh->SetCollisionProfileName(FName("NoCollision"));
	ThirdPersonMesh->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::WorldSpaceRepresentation);
	ThirdPersonMesh->bOwnerNoSee = true;
}

void AShooterWeapon::BeginPlay()
{
	Super::BeginPlay();
	if (HasAuthority() && GetNetMode() != NM_Standalone) { SetReplicates(true); }
	if (GetNetMode() == NM_DedicatedServer)
	{
		FirstPersonMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		ThirdPersonMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	}

	if (HasAuthority()) { CurrentBullets = MagazineSize; }
	RefreshPresentation();
	if (HasAuthority() && (!GetWeaponOwner() || !PawnOwner.IsValid()))
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: weapon requires a pawn owner implementing ShooterWeaponHolder."), *GetName());
		Destroy();
	}
}

void AShooterWeapon::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AShooterWeapon, bIsActive);
	DOREPLIFETIME(AShooterWeapon, bManualMagazineReload);
	DOREPLIFETIME(AShooterWeapon, bInfiniteAmmo);
	DOREPLIFETIME_CONDITION(AShooterWeapon, CurrentBullets, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AShooterWeapon, AmmoType, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AShooterWeapon, bReloading, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AShooterWeapon, ReloadEndTime, COND_OwnerOnly);
}

void AShooterWeapon::OnRep_Owner()
{
	Super::OnRep_Owner();
	if (HasActorBegunPlay()) { RefreshPresentation(); }
}

void AShooterWeapon::OnRep_CombatState()
{
	if (!bIsActive) { StopFiring(); }
	if (bReloading) { bReloadRequestPending = false; }
	else { bReloadCancelRequested = false; }
	RefreshPresentation();
}

void AShooterWeapon::RefreshPresentation()
{
	if (HolderActor.Get() != GetOwner())
	{
		if (AActor* Previous = HolderActor.Get())
		{
			Previous->OnDestroyed.RemoveDynamic(this, &AShooterWeapon::OnOwnerDestroyed);
		}
	}
	HolderActor = GetOwner();
	PawnOwner = Cast<APawn>(GetOwner());
	IShooterWeaponHolder* WeaponOwner = GetWeaponOwner();
	if (!WeaponOwner || !PawnOwner.IsValid()) { return; } // Owner may arrive after the actor channel.
	GetOwner()->OnDestroyed.AddUniqueDynamic(this, &AShooterWeapon::OnOwnerDestroyed);
	SetWeaponVisible(bIsActive);
	WeaponOwner->AttachWeaponMeshes(this);
	const AShooterCharacter* Character = Cast<AShooterCharacter>(PawnOwner.Get());
	if (!HasAuthority() && bIsActive && (!Character || Character->IsEquippedWeapon(this)))
	{
		WeaponOwner->OnWeaponActivated(this);
		WeaponOwner->UpdateWeaponHUD(CurrentBullets, MagazineSize);
	}
}

void AShooterWeapon::EndPlay(EEndPlayReason::Type EndPlayReason)
{
	CancelReload();
	StopFiring();
	bIsActive = false;
	SetWeaponVisible(false);
	if (AActor* Holder = HolderActor.Get())
	{
		Holder->OnDestroyed.RemoveDynamic(this, &AShooterWeapon::OnOwnerDestroyed);
	}
	HolderActor.Reset();
	PawnOwner.Reset();
	Super::EndPlay(EndPlayReason);
}

void AShooterWeapon::OnOwnerDestroyed(AActor* DestroyedActor)
{
	// ensure this weapon is destroyed when the owner is destroyed
	if (HasAuthority()) { Destroy(); }
}

void AShooterWeapon::ActivateWeapon(const FName& OwnerTag)
{
	if (!HasAuthority()) { return; }
	IShooterWeaponHolder* WeaponOwner = GetWeaponOwner();
	if (!WeaponOwner || !PawnOwner.IsValid())
	{
		UE_LOG(LogMyFps, Warning, TEXT("%s: cannot activate without a valid holder."), *GetName());
		return;
	}
	// save the owner tag for perception noise detection
	NoiseOwnerTag = OwnerTag;

	// unhide this weapon
	bIsActive = true;
	SetWeaponVisible(true);

	// notify the owner
	WeaponOwner->OnWeaponActivated(this);
}

void AShooterWeapon::DeactivateWeapon()
{
	if (!HasAuthority())
	{
		StopFiring();
		return;
	}
	CancelReload();
	// ensure we're no longer firing this weapon while deactivated
	StopFiring();

	// hide the weapon
	bIsActive = false;
	SetWeaponVisible(false);

	// notify the owner
	if (IShooterWeaponHolder* WeaponOwner = GetWeaponOwner())
	{
		WeaponOwner->OnWeaponDeactivated(this);
	}
}

void AShooterWeapon::StartFiring()
{
	if (!HasAuthority())
	{
		if (PawnOwner.IsValid() && PawnOwner->IsLocallyControlled() && !bIsFiring)
		{
			bIsFiring = true;
			ServerSetFiring(true);
		}
		return;
	}
	if (!CanFire() || bIsFiring)
	{
		return;
	}
	// raise the firing flag
	bIsFiring = true;

	// check how much time has passed since we last shot
	// this may be under the refire rate if the weapon shoots slow enough and the player is spamming the trigger
	const double RemainingCooldown = GetRefireRate() - (GetWorld()->GetTimeSeconds() - TimeOfLastShot);

	// World time is float precision; don't defer a boundary shot an entire frame
	// because subtraction left a sub-microsecond positive remainder.
	if (RemainingCooldown <= 0.000001)
	{
		// fire the weapon right away
		Fire();
	}
	else
	{
		// if we're full auto, schedule the next shot
		if (bFullAuto)
		{
			GetWorld()->GetTimerManager().SetTimer(RefireTimer, this, &AShooterWeapon::Fire,
			                                       static_cast<float>(RemainingCooldown), false);
		}
	}
}

void AShooterWeapon::StopFiring()
{
	if (!HasAuthority() && bIsFiring && PawnOwner.IsValid() && PawnOwner->IsLocallyControlled())
	{
		ServerSetFiring(false);
	}
	// lower the firing flag
	bIsFiring = false;

	// clear the refire timer
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RefireTimer);
	}

}

void AShooterWeapon::ServerSetFiring_Implementation(bool bFiring)
{
	if (bFiring) { StartFiring(); }
	else { StopFiring(); } // Release is always safe, even after death/switch.
}

void AShooterWeapon::ServerAmmoOperation_Implementation(uint8 Operation)
{
	if (Operation == 0) { StartReload(); }
	else if (Operation == 1) { ToggleAmmoType(); }
	else if (Operation == 2) { CancelReload(); }
}

void AShooterWeapon::Fire()
{
	// ensure the player still wants to fire. They may have let go of the trigger
	if (!bIsFiring || !CanFire())
	{
		StopFiring();
		return;
	}
	// All entry points, including an early timer, obey the same cooldown.
	const double RemainingCooldown = GetRefireRate() - (GetWorld()->GetTimeSeconds() - TimeOfLastShot);
	if (RemainingCooldown > 0.000001)
	{
		if (bFullAuto)
		{
			GetWorld()->GetTimerManager().SetTimer(RefireTimer, this, &AShooterWeapon::Fire,
			                                       static_cast<float>(RemainingCooldown), false);
		}
		return;
	}

	// fire a projectile at the target
	IShooterWeaponHolder* WeaponOwner = GetWeaponOwner();
	if (!FireProjectile(WeaponOwner->GetWeaponTargetLocation()))
	{
		StopFiring();
		return;
	}
	if (!CanUseAmmo() || !bIsFiring)
	{
		StopFiring();
		return; // A holder callback may have switched/destroyed/disabled the weapon.
	}

	// Exactly one gunshot event. Keep template/NPC noise authored; tagged players use a bounded snapshot.
	if (Cast<AArmedFpsCharacter>(PawnOwner.Get()) && PawnOwner->IsPlayerControlled()
		&& PawnOwner->ActorHasTag(PostOfficePerception::PlayerTag))
	{
		if (HasAuthority())
		{
			UAISense_Hearing::ReportNoiseEvent(this, PawnOwner->GetActorLocation(), 1.0f, PawnOwner.Get(),
			                                  PostOfficePerception::GunfireRange, PostOfficePerception::GunfireTag);
		}
	}
	else
	{
		MakeNoise(ShotLoudness, PawnOwner.Get(), PawnOwner->GetActorLocation(), ShotNoiseRange, NoiseOwnerTag);
	}
	if (!CanFire()) { StopFiring(); return; } // The last round must not leave a firing flag/timer.

	// are we full auto?
	if (bFullAuto)
	{
		// schedule the next shot
		GetWorld()->GetTimerManager().SetTimer(RefireTimer, this, &AShooterWeapon::Fire, GetRefireRate(), false);
	}
	else
	{
		// for semi-auto weapons, schedule the cooldown notification
		GetWorld()->GetTimerManager().SetTimer(RefireTimer, this, &AShooterWeapon::FireCooldownExpired, GetRefireRate(),
		                                       false);
	}
}

void AShooterWeapon::FireCooldownExpired()
{
	// notify the owner
	bIsFiring = false; // Preserve the template AI's cooldown callback -> StartFiring loop.
	if (CanFire())
	{
		GetWeaponOwner()->OnSemiWeaponRefire();
	}
}

bool AShooterWeapon::FireProjectile(const FVector& TargetLocation)
{
	if (!HasAuthority() || GetNetMode() == NM_Client || !CanFire() || TargetLocation.ContainsNaN()) { return false; }
	if (!ProjectileClass)
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: no ProjectileClass assigned."), *GetName());
		return false;
	}
	// get the projectile transform
	FTransform ProjectileTransform;
	if (!CalculateProjectileSpawnTransform(TargetLocation, ProjectileTransform))
	{
		return false;
	}

	// spawn the projectile
	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	SpawnParams.TransformScaleMethod = ESpawnActorScaleMethod::OverrideRootScale;
	SpawnParams.Owner = GetOwner();
	SpawnParams.Instigator = PawnOwner.Get();
	SpawnParams.bDeferConstruction = true;

	AShooterProjectile* Projectile = GetWorld()->SpawnActor<AShooterProjectile>(
		ProjectileClass, ProjectileTransform, SpawnParams);

	// set the noise tag on the projectile
	if (!IsValid(Projectile))
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: failed to spawn projectile %s."), *GetName(),
		       *GetNameSafe(ProjectileClass.Get()));
		return false;
	}
	Projectile->SetNoiseTag(NoiseOwnerTag);
	Projectile->ConfigureAmmo(AmmoType == EShooterAmmoType::Explosive, AlternateExplosionRadius);
	Projectile->FinishSpawning(ProjectileTransform, true, nullptr, ESpawnActorScaleMethod::OverrideRootScale);
	if (!IsValid(Projectile))
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: projectile destroyed during construction."), *GetName());
		return false;
	}
	// Commit cooldown and ammo before external callbacks can re-enter firing.
	TimeOfLastShot = GetWorld()->GetTimeSeconds();
	if (bManualMagazineReload || !bInfiniteAmmo)
	{
		CurrentBullets = FMath::Max(0, CurrentBullets - 1);
		if (!bManualMagazineReload && CurrentBullets <= 0)
		{
			CurrentBullets = MagazineSize;
		}
	}

	MulticastShot();

	// update the weapon HUD
	if (IShooterWeaponHolder* WeaponOwner = GetWeaponOwner())
	{
		WeaponOwner->UpdateWeaponHUD(CurrentBullets, MagazineSize);
	}
	return true;
}

void AShooterWeapon::MulticastShot_Implementation()
{
	if (GetNetMode() == NM_DedicatedServer) { return; }
	// No ammo, cadence or projectile work in this transient cosmetic notification.
	if (IShooterWeaponHolder* WeaponOwner = GetWeaponOwner())
	{
		WeaponOwner->PlayFiringMontage(FiringMontage);
	}

	// add recoil
	if (PawnOwner.IsValid() && PawnOwner->IsLocallyControlled())
	{
		if (IShooterWeaponHolder* WeaponOwner = GetWeaponOwner()) { WeaponOwner->AddWeaponRecoil(FiringRecoil); }
	}
}

IShooterWeaponHolder* AShooterWeapon::GetWeaponOwner() const
{
	return HolderActor.IsValid() ? Cast<IShooterWeaponHolder>(HolderActor.Get()) : nullptr;
}

bool AShooterWeapon::CanFire() const
{
	if (const AShooterNPC* NPC = Cast<AShooterNPC>(PawnOwner.Get());
		NPC && !NPC->CanShootCurrentTarget())
	{
		return false;
	}
	return CanUseAmmo() && !bReloading && (!bManualMagazineReload || CurrentBullets > 0);
}

bool AShooterWeapon::CanUseAmmo() const
{
	if (!HasAuthority() || GetNetMode() == NM_Client || !bIsActive || IsActorBeingDestroyed()
		|| !GetWorld() || !GetWeaponOwner() || !PawnOwner.IsValid())
	{
		return false;
	}
	if (const AShooterCharacter* Character = Cast<AShooterCharacter>(PawnOwner.Get());
		Character && !Character->IsEquippedWeapon(this)) { return false; }
	if (bManualMagazineReload)
	{
		const AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(PawnOwner.Get());
		if (GetOwner() != HolderActor.Get() || !PawnOwner->GetController()
			|| (Character && Character->IsDead())) { return false; }
	}
	// AI holders do not have player input stacks.
	if (Cast<APlayerController>(PawnOwner->GetController()))
	{
		if (const ACharacter* Character = Cast<ACharacter>(PawnOwner.Get()))
		{
			const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
			if (!Movement || !Movement->IsActive() || Movement->MovementMode == MOVE_None)
			{
				return false;
			}
		}
		return !PawnOwner->IsLocallyControlled()
			|| (PawnOwner->InputEnabled() && !PawnOwner->IsMoveInputIgnored());
	}
	return true;
}

void AShooterWeapon::SetManualMagazineReload(bool bEnabled)
{
	if (!HasAuthority()) { return; }
	if (bManualMagazineReload == bEnabled) { return; }
	CancelReload();
	StopFiring();
	bManualMagazineReload = bEnabled;
	if (!bEnabled) { AmmoType = EShooterAmmoType::Normal; }
}

void AShooterWeapon::NotifyAmmoOperation()
{
	if (AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(HolderActor.Get()))
	{
		Character->OnWeaponAmmoOperation(this);
	}
}

bool AShooterWeapon::StartReload()
{
	if (!HasAuthority())
	{
		if (PawnOwner.IsValid() && PawnOwner->IsLocallyControlled())
		{
			bReloadRequestPending = true;
			bReloadCancelRequested = false;
			NotifyAmmoOperation();
			ServerAmmoOperation(0);
		}
		return false; // Request sent; completion is authoritative, never optimistic success.
	}
	if (!bManualMagazineReload || !CanUseAmmo() || bReloading || CurrentBullets >= MagazineSize
		|| MagazineSize <= 0) { return false; }
	StopFiring();
	bReloading = true;
	ReloadEndTime = GetWorld()->GetTimeSeconds() + GetReloadTime();
	GetWorld()->GetTimerManager().SetTimer(ReloadTimer, this, &AShooterWeapon::FinishReload, GetReloadTime(), false);
	NotifyAmmoOperation();
	return true;
}

void AShooterWeapon::CancelReload()
{
	if (!HasAuthority())
	{
		if ((bReloadRequestPending || bReloading) && !bReloadCancelRequested
			&& PawnOwner.IsValid() && PawnOwner->IsLocallyControlled())
		{
			bReloadCancelRequested = true;
			bReloadRequestPending = false;
			ServerAmmoOperation(2);
		}
		return;
	}
	bReloading = false;
	ReloadEndTime = 0.0f;
	if (UWorld* World = GetWorld()) { World->GetTimerManager().ClearTimer(ReloadTimer); }
}

void AShooterWeapon::FinishReload()
{
	if (!bReloading) { return; }
	// Reconcile flush/focus/input state before committing ammo, even if movement didn't tick.
	if (AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(HolderActor.Get());
		Character && Character->IsLocallyControlled())
	{
		Character->ValidateWeaponAmmoInput();
	}
	if (!bReloading || !CanUseAmmo()) { CancelReload(); return; }
	bReloading = false;
	ReloadEndTime = 0.0f;
	CurrentBullets = MagazineSize;
	NotifyAmmoOperation(); // Samples buttons pressed while the weapon was busy.
	if (IShooterWeaponHolder* WeaponOwner = GetWeaponOwner())
	{
		WeaponOwner->UpdateWeaponHUD(CurrentBullets, MagazineSize);
	}
}

float AShooterWeapon::GetReloadRemainingTime() const
{
	if (!HasAuthority())
	{
		const AGameStateBase* State = GetWorld() ? GetWorld()->GetGameState() : nullptr;
		return bReloading && State ? FMath::Max(0.0f, ReloadEndTime - State->GetServerWorldTimeSeconds()) : 0.0f;
	}
	return bReloading && GetWorld() ? FMath::Max(0.0f, GetWorld()->GetTimerManager().GetTimerRemaining(ReloadTimer)) : 0.0f;
}

bool AShooterWeapon::ToggleAmmoType()
{
	if (!HasAuthority())
	{
		if (PawnOwner.IsValid() && PawnOwner->IsLocallyControlled())
		{
			NotifyAmmoOperation();
			ServerAmmoOperation(1);
		}
		return false;
	}
	if (!bManualMagazineReload || !CanUseAmmo()) { return false; }
	if (GetNetMode() != NM_Standalone && GetWorld()->GetTimeSeconds() - LastAmmoToggleTime < 0.5) { return false; }
	LastAmmoToggleTime = GetWorld()->GetTimeSeconds();
	CancelReload();
	StopFiring();
	AmmoType = AmmoType == EShooterAmmoType::Normal ? EShooterAmmoType::Explosive : EShooterAmmoType::Normal;
	NotifyAmmoOperation();
	return true;
}

void AShooterWeapon::SetWeaponVisible(bool bVisible)
{
	SetActorHiddenInGame(!bVisible);
	// Meshes are reparented to the holder, not the weapon root. Explicitly update
	// both mesh flags, without overwriting library effect children's own visibility.
	FirstPersonMesh->SetHiddenInGame(!bVisible);
	ThirdPersonMesh->SetHiddenInGame(!bVisible);
	FirstPersonMesh->SetVisibility(bVisible);
	ThirdPersonMesh->SetVisibility(bVisible);
}

bool AShooterWeapon::PredictProjectileImpact(FHitResult& OutHit) const
{
	OutHit = FHitResult();
	AArmedFpsCharacter* Holder = Cast<AArmedFpsCharacter>(HolderActor.Get());
	UWorld* World = GetWorld();
	if (!World || IsActorBeingDestroyed() || !IsValid(Holder) || Holder->IsActorBeingDestroyed()
		|| GetOwner() != Holder || PawnOwner.Get() != Holder || !Cast<APlayerController>(Holder->GetController())
		|| Holder->GetEquippedWeapon() != this || !bIsActive || Holder->IsWeaponHolstered() || Holder->IsDead())
	{
		return false;
	}

	const auto ConfigurationError = [this](const TCHAR* Reason)
	{
		if (!bLoggedAimPredictionError)
		{
			UE_LOG(LogMyFps, Error, TEXT("%s: aim prediction unavailable: %s"), *GetName(), Reason);
			bLoggedAimPredictionError = true;
		}
		return false;
	};
	const AShooterProjectile* Defaults = ProjectileClass ? ProjectileClass->GetDefaultObject<AShooterProjectile>() : nullptr;
	const USphereComponent* Collision = Defaults ? Cast<USphereComponent>(Defaults->GetRootComponent()) : nullptr;
	const UProjectileMovementComponent* Movement = Defaults ? Defaults->FindComponentByClass<UProjectileMovementComponent>() : nullptr;
	if (!Collision || !Movement || !IsValid(Holder->GetFirstPersonCameraComponent()))
	{
		return ConfigurationError(TEXT("requires a projectile with a root sphere, projectile movement, and a player camera."));
	}
	// These are not used by the armed loadout. Do not present a ballistic solution for a different simulation.
	if (Collision->IsSimulatingPhysics() || Movement->bIsHomingProjectile || Movement->bConstrainToPlane)
	{
		return ConfigurationError(TEXT("physics, homing, and plane-constrained projectiles are not supported."));
	}
	if (!Collision->IsQueryCollisionEnabled() || !Movement->bSimulationEnabled || !Movement->bSweepCollision)
	{
		return false; // This configuration cannot produce a swept movement blocking hit.
	}

	FTransform SpawnTransform;
	// Use precisely the same camera target, muzzle offset and cover fallback as firing.
	if (!CalculateProjectileSpawnTransform(Holder->GetWeaponTargetLocation(), SpawnTransform, EProjectileSpawnMode::Predict))
	{
		return false;
	}

	// Match UProjectileMovementComponent::InitializeComponent, without modifying its CDO.
	FVector Velocity = Movement->Velocity;
	if (Velocity.SizeSquared() > 0.0)
	{
		if (Movement->InitialSpeed > 0.0f)
		{
			Velocity = Velocity.GetSafeNormal() * Movement->InitialSpeed;
		}
		if (Movement->bInitialVelocityInLocalSpace)
		{
			Velocity = SpawnTransform.TransformVectorNoScale(Velocity);
		}
	}
	const FVector Gravity(0.0, 0.0, World->GetGravityZ() * Movement->ProjectileGravityScale);
	const float Radius = Collision->GetUnscaledSphereRadius(); // Fire uses unit OverrideRootScale.
	if (Velocity.ContainsNaN() || Gravity.ContainsNaN() || !FMath::IsFinite(Radius) || Radius <= 0.0f
		|| !FMath::IsFinite(Movement->MaxSpeed) || !FMath::IsFinite(Defaults->InitialLifeSpan)
		|| !FMath::IsFinite(Movement->MaxSimulationTimeStep))
	{
		return ConfigurationError(TEXT("non-finite launch settings or invalid collision sphere."));
	}

	constexpr float MaxPredictionTime = 10.0f;
	const float Duration = Defaults->InitialLifeSpan > 0.0f
		? FMath::Min(Defaults->InitialLifeSpan, MaxPredictionTime) : MaxPredictionTime;
	FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(WeaponAimPrediction), false);
	FCollisionResponseParams ResponseParams;
	Collision->InitSweepCollisionParams(QueryParams, ResponseParams);
	QueryParams.AddIgnoredActor(Holder); // Same owner/instigator ignored by the live projectile in BeginPlay.
	QueryParams.bIgnoreTouches = true;
	const FCollisionShape Shape = FCollisionShape::MakeSphere(Radius);
	const ECollisionChannel Channel = Collision->GetCollisionObjectType();
	FHitResult Hit;
	const auto Sweep = [&](const FVector& Start, const FVector& End)
	{
		return World->SweepSingleByChannel(Hit, Start, End, FQuat::Identity, Channel, Shape, QueryParams, ResponseParams);
	};
	const auto SaveContact = [&]()
	{
		if (!Hit.IsValidBlockingHit() || Hit.ImpactPoint.ContainsNaN())
		{
			return false; // Never draw a surface marker for an initial overlap.
		}
		OutHit = Hit; // Surface ImpactPoint, not the sphere centre or explosion radius.
		return true;
	};

	FVector Position = SpawnTransform.GetLocation();
	const bool bSpeedAlreadyLimited = Movement->MaxSpeed <= 0.0f
		|| Velocity.SizeSquared() <= FMath::Square(static_cast<double>(Movement->MaxSpeed));
	if (Gravity.IsZero() && bSpeedAlreadyLimited)
	{
		// Flat pistol/rifle paths need only one sweep, regardless of speed or distance.
		return Sweep(Position, Position + Velocity * Duration) && SaveContact();
	}

	// Velocity Verlet, like ProjectileMovement's ComputeMoveDelta/ComputeVelocity.
	// At 30 Hz the chord error under normal gravity is < 0.14 cm. Respect smaller authored steps.
	// Bound work even for malformed/tiny time steps; do not extend the lifespan to fill the budget.
	const float Step = FMath::Min(1.0f / 30.0f, Movement->MaxSimulationTimeStep);
	if (Step <= UE_SMALL_NUMBER)
	{
		return ConfigurationError(TEXT("MaxSimulationTimeStep must be positive."));
	}
	constexpr int32 MaxSegments = 512;
	float Elapsed = 0.0f;
	for (int32 Segment = 0; Segment < MaxSegments && Elapsed < Duration; ++Segment)
	{
		const float DeltaTime = FMath::Min(Step, Duration - Elapsed);
		FVector NextVelocity = Velocity + Gravity * DeltaTime;
		if (Movement->MaxSpeed > 0.0f)
		{
			NextVelocity = NextVelocity.GetClampedToMaxSize(Movement->MaxSpeed);
		}
		const FVector NextPosition = Position + (Velocity + NextVelocity) * (0.5f * DeltaTime);
		if (Sweep(Position, NextPosition))
		{
			return SaveContact(); // Grenades process their first hit, regardless of bShouldBounce.
		}
		Position = NextPosition;
		Velocity = NextVelocity;
		Elapsed += DeltaTime;
	}
	return false;
}

bool AShooterWeapon::CalculateProjectileSpawnTransform(const FVector& TargetLocation, FTransform& OutTransform,
	EProjectileSpawnMode Mode) const
{
	// find the muzzle location
	const FVector MuzzleLoc = FirstPersonMesh->GetSocketLocation(MuzzleSocketName);

	// calculate the spawn location ahead of the muzzle
	FVector SpawnLoc = MuzzleLoc + ((TargetLocation - MuzzleLoc).GetSafeNormal() * MuzzleOffset);

	bool bClampedToView = false;
	FVector ViewForward = FVector::ZeroVector;
	// Resolve the actual player's view independently of weapon attachment.
	// A hand-animated muzzle can cross walls, ceilings or the floor too.
	// AI holders retain their original muzzle/aim behavior.
	const AMyFpsCharacter* PlayerCharacter = PawnOwner.IsValid() && Cast<APlayerController>(PawnOwner->GetController())
		                                         ? Cast<AMyFpsCharacter>(PawnOwner.Get())
		                                         : nullptr;
	if (PlayerCharacter)
	{
		const UCameraComponent* Camera = PlayerCharacter->GetFirstPersonCameraComponent();
		if (!IsValid(Camera))
		{
			UE_LOG(LogMyFps, Error, TEXT("%s: player has no camera for safe muzzle spawning."), *GetName());
			return false;
		}
		const AShooterProjectile* Defaults = ProjectileClass
			                                     ? ProjectileClass->GetDefaultObject<AShooterProjectile>()
			                                     : nullptr;
		const USphereComponent* Collision = Defaults ? Defaults->FindComponentByClass<USphereComponent>() : nullptr;
		if (!Collision)
		{
			UE_LOG(LogMyFps, Error, TEXT("%s: projectile has no sphere collision for safe muzzle spawning."),
			       *GetName());
			return false;
		}
		// Projectiles spawn with OverrideRootScale and unit scale; use the root
		// sphere's unscaled radius and actual collision responses, not a fixed size.
		const float Radius = Collision->GetUnscaledSphereRadius();
		FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(PlayerMuzzleObstruction), false);
		QueryParams.AddIgnoredActor(this);
		QueryParams.AddIgnoredActor(PawnOwner.Get());
		QueryParams.AddIgnoredActor(GetOwner());
		FHitResult Obstruction;
		const FVector ViewOrigin = Camera->GetComponentLocation();
		ViewForward = GetNetMode() != NM_Standalone ? PlayerCharacter->GetBaseAimRotation().Vector() : Camera->GetForwardVector();
		if (GetWorld()->SweepSingleByChannel(Obstruction, ViewOrigin, SpawnLoc, FQuat::Identity,
		                                     Collision->GetCollisionObjectType(), FCollisionShape::MakeSphere(Radius),
		                                     QueryParams,
		                                     FCollisionResponseParams(Collision->GetCollisionResponseToChannels())))
		{
			if (Obstruction.bStartPenetrating)
			{
				if (Mode == EProjectileSpawnMode::Fire)
				{
					UE_LOG(LogMyFps, Warning, TEXT("%s: no room at the player's view to spawn a projectile."), *GetName());
				}
				return false;
			}
			// The sweep verified sphere clearance at the view origin. Use that
			// on-axis origin in close quarters so the shot follows the crosshair,
			// rather than aiming sideways from an off-axis center near the wall.
			SpawnLoc = ViewOrigin;
			bClampedToView = true;
		}
	}

	// Preserve library variance for normal muzzle spawning, but aim directly at
	// the camera target when obstructed: random offsets can dwarf nearby targets.
	FVector AimDirection = bClampedToView || Mode == EProjectileSpawnMode::Predict
		                       ? TargetLocation - SpawnLoc
		                       : TargetLocation + (UKismetMathLibrary::RandomUnitVector() * AimVariance) - SpawnLoc;
	if (bClampedToView && (AimDirection.IsNearlyZero() || FVector::DotProduct(AimDirection, ViewForward) <= 0.0f))
	{
		AimDirection = ViewForward; // A near camera target must never fire backwards.
	}
	const FRotator AimRot = AimDirection.Rotation();

	// return the built transform
	OutTransform = FTransform(AimRot, SpawnLoc, FVector::OneVector);
	return true;
}

const TSubclassOf<UAnimInstance>& AShooterWeapon::GetFirstPersonAnimInstanceClass() const
{
	return FirstPersonAnimInstanceClass;
}

const TSubclassOf<UAnimInstance>& AShooterWeapon::GetThirdPersonAnimInstanceClass() const
{
	return ThirdPersonAnimInstanceClass;
}
