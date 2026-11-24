#include "WoolooPIEClient/Session/StandalonePlayerInspection.h"

#if UE_BUILD_DEBUG || UE_BUILD_DEVELOPMENT
#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Misc/App.h"
#include "Misc/Base64.h"
#include "Misc/DefaultValueHelper.h"
#include "Misc/PackageName.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"

DEFINE_LOG_CATEGORY_STATIC(LogWoolooStandalonePlayer, Log, All);

namespace Wooloo::PIEClient
{
void DescribePlayer(const TArray<FString>& Args, UWorld* World)
{
    FGuid RequestId;
    if (Args.Num() != 5 || !FGuid::ParseExact(Args[0], EGuidFormats::Digits, RequestId) || !RequestId.IsValid())
    {
        return;
    }

    const auto Response = MakeShared<FJsonObject>();
    const auto WriteResponse = [&](const FString& Error)
    {
        Response->SetBoolField(TEXT("bSuccess"), Error.IsEmpty());
        if (!Error.IsEmpty()) Response->SetStringField(TEXT("Error"), Error);

        FString Json;
        if (FJsonSerializer::Serialize(Response, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json)))
        {
            // Session Services forwards a single log line to the editor for each request.
            UE_LOG(LogWoolooStandalonePlayer, Display, TEXT("%s %s"), *RequestId.ToString(EGuidFormats::Digits), *Json);
        }
    };

    FGuid SessionId;
    FGuid InstanceId;
    int32 LocalPlayerIndex = INDEX_NONE;
    FString MapPackage;
    if (!FGuid::ParseExact(Args[1], EGuidFormats::Digits, SessionId) || SessionId != FApp::GetSessionId()
        || !FGuid::ParseExact(Args[2], EGuidFormats::Digits, InstanceId) || InstanceId != FApp::GetInstanceId())
    {
        WriteResponse(TEXT("The request does not identify this game process."));
        return;
    }
    if (!FDefaultValueHelper::ParseInt(*Args[3], LocalPlayerIndex) || LocalPlayerIndex < 0
        || !FBase64::Decode(Args[4], MapPackage) || !FPackageName::IsValidLongPackageName(MapPackage))
    {
        WriteResponse(TEXT("The request has an invalid local player index or map package."));
        return;
    }
    if (!IsValid(World) || World->WorldType != EWorldType::Game || World->GetNetMode() != NM_Client
        || World->bIsTearingDown || World->IsBeingCleanedUp() || !World->HasBegunPlay())
    {
        WriteResponse(TEXT("The process has no running standalone network client world for the request."));
        return;
    }
    if (World->GetPackage()->GetFName() != FName(*MapPackage))
    {
        WriteResponse(TEXT("The client is not running the expected map package."));
        return;
    }

    const auto* GameInstance = World->GetGameInstance();
    const auto* Player = IsValid(GameInstance) ? GameInstance->GetLocalPlayerByIndex(LocalPlayerIndex) : nullptr;
    const auto* Controller = IsValid(Player) ? Player->GetPlayerController(World) : nullptr;
    const auto* Pawn = IsValid(Controller) ? Controller->GetPawn().Get() : nullptr;
    if (!IsValid(Pawn) || Controller->GetWorld() != World || Pawn->GetWorld() != World
        || Controller->GetLocalPlayer() != Player || !Controller->IsLocalController())
    {
        WriteResponse(TEXT("The selected player has no matching local Controller and Pawn in this world."));
        return;
    }

    const auto* Context = GEngine ? GEngine->GetWorldContextFromWorld(World) : nullptr;
    if (!Context)
    {
        WriteResponse(TEXT("The selected client world has no engine world context."));
        return;
    }

    Response->SetStringField(TEXT("SessionId"), SessionId.ToString(EGuidFormats::DigitsWithHyphens));
    Response->SetStringField(TEXT("InstanceId"), InstanceId.ToString(EGuidFormats::DigitsWithHyphens));
    Response->SetStringField(TEXT("WorldContextHandle"), Context->ContextHandle.ToString());
    Response->SetStringField(TEXT("WorldPath"), World->GetPathName());
    Response->SetStringField(TEXT("NetMode"), TEXT("Client"));
    Response->SetNumberField(TEXT("LocalPlayerIndex"), LocalPlayerIndex);
    Response->SetStringField(TEXT("ControllerPath"), Controller->GetPathName());
    Response->SetStringField(TEXT("ControllerRole"), UEnum::GetValueAsString(Controller->GetLocalRole()));
    Response->SetStringField(TEXT("PawnPath"), Pawn->GetPathName());
    Response->SetStringField(TEXT("PawnRole"), UEnum::GetValueAsString(Pawn->GetLocalRole()));
    WriteResponse(FString());
}
}
#endif
