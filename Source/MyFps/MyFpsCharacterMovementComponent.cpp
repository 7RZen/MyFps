#include "MyFpsCharacterMovementComponent.h"
#include "MyFpsCharacter.h"
#include "MyFps.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Net/UnrealNetwork.h"

namespace
{
	enum ETraversalFlags : uint8
	{
		Sprinting = 1, Walking = 2, CtrlHeld = 4, ProneRequested = 8, Sliding = 16, Crouched = 32
	};

	uint32 PhysicsHash(const FMyFpsTraversalState& State)
	{
		uint32 Hash = 0;
		auto Add = [&Hash](float Value)
		{
			// Static settings, not integrated velocity. Quantization also makes invalid reports harmless.
			const int32 Quantized = FMath::IsFinite(Value)
				? FMath::RoundToInt(FMath::Clamp(Value, 0.f, 100000.f) * 1000.f) : -1;
			Hash = HashCombineFast(Hash, GetTypeHash(Quantized));
		};
		auto AddPhysics = [&Add, &Hash](const FMyFpsSlidePhysics& Physics)
		{
			Add(Physics.GroundFriction); Add(Physics.Braking); Add(Physics.BrakingFriction);
			Add(Physics.BrakingFactor); Add(Physics.Acceleration);
			Hash = HashCombineFast(Hash, GetTypeHash(Physics.bSeparateBraking));
		};
		AddPhysics(State.Physics);
		if (State.Flags & Sliding) { AddPhysics(State.SavedPhysics); }
		Add(State.WalkSpeed); Add(State.CrouchSpeed); Add(State.JumpVelocity); Add(State.CrouchedHeight);
		return Hash;
	}

	class FMyFpsClientPredictionData : public FNetworkPredictionData_Client_Character
	{
	public:
		explicit FMyFpsClientPredictionData(const UCharacterMovementComponent& Movement)
			: FNetworkPredictionData_Client_Character(Movement) {}
		virtual FSavedMovePtr AllocateNewMove() override { return FSavedMovePtr(new FMyFpsSavedMove()); }
	};
}

void FMyFpsMoveCommand::Serialize(FArchive& Ar)
{
	Ar.SerializeBits(&Held, 3);
	Ar.SerializeBits(&Events, 5);
	Ar << Serial;
}

void FMyFpsSlidePhysics::Capture(const UCharacterMovementComponent& Movement)
{
	GroundFriction = Movement.GroundFriction;
	Braking = Movement.BrakingDecelerationWalking;
	BrakingFriction = Movement.BrakingFriction;
	BrakingFactor = Movement.BrakingFrictionFactor;
	Acceleration = Movement.MaxAcceleration;
	bSeparateBraking = Movement.bUseSeparateBrakingFriction;
}

void FMyFpsSlidePhysics::Apply(UCharacterMovementComponent& Movement) const
{
	Movement.GroundFriction = GroundFriction;
	Movement.BrakingDecelerationWalking = Braking;
	Movement.BrakingFriction = BrakingFriction;
	Movement.BrakingFrictionFactor = BrakingFactor;
	Movement.MaxAcceleration = Acceleration;
	Movement.bUseSeparateBrakingFriction = bSeparateBraking;
}

void FMyFpsSlidePhysics::Serialize(FArchive& Ar)
{
	Ar << GroundFriction << Braking << BrakingFriction << BrakingFactor << Acceleration;
	Ar.SerializeBits(&bSeparateBraking, 1);
}

bool FMyFpsSlidePhysics::IsFinite() const
{
	for (float Value : { GroundFriction, Braking, BrakingFriction, BrakingFactor, Acceleration })
	{
		if (!FMath::IsFinite(Value) || Value < 0.f) { return false; }
	}
	return true;
}

void FMyFpsNativeJumpState::Serialize(FArchive& Ar)
{
	Ar << Count << PreJumpCount << HoldTime << ForceRemaining;
	Ar.SerializeBits(&bPressed, 1);
	Ar.SerializeBits(&bWasJumping, 1);
}

void FMyFpsTraversalState::Serialize(FArchive& Ar)
{
	Ar.SerializeBits(&Flags, 6);
	Ar << LastEventSerial << Radius << HalfHeight << CrouchedHeight << SlideElapsed << SlideEntrySpeed
		<< WalkSpeed << CrouchSpeed << JumpVelocity;
	Physics.Serialize(Ar);
	SavedPhysics.Serialize(Ar);
	Jump.Serialize(Ar);
	if (Ar.IsLoading() && !IsValid()) { Ar.SetError(); }
}

bool FMyFpsTraversalState::IsValid() const
{
	for (float Value : { Radius, HalfHeight, CrouchedHeight, SlideElapsed, SlideEntrySpeed, WalkSpeed,
		CrouchSpeed, JumpVelocity, Jump.HoldTime, Jump.ForceRemaining })
	{
		if (!FMath::IsFinite(Value) || Value < 0.f) { return false; }
	}
	return Radius > 0.f && HalfHeight >= Radius && CrouchedHeight >= Radius
		&& Physics.IsFinite() && SavedPhysics.IsFinite()
		&& Jump.Count >= 0 && Jump.Count <= 2 && Jump.PreJumpCount >= 0 && Jump.PreJumpCount <= 2;
}

void FMyFpsTraversalReport::Capture(const FMyFpsTraversalState& State)
{
	Flags = State.Flags;
	LastEventSerial = State.LastEventSerial;
	HalfHeight = State.HalfHeight;
	SlideElapsed = State.SlideElapsed;
	SlideEntrySpeed = State.SlideEntrySpeed;
	JumpCount = State.Jump.Count;
	PhysicsHash = ::PhysicsHash(State);
}

void FMyFpsTraversalReport::Serialize(FArchive& Ar)
{
	Ar.SerializeBits(&Flags, 6);
	Ar << LastEventSerial << HalfHeight << SlideElapsed << SlideEntrySpeed << JumpCount << PhysicsHash;
}

bool FMyFpsTraversalReport::Matches(const FMyFpsTraversalState& State) const
{
	return Flags == State.Flags && LastEventSerial == State.LastEventSerial && JumpCount == State.Jump.Count
		&& FMath::IsFinite(HalfHeight) && FMath::IsNearlyEqual(HalfHeight, State.HalfHeight, .01f)
		&& FMath::IsFinite(SlideElapsed) && FMath::IsNearlyEqual(SlideElapsed, State.SlideElapsed, .025f)
		&& FMath::IsFinite(SlideEntrySpeed) && FMath::IsNearlyEqual(SlideEntrySpeed, State.SlideEntrySpeed, 1.f)
		&& PhysicsHash == ::PhysicsHash(State);
}

void FMyFpsSavedMove::Clear()
{
	Super::Clear();
	bAdvanced = false;
	Command = FMyFpsMoveCommand();
	Report = FMyFpsTraversalReport();
}

void FMyFpsSavedMove::SetMoveFor(ACharacter* C, float InDeltaTime, const FVector& Accel,
	FNetworkPredictionData_Client_Character& ClientData)
{
	Super::SetMoveFor(C, InDeltaTime, Accel, ClientData);
	const UMyFpsCharacterMovementComponent* Movement = CastChecked<UMyFpsCharacterMovementComponent>(C->GetCharacterMovement());
	bAdvanced = Movement->UsesNetworkMovement();
	Command = bAdvanced ? Movement->GetActiveCommand() : FMyFpsMoveCommand();
	// Native combining rewinds transform/velocity, not our capsule/boost/timer/physics state.
	// Never combine this path until a complete auxiliary-state rewind is implemented.
	bForceNoCombine |= bAdvanced;
}

uint8 FMyFpsSavedMove::GetCompressedFlags() const
{
	uint8 Flags = Super::GetCompressedFlags();
	if (bAdvanced)
	{
		// Native jump is driven by the fresh, serialed command, not a resubmitted held flag.
		Flags &= uint8(~(FLAG_JumpPressed | FLAG_WantsToCrouch));
		if (Command.Held & MyFpsMove::Ctrl) { Flags |= FLAG_WantsToCrouch; }
		if (Command.Held & MyFpsMove::Sprint) { Flags |= FLAG_Custom_0; }
		if (Command.Held & MyFpsMove::Walk) { Flags |= FLAG_Custom_1; }
	}
	return Flags;
}

void FMyFpsSavedMove::PrepMoveFor(ACharacter* C)
{
	AMyFpsCharacter* Pawn = CastChecked<AMyFpsCharacter>(C);
	const FMyFpsNativeJumpState JumpState = Pawn->CaptureNetworkJumpState();
	Super::PrepMoveFor(C); // Retain native root-motion preparation.
	if (bAdvanced)
	{
		Pawn->RestoreNetworkJumpState(JumpState);
		CastChecked<UMyFpsCharacterMovementComponent>(C->GetCharacterMovement())->SetReplayCommand(Command);
	}
}

void FMyFpsSavedMove::PostUpdate(ACharacter* C, EPostUpdateMode Mode)
{
	Super::PostUpdate(C, Mode);
	if (bAdvanced)
	{
		Report.Capture(CastChecked<UMyFpsCharacterMovementComponent>(C->GetCharacterMovement())->CaptureTraversalState());
	}
}

bool FMyFpsSavedMove::CanCombineWith(const FSavedMovePtr& NewMove, ACharacter* C, float MaxDelta) const
{
	return !bAdvanced && !static_cast<const FMyFpsSavedMove*>(NewMove.Get())->bAdvanced
		&& Super::CanCombineWith(NewMove, C, MaxDelta);
}

bool FMyFpsSavedMove::IsImportantMove(const FSavedMovePtr& LastAckedMove) const
{
	if (bAdvanced && LastAckedMove.IsValid())
	{
		const FMyFpsSavedMove& Previous = static_cast<const FMyFpsSavedMove&>(*LastAckedMove);
		if (Command.Held != Previous.Command.Held || Command.Serial != Previous.Command.Serial
			|| Command.Events != Previous.Command.Events) { return true; }
	}
	return Super::IsImportantMove(LastAckedMove);
}

void FMyFpsNetworkMoveData::ClientFillNetworkMoveData(const FSavedMove_Character& Move, ENetworkMoveType Type)
{
	Super::ClientFillNetworkMoveData(Move, Type);
	const FMyFpsSavedMove& FpsMove = static_cast<const FMyFpsSavedMove&>(Move);
	Command = FpsMove.Command;
	Report = FpsMove.Report;
}

bool FMyFpsNetworkMoveData::Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* Map,
	ENetworkMoveType Type)
{
	const bool bBaseSuccess = Super::Serialize(Movement, Ar, Map, Type);
	Command.Serialize(Ar);
	Report.Serialize(Ar);
	return bBaseSuccess && !Ar.IsError();
}

FMyFpsNetworkMoveDataContainer::FMyFpsNetworkMoveDataContainer()
{
	NewMoveData = &Moves[0];
	PendingMoveData = &Moves[1];
	OldMoveData = &Moves[2];
}

void FMyFpsMoveResponse::ServerFillResponseData(const UCharacterMovementComponent& Movement,
	const FClientAdjustment& Adjustment)
{
	Super::ServerFillResponseData(Movement, Adjustment);
	const UMyFpsCharacterMovementComponent& FpsMovement = *CastChecked<UMyFpsCharacterMovementComponent>(&Movement);
	bHasTraversal = IsCorrection() && FpsMovement.UsesNetworkMovement()
		&& FpsMovement.PendingTraversalTimeStamp == Adjustment.TimeStamp;
	if (bHasTraversal) { State = FpsMovement.PendingTraversal; }
}

bool FMyFpsMoveResponse::Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* Map)
{
	const bool bBaseSuccess = Super::Serialize(Movement, Ar, Map);
	Ar.SerializeBits(&bHasTraversal, 1);
	if (bHasTraversal) { State.Serialize(Ar); }
	return bBaseSuccess && !Ar.IsError();
}

UMyFpsCharacterMovementComponent::UMyFpsCharacterMovementComponent()
{
	SetIsReplicatedByDefault(true);
	SetNetworkMoveDataContainer(MoveData);
	SetMoveResponseDataContainer(MoveResponse);
}

void UMyFpsCharacterMovementComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(UMyFpsCharacterMovementComponent, NetworkTuning, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(UMyFpsCharacterMovementComponent, Presentation, COND_SimulatedOnly);
}

AMyFpsCharacter* UMyFpsCharacterMovementComponent::FpsCharacter() const
{
	return Cast<AMyFpsCharacter>(CharacterOwner);
}

FNetworkPredictionData_Client* UMyFpsCharacterMovementComponent::GetPredictionData_Client() const
{
	if (!ClientPredictionData)
	{
		// CMC owns/deletes this allocation through ResetPredictionData_Client and destruction.
		auto* MutableThis = const_cast<UMyFpsCharacterMovementComponent*>(this);
		MutableThis->ClientPredictionData = new FMyFpsClientPredictionData(*this);
	}
	return ClientPredictionData;
}

void UMyFpsCharacterMovementComponent::ConfigureNetworkMovement()
{
	const ENetMode Mode = GetNetMode();
	if (GetOwner() && GetOwner()->HasAuthority() && (Mode == NM_DedicatedServer || Mode == NM_ListenServer)
		&& !NetworkTuning.bConfigured)
	{
		NetworkTuning.bConfigured = true;
		// Read final Blueprint/tuning values in the character's BeginPlay, not during deferred construction.
		NetworkTuning.bAdvancedMovement = true;
	}
}

void UMyFpsCharacterMovementComponent::CaptureServerTuning()
{
	const AMyFpsCharacter* Pawn = FpsCharacter();
	if (!Pawn) { return; }
	NetworkTuning.bAdvancedMovement = Pawn->bEnableAdvancedMovement;
	NetworkTuning.Values = {
		Pawn->RunMovementSpeed, Pawn->TacticalSprintMovementSpeed, Pawn->WalkMovementSpeed,
		Pawn->CrouchMovementSpeed, Pawn->ProneMovementSpeed, Pawn->CrouchCapsuleHalfHeight,
		Pawn->ProneCapsuleHalfHeight, Pawn->StandingCapsuleHalfHeight,
		Pawn->GetCapsuleComponent()->GetUnscaledCapsuleRadius(), Pawn->NormalJumpVelocity,
		Pawn->SecondJumpVelocity, Pawn->SlideMinimumStartSpeed, Pawn->SlideExitSpeed,
		Pawn->SlideDuration, Pawn->SlideGroundFriction, Pawn->SlideBrakingDeceleration,
		Pawn->SlideStartSpeedMultiplier, GroundFriction, BrakingDecelerationWalking, BrakingFriction,
		BrakingFrictionFactor, MaxAcceleration, bUseSeparateBrakingFriction ? 1.f : 0.f, AirControl,
		BrakingDecelerationFalling, GravityScale, Pawn->CrouchViewDrop, Pawn->ProneViewDrop, Pawn->StanceViewInterpSpeed
	};
	// Reject bad serialized/native settings rather than initialize clients with a different fallback.
	if (NetworkTuning.bAdvancedMovement && !ValidateTuning())
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: invalid server network movement tuning; check player tuning/capsule defaults. Movement remains gated."),
			*GetNameSafe(Pawn));
	}
}

bool UMyFpsCharacterMovementComponent::ValidateTuning() const
{
	if (NetworkTuning.Values.Num() != int32(EMyFpsMovementSetting::Count)) { return false; }
	for (float Value : NetworkTuning.Values)
	{
		if (!FMath::IsFinite(Value) || Value < 0.f || Value > 100000.f) { return false; }
	}
	auto V = [this](EMyFpsMovementSetting Setting) { return NetworkTuning.Values[int32(Setting)]; };
	for (EMyFpsMovementSetting Setting : { EMyFpsMovementSetting::Run, EMyFpsMovementSetting::Sprint,
		EMyFpsMovementSetting::Walk, EMyFpsMovementSetting::Crouch, EMyFpsMovementSetting::Prone,
		EMyFpsMovementSetting::SlideMinimum, EMyFpsMovementSetting::SlideExit, EMyFpsMovementSetting::SlideBraking })
	{
		if (V(Setting) < 1.f) { return false; }
	}
	return V(EMyFpsMovementSetting::Radius) > 0.f
		&& V(EMyFpsMovementSetting::Radius) <= V(EMyFpsMovementSetting::ProneHeight)
		&& V(EMyFpsMovementSetting::ProneHeight) < V(EMyFpsMovementSetting::CrouchHeight)
		&& V(EMyFpsMovementSetting::CrouchHeight) < V(EMyFpsMovementSetting::StandingHeight)
		&& V(EMyFpsMovementSetting::NormalJump) > 0.f
		&& V(EMyFpsMovementSetting::SecondJump) > V(EMyFpsMovementSetting::NormalJump)
		&& V(EMyFpsMovementSetting::SlideDuration) >= .01f
		&& V(EMyFpsMovementSetting::SlideMultiplier) > 0.f
		&& V(EMyFpsMovementSetting::SlideExit) < V(EMyFpsMovementSetting::SlideMinimum);
}

void UMyFpsCharacterMovementComponent::ApplyInitialNetworkTuning()
{
	AMyFpsCharacter* Pawn = FpsCharacter();
	if (!Pawn || !NetworkTuning.bConfigured || bNetworkReady) { return; }
	Pawn->bEnableAdvancedMovement = NetworkTuning.bAdvancedMovement;
	if (!NetworkTuning.bAdvancedMovement || !ValidateTuning()) { return; }
	auto V = [this](EMyFpsMovementSetting Setting) { return NetworkTuning.Values[int32(Setting)]; };
	Pawn->RunMovementSpeed = V(EMyFpsMovementSetting::Run);
	Pawn->TacticalSprintMovementSpeed = V(EMyFpsMovementSetting::Sprint);
	Pawn->WalkMovementSpeed = V(EMyFpsMovementSetting::Walk);
	Pawn->CrouchMovementSpeed = V(EMyFpsMovementSetting::Crouch);
	Pawn->ProneMovementSpeed = V(EMyFpsMovementSetting::Prone);
	Pawn->CrouchCapsuleHalfHeight = V(EMyFpsMovementSetting::CrouchHeight);
	Pawn->ProneCapsuleHalfHeight = V(EMyFpsMovementSetting::ProneHeight);
	Pawn->StandingCapsuleHalfHeight = V(EMyFpsMovementSetting::StandingHeight);
	Pawn->NormalJumpVelocity = V(EMyFpsMovementSetting::NormalJump);
	Pawn->SecondJumpVelocity = V(EMyFpsMovementSetting::SecondJump);
	Pawn->SlideMinimumStartSpeed = V(EMyFpsMovementSetting::SlideMinimum);
	Pawn->SlideExitSpeed = V(EMyFpsMovementSetting::SlideExit);
	Pawn->SlideDuration = V(EMyFpsMovementSetting::SlideDuration);
	Pawn->SlideGroundFriction = V(EMyFpsMovementSetting::SlideFriction);
	Pawn->SlideBrakingDeceleration = V(EMyFpsMovementSetting::SlideBraking);
	Pawn->SlideStartSpeedMultiplier = V(EMyFpsMovementSetting::SlideMultiplier);
	Pawn->CrouchViewDrop = V(EMyFpsMovementSetting::CrouchViewDrop);
	Pawn->ProneViewDrop = V(EMyFpsMovementSetting::ProneViewDrop);
	Pawn->StanceViewInterpSpeed = V(EMyFpsMovementSetting::ViewInterp);
	GroundFriction = V(EMyFpsMovementSetting::GroundFriction);
	BrakingDecelerationWalking = V(EMyFpsMovementSetting::Braking);
	BrakingFriction = V(EMyFpsMovementSetting::BrakingFriction);
	BrakingFrictionFactor = V(EMyFpsMovementSetting::BrakingFactor);
	MaxAcceleration = V(EMyFpsMovementSetting::Acceleration);
	bUseSeparateBrakingFriction = V(EMyFpsMovementSetting::SeparateBraking) != 0.f;
	AirControl = V(EMyFpsMovementSetting::AirControl);
	BrakingDecelerationFalling = V(EMyFpsMovementSetting::FallingBraking);
	GravityScale = V(EMyFpsMovementSetting::GravityScale);
	JumpZVelocity = Pawn->NormalJumpVelocity;
	Pawn->JumpMaxCount = 2;
	Pawn->JumpMaxHoldTime = 0.f;
	SetCrouchedHalfHeight(Pawn->CrouchCapsuleHalfHeight);
	GetNavAgentPropertiesRef().bCanCrouch = true;
	bCanWalkOffLedgesWhenCrouching = true;
	if (!bNetworkReady)
	{
		Pawn->GetCapsuleComponent()->SetCapsuleSize(V(EMyFpsMovementSetting::Radius), Pawn->StandingCapsuleHalfHeight, false);
	}
}

void UMyFpsCharacterMovementComponent::InitializeNetworkMovement()
{
	AMyFpsCharacter* Pawn = FpsCharacter();
	if (!Pawn || !NetworkTuning.bConfigured || bNetworkReady) { return; }
	if (Pawn->HasAuthority()) { CaptureServerTuning(); }
	if (!NetworkTuning.bAdvancedMovement) { return; } // Horror/other opt-outs stay on native, unchanged behavior.
	if (!ValidateTuning())
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: missing/invalid immutable network movement settings; refusing simulation."),
			*GetNameSafe(Pawn));
		return;
	}
	ApplyInitialNetworkTuning();
	if (!Pawn->bMovementInitialized) { return; } // OnRep may precede the character's BeginPlay.
	bNetworkReady = true;
	Pawn->UpdateMovementSpeed();
	if (Pawn->HasAuthority()) { PublishPresentation(); }
	else { ApplyProxyPresentation(); }
}

void UMyFpsCharacterMovementComponent::OnRep_NetworkTuning()
{
	ApplyInitialNetworkTuning();
	if (AMyFpsCharacter* Pawn = FpsCharacter())
	{
		// Initial component replication can precede or follow the actor's BeginPlay.
		if (Pawn->HasActorBegunPlay()) { Pawn->InitializeAdvancedMovement(); }
	}
	InitializeNetworkMovement();
}

void UMyFpsCharacterMovementComponent::TickComponent(float DeltaTime, ELevelTick TickType,
	FActorComponentTickFunction* TickFunction)
{
	if (UsesNetworkMovement())
	{
		if (!bNetworkReady) { return; }
		if (!ShouldUsePackedMovementRPCs())
		{
			if (!bLoggedPackedError)
			{
				UE_LOG(LogMyFps, Error, TEXT("%s: predicted traversal requires UE packed movement RPCs; movement is gated."),
					*GetNameSafe(GetOwner()));
				bLoggedPackedError = true;
			}
			return;
		}
	}
	Super::TickComponent(DeltaTime, TickType, TickFunction);
}

void UMyFpsCharacterMovementComponent::SetHeld(uint8 Flag, bool bHeld)
{
	const bool bWasHeld = IsHeld(Flag);
	if (bHeld) { PendingCommand.Held |= Flag; }
	else { PendingCommand.Held &= ~Flag; }
	if (Flag == MyFpsMove::Ctrl && bHeld && !bWasHeld) { QueueEvent(MyFpsMove::CtrlPress); }
}

void UMyFpsCharacterMovementComponent::QueueEvent(uint8 Event)
{
	PendingCommand.Events |= Event;
}

void UMyFpsCharacterMovementComponent::CancelInput()
{
	PendingCommand.Held = 0;
	PendingCommand.Events = MyFpsMove::Cancel; // Discard any unconsumed jump/slide/toggle.
}

void UMyFpsCharacterMovementComponent::ControlledCharacterMove(const FVector& Input, float DeltaTime)
{
	if (!UsesNetworkMovement()) { Super::ControlledCharacterMove(Input, DeltaTime); return; }
	if (!bNetworkReady) { return; }
	if (CharacterOwner->GetLocalRole() == ROLE_AutonomousProxy)
	{
		const APlayerController* PC = Cast<APlayerController>(CharacterOwner->GetController());
		// Native ReplicateMoveToServer would bail out AFTER CheckJumpInput. Do not consume a command
		// or apply an unrecorded boost/jump before the owning controller is ready to save/send moves.
		if (PC && (PC->AcknowledgedPawn != CharacterOwner || !PC->Player)) { return; }
	}
	if (AMyFpsCharacter* Pawn = FpsCharacter())
	{
		if (!Pawn->CanUseAdvancedMovement())
		{
			CancelInput();
			Pawn->ResetAdvancedMovementInput();
		}
		else { Pawn->ReconcileAdvancedMovementInput(); }
	}
	ActiveCommand = PendingCommand;
	if (ActiveCommand.Events) { ActiveCommand.Serial = ++NextEventSerial; }
	else { ActiveCommand.Serial = NextEventSerial; }
	PendingCommand.Events = 0;
	bHasMoveCommand = true;
	bPreparedMove = false;
	// UE 5.8 calls CheckJumpInput here BEFORE acceleration, SetMoveFor, and PerformMovement.
	Super::ControlledCharacterMove(Input, DeltaTime);
	bHasMoveCommand = false;
	bPreparedMove = false;
}

void UMyFpsCharacterMovementComponent::SetReplayCommand(const FMyFpsMoveCommand& Command)
{
	ActiveCommand = Command;
	bHasMoveCommand = true;
	bPreparedMove = false;
}

void UMyFpsCharacterMovementComponent::MoveAutonomous(float TimeStamp, float DeltaTime, uint8 Flags, const FVector& Accel)
{
	if (!UsesNetworkMovement()) { Super::MoveAutonomous(TimeStamp, DeltaTime, Flags, Accel); return; }
	// Do not accept the legacy RPC path without the command payload, or simulate before server tuning arrives.
	if (!bNetworkReady || !ShouldUsePackedMovementRPCs() || !GetCurrentNetworkMoveData()) { return; }
	SetReplayCommand(static_cast<const FMyFpsNetworkMoveData*>(GetCurrentNetworkMoveData())->Command);
	Super::MoveAutonomous(TimeStamp, DeltaTime, Flags, Accel);
	bHasMoveCommand = false;
	bPreparedMove = false;
}

void UMyFpsCharacterMovementComponent::UpdateFromCompressedFlags(uint8 Flags)
{
	if (!UsesNetworkMovement()) { Super::UpdateFromCompressedFlags(Flags); return; }
	// Preserve the native crouch/jump machinery, but never turn a stale jump bit into a fresh press.
	Super::UpdateFromCompressedFlags(uint8(Flags & ~FSavedMove_Character::FLAG_JumpPressed));
	ActiveCommand.Held = 0;
	if (Flags & FSavedMove_Character::FLAG_Custom_0) { ActiveCommand.Held |= MyFpsMove::Sprint; }
	if (Flags & FSavedMove_Character::FLAG_Custom_1) { ActiveCommand.Held |= MyFpsMove::Walk; }
	if (Flags & FSavedMove_Character::FLAG_WantsToCrouch) { ActiveCommand.Held |= MyFpsMove::Ctrl; }
}

void UMyFpsCharacterMovementComponent::PrepareNetworkMove()
{
	AMyFpsCharacter* Pawn = FpsCharacter();
	if (!Pawn || !UsesNetworkMovement() || !bNetworkReady || bPreparedMove) { return; }
	bPreparedMove = true;
	TGuardValue<bool> Applying(bApplyingCommands, true);
	const bool bFreshEvents = bHasMoveCommand && ActiveCommand.Events
		&& MyFpsMove::IsNewSerial(ActiveCommand.Serial, LastEventSerial);
	const uint8 Events = bFreshEvents ? ActiveCommand.Events : 0;
	if (bFreshEvents) { LastEventSerial = ActiveCommand.Serial; } // Rejected events are consumed too.
	Pawn->bPressedJump = false;
	Pawn->bWasJumping = false;
	Pawn->JumpKeyHoldTime = 0.f;
	Pawn->SetNetworkJumpForceRemaining(0.f);
	if (!Pawn->CanSimulateAdvancedMovement())
	{
		Pawn->bSprintHeld = Pawn->bWalkHeld = Pawn->bCrouchHeld = Pawn->bProneRequested = false;
		Pawn->EndSlide();
		Pawn->UpdateStance();
		return;
	}
	const bool bWasCtrlHeld = Pawn->bCrouchHeld;
	Pawn->bSprintHeld = (ActiveCommand.Held & MyFpsMove::Sprint) != 0;
	Pawn->bWalkHeld = (ActiveCommand.Held & MyFpsMove::Walk) != 0;
	Pawn->bCrouchHeld = (ActiveCommand.Held & MyFpsMove::Ctrl) != 0;
	if (Events & MyFpsMove::Cancel)
	{
		Pawn->bProneRequested = false;
		Pawn->EndSlide();
	}
	if ((Events & MyFpsMove::Prone) && IsMovingOnGround() && !Pawn->bSliding)
	{
		Pawn->bProneRequested = !Pawn->bProneRequested;
	}
	// A raw Ctrl press wins over a toggle, including press/release within a single move.
	if ((Events & MyFpsMove::CtrlPress) || (Pawn->bCrouchHeld && !bWasCtrlHeld)) { Pawn->bProneRequested = false; }
	Pawn->UpdateStance();
	if (Events & MyFpsMove::Slide) { Pawn->TryStartSlide(); } // Server speed/ground/stance/clearance validation.
	if (Events & MyFpsMove::Jump)
	{
		Pawn->bProneRequested = Pawn->bCrouchHeld = false;
		Pawn->EndSlide();
		Pawn->UpdateStance();
		// Reject a blocked expansion NOW. No held/queued jump can fire later when the ceiling clears.
		if (!Pawn->IsCrouched() && Pawn->CanJump())
		{
			JumpZVelocity = IsFalling() ? Pawn->SecondJumpVelocity : Pawn->NormalJumpVelocity;
			Pawn->Jump();
		}
	}
}

bool UMyFpsCharacterMovementComponent::ForcePositionUpdate(float DeltaTime)
{
	if (!UsesNetworkMovement()) { return Super::ForcePositionUpdate(DeltaTime); }
	if (!bNetworkReady) { return false; }
	const AMyFpsCharacter* Pawn = FpsCharacter();
	ActiveCommand = FMyFpsMoveCommand();
	ActiveCommand.Held = uint8((Pawn->bSprintHeld ? MyFpsMove::Sprint : 0)
		| (Pawn->bWalkHeld ? MyFpsMove::Walk : 0) | (Pawn->bCrouchHeld ? MyFpsMove::Ctrl : 0));
	bHasMoveCommand = true;
	bPreparedMove = false;
	const bool bResult = Super::ForcePositionUpdate(DeltaTime); // Held intent only: never repeat one-shot events.
	bHasMoveCommand = false;
	bPreparedMove = false;
	return bResult;
}

void UMyFpsCharacterMovementComponent::OnMovementUpdated(float DeltaTime, const FVector& OldLocation,
	const FVector& OldVelocity)
{
	Super::OnMovementUpdated(DeltaTime, OldLocation, OldVelocity);
	AMyFpsCharacter* Pawn = FpsCharacter();
	if (!UsesNetworkMovement() || !bNetworkReady || !Pawn || Pawn->GetLocalRole() == ROLE_SimulatedProxy
		|| bRestoringCorrection) { return; }
	if (Pawn->bSliding)
	{
		Pawn->SlideElapsed += DeltaTime;
		if (!IsMovingOnGround() || Pawn->SlideElapsed >= Pawn->SlideDuration || Velocity.Size2D() < Pawn->SlideExitSpeed)
		{
			Pawn->EndSlide();
		}
	}
	Pawn->UpdateStance();
	if (!Pawn->bClientUpdating) { Pawn->UpdatePlayerFootstepNoise(DeltaTime, OldLocation, OldVelocity); }
	if (Pawn->HasAuthority()) { PublishPresentation(); }
}

void UMyFpsCharacterMovementComponent::HandleImpact(const FHitResult& Hit, float TimeSlice, const FVector& MoveDelta)
{
	Super::HandleImpact(Hit, TimeSlice, MoveDelta);
	AMyFpsCharacter* Pawn = FpsCharacter();
	if (UsesNetworkMovement() && Pawn && Pawn->bSliding && !bRestoringCorrection
		&& Hit.bBlockingHit && !IsWalkable(Hit)
		&& FVector::DotProduct(Hit.ImpactNormal.GetSafeNormal2D(), MoveDelta.GetSafeNormal2D()) < -.2f)
	{
		Pawn->EndSlide();
	}
}

void UMyFpsCharacterMovementComponent::NetworkMovementModeChanged()
{
	AMyFpsCharacter* Pawn = FpsCharacter();
	if (!Pawn || !bNetworkReady || bRestoringCorrection || Pawn->GetLocalRole() == ROLE_SimulatedProxy) { return; }
	if (IsMovingOnGround()) { JumpZVelocity = Pawn->NormalJumpVelocity; }
	else { Pawn->EndSlide(); }
	if (!IsMovingOnGround() && !IsFalling())
	{
		Pawn->bSprintHeld = Pawn->bWalkHeld = Pawn->bCrouchHeld = Pawn->bProneRequested = false;
		Pawn->UpdateMovementSpeed();
	}
	if (Pawn->HasAuthority()) { PublishPresentation(); }
}

FMyFpsTraversalState UMyFpsCharacterMovementComponent::CaptureTraversalState() const
{
	FMyFpsTraversalState State;
	const AMyFpsCharacter* Pawn = FpsCharacter();
	if (!Pawn) { return State; }
	State.Flags = uint8((Pawn->bSprintHeld ? Sprinting : 0) | (Pawn->bWalkHeld ? Walking : 0)
		| (Pawn->bCrouchHeld ? CtrlHeld : 0) | (Pawn->bProneRequested ? ProneRequested : 0)
		| (Pawn->bSliding ? Sliding : 0) | (Pawn->IsCrouched() ? Crouched : 0));
	State.LastEventSerial = LastEventSerial;
	State.Radius = Pawn->GetCapsuleComponent()->GetUnscaledCapsuleRadius();
	State.HalfHeight = Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
	State.CrouchedHeight = GetCrouchedHalfHeight();
	State.SlideElapsed = Pawn->SlideElapsed;
	State.SlideEntrySpeed = Pawn->SlideEntrySpeed;
	State.WalkSpeed = MaxWalkSpeed;
	State.CrouchSpeed = MaxWalkSpeedCrouched;
	State.JumpVelocity = JumpZVelocity;
	State.Physics.Capture(*this);
	State.SavedPhysics.GroundFriction = Pawn->SavedGroundFriction;
	State.SavedPhysics.Braking = Pawn->SavedBrakingDeceleration;
	State.SavedPhysics.BrakingFriction = Pawn->SavedBrakingFriction;
	State.SavedPhysics.BrakingFactor = Pawn->SavedBrakingFrictionFactor;
	State.SavedPhysics.Acceleration = Pawn->SavedMaxAcceleration;
	State.SavedPhysics.bSeparateBraking = Pawn->bSavedUseSeparateBrakingFriction;
	State.Jump = Pawn->CaptureNetworkJumpState();
	return State;
}

void UMyFpsCharacterMovementComponent::RestoreTraversalState(const FMyFpsTraversalState& State)
{
	AMyFpsCharacter* Pawn = FpsCharacter();
	if (!Pawn || !State.IsValid()) { return; }
	Pawn->bSprintHeld = (State.Flags & Sprinting) != 0;
	Pawn->bWalkHeld = (State.Flags & Walking) != 0;
	Pawn->bCrouchHeld = (State.Flags & CtrlHeld) != 0;
	Pawn->bProneRequested = (State.Flags & ProneRequested) != 0;
	Pawn->bSliding = (State.Flags & Sliding) != 0;
	LastEventSerial = State.LastEventSerial;
	if (MyFpsMove::IsNewSerial(LastEventSerial, NextEventSerial)) { NextEventSerial = LastEventSerial; }
	Pawn->SlideElapsed = State.SlideElapsed;
	Pawn->SlideEntrySpeed = State.SlideEntrySpeed;
	Pawn->SavedGroundFriction = State.SavedPhysics.GroundFriction;
	Pawn->SavedBrakingDeceleration = State.SavedPhysics.Braking;
	Pawn->SavedBrakingFriction = State.SavedPhysics.BrakingFriction;
	Pawn->SavedBrakingFrictionFactor = State.SavedPhysics.BrakingFactor;
	Pawn->SavedMaxAcceleration = State.SavedPhysics.Acceleration;
	Pawn->bSavedUseSeparateBrakingFriction = State.SavedPhysics.bSeparateBraking;
	State.Physics.Apply(*this);
	MaxWalkSpeed = State.WalkSpeed;
	MaxWalkSpeedCrouched = State.CrouchSpeed;
	JumpZVelocity = State.JumpVelocity;
	SetCrouchedHalfHeight(State.CrouchedHeight);
	bWantsToCrouch = Pawn->bSliding || Pawn->bProneRequested || Pawn->bCrouchHeld;
	Pawn->RestoreNetworkJumpState(State.Jump);
	Pawn->RestoreNetworkCapsule(State.Radius, State.HalfHeight, (State.Flags & Crouched) != 0);
	// No Crouch/UnCrouch, velocity boost, clearance query, gameplay events, or input reset here.
}

void UMyFpsCharacterMovementComponent::ServerMoveHandleClientError(float TimeStamp, float DeltaTime,
	const FVector& Accel, const FVector& RelativeLocation, FMovementBaseInterfaceData* Base, FName Bone, uint8 Mode)
{
	if (UsesNetworkMovement() && bNetworkReady && GetCurrentNetworkMoveData())
	{
		const FMyFpsNetworkMoveData& Data = *static_cast<const FMyFpsNetworkMoveData*>(GetCurrentNetworkMoveData());
		if (!Data.Report.Matches(CaptureTraversalState()))
		{
			// Also correct non-positional errors (e.g. stationary prone rejection or a rejected fresh jump).
			// Never copy any reported result into authoritative state.
			GetPredictionData_Server_Character()->bForceClientUpdate = true;
		}
	}
	Super::ServerMoveHandleClientError(TimeStamp, DeltaTime, Accel, RelativeLocation, Base, Bone, Mode);
	if (UsesNetworkMovement() && GetPredictionData_Server_Character()->PendingAdjustment.TimeStamp == TimeStamp)
	{
		// Snapshot HERE, not in ServerFillResponseData: other pending/old/forced moves can run before send.
		PendingTraversal = CaptureTraversalState();
		PendingTraversalTimeStamp = TimeStamp;
	}
}

void UMyFpsCharacterMovementComponent::OnClientCorrectionReceived(FNetworkPredictionData_Client_Character& ClientData,
	float TimeStamp, FVector Location, FVector NewVelocity, FMovementBaseInterfaceData* Base, FName Bone,
	bool bHasBase, bool bRelativePosition, uint8 Mode, FVector Gravity)
{
	// Native code calls this only after resolving the base and acknowledging an existing saved move.
	if (UsesNetworkMovement() && bNetworkReady && MoveResponse.bHasTraversal
		&& MoveResponse.ClientAdjustment.TimeStamp == TimeStamp)
	{
		RestoreTraversalState(MoveResponse.State); // Correct capsule before native floor/base/position correction.
		bAcceptedTraversalCorrection = true;
	}
	Super::OnClientCorrectionReceived(ClientData, TimeStamp, Location, NewVelocity, Base, Bone,
		bHasBase, bRelativePosition, Mode, Gravity);
}

void UMyFpsCharacterMovementComponent::ClientHandleMoveResponse(const FCharacterMoveResponseDataContainer& Response)
{
	if (!UsesNetworkMovement()) { Super::ClientHandleMoveResponse(Response); return; }
	if (!bNetworkReady) { return; }
	const FMyFpsMoveResponse& FpsResponse = static_cast<const FMyFpsMoveResponse&>(Response);
	if (Response.IsCorrection() && !FpsResponse.bHasTraversal)
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: rejected an unpaired traversal correction at %.3f."),
			*GetNameSafe(GetOwner()), Response.ClientAdjustment.TimeStamp);
		return;
	}
	TGuardValue<bool> Restoring(bRestoringCorrection, Response.IsCorrection());
	bAcceptedTraversalCorrection = false;
	// Only native accepted corrections reach OnClientCorrectionReceived. Stale/unresolved responses cannot seed state.
	Super::ClientHandleMoveResponse(Response);
	if (Response.IsCorrection() && bAcceptedTraversalCorrection)
	{
		// Native ApplyNetworkMovementMode can reset jump counts; restore exact server bookkeeping afterward.
		RestoreTraversalState(FpsResponse.State);
	}
}

bool UMyFpsCharacterMovementComponent::ClientUpdatePositionAfterServerUpdate()
{
	if (!UsesNetworkMovement()) { return Super::ClientUpdatePositionAfterServerUpdate(); }
	const bool bResult = Super::ClientUpdatePositionAfterServerUpdate();
	// Native replay restores the pre-replay bWantsToCrouch/pressed-jump flags; use replayed actual intent instead.
	if (AMyFpsCharacter* Pawn = FpsCharacter())
	{
		bWantsToCrouch = Pawn->bSliding || Pawn->bProneRequested || Pawn->bCrouchHeld;
		Pawn->bPressedJump = false;
	}
	bHasMoveCommand = false;
	bPreparedMove = false;
	return bResult;
}

void UMyFpsCharacterMovementComponent::PublishPresentation()
{
	const AMyFpsCharacter* Pawn = FpsCharacter();
	if (!Pawn || !Pawn->HasAuthority()) { return; }
	Presentation.Stance = uint8(Pawn->GetMovementStance());
	Presentation.HalfHeight = Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
	Presentation.bSprinting = Pawn->IsTacticalSprinting();
}

void UMyFpsCharacterMovementComponent::OnRep_Presentation()
{
	ApplyProxyPresentation();
}

void UMyFpsCharacterMovementComponent::ApplyProxyPresentation()
{
	AMyFpsCharacter* Pawn = FpsCharacter();
	if (!Pawn || !UsesNetworkMovement() || !bNetworkReady || Pawn->GetLocalRole() != ROLE_SimulatedProxy) { return; }
	const float OldHalfHeight = Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
	const bool bCrouched = Presentation.Stance != uint8(EFpsMovementStance::Standing);
	Pawn->bSliding = Presentation.Stance == uint8(EFpsMovementStance::Sliding);
	Pawn->RestoreNetworkCapsule(Pawn->GetCapsuleComponent()->GetUnscaledCapsuleRadius(), Presentation.HalfHeight, bCrouched);
	if (Pawn->HasActorBegunPlay() && !FMath::IsNearlyEqual(OldHalfHeight, Presentation.HalfHeight))
	{
		// Native Crouch/UnCrouch excludes capsule-height changes from proxy mesh smoothing.
		// Use the actual previous height (also handles prone <-> crouch), and do this only once:
		// both native bIsCrouched and our persistent presentation can notify in the same bunch.
		auto* ClientData = static_cast<FNetworkPredictionData_Client_Character*>(GetPredictionData_Client());
		const float MeshAdjust = (OldHalfHeight - Presentation.HalfHeight) * Pawn->GetCapsuleComponent()->GetShapeScale();
		ClientData->MeshTranslationOffset -= MeshAdjust * -GetGravityDirection();
		ClientData->OriginalMeshTranslationOffset = ClientData->MeshTranslationOffset;
	}
}

void UMyFpsCharacterMovementComponent::ResetForOwnerLifecycle()
{
	if (!UsesNetworkMovement()) { return; }
	AMyFpsCharacter* Pawn = FpsCharacter();
	if (Pawn && Pawn->GetLocalRole() != ROLE_SimulatedProxy)
	{
		Pawn->bSprintHeld = Pawn->bWalkHeld = Pawn->bCrouchHeld = Pawn->bProneRequested = false;
		Pawn->EndSlide();
		// EndSlide is a no-op when not sliding; ordinary stance reconciliation still needs to try clearance.
		Pawn->UpdateStance();
		Pawn->StopJumping();
		if (Pawn->HasAuthority()) { PublishPresentation(); }
	}
	PendingCommand = FMyFpsMoveCommand();
	PendingCommand.Events = MyFpsMove::Cancel;
	ActiveCommand = FMyFpsMoveCommand();
	bHasMoveCommand = bPreparedMove = false;
	PendingTraversalTimeStamp = -1.f;
	// Keep serials monotonic across restarts of the SAME pawn, including already-in-flight packets.
	ResetPredictionData_Client();
}
