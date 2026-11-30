#pragma once

#include "CoreMinimal.h"
#include "Variant_Shooter/ShooterCharacter.h"
#include "ArmedFpsCharacter.generated.h"

class UInputMappingContext;
class UEnhancedInputComponent;
class UEnhancedInputLocalPlayerSubsystem;

/** Relative weapon mesh transforms; never changes the player's model/camera. */
USTRUCT(BlueprintType)
struct MYFPS_API FArmedWeaponPresentation
{
	GENERATED_BODY()

	/** Legacy serialized camera offset; deliberately unused by hand attachment. */
	UPROPERTY(meta=(DeprecatedProperty, DeprecationMessage="Use FirstPersonHandTransform in weapon socket space."))
	FTransform FirstPersonCameraTransform = FTransform(FRotator(0, -90, 0), FVector(35, 15, -15));

	/** Fine tuning relative to the authored Weapon socket, not the camera or hand bone. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Weapons", meta=(DisplayName="First Person Socket-Space Transform"))
	FTransform FirstPersonHandTransform = FTransform::Identity;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Weapons")
	FTransform ThirdPersonHandTransform = FTransform(FRotator(9, 84.276, 0), FVector(-6.951, 3.205, -1.493));
};

/** Quantum-compatible player using the shooter library's inventory/projectiles. */
UCLASS()
class MYFPS_API AArmedFpsCharacter : public AShooterCharacter
{
	GENERATED_BODY()

public:
	AArmedFpsCharacter();

	/** Fixed slot order: 0 pistol, 1 rifle, 2 grenade launcher (keys 1/2/3). */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons|Loadout", meta=(EditFixedSize))
	TArray<TSubclassOf<AShooterWeapon>> StartingWeaponClasses;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons|Loadout")
	bool bInfiniteStartingAmmo = true;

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
	bool CanUseWeaponInput() const;
	void CreateWeaponInput();
	void InstallWeaponContext();
	void RemoveWeaponContext();
	void ClearWeaponBindings();
	void ResetWeaponInput();
	void FireStarted();
	void FireReleased();
	void SelectPistol();
	void SelectRifle();
	void SelectLauncher();

	UFUNCTION()
	void ReconcileWeaponInput(float DeltaSeconds, FVector OldLocation, FVector OldVelocity);

	UFUNCTION()
	void WeaponMappingsRebuilt();

	UFUNCTION()
	void WeaponMappingRemoved(const UInputMappingContext* MappingContext);

	UPROPERTY(Transient)
	TArray<TObjectPtr<AShooterWeapon>> StartingWeapons;

	UPROPERTY(Transient)
	TObjectPtr<UInputMappingContext> WeaponInputContext;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> WeaponFireAction;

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
};
