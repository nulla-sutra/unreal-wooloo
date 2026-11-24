#pragma once

#include "ToolsetRegistry/ToolCallAsyncResultString.h"
#include "ToolsetRegistry/ToolsetDefinition.h"
#include "WoolooPIE/Tools/PIEToolTypes.h"
#include "PIEToolset.generated.h"

UCLASS(Hidden)
class WOOLOOPIE_API UWoolooPIEToolset : public UToolsetDefinition
{
    GENERATED_BODY()
public:
    /** Queue in-process PIE for the current map with temporary settings. Confirm startup with DescribeSession. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="PIE")
    static FWoolooPIEResult StartSession(const FString& ExpectedMapPackage, EWoolooPIESessionMode Mode, int32 NumPlayers);

    /** One read-only snapshot of every in-process PIE world and its players. Does not start PIE. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="PIE")
    static FWoolooPIEResult DescribeSession();

    /** List authorized game and dedicated server processes discovered on this machine. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="PIE")
    static FWoolooPIEResult DescribeStandaloneSessions();

    /** Read the local Controller and Pawn in the selected standalone network client. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="PIE")
    static UToolCallAsyncResultString* DescribeStandalonePlayer(const FGuid& SessionId, const FGuid& InstanceId,
        const FString& ExpectedMapPackage, int32 LocalPlayerIndex);

    /** Submit paced native Debug Key taps in the selected standalone network client. Returns the submitted count. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="PIE")
    static UToolCallAsyncResultString* InjectStandaloneDebugKeySequence(const FGuid& SessionId, const FGuid& InstanceId,
        const FString& ExpectedMapPackage, const FWoolooPIEPlayerTarget& Target, const TArray<FWoolooPIEDebugKeyStep>& Steps);

    /** Submit one frame of native Enhanced Input. Success means submitted, not ability/network success. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="PIE")
    static FWoolooPIEResult InjectInputAction(const FWoolooPIEPlayerTarget& Target,
        const FString& InputActionPath, const FVector& Value);

    /** Queue one-frame inputs at game-time offsets in the selected PIE world. The first offset must be zero. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="PIE")
    static FWoolooPIEResult InjectInputSequence(const FWoolooPIEPlayerTarget& Target,
        const TArray<FWoolooPIEInputStep>& Steps);

    /** Tap bound native Debug Keys on the selected PIE player's input stack at game-time offsets. */
    UFUNCTION(BlueprintCallable, meta=(AICallable), Category="PIE")
    static FWoolooPIEResult InjectDebugKeySequence(const FWoolooPIEPlayerTarget& Target,
        const TArray<FWoolooPIEDebugKeyStep>& Steps);
};
