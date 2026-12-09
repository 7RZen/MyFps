#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/GameStateBase.h"
#include "MyFpsNetworkGameMode.generated.h"

class AShooterCharacter;

/** PlayerArray is the replicated multiplayer roster, including late joiners. No teams. */
UCLASS()
class MYFPS_API AMyFpsNetworkGameState : public AGameStateBase
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintPure, Category="Network")
	int32 GetPlayerLimit() const { return 8; }
};

/**
 * Explicit opt-in URL: ?game=/Script/MyFps.MyFpsNetworkGameMode
 * Does not replace the standalone Blueprint GameMode or choose/change a map.
 * Showcase server URL (command-line map argument, or ServerTravel destination):
 * /Game/Fab/JustBStudios/1850sPostOffice/Levels/L_Showcase?game=/Script/MyFps.MyFpsNetworkGameMode
 * For listen hosting append ?listen. Clients use `open <server-address>` on the chosen net driver.
 * Steam host/find/join/session ownership belongs to UMyFpsOnlineGameInstance, not this mode.
 * Network player spawns opt into server-configured native movement prediction before FinishSpawning.
 */
UCLASS()
class MYFPS_API AMyFpsNetworkGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	static constexpr int32 PlayerLimit = 8;
	AMyFpsNetworkGameMode();
	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId,
		FString& ErrorMessage) override;
	virtual APlayerController* Login(UPlayer* NewPlayer, ENetRole InRemoteRole, const FString& Portal,
		const FString& Options, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage) override;
	virtual void Logout(AController* Exiting) override;
	virtual void RestartPlayer(AController* NewPlayer) override;

	/** Called by the authoritative dead pawn after its existing death delay, never by an RPC. */
	void RespawnPlayer(AShooterCharacter* DeadPawn);

protected:
	virtual void EndPlay(EEndPlayReason::Type EndPlayReason) override;
	virtual AActor* ChoosePlayerStart_Implementation(AController* Player) override;
	virtual APawn* SpawnDefaultPawnAtTransform_Implementation(AController* NewPlayer, const FTransform& SpawnTransform) override;
	virtual void FailedToRestartPlayer(AController* NewPlayer) override;

private:
	int32 CountConnections() const;
	void RetryRespawns();
	UFUNCTION()
	void HandlePlayerPawnDestroyed(AActor* Pawn);

	TMap<TWeakObjectPtr<AController>, int32> PendingRespawns;
	TMap<TWeakObjectPtr<APawn>, TWeakObjectPtr<APlayerController>> PlayerPawns;
	FTimerHandle RespawnRetryTimer;
};
