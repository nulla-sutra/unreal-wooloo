#if WITH_TESTS && WITH_DEV_AUTOMATION_TESTS && (UE_BUILD_DEBUG || UE_BUILD_DEVELOPMENT)

#include "WoolooStateTree/Tests/StateTreeReplaceTaskTests.h"

#include "WoolooStateTree/Tools/StateTreeToolset.h"
#include "Editor.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorPropertyBindings.h"
#include "StateTreeState.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWoolooStateTreeReplaceTaskTest,
    "Wooloo.StateTree.ReplaceTask.PreserveObjectTaskAndBindings",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWoolooStateTreeReplaceTaskTest::RunTest(const FString& Parameters)
{
    if (!TestTrue(TEXT("The editor is idle"), GEditor && !GEditor->PlayWorld && !GEditor->IsTransactionActive()))
        return false;

    // Use a unique in-memory package so the public tool can perform its usual path and ownership checks.
    const auto Root = TEXT("/Game/WoolooStateTreeTests/") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const auto Path = Root + TEXT("/Tree");
    auto* Package = CreatePackage(*Path);
    const TStrongObjectPtr<UStateTree> Tree(NewObject<UStateTree>(Package, TEXT("Tree"), RF_Transactional));
    ON_SCOPE_EXIT
    {
        Tree->SetFlags(RF_Transient);
        Package->SetFlags(RF_Transient);
        Package->SetDirtyFlag(false);
    };

    auto* Data = NewObject<UStateTreeEditorData>(Tree.Get(), NAME_None, RF_Transactional);
    Tree->EditorData = Data;
    auto& State = Data->AddRootState();
    const auto AddTask = [&State](UClass* Class)
    {
        FStateTreeBlueprintTaskWrapper Wrapper;
        Wrapper.TaskClass = Class;
        return State.AddTask<FStateTreeBlueprintTaskWrapper>(MoveTemp(Wrapper)).ID;
    };
    const auto BeforeId = AddTask(UWoolooReplaceTestTask::StaticClass());
    const auto TaskId = AddTask(UWoolooSpecializedReplaceTestTask::StaticClass());
    const auto AfterId = AddTask(UWoolooReplaceTestTask::StaticClass());
    auto& Tasks = State.Tasks;
    auto* Original = CastChecked<UWoolooSpecializedReplaceTestTask>(Tasks[1].InstanceObject.Get());
    Original->Steps = {TEXT("First"), TEXT("Last")};
    Original->bRepeat = true;
    Tasks[1].SetNodeName(TEXT("AuthoredName"));
    Tasks[1].Node.GetMutable<FStateTreeTaskBase>().bTaskEnabled = false;
    Data->AddPropertyBinding(Tasks[0], TEXT("Result"), Tasks[1], TEXT("Count"));
    Data->AddPropertyBinding(Tasks[0], TEXT("Result"), Tasks[1], TEXT("ExtraCount"));
    Data->AddPropertyBinding(Tasks[1], TEXT("Result"), Tasks[2], TEXT("Count"));
    const auto* Bindings = Data->GetPropertyEditorBindings();
    if (!TestEqual(TEXT("Three fixture bindings"), Bindings->GetBindings().Num(), 3)) return false;

    FWoolooStateTreeEdit Edit;
    Edit.Operation = TEXT("ReplaceTask");
    Edit.StateId = State.ID;
    Edit.NodeId = TaskId;
    Edit.TypePath = UStateTreeTaskBlueprintBase::StaticClass()->GetPathName();
    const auto Replace = [&]() { return UWoolooStateTreeToolset::EditStateTree(Path, Root, Edit); };
    TestFalse(TEXT("Abstract task class rejected"), Replace().bSuccess);
    Edit.TypePath = UWoolooReplaceTestTask::StaticClass()->GetPathName();
    Edit.Properties.Add(TEXT("ExtraCount"), TEXT("9"));
    TestFalse(TEXT("A property missing from the replacement is rejected"), Replace().bSuccess);
    TestTrue(TEXT("Rejected edits retain the original instance"), Tasks[1].InstanceObject.Get() == Original);
    TestEqual(TEXT("Rejected edits retain all bindings"), Bindings->GetBindings().Num(), 3);

    Edit.Properties.Reset();
    const auto Result = Replace();
    if (!TestTrue(*Result.Message, Result.bSuccess)) return false;
    TestEqual(TEXT("Result identifies the original task"), Result.EntityId, TaskId);
    if (!TestEqual(TEXT("Task count"), Tasks.Num(), 3)) return false;
    TestTrue(TEXT("Task order and IDs"), Tasks[0].ID == BeforeId && Tasks[1].ID == TaskId && Tasks[2].ID == AfterId);
    const auto& Node = Tasks[1];
    const auto* Wrapper = Node.Node.GetPtr<FStateTreeBlueprintTaskWrapper>();
    TestTrue(TEXT("Wrapper points to the new class"), Wrapper && Wrapper->TaskClass == UWoolooReplaceTestTask::StaticClass());
    TestFalse(TEXT("Disabled task stays disabled"), Node.Node.Get<FStateTreeTaskBase>().bTaskEnabled);
    TestEqual(TEXT("Authored task name"), Node.GetName(), FName(TEXT("AuthoredName")));
    const auto* Instance = Cast<UWoolooReplaceTestTask>(Node.InstanceObject.Get());
    if (!TestTrue(TEXT("Fresh instance of the requested class"),
        Instance && Instance->GetClass() == UWoolooReplaceTestTask::StaticClass() && Instance->GetOuter() == &State))
        return false;
    TestTrue(TEXT("Editable array copied"), Instance->Steps == Original->Steps);
    TestTrue(TEXT("Editable flag copied"), Instance->bRepeat);
    const auto Remaining = Bindings->GetBindings();
    TestEqual(TEXT("Only the retired target binding is removed"), Remaining.Num(), 2);
    const auto HasBinding = [Remaining](FGuid Source, FGuid Target)
    {
        return Remaining.ContainsByPredicate([&](const auto& Binding)
        {
            return Binding.GetSourcePath().GetStructID() == Source && Binding.GetSourcePath().ToString() == TEXT("Result")
                && Binding.GetTargetPath().GetStructID() == Target && Binding.GetTargetPath().ToString() == TEXT("Count");
        });
    };
    TestTrue(TEXT("Incoming binding retained"), HasBinding(BeforeId, TaskId));
    TestTrue(TEXT("Outgoing binding retained"), HasBinding(TaskId, AfterId));
    return true;
}

#endif
