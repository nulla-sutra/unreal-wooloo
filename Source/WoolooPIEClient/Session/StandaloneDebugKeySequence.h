#pragma once

#include "CoreMinimal.h"

#if UE_BUILD_DEBUG || UE_BUILD_DEVELOPMENT
class UWorld;

namespace Wooloo::PIEClient
{
inline constexpr TCHAR DebugKeySequenceCommandName[] = TEXT("WoolooPIEClient.InjectDebugKeySequence");
inline constexpr TCHAR DebugKeySequenceLogName[] = TEXT("LogWoolooStandaloneDebugKeys");
inline constexpr int32 MaxDebugKeySteps = 2048;
inline constexpr float MaxDebugKeyOffsetSeconds = 120.f;

void StartDebugKeySequence(const TArray<FString>& Args, UWorld* World);
void CancelDebugKeySequences();
}
#endif
