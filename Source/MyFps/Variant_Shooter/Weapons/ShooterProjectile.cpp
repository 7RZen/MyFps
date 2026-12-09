// Copyright Epic Games, Inc. All Rights Reserved.


#include "ShooterProjectile.h"
#include "Components/SphereComponent.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "GameFramework/Character.h"
#include "Kismet/GameplayStatics.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Controller.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "MyFps.h"
#include "Net/UnrealNetwork.h"

AShooterProjectile::AShooterProjectile()
{
	bReplicates = true;
	SetReplicateMovement(true);
	PrimaryActorTick.bCanEverTick = true;

	// create the collision component and assign it as the root
	RootComponent = CollisionComponent = CreateDefaultSubobject<USphereComponent>(TEXT("Collision Component"));

	CollisionComponent->SetSphereRadius(16.0f);
	CollisionComponent->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	CollisionComponent->SetCollisionResponseToAllChannels(ECR_Block);
	CollisionComponent->CanCharacterStepUpOn = ECB_No;

	// create the projectile movement component. No need to attach it because it's not a Scene Component
	ProjectileMovement = CreateDefaultSubobject<UProjectileMovementComponent>(TEXT("Projectile Movement"));

	ProjectileMovement->InitialSpeed = 3000.0f;
	ProjectileMovement->MaxSpeed = 3000.0f;
	ProjectileMovement->bShouldBounce = true;

	// set the default damage type
	HitDamageType = UDamageType::StaticClass();
}

void AShooterProjectile::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AShooterProjectile, bHit);
	DOREPLIFETIME_CONDITION(AShooterProjectile, ImpactEffectScale, COND_InitialOnly);
}

void AShooterProjectile::OnRep_Hit()
{
	if (bHit)
	{
		CollisionComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ProjectileMovement->StopMovementImmediately();
		SetActorHiddenInGame(true);
	}
}

void AShooterProjectile::MulticastImpact_Implementation(const FHitResult& Hit)
{
	SpawnImpactEffect(Hit);
}

void AShooterProjectile::ConfigureAmmo(bool bExplosive, float AlternateRadius)
{
	if (!HasAuthority() || bAmmoConfigured || IsActorInitialized())
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: ammo must be configured once during deferred spawn."), *GetName());
		return;
	}
	bAmmoConfigured = true;
	bAlternateAmmo = bExplosive;
	AmmoExplosionRadius = FMath::Max(1.0f, AlternateRadius);
}

void AShooterProjectile::PostInitializeComponents()
{
	// Native and Blueprint construction have finished; never alter the class defaults.
	if (bAmmoConfigured && bAlternateAmmo)
	{
		constexpr float AlternateAmmoMultiplier = 2.0f;
		HitDamage *= AlternateAmmoMultiplier;
		ImpactEffectScale *= AlternateAmmoMultiplier;
		if (!bExplodeOnHit) { ExplosionRadius = AmmoExplosionRadius; }
		bExplodeOnHit = true;
	}
	Super::PostInitializeComponents();
}

void AShooterProjectile::BeginPlay()
{
	if (HasAuthority() && GetNetMode() != NM_Standalone)
	{
		SetReplicates(true);
		SetReplicateMovement(true);
	}
	if (!HasAuthority())
	{
		// Clients interpolate authoritative movement; no local collision, bounce or hit simulation.
		ProjectileMovement->Deactivate();
		CollisionComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	// Movement ignores are directional. A hand-animated muzzle can spawn inside
	// the shooter: ignoring only its pawn on our sweep still lets its movement
	// capsule depenetrate against this projectile and shove the shooter.
	// Set up both directions before Blueprint BeginPlay can run movement queries.
	if (APawn* Shooter = GetInstigator())
	{
		CollisionComponent->IgnoreActorWhenMoving(Shooter, true);
		if (UPrimitiveComponent* ShooterRoot = Cast<UPrimitiveComponent>(Shooter->GetRootComponent()))
		{
			MovementIgnoredShooterRoot = ShooterRoot;
			ShooterRoot->IgnoreActorWhenMoving(this, true);
		}
	}

	Super::BeginPlay();
	if (!HasAuthority()) { OnRep_Hit(); }
}

void AShooterProjectile::EndPlay(EEndPlayReason::Type EndPlayReason)
{
	// Infinite-ammo streams must not accumulate projectiles on the shooter's
	// movement ignore list. The weak component also tolerates shooter teardown.
	if (UPrimitiveComponent* ShooterRoot = MovementIgnoredShooterRoot.Get())
	{
		ShooterRoot->IgnoreActorWhenMoving(this, false);
	}
	MovementIgnoredShooterRoot.Reset();

	// clear the destruction timer
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(DestructionTimer);
	}

	Super::EndPlay(EndPlayReason);
}

void AShooterProjectile::NotifyHit(class UPrimitiveComponent* MyComp, AActor* Other,
                                   class UPrimitiveComponent* OtherComp, bool bSelfMoved, FVector HitLocation,
                                   FVector HitNormal, FVector NormalImpulse, const FHitResult& Hit)
{
	// ignore if we've already hit something else
	if (!HasAuthority() || GetNetMode() == NM_Client || bHit)
	{
		return;
	}

	bHit = true;
	ProjectileMovement->StopMovementImmediately();
	ForceNetUpdate();

	// disable collision on the projectile
	CollisionComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	// make AI perception noise
	MakeNoise(NoiseLoudness, GetInstigator(), GetActorLocation(), NoiseRange, NoiseTag);

	if (bExplodeOnHit)
	{
		// apply explosion damage centered on the projectile
		ExplosionCheck(GetActorLocation());
	}
	else
	{
		// single hit projectile. Process the collided actor
		ProcessHit(Other, OtherComp, Hit.ImpactPoint, -Hit.ImpactNormal);
	}

	// Cosmetic only, shared by normal and alternate bullets. Keep damage and the
	// existing BP hit path (including grenade effects) in their original order.
	MulticastImpact(Hit);

	// pass control to BP for any extra effects
	BP_OnProjectileHit(Hit);

	// check if we should schedule deferred destruction of the projectile
	if (DeferredDestructionTime > 0.0f)
	{
		GetWorld()->GetTimerManager().SetTimer(DestructionTimer, this, &AShooterProjectile::OnDeferredDestruction,
		                                       DeferredDestructionTime, false);
	}
	else
	{
		// destroy the projectile right away
		Destroy();
	}
}

void AShooterProjectile::SpawnImpactEffect(const FHitResult& Hit)
{
	if (!ImpactEffectClass || GetNetMode() == NM_DedicatedServer)
	{
		return;
	}

	if (!Hit.bBlockingHit || Hit.bStartPenetrating || Hit.ImpactPoint.ContainsNaN()
		|| Hit.ImpactNormal.ContainsNaN() || Hit.ImpactNormal.IsNearlyZero())
	{
		UE_LOG(LogMyFps, Warning, TEXT("%s: skipping impact visual for invalid surface hit."), *GetName());
		return;
	}

	const FVector Normal = Hit.ImpactNormal.GetSafeNormal();
	// 1 cm outward avoids clipping/z-fighting. The projectile sphere centre is
	// 8.5 cm from a wall, and is deliberately NOT used for visual placement.
	const FTransform Transform(Normal.Rotation(), Hit.ImpactPoint + Normal,
	                           FVector(FMath::Clamp(ImpactEffectScale, 0.001f, 1.0f)));
	UWorld* World = GetWorld();
	AActor* Effect = World->SpawnActorDeferred<AActor>(ImpactEffectClass, Transform, nullptr, nullptr,
	                                                 ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Effect)
	{
		UE_LOG(LogMyFps, Error, TEXT("%s: could not spawn cosmetic impact %s."),
		       *GetName(), *GetNameSafe(ImpactEffectClass.Get()));
		return;
	}

	// Not owned by or attached to the bullet: even immediate bullet destruction
	// cannot cancel the flash. Hard class references are loaded/cooked with the BP.
	Effect->SetActorEnableCollision(false);
	Effect->FinishSpawning(Transform);
	if (IsValid(Effect))
	{
		Effect->SetActorEnableCollision(false);
		Effect->SetLifeSpan(FMath::Clamp(ImpactEffectLifetime, 0.01f, 0.5f));
	}
}

void AShooterProjectile::ExplosionCheck(const FVector& ExplosionCenter)
{
	if (!HasAuthority() || GetNetMode() == NM_Client) { return; }
	// do a sphere overlap check look for nearby actors to damage
	TArray<FOverlapResult> Overlaps;

	FCollisionShape OverlapShape;
	OverlapShape.SetSphere(ExplosionRadius);

	FCollisionObjectQueryParams ObjectParams;
	ObjectParams.AddObjectTypesToQuery(ECC_Pawn);
	ObjectParams.AddObjectTypesToQuery(ECC_WorldDynamic);
	ObjectParams.AddObjectTypesToQuery(ECC_PhysicsBody);

	FCollisionQueryParams QueryParams;
	QueryParams.AddIgnoredActor(this);
	if (!bDamageOwner)
	{
		QueryParams.AddIgnoredActor(GetInstigator());
	}

	GetWorld()->OverlapMultiByObjectType(Overlaps, ExplosionCenter, FQuat::Identity, ObjectParams, OverlapShape,
	                                     QueryParams);

	TArray<AActor*> DamagedActors;

	// process the overlap results
	for (const FOverlapResult& CurrentOverlap : Overlaps)
	{
		if (!IsValid(CurrentOverlap.GetActor()))
		{
			continue;
		}
		// overlaps may return the same actor multiple times per each component overlapped
		// ensure we only damage each actor once by adding it to a damaged list
		if (DamagedActors.Find(CurrentOverlap.GetActor()) == INDEX_NONE)
		{
			DamagedActors.Add(CurrentOverlap.GetActor());

			// apply physics force away from the explosion
			const FVector& ExplosionDir = CurrentOverlap.GetActor()->GetActorLocation() - GetActorLocation();

			// push and/or damage the overlapped actor
			ProcessHit(CurrentOverlap.GetActor(), CurrentOverlap.GetComponent(), GetActorLocation(),
			           ExplosionDir.GetSafeNormal());
		}
	}
}

void AShooterProjectile::ProcessHit(AActor* HitActor, UPrimitiveComponent* HitComp, const FVector& HitLocation,
                                    const FVector& HitDirection)
{
	if (!HasAuthority() || GetNetMode() == NM_Client) { return; }
	// have we hit a character?
	if (ACharacter* HitCharacter = Cast<ACharacter>(HitActor))
	{
		// ignore the owner of this projectile
		if (HitCharacter != GetOwner() || bDamageOwner)
		{
			// apply damage to the character
			// A fired grenade may outlive its shooter (death/respawn/level teardown).
			APawn* InstigatorPawn = GetInstigator();
			UGameplayStatics::ApplyDamage(HitCharacter, HitDamage,
			                              IsValid(InstigatorPawn) ? InstigatorPawn->GetController() : nullptr, this,
			                              HitDamageType);
		}
	}

	// have we hit a physics object?
	if (IsValid(HitComp) && HitComp->IsSimulatingPhysics())
	{
		// give some physics impulse to the object
		HitComp->AddImpulseAtLocation(HitDirection * PhysicsForce, HitLocation);
	}
}

void AShooterProjectile::OnDeferredDestruction()
{
	// destroy this actor
	Destroy();
}

void AShooterProjectile::SetNoiseTag(const FName& Tag)
{
	NoiseTag = Tag;
}
