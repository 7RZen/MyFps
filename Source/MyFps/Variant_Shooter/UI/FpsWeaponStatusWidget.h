#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "FpsWeaponStatusWidget.generated.h"

class UTextBlock;

/** Noninteractive physical wrist display. Class name retained for existing native references. */
UCLASS()
class MYFPS_API UFpsWeaponStatusWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** Called by the local character before the component's render tick; no second UI ticker. */
	void RefreshStatus();

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;

private:
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> StatusText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> HealthText;

	bool bLoggedOwnerError = false;
	bool bLoggedWeaponError = false;
};
