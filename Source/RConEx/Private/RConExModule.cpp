#include "RConExModule.h"
#include "RConExServer.h"
#include "RConExLog.h"

#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	constexpr int32 RConExDefaultPort = 27015;
}

void FRConExModule::StartupModule()
{
	FString Password;
	if (!FParse::Value(FCommandLine::Get(), TEXT("RConPassword="), Password) || Password.IsEmpty())
	{
		UE_LOG(LogRConEx, Log, TEXT("[RConEx] Disabled - no -RConPassword supplied on the commandline"));
		return;
	}

	int32 Port = RConExDefaultPort;
	FParse::Value(FCommandLine::Get(), TEXT("RConPort="), Port);

	Server = MakeUnique<FRConExServer>();
	Server->StartListening(Port, Password);
}

void FRConExModule::ShutdownModule()
{
	if (Server)
	{
		Server->StopListening();
		Server.Reset();
	}
}

IMPLEMENT_MODULE(FRConExModule, RConEx)
