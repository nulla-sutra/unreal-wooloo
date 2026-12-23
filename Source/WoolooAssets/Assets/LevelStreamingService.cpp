#include "WoolooAssets/Assets/LevelStreamingService.h"
#include "WoolooAssets/Assets/ImportService.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "EditorLevelUtils.h"
#include "Engine/Level.h"
#include "Engine/LevelStreamingAlwaysLoaded.h"
#include "Engine/World.h"
#include "LevelUtils.h"
#include "Misc/PackageName.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"

namespace Wooloo::Assets
{
FString SetAlwaysLoadedSublevel(const FString& PersistentMap, const FString& Sublevel,
    const FString& AllowedPackageRoot, bool bPresent)
{
    const auto Reply = [&](bool bSuccess, bool bChanged, const FString& Message)
    {
        auto Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("success"), bSuccess);
        Data->SetBoolField(TEXT("changed"), bChanged);
        Data->SetStringField(TEXT("persistent_map"), PersistentMap);
        Data->SetStringField(TEXT("sublevel"), Sublevel);
        Data->SetBoolField(TEXT("requested_present"), bPresent);
        Data->SetStringField(TEXT("message"), Message);
        FString Json;
        auto Writer = TJsonWriterFactory<>::Create(&Json);
        FJsonSerializer::Serialize(Data, Writer);
        return Json;
    };

    FString Error;
    if (!Production::Ready(Error) || !Production::Scope(PersistentMap, AllowedPackageRoot, Error))
        return Reply(false, false, Error);
    if (GIsTransacting || GEditor->IsTransactionActive() || GEditor->IsPlaySessionInProgress())
        return Reply(false, false, TEXT("Requires an idle editor with PIE stopped."));

    auto* World = GEditor->GetEditorWorldContext().World();
    if (!World || World->WorldType != EWorldType::Editor || !World->PersistentLevel
        || World->GetOutermost()->GetName() != PersistentMap || World->IsPartitionedWorld()
        || FLevelUtils::IsLevelLocked(World->PersistentLevel))
        return Reply(false, false, TEXT("Expected the named unlocked, non-partitioned persistent editor map."));
    if (Sublevel.Len() >= NAME_SIZE || !FPackageName::IsValidLongPackageName(Sublevel)
        || PersistentMap.Equals(Sublevel, ESearchCase::IgnoreCase))
        return Reply(false, false, TEXT("Expected a distinct long sublevel package name."));

    const FName ChildName(*Sublevel);
    ULevelStreaming* Existing = nullptr;
    for (auto* Entry : World->GetStreamingLevels())
    {
        if (!Entry || Entry->GetWorldAssetPackageFName() != ChildName) continue;
        if (Existing || Entry->GetClass() != ULevelStreamingAlwaysLoaded::StaticClass()
            || Entry->HasAnyFlags(RF_Transient))
            return Reply(false, false, TEXT("Conflicting, transient or duplicate streaming entry."));
        Existing = Entry;
    }

    if (!bPresent)
    {
        if (!Existing) return Reply(true, false, TEXT("Already detached."));
        auto* Level = Existing->GetLoadedLevel();
        if (!Level || Level == World->PersistentLevel || Level->GetOutermost()->GetFName() != ChildName
            || FLevelUtils::IsLevelLocked(Level))
            return Reply(false, false, TEXT("Expected a loaded, unlocked sublevel with the exact package name."));

        // Native removal unloads the package and clears its dirty flag, including on forced cleanup.
        auto* Package = Level->GetOutermost();
        if (Package->IsDirty())
            return Reply(false, false, TEXT("Refusing to unload an unsaved sublevel."));
        for (const auto* External : Package->GetExternalPackages())
        {
            if (External && External->IsDirty())
                return Reply(false, false, TEXT("Unsaved external package: ") + External->GetName());
        }

        const bool bRemoved = UEditorLevelUtils::RemoveLevelFromWorld(Level);
        const bool bDetached = !FLevelUtils::FindStreamingLevel(World, ChildName);
        if (!bRemoved || !bDetached)
            return Reply(false, bDetached, TEXT("Removal failed. Inspect the current map before retrying."));
        return Reply(true, true, TEXT("Detached. The persistent map is unsaved."));
    }

    if (Existing)
    {
        if (!Existing->GetLoadedLevel())
            return Reply(false, false, TEXT("An entry exists but its sublevel did not load."));
        return Reply(true, false, TEXT("Already attached."));
    }

    // Shared maps may live outside the writable root. Only the parent owns the streaming entry.
    const auto Asset = FAssetRegistryModule::GetRegistry().GetAssetByObjectPath(
        FSoftObjectPath(Production::ObjectPath(Sublevel)), true);
    if (!Asset.IsValid() || Asset.AssetClassPath != UWorld::StaticClass()->GetClassPathName()
        || Asset.PackageName != ChildName)
        return Reply(false, false, TEXT("Expected a saved World asset, without a redirector."));

    // AddLevelToWorld selects the new level. Restore the editing target for subsequent actor edits.
    auto* PreviousLevel = World->GetCurrentLevel();
    auto* Added = UEditorLevelUtils::AddLevelToWorld(World, *Sublevel, ULevelStreamingAlwaysLoaded::StaticClass());
    if (PreviousLevel && World->SetCurrentLevel(PreviousLevel))
        FEditorDelegates::NewCurrentLevel.Broadcast();
    const bool bAttached = FLevelUtils::FindStreamingLevel(World, ChildName) != nullptr;
    if (!Added || !Added->GetLoadedLevel() || !bAttached || Added->GetLoadedLevel()->GetOutermost()->GetFName() != ChildName)
        return Reply(false, bAttached, TEXT("Load failed. Inspect the current map before saving or retrying."));
    return Reply(true, true, TEXT("Attached. The persistent map is unsaved."));
}
}
