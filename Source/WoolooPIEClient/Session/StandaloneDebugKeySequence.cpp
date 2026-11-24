#include "WoolooPIEClient/Session/StandaloneDebugKeySequence.h"

#if UE_BUILD_DEBUG || UE_BUILD_DEVELOPMENT
#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EnhancedInputComponent.h"
#include "EnhancedPlayerInput.h"
#include "GameFramework/InputSettings.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "Misc/App.h"
#include "Misc/Base64.h"
#include "Misc/DateTime.h"
#include "Misc/PackageName.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"

DEFINE_LOG_CATEGORY_STATIC(LogWoolooStandaloneDebugKeys, Log, All);

namespace Wooloo::PIEClient
{
namespace
{
TMap<FGuid, FTSTicker::FDelegateHandle> ActiveSequences;

void ReportSequence(const FGuid& RequestId, int32 StepCount, int32 SubmittedSteps, const FString& Error)
{
    const auto Report = MakeShared<FJsonObject>();
    Report->SetBoolField(TEXT("bSuccess"), Error.IsEmpty());
    Report->SetStringField(TEXT("SequenceId"), RequestId.ToString(EGuidFormats::DigitsWithHyphens));
    Report->SetNumberField(TEXT("StepCount"), StepCount);
    Report->SetNumberField(TEXT("SubmittedSteps"), SubmittedSteps);
    if (!Error.IsEmpty()) Report->SetStringField(TEXT("Error"), Error);

    FString Json;
    if (FJsonSerializer::Serialize(Report, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json)))
    {
        UE_LOG(LogWoolooStandaloneDebugKeys, Display, TEXT("%s %s"), *RequestId.ToString(EGuidFormats::Digits), *Json);
    }
}

bool HasDebugKeyBinding(const APlayerController& Controller, const FKey& Key)
{
    bool bHasPressedBinding = false;
    for (const auto& Entry : Controller.Debug_GetMostRecentInputStack())
    {
        const auto* Component = Cast<UEnhancedInputComponent>(Entry.Get());
        if (!IsValid(Component)) continue;
        for (const auto& Binding : Component->GetDebugKeyBindings())
        {
            const auto& Chord = Binding->Chord;
            if (Chord.Key != Key || Chord.bCtrl || Chord.bAlt || Chord.bShift || Chord.bCmd) continue;
            if (Component->ShouldFireDelegatesInEditor()) return false;
            bHasPressedBinding |= Binding->KeyEvent == IE_Pressed;
        }
    }
    return bHasPressedBinding;
}

struct FDebugKeyStep
{
    double OffsetSeconds = 0.0;
    FKey Key;
};

struct FStandaloneDebugKeySequence
{
    APlayerController* ResolveController(UWorld* World) const
    {
        if (!IsValid(World) || World->WorldType != EWorldType::Game || World->GetNetMode() != NM_Client
            || World->bIsTearingDown || World->IsBeingCleanedUp() || !World->HasBegunPlay() || World->IsPaused()
            || World->GetPackage()->GetFName() != MapPackage || !GEngine) return nullptr;

        const auto* Context = GEngine->GetWorldContextFromWorld(World);
        if (!Context || Context->ContextHandle != WorldContextHandle) return nullptr;

        const auto* GameInstance = World->GetGameInstance();
        const auto* Player = IsValid(GameInstance) ? GameInstance->GetLocalPlayerByIndex(LocalPlayerIndex) : nullptr;
        auto* Controller = IsValid(Player) ? Player->GetPlayerController(World) : nullptr;
        const auto* Pawn = IsValid(Controller) ? Controller->GetPawn().Get() : nullptr;
        if (!IsValid(Pawn) || Controller->GetWorld() != World || Pawn->GetWorld() != World
            || Controller->GetLocalPlayer() != Player || !Controller->IsLocalController()
            || Controller->GetPathName() != ControllerPath || Pawn->GetPathName() != PawnPath
            || !IsValid(Cast<UEnhancedPlayerInput>(Controller->PlayerInput))) return nullptr;

        return Controller;
    }

    bool Finish(const FString& Error)
    {
        ActiveSequences.Remove(RequestId);
        ReportSequence(RequestId, Steps.Num(), SubmittedSteps, Error);
        return false;
    }

    bool Tick()
    {
        auto* World = ClientWorld.Get();
        if (FDateTime::UtcNow() >= ExpiresAt) return Finish(TEXT("The Debug Key sequence expired."));
        if (!IsValid(World) || World->bIsTearingDown || World->IsBeingCleanedUp() || World->IsPaused())
            return Finish(TEXT("The standalone world disappeared, paused or started tearing down."));

        const auto& Step = Steps[SubmittedSteps];
        if (World->GetTimeSeconds() < StartTime + Step.OffsetSeconds || LastSubmissionFrame == GFrameCounter) return true;

        auto* Controller = ResolveController(World);
        if (GAllowActorScriptExecutionInEditor || !Controller || InitialController.Get() != Controller
            || InitialPawn.Get() != Controller->GetPawn().Get())
        {
            return Finish(TEXT("The standalone input target changed or the editor script execution guard is active."));
        }
        if (!HasDebugKeyBinding(*Controller, Step.Key))
            return Finish(FString::Printf(TEXT("No eligible native Debug Key press binding for %s."), *Step.Key.ToString()));

        const auto& InputDevices = IPlatformInputDeviceMapper::Get();
        const auto User = Controller->GetPlatformUserId();
        const auto Device = InputDevices.GetPrimaryInputDeviceForUser(User);
        if (GetDefault<UInputSettings>()->bFilterInputByPlatformUser && InputDevices.GetUserForInputDevice(Device) != User)
            return Finish(TEXT("The selected local player has no input device accepted by platform-user filtering."));

        // Enhanced Player Input retains both edges until its next input pass, so a tap never holds the debug key down.
        Controller->InputKey(FInputKeyEventArgs::CreateSimulated(Step.Key, IE_Pressed, 1.f, -1, Device));
        if (!InitialController.IsValid()) return Finish(TEXT("The input Controller was destroyed before key release."));
        Controller->InputKey(FInputKeyEventArgs::CreateSimulated(Step.Key, IE_Released, 0.f, -1, Device));
        LastSubmissionFrame = GFrameCounter;
        if (++SubmittedSteps == Steps.Num()) return Finish(FString());
        return true;
    }

    FGuid RequestId;
    FDateTime ExpiresAt;
    FName MapPackage;
    FName WorldContextHandle;
    int32 LocalPlayerIndex = INDEX_NONE;
    FString ControllerPath;
    FString PawnPath;
    TWeakObjectPtr<UWorld> ClientWorld;
    TWeakObjectPtr<APlayerController> InitialController;
    TWeakObjectPtr<APawn> InitialPawn;
    TArray<FDebugKeyStep> Steps;
    double StartTime = 0.0;
    int32 SubmittedSteps = 0;
    uint64 LastSubmissionFrame = MAX_uint64;
};
}

void StartDebugKeySequence(const TArray<FString>& Args, UWorld* World)
{
    FGuid RequestId;
    if (Args.Num() != 4 || !FGuid::ParseExact(Args[0], EGuidFormats::Digits, RequestId) || !RequestId.IsValid()
        || ActiveSequences.Contains(RequestId)) return;

    FGuid SessionId;
    FGuid InstanceId;
    if (!IsInGameThread() || GAllowActorScriptExecutionInEditor
        || !FGuid::ParseExact(Args[1], EGuidFormats::Digits, SessionId) || SessionId != FApp::GetSessionId()
        || !FGuid::ParseExact(Args[2], EGuidFormats::Digits, InstanceId) || InstanceId != FApp::GetInstanceId())
    {
        ReportSequence(RequestId, 0, 0, TEXT("The sequence requires the native game thread and the exact game process identity."));
        return;
    }

    FString Json;
    TSharedPtr<FJsonObject> Request;
    if (!FBase64::Decode(Args[3], Json) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Request) || !Request)
    {
        ReportSequence(RequestId, 0, 0, TEXT("The standalone Debug Key payload is invalid."));
        return;
    }

    auto Sequence = MakeShared<FStandaloneDebugKeySequence>();
    Sequence->RequestId = RequestId;
    FString MapPackage;
    FString ContextHandle;
    FString ExpiresAt;
    const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
    if (!Request->TryGetStringField(TEXT("MapPackage"), MapPackage) || !FPackageName::IsValidLongPackageName(MapPackage)
        || !Request->TryGetStringField(TEXT("WorldContextHandle"), ContextHandle) || ContextHandle.IsEmpty()
        || !Request->TryGetNumberField(TEXT("LocalPlayerIndex"), Sequence->LocalPlayerIndex) || Sequence->LocalPlayerIndex < 0
        || !Request->TryGetStringField(TEXT("ControllerPath"), Sequence->ControllerPath) || Sequence->ControllerPath.IsEmpty()
        || !Request->TryGetStringField(TEXT("PawnPath"), Sequence->PawnPath) || Sequence->PawnPath.IsEmpty()
        || !Request->TryGetStringField(TEXT("ExpiresAt"), ExpiresAt) || !FDateTime::ParseIso8601(*ExpiresAt, Sequence->ExpiresAt)
        || Sequence->ExpiresAt <= FDateTime::UtcNow()
        || !Request->TryGetArrayField(TEXT("Steps"), Entries) || Entries->IsEmpty() || Entries->Num() > MaxDebugKeySteps)
    {
        ReportSequence(RequestId, 0, 0, TEXT("The request has an invalid target, expiry or step count."));
        return;
    }

    Sequence->MapPackage = FName(*MapPackage);
    Sequence->WorldContextHandle = FName(*ContextHandle);
    Sequence->ClientWorld = World;
    auto* Controller = Sequence->ResolveController(World);
    if (!Controller)
    {
        ReportSequence(RequestId, Entries->Num(), 0, TEXT("The requested player does not match this running standalone client."));
        return;
    }

    Sequence->Steps.Reserve(Entries->Num());
    auto PreviousOffset = -1.0;
    for (const auto& Entry : *Entries)
    {
        const TSharedPtr<FJsonObject>* StepObject = nullptr;
        FDebugKeyStep Step;
        FString KeyName;
        if (!Entry->TryGetObject(StepObject) || !(*StepObject)->TryGetStringField(TEXT("Key"), KeyName) || KeyName.IsEmpty()
            || !(*StepObject)->TryGetNumberField(TEXT("OffsetSeconds"), Step.OffsetSeconds) || !FMath::IsFinite(Step.OffsetSeconds)
            || (Sequence->Steps.IsEmpty() && Step.OffsetSeconds != 0.0) || Step.OffsetSeconds <= PreviousOffset
            || Step.OffsetSeconds > MaxDebugKeyOffsetSeconds)
        {
            ReportSequence(RequestId, Entries->Num(), 0, TEXT("Steps require a key and increasing offsets starting at zero."));
            return;
        }

        Step.Key = FKey(FName(*KeyName));
        if (!Step.Key.IsValid() || !HasDebugKeyBinding(*Controller, Step.Key))
        {
            ReportSequence(RequestId, Entries->Num(), 0, FString::Printf(TEXT("No eligible native Debug Key press binding for %s."), *KeyName));
            return;
        }
        PreviousOffset = Step.OffsetSeconds;
        Sequence->Steps.Add(MoveTemp(Step));
    }

    Sequence->InitialController = Controller;
    Sequence->InitialPawn = Controller->GetPawn().Get();
    Sequence->StartTime = World->GetTimeSeconds();
    // Check the real-time deadline even if world time stops. Game time still determines when each tap is due.
    const auto Handle = FTSTicker::GetCoreTicker().AddTicker(TEXT("WoolooStandaloneDebugKeys"), 0.f,
        [Sequence](float) { return Sequence->Tick(); });
    ActiveSequences.Add(RequestId, Handle);
}

void CancelDebugKeySequences()
{
    for (const auto& Sequence : ActiveSequences) FTSTicker::RemoveTicker(Sequence.Value);
    ActiveSequences.Reset();
}
}
#endif
