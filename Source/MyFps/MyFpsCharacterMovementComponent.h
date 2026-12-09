#pragma once

#include "CoreMinimal.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MyFpsCharacterMovementComponent.generated.h"

class AMyFpsCharacter;

/** Not editable: an immutable, initial-only snapshot of this pawn's server settings. */
USTRUCT()
struct FMyFpsNetworkMovementTuning
{
	GENERATED_BODY()

	UPROPERTY()
	bool bConfigured = false;

	UPROPERTY()
	bool bAdvancedMovement = false;

	// Indexed by EMyFpsMovementSetting. A fixed schema, validated before simulation.
	UPROPERTY()
	TArray<float> Values;
};

enum class EMyFpsMovementSetting : uint8
{
	Run, Sprint, Walk, Crouch, Prone, CrouchHeight, ProneHeight, StandingHeight, Radius,
	NormalJump, SecondJump, SlideMinimum, SlideExit, SlideDuration, SlideFriction, SlideBraking, SlideMultiplier,
	GroundFriction, Braking, BrakingFriction, BrakingFactor, Acceleration, SeparateBraking,
	AirControl, FallingBraking, GravityScale, CrouchViewDrop, ProneViewDrop, ViewInterp, Count
};

namespace MyFpsMove
{
	enum EHeld : uint8 { Sprint = 1, Walk = 2, Ctrl = 4 };
	enum EEvent : uint8 { Prone = 1, Slide = 2, Cancel = 4, Jump = 8, CtrlPress = 16 };

	/** Half-range serial comparison; independent of CMC's periodic timestamp reset. */
	inline bool IsNewSerial(uint16 Candidate, uint16 Previous)
	{
		const uint16 Distance = uint16(Candidate - Previous);
		return Distance != 0 && Distance < 0x8000;
	}
}

/** Events are commands, not desired/accepted stance or slide outcomes. */
struct FMyFpsMoveCommand
{
	uint8 Held = 0;
	uint8 Events = 0;
	uint16 Serial = 0;

	void Serialize(FArchive& Ar);
};

struct FMyFpsSlidePhysics
{
	float GroundFriction = 0.f;
	float Braking = 0.f;
	float BrakingFriction = 0.f;
	float BrakingFactor = 0.f;
	float Acceleration = 0.f;
	bool bSeparateBraking = false;

	void Capture(const UCharacterMovementComponent& Movement);
	void Apply(UCharacterMovementComponent& Movement) const;
	void Serialize(FArchive& Ar);
	bool IsFinite() const;
};

/** Native jump bookkeeping must be seeded by the correction, not old predicted outcomes. */
struct FMyFpsNativeJumpState
{
	int32 Count = 0;
	int32 PreJumpCount = 0;
	float HoldTime = 0.f;
	float ForceRemaining = 0.f;
	bool bPressed = false;
	bool bWasJumping = false;

	void Serialize(FArchive& Ar);
};

/** Full auxiliary state at exactly the native correction's timestamp. No transform/velocity duplication. */
struct FMyFpsTraversalState
{
	uint8 Flags = 0;
	uint16 LastEventSerial = 0;
	float Radius = 34.f;
	float HalfHeight = 96.f;
	float CrouchedHeight = 60.f;
	float SlideElapsed = 0.f;
	float SlideEntrySpeed = 0.f;
	float WalkSpeed = 600.f;
	float CrouchSpeed = 180.f;
	float JumpVelocity = 420.f;
	FMyFpsSlidePhysics Physics;
	FMyFpsSlidePhysics SavedPhysics;
	FMyFpsNativeJumpState Jump;

	void Serialize(FArchive& Ar);
	bool IsValid() const;
};

/** Small, untrusted post-move report. Used only to request a server correction. */
struct FMyFpsTraversalReport
{
	uint8 Flags = 0;
	uint16 LastEventSerial = 0;
	float HalfHeight = 96.f;
	float SlideElapsed = 0.f;
	float SlideEntrySpeed = 0.f;
	int32 JumpCount = 0;
	uint32 PhysicsHash = 0;

	void Capture(const FMyFpsTraversalState& State);
	void Serialize(FArchive& Ar);
	bool Matches(const FMyFpsTraversalState& State) const;
};

USTRUCT()
struct FMyFpsMovementPresentation
{
	GENERATED_BODY()

	UPROPERTY()
	uint8 Stance = 0;

	UPROPERTY()
	float HalfHeight = 96.f;

	UPROPERTY()
	bool bSprinting = false;
};

class FMyFpsSavedMove : public FSavedMove_Character
{
	using Super = FSavedMove_Character;
public:
	bool bAdvanced = false;
	FMyFpsMoveCommand Command;
	FMyFpsTraversalReport Report;

	virtual void Clear() override;
	virtual void SetMoveFor(ACharacter* C, float InDeltaTime, const FVector& Accel,
		FNetworkPredictionData_Client_Character& ClientData) override;
	virtual uint8 GetCompressedFlags() const override;
	virtual void PrepMoveFor(ACharacter* C) override;
	virtual void PostUpdate(ACharacter* C, EPostUpdateMode Mode) override;
	virtual bool CanCombineWith(const FSavedMovePtr& NewMove, ACharacter* C, float MaxDelta) const override;
	virtual bool IsImportantMove(const FSavedMovePtr& LastAckedMove) const override;
};

struct FMyFpsNetworkMoveData : FCharacterNetworkMoveData
{
	using Super = FCharacterNetworkMoveData;
	FMyFpsMoveCommand Command;
	FMyFpsTraversalReport Report;

	virtual void ClientFillNetworkMoveData(const FSavedMove_Character& Move, ENetworkMoveType Type) override;
	virtual bool Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* Map,
		ENetworkMoveType Type) override;
};

struct FMyFpsNetworkMoveDataContainer : FCharacterNetworkMoveDataContainer
{
	FMyFpsNetworkMoveDataContainer();
	FMyFpsNetworkMoveData Moves[3];
};

struct FMyFpsMoveResponse : FCharacterMoveResponseDataContainer
{
	using Super = FCharacterMoveResponseDataContainer;
	bool bHasTraversal = false;
	FMyFpsTraversalState State;

	virtual void ServerFillResponseData(const UCharacterMovementComponent& Movement,
		const FClientAdjustment& Adjustment) override;
	virtual bool Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* Map) override;
};

/**
 * Opt-in native CMC prediction. Walking/falling remain native; a slide only overrides walking settings.
 * The network GameMode enables this before FinishSpawning. All other modes use the existing path.
 */
UCLASS()
class MYFPS_API UMyFpsCharacterMovementComponent : public UCharacterMovementComponent
{
	GENERATED_BODY()

public:
	UMyFpsCharacterMovementComponent();
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual FNetworkPredictionData_Client* GetPredictionData_Client() const override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;
	virtual void ControlledCharacterMove(const FVector& Input, float DeltaTime) override;
	virtual void MoveAutonomous(float TimeStamp, float DeltaTime, uint8 Flags, const FVector& Accel) override;
	virtual void UpdateFromCompressedFlags(uint8 Flags) override;
	virtual bool ForcePositionUpdate(float DeltaTime) override;
	virtual bool ClientUpdatePositionAfterServerUpdate() override;
	virtual void ClientHandleMoveResponse(const FCharacterMoveResponseDataContainer& Response) override;

	void ConfigureNetworkMovement();
	void InitializeNetworkMovement();
	void ApplyInitialNetworkTuning();
	bool UsesNetworkMovement() const { return NetworkTuning.bConfigured && NetworkTuning.bAdvancedMovement; }
	bool IsNetworkMovementReady() const { return bNetworkReady; }
	bool IsRestoringCorrection() const { return bRestoringCorrection; }
	bool IsApplyingCommands() const { return bApplyingCommands; }
	bool IsHeld(uint8 Flag) const { return (PendingCommand.Held & Flag) != 0; }
	void SetHeld(uint8 Flag, bool bHeld);
	void QueueEvent(uint8 Event);
	void CancelInput();
	void ResetForOwnerLifecycle();
	/** Called by AMyFpsCharacter::CheckJumpInput BEFORE Super. */
	void PrepareNetworkMove();
	void NetworkMovementModeChanged();
	void ApplyProxyPresentation();

	const FMyFpsMoveCommand& GetActiveCommand() const { return ActiveCommand; }
	void SetReplayCommand(const FMyFpsMoveCommand& Command);
	FMyFpsTraversalState CaptureTraversalState() const;
	void RestoreTraversalState(const FMyFpsTraversalState& State);
	const FMyFpsMovementPresentation& GetPresentation() const { return Presentation; }

protected:
	virtual void OnMovementUpdated(float DeltaTime, const FVector& OldLocation, const FVector& OldVelocity) override;
	virtual void HandleImpact(const FHitResult& Hit, float TimeSlice, const FVector& MoveDelta) override;
	virtual void ServerMoveHandleClientError(float TimeStamp, float DeltaTime, const FVector& Accel,
		const FVector& RelativeLocation, FMovementBaseInterfaceData* Base, FName Bone, uint8 Mode) override;
	virtual void OnClientCorrectionReceived(FNetworkPredictionData_Client_Character& ClientData, float TimeStamp,
		FVector Location, FVector NewVelocity, FMovementBaseInterfaceData* Base, FName Bone,
		bool bHasBase, bool bRelativePosition, uint8 Mode, FVector Gravity) override;

private:
	friend struct FMyFpsMoveResponse;
	friend struct FMyFpsMovementTestAccess;

	UFUNCTION()
	void OnRep_NetworkTuning();
	UFUNCTION()
	void OnRep_Presentation();

	void CaptureServerTuning();
	bool ValidateTuning() const;
	void PublishPresentation();
	AMyFpsCharacter* FpsCharacter() const;

	UPROPERTY(ReplicatedUsing=OnRep_NetworkTuning)
	FMyFpsNetworkMovementTuning NetworkTuning;

	UPROPERTY(ReplicatedUsing=OnRep_Presentation)
	FMyFpsMovementPresentation Presentation;

	FMyFpsNetworkMoveDataContainer MoveData;
	FMyFpsMoveResponse MoveResponse;
	FMyFpsMoveCommand PendingCommand;
	FMyFpsMoveCommand ActiveCommand;
	uint16 NextEventSerial = 0;
	uint16 LastEventSerial = 0;
	bool bNetworkReady = false;
	bool bHasMoveCommand = false;
	bool bPreparedMove = false;
	bool bApplyingCommands = false;
	bool bRestoringCorrection = false;
	bool bAcceptedTraversalCorrection = false;
	bool bLoggedPackedError = false;
	FMyFpsTraversalState PendingTraversal;
	float PendingTraversalTimeStamp = -1.f;
};
