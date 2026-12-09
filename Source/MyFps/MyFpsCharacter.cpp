// Copyright Epic Games, Inc. All Rights Reserved.

#include "MyFpsCharacter.h"
#include "MyFpsCharacterMovementComponent.h"
#include "Animation/AnimInstance.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputActionValue.h"
#include "InputCoreTypes.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Misc/CoreDelegates.h"
#include "MyFps.h"
#include "ArmedFpsCharacter.h"
#include "PostOfficePerception.h"
#include "Perception/AISense_Hearing.h"

float UMyFpsPlayerTuning::ValidateFloat(const TCHAR* Name, float Value, float Minimum)
{
	if (!FMath::IsFinite(Value) || Value < Minimum)
	{
		UE_LOG(LogMyFps, Warning, TEXT("Player tuning %s=%g is invalid; using minimum %g. Check DefaultGame.ini."),
		       Name, Value, Minimum);
		return Minimum;
	}
	return Value;
}

AMyFpsCharacter::AMyFpsCharacter(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<UMyFpsCharacterMovementComponent>(ACharacter::CharacterMovementComponentName))
{
	// Set size for collision capsule
	GetCapsuleComponent()->InitCapsuleSize(55.f, 96.0f);

	// Create the first person mesh that will be viewed only by this character's owner
	FirstPersonMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("First Person Mesh"));

	FirstPersonMesh->SetupAttachment(GetMesh());
	FirstPersonMesh->SetOnlyOwnerSee(true);
	FirstPersonMesh->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::FirstPerson;
	FirstPersonMesh->SetCollisionProfileName(FName("NoCollision"));

	// Create the Camera Component	
	FirstPersonCameraComponent = CreateDefaultSubobject<UCameraComponent>(TEXT("First Person Camera"));
	FirstPersonCameraComponent->SetupAttachment(FirstPersonMesh, FName("head"));
	FirstPersonCameraComponent->SetRelativeLocationAndRotation(FVector(-2.8f, 5.89f, 0.0f),
	                                                           FRotator(0.0f, 90.0f, -90.0f));
	FirstPersonCameraComponent->bUsePawnControlRotation = true;
	FirstPersonCameraComponent->bEnableFirstPersonFieldOfView = true;
	FirstPersonCameraComponent->bEnableFirstPersonScale = true;
	FirstPersonCameraComponent->FirstPersonFieldOfView = 70.0f;
	FirstPersonCameraComponent->FirstPersonScale = 0.6f;

	// configure the character comps
	GetMesh()->SetOwnerNoSee(true);
	GetMesh()->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::WorldSpaceRepresentation;

	GetCapsuleComponent()->SetCapsuleSize(34.0f, 96.0f);

	// Configure character movement
	GetCharacterMovement()->BrakingDecelerationFalling = 1500.0f;
	GetCharacterMovement()->AirControl = 0.5f;
}

void AMyFpsCharacter::PreInitializeComponents()
{
	// Construction scripts and serialized BP defaults have already run. Apply before
	// APawn can auto-possess/setup input, and before BeginPlay initializes native CMC.
	// Never apply player tuning to the template or Horror variants.
	if (IsA<AArmedFpsCharacter>())
	{
		const UMyFpsPlayerTuning* Tuning = GetDefault<UMyFpsPlayerTuning>();
		bEnableAdvancedMovement = Tuning->bEnableAdvancedMovement;
		RunMovementSpeed = UMyFpsPlayerTuning::ValidateFloat(TEXT("RunMovementSpeed"), Tuning->RunMovementSpeed, 1.0f);
		TacticalSprintMovementSpeed = UMyFpsPlayerTuning::ValidateFloat(TEXT("TacticalSprintMovementSpeed"), Tuning->TacticalSprintMovementSpeed, 1.0f);
		WalkMovementSpeed = UMyFpsPlayerTuning::ValidateFloat(TEXT("WalkMovementSpeed"), Tuning->WalkMovementSpeed, 1.0f);
		CrouchMovementSpeed = UMyFpsPlayerTuning::ValidateFloat(TEXT("CrouchMovementSpeed"), Tuning->CrouchMovementSpeed, 1.0f);
		ProneMovementSpeed = UMyFpsPlayerTuning::ValidateFloat(TEXT("ProneMovementSpeed"), Tuning->ProneMovementSpeed, 1.0f);
		CrouchCapsuleHalfHeight = UMyFpsPlayerTuning::ValidateFloat(TEXT("CrouchCapsuleHalfHeight"), Tuning->CrouchCapsuleHalfHeight, 1.0f);
		ProneCapsuleHalfHeight = UMyFpsPlayerTuning::ValidateFloat(TEXT("ProneCapsuleHalfHeight"), Tuning->ProneCapsuleHalfHeight, 1.0f);
		CrouchViewDrop = UMyFpsPlayerTuning::ValidateFloat(TEXT("CrouchViewDrop"), Tuning->CrouchViewDrop, 0.0f);
		ProneViewDrop = UMyFpsPlayerTuning::ValidateFloat(TEXT("ProneViewDrop"), Tuning->ProneViewDrop, 0.0f);
		StanceViewInterpSpeed = UMyFpsPlayerTuning::ValidateFloat(TEXT("StanceViewInterpSpeed"), Tuning->StanceViewInterpSpeed, 0.0f);
		NormalJumpVelocity = UMyFpsPlayerTuning::ValidateFloat(TEXT("NormalJumpVelocity"), Tuning->NormalJumpVelocity, 1.0f);
		SecondJumpVelocity = UMyFpsPlayerTuning::ValidateFloat(TEXT("SecondJumpVelocity"), Tuning->SecondJumpVelocity, 1.0f);
		SlideMinimumStartSpeed = UMyFpsPlayerTuning::ValidateFloat(TEXT("SlideMinimumStartSpeed"), Tuning->SlideMinimumStartSpeed, 1.0f);
		SlideExitSpeed = UMyFpsPlayerTuning::ValidateFloat(TEXT("SlideExitSpeed"), Tuning->SlideExitSpeed, 1.0f);
		SlideDuration = UMyFpsPlayerTuning::ValidateFloat(TEXT("SlideDuration"), Tuning->SlideDuration, 0.01f);
		SlideGroundFriction = UMyFpsPlayerTuning::ValidateFloat(TEXT("SlideGroundFriction"), Tuning->SlideGroundFriction, 0.0f);
		SlideBrakingDeceleration = UMyFpsPlayerTuning::ValidateFloat(TEXT("SlideBrakingDeceleration"), Tuning->SlideBrakingDeceleration, 1.0f);
		SlideStartSpeedMultiplier = UMyFpsPlayerTuning::ValidateFloat(TEXT("SlideStartSpeedMultiplier"), Tuning->SlideStartSpeedMultiplier, 0.01f);
	}
	Super::PreInitializeComponents();
}

void AMyFpsCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	ClearCharacterInputBindings();
	// Set up action bindings
	if (UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		BoundCharacterInput = EnhancedInputComponent;
		// Track just our bindings, preserving derived character/weapon bindings.
		auto Bind = [this, EnhancedInputComponent](UInputAction* Action, ETriggerEvent Event, auto Function)
		{
			if (Action)
			{
				CharacterBindingHandles.Add(
					EnhancedInputComponent->BindAction(Action, Event, this, Function).GetHandle());
			}
			else
			{
				UE_LOG(LogMyFps, Error, TEXT("%s: missing template input action for event %d."), *GetName(),
				       int32(Event));
			}
		};
		// Jumping
		Bind(JumpAction, ETriggerEvent::Started, &AMyFpsCharacter::JumpStarted);
		Bind(JumpAction, ETriggerEvent::Completed, &AMyFpsCharacter::DoJumpEnd);
		Bind(JumpAction, ETriggerEvent::Canceled, &AMyFpsCharacter::DoJumpEnd);

		// Moving
		Bind(MoveAction, ETriggerEvent::Triggered, &AMyFpsCharacter::MoveInput);

		// Looking/Aiming
		Bind(LookAction, ETriggerEvent::Triggered, &AMyFpsCharacter::LookInput);
		Bind(MouseLookAction, ETriggerEvent::Triggered, &AMyFpsCharacter::LookInput);

		if (bEnableAdvancedMovement)
		{
			CreateMovementInput();
			Bind(TacticalSprintAction, ETriggerEvent::Started, &AMyFpsCharacter::SprintStarted);
			Bind(TacticalSprintAction, ETriggerEvent::Completed, &AMyFpsCharacter::SprintReleased);
			Bind(TacticalSprintAction, ETriggerEvent::Canceled, &AMyFpsCharacter::SprintReleased);
			Bind(WalkMovementAction, ETriggerEvent::Started, &AMyFpsCharacter::WalkStarted);
			Bind(WalkMovementAction, ETriggerEvent::Completed, &AMyFpsCharacter::WalkReleased);
			Bind(WalkMovementAction, ETriggerEvent::Canceled, &AMyFpsCharacter::WalkReleased);
			Bind(CrouchMovementAction, ETriggerEvent::Started, &AMyFpsCharacter::CrouchStarted);
			Bind(CrouchMovementAction, ETriggerEvent::Completed, &AMyFpsCharacter::CrouchReleased);
			Bind(CrouchMovementAction, ETriggerEvent::Canceled, &AMyFpsCharacter::CrouchReleased);
			Bind(ProneMovementAction, ETriggerEvent::Started, &AMyFpsCharacter::ProneStarted);
			Bind(SlideMovementAction, ETriggerEvent::Started, &AMyFpsCharacter::SlideStarted);
			InstallMovementContext();
		}
	}
	else
	{
		UE_LOG(LogMyFps, Error,
		       TEXT(
			       "'%s' Failed to find an Enhanced Input Component! This template is built to use the Enhanced Input system. If you intend to use the legacy system, then you will need to update this C++ file."
		       ), *GetNameSafe(this));
	}
}


void AMyFpsCharacter::MoveInput(const FInputActionValue& Value)
{
	// get the Vector2D move axis
	FVector2D MovementVector = Value.Get<FVector2D>();

	// pass the axis values to the move input
	DoMove(MovementVector.X, MovementVector.Y);
}

void AMyFpsCharacter::LookInput(const FInputActionValue& Value)
{
	// get the Vector2D look axis
	FVector2D LookAxisVector = Value.Get<FVector2D>();

	// pass the axis values to the aim input
	DoAim(LookAxisVector.X, LookAxisVector.Y);
}

void AMyFpsCharacter::DoAim(float Yaw, float Pitch)
{
	if (GetController())
	{
		// pass the rotation inputs
		AddControllerYawInput(Yaw);
		AddControllerPitchInput(Pitch);
	}
}

void AMyFpsCharacter::DoMove(float Right, float Forward)
{
	if (bEnableAdvancedMovement && (!CanUseAdvancedMovement() || bSliding))
	{
		return;
	}
	if (GetController())
	{
		// pass the move inputs
		AddMovementInput(GetActorRightVector(), Right);
		AddMovementInput(GetActorForwardVector(), Forward);
	}
}

void AMyFpsCharacter::DoJumpStart()
{
	if (GetFpsCharacterMovement()->UsesNetworkMovement())
	{
		if (!CanUseAdvancedMovement() || bJumpHeld) { return; }
		bJumpHeld = true;
		bCrouchFromInput = false;
		GetFpsCharacterMovement()->SetHeld(MyFpsMove::Ctrl, false);
		GetFpsCharacterMovement()->QueueEvent(MyFpsMove::Jump);
		return;
	}
	if (bEnableAdvancedMovement)
	{
		if (!CanUseAdvancedMovement() || bJumpHeld)
		{
			return;
		}
		bJumpHeld = true;
		// No queued jump through a ceiling and no jumping in a small capsule.
		bProneRequested = false;
		bCrouchHeld = false;
		bCrouchFromInput = false;
		EndSlide();
		UpdateStance();
		if (IsCrouched() || !CanJump())
		{
			return;
		}
		// Select the native jump impulse before CMC processes the press. This also
		// covers stepping off a ledge (native bookkeeping skips to jump two), and
		// does not depend on Blueprint OnJumped implementations calling Super.
		GetCharacterMovement()->JumpZVelocity = GetCharacterMovement()->IsFalling()
			                                        ? SecondJumpVelocity
			                                        : NormalJumpVelocity;
	}
	// pass Jump to the character
	Jump();
}

void AMyFpsCharacter::DoJumpEnd()
{
	bJumpHeld = false;
	bJumpFromInput = false;
	if (GetFpsCharacterMovement()->UsesNetworkMovement()) { return; }
	// pass StopJumping to the character
	StopJumping();
}

void AMyFpsCharacter::BeginPlay()
{
	Super::BeginPlay();
	if (!HasAuthority()) { GetFpsCharacterMovement()->ApplyInitialNetworkTuning(); }
	InitializeAdvancedMovement();
	GetFpsCharacterMovement()->InitializeNetworkMovement();
}

void AMyFpsCharacter::InitializeAdvancedMovement()
{
	if (!bEnableAdvancedMovement || bMovementInitialized)
	{
		return;
	}

	StandingCapsuleHalfHeight = GetClass()->GetDefaultObject<AMyFpsCharacter>()->GetCapsuleComponent()->
	                                        GetUnscaledCapsuleHalfHeight();
	const float Radius = GetCapsuleComponent()->GetUnscaledCapsuleRadius();
	CrouchCapsuleHalfHeight = FMath::Clamp(CrouchCapsuleHalfHeight, Radius, StandingCapsuleHalfHeight);
	ProneCapsuleHalfHeight = FMath::Clamp(ProneCapsuleHalfHeight, Radius, CrouchCapsuleHalfHeight);
	if (ProneCapsuleHalfHeight >= CrouchCapsuleHalfHeight || CrouchCapsuleHalfHeight >= StandingCapsuleHalfHeight)
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: stance half heights must satisfy radius <= prone < crouch < standing."),
		       *GetName());
	}
	SecondJumpVelocity = FMath::Max(SecondJumpVelocity, NormalJumpVelocity + 1.0f);
	SlideDuration = FMath::Max(SlideDuration, 0.01f);
	SlideExitSpeed = FMath::Clamp(SlideExitSpeed, 1.0f, FMath::Max(1.0f, SlideMinimumStartSpeed - 1.0f));

	// Apply to live instances: existing Blueprint-serialized template defaults must not win.
	JumpMaxCount = 2;
	JumpMaxHoldTime = 0.0f;
	GetCharacterMovement()->JumpZVelocity = NormalJumpVelocity;
	GetCharacterMovement()->GetNavAgentPropertiesRef().bCanCrouch = true;
	// Crawl/slide may leave ledges; their falling transition uses normal CMC physics.
	GetCharacterMovement()->bCanWalkOffLedgesWhenCrouching = true;
	GetCharacterMovement()->SetCrouchedHalfHeight(CrouchCapsuleHalfHeight);
	InitialCameraRelativeLocation = FirstPersonCameraComponent->GetRelativeLocation();
	bMovementInitialized = true;
	UpdateMovementSpeed();
	OnCharacterMovementUpdated.AddUniqueDynamic(this, &AMyFpsCharacter::MovementUpdated);
	GetCapsuleComponent()->OnComponentHit.AddUniqueDynamic(this, &AMyFpsCharacter::CapsuleHit);
	DeactivationHandle = FCoreDelegates::ApplicationWillDeactivateDelegate.AddUObject(
		this, &AMyFpsCharacter::ResetAdvancedMovementInput);
	BackgroundHandle = FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(
		this, &AMyFpsCharacter::ResetAdvancedMovementInput);
}

void AMyFpsCharacter::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ResetAdvancedMovementInput();
	GetFpsCharacterMovement()->ResetForOwnerLifecycle();
	RemoveMovementContext();
	ClearCharacterInputBindings();
	OnCharacterMovementUpdated.RemoveDynamic(this, &AMyFpsCharacter::MovementUpdated);
	GetCapsuleComponent()->OnComponentHit.RemoveDynamic(this, &AMyFpsCharacter::CapsuleHit);
	FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(DeactivationHandle);
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle);
	Super::EndPlay(EndPlayReason);
}

bool AMyFpsCharacter::CanSimulateAdvancedMovement() const
{
	if (GetFpsCharacterMovement()->UsesNetworkMovement() && !GetFpsCharacterMovement()->IsNetworkMovementReady())
	{
		return false;
	}
	return bEnableAdvancedMovement && bMovementInitialized && GetCharacterMovement()->IsActive()
		&& (GetCharacterMovement()->IsMovingOnGround() || GetCharacterMovement()->IsFalling());
}

bool AMyFpsCharacter::CanUseAdvancedMovement() const
{
	return CanSimulateAdvancedMovement() && Controller && InputEnabled() && !IsMoveInputIgnored();
}

UMyFpsCharacterMovementComponent* AMyFpsCharacter::GetFpsCharacterMovement() const
{
	return CastChecked<UMyFpsCharacterMovementComponent>(GetCharacterMovement());
}

void AMyFpsCharacter::CheckJumpInput(float DeltaTime)
{
	if (GetFpsCharacterMovement()->UsesNetworkMovement())
	{
		if (!GetFpsCharacterMovement()->IsNetworkMovementReady())
		{
			bPressedJump = false;
			return;
		}
		GetFpsCharacterMovement()->PrepareNetworkMove();
	}
	Super::CheckJumpInput(DeltaTime);
}

void AMyFpsCharacter::OnRep_IsCrouched()
{
	if (GetFpsCharacterMovement()->UsesNetworkMovement())
	{
		// Native crouch replication has no prone height. Use the persistent actual presentation instead.
		GetFpsCharacterMovement()->ApplyProxyPresentation();
		return;
	}
	Super::OnRep_IsCrouched();
}

FMyFpsNativeJumpState AMyFpsCharacter::CaptureNetworkJumpState() const
{
	FMyFpsNativeJumpState State;
	State.Count = JumpCurrentCount;
	State.PreJumpCount = JumpCurrentCountPreJump;
	State.HoldTime = JumpKeyHoldTime;
	State.ForceRemaining = JumpForceTimeRemaining;
	State.bPressed = bPressedJump;
	State.bWasJumping = bWasJumping;
	return State;
}

void AMyFpsCharacter::RestoreNetworkJumpState(const FMyFpsNativeJumpState& State)
{
	JumpCurrentCount = State.Count;
	JumpCurrentCountPreJump = State.PreJumpCount;
	JumpKeyHoldTime = State.HoldTime;
	JumpForceTimeRemaining = State.ForceRemaining;
	bPressedJump = State.bPressed;
	bWasJumping = State.bWasJumping;
}

void AMyFpsCharacter::RestoreNetworkCapsule(float Radius, float HalfHeight, bool bCrouched)
{
	// A correction/presentation already includes the authoritative capsule-center position.
	// Do not move its base again, query clearance, or invoke crouch Blueprint/gameplay events.
	SetIsCrouched(bCrouched);
	GetCapsuleComponent()->SetCapsuleSize(Radius, HalfHeight, false);
	const AMyFpsCharacter* Defaults = GetClass()->GetDefaultObject<AMyFpsCharacter>();
	BaseTranslationOffset.Z = Defaults->GetMesh()->GetRelativeLocation().Z
		+ (bCrouched ? StandingCapsuleHalfHeight - HalfHeight : 0.f);
	FVector MeshLocation = GetMesh()->GetRelativeLocation();
	MeshLocation.Z = BaseTranslationOffset.Z;
	GetMesh()->SetRelativeLocation(MeshLocation);
	RecalculateBaseEyeHeight();
}

EFpsMovementStance AMyFpsCharacter::GetMovementStance() const
{
	if (GetFpsCharacterMovement()->UsesNetworkMovement() && GetLocalRole() == ROLE_SimulatedProxy)
	{
		return EFpsMovementStance(GetFpsCharacterMovement()->GetPresentation().Stance);
	}
	if (bSliding)
	{
		return EFpsMovementStance::Sliding;
	}
	if (!IsCrouched())
	{
		return EFpsMovementStance::Standing;
	}
	return bEnableAdvancedMovement && GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight() <= ProneCapsuleHalfHeight +
	       UE_KINDA_SMALL_NUMBER
		       ? EFpsMovementStance::Prone
		       : EFpsMovementStance::Crouched;
}

bool AMyFpsCharacter::IsTacticalSprinting() const
{
	if (GetFpsCharacterMovement()->UsesNetworkMovement() && GetLocalRole() == ROLE_SimulatedProxy)
	{
		return GetFpsCharacterMovement()->GetPresentation().bSprinting;
	}
	// Network speed/presentation reflects simulated commands, not the server's local input availability.
	const bool bEligible = GetFpsCharacterMovement()->UsesNetworkMovement()
		? CanSimulateAdvancedMovement() : CanUseAdvancedMovement();
	return bEligible && bSprintHeld && !bWalkHeld && GetMovementStance() == EFpsMovementStance::Standing;
}

void AMyFpsCharacter::UpdateMovementSpeed()
{
	if (!bMovementInitialized)
	{
		return;
	}
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	Movement->MaxWalkSpeed = bSliding
		                         ? SlideEntrySpeed
		                         : (bWalkHeld
			                            ? WalkMovementSpeed
			                            : (IsTacticalSprinting() ? TacticalSprintMovementSpeed : RunMovementSpeed));
	Movement->MaxWalkSpeedCrouched = bSliding
		                                 ? SlideEntrySpeed
		                                 : (GetMovementStance() == EFpsMovementStance::Prone
			                                    ? ProneMovementSpeed
			                                    : CrouchMovementSpeed);
	// Walk always caps movement, including lowered stances.
	if (bWalkHeld && !bSliding)
	{
		Movement->MaxWalkSpeedCrouched = FMath::Min(Movement->MaxWalkSpeedCrouched, WalkMovementSpeed);
	}
}

void AMyFpsCharacter::UpdateStance()
{
	if (!bMovementInitialized)
	{
		return;
	}
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	const bool bWantLowered = bSliding || bProneRequested || bCrouchHeld;
	Movement->bWantsToCrouch = bWantLowered;
	if (bWantLowered)
	{
		const float DesiredHeight = bProneRequested && !bSliding ? ProneCapsuleHalfHeight : CrouchCapsuleHalfHeight;
		Movement->SetCrouchedHalfHeight(DesiredHeight);
		// Native Crouch can also resize an already crouched capsule, preserving its base
		// on ground and rejecting an obstructed expansion from prone to crouch.
		if (Movement->CanCrouchInCurrentState() &&
			(!IsCrouched() || !FMath::IsNearlyEqual(GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(),
			                                        DesiredHeight)))
		{
			Movement->Crouch();
		}
	}
	else if (IsCrouched() && (Movement->IsMovingOnGround() || Movement->IsFalling()))
	{
		Movement->UnCrouch();
	}
	UpdateMovementSpeed();
}

void AMyFpsCharacter::SetTacticalSprint(bool bHeld)
{
	bSprintFromInput = false;
	if (GetFpsCharacterMovement()->UsesNetworkMovement())
	{
		GetFpsCharacterMovement()->SetHeld(MyFpsMove::Sprint, bHeld && CanUseAdvancedMovement());
		return;
	}
	bSprintHeld = bHeld && CanUseAdvancedMovement();
	UpdateMovementSpeed();
}

void AMyFpsCharacter::SetWalking(bool bHeld)
{
	bWalkFromInput = false;
	if (GetFpsCharacterMovement()->UsesNetworkMovement())
	{
		GetFpsCharacterMovement()->SetHeld(MyFpsMove::Walk, bHeld && CanUseAdvancedMovement());
		return;
	}
	bWalkHeld = bHeld && CanUseAdvancedMovement();
	UpdateMovementSpeed();
}

void AMyFpsCharacter::SetCrouchHeld(bool bHeld)
{
	if (!bEnableAdvancedMovement)
	{
		return;
	}
	bCrouchFromInput = false;
	if (GetFpsCharacterMovement()->UsesNetworkMovement())
	{
		GetFpsCharacterMovement()->SetHeld(MyFpsMove::Ctrl, bHeld && CanUseAdvancedMovement());
		return;
	}
	bCrouchHeld = bHeld && CanUseAdvancedMovement();
	// Ctrl takes priority over a prone toggle only when pressed, not on release.
	if (bCrouchHeld)
	{
		bProneRequested = false;
	}
	UpdateStance();
}

bool AMyFpsCharacter::ToggleProne()
{
	if (!CanUseAdvancedMovement() || !GetCharacterMovement()->IsMovingOnGround() || bSliding)
	{
		return false;
	}
	if (GetFpsCharacterMovement()->UsesNetworkMovement())
	{
		GetFpsCharacterMovement()->QueueEvent(MyFpsMove::Prone);
		return true;
	}
	bProneRequested = !bProneRequested;
	UpdateStance();
	return true;
}

bool AMyFpsCharacter::TryStartSlide()
{
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	const bool bCommandDriven = GetFpsCharacterMovement()->UsesNetworkMovement()
		&& GetFpsCharacterMovement()->IsApplyingCommands();
	const bool bEligible = bCommandDriven ? CanSimulateAdvancedMovement() : CanUseAdvancedMovement();
	const float Speed = Movement->Velocity.Size2D();
	if (!bEligible || !Movement->IsMovingOnGround() || bSliding ||
		GetMovementStance() != EFpsMovementStance::Standing || Speed < SlideMinimumStartSpeed)
	{
		return false;
	}
	if (GetFpsCharacterMovement()->UsesNetworkMovement() && !GetFpsCharacterMovement()->IsApplyingCommands())
	{
		GetFpsCharacterMovement()->QueueEvent(MyFpsMove::Slide);
		return true;
	}
	SavedGroundFriction = Movement->GroundFriction;
	SavedBrakingDeceleration = Movement->BrakingDecelerationWalking;
	SavedBrakingFriction = Movement->BrakingFriction;
	SavedBrakingFrictionFactor = Movement->BrakingFrictionFactor;
	bSavedUseSeparateBrakingFriction = Movement->bUseSeparateBrakingFriction;
	SavedMaxAcceleration = Movement->MaxAcceleration;
	bSliding = true;
	SlideElapsed = 0.0f;
	SlideEntrySpeed = Speed;
	Movement->GroundFriction = FMath::Max(0.0f, SlideGroundFriction);
	Movement->BrakingFriction = Movement->GroundFriction;
	Movement->BrakingFrictionFactor = 1.0f;
	Movement->bUseSeparateBrakingFriction = true;
	Movement->BrakingDecelerationWalking = FMath::Max(1.0f, SlideBrakingDeceleration);
	Movement->MaxAcceleration = 0.0f;
	ConsumeMovementInputVector();
	UpdateStance();
	if (!IsCrouched())
	{
		EndSlide();
		return false;
	}
	// Boost only a confirmed slide, preserving velocity direction. Refresh both
	// walking caps so the first CMC tick retains the boosted entry speed.
	Movement->Velocity *= SlideStartSpeedMultiplier;
	SlideEntrySpeed = Movement->Velocity.Size2D();
	UpdateMovementSpeed();
	return true;
}

void AMyFpsCharacter::EndSlide()
{
	if (!bSliding)
	{
		return;
	}
	bSliding = false;
	UCharacterMovementComponent* Movement = GetCharacterMovement();
	Movement->GroundFriction = SavedGroundFriction;
	Movement->BrakingDecelerationWalking = SavedBrakingDeceleration;
	Movement->BrakingFriction = SavedBrakingFriction;
	Movement->BrakingFrictionFactor = SavedBrakingFrictionFactor;
	Movement->bUseSeparateBrakingFriction = bSavedUseSeparateBrakingFriction;
	Movement->MaxAcceleration = SavedMaxAcceleration;
	UpdateStance();
}

void AMyFpsCharacter::ResetAdvancedMovementInput()
{
	FootstepDistance = 0.0f;
	if (GetFpsCharacterMovement()->UsesNetworkMovement())
	{
		if (IsLocallyControlled()) { GetFpsCharacterMovement()->CancelInput(); }
		bSprintFromInput = bWalkFromInput = bCrouchFromInput = bJumpFromInput = false;
		bJumpHeld = false;
		return;
	}
	if (!bEnableAdvancedMovement)
	{
		return;
	}
	bSprintHeld = bWalkHeld = bCrouchHeld = bProneRequested = false;
	bSprintFromInput = bWalkFromInput = bCrouchFromInput = bJumpFromInput = false;
	bJumpHeld = false;
	StopJumping();
	ConsumeMovementInputVector();
	EndSlide();
	UpdateStance();
}

void AMyFpsCharacter::MovementUpdated(float DeltaSeconds, FVector OldLocation, FVector OldVelocity)
{
	// Network simulation, including replay, belongs to CMC hooks, not this external post-tick delegate.
	if (GetFpsCharacterMovement()->UsesNetworkMovement()) { return; }
	if (!CanUseAdvancedMovement())
	{
		ResetAdvancedMovementInput();
		return;
	}
	ReconcileAdvancedMovementInput();
	if (bSliding)
	{
		SlideElapsed += DeltaSeconds;
		if (!GetCharacterMovement()->IsMovingOnGround() || SlideElapsed >= SlideDuration ||
			GetVelocity().Size2D() < SlideExitSpeed)
		{
			EndSlide();
		}
	}
	UpdateStance();
	UpdatePlayerFootstepNoise(DeltaSeconds, OldLocation, OldVelocity);
}

void AMyFpsCharacter::ReconcileAdvancedMovementInput()
{
	// Some input-stack/focus changes can suppress Completed. Only reconcile holds
	// originating in Enhanced Input; Blueprint/touch calls remain independently usable.
	if (const APlayerController* PC = Cast<APlayerController>(Controller))
	{
		if (const UEnhancedPlayerInput* Input = Cast<UEnhancedPlayerInput>(PC->PlayerInput))
		{
			if (bSprintFromInput && !Input->GetActionValue(TacticalSprintAction).Get<bool>()) { SprintReleased(); }
			if (bWalkFromInput && !Input->GetActionValue(WalkMovementAction).Get<bool>()) { WalkReleased(); }
			if (bCrouchFromInput && !Input->GetActionValue(CrouchMovementAction).Get<bool>()) { CrouchReleased(); }
			if (bJumpFromInput && Input->GetActionValue(JumpAction).GetMagnitude() == 0.0f) { DoJumpEnd(); }
		}
	}
}

void AMyFpsCharacter::UpdatePlayerFootstepNoise(float DeltaSeconds, const FVector& OldLocation, const FVector& OldVelocity)
{
	const UCharacterMovementComponent* Movement = GetCharacterMovement();
	const EFpsMovementStance Stance = GetMovementStance();
	const float Speed = GetVelocity().Size2D();
	const float OldSpeed = OldVelocity.Size2D();
	const float Distance = FVector::Dist2D(OldLocation, GetActorLocation());
	// Use actual travel, not input-held time: blocked/stationary players and moving platforms must not emit steps.
	// Reject teleport/depenetration jumps instead of turning them into a loud footstep at the destination.
	if (!HasAuthority() || !IsA<AArmedFpsCharacter>() || !IsPlayerControlled()
		|| !ActorHasTag(PostOfficePerception::PlayerTag)
		|| !Movement->IsMovingOnGround() || Stance == EFpsMovementStance::Sliding
		|| DeltaSeconds <= 0.0f || Speed < 20.0f || Distance <= UE_KINDA_SMALL_NUMBER
		|| Distance > FMath::Max(Speed, OldSpeed) * DeltaSeconds * 1.5f + 5.0f)
	{
		FootstepDistance = 0.0f;
		return;
	}
	if (LastFootstepStance != Stance)
	{
		FootstepDistance = 0.0f;
		LastFootstepStance = Stance;
	}

	float Range;
	float StepDistance;
	if (Stance == EFpsMovementStance::Prone)
	{
		Range = FMath::Lerp(25.0f, 75.0f, FMath::Clamp(Speed / 100.0f, 0.0f, 1.0f));
		StepDistance = 70.0f;
	}
	else if (Stance == EFpsMovementStance::Crouched)
	{
		Range = FMath::Lerp(50.0f, 150.0f, FMath::Clamp(Speed / 180.0f, 0.0f, 1.0f));
		StepDistance = 90.0f;
	}
	else if (bWalkHeld || Speed <= 220.0f)
	{
		Range = FMath::Lerp(100.0f, 200.0f, FMath::Clamp(Speed / 220.0f, 0.0f, 1.0f));
		StepDistance = 100.0f;
	}
	else if (Speed <= 600.0f)
	{
		Range = FMath::Lerp(200.0f, 700.0f, (Speed - 220.0f) / 380.0f);
		StepDistance = 140.0f;
	}
	else
	{
		Range = FMath::Lerp(700.0f, 1000.0f, FMath::Clamp((Speed - 600.0f) / 300.0f, 0.0f, 1.0f));
		StepDistance = 170.0f;
	}
	FootstepDistance += Distance;
	if (FootstepDistance >= StepDistance)
	{
		FootstepDistance = FMath::Fmod(FootstepDistance, StepDistance);
		UAISense_Hearing::ReportNoiseEvent(this, GetActorLocation(), 1.0f, this, Range, PostOfficePerception::FootstepTag);
	}
}

void AMyFpsCharacter::CapsuleHit(UPrimitiveComponent* HitComponent, AActor* OtherActor,
                                 UPrimitiveComponent* OtherComponent, FVector NormalImpulse, const FHitResult& Hit)
{
	if (GetFpsCharacterMovement()->UsesNetworkMovement()) { return; } // CMC HandleImpact handles network slides.
	if (bSliding && Hit.bBlockingHit && !GetCharacterMovement()->IsWalkable(Hit) &&
		FVector::DotProduct(Hit.ImpactNormal.GetSafeNormal2D(), (Hit.TraceEnd - Hit.TraceStart).GetSafeNormal2D()) < -
		0.2f)
	{
		EndSlide();
	}
}

void AMyFpsCharacter::OnMovementModeChanged(EMovementMode PrevMovementMode, uint8 PreviousCustomMode)
{
	Super::OnMovementModeChanged(PrevMovementMode, PreviousCustomMode);
	FootstepDistance = 0.0f;
	if (GetFpsCharacterMovement()->UsesNetworkMovement())
	{
		GetFpsCharacterMovement()->NetworkMovementModeChanged();
		return;
	}
	if (bMovementInitialized)
	{
		if (GetCharacterMovement()->IsMovingOnGround())
		{
			GetCharacterMovement()->JumpZVelocity = NormalJumpVelocity;
		}
		if (!CanUseAdvancedMovement())
		{
			ResetAdvancedMovementInput();
		}
		else if (!GetCharacterMovement()->IsMovingOnGround())
		{
			EndSlide();
		}
	}
}

void AMyFpsCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	if (bMovementInitialized)
	{
		const EFpsMovementStance Stance = GetMovementStance();
		const float TargetDrop = Stance == EFpsMovementStance::Prone
			                         ? ProneViewDrop
			                         : (Stance == EFpsMovementStance::Standing ? 0.0f : CrouchViewDrop);
		CurrentViewDrop = FMath::FInterpTo(CurrentViewDrop, TargetDrop, DeltaTime, StanceViewInterpSpeed);
		if (const USceneComponent* Parent = FirstPersonCameraComponent->GetAttachParent())
		{
			// Native crouch compensates the mesh's Z when lowering the capsule.
			// Add a world-vertical view offset in the *socket's* axes, not local camera Z.
			const FTransform SocketTransform = Parent->GetSocketTransform(
				FirstPersonCameraComponent->GetAttachSocketName());
			const FVector LocalOffset = SocketTransform.InverseTransformVector(
				FVector(0.0f, 0.0f, -CurrentViewDrop * GetCapsuleComponent()->GetShapeScale()));
			FirstPersonCameraComponent->SetRelativeLocation(InitialCameraRelativeLocation + LocalOffset);
		}
	}
	Super::CalcCamera(DeltaTime, OutResult);
}

void AMyFpsCharacter::CreateMovementInput()
{
	if (MovementInputContext)
	{
		return;
	}
	MovementInputContext = NewObject<UInputMappingContext>(this, TEXT("FPSMovementContext"), RF_Transient);
	auto Map = [this](TObjectPtr<UInputAction>& Action, const TCHAR* Name, FKey Key)
	{
		Action = NewObject<UInputAction>(this, Name, RF_Transient);
		Action->ValueType = EInputActionValueType::Boolean;
		MovementInputContext->MapKey(Action, Key);
	};
	Map(TacticalSprintAction, TEXT("FPS_TacticalSprint"), EKeys::LeftShift);
	Map(WalkMovementAction, TEXT("FPS_Walk"), EKeys::LeftAlt);
	Map(CrouchMovementAction, TEXT("FPS_Crouch"), EKeys::LeftControl);
	Map(ProneMovementAction, TEXT("FPS_Prone"), EKeys::Z);
	Map(SlideMovementAction, TEXT("FPS_Slide"), EKeys::C);
}

void AMyFpsCharacter::InstallMovementContext()
{
	if (!bEnableAdvancedMovement)
	{
		return;
	}
	const APlayerController* PC = Cast<APlayerController>(Controller);
	UEnhancedInputLocalPlayerSubsystem* Subsystem = PC && PC->IsLocalPlayerController()
		                                                ? ULocalPlayer::GetSubsystem<
			                                                UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer())
		                                                : nullptr;
	if (!Subsystem)
	{
		// AI and non-local/test controllers do not own keyboard mapping contexts.
		return;
	}
	if (MovementInputSubsystem.Get() != Subsystem)
	{
		RemoveMovementContext();
		MovementInputSubsystem = Subsystem;
		Subsystem->ControlMappingsRebuiltDelegate.AddUniqueDynamic(this, &AMyFpsCharacter::ControlMappingsRebuilt);
	}
	CreateMovementInput();
	if (!Subsystem->HasMappingContext(MovementInputContext))
	{
		// Only adds the five new keys; template movement/look/jump mappings stay intact.
		Subsystem->AddMappingContext(MovementInputContext, 1);
	}
}

void AMyFpsCharacter::RemoveMovementContext()
{
	if (UEnhancedInputLocalPlayerSubsystem* Subsystem = MovementInputSubsystem.Get())
	{
		Subsystem->ControlMappingsRebuiltDelegate.RemoveDynamic(this, &AMyFpsCharacter::ControlMappingsRebuilt);
		Subsystem->RemoveMappingContext(MovementInputContext);
	}
	MovementInputSubsystem.Reset();
}

void AMyFpsCharacter::ControlMappingsRebuilt()
{
	ResetAdvancedMovementInput();
}

void AMyFpsCharacter::ClearCharacterInputBindings()
{
	if (UEnhancedInputComponent* Input = BoundCharacterInput.Get())
	{
		for (uint32 Handle : CharacterBindingHandles)
		{
			Input->RemoveBindingByHandle(Handle);
		}
	}
	CharacterBindingHandles.Reset();
	BoundCharacterInput.Reset();
}

void AMyFpsCharacter::PawnClientRestart()
{
	ResetAdvancedMovementInput();
	GetFpsCharacterMovement()->ResetForOwnerLifecycle();
	Super::PawnClientRestart();
	InstallMovementContext();
}

void AMyFpsCharacter::UnPossessed()
{
	ResetAdvancedMovementInput();
	GetFpsCharacterMovement()->ResetForOwnerLifecycle();
	RemoveMovementContext();
	ClearCharacterInputBindings();
	Super::UnPossessed();
}

void AMyFpsCharacter::DisableInput(APlayerController* PlayerController)
{
	Super::DisableInput(PlayerController);
	if (!InputEnabled())
	{
		ResetAdvancedMovementInput();
	}
}

void AMyFpsCharacter::SprintStarted()
{
	SetTacticalSprint(true);
	bSprintFromInput = GetFpsCharacterMovement()->UsesNetworkMovement()
		? GetFpsCharacterMovement()->IsHeld(MyFpsMove::Sprint) : bSprintHeld;
}

void AMyFpsCharacter::SprintReleased() { SetTacticalSprint(false); }

void AMyFpsCharacter::WalkStarted()
{
	SetWalking(true);
	bWalkFromInput = GetFpsCharacterMovement()->UsesNetworkMovement()
		? GetFpsCharacterMovement()->IsHeld(MyFpsMove::Walk) : bWalkHeld;
}

void AMyFpsCharacter::WalkReleased() { SetWalking(false); }

void AMyFpsCharacter::CrouchStarted()
{
	SetCrouchHeld(true);
	bCrouchFromInput = GetFpsCharacterMovement()->UsesNetworkMovement()
		? GetFpsCharacterMovement()->IsHeld(MyFpsMove::Ctrl) : bCrouchHeld;
}

void AMyFpsCharacter::CrouchReleased() { SetCrouchHeld(false); }
void AMyFpsCharacter::ProneStarted() { ToggleProne(); }
void AMyFpsCharacter::SlideStarted() { TryStartSlide(); }

void AMyFpsCharacter::JumpStarted()
{
	DoJumpStart();
	bJumpFromInput = bEnableAdvancedMovement && bJumpHeld;
}
