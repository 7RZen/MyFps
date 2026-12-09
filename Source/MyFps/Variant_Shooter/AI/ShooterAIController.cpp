// Copyright Epic Games, Inc. All Rights Reserved.


#include "Variant_Shooter/AI/ShooterAIController.h"
#include "ShooterNPC.h"
#include "Components/StateTreeAIComponent.h"
#include "Perception/AIPerceptionComponent.h"
#include "Perception/AISenseConfig_Sight.h"
#include "Perception/AISenseConfig_Hearing.h"
#include "Perception/AISense_Sight.h"
#include "Perception/AISense_Hearing.h"
#include "PostOfficePerception.h"
#include "MyFps.h"
#include "UObject/UObjectGlobals.h"
#include "Navigation/PathFollowingComponent.h"
#include "AI/Navigation/PathFollowingAgentInterface.h"
#include "ShooterCharacter.h"

AShooterAIController::AShooterAIController()
{
	// create the StateTree component
	StateTreeAI = CreateDefaultSubobject<UStateTreeAIComponent>(TEXT("StateTreeAI"));
	StateTreeAI->SetStartLogicAutomatically(false);

	// create the AI perception component. It will be configured in BP
	AIPerception = CreateDefaultSubobject<UAIPerceptionComponent>(TEXT("AIPerception"));

	// subscribe to the AI perception delegates
	AIPerception->OnTargetPerceptionUpdated.AddDynamic(this, &AShooterAIController::OnPerceptionUpdated);
	AIPerception->OnTargetPerceptionForgotten.AddDynamic(this, &AShooterAIController::OnPerceptionForgotten);
}

void AShooterAIController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	if (!HasAuthority()) { return; }

	RestoreTemplatePerception();
	if (UsesStrictPostOfficePerception())
	{
		ConfigurePostOfficePerception();
	}

	// ensure we're possessing an NPC
	if (AShooterNPC* NPC = Cast<AShooterNPC>(InPawn))
	{
		// add the team tag to the pawn
		NPC->Tags.Add(TeamTag);

		// subscribe to the pawn's OnDeath delegate
		NPC->OnPawnDeath.AddUniqueDynamic(this, &AShooterAIController::OnPawnDeath);

		// start AI logic
		StateTreeAI->StartLogic();
	}
}

bool AShooterAIController::UsesStrictPostOfficePerception() const
{
	return GetPawn() && GetPawn()->ActorHasTag(PostOfficePerception::GuardTag);
}

void AShooterAIController::ConfigurePostOfficePerception()
{
	UAISenseConfig_Sight* Sight = AIPerception->GetSenseConfig<UAISenseConfig_Sight>();
	if (Sight && Sight->GetSenseImplementation() == UAISense_Sight::StaticClass())
	{
		// Never mutate a Blueprint/CDO config or settings shared with another listener.
		UAISenseConfig_Sight* GuardSight = DuplicateObject<UAISenseConfig_Sight>(Sight, AIPerception.Get());
		if (GuardSight)
		{
			TemplateSightConfig = Sight;
			GuardSight->SetFlags(RF_Transient);
			GuardSight->PeripheralVisionAngleDegrees = PostOfficePerception::SightHalfAngleDegrees;
			GuardSight->AutoSuccessRangeFromLastSeenLocation = FAISystem::InvalidRange;
			// A backward-shifted apex could otherwise include close targets behind the guard.
			GuardSight->PointOfViewBackwardOffset = 0.0f;
			GuardSight->NearClippingRadius = 0.0f;
			AIPerception->ConfigureSense(*GuardSight);
			bPostOfficeSightConfigured = true;
		}
		else
		{
			UE_LOG(LogMyFps, Error, TEXT("%s: could not duplicate PostOfficeGuard sight config; live targeting disabled."),
			       *GetName());
		}
	}
	else
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: PostOfficeGuard requires the authored UAISense_Sight config; live targeting disabled."),
		       *GetName());
	}

	const UAISenseConfig_Hearing* Hearing = AIPerception->GetSenseConfig<UAISenseConfig_Hearing>();
	if (!Hearing || Hearing->GetSenseImplementation() != UAISense_Hearing::StaticClass())
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: PostOfficeGuard requires the authored UAISense_Hearing config for investigation."),
		       *GetName());
	}
	AIPerception->RequestStimuliListenerUpdate();
}

void AShooterAIController::RestoreTemplatePerception()
{
	bPostOfficeSightConfigured = false;
	if (TemplateSightConfig)
	{
		AIPerception->ConfigureSense(*TemplateSightConfig);
		TemplateSightConfig = nullptr;
	}
}

void AShooterAIController::OnUnPossess()
{
	const bool bWasPostOfficeGuard = UsesStrictPostOfficePerception();
	StateTreeAI->StopLogic(TEXT("Unpossessed"));
	ClearCurrentTarget();
	if (AShooterNPC* NPC = Cast<AShooterNPC>(GetPawn()))
	{
		NPC->OnPawnDeath.RemoveDynamic(this, &AShooterAIController::OnPawnDeath);
	}
	OnShooterPerceptionUpdated.Unbind();
	OnShooterPerceptionForgotten.Unbind();
	if (bWasPostOfficeGuard)
	{
		AIPerception->ForgetAll();
	}
	RestoreTemplatePerception();
	Super::OnUnPossess();
}

void AShooterAIController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	StateTreeAI->StopLogic(TEXT("EndPlay"));
	ClearCurrentTarget();
	if (AShooterNPC* NPC = Cast<AShooterNPC>(GetPawn()))
	{
		NPC->OnPawnDeath.RemoveDynamic(this, &AShooterAIController::OnPawnDeath);
	}
	OnShooterPerceptionUpdated.Unbind();
	OnShooterPerceptionForgotten.Unbind();
	AIPerception->OnTargetPerceptionUpdated.RemoveDynamic(this, &AShooterAIController::OnPerceptionUpdated);
	AIPerception->OnTargetPerceptionForgotten.RemoveDynamic(this, &AShooterAIController::OnPerceptionForgotten);
	Super::EndPlay(EndPlayReason);
}

void AShooterAIController::OnPawnDeath()
{
	// stop movement
	GetPathFollowingComponent()->AbortMove(*this, FPathFollowingResultFlags::UserAbort);

	// stop StateTree logic
	StateTreeAI->StopLogic(FString(""));

	// unpossess the pawn
	UnPossess();

	// destroy this controller
	Destroy();
}

void AShooterAIController::SetCurrentTarget(AActor* Target)
{
	if (!HasAuthority()) { return; }
	if (UsesStrictPostOfficePerception() && !IsActorCurrentlySeen(Target))
	{
		return;
	}
	if (TargetEnemy.Get() == Target) { return; }
	ClearCurrentTarget();
	TargetEnemy = Target;
	if (GetNetMode() != NM_Standalone && IsValid(Target))
	{
		Target->OnEndPlay.AddUniqueDynamic(this, &AShooterAIController::HandleTargetEndPlay);
		if (AShooterCharacter* TargetCharacter = Cast<AShooterCharacter>(Target))
		{
			TargetCharacter->OnDamaged.AddUniqueDynamic(this, &AShooterAIController::HandleTargetDamage);
		}
	}
}

void AShooterAIController::ClearCurrentTarget()
{
	if (AActor* Previous = TargetEnemy.Get())
	{
		Previous->OnEndPlay.RemoveDynamic(this, &AShooterAIController::HandleTargetEndPlay);
		if (AShooterCharacter* PreviousCharacter = Cast<AShooterCharacter>(Previous))
		{
			PreviousCharacter->OnDamaged.RemoveDynamic(this, &AShooterAIController::HandleTargetDamage);
		}
	}
	TargetEnemy.Reset();
	if (UsesStrictPostOfficePerception())
	{
		if (AShooterNPC* NPC = Cast<AShooterNPC>(GetPawn()))
		{
			NPC->StopShooting();
		}
		ClearFocus(EAIFocusPriority::Gameplay);
	}
}

void AShooterAIController::HandleTargetDamage(float LifePercent)
{
	if (LifePercent <= 0.0f) { ReacquireVisiblePlayer(); }
}

void AShooterAIController::HandleTargetEndPlay(AActor* Actor, EEndPlayReason::Type EndPlayReason)
{
	if (GetWorld() && !GetWorld()->bIsTearingDown) { ReacquireVisiblePlayer(); }
}

void AShooterAIController::ReacquireVisiblePlayer()
{
	if (!HasAuthority() || GetNetMode() == NM_Standalone || !IsValid(GetPawn())) { return; }
	AActor* LostTarget = TargetEnemy.Get();
	ClearCurrentTarget();
	OnShooterPerceptionForgotten.ExecuteIfBound(LostTarget);
	if (IsActorBeingDestroyed() || !IsValid(GetPawn())) { return; }

	TArray<AActor*> Perceived;
	AIPerception->GetCurrentlyPerceivedActors(UAISense_Sight::StaticClass(), Perceived);
	AShooterCharacter* Closest = nullptr;
	double ClosestDistance = TNumericLimits<double>::Max();
	for (AActor* Actor : Perceived)
	{
		AShooterCharacter* Player = Cast<AShooterCharacter>(Actor);
		if (!IsValid(Player) || Player->IsActorBeingDestroyed() || !Player->IsPlayerControlled()
			|| Player->IsDead() || !Player->ActorHasTag(PostOfficePerception::PlayerTag)) { continue; }
		const double Distance = FVector::DistSquared(GetPawn()->GetActorLocation(), Player->GetActorLocation());
		if (Distance < ClosestDistance) { Closest = Player; ClosestDistance = Distance; }
	}
	FActorPerceptionBlueprintInfo Info;
	if (Closest && AIPerception->GetActorsPerception(Closest, Info))
	{
		for (const FAIStimulus& Stimulus : Info.LastSensedStimuli)
		{
			if (Stimulus.Type == UAISense::GetSenseID<UAISense_Sight>()
				&& Stimulus.WasSuccessfullySensed() && !Stimulus.IsExpired())
			{
				OnPerceptionUpdated(Closest, Stimulus);
				break;
			}
		}
	}
}

AActor* AShooterAIController::GetCurrentTarget() const
{
	AActor* Target = TargetEnemy.Get();
	return UsesStrictPostOfficePerception() && !IsActorCurrentlySeen(Target) ? nullptr : Target;
}

bool AShooterAIController::IsActorCurrentlySeen(AActor* Actor) const
{
	if (const AShooterCharacter* TargetCharacter = Cast<AShooterCharacter>(Actor); TargetCharacter && TargetCharacter->IsDead()) { return false; }
	const APawn* Player = Cast<APawn>(Actor);
	if (!bPostOfficeSightConfigured || !IsValid(Player) || !Player->IsPlayerControlled()
		|| !Player->ActorHasTag(PostOfficePerception::PlayerTag))
	{
		return false;
	}
	return AIPerception->HasActiveStimulus(*Player, UAISense::GetSenseID<UAISense_Sight>());
}

void AShooterAIController::OnPerceptionUpdated(AActor* Actor, FAIStimulus Stimulus)
{
	if (!HasAuthority() || !IsValid(Actor)) { return; }
	if (UsesStrictPostOfficePerception())
	{
		if (Stimulus.Type != UAISense::GetSenseID<UAISense_Sight>()
			&& Stimulus.Type != UAISense::GetSenseID<UAISense_Hearing>())
		{
			return;
		}
		if (Stimulus.Type == UAISense::GetSenseID<UAISense_Sight>()
			&& !Stimulus.WasSuccessfullySensed() && TargetEnemy.Get() == Actor)
		{
			// Cancel the weapon's refire timer and actor focus before StateTree transitions run.
			ClearCurrentTarget();
		}
	}
	// pass the data to the StateTree delegate hook
	OnShooterPerceptionUpdated.ExecuteIfBound(Actor, Stimulus);
}

void AShooterAIController::OnPerceptionForgotten(AActor* Actor)
{
	// pass the data to the StateTree delegate hook
	OnShooterPerceptionForgotten.ExecuteIfBound(Actor);
}
