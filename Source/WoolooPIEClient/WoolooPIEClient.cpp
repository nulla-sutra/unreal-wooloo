#include "Modules/ModuleManager.h"

#if UE_BUILD_DEBUG || UE_BUILD_DEVELOPMENT
#include "CoreGlobals.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CoreMisc.h"
#include "WoolooPIEClient/Session/StandaloneDebugKeySequence.h"
#include "WoolooPIEClient/Session/StandalonePlayerInspection.h"

class FWoolooPIEClientModule final : public IModuleInterface
{
    virtual void StartupModule() override
    {
        if (!GIsEditor && IsRunningGame() && !IsRunningDedicatedServer())
        {
            auto& Console = IConsoleManager::Get();
            DescribePlayerCommand = Console.RegisterConsoleCommand(
                Wooloo::PIEClient::DescribePlayerCommandName, TEXT("Read the selected local player in a standalone network client."),
                FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Wooloo::PIEClient::DescribePlayer), ECVF_Cheat);
            DebugKeySequenceCommand = Console.RegisterConsoleCommand(
                Wooloo::PIEClient::DebugKeySequenceCommandName, TEXT("Submit native Debug Key taps in a standalone network client."),
                FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Wooloo::PIEClient::StartDebugKeySequence), ECVF_Cheat);
        }
    }

    virtual void ShutdownModule() override
    {
        if (DebugKeySequenceCommand)
        {
            IConsoleManager::Get().UnregisterConsoleObject(DebugKeySequenceCommand);
            DebugKeySequenceCommand = nullptr;
            Wooloo::PIEClient::CancelDebugKeySequences();
        }
        if (DescribePlayerCommand)
        {
            IConsoleManager::Get().UnregisterConsoleObject(DescribePlayerCommand);
            DescribePlayerCommand = nullptr;
        }
    }

    IConsoleCommand* DescribePlayerCommand = nullptr;
    IConsoleCommand* DebugKeySequenceCommand = nullptr;
};

IMPLEMENT_MODULE(FWoolooPIEClientModule, WoolooPIEClient);
#endif
