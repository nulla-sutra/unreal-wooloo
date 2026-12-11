#include "WoolooPIE/Tools/PIEToolset.h"

#if UE_BUILD_DEBUG || UE_BUILD_DEVELOPMENT
#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "ISessionInfo.h"
#include "ISessionManager.h"
#include "ISessionServicesModule.h"
#include "Misc/Base64.h"
#include "Misc/DateTime.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "SessionLogMessage.h"
#include "UObject/StrongObjectPtr.h"
#include "WoolooPIE/Session/PIESessionService.h"
#include "WoolooPIEClient/Session/StandaloneDebugKeySequence.h"
#include "WoolooPIEClient/Session/StandalonePlayerInspection.h"

namespace
{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
using UStandaloneRequestResult = UAsyncFunctionResultString;
#else
using UStandaloneRequestResult = UToolCallAsyncResultString;
#endif

TSharedPtr<ISessionManager> GetStandaloneSessionManager()
{
    auto* SessionServices = FModuleManager::LoadModulePtr<ISessionServicesModule>(TEXT("SessionServices"));
    return SessionServices ? SessionServices->GetSessionManager() : nullptr;
}

FDateTime GetOldestStandaloneInstanceUpdate()
{
    // Use the Session Services expiry window for instances in a session kept alive by another process.
    return FDateTime::UtcNow() - FTimespan::FromSeconds(10.0);
}

bool IsCurrentLocalInstance(const ISessionInstanceInfo& Instance, const FDateTime& OldestUpdate)
{
    return Instance.IsAuthorized()
        && Instance.GetDeviceName().Equals(FPlatformProcess::ComputerName(), ESearchCase::IgnoreCase)
        && Instance.GetLastUpdateTime() >= OldestUpdate;
}

TSharedPtr<ISessionInstanceInfo> FindStandaloneGameProcess(const FGuid& SessionId, const FGuid& InstanceId, FString& Error)
{
    const auto Manager = GetStandaloneSessionManager();
    if (!Manager)
    {
        Error = TEXT("Unreal Session Services is unavailable. Check that messaging is enabled.");
        return nullptr;
    }

    const auto OldestUpdate = GetOldestStandaloneInstanceUpdate();
    TArray<TSharedPtr<ISessionInfo>> Sessions;
    Manager->GetSessions(Sessions);
    TSharedPtr<ISessionInstanceInfo> Target;
    for (const auto& Session : Sessions)
    {
        if (Session->GetSessionId() != SessionId) continue;

        TArray<TSharedPtr<ISessionInstanceInfo>> Instances;
        Session->GetInstances(Instances);
        for (const auto& Instance : Instances)
        {
            if (Instance->GetInstanceId() != InstanceId || Instance->GetInstanceType() != TEXT("Game")
                || !IsCurrentLocalInstance(*Instance, OldestUpdate)) continue;

            if (Target)
            {
                Error = TEXT("More than one live game process reported the requested IDs.");
                return nullptr;
            }
            Target = Instance;
        }
    }
    if (!Target) Error = TEXT("The requested game process is no longer available. Refresh DescribeStandaloneSessions.");
    return Target;
}

struct FStandaloneRequestTickers
{
    ~FStandaloneRequestTickers()
    {
        for (const auto& Query : Active) FTSTicker::RemoveTicker(Query.Value);
    }

    TMap<FGuid, FTSTicker::FDelegateHandle> Active;
};

FStandaloneRequestTickers& GetStandaloneRequestTickers()
{
    static FStandaloneRequestTickers Tickers;
    return Tickers;
}

void SendStandaloneRequest(UStandaloneRequestResult& Result, const TSharedRef<ISessionInstanceInfo>& Target,
    const FGuid& RequestId, const TCHAR* LogCategory, const FString& Command, double TimeoutSeconds)
{
    const auto ResponsePrefix = FString::Printf(TEXT("%s: %s "), LogCategory, *RequestId.ToString(EGuidFormats::Digits));
    // Session Services already forwards the target's logs. Only inspect entries received after this request.
    const auto TickHandle = FTSTicker::GetCoreTicker().AddTicker(TEXT("WoolooStandaloneRequest"), 0.05f,
        [Process = TWeakPtr<ISessionInstanceInfo>(Target), PendingResult = TStrongObjectPtr<UStandaloneRequestResult>(&Result),
            InstanceId = Target->GetInstanceId(), RequestId, ResponsePrefix, NextLogIndex = Target->GetLog().Num(),
            Deadline = FPlatformTime::Seconds() + TimeoutSeconds](float) mutable
        {
            const auto Complete = [&](const FString& Value, bool bSuccess)
            {
                GetStandaloneRequestTickers().Active.Remove(RequestId);
                if (bSuccess) PendingResult->SetValue(Value);
                else PendingResult->SetError(Value);
                return false;
            };
            const auto Instance = Process.Pin();
            if (!Instance) return Complete(TEXT("The game process disappeared during the request."), false);

            const auto& Logs = Instance->GetLog();
            for (; NextLogIndex < Logs.Num(); ++NextLogIndex)
            {
                const auto& Log = *Logs[NextLogIndex];
                if (Log.InstanceId != InstanceId || !Log.Text.StartsWith(ResponsePrefix, ESearchCase::CaseSensitive)) continue;

                const auto Payload = Log.Text.Mid(ResponsePrefix.Len());
                TSharedPtr<FJsonObject> Reply;
                bool bSuccess = false;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Payload), Reply) || !Reply
                    || !Reply->TryGetBoolField(TEXT("bSuccess"), bSuccess))
                {
                    return Complete(TEXT("The standalone client returned an invalid response."), false);
                }
                // A sequence can fail after submitting some steps. Preserve its report in the error response.
                if (bSuccess || Reply->HasField(TEXT("SequenceId"))) return Complete(Payload, bSuccess);

                FString Error;
                Reply->TryGetStringField(TEXT("Error"), Error);
                return Complete(Error.IsEmpty() ? TEXT("The standalone client rejected the request.") : Error, false);
            }

            if (FPlatformTime::Seconds() >= Deadline)
            {
                return Complete(TEXT("The standalone client did not answer. Verify that it is running with messaging and WoolooPIEClient loaded."), false);
            }
            return true;
        });
    GetStandaloneRequestTickers().Active.Add(RequestId, TickHandle);
    Target->ExecuteCommand(Command);
}
}

FWoolooPIEResult UWoolooPIEToolset::StartSession(const FString& ExpectedMapPackage, EWoolooPIESessionMode Mode, int32 NumPlayers)
{
    return Wooloo::PIE::StartSession(ExpectedMapPackage, Mode, NumPlayers);
}

FWoolooPIEResult UWoolooPIEToolset::DescribeSession()
{
    return Wooloo::PIE::DescribeSession();
}

FWoolooPIEResult UWoolooPIEToolset::DescribeStandaloneSessions()
{
    FWoolooPIEResult Result;
    if (!IsInGameThread())
    {
        Result.Message = TEXT("Standalone session inspection must run on the game thread.");
        return Result;
    }

    const auto Manager = GetStandaloneSessionManager();
    if (!Manager)
    {
        Result.Message = TEXT("Unreal Session Services is unavailable. Check that messaging is enabled.");
        return Result;
    }

    const auto OldestUpdate = GetOldestStandaloneInstanceUpdate();
    TArray<TSharedPtr<ISessionInfo>> Sessions;
    Manager->GetSessions(Sessions);

    TArray<TSharedPtr<FJsonValue>> Entries;
    for (const auto& Session : Sessions)
    {
        TArray<TSharedPtr<ISessionInstanceInfo>> Instances;
        Session->GetInstances(Instances);
        for (const auto& Instance : Instances)
        {
            const auto& InstanceType = Instance->GetInstanceType();
            if ((InstanceType != TEXT("Game") && InstanceType != TEXT("Server"))
                || !IsCurrentLocalInstance(*Instance, OldestUpdate))
            {
                continue;
            }

            const auto Entry = MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("SessionId"), Session->GetSessionId().ToString(EGuidFormats::DigitsWithHyphens));
            Entry->SetStringField(TEXT("InstanceId"), Instance->GetInstanceId().ToString(EGuidFormats::DigitsWithHyphens));
            Entry->SetStringField(TEXT("InstanceType"), InstanceType);
            Entry->SetStringField(TEXT("CurrentLevel"), Instance->GetCurrentLevel());
            Entry->SetBoolField(TEXT("HasBegunPlay"), Instance->PlayHasBegun());
            Entries.Add(MakeShared<FJsonValueObject>(Entry));
        }
    }

    const auto Root = MakeShared<FJsonObject>();
    Root->SetArrayField(TEXT("Instances"), MoveTemp(Entries));
    Result.bSuccess = FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Result.Json));
    Result.Message = Result.bSuccess
        ? TEXT("Read-only snapshot of discovered local game and dedicated server processes. Discovery updates asynchronously.")
        : TEXT("Failed to serialize the standalone session snapshot.");
    return Result;
}

UStandaloneRequestResult* UWoolooPIEToolset::DescribeStandalonePlayer(const FGuid& SessionId, const FGuid& InstanceId,
    const FString& ExpectedMapPackage, int32 LocalPlayerIndex)
{
    auto* Result = NewObject<UStandaloneRequestResult>();
    if (!IsInGameThread() || !SessionId.IsValid() || !InstanceId.IsValid() || LocalPlayerIndex < 0
        || !FPackageName::IsValidLongPackageName(ExpectedMapPackage))
    {
        Result->SetError(TEXT("Standalone inspection requires the game thread, session and instance IDs, a map package and a local player index."));
        return Result;
    }

    FString Error;
    const auto Process = FindStandaloneGameProcess(SessionId, InstanceId, Error);
    if (!Process)
    {
        Result->SetError(Error);
        return Result;
    }

    const auto RequestId = FGuid::NewGuid();
    const auto Command = FString::Printf(TEXT("%s %s %s %s %d %s"), Wooloo::PIEClient::DescribePlayerCommandName,
        *RequestId.ToString(EGuidFormats::Digits), *SessionId.ToString(EGuidFormats::Digits), *InstanceId.ToString(EGuidFormats::Digits),
        LocalPlayerIndex, *FBase64::Encode(ExpectedMapPackage));
    SendStandaloneRequest(*Result, Process.ToSharedRef(), RequestId, Wooloo::PIEClient::DescribePlayerLogName, Command, 5.0);
    return Result;
}

UStandaloneRequestResult* UWoolooPIEToolset::InjectStandaloneDebugKeySequence(const FGuid& SessionId, const FGuid& InstanceId,
    const FString& ExpectedMapPackage, const FWoolooPIEPlayerTarget& Target, const TArray<FWoolooPIEDebugKeyStep>& Steps)
{
    auto* Result = NewObject<UStandaloneRequestResult>();
    if (!IsInGameThread() || GAllowActorScriptExecutionInEditor)
    {
        Result->SetError(TEXT("Standalone Debug Key input requires the native game thread without an editor script execution guard."));
        return Result;
    }
    if (!SessionId.IsValid() || !InstanceId.IsValid() || !FPackageName::IsValidLongPackageName(ExpectedMapPackage)
        || Target.WorldContextHandle.IsNone() || Target.LocalPlayerIndex < 0
        || Target.ExpectedControllerPath.IsEmpty() || Target.ExpectedPawnPath.IsEmpty())
    {
        Result->SetError(TEXT("Supply the process, world, map and local player identity from DescribeStandalonePlayer."));
        return Result;
    }
    if (Steps.IsEmpty() || Steps.Num() > Wooloo::PIEClient::MaxDebugKeySteps || Steps[0].OffsetSeconds != 0.f)
    {
        Result->SetError(TEXT("Supply 1 to 2048 steps, starting at zero game seconds."));
        return Result;
    }

    TArray<TSharedPtr<FJsonValue>> Entries;
    Entries.Reserve(Steps.Num());
    auto PreviousOffset = -1.f;
    for (const auto& Step : Steps)
    {
        if (Step.Key.IsNone() || !FMath::IsFinite(Step.OffsetSeconds) || Step.OffsetSeconds <= PreviousOffset
            || Step.OffsetSeconds > Wooloo::PIEClient::MaxDebugKeyOffsetSeconds)
        {
            Result->SetError(TEXT("Each step requires a key and a strictly increasing offset within 120 game seconds."));
            return Result;
        }

        const auto Entry = MakeShared<FJsonObject>();
        Entry->SetNumberField(TEXT("OffsetSeconds"), Step.OffsetSeconds);
        Entry->SetStringField(TEXT("Key"), Step.Key.ToString());
        Entries.Add(MakeShared<FJsonValueObject>(Entry));
        PreviousOffset = Step.OffsetSeconds;
    }

    FString Error;
    const auto Process = FindStandaloneGameProcess(SessionId, InstanceId, Error);
    if (!Process)
    {
        Result->SetError(Error);
        return Result;
    }

    const auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("MapPackage"), ExpectedMapPackage);
    Payload->SetStringField(TEXT("WorldContextHandle"), Target.WorldContextHandle.ToString());
    Payload->SetNumberField(TEXT("LocalPlayerIndex"), Target.LocalPlayerIndex);
    Payload->SetStringField(TEXT("ControllerPath"), Target.ExpectedControllerPath);
    Payload->SetStringField(TEXT("PawnPath"), Target.ExpectedPawnPath);
    Payload->SetArrayField(TEXT("Steps"), MoveTemp(Entries));
    // The client stops before the MCP wait expires, even if the world clock was paused or running slowly.
    constexpr double ReplyGraceSeconds = 5.0;
    const auto SequenceTimeout = double(Steps.Last().OffsetSeconds) + ReplyGraceSeconds;
    Payload->SetStringField(TEXT("ExpiresAt"), (FDateTime::UtcNow() + FTimespan::FromSeconds(SequenceTimeout)).ToIso8601());

    FString Json;
    if (!FJsonSerializer::Serialize(Payload, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json)))
    {
        Result->SetError(TEXT("Failed to serialize the standalone Debug Key sequence."));
        return Result;
    }
    const auto RequestId = FGuid::NewGuid();
    const auto Command = FString::Printf(TEXT("%s %s %s %s %s"), Wooloo::PIEClient::DebugKeySequenceCommandName,
        *RequestId.ToString(EGuidFormats::Digits), *SessionId.ToString(EGuidFormats::Digits), *InstanceId.ToString(EGuidFormats::Digits),
        *FBase64::Encode(Json));
    SendStandaloneRequest(*Result, Process.ToSharedRef(), RequestId, Wooloo::PIEClient::DebugKeySequenceLogName,
        Command, SequenceTimeout + ReplyGraceSeconds);
    return Result;
}

FWoolooPIEResult UWoolooPIEToolset::InjectInputAction(const FWoolooPIEPlayerTarget& Target,
    const FString& InputActionPath, const FVector& Value)
{
    return Wooloo::PIE::InjectInputAction(Target, InputActionPath, Value);
}

FWoolooPIEResult UWoolooPIEToolset::InjectInputSequence(const FWoolooPIEPlayerTarget& Target,
    const TArray<FWoolooPIEInputStep>& Steps)
{
    return Wooloo::PIE::InjectInputSequence(Target, Steps);
}

FWoolooPIEResult UWoolooPIEToolset::InjectDebugKeySequence(const FWoolooPIEPlayerTarget& Target,
    const TArray<FWoolooPIEDebugKeyStep>& Steps)
{
    return Wooloo::PIE::InjectDebugKeySequence(Target, Steps);
}
#endif
