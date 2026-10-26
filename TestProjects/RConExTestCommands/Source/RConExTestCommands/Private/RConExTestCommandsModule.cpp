#include "CoreMinimal.h"
#include "HAL/IConsoleManager.h"
#include "Misc/OutputDevice.h"
#include "Modules/ModuleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogRConExTest, Log, All);

namespace
{
	// Writes its arguments to the output device Exec was given, which RConEx passes in directly.
	FAutoConsoleCommandWithWorldArgsAndOutputDevice RConExTestArCommand(
		TEXT("RConExTest.Ar"),
		TEXT("Writes its arguments to the command's output device."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			Ar.Logf(TEXT("%s"), *FString::Join(Args, TEXT(" ")));
		}));

	// Writes its arguments with UE_LOG, which reaches RConEx only through GLog.
	FAutoConsoleCommandWithWorldArgsAndOutputDevice RConExTestLogCommand(
		TEXT("RConExTest.Log"),
		TEXT("Writes its arguments to the log."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			UE_LOG(LogRConExTest, Display, TEXT("%s"), *FString::Join(Args, TEXT(" ")));
		}));

	// Writes numbered lines to the output device until at least the given number of characters is written. Each line
	// ends with a character that takes two bytes in UTF-8, so a long reply has split points inside characters.
	FAutoConsoleCommandWithWorldArgsAndOutputDevice RConExTestLongCommand(
		TEXT("RConExTest.Long"),
		TEXT("RConExTest.Long <characters>: writes numbered lines of at least that many characters in total."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			const int32 MinCharacters = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 0;
			int32 Written = 0;
			for (int32 Line = 1; Written < MinCharacters; ++Line)
			{
				FString Text = FString::Printf(TEXT("line %05d "), Line);
				// U+00FC takes two bytes in UTF-8.
				Text.AppendChar(TCHAR(0x00FC));
				Ar.Logf(TEXT("%s"), *Text);
				Written += Text.Len();
			}
		}));
}

IMPLEMENT_MODULE(FDefaultModuleImpl, RConExTestCommands)
