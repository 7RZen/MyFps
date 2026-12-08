// Copyright Epic Games, Inc. All Rights Reserved.


#include "MyFpsPlayerController.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "InputMappingContext.h"
#include "MyFpsCameraManager.h"
#include "Blueprint/UserWidget.h"
#include "MyFps.h"
#include "Widgets/Input/SVirtualJoystick.h"
#include "ArmedFpsCharacter.h"
#include "ShooterWeapon.h"
#include "GameFramework/HUD.h"
#include "Engine/Canvas.h"
#include "SceneView.h"

AMyFpsPlayerController::AMyFpsPlayerController()
{
	// set the player camera manager class
	PlayerCameraManagerClass = AMyFpsCameraManager::StaticClass();
}

void AMyFpsPlayerController::BeginPlay()
{
	Super::BeginPlay();

	if (IsLocalPlayerController())
	{
		AimSightPostRenderHandle = AHUD::OnHUDPostRender.AddUObject(this, &AMyFpsPlayerController::DrawWeaponAimSight);
	}
	// only spawn touch controls on local player controllers
	if (IsLocalPlayerController() && ShouldUseTouchControls())
	{
		// spawn the mobile controls widget
		MobileControlsWidget = CreateWidget<UUserWidget>(this, MobileControlsWidgetClass);

		if (MobileControlsWidget)
		{
			// add the controls to the player screen
			MobileControlsWidget->AddToPlayerScreen(0);
		}
		else
		{
			UE_LOG(LogMyFps, Error, TEXT("Could not spawn mobile controls widget."));
		}
	}
}

void AMyFpsPlayerController::EndPlay(EEndPlayReason::Type EndPlayReason)
{
	AHUD::OnHUDPostRender.Remove(AimSightPostRenderHandle);
	AimSightPostRenderHandle.Reset();
	Super::EndPlay(EndPlayReason);
}

void AMyFpsPlayerController::DrawWeaponAimSight(AHUD* HUD, UCanvas* DebugCanvas)
{
	// The static delegate broadcasts for every HUD/world. Only our own live player view may draw.
	if (!IsLocalPlayerController() || IsActorBeingDestroyed() || !IsValid(HUD) || HUD != GetHUD()
		|| HUD->GetOwningPlayerController() != this || !HUD->bShowHUD || bCinematicMode)
	{
		return;
	}
	const AArmedFpsCharacter* ArmedPawn = Cast<AArmedFpsCharacter>(GetPawn());
	if (!IsValid(ArmedPawn) || ArmedPawn->IsActorBeingDestroyed() || ArmedPawn->GetController() != this
		|| GetViewTarget() != ArmedPawn || ArmedPawn->IsDead() || ArmedPawn->IsWeaponHolstered())
	{
		return;
	}
	const AShooterWeapon* Weapon = ArmedPawn->GetEquippedWeapon();
	if (!IsValid(Weapon) || Weapon->IsActorBeingDestroyed() || Weapon->GetOwner() != ArmedPawn
		|| !Weapon->IsWeaponActive())
	{
		return;
	}

	// This argument is NOT HUD::Canvas: its dimensions can describe the entire viewport.
	// Use only its current scene view's player rect (also used to initialize the HUD canvas).
	// All projection and drawing below go through the HUD's actual canvas, without modifying it.
	const FSceneView* View = DebugCanvas ? DebugCanvas->SceneView : nullptr;
	if (!View) { return; }
	const float Width = View->UnscaledViewRect.Width();
	const float Height = View->UnscaledViewRect.Height();
	constexpr float Margin = 7.0f;
	if (Width <= Margin * 2.0f || Height <= Margin * 2.0f) { return; }

	FVector2D Centre(Width * 0.5f, Height * 0.5f);
	bool bOnScreenImpact = false;
	FHitResult Impact;
	if (Weapon->PredictProjectileImpact(Impact))
	{
		const FVector Projected = HUD->Project(Impact.ImpactPoint);
		if (!Projected.ContainsNaN() && Projected.Z > 0.0
			&& Projected.X >= Margin && Projected.X <= Width - Margin
			&& Projected.Y >= Margin && Projected.Y <= Height - Margin)
		{
			Centre = FVector2D(Projected.X, Projected.Y);
			bOnScreenImpact = true;
		}
	}

	const FLinearColor Colour = bOnScreenImpact ? FLinearColor(0.0f, 1.0f, 1.0f) : FLinearColor::White;
	const auto DrawOutlinedLine = [&](const FVector2D& Start, const FVector2D& End)
	{
		HUD->DrawLine(Start.X, Start.Y, End.X, End.Y, FLinearColor::Black, 3.5f);
		HUD->DrawLine(Start.X, Start.Y, End.X, End.Y, Colour, 1.5f);
	};
	if (bOnScreenImpact)
	{
		// Hollow cyan diamond: an actual predicted first surface contact, not a hit-confirm indicator.
		const FVector2D Top = Centre + FVector2D(0.0, -5.0);
		const FVector2D Right = Centre + FVector2D(5.0, 0.0);
		const FVector2D Bottom = Centre + FVector2D(0.0, 5.0);
		const FVector2D Left = Centre + FVector2D(-5.0, 0.0);
		DrawOutlinedLine(Top, Right);
		DrawOutlinedLine(Right, Bottom);
		DrawOutlinedLine(Bottom, Left);
		DrawOutlinedLine(Left, Top);
	}
	else
	{
		// Distinct smaller white centre reference: no on-screen impact is being promised.
		DrawOutlinedLine(Centre + FVector2D(-3.0, 0.0), Centre + FVector2D(3.0, 0.0));
		DrawOutlinedLine(Centre + FVector2D(0.0, -3.0), Centre + FVector2D(0.0, 3.0));
	}
}

void AMyFpsPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	// only add IMCs for local player controllers
	if (IsLocalPlayerController())
	{
		// Add Input Mapping Context
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<
			UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()))
		{
			for (UInputMappingContext* CurrentContext : DefaultMappingContexts)
			{
				Subsystem->AddMappingContext(CurrentContext, 0);
			}

			// only add these IMCs if we're not using mobile touch input
			if (!ShouldUseTouchControls())
			{
				for (UInputMappingContext* CurrentContext : MobileExcludedMappingContexts)
				{
					Subsystem->AddMappingContext(CurrentContext, 0);
				}
			}
		}
	}
}

bool AMyFpsPlayerController::ShouldUseTouchControls() const
{
	// are we on a mobile platform? Should we force touch?
	return SVirtualJoystick::ShouldDisplayTouchInterface() || bForceTouchControls;
}
