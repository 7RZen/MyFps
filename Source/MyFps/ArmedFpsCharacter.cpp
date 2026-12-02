#include "ArmedFpsCharacter.h"
#include "MyFps.h"
#include "Variant_Shooter/Weapons/ShooterWeapon.h"
#include "Components/SkeletalMeshComponent.h"
#include "Camera/CameraComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "Engine/LocalPlayer.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Misc/CoreDelegates.h"
#include "TimerManager.h"
#include "Engine/GameViewportClient.h"
#include "Variant_Shooter/UI/FpsWeaponStatusWidget.h"

AArmedFpsCharacter::AArmedFpsCharacter()
{
	bUseTemplateWeaponInput = false;
	FirstPersonWeaponSocket = TEXT("Weapon");
	ThirdPersonWeaponSocket = TEXT("hand_r");
	StartingWeaponClasses.SetNum(3);
	WeaponSlotPresentation.SetNum(3);
}

void AArmedFpsCharacter::BeginPlay()
{
	// Older saved player Blueprints may retain the template socket, which does
	// not exist on Quantum. Migrate that name without changing authored offsets.
	if (FirstPersonWeaponSocket == TEXT("HandGrip_R"))
	{
		FirstPersonWeaponSocket = TEXT("Weapon");
	}
	Super::BeginPlay();
	StartingWeapons.SetNum(3);
	if (!bLoadoutInitialized)
	{
		bLoadoutInitialized = true;
		// Resolve defaults only on the live pawn, never while constructing the
		// native CDO. Preserve all designer-configured classes before spawning.
		if (StartingWeaponClasses.Num() < 3)
		{
			StartingWeaponClasses.SetNum(3);
		}
		const TCHAR* DefaultWeaponPaths[] =
		{
			TEXT("/Game/Variant_Shooter/Blueprints/Pickups/Weapons/BP_ShooterWeapon_Pistol.BP_ShooterWeapon_Pistol_C"),
			TEXT("/Game/Variant_Shooter/Blueprints/Pickups/Weapons/BP_ShooterWeapon_Rifle.BP_ShooterWeapon_Rifle_C"),
			TEXT(
				"/Game/Variant_Shooter/Blueprints/Pickups/Weapons/BP_ShooterWeapon_GrenadeLauncher.BP_ShooterWeapon_GrenadeLauncher_C")
		};
		for (int32 Slot = 0; Slot < 3; ++Slot)
		{
			if (!StartingWeaponClasses[Slot])
			{
				StartingWeaponClasses[Slot] = LoadClass<AShooterWeapon>(nullptr, DefaultWeaponPaths[Slot]);
			}
		}
		for (int32 Slot = 0; Slot < 3; ++Slot)
		{
			if (!StartingWeaponClasses.IsValidIndex(Slot) || !StartingWeaponClasses[Slot])
			{
				UE_LOG(LogMyFps, Error, TEXT("%s: missing starting weapon in slot %d."), *GetName(), Slot);
				continue;
			}
			AddWeaponClass(StartingWeaponClasses[Slot]);
		}
		if (!SelectWeaponSlot(0))
		{
			// Never silently select a different default when the pistol failed.
			if (IsValid(CurrentWeapon)) { CurrentWeapon->DeactivateWeapon(); }
			CurrentWeapon = nullptr;
			UE_LOG(LogMyFps, Error, TEXT("%s: default pistol could not be equipped."), *GetName());
		}
	}
	OnCharacterMovementUpdated.AddUniqueDynamic(this, &AArmedFpsCharacter::ReconcileWeaponInput);
	WeaponDeactivationHandle = FCoreDelegates::ApplicationWillDeactivateDelegate.AddUObject(
		this, &AArmedFpsCharacter::ResetWeaponInput);
	WeaponBackgroundHandle = FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(
		this, &AArmedFpsCharacter::ResetWeaponInput);
	CreateWeaponStatusWidget();
}

void AArmedFpsCharacter::EndPlay(EEndPlayReason::Type EndPlayReason)
{
	ResetWeaponInput();
	RemoveWeaponStatusWidget();
	RemoveWeaponContext();
	ClearWeaponBindings();
	OnCharacterMovementUpdated.RemoveDynamic(this, &AArmedFpsCharacter::ReconcileWeaponInput);
	FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(WeaponDeactivationHandle);
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(WeaponBackgroundHandle);
	StartingWeapons.Reset();
	Super::EndPlay(EndPlayReason); // Shared inventory destroys every owned weapon.
}

void AArmedFpsCharacter::AddWeaponClass(const TSubclassOf<AShooterWeapon>& WeaponClass)
{
	Super::AddWeaponClass(WeaponClass); // Only the template spawns and owns weapons.
	if (AShooterWeapon* Weapon = FindWeaponOfType(WeaponClass))
	{
		Weapon->SetInfiniteAmmo(bInfiniteStartingAmmo);
		Weapon->SetManualMagazineReload(true);
		StartingWeapons.SetNum(3);
		for (int32 Slot = 0; Slot < 3 && StartingWeaponClasses.IsValidIndex(Slot); ++Slot)
		{
			if (StartingWeaponClasses[Slot] == WeaponClass)
			{
				StartingWeapons[Slot] = Weapon;
			}
		}
	}
}

AShooterWeapon* AArmedFpsCharacter::GetWeaponInSlot(int32 Slot) const
{
	return StartingWeapons.IsValidIndex(Slot) && IsValid(StartingWeapons[Slot]) ? StartingWeapons[Slot].Get() : nullptr;
}

int32 AArmedFpsCharacter::GetCurrentWeaponSlot() const
{
	return IsValid(CurrentWeapon) ? StartingWeapons.Find(CurrentWeapon) : INDEX_NONE;
}

bool AArmedFpsCharacter::SelectWeaponSlot(int32 Slot)
{
	AShooterWeapon* Weapon = GetWeaponInSlot(Slot);
	if (!Weapon || IsDead() || (bWeaponHolstered && !CanUseWeaponInput()))
	{
		return false;
	}
	if (Weapon != CurrentWeapon || bWeaponHolstered || !Weapon->IsWeaponActive())
	{
		// Ordinary switches transfer held aim, but drawing never transfers either button.
		if (bWeaponHolstered) { ResetWeaponInput(); }
		else
		{
			ResetFireInput();
			ResetReloadInput();
		}
		TGuardValue<bool> SwitchingGuard(bSwitchingWeapon, true);
		if (IsValid(CurrentWeapon)) { CurrentWeapon->DeactivateWeapon(); }
		CurrentWeapon = Weapon;
		Weapon->ActivateWeapon(PlayerTag);
	}
	return true;
}

void AArmedFpsCharacter::SetWeaponHolstered(bool bHolstered)
{
	if (!IsValid(CurrentWeapon) || (!bHolstered && !CanUseWeaponInput())) { return; }
	if (bWeaponHolstered == bHolstered && CurrentWeapon->IsWeaponActive() != bHolstered) { return; }
	// Sample physical buttons again at draw: they may have been pressed while hidden.
	ResetWeaponInput();
	bWeaponHolstered = bHolstered;
	if (bHolstered) { CurrentWeapon->DeactivateWeapon(); }
	else { CurrentWeapon->ActivateWeapon(PlayerTag); }
}

void AArmedFpsCharacter::ToggleWeaponHolstered()
{
	if (CanUseWeaponInput()) { SetWeaponHolstered(!bWeaponHolstered); }
}

void AArmedFpsCharacter::DoSwitchWeapon()
{
	for (int32 Offset = 1; Offset <= 3; ++Offset)
	{
		if (SelectWeaponSlot((GetCurrentWeaponSlot() + Offset) % 3)) { return; }
	}
}

void AArmedFpsCharacter::AttachWeaponMeshes(AShooterWeapon* Weapon)
{
	if (!IsValid(Weapon)) { return; }
	const FAttachmentTransformRules Rules(EAttachmentRule::SnapToTarget, false);
	if (!Weapon->AttachToActor(this, Rules))
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: failed to attach weapon actor %s."), *GetName(), *Weapon->GetName());
	}
	const int32 Slot = StartingWeaponClasses.IndexOfByPredicate(
		[Weapon](const TSubclassOf<AShooterWeapon>& Class) { return Class && Weapon->GetClass() == Class.Get(); });
	const FArmedWeaponPresentation Presentation = WeaponSlotPresentation.IsValidIndex(Slot)
		                                              ? WeaponSlotPresentation[Slot]
		                                              : FArmedWeaponPresentation();
	if (IsValid(GetFirstPersonMesh()) && GetFirstPersonMesh()->DoesSocketExist(FirstPersonWeaponSocket)
		&& Weapon->GetFirstPersonMesh()->AttachToComponent(GetFirstPersonMesh(), Rules, FirstPersonWeaponSocket))
	{
		// Quantum's socket already contains the hand/grip correction.
		Weapon->GetFirstPersonMesh()->SetRelativeTransform(Presentation.FirstPersonHandTransform);
	}
	else
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: cannot attach %s to first-person weapon socket %s; hiding its FP visual."),
		       *GetName(), *Weapon->GetName(), *FirstPersonWeaponSocket.ToString());
		Weapon->GetFirstPersonMesh()->SetVisibility(false, true);
		Weapon->GetFirstPersonMesh()->SetHiddenInGame(true, true);
	}
	if (IsValid(GetMesh()) && GetMesh()->DoesSocketExist(ThirdPersonWeaponSocket)
		&& Weapon->GetThirdPersonMesh()->AttachToComponent(GetMesh(), Rules, ThirdPersonWeaponSocket))
	{
		Weapon->GetThirdPersonMesh()->SetRelativeTransform(Presentation.ThirdPersonHandTransform);
	}
	else
	{
		UE_LOG(LogMyFps, Error,
		       TEXT("%s: cannot attach %s to third-person weapon socket/bone %s; hiding its TP visual."),
		       *GetName(), *Weapon->GetName(), *ThirdPersonWeaponSocket.ToString());
		Weapon->GetThirdPersonMesh()->SetVisibility(false, true);
		Weapon->GetThirdPersonMesh()->SetHiddenInGame(true, true);
	}
}

void AArmedFpsCharacter::OnWeaponActivated(AShooterWeapon* Weapon)
{
	if (IsValid(Weapon))
	{
		// An external activation of an owned weapon is also an explicit selection.
		// Do not reactivate from either notification; that would recurse.
		if (Weapon != CurrentWeapon && OwnedWeapons.Contains(Weapon))
		{
			ResetWeaponInput();
			TGuardValue<bool> SwitchingGuard(bSwitchingWeapon, true);
			if (IsValid(CurrentWeapon)) { CurrentWeapon->DeactivateWeapon(); }
			CurrentWeapon = Weapon;
		}
		if (Weapon == CurrentWeapon)
		{
			if (bWeaponHolstered) { ResetWeaponInput(); }
			bWeaponHolstered = false;
		}
		UpdateWeaponHUD(Weapon->GetBulletCount(), Weapon->GetMagazineSize());
		// ActivateWeapon unhides both meshes. Never expose a failed attachment at
		// the actor origin (or a previous parent), including after slot switches.
		if (!IsValid(GetFirstPersonMesh()) || !GetFirstPersonMesh()->DoesSocketExist(FirstPersonWeaponSocket)
			|| Weapon->GetFirstPersonMesh()->GetAttachParent() != GetFirstPersonMesh()
			|| Weapon->GetFirstPersonMesh()->GetAttachSocketName() != FirstPersonWeaponSocket)
		{
			Weapon->GetFirstPersonMesh()->SetVisibility(false, true);
			Weapon->GetFirstPersonMesh()->SetHiddenInGame(true, true);
		}
		if (!IsValid(GetMesh()) || !GetMesh()->DoesSocketExist(ThirdPersonWeaponSocket)
			|| Weapon->GetThirdPersonMesh()->GetAttachParent() != GetMesh()
			|| Weapon->GetThirdPersonMesh()->GetAttachSocketName() != ThirdPersonWeaponSocket)
		{
			Weapon->GetThirdPersonMesh()->SetVisibility(false, true);
			Weapon->GetThirdPersonMesh()->SetHiddenInGame(true, true);
		}
	}
	// Intentionally do not call Super: preserve Quantum body AnimClass and no-head leader.
}

void AArmedFpsCharacter::OnWeaponDeactivated(AShooterWeapon* Weapon)
{
	if (Weapon == CurrentWeapon && !bSwitchingWeapon)
	{
		bWeaponHolstered = true;
		ResetWeaponInput();
	}
}

bool AArmedFpsCharacter::IsAiming() const
{
	return bAimRequested && CanUseWeaponInput() && !bWeaponHolstered
		&& IsValid(CurrentWeapon) && CurrentWeapon->IsWeaponActive();
}

void AArmedFpsCharacter::SetAiming(bool bAiming)
{
	bAimRequested = bAiming && CanUseWeaponInput() && !bWeaponHolstered
		&& IsValid(CurrentWeapon) && CurrentWeapon->IsWeaponActive() && !bRequireAimRelease;
	if (!bAimRequested) { bAimFromInput = false; }
}

bool AArmedFpsCharacter::GetAimHandTarget(FTransform& OutHand, FVector& OutElbow) const
{
	check(IsInGameThread());
	const UCameraComponent* Camera = GetFirstPersonCameraComponent();
	const USkeletalMeshComponent* Follower = GetFirstPersonMesh();
	const USkeletalMeshComponent* Gun = IsValid(CurrentWeapon) ? CurrentWeapon->GetFirstPersonMesh() : nullptr;
	const int32 Slot = GetCurrentWeaponSlot();
	if (!Camera || !Follower || !Gun || !WeaponSlotPresentation.IsValidIndex(Slot)
		|| Gun->GetAttachParent() != Follower || Gun->GetAttachSocketName() != FirstPersonWeaponSocket
		|| Follower->GetSocketBoneName(FirstPersonWeaponSocket) != TEXT("hand_r"))
	{
		return false; // Attachment failures are reported by AttachWeaponMeshes.
	}

	// Match the owner's view without moving the head/camera or querying UObjects on animation workers.
	const FQuat ViewRotation = Camera->bUsePawnControlRotation
		                           ? GetViewRotation().Quaternion()
		                           : Camera->GetComponentQuat();
	const FTransform View(ViewRotation, Camera->GetComponentLocation());
	const FTransform WeaponWorld = WeaponSlotPresentation[Slot].AimWeaponCameraTransform * View;
	const FTransform SocketToHand = FirstPersonWeaponSocket == TEXT("hand_r")
		                                ? FTransform::Identity
		                                : Follower->GetSocketTransform(FirstPersonWeaponSocket, RTS_ParentBoneSpace);
	const FTransform WeaponToHand = Gun->GetRelativeTransform() * SocketToHand;
	const FTransform HandWorld = WeaponToHand.Inverse() * WeaponWorld;
	OutHand = HandWorld.GetRelativeTransform(GetMesh()->GetComponentTransform());
	// Down and outside the right shoulder, not a backwards-bending elbow.
	OutElbow = GetMesh()->GetComponentTransform().InverseTransformPosition(
		HandWorld.GetLocation() + ViewRotation.RotateVector(FVector(-25, 25, -35)));
	return !OutHand.ContainsNaN() && !OutElbow.ContainsNaN();
}

bool AArmedFpsCharacter::CanUseWeaponInput() const
{
	return Controller && InputEnabled() && !IsDead() && !IsMoveInputIgnored()
		&& GetCharacterMovement()->IsActive()
		&& GetCharacterMovement()->MovementMode != MOVE_None;
}

void AArmedFpsCharacter::DoStartFiring()
{
	if (!CanUseWeaponInput() || bWeaponHolstered || !IsValid(CurrentWeapon)
		|| !CurrentWeapon->IsWeaponActive() || CurrentWeapon->IsReloading()
		|| bFireHeld || bRequireFireRelease) { return; }
	bFireHeld = true;
	Super::DoStartFiring();
}

void AArmedFpsCharacter::DoStopFiring()
{
	bFireHeld = bFireFromInput = false;
	bRequireFireRelease = false;
	Super::DoStopFiring();
}

void AArmedFpsCharacter::ResetWeaponInput()
{
	ResetFireInput();
	ResetAimInput();
	ResetReloadInput();
}

void AArmedFpsCharacter::OnWeaponAmmoOperation(AShooterWeapon* Weapon)
{
	if (Weapon == CurrentWeapon) { ResetFireInput(); }
}

bool AArmedFpsCharacter::WasReloadInputFlushed() const
{
	const APlayerController* PC = Cast<APlayerController>(Controller);
	const FKeyState* State = PC && PC->PlayerInput ? PC->PlayerInput->GetKeyState(EKeys::R) : nullptr;
	return State && State->bWasJustFlushed;
}

void AArmedFpsCharacter::ValidateWeaponAmmoInput()
{
	if (!CanUseWeaponInput() || !WeaponInputSubsystem.IsValid()
		|| !WeaponInputSubsystem->HasMappingContext(WeaponInputContext) || WasReloadInputFlushed())
	{
		ResetReloadInput();
	}
}

void AArmedFpsCharacter::ClearReloadGesture()
{
	if (UWorld* World = GetWorld()) { World->GetTimerManager().ClearTimer(ReloadGestureTimer); }
	ReloadGestureWeapon.Reset();
	bReloadHeld = bReloadConsumed = false;
}

void AArmedFpsCharacter::ResetReloadInput()
{
	const APlayerController* PC = Cast<APlayerController>(Controller);
	bRequireReloadRelease |= bReloadHeld || (PC && PC->IsInputKeyDown(EKeys::R)) || WasReloadInputFlushed();
	ClearReloadGesture();
	if (IsValid(CurrentWeapon)) { CurrentWeapon->CancelReload(); }
}

void AArmedFpsCharacter::ReloadStarted()
{
	if (!CanUseWeaponInput() || bWeaponHolstered || bRequireReloadRelease || bReloadHeld
		|| !IsValid(CurrentWeapon) || !CurrentWeapon->IsWeaponActive()
		|| !CurrentWeapon->UsesManualMagazineReload() || WasReloadInputFlushed()) { return; }
	ReloadGestureWeapon = CurrentWeapon;
	bReloadHeld = true;
	bReloadConsumed = false;
	ReloadGestureStartTime = GetWorld()->GetTimeSeconds();
	GetWorld()->GetTimerManager().SetTimer(ReloadGestureTimer, this, &AArmedFpsCharacter::ReloadHoldExpired,
	                                       FMath::Max(AmmoToggleHoldTime, 0.01f), false);
}

void AArmedFpsCharacter::ReloadHoldExpired()
{
	const APlayerController* PC = Cast<APlayerController>(Controller);
	ValidateWeaponAmmoInput();
	if (!bReloadHeld || bReloadConsumed || !PC || !PC->IsInputKeyDown(EKeys::R)
		|| ReloadGestureWeapon.Get() != CurrentWeapon || bWeaponHolstered) { return; }
	bReloadConsumed = true; // Before the weapon callback stops held firing.
	CurrentWeapon->ToggleAmmoType();
}

void AArmedFpsCharacter::ReloadCompleted()
{
	// Flush synthesizes a Completed event. It is not a physical short release.
	const APlayerController* PC = Cast<APlayerController>(Controller);
	if (!PC || PC->IsInputKeyDown(EKeys::R) || WasReloadInputFlushed()) { ResetReloadInput(); return; }
	AShooterWeapon* Weapon = ReloadGestureWeapon.Get();
	const bool bCanAct = bReloadHeld && !bReloadConsumed && !bRequireReloadRelease && CanUseWeaponInput()
		&& !bWeaponHolstered && Weapon && Weapon == CurrentWeapon && Weapon->IsWeaponActive();
	const bool bLongHold = GetWorld()->GetTimeSeconds() - ReloadGestureStartTime
		>= FMath::Max(AmmoToggleHoldTime, 0.01f);
	ClearReloadGesture();
	bRequireReloadRelease = false;
	if (bCanAct)
	{
		if (bLongHold) { Weapon->ToggleAmmoType(); }
		else { Weapon->StartReload(); }
	}
}

void AArmedFpsCharacter::ReloadCanceled() { ResetReloadInput(); }

void AArmedFpsCharacter::ResetFireInput()
{
	const APlayerController* PC = Cast<APlayerController>(Controller);
	const bool bNeedsRelease = bRequireFireRelease || bFireHeld || (PC && PC->IsInputKeyDown(EKeys::LeftMouseButton));
	DoStopFiring();
	bRequireFireRelease = bNeedsRelease;
}

void AArmedFpsCharacter::ResetAimInput()
{
	const APlayerController* PC = Cast<APlayerController>(Controller);
	bRequireAimRelease |= bAimRequested || (PC && PC->IsInputKeyDown(EKeys::RightMouseButton));
	SetAiming(false);
}

void AArmedFpsCharacter::AimStarted()
{
	SetAiming(true);
	bAimFromInput = bAimRequested;
}

void AArmedFpsCharacter::AimReleased()
{
	SetAiming(false);
	bRequireAimRelease = false;
}

void AArmedFpsCharacter::FireStarted()
{
	DoStartFiring();
	bFireFromInput = bFireHeld;
}

void AArmedFpsCharacter::FireReleased()
{
	DoStopFiring();
	bRequireFireRelease = false;
}

void AArmedFpsCharacter::SelectPistol() { if (CanUseWeaponInput()) { SelectWeaponSlot(0); } }
void AArmedFpsCharacter::SelectRifle() { if (CanUseWeaponInput()) { SelectWeaponSlot(1); } }
void AArmedFpsCharacter::SelectLauncher() { if (CanUseWeaponInput()) { SelectWeaponSlot(2); } }

void AArmedFpsCharacter::ReconcileWeaponInput(float DeltaSeconds, FVector OldLocation, FVector OldVelocity)
{
	if (!CanUseWeaponInput())
	{
		ResetWeaponInput();
		return;
	}
	const APlayerController* PC = Cast<APlayerController>(Controller);
	const UEnhancedPlayerInput* Input = PC ? Cast<UEnhancedPlayerInput>(PC->PlayerInput) : nullptr;
	ValidateWeaponAmmoInput();
	if (bReloadHeld && (!Input || !Input->GetActionValue(WeaponReloadAction).Get<bool>()))
	{
		ResetReloadInput();
	}
	if (bRequireReloadRelease && PC && !PC->IsInputKeyDown(EKeys::R) && !WasReloadInputFlushed())
	{
		bRequireReloadRelease = false;
	}
	if (bFireFromInput && (!Input || !WeaponInputSubsystem.IsValid()
		|| !WeaponInputSubsystem->HasMappingContext(WeaponInputContext)
		|| !Input->GetActionValue(WeaponFireAction).Get<bool>()))
	{
		ResetFireInput();
	}
	if (bAimFromInput && (!Input || !WeaponInputSubsystem.IsValid()
		|| !WeaponInputSubsystem->HasMappingContext(WeaponInputContext)
		|| !Input->GetActionValue(WeaponAimAction).Get<bool>()))
	{
		ResetAimInput();
	}
	if (bRequireFireRelease && PC && !PC->IsInputKeyDown(EKeys::LeftMouseButton))
	{
		bRequireFireRelease = false;
	}
	if (bRequireAimRelease && PC && !PC->IsInputKeyDown(EKeys::RightMouseButton))
	{
		bRequireAimRelease = false;
	}
}

void AArmedFpsCharacter::CreateWeaponInput()
{
	if (WeaponInputContext) { return; }
	WeaponInputContext = NewObject<UInputMappingContext>(this, TEXT("FPSWeaponContext"), RF_Transient);
	WeaponFireAction = NewObject<UInputAction>(this, TEXT("FPS_Fire"), RF_Transient);
	WeaponFireAction->ValueType = EInputActionValueType::Boolean;
	WeaponInputContext->MapKey(WeaponFireAction, EKeys::LeftMouseButton);
	WeaponAimAction = NewObject<UInputAction>(this, TEXT("FPS_Aim"), RF_Transient);
	WeaponAimAction->ValueType = EInputActionValueType::Boolean;
	WeaponInputContext->MapKey(WeaponAimAction, EKeys::RightMouseButton);
	WeaponHolsterAction = NewObject<UInputAction>(this, TEXT("FPS_Holster"), RF_Transient);
	WeaponHolsterAction->ValueType = EInputActionValueType::Boolean;
	WeaponInputContext->MapKey(WeaponHolsterAction, EKeys::H);
	WeaponReloadAction = NewObject<UInputAction>(this, TEXT("FPS_ReloadOrAmmo"), RF_Transient);
	WeaponReloadAction->ValueType = EInputActionValueType::Boolean;
	WeaponInputContext->MapKey(WeaponReloadAction, EKeys::R);
	const FKey Keys[] = {EKeys::One, EKeys::Two, EKeys::Three};
	for (int32 Slot = 0; Slot < 3; ++Slot)
	{
		UInputAction* Action = NewObject<UInputAction>(this, *FString::Printf(TEXT("FPS_SelectWeapon%d"), Slot),
		                                               RF_Transient);
		Action->ValueType = EInputActionValueType::Boolean;
		WeaponSelectionActions.Add(Action);
		WeaponInputContext->MapKey(Action, Keys[Slot]);
	}
}

void AArmedFpsCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	ClearWeaponBindings();
	ResetReloadInput();
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	if (UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		CreateWeaponInput();
		BoundWeaponInput = Input;
		WeaponBindingHandles.Add(
			Input->BindAction(WeaponFireAction, ETriggerEvent::Started, this, &AArmedFpsCharacter::FireStarted).
			       GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponFireAction, ETriggerEvent::Completed, this,
		                                           &AArmedFpsCharacter::FireReleased).GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponFireAction, ETriggerEvent::Canceled, this,
		                                           &AArmedFpsCharacter::FireReleased).GetHandle());
		WeaponBindingHandles.Add(
			Input->BindAction(WeaponAimAction, ETriggerEvent::Started, this, &AArmedFpsCharacter::AimStarted).
			       GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponAimAction, ETriggerEvent::Completed, this,
		                                           &AArmedFpsCharacter::AimReleased).GetHandle());
		WeaponBindingHandles.Add(
			Input->BindAction(WeaponAimAction, ETriggerEvent::Canceled, this, &AArmedFpsCharacter::AimReleased).
			       GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponHolsterAction, ETriggerEvent::Started, this,
		                                           &AArmedFpsCharacter::ToggleWeaponHolstered).GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponReloadAction, ETriggerEvent::Started, this,
		                                           &AArmedFpsCharacter::ReloadStarted).GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponReloadAction, ETriggerEvent::Completed, this,
		                                           &AArmedFpsCharacter::ReloadCompleted).GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponReloadAction, ETriggerEvent::Canceled, this,
		                                           &AArmedFpsCharacter::ReloadCanceled).GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponSelectionActions[0], ETriggerEvent::Started, this,
		                                           &AArmedFpsCharacter::SelectPistol).GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponSelectionActions[1], ETriggerEvent::Started, this,
		                                           &AArmedFpsCharacter::SelectRifle).GetHandle());
		WeaponBindingHandles.Add(Input->BindAction(WeaponSelectionActions[2], ETriggerEvent::Started, this,
		                                           &AArmedFpsCharacter::SelectLauncher).GetHandle());
		InstallWeaponContext();
		CreateWeaponStatusWidget();
	}
	else
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: shooting requires EnhancedInputComponent."), *GetName());
	}
}

void AArmedFpsCharacter::InstallWeaponContext()
{
	const APlayerController* PC = Cast<APlayerController>(Controller);
	UEnhancedInputLocalPlayerSubsystem* Subsystem = PC && PC->IsLocalPlayerController()
		                                                ? ULocalPlayer::GetSubsystem<
			                                                UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer())
		                                                : nullptr;
	if (!Subsystem) { return; } // Non-local pawns have no keyboard subsystem.
	if (WeaponInputSubsystem.Get() != Subsystem)
	{
		RemoveWeaponContext();
		WeaponInputSubsystem = Subsystem;
		Subsystem->ControlMappingsRebuiltDelegate.AddUniqueDynamic(this, &AArmedFpsCharacter::WeaponMappingsRebuilt);
		Subsystem->OnMappingContextRemoved.AddUniqueDynamic(this, &AArmedFpsCharacter::WeaponMappingRemoved);
	}
	CreateWeaponInput();
	if (!Subsystem->HasMappingContext(WeaponInputContext))
	{
		bInitialMappingNotificationPending = true;
		FModifyContextOptions Options;
		Options.bForceImmediately = true;
		Subsystem->AddMappingContext(WeaponInputContext, 2, Options);
	}
}

void AArmedFpsCharacter::WeaponMappingsRebuilt()
{
	if (bInitialMappingNotificationPending)
	{
		bInitialMappingNotificationPending = false;
		// Initial deferred notification can arrive after the very first Started.
		// Reconcile the processed value instead of canceling that legitimate press.
		ReconcileWeaponInput(0, FVector::ZeroVector, FVector::ZeroVector);
		return;
	}
	ResetWeaponInput();
}

void AArmedFpsCharacter::WeaponMappingRemoved(const UInputMappingContext* MappingContext)
{
	if (MappingContext == WeaponInputContext) { ResetWeaponInput(); }
}

void AArmedFpsCharacter::RemoveWeaponContext()
{
	if (UEnhancedInputLocalPlayerSubsystem* Subsystem = WeaponInputSubsystem.Get())
	{
		Subsystem->ControlMappingsRebuiltDelegate.RemoveDynamic(this, &AArmedFpsCharacter::WeaponMappingsRebuilt);
		Subsystem->OnMappingContextRemoved.RemoveDynamic(this, &AArmedFpsCharacter::WeaponMappingRemoved);
		Subsystem->RemoveMappingContext(WeaponInputContext);
	}
	WeaponInputSubsystem.Reset();
	bInitialMappingNotificationPending = false;
}

void AArmedFpsCharacter::ClearWeaponBindings()
{
	if (UEnhancedInputComponent* Input = BoundWeaponInput.Get())
	{
		for (uint32 Handle : WeaponBindingHandles) { Input->RemoveBindingByHandle(Handle); }
	}
	WeaponBindingHandles.Reset();
	BoundWeaponInput.Reset();
}

void AArmedFpsCharacter::PawnClientRestart()
{
	ResetWeaponInput();
	Super::PawnClientRestart();
	InstallWeaponContext();
	CreateWeaponStatusWidget();
}

void AArmedFpsCharacter::UnPossessed()
{
	ResetWeaponInput();
	RemoveWeaponStatusWidget();
	RemoveWeaponContext();
	ClearWeaponBindings();
	Super::UnPossessed();
}

void AArmedFpsCharacter::DisableInput(APlayerController* PlayerController)
{
	Super::DisableInput(PlayerController);
	if (!InputEnabled()) { ResetWeaponInput(); }
}

void AArmedFpsCharacter::CreateWeaponStatusWidget()
{
	APlayerController* PC = Cast<APlayerController>(Controller);
	ULocalPlayer* Player = PC && PC->IsLocalPlayerController() ? PC->GetLocalPlayer() : nullptr;
	// Headless worlds have a real LocalPlayer but no viewport; do not construct HUD there.
	if (!Player || !Player->ViewportClient || !Player->ViewportClient->Viewport) { return; }
	if (WeaponStatusWidget && WeaponStatusWidget->GetOwningPlayer() != PC) { RemoveWeaponStatusWidget(); }
	if (!WeaponStatusWidget)
	{
		WeaponStatusWidget = CreateWidget<UFpsWeaponStatusWidget>(PC, UFpsWeaponStatusWidget::StaticClass());
		if (!WeaponStatusWidget)
		{
			UE_LOG(LogMyFps, Error, TEXT("%s: could not create weapon status widget."), *GetName());
			return;
		}
		if (!WeaponStatusWidget->AddToPlayerScreen())
		{
			UE_LOG(LogMyFps, Error, TEXT("%s: could not add weapon status to player screen."), *GetName());
			RemoveWeaponStatusWidget();
			return;
		}
		// SetPositionInViewport resets anchors to the top-left in UE 5.8.
		// Apply the bottom-right anchor afterwards or negative margins hide the HUD.
		WeaponStatusWidget->SetPositionInViewport(FVector2D(-24, -24), false);
		WeaponStatusWidget->SetAnchorsInViewport(FAnchors(1.0f, 1.0f));
		WeaponStatusWidget->SetAlignmentInViewport(FVector2D(1, 1));
	}
}

void AArmedFpsCharacter::RemoveWeaponStatusWidget()
{
	if (WeaponStatusWidget) { WeaponStatusWidget->RemoveFromParent(); }
	WeaponStatusWidget = nullptr;
}
