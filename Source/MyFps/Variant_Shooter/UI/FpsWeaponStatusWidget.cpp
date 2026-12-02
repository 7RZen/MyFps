#include "FpsWeaponStatusWidget.h"
#include "ArmedFpsCharacter.h"
#include "Variant_Shooter/Weapons/ShooterWeapon.h"
#include "Blueprint/WidgetTree.h"
#include "Components/TextBlock.h"

#define LOCTEXT_NAMESPACE "FpsWeaponStatus"

void UFpsWeaponStatusWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	StatusText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("WeaponStatus"));
	WidgetTree->RootWidget = StatusText;
	StatusText->SetJustification(ETextJustify::Right);
	StatusText->SetColorAndOpacity(FSlateColor(FLinearColor::White));
	StatusText->SetShadowColorAndOpacity(FLinearColor::Black);
	StatusText->SetShadowOffset(FVector2D(1, 1));
	SetVisibility(ESlateVisibility::HitTestInvisible);
	RefreshStatus(); // Non-empty text before the first Slate desired-size pass.
}

void UFpsWeaponStatusWidget::NativeConstruct()
{
	Super::NativeConstruct();
	RefreshStatus(); // Re-adding the same widget must not show stale status.
}

void UFpsWeaponStatusWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	RefreshStatus();
}

void UFpsWeaponStatusWidget::RefreshStatus()
{
	const AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(GetOwningPlayerPawn());
	const AShooterWeapon* Weapon = Character ? Character->GetEquippedWeapon() : nullptr;
	if (!StatusText) { return; }
	if (!IsValid(Weapon))
	{
		StatusText->SetText(LOCTEXT("Unavailable", "Weapon unavailable"));
		return;
	}
	FText Name;
	switch (Character->GetCurrentWeaponSlot())
	{
	case 0: Name = LOCTEXT("Pistol", "Pistol"); break;
	case 1: Name = LOCTEXT("Rifle", "Rifle"); break;
	case 2: Name = LOCTEXT("Launcher", "Grenade Launcher"); break;
	default: Name = LOCTEXT("Weapon", "Weapon"); break;
	}
	const FText Mode = Weapon->GetAmmoType() == EShooterAmmoType::Normal
		? LOCTEXT("Normal", "NORMAL") : LOCTEXT("Explosive", "EXPLOSIVE");
	const FText State = Character->IsDead() ? LOCTEXT("Dead", "DISABLED")
		: Character->IsWeaponHolstered() ? LOCTEXT("Holstered", "HOLSTERED")
		: Weapon->IsReloading() ? LOCTEXT("Reloading", "RELOADING") : FText::GetEmpty();
	const FText Text = FText::Format(LOCTEXT("Status", "{0} | {1} | {2}/{3} | {4}\nR: Reload    Hold R: Ammo type"),
		Name, Mode, FText::AsNumber(Weapon->GetBulletCount()), FText::AsNumber(Weapon->GetMagazineSize()), State);
	if (!StatusText->GetText().EqualTo(Text)) { StatusText->SetText(Text); }
}

#undef LOCTEXT_NAMESPACE
