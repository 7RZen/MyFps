#include "MyFpsNetworkGameMode.h"
#include "MyFpsOnlineGameInstance.h"
#include "ArmedFpsCharacter.h"
#include "MyFpsCharacterMovementComponent.h"
#include "MyFps.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameSession.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/PlayerState.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"

AMyFpsNetworkGameMode::AMyFpsNetworkGameMode()
{
	GameStateClass = AMyFpsNetworkGameState::StaticClass();
	// Reuse the saved default mode's pawn/controller/HUD choices, including Quantum and native input layers.
	static ConstructorHelpers::FClassFinder<AGameModeBase> DefaultMode(
		TEXT("/Game/FirstPerson/Blueprints/BP_FirstPersonGameMode"));
	if (DefaultMode.Succeeded())
	{
		const AGameModeBase* Defaults = DefaultMode.Class->GetDefaultObject<AGameModeBase>();
		DefaultPawnClass = Defaults->DefaultPawnClass;
		PlayerControllerClass = Defaults->PlayerControllerClass;
		HUDClass = Defaults->HUDClass;
	}
	else
	{
		DefaultPawnClass = nullptr;
		UE_LOG(LogMyFps, Error, TEXT("Network mode could not load BP_FirstPersonGameMode defaults."));
	}
}

void AMyFpsNetworkGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);
	if (GameSession) { GameSession->MaxPlayers = PlayerLimit; }
	if (!DefaultPawnClass || !DefaultPawnClass->IsChildOf(AArmedFpsCharacter::StaticClass()))
	{
		ErrorMessage = TEXT("Network mode requires the saved armed first-person pawn.");
		UE_LOG(LogMyFps, Error, TEXT("%s"), *ErrorMessage);
	}
	if (ErrorMessage.IsEmpty() && GetNetMode() == NM_DedicatedServer)
	{
		if (UMyFpsOnlineGameInstance* Online = Cast<UMyFpsOnlineGameInstance>(GetGameInstance()))
		{
			// Registration is asynchronous; the GameInstance logs and publishes the actual create/start result.
			Online->RegisterDedicatedServer(this);
		}
		else
		{
			UE_LOG(LogMyFps, Error, TEXT("Dedicated session registration requires /Script/MyFps.MyFpsOnlineGameInstance. "
				"Check the selected GameInstance; this server is NOT advertised on Steam."));
		}
	}
}

int32 AMyFpsNetworkGameMode::CountConnections() const
{
	int32 Count = 0;
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		if (IsValid(It->Get()) && !It->Get()->IsActorBeingDestroyed()) { ++Count; }
	}
	return Count; // Includes spectators and controllers waiting for possession.
}

void AMyFpsNetworkGameMode::PreLogin(const FString& Options, const FString& Address,
	const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage)
{
	Super::PreLogin(Options, Address, UniqueId, ErrorMessage);
	if (ErrorMessage.IsEmpty() && CountConnections() >= PlayerLimit) { ErrorMessage = TEXT("Server full (8 players)."); }
}

APlayerController* AMyFpsNetworkGameMode::Login(UPlayer* NewPlayer, ENetRole InRemoteRole,
	const FString& Portal, const FString& Options, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage)
{
	// Recheck at allocation, not only PreLogin: several handshakes may pass PreLogin together.
	if (CountConnections() >= PlayerLimit)
	{
		ErrorMessage = TEXT("Server full (8 players).");
		return nullptr;
	}
	return Super::Login(NewPlayer, InRemoteRole, Portal, Options, UniqueId, ErrorMessage);
}

AActor* AMyFpsNetworkGameMode::ChoosePlayerStart_Implementation(AController* Player)
{
	// Prefer the most distant authored start from living pawns. RestartPlayer still performs collision checks.
	APlayerStart* Best = nullptr;
	double BestDistance = -1.0;
	UClass* PawnClass = GetDefaultPawnClassForController(Player);
	APawn* PawnToFit = PawnClass ? PawnClass->GetDefaultObject<APawn>() : nullptr;
	for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
	{
		if (!PawnToFit || GetWorld()->EncroachingBlockingGeometry(PawnToFit, It->GetActorLocation(), It->GetActorRotation()))
		{
			continue;
		}
		double Nearest = TNumericLimits<double>::Max();
		for (FConstPlayerControllerIterator PC = GetWorld()->GetPlayerControllerIterator(); PC; ++PC)
		{
			const APawn* Pawn = PC->IsValid() ? PC->Get()->GetPawn() : nullptr;
			const AShooterCharacter* Shooter = Cast<AShooterCharacter>(Pawn);
			if (IsValid(Pawn) && (!Shooter || !Shooter->IsDead()))
			{
				Nearest = FMath::Min(Nearest, FVector::DistSquared(It->GetActorLocation(), Pawn->GetActorLocation()));
			}
		}
		if (Nearest > BestDistance) { Best = *It; BestDistance = Nearest; }
	}
	return Best ? Best : Super::ChoosePlayerStart_Implementation(Player);
}

APawn* AMyFpsNetworkGameMode::SpawnDefaultPawnAtTransform_Implementation(AController* NewPlayer, const FTransform& SpawnTransform)
{
	UClass* PawnClass = GetDefaultPawnClassForController(NewPlayer);
	if (!PawnClass) { return nullptr; }
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding;
	Params.bDeferConstruction = GetNetMode() != NM_Standalone;
	APawn* Pawn = GetWorld()->SpawnActor<APawn>(PawnClass, SpawnTransform, Params);
	if (Pawn && Params.bDeferConstruction)
	{
		AMyFpsCharacter* FpsPawn = Cast<AMyFpsCharacter>(Pawn);
		if (!FpsPawn)
		{
			UE_LOG(LogMyFps, Error, TEXT("Network spawn requires AMyFpsCharacter movement prediction; rejecting %s."),
				*GetNameSafe(PawnClass));
			Pawn->Destroy();
			return nullptr;
		}
		FpsPawn->GetFpsCharacterMovement()->ConfigureNetworkMovement();
		// FinishSpawning applies the authored root transform and then native spawn collision adjustment.
		Pawn->FinishSpawning(SpawnTransform);
		if (!IsValid(Pawn) || Pawn->IsActorBeingDestroyed()) { return nullptr; }
	}
	return Pawn;
}

void AMyFpsNetworkGameMode::RestartPlayer(AController* NewPlayer)
{
	if (!HasAuthority() || !IsValid(NewPlayer) || NewPlayer->IsActorBeingDestroyed() || NewPlayer->GetPawn()) { return; }
	const APlayerState* State = NewPlayer->GetPlayerState<APlayerState>();
	if (State && State->IsOnlyASpectator()) { return; }
	Super::RestartPlayer(NewPlayer);
	if (APawn* Pawn = NewPlayer->GetPawn())
	{
		Pawn->Tags.AddUnique(TEXT("Player")); // AI sensing works even on maps without an objective actor.
		if (APlayerController* PC = Cast<APlayerController>(NewPlayer))
		{
			PlayerPawns.Add(Pawn, PC);
			Pawn->OnDestroyed.AddUniqueDynamic(this, &AMyFpsNetworkGameMode::HandlePlayerPawnDestroyed);
		}
		PendingRespawns.Remove(NewPlayer);
	}
	else
	{
		// Engine returns early without FailedToRestartPlayer when a map has no PlayerStart.
		if (!PendingRespawns.Contains(NewPlayer)) { FailedToRestartPlayer(NewPlayer); }
	}
}

void AMyFpsNetworkGameMode::RespawnPlayer(AShooterCharacter* DeadPawn)
{
	if (!HasAuthority() || !IsValid(DeadPawn) || !DeadPawn->IsDead()) { return; }
	APlayerController* PC = Cast<APlayerController>(DeadPawn->GetController());
	if (!IsValid(PC) || PC->IsActorBeingDestroyed()) { DeadPawn->Destroy(); return; }
	// Unpossess before destruction so legacy OnDestroyed controller behavior cannot double-spawn.
	DeadPawn->OnDestroyed.RemoveDynamic(this, &AMyFpsNetworkGameMode::HandlePlayerPawnDestroyed);
	PlayerPawns.Remove(DeadPawn);
	PC->UnPossess();
	DeadPawn->Destroy();
	PC->StartSpot = nullptr; // Do not reuse the previous occupied start.
	RestartPlayer(PC);
}

void AMyFpsNetworkGameMode::HandlePlayerPawnDestroyed(AActor* Pawn)
{
	APawn* DestroyedPawn = Cast<APawn>(Pawn);
	const TWeakObjectPtr<APlayerController>* PreviousOwner = PlayerPawns.Find(DestroyedPawn);
	APlayerController* PC = PreviousOwner ? PreviousOwner->Get() : nullptr;
	PlayerPawns.Remove(DestroyedPawn);
	if (!HasAuthority() || GetWorld()->bIsTearingDown || !IsValid(PC) || PC->IsActorBeingDestroyed()) { return; }
	if (PC->GetPawn() == DestroyedPawn) { PC->UnPossess(); }
	if (!PC->GetPawn())
	{
		// Blueprint/external destruction must not strand a connected player or respawn from client code.
		PendingRespawns.FindOrAdd(PC, 0);
		if (!GetWorldTimerManager().IsTimerActive(RespawnRetryTimer))
		{
			GetWorldTimerManager().SetTimer(RespawnRetryTimer, this, &AMyFpsNetworkGameMode::RetryRespawns, 1.0f, true);
		}
	}
}

void AMyFpsNetworkGameMode::FailedToRestartPlayer(AController* NewPlayer)
{
	if (!HasAuthority() || GetWorld()->bIsTearingDown
		|| !IsValid(NewPlayer) || NewPlayer->IsActorBeingDestroyed()) { return; }
	Super::FailedToRestartPlayer(NewPlayer);
	const bool bAlreadyPending = PendingRespawns.Contains(NewPlayer);
	PendingRespawns.FindOrAdd(NewPlayer, 0);
	if (!GetWorldTimerManager().IsTimerActive(RespawnRetryTimer))
	{
		GetWorldTimerManager().SetTimer(RespawnRetryTimer, this, &AMyFpsNetworkGameMode::RetryRespawns, 1.0f, true);
	}
	if (!bAlreadyPending)
	{
		UE_LOG(LogMyFps, Warning, TEXT("Network spawn unavailable for %s; retrying authored PlayerStarts."), *GetNameSafe(NewPlayer));
	}
}

void AMyFpsNetworkGameMode::RetryRespawns()
{
	if (!HasAuthority() || GetWorld()->bIsTearingDown)
	{
		GetWorldTimerManager().ClearTimer(RespawnRetryTimer);
		PendingRespawns.Reset();
		return;
	}
	// RestartPlayer may call FailedToRestartPlayer; iterate a snapshot, not the live map.
	TArray<TWeakObjectPtr<AController>> Controllers;
	PendingRespawns.GetKeys(Controllers);
	for (const TWeakObjectPtr<AController>& Key : Controllers)
	{
		AController* Controller = Key.Get();
		int32* Attempts = PendingRespawns.Find(Key);
		if (!Attempts) { continue; }
		if (!IsValid(Controller) || Controller->IsActorBeingDestroyed() || Controller->GetPawn())
		{
			PendingRespawns.Remove(Key);
			continue;
		}
		// Never abandon a connected, unpossessed controller. The one-second timer bounds attempts;
		// wrap this diagnostic counter so a long-running blocked server cannot overflow it.
		if (++(*Attempts) >= 60)
		{
			UE_LOG(LogMyFps, Warning, TEXT("Network spawn still unavailable for %s; continuing retries. Supply clear PlayerStarts."),
				*Controller->GetName());
			*Attempts = 0;
		}
		Controller->StartSpot = nullptr;
		RestartPlayer(Controller);
	}
	if (PendingRespawns.IsEmpty()) { GetWorldTimerManager().ClearTimer(RespawnRetryTimer); }
}

void AMyFpsNetworkGameMode::Logout(AController* Exiting)
{
	PendingRespawns.Remove(Exiting);
	if (PendingRespawns.IsEmpty()) { GetWorldTimerManager().ClearTimer(RespawnRetryTimer); }
	for (auto It = PlayerPawns.CreateIterator(); It; ++It)
	{
		if (!It.Value().IsValid() || It.Value().Get() == Exiting)
		{
			if (APawn* Pawn = It.Key().Get())
			{
				Pawn->OnDestroyed.RemoveDynamic(this, &AMyFpsNetworkGameMode::HandlePlayerPawnDestroyed);
			}
			It.RemoveCurrent();
		}
	}
	Super::Logout(Exiting);
}

void AMyFpsNetworkGameMode::EndPlay(EEndPlayReason::Type EndPlayReason)
{
	GetWorldTimerManager().ClearTimer(RespawnRetryTimer);
	PendingRespawns.Reset();
	for (const auto& Entry : PlayerPawns)
	{
		if (APawn* Pawn = Entry.Key.Get())
		{
			Pawn->OnDestroyed.RemoveDynamic(this, &AMyFpsNetworkGameMode::HandlePlayerPawnDestroyed);
		}
	}
	PlayerPawns.Reset();
	Super::EndPlay(EndPlayReason);
}
