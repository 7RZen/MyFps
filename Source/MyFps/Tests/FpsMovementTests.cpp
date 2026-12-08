// Copyright Epic Games, Inc. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "MyFpsCharacter.h"
#include "ArmedFpsCharacter.h"
#include "Variant_Shooter/AI/ShooterAIController.h"
#include "Variant_Shooter/AI/ShooterNPC.h"
#include "Variant_Shooter/Weapons/ShooterWeapon.h"
#include "Variant_Shooter/Weapons/ShooterProjectile.h"
#include "MyFpsPlayerController.h"
#include "QuantumLocomotionAnimInstance.h"
#include "Variant_Horror/HorrorCharacter.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Camera/CameraComponent.h"
#include "CollisionQueryParams.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/WidgetComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "Engine/Engine.h"
#include "Engine/DamageEvents.h"
#include "Engine/EngineBaseTypes.h"
#include "Engine/LocalPlayer.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "GameFramework/WorldSettings.h"
#include "InputAction.h"
#include "InputKeyEventArgs.h"
#include "InputMappingContext.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "Perception/AIPerceptionComponent.h"
#include "Perception/AISenseConfig_Sight.h"
#include "Perception/AISense_Damage.h"
#include "Perception/AISense_Hearing.h"
#include "Perception/AISense_Sight.h"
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
		uint64 SavedFrameCounter = GFrameCounter;
		bool bUsedWeaponWorldTick = false;

		explicit FMovementWorld(bool bEnableAI = false)
			: LocalPlayer(nullptr)
		{
			UClass* CharacterClass = LoadClass<AMyFpsCharacter>(nullptr,
			                                                    TEXT(
				                                                    "/Game/FirstPerson/Blueprints/BP_FirstPersonCharacter.BP_FirstPersonCharacter_C"));
			UClass* ControllerClass = LoadClass<AMyFpsPlayerController>(nullptr,
			                                                            TEXT(
				                                                            "/Game/FirstPerson/Blueprints/BP_FirstPersonPlayerController.BP_FirstPersonPlayerController_C"));
			if (!CharacterClass || !ControllerClass || !GEngine)
			{
				return;
			}
			const UWorld::InitializationValues Values = UWorld::InitializationValues()
			                                            .AllowAudioPlayback(false).RequiresHitProxies(false).
			                                            CreatePhysicsScene(true)
			                                            .CreateNavigation(bEnableAI).CreateAISystem(bEnableAI).CreateFXSystem(
				                                            false)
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
				if (bEnableAI)
				{
					Character->SetPlayerState(World->SpawnActor<APlayerState>());
				}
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
			if (bUsedWeaponWorldTick)
			{
				GFrameCounter = SavedFrameCounter;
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
					struct
					{
						float Right;
						float Forward;
					} Params{0.0f, 1.0f};
					Character->ProcessEvent(Character->FindFunctionChecked(TEXT("DoMove")), &Params);
				}
				Character->GetCharacterMovement()->TickComponent(Seconds / Frames, LEVELTICK_All, nullptr);
			}
		}

		void Jump(bool bPressed)
		{
			Character->ProcessEvent(Character->FindFunctionChecked(bPressed ? TEXT("DoJumpStart") : TEXT("DoJumpEnd")),
			                        nullptr);
		}

		void RebuildInputMappings()
		{
			UEnhancedInputLocalPlayerSubsystem* Subsystem = LocalPlayer->GetSubsystem<
				UEnhancedInputLocalPlayerSubsystem>();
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

		// Weapon tests opt into the real world tick: advances game time, input,
		// projectile movement/physics and TimerManager together. Like UE 5.8's
		// FTestWorldWrapper, advance the frame counter and restore it on teardown
		// so TimerManager's once-per-frame guard does not skip subframes.
		void WeaponStep(float Seconds)
		{
			bUsedWeaponWorldTick = true;
			const int32 Frames = FMath::Max(1, FMath::CeilToInt(Seconds * 120));
			for (int32 Frame = 0; Frame < Frames; ++Frame)
			{
				World->Tick(LEVELTICK_All, Seconds / Frames);
				++GFrameCounter;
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

	// Exercise UE's real config importer using an isolated file, not GConfig or
	// disk writes. Restore every config field even on an early test return.
	struct FScopedPlayerTuning
	{
		UMyFpsPlayerTuning* Tuning = GetMutableDefault<UMyFpsPlayerTuning>();
		TStrongObjectPtr<UMyFpsPlayerTuning> Saved;

		explicit FScopedPlayerTuning(FConfigFile& File)
			: Saved(DuplicateObject<UMyFpsPlayerTuning>(Tuning, GetTransientPackage()))
		{
			UObject::FLoadConfigParams Params;
			Params.ConfigClass = UMyFpsPlayerTuning::StaticClass();
			Params.OverrideFile = &File;
			Tuning->LoadConfig(Params);
		}

		~FScopedPlayerTuning()
		{
			for (TFieldIterator<FProperty> It(UMyFpsPlayerTuning::StaticClass()); It; ++It)
			{
				if (It->HasAnyPropertyFlags(CPF_Config))
				{
					It->CopyCompleteValue_InContainer(Tuning, Saved.Get());
				}
			}
		}
	};

	void CheckPlayerTuning(FAutomationTestBase& Test, const AMyFpsCharacter* Character)
	{
		const UMyFpsPlayerTuning* Tuning = GetDefault<UMyFpsPlayerTuning>();
		for (TFieldIterator<FProperty> It(UMyFpsPlayerTuning::StaticClass()); It; ++It)
		{
			if (!It->HasAnyPropertyFlags(CPF_Config)) { continue; }
			const FProperty* PlayerProperty = FindFProperty<FProperty>(Character->GetClass(), It->GetFName());
			if (Test.TestNotNull(*FString::Printf(TEXT("Player exposes %s"), *It->GetName()), PlayerProperty))
			{
				Test.TestTrue(*FString::Printf(TEXT("Config %s reaches saved BP instance"), *It->GetName()),
					It->SameType(PlayerProperty) && It->Identical(
						It->ContainerPtrToValuePtr<void>(Tuning),
						PlayerProperty->ContainerPtrToValuePtr<void>(Character)));
			}
		}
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

	struct FRecordedShot
	{
		TWeakObjectPtr<AShooterProjectile> Projectile;
		FTransform SpawnTransform;
		double Time = 0;
	};

	// Observe real spawns without changing library projectile properties/classes.
	struct FShotRecorder
	{
		UWorld* World;
		FDelegateHandle Handle;
		TArray<FRecordedShot> Shots;

		explicit FShotRecorder(UWorld* InWorld) : World(InWorld)
		{
			Handle = World->AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateLambda(
				[this](AActor* Actor)
				{
					if (AShooterProjectile* Projectile = Cast<AShooterProjectile>(Actor))
					{
						Shots.Add({Projectile, Projectile->GetActorTransform(), World->GetTimeSeconds()});
					}
				}));
		}

		~FShotRecorder() { World->RemoveOnActorSpawnedHandler(Handle); }
	};

	struct FImpactRecorder
	{
		UWorld* World;
		UClass* EffectClass;
		UClass* GrenadeEffectClass;
		FDelegateHandle Handle;
		TArray<TWeakObjectPtr<AActor>> Effects;

		explicit FImpactRecorder(UWorld* InWorld) : World(InWorld)
		{
			EffectClass = LoadClass<AActor>(nullptr, TEXT(
				"/Game/Variant_Shooter/Blueprints/Pickups/Projectiles/BP_BulletImpactFire.BP_BulletImpactFire_C"));
			GrenadeEffectClass = LoadClass<AActor>(nullptr, TEXT(
				"/Game/Variant_Shooter/Blueprints/Pickups/Projectiles/BP_ShooterGrenadeExplosion.BP_ShooterGrenadeExplosion_C"));
			Handle = World->AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateLambda(
				[this](AActor* Actor)
				{
					if ((EffectClass && Actor->IsA(EffectClass))
						|| (GrenadeEffectClass && Actor->IsA(GrenadeEffectClass))) { Effects.Add(Actor); }
				}));
		}
		~FImpactRecorder() { World->RemoveOnActorSpawnedHandler(Handle); }
		int32 LiveCount() const
		{
			int32 Count = 0;
			for (const TWeakObjectPtr<AActor>& Effect : Effects) { Count += Effect.IsValid() ? 1 : 0; }
			return Count;
		}
	};

	UInputMappingContext* GetWeaponContext(AArmedFpsCharacter* Character)
	{
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(
			AArmedFpsCharacter::StaticClass(), TEXT("WeaponInputContext"));
		return Property ? Cast<UInputMappingContext>(Property->GetObjectPropertyValue_InContainer(Character)) : nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsPlayerTuningDefaultsTest, "MyFps.Movement.PlayerTuning.Defaults",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsPlayerTuningDefaultsTest::RunTest(const FString& Parameters)
{
	FpsMovementTests::FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	FpsMovementTests::CheckPlayerTuning(*this, Fixture.Character);

	FConfigFile File;
	const FString Filename = FPaths::ProjectConfigDir() / TEXT("DefaultGame.ini");
	TestTrue(TEXT("Developer tuning file exists"), FPaths::FileExists(Filename));
	File.Read(Filename);
	const FString Section = UMyFpsPlayerTuning::StaticClass()->GetPathName();
	int32 NumSettings = 0;
	for (TFieldIterator<FProperty> It(UMyFpsPlayerTuning::StaticClass()); It; ++It)
	{
		if (!It->HasAnyPropertyFlags(CPF_Config)) { continue; }
		FString Value;
		TestTrue(*FString::Printf(TEXT("DefaultGame.ini documents %s"), *It->GetName()),
			File.GetString(*Section, *It->GetName(), Value));
		++NumSettings;
	}
	TestEqual(TEXT("All movement, slide multiplier and health settings are config-backed"), NumSettings, 20);
	const FFloatProperty* HP = FindFProperty<FFloatProperty>(AShooterCharacter::StaticClass(), TEXT("MaxHP"));
	if (TestNotNull(TEXT("Health property"), HP))
	{
		TestEqual(TEXT("Config preserves saved BP max health"), GetDefault<UMyFpsPlayerTuning>()->MaxHP,
			HP->GetPropertyValue_InContainer(Fixture.Character->GetClass()->GetDefaultObject()));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsPlayerTuningOverridesTest, "MyFps.Movement.PlayerTuning.OverridesReachBlueprint",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsPlayerTuningOverridesTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FConfigFile File;
	const FString Section = UMyFpsPlayerTuning::StaticClass()->GetPathName();
	const struct { const TCHAR* Name; float Value; } Overrides[] =
	{
		{TEXT("RunMovementSpeed"), 710}, {TEXT("TacticalSprintMovementSpeed"), 1050},
		{TEXT("WalkMovementSpeed"), 260}, {TEXT("CrouchMovementSpeed"), 150},
		{TEXT("ProneMovementSpeed"), 85}, {TEXT("CrouchCapsuleHalfHeight"), 64},
		{TEXT("ProneCapsuleHalfHeight"), 40}, {TEXT("CrouchViewDrop"), 60},
		{TEXT("ProneViewDrop"), 110}, {TEXT("StanceViewInterpSpeed"), 7},
		{TEXT("NormalJumpVelocity"), 500}, {TEXT("SecondJumpVelocity"), 750},
		{TEXT("SlideMinimumStartSpeed"), 640}, {TEXT("SlideExitSpeed"), 200},
		{TEXT("SlideDuration"), 0.25f}, {TEXT("SlideGroundFriction"), 0.2f},
		{TEXT("SlideBrakingDeceleration"), 180}, {TEXT("SlideStartSpeedMultiplier"), 1.9f},
		{TEXT("MaxHP"), 725}
	};
	for (const auto& Override : Overrides) { File.SetFloat(*Section, Override.Name, Override.Value); }
	File.SetBool(*Section, TEXT("bEnableAdvancedMovement"), true);
	FScopedPlayerTuning ScopedTuning(File);
	// Prove the importer used the isolated file, not the native default.
	TestEqual(TEXT("UE config importer loads non-default run speed"), ScopedTuning.Tuning->RunMovementSpeed, 710.0f);
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AMyFpsCharacter* Character = Fixture.Character;
	CheckPlayerTuning(*this, Character);
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	Fixture.Step(1.0f, true);
	TestTrue(TEXT("Configured run speed drives CMC"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 710.0f, 2.0f));
	Character->SetTacticalSprint(true);
	Fixture.Step(1.0f, true);
	TestTrue(TEXT("Configured sprint drives CMC"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 1050.0f, 2.0f));
	Character->SetWalking(true);
	Fixture.Step(1.0f, true);
	TestTrue(TEXT("Configured walk drives CMC"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 260.0f, 2.0f));
	Character->ResetAdvancedMovementInput();

	FMinimalViewInfo StandingView, CrouchView, ProneView;
	Fixture.CalcCamera(1.0f, StandingView);
	Character->SetCrouchHeld(true);
	Fixture.Step(1.0f, true);
	TestEqual(TEXT("Configured crouch capsule reaches physics"), Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), 64.0f);
	TestTrue(TEXT("Configured crouch drives CMC"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 150.0f, 2.0f));
	Fixture.CalcCamera(1.0f, CrouchView);
	TestTrue(TEXT("Configured crouch view drop reaches camera"), FMath::IsNearlyEqual(StandingView.Location.Z - CrouchView.Location.Z, 60.0f, 1.0f));
	Character->SetCrouchHeld(false);
	Character->ToggleProne();
	Fixture.Step(1.0f, true);
	TestEqual(TEXT("Configured prone capsule reaches physics"), Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), 40.0f);
	TestTrue(TEXT("Configured prone drives CMC"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 85.0f, 2.0f));
	Fixture.CalcCamera(1.0f, ProneView);
	TestTrue(TEXT("Configured prone view drop reaches camera"), FMath::IsNearlyEqual(StandingView.Location.Z - ProneView.Location.Z, 110.0f, 1.0f));
	Character->ResetAdvancedMovementInput();

	Fixture.Jump(true);
	Fixture.Step(1.0f / 120);
	TestTrue(TEXT("Configured first jump impulse reaches CMC"), FMath::IsNearlyEqual(Movement->Velocity.Z, 500.0f, 20.0f));
	Fixture.Jump(false);
	Fixture.Jump(true);
	Fixture.Step(1.0f / 120);
	TestTrue(TEXT("Configured second jump impulse reaches CMC"), FMath::IsNearlyEqual(Movement->Velocity.Z, 750.0f, 20.0f));
	Fixture.Jump(false);
	for (int32 Frame = 0; Frame < 360 && Movement->IsFalling(); ++Frame) { Fixture.Step(1.0f / 120); }
	Movement->Velocity = FVector(639, 0, 0);
	TestFalse(TEXT("Configured slide entry threshold rejects old eligible speed"), Character->TryStartSlide());
	Movement->Velocity = FVector(640, 0, 0);
	TestTrue(TEXT("Configured slide threshold accepts exact entry"), Character->TryStartSlide());
	TestTrue(TEXT("Configured multiplier replaces fixed 1.5x boost"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 1216.0f, 0.01f));
	TestEqual(TEXT("Configured slide friction reaches CMC"), Movement->GroundFriction, 0.2f);
	TestEqual(TEXT("Configured slide braking reaches CMC"), Movement->BrakingDecelerationWalking, 180.0f);
	Fixture.Step(0.3f);
	TestTrue(TEXT("Configured slide duration ends slide"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
	Movement->Velocity = FVector(640, 0, 0);
	TestTrue(TEXT("Next configured slide starts"), Character->TryStartSlide());
	Movement->Velocity = FVector(199, 0, 0);
	Fixture.Step(1.0f / 120);
	TestTrue(TEXT("Configured exit speed ends slide"), Character->GetMovementStance() != EFpsMovementStance::Sliding);

	AShooterCharacter* Shooter = CastChecked<AShooterCharacter>(Character);
	Shooter->TakeDamage(724.0f, FDamageEvent(), nullptr, nullptr);
	TestFalse(TEXT("Configured MaxHP initializes actual CurrentHP"), Shooter->IsDead());
	Shooter->TakeDamage(1.0f, FDamageEvent(), nullptr, nullptr);
	TestTrue(TEXT("Configured health depletes at configured limit"), Shooter->IsDead());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsPlayerTuningDisabledTest, "MyFps.Movement.PlayerTuning.DisableAdvancedMovement",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsPlayerTuningDisabledTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FConfigFile File;
	File.SetBool(*UMyFpsPlayerTuning::StaticClass()->GetPathName(), TEXT("bEnableAdvancedMovement"), false);
	FScopedPlayerTuning ScopedTuning(File);
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	TestFalse(TEXT("Config overrides saved BP opt-in"), Fixture.Character->bEnableAdvancedMovement);
	TestNull(TEXT("Disabled config does not install advanced input actions"), GetRuntimeContext(Fixture.Character));
	Fixture.Character->GetCharacterMovement()->Velocity = FVector(900, 0, 0);
	TestFalse(TEXT("Disabled config blocks advanced slide behavior"), Fixture.Character->TryStartSlide());
	return true;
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
	TestTrue(
		TEXT("Prone collision is smaller than crouch"),
		Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight() < Character->CrouchCapsuleHalfHeight);
	TestTrue(TEXT("Prone preserves base"), FMath::IsNearlyEqual(Base, Fixture.BaseZ(), 0.02f));
	Fixture.Step(1.0f, true);
	TestTrue(TEXT("Crawl speed wins over held sprint"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 100.0f,
	                                                                         2.0f));
	FMinimalViewInfo ProneView;
	Fixture.CalcCamera(1.0f, ProneView);
	TestTrue(TEXT("Prone view below crouch view"), CrouchView.Location.Z - ProneView.Location.Z > 40.0f);

	UBoxComponent* Ceiling = Fixture.AddBox(
		FVector(Character->GetActorLocation().X, 0, Fixture.BaseZ() + 90), FVector(300, 300, 10));
	TestTrue(TEXT("Toggle out requests expansion"), Character->ToggleProne());
	Character->SetCrouchHeld(true);
	Fixture.Jump(true);
	Fixture.Step(0.05f);
	TestTrue(
		TEXT("Neither crouch nor stand can expand through low ceiling"),
		Character->GetMovementStance() == EFpsMovementStance::Prone);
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsSlideStartBoostTest, "MyFps.Movement.SlideStartSpeedBoost",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsSlideStartBoostTest::RunTest(const FString& Parameters)
{
	FpsMovementTests::FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AMyFpsCharacter* Character = Fixture.Character;
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	Movement->Velocity = FVector::ZeroVector;
	TestFalse(TEXT("Stationary slide rejected"), Character->TryStartSlide());
	TestTrue(TEXT("Rejected stationary slide leaves velocity unchanged"), Movement->Velocity.IsZero());
	TestTrue(TEXT("Rejected slide leaves standing stance"), Character->GetMovementStance() == EFpsMovementStance::Standing);

	const float EntrySpeeds[] = {550.0f, 800.0f, 900.0f};
	const float BoostedSpeeds[] = {825.0f, 1200.0f, 1350.0f};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(EntrySpeeds); ++Index)
	{
		Character->ResetAdvancedMovementInput();
		// Diagonal and opposite actor-forward: the boost must not redirect movement.
		const FVector EntryVelocity(EntrySpeeds[Index] * -0.6f, EntrySpeeds[Index] * 0.8f, 0.0f);
		Movement->Velocity = EntryVelocity;
		if (!TestTrue(TEXT("Eligible grounded slide starts"), Character->TryStartSlide())) { return false; }
		const FVector BoostedVelocity = Movement->Velocity;
		TestTrue(FString::Printf(TEXT("%.0f cm/s immediately boosts to %.0f cm/s"), EntrySpeeds[Index], BoostedSpeeds[Index]),
			FMath::IsNearlyEqual(BoostedVelocity.Size2D(), BoostedSpeeds[Index], 0.01f));
		TestTrue(TEXT("Boost preserves original velocity direction"),
			BoostedVelocity.GetSafeNormal().Equals(EntryVelocity.GetSafeNormal(), 0.000001f));
		TestTrue(TEXT("Walking cap includes boost"), FMath::IsNearlyEqual(Movement->MaxWalkSpeed, BoostedSpeeds[Index], 0.01f));
		TestTrue(TEXT("Crouched CMC cap includes boost"), FMath::IsNearlyEqual(Movement->GetMaxSpeed(), BoostedSpeeds[Index], 0.01f));
		TestFalse(TEXT("Already sliding cannot start again"), Character->TryStartSlide());
		TestTrue(TEXT("Repeated start does not stack boost"), Movement->Velocity.Equals(BoostedVelocity, 0.000001f));

		Fixture.Step(1.0f / 120, true);
		const FVector AfterTick = Movement->Velocity;
		TestTrue(TEXT("First native CMC tick keeps boost with normal braking"),
			AfterTick.Size2D() > EntrySpeeds[Index] && AfterTick.Size2D() < BoostedSpeeds[Index]);
		TestTrue(TEXT("Native slide tick preserves direction"),
			AfterTick.GetSafeNormal().Equals(EntryVelocity.GetSafeNormal(), 0.000001f));
		TestFalse(TEXT("Ticked slide still rejects another start"), Character->TryStartSlide());
		TestTrue(TEXT("Ticked slide cannot reapply boost"), Movement->Velocity.Equals(AfterTick, 0.000001f));
	}

	Character->ResetAdvancedMovementInput();
	Movement->Velocity = FVector(549, 0, 0);
	const FVector SlowVelocity = Movement->Velocity;
	TestFalse(TEXT("Boost cannot make an ineligible speed eligible"), Character->TryStartSlide());
	TestTrue(TEXT("Rejected slow slide leaves velocity unchanged"), Movement->Velocity.Equals(SlowVelocity));

	// Exercise native Crouch's rare expansion failure after slide eligibility:
	// the live requested height exceeds standing, and a real ceiling blocks it.
	const float CrouchHeight = Character->CrouchCapsuleHalfHeight;
	const float StandingHeight = Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
	Character->CrouchCapsuleHalfHeight = StandingHeight + 24.0f;
	UBoxComponent* Ceiling = Fixture.AddBox(
		FVector(Character->GetActorLocation().X, Character->GetActorLocation().Y, Fixture.BaseZ() + StandingHeight * 2 + 18),
		FVector(300, 300, 10));
	Movement->Velocity = FVector(480, 640, 0);
	const FVector BlockedVelocity = Movement->Velocity;
	const float GroundFriction = Movement->GroundFriction;
	const float Braking = Movement->BrakingDecelerationWalking;
	const float MaxAcceleration = Movement->MaxAcceleration;
	TestFalse(TEXT("Collision-blocked native crouch expansion rejects slide"), Character->TryStartSlide());
	TestFalse(TEXT("Failed expansion never confirms crouch"), Character->IsCrouched());
	TestTrue(TEXT("Failed crouch receives no boost"), Movement->Velocity.Equals(BlockedVelocity));
	TestTrue(TEXT("Failed slide restores standing"), Character->GetMovementStance() == EFpsMovementStance::Standing);
	TestEqual(TEXT("Failed slide restores capsule height"), Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), StandingHeight);
	TestEqual(TEXT("Failed slide restores friction"), Movement->GroundFriction, GroundFriction);
	TestEqual(TEXT("Failed slide restores braking"), Movement->BrakingDecelerationWalking, Braking);
	TestEqual(TEXT("Failed slide restores acceleration"), Movement->MaxAcceleration, MaxAcceleration);
	TestEqual(TEXT("Failed slide restores walking cap"), Movement->MaxWalkSpeed, Character->RunMovementSpeed);
	Character->CrouchCapsuleHalfHeight = CrouchHeight;
	Ceiling->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	TestTrue(TEXT("Valid slide after failure starts"), Character->TryStartSlide());
	TestTrue(TEXT("Next valid slide gets exactly one boost"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 1200.0f, 0.01f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsSlideDistanceTest, "MyFps.Movement.SlideDistanceIncrease",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsSlideDistanceTest::RunTest(const FString& Parameters)
{
	auto MeasureSlide = [this](float EntrySpeed, float FrameTime, bool bPreviousTuning)
	{
		FpsMovementTests::FMovementWorld Fixture;
		if (!Fixture.ValidatePhysicsFixture(*this)) { return 0.0; }
		AMyFpsCharacter* Character = Fixture.Character;
		if (bPreviousTuning)
		{
			Character->SlideDuration = 1.1f;
			Character->SlideGroundFriction = 0.5f;
			Character->SlideBrakingDeceleration = 350.0f;
		}
		UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
		Movement->Velocity = FVector(EntrySpeed, 0, 0);
		const FVector Start = Character->GetActorLocation();
		if (!TestTrue(TEXT("Grounded run/sprint slide starts"), Character->TryStartSlide())) { return 0.0; }
		TestTrue(TEXT("Both slide profiles receive the same entry boost"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), EntrySpeed * 1.5f, 0.01f));
		int32 Frames = 0;
		while (Character->GetMovementStance() == EFpsMovementStance::Sliding && Frames * FrameTime < 4.0f)
		{
			Movement->TickComponent(FrameTime, LEVELTICK_All, nullptr);
			++Frames;
		}
		TestTrue(TEXT("Uninterrupted slide still ends naturally"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
		return FVector::Dist2D(Start, Character->GetActorLocation());
	};
	for (float EntrySpeed : {600.0f, 900.0f})
	{
		for (float FrameRate : {30.0f, 60.0f, 120.0f})
		{
			const double PreviousDistance = MeasureSlide(EntrySpeed, 1.0f / FrameRate, true);
			const double ExtendedDistance = MeasureSlide(EntrySpeed, 1.0f / FrameRate, false);
			if (!TestTrue(TEXT("Both slide profiles produce real displacement"), PreviousDistance > 0 && ExtendedDistance > 0)) { return false; }
			const double Ratio = ExtendedDistance / PreviousDistance;
			AddInfo(FString::Printf(TEXT("Slide at %.0f cm/s, %.0f FPS: previous %.2f cm, extended %.2f cm (%.4fx)"),
				EntrySpeed, FrameRate, PreviousDistance, ExtendedDistance, Ratio));
			TestTrue(TEXT("Actual default Blueprint slide travels 50% farther, allowing frame-boundary exits"),
				FMath::IsNearlyEqual(Ratio, 1.5, 0.02));
		}
	}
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
	TestTrue(TEXT("Slide immediately boosts 800 to 1200"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 1200.0f, 0.01f));
	const FVector Start = Character->GetActorLocation();
	Fixture.Step(0.2f, true);
	TestTrue(TEXT("Slide carries real momentum"), Character->GetActorLocation().X - Start.X > 100.0f);
	TestTrue(TEXT("Slide decays without crouch-speed clamping or input acceleration"),
	         Movement->Velocity.Size2D() > 300.0f && Movement->Velocity.Size2D() < 1200.0f);
	Movement->Velocity = FVector(100, 0, 0);
	Fixture.Step(0.01f);
	TestTrue(TEXT("Low speed exits slide"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
	CheckRestored();

	const float DefaultSlideDuration = Character->SlideDuration;
	Character->SlideDuration = 0.15f;
	Movement->Velocity = FVector(800, 0, 0);
	TestTrue(TEXT("Duration slide starts"), Character->TryStartSlide());
	Fixture.Step(0.2f);
	TestTrue(TEXT("Duration bounded"), Character->GetMovementStance() != EFpsMovementStance::Sliding);
	CheckRestored();
	Character->SlideDuration = DefaultSlideDuration;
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
	TestTrue(
		TEXT("Slide jump restores full capsule and jumps"),
		!Character->IsCrouched() && Movement->IsFalling() && Character->JumpCurrentCount == 1);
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
	TestTrue(
		TEXT("Disabled input exits slide synchronously"),
		Character->GetMovementStance() != EFpsMovementStance::Sliding);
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
	UEnhancedInputLocalPlayerSubsystem* Subsystem = Fixture.LocalPlayer->GetSubsystem<
		UEnhancedInputLocalPlayerSubsystem>();
	UEnhancedPlayerInput* PlayerInput = Cast<UEnhancedPlayerInput>(Fixture.Controller->PlayerInput);
	if (!TestNotNull(TEXT("Runtime context created without asset assignment"), Context) ||
		!TestNotNull(TEXT("Local input subsystem"), Subsystem) ||
		!TestNotNull(TEXT("Enhanced player input configured by project"), PlayerInput)) { return false; }
	TestTrue(TEXT("Actual template Blueprint controller"), Fixture.Controller->IsA<AMyFpsPlayerController>());
	UInputMappingContext* DefaultContext = LoadObject<UInputMappingContext>(
		nullptr, TEXT("/Game/Input/IMC_Default.IMC_Default"));
	UInputMappingContext* MouseContext = LoadObject<UInputMappingContext>(
		nullptr, TEXT("/Game/Input/IMC_MouseLook.IMC_MouseLook"));
	if (!TestNotNull(TEXT("Original default IMC asset"), DefaultContext) ||
		!TestNotNull(TEXT("Original mouse-look IMC asset"), MouseContext)) { return false; }
	TestTrue(TEXT("Blueprint controller installed original default IMC"), Subsystem->HasMappingContext(DefaultContext));
	TestTrue(
		TEXT("Blueprint controller installed original mouse-look IMC"), Subsystem->HasMappingContext(MouseContext));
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
	TestTrue(
		TEXT("Keyboard jump lands on fixture floor"), Fixture.Character->GetCharacterMovement()->IsMovingOnGround());

	Fixture.Key(EKeys::LeftShift, true);
	TestTrue(TEXT("Shift starts sprint"), Fixture.Character->IsTacticalSprinting());
	Fixture.InputStep(0.05f);
	TestTrue(TEXT("Real held Shift survives action-value reconciliation"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftAlt, true);
	TestFalse(TEXT("Alt wins over Shift"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftAlt, false);
	TestTrue(TEXT("Actual Alt release resumes sprint"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftAlt, true);
	TestTrue(TEXT("Synthetic Canceled Alt executes release"), SendCanceledEvent(Fixture.Character, Context,
		         EKeys::LeftAlt));
	TestTrue(TEXT("Sprint resumes after canceled walk"), Fixture.Character->IsTacticalSprinting());
	Fixture.Key(EKeys::LeftAlt, false);
	Fixture.Key(EKeys::LeftControl, true);
	TestTrue(TEXT("Ctrl lowers collision"), Fixture.Character->IsCrouched());
	Fixture.Key(EKeys::LeftControl, false);
	TestFalse(TEXT("Actual Ctrl release restores collision"), Fixture.Character->IsCrouched());
	Fixture.Key(EKeys::LeftControl, true);
	TestTrue(TEXT("Synthetic Canceled crouch executes"), SendCanceledEvent(Fixture.Character, Context,
	                                                                       EKeys::LeftControl));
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
	TestTrue(
		TEXT("Runtime context removal leaves default IMC installed"), Subsystem->HasMappingContext(DefaultContext));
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
	TestTrue(
		TEXT("Real Z after repossession enters prone"),
		Fixture.Character->GetMovementStance() == EFpsMovementStance::Prone);
	Fixture.Key(EKeys::Z, false);
	Fixture.Key(EKeys::Z, true);
	TestTrue(
		TEXT("Second real Z press restores standing"),
		Fixture.Character->GetMovementStance() == EFpsMovementStance::Standing);
	Fixture.Key(EKeys::Z, false);
	Fixture.Character->GetCharacterMovement()->Velocity = FVector(800, 0, 0);
	Fixture.Key(EKeys::C, true);
	TestTrue(TEXT("Real C key starts slide"), Fixture.Character->GetMovementStance() == EFpsMovementStance::Sliding);
	Fixture.Key(EKeys::C, false);
	const UEnhancedInputComponent* InputComponent = Cast<UEnhancedInputComponent>(Fixture.Character->InputComponent);
	for (const TCHAR* Name : {TEXT("JumpAction"), TEXT("MoveAction"), TEXT("LookAction"), TEXT("MouseLookAction")})
	{
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(AMyFpsCharacter::StaticClass(), Name);
		const UInputAction* Action = Property
			                             ? Cast<UInputAction>(
				                             Property->GetObjectPropertyValue_InContainer(Fixture.Character))
			                             : nullptr;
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
	                                                  TEXT(
		                                                  "/Game/Variant_Horror/Blueprints/BP_HorrorCharacter.BP_HorrorCharacter_C"));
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
	                                                     TEXT(
		                                                     "/Game/QuantumCharacter/Mesh/SKM_QuantumCharacter.SKM_QuantumCharacter"));
	USkeletalMesh* FollowerAsset = LoadObject<USkeletalMesh>(nullptr,
	                                                         TEXT(
		                                                         "/Game/QuantumCharacter/Mesh/SKM_QuantumCharacter_NoHead.SKM_QuantumCharacter_NoHead"));
	USkeleton* Skeleton = LoadObject<USkeleton>(nullptr,
	                                            TEXT(
		                                            "/Game/QuantumCharacter/Mesh/SK_Military_Character_Skeleton.SK_Military_Character_Skeleton"));
	if (!TestNotNull(TEXT("Quantum body loaded"), BodyAsset)
		|| !TestNotNull(TEXT("Quantum no-head mesh loaded"), FollowerAsset)
		|| !TestNotNull(TEXT("Quantum exact skeleton loaded"), Skeleton)) { return false; }

	TestTrue(TEXT("Saved default Blueprint uses exact Quantum body"), Body->GetSkeletalMeshAsset() == BodyAsset);
	TestTrue(
		TEXT("Saved default Blueprint uses exact no-head mesh"), Follower->GetSkeletalMeshAsset() == FollowerAsset);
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
	if (!TestNotNull(
			TEXT("Integrated Blueprint actually instantiated Quantum locomotion; assign after full build"), Anim)
		|| Body->GetSkeletalMeshAsset() != BodyAsset || Follower->GetSkeletalMeshAsset() != FollowerAsset
		|| Follower->LeaderPoseComponent.Get() != Body) { return false; }

	const TCHAR* ClipNames[] = {
		TEXT("A_MM_Idle"), TEXT("A_MM_Walk_Fwd"), TEXT("A_MM_Run_Fwd"),
		TEXT("A_MM_Jump"), TEXT("A_MM_Fall_Loop"), TEXT("A_MM_Land")
	};
	UAnimSequence* Clips[] = {
		Anim->IdleAnimation.Get(), Anim->WalkAnimation.Get(), Anim->RunAnimation.Get(),
		Anim->JumpAnimation.Get(), Anim->FallAnimation.Get(), Anim->LandAnimation.Get()
	};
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
	TestTrue(
		TEXT("Animation cannot drive capsule root motion"), Anim->RootMotionMode == ERootMotionMode::IgnoreRootMotion);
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
	TestTrue(
		TEXT("Idle root motion does not displace capsule"),
		Character->GetActorLocation().Equals(StationaryLocation, 0.1f));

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
		const FVector ExpectedView = Follower->GetSocketTransform(TEXT("head")).TransformPosition(
			Camera->GetRelativeLocation());
		TestTrue(TEXT("CalcCamera consumes the evaluated socket pose"), View.Location.Equals(ExpectedView, 0.1f));
		TestTrue(TEXT("Camera is finite and at meaningful standing head height"),
		         !View.Location.ContainsNaN() && View.Location.Z > Fixture.BaseZ() + 50.0f
		         && View.Location.Z < Fixture.BaseZ() + 250.0f
		         && FVector::Dist2D(View.Location, Character->GetActorLocation()) < 120.0f);
	};
	CheckPoseAndCamera();

	Character->SetWalking(true);
	Fixture.QuantumStep(1.0f, true);
	TestTrue(TEXT("Native walking still reaches 220 cm/s"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 220.0f,
		         2.0f));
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
	TestTrue(TEXT("Native sprint still reaches 900 cm/s"), FMath::IsNearlyEqual(Movement->Velocity.Size2D(), 900.0f,
		         2.0f));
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
	TestTrue(
		TEXT("Native jump remains rising"),
		Movement->IsFalling() && Movement->Velocity.Z > 0.0f && Character->JumpCurrentCount == 1);
	TestTrue(
		TEXT("Rising selects nonlooping jump"), Anim->GetAnimationAsset() == Anim->JumpAnimation && !Anim->IsLooping());
	Fixture.Jump(false);
	const float JumpTime = Anim->GetCurrentTime();
	Fixture.QuantumStep(0.05f);
	TestTrue(TEXT("Repeated rising updates do not reset jump playback"),
	         FMath::IsNearlyEqual(Anim->GetCurrentTime(),
	                              FMath::Min(JumpTime + 0.05f, Anim->JumpAnimation->GetPlayLength()), 0.002f));
	for (int32 Frame = 0; Frame < 120 && Movement->Velocity.Z > 0.0f; ++Frame) { Fixture.QuantumStep(1.0f / 120); }
	TestTrue(TEXT("Descending selects looping fall"), Movement->IsFalling()
	         && Anim->GetAnimationAsset() == Anim->FallAnimation && Anim->IsLooping());
	for (int32 Frame = 0; Frame < 240 && Movement->IsFalling(); ++Frame) { Fixture.QuantumStep(1.0f / 120); }
	TestTrue(
		TEXT("Native landing resets jump count"), Movement->IsMovingOnGround() && Character->JumpCurrentCount == 0);
	TestTrue(
		TEXT("Air-to-ground transition selects nonlooping land"),
		Anim->GetAnimationAsset() == Anim->LandAnimation && !Anim->IsLooping());
	const float LandTime = Anim->GetCurrentTime();
	Fixture.QuantumStep(FMath::Min(0.03f, Anim->LandAnimation->GetPlayLength() * 0.1f));
	TestTrue(TEXT("Landing continues instead of restarting"), Anim->GetCurrentTime() > LandTime);
	Fixture.QuantumStep(0.3f, true);
	TestTrue(
		TEXT("Brief landing returns to live locomotion"),
		Anim->GetAnimationAsset() == Anim->WalkAnimation || Anim->GetAnimationAsset() == Anim->RunAnimation);
	Fixture.QuantumStep(1.0f);
	TestTrue(TEXT("Stopping returns to idle"), Anim->GetAnimationAsset() == Anim->IdleAnimation);
	TestTrue(
		TEXT("Animation preserves user's mesh transform"),
		Body->GetRelativeTransform().Equals(OriginalMeshTransform, 0.001f));
	TestFalse(TEXT("No animation root motion accumulated"), Anim->ConsumeExtractedRootMotion(1.0f).bHasRootMotion);
	CheckPoseAndCamera();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsGuardSensesTest, "MyFps.Guards.SightHearingAndCover",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsGuardSensesTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture(/*bEnableAI=*/true);
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	if (!TestTrue(TEXT("Perception source is a human player"), Fixture.Character->IsPlayerControlled())) { return false; }

	UClass* GuardClass = LoadClass<AShooterNPC>(nullptr,
		TEXT("/Game/Variant_Shooter/Blueprints/AI/BP_ShooterNPC.BP_ShooterNPC_C"));
	if (!TestNotNull(TEXT("Saved guard Blueprint"), GuardClass)) { return false; }

	const FTransform GuardTransform(FVector(900.0, 0.0, 98.0));
	AShooterNPC* Guard = Fixture.World->SpawnActorDeferred<AShooterNPC>(GuardClass, GuardTransform, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!TestNotNull(TEXT("Guard spawned"), Guard)) { return false; }
	Guard->Tags.Add(TEXT("PostOfficeGuard"));
	Guard->FinishSpawning(GuardTransform);
	if (!Guard->GetController()) { Guard->SpawnDefaultController(); }
	AShooterAIController* GuardController = Cast<AShooterAIController>(Guard->GetController());
	if (!TestNotNull(TEXT("Saved guard AI controller"), GuardController)) { return false; }
	UAIPerceptionComponent* Perception = GuardController->GetAIPerceptionComponent();
	if (!TestNotNull(TEXT("Guard perception"), Perception)) { return false; }
	const UAISenseConfig_Sight* SightConfig = Perception->GetSenseConfig<UAISenseConfig_Sight>();
	if (!TestNotNull(TEXT("Saved guard sight sense"), SightConfig)) { return false; }
	TestEqual(TEXT("Human-like wide forward cone, measured on either side"),
	          SightConfig->PeripheralVisionAngleDegrees, 85.0f);

	Fixture.Character->Tags.AddUnique(TEXT("Player"));
	Guard->GetCharacterMovement()->DisableMovement();
	FShotRecorder Recorder(Fixture.World);
	const auto FaceForward = [Guard, GuardController]
	{
		Guard->SetActorRotation(FRotator::ZeroRotator);
		GuardController->SetControlRotation(FRotator::ZeroRotator);
	};
	const auto SeesPlayer = [&] { return Perception->HasActiveStimulus(*Fixture.Character,
		UAISense::GetSenseID<UAISense_Sight>()); };
	const auto HearsPlayer = [&] { return Perception->HasActiveStimulus(*Fixture.Character,
		UAISense::GetSenseID<UAISense_Hearing>()); };

	FaceForward();
	Fixture.WeaponStep(0.5f);
	TestFalse(TEXT("Stationary player behind the guard is outside its vision"), SeesPlayer());
	TestNull(TEXT("Guard does not target the quiet player behind it"), GuardController->GetCurrentTarget());
	TestEqual(TEXT("Guard does not fire into the rear blind spot"), Recorder.Shots.Num(), 0);
	TestFalse(TEXT("A stationary player emits no footsteps"), HearsPlayer());

	UBoxComponent* Wall = Fixture.AddBox(FVector(1050.0, 0.0, 150.0), FVector(30.0, 600.0, 150.0));
	Fixture.Character->SetActorLocation(FVector(1250.0, 0.0, 98.0), false, nullptr, ETeleportType::TeleportPhysics);
	Fixture.Controller->SetControlRotation(FRotator(0.0, 90.0, 0.0));
	Fixture.RebuildInputMappings();
	Fixture.WeaponStep(0.15f);
	TestFalse(TEXT("Moving the test pawn into position does not emit a footstep"), HearsPlayer());
	Fixture.Key(EKeys::W, true);
	Fixture.WeaponStep(0.6f);
	Fixture.Key(EKeys::W, false);
	Fixture.Character->GetCharacterMovement()->StopMovementImmediately();
	TestTrue(TEXT("Running footsteps are audible through nearby cover"), HearsPlayer());
	TestNull(TEXT("Footsteps do not make a hidden player a live target"), GuardController->GetCurrentTarget());
	Perception->ForgetActor(Fixture.Character);

	Wall->GetOwner()->SetActorLocation(FVector(1400.0, 0.0, 150.0));
	const FVector HiddenPosition(1900.0, 0.0, 98.0);
	Fixture.Character->SetActorLocation(HiddenPosition, false, nullptr, ETeleportType::TeleportPhysics);
	FaceForward();
	Fixture.WeaponStep(0.5f);
	TestFalse(TEXT("Wall blocks a player straight ahead"), SeesPlayer());
	TestNull(TEXT("A stationary hidden player is not targeted"), GuardController->GetCurrentTarget());

	UAISense_Damage::ReportDamageEvent(Fixture.World, Guard, Fixture.Character, 1.0f,
		HiddenPosition, Guard->GetActorLocation());
	Fixture.WeaponStep(0.25f);
	TestNull(TEXT("Damage perception alone cannot acquire a hidden player"), GuardController->GetCurrentTarget());

	Fixture.Controller->SetControlRotation(FRotator(45.0, 0.0, 0.0));
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	Fixture.WeaponStep(0.45f);
	TestEqual(TEXT("Only the player fires while the wall blocks vision"), Recorder.Shots.Num(), 1);
	TestTrue(TEXT("Guard hears the real gunshot 10 meters away behind a wall"), HearsPlayer());
	TestNull(TEXT("Hearing does not supply a live target through cover"), GuardController->GetCurrentTarget());

	Wall->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FaceForward();
	Fixture.WeaponStep(1.0f);
	TestTrue(TEXT("Guard sees a player in front as cover clears"), SeesPlayer());
	TestTrue(TEXT("Successful sight acquires the player"), GuardController->GetCurrentTarget() == Fixture.Character);
	TestTrue(TEXT("Guard fires after visual acquisition"), Recorder.Shots.Num() > 1);

	Wall->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Fixture.WeaponStep(0.45f);
	TestFalse(TEXT("Guard loses sight when player returns behind cover"), SeesPlayer());
	TestNull(TEXT("Lost sight clears live targeting even with remembered sound"), GuardController->GetCurrentTarget());
	const int32 ShotsAfterLoss = Recorder.Shots.Num();
	Fixture.WeaponStep(0.8f);
	TestEqual(TEXT("Guard stops firing after losing sight"), Recorder.Shots.Num(), ShotsAfterLoss);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsWeaponLoadoutTest, "MyFps.Weapons.LoadoutInputAndRefire",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsWeaponLoadoutTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Default BP must be reparented to ArmedFpsCharacter after full build"), Character))
	{
		return false;
	}
	FShotRecorder Recorder(Fixture.World);
	Fixture.RebuildInputMappings();
	Fixture.TickQuantumPose(1.0f / 120);
	TestEqual(TEXT("Exactly three startup weapons"), Character->GetOwnedWeaponCount(), 3);
	TestEqual(TEXT("Default pistol slot"), Character->GetCurrentWeaponSlot(), 0);
	const TCHAR* Names[] = {TEXT("Pistol"), TEXT("Rifle"), TEXT("GrenadeLauncher")};
	const FKey Keys[] = {EKeys::One, EKeys::Two, EKeys::Three};
	const TSubclassOf<UAnimInstance> BodyAnimClass = Character->GetMesh()->GetAnimClass();
	const FTransform BodyTransform = Character->GetMesh()->GetRelativeTransform();
	const FTransform CameraTransform = Character->GetFirstPersonCameraComponent()->GetRelativeTransform();
	for (int32 Slot = 0; Slot < 3; ++Slot)
	{
		AShooterWeapon* Weapon = Character->GetWeaponInSlot(Slot);
		if (!TestNotNull(TEXT("Startup slot has a live weapon"), Weapon)) { return false; }
		const FString Path = FString::Printf(
			TEXT("/Game/Variant_Shooter/Blueprints/Pickups/Weapons/BP_ShooterWeapon_%s.BP_ShooterWeapon_%s_C"),
			Names[Slot], Names[Slot]);
		UClass* ExpectedClass = LoadClass<AShooterWeapon>(nullptr, *Path);
		TestTrue(
			TEXT("Slot uses the exact library weapon class"), ExpectedClass && Weapon->GetClass() == ExpectedClass);
		TestTrue(
			TEXT("Weapon owner and instigator are the player"),
			Weapon->GetOwner() == Character && Weapon->GetInstigator() == Character);
		TestTrue(TEXT("Startup finite clips with infinite reserves"),
		         Weapon->UsesManualMagazineReload() && Weapon->HasInfiniteReserveAmmo());
		TestEqual(TEXT("Only rifle is full-auto"), Weapon->IsFullAuto(), Slot == 1);
		Character->AddWeaponClass(Character->StartingWeaponClasses[Slot]);
		Fixture.Key(Keys[Slot], true);
		Fixture.Key(Keys[Slot], false);
		TestEqual(TEXT("Real number key selects fixed slot"), Character->GetCurrentWeaponSlot(), Slot);
		for (int32 OtherSlot = 0; OtherSlot < 3; ++OtherSlot)
		{
			AShooterWeapon* Other = Character->GetWeaponInSlot(OtherSlot);
			if (!Other) { return false; }
			TestEqual(TEXT("Only equipped actor is active"), Other->IsWeaponActive(), OtherSlot == Slot);
			TestEqual(TEXT("Reparented FP mesh visibility switches"), Other->GetFirstPersonMesh()->IsVisible(),
			          OtherSlot == Slot);
			TestEqual(TEXT("Reparented TP mesh visibility switches"), Other->GetThirdPersonMesh()->IsVisible(),
			          OtherSlot == Slot);
			TestEqual(
				TEXT("FP hidden-in-game flag switches"), static_cast<bool>(Other->GetFirstPersonMesh()->bHiddenInGame),
				OtherSlot != Slot);
			TestEqual(
				TEXT("TP hidden-in-game flag switches"), static_cast<bool>(Other->GetThirdPersonMesh()->bHiddenInGame),
				OtherSlot != Slot);
		}
		TestTrue(TEXT("FP weapon is attached to Quantum's animated grip socket"),
		         Weapon->GetFirstPersonMesh()->GetAttachParent() == Character->GetFirstPersonMesh()
		         && Weapon->GetFirstPersonMesh()->GetAttachSocketName() == TEXT("Weapon"));
		TestTrue(TEXT("TP weapon is attached to configured body hand"),
		         Weapon->GetThirdPersonMesh()->GetAttachParent() == Character->GetMesh()
		         && Weapon->GetThirdPersonMesh()->GetAttachSocketName() == TEXT("hand_r"));
		TestTrue(TEXT("Switch preserves Quantum native AnimClass"),
		         BodyAnimClass == UQuantumLocomotionAnimInstance::StaticClass() && Character->GetMesh()->GetAnimClass()
		         == BodyAnimClass);
		TestTrue(TEXT("Switch preserves no-head Custom/leader setup"),
		         Character->GetFirstPersonMesh()->GetAnimationMode() == EAnimationMode::AnimationCustomMode
		         && !Character->GetFirstPersonMesh()->GetAnimClass()
		         && Character->GetFirstPersonMesh()->LeaderPoseComponent.Get() == Character->GetMesh());
		TestTrue(TEXT("Switch does not move player camera/body"),
		         CameraTransform.Equals(Character->GetFirstPersonCameraComponent()->GetRelativeTransform(), 0.001f)
		         && BodyTransform.Equals(Character->GetMesh()->GetRelativeTransform(), 0.001f));
	}
	TestEqual(TEXT("Repeated grants never duplicate startup inventory"), Character->GetOwnedWeaponCount(), 3);
	Fixture.Key(EKeys::One, true);
	Fixture.Key(EKeys::One, false);
	AShooterWeapon* Pistol = Character->GetEquippedWeapon();
	if (!Pistol) { return false; }
	const FNameProperty* MuzzleProperty = FindFProperty<FNameProperty>(AShooterWeapon::StaticClass(),
	                                                                   TEXT("MuzzleSocketName"));
	const FFloatProperty* OffsetProperty = FindFProperty<FFloatProperty>(
		AShooterWeapon::StaticClass(), TEXT("MuzzleOffset"));
	if (!MuzzleProperty || !OffsetProperty) { return false; }
	const FName MuzzleSocket = MuzzleProperty->GetPropertyValue_InContainer(Pistol);
	TestTrue(
		TEXT("Library pistol has a real muzzle socket"), Pistol->GetFirstPersonMesh()->DoesSocketExist(MuzzleSocket));
	const FVector Muzzle = Pistol->GetFirstPersonMesh()->GetSocketLocation(MuzzleSocket);
	const FVector AimTarget = Character->GetWeaponTargetLocation();
	const FVector AimDirection = (AimTarget - Muzzle).GetSafeNormal();
	const FVector ExpectedSpawn = Muzzle + AimDirection * OffsetProperty->GetPropertyValue_InContainer(Pistol);
	const FVector ViewOrigin = Character->GetFirstPersonCameraComponent()->GetComponentLocation();
	TestTrue(
		TEXT("No fixture game time has advanced before first press"),
		Fixture.World->GetTimeSeconds() < Pistol->GetRefireRate());
	Fixture.Key(EKeys::LeftMouseButton, true);
	if (!TestEqual(TEXT("Immediate first press actually spawns a projectile"), Recorder.Shots.Num(), 1))
	{
		return false;
	}
	AShooterProjectile* FirstProjectile = Recorder.Shots[0].Projectile.Get();
	if (!TestNotNull(TEXT("Spawned library projectile is live"), FirstProjectile)) { return false; }
	TestTrue(
		TEXT("Projectile is owned/instigated by player"),
		FirstProjectile->GetOwner() == Character && FirstProjectile->GetInstigator() == Character);
	const USphereComponent* FirstCollision = FirstProjectile->FindComponentByClass<USphereComponent>();
	if (!TestNotNull(TEXT("Library bullet collision sphere"), FirstCollision)) { return false; }
	// A low animated hand can put the muzzle path through the fixture floor.
	// Require the exact safe origin, not an unconditional camera/muzzle fallback.
	FCollisionQueryParams MuzzleQuery(SCENE_QUERY_STAT(TestAnimatedMuzzleClearance), false);
	MuzzleQuery.AddIgnoredActor(Character);
	MuzzleQuery.AddIgnoredActor(Pistol);
	MuzzleQuery.AddIgnoredActor(FirstProjectile);
	FHitResult MuzzleObstruction;
	const bool bMuzzleBlocked = Fixture.World->SweepSingleByChannel(MuzzleObstruction, ViewOrigin, ExpectedSpawn,
	                                                                FQuat::Identity,
	                                                                FirstCollision->GetCollisionObjectType(),
	                                                                FCollisionShape::MakeSphere(
		                                                                FirstCollision->GetUnscaledSphereRadius()),
	                                                                MuzzleQuery,
	                                                                FCollisionResponseParams(
		                                                                FirstCollision->
		                                                                GetCollisionResponseToChannels()));
	TestFalse(TEXT("Standing camera has projectile sphere clearance"), MuzzleObstruction.bStartPenetrating);
	const FVector SafeSpawn = bMuzzleBlocked ? ViewOrigin : ExpectedSpawn;
	TestTrue(TEXT("Projectile uses animated muzzle unless the actual sphere path is obstructed"),
	         Recorder.Shots[0].SpawnTransform.GetLocation().Equals(SafeSpawn, 0.1f));
	TestTrue(TEXT("Projectile points toward camera aim"),
	         FVector::DotProduct(Recorder.Shots[0].SpawnTransform.GetRotation().GetForwardVector(),
	                             (AimTarget - SafeSpawn).GetSafeNormal()) > 0.98f);
	TestTrue(
		TEXT("Projectile ignores shooter during movement"), FirstCollision->GetMoveIgnoreActors().Contains(Character));
	// Aim subsequent refire tests up and away from the fixture's player, avoiding
	// self-damage from library grenade settings without altering those settings.
	Fixture.Controller->SetControlRotation(FRotator(45, 0, 0));
	FMinimalViewInfo AimView;
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, AimView);

	// Both semi-auto weapons: no delayed shot from an early press, no repeats
	// on hold, and finite clips which remain empty until a timed manual reload.
	for (int32 Slot : {0, 2})
	{
		Fixture.Key(EKeys::LeftMouseButton, false);
		Character->SelectWeaponSlot(Slot);
		AShooterWeapon* Weapon = Character->GetEquippedWeapon();
		const float Rate = Weapon->GetRefireRate();
		Fixture.WeaponStep(Rate * 1.2f);
		const int32 Before = Recorder.Shots.Num();
		Fixture.Key(EKeys::LeftMouseButton, true);
		TestEqual(TEXT("Semi fresh press spawns once"), Recorder.Shots.Num(), Before + 1);
		Character->DoStartFiring();
		Fixture.Key(EKeys::LeftMouseButton, false);
		Fixture.Key(EKeys::LeftMouseButton, true);
		TestEqual(TEXT("Semi repeated/early press cannot bypass cooldown"), Recorder.Shots.Num(), Before + 1);
		Fixture.WeaponStep(Rate * 2.2f);
		TestEqual(TEXT("Early semi press is not queued and hold does not repeat"), Recorder.Shots.Num(), Before + 1);
		const int32 Remaining = Weapon->GetBulletCount();
		for (int32 Shot = 0; Shot < Remaining; ++Shot)
		{
			Fixture.Key(EKeys::LeftMouseButton, false);
			Fixture.WeaponStep(Rate * 1.2f);
			const int32 ShotCount = Recorder.Shots.Num();
			Fixture.Key(EKeys::LeftMouseButton, true);
			TestEqual(TEXT("Semi release/repress after cooldown fires"), Recorder.Shots.Num(), ShotCount + 1);
		}
		TestEqual(TEXT("Semi consumes exactly a magazine"), Weapon->GetBulletCount(), 0);
		Fixture.Key(EKeys::LeftMouseButton, false);
		const int32 EmptyCount = Recorder.Shots.Num();
		Weapon->StartFiring();
		Fixture.WeaponStep(Rate * 1.2f);
		TestEqual(TEXT("Direct empty weapon cannot fire or auto-refill"), Recorder.Shots.Num(), EmptyCount);
		TestTrue(TEXT("Manual reload begins"), Weapon->StartReload());
		Fixture.WeaponStep(Weapon->GetReloadTime() + 0.02f);
		TestEqual(TEXT("Manual reload fills capacity"), Weapon->GetBulletCount(), Weapon->GetMagazineSize());
	}
	Fixture.Key(EKeys::LeftMouseButton, false);
	Fixture.Key(EKeys::Two, true);
	Fixture.Key(EKeys::Two, false);
	AShooterWeapon* Rifle = Character->GetEquippedWeapon();
	const float RifleRate = Rifle->GetRefireRate();
	const int32 BeforeAuto = Recorder.Shots.Num();
	Fixture.Key(EKeys::LeftMouseButton, true);
	TestEqual(TEXT("Rifle starts immediately"), Recorder.Shots.Num(), BeforeAuto + 1);
	Character->DoStartFiring();
	Fixture.WeaponStep(RifleRate * (Rifle->GetMagazineSize() + 3) + 0.05f);
	TestEqual(TEXT("Held rifle stops at magazine capacity"), Recorder.Shots.Num() - BeforeAuto, Rifle->GetMagazineSize());
	TestEqual(TEXT("Rifle remains empty"), Rifle->GetBulletCount(), 0);
	for (int32 Shot = BeforeAuto + 1; Shot < Recorder.Shots.Num(); ++Shot)
	{
		TestTrue(TEXT("Actual auto shot times respect library refire rate"),
		         Recorder.Shots[Shot].Time - Recorder.Shots[Shot - 1].Time >= RifleRate - 0.0001);
	}
	Fixture.Key(EKeys::LeftMouseButton, false);
	const int32 AfterRelease = Recorder.Shots.Num();
	Fixture.WeaponStep(RifleRate * 2.2f);
	TestEqual(TEXT("Release clears full-auto timer"), Recorder.Shots.Num(), AfterRelease);
	TestTrue(TEXT("Rifle reload begins"), Rifle->StartReload());
	Fixture.WeaponStep(Rifle->GetReloadTime() + 0.02f);

	// Early auto re-press schedules the REMAINING cooldown, never the elapsed time.
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	const int32 EarlyAuto = Recorder.Shots.Num();
	Fixture.WeaponStep(RifleRate * 0.2f);
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.WeaponStep(RifleRate * 0.4f);
	TestEqual(TEXT("Auto early re-press waits for remaining cooldown"), Recorder.Shots.Num(), EarlyAuto);
	Fixture.WeaponStep(RifleRate * 0.6f + 0.02f);
	TestTrue(TEXT("Auto timer fires after remaining cooldown"), Recorder.Shots.Num() > EarlyAuto);
	Fixture.Key(EKeys::LeftMouseButton, false);
	// Only this weapon opts out, validating the untouched template's legacy policies.
	Rifle->SetManualMagazineReload(false);
	Rifle->SetInfiniteAmmo(true);
	const int32 InfiniteBefore = Rifle->GetBulletCount();
	Fixture.WeaponStep(RifleRate * 1.2f);
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	TestEqual(TEXT("Legacy unlimited shots do not consume"), Rifle->GetBulletCount(), InfiniteBefore);
	Rifle->SetInfiniteAmmo(false);
	Fixture.WeaponStep(RifleRate * 1.2f);
	const int32 FiniteBefore = Rifle->GetBulletCount();
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	TestEqual(TEXT("Opt-out preserves template finite consumption/auto-refill"),
	          Rifle->GetBulletCount(), FiniteBefore > 1 ? FiniteBefore - 1 : Rifle->GetMagazineSize());
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.WeaponStep(RifleRate * (Rifle->GetMagazineSize() + 1));
	Fixture.Key(EKeys::LeftMouseButton, false);
	TestTrue(TEXT("Legacy finite weapons still auto-refill"), Rifle->GetBulletCount() > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsReloadGestureTest, "MyFps.Weapons.ReloadAmmo.GestureAndTimedMagazines",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsReloadGestureTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = CastChecked<AArmedFpsCharacter>(Fixture.Character);
	Fixture.RebuildInputMappings();
	FShotRecorder Recorder(Fixture.World);
	AShooterWeapon* Pistol = Character->GetEquippedWeapon();
	Fixture.Controller->SetControlRotation(FRotator(45, 0, 0));
	FMinimalViewInfo View;
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	const int32 Used = Pistol->GetBulletCount();
	TestEqual(TEXT("Real pistol shot consumes one"), Used, Pistol->GetMagazineSize() - 1);
	const float NormalReload = Pistol->GetReloadTime();
	Fixture.Key(EKeys::R, true);
	Fixture.WeaponStep(0.1f);
	TestFalse(TEXT("R Started does not reload"), Pistol->IsReloading());
	Fixture.Key(EKeys::R, false);
	TestTrue(TEXT("Short physical R release starts reload"), Pistol->IsReloading());
	const float Remaining = Pistol->GetReloadRemainingTime();
	Fixture.Key(EKeys::R, true);
	Fixture.WeaponStep(0.1f);
	Fixture.Key(EKeys::R, false);
	TestTrue(TEXT("Busy short tap never restarts timer"), Pistol->GetReloadRemainingTime() < Remaining - 0.08f);
	Fixture.WeaponStep(NormalReload - 0.2f);
	TestEqual(TEXT("No ammo before normal timer boundary"), Pistol->GetBulletCount(), Used);
	// Pressing during reload must not resume on completion or queue a shot.
	Fixture.Key(EKeys::LeftMouseButton, true);
	Pistol->StartFiring();
	Fixture.WeaponStep(0.15f);
	TestFalse(TEXT("Normal reload completes on real world timer"), Pistol->IsReloading());
	TestEqual(TEXT("Normal reload fills exact capacity"), Pistol->GetBulletCount(), Pistol->GetMagazineSize());
	TestEqual(TEXT("Busy trigger never fires automatically"), Recorder.Shots.Num(), 1);
	Character->DoStartFiring();
	TestEqual(TEXT("Completion samples held trigger"), Recorder.Shots.Num(), 1);
	Fixture.Key(EKeys::LeftMouseButton, false);
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	TestEqual(TEXT("Fresh release/repress works"), Recorder.Shots.Num(), 2);
	TestTrue(TEXT("Second normal reload begins"), Pistol->StartReload());
	Fixture.Key(EKeys::R, true);
	Fixture.WeaponStep(Character->AmmoToggleHoldTime - 0.02f);
	TestTrue(TEXT("Below threshold still normal and reloading"),
	         Pistol->GetAmmoType() == EShooterAmmoType::Normal && Pistol->IsReloading());
	Fixture.WeaponStep(0.04f);
	TestTrue(TEXT("Threshold toggles immediately and cancels reload"),
	         Pistol->GetAmmoType() == EShooterAmmoType::Explosive && !Pistol->IsReloading());
	const int32 BeforeHold = Pistol->GetBulletCount();
	Fixture.WeaponStep(Character->AmmoToggleHoldTime * 2);
	Fixture.Key(EKeys::R, false);
	TestTrue(TEXT("Long release does not reload or toggle again"),
	         Pistol->GetAmmoType() == EShooterAmmoType::Explosive && !Pistol->IsReloading());
	TestEqual(TEXT("Mode never refills magazine"), Pistol->GetBulletCount(), BeforeHold);
	TestTrue(TEXT("Explosive timed reload begins"), Pistol->StartReload());
	Fixture.WeaponStep(NormalReload + 0.05f);
	TestTrue(TEXT("Explosive reload still busy after normal duration"), Pistol->IsReloading());
	TestEqual(TEXT("Explosive clip not filled early"), Pistol->GetBulletCount(), BeforeHold);
	Fixture.WeaponStep(NormalReload - 0.1f);
	TestTrue(TEXT("Explosive waits until twice base duration"), Pistol->IsReloading());
	Fixture.WeaponStep(0.1f);
	TestEqual(TEXT("Explosive reload fills at twice duration"), Pistol->GetBulletCount(), Pistol->GetMagazineSize());
	TestFalse(TEXT("Full magazine cannot start reload"), Pistol->StartReload());
	Fixture.Key(EKeys::R, true);
	Fixture.WeaponStep(Character->AmmoToggleHoldTime + 0.02f);
	Fixture.Key(EKeys::R, false);
	TestTrue(TEXT("Full magazine long hold still toggles back exactly once"),
	         Pistol->GetAmmoType() == EShooterAmmoType::Normal && !Pistol->IsReloading());
	TestEqual(TEXT("No compounding normal reload baseline"), Pistol->GetReloadTime(), NormalReload);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsReloadLifecycleTest, "MyFps.Weapons.ReloadAmmo.CancellationAndSelection",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsReloadLifecycleTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = CastChecked<AArmedFpsCharacter>(Fixture.Character);
	Fixture.RebuildInputMappings();
	AShooterWeapon* Pistol = Character->GetEquippedWeapon();
	UInputMappingContext* Context = GetWeaponContext(Character);
	UEnhancedPlayerInput* Input = CastChecked<UEnhancedPlayerInput>(Fixture.Controller->PlayerInput);
	UEnhancedInputLocalPlayerSubsystem* Subsystem = Fixture.LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
	Fixture.Controller->SetControlRotation(FRotator(45, 0, 0));
	FMinimalViewInfo View;
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	const int32 Used = Pistol->GetBulletCount();
	auto Start = [&]()
	{
		Fixture.Key(EKeys::R, false);
		Fixture.Key(EKeys::R, true);
		Fixture.WeaponStep(0.05f);
		Fixture.Key(EKeys::R, false);
		TestTrue(TEXT("Cancellation case starts a real reload"), Pistol->IsReloading());
	};
	auto Canceled = [&](const TCHAR* Label)
	{
		Fixture.WeaponStep(Pistol->GetReloadTime() + 0.1f);
		TestFalse(Label, Pistol->IsReloading());
		TestEqual(TEXT("Canceled reload never grants background ammo"), Pistol->GetBulletCount(), Used);
	};
	Start();
	Character->SelectWeaponSlot(1);
	Canceled(TEXT("Switch cancels reload"));
	Character->SelectWeaponSlot(0);
	Start();
	Character->SetWeaponHolstered(true);
	Canceled(TEXT("Holster cancels reload"));
	Character->SetWeaponHolstered(false);
	Start();
	FCoreDelegates::ApplicationWillDeactivateDelegate.Broadcast();
	Canceled(TEXT("Focus loss cancels reload"));
	Start();
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Broadcast();
	Canceled(TEXT("Background cancels reload"));
	Start();
	Input->FlushPressedKeys();
	Canceled(TEXT("Input flush cancels even with released R"));
	Start();
	Character->DisableInput(Fixture.Controller);
	Canceled(TEXT("DisableInput cancels reload"));
	Character->EnableInput(Fixture.Controller);
	Start();
	Fixture.Controller->SetIgnoreMoveInput(true);
	Canceled(TEXT("Ignored movement cancels reload"));
	Fixture.Controller->ResetIgnoreMoveInput();
	Start();
	Fixture.RebuildInputMappings();
	Canceled(TEXT("Mapping rebuild cancels reload"));
	Start();
	FModifyContextOptions Options;
	Options.bForceImmediately = true;
	Subsystem->RemoveMappingContext(Context, Options);
	Canceled(TEXT("Mapping removal cancels reload"));
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	// Held gestures have an exact weak weapon snapshot and a fresh-release gate.
	Fixture.Key(EKeys::R, true);
	Fixture.WeaponStep(0.1f);
	Character->SelectWeaponSlot(1);
	Fixture.WeaponStep(Character->AmmoToggleHoldTime + 0.1f);
	Fixture.Key(EKeys::R, false);
	TestTrue(TEXT("Held R across switch cannot act on either weapon"),
	         Pistol->GetAmmoType() == EShooterAmmoType::Normal
	         && Character->GetEquippedWeapon()->GetAmmoType() == EShooterAmmoType::Normal
	         && !Character->GetEquippedWeapon()->IsReloading());
	Fixture.Key(EKeys::R, true);
	Fixture.WeaponStep(Character->AmmoToggleHoldTime + 0.05f);
	Fixture.Key(EKeys::R, false);
	AShooterWeapon* Rifle = Character->GetEquippedWeapon();
	TestTrue(TEXT("Fresh full rifle long hold toggles"), Rifle->GetAmmoType() == EShooterAmmoType::Explosive);
	Character->SelectWeaponSlot(0);
	TestTrue(TEXT("Pistol remembers normal and consumed clip"),
	         Pistol->GetAmmoType() == EShooterAmmoType::Normal && Pistol->GetBulletCount() == Used);
	Character->SelectWeaponSlot(1);
	TestTrue(TEXT("Rifle remembers explosive across selection"), Rifle->GetAmmoType() == EShooterAmmoType::Explosive);
	Character->SelectWeaponSlot(0);
	Fixture.Key(EKeys::R, true);
	Fixture.WeaponStep(0.1f);
	TestTrue(TEXT("Separate R Canceled binding exists"), SendCanceledEvent(Character, Context, EKeys::R));
	Fixture.WeaponStep(Character->AmmoToggleHoldTime + 0.1f);
	Fixture.Key(EKeys::R, false);
	TestTrue(TEXT("Canceled R is never a short tap or delayed toggle"),
	         !Pistol->IsReloading() && Pistol->GetAmmoType() == EShooterAmmoType::Normal);
	Fixture.Key(EKeys::R, true);
	Fixture.WeaponStep(0.1f);
	Input->FlushPressedKeys();
	Fixture.WeaponStep(Character->AmmoToggleHoldTime + 0.1f);
	Fixture.Key(EKeys::R, false);
	TestTrue(TEXT("Flush Completed cannot synthesize a reload/toggle"), !Pistol->IsReloading()
	         && Pistol->GetAmmoType() == EShooterAmmoType::Normal);
	Start();
	Fixture.Controller->UnPossess();
	Canceled(TEXT("Unpossess cancels reload"));
	Fixture.Controller->Possess(Character);
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	Start();
	Character->TakeDamage(100000, FDamageEvent(), nullptr, nullptr);
	Canceled(TEXT("Death cancels reload"));
	Fixture.Key(EKeys::R, true);
	Fixture.WeaponStep(1);
	Fixture.Key(EKeys::R, false);
	TestTrue(TEXT("Dead input never toggles"), Pistol->GetAmmoType() == EShooterAmmoType::Normal);
	Character->Destroy();
	Fixture.WeaponStep(4.1f);
	{
		FMovementWorld Teardown;
		if (!Teardown.ValidatePhysicsFixture(*this)) { return false; }
		AArmedFpsCharacter* Pawn = CastChecked<AArmedFpsCharacter>(Teardown.Character);
		Teardown.RebuildInputMappings();
		TWeakObjectPtr<AShooterWeapon> Weapon = Pawn->GetEquippedWeapon();
		Teardown.Key(EKeys::LeftMouseButton, true);
		Teardown.Key(EKeys::LeftMouseButton, false);
		TestTrue(TEXT("EndPlay case has a pending real reload"), Weapon->StartReload());
		Pawn->Destroy();
		Teardown.WeaponStep(4.1f);
		TestFalse(TEXT("EndPlay destroys weapon and clears pending reload timer"), Weapon.IsValid());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsAmmoRefireTest, "MyFps.Weapons.ReloadAmmo.ActualShotIntervals",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsAmmoRefireTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = CastChecked<AArmedFpsCharacter>(Fixture.Character);
	Fixture.RebuildInputMappings();
	FShotRecorder Recorder(Fixture.World);
	Fixture.Controller->SetControlRotation(FRotator(45, 0, 0));
	FMinimalViewInfo View;
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
	Character->SelectWeaponSlot(1);
	AShooterWeapon* Rifle = Character->GetEquippedWeapon();
	const float BaseInterval = Rifle->GetClass()->GetDefaultObject<AShooterWeapon>()->GetRefireRate();
	TestEqual(TEXT("Actual library rifle normal interval"), BaseInterval, 0.1f);
	auto PreciseStep = [&](float Seconds)
	{
		const int32 Frames = FMath::CeilToInt(Seconds * 1000);
		for (int32 Frame = 0; Frame < Frames; ++Frame) { Fixture.WeaponStep(Seconds / Frames); }
	};
	for (int32 Mode = 0; Mode < 2; ++Mode)
	{
		const float Interval = BaseInterval * (Mode ? 0.5f : 1.0f);
		const int32 Begin = Recorder.Shots.Num();
		Fixture.Key(EKeys::LeftMouseButton, true);
		PreciseStep(Interval * 3.5f);
		Fixture.Key(EKeys::LeftMouseButton, false);
		AddInfo(FString::Printf(TEXT("Rifle mode %d burst shots %d interval %.9f"), Mode, Recorder.Shots.Num() - Begin, Interval));
		TestTrue(TEXT("Actual rifle automatic burst"), Recorder.Shots.Num() >= Begin + 4);
		for (int32 Shot = Begin + 1; Shot < Recorder.Shots.Num(); ++Shot)
		{
			const double Spacing = Recorder.Shots[Shot].Time - Recorder.Shots[Shot - 1].Time;
			AddInfo(FString::Printf(TEXT("Rifle mode %d measured spacing %.9f at %.9f"), Mode, Spacing, Recorder.Shots[Shot].Time));
			TestTrue(TEXT("Measured rifle interval normal .1 / explosive .05"),
			         Spacing >= Interval - 0.0001 && Spacing <= Interval + 0.0021);
		}
		if (!Mode)
		{
			// Toggle stops active auto and gates the still-held physical trigger.
			Fixture.WeaponStep(BaseInterval);
			Fixture.Key(EKeys::LeftMouseButton, true);
			TestTrue(TEXT("Rifle toggles while firing"), Rifle->ToggleAmmoType());
			const int32 StoppedCount = Recorder.Shots.Num();
			Fixture.WeaponStep(0.15f);
			Character->DoStartFiring();
			TestEqual(TEXT("Mode toggle never inherits held auto trigger"), Recorder.Shots.Num(), StoppedCount);
			Fixture.Key(EKeys::LeftMouseButton, false);
		}
	}
	for (int32 Slot : {0, 2})
	{
		Character->SelectWeaponSlot(Slot);
		AShooterWeapon* Weapon = Character->GetEquippedWeapon();
		const float Base = Weapon->GetRefireRate();
		for (int32 Mode = 0; Mode < 2; ++Mode)
		{
			if (Mode) { Weapon->ToggleAmmoType(); }
			const float Interval = Base * (Mode ? 0.5f : 1);
			Fixture.WeaponStep(Base + 0.02f);
			const int32 Before = Recorder.Shots.Num();
			Fixture.Key(EKeys::LeftMouseButton, true);
			Fixture.Key(EKeys::LeftMouseButton, false);
			Fixture.WeaponStep(Interval * 0.4f);
			Fixture.Key(EKeys::LeftMouseButton, true);
			Fixture.WeaponStep(Interval);
			TestEqual(TEXT("Early semi re-press never queues or repeats"), Recorder.Shots.Num(), Before + 1);
			Fixture.Key(EKeys::LeftMouseButton, false);
			Fixture.Key(EKeys::LeftMouseButton, true);
			Fixture.Key(EKeys::LeftMouseButton, false);
			TestEqual(TEXT("Fresh semi after effective cooldown fires"), Recorder.Shots.Num(), Before + 2);
			TestTrue(TEXT("Measured semi respects effective interval"),
			         Recorder.Shots.Last().Time - Recorder.Shots[Before].Time >= Interval);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsAmmoDamageTest, "MyFps.Weapons.ReloadAmmo.RealImpactDamageAndSnapshot",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsAmmoDamageTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = CastChecked<AArmedFpsCharacter>(Fixture.Character);
	Fixture.RebuildInputMappings();
	FShotRecorder Recorder(Fixture.World);
	const FFloatProperty* Damage = FindFProperty<FFloatProperty>(AShooterProjectile::StaticClass(), TEXT("HitDamage"));
	const FFloatProperty* Radius = FindFProperty<FFloatProperty>(AShooterProjectile::StaticClass(), TEXT("ExplosionRadius"));
	const FBoolProperty* DamageOwner = FindFProperty<FBoolProperty>(AShooterProjectile::StaticClass(), TEXT("bDamageOwner"));
	if (!Damage || !Radius || !DamageOwner) { return false; }
	Fixture.Controller->SetControlRotation(FRotator(35, 0, 0));
	FMinimalViewInfo View;
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
	for (int32 Slot = 0; Slot < 3; ++Slot)
	{
		Character->SelectWeaponSlot(Slot);
		AShooterWeapon* Weapon = Character->GetEquippedWeapon();
		for (int32 Mode = 0; Mode < 2; ++Mode)
		{
			Fixture.WeaponStep(Weapon->GetRefireRate() + 0.02f);
			const int32 Before = Recorder.Shots.Num();
			Fixture.Key(EKeys::LeftMouseButton, true);
			Fixture.Key(EKeys::LeftMouseButton, false);
			if (!TestEqual(TEXT("Damage case uses real weapon spawn"), Recorder.Shots.Num(), Before + 1)) { return false; }
			AShooterProjectile* Projectile = Recorder.Shots.Last().Projectile.Get();
			if (!Projectile) { return false; }
			const AShooterProjectile* Defaults = Projectile->GetClass()->GetDefaultObject<AShooterProjectile>();
			const float BaseDamage = Damage->GetPropertyValue_InContainer(Defaults);
			AddInfo(FString::Printf(TEXT("Slot %d mode %d library damage %g radius %g damageOwner %d"),
				Slot, Mode, BaseDamage, Radius->GetPropertyValue_InContainer(Defaults),
				DamageOwner->GetPropertyValue_InContainer(Defaults)));
			UProjectileMovementComponent* Movement = Projectile->FindComponentByClass<UProjectileMovementComponent>();
			if (!Movement) { return false; }
			const FVector Forward = Movement->Velocity.GetSafeNormal();
			const FVector Side = FVector::CrossProduct(FVector::UpVector, Forward).GetSafeNormal();
			const FVector Impact = Projectile->GetActorLocation() + Movement->Velocity * 0.08f
				+ FVector(0, 0, 0.5f * Movement->GetGravityZ() * 0.08f * 0.08f);
			const float BlastRadius = Slot == 2 ? Radius->GetPropertyValue_InContainer(Defaults) : 150;
			TArray<AArmedFpsCharacter*> Victims;
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			for (const FVector& Location : {Impact, Impact + Side * (Slot == 2 ? BlastRadius * 0.4f : 100.0f),
			                               Impact + Side * (BlastRadius + 250)})
			{
				AArmedFpsCharacter* Victim = Fixture.World->SpawnActor<AArmedFpsCharacter>(
					Character->GetClass(), Location, FRotator::ZeroRotator, Params);
				if (!Victim) { return false; }
				Victim->SetWeaponHolstered(true);
				Victim->GetCharacterMovement()->SetComponentTickEnabled(false);
				Victims.Add(Victim);
			}
			const float Health = Victims[0]->GetCurrentHealth();
			const float OwnerHealth = Character->GetCurrentHealth();
			const FVector OwnerLocation = Character->GetActorLocation();
			if (DamageOwner->GetPropertyValue_InContainer(Defaults))
			{
				// The library grenade explicitly opts into self damage. Preserve it,
				// but keep this shot's shooter outside its larger authored blast.
				Character->SetActorLocation(OwnerLocation - Side * (BlastRadius + 1000));
			}
			else
			{
				// Put the real shooter in the alternate bullet's blast: prove the
				// owner-ignore path, not merely an undamaged out-of-range owner.
				Character->SetActorLocation(Impact - Side * 100);
			}
			if (!Mode)
			{
				TestTrue(TEXT("Toggle with normal round already in flight"), Weapon->ToggleAmmoType());
			}
			Fixture.WeaponStep(0.2f);
			const float Expected = BaseDamage * (Mode ? 2 : 1);
			TestEqual(TEXT("Real direct impact reduces health exactly once at base / double damage"),
			          Health - Victims[0]->GetCurrentHealth(), Expected);
			TestEqual(TEXT("Nearby character takes only explosion damage (normal grenade still explodes)"),
			          Health - Victims[1]->GetCurrentHealth(), Mode || Slot == 2 ? Expected : 0.0f);
			TestEqual(TEXT("Outside blast radius unchanged"), Victims[2]->GetCurrentHealth(), Health);
			TestEqual(TEXT("Owner remains undamaged"), Character->GetCurrentHealth(), OwnerHealth);
			TestEqual(TEXT("Shared projectile CDO damage never mutated"), Damage->GetPropertyValue_InContainer(Defaults), BaseDamage);
			if (Slot == 2)
			{
				TestEqual(TEXT("Alternate grenade preserves library explosion radius"),
				          Radius->GetPropertyValue_InContainer(Projectile), BlastRadius);
			}
			for (AArmedFpsCharacter* Victim : Victims) { Victim->Destroy(); }
			if (IsValid(Projectile)) { Projectile->Destroy(); }
			Character->SetActorLocation(OwnerLocation);
			Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsAnimatedHandWeaponTest, "MyFps.Weapons.AnimatedHandAttachment",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsAnimatedHandWeaponTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Actual saved Quantum player is armed"), Character)) { return false; }
	USkeletalMeshComponent* Body = Character->GetMesh();
	USkeletalMeshComponent* Follower = Character->GetFirstPersonMesh();
	UCameraComponent* Camera = Character->GetFirstPersonCameraComponent();
	UQuantumLocomotionAnimInstance* Anim = Cast<UQuantumLocomotionAnimInstance>(Body->GetAnimInstance());
	if (!TestNotNull(TEXT("Actual Quantum animation evaluator"), Anim)
		|| !TestTrue(TEXT("Quantum meshes provide the authored Weapon socket"),
		             Body->DoesSocketExist(TEXT("Weapon")) && Follower->DoesSocketExist(TEXT("Weapon")))
		|| !TestEqual(TEXT("Three saved slot presentations"), Character->WeaponSlotPresentation.Num(), 3))
	{
		return false;
	}
	const FTransform BodyRelative = Body->GetRelativeTransform();
	const FVector CameraRelativeLocation = Camera->GetRelativeLocation();
	Fixture.RebuildInputMappings();
	Fixture.TickQuantumPose(1.0f / 120);
	FShotRecorder Recorder(Fixture.World);
	const FKey Keys[] = {EKeys::One, EKeys::Two, EKeys::Three};
	for (int32 Slot = 0; Slot < 3; ++Slot)
	{
		Fixture.Key(Keys[Slot], true);
		Fixture.Key(Keys[Slot], false);
		AShooterWeapon* Weapon = Character->GetEquippedWeapon();
		if (!TestNotNull(TEXT("Number key equips a real library gun"), Weapon)
			|| !TestEqual(TEXT("Number key keeps fixed slot order"), Character->GetCurrentWeaponSlot(), Slot))
		{
			return false;
		}
		USkeletalMeshComponent* Gun = Weapon->GetFirstPersonMesh();
		FArmedWeaponPresentation& Presentation = Character->WeaponSlotPresentation[Slot];
		TestTrue(TEXT("New hand offset defaults to identity despite saved camera offsets"),
		         Presentation.FirstPersonHandTransform.Equals(FTransform::Identity, 0.001f));

		auto CheckGrip = [this, Body, Follower, Weapon, Gun, &Presentation]()
		{
			TestTrue(TEXT("FP gun stays on follower Weapon socket, never camera"),
			         Gun->GetAttachParent() == Follower && Gun->GetAttachSocketName() == TEXT("Weapon"));
			const FTransform Hand = Follower->GetSocketTransform(TEXT("Weapon"));
			TestTrue(TEXT("Follower hand reads the current evaluated body pose"),
			         Hand.Equals(Body->GetSocketTransform(TEXT("Weapon")), 0.02f));
			TestTrue(TEXT("Actual gun world transform follows evaluated hand plus socket-space adjustment"),
			         Gun->GetComponentTransform().Equals(Presentation.FirstPersonHandTransform * Hand, 0.02f));
			TestTrue(TEXT("Gun's hand-relative transform is constant"),
			         Gun->GetRelativeTransform().Equals(Presentation.FirstPersonHandTransform, 0.001f));
			TestTrue(TEXT("TP hand_r plus grip offset matches the authored Weapon socket"),
			         Weapon->GetThirdPersonMesh()->GetComponentTransform().Equals(
				         Body->GetSocketTransform(TEXT("Weapon")), 0.02f));
		};
		CheckGrip();

		// Old Blueprint camera offsets must never become socket-space offsets.
		const FTransform LegacyOffset = Presentation.FirstPersonCameraTransform;
		Presentation.FirstPersonCameraTransform = FTransform(FRotator(60, 120, 30), FVector(900, -800, 700));
		Character->AttachWeaponMeshes(Weapon);
		Weapon->ActivateWeapon(TEXT("Player"));
		CheckGrip();
		Presentation.FirstPersonCameraTransform = LegacyOffset;
		// Exercise the new, deliberately separate per-slot fine-tuning contract.
		Presentation.FirstPersonHandTransform = FTransform(FRotator(2, 3, 1), FVector(1, -2, 0.5f));
		Character->AttachWeaponMeshes(Weapon);
		Weapon->ActivateWeapon(TEXT("Player"));
		CheckGrip();
		Presentation.FirstPersonHandTransform = FTransform::Identity;
		Character->AttachWeaponMeshes(Weapon);
		Weapon->ActivateWeapon(TEXT("Player"));

		for (bool bWalking : {true, false})
		{
			Character->SetWalking(bWalking);
			Fixture.QuantumStep(0.5f, true);
			TestTrue(TEXT("Real movement selects the imported walk/run animation"),
			         Anim->GetAnimationAsset() == (bWalking ? Anim->WalkAnimation : Anim->RunAnimation));
			const FTransform InitialHand = Follower->GetSocketTransform(TEXT("Weapon"), RTS_Component);
			const FTransform InitialGun = Gun->GetComponentTransform().GetRelativeTransform(
				Follower->GetComponentTransform());
			const FTransform InitialCameraGun = Gun->GetComponentTransform().GetRelativeTransform(
				Camera->GetComponentTransform());
			bool bHandMoved = false;
			bool bGunMoved = false;
			bool bGunMovedRelativeToCamera = false;
			for (int32 Sample = 0; Sample < 4; ++Sample)
			{
				Fixture.QuantumStep(0.06f, true);
				CheckGrip(); // Do not manually refresh the gun: catch stale child/socket transforms.
				bHandMoved |= !InitialHand.Equals(Follower->GetSocketTransform(TEXT("Weapon"), RTS_Component), 0.01f);
				bGunMoved |= !InitialGun.Equals(
					Gun->GetComponentTransform().GetRelativeTransform(Follower->GetComponentTransform()), 0.01f);
				bGunMovedRelativeToCamera |= !InitialCameraGun.Equals(
					Gun->GetComponentTransform().GetRelativeTransform(Camera->GetComponentTransform()), 0.01f);
			}
			TestTrue(
				TEXT("Evaluated imported animation actually moves the hand, excluding capsule translation"),
				bHandMoved);
			TestTrue(TEXT("Actual gun follows that animated motion, excluding capsule translation"), bGunMoved);
			TestTrue(TEXT("Gun is not a static camera-space overlay"), bGunMovedRelativeToCamera);
		}
		Fixture.QuantumStep(0.3f);
		FMinimalViewInfo View;
		Camera->GetCameraView(0, View);
		const FTransform GunBeforeLook = Gun->GetComponentTransform();
		const FTransform HandBeforeLook = Follower->GetSocketTransform(TEXT("Weapon"));
		const FVector CameraForwardBeforeLook = Camera->GetForwardVector();
		const FRotator OriginalControlRotation = Fixture.Controller->GetControlRotation();
		Fixture.Controller->SetControlRotation(FRotator(45, OriginalControlRotation.Yaw, 0));
		Camera->GetCameraView(0, View); // Camera-only look, with no animation/capsule update.
		TestTrue(TEXT("Control pitch actually changes the view"),
		         !CameraForwardBeforeLook.Equals(Camera->GetForwardVector(), 0.01f));
		TestTrue(TEXT("Camera-only pitch cannot carry the gun independently of the animated hand"),
		         GunBeforeLook.Equals(Gun->GetComponentTransform(), 0.001f)
		         && HandBeforeLook.Equals(Follower->GetSocketTransform(TEXT("Weapon")), 0.001f));
		const FVector Target = Character->GetWeaponTargetLocation();
		const int32 Before = Recorder.Shots.Num();
		Fixture.Key(EKeys::LeftMouseButton, true);
		Fixture.Key(EKeys::LeftMouseButton, false);
		if (!TestEqual(
			TEXT("Each hand-attached gun still fires an actual library projectile"), Recorder.Shots.Num(), Before + 1))
		{
			return false;
		}
		const FTransform Shot = Recorder.Shots[Before].SpawnTransform;
		TestTrue(TEXT("Projectile aims at camera/crosshair target, not the animated barrel direction"),
		         FVector::DotProduct(Shot.GetRotation().GetForwardVector(),
		                             (Target - Shot.GetLocation()).GetSafeNormal()) > 0.98f);
		Fixture.Controller->SetControlRotation(OriginalControlRotation);
		Camera->GetCameraView(0, View);
		for (int32 OtherSlot = 0; OtherSlot < 3; ++OtherSlot)
		{
			const AShooterWeapon* Other = Character->GetWeaponInSlot(OtherSlot);
			if (!Other) { return false; }
			TestTrue(TEXT("Switch/reactivation preserves owner-only FP and owner-hidden TP"),
			         Other->GetOwner() == Character && Other->GetFirstPersonMesh()->bOnlyOwnerSee
			         && !Other->GetFirstPersonMesh()->bOwnerNoSee && Other->GetThirdPersonMesh()->bOwnerNoSee
			         && Other->GetFirstPersonMesh()->FirstPersonPrimitiveType ==
			         EFirstPersonPrimitiveType::FirstPerson);
			TestEqual(TEXT("Only selected hand gun is visible after reactivation"),
			          Other->GetFirstPersonMesh()->IsVisible() && !Other->GetFirstPersonMesh()->bHiddenInGame,
			          OtherSlot == Slot);
		}
	}
	TestTrue(TEXT("Hand attachments preserve Quantum animation and follower ownership"),
	         Body->GetAnimClass() == UQuantumLocomotionAnimInstance::StaticClass()
	         && Follower->LeaderPoseComponent.Get() == Body && !Follower->GetAnimClass());
	TestTrue(TEXT("Hand attachments do not alter user body or camera mount"),
	         Body->GetRelativeTransform().Equals(BodyRelative, 0.001f)
	         && Camera->GetAttachParent() == Follower && Camera->GetAttachSocketName() == TEXT("head")
	         && Camera->GetRelativeLocation().Equals(CameraRelativeLocation, 0.001f));
	// A bad socket is an explicit error, never a camera/origin fallback; normal
	// activation must not undo the failure's hidden visual on a later switch.
	const FNameProperty* SocketProperty = FindFProperty<FNameProperty>(AShooterCharacter::StaticClass(),
	                                                                   TEXT("FirstPersonWeaponSocket"));
	if (!TestNotNull(TEXT("Inherited socket setting remains available"), SocketProperty)) { return false; }
	const FName OriginalSocket = SocketProperty->GetPropertyValue_InContainer(Character);
	AShooterWeapon* Launcher = Character->GetEquippedWeapon();
	SocketProperty->SetPropertyValue_InContainer(Character, FName(TEXT("MissingQuantumWeaponSocket")));
	AddExpectedError(
		TEXT("first-person weapon socket MissingQuantumWeaponSocket"), EAutomationExpectedErrorFlags::Contains, 1);
	Character->AttachWeaponMeshes(Launcher);
	Character->SelectWeaponSlot(0);
	Character->SelectWeaponSlot(2);
	TestTrue(TEXT("Missing socket stays hidden through reactivation without a camera fallback"),
	         !Launcher->GetFirstPersonMesh()->IsVisible() && Launcher->GetFirstPersonMesh()->bHiddenInGame
	         && Launcher->GetFirstPersonMesh()->GetAttachParent() == Follower);
	SocketProperty->SetPropertyValue_InContainer(Character, OriginalSocket);
	Character->AttachWeaponMeshes(Launcher);
	Launcher->ActivateWeapon(TEXT("Player"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsHoldAimPoseTest, "MyFps.Weapons.HoldAimEvaluatedPose",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsHoldAimPoseTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Saved armed Quantum BP"), Character)) { return false; }
	USkeletalMeshComponent* Body = Character->GetMesh();
	USkeletalMeshComponent* Follower = Character->GetFirstPersonMesh();
	UCameraComponent* Camera = Character->GetFirstPersonCameraComponent();
	UQuantumLocomotionAnimInstance* Anim = Cast<UQuantumLocomotionAnimInstance>(Body->GetAnimInstance());
	if (!TestNotNull(TEXT("Real Quantum pose evaluator"), Anim)) { return false; }
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	Fixture.RebuildInputMappings();
	Fixture.Controller->SetControlRotation(FRotator::ZeroRotator);
	FMinimalViewInfo View;
	Camera->GetCameraView(0, View);
	Fixture.QuantumStep(0.1f);
	const FVector CapsuleLocation = Character->GetActorLocation();
	const FTransform BodyRelative = Body->GetRelativeTransform();
	const FVector CameraRelative = Camera->GetRelativeLocation();
	Anim->SetPosition(0, false);
	Fixture.TickQuantumPose(0);
	const FTransform BaseHand = Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component);
	const TArray<FTransform> BaseBones = Body->GetBoneSpaceTransforms();
	const FVector BaseGun = Character->GetEquippedWeapon()->GetFirstPersonMesh()->GetComponentLocation();
	Fixture.Key(EKeys::RightMouseButton, true);
	TestTrue(TEXT("Real RMB Started requests hold aim"), Character->IsAiming());
	Fixture.TickQuantumPose(1.0f / 120);
	const FVector FirstGun = Character->GetEquippedWeapon()->GetFirstPersonMesh()->GetComponentLocation();
	Fixture.QuantumStep(0.75f);
	Anim->SetPosition(0, false);
	Fixture.TickQuantumPose(0);
	const FVector RaisedGun = Character->GetEquippedWeapon()->GetFirstPersonMesh()->GetComponentLocation();
	AddInfo(FString::Printf(TEXT("Aim pose: base gun %s, first %s, raised %s; hand rise %.2f cm"),
	                        *BaseGun.ToString(), *FirstGun.ToString(), *RaisedGun.ToString(),
	                        Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation().Z - BaseHand.
	                        GetLocation().Z));
	TestTrue(TEXT("Actual hand rises meaningfully, not just weapon-relative trickery"),
	         Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation().Z > BaseHand.GetLocation().Z +
	         25);
	TestTrue(TEXT("Actual gun rises toward the view"), RaisedGun.Z > BaseGun.Z + 25);
	TestTrue(TEXT("First evaluated step moves smoothly, not instantly to the final target"),
	         FVector::Dist(BaseGun, FirstGun) > 0.1 && FVector::Dist(BaseGun, FirstGun) < FVector::Dist(
		         BaseGun, RaisedGun) * 0.5);
	const TArray<FTransform>& AimBones = Body->GetBoneSpaceTransforms();
	bool bOnlyArmChanged = AimBones.Num() == BaseBones.Num();
	for (int32 Index = 0; Index < BaseBones.Num() && bOnlyArmChanged; ++Index)
	{
		const FName Bone = Body->GetBoneName(Index);
		if (Bone != TEXT("upperarm_r") && Bone != TEXT("lowerarm_r") && Bone != TEXT("hand_r"))
		{
			bOnlyArmChanged &= BaseBones[Index].Equals(AimBones[Index], 0.001f);
		}
	}
	TestTrue(
		TEXT("At identical animation phase only the three arm bones change (no head/root/pelvis/leg changes)"),
		bOnlyArmChanged);
	TestTrue(TEXT("Standing hold adds no capsule motion or velocity"),
	         Character->GetActorLocation().Equals(CapsuleLocation, 0.01f) && Movement->Velocity.IsNearlyZero(0.01f));

	FShotRecorder Recorder(Fixture.World);
	const FKey Keys[] = {EKeys::One, EKeys::Two, EKeys::Three};
	auto CheckAim = [this, Character, Follower, Camera, &Fixture]()
	{
		AShooterWeapon* Weapon = Character->GetEquippedWeapon();
		USkeletalMeshComponent* Gun = Weapon->GetFirstPersonMesh();
		const FArmedWeaponPresentation& Presentation = Character->WeaponSlotPresentation[Character->
			GetCurrentWeaponSlot()];
		const FTransform ViewTransform(Fixture.Controller->GetControlRotation(), Camera->GetComponentLocation());
		const FVector CameraGun = Gun->GetComponentTransform().GetRelativeTransform(ViewTransform).GetLocation();
		const double Alignment = FVector::DotProduct(Gun->GetComponentQuat().GetAxisY(),
		                                             ViewTransform.GetRotation().GetForwardVector());
		AddInfo(FString::Printf(TEXT("Slot %d pitch %.0f: gun in view %s, barrel alignment %.4f"),
		                        Character->GetCurrentWeaponSlot(), Fixture.Controller->GetControlRotation().Pitch,
		                        *CameraGun.ToString(), Alignment));
		TestTrue(TEXT("Held arm keeps gun forward, right and below view"),
		         CameraGun.X > 15 && CameraGun.X < 55 && CameraGun.Y > -2 && CameraGun.Y < 20 && CameraGun.Z > -30 &&
		         CameraGun.Z < -10);
		TestTrue(TEXT("Actual +Y barrel aligns with view including control pitch"), Alignment > 0.97);
		TestTrue(TEXT("Grip remains on evaluated follower Weapon socket with unchanged fine adjustment"),
		         Gun->GetAttachParent() == Follower && Gun->GetAttachSocketName() == TEXT("Weapon")
		         && Gun->GetRelativeTransform().Equals(Presentation.FirstPersonHandTransform, 0.001f)
		         && Gun->GetComponentTransform().Equals(
			         Presentation.FirstPersonHandTransform * Follower->GetSocketTransform(TEXT("Weapon")), 0.02f));
	};
	for (int32 Slot = 0; Slot < 3; ++Slot)
	{
		Fixture.Key(Keys[Slot], true);
		Fixture.Key(Keys[Slot], false);
		TestEqual(TEXT("Number key selects requested gun while holding RMB"), Character->GetCurrentWeaponSlot(), Slot);
		TestTrue(TEXT("Switch preserves aim without another RMB press"), Character->IsAiming());
		// Nonidentity grip must also invert correctly; this is not a hardcoded hand rotation.
		FArmedWeaponPresentation& Presentation = Character->WeaponSlotPresentation[Slot];
		Presentation.FirstPersonHandTransform = FTransform(FRotator(2, 3, 1), FVector(1, -2, 0.5f));
		Character->AttachWeaponMeshes(Character->GetEquippedWeapon());
		for (float Pitch : {0.0f, 35.0f, -35.0f})
		{
			Fixture.Controller->SetControlRotation(FRotator(Pitch, 0, 0));
			Camera->GetCameraView(0, View);
			Fixture.QuantumStep(0.12f);
			CheckAim();
		}
		const FVector Target = Character->GetWeaponTargetLocation();
		const int32 BeforeShot = Recorder.Shots.Num();
		const FVector BeforeShotLocation = Character->GetActorLocation();
		Fixture.Key(EKeys::LeftMouseButton, true);
		Fixture.Key(EKeys::LeftMouseButton, false);
		if (!TestEqual(
			TEXT("Aimed library weapon fires one real projectile on press"), Recorder.Shots.Num(), BeforeShot + 1))
		{
			return false;
		}
		const FTransform Shot = Recorder.Shots.Last().SpawnTransform;
		TestTrue(TEXT("Aimed projectile retains camera-target firing path"),
		         FVector::DotProduct(Shot.GetRotation().GetForwardVector(),
		                             (Target - Shot.GetLocation()).GetSafeNormal()) > 0.98);
		Fixture.WeaponStep(0.04f); // Exercise real projectile/owner collision, not just its spawn callback.
		TestTrue(TEXT("Actually simulated aimed shot adds no capsule displacement or velocity"),
		         Character->GetActorLocation().Equals(BeforeShotLocation, 0.02f) && Movement->Velocity.
		         IsNearlyZero(0.02f));
		// The remaining isolated animation steps do not advance projectile movement.
		// Remove this observed shot so it cannot obstruct the next weapon's spawn sweep.
		if (AShooterProjectile* Projectile = Recorder.Shots.Last().Projectile.Get()) { Projectile->Destroy(); }
		Presentation.FirstPersonHandTransform = FTransform::Identity;
		Character->AttachWeaponMeshes(Character->GetEquippedWeapon());
	}
	Fixture.Controller->SetControlRotation(FRotator::ZeroRotator);
	Camera->GetCameraView(0, View);
	Character->SetWalking(true);
	Fixture.QuantumStep(0.8f, true);
	TestTrue(TEXT("Aiming does not replace walk animation"), Anim->GetAnimationAsset() == Anim->WalkAnimation);
	const FTransform Foot = Body->GetSocketTransform(TEXT("foot_l"), RTS_Component);
	const float WalkTime = Anim->GetCurrentTime();
	Fixture.QuantumStep(0.1f, true);
	TestTrue(TEXT("Underlying locomotion time and evaluated foot keep moving"),
	         Anim->GetCurrentTime() != WalkTime && !Foot.Equals(Body->GetSocketTransform(TEXT("foot_l"), RTS_Component),
	                                                            0.01f));
	CheckAim();
	Fixture.QuantumStep(0.4f);
	Character->SetCrouchHeld(true);
	Fixture.QuantumStep(0.2f);
	CheckAim();
	Character->ToggleProne();
	Fixture.QuantumStep(0.2f);
	CheckAim();
	Character->ToggleProne();
	Character->SetCrouchHeld(false);
	Fixture.QuantumStep(0.2f);
	Fixture.Jump(true);
	Fixture.QuantumStep(0.1f);
	TestTrue(
		TEXT("Aim allows native jump and jump locomotion"),
		Movement->IsFalling() && Anim->GetAnimationAsset() == Anim->JumpAnimation);
	CheckAim();
	Fixture.Jump(false);
	Fixture.QuantumStep(1.5f);
	Fixture.Key(EKeys::RightMouseButton, false);
	TestFalse(TEXT("Real RMB Completed releases aim"), Character->IsAiming());
	Fixture.TickQuantumPose(1.0f / 120);
	TestTrue(TEXT("First release evaluation does not snap back to hip pose"),
	         FVector::Dist(Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation(),
	                       BaseHand.GetLocation()) > 20);
	Fixture.QuantumStep(0.9f);
	Anim->SetPosition(0, false);
	Fixture.TickQuantumPose(0);
	TestTrue(TEXT("Released hand converges to original animation pose at identical phase"),
	         Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component).Equals(BaseHand, 0.03f));
	TestTrue(TEXT("Camera/head mounting and body offsets are untouched"),
	         Body->GetRelativeTransform().Equals(BodyRelative, 0.001f)
	         && Camera->GetRelativeLocation().Equals(CameraRelative, 0.001f)
	         && Camera->GetAttachParent() == Follower && Camera->GetAttachSocketName() == TEXT("head"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsWristComputerPoseTest, "MyFps.WristComputer.TabAndEvaluatedPose",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsWristComputerPoseTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Saved armed Quantum BP"), Character)) { return false; }
	USkeletalMeshComponent* Body = Character->GetMesh();
	USkeletalMeshComponent* Follower = Character->GetFirstPersonMesh();
	UQuantumLocomotionAnimInstance* Anim = Cast<UQuantumLocomotionAnimInstance>(Body->GetAnimInstance());
	if (!TestNotNull(TEXT("Real Quantum pose evaluator"), Anim)) { return false; }
	Fixture.RebuildInputMappings();
	Fixture.Controller->SetControlRotation(FRotator::ZeroRotator);
	FMinimalViewInfo View;
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
	Fixture.QuantumStep(0.1f);
	auto SampleAtIdleStart = [&Fixture, Anim, Follower](FName Bone)
	{
		Anim->SetPosition(0, false);
		Fixture.TickQuantumPose(0);
		return Follower->GetSocketTransform(Bone, RTS_Component);
	};
	const FTransform LeftBase = SampleAtIdleStart(TEXT("lowerarm_l"));
	const FTransform RightBase = SampleAtIdleStart(TEXT("hand_r"));
	TestFalse(TEXT("Wrist display starts lowered"), Character->IsWristComputerRaised());
	UWidgetComponent* Wrist = Character->GetWristComputerComponent();
	if (!TestNotNull(TEXT("Wrist computer component exists on the saved pawn"), Wrist)) { return false; }
	TestTrue(TEXT("Display starts hidden and is attached to the actual left forearm"),
	         !Wrist->IsVisible() && Wrist->GetAttachParent() == Follower
	         && Wrist->GetAttachSocketName() == TEXT("lowerarm_l"));
	Fixture.Key(EKeys::Tab, true);
	TestTrue(TEXT("A real Tab press raises the display"), Character->IsWristComputerRaised());
	TestTrue(TEXT("Shown wrist is a non-colliding translucent world display"),
	         Wrist->IsVisible() && Wrist->GetWidgetSpace() == EWidgetSpace::World
	         && Wrist->GetBlendMode() == EWidgetBlendMode::Transparent
	         && Wrist->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
	Fixture.InputStep(0.25f);
	Fixture.QuantumStep(0.75f);
	const FTransform LeftRaised = SampleAtIdleStart(TEXT("lowerarm_l"));
	TestTrue(TEXT("The evaluated left forearm moves upward with the display"),
	         LeftRaised.GetLocation().Z > LeftBase.GetLocation().Z + 10.0 && !LeftRaised.Equals(LeftBase, 1.0f));
	TestTrue(TEXT("Holding Tab does not retoggle the display"), Character->IsWristComputerRaised());
	TestTrue(TEXT("The right-hand animation is unchanged by Tab"),
	         SampleAtIdleStart(TEXT("hand_r")).Equals(RightBase, 0.03f));
	Fixture.Key(EKeys::Tab, false);
	TestTrue(TEXT("Releasing Tab leaves the display raised"), Character->IsWristComputerRaised());
	Fixture.Key(EKeys::RightMouseButton, true);
	Fixture.QuantumStep(0.75f);
	TestTrue(TEXT("Aiming and the raised wrist both survive evaluation"),
	         Character->IsAiming() && Character->IsWristComputerRaised()
	         && SampleAtIdleStart(TEXT("hand_r")).GetLocation().Z > RightBase.GetLocation().Z + 25.0
	         && SampleAtIdleStart(TEXT("lowerarm_l")).GetLocation().Z > LeftBase.GetLocation().Z + 10.0);
	Fixture.Key(EKeys::Two, true);
	Fixture.Key(EKeys::Two, false);
	TestTrue(TEXT("Selecting another weapon does not dismiss the display"),
	         Character->IsWristComputerRaised() && Character->GetCurrentWeaponSlot() == 1);
	Fixture.Key(EKeys::RightMouseButton, false);
	Fixture.Key(EKeys::Tab, true);
	Fixture.Key(EKeys::Tab, false);
	Fixture.QuantumStep(1.0f);
	TestFalse(TEXT("The next Tab press lowers the display"), Character->IsWristComputerRaised());
	TestTrue(TEXT("Lowering restores the ordinary forearm pose at the same animation phase"),
	         SampleAtIdleStart(TEXT("lowerarm_l")).Equals(LeftBase, 0.03f));
	Fixture.Key(EKeys::Tab, true);
	Fixture.Key(EKeys::Tab, false);
	Character->DisableInput(Fixture.Controller);
	TestFalse(TEXT("Disabling pawn input dismisses the wrist display"), Character->IsWristComputerRaised() || Wrist->IsVisible());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsHoldAimLifecycleTest, "MyFps.Weapons.HoldAimInputLifecycle",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsHoldAimLifecycleTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Saved armed Quantum player"), Character)) { return false; }
	UQuantumLocomotionAnimInstance* Anim = Cast<
		UQuantumLocomotionAnimInstance>(Character->GetMesh()->GetAnimInstance());
	if (!TestNotNull(TEXT("Quantum evaluator"), Anim)) { return false; }
	Fixture.RebuildInputMappings();
	UInputMappingContext* Context = GetWeaponContext(Character);
	UEnhancedInputLocalPlayerSubsystem* Subsystem = Fixture.LocalPlayer->GetSubsystem<
		UEnhancedInputLocalPlayerSubsystem>();
	UEnhancedPlayerInput* PlayerInput = Cast<UEnhancedPlayerInput>(Fixture.Controller->PlayerInput);
	if (!Context || !Subsystem || !PlayerInput) { return false; }
	Fixture.TickQuantumPose(0);
	Anim->SetPosition(0, false);
	Fixture.TickQuantumPose(0);
	const FTransform BaseHand = Character->GetFirstPersonMesh()->GetSocketTransform(TEXT("hand_r"), RTS_Component);
	auto Start = [&]()
	{
		Fixture.Key(EKeys::RightMouseButton, false);
		Fixture.Key(EKeys::RightMouseButton, true);
		Fixture.QuantumStep(0.7f);
		TestTrue(TEXT("Fresh physical RMB press aims"), Character->IsAiming());
		TestTrue(TEXT("Fresh press really raises evaluated hand"),
		         Character->GetFirstPersonMesh()->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation().Z >
		         BaseHand.GetLocation().Z + 25);
	};
	auto Released = [&]()
	{
		Fixture.InputStep(1.0f / 120);
		TestFalse(TEXT("Lifecycle cancellation clears requested aim"), Character->IsAiming());
		Fixture.QuantumStep(0.9f);
		Anim->SetPosition(0, false);
		Fixture.TickQuantumPose(0);
		TestTrue(TEXT("Lifecycle cancellation blends actual arm back to animation"),
		         Character->GetFirstPersonMesh()->GetSocketTransform(TEXT("hand_r"), RTS_Component).Equals(
			         BaseHand, 0.03f));
	};
	Start();
	TestTrue(TEXT("Aim has explicit Canceled binding"), SendCanceledEvent(Character, Context, EKeys::RightMouseButton));
	Released();
	Start();
	PlayerInput->FlushPressedKeys();
	Released();
	Start();
	FCoreDelegates::ApplicationWillDeactivateDelegate.Broadcast();
	Released();
	Start();
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Broadcast();
	Released();
	Start();
	Character->DisableInput(Fixture.Controller);
	Released();
	Character->EnableInput(Fixture.Controller);
	Start();
	Fixture.Controller->SetIgnoreMoveInput(true);
	Released();
	Fixture.Controller->ResetIgnoreMoveInput();
	Start();
	Fixture.RebuildInputMappings();
	Released();
	Start();
	FModifyContextOptions Options;
	Options.bForceImmediately = true;
	Subsystem->RemoveMappingContext(Context, Options);
	Released();
	Fixture.Key(EKeys::RightMouseButton, false);
	const int32 BindingCount = CastChecked<UEnhancedInputComponent>(Character->InputComponent)->GetActionEventBindings()
		.Num();
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	TestEqual(TEXT("Aim restart does not duplicate bindings"),
	          CastChecked<UEnhancedInputComponent>(Character->InputComponent)->GetActionEventBindings().Num(),
	          BindingCount);
	Start();
	Fixture.Controller->UnPossess();
	Released();
	Fixture.Controller->Possess(Character);
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	Start();
	Character->TakeDamage(100000.0f, FDamageEvent(), nullptr, nullptr);
	TestTrue(TEXT("Death still uses inherited path"), Character->IsDead());
	TestFalse(TEXT("Death clears aim request"), Character->IsAiming());
	Released();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsWeaponInputLifecycleTest, "MyFps.Weapons.InputLifecycleAndCleanup",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsWeaponInputLifecycleTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Reparented default armed BP"), Character)) { return false; }
	FShotRecorder Recorder(Fixture.World);
	Fixture.RebuildInputMappings();
	UInputMappingContext* Context = GetWeaponContext(Character);
	UEnhancedInputLocalPlayerSubsystem* Subsystem = Fixture.LocalPlayer->GetSubsystem<
		UEnhancedInputLocalPlayerSubsystem>();
	UEnhancedPlayerInput* PlayerInput = Cast<UEnhancedPlayerInput>(Fixture.Controller->PlayerInput);
	if (!TestNotNull(TEXT("Runtime weapon context"), Context) || !PlayerInput || !Subsystem) { return false; }
	TestEqual(TEXT("Fire, aim, holster, reload/ammo, wrist computer and three selections"), Context->GetMappings().Num(), 8);
	Character->SelectWeaponSlot(1);
	AShooterWeapon* Rifle = Character->GetEquippedWeapon();
	if (!TestNotNull(TEXT("Rifle available"), Rifle)) { return false; }
	const float Rate = Rifle->GetRefireRate();
	auto Start = [&]()
	{
		Fixture.Key(EKeys::LeftMouseButton, false);
		Fixture.WeaponStep(Rate * 1.2f);
		const int32 Before = Recorder.Shots.Num();
		Fixture.Key(EKeys::LeftMouseButton, true);
		TestEqual(TEXT("Fresh lifecycle press actually fires"), Recorder.Shots.Num(), Before + 1);
	};
	auto Stopped = [&](const TCHAR* Label)
	{
		const int32 Count = Recorder.Shots.Num();
		Fixture.WeaponStep(Rate * 2.2f);
		TestEqual(Label, Recorder.Shots.Num(), Count);
		TestFalse(TEXT("Rifle firing flag cleared"), Rifle->IsFiring());
	};
	Start();
	Fixture.Key(EKeys::Three, true);
	Fixture.Key(EKeys::Three, false);
	TestEqual(TEXT("Switch while held selects launcher"), Character->GetCurrentWeaponSlot(), 2);
	Stopped(TEXT("Switch clears old timer; new gun does not inherit held trigger"));
	Character->SelectWeaponSlot(1);
	Stopped(TEXT("Switching back while held does not resume rifle"));
	Start();
	TestTrue(TEXT("Canceled firing binding exists"), SendCanceledEvent(Character, Context, EKeys::LeftMouseButton));
	Stopped(TEXT("Canceled stops auto"));
	Start();
	PlayerInput->FlushPressedKeys();
	Stopped(TEXT("Input flush stops auto without relying on Completed"));
	Start();
	FCoreDelegates::ApplicationWillDeactivateDelegate.Broadcast();
	Stopped(TEXT("Application deactivation stops auto"));
	Start();
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Broadcast();
	Stopped(TEXT("Application background stops auto"));
	Start();
	Fixture.Controller->SetIgnoreMoveInput(true);
	Stopped(TEXT("Ignored movement stops firing"));
	Fixture.Controller->ResetIgnoreMoveInput();
	Start();
	Character->DisableInput(Fixture.Controller);
	Stopped(TEXT("DisableInput stops firing"));
	Character->EnableInput(Fixture.Controller);
	Start();
	Fixture.RebuildInputMappings();
	Stopped(TEXT("Control mapping rebuild stops firing"));
	Start();
	FModifyContextOptions Options;
	Options.bForceImmediately = true;
	Subsystem->RemoveMappingContext(Context, Options);
	TestFalse(TEXT("Mapping removal immediately stops weapon"), Rifle->IsFiring());
	Stopped(TEXT("Removed context leaves no auto timer"));
	UInputMappingContext* DefaultContext = LoadObject<UInputMappingContext>(
		nullptr, TEXT("/Game/Input/IMC_Default.IMC_Default"));
	TestTrue(TEXT("Weapon removal preserves movement IMC"), Subsystem->HasMappingContext(DefaultContext));
	Fixture.Key(EKeys::LeftMouseButton, false);
	const UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(Character->InputComponent);
	if (!Input) { return false; }
	const int32 BindingCount = Input->GetActionEventBindings().Num();
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	Input = Cast<UEnhancedInputComponent>(Character->InputComponent);
	if (!Input) { return false; }
	TestEqual(TEXT("Restarts do not duplicate input bindings"), Input->GetActionEventBindings().Num(), BindingCount);
	TestEqual(TEXT("Restarts do not respawn weapons"), Character->GetOwnedWeaponCount(), 3);
	Start();
	Fixture.Controller->UnPossess();
	TestFalse(TEXT("Unpossess removes only owned shooting context"), Subsystem->HasMappingContext(Context));
	Stopped(TEXT("Unpossess stops auto timer"));
	Fixture.Controller->Possess(Character);
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	Start();
	Character->TakeDamage(100000.0f, FDamageEvent(), nullptr, nullptr);
	TestTrue(TEXT("Inherited death path remains active"), Character->IsDead());
	Stopped(TEXT("Death deactivation/DisableInput clears firing timer"));
	TArray<TWeakObjectPtr<AShooterWeapon>> Weapons;
	for (int32 Slot = 0; Slot < 3; ++Slot) { Weapons.Add(Character->GetWeaponInSlot(Slot)); }
	Character->Destroy();
	const int32 AfterDestroy = Recorder.Shots.Num();
	Fixture.WeaponStep(Rate * 2.2f);
	TestEqual(TEXT("Owner destruction leaves no firing timer"), Recorder.Shots.Num(), AfterDestroy);
	for (const TWeakObjectPtr<AShooterWeapon>& Weapon : Weapons)
	{
		TestFalse(TEXT("Every startup weapon destroyed with owner"), Weapon.IsValid());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsHolsterPoseTest, "MyFps.Weapons.HolsterToggleAndEvaluatedPose",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsHolsterPoseTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Saved armed Quantum BP"), Character)) { return false; }
	Fixture.RebuildInputMappings();
	Character->SelectWeaponSlot(1);
	AShooterWeapon* Rifle = Character->GetEquippedWeapon();
	UQuantumLocomotionAnimInstance* Anim = Cast<
		UQuantumLocomotionAnimInstance>(Character->GetMesh()->GetAnimInstance());
	if (!Rifle || !TestNotNull(TEXT("Actual Quantum evaluator"), Anim)) { return false; }
	USkeletalMeshComponent* Gun = Rifle->GetFirstPersonMesh();
	USkeletalMeshComponent* Follower = Character->GetFirstPersonMesh();
	const FTransform Grip = Gun->GetRelativeTransform();
	const FVector CameraRelative = Character->GetFirstPersonCameraComponent()->GetRelativeLocation();
	const FTransform BodyRelative = Character->GetMesh()->GetRelativeTransform();
	TArray<AShooterWeapon*> Inventory;
	for (int32 Slot = 0; Slot < 3; ++Slot) { Inventory.Add(Character->GetWeaponInSlot(Slot)); }
	FShotRecorder Recorder(Fixture.World);
	auto ClearShots = [&]()
	{
		// Isolated pose/input steps do not move projectiles away from the muzzle.
		for (const FRecordedShot& Shot : Recorder.Shots)
		{
			if (AShooterProjectile* Projectile = Shot.Projectile.Get()) { Projectile->Destroy(); }
		}
	};
	Fixture.QuantumStep(0.1f);
	Anim->SetPosition(0, false);
	Fixture.TickQuantumPose(0);
	const FTransform BaseHand = Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component);
	Fixture.Key(EKeys::RightMouseButton, true);
	Fixture.QuantumStep(0.75f);
	const FVector RaisedHand = Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation();
	TestTrue(TEXT("RMB actually raises the arm before holstering"), RaisedHand.Z > BaseHand.GetLocation().Z + 25);
	Fixture.Key(EKeys::LeftMouseButton, true);
	if (!TestEqual(TEXT("Drawn rifle fires a real projectile"), Recorder.Shots.Num(), 1)) { return false; }
	ClearShots();
	Fixture.Key(EKeys::H, true);
	TestTrue(TEXT("H holsters without losing selected rifle"), Character->IsWeaponHolstered()
	         && Character->GetEquippedWeapon() == Rifle && Character->GetCurrentWeaponSlot() == 1);
	TestFalse(TEXT("Holster immediately stops the active auto weapon"), Rifle->IsFiring());
	TestFalse(TEXT("Holster cancels held aim"), Character->IsAiming());
	Fixture.TickQuantumPose(1.0f / 120);
	TestTrue(TEXT("Arm blends down rather than snapping on H"),
	         Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation().Z > BaseHand.GetLocation().Z +
	         20);
	Fixture.WeaponStep(Rifle->GetRefireRate() * 3.2f);
	Fixture.InputStep(0.2f);
	TestTrue(TEXT("Holding H never repeats the toggle"), Character->IsWeaponHolstered());
	TestEqual(TEXT("Holster cancels real future auto timer shots"), Recorder.Shots.Num(), 1);
	for (int32 Slot = 0; Slot < 3; ++Slot)
	{
		AShooterWeapon* Weapon = Character->GetWeaponInSlot(Slot);
		if (!TestNotNull(TEXT("Owned weapon retained"), Weapon)) { return false; }
		TestTrue(TEXT("Holster never respawns inventory"), Weapon == Inventory[Slot]);
		TestTrue(TEXT("Holstered actor and both reparented meshes are hidden and inactive"),
		         !Weapon->IsWeaponActive() && Weapon->IsHidden()
		         && !Weapon->GetFirstPersonMesh()->IsVisible() && Weapon->GetFirstPersonMesh()->bHiddenInGame
		         && !Weapon->GetThirdPersonMesh()->IsVisible() && Weapon->GetThirdPersonMesh()->bHiddenInGame);
	}
	Character->DoStartFiring();
	Rifle->StartFiring();
	Character->SetAiming(true);
	Fixture.WeaponStep(Rifle->GetRefireRate() * 2.2f);
	TestEqual(TEXT("Neither pawn nor direct weapon firing bypasses holster"), Recorder.Shots.Num(), 1);
	TestFalse(TEXT("Direct aim request cannot bypass holster"), Character->IsAiming());
	Fixture.QuantumStep(0.9f);
	Anim->SetPosition(0, false);
	Fixture.TickQuantumPose(0);
	TestTrue(TEXT("Holstering blends actual evaluated arm back to ordinary locomotion"),
	         Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component).Equals(BaseHand, 0.03f));
	Fixture.Key(EKeys::H, false);
	TestTrue(TEXT("Releasing H does not draw"), Character->IsWeaponHolstered());
	Fixture.Key(EKeys::H, true);
	TestTrue(TEXT("Next H press draws the same actor"), !Character->IsWeaponHolstered()
	         && Character->GetEquippedWeapon() == Rifle && Rifle->IsWeaponActive() && !Rifle->IsHidden()
	         && Gun->IsVisible() && !Gun->bHiddenInGame
	         && Rifle->GetThirdPersonMesh()->IsVisible() && !Rifle->GetThirdPersonMesh()->bHiddenInGame);
	Character->DoStartFiring();
	Character->SetAiming(true);
	Fixture.WeaponStep(Rifle->GetRefireRate() * 2.2f);
	TestEqual(TEXT("Held LMB does not resume or queue a shot on H draw"), Recorder.Shots.Num(), 1);
	TestFalse(TEXT("Held RMB does not resume aim on H draw"), Character->IsAiming());
	Fixture.Key(EKeys::H, false);
	Fixture.Key(EKeys::LeftMouseButton, false);
	Fixture.Key(EKeys::RightMouseButton, false);
	Fixture.Key(EKeys::RightMouseButton, true);
	Fixture.QuantumStep(0.75f);
	TestTrue(TEXT("Fresh RMB after draw raises actual hand again"), Character->IsAiming()
	         && Follower->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation().Z > BaseHand.GetLocation().Z +
	         25);
	Fixture.Key(EKeys::LeftMouseButton, true);
	TestEqual(TEXT("Fresh LMB after draw spawns a real projectile"), Recorder.Shots.Num(), 2);
	ClearShots();
	TestTrue(TEXT("Drawn gun still follows evaluated Quantum hand without changing grip"),
	         Gun->GetAttachParent() == Follower && Gun->GetAttachSocketName() == TEXT("Weapon")
	         && Gun->GetRelativeTransform().Equals(Grip, 0.001f)
	         && Gun->GetComponentTransform().Equals(Grip * Follower->GetSocketTransform(TEXT("Weapon")), 0.02f));
	TestTrue(TEXT("Holster preserves native body animation and no-head leader"),
	         Character->GetMesh()->GetAnimClass() == UQuantumLocomotionAnimInstance::StaticClass()
	         && Follower->LeaderPoseComponent.Get() == Character->GetMesh()
	         && !Follower->GetAnimClass());
	TestTrue(TEXT("Holster leaves body and head-mounted camera offsets untouched"),
	         Character->GetMesh()->GetRelativeTransform().Equals(BodyRelative, 0.001f)
	         && Character->GetFirstPersonCameraComponent()->GetRelativeLocation().Equals(CameraRelative, 0.001f)
	         && Character->GetFirstPersonCameraComponent()->GetAttachParent() == Follower
	         && Character->GetFirstPersonCameraComponent()->GetAttachSocketName() == TEXT("head"));
	Fixture.Key(EKeys::LeftMouseButton, false);
	Fixture.Key(EKeys::RightMouseButton, false);
	Fixture.Key(EKeys::H, true);
	Fixture.Key(EKeys::H, false);
	Character->SetWalking(true);
	Fixture.QuantumStep(0.8f, true);
	const FVector Foot = Character->GetMesh()->GetSocketLocation(TEXT("foot_l"));
	Fixture.QuantumStep(0.1f, true);
	TestTrue(TEXT("Holstered movement keeps evaluated walking animation"),
	         Anim->GetAnimationAsset() == Anim->WalkAnimation
	         && !Character->GetMesh()->GetSocketLocation(TEXT("foot_l")).Equals(Foot, 0.01f));
	Fixture.Jump(true);
	Fixture.QuantumStep(0.1f);
	TestTrue(TEXT("Holstered jumping keeps native movement and animation"),
	         Character->GetCharacterMovement()->IsFalling() && Anim->GetAnimationAsset() == Anim->JumpAnimation);
	TestEqual(TEXT("All three weapons remain owned"), Character->GetOwnedWeaponCount(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsHolsterLifecycleTest, "MyFps.Weapons.HolsterSelectionAndLifecycle",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsHolsterLifecycleTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Saved armed player"), Character)) { return false; }
	Fixture.RebuildInputMappings();
	FShotRecorder Recorder(Fixture.World);
	UInputMappingContext* Context = GetWeaponContext(Character);
	if (!TestNotNull(TEXT("Runtime weapon context"), Context)) { return false; }
	TestEqual(TEXT("Eight armed input mappings including H, R and Tab"), Context->GetMappings().Num(), 8);
	const FKey Keys[] = {EKeys::One, EKeys::Two, EKeys::Three};
	Fixture.Controller->SetControlRotation(FRotator(45, 0, 0));
	FMinimalViewInfo View;
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
	for (int32 Slot = 0; Slot < 3; ++Slot)
	{
		Fixture.Key(EKeys::H, true);
		Fixture.Key(EKeys::H, false);
		TestTrue(TEXT("H holsters before number selection"), Character->IsWeaponHolstered());
		// These presses begin while hidden, not just before holstering.
		Fixture.Key(EKeys::LeftMouseButton, true);
		Fixture.Key(EKeys::RightMouseButton, true);
		const int32 Before = Recorder.Shots.Num();
		Fixture.Key(Keys[Slot], true);
		Fixture.Key(Keys[Slot], false);
		AShooterWeapon* Weapon = Character->GetEquippedWeapon();
		if (!TestNotNull(TEXT("Number key draws a weapon"), Weapon)) { return false; }
		TestTrue(TEXT("All number keys draw, including the already-selected holstered pistol"),
		         Character->GetCurrentWeaponSlot() == Slot && !Character->IsWeaponHolstered()
		         && Weapon == Character->GetWeaponInSlot(Slot) && Weapon->IsWeaponActive());
		Fixture.WeaponStep(Weapon->GetRefireRate() * 1.2f);
		TestEqual(TEXT("Number draw never transfers a button pressed while hidden"), Recorder.Shots.Num(), Before);
		TestFalse(TEXT("Number draw waits for fresh RMB"), Character->IsAiming());
		Fixture.Key(EKeys::LeftMouseButton, false);
		Fixture.Key(EKeys::RightMouseButton, false);
		Fixture.Key(EKeys::RightMouseButton, true);
		Fixture.QuantumStep(0.7f);
		TestTrue(TEXT("Number draw does not leave aim stuck"), Character->IsAiming());
		Fixture.Key(EKeys::LeftMouseButton, true);
		Fixture.Key(EKeys::LeftMouseButton, false);
		if (!TestEqual(TEXT("Each drawn slot fires a real fresh-press projectile"), Recorder.Shots.Num(), Before + 1))
		{
			return false;
		}
		TestTrue(TEXT("Infinite reserve and consumed clip preserved by holster"), Weapon->HasInfiniteReserveAmmo()
		         && Weapon->GetBulletCount() == Weapon->GetMagazineSize() - 1);
		for (const FRecordedShot& Shot : Recorder.Shots)
		{
			if (AShooterProjectile* Projectile = Shot.Projectile.Get()) { Projectile->Destroy(); }
		}
		Fixture.Key(EKeys::RightMouseButton, false);
	}
	Character->SetWeaponHolstered(true);
	TestTrue(TEXT("Public same-slot selection draws"), Character->SelectWeaponSlot(2)
	         && !Character->IsWeaponHolstered() && Character->GetEquippedWeapon()->IsWeaponActive());
	Character->SetWeaponHolstered(true);
	Character->DoSwitchWeapon();
	TestTrue(TEXT("Cycle selection draws consistently"), !Character->IsWeaponHolstered()
	         && Character->GetCurrentWeaponSlot() == 0 && Character->GetEquippedWeapon()->IsWeaponActive());
	AShooterWeapon* Pistol = Character->GetEquippedWeapon();
	Pistol->DeactivateWeapon();
	TestTrue(TEXT("External deactivation reconciles holster state"), Character->IsWeaponHolstered());
	Pistol->ActivateWeapon(TEXT("Player"));
	TestTrue(TEXT("External activation reconciles draw state"), !Character->IsWeaponHolstered());
	Character->SetWeaponHolstered(true);
	Character->GetWeaponInSlot(1)->ActivateWeapon(TEXT("Player"));
	TestTrue(TEXT("External owned activation selects without leaving a holstered active gun"),
	         !Character->IsWeaponHolstered() && Character->GetCurrentWeaponSlot() == 1 && !Pistol->IsWeaponActive());
	Character->SetWeaponHolstered(true);
	const int32 BindingCount = CastChecked<UEnhancedInputComponent>(Character->InputComponent)->GetActionEventBindings()
		.Num();
	FCoreDelegates::ApplicationWillDeactivateDelegate.Broadcast();
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Broadcast();
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	TestTrue(TEXT("Focus and input restart never auto-draw"), Character->IsWeaponHolstered()
	         && !Character->GetEquippedWeapon()->IsWeaponActive());
	const UEnhancedInputComponent* Input = CastChecked<UEnhancedInputComponent>(Character->InputComponent);
	TestEqual(TEXT("Holster restarts never duplicate bindings"), Input->GetActionEventBindings().Num(), BindingCount);
	int32 HBindings = 0;
	for (const FEnhancedActionKeyMapping& Mapping : Context->GetMappings())
	{
		if (Mapping.Key != EKeys::H) { continue; }
		for (const TUniquePtr<FEnhancedInputActionEventBinding>& Binding : Input->GetActionEventBindings())
		{
			if (Binding->GetAction() == Mapping.Action)
			{
				++HBindings;
				TestTrue(
					TEXT("H binds Started only, never hold/release repeat"),
					Binding->GetTriggerEvent() == ETriggerEvent::Started);
			}
		}
	}
	TestEqual(TEXT("Exactly one H binding after restarts"), HBindings, 1);
	Fixture.Key(EKeys::H, true);
	Fixture.Key(EKeys::H, false);
	TestFalse(TEXT("Single H press after restart still draws exactly once"), Character->IsWeaponHolstered());
	Character->SetWeaponHolstered(true);
	Character->DisableInput(Fixture.Controller);
	Fixture.Key(EKeys::H, true);
	Fixture.Key(EKeys::H, false);
	TestFalse(TEXT("Public selection cannot draw while disabled"), Character->SelectWeaponSlot(1));
	TestTrue(TEXT("Disabled H cannot draw"), Character->IsWeaponHolstered());
	Character->EnableInput(Fixture.Controller);
	Fixture.InputStep(0.1f);
	TestTrue(TEXT("Re-enabling input never auto-draws"), Character->IsWeaponHolstered());
	Fixture.Controller->UnPossess();
	Fixture.Key(EKeys::H, true);
	Fixture.Key(EKeys::H, false);
	Character->ToggleWeaponHolstered();
	TestTrue(TEXT("Unpossessed H cannot draw"), Character->IsWeaponHolstered());
	Fixture.Controller->Possess(Character);
	Character->PawnClientRestart();
	Fixture.RebuildInputMappings();
	TestTrue(TEXT("Repossess retains holster"), Character->IsWeaponHolstered());
	Fixture.Key(EKeys::H, true);
	Fixture.Key(EKeys::H, false);
	TestFalse(TEXT("Fresh H works after repossess"), Character->IsWeaponHolstered());
	Character->TakeDamage(100000.0f, FDamageEvent(), nullptr, nullptr);
	Fixture.Key(EKeys::H, true);
	Fixture.Key(EKeys::H, false);
	Character->ToggleWeaponHolstered();
	TestTrue(TEXT("Dead H cannot draw"), Character->IsDead() && Character->IsWeaponHolstered()
	         && !Character->GetEquippedWeapon()->IsWeaponActive());
	TestEqual(TEXT("Lifecycle leaves inventory intact"), Character->GetOwnedWeaponCount(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsImpactSightTest, "MyFps.Weapons.PredictedImpactSight",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsImpactSightTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Armed player Blueprint"), Character)) { return false; }
	FShotRecorder Shots(Fixture.World);
	FImpactRecorder Impacts(Fixture.World);
	Fixture.RebuildInputMappings();

	UBoxComponent* Wall = Fixture.AddBox(FVector(1600, 0, 240), FVector(5, 450, 240));
	for (int32 Slot = 0; Slot < 3; ++Slot)
	{
		const bool bGrenade = Slot == 2;
		if (bGrenade) { Wall->SetCollisionEnabled(ECollisionEnabled::NoCollision); }
		if (!Character->SelectWeaponSlot(Slot)) { return false; }
		AShooterWeapon* Weapon = Character->GetEquippedWeapon();
		if (!TestNotNull(TEXT("Selected library weapon"), Weapon)) { return false; }
		Fixture.Controller->SetControlRotation(FRotator::ZeroRotator);
		Character->SetAiming(Slot == 1);
		Fixture.QuantumStep(0.3f);
		FMinimalViewInfo View;
		Fixture.CalcCamera(0.0f, View);

		const int32 Before = Shots.Shots.Num();
		FHitResult Prediction;
		if (!TestTrue(FString::Printf(TEXT("Slot %d predicts a real blocking impact"), Slot),
		              Weapon->PredictProjectileImpact(Prediction) && Prediction.bBlockingHit)) { return false; }
		if (bGrenade)
		{
			TestTrue(TEXT("Grenade predicts a floor strike below a level camera aim"),
			         FMath::IsNearlyZero(Prediction.ImpactPoint.Z, 2.0)
			         && Prediction.ImpactPoint.X > 250
			         && Character->GetWeaponTargetLocation().Z > 100);
		}
		else
		{
			TestTrue(TEXT("Bullet predicts impact on the visible wall"), Prediction.GetComponent() == Wall);
		}

		Fixture.Key(EKeys::LeftMouseButton, true);
		Fixture.Key(EKeys::LeftMouseButton, false);
		if (!TestEqual(TEXT("Sight does not spawn projectiles; firing spawns one"), Shots.Shots.Num(), Before + 1))
		{
			return false;
		}
		const TWeakObjectPtr<AShooterProjectile> Projectile = Shots.Shots.Last().Projectile;
		if (!TestTrue(TEXT("Shot is initially live"), Projectile.IsValid())) { return false; }
		const USphereComponent* Collision = Projectile->FindComponentByClass<USphereComponent>();
		if (!TestNotNull(TEXT("Shot has collision"), Collision)) { return false; }
		const int32 PreviousImpacts = Impacts.Effects.Num();
		for (int32 Frame = 0; Frame < 2400 && Projectile.IsValid()
		     && Collision->GetCollisionEnabled() != ECollisionEnabled::NoCollision; ++Frame)
		{
			Fixture.WeaponStep(0.001f);
		}
		const bool bStoppedOnHit = Projectile.IsValid() && Collision->GetCollisionEnabled() == ECollisionEnabled::NoCollision;
		const AActor* ImpactEffect = Impacts.Effects.Num() > PreviousImpacts ? Impacts.Effects.Last().Get() : nullptr;
		if (!TestTrue(FString::Printf(TEXT("Slot %d real projectile reaches its first hit"), Slot),
		              bStoppedOnHit || IsValid(ImpactEffect))) { return false; }
		const double Error = bStoppedOnHit
			? FVector::Distance(Prediction.Location, Projectile->GetActorLocation())
			: FMath::Min(FVector::Distance(Prediction.Location, ImpactEffect->GetActorLocation()),
			             FVector::Distance(Prediction.ImpactPoint, ImpactEffect->GetActorLocation()));
		// Allow authored shot spread and up to one millisecond of travel after contact.
		TestTrue(FString::Printf(TEXT("Slot %d sight agrees with actual projectile collision (%.1f cm)"), Slot, Error),
		         Error < (Slot == 0 ? 27.0 : 42.0));
		if (Projectile.IsValid()) { Projectile->Destroy(); }
		if (IsValid(ImpactEffect)) { Impacts.Effects.Last()->Destroy(); }
	}

	Character->SetWeaponHolstered(true);
	FHitResult HolsteredHit;
	TestFalse(TEXT("A holstered launcher has no impact prediction"),
	          Character->GetEquippedWeapon()->PredictProjectileImpact(HolsteredHit));

	if (!Character->SelectWeaponSlot(0)) { return false; }
	Fixture.Controller->SetControlRotation(FRotator(65, 0, 0));
	FMinimalViewInfo View;
	Fixture.CalcCamera(0.0f, View);
	FHitResult OpenSkyHit;
	TestFalse(TEXT("A pistol aimed into open sky reports no impact"),
	          Character->GetEquippedWeapon()->PredictProjectileImpact(OpenSkyHit));
	TestFalse(TEXT("Missing prediction leaves no stale blocking hit"), OpenSkyHit.bBlockingHit);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsGrenadeProjectileTest, "MyFps.Weapons.LibraryGrenadeCollisionAndExplosion",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsGrenadeProjectileTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Reparented default armed BP"), Character)) { return false; }
	FShotRecorder Recorder(Fixture.World);
	Fixture.RebuildInputMappings();
	Fixture.TickQuantumPose(1.0f / 120);
	Fixture.Key(EKeys::Three, true);
	Fixture.Key(EKeys::Three, false);
	// The hand can rest low in the imported idle pose. Aim the ballistic test up
	// without moving the hand/gun; retain the real library trajectory prediction.
	Fixture.Controller->SetControlRotation(FRotator(30, 0, 0));
	FMinimalViewInfo LaunchView;
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, LaunchView);
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	if (!TestEqual(TEXT("Launcher spawns a real library grenade"), Recorder.Shots.Num(), 1)) { return false; }
	AShooterProjectile* Grenade = Recorder.Shots[0].Projectile.Get();
	if (!TestNotNull(TEXT("Live grenade"), Grenade)) { return false; }
	UProjectileMovementComponent* Movement = Grenade->FindComponentByClass<UProjectileMovementComponent>();
	USphereComponent* Collision = Grenade->FindComponentByClass<USphereComponent>();
	if (!Movement || !Collision) { return false; }
	const AShooterProjectile* Defaults = Grenade->GetClass()->GetDefaultObject<AShooterProjectile>();
	const UProjectileMovementComponent* DefaultMovement = Defaults->FindComponentByClass<
		UProjectileMovementComponent>();
	const FBoolProperty* ExplodeProperty = FindFProperty<FBoolProperty>(AShooterProjectile::StaticClass(),
	                                                                    TEXT("bExplodeOnHit"));
	const FFloatProperty* RadiusProperty = FindFProperty<FFloatProperty>(
		AShooterProjectile::StaticClass(), TEXT("ExplosionRadius"));
	if (!DefaultMovement || !ExplodeProperty || !RadiusProperty) { return false; }
	TestTrue(TEXT("Library grenade retains explode-on-hit"), ExplodeProperty->GetPropertyValue_InContainer(Grenade));
	TestTrue(TEXT("Library projectile movement/gravity/bounce are preserved"),
	         Movement->InitialSpeed == DefaultMovement->InitialSpeed
	         && Movement->ProjectileGravityScale == DefaultMovement->ProjectileGravityScale
	         && Movement->bShouldBounce == DefaultMovement->bShouldBounce);
	TestTrue(TEXT("Actual grenade has initialized projectile velocity"), Movement->Velocity.Size() > 1);
	const FVector Forward = Movement->Velocity.GetSafeNormal();
	const FVector Side = FVector::CrossProduct(FVector::UpVector, Forward).GetSafeNormal();
	if (!TestFalse(TEXT("Grenade launch has horizontal travel"), Side.IsNearlyZero())) { return false; }
	constexpr float FlightTime = 0.1f;
	const FVector Impact = Grenade->GetActorLocation() + Movement->Velocity * FlightTime
		+ FVector(0, 0, 0.5f * Movement->GetGravityZ() * FlightTime * FlightTime);
	UBoxComponent* Wall = Fixture.AddBox(Impact, FVector(5, 1000, 1000));
	Wall->SetWorldRotation(Forward.Rotation());
	const float Radius = RadiusProperty->GetPropertyValue_InContainer(Grenade);
	TestTrue(TEXT("Grenade has a useful library explosion radius"), Radius > 50);
	const FVector PhysicsLocation = Impact + Side * FMath::Max(50.0f, Radius * 0.25f);
	UBoxComponent* PhysicsBox = Fixture.AddBox(PhysicsLocation, FVector(10));
	PhysicsBox->SetCollisionObjectType(ECC_PhysicsBody);
	PhysicsBox->SetEnableGravity(false);
	PhysicsBox->SetSimulatePhysics(true);
	TestTrue(TEXT("Explosion fixture box has a real physics body"), PhysicsBox->IsSimulatingPhysics());
	// Also overlap a character after the shooter is destroyed: validates the
	// projectile's instigator guard on the actual radial damage path.
	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACharacter* Victim = Fixture.World->SpawnActor<ACharacter>(ACharacter::StaticClass(),
	                                                           Impact - Side * FMath::Max(60.0f, Radius * 0.25f),
	                                                           FRotator::ZeroRotator, SpawnParams);
	TestNotNull(TEXT("Explosion damage target"), Victim);
	TArray<TWeakObjectPtr<AShooterWeapon>> Weapons;
	for (int32 Slot = 0; Slot < 3; ++Slot) { Weapons.Add(Character->GetWeaponInSlot(Slot)); }
	Fixture.Controller->UnPossess();
	Character->Destroy();
	Fixture.WeaponStep(0.4f);
	TestTrue(TEXT("Real grenade movement collides and runs hit/explosion lifecycle"),
	         !Recorder.Shots[0].Projectile.IsValid() || Collision->GetCollisionEnabled() ==
	         ECollisionEnabled::NoCollision);
	TestTrue(TEXT("Radial explosion imparts outward impulse to real physics object"),
	         FVector::DotProduct(PhysicsBox->GetPhysicsLinearVelocity(), Side) > 0.001f);
	TestEqual(TEXT("Released/unpossessed launcher never refires"), Recorder.Shots.Num(), 1);
	for (const TWeakObjectPtr<AShooterWeapon>& Weapon : Weapons)
	{
		TestFalse(TEXT("Owner teardown cleans up attached weapon actor"), Weapon.IsValid());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsCloseWallProjectileTest, "MyFps.Weapons.CloseWallMuzzleObstruction",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsCloseWallProjectileTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
	if (!TestNotNull(TEXT("Reparented default armed BP"), Character)) { return false; }
	FShotRecorder Recorder(Fixture.World);
	Fixture.RebuildInputMappings();
	Character->SelectWeaponSlot(1);
	AShooterWeapon* Rifle = Character->GetEquippedWeapon();
	if (!TestNotNull(TEXT("Library rifle"), Rifle)) { return false; }
	const FNameProperty* MuzzleProperty = FindFProperty<FNameProperty>(AShooterWeapon::StaticClass(),
	                                                                   TEXT("MuzzleSocketName"));
	const FFloatProperty* OffsetProperty = FindFProperty<FFloatProperty>(
		AShooterWeapon::StaticClass(), TEXT("MuzzleOffset"));
	if (!MuzzleProperty || !OffsetProperty) { return false; }
	float StandingViewZ = 0;
	for (bool bProne : {false, true})
	{
		if (bProne && !TestTrue(TEXT("Close-wall test enters real prone stance"), Character->ToggleProne()))
		{
			return false;
		}
		Fixture.WeaponStep(Rifle->GetRefireRate() * 1.2f);
		Fixture.TickQuantumPose(1.0f / 120);
		FMinimalViewInfo View;
		Fixture.CalcCamera(1.0f, View);
		Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
		Rifle->GetFirstPersonMesh()->UpdateComponentToWorld();
		const FVector ViewOrigin = Character->GetFirstPersonCameraComponent()->GetComponentLocation();
		const FVector Forward = Character->GetFirstPersonCameraComponent()->GetForwardVector();
		if (!bProne) { StandingViewZ = ViewOrigin.Z; }
		else { TestTrue(TEXT("Obstruction origin follows lowered prone camera"), StandingViewZ - ViewOrigin.Z > 40); }
		if (!TestTrue(TEXT("Obstruction fixture remains attached to the animated hand, not camera"),
		              Rifle->GetFirstPersonMesh()->GetAttachParent() == Character->GetFirstPersonMesh()
		              && Rifle->GetFirstPersonMesh()->GetAttachSocketName() == TEXT("Weapon"))) { return false; }
		// Test-only socket-space extension puts the muzzle beyond a known wall
		// regardless of the idle/prone hand pose. Never reattach to the camera.
		FTransform& HandAdjustment = Character->WeaponSlotPresentation[1].FirstPersonHandTransform;
		HandAdjustment = FTransform::Identity;
		Character->AttachWeaponMeshes(Rifle);
		const FName MuzzleSocket = MuzzleProperty->GetPropertyValue_InContainer(Rifle);
		const FVector UnadjustedMuzzle = Rifle->GetFirstPersonMesh()->GetSocketLocation(MuzzleSocket);
		const FVector DesiredMuzzle = ViewOrigin + Forward * (100.0f + FMath::Abs(
			OffsetProperty->GetPropertyValue_InContainer(Rifle)));
		HandAdjustment.SetTranslation(Character->GetFirstPersonMesh()->GetSocketTransform(TEXT("Weapon"))
		                                       .InverseTransformVector(DesiredMuzzle - UnadjustedMuzzle));
		Character->AttachWeaponMeshes(Rifle);
		const FVector Muzzle = Rifle->GetFirstPersonMesh()->GetSocketLocation(
			MuzzleProperty->GetPropertyValue_InContainer(Rifle));
		// A real wall 60cm from the view, intentionally behind the extended muzzle.
		constexpr float WallDistance = 60.0f;
		constexpr float WallHalfDepth = 5.0f;
		const float FrontDepth = WallDistance - WallHalfDepth;
		UBoxComponent* Wall = Fixture.AddBox(ViewOrigin + Forward * WallDistance, FVector(WallHalfDepth, 200, 200));
		Wall->SetWorldRotation(Forward.Rotation());
		const FVector Target = Character->GetWeaponTargetLocation();
		const FVector OldSpawn = Muzzle + (Target - Muzzle).GetSafeNormal() * OffsetProperty->
			GetPropertyValue_InContainer(Rifle);
		TestTrue(TEXT("Fixture exercises muzzle spawn beyond a nearby wall"),
		         FVector::DotProduct(OldSpawn - ViewOrigin, Forward) > WallDistance + WallHalfDepth);
		FHitResult NearWallPrediction;
		TestTrue(TEXT("Sight stays on the near side of the wall when the muzzle clips through"),
		         Rifle->PredictProjectileImpact(NearWallPrediction) && NearWallPrediction.GetComponent() == Wall
		         && FMath::IsNearlyEqual(FVector::DotProduct(NearWallPrediction.ImpactPoint - ViewOrigin, Forward), FrontDepth, 1.0));
		const int32 Before = Recorder.Shots.Num();
		Fixture.Key(EKeys::LeftMouseButton, true);
		Fixture.Key(EKeys::LeftMouseButton, false);
		if (!TestEqual(TEXT("Close-wall press spawns one actual projectile"), Recorder.Shots.Num(), Before + 1))
		{
			return false;
		}
		AShooterProjectile* Projectile = Recorder.Shots[Before].Projectile.Get();
		if (!TestNotNull(TEXT("Live close-wall projectile"), Projectile)) { return false; }
		USphereComponent* Collision = Projectile->FindComponentByClass<USphereComponent>();
		if (!Collision) { return false; }
		const float Radius = Collision->GetScaledSphereRadius();
		const FVector Spawn = Recorder.Shots[Before].SpawnTransform.GetLocation();
		TestTrue(TEXT("Hand-parented weapon still uses the actual owner camera obstruction origin"),
		         Spawn.Equals(ViewOrigin, 0.1f));
		TestTrue(TEXT("Whole projectile sphere spawns on camera side of blocker"),
		         FVector::DotProduct(Spawn - ViewOrigin, Forward) + Radius < FrontDepth + 0.1f);
		TestTrue(TEXT("Close-wall projectile aims forward, not back from the far side"),
		         FVector::DotProduct(Recorder.Shots[Before].SpawnTransform.GetRotation().GetForwardVector(),
		                             Forward) > 0.9f);
		// Actual world/projectile/physics ticks, stopping at the first hit rather
		// than inspecting only a computed spawn transform or triggering NotifyHit.
		for (int32 Frame = 0; Frame < 200 && Recorder.Shots[Before].Projectile.IsValid()
		     && Collision->GetCollisionEnabled() != ECollisionEnabled::NoCollision; ++Frame)
		{
			Fixture.WeaponStep(0.001f);
		}
		TestTrue(TEXT("Real projectile movement hits the close blocker"),
		         !Recorder.Shots[Before].Projectile.IsValid() || Collision->GetCollisionEnabled() ==
		         ECollisionEnabled::NoCollision);
		if (Recorder.Shots[Before].Projectile.IsValid())
		{
			const float HitDepth = FVector::DotProduct(Projectile->GetActorLocation() - ViewOrigin, Forward);
			TestTrue(TEXT("Collision occurred at near wall face, never through it"),
			         HitDepth >= FrontDepth - Radius - 5.0f && HitDepth < FrontDepth + 0.1f);
		}
		Wall->GetOwner()->Destroy();
	}
	Character->WeaponSlotPresentation[1].FirstPersonHandTransform = FTransform::Identity;
	Character->AttachWeaponMeshes(Rifle);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsOwnerCollisionThrustTest, "MyFps.Weapons.NoOwnerCollisionThrust",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsOwnerCollisionThrustTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	constexpr float DeltaSeconds = 1.0f / 120;
	constexpr int32 Frames = 42;
	const FNameProperty* MuzzleProperty = FindFProperty<FNameProperty>(AShooterWeapon::StaticClass(),
	                                                                   TEXT("MuzzleSocketName"));
	const FFloatProperty* OffsetProperty = FindFProperty<FFloatProperty>(
		AShooterWeapon::StaticClass(), TEXT("MuzzleOffset"));
	if (!MuzzleProperty || !OffsetProperty) { return false; }

	for (int32 Slot : {0, 1})
	{
		for (bool bMoving : {false, true})
		{
			TArray<FVector> BaselinePositions;
			TArray<FVector> BaselineVelocities;
			float BaselinePeakStepSpeed = 0;
			for (bool bFiring : {false, true})
			{
				FMovementWorld Fixture;
				if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
				AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(Fixture.Character);
				if (!TestNotNull(TEXT("Real armed player Blueprint"), Character)) { return false; }
				Fixture.RebuildInputMappings();
				Character->SelectWeaponSlot(Slot);
				AShooterWeapon* Weapon = Character->GetEquippedWeapon();
				if (!TestNotNull(TEXT("Real library pistol/rifle"), Weapon)) { return false; }
				if (bMoving) { Fixture.Key(EKeys::W, true); }
				Fixture.TickQuantumPose(DeltaSeconds);
				FMinimalViewInfo View;
				Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);

				// Model a hand animation crossing the rear of the body. Keep the
				// real Weapon socket attachment and library muzzle offset/variance.
				// Place the *spawn*, not just the muzzle, inside the capsule.
				const FVector Start = Character->GetActorLocation();
				const FVector DesiredSpawn = Start - FVector(20, 0, 0);
				const FVector Target = Character->GetWeaponTargetLocation();
				const FVector DesiredMuzzle = DesiredSpawn - (Target - DesiredSpawn).GetSafeNormal()
					* OffsetProperty->GetPropertyValue_InContainer(Weapon);
				USkeletalMeshComponent* Gun = Weapon->GetFirstPersonMesh();
				const FVector Muzzle = Gun->GetSocketLocation(MuzzleProperty->GetPropertyValue_InContainer(Weapon));
				Character->WeaponSlotPresentation[Slot].FirstPersonHandTransform.SetTranslation(
					Character->GetFirstPersonMesh()->GetSocketTransform(TEXT("Weapon"))
					         .InverseTransformVector(DesiredMuzzle - Muzzle));
				Character->AttachWeaponMeshes(Weapon);
				TestTrue(TEXT("Reproduction retains animated hand attachment"),
				         Gun->GetAttachParent() == Character->GetFirstPersonMesh()
				         && Gun->GetAttachSocketName() == TEXT("Weapon"));

				UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
				const int32 InitialIgnoreCount = Capsule->GetMoveIgnoreActors().Num();
				FShotRecorder Recorder(Fixture.World);
				FImpactRecorder Impacts(Fixture.World);
				// Both runs process the same number of real input/CMC ticks.
				Fixture.Key(EKeys::LeftMouseButton, bFiring);
				AShooterProjectile* FirstProjectile = nullptr;
				USphereComponent* FirstCollision = nullptr;
				if (bFiring)
				{
					if (!TestEqual(TEXT("LMB fires one actual library bullet immediately"), Recorder.Shots.Num(), 1))
					{
						return false;
					}
					FirstProjectile = Recorder.Shots[0].Projectile.Get();
					if (!TestNotNull(TEXT("Live fired bullet"), FirstProjectile)) { return false; }
					FirstCollision = FirstProjectile->FindComponentByClass<USphereComponent>();
					if (!TestNotNull(TEXT("Real bullet collision"), FirstCollision)) { return false; }
					TestTrue(TEXT("Actual shot spawns at the hand muzzle, not a camera fallback"),
					         Recorder.Shots[0].SpawnTransform.GetLocation().Equals(DesiredSpawn, 0.1f));
					TestTrue(TEXT("Fired sphere initially overlaps the pre-shot shooter capsule"),
					         FirstCollision->OverlapComponent(Start, Capsule->GetComponentQuat(),
					                                          Capsule->GetCollisionShape()));
					TestTrue(
						TEXT("Projectile movement ignores its shooter"),
						FirstCollision->GetMoveIgnoreActors().Contains(Character));
					TestTrue(
						TEXT("Shooter movement reciprocally ignores its projectile"),
						Capsule->GetMoveIgnoreActors().Contains(FirstProjectile));
				}

				FVector Previous = Start;
				float PeakStepSpeed = 0;
				float MaxPositionDifference = 0;
				float MaxVelocityDifference = 0;
				for (int32 Frame = 0; Frame <= Frames; ++Frame)
				{
					if (Frame > 0) { Fixture.WeaponStep(DeltaSeconds); }
					const FVector Position = Character->GetActorLocation() - Start;
					const FVector Velocity = Character->GetCharacterMovement()->Velocity;
					PeakStepSpeed = FMath::Max(PeakStepSpeed,
					                           static_cast<float>((Character->GetActorLocation() - Previous).Size() /
						                           DeltaSeconds));
					Previous = Character->GetActorLocation();
					if (!bFiring)
					{
						BaselinePositions.Add(Position);
						BaselineVelocities.Add(Velocity);
					}
					else
					{
						MaxPositionDifference = FMath::Max(MaxPositionDifference,
						                                   static_cast<float>((Position - BaselinePositions[Frame]).
							                                   Size()));
						MaxVelocityDifference = FMath::Max(MaxVelocityDifference,
						                                   static_cast<float>((Velocity - BaselineVelocities[Frame]).
							                                   Size()));
					}
				}
				if (!bFiring)
				{
					BaselinePeakStepSpeed = PeakStepSpeed;
					TestEqual(TEXT("No-fire baseline spawns no bullets"), Recorder.Shots.Num(), 0);
					continue;
				}

				AddInfo(FString::Printf(
					TEXT(
						"Owner collision slot=%d moving=%d: max position error=%.3f cm, velocity error=%.3f cm/s, peak step speed=%.3f vs baseline %.3f cm/s"),
					Slot, bMoving, MaxPositionDifference, MaxVelocityDifference, PeakStepSpeed, BaselinePeakStepSpeed));
				TestTrue(
					TEXT("Firing cannot displace the capsule relative to identical no-fire input"),
					MaxPositionDifference < 0.5f);
				TestTrue(
					TEXT("Firing cannot accelerate CMC relative to identical no-fire input"),
					MaxVelocityDifference < 1.0f);
				TestTrue(TEXT("Rifle hold actually refires; pistol remains semi-auto"),
				         Slot == 1 ? Recorder.Shots.Num() >= 3 : Recorder.Shots.Num() == 1);
				TestTrue(TEXT("Actual bullet travels beyond the shooter rather than being rejected or stopped"),
				         IsValid(FirstProjectile) && FirstCollision->GetCollisionEnabled() !=
				         ECollisionEnabled::NoCollision
				         && FirstProjectile->GetActorLocation().X - Start.X > 200);
				TestEqual(TEXT("Ignored shooter sweep never produces a ghost impact flash"), Impacts.Effects.Num(), 0);
				Fixture.Key(EKeys::LeftMouseButton, false);

				if (Slot == 0 && !bMoving && IsValid(FirstProjectile))
				{
					// The shooter exception must not disable collision with other pawns.
					const UProjectileMovementComponent* BulletMovement = FirstProjectile->FindComponentByClass<
						UProjectileMovementComponent>();
					if (!TestNotNull(TEXT("Library bullet movement"), BulletMovement)) { return false; }
					FActorSpawnParameters SpawnParams;
					SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
					ACharacter* OtherPawn = Fixture.World->SpawnActor<ACharacter>(ACharacter::StaticClass(),
						FirstProjectile->GetActorLocation() + BulletMovement->Velocity.GetSafeNormal() * 150,
						FRotator::ZeroRotator, SpawnParams);
					if (!TestNotNull(TEXT("Non-owner pawn collision target"), OtherPawn)) { return false; }
					TestFalse(TEXT("Non-owner pawn is not in projectile movement ignore list"),
					          FirstCollision->GetMoveIgnoreActors().Contains(OtherPawn));
					Fixture.WeaponStep(0.04f);
					TestTrue(TEXT("Actual fired bullet still hits another pawn"),
					         !Recorder.Shots[0].Projectile.IsValid() || FirstCollision->GetCollisionEnabled() ==
					         ECollisionEnabled::NoCollision);
				}
				for (const FRecordedShot& Shot : Recorder.Shots)
				{
					if (AShooterProjectile* Projectile = Shot.Projectile.Get()) { Projectile->Destroy(); }
				}
				TestEqual(
					TEXT("Destroying fired bullets restores shooter movement ignore list (no infinite-ammo leak)"),
					Capsule->GetMoveIgnoreActors().Num(), InitialIgnoreCount);
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsBulletImpactSurfaceTest, "MyFps.Weapons.BulletImpact.SurfaceAndIndependentLifetime",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsBulletImpactSurfaceTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	for (int32 Slot : {0, 1})
	{
		for (bool bExplosive : {false, true})
		{
			for (bool bFloor : {false, true})
			{
				FMovementWorld Fixture;
				if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
				AArmedFpsCharacter* Character = CastChecked<AArmedFpsCharacter>(Fixture.Character);
				Fixture.RebuildInputMappings();
				Character->SelectWeaponSlot(Slot);
				AShooterWeapon* Weapon = Character->GetEquippedWeapon();
				if (bExplosive) { TestTrue(TEXT("Real alternate ammo toggle"), Weapon->ToggleAmmoType()); }
				Fixture.Controller->SetControlRotation(FRotator(bFloor ? -35 : 10, 0, 0));
				FMinimalViewInfo View;
				Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
				FShotRecorder Shots(Fixture.World);
				FImpactRecorder Impacts(Fixture.World);
				if (!TestNotNull(TEXT("Saved pure cosmetic fire puff class"), Impacts.EffectClass)) { return false; }
				const int32 Ammo = Weapon->GetBulletCount();
				Fixture.Key(EKeys::LeftMouseButton, true);
				Fixture.Key(EKeys::LeftMouseButton, false);
				if (!TestEqual(TEXT("Real pistol/rifle fires exactly one round"), Shots.Shots.Num(), 1)) { return false; }
				TestEqual(TEXT("Visual does not consume extra ammo"), Weapon->GetBulletCount(), Ammo - 1);
				AShooterProjectile* Bullet = Shots.Shots.Last().Projectile.Get();
				if (!Bullet) { return false; }
				USphereComponent* Sphere = Bullet->FindComponentByClass<USphereComponent>();
				UProjectileMovementComponent* Movement = Bullet->FindComponentByClass<UProjectileMovementComponent>();
				if (!Sphere || !Movement) { return false; }
				if (!bFloor)
				{
					Fixture.AddBox(Bullet->GetActorLocation() + FVector(300, 0, 0), FVector(10, 1000, 1000));
				}
				FHitResult Surface;
				FCollisionQueryParams Query;
				Query.AddIgnoredActor(Bullet);
				Query.AddIgnoredActor(Character);
				if (!TestTrue(TEXT("Real swept sphere has a blocking wall/floor ahead"),
					Fixture.World->SweepSingleByChannel(Surface, Bullet->GetActorLocation(),
						Bullet->GetActorLocation() + Movement->Velocity * 0.15f, FQuat::Identity,
						ECC_WorldDynamic, FCollisionShape::MakeSphere(Sphere->GetScaledSphereRadius()), Query)))
				{
					return false;
				}
				// Stop as soon as real ProjectileMovement hits, not a synthetic NotifyHit.
				for (int32 Frame = 0; Frame < 20 && Impacts.Effects.IsEmpty(); ++Frame)
				{
					Fixture.WeaponStep(1.0f / 120);
				}
				if (!TestEqual(TEXT("First actual collision spawns one cosmetic burst"), Impacts.Effects.Num(), 1))
				{
					return false;
				}
				AActor* Effect = Impacts.Effects[0].Get();
				if (!TestNotNull(TEXT("Live independent burst"), Effect)) { return false; }
				TestTrue(TEXT("Bullet uses its dedicated fire puff, not the grenade effect"), Effect->IsA(Impacts.EffectClass));
				TestTrue(TEXT("Burst is at surface impact + 1 cm outward, not sphere centre"),
					Effect->GetActorLocation().Equals(Surface.ImpactPoint + Surface.ImpactNormal, 0.1f)
					&& FVector::Dist(Effect->GetActorLocation(), Surface.Location) > 6.0f);
				TestTrue(TEXT("Burst local X points along finite outward wall/floor normal"),
					Effect->GetActorForwardVector().Equals(Surface.ImpactNormal, 0.001f));
				const float ExpectedScale = bExplosive ? 0.1f : 0.05f;
				const float MaxRadius = bExplosive ? 30.0f : 15.0f;
				TestTrue(TEXT("Animated component preserves normal / doubled explosive actor scale"),
					Effect->GetActorScale3D().Equals(FVector(ExpectedScale), 0.0001f));
				TestFalse(TEXT("Cosmetic actor collision is disabled"), Effect->GetActorEnableCollision());
				TInlineComponentArray<UPrimitiveComponent*> Primitives(Effect);
				for (UPrimitiveComponent* Primitive : Primitives)
				{
					TestTrue(TEXT("Every visual primitive is collision-free"),
						Primitive->GetCollisionEnabled() == ECollisionEnabled::NoCollision
						&& !Primitive->IsSimulatingPhysics());
				}
				TestNull(TEXT("Effect is not owned by bullet"), Effect->GetOwner());
				TestNull(TEXT("Effect is not attached to bullet or surface"), Effect->GetAttachParentActor());
				const TWeakObjectPtr<AActor> WeakEffect(Effect);
				Bullet->Destroy();
				Fixture.WeaponStep(0.12f);
				TestTrue(TEXT("Burst survives bullet destruction and animates independently"), WeakEffect.IsValid());
				TestEqual(TEXT("No duplicate burst from the first bullet"), Impacts.Effects.Num(), 1);
				if (WeakEffect.IsValid())
				{
					UStaticMeshComponent* Mesh = Effect->FindComponentByClass<UStaticMeshComponent>();
					if (!TestNotNull(TEXT("Library fiery visual mesh"), Mesh)) { return false; }
					const float Radius = Mesh->Bounds.BoxExtent.GetMax();
					TestTrue(TEXT("Actual timeline grows a visible burst within normal / doubled radius cap"),
						Radius > 2 && Radius <= MaxRadius + 0.1f);
					AddInfo(FString::Printf(TEXT("Impact slot=%d explosive=%d floor=%d: scale=%.2f radius@0.12s=%.3f cm cap=%.0f cm"),
						Slot, bExplosive, bFloor, Effect->GetActorScale3D().X, Radius, MaxRadius));
				}
				Fixture.WeaponStep(0.14f);
				TestFalse(TEXT("Quarter-second burst expires, not a six-second fireball"), WeakEffect.IsValid());
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsBulletImpactStreamTest, "MyFps.Weapons.BulletImpact.MissesStreamAndGrenade",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsBulletImpactStreamTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	FMovementWorld Fixture;
	if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
	AArmedFpsCharacter* Character = CastChecked<AArmedFpsCharacter>(Fixture.Character);
	Fixture.RebuildInputMappings();
	Character->SelectWeaponSlot(1);
	AShooterWeapon* Weapon = Character->GetEquippedWeapon();
	FShotRecorder Shots(Fixture.World);
	FImpactRecorder Impacts(Fixture.World);
	if (!Impacts.EffectClass) { return false; }
	Fixture.Controller->SetControlRotation(FRotator(35, 0, 0));
	FMinimalViewInfo View;
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	Fixture.WeaponStep(0.12f);
	for (const FRecordedShot& Shot : Shots.Shots)
	{
		if (AShooterProjectile* Bullet = Shot.Projectile.Get()) { Bullet->Destroy(); }
	}
	Fixture.WeaponStep(0.4f);
	TestEqual(TEXT("Misses and destroyed in-flight bullets spawn no flash"), Impacts.Effects.Num(), 0);
	Shots.Shots.Reset();
	TestTrue(TEXT("Explosive automatic fire enabled"), Weapon->ToggleAmmoType());
	TestEqual(TEXT("Existing explosive rifle cadence is 20 rounds/sec"), Weapon->GetRefireRate(), 0.05f);
	Fixture.Controller->SetControlRotation(FRotator(10, 0, 0));
	Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
	Fixture.AddBox(Character->GetActorLocation() + FVector(500, 0, 200), FVector(10, 1500, 1500));
	Fixture.Key(EKeys::LeftMouseButton, true);
	int32 Peak = 0;
	for (int32 Frame = 0; Frame < 144; ++Frame)
	{
		Fixture.WeaponStep(1.0f / 120);
		Peak = FMath::Max(Peak, Impacts.LiveCount());
		for (const TWeakObjectPtr<AActor>& WeakEffect : Impacts.Effects)
		{
			if (AActor* Effect = WeakEffect.Get())
			{
				TestTrue(TEXT("Every explosive stream impact stays at doubled actor scale"),
					Effect->GetActorScale3D().Equals(FVector(0.1f), 0.0001f));
				UStaticMeshComponent* Mesh = Effect->FindComponentByClass<UStaticMeshComponent>();
				if (!TestNotNull(TEXT("Stream fire mesh"), Mesh)) { return false; }
				TestTrue(TEXT("Explosive stream radius stays capped at 30 cm"),
					Mesh->Bounds.BoxExtent.GetMax() <= 30.1f);
				TestFalse(TEXT("Doubled burst remains collision-free"), Effect->GetActorEnableCollision());
			}
		}
	}
	Fixture.Key(EKeys::LeftMouseButton, false);
	Fixture.WeaponStep(0.1f);
	TestTrue(TEXT("Real 20 rps stream produced many collisions"), Shots.Shots.Num() >= 24);
	TestEqual(TEXT("One burst per actually fired round"), Impacts.Effects.Num(), Shots.Shots.Num());
	TestTrue(TEXT("Short independent lifetime bounds active bursts under 20 rps"), Peak > 0 && Peak <= 7);
	AddInfo(FString::Printf(TEXT("20 rps stream: %d shots, %d bursts, peak %d live"),
		Shots.Shots.Num(), Impacts.Effects.Num(), Peak));
	Fixture.WeaponStep(0.4f);
	TestEqual(TEXT("Stream leaves no persistent fireballs"), Impacts.LiveCount(), 0);

	Character->SelectWeaponSlot(2);
	const FClassProperty* Hook = FindFProperty<FClassProperty>(AShooterProjectile::StaticClass(), TEXT("ImpactEffectClass"));
	if (!Hook) { return false; }
	const int32 Before = Impacts.Effects.Num();
	const int32 ShotsBefore = Shots.Shots.Num();
	Fixture.Key(EKeys::LeftMouseButton, true);
	Fixture.Key(EKeys::LeftMouseButton, false);
	if (!TestEqual(TEXT("Actual grenade launcher fired"), Shots.Shots.Num(), ShotsBefore + 1)) { return false; }
	AShooterProjectile* Grenade = Shots.Shots.Last().Projectile.Get();
	if (!Grenade) { return false; }
	TestNull(TEXT("Grenade has no new impact hook"), Hook->GetObjectPropertyValue_InContainer(Grenade));
	for (int32 Frame = 0; Frame < 60 && Impacts.Effects.Num() == Before; ++Frame)
	{
		Fixture.WeaponStep(1.0f / 120);
	}
	if (!TestEqual(TEXT("Grenade keeps exactly its original authored explosion"), Impacts.Effects.Num(), Before + 1))
	{
		return false;
	}
	AActor* GrenadeEffect = Impacts.Effects.Last().Get();
	if (!TestNotNull(TEXT("Original grenade visual survives immediate grenade destruction"), GrenadeEffect)) { return false; }
	TestTrue(TEXT("Grenade explosion retains full original scale, not the bullet flash"),
		GrenadeEffect->GetActorScale3D().Equals(FVector::OneVector)
		&& GrenadeEffect->IsA(Impacts.GrenadeEffectClass) && !GrenadeEffect->IsA(Impacts.EffectClass));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFpsBulletImpactSnapshotTest, "MyFps.Weapons.BulletImpact.AmmoAndWeaponSwitchSnapshot",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFpsBulletImpactSnapshotTest::RunTest(const FString& Parameters)
{
	using namespace FpsMovementTests;
	const FFloatProperty* Scale = FindFProperty<FFloatProperty>(AShooterProjectile::StaticClass(), TEXT("ImpactEffectScale"));
	if (!TestNotNull(TEXT("Impact scale property"), Scale)) { return false; }
	for (int32 Slot : {0, 1})
	{
		for (bool bSwitchWeapon : {false, true})
		{
			FMovementWorld Fixture;
			if (!Fixture.ValidatePhysicsFixture(*this)) { return false; }
			AArmedFpsCharacter* Character = CastChecked<AArmedFpsCharacter>(Fixture.Character);
			Fixture.RebuildInputMappings();
			Character->SelectWeaponSlot(Slot);
			AShooterWeapon* Weapon = Character->GetEquippedWeapon();
			Fixture.Controller->SetControlRotation(FRotator(10, 0, 0));
			FMinimalViewInfo View;
			Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
			UBoxComponent* Wall = Fixture.AddBox(Character->GetActorLocation() + FVector(500, 0, 200),
				FVector(10, 1500, 1500));
			FShotRecorder Shots(Fixture.World);
			FImpactRecorder Impacts(Fixture.World);
			if (!TestNotNull(TEXT("Saved impact class"), Impacts.EffectClass)) { return false; }
			for (int32 Round = 0; Round < 3; ++Round)
			{
				// Each in-flight toggle leaves the next shot in the desired mode.
				const bool bExplosive = Round == 1;
				TestTrue(TEXT("Fire normal, explosive, then restored normal ammo"),
					Weapon->GetAmmoType() == (bExplosive ? EShooterAmmoType::Explosive : EShooterAmmoType::Normal));
				Fixture.WeaponStep(Weapon->GetRefireRate() + 0.02f);
				Character->GetFirstPersonCameraComponent()->GetCameraView(0, View);
				const int32 BeforeShots = Shots.Shots.Num();
				const int32 BeforeEffects = Impacts.Effects.Num();
				Fixture.Key(EKeys::LeftMouseButton, true);
				Fixture.Key(EKeys::LeftMouseButton, false);
				if (!TestEqual(TEXT("Snapshot regression fires one real round"), Shots.Shots.Num(), BeforeShots + 1)) { return false; }
				AShooterProjectile* Bullet = Shots.Shots.Last().Projectile.Get();
				if (!TestNotNull(TEXT("Fired bullet still in flight"), Bullet)) { return false; }
				const AShooterProjectile* Defaults = Bullet->GetClass()->GetDefaultObject<AShooterProjectile>();
				TestEqual(TEXT("Saved Blueprint normal scale never compounds"), Scale->GetPropertyValue_InContainer(Defaults), 0.05f);
				const float ExpectedScale = bExplosive ? 0.1f : 0.05f;
				TestEqual(TEXT("Fired bullet snapshots scale after BP construction"),
					Scale->GetPropertyValue_InContainer(Bullet), ExpectedScale);
				TestEqual(TEXT("No collision before live mode toggle"), Impacts.Effects.Num(), BeforeEffects);
				TestTrue(TEXT("Toggle equipped weapon while round is in flight"), Weapon->ToggleAmmoType());
				if (bSwitchWeapon)
				{
					Character->SelectWeaponSlot(1 - Slot);
					TestTrue(TEXT("Another gun equipped before collision"), Character->GetEquippedWeapon() != Weapon);
				}
				for (int32 Frame = 0; Frame < 30 && Impacts.Effects.Num() == BeforeEffects; ++Frame)
				{
					Fixture.WeaponStep(1.0f / 120);
				}
				if (!TestEqual(TEXT("Actual swept collision creates one snapshotted burst"),
					Impacts.Effects.Num(), BeforeEffects + 1)) { return false; }
				AActor* Effect = Impacts.Effects.Last().Get();
				if (!TestNotNull(TEXT("Live snapshotted fire burst"), Effect)) { return false; }
				TestTrue(TEXT("Actual hit uses fired ammo, not current ammo or equipped gun"),
					Effect->IsA(Impacts.EffectClass)
					&& Effect->GetActorScale3D().Equals(FVector(ExpectedScale), 0.0001f));
				TestTrue(TEXT("Burst came from the real wall surface"),
					FMath::IsNearlyEqual(Effect->GetActorLocation().X,
						Wall->GetComponentLocation().X - Wall->GetScaledBoxExtent().X - 1, 0.1));
				TestFalse(TEXT("Snapshotted burst is collision-free"), Effect->GetActorEnableCollision());
				TestEqual(TEXT("In-flight changes leave Blueprint defaults unchanged"),
					Scale->GetPropertyValue_InContainer(Defaults), 0.05f);
				AddInfo(FString::Printf(TEXT("Snapshot slot=%d round=%d firedExplosive=%d switchedGun=%d actualScale=%.2f"),
					Slot, Round, bExplosive, bSwitchWeapon, Effect->GetActorScale3D().X));
				if (IsValid(Bullet)) { Bullet->Destroy(); }
				if (bSwitchWeapon) { Character->SelectWeaponSlot(Slot); }
			}
		}
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
