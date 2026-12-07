#include "FpsWeaponStatusWidget.h"
#include "ArmedFpsCharacter.h"
#include "Variant_Shooter/Weapons/ShooterWeapon.h"
#include "Blueprint/WidgetTree.h"
#include "Components/TextBlock.h"
#include "Components/Border.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "MyFps.h"
#include "Styling/CoreStyle.h"
#include "Brushes/SlateColorBrush.h"

#define LOCTEXT_NAMESPACE "FpsWeaponStatus"

void UFpsWeaponStatusWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	UBorder* Panel = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("WristPanel"));
	Panel->SetBrush(FSlateColorBrush(FLinearColor::White));
	Panel->SetBrushColor(FLinearColor(0.005f, 0.035f, 0.045f, 0.72f));
	Panel->SetPadding(FMargin(22, 16));
	WidgetTree->RootWidget = Panel;
	UVerticalBox* Rows = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("WristRows"));
	Panel->SetContent(Rows);
	UTextBlock* Title = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("TerminalTitle"));
	Title->SetText(LOCTEXT("Title", "FIELD // WRIST TERMINAL"));
	Title->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 18));
	Title->SetColorAndOpacity(FSlateColor(FLinearColor(0.1f, 0.9f, 0.8f)));
	Rows->AddChildToVerticalBox(Title)->SetPadding(FMargin(0, 0, 0, 10));
	HealthText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("HealthStatus"));
	HealthText->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 26));
	HealthText->SetColorAndOpacity(FSlateColor(FLinearColor(0.8f, 1.0f, 0.92f)));
	Rows->AddChildToVerticalBox(HealthText)->SetPadding(FMargin(0, 0, 0, 12));
	StatusText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("WeaponStatus"));
	StatusText->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 22));
	StatusText->SetJustification(ETextJustify::Left);
	StatusText->SetAutoWrapText(true);
	StatusText->SetColorAndOpacity(FSlateColor(FLinearColor(0.8f, 0.96f, 1.0f)));
	StatusText->SetShadowColorAndOpacity(FLinearColor::Black);
	StatusText->SetShadowOffset(FVector2D(1, 1));
	Rows->AddChildToVerticalBox(StatusText)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	UTextBlock* Hint = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("TerminalHint"));
	Hint->SetText(LOCTEXT("Hint", "TAB: LOWER   //   R: RELOAD   HOLD R: AMMO"));
	Hint->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 16));
	Hint->SetColorAndOpacity(FSlateColor(FLinearColor(0.3f, 0.75f, 0.7f)));
	Rows->AddChildToVerticalBox(Hint)->SetPadding(FMargin(0, 8, 0, 0));
	SetVisibility(ESlateVisibility::HitTestInvisible);
	RefreshStatus(); // Non-empty text before the first Slate desired-size pass.
}

void UFpsWeaponStatusWidget::NativeConstruct()
{
	Super::NativeConstruct();
	RefreshStatus(); // Re-adding the same widget must not show stale status.
}

void UFpsWeaponStatusWidget::RefreshStatus()
{
	const AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(GetOwningPlayerPawn());
	const AShooterWeapon* Weapon = Character ? Character->GetEquippedWeapon() : nullptr;
	if (!StatusText || !HealthText) { return; } // Initialization may not yet have built the tree.
	if (!IsValid(Character))
	{
		if (!bLoggedOwnerError)
		{
			UE_LOG(LogMyFps, Error, TEXT("%s: wrist status requires its owning local ArmedFpsCharacter."), *GetName());
			bLoggedOwnerError = true;
		}
		HealthText->SetText(LOCTEXT("HealthUnavailable", "HEALTH // UNAVAILABLE"));
		StatusText->SetText(LOCTEXT("OwnerUnavailable", "TERMINAL // OWNER UNAVAILABLE"));
		return;
	}
	const FText Health = FText::Format(LOCTEXT("Health", "HEALTH  {0} / {1}"),
		FText::AsNumber(Character->GetCurrentHealth()), FText::AsNumber(Character->GetMaxHealth()));
	if (!HealthText->GetText().EqualTo(Health)) { HealthText->SetText(Health); }
	if (!IsValid(Weapon))
	{
		if (!bLoggedWeaponError)
		{
			UE_LOG(LogMyFps, Warning, TEXT("%s: wrist status has no valid selected weapon."), *GetName());
			bLoggedWeaponError = true;
		}
		StatusText->SetText(LOCTEXT("Unavailable", "WEAPON // UNAVAILABLE\nMAG -- / --   RESERVE --"));
		return;
	}
	bLoggedWeaponError = false;
	// The real selected class name survives custom loadouts; never label an arbitrary slot as "Pistol".
	FText Name = Weapon->GetClass()->GetDisplayNameText();
	FString ClassName = Weapon->GetClass()->GetName();
	if (ClassName.RemoveFromStart(TEXT("BP_ShooterWeapon_")))
	{
		// Remove only the known template's technical wrapper, not a hardcoded slot label.
		ClassName.RemoveFromEnd(TEXT("_C"));
		Name = FText::FromString(FName::NameToDisplayString(ClassName, false));
	}
	const int32 SlotIndex = Character->GetCurrentWeaponSlot();
	const FText SlotLabel = SlotIndex != INDEX_NONE ? FText::AsNumber(SlotIndex + 1) : LOCTEXT("Unslotted", "--");
	const FText Mode = Weapon->GetAmmoType() == EShooterAmmoType::Normal
		? LOCTEXT("Normal", "NORMAL") : LOCTEXT("Explosive", "EXPLOSIVE");
	const FText State = Character->IsDead() ? LOCTEXT("Dead", "DISABLED")
		: Character->IsWeaponHolstered() ? LOCTEXT("Holstered", "HOLSTERED")
		: Weapon->IsReloading() ? LOCTEXT("Reloading", "RELOADING")
		: Weapon->IsWeaponActive() ? LOCTEXT("Ready", "READY") : LOCTEXT("Inactive", "INACTIVE");
	const FText Reserve = Weapon->HasInfiniteReserveAmmo() ? LOCTEXT("Unlimited", "UNLIMITED")
		: LOCTEXT("ReserveUnavailable", "--");
	const FText Text = FText::Format(
		LOCTEXT("Status", "{0}  [SLOT {1}]\n{2}  //  {3}\nMAG {4}/{5}   RESERVE {6}"),
		Name, SlotLabel, Mode, State, FText::AsNumber(Weapon->GetBulletCount()),
		FText::AsNumber(Weapon->GetMagazineSize()), Reserve);
	if (!StatusText->GetText().EqualTo(Text)) { StatusText->SetText(Text); }
}

#undef LOCTEXT_NAMESPACE
