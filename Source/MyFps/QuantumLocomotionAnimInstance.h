#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "QuantumLocomotionAnimInstance.generated.h"

class UAnimSequence;

/** Native single-clip locomotion for the default Quantum FPS body, not its pose follower. */
UCLASS(Transient, NotBlueprintable)
class MYFPS_API UQuantumLocomotionAnimInstance : public UAnimSingleNodeInstance
{
	GENERATED_BODY()

public:
	UQuantumLocomotionAnimInstance(const FObjectInitializer& ObjectInitializer);

	virtual void NativeInitializeAnimation() override;
	virtual void NativeUpdateAnimation(float DeltaSeconds) override;

	UPROPERTY(EditDefaultsOnly, Category="Quantum|Clips")
	TObjectPtr<UAnimSequence> IdleAnimation;

	UPROPERTY(EditDefaultsOnly, Category="Quantum|Clips")
	TObjectPtr<UAnimSequence> WalkAnimation;

	UPROPERTY(EditDefaultsOnly, Category="Quantum|Clips")
	TObjectPtr<UAnimSequence> RunAnimation;

	UPROPERTY(EditDefaultsOnly, Category="Quantum|Clips")
	TObjectPtr<UAnimSequence> JumpAnimation;

	UPROPERTY(EditDefaultsOnly, Category="Quantum|Clips")
	TObjectPtr<UAnimSequence> FallAnimation;

	UPROPERTY(EditDefaultsOnly, Category="Quantum|Clips")
	TObjectPtr<UAnimSequence> LandAnimation;

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;

private:
	bool ValidateClips();
	void SelectClip(UAnimSequence* Clip, bool bLooping, float PlayRate);
	void UpdateAim(float DeltaSeconds);
	void UpdateWristComputer(float DeltaSeconds);

	bool bClipsValid = false;
	bool bLoggedClipError = false;
	bool bLoggedOwnerError = false;
	bool bLoggedAimError = false;
	bool bLoggedAimTargetError = false;
	bool bLoggedWristError = false;
	bool bLoggedWristTargetError = false;
	bool bWasFalling = false;
	bool bRunning = false;
	float LandingTimeRemaining = 0.0f;
};
