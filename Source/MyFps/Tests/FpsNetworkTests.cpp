#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "ArmedFpsCharacter.h"
#include "MyFpsNetworkGameMode.h"
#include "MyFpsCharacterMovementComponent.h"
#include "PostOfficeObjective.h"
#include "ShooterNPC.h"
#include "ShooterProjectile.h"
#include "ShooterWeapon.h"
#include "Engine/DamageEvents.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/PlayerController.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/BitReader.h"
#include "Serialization/BitWriter.h"
#include "UObject/UnrealType.h"
#include <limits>

/** Native fixture access only; no shipping test setters/RPCs or real session/driver are introduced. */
struct FMyFpsMovementTestAccess
{
	static void Initialize(AMyFpsCharacter& Pawn)
	{
		Pawn.bMovementInitialized = true;
		Pawn.bEnableAdvancedMovement = true;
		Pawn.StandingCapsuleHalfHeight = Pawn.GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
		UMyFpsCharacterMovementComponent& Movement = *Pawn.GetFpsCharacterMovement();
		Movement.GetNavAgentPropertiesRef().bCanCrouch = true;
		// This world skips BeginPlay, so explicitly activate native movement before configuring simulation.
		Movement.Activate();
		Movement.SetMovementMode(MOVE_Falling);
		Movement.SetMovementMode(MOVE_Walking);
		// Isolate the opt-in simulation in a native standalone fixture without a socket/Steam/Blueprint BeginPlay.
		Movement.NetworkTuning.bConfigured = true;
		Movement.InitializeNetworkMovement();
	}

	static void Command(AMyFpsCharacter& Pawn, uint16 Serial, uint8 Events, uint8 Held = 0)
	{
		FMyFpsMoveCommand Command;
		Command.Serial = Serial;
		Command.Events = Events;
		Command.Held = Held;
		Pawn.GetFpsCharacterMovement()->SetReplayCommand(Command);
		Pawn.CheckJumpInput(1.f / 60.f);
	}

	static void EndSlide(AMyFpsCharacter& Pawn) { Pawn.EndSlide(); }
	static bool IsSliding(const AMyFpsCharacter& Pawn) { return Pawn.bSliding; }
	static bool CanSimulate(const AMyFpsCharacter& Pawn) { return Pawn.CanSimulateAdvancedMovement(); }
	static bool CanTakeInput(const AMyFpsCharacter& Pawn) { return Pawn.CanUseAdvancedMovement(); }
	static void CachePending(UMyFpsCharacterMovementComponent& Movement, float TimeStamp)
	{
		Movement.PendingTraversal = Movement.CaptureTraversalState();
		Movement.PendingTraversalTimeStamp = TimeStamp;
	}
	static void ReapplyFrozenTuning(UMyFpsCharacterMovementComponent& Movement)
	{
		Movement.bNetworkReady = false;
		Movement.ApplyInitialNetworkTuning();
		Movement.bNetworkReady = true;
	}
	static void ProxyPresentation(UMyFpsCharacterMovementComponent& Movement, EFpsMovementStance Stance, float Height)
	{
		Movement.Presentation.Stance = uint8(Stance);
		Movement.Presentation.HalfHeight = Height;
		Movement.Presentation.bSprinting = false;
		Movement.ApplyProxyPresentation();
	}
};

namespace FpsNetworkTests
{
	/** Native authority tests, not a substitute for an actual multi-process net-driver test. */
	struct FTestWorld
	{
		UWorld* World = nullptr;

		FTestWorld()
		{
			if (!GEngine) { return; }
			const UWorld::InitializationValues Values = UWorld::InitializationValues()
				.AllowAudioPlayback(false).RequiresHitProxies(false).CreatePhysicsScene(true)
				.CreateNavigation(false).CreateAISystem(false).CreateFXSystem(false);
			World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true,
				ERHIFeatureLevel::Num, &Values);
			if (World) { GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World); }
			// Intentionally no BeginPlay: native combat guards can be tested without loading a map/loadout/UI.
		}

		~FTestWorld()
		{
			if (World)
			{
				World->DestroyWorld(false);
				GEngine->DestroyWorldContext(World);
			}
		}
	};

	UBoxComponent* AddBox(UWorld& World, FVector Center, FVector Extent)
	{
		AActor* Actor = World.SpawnActor<AActor>();
		if (!Actor) { return nullptr; }
		UBoxComponent* Box = NewObject<UBoxComponent>(Actor);
		Actor->SetRootComponent(Box);
		Actor->AddInstanceComponent(Box);
		Box->SetBoxExtent(Extent);
		Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Box->SetCollisionObjectType(ECC_WorldStatic);
		Box->SetCollisionResponseToAllChannels(ECR_Block);
		Box->RegisterComponent();
		Actor->SetActorLocation(Center);
		return Box;
	}

	AArmedFpsCharacter* MovementPawn(UWorld& World)
	{
		AArmedFpsCharacter* Pawn = World.SpawnActor<AArmedFpsCharacter>();
		APlayerController* Controller = World.SpawnActor<APlayerController>();
		if (!Pawn || !Controller) { return nullptr; }
		Controller->Possess(Pawn);
		// Remote command simulation must work without enabling the pawn's local input stack.
		Pawn->DisableInput(Controller);
		FMyFpsMovementTestAccess::Initialize(*Pawn);
		return Pawn;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkReplicationContract, "MyFps.Network.ReplicationContracts",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkReplicationContract::RunTest(const FString& Parameters)
{
	const auto CheckProperty = [this](UClass* Class, const FName Name, bool bNotify)
	{
		const FProperty* Property = FindFProperty<FProperty>(Class, Name);
		if (!TestNotNull(*FString::Printf(TEXT("%s.%s exists"), *Class->GetName(), *Name.ToString()), Property)) { return; }
		TestTrue(*FString::Printf(TEXT("%s is replicated"), *Name.ToString()), Property->HasAnyPropertyFlags(CPF_Net));
		if (bNotify)
		{
			TestTrue(*FString::Printf(TEXT("%s has persistent-state notification"), *Name.ToString()),
				Property->HasAnyPropertyFlags(CPF_RepNotify));
		}
	};
	CheckProperty(AShooterCharacter::StaticClass(), TEXT("CurrentHP"), true);
	CheckProperty(AShooterCharacter::StaticClass(), TEXT("bDead"), true);
	CheckProperty(AShooterCharacter::StaticClass(), TEXT("OwnedWeapons"), true);
	CheckProperty(AShooterCharacter::StaticClass(), TEXT("CurrentWeapon"), true);
	CheckProperty(AArmedFpsCharacter::StaticClass(), TEXT("StartingWeapons"), true);
	CheckProperty(AArmedFpsCharacter::StaticClass(), TEXT("bWeaponHolstered"), true);
	CheckProperty(AShooterWeapon::StaticClass(), TEXT("CurrentBullets"), true);
	CheckProperty(AShooterWeapon::StaticClass(), TEXT("bReloading"), true);
	CheckProperty(AShooterWeapon::StaticClass(), TEXT("AmmoType"), true);
	CheckProperty(AShooterWeapon::StaticClass(), TEXT("bIsActive"), true);
	CheckProperty(AShooterNPC::StaticClass(), TEXT("CurrentHP"), false);
	CheckProperty(AShooterNPC::StaticClass(), TEXT("bIsDead"), true);
	CheckProperty(AShooterProjectile::StaticClass(), TEXT("bHit"), true);
	CheckProperty(APostOfficeObjective::StaticClass(), TEXT("Status"), true);
	CheckProperty(APostOfficeObjective::StaticClass(), TEXT("RemainingGuards"), true);
	CheckProperty(APostOfficeObjective::StaticClass(), TEXT("PlayerRoster"), false);
	CheckProperty(APostOfficeObjective::StaticClass(), TEXT("LivingPlayers"), false);
	CheckProperty(UMyFpsCharacterMovementComponent::StaticClass(), TEXT("NetworkTuning"), true);
	CheckProperty(UMyFpsCharacterMovementComponent::StaticClass(), TEXT("Presentation"), true);

	for (const FName Name : { FName(TEXT("ServerSetFiring")), FName(TEXT("ServerAmmoOperation")) })
	{
		const UFunction* Function = AShooterWeapon::StaticClass()->FindFunctionByName(Name);
		if (TestNotNull(*Name.ToString(), Function))
		{
			TestTrue(TEXT("Combat request is an owning-connection server RPC"),
				Function->HasAllFunctionFlags(FUNC_Net | FUNC_NetServer | FUNC_NetReliable));
		}
	}
	TestTrue(TEXT("Projectiles replicate movement"), GetDefault<AShooterProjectile>()->IsReplicatingMovement());
	TestTrue(TEXT("NPCs replicate movement"), GetDefault<AShooterNPC>()->IsReplicatingMovement());
	TestEqual(TEXT("Network roster advertises the hard server cap"),
		GetDefault<AMyFpsNetworkGameState>()->GetPlayerLimit(), AMyFpsNetworkGameMode::PlayerLimit);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkDamageAuthority, "MyFps.Network.DamageAuthority",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkDamageAuthority::RunTest(const FString& Parameters)
{
	FpsNetworkTests::FTestWorld Fixture;
	if (!TestNotNull(TEXT("Isolated world"), Fixture.World)) { return false; }
	AArmedFpsCharacter* Pawn = Fixture.World->SpawnActor<AArmedFpsCharacter>();
	FFloatProperty* Health = FindFProperty<FFloatProperty>(AShooterCharacter::StaticClass(), TEXT("CurrentHP"));
	if (!TestNotNull(TEXT("Native player"), Pawn) || !TestNotNull(TEXT("Health property"), Health)) { return false; }
	Health->SetPropertyValue_InContainer(Pawn, 100.0f);
	const FDamageEvent Event;

	Pawn->SetRole(ROLE_SimulatedProxy);
	TestEqual(TEXT("Client damage returns zero"), Pawn->TakeDamage(25.0f, Event, nullptr, nullptr), 0.0f);
	TestEqual(TEXT("Client cannot reduce health"), Pawn->GetCurrentHealth(), 100.0f);
	Pawn->SetRole(ROLE_Authority);
	TestEqual(TEXT("Authority applies FFA damage without a team filter"), Pawn->TakeDamage(25.0f, Event, nullptr, nullptr), 25.0f);
	TestEqual(TEXT("Authority health reduced"), Pawn->GetCurrentHealth(), 75.0f);
	TestEqual(TEXT("Negative damage rejected"), Pawn->TakeDamage(-25.0f, Event, nullptr, nullptr), 0.0f);
	TestEqual(TEXT("NaN damage rejected"),
		Pawn->TakeDamage(std::numeric_limits<float>::quiet_NaN(), Event, nullptr, nullptr), 0.0f);
	TestEqual(TEXT("Invalid damage leaves health intact"), Pawn->GetCurrentHealth(), 75.0f);
	Pawn->TakeDamage(1000.0f, Event, nullptr, nullptr);
	TestEqual(TEXT("Lethal damage clamps health"), Pawn->GetCurrentHealth(), 0.0f);
	TestTrue(TEXT("Death is persistent"), Pawn->IsDead());
	TestEqual(TEXT("Duplicate death damage is ignored"), Pawn->TakeDamage(10.0f, Event, nullptr, nullptr), 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkConnectionCap, "MyFps.Network.ConnectionCap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkConnectionCap::RunTest(const FString& Parameters)
{
	FpsNetworkTests::FTestWorld Fixture;
	if (!TestNotNull(TEXT("Isolated world"), Fixture.World)) { return false; }
	AMyFpsNetworkGameMode* Mode = Fixture.World->SpawnActor<AMyFpsNetworkGameMode>();
	if (!TestNotNull(TEXT("Opt-in network mode"), Mode)) { return false; }
	for (int32 Index = 0; Index < AMyFpsNetworkGameMode::PlayerLimit; ++Index)
	{
		if (!TestNotNull(TEXT("Connected controller, including unpossessed players"),
			Fixture.World->SpawnActor<APlayerController>())) { return false; }
	}
	FString Error;
	TestNull(TEXT("Ninth allocation rejected even when options request spectators/64 slots"),
		Mode->Login(nullptr, ROLE_AutonomousProxy, FString(), TEXT("?MaxPlayers=64?SpectatorOnly=1"),
			FUniqueNetIdRepl(), Error));
	TestFalse(TEXT("Full server supplies an explicit rejection reason"), Error.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkMovementWire, "MyFps.Network.Movement.CommandAndStateSerialization",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkMovementWire::RunTest(const FString& Parameters)
{
	FMyFpsMoveCommand Command;
	Command.Held = MyFpsMove::Sprint | MyFpsMove::Walk | MyFpsMove::Ctrl;
	Command.Events = MyFpsMove::Prone | MyFpsMove::Slide | MyFpsMove::Cancel | MyFpsMove::Jump | MyFpsMove::CtrlPress;
	Command.Serial = 65535;
	FMyFpsTraversalState State;
	State.Flags = 63;
	State.LastEventSerial = 65535;
	State.HalfHeight = 60.f;
	State.SlideElapsed = .75f;
	State.SlideEntrySpeed = 900.f;
	State.Jump.Count = 2;
	State.Jump.PreJumpCount = 1;
	State.Physics.GroundFriction = .25f;
	State.Physics.bSeparateBraking = true;
	State.SavedPhysics.GroundFriction = 8.f;
	State.SavedPhysics.Braking = 2048.f;
	State.SavedPhysics.BrakingFriction = 2.f;
	State.SavedPhysics.BrakingFactor = 2.f;
	State.SavedPhysics.Acceleration = 2048.f;
	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes);
	Command.Serialize(Writer);
	State.Serialize(Writer);
	FMemoryReader Reader(Bytes);
	FMyFpsMoveCommand DecodedCommand;
	FMyFpsTraversalState DecodedState;
	DecodedCommand.Serialize(Reader);
	DecodedState.Serialize(Reader);
	TestFalse(TEXT("Full auxiliary-state schema round-trips"), Reader.IsError());
	TestEqual(TEXT("Held command bits retained"), DecodedCommand.Held, Command.Held);
	TestEqual(TEXT("All one-shot commands retained"), DecodedCommand.Events, Command.Events);
	TestEqual(TEXT("Sequence retained"), DecodedCommand.Serial, Command.Serial);
	TestEqual(TEXT("Saved acceleration retained"), DecodedState.SavedPhysics.Acceleration, State.SavedPhysics.Acceleration);
	TestEqual(TEXT("Saved separate-friction flag retained"), DecodedState.SavedPhysics.bSeparateBraking, State.SavedPhysics.bSeparateBraking);
	TestEqual(TEXT("Jump pre-count retained"), DecodedState.Jump.PreJumpCount, 1);
	TestEqual(TEXT("Slide elapsed retained"), DecodedState.SlideElapsed, .75f);
	TestTrue(TEXT("Sequence wraps forward"), MyFpsMove::IsNewSerial(0, 65535));
	TestFalse(TEXT("Repeated sequence is not a new command"), MyFpsMove::IsNewSerial(12, 12));
	TestFalse(TEXT("Older sequence is not new"), MyFpsMove::IsNewSerial(11, 12));
	FMyFpsTraversalReport Report;
	Report.Capture(DecodedState);
	TestTrue(TEXT("Client report matches identical state"), Report.Matches(State));
	Report.HalfHeight = std::numeric_limits<float>::quiet_NaN();
	TestFalse(TEXT("NaN client state is a mismatch, never an authoritative value"), Report.Matches(State));
	State.Jump.Count = 9;
	TestFalse(TEXT("Impossible correction jump count rejected"), State.IsValid());
	FMyFpsSavedMove Move;
	Move.bAdvanced = true;
	Move.Command = Command;
	Move.Clear();
	TestFalse(TEXT("Pooled saved moves clear the custom mode"), Move.bAdvanced);
	TestEqual(TEXT("Pooled saved moves clear events"), Move.Command.Events, uint8(0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkMovementWithoutLocalInput, "MyFps.Network.Movement.AuthorityWithoutLocalInput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkMovementWithoutLocalInput::RunTest(const FString& Parameters)
{
	FpsNetworkTests::FTestWorld Fixture;
	if (!TestNotNull(TEXT("World"), Fixture.World)) { return false; }
	AArmedFpsCharacter* Pawn = Fixture.World->SpawnActor<AArmedFpsCharacter>();
	if (!TestNotNull(TEXT("Native authority pawn"), Pawn)) { return false; }
	Pawn->DisableInput(nullptr);
	FMyFpsMovementTestAccess::Initialize(*Pawn);
	UMyFpsCharacterMovementComponent& Movement = *Pawn->GetFpsCharacterMovement();
	if (!TestTrue(TEXT("Fixture movement component is active"), Movement.IsActive())) { return false; }
	if (!TestTrue(TEXT("Authoritative tuning ready"), Movement.IsNetworkMovementReady())) { return false; }
	TestTrue(TEXT("Fixture has authority"), Pawn->HasAuthority());
	TestNull(TEXT("Command simulation has no controller"), Pawn->GetController());
	TestFalse(TEXT("Command simulation has no enabled input stack"), Pawn->InputEnabled());
	TestTrue(TEXT("Physics is eligible without local input"), FMyFpsMovementTestAccess::CanSimulate(*Pawn));
	TestFalse(TEXT("Local input is independently ineligible"), FMyFpsMovementTestAccess::CanTakeInput(*Pawn));

	const float Entry = FMath::Max(Pawn->RunMovementSpeed, Pawn->SlideMinimumStartSpeed + 50.f);
	Movement.Velocity = FVector(Entry, 0, 0);
	Pawn->SetTacticalSprint(true);
	Pawn->SetWalking(true);
	Pawn->SetCrouchHeld(true);
	TestFalse(TEXT("Local callback cannot queue sprint"), Movement.IsHeld(MyFpsMove::Sprint));
	TestFalse(TEXT("Local callback cannot queue walk"), Movement.IsHeld(MyFpsMove::Walk));
	TestFalse(TEXT("Local callback cannot queue Ctrl"), Movement.IsHeld(MyFpsMove::Ctrl));
	TestFalse(TEXT("Local prone callback remains gated"), Pawn->ToggleProne());
	TestFalse(TEXT("Local slide callback remains gated even at eligible speed"), Pawn->TryStartSlide());

	FMyFpsMovementTestAccess::Command(*Pawn, 1, 0, MyFpsMove::Sprint);
	TestTrue(TEXT("Simulated sprint presentation does not require input"), Pawn->IsTacticalSprinting());
	TestEqual(TEXT("Simulated sprint uses server speed without a controller"), Movement.MaxWalkSpeed,
		Pawn->TacticalSprintMovementSpeed);
	FMyFpsMovementTestAccess::Command(*Pawn, 2, MyFpsMove::Prone);
	TestEqual(TEXT("Simulated prone accepted without input"), Pawn->GetMovementStance(), EFpsMovementStance::Prone);
	FMyFpsMovementTestAccess::Command(*Pawn, 3, MyFpsMove::CtrlPress, MyFpsMove::Ctrl);
	TestEqual(TEXT("Simulated Ctrl retains stance priority"), Pawn->GetMovementStance(), EFpsMovementStance::Crouched);
	FMyFpsMovementTestAccess::Command(*Pawn, 4, MyFpsMove::Cancel);
	TestEqual(TEXT("Cancel restores standing"), Pawn->GetMovementStance(), EFpsMovementStance::Standing);
	Movement.Velocity = FVector(Entry, 0, 0);
	FMyFpsMovementTestAccess::Command(*Pawn, 5, MyFpsMove::Slide);
	TestTrue(TEXT("Simulated eligible slide accepted without input"), FMyFpsMovementTestAccess::IsSliding(*Pawn));
	TestEqual(TEXT("Command-driven slide applies entry boost"), Movement.Velocity.X,
		double(Entry * Pawn->SlideStartSpeedMultiplier));
	FMyFpsMovementTestAccess::Command(*Pawn, 6, MyFpsMove::Jump);
	TestFalse(TEXT("Simulated jump exits slide"), FMyFpsMovementTestAccess::IsSliding(*Pawn));
	TestEqual(TEXT("Native jump accepted without a controller"), Pawn->JumpCurrentCount, 1);
	TestEqual(TEXT("Native jump selects normal impulse"), Movement.Velocity.Z, double(Pawn->NormalJumpVelocity));

	Movement.SetMovementMode(MOVE_Walking);
	Movement.Deactivate();
	TestFalse(TEXT("Inactive movement is not eligible"), FMyFpsMovementTestAccess::CanSimulate(*Pawn));
	FMyFpsMovementTestAccess::Command(*Pawn, 7, MyFpsMove::Prone);
	TestEqual(TEXT("Inactive movement rejects prone"), Pawn->GetMovementStance(), EFpsMovementStance::Standing);
	Movement.Activate();
	Movement.SetMovementMode(MOVE_Flying);
	TestFalse(TEXT("Unsupported mode is not eligible"), FMyFpsMovementTestAccess::CanSimulate(*Pawn));
	FMyFpsMovementTestAccess::Command(*Pawn, 8, MyFpsMove::Slide);
	TestFalse(TEXT("Unsupported mode rejects slide"), FMyFpsMovementTestAccess::IsSliding(*Pawn));
	Movement.SetMovementMode(MOVE_Walking);
	Pawn->bEnableAdvancedMovement = false;
	TestFalse(TEXT("Disabled variants remain ineligible"), FMyFpsMovementTestAccess::CanSimulate(*Pawn));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkMovementSlide, "MyFps.Network.Movement.SlideReplayAndRestoration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkMovementSlide::RunTest(const FString& Parameters)
{
	FpsNetworkTests::FTestWorld Fixture;
	if (!TestNotNull(TEXT("World"), Fixture.World)) { return false; }
	AArmedFpsCharacter* Pawn = FpsNetworkTests::MovementPawn(*Fixture.World);
	if (!TestNotNull(TEXT("Native movement pawn"), Pawn)) { return false; }
	UMyFpsCharacterMovementComponent& Movement = *Pawn->GetFpsCharacterMovement();
	if (!TestTrue(TEXT("Fixture movement component is active"), Movement.IsActive())) { return false; }
	if (!TestTrue(TEXT("Authoritative tuning ready"), Movement.IsNetworkMovementReady())) { return false; }
	const FMyFpsTraversalState Before = Movement.CaptureTraversalState();
	const float Entry = FMath::Max(Pawn->RunMovementSpeed, Pawn->SlideMinimumStartSpeed + 50.f);
	Movement.Velocity = FVector(Entry, 0, 0);
	FMyFpsMovementTestAccess::Command(*Pawn, 1, MyFpsMove::Slide);
	TestTrue(TEXT("Server accepts eligible slide command"), FMyFpsMovementTestAccess::IsSliding(*Pawn));
	TestEqual(TEXT("Exactly one entry boost"), Movement.Velocity.X, double(Entry * Pawn->SlideStartSpeedMultiplier));
	const FMyFpsTraversalState Sliding = Movement.CaptureTraversalState();
	const FVector BoostedVelocity = Movement.Velocity;
	FMyFpsMovementTestAccess::EndSlide(*Pawn);
	Movement.Velocity = FVector(Entry, 0, 0);
	FMyFpsMovementTestAccess::Command(*Pawn, 1, MyFpsMove::Slide);
	TestFalse(TEXT("Resent event cannot restart an ended slide"), FMyFpsMovementTestAccess::IsSliding(*Pawn));
	TestEqual(TEXT("Resend does not boost"), Movement.Velocity.X, double(Entry));
	Movement.Velocity = BoostedVelocity; // Native position correction supplies velocity separately.
	const FVector LocationBeforeRestore = Pawn->GetActorLocation();
	Movement.RestoreTraversalState(Sliding);
	TestEqual(TEXT("Restoring auxiliary state does not apply boost"), Movement.Velocity, BoostedVelocity);
	TestEqual(TEXT("Restoring capsule does not move its base again"), Pawn->GetActorLocation(), LocationBeforeRestore);
	FMyFpsMovementTestAccess::Command(*Pawn, 1, MyFpsMove::Slide);
	TestEqual(TEXT("Replaying already consumed event does not boost"), Movement.Velocity, BoostedVelocity);
	FMyFpsMovementTestAccess::Command(*Pawn, 2, MyFpsMove::Cancel);
	const FMyFpsTraversalState After = Movement.CaptureTraversalState();
	TestFalse(TEXT("Cancel ends slide"), FMyFpsMovementTestAccess::IsSliding(*Pawn));
	TestEqual(TEXT("Ground friction restored"), After.Physics.GroundFriction, Before.Physics.GroundFriction);
	TestEqual(TEXT("Braking restored"), After.Physics.Braking, Before.Physics.Braking);
	TestEqual(TEXT("Braking friction restored"), After.Physics.BrakingFriction, Before.Physics.BrakingFriction);
	TestEqual(TEXT("Braking factor restored"), After.Physics.BrakingFactor, Before.Physics.BrakingFactor);
	TestEqual(TEXT("Acceleration restored"), After.Physics.Acceleration, Before.Physics.Acceleration);
	TestEqual(TEXT("Separate braking restored"), After.Physics.bSeparateBraking, Before.Physics.bSeparateBraking);
	Movement.Velocity = FVector(Pawn->SlideMinimumStartSpeed * .5f, 0, 0);
	FMyFpsMovementTestAccess::Command(*Pawn, 3, MyFpsMove::Slide);
	TestFalse(TEXT("Server rejects too-slow slide"), FMyFpsMovementTestAccess::IsSliding(*Pawn));
	Movement.Velocity = FVector(Entry, 0, 0);
	FMyFpsMovementTestAccess::Command(*Pawn, 3, MyFpsMove::Slide);
	TestFalse(TEXT("Rejected event is consumed, not queued until eligible"), FMyFpsMovementTestAccess::IsSliding(*Pawn));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkMovementJump, "MyFps.Network.Movement.JumpAndCtrlCommands",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkMovementJump::RunTest(const FString& Parameters)
{
	FpsNetworkTests::FTestWorld Fixture;
	if (!TestNotNull(TEXT("World"), Fixture.World)) { return false; }
	AArmedFpsCharacter* Pawn = FpsNetworkTests::MovementPawn(*Fixture.World);
	if (!TestNotNull(TEXT("Pawn"), Pawn)) { return false; }
	UMyFpsCharacterMovementComponent& Movement = *Pawn->GetFpsCharacterMovement();
	if (!TestTrue(TEXT("Fixture movement component is active"), Movement.IsActive())) { return false; }
	FMyFpsMovementTestAccess::Command(*Pawn, 1, MyFpsMove::Prone);
	TestEqual(TEXT("Prone accepted"), Pawn->GetMovementStance(), EFpsMovementStance::Prone);
	FMyFpsMovementTestAccess::Command(*Pawn, 2, MyFpsMove::Prone | MyFpsMove::CtrlPress, MyFpsMove::Ctrl);
	TestEqual(TEXT("Ctrl press wins over prone toggle"), Pawn->GetMovementStance(), EFpsMovementStance::Crouched);
	FMyFpsMovementTestAccess::Command(*Pawn, 2, 0);
	FMyFpsMovementTestAccess::Command(*Pawn, 3, MyFpsMove::Jump);
	TestEqual(TEXT("Native first-jump bookkeeping"), Pawn->JumpCurrentCount, 1);
	TestEqual(TEXT("Normal impulse selected before native check"), Movement.Velocity.Z, double(Pawn->NormalJumpVelocity));
	FMyFpsMovementTestAccess::Command(*Pawn, 3, MyFpsMove::Jump);
	TestEqual(TEXT("Repeated jump event cannot consume jump two"), Pawn->JumpCurrentCount, 1);
	FMyFpsMovementTestAccess::Command(*Pawn, 4, MyFpsMove::Jump);
	TestEqual(TEXT("Fresh second jump accepted"), Pawn->JumpCurrentCount, 2);
	TestEqual(TEXT("Falling jump impulse selected"), Movement.Velocity.Z, double(Pawn->SecondJumpVelocity));
	FMyFpsMovementTestAccess::Command(*Pawn, 5, MyFpsMove::Jump);
	TestEqual(TEXT("Third jump rejected"), Pawn->JumpCurrentCount, 2);
	FMyFpsSavedMove Historical;
	Historical.bAdvanced = true;
	Historical.JumpMaxCount = 2;
	Historical.JumpCurrentCount = 0; // A rejected prediction must not overwrite the correction seed.
	Historical.PrepMoveFor(Pawn);
	TestEqual(TEXT("Replay retains correction-seeded native jump count"), Pawn->JumpCurrentCount, 2);
	Movement.SetMovementMode(MOVE_Walking);
	Movement.SetMovementMode(MOVE_Falling);
	FMyFpsMovementTestAccess::Command(*Pawn, 6, MyFpsMove::Jump);
	TestEqual(TEXT("Walking off a ledge retains native skipped-first-jump bookkeeping"), Pawn->JumpCurrentCount, 2);
	TestEqual(TEXT("Ledge jump uses falling/second impulse"), Movement.Velocity.Z, double(Pawn->SecondJumpVelocity));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkMovementBlockedJump, "MyFps.Network.Movement.BlockedJumpIsNotQueued",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkMovementBlockedJump::RunTest(const FString& Parameters)
{
	FpsNetworkTests::FTestWorld Fixture;
	if (!TestNotNull(TEXT("World"), Fixture.World)) { return false; }
	AArmedFpsCharacter* Pawn = FpsNetworkTests::MovementPawn(*Fixture.World);
	if (!TestNotNull(TEXT("Pawn"), Pawn)) { return false; }
	if (!TestTrue(TEXT("Fixture movement component is active"), Pawn->GetFpsCharacterMovement()->IsActive())) { return false; }
	const float Feet = Pawn->GetActorLocation().Z - Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
	FpsNetworkTests::AddBox(*Fixture.World, FVector(0, 0, Feet - 20.f), FVector(500, 500, 20));
	FMyFpsMovementTestAccess::Command(*Pawn, 1, MyFpsMove::Prone);
	UBoxComponent* Ceiling = FpsNetworkTests::AddBox(*Fixture.World, FVector(0, 0, Feet + 150.f), FVector(200, 200, 50));
	if (!TestNotNull(TEXT("Blocking ceiling"), Ceiling)) { return false; }
	FMyFpsMovementTestAccess::Command(*Pawn, 2, MyFpsMove::Jump);
	TestTrue(TEXT("Blocked capsule remains lowered"), Pawn->IsCrouched());
	TestEqual(TEXT("Blocked jump consumes no native jump"), Pawn->JumpCurrentCount, 0);
	Ceiling->GetOwner()->Destroy();
	FMyFpsMovementTestAccess::Command(*Pawn, 2, 0);
	TestFalse(TEXT("Native clearance permits standing after ceiling removal"), Pawn->IsCrouched());
	TestEqual(TEXT("Opening clearance does not trigger a delayed jump"), Pawn->JumpCurrentCount, 0);
	TestEqual(TEXT("No jump impulse queued"), Pawn->GetCharacterMovement()->Velocity.Z, 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkMovementLifecycle, "MyFps.Network.Movement.OwnerLifecycleStanceReset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkMovementLifecycle::RunTest(const FString& Parameters)
{
	FpsNetworkTests::FTestWorld Fixture;
	if (!TestNotNull(TEXT("World"), Fixture.World)) { return false; }
	AArmedFpsCharacter* Pawn = FpsNetworkTests::MovementPawn(*Fixture.World);
	if (!TestNotNull(TEXT("Pawn"), Pawn)) { return false; }
	UMyFpsCharacterMovementComponent& Movement = *Pawn->GetFpsCharacterMovement();
	if (!TestTrue(TEXT("Fixture movement component is active"), Movement.IsActive())) { return false; }
	if (!TestTrue(TEXT("Authoritative tuning ready"), Movement.IsNetworkMovementReady())) { return false; }
	const float StandingHeight = Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
	const float Feet = Pawn->GetActorLocation().Z - StandingHeight;
	if (!TestNotNull(TEXT("Floor"), FpsNetworkTests::AddBox(*Fixture.World,
		FVector(0, 0, Feet - 20.f), FVector(500, 500, 20)))) { return false; }

	uint16 Serial = 0;
	for (const EFpsMovementStance Stance : { EFpsMovementStance::Prone, EFpsMovementStance::Crouched })
	{
		const TCHAR* Label = Stance == EFpsMovementStance::Prone ? TEXT("Prone") : TEXT("Crouch");
		const uint8 Event = Stance == EFpsMovementStance::Prone ? MyFpsMove::Prone : MyFpsMove::CtrlPress;
		const uint8 Held = uint8(Stance == EFpsMovementStance::Prone ? 0 : MyFpsMove::Ctrl);
		FMyFpsMovementTestAccess::Command(*Pawn, ++Serial, Event, Held);
		TestEqual(*FString::Printf(TEXT("%s command lowers stance"), Label), Pawn->GetMovementStance(), Stance);
		TestFalse(TEXT("Lifecycle reset covers a non-sliding pawn"), FMyFpsMovementTestAccess::IsSliding(*Pawn));
		Movement.ResetForOwnerLifecycle();
		TestEqual(*FString::Printf(TEXT("%s reset with clearance stands"), Label),
			Pawn->GetMovementStance(), EFpsMovementStance::Standing);
		TestFalse(TEXT("Clear reset removes native crouch"), Pawn->IsCrouched());
		TestFalse(TEXT("Clear reset removes crouch intent"), Movement.bWantsToCrouch);
		TestEqual(TEXT("Clear reset restores standing capsule"),
			Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), StandingHeight);
		TestEqual(TEXT("Clear reset publishes standing stance"), Movement.GetPresentation().Stance,
			uint8(EFpsMovementStance::Standing));
		TestEqual(TEXT("Clear reset publishes standing height"), Movement.GetPresentation().HalfHeight, StandingHeight);

		FMyFpsMovementTestAccess::Command(*Pawn, ++Serial, Event, Held);
		TestEqual(*FString::Printf(TEXT("%s command lowers stance again"), Label), Pawn->GetMovementStance(), Stance);
		const float LoweredHeight = Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
		const float LoweredFeet = Pawn->GetActorLocation().Z - LoweredHeight;
		// Place the ceiling between the lowered and standing tops, without overlapping the current capsule.
		UBoxComponent* Ceiling = FpsNetworkTests::AddBox(*Fixture.World,
			FVector(0, 0, LoweredFeet + LoweredHeight + StandingHeight + 20.f), FVector(200, 200, 20));
		if (!TestNotNull(TEXT("Blocking ceiling"), Ceiling)) { return false; }
		Movement.ResetForOwnerLifecycle();
		TestTrue(*FString::Printf(TEXT("%s blocked reset keeps native crouch"), Label), Pawn->IsCrouched());
		TestFalse(TEXT("Blocked reset still removes crouch intent"), Movement.bWantsToCrouch);
		TestEqual(TEXT("Blocked reset does not force capsule expansion"),
			Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), LoweredHeight);
		TestEqual(TEXT("Blocked reset publishes actual lowered stance"), Movement.GetPresentation().Stance, uint8(Stance));
		TestEqual(TEXT("Blocked reset publishes actual lowered height"), Movement.GetPresentation().HalfHeight, LoweredHeight);

		Ceiling->GetOwner()->Destroy();
		Movement.ResetForOwnerLifecycle();
		TestFalse(TEXT("Reset after ceiling removal clears native crouch"), Pawn->IsCrouched());
		TestEqual(TEXT("Reset after ceiling removal stands"), Pawn->GetMovementStance(), EFpsMovementStance::Standing);
		TestEqual(TEXT("Reset after ceiling removal restores standing capsule"),
			Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), StandingHeight);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsNetworkMovementResponse, "MyFps.Network.Movement.ResponsePairingAndOptIn",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsNetworkMovementResponse::RunTest(const FString& Parameters)
{
	FpsNetworkTests::FTestWorld Fixture;
	if (!TestNotNull(TEXT("World"), Fixture.World)) { return false; }
	AArmedFpsCharacter* Pawn = Fixture.World->SpawnActor<AArmedFpsCharacter>();
	if (!TestNotNull(TEXT("Pawn"), Pawn)) { return false; }
	UMyFpsCharacterMovementComponent& Movement = *Pawn->GetFpsCharacterMovement();
	TestFalse(TEXT("Default/standalone pawn does not opt in"), Movement.UsesNetworkMovement());
	Pawn->bEnableAdvancedMovement = false;
	const float OriginalSpeed = Movement.MaxWalkSpeed;
	Pawn->SetTacticalSprint(true);
	TestFalse(TEXT("Disabled advanced movement does not toggle prone"), Pawn->ToggleProne());
	TestFalse(TEXT("Disabled variant does not slide"), Pawn->TryStartSlide());
	TestEqual(TEXT("Disabled variant retains its native speed"), Movement.MaxWalkSpeed, OriginalSpeed);
	FMyFpsMovementTestAccess::Initialize(*Pawn);
	FMyFpsMovementTestAccess::CachePending(Movement, 12.f);
	FClientAdjustment Adjustment;
	Adjustment.TimeStamp = 12.f;
	Adjustment.bAckGoodMove = false;
	FMyFpsMoveResponse Response;
	Movement.GroundFriction = 17.f; // Server advanced after caching the adjustment, before sending it.
	Response.ServerFillResponseData(Movement, Adjustment);
	TestTrue(TEXT("Correction has paired auxiliary state"), Response.bHasTraversal);
	TestNotEqual(TEXT("Response uses cached state, not current later physics"), Response.State.Physics.GroundFriction, 17.f);
	{
		// Exercise the actual packed base+extension schema, including the native timestamp.
		FBitWriter Writer(4096, true);
		TestTrue(TEXT("Packed correction serializes"), Response.Serialize(Movement, Writer, nullptr));
		FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
		FMyFpsMoveResponse Decoded;
		TestTrue(TEXT("Packed correction deserializes"), Decoded.Serialize(Movement, Reader, nullptr));
		TestTrue(TEXT("Packed correction retains auxiliary state"), Decoded.bHasTraversal);
		TestEqual(TEXT("Packed correction retains timestamp pairing"), Decoded.ClientAdjustment.TimeStamp, 12.f);
		TestEqual(TEXT("Packed correction retains cached physics"), Decoded.State.Physics.GroundFriction,
			Response.State.Physics.GroundFriction);
	}
	{
		FMyFpsNetworkMoveDataContainer Outgoing;
		Outgoing.bHasPendingMove = Outgoing.bHasOldMove = true;
		for (int32 Index = 0; Index < 3; ++Index)
		{
			Outgoing.Moves[Index].TimeStamp = 1.f + float(Index) * .1f;
			Outgoing.Moves[Index].Command.Serial = uint16(Index + 1);
			Outgoing.Moves[Index].Command.Events = MyFpsMove::Prone;
			Outgoing.Moves[Index].Report.Capture(Response.State);
		}
		FBitWriter Writer(4096, true);
		TestTrue(TEXT("New/pending/old packed moves serialize"), Outgoing.Serialize(Movement, Writer, nullptr));
		FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
		FMyFpsNetworkMoveDataContainer Incoming;
		TestTrue(TEXT("New/pending/old packed moves deserialize"), Incoming.Serialize(Movement, Reader, nullptr));
		for (int32 Index = 0; Index < 3; ++Index)
		{
			TestEqual(TEXT("Each move container uses the extended schema"), Incoming.Moves[Index].Command.Serial,
				uint16(Index + 1));
		}
	}
	Adjustment.TimeStamp = 13.f;
	Response.ServerFillResponseData(Movement, Adjustment);
	TestFalse(TEXT("Different timestamp cannot reuse auxiliary state"), Response.bHasTraversal);
	FMyFpsSavedMove Move;
	Move.bAdvanced = true;
	Move.Command.Held = MyFpsMove::Sprint | MyFpsMove::Ctrl;
	const uint8 Flags = Move.GetCompressedFlags();
	TestTrue(TEXT("Sprint intent uses custom native compressed flag"), (Flags & FSavedMove_Character::FLAG_Custom_0) != 0);
	TestTrue(TEXT("Raw Ctrl retains native crouch compressed flag"), (Flags & FSavedMove_Character::FLAG_WantsToCrouch) != 0);
	FSavedMovePtr Other(new FMyFpsSavedMove());
	TestFalse(TEXT("Advanced moves cannot combine an incomplete state rewind"), Move.CanCombineWith(Other, Pawn, .125f));
	const float ServerSprint = Pawn->TacticalSprintMovementSpeed;
	Pawn->TacticalSprintMovementSpeed = 12345.f; // Simulate conflicting local INI/defaults before initial apply.
	FMyFpsMovementTestAccess::ReapplyFrozenTuning(Movement);
	TestEqual(TEXT("Server snapshot overrides local movement tuning"), Pawn->TacticalSprintMovementSpeed, ServerSprint);
	Pawn->SetRole(ROLE_SimulatedProxy);
	FMyFpsMovementTestAccess::ProxyPresentation(Movement, EFpsMovementStance::Prone, Pawn->ProneCapsuleHalfHeight);
	TestEqual(TEXT("Late proxy uses actual replicated stance without a controller/intent"), Pawn->GetMovementStance(),
		EFpsMovementStance::Prone);
	TestEqual(TEXT("Late proxy uses actual replicated capsule height"),
		Pawn->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), Pawn->ProneCapsuleHalfHeight);
	Pawn->SetRole(ROLE_Authority);
	return true;
}

#endif
