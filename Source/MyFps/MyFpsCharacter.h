// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "Logging/LogMacros.h"
#include "MyFpsCharacter.generated.h"

class UInputComponent;
class USkeletalMeshComponent;
class UCameraComponent;
class UInputAction;
class UInputMappingContext;
class UEnhancedInputComponent;
class UEnhancedInputLocalPlayerSubsystem;
struct FInputActionValue;
struct FMyFpsNativeJumpState;
struct FMyFpsMovementTestAccess;
class UMyFpsCharacterMovementComponent;
class FMyFpsSavedMove;

DECLARE_LOG_CATEGORY_EXTERN(LogTemplateCharacter, Log, All);

UENUM(BlueprintType)
enum class EFpsMovementStance : uint8
{
	Standing,
	Crouched,
	Prone,
	Sliding
};

/**
 * Player-only source of truth: Config/DefaultGame.ini [/Script/MyFps.MyFpsPlayerTuning].
 * Copied to live armed players after Blueprint construction, before movement/health initialization.
 * Restart the editor/game after editing the file; existing pawns are not hot-reloaded.
 */
UCLASS(Config=Game, DefaultConfig)
class MYFPS_API UMyFpsPlayerTuning : public UObject
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category="Movement")
	bool bEnableAdvancedMovement = true;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float RunMovementSpeed = 600.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float TacticalSprintMovementSpeed = 900.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float WalkMovementSpeed = 220.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float CrouchMovementSpeed = 180.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float ProneMovementSpeed = 100.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Stance", meta=(ClampMin="1", Units="cm"))
	float CrouchCapsuleHalfHeight = 60.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Stance", meta=(ClampMin="1", Units="cm"))
	float ProneCapsuleHalfHeight = 34.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Stance", meta=(ClampMin="0", Units="cm"))
	float CrouchViewDrop = 72.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Stance", meta=(ClampMin="0", Units="cm"))
	float ProneViewDrop = 124.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Stance", meta=(ClampMin="0"))
	float StanceViewInterpSpeed = 14.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Jump", meta=(ClampMin="1", Units="cm/s"))
	float NormalJumpVelocity = 420.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Jump", meta=(ClampMin="1", Units="cm/s"))
	float SecondJumpVelocity = 620.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Slide", meta=(ClampMin="1", Units="cm/s"))
	float SlideMinimumStartSpeed = 550.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Slide", meta=(ClampMin="1", Units="cm/s"))
	float SlideExitSpeed = 180.0f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Slide", meta=(ClampMin="0.01", Units="s"))
	float SlideDuration = 1.65f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Slide", meta=(ClampMin="0"))
	float SlideGroundFriction = 0.5f / 1.5f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Slide", meta=(ClampMin="1"))
	float SlideBrakingDeceleration = 350.0f / 1.5f;

	UPROPERTY(Config, EditAnywhere, Category="Movement|Slide", meta=(ClampMin="0.01"))
	float SlideStartSpeedMultiplier = 1.5f;

	UPROPERTY(Config, EditAnywhere, Category="Health", meta=(ClampMin="1"))
	float MaxHP = 500.0f;

	/** INI imports bypass editor clamps. Report bad values and use a safe minimum. */
	static float ValidateFloat(const TCHAR* Name, float Value, float Minimum);
};

/**
 * A basic first person character. Movement properties remain available to Blueprint/editor
 * variants; armed-player instances take their initial values from UMyFpsPlayerTuning instead.
 */
UCLASS(abstract)
class AMyFpsCharacter : public ACharacter
{
	GENERATED_BODY()

	/** Pawn mesh: first person view (arms; seen only by self) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Components", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<USkeletalMeshComponent> FirstPersonMesh;

	/** First person camera */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Components", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UCameraComponent> FirstPersonCameraComponent;

protected:
	/** Jump Input Action */
	UPROPERTY(EditAnywhere, Category ="Input")
	TObjectPtr<UInputAction> JumpAction;

	/** Move Input Action */
	UPROPERTY(EditAnywhere, Category ="Input")
	TObjectPtr<UInputAction> MoveAction;

	/** Look Input Action */
	UPROPERTY(EditAnywhere, Category ="Input")
	TObjectPtr<UInputAction> LookAction;

	/** Mouse Look Input Action */
	UPROPERTY(EditAnywhere, Category ="Input")
	TObjectPtr<UInputAction> MouseLookAction;

public:
	AMyFpsCharacter(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	/** Advanced controls. Variants with their own locomotion can opt out. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement")
	bool bEnableAdvancedMovement = true;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float RunMovementSpeed = 600.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float TacticalSprintMovementSpeed = 900.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float WalkMovementSpeed = 220.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float CrouchMovementSpeed = 180.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Speeds", meta=(ClampMin="1", Units="cm/s"))
	float ProneMovementSpeed = 100.0f;

	/** Half heights are clamped to the capsule radius and standing height at BeginPlay. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Stance", meta=(ClampMin="1", Units="cm"))
	float CrouchCapsuleHalfHeight = 60.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Stance", meta=(ClampMin="1", Units="cm"))
	float ProneCapsuleHalfHeight = 34.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Stance", meta=(ClampMin="0", Units="cm"))
	float CrouchViewDrop = 72.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Stance", meta=(ClampMin="0", Units="cm"))
	float ProneViewDrop = 124.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Stance", meta=(ClampMin="0"))
	float StanceViewInterpSpeed = 14.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Jump", meta=(ClampMin="1", Units="cm/s"))
	float NormalJumpVelocity = 420.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Jump", meta=(ClampMin="1", Units="cm/s"))
	float SecondJumpVelocity = 620.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Slide", meta=(ClampMin="1", Units="cm/s"))
	float SlideMinimumStartSpeed = 550.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Slide", meta=(ClampMin="1", Units="cm/s"))
	float SlideExitSpeed = 180.0f;

	// Stretch slide time and reduce both braking terms equally for 50% more travel at the same entry speed.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Slide", meta=(ClampMin="0.01", Units="s"))
	float SlideDuration = 1.65f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Slide", meta=(ClampMin="0"))
	float SlideGroundFriction = 0.5f / 1.5f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Slide", meta=(ClampMin="1"))
	float SlideBrakingDeceleration = 350.0f / 1.5f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Movement|Slide", meta=(ClampMin="0.01"))
	float SlideStartSpeedMultiplier = 1.5f;

	UFUNCTION(BlueprintCallable, Category="Movement")
	void SetTacticalSprint(bool bHeld);

	UFUNCTION(BlueprintCallable, Category="Movement")
	void SetWalking(bool bHeld);

	/** Hold semantics. Release requests standing; a blocked character remains lowered. */
	UFUNCTION(BlueprintCallable, Category="Movement")
	void SetCrouchHeld(bool bHeld);

	/** Returns whether the toggle request was accepted (expansion may remain blocked). */
	UFUNCTION(BlueprintCallable, Category="Movement")
	bool ToggleProne();

	UFUNCTION(BlueprintCallable, Category="Movement")
	bool TryStartSlide();

	/** Releases held controls and slide; requests standing without bypassing clearance. */
	UFUNCTION(BlueprintCallable, Category="Movement")
	void ResetAdvancedMovementInput();

	UFUNCTION(BlueprintPure, Category="Movement")
	EFpsMovementStance GetMovementStance() const;

	UFUNCTION(BlueprintPure, Category="Movement")
	bool IsTacticalSprinting() const;

	virtual void PawnClientRestart() override;
	virtual void UnPossessed() override;
	virtual void DisableInput(APlayerController* PlayerController) override;
	virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;
	virtual void OnMovementModeChanged(EMovementMode PrevMovementMode, uint8 PreviousCustomMode = 0) override;
	virtual void CheckJumpInput(float DeltaTime) override;
	virtual void OnRep_IsCrouched() override;

	UMyFpsCharacterMovementComponent* GetFpsCharacterMovement() const;

protected:
	virtual void PreInitializeComponents() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** Called from Input Actions for movement input */
	void MoveInput(const FInputActionValue& Value);

	/** Called from Input Actions for looking input */
	void LookInput(const FInputActionValue& Value);

	/** Handles aim inputs from either controls or UI interfaces */
	UFUNCTION(BlueprintCallable, Category="Input")
	virtual void DoAim(float Yaw, float Pitch);

	/** Handles move inputs from either controls or UI interfaces */
	UFUNCTION(BlueprintCallable, Category="Input")
	virtual void DoMove(float Right, float Forward);

	/** Handles jump start inputs from either controls or UI interfaces */
	UFUNCTION(BlueprintCallable, Category="Input")
	virtual void DoJumpStart();

	/** Handles jump end inputs from either controls or UI interfaces */
	UFUNCTION(BlueprintCallable, Category="Input")
	virtual void DoJumpEnd();

	/** Set up input action bindings */
	virtual void SetupPlayerInputComponent(UInputComponent* InputComponent) override;

private:
	friend class UMyFpsCharacterMovementComponent;
	friend class FMyFpsSavedMove;
	friend struct FMyFpsMovementTestAccess;

	void ReconcileAdvancedMovementInput();
	void InitializeAdvancedMovement();
	FMyFpsNativeJumpState CaptureNetworkJumpState() const;
	void RestoreNetworkJumpState(const FMyFpsNativeJumpState& State);
	void SetNetworkJumpForceRemaining(float Value) { JumpForceTimeRemaining = Value; }
	void RestoreNetworkCapsule(float Radius, float HalfHeight, bool bCrouched);
	/** Physics eligibility for authoritative simulation/replay; never depends on a local input stack. */
	bool CanSimulateAdvancedMovement() const;
	/** Input callback eligibility only. Do not use to accept/replay network movement commands. */
	bool CanUseAdvancedMovement() const;
	void UpdateStance();
	void UpdateMovementSpeed();
	void UpdatePlayerFootstepNoise(float DeltaSeconds, const FVector& OldLocation, const FVector& OldVelocity);
	void EndSlide();
	void CreateMovementInput();
	void InstallMovementContext();
	void RemoveMovementContext();
	void ClearCharacterInputBindings();

	void SprintStarted();
	void SprintReleased();
	void WalkStarted();
	void WalkReleased();
	void CrouchStarted();
	void CrouchReleased();
	void ProneStarted();
	void SlideStarted();
	void JumpStarted();

	UFUNCTION()
	void MovementUpdated(float DeltaSeconds, FVector OldLocation, FVector OldVelocity);

	UFUNCTION()
	void CapsuleHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComponent,
	                FVector NormalImpulse, const FHitResult& Hit);

	UFUNCTION()
	void ControlMappingsRebuilt();

	UPROPERTY(Transient)
	TObjectPtr<UInputMappingContext> MovementInputContext;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> TacticalSprintAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> WalkMovementAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> CrouchMovementAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> ProneMovementAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> SlideMovementAction;

	TWeakObjectPtr<UEnhancedInputLocalPlayerSubsystem> MovementInputSubsystem;
	TWeakObjectPtr<UEnhancedInputComponent> BoundCharacterInput;
	TArray<uint32> CharacterBindingHandles;
	FDelegateHandle DeactivationHandle;
	FDelegateHandle BackgroundHandle;

	bool bSprintHeld = false;
	bool bWalkHeld = false;
	bool bCrouchHeld = false;
	bool bProneRequested = false;
	bool bSliding = false;
	bool bJumpHeld = false;
	bool bSprintFromInput = false;
	bool bWalkFromInput = false;
	bool bCrouchFromInput = false;
	bool bJumpFromInput = false;
	bool bMovementInitialized = false;
	float StandingCapsuleHalfHeight = 96.0f;
	float SlideElapsed = 0.0f;
	float SlideEntrySpeed = 0.0f;
	float CurrentViewDrop = 0.0f;
	float FootstepDistance = 0.0f;
	EFpsMovementStance LastFootstepStance = EFpsMovementStance::Standing;
	FVector InitialCameraRelativeLocation = FVector::ZeroVector;

	// Only physics temporarily changed by a slide are saved; speed is stance-dependent.
	float SavedGroundFriction = 0.0f;
	float SavedBrakingDeceleration = 0.0f;
	float SavedBrakingFriction = 0.0f;
	float SavedBrakingFrictionFactor = 0.0f;
	float SavedMaxAcceleration = 0.0f;
	bool bSavedUseSeparateBrakingFriction = false;

public:
	/** Returns the first person mesh **/
	USkeletalMeshComponent* GetFirstPersonMesh() const { return FirstPersonMesh; }

	/** Returns first person camera component **/
	UCameraComponent* GetFirstPersonCameraComponent() const { return FirstPersonCameraComponent; }
};
