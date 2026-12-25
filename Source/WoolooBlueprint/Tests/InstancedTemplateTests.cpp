#if WITH_DEV_AUTOMATION_TESTS && (UE_BUILD_DEBUG || UE_BUILD_DEVELOPMENT)

#include "WoolooBlueprint/Tools/WoolooBlueprintToolset.h"

#include "Animation/AnimCurveMetadata.h"
#include "Components/SceneComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Subtitles/SubtitlesAndClosedCaptionsTypes.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWoolooInstancedTemplateTest,
    "Wooloo.Blueprint.PrepareInstancedTemplates.ValidationAndFlags",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWoolooInstancedTemplateTest::RunTest(const FString& Parameters)
{
    const auto Root = TEXT("/Game/WoolooBlueprintAutomation/") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const auto Path = Root + TEXT("/BP_Components");
    auto* Package = CreatePackage(*Path);
    auto* Asset = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, TEXT("BP_Components"), BPTYPE_Normal);
    if (!TestNotNull(TEXT("Created an in-memory actor Blueprint"), Asset)) return false;
    ON_SCOPE_EXIT
    {
        Asset->ClearFlags(RF_Public | RF_Standalone);
        Asset->SetFlags(RF_Transient);
        Package->SetDirtyFlag(false);
    };
    auto* Class = Asset->GeneratedClass.Get();
    if (!TestNotNull(TEXT("Blueprint has a generated class"), Class)) return false;

    auto* Component = NewObject<USceneComponent>(Class, TEXT("Template"), RF_ArchetypeObject | RF_Public);
    auto* Other = NewObject<USceneComponent>(Class, TEXT("OtherTemplate"), RF_ArchetypeObject | RF_Public);
    auto* First = NewObject<UAnimCurveMetaData>(Component);
    auto* Foreign = NewObject<USubtitleReferenceAssetUserData>(Other);
    Component->AddAssetUserData(First);
    Component->AddAssetUserData(Foreign);
    Package->SetDirtyFlag(false);

    FWoolooBlueprintEdit Request;
    Request.Operation = TEXT("PrepareInstancedTemplates");
    Request.VariableName = TEXT("AssetUserData");
    Request.Value = Component->GetPathName();
    const auto Apply = [&] { return UWoolooBlueprintToolset::EditBlueprint(Path, Root, Request); };
    constexpr auto Required = RF_Public | RF_ArchetypeObject;
    TestFalse(TEXT("Reject a second item owned by a different component"), Apply().bSuccess);
    TestFalse(TEXT("Preflight leaves the valid first item untouched"), First->HasAnyFlags(Required));
    TestFalse(TEXT("Preflight never changes the foreign item"), Foreign->HasAnyFlags(Required));

    auto* Second = NewObject<USubtitleReferenceAssetUserData>(Component, NAME_None, RF_Transient);
    Component->AddAssetUserData(Second);
    TestFalse(TEXT("Reject a transient item"), Apply().bSuccess);
    TestFalse(TEXT("Invalid input cannot dirty the package"), Package->IsDirty());
    Second->ClearFlags(RF_Transient);
    Second->SetFlags(RF_Public);
    Request.Value = Component->GetName();
    TestFalse(TEXT("Reject a component name without its path"), Apply().bSuccess);
    Request.Value = Component->GetPathName();
    Request.VariableName = TEXT("ComponentTags");
    TestFalse(TEXT("Reject non-instanced properties"), Apply().bSuccess);
    Request.VariableName = TEXT("AssetUserData");
    const auto CheckCount = [&](const FWoolooBlueprintResult& Result, int32 Modified)
    {
        TSharedPtr<FJsonObject> Json;
        if (!TestTrue(TEXT("Template edit succeeds"), Result.bSuccess)
            || !TestTrue(TEXT("Returns structured counts"),
                FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Result.Json), Json) && Json.IsValid())) return;
        TestEqual(TEXT("Count covers the whole array"), Json->GetIntegerField(TEXT("count")), 2);
        TestEqual(TEXT("Count of modified objects"), Json->GetIntegerField(TEXT("modified")), Modified);
    };
    CheckCount(Apply(), 2);
    TestTrue(TEXT("Prepare both flags on the first instance"), First->HasAllFlags(Required));
    TestTrue(TEXT("Preserve the existing public flag on the second instance"), Second->HasAllFlags(Required));
    TestTrue(TEXT("The asset is dirty after the edit"), Package->IsDirty());
    Package->SetDirtyFlag(false);
    CheckCount(Apply(), 0);
    TestFalse(TEXT("Repeating the edit leaves the package clean"), Package->IsDirty());
    TestFalse(TEXT("Template edits never auto-save"), FPackageName::DoesPackageExist(Path));
    return true;
}

#endif
