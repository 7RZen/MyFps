#pragma once

#include "CoreMinimal.h"
#include "Engine/GameInstance.h"
#include "MyFpsOnlineGameInstance.generated.h"

class AMyFpsNetworkGameMode;
class UNetDriver;
struct FMyFpsOnlineSessionData;

UENUM(BlueprintType)
enum class EMyFpsOnlineOperation : uint8
{
	RegisterDedicatedServer,
	FindDedicatedServers,
	JoinDedicatedServer,
	DestroySession,
	Connection
};

UENUM(BlueprintType)
enum class EMyFpsOnlineSessionState : uint8
{
	Idle,
	Creating,
	Starting,
	Hosting,
	Searching,
	Joining,
	Joined,
	Destroying,
	/** An OSS session remains after a failure. Explicitly destroy it before retrying. */
	RecoveryRequired
};

/** UI-safe snapshot. SessionId, not a mutable array index, identifies the join request. */
USTRUCT(BlueprintType)
struct MYFPS_API FMyFpsOnlineServer
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Online")
	FString SessionId;

	UPROPERTY(BlueprintReadOnly, Category="Online")
	FString ServerName;

	UPROPERTY(BlueprintReadOnly, Category="Online")
	FString MapName;

	UPROPERTY(BlueprintReadOnly, Category="Online")
	int32 CurrentPlayers = 0;

	UPROPERTY(BlueprintReadOnly, Category="Online")
	int32 MaxPlayers = 0;

	UPROPERTY(BlueprintReadOnly, Category="Online")
	int32 PingMilliseconds = 0;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FMyFpsOnlineOperationResult,
	EMyFpsOnlineOperation, Operation, bool, bSuccess, const FString&, Error);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FMyFpsOnlineSearchResult,
	bool, bSuccess, const TArray<FMyFpsOnlineServer>&, Servers, const FString&, Error);

/**
 * Steam OSS v1 dedicated-session lifecycle. Never creates a LAN, presence or lobby session.
 * Init is passive, preserving standalone; only the network GameMode requests server registration.
 * BP flow: FindDedicatedServers -> OnServerSearchComplete -> JoinDedicatedServer(SessionId).
 * A true function return means submitted, not completed. Bind result delegates BEFORE calling.
 */
UCLASS()
class MYFPS_API UMyFpsOnlineGameInstance : public UGameInstance
{
	GENERATED_BODY()

public:
	virtual void Init() override;
	virtual void Shutdown() override;

	/** Native server entry point; validates the calling authoritative network GameMode/world. */
	bool RegisterDedicatedServer(AMyFpsNetworkGameMode* NetworkMode);

	UFUNCTION(BlueprintCallable, Category="Online", meta=(AdvancedDisplay="MaxResults"))
	bool FindDedicatedServers(int32 MaxResults = 100);

	/** ID must come from the most recent successful search. Success means ClientTravel was requested,
	 * not that the network handshake finished; later transport/travel failures report Connection. */
	UFUNCTION(BlueprintCallable, Category="Online")
	bool JoinDedicatedServer(const FString& SessionId);

	/** Destroys this instance's OSS membership/advertisement. Does not choose a menu or disconnect map.
	 * A client UI should travel to its menu after the successful DestroySession result. */
	UFUNCTION(BlueprintCallable, Category="Online")
	bool DestroyOnlineSession();

	UFUNCTION(BlueprintPure, Category="Online")
	EMyFpsOnlineSessionState GetOnlineSessionState() const { return SessionState; }

	/** Every request, including immediate rejection, reports here. Connection reports later failures. */
	UPROPERTY(BlueprintAssignable, Category="Online")
	FMyFpsOnlineOperationResult OnSessionOperationComplete;

	/** Search completion also provides an immutable snapshot for UI list population. */
	UPROPERTY(BlueprintAssignable, Category="Online")
	FMyFpsOnlineSearchResult OnServerSearchComplete;

	UPROPERTY(BlueprintReadOnly, Transient, Category="Online")
	TArray<FMyFpsOnlineServer> FoundServers;

	UPROPERTY(BlueprintReadOnly, Transient, Category="Online")
	FString LastOnlineError;

private:
	bool AcquireSteamSessions(FString& Error);
	bool ValidateClient(FString& Error) const;
	bool Reject(EMyFpsOnlineOperation Operation, const FString& Error);
	void Complete(EMyFpsOnlineOperation Operation, bool bSuccess, const FString& Error);
	void ClearOperationDelegates();
	void FailAndCleanup(EMyFpsOnlineOperation Operation, const FString& Error);
	bool BeginSessionDestroy(EMyFpsOnlineOperation CompletionOperation, const FString& OriginalError);
	void HandleCreateComplete(FName SessionName, bool bSuccess, uint64 Request);
	void HandleStartComplete(FName SessionName, bool bSuccess, uint64 Request);
	void HandleFindComplete(bool bSuccess, uint64 Request);
	void HandleJoinComplete(FName SessionName, int32 Result, uint64 Request);
	void HandleDestroyComplete(FName SessionName, bool bSuccess, uint64 Request);
	void HandleServiceFailure(const FString& Error);
	void HandleNetworkFailure(UWorld* World, UNetDriver* Driver, ENetworkFailure::Type FailureType,
		const FString& Error);
	void HandleTravelFailure(UWorld* World, ETravelFailure::Type FailureType, const FString& Error);

	// OSS types stay private to the .cpp: the module's OnlineSubsystem dependencies are private.
	TSharedPtr<FMyFpsOnlineSessionData> OnlineData;
	FDelegateHandle NetworkFailureHandle;
	FDelegateHandle TravelFailureHandle;

	UPROPERTY(Transient)
	EMyFpsOnlineSessionState SessionState = EMyFpsOnlineSessionState::Idle;

	uint64 RequestSerial = 0;
	bool bShuttingDown = false;
};
