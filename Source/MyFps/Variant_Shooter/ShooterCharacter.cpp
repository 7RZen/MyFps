// Copyright Epic Games, Inc. All Rights Reserved.


#include "ShooterCharacter.h"
#include "ShooterWeapon.h"
#include "EnhancedInputComponent.h"
#include "Components/InputComponent.h"
#include "Components/PawnNoiseEmitterComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "Camera/CameraComponent.h"
#include "TimerManager.h"
#include "ShooterGameMode.h"
#include "MyFps.h"
#include "Net/UnrealNetwork.h"
#include "MyFpsNetworkGameMode.h"
#include "GameFramework/Controller.h"

AShooterCharacter::AShooterCharacter()
{
	bReplicates = true;
	SetReplicateMovement(true);
	// create the noise emitter component
	PawnNoiseEmitter = CreateDefaultSubobject<UPawnNoiseEmitterComponent>(TEXT("Pawn Noise Emitter"));

	// configure movement
	GetCharacterMovement()->RotationRate = FRotator(0.0f, 600.0f, 0.0f);
}

void AShooterCharacter::BeginPlay()
{
	Super::BeginPlay();
	if (HasAuthority() && GetNetMode() != NM_Standalone)
	{
		SetReplicates(true);
		SetReplicateMovement(true);
	}
	if (GetNetMode() == NM_DedicatedServer)
	{
		// Authoritative camera/muzzle sockets must not depend on being rendered.
		GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		GetFirstPersonMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	}

	// reset HP to max
	if (HasAuthority()) { CurrentHP = MaxHP; }

	// update the HUD
	OnRep_Health();
}

void AShooterCharacter::PossessedBy(AController* NewController)
{
	if (HasAuthority() && GetNetMode() != NM_Standalone && NewController && NewController->IsPlayerController())
	{
		Tags.AddUnique(PlayerTag); // Before controller possession delegates/objective tag-ownership snapshots.
	}
	Super::PossessedBy(NewController);
}

void AShooterCharacter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AShooterCharacter, CurrentHP);
	DOREPLIFETIME(AShooterCharacter, bDead);
	DOREPLIFETIME(AShooterCharacter, CurrentWeapon);
	DOREPLIFETIME_CONDITION(AShooterCharacter, OwnedWeapons, COND_OwnerOnly);
}

bool AShooterCharacter::IsEquippedWeapon(const AShooterWeapon* Weapon) const
{
	return !IsDead() && Controller && CurrentWeapon == Weapon && OwnedWeapons.Contains(Weapon);
}

void AShooterCharacter::OnRep_Inventory()
{
	for (AShooterWeapon* Weapon : OwnedWeapons)
	{
		if (IsValid(Weapon)) { Weapon->RefreshPresentation(); }
	}
	if (IsValid(CurrentWeapon)) { CurrentWeapon->RefreshPresentation(); }
}

void AShooterCharacter::OnRep_Health()
{
	if (bDead) { ApplyDeathPresentation(); }
	OnDamaged.Broadcast(MaxHP > 0.0f ? FMath::Clamp(CurrentHP / MaxHP, 0.0f, 1.0f) : 0.0f);
}

void AShooterCharacter::EndPlay(EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RespawnTimer);
	}
	// OnDestroyed alone does not cover level removal/EndPlay.
	for (AShooterWeapon* Weapon : OwnedWeapons)
	{
		if (IsValid(Weapon))
		{
			Weapon->DeactivateWeapon();
			if (HasAuthority()) { Weapon->Destroy(); }
		}
	}
	CurrentWeapon = nullptr;
	OwnedWeapons.Reset();
	Super::EndPlay(EndPlayReason);
}

void AShooterCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	// base class handles move, aim and jump inputs
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	// Set up action bindings
	if (UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent);
		EnhancedInputComponent && bUseTemplateWeaponInput)
	{
		if (FireAction)
		{
			EnhancedInputComponent->BindAction(FireAction, ETriggerEvent::Started, this,
			                                   &AShooterCharacter::DoStartFiring);
			EnhancedInputComponent->BindAction(FireAction, ETriggerEvent::Completed, this,
			                                   &AShooterCharacter::DoStopFiring);
			EnhancedInputComponent->BindAction(FireAction, ETriggerEvent::Canceled, this,
			                                   &AShooterCharacter::DoStopFiring);
		}
		if (SwitchWeaponAction)
		{
			EnhancedInputComponent->BindAction(SwitchWeaponAction, ETriggerEvent::Triggered, this,
			                                   &AShooterCharacter::DoSwitchWeapon);
		}
	}
}

float AShooterCharacter::TakeDamage(float Damage, const struct FDamageEvent& DamageEvent, AController* EventInstigator,
                                    AActor* DamageCauser)
{
	// ignore if already dead
	if (!HasAuthority() || GetNetMode() == NM_Client || IsDead() || !FMath::IsFinite(Damage) || Damage <= 0.0f)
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

	// update the HUD
	OnDamaged.Broadcast(FMath::Max(0.0f, CurrentHP / MaxHP));

	return Damage;
}

void AShooterCharacter::DoAim(float Yaw, float Pitch)
{
	// only route inputs if the character is not dead
	if (!IsDead())
	{
		Super::DoAim(Yaw, Pitch);
	}
}

void AShooterCharacter::DoMove(float Right, float Forward)
{
	// only route inputs if the character is not dead
	if (!IsDead())
	{
		Super::DoMove(Right, Forward);
	}
}

void AShooterCharacter::DoJumpStart()
{
	// only route inputs if the character is not dead
	if (!IsDead())
	{
		Super::DoJumpStart();
	}
}

void AShooterCharacter::DoJumpEnd()
{
	// only route inputs if the character is not dead
	if (!IsDead())
	{
		Super::DoJumpEnd();
	}
}

void AShooterCharacter::DoStartFiring()
{
	// fire the current weapon
	if (IsValid(CurrentWeapon) && !IsDead())
	{
		CurrentWeapon->StartFiring();
	}
}

void AShooterCharacter::DoStopFiring()
{
	// stop firing the current weapon
	if (IsValid(CurrentWeapon))
	{
		CurrentWeapon->StopFiring();
	}
}

void AShooterCharacter::DoSwitchWeapon()
{
	if (!HasAuthority())
	{
		if (IsLocallyControlled()) { ServerSwitchWeapon(); }
		return;
	}
	OwnedWeapons.RemoveAll([](const TObjectPtr<AShooterWeapon>& Weapon) { return !IsValid(Weapon); });
	// ensure we have at least two weapons two switch between
	if (OwnedWeapons.Num() > 1 && !IsDead())
	{
		// deactivate the old weapon
		if (IsValid(CurrentWeapon))
		{
			CurrentWeapon->DeactivateWeapon();
		}

		// find the index of the current weapon in the owned list
		int32 WeaponIndex = OwnedWeapons.Find(CurrentWeapon);

		// is this the last weapon?
		if (WeaponIndex == OwnedWeapons.Num() - 1)
		{
			// loop back to the beginning of the array
			WeaponIndex = 0;
		}
		else
		{
			// select the next weapon index
			++WeaponIndex;
		}

		// set the new weapon as current
		CurrentWeapon = OwnedWeapons[WeaponIndex];

		// activate the new weapon
		CurrentWeapon->ActivateWeapon(PlayerTag);
	}
}

void AShooterCharacter::ServerSwitchWeapon_Implementation()
{
	DoSwitchWeapon();
}

void AShooterCharacter::AttachWeaponMeshes(AShooterWeapon* Weapon)
{
	const FAttachmentTransformRules AttachmentRule(EAttachmentRule::SnapToTarget, false);

	// attach the weapon actor
	Weapon->AttachToActor(this, AttachmentRule);

	// attach the weapon meshes
	Weapon->GetFirstPersonMesh()->AttachToComponent(GetFirstPersonMesh(), AttachmentRule, FirstPersonWeaponSocket);
	Weapon->GetThirdPersonMesh()->AttachToComponent(GetMesh(), AttachmentRule, ThirdPersonWeaponSocket);
}

void AShooterCharacter::PlayFiringMontage(UAnimMontage* Montage)
{
	// stub
}

void AShooterCharacter::AddWeaponRecoil(float Recoil)
{
	// apply the recoil as pitch input
	AddControllerPitchInput(Recoil);
}

void AShooterCharacter::UpdateWeaponHUD(int32 CurrentAmmo, int32 MagazineSize)
{
	OnBulletCountUpdated.Broadcast(MagazineSize, CurrentAmmo);
}

FVector AShooterCharacter::GetWeaponTargetLocation()
{
	// trace ahead from the camera viewpoint
	FHitResult OutHit;

	const FVector Start = GetFirstPersonCameraComponent()->GetComponentLocation();
	const FVector End = Start + ((GetNetMode() != NM_Standalone ? GetBaseAimRotation().Vector()
		: GetFirstPersonCameraComponent()->GetForwardVector()) * MaxAimDistance);

	FCollisionQueryParams QueryParams;
	QueryParams.AddIgnoredActor(this);

	GetWorld()->LineTraceSingleByChannel(OutHit, Start, End, ECC_Visibility, QueryParams);

	// return either the impact point or the trace end
	return OutHit.bBlockingHit ? OutHit.ImpactPoint : OutHit.TraceEnd;
}

void AShooterCharacter::AddWeaponClass(const TSubclassOf<AShooterWeapon>& WeaponClass)
{
	if (!HasAuthority() || GetNetMode() == NM_Client || bDead) { return; }
	if (!WeaponClass || !GetWorld())
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: cannot add a null weapon class or spawn without a world."), *GetName());
		return;
	}
	// do we already own this weapon?
	AShooterWeapon* OwnedWeapon = FindWeaponOfType(WeaponClass);

	if (!OwnedWeapon)
	{
		// spawn the new weapon
		FActorSpawnParameters SpawnParams;
		SpawnParams.Owner = this;
		SpawnParams.Instigator = this;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		SpawnParams.TransformScaleMethod = ESpawnActorScaleMethod::MultiplyWithRoot;

		AShooterWeapon* AddedWeapon = GetWorld()->SpawnActor<AShooterWeapon>(
			WeaponClass, GetActorTransform(), SpawnParams);

		if (IsValid(AddedWeapon))
		{
			// add the weapon to the owned list
			OwnedWeapons.Add(AddedWeapon);

			// if we have an existing weapon, deactivate it
			if (IsValid(CurrentWeapon))
			{
				CurrentWeapon->DeactivateWeapon();
			}

			// switch to the new weapon
			CurrentWeapon = AddedWeapon;
			CurrentWeapon->ActivateWeapon(PlayerTag);
		}
		else
		{
			UE_LOG(LogMyFps, Error, TEXT("%s: failed to spawn weapon %s."), *GetName(),
			       *GetNameSafe(WeaponClass.Get()));
		}
	}
}

void AShooterCharacter::OnWeaponActivated(AShooterWeapon* Weapon)
{
	// update the bullet counter
	OnBulletCountUpdated.Broadcast(Weapon->GetMagazineSize(), Weapon->GetBulletCount());

	// set the character mesh AnimInstances
	GetFirstPersonMesh()->SetAnimInstanceClass(Weapon->GetFirstPersonAnimInstanceClass());
	GetMesh()->SetAnimInstanceClass(Weapon->GetThirdPersonAnimInstanceClass());
}

void AShooterCharacter::OnWeaponDeactivated(AShooterWeapon* Weapon)
{
	// unused
}

void AShooterCharacter::OnSemiWeaponRefire()
{
	// unused
}

AShooterWeapon* AShooterCharacter::FindWeaponOfType(TSubclassOf<AShooterWeapon> WeaponClass) const
{
	// check each owned weapon
	for (AShooterWeapon* Weapon : OwnedWeapons)
	{
		if (IsValid(Weapon) && WeaponClass && Weapon->IsA(WeaponClass))
		{
			return Weapon;
		}
	}

	// weapon not found
	return nullptr;
}

void AShooterCharacter::Die()
{
	if (!HasAuthority() || bDead) { return; }
	bDead = true;
	// deactivate the weapon
	if (IsValid(CurrentWeapon))
	{
		CurrentWeapon->DeactivateWeapon();
	}

	// increment the team score
	if (AShooterGameMode* GM = Cast<AShooterGameMode>(GetWorld()->GetAuthGameMode()))
	{
		GM->IncrementTeamScore(TeamByte);
	}

	ApplyDeathPresentation();
	ForceNetUpdate();

	// Only the authoritative pawn owns the death delay. Network GameMode owns replacement.
	GetWorld()->GetTimerManager().SetTimer(RespawnTimer, this, &AShooterCharacter::OnRespawn,
		FMath::Max(RespawnTime, 0.01f), false);
}

void AShooterCharacter::ApplyDeathPresentation()
{
	if (bDeathPresented) { return; }
	bDeathPresented = true;
	// grant the death tag to the character
	Tags.AddUnique(DeathTag);

	// stop character movement
	GetCharacterMovement()->StopMovementImmediately();
	GetCharacterMovement()->DisableMovement();

	// disable collision
	GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	// disable controls
	DisableInput(nullptr);

	// reset the bullet counter UI
	OnBulletCountUpdated.Broadcast(0, 0);

	// call the BP handler
	BP_OnDeath();

}

void AShooterCharacter::OnRespawn()
{
	if (!HasAuthority()) { return; }
	if (AMyFpsNetworkGameMode* GM = GetWorld()->GetAuthGameMode<AMyFpsNetworkGameMode>())
	{
		GM->RespawnPlayer(this);
		return;
	}
	// destroy the character to force the PC to respawn
	Destroy();
}

bool AShooterCharacter::IsDead() const
{
	// the character is dead if their current HP drops to zero
	return bDead || CurrentHP <= 0.0f;
}

void AShooterCharacter::SetTeam(uint8 Team)
{
	TeamByte = Team;
}
