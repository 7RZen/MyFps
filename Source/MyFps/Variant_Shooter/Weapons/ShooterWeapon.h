// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ShooterWeaponHolder.h"
#include "Animation/AnimInstance.h"
#include "ShooterWeapon.generated.h"

class IShooterWeaponHolder;
class AShooterProjectile;
class USkeletalMeshComponent;
class UAnimMontage;
class UAnimInstance;

UENUM(BlueprintType)
enum class EShooterAmmoType : uint8
{
	Normal,
	Explosive
};

/**
 *  Base class for a simple first person shooter weapon
 *  Provides both first person and third person perspective meshes
 *  Handles ammo and firing logic
 *  Interacts with the weapon owner through the ShooterWeaponHolder interface
 */
UCLASS(abstract)
class MYFPS_API AShooterWeapon : public AActor
{
	GENERATED_BODY()

	/** First person perspective mesh */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Components", meta = (AllowPrivateAccess = "true"))
	USkeletalMeshComponent* FirstPersonMesh;

	/** Third person perspective mesh */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Components", meta = (AllowPrivateAccess = "true"))
	USkeletalMeshComponent* ThirdPersonMesh;

protected:
	/** Re-resolve the interface through a weak UObject reference before callbacks. */
	TWeakObjectPtr<AActor> HolderActor;
	IShooterWeaponHolder* GetWeaponOwner() const;
	bool CanFire() const;
	bool CanUseAmmo() const;
	void FinishReload();
	void NotifyAmmoOperation();
	void SetWeaponVisible(bool bVisible);

	/** Type of projectiles this weapon will shoot */
	UPROPERTY(EditAnywhere, Category="Ammo")
	TSubclassOf<AShooterProjectile> ProjectileClass;

	/** Number of bullets in a magazine */
	UPROPERTY(EditAnywhere, Category="Ammo", meta = (ClampMin = 0, ClampMax = 100))
	int32 MagazineSize = 10;

	/** Number of bullets in the current magazine */
	UPROPERTY(ReplicatedUsing=OnRep_CombatState)
	int32 CurrentBullets = 0;

	/** Legacy unlimited shots; manual magazine reload takes priority over this setting. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Replicated, Category="Ammo")
	bool bInfiniteAmmo = false;

	/** Opt-in finite clips/infinite reserves and alternate rounds. Overrides infinite shots. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Replicated, Category="Ammo")
	bool bManualMagazineReload = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Ammo", meta=(ClampMin="0.01", Units="s"))
	float BaseReloadTime = 2.0f;

	/** Used for alternate bullets; already-explosive projectiles retain their authored radius. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Ammo", meta=(ClampMin="1", Units="cm"))
	float AlternateExplosionRadius = 150.0f;

	UPROPERTY(Transient, ReplicatedUsing=OnRep_CombatState)
	EShooterAmmoType AmmoType = EShooterAmmoType::Normal;

	UPROPERTY(ReplicatedUsing=OnRep_CombatState)
	bool bReloading = false;
	UPROPERTY(Replicated)
	float ReloadEndTime = 0.0f;
	FTimerHandle ReloadTimer;
	/** Local request bookkeeping only, so focus loss before the reload acknowledgement still cancels it. */
	bool bReloadRequestPending = false;
	bool bReloadCancelRequested = false;

	/** Animation montage to play when firing this weapon */
	UPROPERTY(EditAnywhere, Category="Animation")
	UAnimMontage* FiringMontage;

	/** AnimInstance class to set for the first person character mesh when this weapon is active */
	UPROPERTY(EditAnywhere, Category="Animation")
	TSubclassOf<UAnimInstance> FirstPersonAnimInstanceClass;

	/** AnimInstance class to set for the third person character mesh when this weapon is active */
	UPROPERTY(EditAnywhere, Category="Animation")
	TSubclassOf<UAnimInstance> ThirdPersonAnimInstanceClass;

	/** Cone half-angle for variance while aiming */
	UPROPERTY(EditAnywhere, Category="Aim", meta = (ClampMin = 0, ClampMax = 90, Units = "Degrees"))
	float AimVariance = 0.0f;

	/** Amount of firing recoil to apply to the owner */
	UPROPERTY(EditAnywhere, Category="Aim", meta = (ClampMin = 0, ClampMax = 100))
	float FiringRecoil = 0.0f;

	/** Name of the first person muzzle socket where projectiles will spawn */
	UPROPERTY(EditAnywhere, Category="Aim")
	FName MuzzleSocketName;

	/** Distance ahead of the muzzle that bullets will spawn at */
	UPROPERTY(EditAnywhere, Category="Aim", meta = (ClampMin = 0, ClampMax = 1000, Units = "cm"))
	float MuzzleOffset = 10.0f;

	/** If true, this weapon will automatically fire at the refire rate */
	UPROPERTY(EditAnywhere, Category="Refire")
	bool bFullAuto = false;

	/** Time between shots for this weapon. Affects both full auto and semi auto modes */
	UPROPERTY(EditAnywhere, Category="Refire", meta = (ClampMin = 0, ClampMax = 5, Units = "s"))
	float RefireRate = 0.5f;

	/** Game time of last shot fired, used to enforce refire rate on semi auto */
	double TimeOfLastShot = -DBL_MAX;

	/** If true, the weapon is currently firing */
	bool bIsFiring = false;
	UPROPERTY(ReplicatedUsing=OnRep_CombatState)
	bool bIsActive = true;

	/** Timer to handle full auto refiring */
	FTimerHandle RefireTimer;

	/** Cast pawn pointer to the owner for AI perception system interactions */
	TWeakObjectPtr<APawn> PawnOwner;

	/** Loudness of the shot for AI perception system interactions */
	UPROPERTY(EditAnywhere, Category="Perception", meta = (ClampMin = 0, ClampMax = 100))
	float ShotLoudness = 1.0f;

	/** Max range of shot AI perception noise */
	UPROPERTY(EditAnywhere, Category="Perception", meta = (ClampMin = 0, ClampMax = 100000, Units = "cm"))
	float ShotNoiseRange = 300.0f;

	/** Tag to apply to noise generated by shooting this weapon */
	UPROPERTY(EditAnywhere, Category="Perception")
	FName NoiseOwnerTag = FName("Shot");

public:
	/** Constructor */
	AShooterWeapon();
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void OnRep_Owner() override;

	/** Idempotent attachment/visibility restoration, including late owner/inventory resolution. */
	void RefreshPresentation();

protected:
	UFUNCTION()
	void OnRep_CombatState();

	UFUNCTION(Server, Reliable)
	void ServerSetFiring(bool bFiring);

	UFUNCTION(Server, Reliable)
	void ServerAmmoOperation(uint8 Operation);

	UFUNCTION(NetMulticast, Unreliable)
	void MulticastShot();

	/** Bounds alternate-ammo request spam without allowing clients to reset shot cadence. */
	double LastAmmoToggleTime = -DBL_MAX;
	/** Gameplay initialization */
	virtual void BeginPlay() override;

	/** Gameplay Cleanup */
	virtual void EndPlay(EEndPlayReason::Type EndPlayReason) override;

	/** Called when the weapon's owner is destroyed */
	UFUNCTION()
	void OnOwnerDestroyed(AActor* DestroyedActor);

public:
	/** Activates this weapon and gets it ready to fire */
	void ActivateWeapon(const FName& OwnerTag);

	/** Deactivates this weapon */
	void DeactivateWeapon();

	/** Start firing this weapon */
	void StartFiring();

	/** Stop firing this weapon */
	void StopFiring();

protected:
	/** Fire the weapon */
	virtual void Fire();

	/** Called when the refire rate time has passed while shooting semi auto weapons */
	void FireCooldownExpired();

	/** Fire a projectile towards the target location */
	virtual bool FireProjectile(const FVector& TargetLocation);

	/** Prediction never consumes spread RNG or logs an expected blocked-view warning. */
	enum class EProjectileSpawnMode : uint8 { Fire, Predict };

	/** Returns false if the player's view already overlaps a projectile blocker. */
	bool CalculateProjectileSpawnTransform(const FVector& TargetLocation, FTransform& OutTransform,
		EProjectileSpawnMode Mode = EProjectileSpawnMode::Fire) const;

	/** Invalid asset configuration should be reported once, not every HUD paint. */
	mutable bool bLoggedAimPredictionError = false;

public:
	/**
	 * Nominal (no random spread) first swept-sphere contact for the equipped armed player's projectile.
	 * Uses the current scene (no future target motion), at most 10 seconds or the shorter authored lifespan.
	 * False clears OutHit: no contact in that horizon, blocked spawn, or unavailable prediction.
	 */
	UFUNCTION(BlueprintPure, Category="Weapon|Aim")
	bool PredictProjectileImpact(FHitResult& OutHit) const;

	/** Returns the first person mesh */
	UFUNCTION(BlueprintPure, Category="Weapon")
	USkeletalMeshComponent* GetFirstPersonMesh() const { return FirstPersonMesh; };

	/** Returns the third person mesh */
	UFUNCTION(BlueprintPure, Category="Weapon")
	USkeletalMeshComponent* GetThirdPersonMesh() const { return ThirdPersonMesh; };

	/** Returns the first person anim instance class */
	const TSubclassOf<UAnimInstance>& GetFirstPersonAnimInstanceClass() const;

	/** Returns the third person anim instance class */
	const TSubclassOf<UAnimInstance>& GetThirdPersonAnimInstanceClass() const;

	/** Returns the magazine size */
	UFUNCTION(BlueprintPure, Category="Weapon|Ammo")
	int32 GetMagazineSize() const { return MagazineSize; };

	/** Returns the current bullet count */
	UFUNCTION(BlueprintPure, Category="Weapon|Ammo")
	int32 GetBulletCount() const { return CurrentBullets; }

	UFUNCTION(BlueprintCallable, Category="Weapon|Ammo")
	void SetManualMagazineReload(bool bEnabled);

	UFUNCTION(BlueprintPure, Category="Weapon|Ammo")
	bool UsesManualMagazineReload() const { return bManualMagazineReload; }

	UFUNCTION(BlueprintPure, Category="Weapon|Ammo")
	bool HasInfiniteReserveAmmo() const { return bManualMagazineReload || bInfiniteAmmo; }

	UFUNCTION(BlueprintCallable, Category="Weapon|Ammo")
	bool StartReload();

	UFUNCTION(BlueprintCallable, Category="Weapon|Ammo")
	void CancelReload();

	UFUNCTION(BlueprintCallable, Category="Weapon|Ammo")
	bool ToggleAmmoType();

	UFUNCTION(BlueprintPure, Category="Weapon|Ammo")
	EShooterAmmoType GetAmmoType() const { return AmmoType; }

	UFUNCTION(BlueprintPure, Category="Weapon|Ammo")
	bool IsReloading() const { return bReloading; }

	UFUNCTION(BlueprintPure, Category="Weapon|Ammo")
	float GetReloadTime() const { return FMath::Max(BaseReloadTime, 0.01f) * (AmmoType == EShooterAmmoType::Explosive ? 2.0f : 1.0f); }

	UFUNCTION(BlueprintPure, Category="Weapon|Ammo")
	float GetReloadRemainingTime() const;

	UFUNCTION(BlueprintCallable, Category="Weapon|Ammo")
	void SetInfiniteAmmo(bool bEnabled) { if (HasAuthority()) { bInfiniteAmmo = bEnabled; } }

	UFUNCTION(BlueprintPure, Category="Weapon|Ammo")
	bool HasInfiniteAmmo() const { return bInfiniteAmmo; }

	UFUNCTION(BlueprintPure, Category="Weapon")
	bool IsWeaponActive() const { return bIsActive; }

	bool IsFiring() const { return bIsFiring; }
	float GetRefireRate() const { return FMath::Max(RefireRate, 0.001f) * (AmmoType == EShooterAmmoType::Explosive ? 0.5f : 1.0f); }
	bool IsFullAuto() const { return bFullAuto; }
};
