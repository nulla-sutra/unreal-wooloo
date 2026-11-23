#include "WoolooAssets/Assets/GameplayEffectService.h"

#include "WoolooAssets/Assets/ImportService.h"

#include "Engine/Blueprint.h"
#include "GameplayCueSet.h"
#include "GameplayEffect.h"
#include "GameplayTagContainer.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

FWoolooGameplayEffectCueResult Wooloo::Assets::AddGameplayEffectCue(const FString& EffectPackage,
    const FString& AllowedPackageRoot, const FString& CueTag)
{
    FWoolooGameplayEffectCueResult Result;
    if (!Production::Ready(Result.Message) || !Production::Scope(EffectPackage, AllowedPackageRoot, Result.Message))
    {
        return Result;
    }

    const auto Tag = FGameplayTag::RequestGameplayTag(FName(*CueTag), false);
    const auto CueRoot = UGameplayCueSet::BaseGameplayCueTag();
    if (!Tag.IsValid() || !Tag.MatchesTag(CueRoot) || Tag == CueRoot)
    {
        Result.Message = TEXT("CueTag must be a registered child of GameplayCue.");
        return Result;
    }

    auto* Blueprint = LoadObject<UBlueprint>(nullptr, *Production::ObjectPath(EffectPackage), nullptr, LOAD_NoRedirects);
    if (!Blueprint || Blueprint->GetOutermost()->GetName() != EffectPackage || Blueprint->bBeingCompiled)
    {
        Result.Message = TEXT("EffectPackage must name an existing Blueprint in the allowed root that is ready for editing.");
        return Result;
    }

    const auto* EffectClass = Blueprint->GeneratedClass.Get();
    auto* Effect = EffectClass ? Cast<UGameplayEffect>(EffectClass->GetDefaultObject(false)) : nullptr;
    if (!Effect || EffectClass->ClassGeneratedBy != Blueprint || EffectClass->HasAnyClassFlags(CLASS_NewerVersionExists)
        || Effect->GetOutermost() != Blueprint->GetOutermost())
    {
        Result.Message = TEXT("The Blueprint must own its compiled GameplayEffect class defaults.");
        return Result;
    }

    const auto bAlreadyPresent = Effect->GameplayCues.ContainsByPredicate([Tag](const FGameplayEffectCue& Cue)
    {
        return Cue.GameplayCueTags.HasTagExact(Tag);
    });
    if (bAlreadyPresent)
    {
        Result.bSuccess = true;
        Result.Message = TEXT("The GameplayEffect already contains the cue tag.");
        return Result;
    }

    auto* CueProperty = FindFProperty<FArrayProperty>(UGameplayEffect::StaticClass(),
        GET_MEMBER_NAME_CHECKED(UGameplayEffect, GameplayCues));
    if (!CueProperty)
    {
        Result.Message = TEXT("GameplayEffect cue property is unavailable for editor notifications.");
        return Result;
    }

    const FScopedTransaction Transaction(NSLOCTEXT("WoolooAssets", "AddGameplayEffectCue", "Add Gameplay Effect Cue"));
    Blueprint->Modify();
    Effect->SetFlags(RF_Transactional);
    Effect->Modify();
    Effect->PreEditChange(CueProperty);
    // Use the native array and construct its element with the registered tag.
    Effect->GameplayCues.Emplace(Tag, 0.f, 0.f);
    FPropertyChangedEvent Change(CueProperty, EPropertyChangeType::ArrayAdd);
    Effect->PostEditChangeProperty(Change);
    FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint, Change);

    Result.bSuccess = true;
    Result.bAdded = true;
    Result.Message = TEXT("Added the cue to the GameplayEffect defaults. Save the Blueprint to persist the change.");
    return Result;
}
