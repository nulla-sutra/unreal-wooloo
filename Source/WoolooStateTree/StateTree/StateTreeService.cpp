#include "WoolooStateTree/StateTree/StateTreeService.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Blueprint/StateTreeEvaluatorBlueprintBase.h"
#include "Blueprint/StateTreeTaskBlueprintBase.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "GameplayTagContainer.h"
#include "IDetailTreeNode.h"
#include "IPropertyRowGenerator.h"
#include "Misc/StringOutputDevice.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "PropertyBindingBinding.h"
#include "PropertyBindingBindableStructDescriptor.h"
#include "PropertyBindingDataView.h"
#include "PropertyBindingPath.h"
#include "PropertyBindingTypes.h"
#include "PropertyEditorModule.h"
#include "PropertyHandle.h"
#include "ScopedTransaction.h"
#include "Serialization/JsonSerializer.h"
#include "StateTree.h"
#include "StateTreeCompilerLog.h"
#include "StateTreeDelegates.h"
#include "StateTreeConditionBase.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeEditorPropertyBindings.h"
#include "StateTreeEditingSubsystem.h"
#include "StateTreeEvaluatorBase.h"
#include "StateTreeExecutionTypes.h"
#include "StateTreeFactory.h"
#include "StateTreePropertyFunctionBase.h"
#include "StateTreeSchema.h"
#include "StateTreeState.h"
#include "StateTreeTaskBase.h"
#include "StructUtils/PropertyBag.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"

namespace Wooloo::StateTree
{
    namespace
    {
        FWoolooStateTreeResult Result(bool bSuccess, const FString& Message, FGuid Id = {})
        {
            FWoolooStateTreeResult Value;
            Value.bSuccess = bSuccess;
            Value.Message = Message;
            Value.EntityId = Id;
            return Value;
        }

        bool InScope(const FString& Path, FString Root)
        {
            Root.RemoveFromEnd(TEXT("/"));
            FString Filename;
            return Root != TEXT("/Game") && FPackageName::IsValidLongPackageName(Root)
                && FPackageName::IsValidLongPackageName(Path) && Path.StartsWith(Root + TEXT("/"))
                && FPackageName::TryConvertLongPackageNameToFilename(Path, Filename)
                && !FPaths::ConvertRelativePathToFull(Filename)
                .StartsWith(FPaths::ConvertRelativePathToFull(FPaths::EngineDir()));
        }

        UStateTree* LoadTree(const FString& Path)
        {
            return FPackageName::IsValidLongPackageName(Path) ? LoadObject<UStateTree>(nullptr, *Path) : nullptr;
        }

        FWoolooStateTreeResult MoveTask(UStateTree& Tree, UStateTreeEditorData& Data,
            UStateTreeState* State, const FWoolooStateTreeEdit& Edit)
        {
            if (!GEditor) return Result(false, TEXT("MoveTask requires the editor."));
            if (!State || !Edit.StateId.IsValid()) return Result(false, TEXT("State ID not found."));
            if (!Edit.NodeId.IsValid()) return Result(false, TEXT("An existing task ID is required."));
            if (!State->Tasks.IsValidIndex(Edit.TargetIndex))
                return Result(false, TEXT("TargetIndex must be a valid final index in the state's Tasks array."));
            const auto OriginalIndex = State->Tasks.IndexOfByPredicate([&](const auto& Task)
            {
                return Task.ID == Edit.NodeId;
            });
            if (OriginalIndex == INDEX_NONE)
                return Result(false, TEXT("Task ID does not belong to the specified state's Tasks array."));
            if (OriginalIndex == Edit.TargetIndex)
                return Result(true, TEXT("Task is already at TargetIndex; no changes applied."), Edit.NodeId);

            auto* PropertyEditor = FModuleManager::LoadModulePtr<FPropertyEditorModule>(TEXT("PropertyEditor"));
            if (!PropertyEditor) return Result(false, TEXT("PropertyEditor module is unavailable."));
            auto Generator = PropertyEditor->CreatePropertyRowGenerator(FPropertyRowGeneratorArgs());
            Generator->SetObjects({State});

            const auto* TasksProperty = FindFProperty<FArrayProperty>(State->GetClass(),
                GET_MEMBER_NAME_CHECKED(UStateTreeState, Tasks));
            TSharedPtr<IPropertyHandle> TasksHandle;
            auto Pending = Generator->GetRootTreeNodes();
            while (!Pending.IsEmpty() && !TasksHandle)
            {
                auto Row = Pending.Pop(EAllowShrinking::No);
                // StateTree displays task elements as rows, so the array handle may be on a parent.
                for (auto Handle = Row->CreatePropertyHandle(); Handle && Handle->IsValidHandle();
                    Handle = Handle->GetParentHandle())
                {
                    if (Handle->GetProperty() != TasksProperty) continue;
                    TArray<UObject*> Owners;
                    Handle->GetOuterObjects(Owners);
                    if (Owners.Num() == 1 && Owners[0] == State)
                    {
                        TasksHandle = Handle;
                        break;
                    }
                }
                if (!TasksHandle)
                {
                    TArray<TSharedRef<IDetailTreeNode>> Children;
                    Row->GetChildren(Children, true);
                    Pending.Append(Children);
                }
            }
            auto TasksArray = TasksHandle ? TasksHandle->AsArray() : nullptr;
            uint32 NumTasks = 0;
            if (!TasksArray || !TasksHandle->IsEditable()
                || TasksArray->GetNumElements(NumTasks) != FPropertyAccess::Success
                || NumTasks != static_cast<uint32>(State->Tasks.Num()))
                return Result(false, TEXT("The state's Tasks array has no editable native property handle."));
            if (!State->Tasks.IsValidIndex(OriginalIndex) || !State->Tasks.IsValidIndex(Edit.TargetIndex)
                || State->Tasks[OriginalIndex].ID != Edit.NodeId)
                return Result(false, TEXT("Tasks changed while preparing the native property handle; retry the edit."));

            TArray<FGuid> ExpectedOrder;
            TArray<TObjectPtr<UObject>> ExpectedInstances;
            for (const auto& Task : State->Tasks)
            {
                ExpectedOrder.Add(Task.ID);
                ExpectedInstances.Add(Task.InstanceObject);
            }
            const auto MovedInstance = ExpectedInstances[OriginalIndex];
            ExpectedOrder.RemoveAt(OriginalIndex);
            ExpectedOrder.Insert(Edit.NodeId, Edit.TargetIndex);
            ExpectedInstances.RemoveAt(OriginalIndex);
            ExpectedInstances.Insert(MovedInstance, Edit.TargetIndex);

            // Match Details-panel drag/drop: move native values inside one undoable edit, without importing an array.
            FScopedTransaction Transaction(NSLOCTEXT("WoolooStateTree", "MoveTask", "Move StateTree Task"));
            Tree.Modify();
            Data.Modify();
            State->Modify();
            TasksHandle->NotifyPreChange();
            const auto MoveResult = TasksArray->MoveElementTo(OriginalIndex, Edit.TargetIndex);
            TasksHandle->NotifyPostChange(EPropertyChangeType::ArrayMove);
            TasksHandle->NotifyFinishedChangingProperties();

            UStateTreeEditingSubsystem::MarkAsModified(&Tree);
            auto _ = Tree.MarkPackageDirty();
            if (auto* Subsystem = GEditor->GetEditorSubsystem<UStateTreeEditingSubsystem>())
            {
                if (auto ViewModel = Subsystem->FindViewModel(&Tree)) ViewModel->NotifyAssetChangedExternally();
            }
            bool bMatches = State->Tasks.Num() == ExpectedOrder.Num();
            for (int32 Index = 0; bMatches && Index < ExpectedOrder.Num(); ++Index)
            {
                bMatches = State->Tasks[Index].ID == ExpectedOrder[Index]
                    && State->Tasks[Index].InstanceObject == ExpectedInstances[Index];
            }
            // Keep the undo transaction if a native edit or callback produced an unexpected result.
            if (MoveResult != FPropertyAccess::Success || !bMatches)
                return Result(false, TEXT("Native task move did not preserve the expected order and instances. "
                    "Inspect the asset or undo this edit before compiling or saving."), Edit.NodeId);
            return Result(true, TEXT("Task moved in memory; not compiled or saved."), Edit.NodeId);
        }

        TSharedRef<FJsonObject> Properties(const UStruct* Type, const void* Memory)
        {
            auto Json = MakeShared<FJsonObject>();
            if (Type && Memory)
            {
                for (TFieldIterator<FProperty> It(Type); It; ++It)
                {
                    FString Text;
                    It->ExportText_InContainer(0, Text, Memory, Memory, nullptr, PPF_None);
                    Json->SetStringField(It->GetName(), Text);
                }
            }
            return Json;
        }

        TSharedRef<FJsonObject> DescribeNode(const FStateTreeEditorNode& Node, const UStateTreeEditorData& Data)
        {
            auto Json = MakeShared<FJsonObject>();
            Json->SetStringField(TEXT("id"), Node.ID.ToString());
            Json->SetStringField(TEXT("type"), GetPathNameSafe(Node.Node.GetScriptStruct()));
            Json->SetStringField(TEXT("name"), Node.GetName().ToString());
            Json->SetStringField(TEXT("instance_object"), GetPathNameSafe(Node.InstanceObject));
            const auto View = Node.GetInstance();
            Json->SetStringField(TEXT("instance_type"), GetPathNameSafe(View.GetStruct()));
            Json->SetObjectField(TEXT("instance"), Properties(View.GetStruct(), View.GetMemory()));
            Json->SetObjectField(TEXT("node"), Properties(Node.Node.GetScriptStruct(), Node.Node.GetMemory()));
            TArray<TInstancedStruct<FPropertyBindingBindableStructDescriptor>> BindableStructs;
            // Native visibility ties each transition event to the conditions on its own transition.
            Data.GetBindableStructs(Node.ID, BindableStructs);
            TArray<TSharedPtr<FJsonValue>> Sources;
            for (const auto& Source : BindableStructs)
            {
                const auto& Desc = Source.Get();
                auto Item = MakeShared<FJsonObject>();
                Item->SetStringField(TEXT("id"), Desc.ID.ToString());
                Item->SetStringField(TEXT("name"), Desc.Name.ToString());
                Item->SetStringField(TEXT("type"), GetPathNameSafe(Desc.Struct));
                Sources.Add(MakeShared<FJsonValueObject>(Item));
            }
            Json->SetArrayField(TEXT("binding_sources"), Sources);
            return Json;
        }

        FStateTreeEditorNode* FindNode(UStateTreeEditorData& Data, FGuid Id, UObject*& Owner)
        {
            if (!Id.IsValid()) return nullptr;
            for (auto& Node : Data.GlobalTasks)
            {
                if (Node.ID == Id)
                {
                    Owner = &Data;
                    return &Node;
                }
            }
            for (auto& Node : Data.Evaluators)
            {
                if (Node.ID == Id)
                {
                    Owner = &Data;
                    return &Node;
                }
            }
            FStateTreeEditorNode* Found = nullptr;
            Data.VisitHierarchy([&](UStateTreeState& State, UStateTreeState*)
            {
                const auto Search = [&](TArray<FStateTreeEditorNode>& Nodes)
                {
                    for (auto& Node : Nodes)
                    {
                        if (Node.ID == Id)
                        {
                            Found = &Node;
                            Owner = &State;
                            return;
                        }
                    }
                };
                Search(State.Tasks);
                if (!Found) Search(State.EnterConditions);
                if (!Found && State.SingleTask.ID == Id)
                {
                    Found = &State.SingleTask;
                    Owner = &State;
                }
                for (auto& Transition : State.Transitions)
                {
                    if (!Found) Search(Transition.Conditions);
                }
                return Found ? EStateTreeVisitor::Break : EStateTreeVisitor::Continue;
            });
            if (!Found)
            {
                Data.GetPropertyEditorBindings()->ForEachMutableBinding([&](FPropertyBindingBinding& Binding)
                {
                    auto* Function = Binding.GetMutablePropertyFunctionNode().GetPtr<FStateTreeEditorNode>();
                    if (Function && Function->ID == Id)
                    {
                        Found = Function;
                        Owner = &Data;
                    }
                });
            }
            return Found;
        }

        // Function nodes are owned by their output binding. Remove only that binding's input subtree.
        void RemoveOwnedBinding(UStateTreeEditorData& Data, const FPropertyBindingPath& Target)
        {
            auto& Bindings = *Data.GetPropertyEditorBindings();
            TSet<FGuid> Functions;
            bool bAdded;
            do
            {
                bAdded = false;
                Bindings.ForEachBinding([&](const FPropertyBindingBinding& Binding)
                {
                    if (Binding.GetTargetPath() == Target || Functions.Contains(Binding.GetTargetPath().GetStructID()))
                    {
                        const auto* Function = Binding.GetPropertyFunctionNode().GetPtr<FStateTreeEditorNode>();
                        if (Function && !Functions.Contains(Function->ID))
                        {
                            Functions.Add(Function->ID);
                            bAdded = true;
                        }
                    }
                });
            }
            while (bAdded);
            Bindings.RemoveBindings([&](FPropertyBindingBinding& Binding)
            {
                return Binding.GetTargetPath() == Target || Functions.Contains(Binding.GetTargetPath().GetStructID());
            });
        }

        // Stage individual reflected values: UObject memory must never be copied as a UScriptStruct.
        struct FStagedInstanceProperty
        {
            FProperty* Property;
            void* Memory;

            explicit FStagedInstanceProperty(FProperty* InProperty)
                : Property(InProperty), Memory(Property->AllocateAndInitializeValue()) {}

            ~FStagedInstanceProperty()
            {
                Property->DestroyValue(Memory);
                FMemory::Free(Memory);
            }
        };

        bool ImportInstance(FStateTreeEditorNode& Node, UObject* Owner, const TMap<FString, FString>& Values,
                            bool bApply, FString& Error)
        {
            if (Values.IsEmpty()) return true;
            const auto View = Node.GetInstance();
            const auto* Type = View.GetStruct();
            if (!Type || !View.GetMemory())
            {
                Error = TEXT("An initialized node instance is required.");
                return false;
            }
            auto* InstanceObject = Node.InstanceObject.Get();
            TArray<TUniquePtr<FStagedInstanceProperty>> Staged;
            for (const auto& Pair : Values)
            {
                auto* Property = Type->FindPropertyByName(*Pair.Key);
                if (!Property || !Property->HasAnyPropertyFlags(CPF_Edit)
                    || Property->HasAnyPropertyFlags(
                        CPF_EditConst | CPF_Transient | CPF_InstancedReference | CPF_ContainsInstancedReference))
                {
                    Error = TEXT("Not an editable instance property: ") + Pair.Key;
                    return false;
                }
                auto Value = MakeUnique<FStagedInstanceProperty>(Property);
                Property->CopyCompleteValue(Value->Memory,
                                            Property->ContainerPtrToValuePtr<void>(View.GetMutableMemory()));
                FStringOutputDevice ImportErrors;
                const auto* Rest = Property->ImportText_Direct(*Pair.Value, Value->Memory,
                                                               InstanceObject ? InstanceObject : Owner, PPF_None,
                                                               &ImportErrors);
                if (!Rest || !FString(Rest).TrimStartAndEnd().IsEmpty() || !ImportErrors.IsEmpty())
                {
                    Error = TEXT("Import failed for ") + Pair.Key + TEXT(": ") + ImportErrors;
                    return false;
                }
                Staged.Add(MoveTemp(Value));
            }
            if (bApply)
            {
                if (InstanceObject) InstanceObject->Modify();
                // Commit only requested fields; preserve UObject identity, other fields and nested instance ownership.
                for (const auto& Value : Staged)
                {
                    if (InstanceObject) InstanceObject->PreEditChange(Value->Property);
                    Value->Property->CopyCompleteValue(
                        Value->Property->ContainerPtrToValuePtr<void>(View.GetMutableMemory()), Value->Memory);
                }
                auto* Base = Node.Node.GetMutablePtr<FStateTreeNodeBase>();
                for (const auto& Value : Staged)
                {
                    auto* Property = Value->Property;
                    FEditPropertyChain Chain;
                    Chain.AddTail(Property);
                    Chain.SetActivePropertyNode(Property);
                    Chain.SetActiveMemberPropertyNode(Property);
                    FPropertyChangedEvent Event(Property, EPropertyChangeType::ValueSet);
                    FPropertyChangedChainEvent ChainEvent(Chain, Event);
                    if (InstanceObject) InstanceObject->PostEditChangeChainProperty(ChainEvent);
                    if (Base) Base->PostEditInstanceDataChangeChainProperty(ChainEvent, Node.GetInstance());
                }
            }
            return true;
        }
    }

    FWoolooStateTreeResult Describe(const FString& Path)
    {
        auto* Tree = LoadTree(Path);
        auto* Data = Tree ? Cast<UStateTreeEditorData>(Tree->EditorData) : nullptr;
        if (!Data) return Result(false, TEXT("StateTree editor data not found."));
        auto Json = MakeShared<FJsonObject>();
        Json->SetStringField(TEXT("schema"), Data->Schema ? Data->Schema->GetClass()->GetPathName() : FString());
        TArray<TSharedPtr<FJsonValue>> Context;
        if (Data->Schema)
        {
            for (const auto& Desc : Data->Schema->GetContextDataDescs())
            {
                auto Item = MakeShared<FJsonObject>();
                Item->SetStringField(TEXT("id"), Desc.ID.ToString());
                Item->SetStringField(TEXT("name"), Desc.Name.ToString());
                Item->SetStringField(TEXT("type"), GetPathNameSafe(Desc.Struct));
                Context.Add(MakeShared<FJsonValueObject>(Item));
            }
        }
        Json->SetArrayField(TEXT("context"), Context);
        Json->SetStringField(TEXT("root_parameters_id"), Data->GetRootParametersGuid().ToString());
        const auto Parameters = Data->GetRootParametersPropertyBag().GetValue();
        Json->SetObjectField(TEXT("parameters"), Properties(Parameters.GetScriptStruct(), Parameters.GetMemory()));
        Json->SetBoolField(TEXT("needs_compile"), UStateTreeEditingSubsystem::NeedsRecompile(Tree));
        TArray<TSharedPtr<FJsonValue>> GlobalTasks;
        for (const auto& Node : Data->GlobalTasks)
            GlobalTasks.Add(
                MakeShared<FJsonValueObject>(DescribeNode(Node, *Data)));
        Json->SetArrayField(TEXT("global_tasks"), GlobalTasks);
        TArray<TSharedPtr<FJsonValue>> Evaluators;
        for (const auto& Node : Data->Evaluators)
            Evaluators.Add(
                MakeShared<FJsonValueObject>(DescribeNode(Node, *Data)));
        Json->SetArrayField(TEXT("evaluators"), Evaluators);
        TArray<TSharedPtr<FJsonValue>> States;
        Data->VisitHierarchy([&](UStateTreeState& State, UStateTreeState* Parent)
        {
            auto Item = MakeShared<FJsonObject>();
            Item->SetStringField(TEXT("id"), State.ID.ToString());
            Item->SetStringField(TEXT("parent"), Parent ? Parent->ID.ToString() : FString());
            Item->SetStringField(TEXT("name"), State.Name.ToString());
            Item->SetStringField(
                TEXT("type"), StaticEnum<EStateTreeStateType>()->GetNameStringByValue(static_cast<int64>(State.Type)));
            TArray<TSharedPtr<FJsonValue>> Tasks;
            for (const auto& Node : State.Tasks) Tasks.Add(MakeShared<FJsonValueObject>(DescribeNode(Node, *Data)));
            Item->SetArrayField(TEXT("tasks"), Tasks);
            if (State.SingleTask.Node.IsValid())
                Item->SetObjectField(
                    TEXT("single_task"), DescribeNode(State.SingleTask, *Data));
            TArray<TSharedPtr<FJsonValue>> Conditions;
            for (const auto& Node : State.EnterConditions)
                Conditions.Add(
                    MakeShared<FJsonValueObject>(DescribeNode(Node, *Data)));
            Item->SetArrayField(TEXT("enter_conditions"), Conditions);
            TArray<TSharedPtr<FJsonValue>> Transitions;
            for (const auto& Transition : State.Transitions)
            {
                auto Entry = MakeShared<FJsonObject>();
                Entry->SetStringField(TEXT("id"), Transition.ID.ToString());
                Entry->SetStringField(TEXT("target"), Transition.State.ID.ToString());
                Entry->SetStringField(
                    TEXT("target_type"),
                    StaticEnum<EStateTreeTransitionType>()->GetNameStringByValue(
                        static_cast<int64>(Transition.State.LinkType)));
                Entry->SetStringField(
                    TEXT("trigger"),
                    StaticEnum<EStateTreeTransitionTrigger>()->GetNameStringByValue(
                        static_cast<int64>(Transition.Trigger)));
                Entry->SetStringField(TEXT("event"), Transition.RequiredEvent.Tag.ToString());
                Entry->SetStringField(
                    TEXT("priority"),
                    StaticEnum<EStateTreeTransitionPriority>()->GetNameStringByValue(
                        static_cast<int64>(Transition.Priority)));
                TArray<TSharedPtr<FJsonValue>> Tests;
                for (const auto& Node : Transition.Conditions)
                    Tests.Add(
                        MakeShared<FJsonValueObject>(DescribeNode(Node, *Data)));
                Entry->SetArrayField(TEXT("conditions"), Tests);
                Transitions.Add(MakeShared<FJsonValueObject>(Entry));
            }
            Item->SetArrayField(TEXT("transitions"), Transitions);
            States.Add(MakeShared<FJsonValueObject>(Item));
            return EStateTreeVisitor::Continue;
        });
        Json->SetArrayField(TEXT("states"), States);
        TArray<TSharedPtr<FJsonValue>> Bindings;
        Data->GetPropertyEditorBindings()->ForEachBinding([&](const FPropertyBindingBinding& Binding)
        {
            auto Entry = MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("source_id"), Binding.GetSourcePath().GetStructID().ToString());
            Entry->SetStringField(TEXT("source_path"), Binding.GetSourcePath().ToString());
            Entry->SetStringField(TEXT("target_id"), Binding.GetTargetPath().GetStructID().ToString());
            Entry->SetStringField(TEXT("target_path"), Binding.GetTargetPath().ToString());
            Bindings.Add(MakeShared<FJsonValueObject>(Entry));
        });
        Json->SetArrayField(TEXT("bindings"), Bindings);
        TArray<TSharedPtr<FJsonValue>> Functions;
        Data->GetPropertyEditorBindings()->ForEachBinding([&](const FPropertyBindingBinding& Binding)
        {
            if (const auto* Function = Binding.GetPropertyFunctionNode().GetPtr<FStateTreeEditorNode>())
                Functions.Add(MakeShared<FJsonValueObject>(DescribeNode(*Function, *Data)));
        });
        Json->SetArrayField(TEXT("property_functions"), Functions);
        auto Value = Result(true, TEXT("Read only."));
        FJsonSerializer::Serialize(Json, TJsonWriterFactory<>::Create(&Value.Json));
        return Value;
    }

    FWoolooStateTreeResult Create(const FString& Path, const FString& Root, const FString& SchemaPath)
    {
        if (GEditor && GEditor->PlayWorld) return Result(false, TEXT("Stop PIE before authoring assets."));
        if (!InScope(Path, Root)) return Result(false, TEXT("Asset path is outside the explicit content root."));
        if (FindObject<UObject>(nullptr, *(Path + TEXT(".") + FPackageName::GetLongPackageAssetName(Path)))
            || FPackageName::DoesPackageExist(Path))
            return Result(false, TEXT("Asset already exists; use targeted edits."));
        auto* Schema = LoadClass<UStateTreeSchema>(nullptr, *SchemaPath);
        if (!Schema || Schema->HasAnyClassFlags(CLASS_Abstract) || !Schema->HasAnyClassFlags(CLASS_Native))
            return Result(false, TEXT("A concrete native schema class is required."));
        auto* Package = CreatePackage(*Path);
        auto* Factory = NewObject<UStateTreeFactory>();
        Factory->SetSchemaClass(Schema);
        auto* Tree = Cast<UStateTree>(Factory->FactoryCreateNew(UStateTree::StaticClass(), Package,
                                                                *FPackageName::GetLongPackageAssetName(Path),
                                                                RF_Public | RF_Standalone | RF_Transactional, nullptr,
                                                                GWarn));
        if (!Tree) return Result(false, TEXT("Native StateTree factory failed."));
        FAssetRegistryModule::AssetCreated(Tree);
        auto _ = Tree->MarkPackageDirty();
        return Result(true, TEXT("Created in memory; compile and save explicitly."));
    }

    FWoolooStateTreeResult Edit(const FString& Path, const FString& Root, const FWoolooStateTreeEdit& Edit)
    {
        if (GEditor && GEditor->PlayWorld) return Result(false, TEXT("Stop PIE before authoring assets."));
        if (!InScope(Path, Root)) return Result(false, TEXT("Asset path is outside the explicit content root."));
        auto* Tree = LoadTree(Path);
        auto* Data = Tree ? Cast<UStateTreeEditorData>(Tree->EditorData) : nullptr;
        if (!Data) return Result(false, TEXT("StateTree editor data not found."));

        FStructProperty* FloatParametersProperty = nullptr;
        FInstancedPropertyBag StagedFloatParameters;
        if (Edit.Operation == TEXT("EnsureFloatParameter"))
        {
            const auto* ValueText = Edit.Properties.Find(TEXT("Value"));
            if (Edit.Name.IsNone() || !FInstancedPropertyBag::IsPropertyNameValid(Edit.Name)
                || !ValueText || Edit.Properties.Num() != 1)
                return Result(false, TEXT("A valid parameter Name and a single Properties.Value are required."));

            // The engine JSON reader requires a container at the root.
            TArray<TSharedPtr<FJsonValue>> ParsedValues;
            const auto Reader = TJsonReaderFactory<>::Create(TEXT("[") + *ValueText + TEXT("]"));
            if (!FJsonSerializer::Deserialize(Reader, ParsedValues)
                || ParsedValues.Num() != 1 || !ParsedValues[0].IsValid() || ParsedValues[0]->Type != EJson::Number)
                return Result(false, TEXT("Properties.Value must contain one JSON number."));
            const auto Number = ParsedValues[0]->AsNumber();
            if (!FMath::IsFinite(Number) || FMath::Abs(Number) > TNumericLimits<float>::Max())
                return Result(false, TEXT("Properties.Value must be a finite Float."));
            const auto Value = static_cast<float>(Number);

            const auto& Parameters = Data->GetRootParametersPropertyBag();
            const auto* Existing = Parameters.FindPropertyDescByName(Edit.Name);
            if (Existing)
            {
                if (Existing->ValueType != EPropertyBagPropertyType::Float || Existing->ContainerTypes.Num() != 0)
                    return Result(false, TEXT("Existing parameter has a different type; no changes applied."));
                const auto CurrentValue = Parameters.GetValueFloat(Edit.Name);
                if (!CurrentValue.IsValid())
                    return Result(false, TEXT("Existing Float parameter could not be read."));
                if (CurrentValue.GetValue() == Value)
                    return Result(true, TEXT("Float parameter already has the requested value."),
                        Data->GetRootParametersGuid());
            }

            FloatParametersProperty = FindFProperty<FStructProperty>(Data->GetClass(), TEXT("RootParameterPropertyBag"));
            if (!FloatParametersProperty || FloatParametersProperty->Struct != FInstancedPropertyBag::StaticStruct())
                return Result(false, TEXT("Root parameter property bag is unavailable in this engine version."));

            // Stage the value before touching the editor object and keep existing property IDs intact.
            StagedFloatParameters = Parameters;
            if ((!Existing && StagedFloatParameters.AddProperty(Edit.Name, EPropertyBagPropertyType::Float)
                    != EPropertyBagAlterationResult::Success)
                || StagedFloatParameters.SetValueFloat(Edit.Name, Value) != EPropertyBagResult::Success)
                return Result(false, TEXT("Float parameter could not be set; no changes applied."));
        }

        auto* State = Data->GetMutableStateByID(Edit.StateId);
        // MoveTask validates and handles its no-op before starting an edit transaction.
        if (Edit.Operation == TEXT("MoveTask")) return MoveTask(*Tree, *Data, State, Edit);
        auto* Parent = Data->GetMutableStateByID(Edit.SourceId);
        FString Error;
        FGuid ChangedId;
        FScopedTransaction Transaction(NSLOCTEXT("WoolooStateTree", "Edit", "Edit StateTree"));
        Tree->Modify();
        Data->Modify();
        if (State) State->Modify();
        if (Parent) Parent->Modify();
        const auto Fail = [&](const FString& Message)
        {
            Transaction.Cancel();
            return Result(false, Message);
        };

        if (FloatParametersProperty)
        {
            FEditPropertyChain Chain;
            Chain.AddTail(FloatParametersProperty);
            Chain.SetActivePropertyNode(FloatParametersProperty);
            Chain.SetActiveMemberPropertyNode(FloatParametersProperty);
            Data->PreEditChange(Chain);
            *FloatParametersProperty->ContainerPtrToValuePtr<FInstancedPropertyBag>(Data) = MoveTemp(StagedFloatParameters);
            FPropertyChangedEvent Event(FloatParametersProperty, EPropertyChangeType::ValueSet);
            FPropertyChangedChainEvent ChainEvent(Chain, Event);
            Data->PostEditChangeChainProperty(ChainEvent);
            ChangedId = Data->GetRootParametersGuid();
        }
        else if (Edit.Operation == TEXT("EnsureObjectParameter"))
        {
            auto* Class = LoadClass<UObject>(nullptr, *Edit.TypePath);
            if (!Class || Edit.Name.IsNone()) return Fail(TEXT("Parameter name and object class are required."));
            const auto* Existing = Data->GetRootParametersPropertyBag().FindPropertyDescByName(Edit.Name);
            if (Existing)
            {
                if (Existing->ValueType != EPropertyBagPropertyType::Object || Existing->ValueTypeObject != Class
                    || Existing->ContainerTypes.Num() != 0)
                    return Fail(TEXT("Existing parameter has a different type; no changes applied."));
            }
            else
            {
                UE::PropertyBinding::FPropertyCreationDescriptor Creation;
                Creation.PropertyDesc = FPropertyBagPropertyDesc(Edit.Name, EPropertyBagPropertyType::Object, Class);
                Data->CreateRootProperties(MakeArrayView(&Creation, 1));
                if (Creation.PropertyDesc.Name != Edit.Name)
                    return Fail(
                        TEXT("Native parameter creation renamed the property unexpectedly."));
            }
            ChangedId = Data->GetRootParametersGuid();
            UStateTreeEditingSubsystem::MarkAsPubliclyModified(Tree);
            UE::StateTree::Delegates::OnParametersChanged.Broadcast(*Tree);
        }
        else if (Edit.Operation == TEXT("RemoveRootParameter"))
        {
            // Assets authored before 5.6 can still serialize a second copy of a removed parameter.
            PRAGMA_DISABLE_DEPRECATION_WARNINGS
            auto& LegacyParameters = Data->RootParameters.Parameters;
            PRAGMA_ENABLE_DEPRECATION_WARNINGS
            const bool bInCurrent = Data->GetRootParametersPropertyBag().FindPropertyDescByName(Edit.Name) != nullptr;
            const bool bInLegacy = LegacyParameters.FindPropertyDescByName(Edit.Name) != nullptr;
            if (Edit.Name.IsNone() || (!bInCurrent && !bInLegacy))
                return Fail(TEXT("An existing root parameter name is required."));
            const auto RootId = Data->GetRootParametersGuid();
            const auto ReferencesParameter = [&](const FPropertyBindingPath& BindingPath)
            {
                const auto Segments = BindingPath.GetSegments();
                return BindingPath.GetStructID() == RootId
                    && (Segments.IsEmpty() || Segments[0].GetName() == Edit.Name);
            };
            bool bReferenced = false;
            Data->GetPropertyEditorBindings()->ForEachBinding([&](const FPropertyBindingBinding& Binding)
            {
                bReferenced |= ReferencesParameter(Binding.GetSourcePath()) || ReferencesParameter(
                    Binding.GetTargetPath());
            });
            if (bReferenced) return Fail(TEXT("Remove bindings referencing this root parameter before removing it."));

            // The bag is editor-exposed but has no mutable native accessor. Use its reflected property and
            // the normal property-change notification so dependent StateTree references synchronize.
            auto* Property = FindFProperty<FStructProperty>(Data->GetClass(), TEXT("RootParameterPropertyBag"));
            if (!Property || Property->Struct != FInstancedPropertyBag::StaticStruct())
                return Fail(TEXT("Root parameter property bag is unavailable in this engine version."));
            auto Parameters = Data->GetRootParametersPropertyBag();
            auto LegacyCopy = LegacyParameters;
            if ((bInCurrent && Parameters.RemovePropertyByName(Edit.Name) != EPropertyBagAlterationResult::Success)
                || (bInLegacy && LegacyCopy.RemovePropertyByName(Edit.Name) != EPropertyBagAlterationResult::Success))
                return Fail(TEXT("Native property bag removal failed; no parameter changes applied."));

            FEditPropertyChain Chain;
            Chain.AddTail(Property);
            Chain.SetActivePropertyNode(Property);
            Chain.SetActiveMemberPropertyNode(Property);
            Data->PreEditChange(Chain);
            if (bInLegacy) LegacyParameters = MoveTemp(LegacyCopy);
            *Property->ContainerPtrToValuePtr<FInstancedPropertyBag>(Data) = MoveTemp(Parameters);
            FPropertyChangedEvent Event(Property, EPropertyChangeType::ValueSet);
            FPropertyChangedChainEvent ChainEvent(Chain, Event);
            Data->PostEditChangeChainProperty(ChainEvent);
            ChangedId = RootId;
        }
        else if (Edit.Operation == TEXT("AddEvaluator"))
        {
            if (Data->Schema && !Data->Schema->AllowEvaluators())
                return Fail(TEXT("This schema does not allow evaluators."));
            auto* Type = LoadObject<UStruct>(nullptr, *Edit.TypePath);
            auto* Struct = Cast<UScriptStruct>(Type);
            auto* EvaluatorClass = Cast<UClass>(Type);
            if (EvaluatorClass)
            {
                if (!EvaluatorClass->IsChildOf(UStateTreeEvaluatorBlueprintBase::StaticClass())
                    || EvaluatorClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists)
                    || (Data->Schema && !Data->Schema->IsClassAllowed(EvaluatorClass)))
                    return Fail(TEXT("A concrete StateTree evaluator class allowed by the schema is required."));
            }
            else if (!Struct || !Struct->IsChildOf(FStateTreeEvaluatorBase::StaticStruct())
                || Struct == FStateTreeEvaluatorBase::StaticStruct()
                || Struct == FStateTreeEvaluatorCommonBase::StaticStruct()
                || Struct == FStateTreeBlueprintEvaluatorWrapper::StaticStruct()
                || (Data->Schema && !Data->Schema->IsStructAllowed(Struct)))
                return Fail(TEXT("A concrete evaluator struct or evaluator class allowed by the schema is required."));
            UObject* ExistingOwner = nullptr;
            if (Edit.NodeId.IsValid() && FindNode(*Data, Edit.NodeId, ExistingOwner))
                return Fail(
                    TEXT("Node ID already exists."));

            FStateTreeEditorNode Added;
            if (EvaluatorClass)
            {
                // The StateTree uses this class to allocate the evaluator instance under the editor data.
                FStateTreeBlueprintEvaluatorWrapper Wrapper;
                Wrapper.EvaluatorClass = EvaluatorClass;
                Added.InitializeAs<FStateTreeBlueprintEvaluatorWrapper>(Data, MoveTemp(Wrapper));
            }
            else Added.InitializeAs(Data, Struct);
            if (Edit.NodeId.IsValid()) Added.ID = Edit.NodeId;
            if (!Edit.Name.IsNone()) Added.SetNodeName(Edit.Name);
            if (!ImportInstance(Added, Data, Edit.Properties, true, Error)) return Fail(Error);
            ChangedId = Added.ID;
            Data->Evaluators.Add(MoveTemp(Added));
        }
        else if (Edit.Operation == TEXT("AddState"))
        {
            if (Edit.Name.IsNone() || (Edit.SourceId.IsValid() && !Parent))
                return Fail(
                    TEXT("Name or parent state is invalid."));
            if (Edit.StateId.IsValid() && State) return Fail(TEXT("State ID already exists."));
            auto& Added = Parent ? Parent->AddChildState(Edit.Name) : Data->AddSubTree(Edit.Name);
            if (Edit.StateId.IsValid()) Added.ID = Edit.StateId;
            ChangedId = Added.ID;
        }
        else if (Edit.Operation == TEXT("RemoveState"))
        {
            if (!State) return Fail(TEXT("State ID not found."));
            if (State->Parent)
            {
                State->Parent->Modify();
                State->Parent->Children.Remove(State);
            }
            else Data->SubTrees.Remove(State);
            Data->ReparentStates();
            Data->RemoveInvalidBindings();
        }
        else if (Edit.Operation == TEXT("SetInstanceProperties"))
        {
            UObject* Owner = nullptr;
            auto* Node = FindNode(*Data, Edit.NodeId, Owner);
            if (!Node || !Node->Node.IsValid() || !Node->Node.GetScriptStruct()->IsChildOf(
                FStateTreeNodeBase::StaticStruct()))
                return Fail(TEXT("A valid native StateTree node ID is required."));
            if (!ImportInstance(*Node, Owner, Edit.Properties, false, Error)) return Fail(Error);
            Owner->Modify();
            if (!ImportInstance(*Node, Owner, Edit.Properties, true, Error)) return Fail(Error);
            ChangedId = Node->ID;
        }
        else if (Edit.Operation == TEXT("ReplaceTask"))
        {
            if (!State || !Edit.NodeId.IsValid()) return Fail(TEXT("State and task IDs are required."));
            auto* Existing = State->Tasks.FindByPredicate([&](const auto& Node) { return Node.ID == Edit.NodeId; });
            if (!Existing && State->SingleTask.ID == Edit.NodeId) Existing = &State->SingleTask;
            const auto* OldTask = Existing ? Existing->Node.GetPtr<FStateTreeTaskBase>() : nullptr;
            if (!OldTask) return Fail(TEXT("Expected an existing task."));

            FStateTreeEditorNode Replacement;
            auto* Type = LoadObject<UStruct>(nullptr, *Edit.TypePath);
            if (auto* TaskClass = Cast<UClass>(Type))
            {
                if (!TaskClass->IsChildOf(UStateTreeTaskBlueprintBase::StaticClass())
                    || TaskClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists)
                    || (Data->Schema && !Data->Schema->IsClassAllowed(TaskClass)))
                    return Fail(TEXT("Expected a concrete StateTree task class allowed by the schema."));

                FStateTreeBlueprintTaskWrapper Wrapper;
                Wrapper.TaskClass = TaskClass;
                Replacement.InitializeAs<FStateTreeBlueprintTaskWrapper>(State, MoveTemp(Wrapper));
                auto* Target = Replacement.InstanceObject.Get();
                if (!Target) return Fail(TEXT("Could not initialize replacement task instance."));

                // Keep authored values without borrowing subobjects owned by the previous instance.
                if (const auto* Source = Existing->InstanceObject.Get())
                {
                    for (TFieldIterator<FProperty> It(TaskClass); It; ++It)
                    {
                        const auto* Field = *It;
                        const auto* From = Source->GetClass()->FindPropertyByName(Field->GetFName());
                        constexpr auto Excluded = CPF_EditConst | CPF_Transient | CPF_InstancedReference
                            | CPF_ContainsInstancedReference;
                        if (!From || !From->SameType(Field) || From->ArrayDim != Field->ArrayDim
                            || !From->HasAnyPropertyFlags(CPF_Edit) || !Field->HasAnyPropertyFlags(CPF_Edit)
                            || From->HasAnyPropertyFlags(Excluded) || Field->HasAnyPropertyFlags(Excluded)) continue;
                        if (const auto* Bool = CastField<FBoolProperty>(Field))
                        {
                            // Separate native declarations can place the same bitfield at different offsets.
                            const auto* SourceBool = CastFieldChecked<FBoolProperty>(From);
                            for (int32 Index = 0; Index < Field->ArrayDim; ++Index)
                                Bool->SetPropertyValue_InContainer(Target, SourceBool->GetPropertyValue_InContainer(Source, Index), Index);
                        }
                        else
                        {
                            Field->CopyCompleteValue(Field->ContainerPtrToValuePtr<void>(Target),
                                                     From->ContainerPtrToValuePtr<void>(Source));
                        }
                    }
                }
                if (!ImportInstance(Replacement, State, Edit.Properties, true, Error)) return Fail(Error);
            }
            else
            {
                auto* Struct = Cast<UScriptStruct>(Type);
                if (!Struct || !Struct->IsChildOf(FStateTreeTaskBase::StaticStruct())
                    || Struct == FStateTreeTaskBase::StaticStruct() || Struct == FStateTreeTaskCommonBase::StaticStruct()
                    || Struct->HasMetaData(TEXT("Hidden")) || (Data->Schema && !Data->Schema->IsStructAllowed(Struct)))
                    return Fail(TEXT("Expected a native replacement allowed by the schema."));
                Replacement.InitializeAs(State, Struct);
                // Import into the staged node so a bad property cannot replace the existing task.
                for (const auto& [Name, Value] : Edit.Properties)
                {
                    auto* Property = Struct->FindPropertyByName(*Name);
                    if (!Property || !Property->HasAnyPropertyFlags(CPF_Edit) || Property->HasAnyPropertyFlags(
                        CPF_EditConst | CPF_Transient | CPF_InstancedReference | CPF_ContainsInstancedReference))
                        return Fail(TEXT("Not an editable node property: ") + Name);
                    FStringOutputDevice ImportErrors;
                    const auto* Rest = Property->ImportText_Direct(*Value,
                        Property->ContainerPtrToValuePtr<void>(Replacement.Node.GetMutableMemory()), State, PPF_None,
                        &ImportErrors);
                    if (!Rest || !FString(Rest).TrimStartAndEnd().IsEmpty() || !ImportErrors.IsEmpty())
                        return Fail(TEXT("Import failed for ") + Name + TEXT(": ") + ImportErrors);
                }
            }
            Replacement.ID = Existing->ID;
            Replacement.SetNodeName(OldTask->Name);
            auto* NewTask = Replacement.Node.GetMutablePtr<FStateTreeTaskBase>();
            NewTask->bTaskEnabled = OldTask->bTaskEnabled;
            NewTask->bConsideredForCompletion = OldTask->bConsideredForCompletion;

            *Existing = MoveTemp(Replacement);
            ChangedId = Existing->ID;
            TArray<FPropertyBindingPath> RemovedTargets;
            Data->GetPropertyEditorBindings()->ForEachBinding([&](const FPropertyBindingBinding& Binding)
            {
                const auto& Target = Binding.GetTargetPath();
                const auto TargetId = Target.GetStructID();
                if (TargetId != ChangedId && TargetId != Existing->GetNodeID()) return;
                const auto View = TargetId == ChangedId ? Existing->GetInstance() : FStateTreeDataView(Existing->Node);
                TArray<FPropertyBindingPathIndirection> Access;
                if (!View.GetStruct() || !Target.ResolveIndirectionsWithValue(View, Access)) RemovedTargets.Add(Target);
            });
            for (const auto& Target : RemovedTargets) RemoveOwnedBinding(*Data, Target);
        }
        else if (Edit.Operation == TEXT("AddTask") || Edit.Operation == TEXT("AddEnterCondition")
            || Edit.Operation == TEXT("AddTransitionCondition"))
        {
            if (!State) return Fail(TEXT("State ID not found."));
            auto* Type = LoadObject<UStruct>(nullptr, *Edit.TypePath);
            auto* Struct = Cast<UScriptStruct>(Type);
            auto* TaskClass = Cast<UClass>(Type);
            const auto bTask = Edit.Operation == TEXT("AddTask");
            if (TaskClass)
            {
                if (!bTask || !TaskClass->IsChildOf(UStateTreeTaskBlueprintBase::StaticClass())
                    || TaskClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists)
                    || (Data->Schema && !Data->Schema->IsClassAllowed(TaskClass)))
                    return Fail(TEXT("AddTask requires a concrete StateTree task class allowed by the schema."));
            }
            else if (!Struct || !Struct->IsChildOf(bTask
                                                       ? FStateTreeTaskBase::StaticStruct()
                                                       : FStateTreeConditionBase::StaticStruct())
                || (Data->Schema && !Data->Schema->IsStructAllowed(Struct)))
                return Fail(TEXT("Node struct is incompatible with the schema or operation."));
            UObject* ExistingOwner = nullptr;
            if (Edit.NodeId.IsValid() && FindNode(*Data, Edit.NodeId, ExistingOwner))
                return Fail(
                    TEXT("Node ID already exists."));
            auto* Nodes = bTask ? &State->Tasks : &State->EnterConditions;
            if (Edit.Operation == TEXT("AddTransitionCondition"))
            {
                auto* Transition = State->Transitions.FindByPredicate([&](const auto& Item)
                {
                    return Item.ID == Edit.TransitionId;
                });
                if (!Transition) return Fail(TEXT("Transition ID not found."));
                Nodes = &Transition->Conditions;
            }
            FStateTreeEditorNode Added;
            if (TaskClass)
            {
                // Match the native picker: set the class before InitializeAs allocates instance data.
                FStateTreeBlueprintTaskWrapper Wrapper;
                Wrapper.TaskClass = TaskClass;
                Added.InitializeAs<FStateTreeBlueprintTaskWrapper>(State, MoveTemp(Wrapper));
            }
            else Added.InitializeAs(State, Struct);
            if (Edit.NodeId.IsValid()) Added.ID = Edit.NodeId;
            if (!Edit.Name.IsNone()) Added.SetNodeName(Edit.Name);
            if (!ImportInstance(Added, State, Edit.Properties, true, Error)) return Fail(Error);
            ChangedId = Added.ID;
            Nodes->Add(MoveTemp(Added));
        }
        else if (Edit.Operation == TEXT("RemoveNode"))
        {
            UObject* Owner = nullptr;
            if (!FindNode(*Data, Edit.NodeId, Owner)) return Fail(TEXT("Node ID not found."));
            Owner->Modify();
            const auto Matches = [&](const FStateTreeEditorNode& Node) { return Node.ID == Edit.NodeId; };
            Data->GlobalTasks.RemoveAll(Matches);
            Data->Evaluators.RemoveAll(Matches);
            if (auto* NodeState = Cast<UStateTreeState>(Owner))
            {
                NodeState->Tasks.RemoveAll(Matches);
                NodeState->EnterConditions.RemoveAll(Matches);
                if (NodeState->SingleTask.ID == Edit.NodeId) NodeState->SingleTask.Reset();
                for (auto& Transition : NodeState->Transitions) Transition.Conditions.RemoveAll(Matches);
            }
            TArray<FPropertyBindingPath> FunctionTargets;
            Data->GetPropertyEditorBindings()->ForEachBinding([&](const FPropertyBindingBinding& Binding)
            {
                const auto* Function = Binding.GetPropertyFunctionNode().GetPtr<FStateTreeEditorNode>();
                if (Function && Function->ID == Edit.NodeId) FunctionTargets.Add(Binding.GetTargetPath());
            });
            for (const auto& Target : FunctionTargets) RemoveOwnedBinding(*Data, Target);
            Data->RemoveInvalidBindings();
        }
        else if (Edit.Operation == TEXT("SetTransition"))
        {
            if (!State) return Fail(TEXT("State ID not found."));
            const auto Trigger = StaticEnum<EStateTreeTransitionTrigger>()->GetValueByNameString(Edit.Trigger);
            const auto Type = StaticEnum<EStateTreeTransitionType>()->GetValueByNameString(Edit.TargetType);
            const auto Priority = StaticEnum<EStateTreeTransitionPriority>()->GetValueByNameString(Edit.Priority);
            auto* Target = Data->GetMutableStateByID(Edit.TargetStateId);
            const auto Tag = Edit.EventTag.IsEmpty()
                                 ? FGameplayTag()
                                 : FGameplayTag::RequestGameplayTag(*Edit.EventTag, false);
            if (Trigger == INDEX_NONE || Type == INDEX_NONE || Priority == INDEX_NONE
                || (Type == static_cast<int64>(EStateTreeTransitionType::GotoState) && !Target)
                || (!Edit.EventTag.IsEmpty() && !Tag.IsValid()))
                return Fail(TEXT("Invalid transition enum, target or event tag."));
            auto* Transition = State->Transitions.FindByPredicate([&](const auto& Item)
            {
                return Item.ID == Edit.TransitionId;
            });
            if (!Transition)
            {
                Transition = &State->AddTransition(static_cast<EStateTreeTransitionTrigger>(Trigger),
                                                   static_cast<EStateTreeTransitionType>(Type), Target);
                if (Edit.TransitionId.IsValid()) Transition->ID = Edit.TransitionId;
            }
            Transition->Trigger = static_cast<EStateTreeTransitionTrigger>(Trigger);
            Transition->State = Type == static_cast<int64>(EStateTreeTransitionType::GotoState)
                                    ? Target->GetLinkToState()
                                    : FStateTreeStateLink(static_cast<EStateTreeTransitionType>(Type));
            Transition->Priority = static_cast<EStateTreeTransitionPriority>(Priority);
            Transition->RequiredEvent.Tag = Tag;
            ChangedId = Transition->ID;
        }
        else if (Edit.Operation == TEXT("RemoveTransition"))
        {
            if (!State || !State->Transitions.ContainsByPredicate([&](const auto& Item)
            {
                return Item.ID == Edit.TransitionId;
            }))
                return Fail(TEXT("Transition ID not found."));
            State->Transitions.RemoveAll([&](const auto& Item) { return Item.ID == Edit.TransitionId; });
            Data->RemoveInvalidBindings();
        }
        else if (Edit.Operation == TEXT("BindPropertyFunction"))
        {
            auto* Struct = LoadObject<UScriptStruct>(nullptr, *Edit.TypePath);
            if (!Struct || !Struct->IsChildOf(FStateTreePropertyFunctionBase::StaticStruct())
                || Struct == FStateTreePropertyFunctionBase::StaticStruct()
                || Struct == FStateTreePropertyFunctionCommonBase::StaticStruct()
                || (Data->Schema && !Data->Schema->IsStructAllowed(Struct)))
                return Fail(TEXT("A native property function allowed by the schema is required."));

            FPropertyBindingPath Target(Edit.NodeId);
            TInstancedStruct<FPropertyBindingBindableStructDescriptor> TargetDesc;
            TArray<FPropertyBindingPathIndirection> TargetAccess;
            if (!Edit.NodeId.IsValid() || Edit.TargetPath.IsEmpty() || !Target.FromString(Edit.TargetPath)
                || !Data->GetBindableStructByID(Edit.NodeId, TargetDesc)
                || !Target.ResolveIndirections(TargetDesc.Get().Struct, TargetAccess, &Error) || TargetAccess.IsEmpty()
                || !TargetAccess.Last().GetProperty())
                return Fail(TEXT("Target binding property could not be resolved: ") + Error);

            // Stage both the function and its parameters before replacing an existing binding.
            FStateTreeEditorNode Function;
            Function.InitializeAs(Data, Struct);
            if (!Edit.Name.IsNone()) Function.SetNodeName(Edit.Name);
            if (!ImportInstance(Function, Data, Edit.Properties, true, Error)) return Fail(Error);
            FPropertyBindingPath Source(Function.GetInstanceDataID());
            TArray<FPropertyBindingPathIndirection> SourceAccess;
            if (Edit.SourcePath.IsEmpty() || !Source.FromString(Edit.SourcePath)
                || !Source.ResolveIndirectionsWithValue(Function.GetInstance(), SourceAccess, &Error)
                || SourceAccess.IsEmpty() || !SourceAccess.Last().GetProperty()
                || !SourceAccess[0].GetProperty()
                || SourceAccess[0].GetProperty()->GetMetaData(TEXT("Category")) != TEXT("Output"))
                return Fail(TEXT("A property function output path is required: ") + Error);
            if (UE::PropertyBinding::GetPropertyCompatibility(SourceAccess.Last().GetProperty(),
                                                              TargetAccess.Last().GetProperty()) ==
                UE::PropertyBinding::EPropertyCompatibility::Incompatible)
                return Fail(TEXT("Property function output is incompatible with the target property."));

            // Keep the concrete type of any instanced output segment for the compiled binding.
            Source.UpdateSegmentsFromIndirections(SourceAccess);
            RemoveOwnedBinding(*Data, Target);
            // Native editor-node initialization and binding storage retain the asset's ownership and ID rules.
            Data->GetPropertyEditorBindings()->AddStateTreeBinding(
                FStateTreePropertyPathBinding(FConstStructView::Make(Function), Source, Target));
            Data->OnPropertyBindingChanged(Source, Target);
            ChangedId = Function.GetInstanceDataID();
        }
        else if (Edit.Operation == TEXT("BindProperty") || Edit.Operation == TEXT("RemoveBinding"))
        {
            FPropertyBindingPath Target;
            Target.SetStructID(Edit.NodeId);
            if (Edit.TargetPath.IsEmpty() || !Target.FromString(Edit.TargetPath) || !Edit.NodeId.IsValid())
                return Fail(TEXT("Invalid target binding path."));
            TInstancedStruct<FPropertyBindingBindableStructDescriptor> TargetDesc;
            TArray<FPropertyBindingPathIndirection> TargetAccess;
            if (!Data->GetBindableStructByID(Edit.NodeId, TargetDesc)
                || !Target.ResolveIndirections(TargetDesc.Get().Struct, TargetAccess, &Error) || TargetAccess.IsEmpty()
                || !TargetAccess.Last().GetProperty())
                return Fail(TEXT("Target binding property could not be resolved: ") + Error);
            if (Edit.Operation == TEXT("RemoveBinding")) RemoveOwnedBinding(*Data, Target);
            else
            {
                FPropertyBindingPath Source;
                Source.SetStructID(Edit.SourceId.IsValid() ? Edit.SourceId : Data->GetRootParametersGuid());
                if (!Source.FromString(Edit.SourcePath)) return Fail(TEXT("Invalid source binding path."));
                TInstancedStruct<FPropertyBindingBindableStructDescriptor> SourceDesc;
                TArray<FPropertyBindingPathIndirection> SourceAccess;
                TArray<TInstancedStruct<FPropertyBindingBindableStructDescriptor>> Accessible;
                Data->GetBindableStructs(Edit.NodeId, Accessible);
                if (!Accessible.ContainsByPredicate([&](const auto& Desc)
                    {
                        return Desc.Get().ID == Source.GetStructID();
                    })
                    || !Data->GetBindableStructByID(Source.GetStructID(), SourceDesc))
                    return Fail(TEXT("Source binding is unavailable in the target execution path."));
                const auto* TargetProperty = TargetAccess.Last().GetProperty();
                if (Edit.SourcePath.IsEmpty())
                {
                    // Native bindings can copy a whole context object/struct into a matching property.
                    const auto* ObjectProperty = CastField<FObjectPropertyBase>(TargetProperty);
                    const auto* StructProperty = CastField<FStructProperty>(TargetProperty);
                    const auto* SourceType = SourceDesc.Get().Struct.Get();
                    if (!SourceType
                        || !((ObjectProperty && SourceType->IsChildOf(ObjectProperty->PropertyClass))
                            || (StructProperty && SourceType == StructProperty->Struct)))
                        return Fail(TEXT("Whole-source binding type is incompatible with the target property."));
                }
                else
                {
                    if (!Source.ResolveIndirections(SourceDesc.Get().Struct, SourceAccess, &Error))
                    {
                        // An event's payload type is carried by its editor instance, not by FInstancedStruct itself.
                        FPropertyBindingDataView SourceView;
                        if (!Data->GetBindingDataViewByID(Source.GetStructID(), SourceView) || !SourceView.GetMemory()
                            || !Source.ResolveIndirectionsWithValue(SourceView, SourceAccess, &Error))
                            return Fail(TEXT("Source binding property could not be resolved: ") + Error);
                        Source.UpdateSegmentsFromIndirections(SourceAccess);
                    }
                    if (SourceAccess.IsEmpty() || !SourceAccess.Last().GetProperty())
                        return Fail(TEXT("Source binding property could not be resolved: ") + Error);
                    if (UE::PropertyBinding::GetPropertyCompatibility(SourceAccess.Last().GetProperty(), TargetProperty)
                        == UE::PropertyBinding::EPropertyCompatibility::Incompatible)
                        return Fail(TEXT("Binding property types are incompatible."));
                }
                RemoveOwnedBinding(*Data, Target);
                Data->AddPropertyBinding(Source, Target);
                Data->OnPropertyBindingChanged(Source, Target);
            }
        }
        else return Fail(TEXT("Unknown operation. Inspect FWoolooStateTreeEdit documentation."));

        Data->UpdateBindings();
        UStateTreeEditingSubsystem::MarkAsModified(Tree);
        auto _ = Tree->MarkPackageDirty();
        if (GEditor)
        {
            if (auto* Subsystem = GEditor->GetEditorSubsystem<UStateTreeEditingSubsystem>())
            {
                if (auto ViewModel = Subsystem->FindViewModel(Tree)) ViewModel->NotifyAssetChangedExternally();
            }
        }
        return Result(true, TEXT("Edited in memory; not compiled or saved."), ChangedId);
    }

    FWoolooStateTreeResult Compile(const FString& Path, const FString& Root)
    {
        if (GEditor && GEditor->PlayWorld) return Result(false, TEXT("Stop PIE before compiling assets."));
        if (!InScope(Path, Root)) return Result(false, TEXT("Asset path is outside the explicit content root."));
        auto* Tree = LoadTree(Path);
        if (!Tree) return Result(false, TEXT("StateTree not found."));
        FStateTreeCompilerLog Log;
        const auto bSuccess = UStateTreeEditingSubsystem::CompileStateTree(Tree, Log);
        FString Messages;
        for (const auto& Message : Log.ToTokenizedMessages()) Messages += Message->ToText().ToString() + TEXT("\n");
        return Result(bSuccess, Messages.IsEmpty()
                                    ? (bSuccess ? TEXT("Compiled; not saved.") : TEXT("Compilation failed."))
                                    : Messages);
    }

    FWoolooStateTreeResult Save(const FString& Path, const FString& Root)
    {
        if (GEditor && GEditor->PlayWorld) return Result(false, TEXT("Stop PIE before saving authored assets."));
        if (!InScope(Path, Root)) return Result(false, TEXT("Asset path is outside the explicit content root."));
        auto* Tree = LoadTree(Path);
        if (!Tree) return Result(false, TEXT("StateTree not found."));
        FSavePackageArgs Args;
        Args.TopLevelFlags = RF_Public | RF_Standalone;
        const auto Filename = FPackageName::LongPackageNameToFilename(Path, FPackageName::GetAssetPackageExtension());
        return Result(UPackage::SavePackage(Tree->GetOutermost(), Tree, *Filename, Args),
                      TEXT("Save result; only the requested package was processed."));
    }
}
