// Copyright Epic Games, Inc. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "MyFpsCharacter.h"
#include "MyFpsPlayerController.h"
#include "QuantumLocomotionAnimInstance.h"
#include "Variant_Horror/HorrorCharacter.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "Engine/Engine.h"
#include "Engine/EngineBaseTypes.h"
#include "Engine/LocalPlayer.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"
#include "InputAction.h"
#include "InputKeyEventArgs.h"
#include "InputMappingContext.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

namespace FpsMovementTests
{
	// A rooted, isolated collision world. Step only CharacterMovement, avoiding
	// editor viewport input, rendering, global timers and unrelated world actors.
	struct FMovementWorld
	{
		UWorld* World = nullptr;
		AMyFpsCharacter* Character = nullptr;
		APlayerController* Controller = nullptr;
		TStrongObjectPtr<ULocalPlayer> LocalPlayer;

		FMovementWorld()
			: LocalPlayer(nullptr)
		{
			UClass* CharacterClass = LoadClass<AMyFpsCharacter>(nullptr,
				TEXT("/Game/FirstPerson/Blueprints/BP_FirstPersonCharacter.BP_FirstPersonCharacter_C"));
			UClass* ControllerClass = LoadClass<AMyFpsPlayerController>(nullptr,
				TEXT("/Game/FirstPerson/Blueprints/BP_FirstPersonPlayerController.BP_FirstPersonPlayerController_C"));
			if (!CharacterClass || !ControllerClass || !GEngine)
			{
				return;
			}
			const UWorld::InitializationValues Values = UWorld::InitializationValues()
				.AllowAudioPlayback(false).RequiresHitProxies(false).CreatePhysicsScene(true)
				.CreateNavigation(false).CreateAISystem(false).CreateFXSystem(false)
				.EnableTraceCollision(true).SetTransactional(false);
			World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true,
				ERHIFeatureLevel::Num, &Values);
			GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
			World->InitializeActorsForPlay(FURL());
			AddBox(FVector(0, 0, -20), FVector(10000, 10000, 20));
			Controller = World->SpawnActor<APlayerController>(ControllerClass);
			if (!Controller)
			{
				return;
			}
			// In UE 5.8 a standalone PC without ULocalPlayer is not local.
			// CMC then skips ControlledCharacterMove (including native jump processing).
			// Use the real local-player lifecycle in every fixture, not a physics bypass.
			LocalPlayer.Reset(NewObject<ULocalPlayer>(GEngine));
			LocalPlayer->PlayerAdded(nullptr, INDEX_NONE);
			Controller->SetPlayer(LocalPlayer.Get());
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Character = World->SpawnActor<AMyFpsCharacter>(CharacterClass, FVector(0, 0, 98),
				FRotator::ZeroRotator, Params);
			if (Character)
			{
				Controller->Possess(Character);
				World->GetWorldSettings()->NotifyBeginPlay();
				Character->PawnClientRestart();
				Step(0.1f);
			}
		}

		bool ValidatePhysicsFixture(FAutomationTestBase& Test) const
		{
			if (!Test.TestNotNull(TEXT("Default character/controller Blueprints spawned"), Character))
			{
				return false;
			}
			return Test.TestTrue(TEXT("Native CMC fixture is locally controlled"), Character->IsLocallyControlled())
				&& Test.TestTrue(TEXT("Single-player fixture has authority"), Character->HasAuthority())
				&& Test.TestTrue(TEXT("Native initial tick found a walkable floor"),
					Character->GetCharacterMovement()->CurrentFloor.IsWalkableFloor());
		}

		~FMovementWorld()
		{
			if (World)
			{
				World->EndPlay(EEndPlayReason::Quit);
				World->DestroyWorld(false);
				GEngine->DestroyWorldContext(World);
			}
			if (LocalPlayer.IsValid())
			{
				LocalPlayer->PlayerRemoved();
			}
		}

		UBoxComponent* AddBox(FVector Center, FVector Extent)
		{
			AActor* Actor = World->SpawnActor<AActor>();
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

		void Step(float Seconds, bool bMoveForward = false)
		{
			const int32 Frames = FMath::Max(1, FMath::CeilToInt(Seconds * 120));
			for (int32 Frame = 0; Frame < Frames; ++Frame)
			{
				if (bMoveForward)
				{
					struct { float Right; float Forward; } Params{0.0f, 1.0f};
					Character->ProcessEvent(Character->FindFunctionChecked(TEXT("DoMove")), &Params);
				}
				Character->GetCharacterMovement()->TickComponent(Seconds / Frames, LEVELTICK_All, nullptr);
			}
		}

		void Jump(bool bPressed)
		{
			Character->ProcessEvent(Character->FindFunctionChecked(bPressed ? TEXT("DoJumpStart") : TEXT("DoJumpEnd")), nullptr);
		}

		void RebuildInputMappings()
		{
			UEnhancedInputLocalPlayerSubsystem* Subsystem = LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
			FModifyContextOptions Options;
			Options.bForceImmediately = true;
			Subsystem->RequestRebuildControlMappings(Options);
			Subsystem->ControlMappingsRebuiltThisFrame();
		}

		void InputStep(float Seconds)
		{
			const int32 Frames = FMath::Max(1, FMath::CeilToInt(Seconds * 120));
			const float DeltaSeconds = Seconds / Frames;
			for (int32 Frame = 0; Frame < Frames; ++Frame)
			{
				// Same PlayerTick entry point as Enhanced Input's engine tests:
				// builds the actual controller/pawn input stack and processes PlayerInput.
				Controller->PlayerTick(DeltaSeconds);
				Character->GetCharacterMovement()->TickComponent(DeltaSeconds, LEVELTICK_All, nullptr);
			}
		}

		void Key(FKey Key, bool bPressed)
		{
			Controller->InputKey(FInputKeyEventArgs::CreateSimulated(
				Key, bPressed ? IE_Pressed : IE_Released, bPressed ? 1.0f : 0.0f));
			InputStep(1.0f / 120);
		}

		void CalcCamera(float DeltaSeconds, FMinimalViewInfo& View)
		{
			// Native crouch mutates mesh relative Z directly; isolated CMC ticks do
			// not refresh the skeletal hierarchy as the normal actor tick would.
			Character->GetMesh()->UpdateComponentToWorld();
			Character->GetFirstPersonMesh()->UpdateComponentToWorld();
			Character->CalcCamera(DeltaSeconds, View);
		}

		void TickQuantumPose(float DeltaSeconds)
		{
			USkeletalMeshComponent* Body = Character->GetMesh();
			USkeletalMeshComponent* Follower = Character->GetFirstPersonMesh();
			Body->UpdateComponentToWorld();
			// Direct engine animation/evaluation entry points allow multiple isolated steps
			// within one automation frame without changing the global frame counter.
			Body->TickAnimation(DeltaSeconds, false);
			Body->RefreshBoneTransforms();
			Follower->UpdateFollowerComponent();
			Follower->UpdateComponentToWorld();
			Character->GetFirstPersonCameraComponent()->UpdateComponentToWorld();
		}

		void QuantumStep(float Seconds, bool bMoveForward = false)
		{
			const int32 Frames = FMath::Max(1, FMath::CeilToInt(Seconds * 120));
			const float DeltaSeconds = Seconds / Frames;
			for (int32 Frame = 0; Frame < Frames; ++Frame)
			{
				Step(DeltaSeconds, bMoveForward);
				TickQuantumPose(DeltaSeconds);
			}
		}
		float BaseZ() const
		{
			return Character->GetActorLocation().Z - Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		}
	};

	UInputMappingContext* GetRuntimeContext(AMyFpsCharacter* Character)
	{
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(
			AMyFpsCharacter::StaticClass(), TEXT("MovementInputContext"));
		return Property ? Cast<UInputMappingContext>(Property->GetObjectPropertyValue_InContainer(Character)) : nullptr;
	}

	// Explicit synthetic cancellation coverage only. Normal keyboard assertions
	// below use InputKey -> PlayerTick -> Enhanced Input -> native CMC instead.
	bool SendCanceledEvent(AMyFpsCharacter* Character, const UInputMappingContext* Context, FKey Key)
	{
		UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(Character->InputComponent);
		if (!Input || !Context)
		{
			return false;
		}
		for (const FEnhancedActionKeyMapping& Mapping : Context->GetMappings())
		{
			if (Mapping.Key == Key)
			{
				for (const TUniquePtr<FEnhancedInputActionEventBinding>& Binding : Input->GetActionEventBindings())
				{
					if (Binding->GetAction() == Mapping.Action && Binding->GetTriggerEvent() == ETriggerEvent::Canceled)
					{
						Binding->Execute(FInputActionInstance(Mapping.Action));
						return true;
					}
				}
			}
		}
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsStanceTest, "MyFps.Movement.StancesAndBlockedExpansion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsStanceTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AMyFpsCharacter* Character = Fixture.Character;
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	TestTrue(TEXT("Grounded fixture"), Movement->IsMovingOnGround());
	Fixture.Step(1.0f, true);
	TestTrue(TEXT("Default run accelerates to 600"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 600.0f, 2.0f));
	Character->SetTacticalSprint(true);
	Fixture.Step(1.0f, true);
	TestTrue(TEXT("Sprint accelerates to 900"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 900.0f, 2.0f));
	Character->SetWalking(true);
	Fixture.Step(1.0f, true);
	TestTrue(TEXT("Walk overrides sprint"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 220.0f, 2.0f));
	Character->SetWalking(false);

	FMinimalViewInfo StandingView;
	Fixture.CalcCamera(1.0f, StandingView);
	const float Base = Fixture.BaseZ();
	Character->SetCrouchHeld(true);
	TestTrue(TEXT("Native crouch"), Character->IsCrouched());
	TestTrue(TEXT("Crouch preserves grounded capsule base"), FMath::IsNearlyEqual(Base, Fixture.BaseZ(), 0.01f));
	FMinimalViewInfo CrouchView;
	Fixture.CalcCamera(1.0f, CrouchView);
	TestTrue(TEXT("Socket-attached view actually lowers"), StandingView.Location.Z - CrouchView.Location.Z > 60.0f);
	TestFalse(TEXT("No sprint in crouch"), Character->IsTacticalSprinting());
	Character->SetCrouchHeld(false);
	TestTrue(TEXT("Prone accepted"), Character->ToggleProne());
	TestTrue(TEXT("Prone collision is smaller than crouch"), Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight() < Character->CrouchCapsuleHalfHeight);
	TestTrue(TEXT("Prone preserves base"), FMath::IsNearlyEqual(Base, Fixture.BaseZ(), 0.02f));
	Fixture.Step(1.0f, true);
	TestTrue(TEXT("Crawl speed wins over held sprint"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 100.0f, 2.0f));
	FMinimalViewInfo ProneView;
	Fixture.CalcCamera(1.0f, ProneView);
	TestTrue(TEXT("Prone view below crouch view"), CrouchView.Location.Z - ProneView.Location.Z > 40.0f);

	UBoxComponent* Ceiling = Fixture.AddBox(
		FVector(Character->GetActorLocation().X, 0, Fixture.BaseZ() + 90), FVector(300, 300, 10));
	TestTrue(TEXT("Toggle out requests expansion"), Character->ToggleProne());
	Character->SetCrouchHeld(true);
	Fixture.Jump(true);
	Fixture.Step(0.05f);
	TestTrue(TEXT("Neither crouch nor stand can expand through low ceiling"), Character->GetMovementStance() == EFpsMovementStance::Prone);
	TestEqual(TEXT("Blocked stance jump is not queued"), Character->JumpCurrentCount, 0);
	Fixture.Jump(false);
	Ceiling->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Character->SetCrouchHeld(false);
	Fixture.Step(0.05f);
	TestTrue(TEXT("Clearance restores standing"), Character->GetMovementStance() == EFpsMovementStance::Standing);
	FMinimalViewInfo RestoredView;
	Fixture.CalcCamera(1.0f, RestoredView);
	TestTrue(TEXT("View restored"), FMath::IsNearlyEqual(RestoredView.Location.Z, StandingView.Location.Z, 1.0f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsSlideTest, "MyFps.Movement.SlideMomentumAndExits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsSlideTest::RunTest(const FString& Parameters)
{
	FpsMovementTests::FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AMyFpsCharacter* Character = Fixture.Character;
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	TestFalse(TEXT("Stationary slide rejected"), Character->TryStartSlide());
	Movement->GroundFriction = 7.0f;
	Movement->BrakingDecelerationWalking = 1500.0f;
	Movement->BrakingFriction = 2.0f;
	Movement->BrakingFrictionFactor = 3.0f;
	Movement->MaxAcceleration = 2100.0f;
	Movement->bUseSeparateBrakingFriction = false;
	auto CheckRestored = [this, Movement]()
	{
		TestEqual(TEXT("Ground friction restored"), Movement->GroundFriction, 7.0f);
		TestEqual(TEXT("Braking restored"), Movement->BrakingDecelerationWalking, 1500.0f);
		TestEqual(TEXT("Separate braking friction restored"), Movement->BrakingFriction, 2.0f);
		TestEqual(TEXT("Braking factor restored"), Movement->BrakingFrictionFactor, 3.0f);
		TestEqual(TEXT("Acceleration restored"), Movement->MaxAcceleration, 2100.0f);
		TestFalse(TEXT("Braking mode restored"), Movement->bUseSeparateBrakingFriction);
	};
	Movement->Velocity = FVector(800, 0, 0);
	TestTrue(TEXT("Fast grounded slide accepted"), Character->TryStartSlide());
	const FVector Start = Character->GetActorLocation();
	Fixture.Step(0.2f, true);
	TestTrue(TEXT("Slide carries real momentum"), Character->GetActorLocation().X - Start.X > 100.0f);
	TestTrue(TEXT("Slide decays without crouch-speed clamping or input acceleration"),
		Movement->Velocity.Size2D() > 300.0f && Movement->Velocity.Size2D() < 800.0f);
	Movement->Velocity = FVector(100, 0, 0);
	Fixture.Step(0.01f);
	TestTrue(TEXT("Low speed exits slide"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
	CheckRestored();

	Character->SlideDuration = 0.15f;
	Movement->Velocity = FVector(800, 0, 0);
	TestTrue(TEXT("Duration slide starts"), Character->TryStartSlide());
	Fixture.Step(0.2f);
	TestTrue(TEXT("Duration bounded"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
	CheckRestored();
	Character->SlideDuration = 1.1f;
	Movement->Velocity = FVector(800, 0, 0);
	TestTrue(TEXT("Air-exit slide starts"), Character->TryStartSlide());
	Movement->SetMovementMode(MOVE_Falling);
	TestTrue(TEXT("Leaving ground exits immediately"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
	TestFalse(TEXT("Air slide rejected"), Character->TryStartSlide());
	CheckRestored();
	Movement->SetMovementMode(MOVE_Walking);
	Movement->Velocity = FVector(800, 0, 0);
	TestTrue(TEXT("Jump-exit slide starts"), Character->TryStartSlide());
	Fixture.Jump(true);
	Fixture.Step(0.01f);
	TestTrue(TEXT("Slide jump restores full capsule and jumps"), !Character->IsCrouched() && Movement->IsFalling() && Character->JumpCurrentCount == 1);
	CheckRestored();
	Fixture.Jump(false);
	for (int32 Frame = 0; Frame < 240 && Movement->IsFalling(); ++Frame) { Fixture.Step(1.0f / 120); }

	Movement->Velocity = FVector(800, 0, 0);
	TestTrue(TEXT("Low-ceiling slide starts"), Character->TryStartSlide());
	UBoxComponent* Ceiling = Fixture.AddBox(
		FVector(Character->GetActorLocation().X, 0, Fixture.BaseZ() + 150), FVector(300, 300, 10));
	Fixture.Jump(true);
	Fixture.Step(0.01f);
	TestTrue(TEXT("Slide jump cannot expand through ceiling"), Character->IsCrouched() && Movement->IsMovingOnGround());
	TestEqual(TEXT("Blocked slide jump consumes no jump"), Character->JumpCurrentCount, 0);
	TestTrue(TEXT("Blocked jump still exits slide"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
	CheckRestored();
	Fixture.Jump(false);
	Ceiling->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Character->ResetAdvancedMovementInput();

	UBoxComponent* Wall = Fixture.AddBox(Character->GetActorLocation() + FVector(100, 0, 50), FVector(10, 300, 200));
	Movement->Velocity = FVector(800, 0, 0);
	TestTrue(TEXT("Wall-exit slide starts"), Character->TryStartSlide());
	Fixture.Step(0.2f);
	TestTrue(TEXT("Blocking wall exits slide"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
	CheckRestored();
	Wall->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Movement->Velocity = FVector(800, 0, 0);
	TestTrue(TEXT("Disable-input slide starts"), Character->TryStartSlide());
	Character->DisableInput(Fixture.Controller);
	TestTrue(TEXT("Disabled input exits slide synchronously"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
	Character->SetTacticalSprint(true);
	TestFalse(TEXT("Cannot sprint when input disabled"), Character->IsTacticalSprinting());
	CheckRestored();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsJumpTest, "MyFps.Movement.FreshPressDoubleJump",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsJumpTest::RunTest(const FString& Parameters)
{
	FpsMovementTests::FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AMyFpsCharacter* Character = Fixture.Character;
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	const float StartZ = Character->GetActorLocation().Z;
	Fixture.Jump(true);
	float SingleApex = StartZ;
	for (int32 Frame = 0; Frame < 240; ++Frame)
	{
		Fixture.Step(1.0f / 120);
		SingleApex = FMath::Max(SingleApex, Character->GetActorLocation().Z);
		if (Frame == 10)
		{
			Fixture.Jump(true);
			TestEqual(TEXT("Held/repeated press does not consume second jump"), Character->JumpCurrentCount, 1);
		}
		if (Frame > 1 && Movement->IsMovingOnGround()) { break; }
	}
	TestTrue(TEXT("Normal jump moves upward"), SingleApex - StartZ > 70.0f);
	TestEqual(TEXT("Landing resets native count"), Character->JumpCurrentCount, 0);
	Fixture.Jump(false);
	Fixture.Jump(true);
	Fixture.Step(0.15f);
	Fixture.Jump(false);
	Fixture.Jump(true);
	Fixture.Step(0.01f);
	TestEqual(TEXT("Fresh air press consumes second jump"), Character->JumpCurrentCount, 2);
	TestTrue(TEXT("Second jump boosts vertical velocity"), Movement->Velocity.Z > Character->NormalJumpVelocity);
	Fixture.Jump(false);
	Fixture.Jump(true);
	Fixture.Step(0.01f);
	TestEqual(TEXT("Third jump rejected"), Character->JumpCurrentCount, 2);
	float DoubleApex = Character->GetActorLocation().Z;
	for (int32 Frame = 0; Frame < 360; ++Frame)
	{
		Fixture.Step(1.0f / 120);
		DoubleApex = FMath::Max(DoubleApex, Character->GetActorLocation().Z);
		if (Movement->IsMovingOnGround()) { break; }
	}
	TestTrue(TEXT("Double jump attains a substantially higher apex"), DoubleApex > SingleApex + 100.0f);
	TestEqual(TEXT("Landing resets after double jump"), Character->JumpCurrentCount, 0);
	Fixture.Jump(false);
	Fixture.Jump(true);
	Fixture.Step(0.01f);
	TestEqual(TEXT("Next landing cycle can jump again"), Character->JumpCurrentCount, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsBlueprintInputTest, "MyFps.Movement.DefaultBlueprintInputLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsBlueprintInputTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	UInputMappingContext* Context = GetRuntimeContext(Fixture.Character);
	UEnhancedInputLocalPlayerSubsystem* Subsystem = Fixture.LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
	UEnhancedPlayerInput* PlayerInput = Cast<UEnhancedPlayerInput>(Fixture.Controller->PlayerInput);
	if (!TestNotNull(TEXT("Runtime context created without asset assignment"), Context) ||
		!TestNotNull(TEXT("Local input subsystem"), Subsystem) ||
		!TestNotNull(TEXT("Enhanced player input configured by project"), PlayerInput)) { return false; }
	TestTrue(TEXT("Actual template Blueprint controller"), Fixture.Controller->IsA<AMyFpsPlayerController>());
	UInputMappingContext* DefaultContext = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_Default.IMC_Default"));
	UInputMappingContext* MouseContext = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/Input/IMC_MouseLook.IMC_MouseLook"));
	if (!TestNotNull(TEXT("Original default IMC asset"), DefaultContext) ||
		!TestNotNull(TEXT("Original mouse-look IMC asset"), MouseContext)) { return false; }
	TestTrue(TEXT("Blueprint controller installed original default IMC"), Subsystem->HasMappingContext(DefaultContext));
	TestTrue(TEXT("Blueprint controller installed original mouse-look IMC"), Subsystem->HasMappingContext(MouseContext));
	TestTrue(TEXT("Context automatically installed"), Subsystem->HasMappingContext(Context));
	TestEqual(TEXT("Only five extra keyboard mappings"), Context->GetMappings().Num(), 5);
	Fixture.RebuildInputMappings();

	Fixture.Key(EKeys::W, true);
	Fixture.InputStep(1.0f);
	TestTrue(TEXT("Real W key through original IMC drives native run physics"),
		FMath::IsNearlyEqual(Fixture.Character->GetVelocity().Size2D(), 600.0f, 2.0f));
	Fixture.Key(EKeys::W, false);
	Fixture.Key(EKeys::SpaceBar, true);
	TestTrue(TEXT("Real Space key through original IMC performs native jump"),
		Fixture.Character->JumpCurrentCount == 1 && Fixture.Character->GetCharacterMovement()->IsFalling());
	Fixture.Key(EKeys::SpaceBar, false);
	for (int32 Frame = 0; Frame < 240 && Fixture.Character->GetCharacterMovement()->IsFalling(); ++Frame)
	{
		Fixture.InputStep(1.0f / 120);
	}
	TestTrue(TEXT("Keyboard jump lands on fixture floor"), Fixture.Character->GetCharacterMovement()->IsMovingOnGround());

	Fixture.Key(EKeys::LeftShift, true);
	TestTrue(TEXT("Shift starts sprint"), Fixture.Character->IsTacticalSprinting());
	Fixture.InputStep(0.05f);
	TestTrue(TEXT("Real held Shift survives action-value reconciliation"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftAlt, true);
	TestFalse(TEXT("Alt wins over Shift"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftAlt, false);
	TestTrue(TEXT("Actual Alt release resumes sprint"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftAlt, true);
	TestTrue(TEXT("Synthetic Canceled Alt executes release"), SendCanceledEvent(Fixture.Character, Context, EKeys::LeftAlt));
	TestTrue(TEXT("Sprint resumes after canceled walk"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftAlt, false);
	Fixture.Key(EKeys::LeftControl, true);
	TestTrue(TEXT("Ctrl lowers collision"), Fixture.Character->IsCrouched());
	Fixture.Key(EKeys::LeftControl, false);
	TestFalse(TEXT("Actual Ctrl release restores collision"), Fixture.Character->IsCrouched());
	Fixture.Key(EKeys::LeftControl, true);
	TestTrue(TEXT("Synthetic Canceled crouch executes"), SendCanceledEvent(Fixture.Character, Context, EKeys::LeftControl));
	TestFalse(TEXT("Canceled crouch restores collision"), Fixture.Character->IsCrouched());
	Fixture.Key(EKeys::LeftControl, false);
	Fixture.Key(EKeys::LeftShift, false);
	TestFalse(TEXT("Shift release clears sprint"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftShift, true);
	PlayerInput->FlushPressedKeys();
	Fixture.InputStep(0.01f);
	TestFalse(TEXT("Real input flush clears held sprint"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftShift, false);
	Fixture.Key(EKeys::LeftShift, true);
	TestTrue(TEXT("Fresh press after flush restores sprint"), Fixture.Character->IsTacticalSprinting());
	FModifyContextOptions Options;
	Options.bForceImmediately = true;
	Subsystem->RemoveMappingContext(Context, Options);
	Subsystem->ControlMappingsRebuiltThisFrame();
	TestFalse(TEXT("Context removal clears held sprint"), Fixture.Character->IsTacticalSprinting());
	TestTrue(TEXT("Runtime context removal leaves default IMC installed"), Subsystem->HasMappingContext(DefaultContext));
	Fixture.Key(EKeys::LeftShift, false);
	Fixture.Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	TestTrue(TEXT("Restart reinstalls context"), Subsystem->HasMappingContext(Context));
	Fixture.Controller->UnPossess();
	TestFalse(TEXT("Unpossess removes owned context"), Subsystem->HasMappingContext(Context));
	Fixture.Controller->Possess(Fixture.Character);
	Fixture.Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	TestTrue(TEXT("Repossess restores mapping"), Subsystem->HasMappingContext(Context));
	Fixture.Key(EKeys::Z, true);
	TestTrue(TEXT("Real Z after repossession enters prone"), Fixture.Character->GetMovementStance() == EFpsMovementStance::Prone);
	Fixture.Key(EKeys::Z, false);
	Fixture.Key(EKeys::Z, true);
	TestTrue(TEXT("Second real Z press restores standing"), Fixture.Character->GetMovementStance() == EFpsMovementStance::Standing);
	Fixture.Key(EKeys::Z, false);
	Fixture.Character->GetCharacterMovement()->Velocity = FVector(800, 0, 0);
	Fixture.Key(EKeys::C, true);
	TestTrue(TEXT("Real C key starts slide"), Fixture.Character->GetMovementStance() == EFpsMovementStance::Sliding);
	Fixture.Key(EKeys::C, false);
	const UEnhancedInputComponent* InputComponent = Cast<UEnhancedInputComponent>(Fixture.Character->InputComponent);
	for (const TCHAR* Name : { TEXT("JumpAction"), TEXT("MoveAction"), TEXT("LookAction"), TEXT("MouseLookAction") })
	{
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(AMyFpsCharacter::StaticClass(), Name);
		const UInputAction* Action = Property ? Cast<UInputAction>(Property->GetObjectPropertyValue_InContainer(Fixture.Character)) : nullptr;
		TestNotNull(FString::Printf(TEXT("Default Blueprint assigns %s"), Name), Action);
		bool bBound = false;
		for (const TUniquePtr<FEnhancedInputActionEventBinding>& Binding : InputComponent->GetActionEventBindings())
		{
			bBound |= Action && Binding->GetAction() == Action;
		}
		TestTrue(FString::Printf(TEXT("Original %s binding retained"), Name), bBound);
		if (Action && FCString::Strcmp(Name, TEXT("MouseLookAction")) == 0)
		{
			Fixture.Controller->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::MouseX, IE_Axis, 3.0f));
			Fixture.InputStep(1.0f / 120);
			TestTrue(TEXT("Real mouse-axis input flows through original mouse-look IMC"),
				PlayerInput->GetActionValue(Action).GetMagnitude() > UE_SMALL_NUMBER);
		}
	}
	UClass* HorrorClass = LoadClass<AHorrorCharacter>(nullptr,
		TEXT("/Game/Variant_Horror/Blueprints/BP_HorrorCharacter.BP_HorrorCharacter_C"));
	if (!TestNotNull(TEXT("Actual horror Blueprint loads"), HorrorClass)) { return false; }
	const AHorrorCharacter* HorrorDefaults = HorrorClass->GetDefaultObject<AHorrorCharacter>();
	TestFalse(TEXT("Horror Blueprint defaults opt out"), HorrorDefaults->bEnableAdvancedMovement);
	TestEqual(TEXT("Horror Blueprint keeps single jump"), HorrorDefaults->JumpMaxCount, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsQuantumAnimationTest, "MyFps.QuantumPlayer.AnimationAndPose",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsQuantumAnimationTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AMyFpsCharacter* Character = Fixture.Character;
	USkeletalMeshComponent* Body = Character->GetMesh();
	USkeletalMeshComponent* Follower = Character->GetFirstPersonMesh();
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	USkeletalMesh* BodyAsset = LoadObject<USkeletalMesh>(nullptr,
		TEXT("/Game/QuantumCharacter/Mesh/SKM_QuantumCharacter.SKM_QuantumCharacter"));
	USkeletalMesh* FollowerAsset = LoadObject<USkeletalMesh>(nullptr,
		TEXT("/Game/QuantumCharacter/Mesh/SKM_QuantumCharacter_NoHead.SKM_QuantumCharacter_NoHead"));
	USkeleton* Skeleton = LoadObject<USkeleton>(nullptr,
		TEXT("/Game/QuantumCharacter/Mesh/SK_Military_Character_Skeleton.SK_Military_Character_Skeleton"));
	if (!TestNotNull(TEXT("Quantum body loaded"), BodyAsset)
		|| !TestNotNull(TEXT("Quantum no-head mesh loaded"), FollowerAsset)
		|| !TestNotNull(TEXT("Quantum exact skeleton loaded"), Skeleton)) { return false; }

	TestTrue(TEXT("Saved default Blueprint uses exact Quantum body"), Body->GetSkeletalMeshAsset() == BodyAsset);
	TestTrue(TEXT("Saved default Blueprint uses exact no-head mesh"), Follower->GetSkeletalMeshAsset() == FollowerAsset);
	TestTrue(TEXT("Both loaded meshes have the exact imported skeleton"),
		BodyAsset->GetSkeleton() == Skeleton && FollowerAsset->GetSkeleton() == Skeleton);
	TestTrue(TEXT("Saved body mode instantiates a native class, not hardcoded single-node idle"),
		Body->GetAnimationMode() == EAnimationMode::AnimationBlueprint);
	TestTrue(TEXT("Saved body AnimClass is Quantum native locomotion"),
		Body->GetAnimClass() == UQuantumLocomotionAnimInstance::StaticClass());
	TestTrue(TEXT("Saved follower takes the world body's pose"), Follower->LeaderPoseComponent.Get() == Body);
	TestFalse(TEXT("Follower does not independently tick its pose"), Follower->ShouldTickPose());
	TestTrue(TEXT("Saved follower has no independent AnimClass/instance"),
		!Follower->GetAnimClass() && !Follower->GetAnimInstance() && !Follower->GetPostProcessInstance());
	TestTrue(TEXT("Saved follower uses Custom mode without a single-node evaluator"),
		Follower->GetAnimationMode() == EAnimationMode::AnimationCustomMode);
	TestTrue(TEXT("Body refreshes bones even when owner cannot see it"),
		Body->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones);
	TestTrue(TEXT("Body remains owner-no-see"), Body->bOwnerNoSee);
	TestTrue(TEXT("No-head mesh remains first-person only"),
		Follower->bOnlyOwnerSee && Follower->FirstPersonPrimitiveType == EFirstPersonPrimitiveType::FirstPerson);
	TestTrue(TEXT("First-person follower remains noncolliding"),
		Follower->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
	UQuantumLocomotionAnimInstance* Anim = Cast<UQuantumLocomotionAnimInstance>(Body->GetAnimInstance());
	if (!TestNotNull(TEXT("Integrated Blueprint actually instantiated Quantum locomotion; assign after full build"), Anim)
		|| Body->GetSkeletalMeshAsset() != BodyAsset || Follower->GetSkeletalMeshAsset() != FollowerAsset
		|| Follower->LeaderPoseComponent.Get() != Body) { return false; }

	const TCHAR* ClipNames[] = { TEXT("A_MM_Idle"), TEXT("A_MM_Walk_Fwd"), TEXT("A_MM_Run_Fwd"),
		TEXT("A_MM_Jump"), TEXT("A_MM_Fall_Loop"), TEXT("A_MM_Land") };
	UAnimSequence* Clips[] = { Anim->IdleAnimation.Get(), Anim->WalkAnimation.Get(), Anim->RunAnimation.Get(),
		Anim->JumpAnimation.Get(), Anim->FallAnimation.Get(), Anim->LandAnimation.Get() };
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Clips); ++Index)
	{
		const FString Path = FString::Printf(TEXT("/Game/QuantumCharacter/Demo/Animations/%s.%s"),
			ClipNames[Index], ClipNames[Index]);
		UAnimSequence* LoadedClip = LoadObject<UAnimSequence>(nullptr, *Path);
		if (!TestNotNull(FString::Printf(TEXT("%s loaded"), ClipNames[Index]), LoadedClip)
			|| !TestTrue(TEXT("Native clip default is the requested imported asset"), Clips[Index] == LoadedClip))
		{
			return false;
		}
		if (!TestTrue(TEXT("Loaded animation has exact mesh skeleton (no compatibility overrides)"),
			LoadedClip->GetSkeleton() == Skeleton)
			|| !TestTrue(TEXT("Clip is non-additive and has playable duration"),
				!LoadedClip->IsValidAdditive() && LoadedClip->GetPlayLength() > 0.0f)) { return false; }
	}
	TestTrue(TEXT("Animation cannot drive capsule root motion"), Anim->RootMotionMode == ERootMotionMode::IgnoreRootMotion);
	const FTransform OriginalMeshTransform = Body->GetRelativeTransform();
	const FVector StationaryLocation = Character->GetActorLocation();

	// Exercise the actual visibility-gated component tick before using subframe animation steps.
	Body->SetVisibility(false, false);
	// No renderer advances the on-screen clock in this fixture; use the explicit render clock.
	Body->bUseScreenRenderStateForUpdate = false;
	Body->SetLastRenderTime(-1000.0f);
	Follower->SetLastRenderTime(-1000.0f);
	Body->bRecentlyRendered = false;
	TestTrue(TEXT("Unrendered body's transform gate permits bone refresh"), Body->ShouldUpdateTransform(false));
	TestFalse(TEXT("Follower's pose gate prevents double evaluation"), Follower->ShouldTickPose());
	const float IdleTime = Anim->GetCurrentTime();
	Body->TickComponent(1.0f / 120, LEVELTICK_All, nullptr);
	TestFalse(TEXT("Hidden source was not treated as recently rendered"), Body->bRecentlyRendered);
	TestTrue(TEXT("Hidden component tick advanced the idle evaluator"), Anim->GetCurrentTime() > IdleTime);
	Fixture.TickQuantumPose(1.0f / 120);
	TestTrue(TEXT("Grounded stationary selects idle"), Anim->GetAnimationAsset() == Anim->IdleAnimation);
	Fixture.QuantumStep(0.1f);
	TestTrue(TEXT("Idle root motion does not displace capsule"), Character->GetActorLocation().Equals(StationaryLocation, 0.1f));

	auto CheckPoseAndCamera = [this, &Fixture, Character, Body, Follower, BodyAsset]()
	{
		TestTrue(TEXT("Loaded skeleton retains the camera head bone"),
			Body->GetBoneIndex(TEXT("head")) != INDEX_NONE && Follower->GetBoneIndex(TEXT("head")) != INDEX_NONE);
		const FTransform BodyHead = Body->GetSocketTransform(TEXT("head"), RTS_Component);
		const FTransform FollowerHead = Follower->GetSocketTransform(TEXT("head"), RTS_Component);
		TestTrue(TEXT("No-head follower reads evaluated leader head pose"), BodyHead.Equals(FollowerHead, 0.01f));
		const TArray<FTransform> LocalBones = Body->GetBoneSpaceTransforms();
		if (TestTrue(TEXT("Body has evaluated local bones"), !LocalBones.IsEmpty()))
		{
			TestTrue(TEXT("Evaluated root stays at mesh reference origin"),
				LocalBones[0].Equals(BodyAsset->GetRefSkeleton().GetRefBonePose()[0], 0.001f));
		}
		UCameraComponent* Camera = Character->GetFirstPersonCameraComponent();
		TestTrue(TEXT("Original camera still attaches to follower head socket"),
			Camera->GetAttachParent() == Follower && Camera->GetAttachSocketName() == TEXT("head"));
		FMinimalViewInfo View;
		Fixture.CalcCamera(1.0f, View);
		const FVector ExpectedView = Follower->GetSocketTransform(TEXT("head")).TransformPosition(Camera->GetRelativeLocation());
		TestTrue(TEXT("CalcCamera consumes the evaluated socket pose"), View.Location.Equals(ExpectedView, 0.1f));
		TestTrue(TEXT("Camera is finite and at meaningful standing head height"),
			!View.Location.ContainsNaN() && View.Location.Z > Fixture.BaseZ() + 50.0f
			&& View.Location.Z < Fixture.BaseZ() + 250.0f
			&& FVector::Dist2D(View.Location, Character->GetActorLocation()) < 120.0f);
	};
	CheckPoseAndCamera();

	Character->SetWalking(true);
	Fixture.QuantumStep(1.0f, true);
	TestTrue(TEXT("Native walking still reaches 220 cm/s"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 220.0f, 2.0f));
	TestTrue(TEXT("Walking selects compatible walk clip"), Anim->GetAnimationAsset() == Anim->WalkAnimation);
	TestTrue(TEXT("Walk playback matches movement speed"), FMath::IsNearlyEqual(Anim->GetPlayRate(), 1.0f, 0.02f));
	const float WalkTime = Anim->GetCurrentTime();
	const TArray<FTransform> WalkBones = Body->GetBoneSpaceTransforms();
	Fixture.QuantumStep(0.1f, true);
	const float ExpectedWalkTime = FMath::Fmod(WalkTime + 0.1f, Anim->WalkAnimation->GetPlayLength());
	TestTrue(TEXT("Same walk clip advances continuously without restarting"),
		FMath::IsNearlyEqual(Anim->GetCurrentTime(), ExpectedWalkTime, 0.002f));
	const TArray<FTransform> LaterWalkBones = Body->GetBoneSpaceTransforms();
	bool bPoseChanged = false;
	for (int32 Index = 1; Index < FMath::Min(WalkBones.Num(), LaterWalkBones.Num()); ++Index)
	{
		bPoseChanged |= !WalkBones[Index].Equals(LaterWalkBones[Index], 0.001f);
	}
	TestTrue(TEXT("Walk playback changes evaluated bones, not just an asset pointer"), bPoseChanged);
	CheckPoseAndCamera();

	Character->SetWalking(false);
	Fixture.QuantumStep(1.0f, true);
	TestTrue(TEXT("Native run reaches 600 cm/s"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 600.0f, 2.0f));
	TestTrue(TEXT("Running selects run clip"), Anim->GetAnimationAsset() == Anim->RunAnimation);
	Character->SetTacticalSprint(true);
	Fixture.QuantumStep(1.0f, true);
	TestTrue(TEXT("Native sprint still reaches 900 cm/s"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 900.0f, 2.0f));
	TestTrue(TEXT("Sprint reuses run with faster playback"),
		Anim->GetAnimationAsset() == Anim->RunAnimation && FMath::IsNearlyEqual(Anim->GetPlayRate(), 1.5f, 0.02f));
	const float SprintTime = Anim->GetCurrentTime();
	Fixture.QuantumStep(0.05f, true);
	TestTrue(TEXT("Same run clip also advances across sprint updates without resetting"),
		FMath::IsNearlyEqual(Anim->GetCurrentTime(),
			FMath::Fmod(SprintTime + 0.075f, Anim->RunAnimation->GetPlayLength()), 0.002f));
	Character->SetTacticalSprint(false);
	Fixture.QuantumStep(0.5f);

	Fixture.Jump(true);
	Fixture.QuantumStep(1.0f / 120);
	TestTrue(TEXT("Native jump remains rising"), Movement->IsFalling() && Movement->Velocity.Z > 0.0f && Character->JumpCurrentCount == 1);
	TestTrue(TEXT("Rising selects nonlooping jump"), Anim->GetAnimationAsset() == Anim->JumpAnimation && !Anim->IsLooping());
	Fixture.Jump(false);
	const float JumpTime = Anim->GetCurrentTime();
	Fixture.QuantumStep(0.05f);
	TestTrue(TEXT("Repeated rising updates do not reset jump playback"),
		FMath::IsNearlyEqual(Anim->GetCurrentTime(), FMath::Min(JumpTime + 0.05f, Anim->JumpAnimation->GetPlayLength()), 0.002f));
	for (int32 Frame = 0; Frame < 120 && Movement->Velocity.Z > 0.0f; ++Frame) { Fixture.QuantumStep(1.0f / 120); }
	TestTrue(TEXT("Descending selects looping fall"), Movement->IsFalling()
		&& Anim->GetAnimationAsset() == Anim->FallAnimation && Anim->IsLooping());
	for (int32 Frame = 0; Frame < 240 && Movement->IsFalling(); ++Frame) { Fixture.QuantumStep(1.0f / 120); }
	TestTrue(TEXT("Native landing resets jump count"), Movement->IsMovingOnGround() && Character->JumpCurrentCount == 0);
	TestTrue(TEXT("Air-to-ground transition selects nonlooping land"), Anim->GetAnimationAsset() == Anim->LandAnimation && !Anim->IsLooping());
	const float LandTime = Anim->GetCurrentTime();
	Fixture.QuantumStep(FMath::Min(0.03f, Anim->LandAnimation->GetPlayLength() * 0.1f));
	TestTrue(TEXT("Landing continues instead of restarting"), Anim->GetCurrentTime() > LandTime);
	Fixture.QuantumStep(0.3f, true);
	TestTrue(TEXT("Brief landing returns to live locomotion"), Anim->GetAnimationAsset() == Anim->WalkAnimation || Anim->GetAnimationAsset() == Anim->RunAnimation);
	Fixture.QuantumStep(1.0f);
	TestTrue(TEXT("Stopping returns to idle"), Anim->GetAnimationAsset() == Anim->IdleAnimation);
	TestTrue(TEXT("Animation preserves user's mesh transform"), Body->GetRelativeTransform().Equals(OriginalMeshTransform, 0.001f));
	TestFalse(TEXT("No animation root motion accumulated"), Anim->ConsumeExtractedRootMotion(1.0f).bHasRootMotion);
	CheckPoseAndCamera();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
