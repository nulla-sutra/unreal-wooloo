#pragma once

#include "CoreMinimal.h"
#include "StateTreeToolTypes.generated.h"

USTRUCT(BlueprintType)
struct WOOLOOSTATETREE_API FWoolooStateTreeResult
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly, Category="StateTree") bool bSuccess = false;
    UPROPERTY(BlueprintReadOnly, Category="StateTree") FString Message;
    UPROPERTY(BlueprintReadOnly, Category="StateTree") FString Json;
    UPROPERTY(BlueprintReadOnly, Category="StateTree") FGuid EntityId;
};

/** One explicit edit. No action compiles or saves implicitly. IDs come from DescribeStateTree. */
USTRUCT(BlueprintType)
struct WOOLOOSTATETREE_API FWoolooStateTreeEdit
{
    GENERATED_BODY()
    /** AddState, RemoveState, AddTask, MoveTask, ReplaceTask, AddEvaluator, AddEnterCondition, AddTransitionCondition, SetInstanceProperties,
     * RemoveNode, SetTransition, RemoveTransition, EnsureObjectParameter, EnsureFloatParameter, RemoveRootParameter,
     * BindProperty, BindPropertyFunction, RemoveBinding. */
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FString Operation;
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FGuid StateId;
    /** AddState parent; invalid creates a root. BindProperty source; invalid selects global parameters. */
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FGuid SourceId;
    /** Binding target node, or existing task to move or replace within StateId.
     * BindPropertyFunction returns its owned function instance ID in EntityId. */
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FGuid NodeId;
    /** MoveTask only: final zero-based index in StateId's Tasks array. No cross-state moves.
     * An unchanged index succeeds without modifying the asset. */
    UPROPERTY(BlueprintReadWrite, Category="StateTree") int32 TargetIndex = INDEX_NONE;
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FGuid TransitionId;
    /** AddState, EnsureObjectParameter and EnsureFloatParameter require a name; naming added nodes is optional.
     * RemoveRootParameter removes an unbound name from the current and legacy editor parameter bags.
     * The name can exist only in the legacy bag after migration. */
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FName Name;
    /** AddTask and ReplaceTask accept a task struct or concrete UStateTreeTaskBlueprintBase class path.
     * AddEvaluator accepts an evaluator struct or concrete UStateTreeEvaluatorBlueprintBase class path, including Blueprint _C classes.
     * Conditions and BindPropertyFunction use native struct paths. EnsureObjectParameter uses an object class path. */
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FString TypePath;
    /** Editable instance fields using UE ImportText. ReplaceTask configures native structs on the node itself.
     * Class replacements retain matching editable values before applying overrides, excluding instanced subobjects.
     * EnsureFloatParameter requires a single Value entry containing a finite JSON number as text. */
    UPROPERTY(BlueprintReadWrite, Category="StateTree") TMap<FString, FString> Properties;
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FGuid TargetStateId;
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FString Trigger = TEXT("OnTick");
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FString TargetType = TEXT("GotoState");
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FString Priority = TEXT("Normal");
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FString EventTag;
    /** Empty binds the whole source context object/struct; otherwise a property path within that source.
     * BindPropertyFunction requires an output path on the new function, e.g. bMatches. */
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FString SourcePath;
    UPROPERTY(BlueprintReadWrite, Category="StateTree") FString TargetPath;
};
