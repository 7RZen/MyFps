#include "QuantumLocomotionAnimInstance.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstanceProxy.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MyFps.h"
#include "MyFpsCharacter.h"
#include "UObject/ConstructorHelpers.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(QuantumLocomotionAnimInstance)

namespace
{
	struct FQuantumLocomotionProxy final : FAnimSingleNodeInstanceProxy
	{
		explicit FQuantumLocomotionProxy(UAnimInstance* Instance)
			: FAnimSingleNodeInstanceProxy(Instance)
		{
		}

		virtual bool Evaluate(FPoseContext& Output) override
		{
			const bool bEvaluated = FAnimSingleNodeInstanceProxy::Evaluate(Output);
			if (Output.Pose.GetNumBones() > 0)
			{
				// Also lock clips imported without bEnableRootMotion; never modify shared assets.
				const FCompactPoseBoneIndex RootIndex(0);
				Output.Pose[RootIndex] = Output.Pose.GetBoneContainer().GetRefPoseTransform(RootIndex);
			}
			return bEvaluated;
		}
	};
}

UQuantumLocomotionAnimInstance::UQuantumLocomotionAnimInstance(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	static ConstructorHelpers::FObjectFinder<UAnimSequence> Idle(
		TEXT("/Game/QuantumCharacter/Demo/Animations/A_MM_Idle.A_MM_Idle"));
	static ConstructorHelpers::FObjectFinder<UAnimSequence> Walk(
		TEXT("/Game/QuantumCharacter/Demo/Animations/A_MM_Walk_Fwd.A_MM_Walk_Fwd"));
	static ConstructorHelpers::FObjectFinder<UAnimSequence> Run(
		TEXT("/Game/QuantumCharacter/Demo/Animations/A_MM_Run_Fwd.A_MM_Run_Fwd"));
	static ConstructorHelpers::FObjectFinder<UAnimSequence> Jump(
		TEXT("/Game/QuantumCharacter/Demo/Animations/A_MM_Jump.A_MM_Jump"));
	static ConstructorHelpers::FObjectFinder<UAnimSequence> Fall(
		TEXT("/Game/QuantumCharacter/Demo/Animations/A_MM_Fall_Loop.A_MM_Fall_Loop"));
	static ConstructorHelpers::FObjectFinder<UAnimSequence> Land(
		TEXT("/Game/QuantumCharacter/Demo/Animations/A_MM_Land.A_MM_Land"));
	IdleAnimation = Idle.Object;
	WalkAnimation = Walk.Object;
	RunAnimation = Run.Object;
	JumpAnimation = Jump.Object;
	FallAnimation = Fall.Object;
	LandAnimation = Land.Object;
	RootMotionMode = ERootMotionMode::IgnoreRootMotion;
}

FAnimInstanceProxy* UQuantumLocomotionAnimInstance::CreateAnimInstanceProxy()
{
	return new FQuantumLocomotionProxy(this);
}

bool UQuantumLocomotionAnimInstance::ValidateClips()
{
	const USkeletalMeshComponent* Mesh = GetSkelMeshComponent();
	const USkeletalMesh* MeshAsset = Mesh ? Mesh->GetSkeletalMeshAsset() : nullptr;
	const USkeleton* Skeleton = MeshAsset ? MeshAsset->GetSkeleton() : nullptr;
	bool bValid = Skeleton != nullptr;
	for (const UAnimSequence* Clip : { IdleAnimation.Get(), WalkAnimation.Get(), RunAnimation.Get(),
		JumpAnimation.Get(), FallAnimation.Get(), LandAnimation.Get() })
	{
		if (!IsValid(Clip) || !Skeleton || Clip->GetSkeleton() != Skeleton
			|| Clip->IsValidAdditive() || Clip->GetPlayLength() <= 0.0f)
		{
			bValid = false;
			if (!bLoggedClipError)
			{
				UE_LOG(LogMyFps, Error,
					TEXT("%s: Quantum locomotion requires six non-additive, nonempty clips on the body's exact skeleton. Invalid clip: %s; body: %s."),
					*GetName(), *GetPathNameSafe(Clip), *GetPathNameSafe(MeshAsset));
			}
		}
	}
	bLoggedClipError |= !bValid;
	return bValid;
}

void UQuantumLocomotionAnimInstance::NativeInitializeAnimation()
{
	check(IsInGameThread());
	// The base restores legacy AnimationData (single-node idle). This class owns clip selection instead.
	UAnimInstance::NativeInitializeAnimation();
	RootMotionMode = ERootMotionMode::IgnoreRootMotion;
	bWasFalling = false;
	bRunning = false;
	LandingTimeRemaining = 0.0f;
	bClipsValid = ValidateClips();
	if (bClipsValid)
	{
		SelectClip(IdleAnimation, true, 1.0f);
		SetPlaying(true);
	}
	else
	{
		SelectClip(nullptr, false, 1.0f);
		SetPlaying(false);
	}
}

void UQuantumLocomotionAnimInstance::SelectClip(UAnimSequence* Clip, bool bLooping, float PlayRate)
{
	if (GetAnimationAsset() != Clip)
	{
		SetAnimationAsset(Clip, bLooping, PlayRate);
		// PreUpdate cached the old asset before NativeUpdateAnimation. Refresh the game-thread snapshot,
		// so the inherited single-node update advances the new clip, not the previous clip's length.
		GetProxyOnGameThread<FAnimSingleNodeInstanceProxy>().InitializeObjects(this);
		SetPlaying(Clip != nullptr);
	}
	else
	{
		SetLooping(bLooping);
		SetPlayRate(PlayRate);
	}
}

void UQuantumLocomotionAnimInstance::NativeUpdateAnimation(float DeltaSeconds)
{
	check(IsInGameThread());
	Super::NativeUpdateAnimation(DeltaSeconds);
	if (!bClipsValid)
	{
		return;
	}

	const AMyFpsCharacter* Character = Cast<AMyFpsCharacter>(TryGetPawnOwner());
	const UCharacterMovementComponent* Movement = IsValid(Character) ? Character->GetCharacterMovement() : nullptr;
	if (!IsValid(Character) || !IsValid(Movement))
	{
		if (!bLoggedOwnerError)
		{
			UE_LOG(LogMyFps, Warning, TEXT("%s: Quantum locomotion needs an owning MyFpsCharacter and CharacterMovement; playback paused."),
				*GetName());
			bLoggedOwnerError = true;
		}
		SetPlaying(false);
		bWasFalling = false;
		LandingTimeRemaining = 0.0f;
		return;
	}

	const bool bFalling = Movement->IsFalling();
	if (bFalling)
	{
		LandingTimeRemaining = 0.0f;
		SelectClip(Movement->Velocity.Z > 0.0f ? JumpAnimation.Get() : FallAnimation.Get(),
			Movement->Velocity.Z <= 0.0f, 1.0f);
	}
	else
	{
		if (bWasFalling && Movement->IsMovingOnGround())
		{
			LandingTimeRemaining = FMath::Min(0.25f, LandAnimation->GetPlayLength());
		}
		else
		{
			LandingTimeRemaining = FMath::Max(0.0f, LandingTimeRemaining - FMath::Max(DeltaSeconds, 0.0f));
		}

		const float Speed = Movement->Velocity.Size2D();
		bRunning = Speed > (bRunning ? 280.0f : 330.0f);
		if (LandingTimeRemaining > 0.0f)
		{
			SelectClip(LandAnimation, false, 1.0f);
		}
		else if (Speed < 10.0f)
		{
			SelectClip(IdleAnimation, true, 1.0f);
		}
		else if (bRunning)
		{
			SelectClip(RunAnimation, true, FMath::Clamp(Speed / 600.0f, 0.5f, 1.5f));
		}
		else
		{
			SelectClip(WalkAnimation, true, FMath::Clamp(Speed / 220.0f, 0.35f, 1.5f));
		}
	}
	bWasFalling = bFalling;
	// Nonlooping jump/land hold their end pose; do not restart them. Resume only a paused owner.
	if (!IsPlaying() && GetCurrentTime() < GetLength())
	{
		SetPlaying(true);
	}
}
