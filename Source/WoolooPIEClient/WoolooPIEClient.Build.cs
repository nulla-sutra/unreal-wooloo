using UnrealBuildTool;

public class WoolooPIEClient : ModuleRules
{
    public WoolooPIEClient(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        bLegacyParentIncludePaths = true;

        PrivateDependencyModuleNames.AddRange(new[] { "ApplicationCore", "Core", "CoreUObject", "Engine", "EnhancedInput", "InputCore", "Json" });
    }
}
