#include "WoolooCamera/Tools/CameraToolset.h"
#include "WoolooCamera/Graph/CameraRigService.h"

FString UWoolooCameraToolset::CreateBlueprintCameraRig(const FString& AssetPath, const FString& AllowedPackageRoot,
    const FString& EvaluatorClassPath)
{
    return Wooloo::Camera::CreateBlueprintRig(AssetPath, AllowedPackageRoot, EvaluatorClassPath);
}

FString UWoolooCameraToolset::CreateStateTreeCameraAsset(const FString& AssetPath, const FString& AllowedPackageRoot,
    const FString& StateTreePath)
{
    return Wooloo::Camera::CreateStateTreeCamera(AssetPath, AllowedPackageRoot, StateTreePath);
}

FString UWoolooCameraToolset::ReplaceCameraRigNode(const FString& AssetPath, const FString& AllowedPackageRoot,
    const FString& NodePath, const FString& NewNodeClassPath,
    const TMap<FString, FString>& Properties, const FString& NodeComment)
{
    return Wooloo::Camera::ReplaceRigNode(AssetPath, AllowedPackageRoot, NodePath,
        NewNodeClassPath, Properties, NodeComment);
}
