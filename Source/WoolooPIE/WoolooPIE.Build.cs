using UnrealBuildTool;

public class WoolooPIE : ModuleRules
{
    public WoolooPIE(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        bLegacyParentIncludePaths = true;

        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "ToolsetRegistry" });
        if (Target.Version.MajorVersion > 5 || (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion >= 9))
        {
            PublicDependencyModuleNames.Add("AsyncFunctionResult");
        }

        PrivateDependencyModuleNames.AddRange(new[]
        {
            "UnrealEd", "EnhancedInput", "InputCore", "GameplayAbilities", "Json", "SessionServices", "WoolooPIEClient"
        });
    }
}
