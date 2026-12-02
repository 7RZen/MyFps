#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "FpsWeaponStatusWidget.generated.h"

class UTextBlock;

/** Local armed-player status only; no Blueprint asset or shared shooter HUD dependency. */
UCLASS()
class MYFPS_API UFpsWeaponStatusWidget : public UUserWidget
{
	GENERATED_BODY()

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

private:
	void RefreshStatus();

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> StatusText;
};
