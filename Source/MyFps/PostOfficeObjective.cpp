#include "PostOfficeObjective.h"
#include "MyFps.h"
#include "Variant_Shooter/AI/ShooterNPC.h"
#include "Variant_Shooter/ShooterCharacter.h"
#include "Blueprint/WidgetTree.h"
#include "Components/SceneComponent.h"
#include "Components/TextBlock.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Level.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "TimerManager.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/PlayerState.h"

#define LOCTEXT_NAMESPACE "PostOfficeObjective"

namespace PostOfficeObjective
{
	const FName GuardTag(TEXT("PostOfficeGuard"));
	const FName PlayerTag(TEXT("Player"));
}

void UPostOfficeObjectiveWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetIsFocusable(false);
	SetVisibility(ESlateVisibility::HitTestInvisible);
	StatusText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("ObjectiveStatus"));
	WidgetTree->RootWidget = StatusText;
	StatusText->SetJustification(ETextJustify::Left);
	StatusText->SetColorAndOpacity(FSlateColor(FLinearColor::White));
	StatusText->SetShadowColorAndOpacity(FLinearColor::Black);
	StatusText->SetShadowOffset(FVector2D(1, 1));
}

void UPostOfficeObjectiveWidget::SetStatusText(const FText& Text)
{
	if (StatusText && !StatusText->GetText().EqualTo(Text))
	{
		StatusText->SetText(Text);
	}
}

APostOfficeObjective::APostOfficeObjective()
{
	PrimaryActorTick.bCanEverTick = false;
	bReplicates = true;
	bAlwaysRelevant = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("ObjectiveRoot"));
}

void APostOfficeObjective::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(APostOfficeObjective, RemainingGuards);
	DOREPLIFETIME(APostOfficeObjective, Status);
	DOREPLIFETIME(APostOfficeObjective, PlayerRoster);
	DOREPLIFETIME(APostOfficeObjective, LivingPlayers);
}

void APostOfficeObjective::OnRep_Status()
{
	PublishStatus();
}

void APostOfficeObjective::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	if (!GetWorld()->IsGameWorld()) { return; }

	// Install before BeginPlay/player spawning, not after the first viewport retry.
	// Possession supplies the tag synchronously, before normal AI perception ticks.
	ActorSpawnedHandle = GetWorld()->AddOnActorSpawnedHandler(
		FOnActorSpawned::FDelegate::CreateUObject(this, &APostOfficeObjective::HandleActorSpawned));
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		BindPlayerController(It->Get());
	}
}

void APostOfficeObjective::BeginPlay()
{
	Super::BeginPlay();
	if (HasAuthority()) { InitializeGuardRoster(); }
	if (bPlayerDefeatedBeforeBeginPlay) { MarkPlayerDefeated(); }
	RequestWidgetAttachment();
}

bool APostOfficeObjective::CanHandleGameplayEvent() const
{
	return !bEndingPlay && GetWorld() && !GetWorld()->bIsTearingDown;
}

void APostOfficeObjective::InitializeGuardRoster()
{
	if (!HasAuthority()) { return; }
	bool bInvalidRoster = false;
	for (AActor* Actor : GetLevel()->Actors)
	{
		if (!Actor || !Actor->ActorHasTag(PostOfficeObjective::GuardTag)) { continue; }
		AShooterNPC* Guard = Cast<AShooterNPC>(Actor);
		if (!IsValid(Guard) || Guard->IsActorBeingDestroyed()
			|| !FMath::IsFinite(Guard->CurrentHP) || Guard->CurrentHP <= 0.0f)
		{
			bInvalidRoster = true;
			UE_LOG(LogMyFps, Error, TEXT("%s: tagged guard %s is not a living ShooterNPC; objective cannot complete."),
				*GetName(), *GetNameSafe(Actor));
			continue;
		}
		if (!LivingGuardRoster.Contains(Guard))
		{
			LivingGuardRoster.Add(Guard);
			Guard->OnPawnDeath.AddUniqueDynamic(this, &APostOfficeObjective::HandleGuardDeath);
			Guard->OnEndPlay.AddUniqueDynamic(this, &APostOfficeObjective::HandleGuardEndPlay);
		}
	}
	RemainingGuards = LivingGuardRoster.Num();
	if (RemainingGuards == 0)
	{
		bInvalidRoster = true;
		UE_LOG(LogMyFps, Error, TEXT("%s: no living PostOfficeGuard NPCs in its ULevel; objective cannot complete."),
			*GetName());
	}
	Status = bInvalidRoster ? EPostOfficeObjectiveStatus::InvalidRoster : EPostOfficeObjectiveStatus::InProgress;
	PublishStatus();
}

void APostOfficeObjective::UnbindGuard(AShooterNPC* Guard)
{
	if (!Guard) { return; }
	Guard->OnPawnDeath.RemoveDynamic(this, &APostOfficeObjective::HandleGuardDeath);
	Guard->OnEndPlay.RemoveDynamic(this, &APostOfficeObjective::HandleGuardEndPlay);
}

void APostOfficeObjective::HandleGuardDeath()
{
	if (!HasAuthority() || !CanHandleGameplayEvent()) { return; }
	bool bChanged = false;
	// OnPawnDeath has no sender. Reconcile only the fixed roster, never all NPCs
	// and never blindly decrement. Duplicate broadcasts therefore do nothing.
	for (auto It = LivingGuardRoster.CreateIterator(); It; ++It)
	{
		AShooterNPC* Guard = It->Get();
		const bool bLost = !IsValid(Guard) || Guard->IsActorBeingDestroyed()
			|| !FMath::IsFinite(Guard->CurrentHP);
		if (bLost || Guard->CurrentHP <= 0.0f)
		{
			if (bLost)
			{
				UE_LOG(LogMyFps, Error, TEXT("%s: roster guard %s became invalid without an observed death."),
					*GetName(), *GetNameSafe(Guard));
				if (Status == EPostOfficeObjectiveStatus::InProgress)
				{
					Status = EPostOfficeObjectiveStatus::InvalidRoster;
				}
			}
			UnbindGuard(Guard);
			It.RemoveCurrent();
			bChanged = true;
		}
	}
	if (!bChanged) { return; }
	RemainingGuards = LivingGuardRoster.Num();
	if (RemainingGuards == 0 && Status == EPostOfficeObjectiveStatus::InProgress)
	{
		Status = EPostOfficeObjectiveStatus::Secured;
	}
	PublishStatus(); // Last death changes the text synchronously, before corpse destruction.
}

void APostOfficeObjective::HandleGuardEndPlay(AActor* Actor, EEndPlayReason::Type EndPlayReason)
{
	if (!HasAuthority()) { return; }
	AShooterNPC* Guard = Cast<AShooterNPC>(Actor);
	if (!LivingGuardRoster.Remove(Guard)) { return; }
	UnbindGuard(Guard);
	if (!CanHandleGameplayEvent()
		|| (EndPlayReason != EEndPlayReason::Destroyed && EndPlayReason != EEndPlayReason::RemovedFromWorld))
	{
		return; // World/editor shutdown must never become victory or failure.
	}
	RemainingGuards = LivingGuardRoster.Num();
	if (Status == EPostOfficeObjectiveStatus::InProgress)
	{
		Status = EPostOfficeObjectiveStatus::InvalidRoster;
	}
	UE_LOG(LogMyFps, Error, TEXT("%s: roster guard %s ended play before an observed death; not a kill."),
		*GetName(), *GetNameSafe(Actor));
	PublishStatus();
}

void APostOfficeObjective::HandleActorSpawned(AActor* Actor)
{
	if (!CanHandleGameplayEvent()) { return; }
	if (APlayerController* Controller = Cast<APlayerController>(Actor))
	{
		BindPlayerController(Controller);
		if (HasActorBegunPlay()) { RequestWidgetAttachment(); }
	}
}

void APostOfficeObjective::BindPlayerController(APlayerController* Controller)
{
	if (!IsValid(Controller) || Controller->IsActorBeingDestroyed() || Controller->GetWorld() != GetWorld()) { return; }
	if (GetNetMode() != NM_Standalone)
	{
		if (!HasAuthority()) { return; } // Clients display replicated state, never construct gameplay rosters.
		NetworkControllers.Add(Controller);
		Controller->OnPossessedPawnChanged.AddUniqueDynamic(this, &APostOfficeObjective::HandlePossessedPawnChanged);
		Controller->OnEndPlay.AddUniqueDynamic(this, &APostOfficeObjective::HandleNetworkControllerEndPlay);
		ReconcileNetworkPlayers();
		return;
	}
	if (BoundPlayerController.Get() != Controller)
	{
		if (APlayerController* Previous = BoundPlayerController.Get())
		{
			Previous->OnPossessedPawnChanged.RemoveDynamic(this, &APostOfficeObjective::HandlePossessedPawnChanged);
		}
		UnregisterPlayerPawn();
		RemoveObjectiveWidget();
		BoundPlayerController = Controller;
		Controller->OnPossessedPawnChanged.AddUniqueDynamic(this, &APostOfficeObjective::HandlePossessedPawnChanged);
	}
	RegisterPlayerPawn(Controller->GetPawn());
}

void APostOfficeObjective::RemoveNetworkPawn(APawn* Pawn)
{
	const bool* AddedTag = NetworkPawns.Find(Pawn);
	if (!AddedTag) { return; }
	if (Pawn)
	{
		Pawn->OnEndPlay.RemoveDynamic(this, &APostOfficeObjective::HandlePlayerEndPlay);
		if (AShooterCharacter* Character = Cast<AShooterCharacter>(Pawn))
		{
			Character->OnDamaged.RemoveDynamic(this, &APostOfficeObjective::HandlePlayerDamage);
		}
		if (*AddedTag) { Pawn->Tags.Remove(PostOfficeObjective::PlayerTag); }
	}
	NetworkPawns.Remove(Pawn);
}

void APostOfficeObjective::ReconcileNetworkPlayers()
{
	if (!HasAuthority() || bEndingPlay) { return; }
	TSet<TWeakObjectPtr<APawn>> PossessedPawns;
	PlayerRoster.Reset();
	LivingPlayers = 0;
	for (auto It = NetworkControllers.CreateIterator(); It; ++It)
	{
		APlayerController* PC = It->Get();
		if (!IsValid(PC) || PC->IsActorBeingDestroyed()) { It.RemoveCurrent(); continue; }
		if (APlayerState* State = PC->GetPlayerState<APlayerState>()) { PlayerRoster.AddUnique(State); }
		APawn* Pawn = PC->GetPawn();
		if (!IsValid(Pawn) || Pawn->IsActorBeingDestroyed()) { continue; }
		PossessedPawns.Add(Pawn);
		if (!NetworkPawns.Contains(Pawn))
		{
			NetworkPawns.Add(Pawn, !Pawn->ActorHasTag(PostOfficeObjective::PlayerTag));
			Pawn->Tags.AddUnique(PostOfficeObjective::PlayerTag);
			Pawn->OnEndPlay.AddUniqueDynamic(this, &APostOfficeObjective::HandlePlayerEndPlay);
			if (AShooterCharacter* Character = Cast<AShooterCharacter>(Pawn))
			{
				Character->OnDamaged.AddUniqueDynamic(this, &APostOfficeObjective::HandlePlayerDamage);
			}
		}
		const AShooterCharacter* Character = Cast<AShooterCharacter>(Pawn);
		if (!Character || !Character->HasActorBegunPlay() || !Character->IsDead()) { ++LivingPlayers; }
	}
	TArray<TWeakObjectPtr<APawn>> PreviousPawns;
	NetworkPawns.GetKeys(PreviousPawns);
	for (const TWeakObjectPtr<APawn>& Pawn : PreviousPawns)
	{
		if (!Pawn.IsValid()) { NetworkPawns.Remove(Pawn); }
		else if (!PossessedPawns.Contains(Pawn)) { RemoveNetworkPawn(Pawn.Get()); }
	}
	ForceNetUpdate();
}

void APostOfficeObjective::HandleNetworkControllerEndPlay(AActor* Actor, EEndPlayReason::Type EndPlayReason)
{
	if (APlayerController* PC = Cast<APlayerController>(Actor))
	{
		PC->OnPossessedPawnChanged.RemoveDynamic(this, &APostOfficeObjective::HandlePossessedPawnChanged);
		PC->OnEndPlay.RemoveDynamic(this, &APostOfficeObjective::HandleNetworkControllerEndPlay);
		NetworkControllers.Remove(PC);
	}
	ReconcileNetworkPlayers();
}

void APostOfficeObjective::RegisterPlayerPawn(APawn* Pawn)
{
	if (!IsValid(Pawn) || Pawn->IsActorBeingDestroyed() || RegisteredPlayerPawn.Get() == Pawn) { return; }
	UnregisterPlayerPawn();
	bAddedPlayerTag = !Pawn->ActorHasTag(PostOfficeObjective::PlayerTag);
	Pawn->Tags.AddUnique(PostOfficeObjective::PlayerTag);
	RegisteredPlayerPawn = Pawn;
	Pawn->OnEndPlay.AddUniqueDynamic(this, &APostOfficeObjective::HandlePlayerEndPlay);
	if (AShooterCharacter* Character = Cast<AShooterCharacter>(Pawn))
	{
		Character->OnDamaged.AddUniqueDynamic(this, &APostOfficeObjective::HandlePlayerDamage);
		// ShooterCharacter initializes HP in BeginPlay; pre-BeginPlay HP == 0 is not death.
		if (Character->HasActorBegunPlay() && Character->IsDead()) { MarkPlayerDefeated(); }
	}
}

void APostOfficeObjective::UnregisterPlayerPawn()
{
	if (APawn* Pawn = RegisteredPlayerPawn.Get())
	{
		Pawn->OnEndPlay.RemoveDynamic(this, &APostOfficeObjective::HandlePlayerEndPlay);
		if (AShooterCharacter* Character = Cast<AShooterCharacter>(Pawn))
		{
			Character->OnDamaged.RemoveDynamic(this, &APostOfficeObjective::HandlePlayerDamage);
		}
		if (bAddedPlayerTag) { Pawn->Tags.Remove(PostOfficeObjective::PlayerTag); }
	}
	RegisteredPlayerPawn.Reset();
	bAddedPlayerTag = false;
}

void APostOfficeObjective::HandlePossessedPawnChanged(APawn* OldPawn, APawn* NewPawn)
{
	if (!CanHandleGameplayEvent()) { return; }
	if (GetNetMode() != NM_Standalone) { ReconcileNetworkPlayers(); return; }
	if (OldPawn != NewPawn)
	{
		const AShooterCharacter* OldCharacter = Cast<AShooterCharacter>(OldPawn);
		if (OldPawn && (OldPawn->IsActorBeingDestroyed()
			|| (OldCharacter && OldCharacter->HasActorBegunPlay() && OldCharacter->IsDead())))
		{
			MarkPlayerDefeated();
		}
		UnregisterPlayerPawn();
	}
	RegisterPlayerPawn(NewPawn);
	if (HasActorBegunPlay()) { RequestWidgetAttachment(); }
}

void APostOfficeObjective::HandlePlayerDamage(float LifePercent)
{
	if (GetNetMode() != NM_Standalone) { ReconcileNetworkPlayers(); return; }
	if (!CanHandleGameplayEvent() || LifePercent > 0.0f) { return; }
	const AShooterCharacter* Character = Cast<AShooterCharacter>(RegisteredPlayerPawn.Get());
	if (Character && Character->HasActorBegunPlay() && Character->IsDead())
	{
		MarkPlayerDefeated();
	}
}

void APostOfficeObjective::HandlePlayerEndPlay(AActor* Actor, EEndPlayReason::Type EndPlayReason)
{
	if (GetNetMode() != NM_Standalone)
	{
		RemoveNetworkPawn(Cast<APawn>(Actor));
		ReconcileNetworkPlayers();
		return;
	}
	if (CanHandleGameplayEvent() && EndPlayReason == EEndPlayReason::Destroyed) { MarkPlayerDefeated(); }
	UnregisterPlayerPawn();
}

void APostOfficeObjective::MarkPlayerDefeated()
{
	if (!HasAuthority() || GetNetMode() != NM_Standalone) { return; }
	if (!CanHandleGameplayEvent() || Status == EPostOfficeObjectiveStatus::Secured) { return; }
	if (Status == EPostOfficeObjectiveStatus::Initializing)
	{
		bPlayerDefeatedBeforeBeginPlay = true;
		return;
	}
	if (Status != EPostOfficeObjectiveStatus::PlayerDefeated)
	{
		Status = EPostOfficeObjectiveStatus::PlayerDefeated;
		PublishStatus(); // Terminal until level restart, even if a replacement pawn is supplied.
	}
}

FText APostOfficeObjective::GetStatusText() const
{
	switch (Status)
	{
	case EPostOfficeObjectiveStatus::Secured:
		return LOCTEXT("Secured", "Post office secured");
	case EPostOfficeObjectiveStatus::InvalidRoster:
		return FText::Format(LOCTEXT("Invalid",
			"Clear the post office\nGuards remaining: {0}\nObjective unavailable: check guard setup"),
			FText::AsNumber(RemainingGuards));
	case EPostOfficeObjectiveStatus::PlayerDefeated:
		return FText::Format(LOCTEXT("Defeated", "Clear the post office\nGuards remaining: {0}\nRestart the level"),
			FText::AsNumber(RemainingGuards));
	case EPostOfficeObjectiveStatus::InProgress:
		return FText::Format(LOCTEXT("Active", "Clear the post office\nGuards remaining: {0}"),
			FText::AsNumber(RemainingGuards));
	default:
		return LOCTEXT("Initializing", "Clear the post office\nWaiting for guards");
	}
}

void APostOfficeObjective::PublishStatus()
{
	if (HasAuthority()) { ForceNetUpdate(); }
	if (ObjectiveWidget) { ObjectiveWidget->SetStatusText(GetStatusText()); }
}

void APostOfficeObjective::RequestWidgetAttachment()
{
	if (!CanHandleGameplayEvent() || GetNetMode() == NM_DedicatedServer) { return; }
	TryAttachWidget();
	if (!ObjectiveWidget && !bWidgetCreationFailed && !GetWorld()->GetTimerManager().IsTimerActive(WidgetAttachmentTimer))
	{
		WidgetAttachmentAttemptsLeft = 100;
		GetWorld()->GetTimerManager().SetTimer(WidgetAttachmentTimer, this,
			&APostOfficeObjective::RetryWidgetAttachment, 0.1f, true);
	}
}

void APostOfficeObjective::RetryWidgetAttachment()
{
	if (!CanHandleGameplayEvent()) { return; }
	TryAttachWidget();
	if (!ObjectiveWidget && !bWidgetCreationFailed && --WidgetAttachmentAttemptsLeft <= 0)
	{
		GetWorld()->GetTimerManager().ClearTimer(WidgetAttachmentTimer);
		UE_LOG(LogMyFps, Warning, TEXT("%s: HUD not attached after 10s: no ready local player/viewport. "
			"Objective remains active; controller/pawn lifecycle changes will retry."), *GetName());
	}
}

void APostOfficeObjective::TryAttachWidget()
{
	APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	BindPlayerController(Controller); // Register the pawn even when rendering is not ready.
	ULocalPlayer* Player = Controller && Controller->IsLocalPlayerController() ? Controller->GetLocalPlayer() : nullptr;
	if (!IsValid(Controller) || Controller->IsActorBeingDestroyed() || !Controller->IsLocalPlayerController()
		|| !Player || !Player->ViewportClient || !Player->ViewportClient->Viewport)
	{
		return;
	}
	if (ObjectiveWidget && ObjectiveWidget->GetOwningPlayer() != Controller) { RemoveObjectiveWidget(); }
	if (ObjectiveWidget || bWidgetCreationFailed) { return; }
	ObjectiveWidget = CreateWidget<UPostOfficeObjectiveWidget>(Controller, UPostOfficeObjectiveWidget::StaticClass());
	if (!ObjectiveWidget)
	{
		bWidgetCreationFailed = true;
		GetWorld()->GetTimerManager().ClearTimer(WidgetAttachmentTimer);
		UE_LOG(LogMyFps, Error, TEXT("%s: could not create objective widget."), *GetName());
		return;
	}
	ObjectiveWidget->SetStatusText(GetStatusText()); // Before first desired-size pass.
	if (!ObjectiveWidget->AddToPlayerScreen())
	{
		bWidgetCreationFailed = true;
		RemoveObjectiveWidget();
		GetWorld()->GetTimerManager().ClearTimer(WidgetAttachmentTimer);
		UE_LOG(LogMyFps, Error, TEXT("%s: could not attach objective widget to player screen."), *GetName());
		return;
	}
	ObjectiveWidget->SetPositionInViewport(FVector2D(24, 24), false);
	// UE 5.8 resets anchors in SetPositionInViewport; always set them afterwards.
	ObjectiveWidget->SetAnchorsInViewport(FAnchors(0.0f, 0.0f));
	ObjectiveWidget->SetAlignmentInViewport(FVector2D::ZeroVector);
	GetWorld()->GetTimerManager().ClearTimer(WidgetAttachmentTimer);
}

void APostOfficeObjective::RemoveObjectiveWidget()
{
	if (ObjectiveWidget) { ObjectiveWidget->RemoveFromParent(); }
	ObjectiveWidget = nullptr;
}

void APostOfficeObjective::EndPlay(EEndPlayReason::Type EndPlayReason)
{
	bEndingPlay = true;
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(WidgetAttachmentTimer);
		World->RemoveOnActorSpawnedHandler(ActorSpawnedHandle);
	}
	if (APlayerController* Controller = BoundPlayerController.Get())
	{
		Controller->OnPossessedPawnChanged.RemoveDynamic(this, &APostOfficeObjective::HandlePossessedPawnChanged);
	}
	BoundPlayerController.Reset();
	UnregisterPlayerPawn();
	for (const TWeakObjectPtr<APlayerController>& WeakController : NetworkControllers)
	{
		if (APlayerController* PC = WeakController.Get())
		{
			PC->OnPossessedPawnChanged.RemoveDynamic(this, &APostOfficeObjective::HandlePossessedPawnChanged);
			PC->OnEndPlay.RemoveDynamic(this, &APostOfficeObjective::HandleNetworkControllerEndPlay);
		}
	}
	NetworkControllers.Reset();
	TArray<TWeakObjectPtr<APawn>> Pawns;
	NetworkPawns.GetKeys(Pawns);
	for (const TWeakObjectPtr<APawn>& Pawn : Pawns)
	{
		if (Pawn.IsValid()) { RemoveNetworkPawn(Pawn.Get()); }
	}
	NetworkPawns.Reset();
	for (const TWeakObjectPtr<AShooterNPC>& Guard : LivingGuardRoster) { UnbindGuard(Guard.Get()); }
	LivingGuardRoster.Reset();
	RemoveObjectiveWidget();
	Super::EndPlay(EndPlayReason);
}

#undef LOCTEXT_NAMESPACE
