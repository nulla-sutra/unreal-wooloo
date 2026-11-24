#pragma once

#include "CoreMinimal.h"

#if UE_BUILD_DEBUG || UE_BUILD_DEVELOPMENT
class UWorld;

namespace Wooloo::PIEClient
{
inline constexpr TCHAR DescribePlayerCommandName[] = TEXT("WoolooPIEClient.DescribePlayer");
inline constexpr TCHAR DescribePlayerLogName[] = TEXT("LogWoolooStandalonePlayer");

void DescribePlayer(const TArray<FString>& Args, UWorld* World);
}
#endif
