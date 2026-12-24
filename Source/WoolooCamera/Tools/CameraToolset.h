#pragma once

#include "CoreMinimal.h"
#include "ToolsetRegistry/ToolsetDefinition.h"
#include "CameraToolset.generated.h"

/** One leaf to insert into an existing Sequence. Property values use native ImportText syntax. */
USTRUCT(BlueprintType)
struct WOOLOOCAMERA_API FWoolooCameraNodeSpec
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Camera")
    FString ClassPath;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Camera")
    TMap<FString, FString> Properties;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Camera")
    int32 X = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Camera")
    int32 Y = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Camera")
    FString Comment;
};

UCLASS(BlueprintType, Hidden)
class WOOLOOCAMERA_API UWoolooCameraToolset : public UToolsetDefinition
{
    GENERATED_BODY()

public:
    /** Create and build an unsaved Camera Rig with a single Blueprint camera node.
     * EvaluatorClassPath must be the full generated class path of a compiled evaluator Blueprint.
     * Requires stopped PIE and a new package under AllowedPackageRoot. Returns JSON diagnostics. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="Camera")
    static FString CreateBlueprintCameraRig(const FString& AssetPath, const FString& AllowedPackageRoot,
        const FString& EvaluatorClassPath);

    /** Create and build an unsaved Camera Asset with a native StateTree Camera Director.
     * StateTreePath is a compiled Gameplay Camera Director tree's package name.
     * Requires stopped PIE and a new package under AllowedPackageRoot. Returns JSON diagnostics. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="Camera")
    static FString CreateStateTreeCameraAsset(const FString& AssetPath, const FString& AllowedPackageRoot,
        const FString& StateTreePath);

    /** Replace one registered leaf node in a native Camera Rig, with Undo support.
     * AssetPath is a package name; NodePath is the exact Rig-relative UObject path.
     * Properties contains top-level editable fields in native ImportText syntax.
     * Preserves incoming execution slots, enabled state and graph position; uses NodeComment.
     * Refuses bindings and unsupported references. Requires stopped PIE and a closed Rig editor.
     * Keep that editor closed during this operation's Undo/Redo, then reopen to inspect the graph.
     * Returns JSON with success, asset_path, old_node_path, new_node_path, dirty and message.
     * Leaves the Rig dirty and needing a build. Does not build, save or use source control. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="Camera")
    static FString ReplaceCameraRigNode(const FString& AssetPath, const FString& AllowedPackageRoot,
        const FString& NodePath, const FString& NewNodeClassPath,
        const TMap<FString, FString>& Properties, const FString& NodeComment);

    /** Preview or apply a Camera Rig Sequence insertion and/or interface parameter removal.
     * Pass the exact package name and a containing content folder. InsertBeforeNodePath is relative
     * to the Rig. Leave it empty with no Nodes for parameter-only edits, also supported on Camera assets.
     * Removal includes matching parameter getters and their links. Preview lists current graph and parameters.
     * Apply with PIE stopped and the asset editor closed. Empty edits with Apply rebuild the asset.
     * Builds and returns JSON diagnostics without saving.
     * A build failure leaves the edit unsaved for inspection or Undo. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="Camera")
    static FString EditCameraGraph(const FString& AssetPath, const FString& AllowedPackageRoot,
        const FString& InsertBeforeNodePath, const TArray<FWoolooCameraNodeSpec>& Nodes,
        const TArray<FString>& RemoveParameters, bool bApply = false);
};
