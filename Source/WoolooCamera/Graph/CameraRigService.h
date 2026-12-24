#pragma once

#include "CoreMinimal.h"

struct FWoolooCameraNodeSpec;

namespace Wooloo::Camera
{
    // Module-private implementation; the reflected toolset is the supported public entry point.
    FString CreateBlueprintRig(const FString& AssetPath, const FString& AllowedPackageRoot,
        const FString& EvaluatorClassPath);

    FString CreateStateTreeCamera(const FString& AssetPath, const FString& AllowedPackageRoot,
        const FString& StateTreePath);

    FString ReplaceRigNode(const FString& AssetPath, const FString& AllowedPackageRoot,
        const FString& NodePath, const FString& NewNodeClassPath,
        const TMap<FString, FString>& Properties, const FString& NodeComment);

    FString EditGraph(const FString& AssetPath, const FString& AllowedPackageRoot,
        const FString& InsertBeforeNodePath, const TArray<FWoolooCameraNodeSpec>& Nodes,
        const TArray<FString>& RemoveParameters, bool bApply);
}
