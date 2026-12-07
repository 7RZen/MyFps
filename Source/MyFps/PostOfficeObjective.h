#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "GameFramework/Actor.h"
#include "PostOfficeObjective.generated.h"

class APawn;
class APlayerController;
class AShooterNPC;
class UTextBlock;

UENUM(BlueprintType)
enum class EPostOfficeObjectiveStatus : uint8
{
	Initializing,
	InProgress,
	Secured,
	InvalidRoster,
	PlayerDefeated
};

/** Native, passive text; no widget asset, input bindings, or per-frame status polling. */
UCLASS(NotBlueprintable)
class MYFPS_API UPostOfficeObjectiveWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	void SetStatusText(const FText& Text);

protected:
	virtual void NativeOnInitialized() override;

private:
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> StatusText;
};

/**
 * Single-player only. Place exactly one in Lvl_PostOffice, in the same ULevel as its guards.
 * Snapshots living AShooterNPC actors tagged PostOfficeGuard at BeginPlay.
 * Late spawns are not reinforcements; removing a living roster member is an error.
 * Also registers player pawns for the existing StateTree's Player-tag sensing.
 */
UCLASS()
class MYFPS_API APostOfficeObjective : public AActor
{
	GENERATED_BODY()

public:
	APostOfficeObjective();

	/** Living members of the initial roster; consult status if a member was lost. */
	UFUNCTION(BlueprintPure, Category="Post Office|Objective")
	int32 GetRemainingGuards() const { return RemainingGuards; }

	UFUNCTION(BlueprintPure, Category="Post Office|Objective")
	EPostOfficeObjectiveStatus GetStatus() const { return Status; }

	UFUNCTION(BlueprintPure, Category="Post Office|Objective")
	bool IsCompleted() const { return Status == EPostOfficeObjectiveStatus::Secured; }

	/** Exactly the text presented by this level-local HUD. */
	UFUNCTION(BlueprintPure, Category="Post Office|Objective")
	FText GetStatusText() const;

protected:
	virtual void PostInitializeComponents() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(EEndPlayReason::Type EndPlayReason) override;

private:
	void InitializeGuardRoster();
	void UnbindGuard(AShooterNPC* Guard);
	void PublishStatus();
	void MarkPlayerDefeated();
	bool CanHandleGameplayEvent() const;

	UFUNCTION()
	void HandleGuardDeath();

	UFUNCTION()
	void HandleGuardEndPlay(AActor* Actor, EEndPlayReason::Type EndPlayReason);

	void HandleActorSpawned(AActor* Actor);
	void BindPlayerController(APlayerController* Controller);
	void RegisterPlayerPawn(APawn* Pawn);
	void UnregisterPlayerPawn();

	UFUNCTION()
	void HandlePossessedPawnChanged(APawn* OldPawn, APawn* NewPawn);

	UFUNCTION()
	void HandlePlayerDamage(float LifePercent);

	UFUNCTION()
	void HandlePlayerEndPlay(AActor* Actor, EEndPlayReason::Type EndPlayReason);

	void RequestWidgetAttachment();
	void RetryWidgetAttachment();
	void TryAttachWidget();
	void RemoveObjectiveWidget();

	UPROPERTY(Transient)
	int32 RemainingGuards = 0;

	UPROPERTY(Transient)
	EPostOfficeObjectiveStatus Status = EPostOfficeObjectiveStatus::Initializing;

	UPROPERTY(Transient)
	TObjectPtr<UPostOfficeObjectiveWidget> ObjectiveWidget;

	TSet<TWeakObjectPtr<AShooterNPC>> LivingGuardRoster;
	TWeakObjectPtr<APlayerController> BoundPlayerController;
	TWeakObjectPtr<APawn> RegisteredPlayerPawn;
	FDelegateHandle ActorSpawnedHandle;
	FTimerHandle WidgetAttachmentTimer;
	int32 WidgetAttachmentAttemptsLeft = 0;
	/** Remove the Player tag only when this objective supplied it. */
	bool bAddedPlayerTag = false;
	bool bWidgetCreationFailed = false;
	bool bEndingPlay = false;
	bool bPlayerDefeatedBeforeBeginPlay = false;
};
