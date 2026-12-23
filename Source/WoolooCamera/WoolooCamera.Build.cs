using UnrealBuildTool;

public class WoolooCamera : ModuleRules
{
    public WoolooCamera(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        bLegacyParentIncludePaths = true;

        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "ToolsetRegistry" });
        PrivateDependencyModuleNames.AddRange(new[] { "GameplayCameras", "StateTreeModule", "UnrealEd", "AssetRegistry", "Json" });
    }
}
