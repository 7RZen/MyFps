#pragma once

#include "CoreMinimal.h"
#include "Variant_Shooter/ShooterCharacter.h"
#include "ArmedFpsCharacter.generated.h"

class UInputMappingContext;
class UEnhancedInputComponent;
class UEnhancedInputLocalPlayerSubsystem;
class UFpsWeaponStatusWidget;
class UWidgetComponent;

/** Relative weapon mesh transforms; never changes the player's model/camera. */
USTRUCT(BlueprintType)
struct MYFPS_API FArmedWeaponPresentation
{
	GENERATED_BODY()

	/** Legacy serialized camera offset; deliberately unused by hand attachment. */
	UPROPERTY(meta=(DeprecatedProperty, DeprecationMessage="Use FirstPersonHandTransform in weapon socket space."))
	FTransform FirstPersonCameraTransform = FTransform(FRotator(0, -90, 0), FVector(35, 15, -15));

	/** Fine tuning relative to the authored Weapon socket, not the camera or hand bone. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Weapons",
		meta=(DisplayName="First Person Socket-Space Transform"))
	FTransform FirstPersonHandTransform = FTransform::Identity;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Weapons")
	FTransform ThirdPersonHandTransform = FTransform(FRotator(9, 84.276, 0), FVector(-6.951, 3.205, -1.493));

	/** IK goal only: camera-space weapon pose (+Y barrel, +Z up). Never reattaches the gun. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Weapons|Aim")
	FTransform AimWeaponCameraTransform = FTransform(FRotator(0, -90, 0), FVector(35, 8, -20));
};

/** Quantum-compatible player using the shooter library's inventory/projectiles. */
UCLASS()
class MYFPS_API AArmedFpsCharacter : public AShooterCharacter
{
	GENERATED_BODY()

public:
	AArmedFpsCharacter();
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Fixed slot order: 0 pistol, 1 rifle, 2 grenade launcher (keys 1/2/3). */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons|Loadout", meta=(EditFixedSize))
	TArray<TSubclassOf<AShooterWeapon>> StartingWeaponClasses;

	/** Legacy unlimited-shot policy for non-manual weapons. Armed clips override it and always have infinite reserves. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons|Loadout",
		meta=(DisplayName="Legacy Infinite Shots (Non-Manual Weapons Only)"))
	bool bInfiniteStartingAmmo = true;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons|Ammo", meta=(ClampMin="0.01", Units="s"))
	float AmmoToggleHoldTime = 0.5f;

	/** Weapon-owned ammo operations notify the input owner to require a fresh trigger. */
	void OnWeaponAmmoOperation(AShooterWeapon* Weapon);
	void ValidateWeaponAmmoInput();

	/** Matches StartingWeaponClasses; FP relative to FirstPersonWeaponSocket, TP to ThirdPersonWeaponSocket. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons|Presentation", meta=(EditFixedSize))
	TArray<FArmedWeaponPresentation> WeaponSlotPresentation;

	UFUNCTION(BlueprintCallable, Category="Weapons")
	bool SelectWeaponSlot(int32 Slot);

	UFUNCTION(BlueprintPure, Category="Weapons")
	int32 GetCurrentWeaponSlot() const;

	UFUNCTION(BlueprintPure, Category="Weapons")
	AShooterWeapon* GetWeaponInSlot(int32 Slot) const;

	UFUNCTION(BlueprintPure, Category="Weapons")
	AShooterWeapon* GetEquippedWeapon() const { return CurrentWeapon; }

	UFUNCTION(BlueprintPure, Category="Weapons")
	int32 GetOwnedWeaponCount() const { return OwnedWeapons.Num(); }

	UFUNCTION(BlueprintPure, Category="Health")
	float GetCurrentHealth() const { return CurrentHP; }

	UFUNCTION(BlueprintPure, Category="Health")
	float GetMaxHealth() const { return MaxHP; }

	/** Local presentation only. Tab never gates movement or weapon controls. */
	UFUNCTION(BlueprintPure, Category="Wrist Computer")
	bool IsWristComputerRaised() const { return bWristComputerRaised; }

	/** Exposes the physical mount for inspection/calibration, not a viewport HUD. */
	UFUNCTION(BlueprintPure, Category="Wrist Computer")
	UWidgetComponent* GetWristComputerComponent() const { return WristComputerComponent; }

	/** Mount correction in the reference screen frame (+X dorsal, +Y toward elbow).
	 * Native mounting derives that frame from lowerarm_l/hand_l, not assumed bone axes.
	 * Translation/rotation only; the display is fixed at 16 x 9 cm. */
	UPROPERTY(EditDefaultsOnly, Category="Wrist Computer")
	FTransform WristComputerMountCorrection = FTransform::Identity;

	/** Desired screen pose in view space. +X is the screen normal (toward the viewer); scale is ignored. */
	UPROPERTY(EditDefaultsOnly, Category="Wrist Computer")
	FTransform WristComputerRaisedScreenTransform = FTransform(FRotator(0, 180, 0), FVector(38, -14, -3));

	UPROPERTY(EditDefaultsOnly, Category="Wrist Computer", meta=(ClampMin="0.1", ClampMax="60"))
	float WristComputerTransitionSpeed = 12.0f;

	/** Plain body-component-space snapshot; all UObject access stays on the game thread. */
	bool GetWristComputerArmTarget(FTransform& OutForearm, FTransform& OutHandLocal) const;

	UFUNCTION(BlueprintPure, Category="Weapons")
	bool IsWeaponHolstered() const { return bWeaponHolstered; }

	/** Retains the selected weapon; drawing requires usable player controls and fresh fire/aim presses. */
	UFUNCTION(BlueprintCallable, Category="Weapons")
	void SetWeaponHolstered(bool bHolstered);

	UFUNCTION(BlueprintCallable, Category="Weapons")
	void ToggleWeaponHolstered();

	UFUNCTION(BlueprintPure, Category="Weapons|Aim")
	bool IsAiming() const;

	/** Hold semantics; false always releases. Subject to the same input gates as firing. */
	UFUNCTION(BlueprintCallable, Category="Weapons|Aim")
	void SetAiming(bool bAiming);

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons|Aim", meta=(ClampMin="0.1", ClampMax="60"))
	float AimTransitionSpeed = 12.0f;

	/** Game-thread snapshot for the native animation proxy, in body component space. */
	bool GetAimHandTarget(FTransform& OutHand, FVector& OutElbow) const;

	virtual void AddWeaponClass(const TSubclassOf<AShooterWeapon>& WeaponClass) override;
	virtual void AttachWeaponMeshes(AShooterWeapon* Weapon) override;
	virtual void OnWeaponActivated(AShooterWeapon* Weapon) override;
	virtual void OnWeaponDeactivated(AShooterWeapon* Weapon) override;
	virtual void DoStartFiring() override;
	virtual void DoStopFiring() override;
	virtual void DoSwitchWeapon() override;
	virtual void PawnClientRestart() override;
	virtual void UnPossessed() override;
	virtual void DisableInput(APlayerController* PlayerController) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(EEndPlayReason::Type EndPlayReason) override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

private:
	UFUNCTION(Server, Reliable)
	void ServerSelectWeaponSlot(int32 Slot);

	UFUNCTION(Server, Reliable)
	void ServerSetHolstered(bool bHolstered);

	UFUNCTION()
	void OnRep_Holstered();

	UFUNCTION()
	void OnRep_StartingWeapons();

	bool CanUseWeaponInput() const;
	void CreateWeaponInput();
	void InstallWeaponContext();
	void RemoveWeaponContext();
	void ClearWeaponBindings();
	void ResetWeaponInput();
	void ResetLocalInput();
	void ResetWristComputer();
	void WristComputerStarted();
	void WristComputerReleased();
	void ReconcileWristComputer();
	bool CanUseWristComputer() const;
	bool WasWristInputFlushed() const;
	bool ConfigureWristComputerMount();
	void SetWristComputerRaised(bool bRaised);
	void ResetFireInput();
	void ResetAimInput();
	void ResetReloadInput();
	void ClearReloadGesture();
	void ReloadStarted();
	void ReloadCompleted();
	void ReloadCanceled();
	void ReloadHoldExpired();
	bool WasReloadInputFlushed() const;
	void CreateWeaponStatusWidget();
	void RemoveWeaponStatusWidget();
	void FireStarted();
	void FireReleased();
	void AimStarted();
	void AimReleased();
	void SelectPistol();
	void SelectRifle();
	void SelectLauncher();

	UFUNCTION()
	void ReconcileWeaponInput(float DeltaSeconds, FVector OldLocation, FVector OldVelocity);

	UFUNCTION()
	void WeaponMappingsRebuilt();

	UFUNCTION()
	void WeaponMappingRemoved(const UInputMappingContext* MappingContext);

	UPROPERTY(Transient, ReplicatedUsing=OnRep_StartingWeapons)
	TArray<TObjectPtr<AShooterWeapon>> StartingWeapons;

	UPROPERTY(Transient)
	TObjectPtr<UInputMappingContext> WeaponInputContext;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> WeaponFireAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> WeaponAimAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> WeaponHolsterAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> WeaponReloadAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> WristComputerAction;

	UPROPERTY(VisibleAnywhere, Category="Wrist Computer")
	TObjectPtr<UWidgetComponent> WristComputerComponent;

	UPROPERTY(Transient)
	TObjectPtr<UFpsWeaponStatusWidget> WeaponStatusWidget;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UInputAction>> WeaponSelectionActions;

	TWeakObjectPtr<UEnhancedInputLocalPlayerSubsystem> WeaponInputSubsystem;
	TWeakObjectPtr<UEnhancedInputComponent> BoundWeaponInput;
	TArray<uint32> WeaponBindingHandles;
	FDelegateHandle WeaponDeactivationHandle;
	FDelegateHandle WeaponBackgroundHandle;
	bool bLoadoutInitialized = false;
	bool bFireHeld = false;
	bool bFireFromInput = false;
	bool bRequireFireRelease = false;
	bool bInitialMappingNotificationPending = false;
	bool bAimRequested = false;
	bool bAimFromInput = false;
	bool bRequireAimRelease = false;
	bool bSwitchingWeapon = false;
	UPROPERTY(ReplicatedUsing=OnRep_Holstered)
	bool bWeaponHolstered = false;
	TWeakObjectPtr<AShooterWeapon> ReloadGestureWeapon;
	FTimerHandle ReloadGestureTimer;
	double ReloadGestureStartTime = 0;
	bool bReloadHeld = false;
	bool bReloadConsumed = false;
	bool bRequireReloadRelease = false;
	FTransform WristComputerBoneMount = FTransform::Identity;
	bool bWristMountValid = false;
	bool bLoggedWristMountError = false;
	bool bWristComputerRaised = false;
	bool bWristPressHeld = false;
	bool bRequireWristRelease = false;
};
