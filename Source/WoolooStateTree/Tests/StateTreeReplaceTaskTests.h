#pragma once

#if WITH_TESTS

#include "Blueprint/StateTreeTaskBlueprintBase.h"
#include "StateTreeReplaceTaskTests.generated.h"

UCLASS(Hidden, HideDropdown, NotBlueprintable)
class UWoolooReplaceTestTask : public UStateTreeTaskBlueprintBase
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = Parameter)
    TArray<FName> Steps;

    UPROPERTY(EditAnywhere, Category = Parameter)
    bool bRepeat = false;

    UPROPERTY(EditAnywhere, Category = Input, meta = (Optional))
    int32 Count = 0;

    UPROPERTY(EditAnywhere, Category = Output)
    int32 Result = 0;
};

UCLASS(Hidden, HideDropdown, NotBlueprintable)
class UWoolooSpecializedReplaceTestTask final : public UWoolooReplaceTestTask
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = Input, meta = (Optional))
    int32 ExtraCount = 0;
};

#endif
