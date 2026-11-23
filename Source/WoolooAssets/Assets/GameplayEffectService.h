#pragma once

#include "WoolooAssets/Tools/AssetToolTypes.h"

namespace Wooloo::Assets
{
FWoolooGameplayEffectCueResult AddGameplayEffectCue(const FString& EffectPackage,
    const FString& AllowedPackageRoot, const FString& CueTag);
}
