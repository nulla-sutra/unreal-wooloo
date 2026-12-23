#pragma once

#include "CoreMinimal.h"

namespace Wooloo::Assets
{
FString SetAlwaysLoadedSublevel(const FString& PersistentMap, const FString& Sublevel,
    const FString& AllowedPackageRoot, bool bPresent);
}
