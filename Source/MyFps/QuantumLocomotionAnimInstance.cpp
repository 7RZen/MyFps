#include "QuantumLocomotionAnimInstance.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstanceProxy.h"
#include "ArmedFpsCharacter.h"
#include "BonePose.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MyFps.h"
#include "MyFpsCharacter.h"
#include "TwoBoneIK.h"
#include "UObject/ConstructorHelpers.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(QuantumLocomotionAnimInstance)

namespace
{
	struct FQuantumLocomotionProxy final : FAnimSingleNodeInstanceProxy
	{
		// Plain game-thread snapshots. Evaluate never dereferences the pawn, camera, gun or assets.
		FTransform AimHand = FTransform::Identity;
		FVector AimElbow = FVector::ZeroVector;
		int32 UpperArmIndex = INDEX_NONE;
		int32 LowerArmIndex = INDEX_NONE;
		int32 HandIndex = INDEX_NONE;
		float AimAlpha = 0.0f;
		bool bAimTargetValid = false;
		bool bLoggedCompactChainError = false;
		FTransform WristForearm = FTransform::Identity;
		FTransform WristHandLocal = FTransform::Identity;
		int32 LeftUpperArmIndex = INDEX_NONE;
		int32 LeftLowerArmIndex = INDEX_NONE;
		int32 LeftHandIndex = INDEX_NONE;
		float WristAlpha = 0.0f;
		bool bWristTargetValid = false;
		bool bLoggedLeftCompactChainError = false;

		explicit FQuantumLocomotionProxy(UAnimInstance* Instance)
			: FAnimSingleNodeInstanceProxy(Instance)
		{
		}

		void ApplyWristPose(FPoseContext& Output)
		{
			if (!bWristTargetValid || WristAlpha <= ZERO_ANIMWEIGHT_THRESH) { return; }
			const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
			const FCompactPoseBoneIndex Upper = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(LeftUpperArmIndex));
			const FCompactPoseBoneIndex Lower = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(LeftLowerArmIndex));
			const FCompactPoseBoneIndex Hand = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(LeftHandIndex));
			if (Upper == INDEX_NONE || Lower == INDEX_NONE || Hand == INDEX_NONE
				|| Bones.GetParentBoneIndex(Lower) != Upper || Bones.GetParentBoneIndex(Hand) != Lower)
			{
				if (!bLoggedLeftCompactChainError)
				{
					UE_LOG(LogMyFps, Warning,
						TEXT("Quantum wrist computer: left arm chain absent in evaluated LOD; keeping locomotion pose."));
					bLoggedLeftCompactChainError = true;
				}
				return;
			}

			FCSPose<FCompactPose> Pose;
			Pose.InitPose(Output.Pose);
			FTransform UpperTransform = Pose.GetComponentSpaceTransform(Upper);
			FTransform LowerTransform = Pose.GetComponentSpaceTransform(Lower);
			FTransform HandTransform = Pose.GetComponentSpaceTransform(Hand);
			const FTransform DesiredHand = WristHandLocal * WristForearm;
			const FVector Shoulder = UpperTransform.GetLocation();
			const double Reach = FVector::Distance(Shoulder, LowerTransform.GetLocation())
				+ FVector::Distance(LowerTransform.GetLocation(), HandTransform.GetLocation());
			const FVector Effector = Shoulder
				+ (DesiredHand.GetLocation() - Shoulder).GetClampedToMaxSize(Reach * 0.98);
			AnimationCore::SolveTwoBoneIK(UpperTransform, LowerTransform, HandTransform,
				WristForearm.GetLocation(), Effector, false, 1.0, 1.0);

			// Keep the solved joint locations/limb lengths. Correct only forearm twist to face
			// the physical screen toward the view; align the reference hand axis with the
			// solved direction first so this never detaches the hand from its forearm.
			const FVector DesiredAxis = WristForearm.TransformVectorNoScale(
				WristHandLocal.GetTranslation()).GetSafeNormal();
			const FVector SolvedAxis = (HandTransform.GetLocation() - LowerTransform.GetLocation()).GetSafeNormal();
			if (DesiredAxis.IsNearlyZero() || SolvedAxis.IsNearlyZero()) { return; }
			const FQuat ForearmRotation = FQuat::FindBetweenNormals(DesiredAxis, SolvedAxis)
				* WristForearm.GetRotation();
			LowerTransform.SetRotation(ForearmRotation.GetNormalized());
			HandTransform.SetRotation((ForearmRotation * WristHandLocal.GetRotation()).GetNormalized());
			const FBoneTransform ArmTransforms[] = {
				FBoneTransform(Upper, UpperTransform), FBoneTransform(Lower, LowerTransform),
				FBoneTransform(Hand, HandTransform)
			};
			Pose.LocalBlendCSBoneTransforms(MakeArrayView(ArmTransforms), WristAlpha);
			FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose), Output.Pose);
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
			if (bEvaluated && bAimTargetValid && AimAlpha > ZERO_ANIMWEIGHT_THRESH)
			{
				const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
				const FCompactPoseBoneIndex Upper = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(UpperArmIndex));
				const FCompactPoseBoneIndex Lower = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(LowerArmIndex));
				const FCompactPoseBoneIndex Hand = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(HandIndex));
				if (Upper == INDEX_NONE || Lower == INDEX_NONE || Hand == INDEX_NONE
					|| Bones.GetParentBoneIndex(Lower) != Upper || Bones.GetParentBoneIndex(Hand) != Lower)
				{
					if (!bLoggedCompactChainError)
					{
						UE_LOG(LogMyFps, Warning,
						       TEXT(
							       "Quantum aiming: required right arm chain absent in evaluated LOD; keeping locomotion pose."
						       ));
						bLoggedCompactChainError = true;
					}
					ApplyWristPose(Output); // A missing right-arm LOD must not gate the independent left arm.
					return bEvaluated;
				}

				FCSPose<FCompactPose> Pose;
				Pose.InitPose(Output.Pose);
				FTransform UpperTransform = Pose.GetComponentSpaceTransform(Upper);
				FTransform LowerTransform = Pose.GetComponentSpaceTransform(Lower);
				FTransform HandTransform = Pose.GetComponentSpaceTransform(Hand);
				// Clamp reach without stretching the anatomy or moving the shoulder/root.
				const FVector Shoulder = UpperTransform.GetLocation();
				const double Reach = FVector::Distance(Shoulder, LowerTransform.GetLocation())
					+ FVector::Distance(LowerTransform.GetLocation(), HandTransform.GetLocation());
				const FVector Effector = Shoulder + (AimHand.GetLocation() - Shoulder).
					GetClampedToMaxSize(Reach * 0.98);
				AnimationCore::SolveTwoBoneIK(UpperTransform, LowerTransform, HandTransform,
				                              AimElbow, Effector, false, 1.0, 1.0);
				HandTransform.SetRotation(AimHand.GetRotation());
				const FBoneTransform ArmTransforms[] = {
					FBoneTransform(Upper, UpperTransform), FBoneTransform(Lower, LowerTransform),
					FBoneTransform(Hand, HandTransform)
				};
				Pose.LocalBlendCSBoneTransforms(MakeArrayView(ArmTransforms), AimAlpha);
				FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose), Output.Pose);
			}
			if (bEvaluated) { ApplyWristPose(Output); }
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
	for (const UAnimSequence* Clip : {
		     IdleAnimation.Get(), WalkAnimation.Get(), RunAnimation.Get(),
		     JumpAnimation.Get(), FallAnimation.Get(), LandAnimation.Get()
	     })
	{
		if (!IsValid(Clip) || !Skeleton || Clip->GetSkeleton() != Skeleton
			|| Clip->IsValidAdditive() || Clip->GetPlayLength() <= 0.0f)
		{
			bValid = false;
			if (!bLoggedClipError)
			{
				UE_LOG(LogMyFps, Error,
				       TEXT(
					       "%s: Quantum locomotion requires six non-additive, nonempty clips on the body's exact skeleton. Invalid clip: %s; body: %s."
				       ),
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
	GetProxyOnGameThread<FQuantumLocomotionProxy>().AimAlpha = 0.0f;
	GetProxyOnGameThread<FQuantumLocomotionProxy>().bAimTargetValid = false;
	GetProxyOnGameThread<FQuantumLocomotionProxy>().WristAlpha = 0.0f;
	GetProxyOnGameThread<FQuantumLocomotionProxy>().bWristTargetValid = false;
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
	UpdateAim(DeltaSeconds);
	UpdateWristComputer(DeltaSeconds);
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
			UE_LOG(LogMyFps, Warning,
			       TEXT("%s: Quantum locomotion needs an owning MyFpsCharacter and CharacterMovement; playback paused."
			       ),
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

void UQuantumLocomotionAnimInstance::UpdateAim(float DeltaSeconds)
{
	check(IsInGameThread());
	FQuantumLocomotionProxy& Proxy = GetProxyOnGameThread<FQuantumLocomotionProxy>();
	const AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(TryGetPawnOwner());
	const USkeletalMeshComponent* Mesh = GetSkelMeshComponent();
	Proxy.bAimTargetValid = false;
	if (!Character || !Mesh)
	{
		Proxy.AimAlpha = 0.0f; // CDOs and editor previews need no pawn.
		return;
	}

	Proxy.UpperArmIndex = Mesh->GetBoneIndex(TEXT("upperarm_r"));
	Proxy.LowerArmIndex = Mesh->GetBoneIndex(TEXT("lowerarm_r"));
	Proxy.HandIndex = Mesh->GetBoneIndex(TEXT("hand_r"));
	const bool bValidChain = Proxy.UpperArmIndex != INDEX_NONE && Proxy.LowerArmIndex != INDEX_NONE
		&& Proxy.HandIndex != INDEX_NONE && Mesh->GetParentBone(TEXT("lowerarm_r")) == TEXT("upperarm_r")
		&& Mesh->GetParentBone(TEXT("hand_r")) == TEXT("lowerarm_r");
	if (!bValidChain)
	{
		if (!bLoggedAimError)
		{
			UE_LOG(LogMyFps, Error,
			       TEXT("%s: Quantum aiming requires upperarm_r -> lowerarm_r -> hand_r; keeping locomotion pose."),
			       *GetName());
			bLoggedAimError = true;
		}
		Proxy.AimAlpha = 0.0f;
		return;
	}

	Proxy.bAimTargetValid = Character->GetAimHandTarget(Proxy.AimHand, Proxy.AimElbow);
	if (Character->IsAiming() && !Proxy.bAimTargetValid && !bLoggedAimTargetError)
	{
		UE_LOG(LogMyFps, Warning,
		       TEXT(
			       "%s: Quantum aim needs a valid equipped slot presentation and a finite weapon goal on a hand_r socket; keeping locomotion pose."
		       ),
		       *GetName());
		bLoggedAimTargetError = true;
	}
	const float Target = Character->IsAiming() && Proxy.bAimTargetValid ? 1.0f : 0.0f;
	const float Blend = 1.0f - FMath::Exp(
		-FMath::Max(0.1f, Character->AimTransitionSpeed) * FMath::Max(0.0f, DeltaSeconds));
	Proxy.AimAlpha = FMath::Lerp(Proxy.AimAlpha, Target, Blend);
	if (FMath::Abs(Proxy.AimAlpha - Target) < 0.0001f) { Proxy.AimAlpha = Target; }
}

void UQuantumLocomotionAnimInstance::UpdateWristComputer(float DeltaSeconds)
{
	check(IsInGameThread());
	FQuantumLocomotionProxy& Proxy = GetProxyOnGameThread<FQuantumLocomotionProxy>();
	const AArmedFpsCharacter* Character = Cast<AArmedFpsCharacter>(TryGetPawnOwner());
	const USkeletalMeshComponent* Mesh = GetSkelMeshComponent();
	Proxy.bWristTargetValid = false;
	if (!Character || !Mesh)
	{
		Proxy.WristAlpha = 0.0f;
		return;
	}
	// No wrist work/error spam for template variants or preview instances.
	if (!Character->IsWristComputerRaised() && Proxy.WristAlpha <= ZERO_ANIMWEIGHT_THRESH)
	{
		Proxy.WristAlpha = 0.0f;
		return;
	}
	Proxy.LeftUpperArmIndex = Mesh->GetBoneIndex(TEXT("upperarm_l"));
	Proxy.LeftLowerArmIndex = Mesh->GetBoneIndex(TEXT("lowerarm_l"));
	Proxy.LeftHandIndex = Mesh->GetBoneIndex(TEXT("hand_l"));
	const bool bValidChain = Proxy.LeftUpperArmIndex != INDEX_NONE && Proxy.LeftLowerArmIndex != INDEX_NONE
		&& Proxy.LeftHandIndex != INDEX_NONE && Mesh->GetParentBone(TEXT("lowerarm_l")) == TEXT("upperarm_l")
		&& Mesh->GetParentBone(TEXT("hand_l")) == TEXT("lowerarm_l");
	if (!bValidChain)
	{
		if (!bLoggedWristError)
		{
			UE_LOG(LogMyFps, Error,
				TEXT("%s: Quantum wrist computer requires upperarm_l -> lowerarm_l -> hand_l; keeping locomotion pose."),
				*GetName());
			bLoggedWristError = true;
		}
		Proxy.WristAlpha = 0.0f;
		return;
	}
	Proxy.bWristTargetValid = Character->GetWristComputerArmTarget(Proxy.WristForearm, Proxy.WristHandLocal);
	if (!Proxy.bWristTargetValid && !bLoggedWristTargetError)
	{
		UE_LOG(LogMyFps, Error,
			TEXT("%s: Quantum wrist computer has an invalid physical mount or nonfinite view goal; keeping locomotion pose."),
			*GetName());
		bLoggedWristTargetError = true;
	}
	const float Target = Character->IsWristComputerRaised() && Proxy.bWristTargetValid ? 1.0f : 0.0f;
	const float Blend = 1.0f - FMath::Exp(
		-FMath::Max(0.1f, Character->WristComputerTransitionSpeed) * FMath::Max(0.0f, DeltaSeconds));
	Proxy.WristAlpha = FMath::Lerp(Proxy.WristAlpha, Target, Blend);
	if (FMath::Abs(Proxy.WristAlpha - Target) < 0.0001f) { Proxy.WristAlpha = Target; }
}
