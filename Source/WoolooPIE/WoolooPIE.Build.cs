using UnrealBuildTool;

public class WoolooPIE : ModuleRules
{
    public WoolooPIE(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        bLegacyParentIncludePaths = true;

        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "ToolsetRegistry" });
        PrivateDependencyModuleNames.AddRange(new[]
        {
            "UnrealEd", "EnhancedInput", "InputCore", "GameplayAbilities", "Json", "SessionServices", "WoolooPIEClient"
        });
    }
}
