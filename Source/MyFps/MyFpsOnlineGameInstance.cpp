#include "MyFpsOnlineGameInstance.h"
#include "MyFps.h"
#include "MyFpsNetworkGameMode.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/PendingNetGame.h"
#include "Engine/World.h"
#include "GameFramework/OnlineReplStructs.h"
#include "GameFramework/PlayerController.h"
#include "Interfaces/OnlineSessionInterface.h"
#include "Kismet/GameplayStatics.h"
#include "Online/OnlineSessionNames.h"
#include "OnlineSessionSettings.h"
#include "OnlineSubsystem.h"
#include "OnlineSubsystemNames.h"
#include "OnlineSubsystemUtils.h"

namespace MyFpsOnline
{
	const FString Ruleset(TEXT("MyFpsFFA"));
	const TCHAR* SteamSetupError = TEXT("Steam OSS/session initialization failed. Enable/configure OnlineSubsystemSteam, "
		"supply your own valid Steam AppID through approved config/deployment, and install the required Steam runtime. "
		"Clients must run Steam and sign in. No NULL, LAN or lobby fallback is supported.");

	bool IsSupportedServer(const FOnlineSessionSearchResult& Result)
	{
		const FOnlineSessionSettings& Settings = Result.Session.SessionSettings;
		FString GameMode;
		return Result.IsSessionInfoValid() && Settings.bIsDedicated && Settings.bShouldAdvertise && !Settings.bIsLANMatch
			&& !Settings.bUsesPresence && !Settings.bUseLobbiesIfAvailable
			&& !Settings.bAllowJoinViaPresence && !Settings.bAllowJoinViaPresenceFriendsOnly
			&& !Settings.bUseLobbiesVoiceChatIfAvailable
			&& Settings.bAllowJoinInProgress && Settings.NumPublicConnections == AMyFpsNetworkGameMode::PlayerLimit
			&& Settings.NumPrivateConnections == 0
			&& Settings.Get(SETTING_GAMEMODE, GameMode) && GameMode == Ruleset;
	}
}

/** Non-UObject data, accessed only on the game thread. OSS owns the asynchronous tasks. */
struct FMyFpsOnlineSessionData
{
	IOnlineSessionPtr Sessions;
	TSharedPtr<FOnlineSessionSearch> Search;
	TArray<FOnlineSessionSearchResult> Results;
	TWeakObjectPtr<APlayerController> JoiningController;
	FDelegateHandle CreateHandle;
	FDelegateHandle StartHandle;
	FDelegateHandle FindHandle;
	FDelegateHandle JoinHandle;
	FDelegateHandle DestroyHandle;
	FDelegateHandle FailureHandle;
	EMyFpsOnlineOperation DestroyCompletion = EMyFpsOnlineOperation::DestroySession;
	FString OriginalError;
	FString DeferredFailure;
	FString HostedMap;
	// Set only for travel issued after our successful OSS join, never for arbitrary ClientTravel.
	FString JoinedTravelAddress;
	bool bOwnsNamedSession = false;
};

void UMyFpsOnlineGameInstance::Init()
{
	check(IsInGameThread());
	OnlineData = MakeShared<FMyFpsOnlineSessionData>();
	bShuttingDown = false;
	if (GEngine)
	{
		NetworkFailureHandle = GEngine->OnNetworkFailure().AddUObject(this, &UMyFpsOnlineGameInstance::HandleNetworkFailure);
		TravelFailureHandle = GEngine->OnTravelFailure().AddUObject(this, &UMyFpsOnlineGameInstance::HandleTravelFailure);
	}
	Super::Init(); // ReceiveInit may bind UI or submit a client request.
}

bool UMyFpsOnlineGameInstance::AcquireSteamSessions(FString& Error)
{
	check(IsInGameThread());
	if (bShuttingDown || !OnlineData || !GetWorld())
	{
		Error = TEXT("Online request requires an initialized GameInstance with a live world.");
		return false;
	}
	// World-aware lookup isolates PIE instances. Detect and reject the engine's NULL fallback.
	IOnlineSubsystem* Subsystem = Online::GetSubsystem(GetWorld());
	if (!Subsystem || Subsystem->GetSubsystemName() != STEAM_SUBSYSTEM || !Subsystem->IsEnabled()
		|| Subsystem->GetAppId().IsEmpty() || Subsystem->GetAppId() == TEXT("0"))
	{
		Error = MyFpsOnline::SteamSetupError;
		return false;
	}
	const IOnlineSessionPtr Sessions = Subsystem->GetSessionInterface();
	if (!Sessions.IsValid())
	{
		Error = MyFpsOnline::SteamSetupError;
		return false;
	}
	if (OnlineData->Sessions != Sessions)
	{
		if (OnlineData->Sessions.IsValid())
		{
			Error = TEXT("Steam session interface changed during this GameInstance lifetime; restart before retrying.");
			return false;
		}
		OnlineData->Sessions = Sessions;
		// UE Steam async task TriggerDelegates runs on the game thread. Weak binding also tolerates shutdown.
		OnlineData->FailureHandle = Sessions->AddOnSessionFailureDelegate_Handle(
			FOnSessionFailureDelegate::CreateWeakLambda(this, [this](const FUniqueNetId&, ESessionFailure::Type Failure)
			{
				HandleServiceFailure(FString::Printf(TEXT("Steam session service failure: %s."), LexToString(Failure)));
			}));
	}
	return true;
}

bool UMyFpsOnlineGameInstance::ValidateClient(FString& Error) const
{
	check(IsInGameThread());
	const UWorld* World = GetWorld();
	const ULocalPlayer* Player = GetFirstGamePlayer();
	const APlayerController* PC = GetFirstLocalPlayerController(World);
	if (!World || World->bIsTearingDown || World->GetNetMode() == NM_DedicatedServer
		|| World->GetNetMode() == NM_ListenServer || !Player || !IsValid(PC) || !PC->IsLocalController())
	{
		Error = TEXT("Find/join requires a live local player controller on a client or standalone frontend, not a hosting server.");
		return false;
	}
	const FUniqueNetIdRepl Id = Player->GetPreferredUniqueNetId();
	if (!Id.IsV1() || !Id.IsValid() || Id->GetType() != STEAM_SUBSYSTEM)
	{
		Error = TEXT("No valid local Steam user ID. Run Steam, sign in, and launch the Steam-enabled client before finding/joining.");
		return false;
	}
	return true;
}

bool UMyFpsOnlineGameInstance::Reject(EMyFpsOnlineOperation Operation, const FString& Error)
{
	Complete(Operation, false, Error);
	return false;
}

void UMyFpsOnlineGameInstance::Complete(EMyFpsOnlineOperation Operation, bool bSuccess, const FString& Error)
{
	check(IsInGameThread());
	if (bShuttingDown) { return; }
	LastOnlineError = bSuccess ? FString() : Error;
	if (bSuccess)
	{
		UE_LOG(LogMyFps, Log, TEXT("Online operation %s completed."), *UEnum::GetValueAsString(Operation));
	}
	else
	{
		UE_LOG(LogMyFps, Error, TEXT("Online operation %s failed: %s"), *UEnum::GetValueAsString(Operation), *Error);
	}
	// Blueprint listeners can immediately submit another request; never expose references to mutable results.
	const TArray<FMyFpsOnlineServer> Snapshot = FoundServers;
	OnSessionOperationComplete.Broadcast(Operation, bSuccess, Error);
	if (!bShuttingDown && Operation == EMyFpsOnlineOperation::FindDedicatedServers)
	{
		const TArray<FMyFpsOnlineServer> Empty;
		OnServerSearchComplete.Broadcast(bSuccess, bSuccess ? Snapshot : Empty, Error);
	}
}

void UMyFpsOnlineGameInstance::ClearOperationDelegates()
{
	check(IsInGameThread());
	if (!OnlineData || !OnlineData->Sessions.IsValid()) { return; }
	const IOnlineSessionPtr Sessions = OnlineData->Sessions;
	Sessions->ClearOnCreateSessionCompleteDelegate_Handle(OnlineData->CreateHandle);
	Sessions->ClearOnStartSessionCompleteDelegate_Handle(OnlineData->StartHandle);
	Sessions->ClearOnFindSessionsCompleteDelegate_Handle(OnlineData->FindHandle);
	Sessions->ClearOnJoinSessionCompleteDelegate_Handle(OnlineData->JoinHandle);
	Sessions->ClearOnDestroySessionCompleteDelegate_Handle(OnlineData->DestroyHandle);
	OnlineData->CreateHandle.Reset();
	OnlineData->StartHandle.Reset();
	OnlineData->FindHandle.Reset();
	OnlineData->JoinHandle.Reset();
	OnlineData->DestroyHandle.Reset();
}

bool UMyFpsOnlineGameInstance::RegisterDedicatedServer(AMyFpsNetworkGameMode* NetworkMode)
{
	check(IsInGameThread());
	const EMyFpsOnlineOperation Operation = EMyFpsOnlineOperation::RegisterDedicatedServer;
	UWorld* World = GetWorld();
	if (!IsValid(NetworkMode) || !World || World->bIsTearingDown || NetworkMode->GetWorld() != World
		|| World->GetAuthGameMode() != NetworkMode || !NetworkMode->HasAuthority()
		|| World->GetNetMode() != NM_DedicatedServer)
	{
		return Reject(Operation, TEXT("Dedicated registration may only be requested by this world's authoritative MyFpsNetworkGameMode."));
	}
	FString Error;
	if (!AcquireSteamSessions(Error)) { return Reject(Operation, Error); }
	const IOnlineSessionPtr Sessions = OnlineData->Sessions;
	const FString Map = UGameplayStatics::GetCurrentLevelName(World, true);
	const FNamedOnlineSession* Existing = Sessions->GetNamedSession(NAME_GameSession);
	if (SessionState == EMyFpsOnlineSessionState::Hosting && OnlineData->bOwnsNamedSession && Existing
		&& Existing->SessionState == EOnlineSessionState::InProgress && Existing->SessionSettings.bIsDedicated
		&& OnlineData->HostedMap == Map)
	{
		Complete(Operation, true, FString()); // Verified, already started registration (e.g. repeated InitGame).
		return true;
	}
	if (SessionState != EMyFpsOnlineSessionState::Idle || Existing)
	{
		return Reject(Operation, TEXT("A session/request already exists. Finish or explicitly destroy it before registering another server/map."));
	}

	FOnlineSessionSettings Settings;
	Settings.NumPublicConnections = AMyFpsNetworkGameMode::PlayerLimit;
	Settings.NumPrivateConnections = 0;
	Settings.bIsDedicated = true;
	Settings.bShouldAdvertise = true;
	Settings.bAllowJoinInProgress = true;
	Settings.bIsLANMatch = false;
	Settings.bUsesPresence = false;
	Settings.bAllowJoinViaPresence = false;
	Settings.bAllowJoinViaPresenceFriendsOnly = false;
	Settings.bAllowInvites = false;
	Settings.bUseLobbiesIfAvailable = false;
	Settings.bUseLobbiesVoiceChatIfAvailable = false;
	Settings.Set(SETTING_MAPNAME, Map, EOnlineDataAdvertisementType::ViaOnlineService);
	Settings.Set(SETTING_GAMEMODE, MyFpsOnline::Ruleset, EOnlineDataAdvertisementType::ViaOnlineService);

	SessionState = EMyFpsOnlineSessionState::Creating;
	OnlineData->HostedMap = Map;
	OnlineData->DeferredFailure.Reset();
	OnlineData->bOwnsNamedSession = true;
	const uint64 Request = ++RequestSerial;
	OnlineData->CreateHandle = Sessions->AddOnCreateSessionCompleteDelegate_Handle(
		FOnCreateSessionCompleteDelegate::CreateUObject(this, &UMyFpsOnlineGameInstance::HandleCreateComplete, Request));
	// Dedicated Steam CreateSession does not require a ULocalPlayer/hosting user ID.
	const bool bSubmitted = Sessions->CreateSession(0, NAME_GameSession, Settings);
	if (!bSubmitted && Request == RequestSerial && SessionState == EMyFpsOnlineSessionState::Creating)
	{
		HandleCreateComplete(NAME_GameSession, false, Request);
	}
	return bSubmitted;
}

void UMyFpsOnlineGameInstance::HandleCreateComplete(FName SessionName, bool bSuccess, uint64 Request)
{
	check(IsInGameThread());
	if (bShuttingDown || Request != RequestSerial || SessionName != NAME_GameSession
		|| SessionState != EMyFpsOnlineSessionState::Creating) { return; }
	ClearOperationDelegates();
	if (!bSuccess || !OnlineData->DeferredFailure.IsEmpty())
	{
		const FString DeferredFailure = MoveTemp(OnlineData->DeferredFailure);
		FailAndCleanup(EMyFpsOnlineOperation::RegisterDedicatedServer,
			!DeferredFailure.IsEmpty() ? DeferredFailure
				: FString::Printf(TEXT("Steam CreateSession failed. %s Check server Steam initialization/advertisement logs and connectivity."),
					MyFpsOnline::SteamSetupError));
		return;
	}
	SessionState = EMyFpsOnlineSessionState::Starting;
	const IOnlineSessionPtr Sessions = OnlineData->Sessions;
	OnlineData->StartHandle = Sessions->AddOnStartSessionCompleteDelegate_Handle(
		FOnStartSessionCompleteDelegate::CreateUObject(this, &UMyFpsOnlineGameInstance::HandleStartComplete, Request));
	if (!Sessions->StartSession(NAME_GameSession) && Request == RequestSerial
		&& SessionState == EMyFpsOnlineSessionState::Starting)
	{
		HandleStartComplete(NAME_GameSession, false, Request);
	}
}

void UMyFpsOnlineGameInstance::HandleStartComplete(FName SessionName, bool bSuccess, uint64 Request)
{
	check(IsInGameThread());
	if (bShuttingDown || Request != RequestSerial || SessionName != NAME_GameSession
		|| SessionState != EMyFpsOnlineSessionState::Starting) { return; }
	ClearOperationDelegates();
	const FNamedOnlineSession* Session = OnlineData->Sessions->GetNamedSession(NAME_GameSession);
	if (!bSuccess || !Session || Session->SessionState != EOnlineSessionState::InProgress
		|| !OnlineData->DeferredFailure.IsEmpty())
	{
		const FString DeferredFailure = MoveTemp(OnlineData->DeferredFailure);
		FailAndCleanup(EMyFpsOnlineOperation::RegisterDedicatedServer,
			!DeferredFailure.IsEmpty() ? DeferredFailure
				: TEXT("Steam StartSession failed or did not enter InProgress; the server has not been successfully registered."));
		return;
	}
	SessionState = EMyFpsOnlineSessionState::Hosting;
	Complete(EMyFpsOnlineOperation::RegisterDedicatedServer, true, FString());
}

bool UMyFpsOnlineGameInstance::FindDedicatedServers(int32 MaxResults)
{
	check(IsInGameThread());
	const EMyFpsOnlineOperation Operation = EMyFpsOnlineOperation::FindDedicatedServers;
	FString Error;
	if (!AcquireSteamSessions(Error) || !ValidateClient(Error)) { return Reject(Operation, Error); }
	if (MaxResults < 1 || MaxResults > 200)
	{
		return Reject(Operation, TEXT("MaxResults must be between 1 and 200."));
	}
	if (SessionState != EMyFpsOnlineSessionState::Idle || OnlineData->Sessions->GetNamedSession(NAME_GameSession))
	{
		return Reject(Operation, TEXT("Finish the current request or destroy the current session before searching."));
	}
	OnlineData->Results.Reset();
	FoundServers.Reset();
	OnlineData->Search = MakeShared<FOnlineSessionSearch>();
	OnlineData->Search->bIsLanQuery = false;
	OnlineData->Search->MaxSearchResults = MaxResults;
	OnlineData->Search->TimeoutInSeconds = 30.0f;
	OnlineData->Search->QuerySettings.Set(SEARCH_LOBBIES, false, EOnlineComparisonOp::Equals);
	// UE 5.8 Steam's server-list implementation reads this particular filter as int32, not bool.
	OnlineData->Search->QuerySettings.Set(SEARCH_DEDICATED_ONLY, int32(1), EOnlineComparisonOp::Equals);
	SessionState = EMyFpsOnlineSessionState::Searching;
	const uint64 Request = ++RequestSerial;
	const IOnlineSessionPtr Sessions = OnlineData->Sessions;
	OnlineData->FindHandle = Sessions->AddOnFindSessionsCompleteDelegate_Handle(
		FOnFindSessionsCompleteDelegate::CreateUObject(this, &UMyFpsOnlineGameInstance::HandleFindComplete, Request));
	const FUniqueNetIdRepl Id = GetFirstGamePlayer()->GetPreferredUniqueNetId();
	const bool bSubmitted = Sessions->FindSessions(*Id, OnlineData->Search.ToSharedRef());
	if (!bSubmitted && Request == RequestSerial && SessionState == EMyFpsOnlineSessionState::Searching)
	{
		HandleFindComplete(false, Request);
	}
	return bSubmitted;
}

void UMyFpsOnlineGameInstance::HandleFindComplete(bool bSuccess, uint64 Request)
{
	check(IsInGameThread());
	if (bShuttingDown || Request != RequestSerial || SessionState != EMyFpsOnlineSessionState::Searching) { return; }
	ClearOperationDelegates();
	bSuccess = bSuccess && OnlineData->Search.IsValid()
		&& OnlineData->Search->SearchState == EOnlineAsyncTaskState::Done;
	if (bSuccess)
	{
		for (const FOnlineSessionSearchResult& Result : OnlineData->Search->SearchResults)
		{
			// Steam does not implement arbitrary query filters: enforce our ruleset/settings on returned data too.
			if (!MyFpsOnline::IsSupportedServer(Result)) { continue; }
			FMyFpsOnlineServer Server;
			Server.SessionId = Result.GetSessionIdStr();
			if (Server.SessionId.IsEmpty()
				|| FoundServers.ContainsByPredicate([&Server](const FMyFpsOnlineServer& Entry) { return Entry.SessionId == Server.SessionId; }))
			{
				continue;
			}
			Server.ServerName = Result.Session.OwningUserName;
			Result.Session.SessionSettings.Get(SETTING_MAPNAME, Server.MapName);
			Server.MaxPlayers = Result.Session.SessionSettings.NumPublicConnections;
			Server.CurrentPlayers = FMath::Clamp(Server.MaxPlayers - Result.Session.NumOpenPublicConnections, 0, Server.MaxPlayers);
			Server.PingMilliseconds = Result.PingInMs;
			FoundServers.Add(MoveTemp(Server));
			OnlineData->Results.Add(Result);
		}
	}
	OnlineData->Search.Reset();
	SessionState = EMyFpsOnlineSessionState::Idle;
	Complete(EMyFpsOnlineOperation::FindDedicatedServers, bSuccess,
		bSuccess ? FString() : TEXT("Steam server search failed. Check Steam login, AppID, query connectivity and OSS logs."));
}

bool UMyFpsOnlineGameInstance::JoinDedicatedServer(const FString& SessionId)
{
	check(IsInGameThread());
	const EMyFpsOnlineOperation Operation = EMyFpsOnlineOperation::JoinDedicatedServer;
	FString Error;
	if (!AcquireSteamSessions(Error) || !ValidateClient(Error)) { return Reject(Operation, Error); }
	const IOnlineSessionPtr Sessions = OnlineData->Sessions;
	if (SessionState != EMyFpsOnlineSessionState::Idle || Sessions->GetNamedSession(NAME_GameSession))
	{
		return Reject(Operation, TEXT("Finish the current request or destroy the current session before joining."));
	}
	const FOnlineSessionSearchResult* Cached = OnlineData->Results.FindByPredicate(
		[&SessionId](const FOnlineSessionSearchResult& Entry) { return Entry.GetSessionIdStr() == SessionId; });
	if (!Cached || !MyFpsOnline::IsSupportedServer(*Cached))
	{
		return Reject(Operation, TEXT("Session ID is not a supported result from the latest search. Search again."));
	}
	if (Cached->Session.NumOpenPublicConnections <= 0)
	{
		return Reject(Operation, TEXT("The selected server is full. Refresh the server list."));
	}
	const FOnlineSessionSearchResult Desired = *Cached; // A synchronous completion may invalidate the cached array.
	SessionState = EMyFpsOnlineSessionState::Joining;
	OnlineData->JoiningController = GetFirstLocalPlayerController(GetWorld());
	OnlineData->DeferredFailure.Reset();
	OnlineData->bOwnsNamedSession = true;
	const uint64 Request = ++RequestSerial;
	OnlineData->JoinHandle = Sessions->AddOnJoinSessionCompleteDelegate_Handle(
		FOnJoinSessionCompleteDelegate::CreateWeakLambda(this,
			[this, Request](FName Name, EOnJoinSessionCompleteResult::Type Result)
			{
				HandleJoinComplete(Name, static_cast<int32>(Result), Request);
			}));
	const FUniqueNetIdRepl Id = GetFirstGamePlayer()->GetPreferredUniqueNetId();
	const bool bSubmitted = Sessions->JoinSession(*Id, NAME_GameSession, Desired);
	if (!bSubmitted && Request == RequestSerial && SessionState == EMyFpsOnlineSessionState::Joining)
	{
		HandleJoinComplete(NAME_GameSession, static_cast<int32>(EOnJoinSessionCompleteResult::UnknownError), Request);
	}
	return bSubmitted;
}

void UMyFpsOnlineGameInstance::HandleJoinComplete(FName SessionName, int32 Result, uint64 Request)
{
	check(IsInGameThread());
	if (bShuttingDown || Request != RequestSerial || SessionName != NAME_GameSession
		|| SessionState != EMyFpsOnlineSessionState::Joining) { return; }
	ClearOperationDelegates();
	const EMyFpsOnlineOperation Operation = EMyFpsOnlineOperation::JoinDedicatedServer;
	if (Result != static_cast<int32>(EOnJoinSessionCompleteResult::Success) || !OnlineData->DeferredFailure.IsEmpty())
	{
		const FString DeferredFailure = MoveTemp(OnlineData->DeferredFailure);
		FailAndCleanup(Operation, !DeferredFailure.IsEmpty() ? DeferredFailure
			: FString::Printf(TEXT("Steam JoinSession failed: %s."),
				LexToString(static_cast<EOnJoinSessionCompleteResult::Type>(Result))));
		return;
	}
	FString Address;
	if (!OnlineData->Sessions->GetResolvedConnectString(NAME_GameSession, Address) || Address.IsEmpty())
	{
		FailAndCleanup(Operation, TEXT("Steam joined the session but could not resolve its game connection string. Check server advertisement/net-driver setup."));
		return;
	}
	APlayerController* PC = OnlineData->JoiningController.Get();
	if (!IsValid(PC) || PC->IsActorBeingDestroyed() || !PC->IsLocalController() || PC->GetWorld() != GetWorld()
		|| !GetWorld() || GetWorld()->bIsTearingDown)
	{
		FailAndCleanup(Operation, TEXT("The local controller/world disappeared while joining. No ClientTravel was issued."));
		return;
	}
	OnlineData->JoiningController.Reset();
	SessionState = EMyFpsOnlineSessionState::Joined;
	OnlineData->JoinedTravelAddress = Address;
	PC->ClientTravel(Address, TRAVEL_Absolute);
	if (!bShuttingDown && Request == RequestSerial && SessionState == EMyFpsOnlineSessionState::Joined)
	{
		Complete(Operation, true, FString());
	}
}

void UMyFpsOnlineGameInstance::FailAndCleanup(EMyFpsOnlineOperation Operation, const FString& Error)
{
	check(IsInGameThread());
	ClearOperationDelegates();
	OnlineData->JoiningController.Reset();
	OnlineData->JoinedTravelAddress.Reset();
	if (OnlineData->bOwnsNamedSession && OnlineData->Sessions->GetNamedSession(NAME_GameSession))
	{
		// Do not report completion until rollback finishes; otherwise a UI retry races the stale named session.
		BeginSessionDestroy(Operation, Error);
		return;
	}
	OnlineData->bOwnsNamedSession = false;
	SessionState = EMyFpsOnlineSessionState::Idle;
	Complete(Operation, false, Error);
}

bool UMyFpsOnlineGameInstance::DestroyOnlineSession()
{
	check(IsInGameThread());
	const EMyFpsOnlineOperation Operation = EMyFpsOnlineOperation::DestroySession;
	FString Error;
	if (!AcquireSteamSessions(Error)) { return Reject(Operation, Error); }
	if (SessionState != EMyFpsOnlineSessionState::Hosting && SessionState != EMyFpsOnlineSessionState::Joined
		&& SessionState != EMyFpsOnlineSessionState::RecoveryRequired && SessionState != EMyFpsOnlineSessionState::Idle)
	{
		return Reject(Operation, TEXT("A session operation is in flight. Wait for its completion before destroying."));
	}
	if (OnlineData->bOwnsNamedSession && !OnlineData->Sessions->GetNamedSession(NAME_GameSession))
	{
		// A previously failing backend destruction may have finished after its failure notification.
		OnlineData->bOwnsNamedSession = false;
		SessionState = EMyFpsOnlineSessionState::Idle;
		Complete(Operation, true, FString()); // Verified absence, not an invented backend completion.
		return true;
	}
	if (!OnlineData->bOwnsNamedSession)
	{
		return Reject(Operation, TEXT("This GameInstance has no owned online session to destroy."));
	}
	return BeginSessionDestroy(Operation, FString());
}

bool UMyFpsOnlineGameInstance::BeginSessionDestroy(EMyFpsOnlineOperation CompletionOperation, const FString& OriginalError)
{
	check(IsInGameThread());
	ClearOperationDelegates();
	OnlineData->JoinedTravelAddress.Reset();
	OnlineData->DestroyCompletion = CompletionOperation;
	OnlineData->OriginalError = OriginalError;
	SessionState = EMyFpsOnlineSessionState::Destroying;
	const uint64 Request = ++RequestSerial;
	const IOnlineSessionPtr Sessions = OnlineData->Sessions;
	OnlineData->DestroyHandle = Sessions->AddOnDestroySessionCompleteDelegate_Handle(
		FOnDestroySessionCompleteDelegate::CreateUObject(this, &UMyFpsOnlineGameInstance::HandleDestroyComplete, Request));
	// Steam DestroySession also ends an InProgress session; a separate EndSession race is unnecessary.
	const bool bSubmitted = Sessions->DestroySession(NAME_GameSession);
	if (!bSubmitted && Request == RequestSerial && SessionState == EMyFpsOnlineSessionState::Destroying)
	{
		HandleDestroyComplete(NAME_GameSession, false, Request);
	}
	return bSubmitted;
}

void UMyFpsOnlineGameInstance::HandleDestroyComplete(FName SessionName, bool bSuccess, uint64 Request)
{
	check(IsInGameThread());
	if (bShuttingDown || Request != RequestSerial || SessionName != NAME_GameSession
		|| SessionState != EMyFpsOnlineSessionState::Destroying) { return; }
	ClearOperationDelegates();
	const bool bRemains = OnlineData->Sessions->GetNamedSession(NAME_GameSession) != nullptr;
	const EMyFpsOnlineOperation Operation = OnlineData->DestroyCompletion;
	FString Error = MoveTemp(OnlineData->OriginalError);
	OnlineData->bOwnsNamedSession = bRemains;
	SessionState = bRemains ? EMyFpsOnlineSessionState::RecoveryRequired : EMyFpsOnlineSessionState::Idle;
	if (!bSuccess || bRemains)
	{
		if (!Error.IsEmpty()) { Error += TEXT(" "); }
		Error += bRemains
			? TEXT("Steam DestroySession failed or left a named session. Retry DestroyOnlineSession; do not create/join over it.")
			: TEXT("Steam DestroySession reported failure, though its local named session was removed.");
	}
	const bool bOperationSuccess = bSuccess && !bRemains && Operation == EMyFpsOnlineOperation::DestroySession;
	Complete(Operation, bOperationSuccess, Error);
}

void UMyFpsOnlineGameInstance::HandleServiceFailure(const FString& Error)
{
	check(IsInGameThread());
	if (bShuttingDown || !OnlineData) { return; }
	if (SessionState == EMyFpsOnlineSessionState::Creating || SessionState == EMyFpsOnlineSessionState::Starting
		|| SessionState == EMyFpsOnlineSessionState::Joining)
	{
		// Do not race an uncancellable Create/Join task with destruction of its named session.
		// The outstanding operation's completion (or OSS timeout) performs rollback, never success.
		OnlineData->DeferredFailure = Error;
		UE_LOG(LogMyFps, Error, TEXT("%s Waiting for the in-flight Steam operation to finish before cleanup."), *Error);
	}
	else if (SessionState == EMyFpsOnlineSessionState::Hosting || SessionState == EMyFpsOnlineSessionState::Joined)
	{
		FailAndCleanup(EMyFpsOnlineOperation::Connection, Error);
	}
	else if (SessionState == EMyFpsOnlineSessionState::Searching)
	{
		ClearOperationDelegates();
		++RequestSerial; // Steam search tasks can retain a copy of the old completion delegates.
		if (!OnlineData->Sessions->CancelFindSessions())
		{
			UE_LOG(LogMyFps, Error, TEXT("Steam could not cancel the failed server search."));
		}
		OnlineData->Search.Reset();
		SessionState = EMyFpsOnlineSessionState::Idle;
		Complete(EMyFpsOnlineOperation::FindDedicatedServers, false, Error);
	}
	else if (SessionState == EMyFpsOnlineSessionState::Destroying)
	{
		UE_LOG(LogMyFps, Error, TEXT("%s Session destruction is already pending."), *Error);
	}
}

void UMyFpsOnlineGameInstance::HandleNetworkFailure(UWorld* World, UNetDriver* Driver,
	ENetworkFailure::Type FailureType, const FString& Error)
{
	check(IsInGameThread());
	if (bShuttingDown || !OnlineData) { return; }
	if (!World && Driver && GEngine && FailureType == ENetworkFailure::PendingConnectionFailure
		&& SessionState == EMyFpsOnlineSessionState::Joined && OnlineData->bOwnsNamedSession
		&& !OnlineData->JoinedTravelAddress.IsEmpty())
	{
		// UE broadcasts this with a null world BEFORE CancelPending removes the pending net game.
		// The driver/context AND the destination must belong to our issued session travel.
		// Merely being Joined is insufficient: this is a global engine delegate shared by PIE instances.
		const FWorldContext* Context = GEngine->GetWorldContextFromPendingNetGameNetDriver(Driver);
		const UPendingNetGame* Pending = Context ? Context->PendingNetGame.Get() : nullptr;
		const FURL ExpectedURL(nullptr, *OnlineData->JoinedTravelAddress, TRAVEL_Absolute);
		if (Context && Context->OwningGameInstance == this && Pending && Pending->NetDriver == Driver
			&& ExpectedURL.Valid && Pending->URL.Valid
			&& Pending->URL.Host.Equals(ExpectedURL.Host, ESearchCase::IgnoreCase)
			&& Pending->URL.Port == ExpectedURL.Port)
		{
			FailAndCleanup(EMyFpsOnlineOperation::Connection,
				FString::Printf(TEXT("Pending session connection failed: %s"), *Error));
		}
		return;
	}
	if (World && World->GetGameInstance() == this && World->GetNetMode() != NM_DedicatedServer
		&& World->GetNetMode() != NM_ListenServer
		&& (SessionState == EMyFpsOnlineSessionState::Joining || SessionState == EMyFpsOnlineSessionState::Joined))
	{
		HandleServiceFailure(FString::Printf(TEXT("Network failure (%d): %s"), static_cast<int32>(FailureType), *Error));
	}
}

void UMyFpsOnlineGameInstance::HandleTravelFailure(UWorld* World, ETravelFailure::Type FailureType, const FString& Error)
{
	check(IsInGameThread());
	if (World && World->GetGameInstance() == this
		&& (SessionState == EMyFpsOnlineSessionState::Joining || SessionState == EMyFpsOnlineSessionState::Joined))
	{
		HandleServiceFailure(FString::Printf(TEXT("Client travel failure (%d): %s"), static_cast<int32>(FailureType), *Error));
	}
}

void UMyFpsOnlineGameInstance::Shutdown()
{
	check(IsInGameThread());
	bShuttingDown = true;
	++RequestSerial;
	if (GEngine)
	{
		GEngine->OnNetworkFailure().Remove(NetworkFailureHandle);
		GEngine->OnTravelFailure().Remove(TravelFailureHandle);
	}
	NetworkFailureHandle.Reset();
	TravelFailureHandle.Reset();
	ClearOperationDelegates();
	if (OnlineData && OnlineData->Sessions.IsValid())
	{
		OnlineData->JoinedTravelAddress.Reset();
		const IOnlineSessionPtr Sessions = OnlineData->Sessions;
		Sessions->ClearOnSessionFailureDelegate_Handle(OnlineData->FailureHandle);
		OnlineData->FailureHandle.Reset();
		if (SessionState == EMyFpsOnlineSessionState::Searching && !Sessions->CancelFindSessions())
		{
			UE_LOG(LogMyFps, Warning, TEXT("Shutdown could not cancel the Steam server search."));
		}
		const FNamedOnlineSession* Session = Sessions->GetNamedSession(NAME_GameSession);
		if (OnlineData->bOwnsNamedSession && Session)
		{
			if (Session->SessionState == EOnlineSessionState::Creating)
			{
				// GI shutdown cannot await CreateSession. Transfer cleanup to a native callback containing NO
				// UObjects or owning OSS reference. Its handle clears on completion, or dies with the interface.
				const TWeakPtr<IOnlineSession, ESPMode::ThreadSafe> WeakSessions = Sessions;
				const TSharedRef<FDelegateHandle> CleanupHandle = MakeShared<FDelegateHandle>();
				*CleanupHandle = Sessions->AddOnCreateSessionCompleteDelegate_Handle(
					FOnCreateSessionCompleteDelegate::CreateLambda(
						[WeakSessions, CleanupHandle](FName Name, bool)
						{
							check(IsInGameThread());
							if (Name != NAME_GameSession) { return; }
							const IOnlineSessionPtr LiveSessions = WeakSessions.Pin();
							const TSharedRef<FDelegateHandle> Handle = CleanupHandle;
							if (!LiveSessions.IsValid()) { return; }
							LiveSessions->ClearOnCreateSessionCompleteDelegate_Handle(*Handle);
							if (LiveSessions->GetNamedSession(NAME_GameSession))
							{
								if (!LiveSessions->DestroySession(NAME_GameSession))
								{
									UE_LOG(LogMyFps, Error, TEXT("Post-shutdown Steam session cleanup could not submit destruction."));
								}
								else
								{
									UE_LOG(LogMyFps, Log, TEXT("Post-shutdown Steam session destruction submitted; completion is not awaited."));
								}
							}
						}));
				UE_LOG(LogMyFps, Log, TEXT("Shutdown handed in-flight Steam creation cleanup to a UObject-free completion callback."));
			}
			else if (Session->SessionState == EOnlineSessionState::Destroying)
			{
				UE_LOG(LogMyFps, Log, TEXT("Shutdown during pending Steam session destruction; GameInstance delegates removed."));
			}
			else if (!Sessions->DestroySession(NAME_GameSession))
			{
				UE_LOG(LogMyFps, Warning, TEXT("Shutdown could not submit Steam DestroySession; OSS shutdown must finish teardown."));
			}
			else
			{
				UE_LOG(LogMyFps, Log, TEXT("Shutdown submitted Steam session destruction (completion is not awaited)."));
			}
		}
	}
	OnlineData.Reset();
	FoundServers.Reset();
	Super::Shutdown();
}
